// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Xogram::Notes {

// Markdown (Obsidian flavour) to Telegram formatting: headings become bold,
// lists get bullets and checkboxes, [[links]] become plain text.
// Image embeds are left out, ImageEmbeds() lists them for sending.
[[nodiscard]] TextWithEntities MarkdownToTelegram(const QString &markdown);

// "![[Drawing.png]]", "![[photo.jpg|300]]" or "![alt](path/to/image.png)".
struct ImageEmbed {
	int from = 0;
	int length = 0;
	QString target; // as written: a file name or a path
	int width = 0; // "|300", 0 if not set
};
[[nodiscard]] bool IsImageName(const QString &name);
[[nodiscard]] std::optional<ImageEmbed> FindImageEmbed(const QString &line);

// Tables: "| a | b |" rows, "| --- | :-: |" under the header.
[[nodiscard]] bool IsTableRow(const QString &line);
[[nodiscard]] bool IsTableSeparator(const QString &line);
[[nodiscard]] QStringList TableCells(const QString &row);
// Pads the cells so the pipes line up (in a monospace font).
[[nodiscard]] QStringList FormatTable(const QStringList &rows);
[[nodiscard]] QString EmptyTableRow(int columns);
// "***", "---", "___" alone on a line.
[[nodiscard]] bool IsRuleLine(const QString &line);
// ![[voice.ogg]], ![[clip.mp4]], ![[paper.pdf]]: shown as a file card.
[[nodiscard]] std::optional<ImageEmbed> FindFileEmbed(const QString &line);
[[nodiscard]] QStringList ImageEmbeds(const QString &markdown);

// A line wrapped as <p align="center">...</p> (or right, or <center>),
// the way Obsidian users align text: Obsidian renders it the same.
struct LineAlignment {
	int innerFrom = 0;
	int innerLength = 0;
	Qt::Alignment alignment = Qt::AlignLeft;
};
[[nodiscard]] std::optional<LineAlignment> FindLineAlignment(
	const QString &line);
[[nodiscard]] QString SetLineAlignment(
	const QString &line,
	Qt::Alignment alignment); // AlignLeft removes the wrapper

} // namespace Xogram::Notes
