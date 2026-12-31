// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_ai.h"

#include <QtCore/QDir>
#include <QtCore/QJsonDocument>
#include <QtCore/QSaveFile>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QHttpMultiPart>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace Xogram::Notes::Ai {
namespace {

constexpr auto kMaxRounds = 12; // tool round trips per question
constexpr auto kAnthropicUrl = "https://api.anthropic.com/v1";
constexpr auto kAnthropicVersion = "2026-10-21";
constexpr auto kAnthropicFallbackBeta = "server-side-fallback-2026-07-01";
constexpr auto kAnthropicMaxTokens = 64000;

[[nodiscard]] QString ConfigPath() {
	return cWorkingDir() + u"xogram/notes_ai.json"_q;
}

bool &Loaded() {
	static auto result = false;
	return result;
}

Config &Storage() {
	static auto result = Config();
	return result;
}

void Load() {
	Loaded() = true;
	auto file = QFile(ConfigPath());
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto object = QJsonDocument::fromJson(file.readAll()).object();
	auto &config = Storage();
	const auto provider = object.value(u"provider"_q).toString();
	if (!provider.isEmpty()) {
		config.provider = provider;
	}
	const auto keys = object.value(u"keys"_q).toObject();
	for (auto i = keys.begin(); i != keys.end(); ++i) {
		config.keys[i.key()] = i.value().toString();
	}
	const auto models = object.value(u"models"_q).toObject();
	for (auto i = models.begin(); i != models.end(); ++i) {
		config.models[i.key()] = i.value().toString();
	}
	config.customUrl = object.value(u"custom_url"_q).toString();
	config.proxy = object.value(u"proxy"_q).toString();
	config.pinned = object.value(u"pinned"_q).toBool();
}

[[nodiscard]] bool UsesAnthropicFallbacks(const QString &model) {
	return model == u"claude-opus-5-5"_q
		|| model == u"claude-opus-5"_q
		|| model == u"claude-fable-5-1"_q
		|| model == u"claude-sonnet-5-5"_q;
}

[[nodiscard]] std::unique_ptr<QNetworkAccessManager> CreateManager() {
	auto result = std::make_unique<QNetworkAccessManager>();
	const auto proxy = QUrl(CurrentConfig().proxy.trimmed());
	if (proxy.isValid() && !proxy.host().isEmpty()) {
		const auto type = proxy.scheme().startsWith(u"socks"_q)
			? QNetworkProxy::Socks5Proxy
			: QNetworkProxy::HttpProxy;
		result->setProxy(QNetworkProxy(
			type,
			proxy.host(),
			quint16(proxy.port(type == QNetworkProxy::Socks5Proxy ? 1080 : 8080)),
			proxy.userName(),
			proxy.password()));
	}
	return result;
}

struct SpeechEndpoint {
	QString provider;
	QString model;
};

[[nodiscard]] std::optional<SpeechEndpoint> FindSpeechEndpoint() {
	const auto modelFor = [](const QString &id) -> QString {
		if (id == u"groq"_q) {
			return u"whisper-large-v3-turbo"_q;
		} else if (id == u"openai"_q || id == u"custom"_q) {
			return u"whisper-1"_q;
		} else if (id == u"mistral"_q) {
			return u"voxtral-mini-latest"_q;
		}
		return QString();
	};
	const auto usable = [&](const QString &id) {
		return !modelFor(id).isEmpty()
			&& (!KeyFor(id).isEmpty() || id == u"custom"_q);
	};
	const auto current = CurrentConfig().provider;
	for (const auto &id : { current, u"groq"_q, u"openai"_q, u"mistral"_q }) {
		if (usable(id)) {
			return SpeechEndpoint{ id, modelFor(id) };
		}
	}
	return std::nullopt;
}

[[nodiscard]] QNetworkRequest MakeRequest(
		const Provider &provider,
		const QString &path) {
	const auto base = BaseUrlFor(provider.id);
	auto result = QNetworkRequest(QUrl(base + path));
	result.setHeader(
		QNetworkRequest::ContentTypeHeader,
		u"application/json"_q);
	result.setTransferTimeout(120 * 1000);
	const auto key = KeyFor(provider.id).toUtf8();
	if (provider.protocol == Protocol::Anthropic) {
		result.setRawHeader("x-api-key", key);
		result.setRawHeader("anthropic-version", kAnthropicVersion);
	} else if (!key.isEmpty()) {
		result.setRawHeader("Authorization", "Bearer " + key);
	}
	if (provider.id == u"openrouter"_q) {
		result.setRawHeader("X-Title", "xogram notes");
	}
	return result;
}

[[nodiscard]] QString ErrorText(int status, const QByteArray &body) {
	const auto document = QJsonDocument::fromJson(body);
	auto message = QString();
	if (document.isObject()) {
		const auto error = document.object().value(u"error"_q);
		message = error.isObject()
			? error.toObject().value(u"message"_q).toString()
			: error.toString();
		if (message.isEmpty()) {
			message = document.object().value(u"message"_q).toString();
		}
	} else if (document.isArray() && !document.array().isEmpty()) {
		message = document.array().first().toObject()
			.value(u"error"_q).toObject().value(u"message"_q).toString();
	}
	if (message.isEmpty()) {
		message = QString::fromUtf8(body.left(300)).trimmed();
	}
	const auto hint = (status == 401 || status == 403)
		? u" Check the API key in the AI settings."_q
		: (status == 429)
		? u" The provider's rate limit is hit, try again a bit later."_q
		: QString();
	return u"Error %1: %2%3"_q.arg(status).arg(message, hint);
}

} // namespace

const std::vector<Provider> &Providers() {
	static const auto result = std::vector<Provider>{
		{
			.id = u"groq"_q,
			.title = u"Groq"_q,
			.baseUrl = u"https://api.groq.com/openai/v1"_q,
			.defaultModel = u"openai/gpt-oss-120b"_q,
			.keyUrl = u"https://console.groq.com/keys"_q,
			.free = true,
		},
		{
			.id = u"gemini"_q,
			.title = u"Google Gemini"_q,
			.baseUrl = u"https://generativelanguage.googleapis.com/v1beta/openai"_q,
			.defaultModel = u"gemini-2.5-flash"_q,
			.keyUrl = u"https://aistudio.google.com/apikey"_q,
			.free = true,
		},
		{
			.id = u"openrouter"_q,
			.title = u"OpenRouter"_q,
			.baseUrl = u"https://openrouter.ai/api/v1"_q,
			.defaultModel = u"openrouter/auto"_q,
			.keyUrl = u"https://openrouter.ai/settings/keys"_q,
			.free = true,
		},
		{
			.id = u"mistral"_q,
			.title = u"Mistral"_q,
			.baseUrl = u"https://api.mistral.ai/v1"_q,
			.defaultModel = u"mistral-small-latest"_q,
			.keyUrl = u"https://console.mistral.ai/api-keys"_q,
			.free = true,
		},
		{
			.id = u"cerebras"_q,
			.title = u"Cerebras"_q,
			.baseUrl = u"https://api.cerebras.ai/v1"_q,
			.defaultModel = u"gpt-oss-120b"_q,
			.keyUrl = u"https://cloud.cerebras.ai"_q,
			.free = true,
		},
		{
			.id = u"github"_q,
			.title = u"GitHub Models"_q,
			.baseUrl = u"https://models.github.ai/inference"_q,
			.defaultModel = u"openai/gpt-4.1-mini"_q,
			.keyUrl = u"https://github.com/settings/tokens"_q,
			.free = true,
		},
		{
			.id = u"huggingface"_q,
			.title = u"Hugging Face"_q,
			.baseUrl = u"https://router.huggingface.co/v1"_q,
			.defaultModel = u"openai/gpt-oss-120b"_q,
			.keyUrl = u"https://huggingface.co/settings/tokens"_q,
			.free = true,
		},
		{
			.id = u"ollama"_q,
			.title = u"Ollama (local)"_q,
			.baseUrl = u"http://localhost:11434/v1"_q,
			.defaultModel = u"llama3.2"_q,
			.keyUrl = u"https://ollama.com/download"_q,
			.free = true,
			.needsKey = false,
		},
		{
			.id = u"anthropic"_q,
			.title = u"Anthropic Claude"_q,
			.baseUrl = QString::fromLatin1(kAnthropicUrl),
			.defaultModel = u"claude-opus-5-5"_q,
			.keyUrl = u"https://platform.claude.com/settings/keys"_q,
			.protocol = Protocol::Anthropic,
		},
		{
			.id = u"openai"_q,
			.title = u"OpenAI"_q,
			.baseUrl = u"https://api.openai.com/v1"_q,
			.defaultModel = u"gpt-5-mini"_q,
			.keyUrl = u"https://platform.openai.com/api-keys"_q,
		},
		{
			.id = u"deepseek"_q,
			.title = u"DeepSeek"_q,
			.baseUrl = u"https://api.deepseek.com/v1"_q,
			.defaultModel = u"deepseek-chat"_q,
			.keyUrl = u"https://platform.deepseek.com/api_keys"_q,
		},
		{
			.id = u"xai"_q,
			.title = u"xAI Grok"_q,
			.baseUrl = u"https://api.x.ai/v1"_q,
			.defaultModel = u"grok-4"_q,
			.keyUrl = u"https://console.x.ai"_q,
		},
		{
			.id = u"custom"_q,
			.title = u"Custom (OpenAI-compatible)"_q,
			.baseUrl = QString(),
			.defaultModel = QString(),
			.needsKey = false,
		},
	};
	return result;
}

const Provider &FindProvider(const QString &id) {
	const auto &list = Providers();
	const auto i = ranges::find(list, id, &Provider::id);
	return (i != end(list)) ? *i : list.front();
}

Config &CurrentConfig() {
	if (!Loaded()) {
		Load();
	}
	return Storage();
}

void SaveConfig() {
	const auto &config = CurrentConfig();
	auto keys = QJsonObject();
	for (const auto &[id, key] : config.keys) {
		if (!key.isEmpty()) {
			keys.insert(id, key);
		}
	}
	auto models = QJsonObject();
	for (const auto &[id, model] : config.models) {
		if (!model.isEmpty()) {
			models.insert(id, model);
		}
	}
	QDir().mkpath(cWorkingDir() + u"xogram"_q);
	const auto payload = QJsonDocument(QJsonObject{
		{ u"provider"_q, config.provider },
		{ u"keys"_q, keys },
		{ u"models"_q, models },
		{ u"custom_url"_q, config.customUrl },
		{ u"proxy"_q, config.proxy },
		{ u"pinned"_q, config.pinned },
	}).toJson(QJsonDocument::Indented);
	auto file = QSaveFile(ConfigPath());
	if (file.open(QIODevice::WriteOnly)
		&& file.write(payload) == payload.size()
		&& file.commit()) {
		QFile::setPermissions(
			ConfigPath(),
			QFile::ReadOwner | QFile::WriteOwner);
	}
}

QString ModelFor(const QString &provider) {
	const auto &models = CurrentConfig().models;
	const auto i = models.find(provider);
	return (i != end(models) && !i->second.isEmpty())
		? i->second
		: FindProvider(provider).defaultModel;
}

QString KeyFor(const QString &provider) {
	const auto &keys = CurrentConfig().keys;
	const auto i = keys.find(provider);
	return (i != end(keys)) ? i->second.trimmed() : QString();
}

QString BaseUrlFor(const QString &provider) {
	auto result = (provider == u"custom"_q)
		? CurrentConfig().customUrl.trimmed()
		: FindProvider(provider).baseUrl;
	while (result.endsWith('/')) {
		result.chop(1);
	}
	return result;
}

bool Ready() {
	const auto &provider = FindProvider(CurrentConfig().provider);
	return !BaseUrlFor(provider.id).isEmpty()
		&& !ModelFor(provider.id).isEmpty()
		&& (!provider.needsKey || !KeyFor(provider.id).isEmpty());
}

Engine::Engine(std::vector<ToolSpec> tools, Callbacks callbacks)
: _tools(std::move(tools))
, _callbacks(std::move(callbacks)) {
}

Engine::~Engine() {
	_stopped = true;
	_responseDone = true;
	if (_reply) {
		_reply->disconnect(this);
		_reply->abort();
		_reply->deleteLater();
		_reply = nullptr;
	}
}

bool Engine::busy() const {
	return _reply != nullptr;
}

const std::vector<Message> &Engine::messages() const {
	return _messages;
}

void Engine::clear() {
	stop();
	_messages.clear();
	if (_callbacks.updated) {
		_callbacks.updated();
	}
}

void Engine::send(const QString &text) {
	if (busy() || text.trimmed().isEmpty()) {
		return;
	}
	_messages.push_back({ .role = Message::Role::User, .text = text });
	_rounds = 0;
	if (!Ready()) {
		notice(u"Choose a provider and paste its API key in the AI "
			"settings (the gear above)."_q);
		if (_callbacks.finished) {
			_callbacks.finished();
		}
		return;
	}
	request();
}

bool CanTranscribe() {
	return FindSpeechEndpoint().has_value();
}

void Transcribe(
		QByteArray audio,
		QString fileName,
		Fn<void(QString text, QString error)> done) {
	const auto endpoint = FindSpeechEndpoint();
	if (!endpoint) {
		done(QString(), u"Transcription needs a key of Groq (free), OpenAI "
			"or Mistral, or your own Whisper server, in the AI settings."_q);
		return;
	}
	const auto &provider = FindProvider(endpoint->provider);
	auto request = MakeRequest(provider, u"/audio/transcriptions"_q);
	request.setHeader(QNetworkRequest::ContentTypeHeader, QVariant());
	const auto multipart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
	auto model = QHttpPart();
	model.setHeader(
		QNetworkRequest::ContentDispositionHeader,
		u"form-data; name=\"model\""_q);
	model.setBody(endpoint->model.toUtf8());
	multipart->append(model);
	auto file = QHttpPart();
	file.setHeader(
		QNetworkRequest::ContentDispositionHeader,
		u"form-data; name=\"file\"; filename=\"%1\""_q.arg(fileName));
	file.setHeader(
		QNetworkRequest::ContentTypeHeader,
		u"application/octet-stream"_q);
	file.setBody(audio);
	multipart->append(file);
	const auto manager = CreateManager().release();
	const auto reply = manager->post(request, multipart);
	multipart->setParent(reply);
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		const auto body = reply->readAll();
		const auto status = reply->attribute(
			QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const auto object = QJsonDocument::fromJson(body).object();
		reply->deleteLater();
		manager->deleteLater();
		const auto text = object.value(u"text"_q).toString().trimmed();
		if (status == 200 && !text.isEmpty()) {
			done(text, QString());
			return;
		}
		auto error = object.value(u"error"_q).toObject()
			.value(u"message"_q).toString();
		if (error.isEmpty()) {
			error = (status == 200)
				? u"Nothing was heard."_q
				: u"%1 answered %2."_q.arg(provider.title).arg(status);
		}
		done(QString(), error);
	});
}

void Engine::stop() {
	if (const auto reply = base::take(_reply)) {
		reply->disconnect();
		reply->abort();
		reply->deleteLater();
		_stopped = true;
		finishResponse();
		_stopped = false;
		if (_callbacks.finished) {
			_callbacks.finished();
		}
	}
}

Message &Engine::current() {
	if (_messages.empty()
		|| _messages.back().role != Message::Role::Assistant) {
		_messages.push_back({ .role = Message::Role::Assistant });
	}
	return _messages.back();
}

void Engine::notice(const QString &text) {
	_messages.push_back({ .role = Message::Role::Notice, .text = text });
	if (_callbacks.updated) {
		_callbacks.updated();
	}
}

void Engine::fail(const QString &text) {
	notice(text);
}

QString Engine::systemPrompt() const {
	if (_callbacks.system) {
		return _callbacks.system();
	}
	auto result = QString(
		"You are the notes assistant built into xogram, a Telegram desktop "
		"client. The user's notes are Markdown files, Obsidian flavour: "
		"[[wiki links]], ![[image.png]] embeds, - [ ] tasks, "
		"\"⏰ 2026-11-05 10:00\" reminders, <p align=\"center\">...</p> "
		"for aligned lines, %%comments%%.\n\n"
		"You can list, search and read every note with the tools, and edit "
		"them.\n"
		"- Reply in the language the user writes in.\n"
		"- When the user asks to write, fix, rewrite, format or translate "
		"text in a note, make the change with the editing tools instead of "
		"pasting the result into the chat, then say in a sentence what you "
		"changed. If text is selected, work on the selection.\n"
		"- Read a note before you describe or change it; never invent its "
		"content.\n"
		"- Keep the note's language and style unless asked otherwise.\n"
		"- Chat replies are short and use Markdown.");
	if (_callbacks.context) {
		const auto context = _callbacks.context();
		if (!context.isEmpty()) {
			result += u"\n\n"_q + context;
		}
	}
	return result;
}

QJsonObject Engine::openAIBody() const {
	auto messages = QJsonArray{
		QJsonObject{
			{ u"role"_q, u"system"_q },
			{ u"content"_q, systemPrompt() },
		},
	};
	for (const auto &message : _messages) {
		switch (message.role) {
		case Message::Role::User:
			messages.push_back(QJsonObject{
				{ u"role"_q, u"user"_q },
				{ u"content"_q, message.text },
			});
			break;
		case Message::Role::Assistant: {
			auto object = QJsonObject{
				{ u"role"_q, u"assistant"_q },
				{ u"content"_q, (message.text.isEmpty() && !message.calls.empty())
					? QJsonValue(QJsonValue::Null)
					: QJsonValue(message.text) },
			};
			if (!message.calls.empty()) {
				auto calls = QJsonArray();
				for (const auto &call : message.calls) {
					calls.push_back(QJsonObject{
						{ u"id"_q, call.id },
						{ u"type"_q, u"function"_q },
						{ u"function"_q, QJsonObject{
							{ u"name"_q, call.name },
							{ u"arguments"_q, QString::fromUtf8(
								QJsonDocument(call.arguments).toJson(
									QJsonDocument::Compact)) },
						} },
					});
				}
				object.insert(u"tool_calls"_q, calls);
			}
			messages.push_back(object);
		} break;
		case Message::Role::Tool:
			messages.push_back(QJsonObject{
				{ u"role"_q, u"tool"_q },
				{ u"tool_call_id"_q, message.toolCallId },
				{ u"name"_q, message.toolName },
				{ u"content"_q, message.text },
			});
			break;
		case Message::Role::Notice:
			break;
		}
	}
	auto tools = QJsonArray();
	for (const auto &tool : _tools) {
		tools.push_back(QJsonObject{
			{ u"type"_q, u"function"_q },
			{ u"function"_q, QJsonObject{
				{ u"name"_q, tool.name },
				{ u"description"_q, tool.description },
				{ u"parameters"_q, tool.parameters },
			} },
		});
	}
	const auto provider = CurrentConfig().provider;
	auto result = QJsonObject{
		{ u"model"_q, ModelFor(provider) },
		{ u"stream"_q, true },
		{ u"messages"_q, messages },
	};
	if (!tools.isEmpty()) { // some servers refuse an empty list
		result.insert(u"tools"_q, tools);
		result.insert(u"tool_choice"_q, u"auto"_q);
	}
	return result;
}

QJsonObject Engine::anthropicBody() const {
	auto messages = QJsonArray();
	auto results = QJsonArray();
	const auto flushResults = [&] {
		if (!results.isEmpty()) {
			// All results of one turn go in a single user message.
			messages.push_back(QJsonObject{
				{ u"role"_q, u"user"_q },
				{ u"content"_q, base::take(results) },
			});
		}
	};
	for (const auto &message : _messages) {
		if (message.role == Message::Role::Tool) {
			results.push_back(QJsonObject{
				{ u"type"_q, u"tool_result"_q },
				{ u"tool_use_id"_q, message.toolCallId },
				{ u"content"_q, message.text },
			});
			continue;
		}
		flushResults();
		if (message.role == Message::Role::User) {
			messages.push_back(QJsonObject{
				{ u"role"_q, u"user"_q },
				{ u"content"_q, message.text },
			});
		} else if (message.role == Message::Role::Assistant
			&& !message.anthropicContent.isEmpty()) {
			messages.push_back(QJsonObject{
				{ u"role"_q, u"assistant"_q },
				{ u"content"_q, message.anthropicContent },
			});
		}
	}
	flushResults();
	auto tools = QJsonArray();
	for (const auto &tool : _tools) {
		tools.push_back(QJsonObject{
			{ u"name"_q, tool.name },
			{ u"description"_q, tool.description },
			{ u"input_schema"_q, tool.parameters },
			{ u"eager_input_streaming"_q, true },
		});
	}
	const auto model = ModelFor(u"anthropic"_q);
	auto result = QJsonObject{
		{ u"model"_q, model },
		{ u"max_tokens"_q, kAnthropicMaxTokens },
		{ u"stream"_q, true },
		{ u"system"_q, systemPrompt() },
		{ u"messages"_q, messages },
	};
	if (!tools.isEmpty()) {
		result.insert(u"tools"_q, tools);
	}
	if (UsesAnthropicFallbacks(model)) {
		result.insert(u"fallbacks"_q, u"default"_q);
	}
	return result;
}

void Engine::request() {
	const auto &provider = FindProvider(CurrentConfig().provider);
	if (++_rounds > kMaxRounds) {
		notice(u"Stopped after too many tool steps."_q);
		if (_callbacks.finished) {
			_callbacks.finished();
		}
		return;
	}
	const auto anthropic = (provider.protocol == Protocol::Anthropic);
	auto request = MakeRequest(
		provider,
		anthropic ? u"/messages"_q : u"/chat/completions"_q);
	request.setRawHeader("Accept", "text/event-stream");
	if (anthropic && UsesAnthropicFallbacks(ModelFor(provider.id))) {
		request.setRawHeader("anthropic-beta", kAnthropicFallbackBeta);
	}
	const auto body = QJsonDocument(anthropic
		? anthropicBody()
		: openAIBody()).toJson(QJsonDocument::Compact);

	_buffer.clear();
	_errorBody.clear();
	_status = 0;
	_responseDone = false;
	_openAICalls.clear();
	_blocks.clear();
	_blockJson.clear();
	_stopReason = QString();

	if (!_manager) {
		_manager = CreateManager();
	}
	const auto reply = _manager->post(request, body);
	_reply = reply;
	QObject::connect(reply, &QNetworkReply::readyRead, this, [=] {
		if (_reply != reply) {
			return;
		}
		if (!_status) {
			_status = reply->attribute(
				QNetworkRequest::HttpStatusCodeAttribute).toInt();
		}
		const auto data = reply->readAll();
		if (_status >= 400) {
			_errorBody += data;
		} else {
			handleData(data);
		}
	});
	QObject::connect(reply, &QNetworkReply::finished, this, [=] {
		if (_reply != reply) {
			return;
		}
		_reply = nullptr;
		reply->deleteLater();
		const auto status = reply->attribute(
			QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const auto rest = reply->readAll();
		if (status >= 400) {
			fail(ErrorText(status, _errorBody + rest));
			finishResponse();
			if (_callbacks.finished) {
				_callbacks.finished();
			}
			return;
		} else if (reply->error() != QNetworkReply::NoError && !status) {
			fail(u"Network error: %1. If the service is blocked in your "
				"country, set a proxy in the AI settings."_q.arg(
					reply->errorString()));
			finishResponse();
			if (_callbacks.finished) {
				_callbacks.finished();
			}
			return;
		}
		if (!rest.isEmpty()) {
			handleData(rest + "\n\n");
		} else {
			handleData("\n\n");
		}
		finishResponse();
	});
}

void Engine::handleData(QByteArray data) {
	_buffer += data;
	_buffer.replace("\r\n", "\n");
	while (true) {
		const auto end = _buffer.indexOf("\n\n");
		if (end < 0) {
			break;
		}
		const auto chunk = _buffer.left(end);
		_buffer.remove(0, end + 2);
		auto event = QByteArray();
		auto payload = QByteArray();
		for (const auto &line : chunk.split('\n')) {
			if (line.startsWith("event:")) {
				event = line.mid(6).trimmed();
			} else if (line.startsWith("data:")) {
				if (!payload.isEmpty()) {
					payload += '\n';
				}
				payload += line.mid(5).trimmed();
			}
		}
		if (!payload.isEmpty()) {
			handleEvent(event, payload);
		}
	}
}

void Engine::handleEvent(const QByteArray &event, const QByteArray &data) {
	if (data == "[DONE]") {
		return;
	}
	const auto document = QJsonDocument::fromJson(data);
	if (!document.isObject()) {
		return;
	}
	const auto object = document.object();
	if (object.contains(u"error"_q) && !object.contains(u"choices"_q)) {
		const auto error = object.value(u"error"_q);
		fail(u"Error: "_q + (error.isObject()
			? error.toObject().value(u"message"_q).toString()
			: error.toString()));
		return;
	}
	if (FindProvider(CurrentConfig().provider).protocol
		== Protocol::Anthropic) {
		handleAnthropic(event, object);
	} else {
		handleOpenAI(object);
	}
	if (_callbacks.updated) {
		_callbacks.updated();
	}
}

void Engine::handleOpenAI(const QJsonObject &object) {
	const auto choices = object.value(u"choices"_q).toArray();
	if (choices.isEmpty()) {
		return;
	}
	const auto choice = choices.first().toObject();
	const auto delta = choice.value(u"delta"_q).toObject();
	auto &message = current();
	message.text += delta.value(u"content"_q).toString();
	for (const auto &value : delta.value(u"tool_calls"_q).toArray()) {
		const auto call = value.toObject();
		auto &partial = _openAICalls[call.value(u"index"_q).toInt()];
		const auto id = call.value(u"id"_q).toString();
		if (!id.isEmpty()) {
			partial.id = id;
		}
		const auto function = call.value(u"function"_q).toObject();
		const auto name = function.value(u"name"_q).toString();
		if (!name.isEmpty()) {
			partial.name = name;
		}
		partial.arguments += function.value(u"arguments"_q).toString();
	}
	const auto finish = choice.value(u"finish_reason"_q).toString();
	if (!finish.isEmpty()) {
		_stopReason = finish;
	}
}

void Engine::handleAnthropic(
		const QByteArray &event,
		const QJsonObject &object) {
	const auto type = object.value(u"type"_q).toString();
	const auto index = object.value(u"index"_q).toInt();
	if (type == u"content_block_start"_q) {
		_blocks[index] = object.value(u"content_block"_q).toObject();
		_blockJson[index] = QString();
		(void)current();
	} else if (type == u"content_block_delta"_q) {
		const auto delta = object.value(u"delta"_q).toObject();
		const auto kind = delta.value(u"type"_q).toString();
		auto &block = _blocks[index];
		if (kind == u"text_delta"_q) {
			const auto text = delta.value(u"text"_q).toString();
			block.insert(
				u"text"_q,
				block.value(u"text"_q).toString() + text);
			current().text += text;
		} else if (kind == u"input_json_delta"_q) {
			_blockJson[index] += delta.value(u"partial_json"_q).toString();
		} else if (kind == u"thinking_delta"_q) {
			block.insert(
				u"thinking"_q,
				block.value(u"thinking"_q).toString()
					+ delta.value(u"thinking"_q).toString());
		} else if (kind == u"signature_delta"_q) {
			block.insert(
				u"signature"_q,
				block.value(u"signature"_q).toString()
					+ delta.value(u"signature"_q).toString());
		}
	} else if (type == u"content_block_stop"_q) {
		auto &block = _blocks[index];
		if (block.value(u"type"_q).toString() == u"tool_use"_q) {
			const auto json = _blockJson[index].trimmed();
			const auto parsed = QJsonDocument::fromJson(json.isEmpty()
				? QByteArray("{}")
				: json.toUtf8());
			block.insert(u"input"_q, parsed.isObject()
				? parsed.object()
				: QJsonObject());
			if (!parsed.isObject()) {
				block.insert(u"xogram_bad_input"_q, true);
			}
		}
	} else if (type == u"message_delta"_q) {
		const auto reason = object.value(u"delta"_q).toObject()
			.value(u"stop_reason"_q).toString();
		if (!reason.isEmpty()) {
			_stopReason = reason;
		}
	}
}

void Engine::finishResponse() {
	if (_responseDone) {
		return;
	}
	_responseDone = true;
	const auto anthropic = (FindProvider(CurrentConfig().provider).protocol
		== Protocol::Anthropic);
	auto calls = std::vector<ToolCall>();
	if (anthropic) {
		if (_blocks.empty()) {
			if (!_stopped && _callbacks.finished) {
				_callbacks.finished();
			}
			return;
		}
		auto &message = current();
		auto content = QJsonArray();
		for (auto &[index, block] : _blocks) {
			const auto bad = block.take(u"xogram_bad_input"_q).toBool();
			if (block.value(u"type"_q).toString() == u"tool_use"_q) {
				calls.push_back({
					.id = block.value(u"id"_q).toString(),
					.name = block.value(u"name"_q).toString(),
					.arguments = block.value(u"input"_q).toObject(),
					.badArguments = bad,
				});
			}
			content.push_back(block);
		}
		message.anthropicContent = content;
		message.calls = calls;
		if (_stopReason == u"refusal"_q) {
			notice(u"The model declined this request."_q);
		} else if (_stopReason == u"max_tokens"_q) {
			notice(u"The answer hit the length limit."_q);
		}
	} else {
		if (_openAICalls.empty()
			&& (_messages.empty()
				|| _messages.back().role != Message::Role::Assistant)) {
			if (!_stopped && _callbacks.finished) {
				_callbacks.finished();
			}
			return;
		}
		auto &message = current();
		for (const auto &[index, partial] : _openAICalls) {
			const auto json = partial.arguments.trimmed();
			const auto parsed = QJsonDocument::fromJson(json.isEmpty()
				? QByteArray("{}")
				: json.toUtf8());
			calls.push_back({
				.id = partial.id.isEmpty()
					? (u"call_%1"_q.arg(index))
					: partial.id,
				.name = partial.name,
				.arguments = parsed.object(),
				.badArguments = !parsed.isObject(),
			});
		}
		message.calls = calls;
		if (_stopReason == u"length"_q) {
			notice(u"The answer hit the length limit."_q);
		}
	}
	if (_stopped && !calls.empty()) {
		// Unanswered tool calls would break the next request.
		auto &message = current();
		message.calls.clear();
		auto content = QJsonArray();
		for (const auto &block : message.anthropicContent) {
			if (block.toObject().value(u"type"_q).toString()
				!= u"tool_use"_q) {
				content.push_back(block);
			}
		}
		message.anthropicContent = content;
		calls.clear();
	}
	if (calls.empty() || _reply) {
		if (_callbacks.updated) {
			_callbacks.updated();
		}
		if (_callbacks.finished && !_reply && !_stopped) {
			_callbacks.finished();
		}
		return;
	}
	for (const auto &call : calls) {
		const auto result = call.badArguments
			? u"Error: the arguments are not valid JSON, call the tool "
				"again with valid arguments."_q
			: _callbacks.runTool
			? _callbacks.runTool(call)
			: u"Error: tools are not available."_q;
		_messages.push_back({
			.role = Message::Role::Tool,
			.text = result,
			.toolCallId = call.id,
			.toolName = call.name,
		});
	}
	if (_callbacks.updated) {
		_callbacks.updated();
	}
	request();
}

void LoadModels(
		const QString &providerId,
		Fn<void(QStringList models, QString error)> done) {
	const auto &provider = FindProvider(providerId);
	if (BaseUrlFor(provider.id).isEmpty()) {
		done({}, u"Set the server address first."_q);
		return;
	}
	const auto manager = CreateManager().release();
	const auto reply = manager->get(MakeRequest(provider, u"/models"_q));
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		const auto status = reply->attribute(
			QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const auto body = reply->readAll();
		reply->deleteLater();
		manager->deleteLater();
		if (status >= 400 || reply->error() != QNetworkReply::NoError) {
			done({}, status
				? ErrorText(status, body)
				: reply->errorString());
			return;
		}
		const auto object = QJsonDocument::fromJson(body).object();
		auto models = QStringList();
		for (const auto &value : object.value(u"data"_q).toArray()) {
			auto id = value.toObject().value(u"id"_q).toString();
			if (id.startsWith(u"models/"_q)) {
				id = id.mid(7); // Gemini
			}
			if (!id.isEmpty()) {
				models.push_back(id);
			}
		}
		// Free OpenRouter models first, the rest sorted.
		std::stable_sort(models.begin(), models.end(), [](
				const QString &a,
				const QString &b) {
			const auto fa = a.endsWith(u":free"_q);
			const auto fb = b.endsWith(u":free"_q);
			return (fa != fb) ? fa : (a < b);
		});
		done(models, QString());
	});
}

} // namespace Xogram::Notes::Ai
