// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "xogram/music/music_resolver.h"

#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <cstdint>
#include <map>
#include <optional>

namespace Xogram::Music {

struct CachedPlayableBinding {
	QString canonicalKey;
	QString sourceType; // "local" | "telegram" | "oauth_cache"
	QString localPath;
	uint64_t tgPeerId = 0;
	int64_t tgMsgId = 0;
	int durationMs = 0;
};

class LocalMusicStateDb {
public:
	static LocalMusicStateDb &Instance();

	void ensureOpen(const QString &dbPath);

	// CanonicalTrack -> PlayableSource binding cache
	void putBinding(const CachedPlayableBinding &b);
	[[nodiscard]] std::optional<CachedPlayableBinding> getBinding(const QString &canonicalKey);
	void removeBinding(const QString &canonicalKey);

	// TasteProfile: completions, skips, likes, dislikes, manual artist/genre weights
	void recordCompletion(const QStringList &artists, const QString &title);
	void recordSkip(const QStringList &artists, const QString &title);
	void recordLike(const QStringList &artists, const QString &title);
	void recordDislike(const QStringList &artists, const QString &title);
	void setArtistManualMode(const QString &artist, const QString &mode); // more | normal | less | hide
	void setGenreManualMode(const QString &genre, const QString &mode);

	[[nodiscard]] QJsonObject exportArtistWeightsJson();
	[[nodiscard]] QJsonObject exportGenreWeightsJson();
	[[nodiscard]] QStringList recentHistoryExcludes(int maxCount = 100);

private:
	LocalMusicStateDb() = default;
	~LocalMusicStateDb();

	void adjustArtistWeight(const QString &artistRaw, double delta);
	void appendHistory(const QString &artist, const QString &title, const QString &event);

	void *_db = nullptr; // sqlite3*
	QString _openedPath;
};

} // namespace Xogram::Music
