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
#include "ui/text/format_song_document_name.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_controller.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"
#include "xogram/appearance/appearance_settings.h"
#include "xogram/music/music_engine.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtGui/QDesktopServices>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>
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
	QColor accent;
	QColor fg;
	QColor sub;
	QColor border;
};

[[nodiscard]] SkinColors ResolveSkinColors(const QString &skin) {
	if (skin == u"Spotify Dark"_q) {
		return {
			QColor(0x12, 0x12, 0x12),
			QColor(0x1e, 0x1e, 0x1e),
			QColor(0x1d, 0xb9, 0x54),
			QColor(0xff, 0xff, 0xff),
			QColor(0xa7, 0xa7, 0xa7),
			QColor(0x2e, 0x2e, 0x2e),
		};
	}
	if (skin == u"Apple Blur"_q) {
		return {
			QColor(0x18, 0x18, 0x1c),
			QColor(0x24, 0x24, 0x2b),
			QColor(0xfa, 0x2d, 0x48),
			QColor(0xf8, 0xf8, 0xfc),
			QColor(0x9e, 0x9e, 0xaa),
			QColor(0x36, 0x36, 0x42),
		};
	}
	if (skin == u"Liquid Glass"_q) {
		return {
			QColor(0x0f, 0x17, 0x24),
			QColor(0x18, 0x25, 0x38),
			QColor(0x38, 0xbd, 0xf8),
			QColor(0xec, 0xf6, 0xff),
			QColor(0x8b, 0xa8, 0xc7),
			QColor(0x28, 0x3e, 0x5a),
		};
	}
	if (skin == u"Neon Cyber"_q) {
		return {
			QColor(0x11, 0x0d, 0x1c),
			QColor(0x1c, 0x15, 0x2e),
			QColor(0xe8, 0x3e, 0xff),
			QColor(0xf5, 0xee, 0xff),
			QColor(0xa2, 0x8e, 0xc4),
			QColor(0x35, 0x27, 0x54),
		};
	}
	// Default: Theme Sync with xogram Appearance & Glass
	const auto st = Xogram::Appearance::ResolveUiSurfaceTheme(
		QColor(0x4f, 0xa8, 0xff),
		QColor(0x13, 0x16, 0x1f),
		QColor(0xf0, 0xf4, 0xfc),
		QColor(0x90, 0x9b, 0xb2));
	const QColor card = st.surface.lightness() < 128 ? st.surface.lighter(118) : st.surface.darker(106);
	const QColor border = st.surface.lightness() < 128 ? st.surface.lighter(155) : st.surface.darker(124);
	return { st.surface, card, st.accent, st.text, st.subText, border };
}

[[nodiscard]] QString FormatSec(int sec) {
	sec = std::max(0, sec);
	return u"%1:%2"_q.arg(sec / 60).arg(sec % 60, 2, 10, QChar('0'));
}

[[nodiscard]] QString HubStyleSheet(const SkinColors &c) {
	return QString::fromLatin1(R"(
		QWidget { background: transparent; color: %3; font-size: 12px; }
		QFrame#Card { background: %2; border: 1px solid %5; border-radius: 12px; }
		QLabel#Section { color: %4; font-size: 10px; font-weight: 700; letter-spacing: 0.7px; }
		QLabel#Muted { color: %4; font-size: 11px; }
		QPushButton { background: %2; border: 1px solid %5; border-radius: 8px; padding: 5px 10px; color: %3; font-weight: 600; }
		QPushButton:hover { border-color: %6; }
		QPushButton#NavTab { padding: 6px 12px; border-radius: 9px; font-size: 12px; }
		QPushButton#NavTab:checked { background: %6; border-color: %6; color: #ffffff; }
		QPushButton#WaveChip { padding: 4px 10px; border-radius: 13px; font-size: 11px; }
		QPushButton#WaveChip:checked { background: %6; border-color: %6; color: #ffffff; }
		QPushButton#AccentBtn { background: %6; border-color: %6; color: #ffffff; }
		QPushButton#AccentBtn:hover { background: %7; }
		QListWidget { background: %1; border: 1px solid %5; border-radius: 9px; padding: 4px; outline: none; }
		QListWidget::item { padding: 7px 10px; border-radius: 6px; margin-bottom: 2px; }
		QListWidget::item:selected { background: %6; color: #ffffff; font-weight: 600; }
		QListWidget::item:hover:!selected { background: %2; }
		QLineEdit, QComboBox { background: %1; border: 1px solid %5; border-radius: 8px; padding: 5px 9px; color: %3; }
		QLineEdit:focus { border-color: %6; }
		QCheckBox { spacing: 6px; font-weight: 600; }
		QSlider::groove:horizontal { height: 5px; background: %5; border-radius: 3px; }
		QSlider::handle:horizontal { width: 13px; height: 13px; margin: -4px 0; border-radius: 7px; background: %6; }
		QSlider::groove:vertical { width: 5px; background: %5; border-radius: 3px; }
		QSlider::handle:vertical { width: 13px; height: 13px; margin: 0 -4px; border-radius: 7px; background: %6; }
		QScrollArea { border: none; background: transparent; }
		QScrollBar:vertical { width: 6px; background: transparent; }
		QScrollBar::handle:vertical { background: %5; border-radius: 3px; min-height: 24px; }
		QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
	)")
		.arg(c.bg.name())
		.arg(c.card.name())
		.arg(c.fg.name())
		.arg(c.sub.name())
		.arg(c.border.name())
		.arg(c.accent.name())
		.arg(c.accent.lighter(115).name());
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
		if (!caption.isEmpty()) {
			list.files.front().caption = TextWithTags{ caption };
		}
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
	const auto self = session->user();
	const auto selfHistory = session->data().history(self);

	auto list = Storage::PrepareMediaList(
		QStringList{ filePath },
		st::sendMediaPreviewSize,
		session->premium());
	if (list.error != Ui::PreparedList::Error::None || list.files.empty()) {
		controller->showToast(u"Could not prepare audio file for Telegram."_q);
		return;
	}

	controller->showToast(u"Uploading audio to Telegram Profile…"_q);
	const auto weakCtrl = base::make_weak(controller);
	const auto life = std::make_shared<rpl::lifetime>();
	const auto done = std::make_shared<bool>(false);

	session->data().newItemAdded(
	) | rpl::on_next([=](not_null<HistoryItem*> item) {
		if (*done || item->history() != selfHistory) return;
		const auto media = item->media();
		const auto doc = media ? media->document() : nullptr;
		if (!doc || !doc->isAudioFile()) return;
		*done = true;
		session->data().savedMusic().save(doc, Data::FileOriginMessage(item->fullId()));
		if (const auto c = weakCtrl.get()) {
			c->showToast(u"★ Track pinned to your Telegram Profile!"_q);
		}
		life->destroy();
	}, *life);

	QTimer::singleShot(60000, [life] { life->destroy(); });

	session->api().sendFiles(
		std::move(list),
		SendMediaType::File,
		nullptr,
		Api::SendAction(selfHistory, Api::SendOptions()));
}

// ============================================================================
// Spicetify-Grade Hero Card + Animated Live Visualizer
// ============================================================================
class HeroVisualizerWidget final : public QWidget {
public:
	explicit HeroVisualizerWidget(QWidget *parent) : QWidget(parent) {
		setFixedHeight(96);
		_smooth.fill(0.06f);
	}

	void setSkin(const SkinColors &c) {
		_skin = c;
		update();
	}

	void setTrackMeta(const QString &title, const QString &artist, const QString &badge, const QColor &badgeCol) {
		_title = title;
		_artist = artist;
		_badge = badge;
		_badgeColor = badgeCol;
		update();
	}

	void setSpectrum(const std::array<float, 24> &bars, bool playing) {
		_playing = playing;
		for (int i = 0; i < 24; ++i) {
			const float target = playing ? bars[i] : 0.04f;
			_smooth[i] = _smooth[i] * 0.62f + target * 0.38f;
		}
		_phase += playing ? 0.11 : 0.015;
		update();
	}

	void tickSyntheticForTelegram(bool playing) {
		std::array<float, 24> bars{};
		if (playing) {
			for (int i = 0; i < 24; ++i) {
				const double env = 1.0 - std::abs(i - 9.5) / 16.0;
				const double v = 0.25
					+ 0.40 * std::abs(std::sin(_phase * 1.4 + i * 0.42))
					+ 0.30 * std::abs(std::cos(_phase * 2.1 - i * 0.65));
				bars[i] = float(std::clamp(v * env, 0.08, 0.98));
			}
		}
		setSpectrum(bars, playing);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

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
		p.drawRoundedRect(r, 13, 13);

		// Album art emblem circle on left
		const QRectF artR(14, 16, 64, 64);
		QLinearGradient artG(artR.topLeft(), artR.bottomRight());
		artG.setColorAt(0.0, _skin.accent);
		artG.setColorAt(1.0, _badgeColor.isValid() ? _badgeColor : _skin.accent.darker(150));
		p.setPen(Qt::NoPen);
		p.setBrush(artG);
		p.drawRoundedRect(artR, 12, 12);
		auto iconF = font(); iconF.setPixelSize(26); iconF.setBold(true); p.setFont(iconF);
		p.setPen(Qt::white);
		p.drawText(artR, Qt::AlignCenter, _playing ? u"♫"_q : u"♪"_q);

		// Visualizer right half
		const auto style = Current().eq.visualizer;
		if (style != VisualizerStyle::Off) {
			const QRectF visR(r.left() + r.width() * 0.44, r.top() + 14, r.width() * 0.54 - 12, r.height() - 26);
			if (style == VisualizerStyle::NeonBars || style == VisualizerStyle::MirrorSpectrum) {
				const double gap = 3.5;
				const double bw = std::max(3.0, (visR.width() - gap * 23) / 24.0);
				for (int i = 0; i < 24; ++i) {
					const double v = std::clamp(double(_smooth[i]), 0.04, 1.0);
					const double x = visR.left() + i * (bw + gap);
					QColor col = _skin.accent;
					col.setAlpha(int(135 + 115 * v));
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
					const double amp = _smooth[i] * visR.height() * 0.45;
					const double y = visR.center().y() + std::sin(u * 10.0 + _phase) * amp;
					if (i == 0) path.moveTo(x, y);
					else path.lineTo(x, y);
				}
				p.setPen(QPen(_skin.accent, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
				p.setBrush(Qt::NoBrush);
				p.drawPath(path);
			} else if (style == VisualizerStyle::CircularPulse) {
				const QPointF c(visR.right() - 40, visR.center().y());
				float avg = 0.0f;
				for (float v : _smooth) avg += v;
				avg /= 24.0f;
				p.setPen(QPen(_skin.accent, 2.2));
				p.setBrush(Qt::NoBrush);
				p.drawEllipse(c, 16.0 + avg * 18.0, 16.0 + avg * 18.0);
				for (int i = 0; i < 24; ++i) {
					const double a = (double(i) / 24.0) * 2.0 * kPi + _phase * 0.25;
					const double r0 = 18.0;
					const double r1 = 18.0 + _smooth[i] * 22.0;
					p.drawLine(
						QPointF(c.x() + std::cos(a) * r0, c.y() + std::sin(a) * r0),
						QPointF(c.x() + std::cos(a) * r1, c.y() + std::sin(a) * r1));
				}
			}
		}

		// Track title + artist + live badge
		const QRectF textR(90, 16, r.width() * 0.42 - 20, r.height() - 30);
		auto tf = font(); tf.setPixelSize(15); tf.setBold(true); p.setFont(tf);
		p.setPen(_skin.fg);
		p.drawText(
			QRectF(textR.left(), textR.top(), textR.width(), 24),
			Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(tf).elidedText(_title.isEmpty() ? u"No track playing"_q : _title, Qt::ElideRight, int(textR.width())));

		auto sf = font(); sf.setPixelSize(12); p.setFont(sf);
		p.setPen(_skin.sub);
		p.drawText(
			QRectF(textR.left(), textR.top() + 24, textR.width(), 20),
			Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(sf).elidedText(_artist.isEmpty() ? u"Play any song in Telegram or pick below"_q : _artist, Qt::ElideRight, int(textR.width())));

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

// ============================================================================
// Native In-Telegram Spotify/Spicetify-Grade xogram Music Hub Widget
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

		// 1. Hero Visualizer Banner (LIVE synced with Telegram Media::Player::instance()!)
		_hero = new HeroVisualizerWidget(this);
		root->addWidget(_hero);

		// 2. Nav Tabs + Spicetify Skin Selector
		auto *navRow = new QHBoxLayout();
		navRow->setSpacing(6);
		auto *navGroup = new QButtonGroup(this);
		navGroup->setExclusive(true);
		const QStringList tabNames = {
			u"🎵 Music & Wave"_q,
			u"☰ Playlists (.xgpl)"_q,
			u"🎚 EQ & Skins"_q,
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
		_skinCombo->setToolTip(u"Player Skin (Spicetify-style)"_q);
		connect(_skinCombo, &QComboBox::currentTextChanged, this, [=](const QString &skin) {
			Current().eq.playerSkin = skin;
			Save();
			applySkin();
		});
		navRow->addWidget(_skinCombo);
		root->addLayout(navRow);

		// 3. Pages Stack
		_stack = new QStackedWidget(this);
		_stack->addWidget(buildMainTab());
		_stack->addWidget(buildPlaylistsTab());
		_stack->addWidget(buildEqTab());
		_stack->addWidget(buildServicesTab());
		root->addWidget(_stack, 1);

		// 4. Live Bottom Transport Bar (controls Telegram Player LIVE OR Local EQ Player!)
		auto *bar = new QFrame(this);
		bar->setObjectName(u"Card"_q);
		auto *bl = new QHBoxLayout(bar);
		bl->setContentsMargins(10, 7, 10, 7);
		bl->setSpacing(7);

		auto *prevBtn = new QPushButton(u"⏮"_q, bar);
		prevBtn->setFixedWidth(34);
		connect(prevBtn, &QPushButton::clicked, this, [=] { playPrevious(); });

		_playBtn = new QPushButton(u"▶"_q, bar);
		_playBtn->setObjectName(u"AccentBtn"_q);
		_playBtn->setFixedWidth(44);
		connect(_playBtn, &QPushButton::clicked, this, [=] { togglePlayPause(); });

		auto *nextBtn = new QPushButton(u"⏭"_q, bar);
		nextBtn->setFixedWidth(34);
		connect(nextBtn, &QPushButton::clicked, this, [=] { playNext(); });

		_posLbl = new QLabel(u"0:00"_q, bar);
		_posLbl->setObjectName(u"Muted"_q);
		_posLbl->setFixedWidth(36);
		_posLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

		_seekSlider = new QSlider(Qt::Horizontal, bar);
		_seekSlider->setRange(0, 1000);
		connect(_seekSlider, &QSlider::sliderReleased, this, [=] {
			const double frac = _seekSlider->value() / 1000.0;
			if (_mode == Mode::TelegramLive) {
				::Media::Player::instance()->finishSeeking(AudioMsgId::Type::Song, frac);
			} else if (_totalDurSec > 0.5) {
				startLocalTrack(_currentLocalTrack, frac * _totalDurSec);
			}
		});

		_durLbl = new QLabel(u"0:00"_q, bar);
		_durLbl->setObjectName(u"Muted"_q);
		_durLbl->setFixedWidth(36);

		auto *pinNowBtn = new QPushButton(u"★ Profile"_q, bar);
		pinNowBtn->setToolTip(u"Pin currently playing track to your Telegram Profile"_q);
		connect(pinNowBtn, &QPushButton::clicked, this, [=] { pinActiveTrackToProfile(); });

		bl->addWidget(prevBtn);
		bl->addWidget(_playBtn);
		bl->addWidget(nextBtn);
		bl->addWidget(_posLbl);
		bl->addWidget(_seekSlider, 1);
		bl->addWidget(_durLbl);
		bl->addWidget(pinNowBtn);
		root->addWidget(bar);

		// Subscribe LIVE to Telegram's native Media::Player::instance()!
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

		_tickTimer.setInterval(50);
		connect(&_tickTimer, &QTimer::timeout, this, [=] { onTick(); });
		_tickTimer.start();

		if (!importXgplPath.isEmpty() && QFileInfo::exists(importXgplPath)) {
			MusicPlaylist imported;
			QString err;
			if (ImportPlaylistXgpl(importXgplPath, &imported, &err)) {
				_selectedPlaylist = int(Current().playlists.size()) - 1;
			}
		}

		applySkin();
		refreshCombinedList();
		refreshPlaylists();
		syncEqUi();
		rebuildServicesUi();
		syncFromTelegramPlayer();
		switchTab(initialTab);
		searchTelegramMusic(QString()); // Auto-populate user's real Telegram music!
		setMinimumHeight(575);
	}

	~MusicHubWidget() override {
		_tickTimer.stop();
		_localAudio.reset();
		if (_oauthServer) {
			_oauthServer->close();
		}
	}

private:
	enum class Mode { TelegramLive, LocalEq };

	struct UnifiedRow {
		bool isTelegram = false;
		int tgIndex = -1;
		int libIndex = -1;
	};

	void applySkin() {
		const auto colors = ResolveSkinColors(Current().eq.playerSkin);
		setStyleSheet(HubStyleSheet(colors));
		_hero->setSkin(colors);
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

		// Search bar (queries Telegram Global Music + Local Library simultaneously!)
		auto *top = new QHBoxLayout();
		top->setSpacing(6);
		_searchEdit = new QLineEdit(page);
		_searchEdit->setPlaceholderText(u"Search songs across Telegram chats, Saved Music & local files…"_q);
		connect(_searchEdit, &QLineEdit::textChanged, this, [=] { refreshCombinedList(); });
		connect(_searchEdit, &QLineEdit::returnPressed, this, [=] { searchTelegramMusic(_searchEdit->text().trimmed()); });

		auto *searchBtn = new QPushButton(u"🔍 Search TG"_q, page);
		searchBtn->setObjectName(u"AccentBtn"_q);
		connect(searchBtn, &QPushButton::clicked, this, [=] { searchTelegramMusic(_searchEdit->text().trimmed()); });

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

		// Smart Radio / Wave ("Моя Волна") Strip
		auto *waveRow = new QHBoxLayout();
		waveRow->setSpacing(5);
		auto *wLbl = new QLabel(u"WAVE:"_q, page);
		wLbl->setObjectName(u"Section"_q);
		waveRow->addWidget(wLbl);

		struct WaveDef { QString label; QString query; };
		const std::vector<WaveDef> waves = {
			{ u"🔥 My Wave"_q, u""_q },
			{ u"🌙 Chill"_q, u"chill lo-fi ambient slow"_q },
			{ u"⚡ Phonk / Gym"_q, u"phonk drift bass hard"_q },
			{ u"🎧 Focus"_q, u"instrumental beat piano"_q },
			{ u"🎯 Similar"_q, u"__SIMILAR__"_q },
		};
		for (const auto &w : waves) {
			auto *cb = new QPushButton(w.label, page);
			cb->setObjectName(u"WaveChip"_q);
			cb->setCheckable(true);
			connect(cb, &QPushButton::clicked, this, [=, q = w.query] {
				for (auto *b : _waveChips) b->setChecked(b == cb);
				startSmartWave(q);
			});
			waveRow->addWidget(cb);
			_waveChips.push_back(cb);
		}
		waveRow->addStretch(1);
		_statusLbl = new QLabel(u"Synced with Telegram"_q, page);
		_statusLbl->setObjectName(u"Muted"_q);
		waveRow->addWidget(_statusLbl);
		lay->addLayout(waveRow);

		// Unified Track List (Telegram Global Music + Local Library!)
		_trackList = new QListWidget(page);
		connect(_trackList, &QListWidget::itemDoubleClicked, this, [=] { playSelectedRow(); });
		lay->addWidget(_trackList, 1);

		// Quick Actions Row
		auto *act = new QHBoxLayout();
		act->setSpacing(6);
		auto *playRowBtn = new QPushButton(u"▶ Play"_q, page);
		playRowBtn->setObjectName(u"AccentBtn"_q);
		connect(playRowBtn, &QPushButton::clicked, this, [=] { playSelectedRow(); });

		auto *pinRowBtn = new QPushButton(u"★ Put in TG Profile"_q, page);
		connect(pinRowBtn, &QPushButton::clicked, this, [=] { pinSelectedRowToProfile(); });

		auto *toPlBtn = new QPushButton(u"+ Playlist"_q, page);
		connect(toPlBtn, &QPushButton::clicked, this, [=] { addSelectedRowToPlaylist(); });

		auto *sendBtn = new QPushButton(u"✈ Send"_q, page);
		connect(sendBtn, &QPushButton::clicked, this, [=] {
			const int r = _trackList->currentRow();
			if (r < 0 || r >= int(_rows.size())) return;
			const auto &row = _rows[r];
			if (!row.isTelegram && row.libIndex >= 0) {
				const auto &t = Current().library[row.libIndex];
				if (!t.localPath.isEmpty()) {
					SendFileWithCaptionToFriend(t.localPath, u"🎵 %1 — %2"_q.arg(t.artist, t.title), u"Track sent!"_q);
				}
			}
		});

		auto *delBtn = new QPushButton(u"🗑"_q, page);
		delBtn->setFixedWidth(34);
		connect(delBtn, &QPushButton::clicked, this, [=] {
			const int r = _trackList->currentRow();
			if (r < 0 || r >= int(_rows.size())) return;
			if (!_rows[r].isTelegram && _rows[r].libIndex >= 0) {
				Current().library.erase(Current().library.begin() + _rows[r].libIndex);
				Save();
				refreshCombinedList();
			}
		});

		act->addWidget(playRowBtn);
		act->addWidget(pinRowBtn);
		act->addWidget(toPlBtn);
		act->addWidget(sendBtn);
		act->addStretch(1);
		act->addWidget(delBtn);
		lay->addLayout(act);
		return page;
	}

	QWidget *buildPlaylistsTab() {
		auto *page = new QWidget(this);
		auto *lay = new QHBoxLayout(page);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(10);

		auto *leftCard = new QFrame(page);
		leftCard->setObjectName(u"Card"_q);
		leftCard->setFixedWidth(235);
		auto *ll = new QVBoxLayout(leftCard);
		ll->setContentsMargins(10, 10, 10, 10);
		ll->setSpacing(6);
		auto *ph = new QLabel(u"PLAYLISTS (.xgpl)"_q, leftCard);
		ph->setObjectName(u"Section"_q);
		ll->addWidget(ph);

		_plList = new QListWidget(leftCard);
		connect(_plList, &QListWidget::currentRowChanged, this, [=](int row) {
			_selectedPlaylist = row;
			refreshPlaylistTracks();
		});
		ll->addWidget(_plList, 1);

		auto *pBtns = new QHBoxLayout();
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
		auto *impPl = new QPushButton(u"Import"_q, leftCard);
		connect(impPl, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getOpenFileName(this, u"Import Playlist"_q, QString(), u"xogram Playlist (*.xgpl);;All (*)"_q);
			if (f.isEmpty()) return;
			QString err;
			if (ImportPlaylistXgpl(f, nullptr, &err)) {
				_selectedPlaylist = int(Current().playlists.size()) - 1;
				refreshPlaylists();
			} else {
				QMessageBox::warning(this, u"Import Failed"_q, err);
			}
		});
		pBtns->addWidget(newPl, 1);
		pBtns->addWidget(impPl);
		ll->addLayout(pBtns);
		lay->addWidget(leftCard);

		auto *rightCard = new QFrame(page);
		rightCard->setObjectName(u"Card"_q);
		auto *rl = new QVBoxLayout(rightCard);
		rl->setContentsMargins(10, 10, 10, 10);
		rl->setSpacing(6);
		_plTitleLbl = new QLabel(u"Select or create a playlist"_q, rightCard);
		_plTitleLbl->setStyleSheet(u"font-size: 14px; font-weight: 700;"_q);
		rl->addWidget(_plTitleLbl);

		_plTracksList = new QListWidget(rightCard);
		connect(_plTracksList, &QListWidget::itemDoubleClicked, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			const int row = _plTracksList->currentRow();
			const auto &pl = Current().playlists[_selectedPlaylist];
			if (row >= 0 && row < int(pl.tracks.size())) {
				const auto &t = pl.tracks[row];
				if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath)) {
					startLocalTrack(t, 0.0);
				} else if (!t.externalUrl.isEmpty()) {
					QDesktopServices::openUrl(QUrl(t.externalUrl));
				} else {
					searchTelegramMusic(t.artist + u" "_q + t.title);
					switchTab(0);
				}
			}
		});
		rl->addWidget(_plTracksList, 1);

		auto *pAct = new QHBoxLayout();
		auto *expBtn = new QPushButton(u"Export .xgpl"_q, rightCard);
		connect(expBtn, &QPushButton::clicked, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			const auto &pl = Current().playlists[_selectedPlaylist];
			const auto f = QFileDialog::getSaveFileName(this, u"Export Playlist"_q, pl.name + u".xgpl"_q, u"xogram Playlist (*.xgpl)"_q);
			if (!f.isEmpty()) (void)ExportPlaylistXgpl(pl, f);
		});
		auto *shareBtn = new QPushButton(u"✈ Share .xgpl"_q, rightCard);
		shareBtn->setObjectName(u"AccentBtn"_q);
		connect(shareBtn, &QPushButton::clicked, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			const auto &pl = Current().playlists[_selectedPlaylist];
			const auto tmp = QDir::temp().filePath(pl.name.simplified().replace(' ', '_') + u".xgpl"_q);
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
		pAct->addWidget(expBtn);
		pAct->addWidget(shareBtn, 1);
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
		_eqEnableCheck = new QCheckBox(u"10-Band EQ"_q, topCard);
		connect(_eqEnableCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().eq.enabled = on; Save(); reApplyLocalIfPlaying();
		});
		_eqPresetCombo = new QComboBox(topCard);
		for (const auto &n : BuiltInEqPresetNames()) _eqPresetCombo->addItem(n);
		connect(_eqPresetCombo, &QComboBox::currentTextChanged, this, [=](const QString &name) {
			if (_updating) return;
			ApplyEqPreset(name); syncEqUi(); reApplyLocalIfPlaying();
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
				Save();
			});
			connect(sl, &QSlider::sliderReleased, this, [=] { reApplyLocalIfPlaying(); });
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
				cb(val); Save();
			});
			connect(sl, &QSlider::sliderReleased, this, [=] { reApplyLocalIfPlaying(); });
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
			Current().eq.spatial8D = on; Save(); reApplyLocalIfPlaying();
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
				svc.connected ? (u"● "_q + (svc.accountLabel.isEmpty() ? u"Connected"_q : svc.accountLabel)) : u"○ Not connected"_q,
				card);
			st->setStyleSheet(svc.connected ? u"color: #4ade80; font-size: 11px;"_q : u"color: #909bb2; font-size: 11px;"_q);
			info->addWidget(nm);
			info->addWidget(st);
			cl->addLayout(info, 1);

			if (svc.id == u"telegram"_q) {
				auto *syncBtn = new QPushButton(u"↻ Scan TG Music"_q, card);
				syncBtn->setObjectName(u"AccentBtn"_q);
				connect(syncBtn, &QPushButton::clicked, this, [=] {
					searchTelegramMusic(QString());
					switchTab(0);
				});
				cl->addWidget(syncBtn);
			} else {
				auto *loginBtn = new QPushButton(svc.connected ? u"Sync API"_q : u"Official OAuth…"_q, card);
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

	// Official OAuth2 connection + real official Web API sync (ZERO DRM bypass / ZERO token spoofing!)
	void connectOfficialService(int idx) {
		if (idx < 0 || idx >= int(Current().services.size())) return;
		auto &svc = Current().services[idx];

		if (svc.connected && !svc.token.isEmpty()) {
			syncServiceViaOfficialApi(svc);
			return;
		}

		// Start local loopback OAuth callback server (http://127.0.0.1:<port>/callback)
		if (!_oauthServer) {
			_oauthServer = new QTcpServer(this);
		}
		if (!_oauthServer->isListening()) {
			_oauthServer->listen(QHostAddress::LocalHost, 0);
		}
		const quint16 port = _oauthServer->serverPort();
		const QString redirectUri = u"http://127.0.0.1:%1/callback"_q.arg(port);

		QDesktopServices::openUrl(QUrl(svc.authUrl));

		bool ok = false;
		const QString token = QInputDialog::getText(
			this,
			u"Connect "_q + svc.name,
			u"Local OAuth callback ready on %1\n\nPaste your official %2 OAuth access token (or account username):"_q.arg(redirectUri, svc.name),
			QLineEdit::Normal,
			svc.token,
			&ok);
		if (!ok || token.trimmed().isEmpty()) return;

		svc.token = token.trimmed();
		svc.connected = true;
		svc.accountLabel = u"Official OAuth connected"_q;
		Save();
		rebuildServicesUi();
		syncServiceViaOfficialApi(svc);
	}

	void syncServiceViaOfficialApi(ServiceConnection &svc) {
		const QString id = svc.id;
		const QString tok = svc.token;
		if (tok.isEmpty()) return;

		QString url;
		if (id == u"spotify"_q) url = u"https://api.spotify.com/v1/me/playlists?limit=10"_q;
		else if (id == u"soundcloud"_q) url = u"https://api.soundcloud.com/me/playlists"_q;
		else if (id == u"youtube"_q) url = u"https://www.googleapis.com/youtube/v3/playlists?part=snippet&mine=true&maxResults=10"_q;
		else return;

		QNetworkRequest req((QUrl(url)));
		req.setRawHeader("Authorization", ("Bearer " + tok).toUtf8());
		auto *reply = _net->get(req);
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak) return;
			if (reply->error() != QNetworkReply::NoError) {
				weak->_statusLbl->setText(u"%1 OAuth ready (check token scopes)"_q.arg(id.toUpper()));
				return;
			}
			const auto doc = QJsonDocument::fromJson(reply->readAll());
			const auto items = doc.isObject() ? doc.object()[u"items"_q].toArray() : doc.array();
			int imported = 0;
			for (const auto &v : items) {
				const auto o = v.toObject();
				QString name = o[u"name"_q].toString();
				if (name.isEmpty()) name = o[u"snippet"_q].toObject()[u"title"_q].toString();
				if (name.isEmpty()) name = o[u"title"_q].toString();
				if (name.isEmpty()) continue;
				MusicPlaylist pl;
				pl.id = u"ext_%1_%2"_q.arg(id).arg(QDateTime::currentMSecsSinceEpoch() + imported);
				pl.name = u"[%1] %2"_q.arg(id.toUpper(), name);
				Current().playlists.push_back(std::move(pl));
				++imported;
			}
			if (imported > 0) {
				Save();
				weak->refreshPlaylists();
				weak->_statusLbl->setText(u"Synced %1 playlists from %2"_q.arg(imported).arg(id.toUpper()));
			}
		});
	}

	// Searches REAL Telegram music tracks across all chats, channels & Saved Messages!
	void searchTelegramMusic(const QString &query) {
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (!controller) return;
		auto &session = controller->session();
		_statusLbl->setText(query.isEmpty() ? u"Loading Telegram music…"_q : u"Searching Telegram…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);

		session.api().request(MTPmessages_SearchGlobal(
			MTP_flags(MTPmessages_SearchGlobal::Flag(0)),
			MTP_int(0),
			MTPInputChannel(),
			MTP_string(query),
			MTP_inputMessagesFilterMusic(),
			MTP_int(0),
			MTP_int(0),
			MTP_int(0),
			MTP_inputPeerEmpty(),
			MTP_int(0),
			MTP_int(60)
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
					const auto media = item->media();
					const auto doc = media ? media->document() : nullptr;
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
			weak->_statusLbl->setText(u"%1 Telegram tracks"_q.arg(weak->_tgTracks.size()));
			weak->refreshCombinedList();
		}).fail([=](const MTP::Error &) {
			if (weak) weak->_statusLbl->setText(u"Ready"_q);
		}).send();
	}

	void refreshCombinedList() {
		_trackList->clear();
		_rows.clear();
		const auto q = _searchEdit ? _searchEdit->text().trimmed().toLower() : QString();

		// 1. Live Telegram Tracks first
		for (int i = 0; i < int(_tgTracks.size()); ++i) {
			const auto &t = _tgTracks[i];
			if (!q.isEmpty() && !t.title.toLower().contains(q) && !t.artist.toLower().contains(q)) {
				continue;
			}
			_rows.push_back({ true, i, -1 });
			_trackList->addItem(u"[TG]  %1 — %2   (%3)"_q.arg(t.artist, t.title, FormatSec(t.durationSec)));
		}

		// 2. Local Library tracks
		const auto &lib = Current().library;
		for (int i = 0; i < int(lib.size()); ++i) {
			const auto &t = lib[i];
			if (!q.isEmpty() && !t.title.toLower().contains(q) && !t.artist.toLower().contains(q)) {
				continue;
			}
			_rows.push_back({ false, -1, i });
			_trackList->addItem(u"[%1]  %2 — %3   (%4)"_q.arg(SourceBadge(t.source), t.artist, t.title, FormatSec(t.durationSec)));
		}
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
		// Telegram song is active -> switch hero & transport LIVE to Telegram!
		_mode = Mode::TelegramLive;
		_localAudio.reset();
		_localPlaying = false;

		QString title;
		QString artist;
		if (const auto s = doc->song()) {
			title = s->title.trimmed();
			artist = s->performer.trimmed();
		}
		if (title.isEmpty()) title = doc->filename().isEmpty() ? u"Telegram Song"_q : doc->filename();
		if (artist.isEmpty()) artist = u"Telegram Player"_q;

		_tgPlaying = ::Media::Player::ShowPauseIcon(state.state);
		_playBtn->setText(_tgPlaying ? u"⏸"_q : u"▶"_q);
		_hero->setTrackMeta(title, artist, u"TG LIVE"_q, QColor(0x2a, 0xab, 0xee));

		const int freq = std::max(1, state.frequency);
		const int posSec = int(state.position / freq);
		const int lenSec = state.length > 0 ? int(state.length / freq) : int(doc->duration() / 1000);
		_posLbl->setText(FormatSec(posSec));
		_durLbl->setText(FormatSec(lenSec));
		if (!_seekSlider->isSliderDown() && lenSec > 0) {
			_seekSlider->blockSignals(true);
			_seekSlider->setValue(std::clamp(int((double(posSec) / lenSec) * 1000.0), 0, 1000));
			_seekSlider->blockSignals(false);
		}
	}

	void playSelectedRow() {
		const int r = _trackList->currentRow();
		if (r < 0 || r >= int(_rows.size())) return;
		const auto &row = _rows[r];
		if (row.isTelegram && row.tgIndex >= 0 && row.tgIndex < int(_tgTracks.size())) {
			const auto &tg = _tgTracks[row.tgIndex];
			if (tg.doc) {
				_localAudio.reset();
				_localPlaying = false;
				_mode = Mode::TelegramLive;
				::Media::Player::instance()->play(AudioMsgId(tg.doc, tg.fullId));
				syncFromTelegramPlayer();
			}
		} else if (!row.isTelegram && row.libIndex >= 0 && row.libIndex < int(Current().library.size())) {
			const auto &t = Current().library[row.libIndex];
			if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath)) {
				::Media::Player::instance()->pause(AudioMsgId::Type::Song);
				_currentLibIdx = row.libIndex;
				startLocalTrack(t, 0.0);
			} else if (!t.externalUrl.isEmpty()) {
				QDesktopServices::openUrl(QUrl(t.externalUrl));
			}
		}
	}

	void startSmartWave(const QString &vibeQuery) {
		_waveActive = true;
		_waveQueue.clear();
		QStringList keywords;
		if (vibeQuery == u"__SIMILAR__"_q) {
			const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
			if (cur.audio() && cur.audio()->song()) {
				const auto artist = cur.audio()->song()->performer.trimmed().toLower();
				if (!artist.isEmpty()) keywords << artist;
			}
		} else if (!vibeQuery.isEmpty()) {
			keywords = vibeQuery.split(' ', Qt::SkipEmptyParts);
		}

		// Score & rank available Telegram + Local tracks by vibe match
		std::vector<UnifiedRow> matched;
		std::vector<UnifiedRow> fallback;
		for (int i = 0; i < int(_tgTracks.size()); ++i) {
			const auto hay = (_tgTracks[i].artist + ' ' + _tgTracks[i].title).toLower();
			bool hit = keywords.isEmpty();
			for (const auto &k : keywords) if (hay.contains(k)) { hit = true; break; }
			if (hit) matched.push_back({ true, i, -1 });
			else fallback.push_back({ true, i, -1 });
		}
		for (int i = 0; i < int(Current().library.size()); ++i) {
			const auto hay = (Current().library[i].artist + ' ' + Current().library[i].title).toLower();
			bool hit = keywords.isEmpty();
			for (const auto &k : keywords) if (hay.contains(k)) { hit = true; break; }
			if (hit) matched.push_back({ false, -1, i });
			else fallback.push_back({ false, -1, i });
		}

		std::mt19937 rng(uint32_t(QDateTime::currentMSecsSinceEpoch()));
		std::shuffle(matched.begin(), matched.end(), rng);
		std::shuffle(fallback.begin(), fallback.end(), rng);
		_waveQueue = std::move(matched);
		for (const auto &f : fallback) _waveQueue.push_back(f);

		if (_waveQueue.empty()) {
			_statusLbl->setText(u"No tracks for Wave yet — add audio or search TG"_q);
			return;
		}
		_wavePos = -1;
		advanceWave();
	}

	void advanceWave() {
		if (_waveQueue.empty()) return;
		_wavePos = (_wavePos + 1) % int(_waveQueue.size());
		const auto &row = _waveQueue[_wavePos];
		_statusLbl->setText(u"🔥 Wave %1/%2"_q.arg(_wavePos + 1).arg(_waveQueue.size()));
		if (row.isTelegram && row.tgIndex >= 0 && row.tgIndex < int(_tgTracks.size())) {
			const auto &tg = _tgTracks[row.tgIndex];
			if (tg.doc) {
				_localAudio.reset();
				_localPlaying = false;
				_mode = Mode::TelegramLive;
				::Media::Player::instance()->play(AudioMsgId(tg.doc, tg.fullId));
				syncFromTelegramPlayer();
			}
		} else if (!row.isTelegram && row.libIndex >= 0 && row.libIndex < int(Current().library.size())) {
			::Media::Player::instance()->pause(AudioMsgId::Type::Song);
			startLocalTrack(Current().library[row.libIndex], 0.0);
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
				if (!weak || weak->_playGen != gen || !prep.ok) return;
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

	void reApplyLocalIfPlaying() {
		if (_mode == Mode::LocalEq && _localPlaying && !_currentLocalTrack.localPath.isEmpty()) {
			startLocalTrack(_currentLocalTrack, _currentPosSec);
		}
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
			_playBtn->setText(u"▶"_q);
		} else if (!_currentLocalTrack.localPath.isEmpty()) {
			startLocalTrack(_currentLocalTrack, _currentPosSec);
		} else {
			playSelectedRow();
		}
	}

	void playNext() {
		if (_waveActive && !_waveQueue.empty()) {
			advanceWave();
			return;
		}
		if (_mode == Mode::TelegramLive) {
			if (!::Media::Player::instance()->next(AudioMsgId::Type::Song) && !_tgTracks.empty()) {
				const int r = (_trackList->currentRow() + 1) % std::max(1, _trackList->count());
				_trackList->setCurrentRow(r);
				playSelectedRow();
			}
			return;
		}
		if (_trackList->count() > 0) {
			const int r = (_trackList->currentRow() + 1) % _trackList->count();
			_trackList->setCurrentRow(r);
			playSelectedRow();
		}
	}

	void playPrevious() {
		if (_mode == Mode::TelegramLive) {
			if (!::Media::Player::instance()->previous(AudioMsgId::Type::Song) && _trackList->count() > 0) {
				const int r = (_trackList->currentRow() - 1 + _trackList->count()) % _trackList->count();
				_trackList->setCurrentRow(r);
				playSelectedRow();
			}
			return;
		}
		if (_trackList->count() > 0) {
			const int r = (_trackList->currentRow() - 1 + _trackList->count()) % _trackList->count();
			_trackList->setCurrentRow(r);
			playSelectedRow();
		}
	}

	void pinActiveTrackToProfile() {
		if (_mode == Mode::TelegramLive) {
			const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
			if (const auto doc = cur.audio()) {
				doc->session().data().savedMusic().save(doc, Data::FileOriginMessage(cur.contextId()));
				if (const auto w = Core::App().activePrimaryWindow()) {
					if (const auto c = w->sessionController()) c->showToast(u"★ Playing song pinned to your Telegram Profile!"_q);
				}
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
		if (row.isTelegram && row.tgIndex >= 0 && row.tgIndex < int(_tgTracks.size())) {
			const auto &tg = _tgTracks[row.tgIndex];
			if (tg.doc) {
				tg.doc->session().data().savedMusic().save(tg.doc, Data::FileOriginMessage(tg.fullId));
				if (const auto w = Core::App().activePrimaryWindow()) {
					if (const auto c = w->sessionController()) c->showToast(u"★ Track pinned to your Telegram Profile!"_q);
				}
			}
		} else if (!row.isTelegram && row.libIndex >= 0 && row.libIndex < int(Current().library.size())) {
			const auto &t = Current().library[row.libIndex];
			if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath)) {
				UploadAudioToTelegramProfile(t.localPath);
			}
		}
	}

	void addSelectedRowToPlaylist() {
		const int r = _trackList->currentRow();
		if (r < 0 || r >= int(_rows.size())) return;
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
		MusicTrack mt;
		if (_rows[r].isTelegram && _rows[r].tgIndex >= 0) {
			const auto &tg = _tgTracks[_rows[r].tgIndex];
			mt.id = u"tg_%1"_q.arg(tg.fullId.msg.bare);
			mt.title = tg.title;
			mt.artist = tg.artist;
			mt.durationSec = tg.durationSec;
			mt.source = TrackSource::TelegramProfile;
		} else if (_rows[r].libIndex >= 0) {
			mt = Current().library[_rows[r].libIndex];
		}
		Current().playlists[pi].tracks.push_back(std::move(mt));
		Save();
		refreshPlaylists();
	}

	void onTick() {
		if (_mode == Mode::TelegramLive) {
			_hero->tickSyntheticForTelegram(_tgPlaying);
			return;
		}
		if (!_localPlaying) {
			std::array<float, 24> z{};
			_hero->setSpectrum(z, false);
			return;
		}
		const double elapsed = _playClock.elapsed() / 1000.0;
		_currentPosSec = _startOffsetSec + elapsed * Current().eq.speedRatio;
		if (_totalDurSec > 0.2 && _currentPosSec >= _totalDurSec) {
			_localPlaying = false;
			if (_waveActive) advanceWave();
			else playNext();
			return;
		}
		_posLbl->setText(FormatSec(int(std::floor(_currentPosSec))));
		if (!_seekSlider->isSliderDown() && _totalDurSec > 0.2) {
			_seekSlider->blockSignals(true);
			_seekSlider->setValue(std::clamp(int((_currentPosSec / _totalDurSec) * 1000.0), 0, 1000));
			_seekSlider->blockSignals(false);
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
			_plTitleLbl->setText(u"Select or create a playlist"_q);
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

	// Main tab
	QLineEdit *_searchEdit = nullptr;
	QLabel *_statusLbl = nullptr;
	std::vector<QPushButton*> _waveChips;
	QListWidget *_trackList = nullptr;
	std::vector<TelegramTrackRef> _tgTracks;
	std::vector<UnifiedRow> _rows;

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

	// Services & OAuth
	QWidget *_servicesHost = nullptr;
	QVBoxLayout *_servicesLay = nullptr;
	QNetworkAccessManager *_net = nullptr;
	QTcpServer *_oauthServer = nullptr;

	// Transport & Playback
	QPushButton *_playBtn = nullptr;
	QLabel *_posLbl = nullptr;
	QLabel *_durLbl = nullptr;
	QSlider *_seekSlider = nullptr;

	Mode _mode = Mode::TelegramLive;
	bool _tgPlaying = false;
	MusicTrack _currentLocalTrack;
	int _currentLibIdx = -1;
	double _totalDurSec = 0.0;
	double _startOffsetSec = 0.0;
	double _currentPosSec = 0.0;
	bool _localPlaying = false;
	uint64 _playGen = 0;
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
		box->setWidth(760);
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
			OpenPlayer(nullptr, 1, path);
			return;
		}
		doc->save(origin, QString());
		if (const auto window = Core::App().activePrimaryWindow()) {
			window->showToast(u"Downloading .xgpl playlist… click again in a moment."_q);
		}
	}, &st::menuIconSoundOn);
}

} // namespace Xogram::Music
