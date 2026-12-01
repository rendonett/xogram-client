"""exteraGram ``client_utils`` module for xogram."""

from __future__ import annotations

import queue as _queue
import threading
import traceback
from typing import Callable, Optional

from xogram_runtime import native, schema, scope, tl

STAGE_QUEUE = "stageQueue"
GLOBAL_QUEUE = "globalQueue"
CACHE_CLEAR_QUEUE = "cacheClearQueue"
SEARCH_QUEUE = "searchQueue"
PHONE_BOOK_QUEUE = "phoneBookQueue"
THEME_QUEUE = "themeQueue"
EXTERNAL_NETWORK_QUEUE = "externalNetworkQueue"
PLUGINS_QUEUE = "pluginsQueue"


# --- accounts -------------------------------------------------------------------

def get_selected_account() -> int:
    return native.impl.current_account()


def get_hook_account() -> Optional[int]:
    return scope.current()


_warned: set = set()


def _account(account: Optional[int], helper: str) -> int:
    if account is not None:
        return int(account)
    selected = get_selected_account()
    hooked = scope.current()
    if hooked is not None and hooked != selected and helper not in _warned:
        _warned.add(helper)
        native.log("warning", "client_utils",
                   f"{helper}() is using account {selected} because it is the one selected "
                   f"in the UI, but it was called while handling account {hooked}. "
                   f"Pass account={hooked}, or use get_client({hooked}). Logged once per helper.")
    return selected


# --- queues ---------------------------------------------------------------------------

class DispatchQueue:
    """Serial background queue, like Telegram Android's DispatchQueue."""

    def __init__(self, name: str):
        self.name = name
        self._q: _queue.Queue = _queue.Queue()
        self._thread = threading.Thread(target=self._run, name=f"xogram-{name}", daemon=True)
        self._thread.start()

    def _run(self):
        while True:
            fn = self._q.get()
            try:
                fn()
            except Exception:  # noqa: BLE001
                native.log("error", "run_on_queue", traceback.format_exc())

    def postRunnable(self, fn, delay: int = 0):
        if hasattr(fn, "run") and not callable(fn):
            fn = fn.run
        if delay > 0:
            timer = threading.Timer(delay / 1000, lambda: self._q.put(fn))
            timer.daemon = True
            timer.start()
        else:
            self._q.put(fn)
        return True


_queues: dict = {}
_queues_lock = threading.Lock()


def get_queue_by_name(name: str) -> DispatchQueue:
    with _queues_lock:
        if name not in _queues:
            _queues[name] = DispatchQueue(name)
        return _queues[name]


def run_on_queue(fn: Callable, queue: str = PLUGINS_QUEUE, delay_ms: int = 0):
    get_queue_by_name(queue).postRunnable(scope.wrap(fn), delay_ms)


# --- requests ------------------------------------------------------------------------------

class TLError:
    """TLRPC.TL_error look-alike passed to request callbacks."""

    def __init__(self, code: int, text: str):
        self.code = code
        self.text = text

    def __repr__(self):
        return f"TL_error(code={self.code}, text={self.text!r})"


def send_request(request, fn: Optional[Callable] = None, account: Optional[int] = None) -> int:
    acc = _account(account, "send_request")
    name = type(request).__name__
    data = request.serialize()
    callback = fn if fn is not None else (lambda r, e: None)
    if hasattr(callback, "run") and not callable(callback):
        callback = callback.run

    def done(ok: bool, payload: Optional[bytes], code: int, text: str):
        with scope.account(acc):
            try:
                if ok:
                    callback(schema().parse_result(name, payload), None)
                else:
                    callback(None, TLError(code, text))
            except Exception:  # noqa: BLE001
                native.log("error", "send_request", traceback.format_exc())

    result = {}

    def send():
        result["id"] = native.impl.send_request(acc, data, done)

    def blocked():
        done(False, None, 403, "BLOCKED_BY_USER")

    from xogram_runtime import guard
    guard.before_request(name, lambda: native.call_on_main(send), blocked)
    return result.get("id", 0)


# --- sending messages ------------------------------------------------------------------------

def _entities_bytes(entities) -> bytes:
    if not entities:
        return b""
    w = tl.Writer()
    schema().write_value(w, "Vector<MessageEntity>", list(entities), "entities")
    return w.getvalue()


def _parse_entities(data: bytes):
    if not data:
        return tl.ArrayList()
    return schema().read_value(tl.Reader(data), "Vector<MessageEntity>")


def _apply_parse_mode(text: str, parse_mode: Optional[str], entities=None):
    if not parse_mode:
        return text, entities
    from extera_utils.text_formatting import parse_text
    mode = parse_mode.lower()
    if mode not in ("html", "markdown"):
        raise ValueError(f"unsupported parse_mode {parse_mode!r}")
    parsed = parse_text(text, "HTML" if mode == "html" else "Markdown")
    return parsed["message"], parsed["entities"]


def _reply_id(reply) -> int:
    if reply is None:
        return 0
    if isinstance(reply, int):
        return reply
    for attr in ("getId", "id"):
        v = getattr(reply, attr, None)
        if callable(v):
            return int(v())
        if isinstance(v, int):
            return v
    return 0


def send_text(peer_id: int, text: str, replyToMsg=None, parse_mode: Optional[str] = None,
              account: Optional[int] = None, **kwargs):
    return send_message({"peer": peer_id, "message": text, "replyToMsg": replyToMsg,
                         **kwargs}, parse_mode=parse_mode, account=account)


def send_message(params: dict, parse_mode: Optional[str] = None, account: Optional[int] = None):
    acc = _account(account if account is not None else params.get("account"), "send_message")
    album = _album_paths(params)
    if len(album) > 1:
        return _send_album(acc, params, album, parse_mode)
    path = _media_path(params)
    if path:
        return _send_file(acc, params, path, parse_mode)
    text = params.get("message") or params.get("caption") or ""
    text, entities = _apply_parse_mode(text, parse_mode, params.get("entities"))
    peer = int(params["peer"])
    reply = _reply_id(params.get("replyToMsg") or params.get("reply_to_msg_id"))
    silent = params.get("notify") is False or bool(params.get("silent"))
    schedule = int(params.get("scheduleDate") or 0)
    ents = _entities_bytes(entities)
    from xogram_runtime import guard
    guard.before_send(
        peer,
        lambda: native.call_on_main(lambda: native.impl.send_text(acc, peer, text, ents, reply, silent, schedule)),
        lambda: None)
    return True


def _media_path(params: dict):
    for key in ("path", "photo", "document", "video", "audio", "photos"):
        value = params.get(key)
        if isinstance(value, (list, tuple)) and value:
            value = value[0]
        if isinstance(value, str) and value:
            return value
        if isinstance(value, PreparedFile):
            return value.path
        if hasattr(value, "getAbsolutePath"):
            return value.getAbsolutePath()
    return None


def _album_paths(params: dict) -> list:
    out = []
    for value in params.get("photos") or params.get("paths") or []:
        if isinstance(value, PreparedFile):
            value = value.path
        elif hasattr(value, "getAbsolutePath"):
            value = value.getAbsolutePath()
        if isinstance(value, str) and value:
            out.append(value)
    return out


def _send_album(acc: int, params: dict, paths: list, parse_mode):
    import os
    missing = [p for p in paths if not os.path.isfile(p)]
    if missing:
        native.log("error", "client_utils", f"send album: no such file {missing[0]!r}")
        return None
    caption = params.get("caption") or params.get("message") or ""
    caption, entities = _apply_parse_mode(caption, parse_mode, params.get("entities"))
    peer = int(params["peer"])
    reply = _reply_id(params.get("replyToMsg") or params.get("reply_to_msg_id"))
    silent = params.get("notify") is False or bool(params.get("silent"))
    as_photo = params.get("xogram_kind", "photo") == "photo"
    ents = _entities_bytes(entities)
    from xogram_runtime import guard
    guard.before_send(
        peer,
        lambda: native.call_on_main(lambda: native.impl.send_album(
            acc, peer, list(paths), caption, ents, as_photo, reply, silent)),
        lambda: None)
    return True


def _send_file(acc: int, params: dict, path: str, parse_mode):
    import os
    if not os.path.isfile(path):
        native.log("error", "client_utils", f"send file: no such file {path!r}")
        return None
    caption = params.get("caption") or params.get("message") or ""
    caption, entities = _apply_parse_mode(caption, parse_mode, params.get("entities"))
    peer = int(params["peer"])
    reply = _reply_id(params.get("replyToMsg") or params.get("reply_to_msg_id"))
    silent = params.get("notify") is False or bool(params.get("silent"))
    as_photo = (bool(params.get("photo") or params.get("photos"))
                or params.get("xogram_kind") == "photo")
    spoiler = bool(params.get("hasMediaSpoilers") or params.get("with_spoiler"))
    ents = _entities_bytes(entities)
    from xogram_runtime import guard
    guard.before_send(
        peer,
        lambda: native.call_on_main(lambda: native.impl.send_file(
            acc, peer, path, caption, ents, as_photo, reply, silent, spoiler)),
        lambda: None)
    return True


def _media_sender(kind: str):
    def send(peer_id: int, path: str, caption: Optional[str] = None, parse_mode: Optional[str] = None,
             account: Optional[int] = None, high_quality: bool = False, replyToMsg=None, **kwargs):
        return send_message({"peer": peer_id, "path": path, "caption": caption or "",
                             "xogram_kind": kind, "replyToMsg": replyToMsg, **kwargs},
                            parse_mode=parse_mode, account=account)
    send.__name__ = f"send_{kind}"
    return send


send_photo = _media_sender("photo")
send_document = _media_sender("document")
send_video = _media_sender("video")
send_audio = _media_sender("audio")


def edit_message(message_obj, text: Optional[str] = None, file_path=None, with_spoiler=None,
                 parse_mode: Optional[str] = None, account: Optional[int] = None):
    if text is None:
        return None
    acc = _account(account, "edit_message")
    text, entities = _apply_parse_mode(text, parse_mode)
    owner = getattr(message_obj, "messageOwner", message_obj)
    req = schema().by_name["TL_messages_editMessage"]()
    peer = native.impl.input_peer(acc, message_obj.getDialogId())
    if not peer:
        native.log("error", "client_utils", "edit_message: unknown peer")
        return None
    req.peer = schema().parse(peer)
    req.id = owner.id
    req.message = text
    if entities:
        req.entities = tl.ArrayList(entities)
    return send_request(req, None, account=acc)


class SendMessageParams:
    """SendMessagesHelper.SendMessageParams for on_send_message_hook."""

    def __init__(self):
        self.peer = 0
        self.message = None
        self.caption = None
        self.caption_entities = None
        self.entities = tl.ArrayList()
        self.replyToMsg = None
        self.replyToTopMsg = None
        self.reply_to_msg_id = 0
        self.notify = True
        self.scheduleDate = 0
        self.photo = None
        self.document = None
        self.path = None
        self.params = None
        self.replyMarkup = None
        self.ttl = 0

    @classmethod
    def from_native(cls, d: dict) -> "SendMessageParams":
        p = cls()
        p.peer = d.get("peer", 0)
        p.message = d.get("message")
        p.entities = _parse_entities(d.get("entities") or b"")
        p.reply_to_msg_id = d.get("reply_to_msg_id", 0)
        if p.reply_to_msg_id:
            from org.telegram.messenger import MessageObject
            p.replyToMsg = MessageObject.minimal(p.peer, p.reply_to_msg_id)
        p.notify = not d.get("silent", False)
        p.scheduleDate = d.get("schedule_date", 0)
        return p

    def to_native(self) -> dict:
        return {
            "message": self.message if isinstance(self.message, str) else "",
            "entities": _entities_bytes(self.entities),
            "silent": not self.notify,
            "schedule_date": int(self.scheduleDate or 0),
        }

    @classmethod
    def of(cls, *args) -> "SendMessageParams":
        """``SendMessageParams.of(...)``: the text overload (message, peer, replyToMsg,
        replyToTopMsg, webPage, searchLinks, entities, replyMarkup, params, notify,
        scheduleDate, ...) and the media ones (photo/document first, then path, peer, ...)."""
        p = cls()
        if args and (isinstance(args[0], str) or args[0] is None):
            names = ("message", "peer", "replyToMsg", "replyToTopMsg", None, None,
                     "entities", "replyMarkup", "params", "notify", "scheduleDate")
            for name, value in zip(names, args):
                if name and value is not None:
                    setattr(p, name, value)
            if p.entities is None:
                p.entities = tl.ArrayList()
            return p
        if args:
            if isinstance(args[0], PreparedFile) and args[0].kind == "photo":
                p.photo = args[0]
            else:
                p.document = args[0]
        rest = list(args[1:])
        p.path = next((a for a in rest if isinstance(a, str) and a), None)
        p.peer = _first_peer(rest) or 0
        p.replyToMsg = next((a for a in rest if _is_message(a)), None)
        caption = next((a for a in rest if isinstance(a, str) and a and a != p.path), None)
        p.caption = caption
        return p

    def as_dict(self) -> dict:
        d = {"peer": self.peer, "message": self.message, "caption": self.caption,
             "entities": self.entities, "replyToMsg": self.replyToMsg,
             "notify": self.notify, "scheduleDate": self.scheduleDate, "path": self.path}
        if self.photo is not None:
            d["photo"] = self.photo
        if self.document is not None:
            d["document"] = self.document
        if self.reply_to_msg_id and not self.replyToMsg:
            d["reply_to_msg_id"] = self.reply_to_msg_id
        return d


class PreparedFile:
    """What ``generatePhotoSizes`` & co. return on desktop: just a local file to upload."""

    def __init__(self, path: str, kind: str = "document"):
        self.path = path
        self.kind = kind

    def getAbsolutePath(self) -> str:
        return self.path

    def __repr__(self):
        return f"PreparedFile({self.kind}, {self.path!r})"


def _is_message(x) -> bool:
    return hasattr(x, "messageOwner") or (hasattr(x, "getId") and hasattr(x, "getDialogId"))


def _first_peer(args):
    for a in args:
        if isinstance(a, int) and not isinstance(a, bool) and a != 0:
            return a
    return None


def _account_of(x, fallback: Optional[int]) -> int:
    if isinstance(x, int) and not isinstance(x, bool):
        return x
    for attr in ("account", "currentAccount"):
        v = getattr(x, attr, None)
        if isinstance(v, int):
            return v
    getter = getattr(x, "getCurrentAccount", None)
    if callable(getter):
        return int(getter())
    return _account(fallback, "SendMessagesHelper")


class _either:
    """Method callable both on the class (``SendMessagesHelper.sendMessage(p)``, as plugins
    sometimes write it) and on an instance (``get_send_messages_helper().sendMessage(p)``)."""

    def __init__(self, fn):
        self.fn = fn

    def __get__(self, obj, cls):
        import functools
        return functools.partial(self.fn, obj)


class SendMessagesHelper:
    """Desktop ``SendMessagesHelper``: sending text and local files; the Android-only
    machinery (upload delegates, VideoEditedInfo, stickers) is ignored."""

    SendMessageParams = SendMessageParams

    class SendingMediaInfo:
        def __init__(self):
            self.path = None
            self.uri = None
            self.caption = None
            self.entities = None
            self.isVideo = False
            self.ttl = 0
            self.hasMediaSpoilers = False

    def __init__(self, account: Optional[int] = None):
        self.currentAccount = account

    @classmethod
    def getInstance(cls, account: Optional[int] = None) -> "SendMessagesHelper":
        return cls(_account(account, "SendMessagesHelper.getInstance"))

    def __getattr__(self, attr):
        from xogram_runtime.java_compat import UnsupportedOnDesktop
        raise UnsupportedOnDesktop(f"SendMessagesHelper.{attr}")

    @_either
    def sendMessage(self, params, *args):
        if isinstance(params, SendMessageParams):
            params = params.as_dict()
        elif not isinstance(params, dict):
            raise TypeError(f"sendMessage: unexpected {type(params).__name__}")
        account = self.currentAccount if self is not None else None
        return send_message(params, account=account)

    @_either
    def generatePhotoSizes(self, path, uri=None, *args):
        import os
        path = getattr(path, "getAbsolutePath", lambda: path)()
        if not isinstance(path, str) or not os.path.isfile(path):
            return None
        return PreparedFile(path, "photo")

    # prepareSending*: the first argument is AccountInstance (or an account number).

    @staticmethod
    def _send(acc_arg, path, peer, kind, caption=None, entities=None, reply=None,
              notify=True, schedule=0):
        if not path or not peer:
            native.log("error", "SendMessagesHelper",
                       f"prepareSending: need a file and a dialog id (got {path!r}, {peer!r})")
            return None
        acc = _account_of(acc_arg, None)
        params = {"peer": int(peer), "path": path, "caption": str(caption or ""),
                  "xogram_kind": kind, "replyToMsg": reply, "entities": entities,
                  "notify": notify, "scheduleDate": schedule}
        return send_message(params, account=acc)

    @staticmethod
    def _loose(args, kind):
        """Photo/video overloads changed between Telegram versions: pick values by type."""
        path = args[1] if len(args) > 1 else None
        path = getattr(path, "getAbsolutePath", lambda: path)()
        rest = list(args[2:])
        peer = _first_peer(rest)
        after = rest[rest.index(peer) + 1:] if peer in rest else rest
        reply = next((a for a in after if _is_message(a)), None)
        caption = next((a for a in after if isinstance(a, str) and a), None)
        entities = next((a for a in after if isinstance(a, list) and a and
                         not isinstance(a[0], (str, int))), None)
        return SendMessagesHelper._send(args[0] if args else None, path, peer, kind,
                                        caption, entities, reply)

    @staticmethod
    def prepareSendingPhoto(*args):
        return SendMessagesHelper._loose(args, "photo")

    @staticmethod
    def prepareSendingVideo(*args):
        return SendMessagesHelper._loose(args, "video")

    @staticmethod
    def prepareSendingDocument(*args):
        # (accountInstance, path, originalPath, uri, caption, mime, dialogId, replyToMsg,
        #  replyToTopMsg, ...) — stable across versions.
        a = list(args) + [None] * 9
        path = a[1] or a[2]
        path = getattr(path, "getAbsolutePath", lambda: path)()
        kind = "audio" if isinstance(a[5], str) and a[5].startswith("audio/") else "document"
        return SendMessagesHelper._send(a[0], path, a[6], kind, a[4], None, a[7])

    @staticmethod
    def _album(acc_arg, paths, peer, kind, caption, entities, reply):
        if len(paths) == 1:
            return SendMessagesHelper._send(acc_arg, paths[0], peer, kind, caption, entities,
                                            reply)
        if not paths or not peer:
            native.log("error", "SendMessagesHelper", "prepareSending: no files or dialog id")
            return None
        params = {"peer": int(peer), "paths": paths, "caption": str(caption or ""),
                  "xogram_kind": kind, "replyToMsg": reply, "entities": entities}
        return send_message(params, account=_account_of(acc_arg, None))

    @staticmethod
    def prepareSendingDocuments(*args):
        # (accountInstance, paths, originalPaths, uris, caption, mime, dialogId, replyToMsg, ...)
        a = list(args) + [None] * 9
        paths = [getattr(p, "getAbsolutePath", lambda p=p: p)() for p in (a[1] or a[2] or [])]
        SendMessagesHelper._album(a[0], paths, a[6], "document", a[4], None, a[7])
        return None

    @staticmethod
    def prepareSendingMedia(*args):
        # (accountInstance, ArrayList<SendingMediaInfo>, dialogId, replyToMsg, replyToTopMsg, ...)
        # Photos and videos go as one album (split by 10 by the client), like on Android.
        a = list(args) + [None] * 5
        infos = list(a[1] or [])
        paths = [i.path or (i.uri if isinstance(i.uri, str) else None) for i in infos]
        paths = [p for p in paths if p]
        captioned = next((i for i in infos if i.caption), None)
        SendMessagesHelper._album(a[0], paths, a[2], "photo",
                                  captioned.caption if captioned else None,
                                  captioned.entities if captioned else None, a[3])
        return None


# --- controllers (minimal desktop equivalents) --------------------------------------------------

class _User:
    def __init__(self, d: dict):
        self.__dict__.update(d)
        self.id = d.get("id", 0)
        self.first_name = d.get("first_name", "")
        self.last_name = d.get("last_name", "")
        self.username = d.get("username", "")
        self.bot = d.get("bot", False)
        self.premium = d.get("premium", False)
        self.title = d.get("title", "")


class UserConfig:
    def __init__(self, account: int):
        self.currentAccount = account

    def getCurrentUser(self):
        d = native.impl.self_user(self.currentAccount)
        return _User(d) if d else None

    def getClientUserId(self) -> int:
        d = native.impl.self_user(self.currentAccount)
        return d["id"] if d else 0

    def isClientActivated(self) -> bool:
        return bool(native.impl.self_user(self.currentAccount))


def _tl_peer(d: dict):
    """TLRPC.User / TLRPC.Chat built from the client's cached peer."""
    TL = schema().by_name
    kind = d.get("type")
    if kind == "user":
        return TL["TL_user"](
            id=d["id"], access_hash=d.get("access_hash", 0), first_name=d.get("first_name", ""),
            last_name=d.get("last_name", ""), username=d.get("username") or None,
            phone=d.get("phone") or None, bot=bool(d.get("bot")), premium=bool(d.get("premium")),
            self=bool(d.get("is_self")))
    if kind == "channel":
        return TL["TL_channel"](
            id=-d["id"], access_hash=d.get("access_hash", 0), title=d.get("title", ""),
            username=d.get("username") or None, megagroup=bool(d.get("megagroup")),
            broadcast=bool(d.get("broadcast")), photo=TL["TL_chatPhotoEmpty"](), date=0)
    return TL["TL_chat"](id=-d["id"], title=d.get("title", ""), photo=TL["TL_chatPhotoEmpty"](),
                         participants_count=0, date=0, version=0)


class MessagesController:
    def __init__(self, account: int):
        self.currentAccount = account

    def _peer(self, peer_id):
        d = native.impl.peer_info(self.currentAccount, int(peer_id))
        return _tl_peer(d) if d else None

    def getUser(self, user_id):
        return self._peer(abs(int(user_id)))

    def getChat(self, chat_id):
        return self._peer(-abs(int(chat_id)))

    def getInputPeer(self, peer_id):
        if hasattr(peer_id, "user_id") or hasattr(peer_id, "channel_id"):
            peer_id = getattr(peer_id, "user_id", 0) or -(getattr(peer_id, "channel_id", 0)
                                                           or getattr(peer_id, "chat_id", 0))
        data = native.impl.input_peer(self.currentAccount, int(peer_id))
        return schema().parse(data) if data else None

    def getInputUser(self, user_id):
        peer = self.getInputPeer(abs(int(user_id)))
        TL = schema().by_name
        if type(peer).__name__ == "TL_inputPeerUser":
            return TL["TL_inputUser"](user_id=peer.user_id, access_hash=peer.access_hash)
        if type(peer).__name__ == "TL_inputPeerSelf":
            return TL["TL_inputUserSelf"]()
        return TL["TL_inputUserEmpty"]()

    def getInputChannel(self, channel_id):
        peer = self.getInputPeer(-abs(int(channel_id)))
        TL = schema().by_name
        if type(peer).__name__ == "TL_inputPeerChannel":
            return TL["TL_inputChannel"](channel_id=peer.channel_id, access_hash=peer.access_hash)
        return TL["TL_inputChannelEmpty"]()

    def openByUserName(self, username, *args):
        native.impl.open_username(str(username).lstrip("@"))

    def deleteMessages(self, ids, randoms=None, encrypted=None, dialog_id=0, for_all=False, *args):
        """Deletes through the API; the client applies the resulting updates."""
        TL = schema().by_name
        ids = [int(i) for i in (ids or [])]
        if not ids:
            return
        peer = self.getInputPeer(dialog_id) if dialog_id else None
        if type(peer).__name__ == "TL_inputPeerChannel":
            req = TL["TL_channels_deleteMessages"](
                channel=TL["TL_inputChannel"](channel_id=peer.channel_id, access_hash=peer.access_hash),
                id=tl.ArrayList(ids))
        else:
            req = TL["TL_messages_deleteMessages"](revoke=bool(for_all), id=tl.ArrayList(ids))
        send_request(req, None, account=self.currentAccount)

    def putUsers(self, *args):
        pass

    putChats = putUser = putChat = putUsers

    def getDialogs(self, folder_id: int = 0):
        """TLRPC.Dialog list; ``dialog.id`` is the Android dialog id, as in TLRPC."""
        TL = schema().by_name
        result = tl.ArrayList()
        for d in native.impl.dialogs(self.currentAccount, int(folder_id or 0)):
            did = d["id"]
            if d["type"] == "user":
                peer = TL["TL_peerUser"](user_id=did)
            elif d["type"] == "channel":
                peer = TL["TL_peerChannel"](channel_id=-did)
            else:
                peer = TL["TL_peerChat"](chat_id=-did)
            dialog = TL["TL_dialog"](peer=peer, unread_count=d["unread_count"], pinned=d["pinned"],
                                     top_message=d["top_message"],
                                     folder_id=d["folder_id"] or None,
                                     notify_settings=TL["TL_peerNotifySettings"]())
            object.__setattr__(dialog, "id", did)
            result.append(dialog)
        return result

    def getAllDialogs(self):
        out = self.getDialogs(0)
        out.extend(self.getDialogs(1))
        return out

    def getDialog(self, dialog_id):
        for dialog in self.getAllDialogs():
            if dialog.id == int(dialog_id):
                return dialog
        return None

    def getUserFull(self, user_id):
        d = native.impl.peer_full(self.currentAccount, abs(int(user_id)))
        if not d or d.get("type") != "user":
            return None
        TL = schema().by_name
        return TL["TL_userFull"](id=d["id"], about=d.get("about") or None,
                                 common_chats_count=d.get("common_chats_count", 0),
                                 settings=TL["TL_peerSettings"](),
                                 notify_settings=TL["TL_peerNotifySettings"]())

    def getChatFull(self, chat_id):
        d = native.impl.peer_full(self.currentAccount, -abs(int(chat_id)))
        if not d or d.get("type") == "user":
            return None
        TL = schema().by_name
        cls = TL["TL_channelFull"] if d["type"] == "channel" else TL["TL_chatFull"]
        full = cls(id=-d["id"], about=d.get("about") or "",
                   notify_settings=TL["TL_peerNotifySettings"]())
        if "participants_count" in d:
            full.participants_count = d["participants_count"]
        return full

    def isDialogMuted(self, dialog_id, *args) -> bool:
        d = native.impl.peer_full(self.currentAccount, int(dialog_id))
        return bool(d and d.get("muted"))

    def getPeerId(self, peer) -> int:
        if isinstance(peer, int):
            return peer
        return (getattr(peer, "user_id", 0) or -(getattr(peer, "channel_id", 0)
                                                 or getattr(peer, "chat_id", 0)))


class _Unsupported:
    def __init__(self, name: str, account: int):
        self._name, self.currentAccount = name, account

    def __getattr__(self, attr):
        from xogram_runtime.java_compat import UnsupportedOnDesktop
        raise UnsupportedOnDesktop(f"{self._name}.{attr}")


def get_user_config(account: Optional[int] = None):
    return UserConfig(_account(account, "get_user_config"))


def get_messages_controller(account: Optional[int] = None):
    return MessagesController(_account(account, "get_messages_controller"))


def _unsupported_getter(name: str, has_account: bool = True):
    def getter(account: Optional[int] = None):
        acc = _account(account, f"get_{name}") if has_account else 0
        return _Unsupported(name, acc)
    return getter


get_contacts_controller = _unsupported_getter("ContactsController")
get_media_data_controller = _unsupported_getter("MediaDataController")
get_connections_manager = _unsupported_getter("ConnectionsManager")
get_location_controller = _unsupported_getter("LocationController")
get_notifications_controller = _unsupported_getter("NotificationsController")
get_messages_storage = _unsupported_getter("MessagesStorage")
def get_send_messages_helper(account: Optional[int] = None):
    return SendMessagesHelper(_account(account, "get_send_messages_helper"))

def get_file_loader(account: Optional[int] = None):
    from org.telegram.messenger import FileLoader
    return FileLoader.getInstance(_account(account, "get_file_loader"))

get_secret_chat_helper = _unsupported_getter("SecretChatHelper")
get_download_controller = _unsupported_getter("DownloadController")
get_notifications_settings = _unsupported_getter("NotificationsSettings")
def get_notification_center(account: Optional[int] = None):
    from org.telegram.messenger import NotificationCenter
    return NotificationCenter.getInstance(_account(account, "get_notification_center"))

get_media_controller = _unsupported_getter("MediaController", has_account=False)


class _Activity:
    """Truthy placeholder for Android Context/Activity (dialogs take one)."""

    def __bool__(self):
        return True


class Fragment:
    def __init__(self, chat):
        self._chat = chat or {}

    def getParentActivity(self):
        return _Activity()

    def getContext(self):
        return _Activity()

    def getCurrentAccount(self) -> int:
        return self._chat.get("account", get_selected_account())

    def getDialogId(self) -> int:
        return self._chat.get("peer", 0)

    def presentFragment(self, fragment, *args) -> bool:
        present = getattr(fragment, "xogram_present", None)
        if present is None:
            from xogram_runtime.java_compat import UnsupportedOnDesktop
            raise UnsupportedOnDesktop(type(fragment).__name__)
        present()
        return True


def get_last_fragment():
    return Fragment(native.impl.current_chat())


def get_account_instance(account: Optional[int] = None):
    return AccountClient(_account(account, "get_account_instance"))


class NotificationCenterDelegate:
    def didReceivedNotification(self, id: int, account: int, args):
        pass


class AccountClient:
    """client_utils helpers bound to one account (``self.client(account)``)."""

    def __init__(self, account: int):
        self.account = account
        self.currentAccount = account

    def __getattr__(self, name):
        fn = globals().get(name)
        if not callable(fn):
            raise AttributeError(name)

        def bound(*args, **kwargs):
            kwargs.setdefault("account", self.account)
            return fn(*args, **kwargs)
        return bound

    def getCurrentAccount(self):
        return self.account


def get_client(account: Optional[int] = None) -> AccountClient:
    if account is None:
        account = scope.current()
    if account is None:
        account = get_selected_account()
    return AccountClient(int(account))


def RequestCallback(fn):
    return fn




from android_utils import log, run_on_ui_thread  # noqa: E402,F401

get_current_fragment = get_last_fragment
