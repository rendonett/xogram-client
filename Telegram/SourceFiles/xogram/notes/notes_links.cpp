// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_links.h"

#include "xogram/notes/notes_settings.h"

#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QRegularExpression>
#include <QtCore/QUrl>

namespace Xogram::Notes {
namespace {

[[nodiscard]] const QRegularExpression &WikiRegex() {
	static const auto result = QRegularExpression(
		u"(!?)\\[\\[([^\\[\\]|#]*)(?:#([^\\[\\]|]*))?(?:\\|[^\\[\\]]*)?\\]\\]"_q);
	return result;
}

[[nodiscard]] const QRegularExpression &TagRegex() {
	static const auto result = QRegularExpression(
		u"(?<![\\w#/&])#[\\p{L}\\p{N}_/-]*\\p{L}[\\p{L}\\p{N}_/-]*"_q,
		QRegularExpression::UseUnicodePropertiesOption);
	return result;
}

[[nodiscard]] bool IsFence(const QString &line) {
	const auto trimmed = line.trimmed();
	return trimmed.startsWith(u"```"_q) || trimmed.startsWith(u"~~~"_q);
}

// Lines outside code blocks, with their numbers.
template <typename Callback>
void ForEachLine(const QString &text, Callback &&callback) {
	auto code = false;
	auto number = 0;
	for (const auto &line : text.split('\n')) {
		if (IsFence(line)) {
			code = !code;
		} else if (!code) {
			callback(number, line);
		}
		++number;
	}
}

} // namespace

std::vector<WikiLink> FindWikiLinks(const QString &line) {
	auto result = std::vector<WikiLink>();
	if (!line.contains(u"[["_q)) {
		return result;
	}
	auto it = WikiRegex().globalMatch(line);
	while (it.hasNext()) {
		const auto m = it.next();
		if (!m.captured(1).isEmpty()) {
			continue; // an embed
		}
		result.push_back({
			.from = int(m.capturedStart()),
			.length = int(m.capturedLength()),
			.target = m.captured(2).trimmed(),
			.heading = m.captured(3).trimmed(),
		});
	}
	return result;
}

std::optional<LinkHit> LinkAt(const QString &line, int position) {
	const auto inside = [&](int from, int length) {
		return position >= from && position <= from + length;
	};
	for (const auto &link : FindWikiLinks(line)) {
		if (inside(link.from, link.length)) {
			return LinkHit{
				.kind = LinkHit::Kind::Note,
				.target = link.target,
				.heading = link.heading,
			};
		}
	}
	static const auto markdown = QRegularExpression(
		u"(?<!!)\\[[^\\]]*\\]\\(<?([^)>]+?)>?\\)"_q);
	auto links = markdown.globalMatch(line);
	while (links.hasNext()) {
		const auto m = links.next();
		if (!inside(int(m.capturedStart()), int(m.capturedLength()))) {
			continue;
		}
		const auto target = m.captured(1).trimmed();
		if (target.contains(u"://"_q) || target.startsWith(u"mailto:"_q)) {
			return LinkHit{ .kind = LinkHit::Kind::Url, .target = target };
		}
		auto path = QUrl::fromPercentEncoding(target.toUtf8());
		auto heading = QString();
		if (const auto hash = path.indexOf('#'); hash >= 0) {
			heading = path.mid(hash + 1);
			path = path.left(hash);
		}
		return LinkHit{
			.kind = LinkHit::Kind::Note,
			.target = path,
			.heading = heading,
		};
	}
	static const auto url = QRegularExpression(u"https?://[^\\s)\\]>]+"_q);
	auto urls = url.globalMatch(line);
	while (urls.hasNext()) {
		const auto m = urls.next();
		if (inside(int(m.capturedStart()), int(m.capturedLength()))) {
			return LinkHit{ .kind = LinkHit::Kind::Url, .target = m.captured() };
		}
	}
	auto tags = TagRegex().globalMatch(line);
	while (tags.hasNext()) {
		const auto m = tags.next();
		if (inside(int(m.capturedStart()), int(m.capturedLength()))) {
			return LinkHit{ .kind = LinkHit::Kind::Tag, .target = m.captured() };
		}
	}
	return std::nullopt;
}

QStringList AllNotes() {
	auto result = QStringList();
	const auto root = QDir(Folder());
	auto it = QDirIterator(
		root.path(),
		{ u"*.md"_q },
		QDir::Files,
		QDirIterator::Subdirectories);
	while (it.hasNext()) {
		const auto rel = root.relativeFilePath(it.next());
		if (!rel.startsWith('.') && !rel.contains(u"/."_q)) {
			result.push_back(rel);
		}
	}
	result.sort(Qt::CaseInsensitive);
	return result;
}

QString NoteTitle(const QString &rel) {
	auto name = rel.mid(rel.lastIndexOf('/') + 1);
	if (name.endsWith(u".md"_q, Qt::CaseInsensitive)) {
		name.chop(3);
	}
	return name;
}

QString ResolveNote(const QString &target) {
	auto clean = QDir::cleanPath(target.trimmed());
	if (clean.isEmpty() || clean.startsWith(u".."_q)) {
		return QString();
	}
	if (!clean.endsWith(u".md"_q, Qt::CaseInsensitive)) {
		clean += u".md"_q;
	}
	const auto all = AllNotes();
	for (const auto &rel : all) {
		if (!rel.compare(clean, Qt::CaseInsensitive)) {
			return rel;
		}
	}
	const auto title = NoteTitle(clean);
	for (const auto &rel : all) {
		if (!NoteTitle(rel).compare(title, Qt::CaseInsensitive)) {
			return rel;
		}
	}
	return QString();
}

std::vector<SearchResult> SearchNotes(
		const QString &query,
		const TextOf &textOf,
		int limit) {
	auto result = std::vector<SearchResult>();
	const auto words = query.simplified().split(' ', Qt::SkipEmptyParts);
	if (words.isEmpty()) {
		return result;
	}
	const auto matches = [&](const QString &text) {
		for (const auto &word : words) {
			if (!text.contains(word, Qt::CaseInsensitive)) {
				return false;
			}
		}
		return true;
	};
	auto total = 0;
	for (const auto &rel : AllNotes()) {
		auto entry = SearchResult{
			.rel = rel,
			.nameMatches = matches(NoteTitle(rel)),
		};
		ForEachLine(textOf(rel), [&](int number, const QString &line) {
			if (entry.hits.size() < 5 && matches(line)) {
				entry.hits.push_back({ rel, number, line.trimmed() });
			}
		});
		if (entry.nameMatches || !entry.hits.empty()) {
			total += 1 + int(entry.hits.size());
			result.push_back(std::move(entry));
			if (total >= limit) {
				break;
			}
		}
	}
	// Name matches first, like Obsidian's quick switcher.
	std::stable_sort(result.begin(), result.end(), [](
			const SearchResult &a,
			const SearchResult &b) {
		return a.nameMatches && !b.nameMatches;
	});
	return result;
}

std::vector<std::pair<QString, int>> CollectTags(const TextOf &textOf) {
	auto counts = base::flat_map<QString, int>();
	for (const auto &rel : AllNotes()) {
		ForEachLine(textOf(rel), [&](int, const QString &line) {
			if (!line.contains('#')) {
				return;
			}
			auto it = TagRegex().globalMatch(line);
			while (it.hasNext()) {
				++counts[it.next().captured().toLower()];
			}
		});
	}
	auto result = std::vector<std::pair<QString, int>>();
	for (const auto &[tag, count] : counts) {
		result.emplace_back(tag, count);
	}
	ranges::sort(result, [](const auto &a, const auto &b) {
		return (a.second != b.second) ? (a.second > b.second) : (a.first < b.first);
	});
	return result;
}

std::vector<SearchHit> Backlinks(const QString &rel, const TextOf &textOf) {
	auto result = std::vector<SearchHit>();
	if (rel.isEmpty()) {
		return result;
	}
	const auto title = NoteTitle(rel);
	const auto path = rel.chopped(3);
	for (const auto &other : AllNotes()) {
		if (other == rel) {
			continue;
		}
		ForEachLine(textOf(other), [&](int number, const QString &line) {
			for (const auto &link : FindWikiLinks(line)) {
				if (!link.target.compare(title, Qt::CaseInsensitive)
					|| !link.target.compare(path, Qt::CaseInsensitive)) {
					result.push_back({ other, number, line.trimmed() });
					break;
				}
			}
		});
	}
	return result;
}

NoteRefs CollectRefs(const QString &text) {
	auto result = NoteRefs();
	static const auto markdown = QRegularExpression(
		u"(?<!!)\\[[^\\]]*\\]\\(<?([^)>]+?\\.md)(?:#[^)>]*)?>?\\)"_q,
		QRegularExpression::CaseInsensitiveOption);
	ForEachLine(text, [&](int, const QString &line) {
		for (const auto &link : FindWikiLinks(line)) {
			if (!link.target.isEmpty()) {
				result.links.push_back(link.target);
			}
		}
		if (line.contains(u"]("_q)) {
			auto it = markdown.globalMatch(line);
			while (it.hasNext()) {
				const auto target = it.next().captured(1);
				if (!target.contains(u"://"_q)) {
					result.links.push_back(
						QUrl::fromPercentEncoding(target.toUtf8()));
				}
			}
		}
		if (line.contains('#')) {
			auto it = TagRegex().globalMatch(line);
			while (it.hasNext()) {
				result.tags.push_back(it.next().captured().toLower());
			}
		}
	});
	result.links.removeDuplicates();
	result.tags.removeDuplicates();
	return result;
}

NoteIndex::NoteIndex(const QStringList &all) {
	for (const auto &rel : all) {
		_byPath.emplace(rel.toLower(), rel);
		_byTitle.emplace(NoteTitle(rel).toLower(), rel);
	}
}

QString NoteIndex::resolve(const QString &target) const {
	auto clean = QDir::cleanPath(target.trimmed());
	if (clean.isEmpty() || clean.startsWith(u".."_q)) {
		return QString();
	}
	if (!clean.endsWith(u".md"_q, Qt::CaseInsensitive)) {
		clean += u".md"_q;
	}
	if (const auto i = _byPath.find(clean.toLower()); i != end(_byPath)) {
		return i->second;
	}
	const auto title = NoteTitle(clean).toLower();
	if (const auto i = _byTitle.find(title); i != end(_byTitle)) {
		return i->second;
	}
	return QString();
}

std::optional<QString> RenameLinks(
		const QString &text,
		const QString &oldTitle,
		const QString &newTitle) {
	if (!text.contains(u"[["_q) || oldTitle == newTitle) {
		return std::nullopt;
	}
	static const auto any = QRegularExpression(
		u"(!?\\[\\[)([^\\[\\]|#]*)((?:#[^\\[\\]|]*)?(?:\\|[^\\[\\]]*)?\\]\\])"_q);
	auto result = QString();
	auto last = 0;
	auto changed = false;
	auto it = any.globalMatch(text);
	while (it.hasNext()) {
		const auto m = it.next();
		const auto target = m.captured(2);
		const auto slash = target.lastIndexOf('/');
		const auto name = target.mid(slash + 1);
		if (name.compare(oldTitle, Qt::CaseInsensitive)
			&& name.compare(oldTitle + u".md"_q, Qt::CaseInsensitive)) {
			continue;
		}
		result += text.mid(last, m.capturedStart() - last);
		result += m.captured(1)
			+ target.left(slash + 1)
			+ newTitle
			+ m.captured(3);
		last = int(m.capturedEnd());
		changed = true;
	}
	if (!changed) {
		return std::nullopt;
	}
	result += text.mid(last);
	return result;
}

} // namespace Xogram::Notes
