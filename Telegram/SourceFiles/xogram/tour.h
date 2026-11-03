// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Window {
class SessionController;
} // namespace Window

namespace Xogram::Tour {

// What xogram adds, each card opening its feature: once after the first
// login, then from the main menu.
void Show(not_null<Window::SessionController*> controller);
void MaybeShow(not_null<Window::SessionController*> controller);

} // namespace Xogram::Tour
