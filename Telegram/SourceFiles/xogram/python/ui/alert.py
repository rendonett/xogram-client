"""exteraGram ``ui.alert`` module for xogram (rendered as a desktop box)."""

from __future__ import annotations

import traceback
from typing import Callable, List, Optional

from xogram_runtime import native


class AlertDialogBuilder:
    ALERT_TYPE_MESSAGE = 0
    ALERT_TYPE_LOADING = 2
    ALERT_TYPE_SPINNER = 3
    BUTTON_POSITIVE = -1
    BUTTON_NEGATIVE = -2
    BUTTON_NEUTRAL = -3

    def __init__(self, context=None, progress_style: int = 0, resources_provider=None):
        self._spec = {"title": "", "message": "", "items": [], "buttons": [],
                      "cancelable": True, "type": progress_style}
        self._listeners: dict = {}
        self._items_listener: Optional[Callable] = None
        self._on_dismiss: Optional[Callable] = None
        self._shown = False

    # content
    def set_title(self, title):
        self._spec["title"] = str(title)
        return self

    def set_message(self, message):
        self._spec["message"] = str(message)
        return self

    def set_items(self, items: List[str], listener: Optional[Callable] = None, icons=None):
        self._spec["items"] = [str(i) for i in items]
        self._items_listener = listener
        return self

    def set_view(self, view, height=-2):
        return self

    def set_message_text_view_clickable(self, clickable):
        return self

    # buttons
    def _button(self, which, text, listener):
        self._spec["buttons"] = [b for b in self._spec["buttons"] if b["which"] != which]
        self._spec["buttons"].append({"which": which, "text": str(text)})
        self._listeners[which] = listener
        return self

    def set_positive_button(self, text, listener=None):
        return self._button(self.BUTTON_POSITIVE, text, listener)

    def set_negative_button(self, text, listener=None):
        return self._button(self.BUTTON_NEGATIVE, text, listener)

    def set_neutral_button(self, text, listener=None):
        return self._button(self.BUTTON_NEUTRAL, text, listener)

    def make_button_red(self, button_type):
        for b in self._spec["buttons"]:
            if b["which"] == button_type:
                b["red"] = True
        return self

    # listeners / appearance — accepted for compatibility
    def set_on_dismiss_listener(self, listener):
        self._on_dismiss = listener
        return self

    def set_on_cancel_listener(self, listener):
        return self

    def set_on_back_button_listener(self, listener):
        return self

    def set_cancelable(self, cancelable):
        self._spec["cancelable"] = bool(cancelable)
        return self

    def set_canceled_on_touch_outside(self, cancel):
        return self

    def __getattr__(self, name):
        if name.startswith("set_"):
            return lambda *a, **kw: self
        raise AttributeError(name)

    # lifecycle
    def create(self):
        return self

    def show(self):
        self._shown = True
        native.call_on_main(lambda: native.impl.show_alert(dict(self._spec), self._callback))
        return self

    def dismiss(self):
        self._shown = False

    def get_dialog(self):
        return self if self._shown else None

    def get_button(self, button_type):
        return None

    def set_progress(self, progress):
        return self

    def _callback(self, kind: str, index: int):
        try:
            if kind == "item" and self._items_listener is not None:
                self._items_listener(self, index)
            elif kind == "button" and self._listeners.get(index) is not None:
                self._listeners[index](self, index)
            elif kind == "dismiss" and self._on_dismiss is not None:
                self._on_dismiss(self)
        except Exception:  # noqa: BLE001
            native.log("error", "AlertDialogBuilder", traceback.format_exc())
