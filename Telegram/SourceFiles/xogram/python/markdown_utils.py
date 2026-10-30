"""exteraGram ``markdown_utils`` module for xogram."""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import List

from extera_utils.text_formatting import RawEntity, TLEntityType, parse_markdown_text  # noqa: F401


@dataclass
class ParsedText:
    text: str
    entities: List[RawEntity] = field(default_factory=list)


def parse_markdown(text: str) -> ParsedText:
    plain, entities = parse_markdown_text(text)
    return ParsedText(plain, entities)
