import unittest

from sourcequery.flow import Flow, flows
from sourcequery.model import Argument, Assignment, Call, Function, Parameter
from sourcequery.parser import parse_file


def use(line, offset, text, *identifiers):
    argument = Argument(text, 1, line, 10, offset, identifiers)
    return Call("display", line, 3, (argument,))


class LocalFlowTest(unittest.TestCase):
    def test_direct_and_forwarded_arguments(self):
        title = Parameter("title", 1, 1, 13)
        suffix = Parameter("suffix", 2, 1, 20)
        direct = use(2, 38, "title", "title")
        indirect = use(5, 106, "heading", "heading")
        unrelated = use(6, 126, '"title"')
        function = Function(
            "render", 1, 1, 6, (title, suffix), (direct, indirect, unrelated),
            (
                Assignment("label", ("title",), 60, 0),
                Assignment("heading", ("label", "suffix"), 89, 0),
            ),
        )

        self.assertEqual(list(flows(function)), [
            Flow(title, direct, direct.arguments[0], ()),
            Flow(title, indirect, indirect.arguments[0], ("label", "heading")),
            Flow(suffix, indirect, indirect.arguments[0], ("heading",)),
        ])

    def test_assignments_take_effect_after_their_rhs(self):
        title = Parameter("title", 1, 1, 13)
        previous = use(3, 56, "copy", "copy")
        overwritten = use(4, 74, "copy", "copy")
        function = Function(
            "render", 1, 1, 4, (title,), (previous, overwritten),
            (Assignment("copy", ("title",), 40, 0), Assignment("copy", (), 62, 0)),
        )

        self.assertEqual(list(flows(function)), [
            Flow(title, previous, previous.arguments[0], ("copy",)),
        ])

    def test_shadowed_binding_expires_after_reassignment(self):
        title = Parameter("title", 1, 1, 13)
        subtitle = Parameter("subtitle", 2, 1, 20)
        outside = use(3, 52, "label", "label")
        shadowed = use(5, 84, "label", "label")
        inner = use(7, 118, "label", "label")
        restored = use(9, 132, "label", "label")
        function = Function(
            "render", 1, 1, 9, (title, subtitle), (outside, shadowed, inner, restored),
            (
                Assignment("label", ("title",), 40, 0),
                Assignment("label", (), 72, 124),
                Assignment("label", ("subtitle",), 106, 0),
            ),
        )

        self.assertEqual(list(flows(function)), [
            Flow(title, outside, outside.arguments[0], ("label",)),
            Flow(subtitle, inner, inner.arguments[0], ("label",)),
            Flow(title, restored, restored.arguments[0], ("label",)),
        ])

    def test_empty_inner_binding_shadows_parameter_until_boundary(self):
        title = Parameter("title", 1, 1, 13)
        shadowed = use(3, 57, "title", "title")
        restored = use(5, 80, "title", "title")
        function = Function(
            "render", 1, 1, 5, (title,), (shadowed, restored),
            (Assignment("title", (), 43, 80),),
        )

        self.assertEqual(list(flows(function)), [
            Flow(title, restored, restored.arguments[0], ()),
        ])

    def test_parallel_assignments_use_the_original_bindings(self):
        first = Parameter("first", 1, 1, 13)
        second = Parameter("second", 2, 1, 20)
        call = Call("display", 3, 3, (
            Argument("first", 1, 3, 10, 62, ("first",)),
            Argument("second", 2, 3, 17, 69, ("second",)),
        ))
        function = Function(
            "render", 1, 1, 3, (first, second), (call,),
            (Assignment("first", ("second",), 50, 0), Assignment("second", ("first",), 50, 0)),
        )

        self.assertEqual(list(flows(function)), [
            Flow(second, call, call.arguments[0], ("first",)),
            Flow(first, call, call.arguments[1], ("second",)),
        ])

    def test_shortest_alias_path_wins_in_assignments_and_arguments(self):
        title = Parameter("title", 1, 1, 13)
        combined = use(5, 106, "heading + label + heading", "heading", "label", "heading")
        direct = use(6, 146, "heading + title", "heading", "title")
        function = Function(
            "render", 1, 1, 6, (title,), (combined, direct),
            (
                Assignment("label", ("title",), 46, 0),
                Assignment("part", ("title",), 60, 0),
                Assignment("heading", ("label",), 68, 0),
                Assignment("label", ("part", "label"), 87, 0),
            ),
        )

        self.assertEqual(list(flows(function)), [
            Flow(title, combined, combined.arguments[0], ("label",)),
            Flow(title, direct, direct.arguments[0], ()),
        ])


class ParsedFlowTest(unittest.TestCase):
    def test_python_nested_keyword_argument_precedes_later_assignment(self):
        source = b"""\
def render(title, subtitle):
    label = title
    display(
        first=label,
        detail=format_text(text=label),
        change=(label := subtitle),
        final=label,
    )
"""
        parsed = parse_file("render.py", source, "python")
        self.assertFalse(parsed.has_errors)
        function, = parsed.functions
        outer, inner = function.calls
        results = list(flows(function))

        self.assertEqual([
            (result.parameter.name, result.call.callee, result.argument.text, result.via)
            for result in results
        ], [
            ("title", "display", "first=label", ("label",)),
            ("title", "format_text", "text=label", ("label",)),
            ("subtitle", "display", "change=(label := subtitle)", ()),
            ("subtitle", "display", "final=label", ("label",)),
        ])
        self.assertIs(results[0].call, outer)
        self.assertIs(results[1].call, inner)
        self.assertIs(results[1].argument, inner.arguments[0])

    def test_javascript_reassignment_preserves_outer_binding(self):
        source = b"""\
function render(title, subtitle) {
  let label = title;
  {
    let label = "draft";
    display(label);
    label = subtitle;
    label = formatText(label);
    display(label);
  }
  display(label);
}
"""
        parsed = parse_file("render.js", source, "javascript")
        self.assertFalse(parsed.has_errors)
        function, = parsed.functions

        self.assertEqual([
            (result.parameter.name, result.call.callee, result.call.line, result.via)
            for result in flows(function)
        ], [
            ("subtitle", "formatText", 7, ("label",)),
            ("title", "display", 10, ("label",)),
        ])

    def test_go_parallel_swap_reads_both_original_parameters(self):
        source = b"""\
package example

func render(first, second string) {
    first, second = second, first
    display(first, second)
}
"""
        parsed = parse_file("render.go", source, "go")
        self.assertFalse(parsed.has_errors)
        function, = parsed.functions

        self.assertEqual([
            (result.parameter.name, result.argument.position, result.argument.text, result.via)
            for result in flows(function)
        ], [
            ("second", 1, "first", ("first",)),
            ("first", 2, "second", ("second",)),
        ])
