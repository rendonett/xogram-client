// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Ui {
class Show;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Xogram::WsBridge {

void ShowBox(not_null<Window::SessionController*> controller);
// Before login too; `stuck` says the connection does not come up.
void ShowBox(std::shared_ptr<Ui::Show> show, bool stuck = false);

} // namespace Xogram::WsBridge
