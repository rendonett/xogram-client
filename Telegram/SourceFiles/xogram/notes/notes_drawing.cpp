// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_drawing.h"

#include "editor/editor_layer_widget.h"
#include "editor/photo_editor.h"
#include "editor/photo_editor_common.h"
#include "editor/scene/scene.h"
#include "ui/image/image.h"
#include "xogram/editor/project.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>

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
		Fn<void(DrawingResult)> done,
		const QString &projectPath) {
	if (image.isNull()) {
		return;
	}
	auto project = projectPath.isEmpty()
		? std::nullopt
		: EditorExt::LoadDrawingProject(projectPath, image);
	if (project) {
		image = std::move(project->base);
	}
	const auto size = image.size();
	const auto photo = std::make_shared<Image>(std::move(image));
	auto editor = base::make_unique_q<Editor::PhotoEditor>(
		parent,
		&controller->window(),
		photo,
		Editor::PhotoModifications{
			.crop = QRect(QPoint(), size),
			.paint = project ? project->scene : nullptr,
		},
		Editor::EditorData{ .paintOnly = true });
	const auto raw = editor.get();
	auto layer = std::make_unique<Editor::LayerWidget>(
		parent,
		std::move(editor));
	Editor::InitEditorLayer(layer.get(), raw, [=](
			Editor::PhotoModifications mods) {
		done({
			.picture = Editor::ImageModified(photo->original(), mods),
			.base = photo->original(),
			.scene = mods.paint,
		});
	});
	controller->window().showLayer(
		std::move(layer),
		Ui::LayerOption::KeepOther);
}

void SaveDrawing(
		const QString &projectPath,
		const QString &picturePath,
		const DrawingResult &result) {
	if (projectPath.isEmpty()) {
		return;
	}
	// The fingerprint of what is on disk: PNG may round the colors of
	// half transparent pixels.
	const auto saved = QImage(picturePath);
	if (!result.scene || saved.isNull()) {
		QFile::remove(projectPath);
		return;
	}
	if (!EditorExt::SaveDrawingProject(
			projectPath,
			result.base,
			result.scene.get(),
			saved)) {
		LOG(("Notes Error: could not save the drawing project %1."
			).arg(projectPath));
	}
}

QString DrawingProjectPath(
		const QString &folder,
		const QString &picturePath) {
	const auto rel = QDir(folder).relativeFilePath(
		QFileInfo(picturePath).absoluteFilePath());
	if (rel.startsWith(u".."_q)) {
		return QString();
	}
	return QDir(folder).filePath(u".xogram/drawings/"_q + rel + u".xodraw"_q);
}

} // namespace Xogram::Notes
