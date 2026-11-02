// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/editor/studio.h"

#include "xogram/editor/animation.h"
#include "xogram/editor/color_panel.h"
#include "xogram/editor/layers.h"
#include "xogram/editor/shortcuts.h"
#include "xogram/editor/tools.h"

#include "xogram/plugins/xogram_plugins.h"
#include "xogram/plugins/xogram_plugins_internal.h"

#include "core/file_utilities.h"
#include "ui/layers/show.h"
#include "ui/painter.h"
#include "ui/widgets/scroll_area.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_widgets.h"

#include <QtCore/QDir>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtGui/QFontDatabase>
#include <QtGui/QMouseEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLineEdit>

#include <cmath>

namespace Xogram::EditorExt {
namespace {

[[nodiscard]] int Px(int value) {
	return style::ConvertScale(value);
}

[[nodiscard]] QFont Font(int size, int weight = QFont::Normal) {
	auto result = st::normalFont->f;
	result.setPixelSize(Px(size));
	result.setWeight(QFont::Weight(weight));
	return result;
}

// --- small widgets -----------------------------------------------------------

class Label final : public Ui::RpWidget {
public:
	Label(QWidget *parent, QString text, bool title)
	: RpWidget(parent)
	, _text(std::move(text))
	, _title(title) {
	}

protected:
	int resizeGetHeight(int newWidth) override {
		if (_title) {
			return Px(30);
		}
		const auto metrics = QFontMetrics(Font(12));
		const auto bounds = metrics.boundingRect(
			QRect(0, 0, std::max(newWidth, 1), 10000),
			Qt::TextWordWrap,
			_text);
		return std::max(bounds.height() + Px(6), Px(22));
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		p.setFont(Font(_title ? 13 : 12, _title ? QFont::DemiBold : QFont::Normal));
		p.setPen(_title ? Look::Text() : Look::Sub());
		p.drawText(
			rect(),
			Qt::AlignLeft | Qt::AlignBottom | (_title ? 0 : Qt::TextWordWrap),
			_text);
	}

private:
	QString _text;
	bool _title = false;

};

// A row of pill buttons, wrapping to new lines.
class Chips final : public Ui::RpWidget {
public:
	struct Chip {
		QString text;
		Fn<void()> click;
		bool active = false;
		QColor swatch; // a color dot before the text when valid
	};

	Chips(QWidget *parent, std::vector<Chip> chips)
	: RpWidget(parent)
	, _chips(std::move(chips)) {
		setCursor(style::cur_pointer);
		setMouseTracking(true);
	}

protected:
	int resizeGetHeight(int newWidth) override {
		layout(newWidth);
		return _height;
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		p.setFont(Font(12, QFont::DemiBold));
		for (auto i = 0; i != int(_chips.size()); ++i) {
			const auto &chip = _chips[i];
			const auto rect = _rects[i];
			p.setPen(Qt::NoPen);
			p.setBrush(chip.active
				? Look::Accent()
				: (i == _over)
				? Look::CardOver()
				: Look::Card());
			p.drawRoundedRect(rect, rect.height() / 2., rect.height() / 2.);
			auto textRect = rect;
			if (chip.swatch.isValid()) {
				const auto size = Px(12);
				const auto dot = QRect(
					rect.x() + Px(10),
					rect.y() + (rect.height() - size) / 2,
					size,
					size);
				p.setBrush(chip.swatch);
				p.setPen(QPen(QColor(255, 255, 255, 120), 1));
				p.drawEllipse(dot);
				textRect.setLeft(dot.right() + Px(2));
			}
			p.setPen(Look::Text());
			p.drawText(textRect, Qt::AlignCenter, chip.text);
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		const auto over = indexAt(e->pos());
		if (_over != over) {
			_over = over;
			update();
		}
	}

	void leaveEventHook(QEvent *e) override {
		_over = -1;
		update();
	}

	void mousePressEvent(QMouseEvent *e) override {
		const auto index = indexAt(e->pos());
		if (index >= 0 && _chips[index].click) {
			const auto click = _chips[index].click;
			click();
		}
	}

private:
	[[nodiscard]] int indexAt(QPoint point) const {
		for (auto i = 0; i != int(_rects.size()); ++i) {
			if (_rects[i].contains(point)) {
				return i;
			}
		}
		return -1;
	}

	void layout(int width) {
		_rects.clear();
		const auto metrics = QFontMetrics(Font(12, QFont::DemiBold));
		const auto height = Px(30);
		const auto skip = Px(6);
		auto x = 0;
		auto y = 0;
		for (const auto &chip : _chips) {
			const auto w = metrics.horizontalAdvance(chip.text)
				+ Px(chip.swatch.isValid() ? 40 : 24);
			if (x > 0 && x + w > width) {
				x = 0;
				y += height + skip;
			}
			_rects.push_back(QRect(x, y, std::min(w, width), height));
			x += w + skip;
		}
		_height = _rects.empty() ? 0 : (y + height);
	}

	std::vector<Chip> _chips;
	std::vector<QRect> _rects;
	int _height = 0;
	int _over = -1;

};

// "Label ........ value" with a track under it; an optional color dot.
class Slider final : public Ui::RpWidget {
public:
	struct Args {
		QString label;
		double value = 0.;
		double min = 0.;
		double max = 1.;
		int decimals = 2;
		QString suffix;
		double display = 1.; // shown value = value * display
		Fn<void(double)> changed;
		std::optional<QColor> color;
		Fn<void(QPoint global)> colorClick;
	};

	Slider(QWidget *parent, Args args)
	: RpWidget(parent)
	, _args(std::move(args)) {
		setCursor(style::cur_pointer);
	}

	void setColor(QColor color) {
		_args.color = color;
		update();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		return Px(44);
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		p.setFont(Font(12));
		p.setPen(Look::Text());
		const auto top = QRect(0, 0, width(), Px(22));
		p.drawText(top, Qt::AlignLeft | Qt::AlignVCenter, _args.label);
		const auto shown = _args.value * _args.display;
		p.setPen(Look::Sub());
		p.drawText(
			top,
			Qt::AlignRight | Qt::AlignVCenter,
			QString::number(shown, 'f', _args.decimals) + _args.suffix);
		if (_args.color) {
			const auto dot = colorRect();
			p.setPen(QPen(QColor(255, 255, 255, 140), 1));
			p.setBrush(*_args.color);
			p.drawEllipse(dot);
		}
		const auto track = trackRect();
		p.setPen(Qt::NoPen);
		p.setBrush(Look::Card());
		p.drawRoundedRect(track, track.height() / 2., track.height() / 2.);
		const auto ratio = (_args.value - _args.min)
			/ std::max(_args.max - _args.min, 1e-9);
		auto filled = track;
		filled.setWidth(int(track.width() * std::clamp(ratio, 0., 1.)));
		p.setBrush(Look::Accent());
		p.drawRoundedRect(filled, track.height() / 2., track.height() / 2.);
		p.setBrush(Look::Text());
		p.drawEllipse(
			QPointF(filled.right(), track.center().y() + 0.5),
			Px(7),
			Px(7));
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (_args.color && colorRect().marginsAdded({ 6, 6, 6, 6 }).contains(e->pos())) {
			if (_args.colorClick) {
				_args.colorClick(e->globalPosition().toPoint());
			}
			return;
		}
		_dragging = true;
		dragTo(e->pos().x());
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_dragging) {
			dragTo(e->pos().x());
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		_dragging = false;
	}

private:
	[[nodiscard]] QRect trackRect() const {
		return QRect(Px(4), Px(30), width() - Px(8), Px(6));
	}

	[[nodiscard]] QRect colorRect() const {
		const auto metrics = QFontMetrics(Font(12));
		const auto x = metrics.horizontalAdvance(_args.label) + Px(10);
		return QRect(x, Px(4), Px(14), Px(14));
	}

	void dragTo(int x) {
		const auto track = trackRect();
		const auto ratio = std::clamp(
			(x - track.x()) / double(std::max(track.width(), 1)),
			0.,
			1.);
		auto value = _args.min + ratio * (_args.max - _args.min);
		// Round to what is shown: "45%" of 0..1 is 0.45.
		const auto precision = std::pow(10., _args.decimals)
			* std::max(_args.display, 1e-9);
		value = std::round(value * precision) / precision;
		if (value != _args.value) {
			_args.value = value;
			update();
			if (_args.changed) {
				_args.changed(value);
			}
		}
	}

	Args _args;
	bool _dragging = false;

};

// Grid of tiles with an image and a caption.
class Tiles final : public Ui::RpWidget {
public:
	struct Tile {
		QString caption;
		Fn<QImage(QSize)> image;
		Fn<void()> click;
		bool selected = false;
		Fn<void(QPoint global)> context; // right click
	};

	Tiles(QWidget *parent, std::vector<Tile> tiles, int columns, int imageHeight)
	: RpWidget(parent)
	, _tiles(std::move(tiles))
	, _columns(columns)
	, _imageHeight(imageHeight) {
		setCursor(style::cur_pointer);
		setMouseTracking(true);
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto rows = (int(_tiles.size()) + _columns - 1) / _columns;
		return rows * (tileHeight() + Px(8));
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto clip = e->rect();
		for (auto i = 0; i != int(_tiles.size()); ++i) {
			const auto rect = tileRect(i);
			if (!rect.intersects(clip)) {
				continue;
			}
			auto &tile = _tiles[i];
			p.setPen(Qt::NoPen);
			p.setBrush((i == _over) ? Look::CardOver() : Look::Card());
			p.drawRoundedRect(rect, Px(10), Px(10));
			const auto imageRect = QRect(
				rect.x() + Px(6),
				rect.y() + Px(6),
				rect.width() - Px(12),
				_imageHeight);
			auto &cache = _cache[i];
			if (cache.isNull() || cache.size() != imageRect.size() * style::DevicePixelRatio()) {
				cache = tile.image(imageRect.size());
			}
			{
				auto path = QPainterPath();
				path.addRoundedRect(imageRect, Px(6), Px(6));
				p.save();
				p.setClipPath(path);
				p.drawImage(imageRect, cache);
				p.restore();
			}
			p.setFont(Font(11));
			p.setPen(Look::Text());
			p.drawText(
				QRect(rect.x() + Px(6), imageRect.bottom() + Px(2), rect.width() - Px(12), Px(18)),
				Qt::AlignLeft | Qt::AlignVCenter,
				QFontMetrics(Font(11)).elidedText(
					tile.caption,
					Qt::ElideRight,
					rect.width() - Px(12)));
			if (tile.selected) {
				p.setBrush(Qt::NoBrush);
				p.setPen(QPen(Look::Accent(), Px(2)));
				p.drawRoundedRect(rect.marginsRemoved({ 1, 1, 1, 1 }), Px(10), Px(10));
			}
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		const auto over = indexAt(e->pos());
		if (_over != over) {
			_over = over;
			update();
		}
	}

	void leaveEventHook(QEvent *e) override {
		_over = -1;
		update();
	}

	void mousePressEvent(QMouseEvent *e) override {
		const auto index = indexAt(e->pos());
		if (index >= 0) {
			for (auto i = 0; i != int(_tiles.size()); ++i) {
				_tiles[i].selected = (i == index);
			}
			update();
			const auto tile = _tiles[index];
			if (tile.click) {
				tile.click();
			}
			if (e->button() == Qt::RightButton && tile.context) {
				tile.context(e->globalPosition().toPoint());
			}
		}
	}

private:
	[[nodiscard]] int tileHeight() const {
		return _imageHeight + Px(30);
	}

	[[nodiscard]] QRect tileRect(int index) const {
		const auto skip = Px(8);
		const auto w = (width() - (_columns - 1) * skip) / _columns;
		const auto row = index / _columns;
		const auto column = index % _columns;
		return QRect(
			column * (w + skip),
			row * (tileHeight() + skip),
			w,
			tileHeight());
	}

	[[nodiscard]] int indexAt(QPoint point) const {
		for (auto i = 0; i != int(_tiles.size()); ++i) {
			if (tileRect(i).contains(point)) {
				return i;
			}
		}
		return -1;
	}

	std::vector<Tile> _tiles;
	base::flat_map<int, QImage> _cache;
	int _columns = 2;
	int _imageHeight = 0;
	int _over = -1;

};

class Preview final : public Ui::RpWidget {
public:
	Preview(QWidget *parent, Fn<QImage(QSize)> render)
	: RpWidget(parent)
	, _render(std::move(render)) {
	}

	void refresh() {
		_cache = QImage();
		update();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		return Px(90);
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		if (_cache.isNull() || _cache.size() != size() * style::DevicePixelRatio()) {
			_cache = _render(size());
		}
		auto path = QPainterPath();
		path.addRoundedRect(rect(), Px(10), Px(10));
		p.setClipPath(path);
		p.drawImage(rect(), _cache);
	}

private:
	Fn<QImage(QSize)> _render;
	QImage _cache;

};

class LineField final : public Ui::RpWidget {
public:
	LineField(QWidget *parent, QString text, QString placeholder, Fn<void(QString)> changed)
	: RpWidget(parent)
	, _field(Ui::CreateChild<QLineEdit>(this)) {
		_field->setText(text);
		_field->setPlaceholderText(placeholder);
		_field->setFrame(false);
		_field->setStyleSheet(u"QLineEdit{background:#2e2e32;color:white;"
			"border-radius:8px;padding:4px 10px;}"_q);
		QObject::connect(_field, &QLineEdit::textChanged, [=](const QString &value) {
			changed(value);
		});
	}

	void setFocusInside() {
		_field->setFocus();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		_field->setGeometry(0, Px(4), newWidth, Px(30));
		return Px(38);
	}

private:
	not_null<QLineEdit*> _field;

};

class FontList final : public Ui::RpWidget {
public:
	FontList(QWidget *parent, QStringList families, QString current, Fn<void(QString)> chosen)
	: RpWidget(parent)
	, _families(std::move(families))
	, _current(std::move(current))
	, _chosen(std::move(chosen)) {
		setCursor(style::cur_pointer);
		setMouseTracking(true);
	}

protected:
	int resizeGetHeight(int newWidth) override {
		return int(_families.size()) * rowHeight();
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		const auto clip = e->rect();
		const auto from = std::max(clip.top() / rowHeight(), 0);
		const auto till = std::min(
			clip.bottom() / rowHeight() + 1,
			int(_families.size()) - 1);
		for (auto i = from; i <= till; ++i) {
			const auto rect = QRect(0, i * rowHeight(), width(), rowHeight());
			const auto &family = _families[i];
			if (i == _over || family == _current) {
				p.setPen(Qt::NoPen);
				p.setBrush(family == _current ? Look::Accent() : Look::Card());
				p.drawRoundedRect(rect.marginsRemoved({ 0, 1, 0, 1 }), Px(8), Px(8));
			}
			auto font = QFont(family);
			font.setPixelSize(Px(17));
			p.setFont(font);
			p.setPen(Look::Text());
			const auto text = family.isEmpty() ? u"Default"_q : family;
			p.drawText(
				rect.marginsRemoved({ Px(10), 0, Px(10), 0 }),
				Qt::AlignLeft | Qt::AlignVCenter,
				QFontMetrics(font).elidedText(text, Qt::ElideRight, rect.width() - Px(20)));
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		const auto over = e->pos().y() / rowHeight();
		if (_over != over) {
			_over = over;
			update();
		}
	}

	void leaveEventHook(QEvent *e) override {
		_over = -1;
		update();
	}

	void mousePressEvent(QMouseEvent *e) override {
		const auto index = e->pos().y() / rowHeight();
		if (index >= 0 && index < int(_families.size())) {
			_chosen(_families[index]);
		}
	}

private:
	[[nodiscard]] int rowHeight() const {
		return Px(36);
	}

	QStringList _families;
	QString _current;
	Fn<void(QString)> _chosen;
	int _over = -1;

};

class LayerList final : public Ui::RpWidget {
public:
	explicit LayerList(QWidget *parent) : RpWidget(parent) {
		setMouseTracking(true);
		refresh();
	}

	void refresh() {
		_layers.clear();
		const auto scene = ActiveScene();
		for (const auto layer : Layers(scene)) {
			_layers.insert(_layers.begin(), layer.get()); // top first
		}
		_active = ActiveLayer(scene);
		resizeToWidth(width());
		update();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		return std::max(int(_layers.size()), 1) * rowHeight();
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		for (auto i = 0; i != int(_layers.size()); ++i) {
			const auto layer = _layers[i];
			const auto rect = rowRect(i);
			p.setPen(Qt::NoPen);
			p.setBrush(layer == _active
				? Look::Accent()
				: (i == _over)
				? Look::CardOver()
				: Look::Card());
			p.drawRoundedRect(rect, Px(10), Px(10));
			const auto eye = eyeRect(i);
			const auto visible = layer->isVisible();
			p.setPen(QPen(visible ? Look::Text() : Look::Sub(), Px(2)));
			p.setBrush(Qt::NoBrush);
			auto shape = QPainterPath();
			shape.moveTo(eye.left(), eye.center().y());
			shape.quadTo(eye.center().x(), eye.top() - Px(2), eye.right(), eye.center().y());
			shape.quadTo(eye.center().x(), eye.bottom() + Px(2), eye.left(), eye.center().y());
			p.drawPath(shape);
			if (visible) {
				p.setBrush(Look::Text());
				p.drawEllipse(QPointF(eye.center()), Px(2.5), Px(2.5));
			} else {
				p.drawLine(eye.topLeft(), eye.bottomRight());
			}
			p.setFont(Font(13, QFont::DemiBold));
			p.setPen(visible ? Look::Text() : Look::Sub());
			const auto textLeft = eye.right() + Px(12);
			auto info = u"%1 · %2%"_q.arg(CountItems(layer)).arg(
				int(std::round(layer->layerOpacity() * 100)));
			if (layer->blend() != LayerBlend::Normal) {
				info = LayerBlendName(layer->blend()) + u" · "_q + info;
			}
			const auto infoWidth = QFontMetrics(Font(11)).horizontalAdvance(info);
			p.drawText(
				QRect(textLeft, rect.y(), rect.right() - textLeft - infoWidth - Px(16), rect.height()),
				Qt::AlignLeft | Qt::AlignVCenter,
				QFontMetrics(Font(13, QFont::DemiBold)).elidedText(
					layer->name(),
					Qt::ElideRight,
					rect.right() - textLeft - infoWidth - Px(16)));
			p.setFont(Font(11));
			p.setPen(layer == _active ? Look::Text() : Look::Sub());
			p.drawText(rect.marginsRemoved({ 0, 0, Px(12), 0 }), Qt::AlignRight | Qt::AlignVCenter, info);
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		const auto over = indexAt(e->pos());
		if (over != _over) {
			_over = over;
			update();
		}
		setCursor(over >= 0 ? style::cur_pointer : style::cur_default);
	}

	void leaveEventHook(QEvent *e) override {
		_over = -1;
		update();
	}

	void mousePressEvent(QMouseEvent *e) override {
		const auto index = indexAt(e->pos());
		if (index < 0) {
			return;
		}
		const auto layer = _layers[index];
		if (eyeRect(index).marginsAdded({ 6, 6, 6, 6 }).contains(e->pos())) {
			layer->setVisible(!layer->isVisible());
			update();
			return;
		}
		SetActiveLayer(layer);
	}

private:
	[[nodiscard]] int rowHeight() const {
		return Px(46);
	}

	[[nodiscard]] QRect rowRect(int index) const {
		return QRect(0, index * rowHeight(), width(), rowHeight() - Px(6));
	}

	[[nodiscard]] QRect eyeRect(int index) const {
		const auto row = rowRect(index);
		return QRect(row.x() + Px(14), row.center().y() - Px(5), Px(18), Px(10));
	}

	[[nodiscard]] int indexAt(QPoint point) const {
		const auto index = point.y() / rowHeight();
		return (index >= 0 && index < int(_layers.size())) ? index : -1;
	}

	std::vector<LayerItem*> _layers;
	LayerItem *_active = nullptr;
	int _over = -1;

};

[[nodiscard]] QImage StyleSample(
		const TextStylePreset &preset,
		QSize size,
		QColor fallback) {
	const auto ratio = style::DevicePixelRatio();
	auto result = QImage(size * ratio, QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(ratio);
	const auto color = preset.color.value_or(fallback);
	const auto dark = (color.lightnessF() < 0.35);
	result.fill(dark ? QColor(235, 235, 240) : QColor(70, 70, 78));
	auto p = QPainter(&result);
	auto hq = PainterHighQualityEnabler(p);
	const auto fontSize = size.height() * 0.52;
	auto font = QFont();
	font.setPixelSize(int(fontSize));
	font.setWeight(QFont::DemiBold);
	{
		const auto guard = LookGuard(&preset.look);
		ApplyLookToFont(font);
	}
	const auto draw = [&](QPainter &q) {
		q.setFont(font);
		q.drawText(QRect(QPoint(), size), Qt::AlignCenter, u"Abc"_q);
	};
	if (preset.look.hasEffects()) {
		PaintStyledText(p, size, preset.look, color, fontSize, draw);
	} else {
		p.setPen(color);
		draw(p);
	}
	return result;
}

[[nodiscard]] QString BlendName(BrushPreset::Blend blend) {
	using Blend = BrushPreset::Blend;
	switch (blend) {
	case Blend::Multiply: return u"Multiply"_q;
	case Blend::Screen: return u"Screen"_q;
	case Blend::Overlay: return u"Overlay"_q;
	case Blend::Darken: return u"Darken"_q;
	case Blend::Lighten: return u"Lighten"_q;
	case Blend::Add: return u"Add (glow)"_q;
	case Blend::Normal: break;
	}
	return u"Normal"_q;
}


// The small window on a right click: the main settings of the brush.
class QuickBrush final : public Ui::RpWidget {
public:
	struct Callbacks {
		Fn<void(const BrushPreset&)> changed;
		Fn<void(BrushPreset)> save;
		Fn<void(BrushPreset)> more;
	};

	QuickBrush(QWidget *parent, BrushPreset brush, Callbacks callbacks)
	: RpWidget(parent)
	, _brush(std::move(brush))
	, _callbacks(std::move(callbacks))
	, _content(Ui::CreateChild<Ui::VerticalLayout>(this)) {
		const auto add = [&](
				QString label,
				double BrushPreset::*field,
				double min,
				double max,
				QString suffix,
				double display) {
			_content->add(object_ptr<Slider>(_content, Slider::Args{
				.label = std::move(label),
				.value = _brush.*field,
				.min = min,
				.max = max,
				.decimals = 0,
				.suffix = std::move(suffix),
				.display = display,
				.changed = [=](double value) {
					_brush.*field = value;
					if (field == &BrushPreset::hardness
						&& _brush.tip == BrushPreset::Tip::Round) {
						auto copy = _brush;
						copy.tipImage = QImage();
						if (auto fresh = ParseBrush(SerializeBrush(copy))) {
							_brush.tipImage = fresh->tipImage;
						}
					}
					_callbacks.changed(_brush);
				},
			}));
		};
		_content->add(object_ptr<Label>(_content, _brush.name, true));
		add(u"Size"_q, &BrushPreset::sizeScale, 0.05, 6., u"%"_q, 100.);
		add(u"Opacity"_q, &BrushPreset::opacity, 0.05, 1., u"%"_q, 100.);
		add(u"Flow"_q, &BrushPreset::flow, 0.01, 1., u"%"_q, 100.);
		add(u"Spacing"_q, &BrushPreset::spacing, 0.01, 3., u"%"_q, 100.);
		if (_brush.tip == BrushPreset::Tip::Round) {
			add(u"Hardness"_q, &BrushPreset::hardness, 0., 1., u"%"_q, 100.);
		}
		add(u"Scatter"_q, &BrushPreset::scatter, 0., 3., u"%"_q, 100.);
		add(u"Pressure → size"_q, &BrushPreset::pressureSize, 0., 1., u"%"_q, 100.);
		add(u"Pressure → opacity"_q, &BrushPreset::pressureOpacity, 0., 1., u"%"_q, 100.);
		add(u"Glow"_q, &BrushPreset::glow, 0., 2., u"%"_q, 100.);
		_content->add(object_ptr<Chips>(_content, std::vector<Chips::Chip>{
			{ u"All settings…"_q, [=] { _callbacks.more(_brush); } },
			{ u"Save"_q, [=] { _callbacks.save(_brush); }, true },
		}), style::margins(0, Px(8), 0, 0));
		const auto width = Px(260);
		_content->resizeToWidth(width - 2 * Px(14));
		_content->move(Px(14), Px(10));
		resize(width, _content->height() + Px(24));
		qApp->installEventFilter(this);
	}

	~QuickBrush() {
		qApp->removeEventFilter(this);
	}

	rpl::producer<> closeRequests() const {
		return _close.events();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		p.setBrush(Look::Background());
		p.drawRoundedRect(rect(), Px(14), Px(14));
	}

	bool eventFilter(QObject *o, QEvent *e) override {
		const auto type = e->type();
		if (type == QEvent::MouseButtonPress) {
			const auto global = static_cast<QMouseEvent*>(e)
				->globalPosition().toPoint();
			if (!rect().contains(mapFromGlobal(global))) {
				_close.fire({});
			}
		} else if (type == QEvent::KeyPress
			&& static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape) {
			_close.fire({});
			return true;
		}
		return false;
	}

private:
	BrushPreset _brush;
	const Callbacks _callbacks;
	not_null<Ui::VerticalLayout*> _content;
	rpl::event_stream<> _close;

};

} // namespace

Studio::Studio(QWidget *parent, Callbacks callbacks)
: RpWidget(parent)
, _callbacks(std::move(callbacks))
, _scroll(Ui::CreateChild<Ui::ScrollArea>(this, st::defaultSolidScroll)) {
	_look = CurrentTextLook();
	hide();
}

Studio::~Studio() = default;

void Studio::place(QRect area) {
	setGeometry(area);
}

void Studio::showTab(bool text) {
	if (text) {
		_look = SelectedTextLook().value_or(CurrentTextLook());
	}
	setPage(text ? Page::Text : Page::Brushes);
	show();
	raise();
}

void Studio::showLayers() {
	setPage(Page::Layers);
	show();
	raise();
}

void Studio::showCanvas() {
	setPage(Page::Canvas);
	show();
	raise();
}

void Studio::toast(const QString &text) {
	if (_callbacks.show) {
		_callbacks.show->showToast(text);
	}
}

QRect Studio::tabRect(int index) const {
	const auto pad = Px(12);
	const auto w = (width() - 2 * pad - Px(40)) / 4;
	return QRect(pad + index * w, pad, w, Px(32));
}

QRect Studio::closeRect() const {
	return QRect(width() - Px(12) - Px(32), Px(12), Px(32), Px(32));
}

void Studio::resizeEvent(QResizeEvent *e) {
	const auto top = Px(12) + Px(32) + Px(10);
	_scroll->setGeometry(Px(12), top, width() - Px(24), height() - top - Px(12));
	if (const auto content = _scroll->widget()) {
		static_cast<Ui::RpWidget*>(content)->resizeToWidth(_scroll->width() - Px(6));
	}
}

void Studio::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	p.setPen(Qt::NoPen);
	p.setBrush(Look::Background());
	p.drawRoundedRect(rect(), Px(16), Px(16));
	const auto current = (_page == Page::Text || _page == Page::Fonts)
		? 1
		: (_page == Page::Layers)
		? 2
		: (_page == Page::Canvas)
		? 3
		: 0;
	const auto names = std::array<QString, 4>{
		u"Brushes"_q,
		u"Text"_q,
		u"Layers"_q,
		u"Canvas"_q,
	};
	for (auto i = 0; i != 4; ++i) {
		const auto rect = tabRect(i);
		const auto active = (i == current);
		if (active) {
			p.setBrush(Look::Card());
			p.drawRoundedRect(rect, Px(10), Px(10));
		}
		p.setFont(Font(13, QFont::DemiBold));
		p.setPen(active ? Look::Text() : Look::Sub());
		p.drawText(rect, Qt::AlignCenter, names[i]);
	}
	const auto close = closeRect();
	p.setPen(QPen(Look::Sub(), Px(2), Qt::SolidLine, Qt::RoundCap));
	const auto c = QPointF(close.center());
	const auto r = Px(6);
	p.drawLine(c + QPointF(-r, -r), c + QPointF(r, r));
	p.drawLine(c + QPointF(-r, r), c + QPointF(r, -r));
}

void Studio::mousePressEvent(QMouseEvent *e) {
	if (closeRect().contains(e->pos())) {
		hide();
		if (_colorPanel) {
			_colorPanel->hide();
		}
	} else if (tabRect(0).contains(e->pos())) {
		setPage(Page::Brushes);
	} else if (tabRect(1).contains(e->pos())) {
		_look = SelectedTextLook().value_or(CurrentTextLook());
		setPage(Page::Text);
	} else if (tabRect(2).contains(e->pos())) {
		setPage(Page::Layers);
	} else if (tabRect(3).contains(e->pos())) {
		setPage(Page::Canvas);
	}
}

void Studio::setPage(Page page) {
	_page = page;
	rebuild();
	update();
}

void Studio::rebuild() {
	const auto position = _scroll->scrollTop();
	auto content = object_ptr<Ui::VerticalLayout>(_scroll);
	const auto raw = content.data();
	switch (_page) {
	case Page::Brushes: fillBrushes(raw); break;
	case Page::BrushEditor: fillBrushEditor(raw); break;
	case Page::Text: fillText(raw); break;
	case Page::Fonts: fillFonts(raw); break;
	case Page::Catalog: fillCatalog(raw); break;
	case Page::Layers: fillLayers(raw); break;
	case Page::Canvas: fillCanvas(raw); break;
	}
	_scroll->setOwnedWidget(std::move(content));
	raw->resizeToWidth(_scroll->width() - Px(6));
	_scroll->scrollToY(position);
}

void Studio::selectBrush(const std::optional<BrushPreset> &brush) {
	SetActiveBrush(brush);
	SetSavedBrushId(brush ? brush->id : QString());
	if (_callbacks.brushChanged) {
		_callbacks.brushChanged();
	}
}

void Studio::fillBrushes(not_null<Ui::VerticalLayout*> content) {
	const auto color = _callbacks.color ? _callbacks.color() : Qt::white;
	const auto active = ActiveBrush();
	const auto activeId = active ? active->id : QString();
	auto tiles = std::vector<Tiles::Tile>();
	const auto background = QColor(250, 250, 250);
	tiles.push_back({
		.caption = u"Classic pen"_q,
		.image = [=](QSize size) {
			auto pen = BrushPreset();
			pen.hardness = 1.;
			pen.spacing = 0.04;
			return BrushPreview(pen, size, PreviewColorFor(pen), background);
		},
		.click = [=] { selectBrush(std::nullopt); },
		.selected = !active,
	});
	auto all = BuiltinBrushes();
	const auto user = UserBrushes();
	all.insert(all.end(), user.begin(), user.end());
	for (const auto &brush : all) {
		tiles.push_back({
			.caption = brush.builtin ? brush.name : (u"★ "_q + brush.name),
			.image = [=](QSize size) {
				return BrushPreview(
					brush,
					size,
					PreviewColorFor(brush),
					background);
			},
			.click = [=] { selectBrush(brush); },
			.selected = (brush.id == activeId),
			.context = [=](QPoint global) { showQuickBrush(global); },
		});
	}
	content->add(object_ptr<Label>(content, u"Brush library"_q, true));
	content->add(
		object_ptr<Tiles>(content, std::move(tiles), 2, Px(52)),
		style::margins(0, Px(6), 0, Px(10)));
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"Edit"_q, [=] {
			if (const auto brush = ActiveBrush()) {
				editBrush(*brush);
			} else {
				toast(u"Pick a brush to edit, the classic pen has no settings."_q);
			}
		} },
		{ u"New from picture…"_q, [=] { importBrush(); } },
		{ u"Import .xobrush…"_q, [=] { importBrush(); } },
		{ u"Export…"_q, [=] { exportBrush(); } },
		{ u"Catalog"_q, [=] { setPage(Page::Catalog); }, true },
	}), style::margins(0, 0, 0, Px(10)));
	content->add(object_ptr<Label>(
		content,
		u"Brushes are .xobrush files. Share yours in Catalog: others "
			"get it there after a review."_q,
		false));
}

void Studio::editBrush(BrushPreset brush) {
	_editing = std::move(brush);
	setPage(Page::BrushEditor);
}

void Studio::fillBrushEditor(not_null<Ui::VerticalLayout*> content) {
	if (!_editing) {
		_page = Page::Brushes;
		fillBrushes(content);
		return;
	}
	const auto color = _callbacks.color ? _callbacks.color() : Qt::white;
	const auto preview = content->add(object_ptr<Preview>(content, [=](QSize size) {
		return _editing
			? BrushPreview(
				*_editing,
				size,
				PreviewColorFor(*_editing),
				QColor(250, 250, 250))
			: QImage();
	}), style::margins(0, 0, 0, Px(8)));
	const auto changed = [=] {
		preview->refresh();
		SetActiveBrush(_editing); // draw with it right away
		if (_callbacks.brushChanged) {
			_callbacks.brushChanged();
		}
	};
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"‹ Library"_q, [=] { setPage(Page::Brushes); } },
		{ u"Save"_q, [=] {
			if (_editing && SaveUserBrush(*_editing)) {
				selectBrush(_editing);
				toast(u"Saved to your brushes."_q);
				setPage(Page::Brushes);
			}
		} },
		{ u"Delete"_q, [=] {
			if (_editing && !_editing->builtin && !_editing->id.isEmpty()) {
				RemoveUserBrush(_editing->id);
				selectBrush(std::nullopt);
				setPage(Page::Brushes);
			} else {
				toast(u"Built-in brushes can't be deleted."_q);
			}
		} },
	}), style::margins(0, 0, 0, Px(8)));
	content->add(object_ptr<LineField>(
		content,
		_editing->name,
		u"Brush name"_q,
		[=](QString name) {
			if (_editing) {
				_editing->name = name.trimmed().isEmpty() ? u"Brush"_q : name.trimmed();
			}
		}));

	const auto addSlider = [&](
			QString label,
			double BrushPreset::*field,
			double min,
			double max,
			int decimals = 2,
			QString suffix = QString(),
			double display = 1.) {
		content->add(object_ptr<Slider>(content, Slider::Args{
			.label = std::move(label),
			.value = (*_editing).*field,
			.min = min,
			.max = max,
			.decimals = decimals,
			.suffix = std::move(suffix),
			.display = display,
			.changed = [=](double value) {
				if (_editing) {
					(*_editing).*field = value;
					if (field == &BrushPreset::hardness
						&& _editing->tip == BrushPreset::Tip::Round) {
						_editing->tipImage = QImage(); // regenerated
						auto copy = *_editing;
						copy.tipImage = QImage();
						auto fresh = ParseBrush(SerializeBrush(copy));
						if (fresh) {
							_editing->tipImage = fresh->tipImage;
						}
					}
					changed();
				}
			},
		}));
	};
	content->add(object_ptr<Label>(content, u"Shape"_q, true));
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"Round tip"_q, [=] {
			if (_editing) {
				_editing->tip = BrushPreset::Tip::Round;
				auto copy = *_editing;
				copy.tipImage = QImage();
				if (auto fresh = ParseBrush(SerializeBrush(copy))) {
					_editing->tipImage = fresh->tipImage;
				}
				changed();
			}
		}, _editing->tip == BrushPreset::Tip::Round },
		{ u"Picture tip…"_q, [=] {
			FileDialog::GetOpenPath(
				this,
				u"Brush tip"_q,
				u"Images (*.png *.jpg *.jpeg *.webp *.bmp)"_q,
				crl::guard(this, [=](FileDialog::OpenResult &&result) {
					if (result.paths.isEmpty() || !_editing) {
						return;
					}
					if (const auto tip = BrushFromTipImage(result.paths.front())) {
						_editing->tip = BrushPreset::Tip::Image;
						_editing->tipImage = tip->tipImage;
						rebuild();
						changed();
					}
				}));
		}, _editing->tip == BrushPreset::Tip::Image },
		{ u"Follow stroke"_q, [=] {
			if (_editing) {
				_editing->followDirection = !_editing->followDirection;
				rebuild();
				changed();
			}
		}, _editing->followDirection },
		{ u"Blend: "_q + BlendName(_editing->blend), [=] {
			if (_editing) {
				_editing->blend = BrushPreset::Blend(
					(int(_editing->blend) + 1) % 7);
				rebuild();
				changed();
			}
		} },
	}), style::margins(0, Px(4), 0, Px(4)));
	addSlider(u"Size"_q, &BrushPreset::sizeScale, 0.05, 6., 0, u"%"_q, 100.);
	addSlider(u"Hardness"_q, &BrushPreset::hardness, 0., 1., 0, u"%"_q, 100.);
	addSlider(u"Roundness"_q, &BrushPreset::roundness, 0.05, 1., 0, u"%"_q, 100.);
	addSlider(u"Angle"_q, &BrushPreset::angle, -180., 180., 0, u"°"_q);
	content->add(object_ptr<Label>(content, u"Stroke"_q, true));
	addSlider(u"Spacing"_q, &BrushPreset::spacing, 0.01, 3., 0, u"%"_q, 100.);
	addSlider(u"Flow"_q, &BrushPreset::flow, 0.01, 1., 0, u"%"_q, 100.);
	addSlider(u"Opacity"_q, &BrushPreset::opacity, 0.05, 1., 0, u"%"_q, 100.);
	addSlider(u"Scatter"_q, &BrushPreset::scatter, 0., 3., 0, u"%"_q, 100.);
	content->add(object_ptr<Slider>(content, Slider::Args{
		.label = u"Count"_q,
		.value = double(_editing->count),
		.min = 1.,
		.max = 30.,
		.decimals = 0,
		.changed = [=](double value) {
			if (_editing) {
				_editing->count = int(value);
				changed();
			}
		},
	}));
	addSlider(u"Taper"_q, &BrushPreset::taper, 0., 1., 0, u"%"_q, 100.);
	addSlider(u"Speed thins"_q, &BrushPreset::velocity, -1., 1., 0, u"%"_q, 100.);
	addSlider(u"Glow"_q, &BrushPreset::glow, 0., 2., 0, u"%"_q, 100.);
	content->add(object_ptr<Label>(content, u"Pen pressure"_q, true));
	addSlider(u"Pressure → size"_q, &BrushPreset::pressureSize, 0., 1., 0, u"%"_q, 100.);
	addSlider(u"Pressure → opacity"_q, &BrushPreset::pressureOpacity, 0., 1., 0, u"%"_q, 100.);
	content->add(object_ptr<Label>(content, u"Randomness"_q, true));
	addSlider(u"Size jitter"_q, &BrushPreset::sizeJitter, 0., 1., 0, u"%"_q, 100.);
	addSlider(u"Angle jitter"_q, &BrushPreset::angleJitter, 0., 180., 0, u"°"_q);
	addSlider(u"Opacity jitter"_q, &BrushPreset::opacityJitter, 0., 1., 0, u"%"_q, 100.);
	addSlider(u"Hue jitter"_q, &BrushPreset::hueJitter, 0., 180., 0, u"°"_q);
	addSlider(u"Saturation jitter"_q, &BrushPreset::saturationJitter, 0., 1., 0, u"%"_q, 100.);
	addSlider(u"Brightness jitter"_q, &BrushPreset::valueJitter, 0., 1., 0, u"%"_q, 100.);
	addSlider(u"Rainbow"_q, &BrushPreset::rainbow, 0., 360., 0, u"°"_q);
}

void Studio::importBrush() {
	FileDialog::GetOpenPath(
		this,
		u"Import a brush"_q,
		u"Brushes and pictures (*.xobrush *.png *.jpg *.jpeg *.webp *.bmp)"_q,
		crl::guard(this, [=](FileDialog::OpenResult &&result) {
			if (result.paths.isEmpty()) {
				return;
			}
			const auto path = result.paths.front();
			if (path.endsWith(u".xobrush"_q, Qt::CaseInsensitive)) {
				auto file = QFile(path);
				auto brush = file.open(QIODevice::ReadOnly)
					? ParseBrush(file.readAll())
					: std::nullopt;
				if (!brush) {
					toast(u"This is not a valid brush file."_q);
					return;
				}
				if (SaveUserBrush(*brush)) {
					selectBrush(brush);
					toast(u"Brush \"%1\" added."_q.arg(brush->name));
					rebuild();
				}
			} else if (auto brush = BrushFromTipImage(path)) {
				editBrush(std::move(*brush));
			} else {
				toast(u"Could not read the picture."_q);
			}
		}));
}

void Studio::exportBrush() {
	const auto brush = ActiveBrush();
	if (!brush) {
		toast(u"Pick a brush to export."_q);
		return;
	}
	const auto data = SerializeBrush(*brush);
	auto name = brush->name;
	name.replace(QRegularExpression(u"[\\\\/:*?\"<>|]"_q), u"_"_q);
	FileDialog::GetWritePath(
		this,
		u"Export the brush"_q,
		u"xogram brush (*.xobrush)"_q,
		name + u".xobrush"_q,
		crl::guard(this, [=](QString &&path) {
			if (path.isEmpty()) {
				return;
			}
			auto file = QSaveFile(path);
			if (file.open(QIODevice::WriteOnly)
				&& file.write(data) > 0
				&& file.commit()) {
				toast(u"Saved. Send the file to friends: opening it in "
					"the studio adds the brush."_q);
			}
		}));
}

void Studio::shareBrush() {
	const auto brush = ActiveBrush();
	if (!brush) {
		toast(u"Pick the brush to share in the library first."_q);
		return;
	} else if (brush->builtin) {
		toast(u"\"%1\" is built in: everyone has it. Edit it and save "
			"your own version to share."_q.arg(brush->name));
		return;
	}
	auto name = brush->name.toLower();
	name.replace(QRegularExpression(u"[^a-z0-9._-]+"_q), u"_"_q);
	if (name.isEmpty() || name == u"_"_q) {
		name = u"brush"_q;
	}
	const auto folder = QDir::tempPath() + u"/xogram-share"_q;
	QDir().mkpath(folder);
	const auto path = folder + '/' + name + u".xobrush"_q;
	auto file = QSaveFile(path);
	if (!file.open(QIODevice::WriteOnly)
		|| file.write(SerializeBrush(*brush)) <= 0
		|| !file.commit()) {
		toast(u"Could not save the brush file."_q);
		return;
	}
	Xogram::Plugins::SubmitToCatalog(_callbacks.show, path);
}

void Studio::pickColor(QColor current, QPoint global, Fn<void(QColor)> done) {
	const auto parent = parentWidget();
	if (!_colorPanel) {
		_colorPanel = base::make_unique_q<ColorPanel>(
			parent,
			current,
			[=](QColor color) {
				if (_colorTarget) {
					_colorTarget(color);
				}
			});
		_colorPanel->setEyedropperSource(_callbacks.grab);
	}
	_colorTarget = std::move(done);
	_colorPanel->setColor(current);
	const auto local = parent->mapFromGlobal(global);
	_colorPanel->showAt(QPoint(
		std::min(local.x(), x() - _colorPanel->width() / 2 - Px(8)),
		local.y() + _colorPanel->height() / 2));
}

void Studio::applyLook() {
	ApplyLookToSelection(_look, std::nullopt);
}

void Studio::fillText(not_null<Ui::VerticalLayout*> content) {
	const auto color = _callbacks.color ? _callbacks.color() : Qt::white;
	auto tiles = std::vector<Tiles::Tile>();
	for (const auto &preset : TextStylePresets()) {
		tiles.push_back({
			.caption = preset.name,
			.image = [=](QSize size) {
				return StyleSample(preset, size, color);
			},
			.click = [=] {
				_look = preset.look;
				if (preset.color && _callbacks.setColor) {
					_callbacks.setColor(*preset.color);
				}
				ApplyLookToSelection(_look, preset.color);
				rebuild();
			},
			.selected = (preset.look == _look),
		});
	}
	content->add(object_ptr<Label>(content, u"Styles"_q, true));
	content->add(
		object_ptr<Tiles>(content, std::move(tiles), 3, Px(44)),
		style::margins(0, Px(6), 0, Px(6)));
	content->add(object_ptr<Label>(content, u"Font"_q, true));
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ _look.family.isEmpty() ? u"Default font"_q : _look.family, [=] {
			_fontFilter = QString();
			setPage(Page::Fonts);
		}, true },
		{ u"Italic"_q, [=] {
			_look.italic = !_look.italic;
			applyLook();
			rebuild();
		}, _look.italic },
		{ u"Underline"_q, [=] {
			_look.underline = !_look.underline;
			applyLook();
			rebuild();
		}, _look.underline },
		{ u"Reset"_q, [=] {
			_look = TextLook();
			applyLook();
			rebuild();
		} },
	}), style::margins(0, Px(4), 0, Px(4)));
	const auto addSlider = [&](
			QString label,
			auto field,
			double min,
			double max,
			int decimals,
			QString suffix,
			double display) {
		content->add(object_ptr<Slider>(content, Slider::Args{
			.label = std::move(label),
			.value = double(_look.*field),
			.min = min,
			.max = max,
			.decimals = decimals,
			.suffix = std::move(suffix),
			.display = display,
			.changed = [=](double value) {
				using Type = std::remove_reference_t<decltype(_look.*field)>;
				_look.*field = Type(value);
				applyLook();
			},
		}));
	};
	const auto withColor = [&](
			QString label,
			double TextLook::*field,
			double max,
			QColor TextLook::*colorField) {
		content->add(object_ptr<Slider>(content, Slider::Args{
			.label = std::move(label),
			.value = _look.*field,
			.min = 0.,
			.max = max,
			.decimals = 0,
			.suffix = u"%"_q,
			.display = 100.,
			.changed = [=](double value) {
				_look.*field = value;
				applyLook();
			},
			.color = _look.*colorField,
			.colorClick = [=](QPoint global) {
				pickColor(_look.*colorField, global, [=](QColor color) {
					_look.*colorField = color;
					applyLook();
				});
			},
		}));
	};
	addSlider(u"Weight"_q, &TextLook::weight, 100., 900., 0, QString(), 1.);
	addSlider(u"Letter spacing"_q, &TextLook::letterSpacing, -20., 60., 0, u"%"_q, 1.);
	content->add(object_ptr<Label>(content, u"Effects"_q, true));
	withColor(u"Outline"_q, &TextLook::outline, 0.25, &TextLook::outlineColor);
	withColor(u"Shadow"_q, &TextLook::shadow, 0.5, &TextLook::shadowColor);
	withColor(u"Glow"_q, &TextLook::glow, 0.6, &TextLook::glowColor);
	withColor(u"3D depth"_q, &TextLook::depth, 0.3, &TextLook::depthColor);
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ _look.gradient ? u"Gradient on"_q : u"Gradient off"_q, [=] {
			_look.gradient = !_look.gradient;
			applyLook();
			rebuild();
		}, _look.gradient },
		{ u"Gradient color"_q, [=] {
			pickColor(_look.gradientColor, QCursor::pos(), [=](QColor color) {
				_look.gradientColor = color;
				_look.gradient = true;
				applyLook();
			});
		}, false, _look.gradientColor },
	}), style::margins(0, Px(6), 0, Px(4)));
	addSlider(u"Gradient angle"_q, &TextLook::gradientAngle, 0., 360., 0, u"°"_q, 1.);
	content->add(object_ptr<Label>(
		content,
		u"Changes apply to the selected text and to new text."_q,
		false), style::margins(0, Px(4), 0, 0));
}

void Studio::fillFonts(not_null<Ui::VerticalLayout*> content) {
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"‹ Text"_q, [=] { setPage(Page::Text); } },
	}), style::margins(0, 0, 0, Px(6)));
	const auto list = std::make_shared<QPointer<FontList>>();
	const auto fill = [=](QString filter) {
		auto filtered = QStringList{ QString() };
		for (const auto &family : QFontDatabase::families()) {
			if (filter.isEmpty() || family.contains(filter, Qt::CaseInsensitive)) {
				filtered.push_back(family);
			}
		}
		return filtered;
	};
	const auto field = content->add(object_ptr<LineField>(
		content,
		_fontFilter,
		u"Search fonts"_q,
		[=](QString text) {
			_fontFilter = text;
			crl::on_main(this, [=] {
				if (_page == Page::Fonts) {
					rebuild();
					if (const auto content = _scroll->widget()) {
						for (const auto child : content->findChildren<QLineEdit*>()) {
							child->setFocus();
							child->setCursorPosition(child->text().size());
						}
					}
				}
			});
		}));
	Q_UNUSED(field);
	*list = content->add(object_ptr<FontList>(
		content,
		fill(_fontFilter),
		_look.family,
		[=](QString family) {
			_look.family = family;
			applyLook();
			setPage(Page::Text);
		}), style::margins(0, Px(6), 0, 0));
}

void Studio::fillCatalog(not_null<Ui::VerticalLayout*> content) {
	namespace Plugins = Xogram::Plugins::details;
	if (!_catalogRequested) {
		_catalogRequested = true;
		Plugins::CatalogChanges() | rpl::on_next([=] {
			if (_page == Page::Catalog) {
				rebuild();
			}
		}, _catalogLifetime);
		const auto state = Plugins::CatalogState();
		if (state.isEmpty()
			|| state.value(u"status"_q).toString() != u"loading"_q) {
			Plugins::CatalogRefresh();
		}
	}
	const auto state = Plugins::CatalogState();
	const auto status = state.value(u"status"_q).toString();
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"‹ Library"_q, [=] { setPage(Page::Brushes); } },
		{ u"Refresh"_q, [=] { Plugins::CatalogRefresh(); } },
		{ state.value(u"admin"_q).toBool()
			? u"Publish my brush…"_q
			: u"Share my brush…"_q, [=] { shareBrush(); } },
	}), style::margins(0, 0, 0, Px(6)));
	auto items = std::vector<QVariantMap>();
	for (const auto &value : state.value(u"items"_q).toList()) {
		const auto item = value.toMap();
		if (item.value(u"kind"_q).toString() == u"brush"_q) {
			items.push_back(item);
		}
	}
	const auto errors = state.value(u"errors"_q).toStringList();
	const auto note = state.isEmpty()
		? u"The catalog needs the plugin runtime."_q
		: (status == u"loading"_q)
		? u"Loading the catalog…"_q
		: items.empty()
		? u"No brushes in the catalog yet."_q
		: u"Tap a brush to add it to your library."_q;
	content->add(object_ptr<Label>(content, note, false));
	for (const auto &error : errors) {
		content->add(object_ptr<Label>(content, error, false));
	}
	const auto color = _callbacks.color ? _callbacks.color() : Qt::white;
	const auto have = [] {
		auto result = QStringList();
		for (const auto &brush : UserBrushes()) {
			result.push_back(brush.id);
		}
		return result;
	}();
	auto tiles = std::vector<Tiles::Tile>();
	for (const auto &item : items) {
		const auto path = item.value(u"path"_q).toString();
		auto file = QFile(path);
		auto brush = file.open(QIODevice::ReadOnly)
			? ParseBrush(file.readAll())
			: std::nullopt;
		if (!brush) {
			continue;
		}
		auto id = item.value(u"id"_q).toString().mid(6); // "brush:"
		id.replace(QRegularExpression(u"[^a-z0-9._-]"_q), u"_"_q);
		brush->id = u"catalog-"_q + id;
		const auto added = have.contains(brush->id);
		const auto author = brush->author.isEmpty()
			? QString()
			: (u" · "_q + brush->author);
		const auto preset = *brush;
		tiles.push_back({
			.caption = (added ? u"✓ "_q : QString()) + brush->name + author,
			.image = [=](QSize size) {
				return BrushPreview(
					preset,
					size,
					PreviewColorFor(preset),
					QColor(250, 250, 250));
			},
			.click = [=] {
				auto copy = preset;
				if (SaveUserBrush(copy)) {
					selectBrush(copy);
					toast(u"\"%1\" is in your library now."_q.arg(copy.name));
					rebuild();
				}
			},
		});
	}
	if (!tiles.empty()) {
		content->add(
			object_ptr<Tiles>(content, std::move(tiles), 2, Px(52)),
			style::margins(0, Px(6), 0, Px(6)));
	}
}

void Studio::showQuickBrush(QPoint global) {
	const auto active = ActiveBrush();
	if (!active) {
		toast(u"The classic pen has no settings: pick a brush in the "
			"studio (the palette button)."_q);
		return;
	}
	const auto parent = parentWidget();
	const auto close = [=](QWidget *instance) {
		crl::on_main(this, [=] {
			if (_quick.get() == instance) {
				_quick = nullptr;
			}
		});
	};
	_quick = base::make_unique_q<QuickBrush>(
		parent,
		*active,
		QuickBrush::Callbacks{
			.changed = [=](const BrushPreset &brush) {
				SetActiveBrush(brush);
				if (_callbacks.brushChanged) {
					_callbacks.brushChanged();
				}
			},
			.save = [=](BrushPreset brush) {
				if (SaveUserBrush(brush)) {
					selectBrush(brush);
					toast(u"Saved to your brushes."_q);
					if (_page == Page::Brushes) {
						rebuild();
					}
				}
				close(_quick.get());
			},
			.more = [=](BrushPreset brush) {
				close(_quick.get());
				editBrush(std::move(brush));
				show();
				raise();
			},
		});
	static_cast<QuickBrush*>(_quick.get())->closeRequests(
	) | rpl::on_next([=, raw = _quick.get()] {
		close(raw);
	}, _quick->lifetime());
	const auto local = parent->mapFromGlobal(global);
	const auto margin = Px(8);
	_quick->move(
		std::clamp(local.x() - _quick->width() / 2, margin, std::max(parent->width() - _quick->width() - margin, margin)),
		std::clamp(local.y() - _quick->height() - margin, margin, std::max(parent->height() - _quick->height() - margin, margin)));
	_quick->show();
	_quick->raise();
}

void Studio::fillCanvas(not_null<Ui::VerticalLayout*> content) {
	if (!_canvasLifetime) {
		CanvasToolValue() | rpl::skip(1) | rpl::on_next([=] {
			if (_page == Page::Canvas) {
				crl::on_main(this, [=] { rebuild(); });
			}
		}, _canvasLifetime);
	}
	const auto tool = CurrentCanvasTool();
	const auto toggle = [=](CanvasTool which) {
		return [=] {
			SetCanvasTool(CurrentCanvasTool() == which
				? CanvasTool::None
				: which);
		};
	};
	auto &fill = CurrentFill();
	auto &grid = CurrentGrid();
	const auto &stroke = CurrentStroke();

	using Stabilizer = StrokeSettings::Stabilizer;
	const auto setStabilizer = [=](Stabilizer value) {
		return [=] {
			CurrentStroke().stabilizer = value;
			SaveToolSettings();
			NotifyStrokeChanged();
			rebuild();
		};
	};
	content->add(object_ptr<Label>(content, u"Stabilizer"_q, true));
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"Off"_q,
			setStabilizer(Stabilizer::Off),
			stroke.stabilizer == Stabilizer::Off },
		{ u"Smooth"_q,
			setStabilizer(Stabilizer::Smooth),
			stroke.stabilizer == Stabilizer::Smooth },
		{ u"Rope"_q,
			setStabilizer(Stabilizer::Rope),
			stroke.stabilizer == Stabilizer::Rope },
	}), style::margins(0, Px(4), 0, Px(4)));
	if (stroke.stabilizer != Stabilizer::Off) {
		content->add(object_ptr<Slider>(content, Slider::Args{
			.label = u"Strength"_q,
			.value = double(stroke.strength),
			.min = 0.,
			.max = 100.,
			.decimals = 0,
			.changed = [=](double value) {
				CurrentStroke().strength = int(std::round(value));
				SaveToolSettings();
			},
		}));
	}
	content->add(object_ptr<Label>(
		content,
		(stroke.stabilizer == Stabilizer::Rope)
			? u"The brush follows the pen on a string: shaky hands draw "
				"straight, calm lines. Strength is the string length."_q
			: u"Smooth averages the last points of the stroke, so lines "
				"come out even; Rope pulls the brush on a string."_q,
		false), style::margins(0, 0, 0, Px(10)));

	using Symmetry = StrokeSettings::Symmetry;
	const auto setSymmetry = [=](Symmetry value) {
		return [=] {
			CurrentStroke().symmetry = value;
			SaveToolSettings();
			NotifyStrokeChanged();
			rebuild();
		};
	};
	content->add(object_ptr<Label>(content, u"Symmetry"_q, true));
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"Off"_q,
			setSymmetry(Symmetry::Off),
			stroke.symmetry == Symmetry::Off },
		{ u"Left | right"_q,
			setSymmetry(Symmetry::Vertical),
			stroke.symmetry == Symmetry::Vertical },
		{ u"Top | bottom"_q,
			setSymmetry(Symmetry::Horizontal),
			stroke.symmetry == Symmetry::Horizontal },
		{ u"Four ways"_q,
			setSymmetry(Symmetry::Quad),
			stroke.symmetry == Symmetry::Quad },
		{ u"Radial"_q,
			setSymmetry(Symmetry::Radial),
			stroke.symmetry == Symmetry::Radial },
		{ u"Kaleidoscope"_q,
			setSymmetry(Symmetry::Kaleido),
			stroke.symmetry == Symmetry::Kaleido },
	}), style::margins(0, Px(4), 0, Px(4)));
	if (stroke.symmetry == Symmetry::Radial
		|| stroke.symmetry == Symmetry::Kaleido) {
		content->add(object_ptr<Slider>(content, Slider::Args{
			.label = u"Copies"_q,
			.value = double(stroke.rays),
			.min = 2.,
			.max = 24.,
			.decimals = 0,
			.changed = [=](double value) {
				CurrentStroke().rays = int(std::round(value));
				SaveToolSettings();
				NotifyStrokeChanged();
			},
		}));
	}
	content->add(object_ptr<Label>(
		content,
		u"Every stroke is repeated around the center of the picture. The "
			"guides show the axes; they are not saved."_q,
		false), style::margins(0, 0, 0, Px(10)));

	using Perspective = StrokeSettings::Perspective;
	const auto setPerspective = [=](Perspective value) {
		return [=] {
			auto &stroke = CurrentStroke();
			stroke.perspective = value;
			if (value == Perspective::One) {
				stroke.vp1 = QPointF(0.5, 0.4);
			} else if (value == Perspective::Two) {
				stroke.vp1 = QPointF(-0.3, 0.4);
				stroke.vp2 = QPointF(1.3, 0.4);
			}
			SaveToolSettings();
			NotifyStrokeChanged();
			rebuild();
		};
	};
	content->add(object_ptr<Label>(content, u"Perspective"_q, true));
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"Off"_q,
			setPerspective(Perspective::Off),
			stroke.perspective == Perspective::Off },
		{ u"One point"_q,
			setPerspective(Perspective::One),
			stroke.perspective == Perspective::One },
		{ u"Two points"_q,
			setPerspective(Perspective::Two),
			stroke.perspective == Perspective::Two },
		{ u"Snap strokes"_q, [=] {
			CurrentStroke().snap = !CurrentStroke().snap;
			SaveToolSettings();
			rebuild();
		}, stroke.snap },
	}), style::margins(0, Px(4), 0, Px(4)));
	content->add(object_ptr<Label>(
		content,
		u"Drag the green points (zoom out to reach them off the picture). "
			"With snapping a stroke runs toward a vanishing point, or "
			"straight up / across, whichever is closest to how it starts."_q,
		false), style::margins(0, 0, 0, Px(10)));

	const auto run = [=](EditorAction action) {
		return [=] { RunEditorAction(action); };
	};
	content->add(object_ptr<Label>(content, u"Canvas view"_q, true));
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"⟲ 15°"_q, run(EditorAction::RotateLeft) },
		{ u"⟳ 15°"_q, run(EditorAction::RotateRight) },
		{ u"Straighten"_q, run(EditorAction::RotateReset) },
		{ u"Mirror"_q, run(EditorAction::Mirror) },
		{ u"Fit"_q, run(EditorAction::ZoomFit) },
		{ u"100%"_q, run(EditorAction::ZoomActual) },
	}), style::margins(0, Px(4), 0, Px(4)));
	content->add(object_ptr<Label>(
		content,
		u"Hold %1 and drag to move the canvas, %2 to turn it, %3 to zoom. "
			"The wheel zooms too, the middle button moves. Only the view "
			"turns: the picture stays as it is."_q
			.arg(EditorBindingText(EditorAction::Hand))
			.arg(EditorBindingText(EditorAction::Rotate))
			.arg(EditorBindingText(EditorAction::Zoom)),
		false), style::margins(0, 0, 0, Px(4)));
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"Keyboard shortcuts…"_q, [=] {
			if (_callbacks.show) {
				ShowShortcutsBox(_callbacks.show);
			}
		}, true },
	}), style::margins(0, Px(2), 0, Px(10)));

	content->add(object_ptr<Label>(content, u"Fill"_q, true));
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"Fill tool"_q, toggle(CanvasTool::Fill), tool == CanvasTool::Fill },
		{ u"Sample all layers"_q, [=] {
			CurrentFill().allLayers = true;
			SaveToolSettings();
			rebuild();
		}, fill.allLayers },
		{ u"Only this layer"_q, [=] {
			CurrentFill().allLayers = false;
			SaveToolSettings();
			rebuild();
		}, !fill.allLayers },
	}), style::margins(0, Px(4), 0, Px(4)));
	content->add(object_ptr<Slider>(content, Slider::Args{
		.label = u"Tolerance"_q,
		.value = fill.tolerance / 255.,
		.min = 0.,
		.max = 1.,
		.decimals = 0,
		.suffix = u"%"_q,
		.display = 100.,
		.changed = [=](double value) {
			CurrentFill().tolerance = int(std::round(value * 255.));
			SaveToolSettings();
		},
	}));
	content->add(object_ptr<Slider>(content, Slider::Args{
		.label = u"Grow edges"_q,
		.value = double(fill.grow),
		.min = 0.,
		.max = 6.,
		.decimals = 0,
		.suffix = u" px"_q,
		.changed = [=](double value) {
			CurrentFill().grow = int(std::round(value));
			SaveToolSettings();
		},
	}));
	content->add(object_ptr<Label>(
		content,
		u"Click an area to pour the current color into it. The fill goes "
			"under the lines of the active layer, so outlines stay sharp."_q,
		false), style::margins(0, 0, 0, Px(10)));

	content->add(object_ptr<Label>(content, u"Gradient"_q, true));
	const auto &gradient = CurrentGradient();
	const auto setGradient = [=](Fn<void(GradientSettings&)> change) {
		return [=] {
			change(CurrentGradient());
			SaveToolSettings();
			rebuild();
		};
	};
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"Gradient tool"_q,
			toggle(CanvasTool::Gradient),
			tool == CanvasTool::Gradient },
		{ u"Linear"_q, setGradient([](GradientSettings &s) {
			s.radial = false;
		}), !gradient.radial },
		{ u"Radial"_q, setGradient([](GradientSettings &s) {
			s.radial = true;
		}), gradient.radial },
		{ u"To transparent"_q, setGradient([](GradientSettings &s) {
			s.toTransparent = true;
		}), gradient.toTransparent },
		{ u"To white"_q, setGradient([](GradientSettings &s) {
			s.toTransparent = false;
		}), !gradient.toTransparent },
	}), style::margins(0, Px(4), 0, Px(4)));
	content->add(object_ptr<Label>(
		content,
		u"Drag from where the color starts to where it ends (for a radial "
			"one: from the center out). The gradient goes under the lines of "
			"the active layer."_q,
		false), style::margins(0, 0, 0, Px(10)));

	content->add(object_ptr<Label>(content, u"Select and transform"_q, true));
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"Select tool"_q,
			toggle(CanvasTool::Select),
			tool == CanvasTool::Select },
		{ u"Lasso"_q,
			toggle(CanvasTool::Lasso),
			tool == CanvasTool::Lasso },
		{ u"Duplicate"_q, [=] {
			const auto tools = ActiveCanvasTools();
			if (tools && tools->hasSelection()) {
				tools->duplicateSelection();
			} else {
				toast(u"Select something with the select tool first."_q);
			}
		} },
		{ u"Delete"_q, [=] {
			const auto tools = ActiveCanvasTools();
			if (tools && tools->hasSelection()) {
				tools->removeSelection();
			} else {
				toast(u"Select something with the select tool first."_q);
			}
		} },
	}), style::margins(0, Px(4), 0, Px(4)));
	content->add(object_ptr<Label>(
		content,
		u"Drag a frame (or draw a free outline with the lasso) around "
			"strokes, text or stickers of the active layer, or click one. Drag inside the frame to move, a corner to "
			"scale, the dot on top to rotate (Shift: steps of 15°). Delete "
			"removes it, Ctrl+D duplicates, Esc drops the frame, Ctrl+Z undoes "
			"each change."_q,
		false), style::margins(0, 0, 0, Px(10)));

	content->add(object_ptr<Label>(content, u"Grid and guides"_q, true));
	using Style = GridSettings::Style;
	const auto setStyle = [=](Style style) {
		return [=] {
			CurrentGrid().style = style;
			SaveToolSettings();
			NotifyGridChanged();
			rebuild();
		};
	};
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"No grid"_q, setStyle(Style::Off), grid.style == Style::Off },
		{ u"Lines"_q, setStyle(Style::Lines), grid.style == Style::Lines },
		{ u"Dots"_q, setStyle(Style::Dots), grid.style == Style::Dots },
		{ u"Thirds & center"_q, [=] {
			CurrentGrid().thirds = !CurrentGrid().thirds;
			SaveToolSettings();
			NotifyGridChanged();
			rebuild();
		}, grid.thirds },
	}), style::margins(0, Px(4), 0, Px(4)));
	content->add(object_ptr<Slider>(content, Slider::Args{
		.label = u"Grid size"_q,
		.value = double(grid.step),
		.min = 10.,
		.max = 200.,
		.decimals = 0,
		.changed = [=](double value) {
			CurrentGrid().step = int(std::round(value));
			SaveToolSettings();
			NotifyGridChanged();
		},
	}));
	content->add(object_ptr<Label>(
		content,
		u"The grid and guides only help you draw: they are not saved "
			"in the picture."_q,
		false));
}

void Studio::fillAnimation(
		not_null<Ui::VerticalLayout*> content,
		QGraphicsScene *scene) {
	if (!_animationLifetime) {
		AnimationChanges() | rpl::on_next([=] {
			if (_page == Page::Layers && !Playing()) {
				crl::on_main(this, [=] { rebuild(); });
			}
		}, _animationLifetime);
	}
	const auto on = AnimationMode(scene);
	const auto frames = Frames(scene);
	const auto index = CurrentFrameIndex(scene);
	const auto &settings = CurrentAnimation();
	const auto withScene = [=](Fn<void(QGraphicsScene*)> action) {
		return [=] {
			if (const auto scene = ActiveScene()) {
				action(scene);
			}
		};
	};
	content->add(object_ptr<Label>(
		content,
		on
			? u"Animation · frame %1 of %2"_q.arg(index + 1).arg(frames.size())
			: u"Animation"_q,
		true));
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ on ? u"Frames mode: on"_q : u"Frames mode"_q, withScene([=](
				QGraphicsScene *scene) {
			SetAnimationMode(scene, !AnimationMode(scene));
		}), on },
		{ u"◀"_q, withScene([](QGraphicsScene *scene) {
			StepFrame(scene, -1);
		}) },
		{ u"▶"_q, withScene([](QGraphicsScene *scene) {
			StepFrame(scene, 1);
		}) },
		{ Playing() ? u"■ Stop"_q : u"▷ Play"_q, withScene([](
				QGraphicsScene *scene) {
			SetPlaying(scene, !Playing());
		}), Playing() },
	}), style::margins(0, Px(4), 0, Px(4)));
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"+ Empty frame"_q, withScene([](QGraphicsScene *scene) {
			AddFrame(scene, false);
		}), true },
		{ u"+ Copy of this frame"_q, withScene([](QGraphicsScene *scene) {
			AddFrame(scene, true);
		}) },
		{ u"Earlier"_q, withScene([](QGraphicsScene *scene) {
			MoveFrame(scene, -1);
		}) },
		{ u"Later"_q, withScene([](QGraphicsScene *scene) {
			MoveFrame(scene, 1);
		}) },
		{ u"Delete frame"_q, withScene([=](QGraphicsScene *scene) {
			if (Frames(scene).size() < 2) {
				toast(u"There is always at least one frame."_q);
				return;
			}
			RemoveFrame(scene);
		}) },
	}), style::margins(0, 0, 0, Px(4)));
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"Onion skin"_q, withScene([](QGraphicsScene *scene) {
			CurrentAnimation().onion = !CurrentAnimation().onion;
			RefreshAnimation(scene);
		}), settings.onion },
		{ u"Transparent"_q, withScene([](QGraphicsScene *scene) {
			CurrentAnimation().transparent = !CurrentAnimation().transparent;
			RefreshAnimation(scene);
		}), settings.transparent },
	}), style::margins(0, 0, 0, Px(4)));
	content->add(object_ptr<Slider>(content, Slider::Args{
		.label = u"Frames per second"_q,
		.value = double(settings.fps),
		.min = 1.,
		.max = 30.,
		.decimals = 0,
		.changed = [=](double value) {
			CurrentAnimation().fps = int(std::round(value));
			if (const auto scene = ActiveScene()) {
				RefreshAnimation(scene);
			}
		},
	}));
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"Save sticker (.webm)…"_q, [=] {
			if (_callbacks.show) {
				ExportSticker(_callbacks.show, false);
			}
		}, true },
	}), style::margins(0, Px(2), 0, Px(4)));
	content->add(object_ptr<Label>(
		content,
		u"Every layer is a frame, from the bottom up; layers named "
			"\"Background…\" are in every frame. The frame before is seen "
			"faintly (onion skin). The sticker is 512 px, up to 3 seconds "
			"and 256 KB, and Telegram plays it in a loop."_q,
		false), style::margins(0, 0, 0, Px(12)));
}

void Studio::fillLayers(not_null<Ui::VerticalLayout*> content) {
	const auto scene = ActiveScene();
	if (!scene) {
		content->add(object_ptr<Label>(content, u"Open the drawing first."_q, false));
		return;
	}
	if (!_layersLifetime) {
		LayersChanged() | rpl::on_next([=] {
			if (_page == Page::Layers) {
				crl::on_main(this, [=] { rebuild(); });
			}
		}, _layersLifetime);
	}
	const auto active = ActiveLayer(scene);
	fillAnimation(content, scene);
	content->add(object_ptr<Label>(content, u"Layers"_q, true));
	const auto list = content->add(
		object_ptr<LayerList>(content),
		style::margins(0, Px(6), 0, Px(6)));
	const auto withActive = [=](Fn<void(not_null<LayerItem*>)> action) {
		return [=] {
			if (const auto layer = ActiveLayer(ActiveScene())) {
				action(layer);
			}
		};
	};
	content->add(object_ptr<Chips>(content, std::vector<Chips::Chip>{
		{ u"+ New layer"_q, [=] { AddLayer(ActiveScene()); }, true },
		{ u"Up"_q, withActive([=](not_null<LayerItem*> layer) {
			MoveLayer(ActiveScene(), layer, 1);
		}) },
		{ u"Down"_q, withActive([=](not_null<LayerItem*> layer) {
			MoveLayer(ActiveScene(), layer, -1);
		}) },
		{ u"Merge down"_q, withActive([=](not_null<LayerItem*> layer) {
			if (layer->blend() != LayerBlend::Normal) {
				toast(u"Merged: the items keep their look only with the lower "
					"layer's blend mode (%1 is dropped)."_q.arg(
						LayerBlendName(layer->blend())));
			}
			MergeDown(ActiveScene(), layer);
		}) },
		{ u"Move selected here"_q, withActive([=](not_null<LayerItem*> layer) {
			MoveSelectionTo(ActiveScene(), layer);
		}) },
		{ u"Delete"_q, withActive([=](not_null<LayerItem*> layer) {
			if (Layers(ActiveScene()).size() < 2) {
				toast(u"There is always at least one layer."_q);
				return;
			}
			RemoveLayer(ActiveScene(), layer);
		}) },
	}), style::margins(0, 0, 0, Px(8)));
	if (!active) {
		return;
	}
	content->add(object_ptr<Label>(content, u"Active layer"_q, true));
	content->add(object_ptr<LineField>(
		content,
		active->name(),
		u"Layer name"_q,
		[=](QString name) {
			if (const auto layer = ActiveLayer(ActiveScene())) {
				layer->setName(name.trimmed().isEmpty()
					? u"Layer"_q
					: name.trimmed());
				list->update();
			}
		}));
	content->add(object_ptr<Slider>(content, Slider::Args{
		.label = u"Opacity"_q,
		.value = active->layerOpacity(),
		.min = 0.,
		.max = 1.,
		.decimals = 0,
		.suffix = u"%"_q,
		.display = 100.,
		.changed = [=](double value) {
			if (const auto layer = ActiveLayer(ActiveScene())) {
				layer->setLayerOpacity(value);
				list->update();
			}
		},
	}));
	content->add(object_ptr<Label>(content, u"Blend mode"_q, true));
	auto blends = std::vector<Chips::Chip>();
	for (auto i = 0; i != kLayerBlendCount; ++i) {
		const auto blend = LayerBlend(i);
		blends.push_back({
			LayerBlendName(blend),
			[=] {
				if (const auto layer = ActiveLayer(ActiveScene())) {
					layer->setBlend(blend);
					NotifyLayersChanged();
				}
			},
			active->blend() == blend,
		});
	}
	content->add(
		object_ptr<Chips>(content, std::move(blends)),
		style::margins(0, Px(4), 0, Px(4)));
	content->add(object_ptr<Label>(
		content,
		u"New strokes, text and stickers go to the active layer; the "
			"eraser works on it only. Hidden layers are not saved. The blend "
			"mode mixes the layer with everything below it, the photo too: "
			"Multiply darkens (shadows, line art over color), Screen and Add "
			"lighten (glow), Overlay and Soft light add contrast."_q,
		false), style::margins(0, Px(6), 0, 0));
}

} // namespace Xogram::EditorExt
