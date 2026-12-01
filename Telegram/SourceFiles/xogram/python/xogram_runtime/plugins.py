"""Plugin discovery, loading and event dispatch."""

from __future__ import annotations

import ast
import collections
import json
import os
import re
import shutil
import sys
import threading
import time
import traceback
import types
from dataclasses import dataclass, field
from typing import Any

from . import elyx, native, scope

ID_RE = re.compile(r"^[A-Za-z][A-Za-z0-9_-]{1,31}$")
SLOW_CALL_SECONDS = 0.15

# Shipped with exteraGram, so plugins import them without __requirements__:
# import name -> pip package. Installed on demand if the system lacks them.
BUNDLED_LIBRARIES = {
    "requests": "requests", "bs4": "beautifulsoup4", "lxml": "lxml",
    "packaging": "packaging", "PIL": "pillow", "yaml": "PyYAML", "debugpy": "debugpy",
}
# Modules removed from newer Pythons (plugins target 3.11) -> PyPI backports.
REMOVED_STDLIB = {"audioop": "audioop-lts"}
# PEP 508 name + optional extras / version spec; never a pip option or URL.
REQUIREMENT_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]*(\[[A-Za-z0-9,._ -]+\])?\s*([<>=!~]=?\s*[\w.*+!-]+\s*,?\s*)*$")
SLOW_REPORT_INTERVAL = 60.0
PLUGIN_EXTENSIONS = (".plugin", ".py")
META_FIELDS = {
    "__id__": "id",
    "__name__": "name",
    "__description__": "description",
    "__author__": "author",
    "__version__": "version",
    "__icon__": "icon",
    "__app_version__": "app_version",
    "__min_version__": "min_version",
    "__sdk_version__": "sdk_version",
    "__requirements__": "requirements",
}

# Imports that only make sense on Android: a plugin using them loads, but the
# features behind them won't work until the plugin is ported.
ANDROID_MARKERS = ("hook_method", "find_class", "MethodHook", "MethodReplacement",
                   "org.telegram.ui", "android.")


class PluginError(Exception):
    pass


@dataclass
class PluginInfo:
    id: str
    name: str
    path: str
    description: str = ""
    author: str = ""
    version: str = "1.0"
    icon: str = ""
    app_version: str = ""
    min_version: str = ""
    sdk_version: str = ""
    requirements: list = field(default_factory=list)
    enabled: bool = False
    loaded: bool = False
    error: str = ""
    android_only: bool = False
    warning: str = ""
    instance: Any = None
    module: Any = None
    module_name: str = ""
    kind: str = "single"          # "single" (.plugin / .py) or "elyx"
    root: str = ""                # extracted Elyx directory
    real_base: str = ""           # cached normcase(realpath(root or path))
    refmap: dict = field(default_factory=dict)
    metainfo: dict = field(default_factory=dict)
    sys_paths: list = field(default_factory=list)

    def as_dict(self) -> dict:
        return {
            "id": self.id, "name": self.name, "description": self.description,
            "author": self.author, "version": self.version, "icon": self.icon,
            "path": self.path, "enabled": self.enabled, "loaded": self.loaded,
            "error": self.error, "android_only": self.android_only, "kind": self.kind,
            "warning": self.warning,
            "guarded": bool(_GUARDED(self.id)),
            "has_settings": bool(self.instance is not None and _overrides(
                self.instance, "create_settings")),
        }


def _overrides(instance, name: str) -> bool:
    from base_plugin import BasePlugin
    return getattr(type(instance), name, None) is not getattr(BasePlugin, name, None)


def parse_metadata(source: str, path: str = "") -> PluginInfo:
    """Read plugin metadata with ``ast`` only — plugin code is not executed."""
    try:
        tree = ast.parse(source, filename=path or "<plugin>")
    except SyntaxError as e:
        raise PluginError(f"syntax error: {e}") from None
    meta: dict[str, Any] = {}
    for node in tree.body:
        if not isinstance(node, (ast.Assign, ast.AnnAssign)):
            continue
        targets = node.targets if isinstance(node, ast.Assign) else [node.target]
        for t in targets:
            if isinstance(t, ast.Name) and t.id in META_FIELDS and node.value is not None:
                try:
                    meta[META_FIELDS[t.id]] = ast.literal_eval(node.value)
                except ValueError:
                    raise PluginError(f"{t.id} must be a plain constant") from None
    pid = meta.get("id")
    if not isinstance(pid, str) or not ID_RE.match(pid):
        raise PluginError("__id__ is missing or invalid")
    if not isinstance(meta.get("name"), str) or not meta["name"]:
        raise PluginError("__name__ is missing")
    info = PluginInfo(id=pid, name=meta["name"], path=path)
    for key in ("description", "author", "version", "icon", "app_version",
                "min_version", "sdk_version"):
        if key in meta and meta[key] is not None:
            setattr(info, key, str(meta[key]))
    reqs = meta.get("requirements") or []
    items = reqs if isinstance(reqs, (list, tuple)) else [reqs]
    info.requirements = [part.strip() for r in items
                         for part in re.split(r",\s*(?=[A-Za-z])", str(r)) if part.strip()]
    info.android_only = any(m in source for m in ANDROID_MARKERS)
    return info


def elyx_info(refmap: dict, meta: dict, path: str, root: str = "") -> PluginInfo:
    pid = meta.get("id")
    if not isinstance(pid, str) or not ID_RE.match(pid):
        raise PluginError("metainfo id is missing or invalid")
    if not meta.get("name"):
        raise PluginError("metainfo name is missing")
    info = PluginInfo(id=pid, name=str(meta["name"]), path=path, kind="elyx", root=root,
                      refmap=dict(refmap or {}), metainfo=dict(meta))
    for key in ("description", "author", "version", "icon", "app_version",
                "min_version", "sdk_version"):
        if meta.get(key) is not None:
            setattr(info, key, str(meta[key]))
    info.requirements = elyx.requirements_list(meta.get("requirements"))
    return info


def _imported_modules(info: PluginInfo) -> set:
    """Top-level module names a plugin imports (static, via ast)."""
    paths = list(_source_files(info.root)) if info.kind == "elyx" else [info.path]
    names = set()
    for path in paths:
        try:
            with open(path, encoding="utf-8") as f:
                tree = ast.parse(f.read())
        except (OSError, SyntaxError, UnicodeDecodeError, ValueError):
            continue
        for node in ast.walk(tree):
            if isinstance(node, ast.Import):
                names |= {a.name.split(".")[0] for a in node.names}
            elif isinstance(node, ast.ImportFrom) and node.module and node.level == 0:
                names.add(node.module.split(".")[0])
    return names


def _source_files(root: str):
    for base, _, files in os.walk(root):
        for f in files:
            if f.endswith(".py"):
                yield os.path.join(base, f)


def _scan_android(info: PluginInfo):
    if info.kind != "elyx":
        return
    for path in _source_files(info.root):
        try:
            with open(path, encoding="utf-8") as f:
                if any(m in f.read() for m in ANDROID_MARKERS):
                    info.android_only = True
                    return
        except (OSError, UnicodeDecodeError):
            continue


def _version_tuple(text: str) -> tuple:
    return tuple(int(x) for x in re.findall(r"\d+", text or "")[:4])


def requirement_met(requirement: str, version: str) -> bool:
    """'>=1.4.5.3' style checks used by __sdk_version__ / __app_version__."""
    m = re.match(r"\s*(>=|<=|==|>|<)?\s*([\d.]+)", requirement or "")
    if not m:
        return True
    op, wanted = m.group(1) or ">=", _version_tuple(m.group(2))
    have = _version_tuple(version)
    length = max(len(wanted), len(have))
    have += (0,) * (length - len(have))
    wanted += (0,) * (length - len(wanted))
    return {">=": have >= wanted, "<=": have <= wanted, "==": have == wanted,
            ">": have > wanted, "<": have < wanted}[op]


def check_sdk(info: PluginInfo):
    from . import SDK_VERSION
    if info.sdk_version and not requirement_met(info.sdk_version, SDK_VERSION):
        info.warning = (f"Requires exteraGram SDK {info.sdk_version}; xogram implements "
                        f"{SDK_VERSION}, some features may be missing.")


class HookRegistry:
    """Who listens to what. Pushed to C++ so it only calls us when needed."""

    def __init__(self):
        self.exact: dict[str, list] = {}       # name -> [(priority, plugin_id)]
        self.substring: list = []              # [(substring, priority, plugin_id)]
        self.send_message: list = []           # [(priority, plugin_id)]
        self.incoming_messages: list = []      # [(priority, plugin_id)] — xogram extension

    def clear_plugin(self, plugin_id: str):
        for name in list(self.exact):
            self.exact[name] = [x for x in self.exact[name] if x[1] != plugin_id]
            if not self.exact[name]:
                del self.exact[name]
        self.substring = [x for x in self.substring if x[2] != plugin_id]
        self.send_message = [x for x in self.send_message if x[1] != plugin_id]
        self.incoming_messages = [x for x in self.incoming_messages if x[1] != plugin_id]

    def incoming_message_listeners(self) -> list[str]:
        return [pid for _, pid in sorted(self.incoming_messages, key=lambda x: -x[0])]

    def listeners(self, name: str) -> list[str]:
        found = list(self.exact.get(name, []))
        found += [(p, pid) for sub, p, pid in self.substring if sub in name]
        found.sort(key=lambda x: -x[0])
        seen, result = set(), []
        for _, pid in found:
            if pid not in seen:
                seen.add(pid)
                result.append(pid)
        return result

    def constructor_ids(self, schema) -> list[int]:
        ids = set()
        for name, cls in schema.by_name.items():
            if self.listeners(name):
                ids.add(cls.constructor)
        return sorted(ids)


_GUARDED = lambda plugin_id: False  # noqa: E731


class Manager:
    def __init__(self):
        paths = native.impl.paths()
        self.data_dir = paths["data"]
        self.plugins_dir = paths["plugins"]
        self.settings_dir = os.path.join(self.data_dir, "settings")
        self.state_path = os.path.join(self.data_dir, "plugins.json")
        for d in (self.plugins_dir, self.settings_dir):
            os.makedirs(d, exist_ok=True)
        self.plugins: dict[str, PluginInfo] = {}
        self.hooks = HookRegistry()
        self.menu_items: dict[str, dict] = {}   # item_id -> {plugin, data}
        self._menu_counter = 0
        self._state = self._read_json(self.state_path, {"enabled": {}})
        self.logs: dict[str, collections.deque] = {}
        self._slow_reported: dict = {}
        self._mtimes: dict[str, float] = {}
        self._watcher = None
        self._watcher_stop = threading.Event()
        self._write_lock = threading.Lock()
        self._file_cache: dict[str, str | None] = {}
        native.log_sink = self._record_log
        global _GUARDED
        _GUARDED = self.guarded
        from . import guard
        guard.bind(self)
        if self.dev_mode:
            self._start_watcher()

    # --- persistence ----------------------------------------------------------

    @staticmethod
    def _read_json(path, default):
        try:
            with open(path, encoding="utf-8") as f:
                return json.load(f)
        except (OSError, ValueError):
            return default

    @staticmethod
    def _write_json(path, value):
        import tempfile
        directory = os.path.dirname(path) or "."
        os.makedirs(directory, exist_ok=True)
        fd, tmp = tempfile.mkstemp(prefix=".xogram-", suffix=".tmp", dir=directory)
        try:
            with os.fdopen(fd, "w", encoding="utf-8") as f:
                json.dump(value, f, ensure_ascii=False, indent=1)
            os.replace(tmp, path)
        except Exception:
            try:
                os.remove(tmp)
            except OSError:
                pass
            raise

    def _save_state(self):
        with self._write_lock:
            self._write_json(self.state_path, self._state)

    # xogram: plugins whose risky actions are asked about, chosen by the user.
    def guarded(self, plugin_id: str) -> bool:
        return bool(self._state.get("guard", {}).get(plugin_id, False))

    def set_guarded(self, plugin_id: str, value: bool) -> None:
        self._state.setdefault("guard", {})[plugin_id] = bool(value)
        self._save_state()

    def settings_path(self, plugin_id: str) -> str:
        return os.path.join(self.settings_dir, plugin_id + ".json")

    def load_settings(self, plugin_id: str) -> dict:
        return self._read_json(self.settings_path(plugin_id), {})

    def save_settings(self, plugin_id: str, values: dict):
        self._write_json(self.settings_path(plugin_id), values)

    # --- discovery / lifecycle ---------------------------------------------

    def discover(self):
        for entry in sorted(os.listdir(self.plugins_dir)):
            path = os.path.join(self.plugins_dir, entry)
            is_elyx = elyx.is_plugin_dir(path)
            if not is_elyx and not entry.endswith(PLUGIN_EXTENSIONS):
                continue
            try:
                if is_elyx:
                    info = elyx_info(*elyx.read_dir_meta(path), path, path)
                    _scan_android(info)
                else:
                    with open(path, encoding="utf-8") as f:
                        info = parse_metadata(f.read(), path)
            except (OSError, PluginError, ValueError) as e:
                native.log("error", "plugins", f"{entry}: {e}")
                continue
            if info.id in self.plugins:
                continue
            info.enabled = bool(self._state["enabled"].get(info.id, True))
            self.plugins[info.id] = info

    def _register_library(self, info: PluginInfo, module):
        """exteraGram lets plugins ``import <other_plugin_id>`` (library plugins)."""
        import importlib.util
        import keyword
        pid = info.id
        if not pid.isidentifier() or keyword.iskeyword(pid) or pid in sys.modules:
            return
        try:
            if importlib.util.find_spec(pid) is not None:
                return  # never shadow a real module
        except (ImportError, ValueError):
            return
        sys.modules[pid] = module

    def _load_order(self, infos: list) -> list:
        """Library plugins (imported by other plugins) load first."""
        ids = {i.id for i in infos}
        imported = set()
        for info in infos:
            imported |= _imported_modules(info) & ids
        return sorted(infos, key=lambda i: (i.id not in imported, i.id))

    def load_enabled(self):
        crashed = self._state.pop("loading", None)
        if crashed in self.plugins:
            # The previous run froze or crashed inside this plugin's load.
            info = self.plugins[crashed]
            info.enabled = False
            info.error = "Disabled automatically: the app froze or crashed while loading it last time"
            self._state["enabled"][crashed] = False
            native.log("error", "plugins", f"{crashed}: {info.error}")
        self._save_state()
        for info in self._load_order(list(self.plugins.values())):
            if info.enabled and not info.loaded:
                self.load(info)

    def _prepare_elyx(self, info: PluginInfo, module_name: str):
        """Environment, sys.path and the package for an Elyx plugin."""
        root = os.path.realpath(info.root)
        locale = (getattr(native.impl, "language", lambda: "en")() or "en").split("-")[0]
        env = elyx.make_environment(info.id, root, info.refmap, info.metainfo, locale)
        info.description = elyx.resolve_placeholders(info.description, env)
        elyx.ENVIRONMENTS[root] = env
        lib_dir = os.path.join(self.data_dir, "elyx-libs", info.id)
        info.sys_paths = elyx.extract_wheels(root, info.refmap, lib_dir) + elyx.module_roots(root, info.refmap)
        for p in reversed(info.sys_paths):
            if p not in sys.path:
                sys.path.insert(0, p)
        if "ElyxPlugins" not in sys.modules:
            pkg = types.ModuleType("ElyxPlugins")
            pkg.__path__ = []
            sys.modules["ElyxPlugins"] = pkg
        package = types.ModuleType(module_name)
        package.__path__ = [root]
        sys.modules[module_name] = package
        main = os.path.join(root, info.refmap.get("main") or "main.py")
        if not os.path.isfile(main):
            raise PluginError(f"entry module {info.refmap.get('main') or 'main.py'} not found")
        return main

    def load(self, info: PluginInfo) -> bool:
        self._state["loading"] = info.id
        self._save_state()
        try:
            return self._load(info)
        finally:
            self._state.pop("loading", None)
            self._save_state()

    def _load(self, info: PluginInfo) -> bool:
        from base_plugin import BasePlugin
        info.error = ""
        check_sdk(info)
        try:
            self._ensure_requirements(info)
            if info.kind == "elyx":
                package_name = f"ElyxPlugins.{info.id}"
                path = self._prepare_elyx(info, package_name)
                module_name = f"{package_name}.main"
            else:
                path = info.path
                module_name = f"xogram_plugin_{info.id.replace('-', '_')}"
            with open(path, encoding="utf-8") as f:
                source = f.read()
            module = types.ModuleType(module_name)
            module.__file__ = path
            if info.kind == "elyx":
                module.__package__ = module_name.rsplit(".", 1)[0]
            sys.modules[module_name] = module
            info.module_name = module_name
            exec(compile(source, path, "exec"), module.__dict__)
            self._register_library(info, module)
            # Plugins assign __name__ (their display name), which becomes the
            # __module__ of classes defined after it.
            own = {module_name, module.__dict__.get("__name__")}
            classes = [
                v for v in module.__dict__.values()
                if isinstance(v, type) and issubclass(v, BasePlugin)
                and v is not BasePlugin and v.__module__ in own
            ]
            if not classes:
                raise PluginError("no BasePlugin subclass found")
            instance = classes[-1]()
            instance._xogram_bind(self, info)
            info.instance, info.module = instance, module
            with scope.account(None):
                instance.on_plugin_load()
            info.loaded = True
            native.log("info", "plugins", f"loaded {info.id} {info.version}")
        except Exception as e:  # noqa: BLE001 — plugin code can raise anything
            info.error = f"{type(e).__name__}: {e}"
            native.log("error", "plugins", f"failed to load {info.id}:\n{traceback.format_exc()}")
            self._cleanup(info)
            return False
        finally:
            self.push_hooks()
        return True

    def unload(self, info: PluginInfo):
        if info.instance is not None:
            try:
                info.instance.on_plugin_unload()
            except Exception:  # noqa: BLE001
                native.log("error", "plugins", f"{info.id} on_plugin_unload:\n{traceback.format_exc()}")
        self._cleanup(info)
        self.push_hooks()

    def _cleanup(self, info: PluginInfo):
        self.hooks.clear_plugin(info.id)
        removed_menu = False
        for item_id in [k for k, v in self.menu_items.items() if v["plugin"] == info.id]:
            del self.menu_items[item_id]
            removed_menu = True
        if removed_menu:
            self.push_menu_items()
        if info.module_name:
            sys.modules.pop(info.module_name, None)
        if info.module is not None:
            sys.modules.pop(info.module.__name__, None)
            if sys.modules.get(info.id) is info.module:
                del sys.modules[info.id]
        messenger = sys.modules.get("org.telegram.messenger")
        center = getattr(messenger, "NotificationCenter", None) if messenger else None
        if center is not None and hasattr(center, "remove_for_module"):
            center.remove_for_module(info.module_name, info.module)
        if info.kind == "elyx":
            root = os.path.normcase(os.path.realpath(info.root))
            elyx.ENVIRONMENTS.pop(root, None)
            elyx.ENVIRONMENTS.pop(os.path.realpath(info.root), None)
            for p in info.sys_paths:
                while p in sys.path:
                    sys.path.remove(p)
            elyx.purge_modules(info.sys_paths)
            prefix = f"ElyxPlugins.{info.id}"
            for name in [n for n in sys.modules if n == prefix or n.startswith(prefix + ".")]:
                del sys.modules[name]
            info.sys_paths = []
        info.instance = info.module = None
        info.module_name = ""
        info.loaded = False
        self._file_cache.clear()

    def _implicit_requirements(self, info: PluginInfo) -> list[str]:
        """Bundled exteraGram libraries / stdlib backports the plugin imports."""
        import importlib.util
        wanted = []
        for module in _imported_modules(info):
            package = BUNDLED_LIBRARIES.get(module) or REMOVED_STDLIB.get(module)
            if package and importlib.util.find_spec(module) is None:
                wanted.append(package)
        return wanted

    def _ensure_requirements(self, info: PluginInfo):
        import importlib.metadata
        import importlib.util
        missing = []
        for req in info.requirements:
            name = re.split(r"[<>=!~\[; ]", req, 1)[0].strip()
            installed = False
            try:
                importlib.metadata.distribution(name)
                installed = True
            except importlib.metadata.PackageNotFoundError:
                pass
            if not installed:
                mod = name.replace("-", "_").lower()
                installed = importlib.util.find_spec(mod) is not None
            if not installed:
                missing.append(req)
        missing += [p for p in self._implicit_requirements(info) if p not in missing]
        if not missing:
            return
        bad = [r for r in missing if not REQUIREMENT_RE.match(r)]
        if bad:
            raise PluginError(f"invalid requirement(s): {', '.join(bad)}")
        target = os.path.join(self.data_dir, "site-packages")
        os.makedirs(target, exist_ok=True)
        if target not in sys.path:
            sys.path.append(target)
        exe = _python_executable()
        if not exe:
            raise PluginError("Python interpreter not found to install requirements")
        import subprocess
        cmd = [exe, "-m", "pip", "install", "--disable-pip-version-check",
               "--quiet", "--target", target, *missing]
        native.log("info", "plugins", f"{info.id}: installing {' '.join(missing)}")
        kwargs = {}
        if os.name == "nt":
            kwargs["creationflags"] = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        done = subprocess.run(cmd, capture_output=True, text=True, timeout=300, **kwargs)
        if done.returncode != 0:
            raise PluginError(f"pip failed: {done.stderr.strip()[-500:]}")

    def set_enabled(self, plugin_id: str, enabled: bool) -> bool:
        info = self.plugins.get(plugin_id)
        if info is None:
            return False
        info.enabled = enabled
        self._state["enabled"][plugin_id] = enabled
        self._save_state()
        if enabled and not info.loaded:
            return self.load(info)
        if not enabled and info.loaded:
            self.unload(info)
        return True

    def _remove_files(self, info: PluginInfo):
        try:
            if info.kind == "elyx":
                shutil.rmtree(info.root, ignore_errors=True)
            else:
                os.remove(info.path)
        except OSError:
            pass

    def install(self, source_path: str, enable: bool = True) -> PluginInfo:
        archive = elyx.is_archive(source_path)
        if archive:
            try:
                refmap, meta = elyx.read_archive_meta(source_path)
            except Exception as e:  # noqa: BLE001 — zip / yaml / json errors
                raise PluginError(f"bad Elyx archive: {e}") from None
            info = elyx_info(refmap, meta, source_path)
        else:
            with open(source_path, encoding="utf-8") as f:
                source = f.read()
            info = parse_metadata(source, source_path)
        old = self.plugins.get(info.id)
        if old is not None:
            if old.loaded:
                self.unload(old)
            if os.path.abspath(old.path) != os.path.abspath(source_path):
                self._remove_files(old)
        if archive:
            dest = os.path.join(self.plugins_dir, info.id)
            elyx.extract(source_path, dest)
            info.root = dest
            _scan_android(info)
        else:
            dest = os.path.join(self.plugins_dir, info.id + ".plugin")
            if os.path.abspath(dest) != os.path.abspath(source_path):
                shutil.copyfile(source_path, dest)
        info.path = dest
        info.enabled = enable
        self._state["enabled"][info.id] = enable
        self._save_state()
        self.plugins[info.id] = info
        if enable:
            self.load(info)
        return info

    def uninstall(self, plugin_id: str):
        info = self.plugins.pop(plugin_id, None)
        if info is None:
            return
        if info.loaded:
            self.unload(info)
        self._remove_files(info)
        shutil.rmtree(os.path.join(self.data_dir, "elyx-libs", plugin_id), ignore_errors=True)
        try:
            os.remove(self.settings_path(plugin_id))
        except OSError:
            pass
        self._state["enabled"].pop(plugin_id, None)
        self._file_cache.clear()
        self._save_state()

    # --- per-plugin log -------------------------------------------------------------

    def plugin_for_file(self, filename: str):
        if not filename:
            return None
        cached = self._file_cache.get(filename, ...)
        if cached is not ...:
            return cached
        real = os.path.normcase(os.path.realpath(filename))
        found = None
        for info in self.plugins.values():
            if not info.real_base:
                info.real_base = os.path.normcase(os.path.realpath(info.root or info.path))
            base = info.real_base
            if real == base or real.startswith(base + os.sep):
                found = info.id
                break
        if len(self._file_cache) > 1024:
            self._file_cache.clear()
        self._file_cache[filename] = found
        return found

    def _record_log(self, level: str, tag: str, message: str):
        pid = None
        if tag.startswith("plugin."):
            pid = tag[7:]
        elif tag in self.plugins:
            pid = tag
        else:
            frame = sys._getframe(2)
            while frame is not None and pid is None:
                pid = self.plugin_for_file(frame.f_globals.get("__file__", ""))
                frame = frame.f_back
        if pid is None:
            return
        stamp = time.strftime("%H:%M:%S")
        self.logs.setdefault(pid, collections.deque(maxlen=300)).append(
            f"{stamp} [{level}] {message}")

    # --- developer mode: reload plugins when their files change --------------------

    @property
    def dev_mode(self) -> bool:
        return bool(self._state.get("dev_mode", False))

    def set_dev_mode(self, enabled: bool):
        self._state["dev_mode"] = bool(enabled)
        self._save_state()
        if enabled:
            self._start_watcher()

    def _start_watcher(self):
        if self._watcher is not None and self._watcher.is_alive():
            return
        self._watcher_stop.clear()
        self._mtimes = self._snapshot()
        self._watcher = threading.Thread(target=self._watch, name="xogram-plugin-watcher", daemon=True)
        self._watcher.start()

    def _snapshot(self) -> dict:
        result = {}
        try:
            entries = os.listdir(self.plugins_dir)
        except OSError:
            return result
        for entry in entries:
            path = os.path.join(self.plugins_dir, entry)
            if os.path.isdir(path):
                latest = 0.0
                for base, _, files in os.walk(path):
                    for f in files:
                        try:
                            latest = max(latest, os.path.getmtime(os.path.join(base, f)))
                        except OSError:
                            pass
                result[path] = latest
            elif entry.endswith(PLUGIN_EXTENSIONS):
                try:
                    result[path] = os.path.getmtime(path)
                except OSError:
                    pass
        return result

    def _watch(self):
        while self.dev_mode and not self._watcher_stop.wait(1.5):
            current = self._snapshot()
            changed = [p for p, m in current.items() if self._mtimes.get(p) != m]
            self._mtimes = current
            if changed:
                native.call_on_main(lambda paths=changed: self._reload_paths(paths))

    def _reload_paths(self, paths):
        for path in paths:
            known = [i for i in self.plugins.values()
                     if os.path.realpath(i.root or i.path) == os.path.realpath(path)]
            if known:
                self.reload(known[0].id)
                continue
            try:
                if elyx.is_plugin_dir(path):
                    info = elyx_info(*elyx.read_dir_meta(path), path, path)
                else:
                    with open(path, encoding="utf-8") as f:
                        info = parse_metadata(f.read(), path)
            except (OSError, PluginError, ValueError, UnicodeDecodeError) as e:
                native.log("error", "plugins", f"{os.path.basename(path)}: {e}")
                continue
            if info.id not in self.plugins:
                info.enabled = bool(self._state["enabled"].get(info.id, True))
                self.plugins[info.id] = info
                if info.enabled:
                    self.load(info)

    def reload(self, plugin_id: str) -> bool:
        info = self.plugins.get(plugin_id)
        if info is None:
            return False
        if info.loaded:
            self.unload(info)
        try:
            if info.kind == "elyx":
                fresh = elyx_info(*elyx.read_dir_meta(info.root), info.path, info.root)
                _scan_android(fresh)
            else:
                with open(info.path, encoding="utf-8") as f:
                    fresh = parse_metadata(f.read(), info.path)
        except (OSError, PluginError, ValueError, UnicodeDecodeError) as e:
            info.error = str(e)
            return False
        fresh.enabled = info.enabled
        self.plugins[plugin_id] = fresh
        native.log("info", "plugins", f"reloading {plugin_id}")
        return self.load(fresh) if fresh.enabled else True

    def shutdown(self):
        self._watcher_stop.set()
        for info in list(self.plugins.values()):
            if info.loaded:
                self.unload(info)

    # --- hooks ---------------------------------------------------------------

    def push_hooks(self):
        from . import audit
        observes = _observes_messages()
        has_any = bool(
            self.hooks.exact or self.hooks.substring or self.hooks.incoming_messages
            or audit.ENABLED or observes
        )
        if not has_any:
            native.impl.set_hooks({
                "requests": [],
                "updates": False,
                "update_all": False,
                "update_types": [],
                "send_message": bool(self.hooks.send_message),
            })
            return

        from . import schema
        from .host import MESSAGE_FUNCTIONS
        s = schema()
        func_ids = {cls.constructor for cls in s.functions.values()}
        requests = set()
        update_types = set()
        for name, cls in s.by_name.items():
            if self.hooks.listeners(name):
                if cls.constructor in func_ids:
                    requests.add(cls.constructor)
                else:
                    update_types.add(cls.constructor)
        if audit.ENABLED:
            requests |= func_ids
        if self.hooks.incoming_messages or observes:
            if self.hooks.incoming_messages:
                requests |= {s.by_name[n].constructor for n in MESSAGE_FUNCTIONS
                             if n in s.by_name}
            for uname in (
                "TL_updateNewMessage", "TL_updateNewChannelMessage",
                "TL_updateNewScheduledMessage", "TL_updateShortMessage",
                "TL_updateShortChatMessage", "TL_updateShortSentMessage",
            ):
                cls = s.by_name.get(uname)
                if cls is not None:
                    update_types.add(cls.constructor)
        update_all = bool(self.hooks.substring or audit.ENABLED)
        native.impl.set_hooks({
            "requests": sorted(requests),
            "updates": bool(update_all or update_types),
            "update_all": update_all,
            "update_types": sorted(update_types),
            "send_message": bool(self.hooks.send_message),
        })

    def instance(self, plugin_id: str):
        info = self.plugins.get(plugin_id)
        return info.instance if info and info.loaded else None

    def call_plugin(self, plugin_id: str, method: str, *args):
        """Call a plugin method, isolating the client from its exceptions."""
        inst = self.instance(plugin_id)
        if inst is None:
            return None
        started = time.perf_counter()
        try:
            return getattr(inst, method)(*args)
        except Exception:  # noqa: BLE001
            native.log("error", plugin_id, f"{method} failed:\n{traceback.format_exc()}")
            return None
        finally:
            elapsed = time.perf_counter() - started
            if elapsed > SLOW_CALL_SECONDS:
                self._report_slow(plugin_id, method, elapsed)

    def _report_slow(self, plugin_id: str, method: str, elapsed: float):
        key = (plugin_id, method)
        now = time.monotonic()
        if now - self._slow_reported.get(key, -SLOW_REPORT_INTERVAL) < SLOW_REPORT_INTERVAL:
            return
        self._slow_reported[key] = now
        native.log("warning", plugin_id,
                   f"{method} took {elapsed * 1000:.0f} ms on the UI thread; "
                   f"move slow work to run_on_queue()")

    def run_chain(self, listeners, method: str, name: str, account: int, obj, field_name: str):
        """Run hook ``method`` over ``listeners``; returns (cancelled, obj, modified)."""
        from base_plugin import HookStrategy
        modified = False
        with scope.account(account):
            for pid in listeners:
                args = (account, obj) if name is None else (name, account, obj)
                result = self.call_plugin(pid, method, *args)
                if result is None:
                    continue
                strategy = getattr(result, "strategy", HookStrategy.DEFAULT)
                if strategy == HookStrategy.CANCEL:
                    return True, obj, modified
                if strategy in (HookStrategy.MODIFY, HookStrategy.MODIFY_FINAL):
                    replacement = getattr(result, field_name, None)
                    if replacement is not None:
                        obj = replacement
                    modified = True
                    if strategy == HookStrategy.MODIFY_FINAL:
                        break
        return False, obj, modified

    # --- menu items ------------------------------------------------------------

    def add_menu_item(self, plugin_id: str, data) -> str:
        self._menu_counter += 1
        item_id = data.item_id or f"{plugin_id}:{self._menu_counter}"
        self.menu_items[item_id] = {"plugin": plugin_id, "data": data}
        self.push_menu_items()
        return item_id

    def remove_menu_item(self, item_id: str) -> bool:
        removed = self.menu_items.pop(item_id, None) is not None
        if removed:
            self.push_menu_items()
        return removed

    def push_menu_items(self):
        items = []
        for item_id, entry in self.menu_items.items():
            d = entry["data"]
            items.append({
                "id": item_id,
                "plugin": entry["plugin"],
                "type": getattr(d.menu_type, "name", str(d.menu_type)),
                "text": d.text or "",
                "subtext": d.subtext or "",
                "icon": d.icon or "",
                "priority": int(d.priority or 0),
            })
        items.sort(key=lambda x: -x["priority"])
        native.impl.set_menu_items(items)


def _observes_messages() -> bool:
    messenger = sys.modules.get("org.telegram.messenger")
    center = getattr(messenger, "NotificationCenter", None) if messenger else None
    return bool(center and center.any_observers(center.didReceiveNewMessages))


def _python_executable() -> str:
    """A real python interpreter for pip (sys.executable may be the client)."""
    exe = sys.executable or ""
    if exe and os.path.basename(exe).lower().startswith("python"):
        return exe
    bundled = os.path.join(sys.base_prefix, "python.exe" if os.name == "nt" else "bin/python3")
    if os.path.isfile(bundled):
        return bundled
    return shutil.which("python3") or shutil.which("python") or ""
