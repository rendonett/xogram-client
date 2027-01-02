// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/ui/settings/settings_main.h"

#include "settings/sections/settings_main.h"
#include "lang_auto.h"
#include "ayu/ayu_settings.h"
#include "ayu/ui/ayu_logo.h"
#include "ayu/ui/settings/settings_appearance.h"
#include "ayu/ui/settings/settings_ayu.h"
#include "ayu/ui/settings/settings_chats.h"
#include "ayu/ui/settings/settings_filters.h"
#include "ayu/ui/settings/settings_general.h"
#include "ayu/ui/settings/settings_other.h"
#include "core/version.h"
#include "settings/settings_builder.h"
#include "settings/settings_common.h"
#include "styles/style_ayu_settings.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "ui/painter.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "window/window_session_controller_link_info.h"
#include "xogram/appearance/appearance_settings.h"
#include "xogram/music/music_window.h"
#include "xogram/plugins/xogram_plugins.h"
#include "xogram/community/xogram_community.h"
#include "xogram/net/ws_bridge.h"
#include "xogram/net/ws_bridge_box.h"
#include "xogram/updater/xogram_updater.h"
#include "xogram/voicemod/voicemod_studio.h"

#include <QDesktopServices>

namespace Settings {

using namespace Builder;

namespace {

void BuildLogo(SectionBuilder &builder) {
	builder.add([](const WidgetContext &ctx) -> SectionBuilder::WidgetToAdd {
		auto logo = object_ptr<Ui::RpWidget>(ctx.container);
		const auto logoRaw = logo.data();
		logoRaw->resize(
			QSize(st::settingsCloudPasswordIconSize,
				st::settingsCloudPasswordIconSize));
		logoRaw->setNaturalWidth(st::settingsCloudPasswordIconSize);
		logoRaw->paintRequest(
		) | rpl::on_next([=] {
			auto p = QPainter(logoRaw);
			const auto image = AyuAssets::currentAppLogoPad();
			if (!image.isNull()) {
				const auto size = st::settingsCloudPasswordIconSize;
				const auto scaled = image.scaled(
					size * style::DevicePixelRatio(),
					size * style::DevicePixelRatio(),
					Qt::KeepAspectRatio,
					Qt::SmoothTransformation);
				p.drawImage(QRect(0, 0, size, size), scaled);
			}
		}, logoRaw->lifetime());
		return { .widget = std::move(logo), .align = style::al_top };
	});
}

void BuildVersionInfo(SectionBuilder &builder) {
	builder.add([](const WidgetContext &ctx) -> SectionBuilder::WidgetToAdd {
		return {
			.widget = object_ptr<Ui::FlatLabel>(
				ctx.container,
				rpl::single(
					QString("xogram v")
					+ Xogram::Updater::CurrentVersion()),
				st::boxTitle),
			.align = style::al_top,
		};
	});

	builder.addSkip();

	builder.add([](const WidgetContext &ctx) -> SectionBuilder::WidgetToAdd {
		return {
			.widget = object_ptr<Ui::FlatLabel>(
				ctx.container,
				rpl::single(u"Based on AyuGram Desktop & Telegram Desktop"_q),
				st::centeredBoxLabel),
			.align = style::al_top,
		};
	});
}

void BuildCategories(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSkip();
	builder.addSkip();
	builder.addSkip();
	builder.addDivider();
	builder.addSkip();

	builder.addSubsectionTitle(tr::ayu_CategoriesHeader());

	builder.addSectionButton({
		.title = rpl::single(QString("xogram")),
		.targetSection = AyuGhost::Id(),
		.icon = { &st::menuIconGroupReactions },
	});
	builder.addSectionButton({
		.title = tr::ayu_CategoryFilters(),
		.targetSection = AyuFilters::Id(),
		.icon = { &st::menuIconTagFilter },
	});
	builder.addSectionButton({
		.title = tr::ayu_CategoryGeneral(),
		.targetSection = AyuGeneral::Id(),
		.icon = { &st::menuIconShowAll },
	});
	builder.addSectionButton({
		.title = tr::ayu_CategoryAppearance(),
		.targetSection = AyuAppearance::Id(),
		.icon = { &st::menuIconPalette },
	});
	builder.addSectionButton({
		.title = tr::ayu_CategoryChats(),
		.targetSection = AyuChats::Id(),
		.icon = { &st::menuIconChatBubble },
	});
	builder.addSectionButton({
		.title = tr::ayu_CategoryOther(),
		.targetSection = AyuOther::Id(),
		.icon = { &st::menuIconFave },
	});
	const auto controller = builder.controller();
	builder.addButton({
		.id = u"xogram/plugins"_q,
		.title = rpl::single(u"Plugins"_q),
		.icon = { &st::menuIconCustomize },
		.onClick = [=] { Xogram::Plugins::ShowPluginsBox(controller); },
	});
	builder.addButton({
		.id = u"xogram/voicemod"_q,
		.title = rpl::single(u"VoiceMod & Round Masks"_q),
		.icon = { &st::menuIconSoundSelect },
		.onClick = [=] { Xogram::VoiceMod::ShowBox(controller->uiShow(), 0); },
	});
	builder.addButton({
		.id = u"xogram/music"_q,
		.title = rpl::single(u"xogram Music & Player"_q),
		.icon = { &st::menuIconSoundOn },
		.onClick = [=] { Xogram::Music::OpenPlayer(controller->uiShow(), 0); },
	});
	builder.addButton({
		.id = u"xogram/bypass"_q,
		.title = rpl::single(u"Bypass Blocking (tg-ws-proxy)"_q),
		.icon = { &st::menuIconNetwork },
		.label = rpl::single(rpl::empty)
			| rpl::then(Xogram::WsBridge::StatsChanges())
			| rpl::map([] { return Xogram::WsBridge::CompactStatusText(); }),
		.onClick = [=] { Xogram::WsBridge::ShowBox(controller); },
	});
	builder.addButton({
		.id = u"xogram/community"_q,
		.title = rpl::single(u"xogram Community & Badges"_q),
		.icon = { &st::menuIconPremium },
		.label = rpl::single(rpl::empty)
			| rpl::then(Xogram::Community::Changes())
			| rpl::map([] {
				const int cnt = Xogram::Community::KnownPeersCount();
				return cnt > 0
					? u"%1 friends"_q.arg(cnt)
					: (Xogram::Community::CurrentOptions().showSelfBadge ? u"Active"_q : u"Off"_q);
			}),
		.onClick = [=] { Xogram::Community::ShowCommunityBox(controller->uiShow()); },
	});
	builder.addButton({
		.id = u"xogram/updater"_q,
		.title = rpl::single(u"Updates & Backup"_q),
		.icon = { &st::menuIconInfo },
		.label = rpl::single(rpl::empty)
			| rpl::then(Xogram::Updater::Changes())
			| rpl::map([] {
				const auto snap = Xogram::Updater::Current();
				if (snap.state == Xogram::Updater::State::Available
					&& !snap.release.version.isEmpty()) {
					return u"v%1 available"_q.arg(snap.release.version);
				}
				if (snap.backup.exists) {
					return u"v%1 · backup"_q.arg(snap.currentVersion);
				}
				return u"v%1"_q.arg(snap.currentVersion);
			}),
		.onClick = [=] { Xogram::Updater::ShowBox(controller->uiShow()); },
	});
	if (const auto cpBtn = builder.addButton({
		.id = u"xogram/command_palette"_q,
		.title = rpl::single(u"Command Palette (Ctrl+Shift+P)"_q),
		.icon = { &st::menuIconSearch },
		.toggled = rpl::single(Xogram::Appearance::Current().voiceUi.commandPaletteEnabled),
	})) {
		cpBtn->toggledChanges(
		) | rpl::on_next([](bool enabled) {
			Xogram::Appearance::Current().voiceUi.commandPaletteEnabled = enabled;
			Xogram::Appearance::SaveDelayed();
		}, cpBtn->lifetime());
	}
}

void BuildLinks(SectionBuilder &builder) {
	builder.addSkip();
	builder.addDivider();
	builder.addSkip();

	builder.addSubsectionTitle(tr::ayu_LinksHeader());

	const auto controller = builder.controller();
	builder.addButton({
		.id = u"xogram/channel"_q,
		.title = tr::ayu_LinksChannel(),
		.icon = { &st::menuIconChannel },
		.label = rpl::single(QString("@xogramo")),
		.onClick = [=] {
			controller->showPeerByLink(Window::PeerByLinkInfo{
				.usernameOrId = QString("xogramo"),
			});
		},
	});

	builder.addSkip();
}

const auto kMeta = BuildHelper({
	.id = AyuMain::Id(),
	.parentId = MainId(),
	.title = &tr::ayu_AyuPreferences,
	.icon = &st::menuIconPremium,
}, [](SectionBuilder &builder) {
	BuildLogo(builder);
	builder.addSkip();
	BuildVersionInfo(builder);
	BuildCategories(builder);
	BuildLinks(builder);
});

} // namespace

rpl::producer<QString> AyuMain::title() {
	return rpl::single(QString(""));
}

AyuMain::AyuMain(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

void AyuMain::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kMeta.build);
	Ui::ResizeFitChild(this, content);
}

Type AyuMainId() {
	return AyuMain::Id();
}

} // namespace Settings
