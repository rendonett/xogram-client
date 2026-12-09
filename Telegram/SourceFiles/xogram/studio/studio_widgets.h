// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "ui/rp_widget.h"

namespace Xogram::Studio {

// Colors of the Studio, from the Telegram theme (they follow it).
struct Theme {
	QColor window; // panels
	QColor panel; // controls on panels
	QColor hover;
	QColor pressed;
	QColor border;
	QColor fg;
	QColor sub;
	QColor accent;
	QColor accentFg;
	QColor canvas; // around the picture
	bool dark = false;
};
[[nodiscard]] const Theme &CurrentTheme();
[[nodiscard]] rpl::producer<> ThemeChanges();
[[nodiscard]] int Px(double value);
[[nodiscard]] QColor Mix(QColor a, QColor b, double ratio);

enum class Tool {
	Brush,
	Eraser,
	CloneStamp,
	DodgeBurn,
	Fill,
	Gradient,
	Picker,
	Move,
	SelectRect,
	SelectEllipse,
	SelectLasso,
	Wand,
	Transform,
	Crop,
	Line,
	Rectangle,
	Ellipse,
	Text,
	Hand,
	Zoom,
};
[[nodiscard]] QString ToolName(Tool tool);
void PaintToolIcon(QPainter &p, QRectF rect, Tool tool, QColor color);

// A square button with a painted icon.
class IconButton final : public Ui::RpWidget {
public:
	IconButton(
		QWidget *parent,
		Fn<void(QPainter&, QRectF, QColor)> icon,
		QString tooltip,
		int size);

	void setActive(bool active);
	void setClickedCallback(Fn<void()> callback);
	void setContextCallback(Fn<void(QPoint global)> callback);

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void enterEventHook(QEnterEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	Fn<void(QPainter&, QRectF, QColor)> _icon;
	Fn<void()> _clicked;
	Fn<void(QPoint)> _context;
	bool _active = false;
	bool _over = false;
	bool _down = false;

};

// "Size  24 px" with the bar filled to the value; drag, wheel, arrows.
class ValueSlider final : public Ui::RpWidget {
public:
	struct Args {
		QString label;
		double value = 0.;
		double min = 0.;
		double max = 1.;
		int decimals = 0;
		QString suffix;
		double display = 1.; // shown value = value * display
		bool logarithmic = false; // for sizes
		Fn<void(double)> changed;
	};
	ValueSlider(QWidget *parent, Args args);

	void setValue(double value);
	[[nodiscard]] double value() const {
		return _args.value;
	}

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void wheelEvent(QWheelEvent *e) override;

private:
	[[nodiscard]] double ratioOf(double value) const;
	[[nodiscard]] double valueAt(double ratio) const;
	void setFromX(int x);

	Args _args;
	bool _dragging = false;

};

// A rounded text button; `toggle` keeps it on.
class TextButton final : public Ui::RpWidget {
public:
	TextButton(QWidget *parent, QString text, bool accent = false);

	void setText(const QString &text);
	void setActive(bool active);
	void setClickedCallback(Fn<void(QPoint globalBottomLeft)> callback);
	[[nodiscard]] int naturalWidth() const;

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void enterEventHook(QEnterEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	QString _text;
	bool _accent = false;
	bool _active = false;
	bool _over = false;
	Fn<void(QPoint)> _clicked;

};

// Lays out children left to right, wrapping when needed.
class FlowRow final : public Ui::RpWidget {
public:
	FlowRow(QWidget *parent, int gap);
	void relayout();
	[[nodiscard]] int heightForWidth(int width) const override;

protected:
	void resizeEvent(QResizeEvent *e) override;

private:
	int place(int width, bool apply) const;
	int _gap = 4;

};

} // namespace Xogram::Studio
