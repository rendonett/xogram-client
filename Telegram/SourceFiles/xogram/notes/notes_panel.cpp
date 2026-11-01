// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_panel.h"

#include "xogram/notes/notes_settings.h"

#include "base/timer.h"
#include "core/file_utilities.h"
#include "settings/settings_common.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/resize_area.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/scroll_area.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_chat.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_notes.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "styles/style_window.h"

#include <QtCore/QDir>
#include <QtCore/QFileSystemWatcher>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtGui/QDesktopServices>
#include <QtGui/QSyntaxHighlighter>
#include <QtGui/QTextBlock>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QScrollBar>

#include <cmath>

namespace Xogram::Notes {
namespace {

constexpr auto kSaveDelay = crl::time(700);
constexpr auto kRefreshDelay = crl::time(300);
constexpr auto kNoteExtension = ".md";

// --- colors ------------------------------------------------------------------

struct Colors {
	QColor bg;
	QColor sideBg;
	QColor fg;
	QColor sub;
	QColor accent;
	QColor code;
	QColor codeBg;
	QColor mark;
	QColor selection;
	QColor line;
	QColor rowOver;
	QColor rowActive;
	bool dark = false;
};

[[nodiscard]] double Luminance(const QColor &c) {
	const auto f = [](double v) {
		v /= 255.;
		return (v <= 0.03928) ? (v / 12.92) : std::pow((v + 0.055) / 1.055, 2.4);
	};
	return 0.2126 * f(c.red()) + 0.7152 * f(c.green()) + 0.0722 * f(c.blue());
}

[[nodiscard]] double Contrast(const QColor &a, const QColor &b) {
	const auto la = Luminance(a);
	const auto lb = Luminance(b);
	return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

[[nodiscard]] QColor Mix(const QColor &a, const QColor &b, double t) {
	return QColor(
		int(std::round(a.red() + (b.red() - a.red()) * t)),
		int(std::round(a.green() + (b.green() - a.green()) * t)),
		int(std::round(a.blue() + (b.blue() - a.blue()) * t)));
}

[[nodiscard]] QColor Opaque(QColor c) {
	c.setAlpha(255);
	return c;
}

// Moves `fg` towards black or white until it reads well on `bg`.
[[nodiscard]] QColor Readable(QColor fg, const QColor &bg, double minimum) {
	fg = Opaque(fg);
	const auto target = (Luminance(bg) > 0.4) ? QColor(0, 0, 0) : QColor(255, 255, 255);
	for (auto i = 0; i != 10 && Contrast(fg, bg) < minimum; ++i) {
		fg = Mix(fg, target, 0.25);
	}
	return fg;
}

[[nodiscard]] Colors ComputeColors(Theme theme) {
	auto c = Colors();
	switch (theme) {
	case Theme::Light:
		c.bg = QColor(0xff, 0xff, 0xff);
		c.fg = QColor(0x1f, 0x23, 0x28);
		c.sub = QColor(0x6e, 0x77, 0x81);
		c.accent = QColor(0x2f, 0x6f, 0xeb);
		break;
	case Theme::Dark:
		c.bg = QColor(0x1e, 0x1f, 0x22);
		c.fg = QColor(0xdc, 0xdd, 0xde);
		c.sub = QColor(0x8b, 0x8f, 0x96);
		c.accent = QColor(0x7a, 0xa2, 0xf7);
		break;
	case Theme::Sepia:
		c.bg = QColor(0xf4, 0xec, 0xd8);
		c.fg = QColor(0x3b, 0x32, 0x26);
		c.sub = QColor(0x8a, 0x7c, 0x66);
		c.accent = QColor(0xa0, 0x52, 0x2d);
		break;
	case Theme::Telegram:
		c.bg = Opaque(st::windowBg->c);
		c.fg = st::windowFg->c;
		c.sub = st::windowSubTextFg->c;
		c.accent = st::windowActiveTextFg->c;
		break;
	}
	// Any Telegram theme must stay readable: body text needs a high
	// contrast, secondary text and accents a moderate one.
	c.fg = Readable(c.fg, c.bg, 7.);
	c.sub = Readable(c.sub, c.bg, 3.5);
	c.accent = Readable(c.accent, c.bg, 3.5);
	c.dark = (Luminance(c.bg) < 0.35);
	c.sideBg = Mix(c.bg, c.fg, c.dark ? 0.045 : 0.03);
	c.codeBg = Mix(c.bg, c.fg, c.dark ? 0.09 : 0.06);
	c.code = Readable(
		c.dark ? QColor(0xe6, 0xc0, 0x7b) : QColor(0xb0, 0x3a, 0x2e),
		c.codeBg,
		4.5);
	c.mark = c.dark ? QColor(0x8a, 0x70, 0x12) : QColor(0xff, 0xe5, 0x80);
	c.selection = Mix(c.bg, c.accent, c.dark ? 0.45 : 0.3);
	c.line = Mix(c.bg, c.fg, 0.12);
	c.rowOver = Mix(c.bg, c.fg, c.dark ? 0.08 : 0.06);
	c.rowActive = Mix(c.bg, c.accent, c.dark ? 0.3 : 0.18);
	return c;
}

[[nodiscard]] QFont BaseFont(int size) {
	auto result = st::normalFont->f;
	result.setPixelSize(style::ConvertScale(size));
	result.setWeight(QFont::Normal);
	return result;
}

[[nodiscard]] QFont MonoFont(int size) {
	auto result = QFont(u"monospace"_q);
	result.setStyleHint(QFont::Monospace);
	result.setPixelSize(style::ConvertScale(size - 1));
	return result;
}

// --- markdown highlighting ---------------------------------------------------

class Highlighter final : public QSyntaxHighlighter {
public:
	explicit Highlighter(QTextDocument *document)
	: QSyntaxHighlighter(document) {
	}

	void setStyle(const Colors &colors, int fontSize) {
		_colors = colors;
		const auto base = BaseFont(fontSize);
		const auto mono = MonoFont(fontSize);
		const auto scales = std::array<double, 6>{
			1.6, 1.4, 1.22, 1.1, 1.05, 1. };
		for (auto i = 0; i != 6; ++i) {
			auto font = base;
			font.setPixelSize(int(std::round(base.pixelSize() * scales[i])));
			font.setWeight(QFont::DemiBold);
			_heading[i] = QTextCharFormat();
			_heading[i].setFont(font);
			_heading[i].setForeground(colors.fg);
			_headingMarker[i] = _heading[i];
			_headingMarker[i].setForeground(colors.sub);
		}
		_marker = QTextCharFormat();
		_marker.setForeground(colors.sub);
		_accent = QTextCharFormat();
		_accent.setForeground(colors.accent);
		_bold = QTextCharFormat();
		_bold.setFontWeight(QFont::Bold);
		_italic = QTextCharFormat();
		_italic.setFontItalic(true);
		_strike = QTextCharFormat();
		_strike.setFontStrikeOut(true);
		_markFormat = QTextCharFormat();
		_markFormat.setBackground(colors.mark);
		_link = QTextCharFormat();
		_link.setForeground(colors.accent);
		_link.setFontUnderline(true);
		_code = QTextCharFormat();
		_code.setFont(mono);
		_code.setForeground(colors.code);
		_code.setBackground(colors.codeBg);
		_codeBlock = _code;
		_codeBlock.setForeground(colors.fg);
		_quote = QTextCharFormat();
		_quote.setForeground(colors.sub);
		_quote.setFontItalic(true);
		_done = QTextCharFormat();
		_done.setForeground(colors.sub);
		_done.setFontStrikeOut(true);
		rehighlight();
	}

protected:
	void highlightBlock(const QString &text) override {
		static const auto fence = QRegularExpression(u"^\\s*(```|~~~)"_q);
		static const auto heading = QRegularExpression(u"^(#{1,6})\\s"_q);
		static const auto quote = QRegularExpression(u"^\\s*>"_q);
		static const auto list = QRegularExpression(
			u"^(\\s*)([-*+]|\\d+[.)])\\s+(\\[[ xX]\\])?"_q);
		static const auto rule = QRegularExpression(
			u"^\\s*([-*_])(\\s*\\1){2,}\\s*$"_q);

		const auto length = int(text.size());
		const auto inCode = (previousBlockState() == 1);
		if (fence.match(text).hasMatch()) {
			setFormat(0, length, _codeBlock);
			setCurrentBlockState(inCode ? 0 : 1);
			return;
		} else if (inCode) {
			setFormat(0, length, _codeBlock);
			setCurrentBlockState(1);
			return;
		}
		setCurrentBlockState(0);

		if (const auto m = heading.match(text); m.hasMatch()) {
			const auto level = int(m.capturedLength(1));
			setFormat(0, length, _heading[level - 1]);
			setFormat(0, level, _headingMarker[level - 1]);
			return;
		}
		if (rule.match(text).hasMatch()) {
			setFormat(0, length, _marker);
			return;
		}
		_covered.assign(length, false);
		if (const auto m = quote.match(text); m.hasMatch()) {
			merge(0, length, _quote);
			merge(m.capturedStart(), 1, _marker);
		}
		if (const auto m = list.match(text); m.hasMatch()) {
			merge(m.capturedStart(2), m.capturedLength(2), _accent);
			if (m.capturedLength(3)) {
				merge(m.capturedStart(3), 3, _accent);
				const auto checked = (text[m.capturedStart(3) + 1] != ' ');
				if (checked) {
					const auto from = m.capturedEnd(3);
					merge(from, length - from, _done);
				}
			}
		}
		inline_(text);
	}

private:
	void merge(int from, int count, const QTextCharFormat &format) {
		for (auto i = from; i < from + count && i < int(_covered.size()); ++i) {
			auto current = this->format(i);
			current.merge(format);
			setFormat(i, 1, current);
		}
	}

	void cover(int from, int count) {
		for (auto i = from; i < from + count && i < int(_covered.size()); ++i) {
			_covered[i] = true;
		}
	}

	[[nodiscard]] bool free(int from, int count) const {
		for (auto i = from; i < from + count && i < int(_covered.size()); ++i) {
			if (_covered[i]) {
				return false;
			}
		}
		return true;
	}

	void inline_(const QString &text) {
		static const auto code = QRegularExpression(u"`[^`]+`"_q);
		static const auto bold = QRegularExpression(
			u"(\\*\\*|__)(?=\\S)(.+?)(?<=\\S)\\1"_q);
		static const auto italic = QRegularExpression(
			u"(?<![\\*\\w])([*_])(?=\\S)([^*_]+?)(?<=\\S)\\1(?![\\*\\w])"_q);
		static const auto strike = QRegularExpression(u"~~(?=\\S)(.+?)(?<=\\S)~~"_q);
		static const auto mark = QRegularExpression(u"==(?=\\S)(.+?)(?<=\\S)=="_q);
		static const auto wiki = QRegularExpression(u"\\[\\[([^\\]]+)\\]\\]"_q);
		static const auto link = QRegularExpression(u"\\[([^\\]]+)\\]\\(([^)\\s]+)\\)"_q);
		static const auto url = QRegularExpression(u"https?://[^\\s)\\]>]+"_q);
		static const auto tag = QRegularExpression(
			u"(?<![\\w#/])#[\\p{L}\\p{N}_/-]*\\p{L}[\\p{L}\\p{N}_/-]*"_q);

		auto it = code.globalMatch(text);
		while (it.hasNext()) {
			const auto m = it.next();
			merge(m.capturedStart(), m.capturedLength(), _code);
			cover(m.capturedStart(), m.capturedLength());
		}
		const auto markers = [&](
				const QRegularExpression &re,
				const QTextCharFormat &format,
				int markerLength) {
			auto it = re.globalMatch(text);
			while (it.hasNext()) {
				const auto m = it.next();
				const auto from = int(m.capturedStart());
				const auto count = int(m.capturedLength());
				if (!free(from, count)) {
					continue;
				}
				merge(from, count, format);
				merge(from, markerLength, _marker);
				merge(from + count - markerLength, markerLength, _marker);
			}
		};
		markers(bold, _bold, 2);
		markers(italic, _italic, 1);
		markers(strike, _strike, 2);
		markers(mark, _markFormat, 2);

		auto links = link.globalMatch(text);
		while (links.hasNext()) {
			const auto m = links.next();
			if (!free(m.capturedStart(), m.capturedLength())) {
				continue;
			}
			merge(m.capturedStart(1), m.capturedLength(1), _link);
			merge(m.capturedStart(2) - 2, m.capturedLength(2) + 3, _marker);
			cover(m.capturedStart(), m.capturedLength());
		}
		auto wikis = wiki.globalMatch(text);
		while (wikis.hasNext()) {
			const auto m = wikis.next();
			if (!free(m.capturedStart(), m.capturedLength())) {
				continue;
			}
			merge(m.capturedStart(), m.capturedLength(), _marker);
			merge(m.capturedStart(1), m.capturedLength(1), _link);
			cover(m.capturedStart(), m.capturedLength());
		}
		auto urls = url.globalMatch(text);
		while (urls.hasNext()) {
			const auto m = urls.next();
			if (free(m.capturedStart(), m.capturedLength())) {
				merge(m.capturedStart(), m.capturedLength(), _link);
			}
		}
		auto tags = tag.globalMatch(text);
		while (tags.hasNext()) {
			const auto m = tags.next();
			if (free(m.capturedStart(), m.capturedLength())) {
				merge(m.capturedStart(), m.capturedLength(), _accent);
			}
		}
	}

	Colors _colors;
	std::array<QTextCharFormat, 6> _heading;
	std::array<QTextCharFormat, 6> _headingMarker;
	QTextCharFormat _marker;
	QTextCharFormat _accent;
	QTextCharFormat _bold;
	QTextCharFormat _italic;
	QTextCharFormat _strike;
	QTextCharFormat _markFormat;
	QTextCharFormat _link;
	QTextCharFormat _code;
	QTextCharFormat _codeBlock;
	QTextCharFormat _quote;
	QTextCharFormat _done;
	std::vector<bool> _covered;

};

// --- editor ------------------------------------------------------------------

class Editor final : public QPlainTextEdit {
public:
	explicit Editor(QWidget *parent) : QPlainTextEdit(parent) {
		setFrameShape(QFrame::NoFrame);
		setLineWrapMode(QPlainTextEdit::WidgetWidth);
		setTabChangesFocus(false);
		setCenterOnScroll(false);
	}

	Fn<void()> saveRequested;

protected:
	void keyPressEvent(QKeyEvent *e) override {
		if (e->matches(QKeySequence::Save)) {
			if (saveRequested) {
				saveRequested();
			}
			return;
		}
		QPlainTextEdit::keyPressEvent(e);
	}

};

// --- helpers -----------------------------------------------------------------

[[nodiscard]] bool ValidName(const QString &name) {
	static const auto bad = QRegularExpression(u"[\\\\/:*?\"<>|\\x00-\\x1f]"_q);
	return !name.isEmpty()
		&& name != u"."_q
		&& name != u".."_q
		&& !name.startsWith('.')
		&& !bad.match(name).hasMatch();
}

[[nodiscard]] QString Join(const QString &dir, const QString &name) {
	return dir.isEmpty() ? name : (dir + '/' + name);
}

[[nodiscard]] QString ParentOf(const QString &rel) {
	const auto slash = rel.lastIndexOf('/');
	return (slash < 0) ? QString() : rel.left(slash);
}

[[nodiscard]] QString NameOf(const QString &rel) {
	return rel.mid(rel.lastIndexOf('/') + 1);
}

[[nodiscard]] QString Title(const QString &rel) {
	auto name = NameOf(rel);
	if (name.endsWith(kNoteExtension, Qt::CaseInsensitive)) {
		name.chop(3);
	}
	return name;
}

[[nodiscard]] QString Absolute(const QString &rel) {
	return Folder() + '/' + rel;
}

// Inside the notes folder and not escaping it through `..`.
[[nodiscard]] bool Inside(const QString &rel) {
	const auto root = QDir(Folder()).absolutePath();
	const auto path = QDir::cleanPath(QDir(root).absoluteFilePath(rel));
	return path.startsWith(root + '/');
}

void NameBox(
		not_null<Ui::GenericBox*> box,
		const QString &title,
		const QString &initial,
		Fn<bool(QString)> done) {
	box->setTitle(rpl::single(title));
	const auto field = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		Ui::InputField::Mode::SingleLine,
		rpl::single(u"Name"_q),
		initial));
	box->setFocusCallback([=] {
		field->setFocusFast();
		field->selectAll();
	});
	const auto submit = [=] {
		const auto name = field->getLastText().trimmed();
		if (!ValidName(name) || !done(name)) {
			field->showError();
			return;
		}
		box->closeBox();
	};
	field->submits() | rpl::on_next([=](auto&&) {
		submit();
	}, field->lifetime());
	box->addButton(rpl::single(u"OK"_q), submit);
	box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
}

[[nodiscard]] QString ThemeName(Theme theme) {
	switch (theme) {
	case Theme::Light: return u"Light"_q;
	case Theme::Dark: return u"Dark"_q;
	case Theme::Sepia: return u"Sepia"_q;
	case Theme::Telegram: break;
	}
	return u"Same as Telegram"_q;
}

void SettingsBox(not_null<Ui::GenericBox*> box) {
	box->setTitle(rpl::single(u"Notes settings"_q));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();

	const auto folder = content->lifetime().make_state<rpl::variable<QString>>(
		Folder());
	Ui::AddSubsectionTitle(content, rpl::single(u"Folder"_q));
	Ui::AddDividerText(content, folder->value());
	Ui::AddSkip(content);
	::Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Choose folder"_q),
		st::settingsButton,
		{ &st::menuIconShowInFolder }
	)->addClickHandler([=] {
		FileDialog::GetFolder(
			box.get(),
			u"Notes folder"_q,
			Folder(),
			crl::guard(box, [=](QString &&path) {
				if (path.isEmpty()) {
					return;
				}
				Current().folder = QDir::cleanPath(path);
				Current().tabs.clear();
				Current().current = QString();
				*folder = Folder();
				NotifyFolderChanged();
			}));
	});
	::Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Use the default folder"_q),
		st::settingsButton,
		{ &st::menuIconFile }
	)->addClickHandler([=] {
		if (Current().folder.isEmpty()) {
			return;
		}
		Current().folder = QString();
		Current().tabs.clear();
		Current().current = QString();
		*folder = Folder();
		NotifyFolderChanged();
	});
	::Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Open folder"_q),
		st::settingsButton,
		{ &st::menuIconShowInFolder }
	)->addClickHandler([] {
		QDesktopServices::openUrl(QUrl::fromLocalFile(Folder()));
	});

	Ui::AddSkip(content);
	Ui::AddDivider(content);
	Ui::AddSkip(content);
	Ui::AddSubsectionTitle(content, rpl::single(u"Theme"_q));
	const auto theme = std::make_shared<Ui::RadioenumGroup<Theme>>(
		Current().theme);
	for (const auto value : {
			Theme::Telegram,
			Theme::Light,
			Theme::Dark,
			Theme::Sepia }) {
		content->add(
			object_ptr<Ui::Radioenum<Theme>>(
				content,
				theme,
				value,
				ThemeName(value),
				st::defaultBoxCheckbox),
			st::boxRowPadding + style::margins(0, 0, 0, st::boxOptionListSkip));
	}
	theme->setChangedCallback([](Theme value) {
		Current().theme = value;
		NotifyAppearanceChanged();
	});

	Ui::AddSkip(content);
	Ui::AddSubsectionTitle(content, rpl::single(u"Text size"_q));
	const auto size = std::make_shared<Ui::RadioenumGroup<int>>(
		Current().fontSize);
	for (const auto value : { 13, 15, 17, 20 }) {
		content->add(
			object_ptr<Ui::Radioenum<int>>(
				content,
				size,
				value,
				u"%1 px"_q.arg(value),
				st::defaultBoxCheckbox),
			st::boxRowPadding + style::margins(0, 0, 0, st::boxOptionListSkip));
	}
	size->setChangedCallback([](int value) {
		Current().fontSize = value;
		NotifyAppearanceChanged();
	});
	Ui::AddSkip(content);
	Ui::AddDividerText(
		content,
		rpl::single(u"Notes are plain Markdown files: the same folder can be "
			"opened in Obsidian or any editor. \"Same as Telegram\" follows "
			"the chat theme but keeps the text readable."_q));
	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
}

// --- tree --------------------------------------------------------------------

class Tree final : public Ui::RpWidget {
public:
	struct Callbacks {
		Fn<void(QString)> open;
		Fn<void(QString rel, bool dir, QPoint global)> menu;
	};

	Tree(QWidget *parent, Callbacks callbacks)
	: RpWidget(parent)
	, _callbacks(std::move(callbacks))
	, _refreshTimer([=] { refresh(); }) {
		setMouseTracking(true);
		QObject::connect(
			&_watcher,
			&QFileSystemWatcher::directoryChanged,
			[=] { _refreshTimer.callOnce(kRefreshDelay); });
		refresh();
	}

	void setColors(const Colors &colors) {
		_colors = colors;
		update();
	}

	void setCurrent(const QString &rel) {
		_current = rel;
		auto dir = ParentOf(rel);
		auto changed = false;
		while (!dir.isEmpty()) {
			if (!_expanded.contains(dir)) {
				_expanded.insert(dir);
				changed = true;
			}
			dir = ParentOf(dir);
		}
		if (changed) {
			refresh();
		} else {
			update();
		}
	}

	void refresh() {
		_rows.clear();
		const auto watched = _watcher.directories();
		if (!watched.isEmpty()) {
			_watcher.removePaths(watched);
		}
		appendDir(QString(), 0);
		resizeToWidth(width());
		update();
	}

	void renamed(const QString &from, const QString &to) {
		auto expanded = base::flat_set<QString>();
		for (const auto &dir : _expanded) {
			if (dir == from) {
				expanded.insert(to);
			} else if (dir.startsWith(from + '/')) {
				expanded.insert(to + dir.mid(from.size()));
			} else {
				expanded.insert(dir);
			}
		}
		_expanded = std::move(expanded);
		refresh();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		return st::notesTreePadding.top()
			+ std::max(int(_rows.size()), 1) * st::notesTreeRowHeight
			+ st::notesTreePadding.bottom();
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		p.fillRect(e->rect(), _colors.sideBg);
		p.setFont(st::notesTreeFont);
		const auto rowHeight = st::notesTreeRowHeight;
		const auto top = st::notesTreePadding.top();
		if (_rows.empty()) {
			p.setPen(_colors.sub);
			p.drawText(
				QRect(0, top, width(), rowHeight),
				u"No notes yet"_q,
				style::al_center);
			return;
		}
		const auto from = std::max(0, (e->rect().top() - top) / rowHeight);
		const auto till = std::min(
			int(_rows.size()),
			(e->rect().bottom() - top) / rowHeight + 1);
		const auto left = st::notesTreePadding.left();
		const auto arrowWidth = st::notesTreeFont->width(u"▾ "_q);
		for (auto i = from; i < till; ++i) {
			const auto &row = _rows[i];
			const auto y = top + i * rowHeight;
			const auto rect = QRect(4, y, width() - 8, rowHeight);
			if (!row.dir && row.rel == _current) {
				p.setPen(Qt::NoPen);
				p.setBrush(_colors.rowActive);
				p.drawRoundedRect(rect, 6, 6);
			} else if (i == _over) {
				p.setPen(Qt::NoPen);
				p.setBrush(_colors.rowOver);
				p.drawRoundedRect(rect, 6, 6);
			}
			auto x = left + row.depth * st::notesTreeIndent;
			const auto textTop = y + (rowHeight - st::notesTreeFont->height) / 2;
			if (row.dir) {
				p.setPen(_colors.sub);
				p.drawText(
					x,
					textTop + st::notesTreeFont->ascent,
					_expanded.contains(row.rel) ? u"▾"_q : u"▸"_q);
			}
			x += arrowWidth;
			p.setPen(row.dir ? _colors.fg : (row.rel == _current
				? _colors.fg
				: Mix(_colors.fg, _colors.sideBg, 0.15)));
			const auto available = width() - x - st::notesTreePadding.right();
			p.drawText(
				x,
				textTop + st::notesTreeFont->ascent,
				st::notesTreeFont->elided(row.name, available));
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		const auto over = rowAt(e->pos());
		if (_over != over) {
			_over = over;
			setCursor((over >= 0) ? style::cur_pointer : style::cur_default);
			update();
		}
	}

	void leaveEventHook(QEvent *e) override {
		if (_over >= 0) {
			_over = -1;
			update();
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		const auto index = rowAt(e->pos());
		const auto row = (index >= 0) ? &_rows[index] : nullptr;
		if (e->button() == Qt::RightButton) {
			_callbacks.menu(
				row ? row->rel : QString(),
				row ? row->dir : true,
				e->globalPos());
			return;
		} else if (e->button() != Qt::LeftButton || !row) {
			return;
		}
		if (row->dir) {
			const auto rel = row->rel;
			if (_expanded.contains(rel)) {
				_expanded.remove(rel);
			} else {
				_expanded.insert(rel);
			}
			refresh();
		} else {
			_callbacks.open(row->rel);
		}
	}

private:
	struct Row {
		QString rel;
		QString name;
		int depth = 0;
		bool dir = false;
	};

	[[nodiscard]] int rowAt(QPoint point) const {
		const auto y = point.y() - st::notesTreePadding.top();
		if (y < 0) {
			return -1;
		}
		const auto index = y / st::notesTreeRowHeight;
		return (index < int(_rows.size())) ? index : -1;
	}

	void appendDir(const QString &rel, int depth) {
		const auto path = rel.isEmpty() ? Folder() : Absolute(rel);
		_watcher.addPath(path);
		const auto entries = QDir(path).entryInfoList(
			QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
			QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
		for (const auto &entry : entries) {
			const auto name = entry.fileName();
			if (name.startsWith('.')) {
				continue;
			}
			const auto dir = entry.isDir();
			if (!dir && !name.endsWith(kNoteExtension, Qt::CaseInsensitive)) {
				continue;
			}
			const auto child = Join(rel, name);
			_rows.push_back({
				.rel = child,
				.name = dir ? name : Title(child),
				.depth = depth,
				.dir = dir,
			});
			if (dir && _expanded.contains(child)) {
				appendDir(child, depth + 1);
			}
		}
	}

	const Callbacks _callbacks;
	Colors _colors;
	std::vector<Row> _rows;
	base::flat_set<QString> _expanded;
	QString _current;
	int _over = -1;
	QFileSystemWatcher _watcher;
	base::Timer _refreshTimer;

};

// --- tabs --------------------------------------------------------------------

class Tabs final : public Ui::RpWidget {
public:
	struct Callbacks {
		Fn<void(int)> select;
		Fn<void(int)> close;
	};

	Tabs(QWidget *parent, Callbacks callbacks)
	: RpWidget(parent)
	, _callbacks(std::move(callbacks)) {
		setMouseTracking(true);
		resize(width(), st::notesTabHeight);
	}

	void setColors(const Colors &colors) {
		_colors = colors;
		update();
	}

	void setTabs(const QStringList &tabs, int current) {
		_tabs = tabs;
		_current = current;
		_over = -1;
		update();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		p.fillRect(rect(), _colors.sideBg);
		p.setFont(st::notesTabFont);
		auto hq = PainterHighQualityEnabler(p);
		for (auto i = 0; i != int(_tabs.size()); ++i) {
			const auto r = tabRect(i);
			if (r.left() >= width()) {
				break;
			}
			if (i == _current) {
				p.setPen(Qt::NoPen);
				p.setBrush(_colors.bg);
				p.drawRoundedRect(r.adjusted(0, 4, 0, 6), 7, 7);
			} else if (i == _over) {
				p.setPen(Qt::NoPen);
				p.setBrush(_colors.rowOver);
				p.drawRoundedRect(r.adjusted(0, 4, 0, -2), 7, 7);
			}
			const auto close = closeRect(i);
			p.setPen((i == _current) ? _colors.fg : _colors.sub);
			const auto textRect = QRect(
				r.left() + st::notesTabPadding,
				r.top(),
				close.left() - r.left() - st::notesTabPadding - 4,
				r.height());
			p.drawText(
				textRect,
				st::notesTabFont->elided(Title(_tabs[i]), textRect.width()),
				style::al_left);
			if (i == _current || i == _over) {
				p.setPen(QPen(
					(_overClose && i == _over) ? _colors.fg : _colors.sub,
					style::ConvertScaleExact(1.4)));
				const auto m = close.marginsRemoved(QMargins(4, 4, 4, 4));
				p.drawLine(m.topLeft(), m.bottomRight());
				p.drawLine(m.topRight(), m.bottomLeft());
			}
		}
		p.setPen(_colors.line);
		p.drawLine(0, height() - 1, width(), height() - 1);
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		const auto over = tabAt(e->pos());
		const auto overClose = (over >= 0)
			&& closeRect(over).contains(e->pos());
		if (_over != over || _overClose != overClose) {
			_over = over;
			_overClose = overClose;
			setCursor((over >= 0) ? style::cur_pointer : style::cur_default);
			update();
		}
	}

	void leaveEventHook(QEvent *e) override {
		_over = -1;
		_overClose = false;
		update();
	}

	void mousePressEvent(QMouseEvent *e) override {
		const auto index = tabAt(e->pos());
		if (index < 0) {
			return;
		}
		if (e->button() == Qt::MiddleButton
			|| (e->button() == Qt::LeftButton
				&& closeRect(index).contains(e->pos()))) {
			_callbacks.close(index);
		} else if (e->button() == Qt::LeftButton) {
			_callbacks.select(index);
		}
	}

private:
	[[nodiscard]] int tabWidth(int index) const {
		const auto text = st::notesTabFont->width(Title(_tabs[index]));
		return std::min(
			st::notesTabMaxWidth,
			st::notesTabPadding * 2 + text + 4 + st::notesTabCloseSize);
	}

	[[nodiscard]] QRect tabRect(int index) const {
		auto left = 6;
		for (auto i = 0; i != index; ++i) {
			left += tabWidth(i) + 2;
		}
		return QRect(left, 0, tabWidth(index), height());
	}

	[[nodiscard]] QRect closeRect(int index) const {
		const auto r = tabRect(index);
		const auto size = st::notesTabCloseSize;
		return QRect(
			r.right() - st::notesTabPadding / 2 - size,
			r.top() + (r.height() - size) / 2 + 1,
			size,
			size);
	}

	[[nodiscard]] int tabAt(QPoint point) const {
		for (auto i = 0; i != int(_tabs.size()); ++i) {
			if (tabRect(i).contains(point)) {
				return i;
			}
		}
		return -1;
	}

	const Callbacks _callbacks;
	Colors _colors;
	QStringList _tabs;
	int _current = -1;
	int _over = -1;
	bool _overClose = false;

};

} // namespace

// --- panel -------------------------------------------------------------------

class Panel final : public Ui::RpWidget {
public:
	Panel(QWidget *parent, not_null<Window::SessionController*> controller);
	~Panel();

	void setCompact(bool compact);

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;

private:
	[[nodiscard]] bool treeShown() const;
	[[nodiscard]] int treeWidth() const;
	[[nodiscard]] QRect splitterRect() const;
	void setTreeShown(bool shown);
	void applyAppearance();
	void updateGeometries();
	void updateTabs();
	void folderChanged();

	void open(const QString &rel);
	void select(int index);
	void closeTab(int index);
	void loadCurrent();
	void saveNow();
	void rememberCursor();
	void fileChanged();

	void showMenu(const QString &rel, bool dir, QPoint global);
	void newNote(const QString &dir);
	void newFolder(const QString &dir);
	void rename(const QString &rel);
	void remove(const QString &rel);
	void moved(const QString &from, const QString &to);

	const not_null<Window::SessionController*> _controller;
	bool _compact = false;
	Colors _colors;

	object_ptr<Ui::IconButton> _treeToggle;
	object_ptr<Ui::IconButton> _new;
	object_ptr<Ui::IconButton> _settings;
	object_ptr<Ui::IconButton> _close;
	object_ptr<Ui::ScrollArea> _treeScroll;
	QPointer<Tree> _tree;
	object_ptr<Tabs> _tabs;
	Editor *_editor = nullptr;
	Highlighter *_highlighter = nullptr;

	QString _current;
	bool _dirty = false;
	bool _loading = false;
	base::flat_map<QString, std::pair<int, int>> _positions;
	base::Timer _saveTimer;
	QFileSystemWatcher _fileWatcher;
	QString _lastSaved;

	bool _splitterDrag = false;
	int _splitterStart = 0;
	int _splitterStartWidth = 0;
	base::unique_qptr<Ui::PopupMenu> _menu;

};

Panel::Panel(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: RpWidget(parent)
, _controller(controller)
, _treeToggle(this, st::notesHeaderButton)
, _new(this, st::notesHeaderButton)
, _settings(this, st::notesHeaderButton)
, _close(this, st::notesHeaderButton)
, _treeScroll(this, st::defaultSolidScroll)
, _tabs(this, Tabs::Callbacks{
	.select = [=](int index) { select(index); },
	.close = [=](int index) { closeTab(index); },
})
, _saveTimer([=] { saveNow(); }) {
	setMouseTracking(true);
	_new->setIconOverride(&st::notesNewIcon, &st::notesNewIconOver);
	_settings->setIconOverride(
		&st::notesSettingsIcon,
		&st::notesSettingsIconOver);
	_close->setIconOverride(&st::notesCloseIcon, &st::notesCloseIconOver);

	_treeToggle->setClickedCallback([=] { setTreeShown(!treeShown()); });
	_new->setClickedCallback([=] { newNote(ParentOf(_current)); });
	_settings->setClickedCallback([=] {
		_controller->show(Box(SettingsBox));
	});
	_close->setClickedCallback([] { SetShown(false); });

	_tree = _treeScroll->setOwnedWidget(object_ptr<Tree>(
		_treeScroll.data(),
		Tree::Callbacks{
			.open = [=](QString rel) { open(rel); },
			.menu = [=](QString rel, bool dir, QPoint global) {
				showMenu(rel, dir, global);
			},
		}));

	_editor = new Editor(this);
	_editor->saveRequested = [=] { saveNow(); };
	_highlighter = new Highlighter(_editor->document());
	QObject::connect(_editor, &QPlainTextEdit::textChanged, [=] {
		if (_loading || _current.isEmpty()) {
			return;
		}
		_dirty = true;
		_saveTimer.callOnce(kSaveDelay);
	});
	QObject::connect(
		&_fileWatcher,
		&QFileSystemWatcher::fileChanged,
		[=] { fileChanged(); });

	applyAppearance();
	rpl::merge(
		style::PaletteChanged(),
		AppearanceChanges()
	) | rpl::on_next([=] {
		applyAppearance();
	}, lifetime());
	FolderChanges() | rpl::on_next([=] {
		folderChanged();
	}, lifetime());

	// Restore the tabs of the last session.
	const auto &settings = Current();
	auto tabs = QStringList();
	for (const auto &tab : settings.tabs) {
		if (Inside(tab) && QFile::exists(Absolute(tab))) {
			tabs.push_back(tab);
		}
	}
	Current().tabs = tabs;
	const auto current = tabs.contains(settings.current)
		? settings.current
		: tabs.isEmpty()
		? QString()
		: tabs.front();
	if (!current.isEmpty()) {
		open(current);
	} else {
		updateTabs();
		loadCurrent();
	}
}

Panel::~Panel() {
	saveNow();
	rememberCursor();
	SaveNow();
}

void Panel::setCompact(bool compact) {
	if (_compact != compact) {
		_compact = compact;
		updateGeometries();
		update();
	}
}

bool Panel::treeShown() const {
	return _compact ? Current().treeShownCompact : Current().treeShownWide;
}

int Panel::treeWidth() const {
	const auto saved = Current().treeWidth
		? style::ConvertScale(Current().treeWidth)
		: st::notesTreeDefaultWidth;
	return std::clamp(saved, st::notesTreeMinWidth, std::max(
		st::notesTreeMinWidth,
		width() / 2));
}

QRect Panel::splitterRect() const {
	if (!treeShown()) {
		return QRect();
	}
	const auto x = (_compact ? 1 : 0) + treeWidth();
	return QRect(x - 3, st::notesHeaderHeight, 6, height());
}

void Panel::setTreeShown(bool shown) {
	if (_compact) {
		Current().treeShownCompact = shown;
	} else {
		Current().treeShownWide = shown;
	}
	SaveDelayed();
	updateGeometries();
	update();
}

void Panel::applyAppearance() {
	_colors = ComputeColors(Current().theme);
	const auto size = Current().fontSize;
	_editor->setFont(BaseFont(size));
	auto palette = _editor->palette();
	palette.setColor(QPalette::Base, _colors.bg);
	palette.setColor(QPalette::Window, _colors.bg);
	palette.setColor(QPalette::Text, _colors.fg);
	palette.setColor(QPalette::Highlight, _colors.selection);
	palette.setColor(QPalette::HighlightedText, _colors.fg);
	palette.setColor(QPalette::PlaceholderText, _colors.sub);
	_editor->setPalette(palette);
	_editor->viewport()->setPalette(palette);
	const auto handle = Mix(_colors.bg, _colors.fg, 0.25);
	_editor->verticalScrollBar()->setStyleSheet(
		u"QScrollBar:vertical{background:transparent;width:10px;margin:2px;}"
		"QScrollBar::handle:vertical{background:%1;border-radius:3px;"
		"min-height:32px;}"
		"QScrollBar::add-line,QScrollBar::sub-line{height:0;}"
		"QScrollBar::add-page,QScrollBar::sub-page{background:transparent;}"_q
			.arg(handle.name()));
	_editor->document()->setDocumentMargin(
		style::ConvertScale(st::notesEditorPadding.left() / 2));
	_editor->setTabStopDistance(
		QFontMetricsF(_editor->font()).horizontalAdvance(' ') * 4);
	_editor->setPlaceholderText(u"Start writing…"_q);
	_highlighter->setStyle(_colors, size);
	_tree->setColors(_colors);
	_tabs->setColors(_colors);
	update();
}

void Panel::resizeEvent(QResizeEvent *e) {
	updateGeometries();
}

void Panel::updateGeometries() {
	const auto left = _compact ? st::lineWidth : 0;
	const auto header = st::notesHeaderHeight;
	_treeToggle->moveToLeft(left + 4, 0);
	auto right = 4;
	_close->moveToRight(right, 0);
	right += _close->width();
	_settings->moveToRight(right, 0);
	right += _settings->width();
	_new->moveToRight(right, 0);

	const auto tree = treeShown();
	const auto treeW = tree ? treeWidth() : 0;
	_treeScroll->setVisible(tree);
	if (tree) {
		_treeScroll->setGeometry(left, header, treeW, height() - header);
		_tree->resizeToWidth(treeW);
	}
	const auto contentLeft = left + treeW + (tree ? st::lineWidth : 0);
	const auto contentWidth = std::max(width() - contentLeft, 0);
	const auto tabsShown = !Current().tabs.isEmpty();
	_tabs->setVisible(tabsShown);
	auto top = header;
	if (tabsShown) {
		_tabs->setGeometry(contentLeft, top, contentWidth, st::notesTabHeight);
		top += st::notesTabHeight;
	}
	const auto padding = _compact
		? style::margins(8, 6, 4, 6)
		: st::notesEditorPadding;
	_editor->setGeometry(
		contentLeft + padding.left(),
		top + padding.top(),
		std::max(contentWidth - padding.left() - padding.right(), 0),
		std::max(height() - top - padding.top() - padding.bottom(), 0));
	_editor->setVisible(!_current.isEmpty());
}

void Panel::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto left = _compact ? st::lineWidth : 0;
	p.fillRect(rect(), _colors.bg);
	p.fillRect(0, 0, width(), st::notesHeaderHeight, _colors.sideBg);
	if (_compact) {
		p.fillRect(0, 0, st::lineWidth, height(), _colors.line);
	}
	p.fillRect(
		0,
		st::notesHeaderHeight - st::lineWidth,
		width(),
		st::lineWidth,
		_colors.line);
	if (treeShown()) {
		p.fillRect(
			left + treeWidth(),
			st::notesHeaderHeight,
			st::lineWidth,
			height(),
			_colors.line);
	}
	const auto titleLeft = _treeToggle->x() + _treeToggle->width() + 6;
	const auto titleRight = _new->x() - 6;
	if (titleRight > titleLeft) {
		p.setFont(st::notesTitleFont);
		p.setPen(_colors.fg);
		const auto title = _current.isEmpty() ? u"Notes"_q : Title(_current);
		p.drawText(
			QRect(titleLeft, 0, titleRight - titleLeft, st::notesHeaderHeight),
			st::notesTitleFont->elided(title, titleRight - titleLeft),
			style::al_left);
	}
	if (_current.isEmpty()) {
		const auto contentLeft = left
			+ (treeShown() ? treeWidth() + st::lineWidth : 0);
		p.setFont(st::normalFont);
		p.setPen(_colors.sub);
		p.drawText(
			QRect(
				contentLeft,
				st::notesHeaderHeight,
				width() - contentLeft,
				height() - st::notesHeaderHeight),
			u"Create a note with the button above\nor pick one in the list."_q,
			style::al_center);
	}
}

void Panel::mousePressEvent(QMouseEvent *e) {
	if (e->button() == Qt::LeftButton
		&& splitterRect().contains(e->pos())) {
		_splitterDrag = true;
		_splitterStart = e->globalPos().x();
		_splitterStartWidth = treeWidth();
	}
}

void Panel::mouseMoveEvent(QMouseEvent *e) {
	if (_splitterDrag) {
		const auto width = _splitterStartWidth
			+ (e->globalPos().x() - _splitterStart);
		Current().treeWidth = std::max(
			int(std::round(width * 100. / style::Scale())),
			1);
		updateGeometries();
		update();
		return;
	}
	setCursor(splitterRect().contains(e->pos())
		? style::cur_sizehor
		: style::cur_default);
}

void Panel::mouseReleaseEvent(QMouseEvent *e) {
	if (_splitterDrag) {
		_splitterDrag = false;
		SaveDelayed();
	}
}

void Panel::updateTabs() {
	const auto &tabs = Current().tabs;
	_tabs->setTabs(tabs, int(tabs.indexOf(_current)));
	_tree->setCurrent(_current);
	updateGeometries();
	update();
}

void Panel::open(const QString &rel) {
	if (!Inside(rel)) {
		return;
	}
	if (_current != rel) {
		saveNow();
		rememberCursor();
	}
	auto &tabs = Current().tabs;
	if (!tabs.contains(rel)) {
		const auto at = tabs.indexOf(_current);
		tabs.insert((at >= 0) ? (at + 1) : tabs.size(), rel);
	}
	_current = rel;
	Current().current = rel;
	SaveDelayed();
	updateTabs();
	loadCurrent();
	_editor->setFocus();
}

void Panel::select(int index) {
	const auto &tabs = Current().tabs;
	if (index >= 0 && index < tabs.size()) {
		open(tabs[index]);
	}
}

void Panel::closeTab(int index) {
	auto &tabs = Current().tabs;
	if (index < 0 || index >= tabs.size()) {
		return;
	}
	const auto closing = tabs[index];
	if (closing == _current) {
		saveNow();
		rememberCursor();
	}
	tabs.removeAt(index);
	if (closing == _current) {
		_current = tabs.isEmpty()
			? QString()
			: tabs[std::min(int(index), int(tabs.size()) - 1)];
		Current().current = _current;
		updateTabs();
		loadCurrent();
	} else {
		updateTabs();
	}
	SaveDelayed();
}

void Panel::loadCurrent() {
	const auto watched = _fileWatcher.files();
	if (!watched.isEmpty()) {
		_fileWatcher.removePaths(watched);
	}
	_dirty = false;
	_loading = true;
	if (_current.isEmpty()) {
		_editor->clear();
		_loading = false;
		updateGeometries();
		update();
		return;
	}
	const auto path = Absolute(_current);
	auto file = QFile(path);
	auto text = QString();
	if (file.open(QIODevice::ReadOnly)) {
		text = QString::fromUtf8(file.readAll());
		file.close();
	}
	_lastSaved = text;
	_editor->setPlainText(text);
	_loading = false;
	_fileWatcher.addPath(path);
	if (const auto i = _positions.find(_current); i != end(_positions)) {
		auto cursor = _editor->textCursor();
		cursor.setPosition(std::min(i->second.first, int(text.size())));
		_editor->setTextCursor(cursor);
		_editor->verticalScrollBar()->setValue(i->second.second);
	}
	updateGeometries();
	update();
}

void Panel::rememberCursor() {
	if (!_current.isEmpty()) {
		_positions[_current] = {
			_editor->textCursor().position(),
			_editor->verticalScrollBar()->value(),
		};
	}
}

void Panel::saveNow() {
	_saveTimer.cancel();
	if (!_dirty || _current.isEmpty()) {
		return;
	}
	const auto text = _editor->toPlainText();
	const auto path = Absolute(_current);
	QDir().mkpath(QFileInfo(path).absolutePath());
	auto file = QSaveFile(path);
	if (file.open(QIODevice::WriteOnly)) {
		file.write(text.toUtf8());
		if (file.commit()) {
			_dirty = false;
			_lastSaved = text;
		}
	}
	// QSaveFile replaces the file, the watcher has to follow the new one.
	if (!_fileWatcher.files().contains(path)) {
		_fileWatcher.addPath(path);
	}
}

void Panel::fileChanged() {
	if (_current.isEmpty()) {
		return;
	}
	const auto path = Absolute(_current);
	if (!QFile::exists(path)) {
		return; // Being replaced, or deleted outside: keep the text.
	}
	if (!_fileWatcher.files().contains(path)) {
		_fileWatcher.addPath(path);
	}
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto text = QString::fromUtf8(file.readAll());
	if (text == _lastSaved || _dirty) {
		return; // Our own write, or local edits win until they are saved.
	}
	rememberCursor();
	loadCurrent();
}

void Panel::folderChanged() {
	saveNow();
	_current = Current().current;
	_positions.clear();
	_tree->refresh();
	updateTabs();
	loadCurrent();
}

void Panel::showMenu(const QString &rel, bool dir, QPoint global) {
	_menu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::popupMenuWithIcons);
	const auto inDir = dir ? rel : ParentOf(rel);
	_menu->addAction(u"New note"_q, [=] {
		newNote(inDir);
	}, &st::menuIconEdit);
	_menu->addAction(u"New folder"_q, [=] {
		newFolder(inDir);
	}, &st::menuIconAdd);
	if (!rel.isEmpty()) {
		_menu->addSeparator();
		_menu->addAction(u"Rename"_q, [=] {
			rename(rel);
		}, &st::menuIconEdit);
		_menu->addAction(u"Show in folder"_q, [=] {
			File::ShowInFolder(Absolute(rel));
		}, &st::menuIconShowInFolder);
		_menu->addAction(u"Delete"_q, [=] {
			remove(rel);
		}, &st::menuIconDelete);
	}
	_menu->popup(global);
}

void Panel::newNote(const QString &dir) {
	auto name = u"Untitled"_q;
	for (auto i = 1; QFile::exists(Absolute(Join(dir, name + kNoteExtension))); ++i) {
		name = u"Untitled %1"_q.arg(i);
	}
	_controller->show(Box(NameBox, u"New note"_q, name, [=](QString name) {
		if (!name.endsWith(kNoteExtension, Qt::CaseInsensitive)) {
			name += kNoteExtension;
		}
		const auto rel = Join(dir, name);
		const auto path = Absolute(rel);
		if (!Inside(rel) || QFile::exists(path)) {
			return false;
		}
		QDir().mkpath(QFileInfo(path).absolutePath());
		auto file = QFile(path);
		if (!file.open(QIODevice::WriteOnly)) {
			return false;
		}
		file.close();
		_tree->refresh();
		open(rel);
		return true;
	}));
}

void Panel::newFolder(const QString &dir) {
	_controller->show(Box(NameBox, u"New folder"_q, QString(), [=](QString name) {
		const auto rel = Join(dir, name);
		if (!Inside(rel) || QFile::exists(Absolute(rel))) {
			return false;
		}
		if (!QDir().mkpath(Absolute(rel))) {
			return false;
		}
		_tree->setCurrent(Join(rel, QString()));
		_tree->refresh();
		return true;
	}));
}

void Panel::rename(const QString &rel) {
	const auto dir = QFileInfo(Absolute(rel)).isDir();
	const auto initial = dir ? NameOf(rel) : Title(rel);
	_controller->show(Box(NameBox, u"Rename"_q, initial, [=](QString name) {
		if (!dir && !name.endsWith(kNoteExtension, Qt::CaseInsensitive)) {
			name += kNoteExtension;
		}
		const auto to = Join(ParentOf(rel), name);
		if (to == rel) {
			return true;
		}
		if (!Inside(to) || QFile::exists(Absolute(to))) {
			return false;
		}
		if (rel == _current || _current.startsWith(rel + '/')) {
			saveNow();
		}
		if (!QDir().rename(Absolute(rel), Absolute(to))) {
			return false;
		}
		moved(rel, to);
		return true;
	}));
}

void Panel::remove(const QString &rel) {
	const auto dir = QFileInfo(Absolute(rel)).isDir();
	const auto text = dir
		? u"Delete the folder \"%1\" with all its notes? "
			"It will be moved to the trash."_q.arg(NameOf(rel))
		: u"Delete \"%1\"? It will be moved to the trash."_q.arg(Title(rel));
	_controller->show(Ui::MakeConfirmBox({
		.text = text,
		.confirmed = [=](Fn<void()> close) {
			const auto path = Absolute(rel);
			if (!QFile::moveToTrash(path)) {
				if (dir) {
					QDir(path).removeRecursively();
				} else {
					QFile::remove(path);
				}
			}
			auto &tabs = Current().tabs;
			for (auto i = int(tabs.size()) - 1; i >= 0; --i) {
				if (tabs[i] == rel || tabs[i].startsWith(rel + '/')) {
					if (tabs[i] == _current) {
						_dirty = false;
					}
					closeTab(i);
				}
			}
			_tree->refresh();
			close();
		},
		.confirmText = u"Delete"_q,
	}));
}

void Panel::moved(const QString &from, const QString &to) {
	const auto map = [&](const QString &path) {
		return (path == from)
			? to
			: path.startsWith(from + '/')
			? (to + path.mid(from.size()))
			: path;
	};
	auto &tabs = Current().tabs;
	for (auto &tab : tabs) {
		tab = map(tab);
	}
	const auto current = map(_current);
	auto positions = base::flat_map<QString, std::pair<int, int>>();
	for (const auto &[path, position] : _positions) {
		positions.emplace(map(path), position);
	}
	_positions = std::move(positions);
	_tree->renamed(from, to);
	if (current != _current) {
		_current = current;
		Current().current = current;
		rememberCursor();
		loadCurrent();
	}
	SaveDelayed();
	updateTabs();
}

// --- host --------------------------------------------------------------------

Host::Host(
	not_null<Ui::RpWidget*> parent,
	not_null<Window::SessionController*> controller,
	Fn<void()> relayout)
: _parent(parent)
, _controller(controller)
, _relayout(std::move(relayout)) {
	rpl::merge(
		ShownValue() | rpl::skip(1) | rpl::to_empty,
		_controller->mainSectionShownChanges() | rpl::to_empty
	) | rpl::on_next([=] {
		_relayout();
	}, _lifetime);
}

Host::~Host() = default;

void Host::ensurePanel() {
	if (!_panel) {
		_panel = base::make_unique_q<Panel>(_parent, _controller);
		_panel->show();
	}
}

void Host::destroyPanel() {
	_panel = nullptr;
	_resize = nullptr;
}

int Host::layout(QRect area, bool chatShown, bool oneColumn) {
	_areaRight = area.x() + area.width();
	_areaWidth = area.width();

	const auto floating = !Shown() && !chatShown && !oneColumn;
	if (floating) {
		if (!_floating) {
			_floating = base::make_unique_q<Ui::IconButton>(
				_parent,
				st::notesFloatingButton);
			_floating->setClickedCallback([] { SetShown(true); });
			_floating->show();
		}
		_floating->moveToLeft(
			_areaRight - _floating->width() - 4,
			area.y());
		_floating->raise();
	} else {
		_floating = nullptr;
	}

	if (!Shown()) {
		destroyPanel();
		return 0;
	}
	ensurePanel();

	if (oneColumn || !chatShown) {
		_resize = nullptr;
		_panel->setCompact(false);
		_panel->setGeometry(area);
		_panel->raise();
		return 0;
	}
	const auto minimal = st::notesColumnMinWidth;
	const auto maximal = area.width() - st::columnMinimalWidthMain;
	if (maximal < minimal) {
		// No room for both: notes cover the chat until closed.
		_resize = nullptr;
		_panel->setCompact(true);
		_panel->setGeometry(area);
		_panel->raise();
		return 0;
	}
	const auto saved = Current().columnWidth
		? style::ConvertScale(Current().columnWidth)
		: st::notesColumnDefaultWidth;
	const auto width = std::clamp(saved, minimal, maximal);
	_panel->setCompact(true);
	_panel->setGeometry(
		_areaRight - width,
		area.y(),
		width,
		area.height());
	_panel->raise();
	if (!_resize) {
		_resize = base::make_unique_q<Ui::ResizeArea>(_parent);
		_resize->addMoveLeftCallback([=](int globalLeft) {
			const auto right = _parent->mapToGlobal(
				QPoint(_areaRight, 0)).x();
			const auto wanted = std::clamp(
				right - globalLeft,
				st::notesColumnMinWidth,
				std::max(
					st::notesColumnMinWidth,
					_areaWidth - st::columnMinimalWidthMain));
			Current().columnWidth = int(std::round(
				wanted * 100. / style::Scale()));
			_relayout();
		});
		_resize->addMoveFinishedCallback([] { SaveDelayed(); });
		_resize->show();
	}
	_resize->setGeometry(
		_panel->x() - st::historyResizeWidth / 2,
		area.y(),
		st::historyResizeWidth,
		area.height());
	_resize->raise();
	return width;
}

void Host::raise() {
	if (_panel) {
		_panel->raise();
	}
	if (_resize) {
		_resize->raise();
	}
	if (_floating) {
		_floating->raise();
	}
}

} // namespace Xogram::Notes
