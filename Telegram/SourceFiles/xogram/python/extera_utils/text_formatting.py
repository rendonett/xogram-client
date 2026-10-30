"""HTML / Markdown -> plain text + Telegram entities (offsets in UTF-16)."""

from __future__ import annotations

import enum
import re
from dataclasses import dataclass
from html.parser import HTMLParser
from typing import List, Optional

from xogram_runtime import schema, tl


class TLEntityType(enum.Enum):
    CODE = "code"
    PRE = "pre"
    STRIKETHROUGH = "strikethrough"
    TEXT_LINK = "text_link"
    BOLD = "bold"
    ITALIC = "italic"
    UNDERLINE = "underline"
    SPOILER = "spoiler"
    CUSTOM_EMOJI = "custom_emoji"
    BLOCKQUOTE = "blockquote"


_TL_NAMES = {
    TLEntityType.CODE: "TL_messageEntityCode",
    TLEntityType.PRE: "TL_messageEntityPre",
    TLEntityType.STRIKETHROUGH: "TL_messageEntityStrike",
    TLEntityType.TEXT_LINK: "TL_messageEntityTextUrl",
    TLEntityType.BOLD: "TL_messageEntityBold",
    TLEntityType.ITALIC: "TL_messageEntityItalic",
    TLEntityType.UNDERLINE: "TL_messageEntityUnderline",
    TLEntityType.SPOILER: "TL_messageEntitySpoiler",
    TLEntityType.CUSTOM_EMOJI: "TL_messageEntityCustomEmoji",
    TLEntityType.BLOCKQUOTE: "TL_messageEntityBlockquote",
}


@dataclass
class RawEntity:
    type: TLEntityType
    offset: int
    length: int
    url: Optional[str] = None
    language: Optional[str] = None
    document_id: Optional[int] = None
    collapsed: bool = False

    def to_tlrpc_object(self):
        e = schema().by_name[_TL_NAMES[self.type]]()
        e.offset, e.length = self.offset, self.length
        if self.type == TLEntityType.TEXT_LINK:
            e.url = self.url or ""
        elif self.type == TLEntityType.PRE:
            e.language = self.language or ""
        elif self.type == TLEntityType.CUSTOM_EMOJI:
            e.document_id = int(self.document_id or 0)
        elif self.type == TLEntityType.BLOCKQUOTE:
            e.collapsed = bool(self.collapsed)
        return e


def u16len(s: str) -> int:
    return len(s.encode("utf-16-le")) // 2


class _Builder:
    def __init__(self):
        self.parts: List[str] = []
        self.pos = 0
        self.entities: List[RawEntity] = []

    def add(self, text: str):
        if text:
            self.parts.append(text)
            self.pos += u16len(text)

    def entity(self, kind, start, **extra):
        if self.pos > start:
            self.entities.append(RawEntity(kind, start, self.pos - start, **extra))

    @property
    def text(self):
        return "".join(self.parts)


# --- HTML -------------------------------------------------------------------------

_HTML_TAGS = {
    "b": TLEntityType.BOLD, "strong": TLEntityType.BOLD,
    "i": TLEntityType.ITALIC, "em": TLEntityType.ITALIC,
    "u": TLEntityType.UNDERLINE, "ins": TLEntityType.UNDERLINE,
    "s": TLEntityType.STRIKETHROUGH, "del": TLEntityType.STRIKETHROUGH,
    "strike": TLEntityType.STRIKETHROUGH,
    "a": TLEntityType.TEXT_LINK, "code": TLEntityType.CODE, "pre": TLEntityType.PRE,
    "spoiler": TLEntityType.SPOILER, "tg-spoiler": TLEntityType.SPOILER,
    "blockquote": TLEntityType.BLOCKQUOTE,
    "emoji": TLEntityType.CUSTOM_EMOJI, "tg-emoji": TLEntityType.CUSTOM_EMOJI,
}


class _HTML(HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.b = _Builder()
        self.stack = []

    def handle_starttag(self, tag, attrs):
        tag = tag.lower()
        if tag == "br":
            self.b.add("\n")
            return
        a = dict(attrs)
        if tag == "span" and a.get("class") == "tg-spoiler":
            tag = "spoiler"
        if tag in _HTML_TAGS:
            self.stack.append((tag, a, self.b.pos))

    def handle_endtag(self, tag):
        tag = tag.lower()
        if tag == "span":
            tag = "spoiler"
        for i in range(len(self.stack) - 1, -1, -1):
            if self.stack[i][0] == tag:
                _, a, start = self.stack.pop(i)
                kind = _HTML_TAGS[tag]
                extra = {}
                if kind == TLEntityType.TEXT_LINK:
                    extra["url"] = a.get("href", "")
                elif kind == TLEntityType.PRE:
                    extra["language"] = a.get("language") or (a.get("class") or "").replace("language-", "")
                elif kind == TLEntityType.CUSTOM_EMOJI:
                    extra["document_id"] = int(a.get("id") or a.get("emoji-id") or 0)
                elif kind == TLEntityType.BLOCKQUOTE:
                    extra["collapsed"] = "expandable" in a or "collapsed" in a
                self.b.entity(kind, start, **extra)
                return

    def handle_data(self, data):
        self.b.add(data)


def parse_html(text: str):
    p = _HTML()
    p.feed(text)
    p.close()
    return p.b.text, sorted(p.b.entities, key=lambda e: e.offset)


# --- Markdown -------------------------------------------------------------------------

_LINK_RE = re.compile(r"(!?)\[((?:\\.|[^\]\\])*)\]\(([^)\s]+)\)")
_TOGGLES = [("||", TLEntityType.SPOILER), ("**", TLEntityType.BOLD),
            ("__", TLEntityType.UNDERLINE), ("*", TLEntityType.BOLD),
            ("_", TLEntityType.ITALIC), ("~", TLEntityType.STRIKETHROUGH)]


def parse_markdown_text(text: str):
    b = _Builder()
    open_marks: dict = {}
    quote_start = None
    quote_collapsed = False
    i, n = 0, len(text)
    at_line_start = True
    while i < n:
        if at_line_start:
            at_line_start = False
            m = re.match(r"(\*\*)?>\s?", text[i:])
            if m:
                if quote_start is None:
                    quote_start, quote_collapsed = b.pos, bool(m.group(1))
                i += m.end()
                continue
            if quote_start is not None:
                b.entity(TLEntityType.BLOCKQUOTE, quote_start, collapsed=quote_collapsed)
                quote_start = None
        c = text[i]
        if c == "\\" and i + 1 < n:
            b.add(text[i + 1])
            i += 2
            continue
        if text.startswith("```", i):
            end = text.find("```", i + 3)
            if end != -1:
                body = text[i + 3:end]
                lang = ""
                first, sep, rest = body.partition("\n")
                if sep and first and re.fullmatch(r"[\w+#.-]+", first):
                    lang, body = first, rest
                start = b.pos
                b.add(body)
                b.entity(TLEntityType.PRE, start, language=lang)
                i = end + 3
                continue
        if c == "`":
            end = text.find("`", i + 1)
            if end != -1:
                start = b.pos
                b.add(text[i + 1:end])
                b.entity(TLEntityType.CODE, start)
                i = end + 1
                continue
        if c in "[!":
            m = _LINK_RE.match(text, i)
            if m:
                label = re.sub(r"\\(.)", r"\1", m.group(2))
                start = b.pos
                b.add(label)
                url = m.group(3)
                if m.group(1):
                    doc = re.search(r"id=(\d+)", url)
                    b.entity(TLEntityType.CUSTOM_EMOJI, start, document_id=int(doc.group(1)) if doc else 0)
                else:
                    b.entity(TLEntityType.TEXT_LINK, start, url=url)
                i = m.end()
                continue
        for mark, kind in _TOGGLES:
            if text.startswith(mark, i):
                if mark in open_marks:
                    b.entity(kind, open_marks.pop(mark))
                else:
                    open_marks[mark] = b.pos
                i += len(mark)
                break
        else:
            b.add(c)
            if c == "\n":
                at_line_start = True
            i += 1
    if quote_start is not None:
        b.entity(TLEntityType.BLOCKQUOTE, quote_start, collapsed=quote_collapsed)
    return b.text, sorted(b.entities, key=lambda e: e.offset)


def parse_text(text: str, parse_mode: str = "HTML", is_caption: bool = False) -> dict:
    if parse_mode.lower() == "html":
        plain, raw = parse_html(text)
    else:
        plain, raw = parse_markdown_text(text)
    return {
        "caption" if is_caption else "message": plain,
        "entities": tl.ArrayList(e.to_tlrpc_object() for e in raw),
    }
