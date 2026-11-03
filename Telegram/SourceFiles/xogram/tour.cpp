// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/tour.h"

#include "base/call_delayed.h"
#include "settings.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "xogram/net/ws_bridge_box.h"
#include "xogram/notes/notes_ai_panel.h"
#include "xogram/notes/notes_settings.h"
#include "xogram/plugins/xogram_plugins.h"
#include "xogram/studio/studio_window.h"
#include "xogram/ui/xogram_cards.h"
#include "styles/style_layers.h"

#include <QtCore/QFile>

namespace Xogram::Tour {
namespace {

constexpr auto kFirstDelay = crl::time(2500);

[[nodiscard]] QString MarkPath() {
	return cWorkingDir() + u"xogram/tour_shown"_q;
}

} // namespace

void Show(not_null<Window::SessionController*> controller) {
	const auto weak = base::make_weak(controller);
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"What xogram adds"_q));
		box->setWidth(st::boxWideWidth);
		const auto content = box->verticalLayout();
		Ui::AddDividerText(
			content,
			rpl::single(u"Everything below is optional and off until you "
				"use it. Click a card to try it; this list stays in the main "
				"menu as \"What's in xogram\"."_q));
		const auto list = content->add(object_ptr<Cards::CardList>(content));
		list->setCards({
			{
				.id = u"bypass"_q,
				.title = u"Bypass blocking"_q,
				.subtitle = u"no VPN needed"_q,
				.description = u"Telegram through the same WebSocket servers "
					"its web version uses, when it is blocked or slow."_q,
			},
			{
				.id = u"studio"_q,
				.title = u"xogram Studio"_q,
				.subtitle = u"a drawing and photo editor"_q,
				.description = u"Layers, masks, brushes, text, shapes, "
					"Camera Raw-like adjustments, frame by frame animation. "
					"Right click a photo → Open in xogram Studio."_q,
			},
			{
				.id = u"notes"_q,
				.title = u"Notes"_q,
				.subtitle = u"Obsidian-like, beside the chats"_q,
				.description = u"Markdown notes with links, tasks, tables, "
					"formulas, drawings, reminders and version history. "
					"Right click a message → Save to note."_q,
			},
			{
				.id = u"ai"_q,
				.title = u"AI assistant"_q,
				.subtitle = u"bring a free key"_q,
				.description = u"Summaries of unread chats, translations, "
					"rewriting, help with notes. Groq, Gemini and others "
					"have free tiers."_q,
			},
			{
				.id = u"workshop"_q,
				.title = u"Make plugins with AI"_q,
				.subtitle = u"describe it in words"_q,
				.description = u"The assistant writes a plugin, checks it and "
					"saves a draft; you read it and press Install."_q,
			},
			{
				.id = u"plugins"_q,
				.title = u"Plugins"_q,
				.subtitle = u"exteraGram compatible"_q,
				.description = u"Install plugins from files or the catalog, "
					"turn them on and off, read their logs."_q,
			},
			{
				.id = u"convert"_q,
				.title = u"Media converter"_q,
				.subtitle = u"what bots charge for"_q,
				.description = u"When sending, right click a file: Convert "
					"(GIF, smaller video, sound, formats), Cut and convert "
					"the sound, Send as a voice message or round video."_q,
			},
		});
		list->clicks() | rpl::on_next([=](QString id) {
			const auto strong = weak.get();
			if (!strong) {
				return;
			}
			box->closeBox();
			if (id == u"bypass"_q) {
				Xogram::WsBridge::ShowBox(strong);
			} else if (id == u"studio"_q) {
				Xogram::Studio::OpenStudio({});
			} else if (id == u"notes"_q) {
				Xogram::Notes::SetShown(true);
			} else if (id == u"ai"_q) {
				Xogram::Notes::RequestAssistant(false);
			} else if (id == u"workshop"_q) {
				Xogram::Notes::RequestAssistant(true);
			} else if (id == u"plugins"_q) {
				Xogram::Plugins::ShowPluginsBox(strong);
			} else if (id == u"convert"_q) {
				strong->showToast(u"Attach a file to a chat, then right "
					"click it in the window that opens."_q);
			}
		}, list->lifetime());
		box->addButton(rpl::single(u"Done"_q), [=] { box->closeBox(); });
	}));
}

void MaybeShow(not_null<Window::SessionController*> controller) {
	if (QFile::exists(MarkPath())) {
		return;
	}
	QDir().mkpath(cWorkingDir() + u"xogram"_q);
	auto file = QFile(MarkPath());
	if (file.open(QIODevice::WriteOnly)) {
		file.write("1");
	}
	const auto weak = base::make_weak(controller);
	base::call_delayed(kFirstDelay, controller, [=] {
		if (const auto strong = weak.get()) {
			Show(strong);
		}
	});
}

} // namespace Xogram::Tour
