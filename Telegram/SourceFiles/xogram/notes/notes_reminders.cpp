// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_reminders.h"

#include "xogram/notes/notes_notify.h"
#include "xogram/notes/notes_settings.h"

#include "apiwrap.h"
#include "base/random.h"
#include "base/timer.h"
#include "base/unixtime.h"
#include "base/weak_ptr.h"
#include "core/application.h"
#include "main/main_session.h"
#include "window/window_controller.h"

#include <QtCore/QDirIterator>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>

namespace Xogram::Notes {
namespace {

constexpr auto kDefaultHour = 9;
constexpr auto kRescanInterval = crl::time(10 * 60 * 1000);
constexpr auto kMaxTimerDelay = crl::time(30 * 60 * 1000);
constexpr auto kSyncDelay = crl::time(4000);
constexpr auto kSyncRetryDelay = crl::time(5 * 60 * 1000);
constexpr auto kSnooze = TimeId(10 * 60);
constexpr auto kMissedAfter = TimeId(5 * 60);
constexpr auto kTelegramMinAhead = TimeId(60);
constexpr auto kTelegramMaxAhead = TimeId(360 * 86400);
constexpr auto kNotifyAtOnce = 3;

[[nodiscard]] TimeId ToTime(const QDate &date, int hour, int minute) {
	return TimeId(QDateTime(date, QTime(hour, minute)).toSecsSinceEpoch());
}

[[nodiscard]] const QRegularExpression &StampRegex() {
	static const auto result = QRegularExpression(
		u"⏰\\x{FE0F}?\\s*(\\d{4}-\\d{2}-\\d{2})(?:[ T]+(\\d{1,2}):(\\d{2}))?"
		"|\\(@(\\d{4}-\\d{2}-\\d{2})(?:\\s+(\\d{1,2}):(\\d{2}))?\\)"_q);
	return result;
}

[[nodiscard]] const QRegularExpression &RelativeRegex() {
	static const auto result = QRegularExpression(
		u"⏰\\x{FE0F}?\\s*(?:"
		"(today|tomorrow|сегодня|завтра|послезавтра)"
		"(?:\\s+(?:at\\s+|в\\s+)?(\\d{1,2})[:.](\\d{2}))?"
		"|(?:at\\s+|в\\s+)?(\\d{1,2})[:.](\\d{2})"
		"|\\+\\s*(\\d{1,3})\\s*(min|m|h|d|w|мин|м|ч|д|н)"
		")(?=\\s|$)"_q,
		QRegularExpression::CaseInsensitiveOption
			| QRegularExpression::UseUnicodePropertiesOption);
	return result;
}

[[nodiscard]] const QRegularExpression &DoneRegex() {
	static const auto result = QRegularExpression(
		u"^\\s*([-*+]|\\d+[.)])\\s+\\[[xX]\\]"_q);
	return result;
}

[[nodiscard]] QString CleanText(QString line, const ReminderStamp &stamp) {
	static const auto prefix = QRegularExpression(
		u"^\\s*(?:[-*+]|\\d+[.)])\\s+(?:\\[[ xX]\\]\\s*)?|^\\s*#{1,6}\\s+|^\\s*>\\s*"_q);
	static const auto markers = QRegularExpression(
		u"\\*\\*|__|==|~~|`"_q);
	line.remove(stamp.from, stamp.length);
	line.remove(prefix);
	line.remove(markers);
	return line.simplified();
}

[[nodiscard]] QString NoteTitle(const QString &rel) {
	auto name = rel.mid(rel.lastIndexOf('/') + 1);
	if (name.endsWith(u".md"_q, Qt::CaseInsensitive)) {
		name.chop(3);
	}
	return name;
}

[[nodiscard]] QString Key(const Reminder &reminder) {
	return reminder.rel
		+ QChar('\n')
		+ QString::number(reminder.when)
		+ QChar('\n')
		+ reminder.text;
}

struct FileEntry {
	qint64 modified = 0;
	qint64 size = 0;
	std::vector<Reminder> reminders;
};
using Files = base::flat_map<QString, FileEntry>;

[[nodiscard]] Files ScanFolder(const QString &folder, Files cache) {
	auto result = Files();
	auto it = QDirIterator(
		folder,
		{ u"*.md"_q },
		QDir::Files,
		QDirIterator::Subdirectories);
	const auto base = QDir(folder);
	while (it.hasNext()) {
		const auto path = it.next();
		const auto rel = base.relativeFilePath(path);
		if (rel.startsWith('.') || rel.contains(u"/."_q)) {
			continue; // .obsidian, .trash and other hidden folders
		}
		const auto info = it.fileInfo();
		const auto modified = info.lastModified().toMSecsSinceEpoch();
		const auto size = info.size();
		const auto i = cache.find(rel);
		if (i != end(cache)
			&& i->second.modified == modified
			&& i->second.size == size) {
			result.emplace(rel, std::move(i->second));
			continue;
		}
		auto entry = FileEntry{ .modified = modified, .size = size };
		auto file = QFile(path);
		if (file.open(QIODevice::ReadOnly)) {
			const auto bytes = file.readAll();
			if (bytes.contains("\xE2\x8F\xB0") || bytes.contains("(@")) {
				entry.reminders = ParseReminders(rel, QString::fromUtf8(bytes));
			}
		}
		result.emplace(rel, std::move(entry));
	}
	return result;
}

struct Synced {
	uint64 user = 0;
	MsgId msgId = 0;
	TimeId date = 0;
};

class Scheduler final : public base::has_weak_ptr {
public:
	Scheduler();

	void attach(not_null<Main::Session*> session);
	void noteSaved(const QString &rel, const QString &text);
	void rescan();

	[[nodiscard]] std::vector<Reminder> upcoming() const;
	[[nodiscard]] rpl::producer<> changes() const {
		return _changes.events();
	}

	void requestOpen(OpenRequest request);
	[[nodiscard]] std::optional<OpenRequest> takeOpen() {
		return base::take(_pendingOpen);
	}
	[[nodiscard]] rpl::producer<> openRequests() const {
		return _openRequests.events();
	}
	void setEditHandler(EditHandler handler) {
		_editHandler = std::move(handler);
	}

private:
	void loadState();
	void saveState();
	void update();
	void fire(std::vector<Reminder> due);
	void notify(const Reminder &reminder, bool missed);
	void edit(const Reminder &reminder, QString after);
public:
	void editLine(
		const QString &rel,
		int line,
		const QString &raw,
		const QString &after);
private:
	void snooze(const Reminder &reminder);
	void markDone(const Reminder &reminder);

	void syncDelayed();
	void sync();
	void sendScheduled(const QString &key, const Reminder &reminder);
	void deleteScheduled(const QString &key, const Synced &synced);

	Main::Session *_session = nullptr;

	Files _files;
	bool _scanned = false;
	bool _scanning = false;
	bool _rescanQueued = false;
	QString _scanFolder;

	base::flat_set<QString> _armed;
	base::flat_map<QString, Synced> _synced;
	base::flat_set<QString> _sending;
	bool _syncBusy = false;
	crl::time _syncRetryAt = 0;

	base::Timer _timer;
	base::Timer _rescanTimer;
	base::Timer _syncTimer;

	std::optional<OpenRequest> _pendingOpen;
	rpl::event_stream<> _openRequests;
	rpl::event_stream<> _changes;
	EditHandler _editHandler;
	rpl::lifetime _lifetime;

};

Scheduler::Scheduler()
: _timer([=] { update(); })
, _rescanTimer([=] { rescan(); })
, _syncTimer([=] { sync(); }) {
	loadState();
	FolderChanges() | rpl::on_next([=] {
		_files.clear();
		_scanned = false;
		rescan();
	}, _lifetime);
	AppearanceChanges() | rpl::on_next([=] {
		syncDelayed(); // the Saved Messages switch lives in the same box
	}, _lifetime);
	_rescanTimer.callEach(kRescanInterval);
	rescan();
}

void Scheduler::attach(not_null<Main::Session*> session) {
	if (_session == session) {
		return;
	}
	_session = session;
	session->lifetime().add(crl::guard(this, [=] {
		if (_session == session) {
			_session = nullptr;
			_syncBusy = false;
			_sending.clear();
		}
	}));
	syncDelayed();
}

void Scheduler::loadState() {
	auto file = QFile(cWorkingDir() + u"xogram/notes_reminders.json"_q);
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto object = QJsonDocument::fromJson(file.readAll()).object();
	for (const auto &key : object.value(u"armed"_q).toArray()) {
		_armed.emplace(key.toString());
	}
	for (const auto &value : object.value(u"synced"_q).toArray()) {
		const auto entry = value.toObject();
		_synced.emplace(entry.value(u"key"_q).toString(), Synced{
			.user = entry.value(u"user"_q).toString().toULongLong(),
			.msgId = MsgId(entry.value(u"msg"_q).toInteger()),
			.date = TimeId(entry.value(u"date"_q).toInteger()),
		});
	}
}

void Scheduler::saveState() {
	auto armed = QJsonArray();
	for (const auto &key : _armed) {
		armed.push_back(key);
	}
	auto synced = QJsonArray();
	for (const auto &[key, entry] : _synced) {
		synced.push_back(QJsonObject{
			{ u"key"_q, key },
			{ u"user"_q, QString::number(entry.user) },
			{ u"msg"_q, qint64(entry.msgId.bare) },
			{ u"date"_q, qint64(entry.date) },
		});
	}
	QDir().mkpath(cWorkingDir() + u"xogram"_q);
	auto file = QSaveFile(cWorkingDir() + u"xogram/notes_reminders.json"_q);
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(QJsonObject{
			{ u"armed"_q, armed },
			{ u"synced"_q, synced },
		}).toJson(QJsonDocument::Compact));
		file.commit();
	}
}

void Scheduler::rescan() {
	if (_scanning) {
		_rescanQueued = true;
		return;
	}
	_scanning = true;
	const auto folder = Folder();
	_scanFolder = folder;
	crl::async([=, cache = _files, weak = base::make_weak(this)]() mutable {
		auto files = ScanFolder(folder, std::move(cache));
		crl::on_main([=, files = std::move(files)]() mutable {
			const auto strong = weak.get();
			if (!strong) {
				return;
			}
			strong->_scanning = false;
			if (strong->_scanFolder == Folder()) {
				strong->_files = std::move(files);
				strong->_scanned = true;
				strong->update();
			}
			if (base::take(strong->_rescanQueued)) {
				strong->rescan();
			}
		});
	});
}

void Scheduler::noteSaved(const QString &rel, const QString &text) {
	auto &entry = _files[rel];
	const auto info = QFileInfo(QDir(Folder()).filePath(rel));
	entry.modified = info.lastModified().toMSecsSinceEpoch();
	entry.size = info.size();
	entry.reminders = ParseReminders(rel, text);
	update();
}

std::vector<Reminder> Scheduler::upcoming() const {
	auto result = std::vector<Reminder>();
	for (const auto &[rel, entry] : _files) {
		for (const auto &reminder : entry.reminders) {
			if (!reminder.done) {
				result.push_back(reminder);
			}
		}
	}
	ranges::sort(result, ranges::less(), &Reminder::when);
	return result;
}

// A reminder fires only if it was seen while still in the future:
// a line typed with a past date, or one finished long ago, stays quiet.
void Scheduler::update() {
	const auto now = base::unixtime::now();
	auto present = base::flat_set<QString>();
	auto due = std::vector<Reminder>();
	auto changed = false;
	auto next = TimeId(0);
	for (const auto &[rel, entry] : _files) {
		for (const auto &reminder : entry.reminders) {
			if (reminder.done) {
				continue;
			}
			const auto key = Key(reminder);
			present.emplace(key);
			if (reminder.when > now) {
				if (_armed.emplace(key).second) {
					changed = true;
				}
				if (!next || reminder.when < next) {
					next = reminder.when;
				}
			} else if (_armed.remove(key)) {
				changed = true;
				due.push_back(reminder);
			}
		}
	}
	if (_scanned) {
		for (auto i = begin(_armed); i != end(_armed);) {
			if (!present.contains(*i)) {
				i = _armed.erase(i);
				changed = true;
			} else {
				++i;
			}
		}
	}
	if (changed) {
		saveState();
	}
	if (!due.empty()) {
		fire(std::move(due));
	}
	if (next) {
		const auto delay = crl::time(next - now) * 1000 + 500;
		_timer.callOnce(std::min(delay, kMaxTimerDelay));
	} else {
		_timer.cancel();
	}
	syncDelayed();
	_changes.fire({});
}

void Scheduler::fire(std::vector<Reminder> due) {
	const auto &settings = Current();
	if (!settings.remindDesktop) {
		return;
	}
	const auto now = base::unixtime::now();
	const auto user = _session ? _session->userId().bare : uint64(0);
	auto local = std::vector<Reminder>();
	for (auto &reminder : due) {
		// Telegram notifies about the scheduled copy itself.
		const auto i = _synced.find(Key(reminder));
		const auto mirrored = settings.remindTelegram
			&& i != end(_synced)
			&& i->second.user == user
			&& i->second.msgId;
		if (!mirrored) {
			local.push_back(std::move(reminder));
		}
	}
	if (int(local.size()) > kNotifyAtOnce) {
		const auto first = local.front();
		ShowDesktopNotification({
			.title = u"⏰ %1 reminders"_q.arg(local.size()),
			.body = u"%1 and others"_q.arg(first.text.isEmpty()
				? NoteTitle(first.rel)
				: first.text),
			.activated = crl::guard(this, [=](QString) {
				requestOpen({ first.rel, first.line });
			}),
		});
		return;
	}
	for (const auto &reminder : local) {
		notify(reminder, (now - reminder.when) > kMissedAfter);
	}
}

void Scheduler::notify(const Reminder &reminder, bool missed) {
	const auto title = NoteTitle(reminder.rel);
	auto actions = std::vector<std::pair<QString, QString>>{
		{ u"snooze"_q, u"In 10 minutes"_q },
	};
	static const auto checkbox = QRegularExpression(
		u"^\\s*([-*+]|\\d+[.)])\\s+\\[ \\]"_q);
	if (checkbox.match(reminder.raw).hasMatch()) {
		actions.push_back({ u"done"_q, u"Done"_q });
	}
	ShowDesktopNotification({
		.title = (missed ? u"⏰ Missed: "_q : u"⏰ "_q) + title,
		.body = reminder.text.isEmpty() ? title : reminder.text,
		.actions = std::move(actions),
		.activated = crl::guard(this, [=](QString action) {
			if (action == u"snooze"_q) {
				snooze(reminder);
			} else if (action == u"done"_q) {
				markDone(reminder);
			} else {
				requestOpen({ reminder.rel, reminder.line });
			}
		}),
	});
}

void Scheduler::snooze(const Reminder &reminder) {
	const auto when = (base::unixtime::now() + kSnooze + 59) / 60 * 60;
	edit(reminder, SetReminderStamp(reminder.raw, when));
}

void Scheduler::markDone(const Reminder &reminder) {
	auto after = reminder.raw;
	const auto open = after.indexOf(u"[ ]"_q);
	if (open >= 0) {
		after.replace(open, 3, u"[x]"_q);
		edit(reminder, after);
	}
}

void Scheduler::edit(const Reminder &reminder, QString after) {
	editLine(reminder.rel, reminder.line, reminder.raw, after);
}

void Scheduler::editLine(
		const QString &rel,
		int line,
		const QString &raw,
		const QString &after) {
	struct {
		QString rel;
		int line = 0;
		QString raw;
	} reminder{ rel, line, raw };
	if (after == reminder.raw) {
		return;
	}
	if (_editHandler
		&& _editHandler(reminder.rel, reminder.line, reminder.raw, after)) {
		return;
	}
	const auto path = QDir(Folder()).filePath(reminder.rel);
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	auto lines = QString::fromUtf8(file.readAll()).split('\n');
	file.close();
	const auto same = [&](int index) {
		auto line = lines[index];
		if (line.endsWith('\r')) {
			line.chop(1);
		}
		return (line == reminder.raw);
	};
	auto index = (reminder.line < lines.size() && same(reminder.line))
		? reminder.line
		: -1;
	for (auto i = 0; index < 0 && i != lines.size(); ++i) {
		if (same(i)) {
			index = i;
		}
	}
	if (index < 0) {
		return;
	}
	const auto cr = lines[index].endsWith('\r');
	lines[index] = after + (cr ? u"\r"_q : QString());
	const auto text = lines.join('\n');
	auto out = QSaveFile(path);
	if (out.open(QIODevice::WriteOnly)) {
		out.write(text.toUtf8());
		if (out.commit()) {
			noteSaved(reminder.rel, text);
		}
	}
}

void Scheduler::requestOpen(OpenRequest request) {
	_pendingOpen = std::move(request);
	if (const auto window = Core::App().activePrimaryWindow()) {
		window->activate();
	}
	SetShown(true);
	_openRequests.fire({});
}

void Scheduler::syncDelayed() {
	if (!_syncBusy) {
		_syncTimer.callOnce(kSyncDelay);
	}
}

void Scheduler::sync() {
	if (_syncBusy || !_session || !_scanned) {
		return;
	} else if (_syncRetryAt && crl::now() < _syncRetryAt) {
		_syncTimer.callOnce(_syncRetryAt - crl::now());
		return;
	}
	_syncRetryAt = 0;
	const auto now = base::unixtime::now();
	const auto user = _session->userId().bare;
	auto desired = base::flat_map<QString, Reminder>();
	if (Current().remindTelegram) {
		for (const auto &[rel, entry] : _files) {
			for (const auto &reminder : entry.reminders) {
				if (!reminder.done
					&& reminder.when - now >= kTelegramMinAhead
					&& reminder.when - now <= kTelegramMaxAhead) {
					desired.emplace(Key(reminder), reminder);
				}
			}
		}
	}
	auto dropped = false;
	for (auto i = begin(_synced); i != end(_synced);) {
		if (i->second.date <= now) {
			i = _synced.erase(i); // delivered by now
			dropped = true;
		} else if (i->second.user == user
			&& !desired.contains(i->first)) {
			deleteScheduled(i->first, i->second);
			return;
		} else {
			++i;
		}
	}
	if (dropped) {
		saveState();
	}
	for (const auto &[key, reminder] : desired) {
		const auto i = _synced.find(key);
		if (i == end(_synced) && !_sending.contains(key)) {
			sendScheduled(key, reminder);
			return;
		}
	}
}

[[nodiscard]] MsgId FindSentId(const MTPUpdates &updates, uint64 randomId) {
	const auto scan = [&](const MTPVector<MTPUpdate> &list) {
		for (const auto &update : list.v) {
			if (update.type() == mtpc_updateMessageID) {
				const auto &data = update.c_updateMessageID();
				if (data.vrandom_id().v == randomId) {
					return MsgId(data.vid().v);
				}
			}
		}
		return MsgId(0);
	};
	return updates.match([&](const MTPDupdates &data) {
		return scan(data.vupdates());
	}, [&](const MTPDupdatesCombined &data) {
		return scan(data.vupdates());
	}, [](const MTPDupdateShortSentMessage &data) {
		return MsgId(data.vid().v);
	}, [](const auto &) {
		return MsgId(0);
	});
}

void Scheduler::sendScheduled(const QString &key, const Reminder &reminder) {
	const auto session = _session;
	const auto user = session->userId().bare;
	const auto randomId = base::RandomValue<uint64>();
	const auto title = NoteTitle(reminder.rel);
	const auto text = u"⏰ %1\n— %2"_q.arg(
		reminder.text.isEmpty() ? title : reminder.text,
		title);
	using Flag = MTPmessages_SendMessage::Flag;
	_syncBusy = true;
	_sending.emplace(key);
	session->api().request(MTPmessages_SendMessage(
		MTP_flags(Flag::f_schedule_date | Flag::f_no_webpage),
		MTP_inputPeerSelf(),
		MTPInputReplyTo(),
		MTP_string(text),
		MTP_long(randomId),
		MTPReplyMarkup(),
		MTPVector<MTPMessageEntity>(),
		MTP_int(reminder.when),
		MTP_int(0), // schedule_repeat_period
		MTPInputPeer(),
		MTPInputQuickReplyShortcut(),
		MTP_long(0), // effect
		MTP_long(0), // allow_paid_stars
		MTPSuggestedPost(),
		MTPInputRichMessage()
	)).done(crl::guard(this, [=](const MTPUpdates &result) {
		_syncBusy = false;
		_sending.remove(key);
		_synced[key] = Synced{
			.user = user,
			.msgId = FindSentId(result, randomId),
			.date = reminder.when,
		};
		saveState();
		session->api().applyUpdates(result);
		sync();
	})).fail(crl::guard(this, [=](const MTP::Error &error) {
		LOG(("Xogram Notes: scheduling a reminder failed, %1").arg(
			error.type()));
		_syncBusy = false;
		_sending.remove(key);
		_syncRetryAt = crl::now() + kSyncRetryDelay;
		syncDelayed();
	})).send();
}

void Scheduler::deleteScheduled(const QString &key, const Synced &synced) {
	if (!synced.msgId) {
		_synced.remove(key);
		saveState();
		sync();
		return;
	}
	const auto session = _session;
	_syncBusy = true;
	session->api().request(MTPmessages_DeleteScheduledMessages(
		MTP_inputPeerSelf(),
		MTP_vector<MTPint>(1, MTP_int(synced.msgId.bare))
	)).done(crl::guard(this, [=](const MTPUpdates &result) {
		_syncBusy = false;
		_synced.remove(key);
		saveState();
		session->api().applyUpdates(result);
		sync();
	})).fail(crl::guard(this, [=](const MTP::Error &error) {
		_syncBusy = false;
		if (error.type() == u"MESSAGE_ID_INVALID"_q) {
			_synced.remove(key); // deleted by hand already
			saveState();
			sync();
		} else {
			_syncRetryAt = crl::now() + kSyncRetryDelay;
			syncDelayed();
		}
	})).send();
}

// Lives until exit: timers must not outlive the application object.
Scheduler &Instance() {
	static const auto result = new Scheduler();
	return *result;
}

} // namespace

std::optional<ReminderStamp> FindReminderStamp(const QString &line) {
	const auto m = StampRegex().match(line);
	if (!m.hasMatch()) {
		return std::nullopt;
	}
	const auto obsidian = !m.captured(4).isEmpty();
	const auto shift = obsidian ? 3 : 0;
	const auto date = QDate::fromString(m.captured(1 + shift), Qt::ISODate);
	if (!date.isValid()) {
		return std::nullopt;
	}
	const auto hasTime = !m.captured(2 + shift).isEmpty();
	const auto hour = hasTime ? m.captured(2 + shift).toInt() : kDefaultHour;
	const auto minute = hasTime ? m.captured(3 + shift).toInt() : 0;
	if (hour > 23 || minute > 59) {
		return std::nullopt;
	}
	return ReminderStamp{
		.from = int(m.capturedStart()),
		.length = int(m.capturedLength()),
		.when = ToTime(date, hour, minute),
		.obsidianReminder = obsidian,
	};
}

QString FormatReminderStamp(TimeId when) {
	return u"⏰ "_q
		+ QDateTime::fromSecsSinceEpoch(when).toString(u"yyyy-MM-dd HH:mm"_q);
}

std::vector<Reminder> ParseReminders(const QString &rel, const QString &text) {
	auto result = std::vector<Reminder>();
	auto index = 0;
	auto fence = false;
	for (auto line : text.split('\n')) {
		if (line.endsWith('\r')) {
			line.chop(1);
		}
		const auto trimmed = line.trimmed();
		if (trimmed.startsWith(u"```"_q) || trimmed.startsWith(u"~~~"_q)) {
			fence = !fence;
		} else if (!fence) {
			if (const auto stamp = FindReminderStamp(line)) {
				result.push_back({
					.rel = rel,
					.line = index,
					.when = stamp->when,
					.text = CleanText(line, *stamp),
					.raw = line,
					.done = DoneRegex().match(line).hasMatch(),
				});
			}
		}
		++index;
	}
	return result;
}

std::optional<QString> NormalizeReminderLine(const QString &line) {
	if (!line.contains(QChar(0x23F0))) {
		return std::nullopt;
	}
	const auto m = RelativeRegex().match(line);
	if (!m.hasMatch()) {
		return std::nullopt;
	}
	const auto now = QDateTime::currentDateTime();
	const auto today = now.date();
	auto when = TimeId(0);
	if (!m.captured(1).isEmpty()) {
		const auto word = m.captured(1).toLower();
		const auto days = (word == u"tomorrow"_q || word == u"завтра"_q)
			? 1
			: (word == u"послезавтра"_q)
			? 2
			: 0;
		const auto hasTime = !m.captured(2).isEmpty();
		const auto hour = hasTime ? m.captured(2).toInt() : kDefaultHour;
		const auto minute = hasTime ? m.captured(3).toInt() : 0;
		if (hour > 23 || minute > 59) {
			return std::nullopt;
		}
		when = ToTime(today.addDays(days), hour, minute);
	} else if (!m.captured(4).isEmpty()) {
		const auto hour = m.captured(4).toInt();
		const auto minute = m.captured(5).toInt();
		if (hour > 23 || minute > 59) {
			return std::nullopt;
		}
		when = ToTime(today, hour, minute);
		if (when <= now.toSecsSinceEpoch()) {
			when = ToTime(today.addDays(1), hour, minute);
		}
	} else {
		const auto amount = m.captured(6).toInt();
		const auto unit = m.captured(7).toLower();
		const auto seconds = (unit == u"h"_q || unit == u"ч"_q)
			? 3600
			: (unit == u"d"_q || unit == u"д"_q)
			? 86400
			: (unit == u"w"_q || unit == u"н"_q)
			? 7 * 86400
			: 60;
		const auto exact = now.toSecsSinceEpoch() + qint64(amount) * seconds;
		when = TimeId((exact + 59) / 60 * 60);
	}
	auto result = line;
	result.replace(
		m.capturedStart(),
		m.capturedLength(),
		FormatReminderStamp(when));
	return result;
}

QString SetReminderStamp(const QString &line, TimeId when) {
	auto result = line;
	if (const auto stamp = FindReminderStamp(line)) {
		const auto text = stamp->obsidianReminder
			? (u"(@"_q
				+ QDateTime::fromSecsSinceEpoch(when).toString(
					u"yyyy-MM-dd HH:mm"_q)
				+ u")"_q)
			: FormatReminderStamp(when);
		result.replace(stamp->from, stamp->length, text);
	} else if (when) {
		while (result.endsWith(' ') || result.endsWith('\t')) {
			result.chop(1);
		}
		result += (result.isEmpty() ? QString() : u" "_q)
			+ FormatReminderStamp(when);
	}
	return result;
}

void AttachRemindersSession(not_null<Main::Session*> session) {
	Instance().attach(session);
}

void ReminderNoteSaved(const QString &rel, const QString &text) {
	Instance().noteSaved(rel, text);
}

void RemindersRescan() {
	Instance().rescan();
}

std::vector<Reminder> UpcomingReminders() {
	return Instance().upcoming();
}

rpl::producer<> RemindersChanged() {
	return Instance().changes();
}

void RequestOpenNote(OpenRequest request) {
	Instance().requestOpen(std::move(request));
}

std::optional<OpenRequest> TakeOpenRequest() {
	return Instance().takeOpen();
}

rpl::producer<> OpenRequests() {
	return Instance().openRequests();
}

void SetReminderEditHandler(EditHandler handler) {
	Instance().setEditHandler(std::move(handler));
}

void EditNoteLine(
		const QString &rel,
		int line,
		const QString &before,
		const QString &after) {
	Instance().editLine(rel, line, before, after);
}

} // namespace Xogram::Notes
