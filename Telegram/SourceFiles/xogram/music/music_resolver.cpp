// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/music/music_resolver.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QSet>

#include <algorithm>
#include <cmath>

namespace Xogram::Music {
namespace {

const QStringList &JunkKeywords() {
	static const QStringList kJunk = {
		QStringLiteral("karaoke"),
		QStringLiteral("instrumental"),
		QStringLiteral("minus"),
		QStringLiteral("минус"),
		QStringLiteral("cover"),
		QStringLiteral("tribute"),
		QStringLiteral("8d"),
		QStringLiteral("slowed"),
		QStringLiteral("reverb"),
		QStringLiteral("sped up"),
		QStringLiteral("nightcore"),
		QStringLiteral("ringtone"),
		QStringLiteral("remix"),
		QStringLiteral("live"),
		QStringLiteral("acoustic"),
		QStringLiteral("mashup"),
	};
	return kJunk;
}

bool ContainsWord(const QString &normHaystack, const QString &phrase) {
	return (QStringLiteral(" ") + normHaystack + QStringLiteral(" "))
		.contains(QStringLiteral(" ") + phrase + QStringLiteral(" "));
}

QStringList ExtractBracketFeatArtists(const QString &title) {
	static const QRegularExpression re(
		QStringLiteral("[\\(\\[\\{]\\s*(?:feat\\.?|ft\\.?|featuring|with|w/)\\s+([^\\)\\]\\}]+)[\\)\\]\\}]"),
		QRegularExpression::CaseInsensitiveOption);
	QStringList raw;
	auto it = re.globalMatch(title);
	while (it.hasNext()) {
		const auto m = it.next();
		raw << m.captured(1);
	}
	return SplitCollabArtists(raw);
}

} // namespace

QString NormalizeMusicText(const QString &input) {
	QString s = input.normalized(QString::NormalizationForm_KC).toLower();
	s.replace(QChar(0x0451), QChar(0x0435)); // ё -> е
	QString out;
	out.reserve(s.size());
	bool lastSpace = true;
	for (const QChar ch : s) {
		if (ch.isLetterOrNumber()) {
			out.append(ch);
			lastSpace = false;
		} else if (!lastSpace) {
			out.append(QLatin1Char(' '));
			lastSpace = true;
		}
	}
	return out.trimmed();
}

QString CleanMusicTitle(const QString &title) {
	static const QRegularExpression reParens(
		QStringLiteral("[\\(\\[\\{]\\s*(official(\\s+(music|lyric|audio|hd|4k))?\\s*(video|audio|visualizer)?|audio|lyrics?|lyric\\s+video|hd|hq|4k|explicit|clean|remaster(ed)?(\\s+\\d{2,4})?|radio\\s+edit|album\\s+version|original\\s+mix|full\\s+version)\\s*[\\)\\]\\}]"),
		QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression reTail(
		QStringLiteral("\\s*[-–—]\\s*(remaster(ed)?(\\s+\\d{2,4})?|official\\s+(video|audio)|lyrics?)\\s*$"),
		QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression reFeat(
		QStringLiteral("[\\(\\[\\{]\\s*(?:feat\\.?|ft\\.?|featuring|with|w/)\\s+[^\\)\\]\\}]+[\\)\\]\\}]"),
		QRegularExpression::CaseInsensitiveOption);

	QString s = title.normalized(QString::NormalizationForm_KC);
	s.remove(reParens);
	s.remove(reTail);
	s.remove(reFeat);
	return NormalizeMusicText(s);
}

QStringList SplitCollabArtists(const QStringList &artists) {
	static const QRegularExpression reSplit(
		QStringLiteral("(?:\\s*(?:,|&|\\+)\\s*|\\s+(?:feat\\.?|ft\\.?|featuring|w/|with|vs\\.?|x)\\s+)"),
		QRegularExpression::CaseInsensitiveOption);
	QSet<QString> seen;
	QStringList out;
	for (const auto &raw : artists) {
		const auto parts = raw.split(reSplit, Qt::SkipEmptyParts);
		for (const auto &p : parts) {
			const auto n = NormalizeMusicText(p);
			if (!n.isEmpty() && !seen.contains(n)) {
				seen.insert(n);
				out.push_back(n);
			}
		}
	}
	return out;
}

QString PrimaryArtistNormalized(const QStringList &artists) {
	const auto split = SplitCollabArtists(artists);
	return split.isEmpty() ? QString() : split.first();
}

QString CanonicalCacheKey(const CanonicalTrackMeta &meta) {
	if (!meta.isrc.trimmed().isEmpty()) {
		return QStringLiteral("isrc:") + meta.isrc.trimmed().toUpper();
	}
	return PrimaryArtistNormalized(meta.artists) + QStringLiteral("|") + CleanMusicTitle(meta.title);
}

QString CleanTrackSearchQuery(const QString &artist, const QString &title) {
	static const QRegularExpression reUrls(
		QStringLiteral("(?:https?://\\S+|www\\.\\S+|\\b(?:vk\\.com|vk\\.ru|t\\.me|zaycev\\.net|mp3party\\.net|audiopoisk\\.com|muzmo\\.ru|sefon\\.pro)/?\\S*)"),
		QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression reHandles(
		QStringLiteral("@[A-Za-z0-9_\\.]{3,}"),
		QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression reNoiseBrackets(
		QStringLiteral("[\\(\\[\\{]\\s*(?:(?:vk\\.com|vk\\.ru|t\\.me|audiopoisk|zaycev|mp3|320\\s*kbps?|128\\s*kbps?|flac|hq|hd|4k|explicit|clean|official\\s*(?:audio|video|music\\s*video|lyric\\s*video|visualizer)?|lyrics?|lyric\\s*video|audio|full\\s*version|original\\s*mix|radio\\s*edit|album\\s*version|single|new\\s*\\d{4}|\\d{4})[^\\)\\]\\}]*|(?:prod\\.?|beat\\s*by|produced\\s*by)\\s+[^\\)\\]\\}]+)[\\)\\]\\}]"),
		QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression reTrailingJunk(
		QStringLiteral("\\s*[-–—|]\\s*(?:official\\s*(?:audio|video|music\\s*video)|lyric\\s*video|lyrics?|audio|single|remaster(?:ed)?(?:\\s+\\d{2,4})?)\\s*$"),
		QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression reGenericArtist(
		QStringLiteral("^(?:vk\\s*музыка|vk\\s*music|unknown(?:\\s+artist)?|неизвестный(?:\\s+исполнитель)?|user\\s+\\d+|soundcloud|youtube|various\\s+artists?)$"),
		QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression reMultiSpace(QStringLiteral("\\s+"));

	auto cleanChunk = [&](QString s) -> QString {
		s = s.normalized(QString::NormalizationForm_KC);
		s.remove(reUrls);
		s.remove(reHandles);
		s.remove(reNoiseBrackets);
		s.remove(reTrailingJunk);
		s.replace(QRegularExpression(QStringLiteral("[\\r\\n\\t]+")), QStringLiteral(" "));
		s.replace(reMultiSpace, QStringLiteral(" "));
		return s.trimmed();
	};

	QString cleanArtist = cleanChunk(artist);
	if (reGenericArtist.match(cleanArtist).hasMatch()) {
		cleanArtist.clear();
	}
	QString cleanTitle = cleanChunk(title);

	// Avoid "Artist Artist - Title" when VK/SC uploads put "Artist - Title" inside title itself
	if (!cleanArtist.isEmpty() && !cleanTitle.isEmpty()) {
		const QString normA = NormalizeMusicText(cleanArtist);
		const QString normT = NormalizeMusicText(cleanTitle);
		if (!normA.isEmpty() && (normT == normA || normT.startsWith(normA + QStringLiteral(" ")))) {
			cleanArtist.clear();
		} else {
			// Also check if primary artist (before comma / feat.) is already at start of title
			const QString primA = PrimaryArtistNormalized({ cleanArtist });
			if (!primA.isEmpty() && primA.size() >= 3 && normT.startsWith(primA + QStringLiteral(" "))) {
				cleanArtist.clear();
			}
		}
	}

	QString out = cleanArtist.isEmpty()
		? cleanTitle
		: (cleanTitle.isEmpty() ? cleanArtist : (cleanArtist + QStringLiteral(" - ") + cleanTitle));
	out.replace(reMultiSpace, QStringLiteral(" "));
	out = out.trimmed();
	if (out.size() > 110) {
		out = out.left(110).trimmed();
	}
	return out;
}

QString DirectYtDlpUrlForTrack(const CanonicalTrackMeta &meta) {
	const QString extId = meta.externalId.trimmed();
	if (extId.isEmpty()) {
		return QString();
	}
	if (extId.startsWith(QStringLiteral("https://soundcloud.com/"), Qt::CaseInsensitive)
		|| extId.startsWith(QStringLiteral("https://music.youtube.com/watch?v="), Qt::CaseInsensitive)
		|| extId.startsWith(QStringLiteral("https://www.youtube.com/watch?v="), Qt::CaseInsensitive)
		|| extId.startsWith(QStringLiteral("https://youtu.be/"), Qt::CaseInsensitive)) {
		return extId;
	}
	const QString prov = meta.provider.trimmed().toLower();
	if (prov == QStringLiteral("ytmusic") || prov == QStringLiteral("youtube") || prov == QStringLiteral("yt")) {
		static const QRegularExpression reYtId(QStringLiteral("^[A-Za-z0-9_-]{11}$"));
		if (reYtId.match(extId).hasMatch()) {
			return QStringLiteral("https://music.youtube.com/watch?v=") + extId;
		}
	}
	return QString();
}

int PickBestYtDlpCandidate(
		const CanonicalTrackMeta &target,
		const std::vector<YtDlpProbeEntry> &entries) {
	if (entries.empty()) {
		return -1;
	}
	std::vector<PlayableCandidate> cands;
	cands.reserve(entries.size());
	for (int i = 0; i < int(entries.size()); ++i) {
		const auto &e = entries[i];
		if (e.url.trimmed().isEmpty() || e.isLive) {
			continue;
		}
		if (e.durationSec > 1200 && (target.durationMs <= 0 || target.durationMs < 600'000)) {
			continue; // Skip 20m+ DJ mixes / compilations for normal tracks
		}
		PlayableCandidate c;
		c.kind = PlayableCandidate::Kind::OAuthFullStream;
		c.id = e.url;
		c.title = e.title;
		c.artist = e.uploader;
		c.durationMs = std::max(0, e.durationSec) * 1000;
		// SoundCloud Go+ previews are strictly ~30s; flag them when target > 60s
		c.isPreview = (e.durationSec > 0 && e.durationSec <= 32
			&& (target.durationMs <= 0 || target.durationMs > 60'000));
		c.payloadIndex = i;
		cands.push_back(std::move(c));
	}
	if (cands.empty()) {
		return -1;
	}

	const auto strict = SelectBestFullCandidate(target, cands);
	if (strict.status == ResolveResult::Status::Found && strict.bestPayloadIndex >= 0) {
		return strict.bestPayloadIndex;
	}

	// Graceful relaxed fallback for quirky uploader names (e.g. "Various Artists - Topic" or fan channels)
	// while still strictly rejecting previews, live streams, unwanted remixes/slowed, and extreme durations.
	const QString targetCleanTitle = CleanMusicTitle(target.title);
	const QString targetRawTitle = NormalizeMusicText(target.title);
	const QStringList titleTokens = targetCleanTitle.split(QLatin1Char(' '), Qt::SkipEmptyParts);
	const QStringList artistTokens = SplitCollabArtists(target.artists);

	QSet<QString> allowedJunks;
	for (const auto &jk : JunkKeywords()) {
		if (ContainsWord(targetRawTitle, jk)) {
			allowedJunks.insert(jk);
		}
	}

	int bestIdx = -1;
	double bestScore = -1e9;
	for (const auto &c : cands) {
		if (c.isPreview) continue;
		if (target.durationMs > 60'000 && c.durationMs > 0 && c.durationMs < 45'000) continue;
		if (target.durationMs > 0 && c.durationMs > 0 && std::abs(target.durationMs - c.durationMs) > 60'000) continue;

		const QString candNormTitle = NormalizeMusicText(c.title);
		const QString candNormArtist = NormalizeMusicText(c.artist);
		bool hasUnwantedJunk = false;
		for (const auto &jk : JunkKeywords()) {
			if (allowedJunks.contains(jk)) continue;
			if (ContainsWord(candNormTitle, jk)) {
				hasUnwantedJunk = true;
				break;
			}
		}
		if (hasUnwantedJunk) continue;

		const QString combined = (candNormTitle + QStringLiteral(" ") + candNormArtist).trimmed();
		int titleHits = 0;
		for (const auto &tok : titleTokens) {
			if (tok.size() >= 2 && combined.contains(tok)) {
				++titleHits;
			}
		}
		if (titleTokens.size() > 0 && titleHits == 0) {
			continue;
		}
		const double titleCov = titleTokens.isEmpty()
			? 0.0
			: double(titleHits) / double(titleTokens.size());
		if (titleTokens.size() >= 2 && titleCov < 0.5) {
			continue;
		}

		double score = titleCov * 45.0;
		for (const auto &at : artistTokens) {
			if (!at.isEmpty() && combined.contains(at)) {
				score += 25.0;
				break;
			}
		}
		if (target.durationMs > 0 && c.durationMs > 0) {
			const int diff = std::abs(target.durationMs - c.durationMs);
			if (diff <= 5'000) score += 20.0;
			else if (diff <= 15'000) score += 10.0;
			else score -= 15.0;
		} else if (c.durationMs >= 60'000 && c.durationMs <= 480'000) {
			score += 5.0;
		}
		if (score > bestScore) {
			bestScore = score;
			bestIdx = c.payloadIndex;
		}
	}
	return (bestIdx >= 0 && bestScore >= 28.0) ? bestIdx : -1;
}

ResolveResult SelectBestFullCandidate(
		const CanonicalTrackMeta &target,
		const std::vector<PlayableCandidate> &candidates) {
	ResolveResult res;
	const QString targetCleanTitle = CleanMusicTitle(target.title);
	const QString targetRawTitle = NormalizeMusicText(target.title);
	QStringList targetArtists = SplitCollabArtists(target.artists);
	for (const auto &fa : ExtractBracketFeatArtists(target.title)) {
		if (!targetArtists.contains(fa)) targetArtists.push_back(fa);
	}
	const QString targetPrimaryArtist = targetArtists.isEmpty() ? QString() : targetArtists.first();
	const QStringList queryTokens = (targetPrimaryArtist + QStringLiteral(" ") + targetCleanTitle)
		.split(QLatin1Char(' '), Qt::SkipEmptyParts);

	QSet<QString> allowedJunks;
	for (const auto &jk : JunkKeywords()) {
		if (ContainsWord(targetRawTitle, jk)) {
			allowedJunks.insert(jk);
		}
	}

	int bestIdx = -1;
	int bestPayloadIdx = -1;
	double bestScore = -1e9;

	for (int i = 0; i < int(candidates.size()); ++i) {
		const auto &c = candidates[i];

		// 1. HARD REJECT: 30s previews & voice notes are NEVER playable full sources!
		if (c.isPreview || c.kind == PlayableCandidate::Kind::Preview30s) {
			continue;
		}
		if (c.isVoice) {
			continue;
		}

		// 2. HARD REJECT: audio < 45s when target track duration > 60s
		if (target.durationMs > 60'000 && c.durationMs > 0 && c.durationMs < 45'000) {
			continue;
		}
		// 3. HARD REJECT: extreme duration mismatch (> 45s difference) when both known
		if (target.durationMs > 0 && c.durationMs > 0) {
			const int diff = std::abs(target.durationMs - c.durationMs);
			if (diff > 45'000) {
				continue;
			}
		}

		const QString candCleanTitle = CleanMusicTitle(c.title);
		const QString candRawTitle = NormalizeMusicText(c.title);
		QStringList candArtists = SplitCollabArtists({ c.artist });
		for (const auto &fa : ExtractBracketFeatArtists(c.title)) {
			if (!candArtists.contains(fa)) candArtists.push_back(fa);
		}
		const QString candCombined = (candArtists.join(QLatin1Char(' ')) + QStringLiteral(" ") + candCleanTitle).trimmed();
		const QString candCombinedRaw = (candArtists.join(QLatin1Char(' ')) + QStringLiteral(" ") + candRawTitle).trimmed();

		// 4. HARD REJECT: cover/slowed/remix/live/minus/karaoke if NOT requested by original track!
		bool hasUnwantedJunk = false;
		for (const auto &jk : JunkKeywords()) {
			if (allowedJunks.contains(jk)) continue;
			if (ContainsWord(candRawTitle, jk) || ContainsWord(NormalizeMusicText(c.artist), jk)) {
				hasUnwantedJunk = true;
				break;
			}
		}
		if (hasUnwantedJunk) {
			continue;
		}

		double score = 0.0;

		// Exact title match (+50)
		if (!targetCleanTitle.isEmpty() && candCleanTitle == targetCleanTitle) {
			score += 50.0;
		} else if (!targetCleanTitle.isEmpty() && candCleanTitle.contains(targetCleanTitle)) {
			score += 22.0;
		}

		// Artist match (+30)
		bool artistHit = false;
		for (const auto &ta : targetArtists) {
			if (candArtists.contains(ta) || ContainsWord(candCombinedRaw, ta)) {
				artistHit = true;
				break;
			}
		}
		if (artistHit) {
			score += 30.0;
		}

		// All tokens coverage (+20)
		if (!queryTokens.isEmpty()) {
			int hits = 0;
			for (const auto &tok : queryTokens) {
				if (ContainsWord(candCombined, tok) || ContainsWord(candCombinedRaw, tok)) {
					++hits;
				}
			}
			if (hits == queryTokens.size()) {
				score += 20.0;
			} else {
				score += 12.0 * double(hits) / double(queryTokens.size());
			}
		}

		// Duration proximity: <= 3s excellent (+25), <= 7s acceptable (+10), > 15s penalty (-35)
		if (target.durationMs > 0 && c.durationMs > 0) {
			const int diff = std::abs(target.durationMs - c.durationMs);
			if (diff <= 3000) {
				score += 25.0;
			} else if (diff <= 7000) {
				score += 10.0;
			} else if (diff > 15'000) {
				score -= 35.0;
			}
		}

		// Audio quality tie-breaker: prefer lossless FLAC and higher bitrate
		if (c.isLossless) {
			score += 8.0;
		} else if (c.bitrateKbps >= 256) {
			score += 5.0;
		} else if (c.bitrateKbps >= 160) {
			score += 2.0;
		}

		// Prefer local file slightly on exact ties
		if (c.kind == PlayableCandidate::Kind::LocalFile) {
			score += 1.0;
		}

		if (score > bestScore) {
			bestScore = score;
			bestIdx = i;
			bestPayloadIdx = c.payloadIndex >= 0 ? c.payloadIndex : i;
		}
	}

	if (bestIdx >= 0 && bestScore >= 45.0) {
		res.status = ResolveResult::Status::Found;
		res.bestCandidateIndex = bestIdx;
		res.bestPayloadIndex = bestPayloadIdx;
		res.score = bestScore;
		res.reason = QStringLiteral("matched_full_source");
	} else {
		res.status = ResolveResult::Status::NotFound;
		res.reason = QStringLiteral("full_version_not_found");
	}
	return res;
}

// ============================================================================
// WaveQueueManager
// ============================================================================

void WaveQueueManager::setNormalQueue(std::vector<WaveQueueItem> items, int currentIndex) {
	_queue = std::move(items);
	_currentIndex = std::clamp(currentIndex, -1, int(_queue.size()) - 1);
	_radioActive = false;
}

void WaveQueueManager::startRadio(std::vector<WaveQueueItem> radioItems) {
	if (!_radioActive && !_queue.empty()) {
		_contextQueue = _queue;
		_contextIndex = _currentIndex;
	}
	_queue = std::move(radioItems);
	_currentIndex = _queue.empty() ? -1 : 0;
	if (_currentIndex >= 0) {
		_queue[_currentIndex].played = true;
	}
	_radioActive = true;
}

bool WaveQueueManager::restoreContextQueue() {
	if (_contextQueue.empty()) {
		_radioActive = false;
		return false;
	}
	_queue = std::move(_contextQueue);
	_currentIndex = _contextIndex;
	_contextQueue.clear();
	_contextIndex = -1;
	_radioActive = false;
	return true;
}

void WaveQueueManager::appendGenerated(const std::vector<CanonicalTrackMeta> &tracks) {
	QSet<QString> existing;
	for (const auto &it : _queue) {
		existing.insert(CanonicalCacheKey(it.meta));
	}
	for (const auto &t : tracks) {
		const auto k = CanonicalCacheKey(t);
		if (existing.contains(k)) continue;
		existing.insert(k);
		WaveQueueItem item;
		item.meta = t;
		item.queued = false;
		item.played = false;
		_queue.push_back(std::move(item));
	}
}

void WaveQueueManager::enqueueManual(const CanonicalTrackMeta &track) {
	WaveQueueItem item;
	item.meta = track;
	item.queued = true;
	item.played = false;
	const int insertPos = (_currentIndex >= 0 && _currentIndex < int(_queue.size()))
		? (_currentIndex + 1)
		: int(_queue.size());
	_queue.insert(_queue.begin() + insertPos, std::move(item));
}

int WaveQueueManager::dropDisliked(const QString &dislikedArtist, const QString &dislikedTitle) {
	QStringList badArtists = SplitCollabArtists({ dislikedArtist });
	for (const auto &fa : ExtractBracketFeatArtists(dislikedTitle)) {
		if (!badArtists.contains(fa)) badArtists.push_back(fa);
	}
	QSet<QString> badSet(badArtists.begin(), badArtists.end());
	if (badSet.isEmpty()) return 0;

	int removed = 0;
	const int startUpcoming = std::max(0, _currentIndex + 1);
	for (int i = int(_queue.size()) - 1; i >= startUpcoming; --i) {
		const auto &it = _queue[i];
		if (it.played || it.queued) {
			// NEVER touch already played or manually queued (`queued == true`) tracks!
			continue;
		}
		QStringList candArts = SplitCollabArtists(it.meta.artists);
		for (const auto &fa : ExtractBracketFeatArtists(it.meta.title)) {
			if (!candArts.contains(fa)) candArts.push_back(fa);
		}
		bool hit = false;
		for (const auto &a : candArts) {
			if (badSet.contains(a)) {
				hit = true;
				break;
			}
		}
		if (hit) {
			_queue.erase(_queue.begin() + i);
			++removed;
		}
	}
	return removed;
}

bool WaveQueueManager::hasNext() const {
	return (_currentIndex + 1) < int(_queue.size());
}

const WaveQueueItem *WaveQueueManager::current() const {
	if (_currentIndex < 0 || _currentIndex >= int(_queue.size())) return nullptr;
	return &_queue[_currentIndex];
}

const WaveQueueItem *WaveQueueManager::peekNext() const {
	const int nxt = _currentIndex + 1;
	if (nxt < 0 || nxt >= int(_queue.size())) return nullptr;
	return &_queue[nxt];
}

const WaveQueueItem *WaveQueueManager::advance() {
	if (!hasNext()) return nullptr;
	++_currentIndex;
	_queue[_currentIndex].played = true;
	return &_queue[_currentIndex];
}

int WaveQueueManager::upcomingCount() const {
	if (_currentIndex < 0) return int(_queue.size());
	return std::max(0, int(_queue.size()) - (_currentIndex + 1));
}

bool WaveQueueManager::shouldPreloadNext(double posSec, double totalDurSec) const {
	if (!hasNext() || totalDurSec < 25.0) return false;
	const double remain = totalDurSec - posSec;
	return remain <= 20.0 && remain >= 1.0;
}

QStringList WaveQueueManager::recentExcludeKeys(int maxCount) const {
	QStringList out;
	const int cap = std::min(100, std::max(1, maxCount));
	for (int i = int(_queue.size()) - 1; i >= 0 && out.size() < cap; --i) {
		const auto &m = _queue[i].meta;
		out << (PrimaryArtistNormalized(m.artists) + QStringLiteral("|") + CleanMusicTitle(m.title));
	}
	return out;
}

} // namespace Xogram::Music
