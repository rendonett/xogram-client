// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/music/music_api_client.h"

#include <QtCore/QDateTime>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace Xogram::Music {
namespace {

CanonicalTrackMeta ParseCanonicalTrack(const QJsonObject &o) {
	CanonicalTrackMeta t;
	const auto ref = o[QStringLiteral("ref")].toObject();
	t.provider = ref[QStringLiteral("provider")].toString();
	t.externalId = ref[QStringLiteral("external_id")].toString();
	t.title = o[QStringLiteral("title")].toString();
	for (const auto &av : o[QStringLiteral("artists")].toArray()) {
		const auto s = av.toString().trimmed();
		if (!s.isEmpty()) t.artists << s;
	}
	t.album = o[QStringLiteral("album")].toString();
	t.durationMs = o[QStringLiteral("duration_ms")].toInt();
	t.isrc = o[QStringLiteral("isrc")].toString();
	t.coverUrl = o[QStringLiteral("cover_url")].toString();
	t.previewUrl = o[QStringLiteral("preview_url")].toString();
	t.explicitLyrics = o[QStringLiteral("explicit")].toBool(false);
	t.lyricsSnippet = o[QStringLiteral("lyrics_snippet")].toString();
	for (const auto &sv : o[QStringLiteral("sources")].toArray()) {
		const auto p = sv.toObject()[QStringLiteral("provider")].toString().toUpper();
		if (!p.isEmpty() && !t.sourceBadges.contains(p)) {
			t.sourceBadges << p;
		}
	}
	if (t.sourceBadges.isEmpty() && !t.provider.isEmpty()) {
		t.sourceBadges << t.provider.toUpper();
	}
	return t;
}

ApiArtistCard ParseArtist(const QJsonObject &o) {
	ApiArtistCard a;
	const auto ref = o[QStringLiteral("ref")].toObject();
	a.provider = ref[QStringLiteral("provider")].toString();
	a.externalId = ref[QStringLiteral("external_id")].toString();
	a.name = o[QStringLiteral("name")].toString();
	a.coverUrl = o[QStringLiteral("cover_url")].toString();
	a.fans = o[QStringLiteral("fans")].toInt();
	a.albums = o[QStringLiteral("albums")].toInt();
	return a;
}

ApiImportJob ParseImportJob(const QJsonObject &o) {
	ApiImportJob j;
	j.ok = true;
	j.id = o[QStringLiteral("id")].toString();
	j.name = o[QStringLiteral("name")].toString();
	j.status = o[QStringLiteral("status")].toString();
	j.error = o[QStringLiteral("error")].toString();
	const auto pr = o[QStringLiteral("progress")].toObject();
	j.done = pr[QStringLiteral("done")].toInt();
	j.total = pr[QStringLiteral("total")].toInt();
	j.matched = pr[QStringLiteral("matched")].toInt();
	j.lowConfidence = pr[QStringLiteral("low_confidence")].toInt();
	j.unmatched = pr[QStringLiteral("unmatched")].toInt();
	for (const auto &iv : o[QStringLiteral("items")].toArray()) {
		const auto io = iv.toObject();
		ApiImportItem it;
		it.index = io[QStringLiteral("index")].toInt();
		const auto raw = io[QStringLiteral("raw")].toObject();
		it.rawArtist = raw[QStringLiteral("artist")].toString();
		it.rawTitle = raw[QStringLiteral("title")].toString();
		if (it.rawTitle.isEmpty()) it.rawTitle = raw[QStringLiteral("raw_line")].toString();
		it.status = io[QStringLiteral("status")].toString();
		it.confidence = io[QStringLiteral("confidence")].toDouble();
		if (io.contains(QStringLiteral("selected")) && io[QStringLiteral("selected")].isObject()) {
			it.hasSelected = true;
			it.selected = ParseCanonicalTrack(io[QStringLiteral("selected")].toObject());
		}
		for (const auto &cv : io[QStringLiteral("candidates")].toArray()) {
			it.candidates.push_back(ParseCanonicalTrack(cv.toObject()));
		}
		j.items.push_back(std::move(it));
	}
	return j;
}

} // namespace

MusicApiClient::MusicApiClient(QNetworkAccessManager *net, QObject *parent)
: QObject(parent)
, _net(net) {
}

MusicApiClient::~MusicApiClient() {
	abortActiveSearch();
}

void MusicApiClient::configure(const QString &baseUrl, const QString &apiKey) {
	_baseUrl = baseUrl.trimmed();
	while (_baseUrl.endsWith(QLatin1Char('/'))) _baseUrl.chop(1);
	_apiKey = apiKey.trimmed();
	_unreachableUntilMs = 0;
}

bool MusicApiClient::isTemporarilyUnreachable() const {
	return _unreachableUntilMs > 0 && QDateTime::currentMSecsSinceEpoch() < _unreachableUntilMs;
}

void MusicApiClient::markUnreachable() {
	_unreachableUntilMs = QDateTime::currentMSecsSinceEpoch() + 60000;
}

bool MusicApiClient::isConfigured() const {
	return !_baseUrl.isEmpty();
}

void MusicApiClient::abortActiveSearch() {
	if (_activeSearchReply) {
		_activeSearchReply->abort();
		_activeSearchReply->deleteLater();
		_activeSearchReply = nullptr;
	}
}

QNetworkReply *MusicApiClient::getWithAuth(const QUrl &url, bool useETag) {
	QNetworkRequest req(url);
	req.setTransferTimeout(2200);
	req.setRawHeader("User-Agent", "xogram-client/1.0");
	req.setRawHeader("Accept", "application/json");
	if (!_apiKey.isEmpty()) {
		req.setRawHeader("X-Xogram-Api-Key", _apiKey.toUtf8());
	}
	if (useETag) {
		const auto it = _etagCache.find(url.toString());
		if (it != _etagCache.end() && !it->second.etag.isEmpty()) {
			req.setRawHeader("If-None-Match", it->second.etag.toUtf8());
		}
	}
	return _net->get(req);
}

QNetworkReply *MusicApiClient::sendJsonWithAuth(const QUrl &url, const QByteArray &verb, const QJsonObject &body) {
	QNetworkRequest req(url);
	req.setTransferTimeout(2500);
	req.setRawHeader("User-Agent", "xogram-client/1.0");
	req.setRawHeader("Accept", "application/json");
	req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
	if (!_apiKey.isEmpty()) {
		req.setRawHeader("X-Xogram-Api-Key", _apiKey.toUtf8());
	}
	const QByteArray payload = QJsonDocument(body).toJson(QJsonDocument::Compact);
	return _net->sendCustomRequest(req, verb, payload);
}

void MusicApiClient::search(
		const QString &query,
		const QString &type,
		int limit,
		uint64_t generation,
		std::function<void(uint64_t gen, ApiSearchResult)> cb) {
	abortActiveSearch();
	if (!isConfigured() || isTemporarilyUnreachable()) {
		ApiSearchResult err;
		err.error = QStringLiteral("xogram-music-api unavailable");
		if (cb) cb(generation, std::move(err));
		return;
	}
	QUrl url(_baseUrl + QStringLiteral("/v1/search"));
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("q"), query);
	q.addQueryItem(QStringLiteral("type"), type.isEmpty() ? QStringLiteral("all") : type);
	q.addQueryItem(QStringLiteral("limit"), QString::number(limit));
	url.setQuery(q);

	auto *rep = getWithAuth(url, true);
	_activeSearchReply = rep;
	const auto urlKey = url.toString();
	const auto weak = QPointer<MusicApiClient>(this);
	connect(rep, &QNetworkReply::finished, this, [=] {
		rep->deleteLater();
		if (!weak || weak->_searchGen != generation) return;
		if (weak->_activeSearchReply == rep) weak->_activeSearchReply = nullptr;

		const int code = rep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		QByteArray body;
		if (code == 304) {
			const auto it = weak->_etagCache.find(urlKey);
			if (it != weak->_etagCache.end()) body = it->second.body;
		} else if (rep->error() == QNetworkReply::NoError) {
			body = rep->readAll();
			const QString etag = QString::fromLatin1(rep->rawHeader("ETag")).trimmed();
			if (!etag.isEmpty() && !body.isEmpty()) {
				if (weak->_etagCache.size() > 128) weak->_etagCache.clear();
				weak->_etagCache[urlKey] = { etag, body };
			}
		} else {
			if (code == 0) weak->markUnreachable();
			ApiSearchResult res;
			res.error = QStringLiteral("API HTTP %1: %2").arg(code).arg(rep->errorString());
			if (cb) cb(generation, std::move(res));
			return;
		}

		const auto root = QJsonDocument::fromJson(body).object();
		ApiSearchResult res;
		res.ok = true;
		res.query = root[QStringLiteral("query")].toString();
		res.type = root[QStringLiteral("type")].toString();
		if (root.contains(QStringLiteral("top_result")) && root[QStringLiteral("top_result")].isObject()) {
			const auto tr = root[QStringLiteral("top_result")].toObject();
			res.topResultKind = tr[QStringLiteral("kind")].toString();
			if (res.topResultKind == QStringLiteral("artist")) {
				res.topArtist = ParseArtist(tr[QStringLiteral("artist")].toObject());
			} else if (res.topResultKind == QStringLiteral("track")) {
				res.topTrack = ParseCanonicalTrack(tr[QStringLiteral("track")].toObject());
			}
		}
		for (const auto &v : root[QStringLiteral("merged")].toArray()) {
			res.merged.push_back(ParseCanonicalTrack(v.toObject()));
		}
		for (const auto &v : root[QStringLiteral("artists")].toArray()) {
			res.artists.push_back(ParseArtist(v.toObject()));
		}
		for (const auto &v : root[QStringLiteral("albums")].toArray()) {
			const auto o = v.toObject();
			ApiAlbumCard al;
			const auto ref = o[QStringLiteral("ref")].toObject();
			al.provider = ref[QStringLiteral("provider")].toString();
			al.externalId = ref[QStringLiteral("external_id")].toString();
			al.title = o[QStringLiteral("title")].toString();
			al.artist = o[QStringLiteral("artist")].toString();
			al.coverUrl = o[QStringLiteral("cover_url")].toString();
			al.trackCount = o[QStringLiteral("track_count")].toInt();
			res.albums.push_back(std::move(al));
		}
		for (const auto &v : root[QStringLiteral("playlists")].toArray()) {
			const auto o = v.toObject();
			ApiPlaylistCard pl;
			const auto ref = o[QStringLiteral("ref")].toObject();
			pl.provider = ref[QStringLiteral("provider")].toString();
			pl.externalId = ref[QStringLiteral("external_id")].toString();
			pl.title = o[QStringLiteral("title")].toString();
			pl.creator = o[QStringLiteral("creator")].toString();
			pl.coverUrl = o[QStringLiteral("cover_url")].toString();
			pl.trackCount = o[QStringLiteral("track_count")].toInt();
			pl.publicUrl = o[QStringLiteral("public_url")].toString();
			res.playlists.push_back(std::move(pl));
		}
		for (const auto &v : root[QStringLiteral("groups")].toArray()) {
			const auto o = v.toObject();
			ApiProviderStatus ps;
			ps.provider = o[QStringLiteral("provider")].toString();
			ps.status = o[QStringLiteral("status")].toString();
			ps.trackCount = o[QStringLiteral("tracks")].toArray().size();
			ps.error = o[QStringLiteral("error")].toString();
			res.groups.push_back(std::move(ps));
		}
		if (cb) cb(generation, std::move(res));
	});
}

void MusicApiClient::suggest(const QString &query, std::function<void(QStringList)> cb) {
	if (!isConfigured() || query.trimmed().isEmpty()) {
		if (cb) cb({});
		return;
	}
	QUrl url(_baseUrl + QStringLiteral("/v1/suggest"));
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("q"), query);
	url.setQuery(q);
	auto *rep = getWithAuth(url, true);
	connect(rep, &QNetworkReply::finished, this, [=] {
		rep->deleteLater();
		QStringList out;
		if (rep->error() == QNetworkReply::NoError) {
			const auto arr = QJsonDocument::fromJson(rep->readAll()).object()[QStringLiteral("suggestions")].toArray();
			for (const auto &v : arr) out << v.toString();
		}
		if (cb) cb(out);
	});
}

void MusicApiClient::getLyrics(
		const QString &artist,
		const QString &title,
		const QString &album,
		int durationSec,
		std::function<void(ApiLyricsResult)> cb) {
	if (!isConfigured()) {
		if (cb) cb({});
		return;
	}
	QUrl url(_baseUrl + QStringLiteral("/v1/lyrics"));
	QUrlQuery q;
	if (!artist.isEmpty()) q.addQueryItem(QStringLiteral("artist"), artist);
	q.addQueryItem(QStringLiteral("title"), title);
	if (!album.isEmpty()) q.addQueryItem(QStringLiteral("album"), album);
	if (durationSec > 0) q.addQueryItem(QStringLiteral("duration"), QString::number(durationSec));
	url.setQuery(q);
	auto *rep = getWithAuth(url, true);
	const auto urlKey = url.toString();
	const auto weak = QPointer<MusicApiClient>(this);
	connect(rep, &QNetworkReply::finished, this, [=] {
		rep->deleteLater();
		if (!weak) return;
		const int code = rep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		QByteArray body;
		if (code == 304) {
			const auto it = weak->_etagCache.find(urlKey);
			if (it != weak->_etagCache.end()) body = it->second.body;
		} else if (rep->error() == QNetworkReply::NoError) {
			body = rep->readAll();
			const QString etag = QString::fromLatin1(rep->rawHeader("ETag")).trimmed();
			if (!etag.isEmpty() && !body.isEmpty()) weak->_etagCache[urlKey] = { etag, body };
		} else {
			if (cb) cb({});
			return;
		}
		const auto o = QJsonDocument::fromJson(body).object();
		ApiLyricsResult res;
		res.ok = true;
		res.found = o[QStringLiteral("found")].toBool();
		res.trackName = o[QStringLiteral("track_name")].toString();
		res.artistName = o[QStringLiteral("artist_name")].toString();
		res.plainLyrics = o[QStringLiteral("plain_lyrics")].toString();
		res.syncedLyrics = o[QStringLiteral("synced_lyrics")].toString();
		res.instrumental = o[QStringLiteral("instrumental")].toBool();
		if (cb) cb(std::move(res));
	});
}

void MusicApiClient::createImport(const QJsonObject &body, std::function<void(ApiImportJob)> cb) {
	if (!isConfigured()) {
		ApiImportJob err;
		err.error = QStringLiteral("xogram-music-api URL not configured");
		if (cb) cb(std::move(err));
		return;
	}
	auto *rep = sendJsonWithAuth(QUrl(_baseUrl + QStringLiteral("/v1/imports")), "POST", body);
	connect(rep, &QNetworkReply::finished, this, [=] {
		rep->deleteLater();
		const auto raw = rep->readAll();
		if (rep->error() != QNetworkReply::NoError) {
			ApiImportJob err;
			err.error = QJsonDocument::fromJson(raw).object()[QStringLiteral("error")].toString(rep->errorString());
			if (cb) cb(std::move(err));
			return;
		}
		if (cb) cb(ParseImportJob(QJsonDocument::fromJson(raw).object()));
	});
}

void MusicApiClient::getImport(
		const QString &jobId,
		int after,
		int limit,
		int waitSec,
		std::function<void(ApiImportJob)> cb) {
	if (!isConfigured()) return;
	QUrl url(_baseUrl + QStringLiteral("/v1/imports/") + jobId);
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("after"), QString::number(after));
	q.addQueryItem(QStringLiteral("limit"), QString::number(limit));
	if (waitSec > 0) q.addQueryItem(QStringLiteral("wait"), QString::number(waitSec));
	url.setQuery(q);
	auto *rep = getWithAuth(url, false);
	connect(rep, &QNetworkReply::finished, this, [=] {
		rep->deleteLater();
		if (rep->error() != QNetworkReply::NoError) {
			ApiImportJob err;
			err.error = rep->errorString();
			if (cb) cb(std::move(err));
			return;
		}
		if (cb) cb(ParseImportJob(QJsonDocument::fromJson(rep->readAll()).object()));
	});
}

void MusicApiClient::patchImportItem(
		const QString &jobId,
		int index,
		const QString &action,
		int candidateIndex,
		std::function<void(bool ok, QString err)> cb) {
	if (!isConfigured()) return;
	QUrl url(_baseUrl + QStringLiteral("/v1/imports/%1/items/%2").arg(jobId).arg(index));
	QJsonObject body;
	body[QStringLiteral("action")] = action;
	body[QStringLiteral("candidate_index")] = candidateIndex;
	auto *rep = sendJsonWithAuth(url, "PATCH", body);
	connect(rep, &QNetworkReply::finished, this, [=] {
		rep->deleteLater();
		if (rep->error() != QNetworkReply::NoError) {
			if (cb) cb(false, rep->errorString());
			return;
		}
		if (cb) cb(true, QString());
	});
}

void MusicApiClient::requestWave(const QJsonObject &body, std::function<void(ApiWaveResult)> cb) {
	if (!isConfigured() || isTemporarilyUnreachable()) {
		ApiWaveResult err;
		err.error = QStringLiteral("xogram-music-api unavailable");
		if (cb) cb(std::move(err));
		return;
	}
	auto *rep = sendJsonWithAuth(QUrl(_baseUrl + QStringLiteral("/v1/wave")), "POST", body);
	const auto weak = QPointer<MusicApiClient>(this);
	connect(rep, &QNetworkReply::finished, this, [=] {
		rep->deleteLater();
		if (rep->error() != QNetworkReply::NoError) {
			const int code = rep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
			if (weak && code == 0) weak->markUnreachable();
			ApiWaveResult err;
			err.error = rep->errorString();
			if (cb) cb(std::move(err));
			return;
		}
		const auto root = QJsonDocument::fromJson(rep->readAll()).object();
		ApiWaveResult res;
		res.ok = true;
		res.mode = root[QStringLiteral("mode")].toString();
		for (const auto &sv : root[QStringLiteral("sources")].toArray()) res.sources << sv.toString();
		for (const auto &tv : root[QStringLiteral("tracks")].toArray()) {
			res.tracks.push_back(ParseCanonicalTrack(tv.toObject()));
		}
		if (cb) cb(std::move(res));
	});
}

} // namespace Xogram::Music
