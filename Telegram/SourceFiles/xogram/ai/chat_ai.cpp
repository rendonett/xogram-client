// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/ai/chat_ai.h"

#include "base/unixtime.h"
#include "data/data_document.h"
#include "data/data_file_origin.h"
#include "data/data_forum_topic.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "history/history.h"
#include "lang/lang_instance.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "main/main_session.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/vertical_list.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"
#include "xogram/notes/notes_ai.h"
#include "xogram/notes/notes_ai_panel.h"
#include "xogram/notes/notes_settings.h"
#include "xogram/ui/xogram_cards.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLocale>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtGui/QTextCursor>
#include <QtGui/QTextDocumentFragment>
#include <QtWidgets/QMenu>
#include <QtWidgets/QTextEdit>

namespace Xogram::ChatAi {
namespace {

namespace Ai = Notes::Ai;

constexpr auto kMaxChars = 60000;
constexpr auto kMaxMessages = 400;
constexpr auto kRecentMessages = 150;

struct Request {
	QString title;
	QString system;
	QString prompt;
	QString applyText; // a button that uses the answer, if set
	Fn<void(QString)> apply;
};

// The language of Telegram's interface (its base for custom packs).
[[nodiscard]] QString MyLanguage() {
	auto id = Lang::GetInstance().baseId();
	if (id.isEmpty()) {
		id = Lang::GetInstance().id();
	}
	id = id.section('-', 0, 0).section('_', 0, 0);
	const auto language = QLocale(id).language();
	return (language == QLocale::C || language == QLocale::AnyLanguage)
		? u"English"_q
		: QLocale::languageToString(language);
}

[[nodiscard]] QString MediaLabel(not_null<HistoryItem*> item) {
	const auto media = item->media();
	if (!media) {
		return QString();
	} else if (media->photo()) {
		return u"[photo]"_q;
	} else if (const auto document = media->document()) {
		if (document->isVoiceMessage()) {
			return u"[voice message]"_q;
		} else if (document->isVideoMessage()) {
			return u"[video message]"_q;
		} else if (document->sticker()) {
			return u"[sticker]"_q;
		} else if (document->isAnimation()) {
			return u"[GIF]"_q;
		} else if (document->isVideoFile()) {
			return u"[video]"_q;
		} else if (document->isAudioFile()) {
			return u"[music: "_q + document->filename() + ']';
		}
		return u"[file: "_q + document->filename() + ']';
	} else if (media->poll()) {
		return u"[poll]"_q;
	}
	return u"[media]"_q;
}

[[nodiscard]] QString Line(not_null<HistoryItem*> item) {
	const auto when = base::unixtime::parse(item->date()).toString(
		u"dd.MM HH:mm"_q);
	const auto from = item->out()
		? u"Me"_q
		: item->from()
		? item->from()->name()
		: item->history()->peer->name();
	auto text = item->originalText().text;
	const auto media = MediaLabel(item);
	if (!media.isEmpty()) {
		text = text.isEmpty() ? media : (media + ' ' + text);
	}
	return u"[%1] %2: %3"_q.arg(when, from, text);
}

struct Collected {
	QString text;
	int count = 0;
	int unread = 0;
};

// Loaded messages of the chat (or topic), the newest last.
[[nodiscard]] Collected Collect(
		not_null<History*> history,
		MsgId rootId,
		MsgId after,
		int recent) {
	auto lines = QStringList();
	for (const auto &block : history->blocks) {
		for (const auto &view : block->messages) {
			const auto item = view->data();
			if (item->isService()
				|| !item->isRegular()
				|| (rootId && item->topicRootId() != rootId)
				|| (after && item->id <= after)) {
				continue;
			}
			lines.push_back(Line(item));
		}
	}
	if (!after && recent > 0 && lines.size() > recent) {
		lines = lines.mid(lines.size() - recent);
	}
	if (lines.size() > kMaxMessages) {
		lines = lines.mid(lines.size() - kMaxMessages);
	}
	auto size = 0;
	auto from = int(lines.size());
	while (from > 0 && size + lines[from - 1].size() < kMaxChars) {
		size += lines[--from].size() + 1;
	}
	lines = lines.mid(from);
	return { .text = lines.join('\n'), .count = int(lines.size()) };
}

[[nodiscard]] QString ChatName(not_null<Data::Thread*> thread) {
	if (const auto topic = dynamic_cast<Data::ForumTopic*>(thread.get())) {
		return topic->title() + u" ("_q
			+ thread->owningHistory()->peer->name() + ')';
	}
	return thread->owningHistory()->peer->name();
}

[[nodiscard]] QString SaveToNotesDigest(const QString &title, const QString &body);

void AiBox(not_null<Ui::GenericBox*> box, Request request) {
	box->setTitle(rpl::single(request.title));
	box->setWidth(st::boxWideWidth);
	const auto label = box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		u"Thinking…"_q,
		st::boxLabel));
	label->setSelectable(true);
	const auto engine = box->lifetime().make_state<Ai::Engine>(
		std::vector<Ai::ToolSpec>(),
		Ai::Engine::Callbacks{
			.updated = [=] {},
			.finished = [=] {},
			.system = [system = request.system] { return system; },
		});
	const auto answer = [=] {
		const auto &messages = engine->messages();
		for (auto i = int(messages.size()) - 1; i >= 0; --i) {
			if (messages[i].role == Ai::Message::Role::Assistant
				|| messages[i].role == Ai::Message::Role::Notice) {
				return messages[i].text;
			}
		}
		return QString();
	};
	const auto lastText = box->lifetime().make_state<QString>();
	const auto refresh = [=] {
		// The first question carries the chat; later ones are shown.
		auto parts = QStringList();
		const auto &messages = engine->messages();
		for (auto i = 0; i != int(messages.size()); ++i) {
			const auto &message = messages[i];
			using Role = Ai::Message::Role;
			if (message.role == Role::User && i > 0) {
				parts.push_back(u"— "_q + message.text);
			} else if ((message.role == Role::Assistant
					|| message.role == Role::Notice)
				&& !message.text.isEmpty()) {
				parts.push_back(message.text.trimmed());
			}
		}
		if (engine->busy()
			&& (messages.empty()
				|| messages.back().role == Ai::Message::Role::User
				|| messages.back().text.isEmpty())) {
			parts.push_back(u"Thinking…"_q);
		}
		const auto next = parts.join(u"\n\n"_q);
		if (next != *lastText) {
			*lastText = next;
			label->setText(next);
			label->resizeToWidth(st::boxWideWidth
				- st::boxRowPadding.left()
				- st::boxRowPadding.right());
		}
	};
	// Only re-render when the text changes; avoid resetting selection while idle.
	const auto timer = box->lifetime().make_state<base::Timer>(refresh);
	timer->callEach(150);

	Ui::AddSkip(box->verticalLayout());
	const auto field = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		Ui::InputField::Mode::MultiLine,
		rpl::single(u"Ask more…"_q)));
	field->submits() | rpl::on_next([=] {
		const auto text = field->getLastText().trimmed();
		if (!text.isEmpty() && !engine->busy()) {
			engine->send(text);
			field->clear();
		}
	}, field->lifetime());
	const auto provider = Ai::FindProvider(Ai::CurrentConfig().provider);
	Ui::AddDividerText(
		box->verticalLayout(),
		rpl::single(u"Sent to %1. Change it in Notes → ⋯ → AI settings."_q
			.arg(provider.title)));

	if (request.apply) {
		box->addButton(rpl::single(request.applyText), [=] {
			const auto text = answer().trimmed();
			if (!text.isEmpty() && !engine->busy()) {
				request.apply(text);
				box->closeBox();
			}
		});
	}
	box->addLeftButton(rpl::single(u"Save to Notes"_q), [=] {
		const auto txt = answer().trimmed();
		if (txt.isEmpty()) {
			box->uiShow()->showToast(u"Nothing to save yet."_q);
			return;
		}
		const auto saved = SaveToNotesDigest(request.title, txt);
		box->uiShow()->showToast(saved.isEmpty()
			? u"Could not save note."_q
			: u"Saved to Notes/AI Digests/%1"_q.arg(saved));
	});
	box->addButton(rpl::single(u"Copy"_q), [=] {
		QGuiApplication::clipboard()->setText(answer().trimmed());
		box->uiShow()->showToast(u"Copied."_q);
	});
	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	box->setFocusCallback([=] { field->setFocusFast(); });

	if (!Ai::Ready()) {
		timer->cancel();
		label->setText(u"AI is not set up yet. Choose a provider and paste "
			"its key in the AI settings: Groq, Gemini, OpenRouter and others "
			"have free plans, Ollama runs on this computer."_q);
		box->addLeftButton(rpl::single(u"AI settings"_q), [=] {
			box->uiShow()->showBox(Box(Notes::AiSettingsBox));
		});
		return;
	}
	engine->send(request.prompt);
	refresh();
}

[[nodiscard]] QString SaveToNotesDigest(const QString &title, const QString &body) {
	const auto clean = body.trimmed();
	if (clean.isEmpty()) {
		return QString();
	}
	const auto dirPath = Notes::Folder() + u"/AI Digests"_q;
	QDir().mkpath(dirPath);
	auto safe = title.trimmed();
	safe.replace(QRegularExpression(u"[\\\\/:*?\"<>|\\x00-\\x1f]+"_q), u"_"_q);
	if (safe.isEmpty()) {
		safe = u"AI Summary"_q;
	}
	const auto stamp = QDateTime::currentDateTime().toString(u"yyyy-MM-dd_HH-mm"_q);
	const auto fileName = u"%1_%2.md"_q.arg(stamp, safe.left(48));
	const auto fullPath = QDir(dirPath).filePath(fileName);
	QFile f(fullPath);
	if (!f.open(QIODevice::WriteOnly)) {
		return QString();
	}
	const auto md = u"# %1\n\n_%2_ · #ai-summary\n\n%3\n"_q
		.arg(title)
		.arg(QDateTime::currentDateTime().toString(u"yyyy-MM-dd HH:mm"_q))
		.arg(clean);
	f.write(md.toUtf8());
	f.close();
	Notes::NotifyFolderChanged();
	return fileName;
}

void TryLocalWhisperTranscribe(
		const QString &audioPath,
		Fn<void(QString text, QString error)> done) {
	crl::async([=] {
		const auto whisperPy = QStandardPaths::findExecutable(u"whisper"_q);
		const auto whisperCli = QStandardPaths::findExecutable(u"whisper-cli"_q);
		if (whisperPy.isEmpty() && whisperCli.isEmpty()) {
			crl::on_main([=] {
				done(QString(), u"No cloud AI key or local Whisper CLI found.\n"
					"Paste a free Groq key in Notes → ⋯ → AI settings, or install local `whisper` / `whisper-cli`."_q);
			});
			return;
		}
		QTemporaryDir tmp;
		if (!tmp.isValid()) {
			crl::on_main([=] { done(QString(), u"Could not create temp directory."_q); });
			return;
		}
		QString text;
		if (!whisperPy.isEmpty()) {
			QProcess p;
			p.start(whisperPy, {
				audioPath,
				u"--model"_q, u"base"_q,
				u"--output_format"_q, u"txt"_q,
				u"--output_dir"_q, tmp.path(),
			});
			if (p.waitForFinished(180000) && p.exitCode() == 0) {
				const auto txts = QDir(tmp.path()).entryInfoList({ u"*.txt"_q }, QDir::Files);
				if (!txts.isEmpty()) {
					QFile f(txts.front().absoluteFilePath());
					if (f.open(QIODevice::ReadOnly)) {
						text = QString::fromUtf8(f.readAll()).trimmed();
					}
				}
			}
		}
		crl::on_main([=] {
			if (!text.isEmpty()) {
				done(text, QString());
			} else {
				done(QString(), u"Local Whisper did not return a transcript."_q);
			}
		});
	});
}

void ShowAi(std::shared_ptr<Ui::Show> show, Request request) {
	show->showBox(Box(AiBox, std::move(request)));
}

void Summarize(
		not_null<Window::SessionController*> controller,
		not_null<Data::Thread*> thread,
		bool unread) {
	const auto history = thread->owningHistory();
	const auto topic = dynamic_cast<Data::ForumTopic*>(thread.get());
	const auto rootId = topic ? topic->rootId() : MsgId();
	const auto after = (unread && !topic) ? history->inboxReadTillId() : 0;
	auto collected = Collect(history, rootId, after, kRecentMessages);
	auto what = u"the unread messages"_q;
	if (collected.count == 0 && after) {
		collected = Collect(history, rootId, 0, kRecentMessages);
		what = u"the latest messages (nothing is unread)"_q;
	} else if (!after) {
		what = u"the latest messages"_q;
	}
	if (collected.count == 0) {
		controller->showToast(u"No messages are loaded in this chat yet."_q);
		return;
	}
	ShowAi(controller->uiShow(), {
		.title = u"What did I miss"_q,
		.system = u"You summarize Telegram chats for the user (\"Me\"). "
			"Reply in %1 unless the user asks otherwise. Be brief: the main "
			"topics as bullet points, decisions, plans and dates, questions "
			"or requests to Me, important links. Name who said what when it "
			"matters. Use only the messages given; do not invent."_q
				.arg(MyLanguage()),
		.prompt = u"Chat: %1. Summarize %2 (%3):\n\n%4"_q.arg(
			ChatName(thread),
			what,
			QString::number(collected.count),
			collected.text),
	});
}

void Ask(
		not_null<Window::SessionController*> controller,
		not_null<Data::Thread*> thread) {
	const auto history = thread->owningHistory();
	const auto topic = dynamic_cast<Data::ForumTopic*>(thread.get());
	const auto collected = Collect(
		history,
		topic ? topic->rootId() : MsgId(),
		0,
		kMaxMessages);
	if (collected.count == 0) {
		controller->showToast(u"No messages are loaded in this chat yet."_q);
		return;
	}
	ShowAi(controller->uiShow(), {
		.title = u"Ask about this chat"_q,
		.system = u"You answer the user's (\"Me\") questions about a "
			"Telegram chat, using only its messages given below. Quote the "
			"date and the author when you point to a message. If the "
			"answer is not in the messages, say so. Reply in the language "
			"of the question, or in %1."_q.arg(MyLanguage()),
		.prompt = u"Chat: %1, the last %2 loaded messages:\n\n%3\n\n"
			"First, in two or three sentences: what is this chat about "
			"lately? Then wait for my questions."_q.arg(
				ChatName(thread),
				QString::number(collected.count),
				collected.text),
	});
}

void ShowTranscript(
		not_null<Window::SessionController*> controller,
		not_null<DocumentData*> document,
		FullMsgId itemId) {
	const auto status = std::make_shared<rpl::variable<QString>>(
		u"Getting the sound…"_q);
	const auto result = std::make_shared<QString>();
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Transcript"_q));
		box->setWidth(st::boxWideWidth);
		const auto label = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			status->value(),
			st::boxLabel));
		label->setSelectable(true);
		box->addLeftButton(rpl::single(u"Save to Notes"_q), [=] {
			if (result->trimmed().isEmpty()) {
				box->uiShow()->showToast(u"Transcript is not ready yet."_q);
				return;
			}
			const auto saved = SaveToNotesDigest(u"Voice Transcript"_q, *result);
			box->uiShow()->showToast(saved.isEmpty()
				? u"Could not save note."_q
				: u"Saved to Notes/AI Digests/%1"_q.arg(saved));
		});
		box->addButton(rpl::single(u"Summarize"_q), [=] {
			if (result->trimmed().isEmpty()) {
				box->uiShow()->showToast(u"Transcript is not ready yet."_q);
				return;
			}
			ShowAi(box->uiShow(), {
				.title = u"Voice Summary"_q,
				.system = u"Summarize this voice message transcript in %1 as 3-5 concise bullet points with key action items."_q.arg(MyLanguage()),
				.prompt = *result,
			});
		});
		box->addButton(rpl::single(u"Copy"_q), [=] {
			QGuiApplication::clipboard()->setText(*result);
			box->uiShow()->showToast(u"Copied."_q);
		});
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
	const auto name = document->filename().isEmpty()
		? (document->isVideoMessage() ? u"round.mp4"_q : u"voice.ogg"_q)
		: document->filename();
	const auto send = [=](QString path) {
		if (!Ai::CanTranscribe()) {
			*status = u"Running local offline Whisper…"_q;
			TryLocalWhisperTranscribe(path, [=](QString text, QString error) {
				*result = text;
				*status = error.isEmpty() ? text : error;
			});
			return;
		}
		auto file = QFile(path);
		if (!file.open(QIODevice::ReadOnly)) {
			*status = u"Could not read the file."_q;
			return;
		}
		*status = u"Listening…"_q;
		Ai::Transcribe(file.readAll(), name, [=](QString text, QString error) {
			*result = text;
			*status = error.isEmpty() ? text : error;
		});
	};
	const auto local = document->filepath(true);
	if (!local.isEmpty()) {
		send(local);
		return;
	}
	auto safeName = QFileInfo(name).fileName();
	safeName.replace(QRegularExpression(u"[\\\\/:*?\"<>|\\x00-\\x1f]+"_q), u"_"_q);
	if (safeName.isEmpty() || safeName == u"."_q || safeName == u".."_q) {
		safeName = u"audio.ogg"_q;
	}
	const auto path = QDir::temp().filePath(
		u"xogram-transcribe-%1-%2"_q.arg(document->id).arg(safeName));
	QFile::remove(path);
	document->save(Data::FileOriginMessage(itemId), path);
	const auto weak = base::make_weak(controller.get());
	const auto lifetime = std::make_shared<rpl::lifetime>();
	const auto done = std::make_shared<bool>(false);
	const auto check = [=] {
		if (*done) {
			return;
		}
		if (!weak.get()) {
			*done = true;
			lifetime->destroy();
			return;
		}
		if (document->loading()) {
			return;
		}
		*done = true;
		lifetime->destroy();
		if (QFileInfo(path).size() == document->size) {
			send(path);
		} else {
			QFile::remove(path);
		}
	};
	document->session().downloaderTaskFinished(
	) | rpl::on_next(check, *lifetime);
	controller->lifetime().add([=] {
		*done = true;
		lifetime->destroy();
	});
	crl::on_main(check);
}

void Find(
		not_null<Window::SessionController*> controller,
		not_null<Data::Thread*> thread) {
	const auto history = thread->owningHistory();
	const auto topic = dynamic_cast<Data::ForumTopic*>(thread.get());
	const auto rootId = topic ? topic->rootId() : MsgId();
	// The loaded messages with their ids, so the answer can point at them.
	auto lines = QStringList();
	auto texts = base::flat_map<int64, std::pair<QString, QString>>();
	for (const auto &block : history->blocks) {
		for (const auto &view : block->messages) {
			const auto item = view->data();
			if (item->isService()
				|| !item->isRegular()
				|| (rootId && item->topicRootId() != rootId)) {
				continue;
			}
			const auto line = Line(item);
			lines.push_back(u"#%1 %2"_q.arg(item->id.bare).arg(line));
			const auto stamp = line.section(']', 0, 0).mid(1);
			const auto rest = line.section(u"] "_q, 1);
			const auto author = rest.section(u": "_q, 0, 0).trimmed();
			const auto body = rest.section(u": "_q, 1);
			texts.emplace(
				item->id.bare,
				std::make_pair(
					author + u" · "_q + stamp,
					body));
		}
	}
	if (lines.size() > kMaxMessages) {
		lines = lines.mid(lines.size() - kMaxMessages);
	}
	auto size = 0;
	auto from = int(lines.size());
	while (from > 0 && size + lines[from - 1].size() < kMaxChars) {
		size += lines[--from].size() + 1;
	}
	lines = lines.mid(from);
	if (lines.isEmpty()) {
		controller->showToast(u"No messages are loaded in this chat yet."_q);
		return;
	}
	const auto weak = base::make_weak(controller);
	const auto peer = history->peer;
	const auto corpus = lines.join('\n');
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Find in this chat"_q));
		box->setWidth(st::boxWideWidth);
		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(u"What are you looking for, in your words"_q)));
		const auto status = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			u"Searches the %1 loaded messages by meaning."_q.arg(lines.size()),
			st::boxDividerLabel));
		const auto results = box->verticalLayout()->add(
			object_ptr<Cards::CardList>(box->verticalLayout()));
		const auto engine = box->lifetime().make_state<std::unique_ptr<Ai::Engine>>();
		const auto search = [=] {
			const auto query = field->getLastText().trimmed();
			if (query.isEmpty() || (*engine && (*engine)->busy())) {
				return;
			}
			status->setText(u"Looking…"_q);
			*engine = std::make_unique<Ai::Engine>(
				std::vector<Ai::ToolSpec>(),
				Ai::Engine::Callbacks{
					.finished = crl::guard(box, [=] {
						auto answer = QString();
						for (const auto &m : (*engine)->messages()) {
							if (m.role == Ai::Message::Role::Assistant) {
								answer = m.text;
							}
						}
						const auto a = answer.indexOf('[');
						const auto b = answer.lastIndexOf(']');
						const auto array = (a >= 0 && b > a)
							? QJsonDocument::fromJson(
								answer.mid(a, b - a + 1).toUtf8()).array()
							: QJsonArray();
						auto cards = std::vector<Cards::Card>();
						for (const auto &value : array) {
							const auto object = value.toObject();
							const auto id = int64(object.value(u"id"_q).toDouble());
							const auto i = texts.find(id);
							if (i == texts.end()) {
								continue;
							}
							cards.push_back({
								.id = QString::number(id),
								.title = i->second.first,
								.subtitle = object.value(u"why"_q).toString(),
								.description = i->second.second,
							});
						}
						status->setText(cards.empty()
							? (answer.isEmpty()
								? u"No answer from the AI."_q
								: u"Nothing like that in the loaded messages."_q)
							: u"Click a message to go to it."_q);
						results->setCards(std::move(cards));
					}),
					.system = [=] {
						return u"You find messages in a Telegram chat by meaning. "
							"Each line is #id [date] author: text. Reply with only "
							"a JSON array of up to 8 objects {\"id\": number, "
							"\"why\": a few words in %1}, the best match first; "
							"an empty array if nothing fits."_q.arg(MyLanguage());
					},
				});
			(*engine)->send(u"Messages:\n%1\n\nFind: %2"_q.arg(corpus, query));
		};
		field->submits() | rpl::on_next(search, field->lifetime());
		results->clicks() | rpl::on_next([=](QString id) {
			if (const auto strong = weak.get()) {
				box->closeBox();
				strong->showPeerHistory(
					peer,
					Window::SectionShow::Way::Forward,
					MsgId(id.toLongLong()));
			}
		}, results->lifetime());
		box->setFocusCallback([=] { field->setFocusFast(); });
		box->addButton(rpl::single(u"Find"_q), search);
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
		if (!Ai::Ready()) {
			status->setText(u"AI is not set up yet: open the AI settings in "
				"the notes and paste a key."_q);
		}
	}));
}

[[nodiscard]] QString Rewrite(const QString &how, const QString &text) {
	return u"%1\n\nMessage:\n%2"_q.arg(how, text);
}

} // namespace


void AddPeerActions(
		not_null<Window::SessionController*> controller,
		not_null<Data::Thread*> thread,
		const Ui::Menu::MenuCallback &addAction) {
	const auto weak = base::make_weak(controller.get());
	const auto weakThread = base::make_weak(thread.get());
	addAction(u"AI: what did I miss"_q, [=] {
		if (const auto strong = weak.get()) {
			if (const auto thread = weakThread.get()) {
				Summarize(strong, thread, true);
			}
		}
	}, &st::menuIconFaq);
	addAction(u"AI: find in this chat"_q, [=] {
		if (const auto strong = weak.get()) {
			if (const auto thread = weakThread.get()) {
				Find(strong, thread);
			}
		}
	}, &st::menuIconSearch);
	addAction(u"AI: ask about this chat"_q, [=] {
		if (const auto strong = weak.get()) {
			if (const auto thread = weakThread.get()) {
				Ask(strong, thread);
			}
		}
	}, &st::menuIconFaq);
}

void FillMessageMenu(
		not_null<Ui::PopupMenu*> menu,
		not_null<HistoryItem*> item,
		not_null<Window::SessionController*> controller) {
	if (!item->isRegular()) {
		return;
	}
	const auto text = item->originalText().text;
	const auto weak = base::make_weak(controller.get());
	const auto id = item->fullId();
	const auto media = item->media();
	const auto document = media ? media->document() : nullptr;
	if (document
		&& (document->isVoiceMessage()
			|| document->isVideoMessage()
			|| document->isAudioFile()
			|| document->isVideoFile())
		&& document->size < 25 * 1024 * 1024) {
		menu->addAction(u"AI: transcribe"_q, [=] {
			if (const auto strong = weak.get()) {
				ShowTranscript(strong, document, id);
			}
		}, &st::menuIconTranslate);
	}
	if (!text.trimmed().isEmpty()) {
		menu->addAction(u"AI: translate and explain"_q, [=] {
			if (const auto strong = weak.get()) {
				ShowAi(strong->uiShow(), {
					.title = u"Translate and explain"_q,
					.system = u"Translate the Telegram message into %1 (if "
						"it already is in %1, into English). Then, only if "
						"something in it is unclear (slang, abbreviations, "
						"references), explain it in one or two short lines. "
						"No preamble."_q.arg(MyLanguage()),
					.prompt = text,
				});
			}
		}, &st::menuIconTranslate);
	}
	menu->addAction(u"AI: summarize from here"_q, [=] {
		const auto strong = weak.get();
		if (!strong) {
			return;
		}
		const auto found = strong->session().data().message(id);
		if (!found) {
			return;
		}
		const auto history = found->history();
		const auto collected = Collect(
			history,
			found->topicRootId(),
			found->id - 1,
			0);
		if (collected.count == 0) {
			return;
		}
		ShowAi(strong->uiShow(), {
			.title = u"Summary"_q,
			.system = u"You summarize Telegram chats for the user (\"Me\"). "
				"Reply in %1. Be brief: main topics as bullet points, "
				"decisions, dates, questions to Me. Use only the messages "
				"given."_q.arg(MyLanguage()),
			.prompt = u"Chat: %1. Summarize these %2 messages:\n\n%3"_q.arg(
				history->peer->name(),
				QString::number(collected.count),
				collected.text),
		});
	}, &st::menuIconFaq);
}

void AttachToField(
		not_null<Ui::InputField*> field,
		std::shared_ptr<Ui::Show> show) {
	const auto weak = base::make_weak(field.get());
	field->addContextMenuHook([=](Ui::InputField::ContextMenuRequest request) {
		const auto strong = weak.get();
		if (!strong) {
			return;
		}
		const auto edit = strong->rawTextEdit();
		const auto cursor = edit->textCursor();
		const auto selected = cursor.hasSelection();
		const auto text = selected
			? cursor.selection().toPlainText()
			: strong->getLastText();
		if (text.trimmed().isEmpty()) {
			return;
		}
		const auto from = selected ? cursor.selectionStart() : 0;
		const auto till = selected
			? cursor.selectionEnd()
			: int(edit->document()->characterCount() - 1);
		const auto replace = [=](QString result) {
			const auto strong = weak.get();
			if (!strong) {
				return;
			}
			const auto edit = strong->rawTextEdit();
			auto cursor = QTextCursor(edit->document());
			cursor.setPosition(from);
			cursor.setPosition(
				std::min(till, edit->document()->characterCount() - 1),
				QTextCursor::KeepAnchor);
			cursor.insertText(result);
			strong->setFocus();
		};
		const auto rewrite = [=](QString title, QString how) {
			ShowAi(show, {
				.title = title,
				.system = u"You edit a message the user is about to send in "
					"Telegram. Do what is asked and return only the new "
					"message text: no quotes, no comments, no preamble. Keep "
					"the meaning, emoji, links and the person's voice."_q,
				.prompt = Rewrite(how, text),
				.applyText = selected ? u"Replace"_q : u"Use"_q,
				.apply = replace,
			});
		};
		request.menu->addSeparator();
		const auto add = [&](QString title, QString how) {
			request.menu->addAction(u"AI: "_q + title, [=] {
				rewrite(title, how);
			});
		};
		add(u"fix mistakes"_q, u"Fix spelling, grammar and punctuation. "
			"Change nothing else."_q);
		add(u"make it shorter"_q, u"Make it shorter and clearer."_q);
		add(u"make it polite"_q, u"Make it polite and friendly."_q);
		add(u"make it formal"_q, u"Rewrite it in a formal, business tone."_q);
		add(u"translate to English"_q, u"Translate it into English."_q);
		if (MyLanguage() != u"English"_q) {
			add(u"translate to "_q + MyLanguage(), u"Translate it into %1."_q
				.arg(MyLanguage()));
		}
	});
}

} // namespace Xogram::ChatAi
