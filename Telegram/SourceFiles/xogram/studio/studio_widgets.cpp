// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/studio/studio_widgets.h"

#include "ui/painter.h"
#include "styles/style_basic.h"

#include <QtGui/QPainterPath>
#include <QtGui/QWheelEvent>

namespace Xogram::Studio {
namespace {

struct ThemeState {
	Theme theme;
	bool valid = false;
	rpl::event_stream<> changes;
	rpl::lifetime lifetime;
};

ThemeState &T() {
	static auto result = ThemeState();
	return result;
}

void Rebuild() {
	// Authentic PhotoCraft / ArtCraft neutral dark studio palette:
	// dedicated color-accurate dark chrome with electric-blue (#2b82f6) accents.
	auto &t = T().theme;
	t.dark = true;
	t.window = QColor(0x1e, 0x1e, 0x21);   // main dock & bar surface
	t.panel = QColor(0x27, 0x27, 0x2c);    // inputs, buttons, panel headers
	t.hover = QColor(0x33, 0x33, 0x3a);    // hover surface
	t.pressed = QColor(0x3e, 0x3e, 0x47);  // pressed surface
	t.border = QColor(0x34, 0x34, 0x3c);   // crisp 1px hairline borders
	t.fg = QColor(0xe6, 0xe6, 0xeb);       // primary text
	t.sub = QColor(0x98, 0x98, 0xa3);      // muted labels
	t.accent = QColor(0x2b, 0x82, 0xf6);   // ArtCraft electric blue
	t.accentFg = QColor(0xff, 0xff, 0xff);
	t.canvas = QColor(0x13, 0x13, 0x16);   // deep dark neutral canvas stage
	T().valid = true;
}

} // namespace

int Px(double value) {
	return int(std::round(value * style::Scale() / 100.));
}

QColor Mix(QColor a, QColor b, double ratio) {
	ratio = std::clamp(ratio, 0., 1.);
	return QColor::fromRgbF(
		a.redF() * (1. - ratio) + b.redF() * ratio,
		a.greenF() * (1. - ratio) + b.greenF() * ratio,
		a.blueF() * (1. - ratio) + b.blueF() * ratio,
		a.alphaF() * (1. - ratio) + b.alphaF() * ratio);
}

const Theme &CurrentTheme() {
	auto &state = T();
	if (!state.valid) {
		Rebuild();
		style::PaletteChanged() | rpl::on_next([] {
			Rebuild();
			T().changes.fire({});
		}, state.lifetime);
	}
	return state.theme;
}

rpl::producer<> ThemeChanges() {
	(void)CurrentTheme();
	return T().changes.events();
}

QString ToolName(Tool tool) {
	switch (tool) {
	case Tool::Brush: return u"Brush (B)"_q;
	case Tool::Eraser: return u"Eraser (E)"_q;
	case Tool::CloneStamp: return u"Clone Stamp (S, Alt+click source)"_q;
	case Tool::DodgeBurn: return u"Dodge / Burn (O)"_q;
	case Tool::Fill: return u"Fill (G)"_q;
	case Tool::Gradient: return u"Gradient (Shift+G)"_q;
	case Tool::Picker: return u"Color picker (I, or hold Alt)"_q;
	case Tool::Move: return u"Move (V)"_q;
	case Tool::SelectRect: return u"Rectangle selection (M)"_q;
	case Tool::SelectEllipse: return u"Ellipse selection (Shift+M)"_q;
	case Tool::SelectLasso: return u"Lasso selection (L)"_q;
	case Tool::Wand: return u"Magic wand (W)"_q;
	case Tool::Transform: return u"Free transform (Ctrl+T)"_q;
	case Tool::Crop: return u"Crop (C)"_q;
	case Tool::Line: return u"Line (U)"_q;
	case Tool::Rectangle: return u"Shapes (Shift+U)"_q;
	case Tool::Ellipse: return u"Ellipse (Ctrl+U)"_q;
	case Tool::Text: return u"Text (T)"_q;
	case Tool::Hand: return u"Hand (H, or hold Space)"_q;
	case Tool::Zoom: return u"Zoom (Z)"_q;
	}
	return QString();
}

void PaintToolIcon(QPainter &p, QRectF r, Tool tool, QColor color) {
	auto hq = PainterHighQualityEnabler(p);
	const auto s = r.width() / 24.;
	const auto at = [&](double x, double y) {
		return QPointF(r.x() + x * s, r.y() + y * s);
	};
	auto pen = QPen(color, 1.7 * s);
	pen.setCapStyle(Qt::RoundCap);
	pen.setJoinStyle(Qt::RoundJoin);
	p.setPen(pen);
	p.setBrush(Qt::NoBrush);
	auto path = QPainterPath();
	switch (tool) {
	case Tool::Brush:
		path.moveTo(at(19, 4));
		path.lineTo(at(10, 13));
		p.drawPath(path);
		path = QPainterPath(at(10, 13));
		path.cubicTo(at(6, 12), at(5, 16), at(5, 20));
		path.cubicTo(at(9, 20), at(12, 18), at(11, 14));
		p.setBrush(color);
		p.drawPath(path);
		break;
	case Tool::Eraser:
		path.moveTo(at(9, 20));
		path.lineTo(at(4, 15));
		path.lineTo(at(14, 5));
		path.lineTo(at(20, 11));
		path.lineTo(at(11, 20));
		path.closeSubpath();
		p.drawPath(path);
		p.drawLine(at(9, 9), at(15, 15));
		p.drawLine(at(9, 20), at(20, 20));
		break;
	case Tool::CloneStamp:
		// Rubber stamp handle + base
		p.drawEllipse(QRectF(at(9, 3.5), QSizeF(6 * s, 5.5 * s)));
		path.moveTo(at(10.2, 8.8));
		path.lineTo(at(9, 13));
		path.lineTo(at(5.5, 13));
		path.cubicTo(at(4.2, 13), at(4, 14.5), at(4, 16.5));
		path.lineTo(at(20, 16.5));
		path.cubicTo(at(20, 14.5), at(19.8, 13), at(18.5, 13));
		path.lineTo(at(15, 13));
		path.lineTo(at(13.8, 8.8));
		p.drawPath(path);
		p.drawLine(at(4, 20), at(20, 20));
		break;
	case Tool::DodgeBurn: {
		// Classic dodge/burn pin with half-shaded disc
		p.drawLine(at(4.5, 19.5), at(11.5, 12.5));
		const auto disc = QRectF(at(10.5, 4), QSizeF(9.5 * s, 9.5 * s));
		p.drawEllipse(disc);
		auto half = QPainterPath();
		half.moveTo(disc.center());
		half.arcTo(disc, -45, 180);
		half.closeSubpath();
		p.setBrush(color);
		p.drawPath(half);
	} break;
	case Tool::Fill:
		path.moveTo(at(5, 12));
		path.lineTo(at(11, 6));
		path.lineTo(at(18, 13));
		path.lineTo(at(12, 19));
		path.closeSubpath();
		p.drawPath(path);
		p.drawLine(at(8, 3), at(11, 6));
		p.setBrush(color);
		p.drawEllipse(QRectF(at(18, 15), QSizeF(3 * s, 4.5 * s)));
		break;
	case Tool::Gradient: {
		auto gradient = QLinearGradient(at(4, 4), at(20, 20));
		gradient.setColorAt(0., color);
		auto clear = color;
		clear.setAlpha(0);
		gradient.setColorAt(1., clear);
		p.setBrush(gradient);
		p.drawRoundedRect(QRectF(at(4, 4), at(20, 20)), 3 * s, 3 * s);
	} break;
	case Tool::Picker:
		p.drawLine(at(5, 19), at(13, 11));
		path.moveTo(at(11, 9));
		path.lineTo(at(15, 13));
		p.drawPath(path);
		p.setBrush(color);
		p.drawEllipse(QRectF(at(14, 4), QSizeF(6 * s, 6 * s)));
		break;
	case Tool::Move:
		p.drawLine(at(12, 3), at(12, 21));
		p.drawLine(at(3, 12), at(21, 12));
		for (const auto &[a, b, c] : std::array<std::array<QPointF, 3>, 4>{ {
			{ at(9, 6), at(12, 3), at(15, 6) },
			{ at(9, 18), at(12, 21), at(15, 18) },
			{ at(6, 9), at(3, 12), at(6, 15) },
			{ at(18, 9), at(21, 12), at(18, 15) },
		} }) {
			p.drawPolyline(QPolygonF{ a, b, c });
		}
		break;
	case Tool::SelectRect:
	case Tool::SelectEllipse:
	case Tool::SelectLasso: {
		pen.setStyle(Qt::DashLine);
		pen.setDashPattern({ 2., 2. });
		p.setPen(pen);
		if (tool == Tool::SelectRect) {
			p.drawRect(QRectF(at(4, 5), at(20, 19)));
		} else if (tool == Tool::SelectEllipse) {
			p.drawEllipse(QRectF(at(3, 5), at(21, 19)));
		} else {
			path.moveTo(at(12, 4));
			path.cubicTo(at(22, 4), at(22, 15), at(12, 15));
			path.cubicTo(at(3, 15), at(3, 4), at(12, 4));
			p.drawPath(path);
			pen.setStyle(Qt::SolidLine);
			p.setPen(pen);
			auto tail = QPainterPath(at(9, 14));
			tail.cubicTo(at(7, 18), at(10, 20), at(8, 22));
			p.drawPath(tail);
		}
	} break;
	case Tool::Wand:
		p.drawLine(at(4, 20), at(14, 10));
		p.drawLine(at(17, 3), at(17, 7));
		p.drawLine(at(15, 5), at(19, 5));
		p.drawLine(at(20, 9), at(20, 12));
		p.drawLine(at(18.5, 10.5), at(21.5, 10.5));
		p.drawLine(at(11, 4), at(11, 6));
		p.drawLine(at(10, 5), at(12, 5));
		break;
	case Tool::Transform: {
		pen.setStyle(Qt::DashLine);
		pen.setDashPattern({ 2., 2. });
		p.setPen(pen);
		p.drawPolygon(QPolygonF{ at(6, 5), at(19, 7), at(18, 19), at(4, 17) });
		pen.setStyle(Qt::SolidLine);
		p.setPen(pen);
		p.setBrush(color);
		for (const auto &point : { at(6, 5), at(19, 7), at(18, 19), at(4, 17) }) {
			p.drawRect(QRectF(point - QPointF(1.5 * s, 1.5 * s), QSizeF(3 * s, 3 * s)));
		}
	} break;
	case Tool::Crop:
		p.drawLine(at(7, 3), at(7, 17));
		p.drawLine(at(7, 17), at(21, 17));
		p.drawLine(at(3, 7), at(17, 7));
		p.drawLine(at(17, 7), at(17, 21));
		break;
	case Tool::Line:
		p.drawLine(at(5, 19), at(19, 5));
		break;
	case Tool::Rectangle:
		p.drawRoundedRect(QRectF(at(4, 6), at(20, 18)), 1.5 * s, 1.5 * s);
		break;
	case Tool::Ellipse:
		p.drawEllipse(QRectF(at(3, 6), at(21, 18)));
		break;
	case Tool::Text: {
		auto font = st::semiboldFont->f;
		font.setPixelSize(int(17 * s));
		p.setFont(font);
		p.drawText(r, Qt::AlignCenter, u"T"_q);
	} break;
	case Tool::Hand:
		path.moveTo(at(8, 13));
		path.lineTo(at(8, 6));
		path.moveTo(at(11, 12));
		path.lineTo(at(11, 4));
		path.moveTo(at(14, 12));
		path.lineTo(at(14, 5));
		path.moveTo(at(17, 13));
		path.lineTo(at(17, 8));
		p.drawPath(path);
		path = QPainterPath(at(8, 12));
		path.cubicTo(at(5, 10), at(4, 13), at(7, 16));
		path.cubicTo(at(9, 19), at(11, 21), at(14, 21));
		path.cubicTo(at(18, 21), at(17, 17), at(17, 12));
		p.drawPath(path);
		break;
	case Tool::Zoom:
		p.drawEllipse(QRectF(at(4, 4), QSizeF(12 * s, 12 * s)));
		p.drawLine(at(14.5, 14.5), at(20, 20));
		p.drawLine(at(7, 10), at(13, 10));
		p.drawLine(at(10, 7), at(10, 13));
		break;
	}
}

IconButton::IconButton(
	QWidget *parent,
	Fn<void(QPainter&, QRectF, QColor)> icon,
	QString tooltip,
	int size)
: RpWidget(parent)
, _icon(std::move(icon)) {
	resize(size, size);
	setToolTip(tooltip);
	setCursor(style::cur_pointer);
	ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());
}

void IconButton::setActive(bool active) {
	if (_active != active) {
		_active = active;
		update();
	}
}

void IconButton::setClickedCallback(Fn<void()> callback) {
	_clicked = std::move(callback);
}

void IconButton::setContextCallback(Fn<void(QPoint)> callback) {
	_context = std::move(callback);
}

void IconButton::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto &theme = CurrentTheme();
	const auto r = QRectF(rect()).marginsRemoved({ 2, 2, 2, 2 });
	if (_active || _over || _down) {
		p.setPen(Qt::NoPen);
		p.setBrush(_active
			? Mix(theme.accent, theme.panel, 0.2)
			: _down
			? theme.pressed
			: theme.hover);
		p.drawRoundedRect(r, Px(7), Px(7));
	}
	const auto inner = r.marginsRemoved(QMarginsF(
		r.width() * 0.18,
		r.height() * 0.18,
		r.width() * 0.18,
		r.height() * 0.18));
	if (_icon) {
		_icon(p, inner, _active ? theme.accentFg : theme.fg);
	}
}

void IconButton::mousePressEvent(QMouseEvent *e) {
	if (e->button() == Qt::LeftButton) {
		_down = true;
		update();
	} else if (e->button() == Qt::RightButton && _context) {
		_context(e->globalPosition().toPoint());
	}
}

void IconButton::mouseReleaseEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		return;
	}
	const auto was = std::exchange(_down, false);
	update();
	if (was && rect().contains(e->pos()) && _clicked) {
		_clicked();
	}
}

void IconButton::enterEventHook(QEnterEvent *e) {
	_over = true;
	update();
}

void IconButton::leaveEventHook(QEvent *e) {
	_over = false;
	update();
}

ValueSlider::ValueSlider(QWidget *parent, Args args)
: RpWidget(parent)
, _args(std::move(args)) {
	resize(Px(180), Px(26));
	setCursor(style::cur_pointer);
	ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());
}

void ValueSlider::setValue(double value) {
	_args.value = std::clamp(value, _args.min, _args.max);
	update();
}

double ValueSlider::ratioOf(double value) const {
	if (_args.max <= _args.min) {
		return 0.;
	}
	if (_args.logarithmic && _args.min > 0.) {
		return std::log(value / _args.min) / std::log(_args.max / _args.min);
	}
	return (value - _args.min) / (_args.max - _args.min);
}

double ValueSlider::valueAt(double ratio) const {
	ratio = std::clamp(ratio, 0., 1.);
	if (_args.logarithmic && _args.min > 0.) {
		return _args.min * std::pow(_args.max / _args.min, ratio);
	}
	return _args.min + (_args.max - _args.min) * ratio;
}

void ValueSlider::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto &theme = CurrentTheme();
	const auto r = QRectF(rect()).marginsRemoved({ 0.5, 1.5, 0.5, 1.5 });
	const auto radius = Px(4);
	p.setPen(Qt::NoPen);
	p.setBrush(theme.panel);
	p.drawRoundedRect(r, radius, radius);
	const auto frac = std::clamp(ratioOf(_args.value), 0., 1.);
	auto clip = QPainterPath();
	clip.addRoundedRect(r, radius, radius);
	p.setClipPath(clip);
	// Subtle translucent fill + crisp 2px ArtCraft blue bar along bottom
	auto fillCol = theme.accent;
	fillCol.setAlpha(44);
	p.setBrush(fillCol);
	p.drawRect(QRectF(r.x(), r.y(), r.width() * frac, r.height()));
	p.setBrush(theme.accent);
	p.drawRect(QRectF(r.x(), r.bottom() - 2.0, r.width() * frac, 2.0));
	p.setClipping(false);
	p.setPen(QPen(_dragging ? theme.accent : theme.border, 1));
	p.setBrush(Qt::NoBrush);
	p.drawRoundedRect(r, radius, radius);
	auto font = st::normalFont->f;
	p.setFont(font);
	p.setPen(theme.sub);
	const auto text = r.marginsRemoved({ double(Px(8)), 0., double(Px(8)), 0. });
	p.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, _args.label);
	// ArtCraft signature electric-blue numeric readout
	p.setPen(QColor(0x52, 0xa8, 0xff));
	p.drawText(
		text,
		Qt::AlignRight | Qt::AlignVCenter,
		QString::number(_args.value * _args.display, 'f', _args.decimals)
			+ _args.suffix);
}

void ValueSlider::setFromX(int x) {
	const auto value = valueAt(x / double(std::max(width(), 1)));
	const auto step = std::pow(10., -_args.decimals) / _args.display;
	const auto rounded = std::round(value / step) * step;
	if (rounded != _args.value) {
		_args.value = std::clamp(rounded, _args.min, _args.max);
		update();
		if (_args.changed) {
			_args.changed(_args.value);
		}
	}
}

void ValueSlider::mousePressEvent(QMouseEvent *e) {
	if (e->button() == Qt::LeftButton) {
		_dragging = true;
		setFromX(e->pos().x());
	}
}

void ValueSlider::mouseMoveEvent(QMouseEvent *e) {
	if (_dragging) {
		setFromX(e->pos().x());
	}
}

void ValueSlider::mouseReleaseEvent(QMouseEvent *e) {
	_dragging = false;
}

void ValueSlider::wheelEvent(QWheelEvent *e) {
	const auto steps = e->angleDelta().y() / 120.;
	if (!steps) {
		return;
	}
	const auto ratio = ratioOf(_args.value) + steps * 0.02;
	const auto value = std::clamp(valueAt(ratio), _args.min, _args.max);
	const auto step = std::pow(10., -_args.decimals) / _args.display;
	_args.value = std::round(value / step) * step;
	update();
	if (_args.changed) {
		_args.changed(_args.value);
	}
}

TextButton::TextButton(QWidget *parent, QString text, bool accent)
: RpWidget(parent)
, _text(std::move(text))
, _accent(accent) {
	resize(naturalWidth(), Px(28));
	setCursor(style::cur_pointer);
	ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());
}

int TextButton::naturalWidth() const {
	return st::normalFont->width(_text) + Px(22);
}

void TextButton::setText(const QString &text) {
	_text = text;
	resize(naturalWidth(), height());
	update();
}

void TextButton::setActive(bool active) {
	if (_active != active) {
		_active = active;
		update();
	}
}

void TextButton::setClickedCallback(Fn<void(QPoint)> callback) {
	_clicked = std::move(callback);
}

void TextButton::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto &theme = CurrentTheme();
	const auto r = QRectF(rect()).marginsRemoved({ 1, 2, 1, 2 });
	p.setPen(Qt::NoPen);
	if (_accent) {
		p.setBrush(_over ? Mix(theme.accent, theme.fg, 0.14) : theme.accent);
		p.drawRoundedRect(r, Px(4), Px(4));
		p.setFont(st::semiboldFont->f);
		p.setPen(theme.accentFg);
		p.drawText(r, Qt::AlignCenter, _text);
	} else {
		p.setBrush(_over ? theme.hover : (_active ? theme.panel : Qt::transparent));
		p.drawRoundedRect(r, Px(4), Px(4));
		if (_active) {
			p.setBrush(theme.accent);
			p.drawRect(QRectF(r.left() + Px(4), r.bottom() - 2.0, r.width() - Px(8), 2.0));
		}
		p.setFont(_active ? st::semiboldFont->f : st::normalFont->f);
		p.setPen(_active ? theme.fg : (_over ? theme.fg : theme.sub));
		p.drawText(r, Qt::AlignCenter, _text);
	}
}

void TextButton::mousePressEvent(QMouseEvent *e) {
}

void TextButton::mouseReleaseEvent(QMouseEvent *e) {
	if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && _clicked) {
		_clicked(mapToGlobal(QPoint(0, height())));
	}
}

void TextButton::enterEventHook(QEnterEvent *e) {
	_over = true;
	update();
}

void TextButton::leaveEventHook(QEvent *e) {
	_over = false;
	update();
}

FlowRow::FlowRow(QWidget *parent, int gap)
: RpWidget(parent)
, _gap(gap) {
}

int FlowRow::place(int width, bool apply) const {
	auto x = 0;
	auto y = 0;
	auto line = 0;
	for (const auto child : findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) {
		if (child->isHidden()) {
			continue;
		}
		const auto w = child->width();
		if (x > 0 && x + w > width) {
			x = 0;
			y += line + _gap;
			line = 0;
		}
		if (apply) {
			child->move(x, y);
		}
		x += w + _gap;
		line = std::max(line, child->height());
	}
	return y + line;
}

int FlowRow::heightForWidth(int width) const {
	return place(width, false);
}

void FlowRow::relayout() {
	const auto h = place(width(), true);
	if (height() != h) {
		resize(width(), h);
	}
}

void FlowRow::resizeEvent(QResizeEvent *e) {
	place(width(), true);
}

} // namespace Xogram::Studio
