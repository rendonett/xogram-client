// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/editor/tools.h"

#include "editor/scene/scene_item_line.h"
#include "xogram/editor/layers.h"
#include "xogram/editor/text_look.h"

#include <QtCore/QDir>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtGui/QKeyEvent>
#include <QtGui/QPainter>
#include <QtWidgets/QGraphicsScene>
#include <QtWidgets/QGraphicsSceneMouseEvent>
#include <QtWidgets/QGraphicsView>

#include <cmath>

namespace Xogram::EditorExt {
namespace {

struct State {
	rpl::variable<CanvasTool> tool = CanvasTool::None;
	FillSettings fill;
	GridSettings grid;
	GradientSettings gradient;
	StrokeSettings stroke;
	rpl::event_stream<> gridChanges;
	rpl::event_stream<> strokeChanges;
	bool loaded = false;
};

State &S() {
	static auto result = State();
	return result;
}

std::vector<CanvasTools*> &Instances() {
	static auto result = std::vector<CanvasTools*>();
	return result;
}

[[nodiscard]] double Px(double value) {
	return value * style::Scale() / 100.;
}

[[nodiscard]] QString SettingsPath() {
	return cWorkingDir() + u"xogram/editor_tools.json"_q;
}

[[nodiscard]] double Length(QPointF point) {
	return std::hypot(point.x(), point.y());
}

[[nodiscard]] double Angle(QPointF point) {
	return std::atan2(point.y(), point.x()) * 180. / M_PI;
}

[[nodiscard]] QColor WithAlpha(QColor color, double alpha) {
	color.setAlphaF(std::clamp(alpha, 0., 1.));
	return color;
}

[[nodiscard]] QColor Accent() {
	return QColor(0x4d, 0x9c, 0xff);
}

[[nodiscard]] QString StabilizerId(StrokeSettings::Stabilizer value) {
	switch (value) {
	case StrokeSettings::Stabilizer::Smooth: return u"smooth"_q;
	case StrokeSettings::Stabilizer::Rope: return u"rope"_q;
	case StrokeSettings::Stabilizer::Off: break;
	}
	return u"off"_q;
}

[[nodiscard]] QString SymmetryId(StrokeSettings::Symmetry value) {
	using Symmetry = StrokeSettings::Symmetry;
	switch (value) {
	case Symmetry::Vertical: return u"vertical"_q;
	case Symmetry::Horizontal: return u"horizontal"_q;
	case Symmetry::Quad: return u"quad"_q;
	case Symmetry::Radial: return u"radial"_q;
	case Symmetry::Kaleido: return u"kaleido"_q;
	case Symmetry::Off: break;
	}
	return u"off"_q;
}

} // namespace

CanvasTool CurrentCanvasTool() {
	return S().tool.current();
}

void SetCanvasTool(CanvasTool tool) {
	S().tool = tool;
}

rpl::producer<CanvasTool> CanvasToolValue() {
	return S().tool.value();
}

FillSettings &CurrentFill() {
	LoadToolSettings();
	return S().fill;
}

GridSettings &CurrentGrid() {
	LoadToolSettings();
	return S().grid;
}

void NotifyGridChanged() {
	S().gridChanges.fire({});
}

rpl::producer<> GridChanges() {
	return S().gridChanges.events();
}

GradientSettings &CurrentGradient() {
	LoadToolSettings();
	return S().gradient;
}

StrokeSettings &CurrentStroke() {
	LoadToolSettings();
	return S().stroke;
}

void NotifyStrokeChanged() {
	S().strokeChanges.fire({});
}

rpl::producer<> StrokeChanges() {
	return S().strokeChanges.events();
}

std::vector<QTransform> SymmetryTransforms(QRectF canvas) {
	using Symmetry = StrokeSettings::Symmetry;
	const auto &stroke = CurrentStroke();
	const auto c = canvas.center();
	const auto around = [&](QTransform t) {
		return QTransform::fromTranslate(-c.x(), -c.y())
			* t
			* QTransform::fromTranslate(c.x(), c.y());
	};
	auto result = std::vector<QTransform>();
	switch (stroke.symmetry) {
	case Symmetry::Off: break;
	case Symmetry::Vertical:
		result.push_back(around(QTransform::fromScale(-1, 1)));
		break;
	case Symmetry::Horizontal:
		result.push_back(around(QTransform::fromScale(1, -1)));
		break;
	case Symmetry::Quad:
		result.push_back(around(QTransform::fromScale(-1, 1)));
		result.push_back(around(QTransform::fromScale(1, -1)));
		result.push_back(around(QTransform::fromScale(-1, -1)));
		break;
	case Symmetry::Radial:
	case Symmetry::Kaleido: {
		const auto rays = std::clamp(stroke.rays, 2, 24);
		const auto mirror = (stroke.symmetry == Symmetry::Kaleido);
		for (auto i = 0; i != rays; ++i) {
			const auto rotate = QTransform().rotate(360. * i / rays);
			if (i) {
				result.push_back(around(rotate));
			}
			if (mirror) {
				result.push_back(around(QTransform::fromScale(-1, 1) * rotate));
			}
		}
	} break;
	}
	return result;
}

std::vector<QPointF> VanishingPoints(QRectF canvas) {
	using Perspective = StrokeSettings::Perspective;
	const auto &stroke = CurrentStroke();
	const auto map = [&](QPointF relative) {
		return QPointF(
			canvas.x() + relative.x() * canvas.width(),
			canvas.y() + relative.y() * canvas.height());
	};
	switch (stroke.perspective) {
	case Perspective::Off: return {};
	case Perspective::One: return { map(stroke.vp1) };
	case Perspective::Two: return { map(stroke.vp1), map(stroke.vp2) };
	}
	return {};
}

void PerspectiveSnap::begin(QPointF start, QRectF canvas, double zoom) {
	using Perspective = StrokeSettings::Perspective;
	const auto &stroke = CurrentStroke();
	_active = stroke.snap && (stroke.perspective != Perspective::Off);
	_decided = false;
	_start = start;
	_threshold = Px(8) / std::max(zoom, 0.01);
	_directions.clear();
	if (!_active) {
		return;
	}
	for (const auto &point : VanishingPoints(canvas)) {
		const auto d = point - start;
		const auto length = Length(d);
		if (length > 0.5) {
			_directions.push_back(d / length);
		}
	}
	// Lines that stay parallel: verticals always, horizontals in one point.
	_directions.push_back(QPointF(0., 1.));
	if (stroke.perspective == Perspective::One) {
		_directions.push_back(QPointF(1., 0.));
	}
}

std::optional<QPointF> PerspectiveSnap::add(QPointF point) {
	if (!_active) {
		return point;
	}
	const auto delta = point - _start;
	if (!_decided) {
		const auto length = Length(delta);
		if (length < _threshold) {
			return std::nullopt; // not sure of the direction yet
		}
		auto best = 0.;
		for (const auto &direction : _directions) {
			const auto cosine = std::abs(
				(delta.x() * direction.x() + delta.y() * direction.y())
				/ length);
			if (cosine > best) {
				best = cosine;
				_direction = direction;
			}
		}
		_decided = true;
	}
	const auto along = delta.x() * _direction.x() + delta.y() * _direction.y();
	return _start + _direction * along;
}

void Stabilizer::begin(QPointF point, double zoom) {
	const auto &stroke = CurrentStroke();
	_mode = stroke.stabilizer;
	_window.assign(1, point);
	_brush = _last = point;
	const auto strength = std::clamp(stroke.strength, 0, 100);
	_size = 1 + strength * 3 / 10; // up to 31 points
	// The string length is in screen pixels, so it feels the same zoomed.
	_radius = Px(4. + strength * 0.8) / std::max(zoom, 0.01);
}

std::optional<QPointF> Stabilizer::add(QPointF point) {
	_last = point;
	switch (_mode) {
	case StrokeSettings::Stabilizer::Off: return point;
	case StrokeSettings::Stabilizer::Smooth: {
		_window.push_back(point);
		if (int(_window.size()) > _size) {
			_window.erase(_window.begin());
		}
		// Newer points weigh more, so the brush doesn't lag too much.
		auto sum = QPointF();
		auto weights = 0.;
		for (auto i = 0; i != int(_window.size()); ++i) {
			const auto weight = 1. + i;
			sum += _window[i] * weight;
			weights += weight;
		}
		_brush = sum / weights;
		return _brush;
	}
	case StrokeSettings::Stabilizer::Rope: {
		const auto delta = point - _brush;
		const auto distance = Length(delta);
		if (distance <= _radius) {
			return std::nullopt;
		}
		_brush += delta * (1. - _radius / distance);
		return _brush;
	}
	}
	return point;
}

std::vector<QPointF> Stabilizer::finish() {
	auto result = std::vector<QPointF>();
	if (_mode == StrokeSettings::Stabilizer::Smooth) {
		// Let the average catch up with where the pen stopped.
		for (auto i = 1; i < int(_window.size()); ++i) {
			if (const auto point = add(_last)) {
				result.push_back(*point);
			}
		}
		if (Length(_brush - _last) > 0.5) {
			result.push_back(_last);
		}
	}
	_mode = StrokeSettings::Stabilizer::Off;
	_window.clear();
	return result;
}

void LoadToolSettings() {
	auto &s = S();
	if (s.loaded) {
		return;
	}
	s.loaded = true;
	auto file = QFile(SettingsPath());
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto object = QJsonDocument::fromJson(file.readAll()).object();
	const auto fill = object.value(u"fill"_q).toObject();
	s.fill.tolerance = std::clamp(
		fill.value(u"tolerance"_q).toInt(s.fill.tolerance),
		0,
		255);
	s.fill.grow = std::clamp(fill.value(u"grow"_q).toInt(s.fill.grow), 0, 8);
	s.fill.allLayers = fill.value(u"all_layers"_q).toBool(s.fill.allLayers);
	const auto grid = object.value(u"grid"_q).toObject();
	const auto style = grid.value(u"style"_q).toString();
	s.grid.style = (style == u"lines"_q)
		? GridSettings::Style::Lines
		: (style == u"dots"_q)
		? GridSettings::Style::Dots
		: GridSettings::Style::Off;
	s.grid.step = std::clamp(grid.value(u"step"_q).toInt(s.grid.step), 10, 400);
	s.grid.thirds = grid.value(u"thirds"_q).toBool(s.grid.thirds);
	const auto stroke = object.value(u"stroke"_q).toObject();
	const auto stabilizer = stroke.value(u"stabilizer"_q).toString();
	using Stabilizer = StrokeSettings::Stabilizer;
	s.stroke.stabilizer = (stabilizer == u"smooth"_q)
		? Stabilizer::Smooth
		: (stabilizer == u"rope"_q)
		? Stabilizer::Rope
		: Stabilizer::Off;
	s.stroke.strength = std::clamp(
		stroke.value(u"strength"_q).toInt(s.stroke.strength),
		0,
		100);
	const auto symmetry = stroke.value(u"symmetry"_q).toString();
	using Symmetry = StrokeSettings::Symmetry;
	s.stroke.symmetry = (symmetry == u"vertical"_q)
		? Symmetry::Vertical
		: (symmetry == u"horizontal"_q)
		? Symmetry::Horizontal
		: (symmetry == u"quad"_q)
		? Symmetry::Quad
		: (symmetry == u"radial"_q)
		? Symmetry::Radial
		: (symmetry == u"kaleido"_q)
		? Symmetry::Kaleido
		: Symmetry::Off;
	s.stroke.rays = std::clamp(
		stroke.value(u"rays"_q).toInt(s.stroke.rays),
		2,
		24);
	const auto perspective = object.value(u"perspective"_q).toObject();
	const auto mode = perspective.value(u"mode"_q).toString();
	s.stroke.perspective = (mode == u"one"_q)
		? StrokeSettings::Perspective::One
		: (mode == u"two"_q)
		? StrokeSettings::Perspective::Two
		: StrokeSettings::Perspective::Off;
	s.stroke.snap = perspective.value(u"snap"_q).toBool(s.stroke.snap);
	const auto point = [&](const QString &key, QPointF fallback) {
		const auto value = perspective.value(key).toObject();
		return value.isEmpty()
			? fallback
			: QPointF(
				std::clamp(value.value(u"x"_q).toDouble(), -5., 6.),
				std::clamp(value.value(u"y"_q).toDouble(), -5., 6.));
	};
	s.stroke.vp1 = point(u"vp1"_q, s.stroke.vp1);
	s.stroke.vp2 = point(u"vp2"_q, s.stroke.vp2);
	const auto gradient = object.value(u"gradient"_q).toObject();
	s.gradient.radial = gradient.value(u"radial"_q).toBool(s.gradient.radial);
	s.gradient.toTransparent = gradient.value(u"to_transparent"_q).toBool(
		s.gradient.toTransparent);
}

void SaveToolSettings() {
	const auto &s = S();
	const auto style = (s.grid.style == GridSettings::Style::Lines)
		? u"lines"_q
		: (s.grid.style == GridSettings::Style::Dots)
		? u"dots"_q
		: u"off"_q;
	const auto object = QJsonObject{
		{ u"fill"_q, QJsonObject{
			{ u"tolerance"_q, s.fill.tolerance },
			{ u"grow"_q, s.fill.grow },
			{ u"all_layers"_q, s.fill.allLayers },
		} },
		{ u"grid"_q, QJsonObject{
			{ u"style"_q, style },
			{ u"step"_q, s.grid.step },
			{ u"thirds"_q, s.grid.thirds },
		} },
		{ u"perspective"_q, QJsonObject{
			{ u"mode"_q, (s.stroke.perspective
				== StrokeSettings::Perspective::One)
				? u"one"_q
				: (s.stroke.perspective == StrokeSettings::Perspective::Two)
				? u"two"_q
				: u"off"_q },
			{ u"snap"_q, s.stroke.snap },
			{ u"vp1"_q, QJsonObject{
				{ u"x"_q, s.stroke.vp1.x() },
				{ u"y"_q, s.stroke.vp1.y() },
			} },
			{ u"vp2"_q, QJsonObject{
				{ u"x"_q, s.stroke.vp2.x() },
				{ u"y"_q, s.stroke.vp2.y() },
			} },
		} },
		{ u"gradient"_q, QJsonObject{
			{ u"radial"_q, s.gradient.radial },
			{ u"to_transparent"_q, s.gradient.toTransparent },
		} },
		{ u"stroke"_q, QJsonObject{
			{ u"stabilizer"_q, StabilizerId(s.stroke.stabilizer) },
			{ u"strength"_q, s.stroke.strength },
			{ u"symmetry"_q, SymmetryId(s.stroke.symmetry) },
			{ u"rays"_q, s.stroke.rays },
		} },
	};
	QDir().mkpath(cWorkingDir() + u"xogram"_q);
	auto file = QSaveFile(SettingsPath());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(object).toJson());
		file.commit();
	}
}

FillResult FloodFill(
		const QImage &source,
		QPoint seed,
		QColor color,
		int tolerance,
		int grow) {
	const auto image = (source.format() == QImage::Format_ARGB32_Premultiplied)
		? source
		: source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	const auto w = image.width();
	const auto h = image.height();
	if (!QRect(0, 0, w, h).contains(seed)) {
		return {};
	}
	const auto pixels = reinterpret_cast<const uint32*>(image.constBits());
	const auto stride = image.bytesPerLine() / 4;
	const auto at = [&](int x, int y) { return pixels[y * stride + x]; };
	const auto target = at(seed.x(), seed.y());
	const auto similar = [&](uint32 value) {
		if (value == target) {
			return true;
		}
		for (auto shift = 0; shift != 32; shift += 8) {
			const auto a = int((value >> shift) & 0xFF);
			const auto b = int((target >> shift) & 0xFF);
			if (std::abs(a - b) > tolerance) {
				return false;
			}
		}
		return true;
	};

	// Scanline fill into a mask.
	auto mask = std::vector<uchar>(size_t(w) * h, 0);
	auto stack = std::vector<QPoint>{ seed };
	auto left = w, top = h, right = -1, bottom = -1;
	while (!stack.empty()) {
		const auto point = stack.back();
		stack.pop_back();
		const auto y = point.y();
		auto x = point.x();
		if (mask[size_t(y) * w + x] || !similar(at(x, y))) {
			continue;
		}
		while (x > 0
			&& !mask[size_t(y) * w + x - 1]
			&& similar(at(x - 1, y))) {
			--x;
		}
		auto aboveOpen = false;
		auto belowOpen = false;
		const auto from = x;
		for (; x < w && !mask[size_t(y) * w + x] && similar(at(x, y)); ++x) {
			mask[size_t(y) * w + x] = 1;
			if (y > 0) {
				const auto open = !mask[size_t(y - 1) * w + x]
					&& similar(at(x, y - 1));
				if (open && !aboveOpen) {
					stack.emplace_back(x, y - 1);
				}
				aboveOpen = open;
			}
			if (y + 1 < h) {
				const auto open = !mask[size_t(y + 1) * w + x]
					&& similar(at(x, y + 1));
				if (open && !belowOpen) {
					stack.emplace_back(x, y + 1);
				}
				belowOpen = open;
			}
		}
		left = std::min(left, from);
		right = std::max(right, x - 1);
		top = std::min(top, y);
		bottom = std::max(bottom, y);
	}
	if (right < left) {
		return {};
	}

	// Grow the area a little: lines are anti-aliased, a fill that stops
	// exactly at the threshold leaves a light halo.
	if (grow > 0) {
		left = std::max(left - grow, 0);
		top = std::max(top - grow, 0);
		right = std::min(right + grow, w - 1);
		bottom = std::min(bottom + grow, h - 1);
		auto temp = std::vector<uchar>(mask.size(), 0);
		for (auto y = top; y <= bottom; ++y) {
			auto row = &mask[size_t(y) * w];
			auto out = &temp[size_t(y) * w];
			for (auto x = left; x <= right; ++x) {
				auto value = uchar(0);
				for (auto d = -grow; d <= grow && !value; ++d) {
					const auto xx = x + d;
					value = (xx >= 0 && xx < w) ? row[xx] : 0;
				}
				out[x] = value;
			}
		}
		for (auto y = top; y <= bottom; ++y) {
			for (auto x = left; x <= right; ++x) {
				auto value = uchar(0);
				for (auto d = -grow; d <= grow && !value; ++d) {
					const auto yy = y + d;
					value = (yy >= 0 && yy < h) ? temp[size_t(yy) * w + x] : 0;
				}
				mask[size_t(y) * w + x] = value;
			}
		}
	}

	const auto rect = QRect(left, top, right - left + 1, bottom - top + 1);
	auto result = QImage(rect.size(), QImage::Format_ARGB32_Premultiplied);
	result.fill(Qt::transparent);
	const auto premultiplied = qPremultiply(color.rgba());
	for (auto y = 0; y != rect.height(); ++y) {
		auto out = reinterpret_cast<uint32*>(result.scanLine(y));
		const auto row = &mask[size_t(y + top) * w + left];
		for (auto x = 0; x != rect.width(); ++x) {
			if (row[x]) {
				out[x] = premultiplied;
			}
		}
	}
	return { std::move(result), rect.topLeft() };
}

CanvasTools *ActiveCanvasTools() {
	const auto scene = ActiveScene();
	for (const auto tools : Instances()) {
		if (tools->scene() == scene) {
			return tools;
		}
	}
	return nullptr;
}

CanvasTools::CanvasTools(not_null<QGraphicsScene*> scene, Hooks hooks)
: _scene(scene)
, _hooks(std::move(hooks)) {
	Instances().push_back(this);
	rpl::merge(GridChanges(), StrokeChanges()) | rpl::on_next([=] {
		refresh();
	}, _lifetime);
	CanvasToolValue() | rpl::on_next([=](CanvasTool tool) {
		if (!SelectsItems(tool)) {
			reset();
		}
		const auto cursor = (tool == CanvasTool::None)
			? Qt::ArrowCursor
			: Qt::CrossCursor;
		for (const auto view : _scene->views()) {
			if (tool == CanvasTool::None) {
				view->viewport()->unsetCursor();
			} else {
				view->viewport()->setCursor(cursor);
			}
		}
	}, _lifetime);
}

CanvasTools::~CanvasTools() {
	auto &list = Instances();
	list.erase(ranges::remove(list, this), end(list));
}

std::vector<QGraphicsItem*> CanvasTools::copyItems(
		const std::vector<QGraphicsItem*> &items) {
	if (!_hooks.duplicate) {
		return {};
	}
	auto boxes = std::vector<QRectF>();
	for (const auto item : items) {
		boxes.push_back(item->sceneBoundingRect());
	}
	auto copies = _hooks.duplicate(items);
	// Duplicates come shifted aside: put them back on the originals.
	for (auto i = 0; i != int(copies.size()) && i != int(boxes.size()); ++i) {
		const auto copy = copies[i];
		const auto delta = boxes[i].center() - copy->sceneBoundingRect().center();
		copy->setPos(copy->pos() + delta);
	}
	return copies;
}

QImage CanvasTools::composite(bool activeLayerOnly) const {
	return _hooks.composite ? _hooks.composite(activeLayerOnly) : QImage();
}

bool CanvasTools::hasSelection() const {
	return !_targets.empty();
}

void CanvasTools::removeSelection() {
	if (_targets.empty() || !_hooks.remove) {
		return;
	}
	auto items = std::vector<QGraphicsItem*>();
	for (const auto &target : _targets) {
		items.push_back(target.item);
	}
	reset();
	_hooks.remove(std::move(items));
}

void CanvasTools::duplicateSelection() {
	if (_targets.empty() || !_hooks.duplicate) {
		return;
	}
	auto items = std::vector<QGraphicsItem*>();
	for (const auto &target : _targets) {
		items.push_back(target.item);
	}
	const auto copies = _hooks.duplicate(std::move(items));
	setTargets(copies);
	refresh();
}

bool CanvasTools::key(not_null<QKeyEvent*> e) {
	if (!SelectsItems(CurrentCanvasTool()) || _targets.empty()) {
		return false;
	}
	if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) {
		removeSelection();
		return true;
	} else if (e->key() == Qt::Key_D && (e->modifiers() & Qt::ControlModifier)) {
		duplicateSelection();
		return true;
	} else if (e->key() == Qt::Key_Escape) {
		reset();
		return true;
	}
	return false;
}

void CanvasTools::setColor(QColor color) {
	_color = color;
}

void CanvasTools::reset() {
	_targets.clear();
	_frameRect = QRectF();
	_frameTransform = QTransform();
	_drag = Drag::None;
	refresh();
}

void CanvasTools::refresh() {
	_scene->invalidate(_scene->sceneRect(), QGraphicsScene::ForegroundLayer);
	_scene->update();
}

double CanvasTools::viewScale() const {
	const auto views = _scene->views();
	if (views.isEmpty()) {
		return 1.;
	}
	const auto t = views.front()->transform();
	return std::max(std::hypot(t.m11(), t.m12()), 0.01);
}

int CanvasTools::vanishingPointAt(QPointF point) const {
	const auto points = VanishingPoints(_scene->sceneRect());
	for (auto i = 0; i != int(points.size()); ++i) {
		if (Length(points[i] - point) * viewScale() < Px(12)) {
			return i;
		}
	}
	return -1;
}

bool CanvasTools::pressGuide(not_null<QGraphicsSceneMouseEvent*> e) {
	if (e->button() != Qt::LeftButton) {
		return false;
	}
	const auto index = vanishingPointAt(e->scenePos());
	if (index < 0) {
		return false;
	}
	e->accept();
	_vanish = index;
	_drag = Drag::Vanish;
	return true;
}

bool CanvasTools::press(not_null<QGraphicsSceneMouseEvent*> e) {
	const auto tool = CurrentCanvasTool();
	if (tool == CanvasTool::None || e->button() != Qt::LeftButton) {
		return false;
	}
	e->accept();
	const auto point = e->scenePos();
	if (tool == CanvasTool::Fill) {
		fill(point);
		return true;
	}
	_pressPoint = _point = point;
	if (tool == CanvasTool::Gradient) {
		_drag = Drag::Gradient;
		refresh();
		return true;
	}
	_drag = hitTest(point);
	_pressFrameTransform = _frameTransform;
	_group = QTransform();
	if (_drag == Drag::None) {
		_drag = (tool == CanvasTool::Lasso) ? Drag::Lasso : Drag::Band;
		_outline = QPolygonF{ point };
	}
	refresh();
	return true;
}

bool CanvasTools::move(not_null<QGraphicsSceneMouseEvent*> e) {
	if (_drag == Drag::Vanish) {
		e->accept();
		const auto rect = _scene->sceneRect();
		const auto relative = QPointF(
			(e->scenePos().x() - rect.x()) / std::max(rect.width(), 1.),
			(e->scenePos().y() - rect.y()) / std::max(rect.height(), 1.));
		auto &stroke = CurrentStroke();
		((_vanish == 0) ? stroke.vp1 : stroke.vp2) = QPointF(
			std::clamp(relative.x(), -5., 6.),
			std::clamp(relative.y(), -5., 6.));
		refresh();
		return true;
	}
	if (CurrentCanvasTool() == CanvasTool::None) {
		return false;
	}
	e->accept();
	if (_drag == Drag::None) {
		return true;
	}
	_point = e->scenePos();
	if (_drag == Drag::Band || _drag == Drag::Gradient) {
		refresh();
		return true;
	} else if (_drag == Drag::Lasso) {
		if (Length(_point - _outline.back()) * viewScale() >= Px(3)) {
			_outline.push_back(_point);
		}
		refresh();
		return true;
	}
	const auto center = _pressFrameTransform.map(_frameRect.center());
	auto group = QTransform();
	if (_drag == Drag::Move) {
		const auto delta = _point - _pressPoint;
		group = QTransform::fromTranslate(delta.x(), delta.y());
	} else if (_drag == Drag::Scale) {
		const auto from = Length(_pressPoint - center);
		const auto scale = (from > 0.5)
			? std::clamp(Length(_point - center) / from, 0.02, 50.)
			: 1.;
		group = QTransform::fromTranslate(-center.x(), -center.y())
			* QTransform::fromScale(scale, scale)
			* QTransform::fromTranslate(center.x(), center.y());
	} else if (_drag == Drag::Rotate) {
		auto angle = Angle(_point - center) - Angle(_pressPoint - center);
		if (e->modifiers() & Qt::ShiftModifier) {
			angle = std::round(angle / 15.) * 15.;
		}
		group = QTransform::fromTranslate(-center.x(), -center.y())
			* QTransform().rotate(angle)
			* QTransform::fromTranslate(center.x(), center.y());
	}
	_group = group;
	_frameTransform = _pressFrameTransform * group;
	apply(group);
	refresh();
	return true;
}

bool CanvasTools::release(not_null<QGraphicsSceneMouseEvent*> e) {
	if (_drag == Drag::Vanish) {
		e->accept();
		_drag = Drag::None;
		_vanish = -1;
		SaveToolSettings();
		refresh();
		return true;
	}
	if (CurrentCanvasTool() == CanvasTool::None) {
		return false;
	}
	e->accept();
	const auto drag = std::exchange(_drag, Drag::None);
	if (drag == Drag::Gradient) {
		gradient(_pressPoint, e->scenePos());
	} else if (drag == Drag::Lasso) {
		auto outline = std::exchange(_outline, QPolygonF());
		outline.push_back(e->scenePos());
		const auto click = (Length(e->scenePos() - _pressPoint) * viewScale())
			< Px(4);
		if (click || outline.size() < 3) {
			select(QRectF(_pressPoint, e->scenePos()).normalized(), true);
		} else {
			selectOutline(outline);
		}
	} else if (drag == Drag::Band) {
		const auto band = QRectF(_pressPoint, e->scenePos()).normalized();
		const auto click = (Length(e->scenePos() - _pressPoint) * viewScale())
			< Px(4);
		select(band, click);
	} else if (drag != Drag::None) {
		commit();
	}
	refresh();
	return true;
}

void CanvasTools::fill(QPointF position) {
	if (!_hooks.composite || !_hooks.addFill) {
		return;
	}
	const auto &settings = CurrentFill();
	const auto source = _hooks.composite(!settings.allLayers);
	if (source.isNull()) {
		return;
	}
	const auto rect = _scene->sceneRect();
	const auto seed = QPoint(
		int(std::floor(position.x() - rect.x())),
		int(std::floor(position.y() - rect.y())));
	auto result = FloodFill(
		source,
		seed,
		_color,
		settings.tolerance,
		settings.grow);
	if (result.image.isNull()) {
		return;
	}
	_hooks.addFill(
		std::move(result.image),
		result.offset + rect.topLeft().toPoint());
}

bool CanvasTools::hits(QGraphicsItem *item, QRectF area) const {
	const auto bounds = item->sceneBoundingRect();
	if (!bounds.intersects(area) && !area.contains(bounds.center())) {
		return false;
	}
	const auto line = dynamic_cast<Editor::ItemLine*>(item);
	if (!line) {
		return true;
	}
	// Strokes: only if something is painted inside the area.
	const auto pixmap = line->pixmap();
	if (pixmap.isNull()) {
		return false;
	}
	const auto ratio = pixmap.devicePixelRatio();
	const auto local = item->sceneTransform().inverted().mapRect(area)
		.intersected(item->boundingRect());
	if (local.isEmpty()) {
		return false;
	}
	const auto pixels = QRectF(
		local.x() * ratio,
		local.y() * ratio,
		local.width() * ratio,
		local.height() * ratio).toAlignedRect().intersected(pixmap.rect());
	const auto image = pixmap.copy(pixels).toImage().convertToFormat(
		QImage::Format_ARGB32_Premultiplied);
	const auto step = std::max(1, std::min(image.width(), image.height()) / 64);
	for (auto y = 0; y < image.height(); y += step) {
		const auto row = reinterpret_cast<const uint32*>(image.constScanLine(y));
		for (auto x = 0; x < image.width(); x += step) {
			if (qAlpha(row[x]) > 8) {
				return true;
			}
		}
	}
	return false;
}

void CanvasTools::select(QRectF band, bool click) {
	_targets.clear();
	_frameRect = QRectF();
	_frameTransform = QTransform();
	if (!_hooks.candidates) {
		return;
	}
	const auto area = click
		? QRectF(band.center() - QPointF(2., 2.), QSizeF(4., 4.))
		: band;
	auto chosen = std::vector<QGraphicsItem*>();
	for (const auto item : _hooks.candidates()) {
		if (hits(item, area)) {
			chosen.push_back(item);
		}
	}
	if (click && chosen.size() > 1) {
		// A click takes the topmost item only.
		const auto top = ranges::max_element(chosen, [](auto a, auto b) {
			return a->zValue() < b->zValue();
		});
		chosen = { *top };
	}
	setTargets(chosen);
}

bool CanvasTools::hitsOutline(
		QGraphicsItem *item,
		const QPolygonF &outline) const {
	const auto bounds = outline.boundingRect();
	if (!hits(item, bounds)) {
		return false; // nothing painted even in the outline's box
	}
	const auto line = dynamic_cast<Editor::ItemLine*>(item);
	if (!line) {
		const auto box = item->sceneBoundingRect();
		return outline.containsPoint(box.center(), Qt::OddEvenFill);
	}
	// Strokes: most of what is painted is inside the outline (so a big fill
	// or gradient under the strokes isn't taken by its fringe).
	const auto &pixmap = line->pixmap();
	const auto image = pixmap.toImage().convertToFormat(
		QImage::Format_ARGB32_Premultiplied);
	const auto ratio = pixmap.devicePixelRatio();
	const auto transform = item->sceneTransform();
	const auto step = std::max(
		1,
		std::min(image.width(), image.height()) / 96);
	auto painted = 0.;
	auto inside = 0.;
	for (auto y = 0; y < image.height(); y += step) {
		const auto row = reinterpret_cast<const uint32*>(image.constScanLine(y));
		for (auto x = 0; x < image.width(); x += step) {
			const auto alpha = qAlpha(row[x]);
			if (alpha <= 8) {
				continue;
			}
			painted += alpha;
			const auto point = transform.map(QPointF(x / ratio, y / ratio));
			if (outline.containsPoint(point, Qt::OddEvenFill)) {
				inside += alpha;
			}
		}
	}
	return (painted > 0.) && (inside >= painted * 0.5);
}

void CanvasTools::selectOutline(const QPolygonF &outline) {
	_targets.clear();
	_frameRect = QRectF();
	_frameTransform = QTransform();
	if (!_hooks.candidates) {
		return;
	}
	auto chosen = std::vector<QGraphicsItem*>();
	for (const auto item : _hooks.candidates()) {
		if (hitsOutline(item, outline)) {
			chosen.push_back(item);
		}
	}
	setTargets(chosen);
}

void CanvasTools::gradient(QPointF from, QPointF to) {
	const auto rect = _scene->sceneRect();
	if (!_hooks.addFill
		|| rect.isEmpty()
		|| Length(to - from) * viewScale() < Px(4)) {
		return;
	}
	const auto &settings = CurrentGradient();
	auto image = QImage(
		rect.size().toSize(),
		QImage::Format_ARGB32_Premultiplied);
	image.fill(Qt::transparent);
	auto end = settings.toTransparent ? _color : QColor(255, 255, 255);
	if (settings.toTransparent) {
		end.setAlpha(0);
	}
	const auto a = from - rect.topLeft();
	const auto b = to - rect.topLeft();
	auto p = QPainter(&image);
	if (settings.radial) {
		auto brush = QRadialGradient(a, Length(b - a));
		brush.setColorAt(0., _color);
		brush.setColorAt(1., end);
		p.fillRect(image.rect(), brush);
	} else {
		auto brush = QLinearGradient(a, b);
		brush.setColorAt(0., _color);
		brush.setColorAt(1., end);
		p.fillRect(image.rect(), brush);
	}
	p.end();
	_hooks.addFill(std::move(image), rect.topLeft().toPoint());
}

void CanvasTools::setTargets(const std::vector<QGraphicsItem*> &chosen) {
	_targets.clear();
	_frameRect = QRectF();
	_frameTransform = QTransform();
	for (const auto item : chosen) {
		auto target = Target{ .item = item, .transform = item->transform() };
		if (item->type() >= Editor::ItemBase::Type) {
			target.placement = static_cast<Editor::ItemBase*>(item)->placement();
		}
		_targets.push_back(std::move(target));
		const auto bounds = item->sceneBoundingRect();
		_frameRect = _frameRect.isNull() ? bounds : _frameRect.united(bounds);
	}
}

void CanvasTools::apply(const QTransform &group) {
	const auto scale = std::hypot(group.m11(), group.m12());
	const auto angle = std::atan2(group.m12(), group.m11()) * 180. / M_PI;
	for (const auto &target : _targets) {
		const auto item = target.item;
		if (target.placement) {
			// Text, stickers and shapes keep their own geometry, so their
			// handles and saving keep working.
			auto placement = *target.placement;
			const auto parent = item->parentItem();
			const auto scenePos = parent
				? parent->mapToScene(placement.position)
				: placement.position;
			const auto moved = group.map(scenePos);
			placement.position = parent ? parent->mapFromScene(moved) : moved;
			placement.size *= scale;
			placement.rotation += angle;
			static_cast<Editor::ItemBase*>(item)->applyPlacement(placement);
		} else {
			// Strokes: the item maps local -> parent with
			// transform() * translate(pos); the parent (a layer) is the
			// scene's own coordinate system.
			const auto pos = item->pos();
			item->setTransform(target.transform
				* QTransform::fromTranslate(pos.x(), pos.y())
				* group
				* QTransform::fromTranslate(-pos.x(), -pos.y()));
		}
	}
}

void CanvasTools::commit() {
	if (_targets.empty() || _group.isIdentity()) {
		return;
	}
	auto changes = std::vector<TransformChange>();
	for (auto &target : _targets) {
		auto change = TransformChange{
			.item = target.item,
			.before = target.transform,
			.after = target.item->transform(),
		};
		if (target.placement) {
			change.placementBefore = target.placement;
			change.placementAfter
				= static_cast<Editor::ItemBase*>(target.item)->placement();
			target.placement = change.placementAfter;
		}
		target.transform = change.after;
		changes.push_back(std::move(change));
	}
	_group = QTransform();
	if (_hooks.commit) {
		_hooks.commit(std::move(changes));
	}
}

QPolygonF CanvasTools::frame() const {
	return _frameTransform.map(QPolygonF(_frameRect));
}

QPointF CanvasTools::rotateKnob(double scale) const {
	const auto polygon = frame();
	if (polygon.size() < 4) {
		return QPointF();
	}
	const auto topMid = (polygon[0] + polygon[1]) / 2.;
	const auto center = (polygon[0] + polygon[2]) / 2.;
	auto out = topMid - center;
	const auto length = Length(out);
	if (length < 0.01) {
		out = QPointF(0., -1.);
	} else {
		out /= length;
	}
	return topMid + out * (Px(26) / scale);
}

CanvasTools::Drag CanvasTools::hitTest(QPointF point) const {
	if (_targets.empty() || _frameRect.isNull()) {
		return Drag::None;
	}
	const auto scale = viewScale();
	const auto reach = Px(9) / scale;
	if (Length(point - rotateKnob(scale)) <= reach) {
		return Drag::Rotate;
	}
	const auto polygon = frame();
	for (auto i = 0; i != 4; ++i) {
		if (Length(point - polygon[i]) <= reach) {
			return Drag::Scale;
		}
	}
	if (polygon.containsPoint(point, Qt::OddEvenFill)) {
		return Drag::Move;
	}
	return Drag::None;
}

void CanvasTools::paintForeground(QPainter *p, const QRectF &rect) {
	// Only on screen: QGraphicsScene::render() of the saved picture paints
	// into an image.
	if (!dynamic_cast<QWidget*>(p->device())) {
		return;
	}
	const auto scale = std::max(
		std::hypot(p->worldTransform().m11(), p->worldTransform().m12()),
		0.01);
	p->save();
	p->setRenderHint(QPainter::Antialiasing);
	paintGrid(p);
	paintSymmetry(p);
	paintPerspective(p, scale);
	if (_drag == Drag::Band) {
		auto pen = QPen(Accent(), Px(1.5));
		pen.setCosmetic(true);
		pen.setStyle(Qt::DashLine);
		p->setPen(pen);
		auto fill = Accent();
		fill.setAlpha(28);
		p->setBrush(fill);
		p->drawRect(QRectF(_pressPoint, _point).normalized());
	} else if (_drag == Drag::Lasso && _outline.size() > 1) {
		auto pen = QPen(Accent(), Px(1.5));
		pen.setCosmetic(true);
		pen.setStyle(Qt::DashLine);
		p->setPen(pen);
		auto fill = Accent();
		fill.setAlpha(28);
		p->setBrush(fill);
		auto outline = _outline;
		outline.push_back(_point);
		p->drawPolygon(outline);
	} else if (_drag == Drag::Gradient) {
		auto pen = QPen(Accent(), Px(2));
		pen.setCosmetic(true);
		p->setPen(pen);
		p->drawLine(_pressPoint, _point);
		p->setBrush(Qt::white);
		const auto r = Px(4) / scale;
		p->drawEllipse(_pressPoint, r, r);
		p->drawEllipse(_point, r, r);
		if (CurrentGradient().radial) {
			pen.setStyle(Qt::DashLine);
			p->setPen(pen);
			p->setBrush(Qt::NoBrush);
			const auto radius = Length(_point - _pressPoint);
			p->drawEllipse(_pressPoint, radius, radius);
		}
	}
	paintFrame(p, scale);
	p->restore();
}

void CanvasTools::paintGrid(QPainter *p) {
	const auto &grid = CurrentGrid();
	const auto rect = _scene->sceneRect();
	if (rect.isEmpty()) {
		return;
	}
	const auto longer = std::max(rect.width(), rect.height());
	if (grid.style != GridSettings::Style::Off) {
		const auto step = std::max(grid.step * longer / 1600., 2.);
		auto pen = QPen(QColor(128, 128, 128, 90), Px(1));
		pen.setCosmetic(true);
		if (grid.style == GridSettings::Style::Lines) {
			p->setPen(pen);
			auto lines = QVector<QLineF>();
			for (auto x = rect.left() + step; x < rect.right(); x += step) {
				lines.push_back({ x, rect.top(), x, rect.bottom() });
			}
			for (auto y = rect.top() + step; y < rect.bottom(); y += step) {
				lines.push_back({ rect.left(), y, rect.right(), y });
			}
			p->drawLines(lines);
		} else {
			pen.setColor(QColor(128, 128, 128, 170));
			pen.setWidthF(Px(2.5));
			pen.setCapStyle(Qt::RoundCap);
			p->setPen(pen);
			auto points = QVector<QPointF>();
			for (auto x = rect.left() + step; x < rect.right(); x += step) {
				for (auto y = rect.top() + step; y < rect.bottom(); y += step) {
					points.push_back({ x, y });
				}
			}
			p->drawPoints(points);
		}
	}
	if (grid.thirds) {
		auto pen = QPen(QColor(0x4d, 0x9c, 0xff, 150), Px(1));
		pen.setCosmetic(true);
		p->setPen(pen);
		for (auto i = 1; i != 3; ++i) {
			const auto x = rect.left() + rect.width() * i / 3.;
			const auto y = rect.top() + rect.height() * i / 3.;
			p->drawLine(QLineF(x, rect.top(), x, rect.bottom()));
			p->drawLine(QLineF(rect.left(), y, rect.right(), y));
		}
		pen.setStyle(Qt::DashLine);
		pen.setColor(QColor(0xff, 0x7a, 0x59, 150));
		p->setPen(pen);
		const auto c = rect.center();
		p->drawLine(QLineF(c.x(), rect.top(), c.x(), rect.bottom()));
		p->drawLine(QLineF(rect.left(), c.y(), rect.right(), c.y()));
	}
}

void CanvasTools::paintSymmetry(QPainter *p) {
	using Symmetry = StrokeSettings::Symmetry;
	const auto &stroke = CurrentStroke();
	const auto rect = _scene->sceneRect();
	if (stroke.symmetry == Symmetry::Off || rect.isEmpty()) {
		return;
	}
	auto pen = QPen(QColor(0xb0, 0x6a, 0xff, 170), Px(1.5));
	pen.setCosmetic(true);
	pen.setStyle(Qt::DashDotLine);
	p->setPen(pen);
	p->setBrush(Qt::NoBrush);
	const auto c = rect.center();
	const auto vertical = QLineF(c.x(), rect.top(), c.x(), rect.bottom());
	const auto horizontal = QLineF(rect.left(), c.y(), rect.right(), c.y());
	switch (stroke.symmetry) {
	case Symmetry::Vertical: p->drawLine(vertical); break;
	case Symmetry::Horizontal: p->drawLine(horizontal); break;
	case Symmetry::Quad:
		p->drawLine(vertical);
		p->drawLine(horizontal);
		break;
	case Symmetry::Radial:
	case Symmetry::Kaleido: {
		// Kaleidoscope sectors are halved by the mirror lines.
		const auto rays = std::clamp(stroke.rays, 2, 24)
			* ((stroke.symmetry == Symmetry::Kaleido) ? 2 : 1);
		const auto radius = std::hypot(rect.width(), rect.height()) / 2.;
		p->save();
		p->setClipRect(rect);
		for (auto i = 0; i != rays; ++i) {
			const auto angle = (-90. + 360. * i / rays) * M_PI / 180.;
			p->drawLine(QLineF(
				c,
				c + QPointF(std::cos(angle), std::sin(angle)) * radius));
		}
		p->restore();
	} break;
	case Symmetry::Off: break;
	}
}

void CanvasTools::paintPerspective(QPainter *p, double scale) {
	const auto rect = _scene->sceneRect();
	const auto points = VanishingPoints(rect);
	if (points.empty()) {
		return;
	}
	const auto color = QColor(0x2e, 0xb8, 0x8a);
	auto pen = QPen(WithAlpha(color, 0.45), Px(1));
	pen.setCosmetic(true);
	p->save();
	p->setClipRect(rect);
	p->setPen(pen);
	const auto radius = std::hypot(rect.width(), rect.height()) * 6.;
	for (const auto &point : points) {
		for (auto angle = 0.; angle < 360.; angle += 7.5) {
			const auto radians = angle * M_PI / 180.;
			p->drawLine(QLineF(
				point,
				point + QPointF(std::cos(radians), std::sin(radians)) * radius));
		}
	}
	if (points.size() == 2) {
		// The horizon goes through both points.
		auto horizon = QPen(WithAlpha(color, 0.9), Px(1.5));
		horizon.setCosmetic(true);
		p->setPen(horizon);
		const auto d = points[1] - points[0];
		const auto length = std::max(Length(d), 1.);
		p->drawLine(QLineF(
			points[0] - d / length * radius,
			points[1] + d / length * radius));
	}
	p->restore();
	auto handle = QPen(color, Px(2));
	handle.setCosmetic(true);
	p->setPen(handle);
	p->setBrush(WithAlpha(QColor(255, 255, 255), 0.85));
	const auto r = Px(7) / scale;
	for (const auto &point : points) {
		p->drawEllipse(point, r, r);
		p->drawLine(point - QPointF(r * 1.8, 0), point + QPointF(r * 1.8, 0));
		p->drawLine(point - QPointF(0, r * 1.8), point + QPointF(0, r * 1.8));
	}
}

void CanvasTools::paintFrame(QPainter *p, double scale) {
	if (_targets.empty() || _frameRect.isNull()) {
		return;
	}
	const auto polygon = frame();
	auto pen = QPen(Accent(), Px(1.5));
	pen.setCosmetic(true);
	pen.setStyle(Qt::DashLine);
	p->setPen(pen);
	p->setBrush(Qt::NoBrush);
	p->drawPolygon(polygon);

	const auto knob = rotateKnob(scale);
	pen.setStyle(Qt::SolidLine);
	p->setPen(pen);
	p->drawLine((polygon[0] + polygon[1]) / 2., knob);

	const auto half = Px(5) / scale;
	p->setBrush(Qt::white);
	for (auto i = 0; i != 4; ++i) {
		p->drawRect(QRectF(
			polygon[i] - QPointF(half, half),
			QSizeF(half * 2., half * 2.)));
	}
	p->setBrush(Accent());
	p->drawEllipse(knob, half * 1.2, half * 1.2);
}

} // namespace Xogram::EditorExt
