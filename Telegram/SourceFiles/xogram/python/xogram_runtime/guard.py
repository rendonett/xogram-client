"""Asks before risky actions of the plugins the user chose to watch.

Off for every plugin until turned on in its window: some plugins exist to
delete chats or to send a lot, and that is fine. A watched plugin gets a
question before a destructive request or a burst of messages to many chats.
"""

from __future__ import annotations

import sys
import threading
import time

from . import native

RISKY = {
    "TL_messages_deleteHistory": "delete the history of a chat",
    "TL_messages_deleteMessages": "delete messages",
    "TL_messages_deleteChat": "delete a group",
    "TL_messages_deleteChatUser": "remove someone from a group",
    "TL_messages_deleteScheduledMessages": "delete scheduled messages",
    "TL_channels_deleteMessages": "delete messages in a channel",
    "TL_channels_deleteHistory": "delete the history of a channel",
    "TL_channels_deleteChannel": "delete a channel or a group",
    "TL_channels_leaveChannel": "leave a channel or a group",
    "TL_channels_editBanned": "ban or restrict someone",
    "TL_contacts_deleteContacts": "delete contacts",
    "TL_contacts_block": "block someone",
    "TL_photos_deletePhotos": "delete profile photos",
    "TL_stories_deleteStories": "delete stories",
    "TL_account_deleteAccount": "delete the account",
    "TL_account_resetAuthorization": "end a session",
    "TL_auth_resetAuthorizations": "end all other sessions",
    "TL_auth_logOut": "log out",
    "TL_messages_forwardMessages": "forward messages",
}

BURST_CHATS = 5           # messages to this many chats …
BURST_WINDOW = 60.0       # … within this many seconds count as mass sending
ALLOW_FOR = 600.0         # an allowed burst is not asked about for this long

_manager = None
_lock = threading.Lock()
_sends: dict[str, list] = {}       # plugin -> [(time, peer)]
_allowed_until: dict[str, float] = {}
_waiting: dict[str, list] = {}     # sends held while the question is open


def bind(manager) -> None:
    global _manager
    _manager = manager


def caller_plugin() -> str | None:
    """The plugin whose code is on the stack, if any."""
    if _manager is None:
        return None
    frame = sys._getframe(1)
    while frame is not None:
        pid = frame.f_globals.get("__id__")
        if isinstance(pid, str) and pid in _manager.plugins:
            return pid
        path = frame.f_globals.get("__file__")
        if isinstance(path, str) and path:
            by_file = _manager.plugin_for_file(path)
            if by_file is not None:
                return by_file
        frame = frame.f_back
    return None


def _ask(pid: str, what: str, proceed, cancel) -> None:
    info = _manager.plugins.get(pid)
    name = info.name if info else pid
    spec = {
        "title": f"{name} wants to {what}",
        "message": "You asked to be warned about risky actions of this "
                   "plugin. Allow it this time?",
        "items": [],
        "buttons": [
            {"which": -2, "text": "Block"},
            {"which": -1, "text": "Allow", "red": True},
        ],
        "cancelable": True,
    }
    answered = {"done": False}

    def callback(kind: str, index: int):
        if answered["done"]:
            return
        answered["done"] = True
        if kind == "button" and index == -1:
            proceed()
        else:
            cancel()

    native.call_on_main(lambda: native.impl.show_alert(spec, callback))


def before_request(name: str, proceed, cancel) -> None:
    pid = caller_plugin()
    what = RISKY.get(name)
    if pid is None or what is None or not _manager.guarded(pid):
        proceed()
        return
    _ask(pid, what, proceed, cancel)


def before_send(peer, proceed, cancel) -> None:
    pid = caller_plugin()
    if pid is None or not _manager.guarded(pid):
        proceed()
        return
    now = time.monotonic()
    with _lock:
        log = [(t, p) for t, p in _sends.get(pid, []) if now - t < BURST_WINDOW]
        log.append((now, peer))
        _sends[pid] = log
        chats = len({p for _, p in log})
        if chats < BURST_CHATS or _allowed_until.get(pid, 0) > now:
            should_proceed = True
            need_ask = False
        else:
            should_proceed = False
            waiting = _waiting.get(pid)
            if waiting is not None:
                waiting.append((proceed, cancel))
                need_ask = False
            else:
                _waiting[pid] = [(proceed, cancel)]
                need_ask = True

    if should_proceed:
        proceed()
        return
    if not need_ask:
        return

    def answer(allowed: bool):
        with _lock:
            if allowed:
                _allowed_until[pid] = time.monotonic() + ALLOW_FOR
            queued = _waiting.pop(pid, [])
        for go, stop in queued:
            (go if allowed else stop)()

    _ask(pid, f"send messages to {chats} chats in a minute",
         lambda: answer(True), lambda: answer(False))
