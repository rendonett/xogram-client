// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtWidgets/QGraphicsEffect>

namespace Xogram::EditorExt {

// What the eraser removed from a movable item (text, sticker, shape),
// kept in the item's own coordinates so it moves and rotates with it
// and the item stays editable.
struct EraseState {
	QImage mask;
	QRectF rect;
};

class EraseEffect final : public QGraphicsEffect {
public:
	void erase(
		not_null<QGraphicsItem*> item,
		const QPixmap &mask,
		QPointF scenePosition);

	[[nodiscard]] EraseState state() const;
	void setState(EraseState state);

protected:
	void draw(QPainter *painter) override;

private:
	EraseState _state;

};

[[nodiscard]] not_null<EraseEffect*> EnsureEraseEffect(
	not_null<QGraphicsItem*> item);

} // namespace Xogram::EditorExt
