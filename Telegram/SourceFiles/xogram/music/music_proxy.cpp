// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/music/music_proxy.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <random>

namespace Xogram::Music {
namespace {

constexpr int kMaxProbesTotal = 180;
constexpr int kMaxConcurrentProbes = 40;
constexpr int kTargetHealthyPool = 8;
constexpr int kProbeTimeoutMs = 3800;
constexpr qint64 kMinRefreshIntervalMs = 20000;

QString CandidateKey(const ProxyCandidate &c) {
	return (c.socks5 ? QStringLiteral("s5:") : QStringLiteral("h:"))
		+ c.host + QLatin1Char(':') + QString::number(c.port);
}

} // namespace

QString VerifiedProxy::key() const {
	return host + QLatin1Char(':') + QString::number(port);
}

QString VerifiedProxy::urlString() const {
	return (socks5 ? QStringLiteral("socks5://") : QStringLiteral("http://"))
		+ host + QLatin1Char(':') + QString::number(port);
}

QNetworkProxy VerifiedProxy::toQNetworkProxy() const {
	return QNetworkProxy(
		socks5 ? QNetworkProxy::Socks5Proxy : QNetworkProxy::HttpProxy,
		host,
		port);
}

MusicProxyManager::MusicProxyManager(QObject *parent)
: QObject(parent)
, _directNet(new QNetworkAccessManager(this)) {
}

MusicProxyManager::~MusicProxyManager() = default;

void MusicProxyManager::setCachePath(const QString &path) {
	_cachePath = path;
}

QNetworkProxy MusicProxyManager::ParseProxyUrl(const QString &urlStr, bool *ok) {
	if (ok) *ok = false;
	QString s = urlStr.trimmed();
	if (s.isEmpty()) return QNetworkProxy(QNetworkProxy::NoProxy);
	if (!s.contains(QStringLiteral("://"))) {
		s = QStringLiteral("http://") + s;
	}
	const QUrl u(s);
	if (!u.isValid() || u.host().isEmpty() || u.port() <= 0 || u.port() > 65535) {
		return QNetworkProxy(QNetworkProxy::NoProxy);
	}
	const QString sch = u.scheme().toLower();
	QNetworkProxy::ProxyType pt = QNetworkProxy::HttpProxy;
	if (sch == QStringLiteral("socks5") || sch == QStringLiteral("socks5h") || sch == QStringLiteral("socks")) {
		pt = QNetworkProxy::Socks5Proxy;
	} else if (sch != QStringLiteral("http") && sch != QStringLiteral("https")) {
		return QNetworkProxy(QNetworkProxy::NoProxy);
	}
	QNetworkProxy px(pt, u.host(), quint16(u.port()));
	if (!u.userName().isEmpty()) px.setUser(u.userName());
	if (!u.password().isEmpty()) px.setPassword(u.password());
	if (ok) *ok = true;
	return px;
}

void MusicProxyManager::configure(const QString &mode, const QString &customUrl) {
	_mode = mode.trimmed().isEmpty() ? QStringLiteral("auto") : mode.trimmed().toLower();
	_customUrl = customUrl.trimmed();
	_customProxy = ParseProxyUrl(_customUrl, &_customProxyValid);
	if (_onPoolChanged) _onPoolChanged();
	if ((_mode == QStringLiteral("auto") || _mode == QStringLiteral("always")) && _healthy.size() < 3) {
		refreshPool(false);
	}
}

bool MusicProxyManager::hasWorkingProxy() const {
	if (_mode == QStringLiteral("off")) return false;
	if (_mode == QStringLiteral("custom")) return _customProxyValid;
	return !_healthy.empty();
}

QNetworkProxy MusicProxyManager::activeProxy() const {
	if (_mode == QStringLiteral("off")) return QNetworkProxy(QNetworkProxy::NoProxy);
	if (_mode == QStringLiteral("custom")) {
		return _customProxyValid ? _customProxy : QNetworkProxy(QNetworkProxy::NoProxy);
	}
	if (!_healthy.empty()) {
		return _healthy.front().toQNetworkProxy();
	}
	return QNetworkProxy(QNetworkProxy::NoProxy);
}

QString MusicProxyManager::activeProxyUrl() const {
	if (_mode == QStringLiteral("off")) return QString();
	if (_mode == QStringLiteral("custom")) {
		return _customProxyValid ? _customUrl : QString();
	}
	if (!_healthy.empty()) {
		return _healthy.front().urlString();
	}
	return QString();
}

int MusicProxyManager::healthyCount() const {
	if (_mode == QStringLiteral("custom")) return _customProxyValid ? 1 : 0;
	if (_mode == QStringLiteral("off")) return 0;
	return int(_healthy.size());
}

QString MusicProxyManager::statusText() const {
	if (_mode == QStringLiteral("off")) {
		return QStringLiteral("○ Прокси отключён (прямое подключение)");
	}
	if (_mode == QStringLiteral("custom")) {
		return _customProxyValid
			? QStringLiteral("● Свой прокси: %1").arg(_customUrl)
			: QStringLiteral("⚠ Свой прокси не задан (укажи http:// или socks5://)");
	}
	if (!_healthy.empty()) {
		const auto &top = _healthy.front();
		return QStringLiteral("● Авто-прокси: %1 %2 (%3 мс) · в пуле: %4%5")
			.arg(top.socks5 ? QStringLiteral("SOCKS5") : QStringLiteral("HTTPS"))
			.arg(top.key())
			.arg(top.rttMs)
			.arg(_healthy.size())
			.arg(_refreshing ? QStringLiteral(" · обновляется…") : QString());
	}
	if (_refreshing) {
		return QStringLiteral("◌ Подбираем быстрый рабочий прокси…");
	}
	return QStringLiteral("○ Пул прокси пуст (нажми «Проверить пул»)");
}

void MusicProxyManager::applyTo(QNetworkAccessManager *mgr) const {
	if (!mgr) return;
	mgr->setProxy(activeProxy());
}

void MusicProxyManager::ensureReady(std::function<void(bool)> cb) {
	if (!cb) return;
	if (_mode == QStringLiteral("off")) {
		cb(false);
		return;
	}
	if (_mode == QStringLiteral("custom")) {
		cb(_customProxyValid);
		return;
	}
	if (!_healthy.empty()) {
		cb(true);
		return;
	}
	_waiters.push_back(std::move(cb));
	if (!_refreshing) {
		refreshPool(true);
	}
}

bool MusicProxyManager::reportActiveFailure() {
	if (_mode == QStringLiteral("custom") || _mode == QStringLiteral("off")) {
		return false;
	}
	if (!_healthy.empty()) {
		_healthy.erase(_healthy.begin());
		saveHealthyCache();
	}
	if (_onPoolChanged) _onPoolChanged();
	if (_healthy.size() < 3 && !_refreshing) {
		refreshPool(true);
	}
	return !_healthy.empty();
}

void MusicProxyManager::loadCachedCandidates(std::vector<ProxyCandidate> &out) const {
	if (_cachePath.isEmpty()) return;
	QFile f(_cachePath);
	if (!f.open(QIODevice::ReadOnly)) return;
	const auto arr = QJsonDocument::fromJson(f.readAll()).array();
	for (const auto &v : arr) {
		const auto o = v.toObject();
		const QString host = o[QStringLiteral("host")].toString().trimmed();
		const int port = o[QStringLiteral("port")].toInt();
		if (!host.isEmpty() && port >= 80 && port <= 65535) {
			out.push_back({ host, uint16_t(port), o[QStringLiteral("socks5")].toBool(false) });
		}
	}
}

void MusicProxyManager::saveHealthyCache() const {
	if (_cachePath.isEmpty()) return;
	QDir().mkpath(QFileInfo(_cachePath).absolutePath());
	QJsonArray arr;
	for (const auto &h : _healthy) {
		QJsonObject o;
		o[QStringLiteral("host")] = h.host;
		o[QStringLiteral("port")] = int(h.port);
		o[QStringLiteral("socks5")] = h.socks5;
		arr.push_back(o);
	}
	QFile f(_cachePath);
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		f.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
		f.close();
	}
}

void MusicProxyManager::refreshPool(bool force) {
	if (_mode == QStringLiteral("off") || _mode == QStringLiteral("custom")) {
		notifyWaiters(hasWorkingProxy());
		return;
	}
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	if (_refreshing) return;
	if (!force && (now - _lastRefreshMs) < kMinRefreshIntervalMs && _healthy.size() >= 3) {
		return;
	}
	_refreshing = true;
	_lastRefreshMs = now;
	_candidates.clear();
	_candidateIdx = 0;
	_probesInFlight = 0;
	if (_onPoolChanged) _onPoolChanged();

	struct FeedSpec {
		const char *url;
		bool defaultSocks5;
		bool isGeonodeJson;
	};
	// Live-verified highest-yield HTTPS + SOCKS5 public proxy feeds (all HTTP 200 directly without VPN!)
	static const std::vector<FeedSpec> kFeeds = {
		{ "https://cdn.jsdelivr.net/gh/monosans/proxy-list@main/proxies/socks5.txt", true, false },
		{ "https://proxylist.geonode.com/api/proxy-list?limit=100&page=1&sort_by=lastChecked&sort_type=desc&protocols=https,socks5", false, true },
		{ "https://api.proxyscrape.com/v4/free-proxy-list/get?request=display_proxies&protocol=http,socks5&proxy_format=protocolipport&format=text&timeout=3500", false, false },
		{ "https://api.proxyscrape.com/v2/?request=displayproxies&protocol=http&timeout=3500&country=all&ssl=yes&anonymity=all", false, false },
	};

	auto seen = std::make_shared<QSet<QString>>();

	// 1. Seed previously working cached proxies FIRST for sub-second warm startup!
	std::vector<ProxyCandidate> cached;
	loadCachedCandidates(cached);
	for (const auto &c : cached) {
		const QString k = CandidateKey(c);
		if (!seen->contains(k)) {
			seen->insert(k);
			_candidates.push_back(c);
		}
	}
	if (!_candidates.empty()) {
		pumpProbeBatch();
	}

	_feedsPending = int(kFeeds.size());
	const auto weak = QPointer<MusicProxyManager>(this);

	for (int fi = 0; fi < int(kFeeds.size()); ++fi) {
		const auto spec = kFeeds[fi];
		QNetworkRequest req((QUrl(QString::fromLatin1(spec.url))));
		req.setTransferTimeout(4500);
		req.setRawHeader("User-Agent", "xogram/1.0");
		req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
		auto *rep = _directNet->get(req);
		connect(rep, &QNetworkReply::finished, this, [weak, rep, fi, spec, seen] {
			rep->deleteLater();
			if (!weak) return;
			if (rep->error() == QNetworkReply::NoError && int(weak->_candidates.size()) < kMaxProbesTotal) {
				const QByteArray raw = rep->readAll();
				std::vector<ProxyCandidate> batch;
				if (spec.isGeonodeJson) {
					for (const auto &v : QJsonDocument::fromJson(raw).object()[QStringLiteral("data")].toArray()) {
						const auto o = v.toObject();
						const QString ip = o[QStringLiteral("ip")].toString().trimmed();
						const int port = o[QStringLiteral("port")].toString().toInt();
						bool s5 = false;
						for (const auto &pv : o[QStringLiteral("protocols")].toArray()) {
							if (pv.toString().compare(QStringLiteral("socks5"), Qt::CaseInsensitive) == 0) s5 = true;
						}
						if (!ip.isEmpty() && port >= 80 && port <= 65535) {
							batch.push_back({ ip, uint16_t(port), s5 });
						}
					}
				} else {
					const auto lines = QString::fromUtf8(raw).split('\n', Qt::SkipEmptyParts);
					batch.reserve(lines.size());
					for (const auto &rawLine : lines) {
						QString s = rawLine.trimmed();
						bool s5 = spec.defaultSocks5;
						if (s.startsWith(QStringLiteral("socks5://"), Qt::CaseInsensitive)) {
							s5 = true; s = s.mid(9);
						} else if (s.startsWith(QStringLiteral("socks4://"), Qt::CaseInsensitive)) {
							continue; // SOCKS4 cannot do hostname resolution cleanly for HTTPS SNI
						} else if (s.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)) {
							s5 = false; s = s.mid(7);
						} else if (s.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)) {
							s5 = false; s = s.mid(8);
						}
						const int colon = s.indexOf(QLatin1Char(':'));
						if (colon <= 6 || colon >= s.size() - 1 || s.size() > 26) continue;
						bool okPort = false;
						const int port = s.mid(colon + 1).toInt(&okPort);
						if (!okPort || port < 80 || port > 65535) continue;
						batch.push_back({ s.left(colon), uint16_t(port), s5 });
					}
				}
				// Take up to 48 candidates per feed (top freshest + shuffled diversity) and interleave
				// right after _candidateIdx so all feeds are probed simultaneously from millisecond 0!
				if (batch.size() > 48) {
					std::mt19937 rng(uint32_t(QDateTime::currentMSecsSinceEpoch() + fi * 131));
					std::shuffle(batch.begin() + 16, batch.end(), rng);
					batch.resize(48);
				}
				std::vector<ProxyCandidate> fresh;
				for (const auto &c : batch) {
					if (int(weak->_candidates.size() + fresh.size()) >= kMaxProbesTotal) break;
					const QString k = CandidateKey(c);
					if (!seen->contains(k)) {
						seen->insert(k);
						fresh.push_back(c);
					}
				}
				if (!fresh.empty()) {
					const int insertPos = std::clamp(weak->_candidateIdx, 0, int(weak->_candidates.size()));
					const int frontTake = std::min<int>(10, int(fresh.size()));
					weak->_candidates.insert(weak->_candidates.begin() + insertPos, fresh.begin(), fresh.begin() + frontTake);
					weak->_candidates.insert(weak->_candidates.end(), fresh.begin() + frontTake, fresh.end());
				}
				// Start probing IMMEDIATELY as soon as the very first feed returns (zero wait for slow feeds!)
				weak->pumpProbeBatch();
			}
			weak->_feedsPending = std::max(0, weak->_feedsPending - 1);
			if (weak->_feedsPending == 0 && weak->_probesInFlight == 0
				&& (int(weak->_healthy.size()) >= kTargetHealthyPool || weak->_candidateIdx >= int(weak->_candidates.size()))) {
				weak->finishRefresh();
			}
		});
	}
}

void MusicProxyManager::pumpProbeBatch() {
	if (int(_healthy.size()) >= kTargetHealthyPool) {
		if (_probesInFlight == 0 && _feedsPending == 0) finishRefresh();
		return;
	}
	while (_probesInFlight < kMaxConcurrentProbes
		&& _candidateIdx < int(_candidates.size())
		&& int(_healthy.size()) < kTargetHealthyPool) {
		const ProxyCandidate cand = _candidates[_candidateIdx++];

		bool dup = false;
		for (const auto &h : _healthy) {
			if (h.host == cand.host && h.port == cand.port && h.socks5 == cand.socks5) {
				dup = true;
				break;
			}
		}
		if (dup) continue;

		++_probesInFlight;
		auto *probeMgr = new QNetworkAccessManager(this);
		probeMgr->setProxy(QNetworkProxy(
			cand.socks5 ? QNetworkProxy::Socks5Proxy : QNetworkProxy::HttpProxy,
			cand.host,
			cand.port));

		// Probing api.deezer.com over HTTPS proves BOTH TLS/CONNECT tunneling AND non-RU exit IP!
		QNetworkRequest req(QUrl(QStringLiteral("https://api.deezer.com/search?q=a&limit=1")));
		req.setTransferTimeout(kProbeTimeoutMs);
		req.setRawHeader("User-Agent", "xogram/1.0");

		auto timer = std::make_shared<QElapsedTimer>();
		timer->start();
		auto *rep = probeMgr->get(req);
		const auto weak = QPointer<MusicProxyManager>(this);

		connect(rep, &QNetworkReply::finished, this, [weak, rep, probeMgr, cand, timer] {
			rep->deleteLater();
			probeMgr->deleteLater();
			if (!weak) return;
			weak->_probesInFlight = std::max(0, weak->_probesInFlight - 1);

			if (rep->error() == QNetworkReply::NoError) {
				const auto obj = QJsonDocument::fromJson(rep->readAll()).object();
				if (!obj[QStringLiteral("data")].toArray().isEmpty()) {
					VerifiedProxy vp;
					vp.host = cand.host;
					vp.port = cand.port;
					vp.socks5 = cand.socks5;
					vp.rttMs = int(timer->elapsed());
					vp.verifiedAtMs = QDateTime::currentMSecsSinceEpoch();
					weak->_healthy.push_back(vp);
					std::sort(weak->_healthy.begin(), weak->_healthy.end(), [](const VerifiedProxy &a, const VerifiedProxy &b) {
						return a.rttMs < b.rttMs;
					});
					weak->saveHealthyCache();
					// Unblock waiting requests IMMEDIATELY on the very first verified proxy!
					weak->notifyWaiters(true);
					if (weak->_onPoolChanged) weak->_onPoolChanged();
				}
			}

			if (int(weak->_healthy.size()) >= kTargetHealthyPool
				|| (weak->_feedsPending == 0 && weak->_candidateIdx >= int(weak->_candidates.size()))) {
				if (weak->_probesInFlight == 0 && weak->_feedsPending == 0) {
					weak->finishRefresh();
				}
			} else {
				weak->pumpProbeBatch();
			}
		});
	}

	if (_probesInFlight == 0 && _feedsPending == 0) {
		finishRefresh();
	}
}

void MusicProxyManager::finishRefresh() {
	_refreshing = false;
	saveHealthyCache();
	notifyWaiters(!_healthy.empty());
	if (_onPoolChanged) _onPoolChanged();
}

void MusicProxyManager::notifyWaiters(bool ok) {
	if (_waiters.empty()) return;
	auto cbs = std::move(_waiters);
	_waiters.clear();
	for (auto &cb : cbs) {
		if (cb) cb(ok);
	}
}

} // namespace Xogram::Music
