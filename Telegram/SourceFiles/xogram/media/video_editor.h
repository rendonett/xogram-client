// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtCore/QString>
#include <memory>

namespace Ui {
class Show;
} // namespace Ui

namespace Xogram::VideoEditor {

// Opens "xogram Cut" — lightweight built-in multi-clip video editor with
// timeline splitting/trimming, transitions, Overdrive FX & Posterize Time,
// Meme Voice audio presets, external audio track mixing, titles, and
// Telegram export presets (MP4, 1:1 Round, 512px WebM Sticker, 9:16 Shorts, GIF).
void OpenEditor(
	std::shared_ptr<Ui::Show> show,
	QString initialPath = QString(),
	Fn<void(QString exportedPath, bool asRound, bool asSticker)> onExport = nullptr);

} // namespace Xogram::VideoEditor
