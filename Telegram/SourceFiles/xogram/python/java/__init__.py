"""Chaquopy's ``java`` module surface used by exteraGram plugins."""

from __future__ import annotations

from xogram_runtime.java_compat import stub_class

jint = jlong = jshort = jbyte = int
jfloat = jdouble = float
jboolean = bool
jchar = str
jvoid = None


def jarray(element_type):
    return lambda items=(): list(items)


def jclass(name: str):
    if name.startswith("org.telegram.tgnet.TLRPC$"):
        from org.telegram.tgnet import TLRPC
        return getattr(TLRPC, name.split("$", 1)[1])
    if name in ("org.telegram.messenger.SharedConfig$ProxyInfo", "org.telegram.messenger.SharedConfig"):
        import org.telegram.messenger as messenger
        return messenger.ProxyInfo if name.endswith("ProxyInfo") else messenger.SharedConfig
    return stub_class(name)


def cast(cls, obj):
    return obj


def dynamic_proxy(*interfaces):
    return type("DynamicProxy", (object,), {})


def static_proxy(*args, **kwargs):
    return type("StaticProxy", (object,), {})


def Override(*args, **kwargs):
    return lambda fn: fn


def method(*args, **kwargs):
    return lambda fn: fn


def constructor(*args, **kwargs):
    return lambda fn: fn


def detach():
    pass
