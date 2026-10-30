"""``java.lang`` boxing helpers; boxed values are plain Python values here."""

import time as _time

from xogram_runtime.java_compat import stub_class


class Integer(int):
    MAX_VALUE = 2**31 - 1
    MIN_VALUE = -2**31

    @staticmethod
    def parseInt(s, radix=10):
        return int(s, radix)

    @staticmethod
    def valueOf(v):
        return int(v)

    @staticmethod
    def toString(v):
        return str(v)


class Long(int):
    MAX_VALUE = 2**63 - 1
    MIN_VALUE = -2**63

    @staticmethod
    def parseLong(s, radix=10):
        return int(s, radix)

    @staticmethod
    def valueOf(v):
        return int(v)

    @staticmethod
    def toString(v):
        return str(v)


class Boolean(int):
    TRUE, FALSE = True, False

    @staticmethod
    def valueOf(v):
        return bool(v)


String = str
CharSequence = str
Object = object


class System:
    @staticmethod
    def currentTimeMillis():
        return int(_time.time() * 1000)

    @staticmethod
    def nanoTime():
        return _time.monotonic_ns()


class Runnable:
    def run(self):
        pass


Thread = stub_class("java.lang.Thread")


def __getattr__(name):
    value = stub_class(f"java.lang.{name}")
    globals()[name] = value
    return value
