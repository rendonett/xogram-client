"""``java.util`` pieces that matter for TL objects."""

from xogram_runtime.tl import ArrayList  # noqa: F401
from xogram_runtime.java_compat import stub_class

List = ArrayList
Collections = stub_class("java.util.Collections")


class HashMap(dict):
    def put(self, k, v):
        old = self.get(k)
        self[k] = v
        return old

    def containsKey(self, k):
        return k in self

    def size(self):
        return len(self)

    def isEmpty(self):
        return not self

    def remove(self, k):
        return self.pop(k, None)

    def keySet(self):
        return list(self.keys())


HashSet = set
Locale = stub_class("java.util.Locale")


def __getattr__(name):
    value = stub_class(f"java.util.{name}")
    globals()[name] = value
    return value
