// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Xogram::WsBridge {

// Telegram through WebSocket, the way the web version reaches it: a local
// MTProto proxy that carries each connection to kwsN.web.telegram.org and
// falls back to a plain connection to the DC. The idea comes from
// Flowseal/tg-ws-proxy (MIT).

struct Options {
	bool enabled = false;
	bool autoEnable = false; // turns itself on when Telegram stays silent
	QString dcIps = u"2:149.154.167.220, 4:149.154.167.220"_q;
	int port = 0; // chosen once, kept so that the proxy entry stays
	QString secret; // 32 hex characters, chosen once
};

struct Stats {
	bool running = false;
	int port = 0;
	int active = 0;
	int total = 0;
	int viaWebSocket = 0;
	int viaFallback = 0;
	int failed = 0;
	qint64 sent = 0;
	qint64 received = 0;
	QString lastError;
};

[[nodiscard]] const Options &Current();
void Apply(Options options); // saves, starts or stops, sets the proxy
void Start(); // at launch

[[nodiscard]] Stats CurrentStats();
[[nodiscard]] rpl::producer<> StatsChanges();

[[nodiscard]] QString Link(); // tg://proxy?... for other apps

} // namespace Xogram::WsBridge
