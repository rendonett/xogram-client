// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QObject>
#include <QtCore/QPointer>

class QNetworkAccessManager;
class QNetworkReply;

namespace Xogram::Notes::Ai {

enum class Protocol {
	OpenAI, // /chat/completions, used by almost everyone
	Anthropic, // /v1/messages
};

struct Provider {
	QString id;
	QString title;
	QString baseUrl;
	QString defaultModel;
	QString keyUrl; // where to get a key
	Protocol protocol = Protocol::OpenAI;
	bool free = false; // has a free tier
	bool needsKey = true;
};

[[nodiscard]] const std::vector<Provider> &Providers();
[[nodiscard]] const Provider &FindProvider(const QString &id);

struct Config {
	QString provider = u"groq"_q;
	base::flat_map<QString, QString> keys;
	base::flat_map<QString, QString> models;
	QString customUrl; // for the "custom" provider
	QString proxy; // socks5://host:port or http://host:port, optional
	bool pinned = false; // AI button on the toolbar
};

[[nodiscard]] Config &CurrentConfig();
void SaveConfig();
[[nodiscard]] QString ModelFor(const QString &provider);
[[nodiscard]] QString KeyFor(const QString &provider);
[[nodiscard]] QString BaseUrlFor(const QString &provider);
[[nodiscard]] bool Ready(); // the selected provider can be used

// Speech to text through a Whisper-like endpoint: the chosen provider if
// it has one (Groq, OpenAI, Mistral, your own server), else a saved Groq
// or OpenAI key.
[[nodiscard]] bool CanTranscribe();
void Transcribe(
	QByteArray audio,
	QString fileName,
	Fn<void(QString text, QString error)> done);

struct ToolCall {
	QString id;
	QString name;
	QJsonObject arguments;
	bool badArguments = false;
};

struct ToolSpec {
	QString name;
	QString description;
	QJsonObject parameters; // JSON schema
};

struct Message {
	enum class Role {
		User,
		Assistant,
		Tool,
		Notice, // shown in the chat, never sent
	};
	Role role = Role::User;
	QString text;
	std::vector<ToolCall> calls;
	QString toolCallId;
	QString toolName;
	QJsonArray anthropicContent; // assistant blocks, replayed as they came
};

// One conversation with the selected provider. Streams the answer and runs
// the tool loop: tool calls go to `runTool`, results go back to the model.
class Engine final : public QObject {
public:
	struct Callbacks {
		Fn<void()> updated;
		Fn<QString(const ToolCall &call)> runTool;
		Fn<QString()> context; // a line about the open note for the prompt
		Fn<void()> finished;
		Fn<QString()> system; // replaces the notes prompt (chat features)
	};

	Engine(std::vector<ToolSpec> tools, Callbacks callbacks);
	~Engine();

	void send(const QString &text);
	void stop();
	void clear();

	[[nodiscard]] bool busy() const;
	[[nodiscard]] const std::vector<Message> &messages() const;

private:
	struct Partial {
		QString id;
		QString name;
		QString arguments;
	};

	void request();
	void handleData(QByteArray data);
	void handleEvent(const QByteArray &event, const QByteArray &data);
	void handleOpenAI(const QJsonObject &object);
	void handleAnthropic(const QByteArray &event, const QJsonObject &object);
	void finishResponse();
	void fail(const QString &text);
	void notice(const QString &text);
	[[nodiscard]] QJsonObject openAIBody() const;
	[[nodiscard]] QJsonObject anthropicBody() const;
	[[nodiscard]] QString systemPrompt() const;
	[[nodiscard]] Message &current();

	const std::vector<ToolSpec> _tools;
	const Callbacks _callbacks;
	std::unique_ptr<QNetworkAccessManager> _manager;
	QPointer<QNetworkReply> _reply;
	std::vector<Message> _messages;
	QByteArray _buffer;
	QByteArray _errorBody;
	int _status = 0;
	bool _responseDone = false;
	bool _stopped = false;
	int _rounds = 0;

	// Stream state of the answer being received.
	std::map<int, Partial> _openAICalls;
	std::map<int, QJsonObject> _blocks;
	std::map<int, QString> _blockJson;
	QString _stopReason;

};

// Asks the provider for its model list.
void LoadModels(
	const QString &provider,
	Fn<void(QStringList models, QString error)> done);

} // namespace Xogram::Notes::Ai
