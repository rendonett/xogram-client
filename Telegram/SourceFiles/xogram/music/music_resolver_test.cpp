// Standalone C++20 unit tests for PlaybackResolver and WaveQueueManager::dropDisliked.
#include "xogram/music/music_resolver.h"

#include <iostream>
#include <cstdlib>

using namespace Xogram::Music;

static int gFailed = 0;

#define EXPECT_TRUE(cond, msg) \
	do { \
		if (!(cond)) { \
			std::cerr << "[FAIL] " << (msg) << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
			++gFailed; \
		} else { \
			std::cout << "[PASS] " << (msg) << "\n"; \
		} \
	} while (0)

int main() {
	// Test 1: [30s preview, 212s cover, 209s original] for 210s track -> MUST pick strictly 209s original!
	{
		CanonicalTrackMeta target;
		target.title = QStringLiteral("Numb");
		target.artists = { QStringLiteral("Linkin Park") };
		target.durationMs = 210'000;

		std::vector<PlayableCandidate> cands;
		PlayableCandidate preview;
		preview.kind = PlayableCandidate::Kind::Preview30s;
		preview.id = QStringLiteral("preview_30s");
		preview.title = QStringLiteral("Numb");
		preview.artist = QStringLiteral("Linkin Park");
		preview.durationMs = 30'000;
		preview.isPreview = true;
		preview.payloadIndex = 0;

		PlayableCandidate cover;
		cover.kind = PlayableCandidate::Kind::TelegramDoc;
		cover.id = QStringLiteral("cover_212s");
		cover.title = QStringLiteral("Numb (Acoustic Cover)");
		cover.artist = QStringLiteral("Linkin Park Tribute");
		cover.durationMs = 212'000;
		cover.bitrateKbps = 320;
		cover.payloadIndex = 1;

		PlayableCandidate orig;
		orig.kind = PlayableCandidate::Kind::TelegramDoc;
		orig.id = QStringLiteral("orig_209s");
		orig.title = QStringLiteral("Numb");
		orig.artist = QStringLiteral("Linkin Park");
		orig.durationMs = 209'000;
		orig.bitrateKbps = 320;
		orig.payloadIndex = 2;

		cands.push_back(preview);
		cands.push_back(cover);
		cands.push_back(orig);

		const auto res = SelectBestFullCandidate(target, cands);
		EXPECT_TRUE(res.status == ResolveResult::Status::Found && res.bestPayloadIndex == 2,
			"PlaybackResolver selects 209s original over 30s preview and 212s cover");
	}

	// Test 2: ONLY 30s preview available -> MUST return NotFound!
	{
		CanonicalTrackMeta target;
		target.title = QStringLiteral("Blinding Lights");
		target.artists = { QStringLiteral("The Weeknd") };
		target.durationMs = 200'000;

		PlayableCandidate preview;
		preview.kind = PlayableCandidate::Kind::Preview30s;
		preview.title = QStringLiteral("Blinding Lights");
		preview.artist = QStringLiteral("The Weeknd");
		preview.durationMs = 30'000;
		preview.isPreview = true;

		PlayableCandidate shortDoc;
		shortDoc.kind = PlayableCandidate::Kind::TelegramDoc;
		shortDoc.title = QStringLiteral("Blinding Lights");
		shortDoc.artist = QStringLiteral("The Weeknd");
		shortDoc.durationMs = 30'000; // even if marked as TelegramDoc, < 45s for > 60s track MUST be rejected!

		const auto res = SelectBestFullCandidate(target, { preview, shortDoc });
		EXPECT_TRUE(res.status == ResolveResult::Status::NotFound,
			"PlaybackResolver returns NotFound when only 30s preview / <45s audio is available");
	}

	// Test 3: Voice messages & slowed/remix/live junk rejected unless requested
	{
		CanonicalTrackMeta target;
		target.title = QStringLiteral("Прованс");
		target.artists = { QStringLiteral("Ёлка") };
		target.durationMs = 205'000;

		PlayableCandidate voice;
		voice.title = QStringLiteral("Прованс");
		voice.artist = QStringLiteral("Елка");
		voice.durationMs = 205'000;
		voice.isVoice = true;

		PlayableCandidate slowed;
		slowed.title = QStringLiteral("Прованс (Slowed + Reverb)");
		slowed.artist = QStringLiteral("Елка");
		slowed.durationMs = 206'000;

		const auto res = SelectBestFullCandidate(target, { voice, slowed });
		EXPECT_TRUE(res.status == ResolveResult::Status::NotFound,
			"PlaybackResolver ignores voice messages and unwanted slowed/reverb");
	}

	// Test 4: Prefers higher bitrate / FLAC when two full originals match
	{
		CanonicalTrackMeta target;
		target.title = QStringLiteral("Get Lucky");
		target.artists = { QStringLiteral("Daft Punk") };
		target.durationMs = 248'000;

		PlayableCandidate mp3;
		mp3.title = QStringLiteral("Get Lucky");
		mp3.artist = QStringLiteral("Daft Punk");
		mp3.durationMs = 248'000;
		mp3.bitrateKbps = 128;
		mp3.payloadIndex = 10;

		PlayableCandidate flac;
		flac.title = QStringLiteral("Get Lucky");
		flac.artist = QStringLiteral("Daft Punk");
		flac.durationMs = 248'000;
		flac.isLossless = true;
		flac.bitrateKbps = 950;
		flac.payloadIndex = 20;

		const auto res = SelectBestFullCandidate(target, { mp3, flac });
		EXPECT_TRUE(res.status == ResolveResult::Status::Found && res.bestPayloadIndex == 20,
			"PlaybackResolver prefers lossless FLAC over 128kbps MP3");
	}

	// Test 5: dropDisliked("A feat. B", "Song") removes upcoming "B — Track",
	// keeps manually queued (`queued: true`) track and keeps unrelated artist "C — Other"!
	{
		WaveQueueManager qm;
		auto mkItem = [](const QString &art, const QString &title, bool queued) {
			WaveQueueItem it;
			it.meta.artists = { art };
			it.meta.title = title;
			it.meta.durationMs = 180'000;
			it.queued = queued;
			return it;
		};
		qm.setNormalQueue({ mkItem(QStringLiteral("Saved"), QStringLiteral("Context Track"), false) }, 0);
		qm.startRadio({
			mkItem(QStringLiteral("A feat. B"), QStringLiteral("Song"), false),       // index 0 (current, played)
			mkItem(QStringLiteral("B"), QStringLiteral("Track"), false),              // index 1 -> MUST be dropped!
			mkItem(QStringLiteral("B & X"), QStringLiteral("Manual Pick"), true),     // index 2 (queued=true) -> MUST survive!
			mkItem(QStringLiteral("C"), QStringLiteral("Other"), false),              // index 3 -> MUST survive!
			mkItem(QStringLiteral("D w/ A"), QStringLiteral("Collab Drop"), false),   // index 4 -> MUST be dropped!
		});

		const int removed = qm.dropDisliked(QStringLiteral("A feat. B"), QStringLiteral("Song"));
		EXPECT_TRUE(removed == 2, "dropDisliked removed exactly 2 upcoming colliding tracks");
		EXPECT_TRUE(qm.items().size() == 3, "queue retains current + manual queued + unrelated");
		EXPECT_TRUE(qm.items()[1].meta.title == QStringLiteral("Manual Pick") && qm.items()[1].queued,
			"dropDisliked preserved manually queued track even with artist B");
		EXPECT_TRUE(qm.items()[2].meta.title == QStringLiteral("Other"),
			"dropDisliked preserved unrelated artist C");

		const bool restored = qm.restoreContextQueue();
		EXPECT_TRUE(restored && qm.items().size() == 1 && qm.items()[0].meta.title == QStringLiteral("Context Track"),
			"WaveQueueManager restores saved context_queue");
	}

	// Test 6: CleanTrackSearchQuery strips VK junk, URLs, prod tags, and duplicated artist prefixes
	{
		const QString q1 = CleanTrackSearchQuery(
			QStringLiteral("Бутырка"),
			QStringLiteral("Бутырка - Аттестат в крови (vk.com/club12345) [320 kbps]"));
		EXPECT_TRUE(!q1.contains(QStringLiteral("vk.com")) && !q1.contains(QStringLiteral("320"))
			&& q1.contains(QStringLiteral("Аттестат")) && q1.count(QStringLiteral("Бутырка")) == 1,
			"CleanTrackSearchQuery strips vk.com/320kbps junk and deduplicates artist");

		const QString q2 = CleanTrackSearchQuery(
			QStringLiteral("VK Музыка"),
			QStringLiteral("PHXKHXNG - HAZY MOON JUMPSTYLE (prod. by XYZ) (Official Audio)"));
		EXPECT_TRUE(!q2.contains(QStringLiteral("VK Музыка")) && !q2.contains(QStringLiteral("prod."))
			&& !q2.contains(QStringLiteral("Official")) && q2.contains(QStringLiteral("HAZY MOON JUMPSTYLE")),
			"CleanTrackSearchQuery drops generic VK artist and prod/official noise");
	}

	// Test 7: DirectYtDlpUrlForTrack recognizes YouTube IDs & SoundCloud URLs
	{
		CanonicalTrackMeta yt;
		yt.provider = QStringLiteral("ytmusic");
		yt.externalId = QStringLiteral("dQw4w9WgXcQ");
		EXPECT_TRUE(DirectYtDlpUrlForTrack(yt) == QStringLiteral("https://music.youtube.com/watch?v=dQw4w9WgXcQ"),
			"DirectYtDlpUrlForTrack builds direct YT Music URL for 11-char ID");

		CanonicalTrackMeta vk;
		vk.provider = QStringLiteral("vk");
		vk.externalId = QStringLiteral("12345_67890");
		EXPECT_TRUE(DirectYtDlpUrlForTrack(vk).isEmpty(),
			"DirectYtDlpUrlForTrack returns empty for non-URL VK id");
	}

	// Test 8: PickBestYtDlpCandidate rejects 30s Go+ previews, live streams, slowed uploads & picks exact full match
	{
		CanonicalTrackMeta target;
		target.title = QStringLiteral("Ordinary");
		target.artists = { QStringLiteral("The Buzzhorn") };
		target.durationMs = 186'000;

		std::vector<YtDlpProbeEntry> entries = {
			{ QStringLiteral("https://soundcloud.com/a/preview"), QStringLiteral("The Buzzhorn - Ordinary"), QStringLiteral("The Buzzhorn"), 30, false },
			{ QStringLiteral("https://youtube.com/watch?v=live1"), QStringLiteral("The Buzzhorn - Ordinary"), QStringLiteral("Radio Live"), 186, true },
			{ QStringLiteral("https://youtube.com/watch?v=slow1"), QStringLiteral("The Buzzhorn - Ordinary (Slowed + Reverb)"), QStringLiteral("Slowed Vibes"), 215, false },
			{ QStringLiteral("https://youtube.com/watch?v=mix1"), QStringLiteral("The Buzzhorn - Ordinary Full Album Mix"), QStringLiteral("Rock Mixes"), 3600, false },
			{ QStringLiteral("https://youtube.com/watch?v=real1"), QStringLiteral("Ordinary"), QStringLiteral("The Buzzhorn - Topic"), 186, false },
		};
		const int idx = PickBestYtDlpCandidate(target, entries);
		EXPECT_TRUE(idx == 4,
			"PickBestYtDlpCandidate skips 30s preview, live, slowed, 1h mix and picks exact 186s Topic upload");
	}

	if (gFailed > 0) {
		std::cerr << gFailed << " test(s) FAILED.\n";
		return 1;
	}
	std::cout << "ALL CLIENT RESOLVER & WAVE TESTS PASSED!\n";
	return 0;
}
