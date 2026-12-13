"""exteraGram ``base_plugin`` module for xogram."""

from __future__ import annotations

import enum
import json
import traceback
from dataclasses import dataclass
from typing import Any, Callable, Dict, List, Optional

from xogram_runtime import native


class HookStrategy(enum.Enum):
    DEFAULT = "DEFAULT"
    CANCEL = "CANCEL"
    MODIFY = "MODIFY"
    MODIFY_FINAL = "MODIFY_FINAL"
    RESPOND = "RESPOND"  # xogram: short-circuit pre_request_hook with a local TL response


@dataclass
class HookResult:
    strategy: HookStrategy = HookStrategy.DEFAULT
    request: Any = None
    response: Any = None
    update: Any = None
    updates: Any = None
    params: Any = None
    message: Any = None  # xogram: on_incoming_message_hook


class AppEvent(enum.Enum):
    START = "START"
    STOP = "STOP"
    PAUSE = "PAUSE"
    RESUME = "RESUME"


class MenuItemType(enum.Enum):
    MESSAGE_CONTEXT_MENU = "MESSAGE_CONTEXT_MENU"
    DRAWER_MENU = "DRAWER_MENU"
    MAIN_MENU = "MAIN_MENU"
    CHAT_ACTION_MENU = "CHAT_ACTION_MENU"
    PROFILE_ACTION_MENU = "PROFILE_ACTION_MENU"
    NOTES_MENU = "NOTES_MENU"  # xogram: the "⋯" menu of the notes panel
    STUDIO_FILTER = "STUDIO_FILTER"  # xogram: Filters menu of xogram Studio


@dataclass
class MenuItemData:
    menu_type: MenuItemType
    text: str
    on_click: Callable[[Dict[str, Any]], None]
    item_id: Optional[str] = None
    icon: Optional[str] = None
    subtext: Optional[str] = None
    condition: Optional[str] = None
    priority: int = 0


class MethodHook:
    """Xposed hook base. Java method hooking does not exist on desktop."""

    def before_hooked_method(self, param):
        pass

    def after_hooked_method(self, param):
        pass


class MethodReplacement(MethodHook):
    def replace_hooked_method(self, param):
        return None


class HookFilter:
    def __init__(self, *args, **kwargs):
        self.args, self.kwargs = args, kwargs


class _HookFilters:
    def __getattr__(self, name):
        return lambda *a, **kw: HookFilter(name, *a, **kw)


hook_filters = _HookFilters()


class PluginLogger:
    def __init__(self, tag: str):
        self._tag = tag

    def _log(self, level, message, *args):
        if args:
            try:
                message = str(message) % args
            except (TypeError, ValueError):
                message = " ".join(str(x) for x in (message, *args))
        native.log(level, self._tag, str(message))

    def debug(self, message, *args):
        self._log("debug", message, *args)

    def info(self, message, *args):
        self._log("info", message, *args)

    def warning(self, message, *args):
        self._log("warning", message, *args)

    warn = warning

    def error(self, message, *args):
        self._log("error", message, *args)

    def exception(self, message="", *args):
        self._log("error", f"{message}\n{traceback.format_exc()}", *args)

    def dump(self, obj):
        self._log("debug", repr(obj))


class BasePlugin:
    id: str = ""
    name: str = ""

    def __init__(self):
        self._manager = None
        self._info = None
        self._settings: dict = {}
        self.logger = PluginLogger("plugin")

    # --- wiring done by the loader ---------------------------------------------

    def _xogram_bind(self, manager, info):
        self._manager = manager
        self._info = info
        self.id = info.id
        self.name = info.name
        self.author = info.author
        self.version = info.version
        self.description = info.description
        self.logger = PluginLogger(f"plugin.{info.id}")
        self._settings = manager.load_settings(info.id)

    def _xogram_setting_changed(self, key, value):
        self.set_setting(key, value)
        from ui.settings import find_setting
        item = find_setting(self, key)
        callback = getattr(item, "on_change", None) if item is not None else None
        if callback is not None:
            try:
                callback(value)
            except Exception:  # noqa: BLE001
                self.logger.exception(f"on_change for {key}")

    # Java-ish getters some plugins call
    def getId(self):
        return self.id

    def getName(self):
        return self.name

    # --- lifecycle (override) ----------------------------------------------------

    def on_plugin_load(self):
        pass

    def on_plugin_unload(self):
        pass

    def on_app_event(self, event_type: AppEvent):
        pass

    def create_settings(self) -> List[Any]:
        return []

    # --- hooks (override) ----------------------------------------------------------

    def pre_request_hook(self, request_name: str, account: int, request: Any) -> HookResult:
        return HookResult()

    def post_request_hook(self, request_name: str, account: int, response: Any, error: Any) -> HookResult:
        return HookResult()

    def on_update_hook(self, update_name: str, account: int, update: Any) -> HookResult:
        return HookResult()

    def on_updates_hook(self, container_name: str, account: int, updates: Any) -> HookResult:
        return HookResult()

    def on_send_message_hook(self, account: int, params: Any) -> HookResult:
        return HookResult()

    def on_incoming_message_hook(self, account: int, message: Any) -> HookResult:
        """xogram extension: every message the client receives (updates, history,
        search, getDifference). MODIFY with ``message=`` to change it, CANCEL to hide it."""
        return HookResult()

    # --- registration ------------------------------------------------------------------

    def add_hook(self, name: str, match_substring: bool = False, priority: int = 0):
        hooks = self._manager.hooks
        if match_substring:
            hooks.substring.append((name, priority, self.id))
        else:
            hooks.exact.setdefault(name, []).append((priority, self.id))
        self._manager.push_hooks()

    def remove_hook(self, name: str):
        hooks = self._manager.hooks
        if name in hooks.exact:
            hooks.exact[name] = [x for x in hooks.exact[name] if x[1] != self.id]
            if not hooks.exact[name]:
                del hooks.exact[name]
        hooks.substring = [x for x in hooks.substring if not (x[0] == name and x[2] == self.id)]
        self._manager.push_hooks()

    def add_on_send_message_hook(self, priority: int = 0):
        hooks = self._manager.hooks
        if not any(pid == self.id for _, pid in hooks.send_message):
            hooks.send_message.append((priority, self.id))
        self._manager.push_hooks()

    def add_incoming_message_hook(self, priority: int = 0):
        hooks = self._manager.hooks
        if not any(pid == self.id for _, pid in hooks.incoming_messages):
            hooks.incoming_messages.append((priority, self.id))
        self._manager.push_hooks()

    def remove_incoming_message_hook(self):
        hooks = self._manager.hooks
        hooks.incoming_messages = [x for x in hooks.incoming_messages if x[1] != self.id]
        self._manager.push_hooks()

    def remove_on_send_message_hook(self):
        hooks = self._manager.hooks
        hooks.send_message = [x for x in hooks.send_message if x[1] != self.id]
        self._manager.push_hooks()

    def add_menu_item(self, data: MenuItemData) -> str:
        return self._manager.add_menu_item(self.id, data)

    def remove_menu_item(self, item_id: str) -> bool:
        return self._manager.remove_menu_item(item_id)

    def hook_method(self, *args, **kwargs):
        self.logger.warning("hook_method: Java method hooks are Android-only, ignored")
        return None

    def hook_all_methods(self, *args, **kwargs):
        return self.hook_method()

    def hook_all_constructors(self, *args, **kwargs):
        return self.hook_method()

    def unhook_method(self, *args, **kwargs):
        return False

    # --- settings ------------------------------------------------------------------------

    def get_setting(self, key: str, default=None):
        if key in self._settings:
            return self._settings[key]
        if default is None:
            cache = getattr(self, "_xogram_defaults_cache", None)
            if cache is None:
                cache = {}
                try:
                    from ui.settings import _walk
                    for item in _walk(self.create_settings() or []):
                        k = getattr(item, "key", None)
                        if k is not None and k not in cache:
                            cache[k] = getattr(item, "default", None)
                except Exception:  # noqa: BLE001
                    pass
                self._xogram_defaults_cache = cache
            if key in cache:
                return cache[key]
        return default

    def set_setting(self, key: str, value, reload_settings: bool = False):
        try:
            json.dumps(value)
        except (TypeError, ValueError):
            raise TypeError(f"setting {key!r} must be JSON-serializable") from None
        self._settings[key] = value
        if self._manager is not None:
            self._manager.save_settings(self.id, self._settings)
        if reload_settings:
            native.impl.open_plugin_settings(self.id)

    def export_settings(self) -> dict:
        return dict(self._settings)

    def import_settings(self, settings: dict, reload_settings: bool = True):
        self._settings = dict(settings or {})
        if self._manager is not None:
            self._manager.save_settings(self.id, self._settings)
        if reload_settings:
            native.impl.open_plugin_settings(self.id)

    # --- helpers --------------------------------------------------------------------------

    def log(self, message):
        self.logger.info(message)

    def client(self, account: Optional[int] = None):
        from client_utils import get_client
        return get_client(account)


# Older / alternative names used by some plugins.
XposedHook = BaseHook = MethodHook

from com.exteragram.messenger.plugins import PluginsConstants, PluginsController  # noqa: E402,F401
