from collections.abc import Callable

from tree_sitter import Node

from .ast_nodes import (
    function_body,
    is_assignment,
    iter_nodes,
    result_identifier,
    strip_parentheses,
    text,
    value_node,
)
from .cfg import CFG, BasicBlock
from .dataflow import Edge, Event, EventsOf, FailureEdges, Key, affects
from .scopes import Name, name_of

Subject = Callable[[Node], bool]

_REPEATING_STATEMENTS = (
    "for_statement",
    "while_statement",
    "do_statement",
    "goto_statement",
)

# A bare argument counts as a write because an unexpanded macro may assign to it.
_WRITE_PARENTS = (
    "update_expression",
    "argument_list",
    "pointer_declarator",
    "array_declarator",
    "declaration",
    "parameter_declaration",
)


def _same(candidate: Node | None, reference: Node) -> bool:
    return (
        candidate is not None
        and candidate.start_byte == reference.start_byte
        and candidate.end_byte == reference.end_byte
        and candidate.type == reference.type
    )


def _flip(arm: str | None) -> str | None:
    return {"true": "false", "false": "true"}.get(arm) if arm is not None else None


def _failing_arm(condition: Node | None, is_subject: Subject, mode: str) -> str | None:
    condition = strip_parentheses(condition)
    if condition is None:
        return None
    if is_subject(condition):
        return "true" if mode == "on-success" else "false"
    if condition.type == "unary_expression":
        if text(condition.child_by_field_name("operator")) != "!":
            return None
        return _flip(
            _failing_arm(condition.child_by_field_name("argument"), is_subject, mode)
        )
    if condition.type != "binary_expression":
        return None

    left = condition.child_by_field_name("left")
    if not is_subject(strip_parentheses(left)):
        return None
    operator = text(condition.child_by_field_name("operator"))
    right = text(strip_parentheses(condition.child_by_field_name("right")))
    if mode == "on-success":
        if operator in ("==", "!=") and right in ("0", "SUCCESS"):
            return "false" if operator == "==" else "true"
        if operator in ("<", ">=") and right == "0":
            return "true" if operator == "<" else "false"
    elif operator in ("==", "!=") and right in ("0", "NULL"):
        return "true" if operator == "==" else "false"
    return None


def _is_write(identifier: Node) -> bool:
    node = identifier
    while node.parent is not None and node.parent.type == "parenthesized_expression":
        node = node.parent
    parent = node.parent
    if parent is None:
        return False
    if parent.type == "assignment_expression":
        return parent.child_by_field_name("left") == node
    if parent.type == "init_declarator":
        return parent.child_by_field_name("declarator") == node
    return parent.type in _WRITE_PARENTS


def _is_name(node: Node | None, name: Name) -> bool:
    return (
        node is not None
        and node.type == "identifier"
        and text(node) == name.text
        and name_of(node) == name
    )


def _address_escapes(function: Node, name: Name, after: int) -> bool:
    """Whether a pointer to `name` may be held somewhere that could change it before the test.

    Passing `&name` straight to a call after the test cannot affect it, unless a loop (or goto) lets the callee's
    stored pointer be used on a later pass.
    """
    nodes = list(iter_nodes(function))
    may_repeat = any(n.type in _REPEATING_STATEMENTS for n in nodes)
    for node in nodes:
        if (
            node.type != "pointer_expression"
            or text(node.child_by_field_name("operator")) != "&"
        ):
            continue
        if not _is_name(strip_parentheses(node.child_by_field_name("argument")), name):
            continue
        is_call_argument = (
            node.parent is not None and node.parent.type == "argument_list"
        )
        if not (is_call_argument and node.start_byte >= after and not may_repeat):
            return True
    return False


def _written_between(function: Node, name: Name, start: int, end: int) -> bool:
    return any(
        start <= node.start_byte < end and _is_name(node, name) and _is_write(node)
        for node in iter_nodes(function)
    )


def _contains(outer: Node, inner: Node) -> bool:
    return outer.start_byte <= inner.start_byte and inner.end_byte <= outer.end_byte


def _result_variable(call: Node) -> tuple[Name, Node | None] | None:
    identifier = result_identifier(call)
    if identifier is None:
        return None
    scope = None
    parent = value_node(call).parent
    if parent.type == "init_declarator" and parent.parent is not None:
        scope = parent.parent.parent
    return name_of(identifier), scope


def _subject_of(call: Node, condition: Node, function: Node) -> Subject | None:
    def is_call_value(node: Node | None) -> bool:
        node = strip_parentheses(node)
        if node is None:
            return False
        if _same(node, call):
            return True
        if is_assignment(node):
            return _same(strip_parentheses(node.child_by_field_name("right")), call)
        return False

    if _contains(condition, call):
        return is_call_value

    result = _result_variable(call)
    if result is None:
        return None
    name, scope = result
    stable = (
        call.end_byte <= condition.start_byte
        and (scope is None or _contains(scope, condition))
        and name.is_declared
        and not _address_escapes(function, name, condition.end_byte)
        and not _written_between(function, name, call.end_byte, condition.end_byte)
    )
    if not stable:
        return None

    def is_result(node: Node | None) -> bool:
        return is_call_value(node) or _is_name(node, name)

    return is_result


def _tested_event(block: BasicBlock, key: Key, events_of: EventsOf) -> Event | None:
    """The block's last acquire or release of the key, when it is conditional."""
    last = None
    for call in block.calls:
        for event in events_of(call):
            if affects(event, key):
                last = event
    return last if last is not None and last.condition is not None else None


def _arm_edge(block: BasicBlock, arm: str | None) -> Edge | None:
    """The edge into the "true" or "false" arm of the block's branch."""
    branch = block.branch
    target = {"true": branch.true_target, "false": branch.false_target}.get(arm)
    return (block.id, target.id) if target is not None else None


def find_failure_edges(cfg: CFG, key: Key, events_of: EventsOf) -> FailureEdges:
    edges: FailureEdges = {}
    for block in cfg.blocks:
        branch = block.branch
        if branch is None or branch.false_target is None:
            continue
        tested = _tested_event(block, key, events_of)
        if tested is None:
            continue
        subject = _subject_of(tested.call, branch.condition, cfg.function)
        if subject is None:
            continue
        edge = _arm_edge(
            block, _failing_arm(branch.condition, subject, tested.condition)
        )
        if edge is not None:
            edges[edge] = tested.call
    return edges


def find_failure_returns(cfg: CFG, events_of: EventsOf) -> dict[int, str]:
    """Return blocks that end the failure arm of a tested conditional call with `return <its result variable>;`, by
    the call's condition. Only the failure edge enters the arm, the arm runs straight to the return, and nothing may
    change the variable between the call and the return."""
    blocks = {block.id: block for block in cfg.blocks}
    returns: dict[int, str] = {}
    for block in cfg.blocks:
        for call in block.calls:
            result = _result_variable(call)
            for event in events_of(call):
                if event.condition is None or result is None:
                    continue
                key = Key(event.identifier, event.resource_class)
                failure_edges = find_failure_edges(cfg, key, events_of)
                for (_, arm_id), failed_call in failure_edges.items():
                    arm = blocks.get(arm_id)
                    if (
                        failed_call != call
                        or arm is None
                        or len(arm.predecessors) != 1
                        or len(arm.successors) != 1
                    ):
                        continue
                    (exit_block,) = arm.successors
                    if _returns_unchanged(cfg.function, call, exit_block, result[0]):
                        returns[exit_block.id] = event.condition
    return returns


def _returns_unchanged(
    function: Node, call: Node, exit_block: BasicBlock, name: Name
) -> bool:
    return_node = exit_block.return_node
    if not exit_block.is_return or return_node is None:
        return False
    values = return_node.named_children
    if len(values) != 1 or not _is_name(strip_parentheses(values[0]), name):
        return False
    return not _written_between(
        function, name, call.end_byte, return_node.start_byte
    ) and not _address_escapes(function, name, return_node.start_byte)


def find_null_edges(cfg: CFG, parameter: Name) -> set[Edge]:
    """Edges on the arm where `parameter`, still as the caller passed it, was tested equal to NULL."""
    body_start = function_body(cfg.function).start_byte

    def is_parameter(node: Node | None) -> bool:
        return _is_name(node, parameter)

    edges: set[Edge] = set()
    for block in cfg.blocks:
        branch = block.branch
        if branch is None or branch.false_target is None:
            continue
        condition = branch.condition
        if _written_between(
            cfg.function, parameter, body_start, condition.end_byte
        ) or _address_escapes(cfg.function, parameter, condition.end_byte):
            continue
        edge = _arm_edge(block, _failing_arm(condition, is_parameter, "on-non-null"))
        if edge is not None:
            edges.add(edge)
    return edges
