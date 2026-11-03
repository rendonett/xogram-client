// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Xogram::Convert {

// What bots usually do with media, done here: video to GIF and back,
// smaller videos and pictures, other formats, sound out of a video.
enum class Kind {
	Video720,
	Video480,
	Video360,
	VideoGif,
	VideoMute,
	VideoAudio,
	VideoAudioMp3,
	GifVideo,
	AudioM4a,
	AudioOgg,
	AudioMp3,
	AudioVoice,
	ImageJpeg,
	ImagePng,
	ImageWebp,
	ImageSmaller,
};

struct Option {
	Kind kind = Kind::Video720;
	QString title;
};

[[nodiscard]] std::vector<Option> OptionsFor(const QString &path);

// Runs in the background, `done` comes on the main thread with the new
// file or an error; `progress` too, 0..1.
void Run(
	Kind kind,
	const QString &path,
	Fn<void(QString result, QString error)> done,
	Fn<void(double)> progress = nullptr);

} // namespace Xogram::Convert
