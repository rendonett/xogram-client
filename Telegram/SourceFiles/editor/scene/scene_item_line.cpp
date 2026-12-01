/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "editor/scene/scene_item_line.h"

#include <QGraphicsScene>
#include <QtGui/QPainter>

namespace Editor {

ItemLine::ItemLine(QPixmap &&pixmap)
: _pixmap(std::move(pixmap))
, _rect(
	QPointF(),
	_pixmap.size() / ((_pixmap.devicePixelRatio() > 0.)
		? _pixmap.devicePixelRatio()
		: float64(style::DevicePixelRatio()))) {
}

QRectF ItemLine::boundingRect() const {
	return _rect;
}

void ItemLine::paint(
		QPainter *p,
		const QStyleOptionGraphicsItem *,
		QWidget *) {
	if (_composition != QPainter::CompositionMode_SourceOver) {
		p->save();
		p->setCompositionMode(_composition);
		p->drawPixmap(0, 0, _pixmap);
		p->restore();
		return;
	}
	p->drawPixmap(0, 0, _pixmap);
}

QPainter::CompositionMode ItemLine::compositionMode() const {
	return _composition;
}

void ItemLine::setCompositionMode(QPainter::CompositionMode mode) {
	_composition = mode;
	update();
}

const QPixmap &ItemLine::pixmap() const {
	return _pixmap;
}

void ItemLine::setPixmap(QPixmap pixmap) {
	_pixmap = std::move(pixmap);
	update();
}

bool ItemLine::applyEraser(const QPixmap &mask, const QPointF &maskPos) {
	if (mask.isNull()) {
		return false;
	}
	const auto maskSize = mask.size() / float64(mask.devicePixelRatio());
	// xogram: strokes may be moved / scaled / rotated by the select tool
	// and live in layers, so map the mask from the scene.
	const auto toLocal = sceneTransform().inverted();
	const auto localRect = toLocal.mapRect(QRectF(maskPos, maskSize));
	if (!localRect.intersects(_rect)) {
		return false;
	}
	auto image = _pixmap.toImage().convertToFormat(
		QImage::Format_ARGB32_Premultiplied);
	auto p = QPainter(&image);
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	p.setCompositionMode(QPainter::CompositionMode_DestinationOut);
	p.setTransform(QTransform::fromTranslate(maskPos.x(), maskPos.y())
		* toLocal);
	p.drawPixmap(QPointF(), mask);
	p.end();
	_pixmap = QPixmap::fromImage(std::move(image));
	update();
	return true;
}

bool ItemLine::collidesWithItem(
		const QGraphicsItem *,
		Qt::ItemSelectionMode) const {
	return false;
}
bool ItemLine::collidesWithPath(
		const QPainterPath &,
		Qt::ItemSelectionMode) const {
	return false;
}

void ItemLine::save(SaveState state) {
	auto &saved = (state == SaveState::Keep) ? _keeped : _saved;
	saved = {
		.saved = true,
		.status = status(),
	};
}

void ItemLine::restore(SaveState state) {
	if (!hasState(state)) {
		return;
	}
	const auto &saved = (state == SaveState::Keep) ? _keeped : _saved;
	setStatus(saved.status);
}

bool ItemLine::hasState(SaveState state) const {
	const auto &saved = (state == SaveState::Keep) ? _keeped : _saved;
	return saved.saved;
}

} // namespace Editor
