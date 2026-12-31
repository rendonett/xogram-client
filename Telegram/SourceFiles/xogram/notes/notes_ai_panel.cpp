// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_ai_panel.h"

#include "xogram/plugins/xogram_plugins_workshop.h"
#include "ui/boxes/confirm_box.h"
#include "ui/widgets/labels.h"

#include "xogram/ui/xogram_cards.h"

#include "xogram/notes/notes_ai.h"
#include "xogram/notes/notes_settings.h"

#include "base/call_delayed.h"
#include "base/timer.h"
#include "settings/settings_common.h"
#include "ui/abstract_button.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/fields/password_input.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_notes.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QJsonDocument>
#include <QtCore/QSaveFile>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtWidgets/QApplication>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QTextBrowser>

namespace Xogram::Notes {
namespace {

constexpr auto kRenderDelay = crl::time(60);
constexpr auto kReadLimit = 100000;
constexpr auto kSearchLimit = 80;
constexpr auto kListLimit = 500;

struct ActionSpec {
	QString label;
	QString prompt; // %1 is "the selected text" or "the current note"
};

[[nodiscard]] std::vector<ActionSpec> Actions() {
	return {
		{ u"Fix spelling"_q, u"Fix spelling, grammar and punctuation in "
			"%1. Keep the meaning, the language and the Markdown."_q },
		{ u"Improve"_q, u"Rewrite %1 so it reads better: clearer and "
			"smoother, same language and meaning."_q },
		{ u"Format"_q, u"Format %1 nicely with Markdown: headings, lists, "
			"bold key points, a table where it helps, an emoji or two. "
			"Keep all the content."_q },
		{ u"Summarize"_q, u"Summarize %1 in a few bullet points. Answer in "
			"the chat, don't edit the note."_q },
		{ u"Continue"_q, u"Continue writing the current note from where it "
			"ends, in the same style, and append the new text to it."_q },
		{ u"Translate"_q, u"Translate %1 to English, or to Russian if it is "
			"English already. Keep the Markdown."_q },
		{ u"Ideas"_q, u"Suggest ideas to develop %1. Answer in the chat."_q },
	};
}

[[nodiscard]] QJsonObject Schema(
		std::vector<std::pair<QString, QString>> properties,
		QStringList required,
		QJsonObject extra = {}) {
	auto object = QJsonObject();
	for (const auto &[name, description] : properties) {
		auto property = extra.value(name).toObject();
		if (property.isEmpty()) {
			property = QJsonObject{ { u"type"_q, u"string"_q } };
		}
		property.insert(u"description"_q, description);
		object.insert(name, property);
	}
	return QJsonObject{
		{ u"type"_q, u"object"_q },
		{ u"properties"_q, object },
		{ u"required"_q, QJsonArray::fromStringList(required) },
	};
}

[[nodiscard]] std::vector<ActionSpec> PluginActions() {
	return {
		{ u"New plugin"_q, u"I want a new plugin. If it is not clear what "
			"it should do, ask me in one short message; otherwise write it, "
			"check it and save the draft."_q },
		{ u"Fix the last one"_q, u"Read the log and the code of the plugin "
			"we worked on last, find what is wrong and save a fixed draft."_q },
		{ u"My plugins"_q, u"List my plugins and say in a line what each "
			"one does."_q },
	};
}

struct IdeaSpec {
	QString label;
	QString about;
	QString prompt;
};

[[nodiscard]] std::vector<IdeaSpec> PluginIdeas() {
	return {
		{ u"Away auto-reply"_q, u"answers private chats while you are away"_q,
			u"A plugin that answers private messages with a text from its "
			"settings while a switch \"Away\" is on, once per chat per "
			"hour."_q },
		{ u"Hide by keywords"_q, u"a spam filter for incoming messages"_q,
			u"A plugin that hides incoming messages containing words from a "
			"list in its settings."_q },
		{ u"Keyword alert"_q, u"a toast when someone mentions your words"_q,
			u"A plugin that shows a toast and logs the chat when an incoming "
			"message mentions words from its settings."_q },
		{ u"Text shortcuts"_q, u".addr becomes your address, and so on"_q,
			u"A plugin that replaces .name in outgoing messages with a text "
			"from its settings; the pairs are set as name=text lines."_q },
		{ u"Quick translate"_q, u"a menu item that translates a message"_q,
			u"A plugin with a message menu item \"Translate to English\" that "
			"sends the translation of the message to the same chat using a "
			"free translation service."_q },
		{ u"Note from a message"_q, u"a message goes to your daily note"_q,
			u"A plugin with a message menu item that appends the message text "
			"with a link to it to my daily note."_q },
	};
}

[[nodiscard]] std::vector<Ai::ToolSpec> PluginTools() {
	const auto schema = [](
			std::vector<std::pair<QString, QString>> fields,
			QStringList required) {
		auto properties = QJsonObject();
		for (const auto &[name, description] : fields) {
			properties.insert(name, QJsonObject{
				{ u"type"_q, u"string"_q },
				{ u"description"_q, description },
			});
		}
		return QJsonObject{
			{ u"type"_q, u"object"_q },
			{ u"properties"_q, properties },
			{ u"required"_q, QJsonArray::fromStringList(required) },
		};
	};
	return {
		{
			u"list_plugins"_q,
			u"Installed plugins and drafts: id, name, version, on or off, "
				"load errors."_q,
			schema({}, {}),
		},
		{
			u"read_plugin"_q,
			u"The code of a plugin or a draft by its id."_q,
			schema({ { u"id"_q, u"The plugin id."_q } }, { u"id"_q }),
		},
		{
			u"plugin_log"_q,
			u"The latest lines of a plugin's log: errors, tracebacks and "
				"its own self.log lines."_q,
			schema({ { u"id"_q, u"The plugin id."_q } }, { u"id"_q }),
		},
		{
			u"check_plugin"_q,
			u"Checks the code without running it: syntax and metadata."_q,
			schema({ { u"code"_q, u"The whole .plugin file."_q } }, { u"code"_q }),
		},
		{
			u"save_plugin"_q,
			u"Checks and saves the code as a draft. It does not run: the "
				"user reads it and presses Install. Always save the whole "
				"file."_q,
			schema({ { u"code"_q, u"The whole .plugin file."_q } }, { u"code"_q }),
		},
	};
}

[[nodiscard]] std::vector<Ai::ToolSpec> Tools() {
	return {
		{
			u"list_notes"_q,
			u"List the notes (Markdown files) with their sizes. Optionally "
				"only inside one folder."_q,
			Schema({ { u"folder"_q, u"Folder relative to the notes root, "
				"empty for all."_q } }, {}),
		},
		{
			u"search_notes"_q,
			u"Find lines containing the text in all notes, case-"
				"insensitive. Returns path:line: text."_q,
			Schema({ { u"query"_q, u"Text to find."_q } }, { u"query"_q }),
		},
		{
			u"read_note"_q,
			u"Read a note by its path relative to the notes root, like "
				"\"Ideas/Plugins.md\"."_q,
			Schema({ { u"path"_q, u"Note path."_q } }, { u"path"_q }),
		},
		{
			u"get_current_note"_q,
			u"The note open in the editor: path, selected text and the full "
				"text (including unsaved edits)."_q,
			Schema({}, {}),
		},
		{
			u"replace_selection"_q,
			u"Replace the selected text in the open note (inserts at the "
				"cursor if nothing is selected). Undoable by the user."_q,
			Schema({ { u"text"_q, u"New Markdown text."_q } }, { u"text"_q }),
		},
		{
			u"insert_text"_q,
			u"Insert text into the open note at the cursor, the start or "
				"the end."_q,
			Schema({
				{ u"text"_q, u"Markdown text to insert."_q },
				{ u"where"_q, u"\"cursor\", \"start\" or \"end\"."_q },
			}, { u"text"_q }, QJsonObject{
				{ u"where"_q, QJsonObject{
					{ u"type"_q, u"string"_q },
					{ u"enum"_q, QJsonArray{ u"cursor"_q, u"start"_q, u"end"_q } },
				} },
			}),
		},
		{
			u"replace_note"_q,
			u"Replace the whole text of the open note. Undoable by the "
				"user."_q,
			Schema({ { u"content"_q, u"The new full Markdown text."_q } },
				{ u"content"_q }),
		},
		{
			u"create_note"_q,
			u"Create a new note and open it. The path is relative to the "
				"notes root; folders are created as needed."_q,
			Schema({
				{ u"path"_q, u"Like \"Ideas/New idea.md\"."_q },
				{ u"content"_q, u"Markdown text."_q },
			}, { u"path"_q, u"content"_q }),
		},
		{
			u"append_to_note"_q,
			u"Append text to the end of any note."_q,
			Schema({
				{ u"path"_q, u"Note path."_q },
				{ u"text"_q, u"Markdown text."_q },
			}, { u"path"_q, u"text"_q }),
		},
	};
}

[[nodiscard]] bool SafeRel(const QString &rel) {
	const auto clean = QDir::cleanPath(rel);
	return !clean.isEmpty()
		&& !clean.startsWith(u".."_q)
		&& !QDir::isAbsolutePath(clean)
		&& !clean.startsWith('.');
}

[[nodiscard]] QString NoteRel(QString path) {
	path = QDir::cleanPath(path.trimmed());
	if (!path.endsWith(u".md"_q, Qt::CaseInsensitive)) {
		path += u".md"_q;
	}
	return path;
}

[[nodiscard]] QStringList AllNotes(const QString &folder = QString()) {
	auto result = QStringList();
	const auto root = QDir(Folder());
	auto it = QDirIterator(
		folder.isEmpty() ? root.path() : root.filePath(folder),
		{ u"*.md"_q },
		QDir::Files,
		QDirIterator::Subdirectories);
	while (it.hasNext()) {
		const auto rel = root.relativeFilePath(it.next());
		if (!rel.startsWith('.') && !rel.contains(u"/."_q)) {
			result.push_back(rel);
		}
	}
	result.sort(Qt::CaseInsensitive);
	return result;
}

[[nodiscard]] QString ReadFile(const QString &path) {
	auto file = QFile(path);
	return file.open(QIODevice::ReadOnly)
		? QString::fromUtf8(file.readAll())
		: QString();
}

bool WriteFile(const QString &path, const QString &text) {
	QDir().mkpath(QFileInfo(path).absolutePath());
	auto file = QSaveFile(path);
	return file.open(QIODevice::WriteOnly)
		&& (file.write(text.toUtf8()) >= 0)
		&& file.commit();
}

[[nodiscard]] QString Describe(const Ai::ToolCall &call) {
	const auto arg = [&](const QString &key) {
		return call.arguments.value(key).toString();
	};
	if (call.name == u"list_notes"_q) {
		return u"looked through the notes"_q;
	} else if (call.name == u"search_notes"_q) {
		return u"searched for “%1”"_q.arg(arg(u"query"_q));
	} else if (call.name == u"read_note"_q) {
		return u"read %1"_q.arg(arg(u"path"_q));
	} else if (call.name == u"get_current_note"_q) {
		return u"read the open note"_q;
	} else if (call.name == u"replace_selection"_q) {
		return u"✎ replaced the selection"_q;
	} else if (call.name == u"insert_text"_q) {
		return u"✎ inserted text"_q;
	} else if (call.name == u"replace_note"_q) {
		return u"✎ rewrote the note"_q;
	} else if (call.name == u"create_note"_q) {
		return u"✎ created %1"_q.arg(arg(u"path"_q));
	} else if (call.name == u"append_to_note"_q) {
		return u"✎ added to %1"_q.arg(arg(u"path"_q));
	}
	return call.name;
}

} // namespace

class AiPanel::IconButton final : public Ui::AbstractButton {
public:
	IconButton(QWidget *parent, const style::icon &icon)
	: AbstractButton(parent)
	, _icon(icon) {
		resize(st::notesHeaderButtonSize, st::notesHeaderButtonSize);
		setCursor(style::cur_pointer);
	}

	void setColors(QColor fg, QColor fgOver, QColor bgOver) {
		_fg = fg;
		_fgOver = fgOver;
		_bgOver = bgOver;
		update();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		const auto over = isOver() || isDown();
		if (over) {
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(_bgOver);
			p.drawRoundedRect(rect(), st::notesRowRadius, st::notesRowRadius);
		}
		_icon.paint(
			p,
			(width() - _icon.width()) / 2,
			(height() - _icon.height()) / 2,
			width(),
			over ? _fgOver : _fg);
	}

	void onStateChanged(State was, StateChangeSource source) override {
		update();
	}

private:
	const style::icon &_icon;
	QColor _fg;
	QColor _fgOver;
	QColor _bgOver;

};

class AiPanel::Chip final : public Ui::AbstractButton {
public:
	Chip(QWidget *parent, const QString &text)
	: AbstractButton(parent)
	, _text(text) {
		_font = st::normalFont->f;
		const auto metrics = QFontMetrics(_font);
		resize(
			metrics.horizontalAdvance(_text) + 2 * st::notesAiChipPadding,
			st::notesAiChipHeight);
		setCursor(style::cur_pointer);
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
		const auto radius = height() / 2.;
		p.drawRoundedRect(rect(), radius, radius);
		p.setPen(_fg);
		p.setFont(_font);
		p.drawText(rect(), Qt::AlignCenter, _text);
	}

	void onStateChanged(State was, StateChangeSource source) override {
		update();
	}

private:
	QString _text;
	QFont _font;
	QColor _bg;
	QColor _bgOver;
	QColor _fg;

};

class AiPanel::Input final : public QPlainTextEdit {
public:
	explicit Input(QWidget *parent) : QPlainTextEdit(parent) {
		setFrameShape(QFrame::NoFrame);
		setPlaceholderText(u"Ask about your notes…"_q);
		setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		setTabChangesFocus(true);
	}

	Fn<void()> submitted;

	[[nodiscard]] int wantedHeight() const {
		const auto lines = std::max(int(document()->size().height()), 1);
		const auto line = QFontMetrics(font()).lineSpacing();
		return std::clamp(
			lines * line + 2 * int(document()->documentMargin()) + 4,
			st::notesAiInputMin,
			st::notesAiInputMax);
	}

protected:
	void keyPressEvent(QKeyEvent *e) override {
		if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter)
			&& !(e->modifiers() & Qt::ShiftModifier)) {
			if (submitted) {
				submitted();
			}
			return;
		}
		QPlainTextEdit::keyPressEvent(e);
	}

};

AiPanel::AiPanel(QWidget *parent, AiContext context)
: RpWidget(parent)
, _context(std::move(context))
, _settings(Ui::CreateChild<IconButton>(this, st::notesSettingsIcon))
, _clear(Ui::CreateChild<IconButton>(this, st::notesIconAiClear))
, _close(Ui::CreateChild<IconButton>(this, st::notesCloseIcon))
, _chat(Ui::CreateChild<QTextBrowser>(this))
, _mode(Ui::CreateChild<Chip>(this, u"Plugins"_q))
, _input(Ui::CreateChild<Input>(this))
, _send(Ui::CreateChild<IconButton>(this, st::notesSendIcon))
, _stop(Ui::CreateChild<IconButton>(this, st::notesIconAiStop)) {
	_pluginEngine = std::make_unique<Ai::Engine>(PluginTools(), Ai::Engine::Callbacks{
		.updated = [=] { renderDelayed(); },
		.runTool = [=](const Ai::ToolCall &call) {
			return runPluginTool(call.name, call.arguments);
		},
		.context = [] { return QString(); },
		.finished = [=] {
			render();
			updateBusy();
		},
		.system = [] {
			return Plugins::Workshop::Reference()
				+ u"\n\nWork like this: write the whole plugin, call "
				"check_plugin and fix what it reports, then save_plugin. "
				"Tell the user in a sentence or two what the plugin does "
				"and that the Install link under your message turns it on. "
				"Never claim it is installed. To fix a plugin read its log "
				"and code first. Answer in the language the user writes "
				"in. Plugins now:\n"_q
				+ Plugins::Workshop::List();
		},
	});
	_engine = std::make_unique<Ai::Engine>(Tools(), Ai::Engine::Callbacks{
		.updated = [=] { renderDelayed(); },
		.runTool = [=](const Ai::ToolCall &call) {
			return runTool(call.name, call.arguments);
		},
		.context = [=] { return contextLine(); },
		.finished = [=] {
			render();
			updateBusy();
		},
	});

	_settings->setToolTip(u"AI settings"_q);
	_settings->setClickedCallback([=] {
		_context.showBox(Box(AiSettingsBox));
	});
	_clear->setToolTip(u"New chat"_q);
	_clear->setClickedCallback([=] {
		engine().clear();
		render();
		updateBusy();
	});
	_close->setToolTip(u"Close the assistant"_q);
	_close->setClickedCallback([=] { _closeRequests.fire({}); });

	_chat->setFrameShape(QFrame::NoFrame);
	_chat->setOpenLinks(false);
	_chat->setOpenExternalLinks(false);
	_chat->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	QObject::connect(_chat, &QTextBrowser::anchorClicked, [=](const QUrl &url) {
		linkClicked(url);
	});

	for (const auto &action : Actions()) {
		const auto chip = Ui::CreateChild<Chip>(this, action.label);
		const auto prompt = action.prompt;
		chip->setClickedCallback([=] { sendAction(prompt); });
		_chips.push_back(chip);
	}
	for (const auto &action : PluginActions()) {
		const auto chip = Ui::CreateChild<Chip>(this, action.label);
		const auto prompt = action.prompt;
		chip->setClickedCallback([=] { sendAction(prompt); });
		chip->hide();
		_pluginChips.push_back(chip);
	}
	_mode->setToolTip(u"Write plugins with the assistant"_q);
	_mode->setClickedCallback([=] { setPluginMode(!_plugins); });

	_input->submitted = [=] {
		const auto text = _input->toPlainText().trimmed();
		if (!text.isEmpty() && !engine().busy()) {
			_input->clear();
			send(text);
		}
	};
	QObject::connect(_input, &QPlainTextEdit::textChanged, [=] {
		updateGeometries();
	});
	_send->setToolTip(u"Send (Enter)"_q);
	_send->setClickedCallback([=] { _input->submitted(); });
	_stop->setToolTip(u"Stop"_q);
	_stop->setClickedCallback([=] {
		engine().stop();
		updateBusy();
	});

	render();
	updateBusy();
}

AiPanel::~AiPanel() = default;

Ai::Engine &AiPanel::engine() const {
	return _plugins ? *_pluginEngine : *_engine;
}

void AiPanel::setPluginMode(bool plugins) {
	if (_plugins == plugins || engine().busy()) {
		return;
	}
	_plugins = plugins;
	for (const auto chip : _chips) {
		chip->setVisible(!plugins);
	}
	for (const auto chip : _pluginChips) {
		chip->setVisible(plugins);
	}
	_input->setPlaceholderText(plugins
		? u"Describe a plugin to make or to change…"_q
		: u"Ask about your notes…"_q);
	setColors(_colors);
	updateGeometries();
	render();
	updateBusy();
}

QString AiPanel::runPluginTool(
		const QString &name,
		const QJsonObject &arguments) {
	using namespace Plugins::Workshop;
	const auto arg = [&](const QString &key) {
		return arguments.value(key).toString();
	};
	if (name == u"list_plugins"_q) {
		return List();
	} else if (name == u"read_plugin"_q) {
		return Source(arg(u"id"_q));
	} else if (name == u"plugin_log"_q) {
		return Log(arg(u"id"_q));
	} else if (name == u"check_plugin"_q) {
		return Check(arg(u"code"_q));
	} else if (name == u"save_plugin"_q) {
		const auto saved = SaveDraft(arg(u"code"_q));
		return saved.error.isEmpty()
			? u"Saved draft %1 (%2). The user can install it now."_q.arg(
				saved.id,
				saved.name)
			: saved.error;
	}
	return u"Error: unknown tool."_q;
}

void AiPanel::installDraft(const QString &id) {
	if (!Plugins::Workshop::HasDraft(id)) {
		_context.toast(u"The draft is gone."_q);
		return;
	}
	const auto weak = base::make_weak(this);
	_context.showBox(Ui::MakeConfirmBox({
		.text = u"Install and turn on the plugin \"%1\"? A plugin can do "
			"anything with your account: read its code first if you are not "
			"sure."_q.arg(id),
		.confirmed = [=](Fn<void()> close) {
			close();
			const auto strong = weak.get();
			if (!strong) {
				return;
			}
			const auto result = Plugins::Workshop::InstallDraft(id);
			if (result.ok) {
				strong->_context.toast(u"The plugin is on."_q);
			} else if (!strong->engine().busy()) {
				strong->send(u"Installing the plugin %1 failed: %2\nFix it."_q
					.arg(id, result.error));
			}
		},
		.confirmText = u"Install"_q,
	}));
}

void AiPanel::showDraftCode(const QString &id) {
	const auto code = Plugins::Workshop::Source(id);
	_context.showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(id + u".plugin"_q));
		box->setWidth(st::boxWideWidth);
		const auto label = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(code),
			st::boxLabel));
		label->setSelectable(true);
		box->addButton(rpl::single(u"Copy"_q), [=] {
			QGuiApplication::clipboard()->setText(code);
			box->showToast(u"Copied."_q);
		});
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
}

rpl::producer<> AiPanel::closeRequests() const {
	return _closeRequests.events();
}

void AiPanel::focusInput() {
	_input->setFocus();
}

void AiPanel::setColors(const AiColors &colors) {
	_colors = colors;
	for (const auto button : { _settings, _clear, _close, _send, _stop }) {
		button->setColors(colors.sub, colors.fg, colors.rowOver);
	}
	for (const auto chip : _chips) {
		chip->setColors(colors.codeBg, colors.rowOver, colors.fg);
	}
	for (const auto chip : _pluginChips) {
		chip->setColors(colors.codeBg, colors.rowOver, colors.fg);
	}
	if (_plugins) {
		_mode->setColors(colors.accent, colors.accent, colors.bg);
	} else {
		_mode->setColors(colors.codeBg, colors.rowOver, colors.fg);
	}
	auto palette = _chat->palette();
	palette.setColor(QPalette::Base, colors.bg);
	palette.setColor(QPalette::Window, colors.bg);
	palette.setColor(QPalette::Text, colors.fg);
	palette.setColor(QPalette::Link, colors.link);
	palette.setColor(QPalette::Highlight, colors.selection);
	palette.setColor(QPalette::HighlightedText, colors.fg);
	_chat->setPalette(palette);
	_chat->viewport()->setPalette(palette);
	auto input = palette;
	input.setColor(QPalette::Base, colors.codeBg);
	input.setColor(QPalette::PlaceholderText, colors.sub);
	_input->setPalette(input);
	render();
	update();
}

QString AiPanel::contextLine() const {
	const auto path = _context.currentPath();
	if (path.isEmpty()) {
		return u"No note is open right now."_q;
	}
	const auto selection = _context.selection();
	return u"The open note is \"%1\" (%2 characters). %3"_q.arg(
		path,
		QString::number(_context.currentText().size()),
		selection.isEmpty()
			? u"Nothing is selected."_q
			: u"%1 characters are selected."_q.arg(selection.size()));
}

void AiPanel::send(const QString &text) {
	engine().send(text);
	render();
	updateBusy();
}

void AiPanel::sendAction(const QString &prompt) {
	if (engine().busy()) {
		return;
	} else if (_plugins) {
		send(prompt);
		return;
	}
	if (_context.currentPath().isEmpty()) {
		_context.toast(u"Open a note first."_q);
		return;
	}
	const auto target = _context.selection().isEmpty()
		? u"the current note"_q
		: u"the selected text"_q;
	send(prompt.arg(target));
}

void AiPanel::updateBusy() {
	const auto busy = engine().busy();
	_send->setVisible(!busy);
	_stop->setVisible(busy);
	update();
}

void AiPanel::renderDelayed() {
	if (!_renderQueued) {
		_renderQueued = true;
		base::call_delayed(kRenderDelay, this, [=] {
			if (_renderQueued) {
				render();
			}
		});
	}
}

void AiPanel::render() {
	_renderQueued = false;
	const auto &messages = engine().messages();
	auto markdown = QString();
	const auto busy = engine().busy();
	if (messages.empty() && _plugins) {
		markdown = Ai::Ready()
			? u"**Plugin workshop**\n\nDescribe a plugin in your own words: "
				"the assistant writes it, checks it and saves a draft. Read it "
				"with Code, turn it on with Install; if it breaks, press "
				"\"Fix the last one\". Plugins can do anything with your "
				"account, install only what you understand."_q
			: u"**Plugin workshop**\n\nOpen the [AI settings](xo:settings) "
				"and paste an API key first."_q;
		if (Ai::Ready()) {
			markdown += u"\n\n**Ideas to start from**"_q;
			const auto ideas = PluginIdeas();
			for (auto i = 0; i != int(ideas.size()); ++i) {
				markdown += u"\n\n- [%1](xo:idea:%2) — %3"_q.arg(
					ideas[i].label,
					QString::number(i),
					ideas[i].about);
			}
		}
	} else if (messages.empty()) {
		const auto &provider = Ai::FindProvider(Ai::CurrentConfig().provider);
		markdown = Ai::Ready()
			? u"**Notes assistant** · %1\n\nAsk anything about your notes, "
				"or pick an action below: it works on the selected text or "
				"on the whole open note. Edits can be undone with Ctrl+Z."_q
				.arg(provider.title)
			: u"**Notes assistant**\n\nTo start, open the "
				"[AI settings](xo:settings), choose a provider and paste "
				"its API key. Groq, Gemini, OpenRouter, Mistral, Cerebras, "
				"GitHub Models and Hugging Face have free tiers; Ollama "
				"runs on your computer."_q;
	}
	for (auto i = 0; i != int(messages.size()); ++i) {
		const auto &message = messages[i];
		switch (message.role) {
		case Ai::Message::Role::User:
			markdown += u"\n\n**You**\n\n"_q + message.text;
			break;
		case Ai::Message::Role::Assistant: {
			const auto last = (i + 1 == int(messages.size()));
			if (!message.text.trimmed().isEmpty()) {
				markdown += u"\n\n**AI**\n\n"_q + message.text;
				if (!last || !busy) {
					markdown += u"\n\n[Insert](xo:insert:%1) · "
						"[Replace selection](xo:replace:%1) · "
						"[Copy](xo:copy:%1)"_q.arg(i);
				}
			}
			for (const auto &call : message.calls) {
				markdown += u"\n\n*› "_q + Describe(call) + u"*"_q;
			}
		} break;
		case Ai::Message::Role::Tool:
			if (_plugins
				&& message.toolName == u"save_plugin"_q
				&& message.text.startsWith(u"Saved draft "_q)) {
				const auto id = message.text.mid(12).section(' ', 0, 0);
				markdown += u"\n\n🧩 **%1** · [Install](xo:pinstall:%1) · "
					"[Code](xo:pcode:%1)"_q.arg(id);
			}
			break;
		case Ai::Message::Role::Notice:
			markdown += u"\n\n*⚠ "_q + message.text + u"*"_q;
			break;
		}
	}
	if (busy) {
		markdown += u"\n\n*…*"_q;
	}
	const auto bar = _chat->verticalScrollBar();
	const auto atBottom = (bar->value() >= bar->maximum() - 4);
	const auto position = bar->value();
	_chat->setMarkdown(markdown);
	bar->setValue(atBottom ? bar->maximum() : position);
}

void AiPanel::linkClicked(const QUrl &url) {
	if (url.scheme() != u"xo"_q) {
		QDesktopServices::openUrl(url);
		return;
	}
	const auto parts = url.path().split(':');
	const auto command = parts.value(0);
	if (command == u"settings"_q) {
		_context.showBox(Box(AiSettingsBox));
		return;
	} else if (command == u"pinstall"_q) {
		installDraft(parts.value(1));
		return;
	} else if (command == u"pcode"_q) {
		showDraftCode(parts.value(1));
		return;
	} else if (command == u"idea"_q) {
		const auto ideas = PluginIdeas();
		const auto index = parts.value(1).toInt();
		if (index >= 0 && index < int(ideas.size()) && !engine().busy()) {
			send(ideas[index].prompt
				+ u" Write it, check it and save the draft."_q);
		}
		return;
	}
	const auto index = parts.value(1).toInt();
	const auto &messages = engine().messages();
	if (index < 0 || index >= int(messages.size())) {
		return;
	}
	const auto text = messages[index].text.trimmed();
	if (command == u"copy"_q) {
		QGuiApplication::clipboard()->setText(text);
		_context.toast(u"Copied."_q);
	} else if (_context.currentPath().isEmpty()) {
		_context.toast(u"Open a note first."_q);
	} else if (command == u"insert"_q) {
		_context.insertAtCursor(text);
	} else if (command == u"replace"_q) {
		_context.replaceSelection(text);
	}
}

QString AiPanel::runTool(const QString &name, const QJsonObject &arguments) {
	const auto arg = [&](const QString &key) {
		return arguments.value(key).toString();
	};
	const auto root = QDir(Folder());
	const auto current = _context.currentPath();
	const auto noOpenNote = u"Error: no note is open. Use create_note or "
		"append_to_note instead."_q;
	if (name == u"list_notes"_q) {
		const auto folder = arg(u"folder"_q);
		if (!folder.isEmpty() && !SafeRel(folder)) {
			return u"Error: bad folder."_q;
		}
		const auto notes = AllNotes(folder);
		auto lines = QStringList();
		for (const auto &rel : notes.mid(0, kListLimit)) {
			lines.push_back(u"%1 (%2 bytes)%3"_q.arg(
				rel,
				QString::number(QFileInfo(root.filePath(rel)).size()),
				(rel == current) ? u" [open]"_q : QString()));
		}
		if (notes.size() > kListLimit) {
			lines.push_back(u"… and %1 more"_q.arg(notes.size() - kListLimit));
		}
		return lines.isEmpty() ? u"No notes yet."_q : lines.join('\n');
	} else if (name == u"search_notes"_q) {
		const auto query = arg(u"query"_q).trimmed();
		if (query.isEmpty()) {
			return u"Error: empty query."_q;
		}
		auto lines = QStringList();
		for (const auto &rel : AllNotes()) {
			const auto text = (rel == current)
				? _context.currentText()
				: ReadFile(root.filePath(rel));
			if (rel.contains(query, Qt::CaseInsensitive)) {
				lines.push_back(rel + u": (name matches)"_q);
			}
			auto number = 0;
			for (const auto &line : text.split('\n')) {
				++number;
				if (line.contains(query, Qt::CaseInsensitive)) {
					lines.push_back(u"%1:%2: %3"_q.arg(
						rel,
						QString::number(number),
						line.trimmed().left(300)));
					if (lines.size() >= kSearchLimit) {
						break;
					}
				}
			}
			if (lines.size() >= kSearchLimit) {
				lines.push_back(u"… more matches skipped"_q);
				break;
			}
		}
		return lines.isEmpty() ? u"Nothing found."_q : lines.join('\n');
	} else if (name == u"read_note"_q) {
		const auto rel = NoteRel(arg(u"path"_q));
		if (!SafeRel(rel)) {
			return u"Error: bad path."_q;
		}
		if (rel == current) {
			return _context.currentText().left(kReadLimit);
		} else if (!QFile::exists(root.filePath(rel))) {
			return u"Error: no such note. Use list_notes to see the paths."_q;
		}
		const auto text = ReadFile(root.filePath(rel));
		return text.size() > kReadLimit
			? (text.left(kReadLimit) + u"\n… (cut)"_q)
			: text;
	} else if (name == u"get_current_note"_q) {
		if (current.isEmpty()) {
			return u"No note is open."_q;
		}
		const auto selection = _context.selection();
		return u"Path: %1\nSelected text: %2\n\nFull text:\n%3"_q.arg(
			current,
			selection.isEmpty() ? u"(nothing)"_q : (u"\n"_q + selection),
			_context.currentText().left(kReadLimit));
	} else if (name == u"replace_selection"_q) {
		if (current.isEmpty()) {
			return noOpenNote;
		}
		_context.replaceSelection(arg(u"text"_q));
		return u"Done."_q;
	} else if (name == u"insert_text"_q) {
		if (current.isEmpty()) {
			return noOpenNote;
		}
		const auto where = arg(u"where"_q);
		if (where == u"start"_q) {
			_context.insertAtStart(arg(u"text"_q));
		} else if (where == u"end"_q) {
			_context.appendToCurrent(arg(u"text"_q));
		} else {
			_context.insertAtCursor(arg(u"text"_q));
		}
		return u"Done."_q;
	} else if (name == u"replace_note"_q) {
		if (current.isEmpty()) {
			return noOpenNote;
		}
		_context.replaceNote(arg(u"content"_q));
		return u"Done."_q;
	} else if (name == u"create_note"_q) {
		auto rel = NoteRel(arg(u"path"_q));
		if (!SafeRel(rel)) {
			return u"Error: bad path."_q;
		}
		const auto base = rel.chopped(3);
		for (auto i = 2; QFile::exists(root.filePath(rel)); ++i) {
			rel = base + u" %1.md"_q.arg(i);
		}
		if (!WriteFile(root.filePath(rel), arg(u"content"_q))) {
			return u"Error: could not write the file."_q;
		}
		_context.filesChanged();
		_context.open(rel);
		return u"Created %1 and opened it."_q.arg(rel);
	} else if (name == u"append_to_note"_q) {
		const auto rel = NoteRel(arg(u"path"_q));
		if (!SafeRel(rel)) {
			return u"Error: bad path."_q;
		}
		if (rel == current) {
			_context.appendToCurrent(arg(u"text"_q));
			return u"Done."_q;
		}
		const auto path = root.filePath(rel);
		auto text = ReadFile(path);
		if (!text.isEmpty() && !text.endsWith('\n')) {
			text += '\n';
		}
		text += arg(u"text"_q);
		if (!WriteFile(path, text)) {
			return u"Error: could not write the file."_q;
		}
		_context.filesChanged();
		return u"Done."_q;
	}
	return u"Error: unknown tool."_q;
}

void AiPanel::resizeEvent(QResizeEvent *e) {
	updateGeometries();
}

void AiPanel::updateGeometries() {
	const auto header = st::notesHeaderHeight;
	const auto padding = st::notesAiPadding;
	const auto buttonTop = (header - st::notesHeaderButtonSize) / 2;
	const auto skip = st::notesHeaderSkip;
	_close->moveToRight(skip, buttonTop);
	_clear->moveToRight(skip + _close->width(), buttonTop);
	_settings->moveToRight(skip + 2 * _close->width(), buttonTop);
	_mode->moveToLeft(
		_settings->x() - st::notesAiChipSkip - _mode->width(),
		(header - _mode->height()) / 2);

	const auto inner = width() - padding.left() - padding.right();
	const auto inputHeight = _input->wantedHeight();
	const auto inputTop = height() - padding.bottom() - inputHeight;
	const auto buttonSize = st::notesHeaderButtonSize;
	_input->setGeometry(
		padding.left(),
		inputTop,
		std::max(inner - buttonSize - st::notesAiChipSkip, 0),
		inputHeight);
	_send->moveToLeft(
		width() - padding.right() - buttonSize,
		inputTop + (inputHeight - buttonSize) / 2);
	_stop->moveToLeft(_send->x(), _send->y());

	// Chips wrap into rows above the input.
	auto rows = std::vector<std::vector<not_null<Chip*>>>(1);
	auto rowWidth = 0;
	for (const auto chip : (_plugins ? _pluginChips : _chips)) {
		const auto w = chip->width() + st::notesAiChipSkip;
		if (rowWidth && rowWidth + chip->width() > inner) {
			rows.emplace_back();
			rowWidth = 0;
		}
		rows.back().push_back(chip);
		rowWidth += w;
	}
	const auto rowHeight = st::notesAiChipHeight + st::notesAiChipSkip;
	_chipsHeight = int(rows.size()) * rowHeight;
	auto y = inputTop - st::notesAiChipSkip - _chipsHeight;
	for (const auto &row : rows) {
		auto x = padding.left();
		for (const auto chip : row) {
			chip->moveToLeft(x, y);
			x += chip->width() + st::notesAiChipSkip;
		}
		y += rowHeight;
	}
	const auto chatTop = header;
	const auto chatBottom = inputTop - st::notesAiChipSkip - _chipsHeight;
	_chat->setGeometry(
		padding.left(),
		chatTop,
		inner,
		std::max(chatBottom - chatTop - st::notesAiChipSkip, 0));
}

void AiPanel::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.fillRect(rect(), _colors.bg);
	p.fillRect(0, 0, st::lineWidth, height(), _colors.line);
	p.fillRect(
		0,
		st::notesHeaderHeight - st::lineWidth,
		width(),
		st::lineWidth,
		_colors.line);
	const auto padding = st::notesAiPadding;
	auto font = st::semiboldFont->f;
	p.setFont(font);
	p.setPen(_colors.fg);
	const auto title = u"AI"_q;
	const auto baseline = (st::notesHeaderHeight + QFontMetrics(font).ascent()
		- QFontMetrics(font).descent()) / 2;
	p.drawText(padding.left(), baseline, title);
	const auto provider = Ai::CurrentConfig().provider;
	const auto model = Ai::ModelFor(provider);
	if (!model.isEmpty()) {
		const auto left = padding.left()
			+ QFontMetrics(font).horizontalAdvance(title)
			+ st::notesAiChipSkip;
		const auto right = _mode->x() - st::notesAiChipSkip;
		p.setFont(st::normalFont->f);
		p.setPen(_colors.sub);
		const auto text = QFontMetrics(st::normalFont->f).elidedText(
			model,
			Qt::ElideMiddle,
			std::max(right - left, 0));
		p.drawText(left, baseline, text);
	}
}

rpl::event_stream<bool> &AssistantStream() {
	static auto result = rpl::event_stream<bool>();
	return result;
}

void RequestAssistant(bool plugins) {
	SetShown(true);
	AssistantStream().fire_copy(plugins);
}

rpl::producer<bool> AssistantRequests() {
	return AssistantStream().events();
}

void AiSettingsBox(not_null<Ui::GenericBox*> box) {
	auto &config = Ai::CurrentConfig();
	box->setTitle(rpl::single(u"AI assistant"_q));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();

	const auto &providers = Ai::Providers();
	const auto index = [&](const QString &id) {
		const auto i = ranges::find(providers, id, &Ai::Provider::id);
		return (i != end(providers)) ? int(i - begin(providers)) : 0;
	};
	struct State {
		int current = 0;
		Ui::InputField *model = nullptr;
		Ui::PasswordInput *key = nullptr;
		Ui::InputField *url = nullptr;
		Ui::InputField *proxy = nullptr;
		Ui::FlatLabel *about = nullptr;
	};
	const auto state = box->lifetime().make_state<State>();
	state->current = index(config.provider);

	Ui::AddSubsectionTitle(content, rpl::single(u"Provider"_q));
	const auto cards = content->add(
		object_ptr<Xogram::Cards::CardList>(content));
	cards->setCompact(true);
	const auto chosen = std::make_shared<Fn<void(int)>>();
	const auto showProviders = [=] {
		using namespace Xogram::Cards;
		auto list = std::vector<Card>();
		for (auto i = 0; i != int(providers.size()); ++i) {
			const auto &provider = providers[i];
			auto badges = std::vector<Badge>();
			if (i == state->current) {
				badges.push_back({ u"chosen"_q, BadgeKind::Accent });
			}
			const auto host = QUrl(provider.baseUrl).host();
			const auto kind = !provider.needsKey
				? u"runs locally, no key"_q
				: provider.free
				? u"free tier"_q
				: u"paid API key"_q;
			list.push_back({
				.id = QString::number(i),
				.title = provider.title,
				.subtitle = (host.isEmpty() ? u"your own server"_q : host)
					+ u" · "_q + kind,
				.badges = std::move(badges),
				.selected = (i == state->current),
			});
		}
		cards->setCards(std::move(list));
	};
	showProviders();
	cards->clicks() | rpl::on_next([=](QString id) {
		const auto value = id.toInt();
		if (value != state->current && *chosen) {
			(*chosen)(value);
			showProviders();
		}
	}, cards->lifetime());

	Ui::AddSkip(content);
	Ui::AddSubsectionTitle(content, rpl::single(u"Connection"_q));
	{
		// A masked field is not an RpWidget, it lives in a container.
		auto container = object_ptr<Ui::RpWidget>(content);
		container->resize(container->width(), st::defaultInputField.heightMin);
		const auto field = Ui::CreateChild<Ui::PasswordInput>(
			container.data(),
			st::defaultInputField,
			rpl::single(u"API key"_q),
			Ai::KeyFor(providers[state->current].id));
		container->widthValue() | rpl::on_next([=](int width) {
			field->resizeToWidth(width);
			field->moveToLeft(0, 0);
		}, container->lifetime());
		state->key = field;
		content->add(std::move(container), st::boxRowPadding);
	}
	state->model = content->add(
		object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(u"Model"_q),
			Ai::ModelFor(providers[state->current].id)),
		st::boxRowPadding);
	state->url = content->add(
		object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(u"Server address (Custom), like http://localhost:1234/v1"_q),
			config.customUrl),
		st::boxRowPadding);
	state->proxy = content->add(
		object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(u"Proxy, like socks5://127.0.0.1:1080 (optional)"_q),
			config.proxy),
		st::boxRowPadding);
	Ui::AddSkip(content);

	const auto keyLink = ::Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Get an API key"_q),
		st::settingsButton,
		{ &st::menuIconIpAddress });
	keyLink->addClickHandler([=] {
		const auto url = providers[state->current].keyUrl;
		if (!url.isEmpty()) {
			QDesktopServices::openUrl(QUrl(url));
		}
	});
	const auto choose = ::Settings::AddButtonWithIcon(
		content,
		rpl::single(u"Choose a model from the list"_q),
		st::settingsButton,
		{ &st::menuIconSettings });

	const auto store = [=] {
		auto &config = Ai::CurrentConfig();
		const auto id = providers[state->current].id;
		config.provider = id;
		config.keys[id] = state->key->getLastText().trimmed();
		config.models[id] = state->model->getLastText().trimmed();
		config.customUrl = state->url->getLastText().trimmed();
		config.proxy = state->proxy->getLastText().trimmed();
		Ai::SaveConfig();
	};
	*chosen = [=](int value) {
		store();
		state->current = value;
		const auto id = providers[value].id;
		Ai::CurrentConfig().provider = id;
		state->key->setText(Ai::KeyFor(id));
		state->model->setText(Ai::ModelFor(id));
	};
	choose->addClickHandler([=] {
		store();
		const auto id = providers[state->current].id;
		Ai::LoadModels(id, crl::guard(box, [=](
				QStringList models,
				QString error) {
			if (!error.isEmpty() || models.isEmpty()) {
				box->showToast(error.isEmpty()
					? u"The provider returned no models."_q
					: error);
				return;
			}
			box->uiShow()->showBox(Box([=](not_null<Ui::GenericBox*> list) {
				list->setTitle(rpl::single(u"Models"_q));
				list->setWidth(st::boxWideWidth);
				const auto inner = list->verticalLayout();
				for (const auto &model : models) {
					::Settings::AddButtonWithIcon(
						inner,
						rpl::single(model),
						st::settingsButtonNoIcon
					)->addClickHandler(crl::guard(box, [=] {
						state->model->setText(model);
						store();
						list->closeBox();
					}));
				}
				list->addButton(rpl::single(u"Close"_q), [=] {
					list->closeBox();
				});
			}));
		}));
	});

	Ui::AddSkip(content);
	Ui::AddDividerText(
		content,
		rpl::single(u"The assistant reads and edits your notes through the "
			"provider you choose: notes it looks at are sent to that "
			"service. Keys are stored only on this computer, in the xogram "
			"data folder."_q));

	box->addButton(rpl::single(u"Save"_q), [=] {
		store();
		NotifyAppearanceChanged(); // repaints the assistant header
		box->closeBox();
	});
	box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
}

} // namespace Xogram::Notes
