// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>

#include <functional>

namespace Xogram::LocalWhisper {

// Returns the path to the local quantized multilingual Whisper model
// (ggml-base-q5_1.bin, ~57 MB, Russian + English + 90+ languages).
[[nodiscard]] QString ModelPath();
[[nodiscard]] bool IsModelInstalled();

// Asynchronous 100% offline speech-to-text from raw encoded audio bytes
// (OGG/Opus, MP3, WAV, M4A) decoded in-process via libavcodec/libswresample
// and transcribed in-process via statically linked whisper.cpp.
// If the model is not yet cached on disk, it is downloaded automatically once
// with live progress updates, then transcription runs immediately.
void TranscribeBytes(
	QByteArray audioBytes,
	Fn<void(QString stageText, int progressPct)> onProgress,
	Fn<void(QString text, QString error)> onDone);

// Same as above, reading from an audio/voice file on disk.
void TranscribeFile(
	const QString &filePath,
	Fn<void(QString stageText, int progressPct)> onProgress,
	Fn<void(QString text, QString error)> onDone);

} // namespace Xogram::LocalWhisper
