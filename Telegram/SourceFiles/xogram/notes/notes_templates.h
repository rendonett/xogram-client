// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Xogram::Notes {

// Dates in Obsidian's (moment.js) format: "YYYY-MM-DD", "dddd, D MMMM".
[[nodiscard]] QString FormatMoment(const QDateTime &when, const QString &format);

// {{title}}, {{date}}, {{time}}, {{date:FORMAT}}, {{time:FORMAT}}.
[[nodiscard]] QString ApplyTemplate(
	const QString &text,
	const QString &title,
	const QDateTime &now);

// The templates folder of .obsidian/templates.json, "Templates" if none.
[[nodiscard]] QString TemplatesFolder();
// Notes in it, relative to the notes folder, sorted by name.
[[nodiscard]] QStringList Templates();
// Creates the folder with a couple of examples; returns them.
QStringList CreateExampleTemplates();

// The note of a day, as .obsidian/daily-notes.json says (folder, date
// format, template); created from the template if missing. Returns its
// path relative to the notes folder, empty on failure.
[[nodiscard]] QString EnsureDailyNote(QDate date);

} // namespace Xogram::Notes
