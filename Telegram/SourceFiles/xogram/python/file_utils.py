"""exteraGram ``file_utils`` module for xogram."""

from __future__ import annotations

import os
from typing import List, Optional

from xogram_runtime import native


def _dir(*parts) -> str:
    path = os.path.join(*parts)
    os.makedirs(path, exist_ok=True)
    return path


def get_plugins_dir() -> str:
    return _dir(native.impl.paths()["plugins"])


def get_cache_dir() -> str:
    return _dir(native.impl.paths()["cache"])


def get_files_dir() -> str:
    return _dir(native.impl.paths()["data"], "files")


def get_images_dir() -> str:
    return _dir(native.impl.paths()["data"], "images")


def get_videos_dir() -> str:
    return _dir(native.impl.paths()["data"], "videos")


def get_audios_dir() -> str:
    return _dir(native.impl.paths()["data"], "audios")


def get_documents_dir() -> str:
    return _dir(native.impl.paths()["data"], "documents")


def ensure_dir_exists(path: str) -> str:
    os.makedirs(path, exist_ok=True)
    return path


def list_dir(path: str, recursive: bool = False, include_files: bool = True,
             include_dirs: bool = False, extensions: Optional[List[str]] = None) -> List[str]:
    result = []
    if not os.path.isdir(path):
        return result
    walker = os.walk(path) if recursive else [(path, *next(os.walk(path))[1:])]
    exts = tuple(e.lower() if e.startswith(".") else "." + e.lower() for e in extensions or [])
    for root, dirs, files in walker:
        if include_dirs:
            result += [os.path.join(root, d) for d in dirs]
        if include_files:
            result += [os.path.join(root, f) for f in files
                       if not exts or f.lower().endswith(exts)]
    return result


def write_file(path: str, content: str) -> bool:
    try:
        os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write(content)
        return True
    except OSError:
        return False


def read_file(path: str) -> Optional[str]:
    try:
        with open(path, encoding="utf-8") as f:
            return f.read()
    except OSError:
        return None


def write_file_bytes(path: str, content: bytes) -> bool:
    try:
        os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
        with open(path, "wb") as f:
            f.write(content)
        return True
    except OSError:
        return False


def read_file_bytes(path: str) -> Optional[bytes]:
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError:
        return None


def delete_file(path: str) -> bool:
    try:
        os.remove(path)
        return True
    except OSError:
        return False
