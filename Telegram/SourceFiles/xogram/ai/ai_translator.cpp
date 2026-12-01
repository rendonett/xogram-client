// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/ai/ai_translator.h"

#include "ayu/features/translator/html_parser.h"
#include "main/main_session.h"
#include "xogram/notes/notes_ai.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QLocale>
#include <QtCore/QPointer>

namespace Xogram::ChatAi {
namespace {

namespace Ai = Xogram::Notes::Ai;

[[nodiscard]] QString LanguageName(const QString &code) {
	const auto locale = QLocale(code);
	return (locale.language() == QLocale::C)
		? code
		: QLocale::languageToString(locale.language());
}

} // namespace

AiTranslator &AiTranslator::instance() {
	static auto result = AiTranslator();
	return result;
}

void AiTranslator::startTranslation(
		const Ayu::Translator::StartTranslationArgs &args) {
	const auto &texts = args.parsedData.texts;
	if (texts.empty() || !Ai::Ready()) {
		if (args.onFail) {
			args.onFail();
		}
		return;
	}
	auto input = QJsonArray();
	for (const auto &text : texts) {
		input.push_back(Ayu::Translator::Html::entitiesToHtml(text));
	}
	const auto count = int(texts.size());
	const auto to = LanguageName(args.parsedData.toLang);
	const auto onSuccess = args.onSuccess;
	const auto onFail = args.onFail;
	const auto engine = std::make_shared<QPointer<Ai::Engine>>();
	const auto alive = std::make_shared<bool>(true);
	if (args.session) {
		args.session->lifetime().add([=] {
			*alive = false;
			if (const auto self = engine->data()) {
				self->deleteLater();
			}
		});
	}
	*engine = new Ai::Engine({}, Ai::Engine::Callbacks{
		.updated = [] {},
		.finished = [=] {
			const auto self = engine->data();
			if (!self) {
				return;
			}
			auto answer = QString();
			for (const auto &message : self->messages()) {
				if (message.role == Ai::Message::Role::Assistant) {
					answer = message.text;
				}
			}
			self->deleteLater();
			if (!*alive) {
				return;
			}
			const auto from = answer.indexOf('[');
			const auto till = answer.lastIndexOf(']');
			const auto array = (from >= 0 && till > from)
				? QJsonDocument::fromJson(
					answer.mid(from, till - from + 1).toUtf8()).array()
				: QJsonArray();
			if (array.size() != count) {
				if (onFail) {
					onFail();
				}
				return;
			}
			auto result = std::vector<TextWithEntities>();
			for (const auto &value : array) {
				result.push_back(
					Ayu::Translator::Html::htmlToEntities(value.toString()));
			}
			if (onSuccess) {
				onSuccess(result);
			}
		},
		.system = [=] {
			return u"You translate Telegram messages into %1. The input is "
				"a JSON array of messages with simple HTML tags (b, i, u, s, "
				"code, pre, a, blockquote, span). Reply with only a JSON "
				"array of the same length: each message translated, the "
				"tags kept around the same words, links, names, code and "
				"emoji unchanged. Nothing else, no comments."_q.arg(to);
		},
	});
	(*engine)->send(QString::fromUtf8(
		QJsonDocument(input).toJson(QJsonDocument::Compact)));
}

} // namespace Xogram::ChatAi
