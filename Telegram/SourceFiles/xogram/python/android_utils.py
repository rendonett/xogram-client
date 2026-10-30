"""exteraGram ``android_utils`` module for xogram."""

from __future__ import annotations

import traceback

from xogram_runtime import native, scope


def log(data):
    if isinstance(data, (str, int, float, bool)) or data is None:
        text = str(data)
    else:
        text = repr(data)
    native.log("info", "plugin", text)


def run_on_ui_thread(func, delay: int = 0):
    fn = func.run if hasattr(func, "run") and not callable(func) else func
    wrapped = scope.wrap(fn)

    def safe():
        try:
            wrapped()
        except Exception:  # noqa: BLE001
            native.log("error", "run_on_ui_thread", traceback.format_exc())
    native.call_on_main(safe, int(delay or 0))


def copy_to_clipboard(text: str) -> bool:
    native.call_on_main(lambda: native.impl.set_clipboard(str(text)))
    from ui.bulletin import BulletinHelper
    BulletinHelper.show_copied_to_clipboard()
    return True


class R:
    """java.lang.Runnable wrapper."""

    def __init__(self, fn):
        self._fn = fn

    def run(self):
        self._fn()

    def __call__(self):
        self._fn()


class OnClickListener:
    def __init__(self, fn):
        self._fn = fn

    def onClick(self, view):
        self._fn(view)


class OnLongClickListener:
    def __init__(self, fn):
        self._fn = fn

    def onLongClick(self, view):
        return bool(self._fn(view))


def get_context():
    from client_utils import _Activity
    return _Activity()


get_activity = get_context


class _Listener:
    """Generic Java listener: any method call forwards to the callable."""

    def __init__(self, fn):
        self._fn = fn

    def __getattr__(self, name):
        if name.startswith("on"):
            return self._fn
        raise AttributeError(name)


OnTouchListener = OnKeyListener = OnSeekBarChangeListener = _Listener
