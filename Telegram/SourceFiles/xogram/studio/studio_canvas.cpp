// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/studio/studio_canvas.h"

#include "ui/painter.h"
#include "xogram/studio/studio_select.h"
#include "styles/style_basic.h"

#include <QtGui/QNativeGestureEvent>
#include <QtGui/QPointingDevice>
#include <QtGui/QTabletEvent>
#include <QtGui/QWheelEvent>

namespace Xogram::Studio {
namespace {

constexpr auto kMinZoom = 0.02;
constexpr auto kMaxZoom = 64.;

[[nodiscard]] QImage Blank(QSize size) {
	auto result = QImage(size, QImage::Format_ARGB32_Premultiplied);
	result.fill(Qt::transparent);
	return result;
}

[[nodiscard]] EditorExt::BrushPreset RoundPen() {
	auto result = EditorExt::BrushPreset();
	result.id = u"round"_q;
	result.name = u"Round"_q;
	result.hardness = 1.;
	result.spacing = 0.04;
	result.pressureSize = 1.;
	return result;
}

[[nodiscard]] double Length(QPointF p) {
	return std::hypot(p.x(), p.y());
}

[[nodiscard]] double AngleOf(QPointF p) {
	return std::atan2(p.y(), p.x()) * 180. / M_PI;
}

[[nodiscard]] QColor MaskColor(QColor color) {
	const auto gray = qGray(color.rgb());
	return QColor(gray, gray, gray, color.alpha());
}

// The part of a linked mask that goes with the moved pixels.
[[nodiscard]] QImage TakeMask(
		const QImage &mask,
		QRect bounds,
		const QImage *cutout) {
	auto result = mask.copy(bounds);
	if (cutout) {
		auto p = QPainter(&result);
		p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
		p.drawImage(-bounds.topLeft(), *cutout);
	}
	return result;
}

// Where the pixels were the mask shows (white), then it gets them back.
void ClearMaskUnder(
		QPainter &p,
		QRect all,
		const QImage *cutout,
		QColor fill = QColor(255, 255, 255)) {
	if (cutout) {
		p.drawImage(0, 0, *cutout);
	} else {
		p.fillRect(all, fill);
	}
}

// A moved mask goes on as its edges were: no seam where it ends.
[[nodiscard]] QImage ShiftClamped(const QImage &mask, QPoint offset) {
	auto result = QImage(mask.size(), QImage::Format_ARGB32_Premultiplied);
	const auto w = mask.width();
	const auto h = mask.height();
	for (auto y = 0; y != h; ++y) {
		const auto from = reinterpret_cast<const uint32*>(
			mask.constScanLine(std::clamp(y - offset.y(), 0, h - 1)));
		auto to = reinterpret_cast<uint32*>(result.scanLine(y));
		for (auto x = 0; x != w; ++x) {
			to[x] = from[std::clamp(x - offset.x(), 0, w - 1)];
		}
	}
	return result;
}

[[nodiscard]] QImage PadReplicated(const QImage &mask, int pad) {
	const auto w = mask.width();
	const auto h = mask.height();
	auto result = QImage(
		w + pad * 2,
		h + pad * 2,
		QImage::Format_ARGB32_Premultiplied);
	for (auto y = 0; y != result.height(); ++y) {
		const auto from = reinterpret_cast<const uint32*>(
			mask.constScanLine(std::clamp(y - pad, 0, h - 1)));
		auto to = reinterpret_cast<uint32*>(result.scanLine(y));
		for (auto x = 0; x != result.width(); ++x) {
			to[x] = from[std::clamp(x - pad, 0, w - 1)];
		}
	}
	return result;
}

[[nodiscard]] QColor BorderAverage(const QImage &mask) {
	auto sum = 0.;
	auto count = 0;
	const auto add = [&](int x, int y) {
		sum += qGreen(mask.pixel(x, y));
		++count;
	};
	for (auto x = 0; x < mask.width(); x += 4) {
		add(x, 0);
		add(x, mask.height() - 1);
	}
	for (auto y = 0; y < mask.height(); y += 4) {
		add(0, y);
		add(mask.width() - 1, y);
	}
	const auto gray = count ? int(std::round(sum / count)) : 255;
	return QColor(gray, gray, gray);
}

[[nodiscard]] VectorState Transformed(VectorState state, const QTransform &by) {
	if (state.text) {
		state.text->transform *= by;
	}
	if (state.shape) {
		state.shape->transform *= by;
	}
	return state;
}

[[nodiscard]] QImage SelectionMask(const QPainterPath &path, QSize size) {
	auto result = Blank(size);
	auto p = QPainter(&result);
	p.setRenderHint(QPainter::Antialiasing);
	p.fillPath(path, Qt::white);
	return result;
}

} // namespace

Canvas::Canvas(QWidget *parent, not_null<ToolSettings*> settings)
: RpWidget(parent)
, _settings(settings)
, _antsTimer([=] {
	_ants = (_ants + 1) % 8;
	update();
}) {
	setMouseTracking(true);
	setFocusPolicy(Qt::StrongFocus);
	setAttribute(Qt::WA_TabletTracking);
	setAttribute(Qt::WA_OpaquePaintEvent);
	ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());
	EditorExt::StrokeChanges() | rpl::on_next([=] { update(); }, lifetime());
	updateCursor();
}

void Canvas::setDocument(Document *document) {
	_documentLifetime.destroy();
	_document = document;
	_overlayOn = false;
	_gesture = Gesture::None;
	_transform = Transforming();
	_crop = CropState();
	_cloneHasSource = false;
	if (!document) {
		update();
		return;
	}
	_composite = Blank(document->size());
	_dirty = document->rect();
	_fitPending = true;
	document->repaints() | rpl::on_next([=](QRect rect) {
		if (rect.isEmpty()) {
			_dirty = _document->rect();
			update();
		} else {
			markDirty(rect);
		}
		const auto &selection = _document->selection();
		if (selection.isEmpty() || selection.elementCount() > 40000) {
			_antsTimer.cancel(); // a noisy wand outline: still, not crawling
		} else if (!_antsTimer.isActive()) {
			_antsTimer.callEach(120);
		}
	}, _documentLifetime);
	document->historyMoves() | rpl::on_next([=] {
		if (_transform.on) {
			cancelTransform();
		}
		if (_crop.on) {
			beginCrop();
		}
	}, _documentLifetime);
	document->layersChanged() | rpl::on_next([=] {
		const auto layer = _document->active();
		if (_transform.on
			&& (!layer
				|| layer->id != _transform.layerId
				|| _document->activeTarget().mask != _transform.mask)) {
			commitTransform();
		}
	}, _documentLifetime);
	update();
}

QTransform Canvas::view() const {
	auto result = QTransform();
	result.translate(width() / 2., height() / 2.);
	result.rotate(_angle);
	if (_mirror) {
		result.scale(-1., 1.);
	}
	result.scale(_zoom, _zoom);
	result.translate(-_center.x(), -_center.y());
	return result;
}

QPointF Canvas::toDocument(QPointF widget) const {
	return view().inverted().map(widget);
}

void Canvas::fit() {
	if (!_document || width() <= 0 || height() <= 0) {
		_fitPending = true;
		return;
	}
	_fitPending = false;
	const auto size = QSizeF(_document->size());
	const auto margin = Px(32) * 2.;
	const auto radians = _angle * M_PI / 180.;
	const auto c = std::abs(std::cos(radians));
	const auto s = std::abs(std::sin(radians));
	const auto w = size.width() * c + size.height() * s;
	const auto h = size.width() * s + size.height() * c;
	_zoom = std::clamp(
		std::min((width() - margin) / w, (height() - margin) / h),
		kMinZoom,
		8.);
	_center = QPointF(size.width() / 2., size.height() / 2.);
	_viewChanges.fire({});
	update();
}

void Canvas::zoomTo(double zoom, std::optional<QPointF> around) {
	const auto point = around.value_or(QPointF(width() / 2., height() / 2.));
	const auto before = toDocument(point);
	_zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
	const auto after = toDocument(point);
	_center += before - after;
	_viewChanges.fire({});
	update();
}

void Canvas::zoomBy(double factor, std::optional<QPointF> around) {
	zoomTo(_zoom * factor, around);
}

void Canvas::rotateTo(double angle) {
	angle = std::fmod(angle, 360.);
	if (angle > 180.) {
		angle -= 360.;
	} else if (angle <= -180.) {
		angle += 360.;
	}
	_angle = (std::abs(angle) < 0.01) ? 0. : angle;
	_viewChanges.fire({});
	update();
}

void Canvas::setMirror(bool mirror) {
	_mirror = mirror;
	_viewChanges.fire({});
	update();
}

void Canvas::setView(QPointF center, double zoom, double angle, bool mirror) {
	_fitPending = false;
	_center = center;
	_zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
	_angle = angle;
	_mirror = mirror;
	_viewChanges.fire({});
	update();
}

void Canvas::setStickerMode(bool on) {
	if (_stickerMode != on) {
		_stickerMode = on;
		update();
	}
}

void Canvas::setStickerEstimatedBytes(qint64 bytes) {
	if (_stickerEstimatedBytes != bytes) {
		_stickerEstimatedBytes = bytes;
		update();
	}
}

void Canvas::setHeldTool(std::optional<Tool> tool) {
	if (_held != tool) {
		_held = tool;
		updateCursor();
		update();
	}
}

void Canvas::setRotateHeld(bool held) {
	_rotateHeld = held;
	if (held) {
		setCursor(Qt::SizeAllCursor);
	} else {
		updateCursor();
	}
}

void Canvas::toolChanged() {
	if (_settings->tool == Tool::Transform) {
		if (!_transform.on) {
			beginTransform();
		}
	} else if (_transform.on) {
		commitTransform();
	}
	if (_settings->tool == Tool::Crop) {
		if (!_crop.on) {
			beginCrop();
		}
	} else if (_crop.on) {
		cancelCrop();
	}
	updateCursor();
	update();
}

void Canvas::setPreview(std::optional<QImage> image) {
	if (_gesture != Gesture::None && _gesture != Gesture::Pan
		&& _gesture != Gesture::Zoom && _gesture != Gesture::Rotate) {
		return; // painting: the preview comes back after the stroke
	}
	if (image) {
		_preview = std::move(*image);
		_overlay = Overlay{ .replacement = &_preview };
		_overlayOn = true;
	} else if (_overlayOn && _overlay.replacement) {
		_preview = QImage();
		_overlay = Overlay();
		_overlayOn = false;
	} else {
		return;
	}
	if (_document) {
		_dirty = _document->rect();
	}
	update();
}

void Canvas::cancelGesture() {
	if (_transform.on) {
		cancelTransform();
		return;
	}
	if (_crop.on) {
		cancelCrop();
		if (_settings->tool == Tool::Crop) {
			beginCrop();
		}
		return;
	}
	if (_gesture == Gesture::Paint) {
		_renderer.end();
		_strokePainter.reset();
		if (!_stroke.isNull()) {
			_stroke.fill(Qt::transparent);
		}
		_strokeBounds = QRect();
	}
	_gesture = Gesture::None;
	_overlayOn = false;
	if (_document) {
		_dirty = _document->rect();
	}
	update();
}

rpl::producer<> Canvas::viewChanges() const {
	return _viewChanges.events();
}

rpl::producer<QPoint> Canvas::cursorMoves() const {
	return _cursorMoves.events();
}

rpl::producer<QColor> Canvas::colorPicked() const {
	return _colorPicked.events();
}

rpl::producer<QPoint> Canvas::textRequests() const {
	return _textRequests.events();
}

Tool Canvas::currentTool() const {
	return _held.value_or(_settings->tool);
}

void Canvas::updateCursor() {
	switch (currentTool()) {
	case Tool::Hand:
		setCursor((_gesture == Gesture::Pan)
			? Qt::ClosedHandCursor
			: Qt::OpenHandCursor);
		break;
	case Tool::Move: setCursor(Qt::SizeAllCursor); break;
	case Tool::Transform:
		if (!_transform.on) {
			setCursor(Qt::ArrowCursor);
		}
		break;
	case Tool::Crop:
		if (!_crop.on) {
			setCursor(Qt::CrossCursor);
		}
		break;
	case Tool::Zoom: setCursor(Qt::SizeHorCursor); break;
	case Tool::Text: setCursor(Qt::IBeamCursor); break;
	default: setCursor(Qt::CrossCursor); break;
	}
}

double Canvas::activeBrushRadius(Tool tool) const {
	switch (tool) {
	case Tool::Brush: return _settings->brushSize * 0.5;
	case Tool::Eraser: return _settings->eraserSize * 0.5;
	case Tool::CloneStamp: return _settings->cloneSize * 0.5;
	case Tool::DodgeBurn: return _settings->dodgeSize * 0.5;
	default: return 0.;
	}
}

void Canvas::markDirty(QRect rect) {
	if (!_document) {
		return;
	}
	const auto pad = 2 + _document->activeStylePadding();
	rect = rect.adjusted(-pad, -pad, pad, pad).intersected(_document->rect());
	if (rect.isEmpty()) {
		return;
	}
	_dirty = _dirty.isEmpty() ? rect : _dirty.united(rect);
	update(view().mapRect(QRectF(rect)).toAlignedRect().adjusted(-2, -2, 2, 2));
}

void Canvas::resizeEvent(QResizeEvent *e) {
	if (_fitPending) {
		fit();
	}
}

void Canvas::paintChecker(QPainter &p, const QPolygonF &area) {
	static auto tile = QPixmap();
	static auto cachedLight = QColor();
	const auto &theme = CurrentTheme();
	const auto size = Px(8);
	// Pro studio subtle neutral transparency grid (PhotoCraft / Photoshop style)
	const auto light = theme.dark ? QColor(0x2a, 0x2b, 0x31) : QColor(0xf6, 0xf6, 0xf8);
	const auto dark = theme.dark ? QColor(0x21, 0x22, 0x27) : QColor(0xe2, 0xe3, 0xe8);
	if (tile.width() != size * 2 || tile.isNull() || cachedLight != light) {
		tile = QPixmap(size * 2, size * 2);
		tile.fill(light);
		auto q = QPainter(&tile);
		q.fillRect(0, 0, size, size, dark);
		q.fillRect(size, size, size, size, dark);
		cachedLight = light;
	}
	p.save();
	p.setPen(Qt::NoPen);
	p.setBrush(QBrush(tile));
	p.drawPolygon(area);
	p.restore();
}

void Canvas::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto &theme = CurrentTheme();
	p.fillRect(e->rect(), theme.canvas);
	if (!_document) {
		return;
	}
	if (_fitPending) {
		fit();
	}
	if (_composite.size() != _document->size()) {
		_composite = Blank(_document->size());
		_dirty = _document->rect();
	}
	if (!_dirty.isEmpty()) {
		_document->composite(_composite, _dirty, _overlayOn ? &_overlay : nullptr);
		_mipDirty = _mipDirty.united(_dirty);
		_dirty = QRect();
	}
	// Far away the picture is shown from a copy shrunk smoothly beforehand:
	// the painter alone skips pixels and thin lines fall apart.
	const auto level = (_zoom < 0.5)
		? std::min(int(std::floor(std::log2(1. / _zoom))), 5)
		: 0;
	if (level > 0) {
		const auto factor = 1 << level;
		const auto docSize = _document->size();
		const auto mipSize = QSize(
			(docSize.width() + factor - 1) / factor,
			(docSize.height() + factor - 1) / factor);
		if (_mipLevel != level || _mip.size() != mipSize) {
			_mip = QImage(mipSize, QImage::Format_ARGB32_Premultiplied);
			_mip.fill(Qt::transparent);
			_mipLevel = level;
			_mipDirty = _document->rect();
		}
		if (!_mipDirty.isEmpty()) {
			const auto from = QPoint(
				(_mipDirty.left() / factor) * factor,
				(_mipDirty.top() / factor) * factor);
			const auto till = QPoint(
				std::min((_mipDirty.right() / factor + 1) * factor, docSize.width()),
				std::min((_mipDirty.bottom() / factor + 1) * factor, docSize.height()));
			const auto source = QRect(from, QSize(till.x() - from.x(), till.y() - from.y()));
			const auto target = QSize(
				(source.width() + factor - 1) / factor,
				(source.height() + factor - 1) / factor);
			auto piece = _composite.copy(source).scaled(
				target,
				Qt::IgnoreAspectRatio,
				Qt::SmoothTransformation);
			auto q = QPainter(&_mip);
			q.setCompositionMode(QPainter::CompositionMode_Source);
			q.drawImage(QPoint(from.x() / factor, from.y() / factor), piece);
			_mipDirty = QRect();
		}
	} else {
		_mipLevel = 0;
		_mipDirty = QRect();
	}
	const auto transform = view();
	const auto area = transform.map(QPolygonF(QRectF(_document->rect())));
	// Soft ambient studio shadow + crisp artboard border (Photoshop / Affinity style)
	{
		auto hq = PainterHighQualityEnabler(p);
		p.setBrush(Qt::NoBrush);
		for (auto i = 1; i <= 6; ++i) {
			p.setPen(QPen(QColor(0, 0, 0, theme.dark ? (42 - i * 6) : (24 - i * 3)), 2.5));
			p.drawPolygon(area.translated(0, i * 1.6));
		}
	}
	paintChecker(p, area);
	p.save();
	p.setTransform(transform);
	p.setRenderHint(
		QPainter::SmoothPixmapTransform,
		(_zoom < 2.5) || (_angle != 0.));
	const auto visible = transform.inverted().mapRect(QRectF(e->rect()))
		.toAlignedRect()
		.adjusted(-1, -1, 1, 1)
		.intersected(_document->rect());
	if (!visible.isEmpty() && _mipLevel > 0) {
		const auto factor = 1 << _mipLevel;
		p.scale(factor, factor);
		const auto part = QRect(
			QPoint(visible.left() / factor, visible.top() / factor),
			QPoint(
				visible.right() / factor + 1,
				visible.bottom() / factor + 1)).intersected(_mip.rect());
		p.drawImage(part.topLeft(), _mip, part);
	} else if (!visible.isEmpty()) {
		p.drawImage(visible.topLeft(), _composite, visible);
	}
	// Subtle pixel grid when zoomed >= 800% (pro sprite & sticker precision)
	if (_zoom >= 8.0 && !visible.isEmpty()) {
		p.setRenderHint(QPainter::Antialiasing, false);
		p.setPen(QPen(QColor(255, 255, 255, 24), 0.0));
		for (int gx = visible.left(); gx <= visible.right() + 1; ++gx) {
			p.drawLine(gx, visible.top(), gx, visible.bottom() + 1);
		}
		for (int gy = visible.top(); gy <= visible.bottom() + 1; ++gy) {
			p.drawLine(visible.left(), gy, visible.right() + 1, gy);
		}
	}
	p.restore();
	{
		auto hq = PainterHighQualityEnabler(p);
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(theme.dark ? QColor(255, 255, 255, 36) : QColor(0, 0, 0, 38), 1.0));
		p.drawPolygon(area);
	}
	paintOverlays(p);
}

void Canvas::paintOverlays(QPainter &p) {
	auto hq = PainterHighQualityEnabler(p);
	const auto transform = view();
	const auto &theme = CurrentTheme();
	const auto rect = QRectF(_document->rect());

	// Symmetry axes, Rule-of-Thirds composition grid, and perspective guides.
	const auto &stroke = EditorExt::CurrentStroke();
	const auto &grid = EditorExt::CurrentGrid();
	p.save();
	p.setClipRect(transform.mapRect(rect).toAlignedRect());
	if (grid.thirds) {
		auto gpen = QPen(QColor(255, 255, 255, 115), 1.0);
		gpen.setStyle(Qt::DashLine);
		p.setPen(gpen);
		for (int i = 1; i <= 2; ++i) {
			const double x = rect.left() + rect.width() * (i / 3.0);
			const double y = rect.top() + rect.height() * (i / 3.0);
			p.drawLine(transform.map(QPointF(x, rect.top())), transform.map(QPointF(x, rect.bottom())));
			p.drawLine(transform.map(QPointF(rect.left(), y)), transform.map(QPointF(rect.right(), y)));
		}
	}
	if (stroke.symmetry != EditorExt::StrokeSettings::Symmetry::Off) {
		auto pen = QPen(QColor(0xb0, 0x6a, 0xff, 160), 1.);
		pen.setStyle(Qt::DashDotLine);
		p.setPen(pen);
		const auto c = rect.center();
		const auto radius = std::hypot(rect.width(), rect.height());
		using Symmetry = EditorExt::StrokeSettings::Symmetry;
		auto angles = std::vector<double>();
		if (stroke.symmetry == Symmetry::Vertical) {
			angles = { 90. };
		} else if (stroke.symmetry == Symmetry::Horizontal) {
			angles = { 0. };
		} else if (stroke.symmetry == Symmetry::Quad) {
			angles = { 0., 90. };
		} else {
			const auto rays = std::clamp(stroke.rays, 2, 24)
				* ((stroke.symmetry == Symmetry::Kaleido) ? 2 : 1);
			for (auto i = 0; i != rays; ++i) {
				angles.push_back(-90. + 360. * i / rays);
			}
		}
		const auto full = stroke.symmetry == Symmetry::Vertical
			|| stroke.symmetry == Symmetry::Horizontal
			|| stroke.symmetry == Symmetry::Quad;
		for (const auto angle : angles) {
			const auto d = QPointF(
				std::cos(angle * M_PI / 180.),
				std::sin(angle * M_PI / 180.)) * radius;
			p.drawLine(QLineF(
				transform.map(full ? (c - d) : c),
				transform.map(c + d)));
		}
	}
	const auto points = EditorExt::VanishingPoints(rect);
	if (!points.empty()) {
		auto pen = QPen(QColor(0x2e, 0xb8, 0x8a, 110), 1.);
		p.setPen(pen);
		const auto radius = std::hypot(rect.width(), rect.height()) * 6.;
		for (const auto &point : points) {
			for (auto angle = 0.; angle < 360.; angle += 7.5) {
				const auto r = angle * M_PI / 180.;
				p.drawLine(QLineF(
					transform.map(point),
					transform.map(point + QPointF(std::cos(r), std::sin(r)) * radius)));
			}
		}
	}
	p.restore();

	// The selection: marching ants.
	const auto &selection = _document->selection();
	const auto ants = [&](const QPainterPath &path) {
		const auto mapped = transform.map(path);
		auto white = QPen(QColor(255, 255, 255), 1.);
		p.setPen(white);
		p.setBrush(Qt::NoBrush);
		p.drawPath(mapped);
		auto black = QPen(QColor(0, 0, 0), 1.);
		black.setDashPattern({ 4., 4. });
		black.setDashOffset(_ants);
		p.setPen(black);
		p.drawPath(mapped);
	};
	if (!selection.isEmpty()
		&& _gesture != Gesture::Move
		&& !_transform.on) {
		ants(selection);
	}
	const auto tool = currentTool();
	if (_gesture == Gesture::SelectBox) {
		auto path = QPainterPath();
		const auto box = QRectF(_pressDoc, _cursorDoc).normalized();
		if (tool == Tool::SelectEllipse) {
			path.addEllipse(box);
		} else {
			path.addRect(box);
		}
		ants(path);
	} else if (_gesture == Gesture::SelectLasso) {
		auto path = _lasso;
		path.lineTo(_cursorDoc);
		ants(path);
	} else if (_gesture == Gesture::Shape) {
		const auto spec = shapeSpec(_pressDoc, _cursorDoc, _modifiers);
		const auto path = ShapePath(spec);
		p.save();
		p.setTransform(transform);
		if (spec.fill && spec.kind != ShapeSpec::Kind::Line) {
			p.setPen(Qt::NoPen);
			p.setBrush(_settings->primary);
		} else {
			auto pen = QPen(_settings->primary, _settings->shapeWidth);
			pen.setCapStyle(Qt::RoundCap);
			pen.setJoinStyle(Qt::RoundJoin);
			p.setPen(pen);
			p.setBrush(Qt::NoBrush);
		}
		p.drawPath(path);
		p.restore();
	} else if (_gesture == Gesture::Gradient) {
		const auto a = transform.map(_pressDoc);
		const auto b = transform.map(_cursorDoc);
		p.setPen(QPen(QColor(255, 255, 255), 3.));
		p.drawLine(a, b);
		p.setPen(QPen(theme.accent, 1.5));
		p.drawLine(a, b);
		p.setBrush(QColor(255, 255, 255));
		p.drawEllipse(a, 4., 4.);
		p.drawEllipse(b, 4., 4.);
	}

	if (_stickerMode) {
		paintStickerGuides(p);
	}

	if (_transform.on) {
		paintTransform(p);
	}

	if (_crop.on) {
		paintCrop(p);
	}

	// Clone Stamp source reticle.
	if (tool == Tool::CloneStamp && _cloneHasSource) {
		const auto srcDoc = (_gesture == Gesture::CloneStamp)
			? (_cursorDoc + _cloneOffset)
			: _cloneSource;
		const auto sc = transform.map(srcDoc);
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(QColor(0, 0, 0, 180), 2.5));
		p.drawEllipse(sc, 7., 7.);
		p.drawLine(sc - QPointF(10., 0.), sc + QPointF(10., 0.));
		p.drawLine(sc - QPointF(0., 10.), sc + QPointF(0., 10.));
		p.setPen(QPen(QColor(0x52, 0xa8, 0xff), 1.3));
		p.drawEllipse(sc, 7., 7.);
		p.drawLine(sc - QPointF(10., 0.), sc + QPointF(10., 0.));
		p.drawLine(sc - QPointF(0., 10.), sc + QPointF(0., 10.));
	}

	// The brush outline under the pointer.
	if (_cursorInside
		&& (tool == Tool::Brush
			|| tool == Tool::Eraser
			|| tool == Tool::CloneStamp
			|| tool == Tool::DodgeBurn)
		&& _gesture != Gesture::Pan
		&& _gesture != Gesture::Rotate) {
		const auto r = std::max(activeBrushRadius(tool) * _zoom, 1.5);
		const auto c = transform.map(_cursorDoc);
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(QColor(0, 0, 0, 150), 2.5));
		p.drawEllipse(c, r, r);
		p.setPen(QPen(QColor(255, 255, 255, 220), 1.));
		p.drawEllipse(c, r, r);
	}
}

void Canvas::press(
		QPointF point,
		double pressure,
		Qt::MouseButton button,
		Qt::KeyboardModifiers modifiers) {
	if (!_document) {
		return;
	}
	setFocus();
	_modifiers = modifiers;
	_pressWidget = _lastWidget = point;
	_pressDoc = _cursorDoc = toDocument(point);
	_pressCenter = _center;
	_moved = false;
	if (button == Qt::MiddleButton) {
		_gesture = Gesture::Pan;
		updateCursor();
		return;
	}
	if (button != Qt::LeftButton) {
		return;
	}
	if (_rotateHeld) {
		_gesture = Gesture::Rotate;
		_pressAngle = _angle;
		return;
	}
	auto tool = currentTool();
	if ((modifiers & Qt::AltModifier)
		&& (tool == Tool::Brush || tool == Tool::Fill || tool == Tool::Gradient
			|| tool == Tool::Line || tool == Tool::Rectangle
			|| tool == Tool::Ellipse || tool == Tool::Text)) {
		tool = Tool::Picker;
	}
	const auto layer = _document->active();
	const auto editable = layer && !layer->locked && layer->visible;
	switch (tool) {
	case Tool::Hand:
		_gesture = Gesture::Pan;
		updateCursor();
		break;
	case Tool::Zoom:
		_gesture = Gesture::Zoom;
		break;
	case Tool::Picker:
		_gesture = Gesture::Pick;
		pick(_pressDoc);
		break;
	case Tool::Brush:
	case Tool::Eraser:
		if (editable) {
			_gesture = Gesture::Paint;
			beginPaint(_pressDoc, pressure, tool == Tool::Eraser);
		}
		break;
	case Tool::CloneStamp:
		if (modifiers & Qt::AltModifier) {
			_cloneSource = _pressDoc;
			_cloneHasSource = true;
			update();
		} else if (editable && _cloneHasSource) {
			_gesture = Gesture::CloneStamp;
			beginClone(_pressDoc);
		}
		break;
	case Tool::DodgeBurn:
		if (editable) {
			_gesture = Gesture::DodgeBurn;
			beginDodgeBurn(_pressDoc);
		}
		break;
	case Tool::Fill:
		if (editable) {
			fill(_pressDoc);
		}
		break;
	case Tool::Gradient:
		if (editable) {
			_gesture = Gesture::Gradient;
		}
		break;
	case Tool::Line:
	case Tool::Rectangle:
	case Tool::Ellipse:
		if (editable) {
			_gesture = Gesture::Shape;
		}
		break;
	case Tool::SelectRect:
	case Tool::SelectEllipse:
		_gesture = Gesture::SelectBox;
		break;
	case Tool::SelectLasso:
		_gesture = Gesture::SelectLasso;
		_lasso = QPainterPath(_pressDoc);
		break;
	case Tool::Wand:
		wand(_pressDoc);
		break;
	case Tool::Transform:
		if (!_transform.on) {
			beginTransform();
		}
		if (_transform.on) {
			_gesture = Gesture::Transform;
			_transform.handle = transformHandleAt(point);
			_transform.pressQuad = _transform.quad;
			_transform.pressMatrix = quadMatrix(
				_transform.quad,
				_transform.floating.size()
			).value_or(QTransform());
		}
		break;
	case Tool::Crop:
		if (!_crop.on) {
			beginCrop();
		}
		if (_crop.on) {
			_gesture = Gesture::Crop;
			_crop.handle = cropHandleAt(point);
			_crop.pressRect = _crop.rect;
			if (_crop.handle == 9) {
				_crop.rect = QRectF(_pressDoc, _pressDoc);
			}
		}
		break;
	case Tool::Move:
		if (editable) {
			_gesture = Gesture::Move;
			beginMove();
		}
		break;
	case Tool::Text:
		_textRequests.fire(_pressDoc.toPoint());
		break;
	}
	update();
}

void Canvas::move(
		QPointF point,
		double pressure,
		Qt::KeyboardModifiers modifiers) {
	if (!_document) {
		return;
	}
	_modifiers = modifiers;
	const auto doc = toDocument(point);
	const auto oldCursor = _cursorDoc;
	_cursorDoc = doc;
	_cursorInside = true;
	_cursorMoves.fire(doc.toPoint());
	if (Length(point - _pressWidget) > 2.) {
		_moved = true;
	}
	const auto delta = point - _lastWidget;
	_lastWidget = point;
	switch (_gesture) {
	case Gesture::None: {
		// Only the brush outline moves.
		const auto tool = currentTool();
		if (tool == Tool::Transform && _transform.on) {
			updateTransformCursor(point);
		} else if (tool == Tool::Crop && _crop.on) {
			updateCropCursor(point);
		} else if (tool == Tool::Brush
			|| tool == Tool::Eraser
			|| tool == Tool::CloneStamp
			|| tool == Tool::DodgeBurn) {
			const auto size = activeBrushRadius(tool) * _zoom + 4.;
			const auto transform = view();
			for (const auto at : { oldCursor, doc }) {
				const auto c = transform.map(at);
				update(QRectF(c - QPointF(size, size), QSizeF(size * 2, size * 2))
					.toAlignedRect());
			}
		}
	} return;
	case Gesture::Pan: {
		const auto inverse = view().inverted();
		_center -= inverse.map(point) - inverse.map(point - delta);
		_viewChanges.fire({});
		update();
	} return;
	case Gesture::Rotate: {
		const auto c = QPointF(width() / 2., height() / 2.);
		auto angle = _pressAngle + AngleOf(point - c) - AngleOf(_pressWidget - c);
		if (modifiers & Qt::ShiftModifier) {
			angle = std::round(angle / 15.) * 15.;
		}
		rotateTo(angle);
	} return;
	case Gesture::Zoom:
		zoomBy(std::pow(1.01, delta.x() - delta.y()), _pressWidget);
		return;
	case Gesture::Paint:
		continuePaint(doc, pressure);
		return;
	case Gesture::CloneStamp:
		continueClone(doc);
		update();
		return;
	case Gesture::DodgeBurn:
		continueDodgeBurn(doc);
		update();
		return;
	case Gesture::Pick:
		pick(doc);
		return;
	case Gesture::SelectLasso:
		if (Length(view().map(doc) - view().map(_lasso.currentPosition())) > 2.) {
			_lasso.lineTo(doc);
		}
		update();
		return;
	case Gesture::Transform:
		dragTransform(doc, modifiers);
		return;
	case Gesture::Crop:
		dragCrop(doc);
		return;
	case Gesture::Move: {
		const auto offset = (doc - _pressDoc).toPoint();
		const auto at = _floatingFrom + offset;
		if (at != _floatingAt) {
			const auto old = QRect(_floatingAt, _floating.size());
			_floatingAt = at;
			_overlay.floatingAt = at;
			markDirty(old);
			markDirty(QRect(at, _floating.size()));
		}
	} return;
	default:
		update();
		return;
	}
}

void Canvas::release(QPointF point, Qt::KeyboardModifiers modifiers) {
	if (!_document) {
		return;
	}
	_modifiers = modifiers;
	const auto doc = toDocument(point);
	const auto gesture = std::exchange(_gesture, Gesture::None);
	switch (gesture) {
	case Gesture::Paint: finishPaint(); break;
	case Gesture::CloneStamp: finishClone(); break;
	case Gesture::DodgeBurn: finishDodgeBurn(); break;
	case Gesture::Crop:
		_crop.rect = _crop.rect.normalized().intersected(QRectF(_document->rect()));
		if (_crop.rect.width() < 2. || _crop.rect.height() < 2.) {
			_crop.rect = _crop.pressRect;
		}
		break;
	case Gesture::Gradient:
		if (_moved) {
			commitGradient(_pressDoc, doc);
		}
		break;
	case Gesture::Shape:
		if (_moved) {
			commitShape(_pressDoc, doc, modifiers);
		} else if (const auto id = _document->shapeLayerAt(doc)) {
			_document->setActive(_document->indexOf(id));
		}
		break;
	case Gesture::SelectBox: {
		if (!_moved) {
			commitSelection(QPainterPath());
			break;
		}
		auto path = QPainterPath();
		const auto box = QRectF(_pressDoc, doc).normalized();
		if (currentTool() == Tool::SelectEllipse) {
			path.addEllipse(box);
		} else {
			path.addRect(box);
		}
		commitSelection(path);
	} break;
	case Gesture::SelectLasso:
		if (!_moved) {
			commitSelection(QPainterPath());
		} else {
			_lasso.lineTo(doc);
			_lasso.closeSubpath();
			commitSelection(_lasso);
		}
		_lasso = QPainterPath();
		break;
	case Gesture::Move: commitMove(); break;
	case Gesture::Zoom:
		if (!_moved) {
			zoomBy((modifiers & Qt::AltModifier) ? (1. / 1.5) : 1.5, point);
		}
		break;
	default: break;
	}
	updateCursor();
	update();
}

void Canvas::beginPaint(QPointF doc, double pressure, bool eraser) {
	const auto &settings = *_settings;
	_eraser = eraser;
	_strokeBrush = settings.brush.value_or(RoundPen());
	if (eraser) {
		// The eraser keeps the shape of the brush, not its colors.
		_strokeBrush.rainbow = 0.;
		_strokeBrush.hueJitter = 0.;
		_strokeBrush.glow = 0.;
		_strokeBrush.blend = EditorExt::BrushPreset::Blend::Normal;
	}
	_strokeColor = eraser
		? QColor(0, 0, 0)
		: _document->editingMask()
		? MaskColor(settings.primary)
		: settings.primary;
	_strokeSize = eraser ? settings.eraserSize : settings.brushSize;
	if (_stroke.size() != _document->size()) {
		_stroke = Blank(_document->size());
	}
	_strokePainter = std::make_unique<QPainter>(&_stroke);
	_strokePainter->setRenderHint(QPainter::Antialiasing);
	_strokeStart = crl::now();
	_stabilizer.begin(doc, _zoom);
	_snap.begin(doc, QRectF(_document->rect()), _zoom);
	_copies = EditorExt::SymmetryTransforms(QRectF(_document->rect()));
	_renderer.begin(
		_strokePainter.get(),
		_strokeBrush,
		_strokeColor,
		_strokeSize,
		doc,
		0);
	_strokeBounds = QRectF(doc, doc).marginsAdded(QMarginsF(
		_strokeSize,
		_strokeSize,
		_strokeSize,
		_strokeSize));
	_overlay = Overlay{
		.stroke = &_stroke,
		.mode = eraser
			? QPainter::CompositionMode_DestinationOut
			: EditorExt::CompositionFor(_strokeBrush.blend),
		.opacity = eraser
			? settings.eraserOpacity
			: (_strokeBrush.opacity * settings.brushOpacity),
		.copies = _copies,
	};
	_overlayOn = true;
	(void)pressure;
}

void Canvas::continuePaint(QPointF doc, double pressure) {
	const auto snapped = _snap.add(doc);
	if (!snapped) {
		return;
	}
	const auto filtered = _stabilizer.add(*snapped);
	if (!filtered) {
		return;
	}
	const auto rect = _renderer.add(
		*filtered,
		crl::now() - _strokeStart,
		pressure);
	if (rect.isEmpty()) {
		return;
	}
	_strokeBounds |= rect;
	markDirty(rect.toAlignedRect());
	for (const auto &copy : _copies) {
		markDirty(copy.mapRect(rect).toAlignedRect());
	}
}

void Canvas::finishPaint() {
	for (const auto &point : _stabilizer.finish()) {
		_strokeBounds |= _renderer.add(point, crl::now() - _strokeStart, 1.);
	}
	if (!_moved) {
		_strokeBounds |= _renderer.finishSingle();
	}
	const auto margin = _renderer.margin() + 2.;
	_renderer.end();
	_strokePainter.reset();
	_overlayOn = false;

	const auto layer = _document->active();
	const auto targetPixels = _document->activeTarget();
	const auto image = _document->activePixels();
	const auto docRect = _document->rect();
	const auto source = _strokeBounds
		.marginsAdded({ margin, margin, margin, margin })
		.toAlignedRect()
		.intersected(docRect);
	if (!layer || !image || source.isEmpty()) {
		_stroke.fill(Qt::transparent);
		_dirty = docRect;
		update();
		return;
	}
	auto target = QRectF(source);
	for (const auto &copy : _copies) {
		target |= copy.mapRect(QRectF(source));
	}
	const auto area = target.toAlignedRect().intersected(docRect);
	auto piece = EditorExt::StrokeRenderer::Finalize(
		QPixmap::fromImage(_stroke.copy(source)),
		_strokeBrush,
		_strokeColor,
		_strokeSize).toImage();
	const auto before = image->copy(area);
	{
		auto p = QPainter(image);
		p.setRenderHint(QPainter::SmoothPixmapTransform);
		auto mode = _eraser
			? QPainter::CompositionMode_DestinationOut
			: EditorExt::CompositionFor(_strokeBrush.blend);
		if (layer->alphaLocked
			&& !targetPixels.mask
			&& mode == QPainter::CompositionMode_SourceOver) {
			mode = QPainter::CompositionMode_SourceAtop;
		}
		p.setCompositionMode(mode);
		p.setOpacity(_eraser
			? _settings->eraserOpacity
			: _settings->brushOpacity);
		p.drawImage(source.topLeft(), piece);
		for (const auto &copy : _copies) {
			p.save();
			p.setTransform(copy, true);
			p.drawImage(source.topLeft(), piece);
			p.restore();
		}
	}
	if (!_document->selection().isEmpty()) {
		LimitToSelection(*image, area, before, _document->selectionCoverage());
	}
	{
		auto q = QPainter(&_stroke);
		q.setCompositionMode(QPainter::CompositionMode_Clear);
		q.fillRect(source, Qt::transparent);
	}
	_document->pushPixels(
		targetPixels,
		area,
		before,
		_eraser ? u"Eraser"_q : u"Brush"_q);
	markDirty(area);
}

void Canvas::fill(QPointF doc) {
	const auto layer = _document->active();
	const auto target = _document->activeTarget();
	const auto image = _document->activePixels();
	if (!layer || !image) {
		return;
	}
	const auto color = [&](QColor value) {
		return target.mask ? MaskColor(value) : value;
	};
	const auto source = _settings->fillAllLayers
		? _document->flatten()
		: *image;
	const auto region = WandMask(
		source,
		doc.toPoint(),
		_settings->fillTolerance,
		true);
	const auto original = *image; // shared until the fill writes
	const auto area = FillRegion(
		*image,
		region,
		_settings->fillGrow,
		color(_settings->primary),
		layer->alphaLocked && !target.mask);
	if (area.isEmpty()) {
		return;
	}
	const auto before = original.copy(area);
	if (!_document->selection().isEmpty()) {
		LimitToSelection(*image, area, before, _document->selectionCoverage());
	}
	_document->pushPixels(target, area, before, u"Fill"_q);
	markDirty(area);
}

void Canvas::pick(QPointF doc) {
	const auto point = doc.toPoint();
	if (!_document->rect().contains(point)) {
		return;
	}
	auto color = _composite.pixelColor(point);
	if (color.alpha() == 0) {
		return;
	}
	color.setAlpha(255);
	_colorPicked.fire_copy(color);
}

void Canvas::commitGradient(QPointF from, QPointF to) {
	const auto layer = _document->active();
	const auto target = _document->activeTarget();
	const auto image = _document->activePixels();
	if (!layer || !image) {
		return;
	}
	const auto color = [&](QColor value) {
		return target.mask ? MaskColor(value) : value;
	};
	const auto &settings = *_settings;
	auto end = settings.gradientToTransparent
		? color(settings.primary)
		: color(settings.secondary);
	if (settings.gradientToTransparent) {
		end.setAlpha(0);
	}
	const auto &selection = _document->selection();
	const auto area = selection.isEmpty()
		? _document->rect()
		: selection.boundingRect().toAlignedRect().intersected(_document->rect());
	const auto before = image->copy(area);
	{
		auto p = QPainter(image);
		p.setRenderHint(QPainter::Antialiasing);
		if (layer->alphaLocked && !target.mask) {
			p.setCompositionMode(QPainter::CompositionMode_SourceAtop);
		}
		if (settings.gradientRadial) {
			auto brush = QRadialGradient(from, Length(to - from));
			brush.setColorAt(0., color(settings.primary));
			brush.setColorAt(1., end);
			p.fillRect(area, brush);
		} else {
			auto brush = QLinearGradient(from, to);
			brush.setColorAt(0., color(settings.primary));
			brush.setColorAt(1., end);
			p.fillRect(area, brush);
		}
	}
	if (!_document->selection().isEmpty()) {
		LimitToSelection(*image, area, before, _document->selectionCoverage());
	}
	_document->pushPixels(target, area, before, u"Gradient"_q);
	markDirty(area);
}

ShapeSpec Canvas::shapeSpec(
		QPointF from,
		QPointF to,
		Qt::KeyboardModifiers mods) const {
	const auto square = (mods & Qt::ShiftModifier);
	using Kind = ShapeSpec::Kind;
	const auto kind = _settings->shapeKind;
	auto result = ShapeSpec{
		.kind = kind,
		.color = _document->editingMask()
			? MaskColor(_settings->primary)
			: _settings->primary,
		.width = _settings->shapeWidth,
		.fill = _settings->shapeFill,
		.cornerRadius = _settings->shapeCornerRadius,
		.sides = _settings->shapeSides,
	};
	if (kind == Kind::Line || kind == Kind::Arrow) {
		if (square) {
			const auto d = to - from;
			const auto angle = std::round(AngleOf(d) / 45.) * 45. * M_PI / 180.;
			to = from + QPointF(std::cos(angle), std::sin(angle)) * Length(d);
		}
	} else if (square) {
		const auto box = QRectF(from, to).normalized();
		const auto side = std::max(box.width(), box.height());
		to = from + QPointF(
			(to.x() >= from.x()) ? side : -side,
			(to.y() >= from.y()) ? side : -side);
	}
	result.from = from;
	result.to = to;
	return result;
}

QPainterPath Canvas::shapePath(
		QPointF from,
		QPointF to,
		Qt::KeyboardModifiers mods) const {
	return ShapePath(shapeSpec(from, to, mods));
}

void Canvas::commitShape(QPointF from, QPointF to, Qt::KeyboardModifiers mods) {
	const auto layer = _document->active();
	const auto target = _document->activeTarget();
	const auto image = _document->activePixels();
	if (!layer || !image) {
		return;
	}
	const auto color = [&](QColor value) {
		return target.mask ? MaskColor(value) : value;
	};
	if (_settings->shapeLayers
		&& !target.mask
		&& _document->selection().isEmpty()) {
		_document->addShapeLayer(shapeSpec(from, to, mods));
		return;
	}
	const auto path = shapePath(from, to, mods);
	const auto width = _settings->shapeWidth;
	const auto area = path.boundingRect()
		.marginsAdded({ width, width, width, width })
		.toAlignedRect()
		.intersected(_document->rect());
	if (area.isEmpty()) {
		return;
	}
	const auto before = image->copy(area);
	{
		auto p = QPainter(image);
		p.setRenderHint(QPainter::Antialiasing);
		if (layer->alphaLocked && !target.mask) {
			p.setCompositionMode(QPainter::CompositionMode_SourceAtop);
		}
		if (_settings->shapeFill && _settings->shapeKind != ShapeSpec::Kind::Line) {
			p.setPen(Qt::NoPen);
			p.setBrush(color(_settings->primary));
		} else {
			auto pen = QPen(color(_settings->primary), width);
			pen.setCapStyle(Qt::RoundCap);
			pen.setJoinStyle(Qt::RoundJoin);
			p.setPen(pen);
			p.setBrush(Qt::NoBrush);
		}
		p.drawPath(path);
	}
	if (!_document->selection().isEmpty()) {
		LimitToSelection(*image, area, before, _document->selectionCoverage());
	}
	_document->pushPixels(target, area, before, u"Shape"_q);
	markDirty(area);
}

void Canvas::commitSelection(QPainterPath path) {
	auto mode = _settings->selectMode;
	if (_modifiers & Qt::ShiftModifier) {
		mode = ToolSettings::SelectMode::Add;
	} else if (_modifiers & Qt::AltModifier) {
		mode = ToolSettings::SelectMode::Subtract;
	}
	const auto &current = _document->selection();
	auto result = path;
	if (!path.isEmpty() && !current.isEmpty()) {
		if (mode == ToolSettings::SelectMode::Add) {
			result = current.united(path);
		} else if (mode == ToolSettings::SelectMode::Subtract) {
			result = current.subtracted(path);
		}
	} else if (path.isEmpty() && current.isEmpty()) {
		return;
	}
	_document->setSelection(
		(result == path) ? result : result.simplified(),
		path.isEmpty() ? u"Deselect"_q : u"Select"_q);
}

void Canvas::wand(QPointF doc) {
	const auto point = doc.toPoint();
	if (!_document->rect().contains(point)) {
		return;
	}
	const auto layer = _document->active();
	const auto source = (_settings->wandAllLayers || !layer)
		? _document->flatten()
		: layer->image;
	auto mask = WandMask(
		source,
		point,
		_settings->wandTolerance,
		_settings->wandContiguous);
	auto mode = _settings->selectMode;
	if (_modifiers & Qt::ShiftModifier) {
		mode = ToolSettings::SelectMode::Add;
	} else if (_modifiers & Qt::AltModifier) {
		mode = ToolSettings::SelectMode::Subtract;
	}
	const auto &current = _document->selection();
	if (mode != ToolSettings::SelectMode::Replace && !current.isEmpty()) {
		// Pixels, not paths: thousands of corners unite slowly.
		const auto old = PathMask(current, _document->size());
		const auto add = (mode == ToolSettings::SelectMode::Add);
		for (auto y = 0; y != mask.height(); ++y) {
			auto line = mask.scanLine(y);
			const auto was = old.constScanLine(y);
			for (auto x = 0; x != mask.width(); ++x) {
				const auto now = line[x] >= 128;
				const auto before = was[x] >= 128;
				line[x] = (add ? (now || before) : (before && !now)) ? 255 : 0;
			}
		}
	}
	_document->setSelection(
		MaskToPath(mask, _settings->wandSmooth),
		u"Magic wand"_q);
}

void Canvas::beginMove() {
	const auto image = _document->activePixels();
	if (!image) {
		_gesture = Gesture::None;
		return;
	}
	const auto &selection = _document->selection();
	_floatingWhole = selection.isEmpty();
	const auto layer = _document->active();
	const auto linked = !_document->activeTarget().mask
		&& !layer->mask.isNull()
		&& layer->maskLinked;
	_floatingMask = QImage();
	if (_floatingWhole) {
		_floating = *image;
		_floatingFrom = QPoint();
		_cutout = QImage();
		if (linked) {
			_floatingMask = layer->mask;
		}
	} else {
		const auto bounds = selection.boundingRect().toAlignedRect()
			.intersected(_document->rect());
		_cutout = SelectionMask(selection, _document->size());
		_floating = image->copy(bounds);
		auto p = QPainter(&_floating);
		p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
		p.drawImage(-bounds.topLeft(), _cutout);
		p.end();
		_floatingFrom = bounds.topLeft();
		if (linked) {
			_floatingMask = TakeMask(layer->mask, bounds, &_cutout);
		}
	}
	_floatingAt = _floatingFrom;
	_overlay = Overlay{
		.floating = &_floating,
		.floatingAt = _floatingAt,
		.hideActive = _floatingWhole,
		.cutout = _floatingWhole ? nullptr : &_cutout,
		.maskFloating = _floatingMask.isNull() ? nullptr : &_floatingMask,
	};
	_overlayOn = true;
	_dirty = _document->rect();
}

void Canvas::commitMove() {
	_overlayOn = false;
	const auto target = _document->activeTarget();
	const auto image = _document->activePixels();
	const auto offset = _floatingAt - _floatingFrom;
	if (!image || offset.isNull()) {
		_dirty = _document->rect();
		update();
		return;
	}
	const auto docRect = _document->rect();
	const auto area = _floatingWhole
		? docRect
		: QRect(_floatingFrom, _floating.size())
			.united(QRect(_floatingAt, _floating.size()))
			.intersected(docRect);
	const auto before = image->copy(area);
	{
		auto p = QPainter(image);
		if (_floatingWhole) {
			p.setCompositionMode(QPainter::CompositionMode_Source);
			p.fillRect(docRect, Qt::transparent);
			p.setCompositionMode(QPainter::CompositionMode_SourceOver);
		} else {
			p.setCompositionMode(QPainter::CompositionMode_DestinationOut);
			p.drawImage(0, 0, _cutout);
			p.setCompositionMode(QPainter::CompositionMode_SourceOver);
		}
		p.drawImage(_floatingAt, _floating);
	}
	auto changes = std::vector<PixelsChange>{ { target, area, before } };
	const auto mask = _floatingMask.isNull()
		? nullptr
		: _document->pixels(PixelsTarget(target.layerId, true));
	if (mask) {
		changes.push_back({ PixelsTarget(target.layerId, true), area, mask->copy(area) });
		if (_floatingWhole) {
			*mask = ShiftClamped(_floatingMask, _floatingAt);
		} else {
			auto p = QPainter(mask);
			ClearMaskUnder(p, docRect, &_cutout);
			p.drawImage(_floatingAt, _floatingMask);
		}
	}
	const auto layer = _document->active();
	if (layer && !layer->vector().empty() && _floatingWhole && !target.mask) {
		// A text or a shape moves as such: it stays editable and sharp.
		changes.erase(changes.begin());
		_document->setVector(
			layer->id,
			Transformed(
				layer->vector(),
				QTransform::fromTranslate(offset.x(), offset.y())),
			u"Move"_q,
			std::move(changes));
		_floating = QImage();
		_floatingMask = QImage();
		_cutout = QImage();
		_dirty = docRect;
		update();
		return;
	}
	const auto &selection = _document->selection();
	_document->pushPixels(
		std::move(changes),
		u"Move"_q,
		(selection.isEmpty()
			? std::nullopt
			: std::make_optional(selection.translated(offset))));
	_floating = QImage();
	_floatingMask = QImage();
	_cutout = QImage();
	_dirty = docRect;
	update();
}

std::optional<QTransform> Canvas::quadMatrix(
		const std::array<QPointF, 4> &quad,
		QSize size) const {
	const auto w = double(size.width());
	const auto h = double(size.height());
	auto result = QTransform();
	const auto from = QPolygonF{
		QPointF(0., 0.),
		QPointF(w, 0.),
		QPointF(w, h),
		QPointF(0., h),
	};
	const auto to = QPolygonF{ quad[0], quad[1], quad[2], quad[3] };
	if (!QTransform::quadToQuad(from, to, result) || !result.isInvertible()) {
		return std::nullopt;
	}
	return result;
}

QRect Canvas::quadBounds() const {
	const auto &q = _transform.quad;
	return QPolygonF{ q[0], q[1], q[2], q[3] }
		.boundingRect()
		.toAlignedRect()
		.adjusted(-2, -2, 2, 2);
}

void Canvas::beginTransform() {
	const auto layer = _document ? _document->active() : nullptr;
	if (!layer || layer->locked || !layer->visible) {
		return;
	}
	const auto &selection = _document->selection();
	const auto image = _document->activePixels();
	if (!image) {
		return;
	}
	auto t = Transforming();
	t.layerId = layer->id;
	t.mask = _document->activeTarget().mask;
	const auto linked = !t.mask && !layer->mask.isNull() && layer->maskLinked;
	t.whole = selection.isEmpty();
	if (t.whole) {
		t.source = OpaqueBounds(*image);
		if (t.source.isEmpty()) {
			return;
		}
		t.floating = image->copy(t.source);
		if (linked) {
			// All of it: the edges of the content and the mask stay together.
			constexpr auto kPad = 4;
			t.floatingMask = PadReplicated(layer->mask, kPad);
			t.maskShift = -t.source.topLeft() - QPoint(kPad, kPad);
			t.maskFill = BorderAverage(layer->mask);
		}
	} else {
		t.source = selection.boundingRect().toAlignedRect()
			.intersected(_document->rect());
		if (t.source.isEmpty()) {
			return;
		}
		t.cutout = SelectionMask(selection, _document->size());
		t.floating = image->copy(t.source);
		auto p = QPainter(&t.floating);
		p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
		p.drawImage(-t.source.topLeft(), t.cutout);
		p.end();
		if (linked) {
			t.floatingMask = TakeMask(layer->mask, t.source, &t.cutout);
		}
	}
	const auto r = QRectF(t.source);
	t.quad = { r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft() };
	_transform = std::move(t);
	_transform.on = true;
	_overlay = Overlay{
		.floating = &_transform.floating,
		.hideActive = _transform.whole,
		.cutout = _transform.whole ? nullptr : &_transform.cutout,
		.floatingTransform = quadMatrix(
			_transform.quad,
			_transform.floating.size()),
		.maskFloating = (_transform.floatingMask.isNull()
			? nullptr
			: &_transform.floatingMask),
		.maskShift = _transform.maskShift,
		.maskFill = _transform.maskFill,
	};
	_overlayOn = true;
	_dirty = _document->rect();
	update();
}

void Canvas::setQuad(std::array<QPointF, 4> quad) {
	const auto matrix = quadMatrix(quad, _transform.floating.size());
	if (!matrix) {
		return;
	}
	const auto old = quadBounds();
	_transform.quad = quad;
	_overlay.floatingTransform = matrix;
	markDirty(old);
	markDirty(quadBounds());
	update();
}

void Canvas::dragTransform(QPointF doc, Qt::KeyboardModifiers mods) {
	auto &t = _transform;
	const auto handle = t.handle;
	const auto delta = doc - _pressDoc;
	auto quad = t.pressQuad;
	if (handle == kMoveHandle) {
		for (auto &point : quad) {
			point += delta;
		}
	} else if (handle == kRotateHandle) {
		const auto c = (quad[0] + quad[1] + quad[2] + quad[3]) / 4.;
		auto angle = AngleOf(doc - c) - AngleOf(_pressDoc - c);
		if (mods & Qt::ShiftModifier) {
			angle = std::round(angle / 15.) * 15.;
		}
		auto rotation = QTransform();
		rotation.translate(c.x(), c.y());
		rotation.rotate(angle);
		rotation.translate(-c.x(), -c.y());
		for (auto &point : quad) {
			point = rotation.map(point);
		}
	} else if (handle >= 0 && handle < 4 && (mods & Qt::ControlModifier)) {
		// Ctrl: the corner goes alone, for perspective.
		quad[handle] += delta;
	} else if (handle >= 0 && handle < 8) {
		const auto w = double(t.floating.width());
		const auto h = double(t.floating.height());
		const auto local = t.pressMatrix.inverted().map(doc);
		auto x0 = 0., y0 = 0., x1 = w, y1 = h;
		const auto left = (handle == 0 || handle == 3 || handle == 7);
		const auto right = (handle == 1 || handle == 2 || handle == 5);
		const auto top = (handle == 0 || handle == 1 || handle == 4);
		const auto bottom = (handle == 2 || handle == 3 || handle == 6);
		if (left) {
			x0 = local.x();
		} else if (right) {
			x1 = local.x();
		}
		if (top) {
			y0 = local.y();
		} else if (bottom) {
			y1 = local.y();
		}
		if ((mods & Qt::ShiftModifier) && handle < 4) {
			// Shift: the proportions stay.
			const auto sx = (x1 - x0) / w;
			const auto sy = (y1 - y0) / h;
			const auto m = std::max(std::abs(sx), std::abs(sy));
			const auto nx = (sx < 0 ? -m : m) * w;
			const auto ny = (sy < 0 ? -m : m) * h;
			if (left) {
				x0 = x1 - nx;
			} else {
				x1 = x0 + nx;
			}
			if (top) {
				y0 = y1 - ny;
			} else {
				y1 = y0 + ny;
			}
		}
		if (mods & Qt::AltModifier) {
			// Alt: around the center.
			if (left) {
				x1 = w - x0;
			} else if (right) {
				x0 = w - x1;
			}
			if (top) {
				y1 = h - y0;
			} else if (bottom) {
				y0 = h - y1;
			}
		}
		if (std::abs(x1 - x0) < 1. || std::abs(y1 - y0) < 1.) {
			return;
		}
		const auto &m = t.pressMatrix;
		quad = {
			m.map(QPointF(x0, y0)),
			m.map(QPointF(x1, y0)),
			m.map(QPointF(x1, y1)),
			m.map(QPointF(x0, y1)),
		};
	} else {
		return;
	}
	setQuad(quad);
}

void Canvas::commitTransform() {
	if (!_transform.on) {
		return;
	}
	auto t = std::exchange(_transform, Transforming());
	_overlayOn = false;
	_overlay = Overlay();
	const auto pixelsTarget = PixelsTarget(t.layerId, t.mask);
	const auto image = _document->pixels(pixelsTarget);
	const auto matrix = quadMatrix(t.quad, t.floating.size());
	const auto r = QRectF(t.source);
	const auto initial = std::array<QPointF, 4>{
		r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft() };
	auto unchanged = true;
	for (auto i = 0; i != 4; ++i) {
		if (Length(t.quad[i] - initial[i]) > 0.01) {
			unchanged = false;
		}
	}
	if (!image || !matrix || unchanged) {
		_dirty = _document->rect();
		update();
		return;
	}
	const auto docRect = _document->rect();
	const auto target = QPolygonF{ t.quad[0], t.quad[1], t.quad[2], t.quad[3] }
		.boundingRect()
		.toAlignedRect()
		.adjusted(-1, -1, 1, 1);
	const auto area = t.whole
		? docRect
		: t.source.united(target).intersected(docRect);
	const auto before = image->copy(area);
	{
		auto p = QPainter(image);
		if (t.whole) {
			p.setCompositionMode(QPainter::CompositionMode_Source);
			p.fillRect(docRect, Qt::transparent);
			p.setCompositionMode(QPainter::CompositionMode_SourceOver);
		} else {
			p.setCompositionMode(QPainter::CompositionMode_DestinationOut);
			p.drawImage(0, 0, t.cutout);
			p.setCompositionMode(QPainter::CompositionMode_SourceOver);
		}
		p.setRenderHint(QPainter::SmoothPixmapTransform);
		p.setRenderHint(QPainter::Antialiasing);
		p.setTransform(*matrix);
		p.drawImage(0, 0, t.floating);
	}
	auto changes = std::vector<PixelsChange>{ { pixelsTarget, area, before } };
	const auto mask = t.floatingMask.isNull()
		? nullptr
		: _document->pixels(PixelsTarget(t.layerId, true));
	if (mask) {
		changes.push_back({ PixelsTarget(t.layerId, true), area, mask->copy(area) });
		auto p = QPainter(mask);
		ClearMaskUnder(p, docRect, t.whole ? nullptr : &t.cutout, t.maskFill);
		p.setRenderHint(QPainter::SmoothPixmapTransform);
		p.setRenderHint(QPainter::Antialiasing);
		p.setTransform(*matrix);
		p.drawImage(t.maskShift, t.floatingMask);
	}
	const auto index = _document->indexOf(t.layerId);
	const auto vector = (index >= 0 && t.whole && !t.mask)
		? _document->layers()[index].vector()
		: VectorState();
	if (!vector.empty()) {
		changes.erase(changes.begin());
		_document->setVector(
			t.layerId,
			Transformed(
				vector,
				QTransform::fromTranslate(-t.source.x(), -t.source.y())
					* *matrix),
			u"Transform"_q,
			std::move(changes));
		_dirty = docRect;
		update();
		return;
	}
	const auto &selection = _document->selection();
	_document->pushPixels(
		std::move(changes),
		u"Transform"_q,
		(selection.isEmpty()
			? std::nullopt
			: std::make_optional(matrix->map(
				selection.translated(-QPointF(t.source.topLeft()))))));
	_dirty = docRect;
	update();
}

void Canvas::cancelTransform() {
	_transform = Transforming();
	if (_gesture == Gesture::Transform) {
		_gesture = Gesture::None;
	}
	_overlayOn = false;
	_overlay = Overlay();
	if (_document) {
		_dirty = _document->rect();
	}
	update();
}

void Canvas::transformAction(TransformAction action) {
	if (action == TransformAction::Apply) {
		commitTransform();
		if (_settings->tool == Tool::Transform) {
			beginTransform();
		}
		return;
	} else if (action == TransformAction::Cancel) {
		cancelTransform();
		if (_settings->tool == Tool::Transform) {
			beginTransform();
		}
		return;
	}
	if (!_transform.on) {
		beginTransform();
		if (!_transform.on) {
			return;
		}
	}
	const auto q = _transform.quad;
	const auto rotate90 = [&](double degrees) {
		const auto c = (q[0] + q[1] + q[2] + q[3]) / 4.;
		auto t = QTransform();
		t.translate(c.x(), c.y());
		t.rotate(degrees);
		t.translate(-c.x(), -c.y());
		setQuad({ t.map(q[0]), t.map(q[1]), t.map(q[2]), t.map(q[3]) });
	};
	switch (action) {
	case TransformAction::FlipHorizontal:
		setQuad({ q[1], q[0], q[3], q[2] });
		break;
	case TransformAction::FlipVertical:
		setQuad({ q[3], q[2], q[1], q[0] });
		break;
	case TransformAction::RotateLeft:
		rotate90(-90.);
		break;
	case TransformAction::RotateRight:
		rotate90(90.);
		break;
	case TransformAction::Reset: {
		const auto r = QRectF(_transform.source);
		setQuad({ r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft() });
	} break;
	default: break;
	}
}

int Canvas::transformHandleAt(QPointF widget) const {
	if (!_transform.on) {
		return -1;
	}
	const auto transform = view();
	const auto &q = _transform.quad;
	auto points = std::array<QPointF, 8>();
	for (auto i = 0; i != 4; ++i) {
		points[i] = transform.map(q[i]);
		points[4 + i] = transform.map((q[i] + q[(i + 1) % 4]) / 2.);
	}
	const auto radius = Px(9);
	for (auto i = 0; i != 8; ++i) {
		if (Length(points[i] - widget) <= radius) {
			return i;
		}
	}
	const auto polygon = QPolygonF{
		points[0],
		points[1],
		points[2],
		points[3],
	};
	return polygon.containsPoint(widget, Qt::OddEvenFill)
		? kMoveHandle
		: kRotateHandle;
}

void Canvas::updateTransformCursor(QPointF widget) {
	const auto handle = transformHandleAt(widget);
	if (handle == kMoveHandle) {
		setCursor(Qt::SizeAllCursor);
	} else if (handle == kRotateHandle) {
		static const auto rotate = [] {
			const auto size = 24;
			auto image = QImage(size, size, QImage::Format_ARGB32_Premultiplied);
			image.fill(Qt::transparent);
			auto p = QPainter(&image);
			p.setRenderHint(QPainter::Antialiasing);
			for (const auto &[color, width] : {
					std::pair{ QColor(255, 255, 255), 4. },
					std::pair{ QColor(0, 0, 0), 1.6 } }) {
				p.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap));
				p.drawArc(QRectF(5, 5, 14, 14), 30 * 16, 240 * 16);
				p.drawLine(QPointF(18, 4.5), QPointF(18.5, 9.5));
				p.drawLine(QPointF(18.5, 9.5), QPointF(13.5, 9));
			}
			p.end();
			return QCursor(QPixmap::fromImage(image), size / 2, size / 2);
		}();
		setCursor(rotate);
	} else if (handle >= 0) {
		// Along the side the handle moves.
		const auto transform = view();
		const auto &q = _transform.quad;
		const auto c = transform.map((q[0] + q[1] + q[2] + q[3]) / 4.);
		const auto at = (handle < 4)
			? transform.map(q[handle])
			: transform.map((q[handle - 4] + q[(handle - 3) % 4]) / 2.);
		auto angle = std::fmod(AngleOf(at - c) + 360., 180.);
		if (angle < 22.5 || angle >= 157.5) {
			setCursor(Qt::SizeHorCursor);
		} else if (angle < 67.5) {
			setCursor(Qt::SizeFDiagCursor);
		} else if (angle < 112.5) {
			setCursor(Qt::SizeVerCursor);
		} else {
			setCursor(Qt::SizeBDiagCursor);
		}
	}
}

void Canvas::paintTransform(QPainter &p) {
	const auto transform = view();
	const auto &theme = CurrentTheme();
	const auto &q = _transform.quad;
	auto points = std::array<QPointF, 4>();
	for (auto i = 0; i != 4; ++i) {
		points[i] = transform.map(q[i]);
	}
	const auto polygon = QPolygonF{ points[0], points[1], points[2], points[3] };
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QColor(0, 0, 0, 90), 3.));
	p.drawPolygon(polygon);
	p.setPen(QPen(theme.accent, 1.5));
	p.drawPolygon(polygon);
	const auto half = Px(4.5);
	p.setPen(QPen(theme.accent, 1.5));
	p.setBrush(QColor(255, 255, 255));
	for (auto i = 0; i != 4; ++i) {
		p.drawRect(QRectF(points[i] - QPointF(half, half), QSizeF(half * 2, half * 2)));
		const auto middle = (points[i] + points[(i + 1) % 4]) / 2.;
		p.drawEllipse(middle, half * 0.85, half * 0.85);
	}
	const auto c = (points[0] + points[1] + points[2] + points[3]) / 4.;
	p.setPen(QPen(theme.accent, 1.2));
	p.drawLine(c - QPointF(half, 0), c + QPointF(half, 0));
	p.drawLine(c - QPointF(0, half), c + QPointF(0, half));
}

// --- Clone Stamp -------------------------------------------------------------

void Canvas::beginClone(QPointF doc) {
	const auto image = _document->activePixels();
	if (!image) {
		_gesture = Gesture::None;
		return;
	}
	_cloneBefore = *image;
	_cloneSnapshot = _settings->cloneAllLayers
		? _document->flatten()
		: *image;
	_cloneOffset = _cloneSource - doc;
	_cloneLastDoc = doc;
	_cloneBounds = QRect();
	stampCloneDab(doc);
}

void Canvas::continueClone(QPointF doc) {
	const auto step = std::max(1., _settings->cloneSize * 0.15);
	const auto dist = Length(doc - _cloneLastDoc);
	if (dist < step) {
		return;
	}
	const int count = std::max(1, int(std::ceil(dist / step)));
	for (int i = 1; i <= count; ++i) {
		const double t = double(i) / count;
		stampCloneDab(_cloneLastDoc + (doc - _cloneLastDoc) * t);
	}
	_cloneLastDoc = doc;
}

void Canvas::stampCloneDab(QPointF doc) {
	const auto layer = _document->active();
	const auto target = _document->activeTarget();
	const auto image = _document->activePixels();
	if (!layer || !image || _cloneSnapshot.isNull()) {
		return;
	}
	const double radius = std::max(0.5, _settings->cloneSize * 0.5);
	const double hardness = std::clamp(_settings->cloneHardness, 0., 1.);
	const double opacity = std::clamp(_settings->cloneOpacity, 0.01, 1.);
	const auto docRect = _document->rect();
	const auto dabRect = QRectF(
		doc.x() - radius,
		doc.y() - radius,
		radius * 2.,
		radius * 2.).toAlignedRect().intersected(docRect);
	if (dabRect.isEmpty()) {
		return;
	}
	const bool hasSel = !_document->selection().isEmpty();
	const auto &selCov = hasSel ? _document->selectionCoverage() : QImage();
	const bool alphaLock = layer->alphaLocked && !target.mask;
	const double offX = _cloneOffset.x();
	const double offY = _cloneOffset.y();
	const int sw = _cloneSnapshot.width();
	const int sh = _cloneSnapshot.height();

	for (int y = dabRect.top(); y <= dabRect.bottom(); ++y) {
		auto *dstLine = reinterpret_cast<QRgb*>(image->scanLine(y));
		const uchar *selLine = hasSel ? selCov.constScanLine(y) : nullptr;
		const double dy = y + 0.5 - doc.y();
		for (int x = dabRect.left(); x <= dabRect.right(); ++x) {
			const double dx = x + 0.5 - doc.x();
			const double d = std::hypot(dx, dy) / radius;
			if (d >= 1.) {
				continue;
			}
			double w = 1.;
			if (d > hardness) {
				const double t = (1. - d) / std::max(1e-4, 1. - hardness);
				w = t * t * (3. - 2. * t);
			}
			w *= opacity;
			if (selLine) {
				w *= selLine[x] / 255.;
			}
			if (w <= 1e-4) {
				continue;
			}
			const int sx = int(std::floor(x + offX + 0.5));
			const int sy = int(std::floor(y + offY + 0.5));
			if (sx < 0 || sy < 0 || sx >= sw || sy >= sh) {
				continue;
			}
			const QRgb sc = _cloneSnapshot.pixel(sx, sy);
			const int sa = qAlpha(sc);
			if (sa == 0) {
				continue;
			}
			const QRgb dc = dstLine[x];
			const int da = qAlpha(dc);
			if (alphaLock && da == 0) {
				continue;
			}
			// Premultiplied SourceOver with scaled source alpha.
			const double sr = qRed(sc) * w;
			const double sg = qGreen(sc) * w;
			const double sb = qBlue(sc) * w;
			const double sAlpha = sa * w;
			const double invA = 1. - (sAlpha / 255.);
			if (alphaLock) {
				const double dr = (da > 0) ? (qRed(dc) * 255. / da) : 0.;
				const double dg = (da > 0) ? (qGreen(dc) * 255. / da) : 0.;
				const double db = (da > 0) ? (qBlue(dc) * 255. / da) : 0.;
				const double sStraightR = qRed(sc) * 255. / sa;
				const double sStraightG = qGreen(sc) * 255. / sa;
				const double sStraightB = qBlue(sc) * 255. / sa;
				const double blend = sAlpha / 255.;
				const double nr = (dr * (1. - blend) + sStraightR * blend) * (da / 255.);
				const double ng = (dg * (1. - blend) + sStraightG * blend) * (da / 255.);
				const double nb = (db * (1. - blend) + sStraightB * blend) * (da / 255.);
				dstLine[x] = qRgba(
					std::clamp(int(std::lround(nr)), 0, da),
					std::clamp(int(std::lround(ng)), 0, da),
					std::clamp(int(std::lround(nb)), 0, da),
					da);
			} else {
				const int outA = std::clamp(int(std::lround(sAlpha + da * invA)), 0, 255);
				const int outR = std::clamp(int(std::lround(sr + qRed(dc) * invA)), 0, outA);
				const int outG = std::clamp(int(std::lround(sg + qGreen(dc) * invA)), 0, outA);
				const int outB = std::clamp(int(std::lround(sb + qBlue(dc) * invA)), 0, outA);
				dstLine[x] = qRgba(outR, outG, outB, outA);
			}
		}
	}
	_cloneBounds = _cloneBounds.isEmpty() ? dabRect : _cloneBounds.united(dabRect);
	_document->repaint(dabRect);
}

void Canvas::finishClone() {
	const auto target = _document->activeTarget();
	const auto area = _cloneBounds.intersected(_document->rect());
	if (!area.isEmpty() && !_cloneBefore.isNull()) {
		_document->pushPixels(target, area, _cloneBefore.copy(area), u"Clone Stamp"_q);
		markDirty(area);
	}
	_cloneSnapshot = QImage();
	_cloneBefore = QImage();
	_cloneBounds = QRect();
}

// --- Dodge / Burn ------------------------------------------------------------

void Canvas::beginDodgeBurn(QPointF doc) {
	const auto image = _document->activePixels();
	if (!image) {
		_gesture = Gesture::None;
		return;
	}
	_retouchBefore = *image;
	_retouchLastDoc = doc;
	_retouchBounds = QRect();
	applyDodgeBurnDab(doc);
}

void Canvas::continueDodgeBurn(QPointF doc) {
	const auto step = std::max(1., _settings->dodgeSize * 0.2);
	const auto dist = Length(doc - _retouchLastDoc);
	if (dist < step) {
		return;
	}
	const int count = std::max(1, int(std::ceil(dist / step)));
	for (int i = 1; i <= count; ++i) {
		const double t = double(i) / count;
		applyDodgeBurnDab(_retouchLastDoc + (doc - _retouchLastDoc) * t);
	}
	_retouchLastDoc = doc;
}

void Canvas::applyDodgeBurnDab(QPointF doc) {
	const auto image = _document->activePixels();
	if (!image) {
		return;
	}
	const double radius = std::max(0.5, _settings->dodgeSize * 0.5);
	const double exposure = std::clamp(_settings->dodgeExposure, 0.05, 1.);
	const bool burn = _settings->burnMode;
	const auto range = _settings->dodgeRange;
	const auto docRect = _document->rect();
	const auto dabRect = QRectF(
		doc.x() - radius,
		doc.y() - radius,
		radius * 2.,
		radius * 2.).toAlignedRect().intersected(docRect);
	if (dabRect.isEmpty()) {
		return;
	}
	const bool hasSel = !_document->selection().isEmpty();
	const auto &selCov = hasSel ? _document->selectionCoverage() : QImage();

	for (int y = dabRect.top(); y <= dabRect.bottom(); ++y) {
		auto *line = reinterpret_cast<QRgb*>(image->scanLine(y));
		const uchar *selLine = hasSel ? selCov.constScanLine(y) : nullptr;
		const double dy = y + 0.5 - doc.y();
		for (int x = dabRect.left(); x <= dabRect.right(); ++x) {
			const QRgb c = line[x];
			const int a = qAlpha(c);
			if (a == 0) {
				continue;
			}
			const double dx = x + 0.5 - doc.x();
			const double d = std::hypot(dx, dy) / radius;
			if (d >= 1.) {
				continue;
			}
			const double t = 1. - d;
			double w = t * t * (3. - 2. * t);
			if (selLine) {
				w *= selLine[x] / 255.;
			}
			if (w <= 1e-4) {
				continue;
			}
			const double invA = 1. / a;
			double r = std::clamp(qRed(c) * invA, 0., 1.);
			double g = std::clamp(qGreen(c) * invA, 0., 1.);
			double b = std::clamp(qBlue(c) * invA, 0., 1.);
			const double lum = 0.299 * r + 0.587 * g + 0.114 * b;
			double toneW = 1.;
			if (range == ToolSettings::ToneRange::Shadows) {
				toneW = std::clamp(1. - lum * 1.45, 0., 1.);
			} else if (range == ToolSettings::ToneRange::Midtones) {
				toneW = std::clamp(4. * lum * (1. - lum), 0., 1.);
			} else {
				toneW = std::clamp((lum - 0.3) * 1.45, 0., 1.);
			}
			const double s = w * exposure * 0.20 * (0.22 + 0.78 * toneW);
			if (burn) {
				const double factor = std::max(0., 1. - s);
				r *= factor;
				g *= factor;
				b *= factor;
			} else {
				r = std::clamp(r + (1. - r) * s * 0.75 + r * s * 0.35, 0., 1.);
				g = std::clamp(g + (1. - g) * s * 0.75 + g * s * 0.35, 0., 1.);
				b = std::clamp(b + (1. - b) * s * 0.75 + b * s * 0.35, 0., 1.);
			}
			line[x] = qRgba(
				std::clamp(int(std::lround(r * a)), 0, a),
				std::clamp(int(std::lround(g * a)), 0, a),
				std::clamp(int(std::lround(b * a)), 0, a),
				a);
		}
	}
	_retouchBounds = _retouchBounds.isEmpty() ? dabRect : _retouchBounds.united(dabRect);
	_document->repaint(dabRect);
}

void Canvas::finishDodgeBurn() {
	const auto target = _document->activeTarget();
	const auto area = _retouchBounds.intersected(_document->rect());
	if (!area.isEmpty() && !_retouchBefore.isNull()) {
		_document->pushPixels(
			target,
			area,
			_retouchBefore.copy(area),
			_settings->burnMode ? u"Burn"_q : u"Dodge"_q);
		markDirty(area);
	}
	_retouchBefore = QImage();
	_retouchBounds = QRect();
}

// --- Interactive Crop --------------------------------------------------------

namespace {

[[nodiscard]] double AspectValue(ToolSettings::CropAspect aspect) {
	using A = ToolSettings::CropAspect;
	switch (aspect) {
	case A::Free: return 0.;
	case A::Square1x1:
	case A::Sticker512: return 1.;
	case A::Portrait4x5: return 4. / 5.;
	case A::Wide16x9: return 16. / 9.;
	case A::Story9x16: return 9. / 16.;
	}
	return 0.;
}

} // namespace

void Canvas::beginCrop() {
	if (!_document) {
		return;
	}
	_crop = CropState();
	_crop.on = true;
	_crop.rect = QRectF(_document->rect());
	applyCropAspect();
	update();
}

void Canvas::applyCropAspect() {
	if (!_document || !_crop.on) {
		return;
	}
	const double aspect = AspectValue(_settings->cropAspect);
	if (aspect <= 0.) {
		update();
		return;
	}
	const auto bounds = QRectF(_document->rect());
	const auto base = (_crop.rect.width() >= 4. && _crop.rect.height() >= 4.)
		? _crop.rect.intersected(bounds)
		: bounds;
	double nw = base.width();
	double nh = nw / aspect;
	if (nh > base.height()) {
		nh = base.height();
		nw = nh * aspect;
	}
	const auto c = base.center();
	auto r = QRectF(c.x() - nw * 0.5, c.y() - nh * 0.5, nw, nh);
	if (r.left() < bounds.left()) r.moveLeft(bounds.left());
	if (r.top() < bounds.top()) r.moveTop(bounds.top());
	if (r.right() > bounds.right()) r.moveRight(bounds.right());
	if (r.bottom() > bounds.bottom()) r.moveBottom(bounds.bottom());
	_crop.rect = r.intersected(bounds);
	update();
}

void Canvas::commitCrop() {
	if (!_document || !_crop.on) {
		return;
	}
	const auto cropRect = _crop.rect.normalized().toAlignedRect().intersected(_document->rect());
	if (cropRect.isEmpty()) {
		cancelCrop();
		return;
	}
	const auto targetSize = (_settings->cropAspect == ToolSettings::CropAspect::Sticker512)
		? QSize(512, 512)
		: cropRect.size();
	if (cropRect == _document->rect() && targetSize == _document->size()) {
		return;
	}
	_document->transformImage(u"Crop"_q, targetSize, [=](const QImage &img) {
		auto cropped = img.copy(cropRect);
		if (cropped.size() != targetSize) {
			cropped = cropped.scaled(
				targetSize,
				Qt::IgnoreAspectRatio,
				Qt::SmoothTransformation);
		}
		return cropped;
	});
	_composite = Blank(_document->size());
	_dirty = _document->rect();
	_crop.rect = QRectF(_document->rect());
	fit();
	update();
}

void Canvas::cancelCrop() {
	_crop = CropState();
	if (_gesture == Gesture::Crop) {
		_gesture = Gesture::None;
	}
	updateCursor();
	update();
}

void Canvas::cropAction(CropAction action) {
	if (!_document) {
		return;
	}
	switch (action) {
	case CropAction::Apply:
		commitCrop();
		break;
	case CropAction::Cancel:
		cancelCrop();
		if (_settings->tool == Tool::Crop) {
			beginCrop();
		}
		break;
	case CropAction::Reset:
		_settings->cropAspect = ToolSettings::CropAspect::Free;
		beginCrop();
		break;
	case CropAction::AspectChanged:
		if (!_crop.on) {
			beginCrop();
		} else {
			applyCropAspect();
		}
		break;
	}
}

void Canvas::dragCrop(QPointF doc) {
	if (!_document || !_crop.on) {
		return;
	}
	const auto bounds = QRectF(_document->rect());
	const double aspect = AspectValue(_settings->cropAspect);
	const int h = _crop.handle;
	auto r = _crop.pressRect;
	const auto clampPt = [&](QPointF pt) {
		return QPointF(
			std::clamp(pt.x(), bounds.left(), bounds.right()),
			std::clamp(pt.y(), bounds.top(), bounds.bottom()));
	};
	if (h == 8) {
		const auto delta = doc - _pressDoc;
		r.translate(delta);
		if (r.left() < bounds.left()) r.moveLeft(bounds.left());
		if (r.top() < bounds.top()) r.moveTop(bounds.top());
		if (r.right() > bounds.right()) r.moveRight(bounds.right());
		if (r.bottom() > bounds.bottom()) r.moveBottom(bounds.bottom());
		_crop.rect = r;
		update();
		return;
	}
	if (h == 9) {
		const auto a = clampPt(_pressDoc);
		auto b = clampPt(doc);
		if (aspect > 0.) {
			const double dx = b.x() - a.x();
			const double dy = b.y() - a.y();
			double aw = std::abs(dx);
			double ah = aw / aspect;
			if (ah > std::abs(dy)) {
				ah = std::abs(dy);
				aw = ah * aspect;
			}
			b = QPointF(
				a.x() + ((dx >= 0.) ? aw : -aw),
				a.y() + ((dy >= 0.) ? ah : -ah));
		}
		_crop.rect = QRectF(a, b).normalized().intersected(bounds);
		update();
		return;
	}
	const auto pt = clampPt(doc);
	double x0 = r.left(), y0 = r.top(), x1 = r.right(), y1 = r.bottom();
	const bool left = (h == 0 || h == 3 || h == 7);
	const bool right = (h == 1 || h == 2 || h == 5);
	const bool top = (h == 0 || h == 1 || h == 4);
	const bool bottom = (h == 2 || h == 3 || h == 6);
	if (left) x0 = std::min(pt.x(), x1 - 4.);
	if (right) x1 = std::max(pt.x(), x0 + 4.);
	if (top) y0 = std::min(pt.y(), y1 - 4.);
	if (bottom) y1 = std::max(pt.y(), y0 + 4.);

	if (aspect > 0.) {
		double w = x1 - x0;
		double hh = y1 - y0;
		if (h < 4) {
			// Corner: keep opposite corner anchored.
			if (w / std::max(hh, 1.) > aspect) {
				w = hh * aspect;
			} else {
				hh = w / aspect;
			}
			if (left) x0 = x1 - w;
			else x1 = x0 + w;
			if (top) y0 = y1 - hh;
			else y1 = y0 + hh;
		} else if (left || right) {
			const double cy = (y0 + y1) * 0.5;
			hh = w / aspect;
			y0 = cy - hh * 0.5;
			y1 = cy + hh * 0.5;
			if (y0 < bounds.top() || y1 > bounds.bottom()) {
				const double maxH = 2. * std::min(cy - bounds.top(), bounds.bottom() - cy);
				hh = std::max(4., maxH);
				w = hh * aspect;
				y0 = cy - hh * 0.5;
				y1 = cy + hh * 0.5;
				if (left) x0 = x1 - w;
				else x1 = x0 + w;
			}
		} else if (top || bottom) {
			const double cx = (x0 + x1) * 0.5;
			w = hh * aspect;
			x0 = cx - w * 0.5;
			x1 = cx + w * 0.5;
			if (x0 < bounds.left() || x1 > bounds.right()) {
				const double maxW = 2. * std::min(cx - bounds.left(), bounds.right() - cx);
				w = std::max(4., maxW);
				hh = w / aspect;
				x0 = cx - w * 0.5;
				x1 = cx + w * 0.5;
				if (top) y0 = y1 - hh;
				else y1 = y0 + hh;
			}
		}
	}
	_crop.rect = QRectF(QPointF(x0, y0), QPointF(x1, y1)).normalized().intersected(bounds);
	update();
}

int Canvas::cropHandleAt(QPointF widget) const {
	if (!_crop.on) {
		return -1;
	}
	const auto transform = view();
	const auto &r = _crop.rect;
	const auto pts = std::array<QPointF, 8>{
		transform.map(r.topLeft()),
		transform.map(r.topRight()),
		transform.map(r.bottomRight()),
		transform.map(r.bottomLeft()),
		transform.map(QPointF(r.center().x(), r.top())),
		transform.map(QPointF(r.right(), r.center().y())),
		transform.map(QPointF(r.center().x(), r.bottom())),
		transform.map(QPointF(r.left(), r.center().y())),
	};
	const auto radius = Px(11);
	for (int i = 0; i != 8; ++i) {
		if (Length(pts[i] - widget) <= radius) {
			return i;
		}
	}
	const auto poly = QPolygonF{ pts[0], pts[1], pts[2], pts[3] };
	return poly.containsPoint(widget, Qt::OddEvenFill) ? 8 : 9;
}

void Canvas::updateCropCursor(QPointF widget) {
	const int h = cropHandleAt(widget);
	switch (h) {
	case 0:
	case 2: setCursor(Qt::SizeFDiagCursor); break;
	case 1:
	case 3: setCursor(Qt::SizeBDiagCursor); break;
	case 4:
	case 6: setCursor(Qt::SizeVerCursor); break;
	case 5:
	case 7: setCursor(Qt::SizeHorCursor); break;
	case 8: setCursor(Qt::SizeAllCursor); break;
	default: setCursor(Qt::CrossCursor); break;
	}
}

void Canvas::paintCrop(QPainter &p) {
	const auto transform = view();
	const auto &theme = CurrentTheme();
	const auto &r = _crop.rect;
	const auto poly = transform.map(QPolygonF(r));

	// Dimmed dark scrim outside the crop box.
	auto scrim = QPainterPath();
	scrim.setFillRule(Qt::OddEvenFill);
	scrim.addRect(QRectF(rect()));
	scrim.addPolygon(poly);
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(0, 0, 0, 150));
	p.drawPath(scrim);

	// Rule-of-thirds grid inside crop box.
	p.setPen(QPen(QColor(255, 255, 255, 110), 1.));
	for (int i = 1; i <= 2; ++i) {
		const double gx = r.left() + r.width() * (i / 3.);
		const double gy = r.top() + r.height() * (i / 3.);
		p.drawLine(transform.map(QPointF(gx, r.top())), transform.map(QPointF(gx, r.bottom())));
		p.drawLine(transform.map(QPointF(r.left(), gy)), transform.map(QPointF(r.right(), gy)));
	}

	// Crisp border + bright L-shaped corner brackets + edge bars.
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QColor(0, 0, 0, 140), 3.));
	p.drawPolygon(poly);
	p.setPen(QPen(QColor(255, 255, 255, 235), 1.4));
	p.drawPolygon(poly);

	const auto corners = std::array<QPointF, 4>{
		transform.map(r.topLeft()),
		transform.map(r.topRight()),
		transform.map(r.bottomRight()),
		transform.map(r.bottomLeft()),
	};
	const auto mids = std::array<QPointF, 4>{
		transform.map(QPointF(r.center().x(), r.top())),
		transform.map(QPointF(r.right(), r.center().y())),
		transform.map(QPointF(r.center().x(), r.bottom())),
		transform.map(QPointF(r.left(), r.center().y())),
	};
	const auto half = Px(5);
	p.setPen(QPen(theme.accent, 2.));
	p.setBrush(QColor(255, 255, 255));
	for (const auto &pt : corners) {
		p.drawRect(QRectF(pt - QPointF(half, half), QSizeF(half * 2, half * 2)));
	}
	for (const auto &pt : mids) {
		p.drawEllipse(pt, half * 0.8, half * 0.8);
	}

	// Live crop dimensions badge.
	const auto aligned = r.normalized().toAlignedRect();
	const auto label = (_settings->cropAspect == ToolSettings::CropAspect::Sticker512)
		? u"%1 × %2 → 512×512"_q.arg(aligned.width()).arg(aligned.height())
		: u"%1 × %2 px"_q.arg(aligned.width()).arg(aligned.height());
	p.setFont(st::semiboldFont->f);
	const auto bw = st::semiboldFont->width(label) + Px(16);
	const auto bh = Px(22);
	const auto topLeft = poly.boundingRect().topLeft();
	const auto badge = QRectF(
		std::clamp(topLeft.x(), double(Px(8)), std::max(double(Px(8)), double(width() - bw - Px(8)))),
		std::clamp(topLeft.y() - bh - Px(8), double(Px(8)), std::max(double(Px(8)), double(height() - bh - Px(8)))),
		bw,
		bh);
	p.setPen(QPen(theme.accent, 1.));
	p.setBrush(QColor(0x16, 0x16, 0x1b, 225));
	p.drawRoundedRect(badge, Px(5), Px(5));
	p.setPen(QColor(255, 255, 255));
	p.drawText(badge, Qt::AlignCenter, label);
}

// --- Sticker Guides ----------------------------------------------------------

void Canvas::paintStickerGuides(QPainter &p) {
	if (!_document) {
		return;
	}
	const auto transform = view();
	const auto docRect = QRectF(_document->rect());
	const auto safeMargin = 24.;
	const auto safeRect = docRect.marginsRemoved(
		{ safeMargin, safeMargin, safeMargin, safeMargin });

	// Subtle center crosshairs inside artboard.
	const auto cx = docRect.center().x();
	const auto cy = docRect.center().y();
	p.setPen(QPen(QColor(0x52, 0xa8, 0xff, 75), 1., Qt::DotLine));
	p.drawLine(transform.map(QPointF(cx, docRect.top())), transform.map(QPointF(cx, docRect.bottom())));
	p.drawLine(transform.map(QPointF(docRect.left(), cy)), transform.map(QPointF(docRect.right(), cy)));

	// Crisp 24px dashed safe-margin rectangle (double-stroked for visibility on light/dark art).
	if (safeRect.width() > 8. && safeRect.height() > 8.) {
		const auto safePoly = transform.map(QPolygonF(safeRect));
		p.setBrush(Qt::NoBrush);
		auto backPen = QPen(QColor(0, 0, 0, 120), 2.);
		backPen.setDashPattern({ 5., 4. });
		p.setPen(backPen);
		p.drawPolygon(safePoly);
		auto frontPen = QPen(QColor(0x52, 0xa8, 0xff, 210), 1.2);
		frontPen.setDashPattern({ 5., 4. });
		p.setPen(frontPen);
		p.drawPolygon(safePoly);
	}

	// Floating "512×512 Telegram Sticker" + live WebP file size pill in top-left corner.
	const auto dimText = u"%1×%2 Telegram Sticker"_q
		.arg(_document->size().width())
		.arg(_document->size().height());
	QString sizeText;
	QColor sizeColor = QColor(0x3d, 0xdc, 0x84); // green < 400 KB
	if (_stickerEstimatedBytes < 0) {
		sizeText = u"WebP: …"_q;
		sizeColor = QColor(0x98, 0x98, 0xa3);
	} else {
		const double kb = _stickerEstimatedBytes / 1024.0;
		sizeText = u"~%1 KB / 512 KB"_q.arg(int(std::ceil(kb)));
		if (_stickerEstimatedBytes > 512 * 1024) {
			sizeColor = QColor(0xff, 0x52, 0x60); // red over limit
		} else if (_stickerEstimatedBytes > 380 * 1024) {
			sizeColor = QColor(0xff, 0xb0, 0x20); // amber warning
		}
	}
	p.setFont(st::semiboldFont->f);
	const auto w1 = st::semiboldFont->width(dimText);
	const auto sep = u"  ·  "_q;
	const auto wSep = st::semiboldFont->width(sep);
	const auto w2 = st::semiboldFont->width(sizeText);
	const auto pill = QRectF(Px(10), Px(10), w1 + wSep + w2 + Px(24), Px(26));
	p.setPen(QPen(QColor(0x34, 0x34, 0x3c), 1.));
	p.setBrush(QColor(0x16, 0x16, 0x1b, 220));
	p.drawRoundedRect(pill, Px(6), Px(6));
	auto x = pill.left() + Px(12);
	p.setPen(QColor(0xe6, 0xe6, 0xeb));
	p.drawText(QRectF(x, pill.top(), w1, pill.height()), Qt::AlignVCenter | Qt::AlignLeft, dimText);
	x += w1;
	p.setPen(QColor(0x70, 0x70, 0x7c));
	p.drawText(QRectF(x, pill.top(), wSep, pill.height()), Qt::AlignVCenter | Qt::AlignLeft, sep);
	x += wSep;
	p.setPen(sizeColor);
	p.drawText(QRectF(x, pill.top(), w2, pill.height()), Qt::AlignVCenter | Qt::AlignLeft, sizeText);
}

void Canvas::mousePressEvent(QMouseEvent *e) {
	if (_tabletDown) {
		return;
	}
	press(e->position(), 1., e->button(), e->modifiers());
}

void Canvas::mouseMoveEvent(QMouseEvent *e) {
	if (_tabletDown) {
		return;
	}
	move(e->position(), 1., e->modifiers());
}

void Canvas::mouseReleaseEvent(QMouseEvent *e) {
	if (_tabletDown) {
		return;
	}
	if (e->button() == Qt::LeftButton || e->button() == Qt::MiddleButton) {
		release(e->position(), e->modifiers());
	}
}

void Canvas::mouseDoubleClickEvent(QMouseEvent *e) {
	if (e->button() == Qt::MiddleButton) {
		fit();
	}
}

void Canvas::tabletEvent(QTabletEvent *e) {
	const auto pressure = std::clamp(e->pressure(), 0.05, 1.);
	const auto eraserTip = e->pointerType() == QPointingDevice::PointerType::Eraser;
	switch (e->type()) {
	case QEvent::TabletPress:
		_tabletDown = true;
		if (eraserTip && _settings->tool == Tool::Brush && !_held) {
			_held = Tool::Eraser;
		}
		press(e->position(), pressure, e->button(), e->modifiers());
		break;
	case QEvent::TabletMove:
		move(e->position(), pressure, e->modifiers());
		break;
	case QEvent::TabletRelease:
		release(e->position(), e->modifiers());
		_tabletDown = false;
		if (eraserTip && _held == Tool::Eraser) {
			_held = std::nullopt;
		}
		break;
	default: break;
	}
	e->accept();
}

void Canvas::wheelEvent(QWheelEvent *e) {
	const auto pixel = e->pixelDelta();
	if (!pixel.isNull() && !(e->modifiers() & Qt::ControlModifier)) {
		// A touchpad: two fingers move the picture.
		const auto inverse = view().inverted();
		_center -= inverse.map(e->position() + QPointF(pixel))
			- inverse.map(e->position());
		_viewChanges.fire({});
		update();
		return;
	}
	const auto steps = e->angleDelta().y() / 120.;
	if (!steps) {
		return;
	}
	if (e->modifiers() & Qt::ShiftModifier) {
		rotateTo(_angle + steps * 15.);
	} else {
		zoomBy(std::pow(1.2, steps), e->position());
	}
}

void Canvas::leaveEventHook(QEvent *e) {
	_cursorInside = false;
	update();
}

bool Canvas::eventHook(QEvent *e) {
	if (e->type() == QEvent::NativeGesture) {
		const auto gesture = static_cast<QNativeGestureEvent*>(e);
		if (gesture->gestureType() == Qt::ZoomNativeGesture) {
			zoomBy(1. + gesture->value(), gesture->position());
			return true;
		} else if (gesture->gestureType() == Qt::RotateNativeGesture) {
			rotateTo(_angle + gesture->value());
			return true;
		}
	} else if (e->type() == QEvent::MouseButtonPress && _held == Tool::Hand) {
		// handled in press()
	}
	return RpWidget::eventHook(e);
}

} // namespace Xogram::Studio
