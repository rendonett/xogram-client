// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/music/music_account_sync.h"

#include "ayu/libs/sqlite/sqlite3.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <memory>

namespace Xogram::Music {
namespace {

constexpr const char *kDesktopUserAgent =
	"Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";
constexpr const char *kMobileUserAgent =
	"Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36";

[[nodiscard]] TrackSource PlatformToSource(const QString &platformId) {
	if (platformId == QStringLiteral("vk")) return TrackSource::VkMusic;
	if (platformId == QStringLiteral("yandex")) return TrackSource::YandexMusic;
	if (platformId == QStringLiteral("youtube")) return TrackSource::YouTube;
	if (platformId == QStringLiteral("soundcloud")) return TrackSource::SoundCloud;
	if (platformId == QStringLiteral("spotify")) return TrackSource::Spotify;
	return TrackSource::WebLink;
}

[[nodiscard]] bool DomainMatches(const QString &rawHost, const QStringList &suffixes) {
	if (suffixes.isEmpty()) return true;
	QString h = rawHost.trimmed().toLower();
	while (h.startsWith(QLatin1Char('.'))) h.remove(0, 1);
	for (const auto &rawSuf : suffixes) {
		QString s = rawSuf.trimmed().toLower();
		while (s.startsWith(QLatin1Char('.'))) s.remove(0, 1);
		if (h == s || h.endsWith(QLatin1Char('.') + s)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] int ParseDurationText(const QString &txt) {
	static const QRegularExpression re(QStringLiteral("(?:(\\d+):)?(\\d{1,2}):(\\d{2})"));
	const auto m = re.match(txt);
	if (!m.hasMatch()) return 0;
	const int hrs = m.captured(1).isEmpty() ? 0 : m.captured(1).toInt();
	const int mins = m.captured(2).toInt();
	const int secs = m.captured(3).toInt();
	return hrs * 3600 + mins * 60 + secs;
}

[[nodiscard]] QString UnescapeHtmlEntities(QString s) {
	s.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
	s.replace(QStringLiteral("&#34;"), QStringLiteral("\""));
	s.replace(QStringLiteral("&apos;"), QStringLiteral("'"));
	s.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
	s.replace(QStringLiteral("&#039;"), QStringLiteral("'"));
	s.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
	s.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
	s.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
	return s;
}

[[nodiscard]] QString DedupKey(const QString &artist, const QString &title) {
	return (artist.trimmed() + QStringLiteral("|") + title.trimmed()).toLower().simplified();
}

SyncedCollection &EnsureCollection(
		SyncResult &out,
		const QString &id,
		const QString &name,
		bool isLikes,
		TrackSource src) {
	for (auto &c : out.collections) {
		if (c.id == id) return c;
	}
	SyncedCollection col;
	col.id = id;
	col.name = name;
	col.isLikes = isLikes;
	col.source = src;
	out.collections.push_back(std::move(col));
	return out.collections.back();
}

void AppendUniqueTrack(SyncedCollection &col, QSet<QString> &seen, MusicTrack mt) {
	mt.title = mt.title.trimmed();
	mt.artist = mt.artist.trimmed();
	if (mt.title.isEmpty()) return;
	const QString key = DedupKey(mt.artist, mt.title);
	if (seen.contains(key)) return;
	seen.insert(key);
	col.tracks.push_back(std::move(mt));
}

QNetworkRequest MakeAuthedRequest(
		const QUrl &url,
		const QString &cookieHeader,
		const char *ua = kDesktopUserAgent) {
	QNetworkRequest req(url);
	req.setTransferTimeout(12000);
	req.setRawHeader("User-Agent", ua);
	req.setRawHeader("Accept", "application/json, text/html, */*;q=0.8");
	req.setRawHeader("Accept-Language", "ru-RU,ru;q=0.9,en-US;q=0.8,en;q=0.7");
	if (!cookieHeader.isEmpty()) {
		req.setRawHeader("Cookie", cookieHeader.toUtf8());
	}
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	return req;
}

void AppendTrackFromVkTuple(
		const QJsonArray &arr,
		SyncedCollection &col,
		QSet<QString> &seen) {
	if (arr.size() < 6) return;
	const QString title = UnescapeHtmlEntities(arr[3].toString().trimmed());
	const QString artist = UnescapeHtmlEntities(arr[4].toString().trimmed());
	if (title.isEmpty()) return;
	MusicTrack mt;
	const qint64 aid = arr[0].toVariant().toLongLong();
	const qint64 oid = arr[1].toVariant().toLongLong();
	mt.id = (aid != 0 && oid != 0)
		? QStringLiteral("%1_%2").arg(oid).arg(aid)
		: QStringLiteral("vk_%1").arg(col.tracks.size());
	mt.providerTrackId = mt.id;
	mt.title = title;
	mt.artist = artist.isEmpty() ? QStringLiteral("VK Музыка") : artist;
	mt.durationSec = std::max(0, arr[5].toInt(0));
	if (arr.size() > 14 && arr[14].isString()) {
		const auto parts = arr[14].toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
		if (!parts.isEmpty()) mt.coverUrl = parts.last().trimmed();
	}
	mt.source = TrackSource::VkMusic;
	AppendUniqueTrack(col, seen, std::move(mt));
}

void WalkVkJsonValue(
		const QJsonValue &val,
		SyncedCollection &defaultCol,
		QSet<QString> &defaultSeen,
		SyncResult &out,
		int depth) {
	if (depth > 14) return;
	if (val.isArray()) {
		const auto arr = val.toArray();
		// Detect compact VK audio tuple: [audio_id:num, owner_id:num, str, title:str, artist:str, dur:num, ...]
		if (arr.size() >= 6
			&& (arr[0].isDouble() || arr[0].isString())
			&& (arr[1].isDouble() || arr[1].isString())
			&& arr[3].isString() && arr[4].isString()
			&& arr[5].isDouble()
			&& !arr[3].toString().trimmed().isEmpty()) {
			const qint64 aid = arr[0].toVariant().toLongLong();
			const qint64 oid = arr[1].toVariant().toLongLong();
			const int dur = arr[5].toInt(0);
			if (aid > 0 && oid != 0 && dur > 0 && dur < 36000) {
				AppendTrackFromVkTuple(arr, defaultCol, defaultSeen);
				return;
			}
		}
		for (const auto &el : arr) {
			WalkVkJsonValue(el, defaultCol, defaultSeen, out, depth + 1);
		}
		return;
	}
	if (!val.isObject()) return;
	const auto obj = val.toObject();

	// Modern VK API / VKUI catalog audio object
	if (obj.contains(QStringLiteral("artist"))
		&& obj.contains(QStringLiteral("title"))
		&& obj.contains(QStringLiteral("duration"))
		&& obj[QStringLiteral("title")].isString()
		&& obj[QStringLiteral("artist")].isString()) {
		const int dur = obj[QStringLiteral("duration")].toInt(0);
		if (dur > 0 && dur < 36000) {
			MusicTrack mt;
			const qint64 aid = obj[QStringLiteral("id")].toVariant().toLongLong();
			const qint64 oid = obj[QStringLiteral("owner_id")].toVariant().toLongLong();
			mt.id = (aid > 0 && oid != 0)
				? QStringLiteral("%1_%2").arg(oid).arg(aid)
				: QStringLiteral("vk_%1").arg(defaultCol.tracks.size());
			mt.providerTrackId = mt.id;
			mt.title = UnescapeHtmlEntities(obj[QStringLiteral("title")].toString().trimmed());
			mt.artist = UnescapeHtmlEntities(obj[QStringLiteral("artist")].toString().trimmed());
			mt.durationSec = dur;
			mt.source = TrackSource::VkMusic;
			if (obj[QStringLiteral("album")].isObject()) {
				const auto alb = obj[QStringLiteral("album")].toObject();
				mt.album = alb[QStringLiteral("title")].toString().trimmed();
				const auto th = alb[QStringLiteral("thumb")].toObject();
				for (const auto *k : { "photo_600", "photo_300", "photo_270", "photo_135", "photo_68" }) {
					const QString u = th[QLatin1String(k)].toString();
					if (!u.isEmpty()) { mt.coverUrl = u; break; }
				}
			}
			AppendUniqueTrack(defaultCol, defaultSeen, std::move(mt));
			return;
		}
	}

	// Playlist object carrying inline tracks/audios
	if (obj.contains(QStringLiteral("title"))
		&& obj[QStringLiteral("title")].isString()
		&& (obj[QStringLiteral("audios")].isArray() || obj[QStringLiteral("list")].isArray())) {
		const QString plTitle = UnescapeHtmlEntities(obj[QStringLiteral("title")].toString().trimmed());
		const QString plId = QStringLiteral("vk_pl_%1_%2")
			.arg(obj[QStringLiteral("owner_id")].toVariant().toString())
			.arg(obj[QStringLiteral("id")].toVariant().toString());
		if (!plTitle.isEmpty() && obj.contains(QStringLiteral("id"))) {
			auto &plCol = EnsureCollection(out, plId, plTitle, false, TrackSource::VkMusic);
			QSet<QString> plSeen;
			for (const auto &t : plCol.tracks) plSeen.insert(DedupKey(t.artist, t.title));
			if (obj[QStringLiteral("audios")].isArray()) {
				WalkVkJsonValue(obj[QStringLiteral("audios")], plCol, plSeen, out, depth + 1);
			}
			if (obj[QStringLiteral("list")].isArray()) {
				WalkVkJsonValue(obj[QStringLiteral("list")], plCol, plSeen, out, depth + 1);
			}
			return;
		}
	}

	for (auto it = obj.begin(); it != obj.end(); ++it) {
		WalkVkJsonValue(it.value(), defaultCol, defaultSeen, out, depth + 1);
	}
}

void WalkYoutubeJsonValue(
		const QJsonValue &val,
		SyncedCollection &col,
		QSet<QString> &seen,
		QStringList &discoveredPlaylists,
		int depth) {
	if (depth > 22) return;
	if (val.isArray()) {
		for (const auto &el : val.toArray()) {
			WalkYoutubeJsonValue(el, col, seen, discoveredPlaylists, depth + 1);
		}
		return;
	}
	if (!val.isObject()) return;
	const auto obj = val.toObject();

	// 1. Track row: musicResponsiveListItemRenderer
	if (obj.contains(QStringLiteral("musicResponsiveListItemRenderer"))) {
		const auto r = obj[QStringLiteral("musicResponsiveListItemRenderer")].toObject();
		const auto flexCols = r[QStringLiteral("flexColumns")].toArray();
		QString title;
		QStringList artists;
		int durSec = 0;

		auto extractRunsText = [](const QJsonObject &colObj) {
			QStringList outRuns;
			const auto runs = colObj[QStringLiteral("musicResponsiveListItemFlexColumnRenderer")]
				.toObject()[QStringLiteral("text")].toObject()[QStringLiteral("runs")].toArray();
			for (const auto &rv : runs) {
				const QString t = rv.toObject()[QStringLiteral("text")].toString().trimmed();
				if (!t.isEmpty()) outRuns << t;
			}
			return outRuns;
		};

		if (flexCols.size() >= 1) {
			const auto r0 = extractRunsText(flexCols[0].toObject());
			if (!r0.isEmpty()) title = r0.join(QString());
		}
		if (flexCols.size() >= 2) {
			const auto runs = flexCols[1].toObject()[QStringLiteral("musicResponsiveListItemFlexColumnRenderer")]
				.toObject()[QStringLiteral("text")].toObject()[QStringLiteral("runs")].toArray();
			for (const auto &rv : runs) {
				const auto ro = rv.toObject();
				const QString t = ro[QStringLiteral("text")].toString().trimmed();
				if (t.isEmpty() || t == QStringLiteral("•") || t == QStringLiteral("&") || t == QStringLiteral(",")) continue;
				const int maybeDur = ParseDurationText(t);
				if (maybeDur > 0 && t.size() <= 8) {
					if (durSec == 0) durSec = maybeDur;
					continue;
				}
				const auto pageType = ro[QStringLiteral("navigationEndpoint")].toObject()
					[QStringLiteral("browseEndpoint")].toObject()
					[QStringLiteral("browseEndpointContextSupportedConfigs")].toObject()
					[QStringLiteral("browseEndpointContextMusicConfig")].toObject()
					[QStringLiteral("pageType")].toString();
				if (pageType.contains(QStringLiteral("ALBUM"), Qt::CaseInsensitive)) continue;
				if (t.contains(QStringLiteral("просмотр"), Qt::CaseInsensitive)
					|| t.contains(QStringLiteral("views"), Qt::CaseInsensitive)
					|| t.contains(QStringLiteral("plays"), Qt::CaseInsensitive)
					|| t == QStringLiteral("Song") || t == QStringLiteral("Video")
					|| t == QStringLiteral("Трек") || t == QStringLiteral("Видео")) {
					continue;
				}
				if (pageType.contains(QStringLiteral("ARTIST"), Qt::CaseInsensitive) || artists.isEmpty()) {
					if (!artists.contains(t)) artists << t;
				}
			}
		}

		const auto fixedCols = r[QStringLiteral("fixedColumns")].toArray();
		for (const auto &fc : fixedCols) {
			const auto runs = fc.toObject()[QStringLiteral("musicResponsiveListItemFixedColumnRenderer")]
				.toObject()[QStringLiteral("text")].toObject()[QStringLiteral("runs")].toArray();
			for (const auto &rv : runs) {
				const int d = ParseDurationText(rv.toObject()[QStringLiteral("text")].toString());
				if (d > 0) { durSec = d; break; }
			}
		}

		QString videoId = r[QStringLiteral("playlistItemData")].toObject()[QStringLiteral("videoId")].toString();
		if (videoId.isEmpty()) {
			videoId = r[QStringLiteral("overlay")].toObject()
				[QStringLiteral("musicItemThumbnailOverlayRenderer")].toObject()
				[QStringLiteral("content")].toObject()
				[QStringLiteral("musicPlayButtonRenderer")].toObject()
				[QStringLiteral("playNavigationEndpoint")].toObject()
				[QStringLiteral("watchEndpoint")].toObject()
				[QStringLiteral("videoId")].toString();
		}

		QString coverUrl;
		const auto thumbs = r[QStringLiteral("thumbnail")].toObject()
			[QStringLiteral("musicThumbnailRenderer")].toObject()
			[QStringLiteral("thumbnail")].toObject()
			[QStringLiteral("thumbnails")].toArray();
		if (!thumbs.isEmpty()) {
			coverUrl = thumbs.last().toObject()[QStringLiteral("url")].toString();
		}

		if (!title.isEmpty()) {
			MusicTrack mt;
			mt.id = videoId.isEmpty() ? QStringLiteral("yt_%1").arg(col.tracks.size()) : videoId;
			mt.providerTrackId = videoId;
			mt.title = title;
			mt.artist = artists.isEmpty() ? QStringLiteral("YouTube Music") : artists.join(QStringLiteral(", "));
			mt.durationSec = durSec;
			mt.coverUrl = coverUrl;
			if (!videoId.isEmpty()) mt.externalUrl = QStringLiteral("https://music.youtube.com/watch?v=%1").arg(videoId);
			mt.source = TrackSource::YouTube;
			AppendUniqueTrack(col, seen, std::move(mt));
		}
		return;
	}

	// 2. Playlist card: musicTwoRowItemRenderer (for discovering user playlists on FEmusic_liked_playlists)
	if (obj.contains(QStringLiteral("musicTwoRowItemRenderer"))) {
		const auto r = obj[QStringLiteral("musicTwoRowItemRenderer")].toObject();
		QString browseId = r[QStringLiteral("navigationEndpoint")].toObject()
			[QStringLiteral("browseEndpoint")].toObject()
			[QStringLiteral("browseId")].toString();
		if (browseId.isEmpty()) {
			const auto tRuns = r[QStringLiteral("title")].toObject()[QStringLiteral("runs")].toArray();
			if (!tRuns.isEmpty()) {
				browseId = tRuns.first().toObject()[QStringLiteral("navigationEndpoint")].toObject()
					[QStringLiteral("browseEndpoint")].toObject()
					[QStringLiteral("browseId")].toString();
			}
		}
		if (browseId.startsWith(QStringLiteral("VL"))
			&& browseId != QStringLiteral("VLLM")
			&& !discoveredPlaylists.contains(browseId)) {
			discoveredPlaylists << browseId;
		}
	}

	for (auto it = obj.begin(); it != obj.end(); ++it) {
		WalkYoutubeJsonValue(it.value(), col, seen, discoveredPlaylists, depth + 1);
	}
}

void SyncYandexInternal(
		QNetworkAccessManager *net,
		const QString &cookieHeader,
		std::function<void(SyncResult)> onDone) {
	const auto res = std::make_shared<SyncResult>();
	res->platformId = QStringLiteral("yandex");
	res->cookieHeader = cookieHeader;

	auto makeYaReq = [=](const QUrl &u) {
		QNetworkRequest req = MakeAuthedRequest(u, cookieHeader);
		req.setRawHeader("Origin", "https://music.yandex.ru");
		req.setRawHeader("Referer", "https://music.yandex.ru/");
		req.setRawHeader("X-Yandex-Music-Client", "YandexMusicWebNext/1.0.0");
		req.setRawHeader("Accept", "application/json");
		return req;
	};

	auto hydrateYaTrackIds = [=](
			const QStringList &trackIds,
			const QString &colName,
			bool isLikes,
			std::function<void()> onBatchDone) {
		if (trackIds.isEmpty()) {
			if (onBatchDone) onBatchDone();
			return;
		}
		auto offset = std::make_shared<int>(0);
		auto batchStep = std::make_shared<std::function<void()>>();
		*batchStep = [=] {
			if (*offset >= trackIds.size()) {
				auto keep = std::move(*batchStep);
				if (onBatchDone) onBatchDone();
				return;
			}
			const QStringList chunk = trackIds.mid(*offset, 150);
			*offset += chunk.size();
			QNetworkRequest req = makeYaReq(QUrl(QStringLiteral("https://api.music.yandex.net/tracks")));
			req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
			const QByteArray postData = QByteArray("track-ids=") + QUrl::toPercentEncoding(chunk.join(QLatin1Char(',')));
			auto *trRep = net->post(req, postData);
			QObject::connect(trRep, &QNetworkReply::finished, net, [=] {
				trRep->deleteLater();
				if (trRep->error() == QNetworkReply::NoError) {
					ParseYandexLibraryJson(trRep->readAll(), colName, isLikes, *res);
				}
				if (*batchStep) (*batchStep)();
			});
		};
		(*batchStep)();
	};

	// Modern Yandex Music (v4 Next.js) uses api.music.yandex.net directly with Session_id cookies!
	auto *authRep = net->get(makeYaReq(QUrl(QStringLiteral("https://api.music.yandex.net/account/status"))));
	QObject::connect(authRep, &QNetworkReply::finished, net, [=] {
		authRep->deleteLater();
		if (authRep->error() != QNetworkReply::NoError) {
			res->error = QStringLiteral("Не удалось подключиться к Яндекс Музыке (HTTP %1).")
				.arg(authRep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
			onDone(std::move(*res));
			return;
		}
		const auto root = QJsonDocument::fromJson(authRep->readAll()).object();
		const auto acc = root[QStringLiteral("result")].toObject()[QStringLiteral("account")].toObject();
		const qint64 uidNum = acc[QStringLiteral("uid")].toVariant().toLongLong();
		const QString uid = (uidNum > 0) ? QString::number(uidNum) : QString();
		const QString login = acc[QStringLiteral("login")].toString().trimmed();
		if (uid.isEmpty()) {
			res->error = QStringLiteral("В браузере нет активного входа в Яндекс Музыку. Войди на music.yandex.ru и повтори (или используй «Войти и перенести»).");
			onDone(std::move(*res));
			return;
		}
		res->accountName = login.isEmpty() ? (QStringLiteral("uid ") + uid) : login;

		struct YaPlaylistRef {
			QString ownerUid;
			QString kind;
			QString title;
		};

		auto fetchPlaylistsStage = [=]() {
			auto playlistsToFetch = std::make_shared<QVector<YaPlaylistRef>>();
			auto seenPlKeys = std::make_shared<QSet<QString>>();

			auto runPlaylistDownload = [=]() {
				if (playlistsToFetch->isEmpty()) {
					res->ok = (res->totalTracks() > 0);
					if (!res->ok) res->error = QStringLiteral("В аккаунте Яндекс Музыки не найдено треков.");
					onDone(std::move(*res));
					return;
				}
				auto idx = std::make_shared<int>(0);
				auto step = std::make_shared<std::function<void()>>();
				*step = [=] {
					if (*idx >= playlistsToFetch->size()) {
						res->ok = (res->totalTracks() > 0);
						if (!res->ok) res->error = QStringLiteral("В аккаунте Яндекс Музыки не найдено треков.");
						auto keep = std::move(*step);
						onDone(std::move(*res));
						return;
					}
					const auto ref = (*playlistsToFetch)[(*idx)++];
					const QUrl u(QStringLiteral("https://api.music.yandex.net/users/%1/playlists/%2").arg(ref.ownerUid, ref.kind));
					auto *r = net->get(makeYaReq(u));
					QObject::connect(r, &QNetworkReply::finished, net, [=] {
						r->deleteLater();
						QStringList stubIds;
						if (r->error() == QNetworkReply::NoError) {
							const QByteArray bytes = r->readAll();
							ParseYandexLibraryJson(bytes, ref.title, false, *res);
							// Large Yandex playlists may return track stubs ({id} without nested "track" object) — hydrate them!
							const auto pObj = QJsonDocument::fromJson(bytes).object()[QStringLiteral("result")].toObject();
							for (const auto &tv : pObj[QStringLiteral("tracks")].toArray()) {
								const auto to = tv.toObject();
								if (!to[QStringLiteral("track")].isObject() && to[QStringLiteral("title")].toString().isEmpty()) {
									const QString tid = to[QStringLiteral("id")].toVariant().toString().trimmed();
									if (!tid.isEmpty()) stubIds << tid;
									if (stubIds.size() >= 3000) break;
								}
							}
						}
						if (!stubIds.isEmpty()) {
							hydrateYaTrackIds(stubIds, ref.title, false, [=] {
								if (*step) (*step)();
							});
						} else {
							if (*step) (*step)();
						}
					});
				};
				(*step)();
			};

			// 2a. User's own playlists
			const QUrl plsUrl(QStringLiteral("https://api.music.yandex.net/users/%1/playlists/list").arg(uid));
			auto *plsRep = net->get(makeYaReq(plsUrl));
			QObject::connect(plsRep, &QNetworkReply::finished, net, [=] {
				plsRep->deleteLater();
				if (plsRep->error() == QNetworkReply::NoError) {
					const auto pRoot = QJsonDocument::fromJson(plsRep->readAll()).object();
					for (const auto &pv : pRoot[QStringLiteral("result")].toArray()) {
						const auto po = pv.toObject();
						const QString kind = po[QStringLiteral("kind")].toVariant().toString();
						const QString title = po[QStringLiteral("title")].toString().trimmed();
						const QString key = uid + QLatin1Char(':') + kind;
						if (!kind.isEmpty() && kind != QStringLiteral("3") && !seenPlKeys->contains(key) && playlistsToFetch->size() < 150) {
							seenPlKeys->insert(key);
							playlistsToFetch->push_back({ uid, kind, title.isEmpty() ? QStringLiteral("Яндекс Плейлист") : title });
						}
					}
				}
				// 2b. Liked foreign playlists
				const QUrl likedPlsUrl(QStringLiteral("https://api.music.yandex.net/users/%1/likes/playlists").arg(uid));
				auto *lplRep = net->get(makeYaReq(likedPlsUrl));
				QObject::connect(lplRep, &QNetworkReply::finished, net, [=] {
					lplRep->deleteLater();
					if (lplRep->error() == QNetworkReply::NoError) {
						const auto lpRoot = QJsonDocument::fromJson(lplRep->readAll()).object();
						for (const auto &pv : lpRoot[QStringLiteral("result")].toArray()) {
							const auto po = pv.toObject()[QStringLiteral("playlist")].toObject();
							const QString ownerUid = po[QStringLiteral("owner")].toObject()[QStringLiteral("uid")].toVariant().toString();
							const QString kind = po[QStringLiteral("kind")].toVariant().toString();
							const QString title = po[QStringLiteral("title")].toString().trimmed();
							const QString key = ownerUid + QLatin1Char(':') + kind;
							if (!ownerUid.isEmpty() && !kind.isEmpty() && !seenPlKeys->contains(key) && playlistsToFetch->size() < 200) {
								seenPlKeys->insert(key);
								playlistsToFetch->push_back({ ownerUid, kind, title.isEmpty() ? QStringLiteral("Яндекс Плейлист") : title });
							}
						}
					}
					runPlaylistDownload();
				});
			});
		};

		// 1. Fetch ALL Likes track IDs (up to 10,000) via /users/<uid>/likes/tracks, hydrate in batches of 150
		const QUrl likesUrl(QStringLiteral("https://api.music.yandex.net/users/%1/likes/tracks").arg(uid));
		auto *likesRep = net->get(makeYaReq(likesUrl));
		QObject::connect(likesRep, &QNetworkReply::finished, net, [=] {
			likesRep->deleteLater();
			QStringList trackIds;
			if (likesRep->error() == QNetworkReply::NoError) {
				const auto lRoot = QJsonDocument::fromJson(likesRep->readAll()).object();
				const auto arr = lRoot[QStringLiteral("result")].toObject()
					[QStringLiteral("library")].toObject()[QStringLiteral("tracks")].toArray();
				for (const auto &v : arr) {
					const QString tid = v.toObject()[QStringLiteral("id")].toVariant().toString().trimmed();
					if (!tid.isEmpty()) trackIds << tid;
					if (trackIds.size() >= 10000) break;
				}
			}
			hydrateYaTrackIds(trackIds, QStringLiteral("♥ Яндекс · Мне нравится"), true, fetchPlaylistsStage);
		});
	});
}

[[nodiscard]] QString ExtractYoutubeContinuationToken(const QJsonValue &val, int depth = 0) {
	if (depth > 22) return QString();
	if (val.isArray()) {
		for (const auto &item : val.toArray()) {
			const QString tok = ExtractYoutubeContinuationToken(item, depth + 1);
			if (!tok.isEmpty()) return tok;
		}
		return QString();
	}
	if (!val.isObject()) return QString();
	const auto obj = val.toObject();
	if (obj.contains(QStringLiteral("nextContinuationData"))) {
		const QString tok = obj[QStringLiteral("nextContinuationData")].toObject()[QStringLiteral("continuation")].toString().trimmed();
		if (!tok.isEmpty()) return tok;
	}
	if (obj.contains(QStringLiteral("continuationCommand"))) {
		const QString tok = obj[QStringLiteral("continuationCommand")].toObject()[QStringLiteral("token")].toString().trimmed();
		if (!tok.isEmpty()) return tok;
	}
	for (auto it = obj.begin(); it != obj.end(); ++it) {
		const QString tok = ExtractYoutubeContinuationToken(it.value(), depth + 1);
		if (!tok.isEmpty()) return tok;
	}
	return QString();
}

void SyncYoutubeInternal(
		QNetworkAccessManager *net,
		const QString &cookieHeader,
		std::function<void(SyncResult)> onDone) {
	const auto res = std::make_shared<SyncResult>();
	res->platformId = QStringLiteral("youtube");
	res->cookieHeader = cookieHeader;

	const QString sapisid = ExtractCookieFromHeader(cookieHeader, QStringLiteral("SAPISID"));
	const QString sapisid1p = ExtractCookieFromHeader(cookieHeader, QStringLiteral("__Secure-1PAPISID"));
	const QString sapisid3p = ExtractCookieFromHeader(cookieHeader, QStringLiteral("__Secure-3PAPISID"));
	if (sapisid.isEmpty() && sapisid1p.isEmpty() && sapisid3p.isEmpty()) {
		res->error = QStringLiteral("В куках не найден SAPISID (нужен вход в Google / YouTube Music в браузере).");
		onDone(std::move(*res));
		return;
	}

	auto buildAuthHeader = [sapisid, sapisid1p, sapisid3p]() {
		const qint64 ts = QDateTime::currentSecsSinceEpoch();
		const QString origin = QStringLiteral("https://music.youtube.com");
		QStringList parts;
		if (!sapisid.isEmpty()) {
			parts << ComputeYoutubeSapisidHash(sapisid, origin, ts);
		}
		if (!sapisid1p.isEmpty()) {
			const QString h = ComputeYoutubeSapisidHash(sapisid1p, origin, ts).mid(12);
			parts << (QStringLiteral("SAPISID1PHASH ") + h);
		}
		if (!sapisid3p.isEmpty()) {
			const QString h = ComputeYoutubeSapisidHash(sapisid3p, origin, ts).mid(12);
			parts << (QStringLiteral("SAPISID3PHASH ") + h);
		}
		return parts.join(QLatin1Char(' '));
	};

	auto makeYtBrowsePost = [=](const QString &browseId, const QString &continuation = QString()) {
		QUrl u(QStringLiteral("https://music.youtube.com/youtubei/v1/browse"));
		QUrlQuery q;
		q.addQueryItem(QStringLiteral("prettyPrint"), QStringLiteral("false"));
		if (!continuation.isEmpty()) {
			q.addQueryItem(QStringLiteral("continuation"), continuation);
			q.addQueryItem(QStringLiteral("ctoken"), continuation);
			q.addQueryItem(QStringLiteral("type"), QStringLiteral("next"));
		}
		u.setQuery(q);
		QNetworkRequest req = MakeAuthedRequest(u, cookieHeader);
		req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
		req.setRawHeader("Origin", "https://music.youtube.com");
		req.setRawHeader("Referer", "https://music.youtube.com/");
		req.setRawHeader("X-Origin", "https://music.youtube.com");
		req.setRawHeader("X-Goog-AuthUser", "0");
		req.setRawHeader("Authorization", buildAuthHeader().toUtf8());

		QJsonObject client;
		client[QStringLiteral("clientName")] = QStringLiteral("WEB_REMIX");
		client[QStringLiteral("clientVersion")] = QStringLiteral("1.20260101.01.00");
		client[QStringLiteral("hl")] = QStringLiteral("ru");
		QJsonObject ctx;
		ctx[QStringLiteral("client")] = client;
		QJsonObject body;
		body[QStringLiteral("context")] = ctx;
		if (!continuation.isEmpty()) {
			body[QStringLiteral("continuation")] = continuation;
		} else {
			body[QStringLiteral("browseId")] = browseId;
		}
		return net->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
	};

	// Paginated YouTube Music browse helper (follows continuation tokens up to maxPages).
	auto fetchYtBrowseAll = [=](
			const QString &browseId,
			const QString &defaultTitle,
			bool isLikes,
			bool parseTitleFromHeader,
			std::shared_ptr<QStringList> discoveredOut,
			int maxPages,
			std::function<void()> onFinished) {
		auto resolvedTitle = std::make_shared<QString>(defaultTitle);
		auto page = std::make_shared<int>(0);
		auto seenTokens = std::make_shared<QSet<QString>>();
		auto nextStep = std::make_shared<std::function<void(QString)>>();
		*nextStep = [=](QString contToken) {
			if (*page >= maxPages) {
				auto keep = std::move(*nextStep);
				if (onFinished) onFinished();
				return;
			}
			const bool isFirst = (*page == 0);
			(*page)++;
			auto *r = makeYtBrowsePost(browseId, contToken);
			QObject::connect(r, &QNetworkReply::finished, net, [=] {
				r->deleteLater();
				QString nextTok;
				if (r->error() == QNetworkReply::NoError) {
					const QByteArray bytes = r->readAll();
					const auto doc = QJsonDocument::fromJson(bytes);
					if (isFirst && parseTitleFromHeader && doc.isObject()) {
						const auto root = doc.object();
						const auto h1 = root[QStringLiteral("header")].toObject()
							[QStringLiteral("musicDetailHeaderRenderer")].toObject()
							[QStringLiteral("title")].toObject()[QStringLiteral("runs")].toArray();
						if (!h1.isEmpty()) *resolvedTitle = h1.first().toObject()[QStringLiteral("text")].toString(*resolvedTitle);
						const auto h2 = root[QStringLiteral("contents")].toObject()
							[QStringLiteral("twoColumnBrowseResultsRenderer")].toObject()
							[QStringLiteral("tabs")].toArray();
						if (*resolvedTitle == defaultTitle && !h2.isEmpty()) {
							const auto hdr = h2.first().toObject()[QStringLiteral("tabRenderer")].toObject()
								[QStringLiteral("content")].toObject()[QStringLiteral("sectionListRenderer")].toObject()
								[QStringLiteral("contents")].toArray();
							if (!hdr.isEmpty()) {
								const auto r2 = hdr.first().toObject()[QStringLiteral("musicResponsiveHeaderRenderer")].toObject()
									[QStringLiteral("title")].toObject()[QStringLiteral("runs")].toArray();
								if (!r2.isEmpty()) *resolvedTitle = r2.first().toObject()[QStringLiteral("text")].toString(*resolvedTitle);
							}
						}
					}
					QStringList localDummy;
					QStringList &discTarget = discoveredOut ? *discoveredOut : localDummy;
					if (discoveredOut && defaultTitle.isEmpty()) {
						SyncResult tmp;
						ParseYoutubeBrowseJson(bytes, QString(), false, discTarget, tmp);
					} else {
						ParseYoutubeBrowseJson(bytes, *resolvedTitle, isLikes, discTarget, *res);
					}
					if (!doc.isNull()) {
						nextTok = ExtractYoutubeContinuationToken(doc.isObject() ? QJsonValue(doc.object()) : QJsonValue(doc.array()));
					}
				}
				if (!nextTok.isEmpty() && !seenTokens->contains(nextTok) && *page < maxPages && *nextStep) {
					seenTokens->insert(nextTok);
					(*nextStep)(nextTok);
				} else {
					auto keep = std::move(*nextStep);
					if (onFinished) onFinished();
				}
			});
		};
		(*nextStep)(QString());
	};

	auto fetchPlaylistsStage = [=]() {
		auto discovered = std::make_shared<QStringList>();
		fetchYtBrowseAll(QStringLiteral("FEmusic_liked_playlists"), QString(), false, false, discovered, 10, [=] {
			if (discovered->size() > 50) *discovered = discovered->mid(0, 50);
			if (discovered->isEmpty()) {
				res->ok = (res->totalTracks() > 0);
				if (!res->ok) {
					res->error = QStringLiteral("YouTube Music не вернул треки (проверь, что ты вошёл на music.youtube.com в этом браузере).");
				} else {
					res->accountName = QStringLiteral("YouTube Music");
				}
				onDone(std::move(*res));
				return;
			}
			auto idx = std::make_shared<int>(0);
			auto step = std::make_shared<std::function<void()>>();
			*step = [=] {
				if (*idx >= discovered->size()) {
					res->ok = (res->totalTracks() > 0);
					if (res->ok) res->accountName = QStringLiteral("YouTube Music");
					else res->error = QStringLiteral("В YouTube Music не найдено треков.");
					auto keep = std::move(*step);
					onDone(std::move(*res));
					return;
				}
				const QString bid = (*discovered)[(*idx)++];
				fetchYtBrowseAll(bid, QStringLiteral("YT Music Плейлист"), false, true, nullptr, 30, [=] {
					if (*step) (*step)();
				});
			};
			(*step)();
		});
	};

	// 1. Fetch ALL Liked Music with full continuation pagination (VLLM, fallback FEmusic_liked_videos)
	fetchYtBrowseAll(QStringLiteral("VLLM"), QStringLiteral("♥ YouTube Music · Понравившиеся"), true, false, nullptr, 30, [=] {
		if (res->totalTracks() == 0) {
			fetchYtBrowseAll(QStringLiteral("FEmusic_liked_videos"), QStringLiteral("♥ YouTube Music · Понравившиеся"), true, false, nullptr, 30, fetchPlaylistsStage);
		} else {
			fetchPlaylistsStage();
		}
	});
}

void ExtractVkAlPagination(const QJsonValue &val, bool &hasMore, int &nextOffset, int depth = 0) {
	if (depth > 10) return;
	if (val.isArray()) {
		for (const auto &v : val.toArray()) ExtractVkAlPagination(v, hasMore, nextOffset, depth + 1);
		return;
	}
	if (!val.isObject()) return;
	const auto o = val.toObject();
	if (o.contains(QStringLiteral("hasMore")) && o[QStringLiteral("hasMore")].toBool()) {
		hasMore = true;
	}
	if (o.contains(QStringLiteral("nextOffset"))) {
		const int off = o[QStringLiteral("nextOffset")].toInt(-1);
		if (off > nextOffset) nextOffset = off;
	}
	for (auto it = o.begin(); it != o.end(); ++it) {
		ExtractVkAlPagination(it.value(), hasMore, nextOffset, depth + 1);
	}
}

void SyncVkInternal(
		QNetworkAccessManager *net,
		const QString &cookieHeader,
		std::function<void(SyncResult)> onDone) {
	const auto res = std::make_shared<SyncResult>();
	res->platformId = QStringLiteral("vk");
	res->cookieHeader = cookieHeader;

	const QString sid = ExtractCookieFromHeader(cookieHeader, QStringLiteral("remixsid"));
	const QString nsid = ExtractCookieFromHeader(cookieHeader, QStringLiteral("remixnsid"));
	if (sid.isEmpty() && nsid.isEmpty()) {
		res->error = QStringLiteral("В куках не найдена сессия VK (remixsid). Войди в vk.com в браузере и повтори.");
		onDone(std::move(*res));
		return;
	}

	auto *rep = net->get(MakeAuthedRequest(QUrl(QStringLiteral("https://m.vk.com/audios")), cookieHeader, kMobileUserAgent));
	QObject::connect(rep, &QNetworkReply::finished, net, [=] {
		rep->deleteLater();
		if (rep->error() != QNetworkReply::NoError) {
			res->error = QStringLiteral("Не удалось открыть VK Музыку (HTTP %1).")
				.arg(rep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
			onDone(std::move(*res));
			return;
		}
		const QString finalUrl = rep->url().toString();
		const QString finalHost = rep->url().host().contains(QStringLiteral("vk.ru"), Qt::CaseInsensitive)
			? QStringLiteral("vk.ru")
			: QStringLiteral("vk.com");
		const QString html = QString::fromUtf8(rep->readAll());
		QString ownerId;
		const auto um = QRegularExpression(QStringLiteral("/audios(\\d+)")).match(finalUrl);
		if (um.hasMatch()) ownerId = um.captured(1);

		auto discoveredPlaylists = std::make_shared<QStringList>();
		ParseVkMobileHtml(html, *discoveredPlaylists, ownerId, *res);
		if (ownerId.isEmpty()) {
			const auto uidM = QRegularExpression(QStringLiteral("\"(?:uid|user_id)\"\\s*:\\s*(\\d{3,})")).match(html);
			if (uidM.hasMatch()) ownerId = uidM.captured(1);
		}
		if (!ownerId.isEmpty()) {
			res->accountName = QStringLiteral("id%1").arg(ownerId);
		}

		// Paginated desktop al_audio.php load_section fetcher (fetches ALL pages by offset!).
		auto fetchVkAlSection = [=](
				const QString &secOwnerId,
				const QString &playlistId,
				const QString &accessHash,
				const QString &colId,
				const QString &colName,
				bool isLikes,
				int maxPages,
				std::function<void(int)> onSectionDone) {
			auto offset = std::make_shared<int>(0);
			auto page = std::make_shared<int>(0);
			auto addedTotal = std::make_shared<int>(0);
			auto step = std::make_shared<std::function<void()>>();
			*step = [=] {
				if (*page >= maxPages) {
					auto keep = std::move(*step);
					if (onSectionDone) onSectionDone(*addedTotal);
					return;
				}
				(*page)++;
				QNetworkRequest alReq = MakeAuthedRequest(
					QUrl(QStringLiteral("https://%1/al_audio.php?act=load_section").arg(finalHost)),
					cookieHeader,
					kDesktopUserAgent);
				alReq.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
				alReq.setRawHeader("X-Requested-With", "XMLHttpRequest");
				alReq.setRawHeader("Origin", QStringLiteral("https://%1").arg(finalHost).toUtf8());
				alReq.setRawHeader("Referer", QStringLiteral("https://%1/audios%2").arg(finalHost, ownerId).toUtf8());
				const QByteArray postData = QStringLiteral("access_hash=%1&al=1&claim=0&is_loading_all=1&offset=%2&owner_id=%3&playlist_id=%4&type=playlist")
					.arg(accessHash).arg(*offset).arg(secOwnerId, playlistId).toUtf8();
				auto *alRep = net->post(alReq, postData);
				QObject::connect(alRep, &QNetworkReply::finished, net, [=] {
					alRep->deleteLater();
					bool hasMore = false;
					int nextOff = -1;
					int addedThisPage = 0;
					if (alRep->error() == QNetworkReply::NoError) {
						QByteArray raw = alRep->readAll();
						if (raw.startsWith("<!--")) raw = raw.mid(4);
						const auto doc = QJsonDocument::fromJson(raw);
						if (!doc.isNull()) {
							const QJsonValue rootVal = doc.isObject() ? QJsonValue(doc.object()) : QJsonValue(doc.array());
							ExtractVkAlPagination(rootVal, hasMore, nextOff);
							auto &col = EnsureCollection(*res, colId, colName, isLikes, TrackSource::VkMusic);
							const int before = int(col.tracks.size());
							QSet<QString> seen;
							for (const auto &t : col.tracks) seen.insert(DedupKey(t.artist, t.title));
							WalkVkJsonValue(rootVal, col, seen, *res, 0);
							addedThisPage = int(col.tracks.size()) - before;
							*addedTotal += addedThisPage;
						}
					}
					if (hasMore && nextOff > *offset && addedThisPage > 0 && *page < maxPages && *step) {
						*offset = nextOff;
						(*step)();
					} else {
						auto keep = std::move(*step);
						if (onSectionDone) onSectionDone(*addedTotal);
					}
				});
			};
			(*step)();
		};

		auto finishWithPlaylists = [=] {
			if (discoveredPlaylists->size() > 60) *discoveredPlaylists = discoveredPlaylists->mid(0, 60);
			if (discoveredPlaylists->isEmpty()) {
				res->ok = (res->totalTracks() > 0);
				if (!res->ok) {
					res->error = QStringLiteral("VK не отдал треки по кукам (возможно, нужна авторизация через окно «Войти и перенести»).");
				}
				onDone(std::move(*res));
				return;
			}
			auto idx = std::make_shared<int>(0);
			auto step = std::make_shared<std::function<void()>>();
			*step = [=] {
				if (*idx >= discoveredPlaylists->size()) {
					res->ok = (res->totalTracks() > 0);
					if (!res->ok) res->error = QStringLiteral("Не удалось извлечь треки из VK.");
					auto keep = std::move(*step);
					onDone(std::move(*res));
					return;
				}
				const QString plPath = (*discoveredPlaylists)[(*idx)++];
				const QUrl plUrl = plPath.startsWith(QStringLiteral("http"))
					? QUrl(plPath)
					: QUrl(QStringLiteral("https://m.") + finalHost + plPath);
				// Fetch mobile page for playlist title + page 1, then paginate remaining tracks via al_audio.php!
				auto *pr = net->get(MakeAuthedRequest(plUrl, cookieHeader, kMobileUserAgent));
				QObject::connect(pr, &QNetworkReply::finished, net, [=] {
					pr->deleteLater();
					QString plTitle = QStringLiteral("VK Плейлист");
					const QString colId = QStringLiteral("vk_pl_") + QString::fromLatin1(
						QCryptographicHash::hash(plPath.toUtf8(), QCryptographicHash::Sha1).toHex().left(10));
					if (pr->error() == QNetworkReply::NoError) {
						const QString pHtml = QString::fromUtf8(pr->readAll());
						const auto tm = QRegularExpression(QStringLiteral("<title>([^<]+)</title>")).match(pHtml);
						if (tm.hasMatch()) {
							plTitle = UnescapeHtmlEntities(tm.captured(1).split(QLatin1Char('|')).first().trimmed());
						}
						if (plTitle.isEmpty()) plTitle = QStringLiteral("VK Плейлист");
						SyncResult sub;
						QStringList subLinks;
						QString subOwner;
						ParseVkMobileHtml(pHtml, subLinks, subOwner, sub);
						if (!sub.collections.empty() && !sub.collections.front().tracks.empty()) {
							auto &dst = EnsureCollection(*res, colId, plTitle, false, TrackSource::VkMusic);
							QSet<QString> seen;
							for (const auto &t : dst.tracks) seen.insert(DedupKey(t.artist, t.title));
							for (auto &t : sub.collections.front().tracks) AppendUniqueTrack(dst, seen, std::move(t));
						}
					}
					const auto pm = QRegularExpression(QStringLiteral("/music/playlist/(-?\\d+)_(\\d+)(?:_([a-zA-Z0-9]+))?")).match(plPath);
					if (pm.hasMatch()) {
						fetchVkAlSection(pm.captured(1), pm.captured(2), pm.captured(3), colId, plTitle, false, 30, [=](int) {
							if (*step) (*step)();
						});
					} else {
						if (*step) (*step)();
					}
				});
			};
			(*step)();
		};

		if (!ownerId.isEmpty()) {
			fetchVkAlSection(ownerId, QStringLiteral("-1"), QString(), QStringLiteral("vk_my_music"), QStringLiteral("♥ VK · Моя музыка"), true, 50, [=](int) {
				finishWithPlaylists();
			});
		} else {
			finishWithPlaylists();
		}
	});
}

[[nodiscard]] MusicTrack ParseSoundCloudTrackObject(const QJsonObject &to) {
	MusicTrack mt;
	const QString title = to[QStringLiteral("title")].toString().trimmed();
	if (title.isEmpty()) return mt;
	const auto user = to[QStringLiteral("user")].toObject();
	mt.id = QString::number(to[QStringLiteral("id")].toVariant().toLongLong());
	mt.providerTrackId = mt.id;
	mt.title = title;
	mt.artist = user[QStringLiteral("username")].toString(QStringLiteral("SoundCloud")).trimmed();
	mt.durationSec = int(to[QStringLiteral("duration")].toVariant().toLongLong() / 1000);
	QString art = to[QStringLiteral("artwork_url")].toString();
	if (art.isEmpty()) art = user[QStringLiteral("avatar_url")].toString();
	if (!art.isEmpty()) art.replace(QStringLiteral("-large."), QStringLiteral("-t500x500."));
	mt.coverUrl = art;
	mt.externalUrl = to[QStringLiteral("permalink_url")].toString();
	mt.source = TrackSource::SoundCloud;
	return mt;
}

[[nodiscard]] QUrl AppendSoundCloudClientId(const QString &rawUrl, const QString &clientId) {
	QUrl u(rawUrl);
	if (clientId.isEmpty()) return u;
	QUrlQuery q(u);
	if (!q.hasQueryItem(QStringLiteral("client_id"))) {
		q.addQueryItem(QStringLiteral("client_id"), clientId);
		u.setQuery(q);
	}
	return u;
}

[[nodiscard]] QString ExtractSoundCloudUidFromCookies(const QString &cookieHeader) {
	// 1. Decode JWT payload from oauth_token (sub: "soundcloud:users:<uid>") — works even if JWT expired!
	const QString oauth = QUrl::fromPercentEncoding(
		ExtractCookieFromHeader(cookieHeader, QStringLiteral("oauth_token")).toUtf8()).trimmed();
	const QStringList parts = oauth.split(QLatin1Char('.'));
	if (parts.size() >= 2) {
		const QByteArray payloadBytes = QByteArray::fromBase64(
			parts[1].toUtf8(),
			QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
		const auto payloadObj = QJsonDocument::fromJson(payloadBytes).object();
		const QString sub = payloadObj[QStringLiteral("sub")].toString();
		const auto m = QRegularExpression(QStringLiteral("(\\d{5,})")).match(sub);
		if (m.hasMatch()) return m.captured(1);
	}
	// 2. Fallback to sc_tracking_user_id cookie ("%22soundcloud:users:<uid>%22")
	const QString tracking = QUrl::fromPercentEncoding(
		ExtractCookieFromHeader(cookieHeader, QStringLiteral("sc_tracking_user_id")).toUtf8());
	const auto m2 = QRegularExpression(QStringLiteral("(\\d{5,})")).match(tracking);
	if (m2.hasMatch()) return m2.captured(1);
	return QString();
}

void SyncSoundCloudByUserIdInternal(
		QNetworkAccessManager *net,
		const QString &uid,
		const QString &uname,
		const QString &clientId,
		const QString &oauthToken,
		const QString &cookieHeader,
		std::shared_ptr<SyncResult> res,
		std::function<void(SyncResult)> onDone) {
	res->accountName = uname;

	auto makeScReq = [=](const QUrl &u) {
		QNetworkRequest req(u);
		req.setTransferTimeout(15000);
		req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
		req.setRawHeader("User-Agent", kDesktopUserAgent);
		req.setRawHeader("Accept", "application/json, text/plain, */*");
		req.setRawHeader("Origin", "https://soundcloud.com");
		req.setRawHeader("Referer", "https://soundcloud.com/");
		if (!oauthToken.isEmpty()) {
			req.setRawHeader("Authorization", ("OAuth " + oauthToken).toUtf8());
			if (!cookieHeader.isEmpty()) {
				req.setRawHeader("Cookie", cookieHeader.toUtf8());
			}
		}
		return req;
	};

	struct ScPlaylistDraft {
		QString id;
		QString title;
		bool isLikedPlaylist = false;
		bool needsExpand = false;
		QStringList trackIds;
	};

	auto trackCache = std::make_shared<QHash<QString, MusicTrack>>();
	auto drafts = std::make_shared<QVector<ScPlaylistDraft>>();
	auto seenDraftIds = std::make_shared<QSet<QString>>();

	auto recordPlaylistObj = [=](const QJsonObject &po, bool isLikedPl) {
		const QString pid = QString::number(po[QStringLiteral("id")].toVariant().toLongLong());
		if (pid.isEmpty() || pid == QStringLiteral("0") || seenDraftIds->contains(pid)) return;
		seenDraftIds->insert(pid);
		ScPlaylistDraft d;
		d.id = pid;
		d.title = po[QStringLiteral("title")].toString(QStringLiteral("SC Playlist")).trimmed();
		if (d.title.isEmpty()) d.title = QStringLiteral("SC Playlist");
		d.isLikedPlaylist = isLikedPl;
		const auto tracksArr = po[QStringLiteral("tracks")].toArray();
		const int expectedCount = po[QStringLiteral("track_count")].toInt(0);
		if (tracksArr.isEmpty() && expectedCount > 0) {
			d.needsExpand = true;
		} else {
			for (const auto &tv : tracksArr) {
				const auto to = tv.toObject();
				const QString tid = QString::number(to[QStringLiteral("id")].toVariant().toLongLong());
				if (tid.isEmpty() || tid == QStringLiteral("0")) continue;
				d.trackIds << tid;
				if (!to[QStringLiteral("title")].toString().trimmed().isEmpty()) {
					auto mt = ParseSoundCloudTrackObject(to);
					if (!mt.id.isEmpty()) trackCache->insert(mt.id, std::move(mt));
				}
			}
		}
		drafts->push_back(std::move(d));
	};

	// Stage 6: Assemble all playlists in exact track order & complete sync.
	auto finishAll = [=]() {
		for (const auto &d : *drafts) {
			SyncedCollection col;
			col.id = QStringLiteral("sc_pl_") + d.id;
			col.name = (d.isLikedPlaylist ? QStringLiteral("SC ♥ · ") : QStringLiteral("SC · ")) + d.title;
			col.isLikes = false;
			col.source = TrackSource::SoundCloud;
			QSet<QString> seen;
			for (const QString &tid : d.trackIds) {
				const auto it = trackCache->constFind(tid);
				if (it != trackCache->constEnd()) {
					AppendUniqueTrack(col, seen, it.value());
				}
			}
			if (!col.tracks.empty()) {
				res->collections.push_back(std::move(col));
			}
		}
		res->ok = (res->totalTracks() > 0);
		if (!res->ok) {
			res->error = QStringLiteral("В профиле SoundCloud не найдено открытых лайков или плейлистов.");
		}
		onDone(std::move(*res));
	};

	// Stage 5: Deduplicated parallel batch hydration of ALL stub track IDs (4 concurrent × 50 IDs).
	auto hydrateAllStubTracks = [=]() {
		QStringList missing;
		QSet<QString> missingSet;
		for (const auto &d : *drafts) {
			for (const QString &tid : d.trackIds) {
				if (!trackCache->contains(tid) && !missingSet.contains(tid)) {
					missingSet.insert(tid);
					missing << tid;
				}
			}
		}
		if (missing.isEmpty()) {
			finishAll();
			return;
		}
		auto chunks = std::make_shared<QVector<QStringList>>();
		for (int i = 0; i < missing.size(); i += 50) {
			chunks->push_back(missing.mid(i, 50));
		}
		auto nextIdx = std::make_shared<int>(0);
		auto inFlight = std::make_shared<int>(0);
		auto doneFlag = std::make_shared<bool>(false);
		auto pump = std::make_shared<std::function<void()>>();
		*pump = [=] {
			if (*doneFlag) return;
			while (*inFlight < 4 && *nextIdx < chunks->size()) {
				const QStringList batch = (*chunks)[(*nextIdx)++];
				(*inFlight)++;
				QUrl u(QStringLiteral("https://api-v2.soundcloud.com/tracks"));
				QUrlQuery q;
				q.addQueryItem(QStringLiteral("ids"), batch.join(QLatin1Char(',')));
				if (!clientId.isEmpty()) q.addQueryItem(QStringLiteral("client_id"), clientId);
				u.setQuery(q);
				auto *r = net->get(makeScReq(u));
				QObject::connect(r, &QNetworkReply::finished, net, [=] {
					r->deleteLater();
					(*inFlight)--;
					if (r->error() == QNetworkReply::NoError) {
						const auto arr = QJsonDocument::fromJson(r->readAll()).array();
						for (const auto &v : arr) {
							auto mt = ParseSoundCloudTrackObject(v.toObject());
							if (!mt.id.isEmpty()) trackCache->insert(mt.id, std::move(mt));
						}
					}
					if (*nextIdx >= chunks->size() && *inFlight == 0) {
						*doneFlag = true;
						auto keep = std::move(*pump);
						finishAll();
					} else if (*pump) {
						(*pump)();
					}
				});
			}
		};
		(*pump)();
	};

	// Stage 4: Expand liked playlists whose embedded tracks array was empty (concurrency = 4).
	auto expandEmptyPlaylists = [=]() {
		auto toExpand = std::make_shared<QVector<int>>();
		for (int i = 0; i < drafts->size(); ++i) {
			if ((*drafts)[i].needsExpand) toExpand->push_back(i);
		}
		if (toExpand->isEmpty()) {
			hydrateAllStubTracks();
			return;
		}
		auto nextIdx = std::make_shared<int>(0);
		auto inFlight = std::make_shared<int>(0);
		auto doneFlag = std::make_shared<bool>(false);
		auto pump = std::make_shared<std::function<void()>>();
		*pump = [=] {
			if (*doneFlag) return;
			while (*inFlight < 4 && *nextIdx < toExpand->size()) {
				const int draftIdx = (*toExpand)[(*nextIdx)++];
				(*inFlight)++;
				const QString pid = (*drafts)[draftIdx].id;
				QUrl u(QStringLiteral("https://api-v2.soundcloud.com/playlists/%1").arg(pid));
				if (!clientId.isEmpty()) {
					QUrlQuery q;
					q.addQueryItem(QStringLiteral("client_id"), clientId);
					u.setQuery(q);
				}
				auto *r = net->get(makeScReq(u));
				QObject::connect(r, &QNetworkReply::finished, net, [=] {
					r->deleteLater();
					(*inFlight)--;
					if (r->error() == QNetworkReply::NoError) {
						const auto po = QJsonDocument::fromJson(r->readAll()).object();
						auto &d = (*drafts)[draftIdx];
						d.needsExpand = false;
						for (const auto &tv : po[QStringLiteral("tracks")].toArray()) {
							const auto to = tv.toObject();
							const QString tid = QString::number(to[QStringLiteral("id")].toVariant().toLongLong());
							if (tid.isEmpty() || tid == QStringLiteral("0")) continue;
							d.trackIds << tid;
							if (!to[QStringLiteral("title")].toString().trimmed().isEmpty()) {
								auto mt = ParseSoundCloudTrackObject(to);
								if (!mt.id.isEmpty()) trackCache->insert(mt.id, std::move(mt));
							}
						}
					}
					if (*nextIdx >= toExpand->size() && *inFlight == 0) {
						*doneFlag = true;
						auto keep = std::move(*pump);
						hydrateAllStubTracks();
					} else if (*pump) {
						(*pump)();
					}
				});
			}
		};
		(*pump)();
	};

	// Stage 3: Paginate liked playlists (/users/<uid>/playlist_likes).
	auto fetchLikedPlaylists = [=]() {
		QUrl firstUrl(QStringLiteral("https://api-v2.soundcloud.com/users/%1/playlist_likes").arg(uid));
		QUrlQuery pq;
		pq.addQueryItem(QStringLiteral("limit"), QStringLiteral("50"));
		if (!clientId.isEmpty()) pq.addQueryItem(QStringLiteral("client_id"), clientId);
		firstUrl.setQuery(pq);

		auto page = std::make_shared<int>(0);
		auto step = std::make_shared<std::function<void(QUrl)>>();
		*step = [=](QUrl url) {
			if (*page >= 10) {
				auto keep = std::move(*step);
				expandEmptyPlaylists();
				return;
			}
			(*page)++;
			auto *r = net->get(makeScReq(url));
			QObject::connect(r, &QNetworkReply::finished, net, [=] {
				r->deleteLater();
				QString nextHref;
				if (r->error() == QNetworkReply::NoError) {
					const auto root = QJsonDocument::fromJson(r->readAll()).object();
					for (const auto &pv : root[QStringLiteral("collection")].toArray()) {
						const auto po = pv.toObject()[QStringLiteral("playlist")].toObject();
						if (!po.isEmpty()) recordPlaylistObj(po, true);
					}
					nextHref = root[QStringLiteral("next_href")].toString().trimmed();
				}
				if (!nextHref.isEmpty() && *page < 10 && *step) {
					(*step)(AppendSoundCloudClientId(nextHref, clientId));
				} else {
					auto keep = std::move(*step);
					expandEmptyPlaylists();
				}
			});
		};
		(*step)(firstUrl);
	};

	// Stage 2: Paginate owned playlists (/users/<uid>/playlists).
	auto fetchOwnedPlaylists = [=]() {
		QUrl firstUrl(QStringLiteral("https://api-v2.soundcloud.com/users/%1/playlists").arg(uid));
		QUrlQuery pq;
		pq.addQueryItem(QStringLiteral("limit"), QStringLiteral("50"));
		if (!clientId.isEmpty()) pq.addQueryItem(QStringLiteral("client_id"), clientId);
		firstUrl.setQuery(pq);

		auto page = std::make_shared<int>(0);
		auto step = std::make_shared<std::function<void(QUrl)>>();
		*step = [=](QUrl url) {
			if (*page >= 10) {
				auto keep = std::move(*step);
				fetchLikedPlaylists();
				return;
			}
			(*page)++;
			auto *r = net->get(makeScReq(url));
			QObject::connect(r, &QNetworkReply::finished, net, [=] {
				r->deleteLater();
				QString nextHref;
				if (r->error() == QNetworkReply::NoError) {
					const auto root = QJsonDocument::fromJson(r->readAll()).object();
					for (const auto &pv : root[QStringLiteral("collection")].toArray()) {
						recordPlaylistObj(pv.toObject(), false);
					}
					nextHref = root[QStringLiteral("next_href")].toString().trimmed();
				}
				if (!nextHref.isEmpty() && *page < 10 && *step) {
					(*step)(AppendSoundCloudClientId(nextHref, clientId));
				} else {
					auto keep = std::move(*step);
					fetchLikedPlaylists();
				}
			});
		};
		(*step)(firstUrl);
	};

	// Stage 1: Paginate ALL track_likes via next_href (up to 100 pages = 20,000 tracks!).
	QUrl firstLikesUrl(QStringLiteral("https://api-v2.soundcloud.com/users/%1/track_likes").arg(uid));
	QUrlQuery lq;
	lq.addQueryItem(QStringLiteral("limit"), QStringLiteral("200"));
	if (!clientId.isEmpty()) lq.addQueryItem(QStringLiteral("client_id"), clientId);
	firstLikesUrl.setQuery(lq);

	auto likesPage = std::make_shared<int>(0);
	auto likesStep = std::make_shared<std::function<void(QUrl)>>();
	*likesStep = [=](QUrl url) {
		if (*likesPage >= 100) {
			auto keep = std::move(*likesStep);
			fetchOwnedPlaylists();
			return;
		}
		(*likesPage)++;
		auto *lkRep = net->get(makeScReq(url));
		QObject::connect(lkRep, &QNetworkReply::finished, net, [=] {
			lkRep->deleteLater();
			QString nextHref;
			if (lkRep->error() == QNetworkReply::NoError) {
				const QByteArray bytes = lkRep->readAll();
				const auto root = QJsonDocument::fromJson(bytes).object();
				const auto arr = root[QStringLiteral("collection")].toArray();
				if (!arr.isEmpty()) {
					auto &col = EnsureCollection(*res, QStringLiteral("sc_likes"), QStringLiteral("♥ SoundCloud · ") + uname, true, TrackSource::SoundCloud);
					QSet<QString> seen;
					for (const auto &t : col.tracks) seen.insert(DedupKey(t.artist, t.title));
					for (const auto &v : arr) {
						const auto raw = v.toObject();
						const auto to = raw[QStringLiteral("track")].isObject() ? raw[QStringLiteral("track")].toObject() : raw;
						auto mt = ParseSoundCloudTrackObject(to);
						if (!mt.id.isEmpty()) {
							trackCache->insert(mt.id, mt);
							AppendUniqueTrack(col, seen, std::move(mt));
						}
					}
				}
				nextHref = root[QStringLiteral("next_href")].toString().trimmed();
			}
			if (!nextHref.isEmpty() && *likesPage < 100 && *likesStep) {
				(*likesStep)(AppendSoundCloudClientId(nextHref, clientId));
			} else {
				auto keep = std::move(*likesStep);
				fetchOwnedPlaylists();
			}
		});
	};
	(*likesStep)(firstLikesUrl);
}

void SyncSoundCloudInternal(
		QNetworkAccessManager *net,
		const QString &cookieHeader,
		const QString &clientId,
		std::function<void(SyncResult)> onDone) {
	const auto res = std::make_shared<SyncResult>();
	res->platformId = QStringLiteral("soundcloud");
	res->cookieHeader = cookieHeader;

	const QString rawOauth = ExtractCookieFromHeader(cookieHeader, QStringLiteral("oauth_token"));
	const QString oauth = QUrl::fromPercentEncoding(rawOauth.toUtf8()).trimmed();
	const QString cookieUid = ExtractSoundCloudUidFromCookies(cookieHeader);

	auto fallbackPublicByUid = [=](const QString &fallbackErr) {
		if (cookieUid.isEmpty() || clientId.isEmpty()) {
			res->error = fallbackErr;
			onDone(std::move(*res));
			return;
		}
		// Short-lived JWT oauth_token expired in browser cookies, but we have the user's exact UID:
		// fetch full public likes + owned playlists + liked playlists + stub track hydration via client_id!
		QUrl userUrl(QStringLiteral("https://api-v2.soundcloud.com/users/%1").arg(cookieUid));
		QUrlQuery uq;
		uq.addQueryItem(QStringLiteral("client_id"), clientId);
		userUrl.setQuery(uq);
		QNetworkRequest uReq(userUrl);
		uReq.setTransferTimeout(12000);
		uReq.setRawHeader("User-Agent", kDesktopUserAgent);
		uReq.setRawHeader("Origin", "https://soundcloud.com");
		uReq.setRawHeader("Referer", "https://soundcloud.com/");
		auto *uRep = net->get(uReq);
		QObject::connect(uRep, &QNetworkReply::finished, net, [=] {
			uRep->deleteLater();
			if (uRep->error() != QNetworkReply::NoError) {
				res->error = fallbackErr;
				onDone(std::move(*res));
				return;
			}
			const auto uObj = QJsonDocument::fromJson(uRep->readAll()).object();
			const QString uname = uObj[QStringLiteral("username")].toString(QStringLiteral("SoundCloud"));
			SyncSoundCloudByUserIdInternal(net, cookieUid, uname, clientId, QString(), QString(), res, onDone);
		});
	};

	if (oauth.isEmpty()) {
		fallbackPublicByUid(QStringLiteral("В куках не найден oauth_token SoundCloud (войди на soundcloud.com в браузере)."));
		return;
	}

	QNetworkRequest meReq = MakeAuthedRequest(
		AppendSoundCloudClientId(QStringLiteral("https://api-v2.soundcloud.com/me"), clientId),
		cookieHeader);
	meReq.setRawHeader("Authorization", ("OAuth " + oauth).toUtf8());
	meReq.setRawHeader("Origin", "https://soundcloud.com");
	meReq.setRawHeader("Referer", "https://soundcloud.com/");

	auto *meRep = net->get(meReq);
	QObject::connect(meRep, &QNetworkReply::finished, net, [=] {
		meRep->deleteLater();
		if (meRep->error() != QNetworkReply::NoError) {
			const int httpCode = meRep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
			fallbackPublicByUid(QStringLiteral("SoundCloud отклонил сессию (HTTP %1). Обнови страницу soundcloud.com в браузере или нажми «Войти и перенести».").arg(httpCode));
			return;
		}
		const auto meObj = QJsonDocument::fromJson(meRep->readAll()).object();
		const QString uid = QString::number(meObj[QStringLiteral("id")].toVariant().toLongLong());
		const QString uname = meObj[QStringLiteral("username")].toString(QStringLiteral("SoundCloud"));
		if (uid.isEmpty() || uid == QStringLiteral("0")) {
			fallbackPublicByUid(QStringLiteral("Не удалось определить профиль SoundCloud."));
			return;
		}
		SyncSoundCloudByUserIdInternal(net, uid, uname, clientId, oauth, cookieHeader, res, onDone);
	});
}

void SyncSpotifyInternal(
		QNetworkAccessManager *net,
		const QString &cookieHeader,
		std::function<void(SyncResult)> onDone) {
	const auto res = std::make_shared<SyncResult>();
	res->platformId = QStringLiteral("spotify");
	res->cookieHeader = cookieHeader;

	if (ExtractCookieFromHeader(cookieHeader, QStringLiteral("sp_dc")).isEmpty()) {
		res->error = QStringLiteral("В куках не найден sp_dc (войди на open.spotify.com в браузере или используй «Войти и перенести»).");
		onDone(std::move(*res));
		return;
	}
	auto *tokRep = net->get(MakeAuthedRequest(
		QUrl(QStringLiteral("https://open.spotify.com/get_access_token?reason=transport&productType=web_player")),
		cookieHeader));
	QObject::connect(tokRep, &QNetworkReply::finished, net, [=] {
		tokRep->deleteLater();
		if (tokRep->error() != QNetworkReply::NoError) {
			res->error = QStringLiteral("Spotify требует вход через встроенное окно («Войти и перенести»).");
			onDone(std::move(*res));
			return;
		}
		const auto to = QJsonDocument::fromJson(tokRep->readAll()).object();
		const QString accessToken = to[QStringLiteral("accessToken")].toString();
		if (accessToken.isEmpty() || to[QStringLiteral("isAnonymous")].toBool(true)) {
			res->error = QStringLiteral("Сессия Spotify не активна — используй «Войти и перенести» в окне xogram.");
			onDone(std::move(*res));
			return;
		}
		res->accountName = QStringLiteral("Spotify");

		auto makeSpReq = [=](const QUrl &u) {
			QNetworkRequest req(u);
			req.setTransferTimeout(12000);
			req.setRawHeader("Authorization", ("Bearer " + accessToken).toUtf8());
			req.setRawHeader("User-Agent", kDesktopUserAgent);
			return req;
		};

		auto appendSpotifyTracks = [](const QJsonArray &items, SyncedCollection &col, QSet<QString> &seen) {
			for (const auto &iv : items) {
				const auto tr = iv.toObject()[QStringLiteral("track")].toObject();
				const QString title = tr[QStringLiteral("name")].toString().trimmed();
				if (title.isEmpty()) continue;
				QStringList arts;
				for (const auto &av : tr[QStringLiteral("artists")].toArray()) {
					arts << av.toObject()[QStringLiteral("name")].toString();
				}
				MusicTrack mt;
				mt.id = tr[QStringLiteral("id")].toString();
				mt.providerTrackId = mt.id;
				mt.title = title;
				mt.artist = arts.join(QStringLiteral(", "));
				mt.album = tr[QStringLiteral("album")].toObject()[QStringLiteral("name")].toString();
				mt.durationSec = int(tr[QStringLiteral("duration_ms")].toVariant().toLongLong() / 1000);
				const auto imgs = tr[QStringLiteral("album")].toObject()[QStringLiteral("images")].toArray();
				if (!imgs.isEmpty()) mt.coverUrl = imgs.first().toObject()[QStringLiteral("url")].toString();
				mt.source = TrackSource::Spotify;
				AppendUniqueTrack(col, seen, std::move(mt));
			}
		};

		// Stage 2: Paginate ALL user playlists (/v1/me/playlists) and ALL tracks in each playlist!
		auto fetchPlaylistsStage = [=]() {
			auto pls = std::make_shared<QVector<QPair<QString, QString>>>(); // (id, name)
			auto plPage = std::make_shared<int>(0);
			auto plListStep = std::make_shared<std::function<void(QUrl)>>();
			*plListStep = [=](QUrl url) {
				if (*plPage >= 4 || pls->size() >= 100) {
					auto keep = std::move(*plListStep);
					if (pls->isEmpty()) {
						res->ok = (res->totalTracks() > 0);
						if (!res->ok) res->error = QStringLiteral("Spotify не отдал треки по кукам — нажми «Войти и перенести» для захвата из веб-плеера.");
						onDone(std::move(*res));
						return;
					}
					auto idx = std::make_shared<int>(0);
					auto fetchOnePl = std::make_shared<std::function<void()>>();
					*fetchOnePl = [=] {
						if (*idx >= pls->size()) {
							res->ok = (res->totalTracks() > 0);
							if (!res->ok) res->error = QStringLiteral("Spotify не отдал треки по кукам — нажми «Войти и перенести» для захвата из веб-плеера.");
							auto keep2 = std::move(*fetchOnePl);
							onDone(std::move(*res));
							return;
						}
						const auto [pid, pname] = (*pls)[(*idx)++];
						const QString colId = QStringLiteral("sp_pl_") + pid;
						auto trPage = std::make_shared<int>(0);
						auto trStep = std::make_shared<std::function<void(QUrl)>>();
						*trStep = [=](QUrl trUrl) {
							if (*trPage >= 20) {
								auto keep3 = std::move(*trStep);
								if (*fetchOnePl) (*fetchOnePl)();
								return;
							}
							(*trPage)++;
							auto *trRep = net->get(makeSpReq(trUrl));
							QObject::connect(trRep, &QNetworkReply::finished, net, [=] {
								trRep->deleteLater();
								QString nextUrl;
								if (trRep->error() == QNetworkReply::NoError) {
									const auto root = QJsonDocument::fromJson(trRep->readAll()).object();
									const auto items = root[QStringLiteral("items")].toArray();
									if (!items.isEmpty()) {
										auto &col = EnsureCollection(*res, colId, QStringLiteral("Spotify · ") + pname, false, TrackSource::Spotify);
										QSet<QString> seen;
										for (const auto &t : col.tracks) seen.insert(DedupKey(t.artist, t.title));
										appendSpotifyTracks(items, col, seen);
									}
									nextUrl = root[QStringLiteral("next")].toString().trimmed();
								}
								if (!nextUrl.isEmpty() && *trPage < 20 && *trStep) {
									(*trStep)(QUrl(nextUrl));
								} else {
									auto keep3 = std::move(*trStep);
									if (*fetchOnePl) (*fetchOnePl)();
								}
							});
						};
						(*trStep)(QUrl(QStringLiteral("https://api.spotify.com/v1/playlists/%1/tracks?limit=100").arg(pid)));
					};
					(*fetchOnePl)();
					return;
				}
				(*plPage)++;
				auto *r = net->get(makeSpReq(url));
				QObject::connect(r, &QNetworkReply::finished, net, [=] {
					r->deleteLater();
					QString nextUrl;
					if (r->error() == QNetworkReply::NoError) {
						const auto root = QJsonDocument::fromJson(r->readAll()).object();
						for (const auto &pv : root[QStringLiteral("items")].toArray()) {
							const auto po = pv.toObject();
							const QString pid = po[QStringLiteral("id")].toString();
							const QString pname = po[QStringLiteral("name")].toString(QStringLiteral("Playlist")).trimmed();
							if (!pid.isEmpty() && pls->size() < 100) {
								pls->push_back({ pid, pname.isEmpty() ? QStringLiteral("Playlist") : pname });
							}
						}
						nextUrl = root[QStringLiteral("next")].toString().trimmed();
					}
					if (!nextUrl.isEmpty() && *plPage < 4 && pls->size() < 100 && *plListStep) {
						(*plListStep)(QUrl(nextUrl));
					} else {
						*plPage = 999;
						if (*plListStep) (*plListStep)(QUrl());
					}
				});
			};
			(*plListStep)(QUrl(QStringLiteral("https://api.spotify.com/v1/me/playlists?limit=50")));
		};

		// Stage 1: Paginate ALL liked tracks (/v1/me/tracks?limit=50, up to 100 pages = 5,000 tracks!)
		auto likesPage = std::make_shared<int>(0);
		auto likesStep = std::make_shared<std::function<void(QUrl)>>();
		*likesStep = [=](QUrl url) {
			if (*likesPage >= 100) {
				auto keep = std::move(*likesStep);
				fetchPlaylistsStage();
				return;
			}
			(*likesPage)++;
			auto *lkRep = net->get(makeSpReq(url));
			QObject::connect(lkRep, &QNetworkReply::finished, net, [=] {
				lkRep->deleteLater();
				QString nextUrl;
				if (lkRep->error() == QNetworkReply::NoError) {
					const auto root = QJsonDocument::fromJson(lkRep->readAll()).object();
					const auto items = root[QStringLiteral("items")].toArray();
					if (!items.isEmpty()) {
						auto &col = EnsureCollection(*res, QStringLiteral("sp_likes"), QStringLiteral("♥ Spotify · Любимые"), true, TrackSource::Spotify);
						QSet<QString> seen;
						for (const auto &t : col.tracks) seen.insert(DedupKey(t.artist, t.title));
						appendSpotifyTracks(items, col, seen);
					}
					nextUrl = root[QStringLiteral("next")].toString().trimmed();
				}
				if (!nextUrl.isEmpty() && *likesPage < 100 && *likesStep) {
					(*likesStep)(QUrl(nextUrl));
				} else {
					auto keep = std::move(*likesStep);
					fetchPlaylistsStage();
				}
			});
		};
		(*likesStep)(QUrl(QStringLiteral("https://api.spotify.com/v1/me/tracks?limit=50")));
	});
}

} // namespace

QStringList PlatformCookieDomains(const QString &platformId) {
	if (platformId == QStringLiteral("vk")) {
		return { QStringLiteral("vk.com"), QStringLiteral("vk.ru"), QStringLiteral("id.vk.com") };
	}
	if (platformId == QStringLiteral("yandex")) {
		return { QStringLiteral("yandex.ru"), QStringLiteral("music.yandex.ru"), QStringLiteral("yandex.com"), QStringLiteral("yandex.net") };
	}
	if (platformId == QStringLiteral("youtube")) {
		return { QStringLiteral("youtube.com"), QStringLiteral("music.youtube.com"), QStringLiteral("google.com") };
	}
	if (platformId == QStringLiteral("soundcloud")) {
		return { QStringLiteral("soundcloud.com") };
	}
	if (platformId == QStringLiteral("spotify")) {
		return { QStringLiteral("spotify.com"), QStringLiteral("open.spotify.com") };
	}
	return {};
}

std::vector<BrowserProfileInfo> DetectInstalledBrowsers() {
	std::vector<BrowserProfileInfo> out;
	const QString home = QDir::homePath();
	QSet<QString> seenPaths;

	struct GeckoRoot { QString key; QString name; QString ytDlp; QString path; };
	std::vector<GeckoRoot> geckoRoots;
#ifdef Q_OS_WIN
	const QString appData = qEnvironmentVariable("APPDATA");
	const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
	if (!appData.isEmpty()) {
		geckoRoots = {
			{ QStringLiteral("zen"), QStringLiteral("Zen Browser"), QStringLiteral("firefox"), appData + QStringLiteral("/zen/Profiles") },
			{ QStringLiteral("firefox"), QStringLiteral("Firefox"), QStringLiteral("firefox"), appData + QStringLiteral("/Mozilla/Firefox/Profiles") },
			{ QStringLiteral("librewolf"), QStringLiteral("LibreWolf"), QStringLiteral("firefox"), appData + QStringLiteral("/librewolf/Profiles") },
			{ QStringLiteral("floorp"), QStringLiteral("Floorp"), QStringLiteral("firefox"), appData + QStringLiteral("/Floorp/Profiles") },
			{ QStringLiteral("waterfox"), QStringLiteral("Waterfox"), QStringLiteral("firefox"), appData + QStringLiteral("/Waterfox/Profiles") },
		};
	}
#elif defined(Q_OS_MAC)
	const QString appSup = home + QStringLiteral("/Library/Application Support");
	geckoRoots = {
		{ QStringLiteral("zen"), QStringLiteral("Zen Browser"), QStringLiteral("firefox"), appSup + QStringLiteral("/zen/Profiles") },
		{ QStringLiteral("firefox"), QStringLiteral("Firefox"), QStringLiteral("firefox"), appSup + QStringLiteral("/Firefox/Profiles") },
		{ QStringLiteral("librewolf"), QStringLiteral("LibreWolf"), QStringLiteral("firefox"), appSup + QStringLiteral("/LibreWolf/Profiles") },
		{ QStringLiteral("floorp"), QStringLiteral("Floorp"), QStringLiteral("firefox"), appSup + QStringLiteral("/Floorp/Profiles") },
		{ QStringLiteral("waterfox"), QStringLiteral("Waterfox"), QStringLiteral("firefox"), appSup + QStringLiteral("/Waterfox/Profiles") },
	};
#else
	geckoRoots = {
		{ QStringLiteral("zen"), QStringLiteral("Zen Browser"), QStringLiteral("firefox"), home + QStringLiteral("/.config/zen") },
		{ QStringLiteral("zen"), QStringLiteral("Zen Browser"), QStringLiteral("firefox"), home + QStringLiteral("/.zen") },
		{ QStringLiteral("zen"), QStringLiteral("Zen Browser (Flatpak)"), QStringLiteral("firefox"), home + QStringLiteral("/.var/app/app.zen_browser.zen/.zen") },
		{ QStringLiteral("firefox"), QStringLiteral("Firefox"), QStringLiteral("firefox"), home + QStringLiteral("/.mozilla/firefox") },
		{ QStringLiteral("firefox"), QStringLiteral("Firefox (Flatpak)"), QStringLiteral("firefox"), home + QStringLiteral("/.var/app/org.mozilla.firefox/.mozilla/firefox") },
		{ QStringLiteral("firefox"), QStringLiteral("Firefox (Snap)"), QStringLiteral("firefox"), home + QStringLiteral("/snap/firefox/common/.mozilla/firefox") },
		{ QStringLiteral("librewolf"), QStringLiteral("LibreWolf"), QStringLiteral("firefox"), home + QStringLiteral("/.librewolf") },
		{ QStringLiteral("librewolf"), QStringLiteral("LibreWolf (Flatpak)"), QStringLiteral("firefox"), home + QStringLiteral("/.var/app/io.gitlab.librewolf-community/.librewolf") },
		{ QStringLiteral("floorp"), QStringLiteral("Floorp"), QStringLiteral("firefox"), home + QStringLiteral("/.floorp") },
		{ QStringLiteral("waterfox"), QStringLiteral("Waterfox"), QStringLiteral("firefox"), home + QStringLiteral("/.waterfox") },
	};
#endif

	for (const auto &gr : geckoRoots) {
		QDir baseDir(gr.path);
		if (!baseDir.exists()) continue;
		const auto subdirs = baseDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
		for (const auto &sd : subdirs) {
			const QString cookiePath = sd.absoluteFilePath() + QStringLiteral("/cookies.sqlite");
			QFileInfo ci(cookiePath);
			if (!ci.exists() || ci.size() <= 0) continue;
			const QString canon = ci.canonicalFilePath();
			if (seenPaths.contains(canon)) continue;
			seenPaths.insert(canon);

			QString profName = sd.fileName();
			const int dot = profName.indexOf(QLatin1Char('.'));
			if (dot > 0 && dot + 1 < profName.size()) profName = profName.mid(dot + 1);

			BrowserProfileInfo info;
			info.id = gr.key + QStringLiteral(":") + sd.fileName();
			info.browserName = gr.name;
			info.profileName = profName;
			info.family = QStringLiteral("gecko");
			info.ytDlpBrowser = gr.ytDlp + QStringLiteral(":") + sd.absoluteFilePath();
			info.cookieDbPath = cookiePath;
			info.displayLabel = QStringLiteral("%1 (%2)").arg(gr.name, profName);
			info.lastModified = ci.lastModified().toSecsSinceEpoch();
			out.push_back(std::move(info));
		}
	}

	struct ChromRoot { QString key; QString name; QString ytDlp; QString path; };
	std::vector<ChromRoot> chromRoots;
#ifdef Q_OS_WIN
	if (!localAppData.isEmpty()) {
		chromRoots.push_back({ QStringLiteral("chrome"), QStringLiteral("Google Chrome"), QStringLiteral("chrome"), localAppData + QStringLiteral("/Google/Chrome/User Data") });
		chromRoots.push_back({ QStringLiteral("chromium"), QStringLiteral("Chromium"), QStringLiteral("chromium"), localAppData + QStringLiteral("/Chromium/User Data") });
		chromRoots.push_back({ QStringLiteral("brave"), QStringLiteral("Brave"), QStringLiteral("brave"), localAppData + QStringLiteral("/BraveSoftware/Brave-Browser/User Data") });
		chromRoots.push_back({ QStringLiteral("vivaldi"), QStringLiteral("Vivaldi"), QStringLiteral("vivaldi"), localAppData + QStringLiteral("/Vivaldi/User Data") });
		chromRoots.push_back({ QStringLiteral("edge"), QStringLiteral("Microsoft Edge"), QStringLiteral("edge"), localAppData + QStringLiteral("/Microsoft/Edge/User Data") });
		chromRoots.push_back({ QStringLiteral("yandex-browser"), QStringLiteral("Яндекс Браузер"), QStringLiteral("chromium"), localAppData + QStringLiteral("/Yandex/YandexBrowser/User Data") });
	}
	if (!appData.isEmpty()) {
		chromRoots.push_back({ QStringLiteral("opera"), QStringLiteral("Opera"), QStringLiteral("opera"), appData + QStringLiteral("/Opera Software/Opera Stable") });
		chromRoots.push_back({ QStringLiteral("opera-gx"), QStringLiteral("Opera GX"), QStringLiteral("opera"), appData + QStringLiteral("/Opera Software/Opera GX Stable") });
	}
#elif defined(Q_OS_MAC)
	chromRoots = {
		{ QStringLiteral("chrome"), QStringLiteral("Google Chrome"), QStringLiteral("chrome"), appSup + QStringLiteral("/Google/Chrome") },
		{ QStringLiteral("chromium"), QStringLiteral("Chromium"), QStringLiteral("chromium"), appSup + QStringLiteral("/Chromium") },
		{ QStringLiteral("brave"), QStringLiteral("Brave"), QStringLiteral("brave"), appSup + QStringLiteral("/BraveSoftware/Brave-Browser") },
		{ QStringLiteral("vivaldi"), QStringLiteral("Vivaldi"), QStringLiteral("vivaldi"), appSup + QStringLiteral("/Vivaldi") },
		{ QStringLiteral("edge"), QStringLiteral("Microsoft Edge"), QStringLiteral("edge"), appSup + QStringLiteral("/Microsoft Edge") },
		{ QStringLiteral("opera"), QStringLiteral("Opera"), QStringLiteral("opera"), appSup + QStringLiteral("/com.operasoftware.Opera") },
		{ QStringLiteral("yandex-browser"), QStringLiteral("Яндекс Браузер"), QStringLiteral("chromium"), appSup + QStringLiteral("/Yandex/YandexBrowser") },
	};
#else
	chromRoots = {
		{ QStringLiteral("chrome"), QStringLiteral("Google Chrome"), QStringLiteral("chrome"), home + QStringLiteral("/.config/google-chrome") },
		{ QStringLiteral("chromium"), QStringLiteral("Chromium"), QStringLiteral("chromium"), home + QStringLiteral("/.config/chromium") },
		{ QStringLiteral("brave"), QStringLiteral("Brave"), QStringLiteral("brave"), home + QStringLiteral("/.config/BraveSoftware/Brave-Browser") },
		{ QStringLiteral("vivaldi"), QStringLiteral("Vivaldi"), QStringLiteral("vivaldi"), home + QStringLiteral("/.config/vivaldi") },
		{ QStringLiteral("edge"), QStringLiteral("Microsoft Edge"), QStringLiteral("edge"), home + QStringLiteral("/.config/microsoft-edge") },
		{ QStringLiteral("opera"), QStringLiteral("Opera"), QStringLiteral("opera"), home + QStringLiteral("/.config/opera") },
		{ QStringLiteral("yandex-browser"), QStringLiteral("Яндекс Браузер"), QStringLiteral("chromium"), home + QStringLiteral("/.config/yandex-browser") },
		{ QStringLiteral("yandex-browser-beta"), QStringLiteral("Яндекс Браузер Beta"), QStringLiteral("chromium"), home + QStringLiteral("/.config/yandex-browser-beta") },
	};
#endif

	for (const auto &cr : chromRoots) {
		QDir baseDir(cr.path);
		if (!baseDir.exists()) continue;
		QStringList candProfs = { QStringLiteral("Default"), QStringLiteral(".") };
		for (const auto &d : baseDir.entryList({ QStringLiteral("Profile *") }, QDir::Dirs)) {
			candProfs << d;
		}
		for (const auto &prof : candProfs) {
			const QString pDir = (prof == QStringLiteral(".")) ? cr.path : (cr.path + QStringLiteral("/") + prof);
			// Chromium >= 96 on Windows stores Cookies inside Network/Cookies
			QString cookiePath = pDir + QStringLiteral("/Network/Cookies");
			if (!QFileInfo::exists(cookiePath)) {
				cookiePath = pDir + QStringLiteral("/Cookies");
			}
			QFileInfo ci(cookiePath);
			if (!ci.exists() || ci.size() <= 0) continue;
			const QString canon = ci.canonicalFilePath();
			if (seenPaths.contains(canon)) continue;
			seenPaths.insert(canon);

			const QString niceProf = (prof == QStringLiteral(".")) ? QStringLiteral("Default") : prof;
			BrowserProfileInfo info;
			info.id = cr.key + QStringLiteral(":") + niceProf;
			info.browserName = cr.name;
			info.profileName = niceProf;
			info.family = QStringLiteral("chromium");
			info.ytDlpBrowser = (cr.key.startsWith(QStringLiteral("yandex")))
				? (QStringLiteral("chromium:") + pDir)
				: (cr.ytDlp + QStringLiteral(":") + niceProf);
			info.cookieDbPath = cookiePath;
			info.displayLabel = QStringLiteral("%1 (%2)").arg(cr.name, niceProf);
			info.lastModified = ci.lastModified().toSecsSinceEpoch();
			out.push_back(std::move(info));
		}
	}

	// Prefer Gecko (direct unencrypted cookie read!) & most recently active profile first
	std::sort(out.begin(), out.end(), [](const BrowserProfileInfo &a, const BrowserProfileInfo &b) {
		if ((a.family == QStringLiteral("gecko")) != (b.family == QStringLiteral("gecko"))) {
			return a.family == QStringLiteral("gecko");
		}
		return a.lastModified > b.lastModified;
	});
	return out;
}

std::vector<BrowserCookie> ReadGeckoCookies(
		const QString &sqlitePath,
		const QStringList &domainSuffixes) {
	std::vector<BrowserCookie> out;
	if (sqlitePath.isEmpty() || !QFileInfo::exists(sqlitePath)) return out;

	// Lock-safe copy of cookies.sqlite + WAL/SHM into an auto-cleaned temporary directory
	QTemporaryDir tmp;
	if (!tmp.isValid()) return out;
	const QString dstDb = tmp.filePath(QStringLiteral("cookies.sqlite"));
	if (!QFile::copy(sqlitePath, dstDb)) return out;
	if (QFileInfo::exists(sqlitePath + QStringLiteral("-wal"))) {
		QFile::copy(sqlitePath + QStringLiteral("-wal"), dstDb + QStringLiteral("-wal"));
	}
	if (QFileInfo::exists(sqlitePath + QStringLiteral("-shm"))) {
		QFile::copy(sqlitePath + QStringLiteral("-shm"), dstDb + QStringLiteral("-shm"));
	}

	sqlite3 *db = nullptr;
	if (sqlite3_open_v2(dstDb.toUtf8().constData(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
		if (db) sqlite3_close(db);
		return out;
	}

	const char *sql = "SELECT host, path, name, value, isSecure, expiry FROM moz_cookies;";
	sqlite3_stmt *stmt = nullptr;
	const qint64 nowSec = QDateTime::currentSecsSinceEpoch();
	if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
		while (sqlite3_step(stmt) == SQLITE_ROW) {
			const auto colText = [&](int col) {
				const unsigned char *raw = sqlite3_column_text(stmt, col);
				return raw ? QString::fromUtf8(reinterpret_cast<const char*>(raw)) : QString();
			};
			const QString host = colText(0);
			if (!DomainMatches(host, domainSuffixes)) continue;
			const qint64 expiry = sqlite3_column_int64(stmt, 5);
			// Some browsers store expiry in ms if huge, normalize safely
			const qint64 expSec = (expiry > 100000000000LL) ? (expiry / 1000) : expiry;
			if (expSec > 0 && expSec < nowSec) continue;

			BrowserCookie c;
			c.host = host;
			c.path = colText(1);
			c.name = colText(2);
			c.value = colText(3);
			c.secure = (sqlite3_column_int(stmt, 4) != 0);
			c.expiry = expSec;
			if (!c.name.isEmpty()) out.push_back(std::move(c));
		}
		sqlite3_finalize(stmt);
	}
	sqlite3_close(db);
	return out;
}

std::vector<BrowserCookie> ParseNetscapeCookiesFile(
		const QString &filePath,
		const QStringList &domainSuffixes) {
	std::vector<BrowserCookie> out;
	QFile f(filePath);
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return out;
	const qint64 nowSec = QDateTime::currentSecsSinceEpoch();
	while (!f.atEnd()) {
		QString line = QString::fromUtf8(f.readLine()).trimmed();
		if (line.isEmpty()) continue;
		if (line.startsWith(QStringLiteral("#HttpOnly_"))) {
			line = line.mid(10);
		} else if (line.startsWith(QLatin1Char('#'))) {
			continue;
		}
		const auto parts = line.split(QLatin1Char('\t'));
		if (parts.size() < 7) continue;
		const QString host = parts[0].trimmed();
		if (!DomainMatches(host, domainSuffixes)) continue;
		const qint64 expSec = parts[4].trimmed().toLongLong();
		if (expSec > 0 && expSec < nowSec) continue;

		BrowserCookie c;
		c.host = host;
		c.path = parts[2].trimmed();
		c.secure = (parts[3].trimmed().compare(QStringLiteral("TRUE"), Qt::CaseInsensitive) == 0);
		c.expiry = expSec;
		c.name = parts[5].trimmed();
		c.value = parts[6].trimmed();
		if (!c.name.isEmpty()) out.push_back(std::move(c));
	}
	return out;
}

QString BuildCookieHeader(const std::vector<BrowserCookie> &cookies) {
	// Sort so non-empty, newer-expiry, more-specific cookies win when deduplicating by cookie name
	auto sorted = cookies;
	std::stable_sort(sorted.begin(), sorted.end(), [](const BrowserCookie &a, const BrowserCookie &b) {
		const bool aEmpty = a.value.isEmpty();
		const bool bEmpty = b.value.isEmpty();
		if (aEmpty != bEmpty) return aEmpty && !bEmpty; // non-empty comes last (wins)
		if (a.expiry != b.expiry) return a.expiry < b.expiry; // later expiry comes last (wins)
		return a.host.size() < b.host.size();
	});
	QHash<QString, QString> byName;
	QStringList order;
	for (const auto &c : sorted) {
		if (c.name.isEmpty()) continue;
		if (c.value.isEmpty() && byName.contains(c.name) && !byName.value(c.name).isEmpty()) continue;
		if (!byName.contains(c.name)) order << c.name;
		byName[c.name] = c.value;
	}
	QStringList pairs;
	pairs.reserve(order.size());
	for (const auto &n : order) {
		pairs << (n + QLatin1Char('=') + byName.value(n));
	}
	return pairs.join(QStringLiteral("; "));
}

QString ExtractCookieFromHeader(const QString &cookieHeader, const QString &name) {
	const auto parts = cookieHeader.split(QLatin1Char(';'));
	for (const auto &raw : parts) {
		const QString p = raw.trimmed();
		const int eq = p.indexOf(QLatin1Char('='));
		if (eq <= 0) continue;
		if (p.left(eq).trimmed() == name) {
			return p.mid(eq + 1).trimmed();
		}
	}
	return QString();
}

QString ComputeYoutubeSapisidHash(
		const QString &sapisid,
		const QString &origin,
		qint64 unixSecondsOverride) {
	const qint64 ts = (unixSecondsOverride > 0) ? unixSecondsOverride : QDateTime::currentSecsSinceEpoch();
	const QByteArray payload = QStringLiteral("%1 %2 %3").arg(ts).arg(sapisid, origin).toUtf8();
	const QByteArray hex = QCryptographicHash::hash(payload, QCryptographicHash::Sha1).toHex();
	return QStringLiteral("SAPISIDHASH %1_%2").arg(ts).arg(QString::fromLatin1(hex));
}

void ParseVkAudioJson(const QJsonValue &root, SyncResult &out) {
	auto &mainCol = EnsureCollection(out, QStringLiteral("vk_my_music"), QStringLiteral("♥ VK · Моя музыка"), true, TrackSource::VkMusic);
	QSet<QString> seen;
	for (const auto &t : mainCol.tracks) seen.insert(DedupKey(t.artist, t.title));
	WalkVkJsonValue(root, mainCol, seen, out, 0);
}

void ParseVkMobileHtml(
		const QString &html,
		QStringList &discoveredPlaylistUrls,
		QString &ownerIdOut,
		SyncResult &out) {
	auto &col = EnsureCollection(out, QStringLiteral("vk_my_music"), QStringLiteral("♥ VK · Моя музыка"), true, TrackSource::VkMusic);
	QSet<QString> seen;
	for (const auto &t : col.tracks) seen.insert(DedupKey(t.artist, t.title));

	if (ownerIdOut.isEmpty()) {
		static const QRegularExpression ownerRe(QStringLiteral("audios(\\d+)"));
		const auto om = ownerRe.match(html);
		if (om.hasMatch()) ownerIdOut = om.captured(1);
	}

	// 1. Parse data-audio="[...]" or data-audio='[...]' attributes (handle both quote styles!)
	static const QRegularExpression dataAudioRe(
		QStringLiteral("data-audio=(?:\"(\\[[^\"]+\\])\"|'(\\[[^']+\\])')"));
	auto it = dataAudioRe.globalMatch(html);
	while (it.hasNext()) {
		const auto m = it.next();
		const QString captured = !m.captured(1).isEmpty() ? m.captured(1) : m.captured(2);
		const QString raw = UnescapeHtmlEntities(captured);
		const auto doc = QJsonDocument::fromJson(raw.toUtf8());
		if (doc.isArray()) {
			AppendTrackFromVkTuple(doc.array(), col, seen);
		}
	}

	// 2. Discover mobile playlist links (/music/playlist/<owner>_<id>_<hash>)
	static const QRegularExpression plLinkRe(QStringLiteral("(/music/playlist/-?\\d+_\\d+(?:_[a-zA-Z0-9]+)?)"));
	auto pit = plLinkRe.globalMatch(html);
	while (pit.hasNext()) {
		const QString path = pit.next().captured(1);
		if (!discoveredPlaylistUrls.contains(path)) {
			discoveredPlaylistUrls << path;
		}
	}
}

void ParseYandexLibraryJson(
		const QByteArray &jsonBytes,
		const QString &collectionName,
		bool isLikes,
		SyncResult &out) {
	const auto root = QJsonDocument::fromJson(jsonBytes).object();
	QJsonArray tracks;
	QString resolvedName = collectionName;

	// Modern api.music.yandex.net envelope: { "result": [tracks...] } OR { "result": { "title": ..., "tracks": [...] } }
	if (root[QStringLiteral("result")].isArray()) {
		tracks = root[QStringLiteral("result")].toArray();
	} else if (root[QStringLiteral("result")].isObject()) {
		const auto resObj = root[QStringLiteral("result")].toObject();
		tracks = resObj[QStringLiteral("tracks")].toArray();
		if (resolvedName.isEmpty()) resolvedName = resObj[QStringLiteral("title")].toString().trimmed();
	}
	// Legacy handlers/*.jsx shapes
	if (tracks.isEmpty()) {
		tracks = root[QStringLiteral("tracks")].toArray();
	}
	if (tracks.isEmpty() && root[QStringLiteral("playlist")].isObject()) {
		const auto po = root[QStringLiteral("playlist")].toObject();
		tracks = po[QStringLiteral("tracks")].toArray();
		if (resolvedName.isEmpty()) resolvedName = po[QStringLiteral("title")].toString().trimmed();
	}
	if (tracks.isEmpty()) return;

	const QString colId = isLikes
		? QStringLiteral("ym_likes")
		: (QStringLiteral("ym_pl_") + QString::fromLatin1(
			QCryptographicHash::hash(resolvedName.toUtf8(), QCryptographicHash::Sha1).toHex().left(10)));
	auto &col = EnsureCollection(out, colId, resolvedName.isEmpty() ? QStringLiteral("Яндекс Музыка") : resolvedName, isLikes, TrackSource::YandexMusic);
	QSet<QString> seen;
	for (const auto &t : col.tracks) seen.insert(DedupKey(t.artist, t.title));

	for (const auto &v : tracks) {
		const auto raw = v.toObject();
		const auto to = raw[QStringLiteral("track")].isObject() ? raw[QStringLiteral("track")].toObject() : raw;
		const QString title = to[QStringLiteral("title")].toString().trimmed();
		if (title.isEmpty()) continue;
		QStringList arts;
		for (const auto &av : to[QStringLiteral("artists")].toArray()) {
			const QString n = av.toObject()[QStringLiteral("name")].toString().trimmed();
			if (!n.isEmpty()) arts << n;
		}
		MusicTrack mt;
		mt.id = to[QStringLiteral("id")].toVariant().toString();
		mt.providerTrackId = mt.id;
		mt.title = title;
		mt.artist = arts.isEmpty() ? QStringLiteral("Яндекс Музыка") : arts.join(QStringLiteral(", "));
		mt.durationSec = int(to[QStringLiteral("durationMs")].toVariant().toLongLong() / 1000);
		QString cov = to[QStringLiteral("coverUri")].toString();
		if (!cov.isEmpty()) {
			cov.replace(QStringLiteral("%%"), QStringLiteral("400x400"));
			if (!cov.startsWith(QStringLiteral("http"))) cov = QStringLiteral("https://") + cov;
			mt.coverUrl = cov;
		}
		mt.source = TrackSource::YandexMusic;
		AppendUniqueTrack(col, seen, std::move(mt));
	}
}

void ParseYoutubeBrowseJson(
		const QByteArray &jsonBytes,
		const QString &collectionName,
		bool isLikes,
		QStringList &discoveredPlaylistBrowseIds,
		SyncResult &out) {
	const auto doc = QJsonDocument::fromJson(jsonBytes);
	if (doc.isNull()) return;
	const QString colId = isLikes
		? QStringLiteral("ytm_likes")
		: (QStringLiteral("ytm_pl_") + QString::fromLatin1(
			QCryptographicHash::hash(collectionName.toUtf8(), QCryptographicHash::Sha1).toHex().left(10)));
	const QString resolvedName = collectionName.isEmpty() ? QStringLiteral("YouTube Music") : collectionName;
	SyncedCollection tempCol;
	tempCol.id = colId;
	tempCol.name = resolvedName;
	tempCol.isLikes = isLikes;
	tempCol.source = TrackSource::YouTube;
	QSet<QString> seen;
	for (const auto &existing : out.collections) {
		if (existing.id == colId) {
			for (const auto &t : existing.tracks) seen.insert(DedupKey(t.artist, t.title));
			break;
		}
	}
	WalkYoutubeJsonValue(doc.isObject() ? QJsonValue(doc.object()) : QJsonValue(doc.array()),
		tempCol, seen, discoveredPlaylistBrowseIds, 0);
	if (!tempCol.tracks.empty()) {
		auto &dst = EnsureCollection(out, colId, resolvedName, isLikes, TrackSource::YouTube);
		for (auto &t : tempCol.tracks) dst.tracks.push_back(std::move(t));
	}
}

void ParseSoundCloudTracksJson(
		const QByteArray &jsonBytes,
		const QString &collectionName,
		bool isLikes,
		SyncResult &out) {
	const auto root = QJsonDocument::fromJson(jsonBytes).object();
	const auto arr = root[QStringLiteral("collection")].toArray();
	if (arr.isEmpty()) return;

	const QString colId = isLikes
		? QStringLiteral("sc_likes")
		: (QStringLiteral("sc_pl_") + QString::fromLatin1(
			QCryptographicHash::hash(collectionName.toUtf8(), QCryptographicHash::Sha1).toHex().left(10)));
	const QString resolvedName = collectionName.isEmpty() ? QStringLiteral("SoundCloud") : collectionName;
	SyncedCollection tempCol;
	tempCol.id = colId;
	tempCol.name = resolvedName;
	tempCol.isLikes = isLikes;
	tempCol.source = TrackSource::SoundCloud;
	QSet<QString> seen;
	for (const auto &existing : out.collections) {
		if (existing.id == colId) {
			for (const auto &t : existing.tracks) seen.insert(DedupKey(t.artist, t.title));
			break;
		}
	}

	for (const auto &v : arr) {
		const auto raw = v.toObject();
		const auto to = raw[QStringLiteral("track")].isObject() ? raw[QStringLiteral("track")].toObject() : raw;
		auto mt = ParseSoundCloudTrackObject(to);
		if (!mt.id.isEmpty()) {
			AppendUniqueTrack(tempCol, seen, std::move(mt));
		}
	}
	if (!tempCol.tracks.empty()) {
		auto &dst = EnsureCollection(out, colId, resolvedName, isLikes, TrackSource::SoundCloud);
		for (auto &t : tempCol.tracks) dst.tracks.push_back(std::move(t));
	}
}

void ParseYtDlpFlatPlaylistJson(
		const QByteArray &jsonBytes,
		const QString &platformId,
		const QString &fallbackName,
		bool isLikes,
		SyncResult &out) {
	const auto root = QJsonDocument::fromJson(jsonBytes).object();
	const auto entries = root[QStringLiteral("entries")].toArray();
	if (entries.isEmpty()) return;

	const TrackSource src = PlatformToSource(platformId);
	const QString title = root[QStringLiteral("title")].toString().trimmed();
	SyncedCollection col;
	col.id = QStringLiteral("ytdlp_%1_%2").arg(platformId).arg(isLikes ? QStringLiteral("likes") : QStringLiteral("pl"));
	col.name = title.isEmpty() ? fallbackName : title;
	col.isLikes = isLikes;
	col.source = src;
	QSet<QString> seen;

	for (const auto &ev : entries) {
		const auto eo = ev.toObject();
		QString t = eo[QStringLiteral("title")].toString().trimmed();
		QString a = eo[QStringLiteral("artist")].toString().trimmed();
		if (a.isEmpty()) a = eo[QStringLiteral("uploader")].toString().trimmed();
		if (a.isEmpty()) a = eo[QStringLiteral("channel")].toString().trimmed();
		if (t.isEmpty() || t == QStringLiteral("[Deleted video]") || t == QStringLiteral("[Private video]")) continue;
		if (a.endsWith(QStringLiteral(" - Topic"))) a.chop(8);

		MusicTrack mt;
		mt.id = eo[QStringLiteral("id")].toString();
		mt.providerTrackId = mt.id;
		mt.title = t;
		mt.artist = a.isEmpty() ? fallbackName : a;
		mt.durationSec = int(eo[QStringLiteral("duration")].toDouble(0.0));
		mt.externalUrl = eo[QStringLiteral("url")].toString();
		const auto thumbs = eo[QStringLiteral("thumbnails")].toArray();
		if (!thumbs.isEmpty()) mt.coverUrl = thumbs.last().toObject()[QStringLiteral("url")].toString();
		mt.source = src;
		AppendUniqueTrack(col, seen, std::move(mt));
	}
	if (!col.tracks.empty()) {
		out.collections.push_back(std::move(col));
	}
}

void SyncSoundCloudPublicProfile(
		QNetworkAccessManager *net,
		const QString &profileUrlOrName,
		const QString &soundCloudClientId,
		std::function<void(SyncResult)> onDone) {
	const auto res = std::make_shared<SyncResult>();
	res->platformId = QStringLiteral("soundcloud");
	if (!net || soundCloudClientId.trimmed().isEmpty()) {
		res->error = QStringLiteral("Не удалось получить SoundCloud client_id.");
		if (onDone) onDone(std::move(*res));
		return;
	}
	QString urlStr = profileUrlOrName.trimmed();
	if (!urlStr.startsWith(QStringLiteral("http://")) && !urlStr.startsWith(QStringLiteral("https://"))) {
		urlStr = QStringLiteral("https://soundcloud.com/") + urlStr.remove(QRegularExpression(QStringLiteral("^[@/]+")));
	}
	QUrl resUrl(QStringLiteral("https://api-v2.soundcloud.com/resolve"));
	QUrlQuery rq;
	rq.addQueryItem(QStringLiteral("url"), urlStr);
	rq.addQueryItem(QStringLiteral("client_id"), soundCloudClientId);
	resUrl.setQuery(rq);
	QNetworkRequest req(resUrl);
	req.setTransferTimeout(12000);
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	req.setRawHeader("User-Agent", kDesktopUserAgent);
	req.setRawHeader("Origin", "https://soundcloud.com");
	req.setRawHeader("Referer", "https://soundcloud.com/");
	auto *rep = net->get(req);
	QObject::connect(rep, &QNetworkReply::finished, net, [=] {
		rep->deleteLater();
		if (rep->error() != QNetworkReply::NoError) {
			res->error = QStringLiteral("Не удалось найти профиль SoundCloud (HTTP %1).")
				.arg(rep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
			if (onDone) onDone(std::move(*res));
			return;
		}
		const auto userObj = QJsonDocument::fromJson(rep->readAll()).object();
		const QString uid = QString::number(userObj[QStringLiteral("id")].toVariant().toLongLong());
		const QString uname = userObj[QStringLiteral("username")].toString(QStringLiteral("SoundCloud"));
		if (uid.isEmpty() || uid == QStringLiteral("0")) {
			res->error = QStringLiteral("Профиль SoundCloud не распознан.");
			if (onDone) onDone(std::move(*res));
			return;
		}
		SyncSoundCloudByUserIdInternal(net, uid, uname, soundCloudClientId, QString(), QString(), res, std::move(onDone));
	});
}

void SyncPlatformWithCookieHeader(
		QNetworkAccessManager *net,
		const QString &platformId,
		const QString &cookieHeader,
		const QString &soundCloudClientId,
		std::function<void(SyncResult)> onDone) {
	if (!net || cookieHeader.trimmed().isEmpty()) {
		SyncResult r;
		r.platformId = platformId;
		r.error = QStringLiteral("Куки для площадки пусты — сначала войди в аккаунт в браузере или в окне xogram.");
		if (onDone) onDone(std::move(r));
		return;
	}
	if (platformId == QStringLiteral("yandex")) {
		SyncYandexInternal(net, cookieHeader, std::move(onDone));
	} else if (platformId == QStringLiteral("youtube")) {
		SyncYoutubeInternal(net, cookieHeader, std::move(onDone));
	} else if (platformId == QStringLiteral("vk")) {
		SyncVkInternal(net, cookieHeader, std::move(onDone));
	} else if (platformId == QStringLiteral("soundcloud")) {
		SyncSoundCloudInternal(net, cookieHeader, soundCloudClientId, std::move(onDone));
	} else if (platformId == QStringLiteral("spotify")) {
		SyncSpotifyInternal(net, cookieHeader, std::move(onDone));
	} else {
		SyncResult r;
		r.platformId = platformId;
		r.error = QStringLiteral("Площадка не поддерживает прямой синк по кукам.");
		if (onDone) onDone(std::move(r));
	}
}

void SyncPlatformWithYtDlpBrowser(
		QObject *context,
		const QString &ytDlpPath,
		const BrowserProfileInfo &browser,
		const QString &platformId,
		std::function<void(SyncResult)> onDone) {
	if (!context || ytDlpPath.isEmpty()) {
		SyncResult r;
		r.platformId = platformId;
		r.error = QStringLiteral("yt-dlp не найден — используй встроенное окно «Войти и перенести» или импорт cookies.txt.");
		if (onDone) onDone(std::move(r));
		return;
	}
	QString targetUrl;
	QString label;
	if (platformId == QStringLiteral("youtube")) {
		targetUrl = QStringLiteral("https://music.youtube.com/playlist?list=LM");
		label = QStringLiteral("♥ YouTube Music · Понравившиеся");
	} else if (platformId == QStringLiteral("soundcloud")) {
		targetUrl = QStringLiteral("https://soundcloud.com/you/likes");
		label = QStringLiteral("♥ SoundCloud · Лайки");
	} else {
		SyncResult r;
		r.platformId = platformId;
		r.error = QStringLiteral("Для %1 с браузером %2 лучше нажать «Войти и перенести» или импортировать cookies.txt.")
			.arg(platformId.toUpper(), browser.browserName);
		if (onDone) onDone(std::move(r));
		return;
	}

	auto *proc = new QProcess(context);
	QStringList args;
	args << QStringLiteral("--cookies-from-browser") << browser.ytDlpBrowser
	     << QStringLiteral("--flat-playlist")
	     << QStringLiteral("--dump-single-json")
	     << QStringLiteral("--no-warnings")
	     << QStringLiteral("--playlist-end") << QStringLiteral("200")
	     << targetUrl;

	QTimer::singleShot(35000, proc, [proc] {
		if (proc && proc->state() != QProcess::NotRunning) proc->kill();
	});
	const auto weak = QPointer<QObject>(context);
	QObject::connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), context, [=](int code, QProcess::ExitStatus status) {
		const QByteArray stdoutData = proc->readAllStandardOutput();
		const QByteArray stderrData = proc->readAllStandardError();
		proc->deleteLater();
		if (!weak) return;
		SyncResult r;
		r.platformId = platformId;
		if (code == 0 && status == QProcess::NormalExit && !stdoutData.isEmpty()) {
			ParseYtDlpFlatPlaylistJson(stdoutData, platformId, label, true, r);
			r.ok = (r.totalTracks() > 0);
			r.accountName = browser.browserName;
		}
		if (!r.ok) {
			const QString errTxt = QString::fromUtf8(stderrData).trimmed().left(160);
			r.error = errTxt.isEmpty()
				? QStringLiteral("Не удалось прочитать куки из %1 (возможно, заблокирован keyring). Используй «Войти и перенести» или cookies.txt.").arg(browser.browserName)
				: errTxt;
		}
		if (onDone) onDone(std::move(r));
	});
	proc->start(ytDlpPath, args);
}

// ============================================================================
// Document-Start Passive fetch() + XMLHttpRequest + React Fiber + Shadow DOM Sync Script
// Works reliably on VK's new VKUI React SPA, YouTube Music, Yandex Music, Spotify & SoundCloud!
// Zero DRM bypass, zero spoofed tokens — strictly passive read of logged-in user's own session!
// ============================================================================
QByteArray BuildWebviewSyncScript(const QString &platformId) {
	return QStringLiteral(R"JS(
(function() {
	if (window !== window.top || window.__xogramSyncV2) return;
	window.__xogramSyncV2 = true;
	const PLATFORM = '%1';

	const state = {
		globalTracks: new Map(),      // key -> track
		collections: new Map(),       // colId -> { id, name, isLikes, tracks: Map }
		accountName: '',
		scClientId: '',
	};

	function normKey(artist, title) {
		return ((artist || '') + '|' + (title || '')).toLowerCase().replace(/\s+/g, ' ').trim();
	}
	function unesc(s) {
		if (!s) return '';
		return String(s)
			.replace(/&quot;|&#34;/g, '"')
			.replace(/&apos;|&#0?39;/g, "'")
			.replace(/&amp;/g, '&')
			.replace(/&lt;/g, '<')
			.replace(/&gt;/g, '>')
			.trim();
	}
	function parseDur(txt) {
		if (typeof txt === 'number') return txt > 10000 ? Math.round(txt / 1000) : Math.round(txt);
		if (!txt) return 0;
		const m = String(txt).trim().match(/(?:(\d+):)?(\d{1,2}):(\d{2})/);
		return m ? ((parseInt(m[1] || '0', 10) * 3600) + (parseInt(m[2], 10) * 60) + parseInt(m[3], 10)) : 0;
	}
	function getCol(id, name, isLikes) {
		if (!state.collections.has(id)) {
			state.collections.set(id, { id, name: name || id, isLikes: !!isLikes, tracks: new Map() });
		}
		const c = state.collections.get(id);
		if (name && (!c.name || c.name === id)) c.name = name;
		return c;
	}
	function recordTrack(tr, colId, colName, isLikes) {
		const title = unesc(tr.title);
		const artist = unesc(tr.artist);
		if (!title || title.length > 220) return;
		const k = normKey(artist, title);
		const item = {
			id: tr.id ? String(tr.id) : '',
			title,
			artist,
			album: unesc(tr.album || ''),
			durationSec: Math.max(0, parseInt(tr.durationSec || 0, 10) || 0),
			coverUrl: (tr.coverUrl && String(tr.coverUrl).startsWith('http')) ? String(tr.coverUrl) : '',
		};
		if (!state.globalTracks.has(k) || (!state.globalTracks.get(k).coverUrl && item.coverUrl)) {
			state.globalTracks.set(k, item);
		}
		if (colId) {
			const c = getCol(colId, colName, isLikes);
			if (!c.tracks.has(k) || (!c.tracks.get(k).coverUrl && item.coverUrl)) {
				c.tracks.set(k, item);
			}
		}
	}

	// ---- Recursive Passive JSON Extractors (immune to CSS/DOM redesigns!) ----
	const SKIP_KEYS = new Set(['parent', 'window', 'document', 'return', 'stateNode', '_owner', 'alternate', 'sibling', 'child', 'ref', 'view', 'ownerDocument']);
	function extractVkJson(node, colId, colName, isLikes, depth, seen) {
		if (!node || depth > 14) return;
		if (typeof node === 'object') {
			if (typeof Element !== 'undefined' && node instanceof Element) return;
			if (seen) {
				if (seen.has(node)) return;
				seen.add(node);
			}
		}
		if (Array.isArray(node)) {
			// Legacy/compact VK audio tuple: [id, owner_id, ..., title, artist, dur, ...]
			if (node.length >= 6 && typeof node[3] === 'string' && typeof node[4] === 'string' && typeof node[5] === 'number'
				&& Number(node[0]) > 0 && Number(node[1]) !== 0 && node[5] > 0 && node[5] < 36000) {
				let cov = '';
				if (typeof node[14] === 'string' && node[14]) {
					const parts = node[14].split(',').filter(Boolean);
					cov = parts[parts.length - 1] || '';
				}
				recordTrack({ id: node[1] + '_' + node[0], title: node[3], artist: node[4], durationSec: node[5], coverUrl: cov },
					colId || 'vk_main', colName || '♥ VK · Моя музыка', colId ? isLikes : true);
				return;
			}
			for (let i = 0; i < node.length; i++) extractVkJson(node[i], colId, colName, isLikes, depth + 1, seen);
			return;
		}
		if (typeof node !== 'object') return;
		// Modern VKUI / VK API audio object
		if (typeof node.title === 'string' && typeof node.artist === 'string' && typeof node.duration === 'number'
			&& node.duration > 0 && node.duration < 36000) {
			let cov = '', alb = '';
			if (node.album && typeof node.album === 'object') {
				alb = node.album.title || '';
				const th = node.album.thumb || {};
				cov = th.photo_600 || th.photo_300 || th.photo_270 || th.photo_135 || '';
			}
			const id = (node.owner_id && node.id) ? (node.owner_id + '_' + node.id) : (node.id || '');
			recordTrack({ id, title: node.title, artist: node.artist, album: alb, durationSec: node.duration, coverUrl: cov },
				colId || 'vk_main', colName || '♥ VK · Моя музыка', colId ? isLikes : true);
			return;
		}
		// VK playlist object containing nested audios
		if (typeof node.title === 'string' && (Array.isArray(node.audios) || Array.isArray(node.list)) && node.id) {
			const pid = 'vk_pl_' + (node.owner_id || '') + '_' + node.id;
			const pname = unesc(node.title);
			if (Array.isArray(node.audios)) extractVkJson(node.audios, pid, pname, false, depth + 1, seen);
			if (Array.isArray(node.list)) extractVkJson(node.list, pid, pname, false, depth + 1, seen);
			return;
		}
		for (const k of Object.keys(node)) {
			if (SKIP_KEYS.has(k)) continue;
			extractVkJson(node[k], colId, colName, isLikes, depth + 1, seen);
		}
	}

	function extractYoutubeJson(node, colId, colName, isLikes, depth) {
		if (!node || depth > 22) return;
		if (Array.isArray(node)) {
			for (let i = 0; i < node.length; i++) extractYoutubeJson(node[i], colId, colName, isLikes, depth + 1);
			return;
		}
		if (typeof node !== 'object') return;
		if (node.musicResponsiveListItemRenderer) {
			const r = node.musicResponsiveListItemRenderer;
			const fcs = r.flexColumns || [];
			const getRuns = (c) => (((c || {}).musicResponsiveListItemFlexColumnRenderer || {}).text || {}).runs || [];
			const title = getRuns(fcs[0]).map(x => x.text || '').join('').trim();
			let artists = [], dur = 0;
			for (const run of getRuns(fcs[1])) {
				const t = (run.text || '').trim();
				if (!t || t === '•' || t === '&' || t === ',') continue;
				const d = parseDur(t);
				if (d > 0 && t.length <= 8) { if (!dur) dur = d; continue; }
				const pt = (((((run.navigationEndpoint || {}).browseEndpoint || {}).browseEndpointContextSupportedConfigs || {}).browseEndpointContextMusicConfig || {}).pageType) || '';
				if (/ALBUM/i.test(pt) || /views|plays|просмотр|^Song$|^Video$|^Трек$|^Видео$/i.test(t)) continue;
				if (/ARTIST/i.test(pt) || artists.length === 0) artists.push(t);
			}
			for (const fc of (r.fixedColumns || [])) {
				const runs = (((fc || {}).musicResponsiveListItemFixedColumnRenderer || {}).text || {}).runs || [];
				for (const run of runs) { const d = parseDur(run.text); if (d > 0) { dur = d; break; } }
			}
			const thumbs = (((r.thumbnail || {}).musicThumbnailRenderer || {}).thumbnail || {}).thumbnails || [];
			const cov = thumbs.length ? (thumbs[thumbs.length - 1].url || '') : '';
			const vid = (r.playlistItemData && r.playlistItemData.videoId) || '';
			if (title) {
				recordTrack({ id: vid, title, artist: artists.join(', '), durationSec: dur, coverUrl: cov },
					colId || 'ytm_main', colName || '♥ YouTube Music', colId ? isLikes : true);
			}
			return;
		}
		for (const k of Object.keys(node)) extractYoutubeJson(node[k], colId, colName, isLikes, depth + 1);
	}

	function extractYandexJson(node, colId, colName, isLikes, depth) {
		if (!node || depth > 14) return;
		if (Array.isArray(node)) {
			for (let i = 0; i < node.length; i++) extractYandexJson(node[i], colId, colName, isLikes, depth + 1);
			return;
		}
		if (typeof node !== 'object') return;
		if (typeof node.title === 'string' && Array.isArray(node.artists) && (node.durationMs || node.id)) {
			const arts = node.artists.map(a => a && a.name).filter(Boolean).join(', ');
			let cov = node.coverUri || (node.albums && node.albums[0] && node.albums[0].coverUri) || '';
			if (cov) { cov = cov.replace('%%', '400x400'); if (!cov.startsWith('http')) cov = 'https://' + cov; }
			recordTrack({ id: node.id, title: node.title, artist: arts, durationSec: Math.round((node.durationMs || 0) / 1000), coverUrl: cov },
				colId || 'ym_main', colName || '♥ Яндекс Музыка', colId ? isLikes : true);
			return;
		}
		if (node.result && typeof node.result === 'object' && !Array.isArray(node.result) && Array.isArray(node.result.tracks)) {
			const pid = 'ym_pl_' + (node.result.kind || node.result.title || '0');
			extractYandexJson(node.result.tracks, pid, node.result.title || 'Яндекс Плейлист', node.result.kind === 3, depth + 1);
			return;
		}
		if (node.playlist && typeof node.playlist === 'object' && Array.isArray(node.playlist.tracks)) {
			const pid = 'ym_pl_' + (node.playlist.kind || node.playlist.title || '0');
			extractYandexJson(node.playlist.tracks, pid, node.playlist.title || 'Яндекс Плейлист', node.playlist.kind === 3, depth + 1);
			return;
		}
		for (const k of Object.keys(node)) extractYandexJson(node[k], colId, colName, isLikes, depth + 1);
	}

	function extractSpotifyJson(node, colId, colName, isLikes, depth) {
		if (!node || depth > 18) return;
		if (Array.isArray(node)) {
			for (let i = 0; i < node.length; i++) extractSpotifyJson(node[i], colId, colName, isLikes, depth + 1);
			return;
		}
		if (typeof node !== 'object') return;
		// REST API track object
		if (node.type === 'track' && typeof node.name === 'string' && Array.isArray(node.artists)) {
			const arts = node.artists.map(a => a && a.name).filter(Boolean).join(', ');
			const imgs = (node.album && node.album.images) || [];
			recordTrack({ id: node.id, title: node.name, artist: arts, durationSec: Math.round((node.duration_ms || 0) / 1000), coverUrl: imgs[0] ? imgs[0].url : '' },
				colId || 'sp_main', colName || '♥ Spotify', colId ? isLikes : true);
			return;
		}
		// Pathfinder GraphQL track object (trackUnion / data.__typename === 'Track')
		if ((node.__typename === 'Track' || node.trackUnion) && (node.name || (node.trackUnion && node.trackUnion.name))) {
			const t = node.trackUnion || node;
			const arts = ((t.artists && t.artists.items) || []).map(a => (a.profile && a.profile.name) || a.name).filter(Boolean).join(', ');
			const imgs = (((t.albumOfTrack || {}).coverArt || {}).sources) || [];
			const durMs = (t.duration && t.duration.totalMilliseconds) || 0;
			recordTrack({ id: t.id || t.uri || '', title: t.name, artist: arts, durationSec: Math.round(durMs / 1000), coverUrl: imgs[0] ? imgs[0].url : '' },
				colId || 'sp_main', colName || '♥ Spotify', colId ? isLikes : true);
			return;
		}
		for (const k of Object.keys(node)) extractSpotifyJson(node[k], colId, colName, isLikes, depth + 1);
	}

	function extractSoundCloudJson(node, colId, colName, isLikes, depth) {
		if (!node || depth > 14) return;
		if (Array.isArray(node)) {
			for (let i = 0; i < node.length; i++) extractSoundCloudJson(node[i], colId, colName, isLikes, depth + 1);
			return;
		}
		if (typeof node !== 'object') return;
		if (node.kind === 'track' && typeof node.title === 'string') {
			const u = node.user || {};
			let cov = node.artwork_url || u.avatar_url || '';
			if (cov) cov = cov.replace('-large.', '-t300x300.');
			recordTrack({ id: node.id, title: node.title, artist: u.username || 'SoundCloud', durationSec: Math.round((node.duration || 0) / 1000), coverUrl: cov },
				colId || 'sc_main', colName || '♥ SoundCloud', colId ? isLikes : true);
			return;
		}
		if (node.kind === 'playlist' && Array.isArray(node.tracks)) {
			extractSoundCloudJson(node.tracks, 'sc_pl_' + (node.id || '0'), node.title || 'SC Playlist', false, depth + 1);
			return;
		}
		for (const k of Object.keys(node)) extractSoundCloudJson(node[k], colId, colName, isLikes, depth + 1);
	}

	function inspectCapturedResponse(url, text) {
		if (!text || text.length < 16 || text.length > 12 * 1024 * 1024) return;
		let clean = text;
		if (clean.startsWith('<!--')) clean = clean.slice(4);
		if (clean.startsWith(")]}'")) clean = clean.slice(4);
		clean = clean.trim();
		if (!(clean.startsWith('{') || clean.startsWith('['))) return;
		let data;
		try { data = JSON.parse(clean); } catch (e) { return; }

		const u = String(url || '');
		if (u.includes('client_id=')) {
			const m = u.match(/client_id=([a-zA-Z0-9]{24,40})/);
			if (m) state.scClientId = m[1];
		}
		if (PLATFORM === 'vk' || u.includes('vk.com') || u.includes('vk.ru')) {
			// Match catalog, audio, playlist, AND VK SPA batch method/execute calls (skip chat/telemetry noise)
			if (!/stat_events|metrics|longpoll|notifier|al_im\.php|messages\.get/i.test(u)) {
				extractVkJson(data, null, null, true, 0, null);
			}
		} else if (PLATFORM === 'youtube' || u.includes('youtube.com')) {
			if (/youtubei\/v1\/(browse|next|search)/i.test(u)) extractYoutubeJson(data, null, null, true, 0);
		} else if (PLATFORM === 'yandex' || u.includes('yandex.')) {
			extractYandexJson(data, null, null, true, 0);
		} else if (PLATFORM === 'spotify' || u.includes('spotify.com')) {
			extractSpotifyJson(data, null, null, true, 0);
		} else if (PLATFORM === 'soundcloud' || u.includes('soundcloud.com')) {
			extractSoundCloudJson(data, null, null, true, 0);
		}
		updateHudLabel();
	}

	// ---- Hook window.fetch & XMLHttpRequest AT DOCUMENT_START (read-only passive tap!) ----
	try {
		const origFetch = window.fetch;
		if (typeof origFetch === 'function') {
			window.fetch = function(input, init) {
				const url = (typeof input === 'string') ? input : (input && input.url) || '';
				const p = origFetch.apply(this, arguments);
				p.then(resp => {
					try {
						if (resp && resp.ok && resp.clone) {
							resp.clone().text().then(txt => inspectCapturedResponse(url, txt)).catch(() => {});
						}
					} catch (e) {}
				}).catch(() => {});
				return p;
			};
		}
		const origOpen = XMLHttpRequest.prototype.open;
		const origSend = XMLHttpRequest.prototype.send;
		XMLHttpRequest.prototype.open = function(method, url) {
			this.__xoUrl = url;
			return origOpen.apply(this, arguments);
		};
		XMLHttpRequest.prototype.send = function() {
			this.addEventListener('load', function() {
				try {
					if ((!this.responseType || this.responseType === 'text') && typeof this.responseText === 'string') {
						inspectCapturedResponse(this.__xoUrl || this.responseURL || '', this.responseText);
					}
				} catch (e) {}
			});
			return origSend.apply(this, arguments);
		};
	} catch (e) {}

	// ---- React Fiber & Shadow DOM + Same-Origin API Fallback ----
	function scanReactFibers() {
		if (PLATFORM !== 'vk' && PLATFORM !== 'yandex') return;
		try {
			const visited = new WeakSet();
			const nodes = document.querySelectorAll('[class*="Audio"], [class*="audio"], [class*="Track"], [class*="Music"], [data-testid]');
			for (let i = 0; i < Math.min(nodes.length, 400); i++) {
				const el = nodes[i];
				for (const key of Object.keys(el)) {
					if (key.startsWith('__reactProps$') || key.startsWith('__reactFiber$')) {
						const prop = el[key];
						const target = (prop && prop.memoizedProps) ? prop.memoizedProps : prop;
						if (target && typeof target === 'object') {
							if (PLATFORM === 'vk') extractVkJson(target, 'vk_main', '♥ VK · Моя музыка', true, 6, visited);
							else extractYandexJson(target, 'ym_main', '♥ Яндекс Музыка', true, 8);
						}
					}
				}
			}
		} catch (e) {}
	}

	function bgImgUrl(el) {
		if (!el) return '';
		if (el.tagName === 'IMG' && el.src && el.src.startsWith('http')) return el.src;
		const img = el.querySelector && el.querySelector('img');
		if (img && img.src && img.src.startsWith('http')) return img.src;
		try {
			const bg = (typeof getComputedStyle === 'function' && getComputedStyle(el).backgroundImage) || '';
			const m = bg.match(/url\(["']?(https?:[^"')]+)["']?\)/);
			if (m) return m[1];
		} catch (e) {}
		return '';
	}

	function scrapeDomFallback() {
		// 1. VK (legacy + mobile + new VKUI fallback)
		document.querySelectorAll('.audio_row, [data-testid="audio-row"], .audio_item, .ai_body').forEach(row => {
			let title = '', artist = '', dur = 0, cover = '', id = '';
			const da = row.getAttribute && row.getAttribute('data-audio');
			if (da && da.startsWith('[')) {
				try {
					const arr = JSON.parse(da);
					if (arr[0] && arr[1]) id = arr[1] + '_' + arr[0];
					if (arr[3]) title = String(arr[3]);
					if (arr[4]) artist = String(arr[4]);
					if (arr[5]) dur = parseInt(arr[5], 10) || 0;
					if (arr[14]) { const p = String(arr[14]).split(','); cover = p[p.length - 1] || ''; }
				} catch (e) {}
			}
			if (!title) {
				const tEl = row.querySelector('.audio_row__title_inner, .ai_title, [class*="title"]');
				const aEl = row.querySelector('.audio_row__performers, .ai_artist, [class*="performer"], [class*="artist"]');
				const dEl = row.querySelector('.audio_row__duration, .ai_dur, [class*="duration"]');
				if (tEl) title = tEl.textContent.trim();
				if (aEl) artist = aEl.textContent.trim();
				if (dEl) dur = parseDur(dEl.textContent);
			}
			if (!cover) cover = bgImgUrl(row);
			if (title) recordTrack({ id, title, artist, durationSec: dur, coverUrl: cover }, 'vk_main', '♥ VK · Моя музыка', true);
		});

		// 2. Yandex Music DOM
		document.querySelectorAll('.d-track, [data-test-id*="TRACK"], [class*="HorizontalCardContainer"]').forEach(row => {
			const tEl = row.querySelector('.d-track__title, [class*="Track_title"], a[href*="/track/"]');
			const aEl = row.querySelector('.d-track__artists, [class*="Meta_artists"], a[href*="/artist/"]');
			const dEl = row.querySelector('.d-track__info, [class*="Duration"], time');
			if (tEl) recordTrack({ title: tEl.textContent, artist: aEl ? aEl.textContent : '', durationSec: dEl ? parseDur(dEl.textContent) : 0, coverUrl: bgImgUrl(row) },
				'ym_main', '♥ Яндекс Музыка', true);
		});

		// 3. Spotify Web DOM
		document.querySelectorAll('[data-testid="tracklist-row"]').forEach(row => {
			const tEl = row.querySelector('[data-testid="internal-track-link"] div, a[href*="/track/"] div, a[href*="/track/"]');
			const aEls = row.querySelectorAll('a[href*="/artist/"]');
			const artist = Array.from(aEls).map(x => x.textContent.trim()).filter(Boolean).join(', ');
			if (tEl) recordTrack({ title: tEl.textContent, artist, durationSec: parseDur(row.textContent), coverUrl: bgImgUrl(row) },
				'sp_main', '♥ Spotify', true);
		});

		// 4. SoundCloud Web DOM
		document.querySelectorAll('.soundList__item, .trackItem, .audibleTile, .sound__header').forEach(row => {
			const tEl = row.querySelector('.soundTitle__title, .trackItem__trackTitle, .audibleTile__heading');
			const aEl = row.querySelector('.soundTitle__username, .trackItem__username, .audibleTile__username');
			if (tEl) recordTrack({ title: tEl.textContent, artist: aEl ? aEl.textContent : '', durationSec: 0, coverUrl: bgImgUrl(row) },
				'sc_main', '♥ SoundCloud', true);
		});

		// 5. YouTube Music (ytInitialData + Polymer DOM)
		if (window.ytInitialData) extractYoutubeJson(window.ytInitialData, 'ytm_main', '♥ YouTube Music', true, 0);
		document.querySelectorAll('ytmusic-responsive-list-item-renderer').forEach(row => {
			const cols = row.querySelectorAll('yt-formatted-string');
			if (cols.length >= 2) {
				const rawMeta = cols[1].textContent.trim();
				const artist = rawMeta.split('•')[0].trim();
				recordTrack({ title: cols[0].textContent, artist, durationSec: parseDur(row.textContent), coverUrl: bgImgUrl(row) },
					'ytm_main', '♥ YouTube Music', true);
			}
		});
		scanReactFibers();
	}

	async function trySameOriginFetch() {
		try {
			if (location.hostname.includes('music.yandex.')) {
				const rAuth = await fetch('https://api.music.yandex.net/account/status', { credentials: 'include' });
				if (rAuth.ok) {
					const a = await rAuth.json();
					const acc = (a && a.result && a.result.account) || {};
					const uid = acc.uid ? String(acc.uid) : '';
					const login = (acc.login || '').trim();
					if (uid) {
						state.accountName = login || ('uid ' + uid);
						const rLk = await fetch('https://api.music.yandex.net/users/' + encodeURIComponent(uid) + '/likes/tracks', { credentials: 'include' });
						if (rLk.ok) {
							const lj = await rLk.json();
							const ids = (((lj && lj.result && lj.result.library && lj.result.library.tracks) || [])
								.map(x => x && x.id).filter(Boolean).slice(0, 200));
							if (ids.length) {
								const rTr = await fetch('https://api.music.yandex.net/tracks', {
									method: 'POST',
									credentials: 'include',
									headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
									body: 'track-ids=' + encodeURIComponent(ids.join(','))
								});
								if (rTr.ok) extractYandexJson(await rTr.json(), 'ym_likes', '♥ Яндекс · Мне нравится', true, 0);
							}
						}
					}
				}
			}
			if (location.hostname.includes('vk.com') || location.hostname.includes('vk.ru')) {
				let uid = (window.vk && window.vk.id) ? String(window.vk.id) : '';
				if (!uid || uid === '0') {
					const pm = location.pathname.match(/\/audios(\d+)/);
					if (pm) uid = pm[1];
				}
				if (uid && uid !== '0') {
					state.accountName = 'id' + uid;
					const r = await fetch('/al_audio.php?act=load_section', {
						method: 'POST',
						credentials: 'include',
						headers: { 'Content-Type': 'application/x-www-form-urlencoded', 'X-Requested-With': 'XMLHttpRequest' },
						body: 'access_hash=&al=1&claim=0&is_loading_all=1&offset=0&owner_id=' + encodeURIComponent(uid) + '&playlist_id=-1&type=playlist'
					});
					if (r.ok) inspectCapturedResponse(location.origin + '/al_audio.php?act=load_section', await r.text());
				}
			}
		} catch (e) {}
	}

	function sendToXogram(mode) {
		const cols = [];
		state.collections.forEach(c => {
			if (c.tracks.size > 0) {
				cols.push({ id: c.id, name: c.name, isLikes: c.isLikes, tracks: Array.from(c.tracks.values()) });
			}
		});
		const allTracks = Array.from(state.globalTracks.values());
		const h1 = document.querySelector('h1');
		const plName = (h1 && h1.textContent.trim()) || document.title.split('|')[0].split('—')[0].trim();
		if (window.external && window.external.invoke) {
			window.external.invoke(JSON.stringify({
				event: 'xogram_import_tracks',
				platform: PLATFORM,
				mode: mode || 'picker',
				accountName: state.accountName || '',
				scClientId: state.scClientId || '',
				playlistName: plName,
				collections: cols,
				tracks: allTracks
			}));
		}
		return allTracks.length;
	}

	let hudLbl = null;
	function updateHudLabel() {
		if (!hudLbl) return;
		const n = state.globalTracks.size;
		let plCount = 0;
		state.collections.forEach(c => { if (c.tracks.size > 0) plCount++; });
		if (n > 0) {
			hudLbl.textContent = '● Найдено: ' + n + ' тр.' + (plCount > 1 ? (' · ' + plCount + ' списк.') : '');
			hudLbl.style.color = '#4ade80';
		} else {
			hudLbl.textContent = 'xogram Sync · войди и открой треки';
			hudLbl.style.color = '#e5e7eb';
		}
	}

	function mountBar() {
		if (!document.body || document.getElementById('xogram-sync-bar')) return;
		const bar = document.createElement('div');
		bar.id = 'xogram-sync-bar';
		bar.style.cssText = 'position:fixed;right:18px;bottom:18px;z-index:2147483647;display:flex;align-items:center;gap:7px;padding:10px 14px;background:rgba(12,13,18,0.96);backdrop-filter:blur(14px);border:1px solid rgba(255,255,255,0.2);border-radius:16px;box-shadow:0 12px 32px rgba(0,0,0,0.65);font-family:system-ui,-apple-system,sans-serif;color:#fff;font-size:12.5px;';

		hudLbl = document.createElement('span');
		hudLbl.style.cssText = 'font-weight:800;letter-spacing:0.2px;margin-right:4px;';
		updateHudLabel();

		const btnPick = document.createElement('button');
		btnPick.textContent = '⬇ Перенести…';
		btnPick.style.cssText = 'background:#fff;color:#070709;border:none;border-radius:11px;padding:7px 12px;font-weight:700;cursor:pointer;font-size:12px;';
		btnPick.onclick = async () => {
			hudLbl.textContent = 'Собираем…';
			await trySameOriginFetch();
			scrapeDomFallback();
			const n = sendToXogram('picker');
			if (n > 0) {
				hudLbl.textContent = '✓ Открыт выбор в xogram (' + n + ' тр.)';
				hudLbl.style.color = '#4ade80';
				setTimeout(updateHudLabel, 2500);
			} else {
				hudLbl.textContent = 'Открой «Моя музыка» или плейлист';
			}
		};

		const btnLikes = document.createElement('button');
		btnLikes.textContent = '♥ В Любимые';
		btnLikes.style.cssText = 'background:#f43f5e;color:#fff;border:none;border-radius:11px;padding:7px 12px;font-weight:700;cursor:pointer;font-size:12px;';
		btnLikes.onclick = async () => {
			hudLbl.textContent = 'Собираем лайки…';
			await trySameOriginFetch();
			scrapeDomFallback();
			sendToXogram('likes');
			updateHudLabel();
		};

		const btnAll = document.createElement('button');
		btnAll.textContent = '⬇ Догрузить все';
		btnAll.style.cssText = 'background:rgba(255,255,255,0.12);color:#fff;border:1px solid rgba(255,255,255,0.2);border-radius:11px;padding:7px 11px;font-weight:600;cursor:pointer;font-size:12px;';
		btnAll.onclick = async () => {
			btnAll.disabled = true;
			await trySameOriginFetch();
			let stagnant = 0, lastCount = 0;
			for (let step = 0; step < 35; step++) {
				scrapeDomFallback();
				const cnt = state.globalTracks.size;
				hudLbl.textContent = 'Собираем: ' + cnt + ' тр.…';
				if (cnt === lastCount) stagnant++; else stagnant = 0;
				lastCount = cnt;
				if (stagnant >= 4 && cnt > 0) break;
				window.scrollBy(0, 950);
				document.querySelectorAll('[role="main"], .main-view-container__scroll-node, .audio_page_content, [data-overlayscrollbars-viewport]').forEach(el => { el.scrollTop += 950; });
				await new Promise(r => setTimeout(r, 280));
			}
			sendToXogram('picker');
			updateHudLabel();
			btnAll.disabled = false;
		};

		bar.appendChild(hudLbl);
		bar.appendChild(btnPick);
		bar.appendChild(btnLikes);
		bar.appendChild(btnAll);
		document.body.appendChild(bar);
	}

	if (document.readyState === 'loading') {
		document.addEventListener('DOMContentLoaded', () => { mountBar(); scrapeDomFallback(); updateHudLabel(); });
	} else {
		mountBar(); scrapeDomFallback(); updateHudLabel();
	}
	setInterval(() => { mountBar(); updateHudLabel(); }, 1000);
})();
)JS").arg(platformId).toUtf8();
}

} // namespace Xogram::Music
