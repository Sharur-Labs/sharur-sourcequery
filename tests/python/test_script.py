import unittest

from sourcequery.model import Assignment, Parameter
from sourcequery.parser import LANGUAGES, parse_file


def parse(source: str, path: str):
    suffix = "." + path.rsplit(".", 1)[1]
    return parse_file(path, source.encode("utf-8"), LANGUAGES[suffix])


class PythonExtractionTests(unittest.TestCase):
    def test_parameters_calls_and_aliases(self):
        source = (
            "class Labels:\n"
            "    @classmethod\n"
            "    async def show(cls, café: str, /, count=1, *parts, flag=True, **options):\n"
            "        alias: str = café\n"
            "        alias += count\n"
            "        render(alias, field=cls.field, *parts, **options, label=make_label(flag))\n"
            "        del alias\n"
            "        café = 'unknown'\n"
        )
        file = parse(source, "examples/labels.py")
        (show,) = file.functions
        self.assertEqual((file.path, file.language, file.has_errors), ("examples/labels.py", "python", False))
        self.assertEqual((show.name, show.line, show.column, show.end_line), ("show", 3, 5, 8))
        self.assertEqual([(p.name, p.position) for p in show.parameters], [
            ("cls", 1), ("café", 2), ("count", 3), ("parts", 4), ("flag", 5), ("options", 6),
        ])
        self.assertEqual(show.parameters[1], Parameter("café", 2, 3, 25))
        call, nested = show.calls
        self.assertEqual((call.callee, call.line, call.column), ("render", 6, 9))
        self.assertEqual(
            [(arg.position, arg.text, arg.identifiers) for arg in call.arguments],
            [
                (1, "alias", ("alias",)), (2, "field=cls.field", ("cls",)),
                (3, "*parts", ("parts",)), (4, "**options", ("options",)),
                (5, "label=make_label(flag)", ()),
            ],
        )
        self.assertEqual(nested.arguments[0].identifiers, ("flag",))
        self.assertEqual(show.assignments[0], Assignment(
            "alias", ("café",), len(source.splitlines(keepends=True)[0:3][0].encode())
            + sum(len(line.encode()) for line in source.splitlines(keepends=True)[1:3])
            + len(source.splitlines()[3].encode()), 0,
        ))
        self.assertEqual([(item.name, item.identifiers) for item in show.assignments[1:]], [
            ("alias", ("alias", "count")), ("alias", ()), ("café", ()),
        ])

    def test_nested_functions_and_comprehension_bindings(self):
        file = parse(
            "def outer(label):\n"
            "    def inner(item):\n"
            "        display(item)\n"
            "    named = lambda value: format(value)\n"
            "    render(lambda label: hidden(label))\n"
            "    render([label for label in labels])\n"
            "    show(f'{label}')\n",
            "example.py",
        )
        outer, inner, named = file.functions
        self.assertEqual([fn.name for fn in file.functions], ["outer", "inner", "named"])
        self.assertEqual([call.callee for call in outer.calls], ["render", "render", "show"])
        self.assertEqual([call.arguments[0].identifiers for call in outer.calls], [(), (), ("label",)])
        self.assertEqual([call.callee for call in inner.calls], ["display"])
        self.assertEqual([call.callee for call in named.calls], ["format"])

    def test_byte_columns_and_offsets(self):
        source = "def show(label):\n    render('é', label)\n"
        (function,) = parse(source, "example.py").functions
        arg = function.calls[0].arguments[1]
        self.assertEqual((arg.line, arg.column), (2, 18))
        self.assertEqual(arg.offset, source.encode().index(b"label", len(b"def show(label):")))

    def test_recovers_from_invalid_syntax(self):
        file = parse("def valid(label):\n    render(label)\n\ndef bad(\n", "example.py")
        self.assertTrue(file.has_errors)
        self.assertEqual([fn.name for fn in file.functions], ["valid"])

    def test_comprehension_iterations_shadow_only_inside_comprehension(self):
        file = parse(
            "def show(label, accent):\n"
            "    [draw(label, accent) for label in labels(label) for item in items(label)]\n"
            "    draw(label)\n",
            "example.py",
        )
        (function,) = file.functions
        draw_in, labels, items, draw_out = function.calls
        self.assertEqual([arg.identifiers for arg in draw_in.arguments], [(), ("accent",)])
        self.assertEqual(labels.arguments[0].identifiers, ("label",))
        self.assertEqual(items.arguments[0].identifiers, ())
        self.assertEqual(draw_out.arguments[0].identifiers, ("label",))
        self.assertEqual(function.assignments, ())

    def test_loop_and_exception_targets_overwrite_function_locals(self):
        source = (
            "def show(label, error):\n"
            "    for label, accent in labels(label):\n"
            "        draw(label)\n"
            "    try:\n"
            "        draw(error)\n"
            "    except ValueError as error:\n"
            "        draw(error)\n"
        )
        (function,) = parse(source, "example.py").functions
        label, accent, error = function.assignments
        loop_offset = source.index(":\n", source.index(" in labels"))
        except_offset = source.index(":\n", source.index(" as error"))
        self.assertEqual(label, Assignment("label", (), loop_offset, 0))
        self.assertEqual(accent, Assignment("accent", (), loop_offset, 0))
        self.assertEqual(error, Assignment("error", (), except_offset, 0))
        self.assertLess(function.calls[0].arguments[0].offset, loop_offset)
        self.assertLess(loop_offset, function.calls[1].arguments[0].offset)


class ECMAScriptExtractionTests(unittest.TestCase):
    def test_javascript_methods_and_bound_functions(self):
        file = parse(
            "export default ({color}, caption) => draw({ color: caption, caption });\n"
            "export const make = (label, ...items) => upload(label, ...items);\n"
            "class Labels {\n"
            "  show(caption) { const icon = new Icons.Photo(caption); return this.draw(icon); }\n"
            "  draw = caption => display(caption);\n"
            "}\n"
            "const tools = { show: caption => print(caption) };\n"
            "exports.format = function(label) { return format(label); }\n",
            "example.js",
        )
        default, make, method, field, prop, bound = file.functions
        self.assertEqual([fn.name for fn in file.functions], ["default", "make", "show", "draw", "show", "format"])
        self.assertEqual([(p.name, p.position) for p in default.parameters], [("caption", 2)])
        self.assertEqual(default.calls[0].arguments[0].identifiers, ("caption",))
        self.assertEqual([(p.name, p.position) for p in make.parameters], [("label", 1), ("items", 2)])
        self.assertEqual(make.calls[0].arguments[1].identifiers, ("items",))
        self.assertEqual([call.callee for call in method.calls], ["Icons.Photo", "this.draw"])
        self.assertEqual([fn.calls[0].callee for fn in (field, prop, bound)], ["display", "print", "format"])

    def test_javascript_lexical_shadowing_and_updates(self):
        source = (
            "function show(label) {\n"
            "  let x = label;\n"
            "  { let x; draw(x); }\n"
            "  x += label;\n"
            "  x++;\n"
            "  x = 'caption';\n"
            "  draw(x);\n"
            "}\n"
        )
        (function,) = parse(source, "example.js").functions
        plain, nested, plus, update, kill = function.assignments
        self.assertEqual(plain, Assignment("x", ("label",), source.index("label;") + len("label"), source.rindex("}") + 1))
        self.assertEqual(nested, Assignment("x", (), source.index("x; draw") + 1, source.index("}") + 1))
        self.assertEqual([item.identifiers for item in (plus, update, kill)], [("x", "label"), ("x",), ()])
        self.assertEqual([item.scope_end for item in (plus, update, kill)], [0, 0, 0])

    def test_javascript_lexical_loop_and_catch_shadowing(self):
        source = (
            "function show(label, accent) {\n"
            "  for (const label of labels) { draw(label, accent); }\n"
            "  draw(label);\n"
            "  try { draw(label); } catch ({color: label}) { draw(label); }\n"
            "  draw(label);\n"
            "}\n"
        )
        (function,) = parse(source, "example.js").functions
        loop, catch = function.assignments
        self.assertEqual(loop, Assignment(
            "label", (), source.index(" of labels"), source.index("}") + 1,
        ))
        self.assertEqual(catch, Assignment(
            "label", (), source.index("})") + 1, source.index("}\n  draw", source.index("catch")) + 1,
        ))
        loop_call, after_loop, try_call, catch_call, after_catch = function.calls
        self.assertLess(loop.offset, loop_call.arguments[0].offset)
        self.assertLess(loop_call.arguments[0].offset, loop.scope_end)
        self.assertLess(loop.scope_end, after_loop.arguments[0].offset)
        self.assertLess(try_call.arguments[0].offset, catch.offset)
        self.assertLess(catch.offset, catch_call.arguments[0].offset)
        self.assertLess(catch_call.arguments[0].offset, catch.scope_end)
        self.assertLess(catch.scope_end, after_catch.arguments[0].offset)

    def test_typescript_and_tsx_are_distinct(self):
        file = parse(
            "type Caption = string;\n"
            "export function paint(caption: Caption): string;\n"
            "export function paint(caption: Caption, color?: string): string {\n"
            "  return factory(<Caption>caption, color!, caption as Caption);\n"
            "}\n",
            "picture.ts",
        )
        self.assertEqual((file.language, file.has_errors), ("typescript", False))
        (paint,) = file.functions
        self.assertEqual([p.name for p in paint.parameters], ["caption", "color"])
        self.assertEqual([arg.identifiers for arg in paint.calls[0].arguments], [("caption",), ("color",), ("caption",)])
        file = parse(
            "export const render = (title: string) => show(<Label title={title}>{title}</Label>);\n",
            "picture.tsx",
        )
        self.assertEqual((file.language, file.has_errors), ("tsx", False))
        (render,) = file.functions
        self.assertEqual(render.calls[0].arguments[0].identifiers, ("title",))


if __name__ == "__main__":
    unittest.main()
