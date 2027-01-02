// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/plugins/xogram_plugins.h"

#include "xogram/plugins/xogram_plugins_internal.h"

#include <QtCore/QLibrary>
#include <QtCore/QStandardPaths>
#include <pybind11/embed.h>
#include <pybind11/functional.h>
#include <pybind11/stl.h>

#include "api/api_common.h"
#include "api/api_text_entities.h"
#include "apiwrap.h"
#include "mainwindow.h"
#include "base/call_delayed.h"
#include "xogram/notes/notes_settings.h"
#include "base/timer.h"
#include "base/platform/base_platform_info.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "core/core_settings_proxy.h"
#include "core/file_utilities.h"
#include "core/version.h"
#include "data/components/credits.h"
#include "data/components/recent_shared_media_gifts.h"
#include "data/data_channel.h"
#include "xogram/community/xogram_community.h"
#include "data/data_chat.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_origin.h"
#include "data/data_folder.h"
#include "data/notify/data_notify_settings.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "data/data_peer.h"
#include "data/data_forum.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "mtproto/mtp_instance.h"
#include "mtproto/mtproto_auth_key.h"
#include "settings.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/chat/attach/attach_send_files_way.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "window/window_session_controller_link_info.h"
#include "styles/style_boxes.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QMutex>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

#include <deque>
#include <future>

namespace py = pybind11;

namespace Xogram::Plugins {
namespace {

class NativeAesCtr final {
public:
	NativeAesCtr(const py::bytes &key, const py::bytes &iv) {
		const auto k = std::string_view(key);
		const auto v = std::string_view(iv);
		if (k.size() != 32 || v.size() != 16) {
			throw std::invalid_argument("AesCtr requires 32-byte key and 16-byte iv");
		}
		_key.resize(32);
		memcpy(_key.data(), k.data(), 32);
		_state = MTP::CTRState();
		memcpy(_state.ivec, v.data(), 16);
	}

	[[nodiscard]] py::bytes update(const py::bytes &data) {
		const auto view = std::string_view(data);
		if (view.empty()) {
			return py::bytes();
		}
		auto out = std::string(view.data(), view.size());
		if (out.size() >= 1024) {
			py::gil_scoped_release release;
			MTP::aesCtrEncrypt(
				bytes::span(reinterpret_cast<bytes::type*>(out.data()), out.size()),
				_key.data(),
				&_state);
		} else {
			MTP::aesCtrEncrypt(
				bytes::span(reinterpret_cast<bytes::type*>(out.data()), out.size()),
				_key.data(),
				&_state);
		}
		return py::bytes(out.data(), out.size());
	}

private:
	bytes::vector _key;
	MTP::CTRState _state;

};

struct State {
	bool running = false;
	PyThreadState *mainThreadState = nullptr;
	py::object *host = nullptr;
	base::flat_set<mtpTypeId> requestHooks;
	base::flat_set<mtpRequestId> trackedResponses;
	std::deque<mtpRequestId> trackedOrder;
	bool updateHooks = false;
	bool updateHooksAll = false;
	base::flat_set<mtpTypeId> updateHookTypes;
	bool sendMessageHook = false;
	int sendingFromPlugin = 0;
	std::vector<details::MenuItem> menuItems;
	QString pythonDir;
	QMutex wsNotifyMutex;
	Fn<void()> wsProxyNotify;
	bool wsProxyLoaded = false;

	struct PendingFile {
		int account = 0;
		DocumentId id = 0;
		Main::Session *session = nullptr;
		std::shared_ptr<Data::DocumentMedia> media;
	};
	std::vector<PendingFile> pendingFiles;
	base::flat_set<not_null<Main::Session*>> watchedSessions;
	rpl::event_stream<> catalogChanged;
	rpl::event_stream<> pluginsStateChanged;
};

State &S() {
	static auto result = State();
	return result;
}

[[nodiscard]] bool OnMainThread() {
	const auto app = QCoreApplication::instance();
	return app && (QThread::currentThread() == app->thread());
}

void RunOnMain(Fn<void()> callback) {
	if (OnMainThread()) {
		callback();
	} else {
		crl::on_main(std::move(callback));
	}
}

// Plugins may call in from their own threads, but client state lives on the
// main thread: run there and wait, releasing the GIL meanwhile. The callback
// must return plain C++ data, Python objects are built by the caller.
template <typename Callback>
auto OnMainSync(Callback callback) -> decltype(callback()) {
	using Result = decltype(callback());
	if (!S().running) {
		return Result();
	}
	if (OnMainThread()) {
		return callback();
	}
	const auto promise = std::make_shared<std::promise<Result>>();
	auto future = promise->get_future();
	py::gil_scoped_release release;
	crl::on_main([=] {
		if (!S().running) {
			promise->set_value(Result());
			return;
		}
		promise->set_value(callback());
	});
	if (future.wait_for(std::chrono::seconds(10)) != std::future_status::ready) {
		// A hook on the main thread is probably waiting for this thread.
		LOG(("Plugins Error: main thread busy, plugin call from a thread timed out"));
		return Result();
	}
	return future.get();
}

// A Python object that can be captured by Qt callbacks and destroyed anywhere.
using PyRef = std::shared_ptr<py::object>;

[[nodiscard]] PyRef Hold(py::object object) {
	return PyRef(new py::object(std::move(object)), [](py::object *p) {
		py::gil_scoped_acquire gil;
		delete p;
	});
}

[[nodiscard]] py::bytes ToBytes(const mtpBuffer &buffer, int skip = 0) {
	return py::bytes(
		reinterpret_cast<const char*>(buffer.constData() + skip),
		(buffer.size() - skip) * sizeof(mtpPrime));
}

[[nodiscard]] std::optional<mtpBuffer> FromBytes(const py::bytes &bytes) {
	const auto view = std::string_view(bytes);
	if (view.empty() || view.size() % sizeof(mtpPrime)) {
		return std::nullopt;
	}
	auto result = mtpBuffer(view.size() / sizeof(mtpPrime));
	memcpy(result.data(), view.data(), view.size());
	return result;
}

template <typename Type>
[[nodiscard]] py::bytes Serialize(const Type &value) {
	auto buffer = mtpBuffer();
	value.write(buffer);
	return ToBytes(buffer);
}

template <typename Type>
[[nodiscard]] std::optional<Type> Deserialize(const py::bytes &bytes) {
	const auto buffer = FromBytes(bytes);
	if (!buffer) {
		return std::nullopt;
	}
	auto result = Type();
	auto from = buffer->constData();
	if (!result.read(from, from + buffer->size()) || from != buffer->constData() + buffer->size()) {
		return std::nullopt;
	}
	return result;
}

void LogError(const char *where, const std::exception &e) {
	LOG(("Plugins Error: %1: %2").arg(where, QString::fromUtf8(e.what())));
}

// Calls xogram_runtime.host.<name>(...) with the GIL held.
template <typename ...Args>
py::object CallHost(const char *name, Args &&...args) {
	return S().host->attr(name)(std::forward<Args>(args)...);
}

// --- accounts and peers ---------------------------------------------------------

[[nodiscard]] Main::Account *AccountByIndex(int index) {
	for (const auto &[i, account] : Core::App().domain().accounts()) {
		if (i == index) {
			return account.get();
		}
	}
	return nullptr;
}

[[nodiscard]] Main::Session *SessionByIndex(int index) {
	const auto account = AccountByIndex(index);
	return (account && account->sessionExists())
		? &account->session()
		: nullptr;
}

[[nodiscard]] std::optional<int> IndexOf(not_null<MTP::Instance*> instance) {
	for (const auto &[i, account] : Core::App().domain().accounts()) {
		if (&account->mtp() == instance.get()) {
			return i;
		}
	}
	return std::nullopt;
}

[[nodiscard]] int IndexOf(not_null<Main::Session*> session) {
	for (const auto &[i, account] : Core::App().domain().accounts()) {
		if (account.get() == &session->account()) {
			return i;
		}
	}
	return -1;
}

// Telegram Android dialog ids: user > 0, chat / channel < 0 (no -100 prefix).
[[nodiscard]] int64 DialogId(not_null<PeerData*> peer) {
	if (const auto user = peerToUser(peer->id)) {
		return int64(user.bare);
	} else if (const auto chat = peerToChat(peer->id)) {
		return -int64(chat.bare);
	}
	return -int64(peerToChannel(peer->id).bare);
}

[[nodiscard]] PeerData *PeerByDialogId(
		not_null<Main::Session*> session,
		int64 dialogId) {
	auto &owner = session->data();
	if (dialogId > 0) {
		return owner.peerLoaded(peerFromUser(UserId(dialogId)));
	} else if (dialogId < 0) {
		const auto bare = -dialogId;
		if (const auto channel = owner.peerLoaded(
				peerFromChannel(ChannelId(bare)))) {
			return channel;
		}
		return owner.peerLoaded(peerFromChat(ChatId(bare)));
	}
	return nullptr;
}

[[nodiscard]] const char *PeerType(not_null<PeerData*> peer) {
	return peer->isUser() ? "user" : peer->isChannel() ? "channel" : "chat";
}

[[nodiscard]] QVariantMap PeerMap(not_null<PeerData*> peer) {
	auto result = QVariantMap{
		{ u"id"_q, qint64(DialogId(peer)) },
		{ u"type"_q, QString::fromLatin1(PeerType(peer)) },
		{ u"title"_q, peer->name() },
		{ u"username"_q, peer->username() },
		{ u"is_self"_q, peer->isSelf() },
	};
	if (const auto user = peer->asUser()) {
		result.insert(u"first_name"_q, user->firstName);
		result.insert(u"last_name"_q, user->lastName);
		result.insert(u"bot"_q, user->isBot());
		result.insert(u"premium"_q, user->isPremium());
		result.insert(u"access_hash"_q, qint64(user->accessHash()));
		result.insert(u"phone"_q, user->phone());
	} else if (const auto channel = peer->asChannel()) {
		result.insert(u"first_name"_q, peer->name());
		result.insert(u"last_name"_q, QString());
		result.insert(u"access_hash"_q, qint64(channel->accessHash()));
		result.insert(u"megagroup"_q, channel->isMegagroup());
		result.insert(u"broadcast"_q, channel->isBroadcast());
	} else {
		result.insert(u"first_name"_q, peer->name());
		result.insert(u"last_name"_q, QString());
	}
	return result;
}

[[nodiscard]] TextWithTags TextFromPython(
		not_null<Main::Session*> session,
		const QString &text,
		const py::bytes &entities) {
	auto result = TextWithTags{ text };
	if (std::string_view(entities).empty()) {
		return result;
	}
	if (const auto parsed = Deserialize<MTPVector<MTPMessageEntity>>(entities)) {
		result.tags = TextUtilities::ConvertEntitiesToTextTags(
			Api::EntitiesFromMTP(session, parsed->v));
	}
	return result;
}

[[nodiscard]] py::bytes EntitiesToPython(
		not_null<Main::Session*> session,
		const EntitiesInText &entities) {
	if (entities.empty()) {
		return py::bytes();
	}
	return Serialize(Api::EntitiesToMTP(
		session,
		entities,
		Api::ConvertOption::SkipLocal));
}

[[nodiscard]] QVariant ToVariant(py::handle value) {
	if (value.is_none()) {
		return QVariant();
	} else if (py::isinstance<py::bool_>(value)) {
		return value.cast<bool>();
	} else if (py::isinstance<py::int_>(value)) {
		try {
			return QVariant::fromValue(value.cast<int64>());
		} catch (const py::cast_error &) {
			return QString::fromStdString(py::str(value));
		}
	} else if (py::isinstance<py::float_>(value)) {
		return value.cast<double>();
	} else if (py::isinstance<py::str>(value)) {
		return QString::fromStdString(value.cast<std::string>());
	} else if (py::isinstance<py::bytes>(value)) {
		const auto s = value.cast<std::string>();
		return QByteArray(s.data(), s.size());
	} else if (py::isinstance<py::dict>(value)) {
		auto result = QVariantMap();
		for (const auto &[k, v] : value.cast<py::dict>()) {
			result.insert(QString::fromStdString(py::str(k)), ToVariant(v));
		}
		return result;
	} else if (py::isinstance<py::list>(value) || py::isinstance<py::tuple>(value)) {
		auto result = QVariantList();
		for (const auto &item : value) {
			result.push_back(ToVariant(item));
		}
		return result;
	}
	return QString::fromStdString(py::str(value));
}

[[nodiscard]] py::object FromVariant(const QVariant &value) {
	switch (value.typeId()) {
	case QMetaType::UnknownType: return py::none();
	case QMetaType::Bool: return py::bool_(value.toBool());
	case QMetaType::Int:
	case QMetaType::LongLong: return py::int_(value.toLongLong());
	case QMetaType::UInt:
	case QMetaType::ULongLong: return py::int_(value.toULongLong());
	case QMetaType::Double: return py::float_(value.toDouble());
	case QMetaType::QByteArray: {
		const auto bytes = value.toByteArray();
		return py::bytes(bytes.constData(), bytes.size());
	}
	case QMetaType::QVariantList: {
		auto result = py::list();
		for (const auto &item : value.toList()) {
			result.append(FromVariant(item));
		}
		return result;
	}
	case QMetaType::QVariantMap: {
		auto result = py::dict();
		const auto map = value.toMap();
		for (auto i = map.begin(); i != map.end(); ++i) {
			result[py::str(i.key().toStdString())] = FromVariant(i.value());
		}
		return result;
	}
	}
	return py::str(value.toString().toStdString());
}

// --- the _xogram module ------------------------------------------------------------

void SetHooks(const py::dict &state) {
	auto requests = base::flat_set<mtpTypeId>();
	for (const auto &id : state["requests"].cast<py::list>()) {
		requests.emplace(mtpTypeId(id.cast<uint32>()));
	}
	const auto updates = state["updates"].cast<bool>();
	auto updateTypes = base::flat_set<mtpTypeId>();
	auto updateAll = updates;
	if (state.contains("update_types")) {
		updateAll = state.contains("update_all")
			? state["update_all"].cast<bool>()
			: false;
		for (const auto &id : state["update_types"].cast<py::list>()) {
			updateTypes.emplace(mtpTypeId(id.cast<uint32>()));
		}
	}
	const auto sendMessage = state["send_message"].cast<bool>();
	RunOnMain([=, requests = std::move(requests), updateTypes = std::move(updateTypes)]() mutable {
		auto &s = S();
		s.requestHooks = std::move(requests);
		s.updateHooks = updates;
		s.updateHooksAll = updateAll;
		s.updateHookTypes = std::move(updateTypes);
		s.sendMessageHook = sendMessage;
	});
}

void SetMenuItems(const py::list &items) {
	auto parsed = std::vector<details::MenuItem>();
	for (const auto &item : items) {
		const auto d = item.cast<py::dict>();
		const auto get = [&](const char *key) {
			return QString::fromStdString(d[key].cast<std::string>());
		};
		parsed.push_back({
			.id = get("id"),
			.plugin = get("plugin"),
			.type = get("type"),
			.text = get("text"),
			.subtext = get("subtext"),
			.icon = get("icon"),
		});
	}
	RunOnMain([parsed = std::move(parsed)]() mutable {
		S().menuItems = std::move(parsed);
	});
}

int SendRequest(int account, py::bytes data, py::function callback) {
	if (!OnMainThread()) {
		LOG(("Plugins Error: send_request called off the main thread"));
		return 0;
	}
	const auto session = SessionByIndex(account);
	const auto body = FromBytes(data);
	if (!session || !body) {
		const auto held = Hold(std::move(callback));
		const auto reason = session ? "BAD_REQUEST" : "NO_SESSION";
		crl::on_main([=] {
			py::gil_scoped_acquire gil;
			try {
				(*held)(false, py::none(), 400, reason);
			} catch (const std::exception &e) {
				LogError("send_request callback", e);
			}
		});
		return 0;
	}
	auto request = MTP::details::SerializedRequest::Prepare(body->size());
	request->append(*body);

	const auto held = Hold(std::move(callback));
	const auto respond = [=](bool ok, const mtpBuffer *reply, int code, QString type) {
		if (!S().running) {
			return;
		}
		py::gil_scoped_acquire gil;
		try {
			(*held)(
				ok,
				reply ? py::object(ToBytes(*reply)) : py::none(),
				code,
				type.toStdString());
		} catch (const std::exception &e) {
			LogError("send_request callback", e);
		}
	};
	const auto requestId = MTP::details::GetNextRequestId();
	session->mtp().sendSerialized(
		requestId,
		std::move(request),
		MTP::ResponseHandler{
			.done = [=](const MTP::Response &response) {
				respond(true, &response.reply, 0, QString());
				return true;
			},
			.fail = [=](const MTP::Error &error, const MTP::Response &) {
				respond(false, nullptr, error.code(), error.type());
				return true;
			},
		},
		0,
		0,
		0);
	return requestId;
}

// A reply in a forum goes to the replied message's topic; a reply to a topic's
// root message is a message in that topic.
void ApplyReplyTo(not_null<PeerData*> peer, FullReplyTo &to, int64 replyTo) {
	to.messageId = FullMsgId(peer->id, MsgId(replyTo));
	if (const auto forum = peer->forum()) {
		if (const auto item = peer->owner().message(peer->id, MsgId(replyTo))) {
			to.topicRootId = item->topicRootId();
		} else if (forum->topicFor(MsgId(replyTo))) {
			to.topicRootId = MsgId(replyTo);
		}
	}
}

bool SendText(
		int account,
		int64 dialogId,
		const std::string &text,
		py::bytes entities,
		int64 replyTo,
		bool silent,
		int64 schedule) {
	if (!OnMainThread()) {
		LOG(("Plugins Error: send_text called off the main thread"));
		return false;
	}
	const auto session = SessionByIndex(account);
	const auto peer = session ? PeerByDialogId(session, dialogId) : nullptr;
	if (!peer) {
		LOG(("Plugins Error: send_text: unknown peer %1").arg(dialogId));
		return false;
	}
	auto options = Api::SendOptions();
	options.silent = silent;
	options.scheduled = TimeId(schedule);
	auto message = Api::MessageToSend(
		Api::SendAction(session->data().history(peer), options));
	message.textWithTags = TextFromPython(
		session,
		QString::fromStdString(text),
		entities);
	if (replyTo) {
		ApplyReplyTo(peer, message.action.replyTo, replyTo);
	}
	++S().sendingFromPlugin;
	session->api().sendMessage(std::move(message));
	--S().sendingFromPlugin;
	return true;
}

bool SendFile(
		int account,
		int64 dialogId,
		const std::string &path,
		const std::string &caption,
		py::bytes entities,
		bool asPhoto,
		int64 replyTo,
		bool silent,
		bool spoiler) {
	if (!OnMainThread()) {
		LOG(("Plugins Error: send_file called off the main thread"));
		return false;
	}
	const auto session = SessionByIndex(account);
	const auto peer = session ? PeerByDialogId(session, dialogId) : nullptr;
	if (!peer) {
		LOG(("Plugins Error: send_file: unknown peer %1").arg(dialogId));
		return false;
	}
	auto list = Storage::PrepareMediaList(
		QStringList{ QString::fromStdString(path) },
		st::sendMediaPreviewSize,
		session->premium());
	if (list.error != Ui::PreparedList::Error::None || list.files.empty()) {
		LOG(("Plugins Error: send_file: can't prepare %1").arg(
			QString::fromStdString(path)));
		return false;
	}
	auto &file = list.files.front();
	file.caption = TextFromPython(session, QString::fromStdString(caption), entities);
	file.spoiler = spoiler;
	auto options = Api::SendOptions();
	options.silent = silent;
	auto action = Api::SendAction(session->data().history(peer), options);
	if (replyTo) {
		ApplyReplyTo(peer, action.replyTo, replyTo);
	}
	const auto type = (asPhoto && file.type == Ui::PreparedFile::Type::Photo)
		? SendMediaType::Photo
		: SendMediaType::File;
	session->api().sendFiles(std::move(list), type, nullptr, action);
	return true;
}

// Several files at once, grouped into albums the way the send files box does.
bool SendAlbum(
		int account,
		int64 dialogId,
		const std::vector<std::string> &paths,
		const std::string &caption,
		py::bytes entities,
		bool asPhoto,
		int64 replyTo,
		bool silent) {
	if (!OnMainThread()) {
		LOG(("Plugins Error: send_album called off the main thread"));
		return false;
	}
	const auto session = SessionByIndex(account);
	const auto peer = session ? PeerByDialogId(session, dialogId) : nullptr;
	if (!peer || paths.empty()) {
		LOG(("Plugins Error: send_album: unknown peer %1").arg(dialogId));
		return false;
	}
	auto files = QStringList();
	for (const auto &path : paths) {
		files.push_back(QString::fromStdString(path));
	}
	auto list = Storage::PrepareMediaList(
		files,
		st::sendMediaPreviewSize,
		session->premium());
	if (list.error != Ui::PreparedList::Error::None || list.files.empty()) {
		LOG(("Plugins Error: send_album: can't prepare %1").arg(files.join(", ")));
		return false;
	}
	auto way = Ui::SendFilesWay();
	way.setGroupFiles(true);
	way.setSendImagesAsPhotos(asPhoto);
	auto groups = Ui::DivideByGroups(std::move(list), way, false);
	if (!groups.empty() && !groups.back().list.files.empty()) {
		auto &group = groups.back();
		auto &captioned = (group.type == Ui::AlbumType::PhotoVideo)
			? group.list.files.front()
			: group.list.files.back();
		captioned.caption = TextFromPython(
			session,
			QString::fromStdString(caption),
			entities);
	}
	auto options = Api::SendOptions();
	options.silent = silent;
	auto action = Api::SendAction(session->data().history(peer), options);
	if (replyTo) {
		ApplyReplyTo(peer, action.replyTo, replyTo);
	}
	const auto type = asPhoto ? SendMediaType::Photo : SendMediaType::File;
	for (auto &group : groups) {
		const auto album = (group.type != Ui::AlbumType::None)
			? std::make_shared<SendingAlbum>()
			: nullptr;
		session->api().sendFiles(std::move(group.list), type, album, action);
	}
	return true;
}

[[nodiscard]] QVariantMap ProxyToMap(const MTP::ProxyData &proxy) {
	using Type = MTP::ProxyData::Type;
	const auto type = (proxy.type == Type::Mtproto)
		? u"mtproto"_q
		: (proxy.type == Type::Http)
		? u"http"_q
		: (proxy.type == Type::Socks5)
		? u"socks5"_q
		: u"other"_q;
	return {
		{ u"type"_q, type },
		{ u"host"_q, proxy.host },
		{ u"port"_q, qint64(proxy.port) },
		{ u"user"_q, (proxy.type == Type::Mtproto) ? QString() : proxy.user },
		{ u"password"_q, (proxy.type == Type::Mtproto) ? QString() : proxy.password },
		{ u"secret"_q, (proxy.type == Type::Mtproto) ? proxy.password : QString() },
	};
}

[[nodiscard]] MTP::ProxyData ProxyFromMap(const QVariantMap &map) {
	using Type = MTP::ProxyData::Type;
	auto result = MTP::ProxyData();
	result.host = map.value(u"host"_q).toString();
	result.port = uint32(map.value(u"port"_q).toLongLong());
	const auto secret = map.value(u"secret"_q).toString();
	const auto type = map.value(u"type"_q).toString();
	if (!secret.isEmpty() || type == u"mtproto"_q) {
		result.type = Type::Mtproto;
		result.password = secret;
	} else {
		result.type = (type == u"http"_q) ? Type::Http : Type::Socks5;
		result.user = map.value(u"user"_q).toString();
		result.password = map.value(u"password"_q).toString();
	}
	return result;
}

QVariantMap ProxyState() {
	const auto &proxy = Core::App().settings().proxy();
	auto list = QVariantList();
	for (const auto &item : proxy.list()) {
		list.push_back(ProxyToMap(item));
	}
	return {
		{ u"enabled"_q, proxy.isEnabled() },
		{ u"current"_q, proxy.selected() ? ProxyToMap(proxy.selected()) : QVariantMap() },
		{ u"list"_q, list },
	};
}

void ProxyApply(const QVariantMap &spec, bool enabled) {
	using Settings = MTP::ProxyData::Settings;
	auto &proxy = Core::App().settings().proxy();
	const auto data = spec.isEmpty() ? proxy.selected() : ProxyFromMap(spec);
	if (data && !data.valid()) {
		LOG(("Plugins Error: invalid proxy %1:%2").arg(data.host).arg(data.port));
		return;
	}
	auto &list = proxy.list();
	if (data && ranges::find(list, data) == end(list)) {
		list.push_back(data);
	}
	Core::App().setCurrentProxy(data, enabled ? Settings::Enabled : Settings::Disabled);
	Core::App().saveSettingsDelayed();
}

void ProxyEdit(const QVariantMap &spec, bool add) {
	auto &list = Core::App().settings().proxy().list();
	const auto data = ProxyFromMap(spec);
	const auto i = ranges::find(list, data);
	if (add && i == end(list) && data.valid()) {
		list.push_back(data);
	} else if (!add && i != end(list)) {
		list.erase(i);
	}
	Core::App().saveSettingsDelayed();
}

// Downloaded media for plugins: a real file path, writing cache-only
// documents (voice messages and the like) out to the plugin cache dir.
[[nodiscard]] QString DocumentFilePath(
		not_null<DocumentData*> document,
		const std::shared_ptr<Data::DocumentMedia> &media) {
	if (const auto path = document->filepath(true); !path.isEmpty()) {
		return path;
	}
	const auto bytes = media ? media->bytes() : QByteArray();
	if (bytes.isEmpty()) {
		return QString();
	}
	const auto dir = cWorkingDir() + u"xogram/cache/media/"_q;
	QDir().mkpath(dir);
	const auto suffix = QFileInfo(document->filename()).suffix();
	const auto path = dir
		+ u"doc_%1"_q.arg(document->id)
		+ (suffix.isEmpty() ? QString() : u"."_q + suffix);
	if (!QFile::exists(path)) {
		auto file = QFile(path);
		if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) {
			return QString();
		}
	}
	return path;
}

void NotifyFileLoaded(int account, DocumentId id, const QString &path) {
	if (!S().running) {
		return;
	}
	py::gil_scoped_acquire gil;
	try {
		CallHost("file_loaded", account, int64(id), path.toStdString());
	} catch (const std::exception &e) {
		LogError("file_loaded", e);
	}
}

void CheckPendingFiles() {
	auto &pending = S().pendingFiles;
	struct Ready {
		int account = 0;
		DocumentId id = 0;
		QString path;
	};
	auto ready = std::vector<Ready>();
	for (auto i = pending.begin(); i != pending.end();) {
		const auto loaded = i->media && i->media->loaded();
		const auto failed = !i->media
			|| (!loaded && !i->media->owner()->loading());
		if (!loaded && !failed) {
			++i;
			continue;
		}
		ready.push_back({
			i->account,
			i->id,
			loaded ? DocumentFilePath(i->media->owner(), i->media) : QString(),
		});
		i = pending.erase(i);
	}
	for (const auto &entry : ready) {
		NotifyFileLoaded(entry.account, entry.id, entry.path);
	}
}

void WatchDownloads(not_null<Main::Session*> session) {
	if (!S().watchedSessions.emplace(session).second) {
		return;
	}
	session->downloaderTaskFinished(
	) | rpl::on_next(CheckPendingFiles, session->lifetime());
	session->lifetime().add([=] {
		S().watchedSessions.remove(session);
		auto &pending = S().pendingFiles;
		auto cancelled = std::vector<std::pair<int, DocumentId>>();
		for (auto i = pending.begin(); i != pending.end();) {
			if (i->session == session.get()) {
				cancelled.emplace_back(i->account, i->id);
				i = pending.erase(i);
			} else {
				++i;
			}
		}
		for (const auto &[account, id] : cancelled) {
			NotifyFileLoaded(account, id, QString());
		}
	});
}

// Returns the path right away when the document is already available.
QString LoadDocument(
		int account,
		const mtpBuffer &serialized,
		int64 dialogId,
		int64 msgId) {
	const auto session = SessionByIndex(account);
	auto parsed = MTPDocument();
	auto from = serialized.constData();
	if (!session || !parsed.read(from, from + serialized.size())) {
		LOG(("Plugins Error: load_document: bad document"));
		return QString();
	}
	const auto document = session->data().processDocument(parsed);
	const auto id = document->id;
	if (document->isNull()) {
		LOG(("Plugins Error: load_document: unknown document %1").arg(id));
		return QString();
	}
	auto media = document->createMediaView();
	if (media->loaded()) {
		return DocumentFilePath(document, media);
	}
	const auto peer = PeerByDialogId(session, dialogId);
	const auto origin = (peer && msgId)
		? Data::FileOrigin(Data::FileOriginMessage(peer->id, MsgId(msgId)))
		: Data::FileOrigin();
	WatchDownloads(session);
	S().pendingFiles.push_back({ account, id, session, std::move(media) });
	document->save(origin, QString());
	return QString();
}

QVariantList DialogsList(int account, int folderId) {
	auto result = QVariantList();
	const auto session = SessionByIndex(account);
	if (!session) {
		return result;
	}
	auto &owner = session->data();
	const auto folder = folderId ? owner.folderLoaded(FolderId(folderId)) : nullptr;
	if (folderId && !folder) {
		return result;
	}
	for (const auto &row : *owner.chatsList(folder)->indexed()) {
		const auto history = row->history();
		if (!history) {
			continue;
		}
		const auto peer = history->peer;
		result.push_back(QVariantMap{
			{ u"id"_q, qint64(DialogId(peer)) },
			{ u"type"_q, QString::fromLatin1(PeerType(peer)) },
			{ u"unread_count"_q, history->unreadCount() },
			{ u"pinned"_q, history->isPinnedDialog(FilterId()) },
			{ u"folder_id"_q, history->folder() ? int(history->folder()->id()) : 0 },
			{ u"muted"_q, owner.notifySettings().isMuted(peer) },
			{ u"top_message"_q, qint64(history->lastMessage()
				? history->lastMessage()->id.bare
				: 0) },
		});
	}
	return result;
}

QVariantMap PeerFull(int account, int64 dialogId) {
	const auto session = SessionByIndex(account);
	const auto peer = session ? PeerByDialogId(session, dialogId) : nullptr;
	if (!peer) {
		return {};
	}
	auto result = QVariantMap{
		{ u"id"_q, qint64(DialogId(peer)) },
		{ u"type"_q, QString::fromLatin1(PeerType(peer)) },
		{ u"about"_q, peer->about() },
		{ u"muted"_q, session->data().notifySettings().isMuted(peer) },
	};
	if (const auto user = peer->asUser()) {
		result.insert(u"common_chats_count"_q, user->commonChatsCount());
	} else if (const auto channel = peer->asChannel()) {
		result.insert(u"participants_count"_q, channel->membersCount());
	}
	return result;
}

PYBIND11_EMBEDDED_MODULE(_xogram, m) {
	py::class_<NativeAesCtr>(m, "AesCtr")
		.def(py::init<py::bytes, py::bytes>())
		.def("update", &NativeAesCtr::update);
	m.def("ws_proxy_notify", [] {
		Fn<void()> notify;
		{
			QMutexLocker lock(&S().wsNotifyMutex);
			notify = S().wsProxyNotify;
		}
		if (notify) {
			crl::on_main(std::move(notify));
		}
	});
	m.def("log", [](const std::string &level, const std::string &tag, const std::string &message) {
		const auto text = u"Plugin [%1] %2: %3"_q.arg(
			QString::fromStdString(level),
			QString::fromStdString(tag),
			QString::fromStdString(message));
		if (level == "debug") {
			DEBUG_LOG((text));
		} else {
			LOG((text));
		}
	});
	m.def("paths", [] {
		const auto data = cWorkingDir() + u"xogram/"_q;
		auto result = py::dict();
		result["data"] = data.toStdString();
		result["plugins"] = (data + u"plugins"_q).toStdString();
		result["cache"] = (data + u"cache"_q).toStdString();
		result["python"] = S().pythonDir.toStdString();
		return result;
	});
	m.def("app_version", [] { return std::string(AppVersionStr); });
	m.def("language", [] { return Lang::Id().toStdString(); });
	m.def("call_on_main", [](py::function fn, int delayMs) {
		const auto held = Hold(std::move(fn));
		const auto run = [=] {
			if (!S().running) {
				return;
			}
			py::gil_scoped_acquire gil;
			try {
				(*held)();
			} catch (const std::exception &e) {
				LogError("call_on_main", e);
			}
		};
		crl::on_main([=] {
			if (delayMs > 0) {
				QTimer::singleShot(delayMs, QCoreApplication::instance(), run);
			} else {
				run();
			}
		});
	}, py::arg("fn"), py::arg("delay_ms") = 0);
	m.def("set_hooks", &SetHooks);
	m.def("set_menu_items", &SetMenuItems);
	m.def("send_request", &SendRequest);
	m.def("accounts", [] {
		return OnMainSync([] {
			auto result = std::vector<int>();
			for (const auto &[index, account] : Core::App().domain().accounts()) {
				if (account->sessionExists()) {
					result.push_back(index);
				}
			}
			return result;
		});
	});
	m.def("current_account", [] {
		return OnMainSync([] {
			if (!Core::App().domain().started()) {
				return 0;
			}
			const auto active = &Core::App().domain().active();
			for (const auto &[index, account] : Core::App().domain().accounts()) {
				if (account.get() == active) {
					return index;
				}
			}
			return 0;
		});
	});
	m.def("self_user", [](int account) -> py::object {
		const auto map = OnMainSync([=] {
			const auto session = SessionByIndex(account);
			return session ? PeerMap(session->user()) : QVariantMap();
		});
		return map.isEmpty() ? py::none() : FromVariant(map);
	});
	m.def("peer_info", [](int account, int64 dialogId) -> py::object {
		const auto map = OnMainSync([=] {
			const auto session = SessionByIndex(account);
			const auto peer = session ? PeerByDialogId(session, dialogId) : nullptr;
			return peer ? PeerMap(peer) : QVariantMap();
		});
		return map.isEmpty() ? py::none() : FromVariant(map);
	});
	m.def("input_peer", [](int account, int64 dialogId) -> py::object {
		const auto buffer = OnMainSync([=] {
			const auto session = SessionByIndex(account);
			const auto peer = session ? PeerByDialogId(session, dialogId) : nullptr;
			auto result = mtpBuffer();
			if (peer) {
				peer->input().write(result);
			}
			return result;
		});
		return buffer.isEmpty() ? py::none() : py::object(ToBytes(buffer));
	});
	m.def("proxy_state", [] {
		return FromVariant(OnMainSync([] { return ProxyState(); }));
	});
	m.def("proxy_apply", [](py::object spec, bool enabled) {
		const auto map = spec.is_none() ? QVariantMap() : ToVariant(spec).toMap();
		RunOnMain([=] { ProxyApply(map, enabled); });
	});
	m.def("proxy_edit", [](py::dict spec, bool add) {
		const auto map = ToVariant(spec).toMap();
		RunOnMain([=] { ProxyEdit(map, add); });
	});
	m.def("open_username", [](const std::string &username) {
		const auto name = QString::fromStdString(username);
		RunOnMain([=] {
			if (const auto controller = details::ActiveController()) {
				controller->showPeerByLink(Window::PeerByLinkInfo{
					.usernameOrId = name,
				});
			}
		});
	});
	m.def("load_document", [](int account, py::bytes document, int64 dialogId, int64 msgId) {
		const auto buffer = FromBytes(document);
		if (!buffer) {
			return std::string();
		}
		return OnMainSync([=] {
			return LoadDocument(account, *buffer, dialogId, msgId);
		}).toStdString();
	});
	m.def("document_path", [](int account, int64 id) {
		return OnMainSync([=] {
			const auto session = SessionByIndex(account);
			if (!session) {
				return QString();
			}
			const auto document = session->data().document(DocumentId(id));
			const auto media = document->activeMediaView();
			return (media && media->loaded())
				? DocumentFilePath(document, media)
				: document->filepath(true);
		}).toStdString();
	});
	m.def("dialogs", [](int account, int folderId) {
		return FromVariant(OnMainSync([=] {
			return DialogsList(account, folderId);
		}));
	});
	m.def("peer_full", [](int account, int64 dialogId) -> py::object {
		const auto map = OnMainSync([=] { return PeerFull(account, dialogId); });
		return map.isEmpty() ? py::none() : FromVariant(map);
	});
	m.def("send_text", &SendText);
	m.def("send_file", &SendFile);
	m.def("send_album", &SendAlbum);
	m.def("toast", [](const std::string &text, const std::string &) {
		const auto value = QString::fromStdString(text);
		RunOnMain([=] { details::ShowToast(value); });
	}, py::arg("text"), py::arg("kind") = "info");
	m.def("current_chat", []() -> py::object {
		const auto map = OnMainSync([] {
			const auto controller = details::ActiveController();
			const auto peer = controller
				? controller->activeChatCurrent().peer()
				: nullptr;
			return peer
				? QVariantMap{
					{ u"account"_q, IndexOf(&peer->session()) },
					{ u"peer"_q, qint64(DialogId(peer)) },
				}
				: QVariantMap();
		});
		return map.isEmpty() ? py::none() : FromVariant(map);
	});
	m.def("notes_state", []() -> py::object {
		const auto map = OnMainSync([] { return details::NotesContext(); });
		return FromVariant(map);
	});
	m.def("notes_edit", [](const std::string &action, const std::string &text) {
		const auto a = QString::fromStdString(action);
		const auto t = QString::fromStdString(text);
		return OnMainSync([=] {
			const auto &bridge = details::CurrentNotesBridge();
			return bridge.edit ? bridge.edit(a, t) : false;
		});
	});
	m.def("notes_open", [](const std::string &path) {
		const auto p = QString::fromStdString(path);
		return OnMainSync([=] {
			const auto &bridge = details::CurrentNotesBridge();
			return bridge.open ? bridge.open(p) : false;
		});
	});
	m.def("set_clipboard", [](const std::string &text) {
		const auto value = QString::fromStdString(text);
		RunOnMain([=] { QGuiApplication::clipboard()->setText(value); });
	});
	m.def("open_url", [](const std::string &url) {
		const auto value = QString::fromStdString(url);
		RunOnMain([=] { File::OpenUrl(value); });
	});
	m.def("show_alert", [](py::dict spec, py::function callback) {
		const auto held = Hold(std::move(callback));
		const auto map = ToVariant(spec).toMap();
		RunOnMain([=] { details::ShowAlert(map, [=](QString kind, int index) {
			py::gil_scoped_acquire gil;
			try {
				(*held)(kind.toStdString(), index);
			} catch (const std::exception &e) {
				LogError("alert callback", e);
			}
		}); });
	});
	m.def("catalog_changed", [] {
		crl::on_main([] { S().catalogChanged.fire({}); });
	});
	m.def("open_plugin_settings", [](const std::string &id) {
		const auto plugin = QString::fromStdString(id);
		crl::on_main([=] { details::ShowPluginSettings(plugin); });
	});
	m.def("notify_gifts_changed", [](int account, int64 peerBareId) {
		RunOnMain([=] {
			const auto session = SessionByIndex(account);
			if (!session) return;
			PeerData *peer = session->user().get();
			if (peerBareId > 0) {
				if (const auto found = session->data().userLoaded(UserId(peerBareId))) {
					peer = found;
				}
			}
			session->recentSharedGifts().clearLastRequestTime(peer);
			session->data().nextForUpgradeGiftInvalidate(peer);
			session->data().notifyGiftUpdate({
				.action = Data::GiftUpdate::Action::HostChange,
			});
		});
	}, py::arg("account") = 0, py::arg("peer_id") = 0);
	m.def("set_local_stars_balance", [](int account, int64 amount) {
		RunOnMain([=] {
			const auto session = SessionByIndex(account);
			if (!session) return;
			session->credits().apply(CreditsAmount(std::max<int64>(0, amount)));
		});
	}, py::arg("account") = 0, py::arg("amount") = 0);
	m.def("register_community_peer", [](
			int64 bareId,
			const std::string &role,
			const std::string &label,
			int giftsCount) {
		const auto r = QString::fromStdString(role);
		const auto l = QString::fromStdString(label);
		RunOnMain([=] {
			Xogram::Community::RegisterPeer(bareId, r, l, u"p2p"_q, giftsCount);
		});
	}, py::arg("user_id"), py::arg("role") = "friend", py::arg("label") = "", py::arg("gifts_count") = 0);
	m.def("list_community_peers", []() -> py::object {
		const auto list = OnMainSync([] {
			QVariantList out;
			for (const auto &p : Xogram::Community::AllKnownPeers()) {
				out.push_back(QVariantMap{
					{ u"id"_q, qint64(p.bareId) },
					{ u"role"_q, p.role },
					{ u"label"_q, p.label },
					{ u"source"_q, p.source },
					{ u"gifts_count"_q, p.giftsCount },
				});
			}
			return out;
		});
		return FromVariant(QVariant(list));
	});
}

[[nodiscard]] QString FindPythonDir() {
	const auto env = qEnvironmentVariable("XOGRAM_PYTHON_DIR");
	auto candidates = QStringList();
	if (!env.isEmpty()) {
		candidates.push_back(env);
	}
	candidates.push_back(cExeDir() + u"python"_q); // portable / Windows layout
	candidates.push_back(cExeDir() + u"../share/xogram/python"_q);
	candidates.push_back(u"/usr/share/xogram/python"_q);
#ifdef XOGRAM_PYTHON_SOURCE_DIR
	candidates.push_back(QString::fromUtf8(XOGRAM_PYTHON_SOURCE_DIR));
#endif // XOGRAM_PYTHON_SOURCE_DIR
	for (const auto &dir : candidates) {
		if (QFile::exists(dir + u"/xogram_runtime/host.py"_q)) {
			return QDir(dir).canonicalPath();
		}
	}
	return QString();
}

} // namespace

// Developer aid: XOGRAM_SCREENSHOT=/path/prefix saves the main window as
// prefix0.png, prefix1.png… after XOGRAM_SCREENSHOT_DELAYS (ms, comma
// separated). Works with QT_QPA_PLATFORM=offscreen, no display needed.
void StartDebugScreenshots() {
	static auto started = false;
	const auto prefix = qEnvironmentVariable("XOGRAM_SCREENSHOT");
	if (started || prefix.isEmpty()) {
		return;
	}
	started = true;
	const auto delays = qEnvironmentVariable(
		"XOGRAM_SCREENSHOT_DELAYS",
		u"8000"_q).split(',', Qt::SkipEmptyParts);
	for (auto i = 0; i != int(delays.size()); ++i) {
		const auto path = prefix + QString::number(i) + u".png"_q;
		base::call_delayed(delays[i].trimmed().toInt(), [=] {
			const auto window = Core::App().activePrimaryWindow();
			if (window) {
				window->widget()->grab().save(path);
				LOG(("xogram: screenshot saved to %1").arg(path));
			}
		});
	}
}

void Start() {
	auto &s = S();
	StartDebugScreenshots();
	if (s.running || qEnvironmentVariableIsSet("XOGRAM_NO_PLUGINS")) {
		return;
	}
	s.pythonDir = FindPythonDir();
	if (s.pythonDir.isEmpty()) {
		LOG(("Plugins Error: python runtime directory not found"));
		return;
	}
	try {
		// Configure portable PYTHONHOME for Windows Portable (python_home/) or AppImage (../lib/python3.*)
		// so embedded Python, plugins, and bundled tg-ws-proxy work with ZERO system Python installed!
		if (qEnvironmentVariableIsEmpty("PYTHONHOME")) {
			const auto winPyHome = QDir::cleanPath(cExeDir() + u"python_home"_q);
			const auto appImgRoot = QDir::cleanPath(cExeDir() + u".."_q);
			if (QDir(winPyHome).exists()) {
				qputenv("PYTHONHOME", QDir::toNativeSeparators(winPyHome).toUtf8());
			} else if (!QDir(appImgRoot + u"/lib"_q).entryList({ u"python3.*"_q }, QDir::Dirs).isEmpty()) {
				qputenv("PYTHONHOME", appImgRoot.toUtf8());
			}
		}
#ifdef Q_OS_WIN
		// tdesktop's InitDynamicLibraries() locks DLL search to System32 only; allow bundled
		// python_home/ and python_home/DLLs/ (while still blocking CWD hijack) so .pyd extensions
		// (_ssl, cryptography, lxml, PIL) can load libssl-3.dll / libcrypto-3.dll / libffi-8.dll.
		{
			using SetDefDirsFn = int (__stdcall *)(unsigned long);
			using AddDllDirFn = void * (__stdcall *)(const wchar_t *);
			if (const auto setDef = reinterpret_cast<SetDefDirsFn>(
					QLibrary::resolve(u"kernel32"_q, "SetDefaultDllDirectories"))) {
				// LOAD_LIBRARY_SEARCH_DEFAULT_DIRS (0x1000) = AppDir | System32 | UserDirs
				(void)setDef(0x00001000UL);
			}
			if (const auto addDir = reinterpret_cast<AddDllDirFn>(
					QLibrary::resolve(u"kernel32"_q, "AddDllDirectory"))) {
				for (const auto &rel : { u""_q, u"python_home"_q, u"python_home/DLLs"_q }) {
					const auto dirPath = QDir::cleanPath(cExeDir() + rel);
					if (QDir(dirPath).exists()) {
						const auto native = QDir::toNativeSeparators(dirPath).toStdWString();
						(void)addDir(native.c_str());
					}
				}
			}
		}
#endif // Q_OS_WIN
		py::initialize_interpreter(false);
		{
#ifdef Q_OS_WIN
			try {
				auto osMod = py::module_::import("os");
				if (py::hasattr(osMod, "add_dll_directory")) {
					for (const auto &rel : { u""_q, u"python_home"_q, u"python_home/DLLs"_q }) {
						const auto dirPath = QDir::cleanPath(cExeDir() + rel);
						if (QDir(dirPath).exists()) {
							(void)osMod.attr("add_dll_directory")(
								QDir::toNativeSeparators(dirPath).toStdString());
						}
					}
				}
			} catch (...) {
			}
#endif // Q_OS_WIN
			auto sys = py::module_::import("sys");
			auto argv = py::list();
			argv.append("xogram");
			sys.attr("argv") = argv;
			auto path = sys.attr("path").cast<py::list>();
			path.insert(0, s.pythonDir.toStdString());
			const auto site = cWorkingDir() + u"xogram/site-packages"_q;
			path.append(site.toStdString());
			s.host = new py::object(py::module_::import("xogram_runtime.host"));
			s.running = CallHost("start").cast<bool>();
		}
		s.mainThreadState = PyEval_SaveThread();
	} catch (const std::exception &e) {
		LogError("start", e);
		s.running = false;
		if (Py_IsInitialized() && PyGILState_Check()) {
			s.mainThreadState = PyEval_SaveThread();
		}
		return;
	}
	LOG(("Plugins: python %1 from %2, runtime %3").arg(
		QString::fromUtf8(Py_GetVersion()).split(' ').front(),
		s.pythonDir,
		s.running ? u"started"_q : u"failed"_q));
	QObject::connect(
		QCoreApplication::instance(),
		&QCoreApplication::aboutToQuit,
		[] { Shutdown(); });
}

void LoadPlugins() {
	if (!S().running) {
		return;
	}
	{
		py::gil_scoped_acquire gil;
		try {
			CallHost("load_plugins");
		} catch (const std::exception &e) {
			LogError("load_plugins", e);
		}
	}
	details::NotifyPluginsStateChanged();
	// The catalog is checked a minute after the start and every six hours,
	// so installed plugins get their updates (if that is switched on).
	// Never destroyed: it lives as long as the app.
	static const auto checks = new base::Timer([] {
		if (details::CatalogAutoUpdate()) {
			details::CatalogRefresh();
		}
	});
	base::call_delayed(60 * 1000, [] {
		if (details::CatalogAutoUpdate()) {
			details::CatalogRefresh();
		}
		checks->callEach(6 * 60 * 60 * 1000);
	});
}

void Shutdown() {
	auto &s = S();
	if (!s.running) {
		return;
	}
	s.running = false;
	s.requestHooks.clear();
	s.trackedResponses.clear();
	s.trackedOrder.clear();
	s.updateHooks = s.updateHooksAll = s.sendMessageHook = false;
	s.updateHookTypes.clear();
	s.menuItems.clear();
	s.pendingFiles.clear();
	{
		QMutexLocker lock(&s.wsNotifyMutex);
		s.wsProxyNotify = nullptr;
	}
	py::gil_scoped_acquire gil;
	if (s.wsProxyLoaded) {
		s.wsProxyLoaded = false;
		try {
			py::module_::import("xogram_ws_proxy").attr("stop")();
		} catch (const std::exception &e) {
			LogError("ws_proxy.stop", e);
		}
	}
	try {
		CallHost("shutdown");
	} catch (const std::exception &e) {
		LogError("shutdown", e);
	}
}

PythonPaths CurrentPythonPaths() {
	auto result = PythonPaths{
		.sitePackages = cWorkingDir() + u"xogram/site-packages"_q,
	};
	if (S().running) {
		py::gil_scoped_acquire gil;
		try {
			const auto map = ToVariant(CallHost("python_paths")).toMap();
			result.executable = map.value(u"executable"_q).toString();
			if (!map.value(u"site_packages"_q).toString().isEmpty()) {
				result.sitePackages = map.value(u"site_packages"_q).toString();
			}
		} catch (const std::exception &e) {
			LogError("python_paths", e);
		}
	}
	if (result.executable.isEmpty()) {
		const QStringList bundledCands = {
			cExeDir() + u"python_home/python.exe"_q,
			cExeDir() + u"python_home/bin/python3"_q,
			cExeDir() + u"python3"_q,
		};
		for (const auto &cand : bundledCands) {
			if (QFileInfo::exists(cand)) {
				result.executable = QDir::cleanPath(cand);
				break;
			}
		}
	}
	if (result.executable.isEmpty()) {
		for (const auto name : { "python3", "python" }) {
			result.executable = QStandardPaths::findExecutable(
				QString::fromLatin1(name));
			if (!result.executable.isEmpty()) {
				break;
			}
		}
	}
	return result;
}

bool Running() {
	return S().running;
}

bool HasRequestHook(mtpTypeId type) {
	const auto &s = S();
	return s.running && s.requestHooks.contains(type);
}

Filter FilterRequest(
		not_null<MTP::Instance*> instance,
		mtpRequestId requestId,
		mtpBuffer &body) {
	const auto account = IndexOf(instance);
	if (!account) {
		return Filter::Pass;
	}
	py::gil_scoped_acquire gil;
	try {
		const auto result = CallHost(
			"pre_request",
			*account,
			requestId,
			ToBytes(body));
		auto &tracked = S().trackedResponses;
		auto &order = S().trackedOrder;
		if (tracked.emplace(requestId).second) {
			order.push_back(requestId);
			while (tracked.size() > 5000 && !order.empty()) {
				const auto oldest = order.front();
				order.pop_front();
				tracked.remove(oldest);
			}
		}
		if (result.is_none()) {
			return Filter::Pass;
		} else if (py::isinstance<py::bool_>(result)) {
			S().trackedResponses.remove(requestId);
			return Filter::Cancel;
		} else if (py::isinstance<py::tuple>(result)) {
			const auto tup = result.cast<py::tuple>();
			if (tup.size() == 2 && tup[0].cast<std::string>() == "respond") {
				if (const auto reply = FromBytes(tup[1].cast<py::bytes>())) {
					S().trackedResponses.remove(requestId);
					body = *reply;
					return Filter::Respond;
				}
			}
		} else if (const auto replaced = FromBytes(result.cast<py::bytes>())) {
			body = *replaced;
			return Filter::Replace;
		}
	} catch (const std::exception &e) {
		LogError("pre_request", e);
	}
	return Filter::Pass;
}

bool TracksResponse(mtpRequestId requestId) {
	return S().trackedResponses.contains(requestId);
}

Filter FilterResponse(
		not_null<MTP::Instance*> instance,
		mtpRequestId requestId,
		mtpBuffer &reply) {
	S().trackedResponses.remove(requestId);
	const auto account = IndexOf(instance);
	if (!account || !S().running) {
		return Filter::Pass;
	}
	py::gil_scoped_acquire gil;
	try {
		auto result = py::object();
		if (!reply.isEmpty() && reply[0] == mtpc_rpc_error) {
			auto error = MTPRpcError();
			auto from = reply.constData();
			if (!error.read(from, from + reply.size())) {
				return Filter::Pass;
			}
			const auto &data = error.c_rpc_error();
			result = CallHost(
				"post_request",
				*account,
				requestId,
				py::none(),
				data.verror_code().v,
				qs(data.verror_message()).toStdString());
		} else {
			result = CallHost(
				"post_request",
				*account,
				requestId,
				ToBytes(reply),
				0,
				std::string());
		}
		if (result.is_none()) {
			return Filter::Pass;
		} else if (py::isinstance<py::bool_>(result)) {
			return Filter::Cancel;
		} else if (const auto replaced = FromBytes(result.cast<py::bytes>())) {
			reply = *replaced;
			return Filter::Replace;
		}
	} catch (const std::exception &e) {
		LogError("post_request", e);
	}
	return Filter::Pass;
}

[[nodiscard]] bool MatchesUpdateHooks(const MTPUpdates &updates) {
	const auto &s = S();
	if (!s.updateHooks) {
		return false;
	} else if (s.updateHooksAll || s.updateHookTypes.contains(updates.type())) {
		return true;
	} else if (s.updateHookTypes.empty()) {
		return false;
	}
	const auto hasAny = [&](const QVector<MTPUpdate> &list) {
		for (const auto &item : list) {
			if (s.updateHookTypes.contains(item.type())) {
				return true;
			}
		}
		return false;
	};
	switch (updates.type()) {
	case mtpc_updates:
		return hasAny(updates.c_updates().vupdates().v);
	case mtpc_updatesCombined:
		return hasAny(updates.c_updatesCombined().vupdates().v);
	case mtpc_updateShort:
		return s.updateHookTypes.contains(
			updates.c_updateShort().vupdate().type());
	default:
		return false;
	}
}

Filter FilterUpdates(
		not_null<Main::Session*> session,
		const MTPUpdates &updates,
		MTPUpdates &replaced) {
	if (!S().running || !MatchesUpdateHooks(updates)) {
		return Filter::Pass;
	}
	py::gil_scoped_acquire gil;
	try {
		const auto result = CallHost(
			"updates",
			IndexOf(session),
			Serialize(updates));
		if (result.is_none()) {
			return Filter::Pass;
		} else if (py::isinstance<py::bool_>(result)) {
			return Filter::Cancel;
		} else if (auto parsed = Deserialize<MTPUpdates>(result.cast<py::bytes>())) {
			replaced = std::move(*parsed);
			return Filter::Replace;
		}
		LOG(("Plugins Error: updates hook returned unparsable data"));
	} catch (const std::exception &e) {
		LogError("updates", e);
	}
	return Filter::Pass;
}

template <typename Type>
Filter FilterDifferenceImpl(
		not_null<Main::Session*> session,
		const Type &difference,
		Type &replaced) {
	if (!S().running || !S().updateHooks) {
		return Filter::Pass;
	}
	py::gil_scoped_acquire gil;
	try {
		const py::object result = CallHost(
			"difference",
			IndexOf(session),
			Serialize(difference));
		if (py::isinstance<py::bytes>(result)) {
			if (auto parsed = Deserialize<Type>(result.cast<py::bytes>())) {
				replaced = std::move(*parsed);
				return Filter::Replace;
			}
			LOG(("Plugins Error: difference hook returned unparsable data"));
		}
	} catch (const std::exception &e) {
		LogError("difference", e);
	}
	return Filter::Pass;
}

Filter FilterDifference(
		not_null<Main::Session*> session,
		const MTPupdates_Difference &difference,
		MTPupdates_Difference &replaced) {
	return FilterDifferenceImpl(session, difference, replaced);
}

Filter FilterDifference(
		not_null<Main::Session*> session,
		const MTPupdates_ChannelDifference &difference,
		MTPupdates_ChannelDifference &replaced) {
	return FilterDifferenceImpl(session, difference, replaced);
}

Filter FilterSendMessage(
		not_null<Main::Session*> session,
		Api::MessageToSend &message) {
	const auto &s = S();
	if (!s.running || !s.sendMessageHook || s.sendingFromPlugin) {
		return Filter::Pass;
	}
	const auto peer = message.action.history->peer;
	py::gil_scoped_acquire gil;
	try {
		auto params = py::dict();
		params["peer"] = DialogId(peer);
		params["peer_type"] = PeerType(peer);
		params["message"] = message.textWithTags.text.toStdString();
		params["entities"] = EntitiesToPython(
			session,
			TextUtilities::ConvertTextTagsToEntities(message.textWithTags.tags));
		params["reply_to_msg_id"] = int64(message.action.replyTo.messageId.msg.bare);
		const auto wasSilent = message.action.options.sendSilent();
		params["silent"] = wasSilent;
		params["schedule_date"] = int64(message.action.options.scheduled);
		const auto result = CallHost("send_message", IndexOf(session), params);
		if (result.is_none()) {
			return Filter::Pass;
		} else if (py::isinstance<py::bool_>(result)) {
			return Filter::Cancel;
		}
		const auto changes = result.cast<py::dict>();
		message.textWithTags = TextFromPython(
			session,
			QString::fromStdString(changes["message"].cast<std::string>()),
			changes["entities"].cast<py::bytes>());
		const auto newSilent = changes["silent"].cast<bool>();
		if (newSilent != wasSilent) {
			message.action.options.silent = newSilent;
		}
		message.action.options.scheduled = TimeId(
			changes["schedule_date"].cast<int64>());
		return Filter::Replace;
	} catch (const std::exception &e) {
		LogError("send_message", e);
	}
	return Filter::Pass;
}

namespace details {

std::vector<PluginEntry> ListPlugins() {
	auto result = std::vector<PluginEntry>();
	if (!S().running) {
		return result;
	}
	py::gil_scoped_acquire gil;
	try {
		for (const auto &item : CallHost("list_plugins")) {
			const auto map = ToVariant(item).toMap();
			result.push_back({
				.id = map["id"].toString(),
				.name = map["name"].toString(),
				.description = map["description"].toString(),
				.author = map["author"].toString(),
				.version = map["version"].toString(),
				.error = map["error"].toString(),
				.warning = map["warning"].toString(),
				.enabled = map["enabled"].toBool(),
				.loaded = map["loaded"].toBool(),
				.androidOnly = map["android_only"].toBool(),
				.hasSettings = map["has_settings"].toBool(),
				.guarded = map["guarded"].toBool(),
			});
		}
	} catch (const std::exception &e) {
		LogError("list_plugins", e);
	}
	return result;
}

bool IsPluginEnabled(const QString &id) {
	if (!S().running) {
		return false;
	}
	py::gil_scoped_acquire gil;
	try {
		return CallHost("is_plugin_enabled", id.toStdString()).cast<bool>();
	} catch (const std::exception &e) {
		LogError("is_plugin_enabled", e);
	}
	return false;
}

bool SetEnabled(const QString &id, bool enabled) {
	if (!S().running) {
		return false;
	}
	auto ok = false;
	{
		py::gil_scoped_acquire gil;
		try {
			ok = CallHost("set_enabled", id.toStdString(), enabled).cast<bool>();
		} catch (const std::exception &e) {
			LogError("set_enabled", e);
		}
	}
	NotifyPluginsStateChanged();
	return ok;
}

void SetGuarded(const QString &id, bool guarded) {
	if (!S().running) {
		return;
	}
	py::gil_scoped_acquire gil;
	try {
		CallHost("set_guarded", id.toStdString(), guarded);
	} catch (const std::exception &e) {
		LogError("set_guarded", e);
	}
}

QVariantMap InstallPlugin(const QString &path) {
	if (!S().running) {
		return { { u"ok"_q, false }, { u"error"_q, u"Plugins are not running"_q } };
	}
	auto result = QVariantMap();
	{
		py::gil_scoped_acquire gil;
		try {
			result = ToVariant(CallHost("install", path.toStdString())).toMap();
		} catch (const std::exception &e) {
			LogError("install", e);
			return { { u"ok"_q, false }, { u"error"_q, QString::fromUtf8(e.what()) } };
		}
	}
	NotifyPluginsStateChanged();
	return result;
}

QVariantMap CatalogState() {
	if (!S().running) {
		return {};
	}
	py::gil_scoped_acquire gil;
	try {
		return ToVariant(CallHost("catalog_state")).toMap();
	} catch (const std::exception &e) {
		LogError("catalog_state", e);
	}
	return {};
}

void CatalogRefresh() {
	if (!S().running) {
		return;
	}
	py::gil_scoped_acquire gil;
	try {
		CallHost("catalog_refresh");
	} catch (const std::exception &e) {
		LogError("catalog_refresh", e);
	}
}

bool CatalogAutoUpdate() {
	if (!S().running) {
		return false;
	}
	py::gil_scoped_acquire gil;
	try {
		return CallHost("catalog_auto_update").cast<bool>();
	} catch (const std::exception &e) {
		LogError("catalog_auto_update", e);
	}
	return false;
}

void SetCatalogAutoUpdate(bool enabled) {
	if (!S().running) {
		return;
	}
	py::gil_scoped_acquire gil;
	try {
		CallHost("catalog_auto_update", enabled);
	} catch (const std::exception &e) {
		LogError("catalog_auto_update", e);
	}
}

QString CatalogPath(const QString &id) {
	if (!S().running) {
		return QString();
	}
	py::gil_scoped_acquire gil;
	try {
		return QString::fromStdString(
			CallHost("catalog_path", id.toStdString()).cast<std::string>());
	} catch (const std::exception &e) {
		LogError("catalog_path", e);
	}
	return QString();
}

QVariantMap CatalogSubmit(const QString &path) {
	if (!S().running) {
		return { { u"ok"_q, false }, { u"error"_q, u"The plugin runtime is not running."_q } };
	}
	py::gil_scoped_acquire gil;
	try {
		return ToVariant(CallHost("catalog_submit", path.toStdString())).toMap();
	} catch (const std::exception &e) {
		LogError("catalog_submit", e);
		return { { u"ok"_q, false }, { u"error"_q, QString::fromUtf8(e.what()) } };
	}
}

QString CatalogModerate(int64 messageId, bool approve) {
	if (!S().running) {
		return u"The plugin runtime is not running."_q;
	}
	py::gil_scoped_acquire gil;
	try {
		const auto result = ToVariant(
			CallHost("catalog_moderate", messageId, approve)).toMap();
		return result[u"ok"_q].toBool()
			? QString()
			: result[u"error"_q].toString();
	} catch (const std::exception &e) {
		LogError("catalog_moderate", e);
		return QString::fromUtf8(e.what());
	}
}

QVariantMap CatalogKey(const QString &action, const QString &path) {
	if (!S().running) {
		return { { u"ok"_q, false }, { u"error"_q, u"The plugin runtime is not running."_q } };
	}
	py::gil_scoped_acquire gil;
	try {
		return ToVariant(CallHost(
			"catalog_key",
			action.toStdString(),
			path.toStdString())).toMap();
	} catch (const std::exception &e) {
		LogError("catalog_key", e);
		return { { u"ok"_q, false }, { u"error"_q, QString::fromUtf8(e.what()) } };
	}
}

rpl::producer<> CatalogChanges() {
	return S().catalogChanged.events();
}

void NotifyCatalogChanged() {
	S().catalogChanged.fire({});
}

QVariantMap InspectPlugin(const QString &path) {
	if (!S().running) {
		return {};
	}
	py::gil_scoped_acquire gil;
	try {
		return ToVariant(CallHost("inspect", path.toStdString())).toMap();
	} catch (const std::exception &e) {
		LogError("inspect", e);
	}
	return {};
}

void UninstallPlugin(const QString &id) {
	if (!S().running) {
		return;
	}
	{
		py::gil_scoped_acquire gil;
		try {
			CallHost("uninstall", id.toStdString());
		} catch (const std::exception &e) {
			LogError("uninstall", e);
		}
	}
	NotifyPluginsStateChanged();
}

QVariantList DescribeSettings(const QString &id, const std::vector<int> &path) {
	if (!S().running) {
		return {};
	}
	py::gil_scoped_acquire gil;
	try {
		return ToVariant(CallHost("settings_describe", id.toStdString(), path)).toList();
	} catch (const std::exception &e) {
		LogError("settings_describe", e);
	}
	return {};
}

QVariant GetSetting(const QString &id, const QString &key, const QVariant &fallback) {
	if (!S().running) {
		return fallback;
	}
	py::gil_scoped_acquire gil;
	try {
		const auto val = ToVariant(CallHost(
			"settings_get",
			id.toStdString(),
			key.toStdString(),
			FromVariant(fallback)));
		return val.isValid() ? val : fallback;
	} catch (const std::exception &e) {
		LogError("settings_get", e);
	}
	return fallback;
}

void SetSetting(const QString &id, const QString &key, const QVariant &value) {
	if (!S().running) {
		return;
	}
	{
		py::gil_scoped_acquire gil;
		try {
			CallHost("settings_set", id.toStdString(), key.toStdString(), FromVariant(value));
		} catch (const std::exception &e) {
			LogError("settings_set", e);
		}
	}
	NotifyPluginsStateChanged();
}

QVariant CallPluginMethod(
		const QString &id,
		const QString &method,
		const QVariantList &args) {
	if (!S().running) {
		return {};
	}
	py::gil_scoped_acquire gil;
	try {
		auto pyArgs = py::list();
		for (const auto &a : args) {
			pyArgs.append(FromVariant(a));
		}
		return ToVariant(CallHost(
			"plugin_call",
			id.toStdString(),
			method.toStdString(),
			pyArgs));
	} catch (const std::exception &e) {
		LogError("plugin_call", e);
	}
	return {};
}

rpl::producer<> PluginsStateChanges() {
	return S().pluginsStateChanged.events();
}

void NotifyPluginsStateChanged() {
	S().pluginsStateChanged.fire({});
}

void ClickSetting(const QString &id, const std::vector<int> &path) {
	if (!S().running) {
		return;
	}
	py::gil_scoped_acquire gil;
	try {
		CallHost("settings_click", id.toStdString(), path);
	} catch (const std::exception &e) {
		LogError("settings_click", e);
	}
}

QString PluginsDir() {
	return cWorkingDir() + u"xogram/plugins"_q;
}

QStringList PluginLog(const QString &id) {
	auto result = QStringList();
	if (!S().running) {
		return result;
	}
	py::gil_scoped_acquire gil;
	try {
		for (const auto &line : CallHost("plugin_log", id.toStdString())) {
			result.push_back(QString::fromStdString(line.cast<std::string>()));
		}
	} catch (const std::exception &e) {
		LogError("plugin_log", e);
	}
	return result;
}

bool ReloadPlugin(const QString &id) {
	if (!S().running) {
		return false;
	}
	auto ok = false;
	{
		py::gil_scoped_acquire gil;
		try {
			ok = CallHost("reload", id.toStdString()).cast<bool>();
		} catch (const std::exception &e) {
			LogError("reload", e);
		}
	}
	NotifyPluginsStateChanged();
	return ok;
}

QString RunConsole(const QString &code) {
	if (!S().running) {
		return u"The plugin runtime is not running."_q;
	}
	py::gil_scoped_acquire gil;
	try {
		return QString::fromStdString(
			CallHost("console", code.toStdString()).cast<std::string>());
	} catch (const std::exception &e) {
		return QString::fromUtf8(e.what());
	}
}

bool DevMode() {
	if (!S().running) {
		return false;
	}
	py::gil_scoped_acquire gil;
	try {
		return CallHost("dev_mode").cast<bool>();
	} catch (const std::exception &e) {
		LogError("dev_mode", e);
	}
	return false;
}

void SetDevMode(bool enabled) {
	if (!S().running) {
		return;
	}
	py::gil_scoped_acquire gil;
	try {
		CallHost("set_dev_mode", enabled);
	} catch (const std::exception &e) {
		LogError("set_dev_mode", e);
	}
}

const std::vector<MenuItem> &MenuItems() {
	return S().menuItems;
}

void MenuClick(const QString &itemId, const QVariantMap &context) {
	if (!S().running) {
		return;
	}
	py::gil_scoped_acquire gil;
	try {
		CallHost("menu_click", itemId.toStdString(), FromVariant(context));
	} catch (const std::exception &e) {
		LogError("menu_click", e);
	}
}

QVariantMap MessageContext(not_null<HistoryItem*> item) {
	const auto peer = item->history()->peer;
	const auto session = &peer->session();
	const auto from = item->from();
	auto message = QVariantMap{
		{ u"id"_q, qint64(item->id.bare) },
		{ u"dialog_id"_q, qint64(DialogId(peer)) },
		{ u"peer_type"_q, QString::fromLatin1(PeerType(peer)) },
		{ u"out"_q, item->out() },
		{ u"date"_q, qint64(item->date()) },
		{ u"from_id"_q, qint64(from ? DialogId(from) : 0) },
		{ u"text"_q, item->originalText().text },
	};
	if (!item->originalText().entities.empty()) {
		auto buffer = mtpBuffer();
		Api::EntitiesToMTP(
			session,
			item->originalText().entities,
			Api::ConvertOption::SkipLocal).write(buffer);
		message.insert(
			u"entities"_q,
			QByteArray(
				reinterpret_cast<const char*>(buffer.constData()),
				buffer.size() * sizeof(mtpPrime)));
	} else {
		message.insert(u"entities"_q, QByteArray());
	}
	auto result = QVariantMap{
		{ u"account"_q, IndexOf(session) },
		{ u"dialog_id"_q, qint64(DialogId(peer)) },
		{ u"message"_q, message },
	};
	if (peer->isUser()) {
		result.insert(u"user_id"_q, qint64(DialogId(peer)));
	} else {
		result.insert(u"chat_id"_q, qint64(-DialogId(peer)));
	}
	return result;
}

QVariantMap MainMenuContext(not_null<Main::Session*> session) {
	return { { u"account"_q, IndexOf(session) } };
}

QVariantMap PeerContext(not_null<PeerData*> peer) {
	auto result = QVariantMap{
		{ u"account"_q, IndexOf(&peer->session()) },
		{ u"dialog_id"_q, qint64(DialogId(peer)) },
	};
	if (peer->isUser()) {
		result.insert(u"user_id"_q, qint64(DialogId(peer)));
	} else {
		result.insert(u"chat_id"_q, qint64(-DialogId(peer)));
	}
	return result;
}

NotesBridge &CurrentNotesBridge() {
	static auto result = NotesBridge();
	return result;
}

QVariantMap NotesContext() {
	auto result = QVariantMap{
		{ u"folder"_q, Xogram::Notes::Folder() },
	};
	const auto &bridge = CurrentNotesBridge();
	if (bridge.state) {
		const auto state = bridge.state();
		for (auto i = state.begin(); i != state.end(); ++i) {
			result.insert(i.key(), i.value());
		}
	}
	return result;
}

} // namespace details

void SetNotesBridge(NotesBridge bridge) {
	details::CurrentNotesBridge() = std::move(bridge);
}

QVariantMap WsProxyCall(const QString &method, const QVariantMap &args) {
	auto &s = S();
	if (!s.running) {
		return {
			{ u"running"_q, false },
			{ u"last_error"_q, u"Python runtime is not running"_q },
		};
	}
	py::gil_scoped_acquire gil;
	try {
		auto mod = py::module_::import("xogram_ws_proxy");
		s.wsProxyLoaded = true;
		const auto methodName = method.toStdString();
		const py::object fn = mod.attr(methodName.c_str());
		const auto result = args.isEmpty() ? fn() : fn(FromVariant(args));
		return ToVariant(result).toMap();
	} catch (const std::exception &e) {
		const auto where = "ws_proxy." + method.toStdString();
		LogError(where.c_str(), e);
		return {
			{ u"running"_q, false },
			{ u"last_error"_q, QString::fromUtf8(e.what()) },
		};
	}
}

QString WsProxyLogs() {
	auto &s = S();
	if (!s.running || !s.wsProxyLoaded) {
		return QString();
	}
	py::gil_scoped_acquire gil;
	try {
		return QString::fromStdString(
			py::module_::import("xogram_ws_proxy")
				.attr("get_logs")()
				.cast<std::string>());
	} catch (const std::exception &e) {
		LogError("ws_proxy.get_logs", e);
		return QString();
	}
}

void SetWsProxyNotify(Fn<void()> callback) {
	QMutexLocker lock(&S().wsNotifyMutex);
	S().wsProxyNotify = std::move(callback);
}

} // namespace Xogram::Plugins
