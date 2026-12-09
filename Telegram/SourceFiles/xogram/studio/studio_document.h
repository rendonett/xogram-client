// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

#include <unordered_map>

namespace Xogram::Studio {

enum class Blend {
	Normal,
	Multiply,
	Screen,
	Overlay,
	Darken,
	Lighten,
	ColorDodge,
	ColorBurn,
	HardLight,
	SoftLight,
	Difference,
	Exclusion,
	Add,
};
inline constexpr auto kBlendCount = 13;
[[nodiscard]] QString BlendName(Blend blend);
[[nodiscard]] QPainter::CompositionMode BlendMode(Blend blend);

// A text layer: the pixels are drawn from this, so it stays editable.
struct TextSpec {
	QString text;
	QString family;
	double size = 48.;
	bool bold = false;
	bool italic = false;
	QColor color = QColor(24, 24, 28);
	int align = 0; // 0 left, 1 center, 2 right
	QTransform transform; // the top left of the text is at 0, 0

	friend inline bool operator==(
		const TextSpec &,
		const TextSpec &) = default;
};
[[nodiscard]] QFont TextFont(const TextSpec &spec);
[[nodiscard]] QRectF TextLocalRect(const TextSpec &spec);
[[nodiscard]] QRectF TextBounds(const TextSpec &spec); // in the picture
[[nodiscard]] QImage RenderText(const TextSpec &spec, QSize size);

// A shape layer: a line, rectangle, ellipse, rounded rect, polygon, star or arrow kept as geometry.
struct ShapeSpec {
	enum class Kind {
		Line,
		Rectangle,
		Ellipse,
		RoundedRect,
		Polygon,
		Star,
		Arrow,
	};
	Kind kind = Kind::Rectangle;
	QPointF from; // a line/arrow goes from-to, the others fill the box
	QPointF to;
	QColor color = QColor(24, 24, 28);
	double width = 6.;
	bool fill = false;
	double cornerRadius = 16.; // RoundedRect corner radius
	int sides = 5; // Polygon sides / Star points (3..24)
	double innerRatio = 0.45; // Star inner radius ratio
	QTransform transform; // the geometry is moved, the stroke stays even

	friend inline bool operator==(
		const ShapeSpec &,
		const ShapeSpec &) = default;
};
[[nodiscard]] QPainterPath ShapePath(const ShapeSpec &spec); // transformed
[[nodiscard]] QImage RenderShape(const ShapeSpec &spec, QSize size);
[[nodiscard]] bool ShapeHit(const ShapeSpec &spec, QPointF point);

// Non-destructive live layer styles composited dynamically without rasterizing text/shapes.
struct LayerStyle {
	enum class StrokePosition {
		Outside,
		Center,
		Inside,
	};
	bool strokeEnabled = false;
	int strokeWidth = 6;
	QColor strokeColor = QColor(255, 255, 255);
	StrokePosition strokePosition = StrokePosition::Outside;

	bool dropShadowEnabled = false;
	QColor dropShadowColor = QColor(0, 0, 0);
	int dropShadowOffsetX = 0;
	int dropShadowOffsetY = 6;
	int dropShadowBlur = 10;
	double dropShadowOpacity = 0.55;

	bool outerGlowEnabled = false;
	QColor outerGlowColor = QColor(0x3b, 0x9e, 0xff);
	int outerGlowRadius = 12;
	double outerGlowOpacity = 0.75;

	bool colorOverlayEnabled = false;
	QColor colorOverlayColor = QColor(0x2b, 0x82, 0xf6);
	double colorOverlayOpacity = 0.5;

	[[nodiscard]] bool active() const {
		return (strokeEnabled && strokeWidth > 0)
			|| (dropShadowEnabled && dropShadowOpacity > 0.)
			|| (outerGlowEnabled && outerGlowRadius > 0 && outerGlowOpacity > 0.)
			|| (colorOverlayEnabled && colorOverlayOpacity > 0.);
	}

	friend inline bool operator==(
		const LayerStyle &,
		const LayerStyle &) = default;
};
[[nodiscard]] int LayerStylePadding(const LayerStyle &style);
[[nodiscard]] QImage RenderLayerStyle(
	const QImage &source,
	const LayerStyle &style);

// What keeps a layer editable; empty for plain pixels.
struct VectorState {
	std::optional<TextSpec> text;
	std::optional<ShapeSpec> shape;

	[[nodiscard]] bool empty() const {
		return !text && !shape;
	}
	friend inline bool operator==(
		const VectorState &,
		const VectorState &) = default;
};

struct Layer {
	int id = 0;
	QString name;
	QImage image; // ARGB32 premultiplied, the size of the document
	double opacity = 1.;
	Blend blend = Blend::Normal;
	bool visible = true;
	bool locked = false;
	bool alphaLocked = false; // paint only where there is paint
	QImage mask; // gray, white shows the layer; null if there is none
	bool maskEnabled = true;
	bool maskLinked = true; // moves and transforms with the layer
	std::optional<TextSpec> text; // painting on it makes it pixels
	std::optional<ShapeSpec> shape; // the same
	LayerStyle style; // non-destructive live fx

	[[nodiscard]] VectorState vector() const {
		return { text, shape };
	}
};

// The pixels a tool changes: of a layer or of its mask.
struct PixelsTarget {
	PixelsTarget(int layerId, bool mask = false)
	: layerId(layerId)
	, mask(mask) {
	}
	int layerId = 0;
	bool mask = false;
};

// What is being drawn and not committed yet, shown over the active layer.
struct Overlay {
	const QImage *stroke = nullptr; // document sized
	QPainter::CompositionMode mode = QPainter::CompositionMode_SourceOver;
	double opacity = 1.;
	std::vector<QTransform> copies; // symmetry
	const QImage *floating = nullptr; // moved pixels
	QPoint floatingAt;
	bool hideActive = false; // the floating copy is the whole layer
	const QImage *cutout = nullptr; // where the floating pixels came from
	const QImage *replacement = nullptr; // the active layer, adjusted
	std::optional<QTransform> floatingTransform; // instead of floatingAt
	const QImage *maskFloating = nullptr; // the linked mask moves along
	QPoint maskShift; // where maskFloating is, from the floating pixels
	QColor maskFill = QColor(255, 255, 255); // the mask where nothing came
};

struct PixelsChange {
	PixelsTarget target;
	QRect rect;
	QImage before;
};

// Frame by frame: every layer is a frame, the first one may stay under
// all of them as the background.
struct Animation {
	bool on = false;
	int fps = 12;
	bool onion = true; // the neighbours show through, tinted
	bool background = true;

	friend inline bool operator==(
		const Animation &,
		const Animation &) = default;
};

class Document final {
public:
	Document(QSize size, QColor background);
	explicit Document(QImage image);

	[[nodiscard]] QSize size() const {
		return _size;
	}
	[[nodiscard]] QRect rect() const {
		return QRect(QPoint(), _size);
	}
	[[nodiscard]] std::vector<Layer> &layers() {
		return _layers;
	}
	[[nodiscard]] const std::vector<Layer> &layers() const {
		return _layers;
	}
	[[nodiscard]] int activeIndex() const {
		return _active;
	}
	[[nodiscard]] Layer *active();
	void setActive(int index);
	[[nodiscard]] PixelsTarget activeTarget() const;
	[[nodiscard]] QImage *pixels(PixelsTarget target);
	[[nodiscard]] QImage *activePixels();

	// Masks of the active layer, all undoable but the editing switch.
	[[nodiscard]] bool editingMask() const;
	void setEditingMask(bool editing);
	void addMask(bool fromSelection);
	void removeMask(bool apply);
	[[nodiscard]] int indexOf(int id) const;

	// Layers, all undoable.
	int addLayer(const QString &name, QImage image = QImage());
	void duplicateLayer();
	void removeLayer();
	void moveLayer(int delta);
	void mergeDown();
	void setLayerProperty(
		int index,
		const QString &what,
		Fn<void(Layer&)> change);
	// Live non-destructive preview update (does not push undo until committed).
	void setLayerStylePreview(int layerId, const LayerStyle &style);
	// Live whole-sticker post-FX (outline / drop shadow) used in 512x512 sticker mode.
	[[nodiscard]] const LayerStyle &stickerStyle() const {
		return _stickerStyle;
	}
	void setStickerStyle(const LayerStyle &style);
	[[nodiscard]] int activeStylePadding() const;
	void clearLayer();
	void flattenImage();
	// Every layer at once: flips, turns, canvas and image size.
	void transformImage(
		const QString &what,
		QSize size,
		Fn<QImage(const QImage &layer)> transform);
	[[nodiscard]] static QImage OraPicture(const QString &path);
	[[nodiscard]] QString nextLayerName() const;

	// The selection limits painting; empty means everything.
	[[nodiscard]] const QPainterPath &selection() const {
		return _selection;
	}
	void setSelection(QPainterPath path, const QString &what);
	// How much each pixel is selected, smooth on the edge (Grayscale8).
	[[nodiscard]] const QImage &selectionCoverage() const;

	// Several pixel changes as one step.
	void pushPixels(
		std::vector<PixelsChange> changes,
		const QString &what,
		std::optional<QPainterPath> selection = std::nullopt);

	// Text layers. `extra` are pixel changes done with it, as one step;
	// the same `what` right after the same change of the layer merges.
	int addTextLayer(TextSpec spec);
	int addShapeLayer(ShapeSpec spec);
	void setText(
		int layerId,
		TextSpec spec,
		const QString &what,
		std::vector<PixelsChange> extra = {});
	void setShape(
		int layerId,
		ShapeSpec spec,
		const QString &what,
		std::vector<PixelsChange> extra = {});
	void setVector(
		int layerId,
		VectorState state,
		const QString &what,
		std::vector<PixelsChange> extra = {});
	[[nodiscard]] int textLayerAt(QPointF point) const; // id or 0
	[[nodiscard]] int shapeLayerAt(QPointF point) const; // id or 0
	// Pixels of a layer changed in `rect`: `before` is what was there.
	void pushPixels(
		PixelsTarget target,
		QRect rect,
		QImage before,
		const QString &what,
		std::optional<QPainterPath> selection = std::nullopt);

	// Paints `rect` of the picture into `target` (document sized, cleared).
	void composite(QImage &target, QRect rect, const Overlay *overlay) const;

	[[nodiscard]] const Animation &animation() const {
		return _animation;
	}
	void setAnimation(Animation value);
	void setShownFrame(std::optional<int> layerIndex); // while playing
	[[nodiscard]] std::optional<int> shownFrame() const {
		return _shownFrame;
	}
	[[nodiscard]] std::vector<int> frames() const; // layer indices
	[[nodiscard]] QImage frameImage(int layerIndex) const; // flattened
	[[nodiscard]] QImage flatten() const;
	[[nodiscard]] QImage thumbnail(
		int layerIndex,
		QSize size,
		bool mask = false) const;

	// History.
	[[nodiscard]] bool canUndo() const;
	[[nodiscard]] bool canRedo() const;
	void undo();
	void redo();
	[[nodiscard]] QStringList historyNames() const;
	[[nodiscard]] int historyPosition() const;
	void goToHistory(int position);
	[[nodiscard]] bool modified() const;
	void markSaved();

	// Repaint `rect` (empty: everything) / the layers list changed.
	[[nodiscard]] rpl::producer<QRect> repaints() const;
	[[nodiscard]] rpl::producer<> layersChanged() const;
	[[nodiscard]] rpl::producer<> historyMoves() const; // undo, redo
	void repaint(QRect rect = QRect());

	// OpenRaster: layers, blend modes, opacity; Krita and GIMP open it.
	[[nodiscard]] bool saveOra(const QString &path) const;
	[[nodiscard]] static std::unique_ptr<Document> LoadOra(const QString &path);
	// Krita and Photoshop files, through studio_import.
	[[nodiscard]] static std::unique_ptr<Document> Import(
		const QString &path,
		QString *error = nullptr);

private:
	struct Step {
		QString name;
		Fn<void()> undo;
		Fn<void()> redo;
		qint64 bytes = 0;
	};

	struct StyledCache {
		QImage rendered;
		LayerStyle style;
		qint64 imageKey = 0;
		qint64 maskKey = 0;
		bool maskEnabled = true;
	};

	void push(Step step);
	void invalidateStyleCache(int layerId = 0) const;
	[[nodiscard]] const QImage &styledLayerImage(const Layer &layer) const;
	void compositeFrame(
		QImage &target,
		QRect rect,
		const Overlay *overlay,
		std::optional<int> frame,
		bool onion) const;
	void applyVector(int layerId, const VectorState &state);
	int addVectorLayer(QString name, VectorState state, const QString &what);
	void structureChanged();
	[[nodiscard]] Layer makeLayer(const QString &name, QImage image);

	QSize _size;
	std::vector<Layer> _layers;
	int _active = 0;
	int _nextId = 1;
	bool _editMask = false;
	int _lastVectorLayer = 0;
	Animation _animation;
	std::optional<int> _shownFrame;
	QPainterPath _selection;
	mutable QImage _coverage;
	mutable QPainterPath _coverageOf;
	LayerStyle _stickerStyle;
	mutable std::unordered_map<int, StyledCache> _styleCache;
	mutable QImage _preStickerBuffer;

	std::vector<Step> _steps;
	int _position = 0; // steps before it are done
	int _savedPosition = 0;

	rpl::event_stream<QRect> _repaints;
	rpl::event_stream<> _layersChanged;
	rpl::event_stream<> _historyMoves;

};

} // namespace Xogram::Studio
