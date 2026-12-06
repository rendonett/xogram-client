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
#include "window/window_controller.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"
#include "xogram/appearance/appearance_settings.h"
#include "xogram/music/music_engine.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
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
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <QtNetwork/QTcpServer>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QInputDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSlider>
#include <QtWidgets/QStackedWidget>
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
			QColor(0x12, 0x12, 0x12), QColor(0x1c, 0x1c, 0x1e), QColor(0x28, 0x28, 0x2c),
			QColor(0x1d, 0xb9, 0x54), QColor(0xff, 0xff, 0xff), QColor(0xa7, 0xa7, 0xa7), QColor(0x2e, 0x2e, 0x32),
		};
	}
	if (skin == u"Apple Blur"_q) {
		return {
			QColor(0x16, 0x16, 0x1a), QColor(0x22, 0x22, 0x29), QColor(0x2e, 0x2e, 0x38),
			QColor(0xfa, 0x2d, 0x48), QColor(0xf8, 0xf8, 0xfc), QColor(0x9e, 0x9e, 0xaa), QColor(0x34, 0x34, 0x40),
		};
	}
	if (skin == u"Liquid Glass"_q) {
		return {
			QColor(0x0d, 0x14, 0x20), QColor(0x16, 0x22, 0x34), QColor(0x1e, 0x2f, 0x47),
			QColor(0x38, 0xbd, 0xf8), QColor(0xec, 0xf6, 0xff), QColor(0x8b, 0xa8, 0xc7), QColor(0x27, 0x3c, 0x58),
		};
	}
	if (skin == u"Neon Cyber"_q) {
		return {
			QColor(0x0f, 0x0b, 0x18), QColor(0x1a, 0x13, 0x2b), QColor(0x26, 0x1c, 0x3e),
			QColor(0xe8, 0x3e, 0xff), QColor(0xf5, 0xee, 0xff), QColor(0xa2, 0x8e, 0xc4), QColor(0x34, 0x26, 0x52),
		};
	}
	const auto st = Xogram::Appearance::ResolveUiSurfaceTheme(
		QColor(0x4f, 0xa8, 0xff),
		QColor(0x13, 0x16, 0x1f),
		QColor(0xf0, 0xf4, 0xfc),
		QColor(0x90, 0x9b, 0xb2));
	const bool dark = st.surface.lightness() < 128;
	const QColor card = dark ? st.surface.lighter(118) : st.surface.darker(105);
	const QColor hover = dark ? st.surface.lighter(134) : st.surface.darker(111);
	const QColor border = dark ? st.surface.lighter(152) : st.surface.darker(122);
	return { st.surface, card, hover, st.accent, st.text, st.subText, border };
}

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
		QWidget { background: transparent; color: %4; font-size: 12px; }
		QFrame#Card { background: %2; border: 1px solid %6; border-radius: 13px; }
		QFrame#TransportBar { background: %2; border: 1px solid %6; border-radius: 14px; }
		QLabel#Section { color: %5; font-size: 10px; font-weight: 700; letter-spacing: 0.8px; }
		QLabel#Muted { color: %5; font-size: 11px; }
		QPushButton { background: %2; border: 1px solid %6; border-radius: 9px; padding: 6px 11px; color: %4; font-weight: 600; }
		QPushButton:hover { background: %3; border-color: %7; }
		QPushButton#NavTab { padding: 6px 13px; border-radius: 10px; font-size: 12px; border: 1px solid transparent; }
		QPushButton#NavTab:checked { background: %7; border-color: %7; color: #ffffff; }
		QPushButton#WaveChip { padding: 4px 11px; border-radius: 13px; font-size: 11px; }
		QPushButton#WaveChip:checked { background: %7; border-color: %7; color: #ffffff; }
		QPushButton#AccentBtn { background: %7; border-color: %7; color: #ffffff; }
		QPushButton#AccentBtn:hover { background: %8; }
		QPushButton#IconRound { border-radius: 16px; padding: 0px; font-size: 13px; }
		QPushButton#PlayCircle { background: %7; border: none; border-radius: 18px; color: #ffffff; font-size: 14px; font-weight: 700; }
		QPushButton#PlayCircle:hover { background: %8; }
		QListWidget { background: %1; border: 1px solid %6; border-radius: 11px; padding: 5px; outline: none; }
		QListWidget::item { padding: 8px 10px; border-radius: 8px; margin-bottom: 2px; }
		QListWidget::item:selected { background: %7; color: #ffffff; font-weight: 600; }
		QListWidget::item:hover:!selected { background: %3; }
		QLineEdit, QComboBox { background: %1; border: 1px solid %6; border-radius: 9px; padding: 6px 10px; color: %4; }
		QLineEdit:focus, QComboBox:focus { border-color: %7; }
		QCheckBox { spacing: 6px; font-weight: 600; }
		QSlider::groove:horizontal { height: 5px; background: %6; border-radius: 3px; }
		QSlider::handle:horizontal { width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; background: %7; }
		QSlider::groove:vertical { width: 5px; background: %6; border-radius: 3px; }
		QSlider::handle:vertical { width: 14px; height: 14px; margin: 0 -5px; border-radius: 7px; background: %7; }
		QScrollArea { border: none; background: transparent; }
		QScrollBar:vertical { width: 6px; background: transparent; }
		QScrollBar::handle:vertical { background: %6; border-radius: 3px; min-height: 24px; }
		QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
	)")
		.arg(c.bg.name())
		.arg(c.card.name())
		.arg(c.surfaceHover.name())
		.arg(c.fg.name())
		.arg(c.sub.name())
		.arg(c.border.name())
		.arg(c.accent.name())
		.arg(c.accent.lighter(115).name());
}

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
// Spotify-Grade Click-Anywhere & Drag Seekbar (smooth circular thumb, 0 lag!)
// ============================================================================
class ClickSeekBar final : public QWidget {
public:
	explicit ClickSeekBar(QWidget *parent, Fn<void(double)> onSeekCommit)
	: QWidget(parent)
	, _onSeekCommit(std::move(onSeekCommit)) {
		setFixedHeight(22);
		setCursor(Qt::PointingHandCursor);
		setMouseTracking(true);
	}

	void setSkin(const SkinColors &c) { _skin = c; update(); }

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
		const double trackH = (_hovered || _dragging) ? 5.5 : 4.2;
		const double cy = height() * 0.5;
		const QRectF bgR(pad, cy - trackH * 0.5, trackW, trackH);

		p.setPen(Qt::NoPen);
		p.setBrush(_skin.border);
		p.drawRoundedRect(bgR, trackH * 0.5, trackH * 0.5);

		const double fillW = trackW * _progress;
		if (fillW > 0.5) {
			QLinearGradient g(bgR.left(), 0, bgR.left() + fillW, 0);
			g.setColorAt(0.0, _skin.accent.darker(115));
			g.setColorAt(1.0, _skin.accent.lighter(115));
			p.setBrush(g);
			p.drawRoundedRect(QRectF(pad, cy - trackH * 0.5, fillW, trackH), trackH * 0.5, trackH * 0.5);
		}

		// Circular smooth handle (expands subtly on hover/drag)
		const double r = _dragging ? 7.0 : (_hovered ? 6.2 : 4.8);
		const QPointF center(pad + fillW, cy);
		if (_hovered || _dragging) {
			QColor glow = _skin.accent;
			glow.setAlpha(75);
			p.setBrush(glow);
			p.drawEllipse(center, r + 3.0, r + 3.0);
		}
		p.setBrush(Qt::white);
		p.setPen(QPen(_skin.accent, 1.5));
		p.drawEllipse(center, r, r);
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
	Fn<void(double)> _onSeekCommit;
	double _progress = 0.0;
	bool _dragging = false;
	bool _hovered = false;
};

// ============================================================================
// Spicetify-Grade Hero Card + Real-Audio Live Visualizer (0% CPU when paused!)
// ============================================================================
class HeroVisualizerWidget final : public QWidget {
public:
	explicit HeroVisualizerWidget(QWidget *parent) : QWidget(parent) {
		setFixedHeight(94);
		_smooth.fill(0.05f);
	}

	void setSkin(const SkinColors &c) { _skin = c; update(); }

	void setCover(const QImage &img) { _cover = img; update(); }

	void setTrackMeta(const QString &title, const QString &artist, const QString &badge, const QColor &badgeCol) {
		if (_title == title && _artist == artist && _badge == badge) return;
		_title = title;
		_artist = artist;
		_badge = badge;
		_badgeColor = badgeCol;
		update();
	}

	void setSpectrum(const std::array<float, 24> &bars, bool playing) {
		_playing = playing;
		bool changed = false;
		for (int i = 0; i < 24; ++i) {
			const float target = playing ? bars[i] : 0.03f;
			const float next = _smooth[i] * 0.58f + target * 0.42f;
			if (std::abs(next - _smooth[i]) > 0.004f) changed = true;
			_smooth[i] = next;
		}
		if (playing) {
			_phase += 0.10;
			changed = true;
		}
		if (changed) update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
		QLinearGradient bg(r.topLeft(), r.bottomRight());
		bg.setColorAt(0.0, _skin.card);
		bg.setColorAt(0.65, QColor(
			std::clamp((_skin.card.red() * 4 + _skin.accent.red()) / 5, 0, 255),
			std::clamp((_skin.card.green() * 4 + _skin.accent.green()) / 5, 0, 255),
			std::clamp((_skin.card.blue() * 4 + _skin.accent.blue()) / 5, 0, 255)));
		bg.setColorAt(1.0, QColor(
			std::clamp((_skin.card.red() * 2 + _skin.accent.red()) / 3, 0, 255),
			std::clamp((_skin.card.green() * 2 + _skin.accent.green()) / 3, 0, 255),
			std::clamp((_skin.card.blue() * 2 + _skin.accent.blue()) / 3, 0, 255)));
		p.setBrush(bg);
		p.setPen(QPen(_skin.border, 1.0));
		p.drawRoundedRect(r, 14, 14);

		// Cover art square
		const QRectF artR(14, 15, 64, 64);
		QPainterPath artClip;
		artClip.addRoundedRect(artR, 12, 12);
		p.save();
		p.setClipPath(artClip);
		if (!_cover.isNull()) {
			p.drawImage(artR, _cover);
		} else {
			QLinearGradient artG(artR.topLeft(), artR.bottomRight());
			artG.setColorAt(0.0, _skin.accent);
			artG.setColorAt(1.0, _badgeColor.isValid() ? _badgeColor : _skin.accent.darker(150));
			p.fillRect(artR, artG);
			auto iconF = font(); iconF.setPixelSize(26); iconF.setBold(true); p.setFont(iconF);
			p.setPen(Qt::white);
			p.drawText(artR, Qt::AlignCenter, _playing ? u"♫"_q : u"♪"_q);
		}
		p.restore();

		// Real Audio Spectrum Visualizer
		const auto style = Current().eq.visualizer;
		if (style != VisualizerStyle::Off) {
			const QRectF visR(r.left() + r.width() * 0.48, r.top() + 14, r.width() * 0.50 - 12, r.height() - 26);
			p.setPen(Qt::NoPen);
			if (style == VisualizerStyle::NeonBars || style == VisualizerStyle::MirrorSpectrum) {
				const double gap = 3.5;
				const double bw = std::max(3.0, (visR.width() - gap * 23) / 24.0);
				for (int i = 0; i < 24; ++i) {
					const double v = std::clamp(double(_smooth[i]), 0.04, 1.0);
					const double x = visR.left() + i * (bw + gap);
					QColor col = _skin.accent;
					col.setAlpha(int(130 + 120 * v));
					p.setBrush(col);
					if (style == VisualizerStyle::MirrorSpectrum) {
						const double h = std::max(4.0, v * visR.height() * 0.92);
						p.drawRoundedRect(QRectF(x, visR.center().y() - h * 0.5, bw, h), 2, 2);
					} else {
						const double h = std::max(4.0, v * visR.height());
						p.drawRoundedRect(QRectF(x, visR.bottom() - h, bw, h), 2, 2);
					}
				}
			} else if (style == VisualizerStyle::WaveRibbon) {
				QPainterPath path;
				for (int i = 0; i < 24; ++i) {
					const double u = double(i) / 23.0;
					const double x = visR.left() + u * visR.width();
					const double y = visR.center().y() + std::sin(u * 10.0 + _phase) * (_smooth[i] * visR.height() * 0.45);
					if (i == 0) path.moveTo(x, y); else path.lineTo(x, y);
				}
				p.setPen(QPen(_skin.accent, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
				p.setBrush(Qt::NoBrush);
				p.drawPath(path);
			} else if (style == VisualizerStyle::CircularPulse) {
				const QPointF c(visR.right() - 40, visR.center().y());
				float avg = 0.0f; for (float v : _smooth) avg += v; avg /= 24.0f;
				p.setPen(QPen(_skin.accent, 2.2));
				p.setBrush(Qt::NoBrush);
				p.drawEllipse(c, 15.0 + avg * 18.0, 15.0 + avg * 18.0);
				for (int i = 0; i < 24; ++i) {
					const double a = (double(i) / 24.0) * 2.0 * kPi + _phase * 0.22;
					p.drawLine(
						QPointF(c.x() + std::cos(a) * 17.0, c.y() + std::sin(a) * 17.0),
						QPointF(c.x() + std::cos(a) * (17.0 + _smooth[i] * 21.0), c.y() + std::sin(a) * (17.0 + _smooth[i] * 21.0)));
				}
			}
		}

		// Track Metadata
		const QRectF textR(90, 14, r.width() * 0.46 - 20, r.height() - 28);
		auto tf = font(); tf.setPixelSize(15); tf.setBold(true); p.setFont(tf);
		p.setPen(_skin.fg);
		p.drawText(QRectF(textR.left(), textR.top(), textR.width(), 24), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(tf).elidedText(_title.isEmpty() ? u"No track playing"_q : _title, Qt::ElideRight, int(textR.width())));

		auto sf = font(); sf.setPixelSize(12); p.setFont(sf);
		p.setPen(_skin.sub);
		p.drawText(QRectF(textR.left(), textR.top() + 24, textR.width(), 20), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(sf).elidedText(_artist.isEmpty() ? u"Search any artist/track or play in Telegram"_q : _artist, Qt::ElideRight, int(textR.width())));

		if (!_badge.isEmpty()) {
			auto bf = font(); bf.setPixelSize(9); bf.setBold(true); p.setFont(bf);
			const int bw = QFontMetrics(bf).horizontalAdvance(_badge) + 14;
			const QRectF bR(textR.left(), textR.top() + 47, bw, 17);
			p.setPen(Qt::NoPen);
			p.setBrush(_badgeColor.isValid() ? _badgeColor : _skin.accent);
			p.drawRoundedRect(bR, 8, 8);
			p.setPen(Qt::white);
			p.drawText(bR, Qt::AlignCenter, _badge);
		}
	}

private:
	SkinColors _skin;
	QImage _cover;
	QString _title;
	QString _artist;
	QString _badge;
	QColor _badgeColor;
	std::array<float, 24> _smooth{};
	double _phase = 0.0;
	bool _playing = false;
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

// ============================================================================
// Dotify-Grade In-Telegram xogram Music Hub
// ============================================================================
class MusicHubWidget final : public Ui::RpWidget {
public:
	MusicHubWidget(QWidget *parent, int initialTab, const QString &importXgplPath)
	: Ui::RpWidget(parent) {
		Init();
		_net = new QNetworkAccessManager(this);

		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(16, 4, 16, 10);
		root->setSpacing(10);

		// 1. Hero Visualizer Banner
		_hero = new HeroVisualizerWidget(this);
		root->addWidget(_hero);

		// 2. Navigation Bar + Skin Picker
		auto *navRow = new QHBoxLayout();
		navRow->setSpacing(6);
		auto *navGroup = new QButtonGroup(this);
		navGroup->setExclusive(true);
		const QStringList tabNames = {
			u"🎵 Discover & Wave"_q,
			u"👤 Artist"_q,
			u"☰ Playlists"_q,
			u"🎚 EQ & FX"_q,
			u"🔗 Services"_q,
		};
		for (int i = 0; i < tabNames.size(); ++i) {
			auto *btn = new QPushButton(tabNames[i], this);
			btn->setObjectName(u"NavTab"_q);
			btn->setCheckable(true);
			navGroup->addButton(btn, i);
			connect(btn, &QPushButton::clicked, this, [=] { switchTab(i); });
			navRow->addWidget(btn);
			_navBtns.push_back(btn);
		}
		navRow->addStretch(1);

		_skinCombo = new QComboBox(this);
		_skinCombo->addItems({ u"Theme Sync"_q, u"Spotify Dark"_q, u"Liquid Glass"_q, u"Apple Blur"_q, u"Neon Cyber"_q });
		_skinCombo->setCurrentText(Current().eq.playerSkin);
		connect(_skinCombo, &QComboBox::currentTextChanged, this, [=](const QString &skin) {
			Current().eq.playerSkin = skin;
			Save();
			applySkin();
		});
		navRow->addWidget(_skinCombo);
		root->addLayout(navRow);

		// 3. Stacked Pages
		_stack = new QStackedWidget(this);
		_stack->addWidget(buildMainTab());
		_stack->addWidget(buildArtistTab());
		_stack->addWidget(buildPlaylistsTab());
		_stack->addWidget(buildEqTab());
		_stack->addWidget(buildServicesTab());
		root->addWidget(_stack, 1);

		// 4. Polished Spotify-Style Bottom Transport Bar (Click-Anywhere Seek + Download + Profile Pin!)
		auto *bar = new QFrame(this);
		bar->setObjectName(u"TransportBar"_q);
		auto *bl = new QHBoxLayout(bar);
		bl->setContentsMargins(10, 7, 10, 7);
		bl->setSpacing(8);

		auto *prevBtn = new QPushButton(u"⏮"_q, bar);
		prevBtn->setObjectName(u"IconRound"_q);
		prevBtn->setFixedSize(32, 32);
		connect(prevBtn, &QPushButton::clicked, this, [=] { playPrevious(); });

		_playBtn = new QPushButton(u"▶"_q, bar);
		_playBtn->setObjectName(u"PlayCircle"_q);
		_playBtn->setFixedSize(36, 36);
		connect(_playBtn, &QPushButton::clicked, this, [=] { togglePlayPause(); });

		auto *nextBtn = new QPushButton(u"⏭"_q, bar);
		nextBtn->setObjectName(u"IconRound"_q);
		nextBtn->setFixedSize(32, 32);
		connect(nextBtn, &QPushButton::clicked, this, [=] { playNext(); });

		_posLbl = new QLabel(u"0:00"_q, bar);
		_posLbl->setObjectName(u"Muted"_q);
		_posLbl->setFixedWidth(36);
		_posLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

		_seekBar = new ClickSeekBar(bar, [=](double frac) {
			if (_mode == Mode::TelegramLive) {
				::Media::Player::instance()->finishSeeking(AudioMsgId::Type::Song, frac);
			} else if (_totalDurSec > 0.5) {
				startLocalTrack(_currentLocalTrack, frac * _totalDurSec);
			}
		});

		_durLbl = new QLabel(u"0:00"_q, bar);
		_durLbl->setObjectName(u"Muted"_q);
		_durLbl->setFixedWidth(36);

		auto *dlNowBtn = new QPushButton(u"⬇"_q, bar);
		dlNowBtn->setObjectName(u"IconRound"_q);
		dlNowBtn->setFixedSize(32, 32);
		dlNowBtn->setToolTip(u"Download playing track as file"_q);
		connect(dlNowBtn, &QPushButton::clicked, this, [=] { downloadActiveTrack(); });

		auto *pinNowBtn = new QPushButton(u"★ Profile"_q, bar);
		pinNowBtn->setToolTip(u"Pin playing track to your Telegram Profile"_q);
		connect(pinNowBtn, &QPushButton::clicked, this, [=] { pinActiveTrackToProfile(); });

		bl->addWidget(prevBtn);
		bl->addWidget(_playBtn);
		bl->addWidget(nextBtn);
		bl->addWidget(_posLbl);
		bl->addWidget(_seekBar, 1);
		bl->addWidget(_durLbl);
		bl->addWidget(dlNowBtn);
		bl->addWidget(pinNowBtn);
		root->addWidget(bar);

		// Subscribe LIVE to Telegram's native Media::Player::instance()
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
			if (type == AudioMsgId::Type::Song && _waveActive) {
				advanceWave();
			}
		}, _lifetime);

		// Optimized 40ms visualizer tick (auto-pauses when idle -> 0% CPU lag!)
		_tickTimer.setInterval(40);
		connect(&_tickTimer, &QTimer::timeout, this, [=] { onTick(); });
		_tickTimer.start();

		if (!importXgplPath.isEmpty() && QFileInfo::exists(importXgplPath)) {
			MusicPlaylist imported;
			QString err;
			if (ImportPortablePlaylistFile(importXgplPath, &imported, &err)) {
				_selectedPlaylist = int(Current().playlists.size()) - 1;
				initialTab = 2;
			}
		}

		applySkin();
		refreshCombinedList();
		refreshPlaylists();
		syncEqUi();
		rebuildServicesUi();
		syncFromTelegramPlayer();
		switchTab(initialTab);
		searchTelegramMusic(QString());
		setMinimumHeight(590);
	}

	~MusicHubWidget() override {
		_tickTimer.stop();
		_localAudio.reset();
		if (_oauthServer) _oauthServer->close();
	}

private:
	enum class Mode { TelegramLive, LocalEq };

	struct UnifiedRow {
		enum class Kind { Telegram, SoundCloud, Yandex, Audius, Catalog, Local };
		Kind kind = Kind::Telegram;
		int index = -1;
	};

	void applySkin() {
		const auto colors = ResolveSkinColors(Current().eq.playerSkin);
		setStyleSheet(HubStyleSheet(colors));
		_hero->setSkin(colors);
		_seekBar->setSkin(colors);
	}

	void switchTab(int idx) {
		idx = std::clamp(idx, 0, int(_navBtns.size()) - 1);
		_stack->setCurrentIndex(idx);
		for (int i = 0; i < int(_navBtns.size()); ++i) {
			_navBtns[i]->setChecked(i == idx);
		}
	}

	QWidget *buildMainTab() {
		auto *page = new QWidget(this);
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(8);

		auto *top = new QHBoxLayout();
		top->setSpacing(6);
		_searchEdit = new QLineEdit(page);
		_searchEdit->setPlaceholderText(u"Search full tracks (Telegram · SoundCloud · Yandex · Audius · Deezer · Local)…"_q);
		connect(_searchEdit, &QLineEdit::returnPressed, this, [=] { runUnifiedSearch(_searchEdit->text().trimmed()); });

		auto *searchBtn = new QPushButton(u"🔍 Search"_q, page);
		searchBtn->setObjectName(u"AccentBtn"_q);
		connect(searchBtn, &QPushButton::clicked, this, [=] { runUnifiedSearch(_searchEdit->text().trimmed()); });

		auto *addFileBtn = new QPushButton(u"+ Audio"_q, page);
		connect(addFileBtn, &QPushButton::clicked, this, [=] {
			const auto files = QFileDialog::getOpenFileNames(
				this, u"Add Audio Files"_q, QString(),
				u"Audio (*.mp3 *.flac *.wav *.ogg *.opus *.m4a *.aac);;All (*)"_q);
			if (files.isEmpty()) return;
			for (const auto &f : files) Current().library.push_back(ProbeAudioTrack(f));
			Save();
			refreshCombinedList();
		});

		auto *addDirBtn = new QPushButton(u"+ Folder"_q, page);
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

		top->addWidget(_searchEdit, 1);
		top->addWidget(searchBtn);
		top->addWidget(addFileBtn);
		top->addWidget(addDirBtn);
		lay->addLayout(top);

		// Provider Filter Bar (Noverplay-style unified multi-provider search!)
		auto *provRow = new QHBoxLayout();
		provRow->setSpacing(5);
		auto *pLbl = new QLabel(u"SOURCE:"_q, page); pLbl->setObjectName(u"Section"_q); provRow->addWidget(pLbl);
		const std::vector<std::pair<QString, int>> filters = {
			{ u"All"_q, 0 }, { u"TG"_q, 1 }, { u"SoundCloud"_q, 2 },
			{ u"Yandex"_q, 3 }, { u"Audius"_q, 4 }, { u"Deezer 30s"_q, 5 }, { u"Local"_q, 6 },
		};
		for (const auto &[lbl, fId] : filters) {
			auto *fb = new QPushButton(lbl, page);
			fb->setObjectName(u"WaveChip"_q);
			fb->setCheckable(true);
			fb->setChecked(fId == 0);
			connect(fb, &QPushButton::clicked, this, [=] {
				_providerFilter = fId;
				for (auto *b : _filterChips) b->setChecked(b == fb);
				refreshCombinedList();
			});
			provRow->addWidget(fb);
			_filterChips.push_back(fb);
		}
		provRow->addStretch(1);
		lay->addLayout(provRow);

		// Smart Wave Strip
		auto *waveRow = new QHBoxLayout();
		waveRow->setSpacing(5);
		auto *wLbl = new QLabel(u"WAVE:"_q, page); wLbl->setObjectName(u"Section"_q); waveRow->addWidget(wLbl);
		const std::vector<std::pair<QString, QString>> waves = {
			{ u"🔥 My Wave"_q, u""_q },
			{ u"🌙 Chill"_q, u"chill lofi ambient slow"_q },
			{ u"⚡ Phonk"_q, u"phonk drift bass hard"_q },
			{ u"🎧 Focus"_q, u"instrumental piano beat"_q },
			{ u"🎯 Similar"_q, u"__SIMILAR__"_q },
		};
		for (const auto &[lbl, q] : waves) {
			auto *cb = new QPushButton(lbl, page);
			cb->setObjectName(u"WaveChip"_q);
			cb->setCheckable(true);
			connect(cb, &QPushButton::clicked, this, [=, query = q] {
				for (auto *b : _waveChips) b->setChecked(b == cb);
				startSmartWave(query);
			});
			waveRow->addWidget(cb);
			_waveChips.push_back(cb);
		}
		waveRow->addStretch(1);
		_statusLbl = new QLabel(u"Ready"_q, page);
		_statusLbl->setObjectName(u"Muted"_q);
		waveRow->addWidget(_statusLbl);
		lay->addLayout(waveRow);

		_trackList = new QListWidget(page);
		connect(_trackList, &QListWidget::itemDoubleClicked, this, [=] { playSelectedRow(); });
		lay->addWidget(_trackList, 1);

		// Row actions
		auto *act = new QHBoxLayout();
		act->setSpacing(6);
		auto *playRowBtn = new QPushButton(u"▶ Play"_q, page);
		playRowBtn->setObjectName(u"AccentBtn"_q);
		connect(playRowBtn, &QPushButton::clicked, this, [=] { playSelectedRow(); });

		auto *artBtn = new QPushButton(u"👤 Artist Card"_q, page);
		connect(artBtn, &QPushButton::clicked, this, [=] { openArtistCardForSelectedRow(); });

		auto *dlRowBtn = new QPushButton(u"⬇ Download"_q, page);
		connect(dlRowBtn, &QPushButton::clicked, this, [=] { downloadSelectedRow(); });

		auto *pinRowBtn = new QPushButton(u"★ Profile"_q, page);
		connect(pinRowBtn, &QPushButton::clicked, this, [=] { pinSelectedRowToProfile(); });

		auto *toPlBtn = new QPushButton(u"+ Playlist"_q, page);
		connect(toPlBtn, &QPushButton::clicked, this, [=] { addSelectedRowToPlaylist(); });

		auto *delBtn = new QPushButton(u"🗑"_q, page);
		delBtn->setFixedWidth(34);
		connect(delBtn, &QPushButton::clicked, this, [=] {
			const int r = _trackList->currentRow();
			if (r < 0 || r >= int(_rows.size())) return;
			if (_rows[r].kind == UnifiedRow::Kind::Local && _rows[r].index >= 0) {
				Current().library.erase(Current().library.begin() + _rows[r].index);
				Save();
				refreshCombinedList();
			}
		});

		act->addWidget(playRowBtn);
		act->addWidget(artBtn);
		act->addWidget(dlRowBtn);
		act->addWidget(pinRowBtn);
		act->addWidget(toPlBtn);
		act->addStretch(1);
		act->addWidget(delBtn);
		lay->addLayout(act);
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
		connect(_artistTracksList, &QListWidget::itemDoubleClicked, this, [=] {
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

		auto *impUrl = new QPushButton(u"🌐 Import URL (SC / Yandex / Deezer)"_q, leftCard);
		connect(impUrl, &QPushButton::clicked, this, [=] { importPlaylistByUrl(); });
		ll->addWidget(impUrl);
		lay->addWidget(leftCard);

		auto *rightCard = new QFrame(page);
		rightCard->setObjectName(u"Card"_q);
		auto *rl = new QVBoxLayout(rightCard);
		rl->setContentsMargins(10, 10, 10, 10);
		rl->setSpacing(6);
		_plTitleLbl = new QLabel(u"Select or import a playlist"_q, rightCard);
		_plTitleLbl->setStyleSheet(u"font-size: 14px; font-weight: 700;"_q);
		rl->addWidget(_plTitleLbl);

		_plTracksList = new QListWidget(rightCard);
		connect(_plTracksList, &QListWidget::itemDoubleClicked, this, [=] { playSelectedPlaylistTrack(); });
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
		while (auto *it = _servicesLay->takeAt(0)) {
			if (auto *w = it->widget()) w->deleteLater();
			delete it;
		}
		for (int i = 0; i < int(Current().services.size()); ++i) {
			auto &svc = Current().services[i];
			auto *card = new QFrame(_servicesHost);
			card->setObjectName(u"Card"_q);
			auto *cl = new QHBoxLayout(card);
			cl->setContentsMargins(12, 9, 12, 9);

			auto *info = new QVBoxLayout();
			info->setSpacing(2);
			auto *nm = new QLabel(svc.name, card);
			nm->setStyleSheet(u"font-size: 13px; font-weight: 700;"_q);
			auto *st = new QLabel(
				svc.connected ? (u"● "_q + (svc.accountLabel.isEmpty() ? u"Connected"_q : svc.accountLabel)) : u"○ Official OAuth / CSV / M3U import"_q,
				card);
			st->setStyleSheet(svc.connected ? u"color: #4ade80; font-size: 11px;"_q : u"color: #909bb2; font-size: 11px;"_q);
			info->addWidget(nm);
			info->addWidget(st);
			cl->addLayout(info, 1);

			if (svc.id == u"telegram"_q) {
				auto *syncBtn = new QPushButton(u"↻ Scan TG Music"_q, card);
				syncBtn->setObjectName(u"AccentBtn"_q);
				connect(syncBtn, &QPushButton::clicked, this, [=] { searchTelegramMusic(QString()); switchTab(0); });
				cl->addWidget(syncBtn);
			} else {
				if (svc.id == u"yandex"_q && svc.connected && !svc.token.isEmpty()) {
					auto *likesBtn = new QPushButton(u"❤ Sync Likes"_q, card);
					connect(likesBtn, &QPushButton::clicked, this, [=] { syncYandexUserLikes(); });
					cl->addWidget(likesBtn);
				}
				auto *loginBtn = new QPushButton(
					svc.id == u"soundcloud"_q
						? (svc.connected ? u"Change client_id"_q : u"Set client_id…"_q)
						: (svc.id == u"yandex"_q
							? (svc.connected ? u"Change OAuth"_q : u"Set OAuth Token…"_q)
							: (svc.connected ? u"Update Token"_q : u"Connect…"_q)),
					card);
				loginBtn->setObjectName(u"AccentBtn"_q);
				connect(loginBtn, &QPushButton::clicked, this, [=] { connectOfficialService(i); });
				cl->addWidget(loginBtn);
				if (svc.connected) {
					auto *disc = new QPushButton(u"Disconnect"_q, card);
					connect(disc, &QPushButton::clicked, this, [=] {
						Current().services[i].connected = false;
						Current().services[i].accountLabel.clear();
						Current().services[i].token.clear();
						Save();
						rebuildServicesUi();
					});
					cl->addWidget(disc);
				}
			}
			_servicesLay->addWidget(card);
		}
		_servicesLay->addStretch(1);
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
		parts << u"%1 TG"_q.arg(_tgTracks.size());
		if (!_scTracks.empty() || !ServiceToken(u"soundcloud"_q).isEmpty()) {
			parts << u"%1 SC"_q.arg(_scTracks.size());
		}
		if (!_ymTracks.empty() || !ServiceToken(u"yandex"_q).isEmpty()) {
			parts << u"%1 YM"_q.arg(_ymTracks.size());
		}
		if (!_audiusTracks.empty()) {
			parts << u"%1 AU"_q.arg(_audiusTracks.size());
		}
		if (!_catalogTracks.empty()) {
			parts << u"%1 DZ"_q.arg(_catalogTracks.size());
		}
		_statusLbl->setText(parts.join(u" · "_q));
	}

	static QNetworkRequest makeSoundCloudRequest(const QUrl &url) {
		QNetworkRequest req(url);
		req.setRawHeader("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");
		req.setRawHeader("Accept", "application/json, text/javascript, */*; q=0.1");
		req.setRawHeader("Origin", "https://soundcloud.com");
		req.setRawHeader("Referer", "https://soundcloud.com/");
		req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
		return req;
	}

	static QNetworkRequest makeMediaDownloadRequest(const QUrl &url) {
		QNetworkRequest req(url);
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

	void runUnifiedSearch(const QString &query) {
		searchTelegramMusic(query);
		if (!query.isEmpty()) {
			searchAudius(query);
			searchPublicCatalog(query);
			if (!ServiceToken(u"soundcloud"_q).isEmpty()) {
				searchSoundCloud(query);
			} else {
				_scTracks.clear();
			}
			if (!ServiceToken(u"yandex"_q).isEmpty()) {
				searchYandexMusic(query);
			} else {
				_ymTracks.clear();
			}
		} else {
			_scTracks.clear();
			_ymTracks.clear();
			_audiusTracks.clear();
			_catalogTracks.clear();
			refreshCombinedList();
		}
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

	void searchSoundCloud(const QString &query) {
		const QString cid = ServiceToken(u"soundcloud"_q);
		if (cid.isEmpty() || query.isEmpty()) return;
		QUrl url(u"https://api-v2.soundcloud.com/search/tracks"_q);
		QUrlQuery q;
		q.addQueryItem(u"q"_q, query);
		q.addQueryItem(u"limit"_q, u"50"_q);
		q.addQueryItem(u"linked_partitioning"_q, u"true"_q);
		q.addQueryItem(u"access"_q, u"playable"_q);
		q.addQueryItem(u"client_id"_q, cid);
		url.setQuery(q);
		auto *reply = _net->get(makeSoundCloudRequest(url));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak) return;
			if (reply->error() != QNetworkReply::NoError) {
				const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				if (code == 401 || code == 403) {
					ShowToast(u"SoundCloud client_id expired/invalid (HTTP %1) — update it in Services tab."_q.arg(code));
				}
				return;
			}
			const auto arr = QJsonDocument::fromJson(reply->readAll()).object()[u"collection"_q].toArray();
			weak->_scTracks.clear();
			for (const auto &v : arr) {
				const auto o = v.toObject();
				// Filter out Go+ 30s snippets and region/DRM-blocked tracks so every [SC] row plays a FULL track!
				if (!hasOpenFullSoundCloudStream(o)) continue;
				auto ct = parseSoundCloudTrackObj(o);
				if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
					weak->_scTracks.push_back(std::move(ct));
				}
			}
			weak->updateSearchStatus();
			weak->refreshCombinedList();
		});
	}

	void searchYandexMusic(const QString &query) {
		const QString tok = ServiceToken(u"yandex"_q);
		if (tok.isEmpty() || query.isEmpty()) return;
		QUrl url(u"https://api.music.yandex.net/search"_q);
		QUrlQuery q;
		q.addQueryItem(u"text"_q, query);
		q.addQueryItem(u"type"_q, u"track"_q);
		q.addQueryItem(u"page"_q, u"0"_q);
		url.setQuery(q);
		auto *reply = _net->get(makeYandexRequest(url, tok));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak) return;
			if (reply->error() != QNetworkReply::NoError) {
				const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				if (code == 401 || code == 403) {
					ShowToast(u"Yandex OAuth token expired/invalid — update it in Services tab."_q);
				}
				return;
			}
			const auto arr = QJsonDocument::fromJson(reply->readAll())
				.object()[u"result"_q].toObject()[u"tracks"_q].toObject()[u"results"_q].toArray();
			weak->_ymTracks.clear();
			for (const auto &v : arr) {
				auto ct = parseYandexTrackObj(v.toObject());
				if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
					weak->_ymTracks.push_back(std::move(ct));
				}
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
		_statusLbl->setText(query.isEmpty() ? u"Loading TG music…"_q : u"Searching…"_q);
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
			weak->updateSearchStatus();
			weak->refreshCombinedList();
			if (onDone) onDone(!weak->_tgTracks.empty());
		}).fail([=](const MTP::Error &) {
			if (weak) weak->_statusLbl->setText(u"Ready"_q);
			if (onDone) onDone(false);
		}).send();
	}

	void searchPublicCatalog(const QString &query) {
		QUrl url(u"https://api.deezer.com/search"_q);
		QUrlQuery q;
		q.addQueryItem(u"q"_q, query);
		q.addQueryItem(u"limit"_q, u"25"_q);
		url.setQuery(q);
		auto *reply = _net->get(QNetworkRequest(url));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || reply->error() != QNetworkReply::NoError) return;
			const auto arr = QJsonDocument::fromJson(reply->readAll()).object()[u"data"_q].toArray();
			weak->_catalogTracks.clear();
			for (const auto &v : arr) {
				const auto o = v.toObject();
				CatalogTrackRef ct;
				ct.source = TrackSource::WebLink;
				ct.id = QString::number(o[u"id"_q].toVariant().toLongLong());
				ct.title = o[u"title"_q].toString();
				ct.artist = o[u"artist"_q].toObject()[u"name"_q].toString();
				ct.artistId = QString::number(o[u"artist"_q].toObject()[u"id"_q].toVariant().toLongLong());
				ct.album = o[u"album"_q].toObject()[u"title"_q].toString();
				ct.coverUrl = o[u"album"_q].toObject()[u"cover_medium"_q].toString();
				ct.durationSec = o[u"duration"_q].toInt();
				ct.previewUrl = o[u"preview"_q].toString();
				ct.externalUrl = o[u"link"_q].toString();
				if (!ct.title.isEmpty()) weak->_catalogTracks.push_back(std::move(ct));
			}
			weak->updateSearchStatus();
			weak->refreshCombinedList();
		});
	}

	void loadArtistByName(const QString &name) {
		if (name.isEmpty()) return;
		_artistNameLbl->setText(u"Loading %1…"_q.arg(name));
		QUrl url(u"https://api.deezer.com/search/artist"_q);
		QUrlQuery q;
		q.addQueryItem(u"q"_q, name);
		q.addQueryItem(u"limit"_q, u"1"_q);
		url.setQuery(q);
		auto *reply = _net->get(QNetworkRequest(url));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || reply->error() != QNetworkReply::NoError) return;
			const auto arr = QJsonDocument::fromJson(reply->readAll()).object()[u"data"_q].toArray();
			if (arr.isEmpty()) {
				weak->_artistNameLbl->setText(u"Artist not found"_q);
				return;
			}
			const auto a = arr.first().toObject();
			const QString aid = QString::number(a[u"id"_q].toVariant().toLongLong());
			weak->loadArtistById(aid, a[u"name"_q].toString(), a[u"picture_medium"_q].toString(),
				a[u"nb_fan"_q].toInt(), a[u"nb_album"_q].toInt());
		});
	}

	void loadArtistById(const QString &artistId, const QString &name, const QString &picUrl, int fans, int albums) {
		_currentArtistName = name;
		_artistNameLbl->setText(name);
		_artistStatsLbl->setText(u"%1 fans  ·  %2 albums"_q.arg(fans).arg(albums));
		_artistSearchEdit->setText(name);
		switchTab(1);

		const auto weak = QPointer<MusicHubWidget>(this);
		if (!picUrl.isEmpty()) {
			auto *imgRep = _net->get(QNetworkRequest(QUrl(picUrl)));
			connect(imgRep, &QNetworkReply::finished, this, [=] {
				imgRep->deleteLater();
				if (!weak || imgRep->error() != QNetworkReply::NoError) return;
				QImage img;
				if (img.loadFromData(imgRep->readAll())) {
					QImage circ(76, 76, QImage::Format_ARGB32_Premultiplied);
					circ.fill(Qt::transparent);
					QPainter p(&circ);
					p.setRenderHint(QPainter::Antialiasing, true);
					p.setRenderHint(QPainter::SmoothPixmapTransform, true);
					QPainterPath path; path.addEllipse(0, 0, 76, 76);
					p.setClipPath(path);
					p.drawImage(QRect(0, 0, 76, 76), img.scaled(76, 76, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
					weak->_artistAvatarLbl->setPixmap(QPixmap::fromImage(circ));
				}
			});
		}

		auto *topRep = _net->get(QNetworkRequest(QUrl(u"https://api.deezer.com/artist/%1/top?limit=25"_q.arg(artistId))));
		connect(topRep, &QNetworkReply::finished, this, [=] {
			topRep->deleteLater();
			if (!weak || topRep->error() != QNetworkReply::NoError) return;
			const auto arr = QJsonDocument::fromJson(topRep->readAll()).object()[u"data"_q].toArray();
			weak->_artistTopTracks.clear();
			weak->_artistTracksList->clear();
			for (const auto &v : arr) {
				const auto o = v.toObject();
				CatalogTrackRef ct;
				ct.id = QString::number(o[u"id"_q].toVariant().toLongLong());
				ct.title = o[u"title"_q].toString();
				ct.artist = name;
				ct.artistId = artistId;
				ct.album = o[u"album"_q].toObject()[u"title"_q].toString();
				ct.coverUrl = o[u"album"_q].toObject()[u"cover_medium"_q].toString();
				ct.durationSec = o[u"duration"_q].toInt();
				ct.previewUrl = o[u"preview"_q].toString();
				ct.externalUrl = o[u"link"_q].toString();
				weak->_artistTracksList->addItem(u"%1.  %2  —  %3   (%4)"_q
					.arg(weak->_artistTopTracks.size() + 1)
					.arg(ct.title, ct.album, FormatSec(ct.durationSec)));
				weak->_artistTopTracks.push_back(std::move(ct));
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

	void refreshCombinedList() {
		_trackList->setUpdatesEnabled(false);
		_trackList->clear();
		_rows.clear();
		const auto q = _searchEdit ? _searchEdit->text().trimmed().toLower() : QString();

		if (_providerFilter == 0 || _providerFilter == 1) {
			for (int i = 0; i < int(_tgTracks.size()); ++i) {
				const auto &t = _tgTracks[i];
				_rows.push_back({ UnifiedRow::Kind::Telegram, i });
				_trackList->addItem(u"[TG]  %1 — %2   (%3)"_q.arg(t.artist, t.title, FormatSec(t.durationSec)));
			}
		}
		if (_providerFilter == 0 || _providerFilter == 2) {
			for (int i = 0; i < int(_scTracks.size()); ++i) {
				const auto &c = _scTracks[i];
				_rows.push_back({ UnifiedRow::Kind::SoundCloud, i });
				_trackList->addItem(u"[SC]  %1 — %2   (%3)"_q.arg(c.artist, c.title, FormatSec(c.durationSec)));
			}
		}
		if (_providerFilter == 0 || _providerFilter == 3) {
			for (int i = 0; i < int(_ymTracks.size()); ++i) {
				const auto &c = _ymTracks[i];
				_rows.push_back({ UnifiedRow::Kind::Yandex, i });
				_trackList->addItem(u"[YM]  %1 — %2   (%3)"_q.arg(c.artist, c.title, FormatSec(c.durationSec)));
			}
		}
		if (_providerFilter == 0 || _providerFilter == 4) {
			for (int i = 0; i < int(_audiusTracks.size()); ++i) {
				const auto &c = _audiusTracks[i];
				_rows.push_back({ UnifiedRow::Kind::Audius, i });
				_trackList->addItem(u"[AUDIUS]  %1 — %2   (%3)"_q.arg(c.artist, c.title, FormatSec(c.durationSec)));
			}
		}
		if (_providerFilter == 0 || _providerFilter == 5) {
			for (int i = 0; i < int(_catalogTracks.size()); ++i) {
				const auto &c = _catalogTracks[i];
				_rows.push_back({ UnifiedRow::Kind::Catalog, i });
				_trackList->addItem(u"[DZ 30s]  %1 — %2   (%3)"_q.arg(c.artist, c.title, FormatSec(c.durationSec)));
			}
		}
		if (_providerFilter == 0 || _providerFilter == 6) {
			const auto &lib = Current().library;
			for (int i = 0; i < int(lib.size()); ++i) {
				const auto &t = lib[i];
				if (!q.isEmpty() && !t.title.toLower().contains(q) && !t.artist.toLower().contains(q)) continue;
				_rows.push_back({ UnifiedRow::Kind::Local, i });
				_trackList->addItem(u"[%1]  %2 — %3   (%4)"_q.arg(SourceBadge(t.source), t.artist, t.title, FormatSec(t.durationSec)));
			}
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
				_playBtn->setText(u"▶"_q);
				_tgPlaying = false;
			}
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

		_tgPlaying = ::Media::Player::ShowPauseIcon(state.state);
		_playBtn->setText(_tgPlaying ? u"⏸"_q : u"▶"_q);
		_hero->setTrackMeta(title, artist, u"TG LIVE · EQ"_q, QColor(0x2a, 0xab, 0xee));

		const int freq = std::max(1, state.frequency);
		const int posSec = int(state.position / freq);
		const int lenSec = state.length > 0 ? int(state.length / freq) : int(doc->duration() / 1000);
		_posLbl->setText(FormatSec(posSec));
		_durLbl->setText(FormatSec(lenSec));
		if (lenSec > 0) {
			_seekBar->setProgress(double(posSec) / double(lenSec));
		}
	}

	// Smart Play for Catalog / Imported tracks: tries full Telegram track first, else plays official preview!
	void playCatalogTrackSmart(const CatalogTrackRef &ct) {
		if (!ct.coverUrl.isEmpty()) fetchHeroCover(ct.coverUrl);
		// 1. Check if already in _tgTracks
		const auto tLow = ct.title.toLower();
		const auto aLow = ct.artist.toLower();
		for (const auto &tg : _tgTracks) {
			if (tg.title.toLower().contains(tLow) && (aLow.isEmpty() || tg.artist.toLower().contains(aLow))) {
				_localAudio.reset(); _localPlaying = false; _mode = Mode::TelegramLive;
				::Media::Player::instance()->play(AudioMsgId(tg.doc, tg.fullId));
				syncFromTelegramPlayer();
				return;
			}
		}
		// 2. Query Telegram Global Music for full track; fallback to official public preview
		const auto weak = QPointer<MusicHubWidget>(this);
		const QString q = (ct.artist + u" "_q + ct.title).trimmed();
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (controller) {
			auto &session = controller->session();
			session.api().request(MTPmessages_SearchGlobal(
				MTP_flags(MTPmessages_SearchGlobal::Flag(0)),
				MTP_int(0), MTPInputChannel(),
				MTP_string(q),
				MTP_inputMessagesFilterMusic(),
				MTP_int(0), MTP_int(0), MTP_int(0),
				MTP_inputPeerEmpty(), MTP_int(0), MTP_int(10)
			)).done([=, &session](const MTPmessages_Messages &result) {
				if (!weak) return;
				const QVector<MTPMessage> *messages = nullptr;
				result.match([](const MTPDmessages_messagesNotModified &) {}, [&](const auto &data) {
					session.data().processUsers(data.vusers());
					session.data().processChats(data.vchats());
					messages = &data.vmessages().v;
				});
				if (messages) {
					for (const auto &m : *messages) {
						const auto item = session.data().addNewMessage(m, MessageFlags(), NewMessageType::Existing);
						const auto doc = (item && item->media()) ? item->media()->document() : nullptr;
						if (doc && doc->isAudioFile()) {
							weak->_localAudio.reset(); weak->_localPlaying = false; weak->_mode = Mode::TelegramLive;
							::Media::Player::instance()->play(AudioMsgId(doc, item->fullId()));
							weak->syncFromTelegramPlayer();
							ShowToast(u"Playing full track from Telegram!"_q);
							return;
						}
					}
				}
				weak->playSmartProviderFallback(ct);
			}).fail([=](const MTP::Error &) {
				if (weak) weak->playSmartProviderFallback(ct);
			}).send();
			return;
		}
		playSmartProviderFallback(ct);
	}

	// Smart fallback chain for Artist Card / CSV / .xgpl / Deezer rows:
	// Yandex Music (user OAuth) -> SoundCloud (user client_id, FULL streams only!) -> Audius (open FULL MP3) -> Official 30s Preview!
	void playSmartProviderFallback(const CatalogTrackRef &ct) {
		const QString q = (ct.artist + u" "_q + ct.title).trimmed();
		const QString ymTok = ServiceToken(u"yandex"_q);
		const QString scCid = ServiceToken(u"soundcloud"_q);
		const auto weak = QPointer<MusicHubWidget>(this);

		auto tryAudius = [weak, ct, q]() {
			if (!weak) return;
			if (q.isEmpty()) {
				weak->playPublicPreviewUrl(ct);
				return;
			}
			QUrl url(u"https://api.audius.co/v1/tracks/search"_q);
			QUrlQuery uq;
			uq.addQueryItem(u"query"_q, q);
			uq.addQueryItem(u"limit"_q, u"5"_q);
			url.setQuery(uq);
			auto *rep = weak->_net->get(makeMediaDownloadRequest(url));
			connect(rep, &QNetworkReply::finished, weak, [=] {
				rep->deleteLater();
				if (!weak) return;
				if (rep->error() == QNetworkReply::NoError) {
					const auto arr = QJsonDocument::fromJson(rep->readAll()).object()[u"data"_q].toArray();
					const QString tLow = ct.title.toLower();
					for (const auto &v : arr) {
						const auto o = v.toObject();
						if (!o[u"is_streamable"_q].toBool(true)) continue;
						auto found = parseAudiusTrackObj(o);
						if (!found.id.isEmpty() && (found.title.toLower().contains(tLow) || tLow.contains(found.title.toLower()))) {
							if (found.coverUrl.isEmpty()) found.coverUrl = ct.coverUrl;
							ShowToast(u"Matched FULL track on Audius!"_q);
							weak->playAudiusTrack(found);
							return;
						}
					}
				}
				ShowToast(u"Full track not found in TG/YM/SC/Audius — playing 30s official preview."_q);
				weak->playPublicPreviewUrl(ct);
			});
		};

		auto trySoundCloud = [weak, ct, q, scCid, tryAudius]() {
			if (!weak) return;
			if (scCid.isEmpty() || q.isEmpty()) {
				tryAudius();
				return;
			}
			QUrl url(u"https://api-v2.soundcloud.com/search/tracks"_q);
			QUrlQuery uq;
			uq.addQueryItem(u"q"_q, q);
			uq.addQueryItem(u"limit"_q, u"15"_q);
			uq.addQueryItem(u"access"_q, u"playable"_q);
			uq.addQueryItem(u"client_id"_q, scCid);
			url.setQuery(uq);
			auto *rep = weak->_net->get(makeSoundCloudRequest(url));
			connect(rep, &QNetworkReply::finished, weak, [=] {
				rep->deleteLater();
				if (!weak) return;
				if (rep->error() == QNetworkReply::NoError) {
					const auto arr = QJsonDocument::fromJson(rep->readAll()).object()[u"collection"_q].toArray();
					for (const auto &v : arr) {
						const auto o = v.toObject();
						if (!hasOpenFullSoundCloudStream(o)) continue;
						auto found = parseSoundCloudTrackObj(o);
						if (!found.id.isEmpty()) {
							if (found.coverUrl.isEmpty()) found.coverUrl = ct.coverUrl;
							ShowToast(u"Matched FULL track on SoundCloud!"_q);
							weak->playSoundCloudTrack(found);
							return;
						}
					}
				}
				tryAudius();
			});
		};

		if (!ymTok.isEmpty() && !q.isEmpty()) {
			QUrl url(u"https://api.music.yandex.net/search"_q);
			QUrlQuery uq;
			uq.addQueryItem(u"text"_q, q);
			uq.addQueryItem(u"type"_q, u"track"_q);
			uq.addQueryItem(u"page"_q, u"0"_q);
			url.setQuery(uq);
			auto *rep = _net->get(makeYandexRequest(url, ymTok));
			connect(rep, &QNetworkReply::finished, this, [=] {
				rep->deleteLater();
				if (!weak) return;
				if (rep->error() == QNetworkReply::NoError) {
					const auto arr = QJsonDocument::fromJson(rep->readAll())
						.object()[u"result"_q].toObject()[u"tracks"_q].toObject()[u"results"_q].toArray();
					if (!arr.isEmpty()) {
						auto found = parseYandexTrackObj(arr.first().toObject());
						if (!found.id.isEmpty()) {
							if (found.coverUrl.isEmpty()) found.coverUrl = ct.coverUrl;
							ShowToast(u"Matched FULL track on Yandex Music!"_q);
							weak->playYandexTrack(found);
							return;
						}
					}
				}
				trySoundCloud();
			});
			return;
		}
		trySoundCloud();
	}

	void playPublicPreviewUrl(const CatalogTrackRef &ct) {
		if (ct.previewUrl.isEmpty()) {
			ShowToast(u"Not in your Telegram chats yet & no preview URL."_q);
			return;
		}
		_statusLbl->setText(u"Loading preview…"_q);
		auto *reply = _net->get(QNetworkRequest(QUrl(ct.previewUrl)));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || reply->error() != QNetworkReply::NoError) return;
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
			if (img.loadFromData(rep->readAll())) weak->_hero->setCover(img);
		});
	}

	// ============================================================================
	// SoundCloud, Yandex Music & Audius Full Streaming + Disk Cache (0% DRM bypass!)
	// ============================================================================
	void downloadHlsToFile(
			const QUrl &m3u8Url,
			const QString &destPath,
			uint64 sGen,
			Fn<void(const QString &)> onReady,
			Fn<void(const QString &)> onFail) {
		const auto weak = QPointer<MusicHubWidget>(this);
		auto *mRep = _net->get(makeMediaDownloadRequest(m3u8Url));
		connect(mRep, &QNetworkReply::finished, this, [=] {
			mRep->deleteLater();
			if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
			if (mRep->error() != QNetworkReply::NoError) {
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
			struct HlsState {
				QVector<QUrl> urls;
				int idx = 0;
				QString partPath;
				QString destPath;
				QFile outFile;
				Fn<void(const QString &)> onReady;
				Fn<void(const QString &)> onFail;
				std::function<void()> next;
			};
			auto st = std::make_shared<HlsState>();
			st->urls = std::move(segUrls);
			st->destPath = destPath;
			st->partPath = destPath + u".part"_q;
			st->onReady = onReady;
			st->onFail = onFail;
			QDir().mkpath(QFileInfo(destPath).absolutePath());
			st->outFile.setFileName(st->partPath);
			if (!st->outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				if (st->onFail) st->onFail(u"Cannot write cache file."_q);
				return;
			}
			st->next = [weak, st, sGen]() {
				if (!weak || (sGen != 0 && weak->_streamGen != sGen)) {
					st->outFile.close();
					QFile::remove(st->partPath);
					auto keepAlive = std::move(st->next);
					st->onReady = nullptr;
					st->onFail = nullptr;
					return;
				}
				if (st->idx >= st->urls.size()) {
					st->outFile.flush();
					st->outFile.close();
					QFile::remove(st->destPath);
					const bool renamed = QFile::rename(st->partPath, st->destPath);
					const QString finalPath = st->destPath;
					auto readyCb = std::move(st->onReady);
					auto failCb = std::move(st->onFail);
					auto keepAlive = std::move(st->next);
					if (renamed && readyCb) readyCb(finalPath);
					else if (failCb) failCb(u"Failed to finalize HLS cache."_q);
					return;
				}
				if (weak->_statusLbl) {
					weak->_statusLbl->setText(u"Buffering SC %1/%2…"_q.arg(st->idx + 1).arg(st->urls.size()));
				}
				const QUrl u = st->urls[st->idx++];
				auto *segRep = weak->_net->get(makeMediaDownloadRequest(u));
				connect(segRep, &QNetworkReply::finished, weak, [weak, st, segRep, sGen] {
					segRep->deleteLater();
					if (!weak || (sGen != 0 && weak->_streamGen != sGen)) {
						st->outFile.close();
						QFile::remove(st->partPath);
						auto keepAlive = std::move(st->next);
						st->onReady = nullptr;
						st->onFail = nullptr;
						return;
					}
					if (segRep->error() != QNetworkReply::NoError) {
						st->outFile.close();
						QFile::remove(st->partPath);
						auto failCb = std::move(st->onFail);
						auto keepAlive = std::move(st->next);
						st->onReady = nullptr;
						if (failCb) failCb(u"HLS segment download interrupted."_q);
						return;
					}
					st->outFile.write(segRep->readAll());
					if (st->next) st->next();
				});
			};
			st->next();
		});
	}

	void resolveAndCacheSoundCloud(
			const CatalogTrackRef &ct,
			uint64 sGen,
			Fn<void(const QString &localFile)> onReady) {
		const QString cid = ServiceToken(u"soundcloud"_q);
		if (cid.isEmpty()) {
			ShowToast(u"Set your SoundCloud client_id in Services tab first."_q);
			return;
		}
		const QString cacheDir = MusicCacheDir();
		const QString safeId = SanitizeFileName(ct.id);
		for (const auto &ext : { u".mp3"_q, u".m4a"_q, u".ogg"_q, u".audio"_q }) {
			const QString p = QDir(cacheDir).filePath(u"sc_%1%2"_q.arg(safeId, ext));
			if (QFileInfo::exists(p) && QFileInfo(p).size() > 8192) {
				if (onReady) onReady(p);
				return;
			}
		}

		if (_statusLbl) _statusLbl->setText(u"Resolving SoundCloud…"_q);
		QUrl trUrl(u"https://api-v2.soundcloud.com/tracks/%1"_q.arg(ct.id));
		QUrlQuery q;
		q.addQueryItem(u"client_id"_q, cid);
		trUrl.setQuery(q);
		const auto weak = QPointer<MusicHubWidget>(this);
		auto *trRep = _net->get(makeSoundCloudRequest(trUrl));
		connect(trRep, &QNetworkReply::finished, this, [=] {
			trRep->deleteLater();
			if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
			if (trRep->error() != QNetworkReply::NoError) {
				const int code = trRep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				ShowToast(u"SoundCloud track request failed (HTTP %1)."_q.arg(code));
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

				ScCand c;
				c.url = uStr;
				c.isHls = (proto == u"hls"_q);
				if (mime.contains(u"mpeg"_q)) {
					c.ext = u".mp3"_q;
					c.score = c.isHls ? 85 : 100; // Progressive MP3 first, HLS MP3 second!
				} else if (mime.contains(u"mp4"_q) || mime.contains(u"aac"_q)) {
					c.ext = u".m4a"_q;
					c.score = c.isHls ? 75 : 90;
				} else if (mime.contains(u"ogg"_q) || mime.contains(u"opus"_q)) {
					c.ext = u".ogg"_q;
					c.score = c.isHls ? 60 : 70;
				} else {
					c.ext = u".audio"_q;
					c.score = c.isHls ? 40 : 50;
				}
				cands.push_back(std::move(c));
			}
			std::sort(cands.begin(), cands.end(), [](const ScCand &a, const ScCand &b) {
				return a.score > b.score;
			});

			if (cands.empty()) {
				ShowToast(u"SoundCloud blocked/Go+ track (no open full stream)."_q);
				weak->updateSearchStatus();
				return;
			}

			// Try candidates sequentially with track_authorization until one resolves cleanly!
			struct ResolveChain {
				std::vector<ScCand> cands;
				int idx = 0;
				int lastHttp = 0;
				Fn<void(const QString &)> onReady;
				std::function<void()> tryNext;
			};
			auto chain = std::make_shared<ResolveChain>();
			chain->cands = std::move(cands);
			chain->onReady = onReady;
			chain->tryNext = [weak, chain, cid, trackAuth, cacheDir, safeId, sGen]() {
				if (!weak || (sGen != 0 && weak->_streamGen != sGen)) {
					auto keepAlive = std::move(chain->tryNext);
					chain->onReady = nullptr;
					return;
				}
				if (chain->idx >= int(chain->cands.size())) {
					const int httpErr = chain->lastHttp;
					auto keepAlive = std::move(chain->tryNext);
					chain->onReady = nullptr;
					ShowToast(u"SoundCloud stream rejected (HTTP %1). Refresh client_id in Services if 401/403."_q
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

				auto *resRep = weak->_net->get(makeSoundCloudRequest(resolveUrl));
				connect(resRep, &QNetworkReply::finished, weak, [=] {
					resRep->deleteLater();
					if (!weak || (sGen != 0 && weak->_streamGen != sGen)) {
						auto keepAlive = std::move(chain->tryNext);
						chain->onReady = nullptr;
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
						weak->downloadHlsToFile(QUrl(streamUrlStr), destPath, sGen, [chain](const QString &p) {
							auto readyCb = std::move(chain->onReady);
							auto keepAlive = std::move(chain->tryNext);
							if (readyCb) readyCb(p);
						}, [chain](const QString &) {
							if (chain->tryNext) chain->tryNext();
						});
						return;
					}
					if (weak->_statusLbl) weak->_statusLbl->setText(u"Loading SoundCloud MP3…"_q);
					auto *dlRep = weak->_net->get(makeMediaDownloadRequest(QUrl(streamUrlStr)));
					connect(dlRep, &QNetworkReply::finished, weak, [=] {
						dlRep->deleteLater();
						if (!weak || (sGen != 0 && weak->_streamGen != sGen)) {
							auto keepAlive = std::move(chain->tryNext);
							chain->onReady = nullptr;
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
								auto keepAlive = std::move(chain->tryNext);
								if (readyCb) readyCb(destPath);
								return;
							}
						}
						auto keepAlive = std::move(chain->tryNext);
						chain->onReady = nullptr;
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
				ShowToast(u"No unencrypted MP3/AAC stream available for this track."_q);
				weak->updateSearchStatus();
				return;
			}
			auto *xmlRep = weak->_net->get(makeYandexRequest(QUrl(bestInfoUrl), tok));
			connect(xmlRep, &QNetworkReply::finished, weak, [=] {
				xmlRep->deleteLater();
				if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
				if (xmlRep->error() != QNetworkReply::NoError) {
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
				_localAudio.reset(); _localPlaying = false; _mode = Mode::TelegramLive;
				::Media::Player::instance()->play(AudioMsgId(tg.doc, tg.fullId));
				syncFromTelegramPlayer();
			}
		} else if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
			playSoundCloudTrack(_scTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
			playYandexTrack(_ymTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Audius && row.index < int(_audiusTracks.size())) {
			playAudiusTrack(_audiusTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Catalog && row.index < int(_catalogTracks.size())) {
			++_streamGen;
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

	void openArtistCardForSelectedRow() {
		const int r = _trackList->currentRow();
		if (r >= 0 && r < int(_rows.size())) {
			const auto &row = _rows[r];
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
		if (_waveQueue.empty()) return;
		_wavePos = -1;
		advanceWave();
	}

	void advanceWave() {
		if (_waveQueue.empty()) return;
		_wavePos = (_wavePos + 1) % int(_waveQueue.size());
		const auto &row = _waveQueue[_wavePos];
		_statusLbl->setText(u"🔥 Wave %1/%2"_q.arg(_wavePos + 1).arg(_waveQueue.size()));
		if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
			const auto &tg = _tgTracks[row.index];
			if (tg.doc) {
				_localAudio.reset(); _localPlaying = false; _mode = Mode::TelegramLive;
				::Media::Player::instance()->play(AudioMsgId(tg.doc, tg.fullId));
				syncFromTelegramPlayer();
			}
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
		_mode = Mode::LocalEq;
		_currentLocalTrack = t;
		_localAudio.reset();
		_localPlaying = false;
		_startOffsetSec = std::max(0.0, startSec);
		_hero->setTrackMeta(t.title, t.artist, SourceBadge(t.source), SourceColor(t.source));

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
				weak->_playBtn->setText(u"⏸"_q);
				weak->_durLbl->setText(FormatSec(int(std::round(weak->_totalDurSec))));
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
			_localAudio.reset(); _localPlaying = false; _playBtn->setText(u"▶"_q);
		} else if (!_currentLocalTrack.localPath.isEmpty()) {
			startLocalTrack(_currentLocalTrack, _currentPosSec);
		} else {
			playSelectedRow();
		}
	}

	void playNext() {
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
		if (!isVisible()) return;
		if (_mode == Mode::TelegramLive) {
			if (!_tgPlaying) return; // 0% CPU when paused!
			_hero->setSpectrum(CurrentLiveSpectrum(), true);
			return;
		}
		if (!_localPlaying) return;
		const double elapsed = _playClock.elapsed() / 1000.0;
		_currentPosSec = _startOffsetSec + elapsed * Current().eq.speedRatio;
		if (_totalDurSec > 0.2 && _currentPosSec >= _totalDurSec) {
			_localPlaying = false;
			if (_waveActive) advanceWave();
			else playNext();
			return;
		}
		_posLbl->setText(FormatSec(int(std::floor(_currentPosSec))));
		if (_totalDurSec > 0.2) {
			_seekBar->setProgress(_currentPosSec / _totalDurSec);
		}
		if (!_spectrum.empty()) {
			const int idx = std::clamp(int(elapsed * 20.0), 0, int(_spectrum.size()) - 1);
			_hero->setSpectrum(_spectrum[idx], true);
		}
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
			_plTracksList->addItem(u"[%1]  %2 — %3"_q.arg(SourceBadge(t.source), t.artist, t.title));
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
	std::vector<QPushButton*> _navBtns;
	QComboBox *_skinCombo = nullptr;
	QStackedWidget *_stack = nullptr;
	bool _updating = false;

	// Discover tab
	QLineEdit *_searchEdit = nullptr;
	QLabel *_statusLbl = nullptr;
	int _providerFilter = 0; // 0=All, 1=TG, 2=SC, 3=YM, 4=Audius, 5=DZ, 6=Local
	std::vector<QPushButton*> _filterChips;
	std::vector<QPushButton*> _waveChips;
	QListWidget *_trackList = nullptr;
	std::vector<TelegramTrackRef> _tgTracks;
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

	// Services
	QWidget *_servicesHost = nullptr;
	QVBoxLayout *_servicesLay = nullptr;
	QNetworkAccessManager *_net = nullptr;
	QTcpServer *_oauthServer = nullptr;

	// Transport
	QPushButton *_playBtn = nullptr;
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

} // namespace

void OpenPlayer(std::shared_ptr<Ui::Show> show, int initialTab, const QString &importXgplPath) {
	if (!show) {
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (!controller) return;
		show = controller->uiShow();
	}
	show->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(780);
		box->setTitle(rpl::single(u"xogram Music"_q));
		box->addRow(
			object_ptr<MusicHubWidget>(box, initialTab, importXgplPath),
			QMargins(0, 0, 0, 0));
		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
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
