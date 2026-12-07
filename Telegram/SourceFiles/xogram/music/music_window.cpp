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
#include "xogram/music/music_api_client.h"
#include "xogram/music/music_engine.h"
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
	QColor card;
	QColor surfaceHover;
	QColor accent;
	QColor fg;
	QColor sub;
	QColor border;
};

[[nodiscard]] SkinColors ResolveSkinColors(const QString &skin) {
	if (skin == u"Dotify Dark"_q) {
		return {
			QColor(0x0c, 0x0e, 0x14), QColor(0x14, 0x18, 0x24), QColor(0x1d, 0x23, 0x34),
			QColor(0x63, 0x66, 0xf1), QColor(0xf4, 0xf6, 0xfc), QColor(0x8d, 0x97, 0xb0), QColor(0x23, 0x2a, 0x3d),
		};
	}
	if (skin == u"Spotify Dark"_q) {
		return {
			QColor(0x10, 0x10, 0x12), QColor(0x18, 0x18, 0x1c), QColor(0x25, 0x25, 0x2b),
			QColor(0x1d, 0xb9, 0x54), QColor(0xff, 0xff, 0xff), QColor(0xa7, 0xa7, 0xb0), QColor(0x2c, 0x2c, 0x32),
		};
	}
	if (skin == u"Apple Blur"_q) {
		return {
			QColor(0x14, 0x14, 0x19), QColor(0x1f, 0x1f, 0x27), QColor(0x2c, 0x2c, 0x36),
			QColor(0xfa, 0x2d, 0x48), QColor(0xf8, 0xf8, 0xfc), QColor(0x9e, 0x9e, 0xaa), QColor(0x32, 0x32, 0x3e),
		};
	}
	if (skin == u"Liquid Glass"_q) {
		return {
			QColor(0x0b, 0x12, 0x1d), QColor(0x13, 0x1e, 0x30), QColor(0x1b, 0x2b, 0x42),
			QColor(0x38, 0xbd, 0xf8), QColor(0xec, 0xf6, 0xff), QColor(0x8b, 0xa8, 0xc7), QColor(0x25, 0x39, 0x54),
		};
	}
	if (skin == u"Neon Cyber"_q) {
		return {
			QColor(0x0d, 0x09, 0x16), QColor(0x18, 0x11, 0x28), QColor(0x24, 0x1a, 0x3b),
			QColor(0xe8, 0x3e, 0xff), QColor(0xf5, 0xee, 0xff), QColor(0xa2, 0x8e, 0xc4), QColor(0x32, 0x24, 0x4f),
		};
	}
	const auto st = Xogram::Appearance::ResolveUiSurfaceTheme(
		QColor(0x4f, 0xa8, 0xff),
		QColor(0x11, 0x14, 0x1d),
		QColor(0xf0, 0xf4, 0xfc),
		QColor(0x90, 0x9b, 0xb2));
	const bool dark = st.surface.lightness() < 128;
	const QColor card = dark ? st.surface.lighter(118) : st.surface.darker(105);
	const QColor hover = dark ? st.surface.lighter(134) : st.surface.darker(111);
	const QColor border = dark ? st.surface.lighter(152) : st.surface.darker(122);
	return { st.surface, card, hover, st.accent, st.text, st.subText, border };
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
			if (l < 35 || l > 220) continue;
			const double score = double(s) * (1.0 - std::abs(l - 125) / 140.0);
			if (score > bestScore) {
				bestScore = score;
				best = c;
			}
		}
	}
	return best;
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
		QFrame#Sidebar { background: %2; border: 1px solid %6; border-radius: 16px; }
		QFrame#Card { background: %2; border: 1px solid %6; border-radius: 14px; }
		QFrame#WaveCard { background: qlineargradient(x1:0,y1:0,x2:1,y2:1, stop:0 %2, stop:1 %3); border: 1px solid %6; border-radius: 15px; }
		QFrame#DockBar { background: %2; border: 1px solid %6; border-radius: 16px; }
		QLabel#Section { color: %5; font-size: 10px; font-weight: 700; letter-spacing: 1.0px; }
		QLabel#Muted { color: %5; font-size: 11px; }
		QLabel#BrandTitle { color: %4; font-size: 15px; font-weight: 800; letter-spacing: 0.4px; }
		QLabel#BrandBadge { background: %7; color: #ffffff; font-size: 9px; font-weight: 800; padding: 2px 6px; border-radius: 6px; letter-spacing: 0.8px; }
		QPushButton { background: %2; border: 1px solid %6; border-radius: 10px; padding: 6px 12px; color: %4; font-weight: 600; }
		QPushButton:hover { background: %3; border-color: %7; }
		QPushButton#SideNav { text-align: left; padding: 9px 12px; border-radius: 11px; font-size: 12px; font-weight: 600; border: 1px solid transparent; background: transparent; color: %5; }
		QPushButton#SideNav:hover { background: %3; color: %4; }
		QPushButton#SideNav:checked { background: %3; border: 1px solid %6; border-left: 3px solid %7; color: %4; font-weight: 700; }
		QPushButton#WaveChip { padding: 4px 12px; border-radius: 13px; font-size: 11px; background: %1; border: 1px solid %6; color: %5; }
		QPushButton#WaveChip:hover { color: %4; border-color: %7; }
		QPushButton#WaveChip:checked { background: %7; border-color: %7; color: #ffffff; }
		QPushButton#AccentBtn { background: %7; border-color: %7; color: #ffffff; border-radius: 11px; }
		QPushButton#AccentBtn:hover { background: %8; }
		QPushButton#IconRound { border-radius: 16px; padding: 0px; font-size: 13px; background: transparent; border: 1px solid transparent; }
		QPushButton#IconRound:hover { background: %3; border-color: %6; }
		QPushButton#PlayCircle { background: %7; border: none; border-radius: 19px; color: #ffffff; font-size: 15px; font-weight: 700; }
		QPushButton#PlayCircle:hover { background: %8; }
		QLineEdit#SearchBar { background: %2; border: 1px solid %6; border-radius: 18px; padding: 8px 16px; font-size: 13px; color: %4; }
		QLineEdit#SearchBar:focus { border-color: %7; background: %1; }
		QListWidget { background: %1; border: 1px solid %6; border-radius: 14px; padding: 6px; outline: none; }
		QListWidget::item { border-radius: 10px; }
		QLineEdit, QComboBox { background: %1; border: 1px solid %6; border-radius: 10px; padding: 6px 10px; color: %4; }
		QLineEdit:focus, QComboBox:focus { border-color: %7; }
		QCheckBox { spacing: 6px; font-weight: 600; }
		QSlider::groove:horizontal { height: 5px; background: %6; border-radius: 3px; }
		QSlider::handle:horizontal { width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; background: %7; }
		QSlider::groove:vertical { width: 5px; background: %6; border-radius: 3px; }
		QSlider::handle:vertical { width: 14px; height: 14px; margin: 0 -5px; border-radius: 7px; background: %7; }
		QScrollArea { border: none; background: transparent; }
		QScrollBar:vertical { width: 6px; background: transparent; margin: 4px 1px; }
		QScrollBar::handle:vertical { background: %6; border-radius: 3px; min-height: 28px; }
		QScrollBar::handle:vertical:hover { background: %7; }
		QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
		QMenu { background: %2; border: 1px solid %6; border-radius: 10px; padding: 5px; color: %4; }
		QMenu::item { padding: 6px 14px; border-radius: 6px; }
		QMenu::item:selected { background: %7; color: #ffffff; }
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

enum TrackItemRole : int {
	RoleTitle = Qt::UserRole + 10,
	RoleArtist = Qt::UserRole + 11,
	RoleBadge = Qt::UserRole + 12,
	RoleBadgeColor = Qt::UserRole + 13,
	RoleDuration = Qt::UserRole + 14,
	RoleSubtitleExtra = Qt::UserRole + 15,
	RoleIsPlaying = Qt::UserRole + 16,
};

// ============================================================================
// High-FPS Dotify-Style Track Row Delegate (pure QPainter, zero child widgets -> 0 lag!)
// ============================================================================
class TrackRowDelegate final : public QStyledItemDelegate {
public:
	explicit TrackRowDelegate(QObject *parent = nullptr) : QStyledItemDelegate(parent) {}
	void setSkin(const SkinColors &c) { _skin = c; }

	QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override {
		return QSize(100, 52);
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
			: _skin.accent;
		const QString dur = idx.data(RoleDuration).toString();
		const QString extra = idx.data(RoleSubtitleExtra).toString();
		const bool isPlaying = idx.data(RoleIsPlaying).toBool();

		p->save();
		p->setRenderHint(QPainter::Antialiasing, true);

		const QRectF r = QRectF(opt.rect).adjusted(2, 2, -2, -2);
		const bool selected = opt.state & QStyle::State_Selected;
		const bool hovered = opt.state & QStyle::State_MouseOver;

		if (selected || isPlaying) {
			QColor bg = _skin.accent;
			bg.setAlpha(selected ? 46 : 26);
			p->setBrush(bg);
			QColor br = _skin.accent;
			br.setAlpha(selected ? 140 : 80);
			p->setPen(QPen(br, 1.0));
			p->drawRoundedRect(r, 10, 10);
		} else if (hovered) {
			p->setBrush(_skin.surfaceHover);
			p->setPen(Qt::NoPen);
			p->drawRoundedRect(r, 10, 10);
		}

		// Left 36x36 rounded art tile (color-coded per provider, crisp note or equalizer icon)
		const QRectF artR(r.left() + 8, r.top() + (r.height() - 36) * 0.5, 36, 36);
		QLinearGradient ag(artR.topLeft(), artR.bottomRight());
		ag.setColorAt(0.0, badgeCol.lighter(115));
		ag.setColorAt(1.0, badgeCol.darker(155));
		p->setPen(Qt::NoPen);
		p->setBrush(ag);
		p->drawRoundedRect(artR, 9, 9);

		auto icF = opt.font;
		icF.setPixelSize(isPlaying ? 14 : 15);
		icF.setBold(true);
		p->setFont(icF);
		p->setPen(Qt::white);
		p->drawText(artR, Qt::AlignCenter, isPlaying ? u"▮▮"_q : u"♫"_q);

		// Duration on right
		const double durW = dur.isEmpty() ? 0.0 : 46.0;
		if (!dur.isEmpty()) {
			auto df = opt.font;
			df.setPixelSize(11);
			p->setFont(df);
			p->setPen(_skin.sub);
			p->drawText(QRectF(r.right() - durW - 8, r.top(), durW, r.height()),
				Qt::AlignRight | Qt::AlignVCenter, dur);
		}

		// Title + Artist/Badge two-line block
		const double textX = artR.right() + 11;
		const double textW = std::max(40.0, r.right() - textX - durW - 14);

		auto tf = opt.font;
		tf.setPixelSize(13);
		tf.setBold(true);
		p->setFont(tf);
		p->setPen(isPlaying ? _skin.accent.lighter(120) : _skin.fg);
		p->drawText(QRectF(textX, r.top() + 6, textW, 20), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(tf).elidedText(title, Qt::ElideRight, int(textW)));

		double subX = textX;
		if (!badge.isEmpty()) {
			auto bf = opt.font;
			bf.setPixelSize(9);
			bf.setBold(true);
			p->setFont(bf);
			const double bw = QFontMetrics(bf).horizontalAdvance(badge) + 10;
			const QRectF bR(subX, r.top() + 28, bw, 15);
			QColor bBg = badgeCol;
			bBg.setAlpha(48);
			p->setBrush(bBg);
			QColor bBr = badgeCol;
			bBr.setAlpha(130);
			p->setPen(QPen(bBr, 0.8));
			p->drawRoundedRect(bR, 5, 5);
			p->setPen(badgeCol.lighter(145));
			p->drawText(bR, Qt::AlignCenter, badge);
			subX += bw + 7;
		}

		const QString subText = extra.isEmpty() ? artist : (artist + u"  ·  "_q + extra);
		const double remW = std::max(20.0, (textX + textW) - subX);
		auto sf = opt.font;
		sf.setPixelSize(11);
		p->setFont(sf);
		p->setPen(_skin.sub);
		p->drawText(QRectF(subX, r.top() + 26, remW, 18), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(sf).elidedText(subText, Qt::ElideRight, int(remW)));

		p->restore();
	}

private:
	SkinColors _skin;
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
// Dotify-Grade Ambient Hero Card + Real-Audio Live Visualizer (0% CPU when paused!)
// ============================================================================
class HeroVisualizerWidget final : public QWidget {
public:
	explicit HeroVisualizerWidget(QWidget *parent) : QWidget(parent) {
		setFixedHeight(114);
		_smooth.fill(0.05f);
	}

	void setSkin(const SkinColors &c) { _skin = c; update(); }

	void setCover(const QImage &img) {
		_cover = img;
		_ambient = img.isNull()
			? (_badgeColor.isValid() ? _badgeColor : _skin.accent)
			: ExtractDominantColor(img, _skin.accent);
		update();
	}

	void setTrackMeta(const QString &title, const QString &artist, const QString &badge, const QColor &badgeCol) {
		if (_title == title && _artist == artist && _badge == badge && _badgeColor == badgeCol) return;
		_title = title;
		_artist = artist;
		_badge = badge;
		_badgeColor = badgeCol;
		if (_cover.isNull()) {
			_ambient = badgeCol.isValid() ? badgeCol : _skin.accent;
		}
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
		const QColor glowBase = _ambient.isValid() ? _ambient : _skin.accent;

		// Multi-layer Dotify ambient gradient extracted from album art (zero blur overhead!)
		QPainterPath cardPath;
		cardPath.addRoundedRect(r, 16, 16);
		p.save();
		p.setClipPath(cardPath);
		QLinearGradient bg(r.topLeft(), r.bottomRight());
		bg.setColorAt(0.0, _skin.card);
		bg.setColorAt(0.55, QColor(
			std::clamp((_skin.card.red() * 5 + glowBase.red() * 2) / 7, 0, 255),
			std::clamp((_skin.card.green() * 5 + glowBase.green() * 2) / 7, 0, 255),
			std::clamp((_skin.card.blue() * 5 + glowBase.blue() * 2) / 7, 0, 255)));
		bg.setColorAt(1.0, QColor(
			std::clamp((_skin.card.red() * 3 + glowBase.red() * 2) / 5, 0, 255),
			std::clamp((_skin.card.green() * 3 + glowBase.green() * 2) / 5, 0, 255),
			std::clamp((_skin.card.blue() * 3 + glowBase.blue() * 2) / 5, 0, 255)));
		p.fillRect(r, bg);

		QRadialGradient orb(QPointF(r.left() + 62, r.center().y()), r.width() * 0.45);
		QColor orbC = glowBase; orbC.setAlpha(62);
		orb.setColorAt(0.0, orbC);
		orb.setColorAt(1.0, Qt::transparent);
		p.fillRect(r, orb);
		p.restore();

		QColor borderCol = glowBase; borderCol.setAlpha(75);
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(borderCol, 1.0));
		p.drawRoundedRect(r, 16, 16);

		// Cover art square (82x82 with soft shadow)
		const QRectF artR(16, 16, 82, 82);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(0, 0, 0, 75));
		p.drawRoundedRect(artR.translated(0, 3), 14, 14);

		QPainterPath artClip;
		artClip.addRoundedRect(artR, 13, 13);
		p.save();
		p.setClipPath(artClip);
		if (!_cover.isNull()) {
			p.drawImage(artR, _cover.scaled(164, 164, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
		} else {
			QLinearGradient artG(artR.topLeft(), artR.bottomRight());
			artG.setColorAt(0.0, glowBase.lighter(120));
			artG.setColorAt(1.0, glowBase.darker(165));
			p.fillRect(artR, artG);
			auto iconF = font(); iconF.setPixelSize(30); iconF.setBold(true); p.setFont(iconF);
			p.setPen(Qt::white);
			p.drawText(artR, Qt::AlignCenter, _playing ? u"♫"_q : u"♪"_q);
		}
		p.restore();

		// Real Audio Spectrum Visualizer
		const auto style = Current().eq.visualizer;
		if (style != VisualizerStyle::Off) {
			const QRectF visR(r.left() + r.width() * 0.56, r.top() + 16, r.width() * 0.42 - 12, r.height() - 32);
			p.setPen(Qt::NoPen);
			if (style == VisualizerStyle::NeonBars || style == VisualizerStyle::MirrorSpectrum) {
				const double gap = 3.2;
				const double bw = std::max(3.0, (visR.width() - gap * 23) / 24.0);
				for (int i = 0; i < 24; ++i) {
					const double v = std::clamp(double(_smooth[i]), 0.04, 1.0);
					const double x = visR.left() + i * (bw + gap);
					QColor col = glowBase.lighter(130);
					col.setAlpha(int(120 + 130 * v));
					p.setBrush(col);
					if (style == VisualizerStyle::MirrorSpectrum) {
						const double h = std::max(4.0, v * visR.height() * 0.94);
						p.drawRoundedRect(QRectF(x, visR.center().y() - h * 0.5, bw, h), 2.5, 2.5);
					} else {
						const double h = std::max(4.0, v * visR.height());
						p.drawRoundedRect(QRectF(x, visR.bottom() - h, bw, h), 2.5, 2.5);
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
				p.setPen(QPen(glowBase.lighter(135), 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
				p.setBrush(Qt::NoBrush);
				p.drawPath(path);
			} else if (style == VisualizerStyle::CircularPulse) {
				const QPointF c(visR.right() - 46, visR.center().y());
				float avg = 0.0f; for (float v : _smooth) avg += v; avg /= 24.0f;
				p.setPen(QPen(glowBase.lighter(135), 2.2));
				p.setBrush(Qt::NoBrush);
				p.drawEllipse(c, 16.0 + avg * 18.0, 16.0 + avg * 18.0);
				for (int i = 0; i < 24; ++i) {
					const double a = (double(i) / 24.0) * 2.0 * kPi + _phase * 0.22;
					p.drawLine(
						QPointF(c.x() + std::cos(a) * 18.0, c.y() + std::sin(a) * 18.0),
						QPointF(c.x() + std::cos(a) * (18.0 + _smooth[i] * 22.0), c.y() + std::sin(a) * (18.0 + _smooth[i] * 22.0)));
				}
			}
		}

		// Track Metadata
		const QRectF textR(114, 18, r.width() * 0.54 - 114, r.height() - 32);
		auto tf = font(); tf.setPixelSize(17); tf.setBold(true); p.setFont(tf);
		p.setPen(_skin.fg);
		p.drawText(QRectF(textR.left(), textR.top(), textR.width(), 26), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(tf).elidedText(_title.isEmpty() ? u"Включи трек или Мою волну"_q : _title, Qt::ElideRight, int(textR.width())));

		auto sf = font(); sf.setPixelSize(13); p.setFont(sf);
		p.setPen(_skin.sub);
		p.drawText(QRectF(textR.left(), textR.top() + 28, textR.width(), 20), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(sf).elidedText(_artist.isEmpty() ? u"Музыка продолжает играть в фоне даже при закрытии окна"_q : _artist, Qt::ElideRight, int(textR.width())));

		if (!_badge.isEmpty()) {
			auto bf = font(); bf.setPixelSize(9); bf.setBold(true); p.setFont(bf);
			const int bw = QFontMetrics(bf).horizontalAdvance(_badge) + 16;
			const QRectF bR(textR.left(), textR.top() + 55, bw, 19);
			QColor bFill = _badgeColor.isValid() ? _badgeColor : glowBase;
			bFill.setAlpha(220);
			p.setPen(Qt::NoPen);
			p.setBrush(bFill);
			p.drawRoundedRect(bR, 9, 9);
			p.setPen(Qt::white);
			p.drawText(bR, Qt::AlignCenter, _badge);
		}
	}

private:
	SkinColors _skin;
	QImage _cover;
	QColor _ambient;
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
		LocalMusicStateDb::Instance().ensureOpen(MusicStateDbPath());
		_net = new QNetworkAccessManager(this);
		_api = new MusicApiClient(_net, this);
		_api->configure(Current().apiBaseUrl, Current().apiKey);
		_trackDelegate = new TrackRowDelegate(this);

		_searchDebounceTimer.setSingleShot(true);
		_searchDebounceTimer.setInterval(300);
		connect(&_searchDebounceTimer, &QTimer::timeout, this, [=] {
			if (_searchEdit) runUnifiedSearch(_searchEdit->text().trimmed());
		});

		auto *outer = new QVBoxLayout(this);
		outer->setContentsMargins(14, 4, 14, 10);
		outer->setSpacing(10);

		// Main 2-column Dotify Desktop layout: Left Sidebar (176px) + Right Stage
		auto *body = new QHBoxLayout();
		body->setSpacing(12);

		// --- LEFT SIDEBAR (Dotify-style navigation + Wave mini-card + Skin) ---
		auto *sidebar = new QFrame(this);
		sidebar->setObjectName(u"Sidebar"_q);
		sidebar->setFixedWidth(176);
		auto *sl = new QVBoxLayout(sidebar);
		sl->setContentsMargins(10, 12, 10, 10);
		sl->setSpacing(6);

		auto *brandRow = new QHBoxLayout();
		brandRow->setSpacing(6);
		auto *brandLbl = new QLabel(u"xogram"_q, sidebar);
		brandLbl->setObjectName(u"BrandTitle"_q);
		auto *badgeLbl = new QLabel(u"MUSIC"_q, sidebar);
		badgeLbl->setObjectName(u"BrandBadge"_q);
		brandRow->addWidget(brandLbl);
		brandRow->addWidget(badgeLbl);
		brandRow->addStretch(1);
		sl->addLayout(brandRow);

		_bgStatusLbl = new QLabel(u"○ Готов · фон активен"_q, sidebar);
		_bgStatusLbl->setObjectName(u"Muted"_q);
		sl->addWidget(_bgStatusLbl);
		sl->addSpacing(6);

		auto *navGroup = new QButtonGroup(this);
		navGroup->setExclusive(true);
		const QStringList tabNames = {
			u"🔍  Поиск и Волна"_q,
			u"👤  Артист"_q,
			u"☰  Плейлисты"_q,
			u"🎚  Эквалайзер"_q,
			u"⚙  Источники"_q,
		};
		for (int i = 0; i < tabNames.size(); ++i) {
			auto *btn = new QPushButton(tabNames[i], sidebar);
			btn->setObjectName(u"SideNav"_q);
			btn->setCheckable(true);
			navGroup->addButton(btn, i);
			connect(btn, &QPushButton::clicked, this, [=] { switchTab(i); });
			sl->addWidget(btn);
			_navBtns.push_back(btn);
		}
		sl->addStretch(1);

		// Sidebar Quick Wave Box
		auto *waveSide = new QFrame(sidebar);
		waveSide->setObjectName(u"WaveCard"_q);
		auto *wsl = new QVBoxLayout(waveSide);
		wsl->setContentsMargins(10, 9, 10, 9);
		wsl->setSpacing(5);
		auto *wsTitle = new QLabel(u"МОЯ ВОЛНА"_q, waveSide);
		wsTitle->setObjectName(u"Section"_q);
		_queueInfoLbl = new QLabel(u"Очередь: 0 треков"_q, waveSide);
		_queueInfoLbl->setObjectName(u"Muted"_q);
		auto *wsStart = new QPushButton(u"▶ Запустить волну"_q, waveSide);
		wsStart->setObjectName(u"AccentBtn"_q);
		connect(wsStart, &QPushButton::clicked, this, [=] { startPersonalWave(); });
		wsl->addWidget(wsTitle);
		wsl->addWidget(_queueInfoLbl);
		wsl->addWidget(wsStart);
		sl->addWidget(waveSide);

		auto *skinLbl = new QLabel(u"ТЕМА ПЛЕЕРА"_q, sidebar);
		skinLbl->setObjectName(u"Section"_q);
		sl->addWidget(skinLbl);
		_skinCombo = new QComboBox(sidebar);
		_skinCombo->addItems({ u"Dotify Dark"_q, u"Theme Sync"_q, u"Spotify Dark"_q, u"Liquid Glass"_q, u"Apple Blur"_q, u"Neon Cyber"_q });
		_skinCombo->setCurrentText(Current().eq.playerSkin);
		connect(_skinCombo, &QComboBox::currentTextChanged, this, [=](const QString &skin) {
			Current().eq.playerSkin = skin;
			Save();
			applySkin();
		});
		sl->addWidget(_skinCombo);
		body->addWidget(sidebar);

		// --- RIGHT STAGE (Ambient Hero + Stacked Pages) ---
		auto *stage = new QVBoxLayout();
		stage->setSpacing(10);
		_hero = new HeroVisualizerWidget(this);
		stage->addWidget(_hero);

		_stack = new QStackedWidget(this);
		_stack->addWidget(buildMainTab());
		_stack->addWidget(buildArtistTab());
		_stack->addWidget(buildPlaylistsTab());
		_stack->addWidget(buildEqTab());
		_stack->addWidget(buildServicesTab());
		stage->addWidget(_stack, 1);
		body->addLayout(stage, 1);
		outer->addLayout(body, 1);

		// --- BOTTOM DOTIFY DOCK PLAYER (68px: Now Playing + Center Transport/Seek + Quick Actions) ---
		auto *bar = new QFrame(this);
		bar->setObjectName(u"DockBar"_q);
		bar->setFixedHeight(68);
		auto *bl = new QHBoxLayout(bar);
		bl->setContentsMargins(12, 8, 12, 8);
		bl->setSpacing(10);

		// Left: Mini cover + Title/Artist + Lyrics + Dislike
		_dockCoverLbl = new QLabel(u"♫"_q, bar);
		_dockCoverLbl->setFixedSize(44, 44);
		_dockCoverLbl->setAlignment(Qt::AlignCenter);
		_dockCoverLbl->setStyleSheet(u"font-size: 18px; font-weight: 700; background: rgba(99,102,241,0.35); border-radius: 10px; color: #ffffff;"_q);
		bl->addWidget(_dockCoverLbl);

		auto *dockMeta = new QVBoxLayout();
		dockMeta->setSpacing(1);
		_dockTitleLbl = new QLabel(u"Нет трека"_q, bar);
		_dockTitleLbl->setStyleSheet(u"font-size: 12.5px; font-weight: 700;"_q);
		_dockTitleLbl->setMaximumWidth(175);
		_dockArtistLbl = new QLabel(u"Выбери трек или волну"_q, bar);
		_dockArtistLbl->setObjectName(u"Muted"_q);
		_dockArtistLbl->setMaximumWidth(175);
		dockMeta->addWidget(_dockTitleLbl);
		dockMeta->addWidget(_dockArtistLbl);
		bl->addLayout(dockMeta);

		auto *dockLyrBtn = new QPushButton(u"📜"_q, bar);
		dockLyrBtn->setObjectName(u"IconRound"_q);
		dockLyrBtn->setFixedSize(30, 30);
		dockLyrBtn->setToolTip(u"Текст песни (LRCLIB)"_q);
		connect(dockLyrBtn, &QPushButton::clicked, this, [=] { openLyricsForSelectedOrCurrent(); });
		bl->addWidget(dockLyrBtn);

		auto *dockDislikeBtn = new QPushButton(u"👎"_q, bar);
		dockDislikeBtn->setObjectName(u"IconRound"_q);
		dockDislikeBtn->setFixedSize(30, 30);
		dockDislikeBtn->setToolTip(u"Дизлайк: мгновенно убрать артиста из очереди"_q);
		connect(dockDislikeBtn, &QPushButton::clicked, this, [=] { dislikeCurrentTrack(); });
		bl->addWidget(dockDislikeBtn);

		// Center: Transport buttons + ClickSeekBar
		auto *centerCol = new QVBoxLayout();
		centerCol->setSpacing(2);
		auto *ctrlRow = new QHBoxLayout();
		ctrlRow->setSpacing(8);
		ctrlRow->addStretch(1);

		auto *prevBtn = new QPushButton(u"⏮"_q, bar);
		prevBtn->setObjectName(u"IconRound"_q);
		prevBtn->setFixedSize(30, 30);
		connect(prevBtn, &QPushButton::clicked, this, [=] { playPrevious(); });

		_playBtn = new QPushButton(u"▶"_q, bar);
		_playBtn->setObjectName(u"PlayCircle"_q);
		_playBtn->setFixedSize(36, 36);
		connect(_playBtn, &QPushButton::clicked, this, [=] { togglePlayPause(); });

		auto *nextBtn = new QPushButton(u"⏭"_q, bar);
		nextBtn->setObjectName(u"IconRound"_q);
		nextBtn->setFixedSize(30, 30);
		connect(nextBtn, &QPushButton::clicked, this, [=] { playNext(); });

		ctrlRow->addWidget(prevBtn);
		ctrlRow->addWidget(_playBtn);
		ctrlRow->addWidget(nextBtn);
		ctrlRow->addStretch(1);
		centerCol->addLayout(ctrlRow);

		auto *seekRow = new QHBoxLayout();
		seekRow->setSpacing(6);
		_posLbl = new QLabel(u"0:00"_q, bar);
		_posLbl->setObjectName(u"Muted"_q);
		_posLbl->setFixedWidth(34);
		_posLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

		_seekBar = new ClickSeekBar(bar, [=](double frac) {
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

		_durLbl = new QLabel(u"0:00"_q, bar);
		_durLbl->setObjectName(u"Muted"_q);
		_durLbl->setFixedWidth(34);
		seekRow->addWidget(_posLbl);
		seekRow->addWidget(_seekBar, 1);
		seekRow->addWidget(_durLbl);
		centerCol->addLayout(seekRow);
		bl->addLayout(centerCol, 1);

		// Right: Radio + Download + Pin Profile
		auto *dockRadioBtn = new QPushButton(u"📻"_q, bar);
		dockRadioBtn->setObjectName(u"IconRound"_q);
		dockRadioBtn->setFixedSize(32, 32);
		dockRadioBtn->setToolTip(u"Радио по текущему треку"_q);
		connect(dockRadioBtn, &QPushButton::clicked, this, [=] { startTrackRadioFromSelected(); });
		bl->addWidget(dockRadioBtn);

		auto *dlNowBtn = new QPushButton(u"⬇"_q, bar);
		dlNowBtn->setObjectName(u"IconRound"_q);
		dlNowBtn->setFixedSize(32, 32);
		dlNowBtn->setToolTip(u"Сохранить трек на диск"_q);
		connect(dlNowBtn, &QPushButton::clicked, this, [=] { downloadActiveTrack(); });
		bl->addWidget(dlNowBtn);

		auto *pinNowBtn = new QPushButton(u"★ Profile"_q, bar);
		pinNowBtn->setToolTip(u"Закрепить играющий трек в профиль Telegram"_q);
		connect(pinNowBtn, &QPushButton::clicked, this, [=] { pinActiveTrackToProfile(); });
		bl->addWidget(pinNowBtn);
		outer->addWidget(bar);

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

		// Adaptive timer: 33ms when visible, 250ms in background (0% UI repaint cost when closed!)
		_tickTimer.setInterval(33);
		connect(&_tickTimer, &QTimer::timeout, this, [=] { onTick(); });
		_tickTimer.start();

		if (!importXgplPath.isEmpty()) {
			importXgplAndOpen(importXgplPath, initialTab);
		}

		applySkin();
		refreshCombinedList();
		refreshPlaylists();
		syncEqUi();
		rebuildServicesUi();
		syncFromTelegramPlayer();
		switchTab(initialTab);
		searchTelegramMusic(QString());
		setMinimumHeight(610);
	}

	~MusicHubWidget() override {
		_tickTimer.stop();
		_localAudio.reset();
		if (_oauthServer) _oauthServer->close();
	}

	void onWindowShown() {
		_windowOpen = true;
		_tickTimer.setInterval(33);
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

	void applySkin() {
		const auto colors = ResolveSkinColors(Current().eq.playerSkin);
		setStyleSheet(HubStyleSheet(colors));
		_hero->setSkin(colors);
		_seekBar->setSkin(colors);
		if (_trackDelegate) _trackDelegate->setSkin(colors);
		if (_trackList) _trackList->viewport()->update();
		if (_artistTracksList) _artistTracksList->viewport()->update();
		if (_plTracksList) _plTracksList->viewport()->update();
	}

	void updateSidebarQueueInfo() {
		if (!_queueInfoLbl) return;
		if (_waveManager.isRadioActive()) {
			const int rem = int(_waveManager.upcomingCount());
			_queueInfoLbl->setText(u"Радио активно · %1 в очереди"_q.arg(rem));
		} else if (_waveActive && !_waveQueue.empty()) {
			_queueInfoLbl->setText(u"Микс · %1/%2"_q.arg(std::max(1, _wavePos + 1)).arg(_waveQueue.size()));
		} else {
			_queueInfoLbl->setText(u"Очередь: пусто"_q);
		}
	}

	void updateDockNowPlaying(const QString &title, const QString &artist, bool playing) {
		if (_dockTitleLbl) {
			_dockTitleLbl->setText(title.isEmpty() ? u"Нет трека"_q : title);
			_dockTitleLbl->setToolTip(title);
		}
		if (_dockArtistLbl) {
			_dockArtistLbl->setText(artist.isEmpty() ? u"Выбери трек или волну"_q : artist);
			_dockArtistLbl->setToolTip(artist);
		}
		if (_bgStatusLbl) {
			_bgStatusLbl->setText(playing ? u"● Играет (фон активен)"_q : u"○ На паузе"_q);
			_bgStatusLbl->setStyleSheet(playing
				? u"font-size: 10.5px; color: #22c55e; font-weight: 600;"_q
				: u"font-size: 10.5px; color: #8c95ad;"_q);
		}
	}

	void setDockCover(const QImage &img) {
		if (!_dockCoverLbl) return;
		if (img.isNull()) {
			_dockCoverLbl->setPixmap(QPixmap());
			_dockCoverLbl->setText(u"♫"_q);
			return;
		}
		QImage rounded(44, 44, QImage::Format_ARGB32_Premultiplied);
		rounded.fill(Qt::transparent);
		QPainter p(&rounded);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		QPainterPath clip;
		clip.addRoundedRect(QRectF(0, 0, 44, 44), 10, 10);
		p.setClipPath(clip);
		p.drawImage(QRect(0, 0, 44, 44), img.scaled(44, 44, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
		_dockCoverLbl->setText(QString());
		_dockCoverLbl->setPixmap(QPixmap::fromImage(rounded));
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
		_searchEdit->setObjectName(u"SearchBar"_q);
		_searchEdit->setFixedHeight(36);
		_searchEdit->setPlaceholderText(u"🔍  Поиск треков, артистов, альбомов или по тексту песни…"_q);
		connect(_searchEdit, &QLineEdit::textChanged, this, [=](const QString &txt) {
			if (txt.trimmed().isEmpty()) {
				_searchDebounceTimer.stop();
				runUnifiedSearch(QString());
			} else {
				_searchDebounceTimer.start();
			}
		});
		connect(_searchEdit, &QLineEdit::returnPressed, this, [=] {
			_searchDebounceTimer.stop();
			runUnifiedSearch(_searchEdit->text().trimmed());
		});

		auto *searchBtn = new QPushButton(u"Найти"_q, page);
		searchBtn->setObjectName(u"AccentBtn"_q);
		searchBtn->setFixedHeight(36);
		connect(searchBtn, &QPushButton::clicked, this, [=] {
			_searchDebounceTimer.stop();
			runUnifiedSearch(_searchEdit->text().trimmed());
		});

		auto *addFileBtn = new QPushButton(u"+ Файл"_q, page);
		addFileBtn->setFixedHeight(36);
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
		addDirBtn->setFixedHeight(36);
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

		// Unified Filter + Wave Strip (clean single-glance pill bar)
		auto *typeRow = new QHBoxLayout();
		typeRow->setSpacing(5);
		const std::vector<std::pair<QString, QString>> searchTabs = {
			{ u"Все"_q, u"all"_q }, { u"Треки"_q, u"tracks"_q }, { u"Артисты"_q, u"artists"_q },
			{ u"Альбомы"_q, u"albums"_q }, { u"Плейлисты"_q, u"playlists"_q }, { u"Текст"_q, u"lyrics"_q },
		};
		for (const auto &[lbl, st] : searchTabs) {
			auto *tb = new QPushButton(lbl, page);
			tb->setObjectName(u"WaveChip"_q);
			tb->setCheckable(true);
			tb->setChecked(st == u"all"_q);
			connect(tb, &QPushButton::clicked, this, [=, typeKey = st] {
				_searchType = typeKey;
				for (auto *b : _searchTypeChips) b->setChecked(b == tb);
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

		_moodCombo = new QComboBox(page);
		_moodCombo->addItems({ u"any"_q, u"chill"_q, u"energetic"_q, u"focus"_q, u"phonk"_q, u"sad"_q });
		_moodCombo->setCurrentText(Current().waveMood);
		_moodCombo->setToolTip(u"Настроение волны"_q);
		_moodCombo->setFixedWidth(92);
		connect(_moodCombo, &QComboBox::currentTextChanged, this, [=](const QString &m) {
			Current().waveMood = m; Save();
		});
		typeRow->addWidget(_moodCombo);

		_langCombo = new QComboBox(page);
		_langCombo->addItems({ u"any"_q, u"ru"_q, u"foreign"_q });
		_langCombo->setCurrentText(Current().waveLanguage);
		_langCombo->setToolTip(u"Язык волны (any / ru / foreign)"_q);
		_langCombo->setFixedWidth(78);
		connect(_langCombo, &QComboBox::currentTextChanged, this, [=](const QString &l) {
			Current().waveLanguage = l; Save();
		});
		typeRow->addWidget(_langCombo);
		lay->addLayout(typeRow);

		// TopResult Card (shown in "Все" tab when xogram-music-api returns a strong match)
		_topResultFrame = new QFrame(page);
		_topResultFrame->setObjectName(u"Card"_q);
		_topResultFrame->setVisible(false);
		auto *trl = new QHBoxLayout(_topResultFrame);
		trl->setContentsMargins(12, 8, 12, 8);
		trl->setSpacing(10);
		auto *trMeta = new QVBoxLayout();
		trMeta->setSpacing(1);
		_topResultTitle = new QLabel(u"Top Result"_q, _topResultFrame);
		_topResultTitle->setStyleSheet(u"font-size: 13.5px; font-weight: 700;"_q);
		_topResultSub = new QLabel(QString(), _topResultFrame);
		_topResultSub->setObjectName(u"Muted"_q);
		trMeta->addWidget(_topResultTitle);
		trMeta->addWidget(_topResultSub);
		trl->addLayout(trMeta, 1);
		_topResultActionBtn = new QPushButton(u"▶ Играть"_q, _topResultFrame);
		_topResultActionBtn->setObjectName(u"AccentBtn"_q);
		connect(_topResultActionBtn, &QPushButton::clicked, this, [=] { activateTopResult(); });
		trl->addWidget(_topResultActionBtn);
		lay->addWidget(_topResultFrame);

		_trackDelegate = new TrackRowDelegate(this);
		_trackList = new QListWidget(page);
		_trackList->setItemDelegate(_trackDelegate);
		_trackList->setMouseTracking(true);
		_trackList->setSpacing(2);
		_trackList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		_trackList->setTextElideMode(Qt::ElideRight);
		_trackList->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(_trackList, &QListWidget::customContextMenuRequested, this, [=](const QPoint &pos) {
			showTrackContextMenu(pos);
		});
		connect(_trackList, &QListWidget::itemDoubleClicked, this, [=] { playSelectedRow(); });
		lay->addWidget(_trackList, 1);

		// Clean compact action strip (all extra actions also live in Right-Click menu + Dock Bar!)
		auto *act = new QHBoxLayout();
		act->setSpacing(6);
		auto *playRowBtn = new QPushButton(u"▶ Играть"_q, page);
		playRowBtn->setObjectName(u"AccentBtn"_q);
		connect(playRowBtn, &QPushButton::clicked, this, [=] { playSelectedRow(); });

		auto *queueBtn = new QPushButton(u"+ Очередь"_q, page);
		queueBtn->setToolTip(u"Добавить в очередь вручную (защищено от дизлайка)"_q);
		connect(queueBtn, &QPushButton::clicked, this, [=] { enqueueSelectedRowManual(); });

		_explicitPreviewBtn = new QPushButton(u"▶ Превью 30с"_q, page);
		_explicitPreviewBtn->setVisible(false);
		_explicitPreviewBtn->setToolTip(u"Явный запуск 30-секундного превью (полная версия не найдена)"_q);
		connect(_explicitPreviewBtn, &QPushButton::clicked, this, [=] { playExplicitPreviewOnly(); });

		auto *artBtn = new QPushButton(u"👤 Артист"_q, page);
		connect(artBtn, &QPushButton::clicked, this, [=] { openArtistCardForSelectedRow(); });

		auto *toPlBtn = new QPushButton(u"+ Плейлист"_q, page);
		connect(toPlBtn, &QPushButton::clicked, this, [=] { addSelectedRowToPlaylist(); });

		_statusLbl = new QLabel(u"ПКМ по треку — все действия"_q, page);
		_statusLbl->setObjectName(u"Muted"_q);

		auto *delBtn = new QPushButton(u"🗑"_q, page);
		delBtn->setFixedWidth(34);
		delBtn->setToolTip(u"Удалить локальный трек из библиотеки"_q);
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
		act->addWidget(queueBtn);
		act->addWidget(_explicitPreviewBtn);
		act->addWidget(artBtn);
		act->addWidget(toPlBtn);
		act->addStretch(1);
		act->addWidget(_statusLbl);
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
		_artistTracksList->setItemDelegate(_trackDelegate);
		_artistTracksList->setMouseTracking(true);
		_artistTracksList->setSpacing(2);
		_artistTracksList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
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

		auto *smartImpBtn = new QPushButton(u"⚡ Smart Import (Server Review)"_q, leftCard);
		smartImpBtn->setObjectName(u"AccentBtn"_q);
		smartImpBtn->setToolTip(u"Импорт .m3u8/.pls/.json/.txt/.csv или URL через xogram-music-api с ручной проверкой (Review)"_q);
		connect(smartImpBtn, &QPushButton::clicked, this, [=] { startServerImportWizard(); });
		ll->addWidget(smartImpBtn);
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
		_plTracksList->setItemDelegate(_trackDelegate);
		_plTracksList->setMouseTracking(true);
		_plTracksList->setSpacing(2);
		_plTracksList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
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
		// Top Card: xogram-music-api backend + Telegram Music Channels for PlaybackResolver
		{
			auto *apiCard = new QFrame(_servicesHost);
			apiCard->setObjectName(u"Card"_q);
			auto *al = new QHBoxLayout(apiCard);
			al->setContentsMargins(12, 9, 12, 9);
			auto *info = new QVBoxLayout();
			info->setSpacing(2);
			auto *nm = new QLabel(u"xogram-music-api (Metadata, Lyrics, Import & Wave)"_q, apiCard);
			nm->setStyleSheet(u"font-size: 13px; font-weight: 700;"_q);
			const bool okApi = !Current().apiBaseUrl.isEmpty();
			auto *st = new QLabel(
				okApi
					? u"● %1  ·  TG channels: %2"_q.arg(Current().apiBaseUrl).arg(Current().tgMusicChannels.size())
					: u"○ Not configured (click Configure API…)"_q,
				apiCard);
			st->setStyleSheet(okApi ? u"color: #4ade80; font-size: 11px;"_q : u"color: #909bb2; font-size: 11px;"_q);
			info->addWidget(nm);
			info->addWidget(st);
			al->addLayout(info, 1);

			auto *chBtn = new QPushButton(u"📡 TG Channels…"_q, apiCard);
			connect(chBtn, &QPushButton::clicked, this, [=] { configureTgMusicChannels(); });
			al->addWidget(chBtn);

			auto *cfgBtn = new QPushButton(okApi ? u"Edit API…"_q : u"Configure API…"_q, apiCard);
			cfgBtn->setObjectName(u"AccentBtn"_q);
			connect(cfgBtn, &QPushButton::clicked, this, [=] { configureMusicApiBackend(); });
			al->addWidget(cfgBtn);
			_servicesLay->addWidget(apiCard);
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
		if (_apiResult.ok && !_apiResult.groups.empty()) {
			QStringList ps;
			for (const auto &g : _apiResult.groups) {
				if (g.status == u"unsupported"_q) continue;
				const QString tag = g.provider.left(3).toUpper();
				ps << (g.status == u"ok"_q ? u"%1:%2"_q.arg(tag).arg(g.trackCount) : u"%1:%2"_q.arg(tag, g.status));
			}
			if (!ps.isEmpty()) parts << (u"API["_q + ps.join(u" "_q) + u"]"_q);
		}
		if (!_scTracks.empty()) parts << u"%1 SC"_q.arg(_scTracks.size());
		if (!_ymTracks.empty()) parts << u"%1 YM"_q.arg(_ymTracks.size());
		if (!_audiusTracks.empty()) parts << u"%1 AU"_q.arg(_audiusTracks.size());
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
		const uint64_t gen = _api ? _api->nextSearchGeneration() : 0;
		_activeSearchGen = gen;

		searchTelegramMusic(query);
		if (!query.isEmpty()) {
			if (_api && _api->isConfigured()) {
				_statusLbl->setText(u"Searching API + TG…"_q);
				const auto weak = QPointer<MusicHubWidget>(this);
				_api->search(query, _searchType, 25, gen, [=](uint64_t rGen, ApiSearchResult res) {
					if (!weak || weak->_activeSearchGen != rGen) return;
					weak->_apiResult = std::move(res);
					weak->updateSearchStatus();
					weak->refreshCombinedList();
				});
			} else {
				_apiResult = {};
				searchPublicCatalog(query);
			}
			if (_searchType == u"all"_q || _searchType == u"tracks"_q) {
				searchAudius(query);
				if (!ServiceToken(u"soundcloud"_q).isEmpty()) searchSoundCloud(query);
				else _scTracks.clear();
				if (!ServiceToken(u"yandex"_q).isEmpty()) searchYandexMusic(query);
				else _ymTracks.clear();
			} else {
				_scTracks.clear();
				_ymTracks.clear();
				_audiusTracks.clear();
			}
		} else {
			if (_api) _api->abortActiveSearch();
			_apiResult = {};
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
				auto *it = new QListWidgetItem(weak->_artistTracksList);
				it->setText(u"%1 — %2"_q.arg(ct.artist, ct.title));
				it->setData(RoleTitle, ct.title);
				it->setData(RoleArtist, ct.album.isEmpty() ? ct.artist : ct.album);
				it->setData(RoleBadge, u"#%1"_q.arg(weak->_artistTopTracks.size() + 1));
				it->setData(RoleBadgeColor, QColor(0x63, 0x66, 0xf1));
				it->setData(RoleDuration, FormatSec(ct.durationSec));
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
				const QString &extra = QString()) {
			auto *it = new QListWidgetItem(_trackList);
			it->setText(u"[%1] %2 — %3"_q.arg(badge, artist, title));
			it->setData(RoleTitle, title);
			it->setData(RoleArtist, artist);
			it->setData(RoleBadge, badge);
			it->setData(RoleBadgeColor, badgeCol);
			it->setData(RoleDuration, dur);
			if (!extra.isEmpty()) it->setData(RoleSubtitleExtra, extra);
			if (!playingTitle.isEmpty() && title.toLower() == playingTitle) {
				it->setData(RoleIsPlaying, true);
			}
		};

		if (_searchType == u"artists"_q) {
			for (int i = 0; i < int(_apiResult.artists.size()); ++i) {
				const auto &a = _apiResult.artists[i];
				_rows.push_back({ UnifiedRow::Kind::ApiArtist, i });
				addRichRow(a.name, u"%1 фанатов · %2 альбомов"_q.arg(a.fans).arg(a.albums),
					u"ARTIST"_q, QColor(0x8b, 0x5c, 0xf6), QString());
			}
			_trackList->setUpdatesEnabled(true);
			return;
		}
		if (_searchType == u"albums"_q) {
			for (int i = 0; i < int(_apiResult.albums.size()); ++i) {
				const auto &al = _apiResult.albums[i];
				_rows.push_back({ UnifiedRow::Kind::ApiAlbum, i });
				addRichRow(al.title, al.artist, u"ALBUM"_q, QColor(0x06, 0xb6, 0xd4),
					u"%1 тр."_q.arg(al.trackCount));
			}
			_trackList->setUpdatesEnabled(true);
			return;
		}
		if (_searchType == u"playlists"_q) {
			for (int i = 0; i < int(_apiResult.playlists.size()); ++i) {
				const auto &pl = _apiResult.playlists[i];
				_rows.push_back({ UnifiedRow::Kind::ApiPlaylist, i });
				addRichRow(pl.title, pl.creator, u"PLAYLIST"_q, QColor(0x10, 0xb9, 0x81),
					u"%1 тр."_q.arg(pl.trackCount));
			}
			_trackList->setUpdatesEnabled(true);
			return;
		}
		if (_searchType == u"lyrics"_q) {
			for (int i = 0; i < int(_apiResult.merged.size()); ++i) {
				const auto &t = _apiResult.merged[i];
				_rows.push_back({ UnifiedRow::Kind::ApiTrack, i });
				const QString snip = t.lyricsSnippet.isEmpty() ? QString() : (u"“"_q + t.lyricsSnippet + u"”"_q);
				addRichRow(t.title, t.artists.join(u", "_q), u"LYRICS"_q, QColor(0xa8, 0x55, 0xf7),
					FormatSec(t.durationMs / 1000), snip);
			}
			_trackList->setUpdatesEnabled(true);
			return;
		}

		// "all" or "tracks": progressive merged list (Telegram full -> xogram-music-api ranked -> OAuth -> Local)
		for (int i = 0; i < int(_tgTracks.size()); ++i) {
			const auto &t = _tgTracks[i];
			_rows.push_back({ UnifiedRow::Kind::Telegram, i });
			addRichRow(t.title, t.artist, u"TG FULL"_q, QColor(0x2a, 0xab, 0xee), FormatSec(t.durationSec));
		}
		for (int i = 0; i < int(_apiResult.merged.size()); ++i) {
			const auto &t = _apiResult.merged[i];
			_rows.push_back({ UnifiedRow::Kind::ApiTrack, i });
			const QString badges = t.sourceBadges.isEmpty() ? u"META"_q : t.sourceBadges.join(u"/"_q);
			addRichRow(t.title, t.artists.join(u", "_q), badges, QColor(0x63, 0x66, 0xf1),
				FormatSec(t.durationMs / 1000), t.album);
		}
		for (int i = 0; i < int(_scTracks.size()); ++i) {
			const auto &c = _scTracks[i];
			_rows.push_back({ UnifiedRow::Kind::SoundCloud, i });
			addRichRow(c.title, c.artist, u"SC FULL"_q, SourceColor(TrackSource::SoundCloud), FormatSec(c.durationSec));
		}
		for (int i = 0; i < int(_ymTracks.size()); ++i) {
			const auto &c = _ymTracks[i];
			_rows.push_back({ UnifiedRow::Kind::Yandex, i });
			addRichRow(c.title, c.artist, u"YM FULL"_q, SourceColor(TrackSource::YandexMusic), FormatSec(c.durationSec));
		}
		for (int i = 0; i < int(_audiusTracks.size()); ++i) {
			const auto &c = _audiusTracks[i];
			_rows.push_back({ UnifiedRow::Kind::Audius, i });
			addRichRow(c.title, c.artist, u"AUDIUS"_q, SourceColor(TrackSource::Audius), FormatSec(c.durationSec));
		}
		if (!_apiResult.ok) {
			for (int i = 0; i < int(_catalogTracks.size()); ++i) {
				const auto &c = _catalogTracks[i];
				_rows.push_back({ UnifiedRow::Kind::Catalog, i });
				addRichRow(c.title, c.artist, u"CATALOG"_q, QColor(0x8b, 0x5c, 0xf6), FormatSec(c.durationSec), c.album);
			}
		}
		const auto &lib = Current().library;
		for (int i = 0; i < int(lib.size()); ++i) {
			const auto &t = lib[i];
			if (!q.isEmpty() && !t.title.toLower().contains(q) && !t.artist.toLower().contains(q)) continue;
			_rows.push_back({ UnifiedRow::Kind::Local, i });
			addRichRow(t.title, t.artist, SourceBadge(t.source), SourceColor(t.source), FormatSec(t.durationSec));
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
		_playBtn->setText(_tgPlaying ? u"⏸"_q : u"▶"_q);
		_hero->setTrackMeta(title, artist, u"TG LIVE · EQ"_q, QColor(0x2a, 0xab, 0xee));
		updateDockNowPlaying(title, artist, _tgPlaying);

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

	void resolveAndPlayCanonicalTrack(const CanonicalTrackMeta &meta, bool preloadOnly = false) {
		if (!preloadOnly) {
			++_streamGen;
			_preloadedNextKey.clear();
			_activeCanonical = meta;
			if (_explicitPreviewBtn) _explicitPreviewBtn->setVisible(false);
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

			auto trySC = [weak, meta, cacheKey, qStr, scCid, sGen, preloadOnly]() {
				if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
				if (scCid.isEmpty() || qStr.trimmed().isEmpty()) {
					if (!preloadOnly) weak->reportFullTrackNotFound(meta);
					return;
				}
				QUrl url(u"https://api-v2.soundcloud.com/search/tracks"_q);
				QUrlQuery uq;
				uq.addQueryItem(u"q"_q, qStr);
				uq.addQueryItem(u"limit"_q, u"15"_q);
				uq.addQueryItem(u"access"_q, u"playable"_q);
				uq.addQueryItem(u"client_id"_q, scCid);
				url.setQuery(uq);
				auto *rep = weak->_net->get(makeSoundCloudRequest(url));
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
							});
							return;
						}
					}
					if (!preloadOnly) weak->reportFullTrackNotFound(meta);
				});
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
			if (img.loadFromData(rep->readAll())) {
				weak->_hero->setCover(img);
				weak->setDockCover(img);
			}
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
		} else if (row.kind == UnifiedRow::Kind::ApiTrack && row.index < int(_apiResult.merged.size())) {
			resolveAndPlayCanonicalTrack(_apiResult.merged[row.index], false);
		} else if (row.kind == UnifiedRow::Kind::ApiArtist && row.index < int(_apiResult.artists.size())) {
			loadArtistByName(_apiResult.artists[row.index].name);
		} else if (row.kind == UnifiedRow::Kind::ApiAlbum && row.index < int(_apiResult.albums.size())) {
			const auto &al = _apiResult.albums[row.index];
			_searchType = u"tracks"_q;
			_searchEdit->setText(al.artist + u" "_q + al.title);
			runUnifiedSearch(_searchEdit->text());
		} else if (row.kind == UnifiedRow::Kind::ApiPlaylist && row.index < int(_apiResult.playlists.size())) {
			const auto &pl = _apiResult.playlists[row.index];
			if (!pl.publicUrl.isEmpty()) importDeezerPlaylistUrl(pl.publicUrl);
		} else if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
			playSoundCloudTrack(_scTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
			playYandexTrack(_ymTracks[row.index]);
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
			if (row.kind == UnifiedRow::Kind::ApiTrack && row.index < int(_apiResult.merged.size())) {
				return _apiResult.merged[row.index];
			}
			if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
				m.provider = u"telegram"_q;
				m.title = _tgTracks[row.index].title;
				m.artists = { _tgTracks[row.index].artist };
				m.durationMs = _tgTracks[row.index].durationSec * 1000;
				return m;
			}
			if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
				m.provider = u"soundcloud"_q; m.externalId = _scTracks[row.index].id;
				m.title = _scTracks[row.index].title; m.artists = { _scTracks[row.index].artist };
				m.durationMs = _scTracks[row.index].durationSec * 1000;
				return m;
			}
			if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
				m.provider = u"yandex"_q; m.externalId = _ymTracks[row.index].id;
				m.title = _ymTracks[row.index].title; m.artists = { _ymTracks[row.index].artist };
				m.durationMs = _ymTracks[row.index].durationSec * 1000;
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

	void startPersonalWave() {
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

		if (_statusLbl) _statusLbl->setText(u"🌊 Собираем Мою волну…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);
		_api->requestWave(body, [=](ApiWaveResult res) {
			if (!weak) return;
			if (!res.ok || res.tracks.empty()) {
				ShowToast(u"Волна не вернула треков — запускаем локальный микс."_q);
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
			ShowToast(u"🌊 Моя волна: %1 треков (%2)"_q.arg(weak->_waveManager.items().size()).arg(res.sources.join(u", "_q)));
			if (const auto *cur = weak->_waveManager.current()) {
				weak->resolveAndPlayCanonicalTrack(cur->meta, false);
			}
		});
	}

	void startTrackRadioFromSelected() {
		const auto seed = canonicalForSelectedRow();
		if (seed.title.isEmpty()) {
			ShowToast(u"Выбери трек для запуска радио."_q);
			return;
		}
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

		if (_statusLbl) _statusLbl->setText(u"📻 Подбираем радио…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);
		_api->requestWave(body, [=](ApiWaveResult res) {
			if (!weak) return;
			if (!res.ok || res.tracks.empty()) {
				ShowToast(u"Похожие треки не найдены."_q);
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
			ShowToast(u"📻 Радио по «%1»: %2 треков"_q.arg(seed.title).arg(weak->_waveManager.items().size()));
			if (const auto *cur = weak->_waveManager.current()) {
				weak->resolveAndPlayCanonicalTrack(cur->meta, false);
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
		ShowToast(u"👎 Дизлайк: убрано %1 треков артиста из очереди (ручные сохранены)"_q.arg(dropped));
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

	void openLyricsForSelectedOrCurrent() {
		if (!_api || !_api->isConfigured()) {
			ShowToast(u"Configure xogram-music-api in Services tab for LRCLIB lyrics."_q);
			return;
		}
		const auto m = canonicalForSelectedRow();
		if (m.title.isEmpty()) {
			ShowToast(u"Выбери или включи трек для поиска текста."_q);
			return;
		}
		const QString artist = m.artists.isEmpty() ? QString() : m.artists.first();
		ShowToast(u"📜 Ищем текст LRCLIB…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);
		_api->getLyrics(artist, m.title, m.album, m.durationMs / 1000, [=](ApiLyricsResult res) {
			if (!weak) return;
			if (!res.ok || !res.found) {
				ShowToast(u"Текст песни не найден в LRCLIB."_q);
				return;
			}
			auto *dlg = new QDialog(weak);
			dlg->setAttribute(Qt::WA_DeleteOnClose);
			dlg->setWindowTitle(u"📜 %1 — %2"_q.arg(res.artistName, res.trackName));
			dlg->resize(520, 460);
			auto *dl = new QVBoxLayout(dlg);
			auto *edit = new QPlainTextEdit(dlg);
			edit->setReadOnly(true);
			edit->setPlainText(res.syncedLyrics.isEmpty() ? res.plainLyrics : res.syncedLyrics);
			dl->addWidget(edit);
			dlg->show();
		});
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
			if (row.kind == UnifiedRow::Kind::ApiArtist && row.index < int(_apiResult.artists.size())) {
				loadArtistByName(_apiResult.artists[row.index].name);
				return;
			}
			if (row.kind == UnifiedRow::Kind::ApiAlbum && row.index < int(_apiResult.albums.size())) {
				loadArtistByName(_apiResult.albums[row.index].artist);
				return;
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
		updateSidebarQueueInfo();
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
		// Switch mode BEFORE pausing Telegram player so Telegram's pause update never steals _mode back!
		_mode = Mode::LocalEq;
		_tgPlaying = false;
		::Media::Player::instance()->pause(AudioMsgId::Type::Song);
		_currentLocalTrack = t;
		_localAudio.reset();
		_localPlaying = false;
		_startOffsetSec = std::max(0.0, startSec);
		_currentPosSec = _startOffsetSec;
		_hero->setTrackMeta(t.title, t.artist, SourceBadge(t.source), SourceColor(t.source));
		updateDockNowPlaying(t.title, t.artist, true);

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
					weak->updateDockNowPlaying(t.title, t.artist, false);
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
				weak->_posLbl->setText(FormatSec(int(std::floor(weak->_startOffsetSec))));
				weak->_durLbl->setText(FormatSec(int(std::round(weak->_totalDurSec))));
				if (weak->_totalDurSec > 0.2) {
					weak->_seekBar->setProgress(weak->_startOffsetSec / weak->_totalDurSec);
				}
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
			_playBtn->setText(u"▶"_q);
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

		if (_mode == Mode::TelegramLive) {
			if (!_tgPlaying) return; // 0% CPU when paused!
			if (uiVisible) {
				_hero->setSpectrum(CurrentLiveSpectrum(), true);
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
		if (!_localPlaying) return;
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
			auto *it = new QListWidgetItem(_plTracksList);
			it->setText(u"[%1] %2 — %3"_q.arg(SourceBadge(t.source), t.artist, t.title));
			it->setData(RoleTitle, t.title);
			it->setData(RoleArtist, t.artist);
			it->setData(RoleBadge, SourceBadge(t.source));
			it->setData(RoleBadgeColor, SourceColor(t.source));
			it->setData(RoleDuration, t.durationSec > 0 ? FormatSec(t.durationSec) : QString());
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
	TrackRowDelegate *_trackDelegate = nullptr;
	std::vector<QPushButton*> _navBtns;
	QComboBox *_skinCombo = nullptr;
	QLabel *_bgStatusLbl = nullptr;
	QLabel *_queueInfoLbl = nullptr;
	QLabel *_dockCoverLbl = nullptr;
	QLabel *_dockTitleLbl = nullptr;
	QLabel *_dockArtistLbl = nullptr;
	QStackedWidget *_stack = nullptr;
	bool _updating = false;
	bool _windowOpen = true;

	// Discover tab
	QLineEdit *_searchEdit = nullptr;
	QLabel *_statusLbl = nullptr;
	QTimer _searchDebounceTimer;
	QString _searchType = u"all"_q;
	uint64_t _activeSearchGen = 0;
	std::vector<QPushButton*> _searchTypeChips;
	QComboBox *_moodCombo = nullptr;
	QComboBox *_langCombo = nullptr;
	QFrame *_topResultFrame = nullptr;
	QLabel *_topResultTitle = nullptr;
	QLabel *_topResultSub = nullptr;
	QPushButton *_topResultActionBtn = nullptr;
	QPushButton *_explicitPreviewBtn = nullptr;
	CanonicalTrackMeta _lastUnresolvedPreviewTrack;
	CanonicalTrackMeta _activeCanonical;
	MusicApiClient *_api = nullptr;
	ApiSearchResult _apiResult;
	WaveQueueManager _waveManager;
	bool _waveRefillInFlight = false;
	QString _preloadedNextKey;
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

// Persistent singleton hub: lives across window open/close so music, EQ, preloading,
// and Wave/Radio auto-advance keep playing seamlessly in the background!
QPointer<MusicHubWidget> gPersistentHub;

class PersistentHubHost final : public Ui::RpWidget {
public:
	PersistentHubHost(QWidget *parent, int initialTab, const QString &importXgplPath)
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
		gPersistentHub->setParent(this);
		lay->addWidget(gPersistentHub);
		gPersistentHub->show();
		gPersistentHub->onWindowShown();
		setMinimumHeight(620);
	}

	~PersistentHubHost() override {
		if (gPersistentHub && gPersistentHub->parentWidget() == this) {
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
		box->setWidth(920);
		box->setTitle(rpl::single(u"xogram Music"_q));
		box->addRow(
			object_ptr<PersistentHubHost>(box, initialTab, importXgplPath),
			QMargins(0, 0, 0, 0));
		box->addButton(rpl::single(u"Свернуть в фон"_q), [=] {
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
