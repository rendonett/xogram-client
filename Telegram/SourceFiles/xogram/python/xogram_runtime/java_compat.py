"""Stand-ins for Android / Java packages imported by exteraGram plugins.

Plugins import things like ``android.widget.TextView`` at module level even
when they only touch them in rare code paths. Those imports succeed and
yield stub classes; *using* one raises ``UnsupportedOnDesktop`` with a clear
message, so the rest of the plugin keeps working.
"""

from __future__ import annotations

import importlib.abc
import importlib.machinery
import sys
import types

STUB_PREFIXES = (
    "android", "androidx", "dalvik", "kotlin", "javax", "java",
    "org.telegram", "com.exteragram", "com.chaquo", "com.google.android",
    "com.radolyn", "org.json", "de.robv", "jnius",
)


class UnsupportedOnDesktop(RuntimeError):
    def __init__(self, name: str):
        super().__init__(
            f"{name} is part of the Android app and is not available in xogram; "
            f"this plugin feature needs porting")
        self.java_name = name


class JavaStubMeta(type):
    def __getattr__(cls, name):
        if name.startswith("__") and name.endswith("__"):
            raise AttributeError(name)
        child = stub_class(f"{cls.__java_name__}.{name}")
        type.__setattr__(cls, name, child)
        return child

    def __call__(cls, *args, **kwargs):
        if cls.__dict__.get("__java_stub__"):
            raise UnsupportedOnDesktop(cls.__java_name__)
        return super().__call__(*args, **kwargs)

    def __repr__(cls):
        return f"<java stub {cls.__java_name__}>"

    def __getitem__(cls, item):
        return cls


def stub_class(java_name: str) -> type:
    short = java_name.rsplit(".", 1)[-1] or "Stub"
    return JavaStubMeta(short, (), {
        "__java_name__": java_name,
        "__java_stub__": True,
        "__module__": java_name.rsplit(".", 1)[0],
    })


class StubModule(types.ModuleType):
    def __getattr__(self, name):
        if name.startswith("__") and name.endswith("__"):
            raise AttributeError(name)
        value = stub_class(f"{self.__name__}.{name}")
        setattr(self, name, value)
        return value


class _StubLoader(importlib.abc.Loader):
    def create_module(self, spec):
        module = StubModule(spec.name)
        module.__path__ = []
        return module

    def exec_module(self, module):
        pass


class _StubFinder(importlib.abc.MetaPathFinder):
    """Runs after the normal finders, so real compat modules win."""

    def find_spec(self, fullname, path, target=None):
        covered = any(fullname == p or fullname.startswith(p + ".")
                      or p.startswith(fullname + ".") for p in STUB_PREFIXES)
        if not covered:
            return None
        return importlib.machinery.ModuleSpec(fullname, _StubLoader(), is_package=True)


_installed = False


def install():
    global _installed
    if not _installed:
        sys.meta_path.append(_StubFinder())
        _installed = True
