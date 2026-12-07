// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtNetwork/QNetworkProxy>

#include <functional>
#include <vector>

class QNetworkAccessManager;

namespace Xogram::Music {

struct VerifiedProxy {
	QString host;
	uint16_t port = 0;
	bool socks5 = false;
	int rttMs = 0;
	qint64 verifiedAtMs = 0;

	[[nodiscard]] QString key() const;
	[[nodiscard]] QString urlString() const;
	[[nodiscard]] QNetworkProxy toQNetworkProxy() const;
};

struct ProxyCandidate {
	QString host;
	uint16_t port = 0;
	bool socks5 = false;
};

// Automatic rotating HTTPS + SOCKS5 proxy pool with parallel health probing & instant failover.
// Used strictly for geo-blocked/slow external music APIs (SoundCloud geo-blocks, Deezer, yt-dlp).
class MusicProxyManager final : public QObject {
public:
	explicit MusicProxyManager(QObject *parent = nullptr);
	~MusicProxyManager() override;

	void setCachePath(const QString &path);
	void configure(const QString &mode, const QString &customUrl);
	[[nodiscard]] QString mode() const { return _mode; }
	[[nodiscard]] QString customUrl() const { return _customUrl; }

	[[nodiscard]] bool hasWorkingProxy() const;
	[[nodiscard]] QNetworkProxy activeProxy() const;
	[[nodiscard]] QString activeProxyUrl() const;
	[[nodiscard]] int healthyCount() const;
	[[nodiscard]] bool isRefreshing() const { return _refreshing; }
	[[nodiscard]] QString statusText() const;

	// Applies active proxy to a QNetworkAccessManager (call whenever active proxy rotates).
	void applyTo(QNetworkAccessManager *mgr) const;

	// Fetches fresh public HTTPS & SOCKS5 proxy lists and probes candidates in parallel.
	void refreshPool(bool force = false);

	// Calls cb(hasWorkingProxy) immediately if ready, or once the first working proxy is verified.
	void ensureReady(std::function<void(bool)> cb);

	// Evicts the currently active proxy on network failure/timeout and promotes next verified proxy.
	// Returns true if another verified proxy is immediately available.
	bool reportActiveFailure();

	void setOnPoolChanged(std::function<void()> cb) { _onPoolChanged = std::move(cb); }

	[[nodiscard]] static QNetworkProxy ParseProxyUrl(const QString &urlStr, bool *ok = nullptr);

private:
	void loadCachedCandidates(std::vector<ProxyCandidate> &out) const;
	void saveHealthyCache() const;
	void pumpProbeBatch();
	void finishRefresh();
	void notifyWaiters(bool ok);

	QNetworkAccessManager *_directNet = nullptr;
	QString _cachePath;
	QString _mode = QStringLiteral("auto");
	QString _customUrl;
	QNetworkProxy _customProxy;
	bool _customProxyValid = false;

	std::vector<VerifiedProxy> _healthy;
	std::vector<ProxyCandidate> _candidates;
	int _candidateIdx = 0;
	int _probesInFlight = 0;
	int _feedsPending = 0;
	bool _refreshing = false;
	qint64 _lastRefreshMs = 0;

	std::vector<std::function<void(bool)>> _waiters;
	std::function<void()> _onPoolChanged;
};

} // namespace Xogram::Music
