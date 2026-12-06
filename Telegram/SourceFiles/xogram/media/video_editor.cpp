// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/media/video_editor.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_thread.h"
#include "main/main_session.h"
#include "media/audio/media_audio.h"
#include "media/audio/media_audio_track.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/layers/show.h"
#include "window/window_controller.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"
#include "xogram/studio/studio_window.h"
#include "xogram/ui/in_window_peer_picker.h"
#include "styles/style_boxes.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QMimeData>
#include <QtCore/QPointer>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QDragEnterEvent>
#include <QtGui/QDropEvent>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QScreen>
#include <QtGui/QWheelEvent>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QInputDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSlider>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

namespace Xogram::VideoEditor {
namespace {

// ============================================================================
// Data Model (Sequence Settings, Clips, Transform, Markers, Undo Stack)
// ============================================================================

struct Clip {
	QString path;
	QString label;
	double sourceDuration = 5.0;
	double trimStart = 0.0;
	double trimEnd = 5.0;
	double speed = 1.0;
	bool hasAudio = true;
	int width = 1280;
	int height = 720;
	double sourceFps = 30.0;
	QColor color = QColor(0x3a, 0x62, 0x9e);

	// Per-clip Transform & Fades
	double posX = 0.0;      // -100..+100 (% of canvas)
	double posY = 0.0;      // -100..+100 (% of canvas)
	double scalePct = 100.0;// 10..300%
	double rotateDeg = 0.0; // -180..+180
	double opacityPct = 100.0;
	double fadeInSec = 0.0;
	double fadeOutSec = 0.0;

	// Motion Keyframes (smoothstep Start -> End animation)
	bool animateMotion = false;
	double endScalePct = 118.0;
	double endPosX = 0.0;
	double endPosY = 0.0;
	double endRotateDeg = 0.0;

	// Real decoded PCM peaks (0..1) for timeline waveform
	std::vector<float> peaks;
	// Filmstrip preview thumbnails rendered inside V1 clip bar
	std::vector<QImage> thumbs;

	[[nodiscard]] double outputDuration() const {
		return std::max(0.2, (trimEnd - trimStart) / std::max(0.25, speed));
	}
};

struct OverlayItem {
	QString path;
	QString label;
	QImage image;
	bool isVideo = false;    // true = PiP video layer, false = PNG/meme/sticker
	int trackIndex = 0;      // 0 = V2, 1 = V3, 2 = V4...
	double startSec = 0.0;
	double durationSec = 3.0;
	double sourceDuration = 3.0;
	double trimStart = 0.0;
	double speed = 1.0;
	double posX = 0.0;       // -100..+100 (% of canvas)
	double posY = 0.0;       // -100..+100 (% of canvas)
	double scalePct = 38.0;  // 5..250%
	double rotateDeg = 0.0;  // -180..+180
	double opacityPct = 100.0;
	QColor color = QColor(0x6d, 0x3e, 0xa8);
};

struct VideoTrackInfo {
	QString name;
	bool visible = true;
};

struct AudioTrackInfo {
	QString name;
	int volumePct = 100;
	bool muted = false;
	bool solo = false;
};

struct AudioClip {
	QString path;
	QString label;
	int audioStreamIndex = -1; // exact libavformat stream index (multi-track OBS!)
	int trackIndex = 0;        // 0 = A1, 1 = A2, 2 = A3...
	double startSec = 0.0;
	double sourceDuration = 5.0;
	double trimStart = 0.0;
	double trimEnd = 5.0;
	double speed = 1.0;
	int volumePct = 100;
	QColor color = QColor(0x25, 0x6f, 0x5c);
	std::vector<float> peaks;

	[[nodiscard]] double outputDuration() const {
		return std::max(0.15, (trimEnd - trimStart) / std::max(0.25, speed));
	}
};

struct Marker {
	double time = 0.0;
	QString label;
	QColor color = QColor(0xf5, 0xa6, 0x23);
};

enum class TransitionKind {
	Cut,
	Crossfade,
	FadeBlack,
	SlideLeft,
	WipeLeft,
	CircleOpen,
};

enum class LookPreset {
	None,
	Cinematic,
	CyberNeon,
	VhsSignal,
	GlitchRgb,
	CameraShake,
	ZoomPulse,
	FlashBeat,
	Thermal,
	Pixel8Bit,
	PsxRetro,
	DeepGlow,
	Comic,
	BwFilm,
	VintageWarm,
	ColdTeal,
	HighContrast,
	MirrorX,
	MirrorQuad,
	Invert,
};

enum class AudioPreset {
	Clean,
	StudioVoice,
	BassBoost,
	SafeEarrape,
	Chipmunk,
	DemonDeep,
	Robot,
	Telephone,
	CaveEcho,
	SlowedReverb,
	Bitcrusher8Bit,
	Underwater,
	Megaphone,
};

enum class ExportPreset {
	Mp4Standard,
	TelegramRound,
	VideoSticker,
	Shorts916,
	CustomSequence,
};

enum class TimelineTool {
	Select,
	Razor,
	RateStretch,
};

struct Project {
	// Sequence / Composition settings
	int compWidth = 1280;
	int compHeight = 720;
	int compFps = 30;      // 24, 25, 30, 48, 60
	int exportCrf = 21;    // 16..32
	int bgFillMode = 0;    // 0=Black, 1=Blurred BG, 2=Dark Slate

	// Dynamic multi-track architecture (V1 + V2..Vn overlays/PiP + A1..An audio)
	std::vector<VideoTrackInfo> extraVideoTracks = { { u"PiP / Memes"_q, true } };
	std::vector<AudioTrackInfo> audioTracks = {
		{ u"Audio 1"_q, 100, false, false },
		{ u"Music / SFX"_q, 85, false, false },
	};
	std::vector<Clip> clips;
	std::vector<OverlayItem> overlays;
	std::vector<AudioClip> audioClips;
	std::vector<Marker> markers;
	int selectedClip = -1;
	int selectedOverlay = -1;
	int selectedAudioClip = -1;
	double playhead = 0.0;

	// Transitions & global transform
	TransitionKind transition = TransitionKind::Cut;
	double transitionDur = 0.4;
	int transformMode = 0; // 0=none, 1=flipH, 2=rot90, 3=rot180, 4=rot270

	// CapCut Visual Effects & Color Grading + Posterize Time
	LookPreset look = LookPreset::None;
	int lookIntensity = 85; // 0..100%
	int posterizeFps = 0; // 0=sequence fps, 15, 12, 8, 6
	int brightness = 0;   // -50..50
	int contrast = 0;     // -50..50
	int saturation = 0;   // -100..100
	int temperature = 0;  // -50..50
	bool chromaticSplit = false;
	bool filmGrain = false;
	bool vignette = false;

	// Audio & BGM
	AudioPreset audioPreset = AudioPreset::Clean;
	int origVolumePct = 100;
	bool muteClipAudio = false;
	QString bgmPath;
	int bgmVolumePct = 45;
	bool muteBgm = false;
	std::vector<float> bgmPeaks;

	// Titles
	QString titleText;
	int titlePosition = 3; // 0=off, 1=top, 2=center, 3=bottom
	int titleStyle = 0;    // 0=white bold, 1=yellow meme, 2=cyan cyber

	// Export preset
	ExportPreset exportPreset = ExportPreset::Mp4Standard;

	[[nodiscard]] double mainTrackDuration() const {
		if (clips.empty()) return 0.0;
		const bool xfade = (clips.size() > 1 && transition != TransitionKind::Cut);
		double t = clips[0].outputDuration();
		for (size_t i = 1; i < clips.size(); ++i) {
			const double d = clips[i].outputDuration();
			const double overlap = xfade
				? std::min(transitionDur, std::min(t * 0.45, d * 0.45))
				: 0.0;
			t = std::max(0.0, t - overlap) + d;
		}
		return t;
	}

	[[nodiscard]] double totalDuration() const {
		double t = mainTrackDuration();
		for (const auto &ov : overlays) {
			t = std::max(t, ov.startSec + ov.durationSec);
		}
		for (const auto &ac : audioClips) {
			t = std::max(t, ac.startSec + ac.outputDuration());
		}
		return t;
	}
};

// ============================================================================
// 100% In-Process libavformat / libavcodec / libswscale / libswresample Engine
// (ZERO external ffmpeg / ffprobe binaries required!)
// ============================================================================

[[nodiscard]] QString OutputDir() {
	const auto dir = QDir::tempPath() + u"/xogram-motion"_q;
	QDir().mkpath(dir);
	return dir;
}

[[nodiscard]] QString FormatTimecode(double sec, int fps = 30) {
	sec = std::max(0.0, sec);
	fps = std::max(1, fps);
	const int totalFrames = int(std::round(sec * fps));
	const int ff = totalFrames % fps;
	const int totalSec = totalFrames / fps;
	const int ss = totalSec % 60;
	const int mm = (totalSec / 60) % 60;
	const int hh = totalSec / 3600;
	return u"%1:%2:%3:%4"_q
		.arg(hh, 2, 10, QChar('0'))
		.arg(mm, 2, 10, QChar('0'))
		.arg(ss, 2, 10, QChar('0'))
		.arg(ff, 2, 10, QChar('0'));
}

[[nodiscard]] QString FormatShortTime(double sec) {
	sec = std::max(0.0, sec);
	const int m = int(sec) / 60;
	const double s = sec - m * 60;
	return u"%1:%2"_q.arg(m, 2, 10, QChar('0')).arg(s, 4, 'f', 1, QChar('0'));
}

[[nodiscard]] QColor ClipColorForIndex(int idx) {
	static const QColor kColors[] = {
		QColor(0x3a, 0x62, 0x9e),
		QColor(0x47, 0x57, 0x9c),
		QColor(0x33, 0x70, 0x8f),
		QColor(0x5b, 0x4f, 0x96),
		QColor(0x39, 0x6e, 0x76),
	};
	return kColors[std::abs(idx) % 5];
}

// Persistent in-process frame decoder per source file for smooth 30-60 FPS playback!
class NativeVideoDecoder {
public:
	explicit NativeVideoDecoder(const QString &path) : _path(path) {
		open();
	}
	~NativeVideoDecoder() {
		close();
	}

	[[nodiscard]] bool isValid() const { return _fmt != nullptr && _dec != nullptr; }

	[[nodiscard]] QImage decodeAt(double sec, int maxW) {
		if (!isValid()) return QImage();
		sec = std::max(0.0, sec);

		// Fast path: if requested timestamp is close ahead of current frame, decode sequentially!
		const bool needSeek = (!_hasFrame || sec < _lastPtsSec - 0.04 || sec > _lastPtsSec + 0.45);
		if (needSeek) {
			const auto tb = _fmt->streams[_streamIdx]->time_base;
			const int64_t ts = av_rescale_q(
				int64_t(sec * AV_TIME_BASE),
				AVRational{ 1, AV_TIME_BASE },
				tb);
			av_seek_frame(_fmt, _streamIdx, std::max<int64_t>(0, ts), AVSEEK_FLAG_BACKWARD);
			avcodec_flush_buffers(_dec);
			_hasFrame = false;
			_lastPtsSec = -1.0;
		} else if (std::abs(sec - _lastPtsSec) < 0.012 && !_cachedImage.isNull() && _cachedMaxW == maxW) {
			return _cachedImage;
		}

		AVFrame *bestFrame = av_frame_alloc();
		bool gotBest = false;
		int decodedFrames = 0;

		while (decodedFrames < 90 && av_read_frame(_fmt, _pkt) >= 0) {
			if (_pkt->stream_index == _streamIdx) {
				if (avcodec_send_packet(_dec, _pkt) == 0) {
					while (avcodec_receive_frame(_dec, _frame) == 0) {
						++decodedFrames;
						const int64_t pts = (_frame->best_effort_timestamp != AV_NOPTS_VALUE)
							? _frame->best_effort_timestamp
							: _frame->pts;
						const double ptsSec = (pts != AV_NOPTS_VALUE)
							? (pts * av_q2d(_fmt->streams[_streamIdx]->time_base))
							: sec;
						av_frame_unref(bestFrame);
						av_frame_ref(bestFrame, _frame);
						gotBest = true;
						_lastPtsSec = ptsSec;
						_hasFrame = true;
						if (ptsSec >= sec - 0.015) {
							av_packet_unref(_pkt);
							goto done_decode;
						}
					}
				}
			}
			av_packet_unref(_pkt);
		}
done_decode:
		if (gotBest) {
			_cachedImage = convertToImage(bestFrame, maxW);
			_cachedMaxW = maxW;
		}
		av_frame_free(&bestFrame);
		return _cachedImage;
	}

private:
	void open() {
		const auto utf8 = _path.toUtf8();
		if (avformat_open_input(&_fmt, utf8.constData(), nullptr, nullptr) != 0) {
			return;
		}
		if (avformat_find_stream_info(_fmt, nullptr) < 0) {
			close();
			return;
		}
		const AVCodec *codec = nullptr;
		_streamIdx = av_find_best_stream(_fmt, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
		if (_streamIdx < 0 || !codec) {
			close();
			return;
		}
		_dec = avcodec_alloc_context3(codec);
		if (!_dec
			|| avcodec_parameters_to_context(_dec, _fmt->streams[_streamIdx]->codecpar) < 0) {
			close();
			return;
		}
		_dec->thread_count = 2;
		if (avcodec_open2(_dec, codec, nullptr) < 0) {
			close();
			return;
		}
		_pkt = av_packet_alloc();
		_frame = av_frame_alloc();
	}

	void close() {
		if (_sws) { sws_freeContext(_sws); _sws = nullptr; }
		if (_frame) { av_frame_free(&_frame); }
		if (_pkt) { av_packet_free(&_pkt); }
		if (_dec) { avcodec_free_context(&_dec); }
		if (_fmt) { avformat_close_input(&_fmt); }
	}

	[[nodiscard]] QImage convertToImage(AVFrame *f, int maxW) {
		const int srcW = f->width;
		const int srcH = f->height;
		if (srcW <= 0 || srcH <= 0) return QImage();
		int dstW = srcW;
		int dstH = srcH;
		if (maxW > 0 && srcW > maxW) {
			dstW = maxW & ~1;
			dstH = std::max(2, int(std::lround(double(srcH) * dstW / srcW)) & ~1);
		}
		if (!_sws || _swsSrcW != srcW || _swsSrcH != srcH || _swsDstW != dstW || _swsDstH != dstH || _swsFmt != f->format) {
			if (_sws) sws_freeContext(_sws);
			_sws = sws_getContext(
				srcW, srcH, AVPixelFormat(f->format),
				dstW, dstH, AV_PIX_FMT_RGBA,
				SWS_BILINEAR, nullptr, nullptr, nullptr);
			_swsSrcW = srcW; _swsSrcH = srcH;
			_swsDstW = dstW; _swsDstH = dstH;
			_swsFmt = f->format;
		}
		if (!_sws) return QImage();
		QImage img(dstW, dstH, QImage::Format_RGBA8888);
		uint8_t *dstData[4] = { img.bits(), nullptr, nullptr, nullptr };
		int dstLinesize[4] = { int(img.bytesPerLine()), 0, 0, 0 };
		sws_scale(_sws, f->data, f->linesize, 0, srcH, dstData, dstLinesize);
		return img;
	}

	QString _path;
	AVFormatContext *_fmt = nullptr;
	AVCodecContext *_dec = nullptr;
	AVPacket *_pkt = nullptr;
	AVFrame *_frame = nullptr;
	SwsContext *_sws = nullptr;
	int _streamIdx = -1;
	int _swsSrcW = 0, _swsSrcH = 0, _swsDstW = 0, _swsDstH = 0, _swsFmt = -1;
	bool _hasFrame = false;
	double _lastPtsSec = -1.0;
	QImage _cachedImage;
	int _cachedMaxW = 0;
};

// Extract real normalized PCM audio peaks (0..1) for a specific audio stream (or best audio stream).
[[nodiscard]] std::vector<float> ExtractAudioPeaksNative(const QString &path, int buckets = 96, int forcedStreamIdx = -1) {
	std::vector<float> peaks(buckets, 0.f);
	AVFormatContext *fmt = nullptr;
	const auto utf8 = path.toUtf8();
	if (avformat_open_input(&fmt, utf8.constData(), nullptr, nullptr) != 0) {
		return peaks;
	}
	if (avformat_find_stream_info(fmt, nullptr) < 0) {
		avformat_close_input(&fmt);
		return peaks;
	}
	const AVCodec *codec = nullptr;
	int aIdx = -1;
	if (forcedStreamIdx >= 0 && forcedStreamIdx < int(fmt->nb_streams)
		&& fmt->streams[forcedStreamIdx]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
		aIdx = forcedStreamIdx;
		codec = avcodec_find_decoder(fmt->streams[aIdx]->codecpar->codec_id);
	} else {
		aIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
	}
	if (aIdx < 0 || !codec) {
		avformat_close_input(&fmt);
		return peaks;
	}
	AVCodecContext *dec = avcodec_alloc_context3(codec);
	if (!dec || avcodec_parameters_to_context(dec, fmt->streams[aIdx]->codecpar) < 0 || avcodec_open2(dec, codec, nullptr) < 0) {
		if (dec) avcodec_free_context(&dec);
		avformat_close_input(&fmt);
		return peaks;
	}

	SwrContext *swr = nullptr;
	AVChannelLayout outL, inL;
	av_channel_layout_default(&outL, 1);
	if (dec->ch_layout.nb_channels > 0) av_channel_layout_copy(&inL, &dec->ch_layout);
	else av_channel_layout_default(&inL, 1);

	if (swr_alloc_set_opts2(&swr, &outL, AV_SAMPLE_FMT_FLT, 8000, &inL, dec->sample_fmt, std::max(8000, dec->sample_rate), 0, nullptr) == 0
		&& swr && swr_init(swr) == 0) {
		AVPacket *pkt = av_packet_alloc();
		AVFrame *frame = av_frame_alloc();
		std::vector<float> mono;
		mono.reserve(8000 * 30);
		while (av_read_frame(fmt, pkt) >= 0) {
			if (pkt->stream_index == aIdx && avcodec_send_packet(dec, pkt) == 0) {
				while (avcodec_receive_frame(dec, frame) == 0) {
					const int outN = int(av_rescale_rnd(frame->nb_samples, 8000, std::max(8000, dec->sample_rate), AV_ROUND_UP)) + 16;
					const size_t old = mono.size();
					mono.resize(old + size_t(outN));
					uint8_t *dst = reinterpret_cast<uint8_t*>(mono.data() + old);
					const int got = swr_convert(swr, &dst, outN, const_cast<const uint8_t**>(frame->extended_data), frame->nb_samples);
					mono.resize(old + size_t(std::max(0, got)));
					if (mono.size() > 8000 * 180) break; // cap at 3 min for instant UI
				}
			}
			av_packet_unref(pkt);
			if (mono.size() > 8000 * 180) break;
		}
		if (!mono.empty()) {
			const size_t step = std::max<size_t>(1, mono.size() / size_t(buckets));
			float globalMax = 0.05f;
			for (int b = 0; b < buckets; ++b) {
				const size_t s = size_t(b) * step;
				const size_t e = std::min(mono.size(), s + step);
				float pk = 0.f;
				for (size_t i = s; i < e; ++i) {
					pk = std::max(pk, std::abs(mono[i]));
				}
				peaks[b] = pk;
				globalMax = std::max(globalMax, pk);
			}
			for (auto &v : peaks) {
				v = std::clamp(v / globalMax, 0.06f, 1.0f);
			}
		}
		av_frame_free(&frame);
		av_packet_free(&pkt);
	}
	av_channel_layout_uninit(&outL);
	av_channel_layout_uninit(&inL);
	if (swr) swr_free(&swr);
	avcodec_free_context(&dec);
	avformat_close_input(&fmt);
	return peaks;
}

struct ProbedAudioStream {
	int streamIndex = -1;
	QString label;
};

// Probes ALL audio tracks inside any video/audio container (e.g. OBS 3-track MKV/MP4!)
[[nodiscard]] std::vector<ProbedAudioStream> ProbeAudioStreamsNative(const QString &path, double *outDuration = nullptr) {
	std::vector<ProbedAudioStream> streams;
	AVFormatContext *fmt = nullptr;
	const auto utf8 = path.toUtf8();
	if (avformat_open_input(&fmt, utf8.constData(), nullptr, nullptr) != 0) {
		return streams;
	}
	if (avformat_find_stream_info(fmt, nullptr) < 0) {
		avformat_close_input(&fmt);
		return streams;
	}
	double dur = (fmt->duration != AV_NOPTS_VALUE) ? (double(fmt->duration) / AV_TIME_BASE) : 0.0;
	int num = 0;
	for (unsigned i = 0; i < fmt->nb_streams; ++i) {
		const auto *st = fmt->streams[i];
		if (st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;
		++num;
		if (dur <= 0.05 && st->duration != AV_NOPTS_VALUE) {
			dur = st->duration * av_q2d(st->time_base);
		}
		QString lbl;
		if (const auto *tag = av_dict_get(st->metadata, "title", nullptr, 0); tag && tag->value && *tag->value) {
			lbl = QString::fromUtf8(tag->value).trimmed();
		} else if (const auto *lang = av_dict_get(st->metadata, "language", nullptr, 0); lang && lang->value && *lang->value && QByteArray(lang->value) != "und") {
			lbl = u"Track %1 (%2)"_q.arg(num).arg(QString::fromUtf8(lang->value));
		} else {
			lbl = u"Track %1"_q.arg(num);
		}
		streams.push_back({ int(i), lbl });
	}
	avformat_close_input(&fmt);
	if (outDuration) *outDuration = (dur > 0.05) ? dur : 3.0;
	return streams;
}

// 100% In-process media probe (ZERO ffprobe CLI!)
[[nodiscard]] bool ProbeMediaNative(const QString &path, Clip &out) {
	out.path = path;
	out.label = QFileInfo(path).completeBaseName();
	AVFormatContext *fmt = nullptr;
	const auto utf8 = path.toUtf8();
	if (avformat_open_input(&fmt, utf8.constData(), nullptr, nullptr) != 0) {
		return false;
	}
	if (avformat_find_stream_info(fmt, nullptr) < 0) {
		avformat_close_input(&fmt);
		return false;
	}
	double dur = (fmt->duration != AV_NOPTS_VALUE) ? (double(fmt->duration) / AV_TIME_BASE) : 0.0;
	int w = 0, h = 0;
	double fps = 30.0;
	bool hasAudio = false;
	for (unsigned i = 0; i < fmt->nb_streams; ++i) {
		const auto *st = fmt->streams[i];
		if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && w == 0) {
			w = st->codecpar->width;
			h = st->codecpar->height;
			if (st->avg_frame_rate.num > 0 && st->avg_frame_rate.den > 0) {
				fps = av_q2d(st->avg_frame_rate);
			}
			if (dur <= 0.05 && st->duration != AV_NOPTS_VALUE) {
				dur = st->duration * av_q2d(st->time_base);
			}
		} else if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
			hasAudio = true;
		}
	}
	avformat_close_input(&fmt);
	if (w <= 0 || h <= 0) {
		return false;
	}
	if (dur <= 0.05) dur = 3.0;
	out.sourceDuration = dur;
	out.trimStart = 0.0;
	out.trimEnd = dur;
	out.hasAudio = hasAudio;
	out.width = w;
	out.height = h;
	out.sourceFps = std::clamp(fps, 6.0, 120.0);
	out.peaks = hasAudio ? ExtractAudioPeaksNative(path, 96) : std::vector<float>();
	return true;
}

// ============================================================================
// Live WYSIWYG Color Grading, Overdrive FX, Transform & Transitions Engine
// (Shared 1:1 between Program Monitor AND In-Process Native Exporter!)
// ============================================================================

[[nodiscard]] QString LookName(LookPreset p) {
	switch (p) {
	case LookPreset::None: return u"Original"_q;
	case LookPreset::Cinematic: return u"Cinema"_q;
	case LookPreset::CyberNeon: return u"Cyber Neon"_q;
	case LookPreset::VhsSignal: return u"VHS 90s"_q;
	case LookPreset::GlitchRgb: return u"Glitch RGB"_q;
	case LookPreset::CameraShake: return u"Shake"_q;
	case LookPreset::ZoomPulse: return u"Zoom Pulse"_q;
	case LookPreset::FlashBeat: return u"Flash Beat"_q;
	case LookPreset::Thermal: return u"Thermal"_q;
	case LookPreset::Pixel8Bit: return u"8-Bit Pixel"_q;
	case LookPreset::PsxRetro: return u"PSX Lo-Fi"_q;
	case LookPreset::DeepGlow: return u"Dream Glow"_q;
	case LookPreset::Comic: return u"Comic"_q;
	case LookPreset::BwFilm: return u"B&W Noir"_q;
	case LookPreset::VintageWarm: return u"Warm Gold"_q;
	case LookPreset::ColdTeal: return u"Cold Teal"_q;
	case LookPreset::HighContrast: return u"Punchy"_q;
	case LookPreset::MirrorX: return u"Mirror X"_q;
	case LookPreset::MirrorQuad: return u"Mirror 4×"_q;
	case LookPreset::Invert: return u"Negative"_q;
	}
	return u"Original"_q;
}

[[nodiscard]] QString AudioPresetName(AudioPreset p) {
	switch (p) {
	case AudioPreset::Clean: return u"Clean (Original)"_q;
	case AudioPreset::StudioVoice: return u"Studio Voice Polish"_q;
	case AudioPreset::BassBoost: return u"Bass Boost (Safe Limiter)"_q;
	case AudioPreset::SafeEarrape: return u"Meme Overdrive (Brickwall)"_q;
	case AudioPreset::Chipmunk: return u"Chipmunk Pitch Up"_q;
	case AudioPreset::DemonDeep: return u"Demon Deep Voice"_q;
	case AudioPreset::Robot: return u"Robot Vocoder"_q;
	case AudioPreset::Telephone: return u"Old Telephone"_q;
	case AudioPreset::CaveEcho: return u"Cave Reverb Echo"_q;
	case AudioPreset::SlowedReverb: return u"Slowed + Reverb"_q;
	case AudioPreset::Bitcrusher8Bit: return u"8-Bit Retro Crush"_q;
	case AudioPreset::Underwater: return u"Underwater Muffled"_q;
	case AudioPreset::Megaphone: return u"Megaphone Bullhorn"_q;
	}
	return u"Clean"_q;
}

[[nodiscard]] QString TransitionName(TransitionKind t) {
	switch (t) {
	case TransitionKind::Cut: return u"Hard Cut"_q;
	case TransitionKind::Crossfade: return u"Crossfade (Dissolve)"_q;
	case TransitionKind::FadeBlack: return u"Fade Through Black"_q;
	case TransitionKind::SlideLeft: return u"Slide Left"_q;
	case TransitionKind::WipeLeft: return u"Wipe Left"_q;
	case TransitionKind::CircleOpen: return u"Circle Open"_q;
	}
	return u"Hard Cut"_q;
}

[[nodiscard]] QString ExportPresetName(ExportPreset p) {
	switch (p) {
	case ExportPreset::Mp4Standard: return u"MP4 Video (H.264 / AAC)"_q;
	case ExportPreset::TelegramRound: return u"Telegram Round Video (1:1, 480px)"_q;
	case ExportPreset::VideoSticker: return u"Telegram Video Sticker (512px WebM ≤3s)"_q;
	case ExportPreset::Shorts916: return u"Shorts / Reels (9:16 Blurred BG)"_q;
	case ExportPreset::CustomSequence: return u"Custom Sequence Settings (MP4)"_q;
	}
	return u"MP4 Video"_q;
}

void ApplyLiveFxToImage(QImage &img, const Project &proj, int frameSeed) {
	if (img.isNull()) return;
	if (img.format() != QImage::Format_RGBA8888) {
		img = img.convertToFormat(QImage::Format_RGBA8888);
	}
	const int w = img.width();
	const int h = img.height();
	const float fxMix = std::clamp(proj.lookIntensity / 100.0f, 0.0f, 1.0f);

	// Spatial / CapCut motion FX first
	if (proj.look == LookPreset::CameraShake && fxMix > 0.01f) {
		const double amp = std::max(3.0, std::min(w, h) * 0.032) * fxMix;
		const double dx = std::sin(frameSeed * 1.9) * amp;
		const double dy = std::cos(frameSeed * 2.7) * amp * 0.85;
		const double ang = std::sin(frameSeed * 1.3) * 2.2 * fxMix;
		QImage dst(w, h, QImage::Format_RGBA8888);
		dst.fill(Qt::black);
		QPainter sp(&dst);
		sp.setRenderHint(QPainter::SmoothPixmapTransform, true);
		sp.translate(w * 0.5 + dx, h * 0.5 + dy);
		sp.rotate(ang);
		const double sc = 1.0 + 0.08 * fxMix;
		sp.scale(sc, sc);
		sp.drawImage(QRectF(-w * 0.5, -h * 0.5, w, h), img);
		img = std::move(dst);
	} else if (proj.look == LookPreset::ZoomPulse && fxMix > 0.01f) {
		const double beat = std::pow(0.5 + 0.5 * std::sin(frameSeed * 0.42), 2.0);
		const double sc = 1.0 + (0.24 * beat) * fxMix;
		QImage dst(w, h, QImage::Format_RGBA8888);
		dst.fill(Qt::black);
		QPainter sp(&dst);
		sp.setRenderHint(QPainter::SmoothPixmapTransform, true);
		sp.translate(w * 0.5, h * 0.5);
		sp.scale(sc, sc);
		sp.drawImage(QRectF(-w * 0.5, -h * 0.5, w, h), img);
		img = std::move(dst);
	} else if (proj.look == LookPreset::MirrorX) {
		for (int y = 0; y < h; ++y) {
			uint8_t *row = img.scanLine(y);
			for (int x = w / 2; x < w; ++x) {
				const int sx = (w - 1 - x) * 4;
				std::memcpy(row + x * 4, row + sx, 4);
			}
		}
	} else if (proj.look == LookPreset::MirrorQuad) {
		const QImage half = img.scaled(std::max(2, w / 2), std::max(2, h / 2), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
		const QImage flipH = half.mirrored(true, false);
		const QImage flipV = half.mirrored(false, true);
		const QImage flipHV = half.mirrored(true, true);
		QPainter mp(&img);
		mp.drawImage(0, 0, half);
		mp.drawImage(w / 2, 0, flipH);
		mp.drawImage(0, h / 2, flipV);
		mp.drawImage(w / 2, h / 2, flipHV);
	} else if (proj.look == LookPreset::PsxRetro || proj.look == LookPreset::Pixel8Bit) {
		const int div = (proj.look == LookPreset::Pixel8Bit)
			? std::max(4, int(std::round(4.0 + 12.0 * fxMix)))
			: std::max(2, int(std::round(2.0 + 3.0 * fxMix)));
		const QImage tiny = img.scaled(std::max(32, w / div), std::max(24, h / div), Qt::IgnoreAspectRatio, Qt::FastTransformation);
		img = tiny.scaled(w, h, Qt::IgnoreAspectRatio, Qt::FastTransformation).convertToFormat(QImage::Format_RGBA8888);
	}

	const bool needColor = (proj.brightness != 0 || proj.contrast != 0 || proj.saturation != 0
		|| proj.temperature != 0 || proj.look != LookPreset::None || proj.vignette || proj.filmGrain);
	if (needColor) {
		const float br = proj.brightness * 2.2f;
		const float ct = 1.0f + proj.contrast / 85.0f;
		const float sat = std::max(0.0f, 1.0f + proj.saturation / 100.0f);
		const float tempR = proj.temperature * 0.65f;
		const float tempB = -proj.temperature * 0.65f;
		const float cx = w * 0.5f;
		const float cy = h * 0.5f;
		const float invMaxR2 = 1.0f / std::max(1.0f, cx * cx + cy * cy);
		const bool doGrain = proj.filmGrain || proj.look == LookPreset::VhsSignal || proj.look == LookPreset::BwFilm;
		const float flashAmt = (proj.look == LookPreset::FlashBeat)
			? (std::pow(std::max(0.0f, float(std::sin(frameSeed * 0.52))), 4.0f) * 140.0f * fxMix)
			: 0.0f;
		uint32_t rng = uint32_t(frameSeed * 2654435761u + 1337u);

		for (int y = 0; y < h; ++y) {
			uint8_t *row = img.scanLine(y);
			const float dy = y - cy;
			const bool scanline = (proj.look == LookPreset::VhsSignal || proj.look == LookPreset::GlitchRgb) && (y % 3 == 0);
			for (int x = 0; x < w; ++x) {
				uint8_t *px = row + x * 4;
				float r = px[0], g = px[1], b = px[2];

				// Grading
				r = (r - 128.f) * ct + 128.f + br + tempR;
				g = (g - 128.f) * ct + 128.f + br;
				b = (b - 128.f) * ct + 128.f + br + tempB;
				if (std::abs(sat - 1.f) > 0.01f) {
					const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
					r = luma + (r - luma) * sat;
					g = luma + (g - luma) * sat;
					b = luma + (b - luma) * sat;
				}
				const float origR = r, origG = g, origB = b;

				// 20 CapCut Visual Looks & Effects
				switch (proj.look) {
				case LookPreset::Cinematic: {
					const float l = (r + g + b) / 765.f;
					r = (r - 128.f) * 1.12f + 128.f + l * 16.f - 6.f;
					g = (g - 128.f) * 1.10f + 128.f;
					b = (b - 128.f) * 1.12f + 128.f + (1.f - l) * 20.f - 8.f;
				} break;
				case LookPreset::CyberNeon:
					r = (r - 128.f) * 1.24f + 138.f;
					g = (g - 128.f) * 1.14f + 122.f;
					b = (b - 128.f) * 1.28f + 150.f;
					break;
				case LookPreset::ColdTeal:
					r = r * 0.86f - 6.f;
					g = g * 1.04f + 4.f;
					b = b * 1.22f + 16.f;
					break;
				case LookPreset::BwFilm: {
					const float l = (0.299f * r + 0.587f * g + 0.114f * b - 128.f) * 1.28f + 122.f;
					r = g = b = l;
				} break;
				case LookPreset::VintageWarm: {
					const float nr = 0.393f * r + 0.769f * g + 0.189f * b;
					const float ng = 0.349f * r + 0.686f * g + 0.168f * b;
					const float nb = 0.272f * r + 0.534f * g + 0.131f * b;
					r = nr; g = ng; b = nb;
				} break;
				case LookPreset::Thermal: {
					const float l = std::clamp((0.299f * r + 0.587f * g + 0.114f * b) / 255.f, 0.f, 1.f);
					r = std::min(255.f, l * 460.f);
					g = std::min(255.f, std::abs(l - 0.5f) * 510.f);
					b = std::min(255.f, (1.f - l) * 410.f);
				} break;
				case LookPreset::Comic: {
					r = std::floor(r / 52.f) * 52.f + 16.f;
					g = std::floor(g / 52.f) * 52.f + 16.f;
					b = std::floor(b / 52.f) * 52.f + 16.f;
				} break;
				case LookPreset::HighContrast:
					r = (r - 128.f) * 1.38f + 128.f;
					g = (g - 128.f) * 1.38f + 128.f;
					b = (b - 128.f) * 1.38f + 128.f;
					break;
				case LookPreset::DeepGlow: {
					const float lum = 0.299f * r + 0.587f * g + 0.114f * b;
					const float bloom = (lum > 150.f) ? ((lum - 150.f) * 0.55f) : 0.f;
					r = r * 1.08f + bloom + 8.f;
					g = g * 1.08f + bloom + 8.f;
					b = b * 1.14f + bloom + 14.f;
				} break;
				case LookPreset::FlashBeat:
					r += flashAmt; g += flashAmt; b += flashAmt;
					break;
				case LookPreset::Invert:
					r = 255.f - r; g = 255.f - g; b = 255.f - b;
					break;
				case LookPreset::VhsSignal:
				case LookPreset::GlitchRgb:
					if (scanline) { r *= 0.80f; g *= 0.80f; b *= 0.80f; }
					break;
				default: break;
				}

				if (proj.look != LookPreset::None && fxMix < 0.99f) {
					r = origR + (r - origR) * fxMix;
					g = origG + (g - origG) * fxMix;
					b = origB + (b - origB) * fxMix;
				}

				if (doGrain) {
					rng = rng * 1664525u + 1013904223u;
					const float n = (float(int(rng >> 24) - 128)) * 0.16f;
					r += n; g += n; b += n;
				}
				if (proj.vignette) {
					const float dx = x - cx;
					const float vig = 1.0f - 0.58f * std::min(1.0f, (dx * dx + dy * dy) * invMaxR2);
					r *= vig; g *= vig; b *= vig;
				}

				px[0] = uint8_t(std::clamp(int(r), 0, 255));
				px[1] = uint8_t(std::clamp(int(g), 0, 255));
				px[2] = uint8_t(std::clamp(int(b), 0, 255));
			}
		}
	}

	// RGB Chromatic Split / Glitch wave
	if (proj.chromaticSplit || proj.look == LookPreset::VhsSignal || proj.look == LookPreset::GlitchRgb) {
		const int baseShift = std::max(2, int(std::round((w / (proj.look == LookPreset::GlitchRgb ? 65.0 : 150.0)) * fxMix)));
		QImage copy = img.copy();
		for (int y = 0; y < h; ++y) {
			const uint8_t *src = copy.constScanLine(y);
			uint8_t *dst = img.scanLine(y);
			const int rowShift = (proj.look == LookPreset::GlitchRgb)
				? int(std::round(baseShift * (0.6 + 0.9 * std::sin(frameSeed * 0.85 + y * 0.045))))
				: baseShift;
			for (int x = 0; x < w; ++x) {
				const int lx = std::clamp(x - rowShift, 0, w - 1) * 4;
				const int rx = std::clamp(x + rowShift, 0, w - 1) * 4;
				dst[x * 4 + 0] = src[lx + 0];
				dst[x * 4 + 2] = src[rx + 2];
			}
		}
	}
}

[[nodiscard]] QSize EffectiveOutputSize(const Project &proj) {
	if (proj.exportPreset == ExportPreset::TelegramRound) {
		return QSize(480, 480);
	}
	if (proj.exportPreset == ExportPreset::VideoSticker) {
		return QSize(512, 512);
	}
	if (proj.exportPreset == ExportPreset::Shorts916) {
		return QSize(720, 1280);
	}
	if (proj.exportPreset == ExportPreset::CustomSequence) {
		return QSize(std::max(64, proj.compWidth & ~1), std::max(64, proj.compHeight & ~1));
	}
	return QSize(std::max(64, proj.compWidth & ~1), std::max(64, proj.compHeight & ~1));
}

void DrawClipIntoCanvas(
		QPainter &p,
		const QRectF &canvasRect,
		const QImage &src,
		const Clip &clip,
		const Project &proj,
		double localTimeInClip,
		double extraOpacity = 1.0) {
	if (src.isNull()) return;
	double fade = 1.0;
	const double dur = clip.outputDuration();
	if (clip.fadeInSec > 0.01 && localTimeInClip < clip.fadeInSec) {
		fade *= std::clamp(localTimeInClip / clip.fadeInSec, 0.0, 1.0);
	}
	if (clip.fadeOutSec > 0.01 && (dur - localTimeInClip) < clip.fadeOutSec) {
		fade *= std::clamp((dur - localTimeInClip) / clip.fadeOutSec, 0.0, 1.0);
	}
	const double op = std::clamp((clip.opacityPct / 100.0) * fade * extraOpacity, 0.0, 1.0);
	if (op <= 0.005) return;

	// Optional Blurred BG fill (for Shorts 9:16 or bgFillMode == 1)
	if (proj.exportPreset == ExportPreset::Shorts916 || proj.bgFillMode == 1) {
		p.save();
		p.setOpacity(op * 0.35);
		const auto bgSmall = src.scaled(64, 64, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
		const auto bgBig = bgSmall.scaled(canvasRect.size().toSize(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
		p.drawImage(canvasRect.center() - QPointF(bgBig.width() * 0.5, bgBig.height() * 0.5), bgBig);
		p.restore();
	}

	p.save();
	p.setOpacity(op);
	double curPosX = clip.posX;
	double curPosY = clip.posY;
	double curScale = clip.scalePct;
	double curRot = clip.rotateDeg;
	if (clip.animateMotion && dur > 0.05) {
		const double lin = std::clamp(localTimeInClip / dur, 0.0, 1.0);
		const double u = lin * lin * (3.0 - 2.0 * lin); // Smoothstep ease-in-out
		curPosX = clip.posX + (clip.endPosX - clip.posX) * u;
		curPosY = clip.posY + (clip.endPosY - clip.posY) * u;
		curScale = clip.scalePct + (clip.endScalePct - clip.scalePct) * u;
		curRot = clip.rotateDeg + (clip.endRotateDeg - clip.rotateDeg) * u;
	}
	p.translate(
		canvasRect.center().x() + (curPosX / 100.0) * canvasRect.width(),
		canvasRect.center().y() + (curPosY / 100.0) * canvasRect.height());

	double rot = curRot;
	double sx = curScale / 100.0;
	double sy = sx;
	if (proj.transformMode == 1) sx = -sx;
	else if (proj.transformMode == 2) rot += 90.0;
	else if (proj.transformMode == 3) rot += 180.0;
	else if (proj.transformMode == 4) rot -= 90.0;
	p.rotate(rot);
	p.scale(sx, sy);

	const Qt::AspectRatioMode arMode = (proj.exportPreset == ExportPreset::TelegramRound)
		? Qt::KeepAspectRatioByExpanding
		: Qt::KeepAspectRatio;
	const QSizeF fit = QSizeF(src.size()).scaled(canvasRect.size(), arMode);
	p.drawImage(QRectF(-fit.width() * 0.5, -fit.height() * 0.5, fit.width(), fit.height()), src);
	p.restore();
}

// Shared WYSIWYG Frame Compositor (renders exact timeline frame with transitions, FX, titles!)
[[nodiscard]] QImage RenderCompositeFrame(
		const Project &proj,
		double timelineSec,
		int outW,
		int outH,
		std::map<QString, std::unique_ptr<NativeVideoDecoder>> &decoders) {
	// Posterize Time quantization
	if (proj.posterizeFps > 0) {
		timelineSec = std::floor(timelineSec * proj.posterizeFps) / double(proj.posterizeFps);
	}

	QImage canvas(outW, outH, QImage::Format_RGBA8888);
	canvas.fill((proj.bgFillMode == 2) ? QColor(0x14, 0x16, 0x1c) : QColor(0, 0, 0));
	if (proj.clips.empty()) {
		return canvas;
	}

	auto getDec = [&](const QString &path) -> NativeVideoDecoder * {
		auto &ptr = decoders[path];
		if (!ptr) {
			ptr = std::make_unique<NativeVideoDecoder>(path);
		}
		return ptr.get();
	};

	const bool useTrans = (proj.clips.size() > 1 && proj.transition != TransitionKind::Cut);
	struct Span {
		int idx = 0;
		double start = 0.0;
		double end = 0.0;
	};
	std::vector<Span> spans;
	double acc = 0.0;
	for (int i = 0; i < int(proj.clips.size()); ++i) {
		const double d = proj.clips[i].outputDuration();
		const double overlap = (i > 0 && useTrans)
			? std::min(proj.transitionDur, std::min(acc * 0.45, d * 0.45))
			: 0.0;
		const double st = std::max(0.0, acc - overlap);
		spans.push_back({ i, st, st + d });
		acc = st + d;
	}

	// Find active clip(s) at timelineSec (up to 2 during transition overlap!)
	int idxA = -1, idxB = -1;
	double tA = 0.0, tB = 0.0, transAlpha = 0.0;
	for (const auto &sp : spans) {
		if (timelineSec >= sp.start - 1e-4 && timelineSec <= sp.end + 1e-4) {
			if (idxA < 0) {
				idxA = sp.idx;
				tA = std::max(0.0, timelineSec - sp.start);
			} else {
				idxB = sp.idx;
				tB = std::max(0.0, timelineSec - sp.start);
				const double ovLen = std::max(0.05, spans[idxA].end - sp.start);
				transAlpha = std::clamp((timelineSec - sp.start) / ovLen, 0.0, 1.0);
				break;
			}
		}
	}
	if (idxA < 0) {
		idxA = int(proj.clips.size()) - 1;
		tA = proj.clips[idxA].outputDuration();
	}

	const int maxDecW = std::max(outW, outH);
	QPainter p(&canvas);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);
	const QRectF rect(0, 0, outW, outH);

	const auto &cA = proj.clips[idxA];
	const double srcA = std::clamp(cA.trimStart + tA * cA.speed, cA.trimStart, cA.trimEnd);
	const QImage fA = getDec(cA.path)->decodeAt(srcA, maxDecW);

	if (idxB < 0) {
		DrawClipIntoCanvas(p, rect, fA, cA, proj, tA, 1.0);
	} else {
		const auto &cB = proj.clips[idxB];
		const double srcB = std::clamp(cB.trimStart + tB * cB.speed, cB.trimStart, cB.trimEnd);
		const QImage fB = getDec(cB.path)->decodeAt(srcB, maxDecW);

		switch (proj.transition) {
		case TransitionKind::FadeBlack:
			if (transAlpha < 0.5) {
				DrawClipIntoCanvas(p, rect, fA, cA, proj, tA, 1.0 - transAlpha * 2.0);
			} else {
				DrawClipIntoCanvas(p, rect, fB, cB, proj, tB, (transAlpha - 0.5) * 2.0);
			}
			break;
		case TransitionKind::SlideLeft: {
			const double dx = transAlpha * outW;
			DrawClipIntoCanvas(p, rect.translated(-dx, 0), fA, cA, proj, tA, 1.0);
			DrawClipIntoCanvas(p, rect.translated(outW - dx, 0), fB, cB, proj, tB, 1.0);
		} break;
		case TransitionKind::WipeLeft: {
			DrawClipIntoCanvas(p, rect, fA, cA, proj, tA, 1.0);
			p.save();
			p.setClipRect(QRectF(0, 0, outW * transAlpha, outH));
			DrawClipIntoCanvas(p, rect, fB, cB, proj, tB, 1.0);
			p.restore();
		} break;
		case TransitionKind::CircleOpen: {
			DrawClipIntoCanvas(p, rect, fA, cA, proj, tA, 1.0);
			p.save();
			QPainterPath cp;
			const double rad = std::hypot(outW, outH) * 0.55 * transAlpha;
			cp.addEllipse(rect.center(), rad, rad);
			p.setClipPath(cp);
			DrawClipIntoCanvas(p, rect, fB, cB, proj, tB, 1.0);
			p.restore();
		} break;
		case TransitionKind::Crossfade:
		case TransitionKind::Cut:
		default:
			DrawClipIntoCanvas(p, rect, fA, cA, proj, tA, 1.0 - transAlpha);
			DrawClipIntoCanvas(p, rect, fB, cB, proj, tB, transAlpha);
			break;
		}
	}
	p.end();

	// Apply live Color Grading + Overdrive FX
	ApplyLiveFxToImage(canvas, proj, int(timelineSec * 30.0));

	// Draw V2..Vn Overlays (Images, Memes, Stickers AND Picture-in-Picture Videos!) in bottom-to-top track order
	if (!proj.overlays.empty()) {
		QPainter op(&canvas);
		op.setRenderHint(QPainter::Antialiasing, true);
		op.setRenderHint(QPainter::SmoothPixmapTransform, true);
		const int numVTracks = std::max(1, int(proj.extraVideoTracks.size()));
		for (int ti = 0; ti < numVTracks; ++ti) {
			if (ti < int(proj.extraVideoTracks.size()) && !proj.extraVideoTracks[ti].visible) {
				continue;
			}
			for (const auto &ov : proj.overlays) {
				if (std::clamp(ov.trackIndex, 0, numVTracks - 1) != ti) continue;
				if (timelineSec < ov.startSec || timelineSec > ov.startSec + ov.durationSec) continue;
				QImage srcImg = ov.image;
				if (ov.isVideo && !ov.path.isEmpty()) {
					const double localT = std::clamp(
						ov.trimStart + (timelineSec - ov.startSec) * std::max(0.25, ov.speed),
						0.0,
						std::max(0.05, ov.sourceDuration));
					const QImage frame = getDec(ov.path)->decodeAt(localT, std::max(outW, outH));
					if (!frame.isNull()) srcImg = frame;
				}
				if (srcImg.isNull()) continue;
				const double alpha = std::clamp(ov.opacityPct / 100.0, 0.0, 1.0);
				if (alpha <= 0.005) continue;
				op.save();
				op.setOpacity(alpha);
				op.translate(
					outW * 0.5 + (ov.posX / 100.0) * outW,
					outH * 0.5 + (ov.posY / 100.0) * outH);
				op.rotate(ov.rotateDeg);
				const double targetSide = std::min(outW, outH) * (std::clamp(ov.scalePct, 5.0, 250.0) / 100.0);
				const QSizeF sz = QSizeF(srcImg.size()).scaled(QSizeF(targetSide, targetSide), Qt::KeepAspectRatio);
				op.drawImage(QRectF(-sz.width() * 0.5, -sz.height() * 0.5, sz.width(), sz.height()), srcImg);
				op.restore();
			}
		}
	}

	// Draw Titles Overlay on top
	if (proj.titlePosition > 0 && !proj.titleText.trimmed().isEmpty()) {
		QPainter tp(&canvas);
		tp.setRenderHint(QPainter::Antialiasing, true);
		QFont tf(u"Sans"_q);
		tf.setBold(true);
		tf.setPixelSize(std::clamp(outH / 13, 18, 84));
		tp.setFont(tf);
		const int flags = Qt::AlignHCenter | ((proj.titlePosition == 1) ? Qt::AlignTop : (proj.titlePosition == 2) ? Qt::AlignVCenter : Qt::AlignBottom);
		const QRect box = canvas.rect().adjusted(outW / 24, outH / 16, -outW / 24, -outH / 16);
		const int bw = std::max(2, outH / 220);
		tp.setPen(Qt::black);
		for (int dx = -bw; dx <= bw; dx += bw) {
			for (int dy = -bw; dy <= bw; dy += bw) {
				if (dx != 0 || dy != 0) tp.drawText(box.translated(dx, dy), flags, proj.titleText.trimmed());
			}
		}
		tp.setPen((proj.titleStyle == 1) ? QColor(0xff, 0xe8, 0x3b) : (proj.titleStyle == 2) ? QColor(0x00, 0xe5, 0xff) : Qt::white);
		tp.drawText(box, flags, proj.titleText.trimmed());
	}

	return canvas;
}

// ============================================================================
// 100% In-Process Zero-Dependency Video + Audio Exporter (libavcodec/libavformat)
// ============================================================================

[[nodiscard]] std::vector<float> DecodeAudioSliceStereo44k(
		const QString &path,
		double startSec,
		double endSec,
		double speed,
		float gain,
		int forcedStreamIdx = -1) {
	std::vector<float> out;
	AVFormatContext *fmt = nullptr;
	const auto utf8 = path.toUtf8();
	if (avformat_open_input(&fmt, utf8.constData(), nullptr, nullptr) != 0) return out;
	if (avformat_find_stream_info(fmt, nullptr) < 0) { avformat_close_input(&fmt); return out; }
	const AVCodec *codec = nullptr;
	int aIdx = -1;
	if (forcedStreamIdx >= 0 && forcedStreamIdx < int(fmt->nb_streams)
		&& fmt->streams[forcedStreamIdx]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
		aIdx = forcedStreamIdx;
		codec = avcodec_find_decoder(fmt->streams[aIdx]->codecpar->codec_id);
	} else {
		aIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
	}
	if (aIdx < 0 || !codec) { avformat_close_input(&fmt); return out; }
	AVCodecContext *dec = avcodec_alloc_context3(codec);
	if (!dec || avcodec_parameters_to_context(dec, fmt->streams[aIdx]->codecpar) < 0 || avcodec_open2(dec, codec, nullptr) < 0) {
		if (dec) avcodec_free_context(&dec);
		avformat_close_input(&fmt);
		return out;
	}

	const auto tb = fmt->streams[aIdx]->time_base;
	if (startSec > 0.05) {
		const int64_t ts = av_rescale_q(int64_t(startSec * AV_TIME_BASE), AVRational{ 1, AV_TIME_BASE }, tb);
		av_seek_frame(fmt, aIdx, std::max<int64_t>(0, ts), AVSEEK_FLAG_BACKWARD);
		avcodec_flush_buffers(dec);
	}

	SwrContext *swr = nullptr;
	AVChannelLayout outL, inL;
	av_channel_layout_default(&outL, 2);
	if (dec->ch_layout.nb_channels > 0) av_channel_layout_copy(&inL, &dec->ch_layout);
	else av_channel_layout_default(&inL, 1);

	const int effRate = std::clamp(int(std::lround(44100.0 / std::clamp(speed, 0.25, 4.0))), 8000, 192000);
	if (swr_alloc_set_opts2(&swr, &outL, AV_SAMPLE_FMT_FLT, effRate, &inL, dec->sample_fmt, std::max(8000, dec->sample_rate), 0, nullptr) == 0
		&& swr && swr_init(swr) == 0) {
		AVPacket *pkt = av_packet_alloc();
		AVFrame *frame = av_frame_alloc();
		while (av_read_frame(fmt, pkt) >= 0) {
			if (pkt->stream_index == aIdx && avcodec_send_packet(dec, pkt) == 0) {
				while (avcodec_receive_frame(dec, frame) == 0) {
					const int64_t pts = (frame->best_effort_timestamp != AV_NOPTS_VALUE) ? frame->best_effort_timestamp : frame->pts;
					const double ptsSec = (pts != AV_NOPTS_VALUE) ? (pts * av_q2d(tb)) : startSec;
					if (ptsSec + 0.1 < startSec) continue;
					if (ptsSec > endSec + 0.05) { av_packet_unref(pkt); goto done_aud; }
					const int outN = int(av_rescale_rnd(frame->nb_samples, effRate, std::max(8000, dec->sample_rate), AV_ROUND_UP)) + 16;
					const size_t old = out.size();
					out.resize(old + size_t(outN) * 2);
					uint8_t *dst = reinterpret_cast<uint8_t*>(out.data() + old);
					const int got = swr_convert(swr, &dst, outN, const_cast<const uint8_t**>(frame->extended_data), frame->nb_samples);
					out.resize(old + size_t(std::max(0, got)) * 2);
				}
			}
			av_packet_unref(pkt);
		}
done_aud:
		av_frame_free(&frame);
		av_packet_free(&pkt);
	}
	for (auto &s : out) {
		s = std::clamp(s * gain, -0.95f, 0.95f);
	}
	av_channel_layout_uninit(&outL);
	av_channel_layout_uninit(&inL);
	if (swr) swr_free(&swr);
	avcodec_free_context(&dec);
	avformat_close_input(&fmt);
	return out;
}

void ApplyInProcessAudioFx(std::vector<float> &interleavedStereo, AudioPreset preset) {
	if (interleavedStereo.empty() || preset == AudioPreset::Clean) return;
	const size_t frames = interleavedStereo.size() / 2;
	float lpL = 0.f, lpR = 0.f;
	std::vector<float> delayBuf(44100 * 2, 0.f);
	size_t delayPos = 0;

	for (size_t i = 0; i < frames; ++i) {
		float l = interleavedStereo[i * 2];
		float r = interleavedStereo[i * 2 + 1];

		switch (preset) {
		case AudioPreset::StudioVoice:
			l = std::tanh(l * 1.35f);
			r = std::tanh(r * 1.35f);
			break;
		case AudioPreset::BassBoost:
			lpL = lpL * 0.96f + l * 0.04f;
			lpR = lpR * 0.96f + r * 0.04f;
			l = std::tanh((l + lpL * 2.8f) * 1.2f);
			r = std::tanh((r + lpR * 2.8f) * 1.2f);
			break;
		case AudioPreset::SafeEarrape:
			lpL = lpL * 0.94f + l * 0.06f;
			lpR = lpR * 0.94f + r * 0.06f;
			l = std::tanh((l + lpL * 3.5f) * 6.0f) * 0.85f;
			r = std::tanh((r + lpR * 3.5f) * 6.0f) * 0.85f;
			break;
		case AudioPreset::Robot: {
			const float mod = std::sin(float(i) * 0.025f);
			l = std::tanh(l * mod * 1.5f);
			r = std::tanh(r * mod * 1.5f);
		} break;
		case AudioPreset::Telephone:
		case AudioPreset::Megaphone: {
			lpL = lpL * 0.72f + l * 0.28f;
			lpR = lpR * 0.72f + r * 0.28f;
			const float drive = (preset == AudioPreset::Megaphone) ? 3.5f : 1.6f;
			l = std::tanh((l - lpL * 0.55f) * drive) * 0.88f;
			r = std::tanh((r - lpR * 0.55f) * drive) * 0.88f;
		} break;
		case AudioPreset::Underwater:
			lpL = lpL * 0.94f + l * 0.06f;
			lpR = lpR * 0.94f + r * 0.06f;
			l = lpL * 1.4f;
			r = lpR * 1.4f;
			break;
		case AudioPreset::Bitcrusher8Bit:
			l = std::round(l * 12.f) / 12.f;
			r = std::round(r * 12.f) / 12.f;
			break;
		case AudioPreset::CaveEcho:
		case AudioPreset::SlowedReverb: {
			const size_t tap = (delayPos + delayBuf.size() - 15000) % delayBuf.size();
			const float dl = delayBuf[tap];
			const float dr = delayBuf[tap + 1];
			delayBuf[delayPos] = l + dl * 0.42f;
			delayBuf[delayPos + 1] = r + dr * 0.42f;
			delayPos = (delayPos + 2) % delayBuf.size();
			l = l * 0.78f + dl * 0.45f;
			r = r * 0.78f + dr * 0.45f;
		} break;
		default: break;
		}

		// Mandatory brickwall safety limiter (-0.5 dB ceiling)
		interleavedStereo[i * 2] = std::clamp(l, -0.94f, 0.94f);
		interleavedStereo[i * 2 + 1] = std::clamp(r, -0.94f, 0.94f);
	}
}

// Shared Multi-Track Audio Mixer (A1..An independent clips + OBS multi-stream tracks + Mute/Solo + FX!)
void MixAllProjectAudioStereo44k(
		const Project &proj,
		double windowStartSec,
		double windowDurSec,
		std::vector<float> &mix) {
	constexpr uint32_t kRate = 44100;
	const double windowEndSec = windowStartSec + windowDurSec;
	bool anySolo = false;
	for (const auto &tr : proj.audioTracks) {
		if (tr.solo) { anySolo = true; break; }
	}
	auto isTrackAudible = [&](int ti) -> float {
		if (ti < 0 || ti >= int(proj.audioTracks.size())) return 1.0f;
		const auto &tr = proj.audioTracks[ti];
		if (tr.muted) return 0.0f;
		if (anySolo && !tr.solo) return 0.0f;
		return float(tr.volumePct) / 100.0f;
	};

	if (!proj.audioClips.empty()) {
		const float masterGain = proj.muteClipAudio ? 0.0f : (float(proj.origVolumePct) / 100.0f);
		if (masterGain > 0.001f) {
			for (const auto &ac : proj.audioClips) {
				const float trGain = isTrackAudible(ac.trackIndex);
				const float gain = masterGain * trGain * (float(ac.volumePct) / 100.0f);
				if (gain <= 0.001f) continue;
				const double st = ac.startSec;
				const double en = st + ac.outputDuration();
				if (en <= windowStartSec || st >= windowEndSec) continue;
				const double visStart = std::max(st, windowStartSec);
				const double visEnd = std::min(en, windowEndSec);
				const double srcStart = ac.trimStart + (visStart - st) * ac.speed;
				const double srcEnd = ac.trimStart + (visEnd - st) * ac.speed;
				auto slice = DecodeAudioSliceStereo44k(ac.path, srcStart, srcEnd, ac.speed, gain, ac.audioStreamIndex);
				const size_t dstOff = size_t(std::max(0.0, (visStart - windowStartSec) * double(kRate))) * 2;
				const size_t n = std::min(slice.size(), (dstOff < mix.size()) ? (mix.size() - dstOff) : 0);
				for (size_t k = 0; k < n; ++k) {
					mix[dstOff + k] += slice[k];
				}
			}
		}
	} else if (!proj.muteClipAudio && proj.origVolumePct > 0) {
		// Fallback for single-stream clips without explicit audioClips
		const float vol = float(proj.origVolumePct) / 100.0f;
		const bool useTrans = (proj.clips.size() > 1 && proj.transition != TransitionKind::Cut);
		double acc = 0.0;
		for (int i = 0; i < int(proj.clips.size()); ++i) {
			const auto &c = proj.clips[i];
			const double d = c.outputDuration();
			const double overlap = (i > 0 && useTrans) ? std::min(proj.transitionDur, std::min(acc * 0.45, d * 0.45)) : 0.0;
			const double st = std::max(0.0, acc - overlap);
			const double en = st + d;
			acc = en;
			if (!c.hasAudio || en <= windowStartSec || st >= windowEndSec) continue;
			const double visStart = std::max(st, windowStartSec);
			const double visEnd = std::min(en, windowEndSec);
			const double srcStart = c.trimStart + (visStart - st) * c.speed;
			const double srcEnd = c.trimStart + (visEnd - st) * c.speed;
			auto slice = DecodeAudioSliceStereo44k(c.path, srcStart, srcEnd, c.speed, vol);
			const size_t dstOff = size_t(std::max(0.0, (visStart - windowStartSec) * double(kRate))) * 2;
			const size_t n = std::min(slice.size(), (dstOff < mix.size()) ? (mix.size() - dstOff) : 0);
			for (size_t k = 0; k < n; ++k) {
				mix[dstOff + k] += slice[k];
			}
		}
	}

	if (proj.audioPreset != AudioPreset::Clean) {
		ApplyInProcessAudioFx(mix, proj.audioPreset);
	}

	if (!proj.muteBgm && !proj.bgmPath.isEmpty() && proj.bgmVolumePct > 0 && QFileInfo::exists(proj.bgmPath)) {
		const float vol = float(proj.bgmVolumePct) / 100.0f;
		auto bgm = DecodeAudioSliceStereo44k(proj.bgmPath, windowStartSec, windowEndSec + 0.5, 1.0, vol);
		if (!bgm.empty()) {
			const size_t bgmN = bgm.size();
			for (size_t k = 0; k < mix.size(); ++k) {
				mix[k] = std::clamp(mix[k] + bgm[k % bgmN], -0.95f, 0.95f);
			}
		}
	}

	// Soft clip master mix
	for (auto &s : mix) {
		s = std::clamp(std::tanh(s * 1.02f), -0.95f, 0.95f);
	}
}

// Mixes active multi-track audio from `startPlayhead` into an in-memory 44.1kHz stereo WAV buffer
// for live OpenAL playback via Media::Audio::Track.
[[nodiscard]] bytes::vector BuildPreviewWavBytes(const Project &proj, double startPlayhead) {
	const double totalDur = proj.totalDuration();
	const double remDur = std::min(45.0, std::max(0.0, totalDur - startPlayhead));
	if (remDur < 0.05) {
		return {};
	}
	const bool hasAudio = !proj.audioClips.empty()
		|| (!proj.muteClipAudio && proj.origVolumePct > 0)
		|| (!proj.muteBgm && !proj.bgmPath.isEmpty() && proj.bgmVolumePct > 0);
	if (!hasAudio) {
		return {};
	}
	constexpr uint32_t kRate = 44100;
	const size_t totalSamples = size_t(std::ceil(remDur * double(kRate)));
	std::vector<float> mix(totalSamples * 2, 0.0f);
	MixAllProjectAudioStereo44k(proj, startPlayhead, remDur, mix);

	const uint32_t dataBytes = uint32_t(totalSamples * 2 * sizeof(int16_t));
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
	putU16(20, 1);  // PCM
	putU16(22, 2);  // stereo
	putU32(24, kRate);
	putU32(28, kRate * 4);
	putU16(32, 4);
	putU16(34, 16);
	std::memcpy(out + 36, "data", 4);
	putU32(40, dataBytes);
	auto *pcm16 = reinterpret_cast<int16_t*>(out + 44);
	for (size_t i = 0; i < totalSamples * 2; ++i) {
		pcm16[i] = int16_t(std::clamp(int(std::lround(mix[i] * 32767.0f)), -32768, 32767));
	}
	return wav;
}

void SendExportedFileToFriend(
		QWidget *parentWindow,
		const QString &filePath,
		bool asRound,
		bool asSticker,
		double durationSec) {
	if (filePath.isEmpty() || !QFileInfo::exists(filePath)) {
		return;
	}
	Xogram::UiTools::PickRecipientInWindow(
		parentWindow,
		asRound ? u"Send Round Video to Chat"_q : u"Send Video to Chat"_q,
		[=](not_null<Data::Thread*> thread) {
			const auto session = &thread->session();
			if (asRound) {
				QFile f(filePath);
				if (!f.open(QIODevice::ReadOnly)) {
					QMessageBox::warning(parentWindow, u"xogram Motion"_q, u"Could not read rendered round video."_q);
					return;
				}
				const QByteArray bytes = f.readAll();
				const crl::time durMs = crl::time(std::max(1000.0, std::round(durationSec * 1000.0)));
				session->api().sendVoiceMessage(
					bytes,
					VoiceWaveform(),
					durMs,
					/*round=*/true,
					nullptr,
					Api::SendAction(thread, Api::SendOptions()));
				if (const auto w = Core::App().activePrimaryWindow()) {
					if (const auto c = w->sessionController()) c->showToast(u"Round video note sent!"_q);
				}
				return;
			}
			auto list = Storage::PrepareMediaList(
				QStringList{ filePath },
				st::sendMediaPreviewSize,
				session->premium());
			if (list.error != Ui::PreparedList::Error::None || list.files.empty()) {
				QMessageBox::warning(parentWindow, u"xogram Motion"_q, u"Could not prepare video for sending."_q);
				return;
			}
			const auto mediaType = asSticker ? SendMediaType::File : SendMediaType::Photo;
			session->api().sendFiles(
				std::move(list),
				mediaType,
				nullptr,
				Api::SendAction(thread, Api::SendOptions()));
			if (const auto w = Core::App().activePrimaryWindow()) {
				if (const auto c = w->sessionController()) c->showToast(u"Video sent!"_q);
			}
		});
}

[[nodiscard]] QString RenderProjectNative(
		const Project &proj,
		const QString &customOutPath,
		std::atomic<bool> *cancelFlag,
		Fn<void(int pct)> onProgress,
		QString *errorOut) {
	if (proj.clips.empty()) {
		if (errorOut) *errorOut = u"Add at least one video clip first."_q;
		return QString();
	}
	const QSize sz = EffectiveOutputSize(proj);
	const int outW = sz.width() & ~1;
	const int outH = sz.height() & ~1;
	const int fps = std::clamp(proj.compFps, 12, 60);
	double totalDur = proj.totalDuration();
	if (proj.exportPreset == ExportPreset::VideoSticker) {
		totalDur = std::min(totalDur, 2.98);
	}
	const int totalFrames = std::max(1, int(std::round(totalDur * fps)));
	const bool isWebm = (proj.exportPreset == ExportPreset::VideoSticker);
	const bool wantAudio = !isWebm && ((!proj.muteClipAudio && proj.origVolumePct > 0) || (!proj.muteBgm && !proj.bgmPath.isEmpty()));

	const QString outPath = customOutPath.isEmpty()
		? QDir(OutputDir()).filePath(u"xogram-motion-%1.%2"_q.arg(QDateTime::currentMSecsSinceEpoch()).arg(isWebm ? u"webm"_q : u"mp4"_q))
		: customOutPath;
	const auto utf8Path = outPath.toUtf8();

	AVFormatContext *ofmt = nullptr;
	if (avformat_alloc_output_context2(&ofmt, nullptr, isWebm ? "webm" : "mp4", utf8Path.constData()) < 0 || !ofmt) {
		if (errorOut) *errorOut = u"Failed to initialize output container."_q;
		return QString();
	}

	const AVCodec *vCodec = isWebm
		? avcodec_find_encoder_by_name("libvpx-vp9")
		: avcodec_find_encoder_by_name("libx264");
	if (!vCodec) vCodec = avcodec_find_encoder(isWebm ? AV_CODEC_ID_VP9 : AV_CODEC_ID_H264);
	if (!vCodec) vCodec = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
	if (!vCodec) {
		avformat_free_context(ofmt);
		if (errorOut) *errorOut = u"No video encoder available in libavcodec."_q;
		return QString();
	}

	AVStream *vStream = avformat_new_stream(ofmt, vCodec);
	AVCodecContext *vEnc = avcodec_alloc_context3(vCodec);
	vEnc->width = outW;
	vEnc->height = outH;
	vEnc->time_base = AVRational{ 1, fps };
	vEnc->framerate = AVRational{ fps, 1 };
	vEnc->pix_fmt = AV_PIX_FMT_YUV420P;
	vEnc->gop_size = fps * 2;
	if (ofmt->oformat->flags & AVFMT_GLOBALHEADER) {
		vEnc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
	}
	if (isWebm) {
		vEnc->bit_rate = 520000;
		av_opt_set(vEnc->priv_data, "crf", "32", 0);
		av_opt_set(vEnc->priv_data, "deadline", "good", 0);
	} else {
		av_opt_set(vEnc->priv_data, "preset", "veryfast", 0);
		av_opt_set(vEnc->priv_data, "crf", QByteArray::number(std::clamp(proj.exportCrf, 16, 32)).constData(), 0);
	}
	if (avcodec_open2(vEnc, vCodec, nullptr) < 0) {
		avcodec_free_context(&vEnc);
		avformat_free_context(ofmt);
		if (errorOut) *errorOut = u"Failed to open video encoder."_q;
		return QString();
	}
	avcodec_parameters_from_context(vStream->codecpar, vEnc);
	vStream->time_base = vEnc->time_base;

	// Optional AAC Audio stream
	AVStream *aStream = nullptr;
	AVCodecContext *aEnc = nullptr;
	if (wantAudio) {
		const AVCodec *aCodec = avcodec_find_encoder(AV_CODEC_ID_AAC);
		if (aCodec) {
			aStream = avformat_new_stream(ofmt, aCodec);
			aEnc = avcodec_alloc_context3(aCodec);
			av_channel_layout_default(&aEnc->ch_layout, 2);
			aEnc->sample_rate = 44100;
			aEnc->sample_fmt = AV_SAMPLE_FMT_FLTP;
			aEnc->bit_rate = 128000;
			aEnc->time_base = AVRational{ 1, 44100 };
			if (ofmt->oformat->flags & AVFMT_GLOBALHEADER) {
				aEnc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
			}
			if (avcodec_open2(aEnc, aCodec, nullptr) == 0) {
				avcodec_parameters_from_context(aStream->codecpar, aEnc);
				aStream->time_base = aEnc->time_base;
			} else {
				avcodec_free_context(&aEnc);
				aEnc = nullptr;
			}
		}
	}

	if (!(ofmt->oformat->flags & AVFMT_NOFILE)) {
		if (avio_open(&ofmt->pb, utf8Path.constData(), AVIO_FLAG_WRITE) < 0) {
			if (aEnc) avcodec_free_context(&aEnc);
			avcodec_free_context(&vEnc);
			avformat_free_context(ofmt);
			if (errorOut) *errorOut = u"Cannot write output video file."_q;
			return QString();
		}
	}

	AVDictionary *muxOpts = nullptr;
	if (!isWebm) av_dict_set(&muxOpts, "movflags", "+faststart", 0);
	if (avformat_write_header(ofmt, &muxOpts) < 0) {
		av_dict_free(&muxOpts);
		if (!(ofmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&ofmt->pb);
		if (aEnc) avcodec_free_context(&aEnc);
		avcodec_free_context(&vEnc);
		avformat_free_context(ofmt);
		if (errorOut) *errorOut = u"Failed to write video header."_q;
		return QString();
	}
	av_dict_free(&muxOpts);

	SwsContext *swsOut = sws_getContext(
		outW, outH, AV_PIX_FMT_RGBA,
		outW, outH, AV_PIX_FMT_YUV420P,
		SWS_BILINEAR, nullptr, nullptr, nullptr);
	AVFrame *yuvFrame = av_frame_alloc();
	yuvFrame->format = AV_PIX_FMT_YUV420P;
	yuvFrame->width = outW;
	yuvFrame->height = outH;
	av_frame_get_buffer(yuvFrame, 32);
	AVPacket *pkt = av_packet_alloc();

	auto flushEncoder = [&](AVCodecContext *enc, AVStream *st) {
		while (avcodec_receive_packet(enc, pkt) == 0) {
			av_packet_rescale_ts(pkt, enc->time_base, st->time_base);
			pkt->stream_index = st->index;
			av_interleaved_write_frame(ofmt, pkt);
			av_packet_unref(pkt);
		}
	};

	std::map<QString, std::unique_ptr<NativeVideoDecoder>> decoders;
	bool cancelled = false;
	for (int f = 0; f < totalFrames; ++f) {
		if (cancelFlag && cancelFlag->load()) {
			cancelled = true;
			break;
		}
		const double sec = double(f) / double(fps);
		const QImage rgba = RenderCompositeFrame(proj, sec, outW, outH, decoders);
		av_frame_make_writable(yuvFrame);
		const uint8_t *srcData[4] = { rgba.constBits(), nullptr, nullptr, nullptr };
		int srcLinesize[4] = { int(rgba.bytesPerLine()), 0, 0, 0 };
		sws_scale(swsOut, srcData, srcLinesize, 0, outH, yuvFrame->data, yuvFrame->linesize);
		yuvFrame->pts = f;
		if (avcodec_send_frame(vEnc, yuvFrame) == 0) {
			flushEncoder(vEnc, vStream);
		}
		if (onProgress && (f % 3 == 0 || f == totalFrames - 1)) {
			onProgress(std::clamp(int((f + 1) * 85 / totalFrames), 1, 85));
		}
	}
	avcodec_send_frame(vEnc, nullptr);
	flushEncoder(vEnc, vStream);

	// Mix & Encode ALL Multi-Track Audio in-process (A1..An + OBS multi-stream + SFX + DSP!)
	if (!cancelled && aEnc && aStream) {
		const size_t totalSamples = size_t(std::round(totalDur * 44100.0));
		std::vector<float> mix(totalSamples * 2, 0.f);
		MixAllProjectAudioStereo44k(proj, 0.0, totalDur, mix);

		const int frameSz = aEnc->frame_size > 0 ? aEnc->frame_size : 1024;
		AVFrame *aFrame = av_frame_alloc();
		aFrame->format = AV_SAMPLE_FMT_FLTP;
		av_channel_layout_copy(&aFrame->ch_layout, &aEnc->ch_layout);
		aFrame->sample_rate = 44100;
		aFrame->nb_samples = frameSz;
		av_frame_get_buffer(aFrame, 0);

		int64_t aPts = 0;
		for (size_t pos = 0; pos < totalSamples; pos += size_t(frameSz)) {
			av_frame_make_writable(aFrame);
			const int chunk = int(std::min<size_t>(size_t(frameSz), totalSamples - pos));
			aFrame->nb_samples = chunk;
			auto *ch0 = reinterpret_cast<float*>(aFrame->data[0]);
			auto *ch1 = reinterpret_cast<float*>(aFrame->data[1]);
			for (int i = 0; i < chunk; ++i) {
				ch0[i] = mix[(pos + i) * 2];
				ch1[i] = mix[(pos + i) * 2 + 1];
			}
			aFrame->pts = aPts;
			aPts += chunk;
			if (avcodec_send_frame(aEnc, aFrame) == 0) {
				flushEncoder(aEnc, aStream);
			}
		}
		avcodec_send_frame(aEnc, nullptr);
		flushEncoder(aEnc, aStream);
		av_frame_free(&aFrame);
	}

	if (onProgress) onProgress(100);
	av_write_trailer(ofmt);
	av_packet_free(&pkt);
	av_frame_free(&yuvFrame);
	sws_freeContext(swsOut);
	if (!(ofmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&ofmt->pb);
	if (aEnc) avcodec_free_context(&aEnc);
	avcodec_free_context(&vEnc);
	avformat_free_context(ofmt);

	if (cancelled) {
		QFile::remove(outPath);
		if (errorOut) *errorOut = u"Export cancelled."_q;
		return QString();
	}
	return outPath;
}

// ============================================================================
// ArtCraft Dark Studio Chrome QSS
// ============================================================================

[[nodiscard]] QString MotionStyleSheet() {
	return QStringLiteral(R"(
QWidget { background-color: #1e1e21; color: #e6e6eb; font-size: 12px; }
QFrame#TopBar { background-color: #18181b; border-bottom: 1px solid #34343c; }
QFrame#PanelCard { background-color: #1e1e21; border: 1px solid #32323a; border-radius: 3px; }
QFrame#MonitorCard { background-color: #141416; border: 1px solid #2b82f6; border-radius: 3px; }
QFrame#PanelHeader { background-color: #242429; border-bottom: 1px solid #32323a; }
QLabel#PanelTitle { background: transparent; color: #d0d0da; font-weight: 600; font-size: 11px; letter-spacing: 0.4px; }
QLabel#BlueReadout { background: transparent; color: #52a8ff; font-family: monospace; font-weight: 700; font-size: 13px; }
QLabel#Muted { background: transparent; color: #9696a2; font-size: 11px; }
QPushButton { background-color: #28282e; color: #e2e2ea; border: 1px solid #3a3a44; border-radius: 4px; padding: 4px 10px; }
QPushButton:hover { background-color: #34343d; border-color: #4a4a57; }
QPushButton:pressed { background-color: #3e3e48; }
QPushButton:checked { background-color: #2b82f6; border-color: #3b93ff; color: #ffffff; font-weight: 600; }
QPushButton#AccentBtn { background-color: #2b82f6; border: 1px solid #3b93ff; color: #ffffff; font-weight: 600; padding: 5px 14px; }
QPushButton#AccentBtn:hover { background-color: #3b8ef8; }
QPushButton#WorkspaceTab { background: transparent; border: none; border-bottom: 2px solid transparent; border-radius: 0px; color: #9a9aa6; padding: 6px 10px; font-weight: 500; }
QPushButton#WorkspaceTab:hover { color: #ffffff; }
QPushButton#WorkspaceTab:checked { background: transparent; color: #ffffff; border-bottom: 2px solid #2b82f6; font-weight: 600; }
QPushButton#TransportBtn { background-color: #25252b; border: 1px solid #363640; border-radius: 4px; min-width: 28px; min-height: 24px; padding: 2px 6px; }
QPushButton#TransportBtn:hover { background-color: #34343d; }
QPushButton#TransportBtn:checked { background-color: #2b82f6; border-color: #3b93ff; }
QTabWidget::pane { border: none; background-color: #1e1e21; }
QTabBar::tab { background-color: #242429; color: #9898a6; padding: 6px 10px; border: none; border-bottom: 2px solid transparent; font-weight: 500; }
QTabBar::tab:hover { color: #e6e6eb; }
QTabBar::tab:selected { background-color: #1e1e21; color: #ffffff; border-bottom: 2px solid #2b82f6; font-weight: 600; }
QListWidget { background-color: #19191c; border: 1px solid #2f2f37; border-radius: 3px; outline: none; }
QListWidget::item { padding: 6px 8px; border-bottom: 1px solid #24242a; }
QListWidget::item:hover { background-color: #26262d; }
QListWidget::item:selected { background-color: #253d63; color: #ffffff; }
QComboBox, QLineEdit, QDoubleSpinBox, QSpinBox { background-color: #26262c; color: #e6e6eb; border: 1px solid #393943; border-radius: 4px; padding: 4px 7px; selection-background-color: #2b82f6; }
QComboBox:focus, QLineEdit:focus, QDoubleSpinBox:focus, QSpinBox:focus { border-color: #2b82f6; }
QDoubleSpinBox, QSpinBox { color: #52a8ff; font-weight: 600; }
QSlider::groove:horizontal { height: 4px; background: #303038; border-radius: 2px; }
QSlider::sub-page:horizontal { background: #2b82f6; border-radius: 2px; }
QSlider::handle:horizontal { background: #e6e6eb; border: 1px solid #2b82f6; width: 12px; height: 12px; margin: -4px 0; border-radius: 6px; }
QCheckBox { spacing: 6px; color: #d8d8e2; }
QCheckBox::indicator { width: 14px; height: 14px; border-radius: 3px; border: 1px solid #484854; background: #25252b; }
QCheckBox::indicator:checked { background: #2b82f6; border-color: #3b93ff; }
QProgressBar { background-color: #25252b; border: 1px solid #353540; border-radius: 3px; text-align: center; color: #ffffff; height: 16px; }
QProgressBar::chunk { background-color: #2b82f6; border-radius: 2px; }
QSplitter::handle { background-color: #111113; }
QScrollArea { border: none; background: transparent; }
)");
}

// ============================================================================
// Program Monitor Widget (Live WYSIWYG Frame + Safe Guides)
// ============================================================================

class ProgramMonitor final : public QWidget {
public:
	explicit ProgramMonitor(QWidget *parent) : QWidget(parent) {
		setMinimumSize(360, 240);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	}

	void setFrame(const QImage &img, ExportPreset preset, const QString &fxBadge) {
		_frame = img;
		_preset = preset;
		_fxBadge = fxBadge;
		update();
	}

	[[nodiscard]] const QImage &currentFrame() const { return _frame; }

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		p.fillRect(rect(), QColor(0x11, 0x11, 0x14));

		const auto stage = rect().adjusted(10, 8, -10, -8);
		if (_frame.isNull()) {
			p.setPen(QPen(QColor(0x2a, 0x2a, 0x33), 1, Qt::DashLine));
			p.drawRoundedRect(stage, 6, 6);
			p.setPen(QColor(0x84, 0x84, 0x94));
			p.drawText(stage, Qt::AlignCenter, u"Program Monitor\nImport video clips (+ Media) to start editing"_q);
			return;
		}

		const QSize fit = _frame.size().scaled(stage.size(), Qt::KeepAspectRatio);
		const QRect target(stage.center().x() - fit.width() / 2, stage.center().y() - fit.height() / 2, fit.width(), fit.height());
		p.drawImage(target, _frame);

		if (_preset == ExportPreset::TelegramRound) {
			p.setPen(QPen(QColor(0x3b, 0x9e, 0xff, 215), 1.8, Qt::DashLine));
			p.setBrush(Qt::NoBrush);
			p.drawEllipse(target.adjusted(2, 2, -2, -2));
		} else {
			p.setPen(QPen(QColor(0x38, 0x38, 0x44), 1));
			p.setBrush(Qt::NoBrush);
			p.drawRect(target);
		}

		if (!_fxBadge.isEmpty()) {
			auto bf = font();
			bf.setPixelSize(11);
			bf.setBold(true);
			p.setFont(bf);
			const int bw = QFontMetrics(bf).horizontalAdvance(_fxBadge) + 16;
			const QRect pill(stage.left() + 6, stage.top() + 4, bw, 20);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0x18, 0x23, 0x38, 225));
			p.drawRoundedRect(pill, 4, 4);
			p.setPen(QColor(0x63, 0xb3, 0xff));
			p.drawText(pill, Qt::AlignCenter, _fxBadge);
		}
	}

private:
	QImage _frame;
	ExportPreset _preset = ExportPreset::Mp4Standard;
	QString _fxBadge;
};

// ============================================================================
// Multi-Track Interactive Timeline (Select, Razor, Rate Stretch, Markers, Real Waveforms)
// ============================================================================

class MotionTimeline final : public QWidget {
public:
	MotionTimeline(
		QWidget *parent,
		Project *proj,
		Fn<void()> onBeforeMutate,
		Fn<void()> onPlayheadMoved,
		Fn<void()> onClipChanged,
		Fn<void(int clipIndex, double splitSecInClip)> onRazorSlice,
		Fn<void()> onAddBgm)
	: QWidget(parent)
	, _proj(proj)
	, _onBeforeMutate(std::move(onBeforeMutate))
	, _onPlayhead(std::move(onPlayheadMoved))
	, _onClipChanged(std::move(onClipChanged))
	, _onRazorSlice(std::move(onRazorSlice))
	, _onAddBgm(std::move(onAddBgm)) {
		setMinimumHeight(210);
		setMouseTracking(true);
	}

	void setTool(TimelineTool t) {
		_tool = t;
		setCursor((_tool == TimelineTool::Razor) ? Qt::SplitHCursor
			: (_tool == TimelineTool::RateStretch) ? Qt::SizeHorCursor
			: Qt::ArrowCursor);
		update();
	}

	void setZoom(double pxPerSec) {
		_pxPerSec = std::clamp(pxPerSec, 18.0, 240.0);
		update();
	}

	void setSnapEnabled(bool on) {
		_snapEnabled = on;
		if (!on) {
			_snapGuideTime = -1.0;
		}
		update();
	}

	[[nodiscard]] double zoom() const { return _pxPerSec; }

	void fitToWindow() {
		const double total = std::max(3.0, _proj->totalDuration());
		const double trackW = std::max(120.0, double(width() - kHeaderW - 24));
		_pxPerSec = std::clamp(trackW / total, 18.0, 180.0);
		_scrollSec = 0.0;
		update();
	}

	void refreshHeight() {
		const int numV = std::max(1, int(_proj->extraVideoTracks.size()));
		const int numA = std::max(1, int(_proj->audioTracks.size()));
		const int totalH = kRulerH + numV * kVExtraH + kV1H + kT1H + numA * kAudioH + 16;
		setMinimumHeight(std::max(210, totalH));
		updateGeometry();
		update();
	}

protected:
	static constexpr int kHeaderW = 166;
	static constexpr int kRulerH = 26;
	static constexpr int kVExtraH = 34;
	static constexpr int kV1H = 54;
	static constexpr int kT1H = 26;
	static constexpr int kAudioH = 42;

	[[nodiscard]] int numExtraV() const {
		return std::max(1, int(_proj->extraVideoTracks.size()));
	}
	[[nodiscard]] int numAudioT() const {
		return std::max(1, int(_proj->audioTracks.size()));
	}
	// Top-down layout: V(n)...V2, V1, T1, A1...A(m)
	[[nodiscard]] int yForExtraV(int trackIndex) const {
		const int n = numExtraV();
		const int row = std::clamp(n - 1 - trackIndex, 0, n - 1);
		return kRulerH + row * kVExtraH;
	}
	[[nodiscard]] int yV1() const {
		return kRulerH + numExtraV() * kVExtraH;
	}
	[[nodiscard]] int yT1() const {
		return yV1() + kV1H;
	}
	[[nodiscard]] int yForAudio(int trackIndex) const {
		return yT1() + kT1H + std::max(0, trackIndex) * kAudioH;
	}

	[[nodiscard]] double xToTime(int x) const {
		return std::max(0.0, _scrollSec + double(x - kHeaderW) / _pxPerSec);
	}

	[[nodiscard]] int timeToX(double t) const {
		return kHeaderW + int(std::round((t - _scrollSec) * _pxPerSec));
	}

	// Magnetic snap to playhead, clip boundaries, overlay edges, audio clips, and markers.
	[[nodiscard]] double snapTime(double rawSec, bool altHeld, bool includePlayhead) {
		_snapGuideTime = -1.0;
		if (!_snapEnabled || altHeld) {
			return std::max(0.0, rawSec);
		}
		const double thresh = 9.0 / std::max(18.0, _pxPerSec);
		double best = rawSec;
		double bestDist = thresh;
		auto tryTarget = [&](double t) {
			const double d = std::abs(rawSec - t);
			if (d < bestDist) {
				bestDist = d;
				best = t;
				_snapGuideTime = t;
			}
		};
		tryTarget(0.0);
		if (includePlayhead) {
			tryTarget(_proj->playhead);
		}
		const bool useTrans = (_proj->clips.size() > 1 && _proj->transition != TransitionKind::Cut);
		double acc = 0.0;
		for (int i = 0; i < int(_proj->clips.size()); ++i) {
			const double d = _proj->clips[i].outputDuration();
			const double ov = (i > 0 && useTrans) ? std::min(_proj->transitionDur, std::min(acc * 0.45, d * 0.45)) : 0.0;
			const double st = std::max(0.0, acc - ov);
			tryTarget(st);
			tryTarget(st + d);
			acc = st + d;
		}
		for (const auto &m : _proj->markers) {
			tryTarget(m.time);
		}
		for (const auto &o : _proj->overlays) {
			tryTarget(o.startSec);
			tryTarget(o.startSec + o.durationSec);
		}
		for (const auto &ac : _proj->audioClips) {
			tryTarget(ac.startSec);
			tryTarget(ac.startSec + ac.outputDuration());
		}
		return std::max(0.0, best);
	}

	struct HitOverlay {
		int index = -1;
		bool nearRight = false;
	};

	[[nodiscard]] HitOverlay hitTestOverlay(QPoint pt) const {
		HitOverlay h;
		if (pt.x() < kHeaderW || pt.y() < kRulerH || pt.y() >= yV1()) return h;
		for (int i = int(_proj->overlays.size()) - 1; i >= 0; --i) {
			const auto &ov = _proj->overlays[i];
			const int y = yForExtraV(ov.trackIndex);
			const int x0 = timeToX(ov.startSec);
			const int x1 = timeToX(ov.startSec + ov.durationSec);
			const QRect r(x0, y + 3, std::max(14, x1 - x0), kVExtraH - 6);
			if (r.contains(pt)) {
				h.index = i;
				h.nearRight = (r.right() - pt.x() <= 7) && r.width() >= 20;
				return h;
			}
		}
		return h;
	}

	struct HitAudio {
		int index = -1;
		bool nearLeft = false;
		bool nearRight = false;
	};

	[[nodiscard]] HitAudio hitTestAudio(QPoint pt) const {
		HitAudio h;
		if (pt.x() < kHeaderW || pt.y() < yForAudio(0)) return h;
		for (int i = int(_proj->audioClips.size()) - 1; i >= 0; --i) {
			const auto &ac = _proj->audioClips[i];
			const int y = yForAudio(ac.trackIndex);
			const int x0 = timeToX(ac.startSec);
			const int x1 = timeToX(ac.startSec + ac.outputDuration());
			const QRect r(x0, y + 4, std::max(14, x1 - x0 - 1), kAudioH - 8);
			if (r.contains(pt)) {
				h.index = i;
				h.nearLeft = (pt.x() - r.left() <= 7) && r.width() >= 22;
				h.nearRight = (r.right() - pt.x() <= 7) && r.width() >= 22;
				return h;
			}
		}
		return h;
	}

	struct HitClip {
		int index = -1;
		double clipStart = 0.0;
		double clipDur = 0.0;
		QRect rect;
		bool nearLeft = false;
		bool nearRight = false;
	};

	[[nodiscard]] HitClip hitTestClip(QPoint pt) const {
		HitClip h;
		const int y1 = yV1();
		if (pt.x() < kHeaderW || pt.y() < y1 || pt.y() > y1 + kV1H) return h;
		const bool useTrans = (_proj->clips.size() > 1 && _proj->transition != TransitionKind::Cut);
		double acc = 0.0;
		for (int i = 0; i < int(_proj->clips.size()); ++i) {
			const double d = _proj->clips[i].outputDuration();
			const double overlap = (i > 0 && useTrans) ? std::min(_proj->transitionDur, std::min(acc * 0.45, d * 0.45)) : 0.0;
			const double st = std::max(0.0, acc - overlap);
			const int x0 = timeToX(st);
			const int x1 = timeToX(st + d);
			const QRect r(x0, y1 + 4, std::max(8, x1 - x0 - 2), kV1H - 8);
			if (r.contains(pt)) {
				h.index = i;
				h.clipStart = st;
				h.clipDur = d;
				h.rect = r;
				h.nearLeft = (pt.x() - r.left() <= 7) && r.width() >= 20;
				h.nearRight = (r.right() - pt.x() <= 7) && r.width() >= 20;
				return h;
			}
			acc = st + d;
		}
		return h;
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.fillRect(rect(), QColor(0x16, 0x16, 0x19));

		const int nV = numExtraV();
		const int nA = numAudioT();
		const int y1 = yV1();
		const int yt = yT1();
		const int trackAreaW = std::max(0, width() - kHeaderW);

		// Track backgrounds + lane separators
		for (int ti = 0; ti < nV; ++ti) {
			const int y = yForExtraV(ti);
			p.fillRect(kHeaderW, y, trackAreaW, kVExtraH, (ti % 2 == 0) ? QColor(0x17, 0x17, 0x1c) : QColor(0x1a, 0x19, 0x20));
			p.setPen(QColor(0x28, 0x28, 0x30));
			p.drawLine(0, y, width(), y);
		}
		p.fillRect(kHeaderW, y1, trackAreaW, kV1H, QColor(0x1b, 0x1b, 0x20));
		p.fillRect(kHeaderW, yt, trackAreaW, kT1H, QColor(0x17, 0x17, 0x1b));
		p.setPen(QColor(0x28, 0x28, 0x30));
		p.drawLine(0, y1, width(), y1);
		p.drawLine(0, yt, width(), yt);

		for (int ai = 0; ai < nA; ++ai) {
			const int y = yForAudio(ai);
			p.fillRect(kHeaderW, y, trackAreaW, kAudioH, (ai % 2 == 0) ? QColor(0x1a, 0x1a, 0x1e) : QColor(0x17, 0x17, 0x1b));
			p.setPen(QColor(0x28, 0x28, 0x30));
			p.drawLine(0, y, width(), y);
		}
		p.drawLine(0, yForAudio(nA), width(), yForAudio(nA));

		// Ruler
		p.fillRect(0, 0, width(), kRulerH, QColor(0x22, 0x22, 0x27));
		p.setPen(QColor(0x34, 0x34, 0x3e));
		p.drawLine(0, kRulerH - 1, width(), kRulerH - 1);

		const double secStep = (_pxPerSec < 32.0) ? 5.0 : (_pxPerSec < 65.0) ? 2.0 : 1.0;
		const double maxSec = std::max(_proj->totalDuration() + 4.0, _scrollSec + double(trackAreaW) / _pxPerSec);
		auto rf = font();
		rf.setPixelSize(10);
		p.setFont(rf);
		for (double t = std::floor(_scrollSec / secStep) * secStep; t <= maxSec; t += secStep) {
			const int x = timeToX(t);
			if (x < kHeaderW || x > width()) continue;
			p.setPen(QColor(0x52, 0x52, 0x60));
			p.drawLine(x, kRulerH - 10, x, kRulerH - 1);
			p.setPen(QColor(0x8c, 0x8c, 0x9c));
			p.drawText(x + 4, 13, FormatShortTime(t));
		}

		// Timeline Markers
		for (const auto &m : _proj->markers) {
			const int mx = timeToX(m.time);
			if (mx < kHeaderW || mx > width()) continue;
			QPolygonF flag;
			flag << QPointF(mx - 5, 3) << QPointF(mx + 5, 3) << QPointF(mx + 5, 11) << QPointF(mx, 16) << QPointF(mx - 5, 11);
			p.setPen(Qt::NoPen);
			p.setBrush(m.color);
			p.drawPolygon(flag);
			p.setPen(QPen(QColor(m.color.red(), m.color.green(), m.color.blue(), 110), 1, Qt::DotLine));
			p.drawLine(mx, 16, mx, height());
		}

		// Clipped tracks content
		p.save();
		p.setClipRect(kHeaderW, kRulerH, trackAreaW, height() - kRulerH);

		// V2..Vn Overlays & PiP Videos
		for (int i = 0; i < int(_proj->overlays.size()); ++i) {
			const auto &ov = _proj->overlays[i];
			const int ti = std::clamp(ov.trackIndex, 0, nV - 1);
			const int y = yForExtraV(ti);
			const int ox0 = timeToX(ov.startSec);
			const int ox1 = timeToX(ov.startSec + ov.durationSec);
			const QRect orRect(ox0, y + 3, std::max(14, ox1 - ox0 - 1), kVExtraH - 6);
			const bool selOv = (i == _proj->selectedOverlay);
			const bool hidden = (ti < int(_proj->extraVideoTracks.size()) && !_proj->extraVideoTracks[ti].visible);
			const QColor base = hidden ? QColor(0x32, 0x32, 0x3b) : (ov.isVideo ? QColor(0x2f, 0x5c, 0x9c) : QColor(0x55, 0x32, 0x8a));
			p.setPen(QPen(selOv ? QColor(0xd0, 0x9c, 0xff) : base.lighter(130), selOv ? 1.8 : 1.0));
			p.setBrush(selOv ? base.lighter(120) : base);
			p.drawRoundedRect(orRect, 4, 4);
			if (!ov.image.isNull() && orRect.width() > 30) {
				const QRect thumbR(orRect.left() + 3, orRect.top() + 2, orRect.height() - 4, orRect.height() - 4);
				p.drawImage(thumbR, ov.image);
			}
			p.setPen(Qt::white);
			auto of = font(); of.setPixelSize(10); of.setBold(selOv); p.setFont(of);
			p.drawText(orRect.adjusted(orRect.width() > 30 ? (orRect.height() + 4) : 4, 0, -5, 0),
				Qt::AlignVCenter | Qt::AlignLeft,
				QFontMetrics(of).elidedText((ov.isVideo ? u"🎬 "_q : u"✦ "_q) + ov.label, Qt::ElideRight, std::max(8, orRect.width() - 28)));
		}

		// V1 Main Video Track
		const bool useTrans = (_proj->clips.size() > 1 && _proj->transition != TransitionKind::Cut);
		double acc = 0.0;
		for (int i = 0; i < int(_proj->clips.size()); ++i) {
			const auto &c = _proj->clips[i];
			const double d = c.outputDuration();
			const double overlap = (i > 0 && useTrans) ? std::min(_proj->transitionDur, std::min(acc * 0.45, d * 0.45)) : 0.0;
			const double st = std::max(0.0, acc - overlap);
			const int x0 = timeToX(st);
			const int x1 = timeToX(st + d);
			const int cw = std::max(8, x1 - x0 - 2);
			const bool sel = (i == _proj->selectedClip);

			const QRect vr(x0, y1 + 4, cw, kV1H - 8);
			p.setPen(QPen(sel ? QColor(0x52, 0xa8, 0xff) : QColor(0x28, 0x3a, 0x58), sel ? 2.0 : 1.0));
			p.setBrush(sel ? c.color.lighter(118) : c.color);
			p.drawRoundedRect(vr, 4, 4);
			if (!c.thumbs.empty() && vr.width() > 36) {
				QPainterPath clipPath;
				clipPath.addRoundedRect(vr.adjusted(1, 5, -1, -1), 3, 3);
				p.save();
				p.setClipPath(clipPath);
				const int th = std::max(12, vr.height() - 6);
				const int tw = std::max(24, int(std::lround(th * (16.0 / 9.0))));
				for (int tx = vr.left() + 1; tx < vr.right(); tx += tw) {
					const double u = double(tx - vr.left()) / std::max(1, vr.width());
					const int ti = std::clamp(int(u * c.thumbs.size()), 0, int(c.thumbs.size()) - 1);
					p.drawImage(QRect(tx, vr.top() + 5, tw, th), c.thumbs[ti]);
				}
				QLinearGradient scrim(vr.topLeft(), vr.bottomLeft());
				scrim.setColorAt(0.0, QColor(10, 14, 22, 175));
				scrim.setColorAt(0.55, QColor(10, 14, 22, 70));
				scrim.setColorAt(1.0, QColor(10, 14, 22, 165));
				p.fillRect(vr.adjusted(1, 5, -1, -1), scrim);
				p.restore();
			}
			p.fillRect(vr.left() + 1, vr.top() + 1, vr.width() - 2, 4, sel ? QColor(0x7c, 0xc2, 0xff) : c.color.lighter(140));
			if (sel && vr.width() > 24) {
				p.fillRect(vr.left() + 2, vr.top() + 12, 3, vr.height() - 20, QColor(255, 255, 255, 195));
				p.fillRect(vr.right() - 4, vr.top() + 12, 3, vr.height() - 20, QColor(255, 255, 255, 195));
			}

			p.setPen(Qt::white);
			auto lf = font(); lf.setPixelSize(11); lf.setBold(true); p.setFont(lf);
			p.drawText(vr.adjusted(8, 6, -6, -18), Qt::AlignLeft | Qt::AlignVCenter,
				QFontMetrics(lf).elidedText(c.label, Qt::ElideRight, std::max(10, vr.width() - 14)));
			lf.setBold(false); lf.setPixelSize(10); p.setFont(lf);
			p.setPen(QColor(225, 236, 255, 215));
			const auto meta = (std::abs(c.speed - 1.0) > 0.02)
				? u"%1s · %2x"_q.arg(d, 0, 'f', 1).arg(c.speed, 0, 'f', 2)
				: u"%1s"_q.arg(d, 0, 'f', 1);
			p.drawText(vr.adjusted(8, 22, -6, -3), Qt::AlignLeft | Qt::AlignVCenter, meta);

			if (i > 0 && useTrans) {
				QPolygonF dia;
				const int mx = x0 - 1;
				const int my = y1 + kV1H / 2;
				dia << QPointF(mx, my - 7) << QPointF(mx + 7, my) << QPointF(mx, my + 7) << QPointF(mx - 7, my);
				p.setPen(QPen(QColor(0x16, 0x16, 0x19), 1.5));
				p.setBrush(QColor(0xf5, 0xa6, 0x23));
				p.drawPolygon(dia);
			}
			acc = st + d;
		}

		// T1 Titles & FX Bar
		const double total = _proj->totalDuration();
		if (total > 0.05 && (!_proj->titleText.trimmed().isEmpty() || _proj->look != LookPreset::None || _proj->posterizeFps > 0)) {
			const int tx0 = timeToX(0.0);
			const int tx1 = timeToX(total);
			const QRect tr(tx0, yt + 3, std::max(14, tx1 - tx0 - 2), kT1H - 6);
			p.setPen(QPen(QColor(0xc4, 0x62, 0x6c), 1));
			p.setBrush(QColor(0x88, 0x3e, 0x47));
			p.drawRoundedRect(tr, 3, 3);
			QStringList tags;
			if (!_proj->titleText.trimmed().isEmpty() && _proj->titlePosition > 0) tags << u"T: \"%1\""_q.arg(_proj->titleText.trimmed());
			if (_proj->look != LookPreset::None) tags << u"FX: %1 (%2%)"_q.arg(LookName(_proj->look)).arg(_proj->lookIntensity);
			if (_proj->posterizeFps > 0) tags << u"%1 FPS"_q.arg(_proj->posterizeFps);
			p.setPen(QColor(0xff, 0xe8, 0xea));
			p.drawText(tr.adjusted(8, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft, tags.join(u"  ·  "_q));
		}

		// A1..An Dynamic Multi-Track Audio Clips (OBS multi-stream + Music + SFX!)
		bool anySolo = false;
		for (const auto &tr : _proj->audioTracks) if (tr.solo) { anySolo = true; break; }
		for (int i = 0; i < int(_proj->audioClips.size()); ++i) {
			const auto &ac = _proj->audioClips[i];
			const int ti = std::clamp(ac.trackIndex, 0, nA - 1);
			const int y = yForAudio(ti);
			const int ax0 = timeToX(ac.startSec);
			const int ax1 = timeToX(ac.startSec + ac.outputDuration());
			const QRect ar(ax0, y + 4, std::max(12, ax1 - ax0 - 2), kAudioH - 8);
			const bool selA = (i == _proj->selectedAudioClip);
			const bool trMuted = _proj->muteClipAudio
				|| (ti < int(_proj->audioTracks.size()) && (_proj->audioTracks[ti].muted || (anySolo && !_proj->audioTracks[ti].solo)));
			const QColor base = trMuted ? QColor(0x30, 0x33, 0x3a) : ac.color;
			p.setPen(QPen(selA ? QColor(0x66, 0xf0, 0xc2) : base.lighter(135), selA ? 1.8 : 1.0));
			p.setBrush(selA ? base.lighter(115) : base);
			p.drawRoundedRect(ar, 4, 4);
			if (!trMuted && !ac.peaks.empty() && ar.width() > 12) {
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(255, 255, 255, 130));
				const int midY = ar.center().y() + 4;
				const double frac0 = ac.trimStart / std::max(0.1, ac.sourceDuration);
				const double frac1 = ac.trimEnd / std::max(0.1, ac.sourceDuration);
				for (int wx = ar.left() + 3; wx < ar.right() - 3; wx += 3) {
					const double u = double(wx - ar.left()) / std::max(1, ar.width());
					const double f = frac0 + u * (frac1 - frac0);
					const int pi = std::clamp(int(f * ac.peaks.size()), 0, int(ac.peaks.size()) - 1);
					const int bh = std::max(2, int(ac.peaks[pi] * (ar.height() - 14)));
					p.drawRect(wx, midY - bh / 2, 2, bh);
				}
			}
			p.setPen(trMuted ? QColor(0x90, 0x92, 0x9c) : Qt::white);
			auto af = font(); af.setPixelSize(10); af.setBold(selA); p.setFont(af);
			p.drawText(ar.adjusted(6, 1, -4, -14), Qt::AlignLeft | Qt::AlignVCenter,
				QFontMetrics(af).elidedText(u"♪ "_q + ac.label, Qt::ElideRight, std::max(8, ar.width() - 10)));
		}

		if (_tool == TimelineTool::Razor && _hoverPos.x() >= kHeaderW && _hoverPos.y() >= kRulerH) {
			p.setPen(QPen(QColor(0xff, 0x47, 0x57), 1.5, Qt::DashLine));
			p.drawLine(_hoverPos.x(), kRulerH, _hoverPos.x(), height());
		}
		p.restore();

		// Left Track Headers (with Eye for V2..Vn and Mute/Solo for A1..An!)
		p.fillRect(0, kRulerH, kHeaderW, height() - kRulerH, QColor(0x1f, 0x1f, 0x24));
		p.setPen(QColor(0x34, 0x34, 0x3e));
		p.drawLine(kHeaderW - 1, 0, kHeaderW - 1, height());

		auto drawTag = [&](int y, int h, const QString &tag, const QString &title, QColor col, bool dimmed = false) {
			p.fillRect(4, y + 4, 24, h - 8, dimmed ? QColor(0x38, 0x38, 0x42) : col);
			auto bf = font(); bf.setPixelSize(10); bf.setBold(true); p.setFont(bf);
			p.setPen(Qt::white);
			p.drawText(QRect(4, y + 4, 24, h - 8), Qt::AlignCenter, tag);
			p.setPen(dimmed ? QColor(0x70, 0x70, 0x7c) : QColor(0xd8, 0xd8, 0xe2));
			bf.setBold(false); p.setFont(bf);
			p.drawText(QRect(33, y, kHeaderW - 82, h), Qt::AlignVCenter | Qt::AlignLeft,
				QFontMetrics(bf).elidedText(title, Qt::ElideRight, kHeaderW - 84));
		};

		for (int ti = 0; ti < nV; ++ti) {
			const int y = yForExtraV(ti);
			const auto &vt = _proj->extraVideoTracks[ti];
			drawTag(y, kVExtraH, u"V%1"_q.arg(ti + 2), vt.name, QColor(0x6d, 0x3e, 0xa8), !vt.visible);
			const QRect eyeR(kHeaderW - 28, y + 6, 22, kVExtraH - 12);
			p.setPen(vt.visible ? QColor(0xc8, 0xd4, 0xe8) : QColor(0x66, 0x66, 0x72));
			p.drawText(eyeR, Qt::AlignCenter, vt.visible ? u"👁"_q : u"–"_q);
		}
		drawTag(y1, kV1H, u"V1"_q, u"Main Video"_q, QColor(0x3a, 0x62, 0x9e));
		drawTag(yt, kT1H, u"T1"_q, u"Text & FX"_q, QColor(0x88, 0x3e, 0x47));

		static const std::array<QColor, 5> kAudioCols = {
			QColor(0x25, 0x5c, 0x4d), QColor(0x4e, 0x3f, 0x82),
			QColor(0x2b, 0x58, 0x76), QColor(0x6b, 0x4c, 0x35), QColor(0x3d, 0x6b, 0x40),
		};
		for (int ai = 0; ai < nA; ++ai) {
			const int y = yForAudio(ai);
			const auto &at = _proj->audioTracks[ai];
			drawTag(y, kAudioH, u"A%1"_q.arg(ai + 1), at.name, kAudioCols[ai % kAudioCols.size()], at.muted);
			// Mute (M) & Solo (S) mini pills
			const QRect mRect(kHeaderW - 48, y + 9, 20, kAudioH - 18);
			const QRect sRect(kHeaderW - 24, y + 9, 20, kAudioH - 18);
			p.setPen(Qt::NoPen);
			p.setBrush(at.muted ? QColor(0xd9, 0x38, 0x48) : QColor(0x2b, 0x2b, 0x33));
			p.drawRoundedRect(mRect, 4, 4);
			p.setBrush(at.solo ? QColor(0xe6, 0xa8, 0x24) : QColor(0x2b, 0x2b, 0x33));
			p.drawRoundedRect(sRect, 4, 4);
			auto pf = font(); pf.setPixelSize(9); pf.setBold(true); p.setFont(pf);
			p.setPen(at.muted ? Qt::white : QColor(0x9a, 0x9a, 0xaa));
			p.drawText(mRect, Qt::AlignCenter, u"M"_q);
			p.setPen(at.solo ? QColor(0x14, 0x14, 0x18) : QColor(0x9a, 0x9a, 0xaa));
			p.drawText(sRect, Qt::AlignCenter, u"S"_q);
		}

		// Magnetic Snap Vertical Guide Line
		if (_snapGuideTime >= 0.0) {
			const int sx = timeToX(_snapGuideTime);
			if (sx >= kHeaderW && sx <= width()) {
				p.setPen(QPen(QColor(0xff, 0xd4, 0x3b, 225), 1.4, Qt::DashLine));
				p.drawLine(sx, kRulerH, sx, height());
			}
		}

		p.setPen(QColor(0x52, 0xa8, 0xff));
		auto tf = font(); tf.setFamily(u"monospace"_q); tf.setBold(true); tf.setPixelSize(11); p.setFont(tf);
		p.drawText(QRect(8, 0, kHeaderW - 14, kRulerH), Qt::AlignVCenter | Qt::AlignLeft, FormatTimecode(_proj->playhead, _proj->compFps));

		// Electric-Blue Pentagon Playhead
		const int px = timeToX(_proj->playhead);
		if (px >= kHeaderW && px <= width()) {
			QPolygonF head;
			head << QPointF(px - 6, 3) << QPointF(px + 6, 3) << QPointF(px + 6, 13) << QPointF(px, 22) << QPointF(px - 6, 13);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0x2b, 0x82, 0xf6));
			p.drawPolygon(head);
			p.setPen(QPen(QColor(0x2b, 0x82, 0xf6), 1.6));
			p.drawLine(px, 22, px, height());
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) return;
		const auto pt = e->pos();
		const bool altHeld = bool(e->modifiers() & Qt::AltModifier);

		// Track Header clicks: Eye on V2..Vn, M/S on A1..An!
		if (pt.x() < kHeaderW) {
			for (int ti = 0; ti < numExtraV(); ++ti) {
				const int y = yForExtraV(ti);
				if (pt.y() >= y && pt.y() < y + kVExtraH) {
					if (_onBeforeMutate) _onBeforeMutate();
					_proj->extraVideoTracks[ti].visible = !_proj->extraVideoTracks[ti].visible;
					update();
					if (_onClipChanged) _onClipChanged();
					return;
				}
			}
			for (int ai = 0; ai < numAudioT(); ++ai) {
				const int y = yForAudio(ai);
				if (pt.y() >= y && pt.y() < y + kAudioH) {
					if (_onBeforeMutate) _onBeforeMutate();
					if (pt.x() >= kHeaderW - 26) {
						_proj->audioTracks[ai].solo = !_proj->audioTracks[ai].solo;
					} else if (pt.x() >= kHeaderW - 50) {
						_proj->audioTracks[ai].muted = !_proj->audioTracks[ai].muted;
					} else {
						if (_onAddBgm) _onAddBgm();
						return;
					}
					update();
					if (_onClipChanged) _onClipChanged();
					return;
				}
			}
			return;
		}

		if (pt.y() < kRulerH) {
			_dragMode = DragMode::Scrub;
			_proj->playhead = std::clamp(snapTime(xToTime(pt.x()), altHeld, false), 0.0, std::max(0.0, _proj->totalDuration()));
			update();
			if (_onPlayhead) _onPlayhead();
			return;
		}

		// Hit test V2..Vn Overlay / PiP first
		const auto ovHit = hitTestOverlay(pt);
		if (ovHit.index >= 0) {
			_proj->selectedOverlay = ovHit.index;
			_proj->selectedAudioClip = -1;
			if (_onBeforeMutate) _onBeforeMutate();
			_dragClipIdx = ovHit.index;
			_dragStartX = pt.x();
			if (ovHit.nearRight) {
				_dragMode = DragMode::ResizeOverlay;
				_dragOrigVal = _proj->overlays[ovHit.index].durationSec;
			} else {
				_dragMode = DragMode::MoveOverlay;
				_dragOrigVal = _proj->overlays[ovHit.index].startSec;
			}
			update();
			if (_onClipChanged) _onClipChanged();
			return;
		}

		// Hit test A1..An independent Audio Clips
		const auto audHit = hitTestAudio(pt);
		if (audHit.index >= 0) {
			_proj->selectedAudioClip = audHit.index;
			_proj->selectedOverlay = -1;
			if (_onBeforeMutate) _onBeforeMutate();
			_dragClipIdx = audHit.index;
			_dragStartX = pt.x();
			auto &ac = _proj->audioClips[audHit.index];
			if (_tool == TimelineTool::Razor) {
				const double clickTime = snapTime(xToTime(pt.x()), altHeld, true);
				const double splitSrc = ac.trimStart + (clickTime - ac.startSec) * ac.speed;
				if (splitSrc > ac.trimStart + 0.15 && splitSrc < ac.trimEnd - 0.15) {
					AudioClip right = ac;
					right.trimStart = splitSrc;
					right.startSec = clickTime;
					ac.trimEnd = splitSrc;
					_proj->audioClips.push_back(std::move(right));
					update();
					if (_onClipChanged) _onClipChanged();
				}
				return;
			}
			if (audHit.nearLeft) {
				_dragMode = DragMode::TrimAudioLeft;
				_dragOrigVal = ac.trimStart;
				_dragSrcSpan = ac.startSec;
			} else if (audHit.nearRight) {
				_dragMode = DragMode::TrimAudioRight;
				_dragOrigVal = ac.trimEnd;
			} else {
				_dragMode = DragMode::MoveAudio;
				_dragOrigVal = ac.startSec;
			}
			update();
			if (_onClipChanged) _onClipChanged();
			return;
		}

		// Hit test V1 Main Video clips
		const auto hit = hitTestClip(pt);
		if (hit.index >= 0) {
			if (_tool == TimelineTool::Razor) {
				const double clickTime = snapTime(xToTime(pt.x()), altHeld, true);
				const auto &c = _proj->clips[hit.index];
				const double splitSrc = c.trimStart + (clickTime - hit.clipStart) * c.speed;
				if (_onRazorSlice) _onRazorSlice(hit.index, splitSrc);
				_snapGuideTime = -1.0;
				return;
			}
			_proj->selectedClip = hit.index;
			_proj->selectedOverlay = -1;
			_proj->selectedAudioClip = -1;
			if (_tool == TimelineTool::RateStretch) {
				if (_onBeforeMutate) _onBeforeMutate();
				_dragMode = DragMode::RateStretch;
				_dragClipIdx = hit.index;
				_dragStartX = pt.x();
				_dragOrigVal = _proj->clips[hit.index].outputDuration();
				_dragSrcSpan = std::max(0.2, _proj->clips[hit.index].trimEnd - _proj->clips[hit.index].trimStart);
			} else if (hit.nearLeft) {
				if (_onBeforeMutate) _onBeforeMutate();
				_dragMode = DragMode::TrimLeft;
				_dragClipIdx = hit.index;
				_dragStartX = pt.x();
				_dragOrigVal = _proj->clips[hit.index].trimStart;
			} else if (hit.nearRight) {
				if (_onBeforeMutate) _onBeforeMutate();
				_dragMode = DragMode::TrimRight;
				_dragClipIdx = hit.index;
				_dragStartX = pt.x();
				_dragOrigVal = _proj->clips[hit.index].trimEnd;
			} else {
				_dragMode = DragMode::Scrub;
				_proj->playhead = std::clamp(snapTime(xToTime(pt.x()), altHeld, false), 0.0, std::max(0.0, _proj->totalDuration()));
			}
			update();
			if (_onClipChanged) _onClipChanged();
			if (_dragMode == DragMode::Scrub && _onPlayhead) _onPlayhead();
			return;
		}

		_dragMode = DragMode::Scrub;
		_proj->playhead = std::clamp(snapTime(xToTime(pt.x()), altHeld, false), 0.0, std::max(0.0, _proj->totalDuration()));
		update();
		if (_onPlayhead) _onPlayhead();
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		_hoverPos = e->pos();
		const bool altHeld = bool(e->modifiers() & Qt::AltModifier);
		if (_dragMode == DragMode::Scrub) {
			_proj->playhead = std::clamp(snapTime(xToTime(e->pos().x()), altHeld, false), 0.0, std::max(0.0, _proj->totalDuration()));
			update();
			if (_onPlayhead) _onPlayhead();
			return;
		}
		if ((_dragMode == DragMode::MoveOverlay || _dragMode == DragMode::ResizeOverlay)
			&& _dragClipIdx >= 0 && _dragClipIdx < int(_proj->overlays.size())) {
			auto &ov = _proj->overlays[_dragClipIdx];
			const double dt = double(e->pos().x() - _dragStartX) / _pxPerSec;
			if (_dragMode == DragMode::MoveOverlay) {
				ov.startSec = snapTime(std::max(0.0, _dragOrigVal + dt), altHeld, true);
				// Allow vertical drag across V2..Vn tracks!
				if (e->pos().y() >= kRulerH && e->pos().y() < yV1()) {
					const int row = (e->pos().y() - kRulerH) / kVExtraH;
					ov.trackIndex = std::clamp(numExtraV() - 1 - row, 0, numExtraV() - 1);
				}
			} else {
				const double endT = snapTime(std::max(ov.startSec + 0.2, ov.startSec + _dragOrigVal + dt), altHeld, true);
				ov.durationSec = std::max(0.2, endT - ov.startSec);
			}
			update();
			if (_onClipChanged) _onClipChanged();
			return;
		}
		if ((_dragMode == DragMode::MoveAudio || _dragMode == DragMode::TrimAudioLeft || _dragMode == DragMode::TrimAudioRight)
			&& _dragClipIdx >= 0 && _dragClipIdx < int(_proj->audioClips.size())) {
			auto &ac = _proj->audioClips[_dragClipIdx];
			const double dt = double(e->pos().x() - _dragStartX) / _pxPerSec;
			if (_dragMode == DragMode::MoveAudio) {
				ac.startSec = snapTime(std::max(0.0, _dragOrigVal + dt), altHeld, true);
				// Allow vertical drag across A1..An tracks!
				if (e->pos().y() >= yForAudio(0)) {
					const int ai = (e->pos().y() - yForAudio(0)) / kAudioH;
					ac.trackIndex = std::clamp(ai, 0, numAudioT() - 1);
				}
			} else if (_dragMode == DragMode::TrimAudioLeft) {
				const double newTrim = std::clamp(_dragOrigVal + dt * ac.speed, 0.0, ac.trimEnd - 0.15);
				const double appliedDt = (newTrim - _dragOrigVal) / std::max(0.25, ac.speed);
				ac.trimStart = newTrim;
				ac.startSec = std::max(0.0, _dragSrcSpan + appliedDt);
			} else {
				ac.trimEnd = std::clamp(_dragOrigVal + dt * ac.speed, ac.trimStart + 0.15, ac.sourceDuration);
			}
			update();
			if (_onClipChanged) _onClipChanged();
			return;
		}
		if (_dragClipIdx >= 0 && _dragClipIdx < int(_proj->clips.size())) {
			auto &c = _proj->clips[_dragClipIdx];
			if (_dragMode == DragMode::RateStretch) {
				const double newDur = std::max(0.25, _dragOrigVal + double(e->pos().x() - _dragStartX) / _pxPerSec);
				c.speed = std::clamp(_dragSrcSpan / newDur, 0.25, 4.0);
				update();
				if (_onClipChanged) _onClipChanged();
				return;
			}
			if (_dragMode == DragMode::TrimLeft || _dragMode == DragMode::TrimRight) {
				const double dtSrc = (double(e->pos().x() - _dragStartX) / _pxPerSec) * c.speed;
				if (_dragMode == DragMode::TrimLeft) {
					c.trimStart = std::clamp(_dragOrigVal + dtSrc, 0.0, c.trimEnd - 0.25);
				} else {
					c.trimEnd = std::clamp(_dragOrigVal + dtSrc, c.trimStart + 0.25, c.sourceDuration);
				}
				update();
				if (_onClipChanged) _onClipChanged();
				return;
			}
		}

		if (_tool == TimelineTool::Razor) {
			setCursor(Qt::SplitHCursor);
			update();
		} else if (_tool == TimelineTool::RateStretch) {
			setCursor(Qt::SizeHorCursor);
		} else {
			const auto ovHit = hitTestOverlay(e->pos());
			const auto audHit = hitTestAudio(e->pos());
			if (ovHit.index >= 0) {
				setCursor(ovHit.nearRight ? Qt::SizeHorCursor : Qt::OpenHandCursor);
			} else if (audHit.index >= 0) {
				setCursor((audHit.nearLeft || audHit.nearRight) ? Qt::SizeHorCursor : Qt::OpenHandCursor);
			} else {
				const auto hit = hitTestClip(e->pos());
				setCursor((hit.nearLeft || hit.nearRight) ? Qt::SizeHorCursor : Qt::ArrowCursor);
			}
		}
	}

	void mouseReleaseEvent(QMouseEvent *) override {
		_dragMode = DragMode::None;
		_dragClipIdx = -1;
		if (_snapGuideTime >= 0.0) {
			_snapGuideTime = -1.0;
			update();
		}
	}

	void wheelEvent(QWheelEvent *e) override {
		const double delta = e->angleDelta().y();
		if (e->modifiers() & Qt::ControlModifier) {
			setZoom(_pxPerSec * (delta > 0 ? 1.18 : 0.85));
		} else {
			_scrollSec = std::max(0.0, _scrollSec - delta / 120.0 * (40.0 / _pxPerSec));
			update();
		}
		e->accept();
	}

private:
	enum class DragMode { None, Scrub, TrimLeft, TrimRight, RateStretch, MoveOverlay, ResizeOverlay, MoveAudio, TrimAudioLeft, TrimAudioRight };
	Project *_proj = nullptr;
	Fn<void()> _onBeforeMutate;
	Fn<void()> _onPlayhead;
	Fn<void()> _onClipChanged;
	Fn<void(int, double)> _onRazorSlice;
	Fn<void()> _onAddBgm;
	TimelineTool _tool = TimelineTool::Select;
	bool _snapEnabled = true;
	double _snapGuideTime = -1.0;
	double _pxPerSec = 60.0;
	double _scrollSec = 0.0;
	DragMode _dragMode = DragMode::None;
	int _dragClipIdx = -1;
	int _dragStartX = 0;
	double _dragOrigVal = 0.0;
	double _dragSrcSpan = 1.0;
	QPoint _hoverPos;
};

// ============================================================================
// Full Standalone xogram Motion NLE Window
// ============================================================================

class MotionWindow final : public QWidget {
public:
	MotionWindow(
		std::shared_ptr<Ui::Show> uiShow,
		const QString &initialPath,
		Fn<void(QString, bool, bool)> onExport)
	: QWidget(nullptr)
	, _show(std::move(uiShow))
	, _onExport(std::move(onExport)) {
		setAttribute(Qt::WA_DeleteOnClose);
		setAcceptDrops(true);
		setWindowTitle(u"xogram Motion — Pro Video Editor"_q);
		setMinimumSize(1060, 680);
		setStyleSheet(MotionStyleSheet());
		if (const auto main = Core::App().activePrimaryWindow()) {
			setWindowIcon(main->widget()->windowIcon());
		}

		buildUi();
		if (!initialPath.isEmpty() && QFileInfo::exists(initialPath)) {
			addVideoPath(initialPath);
		}
		syncAllUi();

		const auto screen = Core::App().activePrimaryWindow()
			? Core::App().activePrimaryWindow()->widget()->screen()
			: QGuiApplication::primaryScreen();
		const auto avail = screen ? screen->availableGeometry() : QRect(0, 0, 1440, 900);
		const QSize sz(std::min(1400, avail.width() - 44), std::min(860, avail.height() - 44));
		setGeometry(QRect(avail.center() - QPoint(sz.width() / 2, sz.height() / 2), sz));
		QWidget::show();
		activateWindow();
	}

protected:
	void dragEnterEvent(QDragEnterEvent *e) override {
		if (e->mimeData()->hasUrls()) {
			e->acceptProposedAction();
			return;
		}
		QWidget::dragEnterEvent(e);
	}

	void dropEvent(QDropEvent *e) override {
		if (!e->mimeData()->hasUrls()) {
			QWidget::dropEvent(e);
			return;
		}
		static const QStringList kAudioExts = { u"mp3"_q, u"wav"_q, u"ogg"_q, u"flac"_q, u"m4a"_q, u"opus"_q, u"aac"_q };
		static const QStringList kImageExts = { u"png"_q, u"jpg"_q, u"jpeg"_q, u"webp"_q, u"bmp"_q };
		bool handled = false;
		const bool asPip = bool(e->modifiers() & Qt::ShiftModifier);
		for (const QUrl &url : e->mimeData()->urls()) {
			if (!url.isLocalFile()) continue;
			const QString path = url.toLocalFile();
			const QString ext = QFileInfo(path).suffix().toLower();
			if (kAudioExts.contains(ext)) {
				addAudioPath(path);
				handled = true;
			} else if (kImageExts.contains(ext)) {
				addOverlayImagePath(path);
				handled = true;
			} else {
				if (asPip && !_proj.clips.empty()) addPipVideoPath(path);
				else addVideoPath(path);
				handled = true;
			}
		}
		if (handled) {
			e->acceptProposedAction();
			return;
		}
		QWidget::dropEvent(e);
	}

	void keyPressEvent(QKeyEvent *e) override {
		if (qobject_cast<QLineEdit*>(focusWidget())) {
			QWidget::keyPressEvent(e);
			return;
		}
		if (e->key() == Qt::Key_Z && (e->modifiers() & Qt::ControlModifier)) {
			if (e->modifiers() & Qt::ShiftModifier) redo();
			else undo();
			e->accept();
			return;
		}
		if (e->key() == Qt::Key_Space) { togglePlayback(); e->accept(); return; }
		if (e->key() == Qt::Key_V) { setTool(TimelineTool::Select); return; }
		if (e->key() == Qt::Key_C && !(e->modifiers() & Qt::ControlModifier)) { setTool(TimelineTool::Razor); return; }
		if (e->key() == Qt::Key_R) { setTool(TimelineTool::RateStretch); return; }
		if (e->key() == Qt::Key_M) { addMarkerAtPlayhead(); return; }
		if ((e->key() == Qt::Key_K && (e->modifiers() & Qt::ControlModifier))
			|| (e->key() == Qt::Key_S && !(e->modifiers() & Qt::ControlModifier))) {
			splitAtPlayhead(); return;
		}
		if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) { deleteSelectedClip(); return; }
		if (e->key() == Qt::Key_Left || e->key() == Qt::Key_J) { stepPlayhead((e->modifiers() & Qt::ShiftModifier) ? -1.0 : -(1.0 / std::max(1, _proj.compFps))); return; }
		if (e->key() == Qt::Key_Right || e->key() == Qt::Key_L) { stepPlayhead((e->modifiers() & Qt::ShiftModifier) ? 1.0 : (1.0 / std::max(1, _proj.compFps))); return; }
		if (e->key() == Qt::Key_K) { stopPlayback(); return; }
		if (e->key() == Qt::Key_Home) { _proj.playhead = 0.0; refreshMonitorFrame(); updateTimecodes(); _timeline->update(); return; }
		if (e->key() == Qt::Key_End) { _proj.playhead = _proj.totalDuration(); refreshMonitorFrame(); updateTimecodes(); _timeline->update(); return; }
		QWidget::keyPressEvent(e);
	}

private:
	void pushUndo() {
		if (_undoStack.size() >= 40) _undoStack.erase(_undoStack.begin());
		_undoStack.push_back(_proj);
		_redoStack.clear();
	}

	void undo() {
		if (_undoStack.empty()) return;
		_redoStack.push_back(_proj);
		_proj = std::move(_undoStack.back());
		_undoStack.pop_back();
		syncAllUi();
	}

	void redo() {
		if (_redoStack.empty()) return;
		_undoStack.push_back(_proj);
		_proj = std::move(_redoStack.back());
		_redoStack.pop_back();
		syncAllUi();
	}

	void buildUi() {
		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(0, 0, 0, 0);
		root->setSpacing(0);

		// ---- 1. Top Bar ----
		auto *topBar = new QFrame(this);
		topBar->setObjectName(u"TopBar"_q);
		topBar->setFixedHeight(40);
		auto *tb = new QHBoxLayout(topBar);
		tb->setContentsMargins(10, 4, 10, 4);
		tb->setSpacing(6);

		auto *brand = new QLabel(u"◆  xogram Motion"_q, topBar);
		brand->setStyleSheet(u"background:transparent; color:#52a8ff; font-weight:700; font-size:13px; padding-right:8px;"_q);
		tb->addWidget(brand);

		auto addTopBtn = [&](const QString &txt, const QString &tip, Fn<void()> cb) {
			auto *b = new QPushButton(txt, topBar);
			b->setToolTip(tip);
			connect(b, &QPushButton::clicked, this, [=] { cb(); });
			tb->addWidget(b);
		};
		addTopBtn(u"+ Video"_q, u"Import video (auto-splits all OBS audio tracks)"_q, [=] { pickAndAddVideos(); });
		addTopBtn(u"+ PiP"_q, u"Add Picture-in-Picture / meme video on V2+"_q, [=] { pickAndAddPipVideo(); });
		addTopBtn(u"+ Sticker"_q, u"Add PNG / meme image overlay on V2+"_q, [=] { pickAndAddOverlay(); });
		addTopBtn(u"+ Audio"_q, u"Add Music / SFX audio track"_q, [=] { pickBgmAudio(); });
		addTopBtn(u"↶"_q, u"Undo (Ctrl+Z)"_q, [=] { undo(); });
		addTopBtn(u"↷"_q, u"Redo (Ctrl+Shift+Z)"_q, [=] { redo(); });
		addTopBtn(u"✂ Split"_q, u"Split at playhead (Ctrl+K / S)"_q, [=] { splitAtPlayhead(); });
		addTopBtn(u"⚑ Marker"_q, u"Add timeline marker (M)"_q, [=] { addMarkerAtPlayhead(); });

		tb->addStretch(1);

		const QStringList wsNames = { u"Editing"_q, u"Color & FX"_q, u"Audio"_q, u"Sequence"_q, u"Export"_q };
		for (int i = 0; i < wsNames.size(); ++i) {
			auto *wbtn = new QPushButton(wsNames[i], topBar);
			wbtn->setObjectName(u"WorkspaceTab"_q);
			wbtn->setCheckable(true);
			connect(wbtn, &QPushButton::clicked, this, [=] { switchWorkspace(i); });
			tb->addWidget(wbtn);
			_wsBtns.push_back(wbtn);
		}

		tb->addStretch(1);

		auto *saveTopBtn = new QPushButton(u"Save…"_q, topBar);
		saveTopBtn->setToolTip(u"Render and save video to disk"_q);
		connect(saveTopBtn, &QPushButton::clicked, this, [=] { runExport(true); });
		tb->addWidget(saveTopBtn);

		auto *exportCta = new QPushButton(_onExport ? u"Render & Send"_q : u"✈ Send to Friend"_q, topBar);
		exportCta->setObjectName(u"AccentBtn"_q);
		exportCta->setToolTip(u"Render and immediately send to a Telegram chat or friend"_q);
		connect(exportCta, &QPushButton::clicked, this, [=] { runExport(false); });
		tb->addWidget(exportCta);
		root->addWidget(topBar);

		// ---- 2. Main Split ----
		auto *mainSplit = new QSplitter(Qt::Vertical, this);
		mainSplit->setHandleWidth(4);
		auto *upperSplit = new QSplitter(Qt::Horizontal, mainSplit);
		upperSplit->setHandleWidth(4);

		// LEFT: Project / Effects / Audio FX
		auto *leftCard = new QFrame(upperSplit);
		leftCard->setObjectName(u"PanelCard"_q);
		leftCard->setMinimumWidth(235);
		auto *leftLay = new QVBoxLayout(leftCard);
		leftLay->setContentsMargins(0, 0, 0, 0);
		_leftTabs = new QTabWidget(leftCard);

		auto *projPage = new QWidget();
		auto *projLay = new QVBoxLayout(projPage);
		projLay->setContentsMargins(8, 8, 8, 8);
		_mediaList = new QListWidget(projPage);
		connect(_mediaList, &QListWidget::currentRowChanged, this, [=](int row) {
			if (row >= 0 && row < int(_proj.clips.size())) {
				_proj.selectedClip = row;
				syncInspector();
				_timeline->update();
			}
		});
		projLay->addWidget(_mediaList, 1);
		auto *binRow = new QHBoxLayout();
		auto *bV = new QPushButton(u"+ Video"_q, projPage);
		auto *bA = new QPushButton(u"+ Music"_q, projPage);
		connect(bV, &QPushButton::clicked, this, [=] { pickAndAddVideos(); });
		connect(bA, &QPushButton::clicked, this, [=] { pickBgmAudio(); });
		binRow->addWidget(bV);
		binRow->addWidget(bA);
		projLay->addLayout(binRow);
		_leftTabs->addTab(projPage, u"Project"_q);

		auto *fxPage = new QWidget();
		auto *fxLay = new QVBoxLayout(fxPage);
		fxLay->setContentsMargins(8, 8, 8, 8);
		fxLay->setSpacing(6);
		auto *intRow = new QHBoxLayout();
		auto *l1 = new QLabel(u"EFFECTS"_q, fxPage); l1->setObjectName(u"PanelTitle"_q);
		intRow->addWidget(l1);
		intRow->addStretch(1);
		auto *fxIntVal = new QLabel(u"85%"_q, fxPage); fxIntVal->setObjectName(u"BlueReadout"_q);
		intRow->addWidget(fxIntVal);
		fxLay->addLayout(intRow);
		auto *fxIntSl = new QSlider(Qt::Horizontal, fxPage);
		fxIntSl->setRange(0, 100);
		fxIntSl->setValue(_proj.lookIntensity);
		connect(fxIntSl, &QSlider::valueChanged, this, [=](int v) {
			_proj.lookIntensity = v;
			fxIntVal->setText(u"%1%"_q.arg(v));
			refreshMonitorFrame();
			_timeline->update();
		});
		fxLay->addWidget(fxIntSl);

		auto *fxScroll = new QScrollArea(fxPage);
		fxScroll->setWidgetResizable(true);
		auto *fxHost = new QWidget(fxScroll);
		auto *fxGrid = new QGridLayout(fxHost);
		fxGrid->setContentsMargins(0, 0, 4, 0);
		fxGrid->setSpacing(5);
		struct FxTileDef { LookPreset kind; const char *icon; const char *col; };
		static constexpr FxTileDef kFxTiles[] = {
			{ LookPreset::None, "○", "#484d5e" },
			{ LookPreset::Cinematic, "🎬", "#d9822b" },
			{ LookPreset::CyberNeon, "⚡", "#a855f7" },
			{ LookPreset::VhsSignal, "📼", "#e05666" },
			{ LookPreset::GlitchRgb, "📺", "#ec4899" },
			{ LookPreset::CameraShake, "📳", "#f59e0b" },
			{ LookPreset::ZoomPulse, "🔍", "#3b82f6" },
			{ LookPreset::FlashBeat, "✨", "#facc15" },
			{ LookPreset::Thermal, "🔥", "#ef4444" },
			{ LookPreset::Pixel8Bit, "👾", "#22c55e" },
			{ LookPreset::PsxRetro, "🕹", "#14b8a6" },
			{ LookPreset::DeepGlow, "🌙", "#60a5fa" },
			{ LookPreset::Comic, "💥", "#f97316" },
			{ LookPreset::BwFilm, "🎞", "#94a3b8" },
			{ LookPreset::VintageWarm, "🌅", "#d97706" },
			{ LookPreset::ColdTeal, "❄", "#06b6d4" },
			{ LookPreset::HighContrast, "◐", "#e2e8f0" },
			{ LookPreset::MirrorX, "🪞", "#8b5cf6" },
			{ LookPreset::MirrorQuad, "❖", "#6366f1" },
			{ LookPreset::Invert, "◑", "#f43f5e" },
		};
		for (int i = 0; i < int(std::size(kFxTiles)); ++i) {
			const auto &def = kFxTiles[i];
			auto *btn = new QPushButton(QString::fromUtf8(def.icon) + u" "_q + LookName(def.kind), fxHost);
			btn->setStyleSheet(u"QPushButton { text-align:left; padding:6px 8px; border-left: 3px solid %1; }"_q.arg(QString::fromLatin1(def.col)));
			connect(btn, &QPushButton::clicked, this, [=, kind = def.kind] {
				pushUndo();
				_proj.look = kind;
				syncInspector();
				refreshMonitorFrame();
				_timeline->update();
			});
			fxGrid->addWidget(btn, i / 2, i % 2);
		}
		fxScroll->setWidget(fxHost);
		fxLay->addWidget(fxScroll, 3);

		auto *l2 = new QLabel(u"TRANSITIONS"_q, fxPage); l2->setObjectName(u"PanelTitle"_q); fxLay->addWidget(l2);
		auto *trGrid = new QGridLayout();
		trGrid->setSpacing(4);
		for (int i = 0; i <= int(TransitionKind::CircleOpen); ++i) {
			auto *tb2 = new QPushButton(TransitionName(TransitionKind(i)), fxPage);
			connect(tb2, &QPushButton::clicked, this, [=] {
				pushUndo();
				_proj.transition = TransitionKind(i);
				syncInspector();
				refreshMonitorFrame();
				_timeline->update();
			});
			trGrid->addWidget(tb2, i / 2, i % 2);
		}
		fxLay->addLayout(trGrid);
		_leftTabs->addTab(fxPage, u"Effects"_q);

		auto *audPage = new QWidget();
		auto *audLay = new QVBoxLayout(audPage);
		audLay->setContentsMargins(8, 8, 8, 8);
		auto *l3 = new QLabel(u"OVERDRIVE MEME VOICE"_q, audPage); l3->setObjectName(u"PanelTitle"_q); audLay->addWidget(l3);
		auto *voiceList = new QListWidget(audPage);
		for (int i = 0; i <= int(AudioPreset::Megaphone); ++i) voiceList->addItem(AudioPresetName(AudioPreset(i)));
		connect(voiceList, &QListWidget::currentRowChanged, this, [=](int row) {
			if (row >= 0) { pushUndo(); _proj.audioPreset = AudioPreset(row); syncInspector(); refreshMonitorFrame(); }
		});
		audLay->addWidget(voiceList, 1);
		_leftTabs->addTab(audPage, u"Audio FX"_q);
		leftLay->addWidget(_leftTabs);

		// CENTER: Program Monitor + Transport
		auto *monCard = new QFrame(upperSplit);
		monCard->setObjectName(u"MonitorCard"_q);
		auto *monLay = new QVBoxLayout(monCard);
		monLay->setContentsMargins(0, 0, 0, 0);
		monLay->setSpacing(0);

		auto *monHdr = new QFrame(monCard);
		monHdr->setObjectName(u"PanelHeader"_q);
		monHdr->setFixedHeight(28);
		auto *mhl = new QHBoxLayout(monHdr);
		mhl->setContentsMargins(10, 0, 10, 0);
		auto *monTitle = new QLabel(u"Program: Sequence 01  ≡"_q, monHdr);
		monTitle->setObjectName(u"PanelTitle"_q);
		mhl->addWidget(monTitle);
		mhl->addStretch(1);
		_monFormatLbl = new QLabel(u"1280×720 · 30 fps"_q, monHdr);
		_monFormatLbl->setObjectName(u"BlueReadout"_q);
		mhl->addWidget(_monFormatLbl);
		monLay->addWidget(monHdr);

		_monitor = new ProgramMonitor(monCard);
		monLay->addWidget(_monitor, 1);

		auto *transBar = new QFrame(monCard);
		transBar->setObjectName(u"PanelHeader"_q);
		transBar->setFixedHeight(36);
		auto *trl = new QHBoxLayout(transBar);
		trl->setContentsMargins(10, 4, 10, 4);
		trl->setSpacing(5);

		_tcLabel = new QLabel(u"00:00:00:00"_q, transBar); _tcLabel->setObjectName(u"BlueReadout"_q); trl->addWidget(_tcLabel);
		_durLabel = new QLabel(u"/ 00:00:00:00"_q, transBar); _durLabel->setObjectName(u"Muted"_q); trl->addWidget(_durLabel);
		trl->addStretch(1);

		auto mkTr = [&](const QString &txt, const QString &tip, Fn<void()> cb, bool checkable = false) {
			auto *b = new QPushButton(txt, transBar);
			b->setObjectName(u"TransportBtn"_q);
			b->setToolTip(tip);
			b->setCheckable(checkable);
			connect(b, &QPushButton::clicked, this, [=] { cb(); });
			trl->addWidget(b);
			return b;
		};
		mkTr(u"⏮"_q, u"Start (Home)"_q, [=] { stopPlayback(); _proj.playhead = 0.0; refreshMonitorFrame(); updateTimecodes(); _timeline->update(); });
		mkTr(u"◀"_q, u"Prev frame (Left)"_q, [=] { stepPlayhead(-(1.0 / std::max(1, _proj.compFps))); });
		_playBtn = mkTr(u"▶"_q, u"Real-time Play/Pause (Space)"_q, [=] { togglePlayback(); }, true);
		mkTr(u"▶|"_q, u"Next frame (Right)"_q, [=] { stepPlayhead(1.0 / std::max(1, _proj.compFps)); });
		mkTr(u"⏭"_q, u"End (End)"_q, [=] { stopPlayback(); _proj.playhead = _proj.totalDuration(); refreshMonitorFrame(); updateTimecodes(); _timeline->update(); });
		_loopBtn = mkTr(u"🔁"_q, u"Loop playback"_q, [=] {}, true);
		_loopBtn->setChecked(true);

		trl->addStretch(1);
		auto *snapBtn = new QPushButton(u"📷 → Canvas"_q, transBar);
		snapBtn->setToolTip(u"Open current frame in xogram Canvas (Photo Editor)"_q);
		connect(snapBtn, &QPushButton::clicked, this, [=] {
			if (!_monitor->currentFrame().isNull()) {
				Xogram::Studio::OpenStudio({
					.image = _monitor->currentFrame(),
					.title = u"Motion Frame "_q + FormatTimecode(_proj.playhead, _proj.compFps),
				});
			}
		});
		trl->addWidget(snapBtn);
		monLay->addWidget(transBar);

		// RIGHT: Inspector (Clip / Color & FX / Audio / Sequence / Export)
		auto *rightCard = new QFrame(upperSplit);
		rightCard->setObjectName(u"PanelCard"_q);
		rightCard->setMinimumWidth(305);
		auto *rightLay = new QVBoxLayout(rightCard);
		rightLay->setContentsMargins(0, 0, 0, 0);
		_rightTabs = new QTabWidget(rightCard);
		buildClipTab();
		buildColorFxTab();
		buildAudioTab();
		buildSequenceTab();
		buildExportTab();
		rightLay->addWidget(_rightTabs);

		upperSplit->setSizes({ 255, 750, 355 });

		// BOTTOM: Timeline
		auto *tlCard = new QFrame(mainSplit);
		tlCard->setObjectName(u"PanelCard"_q);
		auto *tlLay = new QVBoxLayout(tlCard);
		tlLay->setContentsMargins(0, 0, 0, 0);
		tlLay->setSpacing(0);

		auto *tlBar = new QFrame(tlCard);
		tlBar->setObjectName(u"PanelHeader"_q);
		tlBar->setFixedHeight(34);
		auto *tbl = new QHBoxLayout(tlBar);
		tbl->setContentsMargins(8, 3, 8, 3);
		tbl->setSpacing(5);

		auto *tlTitle = new QLabel(u"TIMELINE  ≡"_q, tlBar); tlTitle->setObjectName(u"PanelTitle"_q); tbl->addWidget(tlTitle);
		tbl->addSpacing(6);

		_selectBtn = new QPushButton(u"⬉ Select (V)"_q, tlBar); _selectBtn->setCheckable(true); _selectBtn->setChecked(true);
		connect(_selectBtn, &QPushButton::clicked, this, [=] { setTool(TimelineTool::Select); }); tbl->addWidget(_selectBtn);
		_razorBtn = new QPushButton(u"✂ Razor (C)"_q, tlBar); _razorBtn->setCheckable(true);
		connect(_razorBtn, &QPushButton::clicked, this, [=] { setTool(TimelineTool::Razor); }); tbl->addWidget(_razorBtn);
		_rateBtn = new QPushButton(u"⏱ Stretch (R)"_q, tlBar); _rateBtn->setCheckable(true);
		connect(_rateBtn, &QPushButton::clicked, this, [=] { setTool(TimelineTool::RateStretch); }); tbl->addWidget(_rateBtn);
		auto *snapToggle = new QPushButton(u"🧲 Snap"_q, tlBar);
		snapToggle->setCheckable(true);
		snapToggle->setChecked(true);
		snapToggle->setToolTip(u"Magnetic snap to playhead, clip cuts & markers (hold Alt to bypass)"_q);
		connect(snapToggle, &QPushButton::toggled, this, [=](bool on) { _timeline->setSnapEnabled(on); });
		tbl->addWidget(snapToggle);

		auto mkTlBtn = [&](const QString &t, Fn<void()> cb) {
			auto *b = new QPushButton(t, tlBar);
			connect(b, &QPushButton::clicked, this, [=] { cb(); });
			tbl->addWidget(b);
		};
		mkTlBtn(u"◀"_q, [=] { reorderSelected(-1); });
		mkTlBtn(u"▶"_q, [=] { reorderSelected(+1); });
		mkTlBtn(u"Dup"_q, [=] { duplicateSelectedClip(); });
		mkTlBtn(u"🗑"_q, [=] { deleteSelectedClip(); });
		mkTlBtn(u"+ V"_q, [=] {
			pushUndo();
			_proj.extraVideoTracks.push_back({ u"Video %1"_q.arg(_proj.extraVideoTracks.size() + 2), true });
			_timeline->refreshHeight();
		});
		mkTlBtn(u"+ A"_q, [=] {
			pushUndo();
			_proj.audioTracks.push_back({ u"Audio %1"_q.arg(_proj.audioTracks.size() + 1), 100, false, false });
			_timeline->refreshHeight();
		});

		tbl->addStretch(1);
		auto *zLbl = new QLabel(u"Zoom"_q, tlBar); zLbl->setObjectName(u"Muted"_q); tbl->addWidget(zLbl);
		_zoomSlider = new QSlider(Qt::Horizontal, tlBar);
		_zoomSlider->setRange(20, 200); _zoomSlider->setValue(60); _zoomSlider->setFixedWidth(105);
		connect(_zoomSlider, &QSlider::valueChanged, this, [=](int v) { _timeline->setZoom(double(v)); });
		tbl->addWidget(_zoomSlider);
		mkTlBtn(u"Fit"_q, [=] {
			_timeline->fitToWindow();
			_zoomSlider->blockSignals(true); _zoomSlider->setValue(int(_timeline->zoom())); _zoomSlider->blockSignals(false);
		});
		tlLay->addWidget(tlBar);

		auto *tlScroll = new QScrollArea(tlCard);
		tlScroll->setWidgetResizable(true);
		tlScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		_timeline = new MotionTimeline(
			tlScroll,
			&_proj,
			[=] { pushUndo(); },
			[=] { refreshMonitorFrame(); updateTimecodes(); },
			[=] { syncMediaList(); syncInspector(); refreshMonitorFrame(); updateTimecodes(); },
			[=](int idx, double splitSrc) { sliceClipAtSourceTime(idx, splitSrc); },
			[=] { pickBgmAudio(); });
		tlScroll->setWidget(_timeline);
		tlLay->addWidget(tlScroll, 1);

		mainSplit->setSizes({ 540, 265 });
		root->addWidget(mainSplit, 1);

		// Real-time wall-clock synced playback timer (runs at true Composition FPS up to 60 FPS!)
		_playTimer = new QTimer(this);
		_playTimer->setTimerType(Qt::PreciseTimer);
		_playTimer->setInterval(16);
		connect(_playTimer, &QTimer::timeout, this, [=] {
			const double total = _proj.totalDuration();
			if (total <= 0.05) { stopPlayback(); return; }
			const double elapsed = _playClock.elapsed() / 1000.0;
			double next = _playStartHead + elapsed;
			if (next >= total) {
				if (_loopBtn->isChecked()) {
					_playClock.restart();
					_playStartHead = 0.0;
					next = 0.0;
				} else {
					next = total;
					stopPlayback();
				}
			}
			_proj.playhead = next;
			refreshMonitorFrame();
			updateTimecodes();
			_timeline->update();
		});

		switchWorkspace(0);
	}

	void buildClipTab() {
		auto *sc = new QScrollArea(); sc->setWidgetResizable(true);
		auto *pg = new QWidget(); auto *lay = new QVBoxLayout(pg);
		lay->setContentsMargins(10, 10, 10, 10); lay->setSpacing(7);

		auto *h1 = new QLabel(u"CLIP TIMING & SPEED"_q, pg); h1->setObjectName(u"PanelTitle"_q); lay->addWidget(h1);
		_clipInfoLbl = new QLabel(u"No clip selected"_q, pg); _clipInfoLbl->setObjectName(u"Muted"_q); lay->addWidget(_clipInfoLbl);

		auto *g = new QGridLayout();
		auto mkDbl = [&](int row, const QString &lbl, double lo, double hi, double step, const QString &suf, Fn<void(double)> cb) {
			g->addWidget(new QLabel(lbl, pg), row, 0);
			auto *sp = new QDoubleSpinBox(pg);
			sp->setRange(lo, hi); sp->setSingleStep(step); sp->setDecimals(2); sp->setSuffix(suf);
			connect(sp, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [=](double v) {
				if (!_updatingUi) cb(v);
			});
			g->addWidget(sp, row, 1);
			return sp;
		};
		_trimInSpin = mkDbl(0, u"Trim In"_q, 0.0, 3600.0, 0.1, u" s"_q, [=](double v) {
			if (_proj.selectedClip < 0) return;
			auto &c = _proj.clips[_proj.selectedClip]; c.trimStart = std::clamp(v, 0.0, c.trimEnd - 0.2);
			_timeline->update(); updateTimecodes(); refreshMonitorFrame();
		});
		_trimOutSpin = mkDbl(1, u"Trim Out"_q, 0.2, 3600.0, 0.1, u" s"_q, [=](double v) {
			if (_proj.selectedClip < 0) return;
			auto &c = _proj.clips[_proj.selectedClip]; c.trimEnd = std::clamp(v, c.trimStart + 0.2, c.sourceDuration);
			_timeline->update(); updateTimecodes();
		});
		_speedSpin = mkDbl(2, u"Speed"_q, 0.25, 4.0, 0.25, u"x"_q, [=](double v) {
			if (_proj.selectedClip < 0) return;
			_proj.clips[_proj.selectedClip].speed = std::clamp(v, 0.25, 4.0);
			_timeline->update(); updateTimecodes();
		});
		_fadeInSpin = mkDbl(3, u"Fade In"_q, 0.0, 5.0, 0.1, u" s"_q, [=](double v) {
			if (_proj.selectedClip < 0) return;
			_proj.clips[_proj.selectedClip].fadeInSec = v; refreshMonitorFrame();
		});
		_fadeOutSpin = mkDbl(4, u"Fade Out"_q, 0.0, 5.0, 0.1, u" s"_q, [=](double v) {
			if (_proj.selectedClip < 0) return;
			_proj.clips[_proj.selectedClip].fadeOutSec = v; refreshMonitorFrame();
		});
		lay->addLayout(g);

		auto *h2 = new QLabel(u"CLIP TRANSFORM & OPACITY"_q, pg); h2->setObjectName(u"PanelTitle"_q); lay->addWidget(h2);
		auto *tg = new QGridLayout();
		auto mkT = [&](int row, const QString &lbl, double lo, double hi, double step, const QString &suf, Fn<void(double)> cb) {
			tg->addWidget(new QLabel(lbl, pg), row, 0);
			auto *sp = new QDoubleSpinBox(pg);
			sp->setRange(lo, hi); sp->setSingleStep(step); sp->setDecimals(1); sp->setSuffix(suf);
			connect(sp, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [=](double v) {
				if (!_updatingUi) { cb(v); refreshMonitorFrame(); }
			});
			tg->addWidget(sp, row, 1);
			return sp;
		};
		_scaleSpin = mkT(0, u"Scale"_q, 10.0, 300.0, 5.0, u"%"_q, [=](double v) { if (_proj.selectedClip >= 0) _proj.clips[_proj.selectedClip].scalePct = v; });
		_posXSpin = mkT(1, u"Pos X"_q, -100.0, 100.0, 2.0, u"%"_q, [=](double v) { if (_proj.selectedClip >= 0) _proj.clips[_proj.selectedClip].posX = v; });
		_posYSpin = mkT(2, u"Pos Y"_q, -100.0, 100.0, 2.0, u"%"_q, [=](double v) { if (_proj.selectedClip >= 0) _proj.clips[_proj.selectedClip].posY = v; });
		_rotSpin = mkT(3, u"Rotation"_q, -180.0, 180.0, 5.0, u"°"_q, [=](double v) { if (_proj.selectedClip >= 0) _proj.clips[_proj.selectedClip].rotateDeg = v; });
		_opSpin = mkT(4, u"Opacity"_q, 0.0, 100.0, 5.0, u"%"_q, [=](double v) { if (_proj.selectedClip >= 0) _proj.clips[_proj.selectedClip].opacityPct = v; });
		lay->addLayout(tg);

		// Motion Keyframes (smoothstep Start -> End Ken Burns / Zoom / Pan)
		_animMotionCheck = new QCheckBox(u"Animate Motion (Start → End Keyframe)"_q, pg);
		connect(_animMotionCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (!_updatingUi && _proj.selectedClip >= 0) {
				_proj.clips[_proj.selectedClip].animateMotion = on;
				refreshMonitorFrame();
			}
		});
		lay->addWidget(_animMotionCheck);
		auto *kg = new QGridLayout();
		auto mkK = [&](int row, const QString &lbl, double lo, double hi, double step, const QString &suf, Fn<void(double)> cb) {
			kg->addWidget(new QLabel(lbl, pg), row, 0);
			auto *sp = new QDoubleSpinBox(pg);
			sp->setRange(lo, hi); sp->setSingleStep(step); sp->setDecimals(1); sp->setSuffix(suf);
			connect(sp, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [=](double v) {
				if (!_updatingUi) { cb(v); refreshMonitorFrame(); }
			});
			kg->addWidget(sp, row, 1);
			return sp;
		};
		_endScaleSpin = mkK(0, u"End Scale"_q, 10.0, 300.0, 5.0, u"%"_q, [=](double v) { if (_proj.selectedClip >= 0) _proj.clips[_proj.selectedClip].endScalePct = v; });
		_endPosXSpin = mkK(1, u"End Pos X"_q, -100.0, 100.0, 2.0, u"%"_q, [=](double v) { if (_proj.selectedClip >= 0) _proj.clips[_proj.selectedClip].endPosX = v; });
		_endPosYSpin = mkK(2, u"End Pos Y"_q, -100.0, 100.0, 2.0, u"%"_q, [=](double v) { if (_proj.selectedClip >= 0) _proj.clips[_proj.selectedClip].endPosY = v; });
		_endRotSpin = mkK(3, u"End Rotate"_q, -180.0, 180.0, 5.0, u"°"_q, [=](double v) { if (_proj.selectedClip >= 0) _proj.clips[_proj.selectedClip].endRotateDeg = v; });
		lay->addLayout(kg);

		// V2 Overlay (Sticker / PNG / PiP) Inspector
		auto *hOv = new QLabel(u"V2 OVERLAY (PNG / STICKER)"_q, pg); hOv->setObjectName(u"PanelTitle"_q); lay->addWidget(hOv);
		_ovInfoLbl = new QLabel(u"Click + Overlay or select on V2 track"_q, pg); _ovInfoLbl->setObjectName(u"Muted"_q); lay->addWidget(_ovInfoLbl);
		auto *og = new QGridLayout();
		auto mkOv = [&](int row, const QString &lbl, double lo, double hi, double step, const QString &suf, Fn<void(double)> cb) {
			og->addWidget(new QLabel(lbl, pg), row, 0);
			auto *sp = new QDoubleSpinBox(pg);
			sp->setRange(lo, hi); sp->setSingleStep(step); sp->setDecimals(1); sp->setSuffix(suf);
			connect(sp, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [=](double v) {
				if (!_updatingUi && _proj.selectedOverlay >= 0 && _proj.selectedOverlay < int(_proj.overlays.size())) {
					cb(v);
					_timeline->update();
					refreshMonitorFrame();
				}
			});
			og->addWidget(sp, row, 1);
			return sp;
		};
		_ovScaleSpin = mkOv(0, u"Ov Scale"_q, 5.0, 250.0, 5.0, u"%"_q, [=](double v) { _proj.overlays[_proj.selectedOverlay].scalePct = v; });
		_ovPosXSpin = mkOv(1, u"Ov Pos X"_q, -100.0, 100.0, 2.0, u"%"_q, [=](double v) { _proj.overlays[_proj.selectedOverlay].posX = v; });
		_ovPosYSpin = mkOv(2, u"Ov Pos Y"_q, -100.0, 100.0, 2.0, u"%"_q, [=](double v) { _proj.overlays[_proj.selectedOverlay].posY = v; });
		_ovOpSpin = mkOv(3, u"Ov Opacity"_q, 0.0, 100.0, 5.0, u"%"_q, [=](double v) { _proj.overlays[_proj.selectedOverlay].opacityPct = v; });
		lay->addLayout(og);
		auto *ovDelBtn = new QPushButton(u"🗑 Delete Selected Overlay"_q, pg);
		connect(ovDelBtn, &QPushButton::clicked, this, [=] {
			if (_proj.selectedOverlay >= 0 && _proj.selectedOverlay < int(_proj.overlays.size())) {
				pushUndo();
				_proj.overlays.erase(_proj.overlays.begin() + _proj.selectedOverlay);
				_proj.selectedOverlay = _proj.overlays.empty() ? -1 : std::min(_proj.selectedOverlay, int(_proj.overlays.size()) - 1);
				syncAllUi();
			}
		});
		lay->addWidget(ovDelBtn);

		auto *h3 = new QLabel(u"TRANSITION & TITLES"_q, pg); h3->setObjectName(u"PanelTitle"_q); lay->addWidget(h3);
		_transCombo = new QComboBox(pg);
		for (int i = 0; i <= int(TransitionKind::CircleOpen); ++i) _transCombo->addItem(TransitionName(TransitionKind(i)));
		connect(_transCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (!_updatingUi) { _proj.transition = TransitionKind(idx); refreshMonitorFrame(); _timeline->update(); }
		});
		lay->addWidget(_transCombo);

		_titleEdit = new QLineEdit(pg); _titleEdit->setPlaceholderText(u"On-screen title / meme caption…"_q);
		connect(_titleEdit, &QLineEdit::textChanged, this, [=](const QString &t) {
			if (!_updatingUi) { _proj.titleText = t; refreshMonitorFrame(); _timeline->update(); }
		});
		lay->addWidget(_titleEdit);

		auto *tRow = new QHBoxLayout();
		_titlePosCombo = new QComboBox(pg); _titlePosCombo->addItems({ u"Hidden"_q, u"Top"_q, u"Center"_q, u"Bottom"_q }); _titlePosCombo->setCurrentIndex(3);
		connect(_titlePosCombo, &QComboBox::currentIndexChanged, this, [=](int i) { if (!_updatingUi) { _proj.titlePosition = i; refreshMonitorFrame(); } });
		_titleStyleCombo = new QComboBox(pg); _titleStyleCombo->addItems({ u"White Bold"_q, u"Yellow Meme"_q, u"Cyber Cyan"_q });
		connect(_titleStyleCombo, &QComboBox::currentIndexChanged, this, [=](int i) { if (!_updatingUi) { _proj.titleStyle = i; refreshMonitorFrame(); } });
		tRow->addWidget(_titlePosCombo); tRow->addWidget(_titleStyleCombo);
		lay->addLayout(tRow);

		lay->addStretch(1);
		sc->setWidget(pg);
		_rightTabs->addTab(sc, u"Clip"_q);
	}

	void buildColorFxTab() {
		auto *sc = new QScrollArea(); sc->setWidgetResizable(true);
		auto *pg = new QWidget(); auto *lay = new QVBoxLayout(pg);
		lay->setContentsMargins(10, 10, 10, 10); lay->setSpacing(7);

		auto *h1 = new QLabel(u"EFFECTS & STYLE"_q, pg); h1->setObjectName(u"PanelTitle"_q); lay->addWidget(h1);
		_lookCombo = new QComboBox(pg);
		for (int i = 0; i <= int(LookPreset::Invert); ++i) _lookCombo->addItem(LookName(LookPreset(i)));
		connect(_lookCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (!_updatingUi) { _proj.look = LookPreset(idx); refreshMonitorFrame(); _timeline->update(); }
		});
		lay->addWidget(_lookCombo);

		_posterizeCombo = new QComboBox(pg);
		_posterizeCombo->addItems({ u"Posterize: Sequence FPS"_q, u"Posterize: 15 FPS (Anime)"_q, u"Posterize: 12 FPS (Spider-Verse)"_q, u"Posterize: 8 FPS"_q, u"Posterize: 6 FPS"_q });
		connect(_posterizeCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (_updatingUi) return;
			static constexpr int kFps[] = { 0, 15, 12, 8, 6 };
			_proj.posterizeFps = kFps[std::clamp(idx, 0, 4)];
			refreshMonitorFrame(); _timeline->update();
		});
		lay->addWidget(_posterizeCombo);

		auto *h2 = new QLabel(u"LIVE COLOR GRADING"_q, pg); h2->setObjectName(u"PanelTitle"_q); lay->addWidget(h2);
		auto addSl = [&](const QString &name, int lo, int hi, int *target) {
			auto *row = new QHBoxLayout();
			row->addWidget(new QLabel(name, pg));
			auto *val = new QLabel(u"0"_q, pg); val->setObjectName(u"BlueReadout"_q);
			row->addStretch(1); row->addWidget(val);
			lay->addLayout(row);
			auto *sl = new QSlider(Qt::Horizontal, pg); sl->setRange(lo, hi); sl->setValue(0);
			connect(sl, &QSlider::valueChanged, this, [=](int v) {
				*target = v;
				val->setText(v > 0 ? u"+%1"_q.arg(v) : QString::number(v));
				if (!_updatingUi) refreshMonitorFrame();
			});
			lay->addWidget(sl);
			return sl;
		};
		_brightSlider = addSl(u"Brightness"_q, -50, 50, &_proj.brightness);
		_contrastSlider = addSl(u"Contrast"_q, -50, 50, &_proj.contrast);
		_satSlider = addSl(u"Saturation"_q, -100, 100, &_proj.saturation);
		_tempSlider = addSl(u"Temperature"_q, -50, 50, &_proj.temperature);

		_rgbCheck = new QCheckBox(u"RGB Chromatic Split"_q, pg);
		connect(_rgbCheck, &QCheckBox::toggled, this, [=](bool on) { if (!_updatingUi) { _proj.chromaticSplit = on; refreshMonitorFrame(); } });
		lay->addWidget(_rgbCheck);
		_grainCheck = new QCheckBox(u"35mm Film Grain"_q, pg);
		connect(_grainCheck, &QCheckBox::toggled, this, [=](bool on) { if (!_updatingUi) { _proj.filmGrain = on; refreshMonitorFrame(); } });
		lay->addWidget(_grainCheck);
		_vigCheck = new QCheckBox(u"Cinema Vignette"_q, pg);
		connect(_vigCheck, &QCheckBox::toggled, this, [=](bool on) { if (!_updatingUi) { _proj.vignette = on; refreshMonitorFrame(); } });
		lay->addWidget(_vigCheck);

		auto *rst = new QPushButton(u"Reset Color & FX"_q, pg);
		connect(rst, &QPushButton::clicked, this, [=] {
			pushUndo();
			_proj.look = LookPreset::None; _proj.posterizeFps = 0;
			_proj.brightness = _proj.contrast = _proj.saturation = _proj.temperature = 0;
			_proj.chromaticSplit = _proj.filmGrain = _proj.vignette = false;
			syncInspector(); refreshMonitorFrame(); _timeline->update();
		});
		lay->addWidget(rst);
		lay->addStretch(1);
		sc->setWidget(pg);
		_rightTabs->addTab(sc, u"Color"_q);
	}

	void buildAudioTab() {
		auto *sc = new QScrollArea(); sc->setWidgetResizable(true);
		auto *pg = new QWidget(); auto *lay = new QVBoxLayout(pg);
		lay->setContentsMargins(10, 10, 10, 10); lay->setSpacing(8);

		auto *h1 = new QLabel(u"A1 — CLIP AUDIO & MEME VOICE"_q, pg); h1->setObjectName(u"PanelTitle"_q); lay->addWidget(h1);
		_voiceCombo = new QComboBox(pg);
		for (int i = 0; i <= int(AudioPreset::Megaphone); ++i) _voiceCombo->addItem(AudioPresetName(AudioPreset(i)));
		connect(_voiceCombo, &QComboBox::currentIndexChanged, this, [=](int idx) { if (!_updatingUi) _proj.audioPreset = AudioPreset(idx); });
		lay->addWidget(_voiceCombo);

		auto *vRow = new QHBoxLayout();
		vRow->addWidget(new QLabel(u"Clip Volume"_q, pg));
		_origVolLbl = new QLabel(u"100%"_q, pg); _origVolLbl->setObjectName(u"BlueReadout"_q);
		vRow->addStretch(1); vRow->addWidget(_origVolLbl); lay->addLayout(vRow);
		_origVolSlider = new QSlider(Qt::Horizontal, pg); _origVolSlider->setRange(0, 200); _origVolSlider->setValue(100);
		connect(_origVolSlider, &QSlider::valueChanged, this, [=](int v) { _proj.origVolumePct = v; _origVolLbl->setText(u"%1%"_q.arg(v)); });
		lay->addWidget(_origVolSlider);

		_muteClipCheck = new QCheckBox(u"Mute A1 Clip Audio"_q, pg);
		connect(_muteClipCheck, &QCheckBox::toggled, this, [=](bool on) { if (!_updatingUi) { _proj.muteClipAudio = on; _timeline->update(); } });
		lay->addWidget(_muteClipCheck);

		auto *h2 = new QLabel(u"A2 — MUSIC / SFX TRACK"_q, pg); h2->setObjectName(u"PanelTitle"_q); lay->addWidget(h2);
		_bgmLabel = new QLabel(u"No music/SFX loaded"_q, pg); _bgmLabel->setObjectName(u"Muted"_q); lay->addWidget(_bgmLabel);
		auto *br = new QHBoxLayout();
		auto *pBtn = new QPushButton(u"+ Load Audio"_q, pg); connect(pBtn, &QPushButton::clicked, this, [=] { pickBgmAudio(); });
		auto *cBtn = new QPushButton(u"Remove"_q, pg); connect(cBtn, &QPushButton::clicked, this, [=] { pushUndo(); _proj.bgmPath.clear(); _proj.bgmPeaks.clear(); syncInspector(); _timeline->update(); });
		br->addWidget(pBtn); br->addWidget(cBtn); lay->addLayout(br);

		auto *bRow = new QHBoxLayout();
		bRow->addWidget(new QLabel(u"BGM Volume"_q, pg));
		_bgmVolLbl = new QLabel(u"45%"_q, pg); _bgmVolLbl->setObjectName(u"BlueReadout"_q);
		bRow->addStretch(1); bRow->addWidget(_bgmVolLbl); lay->addLayout(bRow);
		_bgmVolSlider = new QSlider(Qt::Horizontal, pg); _bgmVolSlider->setRange(0, 150); _bgmVolSlider->setValue(45);
		connect(_bgmVolSlider, &QSlider::valueChanged, this, [=](int v) { _proj.bgmVolumePct = v; _bgmVolLbl->setText(u"%1%"_q.arg(v)); _timeline->update(); });
		lay->addWidget(_bgmVolSlider);

		lay->addStretch(1);
		sc->setWidget(pg);
		_rightTabs->addTab(sc, u"Audio"_q);
	}

	void buildSequenceTab() {
		auto *sc = new QScrollArea(); sc->setWidgetResizable(true);
		auto *pg = new QWidget(); auto *lay = new QVBoxLayout(pg);
		lay->setContentsMargins(10, 10, 10, 10); lay->setSpacing(8);

		auto *h1 = new QLabel(u"COMPOSITION / SEQUENCE SETTINGS"_q, pg); h1->setObjectName(u"PanelTitle"_q); lay->addWidget(h1);

		auto *presetGrid = new QGridLayout();
		struct SeqPre { const char *name; int w; int h; };
		static constexpr SeqPre kSeqs[] = {
			{ "1080p 16:9", 1920, 1080 },
			{ "720p 16:9", 1280, 720 },
			{ "Shorts 9:16", 1080, 1920 },
			{ "Square 1:1", 1080, 1080 },
			{ "Round 480", 480, 480 },
			{ "Sticker 512", 512, 512 },
		};
		for (int i = 0; i < 6; ++i) {
			auto *b = new QPushButton(QString::fromLatin1(kSeqs[i].name), pg);
			const int pw = kSeqs[i].w, ph = kSeqs[i].h;
			connect(b, &QPushButton::clicked, this, [=] {
				pushUndo();
				_proj.compWidth = pw;
				_proj.compHeight = ph;
				_proj.exportPreset = ExportPreset::CustomSequence;
				syncInspector();
				refreshMonitorFrame();
			});
			presetGrid->addWidget(b, i / 2, i % 2);
		}
		lay->addLayout(presetGrid);

		auto *sg = new QGridLayout();
		sg->addWidget(new QLabel(u"Width (px)"_q, pg), 0, 0);
		_compWSpin = new QSpinBox(pg); _compWSpin->setRange(64, 3840); _compWSpin->setSingleStep(16); _compWSpin->setValue(1280);
		connect(_compWSpin, qOverload<int>(&QSpinBox::valueChanged), this, [=](int v) {
			if (!_updatingUi) { _proj.compWidth = v & ~1; _proj.exportPreset = ExportPreset::CustomSequence; refreshMonitorFrame(); }
		});
		sg->addWidget(_compWSpin, 0, 1);

		sg->addWidget(new QLabel(u"Height (px)"_q, pg), 1, 0);
		_compHSpin = new QSpinBox(pg); _compHSpin->setRange(64, 3840); _compHSpin->setSingleStep(16); _compHSpin->setValue(720);
		connect(_compHSpin, qOverload<int>(&QSpinBox::valueChanged), this, [=](int v) {
			if (!_updatingUi) { _proj.compHeight = v & ~1; _proj.exportPreset = ExportPreset::CustomSequence; refreshMonitorFrame(); }
		});
		sg->addWidget(_compHSpin, 1, 1);

		sg->addWidget(new QLabel(u"Frame Rate"_q, pg), 2, 0);
		_fpsCombo = new QComboBox(pg);
		_fpsCombo->addItems({ u"24 FPS (Cinema)"_q, u"25 FPS (PAL)"_q, u"30 FPS (Standard)"_q, u"48 FPS (Smooth)"_q, u"60 FPS (Pro)"_q });
		_fpsCombo->setCurrentIndex(2);
		connect(_fpsCombo, &QComboBox::currentIndexChanged, this, [=](int i) {
			if (_updatingUi) return;
			static constexpr int kFps[] = { 24, 25, 30, 48, 60 };
			_proj.compFps = kFps[std::clamp(i, 0, 4)];
			updateTimecodes();
			refreshMonitorFrame();
			_timeline->update();
		});
		sg->addWidget(_fpsCombo, 2, 1);

		sg->addWidget(new QLabel(u"Canvas Fill"_q, pg), 3, 0);
		_bgFillCombo = new QComboBox(pg);
		_bgFillCombo->addItems({ u"Pure Black"_q, u"Blurred Video BG"_q, u"Dark Slate"_q });
		connect(_bgFillCombo, &QComboBox::currentIndexChanged, this, [=](int i) {
			if (!_updatingUi) { _proj.bgFillMode = i; refreshMonitorFrame(); }
		});
		sg->addWidget(_bgFillCombo, 3, 1);
		lay->addLayout(sg);

		auto *qRow = new QHBoxLayout();
		qRow->addWidget(new QLabel(u"Quality (CRF)"_q, pg));
		_crfLbl = new QLabel(u"21"_q, pg); _crfLbl->setObjectName(u"BlueReadout"_q);
		qRow->addStretch(1); qRow->addWidget(_crfLbl); lay->addLayout(qRow);
		_crfSlider = new QSlider(Qt::Horizontal, pg); _crfSlider->setRange(16, 32); _crfSlider->setValue(21);
		connect(_crfSlider, &QSlider::valueChanged, this, [=](int v) { _proj.exportCrf = v; _crfLbl->setText(QString::number(v)); });
		lay->addWidget(_crfSlider);

		lay->addStretch(1);
		sc->setWidget(pg);
		_rightTabs->addTab(sc, u"Seq"_q);
	}

	void buildExportTab() {
		auto *sc = new QScrollArea(); sc->setWidgetResizable(true);
		auto *pg = new QWidget(); auto *lay = new QVBoxLayout(pg);
		lay->setContentsMargins(10, 10, 10, 10); lay->setSpacing(8);

		auto *h1 = new QLabel(u"NATIVE IN-PROCESS RENDER (NO EXTERNAL FFMPEG)"_q, pg); h1->setObjectName(u"PanelTitle"_q); lay->addWidget(h1);
		_exportCombo = new QComboBox(pg);
		for (int i = 0; i <= int(ExportPreset::CustomSequence); ++i) _exportCombo->addItem(ExportPresetName(ExportPreset(i)));
		connect(_exportCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (!_updatingUi) { _proj.exportPreset = ExportPreset(idx); refreshMonitorFrame(); }
		});
		lay->addWidget(_exportCombo);

		_renderProgress = new QProgressBar(pg); _renderProgress->setRange(0, 100); _renderProgress->hide(); lay->addWidget(_renderProgress);
		_renderStatus = new QLabel(u"Ready — 100% built-in libavcodec render engine."_q, pg);
		_renderStatus->setObjectName(u"Muted"_q); _renderStatus->setWordWrap(true); lay->addWidget(_renderStatus);

		_cancelExportBtn = new QPushButton(u"Cancel Render"_q, pg);
		_cancelExportBtn->hide();
		connect(_cancelExportBtn, &QPushButton::clicked, this, [=] { _cancelExport.store(true); });
		lay->addWidget(_cancelExportBtn);

		auto *sendBtn = new QPushButton(_onExport ? u"Render & Send to Chat"_q : u"Render & Send to Friend…"_q, pg);
		sendBtn->setObjectName(u"AccentBtn"_q);
		connect(sendBtn, &QPushButton::clicked, this, [=] { runExport(false); });
		lay->addWidget(sendBtn);
		auto *saveBtn = new QPushButton(u"Render & Save to Disk…"_q, pg);
		connect(saveBtn, &QPushButton::clicked, this, [=] { runExport(true); });
		lay->addWidget(saveBtn);

		lay->addStretch(1);
		sc->setWidget(pg);
		_rightTabs->addTab(sc, u"Export"_q);
	}

	void switchWorkspace(int idx) {
		for (int i = 0; i < int(_wsBtns.size()); ++i) _wsBtns[i]->setChecked(i == idx);
		_rightTabs->setCurrentIndex(std::clamp(idx, 0, _rightTabs->count() - 1));
		if (idx == 0) _leftTabs->setCurrentIndex(0);
		else if (idx == 1) _leftTabs->setCurrentIndex(1);
		else if (idx == 2) _leftTabs->setCurrentIndex(2);
	}

	void setTool(TimelineTool t) {
		_selectBtn->setChecked(t == TimelineTool::Select);
		_razorBtn->setChecked(t == TimelineTool::Razor);
		_rateBtn->setChecked(t == TimelineTool::RateStretch);
		_timeline->setTool(t);
	}

	void addVideoPath(const QString &path) {
		Clip c;
		if (!ProbeMediaNative(path, c)) return;
		pushUndo();
		const double insertStart = _proj.mainTrackDuration();
		c.color = ClipColorForIndex(int(_proj.clips.size()));
		{
			NativeVideoDecoder thumbDec(path);
			constexpr int kThumbs = 5;
			c.thumbs.reserve(kThumbs);
			for (int ti = 0; ti < kThumbs; ++ti) {
				const double t = (c.sourceDuration * (ti + 0.5)) / double(kThumbs);
				QImage img = thumbDec.decodeAt(t, 128);
				if (!img.isNull()) {
					c.thumbs.push_back(std::move(img));
				}
			}
		}
		if (_proj.clips.empty()) {
			const double s = (std::max(c.width, c.height) > 1920) ? (1920.0 / std::max(c.width, c.height)) : 1.0;
			_proj.compWidth = std::max(64, int(std::lround(c.width * s)) & ~1);
			_proj.compHeight = std::max(64, int(std::lround(c.height * s)) & ~1);
			_proj.compFps = (c.sourceFps >= 50.0) ? 60 : (c.sourceFps <= 26.0 ? 24 : 30);
		}
		const double clipDur = c.sourceDuration;
		const QString clipLabel = c.label;
		_proj.clips.push_back(std::move(c));
		_proj.selectedClip = int(_proj.clips.size()) - 1;

		// Smart Multi-Stream Audio Auto-Allocation (e.g. OBS 3-track MKV/MP4 -> A1, A2, A3!)
		const auto streams = ProbeAudioStreamsNative(path);
		if (!streams.empty()) {
			static const std::array<QColor, 5> kACols = {
				QColor(0x25, 0x6b, 0x59), QColor(0x4a, 0x45, 0x86),
				QColor(0x2d, 0x5c, 0x7d), QColor(0x73, 0x53, 0x38), QColor(0x3f, 0x70, 0x42),
			};
			while (_proj.audioTracks.size() < streams.size()) {
				const int idx = int(_proj.audioTracks.size());
				_proj.audioTracks.push_back({ streams[idx].label, 100, false, false });
			}
			for (int si = 0; si < int(streams.size()); ++si) {
				if (_proj.audioClips.empty() && si < int(_proj.audioTracks.size())) {
					_proj.audioTracks[si].name = streams[si].label;
				}
				AudioClip ac;
				ac.path = path;
				ac.label = (streams.size() > 1)
					? u"%1 · %2"_q.arg(clipLabel, streams[si].label)
					: clipLabel;
				ac.audioStreamIndex = streams[si].streamIndex;
				ac.trackIndex = si;
				ac.startSec = insertStart;
				ac.sourceDuration = clipDur;
				ac.trimStart = 0.0;
				ac.trimEnd = clipDur;
				ac.color = kACols[si % kACols.size()];
				ac.peaks = ExtractAudioPeaksNative(path, 96, streams[si].streamIndex);
				_proj.audioClips.push_back(std::move(ac));
			}
		}

		syncAllUi();
		_timeline->fitToWindow();
		_zoomSlider->blockSignals(true); _zoomSlider->setValue(int(_timeline->zoom())); _zoomSlider->blockSignals(false);
	}

	void addPipVideoPath(const QString &path) {
		Clip probed;
		if (!ProbeMediaNative(path, probed)) return;
		pushUndo();
		// Pick a free V2..Vn track at playhead (or allocate a new one!)
		int targetV = -1;
		for (int ti = 0; ti < int(_proj.extraVideoTracks.size()); ++ti) {
			bool busy = false;
			for (const auto &ov : _proj.overlays) {
				if (ov.trackIndex == ti && _proj.playhead >= ov.startSec && _proj.playhead < ov.startSec + ov.durationSec) {
					busy = true; break;
				}
			}
			if (!busy) { targetV = ti; break; }
		}
		if (targetV < 0) {
			targetV = int(_proj.extraVideoTracks.size());
			_proj.extraVideoTracks.push_back({ u"PiP %1"_q.arg(targetV + 2), true });
		}
		OverlayItem ov;
		ov.path = path;
		ov.label = probed.label;
		ov.isVideo = true;
		ov.trackIndex = targetV;
		ov.startSec = _proj.playhead;
		ov.sourceDuration = probed.sourceDuration;
		ov.durationSec = probed.sourceDuration;
		ov.scalePct = 42.0;
		{
			NativeVideoDecoder dec(path);
			ov.image = dec.decodeAt(probed.sourceDuration * 0.25, 160);
		}
		_proj.overlays.push_back(std::move(ov));
		_proj.selectedOverlay = int(_proj.overlays.size()) - 1;
		// Also extract PiP audio on a free audio track if present!
		const auto streams = ProbeAudioStreamsNative(path);
		if (!streams.empty()) {
			addAudioPath(path, streams[0].streamIndex, probed.sourceDuration, probed.label);
		}
		syncAllUi();
	}

	void addOverlayImagePath(const QString &path) {
		QImage img(path);
		if (img.isNull()) return;
		pushUndo();
		int targetV = 0;
		for (int ti = 0; ti < int(_proj.extraVideoTracks.size()); ++ti) {
			bool busy = false;
			for (const auto &ov : _proj.overlays) {
				if (ov.trackIndex == ti && _proj.playhead >= ov.startSec && _proj.playhead < ov.startSec + ov.durationSec) {
					busy = true; break;
				}
			}
			if (!busy) { targetV = ti; break; }
		}
		OverlayItem ov;
		ov.path = path;
		ov.label = QFileInfo(path).fileName();
		ov.image = img.convertToFormat(QImage::Format_RGBA8888);
		ov.trackIndex = targetV;
		ov.startSec = _proj.playhead;
		ov.durationSec = std::clamp(std::max(2.0, _proj.totalDuration() - _proj.playhead), 1.5, 6.0);
		_proj.overlays.push_back(std::move(ov));
		_proj.selectedOverlay = int(_proj.overlays.size()) - 1;
		syncAllUi();
	}

	void addAudioPath(const QString &path, int forcedStream = -1, double knownDur = 0.0, const QString &customLabel = QString()) {
		double dur = knownDur;
		int streamIdx = forcedStream;
		if (streamIdx < 0 || dur <= 0.05) {
			const auto streams = ProbeAudioStreamsNative(path, &dur);
			if (streams.empty()) return;
			streamIdx = streams[0].streamIndex;
		}
		pushUndo();
		// Find first free audio track at playhead, preferring A2+ for music/SFX, or allocate a new track!
		int targetA = -1;
		const int startSearch = (_proj.audioTracks.size() >= 2 && !_proj.clips.empty()) ? 1 : 0;
		for (int pass = 0; pass < 2 && targetA < 0; ++pass) {
			for (int ai = (pass == 0 ? startSearch : 0); ai < int(_proj.audioTracks.size()); ++ai) {
				bool busy = false;
				for (const auto &ac : _proj.audioClips) {
					if (ac.trackIndex == ai && _proj.playhead >= ac.startSec && _proj.playhead < ac.startSec + ac.outputDuration()) {
						busy = true; break;
					}
				}
				if (!busy) { targetA = ai; break; }
			}
		}
		if (targetA < 0) {
			targetA = int(_proj.audioTracks.size());
			_proj.audioTracks.push_back({ u"SFX / Audio %1"_q.arg(targetA + 1), 100, false, false });
		}
		AudioClip ac;
		ac.path = path;
		ac.label = customLabel.isEmpty() ? QFileInfo(path).completeBaseName() : customLabel;
		ac.audioStreamIndex = streamIdx;
		ac.trackIndex = targetA;
		ac.startSec = _proj.playhead;
		ac.sourceDuration = dur;
		ac.trimStart = 0.0;
		ac.trimEnd = dur;
		ac.color = QColor(0x52, 0x42, 0x8f);
		ac.peaks = ExtractAudioPeaksNative(path, 128, streamIdx);
		_proj.audioClips.push_back(std::move(ac));
		_proj.selectedAudioClip = int(_proj.audioClips.size()) - 1;
		syncAllUi();
	}

	void pickAndAddVideos() {
		const auto files = QFileDialog::getOpenFileNames(this, u"Import Video Clips"_q, QString(),
			u"Videos (*.mp4 *.mkv *.webm *.mov *.avi *.gif);;All Files (*)"_q);
		for (const auto &f : files) addVideoPath(f);
	}

	void pickAndAddPipVideo() {
		const auto f = QFileDialog::getOpenFileName(this, u"Add PiP / Meme Video (V2+)"_q, QString(),
			u"Videos (*.mp4 *.mkv *.webm *.mov *.avi *.gif);;All Files (*)"_q);
		if (!f.isEmpty()) addPipVideoPath(f);
	}

	void pickAndAddOverlay() {
		const auto f = QFileDialog::getOpenFileName(this, u"Add Image / Sticker Overlay"_q, QString(),
			u"Images (*.png *.webp *.jpg *.jpeg *.gif);;All Files (*)"_q);
		if (!f.isEmpty()) addOverlayImagePath(f);
	}

	void pickBgmAudio() {
		const auto files = QFileDialog::getOpenFileNames(this, u"Import Music / SFX Audio"_q, QString(),
			u"Audio (*.mp3 *.wav *.ogg *.flac *.m4a *.opus);;All Files (*)"_q);
		for (const auto &f : files) addAudioPath(f);
	}

	void addMarkerAtPlayhead() {
		pushUndo();
		_proj.markers.push_back({ _proj.playhead, u"M%1"_q.arg(_proj.markers.size() + 1) });
		_timeline->update();
	}

	void sliceClipAtSourceTime(int idx, double splitSrc) {
		if (idx < 0 || idx >= int(_proj.clips.size())) return;
		auto &orig = _proj.clips[idx];
		if (splitSrc <= orig.trimStart + 0.25 || splitSrc >= orig.trimEnd - 0.25) return;
		pushUndo();
		Clip second = orig;
		second.trimStart = splitSrc;
		second.label = orig.label + u" [B]"_q;
		second.color = ClipColorForIndex(int(_proj.clips.size()));
		orig.trimEnd = splitSrc;
		orig.label = orig.label + u" [A]"_q;
		_proj.clips.insert(_proj.clips.begin() + idx + 1, std::move(second));
		_proj.selectedClip = idx + 1;
		syncAllUi();
	}

	void splitAtPlayhead() {
		if (_proj.clips.empty()) return;
		const bool useTrans = (_proj.clips.size() > 1 && _proj.transition != TransitionKind::Cut);
		double acc = 0.0;
		for (int i = 0; i < int(_proj.clips.size()); ++i) {
			const double d = _proj.clips[i].outputDuration();
			const double ov = (i > 0 && useTrans) ? std::min(_proj.transitionDur, std::min(acc * 0.45, d * 0.45)) : 0.0;
			const double st = std::max(0.0, acc - ov);
			if (_proj.playhead >= st && _proj.playhead <= st + d) {
				const double splitSrc = _proj.clips[i].trimStart + (_proj.playhead - st) * _proj.clips[i].speed;
				sliceClipAtSourceTime(i, splitSrc);
				return;
			}
			acc = st + d;
		}
	}

	void duplicateSelectedClip() {
		if (_proj.selectedClip < 0 || _proj.selectedClip >= int(_proj.clips.size())) return;
		pushUndo();
		Clip copy = _proj.clips[_proj.selectedClip];
		copy.label += u" (copy)"_q;
		copy.color = ClipColorForIndex(int(_proj.clips.size()));
		_proj.clips.insert(_proj.clips.begin() + _proj.selectedClip + 1, std::move(copy));
		_proj.selectedClip++;
		syncAllUi();
	}

	void deleteSelectedClip() {
		if (_proj.selectedAudioClip >= 0 && _proj.selectedAudioClip < int(_proj.audioClips.size())) {
			pushUndo();
			_proj.audioClips.erase(_proj.audioClips.begin() + _proj.selectedAudioClip);
			_proj.selectedAudioClip = -1;
			syncAllUi();
			return;
		}
		if (_proj.selectedOverlay >= 0 && _proj.selectedOverlay < int(_proj.overlays.size())) {
			pushUndo();
			_proj.overlays.erase(_proj.overlays.begin() + _proj.selectedOverlay);
			_proj.selectedOverlay = -1;
			syncAllUi();
			return;
		}
		if (_proj.selectedClip < 0 || _proj.selectedClip >= int(_proj.clips.size())) return;
		pushUndo();
		_proj.clips.erase(_proj.clips.begin() + _proj.selectedClip);
		_proj.selectedClip = _proj.clips.empty() ? -1 : std::min(_proj.selectedClip, int(_proj.clips.size()) - 1);
		_proj.playhead = std::min(_proj.playhead, _proj.totalDuration());
		syncAllUi();
	}

	void reorderSelected(int dir) {
		const int i = _proj.selectedClip;
		const int j = i + dir;
		if (i < 0 || j < 0 || j >= int(_proj.clips.size())) return;
		pushUndo();
		std::swap(_proj.clips[i], _proj.clips[j]);
		_proj.selectedClip = j;
		syncAllUi();
	}

	void togglePlayback() {
		if (_playTimer->isActive()) {
			stopPlayback();
		} else {
			if (_proj.playhead >= _proj.totalDuration() - 0.04) _proj.playhead = 0.0;
			_playStartHead = _proj.playhead;
			_playClock.restart();
			_playBtn->setChecked(true);
			_playBtn->setText(u"⏸"_q);
			_playTimer->setInterval(std::max(16, int(std::round(1000.0 / std::max(15, _proj.compFps)))));
			_playTimer->start();

			// Live synced audio preview via Telegram's native OpenAL Audio Track!
			++_audioPlayGen;
			const uint64 gen = _audioPlayGen;
			const Project snap = _proj;
			const double startAt = _playStartHead;
			const auto weak = QPointer<MotionWindow>(this);
			crl::async([=] {
				auto wav = BuildPreviewWavBytes(snap, startAt);
				crl::on_main([=, wav = std::move(wav)]() mutable {
					if (!weak || weak->_audioPlayGen != gen || !weak->_playTimer->isActive() || wav.empty()) {
						return;
					}
					weak->_previewAudio = Media::Audio::Current().createTrack();
					weak->_previewAudio->fillFromData(std::move(wav));
					weak->_previewAudio->playOnce();
					// Re-anchor play clock right when audio starts for crisp A/V sync!
					weak->_playStartHead = startAt;
					weak->_playClock.restart();
				});
			});
		}
	}

	void stopPlayback() {
		++_audioPlayGen;
		_previewAudio.reset();
		_playTimer->stop();
		_playBtn->setChecked(false);
		_playBtn->setText(u"▶"_q);
	}

	void stepPlayhead(double dt) {
		stopPlayback();
		_proj.playhead = std::clamp(_proj.playhead + dt, 0.0, std::max(0.0, _proj.totalDuration()));
		refreshMonitorFrame();
		updateTimecodes();
		_timeline->update();
	}

	void updateTimecodes() {
		_tcLabel->setText(FormatTimecode(_proj.playhead, _proj.compFps));
		_durLabel->setText(u"/ %1"_q.arg(FormatTimecode(_proj.totalDuration(), _proj.compFps)));
	}

	void syncMediaList() {
		_mediaList->blockSignals(true);
		_mediaList->clear();
		for (int i = 0; i < int(_proj.clips.size()); ++i) {
			const auto &c = _proj.clips[i];
			_mediaList->addItem(u"%1. %2  (%3×%4 · %5s)"_q
				.arg(i + 1).arg(c.label).arg(c.width).arg(c.height).arg(c.outputDuration(), 0, 'f', 1));
		}
		if (_proj.selectedClip >= 0 && _proj.selectedClip < _mediaList->count()) {
			_mediaList->setCurrentRow(_proj.selectedClip);
		}
		_mediaList->blockSignals(false);
	}

	void syncInspector() {
		_updatingUi = true;
		const bool hasSel = (_proj.selectedClip >= 0 && _proj.selectedClip < int(_proj.clips.size()));
		for (auto *w : { _trimInSpin, _trimOutSpin, _speedSpin, _fadeInSpin, _fadeOutSpin, _scaleSpin, _posXSpin, _posYSpin, _rotSpin, _opSpin, _endScaleSpin, _endPosXSpin, _endPosYSpin, _endRotSpin }) {
			w->setEnabled(hasSel);
		}
		_animMotionCheck->setEnabled(hasSel);
		if (hasSel) {
			const auto &c = _proj.clips[_proj.selectedClip];
			_clipInfoLbl->setText(u"%1  (%2×%3 @ %4fps)"_q.arg(c.label).arg(c.width).arg(c.height).arg(int(std::round(c.sourceFps))));
			_trimInSpin->setRange(0.0, std::max(0.0, c.sourceDuration - 0.2));
			_trimOutSpin->setRange(0.2, c.sourceDuration);
			_trimInSpin->setValue(c.trimStart);
			_trimOutSpin->setValue(c.trimEnd);
			_speedSpin->setValue(c.speed);
			_fadeInSpin->setValue(c.fadeInSec);
			_fadeOutSpin->setValue(c.fadeOutSec);
			_scaleSpin->setValue(c.scalePct);
			_posXSpin->setValue(c.posX);
			_posYSpin->setValue(c.posY);
			_rotSpin->setValue(c.rotateDeg);
			_opSpin->setValue(c.opacityPct);
			_animMotionCheck->setChecked(c.animateMotion);
			_endScaleSpin->setValue(c.endScalePct);
			_endPosXSpin->setValue(c.endPosX);
			_endPosYSpin->setValue(c.endPosY);
			_endRotSpin->setValue(c.endRotateDeg);
		} else {
			_clipInfoLbl->setText(u"No clip selected"_q);
		}
		const bool hasOv = (_proj.selectedOverlay >= 0 && _proj.selectedOverlay < int(_proj.overlays.size()));
		for (auto *w : { _ovScaleSpin, _ovPosXSpin, _ovPosYSpin, _ovOpSpin }) {
			w->setEnabled(hasOv);
		}
		if (hasOv) {
			const auto &ov = _proj.overlays[_proj.selectedOverlay];
			_ovInfoLbl->setText(u"✦ %1  (%2s – %3s)"_q
				.arg(ov.label)
				.arg(ov.startSec, 0, 'f', 1)
				.arg(ov.startSec + ov.durationSec, 0, 'f', 1));
			_ovScaleSpin->setValue(ov.scalePct);
			_ovPosXSpin->setValue(ov.posX);
			_ovPosYSpin->setValue(ov.posY);
			_ovOpSpin->setValue(ov.opacityPct);
		} else {
			_ovInfoLbl->setText(_proj.overlays.empty()
				? u"Click + Overlay to add PNG / Sticker on V2"_q
				: u"Select an overlay on the V2 track"_q);
		}
		_transCombo->setCurrentIndex(int(_proj.transition));
		_lookCombo->setCurrentIndex(int(_proj.look));
		const int pIdx = (_proj.posterizeFps == 15) ? 1 : (_proj.posterizeFps == 12) ? 2 : (_proj.posterizeFps == 8) ? 3 : (_proj.posterizeFps == 6) ? 4 : 0;
		_posterizeCombo->setCurrentIndex(pIdx);
		_brightSlider->setValue(_proj.brightness);
		_contrastSlider->setValue(_proj.contrast);
		_satSlider->setValue(_proj.saturation);
		_tempSlider->setValue(_proj.temperature);
		_rgbCheck->setChecked(_proj.chromaticSplit);
		_grainCheck->setChecked(_proj.filmGrain);
		_vigCheck->setChecked(_proj.vignette);
		_voiceCombo->setCurrentIndex(int(_proj.audioPreset));
		_muteClipCheck->setChecked(_proj.muteClipAudio);
		_bgmLabel->setText(_proj.bgmPath.isEmpty() ? u"No music/SFX loaded"_q : QFileInfo(_proj.bgmPath).fileName());
		_compWSpin->setValue(_proj.compWidth);
		_compHSpin->setValue(_proj.compHeight);
		const int fIdx = (_proj.compFps == 24) ? 0 : (_proj.compFps == 25) ? 1 : (_proj.compFps == 48) ? 3 : (_proj.compFps >= 60 ? 4 : 2);
		_fpsCombo->setCurrentIndex(fIdx);
		_bgFillCombo->setCurrentIndex(_proj.bgFillMode);
		_exportCombo->setCurrentIndex(int(_proj.exportPreset));
		_updatingUi = false;
	}

	void refreshMonitorFrame() {
		const QSize eff = EffectiveOutputSize(_proj);
		_monFormatLbl->setText(u"%1×%2 · %3 fps"_q.arg(eff.width()).arg(eff.height()).arg(_proj.compFps));

		QStringList badges;
		if (_proj.look != LookPreset::None) badges << LookName(_proj.look);
		if (_proj.posterizeFps > 0) badges << u"%1 FPS"_q.arg(_proj.posterizeFps);
		if (_proj.audioPreset != AudioPreset::Clean) badges << AudioPresetName(_proj.audioPreset);
		if (_proj.chromaticSplit) badges << u"RGB Split"_q;

		if (_proj.clips.empty()) {
			_monitor->setFrame(QImage(), _proj.exportPreset, badges.join(u" · "_q));
			return;
		}
		// Render crisp preview up to 960px max side so playback stays smooth & sharp!
		const double scale = (std::max(eff.width(), eff.height()) > 960) ? (960.0 / std::max(eff.width(), eff.height())) : 1.0;
		const int pw = std::max(64, int(std::lround(eff.width() * scale)) & ~1);
		const int ph = std::max(64, int(std::lround(eff.height() * scale)) & ~1);
		const QImage frame = RenderCompositeFrame(_proj, _proj.playhead, pw, ph, _previewDecoders);
		_monitor->setFrame(frame, _proj.exportPreset, badges.join(u" · "_q));
	}

	void syncAllUi() {
		syncMediaList();
		syncInspector();
		updateTimecodes();
		refreshMonitorFrame();
		_timeline->refreshHeight();
	}

	void runExport(bool saveToFile) {
		stopPlayback();
		if (_proj.clips.empty()) {
			QMessageBox::warning(this, u"xogram Motion"_q, u"Import at least one video clip first."_q);
			return;
		}
		QString customPath;
		if (saveToFile) {
			const auto ext = (_proj.exportPreset == ExportPreset::VideoSticker) ? u"webm"_q : u"mp4"_q;
			customPath = QFileDialog::getSaveFileName(this, u"Export Video"_q, u"xogram-motion.%1"_q.arg(ext), u"Video (*.%1)"_q.arg(ext));
			if (customPath.isEmpty()) return;
		}

		switchWorkspace(4);
		_cancelExport.store(false);
		_renderProgress->setValue(0);
		_renderProgress->show();
		_cancelExportBtn->show();
		_renderStatus->setText(u"Rendering in-process (libavcodec)…"_q);

		const auto snapshot = _proj;
		const auto weak = QPointer<MotionWindow>(this);
		crl::async([=] {
			QString err;
			const auto out = RenderProjectNative(
				snapshot,
				customPath,
				&weak->_cancelExport,
				[=](int pct) {
					crl::on_main([=] {
						if (weak) {
							weak->_renderProgress->setValue(pct);
							weak->_renderStatus->setText(u"Rendering… %1%"_q.arg(pct));
						}
					});
				},
				&err);
			crl::on_main([=] {
				if (!weak) return;
				weak->_cancelExportBtn->hide();
				if (out.isEmpty()) {
					weak->_renderStatus->setText(u"Export stopped: "_q + err);
					if (err != u"Export cancelled."_q) QMessageBox::critical(weak, u"Export failed"_q, err);
					return;
				}
				const auto kb = QFileInfo(out).size() / 1024;
				weak->_renderStatus->setText(u"Rendered %1 (%2 KB)"_q.arg(QFileInfo(out).fileName()).arg(kb));
				if (!saveToFile) {
					const bool asRound = (snapshot.exportPreset == ExportPreset::TelegramRound);
					const bool asSticker = (snapshot.exportPreset == ExportPreset::VideoSticker);
					if (weak->_onExport) {
						const auto cb = weak->_onExport;
						weak->close();
						cb(out, asRound, asSticker);
					} else {
						SendExportedFileToFriend(weak, out, asRound, asSticker, snapshot.totalDuration());
					}
				} else {
					QMessageBox::information(weak, u"Export complete"_q, u"Saved to:\n%1 (%2 KB)"_q.arg(out).arg(kb));
				}
			});
		});
	}

	std::shared_ptr<Ui::Show> _show;
	Fn<void(QString, bool, bool)> _onExport;
	Project _proj;
	std::vector<Project> _undoStack;
	std::vector<Project> _redoStack;
	std::map<QString, std::unique_ptr<NativeVideoDecoder>> _previewDecoders;
	bool _updatingUi = false;
	std::atomic<bool> _cancelExport{ false };

	std::vector<QPushButton*> _wsBtns;
	QTabWidget *_leftTabs = nullptr;
	QTabWidget *_rightTabs = nullptr;
	QListWidget *_mediaList = nullptr;

	ProgramMonitor *_monitor = nullptr;
	QLabel *_monFormatLbl = nullptr;
	QLabel *_tcLabel = nullptr;
	QLabel *_durLabel = nullptr;
	QPushButton *_playBtn = nullptr;
	QPushButton *_loopBtn = nullptr;
	QTimer *_playTimer = nullptr;
	QElapsedTimer _playClock;
	double _playStartHead = 0.0;
	std::unique_ptr<Media::Audio::Track> _previewAudio;
	uint64 _audioPlayGen = 0;

	QPushButton *_selectBtn = nullptr;
	QPushButton *_razorBtn = nullptr;
	QPushButton *_rateBtn = nullptr;
	QSlider *_zoomSlider = nullptr;
	MotionTimeline *_timeline = nullptr;

	QLabel *_clipInfoLbl = nullptr;
	QDoubleSpinBox *_trimInSpin = nullptr;
	QDoubleSpinBox *_trimOutSpin = nullptr;
	QDoubleSpinBox *_speedSpin = nullptr;
	QDoubleSpinBox *_fadeInSpin = nullptr;
	QDoubleSpinBox *_fadeOutSpin = nullptr;
	QDoubleSpinBox *_scaleSpin = nullptr;
	QDoubleSpinBox *_posXSpin = nullptr;
	QDoubleSpinBox *_posYSpin = nullptr;
	QDoubleSpinBox *_rotSpin = nullptr;
	QDoubleSpinBox *_opSpin = nullptr;
	QCheckBox *_animMotionCheck = nullptr;
	QDoubleSpinBox *_endScaleSpin = nullptr;
	QDoubleSpinBox *_endPosXSpin = nullptr;
	QDoubleSpinBox *_endPosYSpin = nullptr;
	QDoubleSpinBox *_endRotSpin = nullptr;
	QLabel *_ovInfoLbl = nullptr;
	QDoubleSpinBox *_ovScaleSpin = nullptr;
	QDoubleSpinBox *_ovPosXSpin = nullptr;
	QDoubleSpinBox *_ovPosYSpin = nullptr;
	QDoubleSpinBox *_ovOpSpin = nullptr;
	QComboBox *_transCombo = nullptr;
	QLineEdit *_titleEdit = nullptr;
	QComboBox *_titlePosCombo = nullptr;
	QComboBox *_titleStyleCombo = nullptr;

	QComboBox *_lookCombo = nullptr;
	QComboBox *_posterizeCombo = nullptr;
	QSlider *_brightSlider = nullptr;
	QSlider *_contrastSlider = nullptr;
	QSlider *_satSlider = nullptr;
	QSlider *_tempSlider = nullptr;
	QCheckBox *_rgbCheck = nullptr;
	QCheckBox *_grainCheck = nullptr;
	QCheckBox *_vigCheck = nullptr;

	QComboBox *_voiceCombo = nullptr;
	QSlider *_origVolSlider = nullptr;
	QLabel *_origVolLbl = nullptr;
	QCheckBox *_muteClipCheck = nullptr;
	QLabel *_bgmLabel = nullptr;
	QSlider *_bgmVolSlider = nullptr;
	QLabel *_bgmVolLbl = nullptr;

	QSpinBox *_compWSpin = nullptr;
	QSpinBox *_compHSpin = nullptr;
	QComboBox *_fpsCombo = nullptr;
	QComboBox *_bgFillCombo = nullptr;
	QSlider *_crfSlider = nullptr;
	QLabel *_crfLbl = nullptr;

	QComboBox *_exportCombo = nullptr;
	QProgressBar *_renderProgress = nullptr;
	QLabel *_renderStatus = nullptr;
	QPushButton *_cancelExportBtn = nullptr;
};

} // namespace

void OpenEditor(
		std::shared_ptr<Ui::Show> show,
		QString initialPath,
		Fn<void(QString exportedPath, bool asRound, bool asSticker)> onExport) {
	new MotionWindow(std::move(show), initialPath, std::move(onExport));
}

} // namespace Xogram::VideoEditor
