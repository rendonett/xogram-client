// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/music/music_taste.h"

#include "ayu/libs/sqlite/sqlite3.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>

#include <algorithm>

namespace Xogram::Music {

LocalMusicStateDb &LocalMusicStateDb::Instance() {
	static LocalMusicStateDb inst;
	return inst;
}

LocalMusicStateDb::~LocalMusicStateDb() {
	if (_db) {
		sqlite3_close(static_cast<sqlite3*>(_db));
		_db = nullptr;
	}
}

void LocalMusicStateDb::ensureOpen(const QString &dbPath) {
	if (_db && _openedPath == dbPath) return;
	if (_db) {
		sqlite3_close(static_cast<sqlite3*>(_db));
		_db = nullptr;
	}
	QDir().mkpath(QFileInfo(dbPath).absolutePath());
	sqlite3 *raw = nullptr;
	if (sqlite3_open(dbPath.toUtf8().constData(), &raw) != SQLITE_OK) {
		if (raw) sqlite3_close(raw);
		return;
	}
	_db = raw;
	_openedPath = dbPath;

	const char *schema = R"SQL(
		PRAGMA journal_mode=WAL;
		PRAGMA synchronous=NORMAL;
		CREATE TABLE IF NOT EXISTS resolved_cache (
			canonical_key TEXT PRIMARY KEY,
			source_type   TEXT NOT NULL,
			local_path    TEXT NOT NULL DEFAULT '',
			tg_peer_id    INTEGER NOT NULL DEFAULT 0,
			tg_msg_id     INTEGER NOT NULL DEFAULT 0,
			duration_ms   INTEGER NOT NULL DEFAULT 0,
			updated_at    INTEGER NOT NULL
		);
		CREATE TABLE IF NOT EXISTS taste_artists (
			artist_norm  TEXT PRIMARY KEY,
			display_name TEXT NOT NULL,
			weight       REAL NOT NULL DEFAULT 0.0,
			manual_mode  TEXT NOT NULL DEFAULT 'normal',
			updated_at   INTEGER NOT NULL
		);
		CREATE TABLE IF NOT EXISTS taste_genres (
			genre_norm   TEXT PRIMARY KEY,
			weight       REAL NOT NULL DEFAULT 0.0,
			manual_mode  TEXT NOT NULL DEFAULT 'normal',
			updated_at   INTEGER NOT NULL
		);
		CREATE TABLE IF NOT EXISTS play_history (
			id           INTEGER PRIMARY KEY AUTOINCREMENT,
			exclude_key  TEXT NOT NULL,
			event        TEXT NOT NULL,
			created_at   INTEGER NOT NULL
		);
		CREATE INDEX IF NOT EXISTS idx_play_history_time ON play_history(created_at DESC);
	)SQL";
	sqlite3_exec(raw, schema, nullptr, nullptr, nullptr);
}

void LocalMusicStateDb::putBinding(const CachedPlayableBinding &b) {
	auto *db = static_cast<sqlite3*>(_db);
	if (!db || b.canonicalKey.isEmpty()) return;
	sqlite3_stmt *st = nullptr;
	const char *sql =
		"INSERT INTO resolved_cache (canonical_key, source_type, local_path, tg_peer_id, tg_msg_id, duration_ms, updated_at) "
		"VALUES (?, ?, ?, ?, ?, ?, ?) "
		"ON CONFLICT(canonical_key) DO UPDATE SET "
		"source_type=excluded.source_type, local_path=excluded.local_path, tg_peer_id=excluded.tg_peer_id, "
		"tg_msg_id=excluded.tg_msg_id, duration_ms=excluded.duration_ms, updated_at=excluded.updated_at";
	if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) == SQLITE_OK) {
		const auto k = b.canonicalKey.toUtf8();
		const auto t = b.sourceType.toUtf8();
		const auto p = b.localPath.toUtf8();
		sqlite3_bind_text(st, 1, k.constData(), k.size(), SQLITE_TRANSIENT);
		sqlite3_bind_text(st, 2, t.constData(), t.size(), SQLITE_TRANSIENT);
		sqlite3_bind_text(st, 3, p.constData(), p.size(), SQLITE_TRANSIENT);
		sqlite3_bind_int64(st, 4, static_cast<sqlite3_int64>(b.tgPeerId));
		sqlite3_bind_int64(st, 5, static_cast<sqlite3_int64>(b.tgMsgId));
		sqlite3_bind_int(st, 6, b.durationMs);
		sqlite3_bind_int64(st, 7, QDateTime::currentSecsSinceEpoch());
		sqlite3_step(st);
		sqlite3_finalize(st);
	}
}

std::optional<CachedPlayableBinding> LocalMusicStateDb::getBinding(const QString &canonicalKey) {
	auto *db = static_cast<sqlite3*>(_db);
	if (!db || canonicalKey.isEmpty()) return std::nullopt;
	sqlite3_stmt *st = nullptr;
	const char *sql =
		"SELECT source_type, local_path, tg_peer_id, tg_msg_id, duration_ms "
		"FROM resolved_cache WHERE canonical_key = ?";
	if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return std::nullopt;
	const auto k = canonicalKey.toUtf8();
	sqlite3_bind_text(st, 1, k.constData(), k.size(), SQLITE_TRANSIENT);
	std::optional<CachedPlayableBinding> res;
	if (sqlite3_step(st) == SQLITE_ROW) {
		CachedPlayableBinding b;
		b.canonicalKey = canonicalKey;
		b.sourceType = QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(st, 0)));
		b.localPath = QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(st, 1)));
		b.tgPeerId = static_cast<uint64_t>(sqlite3_column_int64(st, 2));
		b.tgMsgId = static_cast<int64_t>(sqlite3_column_int64(st, 3));
		b.durationMs = sqlite3_column_int(st, 4);
		res = std::move(b);
	}
	sqlite3_finalize(st);
	return res;
}

void LocalMusicStateDb::removeBinding(const QString &canonicalKey) {
	auto *db = static_cast<sqlite3*>(_db);
	if (!db || canonicalKey.isEmpty()) return;
	sqlite3_stmt *st = nullptr;
	if (sqlite3_prepare_v2(db, "DELETE FROM resolved_cache WHERE canonical_key = ?", -1, &st, nullptr) == SQLITE_OK) {
		const auto k = canonicalKey.toUtf8();
		sqlite3_bind_text(st, 1, k.constData(), k.size(), SQLITE_TRANSIENT);
		sqlite3_step(st);
		sqlite3_finalize(st);
	}
}

void LocalMusicStateDb::adjustArtistWeight(const QString &artistRaw, double delta) {
	auto *db = static_cast<sqlite3*>(_db);
	const QString norm = NormalizeMusicText(artistRaw);
	if (!db || norm.isEmpty()) return;
	sqlite3_stmt *st = nullptr;
	const char *sql =
		"INSERT INTO taste_artists (artist_norm, display_name, weight, manual_mode, updated_at) "
		"VALUES (?, ?, ?, 'normal', ?) "
		"ON CONFLICT(artist_norm) DO UPDATE SET "
		"weight = MAX(-3.0, MIN(5.0, taste_artists.weight + excluded.weight)), updated_at = excluded.updated_at";
	if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) == SQLITE_OK) {
		const auto n = norm.toUtf8();
		const auto d = artistRaw.trimmed().toUtf8();
		sqlite3_bind_text(st, 1, n.constData(), n.size(), SQLITE_TRANSIENT);
		sqlite3_bind_text(st, 2, d.constData(), d.size(), SQLITE_TRANSIENT);
		sqlite3_bind_double(st, 3, delta);
		sqlite3_bind_int64(st, 4, QDateTime::currentSecsSinceEpoch());
		sqlite3_step(st);
		sqlite3_finalize(st);
	}
}

void LocalMusicStateDb::appendHistory(const QString &artist, const QString &title, const QString &event) {
	auto *db = static_cast<sqlite3*>(_db);
	if (!db || title.isEmpty()) return;
	const QString exKey = PrimaryArtistNormalized({ artist }) + QStringLiteral("|") + CleanMusicTitle(title);
	sqlite3_stmt *st = nullptr;
	if (sqlite3_prepare_v2(db, "INSERT INTO play_history (exclude_key, event, created_at) VALUES (?, ?, ?)", -1, &st, nullptr) == SQLITE_OK) {
		const auto k = exKey.toUtf8();
		const auto e = event.toUtf8();
		sqlite3_bind_text(st, 1, k.constData(), k.size(), SQLITE_TRANSIENT);
		sqlite3_bind_text(st, 2, e.constData(), e.size(), SQLITE_TRANSIENT);
		sqlite3_bind_int64(st, 3, QDateTime::currentSecsSinceEpoch());
		sqlite3_step(st);
		sqlite3_finalize(st);
	}
	// Keep history bounded to latest 500 rows
	sqlite3_exec(db, "DELETE FROM play_history WHERE id NOT IN (SELECT id FROM play_history ORDER BY id DESC LIMIT 500)", nullptr, nullptr, nullptr);
}

void LocalMusicStateDb::recordCompletion(const QStringList &artists, const QString &title) {
	for (const auto &a : SplitCollabArtists(artists)) adjustArtistWeight(a, +0.35);
	appendHistory(artists.isEmpty() ? QString() : artists.first(), title, QStringLiteral("complete"));
}

void LocalMusicStateDb::recordSkip(const QStringList &artists, const QString &title) {
	for (const auto &a : SplitCollabArtists(artists)) adjustArtistWeight(a, -0.25);
	appendHistory(artists.isEmpty() ? QString() : artists.first(), title, QStringLiteral("skip"));
}

void LocalMusicStateDb::recordLike(const QStringList &artists, const QString &title) {
	for (const auto &a : SplitCollabArtists(artists)) adjustArtistWeight(a, +1.0);
	appendHistory(artists.isEmpty() ? QString() : artists.first(), title, QStringLiteral("like"));
}

void LocalMusicStateDb::recordDislike(const QStringList &artists, const QString &title) {
	for (const auto &a : SplitCollabArtists(artists)) {
		adjustArtistWeight(a, -1.5);
	}
	appendHistory(artists.isEmpty() ? QString() : artists.first(), title, QStringLiteral("dislike"));
}

void LocalMusicStateDb::setArtistManualMode(const QString &artist, const QString &mode) {
	auto *db = static_cast<sqlite3*>(_db);
	const QString norm = NormalizeMusicText(artist);
	if (!db || norm.isEmpty()) return;
	double w = 0.0;
	if (mode == QStringLiteral("more")) w = 2.5;
	else if (mode == QStringLiteral("less")) w = -0.6;
	else if (mode == QStringLiteral("hide")) w = -3.0;
	sqlite3_stmt *st = nullptr;
	const char *sql =
		"INSERT INTO taste_artists (artist_norm, display_name, weight, manual_mode, updated_at) "
		"VALUES (?, ?, ?, ?, ?) "
		"ON CONFLICT(artist_norm) DO UPDATE SET weight=excluded.weight, manual_mode=excluded.manual_mode, updated_at=excluded.updated_at";
	if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) == SQLITE_OK) {
		const auto n = norm.toUtf8();
		const auto d = artist.trimmed().toUtf8();
		const auto m = mode.toUtf8();
		sqlite3_bind_text(st, 1, n.constData(), n.size(), SQLITE_TRANSIENT);
		sqlite3_bind_text(st, 2, d.constData(), d.size(), SQLITE_TRANSIENT);
		sqlite3_bind_double(st, 3, w);
		sqlite3_bind_text(st, 4, m.constData(), m.size(), SQLITE_TRANSIENT);
		sqlite3_bind_int64(st, 5, QDateTime::currentSecsSinceEpoch());
		sqlite3_step(st);
		sqlite3_finalize(st);
	}
}

void LocalMusicStateDb::setGenreManualMode(const QString &genre, const QString &mode) {
	auto *db = static_cast<sqlite3*>(_db);
	const QString norm = NormalizeMusicText(genre);
	if (!db || norm.isEmpty()) return;
	double w = 0.0;
	if (mode == QStringLiteral("more")) w = 2.0;
	else if (mode == QStringLiteral("less")) w = -0.5;
	else if (mode == QStringLiteral("hide")) w = -2.0;
	sqlite3_stmt *st = nullptr;
	const char *sql =
		"INSERT INTO taste_genres (genre_norm, weight, manual_mode, updated_at) VALUES (?, ?, ?, ?) "
		"ON CONFLICT(genre_norm) DO UPDATE SET weight=excluded.weight, manual_mode=excluded.manual_mode, updated_at=excluded.updated_at";
	if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) == SQLITE_OK) {
		const auto n = norm.toUtf8();
		const auto m = mode.toUtf8();
		sqlite3_bind_text(st, 1, n.constData(), n.size(), SQLITE_TRANSIENT);
		sqlite3_bind_double(st, 2, w);
		sqlite3_bind_text(st, 3, m.constData(), m.size(), SQLITE_TRANSIENT);
		sqlite3_bind_int64(st, 4, QDateTime::currentSecsSinceEpoch());
		sqlite3_step(st);
		sqlite3_finalize(st);
	}
}

QJsonObject LocalMusicStateDb::exportArtistWeightsJson() {
	QJsonObject obj;
	auto *db = static_cast<sqlite3*>(_db);
	if (!db) return obj;
	sqlite3_stmt *st = nullptr;
	if (sqlite3_prepare_v2(db, "SELECT display_name, weight FROM taste_artists ORDER BY ABS(weight) DESC LIMIT 40", -1, &st, nullptr) == SQLITE_OK) {
		while (sqlite3_step(st) == SQLITE_ROW) {
			const auto name = QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(st, 0)));
			const double w = sqlite3_column_double(st, 1);
			if (!name.isEmpty()) obj[name] = w;
		}
		sqlite3_finalize(st);
	}
	return obj;
}

QJsonObject LocalMusicStateDb::exportGenreWeightsJson() {
	QJsonObject obj;
	auto *db = static_cast<sqlite3*>(_db);
	if (!db) return obj;
	sqlite3_stmt *st = nullptr;
	if (sqlite3_prepare_v2(db, "SELECT genre_norm, weight FROM taste_genres ORDER BY ABS(weight) DESC LIMIT 20", -1, &st, nullptr) == SQLITE_OK) {
		while (sqlite3_step(st) == SQLITE_ROW) {
			const auto g = QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(st, 0)));
			const double w = sqlite3_column_double(st, 1);
			if (!g.isEmpty()) obj[g] = w;
		}
		sqlite3_finalize(st);
	}
	return obj;
}

QStringList LocalMusicStateDb::recentHistoryExcludes(int maxCount) {
	QStringList out;
	auto *db = static_cast<sqlite3*>(_db);
	if (!db) return out;
	sqlite3_stmt *st = nullptr;
	const int cap = std::clamp(maxCount, 1, 100);
	if (sqlite3_prepare_v2(db, "SELECT DISTINCT exclude_key FROM play_history ORDER BY id DESC LIMIT ?", -1, &st, nullptr) == SQLITE_OK) {
		sqlite3_bind_int(st, 1, cap);
		while (sqlite3_step(st) == SQLITE_ROW) {
			out << QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(st, 0)));
		}
		sqlite3_finalize(st);
	}
	return out;
}

} // namespace Xogram::Music
