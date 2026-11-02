// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Ui {
class GenericBox;
} // namespace Ui

namespace Xogram::Notes {

// Versions of a note, kept in <notes>/.xogram/history/<note>/: a copy
// when it is opened, every ten minutes of editing and when it is left,
// if the text changed. The newest 120 stay.
void SnapshotNote(const QString &rel, const QString &text, bool throttled);
void MoveNoteHistory(const QString &from, const QString &to);
void DeleteNoteHistory(const QString &rel);

struct NoteVersion {
	QString path;
	QDateTime when;
	qint64 size = 0;
};
[[nodiscard]] std::vector<NoteVersion> NoteVersions(const QString &rel);
[[nodiscard]] QString ReadNoteVersion(const NoteVersion &version);

// The list of versions; `restore` gets the text of the chosen one.
void VersionsBox(
	not_null<Ui::GenericBox*> box,
	QString rel,
	QString current,
	Fn<void(QString text)> restore);

} // namespace Xogram::Notes
