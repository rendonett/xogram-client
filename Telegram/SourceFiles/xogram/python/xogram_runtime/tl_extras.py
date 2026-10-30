"""Computed fields that Telegram Android adds to TLRPC objects."""


def _dialog_id(message) -> int:
    """MessageObject.getDialogId(TLRPC.Message) from Telegram Android."""
    explicit = message.__dict__.get("_dialog_id")
    if explicit:
        return explicit
    peer = getattr(message, "peer_id", None)
    if peer is None:
        return 0
    if getattr(peer, "chat_id", 0):
        return -peer.chat_id
    if getattr(peer, "channel_id", 0):
        return -peer.channel_id
    sender = getattr(message, "from_id", None)
    if sender is None or getattr(message, "out", False):
        return getattr(peer, "user_id", 0)
    return getattr(sender, "user_id", 0) or getattr(peer, "user_id", 0)


def _set_dialog_id(message, value):
    message.__dict__["_dialog_id"] = value


def apply(schema):
    message = schema.types.get("Message")
    if message is not None:
        message.dialog_id = property(_dialog_id, _set_dialog_id)
