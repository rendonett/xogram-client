"""Public ``elyx`` module for Elyx plugins running in xogram.

``from elyx import assets, strings, settings, metainfo, refmap`` resolves to
the calling plugin's values (found by the caller's file location).
"""

from __future__ import annotations

import importlib
import sys

from xogram_runtime.elyx import (  # noqa: F401
    Asset, AssetNotFoundException, Assets, AssetsDirNotFoundException, LazyDict,
    SettingsController, Strings, environment_for_file,
)
from android_utils import OnClickListener, R as Runnable  # noqa: F401

_ENV_KEYS = ("assets", "strings", "settings", "metainfo", "refmap")


def _caller_env():
    frame = sys._getframe(1)
    while frame is not None:
        env = environment_for_file(frame.f_globals.get("__file__", ""))
        if env is not None:
            return env
        frame = frame.f_back
    return None


def get_environment() -> dict:
    env = _caller_env()
    if env is None:
        raise RuntimeError("get_environment() called outside Elyx plugin code")
    return env


def import_module(name: str, package=None):
    return importlib.import_module(name, package)


def Callback(fn):
    return fn


Callback2 = Callback3 = CallbackReturn = Callback


def gen(*args, **kwargs):
    return None


gen2 = gen


def mvel_execute(*args, **kwargs):
    return None


def __getattr__(name):
    if name in _ENV_KEYS:
        env = _caller_env()
        if env is None or name not in env:
            raise ImportError(f"elyx.{name} is not available for this plugin")
        return env[name]
    raise AttributeError(name)


__all__ = ["Asset", "AssetNotFoundException", "Assets", "AssetsDirNotFoundException",
           "Callback", "Callback2", "Callback3", "CallbackReturn", "LazyDict",
           "OnClickListener", "Runnable", "SettingsController", "Strings",
           "gen", "gen2", "get_environment", "import_module", "mvel_execute"]
