"""Format the placard visitors see beside the exhibit."""

from publication import publish


def format_label(text):
    caption = f"On view · {text}"
    publish(caption, "Exhibition wall")
