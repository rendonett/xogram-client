"""Access to the C++ side (the embedded ``_xogram`` module).

When running outside the client (tests, tooling) a small fake is used so the
runtime can be imported and exercised with plain ``python``.
"""

from __future__ import annotations

import os
import sys
import tempfile
import threading

try:
    import _xogram as _impl  # provided by the client via pybind11
    EMBEDDED = True
except ImportError:
    EMBEDDED = False

    class _Fake:
        """Minimal stand-in used by tests; records what plugins asked for."""

        def __init__(self):
            base = os.environ.get("XOGRAM_FAKE_DIR") or tempfile.mkdtemp(prefix="xogram-")
            self._paths = {
                "data": os.path.join(base, "data"),
                "plugins": os.path.join(base, "data", "plugins"),
                "cache": os.path.join(base, "cache"),
                "python": os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
            }
            self.sent_requests = []
            self.toasts = []
            self.texts = []
            self.hooked_requests = set()
            self.hooks_state = {}

        def log(self, level, tag, message):
            print(f"[{level}] {tag}: {message}", file=sys.stderr)

        def paths(self):
            return dict(self._paths)

        def language(self):
            return "en"

        def app_version(self):
            return "0.0.0-fake"

        def call_on_main(self, fn, delay_ms=0):
            fn()

        def set_hooks(self, state):
            self.hooks_state = dict(state)

        def send_request(self, account, data, callback):
            self.sent_requests.append((account, data, callback))
            return len(self.sent_requests)

        def accounts(self):
            return [0]

        def current_account(self):
            return 0

        def self_user(self, account):
            return {"id": 1, "first_name": "Test", "last_name": "", "username": "test"}

        def input_peer(self, account, peer_id):
            return None

        def peer_info(self, account, peer_id):
            return None

        def send_text(self, account, peer_id, text, entities, reply_to, silent, schedule_date):
            self.texts.append((account, peer_id, text, entities, reply_to))
            return True

        def send_file(self, account, peer_id, path, caption, entities, as_photo, reply_to, silent, spoiler):
            self.texts.append((account, peer_id, path, caption, as_photo))
            return True

        def send_album(self, account, peer_id, paths, caption, entities, as_photo, reply_to, silent):
            self.texts.append((account, peer_id, tuple(paths), caption, as_photo))
            return True

        def proxy_state(self):
            return dict(self.__dict__.setdefault("_proxy", {"enabled": False, "current": {}, "list": []}))

        def proxy_apply(self, spec, enabled):
            st = self.__dict__.setdefault("_proxy", {"enabled": False, "current": {}, "list": []})
            if spec:
                st["current"] = spec
                if spec not in st["list"]:
                    st["list"].append(spec)
            st["enabled"] = enabled

        def proxy_edit(self, spec, add):
            st = self.__dict__.setdefault("_proxy", {"enabled": False, "current": {}, "list": []})
            if add and spec not in st["list"]:
                st["list"].append(spec)
            elif not add and spec in st["list"]:
                st["list"].remove(spec)

        def open_username(self, username):
            self.opened = username

        def load_document(self, account, document, dialog_id, msg_id):
            doc_id = int.from_bytes(document[8:16], "little", signed=True)  # ctor, flags, id
            self.loads = getattr(self, "loads", []) + [(account, doc_id, dialog_id, msg_id)]
            return ""

        def document_path(self, account, doc_id):
            return ""

        def dialogs(self, account, folder_id):
            return [{"id": 5, "type": "user", "unread_count": 2, "pinned": True,
                     "folder_id": 0, "muted": False, "top_message": 10},
                    {"id": -7, "type": "channel", "unread_count": 0, "pinned": False,
                     "folder_id": 0, "muted": True, "top_message": 3}]

        def peer_full(self, account, dialog_id):
            return {"id": dialog_id, "type": "user" if dialog_id > 0 else "channel",
                    "about": "bio", "muted": dialog_id < 0, "common_chats_count": 1}

        def toast(self, text, kind="info"):
            self.toasts.append(text)

        def current_chat(self):
            return None

        def set_clipboard(self, text):
            pass

        def open_url(self, url):
            pass

        def show_alert(self, spec, callback):
            pass

        def set_menu_items(self, items):
            pass

        def open_plugin_settings(self, plugin_id):
            pass

        def notify_gifts_changed(self, account=0, peer_id=0):
            self.gift_refreshes = getattr(self, "gift_refreshes", []) + [(account, peer_id)]

        def set_local_stars_balance(self, account=0, amount=0):
            self.stars_balances = getattr(self, "stars_balances", {})
            self.stars_balances[int(account)] = int(amount)

        def register_community_peer(self, user_id, role="friend", label="", gifts_count=0):
            peers = getattr(self, "community_peers", {})
            peers[int(user_id)] = {
                "id": int(user_id),
                "role": str(role),
                "label": str(label),
                "source": "p2p",
                "gifts_count": int(gifts_count),
            }
            self.community_peers = peers

        def list_community_peers(self):
            return list(getattr(self, "community_peers", {}).values())

    _impl = _Fake()

impl = _impl
MAIN_THREAD = threading.main_thread()


def is_main_thread() -> bool:
    return threading.current_thread() is MAIN_THREAD


def call_on_main(fn, delay_ms: int = 0):
    """Run ``fn`` on the client's main (UI) thread."""
    if delay_ms <= 0 and is_main_thread():
        fn()
    else:
        impl.call_on_main(fn, int(delay_ms))


# Set by the plugin manager to keep per-plugin log history for the UI.
log_sink = None


def log(level: str, tag: str, message: str):
    try:
        impl.log(level, tag, str(message))
    except Exception:
        print(f"[{level}] {tag}: {message}", file=sys.stderr)
    if log_sink is not None:
        try:
            log_sink(level, tag, str(message))
        except Exception:  # noqa: BLE001
            pass
