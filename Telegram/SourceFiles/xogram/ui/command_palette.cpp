// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/ui/command_palette.h"

#include "ayu/ayu_settings.h"
#include "base/event_filter.h"
#include "core/file_utilities.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/wrap/vertical_layout.h"
#include "window/themes/window_theme.h"
#include "window/window_session_controller.h"
#include "xogram/appearance/appearance_customizer.h"
#include "xogram/appearance/appearance_settings.h"
#include "xogram/media/converter.h"
#include "xogram/media/sticker_pack_box.h"
#include "xogram/media/video_editor.h"
#include "xogram/community/xogram_community.h"
#include "xogram/net/ws_bridge.h"
#include "xogram/net/ws_bridge_box.h"
#include "xogram/notes/notes_settings.h"
#include "xogram/plugins/xogram_plugins.h"
#include "xogram/plugins/xogram_plugins_internal.h"
#include "xogram/music/music_window.h"
#include "xogram/studio/studio_window.h"
#include "xogram/updater/xogram_updater.h"
#include "xogram/voicemod/voicemod_studio.h"
#include "xogram/tour.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"

#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>

#include <algorithm>
#include <vector>

namespace Xogram::UiTools {
namespace {

struct CommandItem {
	QString category;
	QString title;
	QString subtitle;
	QColor badgeColor;
	QString keywords;
	Fn<void()> run;
};

[[nodiscard]] int FuzzyScore(const QString &query, const CommandItem &item) {
	if (query.isEmpty()) {
		return 100;
	}
	const auto q = query.toLower();
	const auto title = item.title.toLower();
	const auto hay = (title + ' ' + item.category.toLower() + ' ' + item.subtitle.toLower() + ' ' + item.keywords.toLower());
	if (title.startsWith(q)) {
		return 1000 - title.size();
	}
	if (title.contains(q)) {
		return 700 - title.indexOf(q);
	}
	if (hay.contains(q)) {
		return 450;
	}
	// Multi-word AND match
	const auto words = q.split(' ', Qt::SkipEmptyParts);
	if (words.size() > 1) {
		bool all = true;
		for (const auto &w : words) {
			if (!hay.contains(w)) {
				all = false;
				break;
			}
		}
		if (all) {
			return 350;
		}
	}
	// Subsequence fuzzy match on title
	int qi = 0;
	for (int i = 0; i != title.size() && qi < q.size(); ++i) {
		if (title[i] == q[qi]) {
			++qi;
		}
	}
	if (qi == q.size()) {
		return 180;
	}
	return -1;
}

class PaletteListWidget final : public Ui::RpWidget {
public:
	PaletteListWidget(QWidget *parent, Fn<void(int)> onRun)
	: Ui::RpWidget(parent)
	, _onRun(std::move(onRun)) {
		setMouseTracking(true);
		setCursor(style::cur_pointer);
	}

	void setItems(std::vector<const CommandItem*> items) {
		_items = std::move(items);
		_selected = _items.empty() ? -1 : 0;
		_hover = -1;
		const auto h = std::max(56, int(std::min<size_t>(_items.size(), 9)) * kRowH + 8);
		if (height() != h) {
			resize(width(), h);
		}
		update();
	}

	void moveSelection(int delta) {
		if (_items.empty()) {
			return;
		}
		const auto maxShown = int(std::min<size_t>(_items.size(), 9));
		_selected = (_selected + delta + maxShown) % maxShown;
		update();
	}

	void activateSelected() {
		if (_selected >= 0 && _selected < int(_items.size()) && _onRun) {
			_onRun(_selected);
		}
	}

protected:
	void mouseMoveEvent(QMouseEvent *e) override {
		const auto idx = (e->pos().y() - 4) / kRowH;
		const auto maxShown = int(std::min<size_t>(_items.size(), 9));
		const auto next = (idx >= 0 && idx < maxShown) ? idx : -1;
		if (_hover != next) {
			_hover = next;
			if (_hover >= 0) {
				_selected = _hover;
			}
			update();
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) {
			return;
		}
		const auto idx = (e->pos().y() - 4) / kRowH;
		const auto maxShown = int(std::min<size_t>(_items.size(), 9));
		if (idx >= 0 && idx < maxShown && _onRun) {
			_onRun(idx);
		}
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const auto theme = Xogram::Appearance::ResolveUiSurfaceTheme(
			st::windowBgActive->c,
			st::windowBgOver->c,
			st::windowFg->c,
			st::windowSubTextFg->c);
		const auto fg = theme.text;
		const auto sub = theme.subText;

		if (_items.empty()) {
			p.setPen(sub);
			p.drawText(rect(), Qt::AlignCenter, u"No matching commands"_q);
			return;
		}

		const auto maxShown = int(std::min<size_t>(_items.size(), 9));
		for (int i = 0; i != maxShown; ++i) {
			const auto *it = _items[i];
			const auto r = QRect(12, 4 + i * kRowH, std::max(100, width() - 24), kRowH - 4);
			const auto active = (i == _selected);

			if (active) {
				Xogram::Appearance::PaintThemedSurface(
					p,
					QRectF(r),
					theme,
					true,
					true,
					std::min(double(theme.radius), 14.0));
			} else {
				p.setPen(Qt::NoPen);
				p.setBrush(Qt::NoBrush);
			}

			// Category pill on left
			const auto badgeR = QRect(r.left() + 8, r.top() + 10, 74, 24);
			const bool solidActive = active && theme.unified
				&& (theme.style == Xogram::Appearance::VoicePillStyle::SolidAccent);
			auto bBg = solidActive ? QColor(255, 255, 255, 48) : it->badgeColor;
			if (!solidActive) bBg.setAlpha(38);
			p.setPen(Qt::NoPen);
			p.setBrush(bBg);
			p.drawRoundedRect(badgeR, std::min(theme.radius / 2, 8), std::min(theme.radius / 2, 8));

			auto bf = font();
			bf.setPointSize(7);
			bf.setBold(true);
			p.setFont(bf);
			p.setPen(solidActive ? QColor(Qt::white) : it->badgeColor.lighter(125));
			p.drawText(badgeR, Qt::AlignCenter, it->category);

			// Title + subtitle
			const auto tx = badgeR.right() + 10;
			const auto tw = std::max(40, r.right() - 10 - tx);

			auto tf = font();
			tf.setPointSize(9);
			tf.setBold(active);
			p.setFont(tf);
			p.setPen(solidActive ? QColor(Qt::white) : fg);
			p.drawText(
				QRect(tx, r.top() + 5, tw, 18),
				Qt::AlignLeft | Qt::AlignVCenter,
				p.fontMetrics().elidedText(it->title, Qt::ElideRight, tw));

			auto sf = font();
			sf.setPointSize(8);
			p.setFont(sf);
			p.setPen(solidActive ? QColor(240, 245, 255, 215) : sub);
			p.drawText(
				QRect(tx, r.top() + 23, tw, 16),
				Qt::AlignLeft | Qt::AlignVCenter,
				p.fontMetrics().elidedText(it->subtitle, Qt::ElideRight, tw));
		}
	}

private:
	static constexpr int kRowH = 48;
	std::vector<const CommandItem*> _items;
	int _selected = -1;
	int _hover = -1;
	Fn<void(int)> _onRun;
};

QPointer<Ui::GenericBox> &ActivePaletteBox() {
	static auto ptr = QPointer<Ui::GenericBox>();
	return ptr;
}

} // namespace

void ShowCommandPalette(not_null<Window::SessionController*> controller) {
	if (ActivePaletteBox()) {
		ActivePaletteBox()->closeBox();
		return;
	}
	const auto weak = base::make_weak(controller.get());
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		ActivePaletteBox() = box.get();
		box->setTitle(rpl::single(u"Command Palette (Ctrl+Shift+P)"_q));
		box->setWidth(560);
		const auto content = box->verticalLayout();

		const auto colTool = QColor(0x3b, 0x97, 0xf2);
		const auto colToggle = QColor(0x28, 0xc7, 0x7e);
		const auto colProfile = QColor(0xa8, 0x55, 0xf7);
		const auto colNote = QColor(0xf5, 0x9e, 0x0b);
		const auto colPlugin = QColor(0xec, 0x48, 0x99);

		const auto commands = std::make_shared<std::vector<CommandItem>>();

		// 1. Core xogram tools
		commands->push_back({
			u"TOOL"_q, u"Appearance & Glass Customizer"_q,
			u"Wallpapers, filters, Liquid Glass bubbles, 26 theme colors & profiles"_q,
			colTool, u"theme colors glass wallpaper preset"_q,
			[=] { if (const auto c = weak.get()) Xogram::Appearance::ShowCustomizerBox(c); },
		});
		commands->push_back({
			u"VIDEO"_q, u"xogram Motion — Pro Video Editor"_q,
			u"Zero-dep libavcodec 60fps NLE, Sequence W×H/FPS, Razor, Stretch, Overdrive FX & Meme Voice"_q,
			colTool, u"video edit montage motion filmcraft resolve cut clip meme voice"_q,
			[=] { if (const auto c = weak.get()) Xogram::VideoEditor::OpenEditor(c->uiShow()); },
		});
		commands->push_back({
			u"STUDIO"_q, u"xogram Canvas — Pro Photo & Art Editor"_q,
			u"Layers, brushes, Crop, Layer Styles (fx), Histogram, Rulers, Cut BG & Overdrive FX"_q,
			colTool, u"photo draw studio canvas photocraft image edit"_q,
			[] { Xogram::Studio::OpenStudio({}); },
		});
		commands->push_back({
			u"MUSIC"_q, u"xogram Music — Player, 10-Band EQ & .xgpl Playlists"_q,
			u"Custom player, 10-band EQ, 24-band visualizer, TG Profile Music, .xgpl playlists & services"_q,
			colTool, u"music player eq equalizer playlist xgpl vk soundcloud spotify yandex profile"_q,
			[=] { if (const auto c = weak.get()) Xogram::Music::OpenPlayer(c->uiShow(), 0); },
		});
		commands->push_back({
			u"VOICE"_q, u"VoiceMod Studio — Voice FX & Presets"_q,
			u"14+ offline voice effects (Pitch, Robot, Demon, Radio, Reverb, 8D), preview & .xgvoice share"_q,
			colTool, u"voice mod voicemod pitch robot demon radio reverb megaphone preset"_q,
			[=] { if (const auto c = weak.get()) Xogram::VoiceMod::OpenStudio(c->uiShow(), 0); },
		});
		commands->push_back({
			u"MASKS"_q, u"Round Video FX & AR Masks Studio"_q,
			u"Real-time TikTok-style masks, face tracking, 12 filters, custom PNG & .xgmask packs"_q,
			colTool, u"round video mask tiktok filter neko cyber visor crown halo xgmask"_q,
			[=] { if (const auto c = weak.get()) Xogram::VoiceMod::OpenStudio(c->uiShow(), 1); },
		});
		commands->push_back({
			u"STICKER"_q, u"Sticker Pack Studio"_q,
			u"Remove background, white outline, shadow, 512px pack & @Stickers"_q,
			colTool, u"sticker pack webp webm cutout background"_q,
			[=] { if (const auto c = weak.get()) Xogram::MediaTools::ShowStickerPackBox(c); },
		});
		commands->push_back({
			u"UPDATE"_q, u"Updates & Backup — Check / Rollback"_q,
			u"Check GitHub Releases, auto-update with backup & 1-click rollback"_q,
			colTool, u"update upgrade rollback backup version github release"_q,
			[=] { if (const auto c = weak.get()) Xogram::Updater::ShowBox(c->uiShow()); },
		});
		commands->push_back({
			u"CONVERT"_q, u"Universal File Converter…"_q,
			u"Pick any image, video, audio, doc or archive to convert locally"_q,
			colTool, u"convert pdf mp4 webp zip docx mp3"_q,
			[=] {
				if (const auto c = weak.get()) {
					FileDialog::GetOpenPaths(
						nullptr,
						u"Choose file(s) to convert"_q,
						u"All Files (*)"_q,
						[=](FileDialog::OpenResult &&res) {
							if (!res.paths.isEmpty()) {
								if (const auto c2 = weak.get()) {
									Xogram::Convert::ShowUniversalConverterBox(c2->uiShow(), res.paths, nullptr);
								}
							}
						});
				}
			},
		});
		commands->push_back({
			u"PLUGINS"_q, u"Plugins & Bundled Library (131+)"_q,
			u"Manage installed plugins, browse built-in library, Python console"_q,
			colPlugin, u"plugin script python animation prank"_q,
			[=] { if (const auto c = weak.get()) Xogram::Plugins::ShowPluginsBox(c); },
		});
		commands->push_back({
			u"NET"_q, u"Bypass Blocking (tg-ws-proxy)"_q,
			Xogram::WsBridge::Current().enabled
				? u"ACTIVE (%1) · Open controls & logs"_q.arg(Xogram::WsBridge::CompactStatusText())
				: u"Currently OFF · Open 1-click bypass panel"_q,
			colTool, u"proxy bypass vpn websocket cloudflare ping"_q,
			[=] { if (const auto c = weak.get()) Xogram::WsBridge::ShowBox(c); },
		});
		commands->push_back({
			u"BADGE"_q, u"xogram Community & Badges"_q,
			u"Manage xogram badges, friend registry & mutual Fake NFT visibility"_q,
			colTool, u"community badge friend nft xogram"_q,
			[=] { if (const auto c = weak.get()) Xogram::Community::ShowCommunityBox(c->uiShow()); },
		});
		commands->push_back({
			u"NOTES"_q, u"Toggle Notes Panel"_q,
			u"Open or close integrated Markdown notes & Graph View"_q,
			colNote, u"notes markdown obsidian graph"_q,
			[] { Xogram::Notes::Toggle(); },
		});
		commands->push_back({
			u"APP"_q, u"Open Settings"_q,
			u"Telegram & xogram settings"_q,
			colTool, u"settings preferences config"_q,
			[=] { if (const auto c = weak.get()) c->showSettings(); },
		});

		// 2. Quick live toggles
		const auto streamOn = AyuSettings::getInstance().streamerMode();
		commands->push_back({
			u"TOGGLE"_q,
			streamOn ? u"Disable Streamer Mode"_q : u"Enable Streamer Mode (Privacy + Clean Profile)"_q,
			u"Masks chat previews/avatars & switches to clean visual profile"_q,
			colToggle, u"streamer privacy obs hide blur"_q,
			[=] {
				auto &s = AyuSettings::getInstance();
				const auto next = !s.streamerMode();
				s.setStreamerMode(next);
				if (const auto c = weak.get()) {
					c->showToast(next ? u"Streamer Mode ON (privacy active)"_q : u"Streamer Mode OFF"_q);
				}
			},
		});
		const auto wsOn = Xogram::WsBridge::Current().enabled;
		commands->push_back({
			u"TOGGLE"_q,
			wsOn ? u"Turn OFF tg-ws-proxy Bypass"_q : u"Turn ON tg-ws-proxy Bypass"_q,
			u"1-click toggle for built-in Flowseal/tg-ws-proxy"_q,
			colToggle, u"proxy bypass unblock"_q,
			[=] {
				auto opts = Xogram::WsBridge::Current();
				opts.enabled = !opts.enabled;
				Xogram::WsBridge::Apply(opts);
				if (const auto c = weak.get()) {
					c->showToast(opts.enabled ? u"tg-ws-proxy Bypass Enabled"_q : u"tg-ws-proxy Bypass Disabled"_q);
				}
			},
		});
		commands->push_back({
			u"TOGGLE"_q, u"Toggle Night Mode"_q,
			u"Switch between dark and light Telegram mode"_q,
			colToggle, u"dark light night theme"_q,
			[] { Window::Theme::ToggleNightMode(); },
		});

		// 3. Saved Visual Profiles (.xoprofile)
		for (const auto &prof : Xogram::Appearance::ListProfiles()) {
			const auto pid = prof.id;
			const auto pname = prof.name;
			commands->push_back({
				u"PROFILE"_q, u"Profile: "_q + pname,
				u"Apply saved profile (%1%2)"_q
					.arg(prof.presetName)
					.arg(prof.hasWallpaper ? u" + wallpaper"_q : QString()),
				colProfile, u"profile theme switch "_q + pname,
				[=] {
					QString err;
					if (Xogram::Appearance::ApplyProfile(pid, &err)) {
						if (const auto c = weak.get()) c->showToast(u"Switched to profile: "_q + pname);
					}
				},
			});
		}

		// 4. Built-in Appearance Presets
		for (const auto &preset : Xogram::Appearance::BuiltInPresets()) {
			const auto id = preset.id;
			const auto name = preset.name;
			commands->push_back({
				u"PRESET"_q, u"Theme Preset: "_q + name,
				preset.subtitle,
				colProfile, u"preset theme glass "_q + name,
				[=] {
					Xogram::Appearance::ApplyPreset(id);
					if (const auto c = weak.get()) c->showToast(u"Applied preset: "_q + name);
				},
			});
		}

		// 4b. Client-Side Typing & Send Visual FX presets
		{
			struct FxOpt { Xogram::Appearance::ComposeFxPreset preset; const char *name; };
			static constexpr FxOpt kFxOpts[] = {
				{ Xogram::Appearance::ComposeFxPreset::CyberNeon, "Cyber Neon" },
				{ Xogram::Appearance::ComposeFxPreset::Glitch, "Glitch" },
				{ Xogram::Appearance::ComposeFxPreset::AnimeSakura, "Anime Sakura" },
				{ Xogram::Appearance::ComposeFxPreset::Matrix, "Matrix Rain" },
				{ Xogram::Appearance::ComposeFxPreset::Ember, "Ember Fire" },
				{ Xogram::Appearance::ComposeFxPreset::LiquidGlass, "Liquid Glass" },
				{ Xogram::Appearance::ComposeFxPreset::Lightning, "Electric Lightning" },
				{ Xogram::Appearance::ComposeFxPreset::PixelArcade, "Pixel 8-Bit" },
				{ Xogram::Appearance::ComposeFxPreset::Galaxy, "Galaxy Stardust" },
				{ Xogram::Appearance::ComposeFxPreset::Snowfall, "Snowfall Crystal" },
				{ Xogram::Appearance::ComposeFxPreset::NeonHearts, "Neon Hearts" },
				{ Xogram::Appearance::ComposeFxPreset::Confetti, "Confetti Party" },
				{ Xogram::Appearance::ComposeFxPreset::InkSplash, "Ink Splash" },
				{ Xogram::Appearance::ComposeFxPreset::CustomImage, "Custom Image Sprite" },
				{ Xogram::Appearance::ComposeFxPreset::Off, "Off" },
			};
			for (const auto &opt : kFxOpts) {
				const auto pr = opt.preset;
				const auto label = QString::fromLatin1(opt.name);
				commands->push_back({
					u"FX"_q, u"Typing & Send FX: "_q + label,
					u"Client-side visual animations (zero text modification)"_q,
					colTool, u"fx anim animation typing send "_q + label,
					[=] {
						auto &fx = Xogram::Appearance::Current().composeFx;
						fx.enabled = (pr != Xogram::Appearance::ComposeFxPreset::Off);
						fx.preset = pr;
						Xogram::Appearance::NotifyChanged(false);
						if (const auto c = weak.get()) {
							c->showToast(u"Typing & Send FX: "_q + label);
						}
					},
				});
			}
		}

		// 5. Installed plugins quick toggle
		for (const auto &pl : Xogram::Plugins::details::ListPlugins()) {
			const auto pid = pl.id;
			const auto pname = pl.name;
			const auto wasEnabled = pl.enabled;
			commands->push_back({
				u"PLUGIN"_q,
				u"%1: %2"_q.arg(wasEnabled ? u"Disable"_q : u"Enable"_q, pname),
				pl.description,
				colPlugin, u"plugin "_q + pid + ' ' + pname,
				[=] {
					(void)Xogram::Plugins::details::SetEnabled(pid, !wasEnabled);
					if (const auto c = weak.get()) {
						c->showToast(u"%1 %2"_q.arg(pname, !wasEnabled ? u"enabled"_q : u"disabled"_q));
					}
				},
			});
		}

		const auto field = content->add(
			object_ptr<Ui::InputField>(
				content,
				st::defaultInputField,
				rpl::single(u"Type a command, preset, profile, or plugin… (↑↓ Enter)"_q),
				QString()),
			st::boxRowPadding);

		const auto filtered = std::make_shared<std::vector<const CommandItem*>>();
		const auto weakBox = base::make_weak(box.get());
		const auto runAt = [=](int idx) {
			if (idx >= 0 && idx < int(filtered->size())) {
				auto fn = (*filtered)[idx]->run;
				if (const auto b = weakBox.get()) {
					b->closeBox();
				}
				if (fn) {
					fn();
				}
			}
		};

		const auto list = content->add(object_ptr<PaletteListWidget>(content, runAt));

		const auto refilter = [=] {
			const auto q = field->getLastText().trimmed();
			auto scored = std::vector<std::pair<int, const CommandItem*>>();
			scored.reserve(commands->size());
			for (const auto &cmd : *commands) {
				const auto s = FuzzyScore(q, cmd);
				if (s >= 0) {
					scored.push_back({ s, &cmd });
				}
			}
			if (!q.isEmpty()) {
				std::stable_sort(scored.begin(), scored.end(), [](const auto &a, const auto &b) {
					return a.first > b.first;
				});
			}
			filtered->clear();
			for (const auto &[score, ptr] : scored) {
				filtered->push_back(ptr);
			}
			list->setItems(*filtered);
		};

		refilter();
		field->changes() | rpl::on_next(refilter, field->lifetime());
		field->submits() | rpl::on_next([=] {
			list->activateSelected();
		}, field->lifetime());

		// Handle Up / Down / Escape while focus is in the search field
		base::install_event_filter(field, [=](not_null<QEvent*> e) {
			if (e->type() == QEvent::KeyPress) {
				const auto ke = static_cast<QKeyEvent*>(e.get());
				if (ke->key() == Qt::Key_Down) {
					list->moveSelection(1);
					return base::EventFilterResult::Cancel;
				} else if (ke->key() == Qt::Key_Up) {
					list->moveSelection(-1);
					return base::EventFilterResult::Cancel;
				} else if (ke->key() == Qt::Key_Escape) {
					box->closeBox();
					return base::EventFilterResult::Cancel;
				}
			}
			return base::EventFilterResult::Continue;
		});

		box->setFocusCallback([=] { field->setFocusFast(); });
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
}

} // namespace Xogram::UiTools
