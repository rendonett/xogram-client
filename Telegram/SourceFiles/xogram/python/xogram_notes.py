"""xogram notes for plugins.

The notes are a folder of Markdown files (Obsidian flavour). A plugin adds
items to the notes' "⋯" menu with ``MenuItemType.NOTES_MENU``; the click
gets the open note in its context (``path``, ``title``, ``text``,
``selection``, ``folder``). These helpers read and change it::

    from base_plugin import BasePlugin, MenuItemData, MenuItemType
    import xogram_notes

    class Upper(BasePlugin):
        def on_plugin_load(self):
            self.add_menu_item(MenuItemData(
                menu_type=MenuItemType.NOTES_MENU, text="UPPERCASE selection",
                on_click=lambda ctx: xogram_notes.replace_selection(ctx["selection"].upper())))
"""

from __future__ import annotations

import os

from xogram_runtime import native

__all__ = [
    "current", "folder", "insert", "replace_selection", "set_text", "open_note",
    "list_notes", "read_note", "write_note",
]


def current() -> dict:
    """The open note: path (relative), title, text, selection, folder. Empty if none."""
    return dict(native.impl.notes_state() or {})


def folder() -> str:
    return current().get("folder", "")


def insert(text: str) -> bool:
    """Inserts at the cursor of the open note (undoable)."""
    return bool(native.impl.notes_edit("insert", text))


def replace_selection(text: str) -> bool:
    """Replaces the selection (or inserts at the cursor)."""
    return bool(native.impl.notes_edit("replace_selection", text))


def set_text(text: str) -> bool:
    """Replaces the whole open note (undoable)."""
    return bool(native.impl.notes_edit("set_text", text))


def open_note(path: str) -> bool:
    """Opens a note by its path relative to the notes folder."""
    return bool(native.impl.notes_open(path))


def _absolute(path: str) -> str:
    root = os.path.realpath(folder())
    full = os.path.realpath(os.path.join(root, path))
    if not root or not full.startswith(root + os.sep):
        raise ValueError(f"outside the notes folder: {path!r}")
    return full


def list_notes() -> list[str]:
    """Every note, relative paths; hidden folders skipped."""
    root = folder()
    result = []
    for base, dirs, files in os.walk(root):
        dirs[:] = [d for d in dirs if not d.startswith(".")]
        for name in files:
            if name.lower().endswith(".md"):
                result.append(os.path.relpath(os.path.join(base, name), root).replace(os.sep, "/"))
    return sorted(result, key=str.lower)


def read_note(path: str) -> str:
    with open(_absolute(path), encoding="utf-8") as f:
        return f.read()


def write_note(path: str, text: str):
    """Writes a note file. The open note is better changed with set_text()."""
    full = _absolute(path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    tmp = full + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        f.write(text)
    os.replace(tmp, full)
