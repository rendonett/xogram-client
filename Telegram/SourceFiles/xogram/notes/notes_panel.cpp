// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_panel.h"

#include "xogram/ui/xogram_cards.h"
#include "styles/style_xogram_cards.h"

#include "xogram/notes/notes_ai.h"
#include "xogram/notes/notes_ai_panel.h"
#include "xogram/tour.h"
#include "xogram/notes/notes_clip.h"
#include "xogram/plugins/xogram_plugins.h"
#include "xogram/notes/notes_drawing.h"
#include "xogram/notes/notes_graph.h"
#include "xogram/notes/notes_export.h"
#include "xogram/notes/notes_backup.h"
#include "xogram/notes/notes_canvas.h"
#include "xogram/editor/project.h"
#include "xogram/studio/studio_document.h"
#include "xogram/studio/studio_window.h"
#include "xogram/notes/notes_crypt.h"
#include "xogram/notes/notes_history.h"
#include "xogram/notes/notes_tasks.h"
#include "xogram/notes/notes_templates.h"
#include "xogram/notes/notes_links.h"
#include "xogram/notes/notes_markdown.h"
#include "xogram/notes/notes_math.h"
#include "xogram/notes/notes_reminders.h"
#include "xogram/notes/notes_settings.h"
#include "xogram/appearance/appearance_background.h"
#include "xogram/appearance/appearance_settings.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "base/timer.h"
#include "base/unixtime.h"
#include "chat_helpers/compose/compose_show.h"
#include "data/data_peer.h"
#include "data/data_premium_limits.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "history/history.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/chat/attach/attach_send_files_way.h"
#include "history/view/history_view_schedule_box.h"
#include "main/main_session.h"
#include "menu/menu_send.h"
#include "window/window_peer_menu.h"
#include "core/file_utilities.h"
#include "settings/settings_common.h"
#include "ui/abstract_button.h"
#include "ui/boxes/choose_date_time.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/painter.h"
#include "ui/resize_area.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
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
#include <QtGui/QTextDocumentFragment>
#include <QtCore/QDirIterator>
#include <QtCore/QFileSystemWatcher>
#include <QtCore/QMimeData>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QImageReader>
#include <QtGui/QAbstractTextDocumentLayout>
#include <QtGui/QSyntaxHighlighter>
#include <QtGui/QTextBlock>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QTextEdit>

#include <cmath>

namespace Xogram::Notes {
namespace {

constexpr auto kSaveDelay = crl::time(700);
constexpr auto kRefreshDelay = crl::time(300);
constexpr auto kNoteExtension = ".md";
constexpr auto kLineHeight = 150; // percent, the Obsidian default rhythm

// --- colors ------------------------------------------------------------------

struct Colors {
	QColor bg;
	QColor sideBg;
	QColor fg;
	QColor sub;
	QColor accent;
	QColor link;
	QColor heading;
	QColor code;
	QColor codeBg;
	QColor mark;
	QColor selection;
	QColor line;
	QColor rowOver;
	QColor rowActive;
	bool dark = false;
};

struct ThemeSpec {
	Theme theme = Theme::Telegram;
	QString name;
	QRgb bg = 0;
	QRgb side = 0;
	QRgb fg = 0;
	QRgb sub = 0;
	QRgb accent = 0;
	QRgb link = 0;
	QRgb heading = 0;
	QRgb code = 0;
	QRgb mark = 0;
};

[[nodiscard]] const std::vector<ThemeSpec> &ThemeSpecs() {
	static const auto result = std::vector<ThemeSpec>{
		{ Theme::Light, u"Paper"_q, 0xffffff, 0xf6f6f7, 0x2e3338, 0x8a8f98,
			0x7b5cf0, 0x6c4ee3, 0x1f2328, 0xc7254e, 0xfff0a0 },
		{ Theme::Dark, u"Graphite"_q, 0x1e1e1e, 0x262626, 0xdadada,
			0x8f8f8f, 0xa88bfa, 0xb39dfb, 0xeeeeee, 0xe6a35b, 0x5c4a10 },
		{ Theme::Nord, u"Nord"_q, 0x2e3440, 0x3b4252, 0xd8dee9, 0x8a95ab,
			0x88c0d0, 0x8fbcbb, 0xeceff4, 0xebcb8b, 0x5a5530 },
		{ Theme::Gruvbox, u"Gruvbox"_q, 0x282828, 0x32302f, 0xebdbb2,
			0xa89984, 0xfabd2f, 0x83a598, 0xfbf1c7, 0xfe8019, 0x5f5420 },
		{ Theme::Solarized, u"Solarized"_q, 0xfdf6e3, 0xeee8d5, 0x44555c,
			0x839496, 0x268bd2, 0x268bd2, 0x073642, 0xcb4b16, 0xf3e2a2 },
		{ Theme::Sepia, u"Sepia"_q, 0xf4ecd8, 0xebe1c8, 0x3b3226, 0x8a7c66,
			0xa0522d, 0x9a4a24, 0x2e2519, 0x9b3d1f, 0xf2d675 },
		{ Theme::Rose, u"Rosé"_q, 0xfaf4ed, 0xf2e9e1, 0x575279, 0x9893a5,
			0xd7827e, 0x286983, 0x464261, 0xb4637a, 0xf8dfb4 },
	};
	return result;
}

[[nodiscard]] QString ThemeName(Theme theme) {
	for (const auto &spec : ThemeSpecs()) {
		if (spec.theme == theme) {
			return spec.name;
		}
	}
	return u"Telegram"_q;
}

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
	const auto target = (Luminance(bg) > 0.4)
		? QColor(0, 0, 0)
		: QColor(255, 255, 255);
	for (auto i = 0; i != 10 && Contrast(fg, bg) < minimum; ++i) {
		fg = Mix(fg, target, 0.25);
	}
	return fg;
}

[[nodiscard]] Colors ComputeColors(Theme theme) {
	auto c = Colors();
	const auto &app = Xogram::Appearance::Current();
	const auto forceUnified = app.notes.customColors
		|| (app.notes.syncWithTheme && app.notes.overrideNotesTheme);
	auto found = false;
	if (!forceUnified) {
		for (const auto &spec : ThemeSpecs()) {
			if (spec.theme != theme) {
				continue;
			}
			found = true;
			c.bg = QColor(spec.bg);
			c.sideBg = QColor(spec.side);
			c.fg = QColor(spec.fg);
			c.sub = QColor(spec.sub);
			c.accent = QColor(spec.accent);
			c.link = QColor(spec.link);
			c.heading = QColor(spec.heading);
			c.code = QColor(spec.code);
			c.mark = QColor(spec.mark);
			c.dark = (Luminance(c.bg) < 0.35);
		}
	}
	if (!found) {
		if (app.notes.customColors) {
			c.bg = Opaque(app.notes.surfaceColor);
			c.sideBg = Opaque(app.notes.sidebarColor);
			c.fg = app.notes.textColor;
			c.accent = app.notes.accentColor;
			c.sub = Mix(c.fg, c.bg, 0.42);
			c.link = c.accent;
			c.heading = c.fg;
			c.dark = (Luminance(c.bg) < 0.35);
			c.code = c.dark ? QColor(0xe6, 0xc0, 0x7b) : QColor(0xb0, 0x3a, 0x2e);
			c.mark = c.dark ? QColor(0x6b, 0x5a, 0x1a) : QColor(0xff, 0xe5, 0x80);
		} else {
			c.bg = (app.notes.syncWithTheme && app.palette.enabled)
				? Opaque(app.palette.notesBg)
				: Opaque(st::windowBg->c);
			c.fg = st::windowFg->c;
			c.sub = st::windowSubTextFg->c;
			c.accent = (app.notes.syncWithTheme && app.palette.enabled)
				? app.palette.notesAccent
				: st::windowActiveTextFg->c;
			c.link = c.accent;
			c.heading = c.fg;
			c.dark = (Luminance(c.bg) < 0.35);
			c.sideBg = Mix(c.bg, c.fg, c.dark ? 0.045 : 0.03);
			c.code = c.dark ? QColor(0xe6, 0xc0, 0x7b) : QColor(0xb0, 0x3a, 0x2e);
			c.mark = c.dark ? QColor(0x6b, 0x5a, 0x1a) : QColor(0xff, 0xe5, 0x80);
		}
	}
	// Any theme must stay readable: body text needs a high contrast,
	// secondary text and accents a moderate one.
	c.fg = Readable(c.fg, c.bg, 7.);
	c.heading = Readable(c.heading, c.bg, 7.);
	c.sub = Readable(c.sub, c.bg, 3.5);
	c.accent = Readable(c.accent, c.bg, 3.);
	c.link = Readable(c.link, c.bg, 4.);
	c.codeBg = Mix(c.bg, c.fg, c.dark ? 0.09 : 0.06);
	c.code = Readable(c.code, c.codeBg, 4.5);
	c.selection = Mix(c.bg, c.accent, c.dark ? 0.42 : 0.28);
	c.line = Mix(c.bg, c.fg, 0.1);
	c.rowOver = Mix(c.sideBg, c.fg, c.dark ? 0.07 : 0.05);
	c.rowActive = Mix(c.sideBg, c.accent, c.dark ? 0.3 : 0.2);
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

[[nodiscard]] QFont TitleFont(int size) {
	auto result = BaseFont(size);
	result.setPixelSize(int(std::round(result.pixelSize() * 1.75)));
	result.setWeight(QFont::Bold);
	return result;
}

// --- markdown highlighting ---------------------------------------------------

class Highlighter final : public QSyntaxHighlighter {
public:
	explicit Highlighter(QTextDocument *document)
	: QSyntaxHighlighter(document) {
	}

	void setStyle(const Colors &colors, int fontSize) {
		const auto base = BaseFont(fontSize);
		const auto mono = MonoFont(fontSize);
		const auto scales = std::array<double, 6>{
			1.6, 1.4, 1.22, 1.1, 1.05, 1. };
		for (auto i = 0; i != 6; ++i) {
			auto font = base;
			font.setPixelSize(int(std::round(base.pixelSize() * scales[i])));
			font.setWeight(QFont::Bold);
			_heading[i] = QTextCharFormat();
			_heading[i].setFont(font);
			_heading[i].setForeground(colors.heading);
			_headingMarker[i] = _heading[i];
			_headingMarker[i].setForeground(colors.sub);
		}
		_marker = QTextCharFormat();
		_marker.setForeground(colors.sub);
		_accent = QTextCharFormat();
		_accent.setForeground(colors.accent);
		_bold = QTextCharFormat();
		_bold.setFontWeight(QFont::Bold);
		_bold.setForeground(colors.heading);
		_italic = QTextCharFormat();
		_italic.setFontItalic(true);
		_strike = QTextCharFormat();
		_strike.setFontStrikeOut(true);
		_markFormat = QTextCharFormat();
		_markFormat.setBackground(colors.mark);
		_link = QTextCharFormat();
		_link.setForeground(colors.link);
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
		_reminder = QTextCharFormat();
		_reminder.setForeground(colors.accent);
		_reminder.setBackground(colors.codeBg);
		_reminderPast = _reminder;
		_reminderPast.setForeground(colors.sub);
		_tag = QTextCharFormat();
		_tag.setForeground(colors.sub);
		auto tagFont = base;
		tagFont.setPixelSize(std::max(int(base.pixelSize() * 0.75), 9));
		_tag.setFont(tagFont);
		_tagHidden = QTextCharFormat();
		auto hiddenFont = base;
		hiddenFont.setPixelSize(1);
		_tagHidden.setFont(hiddenFont);
		_tagHidden.setForeground(Qt::transparent);
		_table = QTextCharFormat();
		_table.setFont(mono);
		_tableHeader = _table;
		_tableHeader.setFontWeight(QFont::Bold);
		_tableHeader.setForeground(colors.heading);
		_tablePipe = _table;
		_tablePipe.setForeground(colors.sub);
		_tablePipeHidden = _table;
		_tablePipeHidden.setForeground(Qt::transparent);
		_ruleHidden = QTextCharFormat();
		_ruleHidden.setForeground(Qt::transparent);
		_mathSource = QTextCharFormat();
		_mathSource.setForeground(colors.sub);
		auto mathFont = mono;
		mathFont.setPixelSize(std::max(int(mono.pixelSize() * 0.85), 9));
		_mathSource.setFont(mathFont);
		rehighlight();
	}

	void setActiveBlock(int block) {
		if (_activeBlock == block) {
			return;
		}
		const auto document = this->document();
		const auto was = std::exchange(_activeBlock, block);
		for (const auto number : { was, block }) {
			const auto found = document->findBlockByNumber(number);
			if (!found.isValid()) {
				continue;
			}
			const auto text = found.text();
			if (text.contains('<')
				|| text.contains('|')
				|| text.contains('$')
				|| IsRuleLine(text)) {
				rehighlightBlock(found);
			}
		}
	}

protected:
	void highlightBlock(const QString &full) override {
		_shift = 0;
		auto text = full;
		if (previousBlockState() != 1) {
			if (const auto aligned = FindLineAlignment(full)) {
				const auto till = aligned->innerFrom + aligned->innerLength;
				// Like Obsidian's live preview: the tags show up only
				// on the line being edited.
				const auto &tag = (currentBlock().blockNumber() == _activeBlock)
					? _tag
					: _tagHidden;
				setFormat(0, aligned->innerFrom, tag);
				setFormat(till, int(full.size()) - till, tag);
				_shift = aligned->innerFrom;
				text = full.mid(aligned->innerFrom, aligned->innerLength);
			}
		}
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
			setRange(0, length, _codeBlock);
			setCurrentBlockState(inCode ? 0 : 1);
			return;
		} else if (inCode) {
			setRange(0, length, _codeBlock);
			setCurrentBlockState(1);
			return;
		}
		// $$ ... $$ over several lines: TeX, not Markdown.
		const auto inMath = (previousBlockState() == 2);
		if (text.trimmed() == u"$$"_q) {
			setRange(0, length, _mathSource);
			setCurrentBlockState(inMath ? 0 : 2);
			return;
		} else if (inMath) {
			setRange(0, length, _mathSource);
			setCurrentBlockState(2);
			return;
		}
		setCurrentBlockState(0);

		if (const auto m = heading.match(text); m.hasMatch()) {
			const auto level = int(m.capturedLength(1));
			setRange(0, length, _heading[level - 1]);
			setRange(0, level, _headingMarker[level - 1]);
			return;
		}
		const auto active = (currentBlock().blockNumber() == _activeBlock);
		if (rule.match(text).hasMatch()) {
			// Drawn as a line by the editor, the marks show when editing.
			setRange(0, length, (active || !currentBlock().blockNumber())
				? _marker
				: _ruleHidden);
			return;
		}
		if (IsTableRow(text)) {
			if (IsTableSeparator(text)) {
				setRange(0, length, active ? _tablePipe : _tagHidden);
				return;
			}
			const auto next = currentBlock().next();
			const auto header = next.isValid() && IsTableSeparator(next.text());
			setRange(0, length, header ? _tableHeader : _table);
			for (auto i = 0; i != length; ++i) {
				if (text[i] == '|' && (i == 0 || text[i - 1] != '\\')) {
					setRange(i, 1, active ? _tablePipe : _tablePipeHidden);
				}
			}
			_covered.assign(length, false);
			highlightInline(text);
			return;
		}
		_covered.assign(length, false);
		if (const auto m = quote.match(text); m.hasMatch()) {
			merge(0, length, _quote);
			merge(int(m.capturedEnd()) - 1, 1, _marker);
		}
		if (const auto m = list.match(text); m.hasMatch()) {
			merge(int(m.capturedStart(2)), int(m.capturedLength(2)), _accent);
			if (m.capturedLength(3)) {
				const auto box = int(m.capturedStart(3));
				merge(box, 3, _accent);
				if (text[box + 1] != ' ') {
					const auto from = int(m.capturedEnd(3));
					merge(from, length - from, _done);
				}
			}
		}
		highlightInline(text);
		if (!active && text.contains('$')) {
			for (const auto &span : FindMath(text)) {
				merge(span.from, span.length, _mathSource);
			}
		}
	}

private:
	void setRange(int from, int count, const QTextCharFormat &format) {
		setFormat(from + _shift, count, format);
	}

	void merge(int from, int count, const QTextCharFormat &format) {
		const auto till = std::min(from + count, int(_covered.size()));
		for (auto i = std::max(from, 0); i < till; ++i) {
			auto current = this->format(i + _shift);
			current.merge(format);
			setFormat(i + _shift, 1, current);
		}
	}

	void cover(int from, int count) {
		const auto till = std::min(from + count, int(_covered.size()));
		for (auto i = std::max(from, 0); i < till; ++i) {
			_covered[i] = true;
		}
	}

	[[nodiscard]] bool free(int from, int count) const {
		const auto till = std::min(from + count, int(_covered.size()));
		for (auto i = std::max(from, 0); i < till; ++i) {
			if (_covered[i]) {
				return false;
			}
		}
		return true;
	}

	void highlightInline(const QString &text) {
		static const auto code = QRegularExpression(u"`[^`]+`"_q);
		static const auto bold = QRegularExpression(
			u"(\\*\\*|__)(?=\\S)(.+?)(?<=\\S)\\1"_q);
		static const auto italic = QRegularExpression(
			u"(?<![\\*\\w])([*_])(?=\\S)([^*_]+?)(?<=\\S)\\1(?![\\*\\w])"_q);
		static const auto strike = QRegularExpression(
			u"~~(?=\\S)(.+?)(?<=\\S)~~"_q);
		static const auto mark = QRegularExpression(
			u"==(?=\\S)(.+?)(?<=\\S)=="_q);
		static const auto wiki = QRegularExpression(u"\\[\\[([^\\]]+)\\]\\]"_q);
		static const auto link = QRegularExpression(
			u"\\[([^\\]]+)\\]\\(([^)\\s]*)\\)"_q);
		static const auto url = QRegularExpression(u"https?://[^\\s)\\]>]+"_q);
		static const auto tag = QRegularExpression(
			u"(?<![\\w#/])#[\\p{L}\\p{N}_/-]*\\p{L}[\\p{L}\\p{N}_/-]*"_q);

		auto codes = code.globalMatch(text);
		while (codes.hasNext()) {
			const auto m = codes.next();
			merge(int(m.capturedStart()), int(m.capturedLength()), _code);
			cover(int(m.capturedStart()), int(m.capturedLength()));
		}
		if (const auto stamp = FindReminderStamp(text)) {
			if (free(stamp->from, stamp->length)) {
				const auto past = (stamp->when <= base::unixtime::now());
				merge(stamp->from, stamp->length, past
					? _reminderPast
					: _reminder);
				cover(stamp->from, stamp->length);
			}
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
			const auto from = int(m.capturedStart());
			const auto count = int(m.capturedLength());
			if (!free(from, count)) {
				continue;
			}
			merge(from, count, _marker);
			merge(int(m.capturedStart(1)), int(m.capturedLength(1)), _link);
			cover(from, count);
		}
		auto wikis = wiki.globalMatch(text);
		while (wikis.hasNext()) {
			const auto m = wikis.next();
			const auto from = int(m.capturedStart());
			const auto count = int(m.capturedLength());
			if (!free(from, count)) {
				continue;
			}
			merge(from, count, _marker);
			merge(int(m.capturedStart(1)), int(m.capturedLength(1)), _link);
			cover(from, count);
		}
		auto urls = url.globalMatch(text);
		while (urls.hasNext()) {
			const auto m = urls.next();
			const auto from = int(m.capturedStart());
			const auto count = int(m.capturedLength());
			if (free(from, count)) {
				merge(from, count, _link);
			}
		}
		auto tags = tag.globalMatch(text);
		while (tags.hasNext()) {
			const auto m = tags.next();
			const auto from = int(m.capturedStart());
			const auto count = int(m.capturedLength());
			if (free(from, count)) {
				merge(from, count, _accent);
			}
		}
	}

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
	QTextCharFormat _reminder;
	QTextCharFormat _reminderPast;
	QTextCharFormat _tag;
	QTextCharFormat _tagHidden;
	int _activeBlock = -1;
	QTextCharFormat _table;
	QTextCharFormat _tableHeader;
	QTextCharFormat _tablePipe;
	QTextCharFormat _tablePipeHidden;
	QTextCharFormat _ruleHidden;
	QTextCharFormat _mathSource;
	std::vector<bool> _covered;
	int _shift = 0;

};

// --- formatting --------------------------------------------------------------

enum class Format {
	Heading,
	Bold,
	Italic,
	Strike,
	Highlight,
	Code,
	Link,
	Bullet,
	Numbered,
	Check,
	Quote,
	CodeBlock,
	Reminder, // handled by the panel, it needs a box
	Drawing, // same
	Align, // a menu
};

[[nodiscard]] const QRegularExpression &ListPrefix() {
	static const auto result = QRegularExpression(
		u"^(\\s*)(([-*+]) \\[[ xX]\\] |([-*+]) |(\\d+)([.)]) |> )"_q);
	return result;
}

void ToggleInline(not_null<QTextEdit*> editor, const QString &marker) {
	const auto document = editor->document();
	const auto m = int(marker.size());
	auto cursor = editor->textCursor();
	cursor.beginEditBlock();
	if (!cursor.hasSelection()) {
		cursor.insertText(marker + marker);
		cursor.movePosition(QTextCursor::Left, QTextCursor::MoveAnchor, m);
	} else {
		const auto start = cursor.selectionStart();
		const auto end = cursor.selectionEnd();
		const auto text = cursor.selectedText().replace(
			QChar::ParagraphSeparator,
			QChar('\n'));
		auto before = QTextCursor(document);
		before.setPosition(std::max(0, start - m));
		before.setPosition(start, QTextCursor::KeepAnchor);
		auto after = QTextCursor(document);
		after.setPosition(end);
		after.setPosition(
			std::min(end + m, document->characterCount() - 1),
			QTextCursor::KeepAnchor);
		if (text.size() >= 2 * m
			&& text.startsWith(marker)
			&& text.endsWith(marker)) {
			const auto inner = text.mid(m, text.size() - 2 * m);
			cursor.insertText(inner);
			cursor.setPosition(start);
			cursor.setPosition(start + inner.size(), QTextCursor::KeepAnchor);
		} else if (start >= m
			&& before.selectedText() == marker
			&& after.selectedText() == marker) {
			after.removeSelectedText();
			before.removeSelectedText();
			cursor.setPosition(start - m);
			cursor.setPosition(end - m, QTextCursor::KeepAnchor);
		} else {
			cursor.insertText(marker + text + marker);
			cursor.setPosition(start + m);
			cursor.setPosition(start + m + text.size(), QTextCursor::KeepAnchor);
		}
	}
	cursor.endEditBlock();
	editor->setTextCursor(cursor);
}

[[nodiscard]] std::vector<QTextBlock> SelectedBlocks(
		not_null<QTextEdit*> editor) {
	const auto cursor = editor->textCursor();
	const auto document = editor->document();
	const auto last = document->findBlock(cursor.selectionEnd());
	auto result = std::vector<QTextBlock>();
	for (auto block = document->findBlock(cursor.selectionStart())
		; block.isValid()
		; block = block.next()) {
		result.push_back(block);
		if (block == last) {
			break;
		}
	}
	return result;
}

void ReplaceBlock(const QTextBlock &block, const QString &text) {
	if (block.text() == text) {
		return;
	}
	auto cursor = QTextCursor(block);
	cursor.movePosition(QTextCursor::StartOfBlock);
	cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
	cursor.insertText(text);
}

void ToggleLines(not_null<QTextEdit*> editor, Format format) {
	static const auto heading = QRegularExpression(u"^(#{1,6}) "_q);
	static const auto indent = QRegularExpression(u"^\\s*"_q);
	const auto blocks = SelectedBlocks(editor);
	const auto has = [&](const QString &line) {
		const auto m = ListPrefix().match(line);
		if (!m.hasMatch()) {
			return false;
		}
		switch (format) {
		case Format::Bullet: return !m.captured(4).isEmpty();
		case Format::Check: return !m.captured(3).isEmpty();
		case Format::Numbered: return !m.captured(5).isEmpty();
		case Format::Quote: return m.captured(2) == u"> "_q;
		default: return false;
		}
	};
	auto all = true;
	for (const auto &block : blocks) {
		if (!block.text().trimmed().isEmpty() && !has(block.text())) {
			all = false;
		}
	}
	auto cursor = editor->textCursor();
	cursor.beginEditBlock();
	auto number = 1;
	for (const auto &block : blocks) {
		const auto line = block.text();
		if (format == Format::Heading) {
			const auto m = heading.match(line);
			if (!m.hasMatch()) {
				ReplaceBlock(block, u"# "_q + line);
			} else {
				const auto level = int(m.capturedLength(1));
				const auto body = line.mid(level + 1);
				ReplaceBlock(block, (level >= 3)
					? body
					: (QString(level + 1, '#') + ' ' + body));
			}
			continue;
		}
		if (blocks.size() > 1 && line.trimmed().isEmpty()) {
			continue;
		}
		const auto m = ListPrefix().match(line);
		const auto lead = m.hasMatch()
			? m.captured(1)
			: indent.match(line).captured();
		const auto body = m.hasMatch()
			? line.mid(m.capturedEnd())
			: line.mid(lead.size());
		if (all) {
			ReplaceBlock(block, lead + body);
			continue;
		}
		const auto prefix = (format == Format::Bullet)
			? u"- "_q
			: (format == Format::Check)
			? u"- [ ] "_q
			: (format == Format::Numbered)
			? (QString::number(number++) + u". "_q)
			: u"> "_q;
		ReplaceBlock(block, lead + prefix + body);
	}
	cursor.endEditBlock();
	if (blocks.size() == 1) {
		auto end = QTextCursor(blocks.front());
		end.movePosition(QTextCursor::EndOfBlock);
		editor->setTextCursor(end);
	}
}

void InsertLink(not_null<QTextEdit*> editor) {
	auto cursor = editor->textCursor();
	const auto selected = cursor.selectedText();
	const auto isUrl = selected.startsWith(u"http://"_q)
		|| selected.startsWith(u"https://"_q);
	cursor.beginEditBlock();
	if (isUrl) {
		cursor.insertText(u"[]("_q + selected + ')');
		cursor.movePosition(
			QTextCursor::Left,
			QTextCursor::MoveAnchor,
			int(selected.size()) + 3);
	} else {
		cursor.insertText('[' + selected + u"]()"_q);
		cursor.movePosition(
			QTextCursor::Left,
			QTextCursor::MoveAnchor,
			selected.isEmpty() ? 3 : 1);
	}
	cursor.endEditBlock();
	editor->setTextCursor(cursor);
}

void InsertCodeBlock(not_null<QTextEdit*> editor) {
	auto cursor = editor->textCursor();
	cursor.beginEditBlock();
	if (cursor.hasSelection()) {
		const auto blocks = SelectedBlocks(editor);
		cursor.setPosition(blocks.front().position());
		cursor.setPosition(
			blocks.back().position() + blocks.back().length() - 1,
			QTextCursor::KeepAnchor);
		const auto text = cursor.selectedText().replace(
			QChar::ParagraphSeparator,
			QChar('\n'));
		cursor.insertText(u"```\n"_q + text + u"\n```"_q);
	} else {
		const auto atStart = cursor.atBlockStart();
		cursor.insertText((atStart ? QString() : u"\n"_q) + u"```\n\n```"_q);
		cursor.movePosition(QTextCursor::Up);
	}
	cursor.endEditBlock();
	editor->setTextCursor(cursor);
}

void ApplyFormat(not_null<QTextEdit*> editor, Format format) {
	switch (format) {
	case Format::Bold: ToggleInline(editor, u"**"_q); break;
	case Format::Italic: ToggleInline(editor, u"*"_q); break;
	case Format::Strike: ToggleInline(editor, u"~~"_q); break;
	case Format::Highlight: ToggleInline(editor, u"=="_q); break;
	case Format::Code: ToggleInline(editor, u"`"_q); break;
	case Format::Link: InsertLink(editor); break;
	case Format::CodeBlock: InsertCodeBlock(editor); break;
	case Format::Reminder:
	case Format::Drawing:
	case Format::Align: return;
	case Format::Heading:
	case Format::Bullet:
	case Format::Numbered:
	case Format::Check:
	case Format::Quote: ToggleLines(editor, format); break;
	}
	editor->setFocus();
}

// --- editor ------------------------------------------------------------------

class Editor final : public QTextEdit {
public:
	explicit Editor(QWidget *parent) : QTextEdit(parent) {
		setFrameShape(QFrame::NoFrame);
		setAcceptRichText(false);
		setLineWrapMode(QTextEdit::WidgetWidth);
		setTabChangesFocus(false);
		setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	}

	Fn<void()> saveRequested;
	Fn<void(Format)> formatRequested;
	Fn<QString(const QString &target)> resolveImage;
	Fn<void(const QString &path, QPoint global)> imageClicked;
	Fn<void(const QString &path, QPoint global)> fileClicked;
	Fn<bool(const QMimeData *data)> insertImages;
	Fn<void(LinkHit)> linkActivated;
	Fn<bool(int key)> suggestKey; // true if the link suggestions took it
	Fn<void()> searchRequested;
	Fn<void()> graphRequested;
	Fn<void()> todayRequested;
	Fn<void()> tasksRequested;

	void load(const QString &text) {
		setPlainText(text);
		applyLineHeight();
		refreshEmbeds(true);
		document()->clearUndoRedoStacks();
	}

	[[nodiscard]] bool updatingFormats() const {
		return _updatingFormats;
	}

	void setImageColors(QColor border) {
		_imageBorder = border;
		viewport()->update();
	}

	void dropImageCache(const QString &path = QString()) {
		if (path.isEmpty()) {
			_images.clear();
		} else {
			_images.remove(path);
		}
		refreshEmbeds(false);
		viewport()->update();
	}

	// Pictures are drawn in the space below their line: the line gets
	// a bottom margin, the Markdown text itself stays untouched.
	void refreshEmbeds(bool loading) {
		_embedsQueued = false;
		auto embeds = std::vector<Embed>();
		auto cursor = QTextCursor(document());
		auto started = false;
		auto inCode = false;
		auto mathLines = std::optional<QStringList>(); // inside $$ ... $$
		_updatingFormats = true;
		for (auto block = document()->begin(); block.isValid(); block = block.next()) {
			const auto text = block.text();
			const auto trimmed = text.trimmed();
			if (trimmed.startsWith(u"```"_q) || trimmed.startsWith(u"~~~"_q)) {
				inCode = !inCode;
			}
			auto margin = 0;
			auto alignment = Qt::Alignment(Qt::AlignLeft);
			if (!inCode) {
				if (const auto aligned = FindLineAlignment(text)) {
					alignment = aligned->alignment;
				}
			}
			if (!inCode && resolveImage) {
				if (const auto embed = FindImageEmbed(text)) {
					const auto path = resolveImage(embed->target);
					const auto size = path.isEmpty()
						? QSize()
						: displaySize(path, embed->width);
					if (!size.isEmpty()) {
						margin = size.height() + 2 * st::notesImageSkip;
						embeds.push_back({ block.blockNumber(), path, size });
					}
				} else if (const auto math = mathFor(block, text, mathLines)) {
					const auto logical = math->size()
						/ math->devicePixelRatio();
					const auto size = QSize(
						std::min(logical.width(), viewport()->width()),
						logical.height() * std::min(
							1.,
							viewport()->width() / double(std::max(logical.width(), 1))));
					margin = size.height() + 2 * st::notesImageSkip;
					embeds.push_back({
						.block = block.blockNumber(),
						.size = size,
						.math = *math,
						.display = _mathDisplay,
					});
				} else if (const auto file = FindFileEmbed(text)) {
					// Voice, video, documents: a card under the line.
					const auto path = resolveImage(file->target);
					const auto size = QSize(
						std::min(viewport()->width(), st::notesFileCardWidth),
						st::notesFileCardHeight);
					margin = size.height() + 2 * st::notesImageSkip;
					embeds.push_back({
						.block = block.blockNumber(),
						.path = path,
						.size = size,
						.file = true,
						.name = file->target.section('/', -1),
					});
				}
			}
			const auto current = block.blockFormat();
			if (int(current.bottomMargin()) != margin
				|| (current.alignment() & Qt::AlignHorizontal_Mask)
					!= (alignment & Qt::AlignHorizontal_Mask)) {
				if (!started) {
					started = true;
					// Joined to the edit that added the picture, so a single
					// undo removes both and the undo history stays clean.
					if (!loading && document()->availableUndoSteps() > 0) {
						cursor.joinPreviousEditBlock();
					} else {
						cursor.beginEditBlock();
					}
				}
				auto format = QTextBlockFormat();
				format.setBottomMargin(margin);
				format.setAlignment(alignment);
				QTextCursor(block).mergeBlockFormat(format);
			}
		}
		if (started) {
			cursor.endEditBlock();
		}
		_updatingFormats = false;
		_embeds = std::move(embeds);
		viewport()->update();
	}

	void setSideMargin(int side) {
		if (viewportMargins().left() != side) {
			setViewportMargins(side, 0, side, 0);
		}
	}

	void applyLineHeight() {
		_updatingFormats = true;
		auto cursor = QTextCursor(document());
		cursor.select(QTextCursor::Document);
		auto format = QTextBlockFormat();
		format.setLineHeight(kLineHeight, QTextBlockFormat::ProportionalHeight);
		cursor.mergeBlockFormat(format);
		_updatingFormats = false;
	}

	void queueEmbeds() {
		if (!_embedsQueued) {
			_embedsQueued = true;
			crl::on_main(this, [=] {
				if (_embedsQueued) {
					refreshEmbeds(false);
				}
			});
		}
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		QTextEdit::paintEvent(e);
		_imageRects.clear();
		paintStructure(e->rect());
		if (_embeds.empty()) {
			return;
		}
		auto p = QPainter(viewport());
		auto hq = PainterHighQualityEnabler(p);
		const auto layout = document()->documentLayout();
		const auto shift = QPoint(
			-horizontalScrollBar()->value(),
			-verticalScrollBar()->value());
		const auto clip = e->rect();
		const auto skip = st::notesImageSkip;
		const auto radius = st::notesImageRadius;
		for (const auto &embed : _embeds) {
			const auto block = document()->findBlockByNumber(embed.block);
			if (!block.isValid()) {
				continue;
			}
			const auto rect = layout->blockBoundingRect(block).toRect().translated(shift);
			auto size = embed.size;
			const auto available = rect.width();
			if (size.width() > available && available > 0) {
				size = QSize(
					available,
					std::max(1, size.height() * available / size.width()));
			}
			// The bounding rect ends with the text, the margin follows it.
			const auto align = block.blockFormat().alignment();
			const auto left = (align & Qt::AlignHCenter)
				? (rect.x() + (rect.width() - size.width()) / 2)
				: (align & Qt::AlignRight)
				? (rect.x() + rect.width() - size.width())
				: rect.x();
			const auto target = QRect(
				QPoint(left, rect.y() + rect.height() + skip),
				size);
			if (!embed.math.isNull()) {
				if (target.intersects(clip)) {
					const auto centered = embed.display
						? QRect(
							rect.x() + (rect.width() - size.width()) / 2,
							target.y(),
							size.width(),
							size.height())
						: target;
					p.drawImage(centered, embed.math);
				}
				continue;
			}
			if (embed.file) {
				if (target.intersects(clip)) {
					paintFileCard(p, target, embed);
				}
				if (!embed.path.isEmpty()) {
					_imageRects.emplace_back(target, embed.path);
				}
				continue;
			}
			if (!target.intersects(clip)) {
				_imageRects.emplace_back(target, embed.path);
				continue;
			}
			const auto &image = scaledImage(embed.path, size);
			if (image.isNull()) {
				continue;
			}
			auto path = QPainterPath();
			path.addRoundedRect(target, radius, radius);
			p.save();
			p.setClipPath(path);
			p.drawImage(target, image);
			p.restore();
			if (_imageBorder.isValid()) {
				p.setPen(QPen(_imageBorder, st::lineWidth));
				p.setBrush(Qt::NoBrush);
				p.drawRoundedRect(target, radius, radius);
			}
			_imageRects.emplace_back(target, embed.path);
		}
	}

	[[nodiscard]] std::optional<LinkHit> linkAt(QPoint point) const {
		const auto cursor = cursorForPosition(point);
		const auto block = cursor.block();
		const auto rect = cursorRect(cursor);
		if (!block.isValid() || std::abs(rect.center().y() - point.y()) > rect.height()) {
			return std::nullopt;
		}
		return LinkAt(block.text(), cursor.positionInBlock());
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton
			&& (e->modifiers() & Qt::ControlModifier)
			&& linkActivated) {
			if (const auto hit = linkAt(e->pos())) {
				linkActivated(*hit);
				return;
			}
		}
		if (e->button() == Qt::LeftButton && imageClicked) {
			for (const auto &[rect, path] : _imageRects) {
				if (rect.contains(e->pos())) {
					const auto global = e->globalPosition().toPoint();
					if (IsImageName(path) || !fileClicked) {
						imageClicked(path, global);
					} else {
						fileClicked(path, global);
					}
					return;
				}
			}
		}
		QTextEdit::mousePressEvent(e);
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		QTextEdit::mouseMoveEvent(e);
		const auto over = ranges::any_of(_imageRects, [&](const auto &pair) {
			return pair.first.contains(e->pos());
		}) || ((e->modifiers() & Qt::ControlModifier) && linkAt(e->pos()));
		viewport()->setCursor(over ? Qt::PointingHandCursor : Qt::IBeamCursor);
	}

	void keyPressEvent(QKeyEvent *e) override {
		const auto mods = e->modifiers() & ~Qt::KeypadModifier;
		const auto key = e->key();
		if (suggestKey
			&& (key == Qt::Key_Up
				|| key == Qt::Key_Down
				|| key == Qt::Key_Return
				|| key == Qt::Key_Enter
				|| key == Qt::Key_Tab
				|| key == Qt::Key_Escape)
			&& suggestKey(key)) {
			return;
		}
		if (!isReadOnly() && tableKey(e)) {
			return;
		}
		if (mods == (Qt::ControlModifier | Qt::ShiftModifier)
			&& key == Qt::Key_F
			&& searchRequested) {
			searchRequested();
			return;
		}
		if (mods == Qt::ControlModifier
			&& key == Qt::Key_G
			&& graphRequested) {
			graphRequested();
			return;
		}
		if (mods == (Qt::ControlModifier | Qt::ShiftModifier)
			&& key == Qt::Key_D
			&& todayRequested) {
			todayRequested();
			return;
		}
		if (mods == (Qt::ControlModifier | Qt::ShiftModifier)
			&& key == Qt::Key_T
			&& tasksRequested) {
			tasksRequested();
			return;
		}
		if (e->matches(QKeySequence::Save)) {
			if (saveRequested) {
				saveRequested();
			}
			return;
		} else if (mods == Qt::ControlModifier && formatRequested) {
			const auto format = (key == Qt::Key_B)
				? std::optional(Format::Bold)
				: (key == Qt::Key_I)
				? std::optional(Format::Italic)
				: (key == Qt::Key_K)
				? std::optional(Format::Link)
				: (key == Qt::Key_E)
				? std::optional(Format::Code)
				: (key == Qt::Key_L)
				? std::optional(Format::Check)
				: std::nullopt;
			if (format) {
				formatRequested(*format);
				return;
			}
		} else if (mods == (Qt::ControlModifier | Qt::ShiftModifier)
			&& (key == Qt::Key_X || key == Qt::Key_R || key == Qt::Key_D)
			&& formatRequested) {
			formatRequested((key == Qt::Key_X)
				? Format::Strike
				: (key == Qt::Key_R)
				? Format::Reminder
				: Format::Drawing);
			return;
		}
		if ((key == Qt::Key_Return || key == Qt::Key_Enter)
			&& mods == Qt::NoModifier
			&& continueList()) {
			return;
		} else if (key == Qt::Key_Tab && mods == Qt::NoModifier && indent(false)) {
			return;
		} else if (key == Qt::Key_Backtab && indent(true)) {
			return;
		}
		QTextEdit::keyPressEvent(e);
	}

	bool canInsertFromMimeData(const QMimeData *source) const override {
		return source->hasImage() || QTextEdit::canInsertFromMimeData(source);
	}

	void insertFromMimeData(const QMimeData *source) override {
		if (insertImages && insertImages(source)) {
			return;
		} else if (source->hasText()) {
			insertPlainText(source->text());
		}
	}

private:
	struct Embed;

	// The formulas of a line (or of a $$ block ending on it), rendered.
	std::optional<QImage> mathFor(
			const QTextBlock &block,
			const QString &text,
			std::optional<QStringList> &lines) {
		const auto trimmed = text.trimmed();
		if (trimmed == u"$$"_q) {
			if (!lines) {
				lines = QStringList();
				return std::nullopt;
			}
			const auto tex = lines->join(' ');
			lines = std::nullopt;
			if (tex.trimmed().isEmpty()) {
				return std::nullopt;
			}
			_mathDisplay = true;
			return renderMath(tex, true);
		} else if (lines) {
			lines->push_back(text);
			return std::nullopt;
		}
		if (!text.contains('$')) {
			return std::nullopt;
		}
		const auto spans = FindMath(text);
		if (spans.empty()) {
			return std::nullopt;
		}
		auto images = std::vector<QImage>();
		auto display = false;
		for (const auto &span : spans) {
			images.push_back(renderMath(span.tex, span.display));
			display = display || span.display;
		}
		_mathDisplay = (spans.size() == 1) && display;
		if (images.size() == 1) {
			return images.front();
		}
		const auto ratio = images.front().devicePixelRatio();
		const auto gap = int(16 * ratio);
		auto width = 0;
		auto height = 0;
		for (const auto &image : images) {
			width += image.width() + gap;
			height = std::max(height, image.height());
		}
		auto result = QImage(
			QSize(width, height),
			QImage::Format_ARGB32_Premultiplied);
		result.fill(Qt::transparent);
		auto p = QPainter(&result);
		auto x = 0;
		for (const auto &image : images) {
			p.drawImage(QPoint(x, (height - image.height()) / 2), image);
			x += image.width() + gap;
		}
		p.end();
		result.setDevicePixelRatio(ratio);
		return result;
	}

	QImage renderMath(const QString &tex, bool display) {
		const auto color = palette().color(QPalette::Text);
		const auto key = tex + QChar(display ? '1' : '0')
			+ color.name() + QString::number(font().pixelSize());
		if (const auto i = _mathCache.find(key); i != end(_mathCache)) {
			return i->second;
		}
		auto font = this->font();
		if (font.pixelSize() <= 0) {
			font.setPixelSize(16);
		}
		auto image = RenderMath(
			tex,
			font,
			color,
			display,
			devicePixelRatioF());
		if (_mathCache.size() > 300) {
			_mathCache.clear();
		}
		_mathCache.emplace(key, image);
		return image;
	}

	// Lines (***) and the grid of tables, where the cursor isn't.
	void paintStructure(QRect clip) {
		auto p = QPainter(viewport());
		auto hq = PainterHighQualityEnabler(p);
		const auto layout = document()->documentLayout();
		const auto shift = QPoint(
			-horizontalScrollBar()->value(),
			-verticalScrollBar()->value());
		const auto active = textCursor().blockNumber();
		const auto text = palette().color(QPalette::Text);
		auto line = _imageBorder.isValid() ? _imageBorder : text;
		if (!_imageBorder.isValid()) {
			line.setAlpha(70);
		}
		auto header = text;
		header.setAlpha(18);
		const auto margin = document()->documentMargin();
		auto inCode = false;
		for (auto block = document()->begin(); block.isValid(); block = block.next()) {
			const auto content = block.text();
			const auto trimmed = content.trimmed();
			if (trimmed.startsWith(u"```"_q) || trimmed.startsWith(u"~~~"_q)) {
				inCode = !inCode;
				continue;
			}
			if (inCode) {
				continue;
			}
			const auto rule = IsRuleLine(content) && block.blockNumber() > 0;
			const auto table = !rule && IsTableRow(content);
			if (!rule && !table) {
				continue;
			}
			const auto rect = layout->blockBoundingRect(block).translated(shift);
			if (rect.bottom() < clip.top()) {
				continue;
			} else if (rect.top() > clip.bottom()) {
				break;
			}
			const auto bottom = rect.y() + rect.height()
				- block.blockFormat().bottomMargin();
			if (rule) {
				if (block.blockNumber() == active) {
					continue;
				}
				auto pen = QPen(line, st::lineWidth * 2);
				p.setPen(pen);
				const auto y = rect.y() + (bottom - rect.y()) / 2.;
				p.drawLine(
					QPointF(rect.x() + margin, y),
					QPointF(rect.x() + rect.width() - margin, y));
				continue;
			}
			if (IsTableSeparator(content) || block.blockNumber() == active) {
				continue;
			}
			// The x of every pipe: the middle of its character.
			auto xs = std::vector<double>();
			for (auto i = 0; i != content.size(); ++i) {
				if (content[i] == '|' && (i == 0 || content[i - 1] != '\\')) {
					auto cursor = QTextCursor(block);
					cursor.setPosition(block.position() + i);
					const auto left = cursorRect(cursor).x();
					cursor.setPosition(block.position() + i + 1);
					const auto right = cursorRect(cursor).x();
					xs.push_back((left + right) / 2.);
				}
			}
			if (xs.size() < 2) {
				continue;
			}
			const auto top = rect.y();
			const auto next = block.next();
			const auto isHeader = next.isValid()
				&& IsTableSeparator(next.text());
			if (isHeader) {
				p.fillRect(
					QRectF(xs.front(), top, xs.back() - xs.front(), bottom - top),
					header);
			}
			p.setPen(QPen(line, st::lineWidth));
			for (const auto x : xs) {
				p.drawLine(QPointF(x, top), QPointF(x, bottom));
			}
			const auto previous = block.previous();
			if (!previous.isValid() || !IsTableRow(previous.text())) {
				p.drawLine(QPointF(xs.front(), top), QPointF(xs.back(), top));
			}
			p.drawLine(QPointF(xs.front(), bottom), QPointF(xs.back(), bottom));
		}
	}

	// Tab / Shift+Tab between cells, Enter at the end adds a row.
	bool tableKey(QKeyEvent *e) {
		const auto mods = e->modifiers() & ~Qt::KeypadModifier;
		const auto key = e->key();
		auto cursor = textCursor();
		auto block = cursor.block();
		if (!IsTableRow(block.text()) || cursor.hasSelection()) {
			return false;
		}
		const auto pipes = [](const QString &text) {
			auto result = std::vector<int>();
			for (auto i = 0; i != text.size(); ++i) {
				if (text[i] == '|' && (i == 0 || text[i - 1] != '\\')) {
					result.push_back(i);
				}
			}
			return result;
		};
		const auto goTo = [&](QTextBlock target, int pipe) {
			const auto text = target.text();
			auto at = pipe + 1;
			if (at < text.size() && text[at] == ' ') {
				++at;
			}
			auto moved = QTextCursor(target);
			moved.setPosition(target.position() + std::min(at, int(text.size())));
			setTextCursor(moved);
		};
		const auto addRow = [&](QTextBlock after) {
			const auto columns = std::max(int(TableCells(after.text()).size()), 1);
			auto insert = QTextCursor(after);
			insert.movePosition(QTextCursor::EndOfBlock);
			insert.insertText(u"\n"_q + EmptyTableRow(columns));
			const auto added = after.next();
			goTo(added, pipes(added.text()).front());
		};
		if ((key == Qt::Key_Tab && !mods)
			|| (key == Qt::Key_Backtab)
			|| (key == Qt::Key_Tab && mods == Qt::ShiftModifier)) {
			const auto back = (key == Qt::Key_Backtab) || (mods & Qt::ShiftModifier);
			const auto at = cursor.positionInBlock();
			const auto list = pipes(block.text());
			if (!back) {
				for (auto i = 0; i + 1 < int(list.size()); ++i) {
					if (list[i] >= at) {
						goTo(block, list[i]);
						return true;
					}
				}
				auto next = block.next();
				if (next.isValid() && IsTableSeparator(next.text())) {
					next = next.next();
				}
				if (next.isValid() && IsTableRow(next.text())) {
					goTo(next, pipes(next.text()).front());
				} else {
					addRow(block);
				}
			} else {
				auto cell = -1;
				for (auto i = int(list.size()) - 1; i >= 0; --i) {
					if (list[i] < at - 1) {
						cell = i;
						break;
					}
				}
				if (cell > 0) {
					goTo(block, list[cell - 1]);
				} else {
					auto previous = block.previous();
					if (previous.isValid() && IsTableSeparator(previous.text())) {
						previous = previous.previous();
					}
					if (previous.isValid() && IsTableRow(previous.text())) {
						const auto all = pipes(previous.text());
						goTo(previous, all[std::max(int(all.size()) - 2, 0)]);
					}
				}
			}
			return true;
		}
		if ((key == Qt::Key_Return || key == Qt::Key_Enter)
			&& !mods
			&& cursor.atBlockEnd()) {
			addRow(block);
			return true;
		}
		return false;
	}

	void paintFileCard(QPainter &p, QRect rect, const Embed &embed) {
		const auto fg = palette().color(QPalette::Text);
		auto bg = fg;
		bg.setAlpha(14);
		const auto radius = st::notesImageRadius;
		p.setPen(_imageBorder.isValid()
			? QPen(_imageBorder, st::lineWidth)
			: Qt::NoPen);
		p.setBrush(bg);
		p.drawRoundedRect(rect, radius, radius);

		const auto extension = embed.name.section('.', -1).toLower();
		const auto audio = QStringList{
			u"ogg"_q, u"oga"_q, u"opus"_q, u"mp3"_q, u"m4a"_q, u"flac"_q,
			u"wav"_q, u"aac"_q,
		}.contains(extension);
		const auto video = QStringList{
			u"mp4"_q, u"webm"_q, u"mov"_q, u"mkv"_q, u"avi"_q,
		}.contains(extension);
		const auto glyph = audio
			? QString(QChar(0x266A))
			: video
			? QString(QChar(0x25B6))
			: (extension == u"tgs"_q)
			? QString(QChar(0x2605))
			: QString(QChar(0x2261));
		const auto padding = (rect.height() - st::notesFileCardIcon) / 2;
		const auto icon = QRect(
			rect.x() + padding,
			rect.y() + padding,
			st::notesFileCardIcon,
			st::notesFileCardIcon);
		auto accent = palette().color(QPalette::Highlight);
		p.setPen(Qt::NoPen);
		p.setBrush(accent);
		p.drawEllipse(icon);
		auto font = st::normalFont->f;
		font.setPixelSize(st::notesFileCardIcon / 2);
		p.setFont(font);
		p.setPen(QColor(255, 255, 255));
		p.drawText(icon, Qt::AlignCenter, glyph);

		const auto left = icon.right() + padding;
		const auto width = rect.right() - padding - left;
		const auto &name = st::semiboldFont;
		p.setFont(name);
		p.setPen(fg);
		const auto top = rect.y() + (rect.height()
			- name->height
			- st::normalFont->height) / 2;
		p.drawText(
			QRect(left, top, width, name->height),
			Qt::AlignLeft | Qt::AlignVCenter,
			name->elided(embed.name, width));
		auto sub = fg;
		sub.setAlpha(140);
		p.setPen(sub);
		p.setFont(st::normalFont);
		const auto size = embed.path.isEmpty()
			? qint64(-1)
			: QFileInfo(embed.path).size();
		const auto details = (size <= 0)
			? u"Downloading…"_q
			: (size < 1024 * 1024)
			? u"%1 KB"_q.arg(std::max(qint64(1), size / 1024))
			: u"%1 MB"_q.arg(size / (1024. * 1024.), 0, 'f', 1);
		p.drawText(
			QRect(left, top + name->height, width, st::normalFont->height),
			Qt::AlignLeft | Qt::AlignVCenter,
			details + u" · click to open"_q);
	}

	struct Embed {
		int block = 0;
		QString path;
		QSize size;
		bool file = false;
		QString name; // of a file, also while it is not there yet
		QImage math; // rendered formulas of the line
		bool display = false;
	};
	struct CachedImage {
		qint64 modified = 0;
		QSize natural;
		QImage scaled;
	};

	CachedImage &cached(const QString &path) {
		auto &result = _images[path];
		const auto modified = QFileInfo(path).lastModified().toMSecsSinceEpoch();
		if (result.modified != modified) {
			result = CachedImage{
				.modified = modified,
				.natural = QImageReader(path).size(),
			};
		}
		return result;
	}

	[[nodiscard]] QSize displaySize(const QString &path, int width) {
		const auto natural = cached(path).natural;
		if (natural.isEmpty()) {
			return QSize();
		}
		const auto maxWidth = width ? width : st::notesImageMaxWidth;
		auto w = std::min(natural.width(), maxWidth);
		auto h = std::max(1, natural.height() * w / natural.width());
		if (h > st::notesImageMaxHeight) {
			h = st::notesImageMaxHeight;
			w = std::max(1, natural.width() * h / natural.height());
		}
		return QSize(w, h);
	}

	[[nodiscard]] const QImage &scaledImage(const QString &path, QSize size) {
		auto &entry = cached(path);
		const auto ratio = style::DevicePixelRatio();
		if (entry.scaled.size() != size * ratio) {
			auto reader = QImageReader(path);
			reader.setAutoTransform(true);
			reader.setScaledSize(size * ratio);
			entry.scaled = reader.read();
			entry.scaled.setDevicePixelRatio(ratio);
		}
		return entry.scaled;
	}

	std::vector<Embed> _embeds;
	std::vector<std::pair<QRect, QString>> _imageRects;
	base::flat_map<QString, CachedImage> _images;
	QColor _imageBorder;
	bool _updatingFormats = false;
	bool _mathDisplay = false;
	base::flat_map<QString, QImage> _mathCache;
	bool _embedsQueued = false;

	// Enter inside a list item starts the next item, on an empty item it
	// ends the list, the way Obsidian does.
	bool continueList() {
		auto cursor = textCursor();
		if (cursor.hasSelection()) {
			return false;
		}
		const auto text = cursor.block().text();
		const auto m = ListPrefix().match(text);
		if (!m.hasMatch() || cursor.positionInBlock() < m.capturedEnd()) {
			return false;
		}
		cursor.beginEditBlock();
		if (text.mid(m.capturedEnd()).trimmed().isEmpty()) {
			cursor.movePosition(QTextCursor::StartOfBlock);
			cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
			cursor.removeSelectedText();
		} else {
			auto next = m.captured(1);
			if (!m.captured(3).isEmpty()) {
				next += m.captured(3) + u" [ ] "_q;
			} else if (!m.captured(4).isEmpty()) {
				next += m.captured(4) + ' ';
			} else if (!m.captured(5).isEmpty()) {
				next += QString::number(m.captured(5).toInt() + 1)
					+ m.captured(6)
					+ ' ';
			} else {
				next += u"> "_q;
			}
			cursor.insertBlock();
			cursor.insertText(next);
		}
		cursor.endEditBlock();
		setTextCursor(cursor);
		ensureCursorVisible();
		return true;
	}

	bool indent(bool back) {
		auto cursor = textCursor();
		if (cursor.hasSelection()
			|| !ListPrefix().match(cursor.block().text()).hasMatch()) {
			return false;
		}
		const auto text = cursor.block().text();
		auto edit = QTextCursor(cursor.block());
		edit.beginEditBlock();
		if (!back) {
			edit.insertText(u"\t"_q);
		} else if (text.startsWith('\t')) {
			edit.deleteChar();
		} else {
			auto spaces = 0;
			while (spaces < 4 && spaces < text.size() && text[spaces] == ' ') {
				++spaces;
			}
			for (auto i = 0; i != spaces; ++i) {
				edit.deleteChar();
			}
		}
		edit.endEditBlock();
		return true;
	}

};

// --- small widgets -----------------------------------------------------------

class ToolButton final : public Ui::AbstractButton {
public:
	ToolButton(QWidget *parent, const style::icon &icon, int size)
	: AbstractButton(parent)
	, _icon(icon) {
		resize(size, size);
		setCursor(style::cur_pointer);
	}

	void setColors(QColor fg, QColor fgOver, QColor bgOver) {
		_fg = fg;
		_fgOver = fgOver;
		_bgOver = bgOver;
		update();
	}

	void setActive(bool active) {
		if (_active != active) {
			_active = active;
			update();
		}
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		const auto highlighted = isOver() || isDown() || _active;
		if (highlighted) {
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(_bgOver);
			const auto radius = st::notesRowRadius;
			p.drawRoundedRect(rect(), radius, radius);
		}
		_icon.paint(
			p,
			(width() - _icon.width()) / 2,
			(height() - _icon.height()) / 2,
			width(),
			highlighted ? _fgOver : _fg);
	}

	void onStateChanged(State was, StateChangeSource source) override {
		update();
	}

private:
	const style::icon &_icon;
	QColor _fg;
	QColor _fgOver;
	QColor _bgOver;
	bool _active = false;

};

class PillButton final : public Ui::AbstractButton {
public:
	PillButton(QWidget *parent, const QString &text, const style::icon &icon)
	: AbstractButton(parent)
	, _text(text)
	, _icon(icon) {
		setCursor(style::cur_pointer);
		resize(
			st::notesPillPadding * 2
				+ _icon.width()
				+ st::notesPillIconSkip
				+ st::notesPillFont->width(_text),
			st::notesPillHeight);
	}

	void setColors(QColor bg, QColor bgOver, QColor fg) {
		_bg = bg;
		_bgOver = bgOver;
		_fg = fg;
		update();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		p.setBrush((isOver() || isDown()) ? _bgOver : _bg);
		const auto radius = st::notesPillRadius;
		p.drawRoundedRect(rect(), radius, radius);
		auto x = st::notesPillPadding;
		_icon.paint(p, x, (height() - _icon.height()) / 2, width(), _fg);
		x += _icon.width() + st::notesPillIconSkip;
		p.setPen(_fg);
		p.setFont(st::notesPillFont);
		p.drawText(
			QRect(x, 0, width() - x, height()),
			_text,
			style::al_left);
	}

	void onStateChanged(State was, StateChangeSource source) override {
		update();
	}

private:
	const QString _text;
	const style::icon &_icon;
	QColor _bg;
	QColor _bgOver;
	QColor _fg;

};

// Inline rename field; reports the result once, Escape cancels.
class RenameField final : public QLineEdit {
public:
	RenameField(QWidget *parent, Fn<void(std::optional<QString>)> done)
	: QLineEdit(parent)
	, _done(std::move(done)) {
		setFrame(false);
		QObject::connect(this, &QLineEdit::editingFinished, [=] {
			finish(text().trimmed());
		});
	}

	void setColors(const Colors &colors) {
		auto palette = this->palette();
		palette.setColor(QPalette::Base, colors.bg);
		palette.setColor(QPalette::Text, colors.fg);
		palette.setColor(QPalette::Highlight, colors.selection);
		palette.setColor(QPalette::HighlightedText, colors.fg);
		setPalette(palette);
		const auto padding = st::notesRenamePadding;
		setStyleSheet(u"QLineEdit{border:1px solid %1;border-radius:%2px;"
			"background:%3;padding:%4px %5px;}"_q
			.arg(colors.accent.name())
			.arg(st::notesRenameRadius)
			.arg(colors.bg.name())
			.arg(padding.top())
			.arg(padding.left()));
	}

protected:
	void keyPressEvent(QKeyEvent *e) override {
		if (e->key() == Qt::Key_Escape) {
			finish(std::nullopt);
			return;
		}
		QLineEdit::keyPressEvent(e);
	}

private:
	void finish(std::optional<QString> result) {
		if (_finished) {
			return;
		}
		_finished = true;
		crl::on_main(this, [done = _done, result] { done(result); });
	}

	Fn<void(std::optional<QString>)> _done;
	bool _finished = false;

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
	} else if (IsEncryptedNote(name)) {
		name.chop(QLatin1String(kEncryptedExtension).size());
	} else if (IsCanvasFile(name)) {
		name.chop(QLatin1String(kCanvasExtension).size());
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

// --- settings box ------------------------------------------------------------

class ThemeCard final : public Ui::AbstractButton {
public:
	ThemeCard(QWidget *parent, Theme theme)
	: AbstractButton(parent)
	, _theme(theme) {
		setCursor(style::cur_pointer);
	}

	[[nodiscard]] Theme theme() const {
		return _theme;
	}

	void setSelected(bool selected) {
		_selected = selected;
		update();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto colors = ComputeColors(_theme);
		const auto radius = st::notesThemeCardRadius;
		const auto outer = rect().marginsRemoved({ 1, 1, 1, 1 });
		p.setPen(QPen(
			_selected ? st::windowActiveTextFg->c : st::shadowFg->c,
			_selected ? 2 : 1));
		p.setBrush((isOver() && !_selected)
			? st::windowBgOver->c
			: st::windowBg->c);
		p.drawRoundedRect(outer, radius, radius);

		const auto padding = st::notesThemeCardPadding;
		const auto swatch = QRect(
			QPoint(padding.left(), (height() - st::notesThemeSwatch.height()) / 2),
			st::notesThemeSwatch);
		p.setPen(QPen(colors.line, 1));
		p.setBrush(colors.bg);
		p.drawRoundedRect(swatch, radius / 2, radius / 2);
		p.setPen(Qt::NoPen);
		p.setBrush(colors.sideBg);
		p.drawRect(QRect(
			swatch.x() + 1,
			swatch.y() + 1,
			swatch.width() / 4,
			swatch.height() - 2));
		p.setFont(st::notesThemeSampleFont);
		p.setPen(colors.heading);
		const auto sampleLeft = swatch.x() + swatch.width() / 4 + 4;
		p.drawText(
			QRect(sampleLeft, swatch.y(), swatch.right() - sampleLeft, swatch.height()),
			u"Aa"_q,
			style::al_center);
		p.setBrush(colors.accent);
		const auto dot = st::notesThemeCheckSize / 3;
		p.drawEllipse(QRect(
			swatch.right() - dot - 4,
			swatch.bottom() - dot - 4,
			dot,
			dot));

		const auto textLeft = swatch.right() + padding.left();
		p.setFont(st::notesThemeNameFont);
		p.setPen(st::windowFg->p);
		const auto name = (_theme == Theme::Telegram)
			? u"Telegram"_q
			: ThemeName(_theme);
		p.drawText(
			QRect(textLeft, 0, width() - textLeft - padding.right(), height()),
			st::notesThemeNameFont->elided(
				name,
				width() - textLeft - padding.right()),
			style::al_left);
	}

	void onStateChanged(State was, StateChangeSource source) override {
		update();
	}

private:
	const Theme _theme;
	bool _selected = false;

};

class ThemeGrid final : public Ui::RpWidget {
public:
	explicit ThemeGrid(QWidget *parent) : RpWidget(parent) {
		auto themes = std::vector<Theme>{ Theme::Telegram };
		for (const auto &spec : ThemeSpecs()) {
			themes.push_back(spec.theme);
		}
		for (const auto theme : themes) {
			const auto card = Ui::CreateChild<ThemeCard>(this, theme);
			card->setClickedCallback([=] {
				Current().theme = theme;
				NotifyAppearanceChanged();
				refresh();
			});
			_cards.push_back(card);
		}
		refresh();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto skip = st::notesThemeGridSkip;
		const auto padding = st::boxRowPadding;
		const auto cardWidth = (newWidth - padding.left() - padding.right() - skip) / 2;
		const auto cardHeight = st::notesThemeCardHeight;
		for (auto i = 0; i != int(_cards.size()); ++i) {
			_cards[i]->setGeometry(
				padding.left() + (i % 2) * (cardWidth + skip),
				(i / 2) * (cardHeight + skip),
				cardWidth,
				cardHeight);
		}
		const auto rows = (int(_cards.size()) + 1) / 2;
		return rows * cardHeight + (rows - 1) * skip;
	}

private:
	void refresh() {
		for (const auto card : _cards) {
			card->setSelected(card->theme() == Current().theme);
		}
	}

	std::vector<not_null<ThemeCard*>> _cards;

};

void SettingsBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	box->setTitle(rpl::single(u"Notes settings"_q));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();

	Ui::AddSubsectionTitle(content, rpl::single(u"Theme"_q));
	content->add(object_ptr<ThemeGrid>(content));
	Ui::AddSkip(content);
	Ui::AddDividerText(
		content,
		rpl::single(u"\"Telegram\" follows the chat theme but keeps the text "
			"readable. Pictures in notes are never recolored."_q));

	Ui::AddSkip(content);
	Ui::AddSubsectionTitle(content, rpl::single(u"Editor"_q));
	const auto toggle = [&](const QString &text, bool value, Fn<void(bool)> set) {
		const auto button = ::Settings::AddButtonWithIcon(
			content,
			rpl::single(text),
			st::settingsButtonNoIcon);
		button->toggleOn(rpl::single(value));
		button->toggledChanges() | rpl::on_next([=](bool enabled) {
			set(enabled);
			NotifyAppearanceChanged();
		}, button->lifetime());
	};
	toggle(u"Formatting toolbar"_q, Current().toolbar, [](bool v) {
		Current().toolbar = v;
	});
	toggle(u"Readable line length"_q, Current().readableWidth, [](bool v) {
		Current().readableWidth = v;
	});
	Ui::AddSkip(content);
	Ui::AddSubsectionTitle(content, rpl::single(u"Text size"_q));
	{
		const auto sizes = std::vector<int>{ 13, 15, 17, 20 };
		auto labels = std::vector<QString>();
		for (const auto value : sizes) {
			labels.push_back(u"%1 px"_q.arg(value));
		}
		const auto i = ranges::find(sizes, Current().fontSize);
		const auto chips = content->add(object_ptr<Xogram::Cards::Chips>(
			content,
			std::move(labels),
			(i == end(sizes)) ? 1 : int(i - begin(sizes))));
		const auto sample = content->add(object_ptr<Ui::RpWidget>(content));
		const auto height = [](int size) {
			return size * 3 + st::xoCardPadding.top() + st::xoCardPadding.bottom();
		};
		sample->resize(sample->width(), height(sizes.back()));
		sample->paintRequest() | rpl::on_next([=] {
			auto p = QPainter(sample);
			auto hq = PainterHighQualityEnabler(p);
			const auto &margin = st::xoCardsMargin;
			const auto card = sample->rect().marginsRemoved(
				{ margin.left(), 0, margin.right(), 0 });
			p.setPen(Qt::NoPen);
			p.setBrush(st::windowBgOver);
			p.drawRoundedRect(card, st::xoCardRadius, st::xoCardRadius);
			auto font = st::normalFont->f;
			font.setPixelSize(Current().fontSize);
			p.setFont(font);
			p.setPen(st::windowFg);
			p.drawText(
				card.marginsRemoved(st::xoCardPadding),
				Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap,
				u"Съешь же ещё этих мягких французских булок. "
				"The quick brown fox jumps over the lazy dog."_q);
		}, sample->lifetime());
		chips->chosenChanges() | rpl::on_next([=](int index) {
			Current().fontSize = sizes[index];
			NotifyAppearanceChanged();
			sample->update();
		}, chips->lifetime());
	}

	Ui::AddSkip(content);
	Ui::AddDivider(content);
	Ui::AddSkip(content);
	Ui::AddSubsectionTitle(content, rpl::single(u"Reminders"_q));
	toggle(u"Desktop notifications"_q, Current().remindDesktop, [](bool v) {
		Current().remindDesktop = v;
	});
	toggle(u"Copy to Saved Messages"_q, Current().remindTelegram, [](bool v) {
		Current().remindTelegram = v;
	});
	Ui::AddSkip(content);
	Ui::AddDividerText(
		content,
		rpl::single(u"Write \"⏰ 2026-11-05 10:00\" in any line, or press "
			"the alarm button. With the copy enabled every reminder is also "
			"scheduled as a message to yourself, so it reaches your phone "
			"even when xogram is closed."_q));

	Ui::AddSkip(content);
	const auto folder = content->lifetime().make_state<rpl::variable<QString>>(
		Folder());
	Ui::AddSubsectionTitle(content, rpl::single(u"Sync"_q));
	{
		const auto sync = ::Settings::AddButtonWithIcon(
			content,
			rpl::single(u"The same notes on all computers"_q),
			st::settingsButtonNoIcon);
		sync->toggleOn(rpl::single(SyncEnabled()));
		sync->toggledChanges() | rpl::on_next([=](bool enabled) {
			SetSyncEnabled(controller, enabled);
		}, sync->lifetime());
		Ui::AddSkip(content);
		Ui::AddDividerText(
			content,
			rpl::single(u"Through Saved Messages: after changes a fresh pack "
				"of the notes goes there (the older one is removed), and a "
				"newer pack from another computer is merged in, the newer "
				"copy of a file winning; replaced ones are kept in "
				".xogram/replaced. Turn it on on each computer."_q));
		Ui::AddSkip(content);
	}
	Ui::AddSubsectionTitle(content, rpl::single(u"Folder"_q));
	::Settings::AddButtonWithLabel(
		content,
		rpl::single(u"Choose folder"_q),
		folder->value(),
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
	Ui::AddDividerText(
		content,
		rpl::single(u"Notes are plain Markdown files: the same folder can be "
			"opened in Obsidian or any other editor."_q));
	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
}


// --- links and search --------------------------------------------------------

class LinkSuggest final : public Ui::RpWidget {
public:
	explicit LinkSuggest(QWidget *parent) : RpWidget(parent) {
		setCursor(style::cur_pointer);
		setMouseTracking(true);
		hide();
	}

	Fn<void(QString title)> chosen;

	void setColors(const Colors &colors) {
		_colors = colors;
		update();
	}

	void setItems(QStringList titles, QStringList subs) {
		_titles = std::move(titles);
		_subs = std::move(subs);
		_selected = 0;
		resize(st::notesSuggestWidth, std::max(int(_titles.size()), 1) * st::notesSuggestRow + 2 * st::notesSuggestPadding);
		update();
	}

	[[nodiscard]] bool empty() const {
		return _titles.isEmpty();
	}

	bool key(int key) {
		if (isHidden() || _titles.isEmpty()) {
			return false;
		}
		if (key == Qt::Key_Up || key == Qt::Key_Down) {
			const auto count = int(_titles.size());
			_selected = (_selected + (key == Qt::Key_Up ? count - 1 : 1)) % count;
			update();
			return true;
		} else if (key == Qt::Key_Escape) {
			hide();
			return true;
		}
		if (chosen) {
			chosen(_titles[_selected]);
		}
		return true;
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(QPen(_colors.line, st::lineWidth));
		p.setBrush(_colors.sideBg);
		p.drawRoundedRect(QRectF(rect()).marginsRemoved({ 0.5, 0.5, 0.5, 0.5 }), st::notesRowRadius, st::notesRowRadius);
		const auto padding = st::notesSuggestPadding;
		for (auto i = 0; i != int(_titles.size()); ++i) {
			const auto row = QRect(padding, padding + i * st::notesSuggestRow, width() - 2 * padding, st::notesSuggestRow);
			if (i == _selected) {
				p.setPen(Qt::NoPen);
				p.setBrush(_colors.rowActive);
				p.drawRoundedRect(row, st::notesRowRadius, st::notesRowRadius);
			}
			p.setFont(st::normalFont);
			p.setPen(_colors.fg);
			const auto inner = row.marginsRemoved({ st::notesSuggestPadding * 2, 0, st::notesSuggestPadding * 2, 0 });
			const auto title = st::normalFont->elided(_titles[i], inner.width() * 2 / 3);
			p.drawText(inner, Qt::AlignLeft | Qt::AlignVCenter, title);
			p.setPen(_colors.sub);
			p.drawText(inner, Qt::AlignRight | Qt::AlignVCenter, st::normalFont->elided(_subs.value(i), inner.width() / 3));
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		const auto index = (e->pos().y() - st::notesSuggestPadding) / st::notesSuggestRow;
		if (index >= 0 && index < _titles.size() && index != _selected) {
			_selected = index;
			update();
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (!_titles.isEmpty() && chosen) {
			chosen(_titles[_selected]);
		}
	}

private:
	Colors _colors;
	QStringList _titles;
	QStringList _subs;
	int _selected = 0;

};

class SearchList final : public Ui::RpWidget {
public:
	struct Row {
		enum class Kind {
			Section,
			Note,
			Hit,
			Tag,
			Empty,
		};
		Kind kind = Kind::Empty;
		QString text;
		QString rel;
		int line = -1;
		int count = 0;
	};

	SearchList(QWidget *parent, Fn<void(const Row&)> clicked)
	: RpWidget(parent)
	, _clicked(std::move(clicked)) {
		setMouseTracking(true);
	}

	void setColors(const Colors &colors) {
		_colors = colors;
		update();
	}

	void setRows(std::vector<Row> rows, QString query) {
		_rows = std::move(rows);
		_query = query.simplified().split(' ', Qt::SkipEmptyParts);
		_over = -1;
		resizeToWidth(width());
		update();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		auto result = st::notesTreePadding.top();
		for (const auto &row : _rows) {
			result += rowHeight(row);
		}
		return result + st::notesTreePadding.bottom();
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto clip = e->rect();
		const auto padding = st::notesTreePadding;
		auto y = padding.top();
		for (auto i = 0; i != int(_rows.size()); ++i) {
			const auto &row = _rows[i];
			const auto h = rowHeight(row);
			const auto rect = QRect(padding.left(), y, width() - padding.left() - padding.right(), h);
			y += h;
			if (!rect.intersects(clip)) {
				continue;
			}
			const auto clickable = (row.kind != Row::Kind::Section && row.kind != Row::Kind::Empty);
			if (clickable && i == _over) {
				p.setPen(Qt::NoPen);
				p.setBrush(_colors.rowOver);
				p.drawRoundedRect(rect, st::notesRowRadius, st::notesRowRadius);
			}
			const auto inner = rect.marginsRemoved({ st::notesSuggestPadding * 2, 0, st::notesSuggestPadding * 2, 0 });
			switch (row.kind) {
			case Row::Kind::Section:
				p.setFont(st::semiboldFont);
				p.setPen(_colors.sub);
				p.drawText(inner, Qt::AlignLeft | Qt::AlignBottom, st::semiboldFont->elided(row.text.toUpper(), inner.width()));
				break;
			case Row::Kind::Note:
				p.setFont(st::semiboldFont);
				p.setPen(_colors.fg);
				p.drawText(inner, Qt::AlignLeft | Qt::AlignVCenter, st::semiboldFont->elided(row.text, inner.width()));
				break;
			case Row::Kind::Hit:
				paintHit(p, inner.marginsRemoved({ st::notesSuggestPadding * 2, 0, 0, 0 }), row.text);
				break;
			case Row::Kind::Tag: {
				p.setFont(st::normalFont);
				p.setPen(_colors.accent);
				p.drawText(inner, Qt::AlignLeft | Qt::AlignVCenter, st::normalFont->elided(row.text, inner.width() - st::notesSuggestRow));
				p.setPen(_colors.sub);
				p.drawText(inner, Qt::AlignRight | Qt::AlignVCenter, QString::number(row.count));
			} break;
			case Row::Kind::Empty:
				p.setFont(st::normalFont);
				p.setPen(_colors.sub);
				p.drawText(inner, Qt::AlignLeft | Qt::AlignVCenter, st::normalFont->elided(row.text, inner.width()));
				break;
			}
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		const auto index = rowAt(e->pos());
		if (index != _over) {
			_over = index;
			update();
		}
		const auto clickable = (index >= 0)
			&& (_rows[index].kind != Row::Kind::Section)
			&& (_rows[index].kind != Row::Kind::Empty);
		setCursor(clickable ? style::cur_pointer : style::cur_default);
	}

	void leaveEventHook(QEvent *e) override {
		_over = -1;
		update();
	}

	void mousePressEvent(QMouseEvent *e) override {
		const auto index = rowAt(e->pos());
		if (index >= 0 && _clicked) {
			const auto row = _rows[index];
			_clicked(row);
		}
	}

private:
	[[nodiscard]] int rowHeight(const Row &row) const {
		return (row.kind == Row::Kind::Section)
			? st::notesSearchSectionHeight
			: (row.kind == Row::Kind::Hit)
			? st::notesSearchHitHeight
			: st::notesTreeRowHeight;
	}

	[[nodiscard]] int rowAt(QPoint point) const {
		auto y = st::notesTreePadding.top();
		for (auto i = 0; i != int(_rows.size()); ++i) {
			const auto h = rowHeight(_rows[i]);
			if (point.y() >= y && point.y() < y + h) {
				return i;
			}
			y += h;
		}
		return -1;
	}

	// The snippet around the first match, the matches highlighted.
	void paintHit(QPainter &p, QRect rect, const QString &text) {
		const auto font = st::normalFont;
		auto from = 0;
		for (const auto &word : _query) {
			const auto at = text.indexOf(word, 0, Qt::CaseInsensitive);
			if (at >= 0) {
				from = std::max(int(at) - 12, 0);
				break;
			}
		}
		auto snippet = (from > 0 ? (QString(QChar(0x2026)) + text.mid(from)) : text);
		snippet = font->elided(snippet, rect.width());
		auto x = rect.x();
		const auto baseline = rect.y() + (rect.height() + font->ascent - font->descent) / 2;
		p.setFont(font);
		auto i = 0;
		while (i < snippet.size()) {
			auto matchAt = -1;
			auto matchLength = 0;
			for (const auto &word : _query) {
				const auto at = snippet.indexOf(word, i, Qt::CaseInsensitive);
				if (at >= 0 && (matchAt < 0 || at < matchAt)) {
					matchAt = at;
					matchLength = int(word.size());
				}
			}
			const auto plainTill = (matchAt < 0) ? int(snippet.size()) : matchAt;
			const auto plain = snippet.mid(i, plainTill - i);
			p.setPen(_colors.sub);
			p.drawText(x, baseline, plain);
			x += font->width(plain);
			if (matchAt < 0) {
				break;
			}
			const auto match = snippet.mid(matchAt, matchLength);
			const auto w = font->width(match);
			p.fillRect(QRect(x, rect.y() + st::notesSearchMarkSkip, w, rect.height() - 2 * st::notesSearchMarkSkip), _colors.mark);
			p.setPen(_colors.fg);
			p.drawText(x, baseline, match);
			x += w;
			i = matchAt + matchLength;
		}
	}

	Fn<void(const Row&)> _clicked;
	Colors _colors;
	std::vector<Row> _rows;
	QStringList _query;
	int _over = -1;

};

// --- tree --------------------------------------------------------------------

class Tree final : public Ui::RpWidget {
public:
	struct Callbacks {
		Fn<void(QString)> open;
		Fn<void(QString rel, bool dir, QPoint global)> menu;
		Fn<bool(QString from, QString toDir)> move;
		Fn<bool(QString rel, QString name)> rename;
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
		if (_rename) {
			_rename->setColors(colors);
		}
		update();
	}

	void setCurrent(const QString &rel) {
		_current = rel;
		if (!rel.isEmpty()) {
			_selected = rel;
		}
		if (!expandTo(rel)) {
			update();
		}
	}

	[[nodiscard]] QString selectedDir() const {
		if (_selected.isEmpty()) {
			return QString();
		}
		return QFileInfo(Absolute(_selected)).isDir()
			? _selected
			: ParentOf(_selected);
	}

	void select(const QString &rel) {
		_selected = rel;
		update();
	}

	void collapseAll() {
		_expanded.clear();
		refresh();
	}

	void refresh() {
		_rows.clear();
		const auto watched = _watcher.directories();
		if (!watched.isEmpty()) {
			_watcher.removePaths(watched);
		}
		appendDir(QString(), 0);
		resizeToWidth(width());
		if (_rename) {
			placeRename();
		}
		update();
	}

	void renamed(const QString &from, const QString &to) {
		const auto map = [&](const QString &path) {
			return (path == from)
				? to
				: path.startsWith(from + '/')
				? (to + path.mid(from.size()))
				: path;
		};
		auto expanded = base::flat_set<QString>();
		for (const auto &dir : _expanded) {
			expanded.insert(map(dir));
		}
		_expanded = std::move(expanded);
		_selected = map(_selected);
		refresh();
	}

	void startRename(const QString &rel) {
		expandTo(rel);
		if (rowIndex(rel) < 0) {
			return;
		}
		_renaming = rel;
		_selected = rel;
		const auto dir = QFileInfo(Absolute(rel)).isDir();
		_rename = base::make_unique_q<RenameField>(this, [=](
				std::optional<QString> result) {
			const auto renaming = base::take(_renaming);
			_rename = nullptr;
			if (result && *result != (dir ? NameOf(renaming) : Title(renaming))) {
				_callbacks.rename(renaming, *result);
			}
			update();
		});
		_rename->setColors(_colors);
		_rename->setFont(st::notesTreeFont->f);
		_rename->setText(dir ? NameOf(rel) : Title(rel));
		_rename->selectAll();
		placeRename();
		_rename->show();
		_rename->setFocus();
		update();
	}

	[[nodiscard]] rpl::producer<int> scrollToRequests() const {
		return _scrollTo.events();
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
		auto hq = PainterHighQualityEnabler(p);
		const auto from = std::max(0, (e->rect().top() - top) / rowHeight);
		const auto till = std::min(
			int(_rows.size()),
			(e->rect().bottom() - top) / rowHeight + 1);
		const auto margin = st::notesRowMargin;
		const auto radius = st::notesRowRadius;
		const auto dropIndex = _dragging ? rowIndex(_dropDir) : -1;
		if (_dragging && _dropDir.isEmpty()) {
			p.setPen(QPen(_colors.accent, 1));
			p.setBrush(Qt::NoBrush);
			p.drawRoundedRect(
				rect().marginsRemoved({ margin, margin, margin, margin }),
				radius,
				radius);
		}
		for (auto i = from; i < till; ++i) {
			const auto &row = _rows[i];
			const auto y = top + i * rowHeight;
			const auto rowRect = QRect(margin, y, width() - 2 * margin, rowHeight);
			const auto current = !row.dir && (row.rel == _current);
			if (i == dropIndex) {
				p.setPen(QPen(_colors.accent, 1));
				p.setBrush(_colors.rowActive);
				p.drawRoundedRect(rowRect, radius, radius);
			} else if (current || row.rel == _selected) {
				p.setPen(Qt::NoPen);
				p.setBrush(current ? _colors.rowActive : _colors.rowOver);
				p.drawRoundedRect(rowRect, radius, radius);
			} else if (i == _over && !_dragging) {
				p.setPen(Qt::NoPen);
				p.setBrush(_colors.rowOver);
				p.drawRoundedRect(rowRect, radius, radius);
			}
			auto x = st::notesTreePadding.left() + row.depth * st::notesTreeIndent;
			const auto centerY = y + rowHeight / 2;
			if (row.dir) {
				paintChevron(p, x, centerY, _expanded.contains(row.rel));
			}
			x += st::notesChevronWidth;
			const auto &icon = row.dir
				? st::notesIconNotesFolder
				: st::notesIconNotesFile;
			icon.paint(
				p,
				x,
				centerY - icon.height() / 2,
				width(),
				row.dir ? _colors.accent : _colors.sub);
			x += icon.width() + st::notesRowIconSkip;
			if (row.rel == _renaming) {
				continue;
			}
			p.setPen((current || row.dir)
				? _colors.fg
				: Mix(_colors.fg, _colors.sideBg, 0.15));
			const auto available = width() - x - st::notesTreePadding.right();
			p.drawText(
				QRect(x, y, available, rowHeight),
				st::notesTreeFont->elided(row.name, available),
				style::al_left);
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		const auto over = rowAt(e->pos());
		if (_pressed >= 0 && !_dragging) {
			const auto distance = (e->pos() - _pressPoint).manhattanLength();
			if (distance >= QApplication::startDragDistance()) {
				_dragging = true;
				setCursor(style::cur_sizeall);
			}
		}
		if (_dragging) {
			const auto dir = (over < 0)
				? QString()
				: _rows[over].dir
				? _rows[over].rel
				: ParentOf(_rows[over].rel);
			if (_dropDir != dir) {
				_dropDir = dir;
				update();
			}
			return;
		}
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
		if (e->button() == Qt::RightButton) {
			const auto row = (index >= 0) ? &_rows[index] : nullptr;
			if (row) {
				_selected = row->rel;
				update();
			}
			_callbacks.menu(
				row ? row->rel : QString(),
				row ? row->dir : true,
				e->globalPos());
			return;
		} else if (e->button() != Qt::LeftButton) {
			return;
		}
		_pressed = index;
		_pressPoint = e->pos();
		if (index < 0) {
			_selected = QString();
			update();
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		const auto pressed = std::exchange(_pressed, -1);
		if (std::exchange(_dragging, false)) {
			setCursor(style::cur_default);
			if (pressed < 0 || pressed >= int(_rows.size())) {
				return;
			}
			const auto from = _rows[pressed].rel;
			const auto to = base::take(_dropDir);
			const auto blocked = (to == from)
				|| to.startsWith(from + '/')
				|| (ParentOf(from) == to);
			if (!blocked) {
				_callbacks.move(from, to);
			}
			update();
			return;
		}
		if (pressed < 0
			|| pressed >= int(_rows.size())
			|| pressed != rowAt(e->pos())) {
			return;
		}
		const auto row = _rows[pressed];
		_selected = row.rel;
		if (row.dir) {
			if (_expanded.contains(row.rel)) {
				_expanded.remove(row.rel);
			} else {
				_expanded.insert(row.rel);
			}
			refresh();
		} else {
			update();
			_callbacks.open(row.rel);
		}
	}

	void mouseDoubleClickEvent(QMouseEvent *e) override {
		const auto index = rowAt(e->pos());
		if (index >= 0 && e->button() == Qt::LeftButton) {
			startRename(_rows[index].rel);
		}
	}

private:
	struct Row {
		QString rel;
		QString name;
		int depth = 0;
		bool dir = false;
	};

	void paintChevron(QPainter &p, int x, int centerY, bool expanded) {
		const auto size = st::notesChevronSize;
		const auto cx = x + st::notesChevronWidth / 2;
		auto path = QPainterPath();
		if (expanded) {
			path.moveTo(cx - size, centerY - size / 2);
			path.lineTo(cx, centerY + size / 2);
			path.lineTo(cx + size, centerY - size / 2);
		} else {
			path.moveTo(cx - size / 2, centerY - size);
			path.lineTo(cx + size / 2, centerY);
			path.lineTo(cx - size / 2, centerY + size);
		}
		p.setPen(QPen(
			_colors.sub,
			style::ConvertScaleExact(1.5),
			Qt::SolidLine,
			Qt::RoundCap,
			Qt::RoundJoin));
		p.setBrush(Qt::NoBrush);
		p.drawPath(path);
	}

	[[nodiscard]] int rowAt(QPoint point) const {
		const auto y = point.y() - st::notesTreePadding.top();
		if (y < 0) {
			return -1;
		}
		const auto index = y / st::notesTreeRowHeight;
		return (index < int(_rows.size())) ? index : -1;
	}

	[[nodiscard]] int rowIndex(const QString &rel) const {
		if (rel.isEmpty()) {
			return -1;
		}
		for (auto i = 0; i != int(_rows.size()); ++i) {
			if (_rows[i].rel == rel) {
				return i;
			}
		}
		return -1;
	}

	bool expandTo(const QString &rel) {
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
		}
		return changed;
	}

	void placeRename() {
		const auto index = rowIndex(_renaming);
		if (index < 0) {
			_rename = nullptr;
			return;
		}
		const auto &row = _rows[index];
		const auto left = st::notesTreePadding.left()
			+ row.depth * st::notesTreeIndent
			+ st::notesChevronWidth
			+ st::notesIconNotesFile.width()
			+ st::notesRowIconSkip
			- st::notesRenamePadding.left();
		const auto top = st::notesTreePadding.top()
			+ index * st::notesTreeRowHeight;
		_rename->setGeometry(
			left,
			top + st::notesRenamePadding.top(),
			width() - left - st::notesRowMargin,
			st::notesTreeRowHeight - 2 * st::notesRenamePadding.top());
		_scrollTo.fire_copy(top);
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
			if (!dir
				&& !name.endsWith(kNoteExtension, Qt::CaseInsensitive)
				&& !IsEncryptedNote(name)
				&& !IsCanvasFile(name)) {
				continue;
			}
			const auto child = Join(rel, name);
			_rows.push_back({
				.rel = child,
				.name = dir
					? name
					: IsEncryptedNote(child)
					? (QString::fromUtf8("\xF0\x9F\x94\x92 ") + Title(child))
					: IsCanvasFile(child)
					? (QString::fromUtf8("\xF0\x9F\x97\x82 ") + Title(child))
					: Title(child),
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
	QString _selected;
	QString _renaming;
	base::unique_qptr<RenameField> _rename;
	int _over = -1;
	int _pressed = -1;
	QPoint _pressPoint;
	bool _dragging = false;
	QString _dropDir;
	rpl::event_stream<int> _scrollTo;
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
		const auto radius = st::notesTabRadius;
		for (auto i = 0; i != int(_tabs.size()); ++i) {
			const auto r = tabRect(i);
			if (r.left() >= width()) {
				break;
			}
			if (i == _current) {
				p.setPen(Qt::NoPen);
				p.setBrush(_colors.bg);
				p.drawRoundedRect(r.adjusted(0, radius / 2, 0, radius), radius, radius);
			} else if (i == _over) {
				p.setPen(Qt::NoPen);
				p.setBrush(_colors.rowOver);
				p.drawRoundedRect(r.adjusted(0, radius / 2, 0, -radius / 2), radius, radius);
			}
			const auto close = closeRect(i);
			p.setPen((i == _current) ? _colors.fg : _colors.sub);
			const auto textRect = QRect(
				r.left() + st::notesTabPadding,
				r.top(),
				close.left() - r.left() - st::notesTabPadding,
				r.height());
			p.drawText(
				textRect,
				st::notesTabFont->elided(Title(_tabs[i]), textRect.width()),
				style::al_left);
			if (i == _current || i == _over) {
				p.setPen(QPen(
					(_overClose && i == _over) ? _colors.fg : _colors.sub,
					style::ConvertScaleExact(st::notesTabCloseStroke)));
				const auto m = st::notesTabCloseMargin;
				const auto x = close.marginsRemoved({ m, m, m, m });
				p.drawLine(x.topLeft(), x.bottomRight());
				p.drawLine(x.topRight(), x.bottomLeft());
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
			st::notesTabPadding * 2 + text + st::notesTabCloseSize);
	}

	[[nodiscard]] QRect tabRect(int index) const {
		auto left = st::notesTabsLeft;
		for (auto i = 0; i != index; ++i) {
			left += tabWidth(i) + st::notesTabSkip;
		}
		return QRect(left, 0, tabWidth(index), height());
	}

	[[nodiscard]] QRect closeRect(int index) const {
		const auto r = tabRect(index);
		const auto size = st::notesTabCloseSize;
		return QRect(
			r.right() - st::notesTabPadding / 2 - size,
			r.top() + (r.height() - size) / 2,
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

struct ToolSpec {
	Format format;
	const style::icon *icon;
	QString tooltip;
};

[[nodiscard]] std::vector<ToolSpec> Tools() {
	return {
		{ Format::Heading, &st::notesIconFmtHeading, u"Heading"_q },
		{ Format::Bold, &st::notesIconFmtBold, u"Bold (Ctrl+B)"_q },
		{ Format::Italic, &st::notesIconFmtItalic, u"Italic (Ctrl+I)"_q },
		{ Format::Strike, &st::notesIconFmtStrike, u"Strikethrough (Ctrl+Shift+X)"_q },
		{ Format::Highlight, &st::notesIconFmtHighlight, u"Highlight"_q },
		{ Format::Code, &st::notesIconFmtCode, u"Inline code (Ctrl+E)"_q },
		{ Format::Link, &st::notesIconFmtLink, u"Link (Ctrl+K)"_q },
		{ Format::Bullet, &st::notesIconFmtList, u"Bulleted list"_q },
		{ Format::Numbered, &st::notesIconFmtNumbered, u"Numbered list"_q },
		{ Format::Check, &st::notesIconFmtChecklist, u"Checklist (Ctrl+L)"_q },
		{ Format::Reminder, &st::notesIconAlarm, u"Reminder (Ctrl+Shift+R)"_q },
		{ Format::Drawing, &st::notesIconFmtDraw, u"Drawing (Ctrl+Shift+D)"_q },
		{ Format::Align, &st::notesIconFmtAlignCenter, u"Alignment"_q },
		{ Format::Quote, &st::notesIconFmtQuote, u"Quote"_q },
		{ Format::CodeBlock, &st::notesIconFmtCodeblock, u"Code block"_q },
	};
}

} // namespace

// --- panel -------------------------------------------------------------------

class Panel final : public Ui::RpWidget {
public:
	Panel(QWidget *parent, not_null<Window::SessionController*> controller);
	~Panel();

	void setCompact(bool compact);

protected:
	bool eventFilter(QObject *o, QEvent *e) override;
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;

private:
	[[nodiscard]] bool treeShown() const;
	[[nodiscard]] int treeWidth() const;
	[[nodiscard]] int contentLeft() const;
	[[nodiscard]] QRect splitterRect() const;
	[[nodiscard]] QString targetDir() const;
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
	void renameCurrent(const QString &title);

	void showMenu(const QString &rel, bool dir, QPoint global);
	void showSendMenu();
	struct ReminderTarget {
		bool append = false; // a new task at the end of the note
		int block = 0;
		QString line;
	};
	void showReminders();
	void showReminderBox(ReminderTarget target);
	void addReminder();
	void setLineReminder(
		int block,
		const QString &line,
		const QString &text,
		TimeId when);
	void appendReminder(const QString &text, TimeId when);
	void openRequested();
	void goToLine(int line);
	void normalizeReminder(int block);
	bool applyReminderEdit(
		const QString &rel,
		int line,
		const QString &before,
		const QString &after);
	void applyFormat(Format format);
	[[nodiscard]] QString attachmentsDir() const;
	[[nodiscard]] QString resolveImage(const QString &target);
	[[nodiscard]] QString saveAttachment(const QString &name, const QImage &image);
	bool insertImages(const QMimeData *data);
	void insertEmbeds(const QStringList &names);
	void newDrawing();
	void editDrawing(const QString &path);
	[[nodiscard]] QString StudioProjectPath(const QString &path);
	void showImageMenu(const QString &path, QPoint global);
	void showFileMenu(const QString &path, QPoint global);
	bool appendClip(const QString &rel, const QString &markdown);
	void showAlignMenu();
	void showMoreMenu();
	void toggleAi(bool shown);
	void toggleGraph(bool shown);
	[[nodiscard]] GraphColors graphColors() const;
	[[nodiscard]] AiContext aiContext();
	[[nodiscard]] AiColors aiColors() const;
	void applyAlignment(Qt::Alignment alignment);
	[[nodiscard]] QString textToSend() const;
	void chooseAndSend(bool scheduled);
	void schedule(not_null<Data::Thread*> thread, const QString &markdown);
	void send(
		not_null<Data::Thread*> thread,
		const QString &markdown,
		Api::SendOptions options);
	void newNote();
	void newFolder();
	bool rename(const QString &rel, QString name);
	bool move(const QString &from, const QString &toDir);
	void remove(const QString &rel);
	void moved(const QString &from, const QString &to);

	const not_null<Window::SessionController*> _controller;
	bool _compact = false;
	Colors _colors;

	object_ptr<ToolButton> _treeToggle;
	object_ptr<ToolButton> _new;
	object_ptr<ToolButton> _send;
	object_ptr<ToolButton> _reminders;
	object_ptr<ToolButton> _settings;
	object_ptr<ToolButton> _close;
	object_ptr<ToolButton> _treeNew;
	object_ptr<ToolButton> _treeNewFolder;
	object_ptr<ToolButton> _treeCollapse;
	object_ptr<Ui::ScrollArea> _treeScroll;
	QPointer<Tree> _tree;
	object_ptr<Tabs> _tabs;
	object_ptr<Ui::RpWidget> _toolbar;
	std::vector<not_null<ToolButton*>> _tools;
	std::vector<ToolSpec> _toolSpecs;
	ToolButton *_toolsMore = nullptr;
	ToolButton *_aiTool = nullptr;
	base::unique_qptr<AiPanel> _ai;
	object_ptr<ToolButton> _graphButton = { nullptr };
	base::unique_qptr<GraphView> _graph;
	base::unique_qptr<TasksView> _tasks;
	base::unique_qptr<CanvasView> _canvasView;
	void showCanvas(bool shown);
	void newCanvas();
	void toggleTasks(bool shown);
	void formatTableLeft(int left, int now);
	void insertBlock(const QString &text, int cursorBack);
	void showVersions();
	void exportNote(bool pdf);
	void openToday();
	void showNewMenu(QPoint global);
	void insertTemplate();
	void newFromTemplate();
	void chooseTemplate(Fn<void(QString rel)> chosen);

	// Search sidebar, [[link]] suggestions.
	void setSearchMode(bool enabled, const QString &query = QString());
	void refreshSearch();
	[[nodiscard]] QString textOf(const QString &rel);
	void followLink(const LinkHit &hit);
	void goToHeading(const QString &heading);
	void updateSuggest();
	void insertSuggestion(const QString &title);
	void updateLinksAfterRename(const QString &oldTitle, const QString &newTitle);
	object_ptr<ToolButton> _treeSearch = { nullptr };
	object_ptr<QLineEdit> _searchField = { nullptr };
	object_ptr<Ui::ScrollArea> _searchScroll = { nullptr };
	QPointer<SearchList> _searchList;
	object_ptr<LinkSuggest> _suggest = { nullptr };
	base::Timer _searchTimer;
	bool _searchMode = false;
	base::flat_map<QString, std::pair<qint64, QString>> _textCache;
	object_ptr<QLineEdit> _title;
	object_ptr<PillButton> _emptyNote;
	object_ptr<PillButton> _emptyFolder;
	Editor *_editor = nullptr;
	Highlighter *_highlighter = nullptr;

	QString _current;
	base::flat_map<QString, QString> _resolved;
	int _cursorBlock = -1;
	bool _dirty = false;
	bool _locked = false; // an encrypted note without its password
	base::flat_map<QString, QString> _passwords; // for this session only
	void askUnlock(const QString &rel);
	void encryptCurrent();
	void decryptCurrent();
	void lockCurrent();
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
, _treeToggle(this, st::notesIconNotesTree, st::notesHeaderButtonSize)
, _new(this, st::notesIconNotesNew, st::notesHeaderButtonSize)
, _send(this, st::notesSendIcon, st::notesHeaderButtonSize)
, _reminders(this, st::notesIconAlarm, st::notesHeaderButtonSize)
, _settings(this, st::notesSettingsIcon, st::notesHeaderButtonSize)
, _close(this, st::notesCloseIcon, st::notesHeaderButtonSize)
, _treeNew(this, st::notesIconNotesNew, st::notesToolButtonSize)
, _treeNewFolder(this, st::notesIconNotesFolderNew, st::notesToolButtonSize)
, _treeCollapse(this, st::notesIconNotesCollapse, st::notesToolButtonSize)
, _treeScroll(this, st::defaultSolidScroll)
, _tabs(this, Tabs::Callbacks{
	.select = [=](int index) { select(index); },
	.close = [=](int index) { closeTab(index); },
})
, _toolbar(this)
, _title(this)
, _emptyNote(this, u"New note"_q, st::notesIconNotesNew)
, _emptyFolder(this, u"New folder"_q, st::notesIconNotesFolderNew)
, _saveTimer([=] { saveNow(); }) {
	setMouseTracking(true);

	_treeToggle->setToolTip(u"Show or hide the list"_q);
	_new->setToolTip(u"New note"_q);
	_send->setToolTip(u"Send the note (or the selected text) to a chat"_q);
	_send->setClickedCallback([=] { showSendMenu(); });
	_graphButton.create(this, st::notesIconGraph, st::notesHeaderButtonSize);
	_graphButton->setToolTip(u"Graph of linked notes (Ctrl+G)"_q);
	_graphButton->setClickedCallback([=] {
		toggleGraph(!_graph || _graph->isHidden());
	});
	_reminders->setToolTip(u"Reminders"_q);
	_reminders->setClickedCallback([=] { showReminders(); });
	_settings->setToolTip(u"Notes settings"_q);
	_close->setToolTip(u"Close notes"_q);
	_treeNew->setToolTip(u"New note"_q);
	_treeNewFolder->setToolTip(u"New folder"_q);
	_treeCollapse->setToolTip(u"Collapse all"_q);

	_treeToggle->setClickedCallback([=] { setTreeShown(!treeShown()); });
	_new->setClickedCallback([=] { newNote(); });
	_treeNew->setClickedCallback([=] { newNote(); });
	for (const auto button : { _new.data(), _treeNew.data() }) {
		button->events() | rpl::filter([](not_null<QEvent*> e) {
			return (e->type() == QEvent::ContextMenu);
		}) | rpl::on_next([=](not_null<QEvent*> e) {
			showNewMenu(static_cast<QContextMenuEvent*>(e.get())->globalPos());
		}, button->lifetime());
		button->setToolTip(u"New note (right click: today, from a template)"_q);
	}
	_emptyNote->setClickedCallback([=] { newNote(); });
	_treeNewFolder->setClickedCallback([=] { newFolder(); });
	_emptyFolder->setClickedCallback([=] { newFolder(); });
	_treeCollapse->setClickedCallback([=] { _tree->collapseAll(); });

	_treeSearch.create(this, st::notesIconNotesSearch, st::notesToolButtonSize);
	_treeSearch->setToolTip(u"Search, tags and backlinks (Ctrl+Shift+F)"_q);
	_treeSearch->setClickedCallback([=] { setSearchMode(!_searchMode); });
	_searchField.create(this);
	_searchField->setFrame(false);
	_searchField->setPlaceholderText(u"Search notes, #tags"_q);
	_searchField->hide();
	_searchField->installEventFilter(this);
	QObject::connect(_searchField.data(), &QLineEdit::textChanged, [=] {
		_searchTimer.callOnce(150);
	});
	QObject::connect(_searchField.data(), &QLineEdit::returnPressed, [=] {
		refreshSearch();
	});
	_searchScroll.create(this, st::defaultSolidScroll);
	_searchScroll->hide();
	_searchList = _searchScroll->setOwnedWidget(object_ptr<SearchList>(
		_searchScroll.data(),
		[=](const SearchList::Row &row) {
			using Kind = SearchList::Row::Kind;
			if (row.kind == Kind::Tag) {
				_searchField->setText(row.text);
				refreshSearch();
			} else if (row.kind == Kind::Note || row.kind == Kind::Hit) {
				const auto line = row.line;
				open(row.rel);
				if (line >= 0) {
					goToLine(line);
				}
			}
		}));
	_searchTimer.setCallback([=] { refreshSearch(); });
	_suggest.create(this);
	_suggest->chosen = [=](QString title) { insertSuggestion(title); };
	_settings->setClickedCallback([=] {
		_controller->show(Box(SettingsBox, _controller));
	});
	_close->setClickedCallback([] { SetShown(false); });

	_tree = _treeScroll->setOwnedWidget(object_ptr<Tree>(
		_treeScroll.data(),
		Tree::Callbacks{
			.open = [=](QString rel) { open(rel); },
			.menu = [=](QString rel, bool dir, QPoint global) {
				showMenu(rel, dir, global);
			},
			.move = [=](QString from, QString to) { return move(from, to); },
			.rename = [=](QString rel, QString name) {
				return rename(rel, name);
			},
		}));
	_tree->scrollToRequests() | rpl::on_next([=](int top) {
		_treeScroll->scrollToY(top, top + st::notesTreeRowHeight);
	}, _tree->lifetime());

	_editor = new Editor(this);
	_editor->saveRequested = [=] { saveNow(); };
	_editor->formatRequested = [=](Format format) {
		applyFormat(format);
	};
	_editor->resolveImage = [=](const QString &target) {
		return resolveImage(target);
	};
	_editor->imageClicked = [=](const QString &path, QPoint global) {
		showImageMenu(path, global);
	};
	_editor->fileClicked = [=](const QString &path, QPoint global) {
		showFileMenu(path, global);
	};
	_editor->insertImages = [=](const QMimeData *data) {
		return insertImages(data);
	};
	_editor->linkActivated = [=](LinkHit hit) { followLink(hit); };
	_editor->suggestKey = [=](int key) {
		return !_suggest->isHidden() && _suggest->key(key);
	};
	_editor->searchRequested = [=] { setSearchMode(true); };
	_editor->graphRequested = [=] { toggleGraph(true); };
	_editor->todayRequested = [=] { openToday(); };
	_editor->tasksRequested = [=] { toggleTasks(true); };
	QObject::connect(_editor, &QTextEdit::cursorPositionChanged, [=] {
		updateSuggest();
	});
	QObject::connect(
		_editor->document(),
		&QTextDocument::contentsChange,
		[=](int position, int removed, int added) {
			if (!_editor->updatingFormats() && (removed || added)) {
				_editor->queueEmbeds();
				// A header row depends on the separator under it.
				const auto block = _editor->document()->findBlock(position);
				if (IsTableRow(block.text()) && block.previous().isValid()) {
					const auto previous = block.previous();
					crl::on_main(this, [=] {
						_highlighter->rehighlightBlock(previous);
					});
				}
			}
		});
	QObject::connect(_editor, &QTextEdit::cursorPositionChanged, [=] {
		const auto block = _editor->textCursor().blockNumber();
		_highlighter->setActiveBlock(block);
		if (block != _cursorBlock) {
			const auto left = std::exchange(_cursorBlock, block);
			if (!_loading && left >= 0) {
				normalizeReminder(left);
				formatTableLeft(left, block);
			}
		}
	});
	_highlighter = new Highlighter(_editor->document());
	QObject::connect(_editor, &QTextEdit::textChanged, [=] {
		if (_loading || _current.isEmpty() || _editor->updatingFormats()) {
			return;
		}
		_dirty = true;
		_saveTimer.callOnce(kSaveDelay);
	});
	QObject::connect(
		&_fileWatcher,
		&QFileSystemWatcher::fileChanged,
		[=] { fileChanged(); });

	_toolSpecs = Tools();
	for (const auto &tool : _toolSpecs) {
		const auto button = Ui::CreateChild<ToolButton>(
			_toolbar.data(),
			*tool.icon,
			st::notesToolButtonSize);
		button->setToolTip(tool.tooltip);
		const auto format = tool.format;
		button->setClickedCallback([=] { applyFormat(format); });
		_tools.push_back(button);
	}
	_toolsMore = Ui::CreateChild<ToolButton>(
		_toolbar.data(),
		st::notesIconFmtMore,
		st::notesToolButtonSize);
	_toolsMore->setToolTip(u"More"_q);
	_toolsMore->setClickedCallback([=] { showMoreMenu(); });
	_aiTool = Ui::CreateChild<ToolButton>(
		_toolbar.data(),
		st::notesIconAi,
		st::notesToolButtonSize);
	_aiTool->setToolTip(u"AI assistant"_q);
	_aiTool->setClickedCallback([=] { toggleAi(!_ai || _ai->isHidden()); });

	_title->setFrame(false);
	_title->setPlaceholderText(u"Untitled"_q);
	QObject::connect(_title.data(), &QLineEdit::editingFinished, [=] {
		renameCurrent(_title->text().trimmed());
	});
	QObject::connect(_title.data(), &QLineEdit::returnPressed, [=] {
		_editor->setFocus();
	});

	applyAppearance();
	rpl::merge(
		style::PaletteChanged(),
		AppearanceChanges(),
		Xogram::Appearance::Changes()
	) | rpl::on_next([=] {
		applyAppearance();
		updateGeometries();
		update();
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

	SetReminderEditHandler([=](
			const QString &rel,
			int line,
			const QString &before,
			const QString &after) {
		return applyReminderEdit(rel, line, before, after);
	});
	OpenRequests() | rpl::on_next([=] {
		openRequested();
	}, lifetime());
	AssistantRequests() | rpl::on_next([=](bool plugins) {
		toggleAi(true);
		_ai->showPlugins(plugins);
	}, lifetime());
	Xogram::Tour::MaybeShow(_controller);
	StartSync(_controller);










	Xogram::Plugins::SetNotesBridge({
		.state = crl::guard(this, [=] {
			if (_current.isEmpty()) {
				return QVariantMap();
			}
			return QVariantMap{
				{ u"path"_q, _current },
				{ u"title"_q, Title(_current) },
				{ u"text"_q, _editor->toPlainText() },
				{ u"selection"_q, _editor->textCursor().selection().toPlainText() },
			};
		}),
		.edit = crl::guard(this, [=](QString action, QString text) {
			if (_current.isEmpty()) {
				return false;
			}
			auto cursor = _editor->textCursor();
			cursor.beginEditBlock();
			if (action == u"set_text"_q) {
				cursor.select(QTextCursor::Document);
			} else if (action != u"replace_selection"_q) {
				cursor.clearSelection();
			}
			cursor.insertText(text);
			cursor.endEditBlock();
			_editor->setTextCursor(cursor);
			saveNow();
			return true;
		}),
		.open = crl::guard(this, [=](QString path) {
			if (!Inside(path) || !QFile::exists(Absolute(path))) {
				return false;
			}
			open(path);
			return true;
		}),
	});
	SetAppendHandler([=](const QString &rel, const QString &markdown) {
		return appendClip(rel, markdown);
	});
	AttachmentReady() | rpl::on_next([=](const QString &path) {
		_resolved.clear();
		_editor->dropImageCache(path);
		_editor->refreshEmbeds(false);
	}, lifetime());
	openRequested();
}

Panel::~Panel() {
	SetReminderEditHandler(nullptr);
	SetAppendHandler(nullptr);
	Xogram::Plugins::SetNotesBridge({});
	if (_cursorBlock >= 0) {
		normalizeReminder(_cursorBlock);
	}
	saveNow();
	SnapshotNote(_current, _lastSaved, false);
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

int Panel::contentLeft() const {
	const auto left = _compact ? st::lineWidth : 0;
	return left + (treeShown() ? (treeWidth() + st::lineWidth) : 0);
}

QRect Panel::splitterRect() const {
	if (!treeShown()) {
		return QRect();
	}
	const auto x = contentLeft() - st::lineWidth;
	const auto half = st::notesSplitterWidth / 2;
	return QRect(x - half, st::notesHeaderHeight, 2 * half, height());
}

QString Panel::targetDir() const {
	const auto selected = _tree->selectedDir();
	if (!selected.isEmpty() && QFileInfo(Absolute(selected)).isDir()) {
		return selected;
	}
	return ParentOf(_current);
}

void Panel::setTreeShown(bool shown) {
	if (_compact) {
		Current().treeShownCompact = shown;
	} else {
		Current().treeShownWide = shown;
	}
	SaveDelayed();
	_treeToggle->setActive(shown);
	updateGeometries();
	update();
}

void Panel::applyAppearance() {
	_colors = ComputeColors(Current().theme);
	const auto size = Current().fontSize;
	_editor->setFont(BaseFont(size));
	const auto &app = Xogram::Appearance::Current();
	const auto useGlass = app.notes.transparent
		&& (!app.notes.syncWithTheme || Xogram::Appearance::HasAnyTransparencyOrWallpaper());
	auto palette = _editor->palette();
	palette.setColor(QPalette::Base, useGlass ? Qt::transparent : _colors.bg);
	palette.setColor(QPalette::Window, useGlass ? Qt::transparent : _colors.bg);
	palette.setColor(QPalette::Text, _colors.fg);
	palette.setColor(QPalette::Highlight, _colors.selection);
	palette.setColor(QPalette::HighlightedText, _colors.fg);
	palette.setColor(QPalette::PlaceholderText, _colors.sub);
	_editor->setPalette(palette);
	_editor->setAutoFillBackground(false);
	_editor->viewport()->setPalette(palette);
	_editor->viewport()->setAutoFillBackground(false);
	const auto handle = Mix(_colors.bg, _colors.fg, 0.25);
	_editor->verticalScrollBar()->setStyleSheet(
		u"QScrollBar:vertical{background:transparent;width:%2px;margin:%3px;}"
		"QScrollBar::handle:vertical{background:%1;border-radius:%4px;"
		"min-height:%5px;}"
		"QScrollBar::add-line,QScrollBar::sub-line{height:0;}"
		"QScrollBar::add-page,QScrollBar::sub-page{background:transparent;}"_q
			.arg(handle.name())
			.arg(st::notesScrollBarWidth)
			.arg(st::notesScrollBarMargin)
			.arg(st::notesScrollBarRadius)
			.arg(st::notesScrollBarMinHeight));
	_editor->document()->setDocumentMargin(0);
	_editor->setTabStopDistance(
		QFontMetricsF(_editor->font()).horizontalAdvance(' ') * 4);
	_editor->setPlaceholderText(u"Start writing…"_q);
	_highlighter->setStyle(_colors, size);
	_editor->setImageColors(_colors.line);

	_title->setFont(TitleFont(size));
	auto titlePalette = _title->palette();
	titlePalette.setColor(QPalette::Base, _colors.bg);
	titlePalette.setColor(QPalette::Text, _colors.heading);
	titlePalette.setColor(QPalette::PlaceholderText, _colors.sub);
	titlePalette.setColor(QPalette::Highlight, _colors.selection);
	titlePalette.setColor(QPalette::HighlightedText, _colors.heading);
	_title->setPalette(titlePalette);
	_title->setStyleSheet(
		u"QLineEdit{background:transparent;border:none;padding:0;}"_q);

	for (const auto button : {
			_treeToggle.data(),
			_new.data(),
			_send.data(),
			_reminders.data(),
			_settings.data(),
			_close.data(),
			_treeNew.data(),
			_treeNewFolder.data(),
			_treeCollapse.data() }) {
		button->setColors(_colors.sub, _colors.fg, _colors.rowOver);
	}
	for (const auto tool : _tools) {
		tool->setColors(_colors.sub, _colors.fg, _colors.rowOver);
	}
	_toolsMore->setColors(_colors.sub, _colors.fg, _colors.rowOver);
	_aiTool->setColors(_colors.sub, _colors.fg, _colors.rowOver);
	_treeSearch->setColors(_colors.sub, _colors.fg, _colors.rowOver);
	_treeSearch->setActive(_searchMode);
	_searchList->setColors(_colors);
	_suggest->setColors(_colors);
	{
		auto palette = _searchField->palette();
		palette.setColor(QPalette::Base, _colors.bg);
		palette.setColor(QPalette::Text, _colors.fg);
		palette.setColor(QPalette::PlaceholderText, _colors.sub);
		palette.setColor(QPalette::Highlight, _colors.selection);
		palette.setColor(QPalette::HighlightedText, _colors.fg);
		_searchField->setPalette(palette);
		_searchField->setFont(st::normalFont);
		_searchField->setStyleSheet(u"QLineEdit{border:none;border-radius:6px;padding:0 6px;background:%1;}"_q.arg(_colors.bg.name()));
	}
	if (_ai) {
		_ai->setColors(aiColors());
	}
	if (_graph) {
		_graph->setColors(graphColors());
	}
	if (_tasks) {
		_tasks->setColors(graphColors());
	}
	if (_canvasView) {
		_canvasView->setColors(graphColors());
	}
	_graphButton->setColors(_colors.sub, _colors.fg, _colors.rowOver);
	_treeToggle->setActive(treeShown());
	_emptyNote->setColors(
		_colors.accent,
		Mix(_colors.accent, _colors.fg, 0.15),
		Readable(_colors.bg, _colors.accent, 4.5));
	_emptyFolder->setColors(_colors.rowOver, _colors.rowActive, _colors.fg);

	_tree->setColors(_colors);
	_tabs->setColors(_colors);
	_toolbar->update();
	update();
}

void Panel::resizeEvent(QResizeEvent *e) {
	updateGeometries();
}

void Panel::updateGeometries() {
	const auto left = _compact ? st::lineWidth : 0;
	const auto header = st::notesHeaderHeight;
	const auto buttonTop = (header - st::notesHeaderButtonSize) / 2;
	const auto skip = st::notesHeaderSkip;
	_treeToggle->moveToLeft(left + skip, buttonTop);
	_close->moveToRight(skip, buttonTop);
	_settings->moveToRight(skip + _close->width(), buttonTop);
	const auto rightButtons = skip + _close->width() + _settings->width();
	_new->moveToRight(rightButtons, buttonTop);
	_treeToggle->setActive(treeShown());

	const auto tree = treeShown();
	const auto treeW = tree ? treeWidth() : 0;
	const auto treeHeader = st::notesTreeHeaderHeight;
	for (const auto button : {
			_treeNew.data(),
			_treeNewFolder.data(),
			_treeCollapse.data() }) {
		button->setVisible(tree);
	}
	_new->setVisible(!tree);
	_send->setVisible(!_current.isEmpty());
	_send->moveToRight(
		rightButtons + (tree ? 0 : _new->width()),
		buttonTop);
	_reminders->moveToRight(
		rightButtons
			+ (tree ? 0 : _new->width())
			+ (_current.isEmpty() ? 0 : _send->width()),
		buttonTop);
	_graphButton->moveToRight(
		rightButtons
			+ (tree ? 0 : _new->width())
			+ (_current.isEmpty() ? 0 : _send->width())
			+ _reminders->width(),
		buttonTop);
	_graphButton->setActive(_graph && !_graph->isHidden());
	_treeScroll->setVisible(tree && !_searchMode);
	_searchScroll->setVisible(tree && _searchMode);
	_searchField->setVisible(tree && _searchMode);
	_treeSearch->setVisible(tree);
	if (tree) {
		const auto top = header + (treeHeader - st::notesToolButtonSize) / 2;
		auto right = left + treeW - skip;
		right -= _treeSearch->width();
		_treeSearch->moveToLeft(right, top);
		for (const auto button : {
				_treeCollapse.data(),
				_treeNewFolder.data(),
				_treeNew.data() }) {
			right -= button->width();
			button->moveToLeft(right, top);
			button->setVisible(!_searchMode);
		}
		const auto listRect = QRect(
			left,
			header + treeHeader,
			treeW,
			height() - header - treeHeader);
		_treeScroll->setGeometry(listRect);
		_tree->resizeToWidth(treeW);
		_searchScroll->setGeometry(listRect);
		_searchList->resizeToWidth(treeW);
		const auto fieldLeft = left + st::notesTreePadding.left();
		_searchField->setGeometry(
			fieldLeft,
			header + (treeHeader - st::notesSearchFieldHeight) / 2,
			_treeSearch->x() - st::notesHeaderSkip - fieldLeft,
			st::notesSearchFieldHeight);
	}

	const auto contentX = contentLeft();
	const auto aiShown = _ai && !_ai->isHidden();
	const auto aiOverlay = aiShown
		&& (width() - contentX < 2 * st::notesAiDefaultWidth);
	const auto aiWidth = (aiShown && !aiOverlay) ? st::notesAiDefaultWidth : 0;
	if (aiShown) {
		const auto x = aiOverlay ? contentX : (width() - aiWidth);
		_ai->setGeometry(x, header, width() - x, height() - header);
		_ai->raise();
	}
	const auto contentWidth = std::max(width() - contentX - aiWidth, 0);
	const auto graphShown = _graph && !_graph->isHidden();
	const auto tasksShown = _tasks && !_tasks->isHidden();
	const auto overlayShown = graphShown || tasksShown;
	if (graphShown) {
		_graph->setGeometry(contentX, header, contentWidth, height() - header);
		_graph->raise();
		if (aiShown) {
			_ai->raise();
		}
	}
	if (tasksShown) {
		_tasks->setGeometry(contentX, header, contentWidth, height() - header);
		_tasks->raise();
		if (aiShown) {
			_ai->raise();
		}
	}
	const auto tabsShown = !overlayShown && !Current().tabs.isEmpty();
	_tabs->setVisible(tabsShown);
	auto top = header;
	if (tabsShown) {
		_tabs->setGeometry(contentX, top, contentWidth, st::notesTabHeight);
		top += st::notesTabHeight;
	}

	const auto padding = _compact
		? st::notesCompactEditorPadding
		: st::notesEditorPadding;
	const auto innerLeft = contentX + padding.left();
	const auto innerWidth = std::max(
		contentWidth - padding.left() - padding.right(),
		0);
	const auto readable = (Current().readableWidth && !_compact)
		? st::notesReadableWidth
		: innerWidth;
	const auto side = std::max((innerWidth - readable) / 2, 0);
	const auto textLeft = innerLeft + side;
	const auto textWidth = innerWidth - 2 * side;

	const auto opened = !overlayShown && !_current.isEmpty();
	const auto toolbar = opened && Current().toolbar;
	_toolbar->setVisible(toolbar);
	if (toolbar) {
		const auto toolPadding = st::notesToolbarPadding;
		_toolbar->setGeometry(contentX, top, contentWidth, st::notesToolbarHeight);
		const auto startX = std::max(
			textLeft - contentX - toolPadding.left(),
			toolPadding.left());
		const auto y = (st::notesToolbarHeight - st::notesToolButtonSize) / 2;
		const auto step = st::notesToolButtonSize + st::notesToolbarSkip;
		const auto limit = contentWidth - toolPadding.right();
		const auto count = int(_tools.size());
		const auto pinned = Ai::CurrentConfig().pinned;
		const auto fixed = pinned ? 2 : 1; // AI and "more" buttons
		const auto room = std::clamp(
			(limit - startX + st::notesToolbarSkip) / step - fixed,
			0,
			count);
		auto x = startX;
		for (auto i = 0; i != count; ++i) {
			_tools[i]->setVisible(i < room);
			_tools[i]->moveToLeft(x, y);
			x += step;
		}
		x = startX + room * step;
		_aiTool->setVisible(pinned);
		if (pinned) {
			_aiTool->moveToLeft(x, y);
			_aiTool->setActive(_ai && !_ai->isHidden());
			x += step;
		}
		_toolsMore->setVisible(true);
		_toolsMore->moveToLeft(x, y);
		top += st::notesToolbarHeight;
	}

	_title->setVisible(opened);
	if (opened) {
		const auto titleHeight = QFontMetrics(_title->font()).height()
			+ st::notesInlineTitleSkip;
		_title->setGeometry(textLeft, top + padding.top(), textWidth, titleHeight);
		top += padding.top() + titleHeight + st::notesInlineTitleSkip;
	} else {
		top += padding.top();
	}
	_editor->setGeometry(
		innerLeft,
		top,
		std::max(innerWidth + padding.right(), 0),
		std::max(height() - top - padding.bottom(), 0));
	_editor->setSideMargin(side);
	_editor->setVisible(opened);
	if (_canvasView && !_canvasView->isHidden()) {
		_canvasView->setGeometry(
			contentX,
			_title->isHidden() ? _editor->y() : _title->y(),
			contentWidth,
			height() - (_title->isHidden() ? _editor->y() : _title->y()));
		_canvasView->raise();
	}

	_emptyNote->setVisible(!overlayShown && !opened);
	_emptyFolder->setVisible(!overlayShown && !opened);
	if (!overlayShown && !opened) {
		const auto both = _emptyNote->width()
			+ st::notesPillSkip
			+ _emptyFolder->width();
		const auto centerY = header + (height() - header) / 2;
		const auto x = contentX + (contentWidth - both) / 2;
		_emptyNote->moveToLeft(x, centerY + st::notesEmptySkip);
		_emptyFolder->moveToLeft(
			x + _emptyNote->width() + st::notesPillSkip,
			centerY + st::notesEmptySkip);
	}
}

void Panel::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto left = _compact ? st::lineWidth : 0;
	const auto header = st::notesHeaderHeight;
	const auto &app = Xogram::Appearance::Current();
	const auto useGlass = app.notes.transparent
		&& (!app.notes.syncWithTheme || Xogram::Appearance::HasAnyTransparencyOrWallpaper());
	auto bgColor = _colors.bg;
	auto sideColor = _colors.sideBg;
	if (useGlass) {
		const auto backdrop = Xogram::Appearance::GlassBackdropFor(
			{},
			size(),
			app.notes.glassBlur);
		if (!backdrop.isNull()) {
			// Register for live animated wallpaper updates behind Notes too.
			(void)Xogram::Appearance::PaintBackground(
				p, {}, this, size(), QRect(), false);
			p.drawPixmap(rect(), backdrop);
			bgColor.setAlpha(int(std::round(std::clamp(app.notes.opacity, 15, 100) * 2.55)));
			sideColor.setAlpha(int(std::round(std::clamp(app.notes.sidebarOpacity, 15, 100) * 2.55)));
		} else {
			// Subtle Liquid Glass sheen even without a custom image wallpaper.
			auto baseGrad = QLinearGradient(0, 0, 0, height());
			baseGrad.setColorAt(0.0, Mix(_colors.bg, _colors.accent, _colors.dark ? 0.08 : 0.04));
			baseGrad.setColorAt(1.0, _colors.bg);
			p.fillRect(rect(), baseGrad);
			bgColor.setAlpha(int(std::round(std::clamp(app.notes.opacity, 15, 100) * 2.55)));
			sideColor.setAlpha(int(std::round(std::clamp(app.notes.sidebarOpacity, 15, 100) * 2.55)));
		}
	}
	p.fillRect(rect(), bgColor);
	p.fillRect(0, 0, width(), header, sideColor);
	if (useGlass) {
		auto sheen = QLinearGradient(0, 0, 0, header);
		sheen.setColorAt(0.0, QColor(255, 255, 255, _colors.dark ? 22 : 68));
		sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
		p.fillRect(0, 0, width(), header, sheen);
	}
	if (treeShown()) {
		p.fillRect(left, header, treeWidth(), height() - header, sideColor);
		p.fillRect(
			contentLeft() - st::lineWidth,
			header,
			st::lineWidth,
			height(),
			_colors.line);
		p.setFont(st::notesTitleFont);
		p.setPen(_searchMode ? Qt::transparent : _colors.sub);
		const auto labelLeft = left + st::notesTreePadding.left();
		const auto labelRight = (_searchMode ? _treeSearch->x() : _treeNew->x())
			- st::notesHeaderSkip;
		p.drawText(
			QRect(labelLeft, header, labelRight - labelLeft, st::notesTreeHeaderHeight),
			st::notesTitleFont->elided(
				QDir(Folder()).dirName(),
				std::max(labelRight - labelLeft, 0)),
			style::al_left);
	}
	if (_compact) {
		p.fillRect(0, 0, st::lineWidth, height(), _colors.line);
	}
	p.fillRect(0, header - st::lineWidth, width(), st::lineWidth, _colors.line);
	if (_toolbar->isVisible()) {
		p.fillRect(
			_toolbar->x(),
			_toolbar->y() + _toolbar->height() - st::lineWidth,
			_toolbar->width(),
			st::lineWidth,
			_colors.line);
	}

	const auto titleLeft = _treeToggle->x()
		+ _treeToggle->width()
		+ st::notesHeaderSkip;
	const auto titleRight = (_send->isVisible()
		? _send->x()
		: _new->isVisible()
		? _new->x()
		: _settings->x()) - st::notesHeaderSkip;
	if (titleRight > titleLeft) {
		const auto folder = ParentOf(_current);
		const auto name = _current.isEmpty() ? u"Notes"_q : Title(_current);
		const auto full = folder.isEmpty()
			? name
			: (folder.split('/').join(u" / "_q) + u" / "_q + name);
		p.setFont(st::notesTitleFont);
		p.setPen(_colors.fg);
		p.drawText(
			QRect(titleLeft, 0, titleRight - titleLeft, header),
			st::notesTitleFont->elided(
				full,
				titleRight - titleLeft,
				Qt::ElideLeft),
			style::al_left);
	}
	if (_current.isEmpty()) {
		const auto contentX = contentLeft();
		const auto centerY = header + (height() - header) / 2;
		p.setFont(st::normalFont);
		p.setPen(_colors.sub);
		p.drawText(
			QRect(
				contentX,
				centerY - st::notesEmptyIconSize,
				width() - contentX,
				st::notesEmptyIconSize),
			u"No note is open"_q,
			style::al_bottom);
	}
}

void Panel::mousePressEvent(QMouseEvent *e) {
	if (e->button() == Qt::LeftButton && splitterRect().contains(e->pos())) {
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
	_title->setText(_current.isEmpty() ? QString() : Title(_current));
	updateGeometries();
	update();
}

void Panel::open(const QString &rel) {
	if (!Inside(rel)) {
		return;
	}
	if (_current != rel) {
		if (_cursorBlock >= 0) {
			normalizeReminder(_cursorBlock);
		}
		saveNow();
		SnapshotNote(_current, _lastSaved, false);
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
	if (_graph) {
		_graph->setCurrent(rel);
	}
	if (_searchMode && _searchField->text().trimmed().isEmpty()) {
		_searchTimer.callOnce(0);
	}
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
	_cursorBlock = -1;
	_resolved.clear();
	if (_current.isEmpty()) {
		_editor->load(QString());
		_loading = false;
		updateGeometries();
		update();
		return;
	}
	const auto path = Absolute(_current);
	auto file = QFile(path);
	auto raw = QByteArray();
	if (file.open(QIODevice::ReadOnly)) {
		raw = file.readAll();
		file.close();
	}
	auto text = QString();
	_locked = false;
	showCanvas(IsCanvasFile(_current));
	if (IsCanvasFile(_current)) {
		raw = QByteArray(); // the board shows it, the editor stays empty
		_locked = true;
	} else if (IsEncryptedNote(_current)) {
		const auto i = _passwords.find(_current);
		const auto decrypted = (i != end(_passwords))
			? DecryptNote(raw, i->second)
			: std::nullopt;
		if (decrypted) {
			text = *decrypted;
		} else {
			_locked = true;
			const auto rel = _current;
			crl::on_main(this, [=] { askUnlock(rel); });
		}
	} else {
		text = QString::fromUtf8(raw);
	}
	_editor->setReadOnly(_locked);
	_editor->setPlaceholderText((_locked && !IsCanvasFile(_current))
		? u"Locked with a password: open the note again or ⋯ → Unlock."_q
		: QString());
	_lastSaved = text;
	_editor->load(text);
	_loading = false;
	_fileWatcher.addPath(path);
	SnapshotNote(_current, text, false);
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
	if (!_dirty || _current.isEmpty() || _locked) {
		return;
	}
	const auto text = _editor->toPlainText();
	const auto path = Absolute(_current);
	auto bytes = text.toUtf8();
	if (IsEncryptedNote(_current)) {
		const auto i = _passwords.find(_current);
		if (i == end(_passwords)) {
			return;
		}
		auto old = QFile(path);
		const auto hint = old.open(QIODevice::ReadOnly)
			? EncryptedNoteHint(old.readAll())
			: QString();
		bytes = EncryptNote(text, i->second, hint);
		if (bytes.isEmpty()) {
			return;
		}
	}
	QDir().mkpath(QFileInfo(path).absolutePath());
	auto file = QSaveFile(path);
	if (file.open(QIODevice::WriteOnly)) {
		file.write(bytes);
		if (file.commit()) {
			_dirty = false;
			_lastSaved = text;
			ReminderNoteSaved(_current, text);
			SnapshotNote(_current, text, true);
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
	auto text = QString::fromUtf8(file.readAll());
	if (IsEncryptedNote(_current)) {
		const auto i = _passwords.find(_current);
		const auto decrypted = (i != end(_passwords))
			? DecryptNote(text.toUtf8(), i->second)
			: std::nullopt;
		if (!decrypted) {
			return;
		}
		text = *decrypted;
	}
	if (text == _lastSaved || _dirty) {
		return; // Our own write, or local edits win until they are saved.
	}
	rememberCursor();
	loadCurrent();
}

void Panel::renameCurrent(const QString &title) {
	if (_current.isEmpty() || title == Title(_current)) {
		return;
	}
	if (!rename(_current, title)) {
		_title->setText(Title(_current));
	}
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
	_menu->addAction(u"New note"_q, [=] {
		newNote();
	}, &st::menuIconEdit);
	_menu->addAction(u"New folder"_q, [=] {
		newFolder();
	}, &st::menuIconAdd);
	if (!rel.isEmpty()) {
		_menu->addSeparator();
		_menu->addAction(u"Rename"_q, [=] {
			_tree->startRename(rel);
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

QString Panel::textToSend() const {
	const auto cursor = _editor->textCursor();
	return cursor.hasSelection()
		? cursor.selectedText().replace(QChar::ParagraphSeparator, QChar('\n'))
		: _editor->toPlainText();
}

void Panel::showSendMenu() {
	saveNow();
	if (textToSend().trimmed().isEmpty()) {
		_controller->showToast(u"The note is empty"_q);
		return;
	}
	const auto selection = _editor->textCursor().hasSelection();
	const auto saved = [=]() -> not_null<Data::Thread*> {
		const auto session = &_controller->session();
		return session->data().history(session->userPeerId());
	};
	_menu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::popupMenuWithIcons);
	_menu->addAction(
		selection ? u"Send selection to Saved Messages"_q : u"Send to Saved Messages"_q,
		[=] { send(saved(), textToSend(), {}); },
		&st::menuIconSavedMessages);
	_menu->addAction(u"Remind me in Saved Messages…"_q, [=] {
		schedule(saved(), textToSend());
	}, &st::menuIconSchedule);
	_menu->addSeparator();
	_menu->addAction(u"Send to a chat…"_q, [=] {
		chooseAndSend(false);
	}, &st::menuIconForward);
	_menu->addAction(u"Schedule to a chat…"_q, [=] {
		chooseAndSend(true);
	}, &st::menuIconSchedule);
	_menu->popup(_send->mapToGlobal(QPoint(0, _send->height())));
}

void Panel::chooseAndSend(bool scheduled) {
	const auto markdown = textToSend();
	const auto weak = base::make_weak(this);
	Window::ShowChooseRecipientBox(
		_controller,
		[=](not_null<Data::Thread*> thread) {
			if (const auto strong = weak.get()) {
				if (scheduled) {
					strong->schedule(thread, markdown);
				} else {
					strong->send(thread, markdown, {});
				}
			}
			return true;
		},
		rpl::single(scheduled ? u"Schedule the note to…"_q : u"Send the note to…"_q));
}

void Panel::schedule(not_null<Data::Thread*> thread, const QString &markdown) {
	const auto self = thread->peer()->isSelf();
	const auto details = SendMenu::Details{
		.type = self ? SendMenu::Type::Reminder : SendMenu::Type::Scheduled,
	};
	_controller->show(HistoryView::PrepareScheduleBox(
		this,
		_controller->uiShow(),
		details,
		[=](Api::SendOptions options) { send(thread, markdown, options); }));
}

void Panel::send(
		not_null<Data::Thread*> thread,
		const QString &markdown,
		Api::SendOptions options) {
	const auto text = MarkdownToTelegram(markdown);
	auto images = QStringList();
	for (const auto &target : ImageEmbeds(markdown)) {
		const auto path = resolveImage(target);
		if (!path.isEmpty() && !images.contains(path)) {
			images.push_back(path);
		}
	}
	const auto hasText = !text.text.trimmed().isEmpty();
	if (!hasText && images.isEmpty()) {
		return;
	}
	const auto session = &thread->session();
	const auto tags = TextWithTags{
		text.text,
		TextUtilities::ConvertEntitiesToTextTags(text.entities),
	};
	auto groups = std::vector<Ui::PreparedGroup>();
	if (!images.isEmpty()) {
		auto list = Storage::PrepareMediaList(
			images,
			st::sendMediaPreviewSize,
			session->premium());
		if (list.error == Ui::PreparedList::Error::None) {
			auto way = Ui::SendFilesWay();
			way.setGroupFiles(true);
			way.setSendImagesAsPhotos(true);
			groups = Ui::DivideByGroups(std::move(list), way, false);
		}
	}
	// Short text rides as the caption of a single album, long text goes
	// first as its own message.
	const auto asCaption = hasText
		&& groups.size() == 1
		&& !groups.front().list.files.empty()
		&& text.text.size()
			<= Data::PremiumLimits(session).captionLengthCurrent();
	if (hasText && !asCaption) {
		auto message = Api::MessageToSend(Api::SendAction(thread, options));
		message.textWithTags = tags;
		message.webPage.removed = true;
		session->api().sendMessage(std::move(message));
	}
	if (asCaption) {
		groups.front().list.files.front().caption = tags;
	}
	for (auto &group : groups) {
		const auto album = (group.type != Ui::AlbumType::None)
			? std::make_shared<SendingAlbum>()
			: nullptr;
		session->api().sendFiles(
			std::move(group.list),
			SendMediaType::Photo,
			album,
			Api::SendAction(thread, options));
	}
	const auto name = thread->peer()->isSelf()
		? u"Saved Messages"_q
		: thread->peer()->name();
	_controller->showToast(options.scheduled
		? u"Scheduled to %1"_q.arg(name)
		: u"Sent to %1"_q.arg(name));
}

// Obsidian keeps new pictures where .obsidian/app.json says, we follow it.
QString Panel::attachmentsDir() const {
	return AttachmentsDirFor(_current);
}

QString Panel::resolveImage(const QString &target) {
	if (const auto i = _resolved.find(target); i != end(_resolved)) {
		return i->second;
	}
	const auto exists = [](const QString &rel) {
		return !rel.isEmpty() && Inside(rel) && QFile::exists(Absolute(rel));
	};
	auto result = QString();
	const auto clean = QDir::cleanPath(target);
	for (const auto &rel : {
			clean,
			Join(ParentOf(_current), clean),
			Join(attachmentsDir(), clean) }) {
		if (exists(rel)) {
			result = Absolute(rel);
			break;
		}
	}
	if (result.isEmpty()) {
		// "![[name.png]]" may point anywhere in the vault, like in Obsidian.
		const auto name = NameOf(clean);
		auto it = QDirIterator(
			Folder(),
			{ name },
			QDir::Files,
			QDirIterator::Subdirectories);
		const auto base = QDir(Folder());
		while (it.hasNext()) {
			const auto path = it.next();
			const auto rel = base.relativeFilePath(path);
			if (!rel.startsWith('.') && !rel.contains(u"/."_q)) {
				result = path;
				break;
			}
		}
	}
	_resolved.emplace(target, result);
	return result;
}

QString Panel::saveAttachment(const QString &name, const QImage &image) {
	const auto dir = attachmentsDir();
	QDir().mkpath(Absolute(dir));
	const auto dot = name.lastIndexOf('.');
	const auto unique = UniqueName(dir, name.left(dot), name.mid(dot));
	const auto rel = Join(dir, unique);
	if (!image.save(Absolute(rel), "PNG")) {
		_controller->showToast(u"Could not save the picture."_q);
		return QString();
	}
	_resolved.clear();
	return unique;
}

bool Panel::insertImages(const QMimeData *data) {
	if (_current.isEmpty()) {
		return false;
	}
	auto names = QStringList();
	if (data->hasUrls()) {
		const auto dir = attachmentsDir();
		for (const auto &url : data->urls()) {
			const auto path = url.toLocalFile();
			if (path.isEmpty() || !IsImageName(path)) {
				continue;
			}
			const auto info = QFileInfo(path);
			const auto inside = QDir(Folder()).relativeFilePath(
				info.absoluteFilePath());
			if (!inside.startsWith(u".."_q) && Inside(inside)) {
				names.push_back(info.fileName()); // already in the vault
				continue;
			}
			QDir().mkpath(Absolute(dir));
			const auto unique = UniqueName(
				dir,
				info.completeBaseName(),
				u"."_q + info.suffix());
			if (QFile::copy(path, Absolute(Join(dir, unique)))) {
				names.push_back(unique);
			}
		}
	}
	if (names.isEmpty() && data->hasImage()) {
		const auto image = qvariant_cast<QImage>(data->imageData());
		if (!image.isNull()) {
			const auto name = saveAttachment(
				u"Pasted image %1.png"_q.arg(
					QDateTime::currentDateTime().toString(
						u"yyyyMMddHHmmss"_q)),
				image);
			if (!name.isEmpty()) {
				names.push_back(name);
			}
		}
	}
	if (names.isEmpty()) {
		return false;
	}
	_resolved.clear();
	insertEmbeds(names);
	return true;
}

void Panel::insertEmbeds(const QStringList &names) {
	auto lines = QStringList();
	for (const auto &name : names) {
		lines.push_back(u"![["_q + name + u"]]"_q);
	}
	auto cursor = _editor->textCursor();
	cursor.clearSelection();
	cursor.beginEditBlock();
	if (cursor.block().text().trimmed().isEmpty()) {
		cursor.movePosition(QTextCursor::StartOfBlock);
		cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
		cursor.insertText(lines.join('\n'));
	} else {
		cursor.movePosition(QTextCursor::EndOfBlock);
		cursor.insertText(u"\n"_q + lines.join('\n'));
	}
	cursor.insertText(u"\n"_q);
	cursor.endEditBlock();
	_editor->setTextCursor(cursor);
	_editor->ensureCursorVisible();
	_editor->setFocus();
}

void Panel::newDrawing() {
	if (_current.isEmpty()) {
		return;
	}
	Studio::OpenStudio({
		.title = u"Drawing"_q,
		.newSize = QSize(1600, 1000),
		.done = crl::guard(this, [=](
				QImage picture,
				const Studio::Document &document) {
			const auto name = saveAttachment(
				u"Drawing %1.png"_q.arg(
					QDateTime::currentDateTime().toString(
						u"yyyy-MM-dd HHmmss"_q)),
				picture);
			if (!name.isEmpty()) {
				const auto path = Absolute(Join(attachmentsDir(), name));
				const auto project = StudioProjectPath(path);
				QDir().mkpath(QFileInfo(project).absolutePath());
				(void)document.saveOra(project);
				insertEmbeds({ name });
			}
		}),
	});
}

// The layers of a picture: .xogram/drawings/<picture>.ora (xogram Studio),
// older ones .xodraw (the photo editor).
QString Panel::StudioProjectPath(const QString &path) {
	auto result = DrawingProjectPath(Folder(), path);
	if (result.endsWith(u".xodraw"_q)) {
		result.chop(7);
		result += u".ora"_q;
	}
	return result;
}

void Panel::editDrawing(const QString &path) {
	auto reader = QImageReader(path);
	reader.setAutoTransform(true);
	auto image = reader.read();
	if (image.isNull()) {
		return;
	}
	const auto ora = StudioProjectPath(path);
	const auto old = DrawingProjectPath(Folder(), path);
	auto projectOk = false;
	if (QFile::exists(ora)) {
		const auto merged = Studio::Document::OraPicture(ora);
		projectOk = !merged.isNull()
			&& (EditorExt::PictureFingerprint(merged)
				== EditorExt::PictureFingerprint(QImage(path)));
	}
	if (!projectOk && QFile::exists(old)) {
		// Made in the photo editor: its layers open there.
		OpenDrawing(this, _controller, std::move(image), crl::guard(this, [=](
				DrawingResult result) {
			auto file = QSaveFile(path);
			const auto format = QFileInfo(path).suffix().toLower().toUtf8();
			if (file.open(QIODevice::WriteOnly)
				&& result.picture.save(&file, format.constData())
				&& file.commit()) {
				_editor->dropImageCache(path);
				SaveDrawing(old, path, result);
			} else {
				_controller->showToast(u"Could not save the picture."_q);
			}
		}), old);
		return;
	}
	Studio::OpenStudio({
		.image = std::move(image),
		.projectPath = projectOk ? ora : QString(),
		.title = QFileInfo(path).completeBaseName(),
		.done = crl::guard(this, [=](
				QImage picture,
				const Studio::Document &document) {
			auto file = QSaveFile(path);
			const auto format = QFileInfo(path).suffix().toLower().toUtf8();
			if (file.open(QIODevice::WriteOnly)
				&& picture.save(&file, format.constData())
				&& file.commit()) {
				_editor->dropImageCache(path);
				QDir().mkpath(QFileInfo(ora).absolutePath());
				(void)document.saveOra(ora);
			} else {
				_controller->showToast(u"Could not save the picture."_q);
			}
		}),
	});
}

void Panel::showFileMenu(const QString &path, QPoint global) {
	_menu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::popupMenuWithIcons);
	_menu->addAction(u"Open"_q, [=] {
		QDesktopServices::openUrl(QUrl::fromLocalFile(path));
	}, &st::menuIconFile);
	_menu->addAction(u"Show in folder"_q, [=] {
		File::ShowInFolder(path);
	}, &st::menuIconShowInFolder);
	_menu->popup(global);
}

void Panel::showImageMenu(const QString &path, QPoint global) {
	_menu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::popupMenuWithIcons);
	_menu->addAction(u"Draw on it"_q, crl::guard(this, [=] {
		editDrawing(path);
	}), &st::menuIconDraw);
	_menu->addAction(u"Open"_q, [=] {
		QDesktopServices::openUrl(QUrl::fromLocalFile(path));
	}, &st::menuIconPhoto);
	_menu->addAction(u"Copy"_q, [=] {
		QGuiApplication::clipboard()->setImage(QImage(path));
	}, &st::menuIconCopy);
	_menu->addAction(u"Show in folder"_q, [=] {
		File::ShowInFolder(path);
	}, &st::menuIconShowInFolder);
	_menu->popup(global);
}

void Panel::showAlignMenu() {
	_menu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::popupMenuWithIcons);
	const auto add = [&](const QString &text, Qt::Alignment value, auto icon) {
		_menu->addAction(text, crl::guard(this, [=] {
			applyAlignment(value);
		}), icon);
	};
	add(u"Align left"_q, Qt::AlignLeft, &st::notesMenuAlignLeft);
	add(u"Center"_q, Qt::AlignHCenter, &st::notesMenuAlignCenter);
	add(u"Align right"_q, Qt::AlignRight, &st::notesMenuAlignRight);
	add(u"Justify"_q, Qt::AlignJustify, &st::notesMenuAlignJustify);
	_menu->popup(QCursor::pos());
}

void Panel::applyAlignment(Qt::Alignment alignment) {
	auto cursor = _editor->textCursor();
	auto first = _editor->document()->findBlock(cursor.selectionStart());
	const auto last = _editor->document()->findBlock(cursor.selectionEnd());
	cursor.beginEditBlock();
	for (auto block = first; block.isValid(); block = block.next()) {
		const auto text = block.text();
		if (!text.trimmed().isEmpty() || block == last) {
			ReplaceBlock(block, SetLineAlignment(text, alignment));
		}
		if (block == last) {
			break;
		}
	}
	cursor.endEditBlock();
	_editor->setFocus();
}

void Panel::showMoreMenu() {
	_menu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::popupMenuWithIcons);
	auto hidden = false;
	for (auto i = 0; i != int(_tools.size()); ++i) {
		if (_tools[i]->isHidden()) {
			hidden = true;
			const auto format = _toolSpecs[i].format;
			_menu->addAction(_toolSpecs[i].tooltip, [=] {
				applyFormat(format);
			}, _toolSpecs[i].icon);
		}
	}
	if (hidden) {
		_menu->addSeparator();
	}
	if (!_current.isEmpty() && !_editor->isReadOnly()) {
		_menu->addAction(u"Insert a table"_q, crl::guard(this, [=] {
			const auto table = FormatTable({
				u"| Column 1 | Column 2 | Column 3 |"_q,
				u"| --- | --- | --- |"_q,
				EmptyTableRow(3),
			}).join('\n');
			// The cursor goes to the first cell of the empty row.
			const auto lastRow = table.section('\n', -1);
			insertBlock(table + u"\n"_q, int(lastRow.size()) - 2 + 1);
		}), &st::notesIconFmtList);
		_menu->addAction(u"Insert a formula"_q, crl::guard(this, [=] {
			insertBlock(u"$$\n\n$$\n"_q, 4);
		}), &st::notesIconFmtCode);
		_menu->addAction(u"Insert a divider"_q, crl::guard(this, [=] {
			insertBlock(u"\n---\n\n"_q, 0);
		}), &st::notesIconFmtMore);
		_menu->addSeparator();
	}
	_menu->addAction(
		u"Today's note"_q,
		crl::guard(this, [=] { openToday(); }),
		&st::menuIconSchedule);
	const auto tasksOpen = _tasks && !_tasks->isHidden();
	_menu->addAction(
		tasksOpen ? u"Close the tasks"_q : u"All tasks"_q,
		crl::guard(this, [=] { toggleTasks(!tasksOpen); }),
		&st::notesIconFmtChecklist);
	if (!_current.isEmpty()) {
		_menu->addAction(
			u"Insert template…"_q,
			crl::guard(this, [=] { insertTemplate(); }),
			&st::menuIconAddToFolder);
		if (!IsEncryptedNote(_current)) {
			_menu->addAction(
				u"Version history…"_q,
				crl::guard(this, [=] { showVersions(); }),
				&st::menuIconRestore);
			_menu->addAction(
				u"Encrypt with a password…"_q,
				crl::guard(this, [=] { encryptCurrent(); }),
				&st::menuIconLock);
		} else if (_locked) {
			_menu->addAction(
				u"Unlock…"_q,
				crl::guard(this, [=] { askUnlock(_current); }),
				&st::menuIconLock);
		} else {
			_menu->addAction(
				u"Lock now"_q,
				crl::guard(this, [=] { lockCurrent(); }),
				&st::menuIconLock);
			_menu->addAction(
				u"Remove the password"_q,
				crl::guard(this, [=] { decryptCurrent(); }),
				&st::menuIconUnblock);
		}
		for (const auto pdf : { true, false }) {
			_menu->addAction(
				pdf ? u"Export as PDF…"_q : u"Export as HTML…"_q,
				crl::guard(this, [=] { exportNote(pdf); }),
				&st::menuIconDownload);
		}
	}
	const auto graphOpen = _graph && !_graph->isHidden();
	_menu->addAction(
		graphOpen ? u"Close the graph"_q : u"Graph view"_q,
		crl::guard(this, [=] { toggleGraph(!graphOpen); }),
		&st::notesMenuGraph);
	const auto aiOpen = _ai && !_ai->isHidden();
	_menu->addAction(
		aiOpen ? u"Close the AI assistant"_q : u"AI assistant"_q,
		crl::guard(this, [=] { toggleAi(!aiOpen); }),
		&st::notesMenuAi);
	const auto pinned = Ai::CurrentConfig().pinned;
	_menu->addAction(
		pinned ? u"Unpin AI from the toolbar"_q : u"Pin AI to the toolbar"_q,
		crl::guard(this, [=] {
			Ai::CurrentConfig().pinned = !pinned;
			Ai::SaveConfig();
			updateGeometries();
		}),
		&st::menuIconPin);
	_menu->addAction(u"AI settings…"_q, crl::guard(this, [=] {
		_controller->show(Box(AiSettingsBox));
	}), &st::menuIconSettings);
	_menu->addAction(u"Back up to Saved Messages…"_q, crl::guard(this, [=] {
		saveNow();
		ShowBackupBox(_controller);
	}), &st::menuIconDownload);
	auto pluginItems = false;
	Xogram::Plugins::FillNotesMenu([&](
			QString text,
			const style::icon *icon,
			Fn<void()> click) {
		if (!pluginItems) {
			_menu->addSeparator();
			pluginItems = true;
		}
		_menu->addAction(text, crl::guard(this, [=] {
			saveNow();
			click();
		}), icon);
	});
	_menu->popup(_toolsMore->mapToGlobal(QPoint(0, _toolsMore->height())));
}

GraphColors Panel::graphColors() const {
	return {
		.bg = _colors.bg,
		.fg = _colors.fg,
		.sub = _colors.sub,
		.accent = _colors.accent,
		.tag = _colors.dark ? QColor(0x6c, 0xc6, 0x8e) : QColor(0x2a, 0x9d, 0x5c),
		.line = Mix(_colors.line, _colors.sub, 0.45),
		.dark = _colors.dark,
	};
}

void Panel::toggleTasks(bool shown) {
	if (!shown) {
		if (_tasks) {
			_tasks->hide();
			if (!_current.isEmpty()) {
				_editor->setFocus();
			}
		}
		updateGeometries();
		return;
	}
	saveNow();
	if (_graph && !_graph->isHidden()) {
		_graph->hide();
	}
	if (!_tasks) {
		_tasks = base::make_unique_q<TasksView>(this, TasksView::Callbacks{
			.textOf = [=](const QString &rel) { return textOf(rel); },
			.open = crl::guard(this, [=](QString rel, int line) {
				toggleTasks(false);
				if (Inside(rel) && QFile::exists(Absolute(rel))) {
					open(rel);
					goToLine(line);
					crl::on_main(this, [=] { goToLine(line); });
				}
			}),
			.toggle = crl::guard(this, [=](const Task &task, bool done) {
				EditNoteLine(task.rel, task.line, task.raw, ToggledTask(
					task.raw,
					done));
				_textCache.remove(task.rel);
			}),
			.close = crl::guard(this, [=] { toggleTasks(false); }),
		});
		_tasks->setColors(graphColors());
	}
	_tasks->reload();
	_tasks->show();
	updateGeometries();
	_tasks->setFocus();
}

void Panel::exportNote(bool pdf) {
	if (_current.isEmpty()) {
		return;
	}
	saveNow();
	const auto rel = _current;
	const auto title = Title(rel);
	const auto extension = pdf ? u".pdf"_q : u".html"_q;
	FileDialog::GetWritePath(
		this,
		pdf ? u"Export as PDF"_q : u"Export as HTML"_q,
		pdf ? u"PDF (*.pdf)"_q : u"HTML (*.html)"_q,
		QDir::home().filePath(title + extension),
		crl::guard(this, [=](QString &&path) {
			if (path.isEmpty()) {
				return;
			}
			const auto resolve = [=](const QString &target) {
				return resolveImage(target);
			};
			const auto text = textOf(rel);
			const auto ok = pdf
				? ExportNotePdf(path, title, text, resolve)
				: ExportNoteHtml(path, title, text, resolve);
			_controller->showToast(ok
				? u"Exported to %1"_q.arg(QFileInfo(path).fileName())
				: u"Could not export the note."_q);
		}));
}

void Panel::askUnlock(const QString &rel) {
	if (rel != _current || !_locked) {
		return;
	}
	auto file = QFile(Absolute(rel));
	const auto raw = file.open(QIODevice::ReadOnly)
		? file.readAll()
		: QByteArray();
	_controller->show(Box(
		UnlockBox,
		Title(rel),
		EncryptedNoteHint(raw),
		crl::guard(this, [=](QString password) {
			if (!DecryptNote(raw, password)) {
				return false;
			}
			_passwords[rel] = password;
			if (_current == rel) {
				loadCurrent();
			}
			return true;
		})));
}

void Panel::lockCurrent() {
	if (!IsEncryptedNote(_current)) {
		return;
	}
	saveNow();
	_passwords.remove(_current);
	_editor->load(QString()); // drop the text from the undo stack too
	loadCurrent();
}

void Panel::encryptCurrent() {
	if (_current.isEmpty()
		|| IsEncryptedNote(_current)
		|| IsCanvasFile(_current)) {
		return;
	}
	const auto rel = _current;
	_controller->show(Box(
		SetPasswordBox,
		u"Encrypt \"%1\""_q.arg(Title(rel)),
		crl::guard(this, [=](QString password, QString hint) {
			if (_current != rel) {
				return;
			}
			saveNow();
			const auto text = _editor->toPlainText();
			auto to = rel;
			to.chop(QLatin1String(kNoteExtension).size());
			to += QString::fromLatin1(kEncryptedExtension);
			if (QFile::exists(Absolute(to))) {
				_controller->showToast(u"\"%1\" already exists."_q.arg(
					NameOf(to)));
				return;
			}
			const auto bytes = EncryptNote(text, password, hint);
			auto file = QSaveFile(Absolute(to));
			if (bytes.isEmpty()
				|| !file.open(QIODevice::WriteOnly)
				|| file.write(bytes) != bytes.size()
				|| !file.commit()
				|| DecryptNote(bytes, password) != text) {
				_controller->showToast(u"Could not encrypt the note."_q);
				return;
			}
			QFile::remove(Absolute(rel)); // no plain copy in the trash
			DeleteNoteHistory(rel);
			_passwords[to] = password;
			moved(rel, to);
			_editor->load(QString());
			loadCurrent();
			_tree->refresh();
			_controller->showToast(u"Encrypted. The password is asked "
				"once per session."_q);
		})));
}

void Panel::decryptCurrent() {
	if (!IsEncryptedNote(_current) || _locked) {
		return;
	}
	saveNow();
	const auto rel = _current;
	auto to = rel;
	to.chop(QLatin1String(kEncryptedExtension).size());
	to += QString::fromLatin1(kNoteExtension);
	if (QFile::exists(Absolute(to))) {
		_controller->showToast(u"\"%1\" already exists."_q.arg(NameOf(to)));
		return;
	}
	auto file = QSaveFile(Absolute(to));
	if (!file.open(QIODevice::WriteOnly)
		|| file.write(_editor->toPlainText().toUtf8()) < 0
		|| !file.commit()) {
		_controller->showToast(u"Could not save the note."_q);
		return;
	}
	QFile::remove(Absolute(rel));
	_passwords.remove(rel);
	moved(rel, to);
	loadCurrent();
	_tree->refresh();
	_controller->showToast(u"The password is removed."_q);
}

void Panel::showVersions() {
	if (_current.isEmpty()) {
		return;
	}
	saveNow();
	const auto rel = _current;
	_controller->show(Box(
		VersionsBox,
		rel,
		_editor->toPlainText(),
		crl::guard(this, [=](QString text) {
			if (_current != rel) {
				open(rel);
			}
			auto cursor = QTextCursor(_editor->document());
			cursor.beginEditBlock();
			cursor.select(QTextCursor::Document);
			cursor.insertText(text);
			cursor.endEditBlock();
			saveNow();
			_controller->showToast(u"Restored. Ctrl+Z brings the text back."_q);
		})));
}

// Leaving a table lines its columns up.
void Panel::formatTableLeft(int left, int now) {
	const auto document = _editor->document();
	auto block = document->findBlockByNumber(left);
	if (!block.isValid() || !IsTableRow(block.text())) {
		return;
	}
	auto first = block;
	while (first.previous().isValid() && IsTableRow(first.previous().text())) {
		first = first.previous();
	}
	auto last = block;
	while (last.next().isValid() && IsTableRow(last.next().text())) {
		last = last.next();
	}
	if (now >= first.blockNumber() && now <= last.blockNumber()) {
		return; // still inside
	}
	auto rows = QStringList();
	for (auto b = first; b.isValid(); b = b.next()) {
		rows.push_back(b.text());
		if (b == last) {
			break;
		}
	}
	const auto formatted = FormatTable(rows);
	if (formatted == rows) {
		return;
	}
	const auto from = first.position();
	const auto till = last.position() + last.length() - 1;
	const auto text = formatted.join('\n');
	const auto delta = int(text.size()) - (till - from);
	auto keep = _editor->textCursor();
	const auto position = keep.position();
	auto edit = QTextCursor(document);
	edit.setPosition(from);
	edit.setPosition(till, QTextCursor::KeepAnchor);
	edit.insertText(text);
	keep.setPosition((position >= till) ? (position + delta) : position);
	_editor->setTextCursor(keep);
}

void Panel::insertBlock(const QString &text, int cursorBack) {
	if (_current.isEmpty() || _editor->isReadOnly()) {
		return;
	}
	auto cursor = _editor->textCursor();
	cursor.beginEditBlock();
	if (!cursor.block().text().trimmed().isEmpty()) {
		cursor.movePosition(QTextCursor::EndOfBlock);
		cursor.insertText(u"\n"_q);
	}
	cursor.insertText(text);
	cursor.endEditBlock();
	cursor.setPosition(cursor.position() - cursorBack);
	_editor->setTextCursor(cursor);
	_editor->setFocus();
}

void Panel::openToday() {
	const auto rel = EnsureDailyNote(QDate::currentDate());
	if (rel.isEmpty()) {
		_controller->showToast(u"Could not create today's note."_q);
		return;
	}
	toggleTasks(false);
	toggleGraph(false);
	_tree->refresh();
	open(rel);
	_editor->setFocus();
}

void Panel::showCanvas(bool shown) {
	if (!shown) {
		if (_canvasView) {
			_canvasView->saveNow();
			_canvasView->hide();
		}
		return;
	}
	if (!_canvasView) {
		_canvasView = base::make_unique_q<CanvasView>(this, CanvasView::Callbacks{
			.textOf = [=](const QString &rel) {
				return (Inside(rel) && QFile::exists(Absolute(rel)))
					? textOf(rel)
					: QString();
			},
			.resolve = [=](const QString &target) {
				return resolveImage(target);
			},
			.openNote = crl::guard(this, [=](QString rel) {
				if (Inside(rel) && QFile::exists(Absolute(rel))) {
					open(rel);
				} else {
					followLink({ .kind = LinkHit::Kind::Note, .target = rel });
				}
			}),
			.editText = crl::guard(this, [=](
					QString text,
					Fn<void(QString)> done) {
				_controller->show(Box([=](not_null<Ui::GenericBox*> box) {
					box->setTitle(rpl::single(u"Card"_q));
					box->setWidth(st::boxWideWidth);
					const auto field = box->addRow(object_ptr<Ui::InputField>(
						box,
						st::defaultInputField,
						Ui::InputField::Mode::MultiLine,
						rpl::single(u"Text, Markdown works"_q),
						text));
					field->setMaxHeight(st::defaultInputField.heightMax * 4);
					const auto save = [=] {
						done(field->getLastText());
						box->closeBox();
					};
					field->submits() | rpl::on_next(save, field->lifetime());
					box->setFocusCallback([=] { field->setFocusFast(); });
					box->addButton(rpl::single(u"Save"_q), save);
					box->addButton(rpl::single(u"Cancel"_q), [=] {
						box->closeBox();
					});
				}));
			}),
			.chooseNote = crl::guard(this, [=](Fn<void(QString)> chosen) {
				_menu = base::make_unique_q<Ui::PopupMenu>(
					this,
					st::popupMenuWithIcons);
				auto notes = Current().tabs;
				for (const auto &rel : AllNotes()) {
					if (!notes.contains(rel)) {
						notes.push_back(rel);
					}
				}
				auto count = 0;
				for (const auto &rel : notes) {
					if (!rel.endsWith(kNoteExtension, Qt::CaseInsensitive)
						|| ++count > 25) {
						continue;
					}
					_menu->addAction(Title(rel), [=] { chosen(rel); });
				}
				_menu->popup(QCursor::pos());
			}),
			.toast = crl::guard(this, [=](QString text) {
				_controller->showToast(text);
			}),
		});
		_canvasView->setColors(graphColors());
	}
	_canvasView->load(Absolute(_current));
	_canvasView->show();
	updateGeometries();
}

void Panel::newCanvas() {
	const auto dir = targetDir();
	const auto rel = Join(
		dir,
		UniqueName(dir, u"Untitled"_q, QString::fromLatin1(kCanvasExtension)));
	if (!Inside(rel)) {
		return;
	}
	const auto path = Absolute(rel);
	QDir().mkpath(QFileInfo(path).absolutePath());
	auto file = QFile(path);
	if (!file.open(QIODevice::WriteOnly)) {
		return;
	}
	file.write("{\n\t\"nodes\":[],\n\t\"edges\":[]\n}\n");
	file.close();
	_tree->refresh();
	open(rel);
}

void Panel::showNewMenu(QPoint global) {
	_menu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::popupMenuWithIcons);
	_menu->addAction(u"New note"_q, crl::guard(this, [=] {
		newNote();
	}), &st::menuIconEdit);
	_menu->addAction(u"Today's note"_q, crl::guard(this, [=] {
		openToday();
	}), &st::menuIconSchedule);
	_menu->addAction(u"New from template…"_q, crl::guard(this, [=] {
		newFromTemplate();
	}), &st::menuIconAddToFolder);
	_menu->addAction(u"New canvas"_q, crl::guard(this, [=] {
		newCanvas();
	}), &st::notesMenuGraph);
	_menu->popup(global);
}

void Panel::chooseTemplate(Fn<void(QString rel)> chosen) {
	auto templates = Templates();
	if (templates.isEmpty()) {
		templates = CreateExampleTemplates();
		_tree->refresh();
		if (templates.isEmpty()) {
			_controller->showToast(u"Put notes into the \"%1\" folder to use "
				"them as templates."_q.arg(TemplatesFolder()));
			return;
		}
		_controller->showToast(u"Created example templates in \"%1\": edit "
			"them or add your own."_q.arg(TemplatesFolder()));
	}
	_menu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::popupMenuWithIcons);
	for (const auto &rel : templates) {
		_menu->addAction(Title(rel), crl::guard(this, [=] {
			chosen(rel);
		}), &st::menuIconEdit);
	}
	_menu->popup(QCursor::pos());
}

void Panel::insertTemplate() {
	if (_current.isEmpty()) {
		return;
	}
	chooseTemplate([=](QString rel) {
		const auto text = ApplyTemplate(
			textOf(rel),
			Title(_current),
			QDateTime::currentDateTime());
		_editor->textCursor().insertText(text);
		_editor->setFocus();
	});
}

void Panel::newFromTemplate() {
	chooseTemplate([=](QString templ) {
		const auto dir = targetDir();
		const auto rel = Join(
			dir,
			UniqueName(dir, Title(templ), kNoteExtension));
		if (!Inside(rel)) {
			return;
		}
		const auto path = Absolute(rel);
		QDir().mkpath(QFileInfo(path).absolutePath());
		auto file = QFile(path);
		if (!file.open(QIODevice::WriteOnly)) {
			return;
		}
		file.write(ApplyTemplate(
			textOf(templ),
			Title(rel),
			QDateTime::currentDateTime()).toUtf8());
		file.close();
		_tree->refresh();
		open(rel);
		_title->setFocus();
		_title->selectAll();
	});
}

void Panel::toggleGraph(bool shown) {
	if (!shown) {
		if (_graph) {
			_graph->hide();
			if (!_current.isEmpty()) {
				_editor->setFocus();
			}
		}
		updateGeometries();
		return;
	}
	if (_tasks && !_tasks->isHidden()) {
		_tasks->hide();
	}
	if (!_graph) {
		saveNow();
		_graph = base::make_unique_q<GraphView>(this, GraphView::Callbacks{
			.textOf = [=](const QString &rel) { return textOf(rel); },
			.open = crl::guard(this, [=](QString target) {
				toggleGraph(false);
				if (Inside(target) && QFile::exists(Absolute(target))) {
					open(target);
				} else {
					followLink({ .kind = LinkHit::Kind::Note, .target = target });
				}
			}),
			.openTag = crl::guard(this, [=](QString tag) {
				toggleGraph(false);
				if (!treeShown()) {
					setTreeShown(true);
				}
				setSearchMode(true, tag);
			}),
			.close = crl::guard(this, [=] { toggleGraph(false); }),
		});
		_graph->setColors(graphColors());
	} else {
		saveNow();
	}
	_graph->setCurrent(_current);
	_graph->reload();
	_graph->show();
	updateGeometries();
	_graph->setFocus();
}

AiColors Panel::aiColors() const {
	return {
		.bg = _colors.bg,
		.fg = _colors.fg,
		.sub = _colors.sub,
		.accent = _colors.accent,
		.link = _colors.link,
		.line = _colors.line,
		.codeBg = _colors.codeBg,
		.rowOver = _colors.rowOver,
		.selection = _colors.selection,
	};
}

AiContext Panel::aiContext() {
	const auto edit = [=](Fn<void(QTextCursor&)> action) {
		auto cursor = _editor->textCursor();
		cursor.beginEditBlock();
		action(cursor);
		cursor.endEditBlock();
		_editor->setTextCursor(cursor);
		_editor->ensureCursorVisible();
	};
	return {
		.currentPath = [=] { return _current; },
		.currentText = [=] { return _editor->toPlainText(); },
		.selection = [=] {
			return _editor->textCursor().selectedText().replace(
				QChar(0x2029),
				QChar('\n'));
		},
		.replaceSelection = [=](QString text) {
			edit([&](QTextCursor &cursor) { cursor.insertText(text); });
		},
		.insertAtCursor = [=](QString text) {
			edit([&](QTextCursor &cursor) {
				cursor.setPosition(cursor.selectionEnd());
				cursor.movePosition(QTextCursor::EndOfBlock);
				const auto empty = cursor.block().text().trimmed().isEmpty();
				cursor.insertText((empty ? QString() : u"\n\n"_q) + text);
			});
		},
		.insertAtStart = [=](QString text) {
			edit([&](QTextCursor &cursor) {
				cursor.movePosition(QTextCursor::Start);
				cursor.insertText(text + u"\n\n"_q);
			});
		},
		.appendToCurrent = [=](QString text) {
			edit([&](QTextCursor &cursor) {
				cursor.movePosition(QTextCursor::End);
				const auto all = _editor->toPlainText();
				const auto glue = all.trimmed().isEmpty()
					? QString()
					: all.endsWith(u"\n\n"_q)
					? QString()
					: all.endsWith('\n')
					? u"\n"_q
					: u"\n\n"_q;
				cursor.insertText(glue + text);
			});
		},
		.replaceNote = [=](QString text) {
			edit([&](QTextCursor &cursor) {
				cursor.select(QTextCursor::Document);
				cursor.insertText(text);
			});
		},
		.open = [=](QString rel) { open(rel); },
		.filesChanged = [=] {
			_tree->refresh();
			RemindersRescan();
		},
		.showBox = [=](object_ptr<Ui::BoxContent> box) {
			_controller->show(std::move(box));
		},
		.toast = [=](QString text) { _controller->showToast(text); },
	};
}

void Panel::toggleAi(bool shown) {
	if (shown) {
		if (!_ai) {
			_ai = base::make_unique_q<AiPanel>(this, aiContext());
			_ai->setColors(aiColors());
			_ai->closeRequests() | rpl::on_next([=] {
				toggleAi(false);
			}, _ai->lifetime());
		}
		_ai->show();
		updateGeometries();
		_ai->focusInput();
	} else if (_ai) {
		_ai->hide();
		updateGeometries();
		_editor->setFocus();
	}
}

bool Panel::eventFilter(QObject *o, QEvent *e) {
	if (o == _searchField.data() && e->type() == QEvent::KeyPress) {
		const auto key = static_cast<QKeyEvent*>(e)->key();
		if (key == Qt::Key_Escape) {
			setSearchMode(false);
			return true;
		}
	}
	return RpWidget::eventFilter(o, e);
}

QString Panel::textOf(const QString &rel) {
	if (rel == _current) {
		return _editor->toPlainText();
	}
	const auto path = Absolute(rel);
	const auto modified = QFileInfo(path).lastModified().toMSecsSinceEpoch();
	auto &cached = _textCache[rel];
	if (cached.first != modified) {
		auto file = QFile(path);
		cached = {
			modified,
			file.open(QIODevice::ReadOnly)
				? QString::fromUtf8(file.readAll())
				: QString(),
		};
	}
	return cached.second;
}

void Panel::setSearchMode(bool enabled, const QString &query) {
	if (enabled && !treeShown()) {
		setTreeShown(true);
	}
	_searchMode = enabled;
	_treeSearch->setActive(enabled);
	if (enabled) {
		if (!query.isEmpty()) {
			_searchField->setText(query);
		}
		refreshSearch();
	}
	updateGeometries();
	update();
	if (enabled) {
		_searchField->setFocus();
		_searchField->selectAll();
	} else {
		_editor->setFocus();
	}
}

void Panel::refreshSearch() {
	if (!_searchMode) {
		return;
	}
	using Row = SearchList::Row;
	using Kind = Row::Kind;
	const auto query = _searchField->text().trimmed();
	const auto text = [=](const QString &rel) { return textOf(rel); };
	auto rows = std::vector<Row>();
	const auto addHits = [&](const std::vector<SearchHit> &hits) {
		auto last = QString();
		for (const auto &hit : hits) {
			if (hit.rel != last) {
				last = hit.rel;
				rows.push_back({ Kind::Note, Title(hit.rel), hit.rel });
			}
			rows.push_back({ Kind::Hit, hit.text, hit.rel, hit.line });
		}
	};
	if (query.isEmpty()) {
		if (!_current.isEmpty()) {
			rows.push_back({ Kind::Section, u"Links to %1"_q.arg(Title(_current)) });
			const auto links = Backlinks(_current, text);
			if (links.empty()) {
				rows.push_back({ Kind::Empty, u"No notes link here yet"_q });
			}
			addHits(links);
		}
		rows.push_back({ Kind::Section, u"Tags"_q });
		const auto tags = CollectTags(text);
		if (tags.empty()) {
			rows.push_back({ Kind::Empty, u"No #tags yet"_q });
		}
		for (auto i = 0; i != int(tags.size()) && i != 60; ++i) {
			rows.push_back({
				.kind = Kind::Tag,
				.text = tags[i].first,
				.count = tags[i].second,
			});
		}
	} else {
		const auto results = SearchNotes(query, text, 300);
		rows.push_back({
			Kind::Section,
			results.empty()
				? u"Nothing found"_q
				: (results.size() == 1)
				? u"1 note"_q
				: u"%1 notes"_q.arg(results.size()),
		});
		for (const auto &result : results) {
			rows.push_back({ Kind::Note, Title(result.rel), result.rel });
			for (const auto &hit : result.hits) {
				rows.push_back({ Kind::Hit, hit.text, hit.rel, hit.line });
			}
		}
	}
	_searchList->setRows(std::move(rows), query);
}

void Panel::goToHeading(const QString &heading) {
	static const auto regex = QRegularExpression(u"^#{1,6}\\s+(.*?)\\s*$"_q);
	for (auto block = _editor->document()->begin(); block.isValid(); block = block.next()) {
		const auto m = regex.match(block.text());
		if (m.hasMatch() && !m.captured(1).compare(heading, Qt::CaseInsensitive)) {
			goToLine(block.blockNumber());
			return;
		}
	}
}

void Panel::followLink(const LinkHit &hit) {
	using Kind = LinkHit::Kind;
	switch (hit.kind) {
	case Kind::Url:
		if (!OpenTelegramLink(_controller, hit.target)) {
			QDesktopServices::openUrl(QUrl(hit.target));
		}
		return;
	case Kind::Tag:
		setSearchMode(true, hit.target);
		return;
	case Kind::Note:
		break;
	}
	if (hit.target.isEmpty()) {
		goToHeading(hit.heading); // [[#Heading]] in the same note
		return;
	}
	auto rel = ResolveNote(hit.target);
	if (rel.isEmpty()) {
		// Like Obsidian: following a link to a missing note creates it.
		auto path = QDir::cleanPath(hit.target.trimmed());
		if (!path.endsWith(kNoteExtension, Qt::CaseInsensitive)) {
			path += kNoteExtension;
		}
		if (!Inside(path)) {
			return;
		}
		const auto absolute = Absolute(path);
		QDir().mkpath(QFileInfo(absolute).absolutePath());
		auto file = QFile(absolute);
		if (!file.open(QIODevice::WriteOnly)) {
			return;
		}
		file.close();
		_tree->refresh();
		rel = path;
		_controller->showToast(u"Created \"%1\"."_q.arg(Title(rel)));
	}
	open(rel);
	if (!hit.heading.isEmpty()) {
		crl::on_main(this, [=] { goToHeading(hit.heading); });
	}
}

void Panel::updateSuggest() {
	if (_loading || _current.isEmpty() || !_editor->hasFocus()) {
		_suggest->hide();
		return;
	}
	const auto cursor = _editor->textCursor();
	if (cursor.hasSelection()) {
		_suggest->hide();
		return;
	}
	const auto text = cursor.block().text();
	const auto position = cursor.positionInBlock();
	const auto open = text.lastIndexOf(u"[["_q, position - 1);
	if (open < 0
		|| (open > 0 && text[open - 1] == '!')
		|| text.mid(open, position - open).contains(u"]]"_q)) {
		_suggest->hide();
		return;
	}
	const auto query = text.mid(open + 2, position - open - 2);
	if (query.contains('|') || query.contains('#') || query.size() > 80) {
		_suggest->hide();
		return;
	}
	auto starts = QStringList();
	auto contains = QStringList();
	auto startsSubs = QStringList();
	auto containsSubs = QStringList();
	for (const auto &rel : AllNotes()) {
		if (rel == _current) {
			continue;
		}
		const auto title = Title(rel);
		const auto folder = ParentOf(rel);
		if (title.startsWith(query, Qt::CaseInsensitive)) {
			starts.push_back(title);
			startsSubs.push_back(folder);
		} else if (title.contains(query, Qt::CaseInsensitive)) {
			contains.push_back(title);
			containsSubs.push_back(folder);
		}
	}
	auto titles = starts + contains;
	auto subs = startsSubs + containsSubs;
	if (titles.isEmpty()) {
		_suggest->hide();
		return;
	}
	titles = titles.mid(0, 8);
	subs = subs.mid(0, 8);
	_suggest->setItems(titles, subs);
	const auto rect = _editor->cursorRect(cursor);
	auto point = _editor->viewport()->mapTo(this, rect.bottomLeft());
	point.setX(std::clamp(point.x(), 0, std::max(width() - _suggest->width(), 0)));
	if (point.y() + _suggest->height() > height()) {
		point.setY(_editor->viewport()->mapTo(this, rect.topLeft()).y() - _suggest->height());
	}
	_suggest->move(point);
	_suggest->show();
	_suggest->raise();
}

void Panel::insertSuggestion(const QString &title) {
	auto cursor = _editor->textCursor();
	const auto block = cursor.block();
	const auto text = block.text();
	const auto position = cursor.positionInBlock();
	const auto open = text.lastIndexOf(u"[["_q, position - 1);
	if (open < 0) {
		_suggest->hide();
		return;
	}
	const auto closed = (text.mid(position, 2) == u"]]"_q);
	cursor.beginEditBlock();
	cursor.setPosition(block.position() + open + 2);
	cursor.setPosition(block.position() + position, QTextCursor::KeepAnchor);
	cursor.insertText(title + (closed ? QString() : u"]]"_q));
	if (closed) {
		cursor.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, 2);
	}
	cursor.endEditBlock();
	_editor->setTextCursor(cursor);
	_suggest->hide();
}

void Panel::updateLinksAfterRename(
		const QString &oldTitle,
		const QString &newTitle) {
	auto count = 0;
	for (const auto &rel : AllNotes()) {
		if (rel == _current) {
			const auto updated = RenameLinks(
				_editor->toPlainText(),
				oldTitle,
				newTitle);
			if (updated) {
				auto cursor = _editor->textCursor();
				const auto position = cursor.position();
				cursor.beginEditBlock();
				cursor.select(QTextCursor::Document);
				cursor.insertText(*updated);
				cursor.endEditBlock();
				cursor.setPosition(std::min(position, int(updated->size())));
				_editor->setTextCursor(cursor);
				++count;
			}
			continue;
		}
		const auto updated = RenameLinks(textOf(rel), oldTitle, newTitle);
		if (!updated) {
			continue;
		}
		auto file = QSaveFile(Absolute(rel));
		if (file.open(QIODevice::WriteOnly)
			&& file.write(updated->toUtf8()) >= 0
			&& file.commit()) {
			++count;
		}
	}
	if (count) {
		_controller->showToast((count == 1)
			? u"Updated the links in 1 note."_q
			: u"Updated the links in %1 notes."_q.arg(count));
	}
}

void Panel::applyFormat(Format format) {
	if (format == Format::Reminder) {
		addReminder();
	} else if (format == Format::Drawing) {
		newDrawing();
	} else if (format == Format::Align) {
		showAlignMenu();
	} else {
		ApplyFormat(_editor, format);
	}
}

namespace {

[[nodiscard]] QString ReminderWhen(TimeId when) {
	const auto date = QDateTime::fromSecsSinceEpoch(when);
	const auto today = QDate::currentDate();
	const auto time = date.time().toString(u"HH:mm"_q);
	const auto day = date.date();
	if (day == today) {
		return u"Today, "_q + time;
	} else if (day == today.addDays(1)) {
		return u"Tomorrow, "_q + time;
	} else if (day == today.addDays(-1)) {
		return u"Yesterday, "_q + time;
	}
	const auto format = (day.year() == today.year())
		? u"ddd d MMM"_q
		: u"d MMM yyyy"_q;
	return QLocale().toString(day, format) + u", "_q + time;
}


struct ReminderPreset {
	QString label;
	TimeId when = 0;
};

[[nodiscard]] TimeId LocalTime(QDate date, int hour, int minute = 0) {
	return TimeId(QDateTime(date, QTime(hour, minute)).toSecsSinceEpoch());
}

[[nodiscard]] std::vector<ReminderPreset> ReminderPresets() {
	const auto now = QDateTime::currentDateTime();
	const auto today = now.date();
	auto result = std::vector<ReminderPreset>();
	const auto hour = (now.toSecsSinceEpoch() + 3600 + 299) / 300 * 300;
	result.push_back({ u"In an hour"_q, TimeId(hour) });
	if (now.time().hour() < 18) {
		result.push_back({ u"This evening"_q, LocalTime(today, 19) });
	}
	const auto tomorrow = today.addDays(1);
	result.push_back({ u"Tomorrow morning"_q, LocalTime(tomorrow, 9) });
	auto monday = today.addDays(8 - today.dayOfWeek());
	if (monday == tomorrow) {
		monday = monday.addDays(7);
	}
	result.push_back({ u"Next week"_q, LocalTime(monday, 9) });
	return result;
}

} // namespace

// One box for every way of making a reminder: the user picks "what"
// and "when", the panel writes the "⏰ date time" line itself.
void Panel::showReminderBox(ReminderTarget target) {
	if (target.append) {
		target.line = QString();
	} else if (_current.isEmpty()) {
		return;
	}
	const auto stamp = target.append
		? std::optional<ReminderStamp>()
		: FindReminderStamp(target.line);
	const auto lineText = [&] {
		auto text = target.line;
		if (stamp) {
			text.remove(stamp->from, stamp->length);
		}
		static const auto prefix = QRegularExpression(
			u"^\\s*(?:[-*+]|\\d+[.)])\\s+(?:\\[[ xX]\\]\\s*)?"_q);
		text.remove(prefix);
		return text.simplified();
	}();
	const auto needsText = target.append || lineText.isEmpty();
	const auto where = _current.isEmpty()
		? u"Reminders"_q
		: Title(_current);

	_controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		struct State {
			std::vector<ReminderPreset> presets;
			TimeId custom = 0;
			int customIndex = 0;
			Fn<void()> refresh;
			Ui::InputField *field = nullptr;
		};
		const auto state = box->lifetime().make_state<State>();
		state->presets = ReminderPresets();
		state->customIndex = int(state->presets.size());
		if (stamp) {
			state->custom = stamp->when;
		}

		box->setTitle(rpl::single(stamp
			? u"Change reminder"_q
			: u"New reminder"_q));
		box->setWidth(st::boxWideWidth);
		const auto content = box->verticalLayout();

		Ui::AddSkip(content);
		if (needsText) {
			state->field = content->add(
				object_ptr<Ui::InputField>(
					content,
					st::defaultInputField,
					rpl::single(u"What to remind about"_q),
					QString()),
				st::boxRowPadding);
		} else {
			content->add(
				object_ptr<Ui::FlatLabel>(
					content,
					rpl::single(QChar(0x00AB) + lineText + QChar(0x00BB)),
					st::boxLabel),
				st::boxRowPadding);
		}
		Ui::AddSkip(content);
		Ui::AddSubsectionTitle(content, rpl::single(u"When"_q));

		const auto group = std::make_shared<Ui::RadioenumGroup<int>>(
			stamp ? state->customIndex : 0);
		const auto times = content->add(
			object_ptr<Xogram::Cards::CardList>(content));
		times->setCompact(true);
		state->refresh = [=] {
			using namespace Xogram::Cards;
			const auto tile = [](TimeId when) {
				return ClockTile(
					base::unixtime::parse(when).time(),
					st::xoCardCompactAvatar);
			};
			auto cards = std::vector<Card>();
			for (auto i = 0; i != int(state->presets.size()); ++i) {
				const auto &preset = state->presets[i];
				cards.push_back({
					.id = QString::number(i),
					.title = preset.label,
					.subtitle = ReminderWhen(preset.when),
					.preview = tile(preset.when),
					.selected = (group->current() == i),
				});
			}
			cards.push_back({
				.id = QString::number(state->customIndex),
				.title = state->custom ? u"Chosen time"_q : u"Pick date and time…"_q,
				.subtitle = state->custom
					? (ReminderWhen(state->custom) + u" · click to change"_q)
					: u"any day and hour"_q,
				.preview = state->custom
					? tile(state->custom)
					: LetterTile(u"custom"_q, u"…"_q, st::xoCardCompactAvatar),
				.selected = (group->current() == state->customIndex),
			});
			times->setCards(std::move(cards));
		};
		state->refresh();

		const auto pick = [=] {
			const auto now = base::unixtime::now();
			const auto initial = (state->custom > now)
				? state->custom
				: state->presets.front().when;
			box->uiShow()->showBox(Box([=](not_null<Ui::GenericBox*> inner) {
				Ui::ChooseDateTimeBox(inner, {
					.title = rpl::single(u"Date and time"_q),
					.submit = rpl::single(u"Choose"_q),
					.done = crl::guard(box, [=](TimeId when) {
						state->custom = when;
						group->setValue(state->customIndex);
						state->refresh();
						inner->closeBox();
					}),
					.time = initial,
				});
			}));
		};
		times->clicks() | rpl::on_next([=](QString id) {
			const auto value = id.toInt();
			const auto again = (group->current() == value);
			group->setValue(value);
			state->refresh();
			if (value == state->customIndex && (!state->custom || again)) {
				pick(); // a second click on the chosen time changes it
			}
		}, times->lifetime());

		Ui::AddSkip(content);
		Ui::AddDividerText(
			content,
			rpl::single(u"Saved in \"%1\" as a line with ⏰. Tick the checkbox "
				"or delete the line to cancel it."_q.arg(where)));

		const auto submit = [=] {
			const auto value = group->current();
			const auto when = (value == state->customIndex)
				? state->custom
				: state->presets[value].when;
			if (!when) {
				pick();
				return;
			}
			const auto text = state->field
				? state->field->getLastText().simplified()
				: QString();
			box->closeBox();
			if (target.append) {
				appendReminder(text, when);
			} else {
				setLineReminder(target.block, target.line, text, when);
			}
		};
		if (state->field) {
			state->field->submits() | rpl::on_next(submit, box->lifetime());
			box->setFocusCallback([=] { state->field->setFocusFast(); });
		}
		box->addButton(
			rpl::single(stamp ? u"Save"_q : u"Create"_q),
			submit);
		box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
		if (stamp) {
			box->addLeftButton(rpl::single(u"Remove"_q), [=] {
				box->closeBox();
				setLineReminder(target.block, target.line, QString(), 0);
			});
		}
	}));
}

void Panel::addReminder() {
	if (_current.isEmpty()) {
		showReminderBox({ .append = true });
		return;
	}
	const auto block = _editor->textCursor().block();
	showReminderBox({ .block = block.blockNumber(), .line = block.text() });
}

void Panel::setLineReminder(
		int number,
		const QString &line,
		const QString &text,
		TimeId when) {
	auto target = _editor->document()->findBlockByNumber(number);
	if (!target.isValid() || target.text() != line) {
		target = _editor->document()->find(line).block();
	}
	if (!target.isValid()) {
		return;
	}
	auto result = target.text();
	if (!when) {
		if (const auto found = FindReminderStamp(result)) {
			auto from = found->from;
			while (from > 0 && result[from - 1].isSpace()) {
				--from;
			}
			result.remove(from, found->from + found->length - from);
		}
	} else if (result.trimmed().isEmpty()) {
		result = u"- [ ] "_q
			+ (text.isEmpty() ? u"Reminder"_q : text)
			+ u" "_q
			+ FormatReminderStamp(when);
	} else {
		result = SetReminderStamp(result, when);
	}
	ReplaceBlock(target, result);
	auto cursor = QTextCursor(target);
	cursor.movePosition(QTextCursor::EndOfBlock);
	_editor->setTextCursor(cursor);
	_editor->setFocus();
	saveNow();
}

void Panel::appendReminder(const QString &text, TimeId when) {
	if (_current.isEmpty()) {
		const auto rel = u"Reminders.md"_q;
		const auto path = Absolute(rel);
		if (!QFile::exists(path)) {
			QDir().mkpath(QFileInfo(path).absolutePath());
			auto file = QSaveFile(path);
			if (file.open(QIODevice::WriteOnly)) {
				file.write("# Reminders\n");
				file.commit();
			}
			_tree->refresh();
		}
		open(rel);
		if (_current != rel) {
			return;
		}
	}
	const auto document = _editor->document();
	auto cursor = QTextCursor(document);
	cursor.movePosition(QTextCursor::End);
	const auto last = document->lastBlock().text();
	cursor.insertText((last.trimmed().isEmpty() ? QString() : u"\n"_q)
		+ u"- [ ] "_q
		+ (text.isEmpty() ? u"Reminder"_q : text)
		+ u" "_q
		+ FormatReminderStamp(when));
	_editor->setTextCursor(cursor);
	_editor->ensureCursorVisible();
	saveNow();
}

void Panel::showReminders() {
	_menu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::popupMenuWithIcons);
	const auto now = base::unixtime::now();
	const auto all = UpcomingReminders();
	auto overdue = std::vector<Reminder>();
	auto upcoming = std::vector<Reminder>();
	for (const auto &reminder : all) {
		(reminder.when <= now ? overdue : upcoming).push_back(reminder);
	}
	const auto label = [](const Reminder &reminder) {
		auto text = reminder.text.isEmpty()
			? Title(reminder.rel)
			: reminder.text;
		if (text.size() > 40) {
			text = text.left(39) + QChar(0x2026);
		}
		return ReminderWhen(reminder.when) + u"  ·  "_q + text;
	};
	const auto add = [&](const Reminder &reminder) {
		const auto rel = reminder.rel;
		const auto line = reminder.line;
		_menu->addAction(label(reminder), crl::guard(this, [=] {
			RequestOpenNote({ rel, line });
		}));
	};
	const auto header = [&](const QString &text) {
		_menu->addAction(text, [] {})->setEnabled(false);
	};
	_menu->addAction(u"New reminder…"_q, crl::guard(this, [=] {
		showReminderBox({ .append = true });
	}), &st::menuIconSchedule);
	if (!all.empty()) {
		_menu->addSeparator();
	}
	if (!overdue.empty()) {
		header(u"Overdue"_q);
		const auto shown = std::min(int(overdue.size()), 5);
		for (auto i = int(overdue.size()) - shown; i != int(overdue.size()); ++i) {
			add(overdue[i]);
		}
	}
	if (!upcoming.empty()) {
		if (!overdue.empty()) {
			_menu->addSeparator();
		}
		header(u"Upcoming"_q);
		const auto shown = std::min(int(upcoming.size()), 15);
		for (auto i = 0; i != shown; ++i) {
			add(upcoming[i]);
		}
	}
	_menu->popup(_reminders->mapToGlobal(QPoint(0, _reminders->height())));
}

void Panel::openRequested() {
	const auto request = TakeOpenRequest();
	if (!request
		|| !Inside(request->rel)
		|| !QFile::exists(Absolute(request->rel))) {
		return;
	}
	open(request->rel);
	goToLine(request->line);
	crl::on_main(this, [=, line = request->line] { goToLine(line); });
}

void Panel::goToLine(int line) {
	const auto block = _editor->document()->findBlockByNumber(line);
	if (!block.isValid()) {
		return;
	}
	auto cursor = QTextCursor(block);
	cursor.movePosition(QTextCursor::EndOfBlock);
	_editor->setTextCursor(cursor);
	_editor->ensureCursorVisible();
	_editor->setFocus();
}

void Panel::normalizeReminder(int block) {
	const auto target = _editor->document()->findBlockByNumber(block);
	if (!target.isValid()) {
		return;
	}
	if (const auto fixed = NormalizeReminderLine(target.text())) {
		ReplaceBlock(target, *fixed);
	}
}

bool Panel::appendClip(const QString &rel, const QString &markdown) {
	if (rel != _current || _loading) {
		return false;
	}
	auto cursor = QTextCursor(_editor->document());
	cursor.movePosition(QTextCursor::End);
	const auto text = _editor->toPlainText();
	const auto prefix = text.isEmpty()
		? QString()
		: text.endsWith(u"\n\n"_q)
		? QString()
		: text.endsWith('\n')
		? u"\n"_q
		: u"\n\n"_q;
	cursor.insertText(prefix + markdown);
	_editor->setTextCursor(cursor);
	saveNow();
	return true; // the editor owns this note, never write behind it
}

bool Panel::applyReminderEdit(
		const QString &rel,
		int line,
		const QString &before,
		const QString &after) {
	if (rel != _current) {
		return false;
	}
	auto target = _editor->document()->findBlockByNumber(line);
	if (!target.isValid() || target.text() != before) {
		target = QTextBlock();
		for (auto b = _editor->document()->begin(); b.isValid(); b = b.next()) {
			if (b.text() == before) {
				target = b;
				break;
			}
		}
	}
	if (target.isValid()) {
		ReplaceBlock(target, after);
		saveNow();
	}
	return true; // the editor owns this note, never write behind it
}

void Panel::newNote() {
	const auto dir = targetDir();
	const auto rel = Join(dir, UniqueName(dir, u"Untitled"_q, kNoteExtension));
	const auto path = Absolute(rel);
	if (!Inside(rel)) {
		return;
	}
	QDir().mkpath(QFileInfo(path).absolutePath());
	auto file = QFile(path);
	if (!file.open(QIODevice::WriteOnly)) {
		return;
	}
	file.close();
	_tree->refresh();
	open(rel);
	_title->setFocus();
	_title->selectAll();
}

void Panel::newFolder() {
	const auto dir = targetDir();
	const auto rel = Join(dir, UniqueName(dir, u"New folder"_q, QString()));
	if (!Inside(rel) || !QDir().mkpath(Absolute(rel))) {
		return;
	}
	_tree->refresh();
	_tree->startRename(rel);
}

bool Panel::rename(const QString &rel, QString name) {
	name = name.trimmed();
	if (!ValidName(name)) {
		return false;
	}
	const auto dir = QFileInfo(Absolute(rel)).isDir();
	const auto extension = IsEncryptedNote(rel)
		? QString::fromLatin1(kEncryptedExtension)
		: IsCanvasFile(rel)
		? QString::fromLatin1(kCanvasExtension)
		: QString::fromLatin1(kNoteExtension);
	if (!dir && !name.endsWith(extension, Qt::CaseInsensitive)) {
		name += extension;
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
	MoveNoteHistory(rel, to);
	moved(rel, to);
	if (!dir && Title(rel) != Title(to)) {
		updateLinksAfterRename(Title(rel), Title(to));
	}
	return true;
}

bool Panel::move(const QString &from, const QString &toDir) {
	const auto to = Join(toDir, NameOf(from));
	if (!Inside(to) || QFile::exists(Absolute(to))) {
		return false;
	}
	if (from == _current || _current.startsWith(from + '/')) {
		saveNow();
	}
	if (!QDir().rename(Absolute(from), Absolute(to))) {
		return false;
	}
	MoveNoteHistory(from, to);
	moved(from, to);
	return true;
}

void Panel::remove(const QString &rel) {
	const auto dir = QFileInfo(Absolute(rel)).isDir();
	const auto text = dir
		? u"Delete the folder \"%1\" with all its notes? "
			"It will be moved to the trash."_q.arg(NameOf(rel))
		: u"Delete \"%1\"? It will be moved to the trash."_q.arg(Title(rel));
	_controller->show(Ui::MakeConfirmBox({
		.text = text,
		.confirmed = crl::guard(this, [=](Fn<void()> close) {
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
			_tree->select(QString());
			_tree->refresh();
			RemindersRescan();
			close();
		}),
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
	auto positions = base::flat_map<QString, std::pair<int, int>>();
	for (const auto &[path, position] : _positions) {
		positions.emplace(map(path), position);
	}
	_positions = std::move(positions);
	auto passwords = base::flat_map<QString, QString>();
	for (const auto &[path, password] : _passwords) {
		passwords.emplace(map(path), password);
	}
	_passwords = std::move(passwords);
	_textCache.clear();
	const auto current = map(_current);
	_tree->renamed(from, to);
	RemindersRescan();
	if (current != _current) {
		_current = current;
		Current().current = current;
		const auto watched = _fileWatcher.files();
		if (!watched.isEmpty()) {
			_fileWatcher.removePaths(watched);
		}
		_fileWatcher.addPath(Absolute(current));
		if (IsCanvasFile(current) && _canvasView) {
			_canvasView->load(Absolute(current));
		}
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
	AttachRemindersSession(&controller->session());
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

int Host::layout(QRect area, bool chatShown, bool oneColumn, int topBarsHeight) {
	_areaRight = area.x() + area.width();
	_areaWidth = area.width();
	const auto belowTopBars = QRect(
		area.x(),
		area.y() + topBarsHeight,
		area.width(),
		std::max(0, area.height() - topBarsHeight));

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
			_areaRight - _floating->width() - st::notesRowMargin,
			belowTopBars.y());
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
		_panel->setGeometry(belowTopBars);
		_panel->raise();
		return 0;
	}
	const auto minimal = st::notesColumnMinWidth;
	const auto maximal = area.width() - st::columnMinimalWidthMain;
	if (maximal < minimal) {
		_resize = nullptr;
		_panel->setCompact(true);
		_panel->setGeometry(belowTopBars);
		_panel->raise();
		return 0;
	}
	// Side-column split mode: Notes owns its own column full-height from y = 0
	// while top bars (_player/_callTopBar/_exportTopBar) span only the chat width.
	const auto saved = Current().columnWidth
		? style::ConvertScale(Current().columnWidth)
		: st::notesColumnDefaultWidth;
	const auto width = std::clamp(saved, minimal, maximal);
	_panel->setCompact(true);
	_panel->setGeometry(_areaRight - width, area.y(), width, area.height());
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
