from collections.abc import Collection, Iterable
from dataclasses import dataclass
from functools import partial
from typing import Protocol

from tree_sitter import Node

from .annotations import RETURN_TARGET, Annotations, Spec, Tag
from .ast_nodes import (
    call_args,
    call_name,
    called_field,
    line,
    result_identifier,
    strip_parentheses,
    text,
    unwrap_identifier_reference,
)
from .cfg import CFG, build_cfg
from .conditions import find_failure_edges, find_failure_returns, find_null_edges
from .contract import (
    Contract,
    contract_of,
    failed_condition,
    hand_off_events,
    passes_release_through,
    passes_through,
)
from .dataflow import (
    Edge,
    Event,
    EventsOf,
    Key,
    affects,
    declares,
    find_held_operations,
    find_released_calls,
    find_released_operations,
    find_unmatched_exits,
    gives_another_value,
)
from .findings import Finding
from .scopes import (
    Name,
    declared_type_name,
    name_of,
    parameter_identifiers,
    remembered,
)


class RuleKind(Protocol):
    def check(self, cfg: CFG, file_path: str) -> Iterable[Finding]: ...


def _tracked_argument(call_node: Node, spec: Spec, target: str) -> Node | None:
    index = spec.arg_index(target)
    args = call_args(call_node)
    return args[index] if index is not None and index < len(args) else None


def _tracked_identifier(call_node: Node, spec: Spec, tag: Tag) -> Node | None:
    if tag.target == RETURN_TARGET:
        return result_identifier(call_node)
    arg = _tracked_argument(call_node, spec, tag.target)
    return unwrap_identifier_reference(arg) if arg is not None else None


def callee_spec(annotations: Annotations, call_node: Node) -> Spec | None:
    callee = _called_pointer(call_node.child_by_field_name("function"))
    typedef = (
        annotations.get_typedef(declared_type_name(callee))
        if callee is not None and callee.type == "identifier"
        else None
    )
    return (
        typedef
        or annotations.get(call_name(call_node))
        or annotations.get_field(called_field(call_node))
    )


def _called_pointer(callee: Node | None) -> Node | None:
    """The function pointer a call goes through: `release` in `release(...)` or `(*release)(...)`."""
    callee = strip_parentheses(callee)
    if (
        callee is not None
        and callee.type == "pointer_expression"
        and text(callee.child_by_field_name("operator")) == "*"
    ):
        return strip_parentheses(callee.child_by_field_name("argument"))
    return callee


def call_events(annotations: Annotations, call_node: Node) -> list[Event]:
    return remembered(
        (call_events, id(annotations), call_node),
        partial(_call_events, annotations, call_node),
    )


def _call_events(annotations: Annotations, call_node: Node) -> list[Event]:
    if call_node.type != "call_expression":
        return []
    spec = callee_spec(annotations, call_node)
    if spec is None:
        return []
    events = []
    for kind, tags in (("release", spec.releases), ("acquire", spec.acquires)):
        for tag in tags:
            identifier = _tracked_identifier(call_node, spec, tag)
            if identifier is not None:
                events.append(
                    Event(
                        kind,
                        name_of(identifier),
                        tag.resource_class,
                        call_node,
                        tag.condition,
                    )
                )
    return events


def _with_hand_offs(
    contract: Contract, events_of: EventsOf, failed: str | None, node: Node
) -> list[Event]:
    """`events_of` plus the hand-offs to the function's own targets, except those a return of `failed` undoes."""
    hand_offs = hand_off_events(contract, events_of, node)
    return [
        *events_of(node),
        *(
            hand_off
            for hand_off in hand_offs
            if failed is None or hand_off.condition != failed
        ),
    ]


@dataclass(frozen=True)
class _Obligations:
    """A definition's own tags, the parameters it promises to release, and the calls that acquire each key."""

    contract: Contract
    held_at_entry: set[Key]
    acquires: dict[Key, list[Node]]

    def null_edges(self, cfg: CFG, key: Key) -> Collection[Edge]:
        """A parameter held from entry holds nothing on the arm where it was tested equal to NULL."""
        return find_null_edges(cfg, key.identifier) if key in self.held_at_entry else ()

    def keys(self) -> list[Key]:
        return list(dict.fromkeys([*self.acquires, *self.held_at_entry]))

    def kept_on_failure(self, key: Key) -> str | None:
        """The condition of a conditional release promise: a literal failure of it leaves the parameter to the caller."""
        tag = self.contract.releases.get(key.identifier)
        return tag.condition if tag is not None and key in self.held_at_entry else None


def _obligations_of(
    cfg: CFG, annotations: Annotations, events_of: EventsOf
) -> _Obligations:
    contract = contract_of(cfg.function, annotations)
    held_at_entry = {
        Key(param, tag.resource_class) for param, tag in contract.releases.items()
    }
    acquires: dict[Key, list[Node]] = {}
    for block in cfg.blocks:
        for call in block.calls:
            for event in events_of(call):
                if event.kind == "acquire":
                    key = Key(event.identifier, event.resource_class)
                    acquires.setdefault(key, []).append(call)
    return _Obligations(contract, held_at_entry, acquires)


def _exits_by_failure(
    cfg: CFG, contract: Contract, events_of: EventsOf
) -> dict[str | None, set[int]]:
    """Return blocks grouped by the own condition whose failure they return, None for the rest.

    A failure is returned as a literal, or as the result variable of a conditional call on the arm where it failed.
    """
    failure_returns = find_failure_returns(cfg, events_of)
    exits: dict[str | None, set[int]] = {}
    for block in cfg.blocks:
        if block.is_return:
            failed = failed_condition(block.return_node) or failure_returns.get(
                block.id
            )
            failed = failed if failed in contract.conditions else None
            exits.setdefault(failed, set()).add(block.id)
    return exits


def _failing_calls(cfg: CFG, contract: Contract, events_of: EventsOf) -> dict[int, str]:
    """Calls from which every path returns a failure of one own condition, by that condition."""
    reached: dict[int, set[str | None]] = {block.id: set() for block in cfg.blocks}
    for failed, exit_ids in _exits_by_failure(cfg, contract, events_of).items():
        for exit_id in exit_ids:
            reached[exit_id].add(failed)
    changed = True
    while changed:
        changed = False
        for block in cfg.blocks:
            for successor in block.successors:
                if not reached[successor.id] <= reached[block.id]:
                    reached[block.id] |= reached[successor.id]
                    changed = True
    failing: dict[int, str] = {}
    for block in cfg.blocks:
        if len(reached[block.id]) != 1:
            continue
        (failed,) = reached[block.id]
        if failed is not None:
            for call in block.calls:
                failing[call.id] = failed
    return failing


class LeakRuleKind:
    def __init__(self, annotations: Annotations):
        self.annotations = annotations
        self.events_of = partial(call_events, annotations)

    def check(self, cfg: CFG, file_path: str) -> Iterable[Finding]:
        obligations = _obligations_of(cfg, self.annotations, self.events_of)
        starts: dict[Key, Node] = {
            key: min(calls, key=line) for key, calls in obligations.acquires.items()
        }
        starts.update(dict.fromkeys(obligations.held_at_entry, cfg.function))

        contract = obligations.contract
        variants = [
            (
                failed,
                partial(_with_hand_offs, contract, self.events_of, failed),
                exit_ids,
            )
            for failed, exit_ids in _exits_by_failure(
                cfg, contract, self.events_of
            ).items()
        ]
        for key, start_call in starts.items():
            failure_edges = find_failure_edges(cfg, key, self.events_of)
            null_edges = obligations.null_edges(cfg, key)
            kept_on = obligations.kept_on_failure(key)
            for failed, events_of, exit_ids in variants:
                if failed is not None and failed == kept_on:
                    yield from _released_before_failure(
                        cfg, file_path, key, self.events_of, exit_ids
                    )
                    continue
                for exit_block in find_unmatched_exits(
                    cfg,
                    key,
                    events_of,
                    failure_edges,
                    held_at_entry=key in obligations.held_at_entry,
                    empty_edges=null_edges,
                ):
                    if exit_block.id not in exit_ids:
                        continue
                    leak_line = line(exit_block.return_node)
                    yield Finding(
                        file=file_path,
                        line=leak_line,
                        text=(
                            f"[{file_path}:{leak_line}] ERROR: Variable '{key.identifier.text}' "
                            f"allocated/referenced on line {line(start_call)} was not released. "
                            f"Leaked at line {leak_line}"
                        ),
                    )


def _released_before_failure(
    cfg: CFG, file_path: str, key: Key, events_of: EventsOf, exit_ids: set[int]
) -> Iterable[Finding]:
    """A parameter released only on success is still the caller's when the function returns that failure."""
    released = find_released_operations(
        cfg, key, events_of, find_failure_edges(cfg, key, events_of)
    )
    for block in cfg.blocks:
        if block.id in exit_ids and block.return_node.id in released:
            return_line = line(block.return_node)
            yield Finding(
                file=file_path,
                line=return_line,
                text=(
                    f"[{file_path}:{return_line}] ERROR: Variable '{key.identifier.text}' released before "
                    f"a failure return at line {return_line}, after which its caller still holds it"
                ),
            )


def _is_marker(annotations: Annotations, call: Node) -> bool:
    spec = callee_spec(annotations, call)
    return spec is not None and spec.marker


class MarkerAfterReleaseRuleKind:
    """Reports a marker reached on some path where its identifier may already be released or handed off.

    A marker ends the obligation on every path through it, so one that also sits on a path where the obligation already
    ended would hide a leak on the other.
    """

    def __init__(self, annotations: Annotations):
        self.annotations = annotations
        self.events_of = partial(call_events, annotations)

    def check(self, cfg: CFG, file_path: str) -> Iterable[Finding]:
        markers = [
            call
            for block in cfg.blocks
            for call in block.calls
            if _is_marker(self.annotations, call)
        ]
        if not markers:
            return
        obligations = _obligations_of(cfg, self.annotations, self.events_of)
        events_of = partial(_with_hand_offs, obligations.contract, self.events_of, None)
        for key in obligations.keys():
            released = find_released_operations(
                cfg, key, events_of, find_failure_edges(cfg, key, self.events_of)
            )
            for call in markers:
                if call.id not in released or not any(
                    affects(event, key) for event in self.events_of(call)
                ):
                    continue
                call_line = line(call)
                yield Finding(
                    file=file_path,
                    line=call_line,
                    text=(
                        f"[{file_path}:{call_line}] ERROR: Variable '{key.identifier.text}' marked by "
                        f"{callee_spec(self.annotations, call).name} at line {call_line} where it may already be "
                        f"released"
                    ),
                )


class ReleasedRuleKind:
    """Reports a release, or a call taking the identifier, after it is released on every path.

    `for`, `while` and `do` loops are followed for two passes for an identifier the function acquires or takes as a
    parameter, so a release in a loop of what it held before the loop meets itself. Any other local is followed through
    one pass, because a loop may fill it in ways the checker doesn't see, such as through its address.

    A marker on a key the function acquires or must release is left to the marker rule.

    A hand-off to the function's own target counts as a release for a second release, but not for a use: the function
    may still read what it handed off. It doesn't count at a call from which every path returns a literal failure of
    the hand-off's condition, because the caller then owns nothing.
    """

    def __init__(self, annotations: Annotations):
        self.annotations = annotations
        self.events_of = partial(call_events, annotations)

    def check(self, cfg: CFG, file_path: str) -> Iterable[Finding]:
        contract = contract_of(cfg.function, self.annotations)
        events_of = partial(
            _without_untested_releases,
            _untested_releases(cfg, contract, self.events_of),
            self.events_of,
        )
        events = [
            event
            for block in cfg.blocks
            for call in block.calls
            for event in events_of(call)
        ]
        keys = dict.fromkeys(
            Key(event.identifier, event.resource_class)
            for event in events
            if event.kind == "release"
        )
        acquired = {event.identifier for event in events if event.kind == "acquire"}
        marker_rule_keys = set(
            _obligations_of(cfg, self.annotations, self.events_of).keys()
        )
        unrolled_names = acquired | {
            name_of(parameter)
            for parameter in parameter_identifiers(cfg.function)
            if parameter is not None
        }
        unrolled = build_cfg(cfg.function, unroll_loops=True)
        failing_once = _failing_calls(cfg, contract, events_of)
        failing_unrolled = _failing_calls(unrolled, contract, events_of)
        findings: dict[tuple[int, str], Finding] = {}
        for key in keys:
            key_cfg, failing = (
                (unrolled, failing_unrolled)
                if key.identifier in unrolled_names
                else (cfg, failing_once)
            )
            leaves_markers = key in marker_rule_keys
            failure_edges = find_failure_edges(key_cfg, key, events_of)
            for failed in dict.fromkeys([None, *failing.values()]):
                failed_events = partial(_with_hand_offs, contract, events_of, failed)
                for call in find_released_calls(
                    key_cfg, key, failed_events, failure_edges
                ):
                    if leaves_markers and _is_marker(self.annotations, call):
                        continue
                    if failing.get(call.id) == failed and any(
                        event.kind == "release" and affects(event, key)
                        for event in events_of(call)
                    ):
                        call_line = line(call)
                        findings[(call_line, key.identifier)] = _released_finding(
                            file_path, call_line, key, "released twice"
                        )
            for call in find_released_calls(key_cfg, key, events_of, failure_edges):
                if not any(
                    affects(event, key) for event in events_of(call)
                ) and key.identifier in _argument_identifiers(call):
                    call_line = line(call)
                    findings.setdefault(
                        (call_line, key.identifier),
                        _released_finding(
                            file_path, call_line, key, "used after release"
                        ),
                    )
        return findings.values()


class AcquiredWhileHeldRuleKind:
    """Reports an acquire into an identifier, an assignment of another value to it, or a loop reaching its declaration
    again, while it may still hold what an earlier acquire, or the caller, gave it."""

    def __init__(self, annotations: Annotations):
        self.annotations = annotations
        self.events_of = partial(call_events, annotations)

    def check(self, cfg: CFG, file_path: str) -> Iterable[Finding]:
        obligations = _obligations_of(cfg, self.annotations, self.events_of)
        events_of = partial(_with_hand_offs, obligations.contract, self.events_of, None)
        writes = [write for block in cfg.blocks for write in block.writes]
        for key in obligations.keys():
            calls = obligations.acquires.get(key, [])
            failure_edges = find_failure_edges(cfg, key, self.events_of)
            null_edges = obligations.null_edges(cfg, key)

            # Each origin is followed on its own, so a finding names the acquire it may still hold.
            origins: list[Node | None] = sorted(calls, key=line)
            if key in obligations.held_at_entry:
                origins.insert(0, None)
            held_by = [
                (
                    origin,
                    find_held_operations(
                        cfg,
                        key,
                        partial(_acquired_only_at, events_of, origin),
                        failure_edges,
                        held_at_entry=origin is None,
                        empty_edges=null_edges,
                    ),
                )
                for origin in origins
            ]
            overwrites = [
                write
                for write in writes
                if gives_another_value(write, key, self.events_of)
            ]
            declarations = [write for write in writes if declares(write, key)]
            for verb, node in [
                *(("acquired", call) for call in calls),
                *(("assigned", write) for write in overwrites),
                *(("declared again", write) for write in declarations),
            ]:
                holders = [origin for origin, held in held_by if node.id in held]
                if not holders:
                    continue
                node_line = line(node)
                origin_line = line(
                    holders[-1] if holders[-1] is not None else cfg.function
                )
                yield Finding(
                    file=file_path,
                    line=node_line,
                    text=(
                        f"[{file_path}:{node_line}] ERROR: Variable '{key.identifier.text}' {verb} at line "
                        f"{node_line} while it may still hold the resource acquired on line {origin_line}"
                    ),
                )


def _acquired_only_at(
    events_of: EventsOf, origin: Node | None, node: Node
) -> list[Event]:
    return [
        event for event in events_of(node) if event.kind != "acquire" or node == origin
    ]


def _released_finding(file_path: str, call_line: int, key: Key, problem: str):
    return Finding(
        file=file_path,
        line=call_line,
        text=(
            f"[{file_path}:{call_line}] ERROR: Variable '{key.identifier.text}' "
            f"{problem} at line {call_line}"
        ),
    )


def _argument_identifiers(call_node: Node) -> set[Name]:
    return {
        name_of(identifier)
        for arg in call_args(call_node)
        if (identifier := unwrap_identifier_reference(arg)) is not None
    }


class IdentifierArgumentRuleKind:
    def __init__(self, annotations: Annotations):
        self.annotations = annotations

    def check(self, cfg: CFG, file_path: str) -> Iterable[Finding]:
        for block in cfg.blocks:
            for call in block.calls:
                spec = callee_spec(self.annotations, call)
                if spec is None:
                    continue
                targets = dict.fromkeys(
                    t.target
                    for t in [*spec.acquires, *spec.releases]
                    if t.target != RETURN_TARGET
                )
                for target in targets:
                    arg = _tracked_argument(call, spec, target)
                    if arg is None or unwrap_identifier_reference(arg) is not None:
                        continue
                    call_line = line(call)
                    yield Finding(
                        file=file_path,
                        line=call_line,
                        text=(
                            f"[{file_path}:{call_line}] POLICY ERROR: Used an expression "
                            f"({text(arg)}) instead of an identifier. Static analysis requires "
                            f"the use of identifiers!"
                        ),
                    )


class UncapturedResultRuleKind:
    def __init__(self, annotations: Annotations):
        self.annotations = annotations

    def check(self, cfg: CFG, file_path: str) -> Iterable[Finding]:
        contract = contract_of(cfg.function, self.annotations)
        for block in cfg.blocks:
            for call in block.calls:
                spec = callee_spec(self.annotations, call)
                if spec is None or result_identifier(call) is not None:
                    continue
                returns = [tag for tag in spec.acquires if tag.target == RETURN_TARGET]
                if not returns or passes_through(contract, returns, call):
                    continue
                call_line = line(call)
                yield Finding(
                    file=file_path,
                    line=call_line,
                    text=(
                        f"[{file_path}:{call_line}] POLICY ERROR: The result of "
                        f"{text(call.child_by_field_name('function'))} must be assigned to an identifier. "
                        f"Static analysis requires the use of identifiers!"
                    ),
                )


class UntestedReleaseRuleKind:
    """Reports a conditional release whose result no `if` tests, because the checker can't tell where it released."""

    def __init__(self, annotations: Annotations):
        self.annotations = annotations
        self.events_of = partial(call_events, annotations)

    def check(self, cfg: CFG, file_path: str) -> Iterable[Finding]:
        contract = contract_of(cfg.function, self.annotations)
        for block in cfg.blocks:
            for call in block.calls:
                for event in self.events_of(call):
                    if _is_tested(cfg, contract, self.events_of, event):
                        continue
                    call_line = line(call)
                    yield Finding(
                        file=file_path,
                        line=call_line,
                        text=(
                            f"[{file_path}:{call_line}] POLICY ERROR: The result of "
                            f"{text(call.child_by_field_name('function'))} must be tested, because it releases "
                            f"'{event.identifier.text}' {event.condition}. Static analysis requires an if!"
                        ),
                    )


def _is_tested(cfg: CFG, contract: Contract, events_of: EventsOf, event: Event) -> bool:
    """Whether an event is anything but a conditional release that no `if` tests and the function doesn't return."""
    if event.kind != "release" or event.condition is None:
        return True
    if passes_release_through(contract, event):
        return True
    key = Key(event.identifier, event.resource_class)
    return event.call in find_failure_edges(cfg, key, events_of).values()


def _untested_releases(cfg: CFG, contract: Contract, events_of: EventsOf) -> set[int]:
    """Ids of the calls whose conditional release no `if` tests."""
    return {
        call.id
        for block in cfg.blocks
        for call in block.calls
        if not all(
            _is_tested(cfg, contract, events_of, event) for event in events_of(call)
        )
    }


def _without_untested_releases(
    untested: set[int], events_of: EventsOf, node: Node
) -> list[Event]:
    """`events_of` without the conditional releases that no `if` tests, which the policy rule reports instead."""
    return [
        event
        for event in events_of(node)
        if node.id not in untested or event.kind != "release" or event.condition is None
    ]


def build_rule_kinds(annotations: Annotations) -> list[RuleKind]:
    return [
        LeakRuleKind(annotations),
        ReleasedRuleKind(annotations),
        AcquiredWhileHeldRuleKind(annotations),
        MarkerAfterReleaseRuleKind(annotations),
        IdentifierArgumentRuleKind(annotations),
        UncapturedResultRuleKind(annotations),
        UntestedReleaseRuleKind(annotations),
    ]
