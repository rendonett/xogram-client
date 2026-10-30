"""exteraGram ``hook_utils`` module for xogram.

Java reflection has no desktop equivalent: lookups report "not found" the
same way exteraGram does for a missing class, so well-behaved plugins skip
the Android-only parts.
"""

from xogram_runtime import native


def find_class(class_name: str):
    native.log("debug", "hook_utils", f"find_class({class_name!r}): Android classes are not available")
    return None


def get_private_field(obj, field_name: str):
    return getattr(obj, field_name, None)


def set_private_field(obj, field_name: str, new_value) -> bool:
    try:
        setattr(obj, field_name, new_value)
        return True
    except (AttributeError, TypeError):
        return False


def get_static_private_field(clazz, field_name: str):
    return getattr(clazz, field_name, None) if clazz is not None else None


def set_static_private_field(clazz, field_name: str, new_value) -> bool:
    return set_private_field(clazz, field_name, new_value) if clazz is not None else False


get_field = get_private_field
set_field = set_private_field

from base_plugin import MethodHook  # noqa: E402,F401
from java import jarray  # noqa: E402,F401
