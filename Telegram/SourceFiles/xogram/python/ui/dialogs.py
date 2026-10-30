"""``ui.dialogs`` helpers."""

from ui.alert import AlertDialogBuilder


def show_alert(title=None, msg="", positive_text="OK", on_positive=None, *args, **kwargs):
    builder = AlertDialogBuilder()
    if title:
        builder.set_title(title)
    builder.set_message(msg)
    builder.set_positive_button(positive_text, (lambda b, w: on_positive()) if on_positive else None)
    builder.show()
    return builder
