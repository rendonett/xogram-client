"""xogram Studio filters for plugins.

A plugin adds a filter to the Filters menu of xogram Studio with
``MenuItemType.STUDIO_FILTER``. The click gets the active layer (or mask) as
RGBA pixels, 8 bits a channel, not premultiplied; whatever the plugin saves
replaces them, as one undoable step, limited to the selection if any::

    from base_plugin import BasePlugin, MenuItemData, MenuItemType
    import xogram_studio

    class Warm(BasePlugin):
        def on_plugin_load(self):
            self.add_menu_item(MenuItemData(
                menu_type=MenuItemType.STUDIO_FILTER, text="Warm up",
                on_click=self.warm))

        def warm(self, ctx):
            data = xogram_studio.pixels(ctx)
            data[0::4] = bytes(min(255, r + 20) for r in data[0::4])
            xogram_studio.save(ctx, data)

Python is slow on every pixel of a big picture: prefer slices like the ones
above, they run in C.
"""

from __future__ import annotations

__all__ = ["size", "pixels", "save"]


def size(ctx: dict) -> tuple[int, int]:
    """Width and height of the picture."""
    return int(ctx["width"]), int(ctx["height"])


def pixels(ctx: dict) -> bytearray:
    """The pixels: RGBA, row by row from the top, width * height * 4 bytes."""
    with open(ctx["input"], "rb") as f:
        return bytearray(f.read())


def save(ctx: dict, data) -> None:
    """The new pixels, of the same size and layout."""
    width, height = size(ctx)
    if len(data) != width * height * 4:
        raise ValueError(f"expected {width * height * 4} bytes, got {len(data)}")
    with open(ctx["output"], "wb") as f:
        f.write(bytes(data))
