// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/music/music_window.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_origin.h"
#include "data/data_forum_topic.h"
#include "data/data_media_types.h"
#include "data/data_saved_music.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "media/audio/media_audio.h"
#include "media/audio/media_audio_track.h"
#include "media/player/media_player_instance.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "styles/palette.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/layer_widget.h"
#include "ui/layers/show.h"
#include "ui/rp_widget.h"
#include "ui/widgets/popup_menu.h"
#include "webview/webview_embed.h"
#include "window/window_controller.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"
#include "xogram/appearance/appearance_settings.h"
#include "xogram/music/music_account_sync.h"
#include "xogram/music/music_api_client.h"
#include "xogram/music/music_engine.h"
#include "xogram/music/music_proxy.h"
#include "xogram/music/music_resolver.h"
#include "xogram/music/music_taste.h"
#include "xogram/ui/in_window_peer_picker.h"

#include <cmath>

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QProcess>
#include <QtCore/QQueue>
#include <QtCore/QSet>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeySequence>
#include <QtGui/QLinearGradient>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QRadialGradient>
#include <QtGui/QShortcut>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <QtNetwork/QTcpServer>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QColorDialog>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFontComboBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QInputDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QSlider>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStyledItemDelegate>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <cmath>
#include <random>

namespace Xogram::Music {
namespace {

constexpr double kPi = 3.14159265358979323846;

[[nodiscard]] QString FindMusicToolExecutable(const QString &baseName) {
	QString fileName = baseName;
#ifdef Q_OS_WIN
	if (!fileName.endsWith(u".exe"_q, Qt::CaseInsensitive)) {
		fileName += u".exe"_q;
	}
#endif
	const QString appDir = QCoreApplication::applicationDirPath();
	const QStringList localCandidates = {
		QDir(appDir).filePath(u"tools/"_q + fileName),
		QDir(appDir).filePath(fileName),
	};
	for (const auto &cand : localCandidates) {
		const QFileInfo fi(cand);
		if (fi.exists() && fi.isFile() && fi.isExecutable()) {
			return fi.absoluteFilePath();
		}
	}
	return QStandardPaths::findExecutable(baseName);
}

void ResolveYtDlpTrackAsync(
		QObject *owner,
		const QString &ytDlpPath,
		MusicProxyManager *proxyMgr,
		const CanonicalTrackMeta &meta,
		Fn<void(const QString &)> onStatus,
		Fn<void(const QString &)> onReady,
		Fn<void()> onFail,
		QPointer<QProcess> *activeProcOut = nullptr,
		int attempt = 0) {
	if (!owner || !Current().ytDlpEnabled || ytDlpPath.isEmpty()) {
		if (onFail) onFail();
		return;
	}

	const QString cacheKey = CanonicalCacheKey(meta);
	const QString hash = QString::fromLatin1(
		QCryptographicHash::hash(cacheKey.toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
	const QString cacheDir = MusicCacheDir();
	QDir().mkpath(cacheDir);
	for (const auto &ext : { u".opus"_q, u".m4a"_q, u".webm"_q, u".ogg"_q, u".mp3"_q }) {
		const QString p = QDir(cacheDir).filePath(u"yt_%1%2"_q.arg(hash, ext));
		if (QFileInfo::exists(p) && QFileInfo(p).size() > 8192) {
			if (onReady) onReady(p);
			return;
		}
	}

	const QString primaryArtist = meta.artists.isEmpty() ? QString() : meta.artists.first();
	const QString qFull = CleanTrackSearchQuery(primaryArtist, meta.title);
	const QString qTitleOnly = CleanTrackSearchQuery(QString(), meta.title);
	const QString directUrl = DirectYtDlpUrlForTrack(meta);
	if (directUrl.isEmpty() && qFull.isEmpty() && qTitleOnly.isEmpty()) {
		if (onFail) onFail();
		return;
	}

	if (activeProcOut && *activeProcOut) {
		(*activeProcOut)->kill();
		(*activeProcOut)->deleteLater();
		*activeProcOut = nullptr;
	}

	const QString activeProxy = (proxyMgr && proxyMgr->mode() != u"off"_q)
		? proxyMgr->activeProxyUrl()
		: QString();
	const bool preferProxyYt = (proxyMgr
		&& (proxyMgr->mode() == u"custom"_q || proxyMgr->mode() == u"always"_q)
		&& !activeProxy.isEmpty());
	const QString fmt = (Current().audioQuality == u"standard"_q)
		? u"bestaudio[abr<=128]/bestaudio"_q
		: u"bestaudio[acodec=opus]/bestaudio[ext=m4a]/bestaudio"_q;

	const auto ownerGuard = QPointer<QObject>(owner);
	const auto proxyGuard = QPointer<MusicProxyManager>(proxyMgr);

	auto runDownloadUrl = [=](const QString &targetUrl, const QString &proxyArg, int nextAttempt) {
		if (!ownerGuard) return;
		if (onStatus) {
			onStatus(nextAttempt <= 1
				? u"⚡ yt-dlp: загружаем найденный фулл…"_q
				: u"⚡ yt-dlp: качаем с резервного источника…"_q);
		}
		QStringList args;
		args << u"-4"_q << u"-N"_q << u"8"_q
		     << u"--no-playlist"_q << u"--no-warnings"_q << u"--no-part"_q
		     << u"--match-filter"_q << u"!is_live"_q
		     << u"--socket-timeout"_q << u"6"_q << u"--retries"_q << u"1"_q
		     << u"--max-filesize"_q << u"35M"_q
		     << u"-f"_q << fmt
		     << u"-o"_q << QDir(cacheDir).filePath(u"yt_%1.%(ext)s"_q.arg(hash));
		if (!proxyArg.isEmpty()) {
			args << u"--proxy"_q << proxyArg;
		}
		args << targetUrl;

		auto *proc = new QProcess(ownerGuard.data());
		if (activeProcOut) *activeProcOut = proc;
		QTimer::singleShot(22000, proc, [proc] {
			if (proc && proc->state() != QProcess::NotRunning) {
				proc->kill();
			}
		});
		QObject::connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), ownerGuard.data(), [=](int exitCode, QProcess::ExitStatus status) {
			if (activeProcOut && *activeProcOut == proc) *activeProcOut = nullptr;
			proc->deleteLater();
			if (!ownerGuard) return;
			if (exitCode == 0 && status == QProcess::NormalExit) {
				const auto files = QDir(cacheDir).entryInfoList({ u"yt_%1.*"_q.arg(hash) }, QDir::Files);
				for (const auto &fi : files) {
					if (fi.size() > 8192 && !fi.fileName().endsWith(u".part"_q)) {
						LocalMusicStateDb::Instance().putBinding({ cacheKey, u"oauth_cache"_q, fi.absoluteFilePath(), 0, 0, meta.durationMs });
						if (onReady) onReady(fi.absoluteFilePath());
						return;
					}
				}
			}
			if (!proxyArg.isEmpty() && proxyGuard) {
				proxyGuard->reportActiveFailure();
			}
			if (nextAttempt <= 2) {
				ResolveYtDlpTrackAsync(ownerGuard.data(), ytDlpPath, proxyGuard.data(), meta, onStatus, onReady, onFail, activeProcOut, nextAttempt);
				return;
			}
			if (onFail) onFail();
		});
		proc->start(ytDlpPath, args);
	};

	// Fast-path: direct YouTube Music ID or SoundCloud URL on attempt 0
	if (attempt == 0 && !directUrl.isEmpty()) {
		const bool isYtUrl = directUrl.contains(u"youtube.com"_q, Qt::CaseInsensitive)
			|| directUrl.contains(u"youtu.be"_q, Qt::CaseInsensitive);
		const QString pArg = (isYtUrl && !activeProxy.isEmpty()) ? activeProxy : QString();
		runDownloadUrl(directUrl, pArg, 1);
		return;
	}

	// Choose search backend & cleaned query per attempt (up to 3 smart attempts)
	QString searchSpec;
	QString proxyArg;
	const QString baseQuery = !qFull.isEmpty() ? qFull : qTitleOnly;
	if (attempt == 0) {
		if (preferProxyYt) {
			searchSpec = u"ytsearch5:%1"_q.arg(baseQuery);
			proxyArg = activeProxy;
		} else {
			searchSpec = u"scsearch5:%1"_q.arg(baseQuery);
		}
	} else if (attempt == 1) {
		if (preferProxyYt) {
			searchSpec = u"scsearch5:%1"_q.arg(baseQuery);
		} else {
			searchSpec = u"ytsearch5:%1"_q.arg(baseQuery);
			if (!activeProxy.isEmpty()) proxyArg = activeProxy;
		}
	} else if (attempt == 2) {
		// Attempt 2: try cleaned title-only (if different & descriptive) or YouTube with "audio" suffix
		const bool canUseTitleOnly = !qTitleOnly.isEmpty() && qTitleOnly.size() >= 4 && qTitleOnly != baseQuery;
		if (canUseTitleOnly) {
			searchSpec = preferProxyYt
				? u"ytsearch5:%1"_q.arg(qTitleOnly)
				: u"scsearch5:%1"_q.arg(qTitleOnly);
			if (preferProxyYt) proxyArg = activeProxy;
		} else {
			searchSpec = u"ytsearch5:%1 audio"_q.arg(baseQuery);
			if (!activeProxy.isEmpty()) proxyArg = activeProxy;
		}
	} else {
		if (onFail) onFail();
		return;
	}

	if (onStatus) {
		onStatus(attempt == 0
			? u"⚡ yt-dlp: подбираем точный фулл…"_q
			: (attempt == 1
				? u"⚡ yt-dlp: ищем на резервной площадке…"_q
				: u"⚡ yt-dlp: уточняем поиск…"_q));
	}

	// Phase 1: Fast flat-playlist JSON probe (top 5 candidates) + PickBestYtDlpCandidate scoring
	QStringList probeArgs;
	probeArgs << u"-4"_q << u"--flat-playlist"_q << u"--dump-single-json"_q
	          << u"--no-warnings"_q << u"--socket-timeout"_q << u"4"_q
	          << u"--playlist-end"_q << u"5"_q;
	if (!proxyArg.isEmpty()) {
		probeArgs << u"--proxy"_q << proxyArg;
	}
	probeArgs << searchSpec;

	auto *probe = new QProcess(ownerGuard.data());
	if (activeProcOut) *activeProcOut = probe;
	QTimer::singleShot(12000, probe, [probe] {
		if (probe && probe->state() != QProcess::NotRunning) {
			probe->kill();
		}
	});
	QObject::connect(probe, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), ownerGuard.data(), [=](int exitCode, QProcess::ExitStatus status) {
		const QByteArray rawOut = probe->readAllStandardOutput();
		if (activeProcOut && *activeProcOut == probe) *activeProcOut = nullptr;
		probe->deleteLater();
		if (!ownerGuard) return;

		QString chosenUrl;
		if (exitCode == 0 && status == QProcess::NormalExit && !rawOut.isEmpty()) {
			const auto doc = QJsonDocument::fromJson(rawOut);
			const auto entriesArr = doc.object().value(u"entries"_q).toArray();
			std::vector<YtDlpProbeEntry> entries;
			entries.reserve(entriesArr.size());
			for (const auto &v : entriesArr) {
				const auto obj = v.toObject();
				YtDlpProbeEntry e;
				e.url = obj.value(u"webpage_url"_q).toString();
				if (e.url.isEmpty()) e.url = obj.value(u"url"_q).toString();
				const QString vidId = obj.value(u"id"_q).toString();
				if (!e.url.startsWith(u"http"_q, Qt::CaseInsensitive) && vidId.size() == 11) {
					e.url = u"https://www.youtube.com/watch?v="_q + vidId;
				}
				e.title = obj.value(u"title"_q).toString();
				e.uploader = obj.value(u"uploader"_q).toString();
				if (e.uploader.isEmpty()) e.uploader = obj.value(u"channel"_q).toString();
				e.durationSec = int(std::llround(obj.value(u"duration"_q).toDouble(0.0)));
				e.isLive = obj.value(u"is_live"_q).toBool(false)
					|| (obj.value(u"live_status"_q).toString() == u"is_live"_q);
				if (!e.url.isEmpty()) {
					entries.push_back(std::move(e));
				}
			}
			const int bestIdx = PickBestYtDlpCandidate(meta, entries);
			if (bestIdx >= 0 && bestIdx < int(entries.size())) {
				chosenUrl = entries[bestIdx].url;
			}
		}

		if (!chosenUrl.isEmpty()) {
			runDownloadUrl(chosenUrl, proxyArg, attempt + 1);
			return;
		}

		if (!proxyArg.isEmpty() && proxyGuard) {
			proxyGuard->reportActiveFailure();
		}
		if (attempt < 2) {
			ResolveYtDlpTrackAsync(ownerGuard.data(), ytDlpPath, proxyGuard.data(), meta, onStatus, onReady, onFail, activeProcOut, attempt + 1);
		} else {
			if (onFail) onFail();
		}
	});
	probe->start(ytDlpPath, probeArgs);
}

constexpr double kMusicHalfPi = 1.5707963267948966;

[[nodiscard]] QString EqConfigFingerprint(const EqualizerConfig &eq) {
	QString s = u"%1|%2|%3|%4|%5|"_q
		.arg(eq.enabled ? 1 : 0)
		.arg(int(std::llround(eq.speedRatio * 1000.0)))
		.arg(eq.reverbMix)
		.arg(eq.bassBoost)
		.arg(eq.spatial8D ? 1 : 0);
	for (double g : eq.gainsDb) {
		s += QString::number(int(std::llround(g * 10.0))) + u","_q;
	}
	return s;
}

struct YtDlpAltCandidate {
	QString sourceTag; // "YT" or "SC"
	QString url;
	QString title;
	QString uploader;
	int durationSec = 0;
};

void ProbeYtDlpAlternativesAsync(
		QObject *owner,
		const QString &ytDlpPath,
		MusicProxyManager *proxyMgr,
		const QString &query,
		Fn<void(std::vector<YtDlpAltCandidate>)> onDone) {
	if (!owner || ytDlpPath.isEmpty() || query.trimmed().isEmpty()) {
		if (onDone) onDone({});
		return;
	}
	const QString activeProxy = (proxyMgr && proxyMgr->mode() != u"off"_q)
		? proxyMgr->activeProxyUrl()
		: QString();
	const auto ownerGuard = QPointer<QObject>(owner);

	struct GatherState {
		int pending = 2;
		std::vector<YtDlpAltCandidate> ytItems;
		std::vector<YtDlpAltCandidate> scItems;
		Fn<void(std::vector<YtDlpAltCandidate>)> onDone;
	};
	auto st = std::make_shared<GatherState>();
	st->onDone = std::move(onDone);

	auto finishOne = [st, ownerGuard]() {
		if (--st->pending > 0) return;
		if (!ownerGuard) return;
		std::vector<YtDlpAltCandidate> merged;
		merged.reserve(st->ytItems.size() + st->scItems.size());
		for (auto &c : st->ytItems) merged.push_back(std::move(c));
		for (auto &c : st->scItems) merged.push_back(std::move(c));
		if (st->onDone) st->onDone(std::move(merged));
	};

	auto runProbe = [=](const QString &tag, const QString &spec, const QString &proxyArg) {
		QStringList args;
		args << u"-4"_q << u"--flat-playlist"_q << u"--dump-single-json"_q
		     << u"--no-warnings"_q << u"--socket-timeout"_q << u"5"_q
		     << u"--playlist-end"_q << (tag == u"YT"_q ? u"6"_q : u"4"_q);
		if (!proxyArg.isEmpty()) {
			args << u"--proxy"_q << proxyArg;
		}
		args << spec;
		auto *proc = new QProcess(ownerGuard.data());
		QTimer::singleShot(11000, proc, [proc] {
			if (proc && proc->state() != QProcess::NotRunning) proc->kill();
		});
		QObject::connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), ownerGuard.data(), [=](int exitCode, QProcess::ExitStatus status) {
			const QByteArray raw = proc->readAllStandardOutput();
			proc->deleteLater();
			if (ownerGuard && exitCode == 0 && status == QProcess::NormalExit && !raw.isEmpty()) {
				const auto doc = QJsonDocument::fromJson(raw);
				const auto arr = doc.object().value(u"entries"_q).toArray();
				auto &dest = (tag == u"YT"_q) ? st->ytItems : st->scItems;
				for (const auto &v : arr) {
					const auto obj = v.toObject();
					const bool isLive = obj.value(u"is_live"_q).toBool(false)
						|| (obj.value(u"live_status"_q).toString() == u"is_live"_q);
					if (isLive) continue;
					YtDlpAltCandidate c;
					c.sourceTag = tag;
					c.url = obj.value(u"webpage_url"_q).toString();
					if (c.url.isEmpty()) c.url = obj.value(u"url"_q).toString();
					const QString vidId = obj.value(u"id"_q).toString();
					if (!c.url.startsWith(u"http"_q, Qt::CaseInsensitive) && vidId.size() == 11) {
						c.url = u"https://www.youtube.com/watch?v="_q + vidId;
					}
					c.title = obj.value(u"title"_q).toString();
					c.uploader = obj.value(u"uploader"_q).toString();
					if (c.uploader.isEmpty()) c.uploader = obj.value(u"channel"_q).toString();
					c.durationSec = int(std::llround(obj.value(u"duration"_q).toDouble(0.0)));
					if (!c.url.isEmpty() && !c.title.isEmpty()) {
						dest.push_back(std::move(c));
					}
				}
			}
			finishOne();
		});
		proc->start(ytDlpPath, args);
	};

	const QString cleanQ = query.trimmed();
	runProbe(u"YT"_q, u"ytsearch6:%1"_q.arg(cleanQ), activeProxy);
	runProbe(u"SC"_q, u"scsearch4:%1"_q.arg(cleanQ), QString());
}

void DownloadYtDlpExactUrlAsync(
		QObject *owner,
		const QString &ytDlpPath,
		MusicProxyManager *proxyMgr,
		const CanonicalTrackMeta &meta,
		const QString &exactUrl,
		Fn<void(const QString &)> onReady,
		Fn<void()> onFail,
		QPointer<QProcess> *activeProcOut = nullptr) {
	if (!owner || ytDlpPath.isEmpty() || exactUrl.trimmed().isEmpty()) {
		if (onFail) onFail();
		return;
	}
	const QString cacheKey = CanonicalCacheKey(meta);
	const QString hash = QString::fromLatin1(
		QCryptographicHash::hash(cacheKey.toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
	const QString cacheDir = MusicCacheDir();
	// Remove old cached files for this track so the user's chosen version replaces them cleanly!
	for (const auto &fi : QDir(cacheDir).entryInfoList({ u"yt_%1.*"_q.arg(hash) }, QDir::Files)) {
		(void)QFile::remove(fi.absoluteFilePath());
	}

	if (activeProcOut && *activeProcOut) {
		(*activeProcOut)->kill();
		(*activeProcOut)->deleteLater();
		*activeProcOut = nullptr;
	}

	const QString activeProxy = (proxyMgr && proxyMgr->mode() != u"off"_q)
		? proxyMgr->activeProxyUrl()
		: QString();
	const bool isYtUrl = exactUrl.contains(u"youtube.com"_q, Qt::CaseInsensitive)
		|| exactUrl.contains(u"youtu.be"_q, Qt::CaseInsensitive);
	const QString proxyArg = (isYtUrl && !activeProxy.isEmpty()) ? activeProxy : QString();
	const QString fmt = (Current().audioQuality == u"standard"_q)
		? u"bestaudio[abr<=128]/bestaudio"_q
		: u"bestaudio[acodec=opus]/bestaudio[ext=m4a]/bestaudio"_q;

	QStringList args;
	args << u"-4"_q << u"-N"_q << u"8"_q
	     << u"--no-playlist"_q << u"--no-warnings"_q << u"--no-part"_q
	     << u"--socket-timeout"_q << u"6"_q << u"--retries"_q << u"1"_q
	     << u"--max-filesize"_q << u"35M"_q
	     << u"-f"_q << fmt
	     << u"-o"_q << QDir(cacheDir).filePath(u"yt_%1.%(ext)s"_q.arg(hash));
	if (!proxyArg.isEmpty()) {
		args << u"--proxy"_q << proxyArg;
	}
	args << exactUrl;

	const auto ownerGuard = QPointer<QObject>(owner);
	auto *proc = new QProcess(ownerGuard.data());
	if (activeProcOut) *activeProcOut = proc;
	QTimer::singleShot(25000, proc, [proc] {
		if (proc && proc->state() != QProcess::NotRunning) proc->kill();
	});
	QObject::connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), ownerGuard.data(), [=](int exitCode, QProcess::ExitStatus status) {
		if (activeProcOut && *activeProcOut == proc) *activeProcOut = nullptr;
		proc->deleteLater();
		if (!ownerGuard) return;
		if (exitCode == 0 && status == QProcess::NormalExit) {
			for (const auto &fi : QDir(cacheDir).entryInfoList({ u"yt_%1.*"_q.arg(hash) }, QDir::Files)) {
				if (fi.size() > 8192 && !fi.fileName().endsWith(u".part"_q)) {
					LocalMusicStateDb::Instance().putBinding({ cacheKey, u"oauth_cache"_q, fi.absoluteFilePath(), 0, 0, meta.durationMs });
					if (onReady) onReady(fi.absoluteFilePath());
					return;
				}
			}
		}
		if (onFail) onFail();
	});
	proc->start(ytDlpPath, args);
}

// ============================================================================
// Synced Karaoke LRC Parser + Delegate (Click any line to seek!)
// ============================================================================
struct SyncedLyricLine {
	double timeSec = -1.0; // < 0 for unsynced plain lyrics
	QString text;
};

[[nodiscard]] std::vector<SyncedLyricLine> ParseSyncedLrc(const QString &raw, bool *isSyncedOut = nullptr) {
	std::vector<SyncedLyricLine> out;
	bool hasTimestamps = false;
	static const QRegularExpression tagRe(u"\\[(\\d{1,3}):(\\d{2})(?:[.:](\\d{1,3}))?\\]"_q);
	const auto lines = raw.split(u'\n');
	for (const auto &rawLine : lines) {
		const QString trimmed = rawLine.trimmed();
		if (trimmed.isEmpty()) continue;
		auto it = tagRe.globalMatch(trimmed);
		std::vector<double> times;
		int lastEnd = 0;
		while (it.hasNext()) {
			const auto m = it.next();
			const int mins = m.captured(1).toInt();
			const int secs = m.captured(2).toInt();
			const QString fracStr = m.captured(3);
			double frac = 0.0;
			if (fracStr.size() == 1) frac = fracStr.toDouble() / 10.0;
			else if (fracStr.size() == 2) frac = fracStr.toDouble() / 100.0;
			else if (fracStr.size() >= 3) frac = fracStr.left(3).toDouble() / 1000.0;
			times.push_back(mins * 60.0 + secs + frac);
			lastEnd = int(m.capturedEnd());
		}
		if (!times.empty()) {
			hasTimestamps = true;
			const QString lyricText = trimmed.mid(lastEnd).trimmed();
			for (double t : times) {
				out.push_back({ t, lyricText.isEmpty() ? u"♪  ♪  ♪"_q : lyricText });
			}
		} else {
			// Skip LRC metadata tags like [ar:Artist], [ti:Title], [al:Album]
			static const QRegularExpression metaRe(u"^\\[[a-zA-Z]+:.*\\]$"_q);
			if (metaRe.match(trimmed).hasMatch()) continue;
			out.push_back({ -1.0, trimmed });
		}
	}
	if (hasTimestamps) {
		out.erase(
			std::remove_if(out.begin(), out.end(), [](const SyncedLyricLine &l) { return l.timeSec < 0.0; }),
			out.end());
		std::stable_sort(out.begin(), out.end(), [](const SyncedLyricLine &a, const SyncedLyricLine &b) {
			return a.timeSec < b.timeSec;
		});
	}
	if (isSyncedOut) *isSyncedOut = hasTimestamps;
	return out;
}

class KaraokeLyricDelegate final : public QStyledItemDelegate {
public:
	explicit KaraokeLyricDelegate(QObject *parent = nullptr) : QStyledItemDelegate(parent) {}

	void setActiveRow(int row) { _activeRow = row; }
	void setAccentColor(const QColor &c) { _accent = c; }
	void setLightMode(bool light) { _isLight = light; }

	QSize sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &idx) const override {
		const bool active = (idx.row() == _activeRow);
		const int w = std::max(320, opt.rect.width() - 32);
		QFont f = opt.font;
		f.setPixelSize(active ? 21 : 15);
		f.setWeight(active ? QFont::ExtraBold : QFont::DemiBold);
		const QFontMetrics fm(f);
		const QRect br = fm.boundingRect(QRect(0, 0, w, 400), Qt::AlignHCenter | Qt::TextWordWrap, idx.data(Qt::DisplayRole).toString());
		return QSize(opt.rect.width(), std::max(active ? 44 : 32, br.height() + (active ? 18 : 12)));
	}

	void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override {
		p->save();
		p->setRenderHint(QPainter::Antialiasing, true);
		const QString text = idx.data(Qt::DisplayRole).toString();
		const bool active = (idx.row() == _activeRow);
		const bool past = (_activeRow >= 0 && idx.row() < _activeRow);
		const bool hovered = (opt.state & QStyle::State_MouseOver);

		QRectF r = opt.rect.adjusted(16, 2, -16, -2);
		if (active) {
			QColor glow = _accent;
			glow.setAlpha(_isLight ? 30 : 48);
			p->setPen(Qt::NoPen);
			p->setBrush(glow);
			p->drawRoundedRect(r, 12, 12);
		} else if (hovered) {
			p->setPen(Qt::NoPen);
			p->setBrush(_isLight ? QColor(0, 0, 0, 14) : QColor(255, 255, 255, 16));
			p->drawRoundedRect(r, 10, 10);
		}

		QFont f = opt.font;
		f.setPixelSize(active ? 21 : 15);
		f.setWeight(active ? QFont::ExtraBold : QFont::DemiBold);
		p->setFont(f);

		QColor fg;
		if (active) {
			fg = _isLight ? _accent.darker(130) : QColor(0xff, 0xff, 0xff);
		} else if (past) {
			fg = _isLight ? QColor(0x18, 0x1a, 0x22, 95) : QColor(0xff, 0xff, 0xff, 88);
		} else {
			fg = _isLight ? QColor(0x18, 0x1a, 0x22, 165) : QColor(0xff, 0xff, 0xff, 160);
		}
		p->setPen(fg);
		p->drawText(r.adjusted(12, 4, -12, -4), Qt::AlignCenter | Qt::TextWordWrap, text);
		p->restore();
	}

private:
	int _activeRow = -1;
	QColor _accent = QColor(0x63, 0x66, 0xf1);
	bool _isLight = false;
};

// ============================================================================
// Serverless Listening Party (#xgparty) Card Codec (Works in any Telegram chat!)
// ============================================================================
struct ListeningPartyPayload {
	MusicTrack current;
	double posSec = 0.0;
	qint64 sentAtMs = 0;
	bool playing = true;
	std::vector<MusicTrack> queue;
};

[[nodiscard]] QString EncodeListeningPartyCard(const ListeningPartyPayload &party) {
	auto serTrack = [](const MusicTrack &t) {
		QJsonObject o;
		o[u"t"_q] = t.title;
		o[u"a"_q] = t.artist;
		o[u"s"_q] = int(t.source);
		if (!t.providerTrackId.isEmpty()) o[u"p"_q] = t.providerTrackId;
		else if (!t.id.isEmpty()) o[u"p"_q] = t.id;
		if (!t.coverUrl.isEmpty()) o[u"c"_q] = t.coverUrl;
		if (t.durationSec > 0) o[u"d"_q] = t.durationSec;
		return o;
	};
	QJsonObject root;
	root[u"v"_q] = 1;
	root[u"cur"_q] = serTrack(party.current);
	root[u"pos"_q] = int(std::llround(std::max(0.0, party.posSec)));
	root[u"ts"_q] = party.sentAtMs > 0 ? party.sentAtMs : QDateTime::currentMSecsSinceEpoch();
	root[u"play"_q] = party.playing;
	QJsonArray qArr;
	for (size_t i = 0; i < party.queue.size() && i < 12; ++i) {
		qArr.push_back(serTrack(party.queue[i]));
	}
	if (!qArr.isEmpty()) root[u"q"_q] = qArr;

	const QByteArray b64 = QJsonDocument(root).toJson(QJsonDocument::Compact)
		.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
	const QString label = party.current.artist.isEmpty()
		? party.current.title
		: (party.current.artist + u" — "_q + party.current.title);
	const int pSec = int(std::floor(std::max(0.0, party.posSec)));
	const QString timeStr = u"%1:%2"_q.arg(pSec / 60).arg(pSec % 60, 2, 10, QLatin1Char('0'));
	QString msg = u"🎧 xogram Listening Party · Комната прослушивания\n"
		"▶ %1\n"
		"⏱ %2 · %3"_q
			.arg(label, timeStr, party.playing ? u"Играет"_q : u"Пауза"_q);
	if (!party.queue.empty()) {
		msg += u" · Очередь: %1"_q.arg(party.queue.size());
	}
	msg += u"\n\nПКМ по сообщению в xogram → «Присоединиться к комнате»\n#xgparty v1|"_q
		+ QString::fromLatin1(b64);
	return msg;
}

[[nodiscard]] bool TryParseListeningPartyMessage(const QString &text, ListeningPartyPayload *out) {
	const int idx = text.indexOf(u"#xgparty v1|"_q);
	if (idx < 0) return false;
	QString b64 = text.mid(idx + 12).trimmed();
	const int sp = b64.indexOf(QRegularExpression(u"\\s"_q));
	if (sp > 0) b64 = b64.left(sp);
	const QByteArray raw = QByteArray::fromBase64(b64.toLatin1(), QByteArray::Base64UrlEncoding);
	const auto doc = QJsonDocument::fromJson(raw);
	if (!doc.isObject()) return false;
	const auto root = doc.object();
	auto parseTrack = [](const QJsonObject &o) {
		MusicTrack t;
		t.title = o[u"t"_q].toString().trimmed();
		t.artist = o[u"a"_q].toString().trimmed();
		t.source = TrackSource(o[u"s"_q].toInt(int(TrackSource::WebLink)));
		t.providerTrackId = o[u"p"_q].toString().trimmed();
		t.id = t.providerTrackId;
		t.coverUrl = o[u"c"_q].toString().trimmed();
		t.durationSec = o[u"d"_q].toInt(0);
		return t;
	};
	ListeningPartyPayload p;
	p.current = parseTrack(root[u"cur"_q].toObject());
	if (p.current.title.isEmpty()) return false;
	p.posSec = root[u"pos"_q].toDouble(0.0);
	p.sentAtMs = root[u"ts"_q].toVariant().toLongLong();
	p.playing = root[u"play"_q].toBool(true);
	for (const auto &qv : root[u"q"_q].toArray()) {
		const auto qt = parseTrack(qv.toObject());
		if (!qt.title.isEmpty()) p.queue.push_back(qt);
	}
	if (out) *out = std::move(p);
	return true;
}

struct SkinColors {
	QString themeId = u"obsidian_dot"_q;
	bool isLight = false;
	QColor bg;
	QColor rail;
	QColor card;
	QColor surfaceHover;
	QColor accent;
	QColor accent2;
	QColor fg;
	QColor sub;
	QColor border;
	QColor dockBg;
	int radius = 14;
	int glowPct = 75;
	int blurPct = 75;
	QString heroEffect = u"auto"_q;
	bool ambientParticles = true;
	bool beatPulse = true;
	bool hoverShimmer = true;
	bool dynamicCoverColor = true;
	QString dockStyle = u"glass"_q;
	QString rowDensity = u"normal"_q;
	QString fontFamily;
	int fontScalePct = 100;
	QString animSpeed = u"normal"_q;
	int topBarVizOpacity = 85;
};

[[nodiscard]] double ColorLum(const QColor &c) {
	return (0.299 * c.red() + 0.587 * c.green() + 0.114 * c.blue()) / 255.0;
}

[[nodiscard]] QColor MixColor(const QColor &a, const QColor &b, double t) {
	t = std::clamp(t, 0.0, 1.0);
	return QColor(
		int(std::lround(a.red() * (1.0 - t) + b.red() * t)),
		int(std::lround(a.green() * (1.0 - t) + b.green() * t)),
		int(std::lround(a.blue() * (1.0 - t) + b.blue() * t)),
		int(std::lround(a.alpha() * (1.0 - t) + b.alpha() * t)));
}

[[nodiscard]] QColor EnsureReadable(QColor fg, const QColor &bg, bool isLight) {
	const QColor target = isLight ? QColor(0x10, 0x12, 0x18) : QColor(0xf8, 0xf9, 0xfc);
	for (int i = 0; i < 6; ++i) {
		if (std::abs(ColorLum(fg) - ColorLum(bg)) >= 0.42) break;
		fg = MixColor(fg, target, 0.35);
	}
	return fg;
}

[[nodiscard]] SkinColors BaseThemePalette(const QString &themeId) {
	SkinColors c;
	c.themeId = themeId;
	if (themeId == u"liquid_glass"_q) {
		c.bg = QColor(0x07, 0x0c, 0x16);
		c.rail = QColor(0x05, 0x09, 0x12);
		c.card = QColor(0x11, 0x1b, 0x2c);
		c.surfaceHover = QColor(0x19, 0x29, 0x42);
		c.accent = QColor(0x38, 0xbd, 0xf8);
		c.accent2 = QColor(0x81, 0x8c, 0xf8);
		c.fg = QColor(0xf0, 0xf7, 0xff);
		c.sub = QColor(0x8c, 0xa4, 0xc4);
		c.border = QColor(0x38, 0x58, 0x82);
		c.dockBg = QColor(0x0d, 0x16, 0x26, 224);
		return c;
	}
	if (themeId == u"vinyl_studio"_q) {
		c.bg = QColor(0x0f, 0x0d, 0x0c);
		c.rail = QColor(0x0a, 0x08, 0x07);
		c.card = QColor(0x1a, 0x16, 0x13);
		c.surfaceHover = QColor(0x26, 0x20, 0x1b);
		c.accent = QColor(0xf5, 0x9e, 0x0b);
		c.accent2 = QColor(0xfb, 0x71, 0x85);
		c.fg = QColor(0xfa, 0xf3, 0xe8);
		c.sub = QColor(0xa6, 0x97, 0x88);
		c.border = QColor(0x3a, 0x2f, 0x24);
		c.dockBg = QColor(0x17, 0x13, 0x10, 238);
		return c;
	}
	if (themeId == u"cyber_synth"_q) {
		c.bg = QColor(0x06, 0x06, 0x12);
		c.rail = QColor(0x04, 0x04, 0x0c);
		c.card = QColor(0x11, 0x0e, 0x24);
		c.surfaceHover = QColor(0x1d, 0x16, 0x3a);
		c.accent = QColor(0x22, 0xd3, 0xee);
		c.accent2 = QColor(0xe8, 0x3e, 0xff);
		c.fg = QColor(0xf4, 0xf2, 0xff);
		c.sub = QColor(0x9a, 0x8d, 0xc4);
		c.border = QColor(0x3b, 0x28, 0x6b);
		c.dockBg = QColor(0x0d, 0x0b, 0x1e, 236);
		return c;
	}
	if (themeId == u"aurora_mist"_q) {
		c.bg = QColor(0x09, 0x0b, 0x12);
		c.rail = QColor(0x06, 0x08, 0x0e);
		c.card = QColor(0x13, 0x18, 0x26);
		c.surfaceHover = QColor(0x1c, 0x24, 0x38);
		c.accent = QColor(0x34, 0xd3, 0x99);
		c.accent2 = QColor(0xa7, 0x8b, 0xfa);
		c.fg = QColor(0xf3, 0xf8, 0xfb);
		c.sub = QColor(0x8e, 0xa2, 0xb8);
		c.border = QColor(0x26, 0x36, 0x4a);
		c.dockBg = QColor(0x10, 0x16, 0x24, 224);
		return c;
	}
	if (themeId == u"midnight_velvet"_q) {
		c.bg = QColor(0x0d, 0x08, 0x0c);
		c.rail = QColor(0x08, 0x05, 0x08);
		c.card = QColor(0x19, 0x10, 0x17);
		c.surfaceHover = QColor(0x26, 0x18, 0x24);
		c.accent = QColor(0xe5, 0xb8, 0x69);
		c.accent2 = QColor(0xc0, 0x84, 0xfc);
		c.fg = QColor(0xfa, 0xf3, 0xf8);
		c.sub = QColor(0xa8, 0x92, 0xa4);
		c.border = QColor(0x3b, 0x26, 0x38);
		c.dockBg = QColor(0x16, 0x0e, 0x14, 236);
		return c;
	}
	if (themeId == u"nordic_frost"_q) {
		c.bg = QColor(0x0b, 0x11, 0x18);
		c.rail = QColor(0x08, 0x0d, 0x13);
		c.card = QColor(0x14, 0x1e, 0x2a);
		c.surfaceHover = QColor(0x1c, 0x2a, 0x3b);
		c.accent = QColor(0x7d, 0xd3, 0xfc);
		c.accent2 = QColor(0xe2, 0xe8, 0xf0);
		c.fg = QColor(0xf1, 0xf6, 0xfc);
		c.sub = QColor(0x8b, 0xa0, 0xb8);
		c.border = QColor(0x2b, 0x3f, 0x56);
		c.dockBg = QColor(0x11, 0x1a, 0x24, 226);
		return c;
	}
	if (themeId == u"monolith_pro"_q) {
		c.bg = QColor(0x09, 0x09, 0x0b);
		c.rail = QColor(0x06, 0x06, 0x08);
		c.card = QColor(0x12, 0x12, 0x15);
		c.surfaceHover = QColor(0x1c, 0x1c, 0x21);
		c.accent = QColor(0xf5, 0x9e, 0x0b);
		c.accent2 = QColor(0x10, 0xb9, 0x81);
		c.fg = QColor(0xf4, 0xf4, 0xf5);
		c.sub = QColor(0x88, 0x88, 0x94);
		c.border = QColor(0x27, 0x27, 0x2a);
		c.dockBg = QColor(0x10, 0x10, 0x13, 244);
		return c;
	}
	if (themeId == u"solaris_sunset"_q) {
		c.bg = QColor(0x0e, 0x0a, 0x12);
		c.rail = QColor(0x09, 0x07, 0x0d);
		c.card = QColor(0x1b, 0x13, 0x22);
		c.surfaceHover = QColor(0x28, 0x1c, 0x32);
		c.accent = QColor(0xfb, 0x71, 0x85);
		c.accent2 = QColor(0xf5, 0x9e, 0x0b);
		c.fg = QColor(0xfc, 0xf2, 0xf5);
		c.sub = QColor(0xb0, 0x95, 0xa8);
		c.border = QColor(0x3f, 0x29, 0x45);
		c.dockBg = QColor(0x18, 0x11, 0x1f, 232);
		return c;
	}
	if (themeId == u"paper_minimal"_q) {
		c.isLight = true;
		c.bg = QColor(0xf4, 0xf4, 0xf7);
		c.rail = QColor(0xea, 0xeb, 0xf0);
		c.card = QColor(0xff, 0xff, 0xff);
		c.surfaceHover = QColor(0xe6, 0xe8, 0xef);
		c.accent = QColor(0xff, 0x4d, 0x2e);
		c.accent2 = QColor(0x63, 0x66, 0xf1);
		c.fg = QColor(0x11, 0x13, 0x1a);
		c.sub = QColor(0x5e, 0x64, 0x75);
		c.border = QColor(0xd8, 0xdc, 0xe6);
		c.dockBg = QColor(0xff, 0xff, 0xff, 238);
		return c;
	}
	// Default: Obsidian Dot (Nothing / Dotify OLED)
	c.themeId = u"obsidian_dot"_q;
	c.bg = QColor(0x07, 0x07, 0x09);
	c.rail = QColor(0x04, 0x04, 0x06);
	c.card = QColor(0x12, 0x13, 0x18);
	c.surfaceHover = QColor(0x1b, 0x1d, 0x25);
	c.accent = QColor(0xff, 0xff, 0xff);
	c.accent2 = QColor(0x63, 0x66, 0xf1);
	c.fg = QColor(0xf6, 0xf7, 0xfb);
	c.sub = QColor(0x8a, 0x8f, 0x9e);
	c.border = QColor(0x22, 0x24, 0x2e);
	c.dockBg = QColor(0x11, 0x12, 0x18, 240);
	return c;
}

[[nodiscard]] SkinColors ResolveSkinColors(const MusicThemeConfig &th, const QColor &coverAmbient = QColor()) {
	SkinColors c = BaseThemePalette(th.themeId);

	// Optional binding to xogram's Appearance / Telegram theme (exact same pattern as Notes!)
	if (th.syncWithXogramTheme) {
		const auto &app = Xogram::Appearance::Current();
		QColor xBg, xRail, xFg, xSub, xAccent;
		if (app.palette.enabled) {
			xBg = app.palette.windowBg;
			xRail = app.palette.folderRailBg;
			xFg = app.palette.primaryText;
			xSub = app.palette.secondaryText;
			xAccent = app.palette.accent;
		} else {
			xBg = st::windowBg->c;
			xFg = st::windowFg->c;
			xSub = st::windowSubTextFg->c;
			xAccent = st::windowActiveTextFg->c;
			xRail = MixColor(xBg, xFg, (ColorLum(xBg) > 0.45) ? 0.04 : 0.06);
		}
		xBg.setAlpha(255);
		xRail.setAlpha(255);
		c.isLight = (ColorLum(xBg) > 0.45);
		c.bg = xBg;
		c.rail = xRail;
		c.fg = EnsureReadable(xFg, c.bg, c.isLight);
		c.sub = MixColor(c.fg, c.bg, 0.44);
		c.card = MixColor(c.bg, c.fg, c.isLight ? 0.04 : 0.065);
		c.surfaceHover = MixColor(c.bg, c.fg, c.isLight ? 0.08 : 0.11);
		c.border = MixColor(c.bg, c.fg, 0.14);
		c.accent = xAccent.isValid() ? xAccent : c.accent;
		c.accent2 = c.accent.lighter(128);
		c.dockBg = MixColor(c.bg, c.fg, c.isLight ? 0.02 : 0.055);
		c.dockBg.setAlpha(236);
	}

	if (th.useCustomAccent && th.customAccent.isValid()) {
		c.accent = th.customAccent;
		int h = 0, s = 0, l = 0;
		c.accent.getHsl(&h, &s, &l);
		c.accent2 = QColor::fromHsl((h + 44) % 360, std::min(255, s + 20), std::clamp(l + 15, 70, 210));
	} else if (th.dynamicCoverColor && coverAmbient.isValid()) {
		if (c.themeId == u"obsidian_dot"_q) {
			c.accent2 = coverAmbient;
		} else {
			c.accent = MixColor(c.accent, coverAmbient, 0.42);
			c.accent2 = MixColor(c.accent2, coverAmbient.lighter(125), 0.55);
		}
	}

	c.radius = std::clamp(th.cornerRadius, 4, 24);
	c.glowPct = std::clamp(th.glowIntensity, 0, 100);
	c.blurPct = std::clamp(th.blurIntensity, 0, 100);
	c.heroEffect = th.heroEffect;
	c.ambientParticles = th.ambientParticles;
	c.beatPulse = th.beatPulse;
	c.hoverShimmer = th.hoverShimmer;
	c.dynamicCoverColor = th.dynamicCoverColor;
	c.dockStyle = th.dockStyle;
	c.rowDensity = th.rowDensity;
	c.fontFamily = th.fontFamily;
	c.fontScalePct = std::clamp(th.fontScalePct, 85, 120);
	c.animSpeed = th.animSpeed;
	c.topBarVizOpacity = std::clamp(th.topBarVizOpacity, 20, 100);
	return c;
}

[[nodiscard]] QString EffectiveHeroEffect(const SkinColors &c) {
	if (!c.heroEffect.isEmpty() && c.heroEffect != u"auto"_q) return c.heroEffect;
	if (c.themeId == u"vinyl_studio"_q || c.themeId == u"midnight_velvet"_q) return u"vinyl"_q;
	if (c.themeId == u"liquid_glass"_q || c.themeId == u"aurora_mist"_q
		|| c.themeId == u"nordic_frost"_q || c.themeId == u"solaris_sunset"_q) return u"aurora"_q;
	if (c.themeId == u"cyber_synth"_q) return u"cyber_bars"_q;
	if (c.themeId == u"monolith_pro"_q) return u"vu_master"_q;
	if (c.themeId == u"paper_minimal"_q) return u"circular"_q;
	return u"dot_matrix"_q;
}

[[nodiscard]] QColor ExtractDominantColor(const QImage &img, const QColor &fallback) {
	if (img.isNull()) return fallback;
	const QImage small = img.scaled(24, 24, Qt::IgnoreAspectRatio, Qt::FastTransformation).convertToFormat(QImage::Format_RGB32);
	double bestScore = -1.0;
	QColor best = fallback;
	for (int y = 0; y < small.height(); ++y) {
		const auto *line = reinterpret_cast<const QRgb*>(small.constScanLine(y));
		for (int x = 0; x < small.width(); ++x) {
			const QColor c(line[x]);
			int h = 0, s = 0, l = 0;
			c.getHsl(&h, &s, &l);
			if (l < 38 || l > 218) continue;
			const double score = double(s) * (1.0 - std::abs(l - 128) / 140.0);
			if (score > bestScore) {
				bestScore = score;
				best = c;
			}
		}
	}
	return best;
}

// Fast real separable 2-pass Gaussian-like blur on downscaled cover art (<0.3ms ONCE per track -> 0% frame lag!)
[[nodiscard]] QImage FastBlurImage(const QImage &src, int radius = 7, int passes = 2) {
	if (src.isNull()) return {};
	QImage img = src.scaled(96, 96, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation)
		.convertToFormat(QImage::Format_ARGB32);
	const int w = img.width();
	const int h = img.height();
	if (w < 2 || h < 2) return img;
	QImage tmp(w, h, QImage::Format_ARGB32);
	const int win = radius * 2 + 1;

	for (int pass = 0; pass < passes; ++pass) {
		// Horizontal pass
		for (int y = 0; y < h; ++y) {
			const auto *in = reinterpret_cast<const QRgb*>(img.constScanLine(y));
			auto *out = reinterpret_cast<QRgb*>(tmp.scanLine(y));
			int sr = 0, sg = 0, sb = 0, sa = 0;
			for (int k = -radius; k <= radius; ++k) {
				const QRgb p = in[std::clamp(k, 0, w - 1)];
				sr += qRed(p); sg += qGreen(p); sb += qBlue(p); sa += qAlpha(p);
			}
			for (int x = 0; x < w; ++x) {
				out[x] = qRgba(sr / win, sg / win, sb / win, sa / win);
				const QRgb pOut = in[std::clamp(x - radius, 0, w - 1)];
				const QRgb pIn = in[std::clamp(x + radius + 1, 0, w - 1)];
				sr += qRed(pIn) - qRed(pOut);
				sg += qGreen(pIn) - qGreen(pOut);
				sb += qBlue(pIn) - qBlue(pOut);
				sa += qAlpha(pIn) - qAlpha(pOut);
			}
		}
		// Vertical pass
		for (int x = 0; x < w; ++x) {
			int sr = 0, sg = 0, sb = 0, sa = 0;
			for (int k = -radius; k <= radius; ++k) {
				const QRgb p = reinterpret_cast<const QRgb*>(tmp.constScanLine(std::clamp(k, 0, h - 1)))[x];
				sr += qRed(p); sg += qGreen(p); sb += qBlue(p); sa += qAlpha(p);
			}
			for (int y = 0; y < h; ++y) {
				reinterpret_cast<QRgb*>(img.scanLine(y))[x] = qRgba(sr / win, sg / win, sb / win, sa / win);
				const QRgb pOut = reinterpret_cast<const QRgb*>(tmp.constScanLine(std::clamp(y - radius, 0, h - 1)))[x];
				const QRgb pIn = reinterpret_cast<const QRgb*>(tmp.constScanLine(std::clamp(y + radius + 1, 0, h - 1)))[x];
				sr += qRed(pIn) - qRed(pOut);
				sg += qGreen(pIn) - qGreen(pOut);
				sb += qBlue(pIn) - qBlue(pOut);
				sa += qAlpha(pIn) - qAlpha(pOut);
			}
		}
	}
	return img;
}

[[nodiscard]] QPixmap MakeRoundedCoverPixmap(const QImage &img, int sz, int radius) {
	if (img.isNull()) return {};
	QImage dst(sz, sz, QImage::Format_ARGB32_Premultiplied);
	dst.fill(Qt::transparent);
	QPainter p(&dst);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);
	QPainterPath clip;
	clip.addRoundedRect(QRectF(0, 0, sz, sz), radius, radius);
	p.setClipPath(clip);
	const QImage scaled = img.scaled(sz, sz, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
	const int ox = (scaled.width() - sz) / 2;
	const int oy = (scaled.height() - sz) / 2;
	p.drawImage(QRect(0, 0, sz, sz), scaled, QRect(ox, oy, sz, sz));
	return QPixmap::fromImage(dst);
}

// ============================================================================
// Crisp Antialiased Vector Glyphs (zero ugly system emojis!)
// ============================================================================
enum class Glyph {
	Logo, Home, Search, Artist, Library, Theme, Eq, Settings, Gear,
	Play, Pause, Prev, Next, Lyrics, Dislike, Radio, Download, Pin, Tune, Close,
	Heart, HeartFilled, Volume, VolumeMute, ForwardSaved,
};

void DrawGlyph(QPainter &p, Glyph g, const QRectF &box, const QColor &col, double stroke = 1.75) {
	p.save();
	p.setRenderHint(QPainter::Antialiasing, true);
	const double cx = box.center().x();
	const double cy = box.center().y();
	const double s = std::min(box.width(), box.height()) * 0.42;

	QPen pen(col, stroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
	p.setPen(pen);
	p.setBrush(Qt::NoBrush);

	switch (g) {
	case Glyph::Logo: {
		p.setPen(Qt::NoPen);
		p.setBrush(col);
		p.drawEllipse(QPointF(cx, cy), s * 1.05, s * 1.05);
		p.setPen(QPen(QColor(0x06, 0x06, 0x08), 1.9, Qt::SolidLine, Qt::RoundCap));
		QPainterPath w1, w2;
		w1.moveTo(cx - s * 0.58, cy - s * 0.22);
		w1.cubicTo(cx - s * 0.2, cy - s * 0.55, cx + s * 0.2, cy + s * 0.08, cx + s * 0.58, cy - s * 0.22);
		w2.moveTo(cx - s * 0.52, cy + s * 0.24);
		w2.cubicTo(cx - s * 0.16, cy - s * 0.08, cx + s * 0.18, cy + s * 0.52, cx + s * 0.54, cy + s * 0.2);
		p.drawPath(w1);
		p.drawPath(w2);
		break;
	}
	case Glyph::Home: {
		QPainterPath path;
		path.moveTo(cx - s, cy - s * 0.1);
		path.lineTo(cx, cy - s * 0.95);
		path.lineTo(cx + s, cy - s * 0.1);
		path.lineTo(cx + s * 0.78, cy - s * 0.1);
		path.lineTo(cx + s * 0.78, cy + s * 0.85);
		path.lineTo(cx - s * 0.78, cy + s * 0.85);
		path.lineTo(cx - s * 0.78, cy - s * 0.1);
		path.closeSubpath();
		p.drawPath(path);
		break;
	}
	case Glyph::Search: {
		p.drawEllipse(QPointF(cx - s * 0.18, cy - s * 0.18), s * 0.68, s * 0.68);
		p.drawLine(QPointF(cx + s * 0.32, cy + s * 0.32), QPointF(cx + s * 0.92, cy + s * 0.92));
		break;
	}
	case Glyph::Artist: {
		p.drawEllipse(QPointF(cx, cy - s * 0.42), s * 0.42, s * 0.42);
		QPainterPath arc;
		arc.moveTo(cx - s * 0.82, cy + s * 0.85);
		arc.quadTo(cx, cy + s * 0.1, cx + s * 0.82, cy + s * 0.85);
		p.drawPath(arc);
		break;
	}
	case Glyph::Library: {
		QPainterPath folder;
		folder.moveTo(cx - s * 0.92, cy - s * 0.58);
		folder.lineTo(cx - s * 0.25, cy - s * 0.58);
		folder.lineTo(cx - s * 0.05, cy - s * 0.34);
		folder.lineTo(cx + s * 0.92, cy - s * 0.34);
		folder.lineTo(cx + s * 0.92, cy + s * 0.76);
		folder.lineTo(cx - s * 0.92, cy + s * 0.76);
		folder.closeSubpath();
		p.drawPath(folder);
		break;
	}
	case Glyph::Theme: {
		// Crisp 4-point sparkle + micro-star (Themes & FX)
		QPainterPath sp;
		const double rx = s * 0.88;
		const double ry = s * 0.88;
		const double ox = cx - s * 0.12;
		const double oy = cy + s * 0.06;
		sp.moveTo(ox, oy - ry);
		sp.quadTo(ox, oy, ox + rx, oy);
		sp.quadTo(ox, oy, ox, oy + ry);
		sp.quadTo(ox, oy, ox - rx, oy);
		sp.quadTo(ox, oy, ox, oy - ry);
		sp.closeSubpath();
		p.drawPath(sp);
		p.setBrush(col);
		p.setPen(Qt::NoPen);
		p.drawEllipse(QPointF(cx + s * 0.68, cy - s * 0.66), 2.2, 2.2);
		break;
	}
	case Glyph::Eq: {
		const double xs[3] = { cx - s * 0.65, cx, cx + s * 0.65 };
		const double ys[3] = { cy - s * 0.2, cy + s * 0.3, cy - s * 0.35 };
		for (int i = 0; i < 3; ++i) {
			p.drawLine(QPointF(xs[i], cy - s * 0.85), QPointF(xs[i], cy + s * 0.85));
			p.setBrush(col);
			p.drawEllipse(QPointF(xs[i], ys[i]), 2.4, 2.4);
			p.setBrush(Qt::NoBrush);
		}
		break;
	}
	case Glyph::Settings: {
		p.drawEllipse(QPointF(cx, cy), s * 0.36, s * 0.36);
		p.drawEllipse(QPointF(cx, cy), s * 0.82, s * 0.82);
		break;
	}
	case Glyph::Gear: {
		// Crisp 8-tooth geometric gear icon for Music Settings & Cache
		p.drawEllipse(QPointF(cx, cy), s * 0.30, s * 0.30);
		p.drawEllipse(QPointF(cx, cy), s * 0.62, s * 0.62);
		for (int i = 0; i < 8; ++i) {
			const double a = i * (3.14159265358979323846 / 4.0);
			const double c = std::cos(a);
			const double sn = std::sin(a);
			p.drawLine(
				QPointF(cx + c * s * 0.64, cy + sn * s * 0.64),
				QPointF(cx + c * s * 0.90, cy + sn * s * 0.90));
		}
		break;
	}
	case Glyph::Play: {
		QPainterPath tri;
		tri.moveTo(cx - s * 0.42, cy - s * 0.72);
		tri.lineTo(cx + s * 0.78, cy);
		tri.lineTo(cx - s * 0.42, cy + s * 0.72);
		tri.closeSubpath();
		p.setPen(Qt::NoPen);
		p.setBrush(col);
		p.drawPath(tri);
		break;
	}
	case Glyph::Pause: {
		p.setPen(Qt::NoPen);
		p.setBrush(col);
		p.drawRoundedRect(QRectF(cx - s * 0.56, cy - s * 0.66, s * 0.36, s * 1.32), 1.5, 1.5);
		p.drawRoundedRect(QRectF(cx + s * 0.20, cy - s * 0.66, s * 0.36, s * 1.32), 1.5, 1.5);
		break;
	}
	case Glyph::Prev: {
		p.setPen(Qt::NoPen);
		p.setBrush(col);
		p.drawRoundedRect(QRectF(cx - s * 0.72, cy - s * 0.6, 2.0, s * 1.2), 1.0, 1.0);
		QPainterPath tri;
		tri.moveTo(cx + s * 0.68, cy - s * 0.62);
		tri.lineTo(cx - s * 0.42, cy);
		tri.lineTo(cx + s * 0.68, cy + s * 0.62);
		tri.closeSubpath();
		p.drawPath(tri);
		break;
	}
	case Glyph::Next: {
		p.setPen(Qt::NoPen);
		p.setBrush(col);
		p.drawRoundedRect(QRectF(cx + s * 0.52, cy - s * 0.6, 2.0, s * 1.2), 1.0, 1.0);
		QPainterPath tri;
		tri.moveTo(cx - s * 0.68, cy - s * 0.62);
		tri.lineTo(cx + s * 0.42, cy);
		tri.lineTo(cx - s * 0.68, cy + s * 0.62);
		tri.closeSubpath();
		p.drawPath(tri);
		break;
	}
	case Glyph::Lyrics: {
		p.drawLine(QPointF(cx - s * 0.75, cy - s * 0.52), QPointF(cx + s * 0.75, cy - s * 0.52));
		p.drawLine(QPointF(cx - s * 0.75, cy), QPointF(cx + s * 0.52, cy));
		p.drawLine(QPointF(cx - s * 0.75, cy + s * 0.52), QPointF(cx + s * 0.28, cy + s * 0.52));
		break;
	}
	case Glyph::Dislike: {
		p.drawEllipse(QPointF(cx, cy), s * 0.78, s * 0.78);
		p.drawLine(QPointF(cx - s * 0.52, cy - s * 0.52), QPointF(cx + s * 0.52, cy + s * 0.52));
		break;
	}
	case Glyph::Radio: {
		p.drawEllipse(QPointF(cx, cy), s * 0.22, s * 0.22);
		p.drawArc(QRectF(cx - s * 0.62, cy - s * 0.62, s * 1.24, s * 1.24), 40 * 16, 100 * 16);
		p.drawArc(QRectF(cx - s * 0.62, cy - s * 0.62, s * 1.24, s * 1.24), 220 * 16, 100 * 16);
		p.drawArc(QRectF(cx - s * 0.98, cy - s * 0.98, s * 1.96, s * 1.96), 45 * 16, 90 * 16);
		p.drawArc(QRectF(cx - s * 0.98, cy - s * 0.98, s * 1.96, s * 1.96), 225 * 16, 90 * 16);
		break;
	}
	case Glyph::Download: {
		p.drawLine(QPointF(cx, cy - s * 0.78), QPointF(cx, cy + s * 0.38));
		p.drawLine(QPointF(cx - s * 0.48, cy - s * 0.05), QPointF(cx, cy + s * 0.42));
		p.drawLine(QPointF(cx + s * 0.48, cy - s * 0.05), QPointF(cx, cy + s * 0.42));
		p.drawLine(QPointF(cx - s * 0.72, cy + s * 0.82), QPointF(cx + s * 0.72, cy + s * 0.82));
		break;
	}
	case Glyph::Pin: {
		QPainterPath star;
		for (int i = 0; i < 10; ++i) {
			const double rad = (i % 2 == 0) ? s * 0.88 : s * 0.38;
			const double a = -kPi * 0.5 + i * kPi / 5.0;
			const QPointF pt(cx + std::cos(a) * rad, cy + std::sin(a) * rad);
			if (i == 0) star.moveTo(pt); else star.lineTo(pt);
		}
		star.closeSubpath();
		p.drawPath(star);
		break;
	}
	case Glyph::Tune: {
		p.drawLine(QPointF(cx - s * 0.78, cy - s * 0.42), QPointF(cx + s * 0.78, cy - s * 0.42));
		p.drawLine(QPointF(cx - s * 0.78, cy + s * 0.42), QPointF(cx + s * 0.78, cy + s * 0.42));
		p.setBrush(col);
		p.drawEllipse(QPointF(cx - s * 0.28, cy - s * 0.42), 2.5, 2.5);
		p.drawEllipse(QPointF(cx + s * 0.28, cy + s * 0.42), 2.5, 2.5);
		break;
	}
	case Glyph::Close: {
		p.drawLine(QPointF(cx - s * 0.62, cy - s * 0.62), QPointF(cx + s * 0.62, cy + s * 0.62));
		p.drawLine(QPointF(cx + s * 0.62, cy - s * 0.62), QPointF(cx - s * 0.62, cy + s * 0.62));
		break;
	}
	case Glyph::Heart:
	case Glyph::HeartFilled: {
		QPainterPath hp;
		hp.moveTo(cx, cy + s * 0.78);
		hp.cubicTo(cx - s * 1.12, cy + s * 0.15, cx - s * 0.96, cy - s * 0.88, cx, cy - s * 0.24);
		hp.cubicTo(cx + s * 0.96, cy - s * 0.88, cx + s * 1.12, cy + s * 0.15, cx, cy + s * 0.78);
		hp.closeSubpath();
		if (g == Glyph::HeartFilled) {
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0xf4, 0x3f, 0x5e));
		}
		p.drawPath(hp);
		break;
	}
	case Glyph::Volume:
	case Glyph::VolumeMute: {
		QPainterPath spk;
		spk.moveTo(cx - s * 0.82, cy - s * 0.28);
		spk.lineTo(cx - s * 0.36, cy - s * 0.28);
		spk.lineTo(cx + s * 0.12, cy - s * 0.72);
		spk.lineTo(cx + s * 0.12, cy + s * 0.72);
		spk.lineTo(cx - s * 0.36, cy + s * 0.28);
		spk.lineTo(cx - s * 0.82, cy + s * 0.28);
		spk.closeSubpath();
		p.drawPath(spk);
		if (g == Glyph::Volume) {
			p.drawArc(QRectF(cx - s * 0.12, cy - s * 0.42, s * 0.68, s * 0.84), -48 * 16, 96 * 16);
			p.drawArc(QRectF(cx - s * 0.02, cy - s * 0.70, s * 0.96, s * 1.40), -44 * 16, 88 * 16);
		} else {
			p.drawLine(QPointF(cx + s * 0.36, cy - s * 0.32), QPointF(cx + s * 0.88, cy + s * 0.32));
			p.drawLine(QPointF(cx + s * 0.88, cy - s * 0.32), QPointF(cx + s * 0.36, cy + s * 0.32));
		}
		break;
	}
	case Glyph::ForwardSaved: {
		// Clean Bookmark / Saved Messages icon
		QPainterPath bm;
		bm.moveTo(cx - s * 0.56, cy - s * 0.82);
		bm.lineTo(cx + s * 0.56, cy - s * 0.82);
		bm.lineTo(cx + s * 0.56, cy + s * 0.84);
		bm.lineTo(cx, cy + s * 0.36);
		bm.lineTo(cx - s * 0.56, cy + s * 0.84);
		bm.closeSubpath();
		p.drawPath(bm);
		break;
	}
	}
	p.restore();
}

// Animated vector icon button (used in Left Rail + Glass Dock + Floating Close!)
class VectorIconButton final : public QPushButton {
public:
	VectorIconButton(Glyph glyph, int sz, bool solidCircle, QWidget *parent = nullptr, bool glassRing = false)
	: QPushButton(parent)
	, _glyph(glyph)
	, _solidCircle(solidCircle)
	, _glassRing(glassRing) {
		setFixedSize(sz, sz);
		setCursor(Qt::PointingHandCursor);
		setFlat(true);
		setStyleSheet(u"QPushButton { background: transparent; border: none; }"_q);
	}

	void setGlyph(Glyph g) {
		if (_glyph != g) { _glyph = g; update(); }
	}

	void setSkin(const SkinColors &c) {
		_skin = c;
		update();
	}

	void setBassPulse(float pulse) {
		if (_solidCircle && std::abs(pulse - _bassPulse) > 0.01f) {
			_bassPulse = pulse;
			update();
		}
	}

	void stepAnimation() {
		const float target = _hovered ? 1.0f : 0.0f;
		const float next = _hoverT + (target - _hoverT) * 0.28f;
		if (std::abs(next - _hoverT) > 0.005f) {
			_hoverT = next;
			update();
		} else if (_hoverT != target) {
			_hoverT = target;
			update();
		}
	}

protected:
	void enterEvent(QEnterEvent *) override { _hovered = true; update(); }
	void leaveEvent(QEvent *) override { _hovered = false; update(); }

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const QRectF r = QRectF(rect()).adjusted(1, 1, -1, -1);
		const QColor fgBase = _skin.fg.isValid() ? _skin.fg : Qt::white;
		const QColor accBase = _skin.accent.isValid() ? _skin.accent : Qt::white;
		const bool light = _skin.isLight;

		if (_solidCircle) {
			const double scale = 1.0 + _hoverT * 0.05 + (_skin.beatPulse ? _bassPulse * 0.045 : 0.0);
			const QRectF cr(
				r.center().x() - r.width() * 0.46 * scale,
				r.center().y() - r.height() * 0.46 * scale,
				r.width() * 0.92 * scale,
				r.height() * 0.92 * scale);
			if (_skin.beatPulse && _bassPulse > 0.04f && _skin.glowPct > 0) {
				QColor halo = (_skin.themeId == u"obsidian_dot"_q) ? _skin.accent2 : accBase;
				if (!halo.isValid()) halo = QColor(0x63, 0x66, 0xf1);
				halo.setAlpha(int(std::clamp(_bassPulse * 115.0f * (_skin.glowPct / 100.0f), 0.0f, 130.0f)));
				p.setPen(Qt::NoPen);
				p.setBrush(halo);
				p.drawEllipse(cr.adjusted(-2.5, -2.5, 2.5, 2.5));
			}
			const QColor circleCol = (light || _skin.themeId == u"cyber_synth"_q || _skin.themeId == u"vinyl_studio"_q)
				? accBase
				: fgBase;
			const QColor glyphCol = (ColorLum(circleCol) > 0.55) ? QColor(0x07, 0x07, 0x09) : Qt::white;
			p.setPen(Qt::NoPen);
			p.setBrush(circleCol);
			p.drawEllipse(cr);
			DrawGlyph(p, _glyph, cr.adjusted(5, 5, -5, -5), glyphCol, 2.0);
			return;
		}

		if (_glassRing) {
			QColor ringBg = fgBase; ringBg.setAlpha(int((light ? 16 : 22) + _hoverT * 24));
			QColor ringBorder = fgBase; ringBorder.setAlpha(int((light ? 42 : 36) + _hoverT * 46));
			p.setBrush(ringBg);
			p.setPen(QPen(ringBorder, 1.0));
			p.drawEllipse(r);
			QColor gc = fgBase; gc.setAlpha(int(210 + _hoverT * 45));
			DrawGlyph(p, _glyph, r.adjusted(7, 7, -7, -7), gc, 1.8);
			return;
		}

		const bool active = isChecked();
		const int bgAlpha = active ? (light ? 24 : 32) : int(_hoverT * (light ? 18 : 24));
		if (bgAlpha > 0) {
			QColor bg = active ? accBase : fgBase;
			bg.setAlpha(bgAlpha);
			p.setPen(Qt::NoPen);
			p.setBrush(bg);
			p.drawRoundedRect(r, std::min(12, _skin.radius), std::min(12, _skin.radius));
		}
		if (active) {
			p.setPen(Qt::NoPen);
			p.setBrush(accBase);
			p.drawRoundedRect(QRectF(1.0, r.center().y() - 9.0, 2.8, 18.0), 1.4, 1.4);
		}
		QColor iconCol = active ? accBase : fgBase;
		if (!active) iconCol.setAlpha(int((light ? 165 : 145) + _hoverT * 90));
		DrawGlyph(p, _glyph, r.adjusted(6, 6, -6, -6), iconCol, active ? 1.95 : 1.7);
	}

private:
	Glyph _glyph;
	SkinColors _skin;
	bool _solidCircle = false;
	bool _glassRing = false;
	bool _hovered = false;
	float _hoverT = 0.0f;
	float _bassPulse = 0.0f;
};

[[nodiscard]] QString FormatSec(int sec) {
	sec = std::max(0, sec);
	return u"%1:%2"_q.arg(sec / 60).arg(sec % 60, 2, 10, QChar('0'));
}

[[nodiscard]] QString SanitizeFileName(QString s) {
	s.replace(QRegularExpression(u"[\\\\/:*?\"<>|]+"_q), u" "_q);
	return s.simplified().left(90);
}

[[nodiscard]] QString HubStyleSheet(const SkinColors &c) {
	const QString rgbBase = c.isLight ? u"0,0,0"_q : u"255,255,255"_q;
	const QColor accBg = (c.themeId == u"obsidian_dot"_q && !c.isLight) ? QColor(0xff, 0xff, 0xff) : c.accent;
	const QString accFg = (ColorLum(accBg) > 0.55) ? u"#070709"_q : u"#ffffff"_q;
	const QString menuBg = c.isLight ? u"#ffffff"_q : MixColor(c.bg, c.fg, 0.07).name();
	const int rCard = (c.themeId == u"cyber_synth"_q) ? std::min(c.radius, 8) : c.radius;
	const int rBtn = std::max(6, rCard - 3);
	const QString cardBg = (c.themeId == u"liquid_glass"_q || c.themeId == u"nordic_frost"_q)
		? u"rgba(255,255,255,0.068)"_q
		: (c.isLight ? u"rgba(255,255,255,0.82)"_q : u"rgba(%1,0.048)"_q.arg(rgbBase));
	const QString cardBorder = (c.themeId == u"cyber_synth"_q)
		? u"rgba(%1,%2,%3,0.34)"_q.arg(c.accent.red()).arg(c.accent.green()).arg(c.accent.blue())
		: (c.themeId == u"monolith_pro"_q
			? u"rgba(255,255,255,0.13)"_q
			: (c.isLight ? u"rgba(0,0,0,0.09)"_q : u"rgba(255,255,255,0.09)"_q));
	const QString railBg = (c.themeId == u"liquid_glass"_q || c.themeId == u"aurora_mist"_q || c.themeId == u"nordic_frost"_q)
		? u"rgba(%1,%2,%3,0.68)"_q.arg(c.rail.red()).arg(c.rail.green()).arg(c.rail.blue())
		: c.rail.name();
	const double fScale = std::clamp(c.fontScalePct, 85, 120) / 100.0;
	const int basePx = std::max(10, int(std::lround(12.0 * fScale)));
	const int titlePx = std::max(13, int(std::lround(17.0 * fScale)));
	const int mutedPx = std::max(9, int(std::lround(11.0 * fScale)));
	const QString fontDecl = c.fontFamily.trimmed().isEmpty()
		? QString()
		: u"font-family: \"%1\"; "_q.arg(QString(c.fontFamily).replace(u"\""_q, QString()));

	QString css = QString::fromLatin1(R"(
		QWidget { background: transparent; color: $FG$; $FONT$font-size: $BASEPX$px; }
		QFrame#LeftRail { background: $RAIL$; border-right: 1px solid rgba($RGB$,0.08); border-top-left-radius: $ROUTER$px; border-bottom-left-radius: $ROUTER$px; }
		QFrame#TopNavRail { background: $RAIL$; border-bottom: 1px solid rgba($RGB$,0.08); border-top-left-radius: $ROUTER$px; border-top-right-radius: $ROUTER$px; }
		QFrame#RightRail { background: $RAIL$; border-left: 1px solid rgba($RGB$,0.08); border-top-right-radius: $ROUTER$px; border-bottom-right-radius: $ROUTER$px; }
		QFrame#Card { background: $CARD_BG$; border: 1px solid $CARD_BORDER$; border-radius: $RCARD$px; }
		QLabel#Section { color: $SUB$; font-size: 10px; font-weight: 700; letter-spacing: 1.1px; }
		QLabel#SectionTitle { color: $FG$; font-size: $TITLEPX$px; font-weight: 800; letter-spacing: -0.2px; }
		QLabel#Muted { color: $SUB$; font-size: $MUTEDPX$px; }
		QPushButton { background: rgba($RGB$,0.07); border: 1px solid rgba($RGB$,0.12); border-radius: $RBTN$px; padding: 6px 13px; color: $FG$; font-weight: 600; }
		QPushButton:hover { background: rgba($RGB$,0.14); border-color: rgba($RGB$,0.26); }
		QPushButton#WaveChip { padding: 4px 13px; min-height: 20px; max-height: 28px; border-radius: 13px; font-size: $MUTEDPX$px; background: rgba($RGB$,0.06); border: 1px solid rgba($RGB$,0.10); color: $SUB$; }
		QPushButton#WaveChip:hover { color: $FG$; background: rgba($RGB$,0.12); }
		QPushButton#WaveChip:checked { background: $ACC_BG$; border-color: $ACC_BG$; color: $ACC_FG$; font-weight: 700; }
		QPushButton#PlatformChip { padding: 3px 10px; min-height: 18px; max-height: 24px; border-radius: 11px; font-size: 10.5px; background: rgba($RGB$,0.05); border: 1px solid rgba($RGB$,0.10); color: $SUB$; font-weight: 600; }
		QPushButton#PlatformChip:hover { color: $FG$; background: rgba($RGB$,0.12); }
		QPushButton#PlatformChip:checked { background: $ACC_BG$; border-color: $ACC_BG$; color: $ACC_FG$; font-weight: 700; }
		QPushButton#AccentBtn { background: $ACC_BG$; border: none; color: $ACC_FG$; border-radius: $RCARD$px; font-weight: 700; padding: 7px 16px; }
		QPushButton#AccentBtn:hover { background: $ACC_HOV$; }
		QPushButton#GlassPill { background: rgba($RGB$,0.08); border: 1px solid rgba($RGB$,0.14); min-height: 20px; max-height: 28px; border-radius: 13px; color: $FG$; font-weight: 600; padding: 4px 13px; font-size: $MUTEDPX$px; }
		QPushButton#GlassPill:hover { background: rgba($RGB$,0.16); border-color: rgba($RGB$,0.26); }
		QLineEdit, QComboBox, QFontComboBox { background: rgba($RGB$,0.06); border: 1px solid rgba($RGB$,0.12); border-radius: $RBTN$px; padding: 6px 10px; color: $FG$; }
		QLineEdit:focus, QComboBox:focus, QFontComboBox:focus { border-color: $ACC_BG$; }
		QLineEdit#SearchBar { background: rgba($RGB$,0.075); border: 1px solid rgba($RGB$,0.13); border-radius: 17px; padding: 6px 18px; font-size: 13px; color: $FG$; selection-background-color: $ACC_BG$; selection-color: $ACC_FG$; }
		QLineEdit#SearchBar:focus { border-color: $ACC_BG$; background: rgba($RGB$,0.11); }
		QListWidget { background: transparent; border: none; outline: none; }
		QListWidget::item { border-radius: $RBTN$px; }
		QComboBox QAbstractItemView, QFontComboBox QAbstractItemView { background: $MENU_BG$; border: 1px solid rgba($RGB$,0.14); selection-background-color: rgba($RGB$,0.16); color: $FG$; }
		QCheckBox { spacing: 8px; font-weight: 600; color: $FG$; }
		QCheckBox::indicator { width: 16px; height: 16px; border-radius: 5px; border: 1.5px solid rgba($RGB$,0.34); background: rgba($RGB$,0.06); }
		QCheckBox::indicator:hover { border-color: $ACC_BG$; }
		QCheckBox::indicator:checked { background: $ACC_BG$; border-color: $ACC_BG$; }
		QSlider::groove:horizontal { height: 4px; background: rgba($RGB$,0.16); border-radius: 2px; }
		QSlider::sub-page:horizontal { background: $ACC_BG$; border-radius: 2px; }
		QSlider::handle:horizontal { width: 13px; height: 13px; margin: -5px 0; border-radius: 6px; background: $ACC_BG$; }
		QSlider::groove:vertical { width: 4px; background: rgba($RGB$,0.16); border-radius: 2px; }
		QSlider::handle:vertical { width: 13px; height: 13px; margin: 0 -5px; border-radius: 6px; background: $ACC_BG$; }
		QScrollArea { border: none; background: transparent; }
		QScrollBar:vertical { width: 5px; background: transparent; margin: 4px 1px; }
		QScrollBar::handle:vertical { background: rgba($RGB$,0.18); border-radius: 2px; min-height: 28px; }
		QScrollBar::handle:vertical:hover { background: rgba($RGB$,0.38); }
		QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
		QScrollBar:horizontal { height: 4px; background: transparent; margin: 1px 4px; }
		QScrollBar::handle:horizontal { background: rgba($RGB$,0.18); border-radius: 2px; min-width: 28px; }
		QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
		QMenu { background: $MENU_BG$; border: 1px solid rgba($RGB$,0.14); border-radius: 12px; padding: 6px; color: $FG$; }
		QMenu::item { padding: 7px 14px; border-radius: 7px; }
		QMenu::item:selected { background: rgba($RGB$,0.14); color: $FG$; }
		QMenu::separator { height: 1px; background: rgba($RGB$,0.09); margin: 4px 8px; }
	)");
	css.replace(u"$FG$"_q, c.fg.name());
	css.replace(u"$FONT$"_q, fontDecl);
	css.replace(u"$BASEPX$"_q, QString::number(basePx));
	css.replace(u"$TITLEPX$"_q, QString::number(titlePx));
	css.replace(u"$MUTEDPX$"_q, QString::number(mutedPx));
	css.replace(u"$RAIL$"_q, railBg);
	css.replace(u"$ROUTER$"_q, QString::number(c.radius));
	css.replace(u"$RGB$"_q, rgbBase);
	css.replace(u"$CARD_BG$"_q, cardBg);
	css.replace(u"$CARD_BORDER$"_q, cardBorder);
	css.replace(u"$RCARD$"_q, QString::number(rCard));
	css.replace(u"$SUB$"_q, c.sub.name());
	css.replace(u"$RBTN$"_q, QString::number(rBtn));
	css.replace(u"$ACC_BG$"_q, accBg.name());
	css.replace(u"$ACC_FG$"_q, accFg);
	css.replace(u"$ACC_HOV$"_q, accBg.lighter(c.isLight ? 112 : 90).name());
	css.replace(u"$MENU_BG$"_q, menuBg);
	return css;
}

enum TrackItemRole : int {
	RoleTitle = Qt::UserRole + 10,
	RoleArtist = Qt::UserRole + 11,
	RoleBadge = Qt::UserRole + 12,
	RoleBadgeColor = Qt::UserRole + 13,
	RoleDuration = Qt::UserRole + 14,
	RoleSubtitleExtra = Qt::UserRole + 15,
	RoleIsPlaying = Qt::UserRole + 16,
	RoleCoverUrl = Qt::UserRole + 17,
	RoleIsLiked = Qt::UserRole + 18,
	RoleOfflineCached = Qt::UserRole + 19,
};

// ============================================================================
// High-FPS Dotify Track Card Delegate (real async 44x44 covers + animated EQ!)
// ============================================================================
class TrackRowDelegate final : public QStyledItemDelegate {
public:
	explicit TrackRowDelegate(const QHash<QString, QPixmap> *covers, QObject *parent = nullptr)
	: QStyledItemDelegate(parent)
	, _covers(covers) {}

	void setSkin(const SkinColors &c) { _skin = c; }
	void setGridCellSize(const QSize &sz) { _cellSize = sz; }
	void setAnimPhase(double phase) { _animPhase = phase; }
	void setOnNeedCover(Fn<void(const QString &)> cb) { _onNeedCover = std::move(cb); }

	static QRect HeartHitRect(const QRect &itemRect) {
		const QRect r = itemRect.adjusted(2, 2, -2, -2);
		return QRect(r.right() - 28, r.top() + (r.height() - 24) / 2, 24, 24);
	}

	QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override {
		if (_cellSize.isValid()) return _cellSize;
		const int h = (_skin.rowDensity == u"compact"_q) ? 46 : (_skin.rowDensity == u"cozy"_q ? 66 : 56);
		return QSize(280, h);
	}

	void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override {
		const QString title = idx.data(RoleTitle).toString();
		if (title.isEmpty()) {
			QStyledItemDelegate::paint(p, opt, idx);
			return;
		}
		const QString artist = idx.data(RoleArtist).toString();
		const QString badge = idx.data(RoleBadge).toString();
		const QColor badgeCol = idx.data(RoleBadgeColor).value<QColor>().isValid()
			? idx.data(RoleBadgeColor).value<QColor>()
			: QColor(0x63, 0x66, 0xf1);
		const QString dur = idx.data(RoleDuration).toString();
		const QString extra = idx.data(RoleSubtitleExtra).toString();
		const QString coverUrl = idx.data(RoleCoverUrl).toString();
		const bool isPlaying = idx.data(RoleIsPlaying).toBool();

		p->save();
		p->setRenderHint(QPainter::Antialiasing, true);
		p->setRenderHint(QPainter::SmoothPixmapTransform, true);

		const QRectF r = QRectF(opt.rect).adjusted(2, 2, -2, -2);
		const bool selected = opt.state & QStyle::State_Selected;
		const bool hovered = opt.state & QStyle::State_MouseOver;
		const double rad = (_skin.themeId == u"cyber_synth"_q)
			? std::min(7.0, double(_skin.radius))
			: std::clamp(double(_skin.radius) - 2.0, 5.0, 16.0);
		const QColor baseTint = _skin.isLight ? QColor(0, 0, 0) : QColor(255, 255, 255);
		const QColor accCol = _skin.accent.isValid() ? _skin.accent : QColor(0x63, 0x66, 0xf1);

		if (selected || isPlaying) {
			QColor bg = (_skin.themeId == u"cyber_synth"_q || _skin.themeId == u"liquid_glass"_q)
				? accCol
				: baseTint;
			bg.setAlpha(selected ? (_skin.isLight ? 24 : 26) : (_skin.isLight ? 18 : 18));
			QColor br = (_skin.themeId == u"cyber_synth"_q) ? accCol : baseTint;
			br.setAlpha(selected ? (_skin.themeId == u"cyber_synth"_q ? 130 : 48) : 34);
			p->setBrush(bg);
			p->setPen(QPen(br, 1.0));
			p->drawRoundedRect(r, rad, rad);
			if (isPlaying) {
				p->setPen(Qt::NoPen);
				p->setBrush(accCol);
				p->drawRoundedRect(QRectF(r.left() + 1.5, r.top() + 10, 2.8, r.height() - 20), 1.4, 1.4);
			}
		} else if (hovered) {
			QColor bg = baseTint;
			bg.setAlpha(_skin.isLight ? 12 : 15);
			p->setBrush(bg);
			if (_skin.themeId == u"liquid_glass"_q || _skin.themeId == u"cyber_synth"_q) {
				QColor br = (_skin.themeId == u"cyber_synth"_q) ? accCol : baseTint;
				br.setAlpha(_skin.themeId == u"cyber_synth"_q ? 75 : 28);
				p->setPen(QPen(br, 0.9));
			} else {
				p->setPen(Qt::NoPen);
			}
			p->drawRoundedRect(r, rad, rad);
			if (_skin.hoverShimmer) {
				const double sx = r.left() + std::fmod(_animPhase * 42.0, r.width() + 90.0) - 45.0;
				QLinearGradient sh(sx - 35, r.top(), sx + 35, r.bottom());
				QColor sc = _skin.isLight ? QColor(255, 255, 255, 85) : QColor(255, 255, 255, 24);
				sh.setColorAt(0.0, Qt::transparent);
				sh.setColorAt(0.5, sc);
				sh.setColorAt(1.0, Qt::transparent);
				p->save();
				QPainterPath cp; cp.addRoundedRect(r, rad, rad);
				p->setClipPath(cp);
				p->fillRect(r, sh);
				p->restore();
			}
		}

		// Left 44x44 rounded album cover (real async cover art or subtle gradient monogram)
		const QRectF artR(r.left() + 7, r.top() + (r.height() - 44) * 0.5, 44, 44);
		QPixmap pix = (_covers && !coverUrl.isEmpty()) ? _covers->value(coverUrl) : QPixmap();
		if (pix.isNull() && _onNeedCover && !coverUrl.isEmpty()) {
			_onNeedCover(coverUrl);
			if (_covers) pix = _covers->value(coverUrl);
		}
		if (!pix.isNull()) {
			p->drawPixmap(artR.toRect(), pix);
		} else {
			QLinearGradient ag(artR.topLeft(), artR.bottomRight());
			ag.setColorAt(0.0, badgeCol.darker(110));
			ag.setColorAt(1.0, _skin.isLight ? QColor(0x2b, 0x2f, 0x3a) : QColor(0x14, 0x15, 0x1c));
			p->setPen(QPen(QColor(255, 255, 255, 18), 0.8));
			p->setBrush(ag);
			p->drawRoundedRect(artR, 9, 9);
			auto icF = opt.font;
			icF.setPixelSize(16);
			icF.setBold(true);
			p->setFont(icF);
			p->setPen(QColor(255, 255, 255, 215));
			p->drawText(artR, Qt::AlignCenter, title.left(1).toUpper());
		}

		// Animated 3-bar equalizer overlay on active playing track cover
		if (isPlaying) {
			p->setPen(Qt::NoPen);
			p->setBrush(QColor(0, 0, 0, 145));
			p->drawRoundedRect(artR, 9, 9);
			p->setBrush(_skin.themeId == u"cyber_synth"_q ? accCol : Qt::white);
			for (int b = 0; b < 3; ++b) {
				const double bh = 6.0 + 11.0 * (0.5 + 0.5 * std::sin(_animPhase * 2.2 + b * 1.9));
				const double bx = artR.center().x() - 7.5 + b * 6.0;
				p->drawRoundedRect(QRectF(bx, artR.bottom() - 12.0 - bh, 3.4, bh), 1.7, 1.7);
			}
		} else if (hovered) {
			p->setPen(Qt::NoPen);
			p->setBrush(QColor(0, 0, 0, 115));
			p->drawRoundedRect(artR, 9, 9);
			DrawGlyph(*p, Glyph::Play, artR.adjusted(10, 10, -10, -10), Qt::white);
		}

		// Heart button on far right + Duration beside it
		const bool isLiked = idx.data(RoleIsLiked).toBool() || IsTrackLiked(artist, title);
		const bool isOffline = idx.data(RoleOfflineCached).toBool();
		const QRectF heartR(r.right() - 26, r.top() + (r.height() - 18) * 0.5, 18, 18);
		if (isLiked) {
			DrawGlyph(*p, Glyph::HeartFilled, heartR, QColor(0xf4, 0x3f, 0x5e));
		} else if (hovered || selected) {
			QColor hc = _skin.sub; hc.setAlpha(185);
			DrawGlyph(*p, Glyph::Heart, heartR, hc, 1.5);
		}
		const double rightReserve = 30.0;
		const double durW = dur.isEmpty() ? 0.0 : 40.0;
		if (!dur.isEmpty()) {
			auto df = opt.font;
			df.setPixelSize(std::max(9, int(std::lround(11.0 * (_skin.fontScalePct / 100.0)))));
			p->setFont(df);
			p->setPen(_skin.sub);
			p->drawText(QRectF(r.right() - rightReserve - durW - 4, r.top(), durW, r.height()),
				Qt::AlignRight | Qt::AlignVCenter, dur);
		}

		// Title + Artist/Badge
		const double textX = artR.right() + 11;
		const double textW = std::max(40.0, r.right() - textX - durW - rightReserve - 8);

		auto tf = opt.font;
		if (!_skin.fontFamily.isEmpty()) tf.setFamily(_skin.fontFamily);
		tf.setPixelSize(std::max(10, int(std::lround(12.8 * (_skin.fontScalePct / 100.0)))));
		tf.setBold(true);
		p->setFont(tf);
		const QColor playingCol = _skin.isLight
			? accCol.darker(115)
			: ((_skin.themeId == u"obsidian_dot"_q) ? QColor(0x6e, 0xe7, 0xb7) : accCol.lighter(128));
		p->setPen(isPlaying ? playingCol : _skin.fg);
		p->drawText(QRectF(textX, r.top() + (r.height() < 50 ? 4 : 7), textW, 20), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(tf).elidedText(title, Qt::ElideRight, int(textW)));

		double subX = textX;
		const double badgeY = r.top() + (r.height() < 50 ? 25 : 30);
		if (!badge.isEmpty()) {
			auto bf = opt.font;
			bf.setPixelSize(8.5);
			bf.setBold(true);
			p->setFont(bf);
			const double bw = QFontMetrics(bf).horizontalAdvance(badge) + 8;
			const QRectF bR(subX, badgeY, bw, 14);
			QColor bBg = badgeCol;
			bBg.setAlpha(_skin.isLight ? 34 : 42);
			p->setBrush(bBg);
			p->setPen(Qt::NoPen);
			p->drawRoundedRect(bR, 4, 4);
			p->setPen(_skin.isLight ? badgeCol.darker(125) : badgeCol.lighter(150));
			p->drawText(bR, Qt::AlignCenter, badge);
			subX += bw + 6;
		}
		if (isOffline) {
			auto of = opt.font;
			of.setPixelSize(8.0);
			of.setBold(true);
			p->setFont(of);
			const QString oLbl = u"OFFLINE"_q;
			const double ow = QFontMetrics(of).horizontalAdvance(oLbl) + 7;
			const QRectF oR(subX, badgeY, ow, 14);
			p->setBrush(QColor(0x22, 0xc5, 0x5e, 38));
			p->setPen(Qt::NoPen);
			p->drawRoundedRect(oR, 4, 4);
			p->setPen(_skin.isLight ? QColor(0x15, 0x80, 0x3d) : QColor(0x4a, 0xde, 0x80));
			p->drawText(oR, Qt::AlignCenter, oLbl);
			subX += ow + 6;
		}

		const QString subText = extra.isEmpty() ? artist : (artist + u" · "_q + extra);
		const double remW = std::max(20.0, (textX + textW) - subX);
		auto sf = opt.font;
		sf.setPixelSize(11);
		p->setFont(sf);
		p->setPen(_skin.sub);
		p->drawText(QRectF(subX, r.top() + 28, remW, 18), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(sf).elidedText(subText, Qt::ElideRight, int(remW)));

		p->restore();
	}

private:
	const QHash<QString, QPixmap> *_covers = nullptr;
	Fn<void(const QString &)> _onNeedCover;
	SkinColors _skin;
	QSize _cellSize;
	double _animPhase = 0.0;
};

void ShowToast(const QString &text) {
	if (const auto w = Core::App().activePrimaryWindow()) {
		if (const auto c = w->sessionController()) c->showToast(text);
	}
}

void SendFileWithCaptionToFriend(const QString &filePath, const QString &caption, const QString &toastOk) {
	const auto window = Core::App().activePrimaryWindow();
	const auto controller = window ? window->sessionController() : nullptr;
	if (!controller || filePath.isEmpty() || !QFileInfo::exists(filePath)) return;
	const auto weak = base::make_weak(controller);
	::Window::ShowChooseRecipientBox(controller, [=](not_null<Data::Thread*> thread) {
		const auto strong = weak.get();
		if (!strong) return false;
		const auto session = &thread->session();
		auto list = Storage::PrepareMediaList(
			QStringList{ filePath },
			st::sendMediaPreviewSize,
			session->premium());
		if (list.error != Ui::PreparedList::Error::None || list.files.empty()) {
			strong->showToast(u"Could not prepare file."_q);
			return true;
		}
		if (!caption.isEmpty()) list.files.front().caption = TextWithTags{ caption };
		session->api().sendFiles(
			std::move(list),
			SendMediaType::File,
			nullptr,
			Api::SendAction(thread, Api::SendOptions()));
		strong->showToast(toastOk);
		return true;
	});
}

struct SavedAudioMeta {
	QString title;
	QString artist;
	QString coverUrl;
	QString coverPath;
	QImage coverImage;
	int durationSec = 0;
};

[[nodiscard]] QImage NormalizeAudioCover(const QImage &src) {
	if (src.isNull() || src.width() < 8 || src.height() < 8) {
		return QImage();
	}
	QImage img = src.convertToFormat(QImage::Format_RGB32);
	// Center-crop wide thumbnails (e.g. YouTube 16:9) into a clean square cover.
	if (img.width() != img.height()) {
		const int side = std::min(img.width(), img.height());
		img = img.copy((img.width() - side) / 2, (img.height() - side) / 2, side, side);
	}
	if (img.width() > 320 || img.height() > 320) {
		img = img.scaled(320, 320, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	}
	return img;
}

[[nodiscard]] QStringList BuildHdCoverCandidateUrls(QString url, bool maxHd) {
	url = url.trimmed();
	if (url.isEmpty()) return {};
	QStringList out;
	auto pushUnique = [&](const QString &u) {
		if (!u.isEmpty() && !out.contains(u)) out.push_back(u);
	};
	if (url.contains(u"sndcdn.com"_q, Qt::CaseInsensitive)) {
		static const QRegularExpression scTagRe(
			u"-(large|t\\d+x\\d+|small|tiny|badge|mini|original)\\."_q,
			QRegularExpression::CaseInsensitiveOption);
		if (scTagRe.match(url).hasMatch()) {
			if (maxHd) {
				pushUnique(QString(url).replace(scTagRe, u"-original."_q));
			}
			if (maxHd || Current().hdHeroCovers) {
				pushUnique(QString(url).replace(scTagRe, u"-t1080x1080."_q));
			}
			pushUnique(QString(url).replace(scTagRe, u"-t500x500."_q));
		}
	} else if (url.contains(u"mzstatic.com"_q, Qt::CaseInsensitive)) {
		static const QRegularExpression appleRe(u"/\\d+x\\d+[^/]*$"_q);
		if (appleRe.match(url).hasMatch()) {
			if (maxHd) {
				pushUnique(QString(url).replace(appleRe, u"/3000x3000bb.jpg"_q));
				pushUnique(QString(url).replace(appleRe, u"/1200x1200bb.jpg"_q));
			} else if (Current().hdHeroCovers) {
				pushUnique(QString(url).replace(appleRe, u"/1000x1000bb.jpg"_q));
			}
			pushUnique(QString(url).replace(appleRe, u"/600x600bb.jpg"_q));
		} else if (url.contains(u"100x100"_q)) {
			if (maxHd) pushUnique(QString(url).replace(u"100x100"_q, u"3000x3000"_q));
			pushUnique(QString(url).replace(u"100x100"_q, u"1000x1000"_q));
			pushUnique(QString(url).replace(u"100x100"_q, u"400x400"_q));
		}
	} else if (url.contains(u"yandex.net"_q, Qt::CaseInsensitive)) {
		static const QRegularExpression ymRe(u"/(%%|\\d+x\\d+)$"_q);
		if (ymRe.match(url).hasMatch()) {
			if (maxHd || Current().hdHeroCovers) {
				pushUnique(QString(url).replace(ymRe, u"/1000x1000"_q));
			}
			pushUnique(QString(url).replace(ymRe, u"/400x400"_q));
		} else if (url.contains(u"%%"_q)) {
			pushUnique(QString(url).replace(u"%%"_q, u"1000x1000"_q));
			pushUnique(QString(url).replace(u"%%"_q, u"400x400"_q));
		}
	} else if (url.contains(u"googleusercontent.com"_q, Qt::CaseInsensitive)) {
		static const QRegularExpression gRe(u"=w\\d+-h\\d+[^/?#]*$"_q);
		if (gRe.match(url).hasMatch() && (maxHd || Current().hdHeroCovers)) {
			pushUnique(QString(url).replace(gRe, u"=w1200-h1200-l95-rj"_q));
		}
	} else if (url.contains(u"i.ytimg.com"_q, Qt::CaseInsensitive)) {
		static const QRegularExpression ytImgRe(u"/(default|mqdefault|hqdefault|sddefault)\\.jpg"_q);
		if (ytImgRe.match(url).hasMatch() && (maxHd || Current().hdHeroCovers)) {
			pushUnique(QString(url).replace(ytImgRe, u"/maxresdefault.jpg"_q));
			pushUnique(QString(url).replace(ytImgRe, u"/hqdefault.jpg"_q));
		}
	} else if (url.contains(u"dzcdn.net"_q, Qt::CaseInsensitive)) {
		static const QRegularExpression dzRe(u"/\\d+x\\d+-\\d+-\\d+-\\d+-\\d+\\.jpg"_q);
		if (dzRe.match(url).hasMatch() && (maxHd || Current().hdHeroCovers)) {
			pushUnique(QString(url).replace(dzRe, u"/1000x1000-000000-80-0-0.jpg"_q));
			pushUnique(QString(url).replace(dzRe, u"/500x500-000000-80-0-0.jpg"_q));
		}
	}
	pushUnique(url);
	return out;
}

void FetchBestCoverChain(
		QNetworkAccessManager *net,
		QStringList urls,
		Fn<void(QByteArray rawBytes, QImage img, QString finalUrl)> onDone) {
	if (urls.isEmpty()) {
		if (onDone) onDone({}, QImage(), QString());
		return;
	}
	const QPointer<QNetworkAccessManager> safeNet(net);
	auto *mgr = safeNet ? safeNet.data() : new QNetworkAccessManager(qApp);
	const bool ownedMgr = !safeNet;
	const QPointer<QNetworkAccessManager> safeMgr(mgr);
	auto step = std::make_shared<Fn<void(int)>>();
	*step = [=](int idx) {
		if (!safeMgr || idx < 0 || idx >= urls.size()) {
			if (ownedMgr && safeMgr) safeMgr->deleteLater();
			if (onDone) onDone({}, QImage(), QString());
			return;
		}
		const QString curUrl = urls[idx];
		QNetworkRequest req{ QUrl(curUrl) };
		req.setTransferTimeout(6000);
		req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
		req.setRawHeader("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36");
		auto *rep = safeMgr->get(req);
		QObject::connect(rep, &QNetworkReply::finished, qApp, [=] {
			rep->deleteLater();
			QByteArray raw;
			QImage img;
			if (rep->error() == QNetworkReply::NoError) {
				raw = rep->readAll();
				if (!raw.isEmpty()) img.loadFromData(raw);
			}
			if (!img.isNull() && img.width() >= 64 && img.height() >= 64) {
				if (ownedMgr && safeMgr) safeMgr->deleteLater();
				if (onDone) onDone(std::move(raw), std::move(img), curUrl);
				return;
			}
			(*step)(idx + 1);
		});
	};
	(*step)(0);
}

void SaveHdCoverWithDialog(
		QWidget *parent,
		QNetworkAccessManager *net,
		const QString &artist,
		const QString &title,
		const QString &coverUrl,
		const QString &coverPath,
		const QImage &fallbackImg) {
	const QPointer<QWidget> safeParent(parent);
	auto promptAndWrite = [safeParent, artist, title](const QByteArray &rawBytes, const QImage &img) {
		if (img.isNull()) {
			ShowToast(u"Не удалось найти обложку для этого трека."_q);
			return;
		}
		const bool isPng = rawBytes.startsWith("\x89PNG");
		const QString ext = isPng ? u"png"_q : u"jpg"_q;
		QString base = (!artist.trimmed().isEmpty() && !title.trimmed().isEmpty())
			? (artist.trimmed() + u" - "_q + title.trimmed())
			: (!title.trimmed().isEmpty() ? title.trimmed() : u"xogram_cover"_q);
		base = SanitizeFileName(base).left(100) + u" (HD Cover)."_q + ext;
		const QString picDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
		const QString initPath = QDir(picDir.isEmpty() ? QDir::homePath() : picDir).filePath(base);
		const QString dest = QFileDialog::getSaveFileName(
			safeParent.data(),
			u"Сохранить HD-обложку (%1×%2)"_q.arg(img.width()).arg(img.height()),
			initPath,
			isPng ? u"PNG Image (*.png);;JPEG Image (*.jpg)"_q : u"JPEG Image (*.jpg);;PNG Image (*.png)"_q);
		if (dest.isEmpty()) return;

		bool ok = false;
		const bool destWantsPng = dest.endsWith(u".png"_q, Qt::CaseInsensitive);
		if (!rawBytes.isEmpty() && (destWantsPng == isPng)) {
			QFile f(dest);
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				ok = (f.write(rawBytes) == rawBytes.size());
				f.close();
			}
		} else {
			ok = img.save(dest, destWantsPng ? "PNG" : "JPG", 96);
		}
		if (ok) {
			ShowToast(u"🖼 HD-обложка сохранена (%1×%2 px): %3"_q
				.arg(img.width()).arg(img.height()).arg(QFileInfo(dest).fileName()));
		} else {
			ShowToast(u"Не удалось сохранить файл обложки."_q);
		}
	};

	const auto candidates = BuildHdCoverCandidateUrls(coverUrl, /*maxHd=*/true);
	if (!candidates.isEmpty()) {
		ShowToast(u"🖼 Загружаем обложку в максимальном качестве…"_q);
		FetchBestCoverChain(net, candidates, [=](QByteArray raw, QImage img, QString) {
			if (!img.isNull()) {
				promptAndWrite(raw, img);
			} else if (!coverPath.isEmpty() && QFileInfo::exists(coverPath)) {
				QFile f(coverPath);
				QByteArray diskRaw;
				if (f.open(QIODevice::ReadOnly)) diskRaw = f.readAll();
				promptAndWrite(diskRaw, QImage::fromData(diskRaw));
			} else {
				promptAndWrite({}, fallbackImg);
			}
		});
		return;
	}

	// No URL known: try iTunes 3000x3000 HD lookup by Artist + Title, else fallback to local/hero cover
	if (!title.trimmed().isEmpty()) {
		ShowToast(u"🖼 Ищем HD-обложку (iTunes)…"_q);
		const QPointer<QNetworkAccessManager> safeNet(net);
		auto *mgr = safeNet ? safeNet.data() : new QNetworkAccessManager(qApp);
		const bool ownedMgr = !safeNet;
		QUrl url(u"https://itunes.apple.com/search"_q);
		QUrlQuery q;
		const QString term = artist.trimmed().isEmpty()
			? title.trimmed()
			: (artist.trimmed() + u" "_q + title.trimmed());
		q.addQueryItem(u"term"_q, term);
		q.addQueryItem(u"media"_q, u"music"_q);
		q.addQueryItem(u"entity"_q, u"song"_q);
		q.addQueryItem(u"limit"_q, u"1"_q);
		url.setQuery(q);
		QNetworkRequest req{ url };
		req.setTransferTimeout(5000);
		auto *rep = mgr->get(req);
		QObject::connect(rep, &QNetworkReply::finished, qApp, [=] {
			rep->deleteLater();
			QString art;
			if (rep->error() == QNetworkReply::NoError) {
				const auto arr = QJsonDocument::fromJson(rep->readAll()).object()[u"results"_q].toArray();
				if (!arr.isEmpty()) {
					art = arr.first().toObject()[u"artworkUrl100"_q].toString();
				}
			}
			if (ownedMgr) mgr->deleteLater();
			if (!art.isEmpty()) {
				FetchBestCoverChain(safeNet.data(), BuildHdCoverCandidateUrls(art, true), [=](QByteArray raw, QImage img, QString) {
					if (!img.isNull()) promptAndWrite(raw, img);
					else promptAndWrite({}, fallbackImg);
				});
			} else if (!coverPath.isEmpty() && QFileInfo::exists(coverPath)) {
				QFile f(coverPath);
				QByteArray diskRaw;
				if (f.open(QIODevice::ReadOnly)) diskRaw = f.readAll();
				promptAndWrite(diskRaw, QImage::fromData(diskRaw));
			} else {
				promptAndWrite({}, fallbackImg);
			}
		});
		return;
	}

	if (!coverPath.isEmpty() && QFileInfo::exists(coverPath)) {
		QFile f(coverPath);
		QByteArray diskRaw;
		if (f.open(QIODevice::ReadOnly)) diskRaw = f.readAll();
		promptAndWrite(diskRaw, QImage::fromData(diskRaw));
		return;
	}
	promptAndWrite({}, fallbackImg);
}

[[nodiscard]] QString MakeAudioDisplayName(const QString &artist, const QString &title, const QString &filePath) {
	QString ext = QFileInfo(filePath).suffix().toLower();
	if (ext.isEmpty() || ext == u"audio"_q || ext == u"tmp"_q) {
		ext = u"m4a"_q;
	}
	const QString a = artist.trimmed();
	const QString t = title.trimmed();
	QString base;
	if (!a.isEmpty() && !t.isEmpty()) {
		const bool alreadyHasArtist = t.startsWith(a + u" - "_q, Qt::CaseInsensitive)
			|| t.startsWith(a + u" — "_q, Qt::CaseInsensitive)
			|| t.startsWith(a + u" – "_q, Qt::CaseInsensitive);
		base = alreadyHasArtist ? t : (a + u" - "_q + t);
	} else if (!t.isEmpty()) {
		base = t;
	} else {
		base = QFileInfo(filePath).completeBaseName();
	}
	base = SanitizeFileName(base).trimmed();
	if (base.size() > 120) {
		base = base.left(120).trimmed();
	}
	if (base.isEmpty()) {
		base = u"audio"_q;
	}
	return base + u"."_q + ext;
}

[[nodiscard]] QString AudioMimeForExt(const QString &ext) {
	if (ext == u"mp3"_q) return u"audio/mpeg"_q;
	if (ext == u"m4a"_q || ext == u"mp4"_q || ext == u"aac"_q) return u"audio/mp4"_q;
	if (ext == u"ogg"_q || ext == u"opus"_q) return u"audio/ogg"_q;
	if (ext == u"flac"_q) return u"audio/flac"_q;
	if (ext == u"wav"_q) return u"audio/wav"_q;
	return u"audio/mp4"_q;
}

void DispatchAudioToTelegramSaved(
		const QString &filePath,
		const SavedAudioMeta &meta,
		const QImage &fetchedCover,
		base::weak_ptr<Data::Thread> targetThread = nullptr) {
	const auto window = Core::App().activePrimaryWindow();
	const auto controller = window ? window->sessionController() : nullptr;
	if (!controller || filePath.isEmpty() || !QFileInfo::exists(filePath)) return;

	const auto session = &controller->session();
	Data::Thread *resolvedThread = targetThread.get();
	const auto destHistory = resolvedThread
		? resolvedThread->owningHistory()
		: session->data().history(session->user());
	auto sendOptions = Api::SendOptions();
	auto action = Api::SendAction(destHistory, sendOptions);
	if (resolvedThread && resolvedThread->topicRootId()) {
		action.replyTo.messageId = FullMsgId(
			destHistory->peer->id,
			resolvedThread->topicRootId());
		action.replyTo.topicRootId = resolvedThread->topicRootId();
	}
	auto list = Storage::PrepareMediaList(QStringList{ filePath }, st::sendMediaPreviewSize, session->premium());
	if (list.error != Ui::PreparedList::Error::None || list.files.empty()) {
		controller->showToast(u"Не удалось подготовить аудиофайл."_q);
		return;
	}

	auto &file = list.files.front();
	const QString cleanTitle = meta.title.trimmed();
	const QString cleanArtist = meta.artist.trimmed();
	if (!cleanTitle.isEmpty() || !cleanArtist.isEmpty()) {
		file.displayName = MakeAudioDisplayName(cleanArtist, cleanTitle, filePath);
	}
	if (!file.information) {
		file.information = std::make_unique<Ui::PreparedFileInformation>();
	}
	const QString ext = QFileInfo(filePath).suffix().toLower();
	if (file.information->filemime.isEmpty() || !file.information->filemime.startsWith(u"audio/"_q)) {
		file.information->filemime = AudioMimeForExt(ext);
	}

	QImage cover = NormalizeAudioCover(fetchedCover);
	if (cover.isNull() && !meta.coverImage.isNull()) {
		cover = NormalizeAudioCover(meta.coverImage);
	}
	if (cover.isNull() && !meta.coverPath.isEmpty() && QFileInfo::exists(meta.coverPath)) {
		cover = NormalizeAudioCover(QImage(meta.coverPath));
	}

	if (auto *song = std::get_if<Ui::PreparedFileInformation::Song>(&file.information->media)) {
		if (!cleanTitle.isEmpty()) song->title = cleanTitle;
		if (!cleanArtist.isEmpty()) song->performer = cleanArtist;
		if (song->duration <= 0 && meta.durationSec > 0) {
			song->duration = crl::time(meta.durationSec) * 1000;
		}
		if (!cover.isNull()) {
			song->cover = std::move(cover);
		}
	} else {
		Ui::PreparedFileInformation::Song newSong;
		newSong.title = cleanTitle;
		newSong.performer = cleanArtist;
		newSong.duration = (meta.durationSec > 0) ? (crl::time(meta.durationSec) * 1000) : 0;
		newSong.cover = std::move(cover);
		newSong.isOggOpus = (ext == u"ogg"_q || ext == u"opus"_q);
		file.information->media = std::move(newSong);
	}

	const QString label = (!cleanArtist.isEmpty() && !cleanTitle.isEmpty())
		? (cleanArtist + u" — "_q + cleanTitle)
		: (!cleanTitle.isEmpty() ? cleanTitle : file.displayName);
	if (resolvedThread) {
		controller->showToast(u"✈ Отправляем «%1» в %2…"_q.arg(label, destHistory->peer->name()));
	} else {
		controller->showToast(u"★ Пересылаем «%1» в Избранное…"_q.arg(label));
	}
	session->api().sendFiles(std::move(list), SendMediaType::File, nullptr, action);
}

void SendAudioToTelegramSaved(
		const QString &filePath,
		SavedAudioMeta meta = {},
		QNetworkAccessManager *net = nullptr,
		base::weak_ptr<Data::Thread> targetThread = nullptr) {
	if (filePath.isEmpty() || !QFileInfo::exists(filePath)) return;

	// Fast path: already have a cover image in memory or on disk.
	QImage readyCover = NormalizeAudioCover(meta.coverImage);
	if (readyCover.isNull() && !meta.coverPath.isEmpty() && QFileInfo::exists(meta.coverPath)) {
		readyCover = NormalizeAudioCover(QImage(meta.coverPath));
	}
	if (!readyCover.isNull()) {
		DispatchAudioToTelegramSaved(filePath, meta, readyCover, targetThread);
		return;
	}

	const QString rawCover = meta.coverUrl.trimmed();
	if (!rawCover.isEmpty()) {
		FetchBestCoverChain(net, BuildHdCoverCandidateUrls(rawCover, false), [=](QByteArray, QImage img, QString) {
			DispatchAudioToTelegramSaved(filePath, meta, img, targetThread);
		});
		return;
	}

	// If no cover URL is known and the track has metadata, try a quick iTunes cover lookup
	// unless the audio file already contains an embedded cover.
	if (!meta.title.trimmed().isEmpty()) {
		bool hasEmbedded = false;
		if (const auto w = Core::App().activePrimaryWindow()) {
			if (const auto c = w->sessionController()) {
				auto probe = Storage::PrepareMediaList(QStringList{ filePath }, st::sendMediaPreviewSize, c->session().premium());
				if (probe.error == Ui::PreparedList::Error::None && !probe.files.empty() && probe.files.front().information) {
					if (const auto *s = std::get_if<Ui::PreparedFileInformation::Song>(&probe.files.front().information->media)) {
						hasEmbedded = !s->cover.isNull();
					}
				}
			}
		}
		if (!hasEmbedded) {
			const QPointer<QNetworkAccessManager> safeNet(net);
			auto *mgr = safeNet ? safeNet.data() : new QNetworkAccessManager(qApp);
			const bool ownedMgr = !safeNet;
			QUrl url(u"https://itunes.apple.com/search"_q);
			QUrlQuery q;
			const QString term = meta.artist.trimmed().isEmpty()
				? meta.title.trimmed()
				: (meta.artist.trimmed() + u" "_q + meta.title.trimmed());
			q.addQueryItem(u"term"_q, term);
			q.addQueryItem(u"media"_q, u"music"_q);
			q.addQueryItem(u"entity"_q, u"song"_q);
			q.addQueryItem(u"limit"_q, u"1"_q);
			url.setQuery(q);
			QNetworkRequest req{ url };
			req.setTransferTimeout(3000);
			auto *rep = mgr->get(req);
			QObject::connect(rep, &QNetworkReply::finished, qApp, [=] {
				rep->deleteLater();
				QString art;
				if (rep->error() == QNetworkReply::NoError) {
					const auto arr = QJsonDocument::fromJson(rep->readAll()).object()[u"results"_q].toArray();
					if (!arr.isEmpty()) {
						art = arr.first().toObject()[u"artworkUrl100"_q].toString();
					}
				}
				if (ownedMgr) mgr->deleteLater();
				if (!art.isEmpty()) {
					FetchBestCoverChain(safeNet.data(), BuildHdCoverCandidateUrls(art, false), [=](QByteArray, QImage img, QString) {
						DispatchAudioToTelegramSaved(filePath, meta, img, targetThread);
					});
				} else {
					DispatchAudioToTelegramSaved(filePath, meta, QImage(), targetThread);
				}
			});
			return;
		}
	}

	DispatchAudioToTelegramSaved(filePath, meta, QImage(), targetThread);
}

void ForwardTelegramTrackToSaved(const FullMsgId &fullId, DocumentData *doc, base::weak_ptr<Data::Thread> targetThread = nullptr) {
	const auto window = Core::App().activePrimaryWindow();
	const auto controller = window ? window->sessionController() : nullptr;
	if (!controller || !doc) return;
	const auto session = &controller->session();
	Data::Thread *resolvedThread = targetThread.get();
	const auto destHistory = resolvedThread
		? resolvedThread->owningHistory()
		: session->data().history(session->user());
	auto action = Api::SendAction(destHistory, Api::SendOptions());
	if (resolvedThread && resolvedThread->topicRootId()) {
		action.replyTo.messageId = FullMsgId(
			destHistory->peer->id,
			resolvedThread->topicRootId());
		action.replyTo.topicRootId = resolvedThread->topicRootId();
	}
	if (const auto item = session->data().message(fullId)) {
		Data::ForwardDraft draft;
		draft.ids = MessageIdsList{ fullId };
		session->api().forwardMessages(
			destHistory->resolveForwardDraft(std::move(draft)),
			action,
			nullptr);
		controller->showToast(resolvedThread
			? u"✈ Трек отправлен в %1!"_q.arg(destHistory->peer->name())
			: u"★ Трек переслан в Избранное!"_q);
		return;
	}
	const auto path = doc->filepath(true);
	if (!path.isEmpty() && QFileInfo::exists(path)) {
		SavedAudioMeta meta;
		if (const auto song = doc->song()) {
			meta.title = song->title;
			meta.artist = song->performer;
		}
		meta.durationSec = int(doc->duration() / 1000);
		SendAudioToTelegramSaved(path, std::move(meta), nullptr, targetThread);
	} else {
		controller->showToast(u"Трек ещё не загружен на диск."_q);
	}
}

// ============================================================================
// Razor-Sharp Luminous Click-Anywhere & Drag Seekbar
// ============================================================================
class ClickSeekBar final : public QWidget {
public:
	explicit ClickSeekBar(QWidget *parent, Fn<void(double)> onSeekCommit)
	: QWidget(parent)
	, _onSeekCommit(std::move(onSeekCommit)) {
		setFixedHeight(20);
		setCursor(Qt::PointingHandCursor);
		setMouseTracking(true);
	}

	void setSkin(const SkinColors &c) { _skin = c; update(); }
	void setAccent(const QColor &c) { _tint = c; update(); }

	void setProgress(double frac) {
		if (_dragging) return;
		frac = std::clamp(frac, 0.0, 1.0);
		if (std::abs(frac - _progress) > 0.001) {
			_progress = frac;
			update();
		}
	}

	[[nodiscard]] double progress() const { return _progress; }
	[[nodiscard]] bool isDragging() const { return _dragging; }

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const double pad = 7.0;
		const double trackW = std::max(1.0, width() - pad * 2.0);
		const double trackH = (_hovered || _dragging) ? 5.0 : 3.6;
		const double cy = height() * 0.5;
		const QRectF bgR(pad, cy - trackH * 0.5, trackW, trackH);

		p.setPen(Qt::NoPen);
		QColor trackBg = _skin.isLight ? QColor(0, 0, 0, 32) : QColor(255, 255, 255, 36);
		p.setBrush(trackBg);
		p.drawRoundedRect(bgR, trackH * 0.5, trackH * 0.5);

		const QColor fillCol = (_skin.dynamicCoverColor && _tint.isValid())
			? _tint.lighter(_skin.isLight ? 95 : 130)
			: (_skin.accent.isValid() ? _skin.accent : Qt::white);
		const QColor tipCol = _skin.isLight ? fillCol.darker(115) : Qt::white;
		const double fillW = trackW * _progress;
		if (fillW > 0.5) {
			QLinearGradient g(bgR.left(), 0, bgR.left() + fillW, 0);
			g.setColorAt(0.0, fillCol);
			g.setColorAt(1.0, tipCol);
			p.setBrush(g);
			p.drawRoundedRect(QRectF(pad, cy - trackH * 0.5, fillW, trackH), trackH * 0.5, trackH * 0.5);
		}

		if (_hovered || _dragging || _progress > 0.002) {
			const double r = _dragging ? 6.5 : (_hovered ? 5.5 : 3.8);
			const QPointF center(pad + fillW, cy);
			if (_hovered || _dragging || _skin.themeId == u"cyber_synth"_q) {
				QColor glow = fillCol; glow.setAlpha(95);
				p.setBrush(glow);
				p.drawEllipse(center, r + 3.5, r + 3.5);
			}
			p.setBrush(tipCol);
			p.setPen(Qt::NoPen);
			p.drawEllipse(center, r, r);
		}
	}

	void enterEvent(QEnterEvent *) override { _hovered = true; update(); }
	void leaveEvent(QEvent *) override { _hovered = false; update(); }

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) return;
		_dragging = true;
		_progress = posToFrac(e->position().x());
		update();
		e->accept();
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_dragging) {
			_progress = posToFrac(e->position().x());
			update();
			e->accept();
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && _dragging) {
			_dragging = false;
			_progress = posToFrac(e->position().x());
			update();
			if (_onSeekCommit) _onSeekCommit(_progress);
			e->accept();
		}
	}

private:
	[[nodiscard]] double posToFrac(double x) const {
		const double pad = 7.0;
		const double w = std::max(1.0, double(width()) - pad * 2.0);
		return std::clamp((x - pad) / w, 0.0, 1.0);
	}

	SkinColors _skin;
	QColor _tint;
	Fn<void(double)> _onSeekCommit;
	double _progress = 0.0;
	bool _dragging = false;
	bool _hovered = false;
};

// ============================================================================
// Living Theme-Aware Root Backdrop Canvas (Aurora Orbs / 3D Cyber Grid / Paper Grid / Bokeh)
// ============================================================================
class RootBackdropCanvas final : public QFrame {
public:
	explicit RootBackdropCanvas(QWidget *parent = nullptr) : QFrame(parent) {
		setObjectName(u"RootCanvas"_q);
	}

	void setSkin(const SkinColors &c) { _skin = c; update(); }
	void setCoverAmbient(const QColor &col) {
		if (_coverCol != col) { _coverCol = col; update(); }
	}
	void stepAmbient(double phase, float bassPulse) {
		_phase = phase;
		_bass = _bass * 0.78f + bassPulse * 0.22f;
		// Repaint backdrop only on animated themes or when ambient particles/pulse are enabled
		if (_skin.ambientParticles
			|| _skin.themeId == u"liquid_glass"_q
			|| _skin.themeId == u"aurora_mist"_q
			|| _skin.themeId == u"cyber_synth"_q) {
			update();
		}
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const QRectF r = rect();
		QPainterPath clip;
		clip.addRoundedRect(r, _skin.radius, _skin.radius);
		p.setClipPath(clip);

		p.fillRect(r, _skin.bg.isValid() ? _skin.bg : QColor(0x07, 0x07, 0x09));

		const double glowScale = _skin.glowPct / 100.0;
		const double bassBoost = _skin.beatPulse ? (1.0 + double(_bass) * 0.45) : 1.0;
		const QColor a1 = (_skin.dynamicCoverColor && _coverCol.isValid()) ? _coverCol : _skin.accent;
		const QColor a2 = _skin.accent2.isValid() ? _skin.accent2 : a1.lighter(130);

		if (_skin.themeId == u"liquid_glass"_q || _skin.themeId == u"aurora_mist"_q
				|| _skin.themeId == u"nordic_frost"_q || _skin.themeId == u"solaris_sunset"_q) {
			// Drifting luminous aurora orbs behind glass surfaces
			const double o1x = r.width() * (0.28 + 0.12 * std::sin(_phase * 0.24));
			const double o1y = r.height() * (0.22 + 0.10 * std::cos(_phase * 0.19));
			QRadialGradient g1(QPointF(o1x, o1y), r.width() * 0.52 * bassBoost);
			QColor c1 = a1; c1.setAlpha(int((_skin.themeId == u"aurora_mist"_q || _skin.themeId == u"solaris_sunset"_q ? 72 : 56) * glowScale));
			g1.setColorAt(0.0, c1);
			g1.setColorAt(1.0, Qt::transparent);
			p.fillRect(r, g1);

			const double o2x = r.width() * (0.78 + 0.11 * std::cos(_phase * 0.21));
			const double o2y = r.height() * (0.68 + 0.12 * std::sin(_phase * 0.27));
			QRadialGradient g2(QPointF(o2x, o2y), r.width() * 0.48 * bassBoost);
			QColor c2 = a2; c2.setAlpha(int((_skin.themeId == u"aurora_mist"_q || _skin.themeId == u"solaris_sunset"_q ? 68 : 48) * glowScale));
			g2.setColorAt(0.0, c2);
			g2.setColorAt(1.0, Qt::transparent);
			p.fillRect(r, g2);
		} else if (_skin.themeId == u"midnight_velvet"_q) {
			// Plush velvet theatrical spotlight from top-right + deep plum glow
			QRadialGradient vel(QPointF(r.width() * 0.76, r.height() * 0.12), r.width() * 0.68 * bassBoost);
			QColor v1 = a1; v1.setAlpha(int(44 * glowScale));
			QColor v2 = a2; v2.setAlpha(int(26 * glowScale));
			vel.setColorAt(0.0, v1);
			vel.setColorAt(0.45, v2);
			vel.setColorAt(1.0, Qt::transparent);
			p.fillRect(r, vel);
		} else if (_skin.themeId == u"monolith_pro"_q) {
			// Ultra-clean carbon studio grid hairline
			p.setPen(QColor(255, 255, 255, 7));
			for (int x = 64; x < int(r.width()); x += 64) {
				p.drawLine(x, 0, x, int(r.height()));
			}
			QRadialGradient mg(QPointF(r.width() * 0.5, r.height() * 0.0), r.width() * 0.55);
			QColor mc = a1; mc.setAlpha(int(24 * glowScale * bassBoost));
			mg.setColorAt(0.0, mc);
			mg.setColorAt(1.0, Qt::transparent);
			p.fillRect(r, mg);
		} else if (_skin.themeId == u"cyber_synth"_q) {
			// Synthwave horizon glow + subtle perspective grid + fine scanlines
			const double hy = r.height() * 0.56;
			QRadialGradient hg(QPointF(r.width() * 0.56, hy), r.width() * 0.55);
			QColor c1 = a2; c1.setAlpha(int(56 * glowScale * bassBoost));
			hg.setColorAt(0.0, c1);
			hg.setColorAt(0.55, QColor(a1.red(), a1.green(), a1.blue(), int(22 * glowScale)));
			hg.setColorAt(1.0, Qt::transparent);
			p.fillRect(r, hg);

			// Perspective floor grid at bottom
			p.save();
			QColor gridCol = a1; gridCol.setAlpha(int(26 * glowScale));
			p.setPen(QPen(gridCol, 0.8));
			const double gridTop = r.height() * 0.72;
			const double vanishX = r.width() * 0.54;
			for (int i = 0; i <= 6; ++i) {
				const double t = double(i) / 6.0;
				const double y = gridTop + t * t * (r.height() - gridTop);
				p.drawLine(QPointF(58, y), QPointF(r.width(), y));
			}
			for (int k = -7; k <= 7; ++k) {
				const double bx = vanishX + k * 95.0;
				const double tx = vanishX + k * 24.0;
				p.drawLine(QPointF(tx, gridTop), QPointF(bx, r.height()));
			}
			// Subtle CRT scanlines
			p.setPen(QColor(255, 255, 255, 5));
			for (int y = 0; y < int(r.height()); y += 4) {
				p.drawLine(58, y, int(r.width()), y);
			}
			p.restore();
		} else if (_skin.themeId == u"vinyl_studio"_q) {
			// Warm analog studio lamp vignette
			QRadialGradient lamp(QPointF(r.width() * 0.82, r.height() * 0.16), r.width() * 0.65);
			QColor warm = a1; warm.setAlpha(int(48 * glowScale * bassBoost));
			lamp.setColorAt(0.0, warm);
			lamp.setColorAt(0.6, QColor(a2.red(), a2.green(), a2.blue(), int(16 * glowScale)));
			lamp.setColorAt(1.0, Qt::transparent);
			p.fillRect(r, lamp);
		} else if (_skin.themeId == u"paper_minimal"_q) {
			// Crisp editorial dot grid (Teenage Engineering aesthetic)
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0, 0, 0, 14));
			for (int y = 20; y < int(r.height()); y += 26) {
				for (int x = 76; x < int(r.width()); x += 26) {
					p.drawEllipse(QPointF(x, y), 0.9, 0.9);
				}
			}
		}

		// Floating ambient stardust / bokeh particles reacting to bass
		if (_skin.ambientParticles && !_skin.isLight && glowScale > 0.05) {
			p.setPen(Qt::NoPen);
			for (int i = 0; i < 18; ++i) {
				const double seed = double(i) * 1.6180339;
				const double fx = std::fmod(seed * 73.1 + _phase * (0.008 + (i % 3) * 0.004), 1.0);
				const double fy = std::fmod(seed * 41.7 - _phase * (0.012 + (i % 4) * 0.005) + 100.0, 1.0);
				const double px = 64.0 + fx * std::max(10.0, r.width() - 72.0);
				const double py = fy * r.height();
				const double rad = (1.2 + (i % 4) * 0.9) * (1.0 + double(_bass) * 0.65);
				QColor pc = (i % 2 == 0) ? a1 : a2;
				pc.setAlpha(int((24 + (i % 5) * 10) * glowScale * (0.65 + 0.35 * std::sin(_phase * 0.9 + seed * 5.0))));
				p.setBrush(pc);
				p.drawEllipse(QPointF(px, py), rad, rad);
			}
		}

		// Crisp outer frame hairline (frameless MusicLayerWidget — zero GenericBox corner bleed!)
		p.setClipping(false);
		p.setBrush(Qt::NoBrush);
		QColor rim = _skin.isLight ? QColor(0, 0, 0, 28) : QColor(255, 255, 255, 24);
		if (_skin.themeId == u"cyber_synth"_q) {
			rim = QColor(_skin.accent.red(), _skin.accent.green(), _skin.accent.blue(), 80);
		}
		p.setPen(QPen(rim, 1.0));
		p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), _skin.radius, _skin.radius);
	}

private:
	SkinColors _skin;
	QColor _coverCol;
	double _phase = 0.0;
	float _bass = 0.0f;
};

// ============================================================================
// Multi-Architecture 60 FPS Hero Widget
// Supports: Dot-Matrix Metaball | Rotating Vinyl | Silk Aurora | 3D Cyber Bars | Circular Pulse
// ============================================================================
class HeroVisualizerWidget final : public QWidget {
public:
	explicit HeroVisualizerWidget(QWidget *parent, Fn<void()> onListen, Fn<void(QWidget*)> onTune)
	: QWidget(parent)
	, _onListen(std::move(onListen))
	, _onTune(std::move(onTune)) {
		setFixedHeight(176);
		_smooth.fill(0.05f);
		_peaks.fill(0.05f);

		_listenBtn = new QPushButton(u"  ▶   Слушать"_q, this);
		_listenBtn->setCursor(Qt::PointingHandCursor);
		_listenBtn->setFixedSize(124, 38);
		connect(_listenBtn, &QPushButton::clicked, this, [=] { if (_onListen) _onListen(); });

		_tuneBtn = new VectorIconButton(Glyph::Tune, 38, false, this, /*glassRing=*/true);
		_tuneBtn->setToolTip(u"Настроить настроение, тему и язык волны"_q);
		connect(_tuneBtn, &QPushButton::clicked, this, [=] { if (_onTune) _onTune(_tuneBtn); });
	}

	void setSkin(const SkinColors &c) {
		_skin = c;
		if (_tuneBtn) _tuneBtn->setSkin(c);
		if (_listenBtn) {
			const QColor btnBg = (c.themeId == u"obsidian_dot"_q && !c.isLight) ? QColor(0xff, 0xff, 0xff) : c.accent;
			const QString btnFg = (ColorLum(btnBg) > 0.55) ? u"#070709"_q : u"#ffffff"_q;
			const QColor btnHov = btnBg.lighter(c.isLight ? 112 : 90);
			const int rad = (c.themeId == u"cyber_synth"_q) ? 8 : 19;
			_listenBtn->setStyleSheet(
				u"QPushButton { background: %1; color: %2; border: none; border-radius: %3px; font-size: 13px; font-weight: 800; padding: 0 14px; } "
				"QPushButton:hover { background: %4; }"_q
					.arg(btnBg.name(), btnFg).arg(rad).arg(btnHov.name()));
		}
		update();
	}

	void setCover(const QImage &img) {
		_cover = img;
		_blurredBackdrop = img.isNull() ? QImage() : FastBlurImage(img, 8, 2);
		_vinylLabelCache = img.isNull() ? QPixmap() : MakeRoundedCoverPixmap(img, 56, 28);
		_ambient = img.isNull()
			? QColor(0x9a, 0xa8, 0xff)
			: ExtractDominantColor(img, QColor(0x9a, 0xa8, 0xff));
		update();
	}
	[[nodiscard]] const QImage &cover() const { return _cover; }

	void setTrackMeta(const QString &title, const QString &artist, const QString &badge, const QColor &badgeCol) {
		if (_title == title && _artist == artist && _badge == badge && _badgeColor == badgeCol) return;
		_title = title;
		_artist = artist;
		_badge = badge;
		_badgeColor = badgeCol;
		if (_cover.isNull() && badgeCol.isValid()) {
			_ambient = badgeCol;
		}
		update();
	}

	void setSpectrum(const std::array<float, 24> &bars, bool playing) {
		_playing = playing;
		float energy = 0.0f;
		float bass = 0.0f;
		for (int i = 0; i < 24; ++i) {
			const float target = playing ? bars[i] : 0.04f;
			_smooth[i] = _smooth[i] * 0.62f + target * 0.38f;
			if (_smooth[i] > _peaks[i]) _peaks[i] = _smooth[i];
			else _peaks[i] = std::max(0.03f, _peaks[i] - 0.015f);
			energy += _smooth[i];
			if (i < 5) bass += _smooth[i];
		}
		_audioEnergy = _audioEnergy * 0.72f + (energy / 24.0f) * 0.28f;
		_bassPulse = _bassPulse * 0.65f + (bass / 5.0f) * 0.35f;
		_phase += playing ? 0.055 : 0.020;
		const double targetSpin = playing ? 1.85 : 0.0;
		_vinylSpeed += (targetSpin - _vinylSpeed) * 0.08;
		_vinylAngle = std::fmod(_vinylAngle + _vinylSpeed, 360.0);
		if (_tuneBtn) _tuneBtn->stepAnimation();
		update();
	}

	void stepIdle() {
		_phase += 0.020;
		_audioEnergy *= 0.90f;
		_bassPulse *= 0.88f;
		_vinylSpeed *= 0.92;
		_vinylAngle = std::fmod(_vinylAngle + _vinylSpeed, 360.0);
		for (int i = 0; i < 24; ++i) {
			_smooth[i] *= 0.92f;
			_peaks[i] = std::max(0.03f, _peaks[i] - 0.012f);
		}
		if (_tuneBtn) _tuneBtn->stepAnimation();
		update();
	}

	[[nodiscard]] QImage blurredBackdrop() const { return _blurredBackdrop; }
	[[nodiscard]] QColor ambientColor() const { return _ambient; }
	[[nodiscard]] float bassPulse() const { return _bassPulse; }

protected:
	void resizeEvent(QResizeEvent *) override {
		_listenBtn->move(22, height() - 48);
		_tuneBtn->move(156, height() - 48);
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		const QRectF r = rect();
		const double rad = (_skin.themeId == u"cyber_synth"_q) ? std::min(8.0, double(_skin.radius)) : double(_skin.radius) + 2.0;
		const double glowScale = _skin.glowPct / 100.0;
		const double blurOpacity = (_skin.blurPct / 100.0) * (_skin.isLight ? 0.22 : 0.38);
		const QColor glow = (_skin.dynamicCoverColor && _ambient.isValid())
			? _ambient
			: (_skin.accent2.isValid() ? _skin.accent2 : _skin.accent);
		const QColor glow2 = _skin.accent.isValid() ? _skin.accent : glow;

		QPainterPath clip;
		clip.addRoundedRect(r, rad, rad);
		p.save();
		p.setClipPath(clip);

		// 1. Theme base backdrop
		const QColor baseBg = _skin.isLight
			? QColor(0xff, 0xff, 0xff, 232)
			: (_skin.themeId == u"liquid_glass"_q ? QColor(14, 24, 42, 165) : MixColor(_skin.bg, _skin.fg, 0.03));
		p.fillRect(r, baseBg);

		if (!_blurredBackdrop.isNull() && blurOpacity > 0.01) {
			p.setOpacity(blurOpacity);
			p.drawImage(r, _blurredBackdrop);
			p.setOpacity(1.0);
		}

		// Ambient luminous halo behind right sculpture
		if (glowScale > 0.02) {
			const double beatMul = _skin.beatPulse ? (1.0 + double(_bassPulse) * 0.55) : 1.0;
			const QPointF blobCenter(r.width() * 0.76, r.height() * 0.48);
			QRadialGradient halo(blobCenter, r.height() * 0.98 * beatMul);
			QColor h1 = glow.lighter(_skin.isLight ? 105 : 125);
			h1.setAlpha(int(((_skin.isLight ? 52 : 76) + _audioEnergy * 70.0) * glowScale));
			QColor h2 = glow2; h2.setAlpha(int(26 * glowScale));
			halo.setColorAt(0.0, h1);
			halo.setColorAt(0.55, h2);
			halo.setColorAt(1.0, Qt::transparent);
			p.fillRect(r, halo);
		}

		// Theme-specific contrast scrim / glass specular top edge
		if (!_skin.isLight) {
			QLinearGradient vig(r.topLeft(), r.bottomLeft());
			vig.setColorAt(0.0, QColor(_skin.bg.red(), _skin.bg.green(), _skin.bg.blue(), _skin.themeId == u"liquid_glass"_q ? 20 : 48));
			vig.setColorAt(0.68, QColor(_skin.bg.red(), _skin.bg.green(), _skin.bg.blue(), _skin.themeId == u"liquid_glass"_q ? 85 : 132));
			vig.setColorAt(1.0, QColor(_skin.bg.red(), _skin.bg.green(), _skin.bg.blue(), _skin.themeId == u"liquid_glass"_q ? 175 : 230));
			p.fillRect(r, vig);
		}
		if (_skin.themeId == u"liquid_glass"_q) {
			QLinearGradient spec(r.topLeft(), QPointF(r.left(), r.top() + 42));
			spec.setColorAt(0.0, QColor(255, 255, 255, 34));
			spec.setColorAt(1.0, Qt::transparent);
			p.fillRect(QRectF(r.left(), r.top(), r.width(), 42), spec);
		}

		// 2. Right-side 60 FPS Living Sculpture (switched cleanly by theme / user Hero effect!)
		const QString fx = EffectiveHeroEffect(_skin);
		const double fieldW = r.width() * 0.42;
		const double fieldX = r.width() - fieldW - 14.0;
		const double fieldY = 10.0;
		const double fieldH = r.height() - 20.0;
		const QPointF scCenter(fieldX + fieldW * 0.56, r.height() * 0.5);

		if (fx == u"vinyl"_q) {
			// --- ROTATING ANALOG VINYL RECORD WITH COVER LABEL & TONEARM ---
			const double discR = 64.0 + (_skin.beatPulse ? double(_bassPulse) * 4.5 : 0.0);
			p.save();
			p.translate(scCenter);
			// Warm vinyl shadow
			QRadialGradient sh(QPointF(0, 4), discR * 1.18);
			sh.setColorAt(0.65, QColor(0, 0, 0, 145));
			sh.setColorAt(1.0, Qt::transparent);
			p.setPen(Qt::NoPen);
			p.setBrush(sh);
			p.drawEllipse(QPointF(0, 3), discR * 1.15, discR * 1.15);

			p.rotate(_vinylAngle);
			// Vinyl body
			QRadialGradient vg(QPointF(0, 0), discR);
			vg.setColorAt(0.0, QColor(0x1f, 0x1c, 0x1a));
			vg.setColorAt(0.55, QColor(0x0d, 0x0c, 0x0c));
			vg.setColorAt(0.95, QColor(0x18, 0x16, 0x15));
			vg.setColorAt(1.0, QColor(0x32, 0x2b, 0x24));
			p.setBrush(vg);
			p.setPen(QPen(QColor(255, 255, 255, 34), 1.0));
			p.drawEllipse(QPointF(0, 0), discR, discR);

			// Concentric micro-grooves
			p.setBrush(Qt::NoBrush);
			for (int g = 0; g < 9; ++g) {
				const double gr = 32.0 + g * 3.5;
				p.setPen(QPen(QColor(255, 255, 255, (g % 2 == 0) ? 22 : 11), 0.7));
				p.drawEllipse(QPointF(0, 0), gr, gr);
			}
			// Anisotropic spinning vinyl sheen cones
			QConicalGradient sheen(QPointF(0, 0), 35.0);
			sheen.setColorAt(0.0, QColor(255, 255, 255, 0));
			sheen.setColorAt(0.12, QColor(255, 240, 210, 48));
			sheen.setColorAt(0.24, QColor(255, 255, 255, 0));
			sheen.setColorAt(0.62, QColor(255, 240, 210, 38));
			sheen.setColorAt(0.74, QColor(255, 255, 255, 0));
			sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
			p.setPen(Qt::NoPen);
			p.setBrush(sheen);
			p.drawEllipse(QPointF(0, 0), discR - 2.0, discR - 2.0);

			// Center label (real album art or warm accent label!)
			if (!_vinylLabelCache.isNull()) {
				p.drawPixmap(QRect(-26, -26, 52, 52), _vinylLabelCache);
			} else {
				QRadialGradient lg(QPointF(0, 0), 26.0);
				lg.setColorAt(0.0, glow2.lighter(120));
				lg.setColorAt(1.0, glow.darker(130));
				p.setBrush(lg);
				p.drawEllipse(QPointF(0, 0), 26.0, 26.0);
			}
			// Spindle hole
			p.setBrush(_skin.bg);
			p.setPen(QPen(QColor(255, 255, 255, 90), 1.0));
			p.drawEllipse(QPointF(0, 0), 4.2, 4.2);
			p.restore();

			// Stylized brushed-metal tonearm swinging in when playing
			const QPointF pivot(scCenter.x() + discR + 18.0, scCenter.y() - discR + 14.0);
			const double armTilt = _playing ? 0.34 : 0.08;
			const QPointF tip(pivot.x() - std::sin(armTilt) * 68.0, pivot.y() + std::cos(armTilt) * 68.0);
			p.setPen(QPen(QColor(245, 235, 220, 170), 2.6, Qt::SolidLine, Qt::RoundCap));
			p.drawLine(pivot, tip);
			p.setBrush(glow2);
			p.setPen(Qt::NoPen);
			p.drawEllipse(pivot, 6.0, 6.0);
		} else if (fx == u"aurora"_q) {
			// --- SILK MULTI-LAYER AURORA RIBBONS (seamless feathered curves, zero hard edges!) ---
			const QColor layerCols[3] = { glow, glow2, _skin.isLight ? glow.darker(120) : QColor(255, 255, 255) };
			const double startX = r.left() + r.width() * 0.24;
			const double spanW = r.right() - startX + 20.0;
			for (int layer = 0; layer < 3; ++layer) {
				QPainterPath wave, crest;
				const double baseY = r.height() * (0.48 + layer * 0.13);
				wave.moveTo(startX, r.bottom() + 10.0);
				for (int i = 0; i <= 32; ++i) {
					const double t = double(i) / 32.0;
					const double x = startX + t * spanW;
					const int bIdx = std::min(23, int(t * 24.0));
					const double env = std::sin(std::clamp(t * 1.15, 0.0, 1.0) * kPi * 0.65);
					const double amp = (12.0 + double(_smooth[bIdx]) * (42.0 - layer * 8.0)) * env;
					const double y = baseY
						+ std::sin(t * 5.2 + _phase * (1.1 + layer * 0.35) + layer * 1.4) * amp
						+ std::cos(t * 2.8 - _phase * 0.7) * 8.0 * env;
					wave.lineTo(x, y);
					if (i == 0) crest.moveTo(x, y);
					else crest.lineTo(x, y);
				}
				wave.lineTo(r.right() + 20.0, r.bottom() + 10.0);
				wave.closeSubpath();

				// Feather smoothly from transparent on the left into lush aurora on the right
				QLinearGradient wg(QPointF(startX, baseY - 20), QPointF(r.right(), r.bottom()));
				QColor cZero = layerCols[layer]; cZero.setAlpha(0);
				QColor cMid = layerCols[layer]; cMid.setAlpha(int((76 - layer * 16) * std::max(0.35, glowScale)));
				QColor cBot = layerCols[layer]; cBot.setAlpha(6);
				wg.setColorAt(0.0, cZero);
				wg.setColorAt(0.28, cMid);
				wg.setColorAt(1.0, cBot);
				p.setPen(Qt::NoPen);
				p.setBrush(wg);
				p.drawPath(wave);

				QLinearGradient cg(QPointF(startX, 0), QPointF(r.right(), 0));
				QColor cr0 = layerCols[layer]; cr0.setAlpha(0);
				QColor cr1 = layerCols[layer]; cr1.setAlpha(std::min(220, cMid.alpha() + 85));
				cg.setColorAt(0.0, cr0);
				cg.setColorAt(0.25, cr1);
				cg.setColorAt(1.0, cr1);
				p.setPen(QPen(QBrush(cg), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
				p.setBrush(Qt::NoBrush);
				p.drawPath(crest);
			}
		} else if (fx == u"cyber_bars"_q) {
			// --- 3D MIRROR NEON CYBER SPECTRUM + PEAK-HOLD DOTS + HUD BRACKETS ---
			const int bars = 24;
			const double bw = (fieldW - 12.0) / double(bars);
			const double midY = r.height() * 0.56;
			p.setPen(Qt::NoPen);
			for (int i = 0; i < bars; ++i) {
				const double val = std::clamp(double(_smooth[i]) + 0.08 + 0.06 * std::sin(_phase * 1.6 + i * 0.45), 0.06, 1.0);
				const double hUp = val * 62.0;
				const double hDn = hUp * 0.42;
				const double bx = fieldX + 6.0 + i * bw;
				const QColor bc = MixColor(glow2, glow, double(i) / double(bars - 1));
				QLinearGradient bg(bx, midY - hUp, bx, midY);
				bg.setColorAt(0.0, bc.lighter(135));
				bg.setColorAt(1.0, bc);
				p.setBrush(bg);
				p.drawRoundedRect(QRectF(bx, midY - hUp, std::max(2.5, bw - 3.2), hUp), 2.0, 2.0);

				QColor ref = bc; ref.setAlpha(68);
				p.setBrush(ref);
				p.drawRoundedRect(QRectF(bx, midY + 2.5, std::max(2.5, bw - 3.2), hDn), 1.5, 1.5);

				// Peak-hold glowing dot
				const double py = midY - std::max(hUp, double(_peaks[i]) * 64.0) - 5.0;
				p.setBrush(Qt::white);
				p.drawEllipse(QPointF(bx + (bw - 3.2) * 0.5, py), 1.7, 1.7);
			}
			// Horizon neon laser line
			QLinearGradient hl(fieldX, midY, r.right() - 12, midY);
			hl.setColorAt(0.0, Qt::transparent);
			hl.setColorAt(0.5, glow2);
			hl.setColorAt(1.0, glow);
			p.setPen(QPen(QBrush(hl), 1.2));
			p.drawLine(QPointF(fieldX, midY + 1.0), QPointF(r.right() - 12, midY + 1.0));
		} else if (fx == u"vu_master"_q) {
			// --- MONOLITH PRO: PRECISION STUDIO MASTERING STEREO VU / LED BAR CONSOLE ---
			const double meterX = fieldX + 12.0;
			const double meterW = std::max(120.0, fieldW - 28.0);
			const int segs = 28;
			const double segW = (meterW - (segs - 1) * 3.0) / double(segs);
			const double rowY[2] = { r.height() * 0.34, r.height() * 0.58 };
			const char *chLbl[2] = { "L", "R" };
			auto lf = font(); lf.setPixelSize(10); lf.setBold(true);
			p.setFont(lf);
			for (int ch = 0; ch < 2; ++ch) {
				float lvl = 0.0f;
				for (int k = 0; k < 12; ++k) {
					lvl += _smooth[(ch * 12 + k) % 24];
				}
				lvl = std::clamp((lvl / 12.0f) * 1.45f + (_playing ? 0.14f : 0.03f), 0.02f, 1.0f);
				const int litSegs = int(std::round(lvl * segs));
				p.setPen(_skin.sub);
				p.drawText(QRectF(meterX - 18.0, rowY[ch] - 2.0, 14.0, 22.0), Qt::AlignCenter, QString::fromLatin1(chLbl[ch]));
				p.setPen(Qt::NoPen);
				for (int s = 0; s < segs; ++s) {
					const double ratio = double(s) / double(segs - 1);
					QColor sc = (ratio < 0.65)
						? glow2
						: ((ratio < 0.86) ? glow : QColor(0xf4, 0x3f, 0x5e));
					if (s > litSegs) {
						sc = _skin.isLight ? QColor(0, 0, 0, 18) : QColor(255, 255, 255, 16);
					}
					p.setBrush(sc);
					p.drawRoundedRect(QRectF(meterX + s * (segW + 3.0), rowY[ch], segW, 18.0), 2.0, 2.0);
				}
			}
			// Precision dB scale ticks
			p.setPen(_skin.sub);
			auto df = font(); df.setPixelSize(8.5);
			p.setFont(df);
			const char *ticks[5] = { "-48dB", "-24dB", "-12dB", "-3dB", "0dB" };
			for (int t = 0; t < 5; ++t) {
				const double tx = meterX + (double(t) / 4.0) * (meterW - 28.0);
				p.drawText(QRectF(tx, r.height() * 0.77, 36.0, 14.0), Qt::AlignLeft | Qt::AlignVCenter, QString::fromLatin1(ticks[t]));
			}
		} else if (fx == u"circular"_q) {
			// --- RADIAL 24-RAY PULSE RING (Clean for Paper Minimal & Circular Mode!) ---
			const double baseR = 38.0 + (_skin.beatPulse ? double(_bassPulse) * 6.0 : 0.0);
			p.setPen(QPen(QColor(glow2.red(), glow2.green(), glow2.blue(), _skin.isLight ? 55 : 70), 1.5));
			p.setBrush(Qt::NoBrush);
			p.drawEllipse(scCenter, baseR - 4.0, baseR - 4.0);
			for (int i = 0; i < 24; ++i) {
				const double a = (double(i) / 24.0) * 2.0 * kPi + _phase * 0.25;
				const double len = 8.0 + double(_smooth[i]) * 30.0 + 4.0 * std::sin(_phase * 1.4 + i);
				const QPointF p1(scCenter.x() + std::cos(a) * baseR, scCenter.y() + std::sin(a) * baseR);
				const QPointF p2(scCenter.x() + std::cos(a) * (baseR + len), scCenter.y() + std::sin(a) * (baseR + len));
				const QColor rc = MixColor(glow2, glow, double(i) / 23.0);
				p.setPen(QPen(rc, 2.8, Qt::SolidLine, Qt::RoundCap));
				p.drawLine(p1, p2);
			}
			if (!_vinylLabelCache.isNull()) {
				p.drawPixmap(QRect(int(scCenter.x() - 26), int(scCenter.y() - 26), 52, 52), _vinylLabelCache);
			}
		} else {
			// --- SIGNATURE DOTIFY / NOTHING LIVING DOT-MATRIX METABALL SCULPTURE ---
			const double pulse = 1.0 + (_skin.beatPulse ? double(_audioEnergy) * 0.60 : 0.0);
			const double c1x = 0.34 + 0.08 * std::sin(_phase * 0.9);
			const double c1y = 0.56 + 0.10 * std::cos(_phase * 0.7);
			const double c2x = 0.68 + 0.09 * std::cos(_phase * 0.65);
			const double c2y = 0.34 + 0.11 * std::sin(_phase * 0.85);
			const double c3x = 0.58 + 0.10 * std::sin(_phase * 1.15 + 1.4);
			const double c3y = 0.68 + 0.09 * std::cos(_phase * 0.95 + 0.8);

			constexpr int cols = 34;
			constexpr int rows = 18;
			const double stepX = fieldW / double(cols);
			const double stepY = fieldH / double(rows);

			p.setPen(Qt::NoPen);
			for (int gy = 0; gy < rows; ++gy) {
				const double ny = (gy + 0.5) / double(rows);
				for (int gx = 0; gx < cols; ++gx) {
					const double nx = (gx + 0.5) / double(cols);
					const double d1 = (nx - c1x) * (nx - c1x) * 1.4 + (ny - c1y) * (ny - c1y);
					const double d2 = (nx - c2x) * (nx - c2x) * 1.4 + (ny - c2y) * (ny - c2y);
					const double d3 = (nx - c3x) * (nx - c3x) * 1.6 + (ny - c3y) * (ny - c3y);

					const double f = (0.048 * pulse) / (d1 + 0.018)
						+ (0.052 * pulse) / (d2 + 0.018)
						+ (0.036 * pulse) / (d3 + 0.022);

					if (f < 1.18) continue;
					const double strength = std::clamp((f - 1.18) / 2.2, 0.0, 1.0);
					const double dotR = 1.05 + strength * 2.15;
					const int alpha = int(42 + strength * 213);
					QColor coreCol = _skin.isLight ? _skin.fg : QColor(255, 255, 255);
					QColor dc = (strength > 0.55)
						? QColor(coreCol.red(), coreCol.green(), coreCol.blue(), alpha)
						: QColor(
							std::clamp((coreCol.red() * 2 + glow.red()) / 3, 0, 255),
							std::clamp((coreCol.green() * 2 + glow.green()) / 3, 0, 255),
							std::clamp((coreCol.blue() * 2 + glow.blue()) / 3, 0, 255),
							alpha);
					p.setBrush(dc);
					p.drawEllipse(QPointF(fieldX + (gx + 0.5) * stepX, fieldY + (gy + 0.5) * stepY), dotR, dotR);
				}
			}
		}
		p.restore();

		// Outer subtle frame / cyber HUD corner brackets
		if (_skin.themeId == u"cyber_synth"_q) {
			p.setPen(QPen(QColor(glow2.red(), glow2.green(), glow2.blue(), 145), 1.5));
			const double cl = 14.0;
			p.drawLine(QPointF(r.left() + 1, r.top() + cl), QPointF(r.left() + 1, r.top() + 1));
			p.drawLine(QPointF(r.left() + 1, r.top() + 1), QPointF(r.left() + cl, r.top() + 1));
			p.drawLine(QPointF(r.right() - cl, r.bottom() - 1), QPointF(r.right() - 1, r.bottom() - 1));
			p.drawLine(QPointF(r.right() - 1, r.bottom() - cl), QPointF(r.right() - 1, r.bottom() - 1));
		} else if (_skin.themeId == u"liquid_glass"_q || _skin.isLight) {
			p.setBrush(Qt::NoBrush);
			p.setPen(QPen(_skin.isLight ? QColor(0, 0, 0, 20) : QColor(255, 255, 255, 36), 1.0));
			p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), rad, rad);
		}

		// 3. Time-aware Bold Editorial Typography
		const int hr = QTime::currentTime().hour();
		QString greet = u"Добрый вечер,"_q;
		if (hr < 6) greet = u"Доброй ночи,"_q;
		else if (hr < 12) greet = u"Доброе утро,"_q;
		else if (hr < 18) greet = u"Добрый день,"_q;

		auto hf = font();
		hf.setPixelSize(29);
		hf.setBold(true);
		hf.setLetterSpacing(QFont::AbsoluteSpacing, -0.5);
		p.setFont(hf);
		p.setPen(_skin.fg.isValid() ? _skin.fg : Qt::white);
		p.drawText(QRectF(22, 16, r.width() * 0.58, 36), Qt::AlignLeft | Qt::AlignVCenter, greet);

		const QString line2a = u"это для "_q;
		const QString line2b = u"тебя"_q;
		const int w2a = QFontMetrics(hf).horizontalAdvance(line2a);
		p.setPen(_skin.fg.isValid() ? _skin.fg : Qt::white);
		p.drawText(QRectF(22, 50, w2a + 6, 36), Qt::AlignLeft | Qt::AlignVCenter, line2a);
		p.setPen((_skin.themeId == u"cyber_synth"_q || _skin.themeId == u"vinyl_studio"_q || _skin.themeId == u"paper_minimal"_q)
			? glow2
			: (_skin.sub.isValid() ? _skin.sub : QColor(0x90, 0x95, 0xa6)));
		p.drawText(QRectF(22 + w2a, 50, 220, 36), Qt::AlignLeft | Qt::AlignVCenter, line2b);

		auto sf = font();
		sf.setPixelSize(12.5);
		sf.setWeight(QFont::Medium);
		p.setFont(sf);
		p.setPen(_skin.sub.isValid() ? _skin.sub : QColor(0x94, 0x99, 0xab));
		const QString sub = _title.isEmpty()
			? u"Мой вкус · персональная волна и живой поиск"_q
			: (_playing ? u"Сейчас играет: %1 — %2"_q.arg(_artist, _title) : u"На паузе: %1 — %2"_q.arg(_artist, _title));
		p.drawText(QRectF(22, 92, r.width() * 0.54, 22), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(sf).elidedText(sub, Qt::ElideRight, int(r.width() * 0.54)));
	}

private:
	Fn<void()> _onListen;
	Fn<void(QWidget*)> _onTune;
	QPushButton *_listenBtn = nullptr;
	VectorIconButton *_tuneBtn = nullptr;
	SkinColors _skin;
	QImage _cover;
	QImage _blurredBackdrop;
	QPixmap _vinylLabelCache;
	QColor _ambient;
	QString _title;
	QString _artist;
	QString _badge;
	QColor _badgeColor;
	std::array<float, 24> _smooth{};
	std::array<float, 24> _peaks{};
	float _audioEnergy = 0.0f;
	float _bassPulse = 0.0f;
	double _phase = 0.0;
	double _vinylAngle = 0.0;
	double _vinylSpeed = 0.0;
	bool _playing = false;
};

// ============================================================================
// Theme-Adaptive Vibe Card (Halftone Dots / Sliding Vinyl Sleeve / Liquid Glass / Cyber HUD / Paper)
// ============================================================================
class VibeMosaicCard final : public QWidget {
public:
	VibeMosaicCard(
			const QString &title,
			const QString &subtitle,
			QColor c1,
			QColor c2,
			QColor c3,
			Fn<void()> onClick,
			QWidget *parent = nullptr)
	: QWidget(parent)
	, _title(title)
	, _subtitle(subtitle)
	, _c1(c1)
	, _c2(c2)
	, _c3(c3)
	, _onClick(std::move(onClick)) {
		setCursor(Qt::PointingHandCursor);
		setFixedHeight(148);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	}

	void setSkin(const SkinColors &c) {
		const bool needRebuild = (_skin.themeId != c.themeId || _skin.isLight != c.isLight);
		_skin = c;
		if (needRebuild) rebuildMosaic();
		update();
	}

	void setSubtitle(const QString &s) {
		if (_subtitle != s) { _subtitle = s; update(); }
	}

	void setMosaicImages(const std::vector<QImage> &imgs) {
		_imgs = imgs;
		rebuildMosaic();
		update();
	}

	void stepAnimation() {
		const float target = _hovered ? 1.0f : 0.0f;
		const float next = _hoverT + (target - _hoverT) * 0.24f;
		if (_hovered && _skin.hoverShimmer) {
			_shimmerPhase += 0.075;
			update();
		}
		if (std::abs(next - _hoverT) > 0.004f) {
			_hoverT = next;
			update();
		} else if (_hoverT != target) {
			_hoverT = target;
			update();
		}
	}

protected:
	void enterEvent(QEnterEvent *) override { _hovered = true; _shimmerPhase = 0.0; update(); }
	void leaveEvent(QEvent *) override { _hovered = false; update(); }
	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && _onClick) _onClick();
	}

	void paintEvent(QPaintEvent *) override {
		if (_mosaicCache.isNull()) rebuildMosaic();

		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		const bool isVinyl = (_skin.themeId == u"vinyl_studio"_q);
		const bool isCyber = (_skin.themeId == u"cyber_synth"_q);
		const bool isGlass = (_skin.themeId == u"liquid_glass"_q || _skin.themeId == u"aurora_mist"_q);
		const double rad = isCyber ? std::min(7.0, double(_skin.radius)) : std::clamp(double(_skin.radius) - 2.0, 6.0, 18.0);

		const double sleeveW = isVinyl ? (width() - 18.0 * _hoverT) : double(width());
		const QRectF artR(0, 2.0 - _hoverT * 2.0, sleeveW, 98);

		// Vinyl Studio special animation: spinning black vinyl disc slides smoothly out from the right of the sleeve!
		if (isVinyl && _hoverT > 0.02f) {
			const double dr = 42.0;
			const QPointF dc(artR.right() - 12.0 + _hoverT * 10.0, artR.center().y());
			p.save();
			p.setPen(QPen(QColor(255, 235, 200, 45), 1.0));
			p.setBrush(QColor(0x12, 0x10, 0x0f));
			p.drawEllipse(dc, dr, dr);
			p.setPen(QPen(QColor(255, 255, 255, 24), 0.7));
			p.setBrush(Qt::NoBrush);
			p.drawEllipse(dc, dr - 8.0, dr - 8.0);
			p.drawEllipse(dc, dr - 16.0, dr - 16.0);
			p.setPen(Qt::NoPen);
			p.setBrush(_skin.accent);
			p.drawEllipse(dc, 14.0, 14.0);
			p.setBrush(_skin.bg);
			p.drawEllipse(dc, 3.0, 3.0);
			p.restore();
		}

		QPainterPath clip;
		clip.addRoundedRect(artR, rad, rad);
		p.save();
		p.setClipPath(clip);
		p.fillRect(artR, _skin.isLight ? QColor(0xe8, 0xea, 0xf0) : QColor(0x0c, 0x0d, 0x12));

		const double zoom = 1.0 + _hoverT * 0.06;
		const QRectF drawR(
			artR.center().x() - artR.width() * 0.5 * zoom,
			artR.center().y() - artR.height() * 0.5 * zoom,
			artR.width() * zoom,
			artR.height() * zoom);
		p.drawPixmap(drawR.toRect(), _mosaicCache);

		// Glass specular sheen & bottom scrim
		QLinearGradient scrim(artR.topLeft(), artR.bottomLeft());
		scrim.setColorAt(0.0, QColor(255, 255, 255, int((isGlass ? 36 : 12) + _hoverT * 22)));
		scrim.setColorAt(0.55, Qt::transparent);
		scrim.setColorAt(1.0, QColor(0, 0, 0, _skin.isLight ? 72 : 125));
		p.fillRect(artR, scrim);

		// Diagonal hover shimmer sweep across card!
		if (_skin.hoverShimmer && _hoverT > 0.05f) {
			const double sx = artR.left() - 50.0 + std::fmod(_shimmerPhase * 85.0, artR.width() + 120.0);
			QLinearGradient sh(sx - 28, artR.top(), sx + 28, artR.bottom());
			sh.setColorAt(0.0, Qt::transparent);
			sh.setColorAt(0.5, QColor(255, 255, 255, int(48 * _hoverT)));
			sh.setColorAt(1.0, Qt::transparent);
			p.fillRect(artR, sh);
		}
		p.restore();

		// Theme-specific card frame
		p.setBrush(Qt::NoBrush);
		if (isCyber) {
			QColor nc = _skin.accent; nc.setAlpha(int(65 + _hoverT * 175));
			p.setPen(QPen(nc, 1.2));
			p.drawRoundedRect(artR.adjusted(0.5, 0.5, -0.5, -0.5), rad, rad);
		} else {
			QColor rim = _skin.isLight ? QColor(0, 0, 0, int(18 + _hoverT * 34)) : QColor(255, 255, 255, int((isGlass ? 42 : 22) + _hoverT * 78));
			p.setPen(QPen(rim, 1.0));
			p.drawRoundedRect(artR.adjusted(0.5, 0.5, -0.5, -0.5), rad, rad);
		}

		// Smoothly rising Play circle on hover
		if (_hoverT > 0.04f) {
			const double pr = 15.0;
			const QPointF pc(artR.right() - 22.0, artR.bottom() - 22.0 + (1.0 - _hoverT) * 6.0);
			const QColor pBg = (_skin.themeId == u"obsidian_dot"_q && !_skin.isLight) ? Qt::white : _skin.accent;
			const QColor pFg = (ColorLum(pBg) > 0.55) ? QColor(0x07, 0x07, 0x09) : Qt::white;
			p.setOpacity(_hoverT);
			p.setPen(Qt::NoPen);
			p.setBrush(pBg);
			p.drawEllipse(pc, pr, pr);
			DrawGlyph(p, Glyph::Play, QRectF(pc.x() - 9, pc.y() - 9, 18, 18), pFg);
			p.setOpacity(1.0);
		}

		auto tf = font();
		tf.setPixelSize(13.5);
		tf.setBold(true);
		p.setFont(tf);
		p.setPen(_skin.fg.isValid() ? _skin.fg : Qt::white);
		p.drawText(QRectF(2, 106, width() - 4, 19), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(tf).elidedText(_title, Qt::ElideRight, width() - 4));

		auto sf = font();
		sf.setPixelSize(11);
		p.setFont(sf);
		p.setPen(_skin.sub.isValid() ? _skin.sub : QColor(0x88, 0x8d, 0x9c));
		p.drawText(QRectF(2, 126, width() - 4, 18), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(sf).elidedText(_subtitle, Qt::ElideRight, width() - 4));
	}

private:
	void rebuildMosaic() {
		constexpr int W = 216;
		constexpr int H = 104;
		QImage src(W, H, QImage::Format_RGB32);
		QPainter sp(&src);
		const int stripW = W / 3;
		const QColor cols[3] = { _c1, _c2, _c3 };
		for (int i = 0; i < 3; ++i) {
			const QRect sr(i * stripW, 0, (i == 2 ? W - i * stripW : stripW), H);
			if (i < int(_imgs.size()) && !_imgs[i].isNull()) {
				const QImage sc = _imgs[i].scaled(sr.size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
				sp.drawImage(sr, sc, QRect((sc.width() - sr.width()) / 2, (sc.height() - sr.height()) / 2, sr.width(), sr.height()));
			} else {
				QLinearGradient g(sr.topLeft(), sr.bottomRight());
				g.setColorAt(0.0, cols[i].lighter(120));
				g.setColorAt(0.55, cols[i].darker(145));
				g.setColorAt(1.0, QColor(0x10, 0x11, 0x16));
				sp.fillRect(sr, g);
				QRadialGradient orb(sr.center() + QPoint((i - 1) * 8, (i % 2 ? -10 : 12)), sr.width() * 0.85);
				orb.setColorAt(0.0, cols[i].lighter(165));
				orb.setColorAt(1.0, Qt::transparent);
				sp.fillRect(sr, orb);
			}
		}
		sp.end();

		// Obsidian Dot uses signature LED halftone dots; other themes render full-bleed stylized art!
		if (_skin.themeId != u"obsidian_dot"_q && !_skin.themeId.isEmpty()) {
			QImage out = src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
			QPainter dp(&out);
			if (_skin.themeId == u"cyber_synth"_q) {
				dp.setPen(QColor(0, 0, 0, 55));
				for (int y = 0; y < H; y += 3) dp.drawLine(0, y, W, y);
			} else if (_skin.themeId == u"vinyl_studio"_q) {
				QRadialGradient vig(QPointF(W * 0.5, H * 0.5), W * 0.65);
				vig.setColorAt(0.4, Qt::transparent);
				vig.setColorAt(1.0, QColor(20, 12, 6, 130));
				dp.fillRect(out.rect(), vig);
			}
			_mosaicCache = QPixmap::fromImage(out);
			return;
		}

		QImage out(W, H, QImage::Format_ARGB32_Premultiplied);
		out.fill(QColor(0x09, 0x09, 0x0d));
		QPainter dp(&out);
		dp.setRenderHint(QPainter::Antialiasing, true);
		dp.setPen(Qt::NoPen);

		constexpr int step = 6;
		for (int y = step / 2; y < H; y += step) {
			for (int x = step / 2; x < W; x += step) {
				const QColor c(src.pixel(x, y));
				const double lum = (0.299 * c.red() + 0.587 * c.green() + 0.114 * c.blue()) / 255.0;
				const double r = 0.75 + lum * 2.15;
				dp.setBrush(c.lighter(int(108 + lum * 35)));
				dp.drawEllipse(QPointF(x, y), r, r);
			}
		}
		_mosaicCache = QPixmap::fromImage(out);
	}

	SkinColors _skin;
	QString _title;
	QString _subtitle;
	QColor _c1, _c2, _c3;
	Fn<void()> _onClick;
	std::vector<QImage> _imgs;
	QPixmap _mosaicCache;
	bool _hovered = false;
	float _hoverT = 0.0f;
	double _shimmerPhase = 0.0;
};

// ============================================================================
// Theme-Adaptive Floating Bottom Player Dock (Glass / Vinyl Console / Cyber Neon / Paper)
// ============================================================================
class GlassDockBar final : public QWidget {
public:
	explicit GlassDockBar(QWidget *parent = nullptr) : QWidget(parent) {
		setFixedHeight(72);
	}

	void setSkin(const SkinColors &c) { _skin = c; update(); }

	void setBackdrop(const QImage &blurred, const QColor &tint) {
		_blurred = blurred;
		_tint = tint;
		update();
	}

	void stepFx(double phase, float bass) {
		_phase = phase;
		_bass = _bass * 0.75f + bass * 0.25f;
		if ((_skin.beatPulse && _bass > 0.03f) || _skin.themeId == u"cyber_synth"_q || _skin.hoverShimmer) {
			update();
		}
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		const QRectF r = (_skin.dockStyle == u"floating"_q)
			? QRectF(rect()).adjusted(14.5, 2.5, -14.5, -2.5)
			: QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
		const double rad = (_skin.dockStyle == u"monolith"_q || _skin.themeId == u"cyber_synth"_q || _skin.themeId == u"monolith_pro"_q)
			? std::min(10.0, double(_skin.radius))
			: (_skin.dockStyle == u"floating"_q ? 26.0 : std::clamp(double(_skin.radius) + 4.0, 8.0, 24.0));
		const double glowScale = (_skin.dockStyle == u"monolith"_q) ? (_skin.glowPct / 220.0) : (_skin.glowPct / 100.0);
		const double blurOp = (_skin.dockStyle == u"monolith"_q) ? 0.0 : ((_skin.blurPct / 100.0) * (_skin.isLight ? 0.16 : 0.42));
		const QColor activeTint = (_skin.dynamicCoverColor && _tint.isValid()) ? _tint : _skin.accent;

		QPainterPath path;
		path.addRoundedRect(r, rad, rad);
		p.save();
		p.setClipPath(path);
		p.fillRect(r, _skin.dockBg.isValid() ? _skin.dockBg : QColor(0x11, 0x12, 0x18, 240));

		if (!_blurred.isNull() && blurOp > 0.01) {
			p.setOpacity(blurOp);
			p.drawImage(r, _blurred);
			p.setOpacity(1.0);
		}
		if (activeTint.isValid() && glowScale > 0.01) {
			const int alpha = int((( _skin.isLight ? 24 : 46 ) + (_skin.beatPulse ? _bass * 48.0 : 0.0)) * glowScale);
			QLinearGradient g(r.topLeft(), r.topRight());
			QColor t = activeTint; t.setAlpha(std::min(130, alpha));
			QColor mid = _skin.dockBg.isValid() ? _skin.dockBg : QColor(14, 15, 22, 185);
			mid.setAlpha(_skin.isLight ? 195 : 170);
			g.setColorAt(0.0, t);
			g.setColorAt(0.45, mid);
			g.setColorAt(1.0, mid);
			p.fillRect(r, g);
		}
		// Top specular glass highlight
		if (!_skin.isLight) {
			QLinearGradient shine(r.topLeft(), QPointF(r.left(), r.top() + 26));
			shine.setColorAt(0.0, QColor(255, 255, 255, _skin.themeId == u"liquid_glass"_q ? 44 : 22));
			shine.setColorAt(1.0, Qt::transparent);
			p.fillRect(QRectF(r.left(), r.top(), r.width(), 26), shine);
		}
		// Cyber / Shimmer travelling highlight pulse along top rim
		if (_skin.themeId == u"cyber_synth"_q || (_skin.hoverShimmer && _skin.themeId == u"liquid_glass"_q)) {
			const double sx = r.left() + std::fmod(_phase * 48.0, r.width() + 180.0) - 90.0;
			QLinearGradient lg(sx - 70, r.top(), sx + 70, r.top());
			QColor sc = (_skin.themeId == u"cyber_synth"_q) ? _skin.accent : QColor(255, 255, 255);
			sc.setAlpha(_skin.themeId == u"cyber_synth"_q ? 170 : 75);
			lg.setColorAt(0.0, Qt::transparent);
			lg.setColorAt(0.5, sc);
			lg.setColorAt(1.0, Qt::transparent);
			p.setPen(QPen(QBrush(lg), 1.6));
			p.drawLine(QPointF(r.left() + rad, r.top() + 0.8), QPointF(r.right() - rad, r.top() + 0.8));
		}
		p.restore();

		p.setBrush(Qt::NoBrush);
		QColor borderCol = (_skin.themeId == u"cyber_synth"_q)
			? QColor(_skin.accent.red(), _skin.accent.green(), _skin.accent.blue(), int(95 + (_skin.beatPulse ? _bass * 110 : 0)))
			: (_skin.isLight ? QColor(0, 0, 0, 26) : QColor(255, 255, 255, int((_skin.themeId == u"liquid_glass"_q ? 48 : 26) + (_skin.beatPulse ? _bass * 45 : 0))));
		p.setPen(QPen(borderCol, 1.0));
		p.drawRoundedRect(r, rad, rad);
	}

private:
	SkinColors _skin;
	QImage _blurred;
	QColor _tint;
	double _phase = 0.0;
	float _bass = 0.0f;
};

// ============================================================================
// Miniature Interactive Theme Preview Card (for Appearance & Customization Tab)
// ============================================================================
class ThemePreviewCard final : public QPushButton {
public:
	ThemePreviewCard(const QString &themeId, const QString &name, const QString &desc, QWidget *parent = nullptr)
	: QPushButton(parent)
	, _themeId(themeId)
	, _name(name)
	, _desc(desc) {
		setCheckable(true);
		setCursor(Qt::PointingHandCursor);
		setFixedHeight(112);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		setStyleSheet(u"QPushButton { background: transparent; border: none; }"_q);
	}

	[[nodiscard]] QString themeId() const { return _themeId; }

protected:
	void enterEvent(QEnterEvent *) override { _hovered = true; update(); }
	void leaveEvent(QEvent *) override { _hovered = false; update(); }

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const SkinColors pal = BaseThemePalette(_themeId);
		const QRectF r = QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5);
		const bool sel = isChecked();
		const double rad = (_themeId == u"cyber_synth"_q) ? 8.0 : 13.0;

		QPainterPath clip;
		clip.addRoundedRect(r, rad, rad);
		p.save();
		p.setClipPath(clip);
		p.fillRect(r, pal.bg);

		// Miniature theme-signature artwork in upper 66px
		const QRectF art(r.left(), r.top(), r.width(), 64);
		if (_themeId == u"obsidian_dot"_q) {
			p.setPen(Qt::NoPen);
			for (int gy = 0; gy < 7; ++gy) {
				for (int gx = 0; gx < 14; ++gx) {
					const double dx = (gx - 9.5) / 4.2;
					const double dy = (gy - 3.0) / 2.6;
					const double d = dx * dx + dy * dy;
					if (d > 1.5) continue;
					const double s = std::clamp(1.2 - d * 0.65, 0.2, 1.0);
					p.setBrush(QColor(255, 255, 255, int(60 + s * 190)));
					p.drawEllipse(QPointF(art.left() + 14 + gx * 12, art.top() + 10 + gy * 7.5), 1.0 + s * 1.5, 1.0 + s * 1.5);
				}
			}
		} else if (_themeId == u"liquid_glass"_q || _themeId == u"aurora_mist"_q) {
			QRadialGradient g1(QPointF(art.left() + art.width() * 0.3, art.top() + 26), 65);
			g1.setColorAt(0.0, QColor(pal.accent.red(), pal.accent.green(), pal.accent.blue(), 155));
			g1.setColorAt(1.0, Qt::transparent);
			p.fillRect(art, g1);
			QRadialGradient g2(QPointF(art.left() + art.width() * 0.78, art.top() + 34), 60);
			g2.setColorAt(0.0, QColor(pal.accent2.red(), pal.accent2.green(), pal.accent2.blue(), 150));
			g2.setColorAt(1.0, Qt::transparent);
			p.fillRect(art, g2);
			// Frosted glass mini card inside
			p.setBrush(QColor(255, 255, 255, 26));
			p.setPen(QPen(QColor(255, 255, 255, 75), 0.9));
			p.drawRoundedRect(QRectF(art.left() + 12, art.top() + 14, art.width() - 24, 34), 9, 9);
		} else if (_themeId == u"vinyl_studio"_q) {
			const QPointF vc(art.right() - 36, art.top() + 33);
			p.setBrush(QColor(0x16, 0x13, 0x11));
			p.setPen(QPen(QColor(245, 158, 11, 130), 1.0));
			p.drawEllipse(vc, 22, 22);
			p.setPen(QPen(QColor(255, 255, 255, 32), 0.7));
			p.drawEllipse(vc, 15, 15);
			p.setPen(Qt::NoPen);
			p.setBrush(pal.accent);
			p.drawEllipse(vc, 8, 8);
			p.setBrush(pal.bg);
			p.drawEllipse(vc, 2.2, 2.2);
		} else if (_themeId == u"cyber_synth"_q) {
			p.setPen(QPen(QColor(pal.accent.red(), pal.accent.green(), pal.accent.blue(), 75), 0.7));
			for (int i = 0; i < 5; ++i) p.drawLine(QPointF(art.left(), art.top() + 38 + i * 6), QPointF(art.right(), art.top() + 38 + i * 6));
			p.setPen(Qt::NoPen);
			for (int b = 0; b < 10; ++b) {
				const double bh = 8.0 + ((b * 7 + 3) % 19);
				p.setBrush(MixColor(pal.accent, pal.accent2, double(b) / 9.0));
				p.drawRoundedRect(QRectF(art.right() - 88 + b * 7.5, 48 - bh, 4.5, bh), 1.5, 1.5);
			}
		} else if (_themeId == u"midnight_velvet"_q) {
			QRadialGradient vg(QPointF(art.right() - 28, art.top() + 26), 68);
			vg.setColorAt(0.0, QColor(pal.accent.red(), pal.accent.green(), pal.accent.blue(), 130));
			vg.setColorAt(0.55, QColor(pal.accent2.red(), pal.accent2.green(), pal.accent2.blue(), 70));
			vg.setColorAt(1.0, Qt::transparent);
			p.fillRect(art, vg);
			p.setBrush(QColor(0x16, 0x0d, 0x14));
			p.setPen(QPen(pal.accent, 1.1));
			p.drawEllipse(QPointF(art.right() - 34, art.top() + 32), 18, 18);
			p.setPen(Qt::NoPen);
			p.setBrush(pal.accent);
			p.drawEllipse(QPointF(art.right() - 34, art.top() + 32), 6, 6);
		} else if (_themeId == u"nordic_frost"_q || _themeId == u"solaris_sunset"_q) {
			QRadialGradient g1(QPointF(art.left() + art.width() * 0.3, art.top() + 24), 68);
			g1.setColorAt(0.0, QColor(pal.accent.red(), pal.accent.green(), pal.accent.blue(), 155));
			g1.setColorAt(1.0, Qt::transparent);
			p.fillRect(art, g1);
			QRadialGradient g2(QPointF(art.left() + art.width() * 0.78, art.top() + 36), 62);
			g2.setColorAt(0.0, QColor(pal.accent2.red(), pal.accent2.green(), pal.accent2.blue(), 145));
			g2.setColorAt(1.0, Qt::transparent);
			p.fillRect(art, g2);
			p.setBrush(QColor(255, 255, 255, 24));
			p.setPen(QPen(QColor(255, 255, 255, 80), 0.8));
			p.drawRoundedRect(QRectF(art.left() + 12, art.top() + 16, art.width() - 24, 30), 8, 8);
		} else if (_themeId == u"monolith_pro"_q) {
			p.setPen(Qt::NoPen);
			for (int s = 0; s < 14; ++s) {
				QColor sc = (s < 9) ? pal.accent2 : ((s < 12) ? pal.accent : QColor(0xf4, 0x3f, 0x5e));
				p.setBrush(s < 11 ? sc : QColor(255, 255, 255, 22));
				p.drawRoundedRect(QRectF(art.left() + 14 + s * 10, art.top() + 20, 7, 10), 1.5, 1.5);
				p.setBrush(s < 9 ? sc : QColor(255, 255, 255, 22));
				p.drawRoundedRect(QRectF(art.left() + 14 + s * 10, art.top() + 34, 7, 10), 1.5, 1.5);
			}
		} else if (_themeId == u"paper_minimal"_q) {
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0, 0, 0, 20));
			for (int y = 10; y < 58; y += 12) for (int x = 12; x < int(art.width()) - 8; x += 12) p.drawEllipse(QPointF(x, y), 0.9, 0.9);
			p.setPen(QPen(pal.accent, 2.0));
			p.setBrush(Qt::NoBrush);
			p.drawEllipse(QPointF(art.right() - 34, art.top() + 32), 16, 16);
		}

		// Footer label band
		p.fillRect(QRectF(r.left(), r.top() + 64, r.width(), r.height() - 64),
			pal.isLight ? QColor(255, 255, 255, 235) : QColor(0, 0, 0, 95));
		auto tf = font(); tf.setPixelSize(12.5); tf.setBold(true);
		p.setFont(tf);
		p.setPen(pal.fg);
		p.drawText(QRectF(r.left() + 10, r.top() + 68, r.width() - 28, 18), Qt::AlignLeft | Qt::AlignVCenter, _name);

		auto sf = font(); sf.setPixelSize(10);
		p.setFont(sf);
		p.setPen(pal.sub);
		p.drawText(QRectF(r.left() + 10, r.top() + 86, r.width() - 18, 16), Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(sf).elidedText(_desc, Qt::ElideRight, int(r.width() - 18)));

		if (sel) {
			p.setPen(Qt::NoPen);
			p.setBrush(pal.accent);
			p.drawEllipse(QPointF(r.right() - 15, r.top() + 15), 7.5, 7.5);
			p.setPen(QPen((ColorLum(pal.accent) > 0.55) ? QColor(0x07, 0x07, 0x09) : Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			p.drawLine(QPointF(r.right() - 18.2, r.top() + 15.0), QPointF(r.right() - 15.8, r.top() + 17.5));
			p.drawLine(QPointF(r.right() - 15.8, r.top() + 17.5), QPointF(r.right() - 11.8, r.top() + 12.6));
		}
		p.restore();

		p.setBrush(Qt::NoBrush);
		QColor br = sel ? pal.accent : (_hovered ? pal.fg : pal.border);
		if (!sel) br.setAlpha(_hovered ? 120 : 85);
		p.setPen(QPen(br, sel ? 2.0 : 1.0));
		p.drawRoundedRect(r, rad, rad);
	}

private:
	QString _themeId;
	QString _name;
	QString _desc;
	bool _hovered = false;
};

// ============================================================================
// Live Preview of Telegram's Top Player Bar (uses exact same PaintTopBarVisualization!)
// ============================================================================
class TopBarPreviewWidget final : public QWidget {
public:
	explicit TopBarPreviewWidget(QWidget *parent = nullptr) : QWidget(parent) {
		setFixedHeight(40);
		_demoSpec.fill(0.25f);
	}

	void setLiveData(double phase, const std::array<float, 24> &spec, bool hasRealAudio, const QColor &coverAccent) {
		_phase = phase;
		_coverAccent = coverAccent;
		if (hasRealAudio) {
			_demoSpec = spec;
		} else {
			for (int i = 0; i < 24; ++i) {
				_demoSpec[i] = float(0.22 + 0.55 * (0.5 + 0.5 * std::sin(phase * 1.6 + i * 0.48))
					* (0.65 + 0.35 * std::cos(phase * 0.9 - i * 0.22)));
			}
		}
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const QRect r = rect();
		QPainterPath clip;
		clip.addRoundedRect(QRectF(r), 10, 10);
		p.setClipPath(clip);
		const double prog = 0.25 + 0.50 * (0.5 + 0.5 * std::sin(_phase * 0.18));
		const SkinColors c = ResolveSkinColors(Current().theme, _coverAccent);
		PaintTopBarVisualization(p, r, prog, true, false, _phase, _demoSpec, c.rail, _coverAccent);

		// Mock Telegram top-bar transport + title so user sees exact real-world legibility!
		const QColor fg = c.isLight ? QColor(0x11, 0x13, 0x1a) : Qt::white;
		DrawGlyph(p, Glyph::Prev, QRectF(10, 10, 18, 18), fg);
		DrawGlyph(p, Glyph::Pause, QRectF(32, 10, 18, 18), fg);
		DrawGlyph(p, Glyph::Next, QRectF(54, 10, 18, 18), fg);
		auto f = font(); f.setPixelSize(12); f.setBold(true);
		p.setFont(f);
		p.setPen(fg);
		p.drawText(QRectF(82, 0, width() - 150, height() - 3), Qt::AlignLeft | Qt::AlignVCenter,
			u"ONDA ANDAR – one way ticket  [SC]"_q);
		f.setBold(false); f.setPixelSize(11);
		p.setFont(f);
		p.setPen(c.sub);
		p.drawText(QRectF(width() - 62, 0, 50, height() - 3), Qt::AlignRight | Qt::AlignVCenter, u"01:12"_q);
	}

private:
	double _phase = 0.0;
	QColor _coverAccent;
	std::array<float, 24> _demoSpec{};
};

// ============================================================================
// Segmented Spotify/macOS-style Storage Bar for Music Cache & Offline Likes
// ============================================================================
class CacheStorageBar final : public QWidget {
public:
	explicit CacheStorageBar(QWidget *parent = nullptr) : QWidget(parent) {
		setFixedHeight(14);
	}

	void setStats(const CacheStats &st, int maxAudioMb, bool isLight) {
		_stats = st;
		_maxAudioMb = maxAudioMb;
		_isLight = isLight;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const QRectF r = QRectF(rect()).adjusted(0.5, 2.0, -0.5, -2.0);
		const double rad = r.height() * 0.5;

		QPainterPath clip;
		clip.addRoundedRect(r, rad, rad);
		p.setClipPath(clip);
		p.fillRect(r, _isLight ? QColor(0, 0, 0, 22) : QColor(255, 255, 255, 22));

		const qint64 limitBytes = (_maxAudioMb > 0) ? (qint64(_maxAudioMb) * 1024LL * 1024LL) : 0;
		const qint64 total = _stats.totalCacheBytes();
		const qint64 denom = std::max<qint64>({
			limitBytes,
			qint64(double(total) * 1.12),
			64LL * 1024LL * 1024LL
		});

		auto drawSeg = [&](double &x, qint64 bytes, const QColor &col) {
			if (bytes <= 0 || denom <= 0) return;
			const double w = std::max(4.0, r.width() * (double(bytes) / double(denom)));
			const double clamped = std::min(w, r.right() - x);
			if (clamped <= 0.5) return;
			p.fillRect(QRectF(x, r.top(), clamped, r.height()), col);
			x += clamped + 1.5;
		};

		double x = r.left();
		drawSeg(x, _stats.audioBytes, QColor(0x38, 0xbd, 0xf8));        // Cyan-blue: streaming audio
		drawSeg(x, _stats.coversBytes, QColor(0xa7, 0x8b, 0xfa));       // Violet: covers
		drawSeg(x, _stats.offlineLikesBytes, QColor(0x4a, 0xde, 0x80)); // Green: offline likes

		// Subtle vertical marker for audio cache limit if configured
		if (limitBytes > 0 && limitBytes < denom) {
			const double lx = r.left() + r.width() * (double(limitBytes) / double(denom));
			p.setPen(QPen(_isLight ? QColor(0, 0, 0, 120) : QColor(255, 255, 255, 160), 1.5));
			p.drawLine(QPointF(lx, r.top()), QPointF(lx, r.bottom()));
		}
	}

private:
	CacheStats _stats;
	int _maxAudioMb = 512;
	bool _isLight = false;
};

struct TelegramTrackRef {
	DocumentData *doc = nullptr;
	FullMsgId fullId;
	QString title;
	QString artist;
	int durationSec = 0;
};

struct CatalogTrackRef {
	TrackSource source = TrackSource::WebLink; // SoundCloud, YandexMusic, WebLink (Deezer)
	QString id;
	QString title;
	QString artist;
	QString artistId;
	QString album;
	int durationSec = 0;
	QString previewUrl;
	QString coverUrl;
	QString externalUrl;
	QString trackAuthorization; // SoundCloud v2 media stream auth token
};

class LeftClickPlayFilter final : public QObject {
public:
	LeftClickPlayFilter(QListWidget *list, Fn<void()> onPlay, Fn<void(int)> onToggleLike = nullptr)
	: QObject(list)
	, _list(list)
	, _onPlay(std::move(onPlay))
	, _onToggleLike(std::move(onToggleLike)) {
		if (_list && _list->viewport()) {
			_list->viewport()->installEventFilter(this);
		}
	}

protected:
	bool eventFilter(QObject *watched, QEvent *ev) override {
		if (_list && watched == _list->viewport() && ev->type() == QEvent::MouseButtonRelease) {
			auto *me = static_cast<QMouseEvent*>(ev);
			if (me->button() == Qt::LeftButton) {
				const auto idx = _list->indexAt(me->pos());
				if (idx.isValid()) {
					if (_onToggleLike) {
						const QRect heartR = TrackRowDelegate::HeartHitRect(_list->visualRect(idx));
						if (heartR.adjusted(-4, -4, 4, 4).contains(me->pos())) {
							_onToggleLike(idx.row());
							return true;
						}
					}
					_list->setCurrentIndex(idx);
					if (_onPlay) _onPlay();
				}
			}
		}
		return QObject::eventFilter(watched, ev);
	}

private:
	QListWidget *_list = nullptr;
	Fn<void()> _onPlay;
	Fn<void(int)> _onToggleLike;
};

// ============================================================================
// Bidirectional Bridge State (Telegram Top Bar <-> xogram Music Hub)
// ============================================================================
ExternalPlaybackState gExternalPlayback;
bool gShuttingDown = false;
rpl::event_stream<> gExternalUpdates;
rpl::event_stream<> gThemeUpdates;

void NotifyThemeSettingsChanged() {
	gThemeUpdates.fire({});
}

// ============================================================================
// Dotify-Grade In-Telegram xogram Music Hub
// ============================================================================
class MusicHubWidget final : public Ui::RpWidget {
public:
	MusicHubWidget(QWidget *parent, int initialTab, const QString &importXgplPath)
	: Ui::RpWidget(parent) {
		Init();
		LocalMusicStateDb::Instance().ensureOpen(MusicStateDbPath());
		_net = new QNetworkAccessManager(this);
		_proxyNet = new QNetworkAccessManager(this);
		_proxyMgr = new MusicProxyManager(this);
		_proxyMgr->setCachePath(QFileInfo(MusicCacheDir()).absolutePath() + u"/proxy_pool.json"_q);
		_proxyMgr->setOnPoolChanged([=] {
			_proxyMgr->applyTo(_proxyNet);
			if (_proxyStatusLbl) _proxyStatusLbl->setText(_proxyMgr->statusText());
		});
		_proxyMgr->configure(Current().proxyMode, Current().customProxyUrl);
		_proxyMgr->applyTo(_proxyNet);
		_ytDlpPath = FindMusicToolExecutable(u"yt-dlp"_q);

		_api = new MusicApiClient(_net, this);
		_api->configure(Current().apiBaseUrl, Current().apiKey);
		_trackDelegate = new TrackRowDelegate(&_coverPixmaps, this);
		_trackDelegate->setOnNeedCover([this](const QString &url) {
			requestCoverArt(url, true);
		});

		_searchDebounceTimer.setSingleShot(true);
		_searchDebounceTimer.setInterval(220);
		connect(&_searchDebounceTimer, &QTimer::timeout, this, [=] {
			if (_searchEdit) runUnifiedSearch(_searchEdit->text().trimmed());
		});

		auto *wrap = new QVBoxLayout(this);
		wrap->setContentsMargins(0, 0, 0, 0);
		wrap->setSpacing(0);

		_rootCanvas = new RootBackdropCanvas(this);
		auto *root = _rootCanvas;
		wrap->addWidget(_rootCanvas);

		_outerBox = new QBoxLayout(QBoxLayout::LeftToRight, root);
		_outerBox->setContentsMargins(0, 0, 0, 0);
		_outerBox->setSpacing(0);

		// --- CUSTOMIZABLE VECTOR NAVIGATION RAIL (Left / Right / Compact Top) ---
		_railFrame = new QFrame(root);
		_railFrame->setObjectName(u"LeftRail"_q);
		_railFrame->setFixedWidth(58);
		_railLayout = new QBoxLayout(QBoxLayout::TopToBottom, _railFrame);
		_railLayout->setContentsMargins(8, 14, 8, 14);
		_railLayout->setSpacing(8);
		_railLayout->setAlignment(Qt::AlignHCenter);

		auto *logoBtn = new VectorIconButton(Glyph::Logo, 40, false, _railFrame);
		logoBtn->setToolTip(u"xogram Music · Моя волна"_q);
		connect(logoBtn, &QPushButton::clicked, this, [=] { switchTab(0); clearSearchAndShowHome(); });
		_railLayout->addWidget(logoBtn);
		_animButtons.push_back(logoBtn);
		_railLayout->addSpacing(8);

		auto *navGroup = new QButtonGroup(this);
		navGroup->setExclusive(true);
		struct RailSpec { Glyph glyph; QString tip; int page; };
		const std::vector<RailSpec> railItems = {
			{ Glyph::Home, u"Главная · Для тебя"_q, 0 },
			{ Glyph::Artist, u"Артист"_q, 1 },
			{ Glyph::Library, u"Плейлисты и перенос"_q, 2 },
			{ Glyph::Theme, u"Внешний вид · Темы, Шрифты и Макет"_q, 3 },
			{ Glyph::Eq, u"Эквалайзер и эффекты"_q, 4 },
			{ Glyph::Settings, u"Источники, прокси и аккаунты"_q, 5 },
			{ Glyph::Gear, u"Настройки · Хранилище и автоочистка кэша"_q, 6 },
		};
		for (int i = 0; i < int(railItems.size()); ++i) {
			if (i == 3) _railLayout->addStretch(1);
			auto *btn = new VectorIconButton(railItems[i].glyph, 40, false, _railFrame);
			btn->setCheckable(true);
			btn->setToolTip(railItems[i].tip);
			navGroup->addButton(btn, i);
			connect(btn, &QPushButton::clicked, this, [=, page = railItems[i].page] {
				switchTab(page);
				if (page == 0) clearSearchAndShowHome();
			});
			_railLayout->addWidget(btn);
			_navBtns.push_back(btn);
			_animButtons.push_back(btn);
		}
		_outerBox->addWidget(_railFrame);

		// --- MAIN STAGE (Top Search/Close Bar + Stacked Pages + STATIC Customizable Dock) ---
		_stageHost = new QWidget(root);
		_stageWrap = new QVBoxLayout(_stageHost);
		_stageWrap->setContentsMargins(18, 12, 18, 12);
		_stageWrap->setSpacing(10);

		// Minimal Floating Header: Pill Search Bar + Live Background Status + Close-to-BG button
		auto *topBarWidget = new QWidget(_stageHost);
		auto *topBar = new QHBoxLayout(topBarWidget);
		topBar->setContentsMargins(0, 0, 0, 0);
		topBar->setSpacing(8);

		_searchEdit = new QLineEdit(topBarWidget);
		_searchEdit->setObjectName(u"SearchBar"_q);
		_searchEdit->setFixedHeight(38);
		_searchEdit->setClearButtonEnabled(true);
		_searchEdit->setPlaceholderText(u"Поиск треков, артистов, альбомов или по тексту (Ctrl+K)…"_q);
		auto *scCtrlK = new QShortcut(QKeySequence(u"Ctrl+K"_q), this);
		scCtrlK->setContext(Qt::WidgetWithChildrenShortcut);
		connect(scCtrlK, &QShortcut::activated, this, [=] {
			if (_stack && _stack->currentIndex() != 0) switchTab(0);
			if (_searchEdit) {
				_searchEdit->setFocus();
				_searchEdit->selectAll();
			}
		});
		auto *scCtrlF = new QShortcut(QKeySequence(u"Ctrl+F"_q), this);
		scCtrlF->setContext(Qt::WidgetWithChildrenShortcut);
		connect(scCtrlF, &QShortcut::activated, this, [=] {
			if (_stack && _stack->currentIndex() != 0) switchTab(0);
			if (_searchEdit) {
				_searchEdit->setFocus();
				_searchEdit->selectAll();
			}
		});
		connect(_searchEdit, &QLineEdit::textChanged, this, [=](const QString &txt) {
			const bool hasQuery = !txt.trimmed().isEmpty();
			if (hasQuery && _stack && _stack->currentIndex() != 0) {
				switchTab(0);
			}
			updateHomeVsSearchMode(hasQuery);
			if (!hasQuery) {
				_searchDebounceTimer.stop();
				runUnifiedSearch(QString());
			} else {
				_searchDebounceTimer.start();
			}
		});
		connect(_searchEdit, &QLineEdit::returnPressed, this, [=] {
			_searchDebounceTimer.stop();
			if (_stack && _stack->currentIndex() != 0) switchTab(0);
			updateHomeVsSearchMode(!_searchEdit->text().trimmed().isEmpty());
			runUnifiedSearch(_searchEdit->text().trimmed());
		});
		topBar->addWidget(_searchEdit, 1);

		_partyBanner = new QFrame(topBarWidget);
		_partyBanner->setStyleSheet(u"QFrame { background: rgba(16,185,129,0.18); border: 1px solid rgba(16,185,129,0.38); border-radius: 12px; } QPushButton { background: transparent; border: none; color: #a7f3d0; font-weight: 700; padding: 2px 6px; font-size: 11px; } QPushButton:hover { color: #ffffff; }"_q);
		auto *pbl = new QHBoxLayout(_partyBanner);
		pbl->setContentsMargins(8, 2, 6, 2);
		pbl->setSpacing(4);
		_partyLabel = new QLabel(u"🎧 Комната"_q, _partyBanner);
		_partyLabel->setStyleSheet(u"font-size: 11px; font-weight: 700; color: #6ee7b7;"_q);
		auto *pSyncBtn = new QPushButton(u"🔄 Синк"_q, _partyBanner);
		pSyncBtn->setToolTip(u"Отправить текущий трек и позицию в чат комнаты"_q);
		connect(pSyncBtn, &QPushButton::clicked, this, [=] { broadcastListeningPartyState(true); });
		auto *pLeaveBtn = new QPushButton(u"✕"_q, _partyBanner);
		pLeaveBtn->setToolTip(u"Выйти из комнаты прослушивания"_q);
		connect(pLeaveBtn, &QPushButton::clicked, this, [=] { leaveListeningParty(); });
		pbl->addWidget(_partyLabel);
		pbl->addWidget(pSyncBtn);
		pbl->addWidget(pLeaveBtn);
		_partyBanner->setVisible(false);
		topBar->addWidget(_partyBanner);

		_bgStatusLbl = new QLabel(u"● В фоне"_q, topBarWidget);
		_bgStatusLbl->setStyleSheet(u"font-size: 11px; color: #8a8f9e; padding: 4px 10px; background: rgba(255,255,255,0.05); border-radius: 11px;"_q);
		topBar->addWidget(_bgStatusLbl);

		auto *closeBtn = new VectorIconButton(Glyph::Close, 34, false, topBarWidget);
		closeBtn->setToolTip(u"Свернуть в фон (музыка и радио продолжат играть)"_q);
		connect(closeBtn, &QPushButton::clicked, this, [=] {
			if (_onRequestClose) _onRequestClose();
		});
		topBar->addWidget(closeBtn);
		_animButtons.push_back(closeBtn);
		_topHeaderWidget = topBarWidget;
		_stageWrap->addWidget(_topHeaderWidget);

		_stack = new QStackedWidget(_stageHost);
		_stack->addWidget(buildMainTab());
		_stack->addWidget(buildArtistTab());
		_stack->addWidget(buildPlaylistsTab());
		_stack->addWidget(buildAppearanceTab());
		_stack->addWidget(buildEqTab());
		_stack->addWidget(buildServicesTab());
		_stack->addWidget(buildSettingsTab());
		_stack->addWidget(buildLyricsTab());
		_stageWrap->addWidget(_stack, 1);

		// --- STATIC FLOATING FROSTED-GLASS DOCK (Locked pixel center regardless of title length!) ---
		_dockBar = new GlassDockBar(_stageHost);
		auto *bl = new QHBoxLayout(_dockBar);
		bl->setContentsMargins(14, 10, 14, 10);
		bl->setSpacing(10);

		// LEFT WING: STRICT FIXED WIDTH (316px) symmetric with RIGHT WING so center NEVER shifts!
		auto *leftWing = new QWidget(_dockBar);
		leftWing->setFixedWidth(316);
		auto *lwl = new QHBoxLayout(leftWing);
		lwl->setContentsMargins(0, 0, 0, 0);
		lwl->setSpacing(8);

		_dockCoverLbl = new QLabel(u"♫"_q, leftWing);
		_dockCoverLbl->setFixedSize(46, 46);
		_dockCoverLbl->setAlignment(Qt::AlignCenter);
		_dockCoverLbl->setStyleSheet(u"font-size: 18px; font-weight: 700; background: rgba(255,255,255,0.08); border-radius: 10px; color: #ffffff;"_q);
		_dockCoverLbl->setToolTip(u"ПКМ: сохранить HD-обложку, другой вариант (yt-dlp), отправить в чат"_q);
		_dockCoverLbl->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(_dockCoverLbl, &QWidget::customContextMenuRequested, this, [=](const QPoint &pt) {
			showActiveTrackContextMenu(_dockCoverLbl->mapToGlobal(pt));
		});
		lwl->addWidget(_dockCoverLbl);

		auto *dockMeta = new QVBoxLayout();
		dockMeta->setSpacing(2);
		_dockTitleLbl = new QLabel(u"Нет трека"_q, leftWing);
		_dockTitleLbl->setStyleSheet(u"font-size: 13px; font-weight: 700; color: #ffffff;"_q);
		_dockTitleLbl->setFixedWidth(218);
		_dockTitleLbl->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(_dockTitleLbl, &QWidget::customContextMenuRequested, this, [=](const QPoint &pt) {
			showActiveTrackContextMenu(_dockTitleLbl->mapToGlobal(pt));
		});
		_dockArtistLbl = new QLabel(u"Выбери трек или волну"_q, leftWing);
		_dockArtistLbl->setObjectName(u"Muted"_q);
		_dockArtistLbl->setFixedWidth(218);
		dockMeta->addWidget(_dockTitleLbl);
		dockMeta->addWidget(_dockArtistLbl);
		lwl->addLayout(dockMeta);

		_dockLikeBtn = new VectorIconButton(Glyph::Heart, 30, false, leftWing);
		_dockLikeBtn->setToolTip(u"Добавить в Любимые (♥)"_q);
		connect(_dockLikeBtn, &QPushButton::clicked, this, [=] { toggleLikeActiveTrack(); });
		lwl->addWidget(_dockLikeBtn);
		_animButtons.push_back(_dockLikeBtn);
		bl->addWidget(leftWing);

		// CENTER WING: MATHEMATICALLY LOCKED TO EXACT CENTER (stretch=1)
		auto *centerCol = new QVBoxLayout();
		centerCol->setSpacing(3);
		auto *ctrlRow = new QHBoxLayout();
		ctrlRow->setSpacing(12);
		ctrlRow->addStretch(1);

		auto *prevBtn = new VectorIconButton(Glyph::Prev, 30, false, _dockBar);
		connect(prevBtn, &QPushButton::clicked, this, [=] { playPrevious(); });
		_animButtons.push_back(prevBtn);

		_playVecBtn = new VectorIconButton(Glyph::Play, 36, true, _dockBar);
		connect(_playVecBtn, &QPushButton::clicked, this, [=] { togglePlayPause(); });
		_animButtons.push_back(_playVecBtn);

		auto *nextBtn = new VectorIconButton(Glyph::Next, 30, false, _dockBar);
		connect(nextBtn, &QPushButton::clicked, this, [=] { playNext(); });
		_animButtons.push_back(nextBtn);

		ctrlRow->addWidget(prevBtn);
		ctrlRow->addWidget(_playVecBtn);
		ctrlRow->addWidget(nextBtn);
		ctrlRow->addStretch(1);
		centerCol->addLayout(ctrlRow);

		auto *seekRow = new QHBoxLayout();
		seekRow->setSpacing(8);
		_posLbl = new QLabel(u"0:00"_q, _dockBar);
		_posLbl->setObjectName(u"Muted"_q);
		_posLbl->setFixedWidth(36);
		_posLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

		_seekBar = new ClickSeekBar(_dockBar, [=](double frac) {
			if (_mode == Mode::LocalEq) {
				if (!_currentLocalTrack.localPath.isEmpty() && _totalDurSec > 0.5) {
					const double targetSec = std::clamp(frac, 0.0, 0.995) * _totalDurSec;
					_currentPosSec = targetSec;
					_posLbl->setText(FormatSec(int(std::floor(targetSec))));
					_seekBar->setProgress(frac);
					startLocalTrack(_currentLocalTrack, targetSec);
				}
			} else if (_mode == Mode::TelegramLive) {
				::Media::Player::instance()->finishSeeking(AudioMsgId::Type::Song, frac);
			}
		});

		_durLbl = new QLabel(u"0:00"_q, _dockBar);
		_durLbl->setObjectName(u"Muted"_q);
		_durLbl->setFixedWidth(36);
		seekRow->addWidget(_posLbl);
		seekRow->addWidget(_seekBar, 1);
		seekRow->addWidget(_durLbl);
		centerCol->addLayout(seekRow);
		bl->addLayout(centerCol, 1);

		// RIGHT WING: STRICT SYMMETRIC FIXED WIDTH (316px) -> center stays 100% STATIC and quality pill never clips!
		auto *rightWing = new QWidget(_dockBar);
		rightWing->setFixedWidth(316);
		auto *rwl = new QHBoxLayout(rightWing);
		rwl->setContentsMargins(0, 0, 0, 0);
		rwl->setSpacing(3);
		rwl->addStretch(1);

		_dockQualityLbl = new QLabel(u"48kHz"_q, rightWing);
		_dockQualityLbl->setFixedHeight(20);
		_dockQualityLbl->setAlignment(Qt::AlignCenter);
		_dockQualityLbl->setStyleSheet(u"font-size: 9.5px; font-weight: 700; color: #a5b4fc; background: rgba(99,102,241,0.18); border: 1px solid rgba(165,180,252,0.22); padding: 0px 6px; border-radius: 9px;"_q);
		_dockQualityLbl->setVisible(false);
		rwl->addWidget(_dockQualityLbl, 0, Qt::AlignVCenter);

		// Direct In-Dock Volume & Mute Control (synced bidirectionally with Telegram + OpenAL!)
		_volBtn = new VectorIconButton(Glyph::Volume, 26, false, rightWing);
		_volBtn->setToolTip(u"Громкость / Без звука"_q);
		connect(_volBtn, &QPushButton::clicked, this, [=] {
			const double cur = Core::App().settings().songVolume();
			const double next = (cur > 0.001)
				? 0.0
				: std::max(0.25, Core::App().settings().rememberedSongVolume());
			applyMasterVolume(next);
		});
		rwl->addWidget(_volBtn);
		_animButtons.push_back(_volBtn);

		_volSlider = new QSlider(Qt::Horizontal, rightWing);
		_volSlider->setRange(0, 100);
		_volSlider->setFixedWidth(56);
		_volSlider->setToolTip(u"Громкость воспроизведения"_q);
		_volSlider->setValue(int(std::lround(Core::App().settings().songVolume() * 100.0)));
		connect(_volSlider, &QSlider::valueChanged, this, [=](int pct) {
			if (_updatingVol) return;
			applyMasterVolume(double(pct) / 100.0);
		});
		rwl->addWidget(_volSlider, 0, Qt::AlignVCenter);

		auto *dockLyrBtn = new VectorIconButton(Glyph::Lyrics, 26, false, rightWing);
		dockLyrBtn->setToolTip(u"Караоке · Синхротекст песни (LRCLIB)"_q);
		connect(dockLyrBtn, &QPushButton::clicked, this, [=] {
			if (_stack && _stack->currentIndex() == 7) {
				switchTab(_tabBeforeLyrics);
			} else {
				openLyricsForSelectedOrCurrent();
			}
		});
		rwl->addWidget(dockLyrBtn);
		_animButtons.push_back(dockLyrBtn);

		auto *dockDislikeBtn = new VectorIconButton(Glyph::Dislike, 26, false, rightWing);
		dockDislikeBtn->setToolTip(u"Дизлайк: убрать артиста из очереди и волны"_q);
		connect(dockDislikeBtn, &QPushButton::clicked, this, [=] { dislikeCurrentTrack(); });
		rwl->addWidget(dockDislikeBtn);
		_animButtons.push_back(dockDislikeBtn);

		auto *dockRadioBtn = new VectorIconButton(Glyph::Radio, 26, false, rightWing);
		dockRadioBtn->setToolTip(u"Радио по текущему треку"_q);
		connect(dockRadioBtn, &QPushButton::clicked, this, [=] { startTrackRadioFromSelected(); });
		rwl->addWidget(dockRadioBtn);
		_animButtons.push_back(dockRadioBtn);

		auto *dlNowBtn = new VectorIconButton(Glyph::Download, 26, false, rightWing);
		dlNowBtn->setToolTip(u"Сохранить трек на диск"_q);
		connect(dlNowBtn, &QPushButton::clicked, this, [=] { downloadActiveTrack(); });
		rwl->addWidget(dlNowBtn);
		_animButtons.push_back(dlNowBtn);

		auto *saveFavBtn = new VectorIconButton(Glyph::ForwardSaved, 26, false, rightWing);
		saveFavBtn->setToolTip(u"Переслать в Избранное"_q);
		connect(saveFavBtn, &QPushButton::clicked, this, [=] { sendActiveTrackToSaved(); });
		rwl->addWidget(saveFavBtn);
		_animButtons.push_back(saveFavBtn);

		bl->addWidget(rightWing);
		_stageWrap->addWidget(_dockBar);
		_outerBox->addWidget(_stageHost, 1);

		// Subscribe LIVE to Telegram's native Media::Player::instance() (stays alive in background!)
		const auto mp = ::Media::Player::instance();
		mp->updatedNotifier(
		) | rpl::on_next([=](const ::Media::Player::TrackState &state) {
			if (state.id.type() == AudioMsgId::Type::Song) {
				syncFromTelegramPlayer();
			}
		}, _lifetime);
		mp->trackChanged(
		) | rpl::on_next([=](AudioMsgId::Type type) {
			if (type == AudioMsgId::Type::Song) {
				syncFromTelegramPlayer();
			}
		}, _lifetime);
		mp->tracksFinished(
		) | rpl::on_next([=](AudioMsgId::Type type) {
			if (type == AudioMsgId::Type::Song) {
				if (!_activeCanonical.title.isEmpty()) {
					LocalMusicStateDb::Instance().recordCompletion(_activeCanonical.artists, _activeCanonical.title);
				}
				if (_waveManager.isRadioActive() && _waveManager.hasNext()) {
					if (const auto *nxt = _waveManager.advance()) {
						resolveAndPlayCanonicalTrack(nxt->meta, false);
						refillWaveQueueIfNeeded();
						updateSidebarQueueInfo();
					}
				} else if (_waveActive) {
					advanceWave();
				}
			}
		}, _lifetime);

		// Subscribe live to xogram/Telegram theme changes (for optional theme sync & top bar!)
		rpl::merge(
			style::PaletteChanged(),
			Xogram::Appearance::Changes()
		) | rpl::on_next([=] {
			applySkin();
			NotifyThemeSettingsChanged();
		}, _lifetime);

		// Live sync Telegram's top-bar volume & mute slider with external xogram Music playback & in-dock slider!
		Core::App().settings().songVolumeChanges(
		) | rpl::on_next([=] {
			const double vol = Core::App().settings().songVolume();
			if (_localAudio) {
				_localAudio->setVolume(vol);
			}
			syncVolumeUi(vol);
		}, _lifetime);
		syncVolumeUi(Core::App().settings().songVolume());

		// Adaptive timer: 30ms (~33 FPS smooth animations) when visible, 250ms in background (0% UI cost!)
		_tickTimer.setInterval(30);
		connect(&_tickTimer, &QTimer::timeout, this, [=] { onTick(); });
		_tickTimer.start();

		// Background automatic cache pruning (once shortly after startup, then every 15 minutes)
		QTimer::singleShot(1800, this, [=] {
			(void)RunAutoCacheCleanup(_currentLocalTrack.localPath, false);
			if (_stack && _stack->currentIndex() == 6) refreshSettingsTab();
		});
		_cacheAutoCleanTimer.setInterval(15 * 60 * 1000);
		connect(&_cacheAutoCleanTimer, &QTimer::timeout, this, [=] {
			(void)RunAutoCacheCleanup(_currentLocalTrack.localPath, false);
			if (_stack && _stack->currentIndex() == 6) refreshSettingsTab();
		});
		_cacheAutoCleanTimer.start();

		if (!importXgplPath.isEmpty()) {
			importXgplAndOpen(importXgplPath, initialTab);
		}

		applySkin();
		_vkMatchedIdx.clear();
		for (int i = 0; i < int(Current().vkLibrary.size()); ++i) _vkMatchedIdx.push_back(i);
		refreshCombinedList();
		refreshPlaylists();
		syncEqUi();
		rebuildServicesUi();
		syncFromTelegramPlayer();
		switchTab(initialTab);
		searchTelegramMusic(QString());
		setMinimumHeight(540);
	}

	~MusicHubWidget() override {
		_tickTimer.stop();
		_cacheAutoCleanTimer.stop();
		_fadingOutAudio.reset();
		_localAudio.reset();
		if (gExternalPlayback.active) {
			gExternalPlayback = ExternalPlaybackState{};
			if (!gShuttingDown) {
				gExternalUpdates.fire({});
			}
		}
		if (_ytDlpProc) {
			_ytDlpProc->kill();
			_ytDlpProc->waitForFinished(250);
			delete _ytDlpProc;
			_ytDlpProc = nullptr;
		}
		if (_preloadProc) {
			_preloadProc->kill();
			_preloadProc->waitForFinished(200);
			delete _preloadProc;
			_preloadProc = nullptr;
		}
		_accountWebview.reset();
		if (_oauthServer) _oauthServer->close();
	}

	void setCloseCallback(Fn<void()> cb) {
		_onRequestClose = std::move(cb);
	}

	void onWindowShown() {
		_windowOpen = true;
		_tickTimer.setInterval(30);
		applySkin();
		syncFromTelegramPlayer();
		updateSidebarQueueInfo();
	}

	void onWindowHidden() {
		_windowOpen = false;
		// Keep music & wave running smoothly in background with minimal 250ms polling!
		_tickTimer.setInterval(250);
	}

	void importXgplAndOpen(const QString &importXgplPath, int &tab) {
		if (!importXgplPath.isEmpty() && QFileInfo::exists(importXgplPath)) {
			MusicPlaylist imported;
			QString err;
			if (ImportPortablePlaylistFile(importXgplPath, &imported, &err)) {
				_selectedPlaylist = int(Current().playlists.size()) - 1;
				refreshPlaylists();
				tab = 2;
			}
		}
	}

	void openTab(int tab) {
		switchTab(tab);
	}

	void controlTogglePlayPause() {
		togglePlayPause();
	}

	void controlNext() {
		playNext();
	}

	void controlPrevious() {
		playPrevious();
	}

	void controlSeekFraction(double frac) {
		if (_mode == Mode::LocalEq && !_currentLocalTrack.localPath.isEmpty() && _totalDurSec > 0.5) {
			const double targetSec = std::clamp(frac, 0.0, 0.995) * _totalDurSec;
			_currentPosSec = targetSec;
			if (_posLbl) _posLbl->setText(FormatSec(int(std::floor(targetSec))));
			if (_seekBar) _seekBar->setProgress(frac);
			startLocalTrack(_currentLocalTrack, targetSec);
		}
	}

	void controlStopAndClose() {
		++_playGen;
		++_streamGen;
		++_preRenderGen;
		_fadingOutAudio.reset();
		_localAudio.reset();
		_localPlaying = false;
		_crossfadeTriggered = false;
		_pendingCrossfadeFadeIn = false;
		_preRenderedPath.clear();
		_preRenderedPrep = PreparedPlayback{};
		_waveActive = false;
		_waveManager = WaveQueueManager{};
		_currentLocalTrack = MusicTrack{};
		_totalDurSec = 0.0;
		_currentPosSec = 0.0;
		clearDockLoading(false);
		updateDockNowPlaying(QString(), QString(), false);
		_mode = Mode::TelegramLive;
		publishExternalPlayback(true);
	}

	// Zero-overhead 30 FPS live audio spectrum sampler for Telegram's top bar even when minimized!
	void refreshLiveExternalSnapshot(ExternalPlaybackState &st) const {
		if (!st.active || !_localPlaying || _mode != Mode::LocalEq) return;
		const double elapsed = _playClock.elapsed() / 1000.0;
		st.positionSec = std::min(_totalDurSec > 0.2 ? _totalDurSec : 1e9,
			_startOffsetSec + elapsed * Current().eq.speedRatio);
		if (!_spectrum.empty()) {
			const int idx = std::clamp(int(elapsed * 15.0), 0, int(_spectrum.size()) - 1);
			st.spectrum = _spectrum[idx];
		}
	}

	void joinListeningPartyExternal(
			const ListeningPartyPayload &party,
			base::weak_ptr<Data::Thread> roomThread,
			const QString &roomName) {
		joinListeningParty(party, roomThread, roomName);
	}

	void applyMusicSyncFileExternal(const QString &path) {
		applyMusicSyncFile(path);
	}

private:
	enum class Mode { TelegramLive, LocalEq };
	enum class PlaybackOrigin { MainList, Playlist, Artist, Wave };

	struct UnifiedRow {
		enum class Kind {
			Telegram,
			Vk,
			ApiTrack,
			ApiArtist,
			ApiAlbum,
			ApiPlaylist,
			SoundCloud,
			Yandex,
			Audius,
			Catalog,
			Local,
			Liked,
		};
		Kind kind = Kind::Telegram;
		int index = -1;
	};

	void setPlayIcon(bool playing) {
		if (_playVecBtn) _playVecBtn->setGlyph(playing ? Glyph::Pause : Glyph::Play);
	}

	void setQualityBadge(const QString &label) {
		if (!_dockLoading) {
			_lastShownQuality = label;
		}
		if (!_dockQualityLbl) return;
		if (label.isEmpty()) {
			_dockQualityLbl->setVisible(false);
		} else {
			_dockQualityLbl->setText(label);
			_dockQualityLbl->setVisible(true);
		}
	}

	void applyMasterVolume(double vol01) {
		vol01 = std::clamp(vol01, 0.0, 1.0);
		if (vol01 > 0.001) {
			Core::App().settings().setRememberedSongVolume(vol01);
		}
		Core::App().settings().setSongVolume(vol01);
		Core::App().saveSettingsDelayed();
		::Media::Player::mixer()->setSongVolume(vol01);
		if (_localAudio && !_fadingOutAudio) {
			_localAudio->setVolume(vol01);
		}
		syncVolumeUi(vol01);
	}

	void syncVolumeUi(double vol01) {
		_updatingVol = true;
		if (_volSlider) {
			_volSlider->setValue(int(std::lround(std::clamp(vol01, 0.0, 1.0) * 100.0)));
		}
		if (_volBtn) {
			_volBtn->setGlyph(vol01 <= 0.001 ? Glyph::VolumeMute : Glyph::Volume);
		}
		_updatingVol = false;
	}

	void applyLayoutPositions() {
		const auto &th = Current().theme;
		// 1. Navigation rail position: left | right | top
		if (_outerBox && _railFrame && _railLayout) {
			if (th.railPosition == u"top"_q) {
				_outerBox->setDirection(QBoxLayout::TopToBottom);
				_railFrame->setObjectName(u"TopNavRail"_q);
				_railFrame->setMinimumWidth(0);
				_railFrame->setMaximumWidth(QWIDGETSIZE_MAX);
				_railFrame->setFixedHeight(52);
				_railLayout->setDirection(QBoxLayout::LeftToRight);
				_railLayout->setContentsMargins(14, 6, 14, 6);
				_railLayout->setAlignment(Qt::AlignVCenter);
			} else {
				_outerBox->setDirection(th.railPosition == u"right"_q
					? QBoxLayout::RightToLeft
					: QBoxLayout::LeftToRight);
				_railFrame->setObjectName(th.railPosition == u"right"_q ? u"RightRail"_q : u"LeftRail"_q);
				_railFrame->setMinimumHeight(0);
				_railFrame->setMaximumHeight(QWIDGETSIZE_MAX);
				_railFrame->setFixedWidth(58);
				_railLayout->setDirection(QBoxLayout::TopToBottom);
				_railLayout->setContentsMargins(8, 14, 8, 14);
				_railLayout->setAlignment(Qt::AlignHCenter);
			}
			_railFrame->style()->unpolish(_railFrame);
			_railFrame->style()->polish(_railFrame);
		}
		// 2. Dock position: bottom | top (inside _stageWrap)
		if (_stageWrap && _dockBar && _topHeaderWidget && _stack) {
			const bool dockTop = (th.dockPosition == u"top"_q);
			const int targetIdx = dockTop ? 1 : 2;
			if (_stageWrap->indexOf(_dockBar) != targetIdx) {
				_stageWrap->removeWidget(_dockBar);
				_stageWrap->insertWidget(targetIdx, _dockBar);
			}
		}
		// 3. Hero visibility & row density
		if (_hero) {
			_hero->setVisible(th.showHeroBanner);
		}
		updateHomeVsSearchMode(_searchEdit && !_searchEdit->text().trimmed().isEmpty());
	}

	void applySkin() {
		const QColor coverAmb = _hero ? _hero->ambientColor() : QColor();
		const auto colors = ResolveSkinColors(Current().theme, coverAmb);
		applyLayoutPositions();
		setStyleSheet(HubStyleSheet(colors));
		if (!colors.fontFamily.isEmpty()) {
			QFont f = font();
			f.setFamily(colors.fontFamily);
			setFont(f);
		}
		if (_rootCanvas) {
			_rootCanvas->setSkin(colors);
			_rootCanvas->setCoverAmbient(coverAmb);
		}
		if (_hero) _hero->setSkin(colors);
		if (_dockBar) _dockBar->setSkin(colors);
		if (_seekBar) _seekBar->setSkin(colors);
		if (_trackDelegate) _trackDelegate->setSkin(colors);
		if (_karaokeDelegate) {
			_karaokeDelegate->setAccentColor(colors.accent);
			_karaokeDelegate->setLightMode(colors.isLight);
		}
		if (_lyricsList) _lyricsList->viewport()->update();
		for (auto *b : _animButtons) b->setSkin(colors);
		for (auto *c : _vibeCards) c->setSkin(colors);
		if (_dockCoverLbl) {
			const QString bg = colors.isLight ? u"rgba(0,0,0,0.06)"_q : u"rgba(255,255,255,0.08)"_q;
			_dockCoverLbl->setStyleSheet(
				u"font-size: 18px; font-weight: 700; background: %1; border-radius: 10px; color: %2;"_q
					.arg(bg, colors.fg.name()));
		}
		if (_dockTitleLbl && !_dockLoading) {
			_dockTitleLbl->setStyleSheet(
				u"font-size: 13px; font-weight: 700; color: %1;"_q.arg(colors.fg.name()));
		}
		if (_dockQualityLbl) {
			const QColor acc = (colors.themeId == u"obsidian_dot"_q && !colors.isLight)
				? colors.accent2
				: colors.accent;
			const QColor textCol = colors.isLight ? acc.darker(135) : acc.lighter(135);
			_dockQualityLbl->setStyleSheet(
				u"font-size: 9.5px; font-weight: 700; color: %1; background: rgba(%2,%3,%4,0.16); "
				"border: 1px solid rgba(%2,%3,%4,0.28); padding: 0px 6px; border-radius: 9px;"_q
					.arg(textCol.name()).arg(acc.red()).arg(acc.green()).arg(acc.blue()));
		}
		if (_trackList) _trackList->viewport()->update();
		if (_artistTracksList) _artistTracksList->viewport()->update();
		if (_plTracksList) _plTracksList->viewport()->update();
		if (_topBarPreview) _topBarPreview->update();
		syncAppearanceUi();
		updateSidebarQueueInfo();
		refreshHomeLikedShelf();
	}

	void publishExternalPlayback(bool emitSignal) {
		ExternalPlaybackState st;
		const bool loadingExternal = _dockLoading && (_dockLoadingBadge != u"TG"_q);
		const bool hasLocal = (_mode == Mode::LocalEq) && (_localPlaying || !_currentLocalTrack.localPath.isEmpty());
		st.active = loadingExternal || hasLocal;
		if (st.active) {
			st.loading = loadingExternal;
			st.playing = _localPlaying && !loadingExternal;
			st.title = _currentLocalTrack.title;
			st.artist = _currentLocalTrack.artist;
			st.loadingText = _dockLoadingSub;
			st.sourceBadge = loadingExternal ? _dockLoadingBadge : SourceBadge(_currentLocalTrack.source);
			st.qualityLabel = _lastShownQuality;
			st.positionSec = _currentPosSec;
			st.durationSec = _totalDurSec;
			st.accentColor = _hero ? _hero->ambientColor() : SourceColor(_currentLocalTrack.source);
			if (_localPlaying && !_spectrum.empty()) {
				const double elapsed = _playClock.elapsed() / 1000.0;
				const int idx = std::clamp(int(elapsed * 15.0), 0, int(_spectrum.size()) - 1);
				st.spectrum = _spectrum[idx];
			}
		}
		const bool changed = (gExternalPlayback.active != st.active)
			|| (gExternalPlayback.playing != st.playing)
			|| (gExternalPlayback.loading != st.loading)
			|| (gExternalPlayback.title != st.title)
			|| (gExternalPlayback.artist != st.artist)
			|| (gExternalPlayback.loadingText != st.loadingText)
			|| (gExternalPlayback.sourceBadge != st.sourceBadge)
			|| (gExternalPlayback.accentColor != st.accentColor)
			|| (std::abs(gExternalPlayback.durationSec - st.durationSec) > 0.25);
		gExternalPlayback = std::move(st);
		if (emitSignal || changed) {
			_extSyncClock.restart();
			gExternalUpdates.fire({});
		}
	}

	void updateSidebarQueueInfo() {
		if (!_bgStatusLbl) return;
		const auto colors = ResolveSkinColors(Current().theme, _hero ? _hero->ambientColor() : QColor());
		if (_dockLoading) {
			_bgStatusLbl->setText(u"◌ Загрузка…"_q);
			const QColor acc = colors.isLight ? colors.accent.darker(125) : QColor(0xa5, 0xb4, 0xfc);
			_bgStatusLbl->setStyleSheet(
				u"font-size: 11px; color: %1; font-weight: 600; padding: 4px 10px; background: rgba(99,102,241,0.16); border-radius: 11px;"_q
					.arg(acc.name()));
			return;
		}
		const bool playing = (_mode == Mode::TelegramLive) ? _tgPlaying : _localPlaying;
		const QString okCol = colors.isLight ? u"#15803d"_q : u"#4ade80"_q;
		const QString idleBg = colors.isLight ? u"rgba(0,0,0,0.06)"_q : u"rgba(255,255,255,0.05)"_q;
		if (_waveManager.isRadioActive()) {
			_bgStatusLbl->setText(u"● Волна · %1 в очереди"_q.arg(_waveManager.upcomingCount()));
			_bgStatusLbl->setStyleSheet(u"font-size: 11px; color: %1; font-weight: 600; padding: 4px 10px; background: rgba(74,222,128,0.14); border-radius: 11px;"_q.arg(okCol));
		} else if (playing) {
			_bgStatusLbl->setText(u"● Играет в фоне"_q);
			_bgStatusLbl->setStyleSheet(u"font-size: 11px; color: %1; font-weight: 600; padding: 4px 10px; background: rgba(74,222,128,0.14); border-radius: 11px;"_q.arg(okCol));
		} else {
			_bgStatusLbl->setText(u"○ Готов · фон"_q);
			_bgStatusLbl->setStyleSheet(u"font-size: 11px; color: %1; padding: 4px 10px; background: %2; border-radius: 11px;"_q.arg(colors.sub.name(), idleBg));
		}
	}

	void setDockLoading(const QString &subtitle = QString(), const QString &badge = u"···"_q) {
		if (!_dockLoading) {
			const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
			_loadingPrevTgDoc = cur.audio();
			_dockLoadingDots = 3;
			_dockLoadAnimClock.restart();
		}
		_dockLoading = true;
		_dockLoadingSub = subtitle;
		_dockLoadingBadge = badge;
		const auto colors = ResolveSkinColors(Current().theme, _hero ? _hero->ambientColor() : QColor());
		const QColor loadCol = colors.isLight ? colors.accent.darker(120) : QColor(0xc7, 0xd2, 0xfe);
		if (_dockTitleLbl) {
			_dockTitleLbl->setStyleSheet(u"font-size: 13px; font-weight: 700; color: %1;"_q.arg(loadCol.name()));
			_dockTitleLbl->setText(u"Загрузка"_q + QString(std::clamp(_dockLoadingDots, 1, 3), QLatin1Char('.')));
			_dockTitleLbl->setToolTip(subtitle.isEmpty() ? u"Загрузка..."_q : (u"Загрузка: "_q + subtitle));
		}
		if (_dockArtistLbl) {
			const QString rawSub = subtitle.isEmpty() ? u"Подготавливаем трек…"_q : subtitle;
			_dockArtistLbl->setText(QFontMetrics(_dockArtistLbl->font()).elidedText(rawSub, Qt::ElideRight, 192));
			_dockArtistLbl->setToolTip(rawSub);
		}
		setQualityBadge(badge);
		updateSidebarQueueInfo();
		publishExternalPlayback(true);
	}

	void updateDockLoadingFrame() {
		if (!_dockLoading || !_dockTitleLbl) return;
		if (_dockLoadAnimClock.isValid() && _dockLoadAnimClock.elapsed() < 280) return;
		_dockLoadAnimClock.restart();
		_dockLoadingDots = (_dockLoadingDots % 3) + 1;
		_dockTitleLbl->setText(u"Загрузка"_q + QString(_dockLoadingDots, QLatin1Char('.')));
	}

	void clearDockLoading(bool restorePrevious = false) {
		if (!_dockLoading && !restorePrevious) return;
		_dockLoading = false;
		_loadingPrevTgDoc = nullptr;
		_dockLoadingSub.clear();
		_dockLoadingBadge.clear();
		const auto colors = ResolveSkinColors(Current().theme, _hero ? _hero->ambientColor() : QColor());
		if (_dockTitleLbl) {
			_dockTitleLbl->setStyleSheet(u"font-size: 13px; font-weight: 700; color: %1;"_q.arg(colors.fg.name()));
		}
		if (restorePrevious) {
			setQualityBadge(_lastShownQuality);
			updateDockNowPlaying(_lastShownTitle, _lastShownArtist, _lastShownPlaying);
		} else {
			updateSidebarQueueInfo();
		}
		publishExternalPlayback(true);
	}

	void updateDockNowPlaying(const QString &title, const QString &artist, bool playing) {
		_lastShownTitle = title;
		_lastShownArtist = artist;
		_lastShownPlaying = playing;
		if (_dockLoading) {
			setPlayIcon(playing);
			return;
		}
		const auto colors = ResolveSkinColors(Current().theme, _hero ? _hero->ambientColor() : QColor());
		if (_dockTitleLbl) {
			_dockTitleLbl->setStyleSheet(u"font-size: 13px; font-weight: 700; color: %1;"_q.arg(colors.fg.name()));
			const QString rawT = title.isEmpty() ? u"Нет трека"_q : title;
			_dockTitleLbl->setText(QFontMetrics(_dockTitleLbl->font()).elidedText(rawT, Qt::ElideRight, 192));
			_dockTitleLbl->setToolTip(rawT);
		}
		if (_dockArtistLbl) {
			const QString rawA = artist.isEmpty() ? u"Выбери трек или волну"_q : artist;
			_dockArtistLbl->setText(QFontMetrics(_dockArtistLbl->font()).elidedText(rawA, Qt::ElideRight, 192));
			_dockArtistLbl->setToolTip(rawA);
		}
		setPlayIcon(playing);
		updateDockLikeState();
		updateSidebarQueueInfo();
	}

	static QString platformKeyForSource(TrackSource src) {
		switch (src) {
		case TrackSource::TelegramProfile: return u"tg"_q;
		case TrackSource::VkMusic: return u"vk"_q;
		case TrackSource::SoundCloud: return u"sc"_q;
		case TrackSource::YandexMusic: return u"ym"_q;
		case TrackSource::Spotify: return u"spotify"_q;
		case TrackSource::YouTube: return u"yt"_q;
		case TrackSource::Audius: return u"audius"_q;
		case TrackSource::LocalFile: return u"local"_q;
		case TrackSource::WebLink: return u"itunes"_q;
		}
		return u"itunes"_q;
	}

	static QString platformDisplayName(const QString &key) {
		if (key == u"tg"_q) return u"Telegram"_q;
		if (key == u"vk"_q) return u"VK"_q;
		if (key == u"sc"_q) return u"SoundCloud"_q;
		if (key == u"ym"_q) return u"Яндекс"_q;
		if (key == u"spotify"_q) return u"Spotify"_q;
		if (key == u"yt"_q) return u"YouTube"_q;
		if (key == u"audius"_q) return u"Audius"_q;
		if (key == u"local"_q) return u"Локальные"_q;
		if (key == u"itunes"_q) return u"iTunes"_q;
		return key.toUpper();
	}

	static bool isPlatformAllowed(const QStringList &allowed, const QString &key) {
		if (allowed.isEmpty()) return true;
		return allowed.contains(key);
	}

	static QString canonicalProviderToPlatformKey(const QString &provider) {
		const QString p = provider.toLower();
		if (p.contains(u"telegram"_q) || p == u"tg"_q) return u"tg"_q;
		if (p.contains(u"vk"_q)) return u"vk"_q;
		if (p.contains(u"sound"_q) || p == u"sc"_q) return u"sc"_q;
		if (p.contains(u"yandex"_q) || p == u"ym"_q) return u"ym"_q;
		if (p.contains(u"audius"_q)) return u"audius"_q;
		if (p.contains(u"spotify"_q)) return u"spotify"_q;
		if (p.contains(u"youtube"_q) || p == u"yt"_q) return u"yt"_q;
		if (p.contains(u"local"_q)) return u"local"_q;
		return u"itunes"_q;
	}

	MusicTrack musicTrackForRow(int r) const {
		MusicTrack mt;
		if (r < 0 || r >= int(_rows.size())) return mt;
		const auto &row = _rows[r];
		if (row.kind == UnifiedRow::Kind::Liked && row.index >= 0 && row.index < int(Current().likedTracks.size())) {
			return Current().likedTracks[row.index];
		}
		if (row.kind == UnifiedRow::Kind::Telegram && row.index >= 0 && row.index < int(_tgTracks.size())) {
			const auto &tg = _tgTracks[row.index];
			mt.id = u"tg_%1"_q.arg(tg.fullId.msg.bare);
			mt.title = tg.title;
			mt.artist = tg.artist;
			mt.durationSec = tg.durationSec;
			mt.source = TrackSource::TelegramProfile;
			if (tg.doc) {
				const QString loc = tg.doc->location().name();
				if (!loc.isEmpty() && QFileInfo::exists(loc)) mt.localPath = loc;
			}
			return mt;
		}
		if (row.kind == UnifiedRow::Kind::Vk && row.index >= 0 && row.index < int(Current().vkLibrary.size())) {
			return Current().vkLibrary[row.index];
		}
		if (row.kind == UnifiedRow::Kind::ApiTrack) {
			const auto &list = (_searchType == u"lyrics"_q && _apiResult.merged.empty()) ? _directLyrics : _apiResult.merged;
			if (row.index >= 0 && row.index < int(list.size())) {
				const auto &t = list[row.index];
				mt.id = t.externalId;
				mt.providerTrackId = t.externalId;
				mt.title = t.title;
				mt.artist = t.artists.join(u", "_q);
				mt.album = t.album;
				mt.durationSec = t.durationMs / 1000;
				mt.coverUrl = t.coverUrl;
				mt.externalUrl = t.previewUrl;
				const QString pk = canonicalProviderToPlatformKey(t.provider);
				if (pk == u"sc"_q) mt.source = TrackSource::SoundCloud;
				else if (pk == u"ym"_q) mt.source = TrackSource::YandexMusic;
				else if (pk == u"vk"_q) mt.source = TrackSource::VkMusic;
				else if (pk == u"tg"_q) mt.source = TrackSource::TelegramProfile;
				else mt.source = TrackSource::WebLink;
				return mt;
			}
		}
		if (row.kind == UnifiedRow::Kind::SoundCloud && row.index >= 0 && row.index < int(_scTracks.size())) {
			return catalogToMusicTrack(_scTracks[row.index]);
		}
		if (row.kind == UnifiedRow::Kind::Yandex && row.index >= 0 && row.index < int(_ymTracks.size())) {
			return catalogToMusicTrack(_ymTracks[row.index]);
		}
		if (row.kind == UnifiedRow::Kind::Audius && row.index >= 0 && row.index < int(_audiusTracks.size())) {
			return catalogToMusicTrack(_audiusTracks[row.index]);
		}
		if (row.kind == UnifiedRow::Kind::Catalog && row.index >= 0 && row.index < int(_catalogTracks.size())) {
			return catalogToMusicTrack(_catalogTracks[row.index]);
		}
		if (row.kind == UnifiedRow::Kind::Local && row.index >= 0 && row.index < int(Current().library.size())) {
			return Current().library[row.index];
		}
		return mt;
	}

	MusicTrack activeTrackAsMusicTrack() const {
		if (_mode == Mode::LocalEq && !_currentLocalTrack.title.isEmpty()) {
			return _currentLocalTrack;
		}
		if (_mode == Mode::TelegramLive) {
			const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
			if (const auto doc = cur.audio()) {
				MusicTrack mt;
				mt.source = TrackSource::TelegramProfile;
				mt.id = u"tg_%1"_q.arg(cur.contextId().msg.bare);
				if (const auto s = doc->song()) {
					mt.title = s->title.trimmed();
					mt.artist = s->performer.trimmed();
				}
				if (mt.title.isEmpty()) mt.title = doc->filename();
				if (mt.artist.isEmpty()) mt.artist = u"Telegram Audio"_q;
				mt.durationSec = int(doc->duration() / 1000);
				const QString loc = doc->location().name();
				if (!loc.isEmpty() && QFileInfo::exists(loc)) mt.localPath = loc;
				return mt;
			}
		}
		if (!_activeCanonical.title.isEmpty()) {
			MusicTrack mt;
			mt.id = _activeCanonical.externalId;
			mt.providerTrackId = _activeCanonical.externalId;
			mt.title = _activeCanonical.title;
			mt.artist = _activeCanonical.artists.join(u", "_q);
			mt.album = _activeCanonical.album;
			mt.durationSec = _activeCanonical.durationMs / 1000;
			mt.coverUrl = _activeCanonical.coverUrl;
			mt.externalUrl = _activeCanonical.previewUrl;
			mt.source = TrackSource::WebLink;
			return mt;
		}
		return {};
	}

	void updateDockLikeState() {
		if (!_dockLikeBtn) return;
		const auto active = activeTrackAsMusicTrack();
		const bool liked = !active.title.isEmpty() && IsTrackLiked(active.artist, active.title);
		_dockLikeBtn->setGlyph(liked ? Glyph::HeartFilled : Glyph::Heart);
		_dockLikeBtn->setToolTip(liked ? u"Убрать из Любимых (♥)"_q : u"Добавить в Любимые (♥)"_q);
	}

	void syncPlatformFilterChips() {
		const auto &sel = Current().searchPlatforms;
		for (auto *b : _platformFilterChips) {
			if (!b) continue;
			const QString key = b->property("platKey").toString();
			b->setChecked(key.isEmpty() ? sel.isEmpty() : sel.contains(key));
		}
	}

	void copyToOfflineLikesCache(const QString &artist, const QString &title, const QString &srcFile) {
		if (srcFile.isEmpty() || !QFileInfo::exists(srcFile)) return;
		const QString dir = MusicOfflineLikesDir();
		QDir().mkpath(dir);
		const QString keyHash = QString::fromLatin1(
			QCryptographicHash::hash(TrackLikeKey(artist, title).toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
		QString ext = QFileInfo(srcFile).suffix().toLower();
		if (ext.isEmpty()) ext = u"mp3"_q;
		const QString dest = QDir(dir).filePath(u"like_%1.%2"_q.arg(keyHash, ext));
		if (QFileInfo(srcFile).canonicalFilePath() != QFileInfo(dest).canonicalFilePath()) {
			QFile::remove(dest);
			if (!QFile::copy(srcFile, dest)) return;
		}
		SetLikedTrackOfflinePath(artist, title, dest);
		refreshCombinedList();
		refreshHomeLikedShelf();
	}

	void cacheLikedTrackOfflineAsync(const MusicTrack &mt) {
		if (!Current().cacheLikedTracksOffline || mt.title.isEmpty()) return;
		if (const auto *existing = FindLikedTrack(mt.artist, mt.title)) {
			if (!existing->localPath.isEmpty() && QFileInfo::exists(existing->localPath)
				&& existing->localPath.startsWith(MusicOfflineLikesDir())) {
				return;
			}
		}
		// 1. Instant copy if we already have a local/cached audio file
		if (!mt.localPath.isEmpty() && QFileInfo::exists(mt.localPath)) {
			copyToOfflineLikesCache(mt.artist, mt.title, mt.localPath);
			return;
		}
		const auto weak = QPointer<MusicHubWidget>(this);
		const QString artist = mt.artist;
		const QString title = mt.title;
		// 2. Check Telegram doc cache
		if (mt.source == TrackSource::TelegramProfile) {
			const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
			if (const auto doc = cur.audio()) {
				const QString loc = doc->location().name();
				if (!loc.isEmpty() && QFileInfo::exists(loc)) {
					copyToOfflineLikesCache(artist, title, loc);
					return;
				}
			}
			for (const auto &tg : _tgTracks) {
				if (TrackLikeKey(tg.artist, tg.title) == TrackLikeKey(artist, title) && tg.doc) {
					const QString loc = tg.doc->location().name();
					if (!loc.isEmpty() && QFileInfo::exists(loc)) {
						copyToOfflineLikesCache(artist, title, loc);
						return;
					}
					const QString dir = MusicOfflineLikesDir();
					QDir().mkpath(dir);
					const QString keyHash = QString::fromLatin1(
						QCryptographicHash::hash(TrackLikeKey(artist, title).toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
					QString ext = QFileInfo(tg.doc->filename()).suffix().toLower();
					if (ext.isEmpty()) ext = u"mp3"_q;
					const QString dest = QDir(dir).filePath(u"like_%1.%2"_q.arg(keyHash, ext));
					tg.doc->save(Data::FileOriginMessage(tg.fullId), dest);
					SetLikedTrackOfflinePath(artist, title, dest);
					return;
				}
			}
		}
		// 3. Provider direct cache or yt-dlp
		CatalogTrackRef ct;
		ct.source = mt.source;
		ct.id = mt.providerTrackId.isEmpty() ? mt.id : mt.providerTrackId;
		ct.title = mt.title;
		ct.artist = mt.artist;
		ct.durationSec = mt.durationSec;
		ct.coverUrl = mt.coverUrl;
		if (mt.source == TrackSource::SoundCloud && !ct.id.isEmpty() && !ServiceToken(u"soundcloud"_q).isEmpty()) {
			resolveAndCacheSoundCloud(ct, 0, [weak, artist, title](const QString &p) {
				if (weak) weak->copyToOfflineLikesCache(artist, title, p);
			});
			return;
		}
		if (mt.source == TrackSource::YandexMusic && !ct.id.isEmpty() && !ServiceToken(u"yandex"_q).isEmpty()) {
			resolveAndCacheYandex(ct, 0, [weak, artist, title](const QString &p) {
				if (weak) weak->copyToOfflineLikesCache(artist, title, p);
			});
			return;
		}
		if (mt.source == TrackSource::Audius && !ct.id.isEmpty()) {
			resolveAndCacheAudius(ct, 0, [weak, artist, title](const QString &p) {
				if (weak) weak->copyToOfflineLikesCache(artist, title, p);
			});
			return;
		}
		if (Current().ytDlpEnabled && !_ytDlpPath.isEmpty()) {
			CanonicalTrackMeta meta;
			meta.title = mt.title;
			if (!mt.artist.isEmpty()) meta.artists << mt.artist;
			meta.durationMs = mt.durationSec * 1000;
			resolveAndCacheViaYtDlp(meta, 0, true, [weak, artist, title](const QString &p) {
				if (weak) weak->copyToOfflineLikesCache(artist, title, p);
			}, nullptr);
		}
	}

	void cacheAllLikedTracksOffline() {
		int queued = 0;
		for (const auto &t : Current().likedTracks) {
			if (t.localPath.isEmpty() || !QFileInfo::exists(t.localPath)) {
				cacheLikedTrackOfflineAsync(t);
				++queued;
				if (queued >= 12) break; // keep background caching polite
			}
		}
		if (queued > 0) {
			ShowToast(u"⬇ Офлайн-кэширование запущено для %1 лайкнутых треков…"_q.arg(queued));
		} else {
			ShowToast(u"✓ Все лайкнутые треки уже закэшированы офлайн!"_q);
		}
	}

	void toggleLikeTrack(MusicTrack mt) {
		if (mt.title.isEmpty()) return;
		// Check existing offline file before unliking so we can clean up disk space if removed
		QString oldOffline;
		if (const auto *ex = FindLikedTrack(mt.artist, mt.title)) {
			if (ex->localPath.startsWith(MusicOfflineLikesDir())) {
				oldOffline = ex->localPath;
			}
		}
		const bool nowLiked = ToggleLikeTrack(mt);
		if (nowLiked) {
			QStringList arts;
			if (!mt.artist.isEmpty()) arts << mt.artist;
			LocalMusicStateDb::Instance().recordCompletion(arts, mt.title);
			if (Current().cacheLikedTracksOffline) {
				cacheLikedTrackOfflineAsync(mt);
				ShowToast(u"♥ Добавлено в Любимые (сохраняем офлайн…): %1"_q.arg(mt.title));
			} else {
				ShowToast(u"♥ Добавлено в Любимые: %1"_q.arg(mt.title));
			}
		} else {
			if (!oldOffline.isEmpty() && QFileInfo::exists(oldOffline)) {
				QFile::remove(oldOffline);
			}
			ShowToast(u"Убрано из Любимых: %1"_q.arg(mt.title));
		}
		updateDockLikeState();
		refreshHomeLikedShelf();
		if (!_activeHomeLikesFilter.isEmpty()) {
			refreshCombinedList();
		} else if (_trackList) {
			_trackList->viewport()->update();
		}
	}

	void toggleLikeRow(int r) {
		const auto mt = musicTrackForRow(r);
		if (!mt.title.isEmpty()) toggleLikeTrack(mt);
	}

	void toggleLikeActiveTrack() {
		auto mt = activeTrackAsMusicTrack();
		if (mt.title.isEmpty() && _trackList) {
			mt = musicTrackForRow(_trackList->currentRow());
		}
		if (!mt.title.isEmpty()) toggleLikeTrack(mt);
	}

	void refreshHomeLikedShelf() {
		if (!_likedShelfLay) return;
		while (auto *it = _likedShelfLay->takeAt(0)) {
			if (auto *w = it->widget()) w->deleteLater();
			delete it;
		}

		// Count total & per-platform likes
		const auto &likes = Current().likedTracks;
		QHash<QString, int> counts;
		int offlineCount = 0;
		for (const auto &t : likes) {
			const QString pk = platformKeyForSource(t.source);
			counts[pk] = counts.value(pk, 0) + 1;
			if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath)) ++offlineCount;
		}

		auto addShelfPill = [&](const QString &label, const QString &filterKey, const QString &tip) {
			auto *btn = new QPushButton(label, _homeSection);
			btn->setObjectName(u"PlatformChip"_q);
			btn->setCheckable(true);
			btn->setChecked(_activeHomeLikesFilter == filterKey);
			btn->setToolTip(tip);
			connect(btn, &QPushButton::clicked, this, [=, fk = filterKey, lbl = label] {
				if (_activeHomeLikesFilter == fk) {
					_activeHomeLikesFilter.clear();
					_activeHomeFilterLabel.clear();
				} else {
					_activeHomeLikesFilter = fk;
					_activeHomeFilterLabel = lbl;
				}
				updateHomeVsSearchMode(false);
				refreshHomeLikedShelf();
				refreshCombinedList();
			});
			_likedShelfLay->addWidget(btn);
		};

		addShelfPill(
			u"♥ Все лайки (%1)"_q.arg(likes.size()),
			u"all"_q,
			u"Все лайкнутые треки со всех площадок"_q);

		const std::vector<QString> order = { u"sc"_q, u"vk"_q, u"ym"_q, u"tg"_q, u"spotify"_q, u"yt"_q, u"itunes"_q, u"audius"_q, u"local"_q };
		for (const auto &pk : order) {
			const int cnt = counts.value(pk, 0);
			if (cnt > 0) {
				addShelfPill(
					u"♥ %1 (%2)"_q.arg(platformDisplayName(pk)).arg(cnt),
					pk,
					u"Плейлист лайкнутых треков площадки %1"_q.arg(platformDisplayName(pk)));
			}
		}

		if (!Current().vkLibrary.empty()) {
			addShelfPill(
				u"VK Библиотека (%1)"_q.arg(Current().vkLibrary.size()),
				u"vk_lib"_q,
				u"Перенесённые треки из твоего аккаунта VK Музыки"_q);
		}

		_likedShelfLay->addStretch(1);

		auto *offBtn = new QPushButton(
			Current().cacheLikedTracksOffline
				? (offlineCount > 0 ? u"⬇ Офлайн: ВКЛ (%1)"_q.arg(offlineCount) : u"⬇ Офлайн: ВКЛ"_q)
				: u"Офлайн-кэш: ВЫКЛ"_q,
			_homeSection);
		offBtn->setObjectName(u"PlatformChip"_q);
		offBtn->setCheckable(true);
		offBtn->setChecked(Current().cacheLikedTracksOffline);
		offBtn->setToolTip(u"Автоматически сохранять лайкнутые треки на диск, чтобы слушать без интернета"_q);
		connect(offBtn, &QPushButton::clicked, this, [=](bool on) {
			Current().cacheLikedTracksOffline = on;
			Save();
			refreshHomeLikedShelf();
			if (on && !Current().likedTracks.empty()) {
				cacheAllLikedTracksOffline();
			} else {
				ShowToast(on
					? u"⬇ Офлайн-кэширование лайков включено!"_q
					: u"Офлайн-кэширование лайков выключено."_q);
			}
		});
		_likedShelfLay->addWidget(offBtn);
	}

	void setDockCover(const QImage &img) {
		const QColor amb = _hero ? _hero->ambientColor() : QColor();
		if (_dockBar) {
			_dockBar->setBackdrop(_hero ? _hero->blurredBackdrop() : QImage(), amb);
		}
		if (_rootCanvas) {
			_rootCanvas->setCoverAmbient(amb);
		}
		if (Current().theme.dynamicCoverColor) {
			applySkin();
		} else if (_seekBar && _hero) {
			_seekBar->setAccent(amb);
		}
		if (_mode == Mode::LocalEq) {
			publishExternalPlayback(true);
		}
		if (_lyricsCoverLbl) {
			if (img.isNull()) {
				_lyricsCoverLbl->setPixmap(QPixmap());
				_lyricsCoverLbl->setText(u"♫"_q);
			} else {
				_lyricsCoverLbl->setText(QString());
				_lyricsCoverLbl->setPixmap(MakeRoundedCoverPixmap(img, 52, 12));
			}
		}
		if (!_dockCoverLbl) return;
		if (img.isNull()) {
			_dockCoverLbl->setPixmap(QPixmap());
			_dockCoverLbl->setText(u"♫"_q);
			return;
		}
		_dockCoverLbl->setText(QString());
		_dockCoverLbl->setPixmap(MakeRoundedCoverPixmap(img, 46, 10));
	}

	[[nodiscard]] QString coverDiskPath(const QString &url) const {
		const QString dir = QDir(MusicCacheDir()).filePath(u"covers"_q);
		const QString hash = QString::fromLatin1(
			QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha1).toHex().left(20));
		return QDir(dir).filePath(hash + u".jpg"_q);
	}

	void storeCoverPixmap(const QString &url, const QImage &img, bool saveToDisk) {
		if (url.isEmpty() || img.isNull()) return;
		if (!_coverPixmaps.contains(url)) {
			_coverLruOrder.append(url);
		}
		_coverPixmaps.insert(url, MakeRoundedCoverPixmap(img, 44, 9));
		_coverFailed.remove(url);
		while (_coverPixmaps.size() > 2000 && !_coverLruOrder.isEmpty()) {
			const QString oldest = _coverLruOrder.takeFirst();
			if (oldest != url) _coverPixmaps.remove(oldest);
		}
		if (saveToDisk) {
			const QString path = coverDiskPath(url);
			if (!QFileInfo::exists(path)) {
				QDir().mkpath(QFileInfo(path).absolutePath());
				img.scaled(96, 96, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation)
					.save(path, "JPG", 82);
			}
		}
		if (_recentMosaicImages.size() < 12) {
			_recentMosaicImages.push_back(img.scaled(96, 96, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
			updateVibeMosaics();
		}
	}

	// Async LRU Cover Art Cache with viewport priority, disk cache, proxy/retry fallback!
	void requestCoverArt(const QString &url, bool highPriority = false) {
		if (url.isEmpty() || _coverPixmaps.contains(url) || _coverInFlight.contains(url) || _coverFailed.contains(url)) {
			return;
		}
		// 1. Instant hit from local disk cover cache (0 ms, zero network!)
		const QString diskPath = coverDiskPath(url);
		if (QFileInfo::exists(diskPath)) {
			QImage cached;
			if (cached.load(diskPath)) {
				storeCoverPixmap(url, cached, false);
				return;
			}
		}
		if (_coverQueuedSet.contains(url)) {
			if (highPriority) {
				_coverPending.removeOne(url);
				_coverPending.prepend(url);
			}
			return;
		}
		if (highPriority) {
			_coverPending.prepend(url);
			_coverQueuedSet.insert(url);
			while (_coverPending.size() > 260) {
				const QString dropped = _coverPending.takeLast();
				_coverQueuedSet.remove(dropped);
			}
		} else if (_coverPending.size() < 240) {
			_coverPending.append(url);
			_coverQueuedSet.insert(url);
		}
		pumpCoverQueue();
	}

	void pumpCoverQueue() {
		while (_coverInFlight.size() < 8 && !_coverPending.isEmpty()) {
			const QString url = _coverPending.takeFirst();
			_coverQueuedSet.remove(url);
			if (_coverPixmaps.contains(url) || _coverInFlight.contains(url) || _coverFailed.contains(url)) continue;
			_coverInFlight.insert(url);

			// For 44x44 list thumbs, SoundCloud -t200x200 is ~5x smaller & much less prone to ISP throttling than -t500x500!
			QString fetchUrl = url;
			if (fetchUrl.contains(u"sndcdn.com"_q, Qt::CaseInsensitive)) {
				fetchUrl.replace(u"-t500x500."_q, u"-t200x200."_q);
			}

			auto startReq = std::make_shared<Fn<void(QString, int)>>();
			const auto weak = QPointer<MusicHubWidget>(this);
			*startReq = [weak, url, startReq](QString targetUrl, int attempt) {
				if (!weak) return;
				auto *mgr = weak->coverNetForUrl(targetUrl);
				if (attempt > 0 && weak->_proxyMgr && weak->_proxyMgr->hasWorkingProxy()) {
					weak->_proxyMgr->applyTo(weak->_proxyNet);
					mgr = weak->_proxyNet;
				}
				QNetworkRequest req((QUrl(targetUrl)));
				req.setTransferTimeout(9000);
				req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
				req.setRawHeader("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36");
				auto *rep = mgr->get(req);
				connect(rep, &QNetworkReply::finished, weak, [weak, rep, url, targetUrl, attempt, startReq] {
					rep->deleteLater();
					if (!weak) return;
					if (rep->error() == QNetworkReply::NoError) {
						QImage img;
						if (img.loadFromData(rep->readAll())) {
							weak->_coverInFlight.remove(url);
							weak->storeCoverPixmap(url, img, true);
							if (weak->_trackList) weak->_trackList->viewport()->update();
							if (weak->_artistTracksList) weak->_artistTracksList->viewport()->update();
							if (weak->_plTracksList) weak->_plTracksList->viewport()->update();
							weak->pumpCoverQueue();
							return;
						}
					}
					if (attempt == 0) {
						QString nextUrl = targetUrl;
						if (nextUrl.contains(u"-t200x200."_q)) {
							nextUrl.replace(u"-t200x200."_q, u"-large."_q);
						} else if (nextUrl != url) {
							nextUrl = url;
						}
						(*startReq)(nextUrl, 1);
						return;
					}
					weak->_coverInFlight.remove(url);
					weak->_coverFailed.insert(url);
					weak->pumpCoverQueue();
				});
			};
			(*startReq)(fetchUrl, 0);
		}
	}

	void autoLookupCoverForPlayingTrack(const QString &artist, const QString &title) {
		const QString key = (artist + u" | "_q + title).trimmed().toLower();
		if (title.isEmpty() || key == _lastAutoCoverKey) return;
		_lastAutoCoverKey = key;
		QUrl url(u"https://itunes.apple.com/search"_q);
		QUrlQuery q;
		q.addQueryItem(u"term"_q, (artist == u"Telegram Player"_q || artist == u"Telegram Audio"_q) ? title : (artist + u" "_q + title));
		q.addQueryItem(u"media"_q, u"music"_q);
		q.addQueryItem(u"entity"_q, u"song"_q);
		q.addQueryItem(u"limit"_q, u"1"_q);
		url.setQuery(q);
		QNetworkRequest req(url);
		req.setTransferTimeout(4000);
		auto *rep = _net->get(req);
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(rep, &QNetworkReply::finished, this, [=] {
			rep->deleteLater();
			if (!weak || rep->error() != QNetworkReply::NoError || weak->_lastAutoCoverKey != key) return;
			const auto arr = QJsonDocument::fromJson(rep->readAll()).object()[u"results"_q].toArray();
			if (arr.isEmpty()) return;
			QString art = arr.first().toObject()[u"artworkUrl100"_q].toString();
			if (!art.isEmpty()) {
				art.replace(u"100x100"_q, u"400x400"_q);
				weak->fetchHeroCover(art);
			}
		});
	}

	void updateVibeMosaics() {
		if (_vibeCards.empty() || _recentMosaicImages.empty()) return;
		const int n = int(_recentMosaicImages.size());
		for (int c = 0; c < int(_vibeCards.size()); ++c) {
			std::vector<QImage> slice;
			for (int k = 0; k < 3; ++k) {
				slice.push_back(_recentMosaicImages[(c * 3 + k) % n]);
			}
			_vibeCards[c]->setMosaicImages(slice);
		}
	}

	void showWaveTuneMenu(QWidget *anchor) {
		QMenu menu(this);
		auto *moodMenu = menu.addMenu(u"Настроение волны (%1)"_q.arg(Current().waveMood));
		for (const auto &m : { u"any"_q, u"chill"_q, u"energetic"_q, u"focus"_q, u"phonk"_q, u"sad"_q }) {
			auto *a = moodMenu->addAction(m);
			a->setCheckable(true);
			a->setChecked(Current().waveMood == m);
			connect(a, &QAction::triggered, this, [=] {
				Current().waveMood = m; Save();
				ShowToast(u"Настроение волны: "_q + m);
			});
		}
		auto *langMenu = menu.addMenu(u"Язык волны (%1)"_q.arg(Current().waveLanguage));
		for (const auto &l : { u"any"_q, u"ru"_q, u"foreign"_q }) {
			auto *a = langMenu->addAction(l);
			a->setCheckable(true);
			a->setChecked(Current().waveLanguage == l);
			connect(a, &QAction::triggered, this, [=] {
				Current().waveLanguage = l; Save();
				ShowToast(u"Язык волны: "_q + l);
			});
		}
		auto *platMenu = menu.addMenu(Current().wavePlatforms.isEmpty()
			? u"Площадки радио/волны (Все)"_q
			: u"Площадки радио/волны (%1)"_q.arg(Current().wavePlatforms.join(u", "_q).toUpper()));
		auto *allPlatAct = platMenu->addAction(u"Все площадки"_q);
		allPlatAct->setCheckable(true);
		allPlatAct->setChecked(Current().wavePlatforms.isEmpty());
		connect(allPlatAct, &QAction::triggered, this, [=] {
			Current().wavePlatforms.clear();
			Save();
			ShowToast(u"Радио и Волна: все площадки"_q);
		});
		platMenu->addSeparator();
		const std::vector<std::pair<QString, QString>> wavePlats = {
			{ u"sc"_q, u"SoundCloud"_q },
			{ u"vk"_q, u"VK Музыка"_q },
			{ u"ym"_q, u"Яндекс Музыка"_q },
			{ u"tg"_q, u"Telegram"_q },
			{ u"local"_q, u"Локальные файлы"_q },
		};
		for (const auto &[pid, plbl] : wavePlats) {
			auto *a = platMenu->addAction(plbl);
			a->setCheckable(true);
			a->setChecked(Current().wavePlatforms.contains(pid));
			connect(a, &QAction::triggered, this, [=, key = pid] {
				if (Current().wavePlatforms.contains(key)) Current().wavePlatforms.removeAll(key);
				else Current().wavePlatforms.append(key);
				Save();
				ShowToast(Current().wavePlatforms.isEmpty()
					? u"Радио и Волна: все площадки"_q
					: u"Площадки радио: "_q + Current().wavePlatforms.join(u", "_q).toUpper());
			});
		}
		menu.addAction(u"🎯  Волна по конкретному артисту…"_q, this, [=] {
			bool ok = false;
			const QString artistName = QInputDialog::getText(
				this,
				u"Волна по артисту"_q,
				u"Введите имя артиста (Deezer / SoundCloud /related):"_q,
				QLineEdit::Normal,
				_currentLocalTrack.artist,
				&ok);
			if (!ok || artistName.trimmed().isEmpty()) return;
			CanonicalTrackMeta seed;
			seed.artists = { artistName.trimmed() };
			seed.title = artistName.trimmed();
			startRelatedLocalWave(u"Волна · "_q + artistName.trimmed(), seed, false);
		});
		menu.addSeparator();
		auto *skinMenu = menu.addMenu(u"Тема плеера (10 стилей)"_q);
		struct ThemeEntry { QString id; QString label; };
		const std::vector<ThemeEntry> themes = {
			{ u"obsidian_dot"_q, u"Obsidian Dot (Nothing OLED)"_q },
			{ u"liquid_glass"_q, u"Liquid Glass (Стекло · Аврора)"_q },
			{ u"vinyl_studio"_q, u"Vinyl Studio (Винил 33⅓ RPM)"_q },
			{ u"cyber_synth"_q, u"Cyber Synth (3D Неон · CRT)"_q },
			{ u"aurora_mist"_q, u"Aurora Mist (Сфера · Боке)"_q },
			{ u"midnight_velvet"_q, u"Midnight Velvet (Бархат · Золото)"_q },
			{ u"nordic_frost"_q, u"Nordic Frost (Скандинавский лёд)"_q },
			{ u"monolith_pro"_q, u"Monolith Pro (Мастеринг VU)"_q },
			{ u"solaris_sunset"_q, u"Solaris Sunset (Закат · Шёлк)"_q },
			{ u"paper_minimal"_q, u"Paper Minimal (Светлая)"_q },
		};
		for (const auto &th : themes) {
			auto *a = skinMenu->addAction(th.label);
			a->setCheckable(true);
			a->setChecked(Current().theme.themeId == th.id);
			connect(a, &QAction::triggered, this, [=] {
				Current().theme.themeId = th.id;
				Current().eq.playerSkin = th.id;
				Save();
				applySkin();
				NotifyThemeSettingsChanged();
			});
		}
		skinMenu->addSeparator();
		skinMenu->addAction(u"✦  Кастомизация, шрифты, макет и верхняя панель…"_q, this, [=] {
			switchTab(3);
		});
		if (anchor) {
			menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height() + 6)));
		}
	}

	void showTrackContextMenu(const QPoint &pos) {
		if (!_trackList) return;
		const auto idx = _trackList->indexAt(pos);
		if (!idx.isValid()) return;
		_trackList->setCurrentIndex(idx);
		const int r = idx.row();
		if (r < 0 || r >= int(_rows.size())) return;

		const auto mt = musicTrackForRow(r);
		const bool liked = !mt.title.isEmpty() && IsTrackLiked(mt.artist, mt.title);

		QMenu menu(this);
		menu.addAction(u"▶  Воспроизвести"_q, this, [=] { playSelectedRow(); });
		menu.addAction(liked ? u"💔  Убрать из Любимых"_q : u"♥  Добавить в Любимые"_q, this, [=] {
			toggleLikeRow(r);
		});
		menu.addAction(u"+  Добавить в очередь"_q, this, [=] { enqueueSelectedRowManual(); });
		menu.addAction(u"📻  Радио по треку"_q, this, [=] { startTrackRadioFromSelected(); });
		menu.addSeparator();
		menu.addAction(u"👤  Карточка артиста"_q, this, [=] { openArtistCardForSelectedRow(); });
		menu.addAction(u"📜  Текст песни (LRCLIB)"_q, this, [=] { openLyricsForSelectedOrCurrent(); });
		menu.addSeparator();
		menu.addAction(u"+  В плейлист…"_q, this, [=] { addSelectedRowToPlaylist(); });
		menu.addAction(u"⬇  Сохранить на диск"_q, this, [=] { downloadSelectedRow(); });
		menu.addAction(u"★  Переслать в Избранное"_q, this, [=] { sendSelectedRowToSaved(); });
		menu.addAction(u"✈  Отправить трек в чат…"_q, this, [=] { sendSelectedRowToChat(); });
		menu.addAction(u"🎧  Комната с друзьями…"_q, this, [=] {
			if (!mt.title.isEmpty()) startListeningPartyFromTrack(mt);
		});
		menu.addAction(u"🖼  Сохранить обложку (HD)…"_q, this, [=] { saveHdCoverForRow(r); });
		if (_rows[r].kind != UnifiedRow::Kind::Telegram && _rows[r].kind != UnifiedRow::Kind::Local) {
			menu.addAction(u"🔄  Другой вариант (yt-dlp)…"_q, this, [=] {
				if (!mt.title.isEmpty()) openAlternativeVersionDialog(mt);
			});
		}
		if (_rows[r].kind == UnifiedRow::Kind::Telegram && _rows[r].index >= 0 && _rows[r].index < int(_tgTracks.size())) {
			menu.addAction(u"📌  Закрепить в профиль Telegram"_q, this, [=] {
				const auto &tg = _tgTracks[_rows[r].index];
				if (tg.doc) {
					tg.doc->session().data().savedMusic().save(tg.doc, Data::FileOriginMessage(tg.fullId));
					ShowToast(u"📌 Трек Telegram закреплён в профиле!"_q);
				}
			});
		}
		menu.addSeparator();
		menu.addAction(u"👎  Дизлайк артиста"_q, this, [=] { dislikeRowOrCurrent(r); });
		if (_rows[r].kind == UnifiedRow::Kind::Local && _rows[r].index >= 0) {
			menu.addAction(u"🗑  Убрать из библиотеки"_q, this, [=] {
				if (_rows[r].index < int(Current().library.size())) {
					Current().library.erase(Current().library.begin() + _rows[r].index);
					Save();
					refreshCombinedList();
				}
			});
		}
		menu.exec(_trackList->viewport()->mapToGlobal(pos));
	}

	void clearSearchAndShowHome() {
		if (_searchEdit && !_searchEdit->text().isEmpty()) {
			_searchEdit->clear();
		} else {
			updateHomeVsSearchMode(false);
		}
	}

	void updateHomeVsSearchMode(bool searching) {
		if (_homeSection) _homeSection->setVisible(!searching);
		if (_searchHeaderRow) _searchHeaderRow->setVisible(searching);
		if (_recentTitleLbl) {
			if (searching) {
				_recentTitleLbl->setText(u"Результаты поиска"_q);
			} else if (!_activeHomeFilterLabel.isEmpty()) {
				_recentTitleLbl->setText(_activeHomeFilterLabel);
			} else {
				_recentTitleLbl->setText(u"Недавнее  ›"_q);
			}
		}
		if (_trackList && _trackDelegate) {
			const auto &dens = Current().theme.rowDensity;
			const int rowH = (dens == u"compact"_q) ? 46 : (dens == u"cozy"_q ? 66 : 56);
			const bool useGrid = !searching || (_searchType == u"all"_q || _searchType == u"tracks"_q);
			if (useGrid) {
				_trackList->setViewMode(QListView::IconMode);
				_trackList->setFlow(QListView::LeftToRight);
				_trackList->setWrapping(true);
				_trackList->setResizeMode(QListView::Adjust);
				_trackList->setMovement(QListView::Static);
				_trackList->setSpacing(4);
				_trackList->setGridSize(QSize(420, rowH + 4));
				_trackDelegate->setGridCellSize(QSize(412, rowH));
			} else {
				_trackList->setViewMode(QListView::ListMode);
				_trackList->setFlow(QListView::TopToBottom);
				_trackList->setWrapping(false);
				_trackList->setSpacing(2);
				_trackList->setGridSize(QSize());
				_trackDelegate->setGridCellSize(QSize());
			}
		}
	}

	void switchTab(int pageIdx) {
		pageIdx = std::clamp(pageIdx, 0, _stack->count() - 1);
		if (pageIdx == 7 && _stack->currentIndex() != 7) {
			_tabBeforeLyrics = _stack->currentIndex();
		}
		_stack->setCurrentIndex(pageIdx);
		for (int i = 0; i < int(_navBtns.size()); ++i) {
			_navBtns[i]->setChecked(i == pageIdx);
		}
		if (pageIdx == 6) {
			refreshSettingsTab();
		}
	}

	QWidget *buildLyricsTab() {
		auto *page = new QFrame(this);
		page->setObjectName(u"Card"_q);
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(18, 14, 18, 14);
		lay->setSpacing(10);

		auto *hdr = new QHBoxLayout();
		hdr->setSpacing(12);
		_lyricsCoverLbl = new QLabel(u"♫"_q, page);
		_lyricsCoverLbl->setFixedSize(52, 52);
		_lyricsCoverLbl->setAlignment(Qt::AlignCenter);
		_lyricsCoverLbl->setStyleSheet(u"font-size: 20px; font-weight: 800; background: rgba(255,255,255,0.08); border-radius: 12px;"_q);
		hdr->addWidget(_lyricsCoverLbl);

		auto *metaCol = new QVBoxLayout();
		metaCol->setSpacing(2);
		_lyricsTitleLbl = new QLabel(u"Караоке и текст песни"_q, page);
		_lyricsTitleLbl->setStyleSheet(u"font-size: 16px; font-weight: 800;"_q);
		_lyricsArtistLbl = new QLabel(u"Включите трек, чтобы увидеть синхротекст"_q, page);
		_lyricsArtistLbl->setObjectName(u"Muted"_q);
		metaCol->addWidget(_lyricsTitleLbl);
		metaCol->addWidget(_lyricsArtistLbl);
		hdr->addLayout(metaCol, 1);

		_lyricsModeLbl = new QLabel(u"LRCLIB"_q, page);
		_lyricsModeLbl->setStyleSheet(u"font-size: 11px; font-weight: 700; padding: 4px 9px; border-radius: 10px; background: rgba(99,102,241,0.22); color: #c7d2fe;"_q);
		hdr->addWidget(_lyricsModeLbl);

		auto *reSearchBtn = new QPushButton(u"↻ Уточнить"_q, page);
		reSearchBtn->setToolTip(u"Поиск текста песни вручную в LRCLIB"_q);
		connect(reSearchBtn, &QPushButton::clicked, this, [=] {
			bool ok = false;
			const QString cur = _lyricsArtistLbl->text() + u" "_q + _lyricsTitleLbl->text();
			const QString q = QInputDialog::getText(this, u"Поиск текста (LRCLIB)"_q, u"Запрос (Исполнитель Название):"_q, QLineEdit::Normal, cur.trimmed(), &ok);
			if (ok && !q.trimmed().isEmpty()) {
				fetchLyricsInline(QString(), q.trimmed(), QString(), 0, true);
			}
		});
		hdr->addWidget(reSearchBtn);

		auto *copyBtn = new QPushButton(u"📋 Копировать"_q, page);
		connect(copyBtn, &QPushButton::clicked, this, [=] {
			if (!_lyricsRawText.isEmpty()) {
				QGuiApplication::clipboard()->setText(_lyricsRawText);
				ShowToast(u"Текст песни скопирован в буфер."_q);
			}
		});
		hdr->addWidget(copyBtn);

		auto *backBtn = new QPushButton(u"← Назад"_q, page);
		connect(backBtn, &QPushButton::clicked, this, [=] { switchTab(_tabBeforeLyrics); });
		hdr->addWidget(backBtn);
		lay->addLayout(hdr);

		_lyricsList = new QListWidget(page);
		_karaokeDelegate = new KaraokeLyricDelegate(_lyricsList);
		_lyricsList->setItemDelegate(_karaokeDelegate);
		_lyricsList->setMouseTracking(true);
		_lyricsList->setSelectionMode(QAbstractItemView::NoSelection);
		_lyricsList->setFocusPolicy(Qt::NoFocus);
		_lyricsList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		_lyricsList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
		_lyricsList->setWordWrap(true);
		_lyricsList->setSpacing(4);
		_lyricsList->setStyleSheet(u"QListWidget { background: transparent; border: none; }"_q);
		connect(_lyricsList, &QListWidget::itemClicked, this, [=](QListWidgetItem *item) {
			if (!_lyricsIsSynced || !item) return;
			const int row = _lyricsList->row(item);
			if (row < 0 || row >= int(_syncedLines.size())) return;
			const double sec = _syncedLines[row].timeSec;
			if (sec < 0.0) return;
			if (_mode == Mode::LocalEq && !_currentLocalTrack.localPath.isEmpty() && _totalDurSec > 0.5) {
				const double target = std::clamp(sec, 0.0, std::max(0.0, _totalDurSec - 0.5));
				_currentPosSec = target;
				startLocalTrack(_currentLocalTrack, target);
				updateKaraokeHighlight(target);
			} else if (_mode == Mode::TelegramLive) {
				const auto st = ::Media::Player::instance()->getState(AudioMsgId::Type::Song);
				if (st.length > 0 && st.frequency > 0) {
					const double dur = double(st.length) / double(st.frequency);
					if (dur > 0.5) {
						::Media::Player::instance()->finishSeeking(AudioMsgId::Type::Song, std::clamp(sec / dur, 0.0, 0.995));
					}
				}
			}
		});
		lay->addWidget(_lyricsList, 1);

		auto *foot = new QLabel(u"Подсказка: кликните по любой строчке синхротекста, чтобы мгновенно перемотать трек на этот момент."_q, page);
		foot->setObjectName(u"Muted"_q);
		foot->setAlignment(Qt::AlignCenter);
		lay->addWidget(foot);
		return page;
	}

	void setLyricsContent(const QString &artist, const QString &title, const QString &rawText) {
		_lyricsRawText = rawText;
		if (_lyricsTitleLbl) _lyricsTitleLbl->setText(title.isEmpty() ? u"Текст песни"_q : title);
		if (_lyricsArtistLbl) _lyricsArtistLbl->setText(artist.isEmpty() ? u"Неизвестный артист"_q : artist);
		if (_lyricsCoverLbl && _hero && !_hero->cover().isNull()) {
			_lyricsCoverLbl->setText(QString());
			_lyricsCoverLbl->setPixmap(MakeRoundedCoverPixmap(_hero->cover(), 52, 12));
		}
		bool synced = false;
		_syncedLines = ParseSyncedLrc(rawText, &synced);
		_lyricsIsSynced = synced;
		_activeLyricRow = -1;
		if (_karaokeDelegate) _karaokeDelegate->setActiveRow(-1);
		if (_lyricsModeLbl) {
			_lyricsModeLbl->setText(synced ? u"✦ КАРАОКЕ (SYNC)"_q : u"ТЕКСТ (PLAIN)"_q);
		}
		if (_lyricsList) {
			_lyricsList->clear();
			for (const auto &line : _syncedLines) {
				auto *it = new QListWidgetItem(line.text, _lyricsList);
				if (synced && line.timeSec >= 0.0) {
					it->setToolTip(u"Перемотать на %1"_q.arg(FormatSec(int(std::floor(line.timeSec)))));
				}
			}
		}
		if (synced) {
			updateKaraokeHighlight(_currentPosSec);
		}
	}

	void updateKaraokeHighlight(double posSec) {
		if (!_lyricsIsSynced || _syncedLines.empty() || !_lyricsList || !_karaokeDelegate) return;
		int active = -1;
		for (int i = 0; i < int(_syncedLines.size()); ++i) {
			if (_syncedLines[i].timeSec <= posSec + 0.15) {
				active = i;
			} else {
				break;
			}
		}
		if (active == _activeLyricRow) return;
		_activeLyricRow = active;
		_karaokeDelegate->setActiveRow(active);
		_lyricsList->doItemsLayout();
		if (active >= 0 && active < _lyricsList->count()) {
			_lyricsList->scrollToItem(_lyricsList->item(active), QAbstractItemView::PositionAtCenter);
		}
		_lyricsList->viewport()->update();
	}

	QWidget *buildMainTab() {
		auto *page = new QWidget(this);
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(10);

		// --- HOME SECTION (Dot-Matrix Hero + 4 Halftone Vibe Cards — collapses cleanly when searching!) ---
		_homeSection = new QWidget(page);
		auto *hl = new QVBoxLayout(_homeSection);
		hl->setContentsMargins(0, 0, 0, 0);
		hl->setSpacing(12);

		_hero = new HeroVisualizerWidget(
			_homeSection,
			[=] { startPersonalWave(u"Моя волна"_q); },
			[=](QWidget *anchor) { showWaveTuneMenu(anchor); });
		_hero->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(_hero, &QWidget::customContextMenuRequested, this, [=](const QPoint &pt) {
			showActiveTrackContextMenu(_hero->mapToGlobal(pt));
		});
		hl->addWidget(_hero);

		auto *cardsRow = new QHBoxLayout();
		cardsRow->setSpacing(12);
		struct CardDef { QString title; QString sub; QColor c1, c2, c3; Fn<void()> action; };
		const std::vector<CardDef> defs = {
			{ u"Для вас"_q, u"Персональная волна по вкусу"_q, QColor(0x94, 0xa3, 0xb8), QColor(0x63, 0x66, 0xf1), QColor(0x38, 0xbd, 0xf8),
				[=] { startPersonalWave(u"Для вас"_q); } },
			{ u"Открытия"_q, u"Свежие треки и новинки"_q, QColor(0x10, 0xb9, 0x81), QColor(0x06, 0xb6, 0xd4), QColor(0x8b, 0x5c, 0xf6),
				[=] { Current().waveMood = u"energetic"_q; Save(); startPersonalWave(u"Открытия"_q); } },
			{ u"Новые имена"_q, u"Андеграунд · фонк · инди"_q, QColor(0xf4, 0x3f, 0x5e), QColor(0xa8, 0x55, 0xf7), QColor(0xf5, 0x9e, 0x0b),
				[=] { Current().waveMood = u"phonk"_q; Save(); startPersonalWave(u"Новые имена"_q); } },
			{ u"Вкус по треку"_q, u"Мгновенное радио по текущему"_q, QColor(0xec, 0x48, 0x99), QColor(0x63, 0x66, 0xf1), QColor(0x22, 0xc5, 0x5e),
				[=] { startTrackRadioFromSelected(); } },
		};
		for (const auto &d : defs) {
			auto *c = new VibeMosaicCard(d.title, d.sub, d.c1, d.c2, d.c3, d.action, _homeSection);
			cardsRow->addWidget(c, 1);
			_vibeCards.push_back(c);
		}
		hl->addLayout(cardsRow);

		// --- PER-PLATFORM LIKED / FAVORITES PLAYLISTS SHELF (Dynamic!) ---
		auto *likedBar = new QWidget(_homeSection);
		_likedShelfLay = new QHBoxLayout(likedBar);
		_likedShelfLay->setContentsMargins(0, 2, 0, 0);
		_likedShelfLay->setSpacing(6);
		hl->addWidget(likedBar);
		lay->addWidget(_homeSection);

		// --- SEARCH FILTERS BAR (Visible only when user types a search query!) ---
		_searchHeaderRow = new QWidget(page);
		_searchHeaderRow->setVisible(false);
		auto *shl = new QVBoxLayout(_searchHeaderRow);
		shl->setContentsMargins(0, 0, 0, 0);
		shl->setSpacing(6);

		auto *typeRow = new QHBoxLayout();
		typeRow->setSpacing(6);
		const std::vector<std::pair<QString, QString>> searchTabs = {
			{ u"Все"_q, u"all"_q }, { u"Треки"_q, u"tracks"_q }, { u"Артисты"_q, u"artists"_q },
			{ u"Альбомы"_q, u"albums"_q }, { u"Плейлисты"_q, u"playlists"_q }, { u"По тексту"_q, u"lyrics"_q },
		};
		for (const auto &[lbl, st] : searchTabs) {
			auto *tb = new QPushButton(lbl, _searchHeaderRow);
			tb->setObjectName(u"WaveChip"_q);
			tb->setCheckable(true);
			tb->setChecked(st == u"all"_q);
			connect(tb, &QPushButton::clicked, this, [=, typeKey = st] {
				_searchType = typeKey;
				for (auto *b : _searchTypeChips) b->setChecked(b == tb);
				updateHomeVsSearchMode(_searchEdit && !_searchEdit->text().trimmed().isEmpty());
				if (_searchEdit && !_searchEdit->text().trimmed().isEmpty()) {
					runUnifiedSearch(_searchEdit->text().trimmed());
				} else {
					refreshCombinedList();
				}
			});
			typeRow->addWidget(tb);
			_searchTypeChips.push_back(tb);
		}
		typeRow->addStretch(1);
		_explicitPreviewBtn = new QPushButton(u"▶ Превью 30с"_q, _searchHeaderRow);
		_explicitPreviewBtn->setObjectName(u"GlassPill"_q);
		_explicitPreviewBtn->setVisible(false);
		_explicitPreviewBtn->setToolTip(u"Явный запуск 30-секундного превью (полная версия не найдена)"_q);
		connect(_explicitPreviewBtn, &QPushButton::clicked, this, [=] { playExplicitPreviewOnly(); });
		typeRow->addWidget(_explicitPreviewBtn);
		shl->addLayout(typeRow);

		// Multi-select Platform Filter Row (choose 1 or ANY combination of platforms!)
		auto *platRow = new QHBoxLayout();
		platRow->setSpacing(5);
		auto *pLbl = new QLabel(u"Площадки:"_q, _searchHeaderRow);
		pLbl->setObjectName(u"Muted"_q);
		platRow->addWidget(pLbl);
		const std::vector<std::pair<QString, QString>> searchPlats = {
			{ u"Все"_q, QString() },
			{ u"Telegram"_q, u"tg"_q },
			{ u"VK"_q, u"vk"_q },
			{ u"SoundCloud"_q, u"sc"_q },
			{ u"Яндекс"_q, u"ym"_q },
			{ u"iTunes / Deezer"_q, u"itunes"_q },
			{ u"Audius"_q, u"audius"_q },
			{ u"Локальные"_q, u"local"_q },
		};
		_platformFilterChips.clear();
		for (const auto &[plLbl, plKey] : searchPlats) {
			auto *pb = new QPushButton(plLbl, _searchHeaderRow);
			pb->setObjectName(u"PlatformChip"_q);
			pb->setCheckable(true);
			pb->setProperty("platKey", plKey);
			connect(pb, &QPushButton::clicked, this, [=, key = plKey] {
				if (key.isEmpty()) {
					Current().searchPlatforms.clear();
				} else {
					if (Current().searchPlatforms.contains(key)) Current().searchPlatforms.removeAll(key);
					else Current().searchPlatforms.append(key);
				}
				Save();
				syncPlatformFilterChips();
				refreshCombinedList();
			});
			platRow->addWidget(pb);
			_platformFilterChips.push_back(pb);
		}
		platRow->addStretch(1);
		shl->addLayout(platRow);
		syncPlatformFilterChips();

		// TopResult Card
		_topResultFrame = new QFrame(_searchHeaderRow);
		_topResultFrame->setObjectName(u"Card"_q);
		_topResultFrame->setVisible(false);
		auto *trl = new QHBoxLayout(_topResultFrame);
		trl->setContentsMargins(14, 10, 14, 10);
		trl->setSpacing(10);
		auto *trMeta = new QVBoxLayout();
		trMeta->setSpacing(2);
		_topResultTitle = new QLabel(u"Top Result"_q, _topResultFrame);
		_topResultTitle->setStyleSheet(u"font-size: 14px; font-weight: 800; color: #ffffff;"_q);
		_topResultSub = new QLabel(QString(), _topResultFrame);
		_topResultSub->setObjectName(u"Muted"_q);
		trMeta->addWidget(_topResultTitle);
		trMeta->addWidget(_topResultSub);
		trl->addLayout(trMeta, 1);
		_topResultActionBtn = new QPushButton(u"▶ Слушать"_q, _topResultFrame);
		_topResultActionBtn->setObjectName(u"AccentBtn"_q);
		connect(_topResultActionBtn, &QPushButton::clicked, this, [=] { activateTopResult(); });
		trl->addWidget(_topResultActionBtn);
		shl->addWidget(_topResultFrame);
		lay->addWidget(_searchHeaderRow);

		// --- SECTION HEADER ("Недавнее ›" + live source counts + subtle "+ Файл" / "+ Папка") ---
		auto *secRow = new QHBoxLayout();
		secRow->setSpacing(8);
		_recentTitleLbl = new QLabel(u"Недавнее  ›"_q, page);
		_recentTitleLbl->setObjectName(u"SectionTitle"_q);
		secRow->addWidget(_recentTitleLbl);
		_statusLbl = new QLabel(QString(), page);
		_statusLbl->setObjectName(u"Muted"_q);
		secRow->addWidget(_statusLbl);
		secRow->addStretch(1);

		auto *addFileBtn = new QPushButton(u"+ Файл"_q, page);
		addFileBtn->setObjectName(u"GlassPill"_q);
		connect(addFileBtn, &QPushButton::clicked, this, [=] {
			const auto files = QFileDialog::getOpenFileNames(
				this, u"Add Audio Files"_q, QString(),
				u"Audio (*.mp3 *.flac *.wav *.ogg *.opus *.m4a *.aac);;All (*)"_q);
			if (files.isEmpty()) return;
			for (const auto &f : files) Current().library.push_back(ProbeAudioTrack(f));
			Save();
			refreshCombinedList();
		});

		auto *addDirBtn = new QPushButton(u"+ Папка"_q, page);
		addDirBtn->setObjectName(u"GlassPill"_q);
		connect(addDirBtn, &QPushButton::clicked, this, [=] {
			const auto dir = QFileDialog::getExistingDirectory(this, u"Scan Music Folder"_q);
			if (dir.isEmpty()) return;
			static const QStringList exts = { u"mp3"_q, u"flac"_q, u"wav"_q, u"ogg"_q, u"opus"_q, u"m4a"_q };
			QDirIterator it(dir, QDir::Files, QDirIterator::Subdirectories);
			int added = 0;
			while (it.hasNext() && added < 200) {
				const auto path = it.next();
				if (exts.contains(QFileInfo(path).suffix().toLower())) {
					Current().library.push_back(ProbeAudioTrack(path));
					++added;
				}
			}
			Save();
			refreshCombinedList();
		});
		secRow->addWidget(addFileBtn);
		secRow->addWidget(addDirBtn);
		lay->addLayout(secRow);

		// --- 2-COLUMN COMPACT TRACK GRID (Real Async 44x44 Album Art + 1-Click Play + Context Menu!) ---
		_trackList = new QListWidget(page);
		_trackList->setItemDelegate(_trackDelegate);
		_trackList->setMouseTracking(true);
		_trackList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		_trackList->setTextElideMode(Qt::ElideRight);
		_trackList->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(_trackList, &QListWidget::customContextMenuRequested, this, [=](const QPoint &pos) {
			showTrackContextMenu(pos);
		});
		new LeftClickPlayFilter(_trackList, [=] { playSelectedRow(); }, [=](int row) { toggleLikeRow(row); });
		lay->addWidget(_trackList, 1);

		updateHomeVsSearchMode(false);
		return page;
	}

	QWidget *buildArtistTab() {
		auto *page = new QWidget(this);
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(8);

		auto *searchRow = new QHBoxLayout();
		_artistSearchEdit = new QLineEdit(page);
		_artistSearchEdit->setPlaceholderText(u"Type artist name (e.g. ONDA ANDAR, Kordhell, Miyagi, Weeknd)…"_q);
		connect(_artistSearchEdit, &QLineEdit::returnPressed, this, [=] { loadArtistByName(_artistSearchEdit->text().trimmed()); });
		auto *goBtn = new QPushButton(u"Open Artist"_q, page);
		goBtn->setObjectName(u"AccentBtn"_q);
		connect(goBtn, &QPushButton::clicked, this, [=] { loadArtistByName(_artistSearchEdit->text().trimmed()); });
		searchRow->addWidget(_artistSearchEdit, 1);
		searchRow->addWidget(goBtn);
		lay->addLayout(searchRow);

		// Artist Hero Card
		auto *card = new QFrame(page);
		card->setObjectName(u"Card"_q);
		auto *cl = new QHBoxLayout(card);
		cl->setContentsMargins(12, 10, 12, 10);
		cl->setSpacing(12);

		_artistAvatarLbl = new QLabel(u"👤"_q, card);
		_artistAvatarLbl->setFixedSize(76, 76);
		_artistAvatarLbl->setAlignment(Qt::AlignCenter);
		_artistAvatarLbl->setStyleSheet(u"font-size: 32px; background: rgba(255,255,255,0.06); border-radius: 38px;"_q);
		cl->addWidget(_artistAvatarLbl);

		auto *meta = new QVBoxLayout();
		meta->setSpacing(3);
		_artistNameLbl = new QLabel(u"Select any track → Artist Card, or search an artist above"_q, card);
		_artistNameLbl->setStyleSheet(u"font-size: 16px; font-weight: 700;"_q);
		_artistStatsLbl = new QLabel(u"Public discography & Top Tracks (Deezer Public API + Telegram match)"_q, card);
		_artistStatsLbl->setObjectName(u"Muted"_q);
		meta->addWidget(_artistNameLbl);
		meta->addWidget(_artistStatsLbl);
		cl->addLayout(meta, 1);

		auto *tgArtBtn = new QPushButton(u"🔍 Find All Tracks"_q, card);
		connect(tgArtBtn, &QPushButton::clicked, this, [=] {
			if (!_currentArtistName.isEmpty()) {
				_searchEdit->setText(_currentArtistName);
				runUnifiedSearch(_currentArtistName);
				switchTab(0);
			}
		});
		cl->addWidget(tgArtBtn);
		lay->addWidget(card);

		_artistTracksList = new QListWidget(page);
		_artistTracksList->setItemDelegate(_trackDelegate);
		_artistTracksList->setMouseTracking(true);
		_artistTracksList->setSpacing(2);
		_artistTracksList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		new LeftClickPlayFilter(_artistTracksList, [=] {
			const int r = _artistTracksList->currentRow();
			if (r >= 0 && r < int(_artistTopTracks.size())) {
				_waveActive = false;
				_waveManager = WaveQueueManager{};
				_playbackOrigin = PlaybackOrigin::Artist;
				_lastArtistRow = r;
				playCatalogTrackSmart(_artistTopTracks[r]);
			}
		});
		lay->addWidget(_artistTracksList, 1);

		auto *aRow = new QHBoxLayout();
		auto *pBtn = new QPushButton(u"▶ Play Track"_q, page);
		pBtn->setObjectName(u"AccentBtn"_q);
		connect(pBtn, &QPushButton::clicked, this, [=] {
			const int r = _artistTracksList->currentRow();
			if (r >= 0 && r < int(_artistTopTracks.size())) {
				_waveActive = false;
				_waveManager = WaveQueueManager{};
				_playbackOrigin = PlaybackOrigin::Artist;
				_lastArtistRow = r;
				playCatalogTrackSmart(_artistTopTracks[r]);
			}
		});
		auto *dlBtn = new QPushButton(u"⬇ Download"_q, page);
		connect(dlBtn, &QPushButton::clicked, this, [=] {
			const int r = _artistTracksList->currentRow();
			if (r >= 0 && r < int(_artistTopTracks.size())) downloadCatalogTrack(_artistTopTracks[r]);
		});
		auto *plBtn = new QPushButton(u"+ Add to Playlist"_q, page);
		connect(plBtn, &QPushButton::clicked, this, [=] {
			const int r = _artistTracksList->currentRow();
			if (r >= 0 && r < int(_artistTopTracks.size())) addCatalogTrackToPlaylist(_artistTopTracks[r]);
		});
		aRow->addWidget(pBtn);
		aRow->addWidget(dlBtn);
		aRow->addWidget(plBtn);
		aRow->addStretch(1);
		lay->addLayout(aRow);
		return page;
	}

	QWidget *buildPlaylistsTab() {
		auto *page = new QWidget(this);
		auto *lay = new QHBoxLayout(page);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(10);

		auto *leftCard = new QFrame(page);
		leftCard->setObjectName(u"Card"_q);
		leftCard->setFixedWidth(245);
		auto *ll = new QVBoxLayout(leftCard);
		ll->setContentsMargins(10, 10, 10, 10);
		ll->setSpacing(6);
		auto *ph = new QLabel(u"PLAYLISTS (.xgpl / CSV / M3U)"_q, leftCard);
		ph->setObjectName(u"Section"_q);
		ll->addWidget(ph);

		_plList = new QListWidget(leftCard);
		connect(_plList, &QListWidget::currentRowChanged, this, [=](int row) {
			_selectedPlaylist = row;
			refreshPlaylistTracks();
		});
		ll->addWidget(_plList, 1);

		auto *pBtns1 = new QHBoxLayout();
		auto *newPl = new QPushButton(u"+ New"_q, leftCard);
		newPl->setObjectName(u"AccentBtn"_q);
		connect(newPl, &QPushButton::clicked, this, [=] {
			bool ok = false;
			const auto name = QInputDialog::getText(this, u"New Playlist"_q, u"Name:"_q, QLineEdit::Normal, u"Night Drive"_q, &ok);
			if (!ok || name.trimmed().isEmpty()) return;
			MusicPlaylist pl;
			pl.id = u"pl_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
			pl.name = name.trimmed();
			Current().playlists.push_back(std::move(pl));
			Save();
			_selectedPlaylist = int(Current().playlists.size()) - 1;
			refreshPlaylists();
		});
		auto *impFile = new QPushButton(u"📥 Import File"_q, leftCard);
		impFile->setToolTip(u"Import .xgpl, Exportify/Spotify .csv, .m3u/.m3u8, or .txt tracklist"_q);
		connect(impFile, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getOpenFileName(
				this, u"Import Playlist / Library"_q, QString(),
				u"Playlists (*.xgpl *.csv *.m3u *.m3u8 *.txt *.json);;All (*)"_q);
			if (f.isEmpty()) return;
			QString err;
			if (ImportPortablePlaylistFile(f, nullptr, &err)) {
				_selectedPlaylist = int(Current().playlists.size()) - 1;
				refreshPlaylists();
				ShowToast(u"Playlist imported! Double-click any track to play."_q);
			} else {
				QMessageBox::warning(this, u"Import Failed"_q, err);
			}
		});
		pBtns1->addWidget(newPl);
		pBtns1->addWidget(impFile, 1);
		ll->addLayout(pBtns1);

		auto *impAccBtn = new QPushButton(u"Перенести из VK / ЯМ / Spotify"_q, leftCard);
		impAccBtn->setObjectName(u"AccentBtn"_q);
		impAccBtn->setToolTip(u"Войти в свой аккаунт внутри xogram и перенести лайки, треки и плейлисты"_q);
		connect(impAccBtn, &QPushButton::clicked, this, [=] { showAccountTransferPicker(); });
		ll->addWidget(impAccBtn);

		auto *impUrl = new QPushButton(u"Импорт по URL (SC / ЯМ / Deezer)"_q, leftCard);
		connect(impUrl, &QPushButton::clicked, this, [=] { importPlaylistByUrl(); });
		ll->addWidget(impUrl);

		auto *smartImpBtn = new QPushButton(u"Smart Import (Server Review)"_q, leftCard);
		smartImpBtn->setToolTip(u"Импорт .m3u8/.pls/.json/.txt/.csv или URL через xogram-music-api с проверкой"_q);
		connect(smartImpBtn, &QPushButton::clicked, this, [=] { startServerImportWizard(); });
		ll->addWidget(smartImpBtn);

		auto *syncRow = new QHBoxLayout();
		syncRow->setSpacing(6);
		auto *tgPushBtn = new QPushButton(u"☁ В Telegram"_q, leftCard);
		tgPushBtn->setToolTip(u"Сохранить все лайки и плейлисты в Избранное Telegram (без VPS)"_q);
		connect(tgPushBtn, &QPushButton::clicked, this, [=] { syncLibraryPushToTelegram(); });
		auto *tgPullBtn = new QPushButton(u"⬇ Из Telegram"_q, leftCard);
		tgPullBtn->setToolTip(u"Загрузить и объединить лайки и плейлисты из Избранного Telegram"_q);
		connect(tgPullBtn, &QPushButton::clicked, this, [=] { syncLibraryPullFromTelegram(); });
		syncRow->addWidget(tgPushBtn, 1);
		syncRow->addWidget(tgPullBtn, 1);
		ll->addLayout(syncRow);
		lay->addWidget(leftCard);

		auto *rightCard = new QFrame(page);
		rightCard->setObjectName(u"Card"_q);
		auto *rl = new QVBoxLayout(rightCard);
		rl->setContentsMargins(10, 10, 10, 10);
		rl->setSpacing(6);
		_plTitleLbl = new QLabel(u"Выбери или импортируй плейлист"_q, rightCard);
		_plTitleLbl->setStyleSheet(u"font-size: 14px; font-weight: 700;"_q);
		rl->addWidget(_plTitleLbl);

		_plTracksList = new QListWidget(rightCard);
		_plTracksList->setItemDelegate(_trackDelegate);
		_plTracksList->setMouseTracking(true);
		_plTracksList->setSpacing(2);
		_plTracksList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		_plTracksList->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(_plTracksList, &QWidget::customContextMenuRequested, this, [=](const QPoint &pt) {
			showPlaylistTrackContextMenu(pt);
		});
		new LeftClickPlayFilter(_plTracksList, [=] { playSelectedPlaylistTrack(); });
		rl->addWidget(_plTracksList, 1);

		auto *pAct = new QHBoxLayout();
		auto *playP = new QPushButton(u"▶ Play"_q, rightCard);
		playP->setObjectName(u"AccentBtn"_q);
		connect(playP, &QPushButton::clicked, this, [=] { playSelectedPlaylistTrack(); });

		auto *hydrateBtn = new QPushButton(u"⚡ Match in TG"_q, rightCard);
		hydrateBtn->setToolTip(u"Find & load full tracks from your Telegram chats/Saved Messages"_q);
		connect(hydrateBtn, &QPushButton::clicked, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			const auto &pl = Current().playlists[_selectedPlaylist];
			if (!pl.tracks.empty()) {
				const auto &t = pl.tracks.front();
				_searchEdit->setText(t.artist + u" "_q + t.title);
				runUnifiedSearch(t.artist + u" "_q + t.title);
				switchTab(0);
			}
		});

		auto *expBtn = new QPushButton(u"Export .xgpl"_q, rightCard);
		connect(expBtn, &QPushButton::clicked, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			const auto &pl = Current().playlists[_selectedPlaylist];
			const auto f = QFileDialog::getSaveFileName(this, u"Export Playlist"_q, pl.name + u".xgpl"_q, u"xogram Playlist (*.xgpl)"_q);
			if (!f.isEmpty()) (void)ExportPlaylistXgpl(pl, f);
		});

		auto *shareBtn = new QPushButton(u"✈ Share"_q, rightCard);
		connect(shareBtn, &QPushButton::clicked, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			const auto &pl = Current().playlists[_selectedPlaylist];
			const auto tmp = QDir::temp().filePath(SanitizeFileName(pl.name) + u".xgpl"_q);
			if (ExportPlaylistXgpl(pl, tmp)) {
				SendFileWithCaptionToFriend(tmp, FormatPlaylistCaption(pl), u"Playlist (.xgpl) sent!"_q);
			}
		});

		auto *delPl = new QPushButton(u"🗑"_q, rightCard);
		delPl->setFixedWidth(34);
		connect(delPl, &QPushButton::clicked, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			Current().playlists.erase(Current().playlists.begin() + _selectedPlaylist);
			Save();
			_selectedPlaylist = Current().playlists.empty() ? -1 : 0;
			refreshPlaylists();
		});

		pAct->addWidget(playP);
		pAct->addWidget(hydrateBtn);
		pAct->addWidget(expBtn);
		pAct->addWidget(shareBtn);
		pAct->addWidget(delPl);
		rl->addLayout(pAct);

		lay->addWidget(rightCard, 1);
		return page;
	}

	QWidget *buildAppearanceTab() {
		auto *scroll = new QScrollArea(this);
		scroll->setWidgetResizable(true);
		scroll->setFrameShape(QFrame::NoFrame);
		scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		scroll->setStyleSheet(u"QScrollArea { background: transparent; border: none; } QScrollArea > QWidget > QWidget { background: transparent; }"_q);

		auto *page = new QWidget(scroll);
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(2, 2, 8, 12);
		lay->setSpacing(12);

		auto *hdrTitle = new QLabel(u"Внешний вид, темы и анимации"_q, page);
		hdrTitle->setObjectName(u"SectionTitle"_q);
		auto *hdrSub = new QLabel(u"Каждая тема меняет геометрию, сцену, фон и анимации. Опционально можно привязать палитру к теме xogram."_q, page);
		hdrSub->setObjectName(u"Muted"_q);
		hdrSub->setWordWrap(true);
		lay->addWidget(hdrTitle);
		lay->addWidget(hdrSub);

		// --- 1. 10 ARCHITECTURALLY DISTINCT THEMES (2x5 VISUAL PREVIEW GRID) ---
		auto *themesCard = new QFrame(page);
		themesCard->setObjectName(u"Card"_q);
		auto *tcl = new QVBoxLayout(themesCard);
		tcl->setContentsMargins(14, 12, 14, 14);
		tcl->setSpacing(10);
		auto *tLbl = new QLabel(u"Архитектура темы (10 пресетов)"_q, themesCard);
		tLbl->setStyleSheet(u"font-size: 13px; font-weight: 700;"_q);
		tcl->addWidget(tLbl);

		auto *grid = new QGridLayout();
		grid->setSpacing(8);
		struct ThemeCardSpec { QString id; QString name; QString desc; };
		const std::vector<ThemeCardSpec> specs = {
			{ u"obsidian_dot"_q, u"Obsidian Dot"_q, u"OLED · Dot-Matrix · LED"_q },
			{ u"liquid_glass"_q, u"Liquid Glass"_q, u"Стекло · Аврора · Волны"_q },
			{ u"vinyl_studio"_q, u"Vinyl Studio"_q, u"Студия · Винил 33⅓ RPM"_q },
			{ u"cyber_synth"_q, u"Cyber Synth"_q, u"3D сетка · CRT · Неон"_q },
			{ u"aurora_mist"_q, u"Aurora Mist"_q, u"Дымка · Боке · Сфера"_q },
			{ u"midnight_velvet"_q, u"Midnight Velvet"_q, u"Бархат · Золото · Винил"_q },
			{ u"nordic_frost"_q, u"Nordic Frost"_q, u"Скандинавский лёд · Блик"_q },
			{ u"monolith_pro"_q, u"Monolith Pro"_q, u"Карбон · Мастеринг VU"_q },
			{ u"solaris_sunset"_q, u"Solaris Sunset"_q, u"Закат · Коралл · Шёлк"_q },
			{ u"paper_minimal"_q, u"Paper Minimal"_q, u"Светлая · Сетка · Пульс"_q },
		};
		auto *themeGroup = new QButtonGroup(themesCard);
		themeGroup->setExclusive(true);
		_themeCards.clear();
		for (int i = 0; i < int(specs.size()); ++i) {
			auto *card = new ThemePreviewCard(specs[i].id, specs[i].name, specs[i].desc, themesCard);
			themeGroup->addButton(card, i);
			connect(card, &QPushButton::clicked, this, [=, tid = specs[i].id] {
				Current().theme.themeId = tid;
				Current().eq.playerSkin = tid;
				Save();
				applySkin();
				NotifyThemeSettingsChanged();
			});
			grid->addWidget(card, i / 5, i % 5);
			_themeCards.push_back(card);
		}
		tcl->addLayout(grid);
		lay->addWidget(themesCard);

		// --- 1B. LAYOUT POSITIONS, TYPOGRAPHY & FONTS (Deep element customization!) ---
		auto *layoutCard = new QFrame(page);
		layoutCard->setObjectName(u"Card"_q);
		auto *lcl = new QVBoxLayout(layoutCard);
		lcl->setContentsMargins(14, 12, 14, 14);
		lcl->setSpacing(9);
		auto *lTitle = new QLabel(u"Макет, расположение элементов и шрифты"_q, layoutCard);
		lTitle->setStyleSheet(u"font-size: 13px; font-weight: 700;"_q);
		lcl->addWidget(lTitle);

		auto *posRow1 = new QHBoxLayout();
		posRow1->setSpacing(10);
		posRow1->addWidget(new QLabel(u"Навигация:"_q, layoutCard));
		_railPosCombo = new QComboBox(layoutCard);
		_railPosCombo->addItem(u"Слева (вертикально)"_q, u"left"_q);
		_railPosCombo->addItem(u"Справа (вертикально)"_q, u"right"_q);
		_railPosCombo->addItem(u"Сверху (компактно)"_q, u"top"_q);
		connect(_railPosCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
			if (_updating || idx < 0) return;
			Current().theme.railPosition = _railPosCombo->itemData(idx).toString();
			Save(); applySkin();
		});
		posRow1->addWidget(_railPosCombo);

		posRow1->addWidget(new QLabel(u"Плеер (док):"_q, layoutCard));
		_dockPosCombo = new QComboBox(layoutCard);
		_dockPosCombo->addItem(u"Снизу"_q, u"bottom"_q);
		_dockPosCombo->addItem(u"Сверху"_q, u"top"_q);
		connect(_dockPosCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
			if (_updating || idx < 0) return;
			Current().theme.dockPosition = _dockPosCombo->itemData(idx).toString();
			Save(); applySkin();
		});
		posRow1->addWidget(_dockPosCombo);

		posRow1->addWidget(new QLabel(u"Стиль дока:"_q, layoutCard));
		_dockStyleCombo = new QComboBox(layoutCard);
		_dockStyleCombo->addItem(u"Стекло (Glass)"_q, u"glass"_q);
		_dockStyleCombo->addItem(u"Монолит (Плоский)"_q, u"monolith"_q);
		_dockStyleCombo->addItem(u"Плавающая капсула"_q, u"floating"_q);
		connect(_dockStyleCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
			if (_updating || idx < 0) return;
			Current().theme.dockStyle = _dockStyleCombo->itemData(idx).toString();
			Save(); applySkin();
		});
		posRow1->addWidget(_dockStyleCombo);
		posRow1->addStretch(1);
		lcl->addLayout(posRow1);

		auto *posRow2 = new QHBoxLayout();
		posRow2->setSpacing(10);
		posRow2->addWidget(new QLabel(u"Плотность списка:"_q, layoutCard));
		_rowDensityCombo = new QComboBox(layoutCard);
		_rowDensityCombo->addItem(u"Компактная"_q, u"compact"_q);
		_rowDensityCombo->addItem(u"Обычная"_q, u"normal"_q);
		_rowDensityCombo->addItem(u"Просторная"_q, u"cozy"_q);
		connect(_rowDensityCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
			if (_updating || idx < 0) return;
			Current().theme.rowDensity = _rowDensityCombo->itemData(idx).toString();
			Save(); applySkin();
		});
		posRow2->addWidget(_rowDensityCombo);

		posRow2->addWidget(new QLabel(u"Анимации:"_q, layoutCard));
		_animSpeedCombo = new QComboBox(layoutCard);
		_animSpeedCombo->addItem(u"Обычные"_q, u"normal"_q);
		_animSpeedCombo->addItem(u"Плавные (Cinema)"_q, u"calm"_q);
		_animSpeedCombo->addItem(u"Энергичные"_q, u"energetic"_q);
		_animSpeedCombo->addItem(u"Выкл (экономия)"_q, u"off"_q);
		connect(_animSpeedCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
			if (_updating || idx < 0) return;
			Current().theme.animSpeed = _animSpeedCombo->itemData(idx).toString();
			Save(); applySkin(); NotifyThemeSettingsChanged();
		});
		posRow2->addWidget(_animSpeedCombo);

		_chkShowHero = new QCheckBox(u"Показывать Hero-баннер"_q, layoutCard);
		connect(_chkShowHero, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().theme.showHeroBanner = on;
			Save(); applySkin();
		});
		posRow2->addWidget(_chkShowHero);
		posRow2->addStretch(1);
		lcl->addLayout(posRow2);

		auto *fontRow = new QHBoxLayout();
		fontRow->setSpacing(8);
		fontRow->addWidget(new QLabel(u"Шрифт:"_q, layoutCard));
		_fontFamilyCombo = new QFontComboBox(layoutCard);
		_fontFamilyCombo->setMinimumWidth(180);
		connect(_fontFamilyCombo, &QFontComboBox::currentFontChanged, this, [=](const QFont &f) {
			if (_updating) return;
			Current().theme.fontFamily = f.family();
			Save(); applySkin();
		});
		fontRow->addWidget(_fontFamilyCombo);

		auto *defFontBtn = new QPushButton(u"Системный"_q, layoutCard);
		defFontBtn->setObjectName(u"GlassPill"_q);
		connect(defFontBtn, &QPushButton::clicked, this, [=] {
			Current().theme.fontFamily.clear();
			Save(); applySkin();
		});
		fontRow->addWidget(defFontBtn);

		fontRow->addWidget(new QLabel(u"Масштаб:"_q, layoutCard));
		_slFontScale = new QSlider(Qt::Horizontal, layoutCard);
		_slFontScale->setRange(85, 120);
		_slFontScale->setFixedWidth(120);
		_lblFontScale = new QLabel(u"100%"_q, layoutCard);
		_lblFontScale->setObjectName(u"Muted"_q);
		_lblFontScale->setFixedWidth(38);
		connect(_slFontScale, &QSlider::valueChanged, this, [=](int v) {
			if (_updating) return;
			Current().theme.fontScalePct = v;
			if (_lblFontScale) _lblFontScale->setText(u"%1%"_q.arg(v));
			Save(); applySkin();
		});
		fontRow->addWidget(_slFontScale);
		fontRow->addWidget(_lblFontScale);
		fontRow->addStretch(1);
		lcl->addLayout(fontRow);
		lay->addWidget(layoutCard);

		// --- 2. OPTIONAL XOGRAM THEME SYNC + COLOR PALETTE ---
		auto *colorCard = new QFrame(page);
		colorCard->setObjectName(u"Card"_q);
		auto *ccl = new QVBoxLayout(colorCard);
		ccl->setContentsMargins(14, 12, 14, 14);
		ccl->setSpacing(8);
		auto *cLbl = new QLabel(u"Палитра и привязка к теме xogram"_q, colorCard);
		cLbl->setStyleSheet(u"font-size: 13px; font-weight: 700;"_q);
		ccl->addWidget(cLbl);

		_chkSyncXogramTheme = new QCheckBox(u"Привязать палитру к теме xogram (как в Заметках — сохраняет геометрию и анимации)"_q, colorCard);
		connect(_chkSyncXogramTheme, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().theme.syncWithXogramTheme = on;
			Save();
			applySkin();
			NotifyThemeSettingsChanged();
		});
		ccl->addWidget(_chkSyncXogramTheme);

		_chkDynamicCover = new QCheckBox(u"Динамический цвет ауры и акцентов от обложки трека"_q, colorCard);
		connect(_chkDynamicCover, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().theme.dynamicCoverColor = on;
			Save();
			applySkin();
			NotifyThemeSettingsChanged();
		});
		ccl->addWidget(_chkDynamicCover);

		auto *accRow = new QHBoxLayout();
		accRow->setSpacing(8);
		_chkCustomAccent = new QCheckBox(u"Свой акцент:"_q, colorCard);
		connect(_chkCustomAccent, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().theme.useCustomAccent = on;
			Save();
			applySkin();
			NotifyThemeSettingsChanged();
		});
		accRow->addWidget(_chkCustomAccent);

		const std::vector<QColor> swatches = {
			QColor(0xff, 0xff, 0xff),
			QColor(0x38, 0xbd, 0xf8),
			QColor(0x81, 0x8c, 0xf8),
			QColor(0xa8, 0x55, 0xf7),
			QColor(0xf4, 0x3f, 0x5e),
			QColor(0xf5, 0x9e, 0x0b),
			QColor(0x22, 0xc5, 0x5e),
			QColor(0x22, 0xd3, 0xee),
		};
		for (const auto &col : swatches) {
			auto *sw = new QPushButton(colorCard);
			sw->setFixedSize(22, 22);
			sw->setCursor(Qt::PointingHandCursor);
			sw->setToolTip(col.name());
			sw->setStyleSheet(u"QPushButton { background: %1; border-radius: 11px; border: 1.5px solid rgba(255,255,255,0.35); padding: 0; } QPushButton:hover { border: 2px solid #ffffff; }"_q.arg(col.name()));
			connect(sw, &QPushButton::clicked, this, [=] {
				Current().theme.useCustomAccent = true;
				Current().theme.customAccent = col;
				Save();
				applySkin();
				NotifyThemeSettingsChanged();
			});
			accRow->addWidget(sw);
		}
		_btnPickAccent = new QPushButton(u"Выбрать…"_q, colorCard);
		_btnPickAccent->setFixedHeight(28);
		connect(_btnPickAccent, &QPushButton::clicked, this, [=] {
			const QColor chosen = QColorDialog::getColor(
				Current().theme.customAccent.isValid() ? Current().theme.customAccent : QColor(0x63, 0x66, 0xf1),
				this,
				u"Акцентный цвет xogram Music"_q);
			if (chosen.isValid()) {
				Current().theme.useCustomAccent = true;
				Current().theme.customAccent = chosen;
				Save();
				applySkin();
				NotifyThemeSettingsChanged();
			}
		});
		accRow->addWidget(_btnPickAccent);
		accRow->addStretch(1);
		ccl->addLayout(accRow);
		lay->addWidget(colorCard);

		// --- 3. TELEGRAM TOP PLAYER BAR LIVE VISUALIZATION ---
		auto *barCard = new QFrame(page);
		barCard->setObjectName(u"Card"_q);
		auto *bcl = new QVBoxLayout(barCard);
		bcl->setContentsMargins(14, 12, 14, 14);
		bcl->setSpacing(10);
		auto *barRow = new QHBoxLayout();
		auto *barTitle = new QLabel(u"Верхняя дорожка плеера Telegram (живое превью)"_q, barCard);
		barTitle->setStyleSheet(u"font-size: 13px; font-weight: 700;"_q);
		barRow->addWidget(barTitle, 1);

		_topBarVizCombo = new QComboBox(barCard);
		_topBarVizCombo->addItem(u"Dot-Matrix (Nothing LED)"_q, u"dot_matrix"_q);
		_topBarVizCombo->addItem(u"Liquid Wave (Шёлковая волна)"_q, u"liquid_wave"_q);
		_topBarVizCombo->addItem(u"Cyber Bars (Неоновый эквалайзер)"_q, u"cyber_bars"_q);
		_topBarVizCombo->addItem(u"Synth Particles (Искры и частицы)"_q, u"synth_particles"_q);
		_topBarVizCombo->addItem(u"Minimal Glow (Мягкий свет)"_q, u"minimal_glow"_q);
		_topBarVizCombo->addItem(u"Выкл (классическая)"_q, u"off"_q);
		connect(_topBarVizCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
			if (_updating || idx < 0) return;
			Current().theme.topBarViz = _topBarVizCombo->itemData(idx).toString();
			Save();
			if (_topBarPreview) _topBarPreview->update();
			NotifyThemeSettingsChanged();
		});
		barRow->addWidget(_topBarVizCombo);
		bcl->addLayout(barRow);

		_topBarPreview = new TopBarPreviewWidget(barCard);
		bcl->addWidget(_topBarPreview);
		auto *barOpRow = new QHBoxLayout();
		barOpRow->setSpacing(10);
		auto *barOpLbl = new QLabel(u"Яркость визуализации дорожки:"_q, barCard);
		_slTopBarOpacity = new QSlider(Qt::Horizontal, barCard);
		_slTopBarOpacity->setRange(20, 100);
		_lblTopBarOpacity = new QLabel(u"85%"_q, barCard);
		_lblTopBarOpacity->setObjectName(u"Muted"_q);
		_lblTopBarOpacity->setFixedWidth(40);
		connect(_slTopBarOpacity, &QSlider::valueChanged, this, [=](int v) {
			if (_updating) return;
			Current().theme.topBarVizOpacity = v;
			if (_lblTopBarOpacity) _lblTopBarOpacity->setText(u"%1%"_q.arg(v));
			Save();
			if (_topBarPreview) _topBarPreview->update();
			NotifyThemeSettingsChanged();
		});
		barOpRow->addWidget(barOpLbl);
		barOpRow->addWidget(_slTopBarOpacity, 1);
		barOpRow->addWidget(_lblTopBarOpacity);
		bcl->addLayout(barOpRow);
		auto *barHint = new QLabel(u"Когда сворачиваешь xogram Music, треки из SoundCloud / VK / Яндекса / Волны управляются прямо с этой верхней полоски Telegram."_q, barCard);
		barHint->setObjectName(u"Muted"_q);
		barHint->setWordWrap(true);
		bcl->addWidget(barHint);
		lay->addWidget(barCard);

		// --- 4. HERO VISUALIZER, GEOMETRY & ANIMATION EFFECTS ---
		auto *fxCard = new QFrame(page);
		fxCard->setObjectName(u"Card"_q);
		auto *fxl = new QVBoxLayout(fxCard);
		fxl->setContentsMargins(14, 12, 14, 14);
		fxl->setSpacing(10);
		auto *fxRow = new QHBoxLayout();
		auto *fxTitle = new QLabel(u"Сцена Hero, эффекты и геометрия"_q, fxCard);
		fxTitle->setStyleSheet(u"font-size: 13px; font-weight: 700;"_q);
		fxRow->addWidget(fxTitle, 1);

		_heroEffectCombo = new QComboBox(fxCard);
		_heroEffectCombo->addItem(u"Сцена: Авто по теме"_q, u"auto"_q);
		_heroEffectCombo->addItem(u"Сцена: Dot-Matrix метасфера"_q, u"dot_matrix"_q);
		_heroEffectCombo->addItem(u"Сцена: Вращающийся винил"_q, u"vinyl"_q);
		_heroEffectCombo->addItem(u"Сцена: Шёлковая аврора"_q, u"aurora"_q);
		_heroEffectCombo->addItem(u"Сцена: 3D Кибер-спектр"_q, u"cyber_bars"_q);
		_heroEffectCombo->addItem(u"Сцена: Мастеринг VU (L/R)"_q, u"vu_master"_q);
		_heroEffectCombo->addItem(u"Сцена: Круговой пульсар"_q, u"circular"_q);
		connect(_heroEffectCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
			if (_updating || idx < 0) return;
			Current().theme.heroEffect = _heroEffectCombo->itemData(idx).toString();
			Save();
			applySkin();
		});
		fxRow->addWidget(_heroEffectCombo);
		fxl->addLayout(fxRow);

		auto addSliderRow = [&](const QString &caption, int lo, int hi, QSlider *&sl, QLabel *&valLbl, Fn<void(int)> onChange) {
			auto *row = new QHBoxLayout();
			row->setSpacing(10);
			auto *lb = new QLabel(caption, fxCard);
			lb->setFixedWidth(185);
			sl = new QSlider(Qt::Horizontal, fxCard);
			sl->setRange(lo, hi);
			valLbl = new QLabel(fxCard);
			valLbl->setObjectName(u"Muted"_q);
			valLbl->setFixedWidth(44);
			valLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
			connect(sl, &QSlider::valueChanged, this, [=](int v) {
				if (_updating) return;
				onChange(v);
			});
			row->addWidget(lb);
			row->addWidget(sl, 1);
			row->addWidget(valLbl);
			fxl->addLayout(row);
		};

		addSliderRow(u"Интенсивность свечения"_q, 0, 100, _slThemeGlow, _lblThemeGlow, [=](int v) {
			Current().theme.glowIntensity = v;
			if (_lblThemeGlow) _lblThemeGlow->setText(u"%1%"_q.arg(v));
			Save(); applySkin(); NotifyThemeSettingsChanged();
		});
		addSliderRow(u"Скругление карточек и дока"_q, 4, 24, _slThemeRadius, _lblThemeRadius, [=](int v) {
			Current().theme.cornerRadius = v;
			if (_lblThemeRadius) _lblThemeRadius->setText(u"%1px"_q.arg(v));
			Save(); applySkin();
		});
		addSliderRow(u"Размытие обложки / стекла"_q, 0, 100, _slThemeBlur, _lblThemeBlur, [=](int v) {
			Current().theme.blurIntensity = v;
			if (_lblThemeBlur) _lblThemeBlur->setText(u"%1%"_q.arg(v));
			Save(); applySkin();
		});

		auto *togglesRow = new QHBoxLayout();
		togglesRow->setSpacing(16);
		_chkAmbientParticles = new QCheckBox(u"Амбиент-частицы"_q, fxCard);
		connect(_chkAmbientParticles, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().theme.ambientParticles = on; Save(); applySkin();
		});
		_chkBeatPulse = new QCheckBox(u"Пульс на бас"_q, fxCard);
		connect(_chkBeatPulse, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().theme.beatPulse = on; Save(); applySkin(); NotifyThemeSettingsChanged();
		});
		_chkHoverShimmer = new QCheckBox(u"Блик наведения (Shimmer)"_q, fxCard);
		connect(_chkHoverShimmer, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().theme.hoverShimmer = on; Save(); applySkin();
		});
		togglesRow->addWidget(_chkAmbientParticles);
		togglesRow->addWidget(_chkBeatPulse);
		togglesRow->addWidget(_chkHoverShimmer);
		togglesRow->addStretch(1);
		fxl->addLayout(togglesRow);

		auto *resetRow = new QHBoxLayout();
		resetRow->addStretch(1);
		auto *resetBtn = new QPushButton(u"Сбросить стиль по умолчанию"_q, fxCard);
		connect(resetBtn, &QPushButton::clicked, this, [=] {
			Current().theme = MusicThemeConfig{};
			Current().eq.playerSkin = Current().theme.themeId;
			Save();
			applySkin();
			NotifyThemeSettingsChanged();
			ShowToast(u"Настройки оформления сброшены"_q);
		});
		resetRow->addWidget(resetBtn);
		fxl->addLayout(resetRow);
		lay->addWidget(fxCard);
		lay->addStretch(1);

		scroll->setWidget(page);
		return scroll;
	}

	void syncAppearanceUi() {
		if (_themeCards.empty()) return;
		const bool prevUpd = _updating;
		_updating = true;
		const auto &th = Current().theme;
		for (auto *card : _themeCards) {
			card->setChecked(card->themeId() == th.themeId);
		}
		if (_chkSyncXogramTheme) _chkSyncXogramTheme->setChecked(th.syncWithXogramTheme);
		if (_chkDynamicCover) _chkDynamicCover->setChecked(th.dynamicCoverColor);
		if (_chkCustomAccent) _chkCustomAccent->setChecked(th.useCustomAccent);
		if (_topBarVizCombo) {
			const int idx = _topBarVizCombo->findData(th.topBarViz);
			if (idx >= 0) _topBarVizCombo->setCurrentIndex(idx);
		}
		if (_heroEffectCombo) {
			const int idx = _heroEffectCombo->findData(th.heroEffect);
			if (idx >= 0) _heroEffectCombo->setCurrentIndex(idx);
		}
		if (_slThemeGlow) {
			_slThemeGlow->setValue(th.glowIntensity);
			if (_lblThemeGlow) _lblThemeGlow->setText(u"%1%"_q.arg(th.glowIntensity));
		}
		if (_slThemeRadius) {
			_slThemeRadius->setValue(th.cornerRadius);
			if (_lblThemeRadius) _lblThemeRadius->setText(u"%1px"_q.arg(th.cornerRadius));
		}
		if (_slThemeBlur) {
			_slThemeBlur->setValue(th.blurIntensity);
			if (_lblThemeBlur) _lblThemeBlur->setText(u"%1%"_q.arg(th.blurIntensity));
		}
		if (_chkAmbientParticles) _chkAmbientParticles->setChecked(th.ambientParticles);
		if (_chkBeatPulse) _chkBeatPulse->setChecked(th.beatPulse);
		if (_chkHoverShimmer) _chkHoverShimmer->setChecked(th.hoverShimmer);
		if (_railPosCombo) {
			const int idx = _railPosCombo->findData(th.railPosition);
			if (idx >= 0) _railPosCombo->setCurrentIndex(idx);
		}
		if (_dockPosCombo) {
			const int idx = _dockPosCombo->findData(th.dockPosition);
			if (idx >= 0) _dockPosCombo->setCurrentIndex(idx);
		}
		if (_dockStyleCombo) {
			const int idx = _dockStyleCombo->findData(th.dockStyle);
			if (idx >= 0) _dockStyleCombo->setCurrentIndex(idx);
		}
		if (_rowDensityCombo) {
			const int idx = _rowDensityCombo->findData(th.rowDensity);
			if (idx >= 0) _rowDensityCombo->setCurrentIndex(idx);
		}
		if (_animSpeedCombo) {
			const int idx = _animSpeedCombo->findData(th.animSpeed);
			if (idx >= 0) _animSpeedCombo->setCurrentIndex(idx);
		}
		if (_chkShowHero) _chkShowHero->setChecked(th.showHeroBanner);
		if (_fontFamilyCombo && !th.fontFamily.isEmpty()) {
			_fontFamilyCombo->setCurrentFont(QFont(th.fontFamily));
		}
		if (_slFontScale) {
			_slFontScale->setValue(th.fontScalePct);
			if (_lblFontScale) _lblFontScale->setText(u"%1%"_q.arg(th.fontScalePct));
		}
		if (_slTopBarOpacity) {
			_slTopBarOpacity->setValue(th.topBarVizOpacity);
			if (_lblTopBarOpacity) _lblTopBarOpacity->setText(u"%1%"_q.arg(th.topBarVizOpacity));
		}
		_updating = prevUpd;
	}

	QWidget *buildEqTab() {
		auto *page = new QWidget(this);
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(8);

		auto *topCard = new QFrame(page);
		topCard->setObjectName(u"Card"_q);
		auto *tl = new QHBoxLayout(topCard);
		tl->setContentsMargins(10, 8, 10, 8);
		_eqEnableCheck = new QCheckBox(u"Live 10-Band EQ"_q, topCard);
		connect(_eqEnableCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().eq.enabled = on; Save(); applyEqLiveNow();
		});
		_eqPresetCombo = new QComboBox(topCard);
		for (const auto &n : BuiltInEqPresetNames()) _eqPresetCombo->addItem(n);
		connect(_eqPresetCombo, &QComboBox::currentTextChanged, this, [=](const QString &name) {
			if (_updating) return;
			ApplyEqPreset(name); syncEqUi(); applyEqLiveNow();
		});
		_visCombo = new QComboBox(topCard);
		_visCombo->addItems({ u"Neon Bars"_q, u"Mirror Spectrum"_q, u"Wave Ribbon"_q, u"Circular Pulse"_q, u"Off"_q });
		connect(_visCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
			if (_updating) return;
			Current().eq.visualizer = VisualizerStyle(idx); Save(); _hero->update();
		});
		tl->addWidget(_eqEnableCheck);
		tl->addWidget(_eqPresetCombo, 1);
		tl->addWidget(new QLabel(u"Visualizer:"_q, topCard));
		tl->addWidget(_visCombo);
		lay->addWidget(topCard);

		auto *bandsCard = new QFrame(page);
		bandsCard->setObjectName(u"Card"_q);
		auto *bl = new QHBoxLayout(bandsCard);
		bl->setContentsMargins(12, 10, 12, 10);
		static const std::array<QString, 10> kLabels = {
			u"32"_q, u"64"_q, u"125"_q, u"250"_q, u"500"_q, u"1k"_q, u"2k"_q, u"4k"_q, u"8k"_q, u"16k"_q,
		};
		for (int i = 0; i < 10; ++i) {
			auto *col = new QVBoxLayout();
			auto *val = new QLabel(u"0"_q, bandsCard);
			val->setAlignment(Qt::AlignCenter);
			val->setObjectName(u"Muted"_q);
			auto *sl = new QSlider(Qt::Vertical, bandsCard);
			sl->setRange(-12, 12);
			sl->setFixedHeight(125);
			connect(sl, &QSlider::valueChanged, this, [=](int v) {
				val->setText(v > 0 ? u"+%1"_q.arg(v) : QString::number(v));
				if (_updating) return;
				Current().eq.gainsDb[i] = double(v);
				Current().eq.presetName = u"Custom"_q;
				BumpLiveEqRevision();
				Save();
			});
			connect(sl, &QSlider::sliderReleased, this, [=] { applyEqLiveNow(); });
			auto *hz = new QLabel(kLabels[i], bandsCard);
			hz->setAlignment(Qt::AlignCenter);
			hz->setObjectName(u"Section"_q);
			col->addWidget(val);
			col->addWidget(sl, 0, Qt::AlignHCenter);
			col->addWidget(hz);
			bl->addLayout(col, 1);
			_eqSliders[i] = sl;
			_eqValLbls[i] = val;
		}
		lay->addWidget(bandsCard, 1);

		auto *fxCard = new QFrame(page);
		fxCard->setObjectName(u"Card"_q);
		auto *fg = new QGridLayout(fxCard);
		fg->setContentsMargins(10, 8, 10, 8);
		auto addFx = [&](int row, const QString &name, int lo, int hi, QLabel **vl, auto fmt, auto cb) {
			fg->addWidget(new QLabel(name, fxCard), row, 0);
			auto *sl = new QSlider(Qt::Horizontal, fxCard);
			sl->setRange(lo, hi);
			auto *v = new QLabel(fxCard); v->setFixedWidth(48); v->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
			v->setObjectName(u"Muted"_q);
			connect(sl, &QSlider::valueChanged, this, [=](int val) {
				v->setText(fmt(val));
				if (_updating) return;
				cb(val); BumpLiveEqRevision(); Save();
			});
			connect(sl, &QSlider::sliderReleased, this, [=] { applyEqLiveNow(); });
			fg->addWidget(sl, row, 1);
			fg->addWidget(v, row, 2);
			*vl = v;
			return sl;
		};
		_slSpeed = addFx(0, u"Speed"_q, 75, 135, &_lblSpeed,
			[](int v) { return u"%1x"_q.arg(v / 100.0, 0, 'f', 2); },
			[](int v) { Current().eq.speedRatio = v / 100.0; });
		_slBass = addFx(1, u"Bass"_q, 0, 100, &_lblBass,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().eq.bassBoost = v; });
		_slRev = addFx(2, u"Reverb"_q, 0, 100, &_lblRev,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().eq.reverbMix = v; });
		_chk8D = new QCheckBox(u"8D Spatial Audio"_q, fxCard);
		connect(_chk8D, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().eq.spatial8D = on; Save(); applyEqLiveNow();
		});
		fg->addWidget(_chk8D, 3, 0, 1, 3);
		lay->addWidget(fxCard);
		return page;
	}

	QWidget *buildServicesTab() {
		auto *sc = new QScrollArea(this);
		sc->setWidgetResizable(true);
		_servicesHost = new QWidget(sc);
		_servicesLay = new QVBoxLayout(_servicesHost);
		_servicesLay->setContentsMargins(0, 0, 6, 0);
		_servicesLay->setSpacing(7);
		sc->setWidget(_servicesHost);
		return sc;
	}

	QWidget *buildSettingsTab() {
		auto *sc = new QScrollArea(this);
		sc->setWidgetResizable(true);
		_settingsHost = new QWidget(sc);
		auto *lay = new QVBoxLayout(_settingsHost);
		lay->setContentsMargins(0, 0, 6, 8);
		lay->setSpacing(10);

		// --- CARD 1: Storage & Cache Overview (Spotify / macOS style) ---
		{
			auto *card = new QFrame(_settingsHost);
			card->setObjectName(u"Card"_q);
			auto *cl = new QVBoxLayout(card);
			cl->setContentsMargins(16, 14, 16, 14);
			cl->setSpacing(10);

			auto *hdrRow = new QHBoxLayout();
			auto *hdrText = new QVBoxLayout();
			hdrText->setSpacing(2);
			auto *title = new QLabel(u"Хранилище и кэш"_q, card);
			title->setStyleSheet(u"font-size: 15px; font-weight: 800;"_q);
			_cacheSummaryLbl = new QLabel(u"Подсчитываем размер кэша…"_q, card);
			_cacheSummaryLbl->setObjectName(u"Muted"_q);
			hdrText->addWidget(title);
			hdrText->addWidget(_cacheSummaryLbl);
			hdrRow->addLayout(hdrText, 1);

			_cacheTotalBigLbl = new QLabel(u"0 Б"_q, card);
			_cacheTotalBigLbl->setStyleSheet(u"font-size: 22px; font-weight: 800; color: #38bdf8;"_q);
			hdrRow->addWidget(_cacheTotalBigLbl);

			auto *openDirBtn = new QPushButton(u"Папка кэша"_q, card);
			openDirBtn->setToolTip(MusicCacheDir());
			connect(openDirBtn, &QPushButton::clicked, this, [=] {
				QDesktopServices::openUrl(QUrl::fromLocalFile(MusicCacheDir()));
			});
			hdrRow->addWidget(openDirBtn);

			auto *refBtn = new QPushButton(u"↻"_q, card);
			refBtn->setFixedWidth(34);
			refBtn->setToolTip(u"Пересчитать размер кэша"_q);
			connect(refBtn, &QPushButton::clicked, this, [=] { refreshSettingsTab(); });
			hdrRow->addWidget(refBtn);
			cl->addLayout(hdrRow);

			_cacheStorageBar = new CacheStorageBar(card);
			cl->addWidget(_cacheStorageBar);

			auto makeRow = [&](const QString &dotHex, const QString &name, const QString &desc, QLabel *&sizeLblOut, const QString &btnLabel, Fn<void()> onClear) {
				auto *row = new QHBoxLayout();
				row->setSpacing(10);
				auto *dot = new QLabel(u"●"_q, card);
				dot->setStyleSheet(u"font-size: 13px; color: %1;"_q.arg(dotHex));
				dot->setFixedWidth(14);
				row->addWidget(dot);

				auto *info = new QVBoxLayout();
				info->setSpacing(1);
				auto *nm = new QLabel(name, card);
				nm->setStyleSheet(u"font-size: 12.5px; font-weight: 700;"_q);
				auto *ds = new QLabel(desc, card);
				ds->setObjectName(u"Muted"_q);
				ds->setStyleSheet(u"font-size: 11px;"_q);
				info->addWidget(nm);
				info->addWidget(ds);
				row->addLayout(info, 1);

				sizeLblOut = new QLabel(u"0 Б"_q, card);
				sizeLblOut->setStyleSheet(u"font-size: 12.5px; font-weight: 700; min-width: 110px;"_q);
				sizeLblOut->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
				row->addWidget(sizeLblOut);

				auto *btn = new QPushButton(btnLabel, card);
				btn->setFixedWidth(96);
				connect(btn, &QPushButton::clicked, this, [=] {
					if (onClear) onClear();
				});
				row->addWidget(btn);
				cl->addLayout(row);
			};

			makeRow(u"#38bdf8"_q,
				u"Потоковый аудио-кэш"_q,
				u"Временные файлы прослушанных треков SoundCloud / VK / YT / Яндекс"_q,
				_cacheAudioLbl, u"Очистить"_q, [this] {
					const qint64 freed = ClearAudioCache(_currentLocalTrack.localPath);
					refreshSettingsTab();
					ShowToast(freed > 0
						? u"✓ Аудио-кэш очищен: освобождено %1"_q.arg(FormatCacheBytes(freed))
						: u"Аудио-кэш уже пуст."_q);
				});

			makeRow(u"#a78bfa"_q,
				u"Кэш обложек"_q,
				u"Сохранённые миниатюры обложек для мгновенной прокрутки списков"_q,
				_cacheCoversLbl, u"Очистить"_q, [this] {
					const qint64 freed = ClearCoversCache();
					_coverPixmaps.clear();
					_coverLruOrder.clear();
					_coverFailed.clear();
					if (_trackList) _trackList->viewport()->update();
					if (_plTracksList) _plTracksList->viewport()->update();
					if (_artistTracksList) _artistTracksList->viewport()->update();
					refreshSettingsTab();
					ShowToast(freed > 0
						? u"✓ Кэш обложек очищен: освобождено %1"_q.arg(FormatCacheBytes(freed))
						: u"Кэш обложек уже пуст."_q);
				});

			makeRow(u"#4ade80"_q,
				u"Офлайн-кэш ♥ Любимых"_q,
				u"Скачанные треки для прослушивания без интернета (сами лайки сохраняются)"_q,
				_cacheLikesLbl, u"Очистить"_q, [this] {
					const auto st = ComputeCacheStats();
					if (st.offlineLikesBytes <= 0) {
						ShowToast(u"Офлайн-кэш Любимых уже пуст."_q);
						return;
					}
					const auto ans = QMessageBox::question(
						this,
						u"Очистить офлайн-кэш Любимых?"_q,
						u"Будут удалены скачанные файлы (%1, %2 шт.). Сами лайки и плейлисты останутся на месте."_q
							.arg(FormatCacheBytes(st.offlineLikesBytes)).arg(st.offlineLikesFiles));
					if (ans != QMessageBox::Yes) return;
					const qint64 freed = ClearOfflineLikesCache(_currentLocalTrack.localPath);
					refreshHomeLikedShelf();
					refreshSettingsTab();
					ShowToast(u"✓ Офлайн-кэш очищен: освобождено %1"_q.arg(FormatCacheBytes(freed)));
				});

			auto *footRow = new QHBoxLayout();
			_cacheDbLbl = new QLabel(u"База и библиотека: 0 Б"_q, card);
			_cacheDbLbl->setObjectName(u"Muted"_q);
			footRow->addWidget(_cacheDbLbl, 1);

			auto *clearTempBtn = new QPushButton(u"Очистить весь временный кэш"_q, card);
			clearTempBtn->setObjectName(u"AccentBtn"_q);
			connect(clearTempBtn, &QPushButton::clicked, this, [this] {
				const qint64 freed = ClearAudioCache(_currentLocalTrack.localPath) + ClearCoversCache();
				_coverPixmaps.clear();
				_coverLruOrder.clear();
				_coverFailed.clear();
				if (_trackList) _trackList->viewport()->update();
				if (_plTracksList) _plTracksList->viewport()->update();
				refreshSettingsTab();
				ShowToast(freed > 0
					? u"✓ Временный кэш очищен: освобождено %1 (офлайн-лайки сохранены)"_q.arg(FormatCacheBytes(freed))
					: u"Временный кэш уже пуст."_q);
			});
			footRow->addWidget(clearTempBtn);
			cl->addLayout(footRow);
			lay->addWidget(card);
		}

		// --- CARD 2: Flexible Automatic Cache Cleanup Rules ---
		{
			auto *card = new QFrame(_settingsHost);
			card->setObjectName(u"Card"_q);
			auto *cl = new QVBoxLayout(card);
			cl->setContentsMargins(16, 14, 16, 14);
			cl->setSpacing(9);

			auto *hdrRow = new QHBoxLayout();
			auto *title = new QLabel(u"Автоочистка кэша"_q, card);
			title->setStyleSheet(u"font-size: 14.5px; font-weight: 800;"_q);
			hdrRow->addWidget(title, 1);

			_cacheLastRunLbl = new QLabel(QString(), card);
			_cacheLastRunLbl->setObjectName(u"Muted"_q);
			hdrRow->addWidget(_cacheLastRunLbl);
			cl->addLayout(hdrRow);

			_chkAutoClean = new QCheckBox(u"Включить автоматическую очистку (старые треки удаляются по LRU)"_q, card);
			connect(_chkAutoClean, &QCheckBox::toggled, this, [this](bool on) {
				if (_updatingSettings) return;
				Current().cachePolicy.autoCleanEnabled = on;
				Save();
				refreshSettingsTab();
			});
			cl->addWidget(_chkAutoClean);

			auto addPolicyRow = [&](const QString &label, QComboBox *&comboOut, const std::vector<QPair<QString, int>> &opts, Fn<void(int)> onVal) {
				auto *r = new QHBoxLayout();
				auto *l = new QLabel(label, card);
				l->setStyleSheet(u"font-size: 12.5px;"_q);
				r->addWidget(l, 1);
				comboOut = new QComboBox(card);
				comboOut->setMinimumWidth(210);
				for (const auto &[txt, val] : opts) {
					comboOut->addItem(txt, val);
				}
				connect(comboOut, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
					if (_updatingSettings || idx < 0) return;
					onVal(comboOut->itemData(idx).toInt());
					Save();
					refreshSettingsTab();
				});
				r->addWidget(comboOut);
				cl->addLayout(r);
			};

			addPolicyRow(u"Максимальный размер аудио-кэша:"_q, _cmbMaxAudioMb, {
				{ u"128 МБ (экономный)"_q, 128 },
				{ u"256 МБ"_q, 256 },
				{ u"512 МБ (рекомендуется)"_q, 512 },
				{ u"1 ГБ"_q, 1024 },
				{ u"2 ГБ"_q, 2048 },
				{ u"4 ГБ"_q, 4096 },
				{ u"Без лимита"_q, 0 },
			}, [](int mb) { Current().cachePolicy.maxAudioCacheMb = mb; });

			addPolicyRow(u"Удалять треки из кэша старше:"_q, _cmbMaxAgeDays, {
				{ u"1 дня"_q, 1 },
				{ u"3 дней"_q, 3 },
				{ u"7 дней"_q, 7 },
				{ u"14 дней (рекомендуется)"_q, 14 },
				{ u"30 дней"_q, 30 },
				{ u"Не удалять по возрасту"_q, 0 },
			}, [](int days) { Current().cachePolicy.maxAgeDays = days; });

			addPolicyRow(u"Максимальный размер кэша обложек:"_q, _cmbMaxCoversMb, {
				{ u"16 МБ"_q, 16 },
				{ u"32 МБ"_q, 32 },
				{ u"64 МБ (рекомендуется)"_q, 64 },
				{ u"128 МБ"_q, 128 },
				{ u"256 МБ"_q, 256 },
				{ u"Без лимита"_q, 0 },
			}, [](int mb) { Current().cachePolicy.maxCoversCacheMb = mb; });

			_chkCleanOnExit = new QCheckBox(u"Очищать временный аудио-кэш при каждом выходе из xogram"_q, card);
			connect(_chkCleanOnExit, &QCheckBox::toggled, this, [this](bool on) {
				if (_updatingSettings) return;
				Current().cachePolicy.cleanOnExit = on;
				Save();
			});
			cl->addWidget(_chkCleanOnExit);

			_chkProtectLikes = new QCheckBox(u"Защищать офлайн-кэш ♥ Любимых от автоочистки"_q, card);
			connect(_chkProtectLikes, &QCheckBox::toggled, this, [this](bool on) {
				if (_updatingSettings) return;
				Current().cachePolicy.protectLikedTracks = on;
				Save();
			});
			cl->addWidget(_chkProtectLikes);

			auto *runRow = new QHBoxLayout();
			auto *hint = new QLabel(u"Автоочистка запускается при старте, каждые 15 минут и при выходе. Сейчас играющий трек не удаляется."_q, card);
			hint->setObjectName(u"Muted"_q);
			hint->setWordWrap(true);
			runRow->addWidget(hint, 1);

			auto *applyNowBtn = new QPushButton(u"Применить правила сейчас"_q, card);
			connect(applyNowBtn, &QPushButton::clicked, this, [this] {
				const qint64 freed = RunAutoCacheCleanup(_currentLocalTrack.localPath, false);
				refreshSettingsTab();
				ShowToast(freed > 0
					? u"✓ Автоочистка освободила %1"_q.arg(FormatCacheBytes(freed))
					: u"Кэш уже в пределах лимитов — удалять нечего."_q);
			});
			runRow->addWidget(applyNowBtn);
			cl->addLayout(runRow);
			lay->addWidget(card);
		}

		// --- CARD 3: Playback & Caching Behavior ---
		{
			auto *card = new QFrame(_settingsHost);
			card->setObjectName(u"Card"_q);
			auto *cl = new QVBoxLayout(card);
			cl->setContentsMargins(16, 14, 16, 14);
			cl->setSpacing(9);

			auto *title = new QLabel(u"Воспроизведение и кэширование"_q, card);
			title->setStyleSheet(u"font-size: 14.5px; font-weight: 800;"_q);
			cl->addWidget(title);

			auto *qRow = new QHBoxLayout();
			auto *ql = new QLabel(u"Качество потокового аудио:"_q, card);
			ql->setStyleSheet(u"font-size: 12.5px;"_q);
			qRow->addWidget(ql, 1);
			_cmbAudioQuality = new QComboBox(card);
			_cmbAudioQuality->setMinimumWidth(240);
			_cmbAudioQuality->addItem(u"Максимум (FLAC / Opus / 320k / 48 kHz)"_q, u"high"_q);
			_cmbAudioQuality->addItem(u"Стандарт (меньше трафика и кэша)"_q, u"standard"_q);
			connect(_cmbAudioQuality, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
				if (_updatingSettings || idx < 0) return;
				Current().audioQuality = _cmbAudioQuality->itemData(idx).toString();
				Save();
			});
			qRow->addWidget(_cmbAudioQuality);
			cl->addLayout(qRow);

			auto *cfRow = new QHBoxLayout();
			auto *cfl = new QLabel(u"Плавный переход между треками (Crossfade):"_q, card);
			cfl->setStyleSheet(u"font-size: 12.5px;"_q);
			cfRow->addWidget(cfl, 1);
			_cmbCrossfade = new QComboBox(card);
			_cmbCrossfade->setMinimumWidth(240);
			_cmbCrossfade->addItem(u"Выкл (Gapless без пауз)"_q, 0);
			_cmbCrossfade->addItem(u"2 сек (лёгкий стык)"_q, 2);
			_cmbCrossfade->addItem(u"4 сек (рекомендуется)"_q, 4);
			_cmbCrossfade->addItem(u"6 сек (плавный микс)"_q, 6);
			_cmbCrossfade->addItem(u"8 сек"_q, 8);
			_cmbCrossfade->addItem(u"10 сек (DJ-переход)"_q, 10);
			connect(_cmbCrossfade, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
				if (_updatingSettings || idx < 0) return;
				Current().crossfadeSec = _cmbCrossfade->itemData(idx).toInt();
				Save();
			});
			cfRow->addWidget(_cmbCrossfade);
			cl->addLayout(cfRow);

			_chkPreloadNext = new QCheckBox(u"Предзагружать и декодировать следующий трек в фоне (0 мс переключение)"_q, card);
			connect(_chkPreloadNext, &QCheckBox::toggled, this, [this](bool on) {
				if (_updatingSettings) return;
				Current().preloadNextTrack = on;
				Save();
			});
			cl->addWidget(_chkPreloadNext);

			_chkHdCovers = new QCheckBox(u"Загружать обложки высокого качества (HD до 1080×1080) в плеере"_q, card);
			connect(_chkHdCovers, &QCheckBox::toggled, this, [this](bool on) {
				if (_updatingSettings) return;
				Current().hdHeroCovers = on;
				Save();
			});
			cl->addWidget(_chkHdCovers);

			_chkCacheLikesSetting = new QCheckBox(u"Автоматически сохранять ♥ Любимые треки в офлайн-кэш"_q, card);
			connect(_chkCacheLikesSetting, &QCheckBox::toggled, this, [this](bool on) {
				if (_updatingSettings) return;
				Current().cacheLikedTracksOffline = on;
				Save();
				rebuildServicesUi();
			});
			cl->addWidget(_chkCacheLikesSetting);

			_chkYtDlpSetting = new QCheckBox(u"Использовать yt-dlp для полного разрешения треков (VK / YT / SC)"_q, card);
			connect(_chkYtDlpSetting, &QCheckBox::toggled, this, [this](bool on) {
				if (_updatingSettings) return;
				Current().ytDlpEnabled = on;
				Save();
				rebuildServicesUi();
			});
			cl->addWidget(_chkYtDlpSetting);
			lay->addWidget(card);
		}

		// --- CARD 4: Serverless Cloud Sync via Telegram Saved Messages ---
		{
			auto *card = new QFrame(_settingsHost);
			card->setObjectName(u"Card"_q);
			auto *cl = new QVBoxLayout(card);
			cl->setContentsMargins(16, 14, 16, 14);
			cl->setSpacing(9);

			auto *hdrRow = new QHBoxLayout();
			auto *title = new QLabel(u"Облачная синхронизация через Избранное Telegram"_q, card);
			title->setStyleSheet(u"font-size: 14.5px; font-weight: 800;"_q);
			hdrRow->addWidget(title, 1);

			_tgSyncStatusLbl = new QLabel(QString(), card);
			_tgSyncStatusLbl->setObjectName(u"Muted"_q);
			hdrRow->addWidget(_tgSyncStatusLbl);
			cl->addLayout(hdrRow);

			auto *desc = new QLabel(
				u"Переносит ♥ Любимые треки и все плейлисты между ПК (Linux и Windows) через ваш чат «Избранное» "
				"(#xogram_music_sync) — полностью без сторонних серверов и без передачи паролей/куки. "
				"При загрузке треки аккуратно объединяются без потери локальных."_q,
				card);
			desc->setObjectName(u"Muted"_q);
			desc->setWordWrap(true);
			cl->addWidget(desc);

			auto *btnRow = new QHBoxLayout();
			btnRow->setSpacing(8);
			auto *pushBtn = new QPushButton(u"☁  Сохранить библиотеку в Избранное"_q, card);
			pushBtn->setObjectName(u"AccentBtn"_q);
			connect(pushBtn, &QPushButton::clicked, this, [=] { syncLibraryPushToTelegram(); });
			auto *pullBtn = new QPushButton(u"⬇  Загрузить и объединить из Избранного"_q, card);
			connect(pullBtn, &QPushButton::clicked, this, [=] { syncLibraryPullFromTelegram(); });
			btnRow->addWidget(pushBtn, 1);
			btnRow->addWidget(pullBtn, 1);
			cl->addLayout(btnRow);
			lay->addWidget(card);
		}

		lay->addStretch(1);
		sc->setWidget(_settingsHost);
		return sc;
	}

	void refreshSettingsTab() {
		if (!_settingsHost) return;
		_updatingSettings = true;
		const auto st = ComputeCacheStats();
		const auto &cp = Current().cachePolicy;
		const auto skin = ResolveSkinColors(Current().theme, _hero ? _hero->ambientColor() : QColor());

		if (_cacheTotalBigLbl) {
			_cacheTotalBigLbl->setText(FormatCacheBytes(st.totalCacheBytes()));
			_cacheTotalBigLbl->setStyleSheet(u"font-size: 22px; font-weight: 800; color: %1;"_q.arg(skin.accent.name()));
		}
		if (_cacheSummaryLbl) {
			const QString limStr = (cp.maxAudioCacheMb > 0)
				? u"Лимит аудио: %1"_q.arg(FormatCacheBytes(qint64(cp.maxAudioCacheMb) * 1024LL * 1024LL))
				: u"Без лимита"_q;
			_cacheSummaryLbl->setText(u"%1 файлов на диске · %2"_q.arg(st.totalCacheFiles()).arg(limStr));
		}
		if (_cacheStorageBar) {
			_cacheStorageBar->setStats(st, cp.maxAudioCacheMb, skin.isLight);
		}
		if (_cacheAudioLbl) {
			_cacheAudioLbl->setText(u"%1 · %2 шт."_q.arg(FormatCacheBytes(st.audioBytes)).arg(st.audioFiles));
		}
		if (_cacheCoversLbl) {
			_cacheCoversLbl->setText(u"%1 · %2 шт."_q.arg(FormatCacheBytes(st.coversBytes)).arg(st.coversFiles));
		}
		if (_cacheLikesLbl) {
			_cacheLikesLbl->setText(u"%1 · %2 шт."_q.arg(FormatCacheBytes(st.offlineLikesBytes)).arg(st.offlineLikesFiles));
		}
		if (_cacheDbLbl) {
			_cacheDbLbl->setText(u"База и библиотека: %1 · плейлистов: %2 · ♥ %3"_q
				.arg(FormatCacheBytes(st.dbBytes))
				.arg(Current().playlists.size())
				.arg(Current().likedTracks.size()));
		}
		if (_cacheLastRunLbl) {
			if (cp.lastAutoCleanUtc > 0) {
				const auto dt = QDateTime::fromSecsSinceEpoch(cp.lastAutoCleanUtc);
				_cacheLastRunLbl->setText(u"Последняя проверка: %1"_q.arg(dt.toString(u"dd.MM HH:mm"_q)));
			} else {
				_cacheLastRunLbl->setText(u"Ещё не запускалась"_q);
			}
		}

		if (_chkAutoClean) _chkAutoClean->setChecked(cp.autoCleanEnabled);
		auto selectComboVal = [](QComboBox *cb, const QVariant &v) {
			if (!cb) return;
			const int i = cb->findData(v);
			if (i >= 0) cb->setCurrentIndex(i);
		};
		selectComboVal(_cmbMaxAudioMb, cp.maxAudioCacheMb);
		selectComboVal(_cmbMaxAgeDays, cp.maxAgeDays);
		selectComboVal(_cmbMaxCoversMb, cp.maxCoversCacheMb);
		if (_cmbMaxAudioMb) _cmbMaxAudioMb->setEnabled(cp.autoCleanEnabled);
		if (_cmbMaxAgeDays) _cmbMaxAgeDays->setEnabled(cp.autoCleanEnabled);
		if (_cmbMaxCoversMb) _cmbMaxCoversMb->setEnabled(cp.autoCleanEnabled);
		if (_chkCleanOnExit) _chkCleanOnExit->setChecked(cp.cleanOnExit);
		if (_chkProtectLikes) _chkProtectLikes->setChecked(cp.protectLikedTracks);

		selectComboVal(_cmbAudioQuality, Current().audioQuality);
		selectComboVal(_cmbCrossfade, Current().crossfadeSec);
		if (_chkPreloadNext) _chkPreloadNext->setChecked(Current().preloadNextTrack);
		if (_chkHdCovers) _chkHdCovers->setChecked(Current().hdHeroCovers);
		if (_chkCacheLikesSetting) _chkCacheLikesSetting->setChecked(Current().cacheLikedTracksOffline);
		if (_chkYtDlpSetting) _chkYtDlpSetting->setChecked(Current().ytDlpEnabled);
		if (_tgSyncStatusLbl) {
			const auto ts = Current().lastTelegramSyncUtc;
			const QString when = (ts > 0)
				? QDateTime::fromSecsSinceEpoch(ts).toString(u"dd.MM HH:mm"_q)
				: u"ещё не было"_q;
			_tgSyncStatusLbl->setText(u"♥ %1 · %2 пл. · синк: %3"_q
				.arg(Current().likedTracks.size())
				.arg(Current().playlists.size())
				.arg(when));
		}
		_updatingSettings = false;
	}

	void rebuildServicesUi() {
		_proxyStatusLbl = nullptr;
		while (auto *it = _servicesLay->takeAt(0)) {
			if (auto *w = it->widget()) w->deleteLater();
			delete it;
		}

		// --- CARD 1: Smart Rotating Free Proxy + Custom HTTP/SOCKS5 Proxy ---
		{
			auto *pxCard = new QFrame(_servicesHost);
			pxCard->setObjectName(u"Card"_q);
			auto *pl = new QVBoxLayout(pxCard);
			pl->setContentsMargins(12, 10, 12, 10);
			pl->setSpacing(6);

			auto *topR = new QHBoxLayout();
			auto *nm = new QLabel(u"Умный прокси (обход геоблоков SoundCloud / Deezer / API)"_q, pxCard);
			nm->setStyleSheet(u"font-size: 13px; font-weight: 700; color: #ffffff;"_q);
			topR->addWidget(nm, 1);

			auto *modeCombo = new QComboBox(pxCard);
			modeCombo->addItem(u"Авто (бесплатный пул)"_q, u"auto"_q);
			modeCombo->addItem(u"Всегда через прокси"_q, u"always"_q);
			modeCombo->addItem(u"Свой HTTP / SOCKS5"_q, u"custom"_q);
			modeCombo->addItem(u"Выключен"_q, u"off"_q);
			const int mi = modeCombo->findData(Current().proxyMode);
			modeCombo->setCurrentIndex(mi >= 0 ? mi : 0);
			connect(modeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
				const QString m = modeCombo->itemData(idx).toString();
				Current().proxyMode = m;
				Save();
				if (_proxyMgr) _proxyMgr->configure(Current().proxyMode, Current().customProxyUrl);
				if (_proxyMgr) _proxyMgr->applyTo(_proxyNet);
			});
			topR->addWidget(modeCombo);
			pl->addLayout(topR);

			auto *botR = new QHBoxLayout();
			_proxyStatusLbl = new QLabel(_proxyMgr ? _proxyMgr->statusText() : u"○ Прокси не инициализирован"_q, pxCard);
			_proxyStatusLbl->setObjectName(u"Muted"_q);
			botR->addWidget(_proxyStatusLbl, 1);

			auto *customBtn = new QPushButton(u"Свой прокси…"_q, pxCard);
			connect(customBtn, &QPushButton::clicked, this, [=] { configureCustomProxy(); });
			botR->addWidget(customBtn);

			auto *checkBtn = new QPushButton(u"↻ Проверить пул"_q, pxCard);
			checkBtn->setObjectName(u"AccentBtn"_q);
			connect(checkBtn, &QPushButton::clicked, this, [=] {
				if (_proxyMgr) {
					ShowToast(u"Проверяем быстрые рабочие HTTPS-прокси…"_q);
					_proxyMgr->refreshPool(true);
				}
			});
			botR->addWidget(checkBtn);
			pl->addLayout(botR);
			_servicesLay->addWidget(pxCard);
		}

		// --- CARD 2: Audio Quality (48kHz Kaiser DSP / FLAC / Opus) & Optional yt-dlp Accelerator ---
		{
			auto *qCard = new QFrame(_servicesHost);
			qCard->setObjectName(u"Card"_q);
			auto *qOuter = new QVBoxLayout(qCard);
			qOuter->setContentsMargins(12, 10, 12, 10);
			qOuter->setSpacing(7);

			auto *ql = new QHBoxLayout();
			ql->setSpacing(10);

			auto *qualInfo = new QVBoxLayout();
			qualInfo->setSpacing(3);
			auto *qNm = new QLabel(u"Качество звука, офлайн-лайки и yt-dlp"_q, qCard);
			qNm->setStyleSheet(u"font-size: 13px; font-weight: 700;"_q);
			const bool hasYt = !_ytDlpPath.isEmpty();
			auto *qSub = new QLabel(
				hasYt
					? u"● 48 kHz Kaiser DSP · yt-dlp найден (%1)"_q.arg(_ytDlpPath)
					: u"● 48 kHz Kaiser DSP · yt-dlp не найден в PATH (опционально)"_q,
				qCard);
			qSub->setStyleSheet(hasYt ? u"color: #4ade80; font-size: 11px;"_q : u"color: #8a8f9e; font-size: 11px;"_q);
			qualInfo->addWidget(qNm);
			qualInfo->addWidget(qSub);
			ql->addLayout(qualInfo, 1);

			auto *ytChk = new QCheckBox(u"yt-dlp (быстрые фуллы)"_q, qCard);
			ytChk->setChecked(Current().ytDlpEnabled && hasYt);
			ytChk->setEnabled(hasYt);
			connect(ytChk, &QCheckBox::toggled, this, [=](bool on) {
				Current().ytDlpEnabled = on;
				Save();
			});
			ql->addWidget(ytChk);

			auto *qCombo = new QComboBox(qCard);
			qCombo->addItem(u"Максимум (FLAC/Opus/320k)"_q, u"high"_q);
			qCombo->addItem(u"Стандарт (быстрее трафик)"_q, u"standard"_q);
			qCombo->setCurrentIndex(Current().audioQuality == u"standard"_q ? 1 : 0);
			connect(qCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
				Current().audioQuality = qCombo->itemData(idx).toString();
				Save();
			});
			ql->addWidget(qCombo);
			qOuter->addLayout(ql);

			auto *offRow = new QHBoxLayout();
			offRow->setSpacing(8);
			auto *offChk = new QCheckBox(u"Кэшировать лайкнутые треки на диск (слушать без интернета)"_q, qCard);
			offChk->setChecked(Current().cacheLikedTracksOffline);
			connect(offChk, &QCheckBox::toggled, this, [=](bool on) {
				Current().cacheLikedTracksOffline = on;
				Save();
				refreshHomeLikedShelf();
			});
			offRow->addWidget(offChk, 1);
			auto *cacheNowBtn = new QPushButton(u"⬇ Скачать все лайки (%1)"_q.arg(Current().likedTracks.size()), qCard);
			connect(cacheNowBtn, &QPushButton::clicked, this, [=] {
				Current().cacheLikedTracksOffline = true;
				Save();
				cacheAllLikedTracksOffline();
				rebuildServicesUi();
				refreshHomeLikedShelf();
			});
			offRow->addWidget(cacheNowBtn);
			qOuter->addLayout(offRow);
			_servicesLay->addWidget(qCard);
		}

		// --- CARD 3: xogram-music-api backend + Telegram Music Channels ---
		{
			auto *apiCard = new QFrame(_servicesHost);
			apiCard->setObjectName(u"Card"_q);
			auto *al = new QHBoxLayout(apiCard);
			al->setContentsMargins(12, 9, 12, 9);
			auto *info = new QVBoxLayout();
			info->setSpacing(2);
			auto *nm = new QLabel(u"xogram-music-api (Бэкенд метаданных, текстов и волны)"_q, apiCard);
			nm->setStyleSheet(u"font-size: 13px; font-weight: 700;"_q);
			const bool okApi = !Current().apiBaseUrl.isEmpty();
			auto *st = new QLabel(
				okApi
					? u"● %1 · TG каналов: %2"_q.arg(Current().apiBaseUrl).arg(Current().tgMusicChannels.size())
					: u"○ Работает напрямую (ЯМ + iTunes + SC + VK + LRCLIB)"_q,
				apiCard);
			st->setStyleSheet(okApi ? u"color: #4ade80; font-size: 11px;"_q : u"color: #909bb2; font-size: 11px;"_q);
			info->addWidget(nm);
			info->addWidget(st);
			al->addLayout(info, 1);

			auto *chBtn = new QPushButton(u"TG каналы…"_q, apiCard);
			connect(chBtn, &QPushButton::clicked, this, [=] { configureTgMusicChannels(); });
			al->addWidget(chBtn);

			auto *cfgBtn = new QPushButton(okApi ? u"Изменить API…"_q : u"Настроить API…"_q, apiCard);
			connect(cfgBtn, &QPushButton::clicked, this, [=] { configureMusicApiBackend(); });
			al->addWidget(cfgBtn);
			_servicesLay->addWidget(apiCard);
		}

		// --- CARD 4: Universal Browser Session Sync (Zen / Firefox / Chrome / Brave / cookies.txt) ---
		{
			_detectedBrowsers = DetectInstalledBrowsers();
			auto *brCard = new QFrame(_servicesHost);
			brCard->setObjectName(u"Card"_q);
			auto *bl = new QVBoxLayout(brCard);
			bl->setContentsMargins(12, 10, 12, 10);
			bl->setSpacing(6);

			auto *topR = new QHBoxLayout();
			auto *bTitle = new QLabel(u"Быстрый вход из браузера (подхватить активную сессию без повторного логина)"_q, brCard);
			bTitle->setStyleSheet(u"font-size: 13px; font-weight: 700;"_q);
			topR->addWidget(bTitle, 1);

			auto *rescanBtn = new QPushButton(u"↻"_q, brCard);
			rescanBtn->setFixedSize(36, 30);
			rescanBtn->setStyleSheet(u"padding: 0px; min-width: 0px; font-size: 14px; font-weight: 700;"_q);
			rescanBtn->setToolTip(u"Пересканировать установленные браузеры"_q);
			connect(rescanBtn, &QPushButton::clicked, this, [=] { rebuildServicesUi(); });
			topR->addWidget(rescanBtn);
			bl->addLayout(topR);

			auto *botR = new QHBoxLayout();
			botR->setSpacing(6);
			_browserCombo = new QComboBox(brCard);
			int selIdx = 0;
			if (_detectedBrowsers.empty()) {
				_browserCombo->addItem(u"Браузеры не найдены — используй «Войти и перенести» или cookies.txt"_q, QString());
				_browserCombo->setEnabled(false);
			} else {
				for (int bi = 0; bi < int(_detectedBrowsers.size()); ++bi) {
					const auto &b = _detectedBrowsers[bi];
					const QString tag = (b.family == u"gecko"_q) ? u" · прямой синк"_q : u" · yt-dlp / cookies.txt"_q;
					_browserCombo->addItem(b.displayLabel + tag, b.id);
					if (b.id == Current().preferredBrowserId) selIdx = bi;
				}
				_browserCombo->setCurrentIndex(selIdx);
				if (Current().preferredBrowserId.isEmpty()) {
					Current().preferredBrowserId = _detectedBrowsers[selIdx].id;
				}
				connect(_browserCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
					if (idx >= 0 && idx < int(_detectedBrowsers.size())) {
						Current().preferredBrowserId = _detectedBrowsers[idx].id;
						Save();
					}
				});
			}
			botR->addWidget(_browserCombo, 1);

			auto *cookieFileBtn = new QPushButton(u"Импорт cookies.txt…"_q, brCard);
			cookieFileBtn->setToolTip(u"Запасной способ для Chrome/Яндекс: загрузить экспортированный файл cookies.txt (Netscape формат)"_q);
			connect(cookieFileBtn, &QPushButton::clicked, this, [=] {
				const QStringList plats = { u"VK Музыка"_q, u"Яндекс Музыка"_q, u"YouTube Music"_q, u"SoundCloud"_q, u"Spotify"_q };
				const QStringList ids = { u"vk"_q, u"yandex"_q, u"youtube"_q, u"soundcloud"_q, u"spotify"_q };
				bool ok = false;
				const QString pick = QInputDialog::getItem(this, u"Импорт из cookies.txt"_q, u"Выбери площадку:"_q, plats, 0, false, &ok);
				if (!ok) return;
				const int pi = plats.indexOf(pick);
				if (pi >= 0) syncPlatformFromCookiesFile(ids[pi]);
			});
			botR->addWidget(cookieFileBtn);
			bl->addLayout(botR);

			auto *hint = new QLabel(
				_detectedBrowsers.empty()
					? u"Войди на любую площадку через кнопку «Войти и перенести» ниже — xogram автоматически перехватит треки и плейлисты."_q
					: u"Нажми «Из браузера» у нужной площадки — Zen / Firefox читаются напрямую, а «Войти и перенести» работает везде (включая новый VK и YT Music)."_q,
				brCard);
			hint->setObjectName(u"Muted"_q);
			hint->setWordWrap(true);
			bl->addWidget(hint);
			_servicesLay->addWidget(brCard);
		}

		// --- PLATFORM ACCOUNTS & LIBRARY TRANSFER CARDS (Release-ready clean UI!) ---
		for (int i = 0; i < int(Current().services.size()); ++i) {
			auto &svc = Current().services[i];
			auto *card = new QFrame(_servicesHost);
			card->setObjectName(u"Card"_q);
			auto *cl = new QHBoxLayout(card);
			cl->setContentsMargins(12, 9, 12, 9);
			cl->setSpacing(6);

			auto *info = new QVBoxLayout();
			info->setSpacing(2);
			QString displayName = svc.name;
			if (svc.id == u"vk"_q) displayName = u"VK Музыка"_q;
			else if (svc.id == u"yandex"_q) displayName = u"Яндекс Музыка"_q;
			else if (svc.id == u"spotify"_q) displayName = u"Spotify"_q;
			else if (svc.id == u"soundcloud"_q) displayName = u"SoundCloud"_q;
			else if (svc.id == u"youtube"_q) displayName = u"YouTube Music"_q;

			auto *nm = new QLabel(displayName, card);
			nm->setStyleSheet(u"font-size: 13px; font-weight: 700;"_q);

			QString statusStr;
			if (svc.connected && !svc.accountLabel.isEmpty()) {
				statusStr = u"● "_q + svc.accountLabel;
			} else if (svc.id == u"vk"_q && !Current().vkLibrary.empty()) {
				statusStr = u"● Подключён · %1 треков в библиотеке VK"_q.arg(Current().vkLibrary.size());
			} else if (svc.connected) {
				statusStr = u"● Подключён"_q;
			} else {
				statusStr = u"○ Перенос лайков и плейлистов: через браузер или встроенное окно"_q;
			}
			const bool isConn = svc.connected || (svc.id == u"vk"_q && !Current().vkLibrary.empty());
			auto *st = new QLabel(statusStr, card);
			st->setStyleSheet(isConn ? u"color: #4ade80; font-size: 11px;"_q : u"color: #909bb2; font-size: 11px;"_q);
			info->addWidget(nm);
			info->addWidget(st);
			cl->addLayout(info, 1);

			if (svc.id == u"telegram"_q) {
				auto *syncBtn = new QPushButton(u"↻ Сканировать TG"_q, card);
				syncBtn->setObjectName(u"AccentBtn"_q);
				connect(syncBtn, &QPushButton::clicked, this, [=] { searchTelegramMusic(QString()); switchTab(0); });
				cl->addWidget(syncBtn);
			} else {
				const QString sid = svc.id;
				if (!svc.cookieHeader.isEmpty()) {
					auto *refBtn = new QPushButton(u"↻"_q, card);
					refBtn->setFixedSize(36, 32);
					refBtn->setStyleSheet(u"padding: 0px; min-width: 0px; font-size: 14px; font-weight: 700;"_q);
					refBtn->setToolTip(u"Обновить библиотеку и плейлисты в фоне по сохранённой сессии"_q);
					connect(refBtn, &QPushButton::clicked, this, [=] { syncPlatformFromSavedCookies(sid); });
					cl->addWidget(refBtn);
				}

				if (!_detectedBrowsers.empty()) {
					auto *brBtn = new QPushButton(u"Из браузера"_q, card);
					brBtn->setToolTip(u"Подхватить активный вход из выбранного браузера без повторного логина"_q);
					connect(brBtn, &QPushButton::clicked, this, [=] { syncPlatformFromBrowser(sid); });
					cl->addWidget(brBtn);
				}

				auto *webSyncBtn = new QPushButton(u"Войти и перенести"_q, card);
				webSyncBtn->setObjectName(u"AccentBtn"_q);
				connect(webSyncBtn, &QPushButton::clicked, this, [=] {
					if (sid == u"vk"_q) openPlatformAccountSync(u"vk"_q, u"https://vk.com/audios"_q, u"VK Музыка"_q);
					else if (sid == u"yandex"_q) openPlatformAccountSync(u"yandex"_q, u"https://music.yandex.ru/collection"_q, u"Яндекс Музыка"_q);
					else if (sid == u"spotify"_q) openPlatformAccountSync(u"spotify"_q, u"https://open.spotify.com/collection/tracks"_q, u"Spotify"_q);
					else if (sid == u"soundcloud"_q) openPlatformAccountSync(u"soundcloud"_q, u"https://soundcloud.com/you/likes"_q, u"SoundCloud"_q);
					else openPlatformAccountSync(u"youtube"_q, u"https://music.youtube.com/library"_q, u"YouTube Music"_q);
				});
				cl->addWidget(webSyncBtn);

				auto *moreBtn = new QPushButton(u"⋯"_q, card);
				moreBtn->setFixedSize(36, 32);
				moreBtn->setStyleSheet(u"padding: 0px; min-width: 0px; font-size: 15px; font-weight: 700;"_q);
				moreBtn->setToolTip(u"Дополнительные способы переноса (cookies.txt, OAuth, профиль)"_q);
				connect(moreBtn, &QPushButton::clicked, this, [=] {
					QMenu m(this);
					m.addAction(u"📄  Импорт из файла cookies.txt…"_q, this, [=] { syncPlatformFromCookiesFile(sid); });
					if (sid == u"soundcloud"_q) {
						m.addAction(u"👤  Импорт лайков и плейлистов по нику…"_q, this, [=] { importSoundCloudUserProfile(); });
					}
					if (sid == u"yandex"_q && !ServiceToken(u"yandex"_q).isEmpty()) {
						m.addAction(u"↻  Синхронизировать лайки через OAuth"_q, this, [=] { syncYandexUserLikes(); });
					}
					m.addSeparator();
					const QString tokLbl = (sid == u"soundcloud"_q)
						? u"🔑  Задать SoundCloud client_id вручную…"_q
						: (sid == u"yandex"_q ? u"🔑  Задать Yandex OAuth токен вручную…"_q : u"🔑  Задать OAuth токен вручную…"_q);
					m.addAction(tokLbl, this, [=] { connectOfficialService(i); });
					if (Current().services[i].connected || !Current().services[i].cookieHeader.isEmpty()) {
						m.addSeparator();
						m.addAction(u"✕  Отключить сохранённую сессию"_q, this, [=] {
							Current().services[i].connected = false;
							Current().services[i].accountLabel.clear();
							Current().services[i].cookieHeader.clear();
							Save();
							rebuildServicesUi();
							ShowToast(u"Сессия отключена."_q);
						});
					}
					m.exec(moreBtn->mapToGlobal(QPoint(0, moreBtn->height() + 4)));
				});
				cl->addWidget(moreBtn);
			}
			_servicesLay->addWidget(card);
		}
		_servicesLay->addStretch(1);
	}

	void configureCustomProxy() {
		bool ok = false;
		const QString def = Current().customProxyUrl.isEmpty()
			? u"http://127.0.0.1:7897"_q
			: Current().customProxyUrl;
		const QString val = QInputDialog::getText(
			this, u"Свой HTTP / SOCKS5 прокси"_q,
			u"Адрес прокси (например http://127.0.0.1:7897 для Clash или socks5://127.0.0.1:1080):"_q,
			QLineEdit::Normal, def, &ok).trimmed();
		if (!ok) return;
		Current().customProxyUrl = val;
		if (!val.isEmpty()) Current().proxyMode = u"custom"_q;
		Save();
		if (_proxyMgr) {
			_proxyMgr->configure(Current().proxyMode, Current().customProxyUrl);
			_proxyMgr->applyTo(_proxyNet);
		}
		rebuildServicesUi();
		ShowToast(val.isEmpty() ? u"Свой прокси очищен."_q : (u"Прокси задан: "_q + val));
	}

	void showAccountTransferPicker() {
		const QStringList opts = {
			u"VK Музыка (войти в аккаунт и перенести треки/плейлисты)"_q,
			u"Яндекс Музыка (войти и перенести «Мне нравится» и плейлисты)"_q,
			u"Spotify (войти и перенести Любимые треки и плейлисты)"_q,
			u"SoundCloud (войти или перенести лайки/плейлисты)"_q,
			u"YouTube Music (войти и перенести библиотеку)"_q,
		};
		bool ok = false;
		const QString pick = QInputDialog::getItem(
			this, u"Перенос музыки из аккаунта"_q,
			u"Выбери площадку для входа внутри xogram:"_q, opts, 0, false, &ok);
		if (!ok) return;
		const int idx = opts.indexOf(pick);
		if (idx == 0) openPlatformAccountSync(u"vk"_q, u"https://vk.com/audios"_q, u"VK Музыка"_q);
		else if (idx == 1) openPlatformAccountSync(u"yandex"_q, u"https://music.yandex.ru/collection"_q, u"Яндекс Музыка"_q);
		else if (idx == 2) openPlatformAccountSync(u"spotify"_q, u"https://open.spotify.com/collection/tracks"_q, u"Spotify"_q);
		else if (idx == 3) openPlatformAccountSync(u"soundcloud"_q, u"https://soundcloud.com/you/likes"_q, u"SoundCloud"_q);
		else if (idx == 4) openPlatformAccountSync(u"youtube"_q, u"https://music.youtube.com/library"_q, u"YouTube Music"_q);
	}

	// Auto-resolve SoundCloud's public web frontend client_id (zero secret spoofing — public JS asset key)
	void ensureSoundCloudClientId(Fn<void(const QString &cid)> onDone, bool forceRefresh = false) {
		const QString existing = ServiceToken(u"soundcloud"_q);
		if (!forceRefresh && !existing.isEmpty()) {
			if (onDone) onDone(existing);
			return;
		}
		ShowToast(u"Получаем публичный SoundCloud client_id…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);
		auto *mgr = (_proxyMgr && _proxyMgr->mode() == u"always"_q && _proxyMgr->hasWorkingProxy()) ? _proxyNet : _net;
		auto *homeRep = mgr->get(makeSoundCloudRequest(QUrl(u"https://soundcloud.com/"_q)));
		connect(homeRep, &QNetworkReply::finished, this, [=] {
			homeRep->deleteLater();
			if (!weak) return;
			if (homeRep->error() != QNetworkReply::NoError) {
				if (onDone) onDone(QString());
				return;
			}
			const QString html = QString::fromUtf8(homeRep->readAll());
			QRegularExpression re(u"https://a-v2\\.sndcdn\\.com/assets/[0-9a-zA-Z_-]+\\.js"_q);
			auto it = re.globalMatch(html);
			QStringList jsUrls;
			while (it.hasNext()) {
				const QString u = it.next().captured(0);
				if (!jsUrls.contains(u)) jsUrls << u;
			}
			std::reverse(jsUrls.begin(), jsUrls.end());
			if (jsUrls.size() > 8) jsUrls = jsUrls.mid(0, 8);
			auto idx = std::make_shared<int>(0);
			auto step = std::make_shared<std::function<void()>>();
			*step = [weak, jsUrls, idx, step, mgr, onDone]() {
				if (!weak || *idx >= jsUrls.size()) {
					if (onDone) onDone(QString());
					return;
				}
				const QString jsUrl = jsUrls[(*idx)++];
				auto *jr = mgr->get(makeSoundCloudRequest(QUrl(jsUrl)));
				connect(jr, &QNetworkReply::finished, weak, [=] {
					jr->deleteLater();
					if (!weak) return;
					if (jr->error() == QNetworkReply::NoError) {
						const QString body = QString::fromUtf8(jr->readAll());
						const auto m = QRegularExpression(u"client_id\\s*[:=]\\s*\"([a-zA-Z0-9]{24,40})\""_q).match(body);
						if (m.hasMatch()) {
							const QString found = m.captured(1);
							for (auto &svc : Current().services) {
								if (svc.id == u"soundcloud"_q) {
									svc.token = found;
									svc.connected = true;
									svc.accountLabel = u"Готов (авто client_id)"_q;
								}
							}
							Save();
							weak->rebuildServicesUi();
							if (onDone) onDone(found);
							return;
						}
					}
					(*step)();
				});
			};
			(*step)();
		});
	}

	const BrowserProfileInfo *selectedBrowserProfile() const {
		if (_detectedBrowsers.empty()) return nullptr;
		if (_browserCombo) {
			const int idx = _browserCombo->currentIndex();
			if (idx >= 0 && idx < int(_detectedBrowsers.size())) {
				return &_detectedBrowsers[idx];
			}
		}
		for (const auto &b : _detectedBrowsers) {
			if (b.id == Current().preferredBrowserId) return &b;
		}
		return &_detectedBrowsers.front();
	}

	static QString platformNiceTitle(const QString &platformId) {
		if (platformId == u"vk"_q) return u"VK Музыка"_q;
		if (platformId == u"yandex"_q) return u"Яндекс Музыка"_q;
		if (platformId == u"youtube"_q) return u"YouTube Music"_q;
		if (platformId == u"soundcloud"_q) return u"SoundCloud"_q;
		if (platformId == u"spotify"_q) return u"Spotify"_q;
		return platformId.toUpper();
	}

	void applySelectedSyncCollections(
			const SyncResult &res,
			const std::vector<int> &chosenIndices,
			bool addLikesToHome,
			bool likesOnlyMode) {
		QSet<QString> vkExisting;
		if (res.platformId == u"vk"_q) {
			for (const auto &vt : Current().vkLibrary) {
				vkExisting.insert(TrackLikeKey(vt.artist, vt.title));
			}
		}
		QSet<QString> likedExisting;
		for (const auto &lt : Current().likedTracks) {
			likedExisting.insert(TrackLikeKey(lt.artist, lt.title));
		}

		int addedPlaylists = 0;
		int updatedPlaylists = 0;
		int totalTracksImported = 0;
		int addedToLikes = 0;
		int addedToVk = 0;
		TrackSource mainSrc = TrackSource::WebLink;

		for (const int idx : chosenIndices) {
			if (idx < 0 || idx >= int(res.collections.size())) continue;
			const auto &col = res.collections[idx];
			if (col.tracks.empty()) continue;
			mainSrc = col.source;
			totalTracksImported += int(col.tracks.size());

			for (const auto &mt : col.tracks) {
				const QString key = TrackLikeKey(mt.artist, mt.title);
				if (res.platformId == u"vk"_q && !vkExisting.contains(key)) {
					vkExisting.insert(key);
					Current().vkLibrary.push_back(mt);
					++addedToVk;
				}
				if ((likesOnlyMode || (addLikesToHome && col.isLikes)) && !likedExisting.contains(key)) {
					likedExisting.insert(key);
					Current().likedTracks.insert(Current().likedTracks.begin(), mt);
					++addedToLikes;
				}
			}

			if (!likesOnlyMode) {
				MusicPlaylist pl;
				pl.id = col.id.isEmpty()
					? u"sync_%1_%2"_q.arg(res.platformId).arg(QDateTime::currentMSecsSinceEpoch())
					: col.id;
				pl.name = col.name.isEmpty() ? platformNiceTitle(res.platformId) : col.name;
				pl.accentColor = SourceColor(col.source);
				pl.tracks = col.tracks;

				int existingIdx = -1;
				for (int pi = 0; pi < int(Current().playlists.size()); ++pi) {
					if (Current().playlists[pi].id == pl.id) {
						existingIdx = pi;
						break;
					}
				}
				if (existingIdx >= 0) {
					Current().playlists[existingIdx] = std::move(pl);
					_selectedPlaylist = existingIdx;
					++updatedPlaylists;
				} else {
					Current().playlists.push_back(std::move(pl));
					_selectedPlaylist = int(Current().playlists.size()) - 1;
					++addedPlaylists;
				}
			}
		}

		if (totalTracksImported <= 0) {
			ShowToast(u"Ничего не выбрано для переноса."_q);
			return;
		}

		for (auto &svc : Current().services) {
			if (svc.id == res.platformId) {
				svc.connected = true;
				if (!res.cookieHeader.isEmpty()) svc.cookieHeader = res.cookieHeader;
				const QString who = res.accountName.isEmpty() ? u"Подключён"_q : res.accountName;
				svc.accountLabel = (res.platformId == u"vk"_q)
					? u"%1 · %2 треков в VK"_q.arg(who).arg(Current().vkLibrary.size())
					: u"%1 · %2 треков"_q.arg(who).arg(totalTracksImported);
			}
		}
		Save();
		refreshHomeLikedShelf();
		refreshPlaylists();
		refreshCombinedList();
		rebuildServicesUi();

		if (likesOnlyMode) {
			const QString pk = platformKeyForSource(mainSrc);
			_activeHomeLikesFilter = pk;
			_activeHomeFilterLabel = u"♥ %1"_q.arg(platformDisplayName(pk));
			switchTab(0);
			updateHomeVsSearchMode(false);
			refreshHomeLikedShelf();
			refreshCombinedList();
			ShowToast(u"♥ %1: добавлено %2 треков в Любимые (+%3 новых)!"_q
				.arg(platformNiceTitle(res.platformId)).arg(totalTracksImported).arg(addedToLikes));
		} else {
			switchTab(2);
			QString summary = u"✓ %1: перенесено %2 треков"_q.arg(platformNiceTitle(res.platformId)).arg(totalTracksImported);
			if (addedPlaylists + updatedPlaylists > 0) {
				summary += u" · плейлистов: %1"_q.arg(addedPlaylists + updatedPlaylists);
			}
			if (addedToLikes > 0) summary += u" · ♥ +%1"_q.arg(addedToLikes);
			if (addedToVk > 0) summary += u" · VK поиск +%1"_q.arg(addedToVk);
			ShowToast(summary);
		}
	}

	void handleSyncResult(SyncResult res, bool forceLikesOnly = false) {
		if (!res.ok || res.collections.empty() || res.totalTracks() <= 0) {
			ShowToast(res.error.isEmpty()
				? u"На странице пока не найдено треков — открой «Моя музыка», «Лайки» или плейлист."_q
				: res.error);
			return;
		}
		if (forceLikesOnly) {
			std::vector<int> all;
			for (int i = 0; i < int(res.collections.size()); ++i) all.push_back(i);
			applySelectedSyncCollections(res, all, true, true);
			return;
		}

		// Clean themed picker dialog with checkboxes for Likes + every discovered playlist!
		auto *dlg = new QDialog(this);
		dlg->setAttribute(Qt::WA_DeleteOnClose);
		dlg->setWindowTitle(u"Перенос из %1"_q.arg(platformNiceTitle(res.platformId)));
		dlg->resize(520, 420);
		dlg->setStyleSheet(
			u"QDialog { background: #0d0f15; color: #f4f6fc; }"
			"QListWidget { background: #141722; border: 1px solid rgba(255,255,255,0.10); border-radius: 10px; padding: 6px; }"
			"QListWidget::item { padding: 7px 6px; color: #f4f6fc; }"
			"QPushButton { background: rgba(255,255,255,0.08); border: 1px solid rgba(255,255,255,0.14); border-radius: 9px; padding: 7px 14px; color: #fff; font-weight: 600; }"
			"QPushButton#Primary { background: #6366f1; border: none; }"
			"QCheckBox { color: #e2e8f0; spacing: 8px; }"_q);

		auto *lay = new QVBoxLayout(dlg);
		lay->setContentsMargins(16, 14, 16, 14);
		lay->setSpacing(10);

		const QString who = res.accountName.isEmpty() ? platformNiceTitle(res.platformId) : (platformNiceTitle(res.platformId) + u" · "_q + res.accountName);
		auto *hdr = new QLabel(u"Найдено: %1 треков в %2 списках (%3)"_q
			.arg(res.totalTracks()).arg(res.collections.size()).arg(who), dlg);
		hdr->setStyleSheet(u"font-size: 13.5px; font-weight: 700; color: #4ade80;"_q);
		lay->addWidget(hdr);

		auto *list = new QListWidget(dlg);
		for (int i = 0; i < int(res.collections.size()); ++i) {
			const auto &c = res.collections[i];
			const QString tag = c.isLikes ? u" [Лайки / Библиотека]"_q : QString();
			auto *it = new QListWidgetItem(u"%1  (%2 треков)%3"_q.arg(c.name).arg(c.tracks.size()).arg(tag), list);
			it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
			it->setCheckState(Qt::Checked);
		}
		lay->addWidget(list, 1);

		auto *chkHomeLikes = new QCheckBox(u"Также добавить лайки / «Мою музыку» в ♥ Любимые на главной"_q, dlg);
		chkHomeLikes->setChecked(true);
		lay->addWidget(chkHomeLikes);

		auto *btns = new QHBoxLayout();
		auto *selAll = new QPushButton(u"Выбрать все"_q, dlg);
		connect(selAll, &QPushButton::clicked, dlg, [=] {
			for (int i = 0; i < list->count(); ++i) list->item(i)->setCheckState(Qt::Checked);
		});
		auto *selNone = new QPushButton(u"Снять все"_q, dlg);
		connect(selNone, &QPushButton::clicked, dlg, [=] {
			for (int i = 0; i < list->count(); ++i) list->item(i)->setCheckState(Qt::Unchecked);
		});
		auto *cancelBtn = new QPushButton(u"Отмена"_q, dlg);
		connect(cancelBtn, &QPushButton::clicked, dlg, &QDialog::reject);

		auto *okBtn = new QPushButton(u"✓ Перенести выбранное"_q, dlg);
		okBtn->setObjectName(u"Primary"_q);
		auto sharedRes = std::make_shared<SyncResult>(std::move(res));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(okBtn, &QPushButton::clicked, dlg, [=] {
			std::vector<int> chosen;
			for (int i = 0; i < list->count(); ++i) {
				if (list->item(i)->checkState() == Qt::Checked) chosen.push_back(i);
			}
			if (chosen.empty()) {
				ShowToast(u"Выбери хотя бы один список для переноса."_q);
				return;
			}
			const bool addLikes = chkHomeLikes->isChecked();
			dlg->accept();
			if (weak) weak->applySelectedSyncCollections(*sharedRes, chosen, addLikes, false);
		});
		btns->addWidget(selAll);
		btns->addWidget(selNone);
		btns->addStretch(1);
		btns->addWidget(cancelBtn);
		btns->addWidget(okBtn);
		lay->addLayout(btns);
		dlg->show();
		dlg->raise();
		dlg->activateWindow();
	}

	QNetworkAccessManager *syncNetForPlatform(const QString &platformId) {
		const bool needsProxy = (platformId == u"youtube"_q || platformId == u"soundcloud"_q || platformId == u"spotify"_q);
		if (needsProxy && _proxyMgr
			&& (_proxyMgr->mode() == u"custom"_q || _proxyMgr->mode() == u"always"_q)
			&& _proxyMgr->hasWorkingProxy()) {
			_proxyMgr->applyTo(_proxyNet);
			return _proxyNet;
		}
		return _net;
	}

	void syncPlatformFromBrowser(const QString &platformId) {
		const auto *br = selectedBrowserProfile();
		if (!br) {
			ShowToast(u"Браузер не найден — нажми «Войти и перенести»."_q);
			return;
		}
		const auto weak = QPointer<MusicHubWidget>(this);
		if (br->family == u"gecko"_q) {
			const auto cookies = ReadGeckoCookies(br->cookieDbPath, PlatformCookieDomains(platformId));
			const QString header = BuildCookieHeader(cookies);
			if (header.isEmpty()) {
				ShowToast(u"В %1 нет кук для %2 — сначала войди на сайт в %1 или нажми «Войти и перенести»."_q
					.arg(br->browserName, platformNiceTitle(platformId)));
				return;
			}
			ShowToast(u"⚡ Синхронизируем %1 из %2…"_q.arg(platformNiceTitle(platformId), br->browserName));
			auto runSync = [weak, platformId, header](const QString &scCid, bool canRetryRefresh) {
				if (!weak) return;
				SyncPlatformWithCookieHeader(weak->syncNetForPlatform(platformId), platformId, header, scCid, [weak, platformId, header, canRetryRefresh](SyncResult res) {
					if (!weak) return;
					if (!res.ok && platformId == u"soundcloud"_q && canRetryRefresh) {
						weak->ensureSoundCloudClientId([weak, header](const QString &freshCid) {
							if (!weak) return;
							SyncPlatformWithCookieHeader(weak->syncNetForPlatform(u"soundcloud"_q), u"soundcloud"_q, header, freshCid, [weak](SyncResult res2) {
								if (weak) weak->handleSyncResult(std::move(res2), false);
							});
						}, true);
						return;
					}
					weak->handleSyncResult(std::move(res), false);
				});
			};
			if (platformId == u"soundcloud"_q && ServiceToken(u"soundcloud"_q).isEmpty()) {
				ensureSoundCloudClientId([runSync](const QString &cid) { runSync(cid, false); }, true);
			} else {
				runSync(ServiceToken(u"soundcloud"_q), platformId == u"soundcloud"_q);
			}
			return;
		}

		// Chromium family (Chrome / Chromium / Brave / Vivaldi / Edge / Opera / Yandex Browser):
		// YT Music & SoundCloud work directly via yt-dlp --cookies-from-browser; for others offer cookies.txt or WebView!
		if ((platformId == u"youtube"_q || platformId == u"soundcloud"_q) && !_ytDlpPath.isEmpty()) {
			ShowToast(u"⚡ Читаем %1 из %2 через yt-dlp…"_q.arg(platformNiceTitle(platformId), br->browserName));
			SyncPlatformWithYtDlpBrowser(this, _ytDlpPath, *br, platformId, [weak](SyncResult res) {
				if (weak) weak->handleSyncResult(std::move(res), false);
			});
			return;
		}
		ShowToast(u"%1 шифрует куки через системный keyring — для %2 используй «Войти и перенести» или «⋯ → cookies.txt»."_q
			.arg(br->browserName, platformNiceTitle(platformId)));
	}

	void syncPlatformFromCookiesFile(const QString &platformId) {
		const QString dlDir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
		const QString path = QFileDialog::getOpenFileName(
			this, u"Выбери экспортированный файл cookies.txt (%1)"_q.arg(platformNiceTitle(platformId)),
			dlDir.isEmpty() ? QDir::homePath() : dlDir,
			u"Cookies (*.txt);;All (*)"_q);
		if (path.isEmpty()) return;
		const auto cookies = ParseNetscapeCookiesFile(path, PlatformCookieDomains(platformId));
		const QString header = BuildCookieHeader(cookies);
		if (header.isEmpty()) {
			ShowToast(u"В файле cookies.txt не найдено активных кук для %1."_q.arg(platformNiceTitle(platformId)));
			return;
		}
		ShowToast(u"⚡ Синхронизируем %1 по cookies.txt…"_q.arg(platformNiceTitle(platformId)));
		const auto weak = QPointer<MusicHubWidget>(this);
		auto runSync = [weak, platformId, header](const QString &scCid, bool canRetryRefresh) {
			if (!weak) return;
			SyncPlatformWithCookieHeader(weak->syncNetForPlatform(platformId), platformId, header, scCid, [weak, platformId, header, canRetryRefresh](SyncResult res) {
				if (!weak) return;
				if (!res.ok && platformId == u"soundcloud"_q && canRetryRefresh) {
					weak->ensureSoundCloudClientId([weak, header](const QString &freshCid) {
						if (!weak) return;
						SyncPlatformWithCookieHeader(weak->syncNetForPlatform(u"soundcloud"_q), u"soundcloud"_q, header, freshCid, [weak](SyncResult res2) {
							if (weak) weak->handleSyncResult(std::move(res2), false);
						});
					}, true);
					return;
				}
				weak->handleSyncResult(std::move(res), false);
			});
		};
		if (platformId == u"soundcloud"_q && ServiceToken(u"soundcloud"_q).isEmpty()) {
			ensureSoundCloudClientId([runSync](const QString &cid) { runSync(cid, false); }, true);
		} else {
			runSync(ServiceToken(u"soundcloud"_q), platformId == u"soundcloud"_q);
		}
	}

	void syncPlatformFromSavedCookies(const QString &platformId) {
		QString header;
		for (const auto &svc : Current().services) {
			if (svc.id == platformId) { header = svc.cookieHeader; break; }
		}
		if (header.isEmpty()) {
			syncPlatformFromBrowser(platformId);
			return;
		}
		ShowToast(u"↻ Обновляем %1 в фоне…"_q.arg(platformNiceTitle(platformId)));
		const auto weak = QPointer<MusicHubWidget>(this);
		SyncPlatformWithCookieHeader(syncNetForPlatform(platformId), platformId, header, ServiceToken(u"soundcloud"_q), [weak](SyncResult res) {
			if (weak) weak->handleSyncResult(std::move(res), false);
		});
	}

	// ============================================================================
	// Native Embedded In-App Account Login & Passive fetch/XHR Library Transfer (Webview::Window)
	// Supports VK Music (new VKUI React SPA), YouTube Music, Yandex Music, Spotify & SoundCloud!
	// Zero DRM bypass, zero spoofed client secrets — user authenticates natively (with 2FA/QR)!
	// ============================================================================
	void openPlatformAccountSync(const QString &platformId, const QString &startUrl, const QString &titleHint) {
		_accountWebview.reset();
		const QString storageDir = QFileInfo(MusicCacheDir()).absolutePath() + u"/wv_accounts"_q;
		QDir().mkpath(storageDir);

		Webview::WindowConfig cfg;
		cfg.opaqueBg = QColor(0x0b, 0x0c, 0x10);
		cfg.storageId = Webview::StorageId{
			.path = storageDir,
			.token = QByteArray::fromHex("a9c42e81b37f4c9d8e2a1170d6f052c3"),
		};
		cfg.allowThirdPartyCookies = true;
		cfg.mode = Webview::WindowMode::External;
		cfg.windowStyle = Webview::WindowStyle::Default;
		cfg.initialSize = QSize(1080, 760);

		_accountWebview = std::make_unique<Webview::Window>(nullptr, std::move(cfg));
		if (!_accountWebview || !_accountWebview->valid()) {
			_accountWebview.reset();
			ShowToast(u"WebView недоступен в системе — используй «Из браузера» или cookies.txt."_q);
			QDesktopServices::openUrl(QUrl(startUrl));
			return;
		}

		const auto weak = QPointer<MusicHubWidget>(this);
		_accountWebview->setExternalWindowCloseHandler([weak] {
			crl::on_main(weak, [weak] {
				if (weak) weak->_accountWebview.reset();
			});
		});

		// Keep OAuth login popups (VK ID, Yandex ID, Google OAuth, Spotify) inside the same embedded window!
		_accountWebview->setNavigationPolicyHandler([weak](QString url, bool newWindow) {
			if (newWindow && (url.startsWith(u"https://"_q) || url.startsWith(u"http://"_q))) {
				crl::on_main(weak, [weak, url] {
					if (weak && weak->_accountWebview) {
						weak->_accountWebview->navigate(url);
					}
				});
				return false;
			}
			return true;
		});

		_accountWebview->setMessageHandler([weak, platformId, titleHint](const QJsonDocument &doc) {
			crl::on_main(weak, [weak, platformId, titleHint, doc] {
				if (!weak) return;
				const auto obj = doc.object();
				if (obj[u"event"_q].toString() != u"xogram_import_tracks"_q) return;

				const QString capturedScCid = obj[u"scClientId"_q].toString().trimmed();
				if (!capturedScCid.isEmpty() && ServiceToken(u"soundcloud"_q).isEmpty()) {
					for (auto &svc : Current().services) {
						if (svc.id == u"soundcloud"_q) {
							svc.token = capturedScCid;
							svc.connected = true;
						}
					}
					Save();
				}

				TrackSource src = TrackSource::WebLink;
				if (platformId == u"vk"_q) src = TrackSource::VkMusic;
				else if (platformId == u"yandex"_q) src = TrackSource::YandexMusic;
				else if (platformId == u"spotify"_q) src = TrackSource::Spotify;
				else if (platformId == u"soundcloud"_q) src = TrackSource::SoundCloud;
				else if (platformId == u"youtube"_q) src = TrackSource::YouTube;

				auto parseTracksArray = [&](const QJsonArray &arr) {
					std::vector<MusicTrack> list;
					QSet<QString> seen;
					for (const auto &v : arr) {
						const auto to = v.toObject();
						const QString title = to[u"title"_q].toString().trimmed();
						const QString artist = to[u"artist"_q].toString().trimmed();
						if (title.isEmpty()) continue;
						const QString k = TrackLikeKey(artist, title);
						if (seen.contains(k)) continue;
						seen.insert(k);

						MusicTrack mt;
						mt.id = to[u"id"_q].toString().trimmed();
						if (mt.id.isEmpty()) mt.id = u"%1_%2"_q.arg(platformId).arg(list.size());
						mt.providerTrackId = mt.id;
						mt.title = title;
						mt.artist = artist.isEmpty() ? titleHint : artist;
						mt.album = to[u"album"_q].toString().trimmed();
						mt.durationSec = std::max(0, to[u"durationSec"_q].toInt(0));
						mt.coverUrl = to[u"coverUrl"_q].toString().trimmed();
						mt.source = src;
						list.push_back(std::move(mt));
					}
					return list;
				};

				SyncResult res;
				res.platformId = platformId;
				res.accountName = obj[u"accountName"_q].toString().trimmed();

				const auto colsArr = obj[u"collections"_q].toArray();
				for (const auto &cv : colsArr) {
					const auto co = cv.toObject();
					auto tracks = parseTracksArray(co[u"tracks"_q].toArray());
					if (tracks.empty()) continue;
					SyncedCollection col;
					col.id = co[u"id"_q].toString().trimmed();
					col.name = co[u"name"_q].toString().trimmed();
					if (col.name.isEmpty()) col.name = u"♥ "_q + titleHint;
					col.isLikes = co[u"isLikes"_q].toBool(false);
					col.source = src;
					col.tracks = std::move(tracks);
					res.collections.push_back(std::move(col));
				}

				// Fallback if only flat tracks array arrived
				if (res.collections.empty()) {
					auto tracks = parseTracksArray(obj[u"tracks"_q].toArray());
					if (!tracks.empty()) {
						QString plName = obj[u"playlistName"_q].toString().trimmed();
						if (plName.isEmpty() || plName.size() > 64) plName = u"♥ "_q + titleHint;
						SyncedCollection col;
						col.id = u"sync_%1_%2"_q.arg(platformId).arg(QDateTime::currentMSecsSinceEpoch());
						col.name = plName;
						col.isLikes = true;
						col.source = src;
						col.tracks = std::move(tracks);
						res.collections.push_back(std::move(col));
					}
				}
				res.ok = (res.totalTracks() > 0);
				const QString mode = obj[u"mode"_q].toString(u"picker"_q);
				weak->handleSyncResult(std::move(res), mode == u"likes"_q);
			});
		});

		// Inject document-start passive fetch/XHR + React Fiber + Shadow DOM interceptor!
		_accountWebview->init(BuildWebviewSyncScript(platformId));
		_accountWebview->navigate(startUrl);
		ShowToast(u"Войди в %1 — как только внизу загорится зелёный счётчик треков, нажми «⬇ Перенести…»!"_q.arg(titleHint));
	}

	void importSoundCloudUserProfile() {
		bool ok = false;
		QString uInput = QInputDialog::getText(
			this, u"Импорт профиля SoundCloud"_q,
			u"Ник или ссылка на профиль SoundCloud (например monstercat или https://soundcloud.com/username):"_q,
			QLineEdit::Normal, u"https://soundcloud.com/"_q, &ok).trimmed();
		if (!ok || uInput.isEmpty() || uInput == u"https://soundcloud.com/"_q) return;
		if (!uInput.startsWith(u"http://"_q) && !uInput.startsWith(u"https://"_q)) {
			uInput = u"https://soundcloud.com/"_q + uInput.remove(QRegularExpression(u"^[@/]+"_q));
		}

		const auto weak = QPointer<MusicHubWidget>(this);
		auto runPublicImport = [weak, uInput](const QString &cid, bool canRetryRefresh) {
			if (!weak) return;
			if (cid.isEmpty()) {
				ShowToast(u"Не удалось получить SoundCloud client_id — укажи вручную в Источниках."_q);
				return;
			}
			ShowToast(u"⚡ Загружаем ВСЕ лайки и плейлисты профиля SoundCloud (может занять пару секунд)…"_q);
			SyncSoundCloudPublicProfile(weak->syncNetForPlatform(u"soundcloud"_q), uInput, cid, [weak, uInput, canRetryRefresh](SyncResult res) {
				if (!weak) return;
				if (!res.ok && canRetryRefresh) {
					weak->ensureSoundCloudClientId([weak, uInput](const QString &freshCid) {
						if (!weak) return;
						SyncSoundCloudPublicProfile(weak->syncNetForPlatform(u"soundcloud"_q), uInput, freshCid, [weak](SyncResult res2) {
							if (weak) weak->handleSyncResult(std::move(res2), false);
						});
					}, true);
					return;
				}
				weak->handleSyncResult(std::move(res), false);
			});
		};
		ensureSoundCloudClientId([runPublicImport](const QString &cid) {
			runPublicImport(cid, true);
		});
	}

	void connectOfficialService(int idx) {
		if (idx < 0 || idx >= int(Current().services.size())) return;
		auto &svc = Current().services[idx];
		QString prompt;
		if (svc.id == u"soundcloud"_q) {
			prompt = u"Enter your SoundCloud client_id (enables full SoundCloud search, playback & playlist URL import):"_q;
		} else if (svc.id == u"yandex"_q) {
			prompt = u"Enter your Yandex Music OAuth token (unencrypted streams only, zero DRM bypass; enables search, playback & Likes sync):"_q;
		} else {
			QDesktopServices::openUrl(QUrl(svc.authUrl));
			prompt = u"Enter official OAuth access token for %1:"_q.arg(svc.name);
		}
		bool ok = false;
		QString token = QInputDialog::getText(
			this, u"Configure "_q + svc.name, prompt, QLineEdit::Normal, svc.token, &ok).trimmed();
		if (!ok || token.isEmpty()) return;
		if (svc.id == u"yandex"_q && token.startsWith(u"OAuth "_q, Qt::CaseInsensitive)) {
			token = token.mid(6).trimmed();
		}
		if (svc.id == u"soundcloud"_q && token.startsWith(u"client_id="_q, Qt::CaseInsensitive)) {
			token = token.mid(10).trimmed();
		}
		svc.token = token;
		svc.connected = true;
		svc.accountLabel = (svc.id == u"soundcloud"_q)
			? u"Ready (SoundCloud API v2)"_q
			: (svc.id == u"yandex"_q ? u"Ready (Yandex OAuth · No-DRM)"_q : u"Connected (Official OAuth)"_q);
		Save();
		rebuildServicesUi();
		ShowToast(u"✓ %1 ready for search & playback!"_q.arg(svc.name));
	}

	// ============================================================================
	// REAL-TIME EQ APPLICATION ON BOTH TELEGRAM SONGS AND LOCAL TRACKS!
	// ============================================================================
	void applyEqLiveNow() {
		BumpLiveEqRevision();
		if (_mode == Mode::TelegramLive) {
			const auto mp = ::Media::Player::instance();
			const auto st = mp->getState(AudioMsgId::Type::Song);
			mp->setPlaybackSpeed(Current().eq.speedRatio);
			// Immediately re-buffer at current timestamp so user hears EQ change in <50ms!
			if (st.length > 0 && !::Media::Player::IsStoppedOrStopping(st.state)) {
				const double frac = std::clamp(double(st.position) / double(st.length), 0.0, 0.999);
				mp->finishSeeking(AudioMsgId::Type::Song, frac);
			}
		} else if (_localPlaying && !_currentLocalTrack.localPath.isEmpty()) {
			startLocalTrack(_currentLocalTrack, _currentPosSec);
		}
	}

	// ============================================================================
	// Unified Multi-Provider Search (Noverplay-style: TG + SoundCloud + Yandex + Deezer + Local)
	// Strictly NO DRM bypass / NO token spoofing — user's own official tokens & public APIs only!
	// ============================================================================
	void updateSearchStatus() {
		if (!_statusLbl) return;
		QStringList parts;
		if (!_tgTracks.empty()) parts << u"%1 TG"_q.arg(_tgTracks.size());
		if (!_vkMatchedIdx.empty()) parts << u"%1 VK"_q.arg(_vkMatchedIdx.size());
		if (_apiResult.ok && !_apiResult.groups.empty()) {
			QStringList ps;
			for (const auto &g : _apiResult.groups) {
				if (g.status == u"unsupported"_q) continue;
				const QString tag = g.provider.left(3).toUpper();
				ps << (g.status == u"ok"_q ? u"%1:%2"_q.arg(tag).arg(g.trackCount) : u"%1:%2"_q.arg(tag, g.status));
			}
			if (!ps.isEmpty()) parts << (u"API["_q + ps.join(u" "_q) + u"]"_q);
		}
		if (!_ymTracks.empty()) parts << u"%1 YM"_q.arg(_ymTracks.size());
		if (!_catalogTracks.empty()) parts << u"%1 iTunes"_q.arg(_catalogTracks.size());
		if (!_scTracks.empty()) parts << u"%1 SC"_q.arg(_scTracks.size());
		if (!_audiusTracks.empty()) parts << u"%1 AU"_q.arg(_audiusTracks.size());
		if (parts.isEmpty()) parts << u"0 треков"_q;
		_statusLbl->setText(parts.join(u" · "_q));
	}

	static QNetworkRequest makeSoundCloudRequest(const QUrl &url) {
		QNetworkRequest req(url);
		req.setTransferTimeout(5000);
		req.setRawHeader("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");
		req.setRawHeader("Accept", "application/json, text/javascript, */*; q=0.1");
		req.setRawHeader("Origin", "https://soundcloud.com");
		req.setRawHeader("Referer", "https://soundcloud.com/");
		req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
		return req;
	}

	static QNetworkRequest makeMediaDownloadRequest(const QUrl &url) {
		QNetworkRequest req(url);
		req.setTransferTimeout(8000);
		req.setRawHeader("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");
		req.setRawHeader("Accept", "*/*");
		req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
		return req;
	}

	static QNetworkRequest makeYandexRequest(const QUrl &url, const QString &oauthToken) {
		QString clean = oauthToken.trimmed();
		if (clean.startsWith(u"OAuth "_q, Qt::CaseInsensitive)) {
			clean = clean.mid(6).trimmed();
		}
		QNetworkRequest req(url);
		req.setRawHeader("Authorization", ("OAuth " + clean).toUtf8());
		req.setRawHeader("User-Agent", "Yandex-Music-API");
		req.setRawHeader("Accept", "application/json");
		req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
		return req;
	}

	static bool hasOpenFullSoundCloudStream(const QJsonObject &o) {
		const QString access = o[u"access"_q].toString().toLower();
		const QString policy = o[u"policy"_q].toString().toUpper();
		if (access == u"blocked"_q || access == u"preview"_q || policy == u"BLOCK"_q) {
			return false;
		}
		if (o.contains(u"streamable"_q) && !o[u"streamable"_q].toBool(true)) {
			return false;
		}
		const auto trans = o[u"media"_q].toObject()[u"transcodings"_q].toArray();
		if (trans.isEmpty()) {
			// Some playlist stubs omit `media`, allow them to resolve on click.
			return !o.contains(u"media"_q);
		}
		for (const auto &tv : trans) {
			const auto to = tv.toObject();
			if (to[u"snipped"_q].toBool(false)) continue;
			const QString proto = to[u"format"_q].toObject()[u"protocol"_q].toString().toLower();
			if ((proto == u"progressive"_q || proto == u"hls"_q) && !to[u"url"_q].toString().isEmpty()) {
				return true;
			}
		}
		return false;
	}

	static CatalogTrackRef parseSoundCloudTrackObj(const QJsonObject &o) {
		CatalogTrackRef ct;
		ct.source = TrackSource::SoundCloud;
		ct.id = QString::number(o[u"id"_q].toVariant().toLongLong());
		ct.title = o[u"title"_q].toString().trimmed();
		const auto user = o[u"user"_q].toObject();
		ct.artist = user[u"username"_q].toString().trimmed();
		if (ct.artist.isEmpty()) ct.artist = u"SoundCloud Artist"_q;
		ct.artistId = QString::number(user[u"id"_q].toVariant().toLongLong());
		ct.durationSec = int(o[u"duration"_q].toVariant().toLongLong() / 1000);
		QString art = o[u"artwork_url"_q].toString();
		if (art.isEmpty()) art = user[u"avatar_url"_q].toString();
		if (!art.isEmpty()) art.replace(u"-large."_q, u"-t300x300."_q);
		ct.coverUrl = art;
		ct.externalUrl = o[u"permalink_url"_q].toString();
		ct.trackAuthorization = o[u"track_authorization"_q].toString();
		return ct;
	}

	static CatalogTrackRef parseAudiusTrackObj(const QJsonObject &o) {
		CatalogTrackRef ct;
		ct.source = TrackSource::Audius;
		ct.id = o[u"id"_q].toString().trimmed();
		ct.title = o[u"title"_q].toString().trimmed();
		const auto user = o[u"user"_q].toObject();
		ct.artist = user[u"name"_q].toString().trimmed();
		if (ct.artist.isEmpty()) ct.artist = user[u"handle"_q].toString().trimmed();
		if (ct.artist.isEmpty()) ct.artist = u"Audius Artist"_q;
		ct.artistId = user[u"id"_q].toString();
		ct.durationSec = o[u"duration"_q].toInt();
		const auto art = o[u"artwork"_q].toObject();
		ct.coverUrl = art[u"480x480"_q].toString();
		if (ct.coverUrl.isEmpty()) ct.coverUrl = art[u"150x150"_q].toString();
		const QString perm = o[u"permalink"_q].toString();
		ct.externalUrl = perm.isEmpty() ? QString() : (u"https://audius.co"_q + perm);
		return ct;
	}

	static CatalogTrackRef parseYandexTrackObj(const QJsonObject &o) {
		CatalogTrackRef ct;
		ct.source = TrackSource::YandexMusic;
		ct.id = o[u"id"_q].isString()
			? o[u"id"_q].toString()
			: QString::number(o[u"id"_q].toVariant().toLongLong());
		ct.title = o[u"title"_q].toString().trimmed();
		const auto version = o[u"version"_q].toString().trimmed();
		if (!version.isEmpty() && !ct.title.contains(version, Qt::CaseInsensitive)) {
			ct.title += u" (%1)"_q.arg(version);
		}
		QStringList artistNames;
		const auto artists = o[u"artists"_q].toArray();
		for (const auto &av : artists) {
			const auto ao = av.toObject();
			const auto n = ao[u"name"_q].toString().trimmed();
			if (!n.isEmpty()) artistNames << n;
			if (ct.artistId.isEmpty() && ao.contains(u"id"_q)) {
				ct.artistId = QString::number(ao[u"id"_q].toVariant().toLongLong());
			}
		}
		ct.artist = artistNames.isEmpty() ? u"Yandex Music"_q : artistNames.join(u", "_q);
		const auto albums = o[u"albums"_q].toArray();
		if (!albums.isEmpty()) {
			ct.album = albums.first().toObject()[u"title"_q].toString();
		}
		ct.durationSec = int(o[u"durationMs"_q].toVariant().toLongLong() / 1000);
		QString cov = o[u"coverUri"_q].toString();
		if (cov.isEmpty() && !albums.isEmpty()) {
			cov = albums.first().toObject()[u"coverUri"_q].toString();
		}
		if (!cov.isEmpty()) {
			cov.replace(u"%%"_q, u"400x400"_q);
			if (!cov.startsWith(u"http"_q)) cov = u"https://"_q + cov;
			ct.coverUrl = cov;
		}
		ct.externalUrl = u"https://music.yandex.ru/track/%1"_q.arg(ct.id);
		return ct;
	}

	void configureMusicApiBackend() {
		bool ok1 = false;
		const QString url = QInputDialog::getText(
			this, u"Configure xogram-music-api"_q,
			u"Backend Base URL (e.g. https://music.example.com/xogram-music):"_q,
			QLineEdit::Normal, Current().apiBaseUrl, &ok1).trimmed();
		if (!ok1) return;
		bool ok2 = false;
		const QString key = QInputDialog::getText(
			this, u"Configure xogram-music-api"_q,
			u"API Key (X-Xogram-Api-Key):"_q,
			QLineEdit::Password, Current().apiKey, &ok2).trimmed();
		if (!ok2) return;
		Current().apiBaseUrl = url;
		Current().apiKey = key;
		Save();
		if (_api) _api->configure(Current().apiBaseUrl, Current().apiKey);
		rebuildServicesUi();
		ShowToast(u"✓ xogram-music-api updated!"_q);
	}

	void configureTgMusicChannels() {
		bool ok = false;
		const QString cur = Current().tgMusicChannels.join(u", "_q);
		const QString val = QInputDialog::getText(
			this, u"Telegram Music Channels"_q,
			u"Comma-separated public @channels or chat names to include in full-track search:"_q,
			QLineEdit::Normal, cur, &ok).trimmed();
		if (!ok) return;
		Current().tgMusicChannels.clear();
		for (const auto &part : val.split(',', Qt::SkipEmptyParts)) {
			const auto clean = part.trimmed();
			if (!clean.isEmpty()) Current().tgMusicChannels << clean;
		}
		Save();
		rebuildServicesUi();
		ShowToast(u"✓ Saved %1 Telegram music channels."_q.arg(Current().tgMusicChannels.size()));
	}

	void runUnifiedSearch(const QString &query) {
		if (_explicitPreviewBtn) _explicitPreviewBtn->setVisible(false);
		const uint64_t gen = _api ? _api->nextSearchGeneration() : (++_activeSearchGen);
		_activeSearchGen = gen;

		searchTelegramMusic(query);
		// Instant local VK Music Library filter (0ms!)
		_vkMatchedIdx.clear();
		const auto &vkLib = Current().vkLibrary;
		const QString qLow = query.toLower();
		for (int i = 0; i < int(vkLib.size()); ++i) {
			if (qLow.isEmpty() || vkLib[i].title.toLower().contains(qLow) || vkLib[i].artist.toLower().contains(qLow)) {
				_vkMatchedIdx.push_back(i);
			}
		}
		if (!query.isEmpty()) {
			if (_statusLbl) _statusLbl->setText(u"Ищем по площадкам…"_q);
			// 1. xogram-music-api backend (if configured & reachable, fast 3.5s timeout)
			if (_api && _api->isConfigured()) {
				const auto weak = QPointer<MusicHubWidget>(this);
				_api->search(query, _searchType, 25, gen, [=](uint64_t rGen, ApiSearchResult res) {
					if (!weak || weak->_activeSearchGen != rGen) return;
					weak->_apiResult = std::move(res);
					weak->updateSearchStatus();
					weak->refreshCombinedList();
				});
			} else {
				_apiResult = {};
			}
			// 2. Direct multi-platform search in parallel (works ALWAYS without VPN/VPS!)
			if (_searchType == u"lyrics"_q) {
				searchLrclibDirect(query, gen);
			} else {
				// Yandex Music Public/OAuth search (tracks + artists + albums + covers!)
				searchYandexMusic(query, gen);
				// iTunes Public Catalog search (tracks + albums + high-res 400x400 covers!)
				searchPublicCatalog(query, gen);
				if (_searchType == u"all"_q || _searchType == u"tracks"_q) {
					if (!ServiceToken(u"soundcloud"_q).isEmpty()) {
						searchSoundCloud(query, gen);
					} else if (!_scAutoFetchTried) {
						_scAutoFetchTried = true;
						const auto weak = QPointer<MusicHubWidget>(this);
						ensureSoundCloudClientId([weak, query, gen](const QString &cid) {
							if (weak && !cid.isEmpty() && weak->_activeSearchGen == gen) {
								weak->searchSoundCloud(query, gen);
							}
						});
					} else {
						_scTracks.clear();
					}
				} else {
					_scTracks.clear();
				}
			}
			refreshCombinedList();
		} else {
			if (_api) _api->abortActiveSearch();
			_apiResult = {};
			_scTracks.clear();
			_ymTracks.clear();
			_audiusTracks.clear();
			_catalogTracks.clear();
			_directArtists.clear();
			_directAlbums.clear();
			_directLyrics.clear();
			refreshCombinedList();
		}
	}

	void searchLrclibDirect(const QString &query, uint64_t gen) {
		QUrl url(u"https://lrclib.net/api/search"_q);
		QUrlQuery q;
		q.addQueryItem(u"q"_q, query);
		url.setQuery(q);
		QNetworkRequest req(url);
		req.setTransferTimeout(5000);
		req.setRawHeader("User-Agent", "xogram/1.0 (https://t.me/xogramo)");
		auto *rep = _net->get(req);
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(rep, &QNetworkReply::finished, this, [=] {
			rep->deleteLater();
			if (!weak || weak->_activeSearchGen != gen || rep->error() != QNetworkReply::NoError) return;
			const auto arr = QJsonDocument::fromJson(rep->readAll()).array();
			weak->_directLyrics.clear();
			const QString qLow = query.toLower();
			for (const auto &v : arr) {
				const auto o = v.toObject();
				CanonicalTrackMeta m;
				m.provider = u"lrclib"_q;
				m.externalId = QString::number(o[u"id"_q].toVariant().toLongLong());
				m.title = o[u"trackName"_q].toString();
				const auto art = o[u"artistName"_q].toString();
				if (!art.isEmpty()) m.artists << art;
				m.album = o[u"albumName"_q].toString();
				m.durationMs = int(o[u"duration"_q].toDouble() * 1000.0);
				m.sourceBadges << u"LRCLIB"_q;
				const QString plain = o[u"plainLyrics"_q].toString();
				if (!plain.isEmpty()) {
					for (const auto &ln : plain.split('\n')) {
						if (ln.toLower().contains(qLow)) {
							m.lyricsSnippet = ln.trimmed().left(80);
							break;
						}
					}
					if (m.lyricsSnippet.isEmpty()) m.lyricsSnippet = plain.section('\n', 0, 0).trimmed().left(80);
				}
				if (!m.title.isEmpty()) weak->_directLyrics.push_back(std::move(m));
				if (weak->_directLyrics.size() >= 25) break;
			}
			weak->updateSearchStatus();
			weak->refreshCombinedList();
		});
	}

	void searchAudius(const QString &query) {
		if (query.isEmpty()) return;
		QUrl url(u"https://api.audius.co/v1/tracks/search"_q);
		QUrlQuery q;
		q.addQueryItem(u"query"_q, query);
		q.addQueryItem(u"limit"_q, u"20"_q);
		url.setQuery(q);
		auto *reply = _net->get(makeMediaDownloadRequest(url));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || reply->error() != QNetworkReply::NoError) return;
			const auto arr = QJsonDocument::fromJson(reply->readAll()).object()[u"data"_q].toArray();
			weak->_audiusTracks.clear();
			for (const auto &v : arr) {
				const auto o = v.toObject();
				if (!o[u"is_streamable"_q].toBool(true)) continue;
				auto ct = parseAudiusTrackObj(o);
				if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
					weak->_audiusTracks.push_back(std::move(ct));
				}
			}
			weak->updateSearchStatus();
			weak->refreshCombinedList();
		});
	}

	void searchSoundCloud(const QString &query, uint64_t gen = 0, bool useProxy = false, int proxyRetries = 1) {
		const QString cid = ServiceToken(u"soundcloud"_q);
		if (cid.isEmpty() || query.isEmpty()) return;
		QUrl url(u"https://api-v2.soundcloud.com/search/tracks"_q);
		QUrlQuery q;
		q.addQueryItem(u"q"_q, query);
		q.addQueryItem(u"limit"_q, u"40"_q);
		q.addQueryItem(u"linked_partitioning"_q, u"true"_q);
		q.addQueryItem(u"access"_q, u"playable"_q);
		q.addQueryItem(u"client_id"_q, cid);
		url.setQuery(q);

		const bool forceProxy = useProxy || (_proxyMgr && _proxyMgr->mode() == u"always"_q && _proxyMgr->hasWorkingProxy());
		if (forceProxy && _proxyMgr) _proxyMgr->applyTo(_proxyNet);
		auto *mgr = forceProxy ? _proxyNet : _net;

		auto *reply = mgr->get(makeSoundCloudRequest(url));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || (gen != 0 && weak->_activeSearchGen != gen)) return;
			if (reply->error() != QNetworkReply::NoError) {
				const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				if (code == 401 || code == 403) {
					ShowToast(u"SoundCloud client_id устарел/неверен (HTTP %1) — обнови в Источниках."_q.arg(code));
					return;
				}
				if (forceProxy && proxyRetries > 0 && weak->_proxyMgr && weak->_proxyMgr->reportActiveFailure()) {
					weak->searchSoundCloud(query, gen, true, proxyRetries - 1);
				} else if (!forceProxy && weak->_proxyMgr && weak->_proxyMgr->mode() != u"off"_q) {
					weak->_proxyMgr->ensureReady([weak, query, gen](bool ok) {
						if (weak && ok && (gen == 0 || weak->_activeSearchGen == gen)) {
							weak->searchSoundCloud(query, gen, true, 1);
						}
					});
				}
				return;
			}
			const auto arr = QJsonDocument::fromJson(reply->readAll()).object()[u"collection"_q].toArray();
			std::vector<CatalogTrackRef> found;
			for (const auto &v : arr) {
				const auto o = v.toObject();
				if (!hasOpenFullSoundCloudStream(o)) continue;
				auto ct = parseSoundCloudTrackObj(o);
				if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
					found.push_back(std::move(ct));
				}
			}
			// Geo-block auto-unblock: if RU IP returned tracks but 0 open full streams (e.g. major labels),
			// transparently re-query via our verified free proxy pool!
			if (found.empty() && !arr.isEmpty() && !forceProxy && weak->_proxyMgr && weak->_proxyMgr->mode() != u"off"_q) {
				weak->_proxyMgr->ensureReady([weak, query, gen](bool ok) {
					if (weak && ok && (gen == 0 || weak->_activeSearchGen == gen)) {
						weak->searchSoundCloud(query, gen, true, 1);
					}
				});
				return;
			}
			weak->_scTracks = std::move(found);
			weak->updateSearchStatus();
			weak->refreshCombinedList();
		});
	}

	void searchYandexMusic(const QString &query, uint64_t gen = 0) {
		if (query.isEmpty()) return;
		const QString tok = ServiceToken(u"yandex"_q);
		QUrl url(u"https://api.music.yandex.net/search"_q);
		QUrlQuery q;
		q.addQueryItem(u"text"_q, query);
		q.addQueryItem(u"type"_q, u"all"_q);
		q.addQueryItem(u"page"_q, u"0"_q);
		url.setQuery(q);
		QNetworkRequest req = tok.isEmpty() ? QNetworkRequest(url) : makeYandexRequest(url, tok);
		if (tok.isEmpty()) {
			req.setRawHeader("User-Agent", "Yandex-Music-API");
			req.setRawHeader("Accept", "application/json");
		}
		req.setTransferTimeout(5000);
		auto *reply = _net->get(req);
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || (gen != 0 && weak->_activeSearchGen != gen)) return;
			if (reply->error() != QNetworkReply::NoError) return;
			const auto res = QJsonDocument::fromJson(reply->readAll()).object()[u"result"_q].toObject();
			const auto trArr = res[u"tracks"_q].toObject()[u"results"_q].toArray();
			weak->_ymTracks.clear();
			for (const auto &v : trArr) {
				auto ct = parseYandexTrackObj(v.toObject());
				if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
					weak->_ymTracks.push_back(std::move(ct));
				}
			}
			weak->_directArtists.clear();
			for (const auto &v : res[u"artists"_q].toObject()[u"results"_q].toArray()) {
				const auto ao = v.toObject();
				ApiArtistCard a;
				a.provider = u"yandex"_q;
				a.externalId = QString::number(ao[u"id"_q].toVariant().toLongLong());
				a.name = ao[u"name"_q].toString().trimmed();
				QString cov = ao[u"cover"_q].toObject()[u"uri"_q].toString();
				if (!cov.isEmpty()) {
					cov.replace(u"%%"_q, u"400x400"_q);
					if (!cov.startsWith(u"http"_q)) cov = u"https://"_q + cov;
					a.coverUrl = cov;
				}
				a.albums = ao[u"counts"_q].toObject()[u"directAlbums"_q].toInt();
				a.fans = ao[u"counts"_q].toObject()[u"tracks"_q].toInt();
				if (!a.name.isEmpty()) weak->_directArtists.push_back(std::move(a));
			}
			weak->_directAlbums.clear();
			for (const auto &v : res[u"albums"_q].toObject()[u"results"_q].toArray()) {
				const auto alo = v.toObject();
				ApiAlbumCard al;
				al.provider = u"yandex"_q;
				al.externalId = QString::number(alo[u"id"_q].toVariant().toLongLong());
				al.title = alo[u"title"_q].toString().trimmed();
				const auto arts = alo[u"artists"_q].toArray();
				if (!arts.isEmpty()) al.artist = arts.first().toObject()[u"name"_q].toString();
				al.trackCount = alo[u"trackCount"_q].toInt();
				QString cov = alo[u"coverUri"_q].toString();
				if (!cov.isEmpty()) {
					cov.replace(u"%%"_q, u"400x400"_q);
					if (!cov.startsWith(u"http"_q)) cov = u"https://"_q + cov;
					al.coverUrl = cov;
				}
				if (!al.title.isEmpty()) weak->_directAlbums.push_back(std::move(al));
			}
			weak->updateSearchStatus();
			weak->refreshCombinedList();
		});
	}

	void searchTelegramMusic(const QString &query, Fn<void(bool foundFirst)> onDone = nullptr) {
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (!controller) return;
		auto &session = controller->session();
		if (query.isEmpty() && _statusLbl) _statusLbl->setText(u"Загрузка медиатеки…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);

		session.api().request(MTPmessages_SearchGlobal(
			MTP_flags(MTPmessages_SearchGlobal::Flag(0)),
			MTP_int(0), MTPInputChannel(),
			MTP_string(query),
			MTP_inputMessagesFilterMusic(),
			MTP_int(0), MTP_int(0), MTP_int(0),
			MTP_inputPeerEmpty(), MTP_int(0), MTP_int(60)
		)).done([=, &session](const MTPmessages_Messages &result) {
			if (!weak) return;
			const QVector<MTPMessage> *messages = nullptr;
			result.match([](const MTPDmessages_messagesNotModified &) {
			}, [&](const auto &data) {
				session.data().processUsers(data.vusers());
				session.data().processChats(data.vchats());
				messages = &data.vmessages().v;
			});
			weak->_tgTracks.clear();
			if (messages) {
				for (const auto &m : *messages) {
					const auto item = session.data().addNewMessage(m, MessageFlags(), NewMessageType::Existing);
					if (!item) continue;
					const auto doc = item->media() ? item->media()->document() : nullptr;
					if (!doc || !doc->isAudioFile()) continue;
					TelegramTrackRef ref;
					ref.doc = doc;
					ref.fullId = item->fullId();
					if (const auto s = doc->song()) {
						ref.title = s->title.trimmed();
						ref.artist = s->performer.trimmed();
					}
					if (ref.title.isEmpty()) ref.title = doc->filename().isEmpty() ? u"Audio Track"_q : doc->filename();
					if (ref.artist.isEmpty()) ref.artist = u"Telegram Audio"_q;
					ref.durationSec = int(doc->duration() / 1000);
					weak->_tgTracks.push_back(std::move(ref));
				}
			}
			// Populate vibe card artist subtitle from user's real Telegram library!
			if (query.isEmpty() && !weak->_tgTracks.empty() && !weak->_vibeCards.empty()) {
				QStringList arts;
				for (const auto &tg : weak->_tgTracks) {
					if (!tg.artist.isEmpty() && tg.artist != u"Telegram Audio"_q && !arts.contains(tg.artist)) {
						arts << tg.artist;
						if (arts.size() >= 4) break;
					}
				}
				if (!arts.isEmpty()) {
					weak->_vibeCards[0]->setSubtitle(arts.join(u", "_q) + u" и ещё…"_q);
				}
			}
			weak->updateSearchStatus();
			weak->refreshCombinedList();
			if (onDone) onDone(!weak->_tgTracks.empty());
		}).fail([=](const MTP::Error &) {
			if (weak) weak->updateSearchStatus();
			if (onDone) onDone(false);
		}).send();
	}

	void searchPublicCatalog(const QString &query, uint64_t gen = 0) {
		QUrl url(u"https://itunes.apple.com/search"_q);
		QUrlQuery q;
		q.addQueryItem(u"term"_q, query);
		q.addQueryItem(u"media"_q, u"music"_q);
		q.addQueryItem(u"entity"_q, u"song"_q);
		q.addQueryItem(u"limit"_q, u"25"_q);
		url.setQuery(q);
		QNetworkRequest req(url);
		req.setTransferTimeout(5000);
		auto *reply = _net->get(req);
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || (gen != 0 && weak->_activeSearchGen != gen) || reply->error() != QNetworkReply::NoError) return;
			const auto arr = QJsonDocument::fromJson(reply->readAll()).object()[u"results"_q].toArray();
			weak->_catalogTracks.clear();
			for (const auto &v : arr) {
				const auto o = v.toObject();
				CatalogTrackRef ct;
				ct.source = TrackSource::WebLink;
				ct.id = QString::number(o[u"trackId"_q].toVariant().toLongLong());
				ct.title = o[u"trackName"_q].toString().trimmed();
				ct.artist = o[u"artistName"_q].toString().trimmed();
				ct.artistId = QString::number(o[u"artistId"_q].toVariant().toLongLong());
				ct.album = o[u"collectionName"_q].toString().trimmed();
				QString art = o[u"artworkUrl100"_q].toString();
				if (!art.isEmpty()) art.replace(u"100x100"_q, u"400x400"_q);
				ct.coverUrl = art;
				ct.durationSec = int(o[u"trackTimeMillis"_q].toVariant().toLongLong() / 1000);
				ct.previewUrl = o[u"previewUrl"_q].toString();
				ct.externalUrl = o[u"trackViewUrl"_q].toString();
				if (!ct.title.isEmpty()) weak->_catalogTracks.push_back(std::move(ct));
			}
			weak->updateSearchStatus();
			weak->refreshCombinedList();
		});
	}

	void loadArtistByName(const QString &name) {
		if (name.isEmpty()) return;
		_currentArtistName = name;
		_artistNameLbl->setText(name);
		_artistStatsLbl->setText(u"Загрузка дискографии и треков…"_q);
		_artistSearchEdit->setText(name);
		switchTab(1);

		const auto weak = QPointer<MusicHubWidget>(this);
		// Primary: iTunes Song Search (HTTP 200 directly everywhere, high-res artwork + top tracks!)
		QUrl itUrl(u"https://itunes.apple.com/search"_q);
		QUrlQuery iq;
		iq.addQueryItem(u"term"_q, name);
		iq.addQueryItem(u"media"_q, u"music"_q);
		iq.addQueryItem(u"entity"_q, u"song"_q);
		iq.addQueryItem(u"limit"_q, u"25"_q);
		itUrl.setQuery(iq);
		QNetworkRequest iReq(itUrl);
		iReq.setTransferTimeout(5000);
		auto *topRep = _net->get(iReq);
		connect(topRep, &QNetworkReply::finished, this, [=] {
			topRep->deleteLater();
			if (!weak || topRep->error() != QNetworkReply::NoError) return;
			const auto arr = QJsonDocument::fromJson(topRep->readAll()).object()[u"results"_q].toArray();
			weak->_artistTopTracks.clear();
			weak->_artistTracksList->clear();
			QString avatarUrl;
			for (const auto &v : arr) {
				const auto o = v.toObject();
				CatalogTrackRef ct;
				ct.source = TrackSource::WebLink;
				ct.id = QString::number(o[u"trackId"_q].toVariant().toLongLong());
				ct.title = o[u"trackName"_q].toString().trimmed();
				ct.artist = o[u"artistName"_q].toString().trimmed();
				ct.artistId = QString::number(o[u"artistId"_q].toVariant().toLongLong());
				ct.album = o[u"collectionName"_q].toString().trimmed();
				QString art = o[u"artworkUrl100"_q].toString();
				if (!art.isEmpty()) art.replace(u"100x100"_q, u"400x400"_q);
				ct.coverUrl = art;
				if (avatarUrl.isEmpty() && !art.isEmpty()) avatarUrl = art;
				ct.durationSec = int(o[u"trackTimeMillis"_q].toVariant().toLongLong() / 1000);
				ct.previewUrl = o[u"previewUrl"_q].toString();
				ct.externalUrl = o[u"trackViewUrl"_q].toString();
				if (ct.title.isEmpty()) continue;

				auto *it = new QListWidgetItem(weak->_artistTracksList);
				it->setText(u"%1 — %2"_q.arg(ct.artist, ct.title));
				it->setData(RoleTitle, ct.title);
				it->setData(RoleArtist, ct.album.isEmpty() ? ct.artist : ct.album);
				it->setData(RoleBadge, u"#%1"_q.arg(weak->_artistTopTracks.size() + 1));
				it->setData(RoleBadgeColor, QColor(0x63, 0x66, 0xf1));
				it->setData(RoleDuration, FormatSec(ct.durationSec));
				it->setData(RoleCoverUrl, ct.coverUrl);
				weak->requestCoverArt(ct.coverUrl);
				weak->_artistTopTracks.push_back(std::move(ct));
			}
			weak->_artistStatsLbl->setText(u"%1 треков · iTunes + Telegram / OAuth"_q.arg(weak->_artistTopTracks.size()));
			if (!avatarUrl.isEmpty()) {
				QNetworkRequest imgReq((QUrl(avatarUrl)));
				imgReq.setTransferTimeout(4500);
				auto *imgRep = weak->_net->get(imgReq);
				connect(imgRep, &QNetworkReply::finished, weak, [=] {
					imgRep->deleteLater();
					if (!weak || imgRep->error() != QNetworkReply::NoError) return;
					QImage img;
					if (img.loadFromData(imgRep->readAll())) {
						weak->_artistAvatarLbl->setPixmap(MakeRoundedCoverPixmap(img, 76, 38));
					}
				});
			}
		});
	}

	static MusicTrack catalogToMusicTrack(const CatalogTrackRef &ct) {
		MusicTrack t;
		t.id = ct.id;
		t.providerTrackId = ct.id;
		t.title = ct.title;
		t.artist = ct.artist;
		t.artistId = ct.artistId;
		t.album = ct.album;
		t.durationSec = ct.durationSec;
		t.coverUrl = ct.coverUrl;
		t.externalUrl = ct.previewUrl.isEmpty() ? ct.externalUrl : ct.previewUrl;
		t.source = ct.source;
		return t;
	}

	void importPlaylistByUrl() {
		bool ok = false;
		const QString urlStr = QInputDialog::getText(
			this, u"Import Playlist URL"_q,
			u"Paste SoundCloud, Yandex Music, or public Deezer playlist URL:"_q,
			QLineEdit::Normal, QString(), &ok).trimmed();
		if (!ok || urlStr.isEmpty()) return;

		if (urlStr.contains(u"soundcloud.com"_q, Qt::CaseInsensitive)) {
			importSoundCloudPlaylistUrl(urlStr);
			return;
		}
		if (urlStr.contains(u"music.yandex."_q, Qt::CaseInsensitive)) {
			importYandexPlaylistUrl(urlStr);
			return;
		}
		if (urlStr.contains(u"deezer.com"_q, Qt::CaseInsensitive)) {
			importDeezerPlaylistUrl(urlStr);
			return;
		}
		ShowToast(u"Supported URLs: soundcloud.com, music.yandex.ru, deezer.com/playlist/…"_q);
	}

	void importSoundCloudPlaylistUrl(const QString &urlStr) {
		const auto weak = QPointer<MusicHubWidget>(this);
		ensureSoundCloudClientId([weak, urlStr](const QString &cid) {
			if (!weak) return;
			if (cid.isEmpty()) {
				ShowToast(u"Укажи SoundCloud client_id в Источниках."_q);
				weak->switchTab(5);
				return;
			}
			QUrl url(u"https://api-v2.soundcloud.com/resolve"_q);
			QUrlQuery q;
			q.addQueryItem(u"url"_q, urlStr);
			q.addQueryItem(u"client_id"_q, cid);
			url.setQuery(q);
			ShowToast(u"Загружаем плейлист SoundCloud…"_q);
			auto *reply = weak->_net->get(makeSoundCloudRequest(url));
			QObject::connect(reply, &QNetworkReply::finished, weak, [weak, reply, cid] {
				reply->deleteLater();
				if (!weak || reply->error() != QNetworkReply::NoError) {
					ShowToast(u"Не удалось загрузить плейлист SoundCloud."_q);
					return;
				}
				const auto root = QJsonDocument::fromJson(reply->readAll()).object();
				MusicPlaylist pl;
				pl.id = u"sc_%1"_q.arg(QString::number(root[u"id"_q].toVariant().toLongLong()));
				pl.name = root[u"title"_q].toString(u"SoundCloud Playlist"_q);
				pl.accentColor = SourceColor(TrackSource::SoundCloud);

				QStringList missingIds;
				for (const auto &v : root[u"tracks"_q].toArray()) {
					const auto o = v.toObject();
					if (o.contains(u"title"_q) && !o[u"title"_q].toString().isEmpty()) {
						pl.tracks.push_back(MusicHubWidget::catalogToMusicTrack(MusicHubWidget::parseSoundCloudTrackObj(o)));
					} else if (o.contains(u"id"_q) && missingIds.size() < 50) {
						missingIds << QString::number(o[u"id"_q].toVariant().toLongLong());
					}
				}

				auto finishSave = [weak](MusicPlaylist readyPl) {
					if (!weak) return;
					if (readyPl.tracks.empty()) {
						ShowToast(u"В плейлисте SoundCloud нет доступных треков."_q);
						return;
					}
					Current().playlists.push_back(std::move(readyPl));
					Save();
					weak->_selectedPlaylist = int(Current().playlists.size()) - 1;
					weak->refreshPlaylists();
					ShowToast(u"Импортировано %1 треков SoundCloud!"_q.arg(Current().playlists.back().tracks.size()));
				};

				if (missingIds.isEmpty()) {
					finishSave(std::move(pl));
					return;
				}
				QUrl hUrl(u"https://api-v2.soundcloud.com/tracks"_q);
				QUrlQuery hq;
				hq.addQueryItem(u"ids"_q, missingIds.join(u","_q));
				hq.addQueryItem(u"client_id"_q, cid);
				hUrl.setQuery(hq);
				auto *hRep = weak->_net->get(MusicHubWidget::makeSoundCloudRequest(hUrl));
				auto sharedPl = std::make_shared<MusicPlaylist>(std::move(pl));
				QObject::connect(hRep, &QNetworkReply::finished, weak, [weak, hRep, sharedPl, finishSave] {
					hRep->deleteLater();
					if (!weak) return;
					if (hRep->error() == QNetworkReply::NoError) {
						for (const auto &v : QJsonDocument::fromJson(hRep->readAll()).array()) {
							auto ct = MusicHubWidget::parseSoundCloudTrackObj(v.toObject());
							if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
								sharedPl->tracks.push_back(MusicHubWidget::catalogToMusicTrack(ct));
							}
						}
					}
					finishSave(std::move(*sharedPl));
				});
			});
		});
	}

	void importYandexPlaylistUrl(const QString &urlStr) {
		const QString tok = ServiceToken(u"yandex"_q);
		QUrl apiUrl;
		const auto mUser = QRegularExpression(u"users/([^/?#]+)/playlists/(\\d+)"_q).match(urlStr);
		const auto mUuid = QRegularExpression(u"playlists/([a-zA-Z0-9._-]+)"_q).match(urlStr);
		if (mUser.hasMatch()) {
			apiUrl = QUrl(u"https://api.music.yandex.net/users/%1/playlists/%2"_q
				.arg(mUser.captured(1), mUser.captured(2)));
		} else if (mUuid.hasMatch()) {
			apiUrl = QUrl(u"https://api.music.yandex.net/playlist/%1"_q.arg(mUuid.captured(1)));
		} else {
			ShowToast(u"Нераспознанная ссылка на плейлист Яндекс Музыки."_q);
			return;
		}
		ShowToast(u"Загружаем плейлист Яндекс Музыки…"_q);
		QNetworkRequest req = tok.isEmpty() ? QNetworkRequest(apiUrl) : makeYandexRequest(apiUrl, tok);
		if (tok.isEmpty()) {
			req.setRawHeader("User-Agent", "Yandex-Music-API");
			req.setRawHeader("Accept", "application/json");
			req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
		}
		req.setTransferTimeout(8000);
		auto *reply = _net->get(req);
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || reply->error() != QNetworkReply::NoError) {
				ShowToast(u"Could not fetch Yandex Music playlist."_q);
				return;
			}
			const auto res = QJsonDocument::fromJson(reply->readAll()).object()[u"result"_q].toObject();
			MusicPlaylist pl;
			pl.id = u"ym_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
			pl.name = res[u"title"_q].toString(u"Yandex Playlist"_q);
			pl.accentColor = SourceColor(TrackSource::YandexMusic);
			for (const auto &v : res[u"tracks"_q].toArray()) {
				const auto item = v.toObject();
				const auto trObj = item.contains(u"track"_q) ? item[u"track"_q].toObject() : item;
				auto ct = parseYandexTrackObj(trObj);
				if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
					pl.tracks.push_back(catalogToMusicTrack(ct));
				}
			}
			if (pl.tracks.empty()) {
				ShowToast(u"Yandex playlist has no tracks."_q);
				return;
			}
			Current().playlists.push_back(std::move(pl));
			Save();
			weak->_selectedPlaylist = int(Current().playlists.size()) - 1;
			weak->refreshPlaylists();
			ShowToast(u"Imported %1 Yandex tracks!"_q.arg(Current().playlists.back().tracks.size()));
		});
	}

	void syncYandexUserLikes() {
		const QString tok = ServiceToken(u"yandex"_q);
		if (tok.isEmpty()) {
			ShowToast(u"Set your Yandex OAuth token first."_q);
			return;
		}
		ShowToast(u"Syncing Yandex Likes…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);
		auto *stRep = _net->get(makeYandexRequest(QUrl(u"https://api.music.yandex.net/account/status"_q), tok));
		connect(stRep, &QNetworkReply::finished, this, [=] {
			stRep->deleteLater();
			if (!weak || stRep->error() != QNetworkReply::NoError) {
				ShowToast(u"Yandex auth failed — check OAuth token."_q);
				return;
			}
			const auto uid = QJsonDocument::fromJson(stRep->readAll())
				.object()[u"result"_q].toObject()[u"account"_q].toObject()[u"uid"_q].toVariant().toString();
			if (uid.isEmpty()) {
				ShowToast(u"Could not read Yandex account UID."_q);
				return;
			}
			auto *lkRep = weak->_net->get(makeYandexRequest(
				QUrl(u"https://api.music.yandex.net/users/%1/likes/tracks"_q.arg(uid)), tok));
			connect(lkRep, &QNetworkReply::finished, weak, [=] {
				lkRep->deleteLater();
				if (!weak || lkRep->error() != QNetworkReply::NoError) {
					ShowToast(u"Could not fetch Yandex Likes."_q);
					return;
				}
				const auto arr = QJsonDocument::fromJson(lkRep->readAll())
					.object()[u"result"_q].toObject()[u"library"_q].toObject()[u"tracks"_q].toArray();
				QStringList ids;
				for (const auto &v : arr) {
					const auto id = v.toObject()[u"id"_q].toVariant().toString();
					if (!id.isEmpty()) ids << id;
					if (ids.size() >= 100) break;
				}
				if (ids.isEmpty()) {
					ShowToast(u"No liked tracks found on Yandex Music."_q);
					return;
				}
				auto req = makeYandexRequest(QUrl(u"https://api.music.yandex.net/tracks"_q), tok);
				req.setHeader(QNetworkRequest::ContentTypeHeader, u"application/x-www-form-urlencoded"_q);
				const QByteArray body = ("track-ids=" + ids.join(u","_q)).toUtf8();
				auto *trRep = weak->_net->post(req, body);
				connect(trRep, &QNetworkReply::finished, weak, [=] {
					trRep->deleteLater();
					if (!weak || trRep->error() != QNetworkReply::NoError) {
						ShowToast(u"Failed to fetch track details for Yandex Likes."_q);
						return;
					}
					MusicPlaylist pl;
					pl.id = u"ym_likes"_q;
					pl.name = u"❤ Yandex Likes"_q;
					pl.accentColor = SourceColor(TrackSource::YandexMusic);
					for (const auto &v : QJsonDocument::fromJson(trRep->readAll()).object()[u"result"_q].toArray()) {
						auto ct = parseYandexTrackObj(v.toObject());
						if (!ct.id.isEmpty() && !ct.title.isEmpty()) {
							pl.tracks.push_back(catalogToMusicTrack(ct));
						}
					}
					if (pl.tracks.empty()) return;
					int targetIdx = -1;
					for (int i = 0; i < int(Current().playlists.size()); ++i) {
						if (Current().playlists[i].id == u"ym_likes"_q) {
							Current().playlists[i] = std::move(pl);
							targetIdx = i;
							break;
						}
					}
					if (targetIdx < 0) {
						Current().playlists.push_back(std::move(pl));
						targetIdx = int(Current().playlists.size()) - 1;
					}
					Save();
					weak->_selectedPlaylist = targetIdx;
					weak->refreshPlaylists();
					weak->switchTab(2);
					ShowToast(u"❤ Synced %1 Yandex Likes!"_q.arg(Current().playlists[targetIdx].tracks.size()));
				});
			});
		});
	}

	void importDeezerPlaylistUrl(const QString &urlStr) {
		const auto m = QRegularExpression(u"playlist/(\\d+)"_q).match(urlStr);
		if (!m.hasMatch()) {
			ShowToast(u"Paste a valid Deezer playlist URL containing /playlist/<id>"_q);
			return;
		}
		const QString pid = m.captured(1);
		auto *reply = _net->get(QNetworkRequest(QUrl(u"https://api.deezer.com/playlist/%1"_q.arg(pid))));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak || reply->error() != QNetworkReply::NoError) {
				ShowToast(u"Could not fetch public Deezer playlist."_q);
				return;
			}
			const auto root = QJsonDocument::fromJson(reply->readAll()).object();
			MusicPlaylist pl;
			pl.id = u"dz_%1"_q.arg(pid);
			pl.name = root[u"title"_q].toString(u"Deezer Playlist"_q);
			for (const auto &v : root[u"tracks"_q].toObject()[u"data"_q].toArray()) {
				const auto o = v.toObject();
				MusicTrack t;
				t.id = QString::number(o[u"id"_q].toVariant().toLongLong());
				t.providerTrackId = t.id;
				t.title = o[u"title"_q].toString();
				t.artist = o[u"artist"_q].toObject()[u"name"_q].toString();
				t.artistId = QString::number(o[u"artist"_q].toObject()[u"id"_q].toVariant().toLongLong());
				t.album = o[u"album"_q].toObject()[u"title"_q].toString();
				t.coverUrl = o[u"album"_q].toObject()[u"cover_medium"_q].toString();
				t.durationSec = o[u"duration"_q].toInt();
				t.externalUrl = o[u"preview"_q].toString();
				t.source = TrackSource::WebLink;
				pl.tracks.push_back(std::move(t));
			}
			if (pl.tracks.empty()) {
				ShowToast(u"Playlist has no public tracks."_q);
				return;
			}
			Current().playlists.push_back(std::move(pl));
			Save();
			weak->_selectedPlaylist = int(Current().playlists.size()) - 1;
			weak->refreshPlaylists();
			ShowToast(u"Imported %1 tracks!"_q.arg(Current().playlists.back().tracks.size()));
		});
	}

	void updateTopResultBanner() {
		if (!_topResultFrame) return;
		if (_searchType != u"all"_q || !_apiResult.ok || _apiResult.topResultKind.isEmpty()) {
			_topResultFrame->setVisible(false);
			return;
		}
		if (_apiResult.topResultKind == u"artist"_q && !_apiResult.topArtist.name.isEmpty()) {
			_topResultTitle->setText(u"⭐ Top Artist: "_q + _apiResult.topArtist.name);
			_topResultSub->setText(u"%1 fans · %2 albums"_q.arg(_apiResult.topArtist.fans).arg(_apiResult.topArtist.albums));
			_topResultActionBtn->setText(u"👤 Открыть"_q);
			_topResultFrame->setVisible(true);
		} else if (_apiResult.topResultKind == u"track"_q && !_apiResult.topTrack.title.isEmpty()) {
			_topResultTitle->setText(u"⭐ Top Track: %1 — %2"_q.arg(_apiResult.topTrack.artists.join(u", "_q), _apiResult.topTrack.title));
			_topResultSub->setText(u"%1 · %2 · [%3]"_q
				.arg(_apiResult.topTrack.album, FormatSec(_apiResult.topTrack.durationMs / 1000), _apiResult.topTrack.sourceBadges.join(u"/"_q)));
			_topResultActionBtn->setText(u"▶ Играть фулл"_q);
			_topResultFrame->setVisible(true);
		} else {
			_topResultFrame->setVisible(false);
		}
	}

	void activateTopResult() {
		if (!_apiResult.ok) return;
		if (_apiResult.topResultKind == u"artist"_q && !_apiResult.topArtist.name.isEmpty()) {
			loadArtistByName(_apiResult.topArtist.name);
		} else if (_apiResult.topResultKind == u"track"_q && !_apiResult.topTrack.title.isEmpty()) {
			resolveAndPlayCanonicalTrack(_apiResult.topTrack, false);
		}
	}

	void refreshCombinedList() {
		_trackList->setUpdatesEnabled(false);
		_trackList->clear();
		_rows.clear();
		updateTopResultBanner();
		const auto q = _searchEdit ? _searchEdit->text().trimmed().toLower() : QString();

		const QString playingTitle = (_mode == Mode::LocalEq && _localPlaying)
			? _currentLocalTrack.title.toLower()
			: (_tgPlaying && !_activeCanonical.title.isEmpty() ? _activeCanonical.title.toLower() : QString());

		auto addRichRow = [&](const QString &title,
				const QString &artist,
				const QString &badge,
				const QColor &badgeCol,
				const QString &dur,
				const QString &coverUrl = QString(),
				const QString &extra = QString(),
				bool forceOffline = false) {
			auto *it = new QListWidgetItem(_trackList);
			it->setText(u"[%1] %2 — %3"_q.arg(badge, artist, title));
			it->setData(RoleTitle, title);
			it->setData(RoleArtist, artist);
			it->setData(RoleBadge, badge);
			it->setData(RoleBadgeColor, badgeCol);
			it->setData(RoleDuration, dur);
			if (!coverUrl.isEmpty()) {
				it->setData(RoleCoverUrl, coverUrl);
				requestCoverArt(coverUrl);
			}
			if (!extra.isEmpty()) it->setData(RoleSubtitleExtra, extra);
			if (!playingTitle.isEmpty() && title.toLower() == playingTitle) {
				it->setData(RoleIsPlaying, true);
			}
			const auto *likedPtr = FindLikedTrack(artist, title);
			it->setData(RoleIsLiked, likedPtr != nullptr);
			const bool hasOff = forceOffline
				|| (likedPtr && !likedPtr->localPath.isEmpty() && QFileInfo::exists(likedPtr->localPath));
			it->setData(RoleOfflineCached, hasOff);
		};

		// Home Likes / Per-Platform Favorites Shelf Filter (when not searching)
		if (q.isEmpty() && !_activeHomeLikesFilter.isEmpty()) {
			if (_activeHomeLikesFilter == u"vk_lib"_q) {
				const auto &vkLib = Current().vkLibrary;
				for (int i = 0; i < int(vkLib.size()); ++i) {
					const auto &t = vkLib[i];
					_rows.push_back({ UnifiedRow::Kind::Vk, i });
					addRichRow(t.title, t.artist, u"VK"_q, SourceColor(TrackSource::VkMusic),
						t.durationSec > 0 ? FormatSec(t.durationSec) : QString(), t.coverUrl);
				}
			} else {
				const auto &likes = Current().likedTracks;
				for (int i = 0; i < int(likes.size()); ++i) {
					const auto &t = likes[i];
					if (_activeHomeLikesFilter != u"all"_q
						&& platformKeyForSource(t.source) != _activeHomeLikesFilter) {
						continue;
					}
					const bool hasFile = !t.localPath.isEmpty() && QFileInfo::exists(t.localPath);
					_rows.push_back({ UnifiedRow::Kind::Liked, i });
					addRichRow(t.title, t.artist, SourceBadge(t.source), SourceColor(t.source),
						t.durationSec > 0 ? FormatSec(t.durationSec) : QString(), t.coverUrl, t.album, hasFile);
				}
			}
			if (_statusLbl) {
				_statusLbl->setText(u"%1 треков"_q.arg(_rows.size()));
			}
			_trackList->setUpdatesEnabled(true);
			return;
		}

		if (_searchType == u"artists"_q) {
			const auto &list = !_apiResult.artists.empty() ? _apiResult.artists : _directArtists;
			for (int i = 0; i < int(list.size()); ++i) {
				const auto &a = list[i];
				_rows.push_back({ UnifiedRow::Kind::ApiArtist, i });
				addRichRow(a.name, u"%1 треков/фанатов · %2 альбомов"_q.arg(a.fans).arg(a.albums),
					u"ARTIST"_q, QColor(0x8b, 0x5c, 0xf6), QString(), a.coverUrl);
			}
			_trackList->setUpdatesEnabled(true);
			return;
		}
		if (_searchType == u"albums"_q) {
			const auto &list = !_apiResult.albums.empty() ? _apiResult.albums : _directAlbums;
			for (int i = 0; i < int(list.size()); ++i) {
				const auto &al = list[i];
				_rows.push_back({ UnifiedRow::Kind::ApiAlbum, i });
				addRichRow(al.title, al.artist, u"ALBUM"_q, QColor(0x06, 0xb6, 0xd4),
					u"%1 тр."_q.arg(al.trackCount), al.coverUrl);
			}
			_trackList->setUpdatesEnabled(true);
			return;
		}
		if (_searchType == u"playlists"_q) {
			for (int i = 0; i < int(_apiResult.playlists.size()); ++i) {
				const auto &pl = _apiResult.playlists[i];
				_rows.push_back({ UnifiedRow::Kind::ApiPlaylist, i });
				addRichRow(pl.title, pl.creator, u"PLAYLIST"_q, QColor(0x10, 0xb9, 0x81),
					u"%1 тр."_q.arg(pl.trackCount), pl.coverUrl);
			}
			_trackList->setUpdatesEnabled(true);
			return;
		}
		if (_searchType == u"lyrics"_q) {
			const auto &list = !_apiResult.merged.empty() ? _apiResult.merged : _directLyrics;
			for (int i = 0; i < int(list.size()); ++i) {
				const auto &t = list[i];
				_rows.push_back({ UnifiedRow::Kind::ApiTrack, i });
				const QString snip = t.lyricsSnippet.isEmpty() ? QString() : (u"“"_q + t.lyricsSnippet + u"”"_q);
				addRichRow(t.title, t.artists.join(u", "_q), u"LYRICS"_q, QColor(0xa8, 0x55, 0xf7),
					FormatSec(t.durationMs / 1000), t.coverUrl, snip);
			}
			_trackList->setUpdatesEnabled(true);
			return;
		}

		// "all" or "tracks": deduplicated multi-platform merge with multi-select platform filter!
		const QStringList &allowedPlats = q.isEmpty() ? QStringList{} : Current().searchPlatforms;
		QSet<QString> seen;
		auto markSeen = [&](const QString &artist, const QString &title) {
			const QString k = (artist + u"|"_q + title).toLower().simplified();
			if (seen.contains(k)) return true;
			seen.insert(k);
			return false;
		};

		if (isPlatformAllowed(allowedPlats, u"tg"_q)) {
			for (int i = 0; i < int(_tgTracks.size()); ++i) {
				const auto &t = _tgTracks[i];
				markSeen(t.artist, t.title);
				_rows.push_back({ UnifiedRow::Kind::Telegram, i });
				addRichRow(t.title, t.artist, u"TG"_q, QColor(0x2a, 0xab, 0xee), FormatSec(t.durationSec));
			}
		}
		if (isPlatformAllowed(allowedPlats, u"vk"_q)) {
			const auto &vkLib = Current().vkLibrary;
			for (const int vi : _vkMatchedIdx) {
				if (vi < 0 || vi >= int(vkLib.size())) continue;
				const auto &t = vkLib[vi];
				if (markSeen(t.artist, t.title)) continue;
				_rows.push_back({ UnifiedRow::Kind::Vk, vi });
				addRichRow(t.title, t.artist, u"VK"_q, SourceColor(TrackSource::VkMusic),
					t.durationSec > 0 ? FormatSec(t.durationSec) : QString(), t.coverUrl);
			}
		}
		for (int i = 0; i < int(_apiResult.merged.size()); ++i) {
			const auto &t = _apiResult.merged[i];
			if (!isPlatformAllowed(allowedPlats, canonicalProviderToPlatformKey(t.provider))) continue;
			if (markSeen(t.artists.join(u", "_q), t.title)) continue;
			_rows.push_back({ UnifiedRow::Kind::ApiTrack, i });
			const QString badges = t.sourceBadges.isEmpty() ? u"API"_q : t.sourceBadges.join(u"/"_q);
			addRichRow(t.title, t.artists.join(u", "_q), badges, QColor(0x63, 0x66, 0xf1),
				FormatSec(t.durationMs / 1000), t.coverUrl, t.album);
		}
		if (isPlatformAllowed(allowedPlats, u"sc"_q)) {
			for (int i = 0; i < int(_scTracks.size()); ++i) {
				const auto &c = _scTracks[i];
				if (markSeen(c.artist, c.title)) continue;
				_rows.push_back({ UnifiedRow::Kind::SoundCloud, i });
				addRichRow(c.title, c.artist, u"SC"_q, SourceColor(TrackSource::SoundCloud), FormatSec(c.durationSec), c.coverUrl);
			}
		}
		if (isPlatformAllowed(allowedPlats, u"ym"_q)) {
			const bool hasYmOAuth = !ServiceToken(u"yandex"_q).isEmpty();
			for (int i = 0; i < int(_ymTracks.size()); ++i) {
				const auto &c = _ymTracks[i];
				if (markSeen(c.artist, c.title)) continue;
				_rows.push_back({ UnifiedRow::Kind::Yandex, i });
				addRichRow(c.title, c.artist, hasYmOAuth ? u"YM FULL"_q : u"YM"_q, SourceColor(TrackSource::YandexMusic),
					FormatSec(c.durationSec), c.coverUrl, c.album);
			}
		}
		if (isPlatformAllowed(allowedPlats, u"itunes"_q)) {
			for (int i = 0; i < int(_catalogTracks.size()); ++i) {
				const auto &c = _catalogTracks[i];
				if (markSeen(c.artist, c.title)) continue;
				_rows.push_back({ UnifiedRow::Kind::Catalog, i });
				addRichRow(c.title, c.artist, u"ITUNES"_q, QColor(0xec, 0x48, 0x99),
					FormatSec(c.durationSec), c.coverUrl, c.album);
			}
		}
		if (isPlatformAllowed(allowedPlats, u"audius"_q)) {
			for (int i = 0; i < int(_audiusTracks.size()); ++i) {
				const auto &c = _audiusTracks[i];
				if (markSeen(c.artist, c.title)) continue;
				_rows.push_back({ UnifiedRow::Kind::Audius, i });
				addRichRow(c.title, c.artist, u"AUDIUS"_q, SourceColor(TrackSource::Audius), FormatSec(c.durationSec), c.coverUrl);
			}
		}
		if (isPlatformAllowed(allowedPlats, u"local"_q)) {
			const auto &lib = Current().library;
			for (int i = 0; i < int(lib.size()); ++i) {
				const auto &t = lib[i];
				if (!q.isEmpty() && !t.title.toLower().contains(q) && !t.artist.toLower().contains(q)) continue;
				_rows.push_back({ UnifiedRow::Kind::Local, i });
				addRichRow(t.title, t.artist, SourceBadge(t.source), SourceColor(t.source), FormatSec(t.durationSec), t.coverUrl, QString(), true);
			}
		}
		_trackList->setUpdatesEnabled(true);
	}

	void syncFromTelegramPlayer() {
		const auto mp = ::Media::Player::instance();
		const auto current = mp->current(AudioMsgId::Type::Song);
		const auto doc = current.audio();
		const auto state = mp->getState(AudioMsgId::Type::Song);
		if (!doc || ::Media::Player::IsStoppedOrStopping(state.state)) {
			if (_mode == Mode::TelegramLive) {
				_tgPlaying = false;
				setQualityBadge(QString());
				updateDockNowPlaying(QString(), QString(), false);
			}
			return;
		}
		const bool tgActivelyPlaying = ::Media::Player::ShowPauseIcon(state.state);
		if (_mode == Mode::LocalEq && !tgActivelyPlaying) {
			// A non-Telegram track (Wave / SoundCloud / Yandex / Audius / Local / Preview)
			// is active; ignore paused Telegram player updates so it never hijacks _mode or _seekBar!
			_tgPlaying = false;
			return;
		}
		_mode = Mode::TelegramLive;
		_localAudio.reset();
		_localPlaying = false;
		publishExternalPlayback(true);

		QString title, artist;
		if (const auto s = doc->song()) {
			title = s->title.trimmed();
			artist = s->performer.trimmed();
		}
		if (title.isEmpty()) title = doc->filename().isEmpty() ? u"Telegram Song"_q : doc->filename();
		if (artist.isEmpty()) artist = u"Telegram Player"_q;

		_tgPlaying = tgActivelyPlaying;
		if (_dockLoading && doc != _loadingPrevTgDoc) {
			clearDockLoading(false);
		}
		if (_hero) _hero->setTrackMeta(title, artist, u"TG LIVE · EQ"_q, QColor(0x2a, 0xab, 0xee));
		const auto mime = doc->mimeString().toLower();
		const auto fn = doc->filename().toLower();
		QString qBadge = u"TG"_q;
		if (mime.contains(u"flac"_q) || fn.endsWith(u".flac"_q)) qBadge = u"FLAC"_q;
		else if (mime.contains(u"opus"_q) || fn.endsWith(u".opus"_q)) qBadge = u"OPUS"_q;
		else if (mime.contains(u"mp4"_q) || mime.contains(u"aac"_q) || fn.endsWith(u".m4a"_q)) qBadge = u"AAC"_q;
		else if (mime.contains(u"mpeg"_q) || fn.endsWith(u".mp3"_q)) qBadge = u"MP3"_q;
		const QString fullBadge = Current().eq.enabled ? (qBadge + u" · EQ"_q) : (qBadge + u" · TG"_q);
		if (!_dockLoading) {
			setQualityBadge(fullBadge);
			updateDockNowPlaying(title, artist, _tgPlaying);
		} else {
			_lastShownTitle = title;
			_lastShownArtist = artist;
			_lastShownPlaying = _tgPlaying;
			_lastShownQuality = fullBadge;
		}
		autoLookupCoverForPlayingTrack(artist, title);

		const int freq = std::max(1, state.frequency);
		const int posSec = int(state.position / freq);
		const int lenSec = state.length > 0 ? int(state.length / freq) : int(doc->duration() / 1000);
		_posLbl->setText(FormatSec(posSec));
		_durLbl->setText(FormatSec(lenSec));
		if (lenSec > 0) {
			_seekBar->setProgress(double(posSec) / double(lenSec));
		}
	}

	// ============================================================================
	// PlaybackResolver: STRICTLY resolves FULL audio tracks only!
	// NEVER auto-plays 30s previews! Only surfaces an explicit "Превью 30с" button if not found.
	// Cascade: Local SQLite Cache -> Local Library -> Telegram MTProto (+SearchRanker) -> User OAuth Full -> NotFound
	// ============================================================================
	void reportFullTrackNotFound(const CanonicalTrackMeta &meta) {
		clearDockLoading(true);
		_lastUnresolvedPreviewTrack = meta;
		if (_statusLbl) _statusLbl->setText(u"⚠ Полная версия не найдена"_q);
		if (_explicitPreviewBtn) {
			_explicitPreviewBtn->setVisible(!meta.previewUrl.isEmpty());
		}
		ShowToast(meta.previewUrl.isEmpty()
			? u"Полная версия не найдена в Telegram / библиотеке."_q
			: u"Полная версия не найдена (нажми «▶ Превью 30с» если нужен отрывок)."_q);
	}

	void playExplicitPreviewOnly() {
		if (_lastUnresolvedPreviewTrack.previewUrl.isEmpty()) return;
		CatalogTrackRef ct;
		ct.id = _lastUnresolvedPreviewTrack.externalId;
		ct.title = _lastUnresolvedPreviewTrack.title;
		ct.artist = _lastUnresolvedPreviewTrack.artists.join(u", "_q);
		ct.coverUrl = _lastUnresolvedPreviewTrack.coverUrl;
		ct.previewUrl = _lastUnresolvedPreviewTrack.previewUrl;
		playPublicPreviewUrl(ct);
	}

	void resolveAndCacheViaYtDlp(
			const CanonicalTrackMeta &meta,
			uint64 sGen,
			bool preloadOnly,
			Fn<void(const QString &)> onReady,
			Fn<void()> onFail,
			int attempt = 0) {
		if (!preloadOnly) {
			setDockLoading(u"yt-dlp · "_q + meta.title, u"YT"_q);
		}
		const auto weak = QPointer<MusicHubWidget>(this);
		ResolveYtDlpTrackAsync(
			this,
			_ytDlpPath,
			_proxyMgr,
			meta,
			[weak, preloadOnly, sGen](const QString &st) {
				if (!preloadOnly && weak && (sGen == 0 || weak->_streamGen == sGen) && weak->_statusLbl) {
					weak->_statusLbl->setText(st);
				}
			},
			[weak, preloadOnly, sGen, onReady](const QString &path) {
				if (!weak || (!preloadOnly && sGen != 0 && weak->_streamGen != sGen)) return;
				if (onReady) onReady(path);
			},
			[weak, preloadOnly, sGen, onFail]() {
				if (!weak || (!preloadOnly && sGen != 0 && weak->_streamGen != sGen)) return;
				if (onFail) onFail();
			},
			preloadOnly ? &_preloadProc : &_ytDlpProc,
			attempt);
	}

	void resolveAndPlayCanonicalTrack(const CanonicalTrackMeta &meta, bool preloadOnly = false) {
		if (!preloadOnly) {
			++_streamGen;
			_preloadedNextKey.clear();
			_activeCanonical = meta;
			if (_ytDlpProc) {
				_ytDlpProc->kill();
				_ytDlpProc->deleteLater();
				_ytDlpProc = nullptr;
			}
			if (_explicitPreviewBtn) _explicitPreviewBtn->setVisible(false);
			const QString sub = meta.artists.isEmpty()
				? meta.title
				: (meta.artists.first() + u" — "_q + meta.title);
			setDockLoading(sub, u"ПОИСК"_q);
			if (!meta.coverUrl.isEmpty()) fetchHeroCover(meta.coverUrl);
		}
		const uint64 sGen = preloadOnly ? 0 : _streamGen;
		const QString cacheKey = CanonicalCacheKey(meta);

		// 0. Check Offline Likes Cache FIRST (zero-network instant playback!)
		if (const auto *liked = FindLikedTrack(meta.artists.join(u", "_q), meta.title)) {
			if (!liked->localPath.isEmpty() && QFileInfo::exists(liked->localPath)) {
				if (preloadOnly) return;
				::Media::Player::instance()->pause(AudioMsgId::Type::Song);
				startLocalTrack(*liked, 0.0);
				return;
			}
		}

		// 1. Check local SQLite binding cache (CanonicalTrack -> PlayableSource)
		if (const auto binding = LocalMusicStateDb::Instance().getBinding(cacheKey)) {
			if ((binding->sourceType == u"local"_q || binding->sourceType == u"oauth_cache"_q)
				&& !binding->localPath.isEmpty() && QFileInfo::exists(binding->localPath)) {
				if (preloadOnly) return;
				::Media::Player::instance()->pause(AudioMsgId::Type::Song);
				MusicTrack mt;
				mt.title = meta.title;
				mt.artist = meta.artists.join(u", "_q);
				mt.album = meta.album;
				mt.coverUrl = meta.coverUrl;
				mt.durationSec = meta.durationMs / 1000;
				mt.localPath = binding->localPath;
				mt.source = (binding->sourceType == u"local"_q) ? TrackSource::LocalFile : TrackSource::SoundCloud;
				startLocalTrack(mt, 0.0);
				return;
			}
		}

		// 2. Check local library using SelectBestFullCandidate (duration ±4s & normalized title/artist)
		{
			std::vector<PlayableCandidate> localCands;
			const auto &lib = Current().library;
			for (int i = 0; i < int(lib.size()); ++i) {
				if (lib[i].localPath.isEmpty() || !QFileInfo::exists(lib[i].localPath)) continue;
				PlayableCandidate c;
				c.kind = PlayableCandidate::Kind::LocalFile;
				c.id = lib[i].localPath;
				c.title = lib[i].title;
				c.artist = lib[i].artist;
				c.durationMs = lib[i].durationSec * 1000;
				c.isLossless = lib[i].localPath.endsWith(u".flac"_q, Qt::CaseInsensitive);
				c.payloadIndex = i;
				localCands.push_back(std::move(c));
			}
			const auto localRes = SelectBestFullCandidate(meta, localCands);
			if (localRes.status == ResolveResult::Status::Found && localRes.bestPayloadIndex >= 0) {
				const auto &t = lib[localRes.bestPayloadIndex];
				LocalMusicStateDb::Instance().putBinding({ cacheKey, u"local"_q, t.localPath, 0, 0, t.durationSec * 1000 });
				if (preloadOnly) return;
				::Media::Player::instance()->pause(AudioMsgId::Type::Song);
				startLocalTrack(t, 0.0);
				return;
			}
		}

		// 3. Query Telegram MTProto (Saved Messages, chats, subscribed channels) + filter via SelectBestFullCandidate!
		const auto weak = QPointer<MusicHubWidget>(this);
		const QString q = (meta.artists.isEmpty() ? QString() : (meta.artists.first() + u" "_q)) + meta.title;
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (!preloadOnly && _statusLbl) _statusLbl->setText(u"Ищем полный трек в Telegram…"_q);

		auto fallbackToOAuthOrNotFound = [weak, meta, cacheKey, sGen, preloadOnly]() {
			if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
			const QString qStr = (meta.artists.isEmpty() ? QString() : (meta.artists.first() + u" "_q)) + meta.title;
			const QString ymTok = ServiceToken(u"yandex"_q);
			const QString scCid = ServiceToken(u"soundcloud"_q);

			auto tryYtDlpOrNotFound = [weak, meta, sGen, preloadOnly]() {
				if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
				if (Current().ytDlpEnabled && !weak->_ytDlpPath.isEmpty()) {
					weak->resolveAndCacheViaYtDlp(meta, sGen, preloadOnly, [=](const QString &cachedPath) {
						if (preloadOnly || !weak || weak->_streamGen != sGen) return;
						::Media::Player::instance()->pause(AudioMsgId::Type::Song);
						MusicTrack mt;
						mt.title = meta.title;
						mt.artist = meta.artists.join(u", "_q);
						mt.album = meta.album;
						mt.coverUrl = meta.coverUrl;
						mt.durationSec = meta.durationMs / 1000;
						mt.localPath = cachedPath;
						mt.source = TrackSource::YouTube;
						weak->updateSearchStatus();
						weak->startLocalTrack(mt, 0.0);
					}, [weak, meta, sGen, preloadOnly]() {
						if (!preloadOnly && weak && weak->_streamGen == sGen) {
							weak->reportFullTrackNotFound(meta);
						}
					});
					return;
				}
				if (!preloadOnly) weak->reportFullTrackNotFound(meta);
			};

			auto trySC = [weak, meta, cacheKey, qStr, scCid, sGen, preloadOnly, tryYtDlpOrNotFound]() {
				if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
				if (scCid.isEmpty() || qStr.trimmed().isEmpty()) {
					tryYtDlpOrNotFound();
					return;
				}
				auto runScSearch = std::make_shared<std::function<void(bool)>>();
				*runScSearch = [weak, meta, cacheKey, qStr, scCid, sGen, preloadOnly, tryYtDlpOrNotFound, runScSearch](bool useProxy) {
					if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
					QUrl url(u"https://api-v2.soundcloud.com/search/tracks"_q);
					QUrlQuery uq;
					uq.addQueryItem(u"q"_q, qStr);
					uq.addQueryItem(u"limit"_q, u"15"_q);
					uq.addQueryItem(u"access"_q, u"playable"_q);
					uq.addQueryItem(u"client_id"_q, scCid);
					url.setQuery(uq);
					const bool forceProxy = useProxy || (weak->_proxyMgr && weak->_proxyMgr->mode() == u"always"_q && weak->_proxyMgr->hasWorkingProxy());
					if (forceProxy && weak->_proxyMgr) weak->_proxyMgr->applyTo(weak->_proxyNet);
					auto *rep = (forceProxy ? weak->_proxyNet : weak->_net)->get(makeSoundCloudRequest(url));
					connect(rep, &QNetworkReply::finished, weak, [=] {
						rep->deleteLater();
						if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
						if (rep->error() == QNetworkReply::NoError) {
							const auto arr = QJsonDocument::fromJson(rep->readAll()).object()[u"collection"_q].toArray();
							std::vector<CatalogTrackRef> scRefs;
							std::vector<PlayableCandidate> scCands;
							for (const auto &v : arr) {
								const auto o = v.toObject();
								if (!hasOpenFullSoundCloudStream(o)) continue;
								auto ct = parseSoundCloudTrackObj(o);
								if (ct.id.isEmpty()) continue;
								PlayableCandidate pc;
								pc.kind = PlayableCandidate::Kind::OAuthFullStream;
								pc.title = ct.title;
								pc.artist = ct.artist;
								pc.durationMs = ct.durationSec * 1000;
								pc.bitrateKbps = 160;
								pc.payloadIndex = int(scRefs.size());
								scRefs.push_back(std::move(ct));
								scCands.push_back(std::move(pc));
							}
							if (scCands.empty() && !arr.isEmpty() && !forceProxy && weak->_proxyMgr && weak->_proxyMgr->mode() != u"off"_q) {
								weak->_proxyMgr->ensureReady([weak, sGen, preloadOnly, runScSearch, tryYtDlpOrNotFound](bool ok) {
									if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
									if (ok) (*runScSearch)(true);
									else tryYtDlpOrNotFound();
								});
								return;
							}
							const auto r = SelectBestFullCandidate(meta, scCands);
							if (r.status == ResolveResult::Status::Found && r.bestPayloadIndex >= 0) {
								auto chosen = scRefs[r.bestPayloadIndex];
								if (chosen.coverUrl.isEmpty()) chosen.coverUrl = meta.coverUrl;
								weak->resolveAndCacheSoundCloud(chosen, sGen, [=](const QString &cachedPath) {
									LocalMusicStateDb::Instance().putBinding({ cacheKey, u"oauth_cache"_q, cachedPath, 0, 0, chosen.durationSec * 1000 });
									if (preloadOnly || !weak || weak->_streamGen != sGen) return;
									::Media::Player::instance()->pause(AudioMsgId::Type::Song);
									MusicTrack mt = catalogToMusicTrack(chosen);
									mt.source = TrackSource::SoundCloud;
									mt.localPath = cachedPath;
									weak->updateSearchStatus();
									weak->startLocalTrack(mt, 0.0);
								}, tryYtDlpOrNotFound, forceProxy);
								return;
							}
						}
						tryYtDlpOrNotFound();
					});
				};
				(*runScSearch)(false);
			};

			if (!ymTok.isEmpty() && !qStr.trimmed().isEmpty()) {
				QUrl url(u"https://api.music.yandex.net/search"_q);
				QUrlQuery uq;
				uq.addQueryItem(u"text"_q, qStr);
				uq.addQueryItem(u"type"_q, u"track"_q);
				uq.addQueryItem(u"page"_q, u"0"_q);
				url.setQuery(uq);
				auto *rep = weak->_net->get(makeYandexRequest(url, ymTok));
				connect(rep, &QNetworkReply::finished, weak, [=] {
					rep->deleteLater();
					if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
					if (rep->error() == QNetworkReply::NoError) {
						const auto arr = QJsonDocument::fromJson(rep->readAll())
							.object()[u"result"_q].toObject()[u"tracks"_q].toObject()[u"results"_q].toArray();
						std::vector<CatalogTrackRef> ymRefs;
						std::vector<PlayableCandidate> ymCands;
						for (const auto &v : arr) {
							auto ct = parseYandexTrackObj(v.toObject());
							if (ct.id.isEmpty()) continue;
							PlayableCandidate pc;
							pc.kind = PlayableCandidate::Kind::OAuthFullStream;
							pc.title = ct.title;
							pc.artist = ct.artist;
							pc.durationMs = ct.durationSec * 1000;
							pc.bitrateKbps = 320;
							pc.payloadIndex = int(ymRefs.size());
							ymRefs.push_back(std::move(ct));
							ymCands.push_back(std::move(pc));
						}
						const auto r = SelectBestFullCandidate(meta, ymCands);
						if (r.status == ResolveResult::Status::Found && r.bestPayloadIndex >= 0) {
							auto chosen = ymRefs[r.bestPayloadIndex];
							if (chosen.coverUrl.isEmpty()) chosen.coverUrl = meta.coverUrl;
							weak->resolveAndCacheYandex(chosen, sGen, [=](const QString &cachedPath) {
								LocalMusicStateDb::Instance().putBinding({ cacheKey, u"oauth_cache"_q, cachedPath, 0, 0, chosen.durationSec * 1000 });
								if (preloadOnly || !weak || weak->_streamGen != sGen) return;
								::Media::Player::instance()->pause(AudioMsgId::Type::Song);
								MusicTrack mt = catalogToMusicTrack(chosen);
								mt.source = TrackSource::YandexMusic;
								mt.localPath = cachedPath;
								weak->updateSearchStatus();
								weak->startLocalTrack(mt, 0.0);
							});
							return;
						}
					}
					trySC();
				});
				return;
			}
			trySC();
		};

		if (controller) {
			auto &session = controller->session();
			session.api().request(MTPmessages_SearchGlobal(
				MTP_flags(MTPmessages_SearchGlobal::Flag(0)),
				MTP_int(0), MTPInputChannel(),
				MTP_string(q.trimmed()),
				MTP_inputMessagesFilterMusic(),
				MTP_int(0), MTP_int(0), MTP_int(0),
				MTP_inputPeerEmpty(), MTP_int(0), MTP_int(25)
			)).done([=, &session](const MTPmessages_Messages &result) {
				if (!weak || (!preloadOnly && weak->_streamGen != sGen)) return;
				const QVector<MTPMessage> *messages = nullptr;
				result.match([](const MTPDmessages_messagesNotModified &) {}, [&](const auto &data) {
					session.data().processUsers(data.vusers());
					session.data().processChats(data.vchats());
					messages = &data.vmessages().v;
				});
				std::vector<TelegramTrackRef> tgRefs;
				std::vector<PlayableCandidate> tgCands;
				if (messages) {
					for (const auto &m : *messages) {
						const auto item = session.data().addNewMessage(m, MessageFlags(), NewMessageType::Existing);
						const auto doc = (item && item->media()) ? item->media()->document() : nullptr;
						if (!doc || !doc->isAudioFile()) continue;
						TelegramTrackRef ref;
						ref.doc = doc;
						ref.fullId = item->fullId();
						if (const auto s = doc->song()) {
							ref.title = s->title.trimmed();
							ref.artist = s->performer.trimmed();
						}
						if (ref.title.isEmpty()) ref.title = doc->filename();
						ref.durationSec = int(doc->duration() / 1000);

						PlayableCandidate pc;
						pc.kind = PlayableCandidate::Kind::TelegramDoc;
						pc.title = ref.title;
						pc.artist = ref.artist;
						pc.durationMs = int(doc->duration());
						pc.isVoice = doc->isVoiceMessage();
						const auto mime = doc->mimeString().toLower();
						pc.isLossless = mime.contains(u"flac"_q) || doc->filename().toLower().endsWith(u".flac"_q);
						if (doc->size > 0 && pc.durationMs > 1000) {
							pc.bitrateKbps = int((doc->size * 8) / pc.durationMs);
						}
						pc.payloadIndex = int(tgRefs.size());
						tgRefs.push_back(std::move(ref));
						tgCands.push_back(std::move(pc));
					}
				}
				const auto r = SelectBestFullCandidate(meta, tgCands);
				if (r.status == ResolveResult::Status::Found && r.bestPayloadIndex >= 0) {
					const auto &chosen = tgRefs[r.bestPayloadIndex];
					LocalMusicStateDb::Instance().putBinding({
						cacheKey, u"telegram"_q, chosen.doc->location().name(),
						uint64_t(chosen.fullId.peer.value), int64_t(chosen.fullId.msg.bare), chosen.durationSec * 1000
					});
					if (preloadOnly) return;
					weak->_localAudio.reset();
					weak->_localPlaying = false;
					weak->_mode = Mode::TelegramLive;
					::Media::Player::instance()->play(AudioMsgId(chosen.doc, chosen.fullId));
					weak->syncFromTelegramPlayer();
					weak->updateSearchStatus();
					return;
				}
				fallbackToOAuthOrNotFound();
			}).fail([=](const MTP::Error &) {
				fallbackToOAuthOrNotFound();
			}).send();
			return;
		}
		fallbackToOAuthOrNotFound();
	}

	void playCatalogTrackSmart(const CatalogTrackRef &ct) {
		CanonicalTrackMeta meta;
		meta.provider = ct.source == TrackSource::SoundCloud ? u"soundcloud"_q : u"deezer"_q;
		meta.externalId = ct.id;
		meta.title = ct.title;
		if (!ct.artist.isEmpty()) meta.artists << ct.artist;
		meta.album = ct.album;
		meta.durationMs = ct.durationSec * 1000;
		meta.coverUrl = ct.coverUrl;
		meta.previewUrl = ct.previewUrl;
		resolveAndPlayCanonicalTrack(meta, false);
	}

	void playPublicPreviewUrl(const CatalogTrackRef &ct) {
		if (ct.previewUrl.isEmpty()) {
			ShowToast(u"Not in your Telegram chats yet & no preview URL."_q);
			return;
		}
		_statusLbl->setText(u"Loading preview…"_q);
		setDockLoading(u"Превью · "_q + ct.title, u"30s"_q);
		auto *reply = _net->get(QNetworkRequest(QUrl(ct.previewUrl)));
		const auto weak = QPointer<MusicHubWidget>(this);
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			if (!weak) return;
			if (reply->error() != QNetworkReply::NoError) {
				weak->clearDockLoading(true);
				return;
			}
			const auto tmp = QDir::temp().filePath(u"xogram-preview-%1.mp3"_q.arg(ct.id.isEmpty() ? u"0"_q : ct.id));
			QFile f(tmp);
			if (f.open(QIODevice::WriteOnly)) {
				f.write(reply->readAll());
				f.close();
				::Media::Player::instance()->pause(AudioMsgId::Type::Song);
				MusicTrack mt;
				mt.title = ct.title;
				mt.artist = ct.artist;
				mt.localPath = tmp;
				mt.source = TrackSource::WebLink;
				weak->_statusLbl->setText(u"30s Official Preview"_q);
				weak->startLocalTrack(mt, 0.0);
			}
		});
	}

	void fetchHeroCover(const QString &url) {
		if (url.isEmpty()) return;
		const auto candidates = BuildHdCoverCandidateUrls(url, /*maxHd=*/false);
		auto *mgr = coverNetForUrl(candidates.isEmpty() ? url : candidates.first());
		const auto weak = QPointer<MusicHubWidget>(this);
		FetchBestCoverChain(mgr, candidates, [weak, url](QByteArray, QImage img, QString) {
			if (!weak || img.isNull()) return;
			weak->_hero->setCover(img);
			weak->setDockCover(img);
			weak->storeCoverPixmap(url, img, true);
			if (weak->_trackList) weak->_trackList->viewport()->update();
			if (weak->_artistTracksList) weak->_artistTracksList->viewport()->update();
			if (weak->_plTracksList) weak->_plTracksList->viewport()->update();
		});
	}

	// ============================================================================
	// SoundCloud, Yandex Music & Audius Full Streaming + 6-Lane Parallel HLS Cache (0% DRM bypass!)
	// ============================================================================
	void downloadHlsToFile(
			const QUrl &m3u8Url,
			const QString &destPath,
			uint64 sGen,
			Fn<void(const QString &)> onReady,
			Fn<void(const QString &)> onFail,
			bool useProxyForPlaylist = false) {
		const auto weak = QPointer<MusicHubWidget>(this);
		const bool proxyPl = useProxyForPlaylist && _proxyMgr && _proxyMgr->hasWorkingProxy();
		if (proxyPl) _proxyMgr->applyTo(_proxyNet);
		auto *mRep = (proxyPl ? _proxyNet : _net)->get(makeMediaDownloadRequest(m3u8Url));
		connect(mRep, &QNetworkReply::finished, this, [=] {
			mRep->deleteLater();
			if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
			if (mRep->error() != QNetworkReply::NoError) {
				if (!proxyPl && weak->_proxyMgr && weak->_proxyMgr->hasWorkingProxy()) {
					weak->downloadHlsToFile(m3u8Url, destPath, sGen, onReady, onFail, true);
					return;
				}
				const int code = mRep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				if (onFail) onFail(u"Failed to load HLS playlist (HTTP %1)."_q.arg(code));
				return;
			}
			const auto text = QString::fromUtf8(mRep->readAll());
			QVector<QUrl> segUrls;
			// CRITICAL for SoundCloud AAC/fMP4 HLS: parse #EXT-X-MAP:URI="..." init segment first!
			static const QRegularExpression kMapRe(u"#EXT-X-MAP:.*URI=\"([^\"]+)\""_q);
			for (const auto &rawLine : text.split('\n')) {
				const auto line = rawLine.trimmed();
				if (line.isEmpty()) continue;
				if (line.startsWith(u"#EXT-X-MAP:"_q)) {
					const auto mm = kMapRe.match(line);
					if (mm.hasMatch()) {
						segUrls.push_back(m3u8Url.resolved(QUrl(mm.captured(1))));
					}
					continue;
				}
				if (line.startsWith('#')) continue;
				segUrls.push_back(m3u8Url.resolved(QUrl(line)));
			}
			if (segUrls.isEmpty()) {
				if (onFail) onFail(u"HLS playlist has no audio segments."_q);
				return;
			}

			// 6-lane parallel segment downloader: cuts 30-segment SoundCloud buffering from ~5-8s to ~0.6-1.0s!
			constexpr int kParallelHlsLanes = 6;
			struct ParallelHlsState {
				QVector<QUrl> urls;
				std::vector<QByteArray> chunks;
				std::vector<int> retries;
				QList<QPointer<QNetworkReply>> activeReplies;
				int nextIdx = 0;
				int inFlight = 0;
				int doneCount = 0;
				bool finished = false;
				QString partPath;
				QString destPath;
				Fn<void(const QString &)> onReady;
				Fn<void(const QString &)> onFail;
				std::function<void()> pump;
				std::function<void(int, bool)> launchOne;

				void cancelAll() {
					finished = true;
					for (auto &r : activeReplies) {
						if (r) r->abort();
					}
					activeReplies.clear();
					onReady = nullptr;
					onFail = nullptr;
				}
			};
			auto st = std::make_shared<ParallelHlsState>();
			st->urls = std::move(segUrls);
			st->chunks.resize(st->urls.size());
			st->retries.assign(st->urls.size(), 0);
			st->destPath = destPath;
			st->partPath = destPath + u".part"_q;
			st->onReady = onReady;
			st->onFail = onFail;
			QDir().mkpath(QFileInfo(destPath).absolutePath());

			st->launchOne = [weak, st, sGen](int segIdx, bool viaProxy) {
				if (st->finished || !weak || (sGen != 0 && weak->_streamGen != sGen)) {
					st->cancelAll();
					return;
				}
				const bool usePx = viaProxy && weak->_proxyMgr && weak->_proxyMgr->hasWorkingProxy();
				if (usePx) weak->_proxyMgr->applyTo(weak->_proxyNet);
				auto *segRep = (usePx ? weak->_proxyNet : weak->_net)->get(makeMediaDownloadRequest(st->urls[segIdx]));
				st->activeReplies.push_back(segRep);
				++st->inFlight;
				connect(segRep, &QNetworkReply::finished, weak, [weak, st, segRep, sGen, segIdx, usePx] {
					segRep->deleteLater();
					st->activeReplies.removeOne(segRep);
					--st->inFlight;
					if (st->finished) return;
					if (!weak || (sGen != 0 && weak->_streamGen != sGen)) {
						st->cancelAll();
						auto keep1 = std::move(st->pump);
						auto keep2 = std::move(st->launchOne);
						return;
					}
					if (segRep->error() != QNetworkReply::NoError) {
						if (st->retries[segIdx] < 2) {
							++st->retries[segIdx];
							const bool nextProxy = !usePx && weak->_proxyMgr && weak->_proxyMgr->hasWorkingProxy();
							if (st->launchOne) st->launchOne(segIdx, nextProxy);
							return;
						}
						auto failCb = std::move(st->onFail);
						st->cancelAll();
						auto keep1 = std::move(st->pump);
						auto keep2 = std::move(st->launchOne);
						if (failCb) failCb(u"HLS segment download interrupted."_q);
						return;
					}
					st->chunks[segIdx] = segRep->readAll();
					++st->doneCount;
					if (weak->_statusLbl && (st->doneCount == st->urls.size() || (st->doneCount % 4 == 0))) {
						weak->_statusLbl->setText(u"⚡ Загрузка SC %1/%2…"_q.arg(st->doneCount).arg(st->urls.size()));
					}
					if (sGen != 0 && weak->_dockLoading && (st->doneCount == st->urls.size() || (st->doneCount % 3 == 0))) {
						weak->setQualityBadge(u"SC %1/%2"_q.arg(st->doneCount).arg(st->urls.size()));
					}
					if (st->doneCount >= st->urls.size()) {
						st->finished = true;
						QFile outFile(st->partPath);
						bool okWrite = outFile.open(QIODevice::WriteOnly | QIODevice::Truncate);
						if (okWrite) {
							for (const auto &ch : st->chunks) {
								if (!ch.isEmpty() && outFile.write(ch) != ch.size()) {
									okWrite = false;
									break;
								}
							}
							outFile.flush();
							outFile.close();
						}
						bool renamed = false;
						if (okWrite) {
							QFile::remove(st->destPath);
							renamed = QFile::rename(st->partPath, st->destPath);
						} else {
							QFile::remove(st->partPath);
						}
						const QString finalPath = st->destPath;
						auto readyCb = std::move(st->onReady);
						auto failCb = std::move(st->onFail);
						auto keep1 = std::move(st->pump);
						auto keep2 = std::move(st->launchOne);
						if (renamed && readyCb) readyCb(finalPath);
						else if (failCb) failCb(u"Failed to finalize HLS cache."_q);
						return;
					}
					if (st->pump) st->pump();
				});
			};

			st->pump = [st, kParallelHlsLanes]() {
				while (!st->finished && st->inFlight < kParallelHlsLanes && st->nextIdx < st->urls.size()) {
					const int idx = st->nextIdx++;
					if (st->launchOne) st->launchOne(idx, false);
				}
			};
			if (weak->_statusLbl) {
				weak->_statusLbl->setText(u"⚡ Загрузка SC 0/%1…"_q.arg(st->urls.size()));
			}
			st->pump();
		});
	}

	void resolveAndCacheSoundCloud(
			const CatalogTrackRef &ct,
			uint64 sGen,
			Fn<void(const QString &localFile)> onReady,
			Fn<void()> onFail = nullptr,
			bool useProxy = false,
			int proxyRetries = 1) {
		const QString cid = ServiceToken(u"soundcloud"_q);
		if (cid.isEmpty()) {
			if (onFail) { onFail(); return; }
			ShowToast(u"Укажи SoundCloud client_id в разделе Источники."_q);
			return;
		}
		const QString cacheDir = MusicCacheDir();
		const QString safeId = SanitizeFileName(ct.id);
		for (const auto &ext : { u".ogg"_q, u".m4a"_q, u".mp3"_q, u".audio"_q }) {
			const QString p = QDir(cacheDir).filePath(u"sc_%1%2"_q.arg(safeId, ext));
			if (QFileInfo::exists(p) && QFileInfo(p).size() > 8192) {
				if (onReady) onReady(p);
				return;
			}
		}

		const bool forceProxy = useProxy || (_proxyMgr && (_proxyMgr->mode() == u"always"_q || _proxyMgr->mode() == u"custom"_q) && _proxyMgr->hasWorkingProxy());
		if (forceProxy && _proxyMgr) _proxyMgr->applyTo(_proxyNet);
		auto *apiMgr = forceProxy ? _proxyNet : _net;

		if (_statusLbl) {
			_statusLbl->setText(forceProxy ? u"SoundCloud (через прокси)…"_q : u"Загружаем SoundCloud…"_q);
		}
		QUrl trUrl(u"https://api-v2.soundcloud.com/tracks/%1"_q.arg(ct.id));
		QUrlQuery q;
		q.addQueryItem(u"client_id"_q, cid);
		trUrl.setQuery(q);
		const auto weak = QPointer<MusicHubWidget>(this);
		auto *trRep = apiMgr->get(makeSoundCloudRequest(trUrl));
		connect(trRep, &QNetworkReply::finished, this, [=] {
			trRep->deleteLater();
			if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
			if (trRep->error() != QNetworkReply::NoError) {
				const int code = trRep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				if (code != 401 && code != 403) {
					if (forceProxy && proxyRetries > 0 && weak->_proxyMgr && weak->_proxyMgr->reportActiveFailure()) {
						weak->resolveAndCacheSoundCloud(ct, sGen, onReady, onFail, true, proxyRetries - 1);
						return;
					}
					if (!forceProxy && weak->_proxyMgr && weak->_proxyMgr->mode() != u"off"_q) {
						if (weak->_statusLbl) weak->_statusLbl->setText(u"Подключаем рабочий прокси для SC…"_q);
						if (sGen != 0) weak->setDockLoading(u"Прокси · "_q + ct.title, u"PROXY"_q);
						weak->_proxyMgr->ensureReady([weak, ct, sGen, onReady, onFail](bool ok) {
							if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
							if (ok) weak->resolveAndCacheSoundCloud(ct, sGen, onReady, onFail, true, 1);
							else if (onFail) onFail();
							else { weak->clearDockLoading(true); ShowToast(u"SoundCloud недоступен (прокси не найден)."_q); weak->updateSearchStatus(); }
						});
						return;
					}
				}
				if (onFail) { onFail(); return; }
				weak->clearDockLoading(true);
				ShowToast(u"SoundCloud запрос отклонён (HTTP %1)."_q.arg(code));
				weak->updateSearchStatus();
				return;
			}
			const auto root = QJsonDocument::fromJson(trRep->readAll()).object();
			QString trackAuth = root[u"track_authorization"_q].toString();
			if (trackAuth.isEmpty()) trackAuth = ct.trackAuthorization;
			const auto trans = root[u"media"_q].toObject()[u"transcodings"_q].toArray();

			struct ScCand {
				QString url;
				QString ext;
				bool isHls = false;
				int score = 0;
			};
			std::vector<ScCand> cands;
			const bool highQ = (Current().audioQuality != u"standard"_q);
			for (const auto &tv : trans) {
				const auto to = tv.toObject();
				const QString uStr = to[u"url"_q].toString();
				if (uStr.isEmpty()) continue;
				const bool snipped = to[u"snipped"_q].toBool(false);
				if (snipped) continue; // Strictly FULL tracks only — never 30s Go+ snippets!
				const auto fmt = to[u"format"_q].toObject();
				const QString proto = fmt[u"protocol"_q].toString().toLower();
				const QString mime = fmt[u"mime_type"_q].toString().toLower();
				if (proto != u"progressive"_q && proto != u"hls"_q) continue;
				// CRITICAL FIX: audio/mpegurl previously matched mime.contains("mpeg") and ranked 85 > mp4 (75),
				// causing a guaranteed HTTP 404 before falling back to working AAC/Opus streams!
				if (mime.contains(u"mpegurl"_q)) continue;

				ScCand c;
				c.url = uStr;
				c.isHls = (proto == u"hls"_q);
				if (mime.contains(u"mpeg"_q)) {
					c.ext = u".mp3"_q;
					c.score = c.isHls ? (highQ ? 82 : 90) : 100;
				} else if (mime.contains(u"ogg"_q) || mime.contains(u"opus"_q)) {
					c.ext = u".ogg"_q;
					c.score = c.isHls ? (highQ ? 92 : 80) : 96; // Opus sounds cleanest at high quality!
				} else if (mime.contains(u"mp4"_q) || mime.contains(u"aac"_q)) {
					c.ext = u".m4a"_q;
					c.score = c.isHls ? (highQ ? 88 : 85) : 94; // 160k AAC fMP4 HLS!
				} else {
					c.ext = u".audio"_q;
					c.score = c.isHls ? 40 : 50;
				}
				cands.push_back(std::move(c));
			}
			std::sort(cands.begin(), cands.end(), [](const ScCand &a, const ScCand &b) {
				return a.score > b.score;
			});

			// Geo-block auto-unblock: if direct RU IP returned 0 open full streams (e.g. major labels),
			// sign the ~2KB track JSON through our rotating free proxy pool, then download CDN directly!
			if (cands.empty()) {
				if (!forceProxy && weak->_proxyMgr && weak->_proxyMgr->mode() != u"off"_q) {
					if (weak->_statusLbl) weak->_statusLbl->setText(u"Обходим геоблок SC через прокси…"_q);
					if (sGen != 0) weak->setDockLoading(u"Прокси · "_q + ct.title, u"PROXY"_q);
					weak->_proxyMgr->ensureReady([weak, ct, sGen, onReady, onFail](bool ok) {
						if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
						if (ok) weak->resolveAndCacheSoundCloud(ct, sGen, onReady, onFail, true, 1);
						else if (onFail) onFail();
						else { weak->clearDockLoading(true); ShowToast(u"Трек SoundCloud ограничен по региону (нет рабочего прокси)."_q); weak->updateSearchStatus(); }
					});
					return;
				}
				if (onFail) { onFail(); return; }
				weak->clearDockLoading(true);
				ShowToast(u"SoundCloud Go+ / заблокированный трек (нет открытого полного потока)."_q);
				weak->updateSearchStatus();
				return;
			}

			// Resolve tiny ~2KB signed media URL via apiMgr (direct or proxy), then stream audio segments
			// DIRECTLY from SoundCloud CDN in 6 parallel lanes (full ISP bandwidth, never bottlenecked by proxy)!
			struct ResolveChain {
				std::vector<ScCand> cands;
				int idx = 0;
				int lastHttp = 0;
				Fn<void(const QString &)> onReady;
				Fn<void()> onFail;
				std::function<void()> tryNext;
			};
			auto chain = std::make_shared<ResolveChain>();
			chain->cands = std::move(cands);
			chain->onReady = onReady;
			chain->onFail = onFail;
			chain->tryNext = [weak, chain, ct, cid, trackAuth, cacheDir, safeId, sGen, forceProxy, proxyRetries]() {
				if (!weak || (sGen != 0 && weak->_streamGen != sGen)) {
					auto keepAlive = std::move(chain->tryNext);
					chain->onReady = nullptr;
					chain->onFail = nullptr;
					return;
				}
				if (chain->idx >= int(chain->cands.size())) {
					const int httpErr = chain->lastHttp;
					auto readyCb = std::move(chain->onReady);
					auto failCb = std::move(chain->onFail);
					auto keepAlive = std::move(chain->tryNext);
					if (forceProxy && proxyRetries > 0 && httpErr != 401 && weak->_proxyMgr && weak->_proxyMgr->reportActiveFailure()) {
						weak->resolveAndCacheSoundCloud(ct, sGen, readyCb, failCb, true, proxyRetries - 1);
						return;
					}
					if (!forceProxy && httpErr != 401 && weak->_proxyMgr && weak->_proxyMgr->mode() != u"off"_q) {
						weak->_proxyMgr->ensureReady([weak, ct, sGen, readyCb, failCb](bool ok) {
							if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
							if (ok) weak->resolveAndCacheSoundCloud(ct, sGen, readyCb, failCb, true, 1);
							else if (failCb) failCb();
							else { weak->clearDockLoading(true); ShowToast(u"SoundCloud поток недоступен."_q); weak->updateSearchStatus(); }
						});
						return;
					}
					if (failCb) { failCb(); return; }
					weak->clearDockLoading(true);
					ShowToast(u"SoundCloud поток отклонён (HTTP %1). Обнови client_id в Источниках при 401."_q
						.arg(httpErr));
					weak->updateSearchStatus();
					return;
				}
				const auto cand = chain->cands[chain->idx++];
				QUrl resolveUrl(cand.url);
				QUrlQuery rq(resolveUrl);
				rq.addQueryItem(u"client_id"_q, cid);
				if (!trackAuth.isEmpty()) {
					rq.addQueryItem(u"track_authorization"_q, trackAuth);
				}
				resolveUrl.setQuery(rq);

				auto *resMgr = forceProxy ? weak->_proxyNet : weak->_net;
				auto *resRep = resMgr->get(makeSoundCloudRequest(resolveUrl));
				QObject::connect(resRep, &QNetworkReply::finished, weak, [weak, resRep, chain, cacheDir, safeId, cand, sGen] {
					resRep->deleteLater();
					if (!weak || (sGen != 0 && weak->_streamGen != sGen)) {
						auto keepAlive = std::move(chain->tryNext);
						chain->onReady = nullptr;
						chain->onFail = nullptr;
						return;
					}
					const int httpCode = resRep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
					if (resRep->error() != QNetworkReply::NoError) {
						chain->lastHttp = httpCode;
						if (chain->tryNext) chain->tryNext();
						return;
					}
					const QString streamUrlStr = QJsonDocument::fromJson(resRep->readAll()).object()[u"url"_q].toString();
					if (streamUrlStr.isEmpty()) {
						chain->lastHttp = httpCode;
						if (chain->tryNext) chain->tryNext();
						return;
					}
					const QString destPath = QDir(cacheDir).filePath(u"sc_%1%2"_q.arg(safeId, cand.ext));
					if (cand.isHls) {
						// Audio segments always try DIRECT 6-lane download first (even when API was proxied)!
						weak->downloadHlsToFile(QUrl(streamUrlStr), destPath, sGen, [chain](const QString &p) {
							auto readyCb = std::move(chain->onReady);
							chain->onFail = nullptr;
							auto keepAlive = std::move(chain->tryNext);
							if (readyCb) readyCb(p);
						}, [chain](const QString &) {
							if (chain->tryNext) chain->tryNext();
						}, /*useProxyForPlaylist=*/false);
						return;
					}
					if (weak->_statusLbl) weak->_statusLbl->setText(u"⚡ Загрузка SoundCloud…"_q);
					auto *dlRep = weak->_net->get(MusicHubWidget::makeMediaDownloadRequest(QUrl(streamUrlStr)));
					QObject::connect(dlRep, &QNetworkReply::finished, weak, [weak, dlRep, chain, destPath, sGen] {
						dlRep->deleteLater();
						if (!weak || (sGen != 0 && weak->_streamGen != sGen)) {
							auto keepAlive = std::move(chain->tryNext);
							chain->onReady = nullptr;
							chain->onFail = nullptr;
							return;
						}
						if (dlRep->error() != QNetworkReply::NoError) {
							chain->lastHttp = dlRep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
							if (chain->tryNext) chain->tryNext();
							return;
						}
						const QString part = destPath + u".part"_q;
						QFile f(part);
						if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
							f.write(dlRep->readAll());
							f.close();
							QFile::remove(destPath);
							if (QFile::rename(part, destPath)) {
								auto readyCb = std::move(chain->onReady);
								chain->onFail = nullptr;
								auto keepAlive = std::move(chain->tryNext);
								if (readyCb) readyCb(destPath);
								return;
							}
						}
						auto keepAlive = std::move(chain->tryNext);
						chain->onReady = nullptr;
						chain->onFail = nullptr;
						ShowToast(u"Failed to save SoundCloud cache file."_q);
					});
				});
			};
			chain->tryNext();
		});
	}

	void resolveAndCacheAudius(
			const CatalogTrackRef &ct,
			uint64 sGen,
			Fn<void(const QString &localFile)> onReady) {
		const QString mp3Cache = QDir(MusicCacheDir()).filePath(u"au_%1.mp3"_q.arg(SanitizeFileName(ct.id)));
		if (QFileInfo::exists(mp3Cache) && QFileInfo(mp3Cache).size() > 8192) {
			if (onReady) onReady(mp3Cache);
			return;
		}
		if (_statusLbl) _statusLbl->setText(u"Loading Audius FULL MP3…"_q);
		const QUrl streamUrl(u"https://api.audius.co/v1/tracks/%1/stream"_q.arg(ct.id));
		const auto weak = QPointer<MusicHubWidget>(this);
		auto *dlRep = _net->get(makeMediaDownloadRequest(streamUrl));
		connect(dlRep, &QNetworkReply::finished, this, [=] {
			dlRep->deleteLater();
			if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
			if (dlRep->error() != QNetworkReply::NoError) {
				const int code = dlRep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				weak->clearDockLoading(true);
				ShowToast(u"Audius stream failed (HTTP %1)."_q.arg(code));
				weak->updateSearchStatus();
				return;
			}
			const QString part = mp3Cache + u".part"_q;
			QFile f(part);
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				f.write(dlRep->readAll());
				f.close();
				QFile::remove(mp3Cache);
				if (QFile::rename(part, mp3Cache) && onReady) {
					onReady(mp3Cache);
					return;
				}
			}
			ShowToast(u"Failed to save Audius cache file."_q);
		});
	}

	void playAudiusTrack(const CatalogTrackRef &ct) {
		++_streamGen;
		const uint64 sGen = _streamGen;
		setDockLoading(ct.artist + u" — "_q + ct.title, u"AU"_q);
		if (!ct.coverUrl.isEmpty()) fetchHeroCover(ct.coverUrl);
		else _hero->setCover(QImage());
		const auto weak = QPointer<MusicHubWidget>(this);
		resolveAndCacheAudius(ct, sGen, [=](const QString &cachedPath) {
			if (!weak || weak->_streamGen != sGen) return;
			::Media::Player::instance()->pause(AudioMsgId::Type::Song);
			MusicTrack mt = catalogToMusicTrack(ct);
			mt.source = TrackSource::Audius;
			mt.localPath = cachedPath;
			weak->updateSearchStatus();
			weak->startLocalTrack(mt, 0.0);
		});
	}

	void downloadAudiusTrack(const CatalogTrackRef &ct) {
		const QString musicDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
		const QString dest = QFileDialog::getSaveFileName(
			this, u"Save Audius Track"_q,
			QDir(musicDir.isEmpty() ? QDir::homePath() : musicDir)
				.filePath(SanitizeFileName(ct.artist + u" - "_q + ct.title) + u".mp3"_q),
			u"MP3 (*.mp3);;All (*)"_q);
		if (dest.isEmpty()) return;
		resolveAndCacheAudius(ct, 0, [=](const QString &cachedPath) {
			QFile::remove(dest);
			if (QFile::copy(cachedPath, dest)) {
				ShowToast(u"⬇ Saved: "_q + QFileInfo(dest).fileName());
			}
		});
	}

	void playSoundCloudTrack(const CatalogTrackRef &ct) {
		++_streamGen;
		const uint64 sGen = _streamGen;
		if (_ytDlpProc) {
			_ytDlpProc->kill();
			_ytDlpProc->deleteLater();
			_ytDlpProc = nullptr;
		}
		setDockLoading(ct.artist + u" — "_q + ct.title, u"SC"_q);
		if (!ct.coverUrl.isEmpty()) fetchHeroCover(ct.coverUrl);
		else _hero->setCover(QImage());
		const auto weak = QPointer<MusicHubWidget>(this);
		resolveAndCacheSoundCloud(ct, sGen, [=](const QString &cachedPath) {
			if (!weak || weak->_streamGen != sGen) return;
			::Media::Player::instance()->pause(AudioMsgId::Type::Song);
			MusicTrack mt = catalogToMusicTrack(ct);
			mt.source = TrackSource::SoundCloud;
			mt.localPath = cachedPath;
			weak->updateSearchStatus();
			weak->startLocalTrack(mt, 0.0);
		}, [=]() {
			if (!weak || weak->_streamGen != sGen) return;
			if (Current().ytDlpEnabled && !weak->_ytDlpPath.isEmpty()) {
				CanonicalTrackMeta meta;
				meta.provider = u"soundcloud"_q;
				meta.externalId = ct.id;
				meta.title = ct.title;
				if (!ct.artist.isEmpty()) meta.artists << ct.artist;
				meta.durationMs = ct.durationSec * 1000;
				meta.coverUrl = ct.coverUrl;
				weak->resolveAndCacheViaYtDlp(meta, sGen, false, [=](const QString &cachedPath) {
					if (!weak || weak->_streamGen != sGen) return;
					::Media::Player::instance()->pause(AudioMsgId::Type::Song);
					MusicTrack mt = catalogToMusicTrack(ct);
					mt.source = TrackSource::SoundCloud;
					mt.localPath = cachedPath;
					weak->updateSearchStatus();
					weak->startLocalTrack(mt, 0.0);
				}, [weak]() {
					if (weak) {
						weak->clearDockLoading(true);
						ShowToast(u"Трек SoundCloud недоступен (Go+ / блок)."_q);
						weak->updateSearchStatus();
					}
				});
			} else {
				weak->clearDockLoading(true);
				ShowToast(u"Трек SoundCloud недоступен (Go+ / блок). Включи yt-dlp или прокси в Источниках."_q);
				weak->updateSearchStatus();
			}
		});
	}

	void downloadSoundCloudTrack(const CatalogTrackRef &ct) {
		const QString musicDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
		const QString dest = QFileDialog::getSaveFileName(
			this, u"Save SoundCloud Track"_q,
			QDir(musicDir.isEmpty() ? QDir::homePath() : musicDir)
				.filePath(SanitizeFileName(ct.artist + u" - "_q + ct.title) + u".mp3"_q),
			u"Audio (*.mp3 *.audio);;All (*)"_q);
		if (dest.isEmpty()) return;
		resolveAndCacheSoundCloud(ct, 0, [=](const QString &cachedPath) {
			QFile::remove(dest);
			if (QFile::copy(cachedPath, dest)) {
				ShowToast(u"⬇ Saved: "_q + QFileInfo(dest).fileName());
			} else {
				ShowToast(u"Failed to copy cached audio file."_q);
			}
		});
	}

	void resolveAndCacheYandex(
			const CatalogTrackRef &ct,
			uint64 sGen,
			Fn<void(const QString &localFile)> onReady) {
		const QString tok = ServiceToken(u"yandex"_q);
		if (tok.isEmpty()) {
			ShowToast(u"Set your Yandex OAuth token in Services tab first."_q);
			return;
		}
		const QString mp3Cache = QDir(MusicCacheDir()).filePath(u"ym_%1.mp3"_q.arg(SanitizeFileName(ct.id)));
		if (QFileInfo::exists(mp3Cache) && QFileInfo(mp3Cache).size() > 4096) {
			if (onReady) onReady(mp3Cache);
			return;
		}
		if (_statusLbl) _statusLbl->setText(u"Resolving Yandex stream…"_q);
		const QUrl infoUrl(u"https://api.music.yandex.net/tracks/%1/download-info"_q.arg(ct.id));
		const auto weak = QPointer<MusicHubWidget>(this);
		auto *infoRep = _net->get(makeYandexRequest(infoUrl, tok));
		connect(infoRep, &QNetworkReply::finished, this, [=] {
			infoRep->deleteLater();
			if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
			if (infoRep->error() != QNetworkReply::NoError) {
				weak->clearDockLoading(true);
				ShowToast(u"Yandex download-info request failed."_q);
				weak->updateSearchStatus();
				return;
			}
			const auto arr = QJsonDocument::fromJson(infoRep->readAll()).object()[u"result"_q].toArray();
			// Strictly unencrypted MP3/AAC streams only (NEVER encrypted/encraw DRM streams!)
			QString bestInfoUrl;
			int bestScore = -1;
			for (const auto &v : arr) {
				const auto o = v.toObject();
				const QString codec = o[u"codec"_q].toString().toLower();
				if (codec != u"mp3"_q && codec != u"aac"_q) continue;
				const QString dUrl = o[u"downloadInfoUrl"_q].toString();
				if (dUrl.isEmpty()) continue;
				const bool isPreview = o[u"preview"_q].toBool(false);
				const int bitrate = o[u"bitrateInKbps"_q].toInt(128);
				const int score = (isPreview ? 0 : 10000) + (codec == u"mp3"_q ? 500 : 0) + bitrate;
				if (score > bestScore) {
					bestScore = score;
					bestInfoUrl = dUrl;
				}
			}
			if (bestInfoUrl.isEmpty()) {
				weak->clearDockLoading(true);
				ShowToast(u"No unencrypted MP3/AAC stream available for this track."_q);
				weak->updateSearchStatus();
				return;
			}
			auto *xmlRep = weak->_net->get(makeYandexRequest(QUrl(bestInfoUrl), tok));
			connect(xmlRep, &QNetworkReply::finished, weak, [=] {
				xmlRep->deleteLater();
				if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
				if (xmlRep->error() != QNetworkReply::NoError) {
					weak->clearDockLoading(true);
					ShowToast(u"Failed to fetch Yandex stream descriptor."_q);
					weak->updateSearchStatus();
					return;
				}
				const QString xml = QString::fromUtf8(xmlRep->readAll());
				auto tag = [&](const QString &name) -> QString {
					const auto m = QRegularExpression(u"<%1>([^<]+)</%1>"_q.arg(name)).match(xml);
					return m.hasMatch() ? m.captured(1).trimmed() : QString();
				};
				const QString host = tag(u"host"_q);
				const QString path = tag(u"path"_q);
				const QString ts = tag(u"ts"_q);
				const QString s = tag(u"s"_q);
				if (host.isEmpty() || path.isEmpty() || ts.isEmpty() || s.isEmpty()) {
					weak->clearDockLoading(true);
					ShowToast(u"Invalid Yandex stream descriptor XML."_q);
					weak->updateSearchStatus();
					return;
				}
				const QString signInput = u"XGRlBW9FXlekgbPrRHuSiA"_q + path.mid(1) + s;
				const QString sign = QString::fromLatin1(
					QCryptographicHash::hash(signInput.toUtf8(), QCryptographicHash::Md5).toHex());
				const QUrl directUrl(u"https://%1/get-mp3/%2/%3%4"_q.arg(host, sign, ts, path));
				if (weak->_statusLbl) weak->_statusLbl->setText(u"Loading Yandex MP3…"_q);
				auto *dlRep = weak->_net->get(makeYandexRequest(directUrl, tok));
				connect(dlRep, &QNetworkReply::finished, weak, [=] {
					dlRep->deleteLater();
					if (!weak || (sGen != 0 && weak->_streamGen != sGen)) return;
					if (dlRep->error() != QNetworkReply::NoError) {
						weak->clearDockLoading(true);
						ShowToast(u"Yandex audio download failed."_q);
						weak->updateSearchStatus();
						return;
					}
					const QString part = mp3Cache + u".part"_q;
					QFile f(part);
					if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
						f.write(dlRep->readAll());
						f.close();
						QFile::remove(mp3Cache);
						if (QFile::rename(part, mp3Cache) && onReady) {
							onReady(mp3Cache);
							return;
						}
					}
					ShowToast(u"Failed to save Yandex cache file."_q);
				});
			});
		});
	}

	void playYandexTrack(const CatalogTrackRef &ct) {
		++_streamGen;
		const uint64 sGen = _streamGen;
		setDockLoading(ct.artist + u" — "_q + ct.title, u"YM"_q);
		if (!ct.coverUrl.isEmpty()) fetchHeroCover(ct.coverUrl);
		else _hero->setCover(QImage());
		const auto weak = QPointer<MusicHubWidget>(this);
		resolveAndCacheYandex(ct, sGen, [=](const QString &cachedPath) {
			if (!weak || weak->_streamGen != sGen) return;
			::Media::Player::instance()->pause(AudioMsgId::Type::Song);
			MusicTrack mt = catalogToMusicTrack(ct);
			mt.source = TrackSource::YandexMusic;
			mt.localPath = cachedPath;
			weak->updateSearchStatus();
			weak->startLocalTrack(mt, 0.0);
		});
	}

	void downloadYandexTrack(const CatalogTrackRef &ct) {
		const QString musicDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
		const QString dest = QFileDialog::getSaveFileName(
			this, u"Save Yandex Track"_q,
			QDir(musicDir.isEmpty() ? QDir::homePath() : musicDir)
				.filePath(SanitizeFileName(ct.artist + u" - "_q + ct.title) + u".mp3"_q),
			u"MP3 (*.mp3);;All (*)"_q);
		if (dest.isEmpty()) return;
		resolveAndCacheYandex(ct, 0, [=](const QString &cachedPath) {
			QFile::remove(dest);
			if (QFile::copy(cachedPath, dest)) {
				ShowToast(u"⬇ Saved: "_q + QFileInfo(dest).fileName());
			} else {
				ShowToast(u"Failed to copy cached audio file."_q);
			}
		});
	}

	void playMusicTrack(const MusicTrack &t) {
		if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath)) {
			++_streamGen;
			::Media::Player::instance()->pause(AudioMsgId::Type::Song);
			startLocalTrack(t, 0.0);
			return;
		}
		if (const auto *liked = FindLikedTrack(t.artist, t.title)) {
			if (!liked->localPath.isEmpty() && QFileInfo::exists(liked->localPath)) {
				++_streamGen;
				::Media::Player::instance()->pause(AudioMsgId::Type::Song);
				startLocalTrack(*liked, 0.0);
				return;
			}
		}
		CatalogTrackRef ct;
		ct.source = t.source;
		ct.id = t.providerTrackId.isEmpty() ? t.id : t.providerTrackId;
		ct.title = t.title;
		ct.artist = t.artist;
		ct.artistId = t.artistId;
		ct.album = t.album;
		ct.durationSec = t.durationSec;
		ct.coverUrl = t.coverUrl;
		ct.previewUrl = t.externalUrl;
		ct.externalUrl = t.externalUrl;
		if (t.source == TrackSource::SoundCloud && !ct.id.isEmpty() && !ServiceToken(u"soundcloud"_q).isEmpty()) {
			playSoundCloudTrack(ct);
			return;
		}
		if (t.source == TrackSource::YandexMusic && !ct.id.isEmpty() && !ServiceToken(u"yandex"_q).isEmpty()) {
			playYandexTrack(ct);
			return;
		}
		if (t.source == TrackSource::Audius && !ct.id.isEmpty()) {
			playAudiusTrack(ct);
			return;
		}
		playCatalogTrackSmart(ct);
	}

	void playSelectedRow() {
		const int r = _trackList->currentRow();
		if (r < 0 || r >= int(_rows.size())) return;
		const auto &row = _rows[r];
		// Manual playback from list/search MUST exit stale wave/radio mode so Next/Prev always follow the visible list!
		if (row.kind != UnifiedRow::Kind::ApiArtist && row.kind != UnifiedRow::Kind::ApiAlbum && row.kind != UnifiedRow::Kind::ApiPlaylist) {
			_waveActive = false;
			_waveManager = WaveQueueManager{};
			_playbackOrigin = PlaybackOrigin::MainList;
			_lastMainRow = r;
			updateSidebarQueueInfo();
		}
		if (row.kind == UnifiedRow::Kind::Liked && row.index >= 0 && row.index < int(Current().likedTracks.size())) {
			playMusicTrack(Current().likedTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
			++_streamGen;
			const auto &tg = _tgTracks[row.index];
			if (tg.doc) {
				_hero->setCover(QImage());
				setDockCover(QImage());
				_lastAutoCoverKey.clear();
				setDockLoading(tg.artist + u" — "_q + tg.title, u"TG"_q);
				_loadingPrevTgDoc = nullptr;
				_localAudio.reset(); _localPlaying = false; _mode = Mode::TelegramLive;
				::Media::Player::instance()->play(AudioMsgId(tg.doc, tg.fullId));
				syncFromTelegramPlayer();
			}
		} else if (row.kind == UnifiedRow::Kind::Vk && row.index < int(Current().vkLibrary.size())) {
			const auto &vt = Current().vkLibrary[row.index];
			CanonicalTrackMeta meta;
			meta.provider = u"vk"_q;
			meta.externalId = vt.id;
			meta.title = vt.title;
			if (!vt.artist.isEmpty()) meta.artists << vt.artist;
			meta.durationMs = vt.durationSec * 1000;
			meta.coverUrl = vt.coverUrl;
			resolveAndPlayCanonicalTrack(meta, false);
		} else if (row.kind == UnifiedRow::Kind::ApiTrack) {
			const auto &list = (_searchType == u"lyrics"_q && _apiResult.merged.empty()) ? _directLyrics : _apiResult.merged;
			if (row.index >= 0 && row.index < int(list.size())) {
				resolveAndPlayCanonicalTrack(list[row.index], false);
			}
		} else if (row.kind == UnifiedRow::Kind::ApiArtist) {
			const auto &list = !_apiResult.artists.empty() ? _apiResult.artists : _directArtists;
			if (row.index >= 0 && row.index < int(list.size())) {
				loadArtistByName(list[row.index].name);
			}
		} else if (row.kind == UnifiedRow::Kind::ApiAlbum) {
			const auto &list = !_apiResult.albums.empty() ? _apiResult.albums : _directAlbums;
			if (row.index >= 0 && row.index < int(list.size())) {
				const auto &al = list[row.index];
				_searchType = u"tracks"_q;
				_searchEdit->setText(al.artist + u" "_q + al.title);
				runUnifiedSearch(_searchEdit->text());
			}
		} else if (row.kind == UnifiedRow::Kind::ApiPlaylist && row.index < int(_apiResult.playlists.size())) {
			const auto &pl = _apiResult.playlists[row.index];
			if (!pl.publicUrl.isEmpty()) importDeezerPlaylistUrl(pl.publicUrl);
		} else if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
			playSoundCloudTrack(_scTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
			if (!ServiceToken(u"yandex"_q).isEmpty()) {
				playYandexTrack(_ymTracks[row.index]);
			} else {
				playCatalogTrackSmart(_ymTracks[row.index]);
			}
		} else if (row.kind == UnifiedRow::Kind::Audius && row.index < int(_audiusTracks.size())) {
			playAudiusTrack(_audiusTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Catalog && row.index < int(_catalogTracks.size())) {
			playCatalogTrackSmart(_catalogTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Local && row.index < int(Current().library.size())) {
			++_streamGen;
			const auto &t = Current().library[row.index];
			if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath)) {
				::Media::Player::instance()->pause(AudioMsgId::Type::Song);
				startLocalTrack(t, 0.0);
			}
		}
	}

	CanonicalTrackMeta canonicalForRow(int r) const {
		CanonicalTrackMeta m;
		if (r >= 0 && r < int(_rows.size())) {
			const auto &row = _rows[r];
			if (row.kind == UnifiedRow::Kind::Liked && row.index >= 0 && row.index < int(Current().likedTracks.size())) {
				const auto &lt = Current().likedTracks[row.index];
				m.provider = platformKeyForSource(lt.source);
				m.externalId = lt.providerTrackId.isEmpty() ? lt.id : lt.providerTrackId;
				m.title = lt.title;
				if (!lt.artist.isEmpty()) m.artists = { lt.artist };
				m.album = lt.album;
				m.durationMs = lt.durationSec * 1000;
				m.coverUrl = lt.coverUrl;
				return m;
			}
			if (row.kind == UnifiedRow::Kind::ApiTrack) {
				const auto &list = (_searchType == u"lyrics"_q && _apiResult.merged.empty()) ? _directLyrics : _apiResult.merged;
				if (row.index >= 0 && row.index < int(list.size())) return list[row.index];
			}
			if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
				m.provider = u"telegram"_q;
				m.title = _tgTracks[row.index].title;
				m.artists = { _tgTracks[row.index].artist };
				m.durationMs = _tgTracks[row.index].durationSec * 1000;
				return m;
			}
			if (row.kind == UnifiedRow::Kind::Vk && row.index < int(Current().vkLibrary.size())) {
				const auto &vt = Current().vkLibrary[row.index];
				m.provider = u"vk"_q;
				m.externalId = vt.id;
				m.title = vt.title;
				m.artists = { vt.artist };
				m.durationMs = vt.durationSec * 1000;
				m.coverUrl = vt.coverUrl;
				return m;
			}
			if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
				m.provider = u"soundcloud"_q; m.externalId = _scTracks[row.index].id;
				m.title = _scTracks[row.index].title; m.artists = { _scTracks[row.index].artist };
				m.durationMs = _scTracks[row.index].durationSec * 1000;
				m.coverUrl = _scTracks[row.index].coverUrl;
				return m;
			}
			if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
				m.provider = u"yandex"_q; m.externalId = _ymTracks[row.index].id;
				m.title = _ymTracks[row.index].title; m.artists = { _ymTracks[row.index].artist };
				m.durationMs = _ymTracks[row.index].durationSec * 1000;
				m.coverUrl = _ymTracks[row.index].coverUrl;
				return m;
			}
			if (row.kind == UnifiedRow::Kind::Audius && row.index < int(_audiusTracks.size())) {
				m.provider = u"audius"_q; m.externalId = _audiusTracks[row.index].id;
				m.title = _audiusTracks[row.index].title; m.artists = { _audiusTracks[row.index].artist };
				m.durationMs = _audiusTracks[row.index].durationSec * 1000;
				m.coverUrl = _audiusTracks[row.index].coverUrl;
				return m;
			}
			if (row.kind == UnifiedRow::Kind::Catalog && row.index < int(_catalogTracks.size())) {
				m.provider = u"itunes"_q; m.externalId = _catalogTracks[row.index].id;
				m.title = _catalogTracks[row.index].title; m.artists = { _catalogTracks[row.index].artist };
				m.durationMs = _catalogTracks[row.index].durationSec * 1000;
				m.coverUrl = _catalogTracks[row.index].coverUrl;
				m.previewUrl = _catalogTracks[row.index].previewUrl;
				return m;
			}
			if (row.kind == UnifiedRow::Kind::Local && row.index < int(Current().library.size())) {
				m.provider = u"local"_q;
				m.title = Current().library[row.index].title;
				m.artists = { Current().library[row.index].artist };
				m.durationMs = Current().library[row.index].durationSec * 1000;
				return m;
			}
		}
		return m;
	}

	CanonicalTrackMeta canonicalForActiveTrack() const {
		CanonicalTrackMeta m;
		if (_mode == Mode::LocalEq && !_currentLocalTrack.title.isEmpty()) {
			m.provider = platformKeyForSource(_currentLocalTrack.source);
			m.externalId = _currentLocalTrack.providerTrackId.isEmpty() ? _currentLocalTrack.id : _currentLocalTrack.providerTrackId;
			m.title = _currentLocalTrack.title;
			if (!_currentLocalTrack.artist.isEmpty()) m.artists = { _currentLocalTrack.artist };
			m.album = _currentLocalTrack.album;
			m.durationMs = _currentLocalTrack.durationSec * 1000;
			m.coverUrl = _currentLocalTrack.coverUrl;
			return m;
		}
		if (!_activeCanonical.title.isEmpty()) return _activeCanonical;
		const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
		if (cur.audio() && cur.audio()->song()) {
			m.provider = u"telegram"_q;
			m.title = cur.audio()->song()->title;
			m.artists = { cur.audio()->song()->performer };
			m.durationMs = int(cur.audio()->duration());
		}
		return m;
	}

	CanonicalTrackMeta canonicalForSelectedRow() const {
		const int r = _trackList ? _trackList->currentRow() : -1;
		auto m = canonicalForRow(r);
		if (!m.title.isEmpty()) return m;
		return canonicalForActiveTrack();
	}

	void enqueueSelectedRowManual() {
		const auto m = canonicalForSelectedRow();
		if (m.title.isEmpty()) return;
		_waveManager.enqueueManual(m);
		updateSidebarQueueInfo();
		ShowToast(u"+ В очереди (защищено от дизлайка): %1"_q.arg(m.title));
	}

	static QJsonArray wavePlatformsJson() {
		QJsonArray arr;
		for (const auto &p : Current().wavePlatforms) arr.push_back(p);
		return arr;
	}

	void startPersonalWave(const QString &sourceLabel = u"Моя волна"_q) {
		setDockLoading(u"Подбираем «%1»…"_q.arg(sourceLabel), u"WAVE"_q);
		_playbackOrigin = PlaybackOrigin::Wave;
		// If API isn't configured, use our smart local /related wave (Deezer + SoundCloud + favorites)!
		if (!_api || !_api->isConfigured()) {
			startRelatedLocalWave(sourceLabel, CanonicalTrackMeta{}, false);
			return;
		}
		QJsonObject body;
		body[u"mode"_q] = u"now"_q;
		body[u"mood"_q] = Current().waveMood;
		body[u"language"_q] = Current().waveLanguage;
		if (!Current().wavePlatforms.isEmpty()) {
			body[u"platforms"_q] = wavePlatformsJson();
		}
		body[u"artist_weights"_q] = LocalMusicStateDb::Instance().exportArtistWeightsJson();
		body[u"genre_weights"_q] = LocalMusicStateDb::Instance().exportGenreWeightsJson();
		QJsonArray exArr;
		for (const auto &k : LocalMusicStateDb::Instance().recentHistoryExcludes(100)) exArr.push_back(k);
		body[u"excludes"_q] = exArr;
		body[u"limit"_q] = 20;

		if (_statusLbl) _statusLbl->setText(u"Собираем «%1»…"_q.arg(sourceLabel));
		const auto weak = QPointer<MusicHubWidget>(this);
		_api->requestWave(body, [=](ApiWaveResult res) {
			if (!weak) return;
			std::vector<WaveQueueItem> items;
			const auto &wPlats = Current().wavePlatforms;
			if (res.ok) {
				for (auto &t : res.tracks) {
					if (!wPlats.isEmpty() && !isPlatformAllowed(wPlats, canonicalProviderToPlatformKey(t.provider))) {
						continue;
					}
					WaveQueueItem it;
					it.meta = std::move(t);
					items.push_back(std::move(it));
				}
			}
			if (items.empty()) {
				weak->startRelatedLocalWave(sourceLabel, CanonicalTrackMeta{}, false);
				return;
			}
			weak->_waveManager.startRadio(std::move(items));
			weak->_waveActive = true;
			weak->_playbackOrigin = PlaybackOrigin::Wave;
			weak->updateSidebarQueueInfo();
			ShowToast(u"%1: %2 треков (%3)"_q.arg(sourceLabel).arg(weak->_waveManager.items().size()).arg(res.sources.join(u", "_q)));
			if (const auto *cur = weak->_waveManager.current()) {
				weak->resolveAndPlayCanonicalTrack(cur->meta, false);
			} else {
				weak->clearDockLoading(true);
			}
		});
	}

	void startTrackRadioFromSelected() {
		auto seed = canonicalForActiveTrack();
		if (seed.title.isEmpty()) seed = canonicalForSelectedRow();
		if (seed.title.isEmpty()) {
			startPersonalWave(u"Вкус по треку"_q);
			return;
		}
		setDockLoading(u"Радио · "_q + seed.title, u"RADIO"_q);
		_playbackOrigin = PlaybackOrigin::Wave;
		if (!_api || !_api->isConfigured()) {
			startRelatedLocalWave(u"Радио · "_q + seed.title, seed, false);
			return;
		}
		QJsonObject body;
		body[u"mode"_q] = u"seeds"_q;
		body[u"language"_q] = Current().waveLanguage;
		if (!Current().wavePlatforms.isEmpty()) {
			body[u"platforms"_q] = wavePlatformsJson();
		}
		QJsonObject sd;
		sd[u"title"_q] = seed.title;
		sd[u"artist"_q] = seed.artists.isEmpty() ? QString() : seed.artists.first();
		sd[u"duration_ms"_q] = seed.durationMs;
		QJsonArray seedsArr;
		seedsArr.push_back(sd);
		body[u"seeds"_q] = seedsArr;
		body[u"artist_weights"_q] = LocalMusicStateDb::Instance().exportArtistWeightsJson();
		body[u"limit"_q] = 20;

		if (_statusLbl) _statusLbl->setText(u"Подбираем радио…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);
		_api->requestWave(body, [=](ApiWaveResult res) {
			if (!weak) return;
			std::vector<WaveQueueItem> items;
			const auto &wPlats = Current().wavePlatforms;
			if (res.ok) {
				for (auto &t : res.tracks) {
					if (!wPlats.isEmpty() && !isPlatformAllowed(wPlats, canonicalProviderToPlatformKey(t.provider))) {
						continue;
					}
					WaveQueueItem it;
					it.meta = std::move(t);
					items.push_back(std::move(it));
				}
			}
			if (items.empty()) {
				weak->startRelatedLocalWave(u"Радио · "_q + seed.title, seed, false);
				return;
			}
			weak->_waveManager.startRadio(std::move(items));
			weak->_waveActive = true;
			weak->_playbackOrigin = PlaybackOrigin::Wave;
			weak->updateSidebarQueueInfo();
			const QString platInfo = wPlats.isEmpty() ? QString() : (u" ["_q + wPlats.join(u", "_q).toUpper() + u"]"_q);
			ShowToast(u"Радио по «%1»%2: %3 треков"_q.arg(seed.title, platInfo).arg(weak->_waveManager.items().size()));
			if (const auto *cur = weak->_waveManager.current()) {
				weak->resolveAndPlayCanonicalTrack(cur->meta, false);
			} else {
				weak->clearDockLoading(true);
			}
		});
	}

	void startRelatedLocalWave(
			const QString &sourceLabel,
			const CanonicalTrackMeta &explicitSeed,
			bool appendOnly) {
		if (appendOnly && _waveRefillInFlight) return;
		if (appendOnly) _waveRefillInFlight = true;

		const auto weightsObj = LocalMusicStateDb::Instance().exportArtistWeightsJson();
		auto isArtistDisliked = [weightsObj](const QString &artist) {
			const QString k = NormalizeMusicText(artist);
			return !k.isEmpty() && weightsObj.value(k).toDouble(0.0) <= -1.5;
		};

		// Time-of-day vibe automatically influences discovery when mood == "any"
		const int hour = QTime::currentTime().hour();
		QString todMood = Current().waveMood;
		QString todLabel;
		if (todMood == u"any"_q || todMood.isEmpty()) {
			if (hour >= 6 && hour < 12) { todMood = u"morning indie pop"_q; todLabel = u"утро"_q; }
			else if (hour >= 12 && hour < 18) { todMood = u"energetic electronic pop"_q; todLabel = u"день"_q; }
			else if (hour >= 18 && hour < 23) { todMood = u"atmospheric synth chill"_q; todLabel = u"вечер"_q; }
			else { todMood = u"night ambient phonk lo-fi"_q; todLabel = u"ночь"_q; }
		} else {
			todLabel = todMood;
		}

		// Pick seed artist & optional SoundCloud track ID
		QString seedArtist = explicitSeed.artists.isEmpty() ? QString() : explicitSeed.artists.first().trimmed();
		QString seedScTrackId;
		if (explicitSeed.provider == u"soundcloud"_q && !explicitSeed.externalId.isEmpty()) {
			bool okNum = false;
			explicitSeed.externalId.toLongLong(&okNum);
			if (okNum) seedScTrackId = explicitSeed.externalId;
		}

		std::mt19937 rng{ uint32_t(QDateTime::currentMSecsSinceEpoch()) };
		if (seedArtist.isEmpty()) {
			// Gather candidate seed artists from likedTracks, vkLibrary, and playlists
			QStringList pool;
			QStringList scIds;
			for (const auto &lt : Current().likedTracks) {
				if (!lt.artist.trimmed().isEmpty() && !isArtistDisliked(lt.artist)) {
					pool << lt.artist.trimmed();
					if (lt.source == TrackSource::SoundCloud && !lt.providerTrackId.isEmpty()) {
						bool okNum = false;
						lt.providerTrackId.toLongLong(&okNum);
						if (okNum) scIds << lt.providerTrackId;
					}
				}
			}
			for (const auto &vt : Current().vkLibrary) {
				if (!vt.artist.trimmed().isEmpty() && !isArtistDisliked(vt.artist)) {
					pool << vt.artist.trimmed();
				}
			}
			if (pool.isEmpty()) {
				for (const auto &pl : Current().playlists) {
					for (const auto &pt : pl.tracks) {
						if (!pt.artist.trimmed().isEmpty() && !isArtistDisliked(pt.artist)) {
							pool << pt.artist.trimmed();
						}
					}
				}
			}
			if (!pool.isEmpty()) {
				seedArtist = pool[int(rng() % uint32_t(pool.size()))];
			}
			if (seedScTrackId.isEmpty() && !scIds.isEmpty()) {
				seedScTrackId = scIds[int(rng() % uint32_t(scIds.size()))];
			}
		}

		if (!appendOnly && _statusLbl) {
			_statusLbl->setText(u"⚡ Собираем умную волну (/related · %1)…"_q.arg(todLabel));
		}

		struct WaveGather {
			int pending = 0;
			std::vector<CanonicalTrackMeta> discovered;
			QStringList usedSources;
		};
		auto gather = std::make_shared<WaveGather>();
		const auto weak = QPointer<MusicHubWidget>(this);
		const auto wPlats = Current().wavePlatforms;
		const auto scCid = ServiceToken(u"soundcloud"_q);
		const QString langHint = (Current().waveLanguage == u"ru"_q) ? u" russian"_q : QString();

		auto finalize = [weak, gather, sourceLabel, todLabel, appendOnly, wPlats, isArtistDisliked]() {
			if (!weak) return;
			if (appendOnly) weak->_waveRefillInFlight = false;

			QSet<QString> seenKeys;
			for (const auto &ek : weak->_waveManager.recentExcludeKeys(120)) {
				seenKeys.insert(ek);
			}
			std::vector<CanonicalTrackMeta> clean;
			clean.reserve(gather->discovered.size() + 8);
			for (auto &t : gather->discovered) {
				if (t.title.trimmed().isEmpty()) continue;
				const QString art = t.artists.join(u", "_q);
				if (isArtistDisliked(art)) continue;
				if (!wPlats.isEmpty() && !weak->isPlatformAllowed(wPlats, canonicalProviderToPlatformKey(t.provider))) {
					continue;
				}
				const QString k = CanonicalCacheKey(t);
				if (seenKeys.contains(k)) continue;
				seenKeys.insert(k);
				clean.push_back(std::move(t));
			}

			// Mix in ~30% familiar liked tracks so the Wave blends discoveries with favorites!
			if (!Current().likedTracks.empty()) {
				std::vector<MusicTrack> favs = Current().likedTracks;
				std::mt19937 frng{ uint32_t(QDateTime::currentMSecsSinceEpoch() ^ 0x9E3779B9u) };
				std::shuffle(favs.begin(), favs.end(), frng);
				int addedFavs = 0;
				const int targetFavs = std::max(3, int(clean.size()) / 3);
				for (const auto &lt : favs) {
					if (addedFavs >= targetFavs) break;
					if (isArtistDisliked(lt.artist)) continue;
					if (!wPlats.isEmpty() && !weak->isPlatformAllowed(wPlats, platformKeyForSource(lt.source))) continue;
					auto cm = weak->trackToCanonical(lt);
					const QString k = CanonicalCacheKey(cm);
					if (seenKeys.contains(k)) continue;
					seenKeys.insert(k);
					clean.push_back(std::move(cm));
					++addedFavs;
				}
			}

			std::mt19937 srng{ uint32_t(QDateTime::currentMSecsSinceEpoch()) };
			std::shuffle(clean.begin(), clean.end(), srng);
			if (clean.size() > 28) clean.resize(28);

			if (clean.empty()) {
				if (!appendOnly) weak->startSmartWave(QString());
				return;
			}

			if (appendOnly) {
				weak->_waveManager.appendGenerated(clean);
				weak->updateSidebarQueueInfo();
				return;
			}

			std::vector<WaveQueueItem> items;
			items.reserve(clean.size());
			for (auto &t : clean) {
				WaveQueueItem it;
				it.meta = std::move(t);
				items.push_back(std::move(it));
			}
			weak->_waveManager.startRadio(std::move(items));
			weak->_waveActive = true;
			weak->_playbackOrigin = PlaybackOrigin::Wave;
			weak->updateSidebarQueueInfo();
			const QString srcText = gather->usedSources.isEmpty() ? u"локальная"_q : gather->usedSources.join(u" + "_q);
			ShowToast(u"🌊 %1 (%2 · %3): %4 треков"_q
				.arg(sourceLabel, todLabel, srcText)
				.arg(weak->_waveManager.items().size()));
			if (const auto *cur = weak->_waveManager.current()) {
				weak->resolveAndPlayCanonicalTrack(cur->meta, false);
			} else {
				weak->clearDockLoading(true);
			}
		};

		auto doneOne = [gather, finalize]() {
			if (--gather->pending <= 0) {
				finalize();
			}
		};

		// Branch 1: Deezer Public Related Artists Graph (100% free, zero auth, zero VPS!)
		const bool allowDeezer = wPlats.isEmpty() || wPlats.contains(u"yt"_q) || wPlats.contains(u"vk"_q) || wPlats.contains(u"ym"_q);
		const QString dzQuery = !seedArtist.isEmpty() ? seedArtist : (todMood + langHint);
		if (allowDeezer && !dzQuery.trimmed().isEmpty()) {
			++gather->pending;
			QUrl sUrl(u"https://api.deezer.com/search/artist"_q);
			QUrlQuery sq;
			sq.addQueryItem(u"q"_q, dzQuery.trimmed());
			sq.addQueryItem(u"limit"_q, u"1"_q);
			sUrl.setQuery(sq);
			QNetworkRequest req{ sUrl };
			req.setTransferTimeout(5000);
			auto *rep = coverNetForUrl(sUrl.toString())->get(req);
			connect(rep, &QNetworkReply::finished, this, [=] {
				rep->deleteLater();
				qint64 artistId = 0;
				if (weak && rep->error() == QNetworkReply::NoError) {
					const auto data = QJsonDocument::fromJson(rep->readAll()).object()[u"data"_q].toArray();
					if (!data.isEmpty()) {
						artistId = data.first().toObject()[u"id"_q].toVariant().toLongLong();
					}
				}
				if (!weak || artistId <= 0) {
					doneOne();
					return;
				}
				QUrl relUrl(u"https://api.deezer.com/artist/%1/related?limit=8"_q.arg(artistId));
				QNetworkRequest rReq{ relUrl };
				rReq.setTransferTimeout(5000);
				auto *rRep = weak->coverNetForUrl(relUrl.toString())->get(rReq);
				connect(rRep, &QNetworkReply::finished, weak, [=] {
					rRep->deleteLater();
					std::vector<qint64> relIds;
					if (weak && rRep->error() == QNetworkReply::NoError) {
						const auto arr = QJsonDocument::fromJson(rRep->readAll()).object()[u"data"_q].toArray();
						for (const auto &v : arr) {
							const qint64 rid = v.toObject()[u"id"_q].toVariant().toLongLong();
							if (rid > 0) relIds.push_back(rid);
						}
					}
					if (!weak || relIds.empty()) {
						doneOne();
						return;
					}
					std::mt19937 drng{ uint32_t(QDateTime::currentMSecsSinceEpoch()) };
					std::shuffle(relIds.begin(), relIds.end(), drng);
					if (relIds.size() > 3) relIds.resize(3);
					gather->pending += int(relIds.size()) - 1; // replace this branch slot with N top-track fetches
					for (qint64 rid : relIds) {
						QUrl topUrl(u"https://api.deezer.com/artist/%1/top?limit=6"_q.arg(rid));
						QNetworkRequest tReq{ topUrl };
						tReq.setTransferTimeout(5000);
						auto *tRep = weak->coverNetForUrl(topUrl.toString())->get(tReq);
						connect(tRep, &QNetworkReply::finished, weak, [=] {
							tRep->deleteLater();
							if (weak && tRep->error() == QNetworkReply::NoError) {
								const auto arr = QJsonDocument::fromJson(tRep->readAll()).object()[u"data"_q].toArray();
								int added = 0;
								for (const auto &tv : arr) {
									const auto o = tv.toObject();
									CanonicalTrackMeta m;
									m.provider = u"deezer"_q;
									m.externalId = QString::number(o[u"id"_q].toVariant().toLongLong());
									m.title = o[u"title"_q].toString().trimmed();
									const QString an = o[u"artist"_q].toObject()[u"name"_q].toString().trimmed();
									if (!an.isEmpty()) m.artists = { an };
									const auto alb = o[u"album"_q].toObject();
									m.album = alb[u"title"_q].toString().trimmed();
									m.coverUrl = alb[u"cover_xl"_q].toString();
									if (m.coverUrl.isEmpty()) m.coverUrl = alb[u"cover_big"_q].toString();
									m.durationMs = o[u"duration"_q].toInt(0) * 1000;
									if (!m.title.isEmpty()) {
										gather->discovered.push_back(std::move(m));
										++added;
									}
								}
								if (added > 0 && !gather->usedSources.contains(u"Deezer /related"_q)) {
									gather->usedSources << u"Deezer /related"_q;
								}
							}
							doneOne();
						});
					}
				});
			});
		}

		// Branch 2: SoundCloud API v2 /tracks/{id}/related or mood search (zero VPS!)
		const bool allowSc = (wPlats.isEmpty() || wPlats.contains(u"sc"_q)) && !scCid.isEmpty();
		if (allowSc) {
			++gather->pending;
			QUrl scUrl;
			if (!seedScTrackId.isEmpty()) {
				scUrl = QUrl(u"https://api-v2.soundcloud.com/tracks/%1/related"_q.arg(seedScTrackId));
				QUrlQuery q;
				q.addQueryItem(u"client_id"_q, scCid);
				q.addQueryItem(u"limit"_q, u"16"_q);
				scUrl.setQuery(q);
			} else {
				scUrl = QUrl(u"https://api-v2.soundcloud.com/search/tracks"_q);
				QUrlQuery q;
				q.addQueryItem(u"q"_q, (!seedArtist.isEmpty() ? seedArtist : (todMood + langHint)).trimmed());
				q.addQueryItem(u"limit"_q, u"16"_q);
				q.addQueryItem(u"access"_q, u"playable"_q);
				q.addQueryItem(u"client_id"_q, scCid);
				scUrl.setQuery(q);
			}
			auto *scMgr = coverNetForUrl(scUrl.toString());
			auto *scRep = scMgr->get(makeSoundCloudRequest(scUrl));
			connect(scRep, &QNetworkReply::finished, this, [=] {
				scRep->deleteLater();
				if (weak && scRep->error() == QNetworkReply::NoError) {
					const auto arr = QJsonDocument::fromJson(scRep->readAll()).object()[u"collection"_q].toArray();
					int added = 0;
					for (const auto &v : arr) {
						const auto o = v.toObject();
						if (o[u"policy"_q].toString() == u"SNIP"_q) continue;
						const int durMs = o[u"duration"_q].toInt(0);
						if (durMs < 45000 || durMs > 900000) continue;
						CanonicalTrackMeta m;
						m.provider = u"soundcloud"_q;
						m.externalId = QString::number(o[u"id"_q].toVariant().toLongLong());
						m.title = o[u"title"_q].toString().trimmed();
						const QString un = o[u"user"_q].toObject()[u"username"_q].toString().trimmed();
						if (!un.isEmpty()) m.artists = { un };
						m.durationMs = durMs;
						m.coverUrl = o[u"artwork_url"_q].toString();
						if (m.coverUrl.isEmpty()) m.coverUrl = o[u"user"_q].toObject()[u"avatar_url"_q].toString();
						if (!m.title.isEmpty()) {
							gather->discovered.push_back(std::move(m));
							++added;
						}
					}
					if (added > 0 && !gather->usedSources.contains(u"SoundCloud /related"_q)) {
						gather->usedSources << u"SoundCloud /related"_q;
					}
				}
				doneOne();
			});
		}

		if (gather->pending == 0) {
			finalize();
		}
	}

	void refillWaveQueueIfNeeded() {
		if (_waveRefillInFlight || !_waveManager.needsAutoRefill()) return;
		if (!_api || !_api->isConfigured()) {
			CanonicalTrackMeta seed;
			if (const auto *cur = _waveManager.current()) seed = cur->meta;
			startRelatedLocalWave(u"Моя волна"_q, seed, /*appendOnly=*/true);
			return;
		}
		_waveRefillInFlight = true;
		QJsonObject body;
		body[u"mode"_q] = u"queue"_q;
		body[u"mood"_q] = Current().waveMood;
		body[u"language"_q] = Current().waveLanguage;
		if (!Current().wavePlatforms.isEmpty()) {
			body[u"platforms"_q] = wavePlatformsJson();
		}
		body[u"artist_weights"_q] = LocalMusicStateDb::Instance().exportArtistWeightsJson();
		if (const auto *cur = _waveManager.current()) {
			QJsonObject sd;
			sd[u"title"_q] = cur->meta.title;
			sd[u"artist"_q] = cur->meta.artists.isEmpty() ? QString() : cur->meta.artists.first();
			QJsonArray sArr; sArr.push_back(sd);
			body[u"seeds"_q] = sArr;
		}
		QJsonArray exArr;
		for (const auto &k : _waveManager.recentExcludeKeys(100)) exArr.push_back(k);
		body[u"excludes"_q] = exArr;
		body[u"limit"_q] = 15;

		const auto weak = QPointer<MusicHubWidget>(this);
		_api->requestWave(body, [=](ApiWaveResult res) {
			if (!weak) return;
			weak->_waveRefillInFlight = false;
			if (res.ok && !res.tracks.empty()) {
				const auto &wPlats = Current().wavePlatforms;
				std::vector<CanonicalTrackMeta> filtered;
				for (auto &t : res.tracks) {
					if (wPlats.isEmpty() || isPlatformAllowed(wPlats, canonicalProviderToPlatformKey(t.provider))) {
						filtered.push_back(std::move(t));
					}
				}
				if (!filtered.empty()) {
					weak->_waveManager.appendGenerated(filtered);
					weak->updateSidebarQueueInfo();
				}
			}
		});
	}

	int dropDislikedFromLocalWave(const QString &artist, const QString &title) {
		const QString normArt = NormalizeMusicText(artist);
		const QString normTit = NormalizeMusicText(title);
		int dropped = 0;
		for (int i = int(_waveQueue.size()) - 1; i >= 0; --i) {
			const auto &row = _waveQueue[i];
			QString a, t;
			if (row.kind == UnifiedRow::Kind::Telegram && row.index >= 0 && row.index < int(_tgTracks.size())) {
				a = _tgTracks[row.index].artist; t = _tgTracks[row.index].title;
			} else if (row.kind == UnifiedRow::Kind::Vk && row.index >= 0 && row.index < int(Current().vkLibrary.size())) {
				a = Current().vkLibrary[row.index].artist; t = Current().vkLibrary[row.index].title;
			} else if (row.kind == UnifiedRow::Kind::SoundCloud && row.index >= 0 && row.index < int(_scTracks.size())) {
				a = _scTracks[row.index].artist; t = _scTracks[row.index].title;
			} else if (row.kind == UnifiedRow::Kind::Yandex && row.index >= 0 && row.index < int(_ymTracks.size())) {
				a = _ymTracks[row.index].artist; t = _ymTracks[row.index].title;
			} else if (row.kind == UnifiedRow::Kind::Audius && row.index >= 0 && row.index < int(_audiusTracks.size())) {
				a = _audiusTracks[row.index].artist; t = _audiusTracks[row.index].title;
			} else if (row.kind == UnifiedRow::Kind::Local && row.index >= 0 && row.index < int(Current().library.size())) {
				a = Current().library[row.index].artist; t = Current().library[row.index].title;
			} else if (row.kind == UnifiedRow::Kind::Liked && row.index >= 0 && row.index < int(Current().likedTracks.size())) {
				a = Current().likedTracks[row.index].artist; t = Current().likedTracks[row.index].title;
			}
			const bool sameArtist = !normArt.isEmpty() && NormalizeMusicText(a) == normArt;
			const bool sameTitle = !normTit.isEmpty() && NormalizeMusicText(t) == normTit;
			if (sameArtist || sameTitle) {
				_waveQueue.erase(_waveQueue.begin() + i);
				if (i <= _wavePos) --_wavePos;
				++dropped;
			}
		}
		return dropped;
	}

	void dislikeRowOrCurrent(int explicitRow) {
		CanonicalTrackMeta m = (explicitRow >= 0) ? canonicalForRow(explicitRow) : canonicalForActiveTrack();
		if (m.title.isEmpty()) m = canonicalForSelectedRow();
		if (m.title.isEmpty()) return;

		const QString artist = m.artists.join(u", "_q);
		LocalMusicStateDb::Instance().recordDislike(m.artists, m.title);
		const int dropped = _waveManager.dropDisliked(artist, m.title) + dropDislikedFromLocalWave(artist, m.title);
		updateSidebarQueueInfo();
		ShowToast(u"👎 Дизлайк «%1»: убрано %2 треков артиста из волны и очереди"_q
			.arg(artist.isEmpty() ? m.title : artist).arg(dropped));

		// Skip to next track if we disliked the currently playing track (or clicked dock Dislike)
		const auto active = canonicalForActiveTrack();
		const bool isPlayingTrack = (explicitRow < 0)
			|| (!active.title.isEmpty() && NormalizeMusicText(active.title) == NormalizeMusicText(m.title));
		if (isPlayingTrack) {
			playNext();
		}
	}

	void dislikeCurrentTrack() {
		dislikeRowOrCurrent(-1);
	}

	void fetchLyricsInline(
			const QString &artist,
			const QString &title,
			const QString &album,
			int durationSec,
			bool switchToPage) {
		const QString cleanTitle = title.trimmed();
		const QString cleanArtist = artist.trimmed();
		if (cleanTitle.isEmpty()) return;

		const QString key = NormalizeMusicText(cleanArtist) + u"|"_q + NormalizeMusicText(cleanTitle);
		if (switchToPage && _stack && _stack->currentIndex() != 7) {
			switchTab(7);
		}
		if (key == _lyricsTrackKey && !_lyricsRawText.isEmpty()) {
			return;
		}
		_lyricsTrackKey = key;
		if (_lyricsTitleLbl) _lyricsTitleLbl->setText(cleanTitle);
		if (_lyricsArtistLbl) _lyricsArtistLbl->setText(cleanArtist.isEmpty() ? u"Ищем синхротекст в LRCLIB…"_q : (cleanArtist + u" · ищем текст…"_q));
		if (_lyricsCoverLbl && _hero && !_hero->cover().isNull()) {
			_lyricsCoverLbl->setText(QString());
			_lyricsCoverLbl->setPixmap(MakeRoundedCoverPixmap(_hero->cover(), 52, 12));
		}
		if (_lyricsList) _lyricsList->clear();
		_syncedLines.clear();
		_lyricsIsSynced = false;
		_activeLyricRow = -1;

		const auto weak = QPointer<MusicHubWidget>(this);
		auto fetchDirectLrclib = [weak, cleanArtist, cleanTitle, key]() {
			if (!weak || weak->_lyricsTrackKey != key) return;
			QUrl url(u"https://lrclib.net/api/search"_q);
			QUrlQuery q;
			q.addQueryItem(u"q"_q, cleanArtist.isEmpty() ? cleanTitle : (cleanArtist + u" "_q + cleanTitle));
			url.setQuery(q);
			QNetworkRequest req{ url };
			req.setTransferTimeout(6000);
			req.setRawHeader("User-Agent", "xogram/1.0 (https://t.me/xogramo)");
			auto *rep = weak->_net->get(req);
			connect(rep, &QNetworkReply::finished, weak, [=] {
				rep->deleteLater();
				if (!weak || weak->_lyricsTrackKey != key) return;
				if (rep->error() != QNetworkReply::NoError) {
					weak->setLyricsContent(cleanArtist, cleanTitle, u"Текст песни не найден в LRCLIB.\nНажмите «↻ Уточнить» выше для ручного поиска."_q);
					return;
				}
				const auto arr = QJsonDocument::fromJson(rep->readAll()).array();
				if (arr.isEmpty()) {
					weak->setLyricsContent(cleanArtist, cleanTitle, u"Текст песни не найден в LRCLIB.\nНажмите «↻ Уточнить» выше для ручного поиска."_q);
					return;
				}
				// Prefer first entry that has syncedLyrics!
				QJsonObject bestObj = arr.first().toObject();
				for (const auto &v : arr) {
					const auto o = v.toObject();
					if (!o[u"syncedLyrics"_q].toString().trimmed().isEmpty()) {
						bestObj = o;
						break;
					}
				}
				const QString synced = bestObj[u"syncedLyrics"_q].toString().trimmed();
				const QString plain = bestObj[u"plainLyrics"_q].toString().trimmed();
				const QString body = synced.isEmpty() ? plain : synced;
				if (body.isEmpty()) {
					weak->setLyricsContent(cleanArtist, cleanTitle, u"Текст песни пуст в LRCLIB."_q);
					return;
				}
				weak->setLyricsContent(
					bestObj[u"artistName"_q].toString(cleanArtist),
					bestObj[u"trackName"_q].toString(cleanTitle),
					body);
			});
		};

		if (_api && _api->isConfigured()) {
			_api->getLyrics(cleanArtist, cleanTitle, album, durationSec, [=](ApiLyricsResult res) {
				if (!weak || weak->_lyricsTrackKey != key) return;
				if (res.ok && res.found) {
					weak->setLyricsContent(
						res.artistName.isEmpty() ? cleanArtist : res.artistName,
						res.trackName.isEmpty() ? cleanTitle : res.trackName,
						res.syncedLyrics.isEmpty() ? res.plainLyrics : res.syncedLyrics);
					return;
				}
				fetchDirectLrclib();
			});
		} else {
			fetchDirectLrclib();
		}
	}

	void openLyricsForSelectedOrCurrent() {
		auto m = canonicalForActiveTrack();
		if (m.title.isEmpty()) m = canonicalForSelectedRow();
		if (m.title.isEmpty()) {
			ShowToast(u"Выбери или включи трек для поиска текста."_q);
			return;
		}
		const QString artist = m.artists.isEmpty() ? QString() : m.artists.first();
		fetchLyricsInline(artist, m.title, m.album, m.durationMs / 1000, /*switchToPage=*/true);
	}

	// ============================================================================
	// Serverless Cloud Sync via Telegram Saved Messages (#xogram_music_sync)
	// ============================================================================
	void syncLibraryPushToTelegram() {
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (!controller) {
			ShowToast(u"Нет активной сессии Telegram."_q);
			return;
		}
		const QByteArray payload = ExportLibrarySyncJson();
		const QString tmpDir = cWorkingDir() + u"xogram/tmp"_q;
		(void)QDir().mkpath(tmpDir);
		const auto now = QDateTime::currentDateTime();
		const QString filePath = QDir(tmpDir).filePath(
			u"xogram-music-sync-%1.json"_q.arg(now.toString(u"yyyyMMdd-HHmm"_q)));
		QSaveFile sf(filePath);
		if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate)
			|| sf.write(payload) != payload.size()
			|| !sf.commit()) {
			ShowToast(u"Не удалось сохранить файл синхронизации."_q);
			return;
		}
		const auto session = &controller->session();
		auto list = Storage::PrepareMediaList(QStringList{ filePath }, st::sendMediaPreviewSize, session->premium());
		if (list.error != Ui::PreparedList::Error::None || list.files.empty()) {
			ShowToast(u"Не удалось подготовить файл для отправки в Избранное."_q);
			return;
		}
		const QString caption = u"🎵 xogram Music Sync · ♥ %1 лайков · %2 плейлистов · %3\n#xogram_music_sync"_q
			.arg(Current().likedTracks.size())
			.arg(Current().playlists.size())
			.arg(now.toString(u"dd.MM.yyyy HH:mm"_q));
		list.files.front().caption = TextWithTags{ caption };
		const auto history = session->data().history(session->user());
		session->api().sendFiles(
			std::move(list),
			SendMediaType::File,
			nullptr,
			Api::SendAction(history, Api::SendOptions()));
		Current().lastTelegramSyncUtc = QDateTime::currentSecsSinceEpoch();
		Save();
		refreshSettingsTab();
		ShowToast(u"☁ Библиотека (♥ %1, %2 пл.) отправлена в Избранное Telegram!"_q
			.arg(Current().likedTracks.size())
			.arg(Current().playlists.size()));
	}

	void applyMusicSyncFile(const QString &path) {
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly)) {
			ShowToast(u"Не удалось прочитать файл синхронизации."_q);
			return;
		}
		const QByteArray bytes = f.readAll();
		f.close();
		int addLikes = 0, addPls = 0, addPlTracks = 0;
		QString err;
		if (!MergeLibrarySyncJson(bytes, &addLikes, &addPls, &addPlTracks, &err)) {
			ShowToast(err.isEmpty() ? u"Ошибка разбора файла синхронизации."_q : err);
			return;
		}
		refreshPlaylists();
		refreshPlaylistTracks();
		refreshCombinedList();
		refreshSettingsTab();
		ShowToast(u"☁ Синхронизировано: +%1 лайков, +%2 плейлистов (+%3 треков)!"_q
			.arg(addLikes).arg(addPls).arg(addPlTracks));
	}

	void syncLibraryPullFromTelegram() {
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (!controller) {
			ShowToast(u"Нет активной сессии Telegram."_q);
			return;
		}
		const auto session = &controller->session();
		const auto peer = session->user();
		ShowToast(u"☁ Ищем последний #xogram_music_sync в Избранном…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);
		using Flag = MTPmessages_Search::Flag;
		session->api().request(MTPmessages_Search(
			MTP_flags(Flag()),
			peer->input(),
			MTP_string(u"#xogram_music_sync"_q),
			MTP_inputPeerEmpty(),
			MTP_inputPeerEmpty(),
			MTPVector<MTPReaction>(),
			MTP_int(0),
			MTP_inputMessagesFilterDocument(),
			MTP_int(0),
			MTP_int(0),
			MTP_int(0),
			MTP_int(0),
			MTP_int(15),
			MTP_int(0),
			MTP_int(0),
			MTP_long(0)
		)).done([weak, session](const MTPmessages_Messages &result) {
			if (!weak) return;
			FullMsgId bestId;
			TimeId bestDate = 0;
			DocumentData *bestDoc = nullptr;
			auto inspect = [&](const auto &data) {
				session->data().processUsers(data.vusers());
				session->data().processChats(data.vchats());
				for (const auto &message : data.vmessages().v) {
					const auto item = session->data().addNewMessage(message, MessageFlags(), NewMessageType::Existing);
					const auto media = item ? item->media() : nullptr;
					const auto doc = media ? media->document() : nullptr;
					const auto txt = item ? item->originalText().text : QString();
					if (!doc) continue;
					if (!txt.contains(u"#xogram_music_sync"_q)
						&& !doc->filename().startsWith(u"xogram-music-sync-"_q, Qt::CaseInsensitive)) {
						continue;
					}
					if (item->date() >= bestDate) {
						bestDate = item->date();
						bestId = item->fullId();
						bestDoc = doc;
					}
				}
			};
			result.match([](const MTPDmessages_messagesNotModified &) {}, [&](const auto &data) { inspect(data); });
			if (!bestDoc) {
				ShowToast(u"В Избранном пока нет сохранённых бэкапов #xogram_music_sync."_q);
				return;
			}
			const QString tmpDir = cWorkingDir() + u"xogram/tmp"_q;
			(void)QDir().mkpath(tmpDir);
			const QString dst = QDir(tmpDir).filePath(u"pull-music-sync-%1.json"_q.arg(bestDoc->id));
			(void)QFile::remove(dst);
			bestDoc->save(Data::FileOriginMessage(bestId), dst);
			auto timer = new QTimer(weak.data());
			auto ticks = std::make_shared<int>(0);
			connect(timer, &QTimer::timeout, weak.data(), [weak, bestDoc, dst, timer, ticks] {
				if (!weak) { timer->stop(); timer->deleteLater(); return; }
				++(*ticks);
				if (!bestDoc->loading() && QFileInfo::exists(dst) && QFileInfo(dst).size() > 16) {
					timer->stop();
					timer->deleteLater();
					weak->applyMusicSyncFile(dst);
					(void)QFile::remove(dst);
				} else if (*ticks > 120) {
					timer->stop();
					timer->deleteLater();
					ShowToast(u"Таймаут скачивания #xogram_music_sync из Избранного."_q);
				}
			});
			timer->start(250);
		}).fail([weak] {
			if (weak) ShowToast(u"Не удалось запросить Избранное Telegram."_q);
		}).send();
	}

	// ============================================================================
	// Serverless Listening Party (Комната совместного прослушивания в Telegram!)
	// ============================================================================
	void startListeningPartyFromTrack(const MusicTrack &t) {
		const auto weak = QPointer<MusicHubWidget>(this);
		Xogram::UiTools::PickRecipientInWindow(
			this,
			u"Создать комнату прослушивания в чате…"_q,
			[weak, t](not_null<Data::Thread*> thread) {
				if (!weak) return;
				weak->_partyThread = base::make_weak(thread);
				weak->_partyRoomName = thread->owningHistory()->peer->name();
				if (weak->_partyLabel) {
					weak->_partyLabel->setText(u"🎧 %1"_q.arg(weak->_partyRoomName.left(18)));
				}
				if (weak->_partyBanner) weak->_partyBanner->setVisible(true);
				if (weak->_currentLocalTrack.title != t.title || !weak->_localPlaying) {
					weak->playMusicTrack(t);
				}
				weak->broadcastListeningPartyState(true, &t);
			});
	}

	void broadcastListeningPartyState(bool showToastMsg, const MusicTrack *overrideTrack = nullptr) {
		Data::Thread *thread = _partyThread.get();
		if (!thread) return;
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (!controller) return;

		ListeningPartyPayload p;
		p.current = overrideTrack ? *overrideTrack : _currentLocalTrack;
		if (p.current.title.isEmpty()) return;
		p.posSec = overrideTrack ? 0.0 : _currentPosSec;
		p.sentAtMs = QDateTime::currentMSecsSinceEpoch();
		p.playing = overrideTrack ? true : _localPlaying;

		// Include next upcoming tracks from queue/playlist so friends share the same queue!
		if (_waveManager.isRadioActive()) {
			const auto &items = _waveManager.items();
			for (int i = _waveManager.currentIndex() + 1; i < int(items.size()) && p.queue.size() < 10; ++i) {
				MusicTrack qt;
				qt.title = items[i].meta.title;
				qt.artist = items[i].meta.artists.join(u", "_q);
				qt.coverUrl = items[i].meta.coverUrl;
				qt.durationSec = items[i].meta.durationMs / 1000;
				qt.providerTrackId = items[i].meta.externalId;
				qt.source = TrackSource::YouTube;
				p.queue.push_back(std::move(qt));
			}
		} else if (_playbackOrigin == PlaybackOrigin::Playlist
			&& _selectedPlaylist >= 0 && _selectedPlaylist < int(Current().playlists.size())) {
			const auto &tracks = Current().playlists[_selectedPlaylist].tracks;
			const int startIdx = std::max(0, _lastPlRow + 1);
			for (int i = startIdx; i < int(tracks.size()) && p.queue.size() < 10; ++i) {
				p.queue.push_back(tracks[i]);
			}
		}

		const QString cardText = EncodeListeningPartyCard(p);
		auto &session = controller->session();
		auto msg = Api::MessageToSend(Api::SendAction(thread, Api::SendOptions()));
		msg.textWithTags = TextWithTags{ cardText };
		msg.webPage.removed = true;
		session.api().sendMessage(std::move(msg));
		if (showToastMsg) {
			ShowToast(u"🎧 Комната синхронизирована с «%1»!"_q.arg(_partyRoomName));
		}
	}

	void leaveListeningParty() {
		_partyThread = nullptr;
		_partyRoomName.clear();
		if (_partyBanner) _partyBanner->setVisible(false);
		ShowToast(u"Вы вышли из комнаты прослушивания."_q);
	}

	void joinListeningParty(const ListeningPartyPayload &party, base::weak_ptr<Data::Thread> roomThread, const QString &roomName) {
		_partyThread = roomThread;
		_partyRoomName = roomName.isEmpty() ? u"Комната"_q : roomName;
		if (_partyLabel) _partyLabel->setText(u"🎧 %1"_q.arg(_partyRoomName.left(18)));
		if (_partyBanner) _partyBanner->setVisible(true);

		double livePos = party.posSec;
		if (party.playing && party.sentAtMs > 0) {
			const double elapsed = (QDateTime::currentMSecsSinceEpoch() - party.sentAtMs) / 1000.0;
			if (elapsed > 0.0 && elapsed < 3600.0) {
				livePos += elapsed;
			}
		}
		if (party.current.durationSec > 5 && livePos >= double(party.current.durationSec - 2)) {
			livePos = 0.0;
		}
		_pendingPartySeekSec = std::max(0.0, livePos);

		if (!party.queue.empty()) {
			std::vector<WaveQueueItem> qItems;
			WaveQueueItem head;
			head.meta = trackToCanonical(party.current);
			qItems.push_back(std::move(head));
			for (const auto &qt : party.queue) {
				WaveQueueItem wi;
				wi.meta = trackToCanonical(qt);
				qItems.push_back(std::move(wi));
			}
			_waveManager.startRadio(std::move(qItems));
			_waveActive = true;
			_playbackOrigin = PlaybackOrigin::Wave;
			updateSidebarQueueInfo();
		}

		ShowToast(u"🎧 Подключаемся к комнате «%1» (позиция %2)…"_q
			.arg(_partyRoomName, FormatSec(int(std::floor(_pendingPartySeekSec)))));
		playMusicTrack(party.current);
	}

	void startServerImportWizard() {
		if (!_api || !_api->isConfigured()) {
			ShowToast(u"Configure xogram-music-api in Services tab first."_q);
			switchTab(5);
			return;
		}
		const QStringList modes = { u"Import File (.m3u/.m3u8/.pls/.json/.txt/.csv)"_q, u"Import Public URL (Deezer playlist/album)"_q };
		bool ok = false;
		const QString mode = QInputDialog::getItem(this, u"Smart Import (Server Review)"_q, u"Source:"_q, modes, 0, false, &ok);
		if (!ok) return;

		QJsonObject body;
		if (mode.startsWith(u"Import File"_q)) {
			const auto path = QFileDialog::getOpenFileName(
				this, u"Choose Playlist File (max 4 MB)"_q, QString(),
				u"Playlists (*.m3u *.m3u8 *.pls *.json *.xgpl *.csv *.txt);;All (*)"_q);
			if (path.isEmpty()) return;
			QFile f(path);
			if (!f.open(QIODevice::ReadOnly)) return;
			const QByteArray raw = f.readAll();
			if (raw.size() > 4 * 1024 * 1024) {
				ShowToast(u"File exceeds 4 MB limit."_q);
				return;
			}
			body[u"name"_q] = QFileInfo(path).completeBaseName();
			body[u"file_name"_q] = QFileInfo(path).fileName();
			body[u"file_content"_q] = QString::fromLatin1(raw.toBase64());
			body[u"file_base64"_q] = true;
		} else {
			bool okU = false;
			const QString u = QInputDialog::getText(this, u"Public Playlist/Album URL"_q, u"URL:"_q, QLineEdit::Normal, QString(), &okU).trimmed();
			if (!okU || u.isEmpty()) return;
			body[u"url"_q] = u;
		}

		ShowToast(u"⚡ Запускаем серверный импорт и матчинг…"_q);
		const auto weak = QPointer<MusicHubWidget>(this);
		_api->createImport(body, [=](ApiImportJob job) {
			if (!weak) return;
			if (!job.ok || job.id.isEmpty()) {
				ShowToast(u"Ошибка импорта: "_q + job.error);
				return;
			}
			weak->pollServerImportJob(job.id);
		});
	}

	void pollServerImportJob(const QString &jobId) {
		if (!_api) return;
		const auto weak = QPointer<MusicHubWidget>(this);
		_api->getImport(jobId, 0, 200, 3, [=](ApiImportJob job) {
			if (!weak || !job.ok) return;
			if (_statusLbl) {
				_statusLbl->setText(u"Import %1/%2 (✓%3 ?%4 ✗%5)"_q
					.arg(job.done).arg(job.total).arg(job.matched).arg(job.lowConfidence).arg(job.unmatched));
			}
			if (job.status == u"pending"_q || job.status == u"running"_q) {
				QTimer::singleShot(400, weak, [=] { weak->pollServerImportJob(jobId); });
				return;
			}
			weak->showImportReviewDialog(job);
		});
	}

	void showImportReviewDialog(const ApiImportJob &initialJob) {
		auto *dlg = new QDialog(this);
		dlg->setAttribute(Qt::WA_DeleteOnClose);
		dlg->setWindowTitle(u"Import Review: %1 (✓%2 ?%3 ✗%4)"_q
			.arg(initialJob.name).arg(initialJob.matched).arg(initialJob.lowConfidence).arg(initialJob.unmatched));
		dlg->resize(660, 480);
		auto *lay = new QVBoxLayout(dlg);
		auto *list = new QListWidget(dlg);
		lay->addWidget(list, 1);

		auto sharedJob = std::make_shared<ApiImportJob>(initialJob);
		auto render = [list, sharedJob]() {
			list->clear();
			for (const auto &it : sharedJob->items) {
				QString badge = u"[?]"_q;
				if (it.status == u"matched"_q) badge = u"[✓]"_q;
				else if (it.status == u"low_confidence"_q) badge = u"[~]"_q;
				else if (it.status == u"skipped"_q) badge = u"[SKIP]"_q;
				else if (it.status == u"unmatched"_q) badge = u"[✗]"_q;
				const QString selText = it.hasSelected
					? u" → %1 — %2 (%3)"_q.arg(it.selected.artists.join(u", "_q), it.selected.title, FormatSec(it.selected.durationMs / 1000))
					: u" → (not matched)"_q;
				list->addItem(u"%1 %2 — %3%4"_q.arg(badge, it.rawArtist, it.rawTitle, selText));
			}
		};
		render();

		auto *btns = new QHBoxLayout();
		auto *pickBtn = new QPushButton(u"Pick Alternative…"_q, dlg);
		connect(pickBtn, &QPushButton::clicked, dlg, [=] {
			const int r = list->currentRow();
			if (r < 0 || r >= int(sharedJob->items.size())) return;
			auto &it = sharedJob->items[r];
			if (it.candidates.empty()) {
				ShowToast(u"No alternatives for this item."_q);
				return;
			}
			QStringList opts;
			for (const auto &c : it.candidates) {
				opts << u"%1 — %2 (%3) [%4]"_q.arg(c.artists.join(u", "_q), c.title, FormatSec(c.durationMs / 1000), c.sourceBadges.join(u"/"_q));
			}
			bool ok = false;
			const QString chosen = QInputDialog::getItem(dlg, u"Pick Candidate"_q, u"Alternative:"_q, opts, 0, false, &ok);
			if (!ok) return;
			const int ci = opts.indexOf(chosen);
			if (ci < 0) return;
			it.selected = it.candidates[ci];
			it.hasSelected = true;
			it.status = u"matched"_q;
			render();
			if (_api) _api->patchImportItem(sharedJob->id, it.index, u"pick"_q, ci, nullptr);
		});

		auto *skipBtn = new QPushButton(u"Skip"_q, dlg);
		connect(skipBtn, &QPushButton::clicked, dlg, [=] {
			const int r = list->currentRow();
			if (r < 0 || r >= int(sharedJob->items.size())) return;
			auto &it = sharedJob->items[r];
			it.status = u"skipped"_q;
			it.hasSelected = false;
			render();
			if (_api) _api->patchImportItem(sharedJob->id, it.index, u"skip"_q, 0, nullptr);
		});

		auto *saveBtn = new QPushButton(u"✓ Save Playlist to xogram"_q, dlg);
		saveBtn->setObjectName(u"AccentBtn"_q);
		connect(saveBtn, &QPushButton::clicked, dlg, [=] {
			MusicPlaylist pl;
			pl.id = u"imp_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
			pl.name = sharedJob->name.isEmpty() ? u"Imported Playlist"_q : sharedJob->name;
			for (const auto &it : sharedJob->items) {
				if (it.status == u"skipped"_q || !it.hasSelected) continue;
				MusicTrack mt;
				mt.id = it.selected.externalId;
				mt.providerTrackId = it.selected.externalId;
				mt.title = it.selected.title;
				mt.artist = it.selected.artists.join(u", "_q);
				mt.album = it.selected.album;
				mt.durationSec = it.selected.durationMs / 1000;
				mt.coverUrl = it.selected.coverUrl;
				mt.externalUrl = it.selected.previewUrl;
				mt.source = TrackSource::WebLink;
				pl.tracks.push_back(std::move(mt));
			}
			if (pl.tracks.empty()) {
				ShowToast(u"No matched tracks to save."_q);
				return;
			}
			Current().playlists.push_back(std::move(pl));
			Save();
			_selectedPlaylist = int(Current().playlists.size()) - 1;
			refreshPlaylists();
			switchTab(2);
			ShowToast(u"✓ Saved %1 tracks to playlist!"_q.arg(Current().playlists.back().tracks.size()));
			dlg->accept();
		});

		btns->addWidget(pickBtn);
		btns->addWidget(skipBtn);
		btns->addStretch(1);
		btns->addWidget(saveBtn);
		lay->addLayout(btns);
		dlg->show();
		dlg->raise();
		dlg->activateWindow();
	}

	void openArtistCardForSelectedRow() {
		const int r = _trackList->currentRow();
		if (r >= 0 && r < int(_rows.size())) {
			const auto &row = _rows[r];
			if (row.kind == UnifiedRow::Kind::ApiTrack && row.index < int(_apiResult.merged.size())) {
				const auto &arts = _apiResult.merged[row.index].artists;
				if (!arts.isEmpty()) { loadArtistByName(arts.first()); return; }
			}
			if (row.kind == UnifiedRow::Kind::ApiArtist) {
				const auto &list = !_apiResult.artists.empty() ? _apiResult.artists : _directArtists;
				if (row.index >= 0 && row.index < int(list.size())) {
					loadArtistByName(list[row.index].name);
					return;
				}
			}
			if (row.kind == UnifiedRow::Kind::ApiAlbum) {
				const auto &list = !_apiResult.albums.empty() ? _apiResult.albums : _directAlbums;
				if (row.index >= 0 && row.index < int(list.size())) {
					loadArtistByName(list[row.index].artist);
					return;
				}
			}
			if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
				loadArtistByName(_scTracks[row.index].artist);
				return;
			}
			if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
				loadArtistByName(_ymTracks[row.index].artist);
				return;
			}
			if (row.kind == UnifiedRow::Kind::Audius && row.index < int(_audiusTracks.size())) {
				loadArtistByName(_audiusTracks[row.index].artist);
				return;
			}
			if (row.kind == UnifiedRow::Kind::Catalog && row.index < int(_catalogTracks.size())) {
				loadArtistByName(_catalogTracks[row.index].artist);
				return;
			}
			if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
				loadArtistByName(_tgTracks[row.index].artist);
				return;
			}
			if (row.kind == UnifiedRow::Kind::Vk && row.index < int(Current().vkLibrary.size())) {
				loadArtistByName(Current().vkLibrary[row.index].artist);
				return;
			}
			if (row.kind == UnifiedRow::Kind::Liked && row.index >= 0 && row.index < int(Current().likedTracks.size())) {
				loadArtistByName(Current().likedTracks[row.index].artist);
				return;
			}
			if (row.kind == UnifiedRow::Kind::Local && row.index < int(Current().library.size())) {
				loadArtistByName(Current().library[row.index].artist);
				return;
			}
		}
		// Fallback: currently playing Telegram artist
		const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
		if (cur.audio() && cur.audio()->song() && !cur.audio()->song()->performer.isEmpty()) {
			loadArtistByName(cur.audio()->song()->performer);
		} else {
			switchTab(1);
		}
	}

	// ============================================================================
	// Download Track as Audio File (Telegram Document / Local / Preview)
	// ============================================================================
	void downloadTelegramDoc(DocumentData *doc, FullMsgId originId, const QString &fallbackName) {
		if (!doc) return;
		QString baseName = doc->filename();
		if (baseName.isEmpty()) baseName = SanitizeFileName(fallbackName) + u".mp3"_q;
		const QString musicDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
		const QString defaultPath = QDir(musicDir.isEmpty() ? QDir::homePath() : musicDir).filePath(baseName);
		const QString dest = QFileDialog::getSaveFileName(this, u"Save Track"_q, defaultPath, u"Audio (*.mp3 *.flac *.ogg *.m4a *.wav);;All (*)"_q);
		if (dest.isEmpty()) return;

		const QString existing = doc->location().name();
		if (!existing.isEmpty() && QFileInfo::exists(existing)) {
			QFile::remove(dest);
			if (QFile::copy(existing, dest)) {
				ShowToast(u"⬇ Saved: "_q + QFileInfo(dest).fileName());
				return;
			}
		}
		doc->save(Data::FileOriginMessage(originId), dest);
		ShowToast(u"⬇ Downloading to "_q + QFileInfo(dest).fileName());
	}

	void downloadCatalogTrack(const CatalogTrackRef &ct) {
		// Check if matching full Telegram track is in _tgTracks first!
		const auto tLow = ct.title.toLower();
		for (const auto &tg : _tgTracks) {
			if (tg.title.toLower().contains(tLow) && tg.doc) {
				downloadTelegramDoc(tg.doc, tg.fullId, tg.artist + u" - "_q + tg.title);
				return;
			}
		}
		if (ct.previewUrl.isEmpty()) {
			ShowToast(u"No downloadable file yet — search in Telegram first."_q);
			return;
		}
		const QString musicDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
		const QString dest = QFileDialog::getSaveFileName(
			this, u"Save Audio Preview"_q,
			QDir(musicDir.isEmpty() ? QDir::homePath() : musicDir).filePath(SanitizeFileName(ct.artist + u" - "_q + ct.title) + u".mp3"_q),
			u"MP3 (*.mp3);;All (*)"_q);
		if (dest.isEmpty()) return;
		auto *rep = _net->get(QNetworkRequest(QUrl(ct.previewUrl)));
		connect(rep, &QNetworkReply::finished, this, [=] {
			rep->deleteLater();
			if (rep->error() != QNetworkReply::NoError) return;
			QFile f(dest);
			if (f.open(QIODevice::WriteOnly)) {
				f.write(rep->readAll());
				f.close();
				ShowToast(u"⬇ Saved: "_q + QFileInfo(dest).fileName());
			}
		});
	}

	void downloadActiveTrack() {
		if (_mode == Mode::TelegramLive) {
			const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
			if (const auto doc = cur.audio()) {
				QString name = u"track"_q;
				if (const auto s = doc->song()) name = s->performer + u" - "_q + s->title;
				downloadTelegramDoc(doc, cur.contextId(), name);
				return;
			}
		}
		if (!_currentLocalTrack.localPath.isEmpty() && QFileInfo::exists(_currentLocalTrack.localPath)) {
			const QString dest = QFileDialog::getSaveFileName(
				this, u"Save Track Copy"_q,
				QDir::home().filePath(QFileInfo(_currentLocalTrack.localPath).fileName()));
			if (!dest.isEmpty()) {
				QFile::remove(dest);
				if (QFile::copy(_currentLocalTrack.localPath, dest)) {
					ShowToast(u"⬇ Saved: "_q + QFileInfo(dest).fileName());
				}
			}
		}
	}

	void downloadSelectedRow() {
		const int r = _trackList->currentRow();
		if (r < 0 || r >= int(_rows.size())) { downloadActiveTrack(); return; }
		const auto &row = _rows[r];
		if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
			const auto &tg = _tgTracks[row.index];
			downloadTelegramDoc(tg.doc, tg.fullId, tg.artist + u" - "_q + tg.title);
		} else if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
			downloadSoundCloudTrack(_scTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
			downloadYandexTrack(_ymTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Audius && row.index < int(_audiusTracks.size())) {
			downloadAudiusTrack(_audiusTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Catalog && row.index < int(_catalogTracks.size())) {
			downloadCatalogTrack(_catalogTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Liked && row.index >= 0 && row.index < int(Current().likedTracks.size())) {
			const auto &t = Current().likedTracks[row.index];
			if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath)) {
				const QString dest = QFileDialog::getSaveFileName(this, u"Save Track"_q, QDir::home().filePath(SanitizeFileName(t.artist + u" - "_q + t.title) + u"."_q + QFileInfo(t.localPath).suffix()));
				if (!dest.isEmpty()) { QFile::remove(dest); QFile::copy(t.localPath, dest); ShowToast(u"⬇ Saved!"_q); }
			} else {
				CatalogTrackRef ct;
				ct.source = t.source;
				ct.id = t.providerTrackId.isEmpty() ? t.id : t.providerTrackId;
				ct.title = t.title;
				ct.artist = t.artist;
				ct.previewUrl = t.externalUrl;
				if (t.source == TrackSource::SoundCloud && !ct.id.isEmpty()) downloadSoundCloudTrack(ct);
				else if (t.source == TrackSource::YandexMusic && !ct.id.isEmpty()) downloadYandexTrack(ct);
				else if (t.source == TrackSource::Audius && !ct.id.isEmpty()) downloadAudiusTrack(ct);
				else downloadCatalogTrack(ct);
			}
		} else if (row.kind == UnifiedRow::Kind::Local && row.index < int(Current().library.size())) {
			const auto &t = Current().library[row.index];
			if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath)) {
				const QString dest = QFileDialog::getSaveFileName(this, u"Save Track"_q, QDir::home().filePath(QFileInfo(t.localPath).fileName()));
				if (!dest.isEmpty()) { QFile::remove(dest); QFile::copy(t.localPath, dest); ShowToast(u"⬇ Saved!"_q); }
			}
		}
	}

	void playSelectedPlaylistTrack() {
		if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
		const int row = _plTracksList->currentRow();
		const auto &pl = Current().playlists[_selectedPlaylist];
		if (row < 0 || row >= int(pl.tracks.size())) return;
		_waveActive = false;
		_waveManager = WaveQueueManager{};
		_playbackOrigin = PlaybackOrigin::Playlist;
		_lastPlRow = row;
		updateSidebarQueueInfo();
		playMusicTrack(pl.tracks[row]);
	}

	void startSmartWave(const QString &vibeQuery) {
		_waveActive = true;
		_playbackOrigin = PlaybackOrigin::Wave;
		_waveQueue.clear();
		QStringList keywords;
		if (vibeQuery == u"__SIMILAR__"_q) {
			const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
			if (cur.audio() && cur.audio()->song() && !cur.audio()->song()->performer.isEmpty()) {
				keywords << cur.audio()->song()->performer.trimmed().toLower();
			} else if (!_currentLocalTrack.artist.isEmpty()) {
				keywords << _currentLocalTrack.artist.trimmed().toLower();
			}
		} else if (!vibeQuery.isEmpty()) {
			keywords = vibeQuery.split(' ', Qt::SkipEmptyParts);
		}

		// Respect user dislikes & wavePlatforms multi-select filter!
		const auto weightsObj = LocalMusicStateDb::Instance().exportArtistWeightsJson();
		auto isArtistDisliked = [&](const QString &artist) {
			const QString k = NormalizeMusicText(artist);
			if (k.isEmpty()) return false;
			return weightsObj.value(k).toDouble(0.0) <= -1.5;
		};
		const auto &wPlats = Current().wavePlatforms;

		std::vector<UnifiedRow> matched, fallback;
		auto pushMatches = [&](const QString &artist, const QString &title, const QString &platKey, UnifiedRow row) {
			if (!isPlatformAllowed(wPlats, platKey)) return;
			if (isArtistDisliked(artist)) return;
			const QString hay = (artist + ' ' + title).toLower();
			bool hit = keywords.isEmpty();
			for (const auto &k : keywords) if (hay.contains(k)) { hit = true; break; }
			(hit ? matched : fallback).push_back(row);
		};
		for (int i = 0; i < int(Current().likedTracks.size()); ++i) {
			const auto &lt = Current().likedTracks[i];
			pushMatches(lt.artist, lt.title, platformKeyForSource(lt.source), { UnifiedRow::Kind::Liked, i });
		}
		for (int i = 0; i < int(_tgTracks.size()); ++i) {
			pushMatches(_tgTracks[i].artist, _tgTracks[i].title, u"tg"_q, { UnifiedRow::Kind::Telegram, i });
		}
		for (int i = 0; i < int(Current().vkLibrary.size()); ++i) {
			pushMatches(Current().vkLibrary[i].artist, Current().vkLibrary[i].title, u"vk"_q, { UnifiedRow::Kind::Vk, i });
		}
		for (int i = 0; i < int(_scTracks.size()); ++i) {
			pushMatches(_scTracks[i].artist, _scTracks[i].title, u"sc"_q, { UnifiedRow::Kind::SoundCloud, i });
		}
		for (int i = 0; i < int(_ymTracks.size()); ++i) {
			pushMatches(_ymTracks[i].artist, _ymTracks[i].title, u"ym"_q, { UnifiedRow::Kind::Yandex, i });
		}
		for (int i = 0; i < int(_audiusTracks.size()); ++i) {
			pushMatches(_audiusTracks[i].artist, _audiusTracks[i].title, u"audius"_q, { UnifiedRow::Kind::Audius, i });
		}
		for (int i = 0; i < int(Current().library.size()); ++i) {
			pushMatches(Current().library[i].artist, Current().library[i].title, u"local"_q, { UnifiedRow::Kind::Local, i });
		}
		std::mt19937 rng{ uint32_t(QDateTime::currentMSecsSinceEpoch()) };
		std::shuffle(matched.begin(), matched.end(), rng);
		std::shuffle(fallback.begin(), fallback.end(), rng);
		_waveQueue = std::move(matched);
		for (const auto &f : fallback) _waveQueue.push_back(f);
		if (_waveQueue.empty()) {
			_waveActive = false;
			clearDockLoading(true);
			ShowToast(wPlats.isEmpty()
				? u"Пока нет треков для волны — открой поиск или подключи источники."_q
				: u"Нет треков для выбранных площадок волны (%1)."_q.arg(wPlats.join(u", "_q).toUpper()));
			return;
		}
		_wavePos = -1;
		advanceWave(1);
	}

	bool playWaveRow(const UnifiedRow &row) {
		if (row.kind == UnifiedRow::Kind::Liked && row.index >= 0 && row.index < int(Current().likedTracks.size())) {
			playMusicTrack(Current().likedTracks[row.index]);
			return true;
		}
		if (row.kind == UnifiedRow::Kind::Telegram && row.index >= 0 && row.index < int(_tgTracks.size())) {
			const auto &tg = _tgTracks[row.index];
			if (tg.doc) {
				setDockLoading(tg.artist + u" — "_q + tg.title, u"TG"_q);
				_loadingPrevTgDoc = nullptr;
				_localAudio.reset(); _localPlaying = false; _mode = Mode::TelegramLive;
				::Media::Player::instance()->play(AudioMsgId(tg.doc, tg.fullId));
				syncFromTelegramPlayer();
				return true;
			}
			return false;
		}
		if (row.kind == UnifiedRow::Kind::Vk && row.index >= 0 && row.index < int(Current().vkLibrary.size())) {
			const auto &vt = Current().vkLibrary[row.index];
			CanonicalTrackMeta meta;
			meta.provider = u"vk"_q;
			meta.externalId = vt.id;
			meta.title = vt.title;
			if (!vt.artist.isEmpty()) meta.artists << vt.artist;
			meta.durationMs = vt.durationSec * 1000;
			meta.coverUrl = vt.coverUrl;
			resolveAndPlayCanonicalTrack(meta, false);
			return true;
		}
		if (row.kind == UnifiedRow::Kind::SoundCloud && row.index >= 0 && row.index < int(_scTracks.size())) {
			playSoundCloudTrack(_scTracks[row.index]);
			return true;
		}
		if (row.kind == UnifiedRow::Kind::Yandex && row.index >= 0 && row.index < int(_ymTracks.size())) {
			if (!ServiceToken(u"yandex"_q).isEmpty()) playYandexTrack(_ymTracks[row.index]);
			else playCatalogTrackSmart(_ymTracks[row.index]);
			return true;
		}
		if (row.kind == UnifiedRow::Kind::Audius && row.index >= 0 && row.index < int(_audiusTracks.size())) {
			playAudiusTrack(_audiusTracks[row.index]);
			return true;
		}
		if (row.kind == UnifiedRow::Kind::Local && row.index >= 0 && row.index < int(Current().library.size())) {
			const auto &t = Current().library[row.index];
			if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath)) {
				::Media::Player::instance()->pause(AudioMsgId::Type::Song);
				startLocalTrack(t, 0.0);
				return true;
			}
		}
		return false;
	}

	bool advanceWave(int delta = 1) {
		if (_waveQueue.empty()) {
			_waveActive = false;
			clearDockLoading(true);
			return false;
		}
		const int n = int(_waveQueue.size());
		for (int attempt = 0; attempt < n; ++attempt) {
			if (_wavePos < 0) _wavePos = (delta >= 0) ? 0 : (n - 1);
			else _wavePos = (_wavePos + delta + n) % n;
			const auto &row = _waveQueue[_wavePos];
			if (playWaveRow(row)) {
				updateSidebarQueueInfo();
				if (_statusLbl) _statusLbl->setText(u"🔥 Wave %1/%2"_q.arg(_wavePos + 1).arg(n));
				return true;
			}
		}
		// All rows in stale wave queue became invalid — cleanly exit wave mode!
		_waveQueue.clear();
		_waveActive = false;
		clearDockLoading(true);
		return false;
	}

	void startLocalTrack(const MusicTrack &t, double startSec, bool preserveFadeOut = false) {
		if (startSec <= 0.01 && _pendingPartySeekSec > 0.5) {
			startSec = _pendingPartySeekSec;
			_pendingPartySeekSec = 0.0;
			if (t.durationSec > 5 && startSec >= double(t.durationSec - 2)) {
				startSec = 0.0;
			}
		}
		// Switch mode BEFORE pausing Telegram player so Telegram's pause update never steals _mode back!
		_mode = Mode::LocalEq;
		_tgPlaying = false;
		::Media::Player::instance()->pause(AudioMsgId::Type::Song);
		_currentLocalTrack = t;
		if (!preserveFadeOut) {
			_fadingOutAudio.reset();
			_pendingCrossfadeFadeIn = false;
		}
		_localAudio.reset();
		_localPlaying = false;
		_crossfadeTriggered = false;
		_preloadedNetworkKey.clear();
		_startOffsetSec = std::max(0.0, startSec);
		_currentPosSec = _startOffsetSec;
		if (_hero) _hero->setTrackMeta(t.title, t.artist, SourceBadge(t.source), SourceColor(t.source));
		if (!t.coverUrl.isEmpty()) fetchHeroCover(t.coverUrl);
		else autoLookupCoverForPlayingTrack(t.artist, t.title);
		if (_stack && _stack->currentIndex() == 7) {
			fetchLyricsInline(t.artist, t.title, t.album, t.durationSec, false);
		}

		++_playGen;
		const uint64 gen = _playGen;
		const auto eqSnap = Current().eq;
		const auto eqKey = EqConfigFingerprint(eqSnap);
		const auto path = t.localPath;

		auto launchPrepared = [this, t, preserveFadeOut](PreparedPlayback &&prep) {
			_totalDurSec = prep.totalDurationSec;
			_spectrum = std::move(prep.spectrum);
			_localAudio = ::Media::Audio::Current().createTrack();
			_localAudio->fillFromData(std::move(prep.wavBytes));
			const double masterVol = Core::App().settings().songVolume();
			const bool doingFadeIn = preserveFadeOut && _fadingOutAudio && _crossfadeDurationSec > 0.2;
			_localAudio->playOnce(doingFadeIn ? std::min(masterVol, 0.01) : masterVol);
			if (doingFadeIn) {
				_crossfadeClock.restart();
				_pendingCrossfadeFadeIn = false;
			}
			_playClock.restart();
			_localPlaying = true;
			_posLbl->setText(FormatSec(int(std::floor(_startOffsetSec))));
			_durLbl->setText(FormatSec(int(std::round(_totalDurSec))));
			if (_totalDurSec > 0.2) {
				_seekBar->setProgress(_startOffsetSec / _totalDurSec);
			}
			clearDockLoading(false);
			setQualityBadge(prep.qualityLabel);
			updateDockNowPlaying(t.title, t.artist, true);
			publishExternalPlayback(true);
		};

		// 0 ms Gapless / Crossfade fast-path: use pre-rendered DSP buffer if it matches exact path & EQ!
		if (startSec <= 0.01 && _preRenderedPrep.ok && _preRenderedPath == path && _preRenderedEqKey == eqKey) {
			auto ready = std::move(_preRenderedPrep);
			_preRenderedPrep = PreparedPlayback{};
			_preRenderedPath.clear();
			_preRenderedEqKey.clear();
			launchPrepared(std::move(ready));
			return;
		}

		setDockLoading(t.artist.isEmpty() ? t.title : (t.artist + u" — "_q + t.title), u"DSP"_q);
		const auto weak = QPointer<MusicHubWidget>(this);
		crl::async([=] {
			auto prep = RenderTrackForPlayback(path, eqSnap, startSec);
			crl::on_main([=, prep = std::move(prep)]() mutable {
				if (!weak || weak->_playGen != gen) return;
				if (!prep.ok) {
					if (path.startsWith(MusicCacheDir())) {
						(void)QFile::remove(path);
					}
					weak->_fadingOutAudio.reset();
					weak->_pendingCrossfadeFadeIn = false;
					weak->clearDockLoading(true);
					ShowToast(u"Could not decode audio stream (cache cleared)."_q);
					return;
				}
				weak->_totalDurSec = prep.totalDurationSec;
				weak->_spectrum = std::move(prep.spectrum);
				weak->_localAudio = ::Media::Audio::Current().createTrack();
				weak->_localAudio->fillFromData(std::move(prep.wavBytes));
				const double masterVol = Core::App().settings().songVolume();
				const bool doingFadeIn = preserveFadeOut && weak->_fadingOutAudio && weak->_crossfadeDurationSec > 0.2;
				weak->_localAudio->playOnce(doingFadeIn ? std::min(masterVol, 0.01) : masterVol);
				if (doingFadeIn) {
					weak->_crossfadeClock.restart();
					weak->_pendingCrossfadeFadeIn = false;
				}
				weak->_playClock.restart();
				weak->_localPlaying = true;
				weak->_posLbl->setText(FormatSec(int(std::floor(weak->_startOffsetSec))));
				weak->_durLbl->setText(FormatSec(int(std::round(weak->_totalDurSec))));
				if (weak->_totalDurSec > 0.2) {
					weak->_seekBar->setProgress(weak->_startOffsetSec / weak->_totalDurSec);
				}
				weak->clearDockLoading(false);
				weak->setQualityBadge(prep.qualityLabel);
				weak->updateDockNowPlaying(t.title, t.artist, true);
				weak->publishExternalPlayback(true);
			});
		});
	}

	void togglePlayPause() {
		if (_mode == Mode::TelegramLive) {
			::Media::Player::instance()->playPause(AudioMsgId::Type::Song);
			syncFromTelegramPlayer();
			return;
		}
		if (_localPlaying) {
			_fadingOutAudio.reset();
			_localAudio.reset();
			_localPlaying = false;
			updateDockNowPlaying(_currentLocalTrack.title, _currentLocalTrack.artist, false);
			publishExternalPlayback(true);
		} else if (!_currentLocalTrack.localPath.isEmpty()) {
			startLocalTrack(_currentLocalTrack, _currentPosSec);
		} else {
			playSelectedRow();
		}
	}

	bool isPlayableMainRow(int r) const {
		if (r < 0 || r >= int(_rows.size())) return false;
		const auto k = _rows[r].kind;
		return k != UnifiedRow::Kind::ApiArtist
			&& k != UnifiedRow::Kind::ApiAlbum
			&& k != UnifiedRow::Kind::ApiPlaylist;
	}

	bool stepMainList(int delta) {
		if (!_trackList || _trackList->count() <= 0 || _rows.empty()) return false;
		const int n = std::min(_trackList->count(), int(_rows.size()));
		int cur = _trackList->currentRow();
		if (cur < 0 || cur >= n) cur = (_lastMainRow >= 0 && _lastMainRow < n) ? _lastMainRow : (delta >= 0 ? -1 : 0);
		for (int step = 1; step <= n; ++step) {
			const int nextRow = (cur + delta * step + n * 4) % n;
			if (isPlayableMainRow(nextRow)) {
				_trackList->setCurrentRow(nextRow);
				playSelectedRow();
				return true;
			}
		}
		return false;
	}

	bool stepPlaylist(int delta) {
		if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size()) || !_plTracksList) return false;
		const auto &pl = Current().playlists[_selectedPlaylist];
		const int n = int(pl.tracks.size());
		if (n <= 0) return false;
		int cur = _plTracksList->currentRow();
		if (cur < 0 || cur >= n) cur = (_lastPlRow >= 0 && _lastPlRow < n) ? _lastPlRow : 0;
		const int nextRow = (cur + delta + n) % n;
		_plTracksList->setCurrentRow(nextRow);
		playSelectedPlaylistTrack();
		return true;
	}

	bool stepArtistList(int delta) {
		if (!_artistTracksList || _artistTopTracks.empty()) return false;
		const int n = int(_artistTopTracks.size());
		int cur = _artistTracksList->currentRow();
		if (cur < 0 || cur >= n) cur = (_lastArtistRow >= 0 && _lastArtistRow < n) ? _lastArtistRow : 0;
		const int nextRow = (cur + delta + n) % n;
		_artistTracksList->setCurrentRow(nextRow);
		_lastArtistRow = nextRow;
		_playbackOrigin = PlaybackOrigin::Artist;
		playCatalogTrackSmart(_artistTopTracks[nextRow]);
		return true;
	}

	void playNext() {
		if (_waveManager.isRadioActive() && _waveManager.hasNext()) {
			if (!_activeCanonical.title.isEmpty() && _totalDurSec > 20.0 && _currentPosSec < _totalDurSec * 0.5) {
				LocalMusicStateDb::Instance().recordSkip(_activeCanonical.artists, _activeCanonical.title);
			}
			if (const auto *nxt = _waveManager.advance()) {
				resolveAndPlayCanonicalTrack(nxt->meta, false);
				refillWaveQueueIfNeeded();
				updateSidebarQueueInfo();
				return;
			}
		}
		if (_waveActive && !_waveQueue.empty()) {
			if (advanceWave(1)) return;
		}
		if (_playbackOrigin == PlaybackOrigin::Playlist && stepPlaylist(1)) return;
		if (_playbackOrigin == PlaybackOrigin::Artist && stepArtistList(1)) return;
		if (_playbackOrigin == PlaybackOrigin::MainList && _trackList && _trackList->count() > 1 && stepMainList(1)) return;
		if (_mode == Mode::TelegramLive && ::Media::Player::instance()->next(AudioMsgId::Type::Song)) return;
		if (stepMainList(1)) return;
		if (stepPlaylist(1)) return;
	}

	void playPrevious() {
		if (_waveActive && !_waveQueue.empty()) {
			if (advanceWave(-1)) return;
		}
		if (_playbackOrigin == PlaybackOrigin::Playlist && stepPlaylist(-1)) return;
		if (_playbackOrigin == PlaybackOrigin::Artist && stepArtistList(-1)) return;
		if (_playbackOrigin == PlaybackOrigin::MainList && _trackList && _trackList->count() > 1 && stepMainList(-1)) return;
		if (_mode == Mode::TelegramLive && ::Media::Player::instance()->previous(AudioMsgId::Type::Song)) return;
		if (stepMainList(-1)) return;
		if (stepPlaylist(-1)) return;
	}

	[[nodiscard]] QNetworkAccessManager *coverNetForUrl(const QString &url) {
		if (_proxyMgr && _proxyMgr->hasWorkingProxy()) {
			const auto m = _proxyMgr->mode();
			const bool maybeBlocked = url.contains(u"sndcdn.com"_q, Qt::CaseInsensitive)
				|| url.contains(u"ytimg.com"_q, Qt::CaseInsensitive)
				|| url.contains(u"googleusercontent.com"_q, Qt::CaseInsensitive)
				|| url.contains(u"scdn.co"_q, Qt::CaseInsensitive);
			if (m == u"always"_q || (m == u"custom"_q && maybeBlocked)) {
				_proxyMgr->applyTo(_proxyNet);
				return _proxyNet;
			}
		}
		return _net;
	}

	[[nodiscard]] SavedAudioMeta makeSavedMeta(const MusicTrack &t, bool useHeroCover) const {
		SavedAudioMeta m;
		m.title = t.title;
		m.artist = t.artist;
		m.coverUrl = t.coverUrl;
		m.coverPath = t.coverPath;
		m.durationSec = t.durationSec;
		if (useHeroCover && _hero && !_hero->cover().isNull()) {
			m.coverImage = _hero->cover();
		}
		return m;
	}

	[[nodiscard]] SavedAudioMeta makeSavedMeta(const CatalogTrackRef &ct) const {
		SavedAudioMeta m;
		m.title = ct.title;
		m.artist = ct.artist;
		m.coverUrl = ct.coverUrl;
		m.durationSec = ct.durationSec;
		return m;
	}

	void sendActiveTrackToSaved(base::weak_ptr<Data::Thread> targetThread = nullptr) {
		if (_mode == Mode::TelegramLive) {
			const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
			if (const auto doc = cur.audio()) {
				ForwardTelegramTrackToSaved(cur.contextId(), doc, targetThread);
				return;
			}
		}
		if (!_currentLocalTrack.localPath.isEmpty() && QFileInfo::exists(_currentLocalTrack.localPath)) {
			auto meta = makeSavedMeta(_currentLocalTrack, true);
			auto *mgr = coverNetForUrl(meta.coverUrl);
			SendAudioToTelegramSaved(_currentLocalTrack.localPath, std::move(meta), mgr, targetThread);
			return;
		}
		sendSelectedRowToSaved(targetThread);
	}

	void sendActiveTrackToChat() {
		const auto weak = QPointer<MusicHubWidget>(this);
		Xogram::UiTools::PickRecipientInWindow(this, u"Отправить трек в чат…"_q, [weak](not_null<Data::Thread*> thread) {
			if (weak) weak->sendActiveTrackToSaved(base::make_weak(thread));
		});
	}

	void sendSelectedRowToChat() {
		const int r = _trackList ? _trackList->currentRow() : -1;
		if (r < 0 || r >= int(_rows.size())) return;
		const auto weak = QPointer<MusicHubWidget>(this);
		Xogram::UiTools::PickRecipientInWindow(this, u"Отправить трек в чат…"_q, [weak, r](not_null<Data::Thread*> thread) {
			if (!weak || !weak->_trackList) return;
			weak->_trackList->setCurrentRow(r);
			weak->sendSelectedRowToSaved(base::make_weak(thread));
		});
	}

	void sendMusicTrackToThread(const MusicTrack &t, base::weak_ptr<Data::Thread> targetThread) {
		const QString existing = resolveExistingCachedPath(t);
		if (!existing.isEmpty()) {
			const bool isPlayingThis = (_currentLocalTrack.localPath == existing);
			auto meta = makeSavedMeta(t, isPlayingThis);
			auto *mgr = coverNetForUrl(meta.coverUrl);
			SendAudioToTelegramSaved(existing, std::move(meta), mgr, targetThread);
			return;
		}
		CatalogTrackRef ct;
		ct.source = t.source;
		ct.id = t.providerTrackId.isEmpty() ? t.id : t.providerTrackId;
		ct.title = t.title;
		ct.artist = t.artist;
		ct.artistId = t.artistId;
		ct.album = t.album;
		ct.durationSec = t.durationSec;
		ct.coverUrl = t.coverUrl;
		ct.externalUrl = t.externalUrl;
		auto meta = makeSavedMeta(t, false);
		const auto weak = QPointer<MusicHubWidget>(this);
		if (t.source == TrackSource::SoundCloud && !ct.id.isEmpty() && !ServiceToken(u"soundcloud"_q).isEmpty()) {
			resolveAndCacheSoundCloud(ct, 0, [weak, meta, targetThread](const QString &cachedPath) {
				auto *mgr = weak ? weak->coverNetForUrl(meta.coverUrl) : nullptr;
				SendAudioToTelegramSaved(cachedPath, meta, mgr, targetThread);
			});
			return;
		}
		if (t.source == TrackSource::YandexMusic && !ct.id.isEmpty() && !ServiceToken(u"yandex"_q).isEmpty()) {
			resolveAndCacheYandex(ct, 0, [weak, meta, targetThread](const QString &cachedPath) {
				auto *mgr = weak ? weak->coverNetForUrl(meta.coverUrl) : nullptr;
				SendAudioToTelegramSaved(cachedPath, meta, mgr, targetThread);
			});
			return;
		}
		if (t.source == TrackSource::Audius && !ct.id.isEmpty()) {
			resolveAndCacheAudius(ct, 0, [weak, meta, targetThread](const QString &cachedPath) {
				auto *mgr = weak ? weak->coverNetForUrl(meta.coverUrl) : nullptr;
				SendAudioToTelegramSaved(cachedPath, meta, mgr, targetThread);
			});
			return;
		}
		if (Current().ytDlpEnabled && !_ytDlpPath.isEmpty()) {
			const auto cm = trackToCanonical(t);
			ShowToast(u"⚡ Загружаем трек перед отправкой…"_q);
			resolveAndCacheViaYtDlp(cm, 0, /*preloadOnly=*/true, [weak, meta, targetThread](const QString &cachedPath) {
				auto *mgr = weak ? weak->coverNetForUrl(meta.coverUrl) : nullptr;
				SendAudioToTelegramSaved(cachedPath, meta, mgr, targetThread);
			}, [] {
				ShowToast(u"Не удалось загрузить трек для отправки."_q);
			});
			return;
		}
		ShowToast(u"Сначала включи трек, чтобы загрузить его перед отправкой."_q);
	}

	void sendSelectedRowToSaved(base::weak_ptr<Data::Thread> targetThread = nullptr) {
		const int r = _trackList->currentRow();
		if (r < 0 || r >= int(_rows.size())) return;
		const auto &row = _rows[r];
		if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
			const auto &tg = _tgTracks[row.index];
			if (tg.doc) ForwardTelegramTrackToSaved(tg.fullId, tg.doc, targetThread);
		} else if (row.kind == UnifiedRow::Kind::Liked && row.index >= 0 && row.index < int(Current().likedTracks.size())) {
			sendMusicTrackToThread(Current().likedTracks[row.index], targetThread);
		} else if (row.kind == UnifiedRow::Kind::Vk && row.index >= 0 && row.index < int(Current().vkLibrary.size())) {
			sendMusicTrackToThread(Current().vkLibrary[row.index], targetThread);
		} else if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
			const auto meta = makeSavedMeta(_scTracks[row.index]);
			const auto weak = QPointer<MusicHubWidget>(this);
			resolveAndCacheSoundCloud(_scTracks[row.index], 0, [weak, meta, targetThread](const QString &cachedPath) {
				auto *mgr = weak ? weak->coverNetForUrl(meta.coverUrl) : nullptr;
				SendAudioToTelegramSaved(cachedPath, meta, mgr, targetThread);
			});
		} else if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
			const auto meta = makeSavedMeta(_ymTracks[row.index]);
			const auto weak = QPointer<MusicHubWidget>(this);
			resolveAndCacheYandex(_ymTracks[row.index], 0, [weak, meta, targetThread](const QString &cachedPath) {
				auto *mgr = weak ? weak->coverNetForUrl(meta.coverUrl) : nullptr;
				SendAudioToTelegramSaved(cachedPath, meta, mgr, targetThread);
			});
		} else if (row.kind == UnifiedRow::Kind::Audius && row.index < int(_audiusTracks.size())) {
			const auto meta = makeSavedMeta(_audiusTracks[row.index]);
			const auto weak = QPointer<MusicHubWidget>(this);
			resolveAndCacheAudius(_audiusTracks[row.index], 0, [weak, meta, targetThread](const QString &cachedPath) {
				auto *mgr = weak ? weak->coverNetForUrl(meta.coverUrl) : nullptr;
				SendAudioToTelegramSaved(cachedPath, meta, mgr, targetThread);
			});
		} else if (row.kind == UnifiedRow::Kind::Local && row.index < int(Current().library.size())) {
			const auto &t = Current().library[row.index];
			if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath)) {
				const bool isPlayingThis = (_currentLocalTrack.localPath == t.localPath);
				auto meta = makeSavedMeta(t, isPlayingThis);
				auto *mgr = coverNetForUrl(meta.coverUrl);
				SendAudioToTelegramSaved(t.localPath, std::move(meta), mgr, targetThread);
			}
		} else {
			const auto mt = musicTrackForRow(r);
			if (!mt.title.isEmpty()) sendMusicTrackToThread(mt, targetThread);
		}
	}

	void saveHdCoverForTrack(const MusicTrack &t, bool useHeroFallback) {
		const QImage fallback = (useHeroFallback && _hero && !_hero->cover().isNull())
			? _hero->cover()
			: QImage();
		SaveHdCoverWithDialog(
			this,
			coverNetForUrl(t.coverUrl),
			t.artist,
			t.title,
			t.coverUrl,
			t.coverPath,
			fallback);
	}

	void saveHdCoverForRow(int r) {
		if (r < 0 || r >= int(_rows.size())) return;
		const auto mt = musicTrackForRow(r);
		const bool isPlaying = !mt.localPath.isEmpty() && mt.localPath == _currentLocalTrack.localPath;
		saveHdCoverForTrack(mt, isPlaying);
	}

	[[nodiscard]] CanonicalTrackMeta trackToCanonical(const MusicTrack &t) const {
		CanonicalTrackMeta cm;
		cm.title = t.title;
		if (!t.artist.trimmed().isEmpty()) {
			cm.artists = SplitCollabArtists({ t.artist });
			if (cm.artists.isEmpty()) cm.artists << t.artist.trimmed();
		}
		cm.album = t.album;
		cm.durationMs = t.durationSec * 1000;
		cm.coverUrl = t.coverUrl;
		cm.externalId = t.providerTrackId.isEmpty() ? t.id : t.providerTrackId;
		switch (t.source) {
		case TrackSource::SoundCloud: cm.provider = u"soundcloud"_q; break;
		case TrackSource::YandexMusic: cm.provider = u"yandex"_q; break;
		case TrackSource::Spotify: cm.provider = u"spotify"_q; break;
		case TrackSource::VkMusic: cm.provider = u"vk"_q; break;
		case TrackSource::YouTube: cm.provider = u"youtube"_q; break;
		case TrackSource::Audius: cm.provider = u"audius"_q; break;
		default: cm.provider = u"local"_q; break;
		}
		return cm;
	}

	void openAlternativeVersionDialog(const MusicTrack &t) {
		if (_ytDlpPath.isEmpty()) {
			ShowToast(u"yt-dlp не найден — установите yt-dlp для выбора альтернативных версий."_q);
			return;
		}
		const auto meta = trackToCanonical(t);
		const QString initialQ = CleanTrackSearchQuery(t.artist, t.title);
		const QString startQuery = initialQ.isEmpty()
			? (t.artist.isEmpty() ? t.title : (t.artist + u" - "_q + t.title))
			: initialQ;

		auto *dlg = new QDialog(this);
		dlg->setAttribute(Qt::WA_DeleteOnClose);
		dlg->setWindowTitle(u"Другой вариант трека (yt-dlp) — %1"_q.arg(t.title));
		dlg->resize(620, 460);
		dlg->setStyleSheet(
			u"QDialog { background: #101218; color: #f4f5f7; }"
			"QLineEdit { background: rgba(255,255,255,0.06); border: 1px solid rgba(255,255,255,0.14); border-radius: 10px; padding: 8px 12px; color: #f4f5f7; font-size: 13px; }"
			"QPushButton { background: rgba(255,255,255,0.09); border: 1px solid rgba(255,255,255,0.14); border-radius: 9px; padding: 7px 14px; color: #f4f5f7; font-weight: 700; }"
			"QPushButton:hover { background: rgba(255,255,255,0.16); }"
			"QListWidget { background: rgba(255,255,255,0.03); border: 1px solid rgba(255,255,255,0.10); border-radius: 10px; color: #f4f5f7; padding: 4px; }"
			"QListWidget::item { padding: 8px 10px; border-radius: 8px; }"
			"QListWidget::item:selected { background: rgba(99,102,241,0.34); }"_q);

		auto *lay = new QVBoxLayout(dlg);
		lay->setContentsMargins(16, 14, 16, 14);
		lay->setSpacing(10);

		auto *hdr = new QLabel(
			u"Выберите нужный вариант для «%1» — он заменит кэш этого трека и сразу заиграет:"_q
				.arg(t.artist.isEmpty() ? t.title : (t.artist + u" — "_q + t.title)),
			dlg);
		hdr->setWordWrap(true);
		hdr->setStyleSheet(u"font-size: 13px; font-weight: 700; color: #e2e8f0;"_q);
		lay->addWidget(hdr);

		auto *searchRow = new QHBoxLayout();
		auto *qEdit = new QLineEdit(startQuery, dlg);
		qEdit->setPlaceholderText(u"Уточнить запрос (например: Artist Title original)..."_q);
		auto *goBtn = new QPushButton(u"🔍 Найти"_q, dlg);
		searchRow->addWidget(qEdit, 1);
		searchRow->addWidget(goBtn);
		lay->addLayout(searchRow);

		auto *statusLbl = new QLabel(u"Ищем кандидатов на YouTube и SoundCloud…"_q, dlg);
		statusLbl->setStyleSheet(u"font-size: 12px; color: #94a3b8;"_q);
		lay->addWidget(statusLbl);

		auto *list = new QListWidget(dlg);
		lay->addWidget(list, 1);

		auto *btnRow = new QHBoxLayout();
		auto *pickBtn = new QPushButton(u"▶ Выбрать и заменить кэш"_q, dlg);
		pickBtn->setEnabled(false);
		auto *cancelBtn = new QPushButton(u"Закрыть"_q, dlg);
		btnRow->addStretch(1);
		btnRow->addWidget(pickBtn);
		btnRow->addWidget(cancelBtn);
		lay->addLayout(btnRow);

		auto candidates = std::make_shared<std::vector<YtDlpAltCandidate>>();
		const auto weakHub = QPointer<MusicHubWidget>(this);
		const auto weakDlg = QPointer<QDialog>(dlg);

		auto runSearch = [=] {
			if (!weakHub || !weakDlg) return;
			const QString q = qEdit->text().trimmed();
			if (q.isEmpty()) return;
			list->clear();
			candidates->clear();
			pickBtn->setEnabled(false);
			statusLbl->setText(u"⚡ Ищем варианты для «%1» (YouTube + SoundCloud)…"_q.arg(q));
			ProbeYtDlpAlternativesAsync(dlg, weakHub->_ytDlpPath, weakHub->_proxyMgr, q, [=](std::vector<YtDlpAltCandidate> found) {
				if (!weakDlg) return;
				*candidates = std::move(found);
				list->clear();
				if (candidates->empty()) {
					statusLbl->setText(u"Ничего не найдено — попробуйте упростить запрос выше."_q);
					return;
				}
				statusLbl->setText(u"Найдено %1 вариантов — выберите нужный двойным кликом или кнопкой ниже:"_q.arg(candidates->size()));
				for (const auto &c : *candidates) {
					const QString dur = (c.durationSec > 0) ? FormatSec(c.durationSec) : u"--:--"_q;
					const QString up = c.uploader.isEmpty() ? QString() : (u"  ·  "_q + c.uploader);
					auto *it = new QListWidgetItem(u"[%1]  %2  (%3)%4"_q.arg(c.sourceTag, c.title, dur, up), list);
					it->setToolTip(c.url);
				}
				list->setCurrentRow(0);
				pickBtn->setEnabled(true);
			});
		};

		auto applySelected = [=] {
			if (!weakHub || !weakDlg) return;
			const int row = list->currentRow();
			if (row < 0 || row >= int(candidates->size())) return;
			const auto chosen = (*candidates)[row];
			statusLbl->setText(u"⬇ Скачиваем выбранный вариант (%1)…"_q.arg(chosen.sourceTag));
			pickBtn->setEnabled(false);
			goBtn->setEnabled(false);
			const uint64 sGen = ++weakHub->_streamGen;
			DownloadYtDlpExactUrlAsync(
				weakHub.data(),
				weakHub->_ytDlpPath,
				weakHub->_proxyMgr,
				meta,
				chosen.url,
				[weakHub, weakDlg, t, sGen](const QString &cachedPath) {
					if (weakDlg) weakDlg->accept();
					if (!weakHub || weakHub->_streamGen != sGen) return;
					MusicTrack updated = t;
					updated.localPath = cachedPath;
					if (IsTrackLiked(t.artist, t.title) && Current().cacheLikedTracksOffline) {
						const QString offDir = MusicOfflineLikesDir();
						(void)QDir().mkpath(offDir);
						const QString ext = QFileInfo(cachedPath).suffix().isEmpty() ? u"m4a"_q : QFileInfo(cachedPath).suffix();
						const QString offPath = QDir(offDir).filePath(SanitizeFileName(t.artist + u"_"_q + t.title).left(80) + u"."_q + ext);
						(void)QFile::remove(offPath);
						if (QFile::copy(cachedPath, offPath)) {
							SetLikedTrackOfflinePath(t.artist, t.title, offPath);
							updated.localPath = offPath;
						}
					}
					weakHub->_preRenderedPath.clear();
					weakHub->_preRenderedPrep = PreparedPlayback{};
					ShowToast(u"✓ Вариант трека обновлён и закэширован!"_q);
					weakHub->startLocalTrack(updated, 0.0);
				},
				[weakDlg, statusLbl, pickBtn, goBtn] {
					if (!weakDlg) return;
					statusLbl->setText(u"Не удалось скачать этот вариант — попробуйте другой из списка."_q);
					pickBtn->setEnabled(true);
					goBtn->setEnabled(true);
				},
				&weakHub->_ytDlpProc);
		};

		connect(goBtn, &QPushButton::clicked, dlg, runSearch);
		connect(qEdit, &QLineEdit::returnPressed, dlg, runSearch);
		connect(pickBtn, &QPushButton::clicked, dlg, applySelected);
		connect(list, &QListWidget::itemDoubleClicked, dlg, [=](QListWidgetItem *) { applySelected(); });
		connect(cancelBtn, &QPushButton::clicked, dlg, &QDialog::reject);

		dlg->show();
		runSearch();
	}

	void showActiveTrackContextMenu(const QPoint &globalPos) {
		MusicTrack active = _currentLocalTrack;
		if (_mode == Mode::TelegramLive) {
			const auto cur = ::Media::Player::instance()->current(AudioMsgId::Type::Song);
			if (const auto doc = cur.audio()) {
				if (const auto song = doc->song()) {
					active.title = song->title;
					active.artist = song->performer;
				}
				active.durationSec = int(doc->duration() / 1000);
				active.source = TrackSource::TelegramProfile;
			}
		}
		if (active.title.isEmpty() && active.artist.isEmpty()) return;

		QMenu menu(this);
		menu.addAction(u"🖼  Сохранить обложку (HD)…"_q, this, [=] {
			saveHdCoverForTrack(active, true);
		});
		if (_mode != Mode::TelegramLive && active.source != TrackSource::LocalFile) {
			menu.addAction(u"🔄  Другой вариант (yt-dlp)…"_q, this, [=] {
				openAlternativeVersionDialog(active);
			});
		}
		menu.addSeparator();
		menu.addAction(u"★  Переслать в Избранное"_q, this, [=] { sendActiveTrackToSaved(); });
		menu.addAction(u"✈  Отправить трек в чат…"_q, this, [=] { sendActiveTrackToChat(); });
		menu.addAction(u"🎧  Комната с друзьями…"_q, this, [=] { startListeningPartyFromTrack(active); });
		menu.addAction(u"📜  Караоке и текст песни"_q, this, [=] { openLyricsForSelectedOrCurrent(); });
		menu.exec(globalPos);
	}

	void showPlaylistTrackContextMenu(const QPoint &pos) {
		if (!_plTracksList || _selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
		const auto idx = _plTracksList->indexAt(pos);
		if (!idx.isValid()) return;
		_plTracksList->setCurrentIndex(idx);
		const int row = idx.row();
		auto &pl = Current().playlists[_selectedPlaylist];
		if (row < 0 || row >= int(pl.tracks.size())) return;
		const MusicTrack t = pl.tracks[row];
		const bool liked = !t.title.isEmpty() && IsTrackLiked(t.artist, t.title);

		QMenu menu(this);
		menu.addAction(u"▶  Воспроизвести"_q, this, [=] { playSelectedPlaylistTrack(); });
		menu.addAction(liked ? u"💔  Убрать из Любимых"_q : u"♥  Добавить в Любимые"_q, this, [=] {
			const bool nowLiked = ToggleLikeTrack(t);
			ShowToast(nowLiked ? u"♥ Добавлено в Любимые"_q : u"Убрано из Любимых"_q);
			if (_plTracksList) _plTracksList->viewport()->update();
		});
		menu.addSeparator();
		menu.addAction(u"🖼  Сохранить обложку (HD)…"_q, this, [=] {
			saveHdCoverForTrack(t, _currentLocalTrack.title == t.title && _currentLocalTrack.artist == t.artist);
		});
		if (t.source != TrackSource::LocalFile) {
			menu.addAction(u"🔄  Другой вариант (yt-dlp)…"_q, this, [=] {
				openAlternativeVersionDialog(t);
			});
		}
		menu.addSeparator();
		menu.addAction(u"★  Переслать в Избранное"_q, this, [=] {
			sendMusicTrackToThread(t, nullptr);
		});
		menu.addAction(u"✈  Отправить трек в чат…"_q, this, [=] {
			const auto weak = QPointer<MusicHubWidget>(this);
			Xogram::UiTools::PickRecipientInWindow(this, u"Отправить трек в чат…"_q, [weak, t](not_null<Data::Thread*> thread) {
				if (weak) weak->sendMusicTrackToThread(t, base::make_weak(thread));
			});
		});
		menu.addAction(u"🎧  Комната с друзьями…"_q, this, [=] {
			startListeningPartyFromTrack(t);
		});
		menu.addSeparator();
		menu.addAction(u"🗑  Убрать из плейлиста"_q, this, [=] {
			if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) return;
			auto &curPl = Current().playlists[_selectedPlaylist];
			if (row >= 0 && row < int(curPl.tracks.size())) {
				curPl.tracks.erase(curPl.tracks.begin() + row);
				Save();
				refreshPlaylistTracks();
				refreshPlaylists();
			}
		});
		menu.exec(_plTracksList->viewport()->mapToGlobal(pos));
	}

	[[nodiscard]] QString resolveExistingCachedPath(const MusicTrack &t) const {
		if (!t.localPath.isEmpty() && QFileInfo::exists(t.localPath) && QFileInfo(t.localPath).size() > 4096) {
			return t.localPath;
		}
		if (const auto *liked = FindLikedTrack(t.artist, t.title)) {
			if (!liked->localPath.isEmpty() && QFileInfo::exists(liked->localPath) && QFileInfo(liked->localPath).size() > 4096) {
				return liked->localPath;
			}
		}
		const QString cacheDir = MusicCacheDir();
		const QString pid = t.providerTrackId.isEmpty() ? t.id : t.providerTrackId;
		if (!pid.isEmpty()) {
			const QString safeId = SanitizeFileName(pid);
			if (t.source == TrackSource::SoundCloud) {
				for (const auto &ext : { u".ogg"_q, u".m4a"_q, u".mp3"_q, u".audio"_q }) {
					const QString p = QDir(cacheDir).filePath(u"sc_%1%2"_q.arg(safeId, ext));
					if (QFileInfo::exists(p) && QFileInfo(p).size() > 8192) return p;
				}
			} else if (t.source == TrackSource::YandexMusic) {
				const QString p = QDir(cacheDir).filePath(u"ym_%1.mp3"_q.arg(safeId));
				if (QFileInfo::exists(p) && QFileInfo(p).size() > 4096) return p;
			} else if (t.source == TrackSource::Audius) {
				const QString p = QDir(cacheDir).filePath(u"au_%1.mp3"_q.arg(safeId));
				if (QFileInfo::exists(p) && QFileInfo(p).size() > 8192) return p;
			}
		}
		const auto cm = trackToCanonical(t);
		if (const auto binding = LocalMusicStateDb::Instance().getBinding(CanonicalCacheKey(cm))) {
			if (!binding->localPath.isEmpty() && QFileInfo::exists(binding->localPath) && QFileInfo(binding->localPath).size() > 4096) {
				return binding->localPath;
			}
		}
		return QString();
	}

	bool peekUpcomingTrack(MusicTrack &outTrack, CanonicalTrackMeta *outCanon = nullptr) const {
		if (_waveManager.isRadioActive()) {
			if (const auto *nxt = _waveManager.peekNext()) {
				outTrack = MusicTrack{};
				outTrack.title = nxt->meta.title;
				outTrack.artist = nxt->meta.artists.join(u", "_q);
				outTrack.album = nxt->meta.album;
				outTrack.coverUrl = nxt->meta.coverUrl;
				outTrack.durationSec = nxt->meta.durationMs / 1000;
				outTrack.providerTrackId = nxt->meta.externalId;
				outTrack.source = TrackSource::YouTube;
				if (outCanon) *outCanon = nxt->meta;
				return !outTrack.title.isEmpty();
			}
			return false;
		}
		if (_waveActive && !_waveQueue.empty()) {
			const int n = int(_waveQueue.size());
			const int nxtIdx = (_wavePos + 1 + n) % n;
			const auto &row = _waveQueue[nxtIdx];
			if (row.kind == UnifiedRow::Kind::Liked && row.index >= 0 && row.index < int(Current().likedTracks.size())) {
				outTrack = Current().likedTracks[row.index];
			} else if (row.kind == UnifiedRow::Kind::Vk && row.index >= 0 && row.index < int(Current().vkLibrary.size())) {
				outTrack = Current().vkLibrary[row.index];
			} else if (row.kind == UnifiedRow::Kind::SoundCloud && row.index >= 0 && row.index < int(_scTracks.size())) {
				outTrack = catalogToMusicTrack(_scTracks[row.index]);
			} else if (row.kind == UnifiedRow::Kind::Yandex && row.index >= 0 && row.index < int(_ymTracks.size())) {
				outTrack = catalogToMusicTrack(_ymTracks[row.index]);
			} else if (row.kind == UnifiedRow::Kind::Audius && row.index >= 0 && row.index < int(_audiusTracks.size())) {
				outTrack = catalogToMusicTrack(_audiusTracks[row.index]);
			} else if (row.kind == UnifiedRow::Kind::Local && row.index >= 0 && row.index < int(Current().library.size())) {
				outTrack = Current().library[row.index];
			} else {
				return false;
			}
			if (outCanon) *outCanon = trackToCanonical(outTrack);
			return !outTrack.title.isEmpty();
		}
		if (_playbackOrigin == PlaybackOrigin::Playlist
			&& _selectedPlaylist >= 0 && _selectedPlaylist < int(Current().playlists.size()) && _plTracksList) {
			const auto &pl = Current().playlists[_selectedPlaylist];
			const int n = int(pl.tracks.size());
			if (n <= 1) return false;
			int cur = _plTracksList->currentRow();
			if (cur < 0 || cur >= n) cur = (_lastPlRow >= 0 && _lastPlRow < n) ? _lastPlRow : 0;
			outTrack = pl.tracks[(cur + 1) % n];
			if (outCanon) *outCanon = trackToCanonical(outTrack);
			return !outTrack.title.isEmpty();
		}
		if (_playbackOrigin == PlaybackOrigin::Artist && _artistTracksList && _artistTopTracks.size() > 1) {
			const int n = int(_artistTopTracks.size());
			int cur = _artistTracksList->currentRow();
			if (cur < 0 || cur >= n) cur = (_lastArtistRow >= 0 && _lastArtistRow < n) ? _lastArtistRow : 0;
			outTrack = catalogToMusicTrack(_artistTopTracks[(cur + 1) % n]);
			if (outCanon) *outCanon = trackToCanonical(outTrack);
			return !outTrack.title.isEmpty();
		}
		if (_playbackOrigin == PlaybackOrigin::MainList && _trackList && _trackList->count() > 1 && !_rows.empty()) {
			const int n = std::min(_trackList->count(), int(_rows.size()));
			int cur = _trackList->currentRow();
			if (cur < 0 || cur >= n) cur = (_lastMainRow >= 0 && _lastMainRow < n) ? _lastMainRow : 0;
			for (int step = 1; step < n; ++step) {
				const int nxtRow = (cur + step) % n;
				if (isPlayableMainRow(nxtRow) && _rows[nxtRow].kind != UnifiedRow::Kind::Telegram) {
					outTrack = musicTrackForRow(nxtRow);
					if (outCanon) *outCanon = trackToCanonical(outTrack);
					return !outTrack.title.isEmpty();
				}
			}
		}
		return false;
	}

	void scheduleBackgroundPreRender(const QString &localPath) {
		if (localPath.isEmpty() || !QFileInfo::exists(localPath)) return;
		const auto eqSnap = Current().eq;
		const auto eqKey = EqConfigFingerprint(eqSnap);
		if (_preRenderedPath == localPath && _preRenderedEqKey == eqKey && _preRenderedPrep.ok) {
			return;
		}
		if (_preRenderingPath == localPath && _preRenderingEqKey == eqKey) {
			return;
		}
		_preRenderingPath = localPath;
		_preRenderingEqKey = eqKey;
		const uint64 prGen = ++_preRenderGen;
		const auto weak = QPointer<MusicHubWidget>(this);
		crl::async([=] {
			auto prep = RenderTrackForPlayback(localPath, eqSnap, 0.0);
			crl::on_main([=, prep = std::move(prep)]() mutable {
				if (!weak || weak->_preRenderGen != prGen) return;
				weak->_preRenderingPath.clear();
				weak->_preRenderingEqKey.clear();
				if (prep.ok) {
					weak->_preRenderedPath = localPath;
					weak->_preRenderedEqKey = eqKey;
					weak->_preRenderedPrep = std::move(prep);
				}
			});
		});
	}

	void maybePreloadUpcomingTrack(double posSec, double durSec) {
		if (!Current().preloadNextTrack || durSec < 8.0) return;
		const double remaining = durSec - posSec;
		// Wait until at least 2.5s of playback (avoid spamming yt-dlp while user skips rapidly)
		if (posSec < 2.5 && remaining > 22.0) return;

		MusicTrack nxt;
		CanonicalTrackMeta cm;
		if (!peekUpcomingTrack(nxt, &cm)) return;

		// Stage B: if already cached on disk, pre-render DSP buffer when approaching end (0 ms gapless/crossfade!)
		const QString cached = resolveExistingCachedPath(nxt);
		if (!cached.isEmpty()) {
			const double preRenderLead = std::max(14.0, double(Current().crossfadeSec) + 7.0);
			if (remaining <= preRenderLead) {
				scheduleBackgroundPreRender(cached);
			}
			return;
		}

		// Stage A: background network/cache pre-fetch (deduplicated per track key)
		const QString netKey = CanonicalCacheKey(cm);
		if (netKey.isEmpty() || _preloadedNetworkKey == netKey) return;
		_preloadedNetworkKey = netKey;

		const auto weak = QPointer<MusicHubWidget>(this);
		CatalogTrackRef ct;
		ct.source = nxt.source;
		ct.id = nxt.providerTrackId.isEmpty() ? nxt.id : nxt.providerTrackId;
		ct.title = nxt.title;
		ct.artist = nxt.artist;
		ct.artistId = nxt.artistId;
		ct.album = nxt.album;
		ct.durationSec = nxt.durationSec;
		ct.coverUrl = nxt.coverUrl;
		ct.externalUrl = nxt.externalUrl;

		if (nxt.source == TrackSource::SoundCloud && !ct.id.isEmpty() && !ServiceToken(u"soundcloud"_q).isEmpty()) {
			resolveAndCacheSoundCloud(ct, 0, [weak](const QString &p) {
				if (weak) weak->scheduleBackgroundPreRender(p);
			}, [] {});
		} else if (nxt.source == TrackSource::YandexMusic && !ct.id.isEmpty() && !ServiceToken(u"yandex"_q).isEmpty()) {
			resolveAndCacheYandex(ct, 0, [weak](const QString &p) {
				if (weak) weak->scheduleBackgroundPreRender(p);
			});
		} else if (nxt.source == TrackSource::Audius && !ct.id.isEmpty()) {
			resolveAndCacheAudius(ct, 0, [weak](const QString &p) {
				if (weak) weak->scheduleBackgroundPreRender(p);
			});
		} else if (Current().ytDlpEnabled && !_ytDlpPath.isEmpty()) {
			resolveAndCacheViaYtDlp(cm, 0, /*preloadOnly=*/true, [weak](const QString &p) {
				if (weak) weak->scheduleBackgroundPreRender(p);
			}, [] {});
		}
	}

	bool tryCrossfadeToUpcoming() {
		const int cfSec = Current().crossfadeSec;
		if (cfSec <= 0 || !_localAudio) return false;
		MusicTrack nxt;
		CanonicalTrackMeta cm;
		if (!peekUpcomingTrack(nxt, &cm)) return false;
		const QString cachedPath = resolveExistingCachedPath(nxt);
		if (cachedPath.isEmpty()) return false;

		// Advance queue pointer to match upcoming track cleanly!
		if (_waveManager.isRadioActive() && _waveManager.hasNext()) {
			if (const auto *adv = _waveManager.advance()) {
				_activeCanonical = adv->meta;
				refillWaveQueueIfNeeded();
				updateSidebarQueueInfo();
			}
		} else if (_waveActive && !_waveQueue.empty()) {
			const int n = int(_waveQueue.size());
			_wavePos = (_wavePos + 1 + n) % n;
			updateSidebarQueueInfo();
		} else if (_playbackOrigin == PlaybackOrigin::Playlist
			&& _selectedPlaylist >= 0 && _selectedPlaylist < int(Current().playlists.size()) && _plTracksList) {
			const int n = int(Current().playlists[_selectedPlaylist].tracks.size());
			int cur = _plTracksList->currentRow();
			if (cur < 0 || cur >= n) cur = (_lastPlRow >= 0 && _lastPlRow < n) ? _lastPlRow : 0;
			const int nextRow = (cur + 1) % n;
			_plTracksList->setCurrentRow(nextRow);
			_lastPlRow = nextRow;
		} else if (_playbackOrigin == PlaybackOrigin::Artist && _artistTracksList && !_artistTopTracks.empty()) {
			const int n = int(_artistTopTracks.size());
			int cur = _artistTracksList->currentRow();
			if (cur < 0 || cur >= n) cur = (_lastArtistRow >= 0 && _lastArtistRow < n) ? _lastArtistRow : 0;
			const int nextRow = (cur + 1) % n;
			_artistTracksList->setCurrentRow(nextRow);
			_lastArtistRow = nextRow;
		} else if (_playbackOrigin == PlaybackOrigin::MainList && _trackList && !_rows.empty()) {
			const int n = std::min(_trackList->count(), int(_rows.size()));
			int cur = _trackList->currentRow();
			if (cur < 0 || cur >= n) cur = (_lastMainRow >= 0 && _lastMainRow < n) ? _lastMainRow : 0;
			for (int step = 1; step < n; ++step) {
				const int nextRow = (cur + step) % n;
				if (isPlayableMainRow(nextRow) && _rows[nextRow].kind != UnifiedRow::Kind::Telegram) {
					_trackList->setCurrentRow(nextRow);
					_lastMainRow = nextRow;
					break;
				}
			}
		}

		// Hand active OpenAL deck over to _fadingOutAudio and start next track with equal-power fade-in!
		_fadingOutAudio = std::move(_localAudio);
		_crossfadeDurationSec = double(cfSec);
		_crossfadeClock.restart();
		_pendingCrossfadeFadeIn = true;
		nxt.localPath = cachedPath;
		startLocalTrack(nxt, 0.0, /*preserveFadeOut=*/true);
		return true;
	}

	void addTrackToChosenPlaylist(MusicTrack mt) {
		if (Current().playlists.empty()) {
			MusicPlaylist pl;
			pl.id = u"pl_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
			pl.name = u"Favorites"_q;
			Current().playlists.push_back(std::move(pl));
		}
		QStringList names;
		for (const auto &p : Current().playlists) names << p.name;
		bool ok = false;
		const auto chosen = QInputDialog::getItem(this, u"Add to Playlist"_q, u"Playlist:"_q, names, 0, false, &ok);
		if (!ok) return;
		const int pi = names.indexOf(chosen);
		if (pi < 0) return;
		Current().playlists[pi].tracks.push_back(std::move(mt));
		Save();
		refreshPlaylists();
		ShowToast(u"Added to "_q + chosen);
	}

	void addCatalogTrackToPlaylist(const CatalogTrackRef &ct) {
		addTrackToChosenPlaylist(catalogToMusicTrack(ct));
	}

	void addSelectedRowToPlaylist() {
		const int r = _trackList->currentRow();
		if (r < 0 || r >= int(_rows.size())) return;
		const auto &row = _rows[r];
		if (row.kind == UnifiedRow::Kind::Telegram && row.index < int(_tgTracks.size())) {
			const auto &tg = _tgTracks[row.index];
			MusicTrack mt;
			mt.id = u"tg_%1"_q.arg(tg.fullId.msg.bare); mt.title = tg.title; mt.artist = tg.artist;
			mt.durationSec = tg.durationSec; mt.source = TrackSource::TelegramProfile;
			addTrackToChosenPlaylist(std::move(mt));
		} else if (row.kind == UnifiedRow::Kind::Vk && row.index < int(Current().vkLibrary.size())) {
			addTrackToChosenPlaylist(Current().vkLibrary[row.index]);
		} else if (row.kind == UnifiedRow::Kind::ApiTrack && row.index < int(_apiResult.merged.size())) {
			const auto &t = _apiResult.merged[row.index];
			MusicTrack mt;
			mt.id = t.externalId; mt.providerTrackId = t.externalId;
			mt.title = t.title; mt.artist = t.artists.join(u", "_q);
			mt.album = t.album; mt.durationSec = t.durationMs / 1000;
			mt.coverUrl = t.coverUrl; mt.externalUrl = t.previewUrl;
			mt.source = TrackSource::WebLink;
			addTrackToChosenPlaylist(std::move(mt));
		} else if (row.kind == UnifiedRow::Kind::SoundCloud && row.index < int(_scTracks.size())) {
			addCatalogTrackToPlaylist(_scTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Yandex && row.index < int(_ymTracks.size())) {
			addCatalogTrackToPlaylist(_ymTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Audius && row.index < int(_audiusTracks.size())) {
			addCatalogTrackToPlaylist(_audiusTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Catalog && row.index < int(_catalogTracks.size())) {
			addCatalogTrackToPlaylist(_catalogTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Liked && row.index >= 0 && row.index < int(Current().likedTracks.size())) {
			addTrackToChosenPlaylist(Current().likedTracks[row.index]);
		} else if (row.kind == UnifiedRow::Kind::Local && row.index < int(Current().library.size())) {
			addTrackToChosenPlaylist(Current().library[row.index]);
		}
	}

	void onTick() {
		// NEVER early-return when hidden: playback completion, preloading, and wave/radio
		// auto-advance MUST keep running seamlessly in the background after closing the window!
		const bool uiVisible = _windowOpen && isVisible();

		auto driveVisualFx = [&](const std::array<float, 24> &spec, bool hasAudio) {
			if (!uiVisible) return;
			float bass = _hero ? _hero->bassPulse() : 0.0f;
			if (hasAudio && (!(_homeSection && _homeSection->isVisible()))) {
				float b = 0.0f;
				for (int i = 0; i < 5; ++i) b += spec[i];
				bass = b / 5.0f;
			}
			if (_rootCanvas) _rootCanvas->stepAmbient(_uiAnimPhase, bass);
			if (_dockBar) _dockBar->stepFx(_uiAnimPhase, bass);
			if (_playVecBtn) _playVecBtn->setBassPulse(bass);
			if (_topBarPreview && _topBarPreview->isVisible()) {
				_topBarPreview->setLiveData(_uiAnimPhase, spec, hasAudio, _hero ? _hero->ambientColor() : QColor());
			}
		};

		if (uiVisible) {
			const auto &spd = Current().theme.animSpeed;
			const double step = (spd == u"off"_q) ? 0.0
				: (spd == u"calm"_q ? 0.05 : (spd == u"energetic"_q ? 0.22 : 0.12));
			_uiAnimPhase += step;
			if (_dockLoading) updateDockLoadingFrame();
			for (auto *b : _animButtons) b->stepAnimation();
			if (_homeSection && _homeSection->isVisible()) {
				for (auto *c : _vibeCards) c->stepAnimation();
			}
			if (_trackDelegate) {
				_trackDelegate->setAnimPhase(_uiAnimPhase);
			}
		}

		if (_mode == Mode::TelegramLive) {
			if (!_tgPlaying) {
				if (uiVisible && _hero && _homeSection && _homeSection->isVisible()) {
					_hero->stepIdle();
				}
				std::array<float, 24> emptySpec{};
				driveVisualFx(emptySpec, false);
				return;
			}
			const auto liveSpec = CurrentLiveSpectrum();
			if (uiVisible) {
				if (_hero && _homeSection && _homeSection->isVisible()) {
					_hero->setSpectrum(liveSpec, true);
				}
				if (_trackList) _trackList->viewport()->update();
				driveVisualFx(liveSpec, true);
			}
			const auto st = ::Media::Player::instance()->getState(AudioMsgId::Type::Song);
			if (st.length > 0 && st.frequency > 0) {
				const double pos = double(st.position) / double(st.frequency);
				const double dur = double(st.length) / double(st.frequency);
				maybePreloadUpcomingTrack(pos, dur);
				if (uiVisible && _stack && _stack->currentIndex() == 7) {
					updateKaraokeHighlight(pos);
				}
			}
			return;
		}
		if (!_localPlaying) {
			if (uiVisible && _hero && _homeSection && _homeSection->isVisible()) {
				_hero->stepIdle();
			}
			std::array<float, 24> emptySpec{};
			driveVisualFx(emptySpec, false);
			return;
		}
		const double elapsed = _playClock.elapsed() / 1000.0;
		_currentPosSec = _startOffsetSec + elapsed * Current().eq.speedRatio;
		std::array<float, 24> curSpec{};
		if (!_spectrum.empty()) {
			const int idx = std::clamp(int(elapsed * 15.0), 0, int(_spectrum.size()) - 1);
			curSpec = _spectrum[idx];
		}
		// Keep Telegram's top bar timer & progress synced ~4x/sec even when xogram Music is minimized!
		if (gExternalPlayback.active) {
			gExternalPlayback.positionSec = _currentPosSec;
			gExternalPlayback.spectrum = curSpec;
			if (!_extSyncClock.isValid() || _extSyncClock.elapsed() >= 240) {
				_extSyncClock.restart();
				gExternalUpdates.fire({});
			}
		}
		// Step dual-deck equal-power crossfade (cos fade-out on old deck, sin fade-in on new deck!)
		if (_fadingOutAudio && _crossfadeDurationSec > 0.2) {
			const double t = std::clamp(
				(_crossfadeClock.elapsed() / 1000.0) / _crossfadeDurationSec,
				0.0,
				1.0);
			const double masterVol = Core::App().settings().songVolume();
			const double fadeOutVol = masterVol * std::cos(t * kMusicHalfPi);
			const double fadeInVol = masterVol * std::sin(t * kMusicHalfPi);
			_fadingOutAudio->setVolume(std::max(0.0, fadeOutVol));
			if (_localAudio && !_pendingCrossfadeFadeIn) {
				_localAudio->setVolume(std::max(0.005, fadeInVol));
			}
			if (t >= 1.0) {
				_fadingOutAudio.reset();
				if (_localAudio) _localAudio->setVolume(masterVol);
			}
		}

		// Universal next-track pre-buffering (Stage A cache + Stage B background DSP pre-render)
		maybePreloadUpcomingTrack(_currentPosSec, _totalDurSec);

		// Auto-trigger equal-power Crossfade N seconds before track end (when next track is ready!)
		const int cfSec = Current().crossfadeSec;
		if (cfSec > 0 && !_crossfadeTriggered
			&& _totalDurSec > double(cfSec) * 2.0 + 4.0
			&& (_totalDurSec - _currentPosSec) <= double(cfSec)) {
			_crossfadeTriggered = true;
			if (tryCrossfadeToUpcoming()) {
				return;
			}
		}

		if (_totalDurSec > 0.2 && _currentPosSec >= _totalDurSec) {
			_localPlaying = false;
			if (!_activeCanonical.title.isEmpty()) {
				LocalMusicStateDb::Instance().recordCompletion(_activeCanonical.artists, _activeCanonical.title);
			}
			if (_waveManager.isRadioActive() && _waveManager.hasNext()) {
				if (const auto *nxt = _waveManager.advance()) {
					resolveAndPlayCanonicalTrack(nxt->meta, false);
					refillWaveQueueIfNeeded();
					updateSidebarQueueInfo();
				}
			} else if (_waveActive) {
				advanceWave();
			} else {
				playNext();
			}
			return;
		}
		// Skip all UI updates & repaints when window is closed (0% GPU/UI cost in background!)
		if (!uiVisible) return;
		_posLbl->setText(FormatSec(int(std::floor(_currentPosSec))));
		if (_totalDurSec > 0.2) {
			_seekBar->setProgress(_currentPosSec / _totalDurSec);
		}
		if (!_spectrum.empty() && _hero && _homeSection && _homeSection->isVisible()) {
			_hero->setSpectrum(curSpec, true);
		}
		if (_stack && _stack->currentIndex() == 7) {
			updateKaraokeHighlight(_currentPosSec);
		}
		driveVisualFx(curSpec, true);
		if (_trackList) _trackList->viewport()->update();
	}

	void refreshPlaylists() {
		_plList->clear();
		for (const auto &p : Current().playlists) {
			_plList->addItem(u"%1  (%2)"_q.arg(p.name).arg(p.tracks.size()));
		}
		if (_selectedPlaylist >= 0 && _selectedPlaylist < _plList->count()) {
			_plList->setCurrentRow(_selectedPlaylist);
		}
		refreshPlaylistTracks();
	}

	void refreshPlaylistTracks() {
		_plTracksList->clear();
		if (_selectedPlaylist < 0 || _selectedPlaylist >= int(Current().playlists.size())) {
			_plTitleLbl->setText(u"Select or import a playlist"_q);
			return;
		}
		const auto &pl = Current().playlists[_selectedPlaylist];
		_plTitleLbl->setText(u"%1  ·  %2 tracks"_q.arg(pl.name).arg(pl.tracks.size()));
		int prefetched = 0;
		for (const auto &t : pl.tracks) {
			auto *it = new QListWidgetItem(_plTracksList);
			it->setText(u"[%1] %2 — %3"_q.arg(SourceBadge(t.source), t.artist, t.title));
			it->setData(RoleTitle, t.title);
			it->setData(RoleArtist, t.artist);
			it->setData(RoleBadge, SourceBadge(t.source));
			it->setData(RoleBadgeColor, SourceColor(t.source));
			it->setData(RoleDuration, t.durationSec > 0 ? FormatSec(t.durationSec) : QString());
			if (!t.coverUrl.isEmpty()) {
				it->setData(RoleCoverUrl, t.coverUrl);
				if (prefetched < 24) {
					requestCoverArt(t.coverUrl, true);
					++prefetched;
				}
			}
		}
	}

	void syncEqUi() {
		_updating = true;
		const auto &eq = Current().eq;
		_eqEnableCheck->setChecked(eq.enabled);
		const int pi = _eqPresetCombo->findText(eq.presetName);
		if (pi >= 0) _eqPresetCombo->setCurrentIndex(pi);
		_visCombo->setCurrentIndex(int(eq.visualizer));
		for (int i = 0; i < 10; ++i) {
			const int v = int(std::lround(eq.gainsDb[i]));
			_eqSliders[i]->setValue(v);
			_eqValLbls[i]->setText(v > 0 ? u"+%1"_q.arg(v) : QString::number(v));
		}
		_slSpeed->setValue(int(std::lround(eq.speedRatio * 100.0)));
		_slBass->setValue(eq.bassBoost);
		_slRev->setValue(eq.reverbMix);
		_chk8D->setChecked(eq.spatial8D);
		_updating = false;
	}

	RootBackdropCanvas *_rootCanvas = nullptr;
	QBoxLayout *_outerBox = nullptr;
	QFrame *_railFrame = nullptr;
	QBoxLayout *_railLayout = nullptr;
	QWidget *_stageHost = nullptr;
	QVBoxLayout *_stageWrap = nullptr;
	QWidget *_topHeaderWidget = nullptr;
	HeroVisualizerWidget *_hero = nullptr;
	GlassDockBar *_dockBar = nullptr;
	TrackRowDelegate *_trackDelegate = nullptr;
	TopBarPreviewWidget *_topBarPreview = nullptr;
	std::vector<ThemePreviewCard*> _themeCards;
	QCheckBox *_chkSyncXogramTheme = nullptr;
	QCheckBox *_chkDynamicCover = nullptr;
	QCheckBox *_chkCustomAccent = nullptr;
	QPushButton *_btnPickAccent = nullptr;
	QComboBox *_topBarVizCombo = nullptr;
	QComboBox *_heroEffectCombo = nullptr;
	QComboBox *_railPosCombo = nullptr;
	QComboBox *_dockPosCombo = nullptr;
	QComboBox *_dockStyleCombo = nullptr;
	QComboBox *_rowDensityCombo = nullptr;
	QComboBox *_animSpeedCombo = nullptr;
	QCheckBox *_chkShowHero = nullptr;
	QFontComboBox *_fontFamilyCombo = nullptr;
	QSlider *_slFontScale = nullptr;
	QLabel *_lblFontScale = nullptr;
	QSlider *_slTopBarOpacity = nullptr;
	QLabel *_lblTopBarOpacity = nullptr;
	QSlider *_slThemeGlow = nullptr;
	QSlider *_slThemeRadius = nullptr;
	QSlider *_slThemeBlur = nullptr;
	QLabel *_lblThemeGlow = nullptr;
	QLabel *_lblThemeRadius = nullptr;
	QLabel *_lblThemeBlur = nullptr;
	QCheckBox *_chkAmbientParticles = nullptr;
	QCheckBox *_chkBeatPulse = nullptr;
	QCheckBox *_chkHoverShimmer = nullptr;
	std::vector<QPushButton*> _navBtns;
	std::vector<VectorIconButton*> _animButtons;
	std::vector<VibeMosaicCard*> _vibeCards;
	QWidget *_homeSection = nullptr;
	QHBoxLayout *_likedShelfLay = nullptr;
	QString _activeHomeLikesFilter;
	QString _activeHomeFilterLabel;
	QWidget *_searchHeaderRow = nullptr;
	std::vector<QPushButton*> _platformFilterChips;
	QLabel *_recentTitleLbl = nullptr;
	QLabel *_bgStatusLbl = nullptr;
	QLabel *_dockCoverLbl = nullptr;
	QLabel *_dockTitleLbl = nullptr;
	QLabel *_dockArtistLbl = nullptr;
	QLabel *_dockQualityLbl = nullptr;
	VectorIconButton *_dockLikeBtn = nullptr;
	VectorIconButton *_volBtn = nullptr;
	QSlider *_volSlider = nullptr;
	bool _updatingVol = false;
	bool _scAutoFetchTried = false;
	PlaybackOrigin _playbackOrigin = PlaybackOrigin::MainList;
	int _lastMainRow = -1;
	int _lastPlRow = -1;
	int _lastArtistRow = -1;
	bool _dockLoading = false;
	QString _dockLoadingSub;
	QString _dockLoadingBadge;
	int _dockLoadingDots = 3;
	QElapsedTimer _dockLoadAnimClock;
	QElapsedTimer _extSyncClock;
	DocumentData *_loadingPrevTgDoc = nullptr;
	QString _lastShownTitle;
	QString _lastShownArtist;
	QString _lastShownQuality;
	bool _lastShownPlaying = false;
	VectorIconButton *_playVecBtn = nullptr;
	QStackedWidget *_stack = nullptr;
	bool _updating = false;
	bool _windowOpen = true;
	double _uiAnimPhase = 0.0;
	Fn<void()> _onRequestClose;

	// Async Cover Cache (real 44x44 rounded album covers + LRU + disk cache + viewport priority)
	QHash<QString, QPixmap> _coverPixmaps;
	QList<QString> _coverLruOrder;
	QSet<QString> _coverInFlight;
	QList<QString> _coverPending;
	QSet<QString> _coverQueuedSet;
	QSet<QString> _coverFailed;
	std::vector<QImage> _recentMosaicImages;
	QString _lastAutoCoverKey;

	// Discover tab
	QLineEdit *_searchEdit = nullptr;
	QLabel *_statusLbl = nullptr;
	QTimer _searchDebounceTimer;
	QString _searchType = u"all"_q;
	uint64_t _activeSearchGen = 0;
	std::vector<QPushButton*> _searchTypeChips;
	QFrame *_topResultFrame = nullptr;
	QLabel *_topResultTitle = nullptr;
	QLabel *_topResultSub = nullptr;
	QPushButton *_topResultActionBtn = nullptr;
	QPushButton *_explicitPreviewBtn = nullptr;
	CanonicalTrackMeta _lastUnresolvedPreviewTrack;
	CanonicalTrackMeta _activeCanonical;
	MusicApiClient *_api = nullptr;
	ApiSearchResult _apiResult;
	std::vector<ApiArtistCard> _directArtists;
	std::vector<ApiAlbumCard> _directAlbums;
	std::vector<CanonicalTrackMeta> _directLyrics;
	WaveQueueManager _waveManager;
	bool _waveRefillInFlight = false;
	QString _preloadedNextKey;
	int _providerFilter = 0;
	std::vector<QPushButton*> _filterChips;
	std::vector<QPushButton*> _waveChips;
	QListWidget *_trackList = nullptr;
	std::vector<TelegramTrackRef> _tgTracks;
	std::vector<int> _vkMatchedIdx;
	std::vector<CatalogTrackRef> _scTracks;
	std::vector<CatalogTrackRef> _ymTracks;
	std::vector<CatalogTrackRef> _audiusTracks;
	std::vector<CatalogTrackRef> _catalogTracks;
	std::vector<UnifiedRow> _rows;

	// Artist tab
	QLineEdit *_artistSearchEdit = nullptr;
	QLabel *_artistAvatarLbl = nullptr;
	QLabel *_artistNameLbl = nullptr;
	QLabel *_artistStatsLbl = nullptr;
	QListWidget *_artistTracksList = nullptr;
	QString _currentArtistName;
	std::vector<CatalogTrackRef> _artistTopTracks;

	// Wave
	bool _waveActive = false;
	std::vector<UnifiedRow> _waveQueue;
	int _wavePos = -1;

	// Playlists
	QListWidget *_plList = nullptr;
	QLabel *_plTitleLbl = nullptr;
	QListWidget *_plTracksList = nullptr;
	int _selectedPlaylist = -1;

	// EQ
	QCheckBox *_eqEnableCheck = nullptr;
	QComboBox *_eqPresetCombo = nullptr;
	QComboBox *_visCombo = nullptr;
	std::array<QSlider*, 10> _eqSliders{};
	std::array<QLabel*, 10> _eqValLbls{};
	QSlider *_slSpeed = nullptr, *_slRev = nullptr, *_slBass = nullptr;
	QLabel *_lblSpeed = nullptr, *_lblRev = nullptr, *_lblBass = nullptr;
	QCheckBox *_chk8D = nullptr;

	// Services, Smart Rotating Proxy & Embedded Account Webview + Browser Sync + Optional yt-dlp
	QWidget *_servicesHost = nullptr;
	QVBoxLayout *_servicesLay = nullptr;
	QLabel *_proxyStatusLbl = nullptr;

	// Settings & Cache Management tab (page 6, gear icon)
	QWidget *_settingsHost = nullptr;
	bool _updatingSettings = false;
	QTimer _cacheAutoCleanTimer;
	QLabel *_cacheTotalBigLbl = nullptr;
	QLabel *_cacheSummaryLbl = nullptr;
	CacheStorageBar *_cacheStorageBar = nullptr;
	QLabel *_cacheAudioLbl = nullptr;
	QLabel *_cacheCoversLbl = nullptr;
	QLabel *_cacheLikesLbl = nullptr;
	QLabel *_cacheDbLbl = nullptr;
	QLabel *_cacheLastRunLbl = nullptr;
	QCheckBox *_chkAutoClean = nullptr;
	QComboBox *_cmbMaxAudioMb = nullptr;
	QComboBox *_cmbMaxAgeDays = nullptr;
	QComboBox *_cmbMaxCoversMb = nullptr;
	QCheckBox *_chkCleanOnExit = nullptr;
	QCheckBox *_chkProtectLikes = nullptr;
	QComboBox *_cmbAudioQuality = nullptr;
	QComboBox *_cmbCrossfade = nullptr;
	QCheckBox *_chkPreloadNext = nullptr;
	QCheckBox *_chkHdCovers = nullptr;
	QCheckBox *_chkCacheLikesSetting = nullptr;
	QCheckBox *_chkYtDlpSetting = nullptr;
	QComboBox *_browserCombo = nullptr;
	std::vector<BrowserProfileInfo> _detectedBrowsers;
	QNetworkAccessManager *_net = nullptr;
	QNetworkAccessManager *_proxyNet = nullptr;
	MusicProxyManager *_proxyMgr = nullptr;
	QString _ytDlpPath;
	QPointer<QProcess> _ytDlpProc;
	QPointer<QProcess> _preloadProc;
	std::unique_ptr<Webview::Window> _accountWebview;
	QTcpServer *_oauthServer = nullptr;

	// Transport
	QLabel *_posLbl = nullptr;
	QLabel *_durLbl = nullptr;
	ClickSeekBar *_seekBar = nullptr;

	Mode _mode = Mode::TelegramLive;
	bool _tgPlaying = false;
	MusicTrack _currentLocalTrack;
	double _totalDurSec = 0.0;
	double _startOffsetSec = 0.0;
	double _currentPosSec = 0.0;
	bool _localPlaying = false;
	uint64 _playGen = 0;
	uint64 _streamGen = 0;
	uint64 _preRenderGen = 0;
	QString _preloadedNetworkKey;
	QString _preRenderingPath;
	QString _preRenderingEqKey;
	QString _preRenderedPath;
	QString _preRenderedEqKey;
	PreparedPlayback _preRenderedPrep;
	QElapsedTimer _playClock;
	QElapsedTimer _crossfadeClock;
	double _crossfadeDurationSec = 0.0;
	bool _crossfadeTriggered = false;
	bool _pendingCrossfadeFadeIn = false;
	QTimer _tickTimer;
	std::vector<std::array<float, 24>> _spectrum;
	std::unique_ptr<Media::Audio::Track> _localAudio;
	std::unique_ptr<Media::Audio::Track> _fadingOutAudio;

	// Stage 3: Inline Karaoke Lyrics (page 7), Telegram Cloud Sync & Listening Party
	int _tabBeforeLyrics = 0;
	QLabel *_lyricsCoverLbl = nullptr;
	QLabel *_lyricsTitleLbl = nullptr;
	QLabel *_lyricsArtistLbl = nullptr;
	QLabel *_lyricsModeLbl = nullptr;
	QListWidget *_lyricsList = nullptr;
	KaraokeLyricDelegate *_karaokeDelegate = nullptr;
	std::vector<SyncedLyricLine> _syncedLines;
	bool _lyricsIsSynced = false;
	int _activeLyricRow = -1;
	QString _lyricsRawText;
	QString _lyricsTrackKey;
	QLabel *_tgSyncStatusLbl = nullptr;
	QFrame *_partyBanner = nullptr;
	QLabel *_partyLabel = nullptr;
	base::weak_ptr<Data::Thread> _partyThread;
	QString _partyRoomName;
	double _pendingPartySeekSec = 0.0;

	rpl::lifetime _lifetime;
};

// Persistent singleton hub: lives across window open/close so music, EQ, preloading,
// and Wave/Radio auto-advance keep playing seamlessly in the background!
QPointer<MusicHubWidget> gPersistentHub;

// Frameless translucent LayerWidget: ZERO GenericBox #0d0e11 corner bleed and ZERO bottom gray lip!
class MusicLayerWidget final : public Ui::LayerWidget {
public:
	MusicLayerWidget(int initialTab, const QString &importXgplPath)
	: Ui::LayerWidget(nullptr) {
		setAttribute(Qt::WA_TranslucentBackground, true);
		setAttribute(Qt::WA_NoSystemBackground, true);
		setAutoFillBackground(false);

		auto *lay = new QVBoxLayout(this);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(0);

		int targetTab = initialTab;
		if (!gPersistentHub) {
			gShuttingDown = false;
			gPersistentHub = new MusicHubWidget(nullptr, initialTab, importXgplPath);
			if (auto *app = QCoreApplication::instance()) {
				QObject::connect(app, &QCoreApplication::aboutToQuit, [] {
					Shutdown();
				});
			}
		} else {
			if (auto *oldParent = gPersistentHub->parentWidget()) {
				if (auto *oldLay = oldParent->layout()) {
					oldLay->removeWidget(gPersistentHub);
				}
			}
			gPersistentHub->importXgplAndOpen(importXgplPath, targetTab);
			gPersistentHub->openTab(targetTab);
		}
		gPersistentHub->setCloseCallback([this] { closeLayer(); });
		gPersistentHub->setParent(this);
		lay->addWidget(gPersistentHub);
		gPersistentHub->show();
		gPersistentHub->onWindowShown();
	}

	~MusicLayerWidget() override {
		detachHub();
	}

	void parentResized() override {
		if (const auto p = parentWidget()) {
			const int w = std::min(1040, std::max(720, p->width() - 40));
			const int h = std::min(740, std::max(580, p->height() - 40));
			setGeometry((p->width() - w) / 2, (p->height() - h) / 2, w, h);
		}
	}

protected:
	void closeHook() override {
		detachHub();
	}

	void paintEvent(QPaintEvent *) override {
		// Intentionally empty: RootBackdropCanvas draws the rounded frameless surface directly!
	}

private:
	void detachHub() {
		if (gPersistentHub && gPersistentHub->parentWidget() == this) {
			gPersistentHub->setCloseCallback(nullptr);
			gPersistentHub->onWindowHidden();
			if (auto *lay = layout()) {
				lay->removeWidget(gPersistentHub);
			}
			gPersistentHub->hide();
			gPersistentHub->setParent(nullptr);
		}
	}
};

} // namespace

void OpenPlayer(std::shared_ptr<Ui::Show> show, int initialTab, const QString &importXgplPath) {
	if (!show) {
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (!controller) return;
		show = controller->uiShow();
	}
	show->showLayer(
		std::make_unique<MusicLayerWidget>(initialTab, importXgplPath),
		Ui::LayerOption::KeepOther);
}

void FillMessageMenu(
		not_null<Ui::PopupMenu*> menu,
		not_null<HistoryItem*> item) {
	const QString rawText = item->originalText().text;

	// 1) Serverless Listening Party card (#xgparty v1|<base64url>)
	ListeningPartyPayload party;
	if (TryParseListeningPartyMessage(rawText, &party)) {
		Data::Thread *thread = item->topic()
			? static_cast<Data::Thread*>(item->topic())
			: static_cast<Data::Thread*>(item->history().get());
		const auto weakThread = base::make_weak(thread);
		const QString roomName = item->history()->peer->name();
		menu->addAction(u"🎧 Присоединиться к комнате (xogram Music)"_q, [party, weakThread, roomName] {
			OpenPlayer(nullptr, 0);
			if (gPersistentHub) {
				gPersistentHub->joinListeningPartyExternal(party, weakThread, roomName);
			}
		}, &st::menuIconSoundOn);
	}

	const auto media = item->media();
	const auto doc = media ? media->document() : nullptr;
	if (!doc) return;

	const auto origin = Data::FileOriginMessage(item->fullId());
	const auto fname = doc->filename().toLower();

	// 2) Serverless Library Cloud Sync JSON (#xogram_music_sync)
	if (fname.startsWith(u"xogram-music-sync-"_q) || rawText.contains(u"#xogram_music_sync"_q)) {
		menu->addAction(u"☁ Синхронизировать библиотеку (xogram Music)"_q, [=] {
			const auto path = doc->location().name();
			if (!path.isEmpty() && QFileInfo::exists(path)) {
				OpenPlayer(nullptr, 6);
				if (gPersistentHub) {
					gPersistentHub->applyMusicSyncFileExternal(path);
				}
				return;
			}
			doc->save(origin, QString());
			ShowToast(u"Скачиваем файл синхронизации… нажмите ещё раз через секунду."_q);
		}, &st::menuIconSoundOn);
	}

	// 3) Portable playlist (.xgpl)
	if (fname.endsWith(u".xgpl"_q)) {
		menu->addAction(u"🎵 Open xogram Playlist (.xgpl)"_q, [=] {
			const auto path = doc->location().name();
			if (!path.isEmpty() && QFileInfo::exists(path)) {
				OpenPlayer(nullptr, 2, path);
				return;
			}
			doc->save(origin, QString());
			ShowToast(u"Downloading .xgpl playlist… click again in a moment."_q);
		}, &st::menuIconSoundOn);
	}
}

ExternalPlaybackState CurrentExternalPlayback() {
	auto st = gExternalPlayback;
	if (st.active && gPersistentHub) {
		gPersistentHub->refreshLiveExternalSnapshot(st);
	}
	return st;
}

rpl::producer<> ExternalPlaybackUpdates() {
	return gExternalUpdates.events();
}

rpl::producer<> ThemeSettingsUpdates() {
	return gThemeUpdates.events();
}

void ControlExternalTogglePlayPause() {
	if (gPersistentHub) {
		gPersistentHub->controlTogglePlayPause();
	}
}

void ControlExternalNext() {
	if (gPersistentHub) {
		gPersistentHub->controlNext();
	}
}

void ControlExternalPrevious() {
	if (gPersistentHub) {
		gPersistentHub->controlPrevious();
	}
}

void ControlExternalSeek(double progress01) {
	if (gPersistentHub) {
		gPersistentHub->controlSeekFraction(progress01);
	}
}

void ControlExternalStopAndClose() {
	if (gPersistentHub) {
		gPersistentHub->controlStopAndClose();
	} else if (gExternalPlayback.active) {
		gExternalPlayback = ExternalPlaybackState{};
		gExternalUpdates.fire({});
	}
}

void Shutdown() {
	gShuttingDown = true;
	if (gPersistentHub) {
		gPersistentHub->setCloseCallback(nullptr);
		if (auto *p = gPersistentHub->parentWidget()) {
			if (auto *lay = p->layout()) {
				lay->removeWidget(gPersistentHub);
			}
		}
		gPersistentHub->hide();
		gPersistentHub->setParent(nullptr);
		delete gPersistentHub.data();
		gPersistentHub = nullptr;
	}
	gExternalPlayback = ExternalPlaybackState{};
	// Honor "Clear temporary streaming audio cache on exit" if enabled by the user!
	(void)RunAutoCacheCleanup(QString(), true);
}

void OpenStoryTrackPicker(
		QWidget *parent,
		Fn<void(StoryPickedTrack)> onPicked) {
	Init();
	LocalMusicStateDb::Instance().ensureOpen(MusicStateDbPath());

	auto *dlg = new QDialog(parent);
	dlg->setAttribute(Qt::WA_DeleteOnClose, true);
	dlg->setWindowTitle(u"xogram Music — Музыка для сторис"_q);
	dlg->resize(560, 620);
	dlg->setStyleSheet(uR"(
		QDialog { background: #101116; color: #eef0f6; }
		QLineEdit {
			background: #1a1c24; color: #f4f6fb; border: 1px solid #2b2f3d;
			border-radius: 10px; padding: 9px 12px; font-size: 13px;
		}
		QLineEdit:focus { border-color: #6366f1; }
		QListWidget {
			background: #14161d; color: #eef0f6; border: 1px solid #242836;
			border-radius: 12px; padding: 4px; outline: none;
		}
		QListWidget::item {
			padding: 9px 12px; border-radius: 8px; margin: 2px 0;
		}
		QListWidget::item:hover { background: #1e2230; }
		QListWidget::item:selected { background: #2c3150; color: #ffffff; }
		QPushButton {
			background: #1d202b; color: #e2e6f0; border: 1px solid #2e3345;
			border-radius: 9px; padding: 7px 14px; font-weight: 600;
		}
		QPushButton:hover { background: #272b3a; }
		QPushButton:checked { background: #6366f1; border-color: #6366f1; color: #ffffff; }
		QPushButton#PrimaryBtn {
			background: #6366f1; border-color: #6366f1; color: #ffffff; padding: 9px 18px;
		}
		QPushButton#PrimaryBtn:hover { background: #7577f6; }
		QPushButton#PrimaryBtn:disabled { background: #303448; border-color: #303448; color: #8b92a8; }
	)"_q);

	auto *root = new QVBoxLayout(dlg);
	root->setContentsMargins(16, 16, 16, 16);
	root->setSpacing(10);

	auto *titleLbl = new QLabel(u"Выбери трек из xogram Music для сторис"_q, dlg);
	titleLbl->setStyleSheet(u"font-size: 16px; font-weight: 700; color: #f7f8fc;"_q);
	root->addWidget(titleLbl);

	auto *searchRow = new QHBoxLayout();
	searchRow->setSpacing(8);
	auto *searchEdit = new QLineEdit(dlg);
	searchEdit->setPlaceholderText(u"Поиск: Любимые, VK, Яндекс, кэш или любой трек онлайн…"_q);
	auto *onlineBtn = new QPushButton(u"Искать онлайн"_q, dlg);
	searchRow->addWidget(searchEdit, 1);
	searchRow->addWidget(onlineBtn);
	root->addLayout(searchRow);

	auto *tabRow = new QHBoxLayout();
	tabRow->setSpacing(6);
	auto *tabGroup = new QButtonGroup(dlg);
	tabGroup->setExclusive(true);
	struct TabDef { QString label; QString id; };
	const std::vector<TabDef> tabs = {
		{ u"Всё"_q, u"all"_q },
		{ u"❤ Любимые"_q, u"likes"_q },
		{ u"💾 Офлайн"_q, u"offline"_q },
		{ u"🎵 Плейлисты / VK"_q, u"playlists"_q },
	};
	for (int i = 0; i < int(tabs.size()); ++i) {
		auto *b = new QPushButton(tabs[i].label, dlg);
		b->setCheckable(true);
		if (i == 0) b->setChecked(true);
		tabGroup->addButton(b, i);
		tabRow->addWidget(b);
	}
	tabRow->addStretch(1);
	root->addLayout(tabRow);

	auto *list = new QListWidget(dlg);
	list->setAlternatingRowColors(false);
	root->addWidget(list, 1);

	auto *statusLbl = new QLabel(u"Двойной клик или кнопка «Добавить» подставит трек с обложкой прямо в редактор сторис."_q, dlg);
	statusLbl->setStyleSheet(u"color: #9ba3bc; font-size: 12px;"_q);
	statusLbl->setWordWrap(true);
	root->addWidget(statusLbl);

	auto *btnRow = new QHBoxLayout();
	btnRow->setSpacing(8);
	auto *cancelBtn = new QPushButton(u"Отмена"_q, dlg);
	auto *pickBtn = new QPushButton(u"Добавить в сторис"_q, dlg);
	pickBtn->setObjectName(u"PrimaryBtn"_q);
	pickBtn->setEnabled(false);
	btnRow->addStretch(1);
	btnRow->addWidget(cancelBtn);
	btnRow->addWidget(pickBtn);
	root->addLayout(btnRow);

	auto *net = new QNetworkAccessManager(dlg);
	auto *proxyMgr = new MusicProxyManager(dlg);
	proxyMgr->setCachePath(QFileInfo(MusicCacheDir()).absolutePath() + u"/proxy_pool.json"_q);
	proxyMgr->configure(Current().proxyMode, Current().customProxyUrl);
	const QString ytDlpPath = FindMusicToolExecutable(u"yt-dlp"_q);

	struct PickerEntry {
		MusicTrack track;
		QString bucket; // "likes", "offline", "playlists", "online"
		bool hasLocal = false;
	};
	auto localEntries = std::make_shared<std::vector<PickerEntry>>();
	auto onlineEntries = std::make_shared<std::vector<PickerEntry>>();
	auto shownEntries = std::make_shared<std::vector<PickerEntry>>();
	auto activeProc = std::make_shared<QPointer<QProcess>>();

	auto collectLocal = [=]() {
		localEntries->clear();
		QSet<QString> seen;
		auto pushTrack = [&](const MusicTrack &t, const QString &bucket) {
			if (t.title.trimmed().isEmpty()) return;
			const QString key = TrackLikeKey(t.artist, t.title);
			if (seen.contains(key)) return;
			seen.insert(key);
			PickerEntry pe;
			pe.track = t;
			pe.bucket = bucket;
			if (!pe.track.localPath.isEmpty() && QFileInfo::exists(pe.track.localPath)) {
				pe.hasLocal = true;
			} else {
				CanonicalTrackMeta cm;
				cm.title = t.title;
				cm.artists = { t.artist };
				if (const auto b = LocalMusicStateDb::Instance().getBinding(CanonicalCacheKey(cm))) {
					if (!b->localPath.isEmpty() && QFileInfo::exists(b->localPath)) {
						pe.track.localPath = b->localPath;
						pe.hasLocal = true;
					}
				}
			}
			localEntries->push_back(std::move(pe));
		};
		for (const auto &t : Current().likedTracks) pushTrack(t, u"likes"_q);
		for (const auto &t : Current().library) pushTrack(t, u"offline"_q);
		for (const auto &t : Current().vkLibrary) pushTrack(t, u"playlists"_q);
		for (const auto &pl : Current().playlists) {
			for (const auto &t : pl.tracks) pushTrack(t, u"playlists"_q);
		}
	};
	collectLocal();

	auto formatDur = [](int sec) -> QString {
		if (sec <= 0) return QString();
		return u"%1:%2"_q.arg(sec / 60).arg(sec % 60, 2, 10, QLatin1Char('0'));
	};

	auto refreshList = [=]() {
		list->clear();
		shownEntries->clear();
		const int tabIdx = tabGroup->checkedId();
		const QString tabId = (tabIdx >= 0 && tabIdx < int(tabs.size())) ? tabs[tabIdx].id : u"all"_q;
		const QString q = searchEdit->text().trimmed().toLower();

		auto appendMatching = [&](const std::vector<PickerEntry> &src, bool isOnline) {
			for (const auto &pe : src) {
				if (!isOnline) {
					if (tabId == u"likes"_q && pe.bucket != u"likes"_q) continue;
					if (tabId == u"offline"_q && !pe.hasLocal) continue;
					if (tabId == u"playlists"_q && pe.bucket != u"playlists"_q) continue;
				}
				if (!q.isEmpty()) {
					const QString hay = (pe.track.artist + u" "_q + pe.track.title + u" "_q + pe.track.album).toLower();
					if (!hay.contains(q)) continue;
				}
				const QString badge = pe.hasLocal ? u"💾"_q : SourceBadge(pe.track.source);
				const QString dur = formatDur(pe.track.durationSec);
				const QString line = QStringLiteral("[%1] %2 — %3%4")
					.arg(badge,
					     pe.track.artist.isEmpty() ? u"Неизвестный артист"_q : pe.track.artist,
					     pe.track.title,
					     dur.isEmpty() ? QString() : (u"  (" + dur + u")"_q));
				list->addItem(line);
				shownEntries->push_back(pe);
			}
		};

		appendMatching(*localEntries, false);
		appendMatching(*onlineEntries, true);

		if (!q.isEmpty() && !ytDlpPath.isEmpty()) {
			// Always offer direct yt-dlp resolve for arbitrary typed query ("Artist - Title")
			PickerEntry direct;
			const int dash = searchEdit->text().indexOf(QRegularExpression(u"\\s+[-–—]\\s+"_q));
			if (dash > 0) {
				direct.track.artist = searchEdit->text().left(dash).trimmed();
				direct.track.title = searchEdit->text().mid(dash + 3).trimmed();
			} else {
				direct.track.title = searchEdit->text().trimmed();
			}
			direct.track.source = TrackSource::YouTube;
			direct.bucket = u"online"_q;
			list->addItem(u"⚡ Найти и загрузить напрямую: «%1»"_q.arg(searchEdit->text().trimmed()));
			shownEntries->push_back(std::move(direct));
		}

		pickBtn->setEnabled(list->count() > 0 && list->currentRow() >= 0);
		if (list->count() > 0 && list->currentRow() < 0) {
			list->setCurrentRow(0);
			pickBtn->setEnabled(true);
		}
	};

	auto runOnlineSearch = [=]() {
		const QString q = searchEdit->text().trimmed();
		if (q.size() < 2) {
			onlineEntries->clear();
			refreshList();
			return;
		}
		statusLbl->setText(u"🌐 Ищем «%1» онлайн…"_q.arg(q));
		QUrl url(u"https://itunes.apple.com/search"_q);
		QUrlQuery uq;
		uq.addQueryItem(u"term"_q, q);
		uq.addQueryItem(u"media"_q, u"music"_q);
		uq.addQueryItem(u"entity"_q, u"song"_q);
		uq.addQueryItem(u"limit"_q, u"15"_q);
		url.setQuery(uq);
		QNetworkRequest req(url);
		req.setTransferTimeout(6000);
		auto *reply = net->get(req);
		const auto dlgGuard = QPointer<QDialog>(dlg);
		QObject::connect(reply, &QNetworkReply::finished, dlg, [=]() {
			reply->deleteLater();
			if (!dlgGuard) return;
			onlineEntries->clear();
			if (reply->error() == QNetworkReply::NoError) {
				const auto doc = QJsonDocument::fromJson(reply->readAll());
				const auto arr = doc.object().value(u"results"_q).toArray();
				for (const auto &v : arr) {
					const auto o = v.toObject();
					PickerEntry pe;
					pe.track.title = o.value(u"trackName"_q).toString().trimmed();
					pe.track.artist = o.value(u"artistName"_q).toString().trimmed();
					pe.track.album = o.value(u"collectionName"_q).toString().trimmed();
					pe.track.durationSec = o.value(u"trackTimeMillis"_q).toInt(0) / 1000;
					pe.track.coverUrl = o.value(u"artworkUrl100"_q).toString().replace(u"100x100"_q, u"600x600"_q);
					pe.track.source = TrackSource::SoundCloud;
					pe.bucket = u"online"_q;
					if (!pe.track.title.isEmpty()) {
						onlineEntries->push_back(std::move(pe));
					}
				}
				statusLbl->setText(u"Найдено онлайн: %1 · выбери трек для сторис."_q.arg(onlineEntries->size()));
			} else {
				statusLbl->setText(u"Онлайн-каталог недоступен — можно скачать трек напрямую через yt-dlp."_q);
			}
			refreshList();
		});
	};

	auto finishWithFile = [=](const MusicTrack &track, const QString &localPath) {
		const auto dlgGuard = QPointer<QDialog>(dlg);
		auto emitResult = [=](QImage cover) {
			if (dlgGuard) dlgGuard->accept();
			if (onPicked) {
				onPicked(StoryPickedTrack{
					.filePath = localPath,
					.title = track.title,
					.artist = track.artist,
					.cover = std::move(cover),
					.durationSec = track.durationSec,
				});
			}
		};
		if (!track.coverPath.isEmpty() && QFileInfo::exists(track.coverPath)) {
			emitResult(QImage(track.coverPath));
			return;
		}
		if (track.coverUrl.isEmpty()) {
			emitResult(QImage());
			return;
		}
		statusLbl->setText(u"🎨 Загружаем обложку трека…"_q);
		QNetworkRequest req(QUrl(track.coverUrl));
		req.setTransferTimeout(2500);
		auto *reply = net->get(req);
		QObject::connect(reply, &QNetworkReply::finished, dlg, [=]() {
			QImage img;
			if (reply->error() == QNetworkReply::NoError) {
				img.loadFromData(reply->readAll());
			}
			reply->deleteLater();
			emitResult(std::move(img));
		});
	};

	auto acceptSelected = [=]() {
		const int row = list->currentRow();
		if (row < 0 || row >= int(shownEntries->size())) return;
		const auto entry = (*shownEntries)[row];
		if (entry.hasLocal && !entry.track.localPath.isEmpty() && QFileInfo::exists(entry.track.localPath)) {
			finishWithFile(entry.track, entry.track.localPath);
			return;
		}
		if (ytDlpPath.isEmpty()) {
			statusLbl->setText(u"Не найден yt-dlp для скачивания онлайн-трека. Выбери офлайн-трек или установи yt-dlp."_q);
			return;
		}
		pickBtn->setEnabled(false);
		list->setEnabled(false);
		searchEdit->setEnabled(false);
		onlineBtn->setEnabled(false);

		CanonicalTrackMeta meta;
		meta.title = entry.track.title;
		if (!entry.track.artist.isEmpty()) meta.artists = { entry.track.artist };
		meta.durationMs = entry.track.durationSec * 1000;
		meta.coverUrl = entry.track.coverUrl;
		meta.externalId = !entry.track.externalUrl.isEmpty() ? entry.track.externalUrl : entry.track.providerTrackId;
		if (entry.track.source == TrackSource::YouTube) meta.provider = u"ytmusic"_q;
		else if (entry.track.source == TrackSource::SoundCloud) meta.provider = u"soundcloud"_q;
		else if (entry.track.source == TrackSource::VkMusic) meta.provider = u"vk"_q;

		const auto dlgGuard = QPointer<QDialog>(dlg);
		ResolveYtDlpTrackAsync(
			dlg,
			ytDlpPath,
			proxyMgr,
			meta,
			[dlgGuard, statusLbl](const QString &st) {
				if (dlgGuard) statusLbl->setText(st);
			},
			[dlgGuard, entry, finishWithFile](const QString &path) {
				if (!dlgGuard) return;
				finishWithFile(entry.track, path);
			},
			[dlgGuard, statusLbl, pickBtn, list, searchEdit, onlineBtn]() {
				if (!dlgGuard) return;
				statusLbl->setText(u"Не удалось загрузить этот трек — попробуй другой вариант или уточни название."_q);
				pickBtn->setEnabled(true);
				list->setEnabled(true);
				searchEdit->setEnabled(true);
				onlineBtn->setEnabled(true);
			},
			activeProc.get(),
			0);
	};

	QObject::connect(tabGroup, &QButtonGroup::idClicked, dlg, [=](int) { refreshList(); });
	QObject::connect(searchEdit, &QLineEdit::textChanged, dlg, [=](const QString &) { refreshList(); });
	QObject::connect(searchEdit, &QLineEdit::returnPressed, dlg, runOnlineSearch);
	QObject::connect(onlineBtn, &QPushButton::clicked, dlg, runOnlineSearch);
	QObject::connect(list, &QListWidget::currentRowChanged, dlg, [=](int r) { pickBtn->setEnabled(r >= 0); });
	QObject::connect(list, &QListWidget::itemDoubleClicked, dlg, [=](QListWidgetItem *) { acceptSelected(); });
	QObject::connect(pickBtn, &QPushButton::clicked, dlg, acceptSelected);
	QObject::connect(cancelBtn, &QPushButton::clicked, dlg, [=]() {
		if (*activeProc) (*activeProc)->kill();
		dlg->reject();
	});

	refreshList();
	dlg->open();
}

void PaintTopBarVisualization(
		QPainter &p,
		const QRect &rect,
		double progress01,
		bool playing,
		bool loading,
		double phase,
		const std::array<float, 24> &spectrum,
		const QColor &baseBg,
		const QColor &coverAccent) {
	p.save();
	p.setClipRect(rect);
	p.fillRect(rect, baseBg);

	const auto &th = Current().theme;
	if (th.topBarViz == u"off"_q) {
		p.restore();
		return;
	}

	p.setRenderHint(QPainter::Antialiasing, true);
	const SkinColors skin = ResolveSkinColors(th, coverAccent);
	const bool bgIsLight = (ColorLum(baseBg) > 0.48);

	// Ensure vibrant, legible accent contrast on BOTH dark and light Telegram themes!
	QColor c1 = skin.accent.isValid() ? skin.accent : QColor(0x63, 0x66, 0xf1);
	QColor c2 = skin.accent2.isValid() ? skin.accent2 : QColor(0x38, 0xbd, 0xf8);
	if (skin.dynamicCoverColor && coverAccent.isValid()) {
		c1 = MixColor(c1, coverAccent, 0.48);
		c2 = MixColor(c2, coverAccent.lighter(130), 0.45);
	}
	if (bgIsLight && ColorLum(c1) > 0.78) {
		c1 = (ColorLum(c2) < 0.72) ? c2 : QColor(0x4f, 0x46, 0xe5);
	} else if (!bgIsLight && ColorLum(c1) < 0.22) {
		c1 = c1.lighter(175);
	}

	const double opacityScale = std::clamp(th.topBarVizOpacity / 100.0, 0.20, 1.0);
	const double glowScale = std::clamp(skin.glowPct / 100.0, 0.18, 1.0) * opacityScale;
	const double clampedProg = std::clamp(progress01, 0.0, 1.0);
	const double w = double(rect.width());
	const double h = double(rect.height());
	const double progX = rect.left() + w * clampedProg;

	// Compute live bass & average energy (with graceful gentle breathing when paused/loading)
	double avgEnergy = 0.0;
	double bass = 0.0;
	for (int i = 0; i < 24; ++i) {
		const double v = playing ? std::clamp(double(spectrum[i]), 0.0, 1.0) : 0.0;
		avgEnergy += v;
		if (i < 5) bass += v;
	}
	avgEnergy /= 24.0;
	bass /= 5.0;
	if (playing && avgEnergy < 0.03) {
		// Smooth fallback motion when decoder has not emitted FFT frames yet
		avgEnergy = 0.22 + 0.14 * std::sin(phase * 1.4);
		bass = 0.25 + 0.18 * std::sin(phase * 1.9);
	}
	const double beatBoost = skin.beatPulse ? (1.0 + bass * 0.55) : 1.0;

	// 1. Subtle theme-tinted played-progress atmosphere wash (never obscures text!)
	if (clampedProg > 0.002) {
		QLinearGradient wash(rect.left(), 0, progX, 0);
		QColor wa1 = c1; wa1.setAlpha(int((bgIsLight ? 24 : 30) * glowScale));
		QColor wa2 = c2; wa2.setAlpha(int((bgIsLight ? 42 : 52) * glowScale));
		wash.setColorAt(0.0, wa1);
		wash.setColorAt(1.0, wa2);
		p.fillRect(QRectF(rect.left(), rect.top(), progX - rect.left(), h), wash);
	}

	// 2. Stylized live visualizer layer (5 distinct architectures!)
	const QString style = th.topBarViz.isEmpty() ? u"dot_matrix"_q : th.topBarViz;

	if (style == u"dot_matrix"_q) {
		// Nothing / Dotify LED Halftone Matrix synced to live 24-band audio spectrum
		p.setPen(Qt::NoPen);
		const double stepX = 9.0;
		const double stepY = 7.0;
		const int cols = std::max(1, int(w / stepX));
		const int rows = std::max(1, int((h - 4.0) / stepY));
		for (int cx = 0; cx < cols; ++cx) {
			const double x = rect.left() + cx * stepX + 4.5;
			const int band = (cx * 24) / std::max(1, cols);
			double lv = playing ? double(spectrum[band % 24]) : 0.08;
			if (playing && lv < 0.04) {
				lv = 0.18 + 0.22 * (0.5 + 0.5 * std::sin(phase * 1.5 + cx * 0.35));
			}
			const double waveMod = 0.72 + 0.28 * std::sin(phase * 1.3 - cx * 0.28);
			const double colHeight = std::clamp(lv * waveMod * beatBoost, 0.06, 1.0) * double(rows);
			const bool played = (x <= progX);
			const QColor dotCol = MixColor(c1, c2, double(cx) / std::max(1, cols));
			for (int ry = 0; ry < rows; ++ry) {
				const double y = rect.bottom() - 4.5 - ry * stepY;
				const bool lit = (double(ry) + 0.4) <= colHeight;
				if (!lit && !played) continue;
				const double intensity = lit ? std::clamp((colHeight - ry) / std::max(1.0, colHeight), 0.25, 1.0) : 0.14;
				const int alpha = int((lit ? (played ? 145 : 75) : 22) * intensity * glowScale);
				if (alpha <= 4) continue;
				QColor dc = dotCol;
				dc.setAlpha(std::clamp(alpha, 0, 210));
				p.setBrush(dc);
				const double rad = lit ? (1.1 + intensity * 1.15) : 0.85;
				p.drawEllipse(QPointF(x, y), rad, rad);
			}
		}
	} else if (style == u"liquid_wave"_q) {
		// Dual translucent silk aurora ribbons + clean open specular crest (zero vertical side edges!)
		for (int layer = 0; layer < 2; ++layer) {
			QPainterPath wave, crest;
			wave.moveTo(rect.left(), rect.bottom());
			const int pts = 44;
			for (int i = 0; i <= pts; ++i) {
				const double t = double(i) / double(pts);
				const double x = rect.left() + t * w;
				const int bIdx = std::min(23, int(t * 24.0));
				double amp = playing ? double(spectrum[bIdx]) : 0.06;
				if (playing && amp < 0.04) amp = 0.22;
				const double speed = (layer == 0) ? 1.35 : -1.05;
				const double freq = (layer == 0) ? 7.5 : 11.0;
				const double s = 0.5 + 0.5 * std::sin(t * freq + phase * speed + layer * 1.8);
				const double lift = (4.0 + (h * 0.52) * (0.28 + 0.72 * amp) * s * beatBoost) * (layer == 0 ? 1.0 : 0.72);
				const double wy = rect.bottom() - lift;
				wave.lineTo(x, wy);
				if (i == 0) crest.moveTo(x, wy);
				else crest.lineTo(x, wy);
			}
			wave.lineTo(rect.right(), rect.bottom());
			wave.closeSubpath();

			QLinearGradient lg(rect.left(), rect.top(), rect.right(), rect.bottom());
			QColor a = (layer == 0) ? c1 : c2;
			QColor b = (layer == 0) ? c2 : c1;
			a.setAlpha(int((layer == 0 ? 64 : 44) * glowScale));
			b.setAlpha(int((layer == 0 ? 48 : 32) * glowScale));
			lg.setColorAt(0.0, a);
			lg.setColorAt(1.0, b);
			p.setPen(Qt::NoPen);
			p.setBrush(lg);
			p.drawPath(wave);

			// Open specular ridge line along crest of primary wave only
			if (layer == 0) {
				QColor cr = c1.lighter(135);
				cr.setAlpha(int((playing ? 135 : 55) * glowScale));
				p.setPen(QPen(cr, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
				p.setBrush(Qt::NoBrush);
				p.drawPath(crest);
			}
		}
	} else if (style == u"cyber_bars"_q) {
		// Sleek mirrored-hue neon spectrum bars with floating peak caps
		p.setPen(Qt::NoPen);
		const double barW = 3.0;
		const double gap = 3.0;
		const double pitch = barW + gap;
		const int count = std::max(1, int(w / pitch));
		for (int i = 0; i < count; ++i) {
			const double x = rect.left() + i * pitch + 2.0;
			const int bIdx = (i * 24) / std::max(1, count);
			double lv = playing ? double(spectrum[bIdx % 24]) : 0.07;
			if (playing && lv < 0.04) {
				lv = 0.16 + 0.30 * (0.5 + 0.5 * std::sin(phase * 1.9 + i * 0.42));
			}
			const double micro = 0.78 + 0.22 * std::sin(phase * 2.2 + i * 0.65);
			const double bh = std::clamp(lv * micro * beatBoost, 0.06, 1.0) * (h * 0.68);
			const bool played = (x <= progX);
			QColor bc = MixColor(c1, c2, double(i) / std::max(1, count));
			bc.setAlpha(int((played ? 135 : 58) * glowScale));
			p.setBrush(bc);
			p.drawRoundedRect(QRectF(x, rect.bottom() - 2.5 - bh, barW, bh), 1.2, 1.2);

			// Floating neon peak cap
			if (playing && bh > 4.0) {
				QColor cap = bc.lighter(145);
				cap.setAlpha(int((played ? 210 : 105) * glowScale));
				p.setBrush(cap);
				p.drawRoundedRect(QRectF(x, rect.bottom() - 5.0 - bh, barW, 1.6), 0.8, 0.8);
			}
		}
	} else if (style == u"synth_particles"_q) {
		// Drifting luminous bokeh sparks + soft bottom horizon glow
		QLinearGradient hor(0, rect.bottom() - 16, 0, rect.bottom());
		QColor hc = c2; hc.setAlpha(int(55 * glowScale * beatBoost));
		hor.setColorAt(0.0, Qt::transparent);
		hor.setColorAt(1.0, hc);
		p.fillRect(QRectF(rect.left(), rect.bottom() - 16, w, 16), hor);

		p.setPen(Qt::NoPen);
		constexpr int kParticles = 30;
		for (int i = 0; i < kParticles; ++i) {
			const double seed = double(i) * 1.6180339887;
			const double speed = 0.28 + std::fmod(seed * 4.13, 0.58);
			const double baseSlot = (double(i) + 0.5) / double(kParticles);
			const double px = rect.left() + std::fmod(baseSlot * w + phase * 16.0 * speed, std::max(1.0, w));
			const double py = rect.top() + 5.0 + (h - 10.0) * (0.5 + 0.42 * std::sin(phase * 0.75 * speed + seed * 5.0));
			const double sp = playing ? double(spectrum[i % 24]) : 0.12;
			const double rad = (1.3 + std::fmod(seed * 3.7, 2.0)) * (1.0 + sp * 0.9 * (skin.beatPulse ? 1.0 : 0.3));
			const bool played = (px <= progX);
			QColor pc = (i % 2 == 0) ? c1 : c2;
			pc.setAlpha(int((played ? 155 : 85) * glowScale));
			p.setBrush(pc);
			p.drawEllipse(QPointF(px, py), rad, rad);

			// Soft outer bloom on bright sparks
			if (rad > 2.2) {
				pc.setAlpha(int(36 * glowScale));
				p.setBrush(pc);
				p.drawEllipse(QPointF(px, py), rad * 2.4, rad * 2.4);
			}
		}
	} else {
		// minimal_glow: ultra-clean breathing playhead bloom
		QRadialGradient bloom(QPointF(progX, rect.bottom() - 2.0), std::max(60.0, w * 0.14) * beatBoost);
		QColor bc = c1; bc.setAlpha(int((playing ? 95 : 42) * glowScale));
		bloom.setColorAt(0.0, bc);
		bloom.setColorAt(0.55, QColor(c2.red(), c2.green(), c2.blue(), int(24 * glowScale)));
		bloom.setColorAt(1.0, Qt::transparent);
		p.fillRect(rect, bloom);
	}

	// 3. Animated diagonal loading shimmer beam when resolving/buffering a track
	if (loading) {
		const double span = w + 180.0;
		const double beamX = rect.left() + std::fmod(phase * 52.0, span) - 90.0;
		QLinearGradient beam(beamX - 75.0, rect.top(), beamX + 75.0, rect.bottom());
		QColor sc = c1.lighter(145);
		sc.setAlpha(bgIsLight ? 95 : 115);
		beam.setColorAt(0.0, Qt::transparent);
		beam.setColorAt(0.5, sc);
		beam.setColorAt(1.0, Qt::transparent);
		p.fillRect(rect, beam);
	}

	// 4. Stylized gradient bottom progress line + glowing playhead spark
	if (clampedProg > 0.002) {
		const double barH = 2.5;
		QLinearGradient pg(rect.left(), 0, progX, 0);
		pg.setColorAt(0.0, c1);
		pg.setColorAt(1.0, c2.lighter(115));
		p.fillRect(QRectF(rect.left(), rect.bottom() - barH, progX - rect.left(), barH), pg);

		// Playhead spark halo
		QRadialGradient spark(QPointF(progX, rect.bottom() - 1.2), 14.0 * beatBoost);
		QColor sc = c2.lighter(135);
		sc.setAlpha(int((playing ? 185 : 95) * glowScale));
		spark.setColorAt(0.0, sc);
		spark.setColorAt(1.0, Qt::transparent);
		p.setPen(Qt::NoPen);
		p.setBrush(spark);
		p.drawEllipse(QPointF(progX, rect.bottom() - 1.2), 14.0 * beatBoost, 10.0 * beatBoost);
	}

	p.restore();
}

} // namespace Xogram::Music
