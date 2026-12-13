// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtCore/QString>
#include <QtCore/QStringList>

#include <cstdint>
#include <vector>

namespace Xogram::Music {

struct CanonicalTrackMeta {
	QString provider;
	QString externalId;
	QString title;
	QStringList artists;
	QString album;
	int durationMs = 0;
	QString isrc;
	QString coverUrl;
	QString previewUrl; // Explicit preview ONLY — NEVER auto-played as full track!
	bool explicitLyrics = false;
	QString lyricsSnippet;
	QStringList sourceBadges;
};

struct PlayableCandidate {
	enum class Kind : int {
		TelegramDoc = 0,
		LocalFile = 1,
		OAuthFullStream = 2,
		Preview30s = 3, // Strictly rejected by SelectBestFullCandidate!
	};
	Kind kind = Kind::TelegramDoc;
	QString id;           // opaque candidate identifier (e.g. local path or msg key)
	QString title;
	QString artist;
	int durationMs = 0;
	int bitrateKbps = 0;
	bool isLossless = false;
	bool isVoice = false;
	bool isPreview = false;
	int payloadIndex = -1; // caller-defined index into original vector
};

struct ResolveResult {
	enum class Status : int {
		Found = 0,
		NotFound = 1,
	};
	Status status = Status::NotFound;
	int bestCandidateIndex = -1;
	int bestPayloadIndex = -1;
	double score = 0.0;
	QString reason;
};

[[nodiscard]] QString NormalizeMusicText(const QString &input);
[[nodiscard]] QString CleanMusicTitle(const QString &title);
[[nodiscard]] QString CleanTrackSearchQuery(const QString &artist, const QString &title);
[[nodiscard]] QString DirectYtDlpUrlForTrack(const CanonicalTrackMeta &meta);
[[nodiscard]] QStringList SplitCollabArtists(const QStringList &artists);
[[nodiscard]] QString CanonicalCacheKey(const CanonicalTrackMeta &meta);
[[nodiscard]] QString PrimaryArtistNormalized(const QStringList &artists);

struct YtDlpProbeEntry {
	QString url;
	QString title;
	QString uploader;
	int durationSec = 0;
	bool isLive = false;
};

// Picks the best full-length candidate from yt-dlp --flat-playlist search entries.
// Rejects 30s Go+ previews, live streams, extreme mixes, and unwanted slowed/remix/cover uploads.
// Returns index into entries, or -1 if none match.
[[nodiscard]] int PickBestYtDlpCandidate(
	const CanonicalTrackMeta &target,
	const std::vector<YtDlpProbeEntry> &entries);

// Scores and picks the best FULL audio candidate for a CanonicalTrackMeta.
// Strictly rejects:
//  - isPreview == true / Kind::Preview30s
//  - isVoice == true
//  - duration < 45s when target duration > 60s
//  - cover / slowed / remix / live / minus / karaoke when absent from target title
[[nodiscard]] ResolveResult SelectBestFullCandidate(
	const CanonicalTrackMeta &target,
	const std::vector<PlayableCandidate> &candidates);

// ============================================================================
// Wave Queue Manager: context_queue, instant dropDisliked, preload & auto-refill
// ============================================================================
struct WaveQueueItem {
	CanonicalTrackMeta meta;
	bool queued = false; // true = manually queued by user (MUST survive dropDisliked!)
	bool played = false;
};

class WaveQueueManager {
public:
	void setNormalQueue(std::vector<WaveQueueItem> items, int currentIndex = 0);
	void startRadio(std::vector<WaveQueueItem> radioItems);
	[[nodiscard]] bool restoreContextQueue();
	void appendGenerated(const std::vector<CanonicalTrackMeta> &tracks);
	void enqueueManual(const CanonicalTrackMeta &track);

	// Instantly removes upcoming unplayed tracks whose artists intersect the disliked
	// track's artists (handling ", & + feat. ft. featuring w/ with x"), while preserving
	// all manually queued items (`queued == true`).
	int dropDisliked(const QString &dislikedArtist, const QString &dislikedTitle);

	[[nodiscard]] bool hasNext() const;
	[[nodiscard]] const WaveQueueItem *current() const;
	[[nodiscard]] const WaveQueueItem *peekNext() const;
	[[nodiscard]] const WaveQueueItem *advance();
	[[nodiscard]] int upcomingCount() const;
	[[nodiscard]] bool needsAutoRefill() const { return _radioActive && upcomingCount() <= 3; }
	[[nodiscard]] bool shouldPreloadNext(double posSec, double totalDurSec) const;
	[[nodiscard]] bool isRadioActive() const { return _radioActive; }
	[[nodiscard]] const std::vector<WaveQueueItem> &items() const { return _queue; }
	[[nodiscard]] int currentIndex() const { return _currentIndex; }
	[[nodiscard]] QStringList recentExcludeKeys(int maxCount = 100) const;

private:
	std::vector<WaveQueueItem> _queue;
	int _currentIndex = -1;
	std::vector<WaveQueueItem> _contextQueue;
	int _contextIndex = -1;
	bool _radioActive = false;
};

} // namespace Xogram::Music
