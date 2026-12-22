from collections.abc import Callable, Hashable, Iterator
from contextlib import contextmanager
from contextvars import ContextVar
from typing import NamedTuple

from tree_sitter import Node

from .ast_nodes import declarator_identifier, is_function, text

_SCOPES = ("compound_statement", "for_statement", "function_definition")


class Name(NamedTuple):
    """An identifier, as the declaration it refers to: an inner declaration of the same text is another name."""

    text: str
    declared_at: int

    @property
    def is_declared(self) -> bool:
        """Whether the function declares it, as a local or a parameter."""
        return self.declared_at >= 0


def name_of(identifier: Node) -> Name:
    declaration = _declaration_of(identifier)
    return Name(
        text(identifier), declaration.start_byte if declaration is not None else -1
    )


def declared_type_name(identifier: Node) -> str | None:
    """The type name that a parameter or local is declared with, when it is declared as that type itself."""
    declaration = _declaration_of(identifier)
    if declaration is None:
        return None
    parent = declaration.parent
    if parent is not None and parent.type == "init_declarator":
        parent = parent.parent
    if parent is None or parent.type not in ("declaration", "parameter_declaration"):
        return None
    type_node = parent.child_by_field_name("type")
    return (
        text(type_node)
        if type_node is not None and type_node.type == "type_identifier"
        else None
    )


def parameter_identifiers(function: Node) -> list[Node | None]:
    """A function's parameter names by position, None for an unnamed or variadic parameter."""
    declarator = function.child_by_field_name("declarator")
    while declarator is not None and declarator.type != "function_declarator":
        declarator = declarator.child_by_field_name("declarator")
    parameters = (
        declarator.child_by_field_name("parameters") if declarator is not None else None
    )
    if parameters is None:
        return []
    return [
        declarator_identifier(parameter.child_by_field_name("declarator"))
        if parameter.type == "parameter_declaration"
        else None
        for parameter in parameters.named_children
    ]


def _declaration_of(identifier: Node) -> Node | None:
    function = identifier.parent
    while function is not None and not is_function(function):
        function = function.parent
    if function is None:
        return None
    analysis = _analysed.get()
    if analysis is None or analysis.function != function:
        analysis = _FunctionAnalysis(function)
    return analysis.declaration_of(identifier)


@contextmanager
def analysing(function: Node) -> Iterator[None]:
    """Keeps what is found about `function`, its declarations and `remembered` results, while it is analysed."""
    token = _analysed.set(_FunctionAnalysis(function))
    try:
        yield
    finally:
        _analysed.reset(token)


def remembered[Result](key: Hashable, compute: Callable[[], Result]) -> Result:
    """`compute()`, worked out once for each key while one function is analysed."""
    analysis = _analysed.get()
    if analysis is None:
        return compute()
    if key not in analysis.results:
        analysis.results[key] = compute()
    return analysis.results[key]


class _FunctionAnalysis:
    """What is found about one function while it is analysed: its scopes' declarations, and `remembered` results."""

    def __init__(self, function: Node):
        self.function = function
        self.results: dict[Hashable, object] = {}
        self._declarations: dict[Node, Node | None] = {}
        self._declared: dict[Node, list[Node]] = {}

    def declaration_of(self, identifier: Node) -> Node | None:
        """The declaring identifier in the innermost scope that declares the name before this use, or None."""
        if identifier not in self._declarations:
            self._declarations[identifier] = self._find(identifier)
        return self._declarations[identifier]

    def _find(self, identifier: Node) -> Node | None:
        scope = identifier.parent
        while scope is not None:
            if scope.type in _SCOPES:
                earlier = [
                    declared
                    for declared in self._declared_in(scope)
                    if declared.text == identifier.text
                    and declared.start_byte <= identifier.start_byte
                ]
                if earlier:
                    return earlier[-1]
            if scope.type == "function_definition":
                return None
            scope = scope.parent
        return None

    def _declared_in(self, scope: Node) -> list[Node]:
        if scope not in self._declared:
            self._declared[scope] = _declared_in(scope)
        return self._declared[scope]


_analysed: ContextVar[_FunctionAnalysis | None] = ContextVar("analysed", default=None)


def _declared_in(scope: Node) -> list[Node]:
    if scope.type == "function_definition":
        return [
            parameter
            for parameter in parameter_identifiers(scope)
            if parameter is not None
        ]
    if scope.type == "for_statement":
        initializer = scope.child_by_field_name("initializer")
        declarations = [initializer] if initializer is not None else []
    else:
        declarations = [
            node for node in _nodes_in_scope(scope) if node.type == "declaration"
        ]
    return [
        identifier
        for declaration in declarations
        if declaration.type == "declaration"
        for declarator in declaration.children_by_field_name("declarator")
        if (identifier := declarator_identifier(declarator)) is not None
    ]


def _nodes_in_scope(scope: Node):
    """The nodes of a block, without the blocks and `for` statements nested in it."""
    stack = list(reversed(scope.children))
    while stack:
        node = stack.pop()
        yield node
        if node.type not in _SCOPES:
            stack.extend(reversed(node.children))
