"""TL schema parser and binary codec.

Objects are generated from api.tl at runtime, named like Telegram Android's
TLRPC classes (``TL_messages_sendMessage``, base classes ``Message``,
``messages_Messages``) so exteraGram plugins can use them unchanged.
"""

from __future__ import annotations

import re
import struct
import zlib
from dataclasses import dataclass, field

VECTOR_ID = 0x1CB5C415
GZIP_PACKED_ID = 0x3072CFA1
BOOL_TRUE_ID = 0x997275B5
BOOL_FALSE_ID = 0xBC799737

_BUILTIN_SKIP = {"vector", "boolFalse", "boolTrue", "true", "error", "null"}


class TLError(Exception):
    pass


@dataclass
class Param:
    name: str
    type: str
    flag_field: str | None = None
    flag_bit: int = 0

    @property
    def is_flag_word(self) -> bool:
        return self.type == "#"

    @property
    def is_true_flag(self) -> bool:
        return self.flag_field is not None and self.type == "true"


@dataclass
class Combinator:
    name: str
    id: int
    params: list[Param]
    result: str
    is_function: bool
    flag_words: list[str] = field(default_factory=list)

    @property
    def java_name(self) -> str:
        return "TL_" + self.name.replace(".", "_")


_LINE_RE = re.compile(r"^([\w.]+)(?:#([0-9a-fA-F]+))?\s+(.*?)\s*=\s*([^;]+);$")
_PARAM_RE = re.compile(r"^(\w+):(?:(\w+)\.(\d+)\?)?(.+)$")


def _crc_from_line(line: str) -> int:
    text = re.sub(r"\s+", " ", line.replace(";", "").strip())
    text = re.sub(r"[{}]", "", text)
    return zlib.crc32(text.encode()) & 0xFFFFFFFF


def parse_schema(text: str) -> list[Combinator]:
    result = []
    functions = False
    for raw in text.splitlines():
        line = raw.split("//", 1)[0].strip()
        if not line:
            continue
        if line == "---functions---":
            functions = True
            continue
        if line == "---types---":
            functions = False
            continue
        m = _LINE_RE.match(line)
        if not m:
            continue
        name, hex_id, params_text, res = m.groups()
        if name in _BUILTIN_SKIP:
            continue
        cid = int(hex_id, 16) if hex_id else _crc_from_line(line)
        params = []
        flag_words = []
        for token in params_text.split():
            if token.startswith("{"):
                continue  # generic type declaration like {X:Type}
            pm = _PARAM_RE.match(token)
            if not pm:
                raise TLError(f"bad param {token!r} in {name}")
            pname, fword, fbit, ptype = pm.groups()
            p = Param(pname, ptype, fword, int(fbit) if fbit else 0)
            if p.is_flag_word:
                flag_words.append(pname)
            params.append(p)
        result.append(Combinator(name, cid, params, res.strip(), functions, flag_words))
    return result


def java_type_name(tl_type: str) -> str:
    """TL type 'messages.Messages' -> Java abstract class 'messages_Messages'."""
    return tl_type.replace(".", "_")


# --- runtime objects --------------------------------------------------------

class ArrayList(list):
    """java.util.ArrayList look-alike used for TL vectors."""

    def add(self, *args):
        if len(args) == 1:
            self.append(args[0])
        else:
            self.insert(args[0], args[1])
        return True

    def addAll(self, items):
        self.extend(items)
        return True

    def get(self, index):
        return self[index]

    def set(self, index, value):
        old = self[index]
        self[index] = value
        return old

    def size(self):
        return len(self)

    def isEmpty(self):
        return not self

    def contains(self, item):
        return item in self

    def indexOf(self, item):
        try:
            return self.index(item)
        except ValueError:
            return -1

    def remove(self, item):
        if not self:
            return False
        if isinstance(item, int) and not isinstance(item, bool) and not (
            isinstance(self[0], int)
        ):
            return self.pop(item)
        try:
            super().remove(item)
            return True
        except ValueError:
            return False

    def toArray(self):
        return list(self)


class TLObject:
    """Base for every generated TL class."""

    _combinator: Combinator
    _schema: "Schema"
    constructor: int = 0

    def __init__(self, /, **kwargs):
        object.__setattr__(self, "_explicit_flags", set())
        for p in self._combinator.params:
            if p.is_flag_word:
                object.__setattr__(self, p.name, 0)
            elif p.is_true_flag:
                object.__setattr__(self, p.name, False)
            elif p.flag_field is not None:
                object.__setattr__(self, p.name, None)
            else:
                object.__setattr__(self, p.name, _default_for(p.type))
        for k, v in kwargs.items():
            setattr(self, k, v)
        object.__setattr__(self, "_explicit_flags", set())

    def __setattr__(self, name, value):
        if name in self._combinator.flag_words:
            # Java-style code sets flag bits by hand; honour them on write.
            self._explicit_flags.add(name)
        object.__setattr__(self, name, value)

    def __repr__(self):
        # Unset optional fields, false flags and empty vectors are omitted.
        fields = []
        for p in self._combinator.params:
            if p.is_flag_word:
                continue
            value = getattr(self, p.name)
            if value is None or value is False or (isinstance(value, list) and not value):
                continue
            fields.append(f"{p.name}={value!r}")
        return f"{type(self).__name__}({', '.join(fields)})"

    def __eq__(self, other):
        return type(self) is type(other) and all(
            getattr(self, p.name) == getattr(other, p.name)
            for p in self._combinator.params if not p.is_flag_word
        )

    __hash__ = object.__hash__

    def __getattr__(self, name):
        # Java TLRPC base classes declare the fields of every subclass, so
        # e.g. ``peer.channel_id`` is 0 on a TL_peerUser instead of failing.
        union = type(self).__dict__.get("_union_fields") or getattr(type(self), "_union_fields", None)
        if union and name in union:
            value = union[name]
            return ArrayList() if isinstance(value, list) else value
        raise AttributeError(f"{type(self).__name__} has no field {name!r}")

    @property
    def tl_name(self) -> str:
        return self._combinator.name

    def serialize(self) -> bytes:
        w = Writer()
        self._schema.write_object(w, self)
        return w.getvalue()

    # Java API names
    def serializeToStream(self, stream):
        stream.write(self.serialize())

    def getObjectSize(self):
        return len(self.serialize())


def _default_for(tl_type: str):
    if tl_type in ("int", "long"):
        return 0
    if tl_type == "double":
        return 0.0
    if tl_type == "string":
        return ""
    if tl_type == "bytes":
        return b""
    if tl_type == "int128":
        return b"\0" * 16
    if tl_type == "int256":
        return b"\0" * 32
    if tl_type == "Bool":
        return False
    if tl_type.lower().startswith("vector<"):
        return ArrayList()
    return None


class Reader:
    def __init__(self, data: bytes, pos: int = 0):
        self.data = data
        self.pos = pos

    def take(self, n: int) -> bytes:
        if self.pos + n > len(self.data):
            raise TLError("unexpected end of data")
        chunk = self.data[self.pos:self.pos + n]
        self.pos += n
        return chunk

    def int(self) -> int:
        return struct.unpack("<i", self.take(4))[0]

    def uint(self) -> int:
        return struct.unpack("<I", self.take(4))[0]

    def long(self) -> int:
        return struct.unpack("<q", self.take(8))[0]

    def double(self) -> float:
        return struct.unpack("<d", self.take(8))[0]

    def bytes(self) -> bytes:
        first = self.take(1)[0]
        if first < 254:
            length, header = first, 1
        else:
            length, header = int.from_bytes(self.take(3), "little"), 4
        value = self.take(length)
        self.take((-(header + length)) % 4)
        return value


class Writer:
    def __init__(self):
        self._parts: list[bytes] = []

    def raw(self, b: bytes):
        self._parts.append(b)

    def int(self, v: int):
        self.raw(struct.pack("<i", _to_signed32(v)))

    def uint(self, v: int):
        self.raw(struct.pack("<I", v & 0xFFFFFFFF))

    def long(self, v: int):
        self.raw(struct.pack("<q", _to_signed64(v)))

    def double(self, v: float):
        self.raw(struct.pack("<d", v))

    def bytes(self, v: bytes):
        n = len(v)
        if n < 254:
            header = bytes([n])
        else:
            header = b"\xfe" + n.to_bytes(3, "little")
        self.raw(header + v + b"\0" * ((-(len(header) + n)) % 4))

    def getvalue(self) -> bytes:
        return b"".join(self._parts)


def _is_bare(t: str) -> bool:
    """'%Type' or a lowercase constructor name ('messages.messages') is bare."""
    if t.startswith("%"):
        return True
    last = t.rsplit(".", 1)[-1]
    return bool(last) and last[0].islower() and t not in (
        "int", "long", "double", "string", "bytes", "int128", "int256", "true")


def _to_signed32(v: int) -> int:
    v &= 0xFFFFFFFF
    return v - (1 << 32) if v >= 1 << 31 else v


def _to_signed64(v: int) -> int:
    v &= 0xFFFFFFFFFFFFFFFF
    return v - (1 << 64) if v >= 1 << 63 else v


class Schema:
    def __init__(self, text: str):
        self.combinators = parse_schema(text)
        self.by_id: dict[int, type[TLObject]] = {}
        self.by_name: dict[str, type[TLObject]] = {}
        self.types: dict[str, type] = {}
        self.functions: dict[str, type[TLObject]] = {}
        for c in self.combinators:
            base = TLObject if c.is_function else self._type_class(c.result)
            cls = type(c.java_name, (base,), {
                "_combinator": c,
                "_schema": self,
                "constructor": c.id,
            })
            self.by_id[c.id] = cls
            self.by_name[c.java_name] = cls
            if c.is_function:
                self.functions[c.java_name] = cls
        unions: dict[str, dict] = {}
        for c in self.combinators:
            if c.is_function:
                continue
            fields = unions.setdefault(java_type_name(c.result), {})
            for p in c.params:
                if p.is_flag_word or p.name in fields:
                    continue
                fields[p.name] = (False if p.is_true_flag else
                                  None if p.flag_field is not None else _default_for(p.type))
        for name, fields in unions.items():
            self.types[name]._union_fields = fields

    def _type_class(self, tl_type: str):
        name = java_type_name(tl_type)
        if name not in self.types:
            self.types[name] = type(name, (TLObject,), {})
        return self.types[name]

    def name_of(self, constructor_id: int) -> str | None:
        cls = self.by_id.get(constructor_id & 0xFFFFFFFF)
        return cls.__name__ if cls else None

    # --- reading -----------------------------------------------------------

    def parse(self, data: bytes):
        return self.read_boxed(Reader(data))

    def parse_result(self, function_name: str, data: bytes):
        """Parse an RPC result using the declared return type of a function."""
        cls = self.functions.get(function_name)
        if cls is None:
            return self.parse(data)
        return self.read_value(Reader(data), cls._combinator.result)

    def serialize_result(self, function_name: str, value) -> bytes:
        w = Writer()
        cls = self.functions.get(function_name)
        if cls is None or isinstance(value, TLObject):
            self.write_object(w, value)
        else:
            self.write_value(w, cls._combinator.result, value, function_name)
        return w.getvalue()

    def read_boxed(self, r: Reader):
        cid = r.uint()
        if cid == GZIP_PACKED_ID:
            return self.parse(zlib.decompress(r.bytes(), 15 + 32))
        if cid == VECTOR_ID:
            # untyped vector: guess items are boxed objects
            return ArrayList(self.read_boxed(r) for _ in range(r.int()))
        if cid == BOOL_TRUE_ID:
            return True
        if cid == BOOL_FALSE_ID:
            return False
        cls = self.by_id.get(cid)
        if cls is None:
            raise TLError(f"unknown constructor 0x{cid:08x}")
        return self._read_fields(r, cls)

    def _read_fields(self, r: Reader, cls):
        obj = cls.__new__(cls)
        object.__setattr__(obj, "_explicit_flags", set())
        flags: dict[str, int] = {}
        for p in cls._combinator.params:
            if p.is_flag_word:
                value = r.uint()
                flags[p.name] = value
            elif p.flag_field is not None:
                present = bool(flags.get(p.flag_field, 0) & (1 << p.flag_bit))
                if p.type == "true":
                    value = present
                else:
                    value = self.read_value(r, p.type) if present else None
            else:
                value = self.read_value(r, p.type)
            object.__setattr__(obj, p.name, value)
        return obj

    def read_value(self, r: Reader, t: str):
        if t == "int":
            return r.int()
        if t == "long":
            return r.long()
        if t == "double":
            return r.double()
        if t == "string":
            return r.bytes().decode("utf-8", "surrogateescape")
        if t == "bytes":
            return r.bytes()
        if t == "int128":
            return r.take(16)
        if t == "int256":
            return r.take(32)
        if t == "Bool":
            cid = r.uint()
            if cid not in (BOOL_TRUE_ID, BOOL_FALSE_ID):
                raise TLError(f"bad Bool 0x{cid:08x}")
            return cid == BOOL_TRUE_ID
        if t.startswith("Vector<"):
            cid = r.uint()
            if cid == GZIP_PACKED_ID:
                return self.read_value(Reader(zlib.decompress(r.bytes(), 15 + 32)), t)
            if cid != VECTOR_ID:
                raise TLError(f"expected vector, got 0x{cid:08x}")
            inner = t[7:-1]
            return ArrayList(self.read_value(r, inner) for _ in range(r.int()))
        if t.startswith("vector<"):
            inner = t[7:-1]
            return ArrayList(self.read_value(r, inner) for _ in range(r.int()))
        if _is_bare(t):
            cls = self._bare_class(t.lstrip("%"))
            if cls is not None:
                return self._read_fields(r, cls)
        return self.read_boxed(r)

    def _bare_class(self, t: str):
        name = "TL_" + t.replace(".", "_")
        cls = self.by_name.get(name)
        if cls is None:
            # %Type: the single constructor of a type
            base = self.types.get(java_type_name(t))
            if base is not None:
                subs = [c for c in self.by_id.values() if issubclass(c, base)]
                if len(subs) == 1:
                    cls = subs[0]
        return cls

    # --- writing -----------------------------------------------------------

    def write_object(self, w: Writer, obj):
        if isinstance(obj, bool):
            w.uint(BOOL_TRUE_ID if obj else BOOL_FALSE_ID)
            return
        if isinstance(obj, list):
            w.uint(VECTOR_ID)
            w.int(len(obj))
            for item in obj:
                self.write_object(w, item)
            return
        if not isinstance(obj, TLObject):
            raise TLError(f"cannot serialize {type(obj).__name__} as TL object")
        w.uint(obj._combinator.id)
        self._write_fields(w, obj)

    def _write_fields(self, w: Writer, obj: TLObject):
        c = obj._combinator
        flags = {}
        for word in c.flag_words:
            explicit = word in obj._explicit_flags
            value = int(getattr(obj, word) or 0) if explicit else 0
            for p in c.params:
                if p.flag_field != word:
                    continue
                bit = 1 << p.flag_bit
                v = getattr(obj, p.name)
                if p.type == "true":
                    if v:
                        value |= bit
                    elif not explicit:
                        value &= ~bit
                elif v is not None:
                    value |= bit
                elif explicit and (value & bit):
                    value &= ~bit
            flags[word] = value
        for p in c.params:
            if p.is_flag_word:
                w.uint(flags[p.name])
                continue
            v = getattr(obj, p.name)
            if p.flag_field is not None:
                if p.type == "true" or not flags[p.flag_field] & (1 << p.flag_bit):
                    continue
                if v is None:
                    raise TLError(f"{c.name}.{p.name}: flag set but value is None")
            self.write_value(w, p.type, v, f"{c.name}.{p.name}")

    def write_value(self, w: Writer, t: str, v, where: str = ""):
        try:
            if t == "int":
                w.int(int(v))
            elif t == "long":
                w.long(int(v))
            elif t == "double":
                w.double(float(v))
            elif t == "string":
                w.bytes((v or "").encode("utf-8", "surrogateescape")
                        if isinstance(v, str) or v is None else bytes(v))
            elif t == "bytes":
                w.bytes(v.encode() if isinstance(v, str) else bytes(v or b""))
            elif t in ("int128", "int256"):
                expected = 16 if t == "int128" else 32
                raw = bytes(v or (b"\0" * expected))
                if len(raw) != expected:
                    raise TLError(f"{where}: {t} requires {expected} bytes, got {len(raw)}")
                w.raw(raw)
            elif t == "Bool":
                w.uint(BOOL_TRUE_ID if v else BOOL_FALSE_ID)
            elif t.startswith(("Vector<", "vector<")):
                if t[0] == "V":
                    w.uint(VECTOR_ID)
                items = list(v or [])
                w.int(len(items))
                for item in items:
                    self.write_value(w, t[7:-1], item, where)
            elif _is_bare(t):
                self._write_fields(w, v)
            else:
                if v is None:
                    raise TLError("value is None")
                self.write_object(w, v)
        except TLError as e:
            raise TLError(f"{where}: {e}") from None
