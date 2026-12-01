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
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/layers/show.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_xogram_cards.h"

#include <QtCore/QPointer>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

namespace Xogram::WsBridge {
namespace {

[[nodiscard]] QString Size(qint64 bytes) {
	if (bytes < 1024 * 1024) {
		return u"%1 KB"_q.arg((bytes + 1023) / 1024);
	}
	return u"%1 MB"_q.arg(bytes / (1024. * 1024.), 0, 'f', 1);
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
	if (!options.fakeTlsDomain.trimmed().isEmpty()) {
		badges.push_back({ u"Fake TLS"_q, BadgeKind::Accent });
	}
	auto result = std::vector<Card>{ Card{
		.id = u"switch"_q,
		.title = u"Through WebSocket (tg-ws-proxy)"_q,
		.subtitle = stats.running
			? u"local proxy 127.0.0.1:%1"_q.arg(stats.port)
			: u"WebSocket + SNI fronting + Cloudflare Proxy + H2"_q,
		.description = u"Bypasses Telegram blocking without a VPN using "
			"the embedded Flowseal/tg-ws-proxy engine: warm WS pools, "
			"SNI domain fronting, Cloudflare Proxy + HTTP/2 media, "
			"and direct TCP fallback."_q,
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
	result.push_back({
		.id = u"cf"_q,
		.title = u"Cloudflare Proxy fallback"_q,
		.subtitle = stats.cfDomains
			? u"%1 CF domains in pool · auto TLS/HTTP"_q.arg(stats.cfDomains)
			: u"routes through Cloudflare when direct WS is blocked"_q,
		.preview = Cards::LetterTile(u"ws-cf"_q, u"CF"_q, st::xoCardAvatar),
		.toggle = options.cfProxy,
	});
	if (options.cfProxy) {
		result.push_back({
			.id = u"h2"_q,
			.title = u"HTTP/2 media over Cloudflare"_q,
			.subtitle = u"multiplexed photo & video transfers with replay"_q,
			.preview = Cards::LetterTile(u"ws-h2"_q, u"H2"_q, st::xoCardAvatar),
			.toggle = options.cfH2,
		});
		if (options.cfUserDomains.trimmed().isEmpty()) {
			result.push_back({
				.id = u"refresh"_q,
				.title = u"Auto-update CF domains list"_q,
				.subtitle = u"fetches fresh domains from Flowseal/tg-ws-proxy on GitHub"_q,
				.preview = Cards::LetterTile(u"ws-sync"_q, u"↻"_q, st::xoCardAvatar),
				.toggle = options.cfAutoRefresh,
			});
		}
	}
	if (!options.enabled) {
		return result;
	}
	const auto poolTotal = stats.poolHits + stats.poolMisses;
	const auto poolText = poolTotal
		? u" · pool %1/%2"_q.arg(stats.poolHits).arg(poolTotal)
		: QString();
	result.push_back({
		.id = u"connections"_q,
		.title = u"Connections open: %1 (total %2)"_q.arg(stats.active).arg(stats.total),
		.subtitle = u"WS %1 · Front %2 · CF %3 · H2 %4 · Direct %5 · Err %6%7"_q
			.arg(stats.viaWebSocket)
			.arg(stats.viaFronting)
			.arg(stats.viaCfProxy)
			.arg(stats.viaH2)
			.arg(stats.viaFallback)
			.arg(stats.failed)
			.arg(poolText),
		.description = stats.lastError.isEmpty()
			? QString()
			: (u"Last warning: "_q + stats.lastError),
		.preview = Cards::LetterTile(u"ws-links"_q, u"#"_q, st::xoCardAvatar),
		.action = u"Logs"_q,
		.descriptionLines = 2,
	});
	result.push_back({
		.id = u"traffic"_q,
		.title = u"↑ %1   ↓ %2"_q.arg(Size(stats.sent), Size(stats.received)),
		.subtitle = u"sent and received since the start"_q,
		.preview = Cards::LetterTile(u"ws-traffic"_q, u"⇅"_q, st::xoCardAvatar),
		.action = u"Restart"_q,
	});
	return result;
}

void ShowLogsBox(std::shared_ptr<Ui::Show> show) {
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"tg-ws-proxy log"_q));
		box->setWidth(st::boxWideWidth);
		const auto content = box->verticalLayout();
		const auto text = Logs();
		const auto label = content->add(
			object_ptr<Ui::FlatLabel>(
				content,
				text.isEmpty()
					? u"No log lines yet. Enable the proxy to see activity."_q
					: text,
				st::boxLabel),
			st::boxRowPadding);
		label->setSelectable(true);
		box->addLeftButton(rpl::single(u"Copy"_q), [=] {
			QGuiApplication::clipboard()->setText(Logs());
			box->showToast(u"Proxy log copied."_q);
		});
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
}

QPointer<Ui::GenericBox> &ActiveBox() {
	static auto result = QPointer<Ui::GenericBox>();
	return result;
}

} // namespace

void ShowBox(not_null<Window::SessionController*> controller) {
	ShowBox(controller->uiShow());
}

void ShowBox(std::shared_ptr<Ui::Show> show, bool stuck) {
	if (ActiveBox()) {
		return;
	}
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		ActiveBox() = box.get();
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
			rpl::single(u"DC → IP addresses (direct WebSocket)"_q));
		const auto dcField = content->add(
			object_ptr<Ui::InputField>(
				content,
				st::defaultInputField,
				rpl::single(u"2:149.154.167.220, 4:149.154.167.220"_q),
				Current().dcIps),
			st::boxRowPadding);

		Ui::AddSkip(content);
		Ui::AddSubsectionTitle(
			content,
			rpl::single(u"Custom Cloudflare domains (optional)"_q));
		const auto cfUserField = content->add(
			object_ptr<Ui::InputField>(
				content,
				st::defaultInputField,
				rpl::single(u"example.com (comma-separated, overrides auto pool)"_q),
				Current().cfUserDomains),
			st::boxRowPadding);

		Ui::AddSkip(content);
		Ui::AddSubsectionTitle(
			content,
			rpl::single(u"Cloudflare Worker domains (optional)"_q));
		const auto cfWorkerField = content->add(
			object_ptr<Ui::InputField>(
				content,
				st::defaultInputField,
				rpl::single(u"my-worker.user.workers.dev"_q),
				Current().cfWorkerDomains),
			st::boxRowPadding);

		Ui::AddSkip(content);
		Ui::AddSubsectionTitle(
			content,
			rpl::single(u"Fake TLS masking domain (optional)"_q));
		const auto fakeTlsField = content->add(
			object_ptr<Ui::InputField>(
				content,
				st::defaultInputField,
				rpl::single(u"empty = dd-secret; e.g. www.google.com = ee-secret"_q),
				Current().fakeTlsDomain),
			st::boxRowPadding);

		Ui::AddSkip(content);
		Ui::AddDividerText(
			content,
			rpl::single(u"Powered by Flowseal/tg-ws-proxy (MIT). "
				"If photos or videos do not load on a non-Premium account, "
				"try leaving only 4:149.154.167.220 in DC → IP (or clear it "
				"to use Cloudflare Proxy). Press Save to apply field edits."_q));

		const auto collect = [=](Options options) {
			options.dcIps = dcField->getLastText().trimmed();
			options.cfUserDomains = cfUserField->getLastText().trimmed();
			options.cfWorkerDomains = cfWorkerField->getLastText().trimmed();
			options.fakeTlsDomain = fakeTlsField->getLastText().trimmed();
			return options;
		};
		const auto apply = [=](Options options) {
			Apply(collect(std::move(options)));
			cards->setCards(StatusCards());
		};
		cards->toggles() | rpl::on_next([=](std::pair<QString, bool> toggle) {
			auto options = Current();
			if (toggle.first == u"auto"_q) {
				options.autoEnable = toggle.second;
				Apply(collect(std::move(options)));
				return;
			} else if (toggle.first == u"cf"_q) {
				options.cfProxy = toggle.second;
			} else if (toggle.first == u"h2"_q) {
				options.cfH2 = toggle.second;
			} else if (toggle.first == u"refresh"_q) {
				options.cfAutoRefresh = toggle.second;
			} else {
				options.enabled = toggle.second;
			}
			crl::on_main(cards, [=] { apply(options); });
		}, cards->lifetime());

		cards->actions() | rpl::on_next([=](const QString &id) {
			if (id == u"connections"_q) {
				ShowLogsBox(show);
			} else if (id == u"traffic"_q) {
				crl::on_main(cards, [=] {
					Restart();
					cards->setCards(StatusCards());
				});
			}
		}, cards->lifetime());

		box->addButton(rpl::single(u"Save"_q), [=] {
			apply(Current());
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
