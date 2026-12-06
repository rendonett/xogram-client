// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <functional>

class QWidget;

namespace Data {
class Thread;
} // namespace Data

namespace Xogram::UiTools {

// Opens a sleek dark recipient/chat picker QDialog parented directly to `parentWindow`
// (so on tiling compositors like niri it stays inside xogram Canvas / xogram Motion
// instead of spawning behind in the main Telegram window!).
void PickRecipientInWindow(
	QWidget *parentWindow,
	const QString &title,
	Fn<void(not_null<Data::Thread*>)> onChosen);

} // namespace Xogram::UiTools
