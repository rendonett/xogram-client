// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <memory>

class HistoryItem;

namespace Ui {
class PopupMenu;
class Show;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Xogram::Convert {

// Universal local file converter: images, videos, audio, Telegram stickers,
// documents (TXT/MD/HTML/DOCX/ODT/PDF/JSON/CSV), and archives (ZIP/TAR/GZ/XZ/7Z).
enum class Kind {
	// Videos
	VideoMp4,
	VideoWebm,
	VideoMov,
	VideoMkv,
	Video720,
	Video480,
	Video360,
	VideoGif,
	VideoMute,
	VideoSticker,
	VideoAudio,
	VideoAudioMp3,
	VideoAudioOgg,
	VideoAudioWav,
	VideoAudioFlac,
	GifVideo,
	// Audio
	AudioMp3,
	AudioM4a,
	AudioOgg,
	AudioWav,
	AudioFlac,
	AudioVoice,
	// Images
	ImageSticker,
	ImageSmaller,
	ImageJpeg,
	ImagePng,
	ImageWebp,
	ImageBmp,
	ImageTiff,
	ImageGif,
	ImageIco,
	ImagePdf,
	// Documents & Data
	DocPdf,
	DocHtml,
	DocTxt,
	DocDocx,
	DataJson,
	DataCsv,
	// Archives
	ArchiveZip,
	ArchiveTarGz,
	ArchiveTarXz,
	ArchiveTar,
	Archive7z,
};

struct Option {
	Kind kind = Kind::Video720;
	QString title;
	QString category; // e.g. "Sticker", "Image", "Video", "Audio", "Document", "Archive"
};

[[nodiscard]] bool IsStickerKind(Kind kind);
[[nodiscard]] std::vector<Option> OptionsFor(const QString &path);
[[nodiscard]] std::vector<Option> OptionsForMime(
	const QString &mime,
	const QString &extension = QString());

// Runs in the background, `done` comes on the main thread with the new
// file or an error; `progress` too, 0..1.
void Run(
	Kind kind,
	const QString &path,
	Fn<void(QString result, QString error)> done,
	Fn<void(double)> progress = nullptr);

// Interactive universal converter dialog (used by Drag-and-Drop Convert Zone
// and SendFilesBox). `onDone` receives converted file paths and `asSticker`.
void ShowUniversalConverterBox(
	std::shared_ptr<Ui::Show> show,
	QStringList paths,
	Fn<void(QStringList convertedPaths, bool asSticker)> onDone,
	const QString &confirmLabel = QString());

// "Convert" on a received file: the result is saved where you choose.
void FillMessageMenu(
	not_null<Ui::PopupMenu*> menu,
	not_null<HistoryItem*> item,
	not_null<Window::SessionController*> controller);

} // namespace Xogram::Convert
