// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/media/send_as.h"

#include "api/api_common.h"
#include "api/api_media.h"
#include "apiwrap.h"
#include "data/data_types.h"
#include "main/main_session.h"
#include "media/media_video_encode.h"
#include "settings.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/vertical_list.h"
#include "ui/wrap/vertical_layout.h"
#include "xogram/ui/xogram_cards.h"
#include "styles/style_layers.h"

#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMimeDatabase>

namespace Xogram::SendAs {
namespace {

constexpr auto kShortLimit = crl::time(60 * 1000);
constexpr auto kRoundSide = 400;
constexpr auto kWaveformBars = 100;

[[nodiscard]] QString DefaultsPath() {
	return cWorkingDir() + u"xogram/send_as.json"_q;
}

struct State {
	Defaults defaults;
	bool loaded = false;
};

[[nodiscard]] State &S() {
	static auto result = State();
	if (!result.loaded) {
		result.loaded = true;
		auto file = QFile(DefaultsPath());
		if (file.open(QIODevice::ReadOnly)) {
			const auto object = QJsonDocument::fromJson(file.readAll()).object();
			result.defaults.shortAudioAsVoice
				= object.value(u"short_audio_as_voice"_q).toBool();
			result.defaults.shortVideoAsRound
				= object.value(u"short_video_as_round"_q).toBool();
		}
	}
	return result;
}

[[nodiscard]] crl::time DurationOf(const Ui::PreparedFile &file) {
	if (!file.information) {
		return -1;
	} else if (const auto song = std::get_if<Ui::PreparedFileInformation::Song>(
			&file.information->media)) {
		return song->duration;
	} else if (const auto video = std::get_if<Ui::PreparedFileInformation::Video>(
			&file.information->media)) {
		return video->duration;
	}
	return -1;
}

[[nodiscard]] VoiceWaveform Waveform(const QString &path) {
	const auto peaks = Media::Encode::ReadAudioPeaks(path, kWaveformBars);
	auto result = VoiceWaveform();
	const auto loudest = peaks.values.empty()
		? 0.f
		: *ranges::max_element(peaks.values);
	for (const auto value : peaks.values) {
		result.push_back(char(std::clamp(
			int(std::round((loudest > 0.f ? value / loudest : 0.f) * 31)),
			0,
			31)));
	}
	return result;
}

} // namespace

Mode Resolve(const Ui::PreparedFile &file) {
	const auto mode = ModeOf(file);
	if (mode != Mode::Default) {
		return mode;
	}
	const auto duration = DurationOf(file);
	const auto isShort = (duration > 0 && duration <= kShortLimit);
	const auto &defaults = CurrentDefaults();
	if (isShort && defaults.shortAudioAsVoice
		&& file.type == Ui::PreparedFile::Type::Music) {
		return Mode::Voice;
	} else if (isShort && defaults.shortVideoAsRound
		&& file.type == Ui::PreparedFile::Type::Video
		&& !file.isGifv()) {
		return Mode::Round;
	}
	return Mode::Normal;
}

const Defaults &CurrentDefaults() {
	return S().defaults;
}

void SetDefaults(Defaults defaults) {
	S().defaults = defaults;
	QDir().mkpath(cWorkingDir() + u"xogram"_q);
	auto file = QFile(DefaultsPath());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(QJsonObject{
			{ u"short_audio_as_voice"_q, defaults.shortAudioAsVoice },
			{ u"short_video_as_round"_q, defaults.shortVideoAsRound },
		}).toJson());
	}
}

Mode ModeOf(const Ui::PreparedFile &file) {
	return Mode(std::clamp(file.xogramSendAs, 0, 3));
}

void SetMode(Ui::PreparedFile &file, Mode mode) {
	file.xogramSendAs = int(mode);
}

bool CanBeVoice(const Ui::PreparedFile &file) {
	if (file.path.isEmpty()) {
		return false;
	}
	const auto mime = QMimeDatabase().mimeTypeForFile(file.path).name();
	return mime.startsWith(u"audio/"_q) || mime.startsWith(u"video/"_q);
}

bool CanBeRound(const Ui::PreparedFile &file) {
	return !file.path.isEmpty()
		&& QMimeDatabase().mimeTypeForFile(file.path).name().startsWith(
			u"video/"_q);
}

void Divert(
		not_null<Main::Session*> session,
		Ui::PreparedList &list,
		const Api::SendAction &action) {
	auto taken = std::vector<std::pair<QString, Mode>>();
	for (auto i = begin(list.files); i != end(list.files);) {
		const auto mode = Resolve(*i);
		if ((mode == Mode::Voice && CanBeVoice(*i))
			|| (mode == Mode::Round && CanBeRound(*i))) {
			taken.emplace_back(i->path, mode);
			i = list.files.erase(i);
		} else {
			++i;
		}
	}
	const auto weak = base::make_weak(session);
	for (const auto &[path, mode] : taken) {
		crl::async([=, action = action] {
			auto bytes = QByteArray();
			auto duration = crl::time();
			auto waveform = VoiceWaveform();
			if (mode == Mode::Voice) {
				const auto result = Media::Encode::RunAudio({
					.path = path,
					.format = Media::Encode::AudioJob::Format::Ogg,
					.voice = true,
				});
				bytes = result.bytes;
				duration = result.duration;
				waveform = Waveform(path);
			} else {
				const auto info = Media::Encode::ProbeSource(path);
				const auto display = info.display;
				const auto side = std::min(display.width(), display.height());
				auto source = Media::Encode::VideoSource{
					.path = path,
					.exactSize = QSize(kRoundSide, kRoundSide),
					.crop = QRect(
						(display.width() - side) / 2,
						(display.height() - side) / 2,
						side,
						side),
					.till = (info.duration > 0)
						? std::min(info.duration, kShortLimit)
						: kShortLimit,
				};
				const auto result = Media::Encode::Run(
					Media::Encode::Job{ .source = std::move(source) });
				bytes = result.bytes;
				duration = result.duration;
			}
			crl::on_main([=] {
				const auto strong = weak.get();
				if (!strong || bytes.isEmpty()) {
					return;
				}
				strong->api().sendVoiceMessage(
					bytes,
					waveform,
					duration,
					(mode == Mode::Round),
					Api::RoundVideoSource{},
					rpl::producer<HistoryTranscription>{},
					action);
			});
		});
	}
}

void ShowDefaultsBox(std::shared_ptr<Ui::Show> show) {
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Voice and round by default"_q));
		box->setWidth(st::boxWideWidth);
		const auto content = box->verticalLayout();
		const auto list = content->add(object_ptr<Cards::CardList>(content));
		const auto refresh = [=] {
			const auto &d = CurrentDefaults();
			list->setCards({
				Cards::Card{
					.id = u"voice"_q,
					.title = u"Short audio as a voice message"_q,
					.subtitle = u"up to a minute"_q,
					.description = u"Music and audio files up to a minute go "
						"as voice messages, with a waveform."_q,
					.toggle = d.shortAudioAsVoice,
				},
				Cards::Card{
					.id = u"round"_q,
					.title = u"Short video as a round video"_q,
					.subtitle = u"up to a minute"_q,
					.description = u"Videos up to a minute go as round video "
						"messages, cut to a square in the middle."_q,
					.toggle = d.shortVideoAsRound,
				},
			});
		};
		refresh();
		list->toggles() | rpl::on_next([=](std::pair<QString, bool> t) {
			auto d = CurrentDefaults();
			if (t.first == u"voice"_q) {
				d.shortAudioAsVoice = t.second;
			} else {
				d.shortVideoAsRound = t.second;
			}
			SetDefaults(d);
		}, list->lifetime());
		Ui::AddDividerText(
			content,
			rpl::single(u"Both are off from the start. Any file can still be "
				"sent another way: right click it in the attach window → "
				"Send as."_q));
		box->addButton(rpl::single(u"Done"_q), [=] { box->closeBox(); });
	}));
}

} // namespace Xogram::SendAs
