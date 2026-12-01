// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_history.h"

#include "xogram/ui/xogram_cards.h"
#include "styles/style_xogram_cards.h"

#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/text/text_utilities.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/scroll_area.h"
#include "ui/wrap/vertical_layout.h"
#include "xogram/notes/notes_settings.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"

#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFileInfo>
#include <QtCore/QLocale>
#include <QtCore/QSaveFile>

namespace Xogram::Notes {
namespace {

constexpr auto kKeep = 120;
constexpr auto kInterval = 10 * 60; // seconds between versions while editing
constexpr auto kStampFormat = "yyyyMMdd-HHmmss";

[[nodiscard]] QString HistoryDir(const QString &rel) {
	return QDir(Folder()).filePath(u".xogram/history/"_q + rel);
}

[[nodiscard]] QString Read(const QString &path) {
	auto file = QFile(path);
	return file.open(QIODevice::ReadOnly)
		? QString::fromUtf8(file.readAll())
		: QString();
}

[[nodiscard]] QString Ago(const QDateTime &when) {
	const auto now = QDateTime::currentDateTime();
	const auto date = when.date();
	const auto time = when.time().toString(u"HH:mm"_q);
	if (date == now.date()) {
		const auto minutes = when.secsTo(now) / 60;
		if (minutes < 1) {
			return u"just now · "_q + when.time().toString(u"HH:mm:ss"_q);
		} else if (minutes < 60) {
			return u"%1 min ago · "_q.arg(minutes) + time;
		}
		return u"today "_q + time;
	} else if (date == now.date().addDays(-1)) {
		return u"yesterday "_q + time;
	}
	return QLocale::system().toString(
		date,
		(date.year() == now.date().year()) ? u"d MMM"_q : u"d MMM yyyy"_q)
		+ ' ' + time;
}

[[nodiscard]] QString Difference(const QString &from, const QString &to) {
	const auto a = from.split('\n');
	const auto b = to.split('\n');
	auto counts = base::flat_map<QString, int>();
	for (const auto &line : a) {
		++counts[line];
	}
	auto added = 0;
	for (const auto &line : b) {
		auto &count = counts[line];
		if (count > 0) {
			--count;
		} else {
			++added;
		}
	}
	auto removed = 0;
	for (const auto &[line, count] : counts) {
		removed += count;
	}
	if (!added && !removed) {
		return u"same as now"_q;
	}
	// What restoring it would do: lines that come back, lines that go.
	auto parts = QStringList();
	if (removed) {
		parts.push_back(u"+%1"_q.arg(removed));
	}
	if (added) {
		parts.push_back(u"−%1"_q.arg(added));
	}
	return parts.join(' ') + u" lines"_q;
}

void PreviewBox(
		not_null<Ui::GenericBox*> box,
		NoteVersion version,
		Fn<void(QString)> restore,
		Fn<void()> closeList) {
	box->setTitle(rpl::single(Ago(version.when)));
	box->setWidth(st::boxWideWidth);
	const auto text = ReadNoteVersion(version);
	const auto shown = (text.size() > 20000)
		? (text.left(20000) + u"\n…"_q)
		: text;
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		rpl::single(TextWithEntities{
			shown,
			{ EntityInText(EntityType::Pre, 0, shown.size()) },
		}),
		st::boxLabel));
	box->addButton(rpl::single(u"Restore"_q), [=] {
		restore(text);
		box->closeBox();
		closeList();
	});
	box->addButton(rpl::single(u"Back"_q), [=] { box->closeBox(); });
}

} // namespace

void SnapshotNote(const QString &rel, const QString &text, bool throttled) {
	if (rel.isEmpty() || !rel.endsWith(u".md"_q, Qt::CaseInsensitive)) {
		return; // never a plain copy of an encrypted note
	}
	const auto versions = NoteVersions(rel);
	const auto now = QDateTime::currentDateTime();
	if (!versions.empty()) {
		const auto &last = versions.front();
		if (throttled && last.when.secsTo(now) < kInterval) {
			return;
		}
		if (last.size == text.toUtf8().size()
			&& ReadNoteVersion(last) == text) {
			return;
		}
	} else if (text.trimmed().isEmpty()) {
		return; // a new empty note has no story yet
	}
	const auto dir = HistoryDir(rel);
	QDir().mkpath(dir);
	auto file = QSaveFile(QDir(dir).filePath(
		now.toString(QString::fromLatin1(kStampFormat)) + u".md"_q));
	if (file.open(QIODevice::WriteOnly)) {
		file.write(text.toUtf8());
		file.commit();
	}
	for (auto i = kKeep; i < int(versions.size()); ++i) {
		QFile::remove(versions[i].path);
	}
}

void MoveNoteHistory(const QString &from, const QString &to) {
	const auto source = HistoryDir(from);
	if (!QDir(source).exists()) {
		return;
	}
	const auto target = HistoryDir(to);
	QDir().mkpath(QFileInfo(target).absolutePath());
	QDir().rename(source, target);
}

void DeleteNoteHistory(const QString &rel) {
	QDir(HistoryDir(rel)).removeRecursively();
}

std::vector<NoteVersion> NoteVersions(const QString &rel) {
	auto result = std::vector<NoteVersion>();
	const auto dir = QDir(HistoryDir(rel));
	for (const auto &info : dir.entryInfoList(
			{ u"*.md"_q },
			QDir::Files,
			QDir::Name | QDir::Reversed)) {
		const auto when = QDateTime::fromString(
			info.completeBaseName(),
			QString::fromLatin1(kStampFormat));
		if (when.isValid()) {
			result.push_back({
				.path = info.absoluteFilePath(),
				.when = when,
				.size = info.size(),
			});
		}
	}
	return result;
}

QString ReadNoteVersion(const NoteVersion &version) {
	return Read(version.path);
}

void VersionsBox(
		not_null<Ui::GenericBox*> box,
		QString rel,
		QString current,
		Fn<void(QString text)> restore) {
	box->setTitle(rpl::single(u"Version history"_q));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();
	const auto versions = NoteVersions(rel);
	Ui::AddDividerText(
		content,
		rpl::single(versions.empty()
			? u"No versions yet: they are kept when a note is opened, every "
				"ten minutes of editing and when you leave it."_q
			: u"Click a version to see it and restore it. Restoring can be "
				"undone with Ctrl+Z."_q));
	const auto weak = base::make_weak(box.get());
	const auto now = current.split('\n');
	auto nowSet = base::flat_set<QString>();
	nowSet.reserve(now.size());
	for (const auto &line : now) {
		nowSet.emplace(line);
	}
	auto cards = std::vector<Xogram::Cards::Card>();
	cards.reserve(versions.size());
	for (auto i = 0; i != int(versions.size()); ++i) {
		const auto &version = versions[i];
		const auto text = ReadNoteVersion(version);
		// What tells this version apart from the note: its own lines, or
		// the lines it has not yet.
		const auto mine = text.split('\n');
		auto mineSet = base::flat_set<QString>();
		mineSet.reserve(mine.size());
		for (const auto &line : mine) {
			mineSet.emplace(line);
		}
		const auto collect = [](
				const QStringList &from,
				const base::flat_set<QString> &other) {
			auto result = QStringList();
			for (const auto &line : from) {
				const auto trimmed = line.trimmed();
				if (trimmed.isEmpty()
					|| trimmed == u"---"_q
					|| other.contains(line)) {
					continue;
				}
				result.push_back(trimmed);
				if (result.size() == 2) {
					break;
				}
			}
			return result;
		};
		auto preview = collect(mine, nowSet).join(u" · "_q);
		if (preview.isEmpty()) {
			const auto missing = collect(now, mineSet);
			if (!missing.isEmpty()) {
				preview = u"Without: "_q + missing.join(u" · "_q);
			}
		}
		if (preview.isEmpty()) {
			preview = collect(mine, {}).join(u" · "_q);
		}
		cards.push_back({
			.id = QString::number(i),
			.title = Ago(version.when),
			.subtitle = Difference(text, current),
			.description = preview,
			.preview = Xogram::Cards::LetterTile(
				version.when.toString(Qt::ISODate),
				u"⟲"_q,
				st::xoCardAvatar),
		});
	}
	const auto list = content->add(object_ptr<Xogram::Cards::CardList>(content));
	list->setCards(std::move(cards));
	list->clicks() | rpl::on_next([=](QString id) {
		const auto version = versions[id.toInt()];
		box->uiShow()->showBox(Box(
			PreviewBox,
			version,
			restore,
			[=] {
				if (const auto strong = weak.get()) {
					strong->closeBox();
				}
			}));
	}, list->lifetime());
	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
}

} // namespace Xogram::Notes
