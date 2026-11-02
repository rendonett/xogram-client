// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Xogram::Studio {

class Document;

// xogram Studio: a drawing and photo editor in its own window, like Krita
// or Photoshop: layers with blend modes, brushes with pen pressure,
// selections, fills, gradients, shapes, text, any canvas size, OpenRaster
// projects.
struct OpenArgs {
	QImage image; // a picture to edit; nothing: a new canvas is asked for
	QString projectPath; // .ora with the layers of the picture, if any
	QString title;
	QSize newSize = QSize(1920, 1080);
	// "Done" sends the result back (notes); without it the Studio saves
	// and exports by itself.
	Fn<void(QImage picture, const Document &document)> done;
};
void OpenStudio(OpenArgs args);

} // namespace Xogram::Studio
