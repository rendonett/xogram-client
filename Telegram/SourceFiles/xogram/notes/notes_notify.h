// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Xogram::Notes {

struct DesktopNotification {
	QString title;
	QString body;
	std::vector<std::pair<QString, QString>> actions; // { id, label }
	Fn<void(QString)> activated; // "default" for a click on the body
};

// A system notification that does not belong to any chat message.
// Uses org.freedesktop.Notifications on Linux, an in-app toast elsewhere.
void ShowDesktopNotification(DesktopNotification &&notification);

} // namespace Xogram::Notes
