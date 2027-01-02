// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/net/ws_bridge.h"

#include "xogram/plugins/xogram_plugins.h"
#include "base/random.h"
#include "base/timer.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "main/main_account.h"
#include "mtproto/facade.h"
#include "mtproto/mtp_instance.h"
#include "mtproto/mtproto_proxy_data.h"
#include "window/window_controller.h"
#include "settings.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>

namespace Xogram::WsBridge {
namespace {

constexpr auto kSilentCheckEach = crl::time(10000);
constexpr auto kSilentChecks = 3;

[[nodiscard]] QString OptionsPath() {
	return cWorkingDir() + u"xogram/ws_bridge.json"_q;
}

struct State {
	Options options;
	Stats stats;
	bool loaded = false;
	bool notifyRegistered = false;
	// What was chosen before the bridge, to put back when it is off.
	std::optional<MTP::ProxyData> previous;
	MTP::ProxyData::Settings previousSettings = MTP::ProxyData::Settings::System;
};

[[nodiscard]] State &S() {
	static auto result = State();
	return result;
}

rpl::event_stream<> &StatsStream() {
	static auto result = rpl::event_stream<>();
	return result;
}

[[nodiscard]] Stats ParseStats(const QVariantMap &map) {
	return Stats{
		.running = map.value(u"running"_q).toBool(),
		.port = map.value(u"port"_q).toInt(),
		.pingMs = map.value(u"ping_ms"_q, -1).toInt(),
		.route = map.value(u"route"_q).toString(),
		.active = map.value(u"active"_q).toInt(),
		.total = map.value(u"total"_q).toInt(),
		.viaWebSocket = map.value(u"via_ws"_q).toInt(),
		.viaH2 = map.value(u"via_h2"_q).toInt(),
		.viaCfProxy = map.value(u"via_cf"_q).toInt(),
		.viaFronting = map.value(u"via_fronting"_q).toInt(),
		.viaFallback = map.value(u"via_fallback"_q).toInt(),
		.failed = map.value(u"failed"_q).toInt(),
		.poolHits = map.value(u"pool_hits"_q).toInt(),
		.poolMisses = map.value(u"pool_misses"_q).toInt(),
		.cfDomains = map.value(u"cf_domains"_q).toInt(),
		.sent = map.value(u"sent"_q).toLongLong(),
		.received = map.value(u"received"_q).toLongLong(),
		.lastError = map.value(u"last_error"_q).toString(),
	};
}

void RefreshStatsFromEngine() {
	S().stats = ParseStats(Xogram::Plugins::WsProxyCall(u"get_stats"_q));
	StatsStream().fire({});
}

void EnsureNotifyRegistered() {
	auto &s = S();
	if (s.notifyRegistered) {
		return;
	}
	s.notifyRegistered = true;
	Xogram::Plugins::SetWsProxyNotify([] {
		RefreshStatsFromEngine();
	});
}

void Load() {
	auto &s = S();
	if (s.loaded) {
		return;
	}
	s.loaded = true;
	auto file = QFile(OptionsPath());
	if (file.open(QIODevice::ReadOnly)) {
		const auto object = QJsonDocument::fromJson(file.readAll()).object();
		s.options.enabled = object.value(u"enabled"_q).toBool();
		s.options.autoEnable = object.value(u"auto"_q).toBool();
		if (object.contains(u"dc_ips"_q)) {
			s.options.dcIps = object.value(u"dc_ips"_q).toString();
		}
		if (object.contains(u"cf_proxy"_q)) {
			s.options.cfProxy = object.value(u"cf_proxy"_q).toBool(true);
		}
		if (object.contains(u"cf_h2"_q)) {
			s.options.cfH2 = object.value(u"cf_h2"_q).toBool(true);
		}
		if (object.contains(u"cf_auto_refresh"_q)) {
			s.options.cfAutoRefresh = object.value(u"cf_auto_refresh"_q).toBool(true);
		}
		s.options.cfUserDomains = object.value(u"cf_user_domains"_q).toString();
		s.options.cfWorkerDomains = object.value(u"cf_worker_domains"_q).toString();
		s.options.fakeTlsDomain = object.value(u"fake_tls_domain"_q).toString();
		s.options.noSecure = object.value(u"no_secure"_q).toBool(false);
		s.options.poolSize = std::clamp(object.value(u"pool_size"_q).toInt(4), 0, 32);
		s.options.bufKb = std::clamp(object.value(u"buf_kb"_q).toInt(256), 16, 4096);
		s.options.verbose = object.value(u"verbose"_q).toBool(false);
		s.options.firstRunOffered = object.value(u"first_run_offered"_q).toBool(false);
		s.options.port = object.value(u"port"_q).toInt();
		s.options.secret = object.value(u"secret"_q).toString();
		if (object.contains(u"previous_type"_q)) {
			auto proxy = MTP::ProxyData();
			proxy.type = MTP::ProxyData::Type(
				object.value(u"previous_type"_q).toInt());
			proxy.host = object.value(u"previous_host"_q).toString();
			proxy.port = object.value(u"previous_port"_q).toInt();
			proxy.user = object.value(u"previous_user"_q).toString();
			proxy.password = object.value(u"previous_password"_q).toString();
			s.previous = proxy;
			s.previousSettings = MTP::ProxyData::Settings(
				object.value(u"previous_settings"_q).toInt());
		}
	}
	if (s.options.port <= 0) {
		s.options.port = 20000 + int(base::RandomValue<uint32>() % 20000);
	}
	if (s.options.secret.size() != 32) {
		auto secret = bytes::vector(16);
		bytes::set_random(secret);
		s.options.secret = QString::fromLatin1(QByteArray(
			reinterpret_cast<const char*>(secret.data()),
			secret.size()).toHex());
	}
}

void Save() {
	const auto &s = S();
	auto object = QJsonObject{
		{ u"enabled"_q, s.options.enabled },
		{ u"auto"_q, s.options.autoEnable },
		{ u"dc_ips"_q, s.options.dcIps },
		{ u"cf_proxy"_q, s.options.cfProxy },
		{ u"cf_h2"_q, s.options.cfH2 },
		{ u"cf_auto_refresh"_q, s.options.cfAutoRefresh },
		{ u"cf_user_domains"_q, s.options.cfUserDomains },
		{ u"cf_worker_domains"_q, s.options.cfWorkerDomains },
		{ u"fake_tls_domain"_q, s.options.fakeTlsDomain },
		{ u"no_secure"_q, s.options.noSecure },
		{ u"pool_size"_q, s.options.poolSize },
		{ u"buf_kb"_q, s.options.bufKb },
		{ u"verbose"_q, s.options.verbose },
		{ u"first_run_offered"_q, s.options.firstRunOffered },
		{ u"port"_q, s.options.port },
		{ u"secret"_q, s.options.secret },
	};
	if (s.previous) {
		object.insert(u"previous_type"_q, int(s.previous->type));
		object.insert(u"previous_host"_q, s.previous->host);
		object.insert(u"previous_port"_q, int(s.previous->port));
		object.insert(u"previous_user"_q, s.previous->user);
		object.insert(u"previous_password"_q, s.previous->password);
		object.insert(u"previous_settings"_q, int(s.previousSettings));
	}
	QDir().mkpath(cWorkingDir() + u"xogram"_q);
	const auto payload = QJsonDocument(object).toJson();
	auto file = QSaveFile(OptionsPath());
	if (file.open(QIODevice::WriteOnly)
		&& file.write(payload) == payload.size()) {
		file.commit();
	}
}

[[nodiscard]] QString ClientSecret(const Options &o) {
	const auto ftls = o.fakeTlsDomain.trimmed();
	if (!ftls.isEmpty()) {
		return u"ee"_q
			+ o.secret
			+ QString::fromLatin1(ftls.toLatin1().toHex());
	}
	return u"dd"_q + o.secret;
}

[[nodiscard]] MTP::ProxyData OurProxy(int port) {
	auto result = MTP::ProxyData();
	result.type = MTP::ProxyData::Type::Mtproto;
	result.host = u"127.0.0.1"_q;
	result.port = port;
	result.password = ClientSecret(S().options);
	return result;
}

[[nodiscard]] bool IsOurs(const MTP::ProxyData &proxy) {
	if (proxy.type != MTP::ProxyData::Type::Mtproto
		|| proxy.host != u"127.0.0.1"_q) {
		return false;
	}
	const auto &secret = S().options.secret;
	return proxy.password == secret
		|| proxy.password == (u"dd"_q + secret)
		|| proxy.password.startsWith(u"ee"_q + secret);
}

void StopBridge() {
	S().stats = ParseStats(Xogram::Plugins::WsProxyCall(u"stop"_q));
	StatsStream().fire({});
}

void StartBridge() {
	EnsureNotifyRegistered();
	const auto &o = S().options;
	const auto config = QVariantMap{
		{ u"host"_q, u"127.0.0.1"_q },
		{ u"port"_q, o.port },
		{ u"secret"_q, o.secret },
		{ u"dc_ips"_q, o.dcIps },
		{ u"cf_proxy"_q, o.cfProxy },
		{ u"cf_h2"_q, o.cfH2 },
		{ u"cf_auto_refresh"_q, o.cfAutoRefresh },
		{ u"cf_user_domains"_q, o.cfUserDomains },
		{ u"cf_worker_domains"_q, o.cfWorkerDomains },
		{ u"fake_tls_domain"_q, o.fakeTlsDomain.trimmed() },
		{ u"no_secure"_q, o.noSecure },
		{ u"pool_size"_q, o.poolSize },
		{ u"buf_kb"_q, o.bufKb },
		{ u"verbose"_q, o.verbose },
	};
	S().stats = ParseStats(Xogram::Plugins::WsProxyCall(u"start"_q, config));
	if (S().stats.running && S().stats.port > 0) {
		S().options.port = S().stats.port;
	}
	StatsStream().fire({});
}

void ApplyProxy() {
	auto &s = S();
	auto &settings = Core::App().settings().proxy();
	const auto selected = settings.selected();
	const auto &stats = s.stats;
	if (s.options.enabled && stats.running) {
		if (!IsOurs(selected)) {
			s.previous = selected;
			s.previousSettings = settings.settings();
		}
		const auto ours = OurProxy(stats.port);
		if (selected != ours || !settings.isEnabled()) {
			Core::App().setCurrentProxy(ours, MTP::ProxyData::Settings::Enabled);
			Core::App().saveSettingsDelayed();
		}
	} else if (IsOurs(selected)) {
		const auto previous = s.previous.value_or(MTP::ProxyData());
		const auto previousSettings = (s.previous && *s.previous)
			? s.previousSettings
			: MTP::ProxyData::Settings::System;
		Core::App().setCurrentProxy(previous, previousSettings);
		Core::App().saveSettingsDelayed();
	}
	Save();
}

} // namespace

const Options &Current() {
	Load();
	return S().options;
}

void Apply(Options options) {
	Load();
	auto &s = S();
	options.port = s.options.port;
	options.secret = s.options.secret;
	options.firstRunOffered = s.options.firstRunOffered || options.firstRunOffered;
	options.poolSize = std::clamp(options.poolSize, 0, 32);
	options.bufKb = std::clamp(options.bufKb, 16, 4096);
	s.options = std::move(options);
	if (s.options.enabled) {
		StartBridge();
	} else {
		StopBridge();
	}
	ApplyProxy();
}

void Restart() {
	Load();
	if (S().options.enabled) {
		StartBridge();
		ApplyProxy();
	}
}

void Start() {
	Load();
	if (S().options.enabled) {
		StartBridge();
	}
	ApplyProxy();

	// Turns itself on when Telegram stays silent, if allowed to.
	static auto silent = 0;
	static const auto watch = new base::Timer([] {
		const auto &options = Current();
		if (options.enabled || !options.autoEnable) {
			silent = 0;
			return;
		}
		const auto connected = Core::App().activeAccount().mtp().dcstate()
			== MTP::ConnectedState;
		silent = connected ? 0 : (silent + 1);
		if (silent >= kSilentChecks) {
			silent = 0;
			auto changed = options;
			changed.enabled = true;
			Apply(changed);
			if (const auto window = Core::App().activePrimaryWindow()) {
				window->showToast(u"Telegram did not answer, so xogram "
					"turned on the bypass of blocking."_q);
			}
		}
	});
	watch->callEach(kSilentCheckEach);
}

bool ConsumeFirstRunOffer() {
	Load();
	auto &s = S();
	if (s.options.firstRunOffered || s.options.enabled) {
		return false;
	}
	s.options.firstRunOffered = true;
	Save();
	return true;
}

Stats CurrentStats() {
	return S().stats;
}

QString CompactStatusText() {
	Load();
	const auto &o = S().options;
	const auto &st = S().stats;
	if (!o.enabled) {
		return u"Off"_q;
	}
	if (!st.running) {
		return u"Starting…"_q;
	}
	if (st.pingMs > 0) {
		return st.route.isEmpty()
			? u"%1 ms"_q.arg(st.pingMs)
			: u"%1 ms · %2"_q.arg(st.pingMs).arg(st.route);
	}
	return st.route.isEmpty() ? u"Active"_q : u"Active · %1"_q.arg(st.route);
}

rpl::producer<> StatsChanges() {
	return StatsStream().events();
}

QString Logs() {
	return Xogram::Plugins::WsProxyLogs();
}

QString Link() {
	const auto &o = Current();
	const auto stats = CurrentStats();
	return u"tg://proxy?server=127.0.0.1&port=%1&secret=%2"_q.arg(
		stats.port ? stats.port : o.port).arg(ClientSecret(o));
}

} // namespace Xogram::WsBridge
