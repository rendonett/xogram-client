"""exteraGram's Java ``PluginsController`` backed by the xogram plugin manager."""

from __future__ import annotations

from xogram_runtime import native
from xogram_runtime.java_compat import stub_class


def _manager():
    from xogram_runtime import host
    return host.manager


class Plugin:
    """Java ``Plugin`` model as seen by other plugins."""

    def __init__(self, info):
        self._info = info
        self.id = info.id
        self.name = info.name

    @property
    def enabled(self) -> bool:
        return self._info.enabled

    def getId(self):
        return self._info.id

    def getName(self):
        return self._info.name

    def getVersion(self):
        return self._info.version

    def getDescription(self):
        return self._info.description

    def getAuthor(self):
        return self._info.author

    def getIcon(self):
        return self._info.icon

    def isEnabled(self) -> bool:
        return self._info.enabled

    def getError(self):
        return self._info.error or None

    def hasError(self) -> bool:
        return bool(self._info.error)

    def get(self, key, default=None):
        return getattr(self._info, key, default)


class _PluginsMap:
    """``PluginsController.getInstance().plugins`` — a Java Map<String, Plugin>."""

    def _all(self):
        m = _manager()
        return m.plugins if m is not None else {}

    def get(self, plugin_id, default=None):
        info = self._all().get(plugin_id)
        return Plugin(info) if info is not None else default

    def containsKey(self, plugin_id) -> bool:
        return plugin_id in self._all()

    __contains__ = containsKey

    def keySet(self):
        return list(self._all().keys())

    keys = keySet

    def values(self):
        return [Plugin(i) for i in self._all().values()]

    def size(self) -> int:
        return len(self._all())

    __len__ = size

    def __iter__(self):
        return iter(self.keySet())

    def __getitem__(self, plugin_id):
        return Plugin(self._all()[plugin_id])

    def items(self):
        return [(k, Plugin(v)) for k, v in self._all().items()]


class PluginsController:
    _instance = None

    def __init__(self):
        self.plugins = _PluginsMap()

    @classmethod
    def getInstance(cls) -> "PluginsController":
        if cls._instance is None:
            cls._instance = cls()
        return cls._instance

    @property
    def pluginsDir(self):
        return native.impl.paths()["plugins"]

    def getPluginPath(self, plugin_id):
        info = _manager().plugins.get(plugin_id)
        return info.path if info else None

    def loadPluginSettings(self, plugin_id=None):
        m = _manager()
        ids = [plugin_id] if plugin_id else list(m.plugins)
        for pid in ids:
            inst = m.instance(pid)
            if inst is not None:
                inst._settings = m.load_settings(pid)

    def openPluginSettings(self, plugin_id, *args):
        native.call_on_main(lambda: native.impl.open_plugin_settings(plugin_id))

    def setPluginEnabled(self, plugin_id, enabled, *args):
        native.call_on_main(lambda: _manager().set_enabled(plugin_id, bool(enabled)))
        return True

    def isPluginEnabled(self, plugin_id) -> bool:
        info = _manager().plugins.get(plugin_id)
        return bool(info and info.enabled)

    def isPluginPinned(self, plugin_id) -> bool:
        return False

    def deletePlugin(self, plugin_id, *args):
        native.call_on_main(lambda: _manager().uninstall(plugin_id))

    def loadPlugin(self, path, *args):
        native.call_on_main(lambda: _manager().install(str(path)))

    def showInstallDialog(self, fragment=None, path=None, *args):
        if path is not None:
            self.loadPlugin(path)

    def isPlugin(self, *args) -> bool:
        return False

    def addXposedHook(self, *args, **kwargs):
        native.log("warning", "PluginsController", "addXposedHook: Android-only, ignored")
        return None

    def removeXposedHook(self, *args, **kwargs):
        return False

    def getEngines(self):
        return []

    engines = property(getEngines)

    def init(self, *args):
        pass

    def restart(self, *args):
        pass

    def shutdown(self, *args):
        pass


class PluginsConstants:
    PYTHON = "python"
    Xposed = stub_class("com.exteragram.messenger.plugins.PluginsConstants.Xposed")
    APP_START = "app_start"
    ON_APP_EVENT = "on_app_event"


def __getattr__(name):
    value = stub_class(f"com.exteragram.messenger.plugins.{name}")
    globals()[name] = value
    return value
