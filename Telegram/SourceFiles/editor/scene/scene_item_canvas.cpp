/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "editor/scene/scene_item_canvas.h"

#include "ui/painter.h"

#include "styles/style_editor.h"

#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QtWidgets/QApplication>
#include <QtMath>

namespace Editor {
namespace {

constexpr auto kMinPointDistanceBase = 2.0;
constexpr auto kMaxPointDistance = 15.0;
constexpr auto kSmoothingStrength = 0.5;
constexpr auto kSegmentOverlap = 3;
constexpr auto kOriginStartJumpRatio = 0.25;
constexpr auto kHalfStrength = kSmoothingStrength / 2.0;
constexpr auto kInvStrength = 1.0 - kSmoothingStrength;

[[nodiscard]] float64 PointDistance(const QPointF &a, const QPointF &b) {
	const auto dx = a.x() - b.x();
	const auto dy = a.y() - b.y();
	return std::sqrt(dx * dx + dy * dy);
}

[[nodiscard]] bool IsValidPoint(const QPointF &point) {
	return std::isfinite(point.x()) && std::isfinite(point.y());
}

} // namespace

ItemCanvas::ItemCanvas() {
	setAcceptedMouseButtons({});
}

void ItemCanvas::setCanvasRect(const QRectF &rect) {
	prepareGeometryChange();
	_canvasRect = rect;
	releasePixmap();
	update();
}

QRectF ItemCanvas::canvasRect() const {
	return _canvasRect.isNull() ? scene()->sceneRect() : _canvasRect;
}

QRectF ItemCanvas::drawableRect() const {
	return (_brushData.tool == Brush::Tool::Blur)
		? scene()->sceneRect()
		: canvasRect();
}

void ItemCanvas::releasePixmap() {
	_hq = nullptr;
	_p = nullptr;
	_pixmap = QPixmap();
}

void ItemCanvas::preparePixmap(const QRectF &canvas) {
	releasePixmap();
	_pixmapOrigin = canvas.topLeft();
	_pixmap = QPixmap(
		(canvas.size() * style::DevicePixelRatio()).toSize());
	_pixmap.setDevicePixelRatio(style::DevicePixelRatio());
	_pixmap.fill(Qt::transparent);

	_p = std::make_unique<QPainter>(&_pixmap);
	_hq = std::make_unique<PainterHighQualityEnabler>(*_p);
	_p->translate(-_pixmapOrigin);
	_p->setClipRect(drawableRect());
	_p->setPen(Qt::NoPen);
	_p->setBrush(_brushData.color);
}

void ItemCanvas::drawDot() {
	_contentRect &= drawableRect();
	preparePixmap(_contentRect);
	const auto &point = _currentStroke.front();
	const auto radius = strokeWidth(point.pressure) / 2.;
	_p->setBrush(strokeColor());
	_p->drawEllipse(point.pos, radius, radius);
	update(xogramMirrored(_contentRect));
}

void ItemCanvas::applyBrush(const QColor &color, float size, Brush::Tool tool) {
	_brushData.color = color;
	_brushData.size = size;
	_brushData.tool = tool;
	const auto width = strokeWidth(1.0);
	const auto extra = (tool == Brush::Tool::Arrow)
		? arrowHeadLength()
		: 0.;
	auto margin = width + extra;
	if (tool == Brush::Tool::Pen) {
		if (const auto custom = Xogram::EditorExt::ActiveBrush()) {
			margin = size * (custom->sizeScale * 0.75
				+ custom->scatter
				+ custom->glow * 1.5) + 4.;
		}
	}
	_brushMargins = QMarginsF(margin, margin, margin, margin);
}

QRectF ItemCanvas::boundingRect() const {
	return canvasRect();
}

void ItemCanvas::computeContentRect(const QPointF &p) {
	if (!scene() || !IsValidPoint(p)) {
		return;
	}
	const auto canvas = drawableRect();
	const auto contentLeft = std::max(canvas.left(), _contentRect.x());
	const auto contentTop = std::max(canvas.top(), _contentRect.y());
	const auto contentRight = contentLeft + _contentRect.width();
	const auto contentBottom = contentTop + _contentRect.height();
	_contentRect = QRectF(
		QPointF(
			std::clamp(
				p.x() - _brushMargins.left(),
				canvas.left(),
				contentLeft),
			std::clamp(
				p.y() - _brushMargins.top(),
				canvas.top(),
				contentTop)),
		QPointF(
			std::clamp(
				p.x() + _brushMargins.right(),
				std::min(contentRight, canvas.right()),
				canvas.right()),
			std::clamp(
				p.y() + _brushMargins.bottom(),
				std::min(contentBottom, canvas.bottom()),
				canvas.bottom())));
}

std::vector<ItemCanvas::StrokePoint> ItemCanvas::smoothStroke(
		const std::vector<StrokePoint> &points) const {
	if (points.size() < 4) {
		return points;
	}
	auto result = std::vector<StrokePoint>();
	result.reserve(points.size());
	result.push_back(points[0]);
	result.push_back(points[1]);
	for (auto i = 2; i < int(points.size()) - 1; ++i) {
		const auto &prev = points[i - 1].pos;
		const auto &curr = points[i].pos;
		const auto &next = points[i + 1].pos;
		const auto smoothed = curr * kInvStrength
			+ (prev + next) * kHalfStrength;
		result.push_back({
			.pos = smoothed,
			.pressure = points[i].pressure,
			.time = points[i].time,
		});
	}
	result.push_back(points.back());
	return result;
}

float64 ItemCanvas::strokeWidth(float64 pressure) const {
	auto width = _brushData.size * std::max(pressure, 0.08);
	if (_brushData.tool == Brush::Tool::Marker) {
		width *= st::photoEditorMarkerSizeMultiplier;
	} else if (_brushData.tool == Brush::Tool::Blur) {
		width *= st::photoEditorBlurSizeMultiplier;
	}
	return width;
}

QColor ItemCanvas::strokeColor() const {
	if (_brushData.tool == Brush::Tool::Eraser
		|| _brushData.tool == Brush::Tool::Blur) {
		return QColor(0, 0, 0, 255);
	}
	auto color = _brushData.color;
	if (_brushData.tool == Brush::Tool::Marker) {
		color.setAlphaF(color.alphaF() * st::photoEditorMarkerOpacity);
	}
	return color;
}

float64 ItemCanvas::arrowHeadLength() const {
	return _brushData.size * st::photoEditorArrowHeadLengthFactor;
}

void ItemCanvas::renderSegment(
		const std::vector<StrokePoint> &points,
		int startIdx) {
	if (points.size() < 2 || startIdx >= int(points.size()) - 1) {
		return;
	}
	if (!IsValidPoint(points.back().pos)) {
		return;
	}
	auto path = QPainterPath();
	const auto effectiveStart = std::max(0, startIdx);
	if (!IsValidPoint(points[effectiveStart].pos)) {
		return;
	}
	path.moveTo(points[effectiveStart].pos);
	for (auto i = effectiveStart; i < int(points.size()) - 1; ++i) {
		const auto &p0 = points[i].pos;
		const auto &p1 = points[i + 1].pos;
		if (!IsValidPoint(p0) || !IsValidPoint(p1)) {
			return;
		}
		const auto ctrl = (p0 + p1) / 2.0;
		if (!IsValidPoint(ctrl)) {
			return;
		}
		if (i == effectiveStart) {
			path.lineTo(ctrl);
		} else {
			path.quadTo(p0, ctrl);
		}
	}
	path.lineTo(points.back().pos);
	const auto count = points.size() - std::max(0, startIdx);
	const auto avgPressure = count > 0
		? std::accumulate(
			points.begin() + std::max(0, startIdx),
			points.end(),
			0.0,
			[](float64 sum, const StrokePoint &p) {
				return sum + p.pressure;
			}) / count
		: 1.0;
	const auto width = strokeWidth(avgPressure);
	auto stroker = QPainterPathStroker();
	stroker.setWidth(width);
	stroker.setCapStyle(Qt::RoundCap);
	stroker.setJoinStyle(Qt::RoundJoin);
	const auto outline = stroker.createStroke(path);
	const auto color = strokeColor();
	if (_brushData.tool == Brush::Tool::Marker) {
		_p->save();
		_p->setCompositionMode(QPainter::CompositionMode_Source);
		_p->fillPath(outline, color);
		_p->restore();
	} else {
		_p->fillPath(outline, color);
	}
	_rectToUpdate |= outline.boundingRect() + _brushMargins;
}

bool ItemCanvas::customBrushActive() const {
	return _custom.active();
}

void ItemCanvas::drawIncrementalStroke(int previousCount) {
	if (customBrushActive()) {
		for (; _customIndex < int(_currentStroke.size()); ++_customIndex) {
			const auto &point = _currentStroke[_customIndex];
			_rectToUpdate |= _custom.add(point.pos, point.time, point.pressure);
		}
		return;
	}
	if (_currentStroke.size() < 2) {
		return;
	}
	const auto first = std::max(0, previousCount - kSegmentOverlap);
	const auto startIdx = std::max(0, first - kSegmentOverlap);
	auto segment = std::vector<StrokePoint>(
		_currentStroke.begin() + startIdx,
		_currentStroke.end());
	if (segment.size() >= 4) {
		for (auto i = 0; i < 2; ++i) {
			segment = smoothStroke(segment);
		}
	}
	renderSegment(segment, first - startIdx);
}

void ItemCanvas::drawArrowHead() {
	if (_brushData.tool != Brush::Tool::Arrow) {
		return;
	}
	if (_currentStroke.size() < 2) {
		return;
	}
	const auto tip = _currentStroke.back().pos;
	const auto minDistance = _brushData.size
		* st::photoEditorArrowHeadMinDistanceFactor;
	auto base = _currentStroke.front().pos;
	for (auto i = int(_currentStroke.size()) - 2; i >= 0; --i) {
		const auto &p = _currentStroke[i].pos;
		if (PointDistance(tip, p) >= minDistance) {
			base = p;
			break;
		}
	}
	auto direction = tip - base;
	const auto length = std::sqrt(
		direction.x() * direction.x()
			+ direction.y() * direction.y());
	if (length <= 0.) {
		return;
	}
	direction /= length;
	const auto angle = qDegreesToRadians(
		float64(st::photoEditorArrowHeadAngleDegrees));
	const auto sinA = std::sin(angle);
	const auto cosA = std::cos(angle);
	const auto rotate = [&](const QPointF &v, float64 s, float64 c) {
		return QPointF(v.x() * c - v.y() * s, v.x() * s + v.y() * c);
	};
	const auto headLength = arrowHeadLength();
	const auto left = tip - rotate(direction, sinA, cosA) * headLength;
	const auto right = tip - rotate(direction, -sinA, cosA) * headLength;

	auto arrow = QPainterPath();
	arrow.moveTo(tip);
	arrow.lineTo(left);
	arrow.moveTo(tip);
	arrow.lineTo(right);
	auto stroker = QPainterPathStroker();
	stroker.setWidth(strokeWidth(_currentStroke.back().pressure));
	stroker.setCapStyle(Qt::RoundCap);
	stroker.setJoinStyle(Qt::RoundJoin);
	const auto outline = stroker.createStroke(arrow);
	_p->fillPath(outline, strokeColor());
	_rectToUpdate |= outline.boundingRect() + _brushMargins;
	computeContentRect(left);
	computeContentRect(right);
}

void ItemCanvas::addStrokePoint(const QPointF &point, int64 time) {
	if (!IsValidPoint(point)) {
		return;
	}
	const auto pressure = Xogram::EditorExt::CurrentPressure();
	if ((_currentStroke.size() == 1)
		&& (_currentStroke.front().pos == QPointF())
		&& (point != QPointF())) {
		if (const auto currentScene = scene()) {
			const auto size = currentScene->sceneRect().size();
			const auto maxStartJump = std::max(size.width(), size.height())
				* kOriginStartJumpRatio;
			if (PointDistance(_currentStroke.front().pos, point)
				> maxStartJump) {
				_currentStroke.front() = {
					.pos = point,
					.pressure = pressure,
					.time = time,
				};
				_lastPointTime = time;
				_contentRect = QRectF(point, point) + _brushMargins;
				return;
			}
		}
	}
	if (!_currentStroke.empty()) {
		const auto distance = PointDistance(
			point,
			_currentStroke.back().pos);
		const auto minDistance = (_zoom > 1.0)
			? (kMinPointDistanceBase / _zoom)
			: (kMinPointDistanceBase * _zoom);
		if (distance < minDistance) {
			return;
		}
		const auto maxDistance = (_zoom > 1.0)
			? (kMaxPointDistance / _zoom)
			: kMaxPointDistance;
		if (distance > maxDistance) {
			const auto steps = int(std::ceil(distance / maxDistance));
			const auto lastPos = _currentStroke.back().pos;
			const auto lastPressure = _currentStroke.back().pressure;
			for (auto i = 1; i < steps; ++i) {
				const auto t = float64(i) / steps;
				const auto interpolated = lastPos * (1.0 - t) + point * t;
				const auto interpTime = _lastPointTime
					+ int64((time - _lastPointTime) * t);
				_currentStroke.push_back({
					.pos = interpolated,
					.pressure = lastPressure * (1.0 - t) + pressure * t,
					.time = interpTime,
				});
			}
		}
	}
	_currentStroke.push_back({
		.pos = point,
		.pressure = pressure,
		.time = time,
	});
	_lastPointTime = time;
	computeContentRect(point);
}

void ItemCanvas::handleMousePressEvent(
		not_null<QGraphicsSceneMouseEvent*> e,
		bool allowDot) {
	const auto point = e->scenePos();
	if (!IsValidPoint(point)) {
		_drawing = false;
		return;
	}
	_rectToUpdate = QRectF();
	_contentRect = QRectF();
	_currentStroke.clear();
	_lastPointTime = 0;
	const auto now = crl::now();
	addStrokePoint(point, now);
	_contentRect = QRectF(point, point) + _brushMargins;
	_drawing = true;
	_stabilizer.begin(point, _zoom);
	if (const auto current = scene()) {
		_snap.begin(point, current->sceneRect(), _zoom);
	}
	_symmetry = scene()
		? Xogram::EditorExt::SymmetryTransforms(scene()->sceneRect())
		: std::vector<QTransform>();
	_customBrush = std::nullopt;
	if (_brushData.tool == Brush::Tool::Pen) {
		if (const auto custom = Xogram::EditorExt::ActiveBrush()) {
			_customBrush = *custom;
		}
	}
	_dot = allowDot
		&& !_customBrush
		&& (e->button() == Qt::LeftButton)
		&& (_brushData.tool == Brush::Tool::Pen
			|| _brushData.tool == Brush::Tool::Marker);
	_dragging = _dot;
	if (_dot) {
		drawDot();
	} else {
		preparePixmap(canvasRect());
	}
	if (_customBrush) {
		_custom.begin(
			_p.get(),
			*_customBrush,
			_brushData.color,
			_brushData.size,
			point,
			now);
		_customIndex = 1;
	}
}

void ItemCanvas::handleMouseMoveEvent(
		not_null<QGraphicsSceneMouseEvent*> e) {
	if (!_drawing) {
		return;
	}
	if (!_dragging) {
		const auto delta = e->screenPos()
			- e->buttonDownScreenPos(Qt::LeftButton);
		if (delta.manhattanLength() < QApplication::startDragDistance()) {
			return;
		}
		_dragging = true;
	}
	if (!IsValidPoint(e->scenePos())) {
		return;
	}
	const auto snapped = _snap.add(e->scenePos());
	if (!snapped) {
		return;
	}
	const auto filtered = _stabilizer.add(*snapped);
	if (!filtered) {
		return;
	}
	const auto scenePos = *filtered;
	const auto count = _currentStroke.size();
	const auto previous = _contentRect;
	addStrokePoint(scenePos, crl::now());
	if (_currentStroke.size() == count) {
		if (_dot && previous != _contentRect) {
			update(xogramMirrored(previous));
			drawDot();
		}
		return;
	}
	if (_dot) {
		_dot = false;
		preparePixmap(canvasRect());
	}
	drawIncrementalStroke(int(count));
	update(xogramMirrored(_rectToUpdate));
}

void ItemCanvas::handleMouseReleaseEvent(
		not_null<QGraphicsSceneMouseEvent*> e) {
	if (!_drawing) {
		return;
	}
	_drawing = false;
	const auto previousCount = _currentStroke.size();
	if (_dragging) {
		const auto now = crl::now();
		for (const auto &point : _stabilizer.finish()) {
			addStrokePoint(point, now);
		}
	} else {
		(void)_stabilizer.finish();
	}
	if (_currentStroke.size() > previousCount) {
		if (_dot) {
			_dot = false;
			preparePixmap(canvasRect());
		}
		drawIncrementalStroke(int(previousCount));
	}
	drawArrowHead();
	const auto custom = customBrushActive();
	if (custom) {
		_rectToUpdate |= _custom.finishSingle(); // a click stamps once
	}
	if (!_rectToUpdate.isEmpty()) {
		update(xogramMirrored(_rectToUpdate));
	}
	if ((_dot || (_currentStroke.size() >= 2) || custom) && _contentRect.isValid()) {
		const auto local = _contentRect.translated(-_pixmapOrigin);
		const auto scaledContentRect = QRectF(
			local.x() * style::DevicePixelRatio(),
			local.y() * style::DevicePixelRatio(),
			local.width() * style::DevicePixelRatio(),
			local.height() * style::DevicePixelRatio());
		auto pixmap = _pixmap.copy(scaledContentRect.toRect());
		auto composition = QPainter::CompositionMode_SourceOver;
		if (custom && _customBrush) {
			pixmap = Xogram::EditorExt::StrokeRenderer::Finalize(
				std::move(pixmap),
				*_customBrush,
				_brushData.color,
				_brushData.size);
			composition = Xogram::EditorExt::CompositionFor(
				_customBrush->blend);
		}
		auto position = _contentRect.topLeft();
		if (!_symmetry.empty()) {
			pixmap = xogramMirror(std::move(pixmap), position);
		}
		_grabContentRequests.fire({
			.pixmap = std::move(pixmap),
			.position = position,
			.clear = (_brushData.tool == Brush::Tool::Eraser),
			.blur = (_brushData.tool == Brush::Tool::Blur),
			.composition = composition,
		});
	}
	const auto finalUpdate = _dot ? xogramMirrored(_contentRect) : QRectF();
	_custom.end();
	_customBrush = std::nullopt;
	_currentStroke.clear();
	_lastPointTime = 0;
	_currentPath = QPainterPath();
	_symmetry.clear();
	releasePixmap();
	update(finalUpdate);
}

QRectF ItemCanvas::xogramMirrored(QRectF rect) const {
	auto result = rect;
	for (const auto &transform : _symmetry) {
		result |= transform.mapRect(rect);
	}
	return result;
}

QPixmap ItemCanvas::xogramMirror(QPixmap piece, QPointF &position) const {
	const auto ratio = style::DevicePixelRatio();
	const auto source = QRectF(position, piece.size() / double(ratio));
	auto area = xogramMirrored(source);
	if (const auto current = scene()) {
		area &= current->sceneRect();
	}
	area = QRectF(area.toAlignedRect());
	if (area.isEmpty()) {
		return piece;
	}
	auto result = QPixmap((area.size() * ratio).toSize());
	result.setDevicePixelRatio(ratio);
	result.fill(Qt::transparent);
	auto p = QPainter(&result);
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	const auto origin = QTransform::fromTranslate(-area.x(), -area.y());
	p.setTransform(origin);
	p.drawPixmap(source.topLeft(), piece);
	for (const auto &transform : _symmetry) {
		p.setTransform(transform * origin);
		p.drawPixmap(source.topLeft(), piece);
	}
	p.end();
	position = area.topLeft();
	return result;
}

void ItemCanvas::paint(
		QPainter *p,
		const QStyleOptionGraphicsItem *,
		QWidget *) {
	p->fillRect(_rectToUpdate, Qt::transparent);
	// xogram: the copies of a symmetric stroke.
	for (const auto &transform : _symmetry) {
		p->save();
		p->setTransform(transform, true);
		p->setRenderHint(QPainter::SmoothPixmapTransform);
		xogramPaintPixmap(p);
		p->restore();
	}
	xogramPaintPixmap(p);
	_rectToUpdate = QRectF();
}

void ItemCanvas::xogramPaintPixmap(QPainter *p) {
	const auto origin = _pixmapOrigin;
	if (_brushData.tool == Brush::Tool::Eraser) {
		p->save();
		p->setOpacity(st::photoEditorEraserPreviewOpacity);
		p->drawPixmap(origin, _pixmap);
		p->restore();
	} else if (_brushData.tool == Brush::Tool::Blur) {
		p->save();
		p->setOpacity(st::photoEditorBlurPreviewOpacity);
		p->drawPixmap(origin, _pixmap);
		p->restore();
	} else if (_customBrush) {
		p->save();
		p->setOpacity(_customBrush->opacity);
		p->setCompositionMode(
			Xogram::EditorExt::CompositionFor(_customBrush->blend));
		p->drawPixmap(origin, _pixmap);
		p->restore();
	} else {
		p->drawPixmap(origin, _pixmap);
	}
}

rpl::producer<ItemCanvas::Content> ItemCanvas::grabContentRequests() const {
	return _grabContentRequests.events();
}

bool ItemCanvas::collidesWithItem(
		const QGraphicsItem *,
		Qt::ItemSelectionMode) const {
	return false;
}

bool ItemCanvas::collidesWithPath(
		const QPainterPath &,
		Qt::ItemSelectionMode) const {
	return false;
}

void ItemCanvas::cancelDrawing() {
	(void)_stabilizer.finish();
	_symmetry.clear();
	_custom.end();
	_customBrush = std::nullopt;
	_drawing = false;
	_dragging = false;
	_currentStroke.clear();
	_lastPointTime = 0;
	_currentPath = QPainterPath();
	_contentRect = QRectF();
	releasePixmap();
	update();
}

void ItemCanvas::updateZoom(float64 zoom) {
	_zoom = zoom;
}

ItemCanvas::~ItemCanvas() {
	_hq = nullptr;
	_p = nullptr;
}

} // namespace Editor
