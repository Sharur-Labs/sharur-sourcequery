"""Assemble a self-contained site from the public example files and native worker."""
import base64
import gzip
import json
from pathlib import Path

root = Path(__file__).resolve().parents[1]
web = root / "playground"
build = root / "build/playground"
examples = root / "examples"
projects = []


def project(name, title, language, paths, hint, *queries):
    files = {path: (examples / name / path).read_text() for path in paths}
    parameter = {"agenda": "title", "lifecycle": "title", "input-greeting": "value"}.get(name, "name")
    projects.append(dict(title=title, language=language, files=files, hint=hint,
                         queries=[*queries, f"LOCATE ':{parameter}';", "OVERVIEW;",
                                  "OVERVIEW SUMMARY;", "SELECT path, language FROM files;"]))


project("forwarding", "Parameter forwarding", "JavaScript",
        ["compose.js", "salutation.js", "frame.js", "preview.js"],
        "Change compose.js to preview.js in the query to see the shorter path.",
        "TRACE PARAMETER 'name' IN 'greet'\n  FILE 'compose.js';",
        "DEFINITIONS 'greet';", "CALLS TO 'frame';",
        "CALLS FROM 'greet' FILE 'compose.js';", "LOCATE 'compose.js' LINE 5;",
        "OVERVIEW FILE 'compose.js';", "OVERVIEW LANGUAGE 'javascript' LIMIT 2 OFFSET 1;",
        "CALL TO 'frame';", "CALL FROM 'greet' FILE 'compose.js';")
project("agenda", "Agenda labels", "JavaScript + rules",
        ["agenda.js", "caption.js", "board.js", "rules/navigation.sq"],
        "Open rules/navigation.sq to see which two handoffs trigger the sequence label.",
        "TRACE PARAMETER 'title' IN 'buildCard';", "DEFINITIONS 'buildCard';",
        "LIFECYCLE FROM 'agenda.js' LINE 4 COLUMN 27\n  TO 'board.js' LINE 1 COLUMN 26;",
        "CALLS FROM 'buildCard';", "LOCATE 'agenda.js' LINE 5;")
project("lifecycle", "Return values", "JavaScript", ["app.js", "layout.js", "board.js", "rules/navigation.sq"],
        "Find the assignment and return in layout.js that trigger the caption-return label.",
        "LIFECYCLE FROM 'app.js' LINE 4 COLUMN 25\n  TO 'board.js' LINE 1 COLUMN 22;",
        "CALLS FROM 'publish';", "DEFINITIONS 'caption';")
project("java", "Imported formatter", "Java",
        ["demo/app/Greeter.java", "demo/format/Formatter.java"],
        "Follow the name through this.render to the imported Formatter class.",
        "TRACE PARAMETER 'name' IN 'greet';", "CALLS TO 'Formatter.display';",
        "DEFINITIONS 'render';")
project("rails", "Controller to service", "Ruby on Rails",
        ["app/controllers/greetings_controller.rb", "app/services/greeting_service.rb"],
        "Replace name with greeting in the query to follow a keyword argument.",
        "TRACE PARAMETER 'name' IN 'show'\n  TO 'format_message';",
        "CALLS FROM 'show';", "DEFINITIONS 'compose';")
project("csharp", "Named arguments", "C#", ["Greeter.cs", "Formatter.cs"],
        "Follow the recipient alias into the named argument in Formatter.Format.",
        "TRACE PARAMETER 'name' IN 'Welcome';", "CALLS TO 'Formatter.Format';",
        "DEFINITIONS 'Format';")
for ext, language in [("py", "Python"), ("ts", "TypeScript"), ("tsx", "TSX"),
                      ("go", "Go"), ("rs", "Rust"), ("c", "C"), ("cpp", "C++")]:
    project("greetings", "Greeting", language, [f"{ext}/greetings.{ext}"],
            "Rename the local alias in both places, then run the query again.",
            "TRACE PARAMETER 'name' IN 'greet';", "DEFINITIONS 'greet';",
            "CALLS TO 'display';", "CALLS FROM 'greet';")

# Keep the two input paths and their negative control in sync with the CLI tour.
tour = (examples / "input-greeting/tour.sql").read_text()
input_queries = ["\n".join(block.splitlines()[1:]) for block in tour.strip().split("\n\n")]
project("input-greeting", "Input greeting", "C + JavaScript", ["greet.c", "display.js"],
        "Compare the first two queries. Only the second argument receives the greeting name.",
        *input_queries)

deps = root / "build/deps"
notices = ["SQLite is in the public domain."]
for row in (root / "utils/grammars.lock").read_text().splitlines():
    dep, version, _ = row.split()
    notices.append(f"{dep} {version}\n\n" + (deps / dep / "LICENSE").read_text())
notices.append((deps / "tree-sitter/lib/src/unicode/LICENSE").read_text())
worker = (build / "engine.js").read_bytes() + b"\n" + (web / "worker.js").read_bytes()
data = {"projects": projects, "notices": "\n\n".join(notices)}
site = build / "site"
site.mkdir(exist_ok=True)
page = (web / "index.html").read_text().replace("/* CSS */", (web / "style.css").read_text())
page = page.replace("/* JS */", (web / "app.js").read_text())
page = page.replace("/* DATA */", json.dumps(data).replace("<", r"\u003c"))
page = page.replace("WORKER_BUNDLE", base64.b64encode(gzip.compress(worker, mtime=0)).decode())
(site / "index.html").write_text(page)

# The Sharur site embeds the component under its own header and typography.
# A first-party worker keeps both the UI and the site's script policy intact.
hosted = build / "component"
hosted.mkdir(exist_ok=True)
markup = page.split("<!-- component -->")[1].split("<!-- end component -->")[0]
template = "<style>" + (web / "style.css").read_text() + "</style>" + markup
(hosted / "playground.js").write_text(
    "(() => {\n"
    "const container = document.querySelector('sq-playground');\n"
    "container.attachShadow({mode:'open'}).innerHTML = " + json.dumps(template) + ";\n"
    "const data = " + json.dumps(data) + ";\n" + (web / "app.js").read_text() + "\n})();\n"
)
(hosted / "worker.js").write_bytes(
    (build / "hosted.js").read_bytes() + b"\n" + (web / "worker.js").read_bytes()
)
(hosted / "engine.wasm.gz").write_bytes(gzip.compress((build / "hosted.wasm").read_bytes(), mtime=0))
