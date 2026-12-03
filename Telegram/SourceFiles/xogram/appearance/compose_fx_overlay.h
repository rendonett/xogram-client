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

#include <vector>

namespace Xogram::Appearance {

// Purely client-side 60 FPS Qt6 visual overlay for typing, deleting, and
// sending messages inside xogram. Never modifies message text or sends
// extra Telegram requests. Stops its timer completely when idle (0% CPU).
class ComposeFxOverlay final : public Ui::RpWidget {
public:
	explicit ComposeFxOverlay(not_null<QWidget*> parent);
	~ComposeFxOverlay() override;

	void triggerType(const QPointF &posInParent);
	void triggerDelete(const QPointF &posInParent);
	void triggerSend(const QPointF &originInParent, const QRectF &barRectInParent);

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
	};

	struct Particle {
		Kind kind = Kind::Spark;
		QPointF pos;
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

	void ensureRunning();
	void step();
	void syncGeometry();
	[[nodiscard]] QColor primaryAccent() const;

	QTimer _timer;
	QElapsedTimer _clock;
	qint64 _lastMs = 0;
	std::vector<Particle> _particles;
	std::vector<Wave> _waves;
};

} // namespace Xogram::Appearance
