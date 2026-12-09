// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/studio/studio_panels.h"

#include "ui/painter.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/scroll_area.h"
#include "xogram/studio/studio_widgets.h"
#include "styles/style_basic.h"
#include "styles/style_widgets.h"

#include <QtWidgets/QLineEdit>

namespace Xogram::Studio {
namespace {

void PaintChecker(QPainter &p, QRectF rect) {
	const auto size = std::max(rect.width() / 6., 3.);
	p.save();
	p.setClipRect(rect);
	p.fillRect(rect, QColor(255, 255, 255));
	for (auto y = 0; y * size < rect.height(); ++y) {
		for (auto x = (y % 2); x * size < rect.width(); x += 2) {
			p.fillRect(
				QRectF(rect.x() + x * size, rect.y() + y * size, size, size),
				QColor(0xdd, 0xdd, 0xe0));
		}
	}
	p.restore();
}

void StyleLineEdit(QLineEdit *field) {
	const auto &theme = CurrentTheme();
	field->setStyleSheet(u"QLineEdit { background: %1; color: %2; "
		"border: 1px solid %3; border-radius: 6px; padding: 2px 6px; "
		"selection-background-color: %4; }"_q
			.arg(theme.panel.name(), theme.fg.name(), theme.border.name(),
				theme.accent.name()));
}

// A text row: hints in the options bar.
class Hint final : public Ui::RpWidget {
public:
	Hint(QWidget *parent, QString text) : RpWidget(parent), _text(text) {
		resize(st::normalFont->width(text) + Px(8), Px(28));
		setAttribute(Qt::WA_TransparentForMouseEvents);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		p.setFont(st::normalFont->f);
		p.setPen(CurrentTheme().sub);
		p.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, _text);
	}

private:
	QString _text;

};

void PaintGlyph(QPainter &p, QRectF r, QColor color, const QString &kind) {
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
	if (kind == u"add"_q) {
		p.drawLine(at(12, 5), at(12, 19));
		p.drawLine(at(5, 12), at(19, 12));
	} else if (kind == u"copy"_q) {
		p.drawRoundedRect(QRectF(at(8, 8), at(19, 19)), 2 * s, 2 * s);
		p.drawPolyline(QPolygonF{ at(5, 15), at(5, 5), at(15, 5) });
	} else if (kind == u"delete"_q) {
		p.drawLine(at(5, 7), at(19, 7));
		p.drawPolyline(QPolygonF{ at(7, 7), at(8, 20), at(16, 20), at(17, 7) });
		p.drawLine(at(10, 4), at(14, 4));
	} else if (kind == u"merge"_q) {
		p.drawLine(at(12, 4), at(12, 15));
		p.drawPolyline(QPolygonF{ at(8, 11), at(12, 15), at(16, 11) });
		p.drawLine(at(5, 19), at(19, 19));
	} else if (kind == u"up"_q) {
		p.drawPolyline(QPolygonF{ at(6, 14), at(12, 8), at(18, 14) });
	} else if (kind == u"down"_q) {
		p.drawPolyline(QPolygonF{ at(6, 10), at(12, 16), at(18, 10) });
	} else if (kind == u"alpha"_q) {
		p.drawRoundedRect(QRectF(at(6, 10), at(18, 20)), 2 * s, 2 * s);
		p.drawArc(QRectF(at(8, 4), at(16, 14)), 0, 180 * 16);
		PaintChecker(p, QRectF(at(9, 13), at(15, 17)));
	} else if (kind == u"mask"_q) {
		p.drawRoundedRect(QRectF(at(4, 5), at(20, 19)), 2.5 * s, 2.5 * s);
		auto half = QPainterPath();
		half.moveTo(at(12, 7.5));
		half.arcTo(QRectF(at(7.5, 7.5), at(16.5, 16.5)), 90, 180);
		half.closeSubpath();
		p.setBrush(color);
		p.drawPath(half);
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(QRectF(at(7.5, 7.5), at(16.5, 16.5)));
	} else if (kind == u"fx"_q) {
		auto f = st::semiboldFont->f;
		f.setPixelSize(int(13 * s));
		f.setItalic(true);
		p.setFont(f);
		p.setPen(color);
		p.drawText(r, Qt::AlignCenter, u"fx"_q);
	}
}

} // namespace

// --- Color -------------------------------------------------------------------

ColorDock::ColorDock(QWidget *parent, Fn<void(QColor)> chosen)
: RpWidget(parent)
, _chosen(std::move(chosen)) {
	for (const auto &hex : {
			"#000000", "#3a3a3c", "#7c7c80", "#b8b8bc", "#e8e8ea", "#ffffff",
			"#e53935", "#fb8c00", "#fdd835", "#43a047", "#00acc1", "#1e88e5",
			"#3949ab", "#8e24aa", "#d81b60", "#6d4c41", "#f6c7a4", "#c68863" }) {
		_palette.push_back(QColor(QString::fromLatin1(hex)));
	}
	_hex = new QLineEdit(this);
	_hex->setMaxLength(9);
	StyleLineEdit(_hex);
	QObject::connect(_hex, &QLineEdit::editingFinished, [=] {
		auto text = _hex->text().trimmed();
		if (!text.startsWith('#')) {
			text.prepend('#');
		}
		const auto color = QColor(text);
		if (color.isValid()) {
			setColor(color);
			if (_chosen) {
				_chosen(color);
			}
		}
	});
	ThemeChanges() | rpl::on_next([=] {
		StyleLineEdit(_hex);
		update();
	}, lifetime());
	setColor(QColor(24, 24, 28));
}

void ColorDock::setColor(QColor color) {
	float h = 0.f;
	float s = 0.f;
	float v = 0.f;
	color.getHsvF(&h, &s, &v);
	if (h >= 0.) {
		_hue = h;
	}
	_saturation = s;
	_value = v;
	apply(false);
}

void ColorDock::remember(QColor color) {
	_recent.erase(ranges::remove(_recent, color), end(_recent));
	_recent.insert(_recent.begin(), color);
	if (_recent.size() > 9) {
		_recent.resize(9);
	}
	update();
}

void ColorDock::apply(bool notify) {
	const auto color = QColor::fromHsvF(_hue, _saturation, _value);
	if (!_hex->hasFocus()) {
		_hex->setText(color.name().toUpper());
	}
	update();
	if (notify && _chosen) {
		_chosen(color);
	}
}

int ColorDock::heightForWidth(int width) const {
	const auto pad = Px(10);
	const auto square = std::min(width - pad * 3 - Px(16), Px(190));
	const auto cell = (width - pad * 2) / 9;
	return pad + square + pad + Px(28) + pad + cell + Px(6) + cell * 2 + pad;
}

void ColorDock::layout() {
	const auto pad = Px(10);
	const auto bar = Px(16);
	const auto square = std::min(width() - pad * 3 - bar, Px(190));
	const auto left = (width() - square - pad - bar) / 2;
	_square = QRect(left, pad, square, square);
	_hueBar = QRect(_square.right() + 1 + pad, pad, bar, square);
	const auto y = _square.bottom() + 1 + pad;
	_hex->setGeometry(pad, y, Px(110), Px(28));
	const auto cell = (width() - pad * 2) / 9;
	_recentRect = QRect(pad, y + Px(28) + pad, cell * 9, cell);
	_swatches = QRect(pad, _recentRect.bottom() + 1 + Px(6), cell * 9, cell * 2);
}

void ColorDock::resizeEvent(QResizeEvent *e) {
	layout();
}

QColor ColorDock::swatchAt(QPoint point) const {
	const auto cell = _recentRect.height();
	if (cell <= 0) {
		return QColor();
	}
	if (_recentRect.contains(point)) {
		const auto i = (point.x() - _recentRect.x()) / cell;
		return (i < int(_recent.size())) ? _recent[i] : QColor();
	} else if (_swatches.contains(point)) {
		const auto i = ((point.y() - _swatches.y()) / cell) * 9
			+ (point.x() - _swatches.x()) / cell;
		return (i < int(_palette.size())) ? _palette[i] : QColor();
	}
	return QColor();
}

void ColorDock::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto &theme = CurrentTheme();
	p.fillRect(rect(), theme.window);
	if (_square.isEmpty()) {
		return;
	}
	const auto ratio = devicePixelRatioF();
	const auto target = _square.size() * ratio;
	if (_squareCache.size() != target || _squareHue != _hue) {
		const auto w = std::max(target.width(), 1);
		const auto h = std::max(target.height(), 1);
		_squareCache = QImage(w, h, QImage::Format_RGB32);
		for (auto y = 0; y != h; ++y) {
			auto line = reinterpret_cast<QRgb*>(_squareCache.scanLine(y));
			const auto v = 1. - y / double(std::max(h - 1, 1));
			for (auto x = 0; x != w; ++x) {
				line[x] = QColor::fromHsvF(
					_hue,
					x / double(std::max(w - 1, 1)),
					v).rgb();
			}
		}
		_squareCache.setDevicePixelRatio(ratio);
		_squareHue = _hue;
	}
	auto clip = QPainterPath();
	clip.addRoundedRect(_square, Px(6), Px(6));
	p.save();
	p.setClipPath(clip);
	p.drawImage(_square.topLeft(), _squareCache);
	p.restore();
	auto hue = QLinearGradient(_hueBar.topLeft(), _hueBar.bottomLeft());
	for (auto i = 0; i <= 6; ++i) {
		hue.setColorAt(i / 6., QColor::fromHsvF(std::min(i / 6., 0.9999), 1., 1.));
	}
	p.setPen(Qt::NoPen);
	p.setBrush(hue);
	p.drawRoundedRect(_hueBar, Px(5), Px(5));
	// Markers.
	const auto marker = QPointF(
		_square.x() + _saturation * _square.width(),
		_square.y() + (1. - _value) * _square.height());
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QColor(0, 0, 0, 160), 3.));
	p.drawEllipse(marker, Px(6), Px(6));
	p.setPen(QPen(QColor(255, 255, 255), 1.5));
	p.drawEllipse(marker, Px(6), Px(6));
	const auto y = _hueBar.y() + _hue * _hueBar.height();
	p.setPen(QPen(QColor(255, 255, 255), 2.));
	p.drawRoundedRect(
		QRectF(_hueBar.x() - 2, y - 3, _hueBar.width() + 4, 6),
		3,
		3);
	// The current color next to the hex.
	const auto current = QColor::fromHsvF(_hue, _saturation, _value);
	const auto chip = QRect(
		_hex->geometry().right() + Px(10),
		_hex->y(),
		width() - _hex->geometry().right() - Px(20),
		_hex->height());
	p.setPen(QPen(theme.border, 1));
	p.setBrush(current);
	p.drawRoundedRect(chip, Px(6), Px(6));
	// Swatches.
	const auto cell = _recentRect.height();
	const auto paintSwatch = [&](QRect r, QColor color) {
		p.setPen(QPen(theme.border, 1));
		p.setBrush(color);
		p.drawRoundedRect(r.marginsRemoved({ 2, 2, 2, 2 }), Px(4), Px(4));
	};
	for (auto i = 0; i != 9; ++i) {
		const auto r = QRect(_recentRect.x() + i * cell, _recentRect.y(), cell, cell);
		if (i < int(_recent.size())) {
			paintSwatch(r, _recent[i]);
		} else {
			p.setPen(QPen(theme.border, 1, Qt::DashLine));
			p.setBrush(Qt::NoBrush);
			p.drawRoundedRect(r.marginsRemoved({ 3, 3, 3, 3 }), Px(4), Px(4));
		}
	}
	for (auto i = 0; i != int(_palette.size()); ++i) {
		const auto r = QRect(
			_swatches.x() + (i % 9) * cell,
			_swatches.y() + (i / 9) * cell,
			cell,
			cell);
		paintSwatch(r, _palette[i]);
	}
}

void ColorDock::pickAt(QPoint point) {
	if (_drag == Drag::Square) {
		_saturation = std::clamp(
			(point.x() - _square.x()) / double(_square.width()),
			0.,
			1.);
		_value = 1. - std::clamp(
			(point.y() - _square.y()) / double(_square.height()),
			0.,
			1.);
	} else if (_drag == Drag::Hue) {
		_hue = std::clamp(
			(point.y() - _hueBar.y()) / double(_hueBar.height()),
			0.,
			0.9999);
	}
	apply(true);
}

void ColorDock::mousePressEvent(QMouseEvent *e) {
	const auto point = e->pos();
	if (_square.contains(point)) {
		_drag = Drag::Square;
		pickAt(point);
	} else if (_hueBar.adjusted(-4, 0, 4, 0).contains(point)) {
		_drag = Drag::Hue;
		pickAt(point);
	} else if (const auto color = swatchAt(point); color.isValid()) {
		setColor(color);
		if (_chosen) {
			_chosen(color);
		}
	}
}

void ColorDock::mouseMoveEvent(QMouseEvent *e) {
	if (_drag != Drag::None) {
		pickAt(e->pos());
	}
}

void ColorDock::mouseReleaseEvent(QMouseEvent *e) {
	if (_drag != Drag::None) {
		_drag = Drag::None;
		remember(QColor::fromHsvF(_hue, _saturation, _value));
	}
}

// --- Layers ------------------------------------------------------------------

class LayersDock::List final : public Ui::RpWidget {
public:
	List(QWidget *parent, Fn<Document*()> document)
	: RpWidget(parent)
	, _document(std::move(document)) {
		setMouseTracking(true);
		ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());
	}

	void refresh() {
		const auto document = _document();
		const auto count = document ? int(document->layers().size()) : 0;
		resize(width(), std::max(count, 1) * row());
		_thumbs.clear();
		_maskThumbs.clear();
		update();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto &theme = CurrentTheme();
		p.fillRect(rect(), theme.window);
		const auto document = _document();
		if (!document) {
			return;
		}
		const auto &layers = document->layers();
		const auto h = row();
		for (auto i = 0; i != int(layers.size()); ++i) {
			const auto index = int(layers.size()) - 1 - i;
			const auto &layer = layers[index];
			const auto r = QRect(0, i * h, width(), h);
			if (!r.intersects(e->rect())) {
				continue;
			}
			const auto active = (index == document->activeIndex());
			if (active) {
				p.setPen(Qt::NoPen);
				p.setBrush(Mix(theme.accent, theme.window, 0.72));
				p.drawRoundedRect(r.marginsRemoved({ 4, 2, 4, 2 }), Px(7), Px(7));
			} else if (index == _over) {
				p.setPen(Qt::NoPen);
				p.setBrush(theme.hover);
				p.drawRoundedRect(r.marginsRemoved({ 4, 2, 4, 2 }), Px(7), Px(7));
			}
			// Eye.
			const auto eye = QRectF(r.x() + Px(10), r.y() + (h - Px(20)) / 2., Px(20), Px(20));
			p.setPen(QPen(layer.visible ? theme.fg : theme.sub, 1.5));
			p.setBrush(Qt::NoBrush);
			auto path = QPainterPath();
			path.moveTo(eye.left(), eye.center().y());
			path.quadTo(eye.center().x(), eye.top(), eye.right(), eye.center().y());
			path.quadTo(eye.center().x(), eye.bottom(), eye.left(), eye.center().y());
			p.drawPath(path);
			if (layer.visible) {
				p.setBrush(theme.fg);
				p.drawEllipse(eye.center(), Px(3), Px(3));
			} else {
				p.drawLine(eye.bottomLeft(), eye.topRight());
			}
			// Thumbnail.
			const auto thumb = QRect(
				r.x() + Px(38),
				r.y() + Px(5),
				h - Px(10),
				h - Px(10));
			const auto hasMask = !layer.mask.isNull();
			const auto editingMask = active && document->editingMask();
			const auto paintThumb = [&](QRect where, bool mask) {
				auto &cached = mask ? _maskThumbs[layer.id] : _thumbs[layer.id];
				if (cached.isNull()) {
					cached = document->thumbnail(
						index,
						where.size() * devicePixelRatioF(),
						mask);
				}
				if (!mask) {
					PaintChecker(p, QRectF(where));
				}
				if (!cached.isNull()) {
					const auto size = cached.size() / devicePixelRatioF();
					p.drawImage(QRectF(
						where.x() + (where.width() - size.width()) / 2.,
						where.y() + (where.height() - size.height()) / 2.,
						size.width(),
						size.height()), cached);
				}
				const auto edited = active && hasMask && (mask == editingMask);
				p.setPen(edited
					? QPen(theme.accent, 2.)
					: QPen(theme.border, 1.));
				p.setBrush(Qt::NoBrush);
				p.drawRect(edited ? where.adjusted(-1, -1, 1, 1) : where);
				if (mask && !layer.maskEnabled) {
					p.setPen(QPen(QColor(0xe5, 0x39, 0x35), 2.));
					p.drawLine(where.topLeft(), where.bottomRight());
					p.drawLine(where.topRight(), where.bottomLeft());
				}
			};
			paintThumb(thumb, false);
			auto last = thumb;
			if (hasMask) {
				last = thumb.translated(thumb.width() + Px(12), 0);
				paintThumb(last, true);
				// The chain between them: the mask moves with the layer.
				const auto c = QPointF(
					(thumb.right() + last.left()) / 2. + 0.5,
					thumb.center().y() + 0.5);
				const auto color = layer.maskLinked
					? theme.fg
					: Mix(theme.sub, theme.window, 0.5);
				p.setPen(QPen(color, 1.4));
				p.setBrush(Qt::NoBrush);
				const auto link = QSizeF(Px(5), Px(7));
				p.drawRoundedRect(
					QRectF(c - QPointF(link.width() / 2., link.height() - Px(1)), link),
					Px(2.5),
					Px(2.5));
				p.drawRoundedRect(
					QRectF(c - QPointF(link.width() / 2., -Px(1)), link),
					Px(2.5),
					Px(2.5));
				if (layer.maskLinked) {
					p.drawLine(c - QPointF(0, Px(2)), c + QPointF(0, Px(2)));
				}
			}
			// Name and details.
			const auto left = last.right() + Px(10);
			const auto textWidth = width() - left - Px(36);
			p.setFont(st::semiboldFont->f);
			p.setPen(theme.fg);
			p.drawText(
				QRect(left, r.y() + Px(6), textWidth, h / 2 - Px(4)),
				Qt::AlignLeft | Qt::AlignVCenter,
				st::semiboldFont->elided(layer.name, textWidth));
			p.setFont(st::normalFont->f);
			p.setPen(theme.sub);
			auto details = BlendName(layer.blend);
			if (layer.opacity < 1.) {
				details += u" · %1%"_q.arg(int(std::round(layer.opacity * 100)));
			}
			if (layer.alphaLocked) {
				details += u" · α"_q;
			}
			if (layer.text) {
				details += u" · text"_q;
			} else if (layer.shape) {
				details += u" · shape"_q;
			}
			if (layer.style.active()) {
				details += u" · fx"_q;
			}
			p.drawText(
				QRect(left, r.y() + h / 2, textWidth, h / 2 - Px(6)),
				Qt::AlignLeft | Qt::AlignVCenter,
				details);
			// Lock.
			const auto lock = QRectF(r.right() - Px(28), r.y() + (h - Px(18)) / 2., Px(16), Px(18));
			p.setPen(QPen(layer.locked ? theme.fg : Mix(theme.sub, theme.window, 0.5), 1.5));
			p.setBrush(Qt::NoBrush);
			p.drawRoundedRect(
				QRectF(lock.x(), lock.y() + lock.height() * 0.45, lock.width(), lock.height() * 0.55),
				2,
				2);
			p.drawArc(
				QRectF(lock.x() + 3, lock.y(), lock.width() - 6, lock.height() * 0.8),
				layer.locked ? 0 : 30 * 16,
				180 * 16);
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		const auto document = _document();
		if (!document || e->button() != Qt::LeftButton) {
			return;
		}
		const auto index = indexAt(e->pos());
		if (index < 0) {
			return;
		}
		const auto x = e->pos().x();
		if (x < Px(34)) {
			document->setLayerProperty(index, u"Show / hide layer"_q, [](Layer &l) {
				l.visible = !l.visible;
			});
		} else if (x > width() - Px(36)) {
			document->setLayerProperty(index, u"Lock layer"_q, [](Layer &l) {
				l.locked = !l.locked;
			});
		} else {
			document->setActive(index);
			const auto &layer = document->layers()[index];
			if (!layer.mask.isNull()) {
				const auto thumb = row() - Px(10);
				const auto maskLeft = Px(38) + thumb + Px(12);
				const auto onMask = (x >= maskLeft && x < maskLeft + thumb);
				const auto onChain = (x >= Px(38) + thumb && x < maskLeft);
				if (onChain) {
					document->setLayerProperty(index, u"Link mask"_q, [](Layer &l) {
						l.maskLinked = !l.maskLinked;
					});
				} else if (onMask && (e->modifiers() & Qt::ShiftModifier)) {
					document->setLayerProperty(index, u"Turn mask on / off"_q, [](Layer &l) {
						l.maskEnabled = !l.maskEnabled;
					});
				} else if (x < maskLeft + thumb) {
					document->setEditingMask(onMask);
				}
			}
		}
	}

	void mouseDoubleClickEvent(QMouseEvent *e) override {
		const auto document = _document();
		const auto index = indexAt(e->pos());
		if (!document || index < 0 || e->pos().x() < Px(34)) {
			return;
		}
		const auto h = row();
		const auto i = int(document->layers().size()) - 1 - index;
		const auto field = new QLineEdit(this);
		StyleLineEdit(field);
		field->setText(document->layers()[index].name);
		field->selectAll();
		field->setGeometry(Px(38) + h, i * h + Px(6), width() - Px(80) - h, h / 2);
		field->show();
		field->setFocus();
		const auto id = document->layers()[index].id;
		QObject::connect(field, &QLineEdit::editingFinished, [=] {
			const auto name = field->text().trimmed();
			field->deleteLater();
			if (const auto document = _document()) {
				const auto now = document->indexOf(id);
				if (now >= 0 && !name.isEmpty()
					&& name != document->layers()[now].name) {
					document->setLayerProperty(now, u"Rename layer"_q, [=](Layer &l) {
						l.name = name;
					});
				}
			}
		});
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

private:
	[[nodiscard]] int row() const {
		return Px(46);
	}

	[[nodiscard]] int indexAt(QPoint point) const {
		const auto document = _document();
		if (!document) {
			return -1;
		}
		const auto i = point.y() / row();
		const auto count = int(document->layers().size());
		return (i >= 0 && i < count) ? (count - 1 - i) : -1;
	}

	const Fn<Document*()> _document;
	base::flat_map<int, QImage> _thumbs;
	base::flat_map<int, QImage> _maskThumbs;
	int _over = -1;

};

LayersDock::LayersDock(QWidget *parent, Fn<Document*()> document)
: RpWidget(parent)
, _document(std::move(document)) {
	_blend = Ui::CreateChild<TextButton>(this, u"Normal"_q);
	_blend->setClickedCallback([=](QPoint) { showBlendMenu(); });
	_opacity = Ui::CreateChild<ValueSlider>(this, ValueSlider::Args{
		.label = u"Opacity"_q,
		.value = 1.,
		.min = 0.,
		.max = 1.,
		.suffix = u"%"_q,
		.display = 100.,
		.changed = [=](double value) {
			if (const auto document = _document()) {
				document->setLayerProperty(
					document->activeIndex(),
					u"Layer opacity"_q,
					[=](Layer &l) { l.opacity = value; });
			}
		},
	});
	_alphaLock = Ui::CreateChild<IconButton>(
		this,
		[](QPainter &p, QRectF r, QColor c) { PaintGlyph(p, r, c, u"alpha"_q); },
		u"Lock transparency: paint only over what is painted"_q,
		Px(30));
	_alphaLock->setClickedCallback([=] {
		if (const auto document = _document()) {
			document->setLayerProperty(
				document->activeIndex(),
				u"Lock transparency"_q,
				[](Layer &l) { l.alphaLocked = !l.alphaLocked; });
		}
	});
	_scroll = Ui::CreateChild<Ui::ScrollArea>(this, st::defaultScrollArea);
	_list = _scroll->setOwnedWidget(object_ptr<List>(_scroll, _document));
	const auto button = [&](QString kind, QString tip, Fn<void(Document*)> action) {
		const auto result = Ui::CreateChild<IconButton>(
			this,
			[=](QPainter &p, QRectF r, QColor c) { PaintGlyph(p, r, c, kind); },
			tip,
			Px(32));
		result->setClickedCallback([=] {
			if (const auto document = _document()) {
				action(document);
			}
		});
		_buttons.push_back(result);
	};
	button(u"add"_q, u"New layer (Ctrl+Shift+N)"_q, [](Document *d) {
		d->addLayer(QString());
	});
	button(u"copy"_q, u"Duplicate layer (Ctrl+J)"_q, [](Document *d) {
		d->duplicateLayer();
	});
	button(u"merge"_q, u"Merge down (Ctrl+E)"_q, [](Document *d) {
		d->mergeDown();
	});
	button(u"up"_q, u"Move up"_q, [](Document *d) { d->moveLayer(1); });
	button(u"down"_q, u"Move down"_q, [](Document *d) { d->moveLayer(-1); });
	button(u"mask"_q, u"Add a mask: from the selection, if there is one"_q, [](Document *d) {
		const auto layer = d->active();
		if (layer && layer->mask.isNull()) {
			d->addMask(!d->selection().isEmpty());
		} else if (layer) {
			d->setEditingMask(!d->editingMask());
		}
	});
	button(u"fx"_q, u"Live Layer Styles (Stroke, Shadow, Glow, Overlay)"_q, [=](Document *) {
		if (_openStyles) {
			_openStyles();
		}
	});
	button(u"delete"_q, u"Delete layer"_q, [](Document *d) {
		d->removeLayer();
	});
	ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());
	refresh();
}

void LayersDock::refresh() {
	const auto document = _document();
	const auto layer = document ? document->active() : nullptr;
	if (layer) {
		_blend->setText(BlendName(layer->blend));
		_opacity->setValue(layer->opacity);
		_alphaLock->setActive(layer->alphaLocked);
	}
	_list->refresh();
	layout();
}

void LayersDock::showBlendMenu() {
	_menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	for (auto i = 0; i != kBlendCount; ++i) {
		const auto blend = Blend(i);
		_menu->addAction(BlendName(blend), [=] {
			if (const auto document = _document()) {
				document->setLayerProperty(
					document->activeIndex(),
					u"Blend mode"_q,
					[=](Layer &l) { l.blend = blend; });
			}
		});
	}
	_menu->popup(_blend->mapToGlobal(QPoint(0, _blend->height())));
}

void LayersDock::layout() {
	const auto pad = Px(8);
	const auto w = width();
	_blend->moveToLeft(pad, pad);
	_alphaLock->moveToLeft(w - pad - _alphaLock->width(), pad);
	const auto sliderLeft = _blend->x() + _blend->width() + Px(6);
	_opacity->setGeometry(
		sliderLeft,
		pad + (_blend->height() - Px(26)) / 2,
		std::max(_alphaLock->x() - Px(6) - sliderLeft, Px(60)),
		Px(26));
	const auto bottom = height() - pad - Px(32);
	auto x = pad;
	for (const auto button : _buttons) {
		button->moveToLeft(x, bottom);
		x += button->width() + Px(2);
	}
	const auto top = pad + _blend->height() + Px(6);
	_scroll->setGeometry(0, top, w, std::max(bottom - Px(6) - top, 0));
	_list->resize(w, _list->height());
}

void LayersDock::resizeEvent(QResizeEvent *e) {
	layout();
}

void LayersDock::paintEvent(QPaintEvent *e) {
	QPainter(this).fillRect(e->rect(), CurrentTheme().window);
}

// --- Brushes -----------------------------------------------------------------

class BrushesDock::Grid final : public Ui::RpWidget {
public:
	Grid(QWidget *parent, not_null<ToolSettings*> settings, Fn<void()> changed)
	: RpWidget(parent)
	, _settings(settings)
	, _changed(std::move(changed)) {
		setMouseTracking(true);
		ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());
	}

	void refresh() {
		_brushes.clear();
		_brushes.push_back(std::nullopt);
		for (const auto &brush : EditorExt::BuiltinBrushes()) {
			_brushes.push_back(brush);
		}
		for (const auto &brush : EditorExt::UserBrushes()) {
			_brushes.push_back(brush);
		}
		_previews.clear();
		relayout();
		update();
	}

	void relayout() {
		const auto rows = (int(_brushes.size()) + 1) / 2;
		resize(width(), rows * tileHeight() + Px(8));
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto &theme = CurrentTheme();
		p.fillRect(rect(), theme.window);
		const auto activeId = _settings->brush ? _settings->brush->id : QString();
		for (auto i = 0; i != int(_brushes.size()); ++i) {
			const auto r = tile(i);
			if (!r.intersects(e->rect())) {
				continue;
			}
			const auto &brush = _brushes[i];
			const auto selected = brush
				? (brush->id == activeId)
				: !_settings->brush;
			p.setPen(selected ? QPen(theme.accent, 2) : QPen(theme.border, 1));
			p.setBrush(i == _over ? theme.hover : theme.panel);
			p.drawRoundedRect(QRectF(r).marginsRemoved({ 3, 3, 3, 3 }), Px(8), Px(8));
			const auto preview = r.marginsRemoved({ Px(8), Px(8), Px(8), Px(24) });
			auto &cached = _previews[i];
			if (cached.isNull()) {
				auto preset = brush.value_or([] {
					auto pen = EditorExt::BrushPreset();
					pen.hardness = 1.;
					pen.spacing = 0.04;
					return pen;
				}());
				cached = EditorExt::BrushPreview(
					preset,
					preview.size(),
					EditorExt::PreviewColorFor(preset),
					QColor(250, 250, 250));
			}
			auto clip = QPainterPath();
			clip.addRoundedRect(QRectF(preview), Px(5), Px(5));
			p.save();
			p.setClipPath(clip);
			p.drawImage(preview, cached);
			p.restore();
			p.setFont(st::normalFont->f);
			p.setPen(theme.fg);
			const auto name = brush ? brush->name : u"Round pen"_q;
			p.drawText(
				QRect(r.x() + Px(8), preview.bottom() + Px(2), r.width() - Px(16), Px(20)),
				Qt::AlignLeft | Qt::AlignVCenter,
				st::normalFont->elided(name, r.width() - Px(16)));
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		for (auto i = 0; i != int(_brushes.size()); ++i) {
			if (tile(i).contains(e->pos())) {
				_settings->brush = _brushes[i];
				if (_settings->tool != Tool::Brush) {
					_settings->tool = Tool::Brush;
				}
				update();
				if (_changed) {
					_changed();
				}
				return;
			}
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		auto over = -1;
		for (auto i = 0; i != int(_brushes.size()); ++i) {
			if (tile(i).contains(e->pos())) {
				over = i;
				break;
			}
		}
		if (_over != over) {
			_over = over;
			update();
		}
	}

	void leaveEventHook(QEvent *e) override {
		_over = -1;
		update();
	}

	void resizeEvent(QResizeEvent *e) override {
		if (e->oldSize().width() != width()) {
			_previews.clear();
		}
	}

private:
	[[nodiscard]] int tileHeight() const {
		return Px(84);
	}

	[[nodiscard]] QRect tile(int index) const {
		const auto w = (width() - Px(12)) / 2;
		return QRect(
			Px(6) + (index % 2) * w,
			Px(4) + (index / 2) * tileHeight(),
			w,
			tileHeight());
	}

	const not_null<ToolSettings*> _settings;
	const Fn<void()> _changed;
	std::vector<std::optional<EditorExt::BrushPreset>> _brushes;
	base::flat_map<int, QImage> _previews;
	int _over = -1;

};

BrushesDock::BrushesDock(
	QWidget *parent,
	not_null<ToolSettings*> settings,
	Fn<void()> changed)
: RpWidget(parent)
, _settings(settings) {
	_scroll = Ui::CreateChild<Ui::ScrollArea>(this, st::defaultScrollArea);
	_grid = _scroll->setOwnedWidget(object_ptr<Grid>(_scroll, settings, changed));
	refresh();
}

void BrushesDock::refresh() {
	_grid->refresh();
}

void BrushesDock::resizeEvent(QResizeEvent *e) {
	_scroll->setGeometry(rect());
	_grid->resize(width(), _grid->height());
	_grid->relayout();
}

// --- History -----------------------------------------------------------------

class HistoryDock::List final : public Ui::RpWidget {
public:
	List(QWidget *parent, Fn<Document*()> document)
	: RpWidget(parent)
	, _document(std::move(document)) {
		ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());
	}

	void refresh() {
		const auto document = _document();
		const auto count = document ? int(document->historyNames().size()) : 0;
		resize(width(), (count + 1) * Px(30));
		update();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto &theme = CurrentTheme();
		p.fillRect(rect(), theme.window);
		const auto document = _document();
		if (!document) {
			return;
		}
		auto names = document->historyNames();
		names.prepend(u"Opened"_q);
		const auto position = document->historyPosition();
		p.setFont(st::normalFont->f);
		for (auto i = 0; i != int(names.size()); ++i) {
			const auto r = QRect(0, i * Px(30), width(), Px(30));
			if (i == position) {
				p.setPen(Qt::NoPen);
				p.setBrush(Mix(theme.accent, theme.window, 0.72));
				p.drawRoundedRect(r.marginsRemoved({ 4, 1, 4, 1 }), Px(6), Px(6));
			}
			p.setPen((i > position) ? theme.sub : theme.fg);
			p.drawText(
				r.marginsRemoved({ Px(14), 0, Px(8), 0 }),
				Qt::AlignLeft | Qt::AlignVCenter,
				names[i]);
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (const auto document = _document()) {
			document->goToHistory(e->pos().y() / Px(30));
		}
	}

private:
	const Fn<Document*()> _document;

};

HistoryDock::HistoryDock(QWidget *parent, Fn<Document*()> document)
: RpWidget(parent)
, _document(std::move(document)) {
	_scroll = Ui::CreateChild<Ui::ScrollArea>(this, st::defaultScrollArea);
	_list = _scroll->setOwnedWidget(object_ptr<List>(_scroll, _document));
	refresh();
}

void HistoryDock::refresh() {
	_list->refresh();
}

void HistoryDock::resizeEvent(QResizeEvent *e) {
	_scroll->setGeometry(rect());
	_list->resize(width(), _list->height());
}

// --- Options -----------------------------------------------------------------

OptionsBar::OptionsBar(
	QWidget *parent,
	not_null<ToolSettings*> settings,
	Fn<void()> changed)
: RpWidget(parent)
, _settings(settings)
, _changed(std::move(changed)) {
	ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());
	rebuild();
}

void OptionsBar::addSlider(ValueSlider *slider) {
	slider->resize(Px(170), Px(26));
}

void OptionsBar::rebuild() {
	_controls.clear();
	_size = nullptr;
	auto &s = *_settings;
	const auto changed = _changed;
	const auto slider = [&](ValueSlider::Args args) {
		auto widget = base::make_unique_q<ValueSlider>(this, std::move(args));
		const auto raw = widget.get();
		addSlider(raw);
		_controls.push_back(std::move(widget));
		return raw;
	};
	const auto button = [&](QString text, bool active, Fn<void()> click, bool accent = false) {
		auto widget = base::make_unique_q<TextButton>(this, text, accent);
		widget->setActive(active);
		widget->setClickedCallback([=](QPoint) {
			// The panel is rebuilt by the change: not inside the click of
			// one of its own buttons.
			crl::on_main(this, [=] {
				click();
				if (changed) {
					changed();
				}
				rebuild();
			});
		});
		_controls.push_back(std::move(widget));
	};
	const auto hint = [&](QString text) {
		_controls.push_back(base::make_unique_q<Hint>(this, text));
	};
	const auto stroke = [&] {
		using Stabilizer = EditorExt::StrokeSettings::Stabilizer;
		using Symmetry = EditorExt::StrokeSettings::Symmetry;
		auto &st = EditorExt::CurrentStroke();
		const auto stabilizer = st.stabilizer;
		button((stabilizer == Stabilizer::Off)
			? u"Stabilizer: off"_q
			: (stabilizer == Stabilizer::Smooth)
			? u"Stabilizer: smooth"_q
			: u"Stabilizer: rope"_q, stabilizer != Stabilizer::Off, [] {
			auto &st = EditorExt::CurrentStroke();
			st.stabilizer = (st.stabilizer == Stabilizer::Off)
				? Stabilizer::Smooth
				: (st.stabilizer == Stabilizer::Smooth)
				? Stabilizer::Rope
				: Stabilizer::Off;
			EditorExt::SaveToolSettings();
		});
		if (stabilizer != Stabilizer::Off) {
			slider({
				.label = u"Strength"_q,
				.value = double(st.strength),
				.min = 0.,
				.max = 100.,
				.changed = [](double value) {
					EditorExt::CurrentStroke().strength = int(value);
					EditorExt::SaveToolSettings();
				},
			});
		}
		const auto names = std::array<QString, 6>{
			u"Symmetry: off"_q,
			u"Symmetry: ⇆"_q,
			u"Symmetry: ⇅"_q,
			u"Symmetry: 4 ways"_q,
			u"Symmetry: radial"_q,
			u"Symmetry: kaleidoscope"_q,
		};
		button(names[int(st.symmetry)], st.symmetry != Symmetry::Off, [] {
			auto &st = EditorExt::CurrentStroke();
			st.symmetry = Symmetry((int(st.symmetry) + 1) % 6);
			EditorExt::SaveToolSettings();
			EditorExt::NotifyStrokeChanged();
		});
		if (st.symmetry == Symmetry::Radial || st.symmetry == Symmetry::Kaleido) {
			slider({
				.label = u"Copies"_q,
				.value = double(st.rays),
				.min = 2.,
				.max = 24.,
				.changed = [=](double value) {
					EditorExt::CurrentStroke().rays = int(value);
					EditorExt::SaveToolSettings();
					EditorExt::NotifyStrokeChanged();
				},
			});
		}
	};
	switch (s.tool) {
	case Tool::Brush:
		_size = slider({
			.label = u"Size"_q,
			.value = s.brushSize,
			.min = 1.,
			.max = 1000.,
			.suffix = u" px"_q,
			.logarithmic = true,
			.changed = [=](double v) { _settings->brushSize = v; },
		});
		slider({
			.label = u"Opacity"_q,
			.value = s.brushOpacity,
			.min = 0.01,
			.max = 1.,
			.suffix = u"%"_q,
			.display = 100.,
			.changed = [=](double v) { _settings->brushOpacity = v; },
		});
		stroke();
		break;
	case Tool::Eraser:
		_size = slider({
			.label = u"Size"_q,
			.value = s.eraserSize,
			.min = 1.,
			.max = 1000.,
			.suffix = u" px"_q,
			.logarithmic = true,
			.changed = [=](double v) { _settings->eraserSize = v; },
		});
		slider({
			.label = u"Strength"_q,
			.value = s.eraserOpacity,
			.min = 0.01,
			.max = 1.,
			.suffix = u"%"_q,
			.display = 100.,
			.changed = [=](double v) { _settings->eraserOpacity = v; },
		});
		stroke();
		break;
	case Tool::CloneStamp:
		_size = slider({
			.label = u"Size"_q,
			.value = s.cloneSize,
			.min = 1.,
			.max = 500.,
			.suffix = u" px"_q,
			.logarithmic = true,
			.changed = [=](double v) { _settings->cloneSize = v; },
		});
		slider({
			.label = u"Opacity"_q,
			.value = s.cloneOpacity,
			.min = 0.05,
			.max = 1.,
			.suffix = u"%"_q,
			.display = 100.,
			.changed = [=](double v) { _settings->cloneOpacity = v; },
		});
		slider({
			.label = u"Hardness"_q,
			.value = s.cloneHardness,
			.min = 0.,
			.max = 1.,
			.suffix = u"%"_q,
			.display = 100.,
			.changed = [=](double v) { _settings->cloneHardness = v; },
		});
		button(u"All layers"_q, s.cloneAllLayers, [=] {
			_settings->cloneAllLayers = !_settings->cloneAllLayers;
		});
		hint(u"Alt+click sets source"_q);
		break;
	case Tool::DodgeBurn: {
		_size = slider({
			.label = u"Size"_q,
			.value = s.dodgeSize,
			.min = 1.,
			.max = 500.,
			.suffix = u" px"_q,
			.logarithmic = true,
			.changed = [=](double v) { _settings->dodgeSize = v; },
		});
		slider({
			.label = u"Exposure"_q,
			.value = s.dodgeExposure,
			.min = 0.05,
			.max = 1.,
			.suffix = u"%"_q,
			.display = 100.,
			.changed = [=](double v) { _settings->dodgeExposure = v; },
		});
		button(u"Dodge"_q, !s.burnMode, [=] { _settings->burnMode = false; });
		button(u"Burn"_q, s.burnMode, [=] { _settings->burnMode = true; });
		using Range = ToolSettings::ToneRange;
		button(u"Shadows"_q, s.dodgeRange == Range::Shadows, [=] {
			_settings->dodgeRange = Range::Shadows;
		});
		button(u"Midtones"_q, s.dodgeRange == Range::Midtones, [=] {
			_settings->dodgeRange = Range::Midtones;
		});
		button(u"Highlights"_q, s.dodgeRange == Range::Highlights, [=] {
			_settings->dodgeRange = Range::Highlights;
		});
	} break;
	case Tool::Fill:
		slider({
			.label = u"Tolerance"_q,
			.value = double(s.fillTolerance),
			.min = 0.,
			.max = 255.,
			.suffix = u"%"_q,
			.display = 100. / 255.,
			.changed = [=](double v) { _settings->fillTolerance = int(v); },
		});
		slider({
			.label = u"Grow"_q,
			.value = double(s.fillGrow),
			.min = 0.,
			.max = 8.,
			.suffix = u" px"_q,
			.changed = [=](double v) { _settings->fillGrow = int(v); },
		});
		button(u"All layers"_q, s.fillAllLayers, [=] {
			_settings->fillAllLayers = true;
		});
		button(u"This layer"_q, !s.fillAllLayers, [=] {
			_settings->fillAllLayers = false;
		});
		break;
	case Tool::Gradient:
		button(u"Linear"_q, !s.gradientRadial, [=] {
			_settings->gradientRadial = false;
		});
		button(u"Radial"_q, s.gradientRadial, [=] {
			_settings->gradientRadial = true;
		});
		button(u"To transparent"_q, s.gradientToTransparent, [=] {
			_settings->gradientToTransparent = true;
		});
		button(u"To the second color"_q, !s.gradientToTransparent, [=] {
			_settings->gradientToTransparent = false;
		});
		hint(u"Drag across the picture"_q);
		break;
	case Tool::Line:
	case Tool::Rectangle:
	case Tool::Ellipse: {
		using Kind = ShapeSpec::Kind;
		const auto kindBtn = [&](QString label, Kind kind) {
			button(label, s.shapeKind == kind, [=] {
				_settings->shapeKind = kind;
				if (_styleChanged) {
					_styleChanged();
				}
			});
		};
		kindBtn(u"Rect"_q, Kind::Rectangle);
		kindBtn(u"Round"_q, Kind::RoundedRect);
		kindBtn(u"Ellipse"_q, Kind::Ellipse);
		kindBtn(u"Poly"_q, Kind::Polygon);
		kindBtn(u"Star"_q, Kind::Star);
		kindBtn(u"Arrow"_q, Kind::Arrow);
		kindBtn(u"Line"_q, Kind::Line);
		auto *widthSlider = slider({
			.label = u"Width"_q,
			.value = s.shapeWidth,
			.min = 1.,
			.max = 200.,
			.suffix = u" px"_q,
			.logarithmic = true,
			.changed = [=](double v) {
				_settings->shapeWidth = v;
				if (_styleChanged) {
					_styleChanged();
				}
			},
		});
		widthSlider->resize(Px(120), Px(26));
		if (s.shapeKind == Kind::RoundedRect) {
			auto *radSlider = slider({
				.label = u"Radius"_q,
				.value = s.shapeCornerRadius,
				.min = 0.,
				.max = 120.,
				.suffix = u" px"_q,
				.changed = [=](double v) {
					_settings->shapeCornerRadius = v;
					if (_styleChanged) {
						_styleChanged();
					}
				},
			});
			radSlider->resize(Px(120), Px(26));
		} else if (s.shapeKind == Kind::Polygon || s.shapeKind == Kind::Star) {
			auto *sidesSlider = slider({
				.label = (s.shapeKind == Kind::Star) ? u"Points"_q : u"Sides"_q,
				.value = double(s.shapeSides),
				.min = 3.,
				.max = 12.,
				.changed = [=](double v) {
					_settings->shapeSides = std::clamp(int(std::lround(v)), 3, 24);
					if (_styleChanged) {
						_styleChanged();
					}
				},
			});
			sidesSlider->resize(Px(110), Px(26));
		}
		if (s.shapeKind != Kind::Line) {
			button(u"Outline"_q, !s.shapeFill, [=] { _settings->shapeFill = false; });
			button(u"Filled"_q, s.shapeFill, [=] { _settings->shapeFill = true; });
		}
		button(u"Editable"_q, s.shapeLayers, [=] {
			_settings->shapeLayers = !_settings->shapeLayers;
		});
	} break;
	case Tool::SelectRect:
	case Tool::SelectEllipse:
	case Tool::SelectLasso: {
		using Mode = ToolSettings::SelectMode;
		button(u"New"_q, s.selectMode == Mode::Replace, [=] {
			_settings->selectMode = Mode::Replace;
		});
		button(u"Add"_q, s.selectMode == Mode::Add, [=] {
			_settings->selectMode = Mode::Add;
		});
		button(u"Subtract"_q, s.selectMode == Mode::Subtract, [=] {
			_settings->selectMode = Mode::Subtract;
		});
		hint(u"Shift adds, Alt subtracts, a click deselects"_q);
	} break;
	case Tool::Wand: {
		slider({
			.label = u"Tolerance"_q,
			.value = double(s.wandTolerance),
			.min = 0.,
			.max = 255.,
			.suffix = u"%"_q,
			.display = 100. / 255.,
			.changed = [=](double v) { _settings->wandTolerance = int(v); },
		});
		button(u"Contiguous"_q, s.wandContiguous, [=] {
			_settings->wandContiguous = !_settings->wandContiguous;
		});
		button(u"All layers"_q, s.wandAllLayers, [=] {
			_settings->wandAllLayers = !_settings->wandAllLayers;
		});
		button(u"Smooth edges"_q, s.wandSmooth, [=] {
			_settings->wandSmooth = !_settings->wandSmooth;
		});
		using Mode = ToolSettings::SelectMode;
		button(u"New"_q, s.selectMode == Mode::Replace, [=] {
			_settings->selectMode = Mode::Replace;
		});
		button(u"Add"_q, s.selectMode == Mode::Add, [=] {
			_settings->selectMode = Mode::Add;
		});
		button(u"Subtract"_q, s.selectMode == Mode::Subtract, [=] {
			_settings->selectMode = Mode::Subtract;
		});
	} break;
	case Tool::Transform: {
		const auto action = [=](TransformAction what) {
			return [=] {
				if (_transformAction) {
					_transformAction(what);
				}
			};
		};
		button(u"Apply"_q, false, action(TransformAction::Apply), true);
		button(u"Cancel"_q, false, action(TransformAction::Cancel));
		button(u"Reset"_q, false, action(TransformAction::Reset));
		button(u"⇆ Flip"_q, false, action(TransformAction::FlipHorizontal));
		button(u"⇅ Flip"_q, false, action(TransformAction::FlipVertical));
		button(u"⟲ 90°"_q, false, action(TransformAction::RotateLeft));
		button(u"⟳ 90°"_q, false, action(TransformAction::RotateRight));
		hint(u"Shift: proportions · Alt: from the center · Ctrl+corner: perspective"_q);
	} break;
	case Tool::Crop: {
		using A = ToolSettings::CropAspect;
		const auto ratioBtn = [&](QString label, A aspect) {
			button(label, s.cropAspect == aspect, [=] {
				_settings->cropAspect = aspect;
				if (_cropAction) {
					_cropAction(CropAction::AspectChanged);
				}
			});
		};
		ratioBtn(u"Free"_q, A::Free);
		ratioBtn(u"1:1"_q, A::Square1x1);
		ratioBtn(u"4:5"_q, A::Portrait4x5);
		ratioBtn(u"16:9"_q, A::Wide16x9);
		ratioBtn(u"9:16"_q, A::Story9x16);
		ratioBtn(u"512×512"_q, A::Sticker512);
		button(u"✓ Apply (Enter)"_q, false, [=] {
			if (_cropAction) {
				_cropAction(CropAction::Apply);
			}
		}, true);
		button(u"Cancel (Esc)"_q, false, [=] {
			if (_cropAction) {
				_cropAction(CropAction::Cancel);
			}
		});
		button(u"Reset"_q, false, [=] {
			if (_cropAction) {
				_cropAction(CropAction::Reset);
			}
		});
	} break;
	case Tool::Move:
		hint(u"Drag the layer, or what is selected"_q);
		break;
	case Tool::Text:
		slider({
			.label = u"Size"_q,
			.value = s.textSize,
			.min = 6.,
			.max = 600.,
			.suffix = u" px"_q,
			.logarithmic = true,
			.changed = [=](double v) {
				_settings->textSize = v;
				if (_styleChanged) {
					_styleChanged();
				}
			},
		});
		button(u"Bold"_q, s.textBold, [=] { _settings->textBold = !_settings->textBold; });
		button(u"Italic"_q, s.textItalic, [=] {
			_settings->textItalic = !_settings->textItalic;
		});
		button(u"Left"_q, s.textAlign == 0, [=] { _settings->textAlign = 0; });
		button(u"Center"_q, s.textAlign == 1, [=] { _settings->textAlign = 1; });
		button(u"Right"_q, s.textAlign == 2, [=] { _settings->textAlign = 2; });
		hint(u"Click to type, click a text to edit it"_q);
		break;
	case Tool::Picker:
		hint(u"Click to take a color; with the brush hold Alt"_q);
		break;
	case Tool::Hand:
		hint(u"Drag to move; hold Space with any tool"_q);
		break;
	case Tool::Zoom:
		hint(u"Click to zoom in, Alt+click out, drag to zoom"_q);
		break;
	}
	for (const auto &control : _controls) {
		control->show();
	}
	layout();
	update();
}

void OptionsBar::syncSize() {
	if (!_size) {
		return;
	}
	switch (_settings->tool) {
	case Tool::Eraser: _size->setValue(_settings->eraserSize); break;
	case Tool::CloneStamp: _size->setValue(_settings->cloneSize); break;
	case Tool::DodgeBurn: _size->setValue(_settings->dodgeSize); break;
	default: _size->setValue(_settings->brushSize); break;
	}
}

void OptionsBar::layout() {
	auto x = Px(12);
	for (const auto &control : _controls) {
		control->move(x, (height() - control->height()) / 2);
		x += control->width() + Px(8);
	}
}

void OptionsBar::resizeEvent(QResizeEvent *e) {
	layout();
}

void OptionsBar::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto &theme = CurrentTheme();
	p.fillRect(rect(), theme.window);
	p.fillRect(0, height() - 1, width(), 1, theme.border);
}

// --- Toolbox -----------------------------------------------------------------

Toolbox::Toolbox(
	QWidget *parent,
	not_null<ToolSettings*> settings,
	Fn<void(Tool)> chosen,
	Fn<void(bool)> colorClicked,
	Fn<void()> swap)
: RpWidget(parent)
, _settings(settings)
, _colorClicked(std::move(colorClicked))
, _swap(std::move(swap)) {
	for (const auto tool : {
			Tool::Brush, Tool::Eraser, Tool::CloneStamp, Tool::DodgeBurn,
			Tool::Fill, Tool::Gradient, Tool::Picker,
			Tool::Move, Tool::Transform, Tool::Crop,
			Tool::SelectRect, Tool::SelectEllipse, Tool::SelectLasso, Tool::Wand,
			Tool::Line, Tool::Rectangle, Tool::Ellipse, Tool::Text,
			Tool::Hand, Tool::Zoom }) {
		const auto button = Ui::CreateChild<IconButton>(
			this,
			[=](QPainter &p, QRectF r, QColor c) { PaintToolIcon(p, r, tool, c); },
			ToolName(tool),
			Px(32));
		button->setClickedCallback([=] { chosen(tool); });
		_buttons.emplace_back(tool, button);
	}
	ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());
	refresh();
}

void Toolbox::refresh() {
	for (const auto &[tool, button] : _buttons) {
		button->setActive(tool == _settings->tool);
	}
	update();
}

void Toolbox::resizeEvent(QResizeEvent *e) {
	// Compact 2-column PhotoCraft toolbox; swatches stay anchored below.
	const auto twoCols = width() >= Px(60);
	const auto cols = twoCols ? 2 : 1;
	const auto pad = Px(4);
	const auto gap = Px(2);
	const auto room = height() - Px(86) - Px(16) - Px(24);
	const auto rowsEst = (int(_buttons.size()) + cols - 1) / cols + 3;
	const auto maxW = (width() - pad * 2 - gap * (cols - 1)) / cols;
	const auto size = std::clamp(
		std::min(maxW, room / std::max(rowsEst, 1)),
		Px(24),
		Px(34));
	for (const auto &[tool, button] : _buttons) {
		button->resize(size, size);
	}
	const auto totalW = size * cols + gap * (cols - 1);
	const auto startX = (width() - totalW) / 2;
	auto y = Px(8);
	auto col = 0;
	auto group = 0;
	const auto groups = std::array<Tool, 3>{ Tool::Move, Tool::Line, Tool::Hand };
	for (const auto &[tool, button] : _buttons) {
		if (group < 3 && tool == groups[group]) {
			if (col > 0) {
				y += size + gap;
				col = 0;
			}
			y += Px(8);
			++group;
		}
		button->moveToLeft(startX + col * (size + gap), y);
		if (++col >= cols) {
			col = 0;
			y += size + gap;
		}
	}
	const auto swatch = Px(26);
	const auto top = height() - Px(64);
	_primaryRect = QRect((width() - swatch) / 2 - Px(5), top, swatch, swatch);
	_secondaryRect = _primaryRect.translated(Px(11), Px(11));
	_swapRect = QRect(_primaryRect.right() + Px(2), top - Px(4), Px(14), Px(14));
}

void Toolbox::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto &theme = CurrentTheme();
	p.fillRect(rect(), theme.window);
	p.fillRect(width() - 1, 0, 1, height(), theme.border);
	p.setPen(QPen(theme.border, 1));
	p.setBrush(_settings->secondary);
	p.drawRoundedRect(_secondaryRect, Px(5), Px(5));
	p.setPen(QPen(theme.fg, 1.5));
	p.setBrush(_settings->primary);
	p.drawRoundedRect(_primaryRect, Px(5), Px(5));
	// The swap arrows.
	p.setPen(QPen(theme.sub, 1.3));
	p.setBrush(Qt::NoBrush);
	const auto r = QRectF(_swapRect);
	p.drawArc(r.adjusted(0, 0, -2, -2), 0, 90 * 16);
	p.drawLine(QPointF(r.right() - 2, r.center().y()), QPointF(r.right() - 4, r.center().y() - 2));
}

void Toolbox::mousePressEvent(QMouseEvent *e) {
	if (_swapRect.adjusted(-3, -3, 3, 3).contains(e->pos())) {
		_swap();
	} else if (_primaryRect.contains(e->pos())) {
		_colorClicked(false);
	} else if (_secondaryRect.contains(e->pos())) {
		_swap();
	}
}

} // namespace Xogram::Studio
