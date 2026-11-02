// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_export.h"

#include "xogram/notes/notes_markdown.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QUrl>
#include <QtGui/QAbstractTextDocumentLayout>
#include <QtGui/QImageReader>
#include <QtGui/QPdfWriter>
#include <QtGui/QTextBlock>
#include <QtGui/QTextCursor>
#include <QtGui/QTextDocument>
#include <QtGui/QTextFragment>
#include <QtGui/QTextImageFormat>

namespace Xogram::Notes {
namespace {

constexpr auto kPageImageWidth = 480.; // points of an A4 page with margins
constexpr auto kHtmlImageWidth = 760.;

[[nodiscard]] QString FileUrl(const QString &path) {
	return QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded);
}

// Obsidian's syntax to the CommonMark that QTextDocument reads.
[[nodiscard]] QString Prepare(
		const QString &title,
		const QString &markdown,
		const ResolveFile &resolve) {
	static const auto embed = QRegularExpression(
		u"!\\[\\[([^\\]|#]+)(?:#[^\\]|]*)?(?:\\|([^\\]]*))?\\]\\]"_q);
	static const auto link = QRegularExpression(
		u"\\[\\[([^\\]|#]*)(#[^\\]|]*)?(?:\\|([^\\]]*))?\\]\\]"_q);
	static const auto highlight = QRegularExpression(u"==([^=\\n]+)=="_q);
	static const auto comment = QRegularExpression(u"%%.*?%%"_q);
	static const auto aligned = QRegularExpression(
		u"^\\s*<(?:p|div)[^>]*>(.*)</(?:p|div)>\\s*$|^\\s*<center>(.*)</center>\\s*$"_q,
		QRegularExpression::CaseInsensitiveOption);
	auto lines = markdown.split('\n');
	auto inCode = false;
	for (auto &line : lines) {
		const auto trimmed = line.trimmed();
		if (trimmed.startsWith(u"```"_q) || trimmed.startsWith(u"~~~"_q)) {
			inCode = !inCode;
			continue;
		} else if (inCode) {
			continue;
		}
		if (const auto m = aligned.match(line); m.hasMatch()) {
			line = m.captured(1).isEmpty() ? m.captured(2) : m.captured(1);
		}
		line.remove(comment);
		line.replace(highlight, u"**\\1**"_q);
		auto result = QString();
		auto position = 0;
		auto it = embed.globalMatch(line);
		while (it.hasNext()) {
			const auto m = it.next();
			result += line.mid(position, m.capturedStart() - position);
			position = m.capturedEnd();
			const auto target = m.captured(1).trimmed();
			const auto path = resolve ? resolve(target) : QString();
			const auto name = target.section('/', -1);
			if (path.isEmpty()) {
				result += name;
			} else if (IsImageName(path)) {
				result += u"![%1](%2)"_q.arg(name, FileUrl(path));
			} else {
				result += u"[%1](%2)"_q.arg(name, FileUrl(path));
			}
		}
		line = result + line.mid(position);
		auto linked = QString();
		position = 0;
		it = link.globalMatch(line);
		while (it.hasNext()) {
			const auto m = it.next();
			linked += line.mid(position, m.capturedStart() - position);
			position = m.capturedEnd();
			const auto alias = m.captured(3).trimmed();
			auto text = alias.isEmpty()
				? (m.captured(1).section('/', -1) + m.captured(2))
				: alias;
			if (text.startsWith('#')) {
				text = text.mid(1);
			}
			linked += u"*"_q + text.replace('#', u" › "_q) + u"*"_q;
		}
		line = linked + line.mid(position);
	}
	auto text = lines.join('\n');
	const auto first = text.trimmed().section('\n', 0, 0);
	if (!first.startsWith('#') && !title.isEmpty()) {
		text = u"# "_q + title + u"\n\n"_q + text;
	}
	return text;
}

[[nodiscard]] std::unique_ptr<QTextDocument> Build(
		const QString &title,
		const QString &markdown,
		const ResolveFile &resolve,
		double imageWidth) {
	auto result = std::make_unique<QTextDocument>();
	result->setMarkdown(
		Prepare(title, markdown, resolve),
		QTextDocument::MarkdownDialectGitHub);
	result->setMetaInformation(QTextDocument::DocumentTitle, title);
	auto font = result->defaultFont();
	font.setPointSizeF(11.);
	result->setDefaultFont(font);

	// Pictures load from their files and fit the page.
	for (auto block = result->begin(); block.isValid(); block = block.next()) {
		for (auto it = block.begin(); !it.atEnd(); ++it) {
			const auto fragment = it.fragment();
			if (!fragment.isValid()
				|| !fragment.charFormat().isImageFormat()) {
				continue;
			}
			auto format = fragment.charFormat().toImageFormat();
			const auto url = QUrl(format.name());
			auto image = QImageReader(url.toLocalFile()).read();
			if (image.isNull()) {
				continue;
			}
			result->addResource(QTextDocument::ImageResource, url, image);
			const auto width = std::min(double(image.width()), imageWidth);
			format.setWidth(width);
			format.setHeight(width * image.height() / image.width());
			auto cursor = QTextCursor(result.get());
			cursor.setPosition(fragment.position());
			cursor.setPosition(
				fragment.position() + fragment.length(),
				QTextCursor::KeepAnchor);
			cursor.setCharFormat(format);
		}
	}
	return result;
}

[[nodiscard]] QString MimeOf(const QString &path) {
	const auto extension = QFileInfo(path).suffix().toLower();
	if (extension == u"jpg"_q || extension == u"jpeg"_q) {
		return u"image/jpeg"_q;
	} else if (extension == u"gif"_q) {
		return u"image/gif"_q;
	} else if (extension == u"webp"_q) {
		return u"image/webp"_q;
	} else if (extension == u"bmp"_q) {
		return u"image/bmp"_q;
	}
	return u"image/png"_q;
}

} // namespace

bool ExportNoteHtml(
		const QString &path,
		const QString &title,
		const QString &markdown,
		const ResolveFile &resolve) {
	const auto document = Build(title, markdown, resolve, kHtmlImageWidth);
	auto html = document->toHtml();

	// One file: the pictures go inside as data.
	static const auto source = QRegularExpression(u"src=\"(file:[^\"]+)\""_q);
	auto result = QString();
	auto position = 0;
	auto it = source.globalMatch(html);
	while (it.hasNext()) {
		const auto m = it.next();
		result += html.mid(position, m.capturedStart() - position);
		position = m.capturedEnd();
		const auto file = QUrl(m.captured(1)).toLocalFile();
		auto input = QFile(file);
		if (input.open(QIODevice::ReadOnly)) {
			result += u"src=\"data:"_q
				+ MimeOf(file)
				+ u";base64,"_q
				+ QString::fromLatin1(input.readAll().toBase64())
				+ '"';
		} else {
			result += m.captured(0);
		}
	}
	result += html.mid(position);
	result.replace(
		u"<body style=\""_q,
		u"<body style=\"max-width: 820px; margin: 32px auto; "
			"padding: 0 16px; line-height: 1.5; "_q);

	auto file = QSaveFile(path);
	if (!file.open(QIODevice::WriteOnly)) {
		return false;
	}
	file.write(result.toUtf8());
	return file.commit();
}

bool ExportNotePdf(
		const QString &path,
		const QString &title,
		const QString &markdown,
		const ResolveFile &resolve) {
	const auto document = Build(title, markdown, resolve, kPageImageWidth);
	auto writer = QPdfWriter(path);
	writer.setTitle(title);
	writer.setCreator(u"xogram"_q);
	writer.setPageSize(QPageSize(QPageSize::A4));
	writer.setPageMargins(
		QMarginsF(18, 18, 18, 18),
		QPageLayout::Millimeter);
	document->print(&writer);
	return QFileInfo(path).size() > 0;
}

} // namespace Xogram::Notes
