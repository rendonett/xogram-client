// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/net/ws_bridge_box.h"

#include "xogram/net/ws_bridge.h"
#include "xogram/ui/xogram_cards.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/layers/show.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_xogram_cards.h"

#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

namespace Xogram::WsBridge {
namespace {

[[nodiscard]] QString Size(qint64 bytes) {
	return (bytes < 1024 * 1024)
		? u"%1 KB"_q.arg((bytes + 1023) / 1024)
		: u"%1 MB"_q.arg(bytes / (1024. * 1024.), 0, 'f', 1);
}

[[nodiscard]] std::vector<Cards::Card> StatusCards() {
	using namespace Cards;
	const auto &options = Current();
	const auto stats = CurrentStats();
	auto badges = std::vector<Badge>();
	if (options.enabled && stats.running) {
		badges.push_back({ u"on"_q, BadgeKind::Success });
	} else if (options.enabled) {
		badges.push_back({ u"not started"_q, BadgeKind::Danger });
	} else {
		badges.push_back({ u"off"_q, BadgeKind::Muted });
	}
	auto result = std::vector<Card>{ Card{
		.id = u"switch"_q,
		.title = u"Through WebSocket"_q,
		.subtitle = stats.running
			? u"local proxy 127.0.0.1:%1"_q.arg(stats.port)
			: u"the way web.telegram.org connects"_q,
		.description = u"When Telegram is blocked or slow, xogram connects "
			"through the same WebSocket servers the web version uses, and "
			"straight to Telegram if those are not reachable."_q,
		.badges = std::move(badges),
		.preview = Cards::LetterTile(u"ws-bridge"_q, u"⇄"_q, st::xoCardAvatar),
		.toggle = options.enabled,
		.descriptionLines = 4,
	} };
	result.push_back({
		.id = u"auto"_q,
		.title = u"Turn on by itself"_q,
		.subtitle = u"when Telegram does not answer for half a minute"_q,
		.preview = Cards::LetterTile(u"ws-auto"_q, u"A"_q, st::xoCardAvatar),
		.toggle = options.autoEnable,
	});
	if (!options.enabled) {
		return result;
	}
	result.push_back({
		.id = u"connections"_q,
		.title = u"Connections open: %1"_q.arg(stats.active),
		.subtitle = u"%1 through WebSocket · %2 direct · %3 failed"_q.arg(
			stats.viaWebSocket).arg(stats.viaFallback).arg(stats.failed),
		.description = stats.lastError.isEmpty()
			? QString()
			: (u"Last problem: "_q + stats.lastError),
		.preview = Cards::LetterTile(u"ws-links"_q, u"#"_q, st::xoCardAvatar),
	});
	result.push_back({
		.id = u"traffic"_q,
		.title = u"↑ %1   ↓ %2"_q.arg(Size(stats.sent), Size(stats.received)),
		.subtitle = u"sent and received since the start"_q,
		.preview = Cards::LetterTile(u"ws-traffic"_q, u"⇅"_q, st::xoCardAvatar),
	});
	return result;
}

} // namespace

void ShowBox(not_null<Window::SessionController*> controller) {
	ShowBox(controller->uiShow());
}

void ShowBox(std::shared_ptr<Ui::Show> show, bool stuck) {
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Bypass blocking"_q));
		box->setWidth(st::boxWideWidth);
		const auto content = box->verticalLayout();
		if (stuck && !Current().enabled) {
			Ui::AddDividerText(
				content,
				rpl::single(u"Telegram does not answer. If it is blocked "
					"where you are, turn this on: no VPN or other programs "
					"needed."_q));
		}
		const auto cards = content->add(object_ptr<Cards::CardList>(content));
		cards->setCards(StatusCards());
		StatsChanges() | rpl::on_next([=] {
			cards->setCards(StatusCards());
		}, cards->lifetime());

		Ui::AddSkip(content);
		Ui::AddSubsectionTitle(
			content,
			rpl::single(u"Addresses of the WebSocket servers"_q));
		const auto field = content->add(
			object_ptr<Ui::InputField>(
				content,
				st::defaultInputField,
				rpl::single(u"DC:IP, like 2:149.154.167.220"_q),
				Current().dcIps),
			st::boxRowPadding);
		Ui::AddSkip(content);
		Ui::AddDividerText(
			content,
			rpl::single(u"Each DC listed connects to that address with the "
				"name kwsN.web.telegram.org, so a blocked name does not "
				"matter. A DC not listed is looked up by name. If photos or "
				"videos do not load, try leaving only "
				"4:149.154.167.220. Behind an HTTP proxy set HTTPS_PROXY. "
				"The idea comes from Flowseal/tg-ws-proxy."_q));

		const auto apply = [=](bool enabled) {
			auto options = Current();
			options.enabled = enabled;
			options.dcIps = field->getLastText().trimmed();
			Apply(options);
			cards->setCards(StatusCards());
		};
		cards->toggles() | rpl::on_next([=](std::pair<QString, bool> toggle) {
			if (toggle.first == u"auto"_q) {
				auto options = Current();
				options.autoEnable = toggle.second;
				Apply(options);
				return;
			}
			crl::on_main(cards, [=] { apply(toggle.second); });
		}, cards->lifetime());

		box->addButton(rpl::single(u"Save"_q), [=] {
			apply(Current().enabled);
			box->closeBox();
		});
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
		box->addLeftButton(rpl::single(u"Copy link"_q), [=] {
			QGuiApplication::clipboard()->setText(Link());
			box->showToast(u"The proxy link is copied: other apps on this "
				"computer can use it while xogram runs."_q);
		});
	}));
}

} // namespace Xogram::WsBridge
