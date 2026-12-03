// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "ui/rp_widget.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QPointF>
#include <QtCore/QRectF>
#include <QtCore/QTimer>
#include <QtGui/QColor>
#include <QtGui/QPixmap>

#include <vector>

namespace Xogram::Appearance {

// Purely client-side 60 FPS Qt6 visual FX overlay for typing, deleting,
// sending messages, click ripples, typing combo HUD, and custom image sprites.
// Never modifies message text or sends extra Telegram requests.
// Stops its timer completely when idle (0% CPU).
class ComposeFxOverlay final : public Ui::RpWidget {
public:
	explicit ComposeFxOverlay(not_null<QWidget*> parent);
	~ComposeFxOverlay() override;

	void triggerType(const QPointF &posInParent);
	void triggerDelete(const QPointF &posInParent);
	void triggerSend(const QPointF &originInParent, const QRectF &barRectInParent);
	void triggerClick(const QPointF &posInParent);

protected:
	void paintEvent(QPaintEvent *e) override;
	bool eventFilter(QObject *obj, QEvent *e) override;

private:
	enum class Kind : uint8_t {
		Spark,
		SakuraPetal,
		StarSparkle,
		GlitchBar,
		MatrixGlyph,
		Ember,
		GlassBubble,
		Shard,
		Smoke,
		LaserTrail,
		PixelBlock,
		Snowflake,
		Heart,
		Confetti,
		InkDrop,
		CustomSprite,
		ImplodeDot,
	};

	struct Particle {
		Kind kind = Kind::Spark;
		QPointF pos;
		QPointF target; // used by ImplodeDot
		QPointF vel;
		float gravity = 0.f;
		float drag = 0.98f;
		float size = 4.f;
		float aspect = 1.f;
		float angle = 0.f;
		float spin = 0.f;
		float life = 0.f;
		float maxLife = 0.5f;
		QColor color;
		QChar glyph;
		uint8_t spriteSlot = 0; // 0=type, 1=delete, 2=send
	};

	struct Wave {
		QPointF center;
		float radius = 4.f;
		float maxRadius = 110.f;
		float life = 0.f;
		float maxLife = 0.42f;
		float width = 2.5f;
		QColor color;
		bool glitchScan = false;
		QRectF scanRect;
	};

	struct Bolt {
		std::vector<QPointF> points;
		float life = 0.f;
		float maxLife = 0.22f;
		float width = 2.0f;
		QColor color;
	};

	void ensureRunning();
	void step();
	void syncGeometry();
	[[nodiscard]] QColor primaryAccent() const;
	[[nodiscard]] const QPixmap &cachedSprite(uint8_t slot);
	void spawnCustomSprites(const QPointF &origin, uint8_t slot, int count, bool upwardBurst);
	void spawnLightning(const QPointF &origin, float length, int branches, const QColor &col);

	QTimer _timer;
	QElapsedTimer _clock;
	qint64 _lastMs = 0;
	std::vector<Particle> _particles;
	std::vector<Wave> _waves;
	std::vector<Bolt> _bolts;

	// Typing Combo HUD
	int _comboCount = 0;
	qint64 _lastTypeMs = 0;
	float _comboFade = 0.f;
	QPointF _comboPos;

	// Cached custom sprite pixmaps (reloaded only when path/size changes)
	QString _cachedPath[3];
	int _cachedSize[3] = { 0, 0, 0 };
	QPixmap _cachedPix[3];
};

} // namespace Xogram::Appearance
