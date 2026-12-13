"""Entry points called by the C++ client.

Every function here runs on the main thread with the GIL held and must never
raise: an exception is logged and the event passes through unchanged.
"""

from __future__ import annotations

import os
import functools
import traceback

from . import audit, native, schema, tl
from .plugins import Manager, PluginError

manager: Manager | None = None

# Return values understood by C++ for interceptable events.
UNCHANGED = None
CANCEL = False

# request id -> function name, for post_request_hook
_pending: dict[int, str] = {}

# Methods whose results carry message lists (run through the message filter).
MESSAGE_FUNCTIONS = frozenset({
    "TL_messages_getMessages", "TL_messages_getHistory", "TL_messages_search",
    "TL_messages_searchGlobal", "TL_messages_getUnreadMentions",
    "TL_messages_getRecentLocations", "TL_messages_getScheduledHistory",
    "TL_messages_getScheduledMessages", "TL_messages_getReplies",
    "TL_messages_getDiscussionMessage", "TL_messages_getUnreadReactions",
    "TL_messages_searchSentMedia", "TL_messages_getSavedHistory",
    "TL_messages_getQuickReplyMessages", "TL_channels_getMessages",
    "TL_channels_searchPosts",
})


def _safe(default=UNCHANGED):
    def wrap(fn):
        @functools.wraps(fn)
        def inner(*args, **kwargs):
            try:
                return fn(*args, **kwargs)
            except Exception:  # noqa: BLE001
                native.log("error", "runtime", f"{fn.__name__}:\n{traceback.format_exc()}")
                return default
        return inner
    return wrap


@_safe(default=False)
def start() -> bool:
    global manager
    from . import java_compat
    java_compat.install()
    manager = Manager()
    manager.discover()
    manager.push_hooks()
    return True


@_safe()
def load_plugins():
    """Called once accounts are up, so plugins can use them in on_plugin_load."""
    manager.load_enabled()
    manager.push_hooks()
    app_event("START")


@_safe()
def shutdown():
    if manager is not None:
        app_event("STOP")
        manager.shutdown()


@_safe()
def app_event(name: str):
    from base_plugin import AppEvent
    event = getattr(AppEvent, name, None)
    if manager is None or event is None:
        return
    for info in list(manager.plugins.values()):
        if info.loaded:
            manager.call_plugin(info.id, "on_app_event", event)


# --- requests ---------------------------------------------------------------

@_safe()
def pre_request(account: int, request_id: int, data: bytes):
    """Outgoing request. Returns None (as is), False (cancel) or new bytes."""
    s = schema()
    cid = int.from_bytes(data[:4], "little")
    name = s.name_of(cid)
    if name is None:
        return UNCHANGED
    audit.check("request", data)
    listeners = manager.hooks.listeners(name)
    filtering = name in MESSAGE_FUNCTIONS and manager.hooks.incoming_message_listeners()
    if not listeners and not filtering and not audit.ENABLED:
        return UNCHANGED
    if len(_pending) > 5000:
        # Requests cancelled by the client never get a response.
        for key in list(_pending)[:1000]:
            del _pending[key]
    _pending[request_id] = name
    if not listeners:
        return UNCHANGED
    request = s.parse(data)
    from base_plugin import HookStrategy
    from . import scope
    modified = False
    with scope.account(account):
        for pid in listeners:
            result = manager.call_plugin(pid, "pre_request_hook", name, account, request)
            if result is None:
                continue
            strategy = getattr(result, "strategy", HookStrategy.DEFAULT)
            if strategy == HookStrategy.CANCEL:
                _pending.pop(request_id, None)
                return CANCEL
            if strategy == HookStrategy.RESPOND:
                resp = getattr(result, "response", None)
                if resp is not None:
                    _pending.pop(request_id, None)
                    return ("respond", s.serialize_result(name, resp))
            if strategy in (HookStrategy.MODIFY, HookStrategy.MODIFY_FINAL):
                replacement = getattr(result, "request", None)
                if replacement is not None:
                    request = replacement
                modified = True
                if strategy == HookStrategy.MODIFY_FINAL:
                    break
    if modified:
        out = request.serialize()
        new_name = s.name_of(int.from_bytes(out[:4], "little"))
        if new_name:
            _pending[request_id] = new_name
        return out if out != data else UNCHANGED
    return UNCHANGED


class RpcError:
    """Mirrors TLRPC.TL_error: plugins read ``error.code`` / ``error.text``."""

    def __init__(self, code: int, text: str):
        self.code = code
        self.text = text

    def __repr__(self):
        return f"TL_error(code={self.code}, text={self.text!r})"

    def __bool__(self):
        return True


@_safe()
def post_request(account: int, request_id: int, data: bytes | None, err_code: int, err_type: str):
    """Response for a hooked request. Returns None, False (drop) or new bytes."""
    name = _pending.pop(request_id, None)
    if name is None:
        return UNCHANGED
    audit.check("response", data, name)
    listeners = manager.hooks.listeners(name)
    filtering = (data is not None and name in MESSAGE_FUNCTIONS
                 and manager.hooks.incoming_message_listeners())
    if not listeners and not filtering:
        return UNCHANGED
    s = schema()
    error = RpcError(err_code, err_type) if data is None else None
    response = s.parse_result(name, data) if data is not None else None
    filtered = False
    if filtering and hasattr(response, "messages"):
        kept = tl.ArrayList()
        for message in response.messages:
            hidden, message, modified = _filter_message(account, message)
            filtered |= hidden or modified
            if not hidden:
                kept.append(message)
        response.messages = kept
    with_error = lambda pid, *a: manager.call_plugin(pid, "post_request_hook", name, account, response, error)
    from base_plugin import HookStrategy
    from . import scope
    modified = False
    with scope.account(account):
        for pid in listeners:
            result = with_error(pid)
            if result is None:
                continue
            strategy = getattr(result, "strategy", HookStrategy.DEFAULT)
            if strategy == HookStrategy.CANCEL:
                return CANCEL
            if strategy in (HookStrategy.MODIFY, HookStrategy.MODIFY_FINAL):
                if getattr(result, "response", None) is not None:
                    response = result.response
                modified = True
                if strategy == HookStrategy.MODIFY_FINAL:
                    break
    if (modified or filtered) and response is not None:
        out = s.serialize_result(name, response)
        return out if out != data else UNCHANGED
    return UNCHANGED


def forget_request(request_id: int):
    _pending.pop(request_id, None)


# --- updates ----------------------------------------------------------------

_CONTAINERS_WITH_LIST = ("TL_updates", "TL_updatesCombined")


def _short_to_new_message(s, container):
    """updateShortMessage / updateShortChatMessage -> TL_updateNewMessage view."""
    TL = s.by_name
    msg = TL["TL_message"]()
    for f in ("out", "mentioned", "media_unread", "silent", "id", "message", "date",
              "fwd_from", "via_bot_id", "reply_to", "entities", "ttl_period"):
        if hasattr(container, f):
            setattr(msg, f, getattr(container, f))
    if type(container).__name__ == "TL_updateShortMessage":
        msg.peer_id = TL["TL_peerUser"](user_id=container.user_id)
        if not container.out:
            msg.from_id = TL["TL_peerUser"](user_id=container.user_id)
    else:
        msg.peer_id = TL["TL_peerChat"](chat_id=container.chat_id)
        msg.from_id = TL["TL_peerUser"](user_id=container.from_id)
    return TL["TL_updateNewMessage"](message=msg, pts=container.pts, pts_count=container.pts_count)


_MESSAGE_UPDATES = ("TL_updateNewMessage", "TL_updateNewChannelMessage",
                    "TL_updateEditMessage", "TL_updateEditChannelMessage",
                    "TL_updateNewScheduledMessage")


def _filter_message(account: int, message):
    """Run on_incoming_message_hook over one message: (hidden, message, modified)."""
    listeners = manager.hooks.incoming_message_listeners()
    if not listeners or type(message).__name__ == "TL_messageEmpty":
        return False, message, False
    return manager.run_chain(listeners, "on_incoming_message_hook", None,
                             account, message, "message")


def _notify_new_message(account: int, update):
    """NotificationCenter.didReceiveNewMessages(dialog_id, [MessageObject], scheduled)."""
    from org.telegram.messenger import MessageObject, NotificationCenter
    event = NotificationCenter.didReceiveNewMessages
    if not NotificationCenter.any_observers(event):
        return
    if type(update).__name__ not in ("TL_updateNewMessage", "TL_updateNewChannelMessage"):
        return
    message = update.message
    obj = MessageObject(account, message)
    obj._dialog_id = message.dialog_id
    center = NotificationCenter.getInstance(account)
    native.call_on_main(lambda: center.postNotificationName(
        event, message.dialog_id, tl.ArrayList([obj]), False), 1)


def _process_update(account: int, update):
    """on_update_hook + message filter for one update: (dropped, update, changed)."""
    uname = type(update).__name__
    changed = False
    listeners = manager.hooks.listeners(uname)
    if listeners:
        cancelled, update, modified = manager.run_chain(
            listeners, "on_update_hook", uname, account, update, "update")
        if cancelled:
            return True, update, True
        changed |= modified
    if type(update).__name__ in _MESSAGE_UPDATES:
        hidden, message, modified = _filter_message(account, update.message)
        if hidden:
            return True, update, True
        if modified:
            update.message = message
            changed = True
        _notify_new_message(account, update)
    return False, update, changed


@_safe()
def updates(account: int, data: bytes):
    """An Updates container about to be applied. None, False (drop) or bytes."""
    audit.check("updates", data)
    s = schema()
    container = s.parse(data)
    cname = type(container).__name__
    changed = False

    listeners = manager.hooks.listeners(cname)
    if listeners:
        cancelled, container, modified = manager.run_chain(
            listeners, "on_updates_hook", cname, account, container, "updates")
        if cancelled:
            return CANCEL
        changed |= modified
        cname = type(container).__name__

    if cname in _CONTAINERS_WITH_LIST:
        kept = tl.ArrayList()
        for update in container.updates:
            dropped, update, modified = _process_update(account, update)
            changed |= modified
            if not dropped:
                kept.append(update)
        container.updates = kept
    elif cname == "TL_updateShort":
        dropped, update, modified = _process_update(account, container.update)
        if dropped:
            return CANCEL
        if modified:
            container.update = update
            changed = True
    elif cname in ("TL_updateShortMessage", "TL_updateShortChatMessage"):
        view = _short_to_new_message(s, container)
        dropped, view, modified = _process_update(account, view)
        if dropped:
            return CANCEL
        if modified:
            # Re-pack as a full container so the edits survive.
            container = s.by_name["TL_updates"](
                updates=tl.ArrayList([view]), users=tl.ArrayList(),
                chats=tl.ArrayList(), date=container.date, seq=0)
            changed = True

    if not changed:
        return UNCHANGED
    out = container.serialize()
    return out if out != data else UNCHANGED


_DIFFERENCES = ("TL_updates_difference", "TL_updates_differenceSlice",
                "TL_updates_channelDifference")


@_safe()
def difference(account: int, data: bytes):
    """updates.getDifference / getChannelDifference result: messages and
    updates in it go through the same hooks as live ones. None or bytes."""
    audit.check("difference", data)
    s = schema()
    diff = s.parse(data)
    if type(diff).__name__ not in _DIFFERENCES:
        return UNCHANGED
    changed = False
    TL = s.by_name

    kept = tl.ArrayList()
    for msg in diff.new_messages:
        is_channel = type(getattr(msg, "peer_id", None)).__name__ == "TL_peerChannel"
        uname = "TL_updateNewChannelMessage" if is_channel else "TL_updateNewMessage"
        if type(msg).__name__ == "TL_messageEmpty":
            kept.append(msg)
            continue
        view = TL[uname](message=msg, pts=0, pts_count=0)
        dropped, view, modified = _process_update(account, view)
        changed |= modified
        if not dropped:
            kept.append(getattr(view, "message", msg))
    diff.new_messages = kept

    others = tl.ArrayList()
    for update in diff.other_updates:
        dropped, update, modified = _process_update(account, update)
        changed |= modified
        if not dropped:
            others.append(update)
    diff.other_updates = others

    if not changed:
        return UNCHANGED
    return diff.serialize()


@_safe()
def file_loaded(account: int, document_id: int, path: str):
    from .catalog import catalog
    if catalog.file_loaded(document_id, path):
        return
    from org.telegram.messenger import file_loaded as notify
    notify(account, document_id, path)


# --- plugin catalog ------------------------------------------------------------

@_safe(default={"status": "error", "errors": ["runtime error"], "updated": 0, "items": []})
def catalog_state() -> dict:
    from .catalog import catalog
    installed = {p.id: p.version for p in manager.plugins.values()}
    return catalog.state(installed)


@_safe(default=None)
def catalog_refresh(account: int | None = None):
    from .catalog import catalog
    catalog.refresh(native.impl.current_account() if account is None else account)


@_safe(default=True)
def catalog_auto_update(value: bool | None = None) -> bool:
    """Reads, or sets and returns, the automatic updates switch."""
    from .catalog import catalog
    if value is not None:
        catalog.set_setting("auto_update", bool(value))
    return catalog.auto_update_enabled()


@_safe(default="")
def catalog_path(plugin_id: str) -> str:
    from .catalog import catalog
    return catalog.path_of(plugin_id)


@_safe(default={"ok": False, "error": "runtime error"})
def catalog_submit(path: str) -> dict:
    from .catalog import catalog
    return catalog.submit(path)


@_safe(default={"ok": False, "error": "runtime error"})
def catalog_moderate(message_id: int, approve: bool) -> dict:
    from .catalog import catalog
    return catalog.moderate(int(message_id), bool(approve))


@_safe(default={"ok": False, "error": "runtime error"})
def catalog_key(action: str, path: str = "") -> dict:
    """The catalog signing key: state / create / export / import."""
    from .catalog import catalog
    if action == "create":
        return catalog.create_key()
    if action == "export":
        return catalog.export_key(path)
    if action == "import":
        result = catalog.import_key(path)
        catalog._changed()
        return result
    return {"ok": True, **catalog.key_state()}


# --- outgoing messages ---------------------------------------------------------

@_safe()
def send_message(account: int, params: dict):
    """Outgoing text message. Returns None, False (cancel) or a dict of changes."""
    if not manager.hooks.send_message:
        return UNCHANGED
    from client_utils import SendMessageParams
    obj = SendMessageParams.from_native(params)
    listeners = [pid for _, pid in sorted(manager.hooks.send_message, key=lambda x: -x[0])]
    cancelled, obj, modified = manager.run_chain(
        listeners, "on_send_message_hook", None, account, obj, "params")
    if cancelled:
        return CANCEL
    if not modified:
        return UNCHANGED
    return obj.to_native()


# --- menu items ------------------------------------------------------------------

@_safe()
def menu_click(item_id: str, context: dict):
    entry = manager.menu_items.get(item_id)
    if entry is None:
        return
    from org.telegram.messenger import MessageObject
    ctx = dict(context)
    if "message" in ctx and isinstance(ctx["message"], dict):
        ctx["message"] = MessageObject.from_native(ctx["message"])
    for key in ("user_id", "chat_id"):
        if key in ctx:
            ctx[{"user_id": "userId", "chat_id": "chatId"}[key]] = ctx[key]
    from . import scope
    with scope.account(ctx.get("account")):
        try:
            entry["data"].on_click(ctx)
        except Exception:  # noqa: BLE001
            native.log("error", entry["plugin"], f"menu on_click:\n{traceback.format_exc()}")


# --- plugin management (used by the settings UI) -----------------------------------

@_safe(default=[])
def list_plugins() -> list:
    return [p.as_dict() for p in sorted(manager.plugins.values(), key=lambda p: p.name.lower())]


@_safe(default=False)
def set_enabled(plugin_id: str, enabled: bool) -> bool:
    return manager.set_enabled(plugin_id, enabled)


@_safe(default=False)
def set_guarded(plugin_id: str, value: bool) -> bool:
    manager.set_guarded(plugin_id, value)
    return True


@_safe(default={"ok": False, "error": "internal error"})
def install(path: str) -> dict:
    try:
        info = manager.install(path)
    except (OSError, PluginError, UnicodeDecodeError) as e:
        return {"ok": False, "error": str(e)}
    return {"ok": not info.error, "error": info.error, "plugin": info.as_dict()}


@_safe(default={})
def inspect(path: str) -> dict:
    """Metadata of a .plugin file without installing it."""
    from . import elyx
    from .plugins import elyx_info, parse_metadata
    try:
        if elyx.is_archive(path):
            info = elyx_info(*elyx.read_archive_meta(path), path)
        else:
            with open(path, encoding="utf-8") as f:
                info = parse_metadata(f.read(), path)
    except SyntaxError as e:
        return {"error": f"syntax error, line {e.lineno}: {e.msg}"}
    except ImportError as e:
        return {"error": f"missing dependency: {e.name or e}"}
    except (OSError, PluginError, UnicodeDecodeError, ValueError) as e:
        return {"error": str(e)}
    d = info.as_dict()
    installed = manager.plugins.get(info.id)
    d["installed_version"] = installed.version if installed else ""
    return d


@_safe(default={})
def python_paths() -> dict:
    """A python to run tools like pip and yt-dlp, and where packages go."""
    from .plugins import _python_executable
    return {"executable": _python_executable(),
            "site_packages": os.path.join(manager.data_dir, "site-packages")}


@_safe(default="console failed")
def console(code: str) -> str:
    from . import console as _console
    return _console.run(code)


@_safe(default=[])
def plugin_log(plugin_id: str) -> list:
    return list(manager.logs.get(plugin_id, []))


@_safe(default=False)
def reload(plugin_id: str) -> bool:
    return manager.reload(plugin_id)


@_safe(default=False)
def dev_mode() -> bool:
    return manager.dev_mode


@_safe()
def set_dev_mode(enabled: bool):
    manager.set_dev_mode(enabled)


@_safe()
def uninstall(plugin_id: str):
    manager.uninstall(plugin_id)


@_safe(default=[])
def settings_describe(plugin_id: str, path: list) -> list:
    from ui.settings import describe
    inst = manager.instance(plugin_id)
    if inst is None:
        return []
    return describe(inst, list(path))


@_safe()
def settings_set(plugin_id: str, key: str, value):
    inst = manager.instance(plugin_id)
    if inst is not None:
        inst._xogram_setting_changed(key, value)


@_safe()
def settings_click(plugin_id: str, path: list):
    from ui.settings import click
    inst = manager.instance(plugin_id)
    if inst is not None:
        click(inst, list(path))


@_safe()
def alert_callback(callback, kind: str, index: int):
    callback(kind, index)


@_safe(default=False)
def is_plugin_enabled(plugin_id: str) -> bool:
    info = manager.plugins.get(plugin_id)
    return bool(info is not None and info.enabled and info.loaded)


@_safe(default=None)
def settings_get(plugin_id: str, key: str, default=None):
    inst = manager.instance(plugin_id)
    if inst is not None:
        return inst.get_setting(key, default)
    return default


@_safe(default=None)
def plugin_call(plugin_id: str, method: str, args: list):
    info = manager.plugins.get(plugin_id)
    if info is None or not info.enabled or not info.loaded:
        return None
    inst = manager.instance(plugin_id)
    if inst is None:
        return None
    fn = getattr(inst, method, None)
    if not callable(fn):
        return None
    return fn(*list(args))
