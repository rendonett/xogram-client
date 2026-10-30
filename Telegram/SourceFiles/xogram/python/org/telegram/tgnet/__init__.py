"""``org.telegram.tgnet``: TLRPC classes generated from the client's api.tl."""

from __future__ import annotations

from xogram_runtime import schema, tl
from xogram_runtime.java_compat import stub_class

TLObject = tl.TLObject


class _TLRPC:
    """``TLRPC.TL_xxx`` / ``TLRPC.Message``; unknown Android-only names are stubs."""

    def __getattr__(self, name):
        s = schema()
        cls = s.by_name.get(name) or s.types.get(name)
        if cls is None:
            if name == "TL_error":
                from client_utils import TLError
                cls = TLError
            elif name == "Vector":
                cls = tl.ArrayList
            else:
                cls = stub_class(f"org.telegram.tgnet.TLRPC.{name}")
        setattr(self, name, cls)
        return cls


TLRPC = _TLRPC()


class ConnectionsManager:
    RequestFlagEnableUnauthorized = 1
    RequestFlagFailOnServerErrors = 2
    RequestFlagCanCompress = 4
    RequestFlagWithoutLogin = 8
    RequestFlagTryDifferentDc = 16
    RequestFlagForceDownload = 32
    RequestFlagInvokeAfter = 64
    RequestFlagNeedQuickAck = 128
