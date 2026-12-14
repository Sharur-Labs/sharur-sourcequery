"""Extract syntax records from C, C++, Rust, and Go Tree-sitter trees."""

from collections.abc import Iterable, Iterator

from tree_sitter import Node

from .model import Argument, Assignment, Call, Function, Parameter

_C_FAMILY = {"c", "cpp"}
_FUNCTION = {
    "c": {"function_definition"},
    "cpp": {"function_definition"},
    "rust": {"function_item"},
    "go": {"function_declaration", "method_declaration"},
}
_ANONYMOUS_FUNCTION = {"lambda_expression", "closure_expression", "func_literal"}
_COMMENTS = {"comment", "line_comment", "block_comment"}
_C_NAME = {"identifier", "field_identifier", "operator_name", "destructor_name"}
_C_WRAPPERS = {
    "parenthesized_declarator",
    "reference_declarator",
    "variadic_declarator",
    "attributed_declarator",
}
_SCOPE = {
    "c": {"compound_statement", "for_statement"},
    "cpp": {
        "compound_statement", "for_statement", "if_statement", "while_statement",
        "switch_statement", "for_range_loop",
    },
    "rust": {"block"},
    "go": {
        "block", "if_statement", "for_statement", "expression_switch_statement",
        "type_switch_statement", "expression_case", "type_case", "default_case",
        "communication_case",
    },
}
_NON_VALUE_FIELDS = {"type", "type_arguments", "field", "designator"}


def _named(node: Node) -> Iterator[Node]:
    return (child for child in node.named_children if child.type not in _COMMENTS)


def _walk(roots: Iterable[Node], skip: set[str]) -> Iterator[Node]:
    stack = list(reversed(tuple(roots)))
    while stack:
        node = stack.pop()
        if node.type not in skip:
            yield node
            stack.extend(reversed(node.named_children))


def _line_column(node: Node) -> tuple[int, int]:
    return node.start_point.row + 1, node.start_point.column + 1


def _c_declarator(node: Node | None) -> Iterator[Node]:
    """Follow the declared name through C-style function, pointer, and array syntax."""
    while node is not None:
        yield node
        inner = node.child_by_field_name("declarator")
        if inner is None and node.type in _C_WRAPPERS:
            inner = next(_named(node), None)
        if inner is None and node.type in {"qualified_identifier", "template_function"}:
            inner = node.child_by_field_name("name")
        node = inner


def _c_bindings(node: Node | None) -> Iterator[Node]:
    for part in _c_declarator(node):
        if part.type in _C_NAME:
            yield part
        elif part.type == "structured_binding_declarator":
            yield from (child for child in _named(part) if child.type == "identifier")


def _rust_binding(node: Node | None) -> Node | None:
    while node is not None and node.type in {"mut_pattern", "ref_pattern"}:
        node = next((child for child in _named(node) if child.type != "mutable_specifier"), None)
    return node if node is not None and node.type == "identifier" else None


def _rust_bindings(node: Node | None) -> Iterator[Node]:
    """Find binding patterns so a destructuring declaration can shadow outer names."""
    if node is None:
        return
    if node.type in {"identifier", "shorthand_field_identifier"}:
        yield node
    elif node.type == "field_pattern":
        binding = node.child_by_field_name("pattern") or node.child_by_field_name("name")
        yield from _rust_bindings(binding)
    elif node.type in {
        "mut_pattern", "ref_pattern", "reference_pattern", "captured_pattern",
        "tuple_pattern", "tuple_struct_pattern", "slice_pattern", "struct_pattern", "or_pattern",
    }:
        pattern_type = node.child_by_field_name("type")
        for child in _named(node):
            if child != pattern_type:
                yield from _rust_bindings(child)


def _parameters(node: Node, language: str) -> Iterator[tuple[int, Node]]:
    position = 0
    for parameter in _named(node):
        if language in _C_FAMILY:
            if parameter.type == "identifier":  # K&R C definition
                names = (parameter,)
            elif parameter.type in {
                "parameter_declaration", "optional_parameter_declaration",
                "variadic_parameter_declaration", "variadic_parameter",
            }:
                names = tuple(_c_bindings(parameter.child_by_field_name("declarator")))
            else:
                continue
        elif language == "rust":
            pattern = parameter.child_by_field_name("pattern")
            if parameter.type != "parameter" or (pattern is not None and pattern.type == "self"):
                continue
            name = _rust_binding(pattern)
            names = (name,) if name is not None else ()
        else:
            if parameter.type not in {"parameter_declaration", "variadic_parameter_declaration"}:
                continue
            names = tuple(parameter.children_by_field_name("name"))

        for name in names:
            position += 1
            yield position, name
        if not names:
            position += 1


def _plain_target(node: Node | None) -> Node | None:
    while node is not None and node.type == "parenthesized_expression":
        node = next(_named(node), None)
    if node is not None and node.type == "identifier" and not node.is_missing:
        return node
    return None


def _items(node: Node | None) -> tuple[Node, ...]:
    return tuple(_named(node)) if node is not None else ()


class _Extractor:
    def __init__(self, source: bytes, language: str):
        self.source = source
        self.language = language

    def text(self, node: Node) -> str:
        return self.source[node.start_byte:node.end_byte].decode("utf-8", errors="replace")

    def function(self, node: Node) -> Function | None:
        name = node.child_by_field_name("name")
        parameters = node.child_by_field_name("parameters")
        body = node.child_by_field_name("body")
        if self.language in _C_FAMILY:
            for part in _c_declarator(node.child_by_field_name("declarator")):
                if part.type in {"function_declarator", "abstract_function_declarator"}:
                    # For a function returning a function pointer, the innermost
                    # parameter list belongs to the actual definition.
                    parameters = part.child_by_field_name("parameters")
                elif part.type in _C_NAME or part.type == "operator_cast":
                    name = part
            roots = (
                child for child in _named(node)
                if child == body or child.type in {"field_initializer_list", "try_statement"}
            )
        else:
            roots = (body,) if body is not None else ()

        if name is None or name.is_missing or parameters is None:
            return None
        name_text = self.text(name)
        if name.type == "operator_cast":
            cast_type = name.child_by_field_name("type")
            if cast_type is None:
                return None
            type_end = parameters.start_byte
            name_text = " ".join(self.source[name.start_byte:type_end].decode(
                "utf-8", errors="replace"
            ).split())

        calls = []
        assignments = []
        excluded = _FUNCTION[self.language] | _ANONYMOUS_FUNCTION | {"macro_invocation"}
        for descendant in _walk(roots, excluded):
            if descendant.type == "call_expression":
                call = self.call(descendant)
                if call is not None:
                    calls.append(call)
            assignments.extend(self.assignments(descendant))

        return Function(
            name_text,
            *_line_column(node),
            node.end_point.row + 1,
            tuple(
                Parameter(self.text(binding), position, *_line_column(binding))
                for position, binding in _parameters(parameters, self.language)
                if not binding.is_missing
                and (self.language != "go" or self.text(binding) != "_")
            ),
            tuple(calls),
            tuple(sorted(assignments, key=lambda assignment: assignment.offset)),
        )

    def call(self, node: Node) -> Call | None:
        callee = node.child_by_field_name("function")
        arguments = node.child_by_field_name("arguments")
        if callee is None or callee.is_missing or arguments is None:
            return None
        return Call(
            self.text(callee),
            *_line_column(node),
            tuple(
                Argument(
                    self.text(argument), position, *_line_column(argument),
                    argument.start_byte, self.identifiers(argument),
                )
                for position, argument in enumerate(_named(arguments), start=1)
                if not argument.is_missing
            ),
        )

    def identifiers(self, node: Node | None) -> tuple[str, ...]:
        if node is None:
            return ()
        references: dict[str, None] = {}
        stack = [node]
        excluded = _FUNCTION[self.language] | _ANONYMOUS_FUNCTION | {
            "call_expression", "macro_invocation", "token_tree", "qualified_identifier",
            "scoped_identifier", "compound_statement", "block",
        }
        while stack:
            part = stack.pop()
            if part.type in excluded or part.is_missing:
                continue
            if part.type == "identifier":
                name = self.text(part)
                if self.language != "go" or name != "_":
                    references[name] = None
                continue
            ignored = {part.child_by_field_name(field) for field in _NON_VALUE_FIELDS}
            if part.type == "keyed_element":
                # A Go composite literal with a named type may use field labels.
                # Include keys only when the syntax identifies a map, array or slice.
                parent = part.parent
                literal = parent.parent if parent is not None else None
                literal_type = literal.child_by_field_name("type") if literal else None
                if literal_type is None or literal_type.type not in {
                    "map_type", "array_type", "slice_type",
                }:
                    ignored.add(part.child_by_field_name("key"))
            stack.extend(child for child in reversed(part.named_children) if child not in ignored)
        return tuple(references)

    def scope_end(self, node: Node) -> int:
        parent = node.parent
        while parent is not None:
            if parent.type in _SCOPE[self.language]:
                return parent.end_byte
            parent = parent.parent
        return 0

    def assignments(self, node: Node) -> Iterator[Assignment]:
        kind = node.type
        if kind in {"assignment_expression", "compound_assignment_expr"}:
            target = _plain_target(node.child_by_field_name("left"))
            if target is not None:
                name = self.text(target)
                identifiers = self.identifiers(node.child_by_field_name("right"))
                operator = node.child_by_field_name("operator")
                if operator is not None and operator.type != "=":
                    identifiers = tuple(dict.fromkeys((name, *identifiers)))
                yield Assignment(name, identifiers, node.end_byte, 0)
        elif self.language in _C_FAMILY:
            yield from self.c_declarations(node)
        elif self.language == "rust":
            yield from self.rust_assignments(node)
        else:
            yield from self.go_assignments(node)

    def rust_assignments(self, node: Node) -> Iterator[Assignment]:
        pattern = node.child_by_field_name("pattern")
        if pattern is None:
            return

        binding = None
        value = None
        offset = node.end_byte
        if node.type == "let_declaration":
            binding = _rust_binding(pattern)
            value = node.child_by_field_name("value")
            scope_end = self.scope_end(node)
        elif node.type == "for_expression":
            body = node.child_by_field_name("body")
            if body is None:
                return
            offset = body.start_byte
            scope_end = body.end_byte
        elif node.type == "let_condition":
            parent = node.parent
            if parent is not None and parent.type == "let_chain":
                parent = parent.parent
            if parent is None or parent.type not in {"if_expression", "while_expression"}:
                return
            body_field = "consequence" if parent.type == "if_expression" else "body"
            body = parent.child_by_field_name(body_field)
            if body is None:
                return
            # Later conditions in a let chain also see the binding.
            scope_end = body.end_byte
        else:
            return

        names = {
            self.text(name): self.identifiers(value) if name == binding else ()
            for name in _rust_bindings(pattern)
        }
        for name, identifiers in names.items():
            yield Assignment(name, identifiers, offset, scope_end)

    def c_declarations(self, node: Node) -> Iterator[Assignment]:
        kind = node.type
        if kind == "declaration":
            scope_end = self.scope_end(node)
            for declarator in node.children_by_field_name("declarator"):
                if declarator.type != "init_declarator":
                    operators = tuple(
                        part.type for part in _c_declarator(declarator)
                        if part.type in {
                            "function_declarator", "pointer_declarator",
                            "reference_declarator", "array_declarator",
                        }
                    )
                    if operators and operators[-1] == "function_declarator":
                        continue
                value = declarator.child_by_field_name("value") or node.child_by_field_name("value")
                offset = max(declarator.end_byte, value.end_byte) if value is not None else declarator.end_byte
                for binding in _c_bindings(declarator):
                    identifiers = (
                        self.identifiers(value)
                        if binding.parent.type != "structured_binding_declarator"
                        else ()
                    )
                    yield Assignment(self.text(binding), identifiers, offset, scope_end)
        elif kind in {"for_range_loop", "catch_clause"}:
            if kind == "for_range_loop":
                declarators = node.children_by_field_name("declarator")
            else:
                declarators = tuple(
                    child for parameter in _items(node.child_by_field_name("parameters"))
                    for child in parameter.children_by_field_name("declarator")
                )
            body = node.child_by_field_name("body")
            if body is not None:
                for declarator in declarators:
                    for binding in _c_bindings(declarator):
                        yield Assignment(self.text(binding), (), body.start_byte, body.end_byte)

    def go_assignments(self, node: Node) -> Iterator[Assignment]:
        kind = node.type
        scope_end = 0
        compound = False
        if kind == "var_spec":
            targets = tuple(node.children_by_field_name("name"))
            values = _items(node.child_by_field_name("value"))
            scope_end = self.scope_end(node)
        elif kind in {"short_var_declaration", "assignment_statement", "range_clause"}:
            targets = _items(node.child_by_field_name("left"))
            values = _items(node.child_by_field_name("right")) if kind != "range_clause" else ()
            operator = node.child_by_field_name("operator")
            compound = operator is not None and operator.type != "="
            if kind == "short_var_declaration" or (
                kind == "range_clause" and any(child.type == ":=" for child in node.children)
            ):
                scope_end = self.scope_end(node)
        else:
            return

        for position, target in enumerate(targets):
            binding = _plain_target(target)
            if binding is None or self.text(binding) == "_":
                continue
            name = self.text(binding)
            identifiers = self.identifiers(values[position]) if len(targets) == len(values) else ()
            if compound:
                identifiers = tuple(dict.fromkeys((name, *identifiers)))
            yield Assignment(name, identifiers, node.end_byte, scope_end)


def extract(root: Node, source: bytes, language: str) -> tuple[Function, ...]:
    """Collect function definitions and their locally owned syntax records."""
    extractor = _Extractor(source, language)
    functions = []
    for node in _walk((root,), {"macro_invocation"}):
        if node.type in _FUNCTION[language]:
            function = extractor.function(node)
            if function is not None:
                functions.append(function)
    return tuple(functions)
