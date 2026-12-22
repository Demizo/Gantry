from dataclasses import dataclass, field
from typing import Literal

from tree_sitter import Node

from .ast_nodes import (
    contains_label,
    find_calls,
    find_writes,
    function_body,
    strip_parentheses,
    text,
)


@dataclass
class Branch:
    condition: Node
    true_target: "BasicBlock"
    false_target: "BasicBlock | None" = None


@dataclass
class BasicBlock:
    id: int
    calls: list[Node] = field(default_factory=list)
    writes: list[Node] = field(default_factory=list)
    is_return: bool = False
    return_node: Node | None = None
    branch: Branch | None = None
    successors: list["BasicBlock"] = field(default_factory=list)
    predecessors: list["BasicBlock"] = field(default_factory=list)


@dataclass
class CFG:
    function: Node
    entry: BasicBlock
    blocks: list[BasicBlock]


@dataclass
class _Frame:
    kind: Literal["loop", "switch"]
    break_target: BasicBlock
    continue_target: BasicBlock | None = None
    switch_head: BasicBlock | None = None


class _CFGBuilder:
    def __init__(self, passes: int):
        self.passes = passes
        self.blocks: list[BasicBlock] = []
        self.label_blocks: dict[str, BasicBlock] = {}
        self.pending_gotos: list[tuple[BasicBlock, str]] = []
        self.frames: list[_Frame] = []

    def new_block(self) -> BasicBlock:
        block = BasicBlock(id=len(self.blocks))
        self.blocks.append(block)
        return block

    @staticmethod
    def record(block: BasicBlock, node: Node | None) -> None:
        block.calls.extend(find_calls(node))
        block.writes.extend(find_writes(node))

    @staticmethod
    def add_edge(a: BasicBlock | None, b: BasicBlock | None) -> None:
        if a is None or b is None:
            return
        a.successors.append(b)
        b.predecessors.append(a)

    def build(self, function_node: Node) -> CFG:
        entry = self.new_block()
        body = function_body(function_node)
        end = self.build_compound(body, entry)
        # A void function's last path has no return statement
        self.build_return(body.children[-1], end)
        self.link_gotos()
        return CFG(function=function_node, entry=entry, blocks=self.blocks)

    def link_gotos(self) -> None:
        for goto_block, label in self.pending_gotos:
            self.add_edge(goto_block, self.label_blocks.get(label))

    def build_block(self, node: Node, current: BasicBlock | None) -> BasicBlock | None:
        """A macro's block, as in `CHECKIF(...) { return; }`, may be skipped when no path leaves its end. Any other
        block runs once.
        """
        if current is None or not _follows_macro(node) or _reaches_end(node):
            return self.build_compound(node, current)
        body_entry = self.new_block()
        self.add_edge(current, body_entry)
        after = self.new_block()
        self.add_edge(current, after)
        self.add_edge(self.build_compound(node, body_entry), after)
        return after

    def build_compound(
        self, node: Node, current: BasicBlock | None
    ) -> BasicBlock | None:
        return self.build_statements(node.named_children, current)

    def build_statements(
        self, statements: list[Node], current: BasicBlock | None
    ) -> BasicBlock | None:
        for statement in statements:
            current = self.build_stmt(statement, current)
        return current

    def build_stmt(self, node: Node, current: BasicBlock | None) -> BasicBlock | None:
        handler = _STMT_HANDLERS.get(node.type)
        if handler is not None:
            return handler(self, node, current)
        if current is None:
            return None
        self.record(current, node)
        return current

    def build_return(self, node: Node, current: BasicBlock | None) -> BasicBlock | None:
        if current is None:
            return None
        return_block = self.new_block()
        self.add_edge(current, return_block)
        self.record(return_block, node)
        return_block.is_return = True
        return_block.return_node = node
        return None

    def build_break(self, node: Node, current: BasicBlock | None) -> BasicBlock | None:
        if current is None or not self.frames:
            return None
        self.add_edge(current, self.frames[-1].break_target)
        return None

    def build_continue(
        self, node: Node, current: BasicBlock | None
    ) -> BasicBlock | None:
        if current is None:
            return None
        for frame in reversed(self.frames):
            if frame.kind == "loop":
                self.add_edge(current, frame.continue_target)
                break
        return None

    def build_goto(self, node: Node, current: BasicBlock | None) -> BasicBlock | None:
        if current is None:
            return None
        label = node.child_by_field_name("label")
        label_name = label.text.decode("utf-8") if label is not None else ""
        target = self.label_blocks.get(label_name)
        if target is not None:
            self.add_edge(current, target)
        else:
            self.pending_gotos.append((current, label_name))
        return None

    def build_labeled(
        self, node: Node, current: BasicBlock | None
    ) -> BasicBlock | None:
        label = node.child_by_field_name("label")
        label_name = label.text.decode("utf-8") if label is not None else ""
        block = self.new_block()
        self.add_edge(current, block)
        self.label_blocks[label_name] = block
        inner = node.named_children[-1]
        return self.build_stmt(inner, block)

    def build_if(self, node: Node, current: BasicBlock | None) -> BasicBlock | None:
        if current is None:
            if not contains_label(node):
                return None
            current = self.new_block()
        condition = node.child_by_field_name("condition")
        self.record(current, condition)

        then_entry = self.new_block()
        self.add_edge(current, then_entry)
        branch = Branch(condition=condition, true_target=then_entry)
        current.branch = branch
        then_exit = self.build_stmt(node.child_by_field_name("consequence"), then_entry)

        alternative = node.child_by_field_name("alternative")
        if alternative is not None:
            else_entry = self.new_block()
            self.add_edge(current, else_entry)
            branch.false_target = else_entry
            else_stmt = next(
                child for child in alternative.named_children if child.type != "comment"
            )
            else_exit = self.build_stmt(else_stmt, else_entry)
        else:
            else_exit = current

        join = None
        if then_exit is not None:
            join = self.new_block()
            self.add_edge(then_exit, join)
        if else_exit is not None:
            join = join or self.new_block()
            self.add_edge(else_exit, join)
        if branch.false_target is None:
            branch.false_target = join
        return join

    def build_while(self, node: Node, current: BasicBlock | None) -> BasicBlock | None:
        if current is None and not contains_label(node):
            return None
        condition = node.child_by_field_name("condition")
        after = self.new_block()
        condition_blocks = [self.new_block() for _ in range(self.passes)]
        self.add_edge(current, condition_blocks[0])
        for index, condition_block in enumerate(condition_blocks):
            self.record(condition_block, condition)
            back = condition_blocks[min(index + 1, self.passes - 1)]
            self.frames.append(
                _Frame(kind="loop", break_target=after, continue_target=back)
            )
            body_entry = self.new_block()
            if not _always_false(condition):
                self.add_edge(condition_block, body_entry)
            body_exit = self.build_stmt(node.child_by_field_name("body"), body_entry)
            self.frames.pop()

            self.add_edge(body_exit, back)
            if not _always_true(condition):
                self.add_edge(condition_block, after)
        return after

    def build_do(self, node: Node, current: BasicBlock | None) -> BasicBlock | None:
        if current is None and not contains_label(node):
            return None
        condition = node.child_by_field_name("condition")
        body_entries = [self.new_block() for _ in range(self.passes)]
        self.add_edge(current, body_entries[0])
        after = self.new_block()
        for index, body_entry in enumerate(body_entries):
            condition_block = self.new_block()
            self.frames.append(
                _Frame(kind="loop", break_target=after, continue_target=condition_block)
            )
            body_exit = self.build_stmt(node.child_by_field_name("body"), body_entry)
            self.frames.pop()

            self.add_edge(body_exit, condition_block)
            self.record(condition_block, condition)
            if not _always_false(condition):
                self.add_edge(
                    condition_block, body_entries[min(index + 1, self.passes - 1)]
                )
            if not _always_true(condition):
                self.add_edge(condition_block, after)
        return after

    def build_for(self, node: Node, current: BasicBlock | None) -> BasicBlock | None:
        if current is None and not contains_label(node):
            return None
        if current is None:
            current = self.new_block()
        self.record(current, node.child_by_field_name("initializer"))
        condition = node.child_by_field_name("condition")
        after = self.new_block()
        condition_blocks = [self.new_block() for _ in range(self.passes)]
        self.add_edge(current, condition_blocks[0])
        for index, condition_block in enumerate(condition_blocks):
            self.record(condition_block, condition)
            update_block = self.new_block()
            self.record(update_block, node.child_by_field_name("update"))
            self.add_edge(
                update_block, condition_blocks[min(index + 1, self.passes - 1)]
            )

            self.frames.append(
                _Frame(kind="loop", break_target=after, continue_target=update_block)
            )
            body_entry = self.new_block()
            if not _always_false(condition):
                self.add_edge(condition_block, body_entry)
            body_exit = self.build_stmt(node.child_by_field_name("body"), body_entry)
            self.frames.pop()

            self.add_edge(body_exit, update_block)
            if condition is not None:
                self.add_edge(condition_block, after)
        return after

    def build_switch(self, node: Node, current: BasicBlock | None) -> BasicBlock | None:
        if current is None and not contains_label(node):
            return None
        if current is None:
            current = self.new_block()
        self.record(current, node.child_by_field_name("condition"))
        body = node.child_by_field_name("body")
        after = self.new_block()
        # A default inside an `#if` may be compiled out, so only one directly in the body is sure to be there
        if not any(_is_default(statement) for statement in body.named_children):
            self.add_edge(current, after)

        self.frames.append(
            _Frame(kind="switch", break_target=after, switch_head=current)
        )
        self.add_edge(self.build_compound(body, None), after)
        self.frames.pop()
        return after

    def build_case(self, node: Node, current: BasicBlock | None) -> BasicBlock | None:
        block = self.new_block()
        for frame in reversed(self.frames):
            if frame.kind == "switch":
                self.add_edge(frame.switch_head, block)
                break
        self.add_edge(current, block)
        value = node.child_by_field_name("value")
        return self.build_statements(
            [child for child in node.named_children if child != value], block
        )

    def build_preprocessor_conditional(
        self, node: Node, current: BasicBlock | None
    ) -> BasicBlock | None:
        """Any arm of an `#if` may be the one compiled, so the arms are alternatives, and a missing `#else` is empty.

        An arm whose condition is a literal false is never compiled, and one whose condition is a literal true is the
        only one that is.
        """
        if current is None and not contains_label(node):
            return None
        if current is None:
            current = self.new_block()
        exits = []
        arm = node
        while arm is not None:
            condition = arm.child_by_field_name("condition")
            if not _always_false(condition):
                arm_entry = self.new_block()
                self.add_edge(current, arm_entry)
                exits.append(self.build_statements(_arm_statements(arm), arm_entry))
            if _always_true(condition):
                break
            alternative = arm.child_by_field_name("alternative")
            if alternative is None and arm.type != "preproc_else":
                exits.append(current)
            arm = alternative

        join = None
        for arm_exit in exits:
            if arm_exit is not None:
                join = join or self.new_block()
                self.add_edge(arm_exit, join)
        return join


def _arm_statements(arm: Node) -> list[Node]:
    directive = {
        arm.child_by_field_name(field) for field in ("name", "condition", "alternative")
    }
    return [child for child in arm.named_children if child not in directive]


def _follows_macro(block: Node) -> bool:
    """An unexpanded macro before its block parses as an expression statement with a missing `;`."""
    previous = block.prev_named_sibling
    return (
        previous is not None
        and previous.type == "expression_statement"
        and previous.children[-1].is_missing
    )


def _reaches_end(block: Node) -> bool:
    """Whether a path from the start of `block` leaves its end, found by building the block on its own."""
    builder = _CFGBuilder(passes=1)
    entry = builder.new_block()
    end = builder.build_compound(block, entry)
    builder.link_gotos()
    return end is not None and end.id in _reachable_blocks(entry)


def _is_default(node: Node) -> bool:
    return node.type == "case_statement" and node.child_by_field_name("value") is None


def _always_true(condition: Node | None) -> bool:
    """A `while (1)` or `while (true)` loop is left only by break, return or goto, like `for (;;)`."""
    condition = strip_parentheses(condition)
    return condition is not None and text(condition) in ("1", "true")


def _always_false(condition: Node | None) -> bool:
    condition = strip_parentheses(condition)
    return condition is not None and text(condition) in ("0", "false")


_STMT_HANDLERS = {
    "compound_statement": _CFGBuilder.build_block,
    "return_statement": _CFGBuilder.build_return,
    "break_statement": _CFGBuilder.build_break,
    "continue_statement": _CFGBuilder.build_continue,
    "goto_statement": _CFGBuilder.build_goto,
    "labeled_statement": _CFGBuilder.build_labeled,
    "if_statement": _CFGBuilder.build_if,
    "while_statement": _CFGBuilder.build_while,
    "do_statement": _CFGBuilder.build_do,
    "for_statement": _CFGBuilder.build_for,
    "switch_statement": _CFGBuilder.build_switch,
    "case_statement": _CFGBuilder.build_case,
    "preproc_if": _CFGBuilder.build_preprocessor_conditional,
    "preproc_ifdef": _CFGBuilder.build_preprocessor_conditional,
}


def _reachable_blocks(entry: BasicBlock) -> set[int]:
    seen = {entry.id}
    stack = [entry]
    while stack:
        block = stack.pop()
        for successor in block.successors:
            if successor.id not in seen:
                seen.add(successor.id)
                stack.append(successor)
    return seen


def build_cfg(function_node: Node, unroll_loops: bool = False) -> CFG:
    """The function's CFG. With `unroll_loops`, each loop body appears twice: the first pass's back edge enters the
    second, which keeps the real back edge, so a release in a loop of something held before it meets its second pass.
    """
    cfg = _CFGBuilder(passes=2 if unroll_loops else 1).build(function_node)
    reachable = _reachable_blocks(cfg.entry)
    cfg.blocks = [b for b in cfg.blocks if b.id in reachable]
    return cfg
