"""Write the visitor guide heading and café note."""

from publication import publish


def format_label(text, café_note):
    headline = f"Visitor guide · {text}"
    note = f"At the café: {café_note}"
    publish(headline, note)
