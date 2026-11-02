// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtGui/QPainterPath>

namespace Xogram::Studio {

// Grayscale8 masks of the document size: 255 selected, 0 not.
[[nodiscard]] QImage WandMask(
	const QImage &source,
	QPoint seed,
	int tolerance,
	bool contiguous);
[[nodiscard]] QImage PathMask(const QPainterPath &path, QSize size);
// The outline of the selected pixels, holes included.
[[nodiscard]] QPainterPath MaskToPath(const QImage &mask);
// Where the layer has something painted; empty if nothing.
[[nodiscard]] QRect OpaqueBounds(const QImage &image);

} // namespace Xogram::Studio
