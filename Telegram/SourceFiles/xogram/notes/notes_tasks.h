// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "ui/rp_widget.h"
#include "xogram/notes/notes_graph.h"
#include "xogram/notes/notes_links.h"

namespace Xogram::Notes {

// A checkbox line of any note: "- [ ] call mom ⏰ 2026-11-05 10:00".
struct Task {
	QString rel;
	int line = 0;
	QString raw; // the whole line, to find it when editing
	QString text; // without the checkbox and the date
	bool done = false;
	TimeId due = 0; // ⏰ reminder or 📅 due date (Obsidian Tasks)
	bool dueTime = false; // a time of day, not only the date
};
[[nodiscard]] std::vector<Task> CollectTasks(const TextOf &textOf);
// The line with the checkbox ticked or cleared.
[[nodiscard]] QString ToggledTask(const QString &raw, bool done);

// Every task of every note on one page: overdue, today, upcoming, without
// a date and done. Click the box to tick it, the text to open the note.
class TasksView final : public Ui::RpWidget {
public:
	struct Callbacks {
		TextOf textOf;
		Fn<void(QString rel, int line)> open;
		Fn<void(const Task &task, bool done)> toggle;
		Fn<void()> close;
	};

	TasksView(QWidget *parent, Callbacks callbacks);

	void setColors(GraphColors colors);
	void reload();

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void wheelEvent(QWheelEvent *e) override;
	void keyPressEvent(QKeyEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	enum class Filter {
		Open,
		Done,
		All,
	};
	struct Row {
		int task = -1; // -1 for a section title
		QString title;
		int top = 0;
		int height = 0;
	};
	struct Pill {
		QString text;
		QRect rect;
		bool active = false;
		Fn<void()> click;
	};

	void layoutRows();
	void layoutPills();
	void scrollTo(int value);
	[[nodiscard]] int rowAt(QPoint point) const;
	[[nodiscard]] QRect checkRect(const Row &row) const;
	[[nodiscard]] int listTop() const;
	[[nodiscard]] QString dueText(const Task &task) const;

	const Callbacks _callbacks;
	GraphColors _colors;
	std::vector<Task> _tasks;
	std::vector<Row> _rows;
	std::vector<Pill> _pills;
	Filter _filter = Filter::Open;
	int _scroll = 0;
	int _fullHeight = 0;
	int _over = -1;

};

} // namespace Xogram::Notes
