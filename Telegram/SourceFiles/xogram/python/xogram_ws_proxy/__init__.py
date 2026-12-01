# This file is part of xogram, a fork of AyuGram Desktop.
# Bundled tg-ws-proxy engine (upstream: Flowseal/tg-ws-proxy, MIT license).
from __future__ import annotations

import os
import sys

_VENDOR_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "vendor")
if os.path.isdir(_VENDOR_DIR) and _VENDOR_DIR not in sys.path:
    # Prepend so xogram always gets the tested pure-Python httpx+h2+certifi stack
    # regardless of system packages on Linux or embeddable Python on Windows.
    sys.path.insert(0, _VENDOR_DIR)

from .runner import get_logs, get_stats, start, stop  # noqa: E402, F401
