from tree_sitter import Node

# What may stand between a function and the top of the file.
_FILE_SCOPE_WRAPPERS = (
    "preproc_if",
    "preproc_ifdef",
    "preproc_elif",
    "preproc_elifdef",
    "preproc_else",
    "linkage_specification",
    "declaration_list",
)


def text(node: Node | None) -> str:
    return node.text.decode("utf-8") if node is not None else ""


def line(node: Node) -> int:
    return node.start_point[0] + 1


def is_function(node: Node) -> bool:
    """Whether `node` is a function. One defined through a macro, as in `ZTEST(suite, name) { ... }`, parses as the
    macro's call and then a block at file scope, and the block stands for the function.
    """
    if node.type != "compound_statement":
        return node.type == "function_definition"
    parent = node.parent
    while parent.type in _FILE_SCOPE_WRAPPERS:
        parent = parent.parent
    return parent.type == "translation_unit"


def function_body(function: Node) -> Node:
    if function.type == "compound_statement":
        return function
    return function.child_by_field_name("body")


def find_calls(node: Node | None) -> list[Node]:
    if node is None:
        return []
    calls: list[Node] = []

    def walk(n: Node):
        if n.type == "call_expression":
            calls.append(n)
        for child in n.children:
            walk(child)

    walk(node)
    return calls


def is_assignment(node: Node) -> bool:
    return (
        node.type == "assignment_expression"
        and text(node.child_by_field_name("operator")) == "="
    )


def _is_declarator(node: Node) -> bool:
    parent = node.parent
    return (
        parent is not None
        and parent.type == "declaration"
        and node in parent.children_by_field_name("declarator")
    )


def is_static_declarator(node: Node) -> bool:
    return _is_declarator(node) and any(
        child.type == "storage_class_specifier" and text(child) == "static"
        for child in node.parent.children
    )


def written_identifier(node: Node) -> Node | None:
    if is_assignment(node):
        left = strip_parentheses(node.child_by_field_name("left"))
        return left if left is not None and left.type == "identifier" else None
    if _is_declarator(node):
        return declarator_identifier(node)
    return None


def find_writes(node: Node | None) -> list[Node]:
    """Declarations, with or without a value, and assignments, to an identifier or through one."""
    if node is None:
        return []
    return [
        write
        for write in iter_nodes(node)
        if is_assignment(write) or _is_declarator(write)
    ]


def dereferenced_root(node: Node | None) -> Node | None:
    """The identifier that `*p`, `p->field` or `p[i]` writes through."""
    node = strip_parentheses(node)
    dereferenced = False
    while node is not None and node.type != "identifier":
        if node.type == "pointer_expression":
            if text(node.child_by_field_name("operator")) != "*":
                return None
        elif node.type not in ("field_expression", "subscript_expression"):
            return None
        node = strip_parentheses(node.child_by_field_name("argument"))
        dereferenced = True
    return node if dereferenced else None


def uncast_identifier(node: Node | None) -> Node | None:
    node = strip_parentheses(node)
    while node is not None and node.type == "cast_expression":
        node = strip_parentheses(node.child_by_field_name("value"))
    return node if node is not None and node.type == "identifier" else None


def call_name(call_node: Node) -> str | None:
    callee = call_node.child_by_field_name("function")
    return text(callee) if callee is not None and callee.type == "identifier" else None


def called_field(call_node: Node) -> str | None:
    """`field` in a call through a function pointer field, `p->field(...)` or `s.field(...)`."""
    callee = call_node.child_by_field_name("function")
    if callee is None or callee.type != "field_expression":
        return None
    return text(callee.child_by_field_name("field"))


def call_args(call_node: Node) -> list[Node]:
    arg_list = call_node.child_by_field_name("arguments")
    return list(arg_list.named_children) if arg_list is not None else []


def unwrap_identifier_reference(node: Node | None) -> Node | None:
    while node is not None:
        if node.type == "identifier":
            return node
        if node.type == "pointer_expression":
            operator = node.child_by_field_name("operator")
            if operator is None or operator.text != b"&":
                return None
            node = node.child_by_field_name("argument")
        elif node.type == "cast_expression":
            node = node.child_by_field_name("value")
        else:
            return None
    return None


def iter_nodes(node: Node):
    stack = [node]
    while stack:
        current = stack.pop()
        yield current
        stack.extend(reversed(current.children))


def declarator_identifier(declarator: Node | None) -> Node | None:
    while declarator is not None and declarator.type != "identifier":
        inner = declarator.child_by_field_name("declarator")
        if inner is None:
            inner = declarator.named_children[0] if declarator.named_children else None
        declarator = inner
    return declarator


def value_node(call_node: Node) -> Node:
    node = call_node
    while node.parent is not None and node.parent.type in (
        "cast_expression",
        "parenthesized_expression",
    ):
        node = node.parent
    return node


def result_identifier(call_node: Node) -> Node | None:
    value = value_node(call_node)
    parent = value.parent
    if parent is None:
        return None
    if (
        parent.type == "init_declarator"
        and parent.child_by_field_name("value") == value
    ):
        return declarator_identifier(parent.child_by_field_name("declarator"))
    if (
        parent.type == "assignment_expression"
        and parent.child_by_field_name("right") == value
    ):
        left = parent.child_by_field_name("left")
        if (
            left is not None
            and left.type == "identifier"
            and text(parent.child_by_field_name("operator")) == "="
        ):
            return left
    return None


def is_returned(call_node: Node) -> bool:
    parent = value_node(call_node).parent
    return parent is not None and parent.type == "return_statement"


def contains_label(node: Node) -> bool:
    """Whether a jump may enter `node`, at a `goto` label or a `case`."""
    return node.type in ("labeled_statement", "case_statement") or any(
        contains_label(child) for child in node.children
    )


def strip_parentheses(node: Node | None) -> Node | None:
    while (
        node is not None
        and node.type == "parenthesized_expression"
        and node.named_children
    ):
        node = node.named_children[0]
    return node
