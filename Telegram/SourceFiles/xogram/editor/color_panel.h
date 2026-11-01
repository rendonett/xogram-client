// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "ui/rp_widget.h"

class QLineEdit;

namespace Xogram::EditorExt {

// Dark colors shared by the editor panels (the photo editor is dark).
namespace Look {
[[nodiscard]] QColor Background();
[[nodiscard]] QColor Card();
[[nodiscard]] QColor CardOver();
[[nodiscard]] QColor Text();
[[nodiscard]] QColor Sub();
[[nodiscard]] QColor Accent();
} // namespace Look

// A floating color chooser: saturation/value square, hue and opacity bars,
// hex input, eyedropper, palettes and recent colors.
class ColorPanel final : public Ui::RpWidget {
public:
	ColorPanel(
		QWidget *parent,
		QColor color,
		Fn<void(QColor)> changed);

	void setColor(QColor color);
	void showAt(QPoint bottomCenter); // in parent coordinates
	void setEyedropperSource(Fn<QImage()> grab);

	[[nodiscard]] rpl::producer<QColor> chosen() const; // final pick

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	bool eventFilter(QObject *o, QEvent *e) override;

private:
	enum class Drag {
		None,
		Square,
		Hue,
		Alpha,
	};

	void layout();
	void updateFromHsv(bool notify);
	void dragTo(QPoint point);
	void pickSwatch(QColor color);
	void startEyedropper();
	void finish();

	[[nodiscard]] QRect squareRect() const;
	[[nodiscard]] QRect hueRect() const;
	[[nodiscard]] QRect alphaRect() const;
	[[nodiscard]] QRect previewRect() const;
	[[nodiscard]] QRect dropperRect() const;
	[[nodiscard]] std::vector<std::pair<QRect, QColor>> swatches() const;

	const Fn<void(QColor)> _changed;
	Fn<QImage()> _grab;
	double _hue = 0.;
	double _saturation = 0.;
	double _value = 0.;
	double _alpha = 1.;
	QColor _color;
	Drag _drag = Drag::None;
	QImage _squareCache;
	double _squareCacheHue = -1.;
	not_null<QLineEdit*> _hex;
	base::unique_qptr<Ui::RpWidget> _dropper;
	rpl::event_stream<QColor> _chosen;

};

} // namespace Xogram::EditorExt
