// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Editor {
class Scene;
} // namespace Editor

namespace Xogram::EditorExt {

// An editable drawing: the picture under the paint and the scene with its
// layers, strokes, text, shapes and images. Saved next to the flat picture
// so it opens again exactly as it was left.
struct DrawingProject {
	QImage base;
	std::shared_ptr<Editor::Scene> scene;
};

// `picture` is the flattened result, its fingerprint tells later whether
// the picture was changed by something else.
bool SaveDrawingProject(
	const QString &path,
	const QImage &base,
	not_null<Editor::Scene*> scene,
	const QImage &picture);

// Nothing if there is no project or the picture is not the one it made.
[[nodiscard]] std::optional<DrawingProject> LoadDrawingProject(
	const QString &path,
	const QImage &picture);

// Fingerprint of the pixels, the same for a picture and its saved PNG.
[[nodiscard]] QByteArray PictureFingerprint(const QImage &picture);

} // namespace Xogram::EditorExt
