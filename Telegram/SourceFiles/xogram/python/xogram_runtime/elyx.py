"""Elyx structured plugins (``.elyx`` / ``.eaf`` zip archives).

An archive is extracted to ``plugins/<id>/``; the plugin root (and its
``src`` dirs) go on ``sys.path`` while the plugin is loaded. Per-plugin data
(assets, strings, settings) is exposed through the ``elyx`` module.
"""

from __future__ import annotations

import json
import os
import re
import shutil
import sys
import zipfile
from typing import Any

ARCHIVE_SUFFIXES = (".elyx", ".eaf", ".elyx.zip", ".eaf.zip")
REFMAP_NAMES = ("refmap.yaml", "refmap.yml", "refmap.json")
METAINFO_NAMES = ("metainfo.yaml", "metainfo.yml", "metainfo.json")


def is_archive(path: str) -> bool:
    return path.lower().endswith(ARCHIVE_SUFFIXES)


def _load_data(text: str, name: str):
    if name.endswith(".json"):
        return json.loads(text)
    import yaml
    return yaml.safe_load(text) or {}


def _read_member(z: zipfile.ZipFile, names) -> tuple[str, Any] | None:
    present = set(z.namelist())
    for name in names:
        if name in present:
            return name, _load_data(z.read(name).decode("utf-8"), name)
    return None


def read_archive_meta(path: str) -> tuple[dict, dict]:
    """(refmap, metainfo) from an archive without extracting it."""
    with zipfile.ZipFile(path) as z:
        refmap = (_read_member(z, REFMAP_NAMES) or (None, {}))[1]
        meta_name = refmap.get("metainfo")
        found = _read_member(z, [meta_name] if meta_name else METAINFO_NAMES)
        if found is None:
            found = _read_member(z, METAINFO_NAMES)
        if found is None:
            raise ValueError("metainfo.yml not found in the archive root")
        return refmap, found[1]


def read_dir_meta(root: str) -> tuple[dict, dict]:
    def load(names):
        for name in names:
            p = os.path.join(root, name)
            if os.path.isfile(p):
                with open(p, encoding="utf-8") as f:
                    return _load_data(f.read(), name)
        return None
    refmap = load(REFMAP_NAMES) or {}
    meta = load([refmap["metainfo"]] if refmap.get("metainfo") else METAINFO_NAMES)
    if meta is None:
        meta = load(METAINFO_NAMES)
    if meta is None:
        raise ValueError("metainfo.yml not found")
    return refmap, meta


def is_plugin_dir(path: str) -> bool:
    return os.path.isdir(path) and any(
        os.path.isfile(os.path.join(path, n)) for n in REFMAP_NAMES + METAINFO_NAMES)


def extract(archive: str, dest: str):
    import tempfile
    parent = os.path.dirname(os.path.abspath(dest)) or "."
    os.makedirs(parent, exist_ok=True)
    staging = tempfile.mkdtemp(prefix=".elyx-stage-", dir=parent)
    try:
        root = os.path.normcase(os.path.realpath(staging))
        with zipfile.ZipFile(archive) as z:
            for member in z.infolist():
                target = os.path.normcase(os.path.realpath(os.path.join(staging, member.filename)))
                if not target.startswith(root + os.sep) and target != root:
                    raise ValueError(f"unsafe path in archive: {member.filename}")
            z.extractall(staging)
        if os.path.isdir(dest):
            shutil.rmtree(dest)
        os.replace(staging, dest)
    except Exception:
        shutil.rmtree(staging, ignore_errors=True)
        raise


def requirements_list(value) -> list[str]:
    if not value:
        return []
    if isinstance(value, (list, tuple)):
        return [str(v).strip() for v in value if str(v).strip()]
    return [p.strip() for p in re.split(r",\s*(?=[A-Za-z])", str(value)) if p.strip()]


# --- runtime environment ------------------------------------------------------

class LazyDict(dict):
    def __getattr__(self, name):
        try:
            value = self[name]
        except KeyError:
            raise AttributeError(name) from None
        return LazyDict(value) if isinstance(value, dict) else value


class AssetNotFoundException(KeyError):
    pass


class AssetsDirNotFoundException(FileNotFoundError):
    pass


def _norm(name: str) -> str:
    return re.sub(r"[^0-9A-Za-z]", "_", name)


class Asset:
    def __init__(self, path: str):
        self.path = path
        self.name = os.path.basename(path)

    @classmethod
    def from_path(cls, path) -> "Asset":
        if hasattr(path, "getAbsolutePath"):
            path = path.getAbsolutePath()
        return cls(str(path))

    def content_bytes(self) -> bytes:
        with open(self.path, "rb") as f:
            return f.read()

    def content_string(self) -> str:
        return self.content_bytes().decode("utf-8")

    def content_json(self):
        return json.loads(self.content_string())

    def content_yaml(self):
        import yaml
        return yaml.safe_load(self.content_string())

    def content(self):
        lower = self.name.lower()
        if lower.endswith(".json"):
            return self.content_json()
        if lower.endswith((".yaml", ".yml")):
            return self.content_yaml()
        try:
            return self.content_string()
        except UnicodeDecodeError:
            return self.content_bytes()

    def __getattr__(self, name):
        if name.startswith("to_"):
            from .java_compat import UnsupportedOnDesktop
            raise UnsupportedOnDesktop(f"Asset.{name}")
        raise AttributeError(name)

    def __fspath__(self):
        return self.path

    def __repr__(self):
        return f"Asset({self.path!r})"


class Assets:
    def __init__(self, root: str):
        if not os.path.isdir(root):
            raise AssetsDirNotFoundException(root)
        self._root = root

    def _find(self, key: str):
        direct = os.path.join(self._root, key)
        if os.path.isfile(direct):
            return Asset(direct)
        if os.path.isdir(direct):
            return Assets(direct)
        folder, _, stem = key.replace("\\", "/").rpartition("/")
        base = os.path.join(self._root, folder)
        if os.path.isdir(base):
            for entry in sorted(os.listdir(base)):
                full = os.path.join(base, entry)
                plain = os.path.splitext(entry)[0]
                if stem in (plain, _norm(plain), _norm(entry)):
                    return Asset(full) if os.path.isfile(full) else Assets(full)
        return None

    def get(self, key: str, default=None):
        found = self._find(key)
        return default if found is None else found

    def __getitem__(self, key: str):
        found = self._find(key)
        if found is None:
            raise AssetNotFoundException(key)
        return found

    def __getattr__(self, name):
        if name.startswith("_"):
            raise AttributeError(name)
        found = self._find(name)
        if found is None:
            raise AttributeError(name)
        return found

    def __iter__(self):
        return iter(sorted(os.listdir(self._root)))


class Strings:
    def __init__(self, catalogs: dict, locale: str):
        self._catalogs = catalogs
        self._locale = locale

    def get_with_locale(self, key, locale=None, default=None):
        for loc in (locale or self._locale, "en"):
            catalog = self._catalogs.get(loc) or {}
            if key in catalog:
                return catalog[key]
        return key if default is None else default

    def get(self, key, default=None):
        return self.get_with_locale(key, None, default)

    def __getitem__(self, key):
        return self.get(key)

    def __getattr__(self, key):
        if key.startswith("_"):
            raise AttributeError(key)
        return self.get(key)

    def __call__(self, key, *args, default=None, locale=None, **kwargs):
        value = self.get_with_locale(key, locale, default)
        if isinstance(value, str) and (args or kwargs):
            try:
                return value.format(*args, **kwargs)
            except (IndexError, KeyError):
                return value
        return value

    def pluralize(self, n: int, key: str):
        forms = self.get(key)
        if not isinstance(forms, list) or not forms:
            return forms
        n = abs(int(n))
        if n % 10 == 1 and n % 100 != 11:
            index = 0
        elif 2 <= n % 10 <= 4 and not 12 <= n % 100 <= 14:
            index = 1
        else:
            index = 2
        return forms[min(index, len(forms) - 1)]


def load_strings(root: str, refmap: dict) -> dict:
    target = os.path.join(root, refmap.get("strings") or "strings")
    files = []
    if os.path.isfile(target):
        files = [target]
    elif os.path.isdir(target):
        files = [os.path.join(target, f) for f in sorted(os.listdir(target))]
    catalogs: dict = {}
    for path in files:
        stem, ext = os.path.splitext(os.path.basename(path))
        if ext not in (".yaml", ".yml", ".json"):
            continue
        locale = stem.rsplit("_", 1)[1] if "_" in stem else "en"
        with open(path, encoding="utf-8") as f:
            data = _load_data(f.read(), path)
        if isinstance(data, dict):
            catalogs.setdefault(locale, {}).update(data)
    return catalogs


class SettingsController:
    def __init__(self, plugin_id: str):
        self._id = plugin_id

    def _plugin(self):
        from . import host
        return host.manager.instance(self._id) if host.manager else None

    def get_setting(self, key, default=None):
        p = self._plugin()
        return p.get_setting(key, default) if p else default

    get = get_setting

    def set_setting(self, key, value, reload_settings=False):
        p = self._plugin()
        if p:
            p.set_setting(key, value, reload_settings)

    set = set_setting

    def __getitem__(self, key):
        return self.get_setting(key)

    def __setitem__(self, key, value):
        self.set_setting(key, value)

    def get_settings(self) -> dict:
        p = self._plugin()
        return p.export_settings() if p else {}

    def clear_settings(self):
        p = self._plugin()
        if p:
            p.import_settings({}, reload_settings=False)


# root (realpath) -> environment dict
ENVIRONMENTS: dict[str, dict] = {}


def environment_for_file(filename: str):
    if not filename:
        return None
    real = os.path.realpath(filename)
    for root, env in ENVIRONMENTS.items():
        if real.startswith(root + os.sep):
            return env
    return None


def make_environment(plugin_id: str, root: str, refmap: dict, metainfo: dict, locale: str) -> dict:
    env = {"settings": SettingsController(plugin_id), "refmap": LazyDict(refmap),
           "metainfo": LazyDict(metainfo), "root": root}
    assets_dir = os.path.join(root, refmap.get("assets") or "assets")
    if os.path.isdir(assets_dir):
        env["assets"] = Assets(assets_dir)
    catalogs = load_strings(root, refmap)
    if catalogs:
        env["strings"] = Strings(catalogs, locale)
    return env


def resolve_placeholders(text: str, env: dict) -> str:
    strings = env.get("strings")
    if not strings or not isinstance(text, str):
        return text
    return re.sub(r"\{(\w+)\}", lambda m: str(strings.get(m.group(1))), text)


def extract_wheels(root: str, refmap: dict, lib_dir: str) -> list[str]:
    wheels = os.path.join(root, refmap.get("wheels") or "wheels")
    paths = []
    if not os.path.isdir(wheels):
        return paths
    for name in sorted(os.listdir(wheels)):
        if not name.endswith(".whl"):
            continue
        target = os.path.join(lib_dir, name[:-4])
        if not os.path.isdir(target):
            extract(os.path.join(wheels, name), target)
        paths.append(target)
    return paths


def module_roots(root: str, refmap: dict) -> list[str]:
    main = refmap.get("main") or "main.py"
    roots = [root, os.path.dirname(os.path.join(root, main))]
    src = os.path.join(root, "src")
    if os.path.isdir(src):
        roots.append(src)
    seen, result = set(), []
    for r in roots:
        r = os.path.realpath(r)
        if r not in seen:
            seen.add(r)
            result.append(r)
    return result


def purge_modules(roots: list[str]):
    for name, module in list(sys.modules.items()):
        f = getattr(module, "__file__", None) or ""
        if f and any(os.path.realpath(f).startswith(r + os.sep) for r in roots):
            del sys.modules[name]
