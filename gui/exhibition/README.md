# Exhibition labels

Open this directory in Sourcequery, select `exhibit.py`, then trace `title`
in `prepare_exhibit` at depth 4.

The wall placard and visitor guide each define `format_label`. Both send their
text to `publish`, then to the kiosk preview. The guide uses `heading` for
both arguments, so it produces separate routes for `text` and `café_note`.
Select either guide route to compare its argument position and follow it to
`preview(primary)` or `preview(secondary)`.
