// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "xogram/appearance/appearance_settings.h"

namespace Window {
class SessionController;
} // namespace Window

namespace Xogram::Appearance {

void ShowCustomizerBox(
	not_null<Window::SessionController*> controller,
	ThreadKey initialThread = {},
	QString initialTitle = QString());

} // namespace Xogram::Appearance
