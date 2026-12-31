// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_graph.h"

#include "xogram/appearance/appearance_settings.h" // xogram: appearance

#include "ui/painter.h"
#include "styles/style_basic.h"

#include <QtCore/QDir>
#include <QtGui/QMouseEvent>
#include <QtGui/QWheelEvent>

#include <cmath>

namespace Xogram::Notes {
namespace {

constexpr auto kMinZoom = 0.08;
constexpr auto kMaxZoom = 6.;
constexpr auto kLinkDistance = 70.;
constexpr auto kRepulsion = 260.;
constexpr auto kGravity = 0.035;
constexpr auto kVelocityDecay = 0.55;
constexpr auto kAlphaDecay = 0.025;
constexpr auto kAlphaMin = 0.004;
constexpr auto kLocalDepth = 2;

[[nodiscard]] int Px(double value) {
	return int(std::round(value * style::Scale() / 100.));
}

[[nodiscard]] QColor Mix(QColor a, QColor b, double ratio) {
	const auto r = std::clamp(ratio, 0., 1.);
	return QColor::fromRgbF(
		a.redF() * (1. - r) + b.redF() * r,
		a.greenF() * (1. - r) + b.greenF() * r,
		a.blueF() * (1. - r) + b.blueF() * r,
		a.alphaF() * (1. - r) + b.alphaF() * r);
}

[[nodiscard]] QColor WithAlpha(QColor color, double alpha) {
	color.setAlphaF(std::clamp(color.alphaF() * alpha, 0., 1.));
	return color;
}

} // namespace

GraphView::GraphView(QWidget *parent, Callbacks callbacks)
: RpWidget(parent)
, _callbacks(std::move(callbacks)) {
	setMouseTracking(true);
	setFocusPolicy(Qt::StrongFocus);
	_animation.init([=] { tick(); });
	layoutPills();
}

void GraphView::setColors(GraphColors colors) {
	_colors = colors;
	update();
}

void GraphView::setCurrent(const QString &rel) {
	if (_current == rel) {
		return;
	}
	_current = rel;
	if (_local) {
		applyFilter();
		_fitPending = true;
		reheat(0.6);
	}
	update();
}

void GraphView::reload() {
	build();
	applyFilter();
	reheat();
}

void GraphView::build() {
	auto old = base::flat_map<QString, std::pair<QPointF, bool>>();
	for (const auto &node : _nodes) {
		old.emplace(node.id, std::make_pair(node.pos, node.fixed));
	}
	_nodes.clear();
	_edges.clear();
	auto index = base::flat_map<QString, int>();
	const auto add = [&](QString id, QString title, Kind kind) {
		const auto i = index.find(id);
		if (i != end(index)) {
			return i->second;
		}
		const auto result = int(_nodes.size());
		auto node = Node{ .id = id, .title = title, .kind = kind };
		if (const auto j = old.find(id); j != end(old)) {
			node.pos = j->second.first;
			node.fixed = j->second.second;
		} else {
			// A sunflower spiral spreads new dots evenly.
			const auto radius = 12. * std::sqrt(0.5 + result);
			const auto angle = result * M_PI * (3. - std::sqrt(5.));
			node.pos = QPointF(
				radius * std::cos(angle),
				radius * std::sin(angle));
		}
		_nodes.push_back(std::move(node));
		index.emplace(id, result);
		return result;
	};
	auto edges = base::flat_set<std::pair<int, int>>();
	const auto link = [&](int a, int b) {
		if (a != b) {
			edges.emplace(std::min(a, b), std::max(a, b));
		}
	};
	const auto all = AllNotes();
	const auto notes = NoteIndex(all);
	for (const auto &rel : all) {
		add(rel, NoteTitle(rel), Kind::Note);
	}
	for (const auto &rel : all) {
		const auto from = index[rel];
		const auto refs = CollectRefs(_callbacks.textOf
			? _callbacks.textOf(rel)
			: QString());
		for (const auto &target : refs.links) {
			const auto resolved = notes.resolve(target);
			if (!resolved.isEmpty()) {
				link(from, index[resolved]);
			} else {
				const auto name = QDir::cleanPath(target.trimmed());
				if (name.isEmpty() || name.startsWith(u".."_q)) {
					continue;
				}
				auto title = name.mid(name.lastIndexOf('/') + 1);
				if (title.endsWith(u".md"_q, Qt::CaseInsensitive)) {
					title.chop(3);
				}
				link(from, add(u"?"_q + name.toLower(), title, Kind::Missing));
			}
		}
		for (const auto &tag : refs.tags) {
			link(from, add(tag, tag, Kind::Tag));
		}
	}
	for (const auto &[a, b] : edges) {
		_edges.emplace_back(a, b);
		_nodes[a].neighbors.push_back(b);
		_nodes[b].neighbors.push_back(a);
	}
	for (auto &node : _nodes) {
		const auto degree = double(node.neighbors.size());
		node.radius = (node.kind == Kind::Note ? 4. : 3.)
			+ std::min(std::sqrt(degree) * 1.6, 9.);
	}
	if (_hover >= int(_nodes.size())) {
		_hover = -1;
	}
	_drag = -1;
}

void GraphView::applyFilter() {
	auto local = std::vector<char>();
	auto start = -1;
	if (_local && !_current.isEmpty()) {
		for (auto i = 0; i != int(_nodes.size()); ++i) {
			if (_nodes[i].id == _current) {
				start = i;
				break;
			}
		}
	}
	if (start >= 0) {
		// Notes within two links of the current one (tags don't connect).
		local.assign(_nodes.size(), 0);
		auto wave = std::vector<int>{ start };
		local[start] = 1;
		for (auto depth = 0; depth != kLocalDepth && !wave.empty(); ++depth) {
			auto next = std::vector<int>();
			for (const auto i : wave) {
				if (i != start && _nodes[i].kind == Kind::Tag) {
					continue;
				}
				for (const auto j : _nodes[i].neighbors) {
					if (!local[j]) {
						local[j] = 1;
						next.push_back(j);
					}
				}
			}
			wave = std::move(next);
		}
	}
	for (auto i = 0; i != int(_nodes.size()); ++i) {
		auto &node = _nodes[i];
		auto visible = (node.kind != Kind::Tag) || _tags;
		if (visible && !local.empty()) {
			visible = local[i];
		}
		node.visible = visible;
	}
	if (!_orphans) {
		for (auto &node : _nodes) {
			if (!node.visible) {
				continue;
			}
			const auto linked = ranges::any_of(node.neighbors, [&](int j) {
				return _nodes[j].visible;
			});
			if (!linked) {
				node.visible = false;
			}
		}
	}
	layoutPills();
	update();
}

void GraphView::reheat(double alpha) {
	_alpha = std::max(_alpha, alpha);
	if (!_animation.animating()) {
		_animation.start();
	}
}

void GraphView::tick() {
	const auto count = int(_nodes.size());
	auto visible = std::vector<int>();
	visible.reserve(count);
	for (auto i = 0; i != count; ++i) {
		if (_nodes[i].visible) {
			visible.push_back(i);
		}
	}
	const auto alpha = _alpha;

	// Every dot pushes every other one away (a few hundred notes are fine).
	for (auto a = 0; a != int(visible.size()); ++a) {
		auto &first = _nodes[visible[a]];
		for (auto b = a + 1; b != int(visible.size()); ++b) {
			auto &second = _nodes[visible[b]];
			auto delta = first.pos - second.pos;
			auto distance2 = QPointF::dotProduct(delta, delta);
			if (distance2 < 1.) {
				delta = QPointF((a % 7) - 3., (b % 5) - 2.) * 0.3;
				distance2 = 1.;
			}
			if (distance2 > 250000.) {
				continue;
			}
			const auto force = delta * (kRepulsion * alpha / distance2);
			first.velocity += force;
			second.velocity -= force;
		}
	}
	// Links pull like springs; busy dots move less.
	for (const auto &[a, b] : _edges) {
		auto &first = _nodes[a];
		auto &second = _nodes[b];
		if (!first.visible || !second.visible) {
			continue;
		}
		const auto delta = second.pos + second.velocity
			- first.pos - first.velocity;
		const auto distance = std::max(std::hypot(delta.x(), delta.y()), 1.);
		const auto degreeA = double(first.neighbors.size());
		const auto degreeB = double(second.neighbors.size());
		const auto strength = 1. / std::min(degreeA, degreeB);
		const auto pull = delta
			* ((distance - kLinkDistance) / distance * alpha * strength);
		const auto bias = degreeA / (degreeA + degreeB);
		second.velocity -= pull * bias;
		first.velocity += pull * (1. - bias);
	}
	for (const auto i : visible) {
		auto &node = _nodes[i];
		node.velocity -= node.pos * (kGravity * alpha);
		if (node.fixed || i == _drag) {
			node.velocity = QPointF();
			continue;
		}
		node.velocity *= kVelocityDecay;
		node.pos += node.velocity;
	}
	_alpha += (0. - _alpha) * kAlphaDecay;
	if (_fitPending && (_alpha < 0.3 || visible.size() < 3)) {
		fit();
	}
	if (_alpha < kAlphaMin && _drag < 0) {
		_alpha = 0.;
		_animation.stop();
	}
	update();
}

void GraphView::fit() {
	_fitPending = false;
	auto bounds = QRectF();
	for (const auto &node : _nodes) {
		if (node.visible) {
			const auto r = QRectF(node.pos, QSizeF()).marginsAdded(
				{ 30., 20., 30., 30. });
			bounds = bounds.isNull() ? r : bounds.united(r);
		}
	}
	if (bounds.isNull() || width() <= 0 || height() <= 0) {
		_center = QPointF();
		_zoom = 1.;
		return;
	}
	_center = bounds.center();
	auto top = Px(48);
	for (const auto &pill : _pills) {
		top = std::max(top, pill.rect.bottom() + Px(14));
	}
	const auto zoom = std::min(
		width() / bounds.width(),
		std::max(1, height() - top) / bounds.height());
	_zoom = std::clamp(zoom, kMinZoom, 1.6 * style::Scale() / 100.);
	_center.setY(_center.y() - top / (2. * _zoom));
}

void GraphView::layoutPills() {
	const auto selected = [&](bool value) { return value; };
	_pills = {
		{ u"All notes"_q, {}, selected(!_local), [=] {
			_local = false;
			_fitPending = true;
			applyFilter();
			reheat(0.5);
		} },
		{ u"This note"_q, {}, selected(_local), [=] {
			_local = true;
			_fitPending = true;
			applyFilter();
			reheat(0.5);
		} },
		{ u"Tags"_q, {}, selected(_tags), [=] {
			_tags = !_tags;
			applyFilter();
			reheat(0.6);
		} },
		{ u"Unlinked"_q, {}, selected(_orphans), [=] {
			_orphans = !_orphans;
			_fitPending = true;
			applyFilter();
			reheat(0.4);
		} },
		{ u"Fit"_q, {}, false, [=] { fit(); update(); } },
		{ u"✕"_q, {}, false, [=] {
			if (_callbacks.close) {
				_callbacks.close();
			}
		} },
	};
	const auto font = st::normalFont;
	const auto height = font->height + Px(10);
	const auto skip = Px(6);
	const auto closeLeft = std::max(Px(12), width() - Px(12) - height);
	const auto maxPillRight = closeLeft - skip;
	auto x = Px(12);
	auto y = Px(10);
	for (auto i = 0; i != int(_pills.size()); ++i) {
		auto &pill = _pills[i];
		const auto w = font->width(pill.text) + Px(20);
		if (i + 1 == int(_pills.size())) {
			pill.rect = QRect(closeLeft, Px(10), height, height);
		} else {
			if (x > Px(12) && (x + w) > maxPillRight) {
				x = Px(12);
				y += height + skip;
			}
			pill.rect = QRect(x, y, w, height);
			x += w + skip;
			if (i == 1 || i == 3) {
				x += skip; // groups: view, filters, actions
			}
		}
	}
}

QPointF GraphView::toScreen(QPointF world) const {
	return (world - _center) * _zoom + QPointF(width() / 2., height() / 2.);
}

QPointF GraphView::toWorld(QPointF screen) const {
	return (screen - QPointF(width() / 2., height() / 2.)) / _zoom + _center;
}

int GraphView::nodeAt(QPoint point) const {
	auto best = -1;
	auto bestDistance = 0.;
	for (auto i = 0; i != int(_nodes.size()); ++i) {
		const auto &node = _nodes[i];
		if (!node.visible) {
			continue;
		}
		const auto center = toScreen(node.pos);
		const auto distance = std::hypot(
			center.x() - point.x(),
			center.y() - point.y());
		const auto reach = std::max(node.radius * _zoom, 6.) + Px(3);
		if (distance <= reach && (best < 0 || distance < bestDistance)) {
			best = i;
			bestDistance = distance;
		}
	}
	return best;
}

int GraphView::pillAt(QPoint point) const {
	for (auto i = 0; i != int(_pills.size()); ++i) {
		if (_pills[i].rect.contains(point)) {
			return i;
		}
	}
	return -1;
}

bool GraphView::highlighted(int index) const {
	if (_hover < 0) {
		return true;
	} else if (index == _hover) {
		return true;
	}
	const auto &neighbors = _nodes[_hover].neighbors;
	return ranges::find(neighbors, index) != end(neighbors);
}

void GraphView::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	PainterHighQualityEnabler hq(p);
	const auto &app = Xogram::Appearance::Current();
	const auto useGlass = app.notes.transparent
		&& (!app.notes.syncWithTheme || Xogram::Appearance::HasAnyTransparencyOrWallpaper());
	if (!useGlass) {
		p.fillRect(rect(), _colors.bg);
	}

	const auto hovering = (_hover >= 0);
	const auto dim = hovering ? 0.18 : 1.;

	// Lines.
	const auto lineWidth = std::clamp(_zoom, 0.5, 1.5) * Px(1);
	for (const auto &[a, b] : _edges) {
		const auto &first = _nodes[a];
		const auto &second = _nodes[b];
		if (!first.visible || !second.visible) {
			continue;
		}
		const auto active = hovering && (a == _hover || b == _hover);
		auto color = active
			? _colors.accent
			: WithAlpha(_colors.line, hovering ? dim * 1.5 : 1.);
		p.setPen(QPen(color, active ? lineWidth * 1.6 : lineWidth));
		p.drawLine(toScreen(first.pos), toScreen(second.pos));
	}

	// Dots.
	const auto noteColor = Mix(_colors.sub, _colors.fg, 0.35);
	for (auto i = 0; i != int(_nodes.size()); ++i) {
		const auto &node = _nodes[i];
		if (!node.visible) {
			continue;
		}
		const auto current = (node.id == _current);
		const auto lit = highlighted(i);
		auto color = (node.kind == Kind::Tag)
			? _colors.tag
			: current
			? _colors.accent
			: (i == _hover)
			? _colors.accent
			: noteColor;
		if (!lit) {
			color = WithAlpha(color, dim);
		}
		const auto center = toScreen(node.pos);
		const auto radius = std::max(node.radius * _zoom, 2.5);
		if (node.kind == Kind::Missing) {
			p.setPen(QPen(color, Px(1.4)));
			p.setBrush(_colors.bg);
		} else {
			p.setPen(Qt::NoPen);
			p.setBrush(color);
		}
		p.drawEllipse(center, radius, radius);
		if (current) {
			p.setPen(QPen(WithAlpha(_colors.accent, 0.35), Px(3)));
			p.setBrush(Qt::NoBrush);
			p.drawEllipse(center, radius + Px(4), radius + Px(4));
		}
	}

	// Names: when zoomed in, and for the hovered dot and its neighbors.
	auto font = st::normalFont->f;
	font.setPixelSize(std::max(Px(11), 8));
	p.setFont(font);
	const auto metrics = QFontMetrics(font);
	const auto zoomAlpha = std::clamp((_zoom - 0.55) / 0.45, 0., 1.);
	for (auto i = 0; i != int(_nodes.size()); ++i) {
		const auto &node = _nodes[i];
		if (!node.visible) {
			continue;
		}
		const auto isNear = hovering && highlighted(i);
		const auto current = (node.id == _current);
		auto alpha = isNear ? 1. : hovering ? zoomAlpha * dim : zoomAlpha;
		if (current) {
			alpha = std::max(alpha, 0.85);
		}
		if (alpha <= 0.02) {
			continue;
		}
		const auto text = metrics.elidedText(
			node.title,
			Qt::ElideRight,
			Px(160));
		const auto center = toScreen(node.pos);
		const auto radius = std::max(node.radius * _zoom, 2.5);
		const auto w = metrics.horizontalAdvance(text);
		const auto rect = QRectF(
			center.x() - w / 2.,
			center.y() + radius + Px(3),
			w,
			metrics.height());
		if (i == _hover) {
			p.setPen(Qt::NoPen);
			p.setBrush(WithAlpha(_colors.bg, 0.85));
			p.drawRoundedRect(
				rect.marginsAdded({ 4., 1., 4., 1. }),
				Px(4),
				Px(4));
		}
		p.setPen(WithAlpha(
			(node.kind == Kind::Missing) ? _colors.sub : _colors.fg,
			alpha));
		p.drawText(rect, Qt::AlignCenter, text);
	}

	// Controls.
	p.setFont(st::normalFont->f);
	for (auto i = 0; i != int(_pills.size()); ++i) {
		const auto &pill = _pills[i];
		const auto over = (pillAt(mapFromGlobal(QCursor::pos())) == i);
		auto fill = pill.active
			? WithAlpha(_colors.accent, 0.22)
			: WithAlpha(_colors.sub, over ? 0.22 : 0.12);
		p.setPen(Qt::NoPen);
		p.setBrush(fill);
		const auto radius = pill.rect.height() / 2.;
		p.drawRoundedRect(pill.rect, radius, radius);
		p.setPen(pill.active ? _colors.accent : _colors.fg);
		p.drawText(pill.rect, Qt::AlignCenter, pill.text);
	}

	auto visible = 0;
	for (const auto &node : _nodes) {
		visible += (node.visible && node.kind == Kind::Note) ? 1 : 0;
	}
	p.setPen(_colors.sub);
	p.setFont(font);
	const auto hint = (visible == 0)
		? (_local && _current.isEmpty()
			? u"Open a note to see its links."_q
			: u"No notes to show."_q)
		: u"%1 notes · click to open · drag to move · wheel to zoom"_q.arg(
			visible);
	p.drawText(
		rect().marginsRemoved({ Px(12), 0, Px(12), Px(10) }),
		Qt::AlignLeft | Qt::AlignBottom,
		hint);
}

void GraphView::resizeEvent(QResizeEvent *e) {
	layoutPills();
	if (_fitPending && _alpha == 0.) {
		fit();
	}
}

void GraphView::mousePressEvent(QMouseEvent *e) {
	setFocus();
	_pressPoint = e->pos();
	_moved = false;
	if (e->button() != Qt::LeftButton) {
		return;
	}
	_pressedPill = pillAt(e->pos());
	if (_pressedPill >= 0) {
		return;
	}
	_drag = nodeAt(e->pos());
	if (_drag < 0) {
		_panning = true;
		_pressCenter = _center;
		setCursor(Qt::ClosedHandCursor);
	}
}

void GraphView::mouseMoveEvent(QMouseEvent *e) {
	if ((e->pos() - _pressPoint).manhattanLength() > Px(4)) {
		_moved = true;
	}
	if (_panning) {
		_center = _pressCenter - QPointF(e->pos() - _pressPoint) / _zoom;
		update();
		return;
	} else if (_drag >= 0) {
		if (_moved) {
			_nodes[_drag].pos = toWorld(e->pos());
			_nodes[_drag].velocity = QPointF();
			reheat(0.25);
		}
		return;
	}
	const auto hover = nodeAt(e->pos());
	if (hover != _hover) {
		_hover = hover;
		const auto pill = pillAt(e->pos());
		setCursor((hover >= 0 || pill >= 0)
			? Qt::PointingHandCursor
			: Qt::ArrowCursor);
		update();
	} else if (hover < 0) {
		setCursor(pillAt(e->pos()) >= 0
			? Qt::PointingHandCursor
			: Qt::ArrowCursor);
		update(); // pill hover
	}
}

void GraphView::mouseReleaseEvent(QMouseEvent *e) {
	if (_pressedPill >= 0) {
		const auto index = std::exchange(_pressedPill, -1);
		if (pillAt(e->pos()) == index) {
			if (const auto click = _pills[index].click) {
				click();
			}
		}
		return;
	}
	if (_panning) {
		_panning = false;
		setCursor(Qt::ArrowCursor);
		return;
	}
	const auto drag = std::exchange(_drag, -1);
	if (drag < 0 || drag >= int(_nodes.size())) {
		return;
	}
	auto &node = _nodes[drag];
	if (_moved) {
		// Alt+drag pins the dot where it was dropped.
		node.fixed = (e->modifiers() & Qt::AltModifier);
		reheat(0.2);
		return;
	}
	if (node.kind == Kind::Tag) {
		if (_callbacks.openTag) {
			_callbacks.openTag(node.id);
		}
	} else if (_callbacks.open) {
		_callbacks.open(node.kind == Kind::Missing ? node.title : node.id);
	}
}

void GraphView::mouseDoubleClickEvent(QMouseEvent *e) {
	if (nodeAt(e->pos()) < 0 && pillAt(e->pos()) < 0) {
		fit();
		update();
	}
}

void GraphView::wheelEvent(QWheelEvent *e) {
	const auto steps = e->angleDelta().y() / 120.;
	if (steps == 0.) {
		return;
	}
	const auto point = e->position();
	const auto before = toWorld(point);
	_zoom = std::clamp(_zoom * std::pow(1.15, steps), kMinZoom, kMaxZoom);
	// Keep the point under the cursor in place.
	_center += before - toWorld(point);
	update();
}

void GraphView::keyPressEvent(QKeyEvent *e) {
	if (e->key() == Qt::Key_Escape) {
		if (_callbacks.close) {
			_callbacks.close();
		}
	} else {
		RpWidget::keyPressEvent(e);
	}
}

void GraphView::leaveEventHook(QEvent *e) {
	if (_hover >= 0 && _drag < 0) {
		_hover = -1;
		update();
	}
}

} // namespace Xogram::Notes
