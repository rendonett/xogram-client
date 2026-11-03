// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/net/ws_bridge.h"

#include "base/openssl_help.h"
#include "base/random.h"
#include "base/timer.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "main/main_account.h"
#include "mtproto/facade.h"
#include "mtproto/mtp_instance.h"
#include "window/window_controller.h"
#include "mtproto/mtproto_auth_key.h"
#include "mtproto/mtproto_proxy_data.h"
#include "settings.h"

#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMutex>
#include <QtCore/QPointer>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QSslSocket>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>

namespace Xogram::WsBridge {
namespace {

constexpr auto kInitSize = 64;
constexpr auto kMaxPacket = 16 * 1024 * 1024;
constexpr auto kConnectTimeout = crl::time(8000);
constexpr auto kTagAbridged = 0xEFEFEFEFU;
constexpr auto kSilentCheckEach = crl::time(10000);
constexpr auto kSilentChecks = 3;
constexpr auto kTagIntermediate = 0xEEEEEEEEU;
constexpr auto kTagPadded = 0xDDDDDDDDU;

[[nodiscard]] QString OptionsPath() {
	return cWorkingDir() + u"xogram/ws_bridge.json"_q;
}

[[nodiscard]] std::map<int, QString> DefaultDcIps(bool test) {
	return test
		? std::map<int, QString>{
			{ 1, u"149.154.175.10"_q },
			{ 2, u"149.154.167.40"_q },
			{ 3, u"149.154.175.117"_q },
		}
		: std::map<int, QString>{
			{ 1, u"149.154.175.50"_q },
			{ 2, u"149.154.167.51"_q },
			{ 3, u"149.154.175.100"_q },
			{ 4, u"149.154.167.91"_q },
			{ 5, u"149.154.171.5"_q },
		};
}

[[nodiscard]] std::map<int, QString> ParseDcIps(const QString &text) {
	auto result = std::map<int, QString>();
	for (const auto &part : text.split(QRegularExpression(u"[,;\\s]+"_q))) {
		const auto pair = part.split(':');
		if (pair.size() == 2 && pair[0].toInt() > 0 && !pair[1].isEmpty()) {
			result[pair[0].toInt()] = pair[1].trimmed();
		}
	}
	return result;
}

// Behind a corporate HTTP proxy the way out goes through it.
[[nodiscard]] std::optional<QNetworkProxy> UpstreamProxy() {
	auto value = qEnvironmentVariable("HTTPS_PROXY");
	if (value.isEmpty()) {
		value = qEnvironmentVariable("https_proxy");
	}
	const auto url = QUrl(value);
	if (value.isEmpty() || url.host().isEmpty() || url.port() <= 0) {
		return std::nullopt;
	}
	return QNetworkProxy(
		QNetworkProxy::HttpProxy,
		url.host(),
		quint16(url.port()),
		url.userName(),
		url.password());
}

void SetUpstreamProxy(not_null<QAbstractSocket*> socket) {
	socket->setProxy(UpstreamProxy().value_or(
		QNetworkProxy(QNetworkProxy::NoProxy)));
}

struct Ctr {
	bytes::vector key;
	MTP::CTRState state;

	void init(bytes::const_span keyBytes, bytes::const_span iv) {
		key = bytes::make_vector(keyBytes);
		state = MTP::CTRState();
		bytes::copy(bytes::make_span(state.ivec), iv);
	}
	void apply(QByteArray &data) {
		MTP::aesCtrEncrypt(
			bytes::span(
				reinterpret_cast<bytes::type*>(data.data()),
				data.size()),
			key.data(),
			&state);
	}
};

[[nodiscard]] bool GoodInit(bytes::const_span init) {
	const auto first = uchar(init[0]);
	if (first == 0xEF) {
		return false;
	}
	const auto head = QByteArray(
		reinterpret_cast<const char*>(init.data()),
		4);
	for (const auto bad : {
			QByteArray("HEAD"),
			QByteArray("POST"),
			QByteArray("GET "),
			QByteArray("OPTI"),
			QByteArray("\xee\xee\xee\xee"),
			QByteArray("\xdd\xdd\xdd\xdd"),
			QByteArray("\x16\x03\x01\x02") }) {
		if (head == bad) {
			return false;
		}
	}
	return !(init[4] == bytes::type(0)
		&& init[5] == bytes::type(0)
		&& init[6] == bytes::type(0)
		&& init[7] == bytes::type(0));
}

// Which way worked for a DC lately: a DC whose WebSocket failed goes
// straight first for a while, instead of waiting for the timeout again.
struct RouteMemory {
	std::map<int, crl::time> webSocketFailedAt;
};

[[nodiscard]] RouteMemory &Memory() {
	static auto result = RouteMemory();
	return result;
}

constexpr auto kRememberFailure = crl::time(5 * 60 * 1000);

struct Shared {
	QMutex mutex;
	Stats stats;
};

[[nodiscard]] Shared &Data() {
	static auto result = Shared();
	return result;
}

rpl::event_stream<> &StatsStream() {
	static auto result = rpl::event_stream<>();
	return result;
}

void Update(Fn<void(Stats&)> change) {
	{
		QMutexLocker lock(&Data().mutex);
		change(Data().stats);
	}
	crl::on_main([] { StatsStream().fire({}); });
}

class Link final : public QObject {
public:
	Link(
		not_null<QObject*> parent,
		QTcpSocket *client,
		bytes::vector secret,
		std::map<int, QString> dcIps);

private:
	enum class Route {
		None,
		WebSocket,
		Direct,
	};

	void clientRead();
	bool handshake();
	void connectWebSocket();
	void connectDirect();
	[[nodiscard]] int memoryKey() const {
		return (_media ? -1 : 1) * (_test ? (_dc + 10000) : _dc);
	}
	void upstreamRead();
	void parseWebSocket();
	void fromClient(QByteArray plain);
	void sendPacket(QByteArray packet);
	void toClient(QByteArray encrypted);
	void sendFrame(int opcode, const QByteArray &payload);
	void finish(const QString &error = QString());

	QPointer<QTcpSocket> _client;
	QPointer<QTcpSocket> _upstream;
	const bytes::vector _secret;
	const std::map<int, QString> _dcIps;
	QTimer _timeout;

	QByteArray _clientBuffer;
	QByteArray _plain; // from the client, not yet a whole packet
	std::vector<QByteArray> _pending; // whole packets before the route
	QByteArray _upstreamBuffer;
	QByteArray _message; // fragments of one WebSocket message
	bool _handshaken = false;
	bool _headersRead = false;
	bool _finished = false;
	Route _route = Route::None;

	uint32 _tag = 0;
	int16 _dcIdx = 0;
	int _dc = 0;
	bool _test = false;
	bool _media = false;
	bool _triedDirect = false;
	bool _triedWebSocket = false;
	QStringList _domains;
	QByteArray _relayInit;
	Ctr _clientDecrypt;
	Ctr _clientEncrypt;
	Ctr _relayEncrypt;
	Ctr _relayDecrypt;

};

Link::Link(
	not_null<QObject*> parent,
	QTcpSocket *client,
	bytes::vector secret,
	std::map<int, QString> dcIps)
: QObject(parent)
, _client(client)
, _secret(std::move(secret))
, _dcIps(std::move(dcIps)) {
	client->setParent(this);
	client->setSocketOption(QAbstractSocket::LowDelayOption, 1);
	_timeout.setSingleShot(true);
	connect(&_timeout, &QTimer::timeout, this, [=] {
		if (_route != Route::None) {
			return;
		} else if (const auto socket = _upstream.data()) {
			const auto direct = !qobject_cast<QSslSocket*>(socket);
			socket->disconnect(this);
			socket->abort();
			socket->deleteLater();
			_upstream = nullptr;
			if (direct && !_triedWebSocket) {
				connectWebSocket();
			} else if (direct) {
				finish(u"timeout"_q);
			} else {
				Update([](Stats &s) { s.lastError = u"WebSocket: timeout"_q; });
				connectWebSocket();
			}
		} else {
			finish(u"timeout"_q);
		}
	});
	connect(client, &QTcpSocket::readyRead, this, [=] { clientRead(); });
	connect(client, &QTcpSocket::disconnected, this, [=] { finish(); });
	Update([](Stats &s) { ++s.active; ++s.total; });
	clientRead();
}

void Link::clientRead() {
	if (!_client || _finished) {
		return;
	}
	_clientBuffer.append(_client->readAll());
	if (!_handshaken) {
		if (_clientBuffer.size() < kInitSize) {
			return;
		} else if (!handshake()) {
			finish(u"bad handshake: the secret or the protocol"_q);
			return;
		}
	}
	if (_clientBuffer.isEmpty()) {
		return;
	}
	auto data = std::exchange(_clientBuffer, QByteArray());
	Update([&](Stats &s) { s.sent += data.size(); });
	_clientDecrypt.apply(data);
	fromClient(std::move(data));
}

bool Link::handshake() {
	auto init = _clientBuffer.left(kInitSize);
	_clientBuffer = _clientBuffer.mid(kInitSize);
	const auto span = bytes::make_span(init);
	const auto withSecret = [&](bytes::const_span key) {
		return openssl::Sha256(key, _secret);
	};
	_clientDecrypt.init(
		withSecret(span.subspan(8, 32)),
		span.subspan(40, 16));
	auto reversed = bytes::make_vector(span.subspan(8, 48));
	std::reverse(reversed.begin(), reversed.end());
	_clientEncrypt.init(
		withSecret(bytes::make_span(reversed).subspan(0, 32)),
		bytes::make_span(reversed).subspan(32, 16));

	auto plain = init;
	_clientDecrypt.apply(plain);
	memcpy(&_tag, plain.constData() + 56, 4);
	memcpy(&_dcIdx, plain.constData() + 60, 2);
	if (_tag != kTagAbridged
		&& _tag != kTagIntermediate
		&& _tag != kTagPadded) {
		return false;
	}
	_handshaken = true;
	_media = (_dcIdx < 0);
	_dc = std::abs(int(_dcIdx));
	if (_dc >= 10000) {
		_test = true;
		_dc -= 10000;
	}
	const auto domainDc = (_dc == 203) ? 2 : _dc;
	const auto domain = u"kws%1.web.telegram.org"_q.arg(domainDc);
	_domains = _media
		? QStringList{ u"kws%1-1.web.telegram.org"_q.arg(domainDc), domain }
		: QStringList{ domain };

	// Our own obfuscation towards Telegram, without the proxy secret.
	auto relay = bytes::vector(kInitSize);
	do {
		bytes::set_random(relay);
	} while (!GoodInit(relay));
	_relayEncrypt.init(
		bytes::make_span(relay).subspan(8, 32),
		bytes::make_span(relay).subspan(40, 16));
	auto back = bytes::make_vector(bytes::make_span(relay).subspan(8, 48));
	std::reverse(back.begin(), back.end());
	_relayDecrypt.init(
		bytes::make_span(back).subspan(0, 32),
		bytes::make_span(back).subspan(32, 16));
	memcpy(relay.data() + 56, &_tag, 4);
	memcpy(relay.data() + 60, &_dcIdx, 2);
	auto encrypted = QByteArray(
		reinterpret_cast<const char*>(relay.data()),
		kInitSize);
	_relayEncrypt.apply(encrypted);
	_relayInit = QByteArray(
		reinterpret_cast<const char*>(relay.data()),
		56) + encrypted.mid(56);

	const auto failedAt = Memory().webSocketFailedAt[memoryKey()];
	if (failedAt && crl::now() - failedAt < kRememberFailure) {
		connectDirect();
	} else {
		connectWebSocket();
	}
	return true;
}

void Link::connectWebSocket() {
	_triedWebSocket = true;
	if (_domains.isEmpty()) {
		Memory().webSocketFailedAt[memoryKey()] = crl::now();
		if (_triedDirect) {
			finish(u"no way to DC %1"_q.arg(_dc));
		} else {
			connectDirect();
		}
		return;
	}
	const auto domain = _domains.takeFirst();
	const auto i = _dcIps.find(_dc == 203 ? 2 : _dc);
	const auto proxied = UpstreamProxy().has_value();
	const auto host = (i != end(_dcIps) && !proxied) ? i->second : domain;
	auto socket = new QSslSocket(this);
	SetUpstreamProxy(socket);
	_upstream = socket;
	_upstreamBuffer.clear();
	_headersRead = false;
	socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
	connect(socket, &QSslSocket::encrypted, this, [=] {
		auto key = bytes::vector(16);
		bytes::set_random(key);
		const auto request = u"GET %1 HTTP/1.1\r\n"
			"Host: %2\r\n"
			"Upgrade: websocket\r\n"
			"Connection: Upgrade\r\n"
			"Sec-WebSocket-Key: %3\r\n"
			"Sec-WebSocket-Version: 13\r\n"
			"Sec-WebSocket-Protocol: binary\r\n\r\n"_q.arg(
				_test ? u"/apiws_test"_q : u"/apiws"_q,
				domain,
				QString::fromLatin1(QByteArray(
					reinterpret_cast<const char*>(key.data()),
					key.size()).toBase64()));
		socket->write(request.toLatin1());
	});
	connect(socket, &QSslSocket::readyRead, this, [=] {
		if (_upstream == socket) {
			upstreamRead();
		}
	});
	const auto failed = [=](const QString &error) {
		if (_upstream != socket || _finished) {
			return;
		}
		if (_route == Route::WebSocket) {
			finish(error);
			return;
		}
		Update([&](Stats &s) { s.lastError = domain + u": "_q + error; });
		_upstream = nullptr;
		socket->deleteLater();
		connectWebSocket();
	};
	connect(socket, &QSslSocket::errorOccurred, this, [=] {
		failed(socket->errorString());
	});
	connect(socket, &QSslSocket::sslErrors, this, [=](const QList<QSslError> &errors) {
		failed(errors.isEmpty() ? u"TLS"_q : errors.front().errorString());
	});
	connect(socket, &QSslSocket::disconnected, this, [=] {
		if (_route == Route::WebSocket && _upstream == socket) {
			finish();
		} else {
			failed(u"closed"_q);
		}
	});
	_timeout.start(kConnectTimeout);
	socket->connectToHostEncrypted(host, 443, domain);
}

void Link::connectDirect() {
	_triedDirect = true;
	const auto ips = DefaultDcIps(_test);
	const auto i = ips.find(_dc == 203 ? 2 : _dc);
	if (i == end(ips)) {
		finish(u"no address for DC %1"_q.arg(_dc));
		return;
	}
	auto socket = new QTcpSocket(this);
	SetUpstreamProxy(socket);
	_upstream = socket;
	_upstreamBuffer.clear();
	socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
	connect(socket, &QTcpSocket::connected, this, [=] {
		_timeout.stop();
		_route = Route::Direct;
		Update([](Stats &s) { ++s.viaFallback; });
		socket->write(_relayInit);
		for (auto &packet : base::take(_pending)) {
			sendPacket(std::move(packet));
		}
	});
	connect(socket, &QTcpSocket::readyRead, this, [=] {
		if (_upstream == socket) {
			toClient(socket->readAll());
		}
	});
	connect(socket, &QTcpSocket::errorOccurred, this, [=] {
		if (_route == Route::None && !_triedWebSocket && _upstream == socket) {
			socket->disconnect(this);
			socket->deleteLater();
			_upstream = nullptr;
			connectWebSocket();
			return;
		}
		finish(u"DC %1: "_q.arg(_dc) + socket->errorString());
	});
	connect(socket, &QTcpSocket::disconnected, this, [=] { finish(); });
	_timeout.start(kConnectTimeout);
	socket->connectToHost(i->second, 443);
}

void Link::upstreamRead() {
	_upstreamBuffer.append(_upstream->readAll());
	if (!_headersRead) {
		const auto end = _upstreamBuffer.indexOf("\r\n\r\n");
		if (end < 0) {
			return;
		}
		const auto status = _upstreamBuffer.left(_upstreamBuffer.indexOf("\r\n"));
		_upstreamBuffer = _upstreamBuffer.mid(end + 4);
		_headersRead = true;
		if (!status.contains(" 101")) {
			const auto socket = _upstream.data();
			Update([&](Stats &s) {
				s.lastError = QString::fromLatin1(status);
			});
			_upstream = nullptr;
			socket->deleteLater();
			connectWebSocket();
			return;
		}
		_timeout.stop();
		_route = Route::WebSocket;
		Memory().webSocketFailedAt.erase(memoryKey());
		Update([](Stats &s) { ++s.viaWebSocket; });
		sendFrame(0x2, _relayInit);
		for (auto &packet : base::take(_pending)) {
			sendPacket(std::move(packet));
		}
	}
	parseWebSocket();
}

void Link::parseWebSocket() {
	while (!_finished) {
		const auto size = _upstreamBuffer.size();
		if (size < 2) {
			return;
		}
		const auto data = reinterpret_cast<const uchar*>(
			_upstreamBuffer.constData());
		const auto fin = (data[0] & 0x80) != 0;
		const auto opcode = data[0] & 0x0F;
		const auto masked = (data[1] & 0x80) != 0;
		auto length = qint64(data[1] & 0x7F);
		auto offset = 2;
		if (length == 126) {
			if (size < 4) {
				return;
			}
			length = (qint64(data[2]) << 8) | data[3];
			offset = 4;
		} else if (length == 127) {
			if (size < 10) {
				return;
			}
			length = 0;
			for (auto i = 0; i != 8; ++i) {
				length = (length << 8) | data[2 + i];
			}
			offset = 10;
		}
		if (length > kMaxPacket) {
			finish(u"too big message"_q);
			return;
		}
		const auto maskAt = offset;
		if (masked) {
			offset += 4;
		}
		if (size < offset + length) {
			return;
		}
		auto payload = _upstreamBuffer.mid(offset, length);
		if (masked) {
			for (auto i = 0; i != payload.size(); ++i) {
				payload[i] = char(payload[i] ^ data[maskAt + (i % 4)]);
			}
		}
		_upstreamBuffer = _upstreamBuffer.mid(offset + length);
		if (opcode == 0x8) {
			finish();
			return;
		} else if (opcode == 0x9) {
			sendFrame(0xA, payload);
		} else if (opcode == 0x0 || opcode == 0x1 || opcode == 0x2) {
			_message.append(payload);
			if (fin) {
				toClient(std::exchange(_message, QByteArray()));
			}
		}
	}
}

void Link::fromClient(QByteArray plain) {
	_plain.append(plain);
	while (true) {
		const auto data = reinterpret_cast<const uchar*>(_plain.constData());
		auto total = qint64(0);
		if (_tag == kTagAbridged) {
			if (_plain.size() < 1) {
				return;
			}
			const auto small = data[0] & 0x7F;
			if (small == 0x7F) {
				if (_plain.size() < 4) {
					return;
				}
				total = 4 + 4 * (qint64(data[1])
					| (qint64(data[2]) << 8)
					| (qint64(data[3]) << 16));
			} else {
				total = 1 + 4 * qint64(small);
			}
		} else {
			if (_plain.size() < 4) {
				return;
			}
			auto length = uint32(0);
			memcpy(&length, data, 4);
			total = 4 + qint64(length & 0x7FFFFFFFU);
		}
		if (total > kMaxPacket) {
			finish(u"too big packet"_q);
			return;
		} else if (_plain.size() < total) {
			return;
		}
		auto packet = _plain.left(total);
		_plain = _plain.mid(total);
		if (_route == Route::None) {
			_pending.push_back(std::move(packet));
		} else {
			sendPacket(std::move(packet));
		}
	}
}

void Link::sendPacket(QByteArray packet) {
	_relayEncrypt.apply(packet);
	if (_route == Route::WebSocket) {
		sendFrame(0x2, packet);
	} else if (_upstream) {
		_upstream->write(packet);
	}
}

void Link::toClient(QByteArray encrypted) {
	if (!_client || encrypted.isEmpty()) {
		return;
	}
	Update([&](Stats &s) { s.received += encrypted.size(); });
	_relayDecrypt.apply(encrypted);
	_clientEncrypt.apply(encrypted);
	_client->write(encrypted);
}

void Link::sendFrame(int opcode, const QByteArray &payload) {
	if (!_upstream) {
		return;
	}
	auto frame = QByteArray();
	frame.reserve(payload.size() + 14);
	frame.append(char(0x80 | opcode));
	const auto length = qint64(payload.size());
	if (length < 126) {
		frame.append(char(0x80 | length));
	} else if (length < 65536) {
		frame.append(char(0x80 | 126));
		frame.append(char((length >> 8) & 0xFF));
		frame.append(char(length & 0xFF));
	} else {
		frame.append(char(0x80 | 127));
		for (auto i = 7; i >= 0; --i) {
			frame.append(char((length >> (8 * i)) & 0xFF));
		}
	}
	auto mask = bytes::vector(4);
	bytes::set_random(mask);
	frame.append(reinterpret_cast<const char*>(mask.data()), 4);
	const auto start = frame.size();
	frame.append(payload);
	for (auto i = 0; i != payload.size(); ++i) {
		frame[start + i] = char(frame[start + i] ^ char(mask[i % 4]));
	}
	_upstream->write(frame);
}

void Link::finish(const QString &error) {
	if (_finished) {
		return;
	}
	_finished = true;
	_timeout.stop();
	const auto unrouted = (_route == Route::None) && _handshaken;
	Update([&](Stats &s) {
		--s.active;
		if (unrouted) {
			++s.failed;
		}
		if (!error.isEmpty()) {
			s.lastError = error;
		}
	});
	if (_client) {
		_client->disconnect(this);
		_client->abort();
	}
	if (_upstream) {
		_upstream->disconnect(this);
		_upstream->abort();
	}
	deleteLater();
}

class Bridge final : public QObject {
public:
	Bridge(int port, bytes::vector secret, std::map<int, QString> dcIps)
	: _secret(std::move(secret))
	, _dcIps(std::move(dcIps)) {
		connect(&_server, &QTcpServer::newConnection, this, [=] {
			while (const auto socket = _server.nextPendingConnection()) {
				new Link(this, socket, _secret, _dcIps);
			}
		});
		const auto ok = _server.listen(QHostAddress::LocalHost, port)
			|| _server.listen(QHostAddress::LocalHost, 0);
		const auto listening = ok ? int(_server.serverPort()) : 0;
		const auto error = ok ? QString() : _server.errorString();
		Update([&](Stats &s) {
			s.running = ok;
			s.port = listening;
			if (!ok) {
				s.lastError = error;
			}
		});
	}

	~Bridge() {
		_server.close();
		Update([](Stats &s) {
			s.running = false;
			s.port = 0;
		});
	}

private:
	QTcpServer _server;
	const bytes::vector _secret;
	const std::map<int, QString> _dcIps;

};

struct State {
	Options options;
	bool loaded = false;
	QThread *thread = nullptr;
	QPointer<Bridge> bridge;
	// What was chosen before the bridge, to put back when it is off.
	std::optional<MTP::ProxyData> previous;
	MTP::ProxyData::Settings previousSettings = MTP::ProxyData::Settings::System;
};

[[nodiscard]] State &S() {
	static auto result = State();
	return result;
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
	auto file = QFile(OptionsPath());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(object).toJson());
	}
}

[[nodiscard]] MTP::ProxyData OurProxy(int port) {
	auto result = MTP::ProxyData();
	result.type = MTP::ProxyData::Type::Mtproto;
	result.host = u"127.0.0.1"_q;
	result.port = port;
	result.password = S().options.secret;
	return result;
}

[[nodiscard]] bool IsOurs(const MTP::ProxyData &proxy) {
	return proxy.type == MTP::ProxyData::Type::Mtproto
		&& proxy.host == u"127.0.0.1"_q
		&& proxy.password == S().options.secret;
}

void StopBridge() {
	auto &s = S();
	if (s.thread) {
		if (const auto bridge = s.bridge.data()) {
			QMetaObject::invokeMethod(
				bridge,
				[=] { delete bridge; },
				Qt::BlockingQueuedConnection);
		}
		s.thread->quit();
		s.thread->wait(3000);
		delete base::take(s.thread);
	}
}

void StartBridge() {
	auto &s = S();
	StopBridge();
	const auto secretHex = QByteArray::fromHex(s.options.secret.toLatin1());
	auto secret = bytes::make_vector(bytes::make_span(secretHex));
	const auto ips = ParseDcIps(s.options.dcIps);
	const auto port = s.options.port;
	s.thread = new QThread();
	s.thread->setObjectName(u"xogram ws bridge"_q);
	s.thread->start();
	auto created = (Bridge*)nullptr;
	const auto holder = new QObject();
	holder->moveToThread(s.thread);
	QMetaObject::invokeMethod(holder, [&] {
		created = new Bridge(port, secret, ips);
		holder->deleteLater();
	}, Qt::BlockingQueuedConnection);
	s.bridge = created;
	[[maybe_unused]] static const auto once = [] {
		QObject::connect(
			QCoreApplication::instance(),
			&QCoreApplication::aboutToQuit,
			[] { StopBridge(); });
		return true;
	}();
}

void ApplyProxy() {
	auto &s = S();
	auto &settings = Core::App().settings().proxy();
	const auto selected = settings.selected();
	const auto stats = CurrentStats();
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
	s.options = std::move(options);
	if (s.options.enabled) {
		StartBridge();
	} else {
		StopBridge();
	}
	ApplyProxy();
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

Stats CurrentStats() {
	QMutexLocker lock(&Data().mutex);
	return Data().stats;
}

rpl::producer<> StatsChanges() {
	return StatsStream().events();
}

QString Link() {
	const auto stats = CurrentStats();
	return u"tg://proxy?server=127.0.0.1&port=%1&secret=dd%2"_q.arg(
		stats.port ? stats.port : Current().port).arg(Current().secret);
}

} // namespace Xogram::WsBridge
