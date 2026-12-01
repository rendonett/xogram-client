"""xogram plugin catalog.

Sources (``<data>/catalog/sources.json``, defaults below):

* ``telegram`` — a forum topic in a Telegram chat. Every ``.plugin``/``.xobrush`` file posted
  there by a chat admin (or anonymously, as the chat) is a catalog entry. Metadata is read from
  the file itself, so posting a new version is just uploading the file again.

  Uploads by other members wait for review (``moderation``): an admin replies to the file with
  ``✅`` (or ``/approve``) to list it, or ``❌`` (``/reject``) to turn it down; the latest admin
  reply wins and an approval covers that one upload only. Admins see the review queue, members
  see their own submissions. With ``admins_only`` and no ``moderation`` non-admin uploads are
  ignored; with ``admins_only: false`` every upload is listed.
* ``git`` — an ``index.json`` reachable by URL (raw file of a git repository). An optional
  ``token`` is sent as ``Authorization`` for private repositories::

      {"plugins": [{"id": "...", "name": "...", "version": "...", "author": "...",
                    "description": "...", "file": "plugins/x.plugin", "sha256": "..."}]}

Every entry is downloaded into ``<data>/catalog/files`` during refresh, so installing is the
usual install-from-file flow (with its confirmation box) on a local path.

Signatures. Telegram admin rights only say who may post; a stolen admin account could post
anything. So the catalog maintainer has an Ed25519 key (kept only on their computer,
``<data>/catalog/signing.key``) and signs each approved file: ``xosig:<sha256>:<base64>`` in the
upload's caption or in an approval reply, ``"sig"`` in a git index. The public part of the key
is built into the client (``TRUSTED_KEYS``) or listed in ``sources.json`` (``trusted_keys``).
Once there is a trusted key, the catalog lists only files signed by one: posting rights,
approvals and even a modified client of someone else can't change that, and the public key is
safe to publish with the source code.
"""

from __future__ import annotations

import hashlib
import json
import os
import re
import threading
import time
import traceback
import urllib.parse
import urllib.request

from . import ed25519, native, schema

# Public keys (hex) of the catalog maintainers. Signed files are listed; while this is empty
# (and sources.json adds none) the catalog trusts chat admins as before.
TRUSTED_KEYS: list[str] = [
    "5988625dc44be83d8c6e53b75fe02c41e94cdfda8788fe75f4d1a926f689d2fd",  # the maintainer
]
SIG_RE = re.compile(r"xosig:([0-9a-f]{64}):([A-Za-z0-9+/=]{80,100})")
SIG_CONTEXT = b"xogram-catalog-v1:"

DEFAULT_SOURCES = [
    {"type": "telegram", "title": "xogram", "channel_id": 4403807312, "topic": 2,
     "admins_only": True, "moderation": True},
]
APPROVE_RE = re.compile(r"^\s*(✅|☑️|✔️|/approve\b|#approved\b)", re.I)
REJECT_RE = re.compile(r"^\s*(❌|⛔|🚫|/reject\b|#rejected\b)", re.I)
PLUGIN_FILE_RE = re.compile(r"\.(plugin|py|xobrush)$", re.I)
BRUSH_FILE_RE = re.compile(r"\.xobrush$", re.I)
MAX_MESSAGES = 500
PAGE = 100
HTTP_TIMEOUT = 20
MAX_FILE_SIZE = 2 * 1024 * 1024


def signature_message(sha: str) -> bytes:
    return SIG_CONTEXT + sha.encode()


def signature_line(secret: bytes, sha: str) -> str:
    import base64
    sig = base64.b64encode(ed25519.sign(secret, signature_message(sha))).decode()
    return f"xosig:{sha}:{sig}"


def _version_key(text: str) -> tuple:
    return tuple(int(x) for x in re.findall(r"\d+", text or "")[:4])


class Catalog:
    def __init__(self):
        self.entries: dict[str, dict] = {}
        self.status = "idle"          # idle | loading | ready | error
        self.errors: list[str] = []
        self.updated = 0
        self._pending = 0
        self._generation = 0
        self._downloads: dict[int, list] = {}   # document id -> callbacks(path)
        self._found: dict[str, dict] = {}
        self._review_found: list[dict] = []
        self._targets_found: list[dict] = []
        self.review: list[dict] = []      # submissions waiting for (or failing) review
        self.targets: list[dict] = []     # where "Submit" uploads files
        self.account = 0
        self._meta_cache: dict | None = None
        self._trusted_cache: list[bytes] | None = None

    # --- storage ---------------------------------------------------------------------

    @property
    def root(self) -> str:
        return os.path.join(native.impl.paths()["data"], "catalog")

    @property
    def files_dir(self) -> str:
        return os.path.join(self.root, "files")

    def sources(self) -> list[dict]:
        path = os.path.join(self.root, "sources.json")
        try:
            with open(path, encoding="utf-8") as f:
                data = json.load(f)
            sources = data.get("sources") if isinstance(data, dict) else None
            if isinstance(sources, list):
                return [s for s in sources if isinstance(s, dict) and not s.get("disabled")]
        except FileNotFoundError:
            pass
        except (OSError, ValueError) as e:
            native.log("error", "catalog", f"sources.json: {e}")
        return [dict(s) for s in DEFAULT_SOURCES]

    # --- signing ------------------------------------------------------------------------

    @property
    def key_path(self) -> str:
        return os.path.join(self.root, "signing.key")

    def signing_key(self) -> bytes | None:
        try:
            with open(self.key_path, encoding="ascii") as f:
                data = bytes.fromhex(f.read().strip())
            return data if len(data) == 32 else None
        except (OSError, ValueError):
            return None

    def _write_key(self, secret: bytes):
        os.makedirs(self.root, exist_ok=True)
        tmp = self.key_path + ".tmp"
        fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        with os.fdopen(fd, "w", encoding="ascii") as f:
            f.write(secret.hex() + "\n")
        os.replace(tmp, self.key_path)
        self._trusted_cache = None

    def create_key(self) -> dict:
        if self.signing_key():
            return {"ok": False, "error": "A signing key already exists."}
        self._write_key(os.urandom(32))
        return {"ok": True, **self.key_state()}

    def export_key(self, path: str) -> dict:
        secret = self.signing_key()
        if not secret:
            return {"ok": False, "error": "No signing key."}
        try:
            fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
            with os.fdopen(fd, "w", encoding="ascii") as f:
                f.write(secret.hex() + "\n")
        except OSError as e:
            return {"ok": False, "error": str(e)}
        return {"ok": True}

    def import_key(self, path: str) -> dict:
        try:
            with open(path, encoding="ascii") as f:
                secret = bytes.fromhex(f.read().strip())
        except (OSError, ValueError, UnicodeDecodeError):
            secret = b""
        if len(secret) != 32:
            return {"ok": False, "error": "This is not an xogram signing key file."}
        self._write_key(secret)
        return {"ok": True, **self.key_state()}

    def key_state(self) -> dict:
        secret = self.signing_key()
        public = ed25519.public_key(secret).hex() if secret else ""
        return {"has_key": bool(secret), "public": public,
                "built_in": bool(public) and public in TRUSTED_KEYS,
                "enforced": self.enforced()}

    def configured_keys(self) -> list[str]:
        keys = list(TRUSTED_KEYS)
        path = os.path.join(self.root, "sources.json")
        try:
            with open(path, encoding="utf-8") as f:
                data = json.load(f)
            extra = data.get("trusted_keys") if isinstance(data, dict) else None
            if isinstance(extra, list):
                keys += [str(k).lower() for k in extra]
        except (OSError, ValueError):
            pass
        return [k for k in keys if re.fullmatch(r"[0-9a-f]{64}", k)]

    def enforced(self) -> bool:
        """Only signed files are listed once a trusted key is configured."""
        return bool(self.configured_keys())

    def trusted_keys(self) -> list[bytes]:
        if self._trusted_cache is None:
            keys = self.configured_keys()
            secret = self.signing_key()
            if secret:
                keys.append(ed25519.public_key(secret).hex())   # our own signatures
            self._trusted_cache = [bytes.fromhex(k) for k in dict.fromkeys(keys)]
        return self._trusted_cache

    def check_signatures(self, sha: str, signatures: list[str]) -> bool:
        import base64
        if not hasattr(self, "_verified_sigs"):
            self._verified_sigs: set[tuple[str, bytes, str]] = set()
        keys = self.trusted_keys()
        if not keys or not signatures:
            return False
        message = signature_message(sha)
        # Cap candidate signatures per file to avoid DoS from spam messages.
        for text in list(dict.fromkeys(signatures))[:32]:
            try:
                sig = base64.b64decode(text, validate=True)
            except ValueError:
                continue
            for key in keys:
                cache_key = (sha, key, text)
                if cache_key in self._verified_sigs:
                    return True
                if ed25519.verify(key, message, sig):
                    if len(self._verified_sigs) > 4096:
                        self._verified_sigs.clear()
                    self._verified_sigs.add(cache_key)
                    return True
        return False

    def _meta(self) -> dict:
        if self._meta_cache is None:
            try:
                with open(os.path.join(self.root, "meta.json"), encoding="utf-8") as f:
                    self._meta_cache = json.load(f)
            except (OSError, ValueError):
                self._meta_cache = {}
        return self._meta_cache

    def _save_meta(self):
        os.makedirs(self.root, exist_ok=True)
        tmp = os.path.join(self.root, "meta.json.tmp")
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(self._meta(), f, ensure_ascii=False)
        os.replace(tmp, os.path.join(self.root, "meta.json"))

    # --- public API ------------------------------------------------------------------

    def state(self, installed: dict[str, str]) -> dict:
        items = []
        for e in sorted(self.entries.values(), key=lambda e: e["name"].lower()):
            have = installed.get(e["id"])
            if have is None:
                action = "install"
            elif _version_key(e["version"]) > _version_key(have):
                action = "update"
            else:
                action = "installed"
            items.append({**e, "installed_version": have or "", "action": action})
        review = [{**e, "installed_version": installed.get(e["id"], "")}
                  for e in sorted(self.review, key=lambda e: -e.get("date", 0))]
        return {"status": self.status, "errors": list(self.errors), "updated": self.updated,
                "items": items, "review": review,
                "targets": [{k: t[k] for k in ("title", "admin")} for t in self.targets],
                "admin": any(t["admin"] for t in self.targets),
                "enforced": self.enforced(), "has_key": bool(self.signing_key())}

    def path_of(self, plugin_id: str) -> str:
        e = self.entries.get(plugin_id)
        if not e or not e.get("path") or not os.path.isfile(e["path"]):
            return ""
        if e.get("sha256") and _sha256(e["path"]) != e["sha256"]:
            native.log("warning", "catalog", f"{plugin_id}: the file changed since it was checked")
            return ""
        return e["path"]

    def review_entry(self, message_id: int) -> dict | None:
        return next((e for e in self.review if e.get("message_id") == message_id), None)

    # --- publishing ------------------------------------------------------------------

    def submit(self, path: str) -> dict:
        """Uploads a plugin or a brush to the first Telegram source: listed at once when
        the user is an admin there, otherwise after review."""
        import shutil
        if not self.targets:
            return {"ok": False, "error": "Open the catalog first: no Telegram source is "
                                          "available (join the plugins chat)."}
        info = self.describe_file(path)
        if not info:
            return {"ok": False, "error": "This is not a valid plugin or brush file."}
        target = self.targets[0]
        if info["kind"] == "brush":
            name = info["id"].split(":", 1)[1] + ".xobrush"
        else:
            name = info["id"] + ".plugin"
        outbox = os.path.join(self.root, "outbox")
        os.makedirs(outbox, exist_ok=True)
        out = os.path.join(outbox, _safe_name(name))
        shutil.copyfile(path, out)
        icon = "🖌" if info["kind"] == "brush" else "🧩"
        caption = f"{icon} {info['name']} {info['version']}"
        if info.get("description") and info["kind"] != "brush":
            caption += f"\n{info['description'][:300]}"
        secret = self.signing_key()
        if secret:
            caption += "\n" + signature_line(secret, _sha256(out))
        elif not target["admin"] or self.enforced():
            caption += "\n\n#review"
        ok = native.impl.send_file(self.account, target["dialog_id"], out, caption, b"",
                                   False, target["topic"], False, False)
        if not ok:
            return {"ok": False, "error": "Can't send the file to the catalog chat."}
        # The upload takes a moment; list it when it is there.
        native.call_on_main(lambda: self.refresh(self.account), 8000)
        return {"ok": True, "admin": target["admin"], "signed": bool(secret),
                "name": info["name"]}

    def moderate(self, message_id: int, approve: bool) -> dict:
        """An admin's verdict: a reply to the uploaded file, signed when approving."""
        import random
        entry = self.review_entry(message_id)
        target = next((t for t in self.targets
                       if entry and t["dialog_id"] == entry.get("dialog_id")), None)
        if entry is None or target is None:
            return {"ok": False, "error": "This upload is no longer in the queue."}
        secret = self.signing_key()
        if not target["admin"] and not secret:
            return {"ok": False, "error": "Only chat admins can review uploads."}
        if approve and self.enforced() and not secret:
            return {"ok": False, "error": "Approving needs the catalog signing key "
                                          "(Plugin catalog → Signing key)."}
        TL = schema().by_name
        peer = schema().parse(native.impl.input_peer(self.account, target["dialog_id"]) or b"")
        text = (f"✅ Approved: {entry['name']} {entry['version']}" if approve
                else f"❌ Rejected: {entry['name']} {entry['version']}")
        if approve and secret and entry.get("path") and os.path.isfile(entry["path"]):
            text += "\n" + signature_line(secret, _sha256(entry["path"]))
        req = TL["TL_messages_sendMessage"](
            peer=peer, message=text, random_id=random.getrandbits(62),
            reply_to=TL["TL_inputReplyToMessage"](reply_to_msg_id=message_id,
                                                   top_msg_id=target["topic"]))
        entry["review"] = "approved" if approve else "rejected"
        self._changed()

        def done(r, e):
            if e:
                native.log("warning", "catalog", f"moderation reply failed: {e.text}")
                native.impl.toast(f"Can't send the reply: {e.text}", "error")
            self.refresh(self.account)
        from client_utils import send_request
        send_request(req, done, account=self.account)
        return {"ok": True}

    def refresh(self, account: int):
        if self.status == "loading":
            return
        self._generation += 1
        self.status = "loading"
        self.errors = []
        self._found = {}
        self._review_found = []
        self._targets_found = []
        self._trusted_cache = None
        self.account = account
        self._pending = 0
        gen = self._generation
        sources = self.sources()
        self._pending = len(sources)
        self._changed()
        for source in sources:
            kind = source.get("type")
            try:
                if kind == "telegram":
                    TelegramSource(self, gen, account, source).start()
                elif kind == "git":
                    GitSource(self, gen, source).start()
                else:
                    self.source_done(gen, f"unknown source type {kind!r}")
            except Exception:  # noqa: BLE001
                native.log("error", "catalog", traceback.format_exc())
                self.source_done(gen, f"{source.get('title') or kind}: internal error")
        if not sources:
            self._finish()

    # --- called by sources (main thread) ------------------------------------------------

    def add(self, gen: int, entry: dict):
        if gen != self._generation:
            return
        old = self._found.get(entry["id"])
        if old is not None:
            newer = (_version_key(entry["version"]), entry.get("date", 0))
            if newer <= (_version_key(old["version"]), old.get("date", 0)):
                return
        self._found[entry["id"]] = entry

    def add_review(self, gen: int, entry: dict):
        if gen == self._generation:
            self._review_found.append(entry)

    def add_target(self, gen: int, target: dict):
        if gen == self._generation:
            self._targets_found.append(target)

    def source_done(self, gen: int, error: str = ""):
        if gen != self._generation:
            return
        if error:
            self.errors.append(error)
            native.log("warning", "catalog", error)
        self._pending -= 1
        if self._pending <= 0:
            self._finish()

    def _finish(self):
        self.entries = self._found
        self.review = self._review_found
        self.targets = self._targets_found
        self._found = {}
        self._review_found = []
        self._targets_found = []
        self.status = "error" if self.errors and not self.entries else "ready"
        self.updated = int(time.time())
        self._changed()
        try:
            self.auto_update()
        except Exception:  # noqa: BLE001
            native.log("error", "catalog", traceback.format_exc())

    # --- automatic updates --------------------------------------------------------------

    def settings(self) -> dict:
        try:
            with open(os.path.join(self.root, "settings.json"), encoding="utf-8") as f:
                data = json.load(f)
            return data if isinstance(data, dict) else {}
        except (OSError, ValueError):
            return {}

    def set_setting(self, key: str, value):
        data = self.settings()
        data[key] = value
        os.makedirs(self.root, exist_ok=True)
        with open(os.path.join(self.root, "settings.json"), "w", encoding="utf-8") as f:
            json.dump(data, f, indent=2)

    def auto_update_enabled(self) -> bool:
        return bool(self.settings().get("auto_update", True))

    def auto_update(self, manager=None) -> list[str]:
        """Installs newer catalog versions of installed plugins.

        Only what the catalog publishes (approved by its admins) and, once the catalog
        signs its files, only signed versions. A disabled plugin stays disabled.
        """
        if not self.auto_update_enabled():
            return []
        if manager is None:
            from . import host
            manager = host.manager
        if manager is None:
            return []
        updated = []
        for e in list(self.entries.values()):
            if e.get("kind", "plugin") != "plugin":
                continue
            have = manager.plugins.get(e["id"])
            if have is None or _version_key(e["version"]) <= _version_key(have.version):
                continue
            if self.enforced() and not e.get("signed"):
                continue
            path = self.path_of(e["id"])
            if not path:
                continue
            try:
                manager.install(path, enable=have.enabled)
            except Exception as ex:  # noqa: BLE001
                native.log("warning", "catalog", f"auto-update of {e['id']} failed: {ex}")
                continue
            native.log("info", "catalog", f"updated {e['id']} to {e['version']}")
            updated.append(f"{e['name']} {e['version']}")
        if updated:
            try:
                manager.push_hooks()
            except Exception:  # noqa: BLE001
                native.log("error", "catalog", traceback.format_exc())
            native.impl.toast("Plugins updated: " + ", ".join(updated))
            self._changed()
        return updated

    def _changed(self):
        notify = getattr(native.impl, "catalog_changed", None)
        if notify:
            notify()

    def describe_file(self, path: str) -> dict | None:
        if BRUSH_FILE_RE.search(path):
            return self.describe_brush(path)
        from .plugins import PluginError, parse_metadata
        try:
            if os.path.getsize(path) > MAX_FILE_SIZE:
                return None
            with open(path, encoding="utf-8") as f:
                info = parse_metadata(f.read(), path)
        except (OSError, UnicodeDecodeError, SyntaxError, PluginError) as e:
            native.log("warning", "catalog", f"{os.path.basename(path)}: {e}")
            return None
        return {"id": info.id, "name": info.name, "version": info.version,
                "author": info.author, "description": info.description, "kind": "plugin"}

    def describe_brush(self, path: str) -> dict | None:
        """Brushes for the photo editor: .xobrush JSON files."""
        try:
            if os.path.getsize(path) > MAX_FILE_SIZE:
                return None
            with open(path, encoding="utf-8") as f:
                data = json.load(f)
        except (OSError, UnicodeDecodeError, ValueError) as e:
            native.log("warning", "catalog", f"{os.path.basename(path)}: {e}")
            return None
        if not isinstance(data, dict) or data.get("format") != "xobrush":
            return None
        name = str(data.get("name") or "Brush")[:64]
        stem = re.sub(r"^(\d+|git_[0-9a-f]+)_", "", os.path.splitext(os.path.basename(path))[0])
        return {"id": "brush:" + stem.lower(), "name": name,
                "version": str(data.get("version") or 1),
                "author": str(data.get("author") or "")[:64],
                "description": "Brush for the photo editor", "kind": "brush"}

    # --- document downloads ----------------------------------------------------------

    def download(self, account: int, document, dialog_id: int, msg_id: int, done):
        doc_id = int(document.id)
        waiting = self._downloads.setdefault(doc_id, [])
        waiting.append(done)
        if len(waiting) > 1:
            return
        path = native.impl.load_document(account, document.serialize(), dialog_id, msg_id)
        if path:
            self.file_loaded(doc_id, path)

    def file_loaded(self, doc_id: int, path: str) -> bool:
        callbacks = self._downloads.pop(int(doc_id), None)
        if not callbacks:
            return False
        for cb in callbacks:
            try:
                cb(path)
            except Exception:  # noqa: BLE001
                native.log("error", "catalog", traceback.format_exc())
        return True


class TelegramSource:
    def __init__(self, catalog: Catalog, gen: int, account: int, spec: dict):
        self.catalog = catalog
        self.gen = gen
        self.account = account
        self.title = spec.get("title") or "Telegram"
        self.channel_id = int(spec.get("channel_id") or 0)
        self.username = (spec.get("username") or "").lstrip("@")
        self.topic = int(spec.get("topic") or 0)
        self.admins_only = spec.get("admins_only", True)
        self.moderation = bool(spec.get("moderation", False)) and self.admins_only
        self.peer = None
        self.self_id = 0
        self.users: dict[int, str] = {}
        self.admins: set[int] = set()
        self.sigs: dict[str, list[str]] = {}
        self.messages: list = []
        self.waiting = 0

    @property
    def dialog_id(self) -> int:
        return -self.channel_id   # Android-style dialog ids, as everywhere in the runtime

    def fail(self, text: str):
        self.catalog.source_done(self.gen, f"{self.title}: {text}")

    def request(self, req, done):
        from client_utils import send_request
        send_request(req, done, account=self.account)

    def start(self):
        TL = schema().by_name
        if self.username and not self.channel_id:
            def resolved(r, e):
                if e:
                    return self.fail(f"can't resolve @{self.username}: {e.text}")
                chat = next((c for c in r.chats if type(c).__name__ == "TL_channel"), None)
                if chat is None:
                    return self.fail(f"@{self.username} is not a group")
                self.channel_id = int(chat.id)
                self.peer = TL["TL_inputPeerChannel"](channel_id=chat.id,
                                                      access_hash=chat.access_hash)
                self.load_admins()
            return self.request(TL["TL_contacts_resolveUsername"](username=self.username), resolved)
        raw = native.impl.input_peer(self.account, self.dialog_id)
        if not raw:
            return self.fail("join the plugins chat to see its catalog")
        self.peer = schema().parse(raw)
        self.load_admins()

    def load_admins(self):
        TL = schema().by_name
        if not self.admins_only:
            return self.load_messages(0)
        channel = TL["TL_inputChannel"](channel_id=self.peer.channel_id,
                                        access_hash=self.peer.access_hash)

        def got(r, e):
            if e:
                return self.fail(f"can't list admins: {e.text}")
            for p in getattr(r, "participants", None) or []:
                uid = getattr(p, "user_id", None)
                if uid:
                    self.admins.add(int(uid))
            self.load_messages(0)
        self.request(TL["TL_channels_getParticipants"](
            channel=channel, filter=TL["TL_channelParticipantsAdmins"](), offset=0, limit=200,
            hash=0), got)

    def load_messages(self, offset_id: int):
        TL = schema().by_name

        def got(r, e):
            if e:
                return self.fail(f"can't read the topic: {e.text}")
            batch = list(getattr(r, "messages", None) or [])
            self.messages.extend(batch)
            for u in getattr(r, "users", None) or []:
                name = " ".join(x for x in (getattr(u, "first_name", "") or "",
                                            getattr(u, "last_name", "") or "") if x)
                username = getattr(u, "username", "") or ""
                self.users[int(u.id)] = name or (f"@{username}" if username else str(u.id))
            if len(batch) == PAGE and len(self.messages) < MAX_MESSAGES:
                return self.load_messages(min(m.id for m in batch))
            self.collect()
        self.request(TL["TL_messages_getReplies"](
            peer=self.peer, msg_id=self.topic, offset_id=offset_id, offset_date=0, add_offset=0,
            limit=PAGE, max_id=0, min_id=0, hash=0), got)

    def sender_id(self, message) -> int:
        sender = getattr(message, "from_id", None)
        if sender is None or type(sender).__name__ == "TL_peerChannel":
            return 0
        return int(getattr(sender, "user_id", 0) or 0)

    def trusted(self, message) -> bool:
        if not self.admins_only:
            return True
        sender = getattr(message, "from_id", None)
        if sender is None:
            return True  # anonymous admin posting as the group
        if type(sender).__name__ == "TL_peerChannel":
            return int(sender.channel_id) == self.channel_id
        return int(getattr(sender, "user_id", 0) or 0) in self.admins

    def decisions(self) -> dict[int, str]:
        """message id -> approved/rejected, from admins' replies (the latest one wins)."""
        result = {}
        for m in sorted(self.messages, key=lambda m: m.id):
            reply = getattr(m, "reply_to", None)
            target = int(getattr(reply, "reply_to_msg_id", 0) or 0) if reply else 0
            text = getattr(m, "message", "") or ""
            if not target or target == self.topic or not text or not self.trusted(m):
                continue
            if APPROVE_RE.match(text):
                result[target] = "approved"
            elif REJECT_RE.match(text):
                result[target] = "rejected"
        return result

    def signatures(self) -> dict[str, list[str]]:
        """sha256 -> signatures found anywhere in the topic. Who posted them doesn't matter:
        only the key holder can make a valid one."""
        result: dict[str, list[str]] = {}
        for m in self.messages:
            text = getattr(m, "message", "") or ""
            if "xosig:" not in text:
                continue
            for sha, sig in SIG_RE.findall(text):
                result.setdefault(sha, []).append(sig)
        return result

    def collect(self):
        self.sigs = self.signatures()
        me = native.impl.self_user(self.account) or {}
        self.self_id = int(me.get("id") or 0)
        admin = (not self.admins_only) or self.self_id in self.admins
        self.catalog.add_target(self.gen, {"title": self.title, "dialog_id": self.dialog_id,
                                           "topic": self.topic, "admin": admin})
        meta = self.catalog._meta()
        decisions = self.decisions() if self.moderation else {}
        seen, seen_review = set(), set()
        for m in sorted(self.messages, key=lambda m: -m.id):
            doc = getattr(getattr(m, "media", None), "document", None)
            if doc is None or type(doc).__name__ != "TL_document":
                continue
            name = next((a.file_name for a in getattr(doc, "attributes", None) or []
                         if type(a).__name__ == "TL_documentAttributeFilename"), "")
            if not PLUGIN_FILE_RE.search(name) or doc.size > MAX_FILE_SIZE:
                continue
            sender = self.sender_id(m)
            if self.trusted(m):
                review = "trusted"
            elif not self.moderation:
                continue
            else:
                review = decisions.get(int(m.id), "pending")
            if self.catalog.enforced() and review != "trusted":
                # Only a signature lists it, checked once the file is here.
                review = "pending" if review != "rejected" else review
            public = review in ("trusted", "approved")
            if public:
                if name.lower() in seen:
                    continue
                seen.add(name.lower())   # only the newest listed upload of each file name
            else:
                # The queue: admins review everything, members follow their own uploads.
                # With signatures on, anyone's upload is listed once it is signed, so
                # everything is checked after download.
                if not admin and sender != self.self_id and not self.catalog.enforced():
                    continue
                if review == "rejected" and sender != self.self_id:
                    continue
                if (sender, name.lower()) in seen_review:
                    continue
                seen_review.add((sender, name.lower()))
            base = {"source": self.title, "date": int(m.date), "message_id": int(m.id),
                    "link": f"https://t.me/c/{self.channel_id}/{self.topic}/{m.id}",
                    "file_name": name, "review": review, "dialog_id": self.dialog_id,
                    "uploader": self.users.get(sender, "") if sender else self.title,
                    "mine": bool(sender) and sender == self.self_id}
            key = str(doc.id)
            cached = meta.get(key)
            path = os.path.join(self.catalog.files_dir, f"{doc.id}_{_safe_name(name)}")
            if cached and os.path.isfile(path):
                self.publish({**cached, **base, "path": path})
                continue
            self.waiting += 1
            self.catalog.download(self.account, doc, self.dialog_id, m.id,
                                  lambda p, key=key, path=path, base=base: self.loaded(
                                      key, p, path, base))
        if not self.waiting:
            self.catalog.source_done(self.gen)

    def publish(self, entry: dict):
        sha = entry.get("sha256") or _sha256(entry["path"])
        entry["sha256"] = sha
        entry["signed"] = self.catalog.check_signatures(sha, self.sigs.get(sha, []))
        if self.catalog.enforced():
            if entry["signed"]:
                entry["review"] = "approved" if entry["review"] != "trusted" else "trusted"
            elif entry["review"] in ("trusted", "approved"):
                entry["review"] = "unsigned"
            if entry["review"] == "unsigned" and not (self.is_admin() or entry["mine"]):
                return
        if entry["review"] in ("trusted", "approved"):
            self.catalog.add(self.gen, entry)
        else:
            self.catalog.add_review(self.gen, entry)

    def is_admin(self) -> bool:
        return (not self.admins_only) or self.self_id in self.admins

    def loaded(self, key: str, downloaded: str, path: str, base: dict):
        import shutil
        try:
            if downloaded:
                os.makedirs(self.catalog.files_dir, exist_ok=True)
                shutil.copyfile(downloaded, path)
                info = self.catalog.describe_file(path)
                if info:
                    info = {**info, "sha256": _sha256(path)}
                    self.catalog._meta()[key] = info
                    self.publish({**info, **base, "path": path})
        except OSError as e:
            native.log("warning", "catalog", f"{base['file_name']}: {e}")
        self.waiting -= 1
        if self.waiting <= 0:
            self.waiting = 0
            try:
                self.catalog._save_meta()
            except OSError:
                pass
            self.catalog.source_done(self.gen)


class GitSource:
    def __init__(self, catalog: Catalog, gen: int, spec: dict):
        self.catalog = catalog
        self.gen = gen
        self.title = spec.get("title") or "git"
        self.url = spec.get("url") or ""
        self.token = spec.get("token") or ""

    def start(self):
        if not self.url:
            return self.catalog.source_done(self.gen, f"{self.title}: no index url")
        threading.Thread(target=self.run, name="xogram-catalog-git", daemon=True).start()

    def fetch(self, url: str, limit: int) -> bytes:
        base = urllib.parse.urlparse(self.url)
        target = urllib.parse.urlparse(url)
        if target.scheme != base.scheme or target.scheme not in ("https", "file"):
            raise ValueError(f"disallowed url scheme: {target.scheme}")
        headers = {"User-Agent": "xogram"}
        same_origin = (target.scheme == "https" and target.netloc == base.netloc)
        if self.token and same_origin:
            headers["Authorization"] = f"token {self.token}"

        class _SafeRedirect(urllib.request.HTTPRedirectHandler):
            def redirect_request(self, req, fp, code, msg, hdrs, newurl):
                new_parsed = urllib.parse.urlparse(newurl)
                if new_parsed.scheme != "https":
                    raise ValueError("redirect to non-https url")
                redirected = super().redirect_request(req, fp, code, msg, hdrs, newurl)
                if redirected is not None and new_parsed.netloc != base.netloc:
                    redirected.remove_header("Authorization")
                return redirected

        opener = urllib.request.build_opener(_SafeRedirect)
        req = urllib.request.Request(url, headers=headers)
        with opener.open(req, timeout=HTTP_TIMEOUT) as r:  # noqa: S310 — https/file only
            data = r.read(limit + 1)
        if len(data) > limit:
            raise ValueError("file is too large")
        return data

    def run(self):
        entries, error = [], ""
        try:
            if urllib.parse.urlparse(self.url).scheme not in ("https", "file"):
                raise ValueError("index url must be https://")
            index = json.loads(self.fetch(self.url, MAX_FILE_SIZE))
            for item in index.get("plugins", []) + index.get("brushes", []):
                try:
                    entries.append(self.entry(item))
                except Exception as e:  # noqa: BLE001
                    native.log("warning", "catalog", f"{self.title}: {item.get('id')}: {e}")
        except Exception as e:  # noqa: BLE001
            error = f"{self.title}: {e}"
        native.call_on_main(lambda: self.finish(entries, error))

    def entry(self, item: dict) -> dict:
        file_url = urllib.parse.urljoin(self.url, item["file"])
        sha = (item.get("sha256") or "").lower()
        name = os.path.basename(urllib.parse.urlparse(file_url).path)
        path = os.path.join(self.catalog.files_dir,
                            f"git_{(sha or hashlib.sha256(file_url.encode()).hexdigest())[:16]}"
                            f"_{_safe_name(name)}")
        if not os.path.isfile(path) or (sha and _sha256(path) != sha):
            data = self.fetch(file_url, MAX_FILE_SIZE)
            if sha and hashlib.sha256(data).hexdigest() != sha:
                raise ValueError("sha256 mismatch")
            os.makedirs(self.catalog.files_dir, exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)
        info = self.catalog.describe_file(path)
        if not info:
            raise ValueError("not a valid plugin or brush")
        if item.get("id") and info.get("kind") == "plugin" and item["id"] != info["id"]:
            raise ValueError(f"index says id {item['id']!r}, file says {info['id']!r}")
        file_sha = _sha256(path)
        signed = self.catalog.check_signatures(
            file_sha, [item["sig"]] if isinstance(item.get("sig"), str) else [])
        if self.catalog.enforced() and not signed:
            raise ValueError("not signed by a trusted key")
        info = {**info, "sha256": file_sha, "signed": signed}
        return {**info, "source": self.title, "date": int(item.get("date") or 0),
                "link": item.get("homepage") or "", "file_name": name, "path": path}

    def finish(self, entries: list, error: str):
        for e in entries:
            self.catalog.add(self.gen, e)
        self.catalog.source_done(self.gen, error)


def _safe_name(name: str) -> str:
    return re.sub(r"[^A-Za-z0-9._-]", "_", name)[:80] or "plugin"


def _sha256(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


catalog = Catalog()
