// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtGui/QColor>

namespace Xogram::Studio {

class Document;

// xogram Canvas: a drawing and photo editor in its own window, like Krita
// or Photoshop: layers with blend modes, brushes with pen pressure,
// selections, fills, gradients, shapes, text, any canvas size, OpenRaster
// projects, and 512x512 Telegram Sticker Mode.
struct OpenArgs {
	QImage image; // a picture to edit; nothing: a new canvas is asked for
	QString projectPath; // .ora with the layers of the picture, if any
	QString title;
	QSize newSize = QSize(1920, 1080);
	// "Done" sends the result back (notes / stickers); without it Canvas saves
	// and exports by itself.
	Fn<void(QImage picture, const Document &document)> done;

	// 512x512 Telegram Sticker Studio mode with live chat preview & non-destructive finishing.
	bool stickerMode = false;
	int stickerOutlinePx = 0;
	QColor stickerOutlineColor = Qt::white;
	bool stickerDropShadow = false;
	QString draftOraPath;
};
void OpenStudio(OpenArgs args);

} // namespace Xogram::Studio
