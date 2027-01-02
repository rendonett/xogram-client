// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "base/bytes.h"

#include <QtCore/QString>
#include <QtGui/QColor>
#include <QtGui/QImage>

#include <array>
#include <vector>

namespace Xogram::Music {

enum class TrackSource : int {
	LocalFile = 0,
	TelegramProfile = 1,
	SoundCloud = 2,
	Spotify = 3,
	VkMusic = 4,
	YandexMusic = 5,
	WebLink = 6,
	YouTube = 7,
	Audius = 8,
};

[[nodiscard]] QString SourceBadge(TrackSource s);
[[nodiscard]] QColor SourceColor(TrackSource s);

struct MusicTrack {
	QString id;
	QString title;
	QString artist;
	QString album;
	int durationSec = 0;
	TrackSource source = TrackSource::LocalFile;
	QString localPath;
	QString externalUrl;
	QString coverPath;
	QString coverUrl;
	QString artistId;
	QString providerTrackId; // SoundCloud track ID / Yandex track ID / Deezer ID for cross-device .xgpl!
};

struct MusicPlaylist {
	QString id;
	QString name;
	QString description;
	QString author = u"xogram user"_q;
	QColor accentColor = QColor(0x4f, 0xa8, 0xff);
	QString coverBase64;
	std::vector<MusicTrack> tracks;
};

struct ServiceConnection {
	QString id;          // "vk", "soundcloud", "spotify", "yandex", "youtube", "telegram"
	QString name;
	QString authUrl;     // Official OAuth / account page
	bool connected = false;
	QString accountLabel;
	QString token;       // User's own official OAuth token (optional)
	QString cookieHeader;// User's own web session Cookie header (local library.json only, NEVER synced/committed)
};

enum class VisualizerStyle : int {
	NeonBars = 0,
	MirrorSpectrum = 1,
	WaveRibbon = 2,
	CircularPulse = 3,
	Off = 4,
};

struct EqualizerConfig {
	bool enabled = true;
	QString presetName = u"Flat"_q;
	// 10 bands: 32, 64, 125, 250, 500, 1k, 2k, 4k, 8k, 16k Hz (-12..+12 dB)
	std::array<double, 10> gainsDb{ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	double speedRatio = 1.0; // 0.75..1.35 (Slowed / Nightcore)
	int reverbMix = 0;       // 0..100
	int bassBoost = 0;       // 0..100
	bool spatial8D = false;
	int volumePct = 85;      // 0..100
	VisualizerStyle visualizer = VisualizerStyle::NeonBars;
	QString playerSkin = u"Theme Sync"_q; // Theme Sync, Spotify Dark, Liquid Glass, Apple Blur, Neon Cyber
};

struct MusicThemeConfig {
	QString themeId = u"obsidian_dot"_q;    // obsidian_dot | liquid_glass | vinyl_studio | cyber_synth | aurora_mist | paper_minimal | midnight_velvet | nordic_frost | monolith_pro | solaris_sunset
	bool syncWithXogramTheme = false;       // Optional binding to xogram Appearance / Telegram theme (like Notes!)
	bool dynamicCoverColor = true;          // Blend dominant color from active track's album cover
	bool useCustomAccent = false;           // Override accent color manually
	QColor customAccent = QColor(0x63, 0x66, 0xf1);
	QString heroEffect = u"auto"_q;         // auto | dot_matrix | vinyl | aurora | cyber_bars | circular | vu_master
	QString topBarViz = u"dot_matrix"_q;    // dot_matrix | liquid_wave | cyber_bars | synth_particles | minimal_glow | off
	int topBarVizOpacity = 85;              // 20..100
	int glowIntensity = 75;                 // 0..100
	int cornerRadius = 14;                  // 4..24
	int blurIntensity = 75;                 // 0..100
	bool ambientParticles = true;           // Floating stardust / bokeh reacting to bass
	bool beatPulse = true;                  // Bass-reactive aura & play-ring pulse
	bool hoverShimmer = true;               // Glass / specular sweep shimmer on cards & dock
	QString dockPosition = u"bottom"_q;     // bottom | top
	QString railPosition = u"left"_q;       // left | right | top
	bool showHeroBanner = true;             // Show/hide Hero sculpture banner on Home
	QString rowDensity = u"normal"_q;       // compact | normal | cozy
	QString dockStyle = u"glass"_q;         // glass | monolith | floating
	QString fontFamily;                     // Empty = system/Inter default, or any installed font
	int fontScalePct = 100;                 // 85..120
	QString animSpeed = u"normal"_q;        // off | calm | normal | energetic
};

struct CachePolicyConfig {
	bool autoCleanEnabled = true;    // Automatic LRU & age-based cache pruning
	int maxAudioCacheMb = 512;       // 0 = unlimited; otherwise 128..4096 MB
	int maxAgeDays = 14;             // 0 = disabled; otherwise delete cached audio older than N days
	int maxCoversCacheMb = 64;       // 0 = unlimited; otherwise 16..256 MB
	bool cleanOnExit = false;        // Clear temporary streaming audio cache on app exit
	bool protectLikedTracks = true;  // Never auto-prune offline_likes/ tracks
	qint64 lastAutoCleanUtc = 0;     // Unix seconds of last automatic prune
};

struct CacheStats {
	qint64 audioBytes = 0;
	int audioFiles = 0;
	qint64 coversBytes = 0;
	int coversFiles = 0;
	qint64 offlineLikesBytes = 0;
	int offlineLikesFiles = 0;
	qint64 dbBytes = 0;

	[[nodiscard]] qint64 totalCacheBytes() const {
		return audioBytes + coversBytes + offlineLikesBytes;
	}
	[[nodiscard]] int totalCacheFiles() const {
		return audioFiles + coversFiles + offlineLikesFiles;
	}
};

struct MusicSettings {
	std::vector<MusicTrack> library;
	std::vector<MusicTrack> vkLibrary;   // Synced VK Music library tracks (searchable in main search!)
	std::vector<MusicTrack> likedTracks; // User's liked tracks across all platforms (with optional offline cache path)
	std::vector<MusicPlaylist> playlists;
	std::vector<ServiceConnection> services;
	EqualizerConfig eq;
	MusicThemeConfig theme;
	QString apiBaseUrl;          // e.g. https://<vps>/xogram-music (stored in local library.json only)
	QString apiKey;              // X-Xogram-Api-Key (stored in local library.json only, NEVER in git)
	QStringList tgMusicChannels; // User-configured Telegram music channels (@username) for MTProto resolver
	QString waveMood = u"any"_q; // any | chill | energetic | focus | phonk | sad
	QString waveLanguage = u"any"_q; // any | ru | foreign
	QStringList searchPlatforms; // Empty = all platforms; otherwise subset of: tg, vk, sc, ym, itunes, audius, local
	QStringList wavePlatforms;   // Empty = all platforms; otherwise subset of: tg, vk, sc, ym, local
	bool cacheLikedTracksOffline = false; // Auto-cache liked tracks permanently for offline playback
	QString proxyMode = u"auto"_q; // auto | always | custom | off
	QString customProxyUrl;      // e.g. http://127.0.0.1:7897 or socks5://127.0.0.1:2081
	bool ytDlpEnabled = true;    // Optional fast yt-dlp resolver (auto-used if yt-dlp binary is installed)
	QString audioQuality = u"high"_q; // high (FLAC/Opus/320k/48kHz) | standard
	int crossfadeSec = 0;        // 0 = Gapless/Off; 2..10 = equal-power dual-deck crossfade seconds
	bool preloadNextTrack = true;// Pre-fetch & pre-render next track in background for 0ms transitions
	bool hdHeroCovers = true;    // Prefer up to 1080x1080 HD album covers in player hero
	qint64 lastTelegramSyncUtc = 0; // Unix seconds of last Telegram Saved Messages sync
	QString preferredBrowserId;  // Last selected browser profile ID for 1-click account sync
	CachePolicyConfig cachePolicy;
};

void Init();
[[nodiscard]] MusicSettings &Current();
void Save();
[[nodiscard]] QString MusicCacheDir();
[[nodiscard]] QString MusicCoversCacheDir();
[[nodiscard]] QString MusicOfflineLikesDir();
[[nodiscard]] QString MusicStateDbPath();
[[nodiscard]] QString ServiceToken(const QString &serviceId);

// Cache inspection, manual clearing, and automatic LRU/age pruning
[[nodiscard]] QString FormatCacheBytes(qint64 bytes);
[[nodiscard]] CacheStats ComputeCacheStats();
[[nodiscard]] qint64 ClearAudioCache(const QString &excludeActivePath = QString());
[[nodiscard]] qint64 ClearCoversCache();
[[nodiscard]] qint64 ClearOfflineLikesCache(const QString &excludeActivePath = QString());
[[nodiscard]] qint64 RunAutoCacheCleanup(const QString &excludeActivePath = QString(), bool isExit = false);

// Likes & optional offline cache helpers
[[nodiscard]] QString TrackLikeKey(const QString &artist, const QString &title);
[[nodiscard]] bool IsTrackLiked(const QString &artist, const QString &title);
[[nodiscard]] const MusicTrack *FindLikedTrack(const QString &artist, const QString &title);
bool ToggleLikeTrack(const MusicTrack &track);
void SetLikedTrackOfflinePath(const QString &artist, const QString &title, const QString &offlinePath);

// Scans metadata (title, artist, album, duration) of a local audio file via libavformat.
[[nodiscard]] MusicTrack ProbeAudioTrack(const QString &filePath);

// EQ Presets
[[nodiscard]] std::vector<QString> BuiltInEqPresetNames();
void ApplyEqPreset(const QString &name);

// Unique decentralized xogram shareable playlist format (.xgpl)
[[nodiscard]] bool ExportPlaylistXgpl(
	const MusicPlaylist &pl,
	const QString &destPath,
	QString *err = nullptr);
[[nodiscard]] bool ImportPlaylistXgpl(
	const QString &path,
	MusicPlaylist *out = nullptr,
	QString *err = nullptr);
[[nodiscard]] QString FormatPlaylistCaption(const MusicPlaylist &pl);

// Imports playlists/libraries legally from .xgpl, .m3u/.m3u8, Exportify .csv, or .txt ("Artist - Title").
[[nodiscard]] bool ImportPortablePlaylistFile(
	const QString &path,
	MusicPlaylist *out = nullptr,
	QString *err = nullptr);

// Serverless cross-device library sync via Telegram Saved Messages (#xogram_music_sync JSON)
[[nodiscard]] QByteArray ExportLibrarySyncJson();
[[nodiscard]] bool MergeLibrarySyncJson(
	const QByteArray &jsonBytes,
	int *addedLikesOut = nullptr,
	int *addedPlaylistsOut = nullptr,
	int *addedPlTracksOut = nullptr,
	QString *errOut = nullptr);

// Real-time 10-band EQ + Bass/Reverb/8D DSP hook for Telegram's native OpenAL audio pipeline
// AND live 24-band real audio spectrum tap for the visualizer!
void BumpLiveEqRevision();
void ProcessLiveSongPcm16(QByteArray &pcm16, bool isStereo, int sampleRate);
[[nodiscard]] std::array<float, 24> CurrentLiveSpectrum();

// Decodes a local track to 44.1kHz stereo float PCM, applies 10-band biquad EQ + DSP,
// computes 24-band real spectrum frames (for live visualizer!), and produces WAV bytes
// starting at `startSec` for playback via Media::Audio::Track.
struct PreparedPlayback {
	bytes::vector wavBytes;
	double totalDurationSec = 0.0;
	// Spectrum frames at 15 Hz (each frame has 24 normalized bars 0..1)
	std::vector<std::array<float, 24>> spectrum;
	QString qualityLabel; // e.g. "FLAC 48k", "OPUS 160k", "AAC 256k", "MP3 320k"
	int sampleRate = 48000;
	bool ok = false;
};
[[nodiscard]] PreparedPlayback RenderTrackForPlayback(
	const QString &localPath,
	const EqualizerConfig &eq,
	double startSec = 0.0);

} // namespace Xogram::Music
