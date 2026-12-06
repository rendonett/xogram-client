// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/xogram_branding.h"

namespace Xogram {

QString RebrandLangValue(const QString &key, QString value) {
	// Keep explicit fork/author credit lines intact while rebranding all app UI strings.
	if (value.contains(u"Radolyn"_q, Qt::CaseInsensitive)
		|| value.contains(u"Based on"_q, Qt::CaseInsensitive)
		|| value.contains(u"fork"_q, Qt::CaseInsensitive)) {
		return value;
	}
	if (value.contains(u"AyuGram"_q, Qt::CaseInsensitive)) {
		value = value
			.replace(u"AyuGram Desktop"_q, u"xogram"_q)
			.replace(u"AyuGram"_q, u"xogram"_q);
	}
	if (key == u"ayu_AyuPreferences"_q && value.startsWith(u"xogram "_q)) {
		value = u"xogram "_q + value.mid(7, 1).toLower() + value.mid(8);
	}
	return value;
}

} // namespace Xogram
