// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_markdown.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QUrl>

namespace Xogram::Notes {
namespace {

class Builder final {
public:
	void appendPlain(const QString &text) {
		_result.text.append(text);
	}

	void appendInline(const QString &text) {
		static const auto token = QRegularExpression(
			u"\\\\[\\\\`*_{}\\[\\]()#+\\-.!~=|>]"
			"|`([^`]+)`"
			"|!?\\[\\[([^\\]|]+)(?:\\|([^\\]]+))?\\]\\]"
			"|\\[([^\\]]+)\\]\\(([^)\\s]+)\\)"
			"|(\\*\\*|__)(?=\\S)(.+?)(?<=\\S)\\6"
			"|~~(?=\\S)(.+?)(?<=\\S)~~"
			"|==(?=\\S)(.+?)(?<=\\S)=="
			"|(?<![\\*\\w])([*_])(?=\\S)([^*_]+?)(?<=\\S)\\10(?![\\*\\w])"_q);
		auto from = 0;
		auto it = token.globalMatch(text);
		while (it.hasNext()) {
			const auto m = it.next();
			appendPlain(text.mid(from, m.capturedStart() - from));
			from = int(m.capturedEnd());
			const auto whole = m.captured();
			if (whole.startsWith('\\')) {
				appendPlain(whole.mid(1));
			} else if (m.capturedLength(1)) {
				wrap(EntityType::Code, [&] { appendPlain(m.captured(1)); });
			} else if (m.capturedLength(2)) {
				appendPlain(m.capturedLength(3)
					? m.captured(3)
					: m.captured(2).section('/', -1));
			} else if (m.capturedLength(4)) {
				wrap(EntityType::CustomUrl, [&] {
					appendInline(m.captured(4));
				}, m.captured(5));
			} else if (m.capturedLength(7)) {
				wrap(EntityType::Bold, [&] { appendInline(m.captured(7)); });
			} else if (m.capturedLength(8)) {
				wrap(EntityType::StrikeOut, [&] { appendInline(m.captured(8)); });
			} else if (m.capturedLength(9)) {
				wrap(EntityType::Underline, [&] { appendInline(m.captured(9)); });
			} else if (m.capturedLength(11)) {
				wrap(EntityType::Italic, [&] { appendInline(m.captured(11)); });
			} else {
				appendPlain(whole);
			}
		}
		appendPlain(text.mid(from));
	}

	template <typename Callback>
	void wrap(EntityType type, Callback &&callback, const QString &data = {}) {
		const auto start = int(_result.text.size());
		callback();
		const auto length = int(_result.text.size()) - start;
		if (length > 0) {
			_result.entities.push_back({ type, start, length, data });
		}
	}

	[[nodiscard]] int size() const {
		return int(_result.text.size());
	}

	void add(EntityType type, int start, int length, const QString &data = {}) {
		if (length > 0) {
			_result.entities.push_back({ type, start, length, data });
		}
	}

	[[nodiscard]] TextWithEntities finish() {
		while (_result.text.endsWith('\n')) {
			_result.text.chop(1);
		}
		const auto size = int(_result.text.size());
		auto &entities = _result.entities;
		for (auto i = entities.begin(); i != entities.end();) {
			const auto till = std::min(i->offset() + i->length(), size);
			if (i->offset() >= size || till <= i->offset()) {
				i = entities.erase(i);
			} else {
				i->shrinkFromRight(i->offset() + i->length() - till);
				++i;
			}
		}
		std::stable_sort(entities.begin(), entities.end(), [](
				const EntityInText &a,
				const EntityInText &b) {
			return (a.offset() < b.offset())
				|| (a.offset() == b.offset() && a.length() > b.length());
		});
		return std::move(_result);
	}

private:
	TextWithEntities _result;

};

} // namespace

bool IsImageName(const QString &name) {
	static const auto extensions = QStringList{
		u"png"_q, u"jpg"_q, u"jpeg"_q, u"gif"_q, u"webp"_q, u"bmp"_q,
	};
	const auto dot = name.lastIndexOf('.');
	return (dot > 0) && extensions.contains(name.mid(dot + 1).toLower());
}

bool IsTableRow(const QString &line) {
	const auto trimmed = line.trimmed();
	return trimmed.size() >= 2
		&& trimmed.startsWith('|')
		&& trimmed.endsWith('|');
}

bool IsTableSeparator(const QString &line) {
	static const auto regex = QRegularExpression(
		u"^\\s*\\|?(\\s*:?-{2,}:?\\s*\\|)+\\s*(:?-{2,}:?\\s*)?\\|?\\s*$"_q);
	return IsTableRow(line) && regex.match(line).hasMatch();
}

QStringList TableCells(const QString &row) {
	auto trimmed = row.trimmed();
	if (trimmed.startsWith('|')) {
		trimmed.remove(0, 1);
	}
	if (trimmed.endsWith('|') && !trimmed.endsWith(u"\\|"_q)) {
		trimmed.chop(1);
	}
	auto result = QStringList();
	auto cell = QString();
	for (auto i = 0; i != trimmed.size(); ++i) {
		if (trimmed[i] == '\\' && i + 1 < trimmed.size() && trimmed[i + 1] == '|') {
			cell += u"\\|"_q;
			++i;
		} else if (trimmed[i] == '|') {
			result.push_back(cell.trimmed());
			cell.clear();
		} else {
			cell += trimmed[i];
		}
	}
	result.push_back(cell.trimmed());
	return result;
}

QStringList FormatTable(const QStringList &rows) {
	auto cells = std::vector<QStringList>();
	auto columns = 0;
	for (const auto &row : rows) {
		cells.push_back(TableCells(row));
		columns = std::max(columns, int(cells.back().size()));
	}
	auto widths = std::vector<int>(columns, 3);
	for (auto r = 0; r != int(rows.size()); ++r) {
		if (IsTableSeparator(rows[r])) {
			continue;
		}
		for (auto c = 0; c != int(cells[r].size()); ++c) {
			widths[c] = std::max(widths[c], int(cells[r][c].size()));
		}
	}
	auto result = QStringList();
	for (auto r = 0; r != int(rows.size()); ++r) {
		const auto separator = IsTableSeparator(rows[r]);
		auto parts = QStringList();
		for (auto c = 0; c != columns; ++c) {
			const auto cell = (c < cells[r].size()) ? cells[r][c] : QString();
			if (separator) {
				const auto left = cell.startsWith(':');
				const auto right = cell.endsWith(':') && cell.size() > 1;
				const auto dashes = widths[c] - (left ? 1 : 0) - (right ? 1 : 0);
				parts.push_back((left ? u":"_q : QString())
					+ QString(std::max(dashes, 1), '-')
					+ (right ? u":"_q : QString()));
			} else {
				parts.push_back(cell.leftJustified(widths[c], ' '));
			}
		}
		result.push_back(u"| "_q + parts.join(u" | "_q) + u" |"_q);
	}
	return result;
}

QString EmptyTableRow(int columns) {
	auto parts = QStringList();
	for (auto c = 0; c != std::max(columns, 1); ++c) {
		parts.push_back(QString());
	}
	return u"| "_q + parts.join(u" | "_q) + u" |"_q;
}

bool IsRuleLine(const QString &line) {
	static const auto regex = QRegularExpression(
		u"^\\s*([-*_])(\\s*\\1){2,}\\s*$"_q);
	return regex.match(line).hasMatch();
}

std::optional<ImageEmbed> FindFileEmbed(const QString &line) {
	static const auto regex = QRegularExpression(
		u"!\\[\\[([^\\]|#]+\\.[A-Za-z0-9]{1,10})(?:\\|[^\\]]*)?\\]\\]"_q);
	if (!line.contains(u"![["_q)) {
		return std::nullopt;
	}
	auto it = regex.globalMatch(line);
	while (it.hasNext()) {
		const auto m = it.next();
		const auto target = m.captured(1).trimmed();
		if (IsImageName(target)
			|| target.endsWith(u".md"_q, Qt::CaseInsensitive)) {
			continue;
		}
		return ImageEmbed{
			.from = int(m.capturedStart()),
			.length = int(m.capturedLength()),
			.target = target,
		};
	}
	return std::nullopt;
}

std::optional<ImageEmbed> FindImageEmbed(const QString &line) {
	static const auto regex = QRegularExpression(
		u"!\\[\\[([^\\]|#]+)(?:#[^\\]|]*)?(?:\\|([^\\]]*))?\\]\\]"
		"|!\\[[^\\]]*\\]\\(<?([^)>]+?)>?(?:\\s+\"[^\"]*\")?\\)"_q);
	if (!line.contains(u"!["_q)) {
		return std::nullopt;
	}
	auto it = regex.globalMatch(line);
	while (it.hasNext()) {
		const auto m = it.next();
		const auto wiki = !m.captured(1).isEmpty();
		auto target = (wiki ? m.captured(1) : m.captured(3)).trimmed();
		if (!wiki) {
			target = QUrl::fromPercentEncoding(target.toUtf8());
		}
		if (!IsImageName(target)) {
			continue;
		}
		return ImageEmbed{
			.from = int(m.capturedStart()),
			.length = int(m.capturedLength()),
			.target = target,
			.width = wiki ? m.captured(2).section('x', 0, 0).toInt() : 0,
		};
	}
	return std::nullopt;
}

QStringList ImageEmbeds(const QString &markdown) {
	auto result = QStringList();
	auto inCode = false;
	for (const auto &line : markdown.split('\n')) {
		const auto trimmed = line.trimmed();
		if (trimmed.startsWith(u"```"_q) || trimmed.startsWith(u"~~~"_q)) {
			inCode = !inCode;
		} else if (!inCode) {
			auto rest = line;
			while (const auto embed = FindImageEmbed(rest)) {
				result.push_back(embed->target);
				rest = rest.mid(embed->from + embed->length);
			}
		}
	}
	return result;
}

std::optional<LineAlignment> FindLineAlignment(const QString &line) {
	static const auto paragraph = QRegularExpression(
		u"^\\s*<(p|div)\\s+align\\s*=\\s*\"?(left|center|right|justify)\"?\\s*>(.*)</\\1>\\s*$"_q,
		QRegularExpression::CaseInsensitiveOption);
	static const auto center = QRegularExpression(
		u"^\\s*<center>(.*)</center>\\s*$"_q,
		QRegularExpression::CaseInsensitiveOption);
	if (!line.contains('<')) {
		return std::nullopt;
	}
	if (const auto m = paragraph.match(line); m.hasMatch()) {
		const auto value = m.captured(2).toLower();
		return LineAlignment{
			.innerFrom = int(m.capturedStart(3)),
			.innerLength = int(m.capturedLength(3)),
			.alignment = (value == u"center"_q)
				? Qt::AlignHCenter
				: (value == u"right"_q)
				? Qt::AlignRight
				: (value == u"justify"_q)
				? Qt::AlignJustify
				: Qt::AlignLeft,
		};
	} else if (const auto m = center.match(line); m.hasMatch()) {
		return LineAlignment{
			.innerFrom = int(m.capturedStart(1)),
			.innerLength = int(m.capturedLength(1)),
			.alignment = Qt::AlignHCenter,
		};
	}
	return std::nullopt;
}

QString SetLineAlignment(const QString &line, Qt::Alignment alignment) {
	auto inner = line;
	if (const auto found = FindLineAlignment(line)) {
		inner = line.mid(found->innerFrom, found->innerLength);
	}
	if (alignment & Qt::AlignHCenter) {
		return u"<p align=\"center\">"_q + inner + u"</p>"_q;
	} else if (alignment & Qt::AlignRight) {
		return u"<p align=\"right\">"_q + inner + u"</p>"_q;
	} else if (alignment & Qt::AlignJustify) {
		return u"<p align=\"justify\">"_q + inner + u"</p>"_q;
	}
	return inner;
}

TextWithEntities MarkdownToTelegram(const QString &markdown) {
	static const auto fence = QRegularExpression(u"^\\s*(```|~~~)\\s*(\\S*)"_q);
	static const auto heading = QRegularExpression(u"^#{1,6}\\s+(.*)$"_q);
	static const auto rule = QRegularExpression(u"^\\s*([-*_])(\\s*\\1){2,}\\s*$"_q);
	static const auto quote = QRegularExpression(u"^\\s*>\\s?(.*)$"_q);
	static const auto check = QRegularExpression(
		u"^(\\s*)[-*+]\\s+\\[([ xX])\\]\\s+(.*)$"_q);
	static const auto bullet = QRegularExpression(u"^(\\s*)[-*+]\\s+(.*)$"_q);
	static const auto comment = QRegularExpression(u"%%.*?%%"_q);

	auto builder = Builder();
	auto lines = markdown;
	lines.replace(comment, QString());
	lines.replace(u"\r\n"_q, u"\n"_q);
	auto inCode = false;
	auto codeStart = 0;
	auto language = QString();
	auto quoteStart = -1;
	const auto closeQuote = [&] {
		if (quoteStart >= 0) {
			const auto end = builder.size() - 1; // without the line break
			builder.add(EntityType::Blockquote, quoteStart, end - quoteStart);
			quoteStart = -1;
		}
	};
	for (auto line : lines.split('\n')) {
		if (!inCode) {
			if (const auto aligned = FindLineAlignment(line)) {
				line = line.mid(aligned->innerFrom, aligned->innerLength);
			}
			auto embedded = false;
			while (const auto embed = FindImageEmbed(line)) {
				line.remove(embed->from, embed->length);
				embedded = true;
			}
			if (embedded && line.trimmed().isEmpty()) {
				continue; // the picture goes as a photo
			}
		}
		if (const auto m = fence.match(line); m.hasMatch()) {
			if (!inCode) {
				closeQuote();
				inCode = true;
				codeStart = builder.size();
				language = m.captured(2);
			} else {
				inCode = false;
				builder.add(
					EntityType::Pre,
					codeStart,
					builder.size() - codeStart - 1,
					language);
			}
			continue;
		} else if (inCode) {
			builder.appendPlain(line + '\n');
			continue;
		}
		const auto quoted = quote.match(line);
		if (!quoted.hasMatch()) {
			closeQuote();
		} else if (quoteStart < 0) {
			quoteStart = builder.size();
		}
		const auto body = quoted.hasMatch() ? quoted.captured(1) : line;
		if (const auto m = heading.match(body); m.hasMatch()) {
			builder.wrap(EntityType::Bold, [&] {
				builder.appendInline(m.captured(1));
			});
		} else if (rule.match(body).hasMatch()) {
			builder.appendPlain(u"———"_q);
		} else if (const auto m = check.match(body); m.hasMatch()) {
			const auto done = (m.captured(2) != u" "_q);
			builder.appendPlain(m.captured(1) + (done ? u"☑ "_q : u"☐ "_q));
			if (done) {
				builder.wrap(EntityType::StrikeOut, [&] {
					builder.appendInline(m.captured(3));
				});
			} else {
				builder.appendInline(m.captured(3));
			}
		} else if (const auto m = bullet.match(body); m.hasMatch()) {
			builder.appendPlain(m.captured(1) + u"• "_q);
			builder.appendInline(m.captured(2));
		} else {
			builder.appendInline(body);
		}
		builder.appendPlain(u"\n"_q);
	}
	closeQuote();
	if (inCode) {
		builder.add(
			EntityType::Pre,
			codeStart,
			builder.size() - codeStart - 1,
			language);
	}
	return builder.finish();
}

} // namespace Xogram::Notes
