// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "xogram/studio/studio_document.h"

namespace Xogram::Studio {

// Layers of Krita (.kra) and Photoshop (.psd) files, 8 bits RGBA: paint
// layers with their names, opacity, visibility and blend modes; groups are
// opened up, other kinds of layers are skipped.
struct ImportedLayer {
	QString name;
	QImage image; // the size of the picture
	double opacity = 1.;
	bool visible = true;
	Blend blend = Blend::Normal;
};

struct Imported {
	QSize size;
	std::vector<ImportedLayer> layers; // the bottom first
	QString error;
};

[[nodiscard]] Imported ImportKra(const QString &path);
[[nodiscard]] Imported ImportPsd(const QString &path);
[[nodiscard]] bool IsImportable(const QString &path);

} // namespace Xogram::Studio
