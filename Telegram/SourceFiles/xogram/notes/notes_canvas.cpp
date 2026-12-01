// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_canvas.h"

#include "core/file_utilities.h"
#include "ui/painter.h"
#include "ui/widgets/popup_menu.h"
#include "xogram/notes/notes_markdown.h"
#include "styles/style_basic.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QRandomGenerator>
#include <QtCore/QSaveFile>
#include <QtGui/QAbstractTextDocumentLayout>
#include <QtGui/QImageReader>
#include <QtGui/QTextDocument>
#include <QtGui/QWheelEvent>

namespace Xogram::Notes {
namespace {

constexpr auto kMinZoom = 0.1;
constexpr auto kMaxZoom = 4.;
constexpr auto kCardWidth = 260.;
constexpr auto kCardHeight = 140.;
constexpr auto kNoteWidth = 400.;
constexpr auto kNoteHeight = 300.;
constexpr auto kMinSize = 40.;

[[nodiscard]] int Px(double value) {
	return int(std::round(value * style::Scale() / 100.));
}

[[nodiscard]] QColor WithAlpha(QColor color, double alpha) {
	color.setAlphaF(std::clamp(alpha, 0., 1.));
	return color;
}

[[nodiscard]] double Distance(QPointF a, QPointF b) {
	return std::hypot(a.x() - b.x(), a.y() - b.y());
}

[[nodiscard]] double SegmentDistance(QPointF p, QPointF a, QPointF b) {
	const auto d = b - a;
	const auto length = d.x() * d.x() + d.y() * d.y();
	if (length <= 0.) {
		return Distance(p, a);
	}
	const auto t = std::clamp(
		((p.x() - a.x()) * d.x() + (p.y() - a.y()) * d.y()) / length,
		0.,
		1.);
	return Distance(p, a + d * t);
}

// Markdown of a card, laid out in the card's width.
void DrawMarkdown(
		QPainter &p,
		const QString &markdown,
		QRectF rect,
		QColor fg,
		QColor link,
		int pixelSize) {
	auto document = QTextDocument();
	auto font = st::normalFont->f;
	font.setPixelSize(pixelSize);
	document.setDefaultFont(font);
	document.setMarkdown(markdown, QTextDocument::MarkdownDialectGitHub);
	document.setTextWidth(rect.width());
	document.setDocumentMargin(0);
	auto context = QAbstractTextDocumentLayout::PaintContext();
	context.palette.setColor(QPalette::Text, fg);
	context.palette.setColor(QPalette::Link, link);
	context.clip = QRectF(QPointF(), rect.size());
	p.save();
	p.translate(rect.topLeft());
	document.documentLayout()->draw(&p, context);
	p.restore();
}

} // namespace

bool IsCanvasFile(const QString &rel) {
	return rel.endsWith(QLatin1String(kCanvasExtension), Qt::CaseInsensitive);
}

CanvasView::CanvasView(QWidget *parent, Callbacks callbacks)
: RpWidget(parent)
, _callbacks(std::move(callbacks)) {
	setMouseTracking(true);
	setFocusPolicy(Qt::StrongFocus);
}

void CanvasView::setColors(GraphColors colors) {
	_colors = colors;
	update();
}

void CanvasView::load(const QString &path) {
	if (_dirty && !_path.isEmpty()) {
		saveNow();
	}
	_path = path;
	_nodes.clear();
	_edges.clear();
	_images.clear();
	_selected = _selectedEdge = -1;
	_fitPending = true;
	auto file = QFile(path);
	_raw = file.open(QIODevice::ReadOnly)
		? QJsonDocument::fromJson(file.readAll()).object()
		: QJsonObject();
	for (const auto &value : _raw.value(u"nodes"_q).toArray()) {
		const auto object = value.toObject();
		auto node = Node{
			.raw = object,
			.id = object.value(u"id"_q).toString(),
			.type = object.value(u"type"_q).toString(),
			.rect = QRectF(
				object.value(u"x"_q).toDouble(),
				object.value(u"y"_q).toDouble(),
				std::max(object.value(u"width"_q).toDouble(), kMinSize),
				std::max(object.value(u"height"_q).toDouble(), kMinSize)),
			.color = object.value(u"color"_q).toString(),
		};
		node.text = object.value((node.type == u"file"_q)
			? u"file"_q
			: (node.type == u"link"_q)
			? u"url"_q
			: (node.type == u"group"_q)
			? u"label"_q
			: u"text"_q).toString();
		if (!node.id.isEmpty()) {
			_nodes.push_back(std::move(node));
		}
	}
	for (const auto &value : _raw.value(u"edges"_q).toArray()) {
		const auto object = value.toObject();
		auto edge = Edge{
			.raw = object,
			.id = object.value(u"id"_q).toString(),
			.from = object.value(u"fromNode"_q).toString(),
			.to = object.value(u"toNode"_q).toString(),
			.fromSide = object.value(u"fromSide"_q).toString(),
			.toSide = object.value(u"toSide"_q).toString(),
			.fromArrow = (object.value(u"fromEnd"_q).toString() == u"arrow"_q),
			.toArrow = (object.value(u"toEnd"_q).toString() != u"none"_q),
			.color = object.value(u"color"_q).toString(),
			.label = object.value(u"label"_q).toString(),
		};
		if (indexOf(edge.from) >= 0 && indexOf(edge.to) >= 0) {
			_edges.push_back(std::move(edge));
		}
	}
	_dirty = false;
	update();
}

void CanvasView::saveNow() {
	if (_path.isEmpty() || !_dirty) {
		return;
	}
	auto nodes = QJsonArray();
	for (const auto &node : _nodes) {
		auto object = node.raw;
		object.insert(u"id"_q, node.id);
		object.insert(u"type"_q, node.type);
		object.insert(u"x"_q, int(std::round(node.rect.x())));
		object.insert(u"y"_q, int(std::round(node.rect.y())));
		object.insert(u"width"_q, int(std::round(node.rect.width())));
		object.insert(u"height"_q, int(std::round(node.rect.height())));
		if (node.color.isEmpty()) {
			object.remove(u"color"_q);
		} else {
			object.insert(u"color"_q, node.color);
		}
		const auto key = (node.type == u"file"_q)
			? u"file"_q
			: (node.type == u"link"_q)
			? u"url"_q
			: (node.type == u"group"_q)
			? u"label"_q
			: u"text"_q;
		object.insert(key, node.text);
		nodes.push_back(object);
	}
	auto edges = QJsonArray();
	for (const auto &edge : _edges) {
		auto object = edge.raw;
		object.insert(u"id"_q, edge.id);
		object.insert(u"fromNode"_q, edge.from);
		object.insert(u"toNode"_q, edge.to);
		const auto set = [&](const QString &key, const QString &value) {
			if (value.isEmpty()) {
				object.remove(key);
			} else {
				object.insert(key, value);
			}
		};
		set(u"fromSide"_q, edge.fromSide);
		set(u"toSide"_q, edge.toSide);
		set(u"fromEnd"_q, edge.fromArrow ? u"arrow"_q : QString());
		set(u"toEnd"_q, edge.toArrow ? QString() : u"none"_q);
		set(u"color"_q, edge.color);
		set(u"label"_q, edge.label);
		edges.push_back(object);
	}
	auto root = _raw;
	root.insert(u"nodes"_q, nodes);
	root.insert(u"edges"_q, edges);
	auto file = QSaveFile(_path);
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
		if (file.commit()) {
			_dirty = false;
		}
	}
}

void CanvasView::changed() {
	_dirty = true;
	saveNow();
	update();
}

QString CanvasView::newId() const {
	for (;;) {
		const auto id = QString::number(
			QRandomGenerator::global()->generate64(),
			16).rightJustified(16, '0');
		if (indexOf(id) < 0) {
			return id;
		}
	}
}

int CanvasView::indexOf(const QString &id) const {
	for (auto i = 0; i != int(_nodes.size()); ++i) {
		if (_nodes[i].id == id) {
			return i;
		}
	}
	return -1;
}

QPointF CanvasView::toScreen(QPointF world) const {
	return (world - _center) * _zoom + QPointF(width() / 2., height() / 2.);
}

QPointF CanvasView::toWorld(QPointF screen) const {
	return (screen - QPointF(width() / 2., height() / 2.)) / _zoom + _center;
}

void CanvasView::fit() {
	if (_nodes.empty() || width() <= 0 || height() <= 0) {
		_center = QPointF();
		_zoom = 1.;
		return;
	}
	auto bounds = _nodes.front().rect;
	for (const auto &node : _nodes) {
		bounds |= node.rect;
	}
	bounds = bounds.marginsAdded({ 40, 40, 40, 40 });
	_center = bounds.center();
	_zoom = std::clamp(
		std::min(width() / bounds.width(), height() / bounds.height()),
		kMinZoom,
		1.);
}

QColor CanvasView::colorOf(const QString &color) const {
	static const auto presets = std::array<QColor, 6>{
		QColor(0xe9, 0x31, 0x47),
		QColor(0xec, 0x75, 0x00),
		QColor(0xe0, 0xac, 0x00),
		QColor(0x08, 0xb9, 0x4e),
		QColor(0x00, 0xbf, 0xbc),
		QColor(0x78, 0x52, 0xee),
	};
	if (color.size() == 1 && color[0] >= '1' && color[0] <= '6') {
		return presets[color[0].unicode() - '1'];
	} else if (color.startsWith('#')) {
		const auto result = QColor(color);
		if (result.isValid()) {
			return result;
		}
	}
	return _colors.sub;
}

QRectF CanvasView::connectHandle(const Node &node) const {
	const auto r = Px(7) / _zoom;
	const auto c = QPointF(node.rect.right() + r * 2.2, node.rect.center().y());
	return QRectF(c - QPointF(r, r), QSizeF(r * 2, r * 2));
}

QRectF CanvasView::resizeHandle(const Node &node) const {
	const auto r = Px(8) / _zoom;
	return QRectF(
		node.rect.bottomRight() - QPointF(r, r),
		QSizeF(r * 2, r * 2));
}

int CanvasView::nodeAt(QPointF world) const {
	// Cards over groups, the later over the earlier.
	for (auto pass = 0; pass != 2; ++pass) {
		for (auto i = int(_nodes.size()) - 1; i >= 0; --i) {
			const auto group = (_nodes[i].type == u"group"_q);
			if ((pass == 0) == group) {
				continue;
			}
			if (_nodes[i].rect.contains(world)) {
				return i;
			}
		}
	}
	return -1;
}

QPointF CanvasView::anchor(const Node &node, const QString &side) const {
	const auto &r = node.rect;
	if (side == u"top"_q) {
		return QPointF(r.center().x(), r.top());
	} else if (side == u"bottom"_q) {
		return QPointF(r.center().x(), r.bottom());
	} else if (side == u"left"_q) {
		return QPointF(r.left(), r.center().y());
	}
	return QPointF(r.right(), r.center().y());
}

QString CanvasView::sideToward(const Node &node, QPointF point) const {
	const auto c = node.rect.center();
	const auto dx = (point.x() - c.x()) / std::max(node.rect.width(), 1.);
	const auto dy = (point.y() - c.y()) / std::max(node.rect.height(), 1.);
	if (std::abs(dx) > std::abs(dy)) {
		return (dx > 0) ? u"right"_q : u"left"_q;
	}
	return (dy > 0) ? u"bottom"_q : u"top"_q;
}

int CanvasView::edgeAt(QPointF world) const {
	for (auto i = int(_edges.size()) - 1; i >= 0; --i) {
		const auto &edge = _edges[i];
		const auto from = indexOf(edge.from);
		const auto to = indexOf(edge.to);
		if (from < 0 || to < 0) {
			continue;
		}
		const auto &a = _nodes[from];
		const auto &b = _nodes[to];
		const auto p1 = anchor(a, edge.fromSide.isEmpty()
			? sideToward(a, b.rect.center())
			: edge.fromSide);
		const auto p2 = anchor(b, edge.toSide.isEmpty()
			? sideToward(b, a.rect.center())
			: edge.toSide);
		if (SegmentDistance(world, p1, p2) * _zoom < Px(6)) {
			return i;
		}
	}
	return -1;
}

void CanvasView::addText(QPointF world) {
	_nodes.push_back({
		.id = newId(),
		.type = u"text"_q,
		.rect = QRectF(
			world - QPointF(kCardWidth / 2., kCardHeight / 2.),
			QSizeF(kCardWidth, kCardHeight)),
	});
	_selected = int(_nodes.size()) - 1;
	_selectedEdge = -1;
	changed();
	editNode(_selected);
}

void CanvasView::addNote(QPointF world, const QString &rel) {
	_nodes.push_back({
		.id = newId(),
		.type = u"file"_q,
		.rect = QRectF(
			world - QPointF(kNoteWidth / 2., kNoteHeight / 2.),
			QSizeF(kNoteWidth, kNoteHeight)),
		.text = rel,
	});
	_selected = int(_nodes.size()) - 1;
	_selectedEdge = -1;
	changed();
}

void CanvasView::editNode(int index) {
	if (index < 0 || index >= int(_nodes.size()) || !_callbacks.editText) {
		return;
	}
	const auto id = _nodes[index].id;
	_callbacks.editText(_nodes[index].text, crl::guard(this, [=](QString text) {
		const auto i = indexOf(id);
		if (i >= 0) {
			_nodes[i].text = text;
			changed();
		}
	}));
}

void CanvasView::removeSelected() {
	if (_selectedEdge >= 0 && _selectedEdge < int(_edges.size())) {
		_edges.erase(_edges.begin() + _selectedEdge);
		_selectedEdge = -1;
		changed();
	} else if (_selected >= 0 && _selected < int(_nodes.size())) {
		const auto id = _nodes[_selected].id;
		_edges.erase(ranges::remove_if(_edges, [&](const Edge &edge) {
			return edge.from == id || edge.to == id;
		}), end(_edges));
		_nodes.erase(_nodes.begin() + _selected);
		_selected = -1;
		_drag = Drag::None;
		_carried.clear();
		changed();
	}
}

void CanvasView::paintEdge(QPainter &p, const Edge &edge) {
	const auto from = indexOf(edge.from);
	const auto to = indexOf(edge.to);
	if (from < 0 || to < 0) {
		return;
	}
	const auto &a = _nodes[from];
	const auto &b = _nodes[to];
	const auto p1 = anchor(a, edge.fromSide.isEmpty()
		? sideToward(a, b.rect.center())
		: edge.fromSide);
	const auto p2 = anchor(b, edge.toSide.isEmpty()
		? sideToward(b, a.rect.center())
		: edge.toSide);
	const auto selected = (_selectedEdge >= 0)
		&& (&_edges[_selectedEdge] == &edge);
	const auto color = edge.color.isEmpty()
		? (selected ? _colors.accent : _colors.sub)
		: colorOf(edge.color);
	auto pen = QPen(color, (selected ? 3. : 2.) / std::max(_zoom, 0.5));
	pen.setCapStyle(Qt::RoundCap);
	p.setPen(pen);
	p.setBrush(Qt::NoBrush);
	p.drawLine(p1, p2);
	const auto head = [&](QPointF tip, QPointF from) {
		const auto angle = std::atan2(tip.y() - from.y(), tip.x() - from.x());
		const auto size = 12.;
		const auto left = tip - QPointF(
			std::cos(angle - 0.45) * size,
			std::sin(angle - 0.45) * size);
		const auto right = tip - QPointF(
			std::cos(angle + 0.45) * size,
			std::sin(angle + 0.45) * size);
		p.setBrush(color);
		p.drawPolygon(QPolygonF{ tip, left, right });
	};
	if (edge.toArrow) {
		head(p2, p1);
	}
	if (edge.fromArrow) {
		head(p1, p2);
	}
	if (!edge.label.isEmpty()) {
		p.setPen(_colors.fg);
		p.setFont(st::normalFont->f);
		const auto mid = (p1 + p2) / 2.;
		const auto w = st::normalFont->width(edge.label) + 12;
		const auto h = st::normalFont->height + 6;
		const auto rect = QRectF(mid - QPointF(w / 2., h / 2.), QSizeF(w, h));
		p.setBrush(_colors.bg);
		p.setPen(Qt::NoPen);
		p.drawRoundedRect(rect, 4, 4);
		p.setPen(_colors.fg);
		p.drawText(rect, Qt::AlignCenter, edge.label);
	}
}

void CanvasView::paintNode(QPainter &p, const Node &node, bool selected) {
	const auto accent = node.color.isEmpty()
		? WithAlpha(_colors.sub, 0.6)
		: colorOf(node.color);
	const auto radius = 10.;
	if (node.type == u"group"_q) {
		p.setPen(QPen(selected ? _colors.accent : accent, 2. / _zoom));
		p.setBrush(WithAlpha(accent, 0.06));
		p.drawRoundedRect(node.rect, radius, radius);
		if (!node.text.isEmpty()) {
			auto font = st::semiboldFont->f;
			font.setPixelSize(22);
			p.setFont(font);
			p.setPen(_colors.fg);
			p.drawText(
				QRectF(node.rect.x(), node.rect.y() - 34, node.rect.width(), 30),
				Qt::AlignLeft | Qt::AlignBottom,
				node.text);
		}
		return;
	}
	auto fill = _colors.dark ? QColor(0x26, 0x28, 0x2d) : QColor(0xfb, 0xfb, 0xfc);
	if (!node.color.isEmpty()) {
		fill = QColor(
			(fill.red() * 9 + accent.red()) / 10,
			(fill.green() * 9 + accent.green()) / 10,
			(fill.blue() * 9 + accent.blue()) / 10);
	}
	p.setPen(QPen(selected ? _colors.accent : accent, (selected ? 3. : 1.5) / _zoom));
	p.setBrush(fill);
	p.drawRoundedRect(node.rect, radius, radius);

	const auto inner = node.rect.marginsRemoved({ 14, 12, 14, 12 });
	auto font = st::normalFont->f;
	font.setPixelSize(16);
	p.save();
	p.setClipRect(node.rect.marginsRemoved({ 2, 2, 2, 2 }));
	if (node.type == u"file"_q) {
		const auto path = _callbacks.resolve
			? _callbacks.resolve(node.text)
			: QString();
		if (!path.isEmpty() && IsImageName(path)) {
			auto i = _images.find(path);
			if (i == end(_images)) {
				auto reader = QImageReader(path);
				reader.setAutoTransform(true);
				auto image = reader.read();
				if (!image.isNull() && image.width() > 1600) {
					image = image.scaledToWidth(1600, Qt::SmoothTransformation);
				}
				i = _images.emplace(path, std::move(image)).first;
			}
			if (!i->second.isNull()) {
				const auto size = i->second.size().scaled(
					node.rect.size().toSize(),
					Qt::KeepAspectRatio);
				const auto target = QRectF(
					node.rect.center() - QPointF(size.width() / 2., size.height() / 2.),
					QSizeF(size));
				auto clip = QPainterPath();
				clip.addRoundedRect(node.rect, radius, radius);
				p.setClipPath(clip);
				p.drawImage(target, i->second);
			}
		} else {
			auto bold = st::semiboldFont->f;
			bold.setPixelSize(18);
			p.setFont(bold);
			p.setPen(_colors.accent);
			const auto title = node.text.section('/', -1).replace(
				u".md"_q,
				QString());
			p.drawText(
				QRectF(inner.x(), inner.y(), inner.width(), 26),
				Qt::AlignLeft | Qt::AlignVCenter,
				title);
			auto preview = _callbacks.textOf
				? _callbacks.textOf(node.text).left(1500)
				: QString();
			if (preview.startsWith(u"# "_q)) {
				preview = preview.section('\n', 1);
			}
			DrawMarkdown(
				p,
				preview.trimmed(),
				inner.adjusted(0, 32, 0, 0),
				_colors.fg,
				_colors.accent,
				15);
		}
	} else if (node.type == u"text"_q && !node.text.isEmpty()) {
		DrawMarkdown(p, node.text, inner, _colors.fg, _colors.accent, 16);
	} else {
		p.setFont(font);
		p.setPen((node.type == u"link"_q) ? _colors.accent : _colors.sub);
		p.drawText(
			inner,
			Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap,
			node.text.isEmpty() ? u"Double click to write"_q : node.text);
	}
	p.restore();
	if (selected) {
		p.setPen(QPen(_colors.accent, 1.5 / _zoom));
		p.setBrush(_colors.bg);
		p.drawEllipse(connectHandle(node));
		p.setBrush(_colors.accent);
		p.drawRect(resizeHandle(node).marginsRemoved(
			QMarginsF(3 / _zoom, 3 / _zoom, 3 / _zoom, 3 / _zoom)));
	}
}

void CanvasView::paintEvent(QPaintEvent *e) {
	if (_fitPending && width() > 0) {
		_fitPending = false;
		fit();
	}
	auto p = QPainter(this);
	PainterHighQualityEnabler hq(p);
	p.fillRect(rect(), _colors.bg);

	// Dots of the board.
	const auto step = 40. * _zoom;
	if (step > 8.) {
		const auto origin = toScreen(QPointF());
		auto x0 = std::fmod(origin.x(), step);
		auto y0 = std::fmod(origin.y(), step);
		if (x0 < 0) x0 += step;
		if (y0 < 0) y0 += step;
		auto points = QVector<QPointF>();
		for (auto x = x0; x < width(); x += step) {
			for (auto y = y0; y < height(); y += step) {
				points.push_back({ x, y });
			}
		}
		auto pen = QPen(WithAlpha(_colors.sub, 0.35), Px(2));
		pen.setCapStyle(Qt::RoundCap);
		p.setPen(pen);
		p.drawPoints(points);
	}

	p.save();
	p.translate(width() / 2., height() / 2.);
	p.scale(_zoom, _zoom);
	p.translate(-_center);
	for (auto i = 0; i != int(_nodes.size()); ++i) {
		if (_nodes[i].type == u"group"_q) {
			paintNode(p, _nodes[i], i == _selected);
		}
	}
	for (const auto &edge : _edges) {
		paintEdge(p, edge);
	}
	for (auto i = 0; i != int(_nodes.size()); ++i) {
		if (_nodes[i].type != u"group"_q) {
			paintNode(p, _nodes[i], i == _selected);
		}
	}
	if (_drag == Drag::Connect && _selected >= 0) {
		auto pen = QPen(_colors.accent, 2. / _zoom);
		pen.setStyle(Qt::DashLine);
		p.setPen(pen);
		p.drawLine(connectHandle(_nodes[_selected]).center(), _point);
	}
	p.restore();

	if (_nodes.empty()) {
		p.setPen(_colors.sub);
		p.setFont(st::normalFont);
		p.drawText(
			rect().marginsRemoved({ 24, 24, 24, 24 }),
			Qt::AlignCenter | Qt::TextWordWrap,
			u"Double click to add a card, right click to add a note or a "
				"group. Drag the dot on the right of a card to another card "
				"to connect them. Obsidian opens this board too."_q);
	}
}

void CanvasView::mousePressEvent(QMouseEvent *e) {
	setFocus();
	const auto world = toWorld(e->position());
	_press = world;
	_pressScreen = e->pos();
	_pressCenter = _center;
	if (e->button() == Qt::MiddleButton) {
		_drag = Drag::Pan;
		return;
	} else if (e->button() != Qt::LeftButton) {
		return;
	}
	if (_selected >= 0 && _selected < int(_nodes.size())) {
		const auto &node = _nodes[_selected];
		if (connectHandle(node).contains(world)) {
			_drag = Drag::Connect;
			_point = world;
			return;
		} else if (resizeHandle(node).contains(world)) {
			_drag = Drag::Resize;
			_pressRect = node.rect;
			return;
		}
	}
	const auto index = nodeAt(world);
	if (index >= 0) {
		_selected = index;
		_selectedEdge = -1;
		_drag = Drag::Move;
		_pressRect = _nodes[index].rect;
		_carried.clear();
		if (_nodes[index].type == u"group"_q) {
			for (auto i = 0; i != int(_nodes.size()); ++i) {
				if (i != index && _pressRect.contains(_nodes[i].rect)) {
					_carried.emplace_back(i, _nodes[i].rect.topLeft());
				}
			}
		}
	} else {
		_selected = -1;
		_selectedEdge = edgeAt(world);
		_drag = (_selectedEdge >= 0) ? Drag::None : Drag::Pan;
	}
	update();
}

void CanvasView::mouseMoveEvent(QMouseEvent *e) {
	const auto world = toWorld(e->position());
	switch (_drag) {
	case Drag::Pan:
		_center = _pressCenter
			- QPointF(e->pos() - _pressScreen) / _zoom;
		setCursor(style::cur_default);
		update();
		return;
	case Drag::Move: {
		const auto delta = world - _press;
		_nodes[_selected].rect.moveTopLeft(_pressRect.topLeft() + delta);
		for (const auto &[i, from] : _carried) {
			_nodes[i].rect.moveTopLeft(from + delta);
		}
		update();
	} return;
	case Drag::Resize: {
		const auto delta = world - _press;
		_nodes[_selected].rect.setSize(QSizeF(
			std::max(_pressRect.width() + delta.x(), kMinSize),
			std::max(_pressRect.height() + delta.y(), kMinSize)));
		update();
	} return;
	case Drag::Connect:
		_point = world;
		update();
		return;
	case Drag::None: break;
	}
	const auto over = nodeAt(world) >= 0 || edgeAt(world) >= 0;
	setCursor(over ? style::cur_pointer : style::cur_default);
}

void CanvasView::mouseReleaseEvent(QMouseEvent *e) {
	const auto drag = std::exchange(_drag, Drag::None);
	const auto world = toWorld(e->position());
	if (drag == Drag::Connect && _selected >= 0) {
		const auto target = nodeAt(world);
		if (target >= 0 && target != _selected) {
			const auto &from = _nodes[_selected];
			const auto &to = _nodes[target];
			_edges.push_back({
				.id = newId(),
				.from = from.id,
				.to = to.id,
				.fromSide = sideToward(from, to.rect.center()),
				.toSide = sideToward(to, from.rect.center()),
			});
			changed();
		}
		update();
	} else if (drag == Drag::Move || drag == Drag::Resize) {
		if (_selected >= 0 && _nodes[_selected].rect != _pressRect) {
			changed();
		}
	}
}

void CanvasView::mouseDoubleClickEvent(QMouseEvent *e) {
	const auto world = toWorld(e->position());
	const auto index = nodeAt(world);
	if (index < 0) {
		addText(world);
		return;
	}
	const auto &node = _nodes[index];
	if (node.type == u"file"_q) {
		const auto path = _callbacks.resolve
			? _callbacks.resolve(node.text)
			: QString();
		if (node.text.endsWith(u".md"_q, Qt::CaseInsensitive)) {
			if (_callbacks.openNote) {
				saveNow();
				_callbacks.openNote(node.text);
			}
		} else if (!path.isEmpty()) {
			File::Launch(path);
		}
	} else if (node.type == u"link"_q) {
		File::OpenUrl(node.text);
	} else {
		editNode(index);
	}
}

void CanvasView::wheelEvent(QWheelEvent *e) {
	if (e->modifiers() & Qt::ControlModifier || e->angleDelta().y()) {
		const auto delta = e->angleDelta().y();
		if (!delta) {
			return;
		}
		const auto before = toWorld(e->position());
		_zoom = std::clamp(
			_zoom * std::pow(1.15, delta / 120.),
			kMinZoom,
			kMaxZoom);
		_center += before - toWorld(e->position());
		update();
	} else {
		_center -= QPointF(e->pixelDelta()) / _zoom;
		update();
	}
}

void CanvasView::keyPressEvent(QKeyEvent *e) {
	if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) {
		removeSelected();
	} else if (e->key() == Qt::Key_Escape) {
		_selected = _selectedEdge = -1;
		update();
	} else if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter)
		&& _selected >= 0) {
		editNode(_selected);
	} else {
		RpWidget::keyPressEvent(e);
	}
}

void CanvasView::contextMenuEvent(QContextMenuEvent *e) {
	const auto world = toWorld(QPointF(e->pos()));
	const auto index = nodeAt(world);
	const auto edge = (index < 0) ? edgeAt(world) : -1;
	_menu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::popupMenuWithIcons);
	const auto menu = _menu.get();
	const auto colors = std::array<std::pair<QString, QString>, 7>{ {
		{ u"No color"_q, QString() },
		{ u"Red"_q, u"1"_q },
		{ u"Orange"_q, u"2"_q },
		{ u"Yellow"_q, u"3"_q },
		{ u"Green"_q, u"4"_q },
		{ u"Cyan"_q, u"5"_q },
		{ u"Purple"_q, u"6"_q },
	} };
	if (index >= 0) {
		_selected = index;
		_selectedEdge = -1;
		const auto id = _nodes[index].id;
		const auto type = _nodes[index].type;
		if (type == u"text"_q || type == u"group"_q) {
			menu->addAction(
				(type == u"group"_q) ? u"Rename group"_q : u"Edit"_q,
				crl::guard(this, [=] { editNode(indexOf(id)); }),
				&st::menuIconEdit);
		}
		for (const auto &[name, value] : colors) {
			menu->addAction(name, crl::guard(this, [=] {
				const auto i = indexOf(id);
				if (i >= 0) {
					_nodes[i].color = value;
					changed();
				}
			}));
		}
		menu->addAction(u"Delete"_q, crl::guard(this, [=] {
			_selected = indexOf(id);
			_selectedEdge = -1;
			removeSelected();
		}), &st::menuIconDelete);
	} else if (edge >= 0) {
		_selectedEdge = edge;
		_selected = -1;
		const auto id = _edges[edge].id;
		const auto find = [=] {
			for (auto i = 0; i != int(_edges.size()); ++i) {
				if (_edges[i].id == id) {
					return i;
				}
			}
			return -1;
		};
		menu->addAction(u"Label…"_q, crl::guard(this, [=] {
			const auto i = find();
			if (i >= 0 && _callbacks.editText) {
				_callbacks.editText(_edges[i].label, crl::guard(this, [=](
						QString text) {
					const auto j = find();
					if (j >= 0) {
						_edges[j].label = text.simplified();
						changed();
					}
				}));
			}
		}), &st::menuIconEdit);
		menu->addAction(u"Arrows on both ends"_q, crl::guard(this, [=] {
			const auto i = find();
			if (i >= 0) {
				_edges[i].fromArrow = !_edges[i].fromArrow;
				changed();
			}
		}));
		menu->addAction(u"Delete"_q, crl::guard(this, [=] {
			_selectedEdge = find();
			removeSelected();
		}), &st::menuIconDelete);
	} else {
		menu->addAction(u"Add a card"_q, crl::guard(this, [=] {
			addText(world);
		}), &st::menuIconEdit);
		menu->addAction(u"Add a note…"_q, crl::guard(this, [=] {
			if (_callbacks.chooseNote) {
				_callbacks.chooseNote(crl::guard(this, [=](QString rel) {
					addNote(world, rel);
				}));
			}
		}), &st::menuIconAddToFolder);
		menu->addAction(u"Add a group"_q, crl::guard(this, [=] {
			_nodes.insert(_nodes.begin(), Node{
				.id = newId(),
				.type = u"group"_q,
				.rect = QRectF(world, QSizeF(600, 400)),
				.text = u"Group"_q,
			});
			_selected = 0;
			changed();
			editNode(0);
		}), &st::menuIconGroups);
		menu->addAction(u"Fit to the window"_q, crl::guard(this, [=] {
			fit();
			update();
		}));
	}
	update();
	menu->popup(e->globalPos());
}

} // namespace Xogram::Notes
