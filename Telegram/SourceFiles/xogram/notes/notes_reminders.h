// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Main {
class Session;
} // namespace Main

namespace Xogram::Notes {

// A reminder is a line with "⏰ 2026-11-05 10:00" (Obsidian Tasks and
// obsidian-reminder use the same form) or "(@2026-11-05 10:00)".
// The date alone means 09:00. A ticked checkbox switches it off.
struct Reminder {
	QString rel; // note path, relative to the notes folder
	int line = 0;
	TimeId when = 0;
	QString text; // the line without markers, for notifications
	QString raw; // the whole line, to find it again when editing
	bool done = false;
};

struct ReminderStamp {
	int from = 0;
	int length = 0;
	TimeId when = 0;
	bool obsidianReminder = false; // "(@...)" form
};

[[nodiscard]] std::optional<ReminderStamp> FindReminderStamp(
	const QString &line);
[[nodiscard]] QString FormatReminderStamp(TimeId when);
[[nodiscard]] std::vector<Reminder> ParseReminders(
	const QString &rel,
	const QString &text);

// "⏰ tomorrow 9:00", "⏰ завтра", "⏰ 18:30", "⏰ +2h" become absolute.
[[nodiscard]] std::optional<QString> NormalizeReminderLine(
	const QString &line);

// Replaces (or adds, when `when` is set and there is none) the stamp.
[[nodiscard]] QString SetReminderStamp(const QString &line, TimeId when);

// The scheduler. Scans the notes folder in the background, keeps
// a single timer for the nearest reminder and mirrors reminders
// into Saved Messages as scheduled messages when that is enabled.
void AttachRemindersSession(not_null<Main::Session*> session);
void ReminderNoteSaved(const QString &rel, const QString &text);
void RemindersRescan();

[[nodiscard]] std::vector<Reminder> UpcomingReminders(); // sorted
[[nodiscard]] rpl::producer<> RemindersChanged();

struct OpenRequest {
	QString rel;
	int line = 0;
};
void RequestOpenNote(OpenRequest request);
[[nodiscard]] std::optional<OpenRequest> TakeOpenRequest();
[[nodiscard]] rpl::producer<> OpenRequests();

// The open editor applies edits to its note itself, so unsaved
// text is not lost. Returns false if it does not show `rel`.
using EditHandler = Fn<bool(
	const QString &rel,
	int line,
	const QString &before,
	const QString &after)>;
void SetReminderEditHandler(EditHandler handler);

// Replaces one line of a note: through the open editor if it shows the
// note, in the file otherwise (found again by its text if it moved).
void EditNoteLine(
	const QString &rel,
	int line,
	const QString &before,
	const QString &after);

} // namespace Xogram::Notes
