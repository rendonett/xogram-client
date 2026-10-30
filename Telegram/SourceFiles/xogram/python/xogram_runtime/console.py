"""Interactive Python console for plugin development (Plugins → Python console)."""

from __future__ import annotations

import ast
import contextlib
import io
import traceback

_namespace: dict | None = None


def _make_namespace() -> dict:
    import client_utils
    from . import host, native, schema
    from org.telegram.tgnet import TLRPC
    ns = {
        "__name__": "__xogram_console__",
        "TLRPC": TLRPC,
        "TL": schema().by_name,
        "schema": schema(),
        "client_utils": client_utils,
        "manager": host.manager,
        "native": native.impl,
        "plugin": host.manager.instance,
    }
    for name in ("send_request", "send_text", "send_message", "get_messages_controller",
                 "get_user_config", "get_last_fragment"):
        ns[name] = getattr(client_utils, name)
    return ns


def run(code: str) -> str:
    """Execute ``code``; the value of a trailing expression is printed like the REPL."""
    global _namespace
    if _namespace is None:
        _namespace = _make_namespace()
    out = io.StringIO()
    try:
        tree = ast.parse(code, "<console>", "exec")
        last = tree.body[-1] if tree.body else None
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            if isinstance(last, ast.Expr):
                tree.body.pop()
                exec(compile(tree, "<console>", "exec"), _namespace)
                value = eval(compile(ast.Expression(last.value), "<console>", "eval"), _namespace)
                if value is not None:
                    print(repr(value))
                    _namespace["_"] = value
            else:
                exec(compile(tree, "<console>", "exec"), _namespace)
    except Exception:  # noqa: BLE001
        out.write(traceback.format_exc(limit=-3))
    text = out.getvalue()
    return text if len(text) < 20000 else text[:20000] + "\n… (truncated)"
