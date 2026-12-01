"""``org.telegram.messenger``: the few Android classes plugins use as data."""

from __future__ import annotations

import os

from xogram_runtime import native, schema, tl
from xogram_runtime.java_compat import stub_class


class MessageObject:
    """Desktop stand-in for Telegram Android's MessageObject."""

    def __init__(self, account: int = 0, message=None, *args, **kwargs):
        self.currentAccount = account
        self.messageOwner = message
        self.messageText = getattr(message, "message", "") if message is not None else ""
        self.caption = None

    @classmethod
    def from_native(cls, d: dict) -> "MessageObject":
        s = schema()
        TL = s.by_name
        msg = TL["TL_message"]()
        msg.id = d.get("id", 0)
        msg.out = bool(d.get("out", False))
        msg.date = d.get("date", 0)
        msg.message = d.get("text", "")
        dialog = d.get("dialog_id", 0)
        kind = d.get("peer_type")
        if dialog > 0:
            msg.peer_id = TL["TL_peerUser"](user_id=dialog)
        elif kind == "channel":
            msg.peer_id = TL["TL_peerChannel"](channel_id=-dialog)
        elif kind is None and -dialog > 1000000000000:   # Bot API style id
            msg.peer_id = TL["TL_peerChannel"](channel_id=-dialog - 1000000000000)
        else:
            msg.peer_id = TL["TL_peerChat"](chat_id=-dialog)
        sender = d.get("from_id", 0)
        if sender > 0:
            msg.from_id = TL["TL_peerUser"](user_id=sender)
        elif sender < 0:
            msg.from_id = TL["TL_peerChannel"](channel_id=-sender)
        if d.get("entities"):
            msg.entities = s.read_value(tl.Reader(d["entities"]), "Vector<MessageEntity>")
        msg.__dict__["_dialog_id"] = dialog
        obj = cls(d.get("account", 0), msg)
        obj._dialog_id = dialog
        return obj

    @classmethod
    def minimal(cls, dialog_id: int, msg_id: int) -> "MessageObject":
        return cls.from_native({"dialog_id": dialog_id, "id": msg_id})

    def getId(self) -> int:
        return getattr(self.messageOwner, "id", 0)

    def getDialogId(self) -> int:
        return getattr(self, "_dialog_id", 0) or getattr(self.messageOwner, "dialog_id", 0)

    def getChatId(self) -> int:
        d = self.getDialogId()
        return -d if d < 0 else 0

    def getFromChatId(self) -> int:
        sender = getattr(self.messageOwner, "from_id", None)
        if sender is None:
            return self.getDialogId()
        return sender.user_id or -(sender.channel_id or sender.chat_id)

    def getSenderId(self) -> int:
        return self.getFromChatId()

    def isOut(self) -> bool:
        return bool(getattr(self.messageOwner, "out", False))

    isOutOwner = isOut

    def getMessageText(self):
        return self.messageText

    def isSent(self) -> bool:
        return True

    @staticmethod
    def getDialogId_static(message) -> int:
        return message.dialog_id


class _DisplaySize:
    x, y = 1920, 1080


class AndroidUtilities:
    density = 1.0
    displaySize = _DisplaySize()

    @staticmethod
    def dp(value):
        return int(round(value))

    @staticmethod
    def dpf2(value):
        return float(value)

    @staticmethod
    def bold(text=""):
        return str(text)

    @staticmethod
    def hideKeyboard(*args):
        pass

    @staticmethod
    def showKeyboard(*args):
        pass

    @staticmethod
    def isTablet():
        return True

    @staticmethod
    def cancelRunOnUIThread(*args):
        pass

    @staticmethod
    def runOnUIThread(runnable, delay=0):
        from android_utils import run_on_ui_thread
        run_on_ui_thread(runnable, delay)

    @staticmethod
    def addToClipboard(text):
        native.call_on_main(lambda: native.impl.set_clipboard(str(text)))
        return True


class _SelectedAccount(type):
    @property
    def selectedAccount(cls):
        return native.impl.current_account()


class UserConfig(metaclass=_SelectedAccount):
    MAX_ACCOUNT_COUNT = 32

    @staticmethod
    def getInstance(account):
        from client_utils import UserConfig as Impl
        return Impl(account)


class MessagesController:
    @staticmethod
    def getInstance(account):
        from client_utils import MessagesController as Impl
        return Impl(account)


class _Locale:
    def getLanguage(self):
        return LocaleController.getCurrentLanguage()

    def toString(self):
        return self.getLanguage()


class _LocaleInfo:
    def __init__(self, code):
        self.shortName = self.pluralLangCode = code
        self.name = self.nameEnglish = code

    def getLangCode(self):
        return self.shortName


class LocaleController:
    """Strings resolve to the fallback text (key names on Android)."""

    isRTL = False

    @staticmethod
    def getString(*args):
        return str(args[-1]) if args else ""

    @staticmethod
    def formatString(*args):
        if len(args) < 2:
            return ""
        text = str(args[1])
        try:
            return text % tuple(args[2:]) if len(args) > 2 else text
        except (TypeError, ValueError):
            return text

    @staticmethod
    def formatPluralString(key, count, *args):
        return f"{count} {key}"

    @staticmethod
    def getCurrentLanguage():
        lang = getattr(native.impl, "language", lambda: "en")() or "en"
        return lang.split("-")[0]

    @staticmethod
    def getInstance():
        return LocaleController

    @staticmethod
    def getCurrentLocale():
        return _Locale()

    @staticmethod
    def getCurrentLocaleInfo():
        return _LocaleInfo(LocaleController.getCurrentLanguage())


class _Context:
    """ApplicationLoader.applicationContext: directories map to the plugin data dir."""

    def _dir(self, name):
        from java.io import File
        path = native.impl.paths()["data"] if name == "files" else native.impl.paths()["cache"]
        f = File(path)
        f.mkdirs()
        return f

    def getFilesDir(self):
        return self._dir("files")

    def getCacheDir(self):
        return self._dir("cache")

    getExternalCacheDir = getCacheDir

    def getExternalFilesDir(self, *args):
        return self._dir("files")

    def getPackageName(self):
        return "org.xogram.desktop"

    def __bool__(self):
        return True

    def __getattr__(self, name):
        from xogram_runtime.java_compat import UnsupportedOnDesktop
        raise UnsupportedOnDesktop(f"Context.{name}")


class ApplicationLoader:
    applicationContext = _Context()

    @staticmethod
    def getFilesDirFixed():
        return ApplicationLoader.applicationContext.getFilesDir()


class BuildVars:
    DEBUG_VERSION = False
    LOGS_ENABLED = True
    BUILD_VERSION_STRING = native.impl.app_version() if hasattr(native, "impl") else ""


class ChatObject:
    @staticmethod
    def isChannel(chat) -> bool:
        return type(chat).__name__ in ("TL_channel", "TL_channelForbidden")

    @staticmethod
    def isChannelAndNotMegaGroup(chat) -> bool:
        return ChatObject.isChannel(chat) and not getattr(chat, "megagroup", False)

    @staticmethod
    def isMegagroup(chat) -> bool:
        return ChatObject.isChannel(chat) and bool(getattr(chat, "megagroup", False))


class UserObject:
    @staticmethod
    def getUserName(user) -> str:
        return " ".join(x for x in (getattr(user, "first_name", ""), getattr(user, "last_name", "")) if x)

    getFirstName = staticmethod(lambda user, *a: getattr(user, "first_name", "") or "")

    @staticmethod
    def isUserSelf(user) -> bool:
        return bool(getattr(user, "self", False))


class FileLog:
    @staticmethod
    def d(msg):
        native.log("debug", "FileLog", str(msg))

    @staticmethod
    def e(msg, *args):
        native.log("error", "FileLog", str(msg))


class Utilities:
    @staticmethod
    def random():
        import random
        return random.Random()

    class Callback:
        """``Utilities.Callback(fn)``: Java functional interface wrapper."""

        def __init__(self, fn=None):
            self._fn = fn

        def run(self, *args):
            return self._fn(*args) if self._fn else None

        __call__ = run

    Callback2 = Callback3 = Callback0Return = CallbackReturn = Callback




class ProxyInfo:
    """SharedConfig.ProxyInfo(address, port, username, password, secret)."""

    def __init__(self, address="", port=0, username="", password="", secret=""):
        self.address = str(address or "")
        self.port = int(port or 0)
        self.username = str(username or "")
        self.password = str(password or "")
        self.secret = str(secret or "")

    def to_spec(self) -> dict:
        return {"host": self.address, "port": self.port, "user": self.username,
                "password": self.password, "secret": self.secret,
                "type": "mtproto" if self.secret else "socks5"}

    @classmethod
    def from_spec(cls, d: dict) -> "ProxyInfo":
        return cls(d.get("host"), d.get("port"), d.get("user"), d.get("password"), d.get("secret"))

    def __eq__(self, other):
        return isinstance(other, ProxyInfo) and self.to_spec() == other.to_spec()

    __hash__ = object.__hash__

    def __repr__(self):
        return f"ProxyInfo({self.address}:{self.port})"


class _SharedConfigMeta(type):
    """Proxy fields of SharedConfig map to the client's real proxy settings."""

    def _state(cls) -> dict:
        return native.impl.proxy_state()

    @property
    def proxyEnabled(cls) -> bool:
        return bool(cls._state().get("enabled"))

    @proxyEnabled.setter
    def proxyEnabled(cls, value):
        native.impl.proxy_apply(None, bool(value))

    @property
    def currentProxy(cls):
        current = cls._state().get("current")
        return ProxyInfo.from_spec(current) if current else None

    @currentProxy.setter
    def currentProxy(cls, proxy):
        if proxy is None:
            native.impl.proxy_apply(None, False)
        else:
            native.impl.proxy_apply(proxy.to_spec(), cls.proxyEnabled)

    @property
    def proxyList(cls):
        from xogram_runtime.tl import ArrayList
        return ArrayList(ProxyInfo.from_spec(p) for p in cls._state().get("list", []))

    def __getattr__(cls, name):
        if name.startswith("_"):
            raise AttributeError(name)
        return stub_class(f"org.telegram.messenger.SharedConfig.{name}")


class SharedConfig(metaclass=_SharedConfigMeta):
    ProxyInfo = ProxyInfo

    @staticmethod
    def addProxy(proxy, port=None, username="", password="", secret=""):
        if not isinstance(proxy, ProxyInfo):
            proxy = ProxyInfo(proxy, port, username, password, secret)
        native.impl.proxy_edit(proxy.to_spec(), True)
        return proxy

    @staticmethod
    def deleteProxy(proxy):
        native.impl.proxy_edit(proxy.to_spec(), False)

    @staticmethod
    def isProxyEnabled() -> bool:
        return SharedConfig.proxyEnabled

    @staticmethod
    def saveProxyList():
        pass

    loadProxyList = saveConfig = saveConfigSync = saveProxyList


def _document_of(obj):
    """TLRPC.Document from a Document / Message / MessageObject."""
    if obj is None:
        return None
    if type(obj).__name__ in ("TL_document",):
        return obj
    owner = getattr(obj, "messageOwner", obj)
    media = getattr(owner, "media", None)
    return getattr(media, "document", None)


def _message_ids(parent):
    if parent is None:
        return 0, 0
    if hasattr(parent, "getDialogId"):
        return parent.getDialogId(), parent.getId()
    return getattr(parent, "dialog_id", 0), getattr(parent, "id", 0)


class FileLoader:
    """Downloads go through the client; finished ones post
    ``NotificationCenter.fileLoaded(attach_name, File)``."""

    PRIORITY_LOW, PRIORITY_NORMAL, PRIORITY_HIGH, PRIORITY_STREAM = 0, 1, 3, 4
    _instances: dict = {}

    def __init__(self, account):
        self.currentAccount = account

    @classmethod
    def getInstance(cls, account=None):
        if account is None:
            account = native.impl.current_account()
        if account not in cls._instances:
            cls._instances[account] = cls(account)
        return cls._instances[account]

    @staticmethod
    def getAttachFileName(obj, *args) -> str:
        document = _document_of(obj)
        if document is None:
            return ""
        name = ""
        for attr in getattr(document, "attributes", None) or []:
            if type(attr).__name__ == "TL_documentAttributeFilename":
                name = attr.file_name
        ext = name.rsplit(".", 1)[1] if "." in name else ""
        return f"doc_{document.id}" + (f".{ext}" if ext else "")

    def getPathToAttach(self, obj, *args):
        from java.io import File
        document = _document_of(obj)
        if document is None:
            return None
        path = native.impl.document_path(self.currentAccount, int(document.id))
        if path:
            return File(path)
        cache = os.path.join(native.impl.paths()["cache"], "media")
        return File(cache, self.getAttachFileName(document))

    def getPathToMessage(self, message, *args):
        return self.getPathToAttach(message)

    def loadFile(self, obj, parent=None, priority=1, cache_type=0, *args):
        document = _document_of(obj)
        if document is None:
            return
        if parent is None and hasattr(obj, "messageOwner"):
            parent = obj
        dialog_id, msg_id = _message_ids(parent)
        path = native.impl.load_document(self.currentAccount, document.serialize(),
                                         int(dialog_id or 0), int(msg_id or 0))
        if path:
            # Already available: report like a finished download.
            native.call_on_main(lambda: file_loaded(self.currentAccount, document.id, path), 1)

    def cancelLoadFile(self, *args):
        pass

    def isLoadingFile(self, *args) -> bool:
        return False


def file_loaded(account: int, document_id: int, path: str):
    from java.io import File
    if not path:
        center = NotificationCenter.getInstance(account)
        center.postNotificationName(NotificationCenter.fileLoadFailed, f"doc_{document_id}", 0)
        return
    name = os.path.basename(path) if os.path.basename(path).startswith("doc_") else f"doc_{document_id}"
    center = NotificationCenter.getInstance(account)
    center.postNotificationName(NotificationCenter.fileLoaded, name, File(path))


class _EventIds(type):
    """``NotificationCenter.someEvent`` -> a stable int id, as on Android."""

    _ids: dict = {}

    def __getattr__(cls, name):
        if name.startswith("_"):
            raise AttributeError(name)
        return cls._ids.setdefault(name, 1000 + len(cls._ids))


class NotificationCenter(metaclass=_EventIds):
    """Observers per account. xogram posts ``didReceiveNewMessages``;
    plugins can talk to each other through ``postNotificationName``."""

    _instances: dict = {}

    def __init__(self, account):
        self.currentAccount = account
        self._observers: dict = {}

    @classmethod
    def getInstance(cls, account):
        if account not in cls._instances:
            cls._instances[account] = cls(account)
        return cls._instances[account]

    @classmethod
    def getGlobalInstance(cls):
        return cls.getInstance(-1)

    def addObserver(self, observer, event_id):
        bucket = self._observers.setdefault(event_id, [])
        if observer not in bucket:
            bucket.append(observer)
            self._hooks_changed()

    def removeObserver(self, observer, event_id):
        bucket = self._observers.get(event_id, [])
        if observer in bucket:
            bucket.remove(observer)
            self._hooks_changed()

    @staticmethod
    def _hooks_changed():
        from xogram_runtime import host
        if host.manager is not None:
            host.manager.push_hooks()

    def hasObservers(self, event_id) -> bool:
        return bool(self._observers.get(event_id))

    def postNotificationName(self, event_id, *args):
        for observer in list(self._observers.get(event_id, [])):
            try:
                observer.didReceivedNotification(event_id, self.currentAccount, list(args))
            except Exception:  # noqa: BLE001
                import traceback
                native.log("error", "NotificationCenter", traceback.format_exc())

    postNotificationNameOnUIThread = postNotificationName

    @classmethod
    def any_observers(cls, event_id) -> bool:
        return any(i.hasObservers(event_id) for i in cls._instances.values())

    @classmethod
    def remove_for_module(cls, module_name: str, module_obj=None) -> None:
        if not module_name and module_obj is None:
            return
        names = {n for n in (module_name, getattr(module_obj, "__name__", None)) if n}
        changed = False
        for inst in cls._instances.values():
            for bucket in inst._observers.values():
                kept = [
                    obs for obs in bucket
                    if getattr(type(obs), "__module__", None) not in names
                ]
                if len(kept) != len(bucket):
                    bucket[:] = kept
                    changed = True
        if changed:
            cls._hooks_changed()


def __getattr__(name):
    if name == "SendMessagesHelper":
        # Lives in client_utils (shared with get_send_messages_helper); imported lazily
        # because client_utils imports this module.
        from client_utils import SendMessagesHelper as value
        globals()[name] = value
        return value
    value = stub_class(f"org.telegram.messenger.{name}")
    globals()[name] = value
    return value
