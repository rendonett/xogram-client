// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "ui/rp_widget.h"
#include "ui/effects/animations.h"
#include "xogram/notes/notes_links.h"

namespace Xogram::Notes {

struct GraphColors {
	QColor bg;
	QColor fg;
	QColor sub;
	QColor accent;
	QColor tag;
	QColor line;
	bool dark = false;
};

// Obsidian-like graph of notes: notes are dots, links are lines. A force
// simulation lays it out; drag to pan, wheel to zoom, click a dot to open.
class GraphView final : public Ui::RpWidget {
public:
	struct Callbacks {
		TextOf textOf;
		Fn<void(QString target)> open; // a note path or a missing note's name
		Fn<void(QString tag)> openTag;
		Fn<void()> close;
	};

	GraphView(QWidget *parent, Callbacks callbacks);

	void setColors(GraphColors colors);
	void setCurrent(const QString &rel);
	void reload(); // keeps the layout of the dots that are still there

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void mouseDoubleClickEvent(QMouseEvent *e) override;
	void wheelEvent(QWheelEvent *e) override;
	void keyPressEvent(QKeyEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	enum class Kind {
		Note,
		Missing,
		Tag,
	};
	struct Node {
		QString id; // rel path, missing target or #tag
		QString title;
		Kind kind = Kind::Note;
		QPointF pos;
		QPointF velocity;
		std::vector<int> neighbors;
		bool fixed = false;
		bool visible = true;
		double radius = 4.;
	};
	struct Pill {
		QString text;
		QRect rect;
		bool active = false;
		Fn<void()> click;
	};

	void build();
	void applyFilter();
	void reheat(double alpha = 1.);
	void tick();
	void layoutPills();
	void fit();

	[[nodiscard]] QPointF toScreen(QPointF world) const;
	[[nodiscard]] QPointF toWorld(QPointF screen) const;
	[[nodiscard]] int nodeAt(QPoint point) const;
	[[nodiscard]] int pillAt(QPoint point) const;
	[[nodiscard]] bool highlighted(int index) const;

	const Callbacks _callbacks;
	GraphColors _colors;
	QString _current;
	std::vector<Node> _nodes;
	std::vector<std::pair<int, int>> _edges;
	std::vector<Pill> _pills;
	Ui::Animations::Basic _animation;
	double _alpha = 0.;

	QPointF _center; // the world point in the middle of the widget
	double _zoom = 1.;
	bool _fitPending = true;

	int _hover = -1;
	int _drag = -1;
	int _pressedPill = -1;
	bool _panning = false;
	bool _moved = false;
	QPoint _pressPoint;
	QPointF _pressCenter;

	bool _local = false;
	bool _tags = false;
	bool _orphans = true;

};

} // namespace Xogram::Notes
