// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_drawing.h"

#include "editor/editor_layer_widget.h"
#include "editor/photo_editor.h"
#include "editor/photo_editor_common.h"
#include "ui/image/image.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

namespace Xogram::Notes {
namespace {

constexpr auto kCanvasWidth = 1600;
constexpr auto kCanvasHeight = 1000;

} // namespace

QImage BlankCanvas() {
	auto result = QImage(
		kCanvasWidth,
		kCanvasHeight,
		QImage::Format_ARGB32_Premultiplied);
	result.fill(Qt::white);
	return result;
}

void OpenDrawing(
		not_null<QWidget*> parent,
		not_null<Window::SessionController*> controller,
		QImage image,
		Fn<void(QImage)> done) {
	if (image.isNull()) {
		return;
	}
	const auto size = image.size();
	const auto photo = std::make_shared<Image>(std::move(image));
	auto editor = base::make_unique_q<Editor::PhotoEditor>(
		parent,
		&controller->window(),
		photo,
		Editor::PhotoModifications{ .crop = QRect(QPoint(), size) },
		Editor::EditorData{ .paintOnly = true });
	const auto raw = editor.get();
	auto layer = std::make_unique<Editor::LayerWidget>(
		parent,
		std::move(editor));
	Editor::InitEditorLayer(layer.get(), raw, [=](
			Editor::PhotoModifications mods) {
		done(Editor::ImageModified(photo->original(), mods));
	});
	controller->window().showLayer(
		std::move(layer),
		Ui::LayerOption::KeepOther);
}

} // namespace Xogram::Notes
