// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Window {
class SessionController;
} // namespace Window

namespace Xogram::Notes {

// A white sheet: drawings keep their own paper, so the strokes look the
// same in every notes theme.
[[nodiscard]] QImage BlankCanvas();

// The Telegram photo editor straight in paint mode: brushes, marker,
// eraser, shapes, text and stickers. `done` gets the flattened picture.
void OpenDrawing(
	not_null<QWidget*> parent,
	not_null<Window::SessionController*> controller,
	QImage image,
	Fn<void(QImage)> done);

} // namespace Xogram::Notes
