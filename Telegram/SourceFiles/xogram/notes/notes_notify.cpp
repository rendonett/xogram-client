// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_notify.h"

#include "base/call_delayed.h"
#include "core/application.h"
#include "core/sandbox.h"
#include "mainwindow.h"
#include "window/window_controller.h"

#include <QtWidgets/QApplication>

#if defined Q_OS_UNIX && !defined Q_OS_MAC
#define XOGRAM_NOTES_DBUS
#include "platform/platform_specific.h"

#include <QtGui/QGuiApplication>

#include <gio/gio.h>
#endif // Q_OS_UNIX && !Q_OS_MAC

namespace Xogram::Notes {
namespace {

void ShowFallback(const DesktopNotification &notification) {
	const auto window = Core::App().activePrimaryWindow();
	if (!window) {
		return;
	}
	window->showToast(notification.body.isEmpty()
		? notification.title
		: (notification.title + u": "_q + notification.body));
	QApplication::alert(window->widget().get());
}

#ifdef XOGRAM_NOTES_DBUS

constexpr auto kService = "org.freedesktop.Notifications";
constexpr auto kPath = "/org/freedesktop/Notifications";
constexpr auto kForgetDelay = crl::time(3000);

struct DBus {
	GDBusConnection *connection = nullptr;
	bool failed = false;
	base::flat_map<uint, Fn<void(QString)>> handlers;
};

DBus &Bus() {
	static auto result = DBus();
	return result;
}

void OnSignal(
		GDBusConnection*,
		const gchar*,
		const gchar*,
		const gchar*,
		const gchar *signal,
		GVariant *parameters,
		gpointer) {
	const auto name = std::string_view(signal);
	if (name == "ActionInvoked") {
		auto id = guint(0);
		const gchar *action = nullptr;
		g_variant_get(parameters, "(u&s)", &id, &action);
		const auto value = QString::fromUtf8(action);
		Core::Sandbox::Instance().customEnterFromEventLoop([&] {
			const auto i = Bus().handlers.find(id);
			if (i != end(Bus().handlers)) {
				const auto handler = i->second;
				Bus().handlers.erase(i);
				if (handler) {
					handler(value);
				}
			}
		});
	} else if (name == "ActivationToken") {
		auto id = guint(0);
		const gchar *token = nullptr;
		g_variant_get(parameters, "(u&s)", &id, &token);
		if (Bus().handlers.contains(id)) {
			// Lets the compositor raise our window on Wayland.
			g_setenv("XDG_ACTIVATION_TOKEN", token, TRUE);
		}
	} else if (name == "NotificationClosed") {
		auto id = guint(0);
		auto reason = guint(0);
		g_variant_get(parameters, "(uu)", &id, &reason);
		// Some servers close the notification before ActionInvoked.
		Core::Sandbox::Instance().customEnterFromEventLoop([&] {
			base::call_delayed(kForgetDelay, [=] {
				Bus().handlers.remove(id);
			});
		});
	}
}

[[nodiscard]] GDBusConnection *Connection() {
	auto &bus = Bus();
	if (bus.connection || bus.failed) {
		return bus.connection;
	}
	GError *error = nullptr;
	bus.connection = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error);
	if (!bus.connection) {
		LOG(("Xogram Notes: no session bus, %1").arg(
			error ? QString::fromUtf8(error->message) : QString()));
		if (error) {
			g_error_free(error);
		}
		bus.failed = true;
		return nullptr;
	}
	g_dbus_connection_signal_subscribe(
		bus.connection,
		kService,
		kService,
		nullptr, // all signals of the interface
		kPath,
		nullptr,
		G_DBUS_SIGNAL_FLAGS_NONE,
		OnSignal,
		nullptr,
		nullptr);
	return bus.connection;
}

struct Pending {
	DesktopNotification notification;
};

void NotifyDone(GObject *source, GAsyncResult *result, gpointer data) {
	auto pending = std::unique_ptr<Pending>(static_cast<Pending*>(data));
	GError *error = nullptr;
	const auto reply = g_dbus_connection_call_finish(
		G_DBUS_CONNECTION(source),
		result,
		&error);
	Core::Sandbox::Instance().customEnterFromEventLoop([&] {
		if (!reply) {
			LOG(("Xogram Notes: notification failed, %1").arg(
				error ? QString::fromUtf8(error->message) : QString()));
			if (error) {
				g_error_free(error);
			}
			ShowFallback(pending->notification);
			return;
		}
		auto id = guint(0);
		g_variant_get(reply, "(u)", &id);
		g_variant_unref(reply);
		if (pending->notification.activated) {
			Bus().handlers[id] = std::move(pending->notification.activated);
		}
	});
}

#endif // XOGRAM_NOTES_DBUS

} // namespace

void ShowDesktopNotification(DesktopNotification &&notification) {
#ifdef XOGRAM_NOTES_DBUS
	const auto connection = Connection();
	if (!connection) {
		ShowFallback(notification);
		return;
	}
	auto actions = GVariantBuilder();
	g_variant_builder_init(&actions, G_VARIANT_TYPE("as"));
	if (notification.activated) {
		g_variant_builder_add(&actions, "s", "default");
		g_variant_builder_add(&actions, "s", "Open");
		for (const auto &[id, label] : notification.actions) {
			g_variant_builder_add(&actions, "s", id.toUtf8().constData());
			g_variant_builder_add(&actions, "s", label.toUtf8().constData());
		}
	}
	auto hints = GVariantBuilder();
	g_variant_builder_init(&hints, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(
		&hints,
		"{sv}",
		"desktop-entry",
		g_variant_new_string(
			QGuiApplication::desktopFileName().toUtf8().constData()));
	g_variant_builder_add(
		&hints,
		"{sv}",
		"category",
		g_variant_new_string("x-xogram.reminder"));
	const auto title = notification.title.toUtf8();
	const auto body = notification.body.toHtmlEscaped().toUtf8();
	const auto icon = Platform::ApplicationIconName().toUtf8();
	g_dbus_connection_call(
		connection,
		kService,
		kPath,
		kService,
		"Notify",
		g_variant_new(
			"(susss@as@a{sv}i)",
			"xogram",
			guint(0),
			icon.constData(),
			title.constData(),
			body.constData(),
			g_variant_builder_end(&actions),
			g_variant_builder_end(&hints),
			gint(0)), // never expire: a reminder should wait for the user
		G_VARIANT_TYPE("(u)"),
		G_DBUS_CALL_FLAGS_NONE,
		-1,
		nullptr,
		NotifyDone,
		new Pending{ std::move(notification) });
#else // XOGRAM_NOTES_DBUS
	ShowFallback(notification);
#endif // XOGRAM_NOTES_DBUS
}

} // namespace Xogram::Notes
