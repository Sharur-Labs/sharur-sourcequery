"""Send both formats to the same kiosk preview."""

from kiosk import preview


def publish(caption, note):
    kiosk_title = caption
    preview(kiosk_title, note)
