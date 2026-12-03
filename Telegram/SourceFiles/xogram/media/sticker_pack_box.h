// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtCore/QStringList>
#include <QtGui/QColor>
#include <QtGui/QImage>

namespace Window {
class SessionController;
} // namespace Window

namespace Xogram::MediaTools {

// Smart offline background removal: uses local `rembg` if available,
// otherwise runs fast border flood-fill with soft anti-aliased edge feathering.
[[nodiscard]] QImage RemoveBackgroundSmart(
	const QImage &source,
	int tolerance = 34);

// Adds a classic sticker outline + optional soft drop shadow and scales to
// Telegram's 512px sticker bounds (preserving aspect ratio & alpha).
[[nodiscard]] QImage RenderStickerImage(
	const QImage &source,
	bool removeBg,
	int bgTolerance,
	int outlinePx,
	const QColor &outlineColor,
	bool dropShadow);

// Opens the interactive Sticker Pack Studio & Builder dialog.
void ShowStickerPackBox(
	not_null<Window::SessionController*> controller,
	QStringList initialPaths = {});

} // namespace Xogram::MediaTools
