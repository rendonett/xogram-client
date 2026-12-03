// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/appearance/compose_fx_overlay.h"

#include "xogram/appearance/appearance_settings.h"
#include "styles/palette.h"

#include <QtCore/QDateTime>
#include <QtCore/QEvent>
#include <QtCore/QFileInfo>
#include <QtCore/QRandomGenerator>
#include <QtGui/QImage>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

#include <algorithm>
#include <cmath>

namespace Xogram::Appearance {
namespace {

constexpr auto kMaxParticles = 240;
constexpr auto kMaxWaves = 16;
constexpr auto kMaxBolts = 20;
constexpr auto kTwoPi = 6.28318530718f;

[[nodiscard]] float RandRange(float lo, float hi) {
	return lo + float(QRandomGenerator::global()->generateDouble()) * (hi - lo);
}

[[nodiscard]] QChar RandomMatrixGlyph() {
	static const QString kGlyphs = u"ｱｲｳｴｵｶｷｸｹｺｻｼｽｾｿﾀﾁﾂﾃﾄ0123456789ABCDEF"_q;
	return kGlyphs.at(QRandomGenerator::global()->bounded(kGlyphs.size()));
}

void DrawFourPointStar(QPainter &p, float r) {
	QPainterPath path;
	const auto inner = r * 0.28f;
	path.moveTo(0, -r);
	path.lineTo(inner, -inner);
	path.lineTo(r, 0);
	path.lineTo(inner, inner);
	path.lineTo(0, r);
	path.lineTo(-inner, inner);
	path.lineTo(-r, 0);
	path.lineTo(-inner, -inner);
	path.closeSubpath();
	p.drawPath(path);
}

void DrawSakuraPetal(QPainter &p, float r) {
	QPainterPath path;
	path.moveTo(0, -r);
	path.cubicTo(r * 0.85f, -r * 0.65f, r * 0.75f, r * 0.65f, 0, r);
	path.cubicTo(-r * 0.75f, r * 0.65f, -r * 0.85f, -r * 0.65f, 0, -r);
	path.closeSubpath();
	p.drawPath(path);
}

void DrawHeart(QPainter &p, float r) {
	QPainterPath path;
	path.moveTo(0, r * 0.85f);
	path.cubicTo(-r * 1.15f, r * 0.1f, -r * 0.95f, -r * 0.95f, 0, -r * 0.28f);
	path.cubicTo(r * 0.95f, -r * 0.95f, r * 1.15f, r * 0.1f, 0, r * 0.85f);
	path.closeSubpath();
	p.drawPath(path);
}

void DrawSnowflake(QPainter &p, float r) {
	for (int i = 0; i < 6; ++i) {
		const float ang = i * (kTwoPi / 6.f);
		const float cx = std::cos(ang);
		const float sy = std::sin(ang);
		p.drawLine(QPointF(0, 0), QPointF(cx * r, sy * r));
		const float mx = cx * r * 0.58f;
		const float my = sy * r * 0.58f;
		const float b = r * 0.30f;
		p.drawLine(QPointF(mx, my), QPointF(mx + std::cos(ang + 0.7f) * b, my + std::sin(ang + 0.7f) * b));
		p.drawLine(QPointF(mx, my), QPointF(mx + std::cos(ang - 0.7f) * b, my + std::sin(ang - 0.7f) * b));
	}
}

[[nodiscard]] QColor RandomConfettiColor() {
	static const QColor kColors[] = {
		QColor(0xff, 0x4d, 0x79),
		QColor(0x00, 0xe5, 0xff),
		QColor(0xff, 0xd4, 0x3b),
		QColor(0x69, 0xdb, 0x7c),
		QColor(0xb1, 0x97, 0xfc),
		QColor(0xff, 0x92, 0x2b),
	};
	return kColors[QRandomGenerator::global()->bounded(6)];
}

} // namespace

ComposeFxOverlay::ComposeFxOverlay(not_null<QWidget*> parent)
: RpWidget(parent) {
	setAttribute(Qt::WA_TransparentForMouseEvents, true);
	setAttribute(Qt::WA_NoSystemBackground, true);
	setAttribute(Qt::WA_TranslucentBackground, true);
	setFocusPolicy(Qt::NoFocus);
	hide();

	parent->installEventFilter(this);
	syncGeometry();

	_timer.setTimerType(Qt::PreciseTimer);
	_timer.setInterval(16); // ~60 FPS
	connect(&_timer, &QTimer::timeout, this, [=] { step(); });
}

ComposeFxOverlay::~ComposeFxOverlay() {
	if (auto *p = parentWidget()) {
		p->removeEventFilter(this);
	}
}

void ComposeFxOverlay::syncGeometry() {
	if (auto *p = parentWidget()) {
		if (geometry() != p->rect()) {
			setGeometry(p->rect());
		}
	}
}

bool ComposeFxOverlay::eventFilter(QObject *obj, QEvent *e) {
	if (obj == parentWidget()) {
		if (e->type() == QEvent::Resize || e->type() == QEvent::Show) {
			syncGeometry();
		} else if (e->type() == QEvent::MouseButtonPress) {
			const auto &fx = Current().composeFx;
			if (fx.enabled && fx.onClickRipple) {
				auto *me = static_cast<QMouseEvent*>(e);
				triggerClick(me->position());
			}
		}
	}
	return RpWidget::eventFilter(obj, e);
}

QColor ComposeFxOverlay::primaryAccent() const {
	const auto &s = Current();
	if (s.composeFx.useAccentColor) {
		if (s.palette.enabled && s.palette.accent.isValid()) {
			return s.palette.accent;
		}
		return st::windowActiveTextFg->c;
	}
	switch (s.composeFx.preset) {
	case ComposeFxPreset::Glitch: return QColor(0x00, 0xf0, 0xff);
	case ComposeFxPreset::AnimeSakura: return QColor(0xff, 0x8c, 0xc6);
	case ComposeFxPreset::Matrix: return QColor(0x30, 0xf2, 0x6b);
	case ComposeFxPreset::Ember: return QColor(0xff, 0x7b, 0x29);
	case ComposeFxPreset::LiquidGlass: return QColor(0x9a, 0xd8, 0xff);
	case ComposeFxPreset::Lightning: return QColor(0x63, 0xe6, 0xff);
	case ComposeFxPreset::PixelArcade: return QColor(0xff, 0xd4, 0x3b);
	case ComposeFxPreset::Galaxy: return QColor(0xb1, 0x80, 0xff);
	case ComposeFxPreset::Snowfall: return QColor(0xd0, 0xee, 0xff);
	case ComposeFxPreset::NeonHearts: return QColor(0xff, 0x4d, 0x8d);
	case ComposeFxPreset::Confetti: return QColor(0xff, 0xc8, 0x3b);
	case ComposeFxPreset::InkSplash: return QColor(0x88, 0xa8, 0xff);
	case ComposeFxPreset::CustomImage:
	case ComposeFxPreset::CyberNeon:
	case ComposeFxPreset::Off:
	default: return QColor(0x4f, 0xa8, 0xff);
	}
}

const QPixmap &ComposeFxOverlay::cachedSprite(uint8_t slot) {
	const auto &fx = Current().composeFx;
	const uint8_t idx = std::min<uint8_t>(slot, 2);
	QString path = (idx == 1 && !fx.customDeleteImage.isEmpty())
		? fx.customDeleteImage
		: (idx == 2 && !fx.customSendImage.isEmpty())
		? fx.customSendImage
		: fx.customTypeImage;
	const int sz = std::clamp(fx.customSpriteSize, 10, 72);
	if (_cachedPath[idx] == path && _cachedSize[idx] == sz) {
		return _cachedPix[idx];
	}
	_cachedPath[idx] = path;
	_cachedSize[idx] = sz;
	_cachedPix[idx] = QPixmap();
	if (!path.isEmpty() && QFileInfo::exists(path)) {
		QImage img(path);
		if (!img.isNull()) {
			const auto scaled = img.scaled(sz * 2, sz * 2, Qt::KeepAspectRatio, Qt::SmoothTransformation);
			_cachedPix[idx] = QPixmap::fromImage(scaled);
		}
	}
	return _cachedPix[idx];
}

void ComposeFxOverlay::spawnCustomSprites(
		const QPointF &origin,
		uint8_t slot,
		int count,
		bool upwardBurst) {
	const auto &fx = Current().composeFx;
	const auto spd = std::clamp(fx.speed / 100.f, 0.5f, 2.f);
	const float spread = float(std::clamp(fx.customSpread, 20, 280));
	const float grav = float(std::clamp(fx.customGravity, -220, 320));
	const float spinMax = float(std::clamp(fx.customSpin, 0, 420));
	const float sz = float(std::clamp(fx.customSpriteSize, 10, 72));
	const auto &pix = cachedSprite(slot);
	const auto accent = primaryAccent();

	for (int i = 0; i < count; ++i) {
		if (int(_particles.size()) >= kMaxParticles) {
			_particles.erase(_particles.begin());
		}
		const float vx = upwardBurst
			? RandRange(-spread * 1.15f, spread * 0.75f)
			: RandRange(-spread, spread);
		const float vy = upwardBurst
			? RandRange(-spread * 1.85f, -spread * 0.55f)
			: RandRange(-spread * 1.1f, spread * 0.35f);
		Particle pt;
		pt.kind = pix.isNull() ? Kind::StarSparkle : Kind::CustomSprite;
		pt.pos = origin + QPointF(RandRange(-8.f, 8.f), RandRange(-6.f, 6.f));
		pt.vel = QPointF(vx, vy) * spd;
		pt.gravity = grav;
		pt.drag = 0.96f;
		pt.size = pix.isNull() ? RandRange(4.f, 7.f) : (sz * RandRange(0.75f, 1.2f));
		pt.angle = RandRange(-30.f, 30.f);
		pt.spin = (spinMax > 1.f) ? RandRange(-spinMax, spinMax) : 0.f;
		pt.maxLife = (upwardBurst ? RandRange(0.55f, 1.0f) : RandRange(0.42f, 0.78f)) / std::sqrt(spd);
		pt.color = accent;
		pt.spriteSlot = slot;
		_particles.push_back(pt);
	}
}

void ComposeFxOverlay::spawnLightning(
		const QPointF &origin,
		float length,
		int branches,
		const QColor &col) {
	for (int b = 0; b < branches; ++b) {
		if (int(_bolts.size()) >= kMaxBolts) {
			_bolts.erase(_bolts.begin());
		}
		Bolt bolt;
		bolt.color = col;
		bolt.maxLife = RandRange(0.14f, 0.28f);
		bolt.width = RandRange(1.4f, 2.6f);
		const float baseAng = RandRange(-kTwoPi * 0.45f, -kTwoPi * 0.05f);
		const int segs = 5 + QRandomGenerator::global()->bounded(4);
		QPointF cur = origin;
		bolt.points.push_back(cur);
		for (int s = 1; s <= segs; ++s) {
			const float step = length / segs;
			const float ang = baseAng + RandRange(-0.55f, 0.55f);
			cur += QPointF(std::cos(ang) * step, std::sin(ang) * step);
			bolt.points.push_back(cur);
		}
		_bolts.push_back(std::move(bolt));
	}
}

void ComposeFxOverlay::ensureRunning() {
	syncGeometry();
	raise();
	if (isHidden()) {
		show();
	}
	if (!_timer.isActive()) {
		_clock.restart();
		_lastMs = 0;
		_timer.start();
	}
}

void ComposeFxOverlay::triggerType(const QPointF &posInParent) {
	const auto &fx = Current().composeFx;
	if (!fx.enabled || !fx.onType || fx.preset == ComposeFxPreset::Off) {
		return;
	}

	// Update Typing Combo HUD
	const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
	if (nowMs - _lastTypeMs < 1300) {
		_comboCount = std::min(_comboCount + 1, 999);
	} else {
		_comboCount = 1;
	}
	_lastTypeMs = nowMs;
	if (fx.comboHud && _comboCount >= 5) {
		_comboFade = 1.0f;
		_comboPos = posInParent + QPointF(16.0, -24.0);
	}

	const auto comboBoost = fx.comboHud ? std::min(1.55f, 1.0f + _comboCount * 0.015f) : 1.0f;
	const auto scale = std::clamp((fx.intensity / 100.f) * comboBoost, 0.2f, 1.5f);
	const auto spd = std::clamp(fx.speed / 100.f, 0.5f, 2.f);
	const auto accent = primaryAccent();

	auto push = [&](Particle pt) {
		if (int(_particles.size()) >= kMaxParticles) {
			_particles.erase(_particles.begin());
		}
		pt.vel *= spd;
		pt.maxLife /= std::sqrt(spd);
		_particles.push_back(pt);
	};

	const auto count = std::max(2, int(std::round(5.f * scale)));
	switch (fx.preset) {
	case ComposeFxPreset::CustomImage:
		spawnCustomSprites(posInParent, 0, std::clamp(fx.customParticleCount, 1, 14), false);
		break;

	case ComposeFxPreset::CyberNeon: {
		for (int i = 0; i < count; ++i) {
			const auto ang = RandRange(0.f, kTwoPi);
			const auto vel = RandRange(28.f, 78.f);
			push({
				.kind = Kind::Spark,
				.pos = posInParent + QPointF(RandRange(-3.f, 3.f), RandRange(-5.f, 5.f)),
				.vel = QPointF(std::cos(ang) * vel, std::sin(ang) * vel - 14.f),
				.gravity = 90.f,
				.drag = 0.94f,
				.size = RandRange(2.f, 3.8f),
				.maxLife = RandRange(0.24f, 0.44f),
				.color = (i % 2 == 0) ? accent : accent.lighter(145),
			});
		}
		if (int(_waves.size()) < kMaxWaves) {
			_waves.push_back({
				.center = posInParent,
				.radius = 2.f,
				.maxRadius = 18.f * (0.7f + 0.5f * scale),
				.maxLife = 0.24f / std::sqrt(spd),
				.width = 1.6f,
				.color = accent,
			});
		}
	} break;

	case ComposeFxPreset::Glitch: {
		const QColor cyan(0x00, 0xf2, 0xff);
		const QColor mag(0xff, 0x2a, 0x85);
		for (int i = 0; i < count; ++i) {
			push({
				.kind = Kind::GlitchBar,
				.pos = posInParent + QPointF(RandRange(-10.f, 10.f), RandRange(-9.f, 9.f)),
				.vel = QPointF(RandRange(-95.f, 95.f), RandRange(-18.f, 18.f)),
				.gravity = 0.f,
				.drag = 0.88f,
				.size = RandRange(6.f, 18.f),
				.aspect = RandRange(0.14f, 0.28f),
				.maxLife = RandRange(0.14f, 0.28f),
				.color = (i % 3 == 0) ? cyan : ((i % 3 == 1) ? mag : accent),
			});
		}
	} break;

	case ComposeFxPreset::AnimeSakura: {
		const QColor pink(0xff, 0x8e, 0xc7);
		const QColor blush(0xff, 0xd1, 0xe8);
		const QColor gold(0xff, 0xe9, 0x99);
		for (int i = 0; i < count; ++i) {
			const auto isStar = (i % 2 == 0);
			push({
				.kind = isStar ? Kind::StarSparkle : Kind::SakuraPetal,
				.pos = posInParent + QPointF(RandRange(-6.f, 6.f), RandRange(-6.f, 4.f)),
				.vel = QPointF(RandRange(-36.f, 36.f), RandRange(-60.f, -20.f)),
				.gravity = isStar ? 18.f : 42.f,
				.drag = 0.96f,
				.size = isStar ? RandRange(3.2f, 5.5f) : RandRange(4.0f, 6.8f),
				.angle = RandRange(0.f, 360.f),
				.spin = RandRange(-220.f, 220.f),
				.maxLife = RandRange(0.42f, 0.75f),
				.color = isStar ? (fx.useAccentColor ? accent.lighter(135) : gold) : ((i % 3 == 0) ? blush : pink),
			});
		}
	} break;

	case ComposeFxPreset::Matrix: {
		const auto col = fx.useAccentColor ? accent : QColor(0x2d, 0xf5, 0x6c);
		for (int i = 0; i < std::max(2, count - 1); ++i) {
			push({
				.kind = Kind::MatrixGlyph,
				.pos = posInParent + QPointF(RandRange(-8.f, 8.f), RandRange(-10.f, 2.f)),
				.vel = QPointF(RandRange(-8.f, 8.f), RandRange(24.f, 68.f)),
				.gravity = 22.f,
				.drag = 0.99f,
				.size = RandRange(9.f, 12.f),
				.maxLife = RandRange(0.36f, 0.65f),
				.color = (i == 0) ? col.lighter(150) : col,
				.glyph = RandomMatrixGlyph(),
			});
		}
	} break;

	case ComposeFxPreset::Ember: {
		const QColor fire1(0xff, 0x6a, 0x1a);
		const QColor fire2(0xff, 0xc8, 0x3b);
		for (int i = 0; i < count; ++i) {
			push({
				.kind = Kind::Ember,
				.pos = posInParent + QPointF(RandRange(-4.f, 4.f), RandRange(-3.f, 4.f)),
				.vel = QPointF(RandRange(-26.f, 26.f), RandRange(-78.f, -28.f)),
				.gravity = -18.f,
				.drag = 0.96f,
				.size = RandRange(2.2f, 4.2f),
				.maxLife = RandRange(0.32f, 0.60f),
				.color = (i % 2 == 0) ? fire1 : fire2,
			});
		}
	} break;

	case ComposeFxPreset::LiquidGlass: {
		for (int i = 0; i < std::max(2, count - 1); ++i) {
			push({
				.kind = Kind::GlassBubble,
				.pos = posInParent + QPointF(RandRange(-6.f, 6.f), RandRange(-4.f, 4.f)),
				.vel = QPointF(RandRange(-20.f, 20.f), RandRange(-50.f, -18.f)),
				.gravity = -12.f,
				.drag = 0.97f,
				.size = RandRange(3.2f, 6.4f),
				.maxLife = RandRange(0.40f, 0.68f),
				.color = accent.lighter(135),
			});
		}
	} break;

	case ComposeFxPreset::Lightning: {
		spawnLightning(posInParent, 28.f * scale, 2, accent);
		for (int i = 0; i < std::max(2, count - 1); ++i) {
			push({
				.kind = Kind::Spark,
				.pos = posInParent,
				.vel = QPointF(RandRange(-85.f, 85.f), RandRange(-85.f, 20.f)),
				.gravity = 110.f,
				.drag = 0.92f,
				.size = RandRange(1.8f, 3.0f),
				.maxLife = RandRange(0.18f, 0.34f),
				.color = (i % 2 == 0) ? QColor(255, 255, 255) : accent,
			});
		}
	} break;

	case ComposeFxPreset::PixelArcade: {
		static const QColor kPix[] = { QColor(0xff, 0xd4, 0x3b), QColor(0xff, 0x4d, 0x79), QColor(0x00, 0xe5, 0xff), QColor(0x69, 0xdb, 0x7c) };
		for (int i = 0; i < count; ++i) {
			push({
				.kind = Kind::PixelBlock,
				.pos = posInParent + QPointF(RandRange(-4.f, 4.f), RandRange(-4.f, 4.f)),
				.vel = QPointF(RandRange(-70.f, 70.f), RandRange(-95.f, -25.f)),
				.gravity = 210.f,
				.drag = 0.98f,
				.size = RandRange(4.f, 7.f),
				.maxLife = RandRange(0.32f, 0.58f),
				.color = fx.useAccentColor ? accent : kPix[i % 4],
			});
		}
	} break;

	case ComposeFxPreset::Galaxy: {
		const QColor neb1(0xa6, 0x6c, 0xff);
		const QColor neb2(0x4d, 0xd9, 0xff);
		for (int i = 0; i < count; ++i) {
			push({
				.kind = (i % 3 == 0) ? Kind::StarSparkle : Kind::Spark,
				.pos = posInParent + QPointF(RandRange(-8.f, 8.f), RandRange(-8.f, 4.f)),
				.vel = QPointF(RandRange(-32.f, 32.f), RandRange(-52.f, -12.f)),
				.gravity = -6.f,
				.drag = 0.97f,
				.size = (i % 3 == 0) ? RandRange(3.5f, 6.2f) : RandRange(1.8f, 3.6f),
				.angle = RandRange(0.f, 360.f),
				.spin = RandRange(-140.f, 140.f),
				.maxLife = RandRange(0.45f, 0.85f),
				.color = (i % 2 == 0) ? neb1 : neb2,
			});
		}
	} break;

	case ComposeFxPreset::Snowfall: {
		for (int i = 0; i < std::max(2, count - 1); ++i) {
			push({
				.kind = Kind::Snowflake,
				.pos = posInParent + QPointF(RandRange(-10.f, 10.f), RandRange(-12.f, 0.f)),
				.vel = QPointF(RandRange(-24.f, 24.f), RandRange(-25.f, 18.f)),
				.gravity = 38.f,
				.drag = 0.98f,
				.size = RandRange(4.5f, 7.5f),
				.angle = RandRange(0.f, 360.f),
				.spin = RandRange(-120.f, 120.f),
				.maxLife = RandRange(0.55f, 0.95f),
				.color = QColor(0xd6, 0xf2, 0xff),
			});
		}
	} break;

	case ComposeFxPreset::NeonHearts: {
		const QColor h1(0xff, 0x47, 0x85);
		const QColor h2(0xff, 0x8c, 0xb8);
		for (int i = 0; i < std::max(2, count - 1); ++i) {
			push({
				.kind = Kind::Heart,
				.pos = posInParent + QPointF(RandRange(-6.f, 6.f), RandRange(-6.f, 2.f)),
				.vel = QPointF(RandRange(-28.f, 28.f), RandRange(-68.f, -26.f)),
				.gravity = -12.f,
				.drag = 0.97f,
				.size = RandRange(4.2f, 7.0f),
				.angle = RandRange(-22.f, 22.f),
				.spin = RandRange(-45.f, 45.f),
				.maxLife = RandRange(0.45f, 0.78f),
				.color = (i % 2 == 0) ? h1 : h2,
			});
		}
	} break;

	case ComposeFxPreset::Confetti: {
		for (int i = 0; i < count; ++i) {
			push({
				.kind = Kind::Confetti,
				.pos = posInParent + QPointF(RandRange(-5.f, 5.f), RandRange(-5.f, 2.f)),
				.vel = QPointF(RandRange(-65.f, 65.f), RandRange(-105.f, -30.f)),
				.gravity = 180.f,
				.drag = 0.96f,
				.size = RandRange(5.f, 8.5f),
				.aspect = RandRange(0.35f, 0.6f),
				.angle = RandRange(0.f, 360.f),
				.spin = RandRange(-420.f, 420.f),
				.maxLife = RandRange(0.45f, 0.85f),
				.color = RandomConfettiColor(),
			});
		}
	} break;

	case ComposeFxPreset::InkSplash: {
		for (int i = 0; i < count; ++i) {
			const auto ang = RandRange(0.f, kTwoPi);
			const auto vel = RandRange(35.f, 105.f);
			push({
				.kind = Kind::InkDrop,
				.pos = posInParent,
				.vel = QPointF(std::cos(ang) * vel, std::sin(ang) * vel),
				.gravity = 95.f,
				.drag = 0.90f,
				.size = RandRange(2.4f, 6.2f),
				.maxLife = RandRange(0.28f, 0.56f),
				.color = (i % 3 == 0) ? accent : QColor(0x1b, 0x20, 0x2c),
			});
		}
	} break;

	case ComposeFxPreset::Off:
		return;
	}
	ensureRunning();
}

void ComposeFxOverlay::triggerDelete(const QPointF &posInParent) {
	const auto &fx = Current().composeFx;
	if (!fx.enabled || !fx.onDelete || fx.deleteStyle == DeleteFxStyle::Off) {
		return;
	}
	if (fx.deleteStyle == DeleteFxStyle::MatchPreset) {
		triggerType(posInParent);
		return;
	}
	if (fx.deleteStyle == DeleteFxStyle::CustomImage) {
		spawnCustomSprites(posInParent, 1, std::clamp(fx.customParticleCount, 1, 14), false);
		ensureRunning();
		return;
	}

	const auto scale = std::clamp(fx.intensity / 100.f, 0.2f, 1.f);
	const auto spd = std::clamp(fx.speed / 100.f, 0.5f, 2.f);
	const auto accent = primaryAccent();

	auto push = [&](Particle pt) {
		if (int(_particles.size()) >= kMaxParticles) {
			_particles.erase(_particles.begin());
		}
		pt.vel *= spd;
		pt.maxLife /= std::sqrt(spd);
		_particles.push_back(pt);
	};

	const auto count = std::max(3, int(std::round(6.f * scale)));
	switch (fx.deleteStyle) {
	case DeleteFxStyle::Shatter: {
		for (int i = 0; i < count; ++i) {
			push({
				.kind = Kind::Shard,
				.pos = posInParent + QPointF(RandRange(-5.f, 5.f), RandRange(-7.f, 5.f)),
				.vel = QPointF(RandRange(-55.f, 45.f), RandRange(-45.f, 10.f)),
				.gravity = 240.f,
				.drag = 0.97f,
				.size = RandRange(2.5f, 4.8f),
				.angle = RandRange(0.f, 360.f),
				.spin = RandRange(-420.f, 420.f),
				.maxLife = RandRange(0.28f, 0.50f),
				.color = (i % 2 == 0) ? accent : QColor(0xd8, 0xe4, 0xf5),
			});
		}
	} break;

	case DeleteFxStyle::GlitchTear: {
		const QColor red(0xff, 0x35, 0x62);
		const QColor cyan(0x00, 0xf2, 0xff);
		for (int i = 0; i < count; ++i) {
			push({
				.kind = Kind::GlitchBar,
				.pos = posInParent + QPointF(RandRange(-14.f, 8.f), RandRange(-8.f, 8.f)),
				.vel = QPointF(RandRange(-140.f, -35.f), RandRange(-10.f, 10.f)),
				.gravity = 0.f,
				.drag = 0.86f,
				.size = RandRange(10.f, 22.f),
				.aspect = RandRange(0.12f, 0.22f),
				.maxLife = RandRange(0.14f, 0.25f),
				.color = (i % 2 == 0) ? red : cyan,
			});
		}
	} break;

	case DeleteFxStyle::SmokePuff: {
		for (int i = 0; i < std::max(2, count - 1); ++i) {
			push({
				.kind = Kind::Smoke,
				.pos = posInParent + QPointF(RandRange(-4.f, 4.f), RandRange(-4.f, 4.f)),
				.vel = QPointF(RandRange(-18.f, 18.f), RandRange(-32.f, -8.f)),
				.gravity = -8.f,
				.drag = 0.95f,
				.size = RandRange(4.f, 8.f),
				.maxLife = RandRange(0.32f, 0.56f),
				.color = QColor(0xc8, 0xd6, 0xeb),
			});
		}
	} break;

	case DeleteFxStyle::Implode: {
		for (int i = 0; i < count + 2; ++i) {
			const float ang = RandRange(0.f, kTwoPi);
			const float dist = RandRange(22.f, 42.f);
			push({
				.kind = Kind::ImplodeDot,
				.pos = posInParent + QPointF(std::cos(ang) * dist, std::sin(ang) * dist),
				.target = posInParent,
				.size = RandRange(2.2f, 4.0f),
				.maxLife = RandRange(0.18f, 0.30f),
				.color = (i % 2 == 0) ? accent : QColor(0xff, 0x5c, 0x8a),
			});
		}
	} break;

	case DeleteFxStyle::MatchPreset:
	case DeleteFxStyle::CustomImage:
	case DeleteFxStyle::Off:
		return;
	}
	ensureRunning();
}

void ComposeFxOverlay::triggerSend(
		const QPointF &originInParent,
		const QRectF &barRectInParent) {
	const auto &fx = Current().composeFx;
	if (!fx.enabled || !fx.onSend || fx.preset == ComposeFxPreset::Off) {
		return;
	}
	const auto scale = std::clamp(fx.intensity / 100.f, 0.2f, 1.f);
	const auto spd = std::clamp(fx.speed / 100.f, 0.5f, 2.f);
	const auto accent = primaryAccent();

	auto push = [&](Particle pt) {
		if (int(_particles.size()) >= kMaxParticles) {
			_particles.erase(_particles.begin());
		}
		pt.vel *= spd;
		pt.maxLife /= std::sqrt(spd);
		_particles.push_back(pt);
	};

	const auto burstCount = std::max(12, int(std::round(28.f * scale)));

	if (int(_waves.size()) < kMaxWaves) {
		_waves.push_back({
			.center = originInParent,
			.radius = 6.f,
			.maxRadius = 120.f * (0.75f + 0.45f * scale),
			.maxLife = 0.44f / std::sqrt(spd),
			.width = 2.6f,
			.color = accent,
			.glitchScan = (fx.preset == ComposeFxPreset::Glitch),
			.scanRect = barRectInParent,
		});
	}

	if (fx.preset == ComposeFxPreset::CustomImage) {
		spawnCustomSprites(originInParent, 2, std::max(6, fx.customParticleCount * 3), true);
		ensureRunning();
		return;
	}

	if (fx.preset == ComposeFxPreset::Lightning) {
		spawnLightning(originInParent, 130.f * scale, 5, accent);
		spawnLightning(QPointF(barRectInParent.center().x(), barRectInParent.top()), 110.f * scale, 3, QColor(255, 255, 255));
	}

	for (int i = 0; i < burstCount; ++i) {
		const auto alongBar = (i % 2 == 0) && barRectInParent.width() > 20.0;
		const auto startPos = alongBar
			? QPointF(
				barRectInParent.left() + RandRange(0.12f, 0.96f) * barRectInParent.width(),
				barRectInParent.top() + RandRange(-4.f, 8.f))
			: originInParent + QPointF(RandRange(-14.f, 10.f), RandRange(-6.f, 6.f));

		switch (fx.preset) {
		case ComposeFxPreset::Glitch:
			push({
				.kind = Kind::GlitchBar,
				.pos = startPos,
				.vel = QPointF(RandRange(-160.f, 160.f), RandRange(-175.f, -35.f)),
				.drag = 0.90f,
				.size = RandRange(12.f, 38.f),
				.aspect = RandRange(0.08f, 0.22f),
				.maxLife = RandRange(0.22f, 0.44f),
				.color = (i % 3 == 0) ? QColor(0x00, 0xf2, 0xff) : ((i % 3 == 1) ? QColor(0xff, 0x2a, 0x85) : accent),
			});
			break;
		case ComposeFxPreset::AnimeSakura:
			push({
				.kind = (i % 3 == 0) ? Kind::StarSparkle : Kind::SakuraPetal,
				.pos = startPos,
				.vel = QPointF(RandRange(-110.f, 45.f), RandRange(-210.f, -70.f)),
				.gravity = (i % 3 == 0) ? 26.f : 65.f,
				.drag = 0.96f,
				.size = (i % 3 == 0) ? RandRange(4.2f, 8.0f) : RandRange(5.0f, 8.5f),
				.angle = RandRange(0.f, 360.f),
				.spin = RandRange(-260.f, 260.f),
				.maxLife = RandRange(0.55f, 0.95f),
				.color = (i % 3 == 0) ? QColor(0xff, 0xec, 0x99) : ((i % 2 == 0) ? QColor(0xff, 0x85, 0xc0) : QColor(0xff, 0xd6, 0xeb)),
			});
			break;
		case ComposeFxPreset::Matrix:
			push({
				.kind = Kind::MatrixGlyph,
				.pos = startPos,
				.vel = QPointF(RandRange(-14.f, 14.f), RandRange(-190.f, -65.f)),
				.gravity = 90.f,
				.drag = 0.97f,
				.size = RandRange(10.f, 14.f),
				.maxLife = RandRange(0.45f, 0.85f),
				.color = fx.useAccentColor ? accent : QColor(0x2d, 0xf5, 0x6c),
				.glyph = RandomMatrixGlyph(),
			});
			break;
		case ComposeFxPreset::Ember:
			push({
				.kind = Kind::Ember,
				.pos = startPos,
				.vel = QPointF(RandRange(-85.f, 35.f), RandRange(-220.f, -80.f)),
				.gravity = -18.f,
				.drag = 0.95f,
				.size = RandRange(2.8f, 5.5f),
				.maxLife = RandRange(0.44f, 0.82f),
				.color = (i % 2 == 0) ? QColor(0xff, 0x5c, 0x16) : QColor(0xff, 0xd1, 0x47),
			});
			break;
		case ComposeFxPreset::LiquidGlass:
			push({
				.kind = Kind::GlassBubble,
				.pos = startPos,
				.vel = QPointF(RandRange(-60.f, 30.f), RandRange(-175.f, -65.f)),
				.gravity = -22.f,
				.drag = 0.96f,
				.size = RandRange(4.0f, 9.5f),
				.maxLife = RandRange(0.50f, 0.92f),
				.color = accent.lighter(135),
			});
			break;
		case ComposeFxPreset::PixelArcade:
			push({
				.kind = Kind::PixelBlock,
				.pos = startPos,
				.vel = QPointF(RandRange(-115.f, 65.f), RandRange(-240.f, -80.f)),
				.gravity = 240.f,
				.drag = 0.97f,
				.size = RandRange(5.f, 9.f),
				.maxLife = RandRange(0.45f, 0.85f),
				.color = RandomConfettiColor(),
			});
			break;
		case ComposeFxPreset::Snowfall:
			push({
				.kind = Kind::Snowflake,
				.pos = startPos,
				.vel = QPointF(RandRange(-75.f, 45.f), RandRange(-160.f, -45.f)),
				.gravity = 55.f,
				.drag = 0.97f,
				.size = RandRange(5.f, 9.f),
				.angle = RandRange(0.f, 360.f),
				.spin = RandRange(-180.f, 180.f),
				.maxLife = RandRange(0.65f, 1.10f),
				.color = QColor(0xd6, 0xf2, 0xff),
			});
			break;
		case ComposeFxPreset::NeonHearts:
			push({
				.kind = Kind::Heart,
				.pos = startPos,
				.vel = QPointF(RandRange(-85.f, 40.f), RandRange(-200.f, -65.f)),
				.gravity = -16.f,
				.drag = 0.96f,
				.size = RandRange(5.f, 9.5f),
				.angle = RandRange(-25.f, 25.f),
				.spin = RandRange(-60.f, 60.f),
				.maxLife = RandRange(0.55f, 0.95f),
				.color = (i % 2 == 0) ? QColor(0xff, 0x47, 0x85) : QColor(0xff, 0x8c, 0xb8),
			});
			break;
		case ComposeFxPreset::Confetti:
			push({
				.kind = Kind::Confetti,
				.pos = startPos,
				.vel = QPointF(RandRange(-130.f, 80.f), RandRange(-260.f, -90.f)),
				.gravity = 210.f,
				.drag = 0.96f,
				.size = RandRange(6.f, 11.f),
				.aspect = RandRange(0.35f, 0.6f),
				.angle = RandRange(0.f, 360.f),
				.spin = RandRange(-480.f, 480.f),
				.maxLife = RandRange(0.60f, 1.10f),
				.color = RandomConfettiColor(),
			});
			break;
		case ComposeFxPreset::InkSplash:
			push({
				.kind = Kind::InkDrop,
				.pos = startPos,
				.vel = QPointF(RandRange(-120.f, 60.f), RandRange(-210.f, -55.f)),
				.gravity = 160.f,
				.drag = 0.93f,
				.size = RandRange(3.5f, 8.5f),
				.maxLife = RandRange(0.42f, 0.78f),
				.color = (i % 3 == 0) ? accent : QColor(0x1b, 0x20, 0x2c),
			});
			break;
		default:
			push({
				.kind = (i % 4 == 0) ? Kind::LaserTrail : ((i % 3 == 0 && fx.preset == ComposeFxPreset::Galaxy) ? Kind::StarSparkle : Kind::Spark),
				.pos = startPos,
				.vel = QPointF(RandRange(-95.f, 40.f), RandRange(-240.f, -80.f)),
				.gravity = (i % 4 == 0) ? 0.f : 120.f,
				.drag = 0.94f,
				.size = (i % 4 == 0) ? RandRange(14.f, 28.f) : RandRange(2.4f, 5.2f),
				.maxLife = RandRange(0.34f, 0.68f),
				.color = (i % 2 == 0) ? accent : accent.lighter(150),
			});
			break;
		}
	}
	ensureRunning();
}

void ComposeFxOverlay::triggerClick(const QPointF &posInParent) {
	const auto &fx = Current().composeFx;
	if (!fx.enabled || !fx.onClickRipple) {
		return;
	}
	const auto accent = primaryAccent();
	if (int(_waves.size()) < kMaxWaves) {
		_waves.push_back({
			.center = posInParent,
			.radius = 3.f,
			.maxRadius = 34.f,
			.maxLife = 0.30f,
			.width = 1.8f,
			.color = accent,
		});
	}
	if (fx.preset == ComposeFxPreset::CustomImage) {
		spawnCustomSprites(posInParent, 0, std::min(3, fx.customParticleCount), false);
	}
	ensureRunning();
}

void ComposeFxOverlay::step() {
	const auto nowMs = _clock.elapsed();
	const auto dt = std::clamp(float(nowMs - _lastMs) / 1000.f, 0.004f, 0.05f);
	_lastMs = nowMs;

	for (auto &pt : _particles) {
		pt.life += dt;
		if (pt.kind == Kind::ImplodeDot) {
			const float t = std::clamp(pt.life / pt.maxLife, 0.f, 1.f);
			pt.pos = pt.pos + (pt.target - pt.pos) * std::min(1.f, t * 0.38f + 0.12f);
		} else {
			pt.vel.setY(pt.vel.y() + pt.gravity * dt);
			pt.vel *= std::pow(pt.drag, dt * 60.f);
			pt.pos += pt.vel * dt;
			pt.angle += pt.spin * dt;
		}
	}
	_particles.erase(
		std::remove_if(_particles.begin(), _particles.end(), [](const Particle &p) {
			return p.life >= p.maxLife;
		}),
		_particles.end());

	for (auto &w : _waves) {
		w.life += dt;
		const auto t = std::clamp(w.life / w.maxLife, 0.f, 1.f);
		const auto ease = 1.f - (1.f - t) * (1.f - t);
		w.radius = 4.f + (w.maxRadius - 4.f) * ease;
	}
	_waves.erase(
		std::remove_if(_waves.begin(), _waves.end(), [](const Wave &w) {
			return w.life >= w.maxLife;
		}),
		_waves.end());

	for (auto &b : _bolts) {
		b.life += dt;
	}
	_bolts.erase(
		std::remove_if(_bolts.begin(), _bolts.end(), [](const Bolt &b) {
			return b.life >= b.maxLife;
		}),
		_bolts.end());

	if (_comboFade > 0.f) {
		if (QDateTime::currentMSecsSinceEpoch() - _lastTypeMs > 900) {
			_comboFade = std::max(0.f, _comboFade - dt * 1.4f);
		}
	}

	if (_particles.empty() && _waves.empty() && _bolts.empty() && _comboFade <= 0.01f) {
		_timer.stop();
		hide();
		return;
	}
	update();
}

void ComposeFxOverlay::paintEvent(QPaintEvent *) {
	if (_particles.empty() && _waves.empty() && _bolts.empty() && _comboFade <= 0.01f) {
		return;
	}
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);

	// 1. Shockwaves / glitch scanlines
	for (const auto &w : _waves) {
		const auto t = std::clamp(w.life / w.maxLife, 0.f, 1.f);
		const auto alpha = (1.f - t) * (1.f - t) * 0.72f;
		if (w.glitchScan && w.scanRect.width() > 10.0) {
			const auto y = w.scanRect.top() - t * 90.f;
			QColor c1(0x00, 0xf2, 0xff);
			c1.setAlphaF(alpha * 0.75f);
			QColor c2(0xff, 0x2a, 0x85);
			c2.setAlphaF(alpha * 0.65f);
			p.fillRect(QRectF(w.scanRect.left(), y, w.scanRect.width(), 2.2), c1);
			p.fillRect(QRectF(w.scanRect.left() + 5.0, y + 3.0, w.scanRect.width() - 5.0, 1.6), c2);
		} else {
			auto col = w.color;
			col.setAlphaF(alpha);
			p.setPen(QPen(col, std::max(0.8f, w.width * (1.f - 0.5f * t))));
			p.setBrush(Qt::NoBrush);
			p.drawEllipse(w.center, w.radius, w.radius);
		}
	}

	// 2. Electric Lightning Bolts
	for (const auto &b : _bolts) {
		if (b.points.size() < 2) continue;
		const auto t = std::clamp(b.life / b.maxLife, 0.f, 1.f);
		const auto alpha = 1.f - t;
		auto glow = b.color;
		glow.setAlphaF(alpha * 0.38f);
		p.setPen(QPen(glow, b.width * 3.0f, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.drawPolyline(b.points.data(), int(b.points.size()));
		QColor core(255, 255, 255);
		core.setAlphaF(alpha * 0.95f);
		p.setPen(QPen(core, std::max(1.0f, b.width * 0.75f), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.drawPolyline(b.points.data(), int(b.points.size()));
	}

	// 3. Particles
	QFont matrixFont(u"monospace"_q);
	matrixFont.setBold(true);

	for (const auto &pt : _particles) {
		const auto t = std::clamp(pt.life / pt.maxLife, 0.f, 1.f);
		const auto alpha = (t < 0.12f) ? (t / 0.12f) : (1.f - (t - 0.12f) / 0.88f);
		if (alpha <= 0.01f) continue;
		auto col = pt.color;
		col.setAlphaF(std::clamp(alpha, 0.f, 1.f));

		switch (pt.kind) {
		case Kind::CustomSprite: {
			const auto &pix = cachedSprite(pt.spriteSlot);
			if (!pix.isNull()) {
				const float pop = (t < 0.15f) ? (0.55f + 0.55f * (t / 0.15f)) : (1.10f - 0.45f * ((t - 0.15f) / 0.85f));
				const float s = pt.size * std::max(0.2f, pop);
				p.save();
				p.setOpacity(std::clamp(alpha, 0.f, 1.f));
				p.translate(pt.pos);
				p.rotate(pt.angle);
				p.drawPixmap(QRectF(-s * 0.5f, -s * 0.5f, s, s), pix, QRectF(pix.rect()));
				p.restore();
			}
		} break;

		case Kind::Spark:
		case Kind::Ember:
		case Kind::ImplodeDot: {
			const auto r = pt.size * (1.f - 0.45f * t);
			auto glow = col;
			glow.setAlphaF(col.alphaF() * 0.30f);
			p.setPen(Qt::NoPen);
			p.setBrush(glow);
			p.drawEllipse(pt.pos, r * 2.1f, r * 2.1f);
			p.setBrush(col);
			p.drawEllipse(pt.pos, r, r);
		} break;

		case Kind::LaserTrail: {
			const auto len = pt.size * (1.f - 0.35f * t);
			const auto mag = std::hypot(pt.vel.x(), pt.vel.y());
			const auto dir = (mag > 1.f) ? (pt.vel / mag) : QPointF(0.0, -1.0);
			p.setPen(QPen(col, 2.2f, Qt::SolidLine, Qt::RoundCap));
			p.drawLine(pt.pos, pt.pos - dir * len);
		} break;

		case Kind::GlitchBar: {
			const auto w = pt.size * (1.f - 0.25f * t);
			const auto h = std::max(1.5f, w * pt.aspect);
			p.setPen(Qt::NoPen);
			p.setBrush(col);
			p.drawRect(QRectF(pt.pos.x() - w * 0.5f, pt.pos.y() - h * 0.5f, w, h));
		} break;

		case Kind::SakuraPetal: {
			p.save();
			p.translate(pt.pos);
			p.rotate(pt.angle);
			p.setPen(Qt::NoPen);
			p.setBrush(col);
			DrawSakuraPetal(p, pt.size * (0.85f + 0.15f * (1.f - t)));
			p.restore();
		} break;

		case Kind::StarSparkle: {
			p.save();
			p.translate(pt.pos);
			p.rotate(pt.angle * 0.5f);
			p.setPen(Qt::NoPen);
			p.setBrush(col);
			DrawFourPointStar(p, pt.size * (1.f - 0.3f * t));
			p.restore();
		} break;

		case Kind::MatrixGlyph: {
			matrixFont.setPixelSize(int(std::round(pt.size)));
			p.setFont(matrixFont);
			p.setPen(col);
			p.drawText(pt.pos, QString(pt.glyph));
		} break;

		case Kind::GlassBubble: {
			const auto r = pt.size * (0.8f + 0.35f * t);
			auto fill = col;
			fill.setAlphaF(col.alphaF() * 0.22f);
			auto rim = QColor(255, 255, 255);
			rim.setAlphaF(col.alphaF() * 0.72f);
			p.setBrush(fill);
			p.setPen(QPen(rim, 1.1f));
			p.drawEllipse(pt.pos, r, r);
			p.setPen(Qt::NoPen);
			p.setBrush(rim);
			p.drawEllipse(pt.pos + QPointF(-r * 0.32f, -r * 0.32f), r * 0.24f, r * 0.24f);
		} break;

		case Kind::Shard:
		case Kind::Confetti: {
			p.save();
			p.translate(pt.pos);
			p.rotate(pt.angle);
			const auto w = pt.size * (1.f - 0.25f * t);
			const auto h = (pt.kind == Kind::Confetti) ? (w * pt.aspect) : (w * 0.75f);
			p.setPen(Qt::NoPen);
			p.setBrush(col);
			p.drawRect(QRectF(-w * 0.5f, -h * 0.5f, w, h));
			p.restore();
		} break;

		case Kind::PixelBlock: {
			const auto s = pt.size * (1.f - 0.3f * t);
			p.setPen(Qt::NoPen);
			p.setBrush(col);
			p.drawRect(QRectF(std::round(pt.pos.x() - s * 0.5f), std::round(pt.pos.y() - s * 0.5f), std::round(s), std::round(s)));
		} break;

		case Kind::Snowflake: {
			p.save();
			p.translate(pt.pos);
			p.rotate(pt.angle);
			p.setPen(QPen(col, 1.3f, Qt::SolidLine, Qt::RoundCap));
			DrawSnowflake(p, pt.size * (1.f - 0.2f * t));
			p.restore();
		} break;

		case Kind::Heart: {
			p.save();
			p.translate(pt.pos);
			p.rotate(pt.angle);
			p.setPen(Qt::NoPen);
			p.setBrush(col);
			DrawHeart(p, pt.size * (0.9f + 0.2f * (1.f - t)));
			p.restore();
		} break;

		case Kind::InkDrop: {
			const auto r = pt.size * (1.f - 0.35f * t);
			p.setPen(Qt::NoPen);
			p.setBrush(col);
			p.drawEllipse(pt.pos, r, r * 1.15f);
		} break;

		case Kind::Smoke: {
			const auto r = pt.size * (0.7f + 1.15f * t);
			auto soft = col;
			soft.setAlphaF(col.alphaF() * 0.35f);
			p.setPen(Qt::NoPen);
			p.setBrush(soft);
			p.drawEllipse(pt.pos, r, r);
		} break;
		}
	}

	// 4. Typing Combo HUD Badge (x12 COMBO!)
	if (_comboFade > 0.02f && _comboCount >= 5) {
		p.save();
		p.setOpacity(std::clamp(_comboFade, 0.f, 1.f));
		const auto badge = u"x%1 COMBO"_q.arg(_comboCount);
		auto cf = font();
		cf.setBold(true);
		cf.setPixelSize(std::min(18, 11 + _comboCount / 8));
		p.setFont(cf);
		const auto accent = primaryAccent();
		const auto hot = (_comboCount >= 25) ? QColor(0xff, 0x7b, 0x29) : (_comboCount >= 12 ? QColor(0xff, 0x4d, 0x94) : accent);
		const auto pos = QPointF(
			std::clamp(_comboPos.x(), 12.0, std::max(12.0, double(width()) - 110.0)),
			std::clamp(_comboPos.y(), 24.0, std::max(24.0, double(height()) - 16.0)));
		p.setPen(QColor(0, 0, 0, 170));
		p.drawText(pos + QPointF(1.0, 1.0), badge);
		p.setPen(hot);
		p.drawText(pos, badge);
		p.restore();
	}
}

} // namespace Xogram::Appearance
