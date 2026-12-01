// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/media/audio_editor.h"

#include "media/audio/media_audio_track.h"
#include "media/media_video_encode.h"
#include "settings.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/vertical_list.h"
#include "ui/wrap/vertical_layout.h"
#include "xogram/ui/xogram_cards.h"
#include "styles/style_basic.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_xogram_cards.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>

namespace Xogram::Convert {
namespace {

constexpr auto kBars = 120;
constexpr auto kMinRange = crl::time(300);

[[nodiscard]] QString Time(crl::time ms) {
	const auto seconds = ms / 1000.;
	const auto minutes = int(seconds / 60);
	return u"%1:%2"_q.arg(minutes).arg(
		seconds - minutes * 60,
		4,
		'f',
		1,
		QChar('0'));
}

// The waveform with the part to keep between two handles.
class Wave final : public Ui::RpWidget {
public:
	explicit Wave(QWidget *parent) : RpWidget(parent) {
		setMouseTracking(true);
		style::PaletteChanged() | rpl::on_next([=] { update(); }, lifetime());
	}

	void setPeaks(Media::Encode::AudioPeaks peaks) {
		_peaks = std::move(peaks);
		const auto loudest = _peaks.values.empty()
			? 0.f
			: *ranges::max_element(_peaks.values);
		if (loudest > 0.f) {
			for (auto &value : _peaks.values) {
				value /= loudest;
			}
		}
		_from = 0;
		_till = _peaks.duration;
		update();
		_changes.fire({});
	}
	[[nodiscard]] crl::time from() const {
		return _from;
	}
	[[nodiscard]] crl::time till() const {
		return _till;
	}
	[[nodiscard]] crl::time duration() const {
		return _peaks.duration;
	}
	[[nodiscard]] rpl::producer<> changes() const {
		return _changes.events();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		return st::xoWaveMargin.top()
			+ st::xoWaveHeight
			+ st::xoWaveMargin.bottom();
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto r = area();
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver);
		p.drawRoundedRect(r, st::xoCardRadius, st::xoCardRadius);
		if (_peaks.values.empty() || !_peaks.duration) {
			p.setPen(st::windowSubTextFg);
			p.setFont(st::normalFont);
			p.drawText(r, Qt::AlignCenter, u"Reading the sound…"_q);
			return;
		}
		const auto count = int(_peaks.values.size());
		const auto step = r.width() / double(count);
		const auto left = xFor(_from);
		const auto right = xFor(_till);
		p.fillRect(QRectF(left, r.y(), right - left, r.height()), [&] {
			auto color = st::activeButtonBg->c;
			color.setAlphaF(0.12);
			return color;
		}());
		for (auto i = 0; i != count; ++i) {
			const auto x = r.x() + i * step + step / 2.;
			const auto height = std::max(
				double(r.height() - st::xoWaveHandle) * _peaks.values[i],
				2.);
			const auto inside = (x >= left && x <= right);
			p.setBrush(inside ? st::activeButtonBg->c : st::windowSubTextFg->c);
			p.drawRoundedRect(
				QRectF(
					x - st::xoWaveBar / 2.,
					r.center().y() - height / 2.,
					st::xoWaveBar,
					height),
				st::xoWaveBar / 2.,
				st::xoWaveBar / 2.);
		}
		for (const auto x : { left, right }) {
			p.setBrush(st::activeButtonBg);
			p.drawRoundedRect(
				QRectF(
					x - st::xoWaveHandle / 4.,
					r.y(),
					st::xoWaveHandle / 2.,
					r.height()),
				st::xoWaveHandle / 4.,
				st::xoWaveHandle / 4.);
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (!_peaks.duration) {
			return;
		}
		const auto x = e->pos().x();
		_dragging = (std::abs(x - xFor(_from)) <= std::abs(x - xFor(_till)))
			? Handle::From
			: Handle::Till;
		mouseMoveEvent(e);
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (!_peaks.duration) {
			return;
		}
		const auto x = e->pos().x();
		const auto near = std::min(
			std::abs(x - xFor(_from)),
			std::abs(x - xFor(_till)));
		setCursor((_dragging != Handle::None || near < st::xoWaveHandle)
			? style::cur_sizehor
			: style::cur_default);
		if (_dragging == Handle::None) {
			return;
		}
		const auto at = timeFor(x);
		const auto minRange = std::min(kMinRange, _peaks.duration);
		if (_dragging == Handle::From) {
			_from = std::clamp(at, crl::time(0), std::max(crl::time(0), _till - minRange));
		} else {
			_till = std::clamp(at, std::min(_from + minRange, _peaks.duration), _peaks.duration);
		}
		update();
		_changes.fire({});
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		_dragging = Handle::None;
	}

private:
	enum class Handle {
		None,
		From,
		Till,
	};

	[[nodiscard]] QRect area() const {
		return QRect(
			st::xoWaveMargin.left(),
			st::xoWaveMargin.top(),
			width() - st::xoWaveMargin.left() - st::xoWaveMargin.right(),
			st::xoWaveHeight);
	}
	[[nodiscard]] double xFor(crl::time ms) const {
		const auto r = area();
		return r.x() + r.width() * (_peaks.duration
			? (ms / double(_peaks.duration))
			: 0.);
	}
	[[nodiscard]] crl::time timeFor(int x) const {
		const auto r = area();
		const auto ratio = std::clamp(
			(x - r.x()) / double(std::max(r.width(), 1)),
			0.,
			1.);
		return crl::time(std::round(ratio * _peaks.duration));
	}

	Media::Encode::AudioPeaks _peaks;
	crl::time _from = 0;
	crl::time _till = 0;
	Handle _dragging = Handle::None;
	rpl::event_stream<> _changes;

};

} // namespace

void ShowAudioEditor(
		std::shared_ptr<Ui::Show> show,
		const QString &path,
		Fn<void(QString result)> done) {
	using Format = Media::Encode::AudioJob::Format;
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Cut and convert the sound"_q));
		box->setWidth(st::boxWideWidth);
		const auto content = box->verticalLayout();
		const auto wave = content->add(object_ptr<Wave>(content));
		const auto times = content->add(object_ptr<Cards::CardList>(content));
		times->setCompact(true);
		const auto refreshTimes = [=] {
			const auto from = wave->from();
			const auto till = wave->till();
			times->setCards({ Cards::Card{
				.id = u"range"_q,
				.title = wave->duration()
					? u"%1 — %2"_q.arg(Time(from), Time(till))
					: u"…"_q,
				.subtitle = wave->duration()
					? u"%1 s of %2 s · drag the handles to cut"_q.arg(
						QString::number((till - from) / 1000., 'f', 1),
						QString::number(wave->duration() / 1000., 'f', 1))
					: QFileInfo(path).fileName(),
				.preview = Cards::LetterTile(path, u"♪"_q, st::xoCardCompactAvatar),
			} });
		};
		refreshTimes();
		wave->changes() | rpl::on_next(refreshTimes, wave->lifetime());

		Ui::AddSubsectionTitle(content, rpl::single(u"Save as"_q));
		struct Choice {
			Format format;
			bool voice;
		};
		auto labels = std::vector<QString>{
			u"M4A (AAC)"_q,
			u"OGG (Opus)"_q,
			u"Voice-like, small"_q,
		};
		auto choices = std::vector<Choice>{
			{ Format::M4a, false },
			{ Format::Ogg, false },
			{ Format::Ogg, true },
		};
		if (Media::Encode::CanEncodeMp3()) {
			labels.insert(labels.begin() + 2, u"MP3"_q);
			choices.insert(choices.begin() + 2, { Format::Mp3, false });
		}
		const auto lower = path.toLower();
		const auto initial = lower.endsWith(u".ogg"_q) || lower.endsWith(u".opus"_q)
			? 1
			: (lower.endsWith(u".mp3"_q) && Media::Encode::CanEncodeMp3())
			? 2
			: 0;
		const auto chips = content->add(object_ptr<Cards::Chips>(
			content,
			std::move(labels),
			initial));
		Ui::AddSkip(content);

		const auto weak = base::make_weak(box.get());
		crl::async([=] {
			auto peaks = Media::Encode::ReadAudioPeaks(path, kBars);
			crl::on_main([=, peaks = std::move(peaks)]() mutable {
				if (const auto strong = weak.get()) {
					if (!peaks.duration) {
						strong->showToast(u"There is no sound in the file."_q);
					}
					wave->setPeaks(std::move(peaks));
				}
			});
		});

		const auto busy = std::make_shared<bool>(false);
		box->addButton(rpl::single(u"Apply"_q), [=] {
			if (*busy || !wave->duration()) {
				return;
			}
			*busy = true;
			const auto choice = choices[chips->chosen()];
			const auto from = wave->from();
			const auto till = (wave->till() >= wave->duration())
				? crl::time(0)
				: wave->till();
			box->showToast(u"Converting…"_q);
			crl::async([=] {
				const auto result = Media::Encode::RunAudio({
					.path = path,
					.format = choice.format,
					.voice = choice.voice,
					.from = from,
					.till = till,
				});
				auto saved = QString();
				if (!result.empty()) {
					const auto extension = (choice.format == Format::Ogg)
						? u"ogg"_q
						: (choice.format == Format::Mp3)
						? u"mp3"_q
						: u"m4a"_q;
					const auto dir = cWorkingDir() + u"xogram/tmp/convert"_q;
					QDir().mkpath(dir);
					auto target = QDir(dir).filePath(u"%1 (cut).%2"_q.arg(
						QFileInfo(path).completeBaseName(),
						extension));
					for (auto i = 2; QFile::exists(target); ++i) {
						target = QDir(dir).filePath(u"%1 (cut %2).%3"_q.arg(
							QFileInfo(path).completeBaseName())
							.arg(i)
							.arg(extension));
					}
					auto file = QFile(target);
					if (file.open(QIODevice::WriteOnly)
						&& file.write(result.bytes) == result.bytes.size()) {
						saved = target;
					} else {
						file.close();
						QFile::remove(target);
					}
				}
				crl::on_main([=] {
					*busy = false;
					const auto strong = weak.get();
					if (!strong) {
						if (!saved.isEmpty()) {
							QFile::remove(saved);
						}
						return;
					}
					if (saved.isEmpty()) {
						strong->showToast(u"Could not convert the sound."_q);
						return;
					}
					strong->closeBox();
					done(saved);
				});
			});
		});
		box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });

		// The chosen piece, cut and played, to hear where the handles are.
		const auto track = box->lifetime().make_state<
			std::unique_ptr<Media::Audio::Track>>();
		const auto preparing = std::make_shared<bool>(false);
		box->addLeftButton(rpl::single(u"Listen"_q), [=] {
			if (*track && (*track)->isActive()) {
				track->reset();
				return;
			} else if (*preparing || !wave->duration()) {
				return;
			}
			*preparing = true;
			const auto from = wave->from();
			const auto till = wave->till();
			crl::async([=] {
				const auto piece = Media::Encode::RunAudio({
					.path = path,
					.format = Format::Ogg,
					.voice = true,
					.from = from,
					.till = till,
				});
				crl::on_main([=] {
					*preparing = false;
					if (!weak.get() || piece.empty()) {
						return;
					}
					*track = Media::Audio::Current().createTrack();
					auto bytes = bytes::vector(piece.bytes.size());
					bytes::copy(bytes, bytes::make_span(piece.bytes));
					(*track)->fillFromData(std::move(bytes));
					(*track)->playOnce();
				});
			});
		});
	}));
}

} // namespace Xogram::Convert
