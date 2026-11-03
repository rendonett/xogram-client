// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "base/timer.h"
#include "ui/rp_widget.h"
#include "xogram/editor/brushes.h"
#include "xogram/editor/tools.h"
#include "xogram/studio/studio_document.h"
#include "xogram/studio/studio_widgets.h"

class QTabletEvent;

namespace Xogram::Studio {

struct ToolSettings {
	Tool tool = Tool::Brush;
	QColor primary = QColor(24, 24, 28);
	QColor secondary = QColor(255, 255, 255);

	std::optional<EditorExt::BrushPreset> brush; // nothing: the round pen
	double brushSize = 12.; // document pixels
	double brushOpacity = 1.;
	double eraserSize = 40.;
	double eraserOpacity = 1.;

	int fillTolerance = 32;
	int fillGrow = 1;
	bool fillAllLayers = true;

	int wandTolerance = 32;
	bool wandContiguous = true;
	bool wandAllLayers = true;
	bool wandSmooth = true;

	bool gradientRadial = false;
	bool gradientToTransparent = true;

	double shapeWidth = 6.;
	bool shapeFill = false;
	bool shapeLayers = true; // each shape on its own, editable

	enum class SelectMode {
		Replace,
		Add,
		Subtract,
	};
	SelectMode selectMode = SelectMode::Replace;

	QString textFamily;
	double textSize = 48.;
	bool textBold = false;
	bool textItalic = false;
	int textAlign = 0;
};

enum class TransformAction {
	Apply,
	Cancel,
	FlipHorizontal,
	FlipVertical,
	RotateLeft,
	RotateRight,
	Reset,
};

class Canvas final : public Ui::RpWidget {
public:
	Canvas(QWidget *parent, not_null<ToolSettings*> settings);

	void setDocument(Document *document);
	[[nodiscard]] Document *document() const {
		return _document;
	}

	void fit();
	void zoomTo(double zoom, std::optional<QPointF> around = std::nullopt);
	void zoomBy(double factor, std::optional<QPointF> around = std::nullopt);
	void rotateTo(double angle);
	void setMirror(bool mirror);
	[[nodiscard]] double zoom() const {
		return _zoom;
	}
	[[nodiscard]] double angle() const {
		return _angle;
	}
	[[nodiscard]] bool mirror() const {
		return _mirror;
	}

	// Temporary tools while a key is held: Space hand, R rotate, Alt picker.
	void setHeldTool(std::optional<Tool> tool);
	void setRotateHeld(bool held);
	void toolChanged();
	void cancelGesture();
	// The adjusted active layer shown instead of it, until applied.
	void setPreview(std::optional<QImage> image);
	void transformAction(TransformAction action);
	[[nodiscard]] bool transforming() const {
		return _transform.on;
	}

	[[nodiscard]] rpl::producer<> viewChanges() const;
	[[nodiscard]] rpl::producer<QPoint> cursorMoves() const; // document px
	[[nodiscard]] rpl::producer<QColor> colorPicked() const;
	[[nodiscard]] rpl::producer<QPoint> textRequests() const; // document px

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void mouseDoubleClickEvent(QMouseEvent *e) override;
	void wheelEvent(QWheelEvent *e) override;
	void tabletEvent(QTabletEvent *e) override;
	void leaveEventHook(QEvent *e) override;
	bool eventHook(QEvent *e) override;
	bool focusNextPrevChild(bool next) override {
		return false; // Tab hides the panels
	}

private:
	enum class Gesture {
		None,
		Paint,
		Pan,
		Rotate,
		Zoom,
		Fill,
		Gradient,
		Shape,
		SelectBox,
		SelectLasso,
		Move,
		Pick,
		Transform,
	};
	enum TransformHandle {
		kMoveHandle = 8,
		kRotateHandle = 9,
	};
	struct Transforming {
		bool on = false;
		int layerId = 0;
		bool mask = false;
		QImage floating;
		QImage floatingMask; // linked to the layer
		QPoint maskShift;
		QColor maskFill = QColor(255, 255, 255);
		QImage cutout;
		QRect source;
		bool whole = false;
		std::array<QPointF, 4> quad;
		std::array<QPointF, 4> pressQuad;
		QTransform pressMatrix;
		int handle = -1;
	};

	[[nodiscard]] QTransform view() const;
	[[nodiscard]] QPointF toDocument(QPointF widget) const;
	[[nodiscard]] Tool currentTool() const;
	void updateCursor();
	void markDirty(QRect rect);

	void press(QPointF point, double pressure, Qt::MouseButton button,
		Qt::KeyboardModifiers modifiers);
	void move(QPointF point, double pressure, Qt::KeyboardModifiers modifiers);
	void release(QPointF point, Qt::KeyboardModifiers modifiers);

	void beginPaint(QPointF doc, double pressure, bool eraser);
	void continuePaint(QPointF doc, double pressure);
	void finishPaint();
	void fill(QPointF doc);
	void pick(QPointF doc);
	void commitGradient(QPointF from, QPointF to);
	void commitShape(QPointF from, QPointF to, Qt::KeyboardModifiers mods);
	void commitSelection(QPainterPath path);
	void beginMove();
	void commitMove();
	void wand(QPointF doc);
	void beginTransform();
	void commitTransform();
	void cancelTransform();
	void dragTransform(QPointF doc, Qt::KeyboardModifiers mods);
	void setQuad(std::array<QPointF, 4> quad);
	[[nodiscard]] std::optional<QTransform> quadMatrix(
		const std::array<QPointF, 4> &quad,
		QSize size) const;
	[[nodiscard]] QRect quadBounds() const;
	[[nodiscard]] int transformHandleAt(QPointF widget) const;
	void updateTransformCursor(QPointF widget);
	void paintTransform(QPainter &p);
	[[nodiscard]] ShapeSpec shapeSpec(
		QPointF from,
		QPointF to,
		Qt::KeyboardModifiers mods) const;
	[[nodiscard]] QPainterPath shapePath(
		QPointF from,
		QPointF to,
		Qt::KeyboardModifiers mods) const;

	void paintChecker(QPainter &p, const QPolygonF &area);
	void paintOverlays(QPainter &p);

	const not_null<ToolSettings*> _settings;
	Document *_document = nullptr;
	rpl::lifetime _documentLifetime;

	QImage _composite;
	QRect _dirty;
	QImage _mip;
	QRect _mipDirty;
	int _mipLevel = 0;

	QPointF _center; // document point in the middle of the widget
	double _zoom = 1.;
	double _angle = 0.;
	bool _mirror = false;
	bool _fitPending = true;

	std::optional<Tool> _held;
	bool _rotateHeld = false;
	Gesture _gesture = Gesture::None;
	QPointF _pressWidget;
	QPointF _pressDoc;
	QPointF _lastWidget;
	QPointF _cursorDoc;
	bool _cursorInside = false;
	double _pressAngle = 0.;
	QPointF _pressCenter;
	QPainterPath _lasso;
	Qt::KeyboardModifiers _modifiers;
	bool _tabletDown = false;

	// Painting.
	QImage _stroke;
	std::unique_ptr<QPainter> _strokePainter;
	EditorExt::StrokeRenderer _renderer;
	EditorExt::Stabilizer _stabilizer;
	EditorExt::PerspectiveSnap _snap;
	EditorExt::BrushPreset _strokeBrush;
	QColor _strokeColor;
	double _strokeSize = 0.;
	bool _eraser = false;
	bool _moved = false;
	QRectF _strokeBounds;
	std::vector<QTransform> _copies;
	crl::time _strokeStart = 0;

	// Moving.
	QImage _floating;
	QImage _floatingMask;
	QImage _cutout;
	QPoint _floatingFrom;
	QPoint _floatingAt;
	bool _floatingWhole = false;

	Transforming _transform;

	Overlay _overlay;
	bool _overlayOn = false;
	QImage _preview;

	int _ants = 0;
	base::Timer _antsTimer;

	rpl::event_stream<> _viewChanges;
	rpl::event_stream<QPoint> _cursorMoves;
	rpl::event_stream<QColor> _colorPicked;
	rpl::event_stream<QPoint> _textRequests;

};

} // namespace Xogram::Studio
