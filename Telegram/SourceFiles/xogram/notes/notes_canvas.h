// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "base/unique_qptr.h"
#include "ui/rp_widget.h"
#include "xogram/notes/notes_graph.h"

#include <QtCore/QJsonObject>

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Xogram::Notes {

inline constexpr auto kCanvasExtension = ".canvas";
[[nodiscard]] bool IsCanvasFile(const QString &rel);

// A board of cards and arrows, stored as JSON Canvas (jsoncanvas.org) like
// Obsidian's Canvas: text cards, notes, pictures, links and groups.
class CanvasView final : public Ui::RpWidget {
public:
	struct Callbacks {
		Fn<QString(const QString &rel)> textOf; // note previews
		Fn<QString(const QString &target)> resolve; // file path of a node
		Fn<void(QString rel)> openNote;
		Fn<void(QString text, Fn<void(QString)> done)> editText;
		Fn<void(Fn<void(QString rel)> chosen)> chooseNote;
		Fn<void(QString text)> toast;
	};

	CanvasView(QWidget *parent, Callbacks callbacks);

	void setColors(GraphColors colors);
	void load(const QString &path); // absolute
	void saveNow();
	[[nodiscard]] const QString &path() const {
		return _path;
	}

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void mouseDoubleClickEvent(QMouseEvent *e) override;
	void wheelEvent(QWheelEvent *e) override;
	void keyPressEvent(QKeyEvent *e) override;
	void contextMenuEvent(QContextMenuEvent *e) override;

private:
	struct Node {
		QJsonObject raw; // unknown fields stay
		QString id;
		QString type; // text, file, link, group
		QRectF rect;
		QString color;
		QString text; // text / file / url / label
	};
	struct Edge {
		QJsonObject raw;
		QString id;
		QString from;
		QString to;
		QString fromSide;
		QString toSide;
		bool fromArrow = false;
		bool toArrow = true;
		QString color;
		QString label;
	};
	enum class Drag {
		None,
		Pan,
		Move,
		Resize,
		Connect,
	};

	void changed();
	void addText(QPointF world);
	void addNote(QPointF world, const QString &rel);
	void editNode(int index);
	void removeSelected();
	void fit();
	void paintNode(QPainter &p, const Node &node, bool selected);
	void paintEdge(QPainter &p, const Edge &edge);

	[[nodiscard]] QPointF toScreen(QPointF world) const;
	[[nodiscard]] QPointF toWorld(QPointF screen) const;
	[[nodiscard]] int nodeAt(QPointF world) const; // topmost, groups last
	[[nodiscard]] int edgeAt(QPointF world) const;
	[[nodiscard]] int indexOf(const QString &id) const;
	[[nodiscard]] QPointF anchor(const Node &node, const QString &side) const;
	[[nodiscard]] QString sideToward(const Node &node, QPointF point) const;
	[[nodiscard]] QColor colorOf(const QString &color) const;
	[[nodiscard]] QRectF connectHandle(const Node &node) const;
	[[nodiscard]] QRectF resizeHandle(const Node &node) const;
	[[nodiscard]] QString newId() const;

	const Callbacks _callbacks;
	GraphColors _colors;
	QString _path;
	QJsonObject _raw;
	std::vector<Node> _nodes;
	std::vector<Edge> _edges;

	QPointF _center;
	double _zoom = 1.;
	bool _fitPending = true;

	Drag _drag = Drag::None;
	int _selected = -1;
	int _selectedEdge = -1;
	QPointF _press; // world
	QPoint _pressScreen;
	QRectF _pressRect;
	QPointF _pressCenter;
	QPointF _point; // world, while connecting
	std::vector<std::pair<int, QPointF>> _carried; // nodes inside a group
	bool _dirty = false;
	base::flat_map<QString, QImage> _images;
	base::unique_qptr<Ui::PopupMenu> _menu;

};

} // namespace Xogram::Notes
