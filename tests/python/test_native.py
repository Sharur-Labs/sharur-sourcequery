import unittest

from sourcequery.parser import parse_file


def parse(language, source):
    result = parse_file("fixture", source.encode("utf-8"), language)
    if result.has_errors:
        raise AssertionError(f"Invalid {language} fixture")
    return result.functions


def parameters(function):
    return [(parameter.name, parameter.position) for parameter in function.parameters]


def calls(function):
    return [
        (call.callee, [(arg.text, arg.identifiers) for arg in call.arguments])
        for call in function.calls
    ]


def shadowed_calls(function, name):
    shadows = [a for a in function.assignments if a.name == name and not a.identifiers]
    return [
        call.callee for call in function.calls
        if any(
            shadow.offset <= arg.offset < shadow.scope_end
            for shadow in shadows for arg in call.arguments if name in arg.identifiers
        )
    ]


class NativeExtractionTests(unittest.TestCase):
    def test_c_declarators_parameter_slots_and_calls(self):
        noop, factory, arrange = parse("c", """\
void noop(void) {}
int (*factory(int seed))(int unused) { return 0; }
int arrange(int first, int, int *second, int array[], void (*visit)(int)) {
    int copy = first, *reference = second;
    copy += array[0];
    report(copy, *reference, /* keep no argument slot */ (*visit)(first));
    return 0;
}
""")
        self.assertEqual([], parameters(noop))
        self.assertEqual([("seed", 1)], parameters(factory))
        self.assertEqual(
            [("first", 1), ("second", 3), ("array", 4), ("visit", 5)],
            parameters(arrange),
        )
        self.assertEqual(
            [
                ("report", [("copy", ("copy",)), ("*reference", ("reference",)),
                            ("(*visit)(first)", ())]),
                ("(*visit)", [("first", ("first",))]),
            ],
            calls(arrange),
        )
        self.assertEqual(
            [("copy", ("first",)), ("reference", ("second",)), ("copy", ("copy", "array"))],
            [(a.name, a.identifiers) for a in arrange.assignments],
        )
        self.assertGreater(arrange.assignments[0].scope_end, arrange.assignments[0].offset)
        self.assertEqual(0, arrange.assignments[-1].scope_end)

    def test_c_shadow_lifetime_and_byte_columns(self):
        source = """\
void update(int value) {
  { int value; /* é */ log(value); }
  log(value);
}
"""
        update, = parse("c", source)
        shadow, = update.assignments
        self.assertEqual(("value", ()), (shadow.name, shadow.identifiers))
        first, second = update.calls
        self.assertEqual(3, second.line)
        self.assertEqual(2, first.line)
        self.assertEqual(len("  { int value; /* é */ ".encode()) + 1, first.column)
        self.assertLess(first.arguments[0].offset, shadow.scope_end)
        self.assertLess(shadow.scope_end, second.arguments[0].offset)

    def test_cpp_methods_wrappers_and_nested_lambda(self):
        constructor, destructor, convert, update = parse("cpp", """\
namespace sample {
struct Toy {
    Toy(int value) : counter(adjust(value)) {}
    ~Toy() {}
    operator bool() const { return true; }
    void update(int &value, int fallback=0) {
        auto copy = value;
        if (int selected = fallback) apply(selected);
        auto nested = [copy](int inner) { hidden(inner, copy); };
        this->display(copy);
        sample::adjust<int>(value);
    }
    int counter;
};
}
""")
        self.assertEqual(["Toy", "~Toy", "operator bool", "update"], [
            constructor.name, destructor.name, convert.name, update.name,
        ])
        self.assertEqual([("adjust", [("value", ("value",))])], calls(constructor))
        self.assertEqual([("value", 1), ("fallback", 2)], parameters(update))
        self.assertEqual(
            [
                ("apply", [("selected", ("selected",))]),
                ("this->display", [("copy", ("copy",))]),
                ("sample::adjust<int>", [("value", ("value",))]),
            ],
            calls(update),
        )
        selected = next(a for a in update.assignments if a.name == "selected")
        self.assertEqual(("fallback",), selected.identifiers)
        self.assertLess(update.calls[0].arguments[0].offset, selected.scope_end)
        self.assertLess(selected.scope_end, update.calls[1].arguments[0].offset)

    def test_rust_receivers_patterns_and_nested_function_ownership(self):
        change, nested = parse("rust", """\
impl Toy {
    fn change(self: Box<Self>, mut value: i32, _: i32, ref fallback: i32) {
        fn nested(input: i32) { print(input); }
        let mut copy = value;
        let ref mut alias = copy;
        self.display::<i32>(*alias);
        copy = fallback;
        log(copy, nested(value));
        let (alias, other) = point();
        log(alias);
        let callback = |input| hidden(input);
    }
}
""")
        self.assertEqual([("value", 1), ("fallback", 3)], parameters(change))
        self.assertEqual([("input", 1)], parameters(nested))
        self.assertEqual([("print", [("input", ("input",))])], calls(nested))
        self.assertEqual(
            [
                ("self.display::<i32>", [("*alias", ("alias",))]),
                ("log", [("copy", ("copy",)), ("nested(value)", ())]),
                ("nested", [("value", ("value",))]),
                ("point", []),
                ("log", [("alias", ("alias",))]),
            ],
            calls(change),
        )
        self.assertEqual(
            [
                ("copy", ("value",)), ("alias", ("copy",)), ("copy", ("fallback",)),
                ("alias", ()), ("other", ()), ("callback", ()),
            ],
            [(a.name, a.identifiers) for a in change.assignments],
        )

    def test_rust_pattern_shadows_expire_after_control_flow_body(self):
        run, = parse("rust", """\
fn run(x: i32) {
    for (x, _) in pairs(x) {
        loop_body(x);
    }
    if let Some(x) = lookup(x) {
        if_body(x);
    } else {
        else_body(x);
    }
    while let Some(x) = next(x) {
        while_body(x);
    }
    after(x);
}
""")
        self.assertEqual(
            ["loop_body", "if_body", "while_body"],
            shadowed_calls(run, "x"),
        )

    def test_rust_let_chain_shadows_later_conditions_and_success_body(self):
        run, = parse("rust", """\
fn run(x: i32) {
    if before_binding(x) && let First(x) | Second(x) = lookup(x) && after_binding(x) {
        if_body(x);
    } else {
        else_body(x);
    }
    after(x);
}
""")
        self.assertEqual(["after_binding", "if_body"], shadowed_calls(run, "x"))
        self.assertEqual(1, len(run.assignments))

    def test_go_grouped_parameters_parallel_assignments_and_scope(self):
        record, = parse("go", """\
package sample
func (toy *Toy) Record(left, right int, _ string, names ...string) {
    first, second := left, right
    first, second = second, first
    if spare := second; check(spare) { toy.Record(first, second, "x", names...) }
    var copy, spare = first, second
    var shadow int
    {
        copy := spare
        show(Record{Field: copy})
    }
    defer show(copy, spare)
    callback := func(value int) { hidden(value) }
}
""")
        self.assertEqual([("left", 1), ("right", 2), ("names", 4)], parameters(record))
        self.assertEqual(
            [
                ("check", [("spare", ("spare",))]),
                ("toy.Record", [
                    ("first", ("first",)), ("second", ("second",)),
                    ('"x"', ()), ("names...", ("names",)),
                ]),
                ("show", [("Record{Field: copy}", ("copy",))]),
                ("show", [("copy", ("copy",)), ("spare", ("spare",))]),
            ],
            calls(record),
        )
        first, second, new_first, new_second, if_spare, copy, spare, shadow, inner_copy, callback = (
            record.assignments
        )
        self.assertEqual(("first", ("left",)), (first.name, first.identifiers))
        self.assertEqual(("second", ("right",)), (second.name, second.identifiers))
        self.assertEqual(("first", ("second",)), (new_first.name, new_first.identifiers))
        self.assertEqual(("second", ("first",)), (new_second.name, new_second.identifiers))
        self.assertEqual(new_first.offset, new_second.offset)
        self.assertEqual("shadow", shadow.name)
        self.assertEqual((), shadow.identifiers)
        self.assertEqual("callback", callback.name)
        self.assertLess(if_spare.scope_end, spare.offset)
        self.assertLess(inner_copy.scope_end, record.calls[-1].arguments[0].offset)
        self.assertGreater(copy.scope_end, inner_copy.scope_end)


if __name__ == "__main__":
    unittest.main()
