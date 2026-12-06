// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/music/music_window.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "core/application.h"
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
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/layers/show.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_controller.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"
#include "xogram/appearance/appearance_settings.h"
#include "xogram/music/music_engine.h"
#include "styles/style_boxes.h"
#include "styles/style_menu_icons.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QScreen>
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
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <cmath>
#include <random>

namespace Xogram::Music {
namespace {

constexpr double kPi = 3.14159265358979323846;

[[nodiscard]] QString FormatSec(int sec) {
	sec = std::max(0, sec);
	return u"%1:%2"_q.arg(sec / 60).arg(sec % 60, 2, 10, QChar('0'));
}

[[nodiscard]] QString PlayerStyleSheet() {
	const auto &cfg = Xogram::Appearance::Current();
	const QColor acc = cfg.palette.enabled ? cfg.palette.accent : QColor(0x4f, 0xa8, 0xff);
	const QColor bg = cfg.palette.enabled ? cfg.palette.windowBg : QColor(0x13, 0x16, 0x1f);
	const QColor panel = cfg.palette.enabled ? cfg.palette.popupBg : QColor(0x1b, 0x1f, 0x2b);
	const QColor fg = cfg.palette.enabled ? cfg.palette.primaryText : QColor(0xf0, 0xf4, 0xfc);
	const QColor sub = cfg.palette.enabled ? cfg.palette.secondaryText : QColor(0x90, 0x9b, 0xb2);
	const QColor border = cfg.palette.enabled ? cfg.palette.divider : QColor(0x2a, 0x31, 0x44);

	return QString::fromLatin1(R"(
		QWidget { background: %1; color: %3; font-size: 12px; }
		QFrame#Card { background: %2; border: 1px solid %5; border-radius: 12px; }
		QLabel#Section { color: %4; font-size: 10px; font-weight: 700; letter-spacing: 0.7px; background: transparent; }
		QLabel#Muted { color: %4; font-size: 11px; background: transparent; }
		QTabWidget::pane { border: none; background: transparent; }
		QTabBar::tab { background: %2; color: %4; padding: 8px 16px; border-radius: 8px; margin-right: 6px; font-weight: 600; }
		QTabBar::tab:selected { background: %6; color: #ffffff; }
		QListWidget { background: %1; border: 1px solid %5; border-radius: 8px; padding: 4px; outline: none; }
		QListWidget::item { padding: 7px 10px; border-radius: 6px; margin-bottom: 2px; }
		QListWidget::item:selected { background: %6; color: #ffffff; font-weight: 600; }
		QListWidget::item:hover:!selected { background: %2; }
		QPushButton { background: %2; border: 1px solid %5; border-radius: 8px; padding: 6px 12px; color: %3; font-weight: 600; }
		QPushButton:hover { border-color: %6; }
		QPushButton:checked { background: %6; border-color: %6; color: #ffffff; }
		QPushButton#AccentBtn { background: %6; border-color: %6; color: #ffffff; }
		QPushButton#AccentBtn:hover { background: %7; }
		QLineEdit, QComboBox { background: %1; border: 1px solid %5; border-radius: 7px; padding: 5px 9px; color: %3; }
		QCheckBox { background: transparent; spacing: 7px; font-weight: 600; }
		QSlider::groove:horizontal { height: 5px; background: %5; border-radius: 3px; }
		QSlider::handle:horizontal { width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; background: %6; }
		QSlider::groove:vertical { width: 5px; background: %5; border-radius: 3px; }
		QSlider::handle:vertical { width: 14px; height: 14px; margin: 0 -5px; border-radius: 7px; background: %6; }
		QScrollArea { border: none; background: transparent; }
	)")
		.arg(bg.name())
		.arg(panel.name())
		.arg(fg.name())
		.arg(sub.name())
		.arg(border.name())
		.arg(acc.name())
		.arg(acc.lighter(115).name());
}

void SendFileWithCaptionToFriend(const QString &filePath, const QString &caption, const QString &toastOk) {
	const auto window = Core::App().activePrimaryWindow();
	const auto controller = window ? window->sessionController() : nullptr;
	if (!controller || filePath.isEmpty() || !QFileInfo::exists(filePath)) return;
	window->widget()->activateWindow();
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

// Uploads a local audio file to Saved Messages, then automatically pins it into
// the user's Telegram Profile Music via native Data::SavedMusic::save (MTPaccount_SaveMusic).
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
	const QString expectedBase = QFileInfo(filePath).fileName();

	session->data().newItemAdded(
	) | rpl::on_next([=](not_null<HistoryItem*> item) {
		if (*done || item->history() != selfHistory) return;
		const auto media = item->media();
		const auto doc = media ? media->document() : nullptr;
		if (!doc || !doc->isAudioFile()) return;
		if (!doc->filename().isEmpty() && doc->filename() != expectedBase) {
			// Accept any newly uploaded audio to Saved Messages within our upload window
		}
		*done = true;
		session->data().savedMusic().save(doc, Data::FileOriginMessage(item->fullId()));
		if (const auto c = weakCtrl.get()) {
			c->showToast(u"★ Track added to your Telegram Profile!"_q);
		}
		life->destroy();
	}, *life);

	// Auto-cleanup listener after 60s if upload fails/cancelled
	QTimer::singleShot(60000, [life] { life->destroy(); });

	session->api().sendFiles(
		std::move(list),
		SendMediaType::File,
		nullptr,
		Api::SendAction(selfHistory, Api::SendOptions()));
}

// Live 24-band real audio spectrum visualizer widget
class SpectrumVisualizerWidget final : public QWidget {
public:
	explicit SpectrumVisualizerWidget(QWidget *parent) : QWidget(parent) {
		setFixedHeight(104);
		_smooth.fill(0.05f);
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
		_phase += playing ? 0.09 : 0.015;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const auto &appCfg = Xogram::Appearance::Current();
		const QColor accent = appCfg.palette.enabled ? appCfg.palette.accent : QColor(0x4f, 0xa8, 0xff);
		const QColor surf = appCfg.palette.enabled ? appCfg.palette.popupBg : QColor(0x1b, 0x1f, 0x2b);
		const QColor fg = appCfg.palette.enabled ? appCfg.palette.primaryText : Qt::white;
		const QColor sub = appCfg.palette.enabled ? appCfg.palette.secondaryText : QColor(0x90, 0x9b, 0xb2);

		const QRectF r = QRectF(rect()).adjusted(1, 1, -1, -1);
		QLinearGradient bg(r.topLeft(), r.bottomRight());
		bg.setColorAt(0.0, surf);
		bg.setColorAt(1.0, QColor(
			std::clamp((surf.red() * 4 + accent.red()) / 5, 0, 255),
			std::clamp((surf.green() * 4 + accent.green()) / 5, 0, 255),
			std::clamp((surf.blue() * 4 + accent.blue()) / 5, 0, 255)));
		p.setBrush(bg);
		p.setPen(QPen(QColor(accent.red(), accent.green(), accent.blue(), 110), 1.2));
		p.drawRoundedRect(r, 12, 12);

		// Left side: Track Info + Source Badge
		const QRectF infoR(r.left() + 14, r.top() + 10, std::min(320.0, r.width() * 0.44), r.height() - 20);
		if (!_badge.isEmpty()) {
			const QRectF br(infoR.left(), infoR.top() + 2, 62, 18);
			QColor bbg = _badgeColor; bbg.setAlpha(48);
			p.setPen(QPen(_badgeColor, 1.0));
			p.setBrush(bbg);
			p.drawRoundedRect(br, 6, 6);
			auto bf = font(); bf.setPixelSize(9); bf.setBold(true); p.setFont(bf);
			p.setPen(_badgeColor.lighter(135));
			p.drawText(br, Qt::AlignCenter, _badge);
		}
		auto tf = font(); tf.setPixelSize(15); tf.setBold(true); p.setFont(tf);
		p.setPen(fg);
		p.drawText(
			QRectF(infoR.left(), infoR.top() + 26, infoR.width(), 24),
			Qt::AlignVCenter | Qt::AlignLeft,
			p.fontMetrics().elidedText(_title.isEmpty() ? u"No track playing"_q : _title, Qt::ElideRight, int(infoR.width())));
		auto af = font(); af.setPixelSize(12); p.setFont(af);
		p.setPen(sub);
		p.drawText(
			QRectF(infoR.left(), infoR.top() + 52, infoR.width(), 20),
			Qt::AlignVCenter | Qt::AlignLeft,
			p.fontMetrics().elidedText(_artist.isEmpty() ? u"Add local tracks, playlists (.xgpl) or connect services"_q : _artist, Qt::ElideRight, int(infoR.width())));

		// Right side: Live 24-Band Real Spectrum Visualizer
		const auto style = Current().eq.visualizer;
		if (style == VisualizerStyle::Off) return;
		const QRectF visR(infoR.right() + 14, r.top() + 12, std::max(80.0, r.right() - infoR.right() - 28), r.height() - 24);
		p.save();
		p.setClipRect(visR);

		if (style == VisualizerStyle::CircularPulse) {
			const QPointF c = visR.center();
			const double baseR = std::min(visR.width(), visR.height()) * 0.28;
			for (int i = 0; i < 24; ++i) {
				const double a = (double(i) / 24.0) * 2.0 * kPi + _phase * 0.4;
				const double len = baseR + _smooth[i] * baseR * 0.95;
				QColor col = QColor::fromHsv((int(accent.hue() + i * 7) % 360 + 360) % 360, 210, 255);
				p.setPen(QPen(col, 2.6, Qt::SolidLine, Qt::RoundCap));
				p.drawLine(
					QPointF(c.x() + std::cos(a) * baseR * 0.65, c.y() + std::sin(a) * baseR * 0.65),
					QPointF(c.x() + std::cos(a) * len, c.y() + std::sin(a) * len));
			}
		} else if (style == VisualizerStyle::WaveRibbon) {
			QPainterPath path;
			const double step = visR.width() / 23.0;
			const double cy = visR.center().y();
			for (int i = 0; i < 24; ++i) {
				const double x = visR.left() + i * step;
				const double dy = (i % 2 == 0 ? -1.0 : 1.0) * _smooth[i] * visR.height() * 0.44;
				if (i == 0) path.moveTo(x, cy + dy);
				else path.lineTo(x, cy + dy);
			}
			p.setBrush(Qt::NoBrush);
			p.setPen(QPen(accent, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			p.drawPath(path);
		} else {
			// NeonBars or MirrorSpectrum
			const double slotW = visR.width() / 24.0;
			const double barW = std::max(3.0, slotW - 3.0);
			p.setPen(Qt::NoPen);
			for (int i = 0; i < 24; ++i) {
				const double h = std::max(4.0, _smooth[i] * (visR.height() - 4.0));
				const double x = visR.left() + i * slotW + 1.5;
				QLinearGradient g(x, visR.bottom(), x, visR.top());
				g.setColorAt(0.0, accent);
				g.setColorAt(1.0, accent.lighter(155));
				p.setBrush(g);
				if (style == VisualizerStyle::MirrorSpectrum) {
					p.drawRoundedRect(QRectF(x, visR.center().y() - h * 0.5, barW, h), 2.5, 2.5);
				} else {
					p.drawRoundedRect(QRectF(x, visR.bottom() - h, barW, h), 2.5, 2.5);
				}
			}
		}
		p.restore();
	}

private:
	QString _title;
	QString _artist;
	QString _badge;
	QColor _badgeColor = QColor(0x4f, 0xa8, 0xff);
	std::array<float, 24> _smooth{};
	bool _playing = false;
	double _phase = 0.0;
};

class MusicPlayerWindow final : public QWidget {
public:
	MusicPlayerWindow(int initialTab, const QString &importXgplPath)
	: QWidget(nullptr) {
		Init();
		setAttribute(Qt::WA_DeleteOnClose);
		setWindowTitle(u"xogram Music — Custom Player, 10-Band EQ & .xgpl Playlists"_q);
		setMinimumSize(980, 680);
		setStyleSheet(PlayerStyleSheet());
		if (const auto main = Core::App().activePrimaryWindow()) {
			setWindowIcon(main->widget()->windowIcon());
		}

		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(14, 12, 14, 12);
		root->setSpacing(10);

		// Top Live Visualizer & Now Playing Card
		_vis = new SpectrumVisualizerWidget(this);
		root->addWidget(_vis);

		// Main Tabs
		_tabs = new QTabWidget(this);
		_tabs->addTab(buildLibraryTab(), u"♪ Library"_q);
		_tabs->addTab(buildPlaylistsTab(), u"☰ Playlists (.xgpl)"_q);
		_tabs->addTab(buildEqTab(), u"🎚 10-Band EQ & FX"_q);
		_tabs->addTab(buildServicesTab(), u"🔗 Services (VK / SC / Spotify / YM)"_q);
		root->addWidget(_tabs, 1);

		// Bottom Transport Bar
		root->addWidget(buildTransportBar());

		// 20 Hz UI + Live Spectrum Tick
		_tickTimer.setInterval(50);
		connect(&_tickTimer, &QTimer::timeout, this, [=] { onTick(); });
		_tickTimer.start();

		if (!importXgplPath.isEmpty() && QFileInfo::exists(importXgplPath)) {
			MusicPlaylist imported;
			if (ImportPlaylistXgpl(importXgplPath, &imported)) {
				initialTab = 1;
				QMessageBox::information(this, u"xogram Playlist Imported"_q,
					u"Imported \"%1\" (%2 tracks)!"_q.arg(imported.name).arg(imported.tracks.size()));
			}
		}
		_tabs->setCurrentIndex(std::clamp(initialTab, 0, 3));

		syncLibraryUi();
		syncPlaylistsUi();
		syncEqUi();
		syncServicesUi();

		const auto screen = Core::App().activePrimaryWindow()
			? Core::App().activePrimaryWindow()->widget()->screen()
			: QGuiApplication::primaryScreen();
		const auto avail = screen ? screen->availableGeometry() : QRect(0, 0, 1400, 880);
		const QSize sz(std::min(1100, avail.width() - 60), std::min(760, avail.height() - 60));
		setGeometry(QRect(avail.center() - QPoint(sz.width() / 2, sz.height() / 2), sz));
		show();
		activateWindow();
	}

	~MusicPlayerWindow() override {
		stopPlayback();
	}

private:
	QWidget *buildLibraryTab() {
		auto *page = new QWidget(this);
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(0, 8, 0, 0);
		lay->setSpacing(8);

		auto *topRow = new QHBoxLayout();
		_searchEdit = new QLineEdit(page);
		_searchEdit->setPlaceholderText(u"Search tracks by title, artist, source…"_q);
		connect(_searchEdit, &QLineEdit::textChanged, this, [=] { syncLibraryUi(); });
		topRow->addWidget(_searchEdit, 1);

		auto addBtn = [&](const QString &lbl, bool accent, Fn<void()> cb) {
			auto *b = new QPushButton(lbl, page);
			if (accent) b->setObjectName(u"AccentBtn"_q);
			connect(b, &QPushButton::clicked, this, [=] { cb(); });
			topRow->addWidget(b);
		};
		addBtn(u"+ Add Audio…"_q, true, [=] { addLocalFiles(); });
		addBtn(u"+ Folder…"_q, false, [=] { scanLocalFolder(); });
		addBtn(u"+ Add Service Link"_q, false, [=] { addExternalLink(); });
		addBtn(u"↻ TG Profile Music"_q, false, [=] { importTelegramProfileMusic(); });
		lay->addLayout(topRow);

		_libList = new QListWidget(page);
		connect(_libList, &QListWidget::itemDoubleClicked, this, [=](QListWidgetItem *) {
			const int row = _libList->currentRow();
			if (row >= 0 && row < int(_filteredLibIdx.size())) {
				playLibraryIndex(_filteredLibIdx[row]);
			}
		});
		lay->addWidget(_libList, 1);

		auto *actRow = new QHBoxLayout();
		auto mkAct = [&](const QString &lbl, bool accent, Fn<void()> cb) {
			auto *b = new QPushButton(lbl, page);
			if (accent) b->setObjectName(u"AccentBtn"_q);
			connect(b, &QPushButton::clicked, this, [=] { cb(); });
			actRow->addWidget(b);
		};
		mkAct(u"▶ Play"_q, true, [=] {
			const int row = _libList->currentRow();
			if (row >= 0 && row < int(_filteredLibIdx.size())) playLibraryIndex(_filteredLibIdx[row]);
		});
		mkAct(u"★ Put in Telegram Profile"_q, false, [=] {
			if (auto *t = selectedLibraryTrack()) {
				if (!t->localPath.isEmpty() && QFileInfo::exists(t->localPath)) {
					UploadAudioToTelegramProfile(t->localPath);
				} else {
					QMessageBox::information(this, u"Telegram Profile Music"_q,
						u"To pin a track directly into your Telegram Profile, select a local audio file (MP3/M4A/FLAC/OGG)."_q);
				}
			}
		});
		mkAct(u"✈ Send Track to Friend"_q, false, [=] {
			if (auto *t = selectedLibraryTrack()) {
				if (!t->localPath.isEmpty() && QFileInfo::exists(t->localPath)) {
					SendFileWithCaptionToFriend(t->localPath, u"🎵 %1 — %2"_q.arg(t->artist, t->title), u"Audio track sent!"_q);
				} else if (!t->externalUrl.isEmpty()) {
					QDesktopServices::openUrl(QUrl(t->externalUrl));
				}
			}
		});
		mkAct(u"+ To Playlist"_q, false, [=] { addSelectedTrackToPlaylist(); });
		mkAct(u"🗑 Remove"_q, false, [=] {
			const int row = _libList->currentRow();
			if (row >= 0 && row < int(_filteredLibIdx.size())) {
				const int idx = _filteredLibIdx[row];
				Current().library.erase(Current().library.begin() + idx);
				Save();
				syncLibraryUi();
			}
		});
		actRow->addStretch(1);
		lay->addLayout(actRow);
		return page;
	}

	QWidget *buildPlaylistsTab() {
		auto *page = new QWidget(this);
		auto *lay = new QHBoxLayout(page);
		lay->setContentsMargins(0, 8, 0, 0);
		lay->setSpacing(12);

		// Left: Playlist List
		auto *left = new QFrame(page); left->setObjectName(u"Card"_q); left->setFixedWidth(290);
		auto *ll = new QVBoxLayout(left); ll->setContentsMargins(10, 10, 10, 10); ll->setSpacing(8);
		auto *lh = new QLabel(u"XOGRAM SHAREABLE PLAYLISTS (.xgpl)"_q, left); lh->setObjectName(u"Section"_q); ll->addWidget(lh);

		_plList = new QListWidget(left);
		connect(_plList, &QListWidget::currentRowChanged, this, [=](int row) {
			_selectedPlaylist = row;
			syncPlaylistTracksUi();
		});
		ll->addWidget(_plList, 1);

		auto *pRow1 = new QHBoxLayout();
		auto *newPl = new QPushButton(u"+ New Playlist"_q, left); newPl->setObjectName(u"AccentBtn"_q);
		connect(newPl, &QPushButton::clicked, this, [=] {
			bool ok = false;
			const auto name = QInputDialog::getText(this, u"New xogram Playlist"_q, u"Playlist name:"_q, QLineEdit::Normal, u"Night Drive"_q, &ok);
			if (!ok || name.trimmed().isEmpty()) return;
			MusicPlaylist pl;
			pl.id = u"pl_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
			pl.name = name.trimmed();
			Current().playlists.push_back(std::move(pl));
			_selectedPlaylist = int(Current().playlists.size()) - 1;
			Save();
			syncPlaylistsUi();
		});
		auto *impPl = new QPushButton(u"Import .xgpl"_q, left);
		connect(impPl, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getOpenFileName(this, u"Import xogram Playlist"_q, QString(), u"xogram Playlist (*.xgpl);;All (*)"_q);
			if (!f.isEmpty()) {
				QString err;
				if (ImportPlaylistXgpl(f, nullptr, &err)) {
					_selectedPlaylist = int(Current().playlists.size()) - 1;
					syncPlaylistsUi();
				} else {
					QMessageBox::warning(this, u"Import Failed"_q, err);
				}
			}
		});
		pRow1->addWidget(newPl, 1);
		pRow1->addWidget(impPl);
		ll->addLayout(pRow1);
		lay->addWidget(left);

		// Right: Tracks inside selected playlist + Share (.xgpl)
		auto *right = new QFrame(page); right->setObjectName(u"Card"_q);
		auto *rl = new QVBoxLayout(right); rl->setContentsMargins(12, 10, 12, 10); rl->setSpacing(8);
		_plTitleLbl = new QLabel(u"Select or create a playlist"_q, right);
		_plTitleLbl->setStyleSheet(u"font-size: 14px; font-weight: 700; background: transparent;"_q);
		rl->addWidget(_plTitleLbl);

		_plTracksList = new QListWidget(right);
		connect(_plTracksList, &QListWidget::itemDoubleClicked, this, [=](QListWidgetItem *) {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			const int r = _plTracksList->currentRow();
			const auto &trks = Current().playlists[_selectedPlaylist].tracks;
			if (r >= 0 && r < int(trks.size())) playTrackDirect(trks[r]);
		});
		rl->addWidget(_plTracksList, 1);

		auto *pAct = new QHBoxLayout();
		auto *shareBtn = new QPushButton(u"✈ Share Playlist (.xgpl) to Friend"_q, right);
		shareBtn->setObjectName(u"AccentBtn"_q);
		connect(shareBtn, &QPushButton::clicked, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			const auto &pl = Current().playlists[_selectedPlaylist];
			const auto safeName = pl.name.simplified().replace(' ', '_');
			const auto tmp = QDir::temp().filePath(u"%1.xgpl"_q.arg(safeName.isEmpty() ? u"playlist"_q : safeName));
			if (ExportPlaylistXgpl(pl, tmp)) {
				SendFileWithCaptionToFriend(tmp, FormatPlaylistCaption(pl), u"xogram Playlist (.xgpl) shared!"_q);
			}
		});
		auto *expBtn = new QPushButton(u"Export .xgpl…"_q, right);
		connect(expBtn, &QPushButton::clicked, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			const auto &pl = Current().playlists[_selectedPlaylist];
			const auto f = QFileDialog::getSaveFileName(this, u"Export xogram Playlist"_q, pl.name + u".xgpl"_q, u"xogram Playlist (*.xgpl)"_q);
			if (!f.isEmpty()) (void)ExportPlaylistXgpl(pl, f);
		});
		auto *delBtn = new QPushButton(u"🗑 Delete Playlist"_q, right);
		connect(delBtn, &QPushButton::clicked, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			Current().playlists.erase(Current().playlists.begin() + _selectedPlaylist);
			_selectedPlaylist = Current().playlists.empty() ? -1 : std::min(_selectedPlaylist, int(Current().playlists.size()) - 1);
			Save();
			syncPlaylistsUi();
		});
		pAct->addWidget(shareBtn, 1);
		pAct->addWidget(expBtn);
		pAct->addWidget(delBtn);
		rl->addLayout(pAct);
		lay->addWidget(right, 1);
		return page;
	}

	QWidget *buildEqTab() {
		auto *page = new QWidget(this);
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(0, 8, 0, 0);
		lay->setSpacing(10);

		auto *card = new QFrame(page); card->setObjectName(u"Card"_q);
		auto *cl = new QVBoxLayout(card); cl->setContentsMargins(14, 12, 14, 12); cl->setSpacing(10);

		auto *topRow = new QHBoxLayout();
		_eqEnableCheck = new QCheckBox(u"Enable 10-Band Parametric Equalizer"_q, card);
		connect(_eqEnableCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (!_updating) { Current().eq.enabled = on; Save(); }
		});
		topRow->addWidget(_eqEnableCheck);
		topRow->addStretch(1);

		topRow->addWidget(new QLabel(u"Preset:"_q, card));
		_eqPresetCombo = new QComboBox(card);
		for (const auto &n : BuiltInEqPresetNames()) _eqPresetCombo->addItem(n);
		connect(_eqPresetCombo, &QComboBox::currentTextChanged, this, [=](const QString &name) {
			if (!_updating) {
				ApplyEqPreset(name);
				syncEqUi();
			}
		});
		topRow->addWidget(_eqPresetCombo);

		topRow->addWidget(new QLabel(u"Visualizer:"_q, card));
		_visCombo = new QComboBox(card);
		_visCombo->addItems({ u"Neon Bars"_q, u"Mirror Spectrum"_q, u"Wave Ribbon"_q, u"Circular Pulse"_q, u"Off"_q });
		connect(_visCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (!_updating) { Current().eq.visualizer = VisualizerStyle(idx); Save(); }
		});
		topRow->addWidget(_visCombo);
		cl->addLayout(topRow);

		// 10 Vertical EQ Band Sliders
		const QStringList bandLabels = { u"32"_q, u"64"_q, u"125"_q, u"250"_q, u"500"_q, u"1K"_q, u"2K"_q, u"4K"_q, u"8K"_q, u"16K"_q };
		auto *bandsRow = new QHBoxLayout();
		bandsRow->setSpacing(8);
		for (int i = 0; i < 10; ++i) {
			auto *col = new QVBoxLayout();
			auto *valLbl = new QLabel(u"0dB"_q, card);
			valLbl->setAlignment(Qt::AlignCenter);
			valLbl->setObjectName(u"Muted"_q);
			auto *sl = new QSlider(Qt::Vertical, card);
			sl->setRange(-120, 120);
			sl->setMinimumHeight(135);
			connect(sl, &QSlider::valueChanged, this, [=](int v) {
				valLbl->setText(u"%1%2"_q.arg(v > 0 ? u"+"_q : QString()).arg(v / 10.0, 0, 'f', 1));
				if (!_updating) {
					Current().eq.gainsDb[i] = v / 10.0;
					Save();
				}
			});
			auto *fLbl = new QLabel(bandLabels[i], card);
			fLbl->setAlignment(Qt::AlignCenter);
			col->addWidget(valLbl);
			col->addWidget(sl, 1, Qt::AlignHCenter);
			col->addWidget(fLbl);
			bandsRow->addLayout(col);
			_eqSliders[i] = sl;
			_eqValLbls[i] = valLbl;
		}
		cl->addLayout(bandsRow);

		// Extra DSP: Speed (Slowed / Nightcore), Reverb, Bass, 8D
		auto *fxGrid = new QGridLayout();
		auto addFx = [&](int row, const QString &lbl, int lo, int hi, QLabel *&vl, Fn<QString(int)> fmt, Fn<void(int)> cb) {
			fxGrid->addWidget(new QLabel(lbl, card), row, 0);
			auto *sl = new QSlider(Qt::Horizontal, card);
			sl->setRange(lo, hi);
			vl = new QLabel(card); vl->setFixedWidth(56); vl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
			connect(sl, &QSlider::valueChanged, this, [=](int v) {
				vl->setText(fmt(v));
				if (!_updating) { cb(v); Save(); }
			});
			fxGrid->addWidget(sl, row, 1);
			fxGrid->addWidget(vl, row, 2);
			return sl;
		};
		_slSpeed = addFx(0, u"Speed / Pitch (Slowed ↔ Nightcore)"_q, 75, 135, _lblSpeed,
			[](int v) { return u"%1x"_q.arg(v / 100.0, 0, 'f', 2); },
			[](int v) { Current().eq.speedRatio = v / 100.0; });
		_slRev = addFx(1, u"Space Reverb"_q, 0, 100, _lblRev,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().eq.reverbMix = v; });
		_slBass = addFx(2, u"Sub-Bass Boost"_q, 0, 100, _lblBass,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().eq.bassBoost = v; });
		_chk8D = new QCheckBox(u"8D Spatial Audio Auto-Pan"_q, card);
		connect(_chk8D, &QCheckBox::toggled, this, [=](bool on) {
			if (!_updating) { Current().eq.spatial8D = on; Save(); }
		});
		fxGrid->addWidget(_chk8D, 3, 0, 1, 2);

		auto *applyBtn = new QPushButton(u"✓ Apply EQ & DSP Now"_q, card);
		applyBtn->setObjectName(u"AccentBtn"_q);
		connect(applyBtn, &QPushButton::clicked, this, [=] {
			if (_playing && !_currentTrack.localPath.isEmpty()) {
				startPlaybackAt(_currentTrack, _currentPosSec);
			}
		});
		fxGrid->addWidget(applyBtn, 3, 2);
		cl->addLayout(fxGrid);

		lay->addWidget(card);
		lay->addStretch(1);
		return page;
	}

	QWidget *buildServicesTab() {
		auto *page = new QWidget(this);
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(0, 8, 0, 0);
		lay->setSpacing(8);

		auto *info = new QLabel(
			u"Connect your official music accounts (VK, SoundCloud, Spotify, Yandex Music) via official OAuth / public links (zero DRM bypass). Telegram Profile Music works natively."_q,
			page);
		info->setObjectName(u"Muted"_q);
		info->setWordWrap(true);
		lay->addWidget(info);

		auto *sc = new QScrollArea(page);
		sc->setWidgetResizable(true);
		_servicesHost = new QWidget();
		_servicesLay = new QVBoxLayout(_servicesHost);
		_servicesLay->setContentsMargins(0, 0, 0, 0);
		_servicesLay->setSpacing(8);
		sc->setWidget(_servicesHost);
		lay->addWidget(sc, 1);
		return page;
	}

	QWidget *buildTransportBar() {
		auto *bar = new QFrame(this);
		bar->setObjectName(u"Card"_q);
		auto *lay = new QHBoxLayout(bar);
		lay->setContentsMargins(12, 8, 12, 8);
		lay->setSpacing(8);

		auto mk = [&](const QString &t, bool checkable, Fn<void()> cb) {
			auto *b = new QPushButton(t, bar);
			b->setCheckable(checkable);
			connect(b, &QPushButton::clicked, this, [=] { cb(); });
			lay->addWidget(b);
			return b;
		};
		mk(u"⏮"_q, false, [=] { stepTrack(-1); });
		_playBtn = mk(u"▶"_q, false, [=] { togglePlayPause(); });
		_playBtn->setObjectName(u"AccentBtn"_q);
		_playBtn->setFixedWidth(44);
		mk(u"⏭"_q, false, [=] { stepTrack(+1); });
		_shuffleBtn = mk(u"🔀"_q, true, [] {});
		_repeatBtn = mk(u"🔁"_q, true, [] {});

		_posLbl = new QLabel(u"0:00"_q, bar); _posLbl->setObjectName(u"Muted"_q);
		lay->addWidget(_posLbl);

		_seekSlider = new QSlider(Qt::Horizontal, bar);
		_seekSlider->setRange(0, 1000);
		connect(_seekSlider, &QSlider::sliderReleased, this, [=] {
			if (_totalDurSec > 0.5 && !_currentTrack.localPath.isEmpty()) {
				const double target = (_seekSlider->value() / 1000.0) * _totalDurSec;
				startPlaybackAt(_currentTrack, target);
			}
		});
		lay->addWidget(_seekSlider, 1);

		_durLbl = new QLabel(u"0:00"_q, bar); _durLbl->setObjectName(u"Muted"_q);
		lay->addWidget(_durLbl);

		lay->addWidget(new QLabel(u"🔊"_q, bar));
		_volSlider = new QSlider(Qt::Horizontal, bar);
		_volSlider->setRange(0, 100);
		_volSlider->setFixedWidth(84);
		_volSlider->setValue(Current().eq.volumePct);
		connect(_volSlider, &QSlider::valueChanged, this, [=](int v) {
			Current().eq.volumePct = v;
			Save();
		});
		lay->addWidget(_volSlider);
		return bar;
	}

	MusicTrack *selectedLibraryTrack() {
		const int row = _libList->currentRow();
		if (row < 0 || row >= int(_filteredLibIdx.size())) return nullptr;
		const int idx = _filteredLibIdx[row];
		if (idx < 0 || idx >= int(Current().library.size())) return nullptr;
		return &Current().library[idx];
	}

	void addLocalFiles() {
		const auto files = QFileDialog::getOpenFileNames(this, u"Add Audio Tracks"_q, QString(),
			u"Audio (*.mp3 *.flac *.wav *.ogg *.opus *.m4a *.webm);;All (*)"_q);
		if (files.isEmpty()) return;
		for (const auto &f : files) {
			Current().library.push_back(ProbeAudioTrack(f));
		}
		Save();
		syncLibraryUi();
	}

	void scanLocalFolder() {
		const auto dir = QFileDialog::getExistingDirectory(this, u"Select Music Folder"_q);
		if (dir.isEmpty()) return;
		const QStringList exts = { u"*.mp3"_q, u"*.flac"_q, u"*.wav"_q, u"*.ogg"_q, u"*.opus"_q, u"*.m4a"_q };
		QDirIterator it(dir, exts, QDir::Files, QDirIterator::Subdirectories);
		int added = 0;
		while (it.hasNext() && added < 300) {
			Current().library.push_back(ProbeAudioTrack(it.next()));
			++added;
		}
		Save();
		syncLibraryUi();
	}

	void addExternalLink() {
		bool ok = false;
		const auto url = QInputDialog::getText(this, u"Add Service Track / Link"_q,
			u"Paste official VK / SoundCloud / Spotify / Yandex Music track link:"_q, QLineEdit::Normal, QString(), &ok);
		if (!ok || url.trimmed().isEmpty()) return;
		const auto u = url.trimmed();
		MusicTrack t;
		t.id = u"ext_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
		t.externalUrl = u;
		if (u.contains(u"soundcloud.com"_q, Qt::CaseInsensitive)) t.source = TrackSource::SoundCloud;
		else if (u.contains(u"spotify.com"_q, Qt::CaseInsensitive)) t.source = TrackSource::Spotify;
		else if (u.contains(u"vk.com"_q, Qt::CaseInsensitive)) t.source = TrackSource::VkMusic;
		else if (u.contains(u"music.yandex"_q, Qt::CaseInsensitive)) t.source = TrackSource::YandexMusic;
		else t.source = TrackSource::WebLink;
		const auto title = QInputDialog::getText(this, u"Track Title"_q, u"Artist — Title:"_q, QLineEdit::Normal, QUrl(u).fileName(), &ok);
		t.title = title.trimmed().isEmpty() ? u : title.trimmed();
		t.artist = SourceBadge(t.source);
		Current().library.push_back(std::move(t));
		Save();
		syncLibraryUi();
	}

	void importTelegramProfileMusic() {
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (!controller) return;
		auto &session = controller->session();
		const auto selfId = session.userPeerId();
		session.data().savedMusic().loadMore(selfId);
		const auto &items = session.data().savedMusic().list(selfId);
		int added = 0;
		for (const auto &item : items) {
			const auto doc = item->media() ? item->media()->document() : nullptr;
			if (!doc) continue;
			MusicTrack t;
			t.id = u"tg_%1"_q.arg(doc->id);
			t.source = TrackSource::TelegramProfile;
			const auto song = doc->song();
			t.title = (song && !song->title.isEmpty()) ? song->title : doc->filename();
			t.artist = (song && !song->performer.isEmpty()) ? song->performer : u"Telegram Profile"_q;
			t.durationSec = int(doc->duration() / 1000);
			t.localPath = doc->location().name();
			bool exists = false;
			for (const auto &e : Current().library) if (e.id == t.id) exists = true;
			if (!exists) { Current().library.push_back(std::move(t)); ++added; }
		}
		Save();
		syncLibraryUi();
		controller->showToast(added > 0
			? u"Loaded %1 track(s) from Telegram Profile Music!"_q.arg(added)
			: u"Telegram Profile Music synced (click again in a second if still loading)."_q);
	}

	void addSelectedTrackToPlaylist() {
		auto *t = selectedLibraryTrack();
		if (!t) return;
		auto &pls = Current().playlists;
		if (pls.empty()) {
			MusicPlaylist pl;
			pl.id = u"pl_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
			pl.name = u"Favorites"_q;
			pls.push_back(std::move(pl));
		}
		QStringList names;
		for (const auto &p : pls) names << p.name;
		bool ok = false;
		const auto chosen = QInputDialog::getItem(this, u"Add to Playlist"_q, u"Choose playlist:"_q, names, 0, false, &ok);
		if (!ok) return;
		const int idx = names.indexOf(chosen);
		if (idx >= 0 && idx < int(pls.size())) {
			pls[idx].tracks.push_back(*t);
			Save();
			syncPlaylistsUi();
		}
	}

	void playLibraryIndex(int idx) {
		if (idx < 0 || idx >= int(Current().library.size())) return;
		_currentLibIdx = idx;
		playTrackDirect(Current().library[idx]);
	}

	void playTrackDirect(const MusicTrack &track) {
		_currentTrack = track;
		_vis->setTrackMeta(track.title, track.artist, SourceBadge(track.source), SourceColor(track.source));
		if (track.localPath.isEmpty() || !QFileInfo::exists(track.localPath)) {
			if (!track.externalUrl.isEmpty()) {
				QDesktopServices::openUrl(QUrl(track.externalUrl));
			} else {
				QMessageBox::information(this, u"xogram Music"_q,
					u"This track is a remote link or not yet downloaded locally."_q);
			}
			return;
		}
		startPlaybackAt(track, 0.0);
	}

	void startPlaybackAt(const MusicTrack &track, double startSec) {
		stopPlayback();
		++_playGen;
		const uint64 gen = _playGen;
		const auto eqSnap = Current().eq;
		const auto path = track.localPath;
		const auto weak = QPointer<MusicPlayerWindow>(this);
		_playBtn->setText(u"…"_q);

		crl::async([=] {
			auto prep = RenderTrackForPlayback(path, eqSnap, startSec);
			crl::on_main([=, prep = std::move(prep)]() mutable {
				if (!weak || weak->_playGen != gen) return;
				if (!prep.ok || prep.wavBytes.empty()) {
					weak->_playBtn->setText(u"▶"_q);
					return;
				}
				weak->_totalDurSec = prep.totalDurationSec;
				weak->_spectrum = std::move(prep.spectrum);
				weak->_startOffsetSec = startSec;
				weak->_currentPosSec = startSec;
				weak->_playClock.restart();
				weak->_playing = true;
				weak->_playBtn->setText(u"⏸"_q);
				weak->_durLbl->setText(FormatSec(int(std::round(weak->_totalDurSec))));
				weak->_track = Media::Audio::Current().createTrack();
				weak->_track->fillFromData(std::move(prep.wavBytes));
				weak->_track->playOnce();
			});
		});
	}

	void stopPlayback() {
		++_playGen;
		_track.reset();
		_playing = false;
		if (_playBtn) _playBtn->setText(u"▶"_q);
	}

	void togglePlayPause() {
		if (_playing) {
			_currentPosSec = _startOffsetSec + (_playClock.elapsed() / 1000.0) * Current().eq.speedRatio;
			stopPlayback();
		} else if (!_currentTrack.localPath.isEmpty()) {
			startPlaybackAt(_currentTrack, _currentPosSec);
		} else if (!Current().library.empty()) {
			playLibraryIndex(0);
		}
	}

	void stepTrack(int delta) {
		const auto &lib = Current().library;
		if (lib.empty()) return;
		if (_shuffleBtn && _shuffleBtn->isChecked() && lib.size() > 1) {
			static std::mt19937 rng{ std::random_device{}() };
			std::uniform_int_distribution<int> dist(0, int(lib.size()) - 1);
			playLibraryIndex(dist(rng));
			return;
		}
		int next = (_currentLibIdx < 0 ? 0 : _currentLibIdx + delta);
		if (next < 0) next = int(lib.size()) - 1;
		if (next >= int(lib.size())) next = 0;
		playLibraryIndex(next);
	}

	void onTick() {
		if (!_playing) {
			std::array<float, 24> idle{};
			_vis->setSpectrum(idle, false);
			return;
		}
		const double elapsedReal = _playClock.elapsed() / 1000.0;
		const double pos = _startOffsetSec + elapsedReal * Current().eq.speedRatio;
		_currentPosSec = pos;
		_posLbl->setText(FormatSec(int(std::round(pos))));
		if (!_seekSlider->isSliderDown() && _totalDurSec > 0.5) {
			_seekSlider->setValue(std::clamp(int((pos / _totalDurSec) * 1000.0), 0, 1000));
		}
		const size_t specIdx = size_t(elapsedReal * 20.0);
		if (specIdx < _spectrum.size()) {
			_vis->setSpectrum(_spectrum[specIdx], true);
		}
		if (pos >= _totalDurSec && _totalDurSec > 0.5) {
			if (_repeatBtn && _repeatBtn->isChecked()) {
				startPlaybackAt(_currentTrack, 0.0);
			} else {
				stepTrack(+1);
			}
		}
	}

	void syncLibraryUi() {
		_libList->clear();
		_filteredLibIdx.clear();
		const auto q = _searchEdit ? _searchEdit->text().trimmed().toLower() : QString();
		const auto &lib = Current().library;
		for (int i = 0; i < int(lib.size()); ++i) {
			const auto &t = lib[i];
			const QString line = u"[%1]  %2 — %3   (%4)"_q
				.arg(SourceBadge(t.source), t.artist, t.title, FormatSec(t.durationSec));
			if (!q.isEmpty() && !line.toLower().contains(q)) continue;
			_filteredLibIdx.push_back(i);
			_libList->addItem(line);
		}
	}

	void syncPlaylistsUi() {
		_plList->clear();
		for (const auto &pl : Current().playlists) {
			_plList->addItem(u"☰ %1  (%2 tracks)"_q.arg(pl.name).arg(pl.tracks.size()));
		}
		if (_selectedPlaylist >= 0 && _selectedPlaylist < _plList->count()) {
			_plList->setCurrentRow(_selectedPlaylist);
		} else if (_plList->count() > 0) {
			_selectedPlaylist = 0;
			_plList->setCurrentRow(0);
		}
		syncPlaylistTracksUi();
	}

	void syncPlaylistTracksUi() {
		_plTracksList->clear();
		if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) {
			_plTitleLbl->setText(u"Select or create a playlist"_q);
			return;
		}
		const auto &pl = Current().playlists[_selectedPlaylist];
		_plTitleLbl->setText(u"🎵 %1  ·  %2 tracks"_q.arg(pl.name).arg(pl.tracks.size()));
		for (int i = 0; i < int(pl.tracks.size()); ++i) {
			const auto &t = pl.tracks[i];
			_plTracksList->addItem(u"%1. [%2] %3 — %4  (%5)"_q
				.arg(i + 1).arg(SourceBadge(t.source), t.artist, t.title, FormatSec(t.durationSec)));
		}
	}

	void syncEqUi() {
		_updating = true;
		const auto &eq = Current().eq;
		_eqEnableCheck->setChecked(eq.enabled);
		const int pIdx = _eqPresetCombo->findText(eq.presetName);
		if (pIdx >= 0) _eqPresetCombo->setCurrentIndex(pIdx);
		_visCombo->setCurrentIndex(int(eq.visualizer));
		for (int i = 0; i < 10; ++i) {
			_eqSliders[i]->setValue(int(std::lround(eq.gainsDb[i] * 10.0)));
			_eqValLbls[i]->setText(u"%1%2"_q.arg(eq.gainsDb[i] > 0 ? u"+"_q : QString()).arg(eq.gainsDb[i], 0, 'f', 1));
		}
		_slSpeed->setValue(int(std::lround(eq.speedRatio * 100.0)));
		_slRev->setValue(eq.reverbMix);
		_slBass->setValue(eq.bassBoost);
		_chk8D->setChecked(eq.spatial8D);
		_updating = false;
	}

	void syncServicesUi() {
		while (_servicesLay->count() > 0) {
			if (auto *item = _servicesLay->takeAt(0)) {
				delete item->widget();
				delete item;
			}
		}
		for (int i = 0; i < int(Current().services.size()); ++i) {
			const auto &sc = Current().services[i];
			auto *card = new QFrame(_servicesHost);
			card->setObjectName(u"Card"_q);
			auto *hl = new QHBoxLayout(card);
			hl->setContentsMargins(12, 10, 12, 10);
			hl->setSpacing(10);

			auto *vl = new QVBoxLayout();
			auto *nameLbl = new QLabel(sc.name, card);
			nameLbl->setStyleSheet(u"font-weight: 700; font-size: 13px; background: transparent;"_q);
			auto *stLbl = new QLabel(
				sc.connected
					? (u"✓ Connected: "_q + (sc.accountLabel.isEmpty() ? u"Authorized"_q : sc.accountLabel))
					: u"Not connected — click Connect to sign in via official OAuth"_q,
				card);
			stLbl->setObjectName(u"Muted"_q);
			vl->addWidget(nameLbl);
			vl->addWidget(stLbl);
			hl->addLayout(vl, 1);

			if (sc.id != u"telegram"_q) {
				auto *openBtn = new QPushButton(u"Open Official Auth"_q, card);
				connect(openBtn, &QPushButton::clicked, this, [url = sc.authUrl] {
					QDesktopServices::openUrl(QUrl(url));
				});
				hl->addWidget(openBtn);

				auto *connBtn = new QPushButton(sc.connected ? u"Disconnect"_q : u"Connect Account"_q, card);
				if (!sc.connected) connBtn->setObjectName(u"AccentBtn"_q);
				connect(connBtn, &QPushButton::clicked, this, [=] {
					auto &svc = Current().services[i];
					if (svc.connected) {
						svc.connected = false;
						svc.accountLabel.clear();
						svc.token.clear();
					} else {
						bool ok = false;
						const auto handle = QInputDialog::getText(this, svc.name,
							u"Account handle / username (and optional official OAuth token):"_q, QLineEdit::Normal, QString(), &ok);
						if (!ok || handle.trimmed().isEmpty()) return;
						svc.connected = true;
						svc.accountLabel = handle.trimmed();
					}
					Save();
					syncServicesUi();
				});
				hl->addWidget(connBtn);
			}
			_servicesLay->addWidget(card);
		}
		_servicesLay->addStretch(1);
	}

	SpectrumVisualizerWidget *_vis = nullptr;
	QTabWidget *_tabs = nullptr;
	bool _updating = false;

	// Library
	QLineEdit *_searchEdit = nullptr;
	QListWidget *_libList = nullptr;
	std::vector<int> _filteredLibIdx;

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

	// Transport & Playback
	QPushButton *_playBtn = nullptr;
	QPushButton *_shuffleBtn = nullptr;
	QPushButton *_repeatBtn = nullptr;
	QLabel *_posLbl = nullptr;
	QLabel *_durLbl = nullptr;
	QSlider *_seekSlider = nullptr;
	QSlider *_volSlider = nullptr;

	MusicTrack _currentTrack;
	int _currentLibIdx = -1;
	double _totalDurSec = 0.0;
	double _startOffsetSec = 0.0;
	double _currentPosSec = 0.0;
	bool _playing = false;
	uint64 _playGen = 0;
	QElapsedTimer _playClock;
	QTimer _tickTimer;
	std::vector<std::array<float, 24>> _spectrum;
	std::unique_ptr<Media::Audio::Track> _track;
};

} // namespace

void OpenPlayer(std::shared_ptr<Ui::Show>, int initialTab, const QString &importXgplPath) {
	new MusicPlayerWindow(initialTab, importXgplPath);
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
