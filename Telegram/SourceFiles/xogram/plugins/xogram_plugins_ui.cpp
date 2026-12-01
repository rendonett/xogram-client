// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/plugins/xogram_plugins.h"

#include "xogram/plugins/xogram_plugins_internal.h"
#include "xogram/ui/xogram_cards.h"

#include "base/unixtime.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/basic_click_handlers.h"
#include "ui/layers/generic_box.h"
#include "ui/text/text_utilities.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#include <QtCore/QFileInfo>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>

namespace Xogram::Plugins {
namespace {

using namespace details;

[[nodiscard]] const style::icon *MenuIcon(const QString &androidName) {
	static const auto map = base::flat_map<QString, const style::icon*>{
		{ u"msg_info"_q, &st::menuIconInfo },
		{ u"msg_copy"_q, &st::menuIconCopy },
		{ u"msg_delete"_q, &st::menuIconDelete },
		{ u"msg_edit"_q, &st::menuIconEdit },
		{ u"msg_settings"_q, &st::menuIconSettings },
		{ u"msg_forward"_q, &st::menuIconForward },
		{ u"msg_share"_q, &st::menuIconShare },
		{ u"msg_link"_q, &st::menuIconLink },
		{ u"msg_download"_q, &st::menuIconDownload },
		{ u"msg_translate"_q, &st::menuIconTranslate },
		{ u"msg_stats"_q, &st::menuIconStats },
	};
	const auto i = map.find(androidName);
	return (i != end(map)) ? i->second : &st::menuIconCustomize;
}

void TextInputBox(
		not_null<Ui::GenericBox*> box,
		const QString &title,
		const QString &value,
		bool multiline,
		Fn<void(QString)> done) {
	box->setTitle(rpl::single(title));
	const auto field = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		multiline ? Ui::InputField::Mode::MultiLine : Ui::InputField::Mode::SingleLine,
		rpl::single(title),
		value));
	box->setFocusCallback([=] { field->setFocusFast(); });
	const auto save = [=] {
		done(field->getLastText());
		box->closeBox();
	};
	if (!multiline) {
		field->submits() | rpl::on_next([=](auto&&) {
			save();
		}, field->lifetime());
	}
	box->addButton(rpl::single(u"Save"_q), save);
	box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
}

void PluginSettingsBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		QString id,
		QString title,
		std::vector<int> path) {
	box->setTitle(rpl::single(title));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();
	const auto items = DescribeSettings(id, path);
	if (items.isEmpty()) {
		Ui::AddDividerText(content, rpl::single(u"This plugin has no settings."_q));
	}
	for (auto i = 0; i != items.size(); ++i) {
		const auto item = items[i].toMap();
		const auto type = item[u"type"_q].toString();
		const auto text = item[u"text"_q].toString();
		const auto key = item[u"key"_q].toString();
		auto itemPath = path;
		itemPath.push_back(i);
		if (type == u"header"_q) {
			Ui::AddSubsectionTitle(content, rpl::single(text));
		} else if (type == u"divider"_q) {
			if (text.isEmpty()) {
				Ui::AddSkip(content);
				Ui::AddDivider(content);
				Ui::AddSkip(content);
			} else {
				Ui::AddDividerText(content, rpl::single(text));
			}
		} else if (type == u"switch"_q) {
			const auto button = Settings::AddButtonWithIcon(
				content,
				rpl::single(text),
				st::settingsButtonNoIcon);
			button->toggleOn(rpl::single(item[u"value"_q].toBool()));
			button->toggledChanges() | rpl::on_next([=](bool value) {
				SetSetting(id, key, value);
			}, button->lifetime());
		} else if (type == u"selector"_q) {
			auto options = std::vector<QString>();
			for (const auto &option : item[u"items"_q].toList()) {
				options.push_back(option.toString());
			}
			const auto current = std::make_shared<rpl::variable<int>>(
				item[u"value"_q].toInt());
			const auto label = current->value() | rpl::map([=](int index) {
				return (index >= 0 && index < int(options.size()))
					? options[index]
					: QString();
			});
			Settings::AddButtonWithLabel(
				content,
				rpl::single(text),
				std::move(label),
				st::settingsButtonNoIcon
			)->addClickHandler([=] {
				controller->show(Box(SingleChoiceBox, SingleChoiceBoxArgs{
					.title = rpl::single(text),
					.options = options,
					.initialSelection = current->current(),
					.callback = [=](int index) {
						*current = index;
						SetSetting(id, key, index);
					},
				}));
			});
		} else if (type == u"input"_q || type == u"edit_text"_q) {
			const auto multiline = item[u"multiline"_q].toBool();
			const auto caption = text.isEmpty()
				? item[u"hint"_q].toString()
				: text;
			const auto value = std::make_shared<rpl::variable<QString>>(
				item[u"value"_q].toString());
			Settings::AddButtonWithLabel(
				content,
				rpl::single(caption),
				value->value(),
				st::settingsButtonNoIcon
			)->addClickHandler([=] {
				controller->show(Box(
					TextInputBox,
					caption,
					value->current(),
					multiline,
					[=](QString updated) {
						*value = updated;
						SetSetting(id, key, updated);
					}));
			});
		} else if (type == u"text"_q) {
			const auto &st = item[u"red"_q].toBool()
				? st::settingsAttentionButton
				: st::settingsButtonNoIcon;
			const auto button = Settings::AddButtonWithIcon(
				content,
				rpl::single(text),
				st);
			if (item[u"has_sub"_q].toBool()) {
				button->addClickHandler([=] {
					controller->show(Box(
						PluginSettingsBox,
						controller,
						id,
						text,
						itemPath));
				});
			} else if (item[u"clickable"_q].toBool()) {
				button->addClickHandler([=] { ClickSetting(id, itemPath); });
			}
		} else {
			Ui::AddDividerText(
				content,
				rpl::single(u"%1 (only available on Android)"_q.arg(text)));
		}
		const auto subtext = item[u"subtext"_q].toString();
		if (!subtext.isEmpty() && type != u"text"_q) {
			Ui::AddDividerText(content, rpl::single(subtext));
		}
	}
	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
}

void PluginLogBox(
		not_null<Ui::GenericBox*> box,
		QString id,
		QString name) {
	box->setTitle(rpl::single(u"%1 — log"_q.arg(name)));
	box->setWidth(st::boxWideWidth);
	auto lines = PluginLog(id);
	if (lines.isEmpty()) {
		lines.push_back(u"Nothing logged yet."_q);
	}
	const auto label = box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		rpl::single(lines.join('\n')),
		st::boxLabel));
	label->setSelectable(true);
	box->addButton(rpl::single(u"Copy"_q), [=] {
		QGuiApplication::clipboard()->setText(lines.join('\n'));
		ShowToast(u"Log copied"_q);
	});
	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
}

void PluginDetailsBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		PluginEntry plugin,
		Fn<void()> changed) {
	box->setTitle(rpl::single(plugin.name));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();

	{
		using namespace Xogram::Cards;
		auto subtitle = QStringList{ u"v"_q + plugin.version };
		if (!plugin.author.isEmpty()) {
			subtitle.push_back(plugin.author);
		}
		auto badges = std::vector<Badge>();
		if (!plugin.error.isEmpty()) {
			badges.push_back({ u"error"_q, BadgeKind::Danger });
		} else if (!plugin.enabled) {
			badges.push_back({ u"off"_q, BadgeKind::Muted });
		}
		const auto header = content->add(object_ptr<CardList>(content));
		header->setCards({ Card{
			.id = plugin.id,
			.title = plugin.name,
			.subtitle = subtitle.join(u" · "_q),
			.description = plugin.description,
			.badges = std::move(badges),
			.descriptionLines = 12,
		} });
	}
	if (!plugin.error.isEmpty()) {
		Ui::AddDividerText(
			content,
			rpl::single(u"Failed to load: %1"_q.arg(plugin.error)));
	}
	if (!plugin.warning.isEmpty()) {
		Ui::AddDividerText(content, rpl::single(plugin.warning));
	}
	if (plugin.androidOnly) {
		Ui::AddDividerText(
			content,
			rpl::single(u"Some features of this plugin rely on Android APIs "
				"and won't work in xogram until it is ported."_q));
	}
	Ui::AddSkip(content);

	const auto toggle = Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Enabled"_q),
		st::settingsButtonNoIcon);
	toggle->toggleOn(rpl::single(plugin.enabled));
	toggle->toggledChanges() | rpl::on_next([=](bool enabled) {
		const auto ok = SetEnabled(plugin.id, enabled);
		if (enabled && !ok) {
			ShowToast(u"Plugin failed to load, see the log"_q);
		}
		changed();
	}, toggle->lifetime());

	const auto guard = Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Ask before risky actions"_q),
		st::settingsButtonNoIcon);
	guard->toggleOn(rpl::single(plugin.guarded));
	guard->toggledChanges() | rpl::on_next([=](bool guarded) {
		SetGuarded(plugin.id, guarded);
		changed();
	}, guard->lifetime());
	Ui::AddDividerText(
		content,
		rpl::single(u"When on, deleting chats or messages, leaving, "
			"blocking, ending sessions and messages to many chats at once "
			"wait for your answer. Off for plugins made for that."_q));

	if (plugin.hasSettings) {
		Settings::AddButtonWithIcon(
			content,
			rpl::single(u"Settings"_q),
			st::settingsButton,
			{ &st::menuIconSettings }
		)->addClickHandler([=] {
			controller->show(Box(
				PluginSettingsBox,
				controller,
				plugin.id,
				plugin.name,
				std::vector<int>()));
		});
	}
	Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Reload"_q),
		st::settingsButton,
		{ &st::menuIconRestore }
	)->addClickHandler([=] {
		ShowToast(ReloadPlugin(plugin.id)
			? u"Plugin reloaded"_q
			: u"Reload failed, see the plugin log"_q);
		changed();
	});
	Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Show log"_q),
		st::settingsButton,
		{ &st::menuIconInfo }
	)->addClickHandler([=] {
		controller->show(Box(PluginLogBox, plugin.id, plugin.name));
	});
	Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Delete plugin"_q),
		st::settingsAttentionButton
	)->addClickHandler([=] {
		const auto weakBox = base::make_weak(box.get());
		controller->show(Ui::MakeConfirmBox({
			.text = u"Delete %1?"_q.arg(plugin.name),
			.confirmed = [=](Fn<void()> close) {
				UninstallPlugin(plugin.id);
				changed();
				close();
				if (const auto strong = weakBox.get()) {
					strong->closeBox();
				}
			},
			.confirmText = u"Delete"_q,
		}));
	});
	Ui::AddSkip(content);
	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
}

void ConsoleBox(not_null<Ui::GenericBox*> box) {
	box->setTitle(rpl::single(u"Python console"_q));
	box->setWidth(st::boxWideWidth);
	const auto input = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		Ui::InputField::Mode::MultiLine,
		rpl::single(u"TL['TL_help_getConfig']()  — Ctrl+Enter to run"_q),
		QString()));
	const auto output = box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		rpl::single(u"Names: TLRPC, TL, schema, manager, plugin(id), native, "
			"send_request, send_text, get_messages_controller…"_q),
		st::boxDividerLabel));
	output->setSelectable(true);
	box->setFocusCallback([=] { input->setFocusFast(); });
	const auto run = [=] {
		const auto code = input->getLastText().trimmed();
		if (code.isEmpty()) {
			return;
		}
		const auto result = RunConsole(code);
		output->setText(result.isEmpty() ? u"(no output)"_q : result);
	};
	input->submits() | rpl::on_next([=](auto&&) { run(); }, input->lifetime());
	box->addButton(rpl::single(u"Run"_q), run);
	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
}

void CatalogEntryBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		QVariantMap item) {
	box->setTitle(rpl::single(item[u"name"_q].toString()));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();

	{
		using namespace Xogram::Cards;
		auto subtitle = QStringList{ u"v"_q + item[u"version"_q].toString() };
		if (!item[u"author"_q].toString().isEmpty()) {
			subtitle.push_back(item[u"author"_q].toString());
		}
		const auto action = item[u"action"_q].toString();
		auto badges = std::vector<Badge>();
		if (action == u"update"_q) {
			badges.push_back({ u"update"_q, BadgeKind::Accent });
		} else if (action == u"installed"_q) {
			badges.push_back({ u"installed"_q, BadgeKind::Success });
		}
		const auto header = content->add(object_ptr<CardList>(content));
		header->setCards({ Card{
			.id = item[u"id"_q].toString(),
			.title = item[u"name"_q].toString(),
			.subtitle = subtitle.join(u" · "_q),
			.description = item[u"description"_q].toString(),
			.badges = std::move(badges),
			.descriptionLines = 12,
		} });
	}
	auto about = QStringList();
	const auto installed = item[u"installed_version"_q].toString();
	if (!installed.isEmpty()) {
		about.push_back(u"Installed: %1"_q.arg(installed));
	}
	about.push_back(u"From: %1"_q.arg(item[u"source"_q].toString()));
	if (item.contains(u"signed"_q)) {
		about.push_back(item[u"signed"_q].toBool()
			? u"✓ Signed with the catalog key"_q
			: u"Not signed with the catalog key"_q);
	}
	Ui::AddDividerText(content, rpl::single(about.join(u"\n"_q)));
	Ui::AddSkip(content);

	const auto link = item[u"link"_q].toString();
	if (!link.isEmpty()) {
		Settings::AddButtonWithIcon(
			content,
			rpl::single(u"Open in chat"_q),
			st::settingsButton,
			{ &st::menuIconLink }
		)->addClickHandler([=] {
			UrlClickHandler::Open(link);
		});
	}
	Ui::AddSkip(content);

	const auto id = item[u"id"_q].toString();
	const auto action = item[u"action"_q].toString();
	if (action != u"installed"_q) {
		box->addButton(
			rpl::single(action == u"update"_q ? u"Update"_q : u"Install"_q),
			[=] {
				const auto path = CatalogPath(id);
				if (path.isEmpty()) {
					ShowToast(u"The plugin file is not available, refresh the catalog"_q);
					return;
				}
				box->closeBox();
				ConfirmInstall(controller, path);
			});
	}
	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
}

[[nodiscard]] QString ReviewLabel(const QVariantMap &item) {
	const auto review = item[u"review"_q].toString();
	const auto status = (review == u"rejected"_q)
		? u"rejected"_q
		: (review == u"approved"_q)
		? u"approved"_q
		: (review == u"unsigned"_q)
		? u"not signed"_q
		: u"waiting"_q;
	const auto uploader = item[u"uploader"_q].toString();
	return (item[u"mine"_q].toBool() || uploader.isEmpty())
		? status
		: u"%1 · %2"_q.arg(status, uploader);
}

// A submission: what it is, who sent it, its code; Approve / Reject for admins.
void ReviewBox(
		not_null<Ui::GenericBox*> box,
		QVariantMap item,
		bool admin) {
	const auto brush = (item[u"kind"_q].toString() == u"brush"_q);
	box->setTitle(rpl::single(item[u"name"_q].toString()));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();

	auto about = QStringList();
	const auto description = item[u"description"_q].toString();
	if (!description.isEmpty() && !brush) {
		about.push_back(description);
		about.push_back(QString());
	}
	about.push_back(u"%1 %2, file %3"_q.arg(
		brush ? u"Brush"_q : u"Plugin"_q,
		item[u"version"_q].toString(),
		item[u"file_name"_q].toString()));
	const auto author = item[u"author"_q].toString();
	if (!author.isEmpty()) {
		about.push_back(u"Author: %1"_q.arg(author));
	}
	about.push_back(item[u"mine"_q].toBool()
		? u"Uploaded by you"_q
		: u"Uploaded by %1"_q.arg(item[u"uploader"_q].toString()));
	const auto review = item[u"review"_q].toString();
	about.push_back(QString());
	about.push_back((review == u"rejected"_q)
		? u"An admin turned this upload down."_q
		: (review == u"unsigned"_q)
		? u"Posted by an admin but not signed with the catalog key, so it is "
			"not listed. Approve it with the key to sign it."_q
		: (review == u"approved"_q)
		? u"Approved: it is in the catalog after the next refresh."_q
		: admin
		? u"Not in the catalog yet. Read the code, then approve or reject: "
			"a reply with ✅ or ❌ goes to the file in the chat."_q
		: u"Waiting for an admin to review it."_q);
	Ui::AddDividerText(content, rpl::single(about.join(u"\n"_q)));
	Ui::AddSkip(content);

	// The code is what gets approved, so show it.
	auto file = QFile(item[u"path"_q].toString());
	if (file.open(QIODevice::ReadOnly)) {
		constexpr auto kLimit = 48 * 1024;
		auto code = QString::fromUtf8(file.read(kLimit));
		if (file.size() > kLimit) {
			code += u"\n…"_q;
		}
		const auto label = content->add(
			object_ptr<Ui::FlatLabel>(content, st::boxLabel),
			st::boxRowPadding);
		label->setMarkedText(Ui::Text::Wrapped(
			TextWithEntities{ code.trimmed() },
			EntityType::Pre,
			brush ? u"json"_q : u"python"_q));
		label->setSelectable(true);
		Ui::AddSkip(content);
	}

	const auto link = item[u"link"_q].toString();
	if (!link.isEmpty()) {
		Settings::AddButtonWithIcon(
			content,
			rpl::single(u"Open in chat"_q),
			st::settingsButton,
			{ &st::menuIconLink }
		)->addClickHandler([=] {
			UrlClickHandler::Open(link);
		});
	}
	const auto messageId = item[u"message_id"_q].toLongLong();
	if (admin && (review == u"pending"_q || review == u"unsigned"_q)) {
		const auto verdict = [=](bool approve) {
			const auto error = CatalogModerate(messageId, approve);
			ShowToast(!error.isEmpty()
				? error
				: approve
				? u"Approved"_q
				: u"Rejected"_q);
			if (error.isEmpty()) {
				box->closeBox();
			}
		};
		box->addButton(rpl::single(u"Approve"_q), [=] { verdict(true); });
		box->addButton(rpl::single(u"Reject"_q), [=] { verdict(false); });
	}
	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
}

void SigningKeyBox(not_null<Ui::GenericBox*> box) {
	box->setTitle(rpl::single(u"Catalog signing key"_q));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();
	const auto state = CatalogKey(u"state"_q);
	const auto reopen = [=] {
		box->uiShow()->showBox(Box(SigningKeyBox));
		box->closeBox();
	};
	Ui::AddDividerText(
		content,
		rpl::single(u"Chat admin rights only say who may post in the plugins "
			"chat: a stolen admin account could post anything. With a "
			"signing key, files are listed only if this key signed them. "
			"Approving an upload or publishing your own signs it.\n\n"
			"The key stays on this computer. Whoever has the key file can "
			"sign plugins for every xogram user: keep a backup offline and "
			"never send it to anyone. The public key is safe to share and to "
			"publish with the source code."_q));
	Ui::AddSkip(content);
	if (!state[u"has_key"_q].toBool()) {
		Settings::AddButtonWithIcon(
			content,
			rpl::single(u"Create a signing key"_q),
			st::settingsButton,
			{ &st::menuIconLock }
		)->addClickHandler([=] {
			const auto result = CatalogKey(u"create"_q);
			if (!result[u"ok"_q].toBool()) {
				ShowToast(result[u"error"_q].toString());
				return;
			}
			ShowToast(u"Key created. Back it up now."_q);
			reopen();
		});
		Settings::AddButtonWithIcon(
			content,
			rpl::single(u"Import a key from a backup…"_q),
			st::settingsButton,
			{ &st::menuIconDownload }
		)->addClickHandler([=] {
			FileDialog::GetOpenPath(
				box.get(),
				u"Signing key backup"_q,
				u"All files (*)"_q,
				crl::guard(box, [=](FileDialog::OpenResult &&result) {
					if (result.paths.isEmpty()) {
						return;
					}
					const auto imported = CatalogKey(
						u"import"_q,
						result.paths.front());
					if (!imported[u"ok"_q].toBool()) {
						ShowToast(imported[u"error"_q].toString());
						return;
					}
					reopen();
				}));
		});
	} else {
		const auto publicKey = state[u"public"_q].toString();
		Ui::AddSubsectionTitle(content, rpl::single(u"Public key"_q));
		const auto label = content->add(
			object_ptr<Ui::FlatLabel>(content, st::boxLabel),
			st::boxRowPadding);
		label->setMarkedText(Ui::Text::Code(publicKey));
		label->setSelectable(true);
		Ui::AddSkip(content);
		Ui::AddDividerText(
			content,
			rpl::single(state[u"built_in"_q].toBool()
				? u"This key is built into xogram: every client lists only "
					"files signed with it."_q
				: u"This key is not built into xogram yet, so other clients "
					"don't check it: send the public key to the developer "
					"(it goes into TRUSTED_KEYS in xogram_runtime/catalog.py). "
					"Until then the catalog trusts chat admins."_q));
		Ui::AddSkip(content);
		Settings::AddButtonWithIcon(
			content,
			rpl::single(u"Copy the public key"_q),
			st::settingsButton,
			{ &st::menuIconCopy }
		)->addClickHandler([=] {
			QGuiApplication::clipboard()->setText(publicKey);
			ShowToast(u"Public key copied"_q);
		});
		Settings::AddButtonWithIcon(
			content,
			rpl::single(u"Back up the key…"_q),
			st::settingsButton,
			{ &st::menuIconDownload }
		)->addClickHandler([=] {
			FileDialog::GetWritePath(
				box.get(),
				u"Back up the signing key"_q,
				u"All files (*)"_q,
				u"xogram-catalog.key"_q,
				crl::guard(box, [=](QString &&path) {
					if (path.isEmpty()) {
						return;
					}
					const auto result = CatalogKey(u"export"_q, path);
					ShowToast(result[u"ok"_q].toBool()
						? u"Saved. Keep it somewhere safe and offline."_q
						: result[u"error"_q].toString());
				}));
		});
	}
	Ui::AddSkip(content);
	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
}

} // namespace

void SubmitToCatalog(std::shared_ptr<Ui::Show> show, const QString &path) {
	const auto state = CatalogState();
	const auto targets = state[u"targets"_q].toList();
	if (targets.isEmpty()) {
		ShowToast((state[u"status"_q].toString() == u"loading"_q)
			? u"The catalog is loading, try again in a moment"_q
			: u"Open the plugin catalog first: you need to be in the xogram "
				"plugins chat"_q);
		if (state[u"status"_q].toString() != u"loading"_q) {
			CatalogRefresh();
		}
		return;
	}
	const auto admin = state[u"admin"_q].toBool();
	const auto name = QFileInfo(path).fileName();
	const auto title = targets.front().toMap()[u"title"_q].toString();
	if (!show) {
		return;
	}
	show->showBox(Ui::MakeConfirmBox({
		.text = admin
			? u"Publish %1 to the %2 catalog? As an admin you publish it right "
				"away: everyone will see it."_q.arg(name, title)
			: u"Send %1 to the %2 catalog? It is uploaded to the plugins chat "
				"and appears in the catalog once an admin approves it."_q.arg(
					name,
					title),
		.confirmed = [=](Fn<void()> close) {
			const auto result = CatalogSubmit(path);
			if (result[u"ok"_q].toBool()) {
				ShowToast(admin
					? u"Published: the catalog updates in a few seconds"_q
					: u"Sent for review"_q);
			} else {
				ShowToast(result[u"error"_q].toString());
			}
			close();
		},
		.confirmText = admin ? u"Publish"_q : u"Send"_q,
	}));
}

namespace {

void CatalogBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	box->setTitle(rpl::single(u"Plugin catalog"_q));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();

	using namespace Xogram::Cards;
	const auto search = content->add(object_ptr<SearchField>(
		content,
		u"Search the catalog"_q));
	const auto chips = content->add(object_ptr<Chips>(
		content,
		std::vector<QString>{
			u"All"_q,
			u"Not installed"_q,
			u"Updates"_q,
			u"Installed"_q,
		},
		0));
	const auto notes = content->add(object_ptr<Ui::VerticalLayout>(content));
	const auto list = content->add(object_ptr<CardList>(content));
	const auto reviewTitle = content->add(object_ptr<Ui::VerticalLayout>(content));
	const auto reviewList = content->add(object_ptr<CardList>(content));
	const auto items = std::make_shared<QVariantList>();
	const auto review = std::make_shared<QVariantList>();
	const auto find = [](const QVariantList &list, const QString &id) {
		for (const auto &value : list) {
			if (value.toMap()[u"id"_q].toString() == id) {
				return value.toMap();
			}
		}
		return QVariantMap();
	};
	const auto rebuild = [=] {
		const auto state = CatalogState();
		const auto status = state[u"status"_q].toString();
		const auto admin = state[u"admin"_q].toBool();
		*items = state[u"items"_q].toList();
		*review = state[u"review"_q].toList();

		notes->clear();
		auto texts = QStringList();
		if (status == u"loading"_q) {
			texts.push_back(u"Loading the catalog…"_q);
		}
		for (const auto &error : state[u"errors"_q].toList()) {
			texts.push_back(error.toString());
		}
		if (!texts.isEmpty()) {
			Ui::AddDividerText(notes, rpl::single(texts.join(u"\n"_q)));
		}
		notes->resizeToWidth(content->width());

		const auto query = search->text().trimmed();
		const auto filter = chips->chosen();
		auto cards = std::vector<Card>();
		for (const auto &value : *items) {
			const auto item = value.toMap();
			if (item[u"kind"_q].toString() == u"brush"_q) {
				continue; // listed in the photo editor's studio
			}
			const auto action = item[u"action"_q].toString();
			const auto installed = (action == u"installed"_q);
			const auto update = (action == u"update"_q);
			if ((filter == 1 && (installed || update))
				|| (filter == 2 && !update)
				|| (filter == 3 && !installed && !update)) {
				continue;
			}
			const auto name = item[u"name"_q].toString();
			const auto description = item[u"description"_q].toString();
			const auto author = item[u"author"_q].toString();
			if (!query.isEmpty()
				&& !name.contains(query, Qt::CaseInsensitive)
				&& !description.contains(query, Qt::CaseInsensitive)
				&& !author.contains(query, Qt::CaseInsensitive)) {
				continue;
			}
			auto badges = std::vector<Badge>();
			if (update) {
				badges.push_back({ u"update"_q, BadgeKind::Accent });
			} else if (installed) {
				badges.push_back({ u"installed"_q, BadgeKind::Success });
			}
			if (item[u"signed"_q].toBool()) {
				badges.push_back({ u"✓ signed"_q, BadgeKind::Muted });
			}
			auto subtitle = QStringList{ u"v"_q + item[u"version"_q].toString() };
			if (!author.isEmpty()) {
				subtitle.push_back(author);
			}
			const auto source = item[u"source"_q].toString();
			if (!source.isEmpty()) {
				subtitle.push_back(source);
			}
			cards.push_back({
				.id = item[u"id"_q].toString(),
				.title = name,
				.subtitle = subtitle.join(u" · "_q),
				.description = description,
				.badges = std::move(badges),
				.action = installed
					? QString()
					: update
					? u"Update"_q
					: u"Install"_q,
			});
		}
		list->setEmptyText((status == u"loading"_q)
			? QString()
			: (items->isEmpty()
				? u"No plugins in the catalog yet."_q
				: u"Nothing here."_q));
		list->setCards(std::move(cards));

		reviewTitle->clear();
		auto reviewCards = std::vector<Card>();
		for (const auto &value : *review) {
			const auto item = value.toMap();
			const auto brush = (item[u"kind"_q].toString() == u"brush"_q);
			reviewCards.push_back({
				.id = item[u"id"_q].toString(),
				.title = (brush ? u"🖌 "_q : QString()) + item[u"name"_q].toString(),
				.subtitle = ReviewLabel(item),
				.description = brush ? QString() : item[u"description"_q].toString(),
			});
		}
		if (!reviewCards.empty()) {
			Ui::AddSkip(reviewTitle);
			Ui::AddSubsectionTitle(
				reviewTitle,
				rpl::single(admin
					? u"Waiting for review"_q
					: u"Your submissions"_q));
		}
		reviewTitle->resizeToWidth(content->width());
		reviewList->setCards(std::move(reviewCards));
	};
	search->changes() | rpl::on_next([=] { rebuild(); }, list->lifetime());
	chips->chosenChanges() | rpl::on_next([=] { rebuild(); }, list->lifetime());
	list->clicks() | rpl::on_next([=](QString id) {
		const auto item = find(*items, id);
		if (!item.isEmpty()) {
			controller->show(Box(CatalogEntryBox, controller, item));
		}
	}, list->lifetime());
	list->actions() | rpl::on_next([=](QString id) {
		const auto path = CatalogPath(id);
		if (path.isEmpty()) {
			ShowToast(u"The plugin file is not available, refresh the catalog"_q);
			return;
		}
		ConfirmInstall(controller, path);
	}, list->lifetime());
	reviewList->clicks() | rpl::on_next([=](QString id) {
		const auto item = find(*review, id);
		if (!item.isEmpty()) {
			controller->show(Box(
				ReviewBox,
				item,
				CatalogState()[u"admin"_q].toBool()));
		}
	}, reviewList->lifetime());
	CatalogChanges() | rpl::on_next(rebuild, list->lifetime());
	rebuild();

	Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Update installed plugins automatically"_q),
		st::settingsButtonNoIcon
	)->toggleOn(rpl::single(CatalogAutoUpdate()))->toggledChanges(
	) | rpl::on_next([](bool enabled) {
		SetCatalogAutoUpdate(enabled);
	}, content->lifetime());

	const auto state = CatalogState();
	const auto age = base::unixtime::now() - state[u"updated"_q].toLongLong();
	if (state[u"status"_q].toString() != u"loading"_q && age > 600) {
		CatalogRefresh();
	}

	Ui::AddSkip(content);
	Ui::AddDivider(content);
	Ui::AddSkip(content);
	const auto submitLabel = rpl::single(rpl::empty) | rpl::then(
		CatalogChanges()
	) | rpl::map([] {
		return CatalogState()[u"admin"_q].toBool()
			? u"Publish a plugin or brush"_q
			: u"Suggest a plugin or brush"_q;
	});
	Settings::AddButtonWithIcon(
		content,
		std::move(submitLabel),
		st::settingsButton,
		{ &st::menuIconShare }
	)->addClickHandler([=] {
		FileDialog::GetOpenPath(
			box.get(),
			u"Choose a plugin or a brush"_q,
			u"Plugins and brushes (*.plugin *.py *.xobrush);;All files (*)"_q,
			crl::guard(box, [=](FileDialog::OpenResult &&result) {
				if (!result.paths.isEmpty()) {
					SubmitToCatalog(box->uiShow(), result.paths.front());
				}
			}));
	});
	const auto keyState = CatalogKey(u"state"_q);
	if (state[u"admin"_q].toBool()
		|| keyState[u"has_key"_q].toBool()
		|| keyState[u"enforced"_q].toBool()) {
		Settings::AddButtonWithIcon(
			content,
			rpl::single(u"Signing key"_q),
			st::settingsButton,
			{ &st::menuIconLock }
		)->addClickHandler([=] {
			controller->show(Box(SigningKeyBox));
		});
	}
	Ui::AddSkip(content);
	Ui::AddDividerText(
		content,
		rpl::single(u"Plugins come from the xogram plugins chat and other "
			"catalog sources. They run with full access to your account: "
			"install only what you trust. Members' uploads are listed after "
			"an admin reviews them"_q
			+ (keyState[u"enforced"_q].toBool()
				? u"; only files signed with the catalog key are listed."_q
				: u"."_q)));
	box->addButton(rpl::single(u"Refresh"_q), [] { CatalogRefresh(); });
	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
}

void PluginsBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	box->setTitle(rpl::single(u"Plugins"_q));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();

	if (!Running()) {
		Ui::AddDividerText(
			content,
			rpl::single(u"The plugin runtime is not running. "
				"Check the log for details."_q));
	}

	const auto search = content->add(object_ptr<Xogram::Cards::SearchField>(
		content,
		u"Search plugins"_q));
	const auto list = content->add(object_ptr<Xogram::Cards::CardList>(content));
	list->setEmptyText(u"No plugins yet. Open a .plugin file from any chat, "
		"install one from a file or pick one in the catalog."_q);
	const auto rebuild = std::make_shared<Fn<void()>>();
	*rebuild = [=] {
		const auto query = search->text().trimmed();
		auto cards = std::vector<Xogram::Cards::Card>();
		for (const auto &plugin : ListPlugins()) {
			if (!query.isEmpty()
				&& !plugin.name.contains(query, Qt::CaseInsensitive)
				&& !plugin.description.contains(query, Qt::CaseInsensitive)
				&& !plugin.author.contains(query, Qt::CaseInsensitive)) {
				continue;
			}
			using namespace Xogram::Cards;
			auto badges = std::vector<Badge>();
			if (!plugin.error.isEmpty()) {
				badges.push_back({ u"error"_q, BadgeKind::Danger });
			} else if (plugin.androidOnly) {
				badges.push_back({ u"partly works"_q, BadgeKind::Muted });
			}
			if (plugin.guarded) {
				badges.push_back({ u"watched"_q, BadgeKind::Accent });
			}
			auto subtitle = QStringList();
			if (!plugin.version.isEmpty()) {
				subtitle.push_back(u"v"_q + plugin.version);
			}
			if (!plugin.author.isEmpty()) {
				subtitle.push_back(plugin.author);
			}
			cards.push_back({
				.id = plugin.id,
				.title = plugin.name,
				.subtitle = subtitle.join(u" · "_q),
				.description = plugin.description,
				.badges = std::move(badges),
				.toggle = plugin.enabled,
				.dimmed = !plugin.enabled,
			});
		}
		list->setCards(std::move(cards));
	};
	(*rebuild)();
	search->changes() | rpl::on_next([=] {
		(*rebuild)();
	}, list->lifetime());
	list->toggles() | rpl::on_next([=](std::pair<QString, bool> toggle) {
		const auto ok = SetEnabled(toggle.first, toggle.second);
		if (toggle.second && !ok) {
			ShowToast(u"Plugin failed to load, see the log"_q);
		}
		crl::on_main(list, [=] { (*rebuild)(); });
	}, list->lifetime());
	list->clicks() | rpl::on_next([=](QString id) {
		for (const auto &plugin : ListPlugins()) {
			if (plugin.id == id) {
				controller->show(Box(
					PluginDetailsBox,
					controller,
					plugin,
					[=] { (*rebuild)(); }));
				break;
			}
		}
	}, list->lifetime());

	Ui::AddSkip(content);
	Ui::AddDivider(content);
	Ui::AddSkip(content);
	Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Plugin catalog"_q),
		st::settingsButton,
		{ &st::menuIconDownload }
	)->addClickHandler([=] {
		controller->show(Box(CatalogBox, controller));
	});
	CatalogChanges() | rpl::on_next([=] {
		(*rebuild)();
	}, list->lifetime());
	Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Install from file"_q),
		st::settingsButton,
		{ &st::menuIconAddToFolder }
	)->addClickHandler([=] {
		FileDialog::GetOpenPath(
			box.get(),
			u"Choose a plugin"_q,
			u"Plugins (*.plugin *.py *.elyx *.eaf *.zip);;All files (*)"_q,
			crl::guard(box, [=](FileDialog::OpenResult &&result) {
				if (!result.paths.isEmpty()) {
					InstallFromFile(controller, result.paths.front());
					(*rebuild)();
				}
			}));
	});
	const auto devMode = Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Reload plugins when files change"_q),
		st::settingsButtonNoIcon);
	devMode->toggleOn(rpl::single(DevMode()));
	devMode->toggledChanges() | rpl::on_next([](bool enabled) {
		SetDevMode(enabled);
	}, devMode->lifetime());
	Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Python console"_q),
		st::settingsButton,
		{ &st::menuIconCustomize }
	)->addClickHandler([=] {
		controller->show(Box(ConsoleBox));
	});
	Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Open plugins folder"_q),
		st::settingsButton,
		{ &st::menuIconFile }
	)->addClickHandler([] {
		const auto dir = PluginsDir();
		QDir().mkpath(dir);
		QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
	});
	Ui::AddSkip(content);
	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
}

void AlertBox(
		not_null<Ui::GenericBox*> box,
		QVariantMap spec,
		AlertCallback callback) {
	const auto handled = std::make_shared<bool>(false);
	const auto fire = [=](QString kind, int index) {
		*handled = true;
		callback(kind, index);
	};
	const auto title = spec[u"title"_q].toString();
	if (!title.isEmpty()) {
		box->setTitle(rpl::single(title));
	}
	const auto content = box->verticalLayout();
	const auto message = spec[u"message"_q].toString();
	if (!message.isEmpty()) {
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(message),
			st::boxLabel));
	}
	const auto items = spec[u"items"_q].toList();
	for (auto i = 0; i != items.size(); ++i) {
		Settings::AddButtonWithIcon(
			content,
			rpl::single(items[i].toString()),
			st::settingsButtonNoIcon
		)->addClickHandler([=] {
			fire(u"item"_q, i);
			box->closeBox();
		});
	}
	for (const auto &value : spec[u"buttons"_q].toList()) {
		const auto button = value.toMap();
		const auto which = button[u"which"_q].toInt();
		const auto text = button[u"text"_q].toString();
		const auto clicked = [=] {
			fire(u"button"_q, which);
			box->closeBox();
		};
		if (which == -3) {
			box->addLeftButton(rpl::single(text), clicked);
		} else {
			box->addButton(rpl::single(text), clicked);
		}
	}
	if (spec[u"buttons"_q].toList().isEmpty() && items.isEmpty()) {
		box->addButton(rpl::single(u"OK"_q), [=] { box->closeBox(); });
	}
	box->setCloseByOutsideClick(spec[u"cancelable"_q].toBool());
	box->boxClosing() | rpl::on_next([=] {
		if (!*handled) {
			fire(u"dismiss"_q, 0);
		}
	}, box->lifetime());
}

} // namespace

namespace details {

Window::SessionController *ActiveController() {
	if (const auto window = Core::App().activeWindow()) {
		if (const auto controller = window->sessionController()) {
			return controller;
		}
	}
	if (const auto window = Core::App().activePrimaryWindow()) {
		return window->sessionController();
	}
	return nullptr;
}

void ShowToast(const QString &text) {
	const auto window = Core::App().activeWindow()
		? Core::App().activeWindow()
		: Core::App().activePrimaryWindow();
	if (window) {
		window->showToast(TextWithEntities{ text });
	}
}

void ShowAlert(const QVariantMap &spec, AlertCallback callback) {
	if (const auto controller = ActiveController()) {
		controller->show(Box(AlertBox, spec, std::move(callback)));
	} else if (callback) {
		callback(u"dismiss"_q, 0);
	}
}

void ShowPluginSettings(const QString &id) {
	const auto controller = ActiveController();
	if (!controller) {
		return;
	}
	auto title = id;
	for (const auto &plugin : ListPlugins()) {
		if (plugin.id == id) {
			title = plugin.name;
		}
	}
	controller->show(Box(
		PluginSettingsBox,
		controller,
		id,
		title,
		std::vector<int>()));
}

} // namespace details

void ShowPluginsBox(not_null<Window::SessionController*> controller) {
	controller->show(Box(PluginsBox, controller));
}

void InstallFromFile(
		not_null<Window::SessionController*> controller,
		const QString &path) {
	const auto result = InstallPlugin(path);
	const auto plugin = result[u"plugin"_q].toMap();
	if (result[u"ok"_q].toBool()) {
		NotifyCatalogChanged();
		ShowToast(u"Plugin \"%1\" installed"_q.arg(plugin[u"name"_q].toString()));
	} else {
		ShowToast(u"Plugin install failed: %1"_q.arg(result[u"error"_q].toString()));
	}
}

bool IsPluginFile(const QString &name) {
	const auto lower = name.toLower();
	return lower.endsWith(u".plugin"_q)
		|| lower.endsWith(u".elyx"_q)
		|| lower.endsWith(u".eaf"_q)
		|| lower.endsWith(u".elyx.zip"_q)
		|| lower.endsWith(u".eaf.zip"_q);
}

void ConfirmInstall(
		not_null<Window::SessionController*> controller,
		const QString &path) {
	const auto info = InspectPlugin(path);
	if (info.isEmpty() || info.contains(u"error"_q)) {
		ShowToast(u"Not a valid plugin: %1"_q.arg(info[u"error"_q].toString()));
		return;
	}
	auto lines = QStringList{
		u"%1 %2"_q.arg(info[u"name"_q].toString(), info[u"version"_q].toString()),
	};
	if (!info[u"author"_q].toString().isEmpty()) {
		lines.push_back(u"by %1"_q.arg(info[u"author"_q].toString()));
	}
	if (!info[u"description"_q].toString().isEmpty()) {
		lines.push_back(QString());
		lines.push_back(info[u"description"_q].toString());
	}
	const auto installed = info[u"installed_version"_q].toString();
	if (!installed.isEmpty()) {
		lines.push_back(QString());
		lines.push_back(u"Installed version: %1"_q.arg(installed));
	}
	if (info[u"android_only"_q].toBool()) {
		lines.push_back(QString());
		lines.push_back(u"Some features rely on Android APIs and won't work in xogram."_q);
	}
	lines.push_back(QString());
	lines.push_back(u"Plugins run with full access to your account. "
		"Install only plugins you trust."_q);
	controller->show(Ui::MakeConfirmBox({
		.text = lines.join('\n'),
		.confirmed = [=](Fn<void()> close) {
			InstallFromFile(controller, path);
			close();
		},
		.confirmText = installed.isEmpty() ? u"Install"_q : u"Update"_q,
		.title = u"Install plugin"_q,
	}));
}

void FillMessageMenu(
		not_null<Ui::PopupMenu*> menu,
		not_null<HistoryItem*> item) {
	const auto session = &item->history()->session();
	const auto itemId = item->fullId();
	auto first = true;
	for (const auto &entry : MenuItems()) {
		if (entry.type != u"MESSAGE_CONTEXT_MENU"_q) {
			continue;
		}
		if (first) {
			menu->addSeparator();
			first = false;
		}
		const auto id = entry.id;
		menu->addAction(entry.text, [=] {
			if (const auto item = session->data().message(itemId)) {
				MenuClick(id, MessageContext(item));
			}
		}, MenuIcon(entry.icon));
	}
}

void FillNotesMenu(
		Fn<void(QString text, const style::icon *icon, Fn<void()> click)> add) {
	for (const auto &entry : MenuItems()) {
		if (entry.type != u"NOTES_MENU"_q) {
			continue;
		}
		const auto id = entry.id;
		add(entry.text, MenuIcon(entry.icon), [=] {
			MenuClick(id, NotesContext());
		});
	}
}

void FillStudioFilters(
		Fn<void(QString text, Fn<void(QVariantMap context)> run)> add) {
	for (const auto &entry : MenuItems()) {
		if (entry.type != u"STUDIO_FILTER"_q) {
			continue;
		}
		const auto id = entry.id;
		add(entry.text, [=](QVariantMap context) {
			MenuClick(id, context);
		});
	}
}

void FillMainMenu(
		not_null<Main::Session*> session,
		Fn<void(QString text, const style::icon *icon, Fn<void()> click)> add) {
	for (const auto &entry : MenuItems()) {
		if (entry.type != u"DRAWER_MENU"_q && entry.type != u"MAIN_MENU"_q) {
			continue;
		}
		const auto id = entry.id;
		add(entry.text, MenuIcon(entry.icon), [=] {
			MenuClick(id, MainMenuContext(session));
		});
	}
}

void FillPeerMenu(
		not_null<PeerData*> peer,
		bool profile,
		const Ui::Menu::MenuCallback &addAction) {
	const auto type = profile
		? u"PROFILE_ACTION_MENU"_q
		: u"CHAT_ACTION_MENU"_q;
	const auto session = &peer->session();
	const auto peerId = peer->id;
	for (const auto &entry : MenuItems()) {
		if (entry.type != type) {
			continue;
		}
		const auto id = entry.id;
		addAction(entry.text, [=] {
			if (const auto peer = session->data().peerLoaded(peerId)) {
				MenuClick(id, PeerContext(peer));
			}
		}, MenuIcon(entry.icon));
	}
}

} // namespace Xogram::Plugins
