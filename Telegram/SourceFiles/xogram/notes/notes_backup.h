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

// The whole notes folder as one file in Saved Messages:
// "xogram-notes-<date>.zip", or ".xonotes" when sealed with a password.
void ShowBackupBox(not_null<Window::SessionController*> controller);

// The same notes on every computer through Saved Messages: after changes
// a fresh pack goes there (older packs are removed), a newer pack from
// another computer is merged in, the newer copy of a file winning.
[[nodiscard]] bool SyncEnabled();
void SetSyncEnabled(
	not_null<Window::SessionController*> controller,
	bool enabled);
void StartSync(not_null<Window::SessionController*> controller);

// "Restore notes from this backup" on such a file: new files are added,
// changed ones replaced if the backup's copy is newer (the replaced ones
// are kept in .xogram/replaced), newer local files stay.
void FillBackupMessageMenu(
	not_null<Ui::PopupMenu*> menu,
	not_null<HistoryItem*> item,
	not_null<Window::SessionController*> controller);

} // namespace Xogram::Notes
