"""Fragments from exteraGram's plugin UI that have a desktop equivalent."""

from xogram_runtime import native
from xogram_runtime.java_compat import stub_class


class PluginSettingsActivity:
    """``presentFragment(PluginSettingsActivity(plugin))`` opens the settings box."""

    def __init__(self, plugin, *args):
        self.plugin_id = plugin.getId() if hasattr(plugin, "getId") else str(plugin)

    def xogram_present(self):
        native.call_on_main(lambda: native.impl.open_plugin_settings(self.plugin_id))


def __getattr__(name):
    value = stub_class(f"com.exteragram.messenger.plugins.ui.{name}")
    globals()[name] = value
    return value
