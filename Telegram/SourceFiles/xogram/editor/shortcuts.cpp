// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/editor/shortcuts.h"

#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/painter.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"

#include <QtCore/QDir>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtGui/QKeyEvent>

namespace Xogram::EditorExt {
namespace {

using Action = EditorAction;

struct State {
	std::map<Action, QKeySequence> bindings;
	bool loaded = false;
	rpl::event_stream<> changes;
	PickerCommands picker;
	Fn<void(QString)> hint;
	Fn<void(EditorAction)> run;
};

State &S() {
	static auto result = State();
	return result;
}

[[nodiscard]] QString KeysPath() {
	return cWorkingDir() + u"xogram/editor_keys.json"_q;
}

[[nodiscard]] QKeySequence Keys(const char *text) {
	return QKeySequence(QString::fromLatin1(text), QKeySequence::PortableText);
}

void Load() {
	auto &s = S();
	if (s.loaded) {
		return;
	}
	s.loaded = true;
	for (const auto &info : EditorActions()) {
		s.bindings[info.action] = info.fallback;
	}
	auto file = QFile(KeysPath());
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto object = QJsonDocument::fromJson(file.readAll()).object();
	for (const auto &info : EditorActions()) {
		const auto value = object.value(info.id);
		if (value.isString()) {
			s.bindings[info.action] = QKeySequence(
				value.toString(),
				QKeySequence::PortableText);
		}
	}
}

void Save() {
	auto object = QJsonObject();
	for (const auto &info : EditorActions()) {
		const auto keys = EditorBinding(info.action);
		if (keys != info.fallback) {
			object.insert(info.id, keys.toString(QKeySequence::PortableText));
		}
	}
	QDir().mkpath(cWorkingDir() + u"xogram"_q);
	auto file = QSaveFile(KeysPath());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(object).toJson());
		file.commit();
	}
}

// ЙЦУКЕН letters to the QWERTY keys they share.
[[nodiscard]] int LatinKey(int key) {
	static const auto map = base::flat_map<int, int>{
		{ 0x0419, Qt::Key_Q }, { 0x0426, Qt::Key_W }, { 0x0423, Qt::Key_E },
		{ 0x041A, Qt::Key_R }, { 0x0415, Qt::Key_T }, { 0x041D, Qt::Key_Y },
		{ 0x0413, Qt::Key_U }, { 0x0428, Qt::Key_I }, { 0x0429, Qt::Key_O },
		{ 0x0417, Qt::Key_P }, { 0x0425, Qt::Key_BracketLeft },
		{ 0x042A, Qt::Key_BracketRight }, { 0x0424, Qt::Key_A },
		{ 0x042B, Qt::Key_S }, { 0x0412, Qt::Key_D }, { 0x0410, Qt::Key_F },
		{ 0x041F, Qt::Key_G }, { 0x0420, Qt::Key_H }, { 0x041E, Qt::Key_J },
		{ 0x041B, Qt::Key_K }, { 0x0414, Qt::Key_L },
		{ 0x0416, Qt::Key_Semicolon }, { 0x042D, Qt::Key_Apostrophe },
		{ 0x042F, Qt::Key_Z }, { 0x0427, Qt::Key_X }, { 0x0421, Qt::Key_C },
		{ 0x041C, Qt::Key_V }, { 0x0418, Qt::Key_B }, { 0x0422, Qt::Key_N },
		{ 0x042C, Qt::Key_M }, { 0x0411, Qt::Key_Comma },
		{ 0x042E, Qt::Key_Period }, { 0x0401, Qt::Key_QuoteLeft },
	};
	const auto i = map.find(key);
	return (i != map.end()) ? i->second : key;
}

class KeyCapture final : public Ui::RpWidget {
public:
	KeyCapture(QWidget *parent, Fn<void(std::optional<QKeySequence>)> done)
	: RpWidget(parent)
	, _done(std::move(done)) {
		setFocusPolicy(Qt::StrongFocus);
		resize(width(), st::boxTextFont->height * 3);
	}

protected:
	bool eventHook(QEvent *e) override {
		if (e->type() == QEvent::ShortcutOverride) {
			e->accept();
			return true;
		}
		return RpWidget::eventHook(e);
	}

	void keyPressEvent(QKeyEvent *e) override {
		const auto key = e->key();
		if (key == Qt::Key_Shift
			|| key == Qt::Key_Control
			|| key == Qt::Key_Alt
			|| key == Qt::Key_Meta
			|| key == Qt::Key_AltGr
			|| key == Qt::Key_unknown) {
			return;
		}
		if (key == Qt::Key_Escape && !e->modifiers()) {
			_done(std::nullopt);
			return;
		}
		if ((key == Qt::Key_Backspace || key == Qt::Key_Delete)
			&& !e->modifiers()) {
			_done(QKeySequence());
			return;
		}
		_done(QKeySequence(EditorChord(e)));
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		auto pen = QPen(st::windowActiveTextFg, st::lineWidth * 2);
		pen.setStyle(Qt::DashLine);
		p.setPen(pen);
		p.setBrush(Qt::NoBrush);
		const auto r = rect().marginsRemoved(QMargins(2, 2, 2, 2));
		p.drawRoundedRect(r, st::boxRadius, st::boxRadius);
		p.setPen(st::windowSubTextFg);
		p.setFont(st::boxTextFont);
		p.drawText(r, Qt::AlignCenter, u"Press the keys…"_q);
	}

private:
	const Fn<void(std::optional<QKeySequence>)> _done;

};

void CaptureBox(
		not_null<Ui::GenericBox*> box,
		Action action,
		Fn<void(QString)> notify) {
	const auto &info = EditorActionData(action);
	box->setTitle(rpl::single(info.name));
	box->setWidth(st::boxWidth);
	Ui::AddDividerText(
		box->verticalLayout(),
		rpl::single(info.hold
			? u"Hold this key and drag on the canvas. Esc keeps the old key, "
				"Backspace removes it."_q
			: u"Esc keeps the old key, Backspace removes it."_q));
	Ui::AddSkip(box->verticalLayout());
	const auto weak = base::make_weak(box.get());
	const auto capture = box->addRow(object_ptr<KeyCapture>(
		box,
		[=](std::optional<QKeySequence> keys) {
			if (keys) {
				if (const auto lost = SetEditorBinding(action, *keys)) {
					notify(u"%1 had this key; now it has none."_q.arg(
						EditorActionData(*lost).name));
				}
			}
			if (const auto strong = weak.get()) {
				strong->closeBox();
			}
		}));
	box->setFocusCallback([=] { capture->setFocus(); });
	box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
}

void ShortcutsBox(
		not_null<Ui::GenericBox*> box,
		std::shared_ptr<Ui::Show> show) {
	box->setTitle(rpl::single(u"Keyboard shortcuts"_q));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();
	Ui::AddDividerText(
		content,
		rpl::single(u"Work in the drawing mode of any photo editor. Click an "
			"action to give it another key. Letters work in any keyboard "
			"layout."_q));
	auto group = QString();
	for (const auto &info : EditorActions()) {
		if (info.group != group) {
			group = info.group;
			Ui::AddSubsectionTitle(content, rpl::single(group));
		}
		const auto action = info.action;
		auto label = rpl::single(rpl::empty) | rpl::then(
			EditorBindingsChanged()
		) | rpl::map([=] {
			const auto text = EditorBindingText(action);
			return text.isEmpty() ? u"—"_q : text;
		});
		Settings::AddButtonWithLabel(
			content,
			rpl::single(info.name),
			std::move(label),
			st::settingsButtonNoIcon
		)->addClickHandler([=] {
			show->showBox(Box(CaptureBox, action, [=](QString text) {
				show->showToast(text);
			}));
		});
	}
	box->addButton(rpl::single(u"Done"_q), [=] { box->closeBox(); });
	box->addLeftButton(rpl::single(u"Reset all"_q), [=] {
		ResetEditorBindings();
		show->showToast(u"The default keys are back."_q);
	});
}

} // namespace

const std::vector<EditorActionInfo> &EditorActions() {
	static const auto result = [] {
		const auto tools = u"Tools"_q;
		const auto brush = u"Brush"_q;
		const auto view = u"Canvas view"_q;
		const auto help = u"Drawing help"_q;
		const auto panels = u"Panels"_q;
		return std::vector<EditorActionInfo>{
			{ Action::Pen, u"pen"_q, tools, u"Pen / brush"_q, Keys("B") },
			{ Action::Arrow, u"arrow"_q, tools, u"Arrow"_q, Keys("A") },
			{ Action::Marker, u"marker"_q, tools, u"Marker"_q, Keys("K") },
			{ Action::Blur, u"blur"_q, tools, u"Blur"_q, Keys("U") },
			{ Action::Eraser, u"eraser"_q, tools, u"Eraser"_q, Keys("E") },
			{ Action::Fill, u"fill"_q, tools, u"Fill"_q, Keys("G") },
			{ Action::Select, u"select"_q, tools, u"Select and transform"_q, Keys("V") },
			{ Action::Lasso, u"lasso"_q, tools, u"Lasso selection"_q, Keys("L") },
			{ Action::Gradient, u"gradient"_q, tools, u"Gradient"_q, Keys("Shift+G") },
			{ Action::Text, u"text"_q, tools, u"New text"_q, Keys("T") },
			{ Action::BrushSmaller, u"brush_smaller"_q, brush, u"Smaller brush"_q, Keys("[") },
			{ Action::BrushBigger, u"brush_bigger"_q, brush, u"Bigger brush"_q, Keys("]") },
			{ Action::Hand, u"hand"_q, view, u"Hand: move the canvas (hold)"_q, Keys("Space"), true },
			{ Action::Rotate, u"rotate"_q, view, u"Rotate the canvas (hold)"_q, Keys("R"), true },
			{ Action::Zoom, u"zoom"_q, view, u"Zoom by dragging (hold)"_q, Keys("Z"), true },
			{ Action::ZoomIn, u"zoom_in"_q, view, u"Zoom in"_q, Keys("Ctrl+=") },
			{ Action::ZoomOut, u"zoom_out"_q, view, u"Zoom out"_q, Keys("Ctrl+-") },
			{ Action::ZoomFit, u"zoom_fit"_q, view, u"Fit to the window"_q, Keys("Ctrl+0") },
			{ Action::ZoomActual, u"zoom_actual"_q, view, u"Actual pixels (100%)"_q, Keys("Ctrl+1") },
			{ Action::RotateLeft, u"rotate_left"_q, view, u"Rotate left 15°"_q, Keys("4") },
			{ Action::RotateRight, u"rotate_right"_q, view, u"Rotate right 15°"_q, Keys("6") },
			{ Action::RotateReset, u"rotate_reset"_q, view, u"Reset the rotation"_q, Keys("5") },
			{ Action::Mirror, u"mirror"_q, view, u"Mirror the view"_q, Keys("M") },
			{ Action::Stabilizer, u"stabilizer"_q, help, u"Stabilizer on / off"_q, Keys("S") },
			{ Action::Symmetry, u"symmetry"_q, help, u"Symmetry on / off"_q, Keys("Shift+M") },
			{ Action::Grid, u"grid"_q, help, u"Grid on / off"_q, Keys("Ctrl+'") },
			{ Action::Studio, u"studio"_q, panels, u"Studio panel"_q, Keys("F") },
			{ Action::NewLayer, u"new_layer"_q, panels, u"New layer"_q, Keys("Ctrl+Shift+N") },
		};
	}();
	return result;
}

const EditorActionInfo &EditorActionData(EditorAction action) {
	const auto &all = EditorActions();
	for (const auto &info : all) {
		if (info.action == action) {
			return info;
		}
	}
	return all.front();
}

QKeySequence EditorBinding(EditorAction action) {
	Load();
	const auto i = S().bindings.find(action);
	return (i != S().bindings.end()) ? i->second : QKeySequence();
}

std::optional<EditorAction> SetEditorBinding(
		EditorAction action,
		QKeySequence keys) {
	Load();
	auto &s = S();
	auto lost = std::optional<EditorAction>();
	if (!keys.isEmpty()) {
		for (auto &[other, bound] : s.bindings) {
			if (other != action && bound == keys) {
				bound = QKeySequence();
				lost = other;
			}
		}
	}
	s.bindings[action] = keys;
	Save();
	s.changes.fire({});
	return lost;
}

void ResetEditorBindings() {
	auto &s = S();
	s.loaded = true;
	for (const auto &info : EditorActions()) {
		s.bindings[info.action] = info.fallback;
	}
	Save();
	s.changes.fire({});
}

QString EditorBindingText(EditorAction action) {
	return EditorBinding(action).toString(QKeySequence::NativeText);
}

rpl::producer<> EditorBindingsChanged() {
	return S().changes.events();
}

QKeyCombination EditorChord(not_null<QKeyEvent*> e) {
	auto key = LatinKey(e->key());
	auto modifiers = e->modifiers()
		& (Qt::ShiftModifier
			| Qt::ControlModifier
			| Qt::AltModifier
			| Qt::MetaModifier);
	if (key == Qt::Key_Plus) {
		// Ctrl and "+" is Ctrl, Shift and "=" on most keyboards.
		key = Qt::Key_Equal;
		modifiers &= ~Qt::ShiftModifier;
	} else if (key == Qt::Key_Underscore) {
		key = Qt::Key_Minus;
		modifiers &= ~Qt::ShiftModifier;
	} else if (key == Qt::Key_Backtab) {
		key = Qt::Key_Tab;
	}
	return QKeyCombination(modifiers, Qt::Key(key));
}

std::optional<EditorAction> EditorActionFor(not_null<QKeyEvent*> e) {
	Load();
	const auto chord = EditorChord(e);
	for (const auto &[action, keys] : S().bindings) {
		if (keys.count() == 1 && keys[0] == chord) {
			return action;
		}
	}
	return std::nullopt;
}

bool EditorReleases(EditorAction action, not_null<QKeyEvent*> e) {
	const auto keys = EditorBinding(action);
	return keys.count() == 1
		&& (keys[0].key() == EditorChord(e).key());
}

void SetPickerCommands(PickerCommands commands) {
	S().picker = std::move(commands);
}

const PickerCommands &CurrentPickerCommands() {
	return S().picker;
}

void SetEditorActionHandler(Fn<void(EditorAction)> handler) {
	S().run = std::move(handler);
}

void RunEditorAction(EditorAction action) {
	if (const auto &run = S().run) {
		run(action);
	}
}

void SetEditorHintHandler(Fn<void(QString)> handler) {
	S().hint = std::move(handler);
}

void ShowEditorHint(const QString &text) {
	if (const auto &hint = S().hint) {
		hint(text);
	}
}

void ShowShortcutsBox(std::shared_ptr<Ui::Show> show) {
	show->showBox(Box(ShortcutsBox, show));
}

} // namespace Xogram::EditorExt
