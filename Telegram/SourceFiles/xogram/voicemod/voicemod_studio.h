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

// Opens the standalone "xogram VoiceMod & Round Masks Studio" window
// (tab 0 = VoiceMod DSP Studio, tab 1 = Round Video FX & TikTok-style Masks).
void OpenStudio(std::shared_ptr<Ui::Show> show = nullptr, int initialTab = 0);

} // namespace Xogram::VoiceMod
