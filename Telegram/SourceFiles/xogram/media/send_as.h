// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Ui {
struct PreparedList;
struct PreparedFile;
class Show;
} // namespace Ui

namespace Api {
struct SendAction;
} // namespace Api

namespace Main {
class Session;
} // namespace Main

namespace Xogram::SendAs {

// How an attached file goes: as it is, as a voice message or as a round
// video. Kept in Ui::PreparedFile::xogramSendAs.
enum class Mode {
	Default, // the defaults below decide, normally "as it is"
	Normal,
	Voice,
	Round,
};

struct Defaults {
	bool shortAudioAsVoice = false;
	bool shortVideoAsRound = false;
};
[[nodiscard]] const Defaults &CurrentDefaults();
void SetDefaults(Defaults defaults);
void ShowDefaultsBox(std::shared_ptr<Ui::Show> show);

[[nodiscard]] Mode ModeOf(const Ui::PreparedFile &file);
[[nodiscard]] Mode Resolve(const Ui::PreparedFile &file);
void SetMode(Ui::PreparedFile &file, Mode mode);
[[nodiscard]] bool CanBeVoice(const Ui::PreparedFile &file);
[[nodiscard]] bool CanBeRound(const Ui::PreparedFile &file);

// Takes the voice and round ones out of the list and sends them that way.
void Divert(
	not_null<Main::Session*> session,
	Ui::PreparedList &list,
	const Api::SendAction &action);

} // namespace Xogram::SendAs
