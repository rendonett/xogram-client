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
[[nodiscard]] QImage PathMask(
	const QPainterPath &path,
	QSize size,
	bool smooth = false);
// `area` of the image was painted all over; outside the selection it gets
// `before` (the old pixels of the area) back, blended on the soft edge.
// The mask is in the coordinates of the image moved by `maskOrigin`.
void LimitToSelection(
	QImage &image,
	QRect area,
	const QImage &before,
	const QImage &mask,
	QPoint maskOrigin = QPoint());
// The outline of the selected pixels, holes included.
// `smooth` cuts the pixel corners: stairs become diagonals.
[[nodiscard]] QPainterPath MaskToPath(const QImage &mask, bool smooth = false);
// Fills the region of the mask with the color; the `grow` ring around it
// goes under what is there, so the smooth edges of lines stay on top.
// Returns the changed area.
QRect FillRegion(
	QImage &image,
	const QImage &region,
	int grow,
	QColor color,
	bool alphaLocked);

// Where the layer has something painted; empty if nothing.
[[nodiscard]] QRect OpaqueBounds(const QImage &image);

} // namespace Xogram::Studio
