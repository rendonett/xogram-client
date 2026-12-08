// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/music/music_window.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_origin.h"
#include "data/data_media_types.h"
#include "data/data_saved_music.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "media/audio/media_audio.h"
#include "media/audio/media_audio_track.h"
#include "media/player/media_player_instance.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/rp_widget.h"
#include "ui/widgets/popup_menu.h"
#include "webview/webview_embed.h"
#include "window/window_controller.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"
#include "xogram/appearance/appearance_settings.h"
#include "xogram/music/music_api_client.h"
#include "xogram/music/music_engine.h"
#include "xogram/music/music_proxy.h"
#include "xogram/music/music_resolver.h"
#include "xogram/music/music_taste.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QProcess>
#include <QtCore/QQueue>
#include <QtCore/QSet>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtGui/QDesktopServices>
#include <QtGui/QLinearGradient>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QRadialGradient>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <QtNetwork/QTcpServer>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QInputDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSlider>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStyledItemDelegate>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <cmath>
#include <random>

namespace Xogram::Music {
namespace {

constexpr double kPi = 3.14159265358979323846;

struct SkinColors {
	QColor bg;
	QColor rail;
	QColor card;
	QColor surfaceHover;
	QColor accent;
	QColor fg;
	QColor sub;
	QColor border;
};

[[nodiscard]] SkinColors ResolveSkinColors(const QString &skin) {
	if (skin == u"Spotify Dark"_q) {
		return {
			QColor(0x09, 0x0a, 0x0c), QColor(0x05, 0x05, 0x07), QColor(0x13, 0x15, 0x19), QColor(0x1d, 0x20, 0x26),
			QColor(0x1d, 0xb9, 0x54), QColor(0xff, 0xff, 0xff), QColor(0x94, 0x99, 0xa8), QColor(0x23, 0x26, 0x2f),
		};
	}
	if (skin == u"Apple Blur"_q) {
		return {
			QColor(0x0a, 0x0a, 0x0e), QColor(0x06, 0x06, 0x09), QColor(0x15, 0x15, 0x1c), QColor(0x21, 0x21, 0x2c),
			QColor(0xfa, 0x2d, 0x48), QColor(0xf8, 0xf8, 0xfc), QColor(0x98, 0x99, 0xa8), QColor(0x26, 0x26, 0x33),
		};
	}
	if (skin == u"Liquid Glass"_q) {
		return {
			QColor(0x07, 0x0b, 0x12), QColor(0x04, 0x07, 0x0c), QColor(0x11, 0x19, 0x26), QColor(0x1a, 0x26, 0x38),
			QColor(0x38, 0xbd, 0xf8), QColor(0xee, 0xf6, 0xff), QColor(0x88, 0xa0, 0xbc), QColor(0x20, 0x30, 0x45),
		};
	}
	if (skin == u"Neon Cyber"_q) {
		return {
			QColor(0x09, 0x06, 0x0f), QColor(0x05, 0x03, 0x09), QColor(0x15, 0x0f, 0x22), QColor(0x21, 0x18, 0x34),
			QColor(0xe8, 0x3e, 0xff), QColor(0xf6, 0xf0, 0xff), QColor(0x9d, 0x8b, 0xbc), QColor(0x2d, 0x20, 0x45),
		};
	}
	// Default: Dotify Obsidian (pure OLED dark + crisp white contrast + luminous ambient blur)
	return {
		QColor(0x07, 0x07, 0x09), QColor(0x04, 0x04, 0x06), QColor(0x12, 0x13, 0x18), QColor(0x1b, 0x1d, 0x25),
		QColor(0xff, 0xff, 0xff), QColor(0xf6, 0xf7, 0xfb), QColor(0x8a, 0x8f, 0x9e), QColor(0x22, 0x24, 0x2e),
	};
}

[[nodiscard]] QColor ExtractDominantColor(const QImage &img, const QColor &fallback) {
	if (img.isNull()) return fallback;
	const QImage small = img.scaled(24, 24, Qt::IgnoreAspectRatio, Qt::FastTransformation).convertToFormat(QImage::Format_RGB32);
	double bestScore = -1.0;
	QColor best = fallback;
	for (int y = 0; y < small.height(); ++y) {
		const auto *line = reinterpret_cast<const QRgb*>(small.constScanLine(y));
		for (int x = 0; x < small.width(); ++x) {
			const QColor c(line[x]);
			int h = 0, s = 0, l = 0;
			c.getHsl(&h, &s, &l);
			if (l < 38 || l > 218) continue;
			const double score = double(s) * (1.0 - std::abs(l - 128) / 140.0);
			if (score > bestScore) {
				bestScore = score;
				best = c;
			}
		}
	}
	return best;
}

// Fast real separable 2-pass Gaussian-like blur on downscaled cover art (<0.3ms ONCE per track -> 0% frame lag!)
[[nodiscard]] QImage FastBlurImage(const QImage &src, int radius = 7, int passes = 2) {
	if (src.isNull()) return {};
	QImage img = src.scaled(96, 96, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation)
		.convertToFormat(QImage::Format_ARGB32);
	const int w = img.width();
	const int h = img.height();
	if (w < 2 || h < 2) return img;
	QImage tmp(w, h, QImage::Format_ARGB32);
	const int win = radius * 2 + 1;

	for (int pass = 0; pass < passes; ++pass) {
		// Horizontal pass
		for (int y = 0; y < h; ++y) {
			const auto *in = reinterpret_cast<const QRgb*>(img.constScanLine(y));
			auto *out = reinterpret_cast<QRgb*>(tmp.scanLine(y));
			int sr = 0, sg = 0, sb = 0, sa = 0;
			for (int k = -radius; k <= radius; ++k) {
				const QRgb p = in[std::clamp(k, 0, w - 1)];
				sr += qRed(p); sg += qGreen(p); sb += qBlue(p); sa += qAlpha(p);
			}
			for (int x = 0; x < w; ++x) {
				out[x] = qRgba(sr / win, sg / win, sb / win, sa / win);
				const QRgb pOut = in[std::clamp(x - radius, 0, w - 1)];
				const QRgb pIn = in[std::clamp(x + radius + 1, 0, w - 1)];
				sr += qRed(pIn) - qRed(pOut);
				sg += qGreen(pIn) - qGreen(pOut);
				sb += qBlue(pIn) - qBlue(pOut);
				sa += qAlpha(pIn) - qAlpha(pOut);
			}
		}
		// Vertical pass
		for (int x = 0; x < w; ++x) {
			int sr = 0, sg = 0, sb = 0, sa = 0;
			for (int k = -radius; k <= radius; ++k) {
				const QRgb p = reinterpret_cast<const QRgb*>(tmp.constScanLine(std::clamp(k, 0, h - 1)))[x];
				sr += qRed(p); sg += qGreen(p); sb += qBlue(p); sa += qAlpha(p);
			}
			for (int y = 0; y < h; ++y) {
				reinterpret_cast<QRgb*>(img.scanLine(y))[x] = qRgba(sr / win, sg / win, sb / win, sa / win);
				const QRgb pOut = reinterpret_cast<const QRgb*>(tmp.constScanLine(std::clamp(y - radius, 0, h - 1)))[x];
				const QRgb pIn = reinterpret_cast<const QRgb*>(tmp.constScanLine(std::clamp(y + radius + 1, 0, h - 1)))[x];
				sr += qRed(pIn) - qRed(pOut);
				sg += qGreen(pIn) - qGreen(pOut);
				sb += qBlue(pIn) - qBlue(pOut);
				sa += qAlpha(pIn) - qAlpha(pOut);
			}
		}
	}
	return img;
}

[[nodiscard]] QPixmap MakeRoundedCoverPixmap(const QImage &img, int sz, int radius) {
	if (img.isNull()) return {};
	QImage dst(sz, sz, QImage::Format_ARGB32_Premultiplied);
	dst.fill(Qt::transparent);
	QPainter p(&dst);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);
	QPainterPath clip;
	clip.addRoundedRect(QRectF(0, 0, sz, sz), radius, radius);
	p.setClipPath(clip);
	const QImage scaled = img.scaled(sz, sz, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
	const int ox = (scaled.width() - sz) / 2;
	const int oy = (scaled.height() - sz) / 2;
	p.drawImage(QRect(0, 0, sz, sz), scaled, QRect(ox, oy, sz, sz));
	return QPixmap::fromImage(dst);
}

// ============================================================================
// Crisp Antialiased Vector Glyphs (zero ugly system emojis!)
// ============================================================================
enum class Glyph {
	Logo, Home, Search, Artist, Library, Eq, Settings,
	Play, Pause, Prev, Next, Lyrics, Dislike, Radio, Download, Pin, Tune, Close,
};

void DrawGlyph(QPainter &p, Glyph g, const QRectF &box, const QColor &col, double stroke = 1.75) {
	p.save();
	p.setRenderHint(QPainter::Antialiasing, true);
	const double cx = box.center().x();
	const double cy = box.center().y();
	const double s = std::min(box.width(), box.height()) * 0.42;

	QPen pen(col, stroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
	p.setPen(pen);
	p.setBrush(Qt::NoBrush);

	switch (g) {
	case Glyph::Logo: {
		p.setPen(Qt::NoPen);
		p.setBrush(col);
		p.drawEllipse(QPointF(cx, cy), s * 1.05, s * 1.05);
		p.setPen(QPen(QColor(0x06, 0x06, 0x08), 1.9, Qt::SolidLine, Qt::RoundCap));
		QPainterPath w1, w2;
		w1.moveTo(cx - s * 0.58, cy - s * 0.22);
		w1.cubicTo(cx - s * 0.2, cy - s * 0.55, cx + s * 0.2, cy + s * 0.08, cx + s * 0.58, cy - s * 0.22);
		w2.moveTo(cx - s * 0.52, cy + s * 0.24);
		w2.cubicTo(cx - s * 0.16, cy - s * 0.08, cx + s * 0.18, cy + s * 0.52, cx + s * 0.54, cy + s * 0.2);
		p.drawPath(w1);
		p.drawPath(w2);
		break;
	}
	case Glyph::Home: {
		QPainterPath path;
		path.moveTo(cx - s, cy - s * 0.1);
		path.lineTo(cx, cy - s * 0.95);
		path.lineTo(cx + s, cy - s * 0.1);
		path.lineTo(cx + s * 0.78, cy - s * 0.1);
		path.lineTo(cx + s * 0.78, cy + s * 0.85);
		path.lineTo(cx - s * 0.78, cy + s * 0.85);
		path.lineTo(cx - s * 0.78, cy - s * 0.1);
		path.closeSubpath();
		p.drawPath(path);
		break;
	}
	case Glyph::Search: {
		p.drawEllipse(QPointF(cx - s * 0.18, cy - s * 0.18), s * 0.68, s * 0.68);
		p.drawLine(QPointF(cx + s * 0.32, cy + s * 0.32), QPointF(cx + s * 0.92, cy + s * 0.92));
		break;
	}
	case Glyph::Artist: {
		p.drawEllipse(QPointF(cx, cy - s * 0.42), s * 0.42, s * 0.42);
		QPainterPath arc;
		arc.moveTo(cx - s * 0.82, cy + s * 0.85);
		arc.quadTo(cx, cy + s * 0.1, cx + s * 0.82, cy + s * 0.85);
		p.drawPath(arc);
		break;
	}
	case Glyph::Library: {
		QPainterPath folder;
		folder.moveTo(cx - s * 0.92, cy - s * 0.58);
		folder.lineTo(cx - s * 0.25, cy - s * 0.58);
		folder.lineTo(cx - s * 0.05, cy - s * 0.34);
		folder.lineTo(cx + s * 0.92, cy - s * 0.34);
		folder.lineTo(cx + s * 0.92, cy + s * 0.76);
		folder.lineTo(cx - s * 0.92, cy + s * 0.76);
		folder.closeSubpath();
		p.drawPath(folder);
		break;
	}
	case Glyph::Eq: {
		const double xs[3] = { cx - s * 0.65, cx, cx + s * 0.65 };
		const double ys[3] = { cy - s * 0.2, cy + s * 0.3, cy - s * 0.35 };
		for (int i = 0; i < 3; ++i) {
			p.drawLine(QPointF(xs[i], cy - s * 0.85), QPointF(xs[i], cy + s * 0.85));
			p.setBrush(col);
			p.drawEllipse(QPointF(xs[i], ys[i]), 2.4, 2.4);
			p.setBrush(Qt::NoBrush);
		}
		break;
	}
	case Glyph::Settings: {
		p.drawEllipse(QPointF(cx, cy), s * 0.36, s * 0.36);
		p.drawEllipse(QPointF(cx, cy), s * 0.82, s * 0.82);
		break;
	}
	case Glyph::Play: {
		QPainterPath tri;
		tri.moveTo(cx - s * 0.42, cy - s * 0.72);
		tri.lineTo(cx + s * 0.78, cy);
		tri.lineTo(cx - s * 0.42, cy + s * 0.72);
		tri.closeSubpath();
		p.setPen(Qt::NoPen);
		p.setBrush(col);
		p.drawPath(tri);
		break;
	}
	case Glyph::Pause: {
		p.setPen(Qt::NoPen);
		p.setBrush(col);
		p.drawRoundedRect(QRectF(cx - s * 0.56, cy - s * 0.66, s * 0.36, s * 1.32), 1.5, 1.5);
		p.drawRoundedRect(QRectF(cx + s * 0.20, cy - s * 0.66, s * 0.36, s * 1.32), 1.5, 1.5);
		break;
	}
	case Glyph::Prev: {
		p.setPen(Qt::NoPen);
		p.setBrush(col);
		p.drawRoundedRect(QRectF(cx - s * 0.72, cy - s * 0.6, 2.0, s * 1.2), 1.0, 1.0);
		QPainterPath tri;
		tri.moveTo(cx + s * 0.68, cy - s * 0.62);
		tri.lineTo(cx - s * 0.42, cy);
		tri.lineTo(cx + s * 0.68, cy + s * 0.62);
		tri.closeSubpath();
		p.drawPath(tri);
		break;
	}
	case Glyph::Next: {
		p.setPen(Qt::NoPen);
		p.setBrush(col);
		p.drawRoundedRect(QRectF(cx + s * 0.52, cy - s * 0.6, 2.0, s * 1.2), 1.0, 1.0);
		QPainterPath tri;
		tri.moveTo(cx - s * 0.68, cy - s * 0.62);
		tri.lineTo(cx + s * 0.42, cy);
		tri.lineTo(cx - s * 0.68, cy + s * 0.62);
		tri.closeSubpath();
		p.drawPath(tri);
		break;
	}
	case Glyph::Lyrics: {
		p.drawLine(QPointF(cx - s * 0.75, cy - s * 0.52), QPointF(cx + s * 0.75, cy - s * 0.52));
		p.drawLine(QPointF(cx - s * 0.75, cy), QPointF(cx + s * 0.52, cy));
		p.drawLine(QPointF(cx - s * 0.75, cy + s * 0.52), QPointF(cx + s * 0.28, cy + s * 0.52));
		break;
	}
	case Glyph::Dislike: {
		p.drawEllipse(QPointF(cx, cy), s * 0.78, s * 0.78);
		p.drawLine(QPointF(cx - s * 0.52, cy - s * 0.52), QPointF(cx + s * 0.52, cy + s * 0.52));
		break;
	}
	case Glyph::Radio: {
		p.drawEllipse(QPointF(cx, cy), s * 0.22, s * 0.22);
		p.drawArc(QRectF(cx - s * 0.62, cy - s * 0.62, s * 1.24, s * 1.24), 40 * 16, 100 * 16);
		p.drawArc(QRectF(cx - s * 0.62, cy - s * 0.62, s * 1.24, s * 1.24), 220 * 16, 100 * 16);
		p.drawArc(QRectF(cx - s * 0.98, cy - s * 0.98, s * 1.96, s * 1.96), 45 * 16, 90 * 16);
		p.drawArc(QRectF(cx - s * 0.98, cy - s * 0.98, s * 1.96, s * 1.96), 225 * 16, 90 * 16);
		break;
	}
	case Glyph::Download: {
		p.drawLine(QPointF(cx, cy - s * 0.78), QPointF(cx, cy + s * 0.38));
		p.drawLine(QPointF(cx - s * 0.48, cy - s * 0.05), QPointF(cx, cy + s * 0.42));
		p.drawLine(QPointF(cx + s * 0.48, cy - s * 0.05), QPointF(cx, cy + s * 0.42));
		p.drawLine(QPointF(cx - s * 0.72, cy + s * 0.82), QPointF(cx + s * 0.72, cy + s * 0.82));
		break;
	}
	case Glyph::Pin: {
		QPainterPath star;
		for (int i = 0; i < 10; ++i) {
			const double rad = (i % 2 == 0) ? s * 0.88 : s * 0.38;
			const double a = -kPi * 0.5 + i * kPi / 5.0;
			const QPointF pt(cx + std::cos(a) * rad, cy + std::sin(a) * rad);
			if (i == 0) star.moveTo(pt); else star.lineTo(pt);
		}
		star.closeSubpath();
		p.drawPath(star);
		break;
	}
	case Glyph::Tune: {
		p.drawLine(QPointF(cx - s * 0.78, cy - s * 0.42), QPointF(cx + s * 0.78, cy - s * 0.42));
		p.drawLine(QPointF(cx - s * 0.78, cy + s * 0.42), QPointF(cx + s * 0.78, cy + s * 0.42));
		p.setBrush(col);
		p.drawEllipse(QPointF(cx - s * 0.28, cy - s * 0.42), 2.5, 2.5);
		p.drawEllipse(QPointF(cx + s * 0.28, cy + s * 0.42), 2.5, 2.5);
		break;
	}
	case Glyph::Close: {
		p.drawLine(QPointF(cx - s * 0.62, cy - s * 0.62), QPointF(cx + s * 0.62, cy + s * 0.62));
		p.drawLine(QPointF(cx + s * 0.62, cy - s * 0.62), QPointF(cx - s * 0.62, cy + s * 0.62));
		break;
	}
	}
	p.restore();
}

// Animated vector icon button (used in Left Rail + Glass Dock + Floating Close!)
class VectorIconButton final : public QPushButton {
public:
	VectorIconButton(Glyph glyph, int sz, bool solidCircle, QWidget *parent = nullptr, bool glassRing = false)
	: QPushButton(parent)
	, _glyph(glyph)
	, _solidCircle(solidCircle)
	, _glassRing(glassRing) {
		setFixedSize(sz, sz);
		setCursor(Qt::PointingHandCursor);
		setFlat(true);
		setStyleSheet(u"QPushButton { background: transparent; border: none; }"_q);
	}

	void setGlyph(Glyph g) {
		if (_glyph != g) { _glyph = g; update(); }
	}

	void stepAnimation() {
		const float target = _hovered ? 1.0f : 0.0f;
		const float next = _hoverT + (target - _hoverT) * 0.28f;
		if (std::abs(next - _hoverT) > 0.005f) {
			_hoverT = next;
			update();
		} else if (_hoverT != target) {
			_hoverT = target;
			update();
		}
	}

protected:
	void enterEvent(QEnterEvent *) override { _hovered = true; update(); }
	void leaveEvent(QEvent *) override { _hovered = false; update(); }

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const QRectF r = QRectF(rect()).adjusted(1, 1, -1, -1);

		if (_solidCircle) {
			const double scale = 1.0 + _hoverT * 0.04;
			const QRectF cr(
				r.center().x() - r.width() * 0.5 * scale,
				r.center().y() - r.height() * 0.5 * scale,
				r.width() * scale,
				r.height() * scale);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(255, 255, 255, int(235 + 20 * _hoverT)));
			p.drawEllipse(cr);
			DrawGlyph(p, _glyph, cr.adjusted(5, 5, -5, -5), QColor(0x07, 0x07, 0x09), 2.0);
			return;
		}

		if (_glassRing) {
			p.setBrush(QColor(255, 255, 255, int(20 + _hoverT * 24)));
			p.setPen(QPen(QColor(255, 255, 255, int(34 + _hoverT * 42)), 1.0));
			p.drawEllipse(r);
			DrawGlyph(p, _glyph, r.adjusted(7, 7, -7, -7), QColor(255, 255, 255, int(210 + _hoverT * 45)), 1.8);
			return;
		}

		const bool active = isChecked();
		const int bgAlpha = active ? 32 : int(_hoverT * 24);
		if (bgAlpha > 0) {
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(255, 255, 255, bgAlpha));
			p.drawRoundedRect(r, 12, 12);
		}
		if (active) {
			p.setPen(Qt::NoPen);
			p.setBrush(Qt::white);
			p.drawRoundedRect(QRectF(1.0, r.center().y() - 9.0, 2.8, 18.0), 1.4, 1.4);
		}
		const QColor iconCol = active
			? Qt::white
			: QColor(255, 255, 255, int(145 + _hoverT * 105));
		DrawGlyph(p, _glyph, r.adjusted(6, 6, -6, -6), iconCol, active ? 1.95 : 1.7);
	}

private:
	Glyph _glyph;
	bool _solidCircle = false;
	bool _glassRing = false;
	bool _hovered = false;
	float _hoverT = 0.0f;
};

[[nodiscard]] QString FormatSec(int sec) {
	sec = std::max(0, sec);
	return u"%1:%2"_q.arg(sec / 60).arg(sec % 60, 2, 10, QChar('0'));
}

[[nodiscard]] QString SanitizeFileName(QString s) {
	s.replace(QRegularExpression(u"[\\\\/:*?\"<>|]+"_q), u" "_q);
	return s.simplified().left(90);
}

[[nodiscard]] QString HubStyleSheet(const SkinColors &c) {
	return QString::fromLatin1(R"(
		QWidget { background: transparent; color: %3; font-size: 12px; }
		QFrame#RootCanvas { background: %1; border-radius: 14px; }
		QFrame#LeftRail { background: %2; border-right: 1px solid rgba(255,255,255,0.06); }
		QFrame#Card { background: rgba(255,255,255,0.045); border: 1px solid rgba(255,255,255,0.08); border-radius: 14px; }
		QLabel#Section { color: %4; font-size: 10px; font-weight: 700; letter-spacing: 1.1px; }
		QLabel#SectionTitle { color: %3; font-size: 17px; font-weight: 800; letter-spacing: -0.2px; }
		QLabel#Muted { color: %4; font-size: 11px; }
		QPushButton { background: rgba(255,255,255,0.065); border: 1px solid rgba(255,255,255,0.10); border-radius: 11px; padding: 6px 13px; color: %3; font-weight: 600; }
		QPushButton:hover { background: rgba(255,255,255,0.13); border-color: rgba(255,255,255,0.24); }
		QPushButton#WaveChip { padding: 4px 14px; min-height: 20px; max-height: 28px; border-radius: 13px; font-size: 11.5px; background: rgba(255,255,255,0.055); border: 1px solid rgba(255,255,255,0.08); color: %4; }
		QPushButton#WaveChip:hover { color: %3; background: rgba(255,255,255,0.11); }
		QPushButton#WaveChip:checked { background: #ffffff; border-color: #ffffff; color: #070709; font-weight: 700; }
		QPushButton#AccentBtn { background: #ffffff; border: none; color: #070709; border-radius: 14px; font-weight: 700; padding: 7px 16px; }
		QPushButton#AccentBtn:hover { background: #e8ecf8; }
		QPushButton#GlassPill { background: rgba(255,255,255,0.075); border: 1px solid rgba(255,255,255,0.12); min-height: 20px; max-height: 28px; border-radius: 13px; color: %3; font-weight: 600; padding: 4px 13px; font-size: 11.5px; }
		QPushButton#GlassPill:hover { background: rgba(255,255,255,0.15); border-color: rgba(255,255,255,0.24); }
		QLineEdit, QComboBox { background: rgba(255,255,255,0.055); border: 1px solid rgba(255,255,255,0.10); border-radius: 10px; padding: 6px 10px; color: %3; }
		QLineEdit:focus, QComboBox:focus { border-color: rgba(255,255,255,0.28); }
		QLineEdit#SearchBar { background: rgba(255,255,255,0.07); border: 1px solid rgba(255,255,255,0.12); border-radius: 19px; padding: 6px 18px; font-size: 13px; color: %3; selection-background-color: rgba(255,255,255,0.24); }
		QLineEdit#SearchBar:focus { border-color: rgba(255,255,255,0.34); background: rgba(255,255,255,0.10); }
		QListWidget { background: transparent; border: none; outline: none; }
		QListWidget::item { border-radius: 10px; }
		QComboBox QAbstractItemView { background: #14151c; border: 1px solid rgba(255,255,255,0.12); selection-background-color: rgba(255,255,255,0.14); color: #ffffff; }
		QCheckBox { spacing: 6px; font-weight: 600; color: %3; }
		QSlider::groove:horizontal { height: 4px; background: rgba(255,255,255,0.14); border-radius: 2px; }
		QSlider::handle:horizontal { width: 13px; height: 13px; margin: -5px 0; border-radius: 6px; background: #ffffff; }
		QSlider::groove:vertical { width: 4px; background: rgba(255,255,255,0.14); border-radius: 2px; }
		QSlider::handle:vertical { width: 13px; height: 13px; margin: 0 -5px; border-radius: 6px; background: #ffffff; }
		QScrollArea { border: none; background: transparent; }
		QScrollBar:vertical { width: 5px; background: transparent; margin: 4px 1px; }
		QScrollBar::handle:vertical { background: rgba(255,255,255,0.16); border-radius: 2px; min-height: 28px; }
		QScrollBar::handle:vertical:hover { background: rgba(255,255,255,0.36); }
		QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
		QMenu { background: #14151c; border: 1px solid rgba(255,255,255,0.12); border-radius: 12px; padding: 6px; color: #f6f7fb; }
		QMenu::item { padding: 7px 14px; border-radius: 7px; }
		QMenu::item:selected { background: rgba(255,255,255,0.14); color: #ffffff; }
		QMenu::separator { height: 1px; background: rgba(255,255,255,0.08); margin: 4px 8px; }
	)")
		.arg(c.bg.name())
		.arg(c.rail.name())
		.arg(c.fg.name())
		.arg(c.sub.name());
}

enum TrackItemRole : int {
	RoleTitle = Qt::UserRole + 10,
	RoleArtist = Qt::UserRole + 11,
	RoleBadge = Qt::UserRole + 12,
	RoleBadgeColor = Qt::UserRole + 13,
	RoleDuration = Qt::UserRole + 14,
	RoleSubtitleExtra = Qt::UserRole + 15,
	RoleIsPlaying = Qt::UserRole + 16,
	RoleCoverUrl = Qt::UserRole + 17,
};

// ============================================================================
// High-FPS Dotify Track Card Delegate (real async 44x44 covers + animated EQ!)
// ============================================================================
class TrackRowDelegate final : public QStyledItemDelegate {
public:
	explicit TrackRowDelegate(const QHash<QString, QPixmap> *covers, QObject *parent = nullptr)
	: QStyledItemDelegate(parent)
	, _covers(covers) {}

	void setSkin(const SkinColors &c) { _skin = c; }
	void setGridCellSize(const QSize &sz) { _cellSize = sz; }
	void setAnimPhase(double phase) { _animPhase = phase; }

	QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override {
		return _cellSize.isValid() ? _cellSize : QSize(280, 56);
	}

	void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override {
		const QString title = idx.data(RoleTitle).toString();
		if (title.isEmpty()) {
			QStyledItemDelegate::paint(p, opt, idx);
			return;
		}
		const QString artist = idx.data(RoleArtist).toString();
		const QString badge = idx.data(RoleBadge).toString();
		const QColor badgeCol = idx.data(RoleBadgeColor).value<QColor>().isValid()
			? idx.data(RoleBadgeColor).value<QColor>()
			: QColor(0x63, 0x66, 0xf1);
		const QString dur = idx.data(RoleDuration).toString();
		const QString extra = idx.data(RoleSubtitleExtra).toString();
		const QString coverUrl = idx.data(RoleCoverUrl).toString();
		const bool isPlaying = idx.data(RoleIsPlaying).toBool();

		p->save();
		p->setRenderHint(QPainter::Antialiasing, true);
		p->setRenderHint(QPainter::SmoothPixmapTransform, true);

		const QRectF r = QRectF(opt.rect).adjusted(2, 2, -2, -2);
		const bool selected = opt.state & QStyle::State_Selected;
		const bool hovered = opt.state & QStyle::State_MouseOver;

		if (selected || isPlaying) {
			p->setBrush(QColor(255, 255, 255, selected ? 24 : 15));
			p->setPen(QPen(QColor(255, 255, 255, selected ? 44 : 26), 1.0));
			p->drawRoundedRect(r, 11, 11);
		} else if (hovered) {
			p->setBrush(QColor(255, 255, 255, 14));
			p->setPen(Qt::NoPen);
			p->drawRoundedRect(r, 11, 11);
		}

		// Left 44x44 rounded album cover (real async cover art or subtle gradient monogram)
		const QRectF artR(r.left() + 6, r.top() + (r.height() - 44) * 0.5, 44, 44);
		const QPixmap pix = (_covers && !coverUrl.isEmpty()) ? _covers->value(coverUrl) : QPixmap();
		if (!pix.isNull()) {
			p->drawPixmap(artR.toRect(), pix);
		} else {
			QLinearGradient ag(artR.topLeft(), artR.bottomRight());
			ag.setColorAt(0.0, badgeCol.darker(110));
			ag.setColorAt(1.0, QColor(0x14, 0x15, 0x1c));
			p->setPen(QPen(QColor(255, 255, 255, 18), 0.8));
			p->setBrush(ag);
			p->drawRoundedRect(artR, 9, 9);
			auto icF = opt.font;
			icF.setPixelSize(16);
			icF.setBold(true);
			p->setFont(icF);
			p->setPen(QColor(255, 255, 255, 210));
			p->drawText(artR, Qt::AlignCenter, title.left(1).toUpper());
		}

		// Animated 3-bar equalizer overlay on active playing track cover
		if (isPlaying) {
			p->setPen(Qt::NoPen);
			p->setBrush(QColor(0, 0, 0, 145));
			p->drawRoundedRect(artR, 9, 9);
			p->setBrush(Qt::white);
			for (int b = 0; b < 3; ++b) {
				const double bh = 6.0 + 11.0 * (0.5 + 0.5 * std::sin(_animPhase * 2.2 + b * 1.9));
				const double bx = artR.center().x() - 7.5 + b * 6.0;
				p->drawRoundedRect(QRectF(bx, artR.bottom() - 12.0 - bh, 3.4, bh), 1.7, 1.7);
			}
		} else if (hovered) {
			p->setPen(Qt::NoPen);
			p->setBrush(QColor(0, 0, 0, 115));
			p->drawRoundedRect(artR, 9, 9);
			DrawGlyph(*p, Glyph::Play, artR.adjusted(10, 10, -10, -10), Qt::white);
		}

		// Duration on right
		const double durW = dur.isEmpty() ? 0.0 : 40.0;
		if (!dur.isEmpty()) {
			auto df = opt.font;
			df.setPixelSize(11);
			p->setFont(df);
			p->setPen(_skin.sub);
			p->drawText(QRectF(r.right() - durW - 8, r.top(), durW, r.height()),
				Qt::AlignRight | Qt::AlignVCenter, dur);
		}

		// Title + Artist/Badge
		const double textX = artR.right() + 11;
		const double textW = std::max(40.0, r.right() - textX - durW - 12);

		auto tf = opt.font;
		tf.setPixelSize(12.8);
		tf.setBold(true);
		p->setFont(tf);
		p->setPen(isPlaying ? QColor(0x6e, 0xe7, 0xb7) : _skin.fg);
		p->drawText(QRectF(textX, r.top() + 7, textW, 20), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(tf).elidedText(title, Qt::ElideRight, int(textW)));

		double subX = textX;
		if (!badge.isEmpty()) {
			auto bf = opt.font;
			bf.setPixelSize(8.5);
			bf.setBold(true);
			p->setFont(bf);
			const double bw = QFontMetrics(bf).horizontalAdvance(badge) + 8;
			const QRectF bR(subX, r.top() + 30, bw, 14);
			QColor bBg = badgeCol;
			bBg.setAlpha(42);
			p->setBrush(bBg);
			p->setPen(Qt::NoPen);
			p->drawRoundedRect(bR, 4, 4);
			p->setPen(badgeCol.lighter(150));
			p->drawText(bR, Qt::AlignCenter, badge);
			subX += bw + 6;
		}

		const QString subText = extra.isEmpty() ? artist : (artist + u" · "_q + extra);
		const double remW = std::max(20.0, (textX + textW) - subX);
		auto sf = opt.font;
		sf.setPixelSize(11);
		p->setFont(sf);
		p->setPen(_skin.sub);
		p->drawText(QRectF(subX, r.top() + 28, remW, 18), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(sf).elidedText(subText, Qt::ElideRight, int(remW)));

		p->restore();
	}

private:
	const QHash<QString, QPixmap> *_covers = nullptr;
	SkinColors _skin;
	QSize _cellSize;
	double _animPhase = 0.0;
};

void ShowToast(const QString &text) {
	if (const auto w = Core::App().activePrimaryWindow()) {
		if (const auto c = w->sessionController()) c->showToast(text);
	}
}

void SendFileWithCaptionToFriend(const QString &filePath, const QString &caption, const QString &toastOk) {
	const auto window = Core::App().activePrimaryWindow();
	const auto controller = window ? window->sessionController() : nullptr;
	if (!controller || filePath.isEmpty() || !QFileInfo::exists(filePath)) return;
	const auto weak = base::make_weak(controller);
	::Window::ShowChooseRecipientBox(controller, [=](not_null<Data::Thread*> thread) {
		const auto strong = weak.get();
		if (!strong) return false;
		const auto session = &thread->session();
		auto list = Storage::PrepareMediaList(
			QStringList{ filePath },
			st::sendMediaPreviewSize,
			session->premium());
		if (list.error != Ui::PreparedList::Error::None || list.files.empty()) {
			strong->showToast(u"Could not prepare file."_q);
			return true;
		}
		if (!caption.isEmpty()) list.files.front().caption = TextWithTags{ caption };
		session->api().sendFiles(
			std::move(list),
			SendMediaType::File,
			nullptr,
			Api::SendAction(thread, Api::SendOptions()));
		strong->showToast(toastOk);
		return true;
	});
}

void UploadAudioToTelegramProfile(const QString &filePath) {
	const auto window = Core::App().activePrimaryWindow();
	const auto controller = window ? window->sessionController() : nullptr;
	if (!controller || filePath.isEmpty() || !QFileInfo::exists(filePath)) return;

	const auto session = &controller->session();
	const auto selfHistory = session->data().history(session->user());
	auto list = Storage::PrepareMediaList(QStringList{ filePath }, st::sendMediaPreviewSize, session->premium());
	if (list.error != Ui::PreparedList::Error::None || list.files.empty()) {
		controller->showToast(u"Could not prepare audio file."_q);
		return;
	}
	controller->showToast(u"Uploading audio to Telegram Profile…"_q);
	const auto weakCtrl = base::make_weak(controller);
	const auto life = std::make_shared<rpl::lifetime>();
	const auto done = std::make_shared<bool>(false);
	session->data().newItemAdded() | rpl::on_next([=](not_null<HistoryItem*> item) {
		if (*done || item->history() != selfHistory) return;
		const auto doc = item->media() ? item->media()->document() : nullptr;
		if (!doc || !doc->isAudioFile()) return;
		*done = true;
		session->data().savedMusic().save(doc, Data::FileOriginMessage(item->fullId()));
		if (const auto c = weakCtrl.get()) c->showToast(u"★ Track pinned to your Telegram Profile!"_q);
		life->destroy();
	}, *life);
	QTimer::singleShot(60000, [life] { life->destroy(); });
	session->api().sendFiles(std::move(list), SendMediaType::File, nullptr, Api::SendAction(selfHistory, Api::SendOptions()));
}

// ============================================================================
// Razor-Sharp Luminous Click-Anywhere & Drag Seekbar
// ============================================================================
class ClickSeekBar final : public QWidget {
public:
	explicit ClickSeekBar(QWidget *parent, Fn<void(double)> onSeekCommit)
	: QWidget(parent)
	, _onSeekCommit(std::move(onSeekCommit)) {
		setFixedHeight(20);
		setCursor(Qt::PointingHandCursor);
		setMouseTracking(true);
	}

	void setSkin(const SkinColors &c) { _skin = c; update(); }
	void setAccent(const QColor &c) { _tint = c; update(); }

	void setProgress(double frac) {
		if (_dragging) return;
		frac = std::clamp(frac, 0.0, 1.0);
		if (std::abs(frac - _progress) > 0.001) {
			_progress = frac;
			update();
		}
	}

	[[nodiscard]] double progress() const { return _progress; }
	[[nodiscard]] bool isDragging() const { return _dragging; }

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const double pad = 7.0;
		const double trackW = std::max(1.0, width() - pad * 2.0);
		const double trackH = (_hovered || _dragging) ? 5.0 : 3.6;
		const double cy = height() * 0.5;
		const QRectF bgR(pad, cy - trackH * 0.5, trackW, trackH);

		p.setPen(Qt::NoPen);
		p.setBrush(QColor(255, 255, 255, 36));
		p.drawRoundedRect(bgR, trackH * 0.5, trackH * 0.5);

		const QColor fillCol = _tint.isValid() ? _tint.lighter(135) : Qt::white;
		const double fillW = trackW * _progress;
		if (fillW > 0.5) {
			QLinearGradient g(bgR.left(), 0, bgR.left() + fillW, 0);
			g.setColorAt(0.0, fillCol);
			g.setColorAt(1.0, Qt::white);
			p.setBrush(g);
			p.drawRoundedRect(QRectF(pad, cy - trackH * 0.5, fillW, trackH), trackH * 0.5, trackH * 0.5);
		}

		if (_hovered || _dragging || _progress > 0.002) {
			const double r = _dragging ? 6.5 : (_hovered ? 5.5 : 3.8);
			const QPointF center(pad + fillW, cy);
			if (_hovered || _dragging) {
				QColor glow = fillCol; glow.setAlpha(85);
				p.setBrush(glow);
				p.drawEllipse(center, r + 3.5, r + 3.5);
			}
			p.setBrush(Qt::white);
			p.setPen(Qt::NoPen);
			p.drawEllipse(center, r, r);
		}
	}

	void enterEvent(QEnterEvent *) override { _hovered = true; update(); }
	void leaveEvent(QEvent *) override { _hovered = false; update(); }

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) return;
		_dragging = true;
		_progress = posToFrac(e->position().x());
		update();
		e->accept();
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_dragging) {
			_progress = posToFrac(e->position().x());
			update();
			e->accept();
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && _dragging) {
			_dragging = false;
			_progress = posToFrac(e->position().x());
			update();
			if (_onSeekCommit) _onSeekCommit(_progress);
			e->accept();
		}
	}

private:
	[[nodiscard]] double posToFrac(double x) const {
		const double pad = 7.0;
		const double w = std::max(1.0, double(width()) - pad * 2.0);
		return std::clamp((x - pad) / w, 0.0, 1.0);
	}

	SkinColors _skin;
	QColor _tint;
	Fn<void(double)> _onSeekCommit;
	double _progress = 0.0;
	bool _dragging = false;
	bool _hovered = false;
};

// ============================================================================
// Dotify / Nothing-Style Living Dot-Matrix Hero + Real Blurred Cover Backdrop
// ============================================================================
class HeroVisualizerWidget final : public QWidget {
public:
	explicit HeroVisualizerWidget(QWidget *parent, Fn<void()> onListen, Fn<void(QWidget*)> onTune)
	: QWidget(parent)
	, _onListen(std::move(onListen))
	, _onTune(std::move(onTune)) {
		setFixedHeight(176);
		_smooth.fill(0.05f);

		// Pure white high-contrast pill [ ▶ Слушать ] + circular frosted Tune button
		_listenBtn = new QPushButton(u"  ▶   Слушать"_q, this);
		_listenBtn->setCursor(Qt::PointingHandCursor);
		_listenBtn->setFixedSize(124, 38);
		_listenBtn->setStyleSheet(u"QPushButton { background: #ffffff; color: #070709; border: none; border-radius: 19px; font-size: 13px; font-weight: 800; padding: 0 14px; } QPushButton:hover { background: #e8ecf8; }"_q);
		connect(_listenBtn, &QPushButton::clicked, this, [=] { if (_onListen) _onListen(); });

		_tuneBtn = new VectorIconButton(Glyph::Tune, 38, false, this, /*glassRing=*/true);
		_tuneBtn->setToolTip(u"Настроить настроение и язык волны"_q);
		connect(_tuneBtn, &QPushButton::clicked, this, [=] { if (_onTune) _onTune(_tuneBtn); });
	}

	void setSkin(const SkinColors &c) { _skin = c; update(); }

	void setCover(const QImage &img) {
		_cover = img;
		_blurredBackdrop = img.isNull() ? QImage() : FastBlurImage(img, 8, 2);
		_ambient = img.isNull()
			? QColor(0x9a, 0xa8, 0xff)
			: ExtractDominantColor(img, QColor(0x9a, 0xa8, 0xff));
		update();
	}

	void setTrackMeta(const QString &title, const QString &artist, const QString &badge, const QColor &badgeCol) {
		if (_title == title && _artist == artist && _badge == badge && _badgeColor == badgeCol) return;
		_title = title;
		_artist = artist;
		_badge = badge;
		_badgeColor = badgeCol;
		if (_cover.isNull() && badgeCol.isValid()) {
			_ambient = badgeCol;
		}
		update();
	}

	void setSpectrum(const std::array<float, 24> &bars, bool playing) {
		_playing = playing;
		float energy = 0.0f;
		for (int i = 0; i < 24; ++i) {
			const float target = playing ? bars[i] : 0.04f;
			_smooth[i] = _smooth[i] * 0.62f + target * 0.38f;
			energy += _smooth[i];
		}
		_audioEnergy = _audioEnergy * 0.72f + (energy / 24.0f) * 0.28f;
		_phase += playing ? 0.055 : 0.022;
		if (_tuneBtn) _tuneBtn->stepAnimation();
		update();
	}

	void stepIdle() {
		_phase += 0.022;
		_audioEnergy *= 0.90f;
		if (_tuneBtn) _tuneBtn->stepAnimation();
		update();
	}

	[[nodiscard]] QImage blurredBackdrop() const { return _blurredBackdrop; }
	[[nodiscard]] QColor ambientColor() const { return _ambient; }

protected:
	void resizeEvent(QResizeEvent *) override {
		_listenBtn->move(22, height() - 48);
		_tuneBtn->move(156, height() - 48);
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		const QRectF r = rect();
		const QColor glow = _ambient.isValid() ? _ambient : QColor(0xa5, 0xb4, 0xfc);

		// 1. Real pre-blurred album cover ambient backdrop + soft vignette into obsidian
		QPainterPath clip;
		clip.addRoundedRect(r, 16, 16);
		p.save();
		p.setClipPath(clip);
		p.fillRect(r, QColor(0x09, 0x09, 0x0d));

		if (!_blurredBackdrop.isNull()) {
			p.setOpacity(0.32);
			p.drawImage(r, _blurredBackdrop);
			p.setOpacity(1.0);
		}

		// Soft luminous ambient halo behind the dot-matrix sculpture
		const QPointF blobCenter(r.width() * 0.76, r.height() * 0.48);
		QRadialGradient halo(blobCenter, r.height() * 0.95);
		QColor h1 = glow.lighter(125); h1.setAlpha(int(68 + _audioEnergy * 65));
		QColor h2 = glow; h2.setAlpha(24);
		halo.setColorAt(0.0, h1);
		halo.setColorAt(0.55, h2);
		halo.setColorAt(1.0, Qt::transparent);
		p.fillRect(r, halo);

		// Smooth dark vignette from left and bottom so typography pops with pure contrast
		QLinearGradient vig(r.topLeft(), r.bottomLeft());
		vig.setColorAt(0.0, QColor(7, 7, 10, 45));
		vig.setColorAt(0.65, QColor(7, 7, 10, 125));
		vig.setColorAt(1.0, QColor(7, 7, 10, 235));
		p.fillRect(r, vig);

		// 2. Signature Dotify / Nothing Living Dot-Matrix Organic Metaball Sculpture (60 FPS!)
		const double fieldW = r.width() * 0.42;
		const double fieldX = r.width() - fieldW - 14.0;
		const double fieldY = 10.0;
		const double fieldH = r.height() - 20.0;

		const double pulse = 1.0 + double(_audioEnergy) * 0.55;
		const double c1x = 0.34 + 0.08 * std::sin(_phase * 0.9);
		const double c1y = 0.56 + 0.10 * std::cos(_phase * 0.7);
		const double c2x = 0.68 + 0.09 * std::cos(_phase * 0.65);
		const double c2y = 0.34 + 0.11 * std::sin(_phase * 0.85);
		const double c3x = 0.58 + 0.10 * std::sin(_phase * 1.15 + 1.4);
		const double c3y = 0.68 + 0.09 * std::cos(_phase * 0.95 + 0.8);

		constexpr int cols = 34;
		constexpr int rows = 18;
		const double stepX = fieldW / double(cols);
		const double stepY = fieldH / double(rows);

		p.setPen(Qt::NoPen);
		for (int gy = 0; gy < rows; ++gy) {
			const double ny = (gy + 0.5) / double(rows);
			for (int gx = 0; gx < cols; ++gx) {
				const double nx = (gx + 0.5) / double(cols);
				const double d1 = (nx - c1x) * (nx - c1x) * 1.4 + (ny - c1y) * (ny - c1y);
				const double d2 = (nx - c2x) * (nx - c2x) * 1.4 + (ny - c2y) * (ny - c2y);
				const double d3 = (nx - c3x) * (nx - c3x) * 1.6 + (ny - c3y) * (ny - c3y);

				const double f = (0.048 * pulse) / (d1 + 0.018)
					+ (0.052 * pulse) / (d2 + 0.018)
					+ (0.036 * pulse) / (d3 + 0.022);

				if (f < 1.18) continue;
				const double strength = std::clamp((f - 1.18) / 2.2, 0.0, 1.0);
				const double rad = 1.05 + strength * 2.15;
				const int alpha = int(42 + strength * 213);
				QColor dc = (strength > 0.55)
					? QColor(255, 255, 255, alpha)
					: QColor(
						std::clamp((255 * 2 + glow.red()) / 3, 0, 255),
						std::clamp((255 * 2 + glow.green()) / 3, 0, 255),
						std::clamp((255 * 2 + glow.blue()) / 3, 0, 255),
						alpha);
				p.setBrush(dc);
				p.drawEllipse(QPointF(fieldX + (gx + 0.5) * stepX, fieldY + (gy + 0.5) * stepY), rad, rad);
			}
		}
		p.restore();

		// 3. Time-aware Bold Editorial Typography ("Доброй ночи, это для тебя")
		const int hr = QTime::currentTime().hour();
		QString greet = u"Добрый вечер,"_q;
		if (hr < 6) greet = u"Доброй ночи,"_q;
		else if (hr < 12) greet = u"Доброе утро,"_q;
		else if (hr < 18) greet = u"Добрый день,"_q;

		auto hf = font();
		hf.setPixelSize(29);
		hf.setBold(true);
		hf.setLetterSpacing(QFont::AbsoluteSpacing, -0.5);
		p.setFont(hf);
		p.setPen(Qt::white);
		p.drawText(QRectF(22, 16, r.width() * 0.58, 36), Qt::AlignLeft | Qt::AlignVCenter, greet);

		const QString line2a = u"это для "_q;
		const QString line2b = u"тебя"_q;
		const int w2a = QFontMetrics(hf).horizontalAdvance(line2a);
		p.setPen(Qt::white);
		p.drawText(QRectF(22, 50, w2a + 6, 36), Qt::AlignLeft | Qt::AlignVCenter, line2a);
		p.setPen(QColor(0x90, 0x95, 0xa6));
		p.drawText(QRectF(22 + w2a, 50, 220, 36), Qt::AlignLeft | Qt::AlignVCenter, line2b);

		// Subtitle: current playing track or "Мой вкус · Моя волна"
		auto sf = font();
		sf.setPixelSize(12.5);
		sf.setWeight(QFont::Medium);
		p.setFont(sf);
		p.setPen(QColor(0x94, 0x99, 0xab));
		const QString sub = _title.isEmpty()
			? u"Мой вкус · персональная волна и живой поиск"_q
			: (_playing ? u"Сейчас играет: %1 — %2"_q.arg(_artist, _title) : u"На паузе: %1 — %2"_q.arg(_artist, _title));
		p.drawText(QRectF(22, 92, r.width() * 0.54, 22), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(sf).elidedText(sub, Qt::ElideRight, int(r.width() * 0.54)));
	}

private:
	Fn<void()> _onListen;
	Fn<void(QWidget*)> _onTune;
	QPushButton *_listenBtn = nullptr;
	VectorIconButton *_tuneBtn = nullptr;
	SkinColors _skin;
	QImage _cover;
	QImage _blurredBackdrop;
	QColor _ambient;
	QString _title;
	QString _artist;
	QString _badge;
	QColor _badgeColor;
	std::array<float, 24> _smooth{};
	float _audioEnergy = 0.0f;
	double _phase = 0.0;
	bool _playing = false;
};

// ============================================================================
// Dot-Matrix Halftone Mosaic Vibe Card ("Для вас", "Открытия", "Новые имена", "По треку")
// ============================================================================
class VibeMosaicCard final : public QWidget {
public:
	VibeMosaicCard(
			const QString &title,
			const QString &subtitle,
			QColor c1,
			QColor c2,
			QColor c3,
			Fn<void()> onClick,
			QWidget *parent = nullptr)
	: QWidget(parent)
	, _title(title)
	, _subtitle(subtitle)
	, _c1(c1)
	, _c2(c2)
	, _c3(c3)
	, _onClick(std::move(onClick)) {
		setCursor(Qt::PointingHandCursor);
		setFixedHeight(148);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	}

	void setSubtitle(const QString &s) {
		if (_subtitle != s) { _subtitle = s; update(); }
	}

	void setMosaicImages(const std::vector<QImage> &imgs) {
		_imgs = imgs;
		rebuildDotMosaic();
		update();
	}

	void stepAnimation() {
		const float target = _hovered ? 1.0f : 0.0f;
		const float next = _hoverT + (target - _hoverT) * 0.24f;
		if (std::abs(next - _hoverT) > 0.004f) {
			_hoverT = next;
			update();
		} else if (_hoverT != target) {
			_hoverT = target;
			update();
		}
	}

protected:
	void enterEvent(QEnterEvent *) override { _hovered = true; update(); }
	void leaveEvent(QEvent *) override { _hovered = false; update(); }
	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && _onClick) _onClick();
	}

	void paintEvent(QPaintEvent *) override {
		if (_mosaicCache.isNull()) rebuildDotMosaic();

		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		const QRectF artR(0, 2.0 - _hoverT * 2.0, width(), 98);
		QPainterPath clip;
		clip.addRoundedRect(artR, 12, 12);
		p.save();
		p.setClipPath(clip);
		p.fillRect(artR, QColor(0x0c, 0x0d, 0x12));

		// Subtle hover zoom on the pre-rendered dot-matrix halftone mosaic (zero per-frame dot loops!)
		const double zoom = 1.0 + _hoverT * 0.06;
		const QRectF drawR(
			artR.center().x() - artR.width() * 0.5 * zoom,
			artR.center().y() - artR.height() * 0.5 * zoom,
			artR.width() * zoom,
			artR.height() * zoom);
		p.drawPixmap(drawR.toRect(), _mosaicCache);

		// Subtle glass sheen & bottom scrim
		QLinearGradient scrim(artR.topLeft(), artR.bottomLeft());
		scrim.setColorAt(0.0, QColor(255, 255, 255, int(10 + _hoverT * 18)));
		scrim.setColorAt(0.6, Qt::transparent);
		scrim.setColorAt(1.0, QColor(0, 0, 0, 125));
		p.fillRect(artR, scrim);
		p.restore();

		// Crisp luminous rim on hover
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(QColor(255, 255, 255, int(20 + _hoverT * 75)), 1.0));
		p.drawRoundedRect(artR.adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);

		// Smoothly fading white Play circle on hover
		if (_hoverT > 0.04f) {
			const double pr = 15.0;
			const QPointF pc(artR.right() - 22.0, artR.bottom() - 22.0 + (1.0 - _hoverT) * 6.0);
			p.setOpacity(_hoverT);
			p.setPen(Qt::NoPen);
			p.setBrush(Qt::white);
			p.drawEllipse(pc, pr, pr);
			DrawGlyph(p, Glyph::Play, QRectF(pc.x() - 9, pc.y() - 9, 18, 18), QColor(0x07, 0x07, 0x09));
			p.setOpacity(1.0);
		}

		// Title + Artist preview subtitle
		auto tf = font();
		tf.setPixelSize(13.5);
		tf.setBold(true);
		p.setFont(tf);
		p.setPen(Qt::white);
		p.drawText(QRectF(2, 106, width() - 4, 19), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(tf).elidedText(_title, Qt::ElideRight, width() - 4));

		auto sf = font();
		sf.setPixelSize(11);
		p.setFont(sf);
		p.setPen(QColor(0x88, 0x8d, 0x9c));
		p.drawText(QRectF(2, 126, width() - 4, 18), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(sf).elidedText(_subtitle, Qt::ElideRight, width() - 4));
	}

private:
	void rebuildDotMosaic() {
		// Pre-render Nothing/Dotify 3-strip LED halftone dot-matrix mosaic ONCE -> 60 FPS hover!
		constexpr int W = 216;
		constexpr int H = 104;
		QImage src(W, H, QImage::Format_RGB32);
		QPainter sp(&src);
		const int stripW = W / 3;
		const QColor cols[3] = { _c1, _c2, _c3 };
		for (int i = 0; i < 3; ++i) {
			const QRect sr(i * stripW, 0, (i == 2 ? W - i * stripW : stripW), H);
			if (i < int(_imgs.size()) && !_imgs[i].isNull()) {
				const QImage sc = _imgs[i].scaled(sr.size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
				sp.drawImage(sr, sc, QRect((sc.width() - sr.width()) / 2, (sc.height() - sr.height()) / 2, sr.width(), sr.height()));
			} else {
				QLinearGradient g(sr.topLeft(), sr.bottomRight());
				g.setColorAt(0.0, cols[i].lighter(120));
				g.setColorAt(0.55, cols[i].darker(145));
				g.setColorAt(1.0, QColor(0x10, 0x11, 0x16));
				sp.fillRect(sr, g);
				// Add a luminous soft orb so even default mosaics look rich & organic
				QRadialGradient orb(sr.center() + QPoint((i - 1) * 8, (i % 2 ? -10 : 12)), sr.width() * 0.85);
				orb.setColorAt(0.0, cols[i].lighter(165));
				orb.setColorAt(1.0, Qt::transparent);
				sp.fillRect(sr, orb);
			}
		}
		sp.end();

		QImage out(W, H, QImage::Format_ARGB32_Premultiplied);
		out.fill(QColor(0x09, 0x09, 0x0d));
		QPainter dp(&out);
		dp.setRenderHint(QPainter::Antialiasing, true);
		dp.setPen(Qt::NoPen);

		constexpr int step = 6;
		for (int y = step / 2; y < H; y += step) {
			for (int x = step / 2; x < W; x += step) {
				const QColor c(src.pixel(x, y));
				const double lum = (0.299 * c.red() + 0.587 * c.green() + 0.114 * c.blue()) / 255.0;
				const double r = 0.75 + lum * 2.15;
				dp.setBrush(c.lighter(int(108 + lum * 35)));
				dp.drawEllipse(QPointF(x, y), r, r);
			}
		}
		_mosaicCache = QPixmap::fromImage(out);
	}

	QString _title;
	QString _subtitle;
	QColor _c1, _c2, _c3;
	Fn<void()> _onClick;
	std::vector<QImage> _imgs;
	QPixmap _mosaicCache;
	bool _hovered = false;
	float _hoverT = 0.0f;
};

// ============================================================================
// Floating Frosted-Glass Bottom Player Dock (Real Pre-Blurred Cover Backdrop!)
// ============================================================================
class GlassDockBar final : public QWidget {
public:
	explicit GlassDockBar(QWidget *parent = nullptr) : QWidget(parent) {
		setFixedHeight(72);
	}

	void setBackdrop(const QImage &blurred, const QColor &tint) {
		_blurred = blurred;
		_tint = tint;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);

		QPainterPath path;
		path.addRoundedRect(r, 18, 18);
		p.save();
		p.setClipPath(path);
		p.fillRect(r, QColor(0x11, 0x12, 0x18, 240));
		if (!_blurred.isNull()) {
			p.setOpacity(0.36);
			p.drawImage(r, _blurred);
			p.setOpacity(1.0);
		}
		if (_tint.isValid()) {
			QLinearGradient g(r.topLeft(), r.topRight());
			QColor t = _tint; t.setAlpha(42);
			g.setColorAt(0.0, t);
			g.setColorAt(0.45, QColor(14, 15, 22, 175));
			g.setColorAt(1.0, QColor(14, 15, 22, 205));
			p.fillRect(r, g);
		}
		// Frosted glass top specular highlight
		QLinearGradient shine(r.topLeft(), QPointF(r.left(), r.top() + 26));
		shine.setColorAt(0.0, QColor(255, 255, 255, 22));
		shine.setColorAt(1.0, Qt::transparent);
		p.fillRect(QRectF(r.left(), r.top(), r.width(), 26), shine);
		p.restore();

		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(QColor(255, 255, 255, 26), 1.0));
		p.drawRoundedRect(r, 18, 18);
	}

private:
	QImage _blurred;
	QColor _tint;
};

struct TelegramTrackRef {
	DocumentData *doc = nullptr;
	FullMsgId fullId;
	QString title;
	QString artist;
	int durationSec = 0;
};

struct CatalogTrackRef {
	TrackSource source = TrackSource::WebLink; // SoundCloud, YandexMusic, WebLink (Deezer)
	QString id;
	QString title;
	QString artist;
	QString artistId;
	QString album;
	int durationSec = 0;
	QString previewUrl;
	QString coverUrl;
	QString externalUrl;
	QString trackAuthorization; // SoundCloud v2 media stream auth token
};

class LeftClickPlayFilter final : public QObject {
public:
	LeftClickPlayFilter(QListWidget *list, Fn<void()> onPlay)
	: QObject(list)
	, _list(list)
	, _onPlay(std::move(onPlay)) {
		if (_list && _list->viewport()) {
			_list->viewport()->installEventFilter(this);
		}
	}

protected:
	bool eventFilter(QObject *watched, QEvent *ev) override {
		if (_list && watched == _list->viewport() && ev->type() == QEvent::MouseButtonRelease) {
			auto *me = static_cast<QMouseEvent*>(ev);
			if (me->button() == Qt::LeftButton) {
				const auto idx = _list->indexAt(me->pos());
				if (idx.isValid()) {
					_list->setCurrentIndex(idx);
					if (_onPlay) _onPlay();
				}
			}
		}
		return QObject::eventFilter(watched, ev);
	}

private:
	QListWidget *_list = nullptr;
	Fn<void()> _onPlay;
};

// ============================================================================
// Dotify-Grade In-Telegram xogram Music Hub
// ============================================================================
class MusicHubWidget final : public Ui::RpWidget {
public:
	MusicHubWidget(QWidget *parent, int initialTab, const QString &importXgplPath)
	: Ui::RpWidget(parent) {
		Init();
		LocalMusicStateDb::Instance().ensureOpen(MusicStateDbPath());
		_net = new QNetworkAccessManager(this);
		_proxyNet = new QNetworkAccessManager(this);
		_proxyMgr = new MusicProxyManager(this);
		_proxyMgr->setCachePath(QFileInfo(MusicCacheDir()).absolutePath() + u"/proxy_pool.json"_q);
		_proxyMgr->setOnPoolChanged([=] {
			_proxyMgr->applyTo(_proxyNet);
			if (_proxyStatusLbl) _proxyStatusLbl->setText(_proxyMgr->statusText());
		});
		_proxyMgr->configure(Current().proxyMode, Current().customProxyUrl);
		_proxyMgr->applyTo(_proxyNet);
		_ytDlpPath = QStandardPaths::findExecutable(u"yt-dlp"_q);

		_api = new MusicApiClient(_net, this);
		_api->configure(Current().apiBaseUrl, Current().apiKey);
		_trackDelegate = new TrackRowDelegate(&_coverPixmaps, this);

		_searchDebounceTimer.setSingleShot(true);
		_searchDebounceTimer.setInterval(220);
		connect(&_searchDebounceTimer, &QTimer::timeout, this, [=] {
			if (_searchEdit) runUnifiedSearch(_searchEdit->text().trimmed());
		});

		auto *wrap = new QVBoxLayout(this);
		wrap->setContentsMargins(0, 0, 0, 0);
		wrap->setSpacing(0);

		auto *root = new QFrame(this);
		root->setObjectName(u"RootCanvas"_q);
		wrap->addWidget(root);

		auto *rootLay = new QHBoxLayout(root);
		rootLay->setContentsMargins(0, 0, 0, 0);
		rootLay->setSpacing(0);

		// --- ULTRA-SLIM 58px LEFT VECTOR RAIL (Zero redundant search icon!) ---
		auto *rail = new QFrame(root);
		rail->setObjectName(u"LeftRail"_q);
		rail->setFixedWidth(58);
		auto *rl = new QVBoxLayout(rail);
		rl->setContentsMargins(8, 14, 8, 14);
		rl->setSpacing(8);
		rl->setAlignment(Qt::AlignHCenter);

		auto *logoBtn = new VectorIconButton(Glyph::Logo, 40, false, rail);
		logoBtn->setToolTip(u"xogram Music · Моя волна"_q);
		connect(logoBtn, &QPushButton::clicked, this, [=] { switchTab(0); clearSearchAndShowHome(); });
		rl->addWidget(logoBtn);
		_animButtons.push_back(logoBtn);
		rl->addSpacing(8);

		auto *navGroup = new QButtonGroup(this);
		navGroup->setExclusive(true);
		struct RailSpec { Glyph glyph; QString tip; int page; };
		const std::vector<RailSpec> railItems = {
			{ Glyph::Home, u"Главная · Для тебя"_q, 0 },
			{ Glyph::Artist, u"Артист"_q, 1 },
			{ Glyph::Library, u"Плейлисты и перенос"_q, 2 },
			{ Glyph::Eq, u"Эквалайзер и эффекты"_q, 3 },
			{ Glyph::Settings, u"Источники, прокси и аккаунты"_q, 4 },
		};
		for (int i = 0; i < int(railItems.size()); ++i) {
			if (i == 3) rl->addStretch(1);
			auto *btn = new VectorIconButton(railItems[i].glyph, 40, false, rail);
			btn->setCheckable(true);
			btn->setToolTip(railItems[i].tip);
			navGroup->addButton(btn, i);
			connect(btn, &QPushButton::clicked, this, [=, page = railItems[i].page] {
				switchTab(page);
				if (page == 0) clearSearchAndShowHome();
			});
			rl->addWidget(btn);
			_navBtns.push_back(btn);
			_animButtons.push_back(btn);
		}
		rootLay->addWidget(rail);

		// --- RIGHT MAIN STAGE (Top Glass Search/Close Bar + Stacked Pages + STATIC Frosted Glass Dock) ---
		auto *stageWrap = new QVBoxLayout();
		stageWrap->setContentsMargins(18, 12, 18, 12);
		stageWrap->setSpacing(10);

		// Minimal Floating Header: Pill Search Bar + Live Background Status + Close-to-BG button
		auto *topBar = new QHBoxLayout();
		topBar->setSpacing(8);

		_searchEdit = new QLineEdit(root);
		_searchEdit->setObjectName(u"SearchBar"_q);
		_searchEdit->setFixedHeight(38);
		_searchEdit->setClearButtonEnabled(true);
		_searchEdit->setPlaceholderText(u"Поиск треков, артистов, альбомов или по тексту (Яндекс · VK · SC · iTunes · TG)…"_q);
		connect(_searchEdit, &QLineEdit::textChanged, this, [=](const QString &txt) {
			const bool hasQuery = !txt.trimmed().isEmpty();
			if (hasQuery && _stack && _stack->currentIndex() != 0) {
				switchTab(0);
			}
			updateHomeVsSearchMode(hasQuery);
			if (!hasQuery) {
				_searchDebounceTimer.stop();
				runUnifiedSearch(QString());
			} else {
				_searchDebounceTimer.start();
			}
		});
		connect(_searchEdit, &QLineEdit::returnPressed, this, [=] {
			_searchDebounceTimer.stop();
			if (_stack && _stack->currentIndex() != 0) switchTab(0);
			updateHomeVsSearchMode(!_searchEdit->text().trimmed().isEmpty());
			runUnifiedSearch(_searchEdit->text().trimmed());
		});
		topBar->addWidget(_searchEdit, 1);

		_bgStatusLbl = new QLabel(u"● В фоне"_q, root);
		_bgStatusLbl->setStyleSheet(u"font-size: 11px; color: #8a8f9e; padding: 4px 10px; background: rgba(255,255,255,0.05); border-radius: 11px;"_q);
		topBar->addWidget(_bgStatusLbl);

		auto *closeBtn = new VectorIconButton(Glyph::Close, 34, false, root);
		closeBtn->setToolTip(u"Свернуть в фон (музыка и радио продолжат играть)"_q);
		connect(closeBtn, &QPushButton::clicked, this, [=] {
			if (_onRequestClose) _onRequestClose();
		});
		topBar->addWidget(closeBtn);
		_animButtons.push_back(closeBtn);
		stageWrap->addLayout(topBar);

		_stack = new QStackedWidget(root);
		_stack->addWidget(buildMainTab());
		_stack->addWidget(buildArtistTab());
		_stack->addWidget(buildPlaylistsTab());
		_stack->addWidget(buildEqTab());
		_stack->addWidget(buildServicesTab());
		stageWrap->addWidget(_stack, 1);

		// --- STATIC FLOATING FROSTED-GLASS BOTTOM DOCK (Locked pixel center regardless of title length!) ---
		_dockBar = new GlassDockBar(root);
		auto *bl = new QHBoxLayout(_dockBar);
		bl->setContentsMargins(14, 10, 14, 10);
		bl->setSpacing(10);

		// LEFT WING: STRICT FIXED WIDTH (256px) so center transport NEVER moves!
		auto *leftWing = new QWidget(_dockBar);
		leftWing->setFixedWidth(256);
		auto *lwl = new QHBoxLayout(leftWing);
		lwl->setContentsMargins(0, 0, 0, 0);
		lwl->setSpacing(10);

		_dockCoverLbl = new QLabel(u"♫"_q, leftWing);
		_dockCoverLbl->setFixedSize(46, 46);
		_dockCoverLbl->setAlignment(Qt::AlignCenter);
		_dockCoverLbl->setStyleSheet(u"font-size: 18px; font-weight: 700; background: rgba(255,255,255,0.08); border-radius: 10px; color: #ffffff;"_q);
		lwl->addWidget(_dockCoverLbl);

		auto *dockMeta = new QVBoxLayout();
		dockMeta->setSpacing(2);
		_dockTitleLbl = new QLabel(u"Нет трека"_q, leftWing);
		_dockTitleLbl->setStyleSheet(u"font-size: 13px; font-weight: 700; color: #ffffff;"_q);
		_dockTitleLbl->setFixedWidth(196);
		_dockArtistLbl = new QLabel(u"Выбери трек или волну"_q, leftWing);
		_dockArtistLbl->setObjectName(u"Muted"_q);
		_dockArtistLbl->setFixedWidth(196);
		dockMeta->addWidget(_dockTitleLbl);
		dockMeta->addWidget(_dockArtistLbl);
		lwl->addLayout(dockMeta);
		bl->addWidget(leftWing);

		// CENTER WING: MATHEMATICALLY LOCKED TO EXACT CENTER (stretch=1)
		auto *centerCol = new QVBoxLayout();
		centerCol->setSpacing(3);
		auto *ctrlRow = new QHBoxLayout();
		ctrlRow->setSpacing(12);
		ctrlRow->addStretch(1);

		auto *prevBtn = new VectorIconButton(Glyph::Prev, 30, false, _dockBar);
		connect(prevBtn, &QPushButton::clicked, this, [=] { playPrevious(); });
		_animButtons.push_back(prevBtn);

		_playVecBtn = new VectorIconButton(Glyph::Play, 36, true, _dockBar);
		connect(_playVecBtn, &QPushButton::clicked, this, [=] { togglePlayPause(); });
		_animButtons.push_back(_playVecBtn);

		auto *nextBtn = new VectorIconButton(Glyph::Next, 30, false, _dockBar);
		connect(nextBtn, &QPushButton::clicked, this, [=] { playNext(); });
		_animButtons.push_back(nextBtn);

		ctrlRow->addWidget(prevBtn);
		ctrlRow->addWidget(_playVecBtn);
		ctrlRow->addWidget(nextBtn);
		ctrlRow->addStretch(1);
		centerCol->addLayout(ctrlRow);

		auto *seekRow = new QHBoxLayout();
		seekRow->setSpacing(8);
		_posLbl = new QLabel(u"0:00"_q, _dockBar);
		_posLbl->setObjectName(u"Muted"_q);
		_posLbl->setFixedWidth(36);
		_posLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

		_seekBar = new ClickSeekBar(_dockBar, [=](double frac) {
			if (_mode == Mode::LocalEq) {
				if (!_currentLocalTrack.localPath.isEmpty() && _totalDurSec > 0.5) {
					const double targetSec = std::clamp(frac, 0.0, 0.995) * _totalDurSec;
					_currentPosSec = targetSec;
					_posLbl->setText(FormatSec(int(std::floor(targetSec))));
					_seekBar->setProgress(frac);
					startLocalTrack(_currentLocalTrack, targetSec);
				}
			} else if (_mode == Mode::TelegramLive) {
				::Media::Player::instance()->finishSeeking(AudioMsgId::Type::Song, frac);
			}
		});

		_durLbl = new QLabel(u"0:00"_q, _dockBar);
		_durLbl->setObjectName(u"Muted"_q);
		_durLbl->setFixedWidth(36);
		seekRow->addWidget(_posLbl);
		seekRow->addWidget(_seekBar, 1);
		seekRow->addWidget(_durLbl);
		centerCol->addLayout(seekRow);
		bl->addLayout(centerCol, 1);

		// RIGHT WING: SYMMETRIC STRICT FIXED WIDTH (256px) -> center stays 100% STATIC!
		auto *rightWing = new QWidget(_dockBar);
		rightWing->setFixedWidth(256);
		auto *rwl = new QHBoxLayout(rightWing);
		rwl->setContentsMargins(0, 0, 0, 0);
		rwl->setSpacing(4);
		rwl->addStretch(1);

		_dockQualityLbl = new QLabel(u"48kHz"_q, rightWing);
		_dockQualityLbl->setFixedHeight(20);
		_dockQualityLbl->setAlignment(Qt::AlignCenter);
		_dockQualityLbl->setStyleSheet(u"font-size: 9.5px; font-weight: 700; color: #a5b4fc; background: rgba(99,102,241,0.18); border: 1px solid rgba(165,180,252,0.22); padding: 0px 7px; border-radius: 9px;"_q);
		_dockQualityLbl->setVisible(false);
		rwl->addWidget(_dockQualityLbl, 0, Qt::AlignVCenter);

		auto *dockLyrBtn = new VectorIconButton(Glyph::Lyrics, 30, false, rightWing);
		dockLyrBtn->setToolTip(u"Текст песни (LRCLIB)"_q);
		connect(dockLyrBtn, &QPushButton::clicked, this, [=] { openLyricsForSelectedOrCurrent(); });
		rwl->addWidget(dockLyrBtn);
		_animButtons.push_back(dockLyrBtn);

		auto *dockDislikeBtn = new VectorIconButton(Glyph::Dislike, 30, false, rightWing);
		dockDislikeBtn->setToolTip(u"Дизлайк: убрать артиста из очереди"_q);
		connect(dockDislikeBtn, &QPushButton::clicked, this, [=] { dislikeCurrentTrack(); });
		rwl->addWidget(dockDislikeBtn);
		_animButtons.push_back(dockDislikeBtn);

		auto *dockRadioBtn = new VectorIconButton(Glyph::Radio, 30, false, rightWing);
		dockRadioBtn->setToolTip(u"Радио по текущему треку"_q);
		connect(dockRadioBtn, &QPushButton::clicked, this, [=] { startTrackRadioFromSelected(); });
		rwl->addWidget(dockRadioBtn);
		_animButtons.push_back(dockRadioBtn);

		auto *dlNowBtn = new VectorIconButton(Glyph::Download, 30, false, rightWing);
		dlNowBtn->setToolTip(u"Сохранить трек на диск"_q);
		connect(dlNowBtn, &QPushButton::clicked, this, [=] { downloadActiveTrack(); });
		rwl->addWidget(dlNowBtn);
		_animButtons.push_back(dlNowBtn);

		auto *pinNowBtn = new VectorIconButton(Glyph::Pin, 30, false, rightWing);
		pinNowBtn->setToolTip(u"Закрепить играющий трек в профиль Telegram"_q);
		connect(pinNowBtn, &QPushButton::clicked, this, [=] { pinActiveTrackToProfile(); });
		rwl->addWidget(pinNowBtn);
		_animButtons.push_back(pinNowBtn);

		bl->addWidget(rightWing);
		stageWrap->addWidget(_dockBar);
		rootLay->addLayout(stageWrap, 1);

		// Subscribe LIVE to Telegram's native Media::Player::instance() (stays alive in background!)
		const auto mp = ::Media::Player::instance();
		mp->updatedNotifier(
		) | rpl::on_next([=](const ::Media::Player::TrackState &state) {
			if (state.id.type() == AudioMsgId::Type::Song) {
				syncFromTelegramPlayer();
			}
		}, _lifetime);
		mp->trackChanged(
		) | rpl::on_next([=](AudioMsgId::Type type) {
			if (type == AudioMsgId::Type::Song) {
				syncFromTelegramPlayer();
			}
		}, _lifetime);
		mp->tracksFinished(
		) | rpl::on_next([=](AudioMsgId::Type type) {
			if (type == AudioMsgId::Type::Song) {
				if (!_activeCanonical.title.isEmpty()) {
					LocalMusicStateDb::Instance().recordCompletion(_activeCanonical.artists, _activeCanonical.title);
				}
				if (_waveManager.isRadioActive() && _waveManager.hasNext()) {
					if (const auto *nxt = _waveManager.advance()) {
						resolveAndPlayCanonicalTrack(nxt->meta, false);
						refillWaveQueueIfNeeded();
						updateSidebarQueueInfo();
					}
				} else if (_waveActive) {
					advanceWave();
				}
			}
		}, _lifetime);

		// Adaptive timer: 30ms (~33 FPS smooth animations) when visible, 250ms in background (0% UI cost!)
		_tickTimer.setInterval(30);
		connect(&_tickTimer, &QTimer::timeout, this, [=] { onTick(); });
		_tickTimer.start();

		if (!importXgplPath.isEmpty()) {
			importXgplAndOpen(importXgplPath, initialTab);
		}

		applySkin();
		_vkMatchedIdx.clear();
		for (int i = 0; i < int(Current().vkLibrary.size()); ++i) _vkMatchedIdx.push_back(i);
		refreshCombinedList();
		refreshPlaylists();
		syncEqUi();
		rebuildServicesUi();
		syncFromTelegramPlayer();
		switchTab(initialTab);
		searchTelegramMusic(QString());
		setMinimumHeight(680);
	}

	~MusicHubWidget() override {
		_tickTimer.stop();
		_localAudio.reset();
		if (_ytDlpProc) {
			_ytDlpProc->kill();
			_ytDlpProc->deleteLater();
			_ytDlpProc = nullptr;
		}
		_accountWebview.reset();
		if (_oauthServer) _oauthServer->close();
	}

	void setCloseCallback(Fn<void()> cb) {
		_onRequestClose = std::move(cb);
	}

	void onWindowShown() {
		_windowOpen = true;
		_tickTimer.setInterval(30);
		applySkin();
		syncFromTelegramPlayer();
		updateSidebarQueueInfo();
	}

	void onWindowHidden() {
		_windowOpen = false;
		// Keep music & wave running smoothly in background with minimal 250ms polling!
		_tickTimer.setInterval(250);
	}

	void importXgplAndOpen(const QString &importXgplPath, int &tab) {
		if (!importXgplPath.isEmpty() && QFileInfo::exists(importXgplPath)) {
			MusicPlaylist imported;
			QString err;
			if (ImportPortablePlaylistFile(importXgplPath, &imported, &err)) {
				_selectedPlaylist = int(Current().playlists.size()) - 1;
				refreshPlaylists();
				tab = 2;
			}
		}
	}

	void openTab(int tab) {
		switchTab(tab);
	}

private:
	enum class Mode { TelegramLive, LocalEq };

	struct UnifiedRow {
		enum class Kind {
			Telegram,
			Vk,
			ApiTrack,
			ApiArtist,
			ApiAlbum,
			ApiPlaylist,
			SoundCloud,
			Yandex,
			Audius,
			Catalog,
			Local,
		};
		Kind kind = Kind::Telegram;
		int index = -1;
	};

	void setPlayIcon(bool playing) {
		if (_playVecBtn) _playVecBtn->setGlyph(playing ? Glyph::Pause : Glyph::Play);
	}

	void setQualityBadge(const QString &label) {
		if (!_dockLoading) {
			_lastShownQuality = label;
		}
		if (!_dockQualityLbl) return;
		if (label.isEmpty()) {
			_dockQualityLbl->setVisible(false);
		} else {
			_dockQualityLbl->setText(label);
			_dockQualityLbl->setVisible(true);
		}
	}

	void applySkin() {
		const auto colors = ResolveSkinColors(Current().eq.playerSkin);
		setStyleSheet(HubStyleSheet(colors));
		if (_hero) _hero->setSkin(colors);
		if (_seekBar) _seekBar->setSkin(colors);
		if (_trackDelegate) _trackDelegate->setSkin(colors);
		if (_trackList) _trackList->viewport()->update();
		if (_artistTracksList) _artistTracksList->viewport()->update();
		if (_plTracksList) _plTracksList->viewport()->update();
	}

	void updateSidebarQueueInfo() {
		if (!_bgStatusLbl) return;
		if (_dockLoading) {
			_bgStatusLbl->setText(u"◌ Загрузка…"_q);
			_bgStatusLbl->setStyleSheet(u"font-size: 11px; color: #a5b4fc; font-weight: 600; padding: 4px 10px; background: rgba(99,102,241,0.16); border-radius: 11px;"_q);
			return;
		}
		const bool playing = (_mode == Mode::TelegramLive) ? _tgPlaying : _localPlaying;
		if (_waveManager.isRadioActive()) {
			_bgStatusLbl->setText(u"● Волна · %1 в очереди"_q.arg(_waveManager.upcomingCount()));
			_bgStatusLbl->setStyleSheet(u"font-size: 11px; color: #4ade80; font-weight: 600; padding: 4px 10px; background: rgba(74,222,128,0.12); border-radius: 11px;"_q);
		} else if (playing) {
			_bgStatusLbl->setText(u"● Играет в фоне"_q);
			_bgStatusLbl->setStyleSheet(u"font-size: 11px; color: #4ade80; font-weight: 600; padding: 4px 10px; background: rgba(74,222,128,0.12); border-radius: 11px;"_q);
		} else {
			_bgStatusLbl->setText(u"○ Готов · фон"_q);
			_bgStatusLbl->setStyleSheet(u"font-size: 11px; color: #8a8f9e; padding: 4px 10px; background: rgba(255,255,255,0.05); border-radius: 11px;"_q);
		}
	}

	void setDockLoading(const QString &subtitle = QString(), const QString &badge = u"···"_q) {
		if (!_dockLoading) {
			const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
			_loadingPrevTgDoc = cur.audio();
			_dockLoadingDots = 3;
			_dockLoadAnimClock.restart();
		}
		_dockLoading = true;
		_dockLoadingSub = subtitle;
		if (_dockTitleLbl) {
			_dockTitleLbl->setStyleSheet(u"font-size: 13px; font-weight: 700; color: #c7d2fe;"_q);
			_dockTitleLbl->setText(u"Загрузка"_q + QString(std::clamp(_dockLoadingDots, 1, 3), QLatin1Char('.')));
			_dockTitleLbl->setToolTip(subtitle.isEmpty() ? u"Загрузка..."_q : (u"Загрузка: "_q + subtitle));
		}
		if (_dockArtistLbl) {
			const QString rawSub = subtitle.isEmpty() ? u"Подготавливаем трек…"_q : subtitle;
			_dockArtistLbl->setText(QFontMetrics(_dockArtistLbl->font()).elidedText(rawSub, Qt::ElideRight, 192));
			_dockArtistLbl->setToolTip(rawSub);
		}
		setQualityBadge(badge);
		updateSidebarQueueInfo();
	}

	void updateDockLoadingFrame() {
		if (!_dockLoading || !_dockTitleLbl) return;
		if (_dockLoadAnimClock.isValid() && _dockLoadAnimClock.elapsed() < 280) return;
		_dockLoadAnimClock.restart();
		_dockLoadingDots = (_dockLoadingDots % 3) + 1;
		_dockTitleLbl->setText(u"Загрузка"_q + QString(_dockLoadingDots, QLatin1Char('.')));
	}

	void clearDockLoading(bool restorePrevious = false) {
		if (!_dockLoading && !restorePrevious) return;
		_dockLoading = false;
		_loadingPrevTgDoc = nullptr;
		_dockLoadingSub.clear();
		if (_dockTitleLbl) {
			_dockTitleLbl->setStyleSheet(u"font-size: 13px; font-weight: 700; color: #ffffff;"_q);
		}
		if (restorePrevious) {
			setQualityBadge(_lastShownQuality);
			updateDockNowPlaying(_lastShownTitle, _lastShownArtist, _lastShownPlaying);
		} else {
			updateSidebarQueueInfo();
		}
	}

	void updateDockNowPlaying(const QString &title, const QString &artist, bool playing) {
		_lastShownTitle = title;
		_lastShownArtist = artist;
		_lastShownPlaying = playing;
		if (_dockLoading) {
			setPlayIcon(playing);
			return;
		}
		if (_dockTitleLbl) {
			_dockTitleLbl->setStyleSheet(u"font-size: 13px; font-weight: 700; color: #ffffff;"_q);
			const QString rawT = title.isEmpty() ? u"Нет трека"_q : title;
			_dockTitleLbl->setText(QFontMetrics(_dockTitleLbl->font()).elidedText(rawT, Qt::ElideRight, 192));
			_dockTitleLbl->setToolTip(rawT);
		}
		if (_dockArtistLbl) {
			const QString rawA = artist.isEmpty() ? u"Выбери трек или волну"_q : artist;
			_dockArtistLbl->setText(QFontMetrics(_dockArtistLbl->font()).elidedText(rawA, Qt::ElideRight, 192));
			_dockArtistLbl->setToolTip(rawA);
		}
		setPlayIcon(playing);
		updateSidebarQueueInfo();
	}

	void setDockCover(const QImage &img) {
		if (_dockBar) {
			_dockBar->setBackdrop(_hero ? _hero->blurredBackdrop() : QImage(), _hero ? _hero->ambientColor() : QColor());
		}
		if (_seekBar && _hero) {
			_seekBar->setAccent(_hero->ambientColor());
		}
		if (!_dockCoverLbl) return;
		if (img.isNull()) {
			_dockCoverLbl->setPixmap(QPixmap());
			_dockCoverLbl->setText(u"♫"_q);
			return;
		}
		_dockCoverLbl->setText(QString());
		_dockCoverLbl->setPixmap(MakeRoundedCoverPixmap(img, 46, 10));
	}

	// Async LRU Cover Art Cache with FIFO pending queue (loads ALL covers reliably, never drops after 10!)
	void requestCoverArt(const QString &url) {
		if (url.isEmpty() || _coverPixmaps.contains(url) || _coverInFlight.contains(url) || _coverQueuedSet.contains(url)) {
			return;
		}
		if (_coverPending.size() < 240) {
			_coverPending.enqueue(url);
			_coverQueuedSet.insert(url);
		}
		pumpCoverQueue();
	}

	void pumpCoverQueue() {
		while (_coverInFlight.size() < 10 && !_coverPending.isEmpty()) {
			const QString url = _coverPending.dequeue();
			_coverQueuedSet.remove(url);
			if (_coverPixmaps.contains(url) || _coverInFlight.contains(url)) continue;
			if (_coverPixmaps.size() > 260) {
				_coverPixmaps.clear();
			}
			_coverInFlight.insert(url);
			QNetworkRequest req((QUrl(url)));
			req.setTransferTimeout(5000);
			req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
			auto *rep = _net->get(req);
			const auto weak = QPointer<MusicHubWidget>(this);
			connect(rep, &QNetworkReply::finished, this, [=] {
				rep->deleteLater();
				if (!weak) return;
				weak->_coverInFlight.remove(url);
				if (rep->error() == QNetworkReply::NoError) {
					QImage img;
					if (img.loadFromData(rep->readAll())) {
						weak->_coverPixmaps.insert(url, MakeRoundedCoverPixmap(img, 44, 9));
						if (weak->_recentMosaicImages.size() < 12) {
							weak->_recentMosaicImages.push_back(img.scaled(96, 96, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
							weak->updateVibeMosaics();
						}
						if (weak->_trackList) weak->_trackList->viewport()->update();
						if (weak->_artistTracksList) weak->_artistTracksList->viewport()->update();
						if (weak->_plTracksList) weak->_plTracksList->viewport()->update();
					}
				}
				weak->pumpCoverQueue();
			});
		}
	}

	void autoLookupCoverForPlayingTrack(const QString &artist, const QString &title) {
		const QString key = (artist + u" | "_q + title).trimmed().toLower();
		if (title.isEmpty() || key == _lastAutoCoverKey) return;
		_lastAutoCoverKey = key;
		QUrl url(u"https://itunes.apple.com/search"_q);
		QUrlQuery q;
		q.addQueryItem(u"term"_q, (artist == u"Telegram Player"_q || artist == u"Telegram Audio"_q) ? title : (artist + u" "_q + title));
		q.addQueryItem(u"media"_q, u"music"_q);
		q.addQueryItem(u"entity"_q, u"song"_q);
		q.addQueryItem(u"limit"_q, u"1"_q);
		url.setQuery(q);
		QNetworkRequest req(url);
		req.setTransferTimeout(4000);
		auto *rep = _net->get(req);
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(rep, &QNetworkReply::finished, this, [=] {
			rep->deleteLater();
			if (!weak || rep->error() != QNetworkReply::NoError || weak->_lastAutoCoverKey != key) return;
			const auto arr = QJsonDocument::fromJson(rep->readAll()).object()[u"results"_q].toArray();
			if (arr.isEmpty()) return;
			QString art = arr.first().toObject()[u"artworkUrl100"_q].toString();
			if (!art.isEmpty()) {
				art.replace(u"100x100"_q, u"400x400"_q);
				weak->fetchHeroCover(art);
			}
		});
	}

	void updateVibeMosaics() {
		if (_vibeCards.empty() || _recentMosaicImages.empty()) return;
		const int n = int(_recentMosaicImages.size());
		for (int c = 0; c < int(_vibeCards.size()); ++c) {
			std::vector<QImage> slice;
			for (int k = 0; k < 3; ++k) {
				slice.push_back(_recentMosaicImages[(c * 3 + k) % n]);
			}
			_vibeCards[c]->setMosaicImages(slice);
		}
	}

	void showWaveTuneMenu(QWidget *anchor) {
		QMenu menu(this);
		auto *moodMenu = menu.addMenu(u"Настроение волны (%1)"_q.arg(Current().waveMood));
		for (const auto &m : { u"any"_q, u"chill"_q, u"energetic"_q, u"focus"_q, u"phonk"_q, u"sad"_q }) {
			auto *a = moodMenu->addAction(m);
			a->setCheckable(true);
			a->setChecked(Current().waveMood == m);
			connect(a, &QAction::triggered, this, [=] {
				Current().waveMood = m; Save();
				ShowToast(u"Настроение волны: "_q + m);
			});
		}
		auto *langMenu = menu.addMenu(u"Язык волны (%1)"_q.arg(Current().waveLanguage));
		for (const auto &l : { u"any"_q, u"ru"_q, u"foreign"_q }) {
			auto *a = langMenu->addAction(l);
			a->setCheckable(true);
			a->setChecked(Current().waveLanguage == l);
			connect(a, &QAction::triggered, this, [=] {
				Current().waveLanguage = l; Save();
				ShowToast(u"Язык волны: "_q + l);
			});
		}
		menu.addSeparator();
		auto *skinMenu = menu.addMenu(u"Тема (%1)"_q.arg(Current().eq.playerSkin));
		for (const auto &sk : { u"Dotify Dark"_q, u"Apple Blur"_q, u"Spotify Dark"_q, u"Liquid Glass"_q, u"Neon Cyber"_q }) {
			auto *a = skinMenu->addAction(sk);
			a->setCheckable(true);
			a->setChecked(Current().eq.playerSkin == sk);
			connect(a, &QAction::triggered, this, [=] {
				Current().eq.playerSkin = sk; Save();
				applySkin();
			});
		}
		if (anchor) {
			menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height() + 6)));
		}
	}

	void showTrackContextMenu(const QPoint &pos) {
		if (!_trackList) return;
		const auto idx = _trackList->indexAt(pos);
		if (!idx.isValid()) return;
		_trackList->setCurrentIndex(idx);
		const int r = idx.row();
		if (r < 0 || r >= int(_rows.size())) return;

		QMenu menu(this);
		menu.addAction(u"▶  Воспроизвести"_q, this, [=] { playSelectedRow(); });
		menu.addAction(u"+  Добавить в очередь"_q, this, [=] { enqueueSelectedRowManual(); });
		menu.addAction(u"📻  Радио по треку"_q, this, [=] { startTrackRadioFromSelected(); });
		menu.addSeparator();
		menu.addAction(u"👤  Карточка артиста"_q, this, [=] { openArtistCardForSelectedRow(); });
		menu.addAction(u"📜  Текст песни (LRCLIB)"_q, this, [=] { openLyricsForSelectedOrCurrent(); });
		menu.addSeparator();
		menu.addAction(u"+  В плейлист…"_q, this, [=] { addSelectedRowToPlaylist(); });
		menu.addAction(u"⬇  Сохранить на диск"_q, this, [=] { downloadSelectedRow(); });
		menu.addAction(u"★  Закрепить в профиль"_q, this, [=] { pinSelectedRowToProfile(); });
		menu.addSeparator();
		menu.addAction(u"👎  Дизлайк артиста"_q, this, [=] { dislikeCurrentTrack(); });
		if (_rows[r].kind == UnifiedRow::Kind::Local && _rows[r].index >= 0) {
			menu.addAction(u"🗑  Убрать из библиотеки"_q, this, [=] {
				if (_rows[r].index < int(Current().library.size())) {
					Current().library.erase(Current().library.begin() + _rows[r].index);
					Save();
					refreshCombinedList();
				}
			});
		}
		menu.exec(_trackList->viewport()->mapToGlobal(pos));
	}

	void clearSearchAndShowHome() {
		if (_searchEdit && !_searchEdit->text().isEmpty()) {
			_searchEdit->clear();
		} else {
			updateHomeVsSearchMode(false);
		}
	}

	void updateHomeVsSearchMode(bool searching) {
		if (_homeSection) _homeSection->setVisible(!searching);
		if (_searchHeaderRow) _searchHeaderRow->setVisible(searching);
		if (_recentTitleLbl) {
			_recentTitleLbl->setText(searching ? u"Результаты поиска"_q : u"Недавнее  ›"_q);
		}
		if (_trackList && _trackDelegate) {
			const bool useGrid = !searching || (_searchType == u"all"_q || _searchType == u"tracks"_q);
			if (useGrid) {
				_trackList->setViewMode(QListView::IconMode);
				_trackList->setFlow(QListView::LeftToRight);
				_trackList->setWrapping(true);
				_trackList->setResizeMode(QListView::Adjust);
				_trackList->setMovement(QListView::Static);
				_trackList->setSpacing(4);
				_trackList->setGridSize(QSize(420, 60));
				_trackDelegate->setGridCellSize(QSize(412, 56));
			} else {
				_trackList->setViewMode(QListView::ListMode);
				_trackList->setFlow(QListView::TopToBottom);
				_trackList->setWrapping(false);
				_trackList->setSpacing(2);
				_trackList->setGridSize(QSize());
				_trackDelegate->setGridCellSize(QSize());
			}
		}
	}

	void switchTab(int pageIdx) {
		pageIdx = std::clamp(pageIdx, 0, _stack->count() - 1);
		_stack->setCurrentIndex(pageIdx);
		for (int i = 0; i < int(_navBtns.size()); ++i) {
			_navBtns[i]->setChecked(i == pageIdx);
		}
	}

	QWidget *buildMainTab() {
		auto *page = new QWidget(this);
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(10);

		// --- HOME SECTION (Dot-Matrix Hero + 4 Halftone Vibe Cards — collapses cleanly when searching!) ---
		_homeSection = new QWidget(page);
		auto *hl = new QVBoxLayout(_homeSection);
		hl->setContentsMargins(0, 0, 0, 0);
		hl->setSpacing(12);

		_hero = new HeroVisualizerWidget(
			_homeSection,
			[=] { startPersonalWave(u"Моя волна"_q); },
			[=](QWidget *anchor) { showWaveTuneMenu(anchor); });
		hl->addWidget(_hero);

		auto *cardsRow = new QHBoxLayout();
		cardsRow->setSpacing(12);
		struct CardDef { QString title; QString sub; QColor c1, c2, c3; Fn<void()> action; };
		const std::vector<CardDef> defs = {
			{ u"Для вас"_q, u"Персональная волна по вкусу"_q, QColor(0x94, 0xa3, 0xb8), QColor(0x63, 0x66, 0xf1), QColor(0x38, 0xbd, 0xf8),
				[=] { startPersonalWave(u"Для вас"_q); } },
			{ u"Открытия"_q, u"Свежие треки и новинки"_q, QColor(0x10, 0xb9, 0x81), QColor(0x06, 0xb6, 0xd4), QColor(0x8b, 0x5c, 0xf6),
				[=] { Current().waveMood = u"energetic"_q; Save(); startPersonalWave(u"Открытия"_q); } },
			{ u"Новые имена"_q, u"Андеграунд · фонк · инди"_q, QColor(0xf4, 0x3f, 0x5e), QColor(0xa8, 0x55, 0xf7), QColor(0xf5, 0x9e, 0x0b),
				[=] { Current().waveMood = u"phonk"_q; Save(); startPersonalWave(u"Новые имена"_q); } },
			{ u"Вкус по треку"_q, u"Мгновенное радио по текущему"_q, QColor(0xec, 0x48, 0x99), QColor(0x63, 0x66, 0xf1), QColor(0x22, 0xc5, 0x5e),
				[=] { startTrackRadioFromSelected(); } },
		};
		for (const auto &d : defs) {
			auto *c = new VibeMosaicCard(d.title, d.sub, d.c1, d.c2, d.c3, d.action, _homeSection);
			cardsRow->addWidget(c, 1);
			_vibeCards.push_back(c);
		}
		hl->addLayout(cardsRow);
		lay->addWidget(_homeSection);

		// --- SEARCH FILTERS BAR (Visible only when user types a search query!) ---
		_searchHeaderRow = new QWidget(page);
		_searchHeaderRow->setVisible(false);
		auto *shl = new QVBoxLayout(_searchHeaderRow);
		shl->setContentsMargins(0, 0, 0, 0);
		shl->setSpacing(8);

		auto *typeRow = new QHBoxLayout();
		typeRow->setSpacing(6);
		const std::vector<std::pair<QString, QString>> searchTabs = {
			{ u"Все"_q, u"all"_q }, { u"Треки"_q, u"tracks"_q }, { u"Артисты"_q, u"artists"_q },
			{ u"Альбомы"_q, u"albums"_q }, { u"Плейлисты"_q, u"playlists"_q }, { u"По тексту"_q, u"lyrics"_q },
		};
		for (const auto &[lbl, st] : searchTabs) {
			auto *tb = new QPushButton(lbl, _searchHeaderRow);
			tb->setObjectName(u"WaveChip"_q);
			tb->setCheckable(true);
			tb->setChecked(st == u"all"_q);
			connect(tb, &QPushButton::clicked, this, [=, typeKey = st] {
				_searchType = typeKey;
				for (auto *b : _searchTypeChips) b->setChecked(b == tb);
				updateHomeVsSearchMode(_searchEdit && !_searchEdit->text().trimmed().isEmpty());
				if (_searchEdit && !_searchEdit->text().trimmed().isEmpty()) {
					runUnifiedSearch(_searchEdit->text().trimmed());
				} else {
					refreshCombinedList();
				}
			});
			typeRow->addWidget(tb);
			_searchTypeChips.push_back(tb);
		}
		typeRow->addStretch(1);
		_explicitPreviewBtn = new QPushButton(u"▶ Превью 30с"_q, _searchHeaderRow);
		_explicitPreviewBtn->setObjectName(u"GlassPill"_q);
		_explicitPreviewBtn->setVisible(false);
		_explicitPreviewBtn->setToolTip(u"Явный запуск 30-секундного превью (полная версия не найдена)"_q);
		connect(_explicitPreviewBtn, &QPushButton::clicked, this, [=] { playExplicitPreviewOnly(); });
		typeRow->addWidget(_explicitPreviewBtn);
		shl->addLayout(typeRow);

		// TopResult Card
		_topResultFrame = new QFrame(_searchHeaderRow);
		_topResultFrame->setObjectName(u"Card"_q);
		_topResultFrame->setVisible(false);
		auto *trl = new QHBoxLayout(_topResultFrame);
		trl->setContentsMargins(14, 10, 14, 10);
		trl->setSpacing(10);
		auto *trMeta = new QVBoxLayout();
		trMeta->setSpacing(2);
		_topResultTitle = new QLabel(u"Top Result"_q, _topResultFrame);
		_topResultTitle->setStyleSheet(u"font-size: 14px; font-weight: 800; color: #ffffff;"_q);
		_topResultSub = new QLabel(QString(), _topResultFrame);
		_topResultSub->setObjectName(u"Muted"_q);
		trMeta->addWidget(_topResultTitle);
		trMeta->addWidget(_topResultSub);
		trl->addLayout(trMeta, 1);
		_topResultActionBtn = new QPushButton(u"▶ Слушать"_q, _topResultFrame);
		_topResultActionBtn->setObjectName(u"AccentBtn"_q);
		connect(_topResultActionBtn, &QPushButton::clicked, this, [=] { activateTopResult(); });
		trl->addWidget(_topResultActionBtn);
		shl->addWidget(_topResultFrame);
		lay->addWidget(_searchHeaderRow);

		// --- SECTION HEADER ("Недавнее ›" + live source counts + subtle "+ Файл" / "+ Папка") ---
		auto *secRow = new QHBoxLayout();
		secRow->setSpacing(8);
		_recentTitleLbl = new QLabel(u"Недавнее  ›"_q, page);
		_recentTitleLbl->setObjectName(u"SectionTitle"_q);
		secRow->addWidget(_recentTitleLbl);
		_statusLbl = new QLabel(QString(), page);
		_statusLbl->setObjectName(u"Muted"_q);
		secRow->addWidget(_statusLbl);
		secRow->addStretch(1);

		auto *addFileBtn = new QPushButton(u"+ Файл"_q, page);
		addFileBtn->setObjectName(u"GlassPill"_q);
		connect(addFileBtn, &QPushButton::clicked, this, [=] {
			const auto files = QFileDialog::getOpenFileNames(
				this, u"Add Audio Files"_q, QString(),
				u"Audio (*.mp3 *.flac *.wav *.ogg *.opus *.m4a *.aac);;All (*)"_q);
			if (files.isEmpty()) return;
			for (const auto &f : files) Current().library.push_back(ProbeAudioTrack(f));
			Save();
			refreshCombinedList();
		});

		auto *addDirBtn = new QPushButton(u"+ Папка"_q, page);
		addDirBtn->setObjectName(u"GlassPill"_q);
		connect(addDirBtn, &QPushButton::clicked, this, [=] {
			const auto dir = QFileDialog::getExistingDirectory(this, u"Scan Music Folder"_q);
			if (dir.isEmpty()) return;
			static const QStringList exts = { u"mp3"_q, u"flac"_q, u"wav"_q, u"ogg"_q, u"opus"_q, u"m4a"_q };
			QDirIterator it(dir, QDir::Files, QDirIterator::Subdirectories);
			int added = 0;
			while (it.hasNext() && added < 200) {
				const auto path = it.next();
				if (exts.contains(QFileInfo(path).suffix().toLower())) {
					Current().library.push_back(ProbeAudioTrack(path));
					++added;
				}
			}
			Save();
			refreshCombinedList();
		});
		secRow->addWidget(addFileBtn);
		secRow->addWidget(addDirBtn);
		lay->addLayout(secRow);

		// --- 2-COLUMN COMPACT TRACK GRID (Real Async 44x44 Album Art + 1-Click Play + Context Menu!) ---
		_trackList = new QListWidget(page);
		_trackList->setItemDelegate(_trackDelegate);
		_trackList->setMouseTracking(true);
		_trackList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		_trackList->setTextElideMode(Qt::ElideRight);
		_trackList->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(_trackList, &QListWidget::customContextMenuRequested, this, [=](const QPoint &pos) {
			showTrackContextMenu(pos);
		});
		new LeftClickPlayFilter(_trackList, [=] { playSelectedRow(); });
		lay->addWidget(_trackList, 1);

		updateHomeVsSearchMode(false);
		return page;
	}

	QWidget *buildArtistTab() {
		auto *page = new QWidget(this);
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(8);

		auto *searchRow = new QHBoxLayout();
		_artistSearchEdit = new QLineEdit(page);
		_artistSearchEdit->setPlaceholderText(u"Type artist name (e.g. ONDA ANDAR, Kordhell, Miyagi, Weeknd)…"_q);
		connect(_artistSearchEdit, &QLineEdit::returnPressed, this, [=] { loadArtistByName(_artistSearchEdit->text().trimmed()); });
		auto *goBtn = new QPushButton(u"Open Artist"_q, page);
		goBtn->setObjectName(u"AccentBtn"_q);
		connect(goBtn, &QPushButton::clicked, this, [=] { loadArtistByName(_artistSearchEdit->text().trimmed()); });
		searchRow->addWidget(_artistSearchEdit, 1);
		searchRow->addWidget(goBtn);
		lay->addLayout(searchRow);

		// Artist Hero Card
		auto *card = new QFrame(page);
		card->setObjectName(u"Card"_q);
		auto *cl = new QHBoxLayout(card);
		cl->setContentsMargins(12, 10, 12, 10);
		cl->setSpacing(12);

		_artistAvatarLbl = new QLabel(u"👤"_q, card);
		_artistAvatarLbl->setFixedSize(76, 76);
		_artistAvatarLbl->setAlignment(Qt::AlignCenter);
		_artistAvatarLbl->setStyleSheet(u"font-size: 32px; background: rgba(255,255,255,0.06); border-radius: 38px;"_q);
		cl->addWidget(_artistAvatarLbl);

		auto *meta = new QVBoxLayout();
		meta->setSpacing(3);
		_artistNameLbl = new QLabel(u"Select any track → Artist Card, or search an artist above"_q, card);
		_artistNameLbl->setStyleSheet(u"font-size: 16px; font-weight: 700;"_q);
		_artistStatsLbl = new QLabel(u"Public discography & Top Tracks (Deezer Public API + Telegram match)"_q, card);
		_artistStatsLbl->setObjectName(u"Muted"_q);
		meta->addWidget(_artistNameLbl);
		meta->addWidget(_artistStatsLbl);
		cl->addLayout(meta, 1);

		auto *tgArtBtn = new QPushButton(u"🔍 Find All Tracks"_q, card);
		connect(tgArtBtn, &QPushButton::clicked, this, [=] {
			if (!_currentArtistName.isEmpty()) {
				_searchEdit->setText(_currentArtistName);
				runUnifiedSearch(_currentArtistName);
				switchTab(0);
			}
		});
		cl->addWidget(tgArtBtn);
		lay->addWidget(card);

		_artistTracksList = new QListWidget(page);
		_artistTracksList->setItemDelegate(_trackDelegate);
		_artistTracksList->setMouseTracking(true);
		_artistTracksList->setSpacing(2);
		_artistTracksList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		new LeftClickPlayFilter(_artistTracksList, [=] {
			const int r = _artistTracksList->currentRow();
			if (r >= 0 && r < int(_artistTopTracks.size())) {
				playCatalogTrackSmart(_artistTopTracks[r]);
			}
		});
		lay->addWidget(_artistTracksList, 1);

		auto *aRow = new QHBoxLayout();
		auto *pBtn = new QPushButton(u"▶ Play Track"_q, page);
		pBtn->setObjectName(u"AccentBtn"_q);
		connect(pBtn, &QPushButton::clicked, this, [=] {
			const int r = _artistTracksList->currentRow();
			if (r >= 0 && r < int(_artistTopTracks.size())) playCatalogTrackSmart(_artistTopTracks[r]);
		});
		auto *dlBtn = new QPushButton(u"⬇ Download"_q, page);
		connect(dlBtn, &QPushButton::clicked, this, [=] {
			const int r = _artistTracksList->currentRow();
			if (r >= 0 && r < int(_artistTopTracks.size())) downloadCatalogTrack(_artistTopTracks[r]);
		});
		auto *plBtn = new QPushButton(u"+ Add to Playlist"_q, page);
		connect(plBtn, &QPushButton::clicked, this, [=] {
			const int r = _artistTracksList->currentRow();
			if (r >= 0 && r < int(_artistTopTracks.size())) addCatalogTrackToPlaylist(_artistTopTracks[r]);
		});
		aRow->addWidget(pBtn);
		aRow->addWidget(dlBtn);
		aRow->addWidget(plBtn);
		aRow->addStretch(1);
		lay->addLayout(aRow);
		return page;
	}

	QWidget *buildPlaylistsTab() {
		auto *page = new QWidget(this);
		auto *lay = new QHBoxLayout(page);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(10);

		auto *leftCard = new QFrame(page);
		leftCard->setObjectName(u"Card"_q);
		leftCard->setFixedWidth(245);
		auto *ll = new QVBoxLayout(leftCard);
		ll->setContentsMargins(10, 10, 10, 10);
		ll->setSpacing(6);
		auto *ph = new QLabel(u"PLAYLISTS (.xgpl / CSV / M3U)"_q, leftCard);
		ph->setObjectName(u"Section"_q);
		ll->addWidget(ph);

		_plList = new QListWidget(leftCard);
		connect(_plList, &QListWidget::currentRowChanged, this, [=](int row) {
			_selectedPlaylist = row;
			refreshPlaylistTracks();
		});
		ll->addWidget(_plList, 1);

		auto *pBtns1 = new QHBoxLayout();
		auto *newPl = new QPushButton(u"+ New"_q, leftCard);
		newPl->setObjectName(u"AccentBtn"_q);
		connect(newPl, &QPushButton::clicked, this, [=] {
			bool ok = false;
			const auto name = QInputDialog::getText(this, u"New Playlist"_q, u"Name:"_q, QLineEdit::Normal, u"Night Drive"_q, &ok);
			if (!ok || name.trimmed().isEmpty()) return;
			MusicPlaylist pl;
			pl.id = u"pl_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
			pl.name = name.trimmed();
			Current().playlists.push_back(std::move(pl));
			Save();
			_selectedPlaylist = int(Current().playlists.size()) - 1;
			refreshPlaylists();
		});
		auto *impFile = new QPushButton(u"📥 Import File"_q, leftCard);
		impFile->setToolTip(u"Import .xgpl, Exportify/Spotify .csv, .m3u/.m3u8, or .txt tracklist"_q);
		connect(impFile, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getOpenFileName(
				this, u"Import Playlist / Library"_q, QString(),
				u"Playlists (*.xgpl *.csv *.m3u *.m3u8 *.txt *.json);;All (*)"_q);
			if (f.isEmpty()) return;
			QString err;
			if (ImportPortablePlaylistFile(f, nullptr, &err)) {
				_selectedPlaylist = int(Current().playlists.size()) - 1;
				refreshPlaylists();
				ShowToast(u"Playlist imported! Double-click any track to play."_q);
			} else {
				QMessageBox::warning(this, u"Import Failed"_q, err);
			}
		});
		pBtns1->addWidget(newPl);
		pBtns1->addWidget(impFile, 1);
		ll->addLayout(pBtns1);

		auto *impAccBtn = new QPushButton(u"Перенести из VK / ЯМ / Spotify"_q, leftCard);
		impAccBtn->setObjectName(u"AccentBtn"_q);
		impAccBtn->setToolTip(u"Войти в свой аккаунт внутри xogram и перенести лайки, треки и плейлисты"_q);
		connect(impAccBtn, &QPushButton::clicked, this, [=] { showAccountTransferPicker(); });
		ll->addWidget(impAccBtn);

		auto *impUrl = new QPushButton(u"Импорт по URL (SC / ЯМ / Deezer)"_q, leftCard);
		connect(impUrl, &QPushButton::clicked, this, [=] { importPlaylistByUrl(); });
		ll->addWidget(impUrl);

		auto *smartImpBtn = new QPushButton(u"Smart Import (Server Review)"_q, leftCard);
		smartImpBtn->setToolTip(u"Импорт .m3u8/.pls/.json/.txt/.csv или URL через xogram-music-api с проверкой"_q);
		connect(smartImpBtn, &QPushButton::clicked, this, [=] { startServerImportWizard(); });
		ll->addWidget(smartImpBtn);
		lay->addWidget(leftCard);

		auto *rightCard = new QFrame(page);
		rightCard->setObjectName(u"Card"_q);
		auto *rl = new QVBoxLayout(rightCard);
		rl->setContentsMargins(10, 10, 10, 10);
		rl->setSpacing(6);
		_plTitleLbl = new QLabel(u"Выбери или импортируй плейлист"_q, rightCard);
		_plTitleLbl->setStyleSheet(u"font-size: 14px; font-weight: 700;"_q);
		rl->addWidget(_plTitleLbl);

		_plTracksList = new QListWidget(rightCard);
		_plTracksList->setItemDelegate(_trackDelegate);
		_plTracksList->setMouseTracking(true);
		_plTracksList->setSpacing(2);
		_plTracksList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		new LeftClickPlayFilter(_plTracksList, [=] { playSelectedPlaylistTrack(); });
		rl->addWidget(_plTracksList, 1);

		auto *pAct = new QHBoxLayout();
		auto *playP = new QPushButton(u"▶ Play"_q, rightCard);
		playP->setObjectName(u"AccentBtn"_q);
		connect(playP, &QPushButton::clicked, this, [=] { playSelectedPlaylistTrack(); });

		auto *hydrateBtn = new QPushButton(u"⚡ Match in TG"_q, rightCard);
		hydrateBtn->setToolTip(u"Find & load full tracks from your Telegram chats/Saved Messages"_q);
		connect(hydrateBtn, &QPushButton::clicked, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			const auto &pl = Current().playlists[_selectedPlaylist];
			if (!pl.tracks.empty()) {
				const auto &t = pl.tracks.front();
				_searchEdit->setText(t.artist + u" "_q + t.title);
				runUnifiedSearch(t.artist + u" "_q + t.title);
				switchTab(0);
			}
		});

		auto *expBtn = new QPushButton(u"Export .xgpl"_q, rightCard);
		connect(expBtn, &QPushButton::clicked, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			const auto &pl = Current().playlists[_selectedPlaylist];
			const auto f = QFileDialog::getSaveFileName(this, u"Export Playlist"_q, pl.name + u".xgpl"_q, u"xogram Playlist (*.xgpl)"_q);
			if (!f.isEmpty()) (void)ExportPlaylistXgpl(pl, f);
		});

		auto *shareBtn = new QPushButton(u"✈ Share"_q, rightCard);
		connect(shareBtn, &QPushButton::clicked, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			const auto &pl = Current().playlists[_selectedPlaylist];
			const auto tmp = QDir::temp().filePath(SanitizeFileName(pl.name) + u".xgpl"_q);
			if (ExportPlaylistXgpl(pl, tmp)) {
				SendFileWithCaptionToFriend(tmp, FormatPlaylistCaption(pl), u"Playlist (.xgpl) sent!"_q);
			}
		});

		auto *delPl = new QPushButton(u"🗑"_q, rightCard);
		delPl->setFixedWidth(34);
		connect(delPl, &QPushButton::clicked, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			Current().playlists.erase(Current().playlists.begin() + _selectedPlaylist);
			Save();
			_selectedPlaylist = Current().playlists.empty() ? -1 : 0;
			refreshPlaylists();
		});

		pAct->addWidget(playP);
		pAct->addWidget(hydrateBtn);
		pAct->addWidget(expBtn);
		pAct->addWidget(shareBtn);
		pAct->addWidget(delPl);
		rl->addLayout(pAct);

		lay->addWidget(rightCard, 1);
		return page;
	}

	QWidget *buildEqTab() {
		auto *page = new QWidget(this);
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(8);

		auto *topCard = new QFrame(page);
		topCard->setObjectName(u"Card"_q);
		auto *tl = new QHBoxLayout(topCard);
		tl->setContentsMargins(10, 8, 10, 8);
		_eqEnableCheck = new QCheckBox(u"Live 10-Band EQ"_q, topCard);
		connect(_eqEnableCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().eq.enabled = on; Save(); applyEqLiveNow();
		});
		_eqPresetCombo = new QComboBox(topCard);
		for (const auto &n : BuiltInEqPresetNames()) _eqPresetCombo->addItem(n);
		connect(_eqPresetCombo, &QComboBox::currentTextChanged, this, [=](const QString &name) {
			if (_updating) return;
			ApplyEqPreset(name); syncEqUi(); applyEqLiveNow();
		});
		_visCombo = new QComboBox(topCard);
		_visCombo->addItems({ u"Neon Bars"_q, u"Mirror Spectrum"_q, u"Wave Ribbon"_q, u"Circular Pulse"_q, u"Off"_q });
		connect(_visCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
			if (_updating) return;
			Current().eq.visualizer = VisualizerStyle(idx); Save(); _hero->update();
		});
		tl->addWidget(_eqEnableCheck);
		tl->addWidget(_eqPresetCombo, 1);
		tl->addWidget(new QLabel(u"Visualizer:"_q, topCard));
		tl->addWidget(_visCombo);
		lay->addWidget(topCard);

		auto *bandsCard = new QFrame(page);
		bandsCard->setObjectName(u"Card"_q);
		auto *bl = new QHBoxLayout(bandsCard);
		bl->setContentsMargins(12, 10, 12, 10);
		static const std::array<QString, 10> kLabels = {
			u"32"_q, u"64"_q, u"125"_q, u"250"_q, u"500"_q, u"1k"_q, u"2k"_q, u"4k"_q, u"8k"_q, u"16k"_q,
		};
		for (int i = 0; i < 10; ++i) {
			auto *col = new QVBoxLayout();
			auto *val = new QLabel(u"0"_q, bandsCard);
			val->setAlignment(Qt::AlignCenter);
			val->setObjectName(u"Muted"_q);
			auto *sl = new QSlider(Qt::Vertical, bandsCard);
			sl->setRange(-12, 12);
			sl->setFixedHeight(125);
			connect(sl, &QSlider::valueChanged, this, [=](int v) {
				val->setText(v > 0 ? u"+%1"_q.arg(v) : QString::number(v));
				if (_updating) return;
				Current().eq.gainsDb[i] = double(v);
				Current().eq.presetName = u"Custom"_q;
				BumpLiveEqRevision();
				Save();
			});
			connect(sl, &QSlider::sliderReleased, this, [=] { applyEqLiveNow(); });
			auto *hz = new QLabel(kLabels[i], bandsCard);
			hz->setAlignment(Qt::AlignCenter);
			hz->setObjectName(u"Section"_q);
			col->addWidget(val);
			col->addWidget(sl, 0, Qt::AlignHCenter);
			col->addWidget(hz);
			bl->addLayout(col, 1);
			_eqSliders[i] = sl;
			_eqValLbls[i] = val;
		}
		lay->addWidget(bandsCard, 1);

		auto *fxCard = new QFrame(page);
		fxCard->setObjectName(u"Card"_q);
		auto *fg = new QGridLayout(fxCard);
		fg->setContentsMargins(10, 8, 10, 8);
		auto addFx = [&](int row, const QString &name, int lo, int hi, QLabel **vl, auto fmt, auto cb) {
			fg->addWidget(new QLabel(name, fxCard), row, 0);
			auto *sl = new QSlider(Qt::Horizontal, fxCard);
			sl->setRange(lo, hi);
			auto *v = new QLabel(fxCard); v->setFixedWidth(48); v->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
			v->setObjectName(u"Muted"_q);
			connect(sl, &QSlider::valueChanged, this, [=](int val) {
				v->setText(fmt(val));
				if (_updating) return;
				cb(val); BumpLiveEqRevision(); Save();
			});
			connect(sl, &QSlider::sliderReleased, this, [=] { applyEqLiveNow(); });
			fg->addWidget(sl, row, 1);
			fg->addWidget(v, row, 2);
			*vl = v;
			return sl;
		};
		_slSpeed = addFx(0, u"Speed"_q, 75, 135, &_lblSpeed,
			[](int v) { return u"%1x"_q.arg(v / 100.0, 0, 'f', 2); },
			[](int v) { Current().eq.speedRatio = v / 100.0; });
		_slBass = addFx(1, u"Bass"_q, 0, 100, &_lblBass,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().eq.bassBoost = v; });
		_slRev = addFx(2, u"Reverb"_q, 0, 100, &_lblRev,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().eq.reverbMix = v; });
		_chk8D = new QCheckBox(u"8D Spatial Audio"_q, fxCard);
		connect(_chk8D, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().eq.spatial8D = on; Save(); applyEqLiveNow();
		});
		fg->addWidget(_chk8D, 3, 0, 1, 3);
		lay->addWidget(fxCard);
		return page;
	}

	QWidget *buildServicesTab() {
		auto *sc = new QScrollArea(this);
		sc->setWidgetResizable(true);
		_servicesHost = new QWidget(sc);
		_servicesLay = new QVBoxLayout(_servicesHost);
		_servicesLay->setContentsMargins(0, 0, 6, 0);
		_servicesLay->setSpacing(7);
		sc->setWidget(_servicesHost);
		return sc;
	}

	void rebuildServicesUi() {
		_proxyStatusLbl = nullptr;
		while (auto *it = _servicesLay->takeAt(0)) {
			if (auto *w = it->widget()) w->deleteLater();
			delete it;
		}

		// --- CARD 1: Smart Rotating Free Proxy + Custom HTTP/SOCKS5 Proxy ---
		{
			auto *pxCard = new QFrame(_servicesHost);
			pxCard->setObjectName(u"Card"_q);
			auto *pl = new QVBoxLayout(pxCard);
			pl->setContentsMargins(12, 10, 12, 10);
			pl->setSpacing(6);

			auto *topR = new QHBoxLayout();
			auto *nm = new QLabel(u"Умный прокси (обход геоблоков SoundCloud / Deezer / API)"_q, pxCard);
			nm->setStyleSheet(u"font-size: 13px; font-weight: 700; color: #ffffff;"_q);
			topR->addWidget(nm, 1);

			auto *modeCombo = new QComboBox(pxCard);
			modeCombo->addItem(u"Авто (бесплатный пул)"_q, u"auto"_q);
			modeCombo->addItem(u"Всегда через прокси"_q, u"always"_q);
			modeCombo->addItem(u"Свой HTTP / SOCKS5"_q, u"custom"_q);
			modeCombo->addItem(u"Выключен"_q, u"off"_q);
			const int mi = modeCombo->findData(Current().proxyMode);
			modeCombo->setCurrentIndex(mi >= 0 ? mi : 0);
			connect(modeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
				const QString m = modeCombo->itemData(idx).toString();
				Current().proxyMode = m;
				Save();
				if (_proxyMgr) _proxyMgr->configure(Current().proxyMode, Current().customProxyUrl);
				if (_proxyMgr) _proxyMgr->applyTo(_proxyNet);
			});
			topR->addWidget(modeCombo);
			pl->addLayout(topR);

			auto *botR = new QHBoxLayout();
			_proxyStatusLbl = new QLabel(_proxyMgr ? _proxyMgr->statusText() : u"○ Прокси не инициализирован"_q, pxCard);
			_proxyStatusLbl->setObjectName(u"Muted"_q);
			botR->addWidget(_proxyStatusLbl, 1);

			auto *customBtn = new QPushButton(u"Свой прокси…"_q, pxCard);
			connect(customBtn, &QPushButton::clicked, this, [=] { configureCustomProxy(); });
			botR->addWidget(customBtn);

			auto *checkBtn = new QPushButton(u"↻ Проверить пул"_q, pxCard);
			checkBtn->setObjectName(u"AccentBtn"_q);
			connect(checkBtn, &QPushButton::clicked, this, [=] {
				if (_proxyMgr) {
					ShowToast(u"Проверяем быстрые рабочие HTTPS-прокси…"_q);
					_proxyMgr->refreshPool(true);
				}
			});
			botR->addWidget(checkBtn);
			pl->addLayout(botR);
			_servicesLay->addWidget(pxCard);
		}

		// --- CARD 2: Audio Quality (48kHz Kaiser DSP / FLAC / Opus) & Optional yt-dlp Accelerator ---
		{
			auto *qCard = new QFrame(_servicesHost);
			qCard->setObjectName(u"Card"_q);
			auto *ql = new QHBoxLayout(qCard);
			ql->setContentsMargins(12, 10, 12, 10);
			ql->setSpacing(10);

			auto *qualInfo = new QVBoxLayout();
			qualInfo->setSpacing(3);
			auto *qNm = new QLabel(u"Качество звука и ускоритель yt-dlp"_q, qCard);
			qNm->setStyleSheet(u"font-size: 13px; font-weight: 700; color: #ffffff;"_q);
			const bool hasYt = !_ytDlpPath.isEmpty();
			auto *qSub = new QLabel(
				hasYt
					? u"● 48 kHz Kaiser DSP · yt-dlp найден (%1)"_q.arg(_ytDlpPath)
					: u"● 48 kHz Kaiser DSP · yt-dlp не найден в PATH (опционально)"_q,
				qCard);
			qSub->setStyleSheet(hasYt ? u"color: #4ade80; font-size: 11px;"_q : u"color: #8a8f9e; font-size: 11px;"_q);
			qualInfo->addWidget(qNm);
			qualInfo->addWidget(qSub);
			ql->addLayout(qualInfo, 1);

			auto *ytChk = new QCheckBox(u"yt-dlp (быстрые фуллы)"_q, qCard);
			ytChk->setChecked(Current().ytDlpEnabled && hasYt);
			ytChk->setEnabled(hasYt);
			connect(ytChk, &QCheckBox::toggled, this, [=](bool on) {
				Current().ytDlpEnabled = on;
				Save();
			});
			ql->addWidget(ytChk);

			auto *qCombo = new QComboBox(qCard);
			qCombo->addItem(u"Максимум (FLAC/Opus/320k)"_q, u"high"_q);
			qCombo->addItem(u"Стандарт (быстрее трафик)"_q, u"standard"_q);
			qCombo->setCurrentIndex(Current().audioQuality == u"standard"_q ? 1 : 0);
			connect(qCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
				Current().audioQuality = qCombo->itemData(idx).toString();
				Save();
			});
			ql->addWidget(qCombo);
			_servicesLay->addWidget(qCard);
		}

		// --- CARD 3: xogram-music-api backend + Telegram Music Channels ---
		{
			auto *apiCard = new QFrame(_servicesHost);
			apiCard->setObjectName(u"Card"_q);
			auto *al = new QHBoxLayout(apiCard);
			al->setContentsMargins(12, 9, 12, 9);
			auto *info = new QVBoxLayout();
			info->setSpacing(2);
			auto *nm = new QLabel(u"xogram-music-api (Бэкенд метаданных, текстов и волны)"_q, apiCard);
			nm->setStyleSheet(u"font-size: 13px; font-weight: 700;"_q);
			const bool okApi = !Current().apiBaseUrl.isEmpty();
			auto *st = new QLabel(
				okApi
					? u"● %1 · TG каналов: %2"_q.arg(Current().apiBaseUrl).arg(Current().tgMusicChannels.size())
					: u"○ Работает напрямую (ЯМ + iTunes + SC + VK + LRCLIB)"_q,
				apiCard);
			st->setStyleSheet(okApi ? u"color: #4ade80; font-size: 11px;"_q : u"color: #909bb2; font-size: 11px;"_q);
			info->addWidget(nm);
			info->addWidget(st);
			al->addLayout(info, 1);

			auto *chBtn = new QPushButton(u"TG каналы…"_q, apiCard);
			connect(chBtn, &QPushButton::clicked, this, [=] { configureTgMusicChannels(); });
			al->addWidget(chBtn);

			auto *cfgBtn = new QPushButton(okApi ? u"Изменить API…"_q : u"Настроить API…"_q, apiCard);
			connect(cfgBtn, &QPushButton::clicked, this, [=] { configureMusicApiBackend(); });
			al->addWidget(cfgBtn);
			_servicesLay->addWidget(apiCard);
		}

		// --- PLATFORM ACCOUNTS & LIBRARY TRANSFER CARDS ---
		for (int i = 0; i < int(Current().services.size()); ++i) {
			auto &svc = Current().services[i];
			auto *card = new QFrame(_servicesHost);
			card->setObjectName(u"Card"_q);
			auto *cl = new QHBoxLayout(card);
			cl->setContentsMargins(12, 9, 12, 9);
			cl->setSpacing(6);

			auto *info = new QVBoxLayout();
			info->setSpacing(2);
			QString displayName = svc.name;
			if (svc.id == u"vk"_q) displayName = u"VK Музыка (вход в аккаунт, библиотека и плейлисты)"_q;
			else if (svc.id == u"yandex"_q) displayName = u"Яндекс Музыка (лайки, плейлисты и поиск)"_q;
			else if (svc.id == u"spotify"_q) displayName = u"Spotify (перенос лайков и плейлистов)"_q;
			else if (svc.id == u"soundcloud"_q) displayName = u"SoundCloud (полные треки + авто-прокси)"_q;
			else if (svc.id == u"youtube"_q) displayName = u"YouTube Music (перенос библиотеки и плейлистов)"_q;

			auto *nm = new QLabel(displayName, card);
			nm->setStyleSheet(u"font-size: 13px; font-weight: 700;"_q);

			QString statusStr;
			if (svc.id == u"vk"_q && !Current().vkLibrary.empty()) {
				statusStr = u"● Подключён · %1 треков в библиотеке VK"_q.arg(Current().vkLibrary.size());
			} else if (svc.connected) {
				statusStr = u"● "_q + (svc.accountLabel.isEmpty() ? u"Подключён"_q : svc.accountLabel);
			} else {
				statusStr = u"○ Войди в аккаунт внутри xogram для переноса треков и плейлистов"_q;
			}
			const bool isConn = svc.connected || (svc.id == u"vk"_q && !Current().vkLibrary.empty());
			auto *st = new QLabel(statusStr, card);
			st->setStyleSheet(isConn ? u"color: #4ade80; font-size: 11px;"_q : u"color: #909bb2; font-size: 11px;"_q);
			info->addWidget(nm);
			info->addWidget(st);
			cl->addLayout(info, 1);

			if (svc.id == u"telegram"_q) {
				auto *syncBtn = new QPushButton(u"↻ Сканировать TG"_q, card);
				syncBtn->setObjectName(u"AccentBtn"_q);
				connect(syncBtn, &QPushButton::clicked, this, [=] { searchTelegramMusic(QString()); switchTab(0); });
				cl->addWidget(syncBtn);
			} else if (svc.id == u"vk"_q) {
				auto *vkSearchBtn = new QPushButton(u"Поиск в VK"_q, card);
				connect(vkSearchBtn, &QPushButton::clicked, this, [=] {
					openPlatformAccountSync(u"vk"_q, u"https://vk.com/audios"_q, u"VK Музыка"_q);
				});
				cl->addWidget(vkSearchBtn);

				auto *vkLoginBtn = new QPushButton(u"Войти и перенести"_q, card);
				vkLoginBtn->setObjectName(u"AccentBtn"_q);
				connect(vkLoginBtn, &QPushButton::clicked, this, [=] {
					openPlatformAccountSync(u"vk"_q, u"https://vk.com/audios"_q, u"VK Музыка"_q);
				});
				cl->addWidget(vkLoginBtn);
			} else {
				auto *webSyncBtn = new QPushButton(u"Войти и перенести"_q, card);
				webSyncBtn->setObjectName(u"AccentBtn"_q);
				connect(webSyncBtn, &QPushButton::clicked, this, [=, sid = svc.id] {
					if (sid == u"yandex"_q) openPlatformAccountSync(u"yandex"_q, u"https://music.yandex.ru/users/me/playlists"_q, u"Яндекс Музыка"_q);
					else if (sid == u"spotify"_q) openPlatformAccountSync(u"spotify"_q, u"https://open.spotify.com/collection/tracks"_q, u"Spotify"_q);
					else if (sid == u"soundcloud"_q) openPlatformAccountSync(u"soundcloud"_q, u"https://soundcloud.com/you/likes"_q, u"SoundCloud"_q);
					else openPlatformAccountSync(u"youtube"_q, u"https://music.youtube.com/library"_q, u"YouTube Music"_q);
				});
				cl->addWidget(webSyncBtn);

				if (svc.id == u"soundcloud"_q) {
					auto *profBtn = new QPushButton(u"Лайки по нику"_q, card);
					connect(profBtn, &QPushButton::clicked, this, [=] { importSoundCloudUserProfile(); });
					cl->addWidget(profBtn);
				}
				if (svc.id == u"yandex"_q && svc.connected && !svc.token.isEmpty()) {
					auto *likesBtn = new QPushButton(u"Sync OAuth"_q, card);
					connect(likesBtn, &QPushButton::clicked, this, [=] { syncYandexUserLikes(); });
					cl->addWidget(likesBtn);
				}
				auto *tokBtn = new QPushButton(
					svc.id == u"soundcloud"_q ? u"client_id"_q : (svc.id == u"yandex"_q ? u"OAuth"_q : u"Токен"_q),
					card);
				connect(tokBtn, &QPushButton::clicked, this, [=] { connectOfficialService(i); });
				cl->addWidget(tokBtn);
			}
			_servicesLay->addWidget(card);
		}
		_servicesLay->addStretch(1);
	}

	void configureCustomProxy() {
		bool ok = false;
		const QString def = Current().customProxyUrl.isEmpty()
			? u"http://127.0.0.1:7897"_q
			: Current().customProxyUrl;
		const QString val = QInputDialog::getText(
			this, u"Свой HTTP / SOCKS5 прокси"_q,
			u"Адрес прокси (например http://127.0.0.1:7897 для Clash или socks5://127.0.0.1:1080):"_q,
			QLineEdit::Normal, def, &ok).trimmed();
		if (!ok) return;
		Current().customProxyUrl = val;
		if (!val.isEmpty()) Current().proxyMode = u"custom"_q;
		Save();
		if (_proxyMgr) {
			_proxyMgr->configure(Current().proxyMode, Current().customProxyUrl);
			_proxyMgr->applyTo(_proxyNet);
		}
		rebuildServicesUi();
		ShowToast(val.isEmpty() ? u"Свой прокси очищен."_q : (u"Прокси задан: "_q + val));
	}

	void showAccountTransferPicker() {
		const QStringList opts = {
			u"VK Музыка (войти в аккаунт и перенести треки/плейлисты)"_q,
			u"Яндекс Музыка (войти и перенести «Мне нравится» и плейлисты)"_q,
			u"Spotify (войти и перенести Любимые треки и плейлисты)"_q,
			u"SoundCloud (войти или перенести лайки/плейлисты)"_q,
			u"YouTube Music (войти и перенести библиотеку)"_q,
		};
		bool ok = false;
		const QString pick = QInputDialog::getItem(
			this, u"Перенос музыки из аккаунта"_q,
			u"Выбери площадку для входа внутри xogram:"_q, opts, 0, false, &ok);
		if (!ok) return;
		const int idx = opts.indexOf(pick);
		if (idx == 0) openPlatformAccountSync(u"vk"_q, u"https://vk.com/audios"_q, u"VK Музыка"_q);
		else if (idx == 1) openPlatformAccountSync(u"yandex"_q, u"https://music.yandex.ru/users/me/playlists"_q, u"Яндекс Музыка"_q);
		else if (idx == 2) openPlatformAccountSync(u"spotify"_q, u"https://open.spotify.com/collection/tracks"_q, u"Spotify"_q);
		else if (idx == 3) openPlatformAccountSync(u"soundcloud"_q, u"https://soundcloud.com/you/likes"_q, u"SoundCloud"_q);
		else if (idx == 4) openPlatformAccountSync(u"youtube"_q, u"https://music.youtube.com/library"_q, u"YouTube Music"_q);
	}

	// ============================================================================
	// Native Embedded In-App Account Login & Library/Likes/Playlist Transfer (Webview::Window)
	// Supports VK Music, Yandex Music, Spotify, SoundCloud, YouTube Music!
	// Zero DRM bypass, zero spoofed client secrets — user authenticates natively (with 2FA/QR)!
	// ============================================================================
	void openPlatformAccountSync(const QString &platformId, const QString &startUrl, const QString &titleHint) {
		_accountWebview.reset();
		const QString storageDir = QFileInfo(MusicCacheDir()).absolutePath() + u"/wv_accounts"_q;
		QDir().mkpath(storageDir);

		Webview::WindowConfig cfg;
		cfg.opaqueBg = QColor(0x0b, 0x0c, 0x10);
		cfg.storageId = Webview::StorageId{
			.path = storageDir,
			.token = QByteArray::fromHex("a9c42e81b37f4c9d8e2a1170d6f052c3"),
		};
		cfg.allowThirdPartyCookies = true;
		cfg.mode = Webview::WindowMode::External;
		cfg.windowStyle = Webview::WindowStyle::Default;
		cfg.initialSize = QSize(1060, 740);

		_accountWebview = std::make_unique<Webview::Window>(nullptr, std::move(cfg));
		if (!_accountWebview || !_accountWebview->valid()) {
			_accountWebview.reset();
			ShowToast(u"WebView недоступен в системе — используй импорт файла или URL."_q);
			QDesktopServices::openUrl(QUrl(startUrl));
			return;
		}

		const auto weak = QPointer<MusicHubWidget>(this);
		_accountWebview->setExternalWindowCloseHandler([weak] {
			crl::on_main(weak, [weak] {
				if (weak) weak->_accountWebview.reset();
			});
		});

		_accountWebview->setMessageHandler([weak, platformId, titleHint](const QJsonDocument &doc) {
			crl::on_main(weak, [weak, platformId, titleHint, doc] {
				if (!weak) return;
				const auto obj = doc.object();
				if (obj[u"event"_q].toString() != u"xogram_import_tracks"_q) return;
				const auto arr = obj[u"tracks"_q].toArray();
				if (arr.isEmpty()) {
					ShowToast(u"На странице пока не найдено треков — войди в аккаунт и открой список треков/лайков."_q);
					return;
				}
				TrackSource src = TrackSource::WebLink;
				if (platformId == u"vk"_q) src = TrackSource::VkMusic;
				else if (platformId == u"yandex"_q) src = TrackSource::YandexMusic;
				else if (platformId == u"spotify"_q) src = TrackSource::Spotify;
				else if (platformId == u"soundcloud"_q) src = TrackSource::SoundCloud;
				else if (platformId == u"youtube"_q) src = TrackSource::YouTube;

				QString plName = obj[u"playlistName"_q].toString().trimmed();
				if (plName.isEmpty() || plName.size() > 64) {
					plName = u"♥ "_q + titleHint;
				}
				MusicPlaylist pl;
				pl.id = u"sync_%1_%2"_q.arg(platformId).arg(QDateTime::currentMSecsSinceEpoch());
				pl.name = plName;
				pl.accentColor = SourceColor(src);

				QSet<QString> seen;
				QSet<QString> vkExisting;
				if (platformId == u"vk"_q) {
					for (const auto &vt : Current().vkLibrary) {
						vkExisting.insert((vt.artist + u"|"_q + vt.title).toLower().simplified());
					}
				}

				int addedToVk = 0;
				for (const auto &v : arr) {
					const auto to = v.toObject();
					const QString title = to[u"title"_q].toString().trimmed();
					const QString artist = to[u"artist"_q].toString().trimmed();
					if (title.isEmpty()) continue;
					const QString key = (artist + u"|"_q + title).toLower().simplified();
					if (seen.contains(key)) continue;
					seen.insert(key);

					MusicTrack mt;
					mt.id = u"%1_%2"_q.arg(platformId).arg(pl.tracks.size());
					mt.title = title;
					mt.artist = artist.isEmpty() ? titleHint : artist;
					mt.durationSec = std::max(0, to[u"durationSec"_q].toInt(0));
					mt.coverUrl = to[u"coverUrl"_q].toString().trimmed();
					mt.source = src;
					pl.tracks.push_back(mt);

					if (platformId == u"vk"_q && !vkExisting.contains(key)) {
						vkExisting.insert(key);
						Current().vkLibrary.push_back(mt);
						++addedToVk;
					}
				}
				if (pl.tracks.empty()) {
					ShowToast(u"Не удалось извлечь треки со страницы."_q);
					return;
				}
				Current().playlists.push_back(std::move(pl));
				for (auto &svc : Current().services) {
					if (svc.id == platformId) {
						svc.connected = true;
						svc.accountLabel = (platformId == u"vk"_q)
							? u"Подключён · %1 треков в библиотеке"_q.arg(Current().vkLibrary.size())
							: u"Синхронизировано · %1 треков"_q.arg(Current().playlists.back().tracks.size());
					}
				}
				Save();
				weak->_selectedPlaylist = int(Current().playlists.size()) - 1;
				weak->refreshPlaylists();
				weak->refreshCombinedList();
				weak->rebuildServicesUi();
				weak->switchTab(2);
				if (platformId == u"vk"_q) {
					ShowToast(u"✓ VK Музыка: перенесено %1 треков (+%2 в поиск VK)!"_q
						.arg(Current().playlists.back().tracks.size()).arg(addedToVk));
				} else {
					ShowToast(u"✓ %1: перенесено %2 треков в плейлист «%3»!"_q
						.arg(titleHint).arg(Current().playlists.back().tracks.size()).arg(Current().playlists.back().name));
				}
			});
		});

		// Inject sleek obsidian floating sync toolbar directly into the webview (works on VK, Yandex, Spotify, SC, YTM!)
		const QByteArray syncJs = QStringLiteral(R"JS(
(function() {
	if (window !== window.top || window.__xogramSyncInjected) return;
	window.__xogramSyncInjected = true;
	const PLATFORM = '%1';

	function parseDur(txt) {
		if (!txt) return 0;
		const m = String(txt).trim().match(/(\d+):(\d{2})/);
		return m ? (parseInt(m[1], 10) * 60 + parseInt(m[2], 10)) : 0;
	}
	function bgImgUrl(el) {
		if (!el) return '';
		if (el.tagName === 'IMG' && el.src && el.src.startsWith('http')) return el.src;
		const img = el.querySelector && el.querySelector('img');
		if (img && img.src && img.src.startsWith('http')) return img.src;
		const bg = (typeof getComputedStyle === 'function' && getComputedStyle(el).backgroundImage) || '';
		const m = bg.match(/url\(["']?(https?:[^"')]+)["']?\)/);
		return m ? m[1] : '';
	}
	function scrapePage(bag) {
		// 1. VK Music (desktop .audio_row, new VK UI data-testid, mobile .audio_item)
		document.querySelectorAll('.audio_row, [data-testid="audio-row"], .audio_item, .ai_body').forEach(row => {
			let title = '', artist = '', dur = 0, cover = '';
			const da = row.getAttribute('data-audio');
			if (da && da.startsWith('[')) {
				try {
					const arr = JSON.parse(da);
					if (arr[3]) title = String(arr[3]);
					if (arr[4]) artist = String(arr[4]);
					if (arr[5]) dur = parseInt(arr[5], 10) || 0;
					if (arr[14]) {
						const parts = String(arr[14]).split(',');
						cover = parts[parts.length - 1] || parts[0] || '';
					}
				} catch (e) {}
			}
			if (!title) {
				const tEl = row.querySelector('.audio_row__title_inner, .ai_title, [class*="title"]');
				const aEl = row.querySelector('.audio_row__performers, .ai_artist, [class*="performer"], [class*="artist"]');
				const dEl = row.querySelector('.audio_row__duration, .ai_dur, [class*="duration"]');
				if (tEl) title = tEl.textContent.trim();
				if (aEl) artist = aEl.textContent.trim();
				if (dEl) dur = parseDur(dEl.textContent);
			}
			if (!cover) cover = bgImgUrl(row.querySelector('.audio_row__cover, .ai_play, img') || row);
			if (title) bag.set((artist + '|' + title).toLowerCase(), { title, artist, durationSec: dur, coverUrl: cover });
		});

		// 2. Yandex Music (old .d-track & new Next.js UI)
		document.querySelectorAll('.d-track, [data-test-id*="TRACK"], [class*="HorizontalCardContainer"]').forEach(row => {
			const tEl = row.querySelector('.d-track__title, [class*="Track_title"], a[href*="/track/"]');
			const aEl = row.querySelector('.d-track__artists, [class*="Meta_artists"], a[href*="/artist/"]');
			const dEl = row.querySelector('.d-track__info, [class*="Duration"], time');
			const title = tEl ? tEl.textContent.trim() : '';
			const artist = aEl ? aEl.textContent.trim() : '';
			const dur = dEl ? parseDur(dEl.textContent) : 0;
			const cover = bgImgUrl(row);
			if (title) bag.set((artist + '|' + title).toLowerCase(), { title, artist, durationSec: dur, coverUrl: cover });
		});

		// 3. Spotify Web
		document.querySelectorAll('[data-testid="tracklist-row"]').forEach(row => {
			const tEl = row.querySelector('[data-testid="internal-track-link"] div, a[href*="/track/"] div, a[href*="/track/"]');
			const aEls = row.querySelectorAll('a[href*="/artist/"]');
			const title = tEl ? tEl.textContent.trim() : '';
			const artist = Array.from(aEls).map(x => x.textContent.trim()).filter(Boolean).join(', ');
			const cover = bgImgUrl(row);
			const dur = parseDur(row.textContent);
			if (title) bag.set((artist + '|' + title).toLowerCase(), { title, artist, durationSec: dur, coverUrl: cover });
		});

		// 4. SoundCloud Web
		document.querySelectorAll('.soundList__item, .trackItem, .audibleTile').forEach(row => {
			const tEl = row.querySelector('.soundTitle__title, .trackItem__trackTitle, .audibleTile__heading');
			const aEl = row.querySelector('.soundTitle__username, .trackItem__username, .audibleTile__username');
			const title = tEl ? tEl.textContent.trim() : '';
			const artist = aEl ? aEl.textContent.trim() : '';
			const cover = bgImgUrl(row);
			if (title) bag.set((artist + '|' + title).toLowerCase(), { title, artist, durationSec: 0, coverUrl: cover });
		});

		// 5. YouTube Music
		document.querySelectorAll('ytmusic-responsive-list-item-renderer').forEach(row => {
			const cols = row.querySelectorAll('yt-formatted-string');
			if (cols.length >= 2) {
				const title = cols[0].textContent.trim();
				const artist = cols[1].textContent.trim();
				const dur = parseDur(row.textContent);
				const cover = bgImgUrl(row);
				if (title) bag.set((artist + '|' + title).toLowerCase(), { title, artist, durationSec: dur, coverUrl: cover });
			}
		});
		return bag.size;
	}

	function sendTracks(bag) {
		const tracks = Array.from(bag.values());
		const h1 = document.querySelector('h1');
		const plName = (h1 && h1.textContent.trim()) || document.title.split('|')[0].split('—')[0].trim();
		if (window.external && window.external.invoke) {
			window.external.invoke(JSON.stringify({
				event: 'xogram_import_tracks',
				platform: PLATFORM,
				playlistName: plName,
				tracks: tracks
			}));
		}
		return tracks.length;
	}

	function mountBar() {
		if (!document.body || document.getElementById('xogram-sync-bar')) return;
		const bar = document.createElement('div');
		bar.id = 'xogram-sync-bar';
		bar.style.cssText = 'position:fixed;right:18px;bottom:18px;z-index:2147483647;display:flex;align-items:center;gap:8px;padding:10px 14px;background:rgba(12,13,18,0.94);backdrop-filter:blur(14px);border:1px solid rgba(255,255,255,0.18);border-radius:16px;box-shadow:0 12px 32px rgba(0,0,0,0.65);font-family:system-ui,-apple-system,sans-serif;color:#fff;font-size:12.5px;';

		const lbl = document.createElement('span');
		lbl.textContent = 'xogram Sync';
		lbl.style.cssText = 'font-weight:800;letter-spacing:0.2px;margin-right:4px;';

		const btnNow = document.createElement('button');
		btnNow.textContent = '⬇ Перенести треки';
		btnNow.style.cssText = 'background:#fff;color:#070709;border:none;border-radius:11px;padding:7px 13px;font-weight:700;cursor:pointer;font-size:12px;';
		btnNow.onclick = () => {
			const bag = new Map();
			scrapePage(bag);
			const n = sendTracks(bag);
			lbl.textContent = n > 0 ? ('✓ Перенесено: ' + n) : 'Войди и открой треки';
		};

		const btnAll = document.createElement('button');
		btnAll.textContent = '⬇ Авто-скролл всех';
		btnAll.style.cssText = 'background:rgba(255,255,255,0.12);color:#fff;border:1px solid rgba(255,255,255,0.2);border-radius:11px;padding:7px 12px;font-weight:600;cursor:pointer;font-size:12px;';
		btnAll.onclick = async () => {
			const bag = new Map();
			let stagnant = 0, lastCount = 0;
			btnAll.disabled = true;
			for (let step = 0; step < 35; step++) {
				const cnt = scrapePage(bag);
				lbl.textContent = 'Собираем: ' + cnt + '…';
				if (cnt === lastCount) stagnant++; else stagnant = 0;
				lastCount = cnt;
				if (stagnant >= 4 && cnt > 0) break;
				window.scrollBy(0, 900);
				document.querySelectorAll('[role="main"], .main-view-container__scroll-node, .audio_page_content').forEach(el => { el.scrollTop += 900; });
				await new Promise(r => setTimeout(r, 320));
			}
			const n = sendTracks(bag);
			lbl.textContent = '✓ Собрано: ' + n;
			btnAll.disabled = false;
		};

		bar.appendChild(lbl);
		bar.appendChild(btnNow);
		bar.appendChild(btnAll);
		document.body.appendChild(bar);
	}
	if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', mountBar);
	else mountBar();
	setInterval(mountBar, 1500);
})();
)JS").arg(platformId).toUtf8();

		_accountWebview->init(syncJs);
		_accountWebview->navigate(startUrl);
		ShowToast(u"Войди в %1 и нажми «⬇ Перенести треки» внизу справа!"_q.arg(titleHint));
	}

	void importSoundCloudUserProfile() {
		const QString cid = ServiceToken(u"soundcloud"_q);
		if (cid.isEmpty()) {
			ShowToast(u"Сначала укажи SoundCloud client_id."_q);
			return;
		}
		bool ok = false;
		const QString uInput = QInputDialog::getText(
			this, u"Импорт лайков SoundCloud"_q,
			u"Вставь ссылку на свой профиль SoundCloud (например https://soundcloud.com/username):"_q,
			QLineEdit::Normal, u"https://soundcloud.com/"_q, &ok).trimmed();
		if (!ok || uInput.isEmpty()) return;

		QUrl resUrl(u"https://api-v2.soundcloud.com/resolve"_q);
		QUrlQuery rq;
		rq.addQueryItem(u"url"_q, uInput);
		rq.addQueryItem(u"client_id"_q, cid);
		resUrl.setQuery(rq);
		ShowToast(u"Загружаем лайки профиля SoundCloud…"_q);
		auto *mgr = (_proxyMgr && _proxyMgr->mode() == u"always"_q && _proxyMgr->hasWorkingProxy()) ? _proxyNet : _net;
		auto *rep = mgr->get(makeSoundCloudRequest(resUrl));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(rep, &QNetworkReply::finished, this, [=] {
			rep->deleteLater();
			if (!weak || rep->error() != QNetworkReply::NoError) {
				ShowToast(u"Не удалось найти профиль SoundCloud."_q);
				return;
			}
			const auto userObj = QJsonDocument::fromJson(rep->readAll()).object();
			const QString uid = QString::number(userObj[u"id"_q].toVariant().toLongLong());
			const QString uname = userObj[u"username"_q].toString(u"SoundCloud"_q);
			if (uid.isEmpty() || uid == u"0"_q) {
				ShowToast(u"Профиль не распознан."_q);
				return;
			}
			QUrl lkUrl(u"https://api-v2.soundcloud.com/users/%1/track_likes"_q.arg(uid));
			QUrlQuery lq;
			lq.addQueryItem(u"limit"_q, u"100"_q);
			lq.addQueryItem(u"client_id"_q, cid);
			lkUrl.setQuery(lq);
			auto *lkRep = mgr->get(makeSoundCloudRequest(lkUrl));
			connect(lkRep, &QNetworkReply::finished, weak, [=] {
				lkRep->deleteLater();
				if (!weak || lkRep->error() != QNetworkReply::NoError) {
					ShowToast(u"Не удалось загрузить лайки SoundCloud."_q);
					return;
				}
				const auto arr = QJsonDocument::fromJson(lkRep->readAll()).object()[u"collection"_q].toArray();
				MusicPlaylist pl;
				pl.id = u"sc_likes_%1"_q.arg(uid);
				pl.name = u"❤ SC Likes · "_q + uname;
				pl.accentColor = SourceColor(TrackSource::SoundCloud);
				for (const auto &v : arr) {
					const auto to = v.toObject()[u"track"_q].toObject();
					auto ct = parseSoundCloudTrackObj(to);
					if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
						pl.tracks.push_back(catalogToMusicTrack(ct));
					}
				}
				if (pl.tracks.empty()) {
					ShowToast(u"В профиле нет открытых лайков."_q);
					return;
				}
				Current().playlists.push_back(std::move(pl));
				Save();
				weak->_selectedPlaylist = int(Current().playlists.size()) - 1;
				weak->refreshPlaylists();
				weak->switchTab(2);
				ShowToast(u"❤ Импортировано %1 лайков SoundCloud!"_q.arg(Current().playlists.back().tracks.size()));
			});
		});
	}

	void connectOfficialService(int idx) {
		if (idx < 0 || idx >= int(Current().services.size())) return;
		auto &svc = Current().services[idx];
		QString prompt;
		if (svc.id == u"soundcloud"_q) {
			prompt = u"Enter your SoundCloud client_id (enables full SoundCloud search, playback & playlist URL import):"_q;
		} else if (svc.id == u"yandex"_q) {
			prompt = u"Enter your Yandex Music OAuth token (unencrypted streams only, zero DRM bypass; enables search, playback & Likes sync):"_q;
		} else {
			QDesktopServices::openUrl(QUrl(svc.authUrl));
			prompt = u"Enter official OAuth access token for %1:"_q.arg(svc.name);
		}
		bool ok = false;
		QString token = QInputDialog::getText(
			this, u"Configure "_q + svc.name, prompt, QLineEdit::Normal, svc.token, &ok).trimmed();
		if (!ok || token.isEmpty()) return;
		if (svc.id == u"yandex"_q && token.startsWith(u"OAuth "_q, Qt::CaseInsensitive)) {
			token = token.mid(6).trimmed();
		}
		if (svc.id == u"soundcloud"_q && token.startsWith(u"client_id="_q, Qt::CaseInsensitive)) {
			token = token.mid(10).trimmed();
		}
		svc.token = token;
		svc.connected = true;
		svc.accountLabel = (svc.id == u"soundcloud"_q)
			? u"Ready (SoundCloud API v2)"_q
			: (svc.id == u"yandex"_q ? u"Ready (Yandex OAuth · No-DRM)"_q : u"Connected (Official OAuth)"_q);
		Save();
		rebuildServicesUi();
		ShowToast(u"✓ %1 ready for search & playback!"_q.arg(svc.name));
	}

	// ============================================================================
	// REAL-TIME EQ APPLICATION ON BOTH TELEGRAM SONGS AND LOCAL TRACKS!
	// ============================================================================
	void applyEqLiveNow() {
		BumpLiveEqRevision();
		if (_mode == Mode::TelegramLive) {
			const auto mp = ::Media::Player::instance();
			const auto st = mp->getState(AudioMsgId::Type::Song);
			mp->setPlaybackSpeed(Current().eq.speedRatio);
			// Immediately re-buffer at current timestamp so user hears EQ change in <50ms!
			if (st.length > 0 && !::Media::Player::IsStoppedOrStopping(st.state)) {
				const double frac = std::clamp(double(st.position) / double(st.length), 0.0, 0.999);
				mp->finishSeeking(AudioMsgId::Type::Song, frac);
			}
		} else if (_localPlaying && !_currentLocalTrack.localPath.isEmpty()) {
			startLocalTrack(_currentLocalTrack, _currentPosSec);
		}
	}

	// ============================================================================
	// Unified Multi-Provider Search (Noverplay-style: TG + SoundCloud + Yandex + Deezer + Local)
	// Strictly NO DRM bypass / NO token spoofing — user's own official tokens & public APIs only!
	// ============================================================================
	void updateSearchStatus() {
		if (!_statusLbl) return;
		QStringList parts;
		if (!_tgTracks.empty()) parts << u"%1 TG"_q.arg(_tgTracks.size());
		if (!_vkMatchedIdx.empty()) parts << u"%1 VK"_q.arg(_vkMatchedIdx.size());
		if (_apiResult.ok && !_apiResult.groups.empty()) {
			QStringList ps;
			for (const auto &g : _apiResult.groups) {
				if (g.status == u"unsupported"_q) continue;
				const QString tag = g.provider.left(3).toUpper();
				ps << (g.status == u"ok"_q ? u"%1:%2"_q.arg(tag).arg(g.trackCount) : u"%1:%2"_q.arg(tag, g.status));
			}
			if (!ps.isEmpty()) parts << (u"API["_q + ps.join(u" "_q) + u"]"_q);
		}
		if (!_ymTracks.empty()) parts << u"%1 YM"_q.arg(_ymTracks.size());
		if (!_catalogTracks.empty()) parts << u"%1 iTunes"_q.arg(_catalogTracks.size());
		if (!_scTracks.empty()) parts << u"%1 SC"_q.arg(_scTracks.size());
		if (!_audiusTracks.empty()) parts << u"%1 AU"_q.arg(_audiusTracks.size());
		if (parts.isEmpty()) parts << u"0 треков"_q;
		_statusLbl->setText(parts.join(u" · "_q));
	}

	static QNetworkRequest makeSoundCloudRequest(const QUrl &url) {
		QNetworkRequest req(url);
		req.setTransferTimeout(5000);
		req.setRawHeader("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");
		req.setRawHeader("Accept", "application/json, text/javascript, */*; q=0.1");
		req.setRawHeader("Origin", "https://soundcloud.com");
		req.setRawHeader("Referer", "https://soundcloud.com/");
		req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
		return req;
	}

	static QNetworkRequest makeMediaDownloadRequest(const QUrl &url) {
		QNetworkRequest req(url);
		req.setTransferTimeout(8000);
		req.setRawHeader("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");
		req.setRawHeader("Accept", "*/*");
		req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
		return req;
	}

	static QNetworkRequest makeYandexRequest(const QUrl &url, const QString &oauthToken) {
		QString clean = oauthToken.trimmed();
		if (clean.startsWith(u"OAuth "_q, Qt::CaseInsensitive)) {
			clean = clean.mid(6).trimmed();
		}
		QNetworkRequest req(url);
		req.setRawHeader("Authorization", ("OAuth " + clean).toUtf8());
		req.setRawHeader("User-Agent", "Yandex-Music-API");
		req.setRawHeader("Accept", "application/json");
		req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
		return req;
	}

	static bool hasOpenFullSoundCloudStream(const QJsonObject &o) {
		const QString access = o[u"access"_q].toString().toLower();
		const QString policy = o[u"policy"_q].toString().toUpper();
		if (access == u"blocked"_q || access == u"preview"_q || policy == u"BLOCK"_q) {
			return false;
		}
		if (o.contains(u"streamable"_q) && !o[u"streamable"_q].toBool(true)) {
			return false;
		}
		const auto trans = o[u"media"_q].toObject()[u"transcodings"_q].toArray();
		if (trans.isEmpty()) {
			// Some playlist stubs omit `media`, allow them to resolve on click.
			return !o.contains(u"media"_q);
		}
		for (const auto &tv : trans) {
			const auto to = tv.toObject();
			if (to[u"snipped"_q].toBool(false)) continue;
			const QString proto = to[u"format"_q].toObject()[u"protocol"_q].toString().toLower();
			if ((proto == u"progressive"_q || proto == u"hls"_q) && !to[u"url"_q].toString().isEmpty()) {
				return true;
			}
		}
		return false;
	}

	static CatalogTrackRef parseSoundCloudTrackObj(const QJsonObject &o) {
		CatalogTrackRef ct;
		ct.source = TrackSource::SoundCloud;
		ct.id = QString::number(o[u"id"_q].toVariant().toLongLong());
		ct.title = o[u"title"_q].toString().trimmed();
		const auto user = o[u"user"_q].toObject();
		ct.artist = user[u"username"_q].toString().trimmed();
		if (ct.artist.isEmpty()) ct.artist = u"SoundCloud Artist"_q;
		ct.artistId = QString::number(user[u"id"_q].toVariant().toLongLong());
		ct.durationSec = int(o[u"duration"_q].toVariant().toLongLong() / 1000);
		QString art = o[u"artwork_url"_q].toString();
		if (art.isEmpty()) art = user[u"avatar_url"_q].toString();
		if (!art.isEmpty()) art.replace(u"-large."_q, u"-t300x300."_q);
		ct.coverUrl = art;
		ct.externalUrl = o[u"permalink_url"_q].toString();
		ct.trackAuthorization = o[u"track_authorization"_q].toString();
		return ct;
	}

	static CatalogTrackRef parseAudiusTrackObj(const QJsonObject &o) {
		CatalogTrackRef ct;
		ct.source = TrackSource::Audius;
		ct.id = o[u"id"_q].toString().trimmed();
		ct.title = o[u"title"_q].toString().trimmed();
		const auto user = o[u"user"_q].toObject();
		ct.artist = user[u"name"_q].toString().trimmed();
		if (ct.artist.isEmpty()) ct.artist = user[u"handle"_q].toString().trimmed();
		if (ct.artist.isEmpty()) ct.artist = u"Audius Artist"_q;
		ct.artistId = user[u"id"_q].toString();
		ct.durationSec = o[u"duration"_q].toInt();
		const auto art = o[u"artwork"_q].toObject();
		ct.coverUrl = art[u"480x480"_q].toString();
		if (ct.coverUrl.isEmpty()) ct.coverUrl = art[u"150x150"_q].toString();
		const QString perm = o[u"permalink"_q].toString();
		ct.externalUrl = perm.isEmpty() ? QString() : (u"https://audius.co"_q + perm);
		return ct;
	}

	static CatalogTrackRef parseYandexTrackObj(const QJsonObject &o) {
		CatalogTrackRef ct;
		ct.source = TrackSource::YandexMusic;
		ct.id = o[u"id"_q].isString()
			? o[u"id"_q].toString()
			: QString::number(o[u"id"_q].toVariant().toLongLong());
		ct.title = o[u"title"_q].toString().trimmed();
		const auto version = o[u"version"_q].toString().trimmed();
		if (!version.isEmpty() && !ct.title.contains(version, Qt::CaseInsensitive)) {
			ct.title += u" (%1)"_q.arg(version);
		}
		QStringList artistNames;
		const auto artists = o[u"artists"_q].toArray();
		for (const auto &av : artists) {
			const auto ao = av.toObject();
			const auto n = ao[u"name"_q].toString().trimmed();
			if (!n.isEmpty()) artistNames << n;
			if (ct.artistId.isEmpty() && ao.contains(u"id"_q)) {
				ct.artistId = QString::number(ao[u"id"_q].toVariant().toLongLong());
			}
		}
		ct.artist = artistNames.isEmpty() ? u"Yandex Music"_q : artistNames.join(u", "_q);
		const auto albums = o[u"albums"_q].toArray();
		if (!albums.isEmpty()) {
			ct.album = albums.first().toObject()[u"title"_q].toString();
		}
		ct.durationSec = int(o[u"durationMs"_q].toVariant().toLongLong() / 1000);
		QString cov = o[u"coverUri"_q].toString();
		if (cov.isEmpty() && !albums.isEmpty()) {
			cov = albums.first().toObject()[u"coverUri"_q].toString();
		}
		if (!cov.isEmpty()) {
			cov.replace(u"%%"_q, u"400x400"_q);
			if (!cov.startsWith(u"http"_q)) cov = u"https://"_q + cov;
			ct.coverUrl = cov;
		}
		ct.externalUrl = u"https://music.yandex.ru/track/%1"_q.arg(ct.id);
		return ct;
	}

	void configureMusicApiBackend() {
		bool ok1 = false;
		const QString url = QInputDialog::getText(
			this, u"Configure xogram-music-api"_q,
			u"Backend Base URL (e.g. https://194.147.221.8:2096/xogram-music):"_q,
			QLineEdit::Normal, Current().apiBaseUrl, &ok1).trimmed();
		if (!ok1) return;
		bool ok2 = false;
		const QString key = QInputDialog::getText(
			this, u"Configure xogram-music-api"_q,
			u"API Key (X-Xogram-Api-Key):"_q,
			QLineEdit::Password, Current().apiKey, &ok2).trimmed();
		if (!ok2) return;
		Current().apiBaseUrl = url;
		Current().apiKey = key;
		Save();
		if (_api) _api->configure(Current().apiBaseUrl, Current().apiKey);
		rebuildServicesUi();
		ShowToast(u"✓ xogram-music-api updated!"_q);
	}

	void configureTgMusicChannels() {
		bool ok = false;
		const QString cur = Current().tgMusicChannels.join(u", "_q);
		const QString val = QInputDialog::getText(
			this, u"Telegram Music Channels"_q,
			u"Comma-separated public @channels or chat names to include in full-track search:"_q,
			QLineEdit::Normal, cur, &ok).trimmed();
		if (!ok) return;
		Current().tgMusicChannels.clear();
		for (const auto &part : val.split(',', Qt::SkipEmptyParts)) {
			const auto clean = part.trimmed();
			if (!clean.isEmpty()) Current().tgMusicChannels << clean;
		}
		Save();
		rebuildServicesUi();
		ShowToast(u"✓ Saved %1 Telegram music channels."_q.arg(Current().tgMusicChannels.size()));
	}

	void runUnifiedSearch(const QString &query) {
		if (_explicitPreviewBtn) _explicitPreviewBtn->setVisible(false);
		const uint64_t gen = _api ? _api->nextSearchGeneration() : (++_activeSearchGen);
		_activeSearchGen = gen;

		searchTelegramMusic(query);
		// Instant local VK Music Library filter (0ms!)
		_vkMatchedIdx.clear();
		const auto &vkLib = Current().vkLibrary;
		const QString qLow = query.toLower();
		for (int i = 0; i < int(vkLib.size()); ++i) {
			if (qLow.isEmpty() || vkLib[i].title.toLower().contains(qLow) || vkLib[i].artist.toLower().contains(qLow)) {
				_vkMatchedIdx.push_back(i);
			}
		}
		if (!query.isEmpty()) {
			if (_statusLbl) _statusLbl->setText(u"Ищем по площадкам…"_q);
			// 1. xogram-music-api backend (if configured & reachable, fast 3.5s timeout)
			if (_api && _api->isConfigured()) {
				const auto weak = QPointer<MusicHubWidget>(this);
				_api->search(query, _searchType, 25, gen, [=](uint64_t rGen, ApiSearchResult res) {
					if (!weak || weak->_activeSearchGen != rGen) return;
					weak->_apiResult = std::move(res);
					weak->updateSearchStatus();
					weak->refreshCombinedList();
				});
			} else {
				_apiResult = {};
			}
			// 2. Direct multi-platform search in parallel (works ALWAYS without VPN/VPS!)
			if (_searchType == u"lyrics"_q) {
				searchLrclibDirect(query, gen);
			} else {
				// Yandex Music Public/OAuth search (tracks + artists + albums + covers!)
				searchYandexMusic(query, gen);
				// iTunes Public Catalog search (tracks + albums + high-res 400x400 covers!)
				searchPublicCatalog(query, gen);
				if (_searchType == u"all"_q || _searchType == u"tracks"_q) {
					if (!ServiceToken(u"soundcloud"_q).isEmpty()) searchSoundCloud(query, gen);
					else _scTracks.clear();
				} else {
					_scTracks.clear();
				}
			}
			refreshCombinedList();
		} else {
			if (_api) _api->abortActiveSearch();
			_apiResult = {};
			_scTracks.clear();
			_ymTracks.clear();
			_audiusTracks.clear();
			_catalogTracks.clear();
			_directArtists.clear();
			_directAlbums.clear();
			_directLyrics.clear();
			refreshCombinedList();
		}
	}

	void searchLrclibDirect(const QString &query, uint64_t gen) {
		QUrl url(u"https://lrclib.net/api/search"_q);
		QUrlQuery q;
		q.addQueryItem(u"q"_q, query);
		url.setQuery(q);
		QNetworkRequest req(url);
		req.setTransferTimeout(5000);
		req.setRawHeader("User-Agent", "xogram/1.0 (https://t.me/xogramo)");
		auto *rep = _net->get(req);
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(rep, &QNetworkReply::finished, this, [=] {
			rep->deleteLater();
			if (!weak || weak->_activeSearchGen != gen || rep->error() != QNetworkReply::NoError) return;
			const auto arr = QJsonDocument::fromJson(rep->readAll()).array();
			weak->_directLyrics.clear();
			const QString qLow = query.toLower();
			for (const auto &v : arr) {
				const auto o = v.toObject();
				CanonicalTrackMeta m;
				m.provider = u"lrclib"_q;
				m.externalId = QString::number(o[u"id"_q].toVariant().toLongLong());
				m.title = o[u"trackName"_q].toString();
				const auto art = o[u"artistName"_q].toString();
				if (!art.isEmpty()) m.artists << art;
				m.album = o[u"albumName"_q].toString();
				m.durationMs = int(o[u"duration"_q].toDouble() * 1000.0);
				m.sourceBadges << u"LRCLIB"_q;
				const QString plain = o[u"plainLyrics"_q].toString();
				if (!plain.isEmpty()) {
					for (const auto &ln : plain.split('\n')) {
						if (ln.toLower().contains(qLow)) {
							m.lyricsSnippet = ln.trimmed().left(80);
							break;
						}
					}
					if (m.lyricsSnippet.isEmpty()) m.lyricsSnippet = plain.section('\n', 0, 0).trimmed().left(80);
				}
				if (!m.title.isEmpty()) weak->_directLyrics.push_back(std::move(m));
				if (weak->_directLyrics.size() >= 25) break;
			}
			weak->updateSearchStatus();
			weak->refreshCombinedList();
		});
	}

	void searchAudius(const QString &query) {
		if (query.isEmpty()) return;
		QUrl url(u"https://api.audius.co/v1/tracks/search"_q);
		QUrlQuery q;
		q.addQueryItem(u"query"_q, query);
		q.addQueryItem(u"limit"_q, u"20"_q);
		url.setQuery(q);
		auto *reply = _net->get(makeMediaDownloadRequest(url));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || reply->error() != QNetworkReply::NoError) return;
			const auto arr = QJsonDocument::fromJson(reply->readAll()).object()[u"data"_q].toArray();
			weak->_audiusTracks.clear();
			for (const auto &v : arr) {
				const auto o = v.toObject();
				if (!o[u"is_streamable"_q].toBool(true)) continue;
				auto ct = parseAudiusTrackObj(o);
				if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
					weak->_audiusTracks.push_back(std::move(ct));
				}
			}
			weak->updateSearchStatus();
			weak->refreshCombinedList();
		});
	}

	void searchSoundCloud(const QString &query, uint64_t gen = 0, bool useProxy = false, int proxyRetries = 1) {
		const QString cid = ServiceToken(u"soundcloud"_q);
		if (cid.isEmpty() || query.isEmpty()) return;
		QUrl url(u"https://api-v2.soundcloud.com/search/tracks"_q);
		QUrlQuery q;
		q.addQueryItem(u"q"_q, query);
		q.addQueryItem(u"limit"_q, u"40"_q);
		q.addQueryItem(u"linked_partitioning"_q, u"true"_q);
		q.addQueryItem(u"access"_q, u"playable"_q);
		q.addQueryItem(u"client_id"_q, cid);
		url.setQuery(q);

		const bool forceProxy = useProxy || (_proxyMgr && _proxyMgr->mode() == u"always"_q && _proxyMgr->hasWorkingProxy());
		if (forceProxy && _proxyMgr) _proxyMgr->applyTo(_proxyNet);
		auto *mgr = forceProxy ? _proxyNet : _net;

		auto *reply = mgr->get(makeSoundCloudRequest(url));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || (gen != 0 && weak->_activeSearchGen != gen)) return;
			if (reply->error() != QNetworkReply::NoError) {
				const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				if (code == 401 || code == 403) {
					ShowToast(u"SoundCloud client_id устарел/неверен (HTTP %1) — обнови в Источниках."_q.arg(code));
					return;
				}
				if (forceProxy && proxyRetries > 0 && weak->_proxyMgr && weak->_proxyMgr->reportActiveFailure()) {
					weak->searchSoundCloud(query, gen, true, proxyRetries - 1);
				} else if (!forceProxy && weak->_proxyMgr && weak->_proxyMgr->mode() != u"off"_q) {
					weak->_proxyMgr->ensureReady([weak, query, gen](bool ok) {
						if (weak && ok && (gen == 0 || weak->_activeSearchGen == gen)) {
							weak->searchSoundCloud(query, gen, true, 1);
						}
					});
				}
				return;
			}
			const auto arr = QJsonDocument::fromJson(reply->readAll()).object()[u"collection"_q].toArray();
			std::vector<CatalogTrackRef> found;
			for (const auto &v : arr) {
				const auto o = v.toObject();
				if (!hasOpenFullSoundCloudStream(o)) continue;
				auto ct = parseSoundCloudTrackObj(o);
				if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
					found.push_back(std::move(ct));
				}
			}
			// Geo-block auto-unblock: if RU IP returned tracks but 0 open full streams (e.g. major labels),
			// transparently re-query via our verified free proxy pool!
			if (found.empty() && !arr.isEmpty() && !forceProxy && weak->_proxyMgr && weak->_proxyMgr->mode() != u"off"_q) {
				weak->_proxyMgr->ensureReady([weak, query, gen](bool ok) {
					if (weak && ok && (gen == 0 || weak->_activeSearchGen == gen)) {
						weak->searchSoundCloud(query, gen, true, 1);
					}
				});
				return;
			}
			weak->_scTracks = std::move(found);
			weak->updateSearchStatus();
			weak->refreshCombinedList();
		});
	}

	void searchYandexMusic(const QString &query, uint64_t gen = 0) {
		if (query.isEmpty()) return;
		const QString tok = ServiceToken(u"yandex"_q);
		QUrl url(u"https://api.music.yandex.net/search"_q);
		QUrlQuery q;
		q.addQueryItem(u"text"_q, query);
		q.addQueryItem(u"type"_q, u"all"_q);
		q.addQueryItem(u"page"_q, u"0"_q);
		url.setQuery(q);
		QNetworkRequest req = tok.isEmpty() ? QNetworkRequest(url) : makeYandexRequest(url, tok);
		if (tok.isEmpty()) {
			req.setRawHeader("User-Agent", "Yandex-Music-API");
			req.setRawHeader("Accept", "application/json");
		}
		req.setTransferTimeout(5000);
		auto *reply = _net->get(req);
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || (gen != 0 && weak->_activeSearchGen != gen)) return;
			if (reply->error() != QNetworkReply::NoError) return;
			const auto res = QJsonDocument::fromJson(reply->readAll()).object()[u"result"_q].toObject();
			const auto trArr = res[u"tracks"_q].toObject()[u"results"_q].toArray();
			weak->_ymTracks.clear();
			for (const auto &v : trArr) {
				auto ct = parseYandexTrackObj(v.toObject());
				if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
					weak->_ymTracks.push_back(std::move(ct));
				}
			}
			weak->_directArtists.clear();
			for (const auto &v : res[u"artists"_q].toObject()[u"results"_q].toArray()) {
				const auto ao = v.toObject();
				ApiArtistCard a;
				a.provider = u"yandex"_q;
				a.externalId = QString::number(ao[u"id"_q].toVariant().toLongLong());
				a.name = ao[u"name"_q].toString().trimmed();
				QString cov = ao[u"cover"_q].toObject()[u"uri"_q].toString();
				if (!cov.isEmpty()) {
					cov.replace(u"%%"_q, u"400x400"_q);
					if (!cov.startsWith(u"http"_q)) cov = u"https://"_q + cov;
					a.coverUrl = cov;
				}
				a.albums = ao[u"counts"_q].toObject()[u"directAlbums"_q].toInt();
				a.fans = ao[u"counts"_q].toObject()[u"tracks"_q].toInt();
				if (!a.name.isEmpty()) weak->_directArtists.push_back(std::move(a));
			}
			weak->_directAlbums.clear();
			for (const auto &v : res[u"albums"_q].toObject()[u"results"_q].toArray()) {
				const auto alo = v.toObject();
				ApiAlbumCard al;
				al.provider = u"yandex"_q;
				al.externalId = QString::number(alo[u"id"_q].toVariant().toLongLong());
				al.title = alo[u"title"_q].toString().trimmed();
				const auto arts = alo[u"artists"_q].toArray();
				if (!arts.isEmpty()) al.artist = arts.first().toObject()[u"name"_q].toString();
				al.trackCount = alo[u"trackCount"_q].toInt();
				QString cov = alo[u"coverUri"_q].toString();
				if (!cov.isEmpty()) {
					cov.replace(u"%%"_q, u"400x400"_q);
					if (!cov.startsWith(u"http"_q)) cov = u"https://"_q + cov;
					al.coverUrl = cov;
				}
				if (!al.title.isEmpty()) weak->_directAlbums.push_back(std::move(al));
			}
			weak->updateSearchStatus();
			weak->refreshCombinedList();
		});
	}

	void searchTelegramMusic(const QString &query, Fn<void(bool foundFirst)> onDone = nullptr) {
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (!controller) return;
		auto &session = controller->session();
		if (query.isEmpty() && _statusLbl) _statusLbl->setText(u"Загрузка медиатеки…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);

		session.api().request(MTPmessages_SearchGlobal(
			MTP_flags(MTPmessages_SearchGlobal::Flag(0)),
			MTP_int(0), MTPInputChannel(),
			MTP_string(query),
			MTP_inputMessagesFilterMusic(),
			MTP_int(0), MTP_int(0), MTP_int(0),
			MTP_inputPeerEmpty(), MTP_int(0), MTP_int(60)
		)).done([=, &session](const MTPmessages_Messages &result) {
			if (!weak) return;
			const QVector<MTPMessage> *messages = nullptr;
			result.match([](const MTPDmessages_messagesNotModified &) {
			}, [&](const auto &data) {
				session.data().processUsers(data.vusers());
				session.data().processChats(data.vchats());
				messages = &data.vmessages().v;
			});
			weak->_tgTracks.clear();
			if (messages) {
				for (const auto &m : *messages) {
					const auto item = session.data().addNewMessage(m, MessageFlags(), NewMessageType::Existing);
					if (!item) continue;
					const auto doc = item->media() ? item->media()->document() : nullptr;
					if (!doc || !doc->isAudioFile()) continue;
					TelegramTrackRef ref;
					ref.doc = doc;
					ref.fullId = item->fullId();
					if (const auto s = doc->song()) {
						ref.title = s->title.trimmed();
						ref.artist = s->performer.trimmed();
					}
					if (ref.title.isEmpty()) ref.title = doc->filename().isEmpty() ? u"Audio Track"_q : doc->filename();
					if (ref.artist.isEmpty()) ref.artist = u"Telegram Audio"_q;
					ref.durationSec = int(doc->duration() / 1000);
					weak->_tgTracks.push_back(std::move(ref));
				}
			}
			// Populate vibe card artist subtitle from user's real Telegram library!
			if (query.isEmpty() && !weak->_tgTracks.empty() && !weak->_vibeCards.empty()) {
				QStringList arts;
				for (const auto &tg : weak->_tgTracks) {
					if (!tg.artist.isEmpty() && tg.artist != u"Telegram Audio"_q && !arts.contains(tg.artist)) {
						arts << tg.artist;
						if (arts.size() >= 4) break;
					}
				}
				if (!arts.isEmpty()) {
					weak->_vibeCards[0]->setSubtitle(arts.join(u", "_q) + u" и ещё…"_q);
				}
			}
			weak->updateSearchStatus();
			weak->refreshCombinedList();
			if (onDone) onDone(!weak->_tgTracks.empty());
		}).fail([=](const MTP::Error &) {
			if (weak) weak->updateSearchStatus();
			if (onDone) onDone(false);
		}).send();
	}

	void searchPublicCatalog(const QString &query, uint64_t gen = 0) {
		QUrl url(u"https://itunes.apple.com/search"_q);
		QUrlQuery q;
		q.addQueryItem(u"term"_q, query);
		q.addQueryItem(u"media"_q, u"music"_q);
		q.addQueryItem(u"entity"_q, u"song"_q);
		q.addQueryItem(u"limit"_q, u"25"_q);
		url.setQuery(q);
		QNetworkRequest req(url);
		req.setTransferTimeout(5000);
		auto *reply = _net->get(req);
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || (gen != 0 && weak->_activeSearchGen != gen) || reply->error() != QNetworkReply::NoError) return;
			const auto arr = QJsonDocument::fromJson(reply->readAll()).object()[u"results"_q].toArray();
			weak->_catalogTracks.clear();
			for (const auto &v : arr) {
				const auto o = v.toObject();
				CatalogTrackRef ct;
				ct.source = TrackSource::WebLink;
				ct.id = QString::number(o[u"trackId"_q].toVariant().toLongLong());
				ct.title = o[u"trackName"_q].toString().trimmed();
				ct.artist = o[u"artistName"_q].toString().trimmed();
				ct.artistId = QString::number(o[u"artistId"_q].toVariant().toLongLong());
				ct.album = o[u"collectionName"_q].toString().trimmed();
				QString art = o[u"artworkUrl100"_q].toString();
				if (!art.isEmpty()) art.replace(u"100x100"_q, u"400x400"_q);
				ct.coverUrl = art;
				ct.durationSec = int(o[u"trackTimeMillis"_q].toVariant().toLongLong() / 1000);
				ct.previewUrl = o[u"previewUrl"_q].toString();
				ct.externalUrl = o[u"trackViewUrl"_q].toString();
				if (!ct.title.isEmpty()) weak->_catalogTracks.push_back(std::move(ct));
			}
			weak->updateSearchStatus();
			weak->refreshCombinedList();
		});
	}

	void loadArtistByName(const QString &name) {
		if (name.isEmpty()) return;
		_currentArtistName = name;
		_artistNameLbl->setText(name);
		_artistStatsLbl->setText(u"Загрузка дискографии и треков…"_q);
		_artistSearchEdit->setText(name);
		switchTab(1);

		const auto weak = QPointer<MusicHubWidget>(this);
		// Primary: iTunes Song Search (HTTP 200 directly everywhere, high-res artwork + top tracks!)
		QUrl itUrl(u"https://itunes.apple.com/search"_q);
		QUrlQuery iq;
		iq.addQueryItem(u"term"_q, name);
		iq.addQueryItem(u"media"_q, u"music"_q);
		iq.addQueryItem(u"entity"_q, u"song"_q);
		iq.addQueryItem(u"limit"_q, u"25"_q);
		itUrl.setQuery(iq);
		QNetworkRequest iReq(itUrl);
		iReq.setTransferTimeout(5000);
		auto *topRep = _net->get(iReq);
		connect(topRep, &QNetworkReply::finished, this, [=] {
			topRep->deleteLater();
			if (!weak || topRep->error() != QNetworkReply::NoError) return;
			const auto arr = QJsonDocument::fromJson(topRep->readAll()).object()[u"results"_q].toArray();
			weak->_artistTopTracks.clear();
			weak->_artistTracksList->clear();
			QString avatarUrl;
			for (const auto &v : arr) {
				const auto o = v.toObject();
				CatalogTrackRef ct;
				ct.source = TrackSource::WebLink;
				ct.id = QString::number(o[u"trackId"_q].toVariant().toLongLong());
				ct.title = o[u"trackName"_q].toString().trimmed();
				ct.artist = o[u"artistName"_q].toString().trimmed();
				ct.artistId = QString::number(o[u"artistId"_q].toVariant().toLongLong());
				ct.album = o[u"collectionName"_q].toString().trimmed();
				QString art = o[u"artworkUrl100"_q].toString();
				if (!art.isEmpty()) art.replace(u"100x100"_q, u"400x400"_q);
				ct.coverUrl = art;
				if (avatarUrl.isEmpty() && !art.isEmpty()) avatarUrl = art;
				ct.durationSec = int(o[u"trackTimeMillis"_q].toVariant().toLongLong() / 1000);
				ct.previewUrl = o[u"previewUrl"_q].toString();
				ct.externalUrl = o[u"trackViewUrl"_q].toString();
				if (ct.title.isEmpty()) continue;

				auto *it = new QListWidgetItem(weak->_artistTracksList);
				it->setText(u"%1 — %2"_q.arg(ct.artist, ct.title));
				it->setData(RoleTitle, ct.title);
				it->setData(RoleArtist, ct.album.isEmpty() ? ct.artist : ct.album);
				it->setData(RoleBadge, u"#%1"_q.arg(weak->_artistTopTracks.size() + 1));
				it->setData(RoleBadgeColor, QColor(0x63, 0x66, 0xf1));
				it->setData(RoleDuration, FormatSec(ct.durationSec));
				it->setData(RoleCoverUrl, ct.coverUrl);
				weak->requestCoverArt(ct.coverUrl);
				weak->_artistTopTracks.push_back(std::move(ct));
			}
			weak->_artistStatsLbl->setText(u"%1 треков · iTunes + Telegram / OAuth"_q.arg(weak->_artistTopTracks.size()));
			if (!avatarUrl.isEmpty()) {
				QNetworkRequest imgReq((QUrl(avatarUrl)));
				imgReq.setTransferTimeout(4500);
				auto *imgRep = weak->_net->get(imgReq);
				connect(imgRep, &QNetworkReply::finished, weak, [=] {
					imgRep->deleteLater();
					if (!weak || imgRep->error() != QNetworkReply::NoError) return;
					QImage img;
					if (img.loadFromData(imgRep->readAll())) {
						weak->_artistAvatarLbl->setPixmap(MakeRoundedCoverPixmap(img, 76, 38));
					}
				});
			}
		});
	}

	static MusicTrack catalogToMusicTrack(const CatalogTrackRef &ct) {
		MusicTrack t;
		t.id = ct.id;
		t.providerTrackId = ct.id;
		t.title = ct.title;
		t.artist = ct.artist;
		t.artistId = ct.artistId;
		t.album = ct.album;
		t.durationSec = ct.durationSec;
		t.coverUrl = ct.coverUrl;
		t.externalUrl = ct.previewUrl.isEmpty() ? ct.externalUrl : ct.previewUrl;
		t.source = ct.source;
		return t;
	}

	void importPlaylistByUrl() {
		bool ok = false;
		const QString urlStr = QInputDialog::getText(
			this, u"Import Playlist URL"_q,
			u"Paste SoundCloud, Yandex Music, or public Deezer playlist URL:"_q,
			QLineEdit::Normal, QString(), &ok).trimmed();
		if (!ok || urlStr.isEmpty()) return;

		if (urlStr.contains(u"soundcloud.com"_q, Qt::CaseInsensitive)) {
			importSoundCloudPlaylistUrl(urlStr);
			return;
		}
		if (urlStr.contains(u"music.yandex."_q, Qt::CaseInsensitive)) {
			importYandexPlaylistUrl(urlStr);
			return;
		}
		if (urlStr.contains(u"deezer.com"_q, Qt::CaseInsensitive)) {
			importDeezerPlaylistUrl(urlStr);
			return;
		}
		ShowToast(u"Supported URLs: soundcloud.com, music.yandex.ru, deezer.com/playlist/…"_q);
	}

	void importSoundCloudPlaylistUrl(const QString &urlStr) {
		const QString cid = ServiceToken(u"soundcloud"_q);
		if (cid.isEmpty()) {
			ShowToast(u"Set your SoundCloud client_id in Services tab first."_q);
			switchTab(4);
			return;
		}
		QUrl url(u"https://api-v2.soundcloud.com/resolve"_q);
		QUrlQuery q;
		q.addQueryItem(u"url"_q, urlStr);
		q.addQueryItem(u"client_id"_q, cid);
		url.setQuery(q);
		ShowToast(u"Resolving SoundCloud playlist…"_q);
		auto *reply = _net->get(makeSoundCloudRequest(url));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || reply->error() != QNetworkReply::NoError) {
				ShowToast(u"Could not resolve SoundCloud playlist URL."_q);
				return;
			}
			const auto root = QJsonDocument::fromJson(reply->readAll()).object();
			MusicPlaylist pl;
			pl.id = u"sc_%1"_q.arg(QString::number(root[u"id"_q].toVariant().toLongLong()));
			pl.name = root[u"title"_q].toString(u"SoundCloud Playlist"_q);
			pl.accentColor = SourceColor(TrackSource::SoundCloud);

			QStringList missingIds;
			for (const auto &v : root[u"tracks"_q].toArray()) {
				const auto o = v.toObject();
				if (o.contains(u"title"_q) && !o[u"title"_q].toString().isEmpty()) {
					pl.tracks.push_back(catalogToMusicTrack(parseSoundCloudTrackObj(o)));
				} else if (o.contains(u"id"_q) && missingIds.size() < 50) {
					missingIds << QString::number(o[u"id"_q].toVariant().toLongLong());
				}
			}

			auto finishSave = [weak](MusicPlaylist readyPl) {
				if (!weak) return;
				if (readyPl.tracks.empty()) {
					ShowToast(u"SoundCloud playlist has no playable tracks."_q);
					return;
				}
				Current().playlists.push_back(std::move(readyPl));
				Save();
				weak->_selectedPlaylist = int(Current().playlists.size()) - 1;
				weak->refreshPlaylists();
				ShowToast(u"Imported %1 SoundCloud tracks!"_q.arg(Current().playlists.back().tracks.size()));
			};

			if (missingIds.isEmpty()) {
				finishSave(std::move(pl));
				return;
			}
			// Hydrate partial track stubs (Noverplay pattern: /tracks?ids=...)
			QUrl hUrl(u"https://api-v2.soundcloud.com/tracks"_q);
			QUrlQuery hq;
			hq.addQueryItem(u"ids"_q, missingIds.join(u","_q));
			hq.addQueryItem(u"client_id"_q, cid);
			hUrl.setQuery(hq);
			auto *hRep = weak->_net->get(makeSoundCloudRequest(hUrl));
			auto sharedPl = std::make_shared<MusicPlaylist>(std::move(pl));
			connect(hRep, &QNetworkReply::finished, weak, [=] {
				hRep->deleteLater();
				if (!weak) return;
				if (hRep->error() == QNetworkReply::NoError) {
					for (const auto &v : QJsonDocument::fromJson(hRep->readAll()).array()) {
						auto ct = parseSoundCloudTrackObj(v.toObject());
						if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
							sharedPl->tracks.push_back(catalogToMusicTrack(ct));
						}
					}
				}
				finishSave(std::move(*sharedPl));
			});
		});
	}

	void importYandexPlaylistUrl(const QString &urlStr) {
		const QString tok = ServiceToken(u"yandex"_q);
		if (tok.isEmpty()) {
			ShowToast(u"Set your Yandex OAuth token in Services tab first."_q);
			switchTab(4);
			return;
		}
		QUrl apiUrl;
		const auto mUser = QRegularExpression(u"users/([^/?#]+)/playlists/(\\d+)"_q).match(urlStr);
		const auto mUuid = QRegularExpression(u"playlists/([a-zA-Z0-9._-]+)"_q).match(urlStr);
		if (mUser.hasMatch()) {
			apiUrl = QUrl(u"https://api.music.yandex.net/users/%1/playlists/%2"_q
				.arg(mUser.captured(1), mUser.captured(2)));
		} else if (mUuid.hasMatch()) {
			apiUrl = QUrl(u"https://api.music.yandex.net/playlist/%1"_q.arg(mUuid.captured(1)));
		} else {
			ShowToast(u"Unrecognized Yandex Music playlist URL."_q);
			return;
		}
		ShowToast(u"Fetching Yandex Music playlist…"_q);
		auto *reply = _net->get(makeYandexRequest(apiUrl, tok));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || reply->error() != QNetworkReply::NoError) {
				ShowToast(u"Could not fetch Yandex Music playlist."_q);
				return;
			}
			const auto res = QJsonDocument::fromJson(reply->readAll()).object()[u"result"_q].toObject();
			MusicPlaylist pl;
			pl.id = u"ym_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
			pl.name = res[u"title"_q].toString(u"Yandex Playlist"_q);
			pl.accentColor = SourceColor(TrackSource::YandexMusic);
			for (const auto &v : res[u"tracks"_q].toArray()) {
				const auto item = v.toObject();
				const auto trObj = item.contains(u"track"_q) ? item[u"track"_q].toObject() : item;
				auto ct = parseYandexTrackObj(trObj);
				if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
					pl.tracks.push_back(catalogToMusicTrack(ct));
				}
			}
			if (pl.tracks.empty()) {
				ShowToast(u"Yandex playlist has no tracks."_q);
				return;
			}
			Current().playlists.push_back(std::move(pl));
			Save();
			weak->_selectedPlaylist = int(Current().playlists.size()) - 1;
			weak->refreshPlaylists();
			ShowToast(u"Imported %1 Yandex tracks!"_q.arg(Current().playlists.back().tracks.size()));
		});
	}

	void syncYandexUserLikes() {
		const QString tok = ServiceToken(u"yandex"_q);
		if (tok.isEmpty()) {
			ShowToast(u"Set your Yandex OAuth token first."_q);
			return;
		}
		ShowToast(u"Syncing Yandex Likes…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);
		auto *stRep = _net->get(makeYandexRequest(QUrl(u"https://api.music.yandex.net/account/status"_q), tok));
		connect(stRep, &QNetworkReply::finished, this, [=] {
			stRep->deleteLater();
			if (!weak || stRep->error() != QNetworkReply::NoError) {
				ShowToast(u"Yandex auth failed — check OAuth token."_q);
				return;
			}
			const auto uid = QJsonDocument::fromJson(stRep->readAll())
				.object()[u"result"_q].toObject()[u"account"_q].toObject()[u"uid"_q].toVariant().toString();
			if (uid.isEmpty()) {
				ShowToast(u"Could not read Yandex account UID."_q);
				return;
			}
			auto *lkRep = weak->_net->get(makeYandexRequest(
				QUrl(u"https://api.music.yandex.net/users/%1/likes/tracks"_q.arg(uid)), tok));
			connect(lkRep, &QNetworkReply::finished, weak, [=] {
				lkRep->deleteLater();
				if (!weak || lkRep->error() != QNetworkReply::NoError) {
					ShowToast(u"Could not fetch Yandex Likes."_q);
					return;
				}
				const auto arr = QJsonDocument::fromJson(lkRep->readAll())
					.object()[u"result"_q].toObject()[u"library"_q].toObject()[u"tracks"_q].toArray();
				QStringList ids;
				for (const auto &v : arr) {
					const auto id = v.toObject()[u"id"_q].toVariant().toString();
					if (!id.isEmpty()) ids << id;
					if (ids.size() >= 100) break;
				}
				if (ids.isEmpty()) {
					ShowToast(u"No liked tracks found on Yandex Music."_q);
					return;
				}
				auto req = makeYandexRequest(QUrl(u"https://api.music.yandex.net/tracks"_q), tok);
				req.setHeader(QNetworkRequest::ContentTypeHeader, u"application/x-www-form-urlencoded"_q);
				const QByteArray body = ("track-ids=" + ids.join(u","_q)).toUtf8();
				auto *trRep = weak->_net->post(req, body);
				connect(trRep, &QNetworkReply::finished, weak, [=] {
					trRep->deleteLater();
					if (!weak || trRep->error() != QNetworkReply::NoError) {
						ShowToast(u"Failed to fetch track details for Yandex Likes."_q);
						return;
					}
					MusicPlaylist pl;
					pl.id = u"ym_likes"_q;
					pl.name = u"❤ Yandex Likes"_q;
					pl.accentColor = SourceColor(TrackSource::YandexMusic);
					for (const auto &v : QJsonDocument::fromJson(trRep->readAll()).object()[u"result"_q].toArray()) {
						auto ct = parseYandexTrackObj(v.toObject());
						if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
							pl.tracks.push_back(catalogToMusicTrack(ct));
						}
					}
					if (pl.tracks.empty()) return;
					int targetIdx = -1;
					for (int i = 0; i < int(Current().playlists.size()); ++i) {
						if (Current().playlists[i].id == u"ym_likes"_q) {
							Current().playlists[i] = std::move(pl);
							targetIdx = i;
							break;
						}
					}
					if (targetIdx < 0) {
						Current().playlists.push_back(std::move(pl));
						targetIdx = int(Current().playlists.size()) - 1;
					}
					Save();
					weak->_selectedPlaylist = targetIdx;
					weak->refreshPlaylists();
					weak->switchTab(2);
					ShowToast(u"❤ Synced %1 Yandex Likes!"_q.arg(Current().playlists[targetIdx].tracks.size()));
				});
			});
		});
	}

	void importDeezerPlaylistUrl(const QString &urlStr) {
		const auto m = QRegularExpression(u"playlist/(\\d+)"_q).match(urlStr);
		if (!m.hasMatch()) {
			ShowToast(u"Paste a valid Deezer playlist URL containing /playlist/<id>"_q);
			return;
		}
		const QString pid = m.captured(1);
		auto *reply = _net->get(QNetworkRequest(QUrl(u"https://api.deezer.com/playlist/%1"_q.arg(pid))));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || reply->error() != QNetworkReply::NoError) {
				ShowToast(u"Could not fetch public Deezer playlist."_q);
				return;
			}
			const auto root = QJsonDocument::fromJson(reply->readAll()).object();
			MusicPlaylist pl;
			pl.id = u"dz_%1"_q.arg(pid);
			pl.name = root[u"title"_q].toString(u"Deezer Playlist"_q);
			for (const auto &v : root[u"tracks"_q].toObject()[u"data"_q].toArray()) {
				const auto o = v.toObject();
				MusicTrack t;
				t.id = QString::number(o[u"id"_q].toVariant().toLongLong());
				t.providerTrackId = t.id;
				t.title = o[u"title"_q].toString();
				t.artist = o[u"artist"_q].toObject()[u"name"_q].toString();
				t.artistId = QString::number(o[u"artist"_q].toObject()[u"id"_q].toVariant().toLongLong());
				t.album = o[u"album"_q].toObject()[u"title"_q].toString();
				t.coverUrl = o[u"album"_q].toObject()[u"cover_medium"_q].toString();
				t.durationSec = o[u"duration"_q].toInt();
				t.externalUrl = o[u"preview"_q].toString();
				t.source = TrackSource::WebLink;
				pl.tracks.push_back(std::move(t));
			}
			if (pl.tracks.empty()) {
				ShowToast(u"Playlist has no public tracks."_q);
				return;
			}
			Current().playlists.push_back(std::move(pl));
			Save();
			weak->_selectedPlaylist = int(Current().playlists.size()) - 1;
			weak->refreshPlaylists();
			ShowToast(u"Imported %1 tracks!"_q.arg(Current().playlists.back().tracks.size()));
		});
	}

	void updateTopResultBanner() {
		if (!_topResultFrame) return;
		if (_searchType != u"all"_q || !_apiResult.ok || _apiResult.topResultKind.isEmpty()) {
			_topResultFrame->setVisible(false);
			return;
		}
		if (_apiResult.topResultKind == u"artist"_q && !_apiResult.topArtist.name.isEmpty()) {
			_topResultTitle->setText(u"⭐ Top Artist: "_q + _apiResult.topArtist.name);
			_topResultSub->setText(u"%1 fans · %2 albums"_q.arg(_apiResult.topArtist.fans).arg(_apiResult.topArtist.albums));
			_topResultActionBtn->setText(u"👤 Открыть"_q);
			_topResultFrame->setVisible(true);
		} else if (_apiResult.topResultKind == u"track"_q && !_apiResult.topTrack.title.isEmpty()) {
			_topResultTitle->setText(u"⭐ Top Track: %1 — %2"_q.arg(_apiResult.topTrack.artists.join(u", "_q), _apiResult.topTrack.title));
			_topResultSub->setText(u"%1 · %2 · [%3]"_q
				.arg(_apiResult.topTrack.album, FormatSec(_apiResult.topTrack.durationMs / 1000), _apiResult.topTrack.sourceBadges.join(u"/"_q)));
			_topResultActionBtn->setText(u"▶ Играть фулл"_q);
			_topResultFrame->setVisible(true);
		} else {
			_topResultFrame->setVisible(false);
		}
	}

	void activateTopResult() {
		if (!_apiResult.ok) return;
		if (_apiResult.topResultKind == u"artist"_q && !_apiResult.topArtist.name.isEmpty()) {
			loadArtistByName(_apiResult.topArtist.name);
		} else if (_apiResult.topResultKind == u"track"_q && !_apiResult.topTrack.title.isEmpty()) {
			resolveAndPlayCanonicalTrack(_apiResult.topTrack, false);
		}
	}

	void refreshCombinedList() {
		_trackList->setUpdatesEnabled(false);
		_trackList->clear();
		_rows.clear();
		updateTopResultBanner();
		const auto q = _searchEdit ? _searchEdit->text().trimmed().toLower() : QString();

		const QString playingTitle = (_mode == Mode::LocalEq && _localPlaying)
			? _currentLocalTrack.title.toLower()
			: (_tgPlaying && !_activeCanonical.title.isEmpty() ? _activeCanonical.title.toLower() : QString());

		auto addRichRow = [&](const QString &title,
				const QString &artist,
				const QString &badge,
				const QColor &badgeCol,
				const QString &dur,
				const QString &coverUrl = QString(),
				const QString &extra = QString()) {
			auto *it = new QListWidgetItem(_trackList);
			it->setText(u"[%1] %2 — %3"_q.arg(badge, artist, title));
			it->setData(RoleTitle, title);
			it->setData(RoleArtist, artist);
			it->setData(RoleBadge, badge);
			it->setData(RoleBadgeColor, badgeCol);
			it->setData(RoleDuration, dur);
			if (!coverUrl.isEmpty()) {
				it->setData(RoleCoverUrl, coverUrl);
				requestCoverArt(coverUrl);
			}
			if (!extra.isEmpty()) it->setData(RoleSubtitleExtra, extra);
			if (!playingTitle.isEmpty() && title.toLower() == playingTitle) {
				it->setData(RoleIsPlaying, true);
			}
		};

		if (_searchType == u"artists"_q) {
			const auto &list = !_apiResult.artists.empty() ? _apiResult.artists : _directArtists;
			for (int i = 0; i < int(list.size()); ++i) {
				const auto &a = list[i];
				_rows.push_back({ UnifiedRow::Kind::ApiArtist, i });
				addRichRow(a.name, u"%1 треков/фанатов · %2 альбомов"_q.arg(a.fans).arg(a.albums),
					u"ARTIST"_q, QColor(0x8b, 0x5c, 0xf6), QString(), a.coverUrl);
			}
			_trackList->setUpdatesEnabled(true);
			return;
		}
		if (_searchType == u"albums"_q) {
			const auto &list = !_apiResult.albums.empty() ? _apiResult.albums : _directAlbums;
			for (int i = 0; i < int(list.size()); ++i) {
				const auto &al = list[i];
				_rows.push_back({ UnifiedRow::Kind::ApiAlbum, i });
				addRichRow(al.title, al.artist, u"ALBUM"_q, QColor(0x06, 0xb6, 0xd4),
					u"%1 тр."_q.arg(al.trackCount), al.coverUrl);
			}
			_trackList->setUpdatesEnabled(true);
			return;
		}
		if (_searchType == u"playlists"_q) {
			for (int i = 0; i < int(_apiResult.playlists.size()); ++i) {
				const auto &pl = _apiResult.playlists[i];
				_rows.push_back({ UnifiedRow::Kind::ApiPlaylist, i });
				addRichRow(pl.title, pl.creator, u"PLAYLIST"_q, QColor(0x10, 0xb9, 0x81),
					u"%1 тр."_q.arg(pl.trackCount), pl.coverUrl);
			}
			_trackList->setUpdatesEnabled(true);
			return;
		}
		if (_searchType == u"lyrics"_q) {
			const auto &list = !_apiResult.merged.empty() ? _apiResult.merged : _directLyrics;
			for (int i = 0; i < int(list.size()); ++i) {
				const auto &t = list[i];
				_rows.push_back({ UnifiedRow::Kind::ApiTrack, i });
				const QString snip = t.lyricsSnippet.isEmpty() ? QString() : (u"“"_q + t.lyricsSnippet + u"”"_q);
				addRichRow(t.title, t.artists.join(u", "_q), u"LYRICS"_q, QColor(0xa8, 0x55, 0xf7),
					FormatSec(t.durationMs / 1000), t.coverUrl, snip);
			}
			_trackList->setUpdatesEnabled(true);
			return;
		}

		// "all" or "tracks": deduplicated multi-platform merge (TG Full -> API -> SC -> YM -> iTunes -> Local)
		QSet<QString> seen;
		auto markSeen = [&](const QString &artist, const QString &title) {
			const QString k = (artist + u"|"_q + title).toLower().simplified();
			if (seen.contains(k)) return true;
			seen.insert(k);
			return false;
		};

		for (int i = 0; i < int(_tgTracks.size()); ++i) {
			const auto &t = _tgTracks[i];
			markSeen(t.artist, t.title);
			_rows.push_back({ UnifiedRow::Kind::Telegram, i });
			addRichRow(t.title, t.artist, u"TG"_q, QColor(0x2a, 0xab, 0xee), FormatSec(t.durationSec));
		}
		const auto &vkLib = Current().vkLibrary;
		for (const int vi : _vkMatchedIdx) {
			if (vi < 0 || vi >= int(vkLib.size())) continue;
			const auto &t = vkLib[vi];
			if (markSeen(t.artist, t.title)) continue;
			_rows.push_back({ UnifiedRow::Kind::Vk, vi });
			addRichRow(t.title, t.artist, u"VK"_q, SourceColor(TrackSource::VkMusic),
				t.durationSec > 0 ? FormatSec(t.durationSec) : QString(), t.coverUrl);
		}
		for (int i = 0; i < int(_apiResult.merged.size()); ++i) {
			const auto &t = _apiResult.merged[i];
			if (markSeen(t.artists.join(u", "_q), t.title)) continue;
			_rows.push_back({ UnifiedRow::Kind::ApiTrack, i });
			const QString badges = t.sourceBadges.isEmpty() ? u"API"_q : t.sourceBadges.join(u"/"_q);
			addRichRow(t.title, t.artists.join(u", "_q), badges, QColor(0x63, 0x66, 0xf1),
				FormatSec(t.durationMs / 1000), t.coverUrl, t.album);
		}
		for (int i = 0; i < int(_scTracks.size()); ++i) {
			const auto &c = _scTracks[i];
			if (markSeen(c.artist, c.title)) continue;
			_rows.push_back({ UnifiedRow::Kind::SoundCloud, i });
			addRichRow(c.title, c.artist, u"SC"_q, SourceColor(TrackSource::SoundCloud), FormatSec(c.durationSec), c.coverUrl);
		}
		const bool hasYmOAuth = !ServiceToken(u"yandex"_q).isEmpty();
		for (int i = 0; i < int(_ymTracks.size()); ++i) {
			const auto &c = _ymTracks[i];
			if (markSeen(c.artist, c.title)) continue;
			_rows.push_back({ UnifiedRow::Kind::Yandex, i });
			addRichRow(c.title, c.artist, hasYmOAuth ? u"YM FULL"_q : u"YM"_q, SourceColor(TrackSource::YandexMusic),
				FormatSec(c.durationSec), c.coverUrl, c.album);
		}
		for (int i = 0; i < int(_catalogTracks.size()); ++i) {
			const auto &c = _catalogTracks[i];
			if (markSeen(c.artist, c.title)) continue;
			_rows.push_back({ UnifiedRow::Kind::Catalog, i });
			addRichRow(c.title, c.artist, u"ITUNES"_q, QColor(0xec, 0x48, 0x99),
				FormatSec(c.durationSec), c.coverUrl, c.album);
		}
		for (int i = 0; i < int(_audiusTracks.size()); ++i) {
			const auto &c = _audiusTracks[i];
			if (markSeen(c.artist, c.title)) continue;
			_rows.push_back({ UnifiedRow::Kind::Audius, i });
			addRichRow(c.title, c.artist, u"AUDIUS"_q, SourceColor(TrackSource::Audius), FormatSec(c.durationSec), c.coverUrl);
		}
		const auto &lib = Current().library;
		for (int i = 0; i < int(lib.size()); ++i) {
			const auto &t = lib[i];
			if (!q.isEmpty() && !t.title.toLower().contains(q) && !t.artist.toLower().contains(q)) continue;
			_rows.push_back({ UnifiedRow::Kind::Local, i });
			addRichRow(t.title, t.artist, SourceBadge(t.source), SourceColor(t.source), FormatSec(t.durationSec), t.coverUrl);
		}
		_trackList->setUpdatesEnabled(true);
	}

	void syncFromTelegramPlayer() {
		const auto mp = ::Media::Player::instance();
		const auto current = mp->current(AudioMsgId::Type::Song);
		const auto doc = current.audio();
		const auto state = mp->getState(AudioMsgId::Type::Song);
		if (!doc || ::Media::Player::IsStoppedOrStopping(state.state)) {
			if (_mode == Mode::TelegramLive) {
				_tgPlaying = false;
				setQualityBadge(QString());
				updateDockNowPlaying(QString(), QString(), false);
			}
			return;
		}
		const bool tgActivelyPlaying = ::Media::Player::ShowPauseIcon(state.state);
		if (_mode == Mode::LocalEq && !tgActivelyPlaying) {
			// A non-Telegram track (Wave / SoundCloud / Yandex / Audius / Local / Preview)
			// is active; ignore paused Telegram player updates so it never hijacks _mode or _seekBar!
			_tgPlaying = false;
			return;
		}
		_mode = Mode::TelegramLive;
		_localAudio.reset();
		_localPlaying = false;

		QString title, artist;
		if (const auto s = doc->song()) {
			title = s->title.trimmed();
			artist = s->performer.trimmed();
		}
		if (title.isEmpty()) title = doc->filename().isEmpty() ? u"Telegram Song"_q : doc->filename();
		if (artist.isEmpty()) artist = u"Telegram Player"_q;

		_tgPlaying = tgActivelyPlaying;
		if (_dockLoading && doc != _loadingPrevTgDoc) {
			clearDockLoading(false);
		}
		if (_hero) _hero->setTrackMeta(title, artist, u"TG LIVE · EQ"_q, QColor(0x2a, 0xab, 0xee));
		const auto mime = doc->mimeString().toLower();
		const auto fn = doc->filename().toLower();
		QString qBadge = u"TG"_q;
		if (mime.contains(u"flac"_q) || fn.endsWith(u".flac"_q)) qBadge = u"FLAC"_q;
		else if (mime.contains(u"opus"_q) || fn.endsWith(u".opus"_q)) qBadge = u"OPUS"_q;
		else if (mime.contains(u"mp4"_q) || mime.contains(u"aac"_q) || fn.endsWith(u".m4a"_q)) qBadge = u"AAC"_q;
		else if (mime.contains(u"mpeg"_q) || fn.endsWith(u".mp3"_q)) qBadge = u"MP3"_q;
		const QString fullBadge = Current().eq.enabled ? (qBadge + u" · EQ"_q) : (qBadge + u" · TG"_q);
		if (!_dockLoading) {
			setQualityBadge(fullBadge);
			updateDockNowPlaying(title, artist, _tgPlaying);
		} else {
			_lastShownTitle = title;
			_lastShownArtist = artist;
			_lastShownPlaying = _tgPlaying;
			_lastShownQuality = fullBadge;
		}
		autoLookupCoverForPlayingTrack(artist, title);

		const int freq = std::max(1, state.frequency);
		const int posSec = int(state.position / freq);
		const int lenSec = state.length > 0 ? int(state.length / freq) : int(doc->duration() / 1000);
		_posLbl->setText(FormatSec(posSec));
		_durLbl->setText(FormatSec(lenSec));
		if (lenSec > 0) {
			_seekBar->setProgress(double(posSec) / double(lenSec));
		}
	}

	// ============================================================================
	// PlaybackResolver: STRICTLY resolves FULL audio tracks only!
	// NEVER auto-plays 30s previews! Only surfaces an explicit "Превью 30с" button if not found.
	// Cascade: Local SQLite Cache -> Local Library -> Telegram MTProto (+SearchRanker) -> User OAuth Full -> NotFound
	// ============================================================================
	void reportFullTrackNotFound(const CanonicalTrackMeta &meta) {
		clearDockLoading(true);
		_lastUnresolvedPreviewTrack = meta;
		if (_statusLbl) _statusLbl->setText(u"⚠ Полная версия не найдена"_q);
		if (_explicitPreviewBtn) {
			_explicitPreviewBtn->setVisible(!meta.previewUrl.isEmpty());
		}
		ShowToast(meta.previewUrl.isEmpty()
			? u"Полная версия не найдена в Telegram / библиотеке."_q
			: u"Полная версия не найдена (нажми «▶ Превью 30с» если нужен отрывок)."_q);
	}

	void playExplicitPreviewOnly() {
		if (_lastUnresolvedPreviewTrack.previewUrl.isEmpty()) return;
		CatalogTrackRef ct;
		ct.id = _lastUnresolvedPreviewTrack.externalId;
		ct.title = _lastUnresolvedPreviewTrack.title;
		ct.artist = _lastUnresolvedPreviewTrack.artists.join(u", "_q);
		ct.coverUrl = _lastUnresolvedPreviewTrack.coverUrl;
		ct.previewUrl = _lastUnresolvedPreviewTrack.previewUrl;
		playPublicPreviewUrl(ct);
	}

	void resolveAndCacheViaYtDlp(
			const CanonicalTrackMeta &meta,
			uint64 sGen,
			bool preloadOnly,
			Fn<void(const QString &)> onReady,
			Fn<void()> onFail,
			int attempt = 0) {
		if (!Current().ytDlpEnabled || _ytDlpPath.isEmpty()) {
			if (onFail) onFail();
			return;
		}
		const QString cacheKey = CanonicalCacheKey(meta);
		const QString hash = QString::fromLatin1(
			QCryptographicHash::hash(cacheKey.toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
		const QString cacheDir = MusicCacheDir();
		QDir().mkpath(cacheDir);
		for (const auto &ext : { u".opus"_q, u".m4a"_q, u".webm"_q, u".ogg"_q, u".mp3"_q }) {
			const QString p = QDir(cacheDir).filePath(u"yt_%1%2"_q.arg(hash, ext));
			if (QFileInfo::exists(p) && QFileInfo(p).size() > 8192) {
				if (onReady) onReady(p);
				return;
			}
		}

		const QString qStr = ((meta.artists.isEmpty() ? QString() : (meta.artists.first() + u" "_q)) + meta.title).trimmed();
		if (qStr.isEmpty()) {
			if (onFail) onFail();
			return;
		}

		if (!preloadOnly && _ytDlpProc) {
			_ytDlpProc->kill();
			_ytDlpProc->deleteLater();
			_ytDlpProc = nullptr;
		}

		const QString activeProxy = (_proxyMgr && _proxyMgr->mode() != u"off"_q)
			? _proxyMgr->activeProxyUrl()
			: QString();
		const bool preferProxyYt = (_proxyMgr && (_proxyMgr->mode() == u"custom"_q || _proxyMgr->mode() == u"always"_q) && !activeProxy.isEmpty());

		QString searchSpec;
		QString proxyArg;
		if (attempt == 0) {
			if (preferProxyYt) {
				searchSpec = u"ytsearch1:%1 audio"_q.arg(qStr);
				proxyArg = activeProxy;
			} else {
				// Direct SoundCloud search via yt-dlp works fast in RU without VPN; fallback tries YouTube!
				searchSpec = u"scsearch1:%1"_q.arg(qStr);
			}
		} else {
			if (preferProxyYt) {
				searchSpec = u"scsearch1:%1"_q.arg(qStr);
			} else {
				searchSpec = u"ytsearch1:%1 audio"_q.arg(qStr);
				if (!activeProxy.isEmpty()) proxyArg = activeProxy;
			}
		}

		const QString fmt = (Current().audioQuality == u"standard"_q)
			? u"bestaudio[abr<=128]/bestaudio"_q
			: u"bestaudio[acodec=opus]/bestaudio[ext=m4a]/bestaudio"_q;

		QStringList args;
		args << u"-4"_q << u"-N"_q << u"8"_q
		     << u"--no-playlist"_q << u"--no-warnings"_q << u"--no-part"_q
		     << u"--socket-timeout"_q << u"5"_q << u"--retries"_q << u"1"_q
		     << u"--max-filesize"_q << u"35M"_q
		     << u"-f"_q << fmt
		     << u"-o"_q << QDir(cacheDir).filePath(u"yt_%1.%(ext)s"_q.arg(hash));
		if (!proxyArg.isEmpty()) {
			args << u"--proxy"_q << proxyArg;
		}
		args << searchSpec;

		if (!preloadOnly) {
			setDockLoading(u"yt-dlp · "_q + meta.title, u"YT"_q);
			if (_statusLbl) {
				_statusLbl->setText(attempt == 0
					? u"⚡ yt-dlp: загружаем фулл…"_q
					: u"⚡ yt-dlp: пробуем резервный источник…"_q);
			}
		}

		auto *proc = new QProcess(this);
		if (!preloadOnly) _ytDlpProc = proc;
		const auto weak = QPointer<MusicHubWidget>(this);
		QTimer::singleShot(25000, proc, [proc] {
			if (proc && proc->state() != QProcess::NotRunning) {
				proc->kill();
			}
		});
		connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [=](int exitCode, QProcess::ExitStatus status) {
			if (weak && weak->_ytDlpProc == proc) weak->_ytDlpProc = nullptr;
			proc->deleteLater();
			if (!weak || (!preloadOnly && sGen != 0 && weak->_streamGen != sGen)) return;
			if (exitCode == 0 && status == QProcess::NormalExit) {
				const auto files = QDir(cacheDir).entryInfoList(
					{ u"yt_%1.*"_q.arg(hash) }, QDir::Files);
				for (const auto &fi : files) {
					if (fi.size() > 8192 && !fi.fileName().endsWith(u".part"_q)) {
						LocalMusicStateDb::Instance().putBinding({ cacheKey, u"oauth_cache"_q, fi.absoluteFilePath(), 0, 0, meta.durationMs });
						if (onReady) onReady(fi.absoluteFilePath());
						return;
					}
				}
			}
			if (attempt == 0) {
				if (!proxyArg.isEmpty() && weak->_proxyMgr) {
					weak->_proxyMgr->reportActiveFailure();
				}
				weak->resolveAndCacheViaYtDlp(meta, sGen, preloadOnly, onReady, onFail, 1);
				return;
			}
			if (onFail) onFail();
		});
		proc->start(_ytDlpPath, args);
	}

	void resolveAndPlayCanonicalTrack(const CanonicalTrackMeta &meta, bool preloadOnly = false) {
		if (!preloadOnly) {
			++_streamGen;
			_preloadedNextKey.clear();
			_activeCanonical = meta;
			if (_ytDlpProc) {
				_ytDlpProc->kill();
				_ytDlpProc->deleteLater();
				_ytDlpProc = nullptr;
			}
			if (_explicitPreviewBtn) _explicitPreviewBtn->setVisible(false);
			const QString sub = meta.artists.isEmpty()
				? meta.title
				: (meta.artists.first() + u" — "_q + meta.title);
			setDockLoading(sub, u"ПОИСК"_q);
			if (!meta.coverUrl.isEmpty()) fetchHeroCover(meta.coverUrl);
		}
		const uint64 sGen = preloadOnly ? 0 : _streamGen;
		const QString cacheKey = CanonicalCacheKey(meta);

		// 1. Check local SQLite binding cache (CanonicalTrack -> PlayableSource)
		if (const auto binding = LocalMusicStateDb::Instance().getBinding(cacheKey)) {
			if ((binding->sourceType == u"local"_q || binding->sourceType == u"oauth_cache"_q)
				&& !binding->localPath.isEmpty() && QFileInfo::exists(binding->localPath)) {
				if (preloadOnly) return;
				::Media::Player::instance()->pause(AudioMsgId::Type::Song);
				MusicTrack mt;
				mt.title = meta.title;
				mt.artist = meta.artists.join(u", "_q);
				mt.album = meta.album;
				mt.coverUrl = meta.coverUrl;
				mt.durationSec = meta.durationMs / 1000;
				mt.localPath = binding->localPath;
				mt.source = (binding->sourceType == u"local"_q) ? TrackSource::LocalFile : TrackSource::SoundCloud;
				startLocalTrack(mt, 0.0);
				return;
			}
		}

		// 2. Check local library using SelectBestFullCandidate (duration ±4s & normalized title/artist)
		{
			std::vector<PlayableCandidate> localCands;
			const auto &lib = Current().library;
			for (int i = 0; i < int(lib.size()); ++i) {
				if (lib[i].localPath.isEmpty() || !QFileInfo::exists(lib[i].localPath)) continue;
				PlayableCandidate c;
				c.kind = PlayableCandidate::Kind::LocalFile;
				c.id = lib[i].localPath;
				c.title = lib[i].title;
				c.artist = lib[i].artist;
				c.durationMs = lib[i].durationSec * 1000;
				c.isLossless = lib[i].localPath.endsWith(u".flac"_q, Qt::CaseInsensitive);
				c.payloadIndex = i;
				localCands.push_back(std::move(c));
			}
			const auto localRes = SelectBestFullCandidate(meta, localCands);
			if (localRes.status == ResolveResult::Status::Found && localRes.bestPayloadIndex >= 0) {
				const auto &t = lib[localRes.bestPayloadIndex];
				LocalMusicStateDb::Instance().putBinding({ cacheKey, u"local"_q, t.localPath, 0, 0, t.durationSec * 1000 });
				if (preloadOnly) return;
				::Media::Player::instance()->pause(AudioMsgId::Type::Song);
				startLocalTrack(t, 0.0);
				return;
			}
		}

		// 3. Query Telegram MTProto (Saved Messages, chats, subscribed channels) + filter via SelectBestFullCandidate!
		const auto weak = QPointer<MusicHubWidget>(this);
		const QString q = (meta.artists.isEmpty() ? QString() : (meta.artists.first() + u" "_q)) + meta.title;
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (!preloadOnly && _statusLbl) _statusLbl->setText(u"Ищем полный трек в Telegram…"_q);

		auto fallbackToOAuthOrNotFound = [weak, meta, cacheKey, sGen, preloadOnly]() {
			if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
			const QString qStr = (meta.artists.isEmpty() ? QString() : (meta.artists.first() + u" "_q)) + meta.title;
			const QString ymTok = ServiceToken(u"yandex"_q);
			const QString scCid = ServiceToken(u"soundcloud"_q);

			auto tryYtDlpOrNotFound = [weak, meta, sGen, preloadOnly]() {
				if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
				if (Current().ytDlpEnabled && !weak->_ytDlpPath.isEmpty()) {
					weak->resolveAndCacheViaYtDlp(meta, sGen, preloadOnly, [=](const QString &cachedPath) {
						if (preloadOnly || !weak || weak->_streamGen != sGen) return;
						::Media::Player::instance()->pause(AudioMsgId::Type::Song);
						MusicTrack mt;
						mt.title = meta.title;
						mt.artist = meta.artists.join(u", "_q);
						mt.album = meta.album;
						mt.coverUrl = meta.coverUrl;
						mt.durationSec = meta.durationMs / 1000;
						mt.localPath = cachedPath;
						mt.source = TrackSource::YouTube;
						weak->updateSearchStatus();
						weak->startLocalTrack(mt, 0.0);
					}, [weak, meta, sGen, preloadOnly]() {
						if (!preloadOnly && weak && weak->_streamGen == sGen) {
							weak->reportFullTrackNotFound(meta);
						}
					});
					return;
				}
				if (!preloadOnly) weak->reportFullTrackNotFound(meta);
			};

			auto trySC = [weak, meta, cacheKey, qStr, scCid, sGen, preloadOnly, tryYtDlpOrNotFound]() {
				if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
				if (scCid.isEmpty() || qStr.trimmed().isEmpty()) {
					tryYtDlpOrNotFound();
					return;
				}
				auto runScSearch = std::make_shared<std::function<void(bool)>>();
				*runScSearch = [weak, meta, cacheKey, qStr, scCid, sGen, preloadOnly, tryYtDlpOrNotFound, runScSearch](bool useProxy) {
					if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
					QUrl url(u"https://api-v2.soundcloud.com/search/tracks"_q);
					QUrlQuery uq;
					uq.addQueryItem(u"q"_q, qStr);
					uq.addQueryItem(u"limit"_q, u"15"_q);
					uq.addQueryItem(u"access"_q, u"playable"_q);
					uq.addQueryItem(u"client_id"_q, scCid);
					url.setQuery(uq);
					const bool forceProxy = useProxy || (weak->_proxyMgr && weak->_proxyMgr->mode() == u"always"_q && weak->_proxyMgr->hasWorkingProxy());
					if (forceProxy && weak->_proxyMgr) weak->_proxyMgr->applyTo(weak->_proxyNet);
					auto *rep = (forceProxy ? weak->_proxyNet : weak->_net)->get(makeSoundCloudRequest(url));
					connect(rep, &QNetworkReply::finished, weak, [=] {
						rep->deleteLater();
						if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
						if (rep->error() == QNetworkReply::NoError) {
							const auto arr = QJsonDocument::fromJson(rep->readAll()).object()[u"collection"_q].toArray();
							std::vector<CatalogTrackRef> scRefs;
							std::vector<PlayableCandidate> scCands;
							for (const auto &v : arr) {
								const auto o = v.toObject();
								if (!hasOpenFullSoundCloudStream(o)) continue;
								auto ct = parseSoundCloudTrackObj(o);
								if (ct.id.isEmpty()) continue;
								PlayableCandidate pc;
								pc.kind = PlayableCandidate::Kind::OAuthFullStream;
								pc.title = ct.title;
								pc.artist = ct.artist;
								pc.durationMs = ct.durationSec * 1000;
								pc.bitrateKbps = 160;
								pc.payloadIndex = int(scRefs.size());
								scRefs.push_back(std::move(ct));
								scCands.push_back(std::move(pc));
							}
							if (scCands.empty() && !arr.isEmpty() && !forceProxy && weak->_proxyMgr && weak->_proxyMgr->mode() != u"off"_q) {
								weak->_proxyMgr->ensureReady([weak, sGen, preloadOnly, runScSearch, tryYtDlpOrNotFound](bool ok) {
									if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
									if (ok) (*runScSearch)(true);
									else tryYtDlpOrNotFound();
								});
								return;
							}
							const auto r = SelectBestFullCandidate(meta, scCands);
							if (r.status == ResolveResult::Status::Found && r.bestPayloadIndex >= 0) {
								auto chosen = scRefs[r.bestPayloadIndex];
								if (chosen.coverUrl.isEmpty()) chosen.coverUrl = meta.coverUrl;
								weak->resolveAndCacheSoundCloud(chosen, sGen, [=](const QString &cachedPath) {
									LocalMusicStateDb::Instance().putBinding({ cacheKey, u"oauth_cache"_q, cachedPath, 0, 0, chosen.durationSec * 1000 });
									if (preloadOnly || !weak || weak->_streamGen != sGen) return;
									::Media::Player::instance()->pause(AudioMsgId::Type::Song);
									MusicTrack mt = catalogToMusicTrack(chosen);
									mt.source = TrackSource::SoundCloud;
									mt.localPath = cachedPath;
									weak->updateSearchStatus();
									weak->startLocalTrack(mt, 0.0);
								}, tryYtDlpOrNotFound, forceProxy);
								return;
							}
						}
						tryYtDlpOrNotFound();
					});
				};
				(*runScSearch)(false);
			};

			if (!ymTok.isEmpty() && !qStr.trimmed().isEmpty()) {
				QUrl url(u"https://api.music.yandex.net/search"_q);
				QUrlQuery uq;
				uq.addQueryItem(u"text"_q, qStr);
				uq.addQueryItem(u"type"_q, u"track"_q);
				uq.addQueryItem(u"page"_q, u"0"_q);
				url.setQuery(uq);
				auto *rep = weak->_net->get(makeYandexRequest(url, ymTok));
				connect(rep, &QNetworkReply::finished, weak, [=] {
					rep->deleteLater();
					if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
					if (rep->error() == QNetworkReply::NoError) {
						const auto arr = QJsonDocument::fromJson(rep->readAll())
							.object()[u"result"_q].toObject()[u"tracks"_q].toObject()[u"results"_q].toArray();
						std::vector<CatalogTrackRef> ymRefs;
						std::vector<PlayableCandidate> ymCands;
						for (const auto &v : arr) {
							auto ct = parseYandexTrackObj(v.toObject());
							if (ct.id.isEmpty()) continue;
							PlayableCandidate pc;
							pc.kind = PlayableCandidate::Kind::OAuthFullStream;
							pc.title = ct.title;
							pc.artist = ct.artist;
							pc.durationMs = ct.durationSec * 1000;
							pc.bitrateKbps = 320;
							pc.payloadIndex = int(ymRefs.size());
							ymRefs.push_back(std::move(ct));
							ymCands.push_back(std::move(pc));
						}
						const auto r = SelectBestFullCandidate(meta, ymCands);
						if (r.status == ResolveResult::Status::Found && r.bestPayloadIndex >= 0) {
							auto chosen = ymRefs[r.bestPayloadIndex];
							if (chosen.coverUrl.isEmpty()) chosen.coverUrl = meta.coverUrl;
							weak->resolveAndCacheYandex(chosen, sGen, [=](const QString &cachedPath) {
								LocalMusicStateDb::Instance().putBinding({ cacheKey, u"oauth_cache"_q, cachedPath, 0, 0, chosen.durationSec * 1000 });
								if (preloadOnly || !weak || weak->_streamGen != sGen) return;
								::Media::Player::instance()->pause(AudioMsgId::Type::Song);
								MusicTrack mt = catalogToMusicTrack(chosen);
								mt.source = TrackSource::YandexMusic;
								mt.localPath = cachedPath;
								weak->updateSearchStatus();
								weak->startLocalTrack(mt, 0.0);
							});
							return;
						}
					}
					trySC();
				});
				return;
			}
			trySC();
		};

		if (controller) {
			auto &session = controller->session();
			session.api().request(MTPmessages_SearchGlobal(
				MTP_flags(MTPmessages_SearchGlobal::Flag(0)),
				MTP_int(0), MTPInputChannel(),
				MTP_string(q.trimmed()),
				MTP_inputMessagesFilterMusic(),
				MTP_int(0), MTP_int(0), MTP_int(0),
				MTP_inputPeerEmpty(), MTP_int(0), MTP_int(25)
			)).done([=, &session](const MTPmessages_Messages &result) {
				if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
				const QVector<MTPMessage> *messages = nullptr;
				result.match([](const MTPDmessages_messagesNotModified &) {}, [&](const auto &data) {
					session.data().processUsers(data.vusers());
					session.data().processChats(data.vchats());
					messages = &data.vmessages().v;
				});
				std::vector<TelegramTrackRef> tgRefs;
				std::vector<PlayableCandidate> tgCands;
				if (messages) {
					for (const auto &m : *messages) {
						const auto item = session.data().addNewMessage(m, MessageFlags(), NewMessageType::Existing);
						const auto doc = (item && item->media()) ? item->media()->document() : nullptr;
						if (!doc || !doc->isAudioFile()) continue;
						TelegramTrackRef ref;
						ref.doc = doc;
						ref.fullId = item->fullId();
						if (const auto s = doc->song()) {
							ref.title = s->title.trimmed();
							ref.artist = s->performer.trimmed();
						}
						if (ref.title.isEmpty()) ref.title = doc->filename();
						ref.durationSec = int(doc->duration() / 1000);

						PlayableCandidate pc;
						pc.kind = PlayableCandidate::Kind::TelegramDoc;
						pc.title = ref.title;
						pc.artist = ref.artist;
						pc.durationMs = int(doc->duration());
						pc.isVoice = doc->isVoiceMessage();
						const auto mime = doc->mimeString().toLower();
						pc.isLossless = mime.contains(u"flac"_q) || doc->filename().toLower().endsWith(u".flac"_q);
						if (doc->size > 0 && pc.durationMs > 1000) {
							pc.bitrateKbps = int((doc->size * 8) / pc.durationMs);
						}
						pc.payloadIndex = int(tgRefs.size());
						tgRefs.push_back(std::move(ref));
						tgCands.push_back(std::move(pc));
					}
				}
				const auto r = SelectBestFullCandidate(meta, tgCands);
				if (r.status == ResolveResult::Status::Found && r.bestPayloadIndex >= 0) {
					const auto &chosen = tgRefs[r.bestPayloadIndex];
					LocalMusicStateDb::Instance().putBinding({
						cacheKey, u"telegram"_q, chosen.doc->location().name(),
						uint64_t(chosen.fullId.peer.value), int64_t(chosen.fullId.msg.bare), chosen.durationSec * 1000
					});
					if (preloadOnly) return;
					weak->_localAudio.reset();
					weak->_localPlaying = false;
					weak->_mode = Mode::TelegramLive;
					::Media::Player::instance()->play(AudioMsgId(chosen.doc, chosen.fullId));
					weak->syncFromTelegramPlayer();
					weak->updateSearchStatus();
					return;
				}
				fallbackToOAuthOrNotFound();
			}).fail([=](const MTP::Error &) {
				fallbackToOAuthOrNotFound();
			}).send();
			return;
		}
		fallbackToOAuthOrNotFound();
	}

	void playCatalogTrackSmart(const CatalogTrackRef &ct) {
		CanonicalTrackMeta meta;
		meta.provider = ct.source == TrackSource::SoundCloud ? u"soundcloud"_q : u"deezer"_q;
		meta.externalId = ct.id;
		meta.title = ct.title;
		if (!ct.artist.isEmpty()) meta.artists << ct.artist;
		meta.album = ct.album;
		meta.durationMs = ct.durationSec * 1000;
		meta.coverUrl = ct.coverUrl;
		meta.previewUrl = ct.previewUrl;
		resolveAndPlayCanonicalTrack(meta, false);
	}

	void playPublicPreviewUrl(const CatalogTrackRef &ct) {
		if (ct.previewUrl.isEmpty()) {
			ShowToast(u"Not in your Telegram chats yet & no preview URL."_q);
			return;
		}
		_statusLbl->setText(u"Loading preview…"_q);
		setDockLoading(u"Превью · "_q + ct.title, u"30s"_q);
		auto *reply = _net->get(QNetworkRequest(QUrl(ct.previewUrl)));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak) return;
			if (reply->error() != QNetworkReply::NoError) {
				weak->clearDockLoading(true);
				return;
			}
			const auto tmp = QDir::temp().filePath(u"xogram-preview-%1.mp3"_q.arg(ct.id.isEmpty() ? u"0"_q : ct.id));
			QFile f(tmp);
			if (f.open(QIODevice::WriteOnly)) {
				f.write(reply->readAll());
				f.close();
				::Media::Player::instance()->pause(AudioMsgId::Type::Song);
				MusicTrack mt;
				mt.title = ct.title;
				mt.artist = ct.artist;
				mt.localPath = tmp;
				mt.source = TrackSource::WebLink;
				weak->_statusLbl->setText(u"30s Official Preview"_q);
				weak->startLocalTrack(mt, 0.0);
			}
		});
	}

	void fetchHeroCover(const QString &url) {
		auto *rep = _net->get(QNetworkRequest(QUrl(url)));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(rep, &QNetworkReply::finished, this, [=] {
			rep->deleteLater();
			if (!weak || rep->error() != QNetworkReply::NoError) return;
			QImage img;
			if (img.loadFromData(rep->readAll())) {
				weak->_hero->setCover(img);
				weak->setDockCover(img);
			}
		});
	}

	// ============================================================================
	// SoundCloud, Yandex Music & Audius Full Streaming + 6-Lane Parallel HLS Cache (0% DRM bypass!)
	// ============================================================================
	void downloadHlsToFile(
			const QUrl &m3u8Url,
			const QString &destPath,
			uint64 sGen,
			Fn<void(const QString &)> onReady,
			Fn<void(const QString &)> onFail,
			bool useProxyForPlaylist = false) {
		const auto weak = QPointer<MusicHubWidget>(this);
		const bool proxyPl = useProxyForPlaylist && _proxyMgr && _proxyMgr->hasWorkingProxy();
		if (proxyPl) _proxyMgr->applyTo(_proxyNet);
		auto *mRep = (proxyPl ? _proxyNet : _net)->get(makeMediaDownloadRequest(m3u8Url));
		connect(mRep, &QNetworkReply::finished, this, [=] {
			mRep->deleteLater();
			if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
			if (mRep->error() != QNetworkReply::NoError) {
				if (!proxyPl && weak->_proxyMgr && weak->_proxyMgr->hasWorkingProxy()) {
					weak->downloadHlsToFile(m3u8Url, destPath, sGen, onReady, onFail, true);
					return;
				}
				const int code = mRep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				if (onFail) onFail(u"Failed to load HLS playlist (HTTP %1)."_q.arg(code));
				return;
			}
			const auto text = QString::fromUtf8(mRep->readAll());
			QVector<QUrl> segUrls;
			// CRITICAL for SoundCloud AAC/fMP4 HLS: parse #EXT-X-MAP:URI="..." init segment first!
			static const QRegularExpression kMapRe(u"#EXT-X-MAP:.*URI=\"([^\"]+)\""_q);
			for (const auto &rawLine : text.split('\n')) {
				const auto line = rawLine.trimmed();
				if (line.isEmpty()) continue;
				if (line.startsWith(u"#EXT-X-MAP:"_q)) {
					const auto mm = kMapRe.match(line);
					if (mm.hasMatch()) {
						segUrls.push_back(m3u8Url.resolved(QUrl(mm.captured(1))));
					}
					continue;
				}
				if (line.startsWith('#')) continue;
				segUrls.push_back(m3u8Url.resolved(QUrl(line)));
			}
			if (segUrls.isEmpty()) {
				if (onFail) onFail(u"HLS playlist has no audio segments."_q);
				return;
			}

			// 6-lane parallel segment downloader: cuts 30-segment SoundCloud buffering from ~5-8s to ~0.6-1.0s!
			constexpr int kParallelHlsLanes = 6;
			struct ParallelHlsState {
				QVector<QUrl> urls;
				std::vector<QByteArray> chunks;
				std::vector<int> retries;
				QList<QPointer<QNetworkReply>> activeReplies;
				int nextIdx = 0;
				int inFlight = 0;
				int doneCount = 0;
				bool finished = false;
				QString partPath;
				QString destPath;
				Fn<void(const QString &)> onReady;
				Fn<void(const QString &)> onFail;
				std::function<void()> pump;
				std::function<void(int, bool)> launchOne;

				void cancelAll() {
					finished = true;
					for (auto &r : activeReplies) {
						if (r) r->abort();
					}
					activeReplies.clear();
					onReady = nullptr;
					onFail = nullptr;
				}
			};
			auto st = std::make_shared<ParallelHlsState>();
			st->urls = std::move(segUrls);
			st->chunks.resize(st->urls.size());
			st->retries.assign(st->urls.size(), 0);
			st->destPath = destPath;
			st->partPath = destPath + u".part"_q;
			st->onReady = onReady;
			st->onFail = onFail;
			QDir().mkpath(QFileInfo(destPath).absolutePath());

			st->launchOne = [weak, st, sGen](int segIdx, bool viaProxy) {
				if (st->finished || !weak || (sGen != 0 && weak->_streamGen != sGen)) {
					st->cancelAll();
					return;
				}
				const bool usePx = viaProxy && weak->_proxyMgr && weak->_proxyMgr->hasWorkingProxy();
				if (usePx) weak->_proxyMgr->applyTo(weak->_proxyNet);
				auto *segRep = (usePx ? weak->_proxyNet : weak->_net)->get(makeMediaDownloadRequest(st->urls[segIdx]));
				st->activeReplies.push_back(segRep);
				++st->inFlight;
				connect(segRep, &QNetworkReply::finished, weak, [weak, st, segRep, sGen, segIdx, usePx] {
					segRep->deleteLater();
					st->activeReplies.removeOne(segRep);
					--st->inFlight;
					if (st->finished) return;
					if (!weak || (sGen != 0 && weak->_streamGen != sGen)) {
						st->cancelAll();
						auto keep1 = std::move(st->pump);
						auto keep2 = std::move(st->launchOne);
						return;
					}
					if (segRep->error() != QNetworkReply::NoError) {
						if (st->retries[segIdx] < 2) {
							++st->retries[segIdx];
							const bool nextProxy = !usePx && weak->_proxyMgr && weak->_proxyMgr->hasWorkingProxy();
							if (st->launchOne) st->launchOne(segIdx, nextProxy);
							return;
						}
						auto failCb = std::move(st->onFail);
						st->cancelAll();
						auto keep1 = std::move(st->pump);
						auto keep2 = std::move(st->launchOne);
						if (failCb) failCb(u"HLS segment download interrupted."_q);
						return;
					}
					st->chunks[segIdx] = segRep->readAll();
					++st->doneCount;
					if (weak->_statusLbl && (st->doneCount == st->urls.size() || (st->doneCount % 4 == 0))) {
						weak->_statusLbl->setText(u"⚡ Загрузка SC %1/%2…"_q.arg(st->doneCount).arg(st->urls.size()));
					}
					if (sGen != 0 && weak->_dockLoading && (st->doneCount == st->urls.size() || (st->doneCount % 3 == 0))) {
						weak->setQualityBadge(u"SC %1/%2"_q.arg(st->doneCount).arg(st->urls.size()));
					}
					if (st->doneCount >= st->urls.size()) {
						st->finished = true;
						QFile outFile(st->partPath);
						bool okWrite = outFile.open(QIODevice::WriteOnly | QIODevice::Truncate);
						if (okWrite) {
							for (const auto &ch : st->chunks) {
								if (!ch.isEmpty() && outFile.write(ch) != ch.size()) {
									okWrite = false;
									break;
								}
							}
							outFile.flush();
							outFile.close();
						}
						bool renamed = false;
						if (okWrite) {
							QFile::remove(st->destPath);
							renamed = QFile::rename(st->partPath, st->destPath);
						} else {
							QFile::remove(st->partPath);
						}
						const QString finalPath = st->destPath;
						auto readyCb = std::move(st->onReady);
						auto failCb = std::move(st->onFail);
						auto keep1 = std::move(st->pump);
						auto keep2 = std::move(st->launchOne);
						if (renamed && readyCb) readyCb(finalPath);
						else if (failCb) failCb(u"Failed to finalize HLS cache."_q);
						return;
					}
					if (st->pump) st->pump();
				});
			};

			st->pump = [st, kParallelHlsLanes]() {
				while (!st->finished && st->inFlight < kParallelHlsLanes && st->nextIdx < st->urls.size()) {
					const int idx = st->nextIdx++;
					if (st->launchOne) st->launchOne(idx, false);
				}
			};
			if (weak->_statusLbl) {
				weak->_statusLbl->setText(u"⚡ Загрузка SC 0/%1…"_q.arg(st->urls.size()));
			}
			st->pump();
		});
	}

	void resolveAndCacheSoundCloud(
			const CatalogTrackRef &ct,
			uint64 sGen,
			Fn<void(const QString &localFile)> onReady,
			Fn<void()> onFail = nullptr,
			bool useProxy = false,
			int proxyRetries = 1) {
		const QString cid = ServiceToken(u"soundcloud"_q);
		if (cid.isEmpty()) {
			if (onFail) { onFail(); return; }
			ShowToast(u"Укажи SoundCloud client_id в разделе Источники."_q);
			return;
		}
		const QString cacheDir = MusicCacheDir();
		const QString safeId = SanitizeFileName(ct.id);
		for (const auto &ext : { u".ogg"_q, u".m4a"_q, u".mp3"_q, u".audio"_q }) {
			const QString p = QDir(cacheDir).filePath(u"sc_%1%2"_q.arg(safeId, ext));
			if (QFileInfo::exists(p) && QFileInfo(p).size() > 8192) {
				if (onReady) onReady(p);
				return;
			}
		}

		const bool forceProxy = useProxy || (_proxyMgr && (_proxyMgr->mode() == u"always"_q || _proxyMgr->mode() == u"custom"_q) && _proxyMgr->hasWorkingProxy());
		if (forceProxy && _proxyMgr) _proxyMgr->applyTo(_proxyNet);
		auto *apiMgr = forceProxy ? _proxyNet : _net;

		if (_statusLbl) {
			_statusLbl->setText(forceProxy ? u"SoundCloud (через прокси)…"_q : u"Загружаем SoundCloud…"_q);
		}
		QUrl trUrl(u"https://api-v2.soundcloud.com/tracks/%1"_q.arg(ct.id));
		QUrlQuery q;
		q.addQueryItem(u"client_id"_q, cid);
		trUrl.setQuery(q);
		const auto weak = QPointer<MusicHubWidget>(this);
		auto *trRep = apiMgr->get(makeSoundCloudRequest(trUrl));
		connect(trRep, &QNetworkReply::finished, this, [=] {
			trRep->deleteLater();
			if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
			if (trRep->error() != QNetworkReply::NoError) {
				const int code = trRep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				if (code != 401 && code != 403) {
					if (forceProxy && proxyRetries > 0 && weak->_proxyMgr && weak->_proxyMgr->reportActiveFailure()) {
						weak->resolveAndCacheSoundCloud(ct, sGen, onReady, onFail, true, proxyRetries - 1);
						return;
					}
					if (!forceProxy && weak->_proxyMgr && weak->_proxyMgr->mode() != u"off"_q) {
						if (weak->_statusLbl) weak->_statusLbl->setText(u"Подключаем рабочий прокси для SC…"_q);
						if (sGen != 0) weak->setDockLoading(u"Прокси · "_q + ct.title, u"PROXY"_q);
						weak->_proxyMgr->ensureReady([weak, ct, sGen, onReady, onFail](bool ok) {
							if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
							if (ok) weak->resolveAndCacheSoundCloud(ct, sGen, onReady, onFail, true, 1);
							else if (onFail) onFail();
							else { weak->clearDockLoading(true); ShowToast(u"SoundCloud недоступен (прокси не найден)."_q); weak->updateSearchStatus(); }
						});
						return;
					}
				}
				if (onFail) { onFail(); return; }
				weak->clearDockLoading(true);
				ShowToast(u"SoundCloud запрос отклонён (HTTP %1)."_q.arg(code));
				weak->updateSearchStatus();
				return;
			}
			const auto root = QJsonDocument::fromJson(trRep->readAll()).object();
			QString trackAuth = root[u"track_authorization"_q].toString();
			if (trackAuth.isEmpty()) trackAuth = ct.trackAuthorization;
			const auto trans = root[u"media"_q].toObject()[u"transcodings"_q].toArray();

			struct ScCand {
				QString url;
				QString ext;
				bool isHls = false;
				int score = 0;
			};
			std::vector<ScCand> cands;
			const bool highQ = (Current().audioQuality != u"standard"_q);
			for (const auto &tv : trans) {
				const auto to = tv.toObject();
				const QString uStr = to[u"url"_q].toString();
				if (uStr.isEmpty()) continue;
				const bool snipped = to[u"snipped"_q].toBool(false);
				if (snipped) continue; // Strictly FULL tracks only — never 30s Go+ snippets!
				const auto fmt = to[u"format"_q].toObject();
				const QString proto = fmt[u"protocol"_q].toString().toLower();
				const QString mime = fmt[u"mime_type"_q].toString().toLower();
				if (proto != u"progressive"_q && proto != u"hls"_q) continue;
				// CRITICAL FIX: audio/mpegurl previously matched mime.contains("mpeg") and ranked 85 > mp4 (75),
				// causing a guaranteed HTTP 404 before falling back to working AAC/Opus streams!
				if (mime.contains(u"mpegurl"_q)) continue;

				ScCand c;
				c.url = uStr;
				c.isHls = (proto == u"hls"_q);
				if (mime.contains(u"mpeg"_q)) {
					c.ext = u".mp3"_q;
					c.score = c.isHls ? (highQ ? 82 : 90) : 100;
				} else if (mime.contains(u"ogg"_q) || mime.contains(u"opus"_q)) {
					c.ext = u".ogg"_q;
					c.score = c.isHls ? (highQ ? 92 : 80) : 96; // Opus sounds cleanest at high quality!
				} else if (mime.contains(u"mp4"_q) || mime.contains(u"aac"_q)) {
					c.ext = u".m4a"_q;
					c.score = c.isHls ? (highQ ? 88 : 85) : 94; // 160k AAC fMP4 HLS!
				} else {
					c.ext = u".audio"_q;
					c.score = c.isHls ? 40 : 50;
				}
				cands.push_back(std::move(c));
			}
			std::sort(cands.begin(), cands.end(), [](const ScCand &a, const ScCand &b) {
				return a.score > b.score;
			});

			// Geo-block auto-unblock: if direct RU IP returned 0 open full streams (e.g. major labels),
			// sign the ~2KB track JSON through our rotating free proxy pool, then download CDN directly!
			if (cands.empty()) {
				if (!forceProxy && weak->_proxyMgr && weak->_proxyMgr->mode() != u"off"_q) {
					if (weak->_statusLbl) weak->_statusLbl->setText(u"Обходим геоблок SC через прокси…"_q);
					if (sGen != 0) weak->setDockLoading(u"Прокси · "_q + ct.title, u"PROXY"_q);
					weak->_proxyMgr->ensureReady([weak, ct, sGen, onReady, onFail](bool ok) {
						if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
						if (ok) weak->resolveAndCacheSoundCloud(ct, sGen, onReady, onFail, true, 1);
						else if (onFail) onFail();
						else { weak->clearDockLoading(true); ShowToast(u"Трек SoundCloud ограничен по региону (нет рабочего прокси)."_q); weak->updateSearchStatus(); }
					});
					return;
				}
				if (onFail) { onFail(); return; }
				weak->clearDockLoading(true);
				ShowToast(u"SoundCloud Go+ / заблокированный трек (нет открытого полного потока)."_q);
				weak->updateSearchStatus();
				return;
			}

			// Resolve tiny ~2KB signed media URL via apiMgr (direct or proxy), then stream audio segments
			// DIRECTLY from SoundCloud CDN in 6 parallel lanes (full ISP bandwidth, never bottlenecked by proxy)!
			struct ResolveChain {
				std::vector<ScCand> cands;
				int idx = 0;
				int lastHttp = 0;
				Fn<void(const QString &)> onReady;
				Fn<void()> onFail;
				std::function<void()> tryNext;
			};
			auto chain = std::make_shared<ResolveChain>();
			chain->cands = std::move(cands);
			chain->onReady = onReady;
			chain->onFail = onFail;
			chain->tryNext = [weak, chain, ct, cid, trackAuth, cacheDir, safeId, sGen, forceProxy, proxyRetries]() {
				if (!weak || (sGen != 0 && weak->_streamGen != sGen)) {
					auto keepAlive = std::move(chain->tryNext);
					chain->onReady = nullptr;
					chain->onFail = nullptr;
					return;
				}
				if (chain->idx >= int(chain->cands.size())) {
					const int httpErr = chain->lastHttp;
					auto readyCb = std::move(chain->onReady);
					auto failCb = std::move(chain->onFail);
					auto keepAlive = std::move(chain->tryNext);
					if (forceProxy && proxyRetries > 0 && httpErr != 401 && weak->_proxyMgr && weak->_proxyMgr->reportActiveFailure()) {
						weak->resolveAndCacheSoundCloud(ct, sGen, readyCb, failCb, true, proxyRetries - 1);
						return;
					}
					if (!forceProxy && httpErr != 401 && weak->_proxyMgr && weak->_proxyMgr->mode() != u"off"_q) {
						weak->_proxyMgr->ensureReady([weak, ct, sGen, readyCb, failCb](bool ok) {
							if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
							if (ok) weak->resolveAndCacheSoundCloud(ct, sGen, readyCb, failCb, true, 1);
							else if (failCb) failCb();
							else { weak->clearDockLoading(true); ShowToast(u"SoundCloud поток недоступен."_q); weak->updateSearchStatus(); }
						});
						return;
					}
					if (failCb) { failCb(); return; }
					weak->clearDockLoading(true);
					ShowToast(u"SoundCloud поток отклонён (HTTP %1). Обнови client_id в Источниках при 401."_q
						.arg(httpErr));
					weak->updateSearchStatus();
					return;
				}
				const auto cand = chain->cands[chain->idx++];
				QUrl resolveUrl(cand.url);
				QUrlQuery rq(resolveUrl);
				rq.addQueryItem(u"client_id"_q, cid);
				if (!trackAuth.isEmpty()) {
					rq.addQueryItem(u"track_authorization"_q, trackAuth);
				}
				resolveUrl.setQuery(rq);

				auto *resMgr = forceProxy ? weak->_proxyNet : weak->_net;
				auto *resRep = resMgr->get(makeSoundCloudRequest(resolveUrl));
				connect(resRep, &QNetworkReply::finished, weak, [=] {
					resRep->deleteLater();
					if (!weak || (sGen != 0 && weak->_streamGen != sGen)) {
						auto keepAlive = std::move(chain->tryNext);
						chain->onReady = nullptr;
						chain->onFail = nullptr;
						return;
					}
					const int httpCode = resRep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
					if (resRep->error() != QNetworkReply::NoError) {
						chain->lastHttp = httpCode;
						if (chain->tryNext) chain->tryNext();
						return;
					}
					const QString streamUrlStr = QJsonDocument::fromJson(resRep->readAll()).object()[u"url"_q].toString();
					if (streamUrlStr.isEmpty()) {
						chain->lastHttp = httpCode;
						if (chain->tryNext) chain->tryNext();
						return;
					}
					const QString destPath = QDir(cacheDir).filePath(u"sc_%1%2"_q.arg(safeId, cand.ext));
					if (cand.isHls) {
						// Audio segments always try DIRECT 6-lane download first (even when API was proxied)!
						weak->downloadHlsToFile(QUrl(streamUrlStr), destPath, sGen, [chain](const QString &p) {
							auto readyCb = std::move(chain->onReady);
							chain->onFail = nullptr;
							auto keepAlive = std::move(chain->tryNext);
							if (readyCb) readyCb(p);
						}, [chain](const QString &) {
							if (chain->tryNext) chain->tryNext();
						}, /*useProxyForPlaylist=*/false);
						return;
					}
					if (weak->_statusLbl) weak->_statusLbl->setText(u"⚡ Загрузка SoundCloud…"_q);
					auto *dlRep = weak->_net->get(makeMediaDownloadRequest(QUrl(streamUrlStr)));
					connect(dlRep, &QNetworkReply::finished, weak, [=] {
						dlRep->deleteLater();
						if (!weak || (sGen != 0 && weak->_streamGen != sGen)) {
							auto keepAlive = std::move(chain->tryNext);
							chain->onReady = nullptr;
							chain->onFail = nullptr;
							return;
						}
						if (dlRep->error() != QNetworkReply::NoError) {
							chain->lastHttp = dlRep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
							if (chain->tryNext) chain->tryNext();
							return;
						}
						const QString part = destPath + u".part"_q;
						QFile f(part);
						if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
							f.write(dlRep->readAll());
							f.close();
							QFile::remove(destPath);
							if (QFile::rename(part, destPath)) {
								auto readyCb = std::move(chain->onReady);
								chain->onFail = nullptr;
								auto keepAlive = std::move(chain->tryNext);
								if (readyCb) readyCb(destPath);
								return;
							}
						}
						auto keepAlive = std::move(chain->tryNext);
						chain->onReady = nullptr;
						chain->onFail = nullptr;
						ShowToast(u"Failed to save SoundCloud cache file."_q);
					});
				});
			};
			chain->tryNext();
		});
	}

	void resolveAndCacheAudius(
			const CatalogTrackRef &ct,
			uint64 sGen,
			Fn<void(const QString &localFile)> onReady) {
		const QString mp3Cache = QDir(MusicCacheDir()).filePath(u"au_%1.mp3"_q.arg(SanitizeFileName(ct.id)));
		if (QFileInfo::exists(mp3Cache) && QFileInfo(mp3Cache).size() > 8192) {
			if (onReady) onReady(mp3Cache);
			return;
		}
		if (_statusLbl) _statusLbl->setText(u"Loading Audius FULL MP3…"_q);
		const QUrl streamUrl(u"https://api.audius.co/v1/tracks/%1/stream"_q.arg(ct.id));
		const auto weak = QPointer<MusicHubWidget>(this);
		auto *dlRep = _net->get(makeMediaDownloadRequest(streamUrl));
		connect(dlRep, &QNetworkReply::finished, this, [=] {
			dlRep->deleteLater();
			if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
			if (dlRep->error() != QNetworkReply::NoError) {
				const int code = dlRep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				weak->clearDockLoading(true);
				ShowToast(u"Audius stream failed (HTTP %1)."_q.arg(code));
				weak->updateSearchStatus();
				return;
			}
			const QString part = mp3Cache + u".part"_q;
			QFile f(part);
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				f.write(dlRep->readAll());
				f.close();
				QFile::remove(mp3Cache);
				if (QFile::rename(part, mp3Cache) && onReady) {
					onReady(mp3Cache);
					return;
				}
			}
			ShowToast(u"Failed to save Audius cache file."_q);
		});
	}

	void playAudiusTrack(const CatalogTrackRef &ct) {
		++_streamGen;
		const uint64 sGen = _streamGen;
		setDockLoading(ct.artist + u" — "_q + ct.title, u"AU"_q);
		if (!ct.coverUrl.isEmpty()) fetchHeroCover(ct.coverUrl);
		else _hero->setCover(QImage());
		const auto weak = QPointer<MusicHubWidget>(this);
		resolveAndCacheAudius(ct, sGen, [=](const QString &cachedPath) {
			if (!weak || weak->_streamGen != sGen) return;
			::Media::Player::instance()->pause(AudioMsgId::Type::Song);
			MusicTrack mt = catalogToMusicTrack(ct);
			mt.source = TrackSource::Audius;
			mt.localPath = cachedPath;
			weak->updateSearchStatus();
			weak->startLocalTrack(mt, 0.0);
		});
	}

	void downloadAudiusTrack(const CatalogTrackRef &ct) {
		const QString musicDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
		const QString dest = QFileDialog::getSaveFileName(
			this, u"Save Audius Track"_q,
			QDir(musicDir.isEmpty() ? QDir::homePath() : musicDir)
				.filePath(SanitizeFileName(ct.artist + u" - "_q + ct.title) + u".mp3"_q),
			u"MP3 (*.mp3);;All (*)"_q);
		if (dest.isEmpty()) return;
		resolveAndCacheAudius(ct, 0, [=](const QString &cachedPath) {
			QFile::remove(dest);
			if (QFile::copy(cachedPath, dest)) {
				ShowToast(u"⬇ Saved: "_q + QFileInfo(dest).fileName());
			}
		});
	}

	void playSoundCloudTrack(const CatalogTrackRef &ct) {
		++_streamGen;
		const uint64 sGen = _streamGen;
		if (_ytDlpProc) {
			_ytDlpProc->kill();
			_ytDlpProc->deleteLater();
			_ytDlpProc = nullptr;
		}
		setDockLoading(ct.artist + u" — "_q + ct.title, u"SC"_q);
		if (!ct.coverUrl.isEmpty()) fetchHeroCover(ct.coverUrl);
		else _hero->setCover(QImage());
		const auto weak = QPointer<MusicHubWidget>(this);
		resolveAndCacheSoundCloud(ct, sGen, [=](const QString &cachedPath) {
			if (!weak || weak->_streamGen != sGen) return;
			::Media::Player::instance()->pause(AudioMsgId::Type::Song);
			MusicTrack mt = catalogToMusicTrack(ct);
			mt.source = TrackSource::SoundCloud;
			mt.localPath = cachedPath;
			weak->updateSearchStatus();
			weak->startLocalTrack(mt, 0.0);
		}, [=]() {
			if (!weak || weak->_streamGen != sGen) return;
			if (Current().ytDlpEnabled && !weak->_ytDlpPath.isEmpty()) {
				CanonicalTrackMeta meta;
				meta.provider = u"soundcloud"_q;
				meta.externalId = ct.id;
				meta.title = ct.title;
				if (!ct.artist.isEmpty()) meta.artists << ct.artist;
				meta.durationMs = ct.durationSec * 1000;
				meta.coverUrl = ct.coverUrl;
				weak->resolveAndCacheViaYtDlp(meta, sGen, false, [=](const QString &cachedPath) {
					if (!weak || weak->_streamGen != sGen) return;
					::Media::Player::instance()->pause(AudioMsgId::Type::Song);
					MusicTrack mt = catalogToMusicTrack(ct);
					mt.source = TrackSource::SoundCloud;
					mt.localPath = cachedPath;
					weak->updateSearchStatus();
					weak->startLocalTrack(mt, 0.0);
				}, [weak]() {
					if (weak) {
						weak->clearDockLoading(true);
						ShowToast(u"Трек SoundCloud недоступен (Go+ / блок)."_q);
						weak->updateSearchStatus();
					}
				});
			} else {
				weak->clearDockLoading(true);
				ShowToast(u"Трек SoundCloud недоступен (Go+ / блок). Включи yt-dlp или прокси в Источниках."_q);
				weak->updateSearchStatus();
			}
		});
	}

	void downloadSoundCloudTrack(const CatalogTrackRef &ct) {
		const QString musicDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
		const QString dest = QFileDialog::getSaveFileName(
			this, u"Save SoundCloud Track"_q,
			QDir(musicDir.isEmpty() ? QDir::homePath() : musicDir)
				.filePath(SanitizeFileName(ct.artist + u" - "_q + ct.title) + u".mp3"_q),
			u"Audio (*.mp3 *.audio);;All (*)"_q);
		if (dest.isEmpty()) return;
		resolveAndCacheSoundCloud(ct, 0, [=](const QString &cachedPath) {
			QFile::remove(dest);
			if (QFile::copy(cachedPath, dest)) {
				ShowToast(u"⬇ Saved: "_q + QFileInfo(dest).fileName());
			} else {
				ShowToast(u"Failed to copy cached audio file."_q);
			}
		});
	}

	void resolveAndCacheYandex(
			const CatalogTrackRef &ct,
			uint64 sGen,
			Fn<void(const QString &localFile)> onReady) {
		const QString tok = ServiceToken(u"yandex"_q);
		if (tok.isEmpty()) {
			ShowToast(u"Set your Yandex OAuth token in Services tab first."_q);
			return;
		}
		const QString mp3Cache = QDir(MusicCacheDir()).filePath(u"ym_%1.mp3"_q.arg(SanitizeFileName(ct.id)));
		if (QFileInfo::exists(mp3Cache) && QFileInfo(mp3Cache).size() > 4096) {
			if (onReady) onReady(mp3Cache);
			return;
		}
		if (_statusLbl) _statusLbl->setText(u"Resolving Yandex stream…"_q);
		const QUrl infoUrl(u"https://api.music.yandex.net/tracks/%1/download-info"_q.arg(ct.id));
		const auto weak = QPointer<MusicHubWidget>(this);
		auto *infoRep = _net->get(makeYandexRequest(infoUrl, tok));
		connect(infoRep, &QNetworkReply::finished, this, [=] {
			infoRep->deleteLater();
			if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
			if (infoRep->error() != QNetworkReply::NoError) {
				weak->clearDockLoading(true);
				ShowToast(u"Yandex download-info request failed."_q);
				weak->updateSearchStatus();
				return;
			}
			const auto arr = QJsonDocument::fromJson(infoRep->readAll()).object()[u"result"_q].toArray();
			// Strictly unencrypted MP3/AAC streams only (NEVER encrypted/encraw DRM streams!)
			QString bestInfoUrl;
			int bestScore = -1;
			for (const auto &v : arr) {
				const auto o = v.toObject();
				const QString codec = o[u"codec"_q].toString().toLower();
				if (codec != u"mp3"_q && codec != u"aac"_q) continue;
				const QString dUrl = o[u"downloadInfoUrl"_q].toString();
				if (dUrl.isEmpty()) continue;
				const bool isPreview = o[u"preview"_q].toBool(false);
				const int bitrate = o[u"bitrateInKbps"_q].toInt(128);
				const int score = (isPreview ? 0 : 10000) + (codec == u"mp3"_q ? 500 : 0) + bitrate;
				if (score > bestScore) {
					bestScore = score;
					bestInfoUrl = dUrl;
				}
			}
			if (bestInfoUrl.isEmpty()) {
				weak->clearDockLoading(true);
				ShowToast(u"No unencrypted MP3/AAC stream available for this track."_q);
				weak->updateSearchStatus();
				return;
			}
			auto *xmlRep = weak->_net->get(makeYandexRequest(QUrl(bestInfoUrl), tok));
			connect(xmlRep, &QNetworkReply::finished, weak, [=] {
				xmlRep->deleteLater();
				if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
				if (xmlRep->error() != QNetworkReply::NoError) {
					weak->clearDockLoading(true);
					ShowToast(u"Failed to fetch Yandex stream descriptor."_q);
					weak->updateSearchStatus();
					return;
				}
				const QString xml = QString::fromUtf8(xmlRep->readAll());
				auto tag = [&](const QString &name) -> QString {
					const auto m = QRegularExpression(u"<%1>([^<]+)</%1>"_q.arg(name)).match(xml);
					return m.hasMatch() ? m.captured(1).trimmed() : QString();
				};
				const QString host = tag(u"host"_q);
				const QString path = tag(u"path"_q);
				const QString ts = tag(u"ts"_q);
				const QString s = tag(u"s"_q);
				if (host.isEmpty() || path.isEmpty() || ts.isEmpty() || s.isEmpty()) {
					weak->clearDockLoading(true);
					ShowToast(u"Invalid Yandex stream descriptor XML."_q);
					weak->updateSearchStatus();
					return;
				}
				const QString signInput = u"XGRlBW9FXlekgbPrRHuSiA"_q + path.mid(1) + s;
				const QString sign = QString::fromLatin1(
					QCryptographicHash::hash(signInput.toUtf8(), QCryptographicHash::Md5).toHex());
				const QUrl directUrl(u"https://%1/get-mp3/%2/%3%4"_q.arg(host, sign, ts, path));
				if (weak->_statusLbl) weak->_statusLbl->setText(u"Loading Yandex MP3…"_q);
				auto *dlRep = weak->_net->get(makeYandexRequest(directUrl, tok));
				connect(dlRep, &QNetworkReply::finished, weak, [=] {
					dlRep->deleteLater();
					if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
					if (dlRep->error() != QNetworkReply::NoError) {
						weak->clearDockLoading(true);
						ShowToast(u"Yandex audio download failed."_q);
						weak->updateSearchStatus();
						return;
					}
					const QString part = mp3Cache + u".part"_q;
					QFile f(part);
					if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
						f.write(dlRep->readAll());
						f.close();
						QFile::remove(mp3Cache);
						if (QFile::rename(part, mp3Cache) && onReady) {
							onReady(mp3Cache);
							return;
						}
					}
					ShowToast(u"Failed to save Yandex cache file."_q);
				});
			});
		});
	}

	void playYandexTrack(const CatalogTrackRef &ct) {
		++_streamGen;
		const uint64 sGen = _streamGen;
		setDockLoading(ct.artist + u" — "_q + ct.title, u"YM"_q);
		if (!ct.coverUrl.isEmpty()) fetchHeroCover(ct.coverUrl);
		else _hero->setCover(QImage());
		const auto weak = QPointer<MusicHubWidget>(this);
		resolveAndCacheYandex(ct, sGen, [=](const QString &cachedPath) {
			if (!weak || weak->_streamGen != sGen) return;
			::Media::Player::instance()->pause(AudioMsgId::Type::Song);
			MusicTrack mt = catalogToMusicTrack(ct);
			mt.source = TrackSource::YandexMusic;
			mt.localPath = cachedPath;
			weak->updateSearchStatus();
			weak->startLocalTrack(mt, 0.0);
		});
	}

	void downloadYandexTrack(const CatalogTrackRef &ct) {
		const QString musicDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
		const QString dest = QFileDialog::getSaveFileName(
			this, u"Save Yandex Track"_q,
			QDir(musicDir.isEmpty() ? QDir::homePath() : musicDir)
				.filePath(SanitizeFileName(ct.artist + u" - "_q + ct.title) + u".mp3"_q),
			u"MP3 (*.mp3);;All (*)"_q);
		if (dest.isEmpty()) return;
		resolveAndCacheYandex(ct, 0, [=](const QString &cachedPath) {
			QFile::remove(dest);
			if (QFile::copy(cachedPath, dest)) {
				ShowToast(u"⬇ Saved: "_q + QFileInfo(dest).fileName());
			} else {
				ShowToast(u"Failed to copy cached audio file."_q);
			}
		});
	}

	void playSelectedRow() {
		const int r = _trackList->currentRow();
		if (r < 0 || r >= int(_rows.size())) return;
		const auto &row = _rows[r];
		if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
			++_streamGen;
			const auto &tg = _tgTracks[row.index];
			if (tg.doc) {
				_hero->setCover(QImage());
				setDockCover(QImage());
				_lastAutoCoverKey.clear();
				setDockLoading(tg.artist + u" — "_q + tg.title, u"TG"_q);
				_loadingPrevTgDoc = nullptr;
				_localAudio.reset(); _localPlaying = false; _mode = Mode::TelegramLive;
				::Media::Player::instance()->play(AudioMsgId(tg.doc, tg.fullId));
				syncFromTelegramPlayer();
			}
		} else if (row.kind == UnifiedRow::Kind::Vk && row.index < int(Current().vkLibrary.size())) {
			const auto &vt = Current().vkLibrary[row.index];
			CanonicalTrackMeta meta;
			meta.provider = u"vk"_q;
			meta.externalId = vt.id;
			meta.title = vt.title;
			if (!vt.artist.isEmpty()) meta.artists << vt.artist;
			meta.durationMs = vt.durationSec * 1000;
			meta.coverUrl = vt.coverUrl;
			resolveAndPlayCanonicalTrack(meta, false);
		} else if (row.kind == UnifiedRow::Kind::ApiTrack) {
			const auto &list = (_searchType == u"lyrics"_q && _apiResult.merged.empty()) ? _directLyrics : _apiResult.merged;
			if (row.index >= 0 && row.index < int(list.size())) {
				resolveAndPlayCanonicalTrack(list[row.index], false);
			}
		} else if (row.kind == UnifiedRow::Kind::ApiArtist) {
			const auto &list = !_apiResult.artists.empty() ? _apiResult.artists : _directArtists;
			if (row.index >= 0 && row.index < int(list.size())) {
				loadArtistByName(list[row.index].name);
			}
		} else if (row.kind == UnifiedRow::Kind::ApiAlbum) {
			const auto &list = !_apiResult.albums.empty() ? _apiResult.albums : _directAlbums;
			if (row.index >= 0 && row.index < int(list.size())) {
				const auto &al = list[row.index];
				_searchType = u"tracks"_q;
				_searchEdit->setText(al.artist + u" "_q + al.title);
				runUnifiedSearch(_searchEdit->text());
			}
		} else if (row.kind == UnifiedRow::Kind::ApiPlaylist && row.index < int(_apiResult.playlists.size())) {
			const auto &pl = _apiResult.playlists[row.index];
			if (!pl.publicUrl.isEmpty()) importDeezerPlaylistUrl(pl.publicUrl);
		} else if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
			playSoundCloudTrack(_scTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
			if (!ServiceToken(u"yandex"_q).isEmpty()) {
				playYandexTrack(_ymTracks[row.index]);
			} else {
				playCatalogTrackSmart(_ymTracks[row.index]);
			}
		} else if (row.kind == UnifiedRow::Kind::Audius && row.index < int(_audiusTracks.size())) {
			playAudiusTrack(_audiusTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Catalog && row.index < int(_catalogTracks.size())) {
			playCatalogTrackSmart(_catalogTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Local && row.index < int(Current().library.size())) {
			++_streamGen;
			const auto &t = Current().library[row.index];
			if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath)) {
				::Media::Player::instance()->pause(AudioMsgId::Type::Song);
				startLocalTrack(t, 0.0);
			}
		}
	}

	CanonicalTrackMeta canonicalForSelectedRow() const {
		CanonicalTrackMeta m;
		const int r = _trackList ? _trackList->currentRow() : -1;
		if (r >= 0 && r < int(_rows.size())) {
			const auto &row = _rows[r];
			if (row.kind == UnifiedRow::Kind::ApiTrack) {
				const auto &list = (_searchType == u"lyrics"_q && _apiResult.merged.empty()) ? _directLyrics : _apiResult.merged;
				if (row.index >= 0 && row.index < int(list.size())) return list[row.index];
			}
			if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
				m.provider = u"telegram"_q;
				m.title = _tgTracks[row.index].title;
				m.artists = { _tgTracks[row.index].artist };
				m.durationMs = _tgTracks[row.index].durationSec * 1000;
				return m;
			}
			if (row.kind == UnifiedRow::Kind::Vk && row.index < int(Current().vkLibrary.size())) {
				const auto &vt = Current().vkLibrary[row.index];
				m.provider = u"vk"_q;
				m.externalId = vt.id;
				m.title = vt.title;
				m.artists = { vt.artist };
				m.durationMs = vt.durationSec * 1000;
				m.coverUrl = vt.coverUrl;
				return m;
			}
			if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
				m.provider = u"soundcloud"_q; m.externalId = _scTracks[row.index].id;
				m.title = _scTracks[row.index].title; m.artists = { _scTracks[row.index].artist };
				m.durationMs = _scTracks[row.index].durationSec * 1000;
				m.coverUrl = _scTracks[row.index].coverUrl;
				return m;
			}
			if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
				m.provider = u"yandex"_q; m.externalId = _ymTracks[row.index].id;
				m.title = _ymTracks[row.index].title; m.artists = { _ymTracks[row.index].artist };
				m.durationMs = _ymTracks[row.index].durationSec * 1000;
				m.coverUrl = _ymTracks[row.index].coverUrl;
				return m;
			}
			if (row.kind == UnifiedRow::Kind::Catalog && row.index < int(_catalogTracks.size())) {
				m.provider = u"itunes"_q; m.externalId = _catalogTracks[row.index].id;
				m.title = _catalogTracks[row.index].title; m.artists = { _catalogTracks[row.index].artist };
				m.durationMs = _catalogTracks[row.index].durationSec * 1000;
				m.coverUrl = _catalogTracks[row.index].coverUrl;
				m.previewUrl = _catalogTracks[row.index].previewUrl;
				return m;
			}
			if (row.kind == UnifiedRow::Kind::Local && row.index < int(Current().library.size())) {
				m.provider = u"local"_q;
				m.title = Current().library[row.index].title;
				m.artists = { Current().library[row.index].artist };
				m.durationMs = Current().library[row.index].durationSec * 1000;
				return m;
			}
		}
		if (!_activeCanonical.title.isEmpty()) return _activeCanonical;
		const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
		if (cur.audio() && cur.audio()->song()) {
			m.title = cur.audio()->song()->title;
			m.artists = { cur.audio()->song()->performer };
			m.durationMs = int(cur.audio()->duration());
		}
		return m;
	}

	void enqueueSelectedRowManual() {
		const auto m = canonicalForSelectedRow();
		if (m.title.isEmpty()) return;
		_waveManager.enqueueManual(m);
		updateSidebarQueueInfo();
		ShowToast(u"+ В очереди (защищено от дизлайка): %1"_q.arg(m.title));
	}

	void startPersonalWave(const QString &sourceLabel = u"Моя волна"_q) {
		setDockLoading(u"Подбираем «%1»…"_q.arg(sourceLabel), u"WAVE"_q);
		if (!_api || !_api->isConfigured()) {
			startSmartWave(QString());
			return;
		}
		QJsonObject body;
		body[u"mode"_q] = u"now"_q;
		body[u"mood"_q] = Current().waveMood;
		body[u"language"_q] = Current().waveLanguage;
		body[u"artist_weights"_q] = LocalMusicStateDb::Instance().exportArtistWeightsJson();
		body[u"genre_weights"_q] = LocalMusicStateDb::Instance().exportGenreWeightsJson();
		QJsonArray exArr;
		for (const auto &k : LocalMusicStateDb::Instance().recentHistoryExcludes(100)) exArr.push_back(k);
		body[u"excludes"_q] = exArr;
		body[u"limit"_q] = 20;

		if (_statusLbl) _statusLbl->setText(u"Собираем «%1»…"_q.arg(sourceLabel));
		const auto weak = QPointer<MusicHubWidget>(this);
		_api->requestWave(body, [=](ApiWaveResult res) {
			if (!weak) return;
			if (!res.ok || res.tracks.empty()) {
				weak->startSmartWave(QString());
				return;
			}
			std::vector<WaveQueueItem> items;
			for (auto &t : res.tracks) {
				WaveQueueItem it;
				it.meta = std::move(t);
				items.push_back(std::move(it));
			}
			weak->_waveManager.startRadio(std::move(items));
			weak->_waveActive = true;
			weak->updateSidebarQueueInfo();
			ShowToast(u"%1: %2 треков (%3)"_q.arg(sourceLabel).arg(weak->_waveManager.items().size()).arg(res.sources.join(u", "_q)));
			if (const auto *cur = weak->_waveManager.current()) {
				weak->resolveAndPlayCanonicalTrack(cur->meta, false);
			} else {
				weak->clearDockLoading(true);
			}
		});
	}

	void startTrackRadioFromSelected() {
		const auto seed = canonicalForSelectedRow();
		if (seed.title.isEmpty()) {
			startPersonalWave(u"Вкус по треку"_q);
			return;
		}
		setDockLoading(u"Радио · "_q + seed.title, u"RADIO"_q);
		if (!_api || !_api->isConfigured()) {
			startSmartWave(u"__SIMILAR__"_q);
			return;
		}
		QJsonObject body;
		body[u"mode"_q] = u"seeds"_q;
		body[u"language"_q] = Current().waveLanguage;
		QJsonObject sd;
		sd[u"title"_q] = seed.title;
		sd[u"artist"_q] = seed.artists.isEmpty() ? QString() : seed.artists.first();
		sd[u"duration_ms"_q] = seed.durationMs;
		QJsonArray seedsArr;
		seedsArr.push_back(sd);
		body[u"seeds"_q] = seedsArr;
		body[u"artist_weights"_q] = LocalMusicStateDb::Instance().exportArtistWeightsJson();
		body[u"limit"_q] = 20;

		if (_statusLbl) _statusLbl->setText(u"Подбираем радио…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);
		_api->requestWave(body, [=](ApiWaveResult res) {
			if (!weak) return;
			if (!res.ok || res.tracks.empty()) {
				weak->startSmartWave(u"__SIMILAR__"_q);
				return;
			}
			std::vector<WaveQueueItem> items;
			for (auto &t : res.tracks) {
				WaveQueueItem it;
				it.meta = std::move(t);
				items.push_back(std::move(it));
			}
			weak->_waveManager.startRadio(std::move(items));
			weak->_waveActive = true;
			weak->updateSidebarQueueInfo();
			ShowToast(u"Радио по «%1»: %2 треков"_q.arg(seed.title).arg(weak->_waveManager.items().size()));
			if (const auto *cur = weak->_waveManager.current()) {
				weak->resolveAndPlayCanonicalTrack(cur->meta, false);
			} else {
				weak->clearDockLoading(true);
			}
		});
	}

	void refillWaveQueueIfNeeded() {
		if (!_api || !_api->isConfigured() || _waveRefillInFlight || !_waveManager.needsAutoRefill()) return;
		_waveRefillInFlight = true;
		QJsonObject body;
		body[u"mode"_q] = u"queue"_q;
		body[u"mood"_q] = Current().waveMood;
		body[u"language"_q] = Current().waveLanguage;
		body[u"artist_weights"_q] = LocalMusicStateDb::Instance().exportArtistWeightsJson();
		if (const auto *cur = _waveManager.current()) {
			QJsonObject sd;
			sd[u"title"_q] = cur->meta.title;
			sd[u"artist"_q] = cur->meta.artists.isEmpty() ? QString() : cur->meta.artists.first();
			QJsonArray sArr; sArr.push_back(sd);
			body[u"seeds"_q] = sArr;
		}
		QJsonArray exArr;
		for (const auto &k : _waveManager.recentExcludeKeys(100)) exArr.push_back(k);
		body[u"excludes"_q] = exArr;
		body[u"limit"_q] = 15;

		const auto weak = QPointer<MusicHubWidget>(this);
		_api->requestWave(body, [=](ApiWaveResult res) {
			if (!weak) return;
			weak->_waveRefillInFlight = false;
			if (res.ok && !res.tracks.empty()) {
				weak->_waveManager.appendGenerated(res.tracks);
				weak->updateSidebarQueueInfo();
			}
		});
	}

	void dislikeCurrentTrack() {
		const auto m = canonicalForSelectedRow();
		if (m.title.isEmpty()) return;
		const QString artist = m.artists.join(u", "_q);
		LocalMusicStateDb::Instance().recordDislike(m.artists, m.title);
		const int dropped = _waveManager.dropDisliked(artist, m.title);
		updateSidebarQueueInfo();
		ShowToast(u"Дизлайк: убрано %1 треков артиста из очереди (ручные сохранены)"_q.arg(dropped));
		if (_waveManager.isRadioActive() && _waveManager.hasNext()) {
			if (const auto *nxt = _waveManager.advance()) {
				resolveAndPlayCanonicalTrack(nxt->meta, false);
				refillWaveQueueIfNeeded();
				updateSidebarQueueInfo();
			}
		} else {
			playNext();
		}
	}

	void showLyricsDialog(const QString &artist, const QString &title, const QString &text) {
		auto *dlg = new QDialog(this);
		dlg->setAttribute(Qt::WA_DeleteOnClose);
		dlg->setWindowTitle(u"%1 — %2"_q.arg(artist, title));
		dlg->resize(520, 480);
		dlg->setStyleSheet(u"QDialog { background: #0c0d12; color: #f4f6fc; } QPlainTextEdit { background: #12141c; color: #f4f6fc; border: 1px solid rgba(255,255,255,0.1); border-radius: 12px; padding: 14px; font-size: 13px; }"_q);
		auto *dl = new QVBoxLayout(dlg);
		auto *edit = new QPlainTextEdit(dlg);
		edit->setReadOnly(true);
		edit->setPlainText(text);
		dl->addWidget(edit);
		dlg->show();
	}

	void openLyricsForSelectedOrCurrent() {
		const auto m = canonicalForSelectedRow();
		if (m.title.isEmpty()) {
			ShowToast(u"Выбери или включи трек для поиска текста."_q);
			return;
		}
		const QString artist = m.artists.isEmpty() ? QString() : m.artists.first();
		ShowToast(u"Ищем текст в LRCLIB…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);

		auto fetchDirectLrclib = [weak, artist, title = m.title]() {
			if (!weak) return;
			QUrl url(u"https://lrclib.net/api/search"_q);
			QUrlQuery q;
			q.addQueryItem(u"q"_q, artist.isEmpty() ? title : (artist + u" "_q + title));
			url.setQuery(q);
			QNetworkRequest req(url);
			req.setTransferTimeout(5000);
			req.setRawHeader("User-Agent", "xogram/1.0 (https://t.me/xogramo)");
			auto *rep = weak->_net->get(req);
			connect(rep, &QNetworkReply::finished, weak, [=] {
				rep->deleteLater();
				if (!weak || rep->error() != QNetworkReply::NoError) {
					ShowToast(u"Текст песни не найден в LRCLIB."_q);
					return;
				}
				const auto arr = QJsonDocument::fromJson(rep->readAll()).array();
				if (arr.isEmpty()) {
					ShowToast(u"Текст песни не найден в LRCLIB."_q);
					return;
				}
				const auto o = arr.first().toObject();
				const QString synced = o[u"syncedLyrics"_q].toString();
				const QString plain = o[u"plainLyrics"_q].toString();
				const QString body = synced.isEmpty() ? plain : synced;
				if (body.isEmpty()) {
					ShowToast(u"Текст песни не найден в LRCLIB."_q);
					return;
				}
				weak->showLyricsDialog(o[u"artistName"_q].toString(artist), o[u"trackName"_q].toString(title), body);
			});
		};

		if (_api && _api->isConfigured()) {
			_api->getLyrics(artist, m.title, m.album, m.durationMs / 1000, [=](ApiLyricsResult res) {
				if (!weak) return;
				if (res.ok && res.found) {
					weak->showLyricsDialog(res.artistName, res.trackName,
						res.syncedLyrics.isEmpty() ? res.plainLyrics : res.syncedLyrics);
					return;
				}
				fetchDirectLrclib();
			});
		} else {
			fetchDirectLrclib();
		}
	}

	void startServerImportWizard() {
		if (!_api || !_api->isConfigured()) {
			ShowToast(u"Configure xogram-music-api in Services tab first."_q);
			switchTab(4);
			return;
		}
		const QStringList modes = { u"Import File (.m3u/.m3u8/.pls/.json/.txt/.csv)"_q, u"Import Public URL (Deezer playlist/album)"_q };
		bool ok = false;
		const QString mode = QInputDialog::getItem(this, u"Smart Import (Server Review)"_q, u"Source:"_q, modes, 0, false, &ok);
		if (!ok) return;

		QJsonObject body;
		if (mode.startsWith(u"Import File"_q)) {
			const auto path = QFileDialog::getOpenFileName(
				this, u"Choose Playlist File (max 4 MB)"_q, QString(),
				u"Playlists (*.m3u *.m3u8 *.pls *.json *.xgpl *.csv *.txt);;All (*)"_q);
			if (path.isEmpty()) return;
			QFile f(path);
			if (!f.open(QIODevice::ReadOnly)) return;
			const QByteArray raw = f.readAll();
			if (raw.size() > 4 * 1024 * 1024) {
				ShowToast(u"File exceeds 4 MB limit."_q);
				return;
			}
			body[u"name"_q] = QFileInfo(path).completeBaseName();
			body[u"file_name"_q] = QFileInfo(path).fileName();
			body[u"file_content"_q] = QString::fromLatin1(raw.toBase64());
			body[u"file_base64"_q] = true;
		} else {
			bool okU = false;
			const QString u = QInputDialog::getText(this, u"Public Playlist/Album URL"_q, u"URL:"_q, QLineEdit::Normal, QString(), &okU).trimmed();
			if (!okU || u.isEmpty()) return;
			body[u"url"_q] = u;
		}

		ShowToast(u"⚡ Запускаем серверный импорт и матчинг…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);
		_api->createImport(body, [=](ApiImportJob job) {
			if (!weak) return;
			if (!job.ok || job.id.isEmpty()) {
				ShowToast(u"Ошибка импорта: "_q + job.error);
				return;
			}
			weak->pollServerImportJob(job.id);
		});
	}

	void pollServerImportJob(const QString &jobId) {
		if (!_api) return;
		const auto weak = QPointer<MusicHubWidget>(this);
		_api->getImport(jobId, 0, 200, 3, [=](ApiImportJob job) {
			if (!weak || !job.ok) return;
			if (_statusLbl) {
				_statusLbl->setText(u"Import %1/%2 (✓%3 ?%4 ✗%5)"_q
					.arg(job.done).arg(job.total).arg(job.matched).arg(job.lowConfidence).arg(job.unmatched));
			}
			if (job.status == u"pending"_q || job.status == u"running"_q) {
				QTimer::singleShot(400, weak, [=] { weak->pollServerImportJob(jobId); });
				return;
			}
			weak->showImportReviewDialog(job);
		});
	}

	void showImportReviewDialog(const ApiImportJob &initialJob) {
		auto *dlg = new QDialog(this);
		dlg->setAttribute(Qt::WA_DeleteOnClose);
		dlg->setWindowTitle(u"Import Review: %1 (✓%2 ?%3 ✗%4)"_q
			.arg(initialJob.name).arg(initialJob.matched).arg(initialJob.lowConfidence).arg(initialJob.unmatched));
		dlg->resize(660, 480);
		auto *lay = new QVBoxLayout(dlg);
		auto *list = new QListWidget(dlg);
		lay->addWidget(list, 1);

		auto sharedJob = std::make_shared<ApiImportJob>(initialJob);
		auto render = [list, sharedJob]() {
			list->clear();
			for (const auto &it : sharedJob->items) {
				QString badge = u"[?]"_q;
				if (it.status == u"matched"_q) badge = u"[✓]"_q;
				else if (it.status == u"low_confidence"_q) badge = u"[~]"_q;
				else if (it.status == u"skipped"_q) badge = u"[SKIP]"_q;
				else if (it.status == u"unmatched"_q) badge = u"[✗]"_q;
				const QString selText = it.hasSelected
					? u" → %1 — %2 (%3)"_q.arg(it.selected.artists.join(u", "_q), it.selected.title, FormatSec(it.selected.durationMs / 1000))
					: u" → (not matched)"_q;
				list->addItem(u"%1 %2 — %3%4"_q.arg(badge, it.rawArtist, it.rawTitle, selText));
			}
		};
		render();

		auto *btns = new QHBoxLayout();
		auto *pickBtn = new QPushButton(u"Pick Alternative…"_q, dlg);
		connect(pickBtn, &QPushButton::clicked, dlg, [=] {
			const int r = list->currentRow();
			if (r < 0 || r >= int(sharedJob->items.size())) return;
			auto &it = sharedJob->items[r];
			if (it.candidates.empty()) {
				ShowToast(u"No alternatives for this item."_q);
				return;
			}
			QStringList opts;
			for (const auto &c : it.candidates) {
				opts << u"%1 — %2 (%3) [%4]"_q.arg(c.artists.join(u", "_q), c.title, FormatSec(c.durationMs / 1000), c.sourceBadges.join(u"/"_q));
			}
			bool ok = false;
			const QString chosen = QInputDialog::getItem(dlg, u"Pick Candidate"_q, u"Alternative:"_q, opts, 0, false, &ok);
			if (!ok) return;
			const int ci = opts.indexOf(chosen);
			if (ci < 0) return;
			it.selected = it.candidates[ci];
			it.hasSelected = true;
			it.status = u"matched"_q;
			render();
			if (_api) _api->patchImportItem(sharedJob->id, it.index, u"pick"_q, ci, nullptr);
		});

		auto *skipBtn = new QPushButton(u"Skip"_q, dlg);
		connect(skipBtn, &QPushButton::clicked, dlg, [=] {
			const int r = list->currentRow();
			if (r < 0 || r >= int(sharedJob->items.size())) return;
			auto &it = sharedJob->items[r];
			it.status = u"skipped"_q;
			it.hasSelected = false;
			render();
			if (_api) _api->patchImportItem(sharedJob->id, it.index, u"skip"_q, 0, nullptr);
		});

		auto *saveBtn = new QPushButton(u"✓ Save Playlist to xogram"_q, dlg);
		saveBtn->setObjectName(u"AccentBtn"_q);
		connect(saveBtn, &QPushButton::clicked, dlg, [=] {
			MusicPlaylist pl;
			pl.id = u"imp_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
			pl.name = sharedJob->name.isEmpty() ? u"Imported Playlist"_q : sharedJob->name;
			for (const auto &it : sharedJob->items) {
				if (it.status == u"skipped"_q || !it.hasSelected) continue;
				MusicTrack mt;
				mt.id = it.selected.externalId;
				mt.providerTrackId = it.selected.externalId;
				mt.title = it.selected.title;
				mt.artist = it.selected.artists.join(u", "_q);
				mt.album = it.selected.album;
				mt.durationSec = it.selected.durationMs / 1000;
				mt.coverUrl = it.selected.coverUrl;
				mt.externalUrl = it.selected.previewUrl;
				mt.source = TrackSource::WebLink;
				pl.tracks.push_back(std::move(mt));
			}
			if (pl.tracks.empty()) {
				ShowToast(u"No matched tracks to save."_q);
				return;
			}
			Current().playlists.push_back(std::move(pl));
			Save();
			_selectedPlaylist = int(Current().playlists.size()) - 1;
			refreshPlaylists();
			switchTab(2);
			ShowToast(u"✓ Saved %1 tracks to playlist!"_q.arg(Current().playlists.back().tracks.size()));
			dlg->accept();
		});

		btns->addWidget(pickBtn);
		btns->addWidget(skipBtn);
		btns->addStretch(1);
		btns->addWidget(saveBtn);
		lay->addLayout(btns);
		dlg->show();
	}

	void openArtistCardForSelectedRow() {
		const int r = _trackList->currentRow();
		if (r >= 0 && r < int(_rows.size())) {
			const auto &row = _rows[r];
			if (row.kind == UnifiedRow::Kind::ApiTrack && row.index < int(_apiResult.merged.size())) {
				const auto &arts = _apiResult.merged[row.index].artists;
				if (!arts.isEmpty()) { loadArtistByName(arts.first()); return; }
			}
			if (row.kind == UnifiedRow::Kind::ApiArtist) {
				const auto &list = !_apiResult.artists.empty() ? _apiResult.artists : _directArtists;
				if (row.index >= 0 && row.index < int(list.size())) {
					loadArtistByName(list[row.index].name);
					return;
				}
			}
			if (row.kind == UnifiedRow::Kind::ApiAlbum) {
				const auto &list = !_apiResult.albums.empty() ? _apiResult.albums : _directAlbums;
				if (row.index >= 0 && row.index < int(list.size())) {
					loadArtistByName(list[row.index].artist);
					return;
				}
			}
			if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
				loadArtistByName(_scTracks[row.index].artist);
				return;
			}
			if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
				loadArtistByName(_ymTracks[row.index].artist);
				return;
			}
			if (row.kind == UnifiedRow::Kind::Audius && row.index < int(_audiusTracks.size())) {
				loadArtistByName(_audiusTracks[row.index].artist);
				return;
			}
			if (row.kind == UnifiedRow::Kind::Catalog && row.index < int(_catalogTracks.size())) {
				loadArtistByName(_catalogTracks[row.index].artist);
				return;
			}
			if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
				loadArtistByName(_tgTracks[row.index].artist);
				return;
			}
			if (row.kind == UnifiedRow::Kind::Vk && row.index < int(Current().vkLibrary.size())) {
				loadArtistByName(Current().vkLibrary[row.index].artist);
				return;
			}
			if (row.kind == UnifiedRow::Kind::Local && row.index < int(Current().library.size())) {
				loadArtistByName(Current().library[row.index].artist);
				return;
			}
		}
		// Fallback: currently playing Telegram artist
		const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
		if (cur.audio() && cur.audio()->song() && !cur.audio()->song()->performer.isEmpty()) {
			loadArtistByName(cur.audio()->song()->performer);
		} else {
			switchTab(1);
		}
	}

	// ============================================================================
	// Download Track as Audio File (Telegram Document / Local / Preview)
	// ============================================================================
	void downloadTelegramDoc(DocumentData *doc, FullMsgId originId, const QString &fallbackName) {
		if (!doc) return;
		QString baseName = doc->filename();
		if (baseName.isEmpty()) baseName = SanitizeFileName(fallbackName) + u".mp3"_q;
		const QString musicDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
		const QString defaultPath = QDir(musicDir.isEmpty() ? QDir::homePath() : musicDir).filePath(baseName);
		const QString dest = QFileDialog::getSaveFileName(this, u"Save Track"_q, defaultPath, u"Audio (*.mp3 *.flac *.ogg *.m4a *.wav);;All (*)"_q);
		if (dest.isEmpty()) return;

		const QString existing = doc->location().name();
		if (!existing.isEmpty() && QFileInfo::exists(existing)) {
			QFile::remove(dest);
			if (QFile::copy(existing, dest)) {
				ShowToast(u"⬇ Saved: "_q + QFileInfo(dest).fileName());
				return;
			}
		}
		doc->save(Data::FileOriginMessage(originId), dest);
		ShowToast(u"⬇ Downloading to "_q + QFileInfo(dest).fileName());
	}

	void downloadCatalogTrack(const CatalogTrackRef &ct) {
		// Check if matching full Telegram track is in _tgTracks first!
		const auto tLow = ct.title.toLower();
		for (const auto &tg : _tgTracks) {
			if (tg.title.toLower().contains(tLow) && tg.doc) {
				downloadTelegramDoc(tg.doc, tg.fullId, tg.artist + u" - "_q + tg.title);
				return;
			}
		}
		if (ct.previewUrl.isEmpty()) {
			ShowToast(u"No downloadable file yet — search in Telegram first."_q);
			return;
		}
		const QString musicDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
		const QString dest = QFileDialog::getSaveFileName(
			this, u"Save Audio Preview"_q,
			QDir(musicDir.isEmpty() ? QDir::homePath() : musicDir).filePath(SanitizeFileName(ct.artist + u" - "_q + ct.title) + u".mp3"_q),
			u"MP3 (*.mp3);;All (*)"_q);
		if (dest.isEmpty()) return;
		auto *rep = _net->get(QNetworkRequest(QUrl(ct.previewUrl)));
		connect(rep, &QNetworkReply::finished, this, [=] {
			rep->deleteLater();
			if (rep->error() != QNetworkReply::NoError) return;
			QFile f(dest);
			if (f.open(QIODevice::WriteOnly)) {
				f.write(rep->readAll());
				f.close();
				ShowToast(u"⬇ Saved: "_q + QFileInfo(dest).fileName());
			}
		});
	}

	void downloadActiveTrack() {
		if (_mode == Mode::TelegramLive) {
			const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
			if (const auto doc = cur.audio()) {
				QString name = u"track"_q;
				if (const auto s = doc->song()) name = s->performer + u" - "_q + s->title;
				downloadTelegramDoc(doc, cur.contextId(), name);
				return;
			}
		}
		if (!_currentLocalTrack.localPath.isEmpty() && QFileInfo::exists(_currentLocalTrack.localPath)) {
			const QString dest = QFileDialog::getSaveFileName(
				this, u"Save Track Copy"_q,
				QDir::home().filePath(QFileInfo(_currentLocalTrack.localPath).fileName()));
			if (!dest.isEmpty()) {
				QFile::remove(dest);
				if (QFile::copy(_currentLocalTrack.localPath, dest)) {
					ShowToast(u"⬇ Saved: "_q + QFileInfo(dest).fileName());
				}
			}
		}
	}

	void downloadSelectedRow() {
		const int r = _trackList->currentRow();
		if (r < 0 || r >= int(_rows.size())) { downloadActiveTrack(); return; }
		const auto &row = _rows[r];
		if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
			const auto &tg = _tgTracks[row.index];
			downloadTelegramDoc(tg.doc, tg.fullId, tg.artist + u" - "_q + tg.title);
		} else if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
			downloadSoundCloudTrack(_scTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
			downloadYandexTrack(_ymTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Audius && row.index < int(_audiusTracks.size())) {
			downloadAudiusTrack(_audiusTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Catalog && row.index < int(_catalogTracks.size())) {
			downloadCatalogTrack(_catalogTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Local && row.index < int(Current().library.size())) {
			const auto &t = Current().library[row.index];
			if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath)) {
				const QString dest = QFileDialog::getSaveFileName(this, u"Save Track"_q, QDir::home().filePath(QFileInfo(t.localPath).fileName()));
				if (!dest.isEmpty()) { QFile::remove(dest); QFile::copy(t.localPath, dest); ShowToast(u"⬇ Saved!"_q); }
			}
		}
	}

	void playSelectedPlaylistTrack() {
		if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
		const int row = _plTracksList->currentRow();
		const auto &pl = Current().playlists[_selectedPlaylist];
		if (row < 0 || row >= int(pl.tracks.size())) return;
		const auto &t = pl.tracks[row];
		if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath)) {
			::Media::Player::instance()->pause(AudioMsgId::Type::Song);
			startLocalTrack(t, 0.0);
			return;
		}
		CatalogTrackRef ct;
		ct.source = t.source;
		ct.id = t.providerTrackId.isEmpty() ? t.id : t.providerTrackId;
		ct.title = t.title;
		ct.artist = t.artist;
		ct.artistId = t.artistId;
		ct.album = t.album;
		ct.durationSec = t.durationSec;
		ct.coverUrl = t.coverUrl;
		ct.previewUrl = t.externalUrl;
		ct.externalUrl = t.externalUrl;
		// Cross-device .xgpl hydration: stream full track directly if provider token is configured!
		if (t.source == TrackSource::SoundCloud && !ct.id.isEmpty() && !ServiceToken(u"soundcloud"_q).isEmpty()) {
			playSoundCloudTrack(ct);
			return;
		}
		if (t.source == TrackSource::YandexMusic && !ct.id.isEmpty() && !ServiceToken(u"yandex"_q).isEmpty()) {
			playYandexTrack(ct);
			return;
		}
		if (t.source == TrackSource::Audius && !ct.id.isEmpty()) {
			playAudiusTrack(ct);
			return;
		}
		playCatalogTrackSmart(ct);
	}

	void startSmartWave(const QString &vibeQuery) {
		_waveActive = true;
		_waveQueue.clear();
		QStringList keywords;
		if (vibeQuery == u"__SIMILAR__"_q) {
			const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
			if (cur.audio() && cur.audio()->song() && !cur.audio()->song()->performer.isEmpty()) {
				keywords << cur.audio()->song()->performer.trimmed().toLower();
			} else if (!_currentLocalTrack.artist.isEmpty()) {
				keywords << _currentLocalTrack.artist.trimmed().toLower();
			}
		} else if (!vibeQuery.isEmpty()) {
			keywords = vibeQuery.split(' ', Qt::SkipEmptyParts);
		}
		std::vector<UnifiedRow> matched, fallback;
		auto pushMatches = [&](const QString &hay, UnifiedRow row) {
			bool hit = keywords.isEmpty();
			for (const auto &k : keywords) if (hay.contains(k)) { hit = true; break; }
			(hit ? matched : fallback).push_back(row);
		};
		for (int i = 0; i < int(_tgTracks.size()); ++i) {
			pushMatches((_tgTracks[i].artist + ' ' + _tgTracks[i].title).toLower(), { UnifiedRow::Kind::Telegram, i });
		}
		for (int i = 0; i < int(Current().vkLibrary.size()); ++i) {
			pushMatches((Current().vkLibrary[i].artist + ' ' + Current().vkLibrary[i].title).toLower(), { UnifiedRow::Kind::Vk, i });
		}
		for (int i = 0; i < int(_scTracks.size()); ++i) {
			pushMatches((_scTracks[i].artist + ' ' + _scTracks[i].title).toLower(), { UnifiedRow::Kind::SoundCloud, i });
		}
		for (int i = 0; i < int(_ymTracks.size()); ++i) {
			pushMatches((_ymTracks[i].artist + ' ' + _ymTracks[i].title).toLower(), { UnifiedRow::Kind::Yandex, i });
		}
		for (int i = 0; i < int(_audiusTracks.size()); ++i) {
			pushMatches((_audiusTracks[i].artist + ' ' + _audiusTracks[i].title).toLower(), { UnifiedRow::Kind::Audius, i });
		}
		for (int i = 0; i < int(Current().library.size()); ++i) {
			pushMatches((Current().library[i].artist + ' ' + Current().library[i].title).toLower(), { UnifiedRow::Kind::Local, i });
		}
		std::mt19937 rng(uint32_t(QDateTime::currentMSecsSinceEpoch()));
		std::shuffle(matched.begin(), matched.end(), rng);
		std::shuffle(fallback.begin(), fallback.end(), rng);
		_waveQueue = std::move(matched);
		for (const auto &f : fallback) _waveQueue.push_back(f);
		if (_waveQueue.empty()) {
			clearDockLoading(true);
			ShowToast(u"Пока нет треков для волны — открой поиск или подключи источники."_q);
			return;
		}
		_wavePos = -1;
		advanceWave();
	}

	void advanceWave() {
		if (_waveQueue.empty()) {
			clearDockLoading(true);
			return;
		}
		_wavePos = (_wavePos + 1) % int(_waveQueue.size());
		updateSidebarQueueInfo();
		const auto &row = _waveQueue[_wavePos];
		_statusLbl->setText(u"🔥 Wave %1/%2"_q.arg(_wavePos + 1).arg(_waveQueue.size()));
		if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
			const auto &tg = _tgTracks[row.index];
			if (tg.doc) {
				setDockLoading(tg.artist + u" — "_q + tg.title, u"TG"_q);
				_loadingPrevTgDoc = nullptr;
				_localAudio.reset(); _localPlaying = false; _mode = Mode::TelegramLive;
				::Media::Player::instance()->play(AudioMsgId(tg.doc, tg.fullId));
				syncFromTelegramPlayer();
			}
		} else if (row.kind == UnifiedRow::Kind::Vk && row.index < int(Current().vkLibrary.size())) {
			const auto &vt = Current().vkLibrary[row.index];
			CanonicalTrackMeta meta;
			meta.provider = u"vk"_q;
			meta.externalId = vt.id;
			meta.title = vt.title;
			if (!vt.artist.isEmpty()) meta.artists << vt.artist;
			meta.durationMs = vt.durationSec * 1000;
			meta.coverUrl = vt.coverUrl;
			resolveAndPlayCanonicalTrack(meta, false);
		} else if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
			playSoundCloudTrack(_scTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
			playYandexTrack(_ymTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Audius && row.index < int(_audiusTracks.size())) {
			playAudiusTrack(_audiusTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Local && row.index < int(Current().library.size())) {
			::Media::Player::instance()->pause(AudioMsgId::Type::Song);
			startLocalTrack(Current().library[row.index], 0.0);
		}
	}

	void startLocalTrack(const MusicTrack &t, double startSec) {
		// Switch mode BEFORE pausing Telegram player so Telegram's pause update never steals _mode back!
		_mode = Mode::LocalEq;
		_tgPlaying = false;
		::Media::Player::instance()->pause(AudioMsgId::Type::Song);
		_currentLocalTrack = t;
		_localAudio.reset();
		_localPlaying = false;
		_startOffsetSec = std::max(0.0, startSec);
		_currentPosSec = _startOffsetSec;
		if (_hero) _hero->setTrackMeta(t.title, t.artist, SourceBadge(t.source), SourceColor(t.source));
		setDockLoading(t.artist.isEmpty() ? t.title : (t.artist + u" — "_q + t.title), u"DSP"_q);
		if (!t.coverUrl.isEmpty()) fetchHeroCover(t.coverUrl);
		else autoLookupCoverForPlayingTrack(t.artist, t.title);

		++_playGen;
		const uint64 gen = _playGen;
		const auto eqSnap = Current().eq;
		const auto path = t.localPath;
		const auto weak = QPointer<MusicHubWidget>(this);
		crl::async([=] {
			auto prep = RenderTrackForPlayback(path, eqSnap, startSec);
			crl::on_main([=, prep = std::move(prep)]() mutable {
				if (!weak || weak->_playGen != gen) return;
				if (!prep.ok) {
					if (path.startsWith(MusicCacheDir())) {
						QFile::remove(path);
					}
					weak->clearDockLoading(true);
					ShowToast(u"Could not decode audio stream (cache cleared)."_q);
					return;
				}
				weak->_totalDurSec = prep.totalDurationSec;
				weak->_spectrum = std::move(prep.spectrum);
				weak->_localAudio = ::Media::Audio::Current().createTrack();
				weak->_localAudio->fillFromData(std::move(prep.wavBytes));
				weak->_localAudio->playOnce();
				weak->_playClock.restart();
				weak->_localPlaying = true;
				weak->_posLbl->setText(FormatSec(int(std::floor(weak->_startOffsetSec))));
				weak->_durLbl->setText(FormatSec(int(std::round(weak->_totalDurSec))));
				if (weak->_totalDurSec > 0.2) {
					weak->_seekBar->setProgress(weak->_startOffsetSec / weak->_totalDurSec);
				}
				weak->clearDockLoading(false);
				weak->setQualityBadge(prep.qualityLabel);
				weak->updateDockNowPlaying(t.title, t.artist, true);
			});
		});
	}

	void togglePlayPause() {
		if (_mode == Mode::TelegramLive) {
			::Media::Player::instance()->playPause(AudioMsgId::Type::Song);
			syncFromTelegramPlayer();
			return;
		}
		if (_localPlaying) {
			_localAudio.reset();
			_localPlaying = false;
			updateDockNowPlaying(_currentLocalTrack.title, _currentLocalTrack.artist, false);
		} else if (!_currentLocalTrack.localPath.isEmpty()) {
			startLocalTrack(_currentLocalTrack, _currentPosSec);
		} else {
			playSelectedRow();
		}
	}

	void playNext() {
		if (_waveManager.isRadioActive() && _waveManager.hasNext()) {
			if (!_activeCanonical.title.isEmpty() && _totalDurSec > 20.0 && _currentPosSec < _totalDurSec * 0.5) {
				LocalMusicStateDb::Instance().recordSkip(_activeCanonical.artists, _activeCanonical.title);
			}
			if (const auto *nxt = _waveManager.advance()) {
				resolveAndPlayCanonicalTrack(nxt->meta, false);
				refillWaveQueueIfNeeded();
				updateSidebarQueueInfo();
				return;
			}
		}
		if (_waveActive && !_waveQueue.empty()) { advanceWave(); return; }
		if (_mode == Mode::TelegramLive && ::Media::Player::instance()->next(AudioMsgId::Type::Song)) return;
		if (_trackList->count() > 0) {
			_trackList->setCurrentRow((_trackList->currentRow() + 1) % _trackList->count());
			playSelectedRow();
		}
	}

	void playPrevious() {
		if (_mode == Mode::TelegramLive && ::Media::Player::instance()->previous(AudioMsgId::Type::Song)) return;
		if (_trackList->count() > 0) {
			_trackList->setCurrentRow((_trackList->currentRow() - 1 + _trackList->count()) % _trackList->count());
			playSelectedRow();
		}
	}

	void pinActiveTrackToProfile() {
		if (_mode == Mode::TelegramLive) {
			const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
			if (const auto doc = cur.audio()) {
				doc->session().data().savedMusic().save(doc, Data::FileOriginMessage(cur.contextId()));
				ShowToast(u"★ Playing track pinned to your Telegram Profile!"_q);
				return;
			}
		}
		if (!_currentLocalTrack.localPath.isEmpty() && QFileInfo::exists(_currentLocalTrack.localPath)) {
			UploadAudioToTelegramProfile(_currentLocalTrack.localPath);
			return;
		}
		pinSelectedRowToProfile();
	}

	void pinSelectedRowToProfile() {
		const int r = _trackList->currentRow();
		if (r < 0 || r >= int(_rows.size())) return;
		const auto &row = _rows[r];
		if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
			const auto &tg = _tgTracks[row.index];
			if (tg.doc) {
				tg.doc->session().data().savedMusic().save(tg.doc, Data::FileOriginMessage(tg.fullId));
				ShowToast(u"★ Track pinned to your Telegram Profile!"_q);
			}
		} else if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
			resolveAndCacheSoundCloud(_scTracks[row.index], 0, [](const QString &cachedPath) {
				UploadAudioToTelegramProfile(cachedPath);
			});
		} else if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
			resolveAndCacheYandex(_ymTracks[row.index], 0, [](const QString &cachedPath) {
				UploadAudioToTelegramProfile(cachedPath);
			});
		} else if (row.kind == UnifiedRow::Kind::Audius && row.index < int(_audiusTracks.size())) {
			resolveAndCacheAudius(_audiusTracks[row.index], 0, [](const QString &cachedPath) {
				UploadAudioToTelegramProfile(cachedPath);
			});
		} else if (row.kind == UnifiedRow::Kind::Local && row.index < int(Current().library.size())) {
			const auto &t = Current().library[row.index];
			if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath)) UploadAudioToTelegramProfile(t.localPath);
		}
	}

	void addTrackToChosenPlaylist(MusicTrack mt) {
		if (Current().playlists.empty()) {
			MusicPlaylist pl;
			pl.id = u"pl_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
			pl.name = u"Favorites"_q;
			Current().playlists.push_back(std::move(pl));
		}
		QStringList names;
		for (const auto &p : Current().playlists) names << p.name;
		bool ok = false;
		const auto chosen = QInputDialog::getItem(this, u"Add to Playlist"_q, u"Playlist:"_q, names, 0, false, &ok);
		if (!ok) return;
		const int pi = names.indexOf(chosen);
		if (pi < 0) return;
		Current().playlists[pi].tracks.push_back(std::move(mt));
		Save();
		refreshPlaylists();
		ShowToast(u"Added to "_q + chosen);
	}

	void addCatalogTrackToPlaylist(const CatalogTrackRef &ct) {
		addTrackToChosenPlaylist(catalogToMusicTrack(ct));
	}

	void addSelectedRowToPlaylist() {
		const int r = _trackList->currentRow();
		if (r < 0 || r >= int(_rows.size())) return;
		const auto &row = _rows[r];
		if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
			const auto &tg = _tgTracks[row.index];
			MusicTrack mt;
			mt.id = u"tg_%1"_q.arg(tg.fullId.msg.bare); mt.title = tg.title; mt.artist = tg.artist;
			mt.durationSec = tg.durationSec; mt.source = TrackSource::TelegramProfile;
			addTrackToChosenPlaylist(std::move(mt));
		} else if (row.kind == UnifiedRow::Kind::Vk && row.index < int(Current().vkLibrary.size())) {
			addTrackToChosenPlaylist(Current().vkLibrary[row.index]);
		} else if (row.kind == UnifiedRow::Kind::ApiTrack && row.index < int(_apiResult.merged.size())) {
			const auto &t = _apiResult.merged[row.index];
			MusicTrack mt;
			mt.id = t.externalId; mt.providerTrackId = t.externalId;
			mt.title = t.title; mt.artist = t.artists.join(u", "_q);
			mt.album = t.album; mt.durationSec = t.durationMs / 1000;
			mt.coverUrl = t.coverUrl; mt.externalUrl = t.previewUrl;
			mt.source = TrackSource::WebLink;
			addTrackToChosenPlaylist(std::move(mt));
		} else if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
			addCatalogTrackToPlaylist(_scTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
			addCatalogTrackToPlaylist(_ymTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Audius && row.index < int(_audiusTracks.size())) {
			addCatalogTrackToPlaylist(_audiusTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Catalog && row.index < int(_catalogTracks.size())) {
			addCatalogTrackToPlaylist(_catalogTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Local && row.index < int(Current().library.size())) {
			addTrackToChosenPlaylist(Current().library[row.index]);
		}
	}

	void onTick() {
		// NEVER early-return when hidden: playback completion, preloading, and wave/radio
		// auto-advance MUST keep running seamlessly in the background after closing the window!
		const bool uiVisible = _windowOpen && isVisible();

		if (uiVisible) {
			_uiAnimPhase += 0.12;
			if (_dockLoading) updateDockLoadingFrame();
			for (auto *b : _animButtons) b->stepAnimation();
			if (_homeSection && _homeSection->isVisible()) {
				for (auto *c : _vibeCards) c->stepAnimation();
			}
			if (_trackDelegate) {
				_trackDelegate->setAnimPhase(_uiAnimPhase);
			}
		}

		if (_mode == Mode::TelegramLive) {
			if (!_tgPlaying) {
				if (uiVisible && _hero && _homeSection && _homeSection->isVisible()) {
					_hero->stepIdle();
				}
				return;
			}
			if (uiVisible) {
				if (_hero && _homeSection && _homeSection->isVisible()) {
					_hero->setSpectrum(CurrentLiveSpectrum(), true);
				}
				if (_trackList) _trackList->viewport()->update();
			}
			const auto st = ::Media::Player::instance()->getState(AudioMsgId::Type::Song);
			if (st.length > 0 && st.frequency > 0) {
				const double pos = double(st.position) / double(st.frequency);
				const double dur = double(st.length) / double(st.frequency);
				if (_waveManager.shouldPreloadNext(pos, dur)) {
					if (const auto *nxt = _waveManager.peekNext()) {
						const auto key = CanonicalCacheKey(nxt->meta);
						if (_preloadedNextKey != key) {
							_preloadedNextKey = key;
							resolveAndPlayCanonicalTrack(nxt->meta, /*preloadOnly=*/true);
						}
					}
				}
			}
			return;
		}
		if (!_localPlaying) {
			if (uiVisible && _hero && _homeSection && _homeSection->isVisible()) {
				_hero->stepIdle();
			}
			return;
		}
		const double elapsed = _playClock.elapsed() / 1000.0;
		_currentPosSec = _startOffsetSec + elapsed * Current().eq.speedRatio;
		// Preload next queued track 15-20s before current ends (works in background too!)
		if (_waveManager.shouldPreloadNext(_currentPosSec, _totalDurSec)) {
			if (const auto *nxt = _waveManager.peekNext()) {
				const auto key = CanonicalCacheKey(nxt->meta);
				if (_preloadedNextKey != key) {
					_preloadedNextKey = key;
					resolveAndPlayCanonicalTrack(nxt->meta, /*preloadOnly=*/true);
				}
			}
		}
		if (_totalDurSec > 0.2 && _currentPosSec >= _totalDurSec) {
			_localPlaying = false;
			if (!_activeCanonical.title.isEmpty()) {
				LocalMusicStateDb::Instance().recordCompletion(_activeCanonical.artists, _activeCanonical.title);
			}
			if (_waveManager.isRadioActive() && _waveManager.hasNext()) {
				if (const auto *nxt = _waveManager.advance()) {
					resolveAndPlayCanonicalTrack(nxt->meta, false);
					refillWaveQueueIfNeeded();
					updateSidebarQueueInfo();
				}
			} else if (_waveActive) {
				advanceWave();
			} else {
				playNext();
			}
			return;
		}
		// Skip all UI updates & repaints when window is closed (0% GPU/UI cost in background!)
		if (!uiVisible) return;
		_posLbl->setText(FormatSec(int(std::floor(_currentPosSec))));
		if (_totalDurSec > 0.2) {
			_seekBar->setProgress(_currentPosSec / _totalDurSec);
		}
		if (!_spectrum.empty() && _hero && _homeSection && _homeSection->isVisible()) {
			const int idx = std::clamp(int(elapsed * 15.0), 0, int(_spectrum.size()) - 1);
			_hero->setSpectrum(_spectrum[idx], true);
		}
		if (_trackList) _trackList->viewport()->update();
	}

	void refreshPlaylists() {
		_plList->clear();
		for (const auto &p : Current().playlists) {
			_plList->addItem(u"%1  (%2)"_q.arg(p.name).arg(p.tracks.size()));
		}
		if (_selectedPlaylist >= 0 && _selectedPlaylist < _plList->count()) {
			_plList->setCurrentRow(_selectedPlaylist);
		}
		refreshPlaylistTracks();
	}

	void refreshPlaylistTracks() {
		_plTracksList->clear();
		if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) {
			_plTitleLbl->setText(u"Select or import a playlist"_q);
			return;
		}
		const auto &pl = Current().playlists[_selectedPlaylist];
		_plTitleLbl->setText(u"%1  ·  %2 tracks"_q.arg(pl.name).arg(pl.tracks.size()));
		for (const auto &t : pl.tracks) {
			auto *it = new QListWidgetItem(_plTracksList);
			it->setText(u"[%1] %2 — %3"_q.arg(SourceBadge(t.source), t.artist, t.title));
			it->setData(RoleTitle, t.title);
			it->setData(RoleArtist, t.artist);
			it->setData(RoleBadge, SourceBadge(t.source));
			it->setData(RoleBadgeColor, SourceColor(t.source));
			it->setData(RoleDuration, t.durationSec > 0 ? FormatSec(t.durationSec) : QString());
			if (!t.coverUrl.isEmpty()) {
				it->setData(RoleCoverUrl, t.coverUrl);
				requestCoverArt(t.coverUrl);
			}
		}
	}

	void syncEqUi() {
		_updating = true;
		const auto &eq = Current().eq;
		_eqEnableCheck->setChecked(eq.enabled);
		const int pi = _eqPresetCombo->findText(eq.presetName);
		if (pi >= 0) _eqPresetCombo->setCurrentIndex(pi);
		_visCombo->setCurrentIndex(int(eq.visualizer));
		for (int i = 0; i < 10; ++i) {
			const int v = int(std::lround(eq.gainsDb[i]));
			_eqSliders[i]->setValue(v);
			_eqValLbls[i]->setText(v > 0 ? u"+%1"_q.arg(v) : QString::number(v));
		}
		_slSpeed->setValue(int(std::lround(eq.speedRatio * 100.0)));
		_slBass->setValue(eq.bassBoost);
		_slRev->setValue(eq.reverbMix);
		_chk8D->setChecked(eq.spatial8D);
		_updating = false;
	}

	HeroVisualizerWidget *_hero = nullptr;
	GlassDockBar *_dockBar = nullptr;
	TrackRowDelegate *_trackDelegate = nullptr;
	std::vector<QPushButton*> _navBtns;
	std::vector<VectorIconButton*> _animButtons;
	std::vector<VibeMosaicCard*> _vibeCards;
	QWidget *_homeSection = nullptr;
	QWidget *_searchHeaderRow = nullptr;
	QLabel *_recentTitleLbl = nullptr;
	QLabel *_bgStatusLbl = nullptr;
	QLabel *_dockCoverLbl = nullptr;
	QLabel *_dockTitleLbl = nullptr;
	QLabel *_dockArtistLbl = nullptr;
	QLabel *_dockQualityLbl = nullptr;
	bool _dockLoading = false;
	QString _dockLoadingSub;
	int _dockLoadingDots = 3;
	QElapsedTimer _dockLoadAnimClock;
	DocumentData *_loadingPrevTgDoc = nullptr;
	QString _lastShownTitle;
	QString _lastShownArtist;
	QString _lastShownQuality;
	bool _lastShownPlaying = false;
	VectorIconButton *_playVecBtn = nullptr;
	QStackedWidget *_stack = nullptr;
	bool _updating = false;
	bool _windowOpen = true;
	double _uiAnimPhase = 0.0;
	Fn<void()> _onRequestClose;

	// Async Cover Cache (real 44x44 rounded album covers + FIFO queue + Dot-Matrix mosaic art)
	QHash<QString, QPixmap> _coverPixmaps;
	QSet<QString> _coverInFlight;
	QQueue<QString> _coverPending;
	QSet<QString> _coverQueuedSet;
	std::vector<QImage> _recentMosaicImages;
	QString _lastAutoCoverKey;

	// Discover tab
	QLineEdit *_searchEdit = nullptr;
	QLabel *_statusLbl = nullptr;
	QTimer _searchDebounceTimer;
	QString _searchType = u"all"_q;
	uint64_t _activeSearchGen = 0;
	std::vector<QPushButton*> _searchTypeChips;
	QFrame *_topResultFrame = nullptr;
	QLabel *_topResultTitle = nullptr;
	QLabel *_topResultSub = nullptr;
	QPushButton *_topResultActionBtn = nullptr;
	QPushButton *_explicitPreviewBtn = nullptr;
	CanonicalTrackMeta _lastUnresolvedPreviewTrack;
	CanonicalTrackMeta _activeCanonical;
	MusicApiClient *_api = nullptr;
	ApiSearchResult _apiResult;
	std::vector<ApiArtistCard> _directArtists;
	std::vector<ApiAlbumCard> _directAlbums;
	std::vector<CanonicalTrackMeta> _directLyrics;
	WaveQueueManager _waveManager;
	bool _waveRefillInFlight = false;
	QString _preloadedNextKey;
	int _providerFilter = 0;
	std::vector<QPushButton*> _filterChips;
	std::vector<QPushButton*> _waveChips;
	QListWidget *_trackList = nullptr;
	std::vector<TelegramTrackRef> _tgTracks;
	std::vector<int> _vkMatchedIdx;
	std::vector<CatalogTrackRef> _scTracks;
	std::vector<CatalogTrackRef> _ymTracks;
	std::vector<CatalogTrackRef> _audiusTracks;
	std::vector<CatalogTrackRef> _catalogTracks;
	std::vector<UnifiedRow> _rows;

	// Artist tab
	QLineEdit *_artistSearchEdit = nullptr;
	QLabel *_artistAvatarLbl = nullptr;
	QLabel *_artistNameLbl = nullptr;
	QLabel *_artistStatsLbl = nullptr;
	QListWidget *_artistTracksList = nullptr;
	QString _currentArtistName;
	std::vector<CatalogTrackRef> _artistTopTracks;

	// Wave
	bool _waveActive = false;
	std::vector<UnifiedRow> _waveQueue;
	int _wavePos = -1;

	// Playlists
	QListWidget *_plList = nullptr;
	QLabel *_plTitleLbl = nullptr;
	QListWidget *_plTracksList = nullptr;
	int _selectedPlaylist = -1;

	// EQ
	QCheckBox *_eqEnableCheck = nullptr;
	QComboBox *_eqPresetCombo = nullptr;
	QComboBox *_visCombo = nullptr;
	std::array<QSlider*, 10> _eqSliders{};
	std::array<QLabel*, 10> _eqValLbls{};
	QSlider *_slSpeed = nullptr, *_slRev = nullptr, *_slBass = nullptr;
	QLabel *_lblSpeed = nullptr, *_lblRev = nullptr, *_lblBass = nullptr;
	QCheckBox *_chk8D = nullptr;

	// Services, Smart Rotating Proxy & Embedded Account Webview + Optional yt-dlp
	QWidget *_servicesHost = nullptr;
	QVBoxLayout *_servicesLay = nullptr;
	QLabel *_proxyStatusLbl = nullptr;
	QNetworkAccessManager *_net = nullptr;
	QNetworkAccessManager *_proxyNet = nullptr;
	MusicProxyManager *_proxyMgr = nullptr;
	QString _ytDlpPath;
	QPointer<QProcess> _ytDlpProc;
	std::unique_ptr<Webview::Window> _accountWebview;
	QTcpServer *_oauthServer = nullptr;

	// Transport
	QLabel *_posLbl = nullptr;
	QLabel *_durLbl = nullptr;
	ClickSeekBar *_seekBar = nullptr;

	Mode _mode = Mode::TelegramLive;
	bool _tgPlaying = false;
	MusicTrack _currentLocalTrack;
	double _totalDurSec = 0.0;
	double _startOffsetSec = 0.0;
	double _currentPosSec = 0.0;
	bool _localPlaying = false;
	uint64 _playGen = 0;
	uint64 _streamGen = 0;
	QElapsedTimer _playClock;
	QTimer _tickTimer;
	std::vector<std::array<float, 24>> _spectrum;
	std::unique_ptr<Media::Audio::Track> _localAudio;
	rpl::lifetime _lifetime;
};

// Persistent singleton hub: lives across window open/close so music, EQ, preloading,
// and Wave/Radio auto-advance keep playing seamlessly in the background!
QPointer<MusicHubWidget> gPersistentHub;

class PersistentHubHost final : public Ui::RpWidget {
public:
	PersistentHubHost(QWidget *parent, int initialTab, const QString &importXgplPath, Fn<void()> onClose)
	: Ui::RpWidget(parent) {
		auto *lay = new QVBoxLayout(this);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(0);

		int targetTab = initialTab;
		if (!gPersistentHub) {
			gPersistentHub = new MusicHubWidget(nullptr, initialTab, importXgplPath);
			if (auto *app = QCoreApplication::instance()) {
				QObject::connect(app, &QCoreApplication::aboutToQuit, [] {
					if (gPersistentHub) {
						delete gPersistentHub.data();
						gPersistentHub = nullptr;
					}
				});
			}
		} else {
			if (auto *oldParent = gPersistentHub->parentWidget()) {
				if (auto *oldLay = oldParent->layout()) {
					oldLay->removeWidget(gPersistentHub);
				}
			}
			gPersistentHub->importXgplAndOpen(importXgplPath, targetTab);
			gPersistentHub->openTab(targetTab);
		}
		gPersistentHub->setCloseCallback(std::move(onClose));
		gPersistentHub->setParent(this);
		lay->addWidget(gPersistentHub);
		gPersistentHub->show();
		gPersistentHub->onWindowShown();
		setMinimumHeight(680);
	}

	~PersistentHubHost() override {
		if (gPersistentHub && gPersistentHub->parentWidget() == this) {
			gPersistentHub->setCloseCallback(nullptr);
			gPersistentHub->onWindowHidden();
			if (auto *lay = layout()) {
				lay->removeWidget(gPersistentHub);
			}
			gPersistentHub->hide();
			gPersistentHub->setParent(nullptr);
		}
	}
};

} // namespace

void OpenPlayer(std::shared_ptr<Ui::Show> show, int initialTab, const QString &importXgplPath) {
	if (!show) {
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (!controller) return;
		show = controller->uiShow();
	}
	show->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(960);
		box->setNoContentMargin(true);
		box->addRow(
			object_ptr<PersistentHubHost>(box, initialTab, importXgplPath, [=] {
				box->closeBox();
			}),
			QMargins(0, 0, 0, 0));
	}));
}

void FillMessageMenu(
		not_null<Ui::PopupMenu*> menu,
		not_null<HistoryItem*> item) {
	const auto media = item->media();
	const auto doc = media ? media->document() : nullptr;
	if (!doc) return;
	const auto fname = doc->filename().toLower();
	if (!fname.endsWith(u".xgpl"_q)) return;

	const auto origin = Data::FileOriginMessage(item->fullId());
	menu->addAction(u"🎵 Open xogram Playlist (.xgpl)"_q, [=] {
		const auto path = doc->location().name();
		if (!path.isEmpty() && QFileInfo::exists(path)) {
			OpenPlayer(nullptr, 2, path);
			return;
		}
		doc->save(origin, QString());
		ShowToast(u"Downloading .xgpl playlist… click again in a moment."_q);
	}, &st::menuIconSoundOn);
}

} // namespace Xogram::Music
