// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

class QGraphicsScene;

#include "ui/rp_widget.h"
#include "xogram/editor/brushes.h"
#include "xogram/editor/text_look.h"

namespace Ui {
class ScrollArea;
class VerticalLayout;
class Show;
} // namespace Ui

namespace Xogram::EditorExt {

class ColorPanel;

// The side panel of the photo editor's paint mode: the brush library and
// brush settings, text styles, fonts and effects.
class Studio final : public Ui::RpWidget {
public:
	struct Callbacks {
		Fn<QColor()> color;
		Fn<void(QColor)> setColor;
		Fn<void()> brushChanged;
		Fn<QImage()> grab; // for the eyedropper
		std::shared_ptr<Ui::Show> show;
	};

	Studio(QWidget *parent, Callbacks callbacks);
	~Studio();

	void showTab(bool text);
	void showLayers();
	void showCanvas();
	void showQuickBrush(QPoint global); // right click on a brush
	void place(QRect area); // in parent coordinates

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;

private:
	enum class Page {
		Brushes,
		BrushEditor,
		Text,
		Fonts,
		Catalog,
		Layers,
		Canvas,
	};

	void setPage(Page page);
	void rebuild();
	void fillBrushes(not_null<Ui::VerticalLayout*> content);
	void fillBrushEditor(not_null<Ui::VerticalLayout*> content);
	void fillText(not_null<Ui::VerticalLayout*> content);
	void fillFonts(not_null<Ui::VerticalLayout*> content);
	void fillCatalog(not_null<Ui::VerticalLayout*> content);
	void fillLayers(not_null<Ui::VerticalLayout*> content);
	void fillAnimation(
		not_null<Ui::VerticalLayout*> content,
		QGraphicsScene *scene);
	void fillCanvas(not_null<Ui::VerticalLayout*> content);

	void selectBrush(const std::optional<BrushPreset> &brush);
	void editBrush(BrushPreset brush);
	void importBrush();
	void exportBrush();
	void shareBrush();
	void applyLook();
	void pickColor(QColor current, QPoint global, Fn<void(QColor)> done);
	void toast(const QString &text);

	[[nodiscard]] QRect tabRect(int index) const;
	[[nodiscard]] QRect closeRect() const;

	const Callbacks _callbacks;
	Page _page = Page::Brushes;
	not_null<Ui::ScrollArea*> _scroll;
	base::unique_qptr<ColorPanel> _colorPanel;
	base::unique_qptr<Ui::RpWidget> _quick;
	Fn<void(QColor)> _colorTarget;
	std::optional<BrushPreset> _editing;
	TextLook _look;
	QString _fontFilter;
	bool _catalogRequested = false;
	rpl::lifetime _catalogLifetime;
	rpl::lifetime _layersLifetime;
	rpl::lifetime _animationLifetime;
	rpl::lifetime _canvasLifetime;

};

} // namespace Xogram::EditorExt
