# Follow a command-line name to `printf`

Run these commands from the repository root.

```sh
make
cc -std=c11 -Wall -Wextra -Wformat=2 examples/input-greeting/greet.c -o build/input-greeting
build/input-greeting 'Ada Lovelace'
```

```text
Hello, Ada Lovelace!
```

Run the lifecycle queries against the example directory.

```sh
build/sourcequery examples/input-greeting --strict --pack examples/input-greeting/tour.sql
```

The first two queries start at `name` on line 9, column 15. They select different arguments of the same call.

| Destination in `greet.c` | Expected result | What the rows show |
| --- | --- | --- |
| `label` at line 11, column 26 | `reached` | `name` flows into the `label` assignment on line 10, then into argument 2 of `printf`. The destination row has `position` 2. |
| Format literal at line 11, column 10 | `not observed` | The model finds no path from `name` to argument 1 of the same call. |

The query examines a bounded static model between the selected source locations.
The assignment in [greet.c](greet.c#L9) identifies `argv[1]` as the command-line input.
Read the call alongside the `printf` signature to see that the first argument is a fixed format string and that the second supplies text for `%s`.
The compiled run shows how `printf` handles the sample name.

## Keep browser input as text

Open [display.html](display.html) as a local file in a browser. Under **Fixed HTML**, the page's `<strong>` element makes **Guest** bold. Under **Editable text**, the browser displays the characters `<strong>Guest</strong>` literally. Edit the field to `A < B > C & "D" 'E'` and check that the second panel preserves each character.

If your browser blocks local files, serve the example on loopback and open [the demo](http://127.0.0.1:8000/display.html).

```sh
python3 -m http.server --bind 127.0.0.1 --directory examples/input-greeting 8000
```

Writing to `textContent` prevents HTML injection at this display point because the browser inserts the editable value as text. The fixed element shows what the browser renders when `<strong>` is part of the page's HTML.

The third query in the pack follows the editable value to the display helper. To run it on its own, use the same source and destination coordinates.

```sh
build/sourcequery examples/input-greeting -q "LIFECYCLE FROM 'display.js' LINE 9 COLUMN 9 SYMBOL 'value' TO 'display.js' LINE 4 COLUMN 25 SYMBOL 'value'"
```

Expect `reached` on the destination row for parameter `value` in `setLiteralText`. The rows connect the local assignment on line 9 to the call argument on line 10 and then the helper parameter on line 4. Read [display.js](display.js#L4) to verify the next line writes the value to `textContent`. The query models the call into the helper. The page shows the browser behavior.

Run the greeting and lifecycle checks with `sh examples/input-greeting/test.sh` after `make`.
