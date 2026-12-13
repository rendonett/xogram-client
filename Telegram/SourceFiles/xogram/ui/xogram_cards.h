// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "ui/rp_widget.h"
#include "ui/text/text.h"

class QLineEdit;
class QPainter;

namespace Xogram::Cards {

enum class BadgeKind {
	Accent,
	Danger,
	Muted,
	Success,
};

struct Badge {
	QString text;
	BadgeKind kind = BadgeKind::Muted;
};

// A card of a list: a picture or a letter tile, the name, a line under it,
// a short description, badges and a switch or a button on the right.
struct Card {
	QString id;
	QString title;
	QString subtitle;
	QString description;
	std::vector<Badge> badges;
	QImage preview; // square; a tile with the first letter if none
	std::optional<bool> toggle;
	QString action;
	bool dimmed = false;
	bool selected = false; // outlined, for a choice of one
	int descriptionLines = 0; // 0: two, as everywhere
};

class CardList final : public Ui::RpWidget {
public:
	explicit CardList(QWidget *parent);

	void setCards(std::vector<Card> cards);
	void setEmptyText(QString text);
	void setCompact(bool compact); // a smaller tile, no description

	[[nodiscard]] rpl::producer<QString> clicks() const;
	[[nodiscard]] rpl::producer<QString> actions() const;
	[[nodiscard]] rpl::producer<std::pair<QString, bool>> toggles() const;

protected:
	int resizeGetHeight(int newWidth) override;
	void paintEvent(QPaintEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	struct Entry {
		Card card;
		Ui::Text::String description;
		QImage cachedAvatar;
		QRect rect;
		QRect control; // the switch or the button
	};
	enum class Part {
		None,
		Card,
		Control,
	};
	struct Hit {
		int index = -1;
		Part part = Part::None;
	};

	void layout(int width);
	[[nodiscard]] const style::margins &padding() const;
	[[nodiscard]] int avatarSize() const;
	[[nodiscard]] Hit hitTest(QPoint point) const;
	void paintCard(QPainter &p, const Entry &entry, bool over) const;

	std::vector<Entry> _entries;
	QString _empty;
	bool _compact = false;
	int _height = 0;
	Hit _over;
	Hit _pressed;
	rpl::event_stream<QString> _clicks;
	rpl::event_stream<QString> _actions;
	rpl::event_stream<std::pair<QString, bool>> _toggles;

};

// A row of filter pills, one chosen.
class Chips final : public Ui::RpWidget {
public:
	Chips(QWidget *parent, std::vector<QString> labels, int chosen);

	void setLabels(std::vector<QString> labels);
	[[nodiscard]] int chosen() const {
		return _chosen;
	}
	[[nodiscard]] rpl::producer<int> chosenChanges() const;

protected:
	int resizeGetHeight(int newWidth) override;
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;

private:
	[[nodiscard]] std::vector<QRect> rects(int width) const;

	std::vector<QString> _labels;
	int _chosen = 0;
	rpl::event_stream<int> _chosenChanges;

};

// A rounded search line in the colors of the theme.
class SearchField final : public Ui::RpWidget {
public:
	SearchField(QWidget *parent, QString placeholder);

	[[nodiscard]] QString text() const;
	[[nodiscard]] rpl::producer<QString> changes() const;
	void focus();

protected:
	int resizeGetHeight(int newWidth) override;
	void paintEvent(QPaintEvent *e) override;

private:
	void applyPalette();

	QLineEdit *_field = nullptr;
	rpl::event_stream<QString> _changes;

};

// An action and its keys drawn as keycaps, clickable to change them.
class KeyRow final : public Ui::RpWidget {
public:
	KeyRow(QWidget *parent, QString name, rpl::producer<QString> keys);

	void setClickedCallback(Fn<void()> callback);

protected:
	int resizeGetHeight(int newWidth) override;
	void paintEvent(QPaintEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void enterEventHook(QEnterEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	QString _name;
	QString _keys;
	Fn<void()> _clicked;
	bool _over = false;

};

// A tile with a letter in two colors taken from the id.
[[nodiscard]] QImage LetterTile(const QString &id, const QString &title, int size);
// A tile with a clock face showing the time, colored by the time of day.
[[nodiscard]] QImage ClockTile(QTime time, int size);

} // namespace Xogram::Cards
