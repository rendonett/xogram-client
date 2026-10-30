"""TL codec audit on live traffic (XOGRAM_TL_AUDIT=1).

Every request, response, update and difference is parsed and serialized
back; anything that doesn't round-trip byte for byte is logged with its type
name and offset only (never message contents).
"""

from __future__ import annotations

import collections
import os

from . import native, schema

ENABLED = os.environ.get("XOGRAM_TL_AUDIT") == "1"

stats = collections.Counter()
failures: collections.Counter = collections.Counter()


def _report():
    if stats["checked"] in (1, 10) or stats["checked"] % 50 == 0:
        native.log("info", "tl-audit",
                   f"checked {stats['checked']}, mismatches {stats['mismatch']}, "
                   f"errors {stats['error']}; top: {failures.most_common(5)}")


def check(kind: str, data: bytes, name: str | None = None):
    if not ENABLED or not data:
        return
    s = schema()
    label = name or s.name_of(int.from_bytes(data[:4], "little")) or f"0x{data[:4][::-1].hex()}"
    stats["checked"] += 1
    try:
        if kind == "response" and name:
            out = s.serialize_result(name, s.parse_result(name, data))
        else:
            out = s.parse(data).serialize()
    except Exception as e:  # noqa: BLE001
        stats["error"] += 1
        failures[f"{kind}:{label}:{type(e).__name__}"] += 1
        native.log("error", "tl-audit", f"{kind} {label}: {type(e).__name__}: {e}")
        _report()
        return
    if out != data:
        stats["mismatch"] += 1
        failures[f"{kind}:{label}"] += 1
        offset = next((i for i, (a, b) in enumerate(zip(out, data)) if a != b), min(len(out), len(data)))
        native.log("error", "tl-audit",
                   f"{kind} {label}: round-trip differs at byte {offset} "
                   f"(sizes {len(data)} -> {len(out)})")
    _report()
