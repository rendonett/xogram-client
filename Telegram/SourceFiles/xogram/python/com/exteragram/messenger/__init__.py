"""``com.exteragram.messenger``: real pieces live in submodules, the rest are stubs."""

from xogram_runtime.java_compat import stub_class


def __getattr__(name):
    value = stub_class(f"com.exteragram.messenger.{name}")
    globals()[name] = value
    return value
