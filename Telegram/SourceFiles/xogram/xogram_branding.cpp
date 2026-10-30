// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/xogram_branding.h"

namespace Xogram {
namespace {

// Strings that name the app itself; credits to AyuGram are left as is.
const auto kAppNameKeys = base::flat_set<QString>{
	u"ayu_AyuPreferences"_q,
	u"ayu_KeepAliveService"_q,
	u"ayu_ResetSettingsConfirmation"_q,
	u"ayu_ExportDataTitle"_q,
	u"ayu_ImportDataTitle"_q,
	u"ayu_AyuAttachments"_q,
	u"ayu_AyuDatabase"_q,
	u"ayu_FirstLaunchAlert"_q,
	u"ayu_IntroAbout"_q,
	u"ayu_UpdateAyuGram"_q,
};

} // namespace

QString RebrandLangValue(const QString &key, QString value) {
	if (!kAppNameKeys.contains(key)) {
		return value;
	}
	value = value
		.replace(u"AyuGram Desktop"_q, u"xogram"_q)
		.replace(u"AyuGram"_q, u"xogram"_q);
	if (key == u"ayu_AyuPreferences"_q && value.startsWith(u"xogram "_q)) {
		value = u"xogram "_q + value.mid(7, 1).toLower() + value.mid(8);
	}
	return value;
}

} // namespace Xogram
