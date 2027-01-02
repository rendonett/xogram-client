// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>

#include <functional>

namespace Xogram::LocalWhisper {

// Returns the path to the currently configured Whisper model
// (Base 57MB, Small 182MB default, or Large-v3-Turbo 574MB).
[[nodiscard]] QString ModelPath();
[[nodiscard]] QString ModelPathForTier(int tier);
[[nodiscard]] QString ModelLabelForTier(int tier);
[[nodiscard]] QString BackendLabel();
[[nodiscard]] bool HasVulkanSupport();
[[nodiscard]] bool IsTinyAsrAvailable();
[[nodiscard]] QString ActiveEngineSummary();
[[nodiscard]] bool IsModelInstalled();
[[nodiscard]] bool IsModelInstalledForTier(int tier);

// Pre-download a specific model tier (0=Base, 1=Small, 2=Large-v3-Turbo)
// with live progress updates.
void DownloadModelForTier(
	int tier,
	Fn<void(QString stageText, int progressPct)> onProgress,
	Fn<void(bool ok, QString error)> onDone);

// Asynchronous 100% offline speech-to-text from raw encoded audio bytes
// (OGG/Opus, MP3, WAV, M4A) decoded in-process via libavcodec/libswresample
// and transcribed in-process via statically linked whisper.cpp.
// Includes RMS/peak normalization and edge silence padding for crisp accuracy.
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
