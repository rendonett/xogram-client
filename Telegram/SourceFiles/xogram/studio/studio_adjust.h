// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "ui/rp_widget.h"

namespace Ui {
class ScrollArea;
} // namespace Ui

namespace Xogram::Studio {

class Document;
class ValueSlider;
class TextButton;

// Camera Raw-like corrections of a layer.
struct Adjustments {
	double exposure = 0.; // EV, -3..3
	double contrast = 0.; // -100..100, as all below
	double highlights = 0.;
	double shadows = 0.;
	double whites = 0.;
	double blacks = 0.;
	double temperature = 0.;
	double tint = 0.;
	double vibrance = 0.;
	double saturation = 0.;
	std::vector<QPointF> curve = { { 0., 0. }, { 1., 1. } }; // 0..1
	double sharpen = 0.; // 0..100
	double blur = 0.; // radius px, 0..60
	double noise = 0.; // 0..100
	double vignette = 0.; // -100..100

	[[nodiscard]] bool identity() const;
	friend inline bool operator==(
		const Adjustments &,
		const Adjustments &) = default;
};

[[nodiscard]] QImage ApplyAdjustments(const QImage &source, const Adjustments &a);
// Luminance histogram, 256 bins, of the opaque pixels.
[[nodiscard]] std::array<int, 256> Histogram(const QImage &image);
// Blacks / whites that stretch the tones to the full range.
[[nodiscard]] Adjustments AutoTone(const QImage &image);
// The looks of the Adjust panel: Auto, B&W, Vivid, Warm, Cool, Fade, Film.
[[nodiscard]] QStringList PresetNames();
[[nodiscard]] Adjustments PresetAdjustments(
	const QString &name,
	const QImage &image);

enum class Filter {
	Grayscale,
	Sepia,
	Invert,
	Posterize,
	Pixelate,
	Blur,
	Sharpen,
	Emboss,
	Noise,
	// PhotoCraft & Overdrive Studio FX
	RemoveBg,
	StickerOutline,
	ChromaticPrism,
	VhsScanlines,
	DeepGlow,
	ThermalVision,
	HalftoneManga,
	PsxRetro,
};
[[nodiscard]] QString FilterName(Filter filter);
[[nodiscard]] QImage ApplyFilter(const QImage &source, Filter filter);

// The "Adjust" panel: sliders, a curve, a histogram and presets with a
// live preview on the canvas.
class AdjustDock final : public Ui::RpWidget {
public:
	AdjustDock(
		QWidget *parent,
		Fn<Document*()> document,
		Fn<void(std::optional<QImage>)> preview);

	void activate(); // shown: starts from the active layer
	void deactivate(); // hidden: the preview goes away

protected:
	void resizeEvent(QResizeEvent *e) override;
	void paintEvent(QPaintEvent *e) override;

private:
	class Content;
	void changed();
	void apply();
	void reset();
	void compute();

	const Fn<Document*()> _document;
	const Fn<void(std::optional<QImage>)> _preview;
	Adjustments _values;
	QImage _source; // the active layer when the panel opened
	int _layerId = 0;
	int _generation = 0;
	bool _active = false;
	Ui::ScrollArea *_scroll = nullptr;
	Content *_content = nullptr;
	TextButton *_apply = nullptr;
	TextButton *_reset = nullptr;

};

} // namespace Xogram::Studio
