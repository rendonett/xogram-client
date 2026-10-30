"""``java.io.File`` over ``os.path``; other java.io classes are stubs."""

from __future__ import annotations

import os
import shutil

from xogram_runtime.java_compat import stub_class


class File:
    separator = os.sep

    def __init__(self, parent, child=None):
        if child is not None:
            parent = parent.getAbsolutePath() if isinstance(parent, File) else str(parent)
            self._path = os.path.join(parent, str(child))
        else:
            self._path = parent.getAbsolutePath() if isinstance(parent, File) else str(parent)

    def getAbsolutePath(self) -> str:
        return os.path.abspath(self._path)

    getCanonicalPath = getAbsolutePath

    def getPath(self) -> str:
        return self._path

    def getName(self) -> str:
        return os.path.basename(self._path.rstrip(os.sep))

    def getParent(self):
        return os.path.dirname(self.getAbsolutePath())

    def getParentFile(self):
        return File(self.getParent())

    def exists(self) -> bool:
        return os.path.exists(self._path)

    def isDirectory(self) -> bool:
        return os.path.isdir(self._path)

    def isFile(self) -> bool:
        return os.path.isfile(self._path)

    def length(self) -> int:
        try:
            return os.path.getsize(self._path)
        except OSError:
            return 0

    def lastModified(self) -> int:
        try:
            return int(os.path.getmtime(self._path) * 1000)
        except OSError:
            return 0

    def mkdirs(self) -> bool:
        try:
            os.makedirs(self._path, exist_ok=True)
            return True
        except OSError:
            return False

    mkdir = mkdirs

    def delete(self) -> bool:
        try:
            if os.path.isdir(self._path):
                shutil.rmtree(self._path)
            else:
                os.remove(self._path)
            return True
        except OSError:
            return False

    def createNewFile(self) -> bool:
        if os.path.exists(self._path):
            return False
        open(self._path, "a").close()
        return True

    def renameTo(self, dest) -> bool:
        try:
            os.replace(self._path, dest.getAbsolutePath() if isinstance(dest, File) else str(dest))
            return True
        except OSError:
            return False

    def listFiles(self):
        if not os.path.isdir(self._path):
            return None
        return [File(self._path, n) for n in sorted(os.listdir(self._path))]

    def list(self):
        return sorted(os.listdir(self._path)) if os.path.isdir(self._path) else None

    def toString(self) -> str:
        return self._path

    __str__ = toString

    def __fspath__(self):
        return self._path

    def __repr__(self):
        return f"File({self._path!r})"

    def __eq__(self, other):
        return isinstance(other, File) and self.getAbsolutePath() == other.getAbsolutePath()

    def __hash__(self):
        return hash(self.getAbsolutePath())


def __getattr__(name):
    value = stub_class(f"java.io.{name}")
    globals()[name] = value
    return value
