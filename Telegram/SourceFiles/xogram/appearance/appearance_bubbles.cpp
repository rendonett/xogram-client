// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/appearance/appearance_bubbles.h"

#include "ui/chat/chat_style.h"
#include "xogram/appearance/appearance_background.h"

#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

#include <algorithm>
#include <cmath>

namespace Xogram::Appearance {
namespace {

[[nodiscard]] float64 CornerRadius(
		Ui::BubbleCornerRounding kind,
		float64 largeRadius) {
	switch (kind) {
	case Ui::BubbleCornerRounding::None: return 0.;
	case Ui::BubbleCornerRounding::Tail: return std::min(4., largeRadius * 0.35);
	case Ui::BubbleCornerRounding::Small: return std::max(4., largeRadius * 0.38);
	case Ui::BubbleCornerRounding::Large: return largeRadius;
	}
	return largeRadius;
}

[[nodiscard]] QPainterPath BuildBubblePath(
		const QRectF &r,
		const Ui::BubbleRounding &rounding,
		float64 maxRadius) {
	const auto limit = std::min(r.width() * 0.5, r.height() * 0.5);
	const auto tl = std::min(CornerRadius(rounding.topLeft, maxRadius), limit);
	const auto tr = std::min(CornerRadius(rounding.topRight, maxRadius), limit);
	const auto br = std::min(CornerRadius(rounding.bottomRight, maxRadius), limit);
	const auto bl = std::min(CornerRadius(rounding.bottomLeft, maxRadius), limit);

	auto path = QPainterPath();
	path.moveTo(r.left() + tl, r.top());
	path.lineTo(r.right() - tr, r.top());
	if (tr > 0.) {
		path.quadTo(r.topRight(), QPointF(r.right(), r.top() + tr));
	}
	path.lineTo(r.right(), r.bottom() - br);
	if (br > 0.) {
		path.quadTo(r.bottomRight(), QPointF(r.right() - br, r.bottom()));
	}
	path.lineTo(r.left() + bl, r.bottom());
	if (bl > 0.) {
		path.quadTo(r.bottomLeft(), QPointF(r.left(), r.bottom() - bl));
	}
	path.lineTo(r.left(), r.top() + tl);
	if (tl > 0.) {
		path.quadTo(r.topLeft(), QPointF(r.left() + tl, r.top()));
	}
	path.closeSubpath();
	return path;
}

[[nodiscard]] QColor WithAlphaF(QColor c, double a) {
	c.setAlphaF(std::clamp(a, 0.0, 1.0));
	return c;
}

[[nodiscard]] const BubbleStyle &ResolveStyle(bool outbg, bool isChannel) {
	const auto &b = Current().bubbles;
	if (b.unifyAll) {
		return b.incoming;
	}
	if (isChannel && !outbg) {
		return b.channel;
	}
	return outbg ? b.outgoing : b.incoming;
}

} // namespace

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
		const QRect &backdropSourceRect) {
	if (rect.isEmpty()) {
		return;
	}
	const auto rf = QRectF(rect);
	const auto radius = float64(std::clamp(style.radius, 0, 24));
	// Build ONE QPainterPath and reuse it for shadow, clip, and border!
	const auto path = BuildBubblePath(rf, rounding, radius);
	const auto opacityF = std::clamp(style.opacity / 100.0, 0.10, 1.0);
	const auto specF = std::clamp(style.specular / 100.0, 0.0, 1.0);
	const auto shadowF = std::clamp(style.shadow / 100.0, 0.0, 1.0);

	const auto primaryFill = style.useCustomColors ? style.fillColor1 : baseColor;
	const auto secondaryFill = style.useCustomColors
		? style.fillColor2
		: (outbg ? baseColor.darker(118) : baseColor.darker(112));
	const auto isDarkFill = ((0.299 * primaryFill.red()
		+ 0.587 * primaryFill.green()
		+ 0.114 * primaryFill.blue()) < 140.0);

	p.save();
	p.setRenderHint(QPainter::Antialiasing, true);

	// 1. Soft drop shadow / neon outer halo (reuses single path via translate!)
	if (shadowed && shadowF > 0.01) {
		if (style.mode == BubbleStyleMode::OutlineNeon) {
			const auto glowColor = style.useCustomColors
				? style.borderColor
				: accentColor;
			p.setBrush(Qt::NoBrush);
			for (auto pass = 2; pass >= 1; --pass) {
				auto haloPen = QPen(
					WithAlphaF(glowColor, shadowF * (0.18 / pass)),
					style.borderWidth + pass * 3.5);
				haloPen.setJoinStyle(Qt::RoundJoin);
				p.setPen(haloPen);
				p.drawPath(path);
			}
		} else {
			p.setPen(Qt::NoPen);
			p.translate(0.0, 2.0);
			p.setBrush(QColor(0, 0, 0, int(std::round(shadowF * 54.0))));
			p.drawPath(path);
			p.translate(0.0, -2.0);
		}
	}

	// 2. Clipped interior
	const auto isGlass = (style.mode == BubbleStyleMode::LiquidGlass
		|| style.mode == BubbleStyleMode::FrostedGlass);
	const auto hasBackdrop = (isGlass || style.mode == BubbleStyleMode::OutlineNeon)
		&& !glassBackdrop.isNull()
		&& !backdropSourceRect.isEmpty();

	if (hasBackdrop) {
		p.save();
		p.setClipPath(path, Qt::IntersectClip);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		p.drawPixmap(rf, glassBackdrop, QRectF(backdropSourceRect));
		p.restore();
	}

	// Fill interior directly using path (avoids expensive software clip for fills!)
	p.setPen(Qt::NoPen);
	if (style.mode == BubbleStyleMode::LiquidGlass) {
		auto grad = QLinearGradient(rf.topLeft(), rf.bottomLeft());
		const auto topAlpha = std::clamp(opacityF * (isDarkFill ? 0.62 : 0.72), 0.12, 0.92);
		const auto botAlpha = std::clamp(opacityF * (isDarkFill ? 0.78 : 0.84), 0.18, 0.96);
		grad.setColorAt(0.0, WithAlphaF(primaryFill, topAlpha));
		grad.setColorAt(1.0, WithAlphaF(secondaryFill, botAlpha));
		p.setBrush(grad);
		p.drawPath(path);

		// Liquid Glass signature top specular refraction gloss + bottom rim
		if (specF > 0.01) {
			auto gloss = QLinearGradient(rf.topLeft(), rf.bottomLeft());
			const auto peak = (isDarkFill ? 0.28 : 0.56) * specF;
			gloss.setColorAt(0.0, WithAlphaF(Qt::white, peak));
			gloss.setColorAt(0.22, WithAlphaF(Qt::white, peak * 0.30));
			gloss.setColorAt(0.50, QColor(255, 255, 255, 0));
			gloss.setColorAt(0.82, QColor(255, 255, 255, 0));
			gloss.setColorAt(1.0, WithAlphaF(Qt::white, peak * 0.28));
			p.setBrush(gloss);
			p.drawPath(path);
		}
	} else if (style.mode == BubbleStyleMode::FrostedGlass) {
		auto grad = QLinearGradient(rf.topLeft(), rf.bottomRight());
		grad.setColorAt(0.0, WithAlphaF(primaryFill, std::clamp(opacityF * 0.82, 0.2, 0.96)));
		grad.setColorAt(1.0, WithAlphaF(secondaryFill, std::clamp(opacityF * 0.88, 0.25, 0.98)));
		p.setBrush(grad);
		p.drawPath(path);
		if (specF > 0.01) {
			p.setBrush(WithAlphaF(Qt::white, (isDarkFill ? 0.07 : 0.22) * specF));
			p.drawPath(path);
		}
	} else if (style.mode == BubbleStyleMode::OutlineNeon) {
		auto grad = QLinearGradient(rf.topLeft(), rf.bottomRight());
		grad.setColorAt(0.0, WithAlphaF(primaryFill, opacityF * 0.78));
		grad.setColorAt(1.0, WithAlphaF(secondaryFill, opacityF * 0.88));
		p.setBrush(grad);
		p.drawPath(path);
	} else if (style.mode == BubbleStyleMode::GradientGlow) {
		auto grad = QLinearGradient(rf.topLeft(), rf.bottomRight());
		grad.setColorAt(0.0, WithAlphaF(primaryFill, opacityF));
		grad.setColorAt(1.0, WithAlphaF(secondaryFill, opacityF));
		p.setBrush(grad);
		p.drawPath(path);
		if (specF > 0.01) {
			auto shine = QLinearGradient(rf.topLeft(), rf.bottomLeft());
			shine.setColorAt(0.0, WithAlphaF(Qt::white, 0.20 * specF));
			shine.setColorAt(0.42, QColor(255, 255, 255, 0));
			shine.setColorAt(1.0, QColor(255, 255, 255, 0));
			p.setBrush(shine);
			p.drawPath(path);
		}
	} else {
		p.setBrush(WithAlphaF(primaryFill, opacityF));
		p.drawPath(path);
	}

	if (selected) {
		p.setBrush(WithAlphaF(accentColor, 0.30));
		p.drawPath(path);
	}

	// 3. Crisp Glass / Neon / Custom Border
	const auto borderW = float64(std::clamp(style.borderWidth, 0, 3));
	if (borderW > 0.0) {
		p.setBrush(Qt::NoBrush);
		if (style.mode == BubbleStyleMode::LiquidGlass
			|| style.mode == BubbleStyleMode::FrostedGlass) {
			auto edgeGrad = QLinearGradient(rf.topLeft(), rf.bottomRight());
			const auto baseBorder = style.useCustomColors
				? style.borderColor
				: WithAlphaF(Qt::white, isDarkFill ? 0.42 : 0.82);
			const auto hiAlpha = std::clamp(baseBorder.alphaF() * (0.65 + 0.55 * specF), 0.12, 0.95);
			edgeGrad.setColorAt(0.0, WithAlphaF(baseBorder, hiAlpha));
			edgeGrad.setColorAt(0.45, WithAlphaF(baseBorder, hiAlpha * 0.35));
			edgeGrad.setColorAt(1.0, WithAlphaF(baseBorder, hiAlpha * 0.65));
			p.setPen(QPen(QBrush(edgeGrad), borderW));
			p.drawPath(path);
		} else if (style.mode == BubbleStyleMode::OutlineNeon) {
			const auto neon = style.useCustomColors ? style.borderColor : accentColor;
			p.setPen(QPen(neon, borderW));
			p.drawPath(path);
		} else {
			const auto borderCol = style.useCustomColors
				? style.borderColor
				: WithAlphaF(Qt::white, isDarkFill ? 0.18 : 0.35);
			p.setPen(QPen(borderCol, borderW));
			p.drawPath(path);
		}
	}

	p.restore();
}

bool PaintBubble(QPainter &p, const Ui::SimpleBubble &args) {
	const auto &ctx = CurrentPaintContext();
	const auto &style = ResolveStyle(args.outbg, ctx.thread.isChannel);
	if (style.mode == BubbleStyleMode::Default) {
		return false;
	}

	const auto &msgStyle = args.st->messageStyle(args.outbg, args.selected);
	const auto baseColor = msgStyle.msgBg->c;
	const auto accentColor = args.st->windowBgActive()->c;

	auto backdrop = QPixmap();
	auto srcRect = QRect();
	const auto needsBackdrop = (style.mode == BubbleStyleMode::LiquidGlass
		|| style.mode == BubbleStyleMode::FrostedGlass
		|| style.mode == BubbleStyleMode::OutlineNeon);
	if (needsBackdrop && ctx.active && !ctx.viewportSize.isEmpty()) {
		backdrop = GlassBackdropFor(ctx.thread, ctx.viewportSize, style.glassBlur);
		if (!backdrop.isNull()) {
			const auto topLeftInWidget = p.worldTransform().map(QPointF(args.geometry.topLeft())).toPoint();
			const auto inViewport = QRect(
				topLeftInWidget + ctx.originInViewport,
				args.geometry.size());
			// Scale coordinates proportionally into the 1/4-res glass backdrop!
			const auto sx = double(backdrop.width()) / std::max(1, ctx.viewportSize.width());
			const auto sy = double(backdrop.height()) / std::max(1, ctx.viewportSize.height());
			const auto bx = std::clamp(int(std::floor(inViewport.x() * sx)), 0, std::max(0, backdrop.width() - 1));
			const auto by = std::clamp(int(std::floor(inViewport.y() * sy)), 0, std::max(0, backdrop.height() - 1));
			const auto bw = std::clamp(int(std::ceil(inViewport.width() * sx)), 1, std::max(1, backdrop.width() - bx));
			const auto bh = std::clamp(int(std::ceil(inViewport.height() * sy)), 1, std::max(1, backdrop.height() - by));
			srcRect = QRect(bx, by, bw, bh);
		}
	}

	PaintBubbleStyled(
		p,
		args.geometry,
		args.rounding,
		style,
		baseColor,
		accentColor,
		args.outbg,
		args.selected,
		args.shadowed,
		backdrop,
		srcRect);
	return true;
}

} // namespace Xogram::Appearance
