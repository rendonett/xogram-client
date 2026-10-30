"""``org.telegram.messenger``: the few Android classes plugins use as data."""

from __future__ import annotations

import time

from xogram_runtime import native, schema, tl
from xogram_runtime.java_compat import stub_class, StubModule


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
        if dialog > 0:
            msg.peer_id = TL["TL_peerUser"](user_id=dialog)
        elif -dialog > 1000000000000:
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


class AndroidUtilities:
    density = 1.0

    @staticmethod
    def dp(value):
        return int(round(value))

    @staticmethod
    def runOnUIThread(runnable, delay=0):
        from android_utils import run_on_ui_thread
        run_on_ui_thread(runnable, delay)

    @staticmethod
    def addToClipboard(text):
        native.call_on_main(lambda: native.impl.set_clipboard(str(text)))
        return True


class UserConfig:
    selectedAccount = 0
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


class LocaleController:
    @staticmethod
    def getString(*args):
        return str(args[-1]) if args else ""

    @staticmethod
    def formatString(*args):
        return str(args[1]) if len(args) > 1 else ""

    @staticmethod
    def getInstance():
        return LocaleController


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


class SendMessagesHelper:
    @staticmethod
    def getInstance(account):
        from client_utils import get_send_messages_helper
        return get_send_messages_helper(account)

    @staticmethod
    def SendMessageParams():
        from client_utils import SendMessageParams
        return SendMessageParams()


class NotificationCenter:
    @staticmethod
    def getInstance(account):
        from client_utils import get_notification_center
        return get_notification_center(account)

    @staticmethod
    def getGlobalInstance():
        return NotificationCenter.getInstance(0)

    def __class_getitem__(cls, item):
        return cls


def __getattr__(name):
    value = stub_class(f"org.telegram.messenger.{name}")
    globals()[name] = value
    return value
