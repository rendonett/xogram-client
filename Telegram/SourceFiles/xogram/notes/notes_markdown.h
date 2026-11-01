// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Xogram::Notes {

// Markdown (Obsidian flavour) to Telegram formatting: headings become bold,
// lists get bullets and checkboxes, [[links]] become plain text.
[[nodiscard]] TextWithEntities MarkdownToTelegram(const QString &markdown);

} // namespace Xogram::Notes
