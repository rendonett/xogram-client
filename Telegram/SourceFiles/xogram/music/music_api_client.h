// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "xogram/music/music_resolver.h"

#include <QtCore/QJsonObject>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <cstdint>
#include <functional>
#include <map>
#include <vector>

class QNetworkAccessManager;
class QNetworkReply;

namespace Xogram::Music {

struct ApiArtistCard {
	QString provider;
	QString externalId;
	QString name;
	QString coverUrl;
	int fans = 0;
	int albums = 0;
};

struct ApiAlbumCard {
	QString provider;
	QString externalId;
	QString title;
	QString artist;
	QString coverUrl;
	int trackCount = 0;
};

struct ApiPlaylistCard {
	QString provider;
	QString externalId;
	QString title;
	QString creator;
	QString coverUrl;
	int trackCount = 0;
	QString publicUrl;
};

struct ApiProviderStatus {
	QString provider;
	QString status; // ok | timeout | failed | unsupported
	int trackCount = 0;
	QString error;
};

struct ApiSearchResult {
	bool ok = false;
	QString error;
	QString query;
	QString type;
	QString topResultKind; // "" | "artist" | "track"
	ApiArtistCard topArtist;
	CanonicalTrackMeta topTrack;
	std::vector<CanonicalTrackMeta> merged;
	std::vector<ApiArtistCard> artists;
	std::vector<ApiAlbumCard> albums;
	std::vector<ApiPlaylistCard> playlists;
	std::vector<ApiProviderStatus> groups;
};

struct ApiLyricsResult {
	bool ok = false;
	bool found = false;
	QString trackName;
	QString artistName;
	QString plainLyrics;
	QString syncedLyrics;
	bool instrumental = false;
};

struct ApiImportItem {
	int index = 0;
	QString rawArtist;
	QString rawTitle;
	QString status; // pending | matched | low_confidence | unmatched | skipped
	double confidence = 0.0;
	bool hasSelected = false;
	CanonicalTrackMeta selected;
	std::vector<CanonicalTrackMeta> candidates;
};

struct ApiImportJob {
	bool ok = false;
	QString error;
	QString id;
	QString name;
	QString status; // pending | running | review | saved | canceled | error
	int done = 0;
	int total = 0;
	int matched = 0;
	int lowConfidence = 0;
	int unmatched = 0;
	std::vector<ApiImportItem> items;
};

struct ApiWaveResult {
	bool ok = false;
	QString error;
	QString mode;
	QStringList sources;
	std::vector<CanonicalTrackMeta> tracks;
};

class MusicApiClient final : public QObject {
public:
	explicit MusicApiClient(QNetworkAccessManager *net, QObject *parent = nullptr);
	~MusicApiClient() override;

	void configure(const QString &baseUrl, const QString &apiKey);
	[[nodiscard]] bool isConfigured() const;
	[[nodiscard]] QString baseUrl() const { return _baseUrl; }

	uint64_t nextSearchGeneration() { return ++_searchGen; }
	void abortActiveSearch();

	void search(
		const QString &query,
		const QString &type,
		int limit,
		uint64_t generation,
		std::function<void(uint64_t gen, ApiSearchResult)> cb);

	void suggest(
		const QString &query,
		std::function<void(QStringList)> cb);

	void getLyrics(
		const QString &artist,
		const QString &title,
		const QString &album,
		int durationSec,
		std::function<void(ApiLyricsResult)> cb);

	void createImport(
		const QJsonObject &body,
		std::function<void(ApiImportJob)> cb);

	void getImport(
		const QString &jobId,
		int after,
		int limit,
		int waitSec,
		std::function<void(ApiImportJob)> cb);

	void patchImportItem(
		const QString &jobId,
		int index,
		const QString &action,
		int candidateIndex,
		std::function<void(bool ok, QString err)> cb);

	void requestWave(
		const QJsonObject &body,
		std::function<void(ApiWaveResult)> cb);

private:
	struct ETagCacheEntry {
		QString etag;
		QByteArray body;
	};

	QNetworkReply *getWithAuth(const QUrl &url, bool useETag);
	QNetworkReply *sendJsonWithAuth(const QUrl &url, const QByteArray &verb, const QJsonObject &body);
	[[nodiscard]] bool isTemporarilyUnreachable() const;
	void markUnreachable();

	QNetworkAccessManager *_net = nullptr;
	QString _baseUrl;
	QString _apiKey;
	uint64_t _searchGen = 0;
	qint64 _unreachableUntilMs = 0;
	QPointer<QNetworkReply> _activeSearchReply;
	std::map<QString, ETagCacheEntry> _etagCache;
};

} // namespace Xogram::Music
