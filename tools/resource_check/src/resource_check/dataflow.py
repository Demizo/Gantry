from collections.abc import Callable, Collection, Iterator
from dataclasses import dataclass
from functools import partial
from typing import Literal, NamedTuple

from tree_sitter import Node

from .annotations import ANY_CLASS
from .ast_nodes import (
    find_calls,
    is_assignment,
    is_static_declarator,
    written_identifier,
)
from .cfg import CFG, BasicBlock
from .scopes import Name, name_of


class Key(NamedTuple):
    identifier: Name
    resource_class: str


@dataclass(frozen=True)
class Event:
    kind: Literal["acquire", "release"]
    identifier: Name
    resource_class: str
    call: Node
    condition: str | None = None


EventsOf = Callable[[Node], list[Event]]


def affects(event: Event, key: Key) -> bool:
    identifier, resource_class = key
    if event.identifier != identifier:
        return False
    if event.kind == "release":
        return event.resource_class in (resource_class, ANY_CLASS)
    # A `*` key comes from a release of any class, so an acquire of any class ends it.
    return resource_class in (event.resource_class, ANY_CLASS)


def _writes(node: Node, name: Name) -> bool:
    written = written_identifier(node)
    return written is not None and name_of(written) == name


def _receives_acquire(write: Node, key: Key, events_of: EventsOf) -> bool:
    return any(
        event.kind == "acquire" and affects(event, key)
        for call in find_calls(write)
        for event in events_of(call)
    )


def gives_another_value(write: Node, key: Key, events_of: EventsOf) -> bool:
    """Whether `write` is an assignment to the identifier of anything but an acquire's result."""
    return (
        is_assignment(write)
        and _writes(write, key.identifier)
        and not _receives_acquire(write, key, events_of)
    )


def declares(write: Node, key: Key) -> bool:
    """Whether `write` starts the identifier afresh each time it runs, as a declaration that isn't `static` does."""
    return (
        not is_assignment(write)
        and not is_static_declarator(write)
        and _writes(write, key.identifier)
    )


def _transfer(
    nodes: list[Node],
    fact: bool,
    key: Key,
    events_of: EventsOf,
    on_write: bool | None = None,
    skip_acquires: bool = False,
    skip_call: Node | None = None,
) -> bool:
    """Whether `key` is released after `nodes`, given whether it was before.

    `on_write` is the fact after an assignment to the identifier, or None to ignore assignments. An assignment of an
    acquire's result is the acquire itself, so it leaves the fact to the acquire. `skip_call` is a call whose
    conditional acquire or release failed.
    """
    for node in nodes:
        if (
            on_write is not None
            and _writes(node, key.identifier)
            and not (is_assignment(node) and _receives_acquire(node, key, events_of))
        ):
            fact = on_write
        if node == skip_call:
            continue
        for event in events_of(node):
            if not affects(event, key):
                continue
            if event.kind == "release":
                fact = True
            elif not skip_acquires:
                fact = False
    return fact


Transfer = Callable[[BasicBlock, bool], bool]
EdgeTransfer = Callable[[BasicBlock, BasicBlock, bool], bool | None]


def _solve(
    cfg: CFG, entry_fact: bool, transfer: Transfer, edge: EdgeTransfer | None = None
) -> dict[int, bool]:
    """Each block's in-fact under a must-analysis: true only when true on every incoming edge.

    `edge` may override the fact on an edge, from its predecessor's in-fact.
    """
    in_fact = {block.id: True for block in cfg.blocks}
    out_fact = {block.id: True for block in cfg.blocks}

    def edge_fact(predecessor: BasicBlock, block: BasicBlock) -> bool:
        if predecessor.id not in out_fact:
            return True
        if edge is not None:
            fact = edge(predecessor, block, in_fact[predecessor.id])
            if fact is not None:
                return fact
        return out_fact[predecessor.id]

    changed = True
    while changed:
        changed = False
        for block in cfg.blocks:
            in_fact[block.id] = (
                entry_fact
                if block is cfg.entry
                else all(edge_fact(p, block) for p in block.predecessors)
            )
            new_out = transfer(block, in_fact[block.id])
            if new_out != out_fact[block.id]:
                out_fact[block.id] = new_out
                changed = True
    return in_fact


def _replay(
    cfg: CFG, in_fact: dict[int, bool], step: Callable[[Node, bool], bool]
) -> Iterator[tuple[Node, bool]]:
    """Each operation with the fact before it, carried by `step` from its block's in-fact."""
    for block in cfg.blocks:
        fact = in_fact[block.id]
        for node in _operations(block):
            yield node, fact
            fact = step(node, fact)


def _step_through(
    step: Callable[[Node, bool], bool], block: BasicBlock, fact: bool
) -> bool:
    for node in _operations(block):
        fact = step(node, fact)
    return fact


Edge = tuple[int, int]
FailureEdges = dict[Edge, Node]


def _edge_transfer(
    key: Key,
    events_of: EventsOf,
    failure_edges: FailureEdges,
    empty_edges: Collection[Edge],
    on_write: bool | None = None,
) -> EdgeTransfer:
    """Nothing is held along an empty edge, and a failure edge skips the acquire or release that failed."""

    def edge(predecessor: BasicBlock, block: BasicBlock, fact: bool) -> bool | None:
        if (predecessor.id, block.id) in empty_edges:
            return True
        skipped = failure_edges.get((predecessor.id, block.id))
        if skipped is None:
            return None
        return _transfer(
            _operations(predecessor),
            fact,
            key,
            events_of,
            on_write=on_write,
            skip_call=skipped,
        )

    return edge


def find_unmatched_exits(
    cfg: CFG,
    key: Key,
    events_of: EventsOf,
    failure_edges: FailureEdges,
    held_at_entry: bool,
    empty_edges: Collection[Edge],
) -> list[BasicBlock]:
    in_fact = _solve(
        cfg,
        not held_at_entry,
        lambda block, fact: _transfer(_operations(block), fact, key, events_of),
        _edge_transfer(key, events_of, failure_edges, empty_edges),
    )
    return [
        block
        for block in cfg.blocks
        if block.is_return
        and not _transfer(
            _operations(block), in_fact[block.id], key, events_of, skip_acquires=True
        )
    ]


def _evaluation_order(node: Node) -> tuple[int, bool]:
    # End offsets give evaluation order: arguments before their call, a call before the assignment of its result. A
    # declaration starts its variable before the initializer runs.
    if node.type == "init_declarator":
        return node.child_by_field_name("declarator").end_byte, True
    return node.end_byte, node.type != "call_expression"


def _operations(block: BasicBlock) -> list[Node]:
    nodes = [*block.calls, *block.writes]
    if block.return_node is not None:
        nodes.append(block.return_node)
    return sorted(nodes, key=_evaluation_order)


def find_released_calls(
    cfg: CFG, key: Key, events_of: EventsOf, failure_edges: FailureEdges
) -> list[Node]:
    """Calls reached only on paths where `key` is released and not acquired or assigned since."""

    def step(node: Node, fact: bool) -> bool:
        return _transfer([node], fact, key, events_of, on_write=False)

    in_fact = _solve(
        cfg,
        False,
        partial(_step_through, step),
        _edge_transfer(key, events_of, failure_edges, (), on_write=False),
    )
    return [
        node
        for node, released in _replay(cfg, in_fact, step)
        if released and node.type == "call_expression"
    ]


def find_held_operations(
    cfg: CFG,
    key: Key,
    events_of: EventsOf,
    failure_edges: FailureEdges,
    held_at_entry: bool,
    empty_edges: Collection[Edge],
) -> set[int]:
    """Ids of the operations reached on some path where `key` may still be held.

    A release or an assignment frees the identifier, and an acquire holds it.
    """
    return _reached_on_some_path(
        cfg,
        key,
        events_of,
        failure_edges,
        released=False,
        released_at_entry=not held_at_entry,
        on_write=True,
        empty_edges=empty_edges,
    )


def find_released_operations(
    cfg: CFG, key: Key, events_of: EventsOf, failure_edges: FailureEdges
) -> set[int]:
    """Ids of the operations reached on some path where `key` may already be released, and not acquired or assigned
    since."""
    return _reached_on_some_path(
        cfg,
        key,
        events_of,
        failure_edges,
        released=True,
        released_at_entry=False,
        on_write=False,
    )


def _reached_on_some_path(
    cfg: CFG,
    key: Key,
    events_of: EventsOf,
    failure_edges: FailureEdges,
    released: bool,
    released_at_entry: bool,
    on_write: bool,
    empty_edges: Collection[Edge] = (),
) -> set[int]:
    """Ids of the operations reached on some path where whether `key` is released is `released`.

    Those are where the opposite doesn't hold on every path, so the opposite is solved as a must-fact. Comparing a fact
    with `released` turns it into the opposite, and back.
    """
    edge = _edge_transfer(key, events_of, failure_edges, empty_edges, on_write)

    def opposite_edge(
        predecessor: BasicBlock, block: BasicBlock, opposite: bool
    ) -> bool | None:
        fact = edge(predecessor, block, opposite != released)
        return None if fact is None else fact != released

    def step(node: Node, opposite: bool) -> bool:
        fact = _transfer([node], opposite != released, key, events_of, on_write)
        return fact != released

    in_fact = _solve(
        cfg, released_at_entry != released, partial(_step_through, step), opposite_edge
    )
    return {node.id for node, opposite in _replay(cfg, in_fact, step) if not opposite}
