# Browser playground

The page calls the same C++ `sq::run` as the CLI, using an in-memory
directory in a Web Worker. Each run replaces the example files and executes
one `-q` statement. The worker stops after 15 seconds so a large query can
be retried without reloading the page. Edits live in memory until refresh.
Only the example paths listed in `bundle.py` are packaged.

## Query editor

Tab calls the native completion engine with the current files and query.
Choose a suggestion with the arrow keys and Enter. Escape dismisses the
list. Tab again or Shift+Tab moves focus out of the editor. Alt+Up and
Alt+Down recall queries for the current example, including multiline
statements. The history holds the last 100 entries in memory.

The **Input greeting** example uses the C and JavaScript files and the
three LIFECYCLE queries from the CLI tour. The second query is a negative
control. All examples include parameter lookup, signatures and summary
counts. Start with **Parameter forwarding** for pagination and CALL aliases.

## Build and test

Use Emscripten 3.1.69, Python 3.10+, Bash, GNU Make 4.3+, curl, sha256sum and tar.
The build uses the repository's pinned grammars and the checksum-verified
SQLite amalgamation in the better-sqlite3 source archive. It does not run
npm package scripts.

```sh
playground/build.sh
python3 -m pip install playwright==1.55.0
python3 -m playwright install chromium
python3 playground/test.py
```

To use an installed Chromium, set `CHROMIUM` to its executable path.
Open `build/playground/site/index.html` in a modern browser supporting
WebAssembly, Web Workers and DecompressionStream. You can also serve that
directory with any static HTTP server. The page includes all assets and
grammar notices. No server handles source code or queries.

## Embed on sharur.ai

The [Sourcequery project](https://sharur.ai/projects/sourcequery/) embeds the
same engine on the Sharur site. The **Browser playground** workflow packages
both the standalone HTML and the three files in `build/playground/component/`
in the `sourcequery-playground` artifact.

To update the site, copy the contents of `component/` into
`public/projects/sourcequery/` in the sharur.ai checkout. Keep the Elm host
page in place. The deferred `playground.js` script attaches to the
`<sq-playground>` element after Elm initializes. Serve the worker and
compressed module alongside it from the same origin. Serve `engine.wasm.gz`
as a gzip file without a Content-Encoding header. The worker decompresses
it before WebAssembly compilation. The site deploys via Cloudflare Workers
Builds after the website PR lands.
