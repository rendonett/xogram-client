// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Window {
class SessionController;
} // namespace Window

namespace Editor {
class Scene;
} // namespace Editor

namespace Xogram::Notes {

// A white sheet: drawings keep their own paper, so the strokes look the
// same in every notes theme.
[[nodiscard]] QImage BlankCanvas();

struct DrawingResult {
	QImage picture; // flattened
	QImage base; // under the paint
	std::shared_ptr<Editor::Scene> scene; // null when nothing is drawn
};

// The Telegram photo editor straight in paint mode: brushes, marker,
// eraser, shapes, text and stickers. With a project path the layers of
// the last edit come back, as long as the picture is still the one that
// edit saved.
void OpenDrawing(
	not_null<QWidget*> parent,
	not_null<Window::SessionController*> controller,
	QImage image,
	Fn<void(DrawingResult)> done,
	const QString &projectPath = QString());

// After the picture is written: keeps the layers for the next edit.
void SaveDrawing(
	const QString &projectPath,
	const QString &picturePath,
	const DrawingResult &result);

// The project of a picture inside the notes folder.
[[nodiscard]] QString DrawingProjectPath(
	const QString &folder,
	const QString &picturePath);

} // namespace Xogram::Notes
