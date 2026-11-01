// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/editor/erase_effect.h"

#include <QtGui/QPainter>
#include <QtWidgets/QGraphicsItem>

namespace Xogram::EditorExt {
namespace {

constexpr auto kScale = 2.; // mask pixels per item unit
constexpr auto kPadding = 64.; // room for a text item that grows

} // namespace

void EraseEffect::erase(
		not_null<QGraphicsItem*> item,
		const QPixmap &mask,
		QPointF scenePosition) {
	if (mask.isNull()) {
		return;
	}
	const auto local = item->boundingRect().adjusted(
		-kPadding,
		-kPadding,
		kPadding,
		kPadding);
	const auto needed = _state.rect.isNull()
		? local
		: _state.rect.united(local);
	if (needed != _state.rect) {
		auto grown = QImage(
			(needed.size() * kScale).toSize(),
			QImage::Format_ARGB32_Premultiplied);
		grown.fill(Qt::transparent);
		if (!_state.mask.isNull()) {
			auto p = QPainter(&grown);
			p.drawImage(
				(_state.rect.topLeft() - needed.topLeft()) * kScale,
				_state.mask);
		}
		_state = { std::move(grown), needed };
	}
	auto p = QPainter(&_state.mask);
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	p.scale(kScale, kScale);
	p.translate(-_state.rect.topLeft());
	p.setTransform(item->sceneTransform().inverted(), true);
	const auto size = mask.size() / mask.devicePixelRatio();
	p.drawPixmap(QRectF(scenePosition, size), mask, QRectF(mask.rect()));
	p.end();
	update();
}

EraseState EraseEffect::state() const {
	return _state;
}

void EraseEffect::setState(EraseState state) {
	_state = std::move(state);
	update();
}

void EraseEffect::draw(QPainter *painter) {
	if (_state.mask.isNull()) {
		drawSource(painter);
		return;
	}
	auto offset = QPoint();
	const auto pixmap = sourcePixmap(
		Qt::DeviceCoordinates,
		&offset,
		QGraphicsEffect::PadToEffectiveBoundingRect);
	if (pixmap.isNull()) {
		return;
	}
	const auto world = painter->worldTransform();
	auto image = pixmap.toImage().convertToFormat(
		QImage::Format_ARGB32_Premultiplied);
	{
		auto q = QPainter(&image);
		q.setRenderHint(QPainter::SmoothPixmapTransform);
		q.setCompositionMode(QPainter::CompositionMode_DestinationOut);
		q.setTransform(world * QTransform::fromTranslate(-offset.x(), -offset.y()));
		q.drawImage(_state.rect, _state.mask);
	}
	painter->save();
	painter->setWorldTransform(QTransform());
	painter->drawImage(offset, image);
	painter->restore();
}

not_null<EraseEffect*> EnsureEraseEffect(not_null<QGraphicsItem*> item) {
	if (const auto effect = dynamic_cast<EraseEffect*>(
			item->graphicsEffect())) {
		return effect;
	}
	const auto result = new EraseEffect();
	item->setGraphicsEffect(result); // the item owns it
	return result;
}

} // namespace Xogram::EditorExt
