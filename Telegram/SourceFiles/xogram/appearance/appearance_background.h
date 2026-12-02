// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "xogram/appearance/appearance_settings.h"

#include <QtCore/QPoint>
#include <QtCore/QRect>
#include <QtCore/QSize>
#include <QtGui/QImage>
#include <QtGui/QPixmap>

class QPainter;
class QWidget;

namespace Xogram::Appearance {

struct PaintContextState {
	ThreadKey thread;
	QSize viewportSize;
	QPoint originInViewport; // painter (0,0) relative to background viewport (0,0)
	bool active = false;
};

// RAII scope pushed while painting a chat/topic/channel background or list.
class ThreadPaintScope final {
public:
	ThreadPaintScope(
		const ThreadKey &thread,
		QSize viewportSize,
		QPoint originInViewport = QPoint());
	~ThreadPaintScope();

	ThreadPaintScope(const ThreadPaintScope &) = delete;
	ThreadPaintScope &operator=(const ThreadPaintScope &) = delete;

private:
	PaintContextState _previous;
};

[[nodiscard]] const PaintContextState &CurrentPaintContext();

// Fast filter pipeline (brightness, contrast, saturation, blur, glow, vignette, tint).
[[nodiscard]] QImage ApplyBackgroundFilters(
	QImage image,
	const BackgroundConfig &cfg);

// Fast multi-pass separable box blur on ARGB32_Premultiplied image.
[[nodiscard]] QImage FastBlurImage(QImage image, int radius);

// Paints custom background for `key` (topic -> peer -> global).
// Returns true if a custom background was painted.
[[nodiscard]] bool PaintBackground(
	QPainter &p,
	const ThreadKey &key,
	QWidget *widget,
	QSize fill,
	QRect clip,
	bool paused);

// Paints an explicit BackgroundConfig (used by the live customizer preview).
[[nodiscard]] bool PaintBackgroundConfig(
	QPainter &p,
	const BackgroundConfig &cfg,
	QWidget *widget,
	QSize fill,
	QRect clip,
	bool paused);

// Returns a cached blurred backdrop for glass surfaces (bubbles & notes).
// Returns null pixmap if no custom wallpaper is active for `key`.
[[nodiscard]] QPixmap GlassBackdropFor(
	const ThreadKey &key,
	QSize fill,
	int blurStrength);

// Same as GlassBackdropFor, using an explicit BackgroundConfig (for preview).
[[nodiscard]] QPixmap GlassBackdropForConfig(
	const BackgroundConfig &cfg,
	QSize fill,
	int blurStrength);

// Releases cached decoders/pixmaps (called on app shutdown or cache reset).
void ClearBackgroundCache();

} // namespace Xogram::Appearance
