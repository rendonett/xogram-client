// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtCore/QRect>
#include <QtCore/QString>
#include <QtGui/QColor>
#include <QtGui/QImage>

#include <array>
#include <memory>

class HistoryItem;
class QPainter;
class QWidget;

namespace Ui {
class PopupMenu;
class Show;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Xogram::Music {

// Opens the standalone "xogram Music" player window
// (tab 0 = Home/Search, 1 = Artist, 2 = Playlists, 3 = Appearance/Themes, 4 = EQ & FX, 5 = Services).
void OpenPlayer(
	std::shared_ptr<Ui::Show> show = nullptr,
	int initialTab = 0,
	const QString &importXgplPath = QString());

// Picks any track from xogram Music (Likes, Offline Cache, Library, Synced Playlists, or live online search)
// and resolves/caches it to a local audio file for Telegram 7.5.3 Story Music editor!
struct StoryPickedTrack {
	QString filePath;
	QString title;
	QString artist;
	QImage cover;
	int durationSec = 0;
};
void OpenStoryTrackPicker(
	QWidget *parent,
	Fn<void(StoryPickedTrack)> onPicked);

// Adds "Open / Import xogram Playlist (.xgpl)" in message context menu when a message
// carries a .xgpl shared playlist file.
void FillMessageMenu(
	not_null<Ui::PopupMenu*> menu,
	not_null<HistoryItem*> item);

// ============================================================================
// Bidirectional Bridge: Telegram's Top Player Bar <-> xogram Music Hub
// Lets users control SoundCloud/VK/Yandex/Wave/Local tracks directly from
// Telegram's top bar after minimizing xogram Music!
// ============================================================================
struct ExternalPlaybackState {
	bool active = false;
	bool playing = false;
	bool loading = false;
	QString title;
	QString artist;
	QString loadingText;
	QString sourceBadge;
	QString qualityLabel;
	double positionSec = 0.0;
	double durationSec = 0.0;
	QColor accentColor;
	std::array<float, 24> spectrum{};
};

[[nodiscard]] ExternalPlaybackState CurrentExternalPlayback();
[[nodiscard]] rpl::producer<> ExternalPlaybackUpdates();
[[nodiscard]] rpl::producer<> ThemeSettingsUpdates();

void ControlExternalTogglePlayPause();
void ControlExternalNext();
void ControlExternalPrevious();
void ControlExternalSeek(double progress01);
void ControlExternalStopAndClose();

// Tears down the persistent MusicHubWidget while Media::Audio / OpenAL is still alive.
void Shutdown();

// Renders the theme-styled live audio visualization inside Telegram's top player bar
// (and inside the live preview strip in xogram Music's Appearance tab).
void PaintTopBarVisualization(
	QPainter &p,
	const QRect &rect,
	double progress01,
	bool playing,
	bool loading,
	double phase,
	const std::array<float, 24> &spectrum,
	const QColor &baseBg,
	const QColor &coverAccent = QColor());

} // namespace Xogram::Music
