// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/editor/color_panel.h"

#include "xogram/editor/text_look.h"

#include "ui/painter.h"

#include <QtGui/QMouseEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLineEdit>

namespace Xogram::EditorExt {
namespace {

[[nodiscard]] int Px(int value) {
	return style::ConvertScale(value);
}

constexpr auto kColumns = 12;

[[nodiscard]] const std::vector<std::vector<QColor>> &Palettes() {
	static const auto result = [] {
		const auto row = [](std::initializer_list<const char*> list) {
			auto colors = std::vector<QColor>();
			for (const auto name : list) {
				colors.push_back(QColor::fromString(QLatin1String(name)));
			}
			return colors;
		};
		return std::vector<std::vector<QColor>>{
			row({ "#000000", "#FFFFFF", "#FF3B30", "#FF9500", "#FFCC00",
				"#34C759", "#00C7BE", "#30B0FF", "#007AFF", "#5856D6",
				"#AF52DE", "#FF2D55" }),
			row({ "#FFD1DC", "#FFE4C4", "#FFF5BA", "#D4F0C0", "#C1F0E8",
				"#C7E9FF", "#C9D6FF", "#E0CCFF", "#F8D0F0", "#F5E6D3",
				"#E8E8E8", "#D7F2E3" }),
			row({ "#FF00FF", "#FF0080", "#FF3300", "#FFFF00", "#CCFF00",
				"#39FF14", "#00FF99", "#00FFFF", "#00BFFF", "#7F00FF",
				"#BF00FF", "#FF6EC7" }),
			row({ "#3E2723", "#5D4037", "#795548", "#A1887F", "#BF8F5A",
				"#D7B98E", "#827717", "#558B2F", "#33691E", "#4E5B31",
				"#1B4F72", "#7B241C" }),
			row({ "#FFE0BD", "#FFDBAC", "#FFCD94", "#F1C27D", "#EAC086",
				"#E0AC69", "#FFAD60", "#C68642", "#A1665E", "#8D5524",
				"#6B4226", "#503335" }),
			row({ "#111111", "#222222", "#333333", "#444444", "#555555",
				"#777777", "#999999", "#AAAAAA", "#BBBBBB", "#CCCCCC",
				"#DDDDDD", "#F2F2F2" }),
		};
	}();
	return result;
}

void PaintChecker(QPainter &p, QRect rect) {
	const auto cell = Px(5);
	p.save();
	p.setClipRect(rect);
	p.fillRect(rect, QColor(220, 220, 220));
	for (auto y = rect.top(); y < rect.bottom(); y += cell) {
		for (auto x = rect.left(); x < rect.right(); x += cell) {
			if (((x - rect.left()) / cell + (y - rect.top()) / cell) % 2) {
				p.fillRect(x, y, cell, cell, QColor(160, 160, 160));
			}
		}
	}
	p.restore();
}

} // namespace

namespace Look {
QColor Background() { return QColor(28, 28, 30, 248); }
QColor Card() { return QColor(46, 46, 50); }
QColor CardOver() { return QColor(62, 62, 68); }
QColor Text() { return QColor(255, 255, 255); }
QColor Sub() { return QColor(165, 165, 172); }
QColor Accent() { return QColor(64, 160, 255); }
} // namespace Look

ColorPanel::ColorPanel(
	QWidget *parent,
	QColor color,
	Fn<void(QColor)> changed)
: RpWidget(parent)
, _changed(std::move(changed))
, _hex(Ui::CreateChild<QLineEdit>(this)) {
	_hex->setFrame(false);
	_hex->setStyleSheet(u"QLineEdit{background:#2e2e32;color:white;"
		"border-radius:6px;padding:2px 8px;}"_q);
	_hex->setMaxLength(9);
	QObject::connect(_hex, &QLineEdit::editingFinished, [=] {
		auto text = _hex->text().trimmed();
		if (!text.startsWith('#')) {
			text.prepend('#');
		}
		const auto parsed = QColor::fromString(text);
		if (parsed.isValid()) {
			setColor(parsed);
			_changed(_color);
		}
	});
	setMouseTracking(true);
	setColor(color);
	resize(Px(280), Px(440));
	const auto all = swatches();
	resize(width(), (all.empty() ? previewRect().bottom() : all.back().first.bottom()) + Px(14));
	layout();
	hide();
}

void ColorPanel::setEyedropperSource(Fn<QImage()> grab) {
	_grab = std::move(grab);
}

rpl::producer<QColor> ColorPanel::chosen() const {
	return _chosen.events();
}

void ColorPanel::setColor(QColor color) {
	auto h = 0.f;
	auto s = 0.f;
	auto v = 0.f;
	auto a = 0.f;
	color.getHsvF(&h, &s, &v, &a);
	if (h >= 0.f) {
		_hue = h;
	}
	_saturation = s;
	_value = v;
	_alpha = a;
	updateFromHsv(false);
}

void ColorPanel::updateFromHsv(bool notify) {
	_color = QColor::fromHsvF(_hue, _saturation, _value, _alpha);
	_hex->setText(_color.alpha() == 255
		? _color.name(QColor::HexRgb).toUpper()
		: _color.name(QColor::HexArgb).toUpper());
	update();
	if (notify) {
		_changed(_color);
	}
}

void ColorPanel::showAt(QPoint bottomCenter) {
	const auto parent = parentWidget();
	auto x = bottomCenter.x() - width() / 2;
	auto y = bottomCenter.y() - height();
	x = std::clamp(x, Px(8), std::max(parent->width() - width() - Px(8), Px(8)));
	y = std::clamp(y, Px(8), std::max(parent->height() - height() - Px(8), Px(8)));
	move(x, y);
	const auto all = swatches(); // recent colors may add a row
	resize(width(), all.back().first.bottom() + Px(14));
	show();
	raise();
	qApp->installEventFilter(this);
}

void ColorPanel::finish() {
	qApp->removeEventFilter(this);
	hide();
	AddRecentColor(_color);
	_chosen.fire_copy(_color);
}

bool ColorPanel::eventFilter(QObject *o, QEvent *e) {
	if (e->type() == QEvent::MouseButtonPress && isVisible()) {
		const auto mouse = static_cast<QMouseEvent*>(e);
		const auto global = mouse->globalPosition().toPoint();
		if (!rect().contains(mapFromGlobal(global))) {
			finish();
		}
	} else if (e->type() == QEvent::KeyPress && isVisible()) {
		const auto key = static_cast<QKeyEvent*>(e)->key();
		if (key == Qt::Key_Escape) {
			finish();
			return true;
		}
	}
	return false;
}

QRect ColorPanel::squareRect() const {
	const auto pad = Px(12);
	return QRect(pad, pad, width() - 2 * pad, Px(150));
}

QRect ColorPanel::hueRect() const {
	const auto square = squareRect();
	return QRect(square.x(), square.bottom() + Px(12), square.width(), Px(14));
}

QRect ColorPanel::alphaRect() const {
	const auto hue = hueRect();
	return QRect(hue.x(), hue.bottom() + Px(10), hue.width(), Px(14));
}

QRect ColorPanel::previewRect() const {
	const auto alpha = alphaRect();
	return QRect(alpha.x(), alpha.bottom() + Px(12), Px(32), Px(32));
}

QRect ColorPanel::dropperRect() const {
	const auto preview = previewRect();
	return QRect(
		width() - Px(12) - Px(32),
		preview.y(),
		Px(32),
		Px(32));
}

void ColorPanel::layout() {
	const auto preview = previewRect();
	const auto dropper = dropperRect();
	_hex->setGeometry(
		preview.right() + Px(10),
		preview.y() + Px(3),
		dropper.x() - preview.right() - Px(20),
		Px(26));
}

std::vector<std::pair<QRect, QColor>> ColorPanel::swatches() const {
	auto result = std::vector<std::pair<QRect, QColor>>();
	const auto left = Px(12);
	const auto full = width() - 2 * left;
	const auto cell = double(full) / kColumns;
	const auto size = int(cell) - Px(3);
	auto y = previewRect().bottom() + Px(14);
	auto rows = Palettes();
	const auto recent = RecentColors();
	if (!recent.empty()) {
		rows.insert(rows.begin(), std::vector<QColor>(
			recent.begin(),
			recent.begin() + std::min(int(recent.size()), kColumns)));
	}
	for (const auto &row : rows) {
		for (auto i = 0; i != int(row.size()) && i != kColumns; ++i) {
			result.push_back({
				QRect(left + int(i * cell), y, size, size),
				row[i],
			});
		}
		y += int(cell);
	}
	return result;
}

void ColorPanel::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	p.setPen(Qt::NoPen);
	p.setBrush(Look::Background());
	p.drawRoundedRect(rect(), Px(14), Px(14));

	// Saturation / value square for the current hue.
	const auto square = squareRect();
	if (_squareCache.isNull() || _squareCacheHue != _hue) {
		const auto ratio = style::DevicePixelRatio();
		auto image = QImage(square.size() * ratio, QImage::Format_RGB32);
		for (auto y = 0; y != image.height(); ++y) {
			const auto line = reinterpret_cast<QRgb*>(image.scanLine(y));
			const auto v = 1. - y / double(image.height() - 1);
			for (auto x = 0; x != image.width(); ++x) {
				const auto s = x / double(image.width() - 1);
				line[x] = QColor::fromHsvF(_hue, s, v).rgb();
			}
		}
		image.setDevicePixelRatio(ratio);
		_squareCache = image;
		_squareCacheHue = _hue;
	}
	{
		auto path = QPainterPath();
		path.addRoundedRect(square, Px(8), Px(8));
		p.save();
		p.setClipPath(path);
		p.drawImage(square, _squareCache);
		p.restore();
	}
	const auto knob = QPointF(
		square.x() + _saturation * square.width(),
		square.y() + (1. - _value) * square.height());
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(Qt::white, Px(2)));
	p.drawEllipse(knob, Px(7), Px(7));
	p.setPen(QPen(QColor(0, 0, 0, 90), 1));
	p.drawEllipse(knob, Px(8), Px(8));

	// Hue bar.
	const auto hue = hueRect();
	auto gradient = QLinearGradient(hue.topLeft(), hue.topRight());
	for (auto i = 0; i <= 6; ++i) {
		gradient.setColorAt(i / 6., QColor::fromHsvF(std::fmod(i / 6., 1.), 1., 1.));
	}
	p.setPen(Qt::NoPen);
	p.setBrush(gradient);
	p.drawRoundedRect(hue, hue.height() / 2., hue.height() / 2.);
	const auto knobX = hue.x() + _hue * hue.width();
	p.setBrush(QColor::fromHsvF(_hue, 1., 1.));
	p.setPen(QPen(Qt::white, Px(2)));
	p.drawEllipse(QPointF(knobX, hue.center().y() + 0.5), Px(8), Px(8));

	// Opacity bar over a checkerboard.
	const auto alpha = alphaRect();
	{
		auto path = QPainterPath();
		path.addRoundedRect(alpha, alpha.height() / 2., alpha.height() / 2.);
		p.save();
		p.setClipPath(path);
		PaintChecker(p, alpha);
		auto fade = QLinearGradient(alpha.topLeft(), alpha.topRight());
		auto from = _color;
		from.setAlpha(0);
		auto to = _color;
		to.setAlpha(255);
		fade.setColorAt(0., from);
		fade.setColorAt(1., to);
		p.fillRect(alpha, fade);
		p.restore();
	}
	const auto alphaX = alpha.x() + _alpha * alpha.width();
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(Qt::white, Px(2)));
	p.drawEllipse(QPointF(alphaX, alpha.center().y() + 0.5), Px(8), Px(8));

	// Current color and the eyedropper.
	const auto preview = previewRect();
	{
		auto path = QPainterPath();
		path.addRoundedRect(preview, Px(8), Px(8));
		p.save();
		p.setClipPath(path);
		PaintChecker(p, preview);
		p.fillRect(preview, _color);
		p.restore();
	}
	const auto dropper = dropperRect();
	p.setPen(Qt::NoPen);
	p.setBrush(Look::Card());
	p.drawRoundedRect(dropper, Px(8), Px(8));
	{
		// Pipette: a bulb, a collar and a thin glass tube with a drop.
		p.save();
		p.translate(dropper.center());
		p.rotate(45);
		const auto u = Px(1);
		p.setPen(Qt::NoPen);
		p.setBrush(Look::Text());
		p.drawRoundedRect(QRectF(-3.5 * u, -12 * u, 7 * u, 7 * u), 3 * u, 3 * u);
		p.drawRect(QRectF(-4.5 * u, -5.5 * u, 9 * u, 2 * u));
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(Look::Text(), 1.5 * u));
		p.drawRoundedRect(QRectF(-2 * u, -3.5 * u, 4 * u, 11 * u), 1.5 * u, 1.5 * u);
		p.setPen(Qt::NoPen);
		p.setBrush(_color.alpha() ? _color : Look::Text());
		p.drawEllipse(QPointF(0, 10.5 * u), 1.6 * u, 1.6 * u);
		p.restore();
	}

	for (const auto &[rect, color] : swatches()) {
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		p.drawRoundedRect(rect, Px(5), Px(5));
		if (color.rgba() == _color.rgba()) {
			p.setBrush(Qt::NoBrush);
			p.setPen(QPen(Look::Accent(), Px(2)));
			p.drawRoundedRect(rect.marginsAdded({ 2, 2, 2, 2 }), Px(6), Px(6));
		}
	}
}

void ColorPanel::mousePressEvent(QMouseEvent *e) {
	const auto point = e->pos();
	if (squareRect().contains(point)) {
		_drag = Drag::Square;
	} else if (hueRect().marginsAdded({ 0, 6, 0, 6 }).contains(point)) {
		_drag = Drag::Hue;
	} else if (alphaRect().marginsAdded({ 0, 6, 0, 6 }).contains(point)) {
		_drag = Drag::Alpha;
	} else if (dropperRect().contains(point)) {
		startEyedropper();
		return;
	} else {
		for (const auto &[rect, color] : swatches()) {
			if (rect.contains(point)) {
				pickSwatch(color);
				return;
			}
		}
		return;
	}
	dragTo(point);
}

void ColorPanel::mouseMoveEvent(QMouseEvent *e) {
	if (_drag != Drag::None) {
		dragTo(e->pos());
		return;
	}
	const auto dropper = dropperRect().contains(e->pos());
	setToolTip(dropper
		? u"Eyedropper: click, then click anywhere on the picture"_q
		: QString());
	setCursor(dropper ? style::cur_pointer : style::cur_default);
}

void ColorPanel::mouseReleaseEvent(QMouseEvent *e) {
	if (_drag != Drag::None) {
		dragTo(e->pos());
		_drag = Drag::None;
	}
}

void ColorPanel::dragTo(QPoint point) {
	const auto ratio = [](int value, int from, int size) {
		return std::clamp((value - from) / double(std::max(size, 1)), 0., 1.);
	};
	switch (_drag) {
	case Drag::Square: {
		const auto square = squareRect();
		_saturation = ratio(point.x(), square.x(), square.width());
		_value = 1. - ratio(point.y(), square.y(), square.height());
	} break;
	case Drag::Hue: {
		const auto hue = hueRect();
		_hue = std::min(ratio(point.x(), hue.x(), hue.width()), 0.9999);
	} break;
	case Drag::Alpha: {
		const auto alpha = alphaRect();
		_alpha = ratio(point.x(), alpha.x(), alpha.width());
	} break;
	case Drag::None:
		return;
	}
	updateFromHsv(true);
}

void ColorPanel::pickSwatch(QColor color) {
	const auto alpha = _alpha;
	setColor(color);
	if (color.alpha() == 255) {
		_alpha = alpha; // swatches keep the chosen opacity
	}
	updateFromHsv(true);
}

void ColorPanel::startEyedropper() {
	if (!_grab) {
		return;
	}
	const auto parent = parentWidget();
	qApp->removeEventFilter(this);
	hide();
	_dropper = base::make_unique_q<Ui::RpWidget>(parent);
	_dropper->setGeometry(parent->rect());
	_dropper->setCursor(Qt::CrossCursor);
	_dropper->show();
	_dropper->raise();
	_dropper->events() | rpl::on_next([=](not_null<QEvent*> event) {
		if (event->type() != QEvent::MouseButtonPress) {
			return;
		}
		const auto point = static_cast<QMouseEvent*>(event.get())->pos();
		const auto image = _grab();
		const auto ratio = image.devicePixelRatio();
		const auto pixel = (QPointF(point) * ratio).toPoint();
		if (image.rect().contains(pixel)) {
			setColor(QColor(image.pixel(pixel)));
			updateFromHsv(true);
		}
		crl::on_main(this, [=] {
			_dropper = nullptr;
			show();
			raise();
			qApp->installEventFilter(this);
		});
	}, _dropper->lifetime());
}

} // namespace Xogram::EditorExt
