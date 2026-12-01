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
#include "settings.h"
#include "data/data_user.h"
#include "data/data_histories.h"
#include "base/timer.h"
#include "base/random.h"
#include "base/call_delayed.h"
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

#include <QtCore/QCryptographicHash>
#include <QtCore/QSysInfo>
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



namespace {

constexpr auto kSyncTag = "#xogram_notes_sync";
constexpr auto kSyncEach = crl::time(2 * 60 * 1000);
constexpr auto kSyncFirst = crl::time(20 * 1000);
constexpr auto kSyncCleanupDelay = crl::time(60 * 1000);

struct SyncState {
	bool loaded = false;
	bool enabled = false;
	QString device;
	TimeId applied = 0; // the newest pack already in the folder
	QString fingerprint; // the folder when last packed or merged
	bool busy = false;
	base::weak_ptr<Window::SessionController> controller;
	std::unique_ptr<base::Timer> timer;
};

[[nodiscard]] QString SyncPath() {
	return cWorkingDir() + u"xogram/notes_sync.json"_q;
}

[[nodiscard]] SyncState &Sync() {
	static auto result = SyncState();
	if (!result.loaded) {
		result.loaded = true;
		auto file = QFile(SyncPath());
		if (file.open(QIODevice::ReadOnly)) {
			const auto o = QJsonDocument::fromJson(file.readAll()).object();
			result.enabled = o.value(u"enabled"_q).toBool();
			result.device = o.value(u"device"_q).toString();
			result.applied = TimeId(o.value(u"applied"_q).toDouble());
			result.fingerprint = o.value(u"fingerprint"_q).toString();
		}
		if (result.device.isEmpty()) {
			result.device = QString::number(
				base::RandomValue<uint32>(),
				16);
		}
	}
	return result;
}

void SaveSync() {
	const auto &s = Sync();
	QDir().mkpath(cWorkingDir() + u"xogram"_q);
	auto file = QSaveFile(SyncPath());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(QJsonObject{
			{ u"enabled"_q, s.enabled },
			{ u"device"_q, s.device },
			{ u"applied"_q, double(s.applied) },
			{ u"fingerprint"_q, s.fingerprint },
		}).toJson());
		file.commit();
	}
}

// Sizes and times of the notes, to see that something changed.
[[nodiscard]] QString Fingerprint(const QString &root) {
	auto hash = QCryptographicHash(QCryptographicHash::Sha1);
	const auto base = QDir(root);
	auto it = QDirIterator(
		root,
		QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot,
		QDirIterator::Subdirectories);
	auto entries = QStringList();
	while (it.hasNext()) {
		const auto path = it.next();
		const auto rel = base.relativeFilePath(path);
		if (rel.startsWith(u".xogram/"_q)
			|| rel.startsWith(u".git/"_q)
			|| rel.startsWith(u".trash/"_q)) {
			continue;
		}
		const auto info = QFileInfo(path);
		entries.push_back(u"%1|%2|%3"_q.arg(rel).arg(info.size()).arg(
			info.lastModified().toSecsSinceEpoch()));
	}
	entries.sort();
	hash.addData(entries.join('\n').toUtf8());
	return QString::fromLatin1(hash.result().toHex());
}

struct SyncPack {
	FullMsgId id;
	TimeId date = 0;
	QString device;
	DocumentData *document = nullptr;
};

void FindPacks(
		not_null<Main::Session*> session,
		Fn<void(std::vector<SyncPack>)> done) {
	const auto peer = session->user();
	using Flag = MTPmessages_Search::Flag;
	session->api().request(MTPmessages_Search(
		MTP_flags(Flag()),
		peer->input(),
		MTP_string(QString::fromLatin1(kSyncTag)),
		MTP_inputPeerEmpty(),
		MTP_inputPeerEmpty(),
		MTPVector<MTPReaction>(),
		MTP_int(0), // top_msg_id
		MTP_inputMessagesFilterDocument(),
		MTP_int(0), // min_date
		MTP_int(0), // max_date
		MTP_int(0), // offset_id
		MTP_int(0), // add_offset
		MTP_int(20),
		MTP_int(0), // max_id
		MTP_int(0), // min_id
		MTP_long(0) // hash
	)).done([=](const MTPmessages_Messages &result) {
		auto packs = std::vector<SyncPack>();
		const auto take = [&](const auto &data) {
			session->data().processUsers(data.vusers());
			session->data().processChats(data.vchats());
			for (const auto &message : data.vmessages().v) {
				const auto item = session->data().addNewMessage(
					message,
					MessageFlags(),
					NewMessageType::Existing);
				const auto media = item ? item->media() : nullptr;
				const auto document = media ? media->document() : nullptr;
				const auto text = item ? item->originalText().text : QString();
				if (!document || !text.contains(
						QString::fromLatin1(kSyncTag))) {
					continue;
				}
				packs.push_back({
					.id = item->fullId(),
					.date = item->date(),
					.device = text.section(u"device:"_q, 1).section(' ', 0, 0)
						.trimmed(),
					.document = document,
				});
			}
		};
		result.match([&](const MTPDmessages_messagesNotModified &) {
		}, [&](const auto &data) {
			take(data);
		});
		ranges::sort(packs, ranges::greater(), &SyncPack::date);
		done(std::move(packs));
	}).fail([=] {
		done({});
	}).send();
}

void SyncTick();

void MergePack(const SyncPack &pack) {
	auto &s = Sync();
	const auto controller = s.controller.get();
	if (!controller) {
		s.busy = false;
		return;
	}
	const auto document = pack.document;
	const auto path = QDir(TmpDir()).filePath(u"sync-"_q
		+ QString::number(document->id));
	QFile::remove(path);
	document->save(Data::FileOriginMessage(pack.id), path);
	const auto lifetime = std::make_shared<rpl::lifetime>();
	const auto done = std::make_shared<bool>(false);
	const auto date = pack.date;
	const auto check = [=] {
		if (*done) {
			return;
		}
		if (!Sync().controller.get()) {
			*done = true;
			Sync().busy = false;
			lifetime->destroy();
			return;
		}
		if (document->loading()) {
			return;
		}
		*done = true;
		lifetime->destroy();
		if (QFileInfo(path).size() != document->size) {
			QFile::remove(path);
			Sync().busy = false;
			return;
		}
		auto file = QFile(path);
		const auto data = file.open(QIODevice::ReadOnly)
			? file.readAll()
			: QByteArray();
		file.close();
		QFile::remove(path);
		const auto root = Folder();
		crl::async([=] {
			const auto result = RestoreZip(data, root);
			const auto fingerprint = Fingerprint(root);
			crl::on_main([=] {
				auto &s = Sync();
				s.busy = false;
				if (!result.error.isEmpty()) {
					return;
				}
				s.applied = date;
				s.fingerprint = fingerprint;
				SaveSync();
				NotifyFolderChanged();
				if (result.added || result.updated) {
					if (const auto strong = s.controller.get()) {
						strong->showToast(u"Notes synced: %1 new, %2 updated."_q
							.arg(result.added)
							.arg(result.updated));
					}
				}
			});
		});
	};
	document->session().downloaderTaskFinished(
	) | rpl::on_next(check, *lifetime);
	controller->lifetime().add([=] {
		*done = true;
		Sync().busy = false;
		lifetime->destroy();
	});
	crl::on_main(check);
}

void CleanupPacks(not_null<Main::Session*> session) {
	const auto myDevice = Sync().device;
	const auto applied = Sync().applied;
	FindPacks(session, [=](std::vector<SyncPack> packs) {
		if (packs.size() < 2) {
			return;
		}
		auto old = MessageIdsList();
		for (auto i = 1; i < int(packs.size()); ++i) {
			if (packs[i].device == myDevice || packs[i].date <= applied) {
				old.push_back(packs[i].id);
			}
		}
		if (!old.empty()) {
			session->data().histories().deleteMessages(old, true);
		}
	});
}

void UploadPack(const QString &fingerprint) {
	auto &s = Sync();
	const auto root = Folder();
	const auto device = s.device;
	crl::async([=] {
		auto built = BuildZip(root, false);
		crl::on_main([=, data = std::move(built.data), files = built.files] {
			auto &s = Sync();
			const auto controller = s.controller.get();
			if (!controller || data.isEmpty()) {
				s.busy = false;
				return;
			}
			const auto path = QDir(TmpDir()).filePath(
				u"xogram-notes-sync-%1.zip"_q.arg(base::unixtime::now()));
			auto file = QSaveFile(path);
			if (!file.open(QIODevice::WriteOnly)
				|| file.write(data) != data.size()
				|| !file.commit()) {
				s.busy = false;
				return;
			}
			Send(controller, path, u"📓 xogram notes sync · %1 · %2 files\n%3 "
				"device:%4"_q.arg(
					QSysInfo::machineHostName(),
					QString::number(files),
					QString::fromLatin1(kSyncTag),
					device));
			s.fingerprint = fingerprint;
			s.applied = base::unixtime::now();
			s.busy = false;
			SaveSync();
			const auto session = &controller->session();
			base::call_delayed(kSyncCleanupDelay, controller, [=] {
				CleanupPacks(session);
			});
		});
	});
}

void SyncTick() {
	auto &s = Sync();
	const auto controller = s.controller.get();
	if (!s.enabled || s.busy || !controller) {
		return;
	}
	s.busy = true;
	FindPacks(&controller->session(), [=](std::vector<SyncPack> packs) {
		auto &s = Sync();
		if (!packs.empty()
			&& packs.front().date > s.applied
			&& packs.front().device != s.device) {
			MergePack(packs.front());
			return;
		}
		const auto root = Folder();
		crl::async([=] {
			const auto fingerprint = Fingerprint(root);
			crl::on_main([=] {
				auto &s = Sync();
				if (fingerprint != s.fingerprint) {
					UploadPack(fingerprint);
				} else {
					s.busy = false;
				}
			});
		});
	});
}

} // namespace

bool SyncEnabled() {
	return Sync().enabled;
}

void SetSyncEnabled(
		not_null<Window::SessionController*> controller,
		bool enabled) {
	auto &s = Sync();
	s.enabled = enabled;
	if (enabled) {
		s.fingerprint = QString(); // the first pass sends the folder
	}
	SaveSync();
	StartSync(controller);
	if (enabled) {
		SyncTick();
	}
}

void StartSync(not_null<Window::SessionController*> controller) {
	auto &s = Sync();
	s.controller = base::make_weak(controller);
	if (!s.timer) {
		s.timer = std::make_unique<base::Timer>([] { SyncTick(); });
		s.timer->callEach(kSyncEach);
		base::call_delayed(kSyncFirst, controller, [] { SyncTick(); });
	}
}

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
