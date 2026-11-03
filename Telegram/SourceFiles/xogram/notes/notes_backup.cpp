// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_backup.h"

#include "xogram/ui/xogram_cards.h"
#include "styles/style_xogram_cards.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "base/unixtime.h"
#include "base/zlib_help.h"
#include "data/data_document.h"
#include "data/data_file_origin.h"
#include "data/data_media_types.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/boxes/confirm_box.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/password_input.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"
#include "xogram/notes/notes_crypt.h"
#include "xogram/notes/notes_settings.h"
#include "styles/style_boxes.h"
#include "styles/style_chat_helpers.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"

#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>

namespace Xogram::Notes {
namespace {

constexpr auto kManifest = "xogram-backup.json";
constexpr auto kMaxFile = 100 * 1024 * 1024;
constexpr auto kSealMagic = "XONOTES1";

[[nodiscard]] bool IsBackupName(const QString &name) {
	return name.startsWith(u"xogram-notes-"_q)
		&& (name.endsWith(u".zip"_q) || name.endsWith(u".xonotes"_q));
}

[[nodiscard]] QString TmpDir() {
	const auto result = cWorkingDir() + u"xogram/tmp"_q;
	QDir().mkpath(result);
	return result;
}

struct Built {
	QByteArray data;
	int files = 0;
	int skipped = 0;
};

// What a backup would hold, for the box to show before it is made.
struct Census {
	int notes = 0;
	int pictures = 0;
	int other = 0;
	qint64 bytes = 0;
	qint64 historyBytes = 0;
	int versions = 0;
};

[[nodiscard]] Census CountFolder(const QString &root) {
	auto result = Census();
	const auto base = QDir(root);
	auto it = QDirIterator(
		root,
		QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot,
		QDirIterator::Subdirectories);
	while (it.hasNext()) {
		const auto path = it.next();
		const auto rel = base.relativeFilePath(path);
		const auto size = QFileInfo(path).size();
		if (rel.startsWith(u".git/"_q)
			|| rel.startsWith(u".trash/"_q)
			|| rel.startsWith(u".xogram/replaced/"_q)
			|| size > kMaxFile) {
			continue;
		} else if (rel.startsWith(u".xogram/history/"_q)) {
			result.historyBytes += size;
			++result.versions;
			continue;
		}
		result.bytes += size;
		const auto lower = rel.toLower();
		if (lower.endsWith(u".md"_q) || lower.endsWith(u".canvas"_q)) {
			++result.notes;
		} else if (lower.endsWith(u".png"_q)
			|| lower.endsWith(u".jpg"_q)
			|| lower.endsWith(u".jpeg"_q)
			|| lower.endsWith(u".webp"_q)
			|| lower.endsWith(u".gif"_q)) {
			++result.pictures;
		} else if (!rel.startsWith('.')) {
			++result.other;
		}
	}
	return result;
}

[[nodiscard]] QString Megabytes(qint64 bytes) {
	return (bytes < 1024 * 1024)
		? u"%1 KB"_q.arg(std::max((bytes + 1023) / 1024, qint64(1)))
		: u"%1 MB"_q.arg(bytes / (1024. * 1024.), 0, 'f', 1);
}

[[nodiscard]] Built BuildZip(const QString &root, bool history) {
	auto result = Built();
	auto zip = zlib::FileToWrite();
	auto files = QJsonObject();
	const auto base = QDir(root);
	auto it = QDirIterator(
		root,
		QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot,
		QDirIterator::Subdirectories);
	const auto add = [&](const QString &name, const QByteArray &content) {
		auto info = zip_fileinfo();
		memset(&info, 0, sizeof(info));
		zip.openNewFile(
			name.toUtf8().constData(),
			&info,
			nullptr,
			0,
			nullptr,
			0,
			nullptr,
			Z_DEFLATED,
			Z_DEFAULT_COMPRESSION);
		zip.writeInFile(content.constData(), content.size());
		zip.closeFile();
	};
	while (it.hasNext()) {
		const auto path = it.next();
		const auto rel = base.relativeFilePath(path);
		if (rel.startsWith(u".git/"_q)
			|| rel.startsWith(u".trash/"_q)
			|| rel.startsWith(u".xogram/replaced/"_q)
			|| (!history && rel.startsWith(u".xogram/history/"_q))) {
			continue;
		}
		const auto info = QFileInfo(path);
		if (info.size() > kMaxFile) {
			++result.skipped;
			continue;
		}
		auto file = QFile(path);
		if (!file.open(QIODevice::ReadOnly)) {
			++result.skipped;
			continue;
		}
		add(rel, file.readAll());
		files.insert(rel, double(info.lastModified().toMSecsSinceEpoch()));
		++result.files;
	}
	add(QString::fromLatin1(kManifest), QJsonDocument(QJsonObject{
		{ u"version"_q, 1 },
		{ u"created"_q, double(QDateTime::currentMSecsSinceEpoch()) },
		{ u"files"_q, files },
	}).toJson(QJsonDocument::Compact));
	zip.close();
	if (zip.error() == ZIP_OK) {
		result.data = zip.result();
	}
	return result;
}

void Send(
		not_null<Window::SessionController*> controller,
		const QString &path,
		const QString &caption) {
	const auto session = &controller->session();
	auto list = Storage::PrepareMediaList(
		QStringList{ path },
		st::sendMediaPreviewSize,
		session->premium());
	if (list.error != Ui::PreparedList::Error::None || list.files.empty()) {
		controller->showToast(u"Could not prepare the backup file."_q);
		return;
	}
	list.files.front().caption = TextWithTags{ caption };
	const auto history = session->data().history(session->userPeerId());
	session->api().sendFiles(
		std::move(list),
		SendMediaType::File,
		nullptr,
		Api::SendAction(history, Api::SendOptions()));
}

void Backup(
		not_null<Window::SessionController*> controller,
		bool history,
		QString password) {
	const auto root = Folder();
	const auto weak = base::make_weak(controller.get());
	controller->showToast(u"Packing the notes…"_q);
	crl::async([=] {
		auto built = BuildZip(root, history);
		auto data = built.data;
		if (!data.isEmpty() && !password.isEmpty()) {
			const auto sealed = EncryptBytes(data, password);
			data = sealed.isEmpty()
				? QByteArray()
				: (QByteArray(kSealMagic) + sealed);
		}
		crl::on_main([=] {
			const auto strong = weak.get();
			if (!strong) {
				return;
			}
			if (data.isEmpty()) {
				strong->showToast(u"Could not pack the notes."_q);
				return;
			}
			// Old packs went out long ago.
			for (const auto &old : QDir(TmpDir()).entryInfoList(
					{ u"xogram-notes-*"_q },
					QDir::Files)) {
				if (old.lastModified().secsTo(QDateTime::currentDateTime())
					> 24 * 3600) {
					QFile::remove(old.absoluteFilePath());
				}
			}
			const auto now = QDateTime::currentDateTime();
			const auto name = u"xogram-notes-"_q
				+ now.toString(u"yyyy-MM-dd-HHmm"_q)
				+ (password.isEmpty() ? u".zip"_q : u".xonotes"_q);
			const auto path = QDir(TmpDir()).filePath(name);
			auto file = QSaveFile(path);
			if (!file.open(QIODevice::WriteOnly)
				|| file.write(data) != data.size()
				|| !file.commit()) {
				strong->showToast(u"Could not write the backup."_q);
				return;
			}
			auto caption = u"📓 xogram notes · %1 · %2 files"_q.arg(
				now.toString(u"yyyy-MM-dd HH:mm"_q),
				QString::number(built.files));
			if (!password.isEmpty()) {
				caption += u" · 🔒"_q;
			}
			caption += u"\n#xogram_notes_backup"_q;
			Send(strong, path, caption);
			strong->showToast(built.skipped
				? u"Sending the backup to Saved Messages (%1 files over "
					"100 MB left out)."_q.arg(built.skipped)
				: u"Sending the backup to Saved Messages."_q);
		});
	});
}

struct Restored {
	int added = 0;
	int updated = 0;
	int kept = 0;
	int same = 0;
	QString error;
};

[[nodiscard]] QString CurrentName(zlib::FileToRead &zip) {
	auto info = unz_file_info();
	char name[2048] = { 0 };
	if (zip.getCurrentFileInfo(
			&info,
			name,
			sizeof(name) - 1,
			nullptr,
			0,
			nullptr,
			0) != UNZ_OK) {
		return QString();
	}
	return QString::fromUtf8(name);
}

[[nodiscard]] Restored RestoreZip(const QByteArray &data, const QString &root) {
	auto result = Restored();
	auto zip = zlib::FileToRead(data);
	if (zip.locateFile(kManifest, zlib::kCaseSensitive) != UNZ_OK) {
		result.error = u"This file is not a notes backup."_q;
		return result;
	}
	const auto manifest = QJsonDocument::fromJson(
		zip.readCurrentFileContent(kMaxFile)).object();
	const auto times = manifest.value(u"files"_q).toObject();
	const auto stamp = QDateTime::currentDateTime().toString(
		u"yyyyMMdd-HHmmss"_q);
	const auto base = QDir(root);
	const auto rootPath = base.absolutePath();
	for (auto status = zip.goToFirstFile();
			status == UNZ_OK;
			status = zip.goToNextFile()) {
		const auto name = CurrentName(zip);
		if (name.isEmpty()
			|| name.endsWith('/')
			|| name == QString::fromLatin1(kManifest)) {
			continue;
		}
		const auto rel = QDir::cleanPath(name);
		const auto path = QDir::cleanPath(base.absoluteFilePath(rel));
		if (!path.startsWith(rootPath + '/') || rel.startsWith(u".."_q)) {
			continue; // never outside the notes folder
		}
		const auto content = zip.readCurrentFileContent(kMaxFile);
		if (zip.error() != UNZ_OK) {
			result.error = u"The backup file is damaged."_q;
			return result;
		}
		const auto local = QFileInfo(path);
		if (local.exists()) {
			auto file = QFile(path);
			if (file.open(QIODevice::ReadOnly) && file.readAll() == content) {
				++result.same;
				continue;
			}
			const auto theirs = qint64(times.value(rel).toDouble());
			const auto mine = local.lastModified().toMSecsSinceEpoch();
			if (theirs <= mine) {
				++result.kept;
				continue;
			}
			const auto aside = base.filePath(
				u".xogram/replaced/"_q + stamp + '/' + rel);
			QDir().mkpath(QFileInfo(aside).absolutePath());
			QFile::copy(path, aside);
			++result.updated;
		} else {
			++result.added;
		}
		QDir().mkpath(QFileInfo(path).absolutePath());
		auto out = QSaveFile(path);
		if (out.open(QIODevice::WriteOnly)) {
			out.write(content);
			if (out.commit()) {
				const auto theirs = times.value(rel).toDouble();
				if (theirs > 0) {
					auto touch = QFile(path);
					if (touch.open(QIODevice::ReadWrite)) {
						touch.setFileTime(
							QDateTime::fromMSecsSinceEpoch(qint64(theirs)),
							QFileDevice::FileModificationTime);
					}
				}
			}
		}
	}
	return result;
}

void Apply(
		not_null<Window::SessionController*> controller,
		QByteArray data) {
	const auto root = Folder();
	const auto weak = base::make_weak(controller.get());
	crl::async([=] {
		const auto result = RestoreZip(data, root);
		crl::on_main([=] {
			NotifyFolderChanged();
			if (const auto strong = weak.get()) {
				strong->showToast(!result.error.isEmpty()
					? result.error
					: u"Restored: %1 new, %2 updated, %3 newer here kept, %4 the "
						"same."_q.arg(result.added)
						.arg(result.updated)
						.arg(result.kept)
						.arg(result.same));
			}
		});
	});
}

void Unpack(
		not_null<Window::SessionController*> controller,
		const QString &path) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		controller->showToast(u"Could not read the backup."_q);
		return;
	}
	const auto data = file.readAll();
	if (!data.startsWith(kSealMagic)) {
		Apply(controller, data);
		return;
	}
	const auto sealed = data.mid(int(strlen(kSealMagic)));
	const auto weak = base::make_weak(controller.get());
	controller->show(Box(
		UnlockBox,
		u"Backup password"_q,
		QString(),
		[=](QString password) {
			const auto opened = DecryptBytes(sealed, password);
			if (!opened) {
				return false;
			}
			if (const auto strong = weak.get()) {
				Apply(strong, *opened);
			}
			return true;
		}));
}

void Download(
		not_null<Window::SessionController*> controller,
		not_null<DocumentData*> document,
		FullMsgId itemId) {
	const auto local = document->filepath(true);
	if (!local.isEmpty()) {
		Unpack(controller, local);
		return;
	}
	const auto path = QDir(TmpDir()).filePath(u"restore-"_q
		+ QString::number(document->id));
	QFile::remove(path);
	controller->showToast(u"Downloading the backup…"_q);
	document->save(Data::FileOriginMessage(itemId), path);
	const auto weak = base::make_weak(controller.get());
	const auto lifetime = std::make_shared<rpl::lifetime>();
	const auto check = [=] {
		if (document->loading()
			|| QFileInfo(path).size() != document->size) {
			return;
		}
		lifetime->destroy();
		if (const auto strong = weak.get()) {
			Unpack(strong, path);
		}
	};
	document->session().downloaderTaskFinished(
	) | rpl::on_next(check, *lifetime);
	crl::on_main(check);
}

} // namespace


void ShowBackupBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Back up notes to Telegram"_q));
		box->setWidth(st::boxWideWidth);
		const auto census = CountFolder(Folder());
		const auto summary = box->verticalLayout()->add(
			object_ptr<Xogram::Cards::CardList>(box->verticalLayout()));
		Ui::AddDividerText(
			box->verticalLayout(),
			rpl::single(u"The whole notes folder goes to Saved Messages as "
				"one file. On another computer: open it there, right click → "
				"\"Restore notes from this backup\". Without a password "
				"anyone who gets the file can read it."_q));
		Ui::AddSkip(box->verticalLayout());
		const auto history = box->addRow(object_ptr<Ui::Checkbox>(
			box,
			u"Include the version history (%1 versions, %2)"_q.arg(
				census.versions).arg(Megabytes(census.historyBytes)),
			false,
			st::defaultBoxCheckbox));
		const auto showSummary = [=](bool withHistory) {
			auto parts = QStringList{
				u"%1 notes"_q.arg(census.notes),
				u"%1 pictures"_q.arg(census.pictures),
			};
			if (census.other) {
				parts.push_back(u"%1 other files"_q.arg(census.other));
			}
			auto badges = std::vector<Xogram::Cards::Badge>();
			if (withHistory) {
				badges.push_back({
					u"+ history"_q,
					Xogram::Cards::BadgeKind::Accent,
				});
			}
			summary->setCards({ Xogram::Cards::Card{
				.id = u"backup"_q,
				.title = u"About %1 before packing"_q.arg(Megabytes(
					census.bytes + (withHistory ? census.historyBytes : 0))),
				.subtitle = parts.join(u" · "_q),
				.description = QDir::toNativeSeparators(Folder()),
				.badges = std::move(badges),
				.preview = Xogram::Cards::LetterTile(
					u"backup"_q,
					u"⇪"_q,
					st::xoCardAvatar),
				.descriptionLines = 1,
			} });
		};
		showSummary(false);
		history->checkedChanges() | rpl::on_next(
			showSummary,
			history->lifetime());
		Ui::AddSkip(box->verticalLayout());
		const auto password = AddPasswordField(
			box,
			u"Password (optional)"_q);
		const auto weak = base::make_weak(controller.get());
		box->addButton(rpl::single(u"Back up"_q), [=] {
			const auto value = password->getLastText();
			const auto withHistory = history->checked();
			box->closeBox();
			if (const auto strong = weak.get()) {
				Backup(strong, withHistory, value);
			}
		});
		box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
	}));
}

void FillBackupMessageMenu(
		not_null<Ui::PopupMenu*> menu,
		not_null<HistoryItem*> item,
		not_null<Window::SessionController*> controller) {
	const auto media = item->media();
	const auto document = media ? media->document() : nullptr;
	if (!document || !IsBackupName(document->filename())) {
		return;
	}
	const auto weak = base::make_weak(controller.get());
	const auto itemId = item->fullId();
	menu->addAction(u"Restore notes from this backup"_q, [=] {
		const auto strong = weak.get();
		if (!strong) {
			return;
		}
		strong->show(Ui::MakeConfirmBox({
			.text = u"Restore the notes from this backup? New files are "
				"added. A file changed in both places keeps the newer copy; "
				"replaced files are saved in .xogram/replaced."_q,
			.confirmed = [=](Fn<void()> close) {
				close();
				if (const auto strong = weak.get()) {
					Download(strong, document, itemId);
				}
			},
			.confirmText = u"Restore"_q,
		}));
	}, &st::menuIconRestore);
}

} // namespace Xogram::Notes
