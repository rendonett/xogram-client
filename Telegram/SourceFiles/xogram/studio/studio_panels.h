// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "base/unique_qptr.h"
#include "ui/rp_widget.h"
#include "xogram/studio/studio_canvas.h"

class QLineEdit;

namespace Ui {
class PopupMenu;
class ScrollArea;
} // namespace Ui

namespace Xogram::Studio {

class ValueSlider;
class TextButton;
class IconButton;

// Hue and saturation / value, hex, the last colors and a palette.
class ColorDock final : public Ui::RpWidget {
public:
	ColorDock(QWidget *parent, Fn<void(QColor)> chosen);

	void setColor(QColor color);
	void remember(QColor color);
	[[nodiscard]] int heightForWidth(int width) const override;

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;

private:
	enum class Drag {
		None,
		Square,
		Hue,
	};
	void layout();
	void pickAt(QPoint point);
	void apply(bool notify);
	[[nodiscard]] QColor swatchAt(QPoint point) const;

	const Fn<void(QColor)> _chosen;
	double _hue = 0.;
	double _saturation = 0.;
	double _value = 0.;
	QRect _square;
	QRect _hueBar;
	QRect _swatches;
	QRect _recentRect;
	std::vector<QColor> _palette;
	std::vector<QColor> _recent;
	Drag _drag = Drag::None;
	QImage _squareCache;
	double _squareHue = -1.;
	QLineEdit *_hex = nullptr;

};

class LayersDock final : public Ui::RpWidget {
public:
	LayersDock(QWidget *parent, Fn<Document*()> document);

	void refresh();
	void setStylesCallback(Fn<void()> callback) {
		_openStyles = std::move(callback);
	}

protected:
	void resizeEvent(QResizeEvent *e) override;
	void paintEvent(QPaintEvent *e) override;

private:
	class List;
	void layout();
	void showBlendMenu();

	const Fn<Document*()> _document;
	Fn<void()> _openStyles;
	base::unique_qptr<Ui::PopupMenu> _menu;
	TextButton *_blend = nullptr;
	ValueSlider *_opacity = nullptr;
	IconButton *_alphaLock = nullptr;
	Ui::ScrollArea *_scroll = nullptr;
	List *_list = nullptr;
	std::vector<IconButton*> _buttons;

};

class BrushesDock final : public Ui::RpWidget {
public:
	BrushesDock(QWidget *parent, not_null<ToolSettings*> settings, Fn<void()> changed);

	void refresh();

protected:
	void resizeEvent(QResizeEvent *e) override;

private:
	class Grid;
	const not_null<ToolSettings*> _settings;
	Ui::ScrollArea *_scroll = nullptr;
	Grid *_grid = nullptr;

};

class HistoryDock final : public Ui::RpWidget {
public:
	HistoryDock(QWidget *parent, Fn<Document*()> document);

	void refresh();

protected:
	void resizeEvent(QResizeEvent *e) override;

private:
	class List;
	const Fn<Document*()> _document;
	Ui::ScrollArea *_scroll = nullptr;
	List *_list = nullptr;

};

// Above the canvas: what the current tool can do.
class OptionsBar final : public Ui::RpWidget {
public:
	OptionsBar(
		QWidget *parent,
		not_null<ToolSettings*> settings,
		Fn<void()> changed);

	void rebuild();
	void syncSize();
	void setTransformCallback(Fn<void(TransformAction)> callback) {
		_transformAction = std::move(callback);
	}
	void setCropCallback(Fn<void(CropAction)> callback) {
		_cropAction = std::move(callback);
	}
	void setStyleCallback(Fn<void()> callback) {
		_styleChanged = std::move(callback);
	}

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;

private:
	void layout();
	void addSlider(ValueSlider *slider);

	const not_null<ToolSettings*> _settings;
	const Fn<void()> _changed;
	std::vector<base::unique_qptr<Ui::RpWidget>> _controls;
	ValueSlider *_size = nullptr;
	Fn<void(TransformAction)> _transformAction;
	Fn<void(CropAction)> _cropAction;
	Fn<void()> _styleChanged;

};

// The tools down the left side and the two colors.
class Toolbox final : public Ui::RpWidget {
public:
	Toolbox(
		QWidget *parent,
		not_null<ToolSettings*> settings,
		Fn<void(Tool)> chosen,
		Fn<void(bool secondary)> colorClicked,
		Fn<void()> swap);

	void refresh();

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;

private:
	const not_null<ToolSettings*> _settings;
	const Fn<void(bool)> _colorClicked;
	const Fn<void()> _swap;
	std::vector<std::pair<Tool, IconButton*>> _buttons;
	QRect _primaryRect;
	QRect _secondaryRect;
	QRect _swapRect;

};

} // namespace Xogram::Studio
