// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/studio/studio_timeline.h"

#include "ui/painter.h"
#include "xogram/studio/studio_document.h"
#include "xogram/studio/studio_widgets.h"
#include "styles/style_basic.h"

#include <QtGui/QWheelEvent>

namespace Xogram::Studio {
namespace {

void PaintPlay(QPainter &p, QRectF r, QColor color, bool playing) {
	auto hq = PainterHighQualityEnabler(p);
	const auto s = r.width() / 24.;
	const auto at = [&](double x, double y) {
		return QPointF(r.x() + x * s, r.y() + y * s);
	};
	p.setPen(Qt::NoPen);
	p.setBrush(color);
	if (playing) {
		p.drawRoundedRect(QRectF(at(7, 6), at(10.5, 18)), s, s);
		p.drawRoundedRect(QRectF(at(13.5, 6), at(17, 18)), s, s);
	} else {
		p.drawPolygon(QPolygonF{ at(8, 5.5), at(18.5, 12), at(8, 18.5) });
	}
}

void PaintFrameIcon(QPainter &p, QRectF r, QColor color, bool copy) {
	auto hq = PainterHighQualityEnabler(p);
	const auto s = r.width() / 24.;
	const auto at = [&](double x, double y) {
		return QPointF(r.x() + x * s, r.y() + y * s);
	};
	auto pen = QPen(color, 1.7 * s);
	pen.setCapStyle(Qt::RoundCap);
	p.setPen(pen);
	p.setBrush(Qt::NoBrush);
	if (copy) {
		p.drawRoundedRect(QRectF(at(8, 8), at(19, 19)), 2 * s, 2 * s);
		p.drawPolyline(QPolygonF{ at(5, 15), at(5, 5), at(15, 5) });
	} else {
		p.drawRoundedRect(QRectF(at(5, 5), at(19, 19)), 2 * s, 2 * s);
		p.drawLine(at(12, 9), at(12, 15));
		p.drawLine(at(9, 12), at(15, 12));
	}
}

} // namespace

Timeline::Timeline(
	QWidget *parent,
	Fn<Document*()> document,
	Fn<void()> exportRequest)
: RpWidget(parent)
, _document(std::move(document))
, _timer([=] { next(); }) {
	_play = Ui::CreateChild<IconButton>(
		this,
		[=](QPainter &p, QRectF r, QColor c) {
			PaintPlay(p, r, c, _timer.isActive());
		},
		u"Play / stop (Enter)"_q,
		Px(32));
	_play->setClickedCallback([=] { togglePlay(); });
	_add = Ui::CreateChild<IconButton>(
		this,
		[](QPainter &p, QRectF r, QColor c) { PaintFrameIcon(p, r, c, false); },
		u"New frame after this one"_q,
		Px(32));
	_add->setClickedCallback([=] {
		stop();
		if (const auto document = _document()) {
			document->addLayer(QString());
		}
	});
	_copy = Ui::CreateChild<IconButton>(
		this,
		[](QPainter &p, QRectF r, QColor c) { PaintFrameIcon(p, r, c, true); },
		u"Copy this frame"_q,
		Px(32));
	_copy->setClickedCallback([=] {
		stop();
		if (const auto document = _document()) {
			document->duplicateLayer();
		}
	});
	_fps = Ui::CreateChild<ValueSlider>(this, ValueSlider::Args{
		.label = u"Speed"_q,
		.value = 12.,
		.min = 1.,
		.max = 30.,
		.suffix = u" fps"_q,
		.changed = [=](double value) {
			change([=](Animation &a) { a.fps = int(std::round(value)); });
			if (_timer.isActive()) {
				_timer.callEach(1000 / std::max(int(std::round(value)), 1));
			}
		},
	});
	_onion = Ui::CreateChild<TextButton>(this, u"Onion skin"_q);
	_onion->setClickedCallback([=](QPoint) {
		change([](Animation &a) { a.onion = !a.onion; });
	});
	_background = Ui::CreateChild<TextButton>(this, u"Background layer"_q);
	_background->setClickedCallback([=](QPoint) {
		change([](Animation &a) { a.background = !a.background; });
	});
	_export = Ui::CreateChild<TextButton>(this, u"Export…"_q, true);
	_export->setClickedCallback([=](QPoint) {
		stop();
		exportRequest();
	});
	ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());
	refresh();
}

void Timeline::change(Fn<void(Animation&)> change) {
	if (const auto document = _document()) {
		auto value = document->animation();
		change(value);
		document->setAnimation(value);
	}
}

void Timeline::refresh() {
	const auto document = _document();
	if (document) {
		const auto &a = document->animation();
		_onion->setActive(a.onion);
		_background->setActive(a.background);
		if (int(std::round(_fps->value())) != a.fps) {
			_fps->setValue(a.fps);
		}
	}
	layout();
	update();
}

void Timeline::stop() {
	if (_timer.isActive()) {
		_timer.cancel();
		if (const auto document = _document()) {
			document->setShownFrame(std::nullopt);
		}
		_play->update();
	}
}

void Timeline::togglePlay() {
	const auto document = _document();
	if (_timer.isActive() || !document) {
		stop();
		return;
	}
	if (document->frames().size() < 2) {
		return;
	}
	document->setShownFrame(document->activeIndex());
	_timer.callEach(1000 / std::max(document->animation().fps, 1));
	_play->update();
}

void Timeline::next() {
	const auto document = _document();
	if (!document) {
		stop();
		return;
	}
	const auto frames = document->frames();
	if (frames.empty()) {
		stop();
		return;
	}
	const auto shown = document->shownFrame().value_or(frames.front());
	const auto i = ranges::find(frames, shown);
	const auto at = (i == end(frames)) ? 0 : int(i - begin(frames)) + 1;
	document->setShownFrame(frames[at % int(frames.size())]);
	update();
}

int Timeline::stripTop() const {
	return Px(44);
}

QRect Timeline::cell(int position) const {
	const auto size = height() - stripTop() - Px(8);
	return QRect(
		Px(12) + position * (size + Px(8)) - _scroll,
		stripTop(),
		size,
		size);
}

void Timeline::layout() {
	auto x = Px(8);
	const auto y = (stripTop() - Px(32)) / 2;
	for (const auto button : { _play, _add, _copy }) {
		button->moveToLeft(x, y);
		x += button->width() + Px(2);
	}
	x += Px(8);
	_fps->resize(Px(150), _fps->height());
	_fps->moveToLeft(x, (stripTop() - _fps->height()) / 2);
	x += _fps->width() + Px(8);
	for (const auto button : { _onion, _background }) {
		button->resize(button->naturalWidth(), button->height());
		button->moveToLeft(x, (stripTop() - button->height()) / 2);
		x += button->width() + Px(6);
	}
	_export->resize(_export->naturalWidth(), _export->height());
	_export->moveToLeft(
		width() - _export->width() - Px(10),
		(stripTop() - _export->height()) / 2);
}

void Timeline::resizeEvent(QResizeEvent *e) {
	layout();
}

void Timeline::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto &theme = CurrentTheme();
	p.fillRect(rect(), theme.window);
	p.fillRect(0, 0, width(), 1, theme.border);
	const auto document = _document();
	if (!document) {
		return;
	}
	const auto frames = document->frames();
	const auto background = (frames.empty() || frames.front() == 0)
		? std::optional<int>()
		: std::optional<int>(0);
	const auto current = document->shownFrame().value_or(document->activeIndex());
	p.setFont(st::normalFont->f);
	for (auto i = 0; i != int(frames.size()); ++i) {
		const auto r = cell(i);
		if (!r.intersects(e->rect())) {
			continue;
		}
		const auto index = frames[i];
		const auto &layer = document->layers()[index];
		auto &cached = _thumbs[layer.id];
		const auto key = layer.image.cacheKey();
		const auto backgroundKey = background
			? document->layers()[*background].image.cacheKey()
			: 0;
		if (cached.image.isNull()
			|| cached.key != key
			|| cached.backgroundKey != backgroundKey) {
			cached.key = key;
			cached.backgroundKey = backgroundKey;
			const auto size = r.size() * devicePixelRatioF();
			auto &thumb = cached.image;
			thumb = QImage(size, QImage::Format_ARGB32_Premultiplied);
			thumb.fill(Qt::white);
			auto q = QPainter(&thumb);
			const auto put = [&](int layerIndex) {
				const auto image = document->thumbnail(layerIndex, size);
				q.drawImage(
					(size.width() - image.width()) / 2,
					(size.height() - image.height()) / 2,
					image);
			};
			if (background) {
				put(*background);
			}
			put(index);
		}
		p.drawImage(r, cached.image);
		const auto active = (index == current);
		p.setBrush(Qt::NoBrush);
		p.setPen(active ? QPen(theme.accent, 2.5) : QPen(theme.border, 1.));
		p.drawRoundedRect(
			active ? QRectF(r).adjusted(-1, -1, 1, 1) : QRectF(r),
			Px(4),
			Px(4));
		const auto label = QString::number(i + 1);
		const auto badge = QRectF(
			r.x() + Px(3),
			r.y() + Px(3),
			st::normalFont->width(label) + Px(8),
			st::normalFont->height + Px(2));
		p.setPen(Qt::NoPen);
		p.setBrush(active ? theme.accent : QColor(0, 0, 0, 120));
		p.drawRoundedRect(badge, Px(4), Px(4));
		p.setPen(active ? theme.accentFg : QColor(255, 255, 255));
		p.drawText(badge, Qt::AlignCenter, label);
	}
}

void Timeline::mousePressEvent(QMouseEvent *e) {
	const auto document = _document();
	if (!document || e->button() != Qt::LeftButton) {
		return;
	}
	const auto frames = document->frames();
	for (auto i = 0; i != int(frames.size()); ++i) {
		if (cell(i).contains(e->pos())) {
			stop();
			document->setActive(frames[i]);
			update();
			return;
		}
	}
}

void Timeline::wheelEvent(QWheelEvent *e) {
	const auto document = _document();
	if (!document) {
		return;
	}
	const auto count = int(document->frames().size());
	const auto full = count ? (cell(count - 1).right() + _scroll + Px(12)) : 0;
	const auto delta = e->angleDelta().y() ? e->angleDelta().y() : e->angleDelta().x();
	_scroll = std::clamp(_scroll - delta, 0, std::max(full - width(), 0));
	update();
}

} // namespace Xogram::Studio
