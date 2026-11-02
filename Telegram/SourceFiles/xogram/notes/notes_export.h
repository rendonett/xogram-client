// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Xogram::Notes {

// `resolve` finds the file of an ![[embed]] (absolute path or empty).
using ResolveFile = Fn<QString(const QString &target)>;

// A page on its own: pictures inside the file, [[links]] as text.
bool ExportNoteHtml(
	const QString &path,
	const QString &title,
	const QString &markdown,
	const ResolveFile &resolve);

// An A4 document with the pictures fitted to the page.
bool ExportNotePdf(
	const QString &path,
	const QString &title,
	const QString &markdown,
	const ResolveFile &resolve);

} // namespace Xogram::Notes
