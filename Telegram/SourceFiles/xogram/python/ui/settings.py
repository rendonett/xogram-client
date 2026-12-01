"""exteraGram ``ui.settings`` module for xogram.

``describe`` turns a plugin's ``create_settings()`` list into plain dicts
that the C++ side renders as a settings box.
"""

from __future__ import annotations

import traceback
from dataclasses import dataclass, field
from typing import Any, Callable, List, Optional

from xogram_runtime import native


@dataclass
class Header:
    text: str = ""


@dataclass
class Divider:
    text: Optional[str] = None


@dataclass
class Switch:
    key: str = ""
    text: str = ""
    default: bool = False
    subtext: Optional[str] = None
    icon: Optional[str] = None
    on_change: Optional[Callable[[bool], None]] = None
    on_long_click: Optional[Callable] = None
    link_alias: Optional[str] = None


@dataclass
class Selector:
    key: str = ""
    text: str = ""
    default: int = 0
    items: List[str] = field(default_factory=list)
    icon: Optional[str] = None
    on_change: Optional[Callable[[int], None]] = None
    on_long_click: Optional[Callable] = None
    link_alias: Optional[str] = None


@dataclass
class Input:
    key: str = ""
    text: str = ""
    default: Optional[str] = ""
    subtext: Optional[str] = None
    icon: Optional[str] = None
    on_change: Optional[Callable[[str], None]] = None
    on_long_click: Optional[Callable] = None
    link_alias: Optional[str] = None


@dataclass
class EditText:
    key: str = ""
    hint: str = ""
    default: Optional[str] = ""
    multiline: bool = False
    max_length: int = 0
    mask: Optional[str] = None
    on_change: Optional[Callable[[str], None]] = None


@dataclass
class Text:
    text: str = ""
    subtext: Optional[str] = None
    icon: Optional[str] = None
    accent: bool = False
    red: bool = False
    on_click: Optional[Callable] = None
    on_long_click: Optional[Callable] = None
    create_sub_fragment: Optional[Callable[[], List[Any]]] = None
    link_alias: Optional[str] = None


@dataclass
class Custom:
    item: Any = None
    view: Any = None
    factory: Any = None
    factory_args: Any = None
    on_click: Optional[Callable] = None
    on_long_click: Optional[Callable] = None
    create_sub_fragment: Optional[Callable[[], List[Any]]] = None
    link_alias: Optional[str] = None


class SimpleSettingFactory:
    """Android view factories can't render on desktop; rows are skipped."""

    def __init__(self, create_view=None, bind_view=None, *args, **kwargs):
        self.instance = self
        self.java = self

    def __call__(self, *args, **kwargs):
        return Custom(factory=self, factory_args=args)


def _items(plugin, path: List[int]) -> List[Any]:
    items = plugin.create_settings() or []
    for index in path:
        item = items[index]
        items = item.create_sub_fragment() or []
    return list(items)


def _walk(items):
    for item in items:
        yield item
        sub = getattr(item, "create_sub_fragment", None)
        if callable(sub):
            try:
                nested = sub() or []
            except Exception:  # noqa: BLE001
                nested = []
            yield from _walk(nested)


def find_setting(plugin, key: str):
    try:
        items = plugin.create_settings() or []
    except Exception:  # noqa: BLE001
        return None
    for item in _walk(items):
        if getattr(item, "key", None) == key:
            return item
    return None


def describe(plugin, path: List[int]) -> List[dict]:
    result = []
    for item in _items(plugin, path):
        get = lambda key, default: plugin.get_setting(key, default)  # noqa: E731
        if isinstance(item, Header):
            result.append({"type": "header", "text": item.text})
        elif isinstance(item, Divider):
            result.append({"type": "divider", "text": item.text or ""})
        elif isinstance(item, Switch):
            result.append({"type": "switch", "key": item.key, "text": item.text,
                           "subtext": item.subtext or "",
                           "value": bool(get(item.key, item.default))})
        elif isinstance(item, Selector):
            value = get(item.key, item.default)
            result.append({"type": "selector", "key": item.key, "text": item.text,
                           "items": [str(x) for x in item.items],
                           "value": int(value) if isinstance(value, (int, float)) else 0})
        elif isinstance(item, Input):
            result.append({"type": "input", "key": item.key, "text": item.text,
                           "subtext": item.subtext or "",
                           "value": str(get(item.key, item.default) or "")})
        elif isinstance(item, EditText):
            result.append({"type": "edit_text", "key": item.key, "hint": item.hint,
                           "multiline": bool(item.multiline),
                           "max_length": int(item.max_length or 0),
                           "value": str(get(item.key, item.default) or "")})
        elif isinstance(item, Text):
            result.append({"type": "text", "text": item.text, "subtext": item.subtext or "",
                           "accent": bool(item.accent), "red": bool(item.red),
                           "clickable": bool(item.on_click or item.create_sub_fragment),
                           "has_sub": bool(item.create_sub_fragment)})
        elif isinstance(item, Custom):
            result.append({"type": "unsupported", "text": "Android-only setting"})
        else:
            result.append({"type": "unsupported", "text": type(item).__name__})
    return result


def click(plugin, path: List[int]):
    item = _items(plugin, path[:-1])[path[-1]]
    callback = getattr(item, "on_click", None)
    if callback is not None:
        try:
            callback(None)
        except TypeError:
            callback()
        except Exception:  # noqa: BLE001
            native.log("error", f"plugin.{plugin.id}", f"settings on_click:\n{traceback.format_exc()}")
