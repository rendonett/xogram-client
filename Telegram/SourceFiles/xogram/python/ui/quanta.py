"""``ui.quanta`` widgets are Android views; available as stubs only."""

from xogram_runtime.java_compat import stub_class


def __getattr__(name):
    value = stub_class(f"ui.quanta.{name}")
    globals()[name] = value
    return value
