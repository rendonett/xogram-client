// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/media/converter.h"

#include "media/media_video_encode.h"
#include "settings.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QMimeDatabase>
#include <QtGui/QImageReader>
#include <QtGui/QImageWriter>

namespace Xogram::Convert {
namespace {

constexpr auto kKeepDays = 2;
constexpr auto kSmallerSide = 1280;
constexpr auto kGifSide = 480;

[[nodiscard]] QString OutputDir() {
	const auto result = cWorkingDir() + u"xogram/tmp/convert"_q;
	QDir().mkpath(result);
	return result;
}

void CleanOld() {
	const auto stale = QDateTime::currentDateTime().addDays(-kKeepDays);
	const auto entries = QDir(OutputDir()).entryInfoList(
		QDir::Files | QDir::NoDotAndDotDot);
	for (const auto &entry : entries) {
		if (entry.lastModified() < stale) {
			QFile::remove(entry.absoluteFilePath());
		}
	}
}

[[nodiscard]] QString OutputPath(
		const QString &source,
		const QString &mark,
		const QString &extension) {
	const auto base = QFileInfo(source).completeBaseName();
	auto result = QDir(OutputDir()).filePath(
		u"%1 (%2).%3"_q.arg(base, mark, extension));
	for (auto i = 2; QFile::exists(result); ++i) {
		result = QDir(OutputDir()).filePath(
			u"%1 (%2 %3).%4"_q.arg(base, mark).arg(i).arg(extension));
	}
	return result;
}

[[nodiscard]] QString Write(const QString &path, const QByteArray &bytes) {
	auto file = QFile(path);
	return (file.open(QIODevice::WriteOnly)
		&& file.write(bytes) == bytes.size())
		? path
		: QString();
}

[[nodiscard]] QString Video(
		const QString &path,
		int side,
		bool removeAudio,
		float64 fpsLimit,
		const QString &mark,
		Fn<bool(float64)> progress) {
	auto source = Media::Encode::VideoSource{
		.path = path,
		.targetShorterSide = side,
		.removeAudio = removeAudio,
		.fpsLimit = fpsLimit,
	};
	auto result = Media::Encode::Run(
		Media::Encode::Job{ .source = std::move(source) },
		std::move(progress));
	return result.empty()
		? QString()
		: Write(OutputPath(path, mark, u"mp4"_q), result.bytes);
}

[[nodiscard]] QString Audio(
		const QString &path,
		Media::Encode::AudioJob::Format format,
		bool voice,
		const QString &mark,
		Fn<bool(float64)> progress) {
	using Format = Media::Encode::AudioJob::Format;
	const auto result = Media::Encode::RunAudio({
		.path = path,
		.format = format,
		.voice = voice,
	}, std::move(progress));
	const auto extension = (format == Format::Ogg)
		? u"ogg"_q
		: (format == Format::Mp3)
		? u"mp3"_q
		: u"m4a"_q;
	return result.empty()
		? QString()
		: Write(OutputPath(path, mark, extension), result.bytes);
}

[[nodiscard]] QString Image(
		const QString &path,
		const QByteArray &format,
		bool smaller,
		const QString &mark) {
	auto reader = QImageReader(path);
	reader.setAutoTransform(true);
	auto image = reader.read();
	if (image.isNull()) {
		return QString();
	}
	if (smaller && std::max(image.width(), image.height()) > kSmallerSide) {
		image = image.scaled(
			kSmallerSide,
			kSmallerSide,
			Qt::KeepAspectRatio,
			Qt::SmoothTransformation);
	}
	if (format == "jpg") {
		auto opaque = QImage(image.size(), QImage::Format_RGB32);
		opaque.fill(Qt::white);
		auto p = QPainter(&opaque);
		p.drawImage(0, 0, image);
		p.end();
		image = std::move(opaque);
	}
	const auto result = OutputPath(path, mark, QString::fromLatin1(format));
	auto writer = QImageWriter(result, format);
	writer.setQuality((format == "png") ? -1 : (smaller ? 80 : 90));
	return writer.write(image) ? result : QString();
}

} // namespace

std::vector<Option> OptionsFor(const QString &path) {
	const auto mime = QMimeDatabase().mimeTypeForFile(path).name();
	const auto mp3 = Media::Encode::CanEncodeMp3();
	auto result = std::vector<Option>();
	if (mime == u"image/gif"_q) {
		result.push_back({ Kind::GifVideo, u"GIF → MP4 animation"_q });
	} else if (mime.startsWith(u"video/"_q)) {
		result.push_back({ Kind::VideoGif, u"Make a GIF (no sound, 480p)"_q });
		result.push_back({ Kind::Video720, u"Smaller video: 720p"_q });
		result.push_back({ Kind::Video480, u"Smaller video: 480p"_q });
		result.push_back({ Kind::Video360, u"Smaller video: 360p"_q });
		result.push_back({ Kind::VideoMute, u"Without sound"_q });
		result.push_back({ Kind::VideoAudio, u"Only the sound: M4A"_q });
		if (mp3) {
			result.push_back({ Kind::VideoAudioMp3, u"Only the sound: MP3"_q });
		}
	} else if (mime.startsWith(u"audio/"_q)) {
		result.push_back({ Kind::AudioM4a, u"To M4A (AAC)"_q });
		result.push_back({ Kind::AudioOgg, u"To OGG (Opus)"_q });
		if (mp3) {
			result.push_back({ Kind::AudioMp3, u"To MP3"_q });
		}
		result.push_back({ Kind::AudioVoice, u"Small mono, like a voice"_q });
	} else if (mime.startsWith(u"image/"_q)) {
		const auto formats = QImageWriter::supportedImageFormats();
		result.push_back({ Kind::ImageSmaller, u"Smaller picture (1280 px)"_q });
		result.push_back({ Kind::ImageJpeg, u"To JPEG"_q });
		result.push_back({ Kind::ImagePng, u"To PNG"_q });
		if (formats.contains("webp")) {
			result.push_back({ Kind::ImageWebp, u"To WebP"_q });
		}
	}
	return result;
}

void Run(
		Kind kind,
		const QString &path,
		Fn<void(QString result, QString error)> done,
		Fn<void(double)> progress) {
	auto report = [=](float64 value) {
		if (progress) {
			crl::on_main([=] { progress(value); });
		}
		return true;
	};
	crl::async([=, report = std::move(report)] {
		CleanOld();
		using Format = Media::Encode::AudioJob::Format;
		auto result = QString();
		switch (kind) {
		case Kind::Video720:
			result = Video(path, 720, false, 0., u"720p"_q, report);
			break;
		case Kind::Video480:
			result = Video(path, 480, false, 0., u"480p"_q, report);
			break;
		case Kind::Video360:
			result = Video(path, 360, false, 0., u"360p"_q, report);
			break;
		case Kind::VideoGif:
			result = Video(path, kGifSide, true, 30., u"GIF"_q, report);
			break;
		case Kind::VideoMute:
			result = Video(path, 0, true, 0., u"no sound"_q, report);
			break;
		case Kind::GifVideo:
			result = Video(path, 0, true, 0., u"animation"_q, report);
			break;
		case Kind::VideoAudio:
		case Kind::AudioM4a:
			result = Audio(path, Format::M4a, false, u"sound"_q, report);
			break;
		case Kind::VideoAudioMp3:
		case Kind::AudioMp3:
			result = Audio(path, Format::Mp3, false, u"sound"_q, report);
			break;
		case Kind::AudioOgg:
			result = Audio(path, Format::Ogg, false, u"opus"_q, report);
			break;
		case Kind::AudioVoice:
			result = Audio(path, Format::Ogg, true, u"voice"_q, report);
			break;
		case Kind::ImageJpeg:
			result = Image(path, "jpg", false, u"jpeg"_q);
			break;
		case Kind::ImagePng:
			result = Image(path, "png", false, u"png"_q);
			break;
		case Kind::ImageWebp:
			result = Image(path, "webp", false, u"webp"_q);
			break;
		case Kind::ImageSmaller:
			result = Image(path, "jpg", true, u"smaller"_q);
			break;
		}
		crl::on_main([=] {
			done(result, result.isEmpty()
				? u"Could not convert the file."_q
				: QString());
		});
	});
}

} // namespace Xogram::Convert
