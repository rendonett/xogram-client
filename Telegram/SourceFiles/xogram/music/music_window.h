// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtCore/QString>
#include <memory>

class HistoryItem;

namespace Ui {
class PopupMenu;
class Show;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Xogram::Music {

// Opens the standalone "xogram Music" player window
// (tab 0 = Library, 1 = Playlists (.xgpl), 2 = 10-Band EQ & FX, 3 = Connected Services).
void OpenPlayer(
	std::shared_ptr<Ui::Show> show = nullptr,
	int initialTab = 0,
	const QString &importXgplPath = QString());

// Adds "Open / Import xogram Playlist (.xgpl)" in message context menu when a message
// carries a .xgpl shared playlist file.
void FillMessageMenu(
	not_null<Ui::PopupMenu*> menu,
	not_null<HistoryItem*> item);

} // namespace Xogram::Music
