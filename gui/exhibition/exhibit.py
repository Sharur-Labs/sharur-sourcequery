"""Prepare a gallery title for the exhibition wall and visitor guide."""

from guide import format_label as format_guide
from wall_text import format_label as format_placard


def prepare_exhibit(title, room="Café Terrace"):
    heading = title
    placard_text = f"{heading} · {room}"

    # The wall gets a location. The guide uses the title in two places.
    format_placard(placard_text)
    format_guide(heading, heading)
