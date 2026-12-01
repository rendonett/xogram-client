// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_clip.h"

#include "apiwrap.h"
#include "base/unixtime.h"
#include "core/click_handler_types.h"
#include "core/local_url_handlers.h"
#include "data/data_channel.h"
#include "data/data_document.h"
#include "data/data_file_origin.h"
#include "data/data_groups.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_poll.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "xogram/notes/notes_links.h"
#include "xogram/notes/notes_reminders.h"
#include "xogram/ui/xogram_cards.h"
#include "xogram/notes/notes_settings.h"
#include "styles/style_layers.h"
#include "styles/style_notes.h"
#include "styles/style_settings.h"
#include "styles/style_xogram_cards.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QUrlQuery>

namespace Xogram::Notes {
namespace {

constexpr auto kNoteExtension = ".md";
constexpr auto kClipsFolder = "Telegram";
constexpr auto kMaxAutoDownload = int64(1024) * 1024 * 1024; // 1 GB

struct Pending {
	DocumentData *document = nullptr;
	std::shared_ptr<Data::PhotoMedia> photo;
	QString path;
};

struct State {
	AppendHandler append;
	rpl::event_stream<QString> ready;
	std::vector<Pending> pending;
	base::flat_set<not_null<Main::Session*>> watched;
	bool copyMedia = true;
};

State &S() {
	static auto result = State();
	return result;
}

[[nodiscard]] QString Join(const QString &dir, const QString &name) {
	return dir.isEmpty() ? name : (dir + '/' + name);
}

[[nodiscard]] QString Absolute(const QString &rel) {
	return Folder() + '/' + rel;
}

[[nodiscard]] QString ParentOf(const QString &rel) {
	const auto slash = rel.lastIndexOf('/');
	return (slash > 0) ? rel.left(slash) : QString();
}

[[nodiscard]] QString Title(const QString &rel) {
	auto name = rel.mid(rel.lastIndexOf('/') + 1);
	if (name.endsWith(kNoteExtension, Qt::CaseInsensitive)) {
		name.chop(3);
	}
	return name;
}

[[nodiscard]] bool Inside(const QString &rel) {
	const auto root = QDir(Folder()).absolutePath();
	const auto path = QDir::cleanPath(QDir(root).absoluteFilePath(rel));
	return path.startsWith(root + '/');
}

[[nodiscard]] QString UniqueName(
		const QString &dir,
		const QString &base,
		const QString &extension) {
	auto name = base;
	for (auto i = 1; QFile::exists(Absolute(Join(dir, name + extension))); ++i) {
		name = base + ' ' + QString::number(i);
	}
	return name + extension;
}

// File names that work in [[links]] and on every system.
[[nodiscard]] QString SafeName(QString name) {
	static const auto bad = QRegularExpression(
		u"[\\\\/:*?\"<>|\\[\\]#^\\x00-\\x1f]"_q);
	name.replace(bad, u" "_q);
	name = name.simplified();
	while (name.startsWith('.')) {
		name.remove(0, 1);
	}
	if (name.size() > 80) {
		name = name.left(80).trimmed();
	}
	return name;
}

[[nodiscard]] QString Stamp(TimeId date) {
	return base::unixtime::parse(date).toString(u"yyyy-MM-dd HHmmss"_q);
}

// --- Markdown ----------------------------------------------------------------

[[nodiscard]] QString ToMarkdown(const TextWithEntities &text) {
	struct Mark {
		int at = 0;
		bool close = false;
		int span = 0; // longer spans open first and close last
		QString text;
	};
	auto marks = std::vector<Mark>();
	const auto &s = text.text;
	const auto add = [&](int from, int to, QString open, QString close) {
		// Markdown wants the markers next to the words.
		while (from < to && s[from].isSpace()) {
			++from;
		}
		while (to > from && s[to - 1].isSpace()) {
			--to;
		}
		if (from >= to) {
			return;
		}
		marks.push_back({ from, false, to - from, std::move(open) });
		marks.push_back({ to, true, to - from, std::move(close) });
	};
	for (const auto &entity : text.entities) {
		const auto from = entity.offset();
		const auto to = from + entity.length();
		if (from < 0 || to > s.size() || from >= to) {
			continue;
		}
		switch (entity.type()) {
		case EntityType::Bold:
		case EntityType::Semibold: add(from, to, u"**"_q, u"**"_q); break;
		case EntityType::Italic: add(from, to, u"*"_q, u"*"_q); break;
		case EntityType::StrikeOut: add(from, to, u"~~"_q, u"~~"_q); break;
		case EntityType::Marked: add(from, to, u"=="_q, u"=="_q); break;
		case EntityType::Code: add(from, to, u"`"_q, u"`"_q); break;
		case EntityType::Pre:
			marks.push_back({
				from,
				false,
				to - from,
				u"\n```"_q + entity.data() + '\n',
			});
			marks.push_back({ to, true, to - from, u"\n```\n"_q });
			break;
		case EntityType::CustomUrl:
			add(from, to, u"["_q, u"]("_q + entity.data() + ')');
			break;
		default: break;
		}
	}
	ranges::stable_sort(marks, [](const Mark &a, const Mark &b) {
		if (a.at != b.at) {
			return a.at < b.at;
		} else if (a.close != b.close) {
			return a.close; // close the old ones first
		}
		return a.close ? (a.span < b.span) : (a.span > b.span);
	});
	auto result = QString();
	auto position = 0;
	for (const auto &mark : marks) {
		result += s.mid(position, mark.at - position);
		result += mark.text;
		position = mark.at;
	}
	result += s.mid(position);
	return result;
}

[[nodiscard]] QString Quote(const QString &text) {
	auto lines = text.split('\n');
	for (auto &line : lines) {
		line = line.isEmpty() ? u">"_q : (u"> "_q + line);
	}
	return lines.join('\n');
}

[[nodiscard]] QString AuthorName(not_null<HistoryItem*> item) {
	const auto from = item->displayFrom();
	auto result = from ? from->name() : item->history()->peer->name();
	if (const auto forwarded = item->Get<HistoryMessageForwarded>()) {
		const auto original = forwarded->originalSender
			? forwarded->originalSender->name()
			: forwarded->originalHiddenSenderInfo
			? forwarded->originalHiddenSenderInfo->name
			: QString();
		if (!original.isEmpty()) {
			result = original + u" (forwarded by "_q + result + ')';
		}
	}
	return result;
}

[[nodiscard]] QString MessageLink(not_null<HistoryItem*> item) {
	const auto peer = item->history()->peer;
	if (peer->isChannel()) {
		return item->history()->session().api().exportDirectMessageLink(
			item,
			false);
	}
	// Opened by the notes inside xogram, by Telegram apps elsewhere.
	const auto id = QString::number(peer->isUser()
		? peerToUser(peer->id).bare
		: peerToChat(peer->id).bare);
	return (peer->isUser()
		? u"tg://openmessage?user_id="_q
		: u"tg://openmessage?chat_id="_q)
		+ id
		+ u"&message_id="_q
		+ QString::number(item->id.bare);
}

// --- files -------------------------------------------------------------------

[[nodiscard]] QString Extension(const QString &name) {
	const auto dot = name.lastIndexOf('.');
	return (dot > 0 && name.size() - dot <= 6) ? name.mid(dot) : QString();
}

void Watch(not_null<Main::Session*> session) {
	auto &s = S();
	if (s.watched.contains(session)) {
		return;
	}
	s.watched.emplace(session);
	session->downloaderTaskFinished() | rpl::on_next([=] {
		auto &pending = S().pending;
		for (auto i = begin(pending); i != end(pending);) {
			auto done = false;
			if (i->photo) {
				if (i->photo->loaded()) {
					done = i->photo->saveToFile(i->path);
				}
			} else if (i->document) {
				done = !i->document->loading()
					&& (QFileInfo(i->path).size() > 0);
			}
			if (done) {
				const auto path = i->path;
				i = pending.erase(i);
				S().ready.fire_copy(path);
			} else {
				++i;
			}
		}
	}, session->lifetime());
	session->lifetime().add([=] {
		S().watched.remove(session);
	});
}

// Returns the embed line, starts the download if needed.
[[nodiscard]] QString SaveMedia(
		not_null<HistoryItem*> item,
		const QString &dir,
		QStringList &notes) {
	const auto media = item->media();
	if (!media) {
		return QString();
	}
	const auto stamp = Stamp(item->date());
	const auto origin = Data::FileOriginMessage(item->fullId());
	const auto session = &item->history()->session();
	if (const auto photo = media->photo()) {
		const auto name = UniqueName(
			dir,
			u"Photo "_q + stamp,
			u".jpg"_q);
		const auto path = Absolute(Join(dir, name));
		QDir().mkpath(QFileInfo(path).absolutePath());
		const auto view = photo->createMediaView();
		if (view->loaded()) {
			view->saveToFile(path);
		} else {
			view->wanted(Data::PhotoSize::Large, origin);
			Watch(session);
			S().pending.push_back({ .photo = view, .path = path });
		}
		return u"![["_q + name + u"]]"_q;
	} else if (const auto document = media->document()) {
		auto base = QString();
		auto extension = Extension(document->filename());
		if (document->isVoiceMessage()) {
			base = u"Voice "_q + stamp;
			extension = u".ogg"_q;
		} else if (document->isVideoMessage()) {
			base = u"Video message "_q + stamp;
			extension = u".mp4"_q;
		} else if (document->sticker()) {
			base = u"Sticker "_q + stamp;
			extension = document->sticker()->isLottie()
				? u".tgs"_q
				: document->sticker()->isWebm()
				? u".webm"_q
				: u".webp"_q;
		} else if (document->isAnimation() || document->isGifv()) {
			base = u"GIF "_q + stamp;
			if (extension.isEmpty()) {
				extension = u".mp4"_q;
			}
		} else {
			const auto filename = document->filename();
			base = SafeName(filename.left(filename.size() - extension.size()));
			if (base.isEmpty()) {
				base = (document->isVideoFile()
					? u"Video "_q
					: document->isAudioFile()
					? u"Audio "_q
					: u"File "_q) + stamp;
			}
			if (extension.isEmpty()) {
				extension = document->isVideoFile()
					? u".mp4"_q
					: document->isAudioFile()
					? u".mp3"_q
					: QString();
			}
		}
		if (document->size > kMaxAutoDownload) {
			notes.push_back(u"*(%1 is too big to copy: open the message)*"_q
				.arg(base + extension));
			return QString();
		}
		const auto name = UniqueName(dir, SafeName(base), extension);
		const auto path = Absolute(Join(dir, name));
		QDir().mkpath(QFileInfo(path).absolutePath());
		Watch(session);
		S().pending.push_back({ .document = document, .path = path });
		document->save(origin, path);
		crl::on_main([=] {
			// Already in the cache: written right away.
			auto &pending = S().pending;
			const auto i = ranges::find(pending, path, &Pending::path);
			if (i != end(pending)
				&& !document->loading()
				&& QFileInfo(path).size() > 0) {
				pending.erase(i);
				S().ready.fire_copy(path);
			}
		});
		return u"![["_q + name + u"]]"_q;
	}
	return QString();
}

[[nodiscard]] QString OtherMedia(not_null<HistoryItem*> item) {
	const auto media = item->media();
	if (!media) {
		return QString();
	}
	if (const auto poll = media->poll()) {
		auto lines = QStringList{ u"📊 **"_q + poll->question.text + u"**"_q };
		for (const auto &answer : poll->answers) {
			lines.push_back(u"- "_q + answer.text.text);
		}
		return lines.join('\n');
	} else if (const auto contact = media->sharedContact()) {
		return u"👤 "_q
			+ (contact->firstName + ' ' + contact->lastName).trimmed()
			+ (contact->phoneNumber.isEmpty()
				? QString()
				: (u", "_q + contact->phoneNumber));
	} else if (media->location()) {
		return u"📍 Location"_q;
	}
	return QString();
}

// --- clipping ----------------------------------------------------------------

[[nodiscard]] std::vector<not_null<HistoryItem*>> Collect(
		not_null<HistoryItem*> item) {
	if (const auto group = item->history()->owner().groups().find(item)) {
		auto result = std::vector<not_null<HistoryItem*>>();
		for (const auto &part : group->items) {
			result.push_back(part);
		}
		return result;
	}
	return { item };
}

[[nodiscard]] QString Compose(
		const std::vector<not_null<HistoryItem*>> &items,
		const QString &attachments,
		bool copyMedia) {
	const auto first = items.front();
	const auto link = MessageLink(first);
	auto header = u"**"_q + AuthorName(first) + u"** · "_q
		+ base::unixtime::parse(first->date()).toString(
			u"yyyy-MM-dd HH:mm"_q);
	if (!link.isEmpty()) {
		header += u" · [Open in Telegram]("_q + link + ')';
	}
	auto body = QStringList();
	auto embeds = QStringList();
	auto notes = QStringList();
	for (const auto &item : items) {
		const auto text = ToMarkdown(item->originalText());
		if (!text.trimmed().isEmpty()) {
			body.push_back(text.trimmed());
		}
		if (const auto other = OtherMedia(item); !other.isEmpty()) {
			body.push_back(other);
		}
		if (copyMedia) {
			const auto embed = SaveMedia(item, attachments, notes);
			if (!embed.isEmpty()) {
				embeds.push_back(embed);
			}
		}
	}
	auto result = Quote(header + (body.isEmpty()
		? QString()
		: (u"\n"_q + body.join(u"\n\n"_q))));
	if (!embeds.isEmpty()) {
		result += u"\n\n"_q + embeds.join('\n');
	}
	if (!notes.isEmpty()) {
		result += u"\n\n"_q + notes.join('\n');
	}
	return result + '\n';
}

[[nodiscard]] QString NewNoteTitle(not_null<HistoryItem*> item) {
	auto line = item->originalText().text.section('\n', 0, 0);
	line = SafeName(line);
	if (line.size() > 50) {
		line = line.left(50).trimmed() + u"…"_q;
	}
	return line.isEmpty()
		? (u"Telegram "_q + Stamp(item->date()))
		: line;
}

void Clip(
		not_null<Window::SessionController*> controller,
		const std::vector<not_null<HistoryItem*>> &items,
		QString rel,
		bool copyMedia) {
	if (rel.isEmpty()) {
		const auto dir = QString::fromLatin1(kClipsFolder);
		rel = Join(dir, UniqueName(
			dir,
			NewNoteTitle(items.front()),
			QString::fromLatin1(kNoteExtension)));
		if (!Inside(rel)) {
			return;
		}
		const auto path = Absolute(rel);
		QDir().mkpath(QFileInfo(path).absolutePath());
		auto file = QFile(path);
		if (!file.open(QIODevice::WriteOnly)) {
			controller->showToast(u"Could not create the note."_q);
			return;
		}
		file.write(("# " + Title(rel) + "\n\n").toUtf8());
	}
	const auto markdown = Compose(items, AttachmentsDirFor(rel), copyMedia);
	auto line = 0;
	if (!S().append || !S().append(rel, markdown)) {
		const auto path = Absolute(rel);
		auto file = QFile(path);
		auto existing = QByteArray();
		if (file.open(QIODevice::ReadOnly)) {
			existing = file.readAll();
			file.close();
		}
		auto prefix = QByteArray();
		if (!existing.isEmpty() && !existing.endsWith("\n\n")) {
			prefix = existing.endsWith('\n') ? "\n" : "\n\n";
		}
		line = QString::fromUtf8(existing + prefix).count('\n');
		if (!file.open(QIODevice::Append)) {
			controller->showToast(u"Could not write the note."_q);
			return;
		}
		file.write(prefix + markdown.toUtf8());
	}
	controller->showToast(u"Saved to \"%1\"."_q.arg(Title(rel)));
	RequestOpenNote({ .rel = rel, .line = line });
	SetShown(true);
}

void ChooseBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		std::vector<not_null<HistoryItem*>> items) {
	box->setTitle(rpl::single(u"Save to note"_q));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();
	const auto weak = base::make_weak(controller.get());
	auto ids = std::vector<FullMsgId>();
	ids.reserve(items.size());
	for (const auto item : items) {
		ids.push_back(item->fullId());
	}
	const auto copy = std::make_shared<bool>(S().copyMedia);
	const auto choose = [=, ids = std::move(ids)](QString rel) {
		const auto strong = weak.get();
		if (!strong) {
			return;
		}
		auto live = std::vector<not_null<HistoryItem*>>();
		live.reserve(ids.size());
		for (const auto id : ids) {
			if (const auto found = strong->session().data().message(id)) {
				live.push_back(found);
			}
		}
		if (live.empty()) {
			box->closeBox();
			return;
		}
		S().copyMedia = *copy;
		box->closeBox();
		Clip(strong, live, rel, *copy);
	};
	const auto &settings = Current();
	auto notes = QStringList();
	const auto isPlainNote = [](const QString &rel) {
		return !rel.isEmpty() && rel.endsWith(u".md"_q, Qt::CaseInsensitive);
	};
	if (isPlainNote(settings.current)) {
		notes.push_back(settings.current);
	}
	for (const auto &tab : settings.tabs) {
		if (isPlainNote(tab) && !notes.contains(tab)) {
			notes.push_back(tab);
		}
	}
	for (const auto &rel : AllNotes()) {
		if (isPlainNote(rel) && !notes.contains(rel)) {
			notes.push_back(rel);
		}
	}
	const auto current = settings.current;
	const auto tabs = settings.tabs;
	// The first lines of a note, without the Markdown marks.
	const auto preview = [](const QString &rel) {
		auto file = QFile(Absolute(rel));
		if (!file.open(QIODevice::ReadOnly)) {
			return QString();
		}
		auto lines = QStringList();
		auto frontMatter = false;
		for (const auto &raw : QString::fromUtf8(file.read(4096)).split('\n')) {
			auto line = raw.trimmed();
			if (line == u"---"_q) {
				frontMatter = lines.isEmpty() && !frontMatter;
				continue;
			} else if (frontMatter || line.isEmpty()) {
				continue;
			}
			while (line.startsWith('#') || line.startsWith('>')) {
				line = line.mid(1).trimmed();
			}
			if (!line.isEmpty()) {
				lines.push_back(line);
			}
			if (lines.size() == 2) {
				break;
			}
		}
		return lines.join(u" · "_q);
	};
	using namespace Xogram::Cards;
	const auto search = content->add(object_ptr<SearchField>(
		content,
		u"Find a note"_q));
	const auto list = content->add(object_ptr<CardList>(content));
	const auto rebuild = [=] {
		const auto query = search->text().trimmed();
		auto cards = std::vector<Card>{ Card{
			.id = QString(),
			.title = u"New note"_q,
			.subtitle = u"in \"%1\""_q.arg(QString::fromLatin1(kClipsFolder)),
			.preview = LetterTile(u"+new"_q, u"+"_q, st::xoCardAvatar),
		} };
		auto shown = 0;
		for (const auto &rel : notes) {
			if (!Inside(rel) || !QFile::exists(Absolute(rel))) {
				continue;
			} else if (!query.isEmpty()
				&& !rel.contains(query, Qt::CaseInsensitive)) {
				continue;
			} else if (++shown > 30) {
				break;
			}
			auto badges = std::vector<Badge>();
			if (rel == current) {
				badges.push_back({ u"open now"_q, BadgeKind::Accent });
			} else if (tabs.contains(rel)) {
				badges.push_back({ u"tab"_q, BadgeKind::Muted });
			}
			const auto folder = ParentOf(rel);
			cards.push_back({
				.id = rel,
				.title = Title(rel),
				.subtitle = folder.isEmpty() ? u"notes"_q : folder,
				.description = preview(rel),
				.badges = std::move(badges),
			});
		}
		list->setCards(std::move(cards));
	};
	rebuild();
	search->changes() | rpl::on_next([=] { rebuild(); }, list->lifetime());
	list->clicks() | rpl::on_next([=](QString rel) {
		choose(rel);
	}, list->lifetime());
	box->setFocusCallback([=] { search->focus(); });
	Ui::AddSkip(content);
	Ui::AddDivider(content);
	Ui::AddSkip(content);
	const auto hasMedia = ranges::any_of(items, [](not_null<HistoryItem*> i) {
		const auto media = i->media();
		return media && (media->photo() || media->document());
	});
	if (hasMedia) {
		const auto check = box->addRow(object_ptr<Ui::Checkbox>(
			box,
			u"Copy photos, videos and files"_q,
			*copy,
			st::defaultBoxCheckbox));
		check->checkedChanges() | rpl::on_next([=](bool checked) {
			*copy = checked;
		}, check->lifetime());
	}
	box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
}

} // namespace


QString AttachmentsDirFor(const QString &noteRel) {
	auto setting = u"attachments"_q;
	auto file = QFile(QDir(Folder()).filePath(u".obsidian/app.json"_q));
	if (file.open(QIODevice::ReadOnly)) {
		const auto value = QJsonDocument::fromJson(file.readAll()).object()
			.value(u"attachmentFolderPath"_q).toString();
		if (!value.isEmpty()) {
			setting = value;
		}
	}
	if (setting == u"/"_q) {
		return QString();
	} else if (setting == u"./"_q || setting == u"."_q) {
		return ParentOf(noteRel);
	} else if (setting.startsWith(u"./"_q)) {
		return Join(ParentOf(noteRel), setting.mid(2));
	}
	return setting;
}

void SetAppendHandler(AppendHandler handler) {
	S().append = std::move(handler);
}

rpl::producer<QString> AttachmentReady() {
	return S().ready.events();
}

void FillMessageMenu(
		not_null<Ui::PopupMenu*> menu,
		not_null<HistoryItem*> item,
		not_null<Window::SessionController*> controller) {
	if (!item->isRegular()) {
		return;
	}
	const auto weak = base::make_weak(controller.get());
	const auto id = item->fullId();
	menu->addAction(u"Save to note"_q, [=] {
		const auto strong = weak.get();
		if (!strong) {
			return;
		}
		const auto found = strong->session().data().message(id);
		if (!found) {
			return;
		}
		strong->show(Box(ChooseBox, strong, Collect(found)));
	}, &st::notesIcon);
}

bool OpenTelegramLink(
		not_null<Window::SessionController*> controller,
		const QString &url) {
	const auto local = Core::TryConvertUrlToLocal(url);
	if (!local.startsWith(u"tg://"_q, Qt::CaseInsensitive)) {
		return false;
	}
	const auto parsed = QUrl(local);
	if (parsed.host() == u"openmessage"_q) {
		const auto query = QUrlQuery(parsed);
		const auto messageId = query.queryItemValue(u"message_id"_q)
			.toLongLong();
		const auto userId = query.queryItemValue(u"user_id"_q).toULongLong();
		const auto chatId = query.queryItemValue(u"chat_id"_q).toULongLong();
		const auto peerId = userId
			? peerFromUser(UserId(userId))
			: chatId
			? peerFromChat(ChatId(chatId))
			: PeerId();
		if (!peerId) {
			return false;
		}
		controller->showPeerHistory(
			peerId,
			Window::SectionShow::Way::Forward,
			MsgId(messageId));
		return true;
	}
	UrlClickHandler::Open(local, QVariant::fromValue(ClickHandlerContext{
		.sessionWindow = base::make_weak(controller),
	}));
	return true;
}

} // namespace Xogram::Notes
