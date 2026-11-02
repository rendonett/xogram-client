// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

class HistoryItem;

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Xogram::Notes {

// "Save to note" in the message menu: the text (as Markdown), a link back
// to the message and every file of it, copied into the notes folder.
void FillMessageMenu(
	not_null<Ui::PopupMenu*> menu,
	not_null<HistoryItem*> item,
	not_null<Window::SessionController*> controller);


// Where new files of a note go, as Obsidian's settings say (relative to
// the notes folder, empty for the folder itself).
[[nodiscard]] QString AttachmentsDirFor(const QString &noteRel);

// The editor appends to the note it shows, so its unsaved text stays.
// Returns false when it does not show `rel`.
using AppendHandler = Fn<bool(const QString &rel, const QString &markdown)>;
void SetAppendHandler(AppendHandler handler);

// A file of a clip finished downloading (absolute path).
[[nodiscard]] rpl::producer<QString> AttachmentReady();

// tg:// and t.me links open inside Telegram. Returns false for others.
bool OpenTelegramLink(
	not_null<Window::SessionController*> controller,
	const QString &url);

} // namespace Xogram::Notes
