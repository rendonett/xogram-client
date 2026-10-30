"""xogram plugin runtime.

The C++ client embeds CPython and talks to this package through ``host``.
Plugins written for exteraGram import the compatibility modules that live
next to this package (``base_plugin``, ``client_utils``, ``ui``...).
"""

SDK_VERSION = "1.4.5.0"
XOGRAM_API_VERSION = 1

_schema = None


def schema():
    """The TL schema of the client's API layer (parsed once, lazily)."""
    global _schema
    if _schema is None:
        import os
        from . import tl
        here = os.path.dirname(os.path.abspath(__file__))
        candidates = [
            os.path.join(here, "api.tl"),
            os.path.join(here, "..", "..", "..", "mtproto", "scheme", "api.tl"),
        ]
        for path in candidates:
            if os.path.exists(path):
                with open(path, encoding="utf-8") as f:
                    _schema = tl.Schema(f.read())
                from . import tl_extras
                tl_extras.apply(_schema)
                break
        else:
            raise RuntimeError("api.tl not found next to xogram_runtime")
    return _schema
