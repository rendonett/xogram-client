// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/plugins/xogram_plugins_workshop.h"

#include "xogram/plugins/xogram_plugins_internal.h"
#include "settings.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QRegularExpression>

namespace Xogram::Plugins::Workshop {
namespace {

using namespace details;

constexpr auto kSourceLimit = 60 * 1024;
constexpr auto kLogLines = 60;

[[nodiscard]] QString DraftsDir() {
	const auto result = cWorkingDir() + u"xogram/plugin-drafts"_q;
	QDir().mkpath(result);
	return result;
}

[[nodiscard]] QString ReadAll(const QString &path) {
	auto file = QFile(path);
	return file.open(QIODevice::ReadOnly)
		? QString::fromUtf8(file.readAll())
		: QString();
}

[[nodiscard]] bool SafeId(const QString &id) {
	static const auto re = QRegularExpression(u"^[A-Za-z0-9_.-]{1,64}$"_q);
	return re.match(id).hasMatch();
}

[[nodiscard]] QString InstalledPath(const QString &id) {
	const auto dir = QDir(PluginsDir());
	for (const auto &name : { id + u".plugin"_q, id + u".py"_q }) {
		if (QFile::exists(dir.filePath(name))) {
			return dir.filePath(name);
		}
	}
	const auto marker = QRegularExpression(
		u"^__id__\\s*=\\s*[\"']"_q
			+ QRegularExpression::escape(id)
			+ u"[\"']"_q,
		QRegularExpression::MultilineOption);
	for (const auto &entry : dir.entryInfoList(
			{ u"*.plugin"_q, u"*.py"_q },
			QDir::Files)) {
		if (marker.match(ReadAll(entry.absoluteFilePath())).hasMatch()) {
			return entry.absoluteFilePath();
		}
	}
	return QString();
}

} // namespace

QString Reference() {
	return uR"(You write plugins for xogram, a Telegram Desktop client. A plugin is
one Python 3 file (.plugin) compatible with exteraGram plugins. Rules:
- Start with metadata as plain string assignments, read without running
  the file: __id__ (lowercase letters, digits, _), __name__, __description__,
  __author__, __version__ ("1.0"), optional __requirements__ = ["pkg"].
- One class deriving from BasePlugin: from base_plugin import BasePlugin,
  HookResult, HookStrategy, MenuItemData, MenuItemType.
- on_plugin_load(self) registers hooks and menu items; on_plugin_unload(self)
  cleans up. self.log("text") writes to the plugin log; self.get_setting(key,
  default) / self.set_setting(key, value) keep settings.
- Settings screen: create_settings(self) returns a list of items from
  ui.settings: Header(text=...), Divider(text=...), Switch(key, text, default,
  subtext), Selector(key, text, default=index, items=[...]), Input(key, text,
  default, subtext), Text(text=..., on_click=fn).
- Outgoing messages: self.add_on_send_message_hook(); then
  on_send_message_hook(self, account, params) with params.message (str),
  params.peer, params.replyToMsg; change params.message and return
  HookResult(strategy=HookStrategy.MODIFY, params=params), return
  HookResult(strategy=HookStrategy.CANCEL) to block, HookResult() to leave.
- Incoming messages (xogram): self.add_incoming_message_hook(); then
  on_incoming_message_hook(self, account, message) with message.message
  (text), message.id, message.peer_id, message.from_id; return
  HookResult(strategy=HookStrategy.MODIFY, message=message) to change it.
- Any API request: self.add_hook("TL_messages_sendMessage") and
  pre_request_hook(self, request_name, account, request) /
  post_request_hook(self, request_name, account, response, error); updates:
  self.add_hook("TL_updateNewMessage") and
  on_update_hook(self, update_name, account, update). TL objects come from
  org.telegram.tgnet.TLRPC with Java-like names (TLRPC.TL_message...).
- Menu items: self.add_menu_item(MenuItemData(menu_type=MenuItemType.X,
  text="...", on_click=fn, icon=None)). X is MESSAGE_CONTEXT_MENU (context
  has "message": a MessageObject with .messageText, .getId(),
  .getDialogId(), and "dialog_id"), CHAT_ACTION_MENU / PROFILE_ACTION_MENU
  (context has "dialog_id"), DRAWER_MENU, NOTES_MENU (xogram notes: context
  has path, title, text, selection, folder), STUDIO_FILTER (xogram Studio:
  import xogram_studio; data = xogram_studio.pixels(ctx) gives RGBA bytes,
  xogram_studio.size(ctx), xogram_studio.save(ctx, data)).
- Sending: from client_utils import send_message, send_text, send_request,
  run_on_queue. send_text(peer_id, "text"); send_message({"peer": peer_id,
  "message": "text"}); send_request(TLRPC.TL_xxx(...), callback(response,
  error)). Long work goes to run_on_queue(fn), never blocks the UI thread.
- Notes (xogram): import xogram_notes; xogram_notes.current(),
  insert(text), replace_selection(text), set_text(text), list_notes(),
  read_note(path), write_note(path, text).
- Toasts: from ui.bulletin import BulletinHelper;
  BulletinHelper.show_info("text"), show_error, show_success.
- Android APIs (android.*, hook_method, Views) do not work on desktop.
Keep plugins small and readable, handle errors with try/except and
self.log, never block for long in hooks.)"_q;
}

QString List() {
	auto lines = QStringList();
	auto installed = QStringList();
	for (const auto &plugin : ListPlugins()) {
		installed.push_back(plugin.id);
		lines.push_back(u"%1 · %2 v%3 · %4%5"_q.arg(
			plugin.id,
			plugin.name,
			plugin.version,
			plugin.enabled ? u"on"_q : u"off"_q,
			plugin.error.isEmpty()
				? QString()
				: (u" · error: "_q + plugin.error)));
	}
	for (const auto &entry : QDir(DraftsDir()).entryInfoList(
			{ u"*.plugin"_q },
			QDir::Files)) {
		const auto id = entry.completeBaseName();
		if (!installed.contains(id)) {
			lines.push_back(u"%1 · draft, not installed"_q.arg(id));
		}
	}
	return lines.isEmpty() ? u"No plugins yet."_q : lines.join('\n');
}

QString Source(const QString &id) {
	if (!SafeId(id)) {
		return u"Error: bad plugin id."_q;
	}
	auto path = HasDraft(id) ? DraftPath(id) : InstalledPath(id);
	if (path.isEmpty()) {
		return u"Error: no such plugin. Use list_plugins."_q;
	}
	const auto text = ReadAll(path);
	return (text.size() > kSourceLimit)
		? (text.left(kSourceLimit) + u"\n# … (cut)"_q)
		: text;
}

QString Log(const QString &id) {
	const auto lines = PluginLog(id);
	return lines.isEmpty()
		? u"The log is empty."_q
		: lines.mid(std::max(int(lines.size()) - kLogLines, 0)).join('\n');
}

QString Check(const QString &code) {
	const auto path = QDir(DraftsDir()).filePath(u".check.plugin"_q);
	{
		auto file = QFile(path);
		if (!file.open(QIODevice::WriteOnly)) {
			return u"Error: could not write a temporary file."_q;
		}
		file.write(code.toUtf8());
	}
	const auto info = InspectPlugin(path);
	QFile::remove(path);
	if (info.isEmpty()) {
		return u"Error: the plugin runtime is not running."_q;
	} else if (!info.value(u"error"_q).toString().isEmpty()) {
		return u"Error: "_q + info.value(u"error"_q).toString();
	}
	const auto id = info.value(u"id"_q).toString();
	if (!SafeId(id)) {
		return u"Error: __id__ must be letters, digits and _ only."_q;
	}
	return u"OK: id %1, name %2, version %3."_q.arg(
		id,
		info.value(u"name"_q).toString(),
		info.value(u"version"_q).toString());
}

Saved SaveDraft(const QString &code) {
	const auto checked = Check(code);
	if (checked.startsWith(u"Error"_q)) {
		return { .error = checked };
	}
	const auto id = QRegularExpression(u"^OK: id ([^,]+),"_q)
		.match(checked).captured(1);
	const auto name = QRegularExpression(u", name (.*), version"_q)
		.match(checked).captured(1);
	auto file = QFile(DraftPath(id));
	if (!file.open(QIODevice::WriteOnly)) {
		return { .error = u"Error: could not save the draft."_q };
	}
	file.write(code.toUtf8());
	return { .id = id, .name = name };
}

QString DraftPath(const QString &id) {
	return QDir(DraftsDir()).filePath(id + u".plugin"_q);
}

bool HasDraft(const QString &id) {
	return SafeId(id) && QFile::exists(DraftPath(id));
}

Installed InstallDraft(const QString &id) {
	if (!HasDraft(id)) {
		return { .error = u"No such draft."_q };
	}
	const auto result = InstallPlugin(DraftPath(id));
	if (!result.value(u"ok"_q).toBool()) {
		return { .error = result.value(u"error"_q).toString() };
	}
	return { .ok = true };
}

} // namespace Xogram::Plugins::Workshop
