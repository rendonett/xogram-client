// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/net/ws_bridge_box.h"

#include "xogram/appearance/appearance_settings.h"
#include "xogram/net/ws_bridge.h"
#include "xogram/ui/xogram_cards.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/painter.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/padding_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_xogram_cards.h"

#include <QtCore/QPointer>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtGui/QPainterPath>
#include <QtGui/QRadialGradient>

namespace Xogram::WsBridge {
namespace {

[[nodiscard]] QString Size(qint64 bytes) {
	if (bytes < 1024 * 1024) {
		return u"%1 KB"_q.arg((bytes + 1023) / 1024);
	}
	return u"%1 MB"_q.arg(bytes / (1024. * 1024.), 0, 'f', 1);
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

[[nodiscard]] std::vector<Cards::Card> AdvancedCards() {
	using namespace Cards;
	const auto &options = Current();
	const auto stats = CurrentStats();
	auto result = std::vector<Card>();
	result.push_back({
		.id = u"auto"_q,
		.title = u"Auto-enable when blocked"_q,
		.subtitle = u"turns on automatically if Telegram stays silent for 30s"_q,
		.preview = Cards::LetterTile(u"ws-auto"_q, u"A"_q, st::xoCardAvatar),
		.toggle = options.autoEnable,
	});
	result.push_back({
		.id = u"cf"_q,
		.title = u"Cloudflare Proxy fallback"_q,
		.subtitle = stats.cfDomains
			? u"%1 CF domains in pool · auto TLS/HTTP"_q.arg(stats.cfDomains)
			: u"routes through Cloudflare when direct WebSocket is blocked"_q,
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
				.subtitle = u"fetches fresh domains from Flowseal/tg-ws-proxy"_q,
				.preview = Cards::LetterTile(u"ws-sync"_q, u"↻"_q, st::xoCardAvatar),
				.toggle = options.cfAutoRefresh,
			});
		}
	}
	result.push_back({
		.id = u"verbose"_q,
		.title = u"Verbose proxy logging"_q,
		.subtitle = u"record detailed route decisions in tg-ws-proxy log"_q,
		.preview = Cards::LetterTile(u"ws-log"_q, u"V"_q, st::xoCardAvatar),
		.toggle = options.verbose,
	});
	return result;
}

void ShowAdvancedSettingsBox(std::shared_ptr<Ui::Show> show) {
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"tg-ws-proxy settings"_q));
		box->setWidth(st::boxWideWidth);
		const auto content = box->verticalLayout();

		const auto cards = content->add(object_ptr<Cards::CardList>(content));
		cards->setCards(AdvancedCards());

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
		Ui::AddSubsectionTitle(
			content,
			rpl::single(u"Local port (0 = auto)"_q));
		const auto portField = content->add(
			object_ptr<Ui::InputField>(
				content,
				st::defaultInputField,
				rpl::single(u"0"_q),
				Current().port > 0 ? QString::number(Current().port) : QString()),
			st::boxRowPadding);

		Ui::AddSkip(content);
		Ui::AddDividerText(
			content,
			rpl::single(u"Powered by Flowseal/tg-ws-proxy (MIT). "
				"If photos or videos stall on a non-Premium account, "
				"try leaving only 4:149.154.167.220 in DC → IP (or clear it "
				"to prefer Cloudflare Proxy). Press Save to apply field edits."_q));

		const auto collect = [=](Options options) {
			options.dcIps = dcField->getLastText().trimmed();
			options.cfUserDomains = cfUserField->getLastText().trimmed();
			options.cfWorkerDomains = cfWorkerField->getLastText().trimmed();
			options.fakeTlsDomain = fakeTlsField->getLastText().trimmed();
			auto okPort = false;
			const auto parsedPort = portField->getLastText().trimmed().toInt(&okPort);
			if (okPort && parsedPort >= 1024 && parsedPort <= 65535) {
				options.port = parsedPort;
			} else if (portField->getLastText().trimmed().isEmpty()
				|| portField->getLastText().trimmed() == u"0"_q) {
				options.port = 0;
			}
			return options;
		};

		cards->toggles() | rpl::on_next([=](std::pair<QString, bool> toggle) {
			auto options = Current();
			if (toggle.first == u"auto"_q) {
				options.autoEnable = toggle.second;
			} else if (toggle.first == u"cf"_q) {
				options.cfProxy = toggle.second;
			} else if (toggle.first == u"h2"_q) {
				options.cfH2 = toggle.second;
			} else if (toggle.first == u"refresh"_q) {
				options.cfAutoRefresh = toggle.second;
			} else if (toggle.first == u"verbose"_q) {
				options.verbose = toggle.second;
			}
			crl::on_main(cards, [=] {
				Apply(collect(options));
				cards->setCards(AdvancedCards());
			});
		}, cards->lifetime());

		box->addLeftButton(rpl::single(u"Reset"_q), [=] {
			auto defaults = Options();
			defaults.enabled = Current().enabled;
			defaults.port = Current().port;
			defaults.secret = Current().secret;
			Apply(defaults);
			dcField->setText(defaults.dcIps);
			cfUserField->setText(QString());
			cfWorkerField->setText(QString());
			fakeTlsField->setText(QString());
			portField->setText(defaults.port > 0
				? QString::number(defaults.port)
				: QString());
			cards->setCards(AdvancedCards());
			box->showToast(u"Defaults restored."_q);
		});
		box->addButton(rpl::single(u"Save"_q), [=] {
			Apply(collect(Current()));
			box->showToast(u"Proxy settings saved."_q);
			box->closeBox();
		});
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
}

// Clean 1-click Hero Panel adapted to xogram's theme palette.
class HeroPanel final : public Ui::RpWidget {
public:
	HeroPanel(QWidget *parent, Fn<void()> onToggle)
	: Ui::RpWidget(parent)
	, _onToggle(std::move(onToggle)) {
		setMouseTracking(true);
		setCursor(style::cur_pointer);
		resize(width(), 248);
	}

	void refresh() {
		update();
	}

protected:
	void mouseMoveEvent(QMouseEvent *e) override {
		const auto over = buttonRect().contains(e->pos());
		if (_btnHover != over) {
			_btnHover = over;
			update();
		}
	}

	void leaveEventHook(QEvent *e) override {
		if (_btnHover) {
			_btnHover = false;
			update();
		}
		Ui::RpWidget::leaveEventHook(e);
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && _onToggle) {
			if (buttonRect().contains(e->pos()) || badgeRect().contains(e->pos())) {
				_onToggle();
			}
		}
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const auto &opts = Current();
		const auto stats = CurrentStats();
		const auto active = opts.enabled && stats.running;
		const auto starting = opts.enabled && !stats.running;

		const auto theme = Xogram::Appearance::ResolveUiSurfaceTheme(
			st::windowBgActive->c,
			st::windowBgOver->c,
			st::windowFg->c,
			st::windowSubTextFg->c);
		const auto accent = theme.accent;
		const auto fg = theme.text;
		const auto sub = theme.subText;
		const auto statusColor = active
			? QColor(46, 204, 113)
			: starting
			? QColor(243, 156, 18)
			: sub;

		// Outer card synced to unified xogram surface theme
		const auto card = rect().adjusted(16, 8, -16, -8);
		Xogram::Appearance::PaintThemedSurface(
			p,
			QRectF(card),
			theme,
			active,
			false,
			double(theme.radius));

		// Subtle radial glow behind power emblem
		const auto badge = badgeRect();
		const auto center = QPointF(badge.center());
		QRadialGradient glow(center, badge.width() * 1.15);
		auto glowCol = statusColor;
		glowCol.setAlpha(active ? 72 : (starting ? 55 : 22));
		glow.setColorAt(0.0, glowCol);
		glowCol.setAlpha(0);
		glow.setColorAt(1.0, glowCol);
		p.setPen(Qt::NoPen);
		p.setBrush(glow);
		p.drawEllipse(center, badge.width() * 1.15, badge.width() * 1.15);

		// Power emblem circle
		auto circleBg = statusColor;
		circleBg.setAlpha(active ? 38 : (starting ? 34 : 24));
		p.setBrush(circleBg);
		p.setPen(QPen(statusColor, 2));
		p.drawEllipse(badge);

		// Power symbol vector inside circle
		p.save();
		QPen powerPen(statusColor, 2.6, Qt::SolidLine, Qt::RoundCap);
		p.setPen(powerPen);
		p.setBrush(Qt::NoBrush);
		const auto arcR = badge.adjusted(14, 14, -14, -14);
		p.drawArc(arcR, 125 * 16, 290 * 16);
		p.drawLine(
			QPointF(center.x(), badge.top() + 11),
			QPointF(center.x(), center.y() + 1));
		p.restore();

		// Status title
		auto titleFont = font();
		titleFont.setPointSize(13);
		titleFont.setBold(true);
		p.setFont(titleFont);
		p.setPen(fg);
		const auto titleText = active
			? u"Bypass is Active"_q
			: starting
			? u"Starting Bypass…"_q
			: u"Bypass is Off"_q;
		p.drawText(
			QRect(card.left() + 16, badge.bottom() + 10, card.width() - 32, 24),
			Qt::AlignHCenter | Qt::AlignVCenter,
			titleText);

		// Live color-coded Ping Pill in the top-right corner when Bypass is active
		if (active) {
			const int ping = stats.pingMs;
			const QColor pillColor = (ping <= 0)
				? accent
				: (ping < 120)
				? QColor(0x2E, 0xCC, 0x71)
				: (ping < 280)
				? QColor(0xF5, 0xA6, 0x23)
				: QColor(0xEF, 0x44, 0x44);
			const QString pillText = (ping > 0)
				? (stats.route.isEmpty()
					? u"%1 ms"_q.arg(ping)
					: u"%1 ms · %2"_q.arg(ping).arg(stats.route))
				: u"Measuring…"_q;
			auto pillFont = font();
			pillFont.setPointSize(8);
			pillFont.setBold(true);
			p.setFont(pillFont);
			const int tw = p.fontMetrics().horizontalAdvance(pillText);
			const int pw = tw + 26;
			const int ph = 22;
			const QRect pillRect(card.right() - pw - 14, card.top() + 14, pw, ph);
			p.setPen(QPen(QColor(pillColor.red(), pillColor.green(), pillColor.blue(), 110), 1));
			p.setBrush(QColor(pillColor.red(), pillColor.green(), pillColor.blue(), 32));
			p.drawRoundedRect(pillRect, ph / 2, ph / 2);
			p.setPen(Qt::NoPen);
			p.setBrush(pillColor);
			p.drawEllipse(QRectF(pillRect.left() + 8, pillRect.center().y() - 3, 6, 6));
			p.setPen(pillColor.lighter(120));
			p.drawText(
				pillRect.adjusted(18, 0, -6, 0),
				Qt::AlignVCenter | Qt::AlignLeft,
				pillText);
		}

		// Subtitle / live telemetry
		auto subFont = font();
		subFont.setPointSize(9);
		p.setFont(subFont);
		p.setPen(active ? statusColor : sub);
		QString statusLine;
		if (active) {
			statusLine = u"127.0.0.1:%1  ·  Active %2  ·  ↑ %3  ↓ %4"_q
				.arg(stats.port)
				.arg(stats.active)
				.arg(Size(stats.sent), Size(stats.received));
		} else if (starting) {
			statusLine = stats.lastError.isEmpty()
				? u"Initializing local WebSocket & Cloudflare tunnel…"_q
				: stats.lastError;
		} else {
			statusLine = u"Built-in tg-ws-proxy · works without a VPN"_q;
		}
		p.drawText(
			QRect(card.left() + 16, badge.bottom() + 34, card.width() - 32, 20),
			Qt::AlignHCenter | Qt::AlignVCenter,
			p.fontMetrics().elidedText(statusLine, Qt::ElideRight, card.width() - 36));

		// Secondary route info when active
		if (active) {
			p.setPen(sub);
			auto tinyFont = font();
			tinyFont.setPointSize(8);
			p.setFont(tinyFont);
			const auto routes = u"WS %1 · Front %2 · CF %3 · H2 %4 · Direct %5%6"_q
				.arg(stats.viaWebSocket)
				.arg(stats.viaFronting)
				.arg(stats.viaCfProxy)
				.arg(stats.viaH2)
				.arg(stats.viaFallback)
				.arg(!opts.fakeTlsDomain.trimmed().isEmpty() ? u" · Fake TLS"_q : QString());
			p.drawText(
				QRect(card.left() + 16, badge.bottom() + 53, card.width() - 32, 16),
				Qt::AlignHCenter | Qt::AlignVCenter,
				p.fontMetrics().elidedText(routes, Qt::ElideRight, card.width() - 36));
		}

		// Primary 1-Click CTA Button
		const auto btn = buttonRect();
		QColor btnFill;
		QColor btnText;
		if (opts.enabled) {
			btnFill = QColor(fg.red(), fg.green(), fg.blue(), _btnHover ? 36 : 22);
			btnText = fg;
		} else {
			btnFill = _btnHover ? accent.lighter(112) : accent;
			btnText = st::windowFgActive->c;
		}
		p.setPen(opts.enabled
			? QPen(QColor(fg.red(), fg.green(), fg.blue(), 46), 1)
			: Qt::NoPen);
		p.setBrush(btnFill);
		p.drawRoundedRect(btn, 12, 12);

		auto btnFont = font();
		btnFont.setPointSize(11);
		btnFont.setBold(true);
		p.setFont(btnFont);
		p.setPen(btnText);
		p.drawText(
			btn,
			Qt::AlignCenter,
			opts.enabled ? u"Disable Bypass"_q : u"Enable Bypass"_q);
	}

private:
	[[nodiscard]] QRect badgeRect() const {
		return QRect((width() - 56) / 2, 24, 56, 56);
	}
	[[nodiscard]] QRect buttonRect() const {
		return QRect(36, height() - 62, std::max(120, width() - 72), 42);
	}

	Fn<void()> _onToggle;
	bool _btnHover = false;
};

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
		box->setTitle(rpl::single(u"Bypass (tg-ws-proxy)"_q));
		box->setWidth(st::boxWideWidth);

		// Top-right ⋯ menu with Settings, Logs, Restart, Copy Link.
		const auto menuBtn = box->addTopButton(st::boxTitleMenu);
		struct MenuHolder {
			base::unique_qptr<Ui::PopupMenu> menu;
		};
		const auto menuHolder = menuBtn->lifetime().make_state<MenuHolder>();
		menuBtn->setClickedCallback([=] {
			menuHolder->menu = base::make_unique_q<Ui::PopupMenu>(
				menuBtn,
				st::popupMenuWithIcons);
			const auto raw = menuHolder->menu.get();
			raw->setForcedOrigin(Ui::PanelAnimation::Origin::TopRight);
			raw->addAction(u"Settings…"_q, [=] {
				ShowAdvancedSettingsBox(show);
			}, &st::menuIconSettings);
			raw->addAction(u"View Logs…"_q, [=] {
				ShowLogsBox(show);
			}, &st::menuIconInfo);
			raw->addAction(u"Restart Proxy"_q, [=] {
				Restart();
				box->showToast(u"Proxy restarted."_q);
			}, &st::menuIconRestore);
			raw->addSeparator();
			raw->addAction(u"Copy tg://proxy Link"_q, [=] {
				QGuiApplication::clipboard()->setText(Link());
				box->showToast(u"Proxy link copied for other apps on this device."_q);
			}, &st::menuIconLink);
			raw->popup(menuBtn->mapToGlobal(QPoint(menuBtn->width(), menuBtn->height())));
		});

		const auto content = box->verticalLayout();
		if (stuck && !Current().enabled) {
			Ui::AddDividerText(
				content,
				rpl::single(u"Telegram is not responding. Tap Enable Bypass below "
					"to route traffic automatically without a VPN."_q));
		} else if (!Current().enabled) {
			Ui::AddDividerText(
				content,
				rpl::single(u"If Telegram is blocked or slow in your network, tap "
					"Enable Bypass below to connect via built-in tg-ws-proxy "
					"without a VPN."_q));
		}

		const auto hero = content->add(object_ptr<HeroPanel>(content, [=] {
			auto options = Current();
			options.enabled = !options.enabled;
			Apply(std::move(options));
		}));
		StatsChanges() | rpl::on_next([=] {
			hero->refresh();
		}, hero->lifetime());

		Ui::AddSkip(content);
		Ui::AddDividerText(
			content,
			rpl::single(u"Powered by embedded Flowseal/tg-ws-proxy: automatic "
				"WebSocket pools, SNI fronting, Cloudflare Proxy + HTTP/2 media. "
				"Open ⋯ in the top right for DC IPs, Cloudflare domains, Fake TLS, or logs."_q));

		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
}

} // namespace Xogram::WsBridge
