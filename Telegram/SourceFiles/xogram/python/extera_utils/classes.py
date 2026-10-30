"""``extera_utils.classes``: the Java subclassing DSL.

Subclassing Java classes needs the Android runtime. The decorators keep the
class definitions importable; overridden methods are never called by Java.
"""


class Base:
    pass


def java_subclass(*java_classes, **kwargs):
    return lambda cls: cls


def _identity_decorator(*args, **kwargs):
    if len(args) == 1 and callable(args[0]) and not kwargs:
        return args[0]
    return lambda fn: fn


joverride = joverload = jmethod = jconstructor = _identity_decorator


def jfield(*args, **kwargs):
    return None


def jgetmethod(*args, **kwargs):
    return None
