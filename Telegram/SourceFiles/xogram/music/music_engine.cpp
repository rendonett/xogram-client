// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/music/music_engine.h"

#include "core/application.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtCore/QTextStream>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

namespace Xogram::Music {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr std::array<double, 10> kBandFreqs = {
	32.0, 64.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0
};

[[nodiscard]] QString MusicDir() {
	const auto dir = cWorkingDir() + u"xogram/music"_q;
	QDir().mkpath(dir);
	return dir;
}

[[nodiscard]] QString ConfigPath() {
	return MusicDir() + u"/library.json"_q;
}

[[nodiscard]] QJsonObject SerializeTrack(const MusicTrack &t) {
	QJsonObject o;
	o[u"id"_q] = t.id;
	o[u"title"_q] = t.title;
	o[u"artist"_q] = t.artist;
	o[u"album"_q] = t.album;
	o[u"durationSec"_q] = t.durationSec;
	o[u"source"_q] = int(t.source);
	o[u"localPath"_q] = t.localPath;
	o[u"externalUrl"_q] = t.externalUrl;
	o[u"coverPath"_q] = t.coverPath;
	if (!t.coverUrl.isEmpty()) o[u"coverUrl"_q] = t.coverUrl;
	if (!t.artistId.isEmpty()) o[u"artistId"_q] = t.artistId;
	if (!t.providerTrackId.isEmpty()) o[u"providerTrackId"_q] = t.providerTrackId;
	return o;
}

[[nodiscard]] MusicTrack DeserializeTrack(const QJsonObject &o) {
	MusicTrack t;
	t.id = o[u"id"_q].toString();
	if (t.id.isEmpty()) t.id = u"trk_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
	t.title = o[u"title"_q].toString(u"Untitled Track"_q);
	t.artist = o[u"artist"_q].toString(u"Unknown Artist"_q);
	t.album = o[u"album"_q].toString();
	t.durationSec = std::max(0, o[u"durationSec"_q].toInt(0));
	t.source = TrackSource(std::clamp(o[u"source"_q].toInt(0), 0, 8));
	t.localPath = o[u"localPath"_q].toString();
	t.externalUrl = o[u"externalUrl"_q].toString();
	t.coverPath = o[u"coverPath"_q].toString();
	t.coverUrl = o[u"coverUrl"_q].toString();
	t.artistId = o[u"artistId"_q].toString();
	t.providerTrackId = o[u"providerTrackId"_q].toString();
	return t;
}

[[nodiscard]] QJsonObject SerializePlaylist(const MusicPlaylist &pl, bool portable) {
	QJsonObject o;
	o[u"id"_q] = pl.id;
	o[u"name"_q] = pl.name;
	o[u"description"_q] = pl.description;
	o[u"author"_q] = pl.author;
	o[u"accentColor"_q] = pl.accentColor.name();
	if (!pl.coverBase64.isEmpty()) o[u"coverBase64"_q] = pl.coverBase64;
	QJsonArray arr;
	for (const auto &t : pl.tracks) {
		auto to = SerializeTrack(t);
		if (portable) {
			// Keep portable fields without leaking local machine paths when sharing
			to.remove(u"localPath"_q);
			to.remove(u"coverPath"_q);
		}
		arr.push_back(to);
	}
	o[u"tracks"_q] = arr;
	return o;
}

[[nodiscard]] MusicPlaylist DeserializePlaylist(const QJsonObject &o) {
	MusicPlaylist pl;
	pl.id = o[u"id"_q].toString();
	if (pl.id.isEmpty()) pl.id = u"pl_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
	pl.name = o[u"name"_q].toString(u"xogram Playlist"_q);
	pl.description = o[u"description"_q].toString();
	pl.author = o[u"author"_q].toString(u"xogram user"_q);
	const QColor c(o[u"accentColor"_q].toString());
	if (c.isValid()) pl.accentColor = c;
	pl.coverBase64 = o[u"coverBase64"_q].toString();
	for (const auto &v : o[u"tracks"_q].toArray()) {
		pl.tracks.push_back(DeserializeTrack(v.toObject()));
	}
	return pl;
}

[[nodiscard]] std::vector<ServiceConnection> DefaultServices() {
	return {
		{ u"telegram"_q, u"Telegram Music & Profile"_q, u"https://telegram.org"_q, true, u"Connected (Active Session)"_q, QString() },
		{ u"spotify"_q, u"Spotify (Official Web API)"_q, u"https://accounts.spotify.com/"_q, false, QString(), QString() },
		{ u"vk"_q, u"VK Music (VK ID OAuth)"_q, u"https://id.vk.com/"_q, false, QString(), QString() },
		{ u"yandex"_q, u"Yandex Music (Yandex OAuth)"_q, u"https://oauth.yandex.ru/"_q, false, QString(), QString() },
		{ u"soundcloud"_q, u"SoundCloud (Official API)"_q, u"https://soundcloud.com/connect"_q, false, QString(), QString() },
		{ u"youtube"_q, u"YouTube Music (Google OAuth)"_q, u"https://accounts.google.com/"_q, false, QString(), QString() },
	};
}

struct State {
	MusicSettings settings;
	bool loaded = false;
};

State &S() {
	static State s;
	return s;
}

void EnsureLoaded() {
	auto &st = S();
	if (st.loaded) return;
	st.loaded = true;
	st.settings.services = DefaultServices();

	QFile f(ConfigPath());
	if (!f.open(QIODevice::ReadOnly)) return;
	const auto doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isObject()) return;
	const auto o = doc.object();

	for (const auto &v : o[u"library"_q].toArray()) {
		st.settings.library.push_back(DeserializeTrack(v.toObject()));
	}
	for (const auto &v : o[u"vkLibrary"_q].toArray()) {
		auto t = DeserializeTrack(v.toObject());
		t.source = TrackSource::VkMusic;
		st.settings.vkLibrary.push_back(std::move(t));
	}
	for (const auto &v : o[u"likedTracks"_q].toArray()) {
		st.settings.likedTracks.push_back(DeserializeTrack(v.toObject()));
	}
	for (const auto &v : o[u"playlists"_q].toArray()) {
		st.settings.playlists.push_back(DeserializePlaylist(v.toObject()));
	}
	if (o.contains(u"services"_q)) {
		const auto arr = o[u"services"_q].toArray();
		for (const auto &v : arr) {
			const auto so = v.toObject();
			const auto id = so[u"id"_q].toString();
			for (auto &svc : st.settings.services) {
				if (svc.id == id && id != u"telegram"_q) {
					svc.connected = so[u"connected"_q].toBool(false);
					svc.accountLabel = so[u"accountLabel"_q].toString();
					svc.token = so[u"token"_q].toString();
					svc.cookieHeader = so[u"cookieHeader"_q].toString();
				}
			}
		}
	}
	if (o.contains(u"eq"_q)) {
		const auto eo = o[u"eq"_q].toObject();
		auto &eq = st.settings.eq;
		eq.enabled = eo[u"enabled"_q].toBool(true);
		eq.presetName = eo[u"presetName"_q].toString(u"Flat"_q);
		const auto ga = eo[u"gainsDb"_q].toArray();
		for (int i = 0; i < 10 && i < ga.size(); ++i) {
			eq.gainsDb[i] = std::clamp(ga[i].toDouble(0.0), -12.0, 12.0);
		}
		eq.speedRatio = std::clamp(eo[u"speedRatio"_q].toDouble(1.0), 0.75, 1.35);
		eq.reverbMix = std::clamp(eo[u"reverbMix"_q].toInt(0), 0, 100);
		eq.bassBoost = std::clamp(eo[u"bassBoost"_q].toInt(0), 0, 100);
		eq.spatial8D = eo[u"spatial8D"_q].toBool(false);
		eq.volumePct = std::clamp(eo[u"volumePct"_q].toInt(85), 0, 100);
		eq.visualizer = VisualizerStyle(std::clamp(eo[u"visualizer"_q].toInt(0), 0, 4));
		eq.playerSkin = eo[u"playerSkin"_q].toString(u"Theme Sync"_q);
	}
	if (o.contains(u"theme"_q)) {
		const auto to = o[u"theme"_q].toObject();
		auto &th = st.settings.theme;
		th.themeId = to[u"themeId"_q].toString(u"obsidian_dot"_q);
		th.syncWithXogramTheme = to[u"syncWithXogramTheme"_q].toBool(false);
		th.dynamicCoverColor = to[u"dynamicCoverColor"_q].toBool(true);
		th.useCustomAccent = to[u"useCustomAccent"_q].toBool(false);
		const QColor ca(to[u"customAccent"_q].toString());
		if (ca.isValid()) th.customAccent = ca;
		th.heroEffect = to[u"heroEffect"_q].toString(u"auto"_q);
		th.topBarViz = to[u"topBarViz"_q].toString(u"dot_matrix"_q);
		th.topBarVizOpacity = std::clamp(to[u"topBarVizOpacity"_q].toInt(85), 20, 100);
		th.glowIntensity = std::clamp(to[u"glowIntensity"_q].toInt(75), 0, 100);
		th.cornerRadius = std::clamp(to[u"cornerRadius"_q].toInt(14), 4, 24);
		th.blurIntensity = std::clamp(to[u"blurIntensity"_q].toInt(75), 0, 100);
		th.ambientParticles = to[u"ambientParticles"_q].toBool(true);
		th.beatPulse = to[u"beatPulse"_q].toBool(true);
		th.hoverShimmer = to[u"hoverShimmer"_q].toBool(true);
		th.dockPosition = to[u"dockPosition"_q].toString(u"bottom"_q);
		th.railPosition = to[u"railPosition"_q].toString(u"left"_q);
		th.showHeroBanner = to[u"showHeroBanner"_q].toBool(true);
		th.rowDensity = to[u"rowDensity"_q].toString(u"normal"_q);
		th.dockStyle = to[u"dockStyle"_q].toString(u"glass"_q);
		th.fontFamily = to[u"fontFamily"_q].toString().trimmed();
		th.fontScalePct = std::clamp(to[u"fontScalePct"_q].toInt(100), 85, 120);
		th.animSpeed = to[u"animSpeed"_q].toString(u"normal"_q);
	}
	st.settings.apiBaseUrl = o[u"apiBaseUrl"_q].toString().trimmed();
	st.settings.apiKey = o[u"apiKey"_q].toString().trimmed();
	st.settings.waveMood = o[u"waveMood"_q].toString(u"any"_q);
	st.settings.waveLanguage = o[u"waveLanguage"_q].toString(u"any"_q);
	st.settings.cacheLikedTracksOffline = o[u"cacheLikedTracksOffline"_q].toBool(false);
	for (const auto &pv : o[u"searchPlatforms"_q].toArray()) {
		const auto p = pv.toString().trimmed();
		if (!p.isEmpty()) st.settings.searchPlatforms << p;
	}
	for (const auto &pv : o[u"wavePlatforms"_q].toArray()) {
		const auto p = pv.toString().trimmed();
		if (!p.isEmpty()) st.settings.wavePlatforms << p;
	}
	st.settings.proxyMode = o[u"proxyMode"_q].toString(u"auto"_q);
	st.settings.customProxyUrl = o[u"customProxyUrl"_q].toString().trimmed();
	st.settings.ytDlpEnabled = o[u"ytDlpEnabled"_q].toBool(true);
	st.settings.audioQuality = o[u"audioQuality"_q].toString(u"high"_q);
	st.settings.crossfadeSec = std::clamp(o[u"crossfadeSec"_q].toInt(0), 0, 12);
	st.settings.preloadNextTrack = o[u"preloadNextTrack"_q].toBool(true);
	st.settings.hdHeroCovers = o[u"hdHeroCovers"_q].toBool(true);
	st.settings.lastTelegramSyncUtc = o[u"lastTelegramSyncUtc"_q].toVariant().toLongLong();
	st.settings.preferredBrowserId = o[u"preferredBrowserId"_q].toString().trimmed();
	for (const auto &cv : o[u"tgMusicChannels"_q].toArray()) {
		const auto ch = cv.toString().trimmed();
		if (!ch.isEmpty()) st.settings.tgMusicChannels << ch;
	}
	if (o.contains(u"cachePolicy"_q)) {
		const auto co = o[u"cachePolicy"_q].toObject();
		auto &cp = st.settings.cachePolicy;
		cp.autoCleanEnabled = co[u"autoCleanEnabled"_q].toBool(true);
		cp.maxAudioCacheMb = std::clamp(co[u"maxAudioCacheMb"_q].toInt(512), 0, 16384);
		cp.maxAgeDays = std::clamp(co[u"maxAgeDays"_q].toInt(14), 0, 365);
		cp.maxCoversCacheMb = std::clamp(co[u"maxCoversCacheMb"_q].toInt(64), 0, 2048);
		cp.cleanOnExit = co[u"cleanOnExit"_q].toBool(false);
		cp.protectLikedTracks = co[u"protectLikedTracks"_q].toBool(true);
		cp.lastAutoCleanUtc = co[u"lastAutoCleanUtc"_q].toVariant().toLongLong();
	}
}

// ============================================================================
// 10-Band Peaking Biquad Equalizer (RBJ Audio EQ Cookbook)
// ============================================================================
struct Biquad {
	double b0 = 1.0, b1 = 0.0, b2 = 0.0;
	double a1 = 0.0, a2 = 0.0;
	double z1L = 0.0, z2L = 0.0;
	double z1R = 0.0, z2R = 0.0;

	void setPeaking(double freq, double sampleRate, double q, double gainDb) {
		if (std::abs(gainDb) < 0.05) {
			b0 = 1.0; b1 = b2 = a1 = a2 = 0.0;
			return;
		}
		const double A = std::pow(10.0, gainDb / 40.0);
		const double w0 = 2.0 * kPi * std::min(freq, sampleRate * 0.45) / sampleRate;
		const double cs = std::cos(w0);
		const double sn = std::sin(w0);
		const double alpha = sn / (2.0 * q);
		const double a0 = 1.0 + alpha / A;
		b0 = (1.0 + alpha * A) / a0;
		b1 = (-2.0 * cs) / a0;
		b2 = (1.0 - alpha * A) / a0;
		a1 = (-2.0 * cs) / a0;
		a2 = (1.0 - alpha / A) / a0;
	}

	void processStereo(float &l, float &r) {
		const double outL = b0 * l + z1L;
		z1L = b1 * l - a1 * outL + z2L;
		z2L = b2 * l - a2 * outL;
		l = float(outL);

		const double outR = b0 * r + z1R;
		z1R = b1 * r - a1 * outR + z2R;
		z2R = b2 * r - a2 * outR;
		r = float(outR);
	}
};

} // namespace

QString SourceBadge(TrackSource s) {
	switch (s) {
	case TrackSource::LocalFile: return u"LOCAL"_q;
	case TrackSource::TelegramProfile: return u"TG"_q;
	case TrackSource::SoundCloud: return u"SC"_q;
	case TrackSource::Spotify: return u"SPOTIFY"_q;
	case TrackSource::VkMusic: return u"VK"_q;
	case TrackSource::YandexMusic: return u"YM"_q;
	case TrackSource::WebLink: return u"LINK"_q;
	case TrackSource::YouTube: return u"YT"_q;
	case TrackSource::Audius: return u"AUDIUS"_q;
	}
	return u"LOCAL"_q;
}

QColor SourceColor(TrackSource s) {
	switch (s) {
	case TrackSource::LocalFile: return QColor(0x4f, 0xa8, 0xff);
	case TrackSource::TelegramProfile: return QColor(0x2a, 0xab, 0xee);
	case TrackSource::SoundCloud: return QColor(0xff, 0x55, 0x00);
	case TrackSource::Spotify: return QColor(0x1d, 0xb9, 0x54);
	case TrackSource::VkMusic: return QColor(0x00, 0x77, 0xff);
	case TrackSource::YandexMusic: return QColor(0xfc, 0x3f, 0x1d);
	case TrackSource::WebLink: return QColor(0xa8, 0x55, 0xf7);
	case TrackSource::YouTube: return QColor(0xff, 0x2a, 0x2a);
	case TrackSource::Audius: return QColor(0xcc, 0x0f, 0xe0);
	}
	return QColor(0x4f, 0xa8, 0xff);
}

void Init() {
	EnsureLoaded();
}

MusicSettings &Current() {
	EnsureLoaded();
	return S().settings;
}

QString MusicCacheDir() {
	const auto dir = MusicDir() + u"/cache"_q;
	QDir().mkpath(dir);
	return dir;
}

QString MusicCoversCacheDir() {
	const auto dir = MusicCacheDir() + u"/covers"_q;
	QDir().mkpath(dir);
	return dir;
}

QString MusicOfflineLikesDir() {
	const auto dir = MusicDir() + u"/offline_likes"_q;
	QDir().mkpath(dir);
	return dir;
}

QString MusicStateDbPath() {
	return MusicDir() + u"/music_state.db"_q;
}

QString FormatCacheBytes(qint64 bytes) {
	if (bytes <= 0) return u"0 Б"_q;
	const double b = double(bytes);
	if (bytes < 1024) return u"%1 Б"_q.arg(bytes);
	if (bytes < 1024 * 1024) return u"%1 КБ"_q.arg(QString::number(b / 1024.0, 'f', 1));
	if (bytes < 1024LL * 1024 * 1024) return u"%1 МБ"_q.arg(QString::number(b / (1024.0 * 1024.0), 'f', 1));
	return u"%1 ГБ"_q.arg(QString::number(b / (1024.0 * 1024.0 * 1024.0), 'f', 2));
}

CacheStats ComputeCacheStats() {
	CacheStats st;
	const QString cacheDir = MusicCacheDir();
	const QString coversDir = MusicCoversCacheDir();
	const QString likesDir = MusicOfflineLikesDir();

	// 1. Streaming audio cache (top-level files in MusicCacheDir, excluding covers/)
	{
		QDir d(cacheDir);
		for (const auto &fi : d.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
			st.audioBytes += fi.size();
			st.audioFiles++;
		}
	}
	// 2. Covers disk cache (cache/covers/)
	{
		QDirIterator it(coversDir, QDir::Files, QDirIterator::Subdirectories);
		while (it.hasNext()) {
			it.next();
			st.coversBytes += it.fileInfo().size();
			st.coversFiles++;
		}
	}
	// 3. Offline liked tracks (offline_likes/)
	{
		QDirIterator it(likesDir, QDir::Files, QDirIterator::Subdirectories);
		while (it.hasNext()) {
			it.next();
			st.offlineLikesBytes += it.fileInfo().size();
			st.offlineLikesFiles++;
		}
	}
	// 4. Metadata & state DB
	for (const auto &p : { ConfigPath(), MusicStateDbPath(), MusicStateDbPath() + u"-wal"_q, MusicStateDbPath() + u"-shm"_q }) {
		if (QFileInfo::exists(p)) {
			st.dbBytes += QFileInfo(p).size();
		}
	}
	return st;
}

qint64 ClearAudioCache(const QString &excludeActivePath) {
	const QString canonExclude = excludeActivePath.isEmpty() ? QString() : QFileInfo(excludeActivePath).canonicalFilePath();
	qint64 freed = 0;
	QDir d(MusicCacheDir());
	for (const auto &fi : d.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
		if (!canonExclude.isEmpty() && fi.canonicalFilePath() == canonExclude) {
			continue;
		}
		const qint64 sz = fi.size();
		if (QFile::remove(fi.absoluteFilePath())) {
			freed += sz;
		}
	}
	return freed;
}

qint64 ClearCoversCache() {
	qint64 freed = 0;
	QDirIterator it(MusicCoversCacheDir(), QDir::Files, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		it.next();
		const qint64 sz = it.fileInfo().size();
		if (QFile::remove(it.filePath())) {
			freed += sz;
		}
	}
	return freed;
}

qint64 ClearOfflineLikesCache(const QString &excludeActivePath) {
	const QString canonExclude = excludeActivePath.isEmpty() ? QString() : QFileInfo(excludeActivePath).canonicalFilePath();
	const QString likesRoot = QDir(MusicOfflineLikesDir()).canonicalPath();
	qint64 freed = 0;
	QDirIterator it(MusicOfflineLikesDir(), QDir::Files, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		it.next();
		if (!canonExclude.isEmpty() && it.fileInfo().canonicalFilePath() == canonExclude) {
			continue;
		}
		const qint64 sz = it.fileInfo().size();
		if (QFile::remove(it.filePath())) {
			freed += sz;
		}
	}
	// Clear stale localPath references from likedTracks while keeping the likes themselves!
	bool changed = false;
	for (auto &lt : Current().likedTracks) {
		if (!lt.localPath.isEmpty() && !QFileInfo::exists(lt.localPath)) {
			if (likesRoot.isEmpty() || lt.localPath.startsWith(likesRoot) || lt.localPath.contains(u"/offline_likes/"_q)) {
				lt.localPath.clear();
				changed = true;
			}
		}
	}
	if (changed) Save();
	return freed;
}

qint64 RunAutoCacheCleanup(const QString &excludeActivePath, bool isExit) {
	auto &cp = Current().cachePolicy;
	if (!cp.autoCleanEnabled && !(isExit && cp.cleanOnExit)) {
		return 0;
	}
	const QString canonExclude = excludeActivePath.isEmpty() ? QString() : QFileInfo(excludeActivePath).canonicalFilePath();
	qint64 freed = 0;

	// 1. Optional full wipe of temporary streaming audio cache on exit
	if (isExit && cp.cleanOnExit) {
		freed += ClearAudioCache(excludeActivePath);
		if (!cp.protectLikedTracks) {
			freed += ClearOfflineLikesCache(excludeActivePath);
		}
		cp.lastAutoCleanUtc = QDateTime::currentSecsSinceEpoch();
		Save();
		return freed;
	}

	if (!cp.autoCleanEnabled) {
		return freed;
	}

	const qint64 nowSec = QDateTime::currentSecsSinceEpoch();
	struct CacheFileEntry {
		QString path;
		qint64 size = 0;
		qint64 touchSec = 0;
	};

	// 2. Age & LRU size pruning for temporary streaming audio cache
	{
		std::vector<CacheFileEntry> entries;
		qint64 totalBytes = 0;
		QDir d(MusicCacheDir());
		for (const auto &fi : d.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
			if (!canonExclude.isEmpty() && fi.canonicalFilePath() == canonExclude) {
				continue;
			}
			const qint64 mSec = fi.lastModified().toSecsSinceEpoch();
			const qint64 rSec = fi.lastRead().toSecsSinceEpoch();
			const qint64 touch = std::max(mSec, rSec);
			if (cp.maxAgeDays > 0 && (nowSec - touch) > qint64(cp.maxAgeDays) * 86400LL) {
				if (QFile::remove(fi.absoluteFilePath())) {
					freed += fi.size();
					continue;
				}
			}
			entries.push_back({ fi.absoluteFilePath(), fi.size(), touch });
			totalBytes += fi.size();
		}
		if (cp.maxAudioCacheMb > 0) {
			const qint64 limitBytes = qint64(cp.maxAudioCacheMb) * 1024LL * 1024LL;
			if (totalBytes > limitBytes) {
				std::sort(entries.begin(), entries.end(), [](const CacheFileEntry &a, const CacheFileEntry &b) {
					return a.touchSec < b.touchSec; // oldest first (LRU)
				});
				for (const auto &e : entries) {
					if (totalBytes <= limitBytes) break;
					if (QFile::remove(e.path)) {
						totalBytes -= e.size;
						freed += e.size;
					}
				}
			}
		}
	}

	// 3. LRU size pruning for covers disk cache
	if (cp.maxCoversCacheMb > 0) {
		std::vector<CacheFileEntry> entries;
		qint64 totalBytes = 0;
		QDirIterator it(MusicCoversCacheDir(), QDir::Files, QDirIterator::Subdirectories);
		while (it.hasNext()) {
			it.next();
			const auto fi = it.fileInfo();
			const qint64 touch = std::max(fi.lastModified().toSecsSinceEpoch(), fi.lastRead().toSecsSinceEpoch());
			entries.push_back({ fi.absoluteFilePath(), fi.size(), touch });
			totalBytes += fi.size();
		}
		const qint64 limitBytes = qint64(cp.maxCoversCacheMb) * 1024LL * 1024LL;
		if (totalBytes > limitBytes) {
			std::sort(entries.begin(), entries.end(), [](const CacheFileEntry &a, const CacheFileEntry &b) {
				return a.touchSec < b.touchSec;
			});
			for (const auto &e : entries) {
				if (totalBytes <= limitBytes) break;
				if (QFile::remove(e.path)) {
					totalBytes -= e.size;
					freed += e.size;
				}
			}
		}
	}

	cp.lastAutoCleanUtc = nowSec;
	if (freed > 0) Save();
	return freed;
}

QString ServiceToken(const QString &serviceId) {
	const auto &svcs = Current().services;
	for (const auto &s : svcs) {
		if (s.id == serviceId && s.connected && !s.token.trimmed().isEmpty()) {
			return s.token.trimmed();
		}
	}
	return QString();
}

QString TrackLikeKey(const QString &artist, const QString &title) {
	QString a = artist.toLower().simplified();
	QString t = title.toLower().simplified();
	a.replace(QChar(0x0451), QChar(0x0435)); // ё -> е
	t.replace(QChar(0x0451), QChar(0x0435));
	return a + QLatin1Char('|') + t;
}

bool IsTrackLiked(const QString &artist, const QString &title) {
	return FindLikedTrack(artist, title) != nullptr;
}

const MusicTrack *FindLikedTrack(const QString &artist, const QString &title) {
	if (title.trimmed().isEmpty()) return nullptr;
	const QString key = TrackLikeKey(artist, title);
	const auto &likes = Current().likedTracks;
	for (const auto &t : likes) {
		if (TrackLikeKey(t.artist, t.title) == key) {
			return &t;
		}
	}
	return nullptr;
}

bool ToggleLikeTrack(const MusicTrack &track) {
	if (track.title.trimmed().isEmpty()) return false;
	const QString key = TrackLikeKey(track.artist, track.title);
	auto &likes = Current().likedTracks;
	for (auto it = likes.begin(); it != likes.end(); ++it) {
		if (TrackLikeKey(it->artist, it->title) == key) {
			likes.erase(it);
			Save();
			return false;
		}
	}
	MusicTrack copy = track;
	if (copy.id.isEmpty()) {
		copy.id = u"like_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
	}
	likes.insert(likes.begin(), std::move(copy));
	Save();
	return true;
}

void SetLikedTrackOfflinePath(const QString &artist, const QString &title, const QString &offlinePath) {
	if (title.trimmed().isEmpty() || offlinePath.isEmpty()) return;
	const QString key = TrackLikeKey(artist, title);
	for (auto &t : Current().likedTracks) {
		if (TrackLikeKey(t.artist, t.title) == key) {
			if (t.localPath != offlinePath) {
				t.localPath = offlinePath;
				Save();
			}
			return;
		}
	}
}

void Save() {
	EnsureLoaded();
	const auto &s = S().settings;
	QJsonObject root;
	QJsonArray lib;
	for (const auto &t : s.library) lib.push_back(SerializeTrack(t));
	root[u"library"_q] = lib;

	QJsonArray vkLib;
	for (const auto &t : s.vkLibrary) vkLib.push_back(SerializeTrack(t));
	root[u"vkLibrary"_q] = vkLib;

	QJsonArray likedArr;
	for (const auto &t : s.likedTracks) likedArr.push_back(SerializeTrack(t));
	root[u"likedTracks"_q] = likedArr;

	QJsonArray pls;
	for (const auto &p : s.playlists) pls.push_back(SerializePlaylist(p, false));
	root[u"playlists"_q] = pls;

	QJsonArray svcs;
	for (const auto &sc : s.services) {
		QJsonObject so;
		so[u"id"_q] = sc.id;
		so[u"connected"_q] = sc.connected;
		so[u"accountLabel"_q] = sc.accountLabel;
		so[u"token"_q] = sc.token;
		if (!sc.cookieHeader.isEmpty()) so[u"cookieHeader"_q] = sc.cookieHeader;
		svcs.push_back(so);
	}
	root[u"services"_q] = svcs;

	QJsonObject eo;
	eo[u"enabled"_q] = s.eq.enabled;
	eo[u"presetName"_q] = s.eq.presetName;
	QJsonArray ga;
	for (double g : s.eq.gainsDb) ga.push_back(g);
	eo[u"gainsDb"_q] = ga;
	eo[u"speedRatio"_q] = s.eq.speedRatio;
	eo[u"reverbMix"_q] = s.eq.reverbMix;
	eo[u"bassBoost"_q] = s.eq.bassBoost;
	eo[u"spatial8D"_q] = s.eq.spatial8D;
	eo[u"volumePct"_q] = s.eq.volumePct;
	eo[u"visualizer"_q] = int(s.eq.visualizer);
	eo[u"playerSkin"_q] = s.eq.playerSkin;
	root[u"eq"_q] = eo;

	QJsonObject to;
	to[u"themeId"_q] = s.theme.themeId;
	to[u"syncWithXogramTheme"_q] = s.theme.syncWithXogramTheme;
	to[u"dynamicCoverColor"_q] = s.theme.dynamicCoverColor;
	to[u"useCustomAccent"_q] = s.theme.useCustomAccent;
	to[u"customAccent"_q] = s.theme.customAccent.name(QColor::HexRgb);
	to[u"heroEffect"_q] = s.theme.heroEffect;
	to[u"topBarViz"_q] = s.theme.topBarViz;
	to[u"topBarVizOpacity"_q] = s.theme.topBarVizOpacity;
	to[u"glowIntensity"_q] = s.theme.glowIntensity;
	to[u"cornerRadius"_q] = s.theme.cornerRadius;
	to[u"blurIntensity"_q] = s.theme.blurIntensity;
	to[u"ambientParticles"_q] = s.theme.ambientParticles;
	to[u"beatPulse"_q] = s.theme.beatPulse;
	to[u"hoverShimmer"_q] = s.theme.hoverShimmer;
	to[u"dockPosition"_q] = s.theme.dockPosition;
	to[u"railPosition"_q] = s.theme.railPosition;
	to[u"showHeroBanner"_q] = s.theme.showHeroBanner;
	to[u"rowDensity"_q] = s.theme.rowDensity;
	to[u"dockStyle"_q] = s.theme.dockStyle;
	to[u"fontFamily"_q] = s.theme.fontFamily;
	to[u"fontScalePct"_q] = s.theme.fontScalePct;
	to[u"animSpeed"_q] = s.theme.animSpeed;
	root[u"theme"_q] = to;

	root[u"apiBaseUrl"_q] = s.apiBaseUrl;
	root[u"apiKey"_q] = s.apiKey;
	root[u"waveMood"_q] = s.waveMood;
	root[u"waveLanguage"_q] = s.waveLanguage;
	root[u"cacheLikedTracksOffline"_q] = s.cacheLikedTracksOffline;
	QJsonArray spArr;
	for (const auto &p : s.searchPlatforms) spArr.push_back(p);
	root[u"searchPlatforms"_q] = spArr;
	QJsonArray wpArr;
	for (const auto &p : s.wavePlatforms) wpArr.push_back(p);
	root[u"wavePlatforms"_q] = wpArr;
	root[u"proxyMode"_q] = s.proxyMode;
	root[u"customProxyUrl"_q] = s.customProxyUrl;
	root[u"ytDlpEnabled"_q] = s.ytDlpEnabled;
	root[u"audioQuality"_q] = s.audioQuality;
	root[u"crossfadeSec"_q] = s.crossfadeSec;
	root[u"preloadNextTrack"_q] = s.preloadNextTrack;
	root[u"hdHeroCovers"_q] = s.hdHeroCovers;
	root[u"lastTelegramSyncUtc"_q] = s.lastTelegramSyncUtc;
	if (!s.preferredBrowserId.isEmpty()) root[u"preferredBrowserId"_q] = s.preferredBrowserId;
	QJsonArray chArr;
	for (const auto &ch : s.tgMusicChannels) chArr.push_back(ch);
	root[u"tgMusicChannels"_q] = chArr;

	QJsonObject cpObj;
	cpObj[u"autoCleanEnabled"_q] = s.cachePolicy.autoCleanEnabled;
	cpObj[u"maxAudioCacheMb"_q] = s.cachePolicy.maxAudioCacheMb;
	cpObj[u"maxAgeDays"_q] = s.cachePolicy.maxAgeDays;
	cpObj[u"maxCoversCacheMb"_q] = s.cachePolicy.maxCoversCacheMb;
	cpObj[u"cleanOnExit"_q] = s.cachePolicy.cleanOnExit;
	cpObj[u"protectLikedTracks"_q] = s.cachePolicy.protectLikedTracks;
	cpObj[u"lastAutoCleanUtc"_q] = s.cachePolicy.lastAutoCleanUtc;
	root[u"cachePolicy"_q] = cpObj;

	QSaveFile f(ConfigPath());
	if (f.open(QIODevice::WriteOnly)) {
		f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
		f.commit();
	}
}

MusicTrack ProbeAudioTrack(const QString &filePath) {
	MusicTrack t;
	t.id = u"loc_%1_%2"_q.arg(QDateTime::currentMSecsSinceEpoch()).arg(qHash(filePath));
	t.localPath = filePath;
	t.source = TrackSource::LocalFile;
	t.title = QFileInfo(filePath).completeBaseName();
	t.artist = u"Local File"_q;

	AVFormatContext *fmt = nullptr;
	const auto utf8 = filePath.toUtf8();
	if (avformat_open_input(&fmt, utf8.constData(), nullptr, nullptr) == 0) {
		if (avformat_find_stream_info(fmt, nullptr) >= 0) {
			if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0) {
				t.durationSec = int(std::round(double(fmt->duration) / double(AV_TIME_BASE)));
			}
			auto tag = [&](const char *key) -> QString {
				if (auto *e = av_dict_get(fmt->metadata, key, nullptr, AV_DICT_IGNORE_SUFFIX)) {
					return QString::fromUtf8(e->value).trimmed();
				}
				return QString();
			};
			const auto ti = tag("title");
			const auto ar = tag("artist");
			const auto al = tag("album");
			if (!ti.isEmpty()) t.title = ti;
			if (!ar.isEmpty()) t.artist = ar;
			if (!al.isEmpty()) t.album = al;
		}
		avformat_close_input(&fmt);
	}
	return t;
}

std::vector<QString> BuiltInEqPresetNames() {
	return {
		u"Flat"_q,
		u"Bass Boost"_q,
		u"Club / EDM"_q,
		u"Vocal / Podcast"_q,
		u"Rock"_q,
		u"Lo-Fi Warm"_q,
		u"Nightcore"_q,
		u"Slowed + Reverb"_q,
	};
}

void ApplyEqPreset(const QString &name) {
	auto &eq = Current().eq;
	eq.presetName = name;
	eq.speedRatio = 1.0;
	eq.reverbMix = 0;
	eq.bassBoost = 0;
	eq.spatial8D = false;

	if (name == u"Bass Boost"_q) {
		eq.gainsDb = { 7.5, 6.5, 4.5, 2.0, 0.0, 0.0, 0.5, 1.5, 2.0, 1.5 };
		eq.bassBoost = 35;
	} else if (name == u"Club / EDM"_q) {
		eq.gainsDb = { 6.0, 5.5, 3.0, 0.0, -1.5, 1.0, 3.0, 4.5, 5.5, 4.0 };
		eq.bassBoost = 25;
	} else if (name == u"Vocal / Podcast"_q) {
		eq.gainsDb = { -3.0, -2.0, -1.0, 1.5, 3.5, 4.5, 3.5, 2.0, 0.5, -1.0 };
	} else if (name == u"Rock"_q) {
		eq.gainsDb = { 4.5, 3.5, 1.5, -1.5, -2.0, 0.5, 2.5, 4.0, 5.0, 4.0 };
	} else if (name == u"Lo-Fi Warm"_q) {
		eq.gainsDb = { 4.0, 3.5, 2.5, 1.5, 0.0, -1.5, -3.0, -5.0, -7.0, -9.0 };
		eq.reverbMix = 25;
	} else if (name == u"Nightcore"_q) {
		eq.gainsDb = { 2.5, 2.0, 0.5, 0.0, 1.0, 2.0, 3.0, 4.0, 4.5, 3.5 };
		eq.speedRatio = 1.24;
	} else if (name == u"Slowed + Reverb"_q) {
		eq.gainsDb = { 5.0, 4.0, 2.0, 0.5, -0.5, -1.0, -1.5, -2.0, -2.5, -3.0 };
		eq.speedRatio = 0.84;
		eq.reverbMix = 48;
		eq.bassBoost = 22;
	} else {
		eq.gainsDb = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	}
	Save();
}

bool ExportPlaylistXgpl(const MusicPlaylist &pl, const QString &destPath, QString *err) {
	QJsonObject root = SerializePlaylist(pl, /*portable=*/true);
	root[u"format"_q] = u"xogram-playlist-v1"_q;
	root[u"exportedAt"_q] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
	QSaveFile f(destPath);
	if (!f.open(QIODevice::WriteOnly)) {
		if (err) *err = u"Cannot write .xgpl playlist file."_q;
		return false;
	}
	f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
	return f.commit();
}

bool ImportPlaylistXgpl(const QString &path, MusicPlaylist *out, QString *err) {
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) {
		if (err) *err = u"Cannot open .xgpl file."_q;
		return false;
	}
	const auto doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isObject()) {
		if (err) *err = u"Invalid .xgpl playlist format."_q;
		return false;
	}
	auto pl = DeserializePlaylist(doc.object());
	pl.id = u"imp_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
	Current().playlists.push_back(pl);
	Save();
	if (out) *out = pl;
	return true;
}

QString FormatPlaylistCaption(const MusicPlaylist &pl) {
	QString out = u"🎵 xogram Playlist: %1 (%2 tracks)\n"_q.arg(pl.name).arg(pl.tracks.size());
	if (!pl.description.trimmed().isEmpty()) {
		out += pl.description.trimmed() + u"\n"_q;
	}
	const int shown = std::min(8, int(pl.tracks.size()));
	for (int i = 0; i < shown; ++i) {
		const auto &t = pl.tracks[i];
		out += u"%1. %2 — %3\n"_q.arg(i + 1).arg(t.artist, t.title);
	}
	if (int(pl.tracks.size()) > shown) {
		out += u"… +%1 more\n"_q.arg(int(pl.tracks.size()) - shown);
	}
	out += u"\nOpen in xogram Music (#xgpl)"_q;
	return out;
}

PreparedPlayback RenderTrackForPlayback(
		const QString &localPath,
		const EqualizerConfig &eq,
		double startSec) {
	PreparedPlayback res;
	if (localPath.isEmpty() || !QFileInfo::exists(localPath)) return res;

	AVFormatContext *fmt = nullptr;
	const auto utf8 = localPath.toUtf8();
	if (avformat_open_input(&fmt, utf8.constData(), nullptr, nullptr) != 0) return res;
	if (avformat_find_stream_info(fmt, nullptr) < 0) { avformat_close_input(&fmt); return res; }
	const AVCodec *codec = nullptr;
	const int aIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
	if (aIdx < 0 || !codec) { avformat_close_input(&fmt); return res; }

	if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0) {
		res.totalDurationSec = double(fmt->duration) / double(AV_TIME_BASE);
	}

	const auto *cpar = fmt->streams[aIdx]->codecpar;
	{
		QString cname = QString::fromLatin1(codec->name ? codec->name : "audio").toUpper();
		if (cname.contains(u"FLAC"_q)) cname = u"FLAC"_q;
		else if (cname.contains(u"OPUS"_q)) cname = u"OPUS"_q;
		else if (cname.contains(u"AAC"_q)) cname = u"AAC"_q;
		else if (cname.contains(u"MP3"_q)) cname = u"MP3"_q;
		else if (cname.contains(u"VORBIS"_q)) cname = u"OGG"_q;
		const int kbps = cpar->bit_rate > 1000
			? int(cpar->bit_rate / 1000)
			: (fmt->bit_rate > 1000 ? int(fmt->bit_rate / 1000) : 0);
		if (cname == u"FLAC"_q) {
			res.qualityLabel = u"FLAC %1kHz"_q.arg(cpar->sample_rate / 1000);
		} else if (kbps > 0) {
			res.qualityLabel = u"%1 %2k"_q.arg(cname).arg(kbps);
		} else {
			res.qualityLabel = u"%1 %2kHz"_q.arg(cname).arg(std::max(44, cpar->sample_rate / 1000));
		}
	}

	AVCodecContext *dec = avcodec_alloc_context3(codec);
	if (!dec || avcodec_parameters_to_context(dec, cpar) < 0 || avcodec_open2(dec, codec, nullptr) < 0) {
		if (dec) avcodec_free_context(&dec);
		avformat_close_input(&fmt);
		return res;
	}

	if (startSec > 0.05) {
		const auto tb = fmt->streams[aIdx]->time_base;
		const int64_t ts = av_rescale_q(int64_t(startSec * AV_TIME_BASE), AVRational{ 1, AV_TIME_BASE }, tb);
		av_seek_frame(fmt, aIdx, std::max<int64_t>(0, ts), AVSEEK_FLAG_BACKWARD);
		avcodec_flush_buffers(dec);
	}

	// Native 48 kHz output avoids destructive 48->44.1->48 double resampling on PipeWire/Opus/AAC!
	constexpr uint32_t kOutRate = 48000;
	res.sampleRate = int(kOutRate);
	const double spd = std::clamp(eq.speedRatio, 0.75, 1.35);
	const int effRate = std::clamp(int(std::lround(double(kOutRate) / spd)), 24000, 96000);

	SwrContext *swr = nullptr;
	AVChannelLayout outL, inL;
	av_channel_layout_default(&outL, 2);
	if (dec->ch_layout.nb_channels > 0) av_channel_layout_copy(&inL, &dec->ch_layout);
	else av_channel_layout_default(&inL, 1);

	std::vector<float> stereo;
	// Cap single playback buffer to 12 minutes so RAM stays bounded even on huge FLAC DJ sets
	constexpr size_t kMaxFrames = size_t(kOutRate) * 60 * 12;
	if (res.totalDurationSec > 1.0) {
		const double estSec = std::clamp(res.totalDurationSec - startSec + 2.0, 4.0, 720.0);
		stereo.reserve(size_t(estSec * double(kOutRate)) * 2);
	}

	if (swr_alloc_set_opts2(&swr, &outL, AV_SAMPLE_FMT_FLT, effRate, &inL, dec->sample_fmt, std::max(8000, dec->sample_rate), 0, nullptr) == 0
		&& swr) {
		// Audiophile Kaiser-windowed sinc resampling + triangular dither
		av_opt_set_int(swr, "filter_type", SWR_FILTER_TYPE_KAISER, 0);
		av_opt_set_int(swr, "kaiser_beta", 9, 0);
		av_opt_set_int(swr, "dither_method", SWR_DITHER_TRIANGULAR, 0);
		if (swr_init(swr) == 0) {
			AVPacket *pkt = av_packet_alloc();
			AVFrame *frame = av_frame_alloc();
			while (av_read_frame(fmt, pkt) >= 0) {
				if (pkt->stream_index == aIdx && avcodec_send_packet(dec, pkt) == 0) {
					while (avcodec_receive_frame(dec, frame) == 0) {
						const int maxOut = int(av_rescale_rnd(frame->nb_samples, effRate, std::max(8000, dec->sample_rate), AV_ROUND_UP)) + 16;
						const size_t old = stereo.size();
						stereo.resize(old + size_t(maxOut) * 2);
						uint8_t *dst = reinterpret_cast<uint8_t*>(stereo.data() + old);
						const int got = swr_convert(swr, &dst, maxOut, const_cast<const uint8_t**>(frame->extended_data), frame->nb_samples);
						stereo.resize(old + size_t(std::max(0, got)) * 2);
						if (stereo.size() / 2 >= kMaxFrames) break;
					}
				}
				av_packet_unref(pkt);
				if (stereo.size() / 2 >= kMaxFrames) break;
			}
			av_frame_free(&frame);
			av_packet_free(&pkt);
		}
	}
	av_channel_layout_uninit(&outL);
	av_channel_layout_uninit(&inL);
	if (swr) swr_free(&swr);
	avcodec_free_context(&dec);
	avformat_close_input(&fmt);

	const size_t frames = stereo.size() / 2;
	if (frames < 128) return res;
	if (res.totalDurationSec <= 0.1) {
		res.totalDurationSec = startSec + double(frames) / double(kOutRate);
	}

	// Transparent soft-knee peak limiter: bit-exact linear below 0.92, gentle soft clip only on true overs!
	auto softLimit = [](float x) -> float {
		const float ax = std::abs(x);
		if (ax <= 0.92f) return x;
		const float excess = (ax - 0.92f) / 0.08f;
		const float limited = 0.92f + 0.075f * (excess / (1.0f + excess));
		return x < 0.0f ? -limited : limited;
	};

	// Check if any DSP is actually active (fast-path skips all biquad/reverb/8D when neutral!)
	const float vol = std::clamp(eq.volumePct / 100.0f, 0.0f, 1.0f);
	const float bassAmt = eq.bassBoost / 100.0f;
	const float revAmt = eq.reverbMix / 100.0f;
	std::array<Biquad, 10> filters;
	std::array<int, 10> activeBands{};
	int activeBandCount = 0;
	if (eq.enabled) {
		for (int b = 0; b < 10; ++b) {
			if (std::abs(eq.gainsDb[b]) >= 0.05) {
				filters[b].setPeaking(kBandFreqs[b], double(kOutRate), 1.4, eq.gainsDb[b]);
				activeBands[activeBandCount++] = b;
			}
		}
	}
	const bool hasActiveDsp = (activeBandCount > 0) || (bassAmt > 0.01f) || (revAmt > 0.01f) || eq.spatial8D;

	if (hasActiveDsp) {
		float lpL = 0.0f, lpR = 0.0f;
		const size_t revCap = size_t(kOutRate / 2);
		std::vector<float> revBuf(revAmt > 0.01f ? (revCap * 2) : 2, 0.0f);
		size_t revPos = 0;

		for (size_t i = 0; i < frames; ++i) {
			float l = stereo[i * 2];
			float r = stereo[i * 2 + 1];

			for (int k = 0; k < activeBandCount; ++k) {
				filters[activeBands[k]].processStereo(l, r);
			}
			if (bassAmt > 0.01f) {
				lpL = lpL * 0.968f + l * 0.032f;
				lpR = lpR * 0.968f + r * 0.032f;
				l += lpL * bassAmt * 1.9f;
				r += lpR * bassAmt * 1.9f;
			}
			if (revAmt > 0.01f) {
				const size_t tap1 = (revPos + revCap - 1520) % revCap;
				const size_t tap2 = (revPos + revCap - 2930) % revCap;
				const float wl = revBuf[tap1 * 2] * 0.6f + revBuf[tap2 * 2] * 0.4f;
				const float wr = revBuf[tap1 * 2 + 1] * 0.6f + revBuf[tap2 * 2 + 1] * 0.4f;
				revBuf[revPos * 2] = std::clamp(l + wl * 0.42f, -1.0f, 1.0f);
				revBuf[revPos * 2 + 1] = std::clamp(r + wr * 0.42f, -1.0f, 1.0f);
				revPos = (revPos + 1) % revCap;
				l = l * (1.0f - 0.30f * revAmt) + wl * revAmt * 0.65f;
				r = r * (1.0f - 0.30f * revAmt) + wr * revAmt * 0.65f;
			}
			if (eq.spatial8D) {
				const float pan = 0.5f + 0.45f * std::sin(float(2.0 * kPi * 0.22 * i / double(kOutRate)));
				l *= (1.15f - pan * 0.80f);
				r *= (0.35f + pan * 0.80f);
			}
			stereo[i * 2] = softLimit(l * vol);
			stereo[i * 2 + 1] = softLimit(r * vol);
		}
	} else {
		// Ultra-fast transparent pass-through (zero tanh coloration, ~8x faster!)
		const size_t totalSamples = frames * 2;
		for (size_t i = 0; i < totalSamples; ++i) {
			stereo[i] = softLimit(stereo[i] * vol);
		}
	}

	// Fast 24-band audio spectrum at 15 Hz (128-sample Goertzel with pre-mixed mono window -> ~4x faster!)
	constexpr int kHop = int(kOutRate) / 15; // 3200 samples = 66.7ms
	constexpr int kWin = 128;
	std::array<float, 24> coeffs{};
	for (int b = 0; b < 24; ++b) {
		const double f = 55.0 * std::pow(12000.0 / 55.0, double(b) / 23.0);
		coeffs[b] = float(2.0 * std::cos(2.0 * kPi * f / double(kOutRate)));
	}
	const size_t specFrames = frames / size_t(kHop);
	res.spectrum.resize(specFrames);
	std::array<float, kWin> mono{};
	for (size_t sf = 0; sf < specFrames; ++sf) {
		const size_t base = sf * size_t(kHop);
		const int n = int(std::min<size_t>(kWin, frames - base));
		for (int k = 0; k < n; ++k) {
			mono[k] = 0.5f * (stereo[(base + k) * 2] + stereo[(base + k) * 2 + 1]);
		}
		auto &bars = res.spectrum[sf];
		for (int b = 0; b < 24; ++b) {
			float s0 = 0.f, s1 = 0.f, s2 = 0.f;
			const float c = coeffs[b];
			for (int k = 0; k < n; ++k) {
				s0 = mono[k] + c * s1 - s2;
				s2 = s1;
				s1 = s0;
			}
			const float power = std::max(0.0f, s1 * s1 + s2 * s2 - c * s1 * s2);
			const float mag = std::sqrt(power) / (float(kWin) * 0.22f);
			bars[b] = std::clamp(std::pow(mag, 0.65f), 0.02f, 1.0f);
		}
	}

	// Pack 44-byte RIFF/WAVE header + 16-bit stereo 48kHz PCM
	const uint32_t dataBytes = uint32_t(frames * 2 * sizeof(int16_t));
	res.wavBytes.resize(44 + dataBytes);
	auto *out = reinterpret_cast<uint8_t*>(res.wavBytes.data());
	auto putU32 = [&](size_t off, uint32_t v) {
		out[off] = v & 0xFF; out[off + 1] = (v >> 8) & 0xFF;
		out[off + 2] = (v >> 16) & 0xFF; out[off + 3] = (v >> 24) & 0xFF;
	};
	auto putU16 = [&](size_t off, uint16_t v) {
		out[off] = v & 0xFF; out[off + 1] = (v >> 8) & 0xFF;
	};
	std::memcpy(out + 0, "RIFF", 4);
	putU32(4, 36 + dataBytes);
	std::memcpy(out + 8, "WAVEfmt ", 8);
	putU32(16, 16);
	putU16(20, 1);
	putU16(22, 2);
	putU32(24, kOutRate);
	putU32(28, kOutRate * 4);
	putU16(32, 4);
	putU16(34, 16);
	std::memcpy(out + 36, "data", 4);
	putU32(40, dataBytes);
	auto *pcm16 = reinterpret_cast<int16_t*>(out + 44);
	const size_t totalS = frames * 2;
	for (size_t i = 0; i < totalS; ++i) {
		pcm16[i] = int16_t(std::clamp(int(stereo[i] * 32767.0f), -32768, 32767));
	}
	res.ok = true;
	return res;
}

namespace {

struct LiveDspState {
	std::mutex mutex;
	std::atomic<uint64_t> eqRevision{ 1 };
	uint64_t appliedRevision = 0;
	int appliedRate = 0;
	EqualizerConfig eq;
	std::array<Biquad, 10> filters{};
	float lpL = 0.0f;
	float lpR = 0.0f;
	std::vector<float> revBuf;
	size_t revPos = 0;
	uint64_t sampleCounter = 0;
	std::array<float, 24> latestSpectrum{};
};

LiveDspState &LiveDsp() {
	static LiveDspState s;
	return s;
}

[[nodiscard]] QStringList ParseCsvRow(const QString &line) {
	QStringList cols;
	QString cur;
	bool inQuotes = false;
	for (int i = 0; i < line.size(); ++i) {
		const QChar ch = line[i];
		if (ch == '"') {
			if (inQuotes && i + 1 < line.size() && line[i + 1] == '"') {
				cur.append('"');
				++i;
			} else {
				inQuotes = !inQuotes;
			}
		} else if (ch == ',' && !inQuotes) {
			cols.push_back(cur.trimmed());
			cur.clear();
		} else {
			cur.append(ch);
		}
	}
	cols.push_back(cur.trimmed());
	return cols;
}

} // namespace

void BumpLiveEqRevision() {
	auto &st = LiveDsp();
	{
		std::lock_guard<std::mutex> lock(st.mutex);
		st.eq = Current().eq;
	}
	st.eqRevision.fetch_add(1, std::memory_order_release);
}

void ProcessLiveSongPcm16(QByteArray &pcm16, bool isStereo, int sampleRate) {
	if (pcm16.isEmpty() || sampleRate <= 0) return;
	auto &st = LiveDsp();
	std::lock_guard<std::mutex> lock(st.mutex);

	const uint64_t rev = st.eqRevision.load(std::memory_order_acquire);
	if (st.appliedRevision == 0) {
		st.eq = Current().eq;
	}
	if (rev != st.appliedRevision || sampleRate != st.appliedRate) {
		st.appliedRevision = rev;
		st.appliedRate = sampleRate;
		for (int b = 0; b < 10; ++b) {
			st.filters[b].setPeaking(kBandFreqs[b], double(sampleRate), 1.4, st.eq.gainsDb[b]);
		}
		if (st.revBuf.size() != size_t(sampleRate) * 2) {
			st.revBuf.assign(size_t(sampleRate) * 2, 0.0f);
			st.revPos = 0;
		}
	}

	auto *samples = reinterpret_cast<int16_t*>(pcm16.data());
	const size_t totalInt16 = size_t(pcm16.size()) / sizeof(int16_t);
	const size_t frames = isStereo ? (totalInt16 / 2) : totalInt16;
	if (frames == 0) return;

	bool anyBand = false;
	if (st.eq.enabled) {
		for (double g : st.eq.gainsDb) {
			if (std::abs(g) >= 0.05) { anyBand = true; break; }
		}
	}
	const float bassAmt = st.eq.bassBoost / 100.0f;
	const float revAmt = st.eq.reverbMix / 100.0f;
	const bool doDsp = anyBand || bassAmt > 0.01f || revAmt > 0.01f || st.eq.spatial8D;
	const size_t revCap = std::max<size_t>(1, st.revBuf.size() / 2);
	const size_t tap1Off = std::min(revCap - 1, size_t(sampleRate * 0.032));
	const size_t tap2Off = std::min(revCap - 1, size_t(sampleRate * 0.061));

	if (doDsp) {
		for (size_t i = 0; i < frames; ++i) {
			float l = isStereo ? (samples[i * 2] / 32768.0f) : (samples[i] / 32768.0f);
			float r = isStereo ? (samples[i * 2 + 1] / 32768.0f) : l;

			if (anyBand) {
				for (int b = 0; b < 10; ++b) {
					if (std::abs(st.eq.gainsDb[b]) >= 0.05) {
						st.filters[b].processStereo(l, r);
					}
				}
			}
			if (bassAmt > 0.01f) {
				st.lpL = st.lpL * 0.965f + l * 0.035f;
				st.lpR = st.lpR * 0.965f + r * 0.035f;
				l += st.lpL * bassAmt * 1.85f;
				r += st.lpR * bassAmt * 1.85f;
			}
			if (revAmt > 0.01f && revCap > 3000) {
				const size_t t1 = (st.revPos + revCap - tap1Off) % revCap;
				const size_t t2 = (st.revPos + revCap - tap2Off) % revCap;
				const float wl = st.revBuf[t1 * 2] * 0.60f + st.revBuf[t2 * 2] * 0.40f;
				const float wr = st.revBuf[t1 * 2 + 1] * 0.60f + st.revBuf[t2 * 2 + 1] * 0.40f;
				st.revBuf[st.revPos * 2] = std::clamp(l + wl * 0.42f, -1.0f, 1.0f);
				st.revBuf[st.revPos * 2 + 1] = std::clamp(r + wr * 0.42f, -1.0f, 1.0f);
				st.revPos = (st.revPos + 1) % revCap;
				l = l * (1.0f - 0.28f * revAmt) + wl * revAmt * 0.65f;
				r = r * (1.0f - 0.28f * revAmt) + wr * revAmt * 0.65f;
			}
			if (st.eq.spatial8D && isStereo) {
				const float pan = 0.5f + 0.45f * std::sin(float(2.0 * kPi * 0.22 * double(st.sampleCounter + i) / double(sampleRate)));
				l *= (1.15f - pan * 0.80f);
				r *= (0.35f + pan * 0.80f);
			}
			l = std::clamp(std::tanh(l), -0.97f, 0.97f);
			r = std::clamp(std::tanh(r), -0.97f, 0.97f);
			if (isStereo) {
				samples[i * 2] = int16_t(std::clamp(int(std::lround(l * 32767.0f)), -32768, 32767));
				samples[i * 2 + 1] = int16_t(std::clamp(int(std::lround(r * 32767.0f)), -32768, 32767));
			} else {
				samples[i] = int16_t(std::clamp(int(std::lround(0.5f * (l + r) * 32767.0f)), -32768, 32767));
			}
		}
	}
	st.sampleCounter += frames;

	// Compute real 24-band Goertzel spectrum from the tail 256 frames for live visualizer!
	constexpr int kWin = 256;
	const size_t base = (frames > size_t(kWin)) ? (frames - size_t(kWin)) : 0;
	const size_t winN = std::min<size_t>(size_t(kWin), frames - base);
	for (int b = 0; b < 24; ++b) {
		const double f = 55.0 * std::pow(12000.0 / 55.0, double(b) / 23.0);
		const float c = float(2.0 * std::cos(2.0 * kPi * std::min(f, sampleRate * 0.45) / double(sampleRate)));
		float s0 = 0.f, s1 = 0.f, s2 = 0.f;
		for (size_t k = 0; k < winN; ++k) {
			const size_t idx = base + k;
			const float m = isStereo
				? (0.5f * (samples[idx * 2] + samples[idx * 2 + 1]) / 32768.0f)
				: (samples[idx] / 32768.0f);
			s0 = m + c * s1 - s2;
			s2 = s1;
			s1 = s0;
		}
		const float power = std::max(0.0f, s1 * s1 + s2 * s2 - c * s1 * s2);
		const float mag = std::sqrt(power) / (float(winN) * 0.20f);
		const float bar = std::clamp(std::pow(mag, 0.62f), 0.04f, 1.0f);
		st.latestSpectrum[b] = st.latestSpectrum[b] * 0.35f + bar * 0.65f;
	}
}

std::array<float, 24> CurrentLiveSpectrum() {
	auto &st = LiveDsp();
	std::lock_guard<std::mutex> lock(st.mutex);
	return st.latestSpectrum;
}

bool ImportPortablePlaylistFile(const QString &path, MusicPlaylist *out, QString *err) {
	const QString ext = QFileInfo(path).suffix().toLower();
	if (ext == u"xgpl"_q || ext == u"json"_q) {
		return ImportPlaylistXgpl(path, out, err);
	}
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
		if (err) *err = u"Cannot open file."_q;
		return false;
	}
	MusicPlaylist pl;
	pl.id = u"imp_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
	pl.name = QFileInfo(path).completeBaseName();
	QTextStream ts(&f);
	const QString baseDir = QFileInfo(path).absolutePath();

	if (ext == u"csv"_q) {
		// Supports Exportify / Spotify GDPR / Apple Music / Soundiiz CSV exports
		int titleCol = -1, artistCol = -1, albumCol = -1, durCol = -1, urlCol = -1;
		int rowNum = 0;
		while (!ts.atEnd()) {
			const QString line = ts.readLine().trimmed();
			if (line.isEmpty()) continue;
			const auto cols = ParseCsvRow(line);
			if (rowNum == 0) {
				for (int i = 0; i < cols.size(); ++i) {
					const auto h = cols[i].toLower();
					if (titleCol < 0 && (h.contains(u"track name"_q) || h == u"title"_q || h == u"name"_q || h == u"song"_q)) titleCol = i;
					else if (artistCol < 0 && (h.contains(u"artist"_q) || h == u"performer"_q)) artistCol = i;
					else if (albumCol < 0 && h.contains(u"album"_q)) albumCol = i;
					else if (durCol < 0 && h.contains(u"duration"_q)) durCol = i;
					else if (urlCol < 0 && (h.contains(u"url"_q) || h.contains(u"uri"_q))) urlCol = i;
				}
				if (titleCol < 0) { titleCol = 0; artistCol = (cols.size() > 1 ? 1 : -1); }
				++rowNum;
				continue;
			}
			++rowNum;
			if (titleCol >= cols.size()) continue;
			MusicTrack t;
			t.id = u"csv_%1_%2"_q.arg(QDateTime::currentMSecsSinceEpoch()).arg(rowNum);
			t.title = cols[titleCol];
			t.artist = (artistCol >= 0 && artistCol < cols.size()) ? cols[artistCol] : u"Unknown Artist"_q;
			if (albumCol >= 0 && albumCol < cols.size()) t.album = cols[albumCol];
			if (durCol >= 0 && durCol < cols.size()) {
				const int raw = cols[durCol].toInt();
				t.durationSec = (raw > 3600) ? (raw / 1000) : raw;
			}
			if (urlCol >= 0 && urlCol < cols.size()) t.externalUrl = cols[urlCol];
			t.source = TrackSource::WebLink;
			if (!t.title.isEmpty()) pl.tracks.push_back(std::move(t));
		}
	} else if (ext == u"m3u"_q || ext == u"m3u8"_q) {
		QString pendingTitle;
		QString pendingArtist;
		int pendingDur = 0;
		int idx = 0;
		while (!ts.atEnd()) {
			const QString line = ts.readLine().trimmed();
			if (line.isEmpty()) continue;
			if (line.startsWith(u"#EXTINF:"_q, Qt::CaseInsensitive)) {
				const int comma = line.indexOf(',');
				if (comma > 8) {
					pendingDur = std::max(0, line.mid(8, comma - 8).toInt());
					const QString info = line.mid(comma + 1).trimmed();
					const int dash = info.indexOf(u" - "_q);
					if (dash > 0) {
						pendingArtist = info.left(dash).trimmed();
						pendingTitle = info.mid(dash + 3).trimmed();
					} else {
						pendingTitle = info;
						pendingArtist.clear();
					}
				}
				continue;
			}
			if (line.startsWith('#')) continue;
			++idx;
			MusicTrack t;
			const QString resolved = QFileInfo(line).isAbsolute() ? line : QDir(baseDir).filePath(line);
			if (QFileInfo::exists(resolved)) {
				t = ProbeAudioTrack(resolved);
			} else {
				t.id = u"m3u_%1_%2"_q.arg(QDateTime::currentMSecsSinceEpoch()).arg(idx);
				t.title = pendingTitle.isEmpty() ? QFileInfo(line).completeBaseName() : pendingTitle;
				t.artist = pendingArtist.isEmpty() ? u"Unknown Artist"_q : pendingArtist;
				t.durationSec = pendingDur;
				if (line.startsWith(u"http"_q, Qt::CaseInsensitive)) t.externalUrl = line;
				t.source = TrackSource::WebLink;
			}
			if (!pendingTitle.isEmpty()) t.title = pendingTitle;
			if (!pendingArtist.isEmpty()) t.artist = pendingArtist;
			pl.tracks.push_back(std::move(t));
			pendingTitle.clear(); pendingArtist.clear(); pendingDur = 0;
		}
	} else {
		// Plain .txt tracklist ("Artist - Title" per line)
		int idx = 0;
		while (!ts.atEnd()) {
			const QString line = ts.readLine().trimmed();
			if (line.isEmpty() || line.startsWith('#')) continue;
			++idx;
			MusicTrack t;
			t.id = u"txt_%1_%2"_q.arg(QDateTime::currentMSecsSinceEpoch()).arg(idx);
			int sep = line.indexOf(u" — "_q);
			int sepLen = 3;
			if (sep < 0) { sep = line.indexOf(u" - "_q); sepLen = 3; }
			if (sep < 0) { sep = line.indexOf(u" – "_q); sepLen = 3; }
			if (sep > 0) {
				t.artist = line.left(sep).trimmed();
				t.title = line.mid(sep + sepLen).trimmed();
			} else {
				t.artist = u"Unknown Artist"_q;
				t.title = line;
			}
			t.source = TrackSource::WebLink;
			pl.tracks.push_back(std::move(t));
		}
	}

	if (pl.tracks.empty()) {
		if (err) *err = u"No tracks found in file."_q;
		return false;
	}
	Current().playlists.push_back(pl);
	Save();
	if (out) *out = std::move(pl);
	return true;
}

QByteArray ExportLibrarySyncJson() {
	const auto &s = Current();
	auto serializeSyncTrack = [](const MusicTrack &t) {
		QJsonObject o;
		o[u"id"_q] = t.id;
		o[u"title"_q] = t.title;
		o[u"artist"_q] = t.artist;
		if (!t.album.isEmpty()) o[u"album"_q] = t.album;
		if (t.durationSec > 0) o[u"durationSec"_q] = t.durationSec;
		o[u"source"_q] = int(t.source);
		// Never export local filesystem paths or private auth cookies/tokens.
		if (!t.externalUrl.isEmpty()) o[u"externalUrl"_q] = t.externalUrl;
		if (!t.coverUrl.isEmpty()) o[u"coverUrl"_q] = t.coverUrl;
		if (!t.artistId.isEmpty()) o[u"artistId"_q] = t.artistId;
		if (!t.providerTrackId.isEmpty()) o[u"providerTrackId"_q] = t.providerTrackId;
		return o;
	};

	QJsonObject root;
	root[u"format"_q] = u"xogram_music_sync"_q;
	root[u"schemaVersion"_q] = 1;
	root[u"exportedAtUtc"_q] = QDateTime::currentSecsSinceEpoch();

	QJsonArray likesArr;
	for (const auto &t : s.likedTracks) {
		if (!t.title.trimmed().isEmpty()) {
			likesArr.push_back(serializeSyncTrack(t));
		}
	}
	root[u"likedTracks"_q] = likesArr;

	QJsonArray plsArr;
	for (const auto &pl : s.playlists) {
		QJsonObject po;
		po[u"id"_q] = pl.id;
		po[u"name"_q] = pl.name;
		if (!pl.description.isEmpty()) po[u"description"_q] = pl.description;
		po[u"accent"_q] = pl.accentColor.name();
		QJsonArray tArr;
		for (const auto &t : pl.tracks) {
			if (!t.title.trimmed().isEmpty()) {
				tArr.push_back(serializeSyncTrack(t));
			}
		}
		po[u"tracks"_q] = tArr;
		plsArr.push_back(po);
	}
	root[u"playlists"_q] = plsArr;
	return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

bool MergeLibrarySyncJson(
		const QByteArray &jsonBytes,
		int *addedLikesOut,
		int *addedPlaylistsOut,
		int *addedPlTracksOut,
		QString *errOut) {
	if (addedLikesOut) *addedLikesOut = 0;
	if (addedPlaylistsOut) *addedPlaylistsOut = 0;
	if (addedPlTracksOut) *addedPlTracksOut = 0;

	const auto doc = QJsonDocument::fromJson(jsonBytes);
	if (!doc.isObject()) {
		if (errOut) *errOut = u"Файл синхронизации повреждён (неверный JSON)."_q;
		return false;
	}
	const auto root = doc.object();
	if (root[u"format"_q].toString() != u"xogram_music_sync"_q) {
		if (errOut) *errOut = u"Это не файл синхронизации xogram Music."_q;
		return false;
	}

	auto parseSyncTrack = [](const QJsonObject &o) {
		MusicTrack t;
		t.id = o[u"id"_q].toString();
		t.title = o[u"title"_q].toString().trimmed();
		t.artist = o[u"artist"_q].toString().trimmed();
		t.album = o[u"album"_q].toString().trimmed();
		t.durationSec = o[u"durationSec"_q].toInt(0);
		t.source = TrackSource(o[u"source"_q].toInt(int(TrackSource::WebLink)));
		t.externalUrl = o[u"externalUrl"_q].toString().trimmed();
		t.coverUrl = o[u"coverUrl"_q].toString().trimmed();
		t.artistId = o[u"artistId"_q].toString().trimmed();
		t.providerTrackId = o[u"providerTrackId"_q].toString().trimmed();
		return t;
	};

	auto &s = Current();
	int addedLikes = 0;
	int addedPls = 0;
	int addedPlTracks = 0;

	QSet<QString> existingLikeKeys;
	for (const auto &t : s.likedTracks) {
		existingLikeKeys.insert(TrackLikeKey(t.artist, t.title));
	}
	for (const auto &v : root[u"likedTracks"_q].toArray()) {
		const auto t = parseSyncTrack(v.toObject());
		if (t.title.isEmpty()) continue;
		const QString key = TrackLikeKey(t.artist, t.title);
		if (!existingLikeKeys.contains(key)) {
			existingLikeKeys.insert(key);
			s.likedTracks.push_back(t);
			++addedLikes;
		}
	}

	for (const auto &pv : root[u"playlists"_q].toArray()) {
		const auto po = pv.toObject();
		const QString pId = po[u"id"_q].toString().trimmed();
		const QString pName = po[u"name"_q].toString().trimmed();
		if (pName.isEmpty()) continue;

		MusicPlaylist *targetPl = nullptr;
		for (auto &existing : s.playlists) {
			if ((!pId.isEmpty() && existing.id == pId)
				|| existing.name.compare(pName, Qt::CaseInsensitive) == 0) {
				targetPl = &existing;
				break;
			}
		}
		if (!targetPl) {
			MusicPlaylist created;
			created.id = pId.isEmpty()
				? u"pl_sync_%1_%2"_q.arg(QDateTime::currentMSecsSinceEpoch()).arg(addedPls)
				: pId;
			created.name = pName;
			created.description = po[u"description"_q].toString();
			const QColor acc(po[u"accent"_q].toString());
			if (acc.isValid()) created.accentColor = acc;
			s.playlists.push_back(std::move(created));
			targetPl = &s.playlists.back();
			++addedPls;
		}
		QSet<QString> plKeys;
		for (const auto &et : targetPl->tracks) {
			plKeys.insert(TrackLikeKey(et.artist, et.title));
		}
		for (const auto &tv : po[u"tracks"_q].toArray()) {
			const auto t = parseSyncTrack(tv.toObject());
			if (t.title.isEmpty()) continue;
			const QString k = TrackLikeKey(t.artist, t.title);
			if (!plKeys.contains(k)) {
				plKeys.insert(k);
				targetPl->tracks.push_back(t);
				++addedPlTracks;
			}
		}
	}

	s.lastTelegramSyncUtc = QDateTime::currentSecsSinceEpoch();
	Save();
	if (addedLikesOut) *addedLikesOut = addedLikes;
	if (addedPlaylistsOut) *addedPlaylistsOut = addedPls;
	if (addedPlTracksOut) *addedPlTracksOut = addedPlTracks;
	return true;
}

} // namespace Xogram::Music
