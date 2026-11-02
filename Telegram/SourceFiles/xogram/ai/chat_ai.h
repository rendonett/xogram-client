// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "ui/widgets/menu/menu_add_action_callback.h"

class HistoryItem;
class PeerData;

namespace Data {
class Thread;
} // namespace Data

namespace Ui {
class InputField;
class PopupMenu;
class Show;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Xogram::ChatAi {

// The AI of the notes (same providers and keys) in chats: what did I
// miss, questions about a chat, translating and rewriting messages.


// The chat menu (⋮ in the top bar).
void AddPeerActions(
	not_null<Window::SessionController*> controller,
	not_null<Data::Thread*> thread,
	const Ui::Menu::MenuCallback &addAction);

// The message menu.
void FillMessageMenu(
	not_null<Ui::PopupMenu*> menu,
	not_null<HistoryItem*> item,
	not_null<Window::SessionController*> controller);

// Right click in the message field: fix, shorten, translate, rewrite.
void AttachToField(
	not_null<Ui::InputField*> field,
	std::shared_ptr<Ui::Show> show);

} // namespace Xogram::ChatAi
