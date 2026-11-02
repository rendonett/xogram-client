// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/studio/studio_canvas.h"

#include "ui/painter.h"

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
		if (_document->selection().isEmpty()) {
			_antsTimer.cancel();
		} else if (!_antsTimer.isActive()) {
			_antsTimer.callEach(120);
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
	if (_gesture == Gesture::Paint) {
		_renderer.end();
		_strokePainter.reset();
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
	case Tool::Zoom: setCursor(Qt::SizeHorCursor); break;
	case Tool::Text: setCursor(Qt::IBeamCursor); break;
	default: setCursor(Qt::CrossCursor); break;
	}
}

void Canvas::markDirty(QRect rect) {
	if (!_document) {
		return;
	}
	rect = rect.adjusted(-2, -2, 2, 2).intersected(_document->rect());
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
	const auto &theme = CurrentTheme();
	const auto size = Px(8);
	const auto light = theme.dark ? QColor(0x5a, 0x5a, 0x5e) : QColor(0xff, 0xff, 0xff);
	const auto dark = theme.dark ? QColor(0x46, 0x46, 0x4a) : QColor(0xdd, 0xdd, 0xe0);
	if (tile.width() != size * 2 || tile.isNull()
		|| tile.toImage().pixelColor(0, 0) != light) {
		tile = QPixmap(size * 2, size * 2);
		tile.fill(light);
		auto q = QPainter(&tile);
		q.fillRect(0, 0, size, size, dark);
		q.fillRect(size, size, size, size, dark);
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
		_dirty = QRect();
	}
	const auto transform = view();
	const auto area = transform.map(QPolygonF(QRectF(_document->rect())));
	// A soft shadow under the sheet.
	{
		auto hq = PainterHighQualityEnabler(p);
		p.setBrush(Qt::NoBrush);
		for (auto i = 1; i <= 4; ++i) {
			p.setPen(QPen(QColor(0, 0, 0, theme.dark ? (36 - i * 7) : (20 - i * 4)), 2.));
			p.drawPolygon(area.translated(0, i * 1.5));
		}
	}
	paintChecker(p, area);
	p.save();
	p.setTransform(transform);
	p.setRenderHint(QPainter::SmoothPixmapTransform, _zoom < 2.);
	const auto visible = transform.inverted().mapRect(QRectF(e->rect()))
		.toAlignedRect()
		.adjusted(-1, -1, 1, 1)
		.intersected(_document->rect());
	if (!visible.isEmpty()) {
		p.drawImage(visible.topLeft(), _composite, visible);
	}
	p.restore();
	paintOverlays(p);
}

void Canvas::paintOverlays(QPainter &p) {
	auto hq = PainterHighQualityEnabler(p);
	const auto transform = view();
	const auto &theme = CurrentTheme();
	const auto rect = QRectF(_document->rect());

	// Symmetry axes and perspective guides.
	const auto &stroke = EditorExt::CurrentStroke();
	p.save();
	p.setClipRect(transform.mapRect(rect).toAlignedRect());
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
	if (!selection.isEmpty() && _gesture != Gesture::Move) {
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
		const auto path = shapePath(_pressDoc, _cursorDoc, _modifiers);
		p.save();
		p.setTransform(transform);
		if (_settings->shapeFill && tool != Tool::Line) {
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

	// The brush outline under the pointer.
	if (_cursorInside
		&& (tool == Tool::Brush || tool == Tool::Eraser)
		&& _gesture != Gesture::Pan
		&& _gesture != Gesture::Rotate) {
		const auto size = (tool == Tool::Eraser)
			? _settings->eraserSize
			: _settings->brushSize;
		const auto r = std::max(size * _zoom / 2., 1.5);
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
		if (tool == Tool::Brush || tool == Tool::Eraser) {
			const auto size = ((tool == Tool::Eraser)
				? _settings->eraserSize
				: _settings->brushSize) * _zoom / 2. + 4.;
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
	case Gesture::Pick:
		pick(doc);
		return;
	case Gesture::SelectLasso:
		if (Length(view().map(doc) - view().map(_lasso.currentPosition())) > 2.) {
			_lasso.lineTo(doc);
		}
		update();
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
	case Gesture::Gradient:
		if (_moved) {
			commitGradient(_pressDoc, doc);
		}
		break;
	case Gesture::Shape:
		if (_moved) {
			commitShape(_pressDoc, doc, modifiers);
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
	_strokeColor = eraser ? QColor(0, 0, 0) : settings.primary;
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
	const auto docRect = _document->rect();
	const auto source = _strokeBounds
		.marginsAdded({ margin, margin, margin, margin })
		.toAlignedRect()
		.intersected(docRect);
	if (!layer || source.isEmpty()) {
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
	const auto before = layer->image.copy(area);
	{
		auto p = QPainter(&layer->image);
		p.setRenderHint(QPainter::SmoothPixmapTransform);
		if (!_document->selection().isEmpty()) {
			p.setRenderHint(QPainter::Antialiasing);
			p.setClipPath(_document->selection());
		}
		auto mode = _eraser
			? QPainter::CompositionMode_DestinationOut
			: EditorExt::CompositionFor(_strokeBrush.blend);
		if (layer->alphaLocked && mode == QPainter::CompositionMode_SourceOver) {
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
	{
		auto q = QPainter(&_stroke);
		q.setCompositionMode(QPainter::CompositionMode_Clear);
		q.fillRect(source, Qt::transparent);
	}
	_document->pushPixels(
		layer->id,
		area,
		before,
		_eraser ? u"Eraser"_q : u"Brush"_q);
	markDirty(area);
}

void Canvas::fill(QPointF doc) {
	const auto layer = _document->active();
	if (!layer) {
		return;
	}
	const auto source = _settings->fillAllLayers
		? _document->flatten()
		: layer->image;
	auto result = EditorExt::FloodFill(
		source,
		doc.toPoint(),
		_settings->primary,
		_settings->fillTolerance,
		_settings->fillGrow);
	if (result.image.isNull()) {
		return;
	}
	const auto area = QRect(result.offset, result.image.size())
		.intersected(_document->rect());
	const auto before = layer->image.copy(area);
	{
		auto p = QPainter(&layer->image);
		if (!_document->selection().isEmpty()) {
			p.setRenderHint(QPainter::Antialiasing);
			p.setClipPath(_document->selection());
		}
		if (layer->alphaLocked) {
			p.setCompositionMode(QPainter::CompositionMode_SourceAtop);
		}
		p.drawImage(result.offset, result.image);
	}
	_document->pushPixels(layer->id, area, before, u"Fill"_q);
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
	if (!layer) {
		return;
	}
	const auto &settings = *_settings;
	auto end = settings.gradientToTransparent
		? settings.primary
		: settings.secondary;
	if (settings.gradientToTransparent) {
		end.setAlpha(0);
	}
	const auto &selection = _document->selection();
	const auto area = selection.isEmpty()
		? _document->rect()
		: selection.boundingRect().toAlignedRect().intersected(_document->rect());
	const auto before = layer->image.copy(area);
	{
		auto p = QPainter(&layer->image);
		p.setRenderHint(QPainter::Antialiasing);
		if (!selection.isEmpty()) {
			p.setClipPath(selection);
		}
		if (layer->alphaLocked) {
			p.setCompositionMode(QPainter::CompositionMode_SourceAtop);
		}
		if (settings.gradientRadial) {
			auto brush = QRadialGradient(from, Length(to - from));
			brush.setColorAt(0., settings.primary);
			brush.setColorAt(1., end);
			p.fillRect(area, brush);
		} else {
			auto brush = QLinearGradient(from, to);
			brush.setColorAt(0., settings.primary);
			brush.setColorAt(1., end);
			p.fillRect(area, brush);
		}
	}
	_document->pushPixels(layer->id, area, before, u"Gradient"_q);
	markDirty(area);
}

QPainterPath Canvas::shapePath(
		QPointF from,
		QPointF to,
		Qt::KeyboardModifiers mods) const {
	auto path = QPainterPath();
	const auto tool = currentTool();
	const auto square = (mods & Qt::ShiftModifier);
	if (tool == Tool::Line) {
		if (square) {
			const auto d = to - from;
			const auto angle = std::round(AngleOf(d) / 45.) * 45. * M_PI / 180.;
			to = from + QPointF(std::cos(angle), std::sin(angle)) * Length(d);
		}
		path.moveTo(from);
		path.lineTo(to);
		return path;
	}
	auto box = QRectF(from, to).normalized();
	if (square) {
		const auto side = std::max(box.width(), box.height());
		box = QRectF(
			from,
			QSizeF(
				(to.x() >= from.x()) ? side : -side,
				(to.y() >= from.y()) ? side : -side)).normalized();
	}
	if (tool == Tool::Ellipse) {
		path.addEllipse(box);
	} else {
		path.addRect(box);
	}
	return path;
}

void Canvas::commitShape(QPointF from, QPointF to, Qt::KeyboardModifiers mods) {
	const auto layer = _document->active();
	if (!layer) {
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
	const auto before = layer->image.copy(area);
	{
		auto p = QPainter(&layer->image);
		p.setRenderHint(QPainter::Antialiasing);
		if (!_document->selection().isEmpty()) {
			p.setClipPath(_document->selection());
		}
		if (layer->alphaLocked) {
			p.setCompositionMode(QPainter::CompositionMode_SourceAtop);
		}
		if (_settings->shapeFill && currentTool() != Tool::Line) {
			p.setPen(Qt::NoPen);
			p.setBrush(_settings->primary);
		} else {
			auto pen = QPen(_settings->primary, width);
			pen.setCapStyle(Qt::RoundCap);
			pen.setJoinStyle(Qt::RoundJoin);
			p.setPen(pen);
			p.setBrush(Qt::NoBrush);
		}
		p.drawPath(path);
	}
	_document->pushPixels(layer->id, area, before, u"Shape"_q);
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
		result.simplified(),
		path.isEmpty() ? u"Deselect"_q : u"Select"_q);
}

void Canvas::beginMove() {
	const auto layer = _document->active();
	if (!layer) {
		_gesture = Gesture::None;
		return;
	}
	const auto &selection = _document->selection();
	_floatingWhole = selection.isEmpty();
	if (_floatingWhole) {
		_floating = layer->image;
		_floatingFrom = QPoint();
		_cutout = QImage();
	} else {
		const auto bounds = selection.boundingRect().toAlignedRect()
			.intersected(_document->rect());
		_cutout = SelectionMask(selection, _document->size());
		_floating = layer->image.copy(bounds);
		auto p = QPainter(&_floating);
		p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
		p.drawImage(-bounds.topLeft(), _cutout);
		p.end();
		_floatingFrom = bounds.topLeft();
	}
	_floatingAt = _floatingFrom;
	_overlay = Overlay{
		.floating = &_floating,
		.floatingAt = _floatingAt,
		.hideActive = _floatingWhole,
		.cutout = _floatingWhole ? nullptr : &_cutout,
	};
	_overlayOn = true;
	_dirty = _document->rect();
}

void Canvas::commitMove() {
	_overlayOn = false;
	const auto layer = _document->active();
	const auto offset = _floatingAt - _floatingFrom;
	if (!layer || offset.isNull()) {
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
	const auto before = layer->image.copy(area);
	{
		auto p = QPainter(&layer->image);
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
	_document->pushPixels(layer->id, area, before, u"Move"_q);
	if (!_document->selection().isEmpty()) {
		_document->setSelection(
			_document->selection().translated(offset),
			u"Move selection"_q);
	}
	_floating = QImage();
	_cutout = QImage();
	_dirty = docRect;
	update();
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
