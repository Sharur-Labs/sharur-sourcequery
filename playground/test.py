"""Run the built page offline, with no credentials or remote assets."""
import os
from pathlib import Path

from playwright.sync_api import expect, sync_playwright


def exercise(browser):
    page = browser.new_page(offline=True)
    errors, requests = [], []
    page.on("pageerror", lambda err: errors.append(str(err)))
    page.on("request", lambda req: requests.append(req.url) if req.url.startswith("http") else None)
    page.set_content(Path("build/playground/site/index.html").read_text())
    output, run = page.locator("#output"), page.locator("#run")
    query, source = page.locator("#query"), page.locator("#source")
    project, preset = page.locator("#project"), page.locator("#preset")

    def ready():
        expect(run).to_be_enabled(timeout=20000)
        expect(page.locator("#timing")).to_contain_text("Done")
        assert output.text_content().strip()

    ready()
    expect(output).to_contain_text("addSalutation(person)")
    expect(output).to_contain_text("assigned recipient at compose.js:4:11")
    expect(output).to_contain_text("argument at compose.js:5:26 → parameter person at salutation.js:3:31")
    query.fill("TRACE PARAMETER 'person' IN 'addSalutation';")
    run.click()
    ready()
    expect(output).to_contain_text("from greet argument 1: recipient at compose.js:5:26")
    output.get_by_text("compose.js:5:26", exact=True).click()
    expect(source).to_have_attribute("aria-label", "Edit compose.js")
    output.get_by_text("salutation.js:3:31", exact=True).click()
    expect(source).to_have_attribute("aria-label", "Edit salutation.js")
    source.fill(source.input_value().replace("message", "greeting"))
    source.press("Control+Enter")
    ready()
    expect(output).to_contain_text("via greeting")
    query.fill("SELECT missing FROM files")
    run.click()
    expect(page.locator("#timing")).to_have_text("Query error")
    query.fill("SELECT 'hello, browser' AS greeting")
    run.click()
    ready()
    expect(output).to_contain_text("hello, browser")
    page.on("dialog", lambda prompt: prompt.accept())
    page.locator("#reset").click()
    ready()
    expect(output).to_contain_text("via message")

    # Check the bundled engine after editing a file in the offline filesystem.
    source.fill("function view(key) { const o = new Map(); return o[key] || location.href; }")
    query.fill("SELECT p.name, b.factory FROM property_reads p "
               "JOIN bracket_sites b ON p.function_id = b.function_id")
    run.click()
    ready()
    expect(output).to_contain_text("location.href")
    expect(output).to_contain_text("new Map()")
    page.locator("#reset").click()
    ready()

    query.fill("OV")
    query.press("Tab")
    expect(query).to_have_value("OVERVIEW")
    query.press("Control+Enter")
    ready()
    expect(output).to_contain_text("function_name")
    expect(output).to_contain_text("(name)")
    query.fill("OVERVIEW S")
    query.press("Tab")
    expect(query).to_have_value("OVERVIEW SUMMARY")
    query.press("Control+Enter")
    ready()
    expect(output).to_contain_text("files_with_parse_errors")
    query.fill("unfinished")
    query.press("Alt+ArrowUp")
    expect(query).to_have_value("OVERVIEW SUMMARY")
    query.press("Alt+ArrowDown")
    expect(query).to_have_value("unfinished")
    query.fill("CALL")
    query.press("Tab")
    suggestions = page.locator("#query-suggestions")
    expect(suggestions).to_be_visible()
    query.press("ArrowDown")
    query.press("Enter")
    expect(query).to_have_value("CALLS")
    query.fill("CALL")
    query.press("Tab")
    expect(suggestions).to_be_visible()
    query.press("Escape")
    expect(suggestions).to_be_hidden()
    query.press("Tab")
    expect(run).to_be_focused()
    source.fill(source.input_value().replace("greet", "welcomeGuest"))
    query.fill("/* café 🌱 */ DEFINITIONS 'wel")
    query.press("Tab")
    expect(query).to_have_value("/* café 🌱 */ DEFINITIONS 'welcomeGuest'")
    query.fill("LOCATE ':na")
    query.press("Tab")
    expect(query).to_have_value("LOCATE ':name'")
    query.press("Control+Enter")
    ready()
    expect(output).to_contain_text("recipient")
    expect(output).to_contain_text("welcomeGuest")
    position = page.locator("#position")
    for text, coordinates in [
        ("function f(café, x) {}", "Ln 1, Col 19"),
        ("function f(café,\n  /* 🌱 */ x) {}", "Ln 2, Col 14"),
    ]:
        source.fill(text)
        source.evaluate("el => { const offset = el.value.indexOf('x'); el.setSelectionRange(offset, offset); }")
        expect(position).to_have_text(coordinates)
    # A path longer than v0.1.1's 16-hop ceiling must reach the last call.
    source.fill("\n".join(f"function hop{i}(x) {{ return hop{i+1}(x); }}" for i in range(24))
                + "\nfunction hop24(x) { return x; }")
    trace = "TRACE PARAMETER 'x' IN 'hop0'"
    query.fill(trace)
    query.press("Control+Enter")
    ready()
    expect(output).to_contain_text("hop24(x)")
    for suffix in [" DEPTH 2", " LIMIT 1"]:
        query.fill(trace + suffix)
        run.click()
        expect(page.locator("#timing")).to_have_text("Query error")
    page.locator("#reset").click()
    ready()

    count = 0
    assert project.locator("option").count() == 14
    for i in range(14):
        project.select_option(index=i)
        ready()
        print(page.locator("#project-name").inner_text(), flush=True)
        options = preset.locator("option")
        assert options.all_text_contents() == [
            " ".join(text.split()) for text in page.locator("#guide-examples button").all_text_contents()
        ]
        expect(preset).to_have_js_property("selectedIndex", -1)
        for j in range(options.count()):
            preset.select_option(index=j)
            ready()
            expect(preset).to_have_js_property("selectedIndex", -1)
            if options.nth(j).inner_text().startswith("LOCATE ':"):
                expect(output).to_contain_text("argument_position")
                assert len(output.text_content().splitlines()) >= 3
            if i == 13 and j < 3:
                expect(output).to_contain_text("not observed" if j == 1 else "reached")
            if i == 2 and j == 0:
                expect(output).to_contain_text("caption-return")
            count += 1
        if 6 <= i < 13:
            assert output.text_content().count("greetings.") == 1
        if i == 1:
            preset.select_option(index=0)
            ready()
            expect(output).to_contain_text("caption-handoff")
            expect(output).to_contain_text("caption-sequence")
            expect(output).to_contain_text("agenda-title-input")
            page.locator('[title="rules/navigation.sq"]').click()
            source.fill(source.input_value().replace("This helper adds the agenda prefix", "Edited label"))
            run.click()
            ready()
            expect(output).to_contain_text("Edited label")

    assert count == 113
    page.locator("#guide").click()
    page.locator("#guide-examples button").first.click()
    ready()
    for width in [360, 768, 1440]:
        page.set_viewport_size({"width": width, "height": 800})
        assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    assert not requests, requests
    assert not errors, errors
    print(f"Passed {count} presets plus edits, rules, recovery and viewport checks")


if __name__ == "__main__":
    with sync_playwright() as api:
        browser = api.chromium.launch(executable_path=os.getenv("CHROMIUM"))
        exercise(browser)
        browser.close()
