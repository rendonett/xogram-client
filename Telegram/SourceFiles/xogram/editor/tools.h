// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "editor/scene/scene_item_base.h"

class QGraphicsScene;
class QGraphicsSceneMouseEvent;
class QKeyEvent;

namespace Xogram::EditorExt {

class CanvasTools;

// Extra tools of the paint mode, on top of the pen / arrow / marker / blur /
// eraser of the photo editor.
enum class CanvasTool {
	None,
	Fill,
	Select,
	Lasso, // select by a free outline, then transform like Select
	Gradient,
};
[[nodiscard]] inline bool SelectsItems(CanvasTool tool) {
	return (tool == CanvasTool::Select) || (tool == CanvasTool::Lasso);
}
[[nodiscard]] CanvasTool CurrentCanvasTool();
void SetCanvasTool(CanvasTool tool);
[[nodiscard]] rpl::producer<CanvasTool> CanvasToolValue();

struct FillSettings {
	int tolerance = 32; // 0..255, per channel
	int grow = 1; // px, covers anti-aliased edges of lines
	bool allLayers = true; // fill what is seen, or only the active layer
};
[[nodiscard]] FillSettings &CurrentFill();

struct GridSettings {
	enum class Style {
		Off,
		Lines,
		Dots,
	};
	Style style = Style::Off;
	int step = 50; // in 1/1600 of the longer canvas side
	bool thirds = false;
};
[[nodiscard]] GridSettings &CurrentGrid();

struct GradientSettings {
	bool radial = false;
	bool toTransparent = true; // or to white
};
[[nodiscard]] GradientSettings &CurrentGradient();
void NotifyGridChanged();
[[nodiscard]] rpl::producer<> GridChanges();

// Help for the hand: a stabilizer smooths the stroke, symmetry repeats
// it mirrored or around the center.
struct StrokeSettings {
	enum class Stabilizer {
		Off,
		Smooth, // averages the last points: steady, a bit behind
		Rope, // the brush is pulled on a string: very straight lines
	};
	enum class Symmetry {
		Off,
		Vertical, // mirrored left and right
		Horizontal, // mirrored top and bottom
		Quad, // both
		Radial, // N copies around the center
		Kaleido, // N mirrored pairs around the center
	};
	Stabilizer stabilizer = Stabilizer::Smooth;
	int strength = 32; // 0..100
	Symmetry symmetry = Symmetry::Off;
	int rays = 6; // 2..24

	// Perspective rulers: vanishing points (relative to the canvas, may
	// lie outside it) and their guides; "snap" makes strokes follow them.
	enum class Perspective {
		Off,
		One,
		Two,
	};
	Perspective perspective = Perspective::Off;
	bool snap = true;
	QPointF vp1 = QPointF(0.5, 0.4);
	QPointF vp2 = QPointF(1.3, 0.4);
};
[[nodiscard]] StrokeSettings &CurrentStroke();
void NotifyStrokeChanged();
[[nodiscard]] rpl::producer<> StrokeChanges();

// The copies a symmetric stroke gets, in scene coordinates (no identity).
[[nodiscard]] std::vector<QTransform> SymmetryTransforms(QRectF canvas);

// The vanishing points in use, in scene coordinates.
[[nodiscard]] std::vector<QPointF> VanishingPoints(QRectF canvas);

// Keeps a stroke on a perspective line: toward a vanishing point (or
// straight across / up, the lines that don't converge), chosen by how the
// stroke starts.
class PerspectiveSnap final {
public:
	void begin(QPointF start, QRectF canvas, double zoom);
	[[nodiscard]] std::optional<QPointF> add(QPointF point);

private:
	bool _active = false;
	bool _decided = false;
	QPointF _start;
	QPointF _direction;
	double _threshold = 0.;
	std::vector<QPointF> _directions;

};

// Filters the points of a stroke.
class Stabilizer final {
public:
	void begin(QPointF point, double zoom);
	// The point the brush goes to, or nothing while it waits.
	[[nodiscard]] std::optional<QPointF> add(QPointF point);
	// Brings the brush to the last point on release.
	[[nodiscard]] std::vector<QPointF> finish();
	[[nodiscard]] bool active() const {
		return _mode != StrokeSettings::Stabilizer::Off;
	}

private:
	StrokeSettings::Stabilizer _mode = StrokeSettings::Stabilizer::Off;
	std::vector<QPointF> _window;
	QPointF _brush;
	QPointF _last;
	int _size = 1;
	double _radius = 0.;

};

void SaveToolSettings();

// The tools of the scene being edited, for the studio's buttons.
[[nodiscard]] CanvasTools *ActiveCanvasTools();
void LoadToolSettings();

struct FillResult {
	QImage image;
	QPoint offset;
};
[[nodiscard]] FillResult FloodFill(
	const QImage &source,
	QPoint seed,
	QColor color,
	int tolerance,
	int grow);

// A change of one item by the select tool, for undo.
struct TransformChange {
	QGraphicsItem *item = nullptr;
	QTransform before;
	QTransform after;
	std::optional<Editor::ItemBase::Placement> placementBefore;
	std::optional<Editor::ItemBase::Placement> placementAfter;
};

// Lives in the scene: the fill and select tools, the grid and the
// selection frame (both drawn over the canvas, never saved).
class CanvasTools final {
public:
	struct Hooks {
		Fn<QImage(bool activeLayerOnly)> composite; // the scene rect
		Fn<void(QImage image, QPoint offset)> addFill;
		Fn<std::vector<QGraphicsItem*>()> candidates; // active layer items
		Fn<void(std::vector<TransformChange>)> commit;
		Fn<void(std::vector<QGraphicsItem*>)> remove; // undoable
		Fn<std::vector<QGraphicsItem*>(std::vector<QGraphicsItem*>)> duplicate;
	};

	CanvasTools(not_null<QGraphicsScene*> scene, Hooks hooks);
	~CanvasTools();

	void setColor(QColor color);
	void reset(); // drops the selection
	[[nodiscard]] QGraphicsScene *scene() const {
		return _scene;
	}

	// Return true when the event was used.
	bool press(not_null<QGraphicsSceneMouseEvent*> e);
	// Before any tool: dragging a vanishing point.
	bool pressGuide(not_null<QGraphicsSceneMouseEvent*> e);
	bool move(not_null<QGraphicsSceneMouseEvent*> e);
	bool release(not_null<QGraphicsSceneMouseEvent*> e);

	void paintForeground(QPainter *p, const QRectF &rect);

	[[nodiscard]] bool hasSelection() const;
	// For animation frames: copies in place (no shift), and the picture.
	[[nodiscard]] std::vector<QGraphicsItem*> copyItems(
		const std::vector<QGraphicsItem*> &items);
	[[nodiscard]] QImage composite(bool activeLayerOnly) const;
	void removeSelection();
	void duplicateSelection();
	bool key(not_null<QKeyEvent*> e);

private:
	enum class Drag {
		None,
		Band,
		Move,
		Scale,
		Rotate,
		Lasso,
		Gradient,
		Vanish,
	};
	struct Target {
		QGraphicsItem *item = nullptr;
		QTransform transform;
		std::optional<Editor::ItemBase::Placement> placement;
	};

	void fill(QPointF position);
	void select(QRectF band, bool click);
	void selectOutline(const QPolygonF &outline);
	void gradient(QPointF from, QPointF to);
	[[nodiscard]] bool hitsOutline(
		QGraphicsItem *item,
		const QPolygonF &outline) const;
	void setTargets(const std::vector<QGraphicsItem*> &items);
	void apply(const QTransform &group);
	void commit();
	void refresh();
	void paintGrid(QPainter *p);
	void paintSymmetry(QPainter *p);
	void paintPerspective(QPainter *p, double scale);
	[[nodiscard]] int vanishingPointAt(QPointF point) const;
	void paintFrame(QPainter *p, double scale);

	[[nodiscard]] double viewScale() const;
	[[nodiscard]] QPolygonF frame() const;
	[[nodiscard]] QPointF rotateKnob(double scale) const;
	[[nodiscard]] Drag hitTest(QPointF point) const;
	[[nodiscard]] bool hits(QGraphicsItem *item, QRectF area) const;

	const not_null<QGraphicsScene*> _scene;
	const Hooks _hooks;
	QColor _color = Qt::black;

	std::vector<Target> _targets;
	QRectF _frameRect; // at the selection, in scene coordinates
	QTransform _frameTransform; // what the frame went through since
	QTransform _pressFrameTransform;
	QTransform _group; // the current drag

	Drag _drag = Drag::None;
	QPointF _pressPoint;
	QPointF _point;
	QPolygonF _outline;
	int _vanish = -1;
	rpl::lifetime _lifetime;

};

} // namespace Xogram::EditorExt
