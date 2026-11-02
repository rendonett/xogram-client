// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "editor/photo_editor_inner_common.h"

class QKeyEvent;

namespace Ui {
class Show;
} // namespace Ui

namespace Xogram::EditorExt {

// Everything the keyboard can do in the paint mode. The bindings are the
// user's, stored in xogram/editor_keys.json.
enum class EditorAction {
	Pen,
	Arrow,
	Marker,
	Blur,
	Eraser,
	Fill,
	Select,
	Lasso,
	Gradient,
	Text,
	BrushSmaller,
	BrushBigger,
	Hand, // hold and drag
	Rotate, // hold and drag
	Zoom, // hold and drag
	ZoomIn,
	ZoomOut,
	ZoomFit,
	ZoomActual,
	RotateLeft,
	RotateRight,
	RotateReset,
	Mirror,
	Stabilizer,
	Symmetry,
	Grid,
	Studio,
	NewLayer,
	Count,
};

struct EditorActionInfo {
	EditorAction action = EditorAction::Pen;
	QString id;
	QString group;
	QString name;
	QKeySequence fallback;
	bool hold = false;
};
[[nodiscard]] const std::vector<EditorActionInfo> &EditorActions();
[[nodiscard]] const EditorActionInfo &EditorActionData(EditorAction action);

[[nodiscard]] QKeySequence EditorBinding(EditorAction action);
// Returns the action that lost this key, if any.
std::optional<EditorAction> SetEditorBinding(
	EditorAction action,
	QKeySequence keys);
void ResetEditorBindings();
[[nodiscard]] QString EditorBindingText(EditorAction action);
[[nodiscard]] rpl::producer<> EditorBindingsChanged();

// The key of the event as a single chord, the same in any keyboard layout
// (Cyrillic letters are read as the Latin ones on the same keys).
[[nodiscard]] QKeyCombination EditorChord(not_null<QKeyEvent*> e);
[[nodiscard]] std::optional<EditorAction> EditorActionFor(
	not_null<QKeyEvent*> e);
// For held actions: does releasing this key end it.
[[nodiscard]] bool EditorReleases(
	EditorAction action,
	not_null<QKeyEvent*> e);

// What the color picker does for the keyboard.
struct PickerCommands {
	Fn<void(Editor::Brush::Tool)> tool;
	Fn<void(int steps)> size;
	Fn<void()> studio;
};
void SetPickerCommands(PickerCommands commands);
[[nodiscard]] const PickerCommands &CurrentPickerCommands();

// The canvas of the open editor runs the action (for buttons).
void SetEditorActionHandler(Fn<void(EditorAction)> handler);
void RunEditorAction(EditorAction action);

// A short note over the canvas: zoom, angle, brush size.
void SetEditorHintHandler(Fn<void(QString)> handler);
void ShowEditorHint(const QString &text);

// The list of actions with their keys; click one to set a new key.
void ShowShortcutsBox(std::shared_ptr<Ui::Show> show);

} // namespace Xogram::EditorExt
