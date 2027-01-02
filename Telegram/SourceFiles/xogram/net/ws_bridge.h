// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Xogram::WsBridge {

// Telegram bypass powered by the embedded Flowseal/tg-ws-proxy engine (MIT):
// direct WebSocket with SNI domain fronting, warm connection pools,
// Cloudflare Proxy + HTTP/2 media multiplexing, Cloudflare Workers, Fake TLS,
// and direct TCP fallback. Works identically on Linux and Windows.

struct Options {
	bool enabled = false;
	bool autoEnable = false; // turns itself on when Telegram stays silent
	QString dcIps = u"2:149.154.167.220, 4:149.154.167.220"_q;
	bool cfProxy = true;
	bool cfH2 = true;
	bool cfAutoRefresh = true;
	QString cfUserDomains;
	QString cfWorkerDomains;
	QString fakeTlsDomain;
	bool noSecure = false;
	int poolSize = 4;
	int bufKb = 256;
	bool verbose = false;
	bool firstRunOffered = false;
	int port = 0; // chosen once, kept so that the proxy entry stays
	QString secret; // 32 hex characters, chosen once
};

struct Stats {
	bool running = false;
	int port = 0;
	int pingMs = -1;
	QString route;
	int active = 0;
	int total = 0;
	int viaWebSocket = 0;
	int viaH2 = 0;
	int viaCfProxy = 0;
	int viaFronting = 0;
	int viaFallback = 0;
	int failed = 0;
	int poolHits = 0;
	int poolMisses = 0;
	int cfDomains = 0;
	qint64 sent = 0;
	qint64 received = 0;
	QString lastError;
};

[[nodiscard]] const Options &Current();
void Apply(Options options); // saves, starts or stops, sets the proxy
void Restart(); // restarts proxy with current options
void Start(); // at launch
[[nodiscard]] bool ConsumeFirstRunOffer(); // true once on clean first launch

[[nodiscard]] Stats CurrentStats();
[[nodiscard]] QString CompactStatusText();
[[nodiscard]] rpl::producer<> StatsChanges();
[[nodiscard]] QString Logs();

[[nodiscard]] QString Link(); // tg://proxy?... for other apps

} // namespace Xogram::WsBridge
