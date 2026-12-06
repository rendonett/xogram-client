// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/voicemod/voicemod_engine.h"

#include "core/application.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#include <QtCore/QBuffer>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QRadialGradient>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

namespace Xogram::VoiceMod {
namespace {

constexpr double kPi = 3.14159265358979323846;

[[nodiscard]] QString ConfigDir() {
	const auto dir = cWorkingDir() + u"xogram/voicemod"_q;
	QDir().mkpath(dir);
	return dir;
}

[[nodiscard]] QString ConfigPath() {
	return ConfigDir() + u"/settings.json"_q;
}

[[nodiscard]] QString MasksAssetDir() {
	const auto dir = ConfigDir() + u"/masks"_q;
	QDir().mkpath(dir);
	return dir;
}

[[nodiscard]] QJsonObject SerializeVoice(const VoicePreset &p) {
	QJsonObject o;
	o[u"id"_q] = p.id;
	o[u"name"_q] = p.name;
	o[u"category"_q] = p.category;
	o[u"pitchSemitones"_q] = p.pitchSemitones;
	o[u"formantShift"_q] = p.formantShift;
	o[u"ringModHz"_q] = p.ringModHz;
	o[u"radioBandpass"_q] = p.radioBandpass;
	o[u"driveDistortion"_q] = p.driveDistortion;
	o[u"reverbMix"_q] = p.reverbMix;
	o[u"echoDelayMs"_q] = p.echoDelayMs;
	o[u"echoFeedback"_q] = p.echoFeedback;
	o[u"bassBoost"_q] = p.bassBoost;
	o[u"bitcrushBits"_q] = p.bitcrushBits;
	o[u"vibratoDepth"_q] = p.vibratoDepth;
	o[u"spatial8D"_q] = p.spatial8D;
	return o;
}

[[nodiscard]] VoicePreset DeserializeVoice(const QJsonObject &o) {
	VoicePreset p;
	p.id = o[u"id"_q].toString();
	p.name = o[u"name"_q].toString(u"Custom Voice"_q);
	p.category = o[u"category"_q].toString(u"Custom"_q);
	p.pitchSemitones = std::clamp(o[u"pitchSemitones"_q].toDouble(0.0), -12.0, 12.0);
	p.formantShift = std::clamp(o[u"formantShift"_q].toInt(0), -100, 100);
	p.ringModHz = std::clamp(o[u"ringModHz"_q].toInt(0), 0, 320);
	p.radioBandpass = std::clamp(o[u"radioBandpass"_q].toInt(0), 0, 100);
	p.driveDistortion = std::clamp(o[u"driveDistortion"_q].toInt(0), 0, 100);
	p.reverbMix = std::clamp(o[u"reverbMix"_q].toInt(0), 0, 100);
	p.echoDelayMs = std::clamp(o[u"echoDelayMs"_q].toInt(0), 0, 450);
	p.echoFeedback = std::clamp(o[u"echoFeedback"_q].toInt(35), 0, 75);
	p.bassBoost = std::clamp(o[u"bassBoost"_q].toInt(0), 0, 100);
	p.bitcrushBits = std::clamp(o[u"bitcrushBits"_q].toInt(0), 0, 12);
	p.vibratoDepth = std::clamp(o[u"vibratoDepth"_q].toInt(0), 0, 100);
	p.spatial8D = o[u"spatial8D"_q].toBool(false);
	return p;
}

[[nodiscard]] QJsonObject SerializeMask(const RoundMaskPreset &m, bool embedPng = false) {
	QJsonObject o;
	o[u"id"_q] = m.id;
	o[u"name"_q] = m.name;
	o[u"author"_q] = m.author;
	o[u"filter"_q] = int(m.filter);
	o[u"filterIntensity"_q] = m.filterIntensity;
	o[u"overlay"_q] = int(m.overlay);
	o[u"customImagePath"_q] = m.customImagePath;
	o[u"trackFace"_q] = m.trackFace;
	o[u"offsetX"_q] = m.offsetX;
	o[u"offsetY"_q] = m.offsetY;
	o[u"scalePct"_q] = m.scalePct;
	o[u"rotateDeg"_q] = m.rotateDeg;
	o[u"opacityPct"_q] = m.opacityPct;
	if (embedPng && m.overlay == RoundMaskOverlay::CustomImage) {
		QImage img = m.cachedImage;
		if (img.isNull() && !m.customImagePath.isEmpty()) {
			img.load(m.customImagePath);
		}
		if (!img.isNull()) {
			QByteArray png;
			QBuffer buf(&png);
			buf.open(QIODevice::WriteOnly);
			img.save(&buf, "PNG");
			o[u"embeddedPngBase64"_q] = QString::fromLatin1(png.toBase64());
		}
	}
	return o;
}

[[nodiscard]] RoundMaskPreset DeserializeMask(const QJsonObject &o) {
	RoundMaskPreset m;
	m.id = o[u"id"_q].toString();
	m.name = o[u"name"_q].toString(u"Custom Mask"_q);
	m.author = o[u"author"_q].toString(u"user"_q);
	m.filter = RoundFilterKind(std::clamp(o[u"filter"_q].toInt(0), 0, 11));
	m.filterIntensity = std::clamp(o[u"filterIntensity"_q].toInt(85), 0, 100);
	m.overlay = RoundMaskOverlay(std::clamp(o[u"overlay"_q].toInt(0), 0, 10));
	m.customImagePath = o[u"customImagePath"_q].toString();
	m.trackFace = o[u"trackFace"_q].toBool(true);
	m.offsetX = std::clamp(o[u"offsetX"_q].toDouble(0.0), -60.0, 60.0);
	m.offsetY = std::clamp(o[u"offsetY"_q].toDouble(0.0), -60.0, 60.0);
	m.scalePct = std::clamp(o[u"scalePct"_q].toDouble(100.0), 25.0, 220.0);
	m.rotateDeg = std::clamp(o[u"rotateDeg"_q].toDouble(0.0), -45.0, 45.0);
	m.opacityPct = std::clamp(o[u"opacityPct"_q].toInt(100), 10, 100);
	if (o.contains(u"embeddedPngBase64"_q)) {
		const auto raw = QByteArray::fromBase64(o[u"embeddedPngBase64"_q].toString().toLatin1());
		QImage img;
		if (img.loadFromData(raw, "PNG")) {
			const auto file = MasksAssetDir() + u"/mask_%1.png"_q.arg(QDateTime::currentMSecsSinceEpoch());
			img.save(file, "PNG");
			m.customImagePath = file;
			m.cachedImage = img.convertToFormat(QImage::Format_RGBA8888);
		}
	} else if (!m.customImagePath.isEmpty() && QFileInfo::exists(m.customImagePath)) {
		QImage img(m.customImagePath);
		if (!img.isNull()) {
			m.cachedImage = img.convertToFormat(QImage::Format_RGBA8888);
		}
	}
	return m;
}

struct VoiceTimelineSeg {
	qint64 startMs = 0;
	bool enabled = false;
	VoicePreset preset;
};

struct State {
	VoiceModSettings settings;
	bool loaded = false;
	std::mutex faceMutex;
	double faceCx = 0.5;
	double faceCy = 0.44;
	double faceScale = 1.0;
	std::mutex timelineMutex;
	std::vector<VoiceTimelineSeg> timeline;
};

State &S() {
	static State s;
	return s;
}

void EnsureLoaded() {
	auto &st = S();
	if (st.loaded) return;
	st.loaded = true;
	st.settings.activeVoice = BuiltInVoicePresets().front();
	st.settings.activeMask = BuiltInMaskPresets().front();

	QFile f(ConfigPath());
	if (!f.open(QIODevice::ReadOnly)) return;
	const auto doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isObject()) return;
	const auto o = doc.object();
	st.settings.voiceEnabled = o[u"voiceEnabled"_q].toBool(false);
	st.settings.liveSegmentToggle = o[u"liveSegmentToggle"_q].toBool(true);
	st.settings.activeVoicePresetId = o[u"activeVoicePresetId"_q].toString(u"off"_q);
	if (o.contains(u"activeVoice"_q)) {
		st.settings.activeVoice = DeserializeVoice(o[u"activeVoice"_q].toObject());
	}
	for (const auto &v : o[u"customVoicePresets"_q].toArray()) {
		auto vp = DeserializeVoice(v.toObject());
		if (!vp.id.isEmpty()) st.settings.customVoicePresets.push_back(std::move(vp));
	}
	st.settings.customSamplePath = o[u"customSamplePath"_q].toString();

	st.settings.roundEnabled = o[u"roundEnabled"_q].toBool(false);
	st.settings.activeMaskPresetId = o[u"activeMaskPresetId"_q].toString(u"none"_q);
	if (o.contains(u"activeMask"_q)) {
		st.settings.activeMask = DeserializeMask(o[u"activeMask"_q].toObject());
	}
	for (const auto &v : o[u"customMaskPresets"_q].toArray()) {
		auto mp = DeserializeMask(v.toObject());
		if (!mp.id.isEmpty()) st.settings.customMaskPresets.push_back(std::move(mp));
	}
	st.settings.customPreviewPhotoPath = o[u"customPreviewPhotoPath"_q].toString();
}

// ============================================================================
// Pure C++ Granular Overlap-Add Pitch Shifter (preserves speech duration!)
// ============================================================================
void PitchShiftMono(std::vector<float> &pcm, int sampleRate, double semitones) {
	if (pcm.size() < 512 || std::abs(semitones) < 0.05) return;
	const double ratio = std::pow(2.0, std::clamp(semitones, -12.0, 12.0) / 12.0);
	const int grainLen = std::clamp(int(sampleRate * 0.036), 512, 2048); // ~36ms vocal grain
	const int hopOut = grainLen / 4;
	const size_t n = pcm.size();

	std::vector<float> win(grainLen);
	for (int i = 0; i < grainLen; ++i) {
		win[i] = 0.5f * (1.0f - std::cos(float(2.0 * kPi * i / double(grainLen - 1))));
	}

	std::vector<float> out(n, 0.0f);
	std::vector<float> norm(n, 0.0f);

	for (size_t outPos = 0; outPos + size_t(grainLen) < n; outPos += size_t(hopOut)) {
		const double inBase = double(outPos);
		for (int i = 0; i < grainLen; ++i) {
			const double srcIdx = inBase + double(i) * ratio;
			const size_t i0 = size_t(std::clamp(int64_t(std::floor(srcIdx)), int64_t(0), int64_t(n - 2)));
			const float frac = float(srcIdx - double(i0));
			const float sample = pcm[i0] * (1.0f - frac) + pcm[i0 + 1] * frac;
			const float w = win[i];
			out[outPos + i] += sample * w;
			norm[outPos + i] += w;
		}
	}
	for (size_t i = 0; i < n; ++i) {
		pcm[i] = (norm[i] > 1e-4f) ? (out[i] / norm[i]) : pcm[i];
	}
}

// Synthesized vocal formant demo phrase (2.2s @ 44.1kHz) so users can audition
// ANY VoiceMod preset immediately out of the box without recording first!
[[nodiscard]] std::vector<float> SynthesizeVocalDemoMono(int sampleRate) {
	const int total = int(sampleRate * 2.2);
	std::vector<float> out(total, 0.0f);

	struct Syllable {
		double t0, t1;
		double f0Start, f0End;
		double f1, f2, f3; // vowel formants
	};
	const Syllable syls[] = {
		{ 0.08, 0.42, 135.0, 152.0, 720.0, 1220.0, 2500.0 }, // "Ah"
		{ 0.48, 0.85, 150.0, 132.0, 480.0,  920.0, 2400.0 }, // "Oh"
		{ 0.94, 1.32, 140.0, 168.0, 320.0, 2150.0, 2900.0 }, // "Ee"
		{ 1.40, 2.02, 162.0, 118.0, 560.0, 1450.0, 2550.0 }, // "Eh-oo"
	};

	double phase0 = 0.0, p1 = 0.0, p2 = 0.0, p3 = 0.0;
	for (int i = 0; i < total; ++i) {
		const double t = double(i) / double(sampleRate);
		float s = 0.0f;
		for (const auto &sy : syls) {
			if (t < sy.t0 || t > sy.t1) continue;
			const double u = (t - sy.t0) / (sy.t1 - sy.t0);
			const double env = std::sin(kPi * std::pow(u, 0.75));
			const double f0 = sy.f0Start + (sy.f0End - sy.f0Start) * u + 2.5 * std::sin(2.0 * kPi * 5.2 * t);
			phase0 += 2.0 * kPi * f0 / double(sampleRate);
			p1 += 2.0 * kPi * sy.f1 / double(sampleRate);
			p2 += 2.0 * kPi * sy.f2 / double(sampleRate);
			p3 += 2.0 * kPi * sy.f3 / double(sampleRate);

			// Glottal-like pulse modulated by 3 vowel formant resonances
			const double glottal = 0.55 * std::sin(phase0)
				+ 0.30 * std::sin(2.0 * phase0)
				+ 0.15 * std::sin(3.0 * phase0);
			const double formants = 0.50 * std::sin(p1) * (0.6 + 0.4 * std::sin(phase0))
				+ 0.28 * std::sin(p2) * (0.5 + 0.5 * std::sin(phase0))
				+ 0.12 * std::sin(p3) * (0.5 + 0.5 * std::sin(phase0));
			s = float((0.45 * glottal + 0.55 * formants) * env * 0.55);
			break;
		}
		out[i] = s;
	}
	return out;
}

// ============================================================================
// Memory AVIO Helpers for In-Process OGG/Opus Decode & Encode
// ============================================================================
struct MemReadIo {
	const uint8_t *data = nullptr;
	size_t size = 0;
	size_t pos = 0;
};

int ReadMem(void *opaque, uint8_t *buf, int bufSize) {
	auto *io = static_cast<MemReadIo*>(opaque);
	if (!io || io->pos >= io->size) return AVERROR_EOF;
	const size_t n = std::min<size_t>(io->size - io->pos, size_t(std::max(0, bufSize)));
	std::memcpy(buf, io->data + io->pos, n);
	io->pos += n;
	return int(n);
}

int64_t SeekMem(void *opaque, int64_t offset, int whence) {
	auto *io = static_cast<MemReadIo*>(opaque);
	if (!io) return -1;
	if (whence == AVSEEK_SIZE) return int64_t(io->size);
	int64_t next = (whence == SEEK_SET) ? offset : (whence == SEEK_CUR) ? (int64_t(io->pos) + offset) : (int64_t(io->size) + offset);
	if (next < 0 || size_t(next) > io->size) return -1;
	io->pos = size_t(next);
	return next;
}

struct MemWriteIo {
	QByteArray out;
	int64_t pos = 0;
};

int WriteMem(void *opaque, const uint8_t *buf, int bufSize) {
	auto *io = static_cast<MemWriteIo*>(opaque);
	if (!io || bufSize <= 0) return 0;
	if (io->pos + bufSize > io->out.size()) {
		io->out.resize(int(io->pos + bufSize));
	}
	std::memcpy(io->out.data() + io->pos, buf, size_t(bufSize));
	io->pos += bufSize;
	return bufSize;
}

int64_t SeekWriteMem(void *opaque, int64_t offset, int whence) {
	auto *io = static_cast<MemWriteIo*>(opaque);
	if (!io) return -1;
	if (whence == AVSEEK_SIZE) return io->out.size();
	int64_t next = (whence == SEEK_SET) ? offset : (whence == SEEK_CUR) ? (io->pos + offset) : (io->out.size() + offset);
	if (next < 0) return -1;
	io->pos = next;
	return next;
}

[[nodiscard]] bool DecodeAudioToMonoRate(
		AVFormatContext *fmt,
		int targetRate,
		std::vector<float> &pcmOut) {
	if (avformat_find_stream_info(fmt, nullptr) < 0) return false;
	const AVCodec *codec = nullptr;
	const int idx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
	if (idx < 0 || !codec) return false;
	AVCodecContext *dec = avcodec_alloc_context3(codec);
	if (!dec || avcodec_parameters_to_context(dec, fmt->streams[idx]->codecpar) < 0 || avcodec_open2(dec, codec, nullptr) < 0) {
		if (dec) avcodec_free_context(&dec);
		return false;
	}
	SwrContext *swr = nullptr;
	AVChannelLayout outL, inL;
	av_channel_layout_default(&outL, 1);
	if (dec->ch_layout.nb_channels > 0) av_channel_layout_copy(&inL, &dec->ch_layout);
	else av_channel_layout_default(&inL, 1);

	const int inRate = dec->sample_rate > 0 ? dec->sample_rate : 48000;
	if (swr_alloc_set_opts2(&swr, &outL, AV_SAMPLE_FMT_FLT, targetRate, &inL, dec->sample_fmt, inRate, 0, nullptr) == 0
		&& swr && swr_init(swr) == 0) {
		AVPacket *pkt = av_packet_alloc();
		AVFrame *frame = av_frame_alloc();
		auto drain = [&] {
			while (avcodec_receive_frame(dec, frame) == 0) {
				const int maxOut = int(av_rescale_rnd(swr_get_delay(swr, inRate) + frame->nb_samples, targetRate, inRate, AV_ROUND_UP)) + 16;
				const size_t old = pcmOut.size();
				pcmOut.resize(old + size_t(maxOut));
				uint8_t *dst = reinterpret_cast<uint8_t*>(pcmOut.data() + old);
				const int got = swr_convert(swr, &dst, maxOut, const_cast<const uint8_t**>(frame->extended_data), frame->nb_samples);
				pcmOut.resize(old + size_t(std::max(0, got)));
			}
		};
		while (av_read_frame(fmt, pkt) >= 0) {
			if (pkt->stream_index == idx && avcodec_send_packet(dec, pkt) == 0) drain();
			av_packet_unref(pkt);
		}
		avcodec_send_packet(dec, nullptr);
		drain();
		av_frame_free(&frame);
		av_packet_free(&pkt);
	}
	av_channel_layout_uninit(&outL);
	av_channel_layout_uninit(&inL);
	if (swr) swr_free(&swr);
	avcodec_free_context(&dec);
	return !pcmOut.empty();
}

[[nodiscard]] bool DecodeBytesToMonoRate(const QByteArray &bytes, int rate, std::vector<float> &out) {
	if (bytes.isEmpty()) return false;
	auto *buf = static_cast<uint8_t*>(av_malloc(32768));
	if (!buf) return false;
	MemReadIo io{ reinterpret_cast<const uint8_t*>(bytes.constData()), size_t(bytes.size()), 0 };
	AVIOContext *avio = avio_alloc_context(buf, 32768, 0, &io, &ReadMem, nullptr, &SeekMem);
	if (!avio) { av_free(buf); return false; }
	AVFormatContext *fmt = avformat_alloc_context();
	fmt->pb = avio;
	fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
	bool ok = false;
	if (avformat_open_input(&fmt, nullptr, nullptr, nullptr) == 0) {
		ok = DecodeAudioToMonoRate(fmt, rate, out);
		avformat_close_input(&fmt);
	} else {
		avformat_free_context(fmt);
	}
	av_freep(&avio->buffer);
	avio_context_free(&avio);
	return ok;
}

[[nodiscard]] bool DecodeFileToMonoRate(const QString &path, int rate, std::vector<float> &out) {
	AVFormatContext *fmt = nullptr;
	const auto utf8 = path.toUtf8();
	if (avformat_open_input(&fmt, utf8.constData(), nullptr, nullptr) != 0) return false;
	const bool ok = DecodeAudioToMonoRate(fmt, rate, out);
	avformat_close_input(&fmt);
	return ok;
}

[[nodiscard]] QByteArray EncodeMono48kToOggOpus(const std::vector<float> &pcm48k) {
	if (pcm48k.empty()) return {};
	const AVCodec *enc = avcodec_find_encoder_by_name("libopus");
	if (!enc) enc = avcodec_find_encoder(AV_CODEC_ID_OPUS);
	if (!enc) return {};

	AVFormatContext *ofmt = nullptr;
	if (avformat_alloc_output_context2(&ofmt, nullptr, "ogg", nullptr) < 0 || !ofmt) return {};

	auto *avioBuf = static_cast<uint8_t*>(av_malloc(32768));
	if (!avioBuf) { avformat_free_context(ofmt); return {}; }
	MemWriteIo wio;
	AVIOContext *avio = avio_alloc_context(avioBuf, 32768, 1, &wio, nullptr, &WriteMem, &SeekWriteMem);
	if (!avio) { av_free(avioBuf); avformat_free_context(ofmt); return {}; }
	ofmt->pb = avio;
	ofmt->flags |= AVFMT_FLAG_CUSTOM_IO;

	AVStream *st = avformat_new_stream(ofmt, enc);
	AVCodecContext *ctx = avcodec_alloc_context3(enc);
	ctx->sample_rate = 48000;
	av_channel_layout_default(&ctx->ch_layout, 1);
	ctx->sample_fmt = AV_SAMPLE_FMT_FLT;
	ctx->bit_rate = 32000;
	ctx->time_base = AVRational{ 1, 48000 };
	if (ofmt->oformat->flags & AVFMT_GLOBALHEADER) ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
	av_opt_set(ctx->priv_data, "application", "voip", 0);

	bool ok = (avcodec_open2(ctx, enc, nullptr) == 0)
		&& (avcodec_parameters_from_context(st->codecpar, ctx) >= 0)
		&& (avformat_write_header(ofmt, nullptr) >= 0);

	if (ok) {
		const int frameSize = ctx->frame_size > 0 ? ctx->frame_size : 960;
		AVFrame *frame = av_frame_alloc();
		frame->nb_samples = frameSize;
		frame->format = ctx->sample_fmt;
		frame->sample_rate = 48000;
		av_channel_layout_copy(&frame->ch_layout, &ctx->ch_layout);
		av_frame_get_buffer(frame, 0);
		AVPacket *pkt = av_packet_alloc();

		auto flushPkts = [&] {
			while (avcodec_receive_packet(ctx, pkt) == 0) {
				av_packet_rescale_ts(pkt, ctx->time_base, st->time_base);
				pkt->stream_index = st->index;
				av_interleaved_write_frame(ofmt, pkt);
				av_packet_unref(pkt);
			}
		};

		int64_t pts = 0;
		for (size_t off = 0; off < pcm48k.size(); off += size_t(frameSize)) {
			av_frame_make_writable(frame);
			const size_t n = std::min<size_t>(size_t(frameSize), pcm48k.size() - off);
			auto *dst = reinterpret_cast<float*>(frame->data[0]);
			std::memcpy(dst, pcm48k.data() + off, n * sizeof(float));
			if (n < size_t(frameSize)) {
				std::memset(dst + n, 0, (size_t(frameSize) - n) * sizeof(float));
			}
			frame->pts = pts;
			pts += frameSize;
			if (avcodec_send_frame(ctx, frame) == 0) flushPkts();
		}
		avcodec_send_frame(ctx, nullptr);
		flushPkts();
		av_write_trailer(ofmt);
		av_packet_free(&pkt);
		av_frame_free(&frame);
	}

	avcodec_free_context(&ctx);
	av_freep(&avio->buffer);
	avio_context_free(&avio);
	ofmt->pb = nullptr;
	avformat_free_context(ofmt);
	return ok ? wio.out : QByteArray();
}

// ============================================================================
// Fast Skin-Cluster Face Centroid Estimator (smooth EMA head tracking, <0.6ms!)
// ============================================================================
struct HeadAnchor {
	double cx = 0.50; // normalized 0..1
	double cy = 0.44;
	double scale = 1.0;
};

[[nodiscard]] HeadAnchor EstimateHeadAnchor(const QImage &frame, bool trackFace) {
	HeadAnchor out;
	if (!trackFace || frame.isNull()) return out;

	const QImage small = frame.scaled(64, 64, Qt::IgnoreAspectRatio, Qt::FastTransformation)
		.convertToFormat(QImage::Format_RGBA8888);
	double sumX = 0.0, sumY = 0.0, count = 0.0;
	int minX = 64, maxX = 0, minY = 64, maxY = 0;
	for (int y = 6; y < 58; ++y) {
		const uchar *row = small.constScanLine(y);
		for (int x = 6; x < 58; ++x) {
			const int r = row[x * 4];
			const int g = row[x * 4 + 1];
			const int b = row[x * 4 + 2];
			// YCbCr skin-tone heuristic (works across wide lighting & skin tones)
			const double cb = 128.0 - 0.168736 * r - 0.331264 * g + 0.5 * b;
			const double cr = 128.0 + 0.5 * r - 0.418688 * g - 0.081312 * b;
			const double yy = 0.299 * r + 0.587 * g + 0.114 * b;
			if (yy > 55.0 && cb >= 77.0 && cb <= 127.0 && cr >= 133.0 && cr <= 175.0) {
				sumX += x;
				sumY += y;
				count += 1.0;
				minX = std::min(minX, x); maxX = std::max(maxX, x);
				minY = std::min(minY, y); maxY = std::max(maxY, y);
			}
		}
	}
	auto &st = S();
	std::lock_guard<std::mutex> lock(st.faceMutex);
	if (count >= 45.0) {
		const double rawCx = std::clamp((sumX / count) / 64.0, 0.22, 0.78);
		const double rawCy = std::clamp((sumY / count) / 64.0, 0.22, 0.72);
		const double boxW = double(std::max(10, maxX - minX)) / 64.0;
		const double rawScale = std::clamp(boxW / 0.36, 0.65, 1.55);
		// Smooth EMA so masks glide naturally with zero jitter
		st.faceCx = st.faceCx * 0.72 + rawCx * 0.28;
		st.faceCy = st.faceCy * 0.72 + rawCy * 0.28;
		st.faceScale = st.faceScale * 0.78 + rawScale * 0.22;
	}
	out.cx = st.faceCx;
	out.cy = st.faceCy;
	out.scale = st.faceScale;
	return out;
}

void ApplyRoundVideoFilter(QImage &img, RoundFilterKind kind, int intensityPct, int frameIndex) {
	if (kind == RoundFilterKind::None || intensityPct <= 0 || img.isNull()) return;
	const float mix = std::clamp(intensityPct / 100.0f, 0.0f, 1.0f);
	const int w = img.width();
	const int h = img.height();

	if (kind == RoundFilterKind::Pixel8Bit) {
		const int px = std::max(4, int(std::round(std::min(w, h) / (46.0 - 26.0 * mix))));
		const QImage tiny = img.scaled(std::max(8, w / px), std::max(8, h / px), Qt::IgnoreAspectRatio, Qt::FastTransformation);
		img = tiny.scaled(w, h, Qt::IgnoreAspectRatio, Qt::FastTransformation);
		return;
	}

	QImage origCopy;
	if (kind == RoundFilterKind::GlitchRgb || kind == RoundFilterKind::VhsRetro) {
		origCopy = img.copy();
	}

	for (int y = 0; y < h; ++y) {
		uchar *row = img.scanLine(y);
		const uchar *srcRow = origCopy.isNull() ? nullptr : origCopy.constScanLine(y);
		const int glitchShift = (kind == RoundFilterKind::GlitchRgb)
			? int(std::round((6.0 + 4.0 * std::sin(frameIndex * 0.45 + y * 0.08)) * mix))
			: (kind == RoundFilterKind::VhsRetro ? int(std::round(3.0 * mix)) : 0);

		for (int x = 0; x < w; ++x) {
			float r = row[x * 4];
			float g = row[x * 4 + 1];
			float b = row[x * 4 + 2];
			const float origR = r, origG = g, origB = b;
			const float lum = 0.299f * r + 0.587f * g + 0.114f * b;

			switch (kind) {
			case RoundFilterKind::CyberNeon:
				r = std::min(255.f, r * 1.18f + 16.f);
				g = g * 0.86f + 10.f;
				b = std::min(255.f, b * 1.32f + 26.f);
				break;
			case RoundFilterKind::VhsRetro: {
				const int xr = std::clamp(x - glitchShift, 0, w - 1);
				const int xb = std::clamp(x + glitchShift, 0, w - 1);
				r = srcRow[xr * 4];
				b = srcRow[xb * 4 + 2];
				const float scan = (y % 3 == 0) ? 0.80f : 1.0f;
				r *= scan; g *= scan * 0.96f; b *= scan * 1.04f;
			} break;
			case RoundFilterKind::Thermal: {
				const float t = lum / 255.f;
				if (t < 0.33f) { r = t * 3.f * 90.f; g = 10.f; b = 120.f + t * 3.f * 135.f; }
				else if (t < 0.66f) { const float u = (t - 0.33f) * 3.f; r = 90.f + u * 165.f; g = u * 140.f; b = 255.f * (1.f - u); }
				else { const float u = (t - 0.66f) * 3.f; r = 255.f; g = 140.f + u * 115.f; b = u * 190.f; }
			} break;
			case RoundFilterKind::AnimeGlow: {
				const float boost = (lum > 155.f) ? ((lum - 155.f) * 0.42f) : 0.f;
				r = std::min(255.f, r * 1.10f + boost + 6.f);
				g = std::min(255.f, g * 1.06f + boost + 4.f);
				b = std::min(255.f, b * 1.12f + boost + 10.f);
			} break;
			case RoundFilterKind::GlitchRgb: {
				const int xr = std::clamp(x - glitchShift, 0, w - 1);
				const int xb = std::clamp(x + glitchShift, 0, w - 1);
				r = srcRow[xr * 4];
				b = srcRow[xb * 4 + 2];
			} break;
			case RoundFilterKind::BwNoir: {
				const float c = std::clamp((lum - 128.f) * 1.38f + 128.f, 0.f, 255.f);
				r = g = b = c;
			} break;
			case RoundFilterKind::VintageWarm:
				r = std::min(255.f, r * 1.12f + 14.f);
				g = std::min(255.f, g * 1.02f + 6.f);
				b = b * 0.82f + 10.f;
				break;
			case RoundFilterKind::DreamyBokeh:
				r = std::min(255.f, r * 1.05f + 18.f);
				g = std::min(255.f, g * 1.02f + 12.f);
				b = std::min(255.f, b * 1.08f + 22.f);
				break;
			case RoundFilterKind::ComicHalftone: {
				const float q = std::round(lum / 52.f) * 52.f;
				const float dot = (((x + y) % 5 == 0) && lum < 140.f) ? 0.55f : 1.0f;
				r = std::clamp(r * 0.45f + q * 0.55f, 0.f, 255.f) * dot;
				g = std::clamp(g * 0.45f + q * 0.55f, 0.f, 255.f) * dot;
				b = std::clamp(b * 0.45f + q * 0.55f, 0.f, 255.f) * dot;
			} break;
			case RoundFilterKind::MatrixGreen:
				r = lum * 0.14f;
				g = std::min(255.f, lum * 1.28f + 12.f);
				b = lum * 0.22f;
				break;
			default: break;
			}

			row[x * 4]     = uchar(std::clamp(origR + (r - origR) * mix, 0.f, 255.f));
			row[x * 4 + 1] = uchar(std::clamp(origG + (g - origG) * mix, 0.f, 255.f));
			row[x * 4 + 2] = uchar(std::clamp(origB + (b - origB) * mix, 0.f, 255.f));
		}
	}

	if (kind == RoundFilterKind::DreamyBokeh) {
		QPainter p(&img);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setPen(Qt::NoPen);
		for (int i = 0; i < 10; ++i) {
			const double t = frameIndex * 0.04 + i * 1.3;
			const double bx = w * (0.15 + 0.70 * (0.5 + 0.5 * std::sin(t * 0.7 + i)));
			const double by = h * (0.15 + 0.70 * (0.5 + 0.5 * std::cos(t * 0.5 + i * 2.1)));
			const double rad = std::min(w, h) * (0.04 + 0.03 * std::sin(t));
			QRadialGradient g(bx, by, rad);
			g.setColorAt(0.0, QColor(255, 220, 255, int(65 * mix)));
			g.setColorAt(1.0, QColor(255, 220, 255, 0));
			p.setBrush(g);
			p.drawEllipse(QPointF(bx, by), rad, rad);
		}
	}
}

void DrawRoundArMask(
		QImage &img,
		const RoundMaskPreset &preset,
		const HeadAnchor &head,
		int frameIndex) {
	if (preset.overlay == RoundMaskOverlay::None || preset.opacityPct <= 0) return;

	QPainter p(&img);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);
	p.setOpacity(std::clamp(preset.opacityPct / 100.0, 0.0, 1.0));

	const double w = img.width();
	const double h = img.height();
	const double unit = std::min(w, h) * 0.5 * (preset.scalePct / 100.0) * head.scale;
	const double cx = w * head.cx + (preset.offsetX / 100.0) * w;
	const double cy = h * head.cy + (preset.offsetY / 100.0) * h;
	const double phase = frameIndex * 0.11;

	if (preset.overlay == RoundMaskOverlay::NeonLiveFrame) {
		const double r = std::min(w, h) * 0.475;
		QLinearGradient rg(0, 0, w, h);
		rg.setColorAt(0.0, QColor(0x00, 0xe5, 0xff));
		rg.setColorAt(0.5, QColor(0xa8, 0x55, 0xf7));
		rg.setColorAt(1.0, QColor(0xff, 0x3b, 0x9a));
		p.setPen(QPen(QBrush(rg), std::max(3.0, w * 0.022)));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(QPointF(w * 0.5, h * 0.5), r, r);

		// Blinking REC pill at top center
		const QRectF pill(w * 0.36, h * 0.08, w * 0.28, h * 0.085);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(15, 16, 22, 185));
		p.drawRoundedRect(pill, pill.height() * 0.5, pill.height() * 0.5);
		if (std::sin(phase * 1.4) > -0.2) {
			p.setBrush(QColor(0xff, 0x3b, 0x5c));
			p.drawEllipse(QPointF(pill.left() + pill.height() * 0.55, pill.center().y()), pill.height() * 0.22, pill.height() * 0.22);
		}
		QFont f(u"Sans"_q); f.setBold(true); f.setPixelSize(std::max(10, int(h * 0.042)));
		p.setFont(f); p.setPen(Qt::white);
		p.drawText(pill.adjusted(pill.height() * 0.7, 0, -4, 0), Qt::AlignCenter, u"LIVE"_q);
		return;
	}

	p.save();
	p.translate(cx, cy);
	p.rotate(preset.rotateDeg);

	switch (preset.overlay) {
	case RoundMaskOverlay::CatEars: {
		auto drawEar = [&](double sign) {
			QPolygonF outer, inner;
			outer << QPointF(sign * unit * 0.16, -unit * 0.58)
				  << QPointF(sign * unit * 0.64, -unit * 1.08)
				  << QPointF(sign * unit * 0.68, -unit * 0.36);
			inner << QPointF(sign * unit * 0.26, -unit * 0.57)
				  << QPointF(sign * unit * 0.58, -unit * 0.94)
				  << QPointF(sign * unit * 0.60, -unit * 0.44);
			p.setPen(QPen(QColor(30, 26, 40), std::max(2.0, unit * 0.03)));
			p.setBrush(QColor(42, 38, 52));
			p.drawPolygon(outer);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(255, 130, 175));
			p.drawPolygon(inner);
		};
		drawEar(-1.0);
		drawEar(+1.0);
	} break;
	case RoundMaskOverlay::CyberVisor: {
		const QRectF vr(-unit * 0.68, -unit * 0.26, unit * 1.36, unit * 0.32);
		QLinearGradient vg(vr.topLeft(), vr.bottomRight());
		vg.setColorAt(0.0, QColor(0x00, 0xf0, 0xff, 200));
		vg.setColorAt(0.5, QColor(0x7c, 0x3a, 0xed, 215));
		vg.setColorAt(1.0, QColor(0xff, 0x2e, 0x97, 200));
		p.setBrush(vg);
		p.setPen(QPen(QColor(255, 255, 255, 220), std::max(2.0, unit * 0.025)));
		p.drawRoundedRect(vr, vr.height() * 0.35, vr.height() * 0.35);
		// Scanning laser line
		const double lx = vr.left() + vr.width() * (0.5 + 0.42 * std::sin(phase * 1.5));
		p.setPen(QPen(QColor(255, 255, 255, 210), std::max(2.0, unit * 0.03)));
		p.drawLine(QPointF(lx, vr.top() + 3), QPointF(lx, vr.bottom() - 3));
	} break;
	case RoundMaskOverlay::DealGlasses: {
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(12, 12, 16));
		const double u = unit * 0.085;
		// Pixelated MLG sunglasses
		p.drawRect(QRectF(-u * 8.0, -u * 2.2, u * 16.0, u * 1.2));
		p.drawRect(QRectF(-u * 7.2, -u * 1.2, u * 5.6, u * 2.8));
		p.drawRect(QRectF(u * 1.6, -u * 1.2, u * 5.6, u * 2.8));
		p.setBrush(QColor(255, 255, 255, 210));
		p.drawRect(QRectF(-u * 6.0, -u * 0.8, u * 1.1, u * 1.0));
		p.drawRect(QRectF(-u * 4.5, u * 0.2, u * 1.1, u * 0.9));
		p.drawRect(QRectF(u * 2.8, -u * 0.8, u * 1.1, u * 1.0));
		p.drawRect(QRectF(u * 4.3, u * 0.2, u * 1.1, u * 0.9));
	} break;
	case RoundMaskOverlay::GoldenCrown: {
		QPolygonF cr;
		cr << QPointF(-unit * 0.50, -unit * 0.62)
		   << QPointF(-unit * 0.56, -unit * 1.04)
		   << QPointF(-unit * 0.22, -unit * 0.80)
		   << QPointF(0.0, -unit * 1.14)
		   << QPointF(unit * 0.22, -unit * 0.80)
		   << QPointF(unit * 0.56, -unit * 1.04)
		   << QPointF(unit * 0.50, -unit * 0.62);
		QLinearGradient cg(-unit * 0.5, -unit * 1.1, unit * 0.5, -unit * 0.6);
		cg.setColorAt(0.0, QColor(0xff, 0xe8, 0x6b));
		cg.setColorAt(0.5, QColor(0xf5, 0x9e, 0x0b));
		cg.setColorAt(1.0, QColor(0xd9, 0x77, 0x06));
		p.setBrush(cg);
		p.setPen(QPen(QColor(255, 250, 210), std::max(1.5, unit * 0.025)));
		p.drawPolygon(cr);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(0xef, 0x44, 0x44));
		p.drawEllipse(QPointF(0.0, -unit * 0.78), unit * 0.065, unit * 0.065);
		p.setBrush(QColor(0x3b, 0x82, 0xf6));
		p.drawEllipse(QPointF(-unit * 0.28, -unit * 0.74), unit * 0.05, unit * 0.05);
		p.drawEllipse(QPointF(unit * 0.28, -unit * 0.74), unit * 0.05, unit * 0.05);
	} break;
	case RoundMaskOverlay::AngelHalo: {
		const double bob = std::sin(phase) * unit * 0.05;
		const QRectF hr(-unit * 0.52, -unit * 1.06 + bob, unit * 1.04, unit * 0.24);
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(QColor(255, 238, 130, 95), std::max(6.0, unit * 0.10)));
		p.drawEllipse(hr);
		p.setPen(QPen(QColor(255, 248, 196, 245), std::max(3.0, unit * 0.045)));
		p.drawEllipse(hr);
	} break;
	case RoundMaskOverlay::DevilHorns: {
		auto drawHorn = [&](double sign) {
			QPainterPath path;
			path.moveTo(sign * unit * 0.24, -unit * 0.62);
			path.cubicTo(
				sign * unit * 0.42, -unit * 0.88,
				sign * unit * 0.68, -unit * 0.92,
				sign * unit * 0.62, -unit * 1.12);
			path.cubicTo(
				sign * unit * 0.44, -unit * 0.96,
				sign * unit * 0.34, -unit * 0.76,
				sign * unit * 0.46, -unit * 0.56);
			path.closeSubpath();
			QLinearGradient hg(0, -unit * 1.1, 0, -unit * 0.55);
			hg.setColorAt(0.0, QColor(0xff, 0x3b, 0x3b));
			hg.setColorAt(1.0, QColor(0x7f, 0x1d, 0x1d));
			p.setBrush(hg);
			p.setPen(QPen(QColor(40, 8, 12), std::max(1.5, unit * 0.02)));
			p.drawPath(path);
		};
		drawHorn(-1.0);
		drawHorn(+1.0);
	} break;
	case RoundMaskOverlay::HeartAura: {
		p.setPen(Qt::NoPen);
		for (int i = 0; i < 6; ++i) {
			const double a = phase * 0.7 + i * (2.0 * kPi / 6.0);
			const double hx = std::cos(a) * unit * 0.78;
			const double hy = std::sin(a) * unit * 0.70 - unit * 0.10;
			const double hs = unit * (0.09 + 0.02 * std::sin(phase * 2.0 + i));
			p.setBrush(i % 2 == 0 ? QColor(255, 85, 145, 225) : QColor(255, 150, 195, 215));
			p.drawEllipse(QPointF(hx - hs * 0.45, hy), hs * 0.55, hs * 0.55);
			p.drawEllipse(QPointF(hx + hs * 0.45, hy), hs * 0.55, hs * 0.55);
			QPolygonF tri;
			tri << QPointF(hx - hs * 0.95, hy + hs * 0.2)
				<< QPointF(hx + hs * 0.95, hy + hs * 0.2)
				<< QPointF(hx, hy + hs * 1.25);
			p.drawPolygon(tri);
		}
	} break;
	case RoundMaskOverlay::AnimeBlush: {
		// Soft anime pink blush + twinkling 4-point stars
		for (double sign : { -1.0, 1.0 }) {
			QRadialGradient bg(sign * unit * 0.40, unit * 0.12, unit * 0.24);
			bg.setColorAt(0.0, QColor(255, 95, 145, 155));
			bg.setColorAt(1.0, QColor(255, 95, 145, 0));
			p.setPen(Qt::NoPen);
			p.setBrush(bg);
			p.drawEllipse(QPointF(sign * unit * 0.40, unit * 0.12), unit * 0.24, unit * 0.14);
		}
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(255, 250, 210, 235));
		for (int i = 0; i < 4; ++i) {
			const double sx = (i % 2 == 0 ? -1.0 : 1.0) * unit * (0.58 + 0.12 * (i / 2));
			const double sy = -unit * (0.42 - 0.30 * (i / 2));
			const double sr = unit * (0.08 + 0.04 * std::abs(std::sin(phase * 1.8 + i)));
			QPolygonF star;
			star << QPointF(sx, sy - sr) << QPointF(sx + sr * 0.28, sy - sr * 0.28)
				 << QPointF(sx + sr, sy) << QPointF(sx + sr * 0.28, sy + sr * 0.28)
				 << QPointF(sx, sy + sr) << QPointF(sx - sr * 0.28, sy + sr * 0.28)
				 << QPointF(sx - sr, sy) << QPointF(sx - sr * 0.28, sy - sr * 0.28);
			p.drawPolygon(star);
		}
	} break;
	case RoundMaskOverlay::CustomImage: {
		QImage maskImg = preset.cachedImage;
		if (maskImg.isNull() && !preset.customImagePath.isEmpty()) {
			maskImg.load(preset.customImagePath);
		}
		if (!maskImg.isNull()) {
			const double side = unit * 1.75;
			const QSizeF sz = QSizeF(maskImg.size()).scaled(QSizeF(side, side), Qt::KeepAspectRatio);
			p.drawImage(QRectF(-sz.width() * 0.5, -sz.height() * 0.5, sz.width(), sz.height()), maskImg);
		}
	} break;
	default:
		break;
	}

	p.restore();
}

} // namespace

void Init() {
	EnsureLoaded();
}

VoiceModSettings &Current() {
	EnsureLoaded();
	return S().settings;
}

void Save() {
	EnsureLoaded();
	const auto &s = S().settings;
	QJsonObject o;
	o[u"voiceEnabled"_q] = s.voiceEnabled;
	o[u"liveSegmentToggle"_q] = s.liveSegmentToggle;
	o[u"activeVoicePresetId"_q] = s.activeVoicePresetId;
	o[u"activeVoice"_q] = SerializeVoice(s.activeVoice);
	QJsonArray cv;
	for (const auto &p : s.customVoicePresets) cv.push_back(SerializeVoice(p));
	o[u"customVoicePresets"_q] = cv;
	o[u"customSamplePath"_q] = s.customSamplePath;

	o[u"roundEnabled"_q] = s.roundEnabled;
	o[u"activeMaskPresetId"_q] = s.activeMaskPresetId;
	o[u"activeMask"_q] = SerializeMask(s.activeMask, false);
	QJsonArray cm;
	for (const auto &m : s.customMaskPresets) cm.push_back(SerializeMask(m, false));
	o[u"customMaskPresets"_q] = cm;
	o[u"customPreviewPhotoPath"_q] = s.customPreviewPhotoPath;

	QSaveFile f(ConfigPath());
	if (f.open(QIODevice::WriteOnly)) {
		f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
		f.commit();
	}
}

const std::vector<VoicePreset> &BuiltInVoicePresets() {
	static const std::vector<VoicePreset> list = [] {
		std::vector<VoicePreset> v;
		auto add = [&](VoicePreset p) { p.builtIn = true; v.push_back(std::move(p)); };
		add({ .id = u"off"_q, .name = u"Original"_q, .category = u"Clean"_q });
		add({ .id = u"studio"_q, .name = u"Studio Podcast"_q, .category = u"Pro"_q, .formantShift = 18, .driveDistortion = 12, .bassBoost = 38 });
		add({ .id = u"broadcast"_q, .name = u"FM Broadcast"_q, .category = u"Pro"_q, .formantShift = 24, .driveDistortion = 20, .reverbMix = 8, .bassBoost = 52 });
		add({ .id = u"demon"_q, .name = u"Deep Demon"_q, .category = u"Character"_q, .pitchSemitones = -5.5, .formantShift = -45, .driveDistortion = 35, .reverbMix = 48, .bassBoost = 55 });
		add({ .id = u"titan"_q, .name = u"Giant Titan"_q, .category = u"Character"_q, .pitchSemitones = -7.5, .formantShift = -60, .reverbMix = 52, .echoDelayMs = 95, .echoFeedback = 28, .bassBoost = 72 });
		add({ .id = u"chipmunk"_q, .name = u"Chipmunk"_q, .category = u"Character"_q, .pitchSemitones = 6.5, .formantShift = 40 });
		add({ .id = u"anime_soft"_q, .name = u"Anime Soft"_q, .category = u"Character"_q, .pitchSemitones = 3.2, .formantShift = 28, .reverbMix = 15 });
		add({ .id = u"nightcore"_q, .name = u"Nightcore"_q, .category = u"Vibe"_q, .pitchSemitones = 4.4, .formantShift = 35, .reverbMix = 22, .bassBoost = 18 });
		add({ .id = u"robot"_q, .name = u"Cyber Robot"_q, .category = u"Sci-Fi"_q, .ringModHz = 72, .driveDistortion = 22, .reverbMix = 22 });
		add({ .id = u"droid"_q, .name = u"Droid Vocoder"_q, .category = u"Sci-Fi"_q, .pitchSemitones = 1.5, .ringModHz = 145, .radioBandpass = 45, .bitcrushBits = 7 });
		add({ .id = u"alien"_q, .name = u"Alien Signal"_q, .category = u"Sci-Fi"_q, .pitchSemitones = 2.8, .ringModHz = 42, .reverbMix = 40, .vibratoDepth = 75, .spatial8D = true });
		add({ .id = u"radio"_q, .name = u"Walkie-Talkie"_q, .category = u"FX"_q, .radioBandpass = 85, .driveDistortion = 32 });
		add({ .id = u"dispatch"_q, .name = u"Police Radio"_q, .category = u"FX"_q, .formantShift = 25, .radioBandpass = 92, .driveDistortion = 52, .echoDelayMs = 35, .echoFeedback = 18 });
		add({ .id = u"phone"_q, .name = u"Old Phone"_q, .category = u"Retro"_q, .formantShift = 10, .radioBandpass = 96, .driveDistortion = 16, .bitcrushBits = 9 });
		add({ .id = u"megaphone"_q, .name = u"Megaphone"_q, .category = u"FX"_q, .radioBandpass = 72, .driveDistortion = 78, .echoDelayMs = 45, .echoFeedback = 22 });
		add({ .id = u"cathedral"_q, .name = u"Cathedral"_q, .category = u"Space"_q, .reverbMix = 72, .echoDelayMs = 140, .echoFeedback = 38 });
		add({ .id = u"cave"_q, .name = u"Cave Echo"_q, .category = u"Space"_q, .reverbMix = 42, .echoDelayMs = 260, .echoFeedback = 52 });
		add({ .id = u"slowed_dream"_q, .name = u"Slowed 8D"_q, .category = u"Vibe"_q, .pitchSemitones = -2.2, .reverbMix = 56, .bassBoost = 32, .spatial8D = true });
		add({ .id = u"bit8"_q, .name = u"8-Bit Arcade"_q, .category = u"Retro"_q, .driveDistortion = 18, .bitcrushBits = 5 });
		add({ .id = u"underwater"_q, .name = u"Underwater"_q, .category = u"FX"_q, .formantShift = -75, .reverbMix = 40, .vibratoDepth = 48 });
		add({ .id = u"ghost"_q, .name = u"Ghost Whisper"_q, .category = u"Space"_q, .pitchSemitones = -1.5, .ringModHz = 18, .reverbMix = 68, .vibratoDepth = 55, .spatial8D = true });
		return v;
	}();
	return list;
}

const std::vector<RoundMaskPreset> &BuiltInMaskPresets() {
	static const std::vector<RoundMaskPreset> list = [] {
		std::vector<RoundMaskPreset> v;
		auto add = [&](RoundMaskPreset m) { m.builtIn = true; v.push_back(std::move(m)); };
		add({ .id = u"none"_q, .name = u"Clean"_q });
		add({ .id = u"neko"_q, .name = u"Neko Ears"_q, .filter = RoundFilterKind::AnimeGlow, .filterIntensity = 45, .overlay = RoundMaskOverlay::CatEars });
		add({ .id = u"cyber"_q, .name = u"Cyber Visor"_q, .filter = RoundFilterKind::CyberNeon, .filterIntensity = 75, .overlay = RoundMaskOverlay::CyberVisor });
		add({ .id = u"mlg"_q, .name = u"Deal Glasses"_q, .filter = RoundFilterKind::None, .overlay = RoundMaskOverlay::DealGlasses });
		add({ .id = u"crown"_q, .name = u"Gold Crown"_q, .filter = RoundFilterKind::VintageWarm, .filterIntensity = 35, .overlay = RoundMaskOverlay::GoldenCrown });
		add({ .id = u"angel"_q, .name = u"Angel Halo"_q, .filter = RoundFilterKind::DreamyBokeh, .filterIntensity = 65, .overlay = RoundMaskOverlay::AngelHalo });
		add({ .id = u"devil"_q, .name = u"Devil Horns"_q, .filter = RoundFilterKind::CyberNeon, .filterIntensity = 45, .overlay = RoundMaskOverlay::DevilHorns });
		add({ .id = u"live_neon"_q, .name = u"Neon LIVE"_q, .filter = RoundFilterKind::None, .overlay = RoundMaskOverlay::NeonLiveFrame, .trackFace = false });
		add({ .id = u"hearts"_q, .name = u"Heart Aura"_q, .filter = RoundFilterKind::DreamyBokeh, .filterIntensity = 55, .overlay = RoundMaskOverlay::HeartAura });
		add({ .id = u"anime_blush"_q, .name = u"Anime Blush"_q, .filter = RoundFilterKind::AnimeGlow, .filterIntensity = 60, .overlay = RoundMaskOverlay::AnimeBlush });
		add({ .id = u"vhs_90s"_q, .name = u"VHS 90s"_q, .filter = RoundFilterKind::VhsRetro, .filterIntensity = 90, .overlay = RoundMaskOverlay::None, .trackFace = false });
		add({ .id = u"thermal"_q, .name = u"Thermal"_q, .filter = RoundFilterKind::Thermal, .filterIntensity = 95, .overlay = RoundMaskOverlay::None, .trackFace = false });
		add({ .id = u"glitch"_q, .name = u"RGB Glitch"_q, .filter = RoundFilterKind::GlitchRgb, .filterIntensity = 85, .overlay = RoundMaskOverlay::None, .trackFace = false });
		add({ .id = u"matrix"_q, .name = u"Matrix"_q, .filter = RoundFilterKind::MatrixGreen, .filterIntensity = 90, .overlay = RoundMaskOverlay::None, .trackFace = false });
		add({ .id = u"comic"_q, .name = u"Comic Manga"_q, .filter = RoundFilterKind::ComicHalftone, .filterIntensity = 88, .overlay = RoundMaskOverlay::None, .trackFace = false });
		add({ .id = u"noir"_q, .name = u"Film Noir"_q, .filter = RoundFilterKind::BwNoir, .filterIntensity = 92, .overlay = RoundMaskOverlay::None, .trackFace = false });
		return v;
	}();
	return list;
}

bool HasActiveVoiceFx() {
	const auto &s = Current();
	if (!s.voiceEnabled) return false;
	const auto &p = s.activeVoice;
	return std::abs(p.pitchSemitones) > 0.05
		|| p.formantShift != 0
		|| p.ringModHz > 0
		|| p.radioBandpass > 0
		|| p.driveDistortion > 0
		|| p.reverbMix > 0
		|| p.echoDelayMs > 0
		|| p.bassBoost > 0
		|| p.bitcrushBits > 0
		|| p.vibratoDepth > 0
		|| p.spatial8D;
}

bool HasActiveRoundFx() {
	const auto &s = Current();
	if (!s.roundEnabled) return false;
	return (s.activeMask.filter != RoundFilterKind::None && s.activeMask.filterIntensity > 0)
		|| (s.activeMask.overlay != RoundMaskOverlay::None && s.activeMask.opacityPct > 0);
}

void SelectVoicePreset(const QString &id) {
	auto &s = Current();
	for (const auto &p : BuiltInVoicePresets()) {
		if (p.id == id) { s.activeVoicePresetId = id; s.activeVoice = p; Save(); return; }
	}
	for (const auto &p : s.customVoicePresets) {
		if (p.id == id) { s.activeVoicePresetId = id; s.activeVoice = p; Save(); return; }
	}
}

void SelectMaskPreset(const QString &id) {
	auto &s = Current();
	for (const auto &m : BuiltInMaskPresets()) {
		if (m.id == id) { s.activeMaskPresetId = id; s.activeMask = m; Save(); return; }
	}
	for (const auto &m : s.customMaskPresets) {
		if (m.id == id) { s.activeMaskPresetId = id; s.activeMask = m; Save(); return; }
	}
}

void SaveCustomVoicePreset(const VoicePreset &preset) {
	auto &s = Current();
	VoicePreset cp = preset;
	cp.builtIn = false;
	if (cp.id.isEmpty()) cp.id = u"cv_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
	for (auto &it : s.customVoicePresets) {
		if (it.id == cp.id) { it = cp; s.activeVoicePresetId = cp.id; s.activeVoice = cp; Save(); return; }
	}
	s.customVoicePresets.push_back(cp);
	s.activeVoicePresetId = cp.id;
	s.activeVoice = cp;
	Save();
}

void SaveCustomMaskPreset(const RoundMaskPreset &preset) {
	auto &s = Current();
	RoundMaskPreset cp = preset;
	cp.builtIn = false;
	if (cp.id.isEmpty()) cp.id = u"cm_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
	for (auto &it : s.customMaskPresets) {
		if (it.id == cp.id) { it = cp; s.activeMaskPresetId = cp.id; s.activeMask = cp; Save(); return; }
	}
	s.customMaskPresets.push_back(cp);
	s.activeMaskPresetId = cp.id;
	s.activeMask = cp;
	Save();
}

void DeleteCustomVoicePreset(const QString &id) {
	auto &s = Current();
	s.customVoicePresets.erase(
		std::remove_if(s.customVoicePresets.begin(), s.customVoicePresets.end(), [&](const auto &p) { return p.id == id; }),
		s.customVoicePresets.end());
	if (s.activeVoicePresetId == id) SelectVoicePreset(u"off"_q);
	else Save();
}

void DeleteCustomMaskPreset(const QString &id) {
	auto &s = Current();
	s.customMaskPresets.erase(
		std::remove_if(s.customMaskPresets.begin(), s.customMaskPresets.end(), [&](const auto &m) { return m.id == id; }),
		s.customMaskPresets.end());
	if (s.activeMaskPresetId == id) SelectMaskPreset(u"none"_q);
	else Save();
}

bool ExportVoicePresetFile(const VoicePreset &p, const QString &path, QString *err) {
	QJsonObject root = SerializeVoice(p);
	root[u"format"_q] = u"xogram-voice-preset-v1"_q;
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly)) { if (err) *err = u"Cannot write file."_q; return false; }
	f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
	return f.commit();
}

bool ImportVoicePresetFile(const QString &path, VoicePreset *out, QString *err) {
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) { if (err) *err = u"Cannot read file."_q; return false; }
	const auto doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isObject()) { if (err) *err = u"Invalid .xgvoice file."_q; return false; }
	auto p = DeserializeVoice(doc.object());
	p.id = u"imp_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
	SaveCustomVoicePreset(p);
	if (out) *out = p;
	return true;
}

bool ExportMaskPresetFile(const RoundMaskPreset &m, const QString &path, QString *err) {
	QJsonObject root = SerializeMask(m, /*embedPng=*/true);
	root[u"format"_q] = u"xogram-round-mask-v1"_q;
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly)) { if (err) *err = u"Cannot write file."_q; return false; }
	f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
	return f.commit();
}

bool ImportMaskPresetFile(const QString &path, RoundMaskPreset *out, QString *err) {
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) { if (err) *err = u"Cannot read file."_q; return false; }
	const auto doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isObject()) { if (err) *err = u"Invalid .xgmask file."_q; return false; }
	auto m = DeserializeMask(doc.object());
	m.id = u"impm_%1"_q.arg(QDateTime::currentMSecsSinceEpoch());
	SaveCustomMaskPreset(m);
	if (out) *out = m;
	return true;
}

void ApplyVoiceDsp(std::vector<float> &monoPcm, int sampleRate, const VoicePreset &p) {
	if (monoPcm.empty() || sampleRate <= 0) return;

	// 1. Granular Pitch Shift (duration-preserving!)
	if (std::abs(p.pitchSemitones) > 0.05) {
		PitchShiftMono(monoPcm, sampleRate, p.pitchSemitones);
	}

	// 2. Modular Time-Domain DSP Chain
	const size_t n = monoPcm.size();
	float lpBass = 0.0f;
	float lpTone = 0.0f;
	float hpRadio = 0.0f;
	float prevIn = 0.0f;

	// Multi-tap Schroeder-style Reverb + Echo delay buffers
	const size_t revCap = size_t(sampleRate);
	std::vector<float> revBuf(revCap, 0.0f);
	size_t revPos = 0;
	const size_t tap1 = std::min(revCap - 1, size_t(sampleRate * 0.031));
	const size_t tap2 = std::min(revCap - 1, size_t(sampleRate * 0.047));
	const size_t tap3 = std::min(revCap - 1, size_t(sampleRate * 0.071));

	const size_t echoDelay = std::clamp(size_t(sampleRate * (p.echoDelayMs / 1000.0)), size_t(1), size_t(sampleRate));
	std::vector<float> echoBuf(p.echoDelayMs > 0 ? (echoDelay + 16) : 1, 0.0f);
	size_t echoPos = 0;

	const float bassAmt = p.bassBoost / 100.0f;
	const float toneAmt = p.formantShift / 100.0f;
	const float radioAmt = p.radioBandpass / 100.0f;
	const float driveAmt = p.driveDistortion / 100.0f;
	const float revAmt = p.reverbMix / 100.0f;
	const float echoFb = p.echoFeedback / 100.0f;
	const float vibAmt = p.vibratoDepth / 100.0f;
	const float ringW = float(2.0 * kPi * p.ringModHz / double(sampleRate));

	for (size_t i = 0; i < n; ++i) {
		float s = monoPcm[i];

		// Bass boost (1-pole low-pass shelf ~130 Hz)
		if (bassAmt > 0.01f) {
			lpBass = lpBass * 0.965f + s * 0.035f;
			s += lpBass * bassAmt * 2.2f;
		}

		// Formant / Timbre tilt (warm low-pass vs crisp presence shelf)
		if (std::abs(toneAmt) > 0.01f) {
			lpTone = lpTone * 0.86f + s * 0.14f;
			if (toneAmt < 0.0f) {
				s = s * (1.0f + toneAmt * 0.72f) + lpTone * (-toneAmt * 0.95f);
			} else {
				s = s + (s - lpTone) * toneAmt * 0.85f;
			}
		}

		// Radio / Walkie-Talkie bandpass (350 Hz - 3 kHz)
		if (radioAmt > 0.01f) {
			hpRadio = 0.93f * (hpRadio + s - prevIn);
			prevIn = s;
			const float bp = hpRadio * 0.75f + lpTone * 0.25f;
			s = s * (1.0f - radioAmt) + bp * radioAmt * 1.4f;
		}

		// Ring Modulator (Robot / Cyber)
		if (p.ringModHz > 0) {
			const float mod = std::sin(float(i) * ringW);
			s = s * 0.25f + (s * mod) * 1.15f;
		}

		// Vibrato / Tremolo modulation
		if (vibAmt > 0.01f) {
			const float lfo = 1.0f - 0.35f * vibAmt * (0.5f + 0.5f * std::sin(float(2.0 * kPi * 6.5 * i / double(sampleRate))));
			s *= lfo;
		}

		// Bitcrusher (8-Bit Arcade)
		if (p.bitcrushBits >= 3) {
			const float levels = float(1 << std::clamp(p.bitcrushBits, 3, 12));
			s = std::round(s * levels) / levels;
		}

		// Drive / Megaphone saturation
		if (driveAmt > 0.01f) {
			const float gain = 1.0f + driveAmt * 5.2f;
			s = std::tanh(s * gain) / std::tanh(1.0f + driveAmt * 1.5f);
		}

		// Multi-tap Reverb
		if (revAmt > 0.01f) {
			const float r1 = revBuf[(revPos + revCap - tap1) % revCap];
			const float r2 = revBuf[(revPos + revCap - tap2) % revCap];
			const float r3 = revBuf[(revPos + revCap - tap3) % revCap];
			const float wet = (r1 * 0.50f + r2 * 0.35f + r3 * 0.25f);
			revBuf[revPos] = std::clamp(s + wet * (0.35f + 0.32f * revAmt), -1.0f, 1.0f);
			revPos = (revPos + 1) % revCap;
			s = s * (1.0f - 0.35f * revAmt) + wet * revAmt * 0.72f;
		}

		// Echo Delay
		if (p.echoDelayMs > 0) {
			const float delayed = echoBuf[echoPos];
			echoBuf[echoPos] = std::clamp(s + delayed * echoFb, -1.0f, 1.0f);
			echoPos = (echoPos + 1) % echoDelay;
			s = s * 0.82f + delayed * 0.45f;
		}

		// Mandatory brickwall safety limiter (-0.5 dB)
		monoPcm[i] = std::clamp(std::tanh(s * 1.05f), -0.94f, 0.94f);
	}
}

bytes::vector BuildVoicePreviewWav(const VoicePreset &preset) {
	constexpr uint32_t kRate = 44100;
	std::vector<float> mono;
	const auto &samplePath = Current().customSamplePath;
	if (!samplePath.isEmpty() && QFileInfo::exists(samplePath)) {
		(void)DecodeFileToMonoRate(samplePath, int(kRate), mono);
		if (mono.size() > size_t(kRate * 8)) {
			mono.resize(size_t(kRate * 8));
		}
	}
	if (mono.empty()) {
		mono = SynthesizeVocalDemoMono(int(kRate));
	}
	ApplyVoiceDsp(mono, int(kRate), preset);

	const size_t frames = mono.size();
	const uint32_t dataBytes = uint32_t(frames * 2 * sizeof(int16_t));
	bytes::vector wav(44 + dataBytes);
	auto *out = reinterpret_cast<uint8_t*>(wav.data());
	auto putU32 = [&](size_t off, uint32_t v) {
		out[off] = v & 0xFF; out[off + 1] = (v >> 8) & 0xFF;
		out[off + 2] = (v >> 16) & 0xFF; out[off + 3] = (v >> 24) & 0xFF;
	};
	auto putU16 = [&](size_t off, uint16_t v) {
		out[off] = v & 0xFF; out[off + 1] = (v >> 8) & 0xFF;
	};
	std::memcpy(out + 0, "RIFF", 4);
	putU32(4, 36 + dataBytes);
	std::memcpy(out + 8, "WAVEfmt ", 8);
	putU32(16, 16);
	putU16(20, 1);
	putU16(22, 2);
	putU32(24, kRate);
	putU32(28, kRate * 4);
	putU16(32, 4);
	putU16(34, 16);
	std::memcpy(out + 36, "data", 4);
	putU32(40, dataBytes);

	auto *pcm16 = reinterpret_cast<int16_t*>(out + 44);
	for (size_t i = 0; i < frames; ++i) {
		float l = mono[i];
		float r = mono[i];
		if (preset.spatial8D) {
			const float pan = 0.5f + 0.45f * std::sin(float(2.0 * kPi * 0.45 * i / double(kRate)));
			l *= (1.15f - pan * 0.85f);
			r *= (0.30f + pan * 0.85f);
		}
		pcm16[i * 2]     = int16_t(std::clamp(int(std::lround(l * 32767.0f)), -32768, 32767));
		pcm16[i * 2 + 1] = int16_t(std::clamp(int(std::lround(r * 32767.0f)), -32768, 32767));
	}
	return wav;
}

bool SaveRecordedVoiceSample(const QByteArray &oggBytes) {
	if (oggBytes.isEmpty()) {
		return false;
	}
	const QString dirPath = QFileInfo(ConfigPath()).absolutePath();
	QDir().mkpath(dirPath);
	const QString samplePath = dirPath + u"/my_voice_sample.ogg"_q;
	QSaveFile f(samplePath);
	if (!f.open(QIODevice::WriteOnly)) {
		return false;
	}
	if (f.write(oggBytes) != oggBytes.size() || !f.commit()) {
		return false;
	}
	Current().customSamplePath = samplePath;
	Save();
	return true;
}

void ClearRecordedVoiceSample() {
	Current().customSamplePath.clear();
	Save();
}

ProcessedVoice ProcessVoiceOgg(const QByteArray &inOgg, const VoicePreset &preset) {
	ProcessedVoice res;
	std::vector<float> pcm;
	if (!DecodeBytesToMonoRate(inOgg, 48000, pcm) || pcm.empty()) {
		return res;
	}
	ApplyVoiceDsp(pcm, 48000, preset);
	res.oggBytes = EncodeMono48kToOggOpus(pcm);
	if (res.oggBytes.isEmpty()) {
		return res;
	}
	// Recompute Telegram 100-bar waveform (0..31)
	res.waveform.resize(100);
	const size_t step = std::max<size_t>(1, pcm.size() / 100);
	float globalMax = 1e-4f;
	std::vector<float> bars(100, 0.0f);
	for (int b = 0; b < 100; ++b) {
		const size_t start = size_t(b) * step;
		const size_t end = std::min(pcm.size(), start + step);
		float peak = 0.0f;
		for (size_t i = start; i < end; ++i) peak = std::max(peak, std::abs(pcm[i]));
		bars[b] = peak;
		globalMax = std::max(globalMax, peak);
	}
	for (int b = 0; b < 100; ++b) {
		res.waveform[b] = char(std::clamp(int(std::lround((bars[b] / globalMax) * 31.0f)), 0, 31));
	}
	res.ok = true;
	return res;
}

void BeginVoiceTimeline() {
	auto &st = S();
	EnsureLoaded();
	std::lock_guard<std::mutex> lock(st.timelineMutex);
	st.timeline.clear();
	st.timeline.push_back({ 0, HasActiveVoiceFx(), st.settings.activeVoice });
}

void MarkVoiceTimelineToggle(qint64 elapsedMs) {
	auto &st = S();
	EnsureLoaded();
	std::lock_guard<std::mutex> lock(st.timelineMutex);
	const qint64 t = std::max<qint64>(0, elapsedMs);
	if (st.timeline.empty()) {
		st.timeline.push_back({ 0, false, VoicePreset{} });
	}
	if (!st.timeline.empty() && std::abs(st.timeline.back().startMs - t) < 30) {
		st.timeline.back().enabled = HasActiveVoiceFx();
		st.timeline.back().preset = st.settings.activeVoice;
	} else {
		st.timeline.push_back({ t, HasActiveVoiceFx(), st.settings.activeVoice });
	}
}

bool ShouldProcessRecordedVoice() {
	const auto &s = Current();
	if (!s.liveSegmentToggle) {
		return HasActiveVoiceFx();
	}
	auto &st = S();
	std::lock_guard<std::mutex> lock(st.timelineMutex);
	if (st.timeline.empty()) {
		return HasActiveVoiceFx();
	}
	for (const auto &seg : st.timeline) {
		if (seg.enabled) return true;
	}
	return false;
}

ProcessedVoice ProcessRecordedVoiceOgg(const QByteArray &inOgg) {
	const auto &s = Current();
	std::vector<VoiceTimelineSeg> segs;
	if (s.liveSegmentToggle) {
		auto &st = S();
		std::lock_guard<std::mutex> lock(st.timelineMutex);
		segs = st.timeline;
	}
	if (!s.liveSegmentToggle || segs.size() <= 1) {
		if (segs.size() == 1 && !segs[0].enabled) {
			return {};
		}
		const auto preset = (segs.size() == 1 && segs[0].enabled) ? segs[0].preset : s.activeVoice;
		return ProcessVoiceOgg(inOgg, preset);
	}

	ProcessedVoice res;
	std::vector<float> pcm;
	if (!DecodeBytesToMonoRate(inOgg, 48000, pcm) || pcm.empty()) {
		return res;
	}
	const size_t total = pcm.size();
	std::vector<float> out = pcm; // OFF segments remain 100% untouched original voice!
	constexpr size_t kFadeSamples = 720; // 15 ms smooth boundary crossfade @ 48kHz

	for (size_t i = 0; i < segs.size(); ++i) {
		if (!segs[i].enabled) continue;
		const size_t s0 = std::min(total, size_t(std::max<qint64>(0, segs[i].startMs)) * 48);
		const size_t s1 = (i + 1 < segs.size())
			? std::min(total, size_t(std::max<qint64>(0, segs[i + 1].startMs)) * 48)
			: total;
		if (s1 <= s0 + 64) continue;

		std::vector<float> chunk(pcm.begin() + s0, pcm.begin() + s1);
		ApplyVoiceDsp(chunk, 48000, segs[i].preset);
		const size_t n = std::min(chunk.size(), s1 - s0);
		for (size_t k = 0; k < n; ++k) {
			float w = 1.0f;
			if (s0 > 0 && k < kFadeSamples) {
				w = std::min(w, float(k) / float(kFadeSamples));
			}
			if (s1 < total && (n - 1 - k) < kFadeSamples) {
				w = std::min(w, float(n - 1 - k) / float(kFadeSamples));
			}
			out[s0 + k] = out[s0 + k] * (1.0f - w) + chunk[k] * w;
		}
	}

	res.oggBytes = EncodeMono48kToOggOpus(out);
	if (res.oggBytes.isEmpty()) return res;

	res.waveform.resize(100);
	const size_t step = std::max<size_t>(1, out.size() / 100);
	float globalMax = 1e-4f;
	std::vector<float> bars(100, 0.0f);
	for (int b = 0; b < 100; ++b) {
		const size_t start = size_t(b) * step;
		const size_t end = std::min(out.size(), start + step);
		float peak = 0.0f;
		for (size_t j = start; j < end; ++j) peak = std::max(peak, std::abs(out[j]));
		bars[b] = peak;
		globalMax = std::max(globalMax, peak);
	}
	for (int b = 0; b < 100; ++b) {
		res.waveform[b] = char(std::clamp(int(std::lround((bars[b] / globalMax) * 31.0f)), 0, 31));
	}
	res.ok = true;
	return res;
}

void ApplyRoundFx(QImage &frame, int frameIndex, const RoundMaskPreset &preset) {
	if (frame.isNull()) return;
	const auto origFormat = frame.format();
	QImage rgba = (origFormat == QImage::Format_RGBA8888)
		? frame
		: frame.convertToFormat(QImage::Format_RGBA8888);

	const auto head = EstimateHeadAnchor(rgba, preset.trackFace);
	ApplyRoundVideoFilter(rgba, preset.filter, preset.filterIntensity, frameIndex);
	DrawRoundArMask(rgba, preset, head, frameIndex);

	frame = (origFormat == QImage::Format_RGBA8888)
		? rgba
		: rgba.convertToFormat(origFormat);
}

void ApplyActiveRoundFx(QImage &frame, int frameIndex) {
	if (!HasActiveRoundFx()) return;
	ApplyRoundFx(frame, frameIndex, Current().activeMask);
}

QImage DemoPortraitImage(int side) {
	const auto &custom = Current().customPreviewPhotoPath;
	if (!custom.isEmpty() && QFileInfo::exists(custom)) {
		QImage img(custom);
		if (!img.isNull()) {
			const int m = std::min(img.width(), img.height());
			const QImage sq = img.copy((img.width() - m) / 2, (img.height() - m) / 2, m, m);
			return sq.scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
				.convertToFormat(QImage::Format_RGBA8888);
		}
	}
	// Built-in stylish lit studio portrait silhouette (with skin-tone face so face-tracking works!)
	QImage img(side, side, QImage::Format_RGBA8888);
	QPainter p(&img);
	p.setRenderHint(QPainter::Antialiasing, true);
	QLinearGradient bg(0, 0, side, side);
	bg.setColorAt(0.0, QColor(0x1b, 0x22, 0x36));
	bg.setColorAt(0.5, QColor(0x28, 0x24, 0x45));
	bg.setColorAt(1.0, QColor(0x16, 0x28, 0x3a));
	p.fillRect(img.rect(), bg);

	// Soft studio rim glow
	QRadialGradient rim(side * 0.5, side * 0.44, side * 0.45);
	rim.setColorAt(0.0, QColor(0x52, 0xa8, 0xff, 65));
	rim.setColorAt(1.0, QColor(0x52, 0xa8, 0xff, 0));
	p.fillRect(img.rect(), rim);

	// Shoulders
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(0x2d, 0x35, 0x4c));
	p.drawEllipse(QPointF(side * 0.5, side * 0.96), side * 0.40, side * 0.28);

	// Neck & Face (natural skin tone for filter/mask testing)
	p.setBrush(QColor(0xd8, 0xa3, 0x86));
	p.drawRoundedRect(QRectF(side * 0.43, side * 0.62, side * 0.14, side * 0.16), 8, 8);
	QRadialGradient faceGrad(side * 0.47, side * 0.42, side * 0.26);
	faceGrad.setColorAt(0.0, QColor(0xf2, 0xc3, 0xa6));
	faceGrad.setColorAt(1.0, QColor(0xcf, 0x94, 0x76));
	p.setBrush(faceGrad);
	p.drawEllipse(QPointF(side * 0.5, side * 0.46), side * 0.21, side * 0.24);

	// Stylized hair + eyes + smile
	p.setBrush(QColor(0x22, 0x20, 0x2e));
	p.drawPie(QRectF(side * 0.28, side * 0.19, side * 0.44, side * 0.34), 10 * 16, 160 * 16);
	p.setBrush(QColor(0x24, 0x28, 0x36));
	p.drawEllipse(QPointF(side * 0.42, side * 0.44), side * 0.022, side * 0.026);
	p.drawEllipse(QPointF(side * 0.58, side * 0.44), side * 0.022, side * 0.026);
	p.setPen(QPen(QColor(0x9e, 0x5c, 0x54), std::max(2.0, side * 0.012), Qt::SolidLine, Qt::RoundCap));
	p.setBrush(Qt::NoBrush);
	p.drawArc(QRectF(side * 0.43, side * 0.50, side * 0.14, side * 0.08), 205 * 16, 130 * 16);
	return img;
}

} // namespace Xogram::VoiceMod
