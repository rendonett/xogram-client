// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Xogram::Notes {

enum class Theme {
	Telegram,
	Light,
	Dark,
	Sepia,
	Nord,
	Gruvbox,
	Solarized,
	Rose,
};

struct Settings {
	QString folder; // empty = DefaultFolder()
	Theme theme = Theme::Telegram;
	int fontSize = 15;
	int columnWidth = 0; // 0 = default
	int treeWidth = 0; // 0 = default
	bool treeShownWide = true;
	bool treeShownCompact = false;
	bool readableWidth = true;
	bool toolbar = true;
	bool remindDesktop = true; // system notification while xogram runs
	bool remindTelegram = false; // scheduled copy in Saved Messages
	QStringList tabs; // relative to the folder
	QString current;
};

[[nodiscard]] Settings &Current();
void SaveDelayed();
void SaveNow();

[[nodiscard]] QString DefaultFolder();
[[nodiscard]] QString Folder(); // absolute, created if missing

// Whether the notes panel is open (one per app, follows the active window).
[[nodiscard]] bool Shown();
[[nodiscard]] rpl::producer<bool> ShownValue();
void SetShown(bool shown);
void Toggle();

// Fired when appearance settings (theme, font) or the folder change.
[[nodiscard]] rpl::producer<> AppearanceChanges();
[[nodiscard]] rpl::producer<> FolderChanges();
void NotifyAppearanceChanged();
void NotifyFolderChanged();

} // namespace Xogram::Notes
