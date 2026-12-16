// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "xogram/music/music_engine.h"

#include <QtCore/QByteArray>
#include <QtCore/QJsonValue>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <functional>
#include <vector>

class QNetworkAccessManager;

namespace Xogram::Music {

struct BrowserProfileInfo {
	QString id;           // Stable key, e.g. "zen:29gaz3uu.Default (release)"
	QString browserName;  // Human name: "Zen Browser", "Firefox", "Google Chrome", ...
	QString profileName;  // Profile folder/name
	QString family;       // "gecko" | "chromium"
	QString ytDlpBrowser; // yt-dlp --cookies-from-browser identifier (when supported)
	QString cookieDbPath; // Full path to cookies.sqlite (Gecko) or Cookies (Chromium)
	QString displayLabel; // e.g. "Zen Browser — Default (release)"
	qint64 lastModified = 0;
};

struct BrowserCookie {
	QString host;
	QString path;
	QString name;
	QString value;
	bool secure = false;
	qint64 expiry = 0;
};

struct SyncedCollection {
	QString id;
	QString name;
	bool isLikes = false;
	TrackSource source = TrackSource::WebLink;
	std::vector<MusicTrack> tracks;
};

struct SyncResult {
	bool ok = false;
	QString platformId;   // "vk", "yandex", "youtube", "soundcloud", "spotify"
	QString accountName;
	QString cookieHeader; // Verified session cookies (kept locally in library.json only)
	QString error;
	std::vector<SyncedCollection> collections;

	[[nodiscard]] int totalTracks() const {
		int total = 0;
		for (const auto &c : collections) total += int(c.tracks.size());
		return total;
	}
};

// Auto-detects all installed desktop browsers (Zen, Firefox, LibreWolf, Floorp, Waterfox,
// Chrome, Chromium, Brave, Vivaldi, Edge, Opera, Yandex Browser) sorted by most recently active.
[[nodiscard]] std::vector<BrowserProfileInfo> DetectInstalledBrowsers();

// Domain suffixes associated with each supported music platform.
[[nodiscard]] QStringList PlatformCookieDomains(const QString &platformId);

// Lock-safe SQLite reader for Gecko browsers (Zen, Firefox, LibreWolf, Floorp, Waterfox).
// Copies cookies.sqlite (+WAL/SHM) to an auto-cleaned temporary directory before reading.
[[nodiscard]] std::vector<BrowserCookie> ReadGeckoCookies(
	const QString &sqlitePath,
	const QStringList &domainSuffixes);

// Standard Netscape cookies.txt parser (works for any browser export).
[[nodiscard]] std::vector<BrowserCookie> ParseNetscapeCookiesFile(
	const QString &filePath,
	const QStringList &domainSuffixes);

[[nodiscard]] QString BuildCookieHeader(const std::vector<BrowserCookie> &cookies);
[[nodiscard]] QString ExtractCookieFromHeader(const QString &cookieHeader, const QString &name);
[[nodiscard]] QString ComputeYoutubeSapisidHash(
	const QString &sapisid,
	const QString &origin = QStringLiteral("https://music.youtube.com"),
	qint64 unixSecondsOverride = 0);

// Pure response parsers (exposed for unit testing and shared between C++ sync paths).
void ParseVkAudioJson(const QJsonValue &root, SyncResult &out);
void ParseVkMobileHtml(
	const QString &html,
	QStringList &discoveredPlaylistUrls,
	QString &ownerIdOut,
	SyncResult &out);
void ParseYandexLibraryJson(
	const QByteArray &jsonBytes,
	const QString &collectionName,
	bool isLikes,
	SyncResult &out);
void ParseYoutubeBrowseJson(
	const QByteArray &jsonBytes,
	const QString &collectionName,
	bool isLikes,
	QStringList &discoveredPlaylistBrowseIds,
	SyncResult &out);
void ParseSoundCloudTracksJson(
	const QByteArray &jsonBytes,
	const QString &collectionName,
	bool isLikes,
	SyncResult &out);
void ParseYtDlpFlatPlaylistJson(
	const QByteArray &jsonBytes,
	const QString &platformId,
	const QString &fallbackName,
	bool isLikes,
	SyncResult &out);

// Direct cookie-authenticated background sync pipelines (zero DRM bypass, user's own session cookies).
void SyncPlatformWithCookieHeader(
	QNetworkAccessManager *net,
	const QString &platformId,
	const QString &cookieHeader,
	const QString &soundCloudClientId,
	std::function<void(SyncResult)> onDone);

// Full paginated public SoundCloud profile import (likes + owned playlists + liked playlists + stub hydration).
void SyncSoundCloudPublicProfile(
	QNetworkAccessManager *net,
	const QString &profileUrlOrName,
	const QString &soundCloudClientId,
	std::function<void(SyncResult)> onDone);

// Chromium-family fallback via yt-dlp --cookies-from-browser (YT Music & SoundCloud).
void SyncPlatformWithYtDlpBrowser(
	QObject *context,
	const QString &ytDlpPath,
	const BrowserProfileInfo &browser,
	const QString &platformId,
	std::function<void(SyncResult)> onDone);

// Document-start passive fetch/XHR + React Fiber + Shadow DOM interceptor script for Webview::Window.
[[nodiscard]] QByteArray BuildWebviewSyncScript(const QString &platformId);

} // namespace Xogram::Music
