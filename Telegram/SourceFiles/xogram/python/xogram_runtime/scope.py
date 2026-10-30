"""Which account the currently running plugin code acts for.

exteraGram scopes every hook callback, ``run_on_queue`` job scheduled from
one, and ``send_request`` callback to the account the event belongs to.
"""

from __future__ import annotations

import contextlib
import contextvars

_account: contextvars.ContextVar[int | None] = contextvars.ContextVar(
    "xogram_hook_account", default=None)


def current() -> int | None:
    return _account.get()


@contextlib.contextmanager
def account(value: int | None):
    token = _account.set(value)
    try:
        yield
    finally:
        _account.reset(token)


def wrap(fn):
    """Bind ``fn`` to the current context so a later call keeps the scope."""
    ctx = contextvars.copy_context()
    return lambda *a, **kw: ctx.run(fn, *a, **kw)
