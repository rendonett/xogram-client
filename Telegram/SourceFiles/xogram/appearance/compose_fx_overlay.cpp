// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/appearance/compose_fx_overlay.h"

#include "xogram/appearance/appearance_settings.h"
#include "styles/palette.h"

#include <QtCore/QEvent>
#include <QtCore/QRandomGenerator>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

#include <algorithm>
#include <cmath>

namespace Xogram::Appearance {
namespace {

constexpr auto kMaxParticles = 180;
constexpr auto kMaxWaves = 12;
constexpr auto kTwoPi = 6.28318530718f;

[[nodiscard]] float RandRange(float lo, float hi) {
	return lo + float(QRandomGenerator::global()->generateDouble()) * (hi - lo);
}

[[nodiscard]] QChar RandomMatrixGlyph() {
	static const QString kGlyphs = u"ｱｲｳｴｵｶｷｸｹｺｻｼｽｾｿﾀﾁﾂﾃﾄ0123456789ABCDEF"_q;
	const auto idx = QRandomGenerator::global()->bounded(kGlyphs.size());
	return kGlyphs.at(idx);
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
	if (obj == parentWidget()
		&& (e->type() == QEvent::Resize || e->type() == QEvent::Show)) {
		syncGeometry();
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
	case ComposeFxPreset::CyberNeon:
	case ComposeFxPreset::Off:
	default: return QColor(0x4f, 0xa8, 0xff);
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

	const auto count = std::max(2, int(std::round(5.f * scale)));
	switch (fx.preset) {
	case ComposeFxPreset::CyberNeon: {
		for (int i = 0; i < count; ++i) {
			const auto ang = RandRange(0.f, kTwoPi);
			const auto vel = RandRange(28.f, 75.f);
			push({
				.kind = Kind::Spark,
				.pos = posInParent + QPointF(RandRange(-3.f, 3.f), RandRange(-5.f, 5.f)),
				.vel = QPointF(std::cos(ang) * vel, std::sin(ang) * vel - 14.f),
				.gravity = 90.f,
				.drag = 0.94f,
				.size = RandRange(2.f, 3.6f),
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
				.vel = QPointF(RandRange(-90.f, 90.f), RandRange(-18.f, 18.f)),
				.gravity = 0.f,
				.drag = 0.88f,
				.size = RandRange(6.f, 16.f),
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
				.vel = QPointF(RandRange(-36.f, 36.f), RandRange(-58.f, -20.f)),
				.gravity = isStar ? 18.f : 42.f,
				.drag = 0.96f,
				.size = isStar ? RandRange(3.2f, 5.5f) : RandRange(4.0f, 6.5f),
				.angle = RandRange(0.f, 360.f),
				.spin = RandRange(-220.f, 220.f),
				.maxLife = RandRange(0.42f, 0.72f),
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
				.vel = QPointF(RandRange(-26.f, 26.f), RandRange(-75.f, -28.f)),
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
				.vel = QPointF(RandRange(-20.f, 20.f), RandRange(-48.f, -18.f)),
				.gravity = -12.f,
				.drag = 0.97f,
				.size = RandRange(3.2f, 6.4f),
				.maxLife = RandRange(0.40f, 0.68f),
				.color = accent.lighter(135),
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

	case DeleteFxStyle::MatchPreset:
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

	const auto burstCount = std::max(10, int(std::round(26.f * scale)));

	// Primary shockwave from the send button
	if (int(_waves.size()) < kMaxWaves) {
		_waves.push_back({
			.center = originInParent,
			.radius = 6.f,
			.maxRadius = 115.f * (0.75f + 0.45f * scale),
			.maxLife = 0.44f / std::sqrt(spd),
			.width = 2.6f,
			.color = accent,
			.glitchScan = (fx.preset == ComposeFxPreset::Glitch),
			.scanRect = barRectInParent,
		});
	}

	switch (fx.preset) {
	case ComposeFxPreset::CyberNeon: {
		for (int i = 0; i < burstCount; ++i) {
			const auto alongBar = (i % 3 == 0) && barRectInParent.width() > 20.0;
			const auto startPos = alongBar
				? QPointF(
					barRectInParent.left() + RandRange(0.15f, 0.95f) * barRectInParent.width(),
					barRectInParent.top() + 4.f)
				: originInParent + QPointF(RandRange(-8.f, 8.f), RandRange(-6.f, 6.f));
			const auto isLaser = (i % 4 == 0);
			push({
				.kind = isLaser ? Kind::LaserTrail : Kind::Spark,
				.pos = startPos,
				.vel = QPointF(RandRange(-95.f, 40.f), RandRange(-240.f, -80.f)),
				.gravity = isLaser ? 0.f : 120.f,
				.drag = 0.94f,
				.size = isLaser ? RandRange(14.f, 28.f) : RandRange(2.4f, 4.8f),
				.maxLife = RandRange(0.34f, 0.62f),
				.color = (i % 2 == 0) ? accent : accent.lighter(150),
			});
		}
	} break;

	case ComposeFxPreset::Glitch: {
		const QColor cyan(0x00, 0xf2, 0xff);
		const QColor mag(0xff, 0x2a, 0x85);
		for (int i = 0; i < burstCount; ++i) {
			const auto x = barRectInParent.width() > 20.0
				? barRectInParent.left() + RandRange(0.05f, 0.98f) * barRectInParent.width()
				: originInParent.x() + RandRange(-80.f, 20.f);
			push({
				.kind = Kind::GlitchBar,
				.pos = QPointF(x, barRectInParent.top() + RandRange(-14.f, 12.f)),
				.vel = QPointF(RandRange(-160.f, 160.f), RandRange(-170.f, -35.f)),
				.gravity = 0.f,
				.drag = 0.90f,
				.size = RandRange(12.f, 38.f),
				.aspect = RandRange(0.08f, 0.22f),
				.maxLife = RandRange(0.22f, 0.44f),
				.color = (i % 3 == 0) ? cyan : ((i % 3 == 1) ? mag : accent),
			});
		}
	} break;

	case ComposeFxPreset::AnimeSakura: {
		const QColor pink(0xff, 0x85, 0xc0);
		const QColor blush(0xff, 0xd6, 0xeb);
		const QColor gold(0xff, 0xec, 0x99);
		for (int i = 0; i < burstCount; ++i) {
			const auto isStar = (i % 3 == 0);
			const auto x = (i % 2 == 0 && barRectInParent.width() > 20.0)
				? barRectInParent.left() + RandRange(0.2f, 0.98f) * barRectInParent.width()
				: originInParent.x() + RandRange(-22.f, 12.f);
			push({
				.kind = isStar ? Kind::StarSparkle : Kind::SakuraPetal,
				.pos = QPointF(x, barRectInParent.top() + RandRange(-6.f, 10.f)),
				.vel = QPointF(RandRange(-110.f, 45.f), RandRange(-210.f, -70.f)),
				.gravity = isStar ? 26.f : 65.f,
				.drag = 0.96f,
				.size = isStar ? RandRange(4.2f, 8.0f) : RandRange(5.0f, 8.5f),
				.angle = RandRange(0.f, 360.f),
				.spin = RandRange(-260.f, 260.f),
				.maxLife = RandRange(0.55f, 0.95f),
				.color = isStar ? (fx.useAccentColor ? accent.lighter(140) : gold) : ((i % 2 == 0) ? pink : blush),
			});
		}
	} break;

	case ComposeFxPreset::Matrix: {
		const auto col = fx.useAccentColor ? accent : QColor(0x2d, 0xf5, 0x6c);
		for (int i = 0; i < burstCount; ++i) {
			const auto x = barRectInParent.width() > 20.0
				? barRectInParent.left() + RandRange(0.1f, 0.98f) * barRectInParent.width()
				: originInParent.x() + RandRange(-60.f, 10.f);
			push({
				.kind = Kind::MatrixGlyph,
				.pos = QPointF(x, barRectInParent.top() + RandRange(-8.f, 10.f)),
				.vel = QPointF(RandRange(-14.f, 14.f), RandRange(-190.f, -65.f)),
				.gravity = 90.f,
				.drag = 0.97f,
				.size = RandRange(10.f, 14.f),
				.maxLife = RandRange(0.45f, 0.85f),
				.color = (i % 4 == 0) ? col.lighter(165) : col,
				.glyph = RandomMatrixGlyph(),
			});
		}
	} break;

	case ComposeFxPreset::Ember: {
		const QColor fire1(0xff, 0x5c, 0x16);
		const QColor fire2(0xff, 0xd1, 0x47);
		for (int i = 0; i < burstCount; ++i) {
			const auto x = (i % 2 == 0 && barRectInParent.width() > 20.0)
				? barRectInParent.left() + RandRange(0.25f, 0.98f) * barRectInParent.width()
				: originInParent.x() + RandRange(-16.f, 10.f);
			push({
				.kind = Kind::Ember,
				.pos = QPointF(x, barRectInParent.top() + RandRange(-4.f, 10.f)),
				.vel = QPointF(RandRange(-85.f, 35.f), RandRange(-220.f, -80.f)),
				.gravity = -18.f,
				.drag = 0.95f,
				.size = RandRange(2.8f, 5.5f),
				.maxLife = RandRange(0.44f, 0.82f),
				.color = (i % 2 == 0) ? fire1 : fire2,
			});
		}
	} break;

	case ComposeFxPreset::LiquidGlass: {
		for (int i = 0; i < burstCount; ++i) {
			const auto x = (i % 2 == 0 && barRectInParent.width() > 20.0)
				? barRectInParent.left() + RandRange(0.2f, 0.98f) * barRectInParent.width()
				: originInParent.x() + RandRange(-18.f, 10.f);
			push({
				.kind = Kind::GlassBubble,
				.pos = QPointF(x, barRectInParent.top() + RandRange(-4.f, 10.f)),
				.vel = QPointF(RandRange(-60.f, 30.f), RandRange(-175.f, -65.f)),
				.gravity = -22.f,
				.drag = 0.96f,
				.size = RandRange(4.0f, 9.5f),
				.maxLife = RandRange(0.50f, 0.92f),
				.color = accent.lighter(135),
			});
		}
	} break;

	case ComposeFxPreset::Off:
		return;
	}
	ensureRunning();
}

void ComposeFxOverlay::step() {
	const auto nowMs = _clock.elapsed();
	const auto dt = std::clamp(float(nowMs - _lastMs) / 1000.f, 0.004f, 0.05f);
	_lastMs = nowMs;

	for (auto &pt : _particles) {
		pt.life += dt;
		pt.vel.setY(pt.vel.y() + pt.gravity * dt);
		pt.vel *= std::pow(pt.drag, dt * 60.f);
		pt.pos += pt.vel * dt;
		pt.angle += pt.spin * dt;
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

	if (_particles.empty() && _waves.empty()) {
		_timer.stop();
		hide();
		return;
	}
	update();
}

void ComposeFxOverlay::paintEvent(QPaintEvent *) {
	if (_particles.empty() && _waves.empty()) {
		return;
	}
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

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

	// 2. Particles
	QFont matrixFont(u"monospace"_q);
	matrixFont.setBold(true);

	for (const auto &pt : _particles) {
		const auto t = std::clamp(pt.life / pt.maxLife, 0.f, 1.f);
		const auto alpha = (t < 0.12f) ? (t / 0.12f) : (1.f - (t - 0.12f) / 0.88f);
		if (alpha <= 0.01f) {
			continue;
		}
		auto col = pt.color;
		col.setAlphaF(std::clamp(alpha, 0.f, 1.f));

		switch (pt.kind) {
		case Kind::Spark:
		case Kind::Ember: {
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
			// Specular highlight dot
			p.setPen(Qt::NoPen);
			p.setBrush(rim);
			p.drawEllipse(pt.pos + QPointF(-r * 0.32f, -r * 0.32f), r * 0.24f, r * 0.24f);
		} break;

		case Kind::Shard: {
			p.save();
			p.translate(pt.pos);
			p.rotate(pt.angle);
			const auto s = pt.size * (1.f - 0.35f * t);
			p.setPen(Qt::NoPen);
			p.setBrush(col);
			p.drawRect(QRectF(-s * 0.5f, -s * 0.4f, s, s * 0.8f));
			p.restore();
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
}

} // namespace Xogram::Appearance
