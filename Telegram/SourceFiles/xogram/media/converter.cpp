// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/media/converter.h"

#include "core/file_utilities.h"
#include "data/data_document.h"
#include "data/data_file_origin.h"
#include "data/data_media_types.h"
#include "data/data_session.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "mainwindow.h"
#include "media/media_video_encode.h"
#include "settings.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/rp_widget.h"
#include "ui/vertical_list.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "xogram/appearance/appearance_settings.h"
#include "xogram/media/video_editor.h"
#include "xogram/studio/studio_window.h"
#include "xogram/ui/xogram_cards.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_xogram_cards.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QMetaObject>
#include <QtCore/QMimeDatabase>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>
#include <QtGui/QImageReader>
#include <QtGui/QImageWriter>
#include <QtGui/QMouseEvent>
#include <QtGui/QPageLayout>
#include <QtGui/QPageSize>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPdfWriter>
#include <QtGui/QTextDocument>

namespace Xogram::Convert {
namespace {

constexpr auto kKeepDays = 2;
constexpr auto kSmallerSide = 1280;
constexpr auto kGifSide = 480;
constexpr auto kStickerSide = 512;
constexpr auto kMaxStaticStickerBytes = qint64(512 * 1024);
constexpr auto kMaxVideoStickerBytes = qint64(256 * 1024);
constexpr auto kProcessTimeoutMs = 180 * 1000;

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
	auto cleanBase = base.isEmpty() ? u"converted"_q : base;
	cleanBase.replace(QRegularExpression(u"[\\\\/:*?\"<>|\\x00-\\x1f]+"_q), u"_"_q);
	auto result = QDir(OutputDir()).filePath(
		u"%1 (%2).%3"_q.arg(cleanBase, mark, extension));
	for (auto i = 2; QFile::exists(result); ++i) {
		result = QDir(OutputDir()).filePath(
			u"%1 (%2 %3).%4"_q.arg(cleanBase, mark).arg(i).arg(extension));
	}
	return result;
}

[[nodiscard]] QString Validated(const QString &path) {
	if (path.isEmpty()) {
		return QString();
	}
	const auto info = QFileInfo(path);
	if (!info.exists() || info.size() <= 0) {
		QFile::remove(path);
		return QString();
	}
	return path;
}

[[nodiscard]] QString Write(const QString &path, const QByteArray &bytes) {
	auto file = QFile(path);
	if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size()) {
		file.close();
		return Validated(path);
	}
	QFile::remove(path);
	return QString();
}

[[nodiscard]] QString FindTool(const QStringList &names) {
	const auto appDir = QCoreApplication::applicationDirPath();
	for (const auto &name : names) {
		QString fileName = name;
#ifdef Q_OS_WIN
		if (!fileName.endsWith(u".exe"_q, Qt::CaseInsensitive)) {
			fileName += u".exe"_q;
		}
#endif
		for (const auto &cand : { QDir(appDir).filePath(u"tools/"_q + fileName), QDir(appDir).filePath(fileName) }) {
			const QFileInfo fi(cand);
			if (fi.exists() && fi.isFile() && fi.isExecutable()) {
				return fi.absoluteFilePath();
			}
		}
		const auto found = QStandardPaths::findExecutable(name);
		if (!found.isEmpty()) {
			return found;
		}
	}
	return QString();
}

[[nodiscard]] bool RunProcess(
		const QString &program,
		const QStringList &args,
		QString *errorOut = nullptr,
		const QString &workingDir = QString()) {
	if (program.isEmpty()) {
		if (errorOut) {
			*errorOut = u"Required conversion tool is not installed."_q;
		}
		return false;
	}
	QProcess proc;
	if (!workingDir.isEmpty()) {
		proc.setWorkingDirectory(workingDir);
	}
	proc.start(program, args);
	if (!proc.waitForStarted(10000)) {
		if (errorOut) {
			*errorOut = u"Could not start %1."_q.arg(QFileInfo(program).fileName());
		}
		return false;
	}
	if (!proc.waitForFinished(kProcessTimeoutMs)) {
		proc.kill();
		proc.waitForFinished(3000);
		if (errorOut) {
			*errorOut = u"Conversion timed out."_q;
		}
		return false;
	}
	if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
		if (errorOut) {
			const auto err = QString::fromUtf8(proc.readAllStandardError()).trimmed();
			const auto lines = err.split('\n', Qt::SkipEmptyParts);
			*errorOut = lines.isEmpty()
				? u"Conversion tool failed (exit %1)."_q.arg(proc.exitCode())
				: lines.last().left(220);
		}
		return false;
	}
	return true;
}

[[nodiscard]] QString FormatSize(qint64 bytes) {
	if (bytes < 1024) {
		return u"%1 B"_q.arg(bytes);
	} else if (bytes < 1024 * 1024) {
		return u"%1 KB"_q.arg((bytes + 1023) / 1024);
	}
	return u"%1 MB"_q.arg(bytes / 1048576., 0, 'f', 1);
}

[[nodiscard]] bool IsArchiveExt(const QString &lowerName) {
	return lowerName.endsWith(u".zip"_q)
		|| lowerName.endsWith(u".tar"_q)
		|| lowerName.endsWith(u".tar.gz"_q)
		|| lowerName.endsWith(u".tgz"_q)
		|| lowerName.endsWith(u".tar.xz"_q)
		|| lowerName.endsWith(u".txz"_q)
		|| lowerName.endsWith(u".tar.bz2"_q)
		|| lowerName.endsWith(u".tbz2"_q)
		|| lowerName.endsWith(u".7z"_q)
		|| lowerName.endsWith(u".rar"_q);
}

[[nodiscard]] bool IsOfficeDocExt(const QString &ext) {
	return ext == u"docx"_q
		|| ext == u"doc"_q
		|| ext == u"odt"_q
		|| ext == u"rtf"_q
		|| ext == u"xlsx"_q
		|| ext == u"xls"_q
		|| ext == u"ods"_q
		|| ext == u"pptx"_q
		|| ext == u"ppt"_q
		|| ext == u"odp"_q;
}

[[nodiscard]] bool IsTextDocExt(const QString &ext, const QString &mime) {
	return mime.startsWith(u"text/"_q)
		|| mime == u"application/json"_q
		|| mime == u"application/xml"_q
		|| ext == u"txt"_q
		|| ext == u"md"_q
		|| ext == u"markdown"_q
		|| ext == u"html"_q
		|| ext == u"htm"_q
		|| ext == u"json"_q
		|| ext == u"csv"_q
		|| ext == u"xml"_q
		|| ext == u"yaml"_q
		|| ext == u"yml"_q
		|| ext == u"log"_q
		|| ext == u"ini"_q
		|| ext == u"toml"_q;
}

// ---------- Video & Audio ----------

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

[[nodiscard]] QString FfmpegVideo(
		const QString &path,
		const QString &ext,
		const QString &mark,
		const QStringList &codecArgs,
		QString *errorOut) {
	const auto ffmpeg = FindTool({ u"ffmpeg"_q });
	if (ffmpeg.isEmpty()) {
		if (errorOut) {
			*errorOut = u"ffmpeg is required for this format."_q;
		}
		return QString();
	}
	const auto out = OutputPath(path, mark, ext);
	auto args = QStringList{ u"-y"_q, u"-hide_banner"_q, u"-loglevel"_q, u"error"_q, u"-i"_q, path };
	args.append(codecArgs);
	args.push_back(out);
	if (!RunProcess(ffmpeg, args, errorOut)) {
		QFile::remove(out);
		return QString();
	}
	return Validated(out);
}

[[nodiscard]] QString VideoToStickerWebm(const QString &path, QString *errorOut) {
	const auto ffmpeg = FindTool({ u"ffmpeg"_q });
	if (ffmpeg.isEmpty()) {
		if (errorOut) {
			*errorOut = u"ffmpeg is required to create video stickers."_q;
		}
		return QString();
	}
	// Telegram video sticker requirements:
	// WebM VP9, no audio, <= 3.0s, <= 30fps, one side = 512px, other <= 512px, <= 256 KB.
	const auto out = OutputPath(path, u"sticker"_q, u"webm"_q);
	const auto filter = u"scale='if(gte(iw,ih),512,-2)':'if(gte(iw,ih),-2,512)':flags=lanczos"_q;
	for (const auto &bitrate : { u"220k"_q, u"140k"_q, u"85k"_q }) {
		QFile::remove(out);
		const auto args = QStringList{
			u"-y"_q, u"-hide_banner"_q, u"-loglevel"_q, u"error"_q,
			u"-i"_q, path,
			u"-t"_q, u"3"_q,
			u"-an"_q,
			u"-r"_q, u"30"_q,
			u"-vf"_q, filter,
			u"-c:v"_q, u"libvpx-vp9"_q,
			u"-pix_fmt"_q, u"yuva420p"_q,
			u"-b:v"_q, bitrate,
			u"-maxrate"_q, bitrate,
			u"-bufsize"_q, u"256k"_q,
			u"-deadline"_q, u"good"_q,
			u"-cpu-used"_q, u"4"_q,
			out,
		};
		if (!RunProcess(ffmpeg, args, errorOut)) {
			QFile::remove(out);
			return QString();
		}
		if (QFileInfo(out).size() > 0 && QFileInfo(out).size() <= kMaxVideoStickerBytes) {
			return out;
		}
	}
	return Validated(out);
}

[[nodiscard]] QString VideoToAnimatedGif(
		const QString &path,
		Fn<bool(float64)> progress,
		QString *errorOut) {
	const auto ffmpeg = FindTool({ u"ffmpeg"_q });
	if (!ffmpeg.isEmpty()) {
		const auto out = OutputPath(path, u"gif"_q, u"gif"_q);
		const auto filter = u"fps=15,scale=480:-1:flags=lanczos,split[s0][s1];[s0]palettegen[p];[s1][p]paletteuse"_q;
		const auto args = QStringList{
			u"-y"_q, u"-hide_banner"_q, u"-loglevel"_q, u"error"_q,
			u"-i"_q, path,
			u"-vf"_q, filter,
			u"-loop"_q, u"0"_q,
			out,
		};
		if (RunProcess(ffmpeg, args, errorOut)) {
			if (const auto ok = Validated(out); !ok.isEmpty()) {
				return ok;
			}
		}
		QFile::remove(out);
	}
	// Fallback to silent MP4 animation if ffmpeg CLI isn't installed.
	return Video(path, kGifSide, true, 30., u"GIF"_q, std::move(progress));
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

// ---------- Images ----------

[[nodiscard]] QString Image(
		const QString &path,
		const QByteArray &format,
		bool smaller,
		const QString &mark,
		QString *errorOut = nullptr) {
	auto reader = QImageReader(path);
	reader.setAutoTransform(true);
	auto image = reader.read();
	if (image.isNull()) {
		// Fallback via ffmpeg for AVIF/HEIC/etc. if Qt lacks a plugin.
		const auto ffmpeg = FindTool({ u"ffmpeg"_q });
		if (!ffmpeg.isEmpty()) {
			const auto ext = QString::fromLatin1(format);
			const auto out = OutputPath(path, mark, ext);
			auto args = QStringList{ u"-y"_q, u"-hide_banner"_q, u"-loglevel"_q, u"error"_q, u"-i"_q, path };
			if (smaller) {
				args << u"-vf"_q << u"scale='min(1280,iw)':'min(1280,ih)':force_original_aspect_ratio=decrease"_q;
			}
			args << u"-frames:v"_q << u"1"_q << out;
			if (RunProcess(ffmpeg, args, errorOut)) {
				return Validated(out);
			}
			QFile::remove(out);
		}
		return QString();
	}
	if (smaller && std::max(image.width(), image.height()) > kSmallerSide) {
		image = image.scaled(
			kSmallerSide,
			kSmallerSide,
			Qt::KeepAspectRatio,
			Qt::SmoothTransformation);
	}
	if (format == "ico" && std::max(image.width(), image.height()) > 256) {
		image = image.scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	}
	if (format == "jpg" || format == "bmp") {
		auto opaque = QImage(image.size(), QImage::Format_RGB32);
		opaque.fill(Qt::white);
		auto p = QPainter(&opaque);
		p.drawImage(0, 0, image);
		p.end();
		image = std::move(opaque);
	}
	const auto ext = QString::fromLatin1(format);
	const auto result = OutputPath(path, mark, ext);
	auto writer = QImageWriter(result, format);
	writer.setQuality((format == "png" || format == "bmp" || format == "tiff")
		? -1
		: (smaller ? 80 : 90));
	if (writer.write(image)) {
		return Validated(result);
	}
	QFile::remove(result);
	// Fallback to ffmpeg if Qt lacks a writer (e.g. gif/ico).
	const auto ffmpeg = FindTool({ u"ffmpeg"_q });
	if (!ffmpeg.isEmpty()) {
		const auto args = QStringList{
			u"-y"_q, u"-hide_banner"_q, u"-loglevel"_q, u"error"_q,
			u"-i"_q, path, u"-frames:v"_q, u"1"_q, result,
		};
		if (RunProcess(ffmpeg, args, errorOut)) {
			return Validated(result);
		}
		QFile::remove(result);
	}
	return QString();
}

[[nodiscard]] QString ImageToSticker(const QString &path, QString *errorOut) {
	auto reader = QImageReader(path);
	reader.setAutoTransform(true);
	auto image = reader.read();
	if (image.isNull()) {
		if (errorOut) {
			*errorOut = u"Could not read the image."_q;
		}
		return QString();
	}
	// Telegram static sticker: one side exactly 512px, other <= 512px, WebP <= 512 KB.
	const auto w = std::max(1, image.width());
	const auto h = std::max(1, image.height());
	const auto target = (w >= h)
		? QSize(kStickerSide, std::max(1, int(std::lround(double(h) * kStickerSide / w))))
		: QSize(std::max(1, int(std::lround(double(w) * kStickerSide / h))), kStickerSide);
	image = image.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

	const auto supportsWebp = QImageWriter::supportedImageFormats().contains("webp");
	const auto fmt = supportsWebp ? QByteArray("webp") : QByteArray("png");
	const auto ext = QString::fromLatin1(fmt);
	const auto result = OutputPath(path, u"sticker"_q, ext);

	if (supportsWebp) {
		for (const int quality : { 92, 82, 70, 58, 44 }) {
			QFile::remove(result);
			auto writer = QImageWriter(result, "webp");
			writer.setQuality(quality);
			if (writer.write(image) && QFileInfo(result).size() <= kMaxStaticStickerBytes) {
				return Validated(result);
			}
		}
		return Validated(result);
	}
	auto writer = QImageWriter(result, "png");
	return writer.write(image) ? Validated(result) : QString();
}

// Run a GUI-thread PDF render safely from a background worker.
[[nodiscard]] QString RenderPdfOnMainThread(
		const QString &outPath,
		Fn<bool(QPdfWriter &writer)> paintFn) {
	auto ok = false;
	auto run = [&] {
		QPdfWriter writer(outPath);
		writer.setPageSize(QPageSize(QPageSize::A4));
		writer.setPageMargins(QMarginsF(14, 14, 14, 14), QPageLayout::Millimeter);
		writer.setResolution(150);
		ok = paintFn(writer);
	};
	if (QCoreApplication::instance()
		&& QThread::currentThread() != QCoreApplication::instance()->thread()) {
		QMetaObject::invokeMethod(
			QCoreApplication::instance(),
			std::move(run),
			Qt::BlockingQueuedConnection);
	} else {
		run();
	}
	return ok ? Validated(outPath) : QString();
}

[[nodiscard]] QString ImageToPdf(const QString &path) {
	auto reader = QImageReader(path);
	reader.setAutoTransform(true);
	const auto image = reader.read();
	if (image.isNull()) {
		return QString();
	}
	const auto out = OutputPath(path, u"pdf"_q, u"pdf"_q);
	return RenderPdfOnMainThread(out, [&](QPdfWriter &writer) {
		QPainter p(&writer);
		if (!p.isActive()) {
			return false;
		}
		const auto pageRect = writer.pageLayout().paintRectPixels(writer.resolution());
		const auto scaled = image.size().scaled(pageRect.size(), Qt::KeepAspectRatio);
		const auto dst = QRect(
			(pageRect.width() - scaled.width()) / 2,
			(pageRect.height() - scaled.height()) / 2,
			scaled.width(),
			scaled.height());
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		p.drawImage(dst, image);
		p.end();
		return true;
	});
}

// ---------- Documents & Data ----------

[[nodiscard]] QString LibreOfficeConvert(
		const QString &path,
		const QString &targetExt,
		const QString &mark,
		QString *errorOut) {
	const auto soffice = FindTool({ u"libreoffice"_q, u"soffice"_q });
	if (soffice.isEmpty()) {
		return QString();
	}
	QTemporaryDir tmp;
	if (!tmp.isValid()) {
		return QString();
	}
	const auto profileDir = tmp.filePath(u"lo_profile"_q);
	const auto args = QStringList{
		u"-env:UserInstallation=file://%1"_q.arg(profileDir),
		u"--headless"_q,
		u"--norestore"_q,
		u"--convert-to"_q, targetExt,
		u"--outdir"_q, tmp.path(),
		path,
	};
	if (!RunProcess(soffice, args, errorOut)) {
		return QString();
	}
	const auto generated = QDir(tmp.path()).entryInfoList(
		QStringList{ u"*.%1"_q.arg(targetExt) },
		QDir::Files);
	if (generated.isEmpty()) {
		return QString();
	}
	const auto out = OutputPath(path, mark, targetExt);
	QFile::remove(out);
	return QFile::copy(generated.front().absoluteFilePath(), out)
		? Validated(out)
		: QString();
}

[[nodiscard]] QString PythonHelper(
		const QString &script,
		const QStringList &scriptArgs,
		QString *errorOut) {
	const auto py = FindTool({ u"python3"_q, u"python"_q });
	if (py.isEmpty()) {
		if (errorOut) {
			*errorOut = u"Python 3 is required for this conversion."_q;
		}
		return QString();
	}
	auto args = QStringList{ u"-I"_q, u"-c"_q, script };
	args.append(scriptArgs);
	return RunProcess(py, args, errorOut) ? u"ok"_q : QString();
}

[[nodiscard]] QString ExtractPlainText(const QString &path, QString *errorOut) {
	const auto ext = QFileInfo(path).suffix().toLower();
	if (ext == u"docx"_q || ext == u"odt"_q) {
		QTemporaryDir tmp;
		const auto outTxt = tmp.filePath(u"extracted.txt"_q);
		const auto script = uR"PY(
import sys, zipfile, xml.etree.ElementTree as ET
src, dst = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(src, 'r') as z:
    name = 'word/document.xml' if 'word/document.xml' in z.namelist() else ('content.xml' if 'content.xml' in z.namelist() else None)
    if not name:
        raise RuntimeError('Unsupported office archive')
    root = ET.fromstring(z.read(name))
paras = []
for el in root.iter():
    tag = el.tag.split('}')[-1]
    if tag == 'p':
        t = ''.join(el.itertext()).strip()
        if t:
            paras.append(t)
with open(dst, 'w', encoding='utf-8') as f:
    f.write('\n\n'.join(paras))
)PY"_q;
		if (!PythonHelper(script, { path, outTxt }, errorOut).isEmpty()) {
			QFile f(outTxt);
			if (f.open(QIODevice::ReadOnly)) {
				return QString::fromUtf8(f.readAll());
			}
		}
		return QString();
	}
	if (ext == u"pdf"_q) {
		const auto pdftotext = FindTool({ u"pdftotext"_q });
		if (!pdftotext.isEmpty()) {
			QTemporaryDir tmp;
			const auto outTxt = tmp.filePath(u"pdf.txt"_q);
			if (RunProcess(pdftotext, { path, outTxt }, errorOut)) {
				QFile f(outTxt);
				if (f.open(QIODevice::ReadOnly)) {
					return QString::fromUtf8(f.readAll());
				}
			}
		}
		return QString();
	}
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) {
		return QString();
	}
	const auto raw = QString::fromUtf8(f.read(4 * 1024 * 1024));
	if (ext == u"html"_q || ext == u"htm"_q) {
		QString plain;
		auto run = [&] {
			QTextDocument doc;
			doc.setHtml(raw);
			plain = doc.toPlainText();
		};
		if (QCoreApplication::instance()
			&& QThread::currentThread() != QCoreApplication::instance()->thread()) {
			QMetaObject::invokeMethod(
				QCoreApplication::instance(),
				std::move(run),
				Qt::BlockingQueuedConnection);
		} else {
			run();
		}
		return plain;
	}
	return raw;
}

[[nodiscard]] QString DocumentToPdf(const QString &path, QString *errorOut) {
	const auto ext = QFileInfo(path).suffix().toLower();
	if (IsOfficeDocExt(ext)) {
		if (const auto ok = LibreOfficeConvert(path, u"pdf"_q, u"pdf"_q, errorOut); !ok.isEmpty()) {
			return ok;
		}
	}
	const auto text = ExtractPlainText(path, errorOut);
	if (text.isEmpty()) {
		return QString();
	}
	const auto out = OutputPath(path, u"pdf"_q, u"pdf"_q);
	const auto isMarkdown = (ext == u"md"_q || ext == u"markdown"_q);
	const auto isHtml = (ext == u"html"_q || ext == u"htm"_q);
	return RenderPdfOnMainThread(out, [&](QPdfWriter &writer) {
		QTextDocument doc;
		if (isMarkdown) {
			doc.setMarkdown(text, QTextDocument::MarkdownDialectGitHub);
		} else if (isHtml) {
			QFile f(path);
			if (f.open(QIODevice::ReadOnly)) {
				doc.setHtml(QString::fromUtf8(f.readAll()));
			} else {
				doc.setPlainText(text);
			}
		} else {
			doc.setPlainText(text);
		}
		doc.print(&writer);
		return true;
	});
}

[[nodiscard]] QString DocumentToHtml(const QString &path, QString *errorOut) {
	const auto ext = QFileInfo(path).suffix().toLower();
	if (IsOfficeDocExt(ext)) {
		if (const auto ok = LibreOfficeConvert(path, u"html"_q, u"html"_q, errorOut); !ok.isEmpty()) {
			return ok;
		}
	}
	const auto text = ExtractPlainText(path, errorOut);
	if (text.isEmpty()) {
		return QString();
	}
	QString html;
	const auto isMarkdown = (ext == u"md"_q || ext == u"markdown"_q);
	auto run = [&] {
		QTextDocument doc;
		if (isMarkdown) {
			doc.setMarkdown(text, QTextDocument::MarkdownDialectGitHub);
		} else {
			doc.setPlainText(text);
		}
		html = doc.toHtml();
	};
	if (QCoreApplication::instance()
		&& QThread::currentThread() != QCoreApplication::instance()->thread()) {
		QMetaObject::invokeMethod(
			QCoreApplication::instance(),
			std::move(run),
			Qt::BlockingQueuedConnection);
	} else {
		run();
	}
	return Write(OutputPath(path, u"html"_q, u"html"_q), html.toUtf8());
}

[[nodiscard]] QString DocumentToTxt(const QString &path, QString *errorOut) {
	const auto text = ExtractPlainText(path, errorOut);
	if (text.isEmpty()) {
		return QString();
	}
	return Write(OutputPath(path, u"text"_q, u"txt"_q), text.toUtf8());
}

[[nodiscard]] QString DocumentToDocx(const QString &path, QString *errorOut) {
	if (const auto ok = LibreOfficeConvert(path, u"docx"_q, u"docx"_q, errorOut); !ok.isEmpty()) {
		return ok;
	}
	// Pure-Python minimal valid DOCX fallback from plain text!
	const auto text = ExtractPlainText(path, errorOut);
	if (text.isEmpty()) {
		return QString();
	}
	QTemporaryDir tmp;
	const auto txtPath = tmp.filePath(u"in.txt"_q);
	if (Write(txtPath, text.toUtf8()).isEmpty()) {
		return QString();
	}
	const auto out = OutputPath(path, u"docx"_q, u"docx"_q);
	const auto script = uR"PY(
import sys, zipfile, html
src, dst = sys.argv[1], sys.argv[2]
with open(src, 'r', encoding='utf-8', errors='replace') as f:
    lines = f.read().splitlines()
body = ''.join(f'<w:p><w:r><w:t xml:space="preserve">{html.escape(line)}</w:t></w:r></w:p>' for line in lines)
doc_xml = (
    '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
    '<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main">'
    f'<w:body>{body}</w:body></w:document>'
)
ct_xml = (
    '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
    '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
    '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
    '<Default Extension="xml" ContentType="application/xml"/>'
    '<Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/>'
    '</Types>'
)
rels_xml = (
    '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
    '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
    '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/>'
    '</Relationships>'
)
with zipfile.ZipFile(dst, 'w', zipfile.ZIP_DEFLATED) as z:
    z.writestr('[Content_Types].xml', ct_xml)
    z.writestr('_rels/.rels', rels_xml)
    z.writestr('word/document.xml', doc_xml)
)PY"_q;
	if (!PythonHelper(script, { txtPath, out }, errorOut).isEmpty()) {
		return Validated(out);
	}
	QFile::remove(out);
	return QString();
}

[[nodiscard]] QString DataConvert(const QString &path, bool toCsv, QString *errorOut) {
	const auto out = OutputPath(path, toCsv ? u"csv"_q : u"json"_q, toCsv ? u"csv"_q : u"json"_q);
	const auto script = toCsv
		? uR"PY(
import sys, json, csv
src, dst = sys.argv[1], sys.argv[2]
with open(src, 'r', encoding='utf-8') as f:
    data = json.load(f)
if isinstance(data, dict):
    data = [data]
if not isinstance(data, list) or not data:
    raise RuntimeError('JSON must be a non-empty object or array')
keys = []
for row in data:
    if isinstance(row, dict):
        for k in row.keys():
            if k not in keys:
                keys.append(k)
if not keys:
    keys = ['value']
    data = [{'value': r} for r in data]
with open(dst, 'w', encoding='utf-8', newline='') as f:
    w = csv.DictWriter(f, fieldnames=keys)
    w.writeheader()
    for row in data:
        w.writerow(row if isinstance(row, dict) else {'value': row})
)PY"_q
		: uR"PY(
import sys, json, csv
src, dst = sys.argv[1], sys.argv[2]
if src.lower().endswith('.csv'):
    with open(src, 'r', encoding='utf-8', errors='replace', newline='') as f:
        rows = list(csv.DictReader(f))
    with open(dst, 'w', encoding='utf-8') as f:
        json.dump(rows, f, ensure_ascii=False, indent=2)
else:
    with open(src, 'r', encoding='utf-8') as f:
        data = json.load(f)
    with open(dst, 'w', encoding='utf-8') as f:
        json.dump(data, f, ensure_ascii=False, indent=2)
)PY"_q;
	if (!PythonHelper(script, { path, out }, errorOut).isEmpty()) {
		return Validated(out);
	}
	QFile::remove(out);
	return QString();
}

// ---------- Archives ----------

[[nodiscard]] QString ArchiveConvert(
		const QString &path,
		const QString &targetFormat,
		QString *errorOut) {
	const auto ext = (targetFormat == u"targz"_q)
		? u"tar.gz"_q
		: (targetFormat == u"tarxz"_q)
		? u"tar.xz"_q
		: targetFormat;
	const auto out = OutputPath(path, targetFormat, ext);
	const auto sevenZ = FindTool({ u"7z"_q, u"7zz"_q });
	const auto lower = path.toLower();
	const auto isInputArchive = IsArchiveExt(lower);

	// Safe staging + repacking via Python stdlib (with 7z fallback for .7z/.rar).
	const auto script = uR"PY(
import os, sys, shutil, tempfile, zipfile, tarfile, subprocess
src, dst, fmt, sevenz, is_arc = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5] == '1'

def safe_join(base, member):
    base_real = os.path.realpath(base)
    norm = os.path.normpath(member).lstrip('/\\')
    if not norm or norm.startswith('..') or os.path.isabs(member):
        raise RuntimeError(f'Unsafe archive path: {member}')
    target = os.path.realpath(os.path.join(base_real, norm))
    if target != base_real and not target.startswith(base_real + os.sep):
        raise RuntimeError(f'Unsafe archive path: {member}')
    return target

with tempfile.TemporaryDirectory() as stage:
    if is_arc:
        low = src.lower()
        if low.endswith('.zip'):
            with zipfile.ZipFile(src, 'r') as z:
                for info in z.infolist():
                    if (info.external_attr >> 16) & 0o120000 == 0o120000:
                        continue
                    out_p = safe_join(stage, info.filename)
                    if info.is_dir():
                        os.makedirs(out_p, exist_ok=True)
                    else:
                        os.makedirs(os.path.dirname(out_p), exist_ok=True)
                        with z.open(info, 'r') as r, open(out_p, 'wb') as w:
                            shutil.copyfileobj(r, w)
        elif any(low.endswith(x) for x in ('.tar', '.tar.gz', '.tgz', '.tar.xz', '.txz', '.tar.bz2', '.tbz2')):
            with tarfile.open(src, 'r:*') as t:
                for m in t.getmembers():
                    if m.issym() or m.islnk() or m.isdev():
                        continue
                    out_p = safe_join(stage, m.name)
                    if m.isdir():
                        os.makedirs(out_p, exist_ok=True)
                    elif m.isfile():
                        os.makedirs(os.path.dirname(out_p), exist_ok=True)
                        fobj = t.extractfile(m)
                        if fobj:
                            with fobj, open(out_p, 'wb') as w:
                                shutil.copyfileobj(fobj, w)
        elif sevenz:
            subprocess.run([sevenz, 'x', '-y', f'-o{stage}', src], check=True, stdout=subprocess.DEVNULL)
        else:
            raise RuntimeError('7z is required to extract this archive format')
    else:
        shutil.copy2(src, os.path.join(stage, os.path.basename(src)))

    files = []
    for root, dirs, fnames in os.walk(stage):
        for fn in fnames:
            full = os.path.join(root, fn)
            files.append((full, os.path.relpath(full, stage)))
    if not files:
        raise RuntimeError('Archive has no files to pack')

    if fmt == 'zip':
        with zipfile.ZipFile(dst, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for full, rel in files:
                z.write(full, rel)
    elif fmt == 'tar':
        with tarfile.open(dst, 'w') as t:
            for full, rel in files:
                t.add(full, arcname=rel)
    elif fmt == 'targz':
        with tarfile.open(dst, 'w:gz') as t:
            for full, rel in files:
                t.add(full, arcname=rel)
    elif fmt == 'tarxz':
        with tarfile.open(dst, 'w:xz') as t:
            for full, rel in files:
                t.add(full, arcname=rel)
    elif fmt == '7z':
        if not sevenz:
            raise RuntimeError('7z is required to create .7z archives')
        subprocess.run([sevenz, 'a', '-y', dst, '.'], cwd=stage, check=True, stdout=subprocess.DEVNULL)
    else:
        raise RuntimeError('Unknown archive format')
)PY"_q;
	if (!PythonHelper(
			script,
			{ path, out, targetFormat, sevenZ, isInputArchive ? u"1"_q : u"0"_q },
			errorOut).isEmpty()) {
		return Validated(out);
	}
	QFile::remove(out);
	return QString();
}

} // namespace

bool IsStickerKind(Kind kind) {
	return (kind == Kind::ImageSticker) || (kind == Kind::VideoSticker);
}

std::vector<Option> OptionsFor(const QString &path) {
	const auto info = QFileInfo(path);
	const auto mime = QMimeDatabase().mimeTypeForFile(path).name();
	return OptionsForMime(mime, info.fileName());
}

std::vector<Option> OptionsForMime(const QString &mime, const QString &fileName) {
	const auto mp3 = Media::Encode::CanEncodeMp3();
	const auto hasFfmpeg = !FindTool({ u"ffmpeg"_q }).isEmpty();
	const auto has7z = !FindTool({ u"7z"_q, u"7zz"_q }).isEmpty();
	const auto lower = fileName.toLower();
	const auto ext = QFileInfo(lower).suffix();

	auto result = std::vector<Option>();
	if (mime == u"image/gif"_q || ext == u"gif"_q) {
		if (hasFfmpeg) {
			result.push_back({ Kind::VideoSticker, u"★ Telegram Video Sticker (512px WebM)"_q, u"Sticker"_q });
		}
		result.push_back({ Kind::GifVideo, u"GIF → MP4 animation"_q, u"Video"_q });
		result.push_back({ Kind::ImagePng, u"First frame → PNG"_q, u"Image"_q });
		result.push_back({ Kind::ImageWebp, u"First frame → WebP"_q, u"Image"_q });
	} else if (mime.startsWith(u"video/"_q)) {
		if (hasFfmpeg) {
			result.push_back({ Kind::VideoSticker, u"★ Telegram Video Sticker (512px WebM, ≤3s)"_q, u"Sticker"_q });
		}
		result.push_back({ Kind::VideoGif, u"Animated GIF (480p)"_q, u"Video"_q });
		result.push_back({ Kind::VideoMp4, u"To MP4 (H.264)"_q, u"Video"_q });
		if (hasFfmpeg) {
			result.push_back({ Kind::VideoWebm, u"To WebM (VP9)"_q, u"Video"_q });
			result.push_back({ Kind::VideoMov, u"To MOV (QuickTime)"_q, u"Video"_q });
			result.push_back({ Kind::VideoMkv, u"To MKV (Matroska)"_q, u"Video"_q });
		}
		result.push_back({ Kind::Video720, u"Compress: 720p MP4"_q, u"Video"_q });
		result.push_back({ Kind::Video480, u"Compress: 480p MP4"_q, u"Video"_q });
		result.push_back({ Kind::Video360, u"Compress: 360p MP4"_q, u"Video"_q });
		result.push_back({ Kind::VideoMute, u"Remove audio track"_q, u"Video"_q });
		result.push_back({ Kind::VideoAudio, u"Extract audio: M4A"_q, u"Audio"_q });
		if (mp3 || hasFfmpeg) {
			result.push_back({ Kind::VideoAudioMp3, u"Extract audio: MP3"_q, u"Audio"_q });
		}
		result.push_back({ Kind::VideoAudioOgg, u"Extract audio: OGG (Opus)"_q, u"Audio"_q });
		if (hasFfmpeg) {
			result.push_back({ Kind::VideoAudioWav, u"Extract audio: WAV"_q, u"Audio"_q });
			result.push_back({ Kind::VideoAudioFlac, u"Extract audio: FLAC"_q, u"Audio"_q });
		}
	} else if (mime.startsWith(u"audio/"_q)) {
		if (mp3 || hasFfmpeg) {
			result.push_back({ Kind::AudioMp3, u"To MP3"_q, u"Audio"_q });
		}
		result.push_back({ Kind::AudioM4a, u"To M4A (AAC)"_q, u"Audio"_q });
		result.push_back({ Kind::AudioOgg, u"To OGG (Opus)"_q, u"Audio"_q });
		if (hasFfmpeg) {
			result.push_back({ Kind::AudioWav, u"To WAV (lossless)"_q, u"Audio"_q });
			result.push_back({ Kind::AudioFlac, u"To FLAC (lossless)"_q, u"Audio"_q });
		}
		result.push_back({ Kind::AudioVoice, u"Telegram Voice (mono Opus)"_q, u"Audio"_q });
	} else if (mime.startsWith(u"image/"_q)) {
		const auto formats = QImageWriter::supportedImageFormats();
		result.push_back({ Kind::ImageSticker, u"★ Telegram Sticker (512px WebP)"_q, u"Sticker"_q });
		result.push_back({ Kind::ImageSmaller, u"Compress image (1280px JPEG)"_q, u"Image"_q });
		result.push_back({ Kind::ImagePng, u"To PNG (lossless)"_q, u"Image"_q });
		result.push_back({ Kind::ImageJpeg, u"To JPEG"_q, u"Image"_q });
		if (formats.contains("webp") || hasFfmpeg) {
			result.push_back({ Kind::ImageWebp, u"To WebP"_q, u"Image"_q });
		}
		result.push_back({ Kind::ImageBmp, u"To BMP"_q, u"Image"_q });
		if (formats.contains("tiff") || hasFfmpeg) {
			result.push_back({ Kind::ImageTiff, u"To TIFF"_q, u"Image"_q });
		}
		if (formats.contains("ico") || hasFfmpeg) {
			result.push_back({ Kind::ImageIco, u"To ICO (256px icon)"_q, u"Image"_q });
		}
		if (hasFfmpeg) {
			result.push_back({ Kind::ImageGif, u"To GIF"_q, u"Image"_q });
		}
		result.push_back({ Kind::ImagePdf, u"To PDF document"_q, u"Document"_q });
	} else if (IsArchiveExt(lower)
		|| mime.contains(u"zip"_q)
		|| mime.contains(u"tar"_q)
		|| mime.contains(u"7z"_q)
		|| mime.contains(u"rar"_q)
		|| mime.contains(u"compressed"_q)) {
		result.push_back({ Kind::ArchiveZip, u"Repack → ZIP"_q, u"Archive"_q });
		result.push_back({ Kind::ArchiveTarGz, u"Repack → TAR.GZ"_q, u"Archive"_q });
		result.push_back({ Kind::ArchiveTarXz, u"Repack → TAR.XZ"_q, u"Archive"_q });
		result.push_back({ Kind::ArchiveTar, u"Repack → TAR"_q, u"Archive"_q });
		if (has7z) {
			result.push_back({ Kind::Archive7z, u"Repack → 7Z"_q, u"Archive"_q });
		}
	} else if (IsOfficeDocExt(ext) || IsTextDocExt(ext, mime) || ext == u"pdf"_q || mime == u"application/pdf"_q) {
		if (ext != u"pdf"_q && mime != u"application/pdf"_q) {
			result.push_back({ Kind::DocPdf, u"To PDF document"_q, u"Document"_q });
		}
		result.push_back({ Kind::DocTxt, u"To Plain Text (.txt)"_q, u"Document"_q });
		if (ext != u"html"_q && ext != u"htm"_q) {
			result.push_back({ Kind::DocHtml, u"To HTML"_q, u"Document"_q });
		}
		if (ext != u"docx"_q) {
			result.push_back({ Kind::DocDocx, u"To Word (.docx)"_q, u"Document"_q });
		}
		if (ext == u"csv"_q || ext == u"json"_q || mime == u"application/json"_q) {
			result.push_back({ Kind::DataJson, u"To formatted JSON"_q, u"Data"_q });
			if (ext == u"json"_q || mime == u"application/json"_q) {
				result.push_back({ Kind::DataCsv, u"To CSV spreadsheet"_q, u"Data"_q });
			}
		}
		result.push_back({ Kind::ArchiveZip, u"Pack into ZIP archive"_q, u"Archive"_q });
		result.push_back({ Kind::ArchiveTarGz, u"Pack into TAR.GZ archive"_q, u"Archive"_q });
	} else {
		// Any arbitrary file can always be archived cleanly.
		result.push_back({ Kind::ArchiveZip, u"Pack into ZIP archive"_q, u"Archive"_q });
		result.push_back({ Kind::ArchiveTarGz, u"Pack into TAR.GZ archive"_q, u"Archive"_q });
		result.push_back({ Kind::ArchiveTarXz, u"Pack into TAR.XZ archive"_q, u"Archive"_q });
		if (has7z) {
			result.push_back({ Kind::Archive7z, u"Pack into 7Z archive"_q, u"Archive"_q });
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
		auto error = QString();
		switch (kind) {
		case Kind::VideoMp4:
			result = Video(path, 0, false, 0., u"mp4"_q, report);
			if (result.isEmpty()) {
				result = FfmpegVideo(path, u"mp4"_q, u"mp4"_q, {
					u"-c:v"_q, u"libx264"_q, u"-preset"_q, u"fast"_q, u"-crf"_q, u"23"_q,
					u"-c:a"_q, u"aac"_q, u"-b:a"_q, u"160k"_q, u"-movflags"_q, u"+faststart"_q,
				}, &error);
			}
			break;
		case Kind::VideoWebm:
			result = FfmpegVideo(path, u"webm"_q, u"webm"_q, {
				u"-c:v"_q, u"libvpx-vp9"_q, u"-crf"_q, u"32"_q, u"-b:v"_q, u"0"_q,
				u"-cpu-used"_q, u"4"_q, u"-c:a"_q, u"libopus"_q, u"-b:a"_q, u"128k"_q,
			}, &error);
			break;
		case Kind::VideoMov:
			result = FfmpegVideo(path, u"mov"_q, u"mov"_q, {
				u"-c:v"_q, u"libx264"_q, u"-preset"_q, u"fast"_q, u"-crf"_q, u"22"_q,
				u"-c:a"_q, u"aac"_q, u"-b:a"_q, u"160k"_q,
			}, &error);
			break;
		case Kind::VideoMkv:
			result = FfmpegVideo(path, u"mkv"_q, u"mkv"_q, {
				u"-c:v"_q, u"libx264"_q, u"-preset"_q, u"fast"_q, u"-crf"_q, u"22"_q,
				u"-c:a"_q, u"aac"_q, u"-b:a"_q, u"160k"_q,
			}, &error);
			break;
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
			result = VideoToAnimatedGif(path, report, &error);
			break;
		case Kind::VideoMute:
			result = Video(path, 0, true, 0., u"no sound"_q, report);
			break;
		case Kind::VideoSticker:
			result = VideoToStickerWebm(path, &error);
			break;
		case Kind::GifVideo:
			result = Video(path, 0, true, 0., u"animation"_q, report);
			break;
		case Kind::VideoAudio:
		case Kind::AudioM4a:
			result = Audio(path, Format::M4a, false, u"m4a"_q, report);
			break;
		case Kind::VideoAudioMp3:
		case Kind::AudioMp3:
			result = Audio(path, Format::Mp3, false, u"mp3"_q, report);
			if (result.isEmpty()) {
				result = FfmpegVideo(path, u"mp3"_q, u"mp3"_q, {
					u"-vn"_q, u"-c:a"_q, u"libmp3lame"_q, u"-b:a"_q, u"192k"_q,
				}, &error);
			}
			break;
		case Kind::VideoAudioOgg:
		case Kind::AudioOgg:
			result = Audio(path, Format::Ogg, false, u"opus"_q, report);
			break;
		case Kind::VideoAudioWav:
		case Kind::AudioWav:
			result = FfmpegVideo(path, u"wav"_q, u"wav"_q, {
				u"-vn"_q, u"-c:a"_q, u"pcm_s16le"_q,
			}, &error);
			break;
		case Kind::VideoAudioFlac:
		case Kind::AudioFlac:
			result = FfmpegVideo(path, u"flac"_q, u"flac"_q, {
				u"-vn"_q, u"-c:a"_q, u"flac"_q,
			}, &error);
			break;
		case Kind::AudioVoice:
			result = Audio(path, Format::Ogg, true, u"voice"_q, report);
			break;
		case Kind::ImageSticker:
			result = ImageToSticker(path, &error);
			break;
		case Kind::ImageJpeg:
			result = Image(path, "jpg", false, u"jpeg"_q, &error);
			break;
		case Kind::ImagePng:
			result = Image(path, "png", false, u"png"_q, &error);
			break;
		case Kind::ImageWebp:
			result = Image(path, "webp", false, u"webp"_q, &error);
			break;
		case Kind::ImageBmp:
			result = Image(path, "bmp", false, u"bmp"_q, &error);
			break;
		case Kind::ImageTiff:
			result = Image(path, "tiff", false, u"tiff"_q, &error);
			break;
		case Kind::ImageGif:
			result = Image(path, "gif", false, u"gif"_q, &error);
			break;
		case Kind::ImageIco:
			result = Image(path, "ico", false, u"icon"_q, &error);
			break;
		case Kind::ImageSmaller:
			result = Image(path, "jpg", true, u"smaller"_q, &error);
			break;
		case Kind::ImagePdf:
			result = ImageToPdf(path);
			break;
		case Kind::DocPdf:
			result = DocumentToPdf(path, &error);
			break;
		case Kind::DocHtml:
			result = DocumentToHtml(path, &error);
			break;
		case Kind::DocTxt:
			result = DocumentToTxt(path, &error);
			break;
		case Kind::DocDocx:
			result = DocumentToDocx(path, &error);
			break;
		case Kind::DataJson:
			result = DataConvert(path, false, &error);
			break;
		case Kind::DataCsv:
			result = DataConvert(path, true, &error);
			break;
		case Kind::ArchiveZip:
			result = ArchiveConvert(path, u"zip"_q, &error);
			break;
		case Kind::ArchiveTarGz:
			result = ArchiveConvert(path, u"targz"_q, &error);
			break;
		case Kind::ArchiveTarXz:
			result = ArchiveConvert(path, u"tarxz"_q, &error);
			break;
		case Kind::ArchiveTar:
			result = ArchiveConvert(path, u"tar"_q, &error);
			break;
		case Kind::Archive7z:
			result = ArchiveConvert(path, u"7z"_q, &error);
			break;
		}
		if (result.isEmpty() && error.isEmpty()) {
			error = u"Could not convert the file."_q;
		}
		crl::on_main([=] {
			done(result, result.isEmpty() ? error : QString());
		});
	});
}

namespace {

struct FormatVisual {
	QString badge;
	QString title;
	QString subtitle;
	QColor color;
};

[[nodiscard]] FormatVisual DescribeFormat(const Option &opt) {
	const auto colSticker = QColor(0x28, 0xc7, 0x7e);
	const auto colImage = QColor(0x3b, 0x97, 0xf2);
	const auto colVideo = QColor(0x9b, 0x59, 0xf6);
	const auto colAudio = QColor(0xf5, 0x9e, 0x0b);
	const auto colDoc = QColor(0xef, 0x53, 0x72);
	const auto colArc = QColor(0x63, 0x66, 0xf1);
	switch (opt.kind) {
	case Kind::ImageSticker:
		return { u"WEBP"_q, u"Telegram Sticker"_q, u"512px · alpha · ≤512 KB"_q, colSticker };
	case Kind::VideoSticker:
		return { u"WEBM"_q, u"Video Sticker"_q, u"512px VP9 · ≤3s · ≤256 KB"_q, colSticker };
	case Kind::ImageSmaller:
		return { u"1280"_q, u"Compress Image"_q, u"Max 1280px · JPEG 80%"_q, colImage };
	case Kind::ImagePng:
		return { u"PNG"_q, u"PNG Lossless"_q, u"Crisp · keeps transparency"_q, colImage };
	case Kind::ImageJpeg:
		return { u"JPG"_q, u"JPEG Photo"_q, u"Universal · 90% quality"_q, colImage };
	case Kind::ImageWebp:
		return { u"WEBP"_q, u"WebP Image"_q, u"Modern · small file size"_q, colImage };
	case Kind::ImageBmp:
		return { u"BMP"_q, u"Bitmap (BMP)"_q, u"Uncompressed RGB"_q, colImage };
	case Kind::ImageTiff:
		return { u"TIFF"_q, u"TIFF Image"_q, u"Print / archival lossless"_q, colImage };
	case Kind::ImageIco:
		return { u"ICO"_q, u"App Icon (.ico)"_q, u"Up to 256×256 icon"_q, colImage };
	case Kind::ImageGif:
		return { u"GIF"_q, u"GIF Image"_q, u"256-color web format"_q, colImage };
	case Kind::ImagePdf:
		return { u"PDF"_q, u"PDF Document"_q, u"Fit neatly on A4 page"_q, colDoc };
	case Kind::VideoMp4:
		return { u"MP4"_q, u"MP4 (H.264)"_q, u"Universal playback"_q, colVideo };
	case Kind::VideoWebm:
		return { u"WEBM"_q, u"WebM (VP9)"_q, u"Compact web video"_q, colVideo };
	case Kind::VideoMov:
		return { u"MOV"_q, u"MOV QuickTime"_q, u"Apple / editor container"_q, colVideo };
	case Kind::VideoMkv:
		return { u"MKV"_q, u"MKV Matroska"_q, u"Flexible container"_q, colVideo };
	case Kind::Video720:
		return { u"720p"_q, u"Compress 720p"_q, u"HD · smaller MP4"_q, colVideo };
	case Kind::Video480:
		return { u"480p"_q, u"Compress 480p"_q, u"Fast upload MP4"_q, colVideo };
	case Kind::Video360:
		return { u"360p"_q, u"Compress 360p"_q, u"Ultra-lightweight MP4"_q, colVideo };
	case Kind::VideoGif:
		return { u"GIF"_q, u"Animated GIF"_q, u"480p · 15fps palette"_q, colVideo };
	case Kind::GifVideo:
		return { u"MP4"_q, u"GIF → MP4"_q, u"Smooth Telegram loop"_q, colVideo };
	case Kind::VideoMute:
		return { u"MUTE"_q, u"Remove Audio"_q, u"Keep video, drop sound"_q, colVideo };
	case Kind::VideoAudio:
	case Kind::AudioM4a:
		return { u"M4A"_q, u"M4A (AAC)"_q, u"High quality · small"_q, colAudio };
	case Kind::VideoAudioMp3:
	case Kind::AudioMp3:
		return { u"MP3"_q, u"MP3 Audio"_q, u"192 kbps · plays anywhere"_q, colAudio };
	case Kind::VideoAudioOgg:
	case Kind::AudioOgg:
		return { u"OGG"_q, u"OGG (Opus)"_q, u"Crisp low-bitrate audio"_q, colAudio };
	case Kind::VideoAudioWav:
	case Kind::AudioWav:
		return { u"WAV"_q, u"WAV PCM"_q, u"Uncompressed lossless"_q, colAudio };
	case Kind::VideoAudioFlac:
	case Kind::AudioFlac:
		return { u"FLAC"_q, u"FLAC Lossless"_q, u"Compressed lossless"_q, colAudio };
	case Kind::AudioVoice:
		return { u"VOX"_q, u"Telegram Voice"_q, u"Compact mono Opus"_q, colAudio };
	case Kind::DocPdf:
		return { u"PDF"_q, u"PDF Document"_q, u"Clean print-ready PDF"_q, colDoc };
	case Kind::DocTxt:
		return { u"TXT"_q, u"Plain Text"_q, u"Strip formatting to UTF-8"_q, colDoc };
	case Kind::DocHtml:
		return { u"HTML"_q, u"Web Page (.html)"_q, u"Formatted HTML export"_q, colDoc };
	case Kind::DocDocx:
		return { u"DOCX"_q, u"Word (.docx)"_q, u"Editable Office document"_q, colDoc };
	case Kind::DataJson:
		return { u"JSON"_q, u"Formatted JSON"_q, u"Pretty-printed UTF-8"_q, colDoc };
	case Kind::DataCsv:
		return { u"CSV"_q, u"CSV Table"_q, u"Spreadsheet compatible"_q, colDoc };
	case Kind::ArchiveZip:
		return { u"ZIP"_q, u"ZIP Archive"_q, u"Universal compression"_q, colArc };
	case Kind::ArchiveTarGz:
		return { u"TGZ"_q, u"TAR.GZ Archive"_q, u"Gzip tarball"_q, colArc };
	case Kind::ArchiveTarXz:
		return { u"TXZ"_q, u"TAR.XZ Archive"_q, u"Maximum LZMA ratio"_q, colArc };
	case Kind::ArchiveTar:
		return { u"TAR"_q, u"TAR Archive"_q, u"Uncompressed bundle"_q, colArc };
	case Kind::Archive7z:
		return { u"7Z"_q, u"7-Zip (.7z)"_q, u"High compression"_q, colArc };
	}
	return { opt.category.left(4).toUpper(), opt.title, u"Local offline conversion"_q, colImage };
}

class ConverterHeaderWidget final : public Ui::RpWidget {
public:
	ConverterHeaderWidget(
		QWidget *parent,
		bool allowSend,
		Fn<void(bool saveMode)> onModeChange)
	: Ui::RpWidget(parent)
	, _allowSend(allowSend)
	, _saveMode(!allowSend)
	, _onModeChange(std::move(onModeChange)) {
		setMouseTracking(true);
		resize(width(), 64);
	}

	void setFiles(const QStringList &paths) {
		_paths = paths;
		_thumb = QPixmap();
		if (!paths.isEmpty()) {
			auto reader = QImageReader(paths.front());
			reader.setAutoTransform(true);
			if (reader.canRead()) {
				const auto img = reader.read();
				if (!img.isNull()) {
					_thumb = QPixmap::fromImage(img.scaled(
						88, 88, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
				}
			}
		}
		update();
	}

	void setSaveMode(bool save) {
		if (_saveMode != save) {
			_saveMode = save;
			update();
		}
	}

protected:
	void mouseMoveEvent(QMouseEvent *e) override {
		if (!_allowSend) {
			return;
		}
		const auto over = toggleRect().contains(e->pos());
		setCursor(over ? style::cur_pointer : style::cur_default);
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (!_allowSend || e->button() != Qt::LeftButton) {
			return;
		}
		const auto tr = toggleRect();
		if (tr.contains(e->pos())) {
			const auto wantSave = (e->pos().x() >= tr.center().x());
			if (_saveMode != wantSave) {
				_saveMode = wantSave;
				update();
				if (_onModeChange) {
					_onModeChange(_saveMode);
				}
			}
		}
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const auto card = rect().adjusted(16, 4, -16, -4);
		const auto fg = st::windowFg->c;
		const auto sub = st::windowSubTextFg->c;
		const auto accent = st::windowBgActive->c;

		p.setPen(QPen(QColor(fg.red(), fg.green(), fg.blue(), 22), 1));
		p.setBrush(st::windowBgOver->c);
		p.drawRoundedRect(card, 12, 12);

		// Thumbnail / file badge
		const auto iconRect = QRect(card.left() + 10, card.top() + 8, 40, 40);
		if (!_thumb.isNull()) {
			QPainterPath clip;
			clip.addRoundedRect(iconRect, 8, 8);
			p.save();
			p.setClipPath(clip);
			const auto src = QRect(
				std::max(0, (_thumb.width() - iconRect.width()) / 2),
				std::max(0, (_thumb.height() - iconRect.height()) / 2),
				std::min(_thumb.width(), iconRect.width()),
				std::min(_thumb.height(), iconRect.height()));
			p.drawPixmap(iconRect, _thumb, src);
			p.restore();
		} else {
			const auto ext = _paths.isEmpty()
				? u"FILE"_q
				: QFileInfo(_paths.front()).suffix().toUpper().left(4);
			p.setPen(Qt::NoPen);
			auto bg = accent;
			bg.setAlpha(36);
			p.setBrush(bg);
			p.drawRoundedRect(iconRect, 8, 8);
			auto bf = font();
			bf.setPointSize(8);
			bf.setBold(true);
			p.setFont(bf);
			p.setPen(accent);
			p.drawText(iconRect, Qt::AlignCenter, ext.isEmpty() ? u"FILE"_q : ext);
		}

		// Mode toggle pill on right
		const auto tr = toggleRect();
		const auto textRight = _allowSend ? (tr.left() - 10) : (card.right() - 12);
		const auto textLeft = iconRect.right() + 10;
		const auto textW = std::max(40, textRight - textLeft);

		qint64 totalSize = 0;
		for (const auto &path : _paths) {
			totalSize += QFileInfo(path).size();
		}
		const auto title = _paths.isEmpty()
			? u"No file"_q
			: (_paths.size() == 1
				? QFileInfo(_paths.front()).fileName()
				: u"%1 files selected"_q.arg(_paths.size()));
		const auto meta = _paths.isEmpty()
			? QString()
			: u"%1 · Offline local converter"_q.arg(FormatSize(totalSize));

		auto tf = font();
		tf.setPointSize(10);
		tf.setBold(true);
		p.setFont(tf);
		p.setPen(fg);
		p.drawText(
			QRect(textLeft, card.top() + 9, textW, 20),
			Qt::AlignLeft | Qt::AlignVCenter,
			p.fontMetrics().elidedText(title, Qt::ElideMiddle, textW));

		auto sf = font();
		sf.setPointSize(8);
		p.setFont(sf);
		p.setPen(sub);
		p.drawText(
			QRect(textLeft, card.top() + 29, textW, 17),
			Qt::AlignLeft | Qt::AlignVCenter,
			p.fontMetrics().elidedText(meta, Qt::ElideRight, textW));

		if (_allowSend) {
			p.setPen(QPen(QColor(fg.red(), fg.green(), fg.blue(), 26), 1));
			p.setBrush(st::windowBg->c);
			p.drawRoundedRect(tr, 9, 9);

			const auto half = tr.width() / 2;
			const auto sendR = QRect(tr.left() + 2, tr.top() + 2, half - 2, tr.height() - 4);
			const auto saveR = QRect(tr.left() + half, tr.top() + 2, tr.width() - half - 2, tr.height() - 4);
			const auto activeR = _saveMode ? saveR : sendR;
			p.setPen(Qt::NoPen);
			p.setBrush(accent);
			p.drawRoundedRect(activeR, 7, 7);

			auto mf = font();
			mf.setPointSize(8);
			mf.setBold(true);
			p.setFont(mf);
			p.setPen(_saveMode ? sub : st::windowFgActive->c);
			p.drawText(sendR, Qt::AlignCenter, u"Send"_q);
			p.setPen(_saveMode ? st::windowFgActive->c : sub);
			p.drawText(saveR, Qt::AlignCenter, u"Save"_q);
		}
	}

private:
	[[nodiscard]] QRect toggleRect() const {
		const auto card = rect().adjusted(16, 4, -16, -4);
		return QRect(card.right() - 122, card.top() + 13, 112, 30);
	}

	QStringList _paths;
	QPixmap _thumb;
	bool _allowSend = true;
	bool _saveMode = false;
	Fn<void(bool)> _onModeChange;
};

class FormatGridWidget final : public Ui::RpWidget {
public:
	FormatGridWidget(
		QWidget *parent,
		Fn<void(Kind)> onSelect,
		Fn<void(Kind)> onActivate)
	: Ui::RpWidget(parent)
	, _onSelect(std::move(onSelect))
	, _onActivate(std::move(onActivate)) {
		setMouseTracking(true);
		setCursor(style::cur_pointer);
	}

	void setOptions(const std::vector<Option> &options) {
		_items.clear();
		for (const auto &opt : options) {
			_items.push_back({ opt, DescribeFormat(opt) });
		}
		if (!_items.empty()) {
			auto found = false;
			for (const auto &it : _items) {
				if (it.option.kind == _selected) {
					found = true;
					break;
				}
			}
			if (!found) {
				_selected = _items.front().option.kind;
				if (_onSelect) {
					_onSelect(_selected);
				}
			}
		}
		_hoverIndex = -1;
		updateHeight();
		update();
	}

	[[nodiscard]] Kind selectedKind() const {
		return _selected;
	}

protected:
	void resizeEvent(QResizeEvent *e) override {
		Ui::RpWidget::resizeEvent(e);
		updateHeight();
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		const auto idx = hitTest(e->pos());
		if (_hoverIndex != idx) {
			_hoverIndex = idx;
			update();
		}
	}

	void leaveEventHook(QEvent *e) override {
		if (_hoverIndex != -1) {
			_hoverIndex = -1;
			update();
		}
		Ui::RpWidget::leaveEventHook(e);
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) {
			return;
		}
		const auto idx = hitTest(e->pos());
		if (idx >= 0 && idx < int(_items.size())) {
			_selected = _items[idx].option.kind;
			update();
			if (_onSelect) {
				_onSelect(_selected);
			}
		}
	}

	void mouseDoubleClickEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) {
			return;
		}
		const auto idx = hitTest(e->pos());
		if (idx >= 0 && idx < int(_items.size())) {
			_selected = _items[idx].option.kind;
			update();
			if (_onActivate) {
				_onActivate(_selected);
			}
		}
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const auto theme = Xogram::Appearance::ResolveUiSurfaceTheme(
			st::windowBgActive->c,
			st::windowBgOver->c,
			st::windowFg->c,
			st::windowSubTextFg->c);
		const auto fg = theme.text;
		const auto sub = theme.subText;
		const auto accent = theme.accent;

		for (auto i = 0; i != int(_items.size()); ++i) {
			const auto r = tileRect(i);
			const auto &it = _items[i];
			const auto selected = (it.option.kind == _selected);
			const auto hovered = (i == _hoverIndex);

			Xogram::Appearance::PaintThemedSurface(
				p,
				QRectF(r),
				theme,
				selected,
				hovered,
				std::min(double(theme.radius), 14.0));

			// Colored format badge pill
			const auto badgeRect = QRect(r.left() + 10, r.top() + 12, 46, 36);
			auto badgeBg = it.visual.color;
			badgeBg.setAlpha(42);
			p.setPen(QPen(QColor(it.visual.color.red(), it.visual.color.green(), it.visual.color.blue(), 140), 1));
			p.setBrush(badgeBg);
			p.drawRoundedRect(badgeRect, std::min(theme.radius / 2, 10), std::min(theme.radius / 2, 10));

			auto bf = font();
			bf.setPointSize(8);
			bf.setBold(true);
			p.setFont(bf);
			p.setPen(it.visual.color.lighter(125));
			p.drawText(badgeRect, Qt::AlignCenter, it.visual.badge);

			// Title + subtitle
			const auto tx = badgeRect.right() + 10;
			const auto tw = std::max(30, r.right() - 10 - tx - (selected ? 18 : 0));

			auto tf = font();
			tf.setPointSize(9);
			tf.setBold(true);
			p.setFont(tf);
			p.setPen(fg);
			p.drawText(
				QRect(tx, r.top() + 11, tw, 19),
				Qt::AlignLeft | Qt::AlignVCenter,
				p.fontMetrics().elidedText(it.visual.title, Qt::ElideRight, tw));

			auto sf = font();
			sf.setPointSize(8);
			p.setFont(sf);
			p.setPen(sub);
			p.drawText(
				QRect(tx, r.top() + 31, tw, 17),
				Qt::AlignLeft | Qt::AlignVCenter,
				p.fontMetrics().elidedText(it.visual.subtitle, Qt::ElideRight, tw));

			// Selection checkmark dot
			if (selected) {
				const auto dot = QRect(r.right() - 22, r.top() + 11, 14, 14);
				p.setPen(Qt::NoPen);
				p.setBrush(accent);
				p.drawEllipse(dot);
				p.setPen(QPen(st::windowFgActive->c, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
				p.drawLine(dot.left() + 3, dot.top() + 7, dot.left() + 6, dot.top() + 10);
				p.drawLine(dot.left() + 6, dot.top() + 10, dot.left() + 11, dot.top() + 4);
			}
		}
	}

private:
	static constexpr int kPadX = 16;
	static constexpr int kGap = 10;
	static constexpr int kTileH = 60;

	[[nodiscard]] int columns() const {
		return (width() >= 420) ? 2 : 1;
	}

	[[nodiscard]] QRect tileRect(int idx) const {
		const auto cols = columns();
		const auto avail = std::max(180, width() - 2 * kPadX - (cols - 1) * kGap);
		const auto tileW = avail / cols;
		const auto row = idx / cols;
		const auto col = idx % cols;
		return QRect(
			kPadX + col * (tileW + kGap),
			4 + row * (kTileH + kGap),
			tileW,
			kTileH);
	}

	[[nodiscard]] int hitTest(QPoint pos) const {
		for (auto i = 0; i != int(_items.size()); ++i) {
			if (tileRect(i).contains(pos)) {
				return i;
			}
		}
		return -1;
	}

	void updateHeight() {
		const auto cols = columns();
		const auto rows = (_items.empty()) ? 1 : int((_items.size() + cols - 1) / cols);
		const auto h = 8 + rows * kTileH + std::max(0, rows - 1) * kGap;
		if (height() != h) {
			resize(width(), h);
		}
	}

	struct Item {
		Option option;
		FormatVisual visual;
	};
	std::vector<Item> _items;
	Kind _selected = Kind::ImageSticker;
	int _hoverIndex = -1;
	Fn<void(Kind)> _onSelect;
	Fn<void(Kind)> _onActivate;
};

} // namespace

void ShowUniversalConverterBox(
		std::shared_ptr<Ui::Show> show,
		QStringList paths,
		Fn<void(QStringList convertedPaths, bool asSticker)> onDone,
		const QString &confirmLabel) {
	if (!show || paths.isEmpty()) {
		return;
	}
	const auto initialOptions = OptionsFor(paths.front());
	if (initialOptions.empty()) {
		show->showToast(u"No conversion formats available for this file."_q);
		return;
	}
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Universal File Converter"_q));
		box->setWidth(520);
		const auto content = box->verticalLayout();

		const auto activePaths = std::make_shared<QStringList>(paths);
		const auto options = std::make_shared<std::vector<Option>>(initialOptions);
		const auto busy = std::make_shared<bool>(false);
		const auto saveToDisk = std::make_shared<rpl::variable<bool>>(!onDone);
		const auto weakBox = base::make_weak(box.get());

		const auto header = content->add(object_ptr<ConverterHeaderWidget>(
			content,
			bool(onDone),
			[=](bool saveMode) {
				*saveToDisk = saveMode;
			}));
		header->setFiles(*activePaths);

		// Category filter chips
		auto categories = std::vector<QString>{ u"All"_q };
		for (const auto &opt : *options) {
			if (!opt.category.isEmpty()
				&& std::find(categories.begin(), categories.end(), opt.category)
					== categories.end()) {
				categories.push_back(opt.category);
			}
		}
		const auto chips = content->add(object_ptr<Cards::Chips>(
			content,
			categories,
			0));

		const auto statusLabel = content->add(
			object_ptr<Ui::FlatLabel>(
				content,
				u"Select a format (or double-click a tile to convert right away):"_q,
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto startBatch = std::make_shared<Fn<void(Kind)>>();
		const auto grid = content->add(object_ptr<FormatGridWidget>(
			content,
			nullptr,
			[=](Kind k) {
				if (*startBatch) {
					(*startBatch)(k);
				}
			}));

		*startBatch = [=](Kind kind) {
			if (*busy) {
				return;
			}
			*busy = true;
			const auto curPaths = *activePaths;
			statusLabel->setText(u"Converting %1 file(s)… please wait."_q.arg(curPaths.size()));
			const auto results = std::make_shared<QStringList>();
			const auto errors = std::make_shared<QStringList>();
			const auto next = std::make_shared<Fn<void(int)>>();
			*next = [=](int index) {
				if (index >= curPaths.size()) {
					*busy = false;
					if (results->isEmpty()) {
						const auto err = errors->isEmpty()
							? u"Conversion failed."_q
							: errors->front();
						if (const auto b = weakBox.get()) {
							statusLabel->setText(u"Error: "_q + err);
							b->showToast(err);
						} else {
							show->showToast(err);
						}
						return;
					}
					const auto converted = *results;
					const auto asSticker = IsStickerKind(kind);
					if (saveToDisk->current()) {
						const auto first = converted.front();
						const auto destDir = QStandardPaths::writableLocation(
							QStandardPaths::DownloadLocation);
						if (converted.size() == 1) {
							FileDialog::GetWritePath(
								weakBox ? weakBox.get() : nullptr,
								u"Save converted file"_q,
								QString(),
								QDir(destDir).filePath(QFileInfo(first).fileName()),
								[=](QString &&target) {
									if (target.isEmpty()) {
										return;
									}
									QFile::remove(target);
									const auto ok = QFile::copy(first, target);
									show->showToast(ok
										? u"Saved: %1"_q.arg(QFileInfo(target).fileName())
										: u"Could not save file."_q);
								});
						} else {
							int saved = 0;
							for (const auto &f : converted) {
								const auto target = QDir(destDir).filePath(QFileInfo(f).fileName());
								QFile::remove(target);
								if (QFile::copy(f, target)) {
									++saved;
								}
							}
							show->showToast(u"Saved %1 file(s) to Downloads."_q.arg(saved));
						}
						if (const auto b = weakBox.get()) {
							b->closeBox();
						}
						return;
					}
					if (const auto b = weakBox.get()) {
						b->closeBox();
					}
					if (onDone) {
						onDone(converted, asSticker);
					}
					return;
				}
				if (weakBox) {
					statusLabel->setText(u"Converting %1 / %2: %3…"_q
						.arg(index + 1)
						.arg(curPaths.size())
						.arg(QFileInfo(curPaths[index]).fileName()));
				}
				Run(kind, curPaths[index], [=](QString res, QString err) {
					if (!res.isEmpty()) {
						results->push_back(res);
					} else if (!err.isEmpty()) {
						errors->push_back(err);
					}
					(*next)(index + 1);
				});
			};
			(*next)(0);
		};

		const auto rebuild = [=] {
			const auto catIdx = chips->chosen();
			const auto filterCat = (catIdx > 0 && catIdx < int(categories.size()))
				? categories[catIdx]
				: QString();
			auto filtered = std::vector<Option>();
			for (const auto &opt : *options) {
				if (filterCat.isEmpty() || opt.category == filterCat) {
					filtered.push_back(opt);
				}
			}
			grid->setOptions(filtered);
		};

		rebuild();
		chips->chosenChanges() | rpl::on_next([=] { rebuild(); }, grid->lifetime());

		// Edit in xogram Studio (images) or xogram Cut (videos)!
		const auto firstMime = QMimeDatabase().mimeTypeForFile(paths.front()).name();
		if (paths.size() == 1 && firstMime.startsWith(u"image/"_q)) {
			box->addLeftButton(rpl::single(u"Edit in Studio"_q), [=] {
				auto reader = QImageReader(activePaths->front());
				reader.setAutoTransform(true);
				const auto img = reader.read();
				if (img.isNull()) {
					box->showToast(u"Could not open image in Studio."_q);
					return;
				}
				Xogram::Studio::OpenStudio({
					.image = img,
					.title = QFileInfo(activePaths->front()).fileName(),
					.done = [=](QImage edited, const Xogram::Studio::Document &) {
						if (edited.isNull()) {
							return;
						}
						const auto out = OutputPath(activePaths->front(), u"studio"_q, u"png"_q);
						if (edited.save(out, "PNG")) {
							*activePaths = QStringList{ out };
							if (weakBox) {
								header->setFiles(*activePaths);
								statusLabel->setText(u"Updated from xogram Studio — pick a format & convert!"_q);
								weakBox->showToast(u"Edited image loaded from Studio!"_q);
							}
						}
					},
				});
			});
		} else if (paths.size() == 1 && (firstMime.startsWith(u"video/"_q) || firstMime == u"image/gif"_q)) {
			box->addLeftButton(rpl::single(u"Edit in xogram Motion"_q), [=] {
				const auto path = activePaths->front();
				if (const auto b = weakBox.get()) {
					b->closeBox();
				}
				Xogram::VideoEditor::OpenEditor(
					show,
					path,
					onDone
						? Fn<void(QString, bool, bool)>([=](QString out, bool, bool asSticker) {
							onDone(QStringList{ out }, asSticker);
						})
						: nullptr);
			});
		}

		auto actionLabel = saveToDisk->value() | rpl::map([=](bool save) {
			if (save) {
				return u"Convert & Save"_q;
			}
			return confirmLabel.isEmpty() ? u"Convert & Send"_q : confirmLabel;
		});
		box->addButton(std::move(actionLabel), [=] {
			if (*startBatch) {
				(*startBatch)(grid->selectedKind());
			}
		});
		box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
	}));
}

void FillMessageMenu(
		not_null<Ui::PopupMenu*> menu,
		not_null<HistoryItem*> item,
		not_null<Window::SessionController*> controller) {
	const auto media = item->media();
	const auto document = media ? media->document() : nullptr;
	if (!document || document->isNull()) {
		return;
	}
	auto mime = document->mimeString();
	if (document->isVoiceMessage() || document->isVideoMessage()) {
		mime = document->isVoiceMessage() ? u"audio/ogg"_q : u"video/mp4"_q;
	} else if (document->isAnimation()) {
		mime = u"video/mp4"_q;
	}
	const auto options = OptionsForMime(mime, document->filename());
	if (options.empty()) {
		return;
	}
	const auto weak = base::make_weak(controller.get());
	const auto itemId = item->fullId();
	const auto convert = [=](Kind kind) {
		const auto save = [=](QString result) {
			const auto strong = weak.get();
			if (!strong) {
				return;
			}
			const auto name = QFileInfo(result).fileName();
			FileDialog::GetWritePath(
				strong->widget().get(),
				u"Save the converted file"_q,
				QString(),
				QDir(QStandardPaths::writableLocation(
					QStandardPaths::DownloadLocation)).filePath(name),
				[=](QString &&path) {
					if (path.isEmpty()) {
						return;
					}
					crl::async([=] {
						auto ok = false;
						if (QFileInfo(result) == QFileInfo(path)) {
							ok = true;
						} else {
							const auto temp = path + u".xogram-tmp"_q;
							QFile::remove(temp);
							if (QFile::copy(result, temp)) {
								QFile::remove(path);
								ok = QFile::rename(temp, path);
								if (!ok) {
									QFile::remove(temp);
								}
							}
						}
						crl::on_main([=] {
							if (const auto strong = weak.get()) {
								strong->showToast(ok
									? u"Saved: %1"_q.arg(QFileInfo(path).fileName())
									: u"Could not save the file."_q);
							}
						});
					});
				});
		};
		const auto run = [=](QString source) {
			if (const auto strong = weak.get()) {
				strong->showToast(u"Converting…"_q);
			}
			Run(kind, source, [=](QString result, QString error) {
				if (!error.isEmpty()) {
					if (const auto strong = weak.get()) {
						strong->showToast(error);
					}
					return;
				}
				save(result);
			});
		};
		const auto local = document->filepath(true);
		if (!local.isEmpty()) {
			run(local);
			return;
		}
		// Not downloaded yet: into a file of ours, then converted.
		auto name = QFileInfo(document->filename()).fileName();
		name.replace(QRegularExpression(u"[\\\\/:*?\"<>|\\x00-\\x1f]+"_q), u"_"_q);
		if (name.isEmpty() || name == u"."_q || name == u".."_q) {
			name = document->isVoiceMessage()
				? u"voice.ogg"_q
				: document->isVideoMessage()
				? u"video.mp4"_q
				: u"file"_q;
		}
		const auto path = QDir(OutputDir()).filePath(
			u"source-%1-%2"_q.arg(document->id).arg(name));
		QFile::remove(path);
		if (const auto strong = weak.get()) {
			strong->showToast(u"Downloading…"_q);
		}
		document->save(Data::FileOriginMessage(itemId), path);
		const auto lifetime = std::make_shared<rpl::lifetime>();
		const auto started = std::make_shared<bool>(false);
		const auto check = [=] {
			if (*started) {
				return;
			}
			const auto strong = weak.get();
			if (!strong) {
				*started = true;
				lifetime->destroy();
				return;
			}
			if (document->loading()) {
				return;
			}
			*started = true;
			lifetime->destroy();
			if (QFileInfo(path).size() == document->size) {
				run(path);
			} else {
				QFile::remove(path);
				strong->showToast(u"Could not download the file."_q);
			}
		};
		document->session().downloaderTaskFinished(
		) | rpl::on_next(check, *lifetime);
		controller->lifetime().add([=] {
			*started = true;
			lifetime->destroy();
		});
		crl::on_main(check);
	};
	auto submenu = std::make_unique<Ui::PopupMenu>(menu, menu->st());
	for (const auto &option : options) {
		const auto kind = option.kind;
		submenu->addAction(option.title, [=] { convert(kind); });
	}
	menu->addAction(u"Convert"_q, std::move(submenu), &st::menuIconReplace);
}

} // namespace Xogram::Convert
