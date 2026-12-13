// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "mtproto/mtproto_response.h"

class HistoryItem;
class PeerData;

namespace Api {
struct MessageToSend;
} // namespace Api

namespace Main {
class Session;
} // namespace Main

namespace MTP {
class Instance;
} // namespace MTP

namespace Ui {
class Show;
class PopupMenu;
namespace Menu {
struct MenuCallback;
} // namespace Menu
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace style {
namespace internal {
class Icon;
} // namespace internal
using icon = internal::Icon;
} // namespace style

namespace Xogram::Plugins {

enum class Filter {
	Pass,
	Cancel,
	Replace,
	Respond,
};

void Start();
void LoadPlugins();
void Shutdown();
[[nodiscard]] bool Running();

// A python to run tools with (pip, yt-dlp) and where their packages go.
struct PythonPaths {
	QString executable;
	QString sitePackages;
};
[[nodiscard]] PythonPaths CurrentPythonPaths();

// Called on the main thread from the MTP layer.
[[nodiscard]] bool HasRequestHook(mtpTypeId type);
[[nodiscard]] Filter FilterRequest(
	not_null<MTP::Instance*> instance,
	mtpRequestId requestId,
	mtpBuffer &body);
[[nodiscard]] bool TracksResponse(mtpRequestId requestId);
[[nodiscard]] Filter FilterResponse(
	not_null<MTP::Instance*> instance,
	mtpRequestId requestId,
	mtpBuffer &reply);

[[nodiscard]] Filter FilterUpdates(
	not_null<Main::Session*> session,
	const MTPUpdates &updates,
	MTPUpdates &replaced);
[[nodiscard]] Filter FilterDifference(
	not_null<Main::Session*> session,
	const MTPupdates_Difference &difference,
	MTPupdates_Difference &replaced);
[[nodiscard]] Filter FilterDifference(
	not_null<Main::Session*> session,
	const MTPupdates_ChannelDifference &difference,
	MTPupdates_ChannelDifference &replaced);
[[nodiscard]] Filter FilterSendMessage(
	not_null<Main::Session*> session,
	Api::MessageToSend &message);

void FillMessageMenu(
	not_null<Ui::PopupMenu*> menu,
	not_null<HistoryItem*> item);
void FillPeerMenu(
	not_null<PeerData*> peer,
	bool profile,
	const Ui::Menu::MenuCallback &addAction);

// The notes panel lets plugins read and edit the open note.
struct NotesBridge {
	Fn<QVariantMap()> state; // path, title, text, selection, folder
	Fn<bool(QString action, QString text)> edit; // insert / replace_selection / set_text
	Fn<bool(QString path)> open;
};
void SetNotesBridge(NotesBridge bridge);
// Plugin items (NOTES_MENU) for the notes "⋯" menu.
void FillNotesMenu(
	Fn<void(QString text, const style::icon *icon, Fn<void()> click)> add);

// Plugin filters (STUDIO_FILTER) for the Filters menu of xogram Studio;
// `run` calls the plugin with the context, synchronously.
void FillStudioFilters(
	Fn<void(QString text, Fn<void(QVariantMap context)> run)> add);

void FillMainMenu(
	not_null<Main::Session*> session,
	Fn<void(QString text, const style::icon *icon, Fn<void()> click)> add);

void ShowPluginsBox(not_null<Window::SessionController*> controller);
void InstallFromFile(
	not_null<Window::SessionController*> controller,
	const QString &path);
[[nodiscard]] bool IsPluginFile(const QString &name);
void ConfirmInstall(
	not_null<Window::SessionController*> controller,
	const QString &path);


// Uploads a plugin or a brush to the catalog chat after a confirmation:
// published at once by admins, sent for review by everyone else.
void SubmitToCatalog(std::shared_ptr<Ui::Show> show, const QString &path);

// Embedded Flowseal/tg-ws-proxy controller (runs on xogram's Python runtime).
[[nodiscard]] QVariantMap WsProxyCall(
	const QString &method,
	const QVariantMap &args = {});
[[nodiscard]] QString WsProxyLogs();
void SetWsProxyNotify(Fn<void()> callback);

} // namespace Xogram::Plugins
