// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_tasks.h"

#include "base/unixtime.h"
#include "ui/painter.h"
#include "xogram/notes/notes_reminders.h"
#include "styles/style_basic.h"

#include <QtCore/QLocale>
#include <QtCore/QRegularExpression>
#include <QtGui/QWheelEvent>

namespace Xogram::Notes {
namespace {

[[nodiscard]] int Px(double value) {
	return int(std::round(value * style::Scale() / 100.));
}

[[nodiscard]] QColor WithAlpha(QColor color, double alpha) {
	color.setAlphaF(std::clamp(alpha, 0., 1.));
	return color;
}

[[nodiscard]] const QRegularExpression &TaskRegex() {
	static const auto result = QRegularExpression(
		u"^(\\s*(?:[-*+]|\\d+[.)])\\s+)\\[([ xX])\\]\\s?(.*)$"_q);
	return result;
}

[[nodiscard]] const QRegularExpression &DueRegex() {
	static const auto result = QRegularExpression(
		u"\\x{1F4C5}\\s*(\\d{4}-\\d{2}-\\d{2})"_q);
	return result;
}

[[nodiscard]] QDate DateOf(TimeId when) {
	return base::unixtime::parse(when).date();
}

} // namespace

std::vector<Task> CollectTasks(const TextOf &textOf) {
	auto result = std::vector<Task>();
	for (const auto &rel : AllNotes()) {
		const auto lines = textOf(rel).split('\n');
		auto inCode = false;
		for (auto i = 0; i != int(lines.size()); ++i) {
			auto line = lines[i];
			if (line.endsWith('\r')) {
				line.chop(1);
			}
			const auto trimmed = line.trimmed();
			if (trimmed.startsWith(u"```"_q) || trimmed.startsWith(u"~~~"_q)) {
				inCode = !inCode;
				continue;
			} else if (inCode) {
				continue;
			}
			const auto match = TaskRegex().match(line);
			if (!match.hasMatch()) {
				continue;
			}
			auto task = Task{
				.rel = rel,
				.line = i,
				.raw = line,
				.done = (match.captured(2) != u" "_q),
			};
			auto text = match.captured(3);
			const auto shift = match.capturedStart(3);
			if (const auto stamp = FindReminderStamp(line)) {
				task.due = stamp->when;
				const auto stampText = line.mid(stamp->from, stamp->length);
				task.dueTime = stampText.contains(':');
				const auto from = stamp->from - shift;
				if (from >= 0) {
					text.remove(from, stamp->length);
				}
			}
			if (const auto due = DueRegex().match(text); due.hasMatch()) {
				if (!task.due) {
					const auto date = QDate::fromString(
						due.captured(1),
						Qt::ISODate);
					if (date.isValid()) {
						task.due = TimeId(QDateTime(
							date,
							QTime(23, 59)).toSecsSinceEpoch());
					}
				}
				text.remove(due.capturedStart(), due.capturedLength());
			}
			task.text = text.simplified();
			if (task.text.isEmpty() && !task.due) {
				continue; // an empty box of a template
			}
			result.push_back(std::move(task));
		}
	}
	return result;
}

QString ToggledTask(const QString &raw, bool done) {
	const auto match = TaskRegex().match(raw);
	if (!match.hasMatch()) {
		return raw;
	}
	auto result = raw;
	result.replace(match.capturedStart(2), 1, done ? u"x"_q : u" "_q);
	return result;
}

TasksView::TasksView(QWidget *parent, Callbacks callbacks)
: RpWidget(parent)
, _callbacks(std::move(callbacks)) {
	setMouseTracking(true);
	setFocusPolicy(Qt::StrongFocus);
}

void TasksView::setColors(GraphColors colors) {
	_colors = colors;
	update();
}

void TasksView::reload() {
	_tasks = CollectTasks(_callbacks.textOf);
	layoutRows();
	update();
}

int TasksView::listTop() const {
	return Px(10) * 2 + st::normalFont->height + Px(10);
}

void TasksView::layoutPills() {
	const auto set = [=](Filter filter) {
		return [=] {
			_filter = filter;
			_scroll = 0;
			layoutRows();
			update();
		};
	};
	_pills = {
		{ u"To do"_q, {}, _filter == Filter::Open, set(Filter::Open) },
		{ u"Done"_q, {}, _filter == Filter::Done, set(Filter::Done) },
		{ u"All"_q, {}, _filter == Filter::All, set(Filter::All) },
		{ u"✕"_q, {}, false, [=] {
			if (_callbacks.close) {
				_callbacks.close();
			}
		} },
	};
	const auto &font = st::normalFont;
	const auto height = font->height + Px(10);
	auto x = Px(12);
	const auto y = Px(10);
	for (auto i = 0; i != int(_pills.size()); ++i) {
		auto &pill = _pills[i];
		if (i + 1 == int(_pills.size())) {
			pill.rect = QRect(width() - Px(12) - height, y, height, height);
		} else {
			const auto w = font->width(pill.text) + Px(20);
			pill.rect = QRect(x, y, w, height);
			x += w + Px(6);
		}
	}
}

void TasksView::layoutRows() {
	layoutPills();
	_rows.clear();
	const auto now = base::unixtime::now();
	const auto today = QDate::currentDate();
	auto overdue = std::vector<int>();
	auto todays = std::vector<int>();
	auto upcoming = std::vector<int>();
	auto someday = std::vector<int>();
	auto done = std::vector<int>();
	for (auto i = 0; i != int(_tasks.size()); ++i) {
		const auto &task = _tasks[i];
		if (task.done) {
			done.push_back(i);
		} else if (!task.due) {
			someday.push_back(i);
		} else {
			const auto date = DateOf(task.due);
			if (date < today || (task.dueTime && task.due < now)) {
				overdue.push_back(i);
			} else if (date == today) {
				todays.push_back(i);
			} else {
				upcoming.push_back(i);
			}
		}
	}
	const auto byDue = [&](int a, int b) {
		return _tasks[a].due < _tasks[b].due;
	};
	ranges::stable_sort(overdue, byDue);
	ranges::stable_sort(todays, byDue);
	ranges::stable_sort(upcoming, byDue);

	auto top = listTop();
	const auto title = st::normalFont->height + Px(18);
	const auto row = st::normalFont->height * 2 + Px(16);
	const auto section = [&](const QString &name, const std::vector<int> &list) {
		if (list.empty()) {
			return;
		}
		_rows.push_back({
			.title = name + u"  "_q + QString::number(list.size()),
			.top = top,
			.height = title,
		});
		top += title;
		for (const auto index : list) {
			_rows.push_back({ .task = index, .top = top, .height = row });
			top += row;
		}
	};
	if (_filter != Filter::Done) {
		section(u"Overdue"_q, overdue);
		section(u"Today"_q, todays);
		section(u"Upcoming"_q, upcoming);
		section(u"No date"_q, someday);
	}
	if (_filter != Filter::Open) {
		section(u"Done"_q, done);
	}
	_fullHeight = top + Px(16);
	scrollTo(_scroll);
}

void TasksView::scrollTo(int value) {
	const auto max = std::max(0, _fullHeight - height());
	_scroll = std::clamp(value, 0, max);
	update();
}

void TasksView::resizeEvent(QResizeEvent *e) {
	layoutRows();
}

QRect TasksView::checkRect(const Row &row) const {
	const auto size = Px(18);
	return QRect(
		Px(16),
		row.top - _scroll + (row.height - size) / 2,
		size,
		size);
}

QString TasksView::dueText(const Task &task) const {
	if (!task.due) {
		return QString();
	}
	const auto when = base::unixtime::parse(task.due);
	const auto date = when.date();
	const auto today = QDate::currentDate();
	auto day = (date == today)
		? u"today"_q
		: (date == today.addDays(1))
		? u"tomorrow"_q
		: (date == today.addDays(-1))
		? u"yesterday"_q
		: QLocale::system().toString(
			date,
			(date.year() == today.year()) ? u"d MMM"_q : u"d MMM yyyy"_q);
	if (task.dueTime) {
		day += u" "_q + when.time().toString(u"HH:mm"_q);
	}
	return day;
}

int TasksView::rowAt(QPoint point) const {
	if (point.y() < listTop()) {
		return -1;
	}
	for (auto i = 0; i != int(_rows.size()); ++i) {
		const auto &row = _rows[i];
		const auto top = row.top - _scroll;
		if (point.y() >= top && point.y() < top + row.height) {
			return i;
		}
	}
	return -1;
}

void TasksView::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	PainterHighQualityEnabler hq(p);
	p.fillRect(rect(), _colors.bg);

	const auto top = listTop();
	p.save();
	p.setClipRect(0, top, width(), height() - top);
	const auto &font = st::normalFont;
	const auto &bold = st::semiboldFont;
	const auto now = base::unixtime::now();
	const auto today = QDate::currentDate();
	for (auto i = 0; i != int(_rows.size()); ++i) {
		const auto &row = _rows[i];
		const auto y = row.top - _scroll;
		if (y + row.height < top || y > height()) {
			continue;
		}
		if (row.task < 0) {
			p.setFont(bold);
			p.setPen(_colors.sub);
			p.drawText(
				QRect(Px(16), y, width() - Px(32), row.height),
				Qt::AlignLeft | Qt::AlignBottom,
				row.title);
			continue;
		}
		const auto &task = _tasks[row.task];
		if (i == _over) {
			p.setPen(Qt::NoPen);
			p.setBrush(WithAlpha(_colors.sub, 0.10));
			p.drawRoundedRect(
				QRect(Px(6), y + Px(2), width() - Px(12), row.height - Px(4)),
				Px(8),
				Px(8));
		}
		const auto check = checkRect(row);
		p.setPen(QPen(task.done ? _colors.accent : _colors.sub, Px(2)));
		p.setBrush(task.done ? _colors.accent : Qt::transparent);
		p.drawRoundedRect(check, Px(4), Px(4));
		if (task.done) {
			auto pen = QPen(_colors.bg, Px(2));
			pen.setCapStyle(Qt::RoundCap);
			pen.setJoinStyle(Qt::RoundJoin);
			p.setPen(pen);
			const auto c = QRectF(check);
			p.drawPolyline(QPolygonF{
				QPointF(c.x() + c.width() * 0.25, c.y() + c.height() * 0.52),
				QPointF(c.x() + c.width() * 0.43, c.y() + c.height() * 0.70),
				QPointF(c.x() + c.width() * 0.76, c.y() + c.height() * 0.32),
			});
		}
		const auto left = check.right() + Px(12);
		const auto available = width() - left - Px(16);
		auto textFont = font->f;
		textFont.setStrikeOut(task.done);
		p.setFont(textFont);
		p.setPen(task.done ? _colors.sub : _colors.fg);
		const auto textTop = y + Px(8);
		p.drawText(
			QRect(left, textTop, available, font->height),
			Qt::AlignLeft | Qt::AlignVCenter,
			font->elided(task.text.isEmpty() ? u"…"_q : task.text, available));

		auto sub = NoteTitle(task.rel);
		const auto due = dueText(task);
		const auto late = !task.done && task.due
			&& (DateOf(task.due) < today || (task.dueTime && task.due < now));
		p.setFont(font);
		const auto subTop = textTop + font->height + Px(2);
		auto x = left;
		if (!due.isEmpty()) {
			const auto label = QString(QChar(0x23F0)) + ' ' + due;
			p.setPen(late ? QColor(0xe5, 0x53, 0x4b) : _colors.accent);
			p.drawText(
				QRect(x, subTop, available, font->height),
				Qt::AlignLeft | Qt::AlignVCenter,
				label);
			x += font->width(label) + Px(10);
		}
		p.setPen(_colors.sub);
		p.drawText(
			QRect(x, subTop, std::max(0, left + available - x), font->height),
			Qt::AlignLeft | Qt::AlignVCenter,
			font->elided(sub, std::max(0, left + available - x)));
	}
	if (_rows.empty()) {
		p.setFont(font);
		p.setPen(_colors.sub);
		p.drawText(
			QRect(Px(16), top, width() - Px(32), height() / 2),
			Qt::AlignCenter | Qt::TextWordWrap,
			(_filter == Filter::Done)
				? u"Nothing done yet."_q
				: u"No tasks. Any \"- [ ] \" line of any note shows up here; "
					"add ⏰ or 📅 with a date to plan it."_q);
	}
	p.restore();

	p.setFont(font);
	for (auto i = 0; i != int(_pills.size()); ++i) {
		const auto &pill = _pills[i];
		const auto over = pill.rect.contains(mapFromGlobal(QCursor::pos()));
		p.setPen(Qt::NoPen);
		p.setBrush(pill.active
			? WithAlpha(_colors.accent, 0.22)
			: WithAlpha(_colors.sub, over ? 0.22 : 0.12));
		const auto radius = pill.rect.height() / 2.;
		p.drawRoundedRect(pill.rect, radius, radius);
		p.setPen(pill.active ? _colors.accent : _colors.fg);
		p.drawText(pill.rect, Qt::AlignCenter, pill.text);
	}
}

void TasksView::mousePressEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		return;
	}
	for (const auto &pill : _pills) {
		if (pill.rect.contains(e->pos())) {
			const auto click = pill.click;
			if (click) {
				click();
			}
			return;
		}
	}
	const auto index = rowAt(e->pos());
	if (index < 0 || _rows[index].task < 0) {
		return;
	}
	const auto &row = _rows[index];
	const auto task = _tasks[row.task];
	if (checkRect(row).marginsAdded({ Px(8), Px(8), Px(8), Px(8) })
			.contains(e->pos())) {
		if (_callbacks.toggle) {
			_callbacks.toggle(task, !task.done);
		}
		crl::on_main(this, [=] { reload(); });
	} else if (_callbacks.open) {
		_callbacks.open(task.rel, task.line);
	}
}

void TasksView::mouseMoveEvent(QMouseEvent *e) {
	const auto index = rowAt(e->pos());
	const auto over = (index >= 0 && _rows[index].task >= 0) ? index : -1;
	const auto pill = ranges::any_of(_pills, [&](const Pill &pill) {
		return pill.rect.contains(e->pos());
	});
	setCursor((over >= 0 || pill) ? style::cur_pointer : style::cur_default);
	if (_over != over) {
		_over = over;
	}
	update();
}

void TasksView::leaveEventHook(QEvent *e) {
	_over = -1;
	update();
}

void TasksView::wheelEvent(QWheelEvent *e) {
	const auto delta = e->pixelDelta().y()
		? e->pixelDelta().y()
		: (e->angleDelta().y() / 2);
	scrollTo(_scroll - delta);
}

void TasksView::keyPressEvent(QKeyEvent *e) {
	if (e->key() == Qt::Key_Escape) {
		if (_callbacks.close) {
			_callbacks.close();
		}
	} else if (e->key() == Qt::Key_PageDown || e->key() == Qt::Key_Down) {
		scrollTo(_scroll + ((e->key() == Qt::Key_Down) ? Px(40) : height()));
	} else if (e->key() == Qt::Key_PageUp || e->key() == Qt::Key_Up) {
		scrollTo(_scroll - ((e->key() == Qt::Key_Up) ? Px(40) : height()));
	} else {
		RpWidget::keyPressEvent(e);
	}
}

} // namespace Xogram::Notes
