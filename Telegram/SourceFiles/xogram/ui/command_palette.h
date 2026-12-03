// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Window {
class SessionController;
} // namespace Window

namespace Xogram::UiTools {

// Global VS Code / Raycast-style Command Palette (Ctrl+Shift+P / Ctrl+K):
// instant fuzzy search over actions, presets, visual profiles, tools,
// Streamer Mode, tg-ws-proxy, Notes, and all 131+ installed plugins.
void ShowCommandPalette(not_null<Window::SessionController*> controller);

} // namespace Xogram::UiTools
