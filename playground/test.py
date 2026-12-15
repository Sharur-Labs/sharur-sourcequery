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
    output.get_by_text("salutation.js:3", exact=True).click()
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

    count = 0
    assert project.locator("option").count() == 13
    for i in range(13):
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
            count += 1
        if i >= 6:
            assert output.text_content().count("greetings.") == 1
        if i == 1:
            preset.select_option(index=0)
            ready()
            expect(output).to_contain_text("caption-handoff")
            page.locator('[title="rules/navigation.sq"]').click()
            source.fill(source.input_value().replace("This helper adds the agenda prefix", "Edited label"))
            run.click()
            ready()
            expect(output).to_contain_text("Edited label")

    assert count == 76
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
