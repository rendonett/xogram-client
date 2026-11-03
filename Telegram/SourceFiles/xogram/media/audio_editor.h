// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Ui {
class Show;
} // namespace Ui

namespace Xogram::Convert {

// Cuts the sound of an audio or video file and saves it in a format:
// a waveform with two handles, the format chips, Apply.
void ShowAudioEditor(
	std::shared_ptr<Ui::Show> show,
	const QString &path,
	Fn<void(QString result)> done);

} // namespace Xogram::Convert
