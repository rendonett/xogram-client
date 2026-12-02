// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "ui/chat/message_bubble.h"
#include "xogram/appearance/appearance_settings.h"

#include <QtGui/QPixmap>

class QPainter;

namespace Xogram::Appearance {

// Hook called from Ui::PaintBubble. Returns true if custom style painted it.
[[nodiscard]] bool PaintBubble(QPainter &p, const Ui::SimpleBubble &args);

// Shared renderer used both by live chats and the interactive preview widget.
void PaintBubbleStyled(
	QPainter &p,
	const QRect &rect,
	const Ui::BubbleRounding &rounding,
	const BubbleStyle &style,
	const QColor &baseColor,
	const QColor &accentColor,
	bool outbg,
	bool selected,
	bool shadowed,
	const QPixmap &glassBackdrop,
	const QRect &backdropSourceRect);

} // namespace Xogram::Appearance
