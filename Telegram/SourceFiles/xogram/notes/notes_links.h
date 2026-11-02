// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Xogram::Notes {

// [[Note]], [[Folder/Note#Heading|alias]]; embeds (![[...]]) are skipped.
struct WikiLink {
	int from = 0;
	int length = 0;
	QString target; // without the heading and the alias
	QString heading;
};
[[nodiscard]] std::vector<WikiLink> FindWikiLinks(const QString &line);

// Something under the cursor that Ctrl+click can follow.
struct LinkHit {
	enum class Kind {
		Note, // a [[wiki link]] or a [text](local.md) link
		Url,
		Tag,
	};
	Kind kind = Kind::Note;
	QString target;
	QString heading;
};
[[nodiscard]] std::optional<LinkHit> LinkAt(const QString &line, int position);

// All notes, relative paths, hidden folders skipped.
[[nodiscard]] QStringList AllNotes();
[[nodiscard]] QString NoteTitle(const QString &rel);

// Obsidian rules: a path relative to the root, then any note with that name.
[[nodiscard]] QString ResolveNote(const QString &target);

using TextOf = Fn<QString(const QString &rel)>;

struct SearchHit {
	QString rel;
	int line = 0;
	QString text;
};
struct SearchResult {
	QString rel;
	bool nameMatches = false;
	std::vector<SearchHit> hits;
};
[[nodiscard]] std::vector<SearchResult> SearchNotes(
	const QString &query,
	const TextOf &textOf,
	int limit);

[[nodiscard]] std::vector<std::pair<QString, int>> CollectTags(
	const TextOf &textOf);
[[nodiscard]] std::vector<SearchHit> Backlinks(
	const QString &rel,
	const TextOf &textOf);

// Every note a text links to ([[wiki]] and [x](note.md)) and its #tags
// (lowercase), code blocks skipped.
struct NoteRefs {
	QStringList links;
	QStringList tags;
};
[[nodiscard]] NoteRefs CollectRefs(const QString &text);

// ResolveNote() against a list made once, for many lookups.
class NoteIndex final {
public:
	explicit NoteIndex(const QStringList &all);
	[[nodiscard]] QString resolve(const QString &target) const;

private:
	base::flat_map<QString, QString> _byPath;
	base::flat_map<QString, QString> _byTitle;

};

// [[Old]] -> [[New]] keeping headings and aliases. Returns the new text
// or nothing when there was no link.
[[nodiscard]] std::optional<QString> RenameLinks(
	const QString &text,
	const QString &oldTitle,
	const QString &newTitle);

} // namespace Xogram::Notes
