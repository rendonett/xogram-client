// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

// Glue between the Python host and the Qt UI, free of Python headers.

class HistoryItem;
class PeerData;

namespace Main {
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

namespace Xogram::Plugins {
struct NotesBridge;
} // namespace Xogram::Plugins

namespace Xogram::Plugins::details {

struct PluginEntry {
	QString id;
	QString name;
	QString description;
	QString author;
	QString version;
	QString error;
	QString warning;
	bool enabled = false;
	bool loaded = false;
	bool androidOnly = false;
	bool hasSettings = false;
	bool guarded = false; // asks before its risky actions
};

struct MenuItem {
	QString id;
	QString plugin;
	QString type;
	QString text;
	QString subtext;
	QString icon;
};

using AlertCallback = Fn<void(QString kind, int index)>;

[[nodiscard]] std::vector<PluginEntry> ListPlugins();
[[nodiscard]] bool IsPluginEnabled(const QString &id);
[[nodiscard]] bool SetEnabled(const QString &id, bool enabled);
void SetGuarded(const QString &id, bool guarded);
[[nodiscard]] QVariantMap InstallPlugin(const QString &path);
[[nodiscard]] QVariantMap InspectPlugin(const QString &path);
void UninstallPlugin(const QString &id);
[[nodiscard]] QVariantList DescribeSettings(
	const QString &id,
	const std::vector<int> &path);
[[nodiscard]] QVariant GetSetting(
	const QString &id,
	const QString &key,
	const QVariant &fallback = {});
void SetSetting(const QString &id, const QString &key, const QVariant &value);
[[nodiscard]] QVariant CallPluginMethod(
	const QString &id,
	const QString &method,
	const QVariantList &args = {});
[[nodiscard]] rpl::producer<> PluginsStateChanges();
void NotifyPluginsStateChanged();
void ClickSetting(const QString &id, const std::vector<int> &path);
[[nodiscard]] QString PluginsDir();
[[nodiscard]] QStringList PluginLog(const QString &id);
[[nodiscard]] bool ReloadPlugin(const QString &id);
[[nodiscard]] bool DevMode();
[[nodiscard]] QString RunConsole(const QString &code);
void SetDevMode(bool enabled);
[[nodiscard]] const std::vector<MenuItem> &MenuItems();
void MenuClick(const QString &itemId, const QVariantMap &context);

// Plugin catalog (xogram_runtime/catalog.py).
[[nodiscard]] QVariantMap CatalogState();
void CatalogRefresh();
// Installing newer catalog versions of installed plugins by itself.
[[nodiscard]] bool CatalogAutoUpdate();
void SetCatalogAutoUpdate(bool enabled);
[[nodiscard]] QString CatalogPath(const QString &id);
// Uploads a plugin/brush to the catalog chat: {ok, error, admin, name}.
QVariantMap CatalogSubmit(const QString &path);
// An admin's verdict on a submission (by its message id). Returns an error.
QString CatalogModerate(int64 messageId, bool approve);
// The catalog signing key: "state", "create", "export" / "import" (path).
QVariantMap CatalogKey(const QString &action, const QString &path = QString());
[[nodiscard]] rpl::producer<> CatalogChanges();
void NotifyCatalogChanged();
[[nodiscard]] QVariantMap MessageContext(not_null<HistoryItem*> item);
[[nodiscard]] QVariantMap PeerContext(not_null<PeerData*> peer);
[[nodiscard]] QVariantMap NotesContext();
[[nodiscard]] NotesBridge &CurrentNotesBridge();
[[nodiscard]] QVariantMap MainMenuContext(not_null<Main::Session*> session);

// Implemented by the UI side, called from Python.
void ShowToast(const QString &text);
void ShowAlert(const QVariantMap &spec, AlertCallback callback);
void ShowPluginSettings(const QString &id);
[[nodiscard]] Window::SessionController *ActiveController();

} // namespace Xogram::Plugins::details
