// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_settings.h"

#include "base/timer.h"

#include <QtCore/QDir>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>

namespace Xogram::Notes {
namespace {

constexpr auto kSaveDelay = crl::time(1000);

struct State {
	Settings settings;
	bool loaded = false;
	rpl::variable<bool> shown = false;
	rpl::event_stream<> appearance;
	rpl::event_stream<> folder;
	std::unique_ptr<base::Timer> saveTimer;
};

State &S() {
	static auto result = State();
	return result;
}

[[nodiscard]] QString SettingsPath() {
	return cWorkingDir() + u"xogram/notes.json"_q;
}

[[nodiscard]] QString ThemeKey(Theme theme) {
	switch (theme) {
	case Theme::Light: return u"light"_q;
	case Theme::Dark: return u"dark"_q;
	case Theme::Sepia: return u"sepia"_q;
	case Theme::Nord: return u"nord"_q;
	case Theme::Gruvbox: return u"gruvbox"_q;
	case Theme::Solarized: return u"solarized"_q;
	case Theme::Rose: return u"rose"_q;
	case Theme::Telegram: break;
	}
	return u"telegram"_q;
}

[[nodiscard]] Theme ThemeFromKey(const QString &key) {
	return (key == u"light"_q)
		? Theme::Light
		: (key == u"dark"_q)
		? Theme::Dark
		: (key == u"sepia"_q)
		? Theme::Sepia
		: (key == u"nord"_q)
		? Theme::Nord
		: (key == u"gruvbox"_q)
		? Theme::Gruvbox
		: (key == u"solarized"_q)
		? Theme::Solarized
		: (key == u"rose"_q)
		? Theme::Rose
		: Theme::Telegram;
}

void Load() {
	auto &s = S();
	s.loaded = true;
	auto file = QFile(SettingsPath());
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto object = QJsonDocument::fromJson(file.readAll()).object();
	auto &settings = s.settings;
	settings.folder = object.value(u"folder"_q).toString();
	settings.theme = ThemeFromKey(object.value(u"theme"_q).toString());
	settings.fontSize = std::clamp(
		object.value(u"font_size"_q).toInt(15),
		11,
		28);
	settings.columnWidth = object.value(u"column_width"_q).toInt();
	settings.treeWidth = object.value(u"tree_width"_q).toInt();
	settings.treeShownWide = object.value(u"tree_wide"_q).toBool(true);
	settings.treeShownCompact = object.value(u"tree_compact"_q).toBool(false);
	settings.readableWidth = object.value(u"readable_width"_q).toBool(true);
	settings.toolbar = object.value(u"toolbar"_q).toBool(true);
	settings.remindDesktop = object.value(u"remind_desktop"_q).toBool(true);
	settings.remindTelegram = object.value(u"remind_telegram"_q).toBool(false);
	for (const auto &tab : object.value(u"tabs"_q).toArray()) {
		settings.tabs.push_back(tab.toString());
	}
	settings.current = object.value(u"current"_q).toString();
	s.shown = object.value(u"shown"_q).toBool(false);
}

} // namespace

Settings &Current() {
	if (!S().loaded) {
		Load();
	}
	return S().settings;
}

void SaveNow() {
	auto &s = S();
	if (s.saveTimer) {
		s.saveTimer->cancel();
	}
	const auto &settings = Current();
	auto tabs = QJsonArray();
	for (const auto &tab : settings.tabs) {
		tabs.push_back(tab);
	}
	const auto object = QJsonObject{
		{ u"folder"_q, settings.folder },
		{ u"theme"_q, ThemeKey(settings.theme) },
		{ u"font_size"_q, settings.fontSize },
		{ u"column_width"_q, settings.columnWidth },
		{ u"tree_width"_q, settings.treeWidth },
		{ u"tree_wide"_q, settings.treeShownWide },
		{ u"tree_compact"_q, settings.treeShownCompact },
		{ u"readable_width"_q, settings.readableWidth },
		{ u"toolbar"_q, settings.toolbar },
		{ u"remind_desktop"_q, settings.remindDesktop },
		{ u"remind_telegram"_q, settings.remindTelegram },
		{ u"tabs"_q, tabs },
		{ u"current"_q, settings.current },
		{ u"shown"_q, s.shown.current() },
	};
	QDir().mkpath(cWorkingDir() + u"xogram"_q);
	auto file = QSaveFile(SettingsPath());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(object).toJson(QJsonDocument::Indented));
		file.commit();
	}
}

void SaveDelayed() {
	auto &s = S();
	if (!s.saveTimer) {
		s.saveTimer = std::make_unique<base::Timer>([] { SaveNow(); });
	}
	s.saveTimer->callOnce(kSaveDelay);
}

QString DefaultFolder() {
	return cWorkingDir() + u"Notes"_q;
}

QString Folder() {
	const auto custom = Current().folder;
	auto result = QDir::cleanPath(custom.isEmpty() ? DefaultFolder() : custom);
	QDir().mkpath(result);
	return result;
}

bool Shown() {
	(void)Current();
	return S().shown.current();
}

rpl::producer<bool> ShownValue() {
	(void)Current();
	return S().shown.value();
}

void SetShown(bool shown) {
	(void)Current();
	if (S().shown.current() != shown) {
		S().shown = shown;
		SaveDelayed();
	}
}

void Toggle() {
	SetShown(!Shown());
}

rpl::producer<> AppearanceChanges() {
	return S().appearance.events();
}

rpl::producer<> FolderChanges() {
	return S().folder.events();
}

void NotifyAppearanceChanged() {
	SaveDelayed();
	S().appearance.fire({});
}

void NotifyFolderChanged() {
	SaveDelayed();
	S().folder.fire({});
}

} // namespace Xogram::Notes
