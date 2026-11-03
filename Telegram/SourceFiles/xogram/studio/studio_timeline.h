// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "base/timer.h"
#include "ui/rp_widget.h"

namespace Xogram::Studio {

struct Animation;
class Document;
class IconButton;
class TextButton;
class ValueSlider;

// The frames of an animation along the bottom: thumbnails, playback,
// the speed, onion skin and export.
class Timeline final : public Ui::RpWidget {
public:
	Timeline(
		QWidget *parent,
		Fn<Document*()> document,
		Fn<void()> exportRequest);

	void refresh();
	void stop();
	void togglePlay();

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void wheelEvent(QWheelEvent *e) override;

private:
	void layout();
	void next();
	void change(Fn<void(Animation&)> change);
	[[nodiscard]] QRect cell(int position) const;
	[[nodiscard]] int stripTop() const;

	const Fn<Document*()> _document;
	IconButton *_play = nullptr;
	IconButton *_add = nullptr;
	IconButton *_copy = nullptr;
	ValueSlider *_fps = nullptr;
	TextButton *_onion = nullptr;
	TextButton *_background = nullptr;
	TextButton *_export = nullptr;
	base::Timer _timer;
	struct Thumb {
		qint64 key = 0;
		qint64 backgroundKey = 0;
		QImage image;
	};
	base::flat_map<int, Thumb> _thumbs;
	int _scroll = 0;

};

} // namespace Xogram::Studio
