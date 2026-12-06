// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <memory>

namespace Ui {
class Show;
} // namespace Ui

namespace Xogram::VoiceMod {

// Shows the in-Telegram "VoiceMod & Round Masks" modal box
// (tab 0 = VoiceMod, tab 1 = Round Video Masks).
void ShowBox(std::shared_ptr<Ui::Show> show, int initialTab = 0);

// Backward-compatible alias calling ShowBox().
void OpenStudio(std::shared_ptr<Ui::Show> show = nullptr, int initialTab = 0);

} // namespace Xogram::VoiceMod
