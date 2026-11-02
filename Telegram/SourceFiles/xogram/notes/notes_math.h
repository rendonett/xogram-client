// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Xogram::Notes {

// A small TeX layout for $...$ and $$...$$ in notes: letters and digits,
// ^ and _, \frac, \sqrt, \sum \prod \int \lim with limits, \left( \right),
// greek letters, arrows and relations, \text, \mathbf, \mathbb, spaces.
// Unknown commands are shown as written.
[[nodiscard]] QImage RenderMath(
	const QString &tex,
	const QFont &font, // the size of the text around
	QColor color,
	bool display, // $$: centered, bigger operators
	double ratio); // device pixel ratio

struct MathSpan {
	int from = 0;
	int length = 0;
	QString tex;
	bool display = false;
};
// Formulas of a line: $$...$$ first, then $...$ (not "$5 and $6").
[[nodiscard]] std::vector<MathSpan> FindMath(const QString &line);

} // namespace Xogram::Notes
