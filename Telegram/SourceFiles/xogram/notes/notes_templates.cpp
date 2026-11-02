// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_templates.h"

#include "xogram/notes/notes_settings.h"

#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLocale>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>

namespace Xogram::Notes {
namespace {

constexpr auto kNoteExtension = ".md";

[[nodiscard]] QJsonObject ObsidianConfig(const QString &name) {
	auto file = QFile(QDir(Folder()).filePath(u".obsidian/"_q + name));
	if (!file.open(QIODevice::ReadOnly)) {
		return QJsonObject();
	}
	return QJsonDocument::fromJson(file.readAll()).object();
}

[[nodiscard]] bool HasObsidianConfig(const QString &name) {
	return QFile::exists(QDir(Folder()).filePath(u".obsidian/"_q + name));
}

[[nodiscard]] QString CleanFolder(QString folder) {
	folder = QDir::cleanPath(folder.trimmed());
	while (folder.startsWith('/')) {
		folder.remove(0, 1);
	}
	if (folder == u"."_q) {
		folder = QString();
	}
	return folder;
}

[[nodiscard]] QString WithExtension(QString rel) {
	if (!rel.endsWith(kNoteExtension, Qt::CaseInsensitive)) {
		rel += kNoteExtension;
	}
	return rel;
}

[[nodiscard]] bool Inside(const QString &rel) {
	const auto root = QDir(Folder()).absolutePath();
	const auto path = QDir::cleanPath(QDir(root).absoluteFilePath(rel));
	return path.startsWith(root + '/');
}

[[nodiscard]] QString Read(const QString &rel) {
	auto file = QFile(QDir(Folder()).filePath(rel));
	return file.open(QIODevice::ReadOnly)
		? QString::fromUtf8(file.readAll())
		: QString();
}

bool Write(const QString &rel, const QString &text) {
	const auto path = QDir(Folder()).filePath(rel);
	QDir().mkpath(QFileInfo(path).absolutePath());
	auto file = QSaveFile(path);
	if (!file.open(QIODevice::WriteOnly)) {
		return false;
	}
	file.write(text.toUtf8());
	return file.commit();
}

[[nodiscard]] bool Russian() {
	return QLocale::system().language() == QLocale::Russian;
}

[[nodiscard]] QString DefaultDaily() {
	return Russian()
		? u"# {{date:dddd, D MMMM YYYY}}\n\n## Задачи\n- [ ] \n\n## Заметки\n\n"_q
		: u"# {{date:dddd, D MMMM YYYY}}\n\n## Tasks\n- [ ] \n\n## Notes\n\n"_q;
}

[[nodiscard]] QString DefaultMeeting() {
	return Russian()
		? u"# {{title}}\n\n**Дата:** {{date}} {{time}}\n**Участники:** \n\n## Повестка\n- \n\n## Решения\n- \n\n## Задачи\n- [ ] \n"_q
		: u"# {{title}}\n\n**Date:** {{date}} {{time}}\n**People:** \n\n## Agenda\n- \n\n## Decisions\n- \n\n## Action items\n- [ ] \n"_q;
}

} // namespace

QString FormatMoment(const QDateTime &when, const QString &format) {
	const auto locale = QLocale::system();
	const auto date = when.date();
	const auto time = when.time();
	const auto two = [](int value) {
		return QString::number(value).rightJustified(2, '0');
	};
	const auto ordinal = [](int day) {
		if (QLocale::system().language() == QLocale::Russian) {
			return QString::number(day) + '-' + u"е"_q;
		}
		const auto rest = day % 100;
		const auto suffix = (rest >= 11 && rest <= 13)
			? u"th"_q
			: (day % 10 == 1)
			? u"st"_q
			: (day % 10 == 2)
			? u"nd"_q
			: (day % 10 == 3)
			? u"rd"_q
			: u"th"_q;
		return QString::number(day) + suffix;
	};
	// Longest tokens first, as moment.js reads them.
	struct Token {
		const char *text;
		Fn<QString()> value;
	};
	const auto tokens = std::vector<Token>{
		{ "YYYY", [&] { return QString::number(date.year()); } },
		{ "MMMM", [&] {
			// "2 ноября", but "Ноябрь 2026": with a day the month is declined.
			return format.contains('D')
				? locale.monthName(date.month(), QLocale::LongFormat)
				: locale.standaloneMonthName(date.month(), QLocale::LongFormat);
		} },
		{ "dddd", [&] {
			return locale.dayName(date.dayOfWeek(), QLocale::LongFormat);
		} },
		{ "MMM", [&] {
			return locale.monthName(date.month(), QLocale::ShortFormat);
		} },
		{ "ddd", [&] {
			return locale.dayName(date.dayOfWeek(), QLocale::ShortFormat);
		} },
		{ "YY", [&] { return two(date.year() % 100); } },
		{ "MM", [&] { return two(date.month()); } },
		{ "DD", [&] { return two(date.day()); } },
		{ "Do", [&] { return ordinal(date.day()); } },
		{ "dd", [&] {
			return locale.dayName(date.dayOfWeek(), QLocale::NarrowFormat);
		} },
		{ "HH", [&] { return two(time.hour()); } },
		{ "hh", [&] { return two((time.hour() + 11) % 12 + 1); } },
		{ "mm", [&] { return two(time.minute()); } },
		{ "ss", [&] { return two(time.second()); } },
		{ "ww", [&] { return two(date.weekNumber()); } },
		{ "M", [&] { return QString::number(date.month()); } },
		{ "D", [&] { return QString::number(date.day()); } },
		{ "d", [&] { return QString::number(date.dayOfWeek() % 7); } },
		{ "H", [&] { return QString::number(time.hour()); } },
		{ "h", [&] { return QString::number((time.hour() + 11) % 12 + 1); } },
		{ "m", [&] { return QString::number(time.minute()); } },
		{ "s", [&] { return QString::number(time.second()); } },
		{ "w", [&] { return QString::number(date.weekNumber()); } },
		{ "A", [&] { return (time.hour() < 12) ? u"AM"_q : u"PM"_q; } },
		{ "a", [&] { return (time.hour() < 12) ? u"am"_q : u"pm"_q; } },
	};
	auto result = QString();
	for (auto i = 0; i < format.size();) {
		if (format[i] == '[') {
			const auto end = format.indexOf(']', i + 1);
			if (end > i) {
				result += format.mid(i + 1, end - i - 1);
				i = end + 1;
				continue;
			}
		}
		auto matched = false;
		for (const auto &token : tokens) {
			const auto text = QLatin1String(token.text);
			if (format.mid(i, text.size()) == text) {
				result += token.value();
				i += text.size();
				matched = true;
				break;
			}
		}
		if (!matched) {
			result += format[i++];
		}
	}
	return result;
}

QString ApplyTemplate(
		const QString &text,
		const QString &title,
		const QDateTime &now) {
	static const auto regex = QRegularExpression(
		u"\\{\\{\\s*(title|date|time)\\s*(?::([^}]*))?\\}\\}"_q,
		QRegularExpression::CaseInsensitiveOption);
	auto result = QString();
	auto position = 0;
	auto it = regex.globalMatch(text);
	while (it.hasNext()) {
		const auto m = it.next();
		result += text.mid(position, m.capturedStart() - position);
		position = m.capturedEnd();
		const auto name = m.captured(1).toLower();
		const auto format = m.captured(2).trimmed();
		if (name == u"title"_q) {
			result += title;
		} else if (name == u"date"_q) {
			result += FormatMoment(
				now,
				format.isEmpty() ? u"YYYY-MM-DD"_q : format);
		} else {
			result += FormatMoment(
				now,
				format.isEmpty() ? u"HH:mm"_q : format);
		}
	}
	result += text.mid(position);
	return result;
}

QString TemplatesFolder() {
	const auto folder = ObsidianConfig(u"templates.json"_q)
		.value(u"folder"_q).toString();
	const auto clean = CleanFolder(folder);
	return clean.isEmpty() ? u"Templates"_q : clean;
}

QStringList Templates() {
	const auto folder = TemplatesFolder();
	const auto root = QDir(Folder());
	const auto absolute = root.filePath(folder);
	auto result = QStringList();
	auto it = QDirIterator(
		absolute,
		{ u"*.md"_q },
		QDir::Files,
		QDirIterator::Subdirectories);
	while (it.hasNext()) {
		result.push_back(root.relativeFilePath(it.next()));
	}
	result.sort(Qt::CaseInsensitive);
	return result;
}

QStringList CreateExampleTemplates() {
	const auto folder = TemplatesFolder();
	auto result = QStringList();
	const auto daily = Russian() ? u"Ежедневная"_q : u"Daily"_q;
	const auto meeting = Russian() ? u"Встреча"_q : u"Meeting"_q;
	for (const auto &[name, text] : {
			std::pair{ daily, DefaultDaily() },
			std::pair{ meeting, DefaultMeeting() } }) {
		const auto rel = folder + '/' + name + kNoteExtension;
		if (Inside(rel)
			&& !QFile::exists(QDir(Folder()).filePath(rel))
			&& Write(rel, text)) {
			result.push_back(rel);
		}
	}
	return result;
}

QString EnsureDailyNote(QDate date) {
	const auto config = ObsidianConfig(u"daily-notes.json"_q);
	const auto folder = HasObsidianConfig(u"daily-notes.json"_q)
		? CleanFolder(config.value(u"folder"_q).toString())
		: (Russian() ? u"Дневник"_q : u"Daily"_q);
	auto format = config.value(u"format"_q).toString().trimmed();
	if (format.isEmpty()) {
		format = u"YYYY-MM-DD"_q;
	}
	const auto now = QDateTime(date, QTime::currentTime());
	const auto name = FormatMoment(now, format);
	const auto rel = WithExtension(folder.isEmpty()
		? name
		: (folder + '/' + name));
	if (!Inside(rel)) {
		return QString();
	}
	if (QFile::exists(QDir(Folder()).filePath(rel))) {
		return rel;
	}
	auto text = DefaultDaily();
	const auto templ = CleanFolder(config.value(u"template"_q).toString());
	if (!templ.isEmpty() && Inside(WithExtension(templ))) {
		const auto custom = Read(WithExtension(templ));
		if (!custom.isEmpty()) {
			text = custom;
		}
	}
	const auto title = name.section('/', -1);
	return Write(rel, ApplyTemplate(text, title, now)) ? rel : QString();
}

} // namespace Xogram::Notes
