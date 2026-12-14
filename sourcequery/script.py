"""Extract definitions, calls, and local assignments in Python and ECMAScript."""

from collections.abc import Iterator

from tree_sitter import Node

from .model import Argument, Assignment, Call, Function, Parameter

_PY_FUNCTIONS = {"function_definition", "lambda"}
_JS_FUNCTIONS = {
    "arrow_function", "function_declaration", "function_expression",
    "generator_function", "generator_function_declaration", "method_definition",
}
_FUNCTION_EXPRESSIONS = {"lambda", "arrow_function", "function_expression", "generator_function"}
_FUNCTION_BINDING_FIELDS = {
    "assignment": ("left", "right"),
    "assignment_expression": ("left", "right"),
    "variable_declarator": ("name", "value"),
    "field_definition": ("property", "value"),
    "public_field_definition": ("name", "value"),
    "pair": ("key", "value"),
}
_PY_LOCAL_PATTERNS = {"list_pattern", "tuple_pattern", "pattern_list", "expression_list"}
_JS_LOCAL_PATTERNS = {"array_pattern", "object_pattern", "rest_pattern"}
_PATTERN_BINDING_FIELDS = {
    "pair_pattern": "value", "assignment_pattern": "left", "object_assignment_pattern": "left",
}
_ASSIGNMENTS = {"assignment", "assignment_expression"}
_AUGMENTED_ASSIGNMENTS = {"augmented_assignment", "augmented_assignment_expression"}
_PARAMETER_WRAPPERS = {
    "typed_parameter", "rest_pattern", "list_splat_pattern", "dictionary_splat_pattern",
}
_JS_SCOPES = {"statement_block", "for_statement", "for_in_statement", "switch_body"}
_COMPREHENSIONS = {
    "list_comprehension", "dictionary_comprehension", "set_comprehension", "generator_expression",
}


def _walk(root: Node, *, stop_at: set[str] | None = None) -> Iterator[Node]:
    pending = [root]
    while pending:
        node = pending.pop()
        if stop_at is not None and node.type in stop_at:
            continue
        yield node
        pending.extend(reversed(node.named_children))


def _coordinates(node: Node) -> tuple[int, int]:
    return node.start_point.row + 1, node.start_point.column + 1


def _first_child(node: Node) -> Node | None:
    return next((child for child in node.named_children if child.type != "comment"), None)


def _unwrap_parentheses(node: Node) -> Node:
    while node.type == "parenthesized_expression":
        child = _first_child(node)
        if child is None:
            break
        node = child
    return node


class _ScriptExtractor:
    def __init__(self, source: bytes, python: bool):
        self.source = source
        self.python = python
        self.function_types = _PY_FUNCTIONS if python else _JS_FUNCTIONS
        self.call_types = {"call"} if python else {"call_expression", "new_expression"}
        if python:
            self.nested = self.function_types | {"class_definition"}
        else:
            self.nested = self.function_types | {
                "class", "class_declaration", "abstract_class_declaration",
            }

    def text(self, node: Node) -> str:
        return self.source[node.start_byte:node.end_byte].decode("utf-8", errors="replace")

    def named_function(self, node: Node) -> tuple[str, Node] | None:
        name = node.child_by_field_name("name")
        if node.type in _FUNCTION_EXPRESSIONS:
            wrapper = node
            parent = wrapper.parent
            while parent is not None and parent.type == "parenthesized_expression":
                wrapper = parent
                parent = wrapper.parent
            if parent is not None:
                binding = self.function_binding(parent, wrapper)
                if binding is not None:
                    return binding
        if name is None or name.is_missing:
            return None
        return self.property_name(name), node

    def function_binding(self, parent: Node, expression: Node) -> tuple[str, Node] | None:
        fields = _FUNCTION_BINDING_FIELDS.get(parent.type)
        if fields is not None:
            name_field, value_field = fields
            target = parent.child_by_field_name(name_field)
            if target is not None and parent.child_by_field_name(value_field) == expression:
                if target.type in {"attribute", "member_expression"}:
                    field = "attribute" if self.python else "property"
                    target = target.child_by_field_name(field)
                if target is not None and target.type in {
                    "identifier", "property_identifier", "private_property_identifier",
                    "string", "number", "computed_property_name",
                }:
                    return self.property_name(target), parent
        if parent.type == "export_statement" and expression.child_by_field_name("name") is None:
            if any(child.type == "default" for child in parent.children):
                return "default", parent
        return None

    def property_name(self, node: Node) -> str:
        if node.type == "computed_property_name":
            child = _first_child(node)
            if child is not None and child.type in {"string", "number"}:
                node = child
        text = self.text(node)
        return text[1:-1] if node.type == "string" else text

    def parameters(self, node: Node) -> tuple[Parameter, ...]:
        params = node.child_by_field_name("parameters")
        if params is None:
            single = node.child_by_field_name("parameter")
            if single is None or single.is_missing:
                return ()
            return (Parameter(self.text(single), 1, *_coordinates(single)),)

        records = []
        position = 0
        for param in params.named_children:
            if param.type in {"comment", "positional_separator", "keyword_separator"}:
                continue
            binder = self.parameter_binding(param)
            if binder is not None and binder.type == "this":
                continue
            position += 1
            if binder is not None and binder.type == "identifier" and not binder.is_missing:
                records.append(Parameter(self.text(binder), position, *_coordinates(binder)))
        return tuple(records)

    def parameter_binding(self, node: Node) -> Node | None:
        while node.type not in {"identifier", "this"}:
            if node.type in {"typed_default_parameter", "default_parameter"}:
                binding = node.child_by_field_name("name")
            elif node.type in {"required_parameter", "optional_parameter"}:
                binding = node.child_by_field_name("pattern")
            elif node.type == "assignment_pattern":
                binding = node.child_by_field_name("left")
            elif node.type in _PARAMETER_WRAPPERS:
                binding = _first_child(node)
            else:
                return None
            if binding is None:
                return None
            node = binding
        return node

    def identifiers(self, expr: Node | None, owner: Node) -> tuple[str, ...]:
        if expr is None:
            return ()
        names = {}
        pending = [expr]
        while pending:
            node = pending.pop()
            kind = node.type
            if kind in self.nested or kind in self.call_types or kind in _COMPREHENSIONS:
                continue
            if kind in {"identifier", "shorthand_property_identifier"}:
                names[self.text(node)] = None
            elif kind in {"attribute", "member_expression"}:
                obj = node.child_by_field_name("object")
                if obj is not None:
                    pending.append(obj)
            elif kind in _ASSIGNMENTS | {"keyword_argument", "named_expression"}:
                field = "value" if kind in {"keyword_argument", "named_expression"} else "right"
                value = node.child_by_field_name(field)
                if value is not None:
                    pending.append(value)
            elif kind in {"as_expression", "satisfies_expression"}:
                value = _first_child(node)
                if value is not None:
                    pending.append(value)
            elif kind in {"jsx_opening_element", "jsx_self_closing_element"}:
                pending.extend(reversed(node.children_by_field_name("attribute")))
            elif kind not in {"jsx_closing_element", "type", "type_annotation", "type_arguments"}:
                pending.extend(reversed(node.named_children))
        if self.python and names:
            for name in self.comprehension_bindings(owner):
                names.pop(name, None)
        return tuple(names)

    def comprehension_bindings(self, node: Node) -> Iterator[str]:
        parent = node.parent
        while parent is not None and parent.type not in self.nested:
            if parent.type in _COMPREHENSIONS:
                # The body follows every iteration clause at runtime. The
                # iterable and filters in a clause see earlier targets only.
                in_body = node == parent.child_by_field_name("body")
                for clause in parent.named_children:
                    if clause == node and not in_body:
                        break
                    if clause.type == "for_in_clause":
                        target = clause.child_by_field_name("left")
                        if target is not None:
                            yield from (self.text(name) for name in self.local_bindings(target))
            node, parent = parent, parent.parent

    def call(self, node: Node) -> Call | None:
        field = "constructor" if node.type == "new_expression" else "function"
        callee = node.child_by_field_name(field)
        if callee is None or callee.is_missing:
            return None
        args = node.child_by_field_name("arguments")
        values = []
        if args is not None:
            children = args.named_children if args.type in {"argument_list", "arguments"} else (args,)
            for child in children:
                if child.type != "comment" and not child.is_missing:
                    values.append(Argument(
                        self.text(child), len(values) + 1, *_coordinates(child),
                        child.start_byte, self.identifiers(child, node),
                    ))
        return Call(self.text(callee), *_coordinates(node), tuple(values))

    def local_bindings(self, target: Node) -> Iterator[Node]:
        node = _unwrap_parentheses(target)
        kind = node.type
        if kind in {"identifier", "shorthand_property_identifier_pattern"} and not node.is_missing:
            yield node
        elif kind in (_PY_LOCAL_PATTERNS | _JS_LOCAL_PATTERNS):
            for child in node.named_children:
                yield from self.local_bindings(child)
        elif kind in _PATTERN_BINDING_FIELDS:
            child = node.child_by_field_name(_PATTERN_BINDING_FIELDS[kind])
            if child is not None:
                yield from self.local_bindings(child)
        elif kind == "list_splat_pattern":
            child = _first_child(node)
            if child is not None:
                yield from self.local_bindings(child)

    def assignment(self, node: Node) -> Iterator[Assignment]:
        kind = node.type
        owner = node
        scope_end = 0
        augmented = kind in _AUGMENTED_ASSIGNMENTS or kind == "update_expression"
        if kind == "variable_declarator":
            target = node.child_by_field_name("name")
            value = node.child_by_field_name("value")
            declaration = node.parent
            if declaration is not None and declaration.type == "lexical_declaration":
                scope = declaration.parent
                while scope is not None and scope.type not in _JS_SCOPES:
                    scope = scope.parent
                if scope is not None:
                    scope_end = scope.end_byte
            elif value is None:
                return
        elif kind == "named_expression":
            target = node.child_by_field_name("name")
            value = node.child_by_field_name("value")
        elif kind == "update_expression":
            target = node.child_by_field_name("argument")
            value = None
        elif kind in _ASSIGNMENTS or kind in _AUGMENTED_ASSIGNMENTS:
            target = node.child_by_field_name("left")
            value = node.child_by_field_name("right")
            if value is None:
                return
            while value is not None and value.type == "assignment":
                value = value.child_by_field_name("right")
            while owner.parent is not None and owner.parent.type == "assignment":
                owner = owner.parent
        elif kind == "delete_statement":
            target = _first_child(node)
            value = None
        else:
            return
        if target is None:
            return
        simple = _unwrap_parentheses(target).type == "identifier"
        references = self.identifiers(value, node) if simple else ()
        for name in self.local_bindings(target):
            text = self.text(name)
            inputs = (text, *references) if augmented and text not in references else references
            yield Assignment(text, inputs, owner.end_byte, scope_end)

    def iteration_or_handler_bindings(self, node: Node) -> Iterator[Assignment]:
        kind = node.type
        scope_end = 0
        if kind == "for_in_statement" or (kind == "for_statement" and self.python):
            target = node.child_by_field_name("left")
            start_from = node.child_by_field_name("right")
            declaration = node.child_by_field_name("kind")
            if declaration is not None and declaration.type in {"let", "const"}:
                # Lexical loop variables also shadow outer names in the iterable.
                scope_end = node.end_byte
                start_from = target
        elif kind == "catch_clause":
            target = node.child_by_field_name("parameter")
            start_from = target
            scope_end = node.end_byte
        elif kind == "except_clause":
            value = node.child_by_field_name("value")
            if value is None or value.type != "as_pattern":
                return
            alias = value.child_by_field_name("alias")
            target = _first_child(alias) if alias is not None else None
            start_from = value
        else:
            return
        if target is not None and start_from is not None:
            for name in self.local_bindings(target):
                yield Assignment(self.text(name), (), start_from.end_byte, scope_end)

    def function(self, node: Node) -> Function | None:
        body = node.child_by_field_name("body")
        definition = self.named_function(node)
        if definition is None or body is None or body.is_missing:
            return None
        name, start = definition
        calls = []
        assignments = []
        for child in _walk(body, stop_at=self.nested):
            if child.type in self.call_types:
                call = self.call(child)
                if call is not None:
                    calls.append(call)
            else:
                assignments.extend(self.assignment(child))
                assignments.extend(self.iteration_or_handler_bindings(child))
        assignments.sort(key=lambda item: item.offset)
        return Function(
            name, *_coordinates(start), node.end_point.row + 1,
            self.parameters(node), tuple(calls), tuple(assignments),
        )


def extract(root: Node, source: bytes, language: str) -> tuple[Function, ...]:
    extractor = _ScriptExtractor(source, python=language == "python")
    functions = []
    for node in _walk(root):
        if node.type in extractor.function_types:
            function = extractor.function(node)
            if function is not None:
                functions.append(function)
    return tuple(functions)
