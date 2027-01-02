// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/media/video_editor.h"

#include "api/api_common.h"
#include "api/api_media.h"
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
#include "ui/delayed_activation.h"
#include "ui/layers/show.h"
#include "window/window_controller.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"
#include "xogram/ai/local_whisper.h"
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
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QMimeData>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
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
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QColorDialog>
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
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

namespace Xogram::VideoEditor {
namespace {

// ============================================================================
// Data Model (Sequence Settings, Clips, Per-Clip FX, Keyframes, Captions, Undo)
// ============================================================================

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

struct Keyframe {
	double timeSec = 0.0;   // local time inside clip or overlay
	double posX = 0.0;      // -100..+100 (% of canvas)
	double posY = 0.0;      // -100..+100 (% of canvas)
	double scale = 100.0;   // %
	double rotation = 0.0;  // -180..+180 deg
	double opacity = 100.0; // 0..100%
	double volume = 100.0;  // 0..200% (used on clips)
	int interp = 1;         // 0=Linear, 1=EasyEase, 2=Hold
};

struct ClipFx {
	LookPreset lookPreset = LookPreset::None;
	int fxIntensity = 85;   // 0..100%
	int brightness = 0;     // -50..50
	int contrast = 0;       // -50..50
	int saturation = 0;     // -100..100
	int temperature = 0;    // -50..50
	int posterizeFps = 0;   // 0=sequence fps, 15, 12, 8, 6
	TransitionKind transitionIn = TransitionKind::Cut;
	AudioPreset audioPreset = AudioPreset::Clean;

	// Stackable EffectCraft FX (0..100% intensity)
	int shakeAmp = 0;       // Camera Shake amplitude (0..100)
	int shakeFreq = 50;     // Camera Shake frequency (10..100)
	int strobeFlicker = 0;  // Strobe Flicker (0..100)
	int deepGlow = 0;       // Deep Glow / Bloom (0..100)
	int halftoneDots = 0;   // Halftone Dots (0..100)
	int pixelMosaic = 0;    // Pixel Art / Mosaic (0..100)
	int chromaticRgb = 0;   // Chromatic Aberration / RGB Split (0..100)
	int filmGrain = 0;      // Film Grain (0..100)
	int vignette = 0;       // Vignette (0..100)

	[[nodiscard]] bool hasAnyVisualFx() const {
		return lookPreset != LookPreset::None
			|| brightness != 0 || contrast != 0 || saturation != 0 || temperature != 0
			|| posterizeFps > 0
			|| shakeAmp > 0 || strobeFlicker > 0 || deepGlow > 0 || halftoneDots > 0
			|| pixelMosaic > 0 || chromaticRgb > 0 || filmGrain > 0 || vignette > 0;
	}
};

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

	// Pro NLE Playback Flags
	bool reversed = false;
	bool isFreezeFrame = false;
	double freezeSourceSec = 0.0;

	// Per-clip Transform, Volume & Fades
	double posX = 0.0;      // -100..+100 (% of canvas)
	double posY = 0.0;      // -100..+100 (% of canvas)
	double scalePct = 100.0;// 10..300%
	double rotateDeg = 0.0; // -180..+180
	double opacityPct = 100.0;
	double volumePct = 100.0;
	double fadeInSec = 0.0; // 0.0..3.0s (video + audio)
	double fadeOutSec = 0.0;// 0.0..3.0s (video + audio)

	// Legacy Motion Keyframes (kept for compatibility when keyframes vector is empty)
	bool animateMotion = false;
	double endScalePct = 118.0;
	double endPosX = 0.0;
	double endPosY = 0.0;
	double endRotateDeg = 0.0;

	// True Multi-Keyframe Animation + Per-Clip FX & Grading
	std::vector<Keyframe> keyframes;
	ClipFx fx;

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

	// Compositing: Blend Mode & Chroma Key (Green/Blue Screen)
	int blendMode = 0;       // 0=Normal, 1=Screen, 2=Add, 3=Multiply, 4=Overlay
	bool chromaKey = false;
	QColor chromaColor = QColor(0x00, 0xd8, 0x28);
	int chromaTolerance = 35;// 5..100
	int chromaSpill = 45;    // 0..100

	// Multi-Keyframe Animation on V2+ Overlays
	std::vector<Keyframe> keyframes;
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
	bool reversed = false;
	QColor color = QColor(0x25, 0x6f, 0x5c);
	std::vector<float> peaks;

	[[nodiscard]] double outputDuration() const {
		return std::max(0.15, (trimEnd - trimStart) / std::max(0.25, speed));
	}
};

struct CaptionItem {
	double startSec = 0.0;
	double endSec = 2.5;
	QString text;
	int style = 0;           // 0=BoldOutline, 1=CinemaBox, 2=NeonGlow, 3=KineticPop
	double yPos = 0.84;      // 0.08..0.95 normalized vertical anchor
	QColor color = Qt::white;
	int fontSize = 42;       // reference px size at 720p height
};

struct Marker {
	double time = 0.0;
	QString label;
	QColor color = QColor(0xf5, 0xa6, 0x23);
};

struct Project;

struct ClipSpan {
	int idx = 0;
	double start = 0.0;
	double end = 0.0;
	double overlapIn = 0.0;
	TransitionKind transIn = TransitionKind::Cut;
};

[[nodiscard]] std::vector<ClipSpan> ComputeClipSpans(const Project &proj);

struct Project {
	// Sequence / Composition settings
	int compWidth = 1280;
	int compHeight = 720;
	int compFps = 30;      // 24, 25, 30, 48, 60
	int exportCrf = 21;    // 16..32
	int bgFillMode = 0;    // 0=Black, 1=Blurred BG, 2=Dark Slate

	// Dynamic multi-track architecture (V1 + V2..Vn overlays/PiP + T1 captions + A1..An audio)
	std::vector<VideoTrackInfo> extraVideoTracks = { { u"PiP / Memes"_q, true } };
	std::vector<AudioTrackInfo> audioTracks = {
		{ u"Audio 1"_q, 100, false, false },
		{ u"Music / SFX"_q, 85, false, false },
	};
	std::vector<Clip> clips;
	std::vector<OverlayItem> overlays;
	std::vector<AudioClip> audioClips;
	std::vector<CaptionItem> captions;
	std::vector<Marker> markers;
	int selectedClip = -1;
	int selectedOverlay = -1;
	int selectedAudioClip = -1;
	int selectedCaption = -1;
	double playhead = 0.0;

	// Default / Fallback Transitions & Global Transform
	TransitionKind transition = TransitionKind::Cut;
	double transitionDur = 0.4;
	int transformMode = 0; // 0=none, 1=flipH, 2=rot90, 3=rot180, 4=rot270

	// Default FX template (used when no clip is selected)
	ClipFx defaultFx;

	// Audio & BGM
	AudioPreset audioPreset = AudioPreset::Clean;
	int origVolumePct = 100;
	bool muteClipAudio = false;
	QString bgmPath;
	int bgmVolumePct = 45;
	bool muteBgm = false;
	std::vector<float> bgmPeaks;

	// Legacy global title (still rendered if non-empty)
	QString titleText;
	int titlePosition = 3; // 0=off, 1=top, 2=center, 3=bottom
	int titleStyle = 0;    // 0=white bold, 1=yellow meme, 2=cyan cyber

	// Export preset
	ExportPreset exportPreset = ExportPreset::Mp4Standard;

	[[nodiscard]] double mainTrackDuration() const {
		const auto spans = ComputeClipSpans(*this);
		return spans.empty() ? 0.0 : spans.back().end;
	}

	[[nodiscard]] double totalDuration() const {
		double t = mainTrackDuration();
		for (const auto &ov : overlays) {
			t = std::max(t, ov.startSec + ov.durationSec);
		}
		for (const auto &ac : audioClips) {
			t = std::max(t, ac.startSec + ac.outputDuration());
		}
		for (const auto &cap : captions) {
			t = std::max(t, cap.endSec);
		}
		return t;
	}
};

[[nodiscard]] std::vector<ClipSpan> ComputeClipSpans(const Project &proj) {
	std::vector<ClipSpan> spans;
	spans.reserve(proj.clips.size());
	double acc = 0.0;
	for (int i = 0; i < int(proj.clips.size()); ++i) {
		const double d = proj.clips[i].outputDuration();
		const TransitionKind tk = (i > 0) ? proj.clips[i].fx.transitionIn : TransitionKind::Cut;
		const double overlap = (i > 0 && tk != TransitionKind::Cut)
			? std::min(proj.transitionDur, std::min(acc * 0.45, d * 0.45))
			: 0.0;
		const double st = std::max(0.0, acc - overlap);
		spans.push_back({ i, st, st + d, overlap, tk });
		acc = st + d;
	}
	return spans;
}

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

		// Check small bounded LRU cache first (makes Freeze Frame & Reverse playback instant!)
		if (maxW == _cachedMaxW) {
			for (const auto &entry : _frameCache) {
				if (std::abs(entry.pts - sec) < 0.014 && !entry.img.isNull()) {
					return entry.img;
				}
			}
		} else {
			_frameCache.clear();
		}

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
		double bestPts = sec;
		int decodedFrames = 0;

		while (decodedFrames < 320 && av_read_frame(_fmt, _pkt) >= 0) {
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
						bestPts = ptsSec;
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
			if (!_cachedImage.isNull() && _cachedImage.sizeInBytes() <= 4 * 1024 * 1024) {
				_frameCache.push_back({ bestPts, _cachedImage });
				while (_frameCache.size() > 16) {
					_frameCache.erase(_frameCache.begin());
				}
			}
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
	struct CachedFrame {
		double pts = 0.0;
		QImage img;
	};
	QImage _cachedImage;
	int _cachedMaxW = 0;
	std::vector<CachedFrame> _frameCache;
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

struct EvalTransform {
	double posX = 0.0;
	double posY = 0.0;
	double scale = 100.0;
	double rotation = 0.0;
	double opacity = 100.0;
	double volume = 100.0;
};

[[nodiscard]] EvalTransform EvaluateKeyframes(
		const std::vector<Keyframe> &kfs,
		double localTime,
		const EvalTransform &fallback) {
	if (kfs.empty()) {
		return fallback;
	}
	if (kfs.size() == 1 || localTime <= kfs.front().timeSec) {
		const auto &k = kfs.front();
		return { k.posX, k.posY, k.scale, k.rotation, k.opacity, k.volume };
	}
	if (localTime >= kfs.back().timeSec) {
		const auto &k = kfs.back();
		return { k.posX, k.posY, k.scale, k.rotation, k.opacity, k.volume };
	}
	for (size_t i = 0; i + 1 < kfs.size(); ++i) {
		const auto &a = kfs[i];
		const auto &b = kfs[i + 1];
		if (localTime >= a.timeSec && localTime <= b.timeSec) {
			const double span = std::max(1e-6, b.timeSec - a.timeSec);
			const double u = std::clamp((localTime - a.timeSec) / span, 0.0, 1.0);
			double e = u;
			if (a.interp == 1) {
				// Easy Ease (smoothstep cubic ease-in-out)
				e = u * u * (3.0 - 2.0 * u);
			} else if (a.interp == 2) {
				// Hold until next keyframe
				e = 0.0;
			}
			return {
				a.posX + (b.posX - a.posX) * e,
				a.posY + (b.posY - a.posY) * e,
				a.scale + (b.scale - a.scale) * e,
				a.rotation + (b.rotation - a.rotation) * e,
				a.opacity + (b.opacity - a.opacity) * e,
				a.volume + (b.volume - a.volume) * e,
			};
		}
	}
	const auto &k = kfs.back();
	return { k.posX, k.posY, k.scale, k.rotation, k.opacity, k.volume };
}

[[nodiscard]] EvalTransform EvaluateClipTransform(const Clip &clip, double localTime) {
	EvalTransform base{
		clip.posX,
		clip.posY,
		clip.scalePct,
		clip.rotateDeg,
		clip.opacityPct,
		clip.volumePct,
	};
	if (!clip.keyframes.empty()) {
		return EvaluateKeyframes(clip.keyframes, localTime, base);
	}
	const double dur = clip.outputDuration();
	if (clip.animateMotion && dur > 0.05) {
		const double lin = std::clamp(localTime / dur, 0.0, 1.0);
		const double u = lin * lin * (3.0 - 2.0 * lin);
		base.posX = clip.posX + (clip.endPosX - clip.posX) * u;
		base.posY = clip.posY + (clip.endPosY - clip.posY) * u;
		base.scale = clip.scalePct + (clip.endScalePct - clip.scalePct) * u;
		base.rotation = clip.rotateDeg + (clip.endRotateDeg - clip.rotateDeg) * u;
	}
	return base;
}

[[nodiscard]] EvalTransform EvaluateOverlayTransform(const OverlayItem &ov, double localTime) {
	const EvalTransform base{
		ov.posX,
		ov.posY,
		ov.scalePct,
		ov.rotateDeg,
		ov.opacityPct,
		100.0,
	};
	if (!ov.keyframes.empty()) {
		return EvaluateKeyframes(ov.keyframes, localTime, base);
	}
	return base;
}

[[nodiscard]] QString BlendModeName(int mode) {
	switch (mode) {
	case 1: return u"Screen"_q;
	case 2: return u"Add (Linear Dodge)"_q;
	case 3: return u"Multiply"_q;
	case 4: return u"Overlay"_q;
	default: return u"Normal"_q;
	}
}

[[nodiscard]] QPainter::CompositionMode BlendModeForIndex(int mode) {
	switch (mode) {
	case 1: return QPainter::CompositionMode_Screen;
	case 2: return QPainter::CompositionMode_Plus;
	case 3: return QPainter::CompositionMode_Multiply;
	case 4: return QPainter::CompositionMode_Overlay;
	default: return QPainter::CompositionMode_SourceOver;
	}
}

[[nodiscard]] QString CaptionStyleName(int style) {
	switch (style) {
	case 1: return u"Cinema Box"_q;
	case 2: return u"Neon Glow"_q;
	case 3: return u"Kinetic Pop"_q;
	default: return u"Bold Outline"_q;
	}
}

[[maybe_unused]] [[nodiscard]] QString KeyframeInterpName(int interp) {
	switch (interp) {
	case 0: return u"Linear"_q;
	case 2: return u"Hold"_q;
	default: return u"Easy Ease"_q;
	}
}

// Fast YCbCr Chroma Key (Green / Blue / Custom Screen) with smooth edge feather & spill suppression.
void ApplyChromaKey(QImage &img, const QColor &keyColor, int tolerance, int spill) {
	if (img.isNull()) return;
	if (img.format() != QImage::Format_RGBA8888) {
		img = img.convertToFormat(QImage::Format_RGBA8888);
	}
	const float kr = float(keyColor.red());
	const float kg = float(keyColor.green());
	const float kb = float(keyColor.blue());
	const float keyCb = -0.168736f * kr - 0.331264f * kg + 0.500000f * kb;
	const float keyCr =  0.500000f * kr - 0.418688f * kg - 0.081312f * kb;
	const float tLow = std::clamp(tolerance / 100.0f, 0.02f, 1.0f) * 0.44f;
	const float tHigh = tLow + 0.14f;
	const float invSpan = 1.0f / std::max(0.001f, tHigh - tLow);
	const float spillAmt = std::clamp(spill / 100.0f, 0.0f, 1.0f);
	const bool isGreenKey = (kg > kr + 15.f && kg > kb + 15.f);
	const bool isBlueKey = (kb > kr + 15.f && kb > kg + 15.f);

	const int w = img.width();
	const int h = img.height();
	for (int y = 0; y < h; ++y) {
		uint8_t *row = img.scanLine(y);
		for (int x = 0; x < w; ++x) {
			uint8_t *px = row + x * 4;
			if (px[3] == 0) continue;
			float r = float(px[0]);
			float g = float(px[1]);
			float b = float(px[2]);
			const float cb = -0.168736f * r - 0.331264f * g + 0.500000f * b;
			const float cr =  0.500000f * r - 0.418688f * g - 0.081312f * b;
			const float d = std::hypot(cb - keyCb, cr - keyCr) / 180.0f;

			float matte = 1.0f;
			if (d <= tLow) {
				matte = 0.0f;
			} else if (d < tHigh) {
				const float u = (d - tLow) * invSpan;
				matte = u * u * (3.0f - 2.0f * u);
			}

			if (matte <= 0.004f) {
				px[0] = px[1] = px[2] = px[3] = 0;
				continue;
			}

			if (spillAmt > 0.01f) {
				if (isGreenKey) {
					const float maxG = (r + b) * 0.5f;
					if (g > maxG) {
						const float excess = (g - maxG) * spillAmt;
						g -= excess;
						r = std::min(255.f, r + excess * 0.12f);
						b = std::min(255.f, b + excess * 0.12f);
					}
				} else if (isBlueKey) {
					const float maxB = (r + g) * 0.5f;
					if (b > maxB) {
						const float excess = (b - maxB) * spillAmt;
						b -= excess;
						r = std::min(255.f, r + excess * 0.12f);
						g = std::min(255.f, g + excess * 0.12f);
					}
				} else if (d < tHigh * 1.65f) {
					const float luma = 0.299f * r + 0.587f * g + 0.114f * b;
					const float desat = spillAmt * (1.0f - std::clamp(d / (tHigh * 1.65f), 0.0f, 1.0f));
					r = r + (luma - r) * desat;
					g = g + (luma - g) * desat;
					b = b + (luma - b) * desat;
				}
			}

			px[0] = uint8_t(std::clamp(int(r), 0, 255));
			px[1] = uint8_t(std::clamp(int(g), 0, 255));
			px[2] = uint8_t(std::clamp(int(b), 0, 255));
			px[3] = uint8_t(std::clamp(int(std::lround(float(px[3]) * matte)), 0, 255));
		}
	}
}

void ApplyClipFxToImage(QImage &img, const ClipFx &fx, int frameSeed, double clipTimeSec) {
	if (img.isNull()) return;
	if (img.format() != QImage::Format_RGBA8888) {
		img = img.convertToFormat(QImage::Format_RGBA8888);
	}
	const int w = img.width();
	const int h = img.height();
	const float fxMix = std::clamp(fx.fxIntensity / 100.0f, 0.0f, 1.0f);

	// 1. Spatial / Motion FX (Look presets + Stackable EffectCraft Camera Shake & Mosaic)
	const float stackShake = std::clamp(fx.shakeAmp / 100.0f, 0.0f, 1.0f);
	const float lookShake = (fx.lookPreset == LookPreset::CameraShake) ? fxMix : 0.0f;
	const float effShake = std::min(1.5f, stackShake + lookShake);
	if (effShake > 0.01f) {
		const double freqHz = 1.2 + (std::clamp(fx.shakeFreq, 10, 100) / 100.0) * 14.0;
		const double phase = clipTimeSec * freqHz;
		const double amp = std::max(3.0, std::min(w, h) * 0.036) * effShake;
		const double dx = (std::sin(phase * 6.28318) * 0.65 + std::sin(phase * 11.7 + 1.3) * 0.35) * amp;
		const double dy = (std::cos(phase * 5.3 + 0.7) * 0.65 + std::cos(phase * 13.1 + 2.1) * 0.35) * amp * 0.85;
		const double ang = std::sin(phase * 4.1 + 0.4) * 3.0 * effShake;
		QImage dst(w, h, QImage::Format_RGBA8888);
		dst.fill(Qt::black);
		QPainter sp(&dst);
		sp.setRenderHint(QPainter::SmoothPixmapTransform, true);
		sp.translate(w * 0.5 + dx, h * 0.5 + dy);
		sp.rotate(ang);
		const double sc = 1.0 + 0.10 * effShake;
		sp.scale(sc, sc);
		sp.drawImage(QRectF(-w * 0.5, -h * 0.5, w, h), img);
		img = std::move(dst);
	}

	if (fx.lookPreset == LookPreset::ZoomPulse && fxMix > 0.01f) {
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
	} else if (fx.lookPreset == LookPreset::MirrorX) {
		for (int y = 0; y < h; ++y) {
			uint8_t *row = img.scanLine(y);
			for (int x = w / 2; x < w; ++x) {
				const int sx = (w - 1 - x) * 4;
				std::memcpy(row + x * 4, row + sx, 4);
			}
		}
	} else if (fx.lookPreset == LookPreset::MirrorQuad) {
		const QImage half = img.scaled(std::max(2, w / 2), std::max(2, h / 2), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
		const QImage flipH = half.mirrored(true, false);
		const QImage flipV = half.mirrored(false, true);
		const QImage flipHV = half.mirrored(true, true);
		QPainter mp(&img);
		mp.drawImage(0, 0, half);
		mp.drawImage(w / 2, 0, flipH);
		mp.drawImage(0, h / 2, flipV);
		mp.drawImage(w / 2, h / 2, flipHV);
	}

	// Pixel Art / Mosaic (Look preset OR stackable slider)
	int mosaicDiv = 1;
	if (fx.lookPreset == LookPreset::Pixel8Bit) {
		mosaicDiv = std::max(mosaicDiv, int(std::round(4.0 + 12.0 * fxMix)));
	} else if (fx.lookPreset == LookPreset::PsxRetro) {
		mosaicDiv = std::max(mosaicDiv, int(std::round(2.0 + 3.0 * fxMix)));
	}
	if (fx.pixelMosaic > 0) {
		mosaicDiv = std::max(mosaicDiv, int(std::round(2.0 + (fx.pixelMosaic / 100.0) * 24.0)));
	}
	if (mosaicDiv > 1) {
		const QImage tiny = img.scaled(std::max(16, w / mosaicDiv), std::max(12, h / mosaicDiv), Qt::IgnoreAspectRatio, Qt::FastTransformation);
		img = tiny.scaled(w, h, Qt::IgnoreAspectRatio, Qt::FastTransformation).convertToFormat(QImage::Format_RGBA8888);
	}

	// 2. Color Grading + Look Presets + Strobe Flicker + Film Grain + Vignette
	const float grainMix = std::max(
		std::clamp(fx.filmGrain / 100.0f, 0.0f, 1.0f),
		(fx.lookPreset == LookPreset::VhsSignal || fx.lookPreset == LookPreset::BwFilm) ? (0.45f * fxMix) : 0.0f);
	const float vigMix = std::clamp(fx.vignette / 100.0f, 0.0f, 1.0f);
	const float strobeMix = std::clamp(fx.strobeFlicker / 100.0f, 0.0f, 1.0f);
	const bool needColor = (fx.brightness != 0 || fx.contrast != 0 || fx.saturation != 0
		|| fx.temperature != 0 || fx.lookPreset != LookPreset::None
		|| vigMix > 0.005f || grainMix > 0.005f || strobeMix > 0.005f);

	if (needColor) {
		const float br = fx.brightness * 2.2f;
		const float ct = 1.0f + fx.contrast / 85.0f;
		const float sat = std::max(0.0f, 1.0f + fx.saturation / 100.0f);
		const float tempR = fx.temperature * 0.65f;
		const float tempB = -fx.temperature * 0.65f;
		const float cx = w * 0.5f;
		const float cy = h * 0.5f;
		const float invMaxR2 = 1.0f / std::max(1.0f, cx * cx + cy * cy);
		const float flashAmt = (fx.lookPreset == LookPreset::FlashBeat)
			? (std::pow(std::max(0.0f, float(std::sin(frameSeed * 0.52))), 4.0f) * 140.0f * fxMix)
			: 0.0f;
		float strobeAdd = 0.0f;
		float strobeMul = 1.0f;
		if (strobeMix > 0.005f) {
			const int phase = std::abs(frameSeed) % 4;
			if (phase == 0) {
				strobeAdd = 105.0f * strobeMix;
				strobeMul = 1.0f + 0.25f * strobeMix;
			} else if (phase == 2) {
				strobeMul = 1.0f - 0.55f * strobeMix;
			}
		}
		const float grainScale = 0.34f * grainMix;
		uint32_t rng = uint32_t(frameSeed * 2654435761u + 1337u);

		for (int y = 0; y < h; ++y) {
			uint8_t *row = img.scanLine(y);
			const float dy = y - cy;
			const bool scanline = (fx.lookPreset == LookPreset::VhsSignal || fx.lookPreset == LookPreset::GlitchRgb) && (y % 3 == 0);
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

				// 20 Visual Looks & Effects
				switch (fx.lookPreset) {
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

				if (fx.lookPreset != LookPreset::None && fxMix < 0.99f) {
					r = origR + (r - origR) * fxMix;
					g = origG + (g - origG) * fxMix;
					b = origB + (b - origB) * fxMix;
				}

				if (strobeMix > 0.005f) {
					r = r * strobeMul + strobeAdd;
					g = g * strobeMul + strobeAdd;
					b = b * strobeMul + strobeAdd;
				}
				if (grainMix > 0.005f) {
					rng = rng * 1664525u + 1013904223u;
					const float n = float(int(rng >> 24) - 128) * grainScale;
					r += n; g += n; b += n;
				}
				if (vigMix > 0.005f) {
					const float dx = x - cx;
					const float r2 = std::min(1.0f, (dx * dx + dy * dy) * invMaxR2);
					const float vig = 1.0f - (0.78f * vigMix) * r2;
					r *= vig; g *= vig; b *= vig;
				}

				px[0] = uint8_t(std::clamp(int(r), 0, 255));
				px[1] = uint8_t(std::clamp(int(g), 0, 255));
				px[2] = uint8_t(std::clamp(int(b), 0, 255));
			}
		}
	}

	// 3. Halftone Dots (EffectCraft Print / Pop-Art Dot Screen)
	if (fx.halftoneDots > 0) {
		const float htMix = std::clamp(fx.halftoneDots / 100.0f, 0.0f, 1.0f);
		const int cell = std::clamp(int(std::round(std::min(w, h) / 76.0)), 4, 14);
		const float halfCell = cell * 0.5f;
		for (int cy = 0; cy < h; cy += cell) {
			const int yEnd = std::min(h, cy + cell);
			for (int cx = 0; cx < w; cx += cell) {
				const int xEnd = std::min(w, cx + cell);
				// Sample cell center pixel for fast color + luma
				const int sy = std::min(h - 1, cy + cell / 2);
				const int sx = std::min(w - 1, cx + cell / 2);
				const uint8_t *cpx = img.constScanLine(sy) + sx * 4;
				const float cr = float(cpx[0]);
				const float cg = float(cpx[1]);
				const float cb = float(cpx[2]);
				const float luma = (0.299f * cr + 0.587f * cg + 0.114f * cb) / 255.0f;
				const float rad = std::sqrt(std::clamp(luma, 0.02f, 1.0f)) * halfCell * 1.18f;
				const float rad2 = rad * rad;
				const float softEdge = std::max(1.2f, rad * 0.35f);
				const float outer2 = (rad + softEdge) * (rad + softEdge);
				const float centerX = cx + halfCell;
				const float centerY = cy + halfCell;

				for (int y = cy; y < yEnd; ++y) {
					uint8_t *row = img.scanLine(y);
					const float dy = float(y) + 0.5f - centerY;
					const float dy2 = dy * dy;
					for (int x = cx; x < xEnd; ++x) {
						uint8_t *px = row + x * 4;
						const float dx = float(x) + 0.5f - centerX;
						const float d2 = dx * dx + dy2;
						float dotVal = 0.0f;
						if (d2 <= rad2) {
							dotVal = 1.0f;
						} else if (d2 < outer2) {
							dotVal = 1.0f - (d2 - rad2) / std::max(0.01f, outer2 - rad2);
						}
						const float tr = cr * dotVal + 14.0f * (1.0f - dotVal);
						const float tg = cg * dotVal + 14.0f * (1.0f - dotVal);
						const float tb = cb * dotVal + 20.0f * (1.0f - dotVal);
						px[0] = uint8_t(std::clamp(int(px[0] + (tr - px[0]) * htMix), 0, 255));
						px[1] = uint8_t(std::clamp(int(px[1] + (tg - px[1]) * htMix), 0, 255));
						px[2] = uint8_t(std::clamp(int(px[2] + (tb - px[2]) * htMix), 0, 255));
					}
				}
			}
		}
	}

	// 4. Deep Glow / Optical Bloom (Real blurred highlight bloom pass!)
	const float glowMix = std::max(
		std::clamp(fx.deepGlow / 100.0f, 0.0f, 1.0f),
		(fx.lookPreset == LookPreset::DeepGlow) ? (0.65f * fxMix) : 0.0f);
	if (glowMix > 0.01f) {
		const int bw = std::max(16, w / 6);
		const int bh = std::max(12, h / 6);
		QImage small = img.scaled(bw, bh, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
			.convertToFormat(QImage::Format_RGBA8888);
		const float thresh = 148.0f - 48.0f * glowMix;
		for (int y = 0; y < bh; ++y) {
			uint8_t *row = small.scanLine(y);
			for (int x = 0; x < bw; ++x) {
				uint8_t *px = row + x * 4;
				const float lum = 0.299f * px[0] + 0.587f * px[1] + 0.114f * px[2];
				if (lum <= thresh) {
					px[0] = px[1] = px[2] = 0;
				} else {
					const float boost = std::clamp((lum - thresh) / std::max(10.0f, 255.0f - thresh), 0.0f, 1.0f);
					px[0] = uint8_t(px[0] * boost);
					px[1] = uint8_t(px[1] * boost);
					px[2] = uint8_t(px[2] * boost);
				}
			}
		}
		// Fast 2-pass separable box blur (radius 3)
		constexpr int kRad = 3;
		QImage tmp(bw, bh, QImage::Format_RGBA8888);
		for (int y = 0; y < bh; ++y) {
			const uint8_t *src = small.constScanLine(y);
			uint8_t *dst = tmp.scanLine(y);
			for (int x = 0; x < bw; ++x) {
				int sr = 0, sg = 0, sb = 0, cnt = 0;
				for (int k = -kRad; k <= kRad; ++k) {
					const int sx = std::clamp(x + k, 0, bw - 1) * 4;
					sr += src[sx]; sg += src[sx + 1]; sb += src[sx + 2]; ++cnt;
				}
				dst[x * 4] = uint8_t(sr / cnt);
				dst[x * 4 + 1] = uint8_t(sg / cnt);
				dst[x * 4 + 2] = uint8_t(sb / cnt);
				dst[x * 4 + 3] = 255;
			}
		}
		for (int y = 0; y < bh; ++y) {
			uint8_t *dst = small.scanLine(y);
			for (int x = 0; x < bw; ++x) {
				int sr = 0, sg = 0, sb = 0, cnt = 0;
				for (int k = -kRad; k <= kRad; ++k) {
					const uint8_t *srow = tmp.constScanLine(std::clamp(y + k, 0, bh - 1));
					const int sx = x * 4;
					sr += srow[sx]; sg += srow[sx + 1]; sb += srow[sx + 2]; ++cnt;
				}
				dst[x * 4] = uint8_t(sr / cnt);
				dst[x * 4 + 1] = uint8_t(sg / cnt);
				dst[x * 4 + 2] = uint8_t(sb / cnt);
				dst[x * 4 + 3] = 255;
			}
		}
		const QImage bloom = small.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
			.convertToFormat(QImage::Format_RGBA8888);
		const float gain = 1.35f * glowMix;
		for (int y = 0; y < h; ++y) {
			uint8_t *dst = img.scanLine(y);
			const uint8_t *bl = bloom.constScanLine(y);
			for (int x = 0; x < w; ++x) {
				const int off = x * 4;
				for (int c = 0; c < 3; ++c) {
					const float base = dst[off + c] / 255.0f;
					const float add = std::min(1.0f, (bl[off + c] / 255.0f) * gain);
					const float screened = 1.0f - (1.0f - base) * (1.0f - add);
					dst[off + c] = uint8_t(std::clamp(int(screened * 255.0f), 0, 255));
				}
			}
		}
	}

	// 5. Chromatic Aberration / RGB Split & Glitch Wave
	const float rgbMix = std::clamp(fx.chromaticRgb / 100.0f, 0.0f, 1.0f);
	const bool isGlitch = (fx.lookPreset == LookPreset::GlitchRgb);
	const bool isVhs = (fx.lookPreset == LookPreset::VhsSignal);
	if (rgbMix > 0.01f || isVhs || isGlitch) {
		int baseShift = 0;
		if (rgbMix > 0.01f) {
			baseShift = std::max(baseShift, std::max(1, int(std::round(w * 0.026 * rgbMix))));
		}
		if (isGlitch || isVhs) {
			baseShift = std::max(baseShift, std::max(2, int(std::round((w / (isGlitch ? 65.0 : 150.0)) * fxMix))));
		}
		QImage copy = img.copy();
		for (int y = 0; y < h; ++y) {
			const uint8_t *src = copy.constScanLine(y);
			uint8_t *dst = img.scanLine(y);
			const int rowShift = isGlitch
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
	const EvalTransform tf = EvaluateClipTransform(clip, localTimeInClip);
	const double op = std::clamp((tf.opacity / 100.0) * fade * extraOpacity, 0.0, 1.0);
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
	p.translate(
		canvasRect.center().x() + (tf.posX / 100.0) * canvasRect.width(),
		canvasRect.center().y() + (tf.posY / 100.0) * canvasRect.height());

	double rot = tf.rotation;
	double sx = tf.scale / 100.0;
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

// Draws Timed Animated Captions (BoldOutline, CinemaBox, NeonGlow, KineticPop)
void DrawAnimatedCaptions(QPainter &p, const Project &proj, double timelineSec, int outW, int outH) {
	if (proj.captions.empty()) return;
	for (const auto &cap : proj.captions) {
		if (timelineSec < cap.startSec || timelineSec > cap.endSec) continue;
		const QString text = cap.text.trimmed();
		if (text.isEmpty()) continue;

		const double age = std::max(0.0, timelineSec - cap.startSec);
		const double rem = std::max(0.0, cap.endSec - timelineSec);
		const double fadeIn = std::clamp(age / 0.16, 0.0, 1.0);
		const double fadeOut = std::clamp(rem / 0.14, 0.0, 1.0);
		const double alpha = std::min(fadeIn, fadeOut);
		if (alpha <= 0.01) continue;

		const int pxSize = std::clamp(int(std::round(cap.fontSize * (double(outH) / 720.0))), 12, 160);
		QFont tf(u"Sans"_q);
		tf.setBold(true);
		tf.setPixelSize(pxSize);
		p.setFont(tf);

		const int maxTextW = int(std::round(outW * 0.86));
		const int textFlags = Qt::AlignHCenter | Qt::AlignVCenter | Qt::TextWordWrap;
		const QRect rawBounds = QFontMetrics(tf).boundingRect(QRect(0, 0, maxTextW, outH), textFlags, text);
		const QRectF textBox(-rawBounds.width() * 0.5 - 12.0, -rawBounds.height() * 0.5 - 6.0,
			rawBounds.width() + 24.0, rawBounds.height() + 12.0);

		const double anchorX = outW * 0.5;
		double anchorY = outH * std::clamp(cap.yPos, 0.08, 0.94);
		double scale = 1.0;

		if (cap.style == 3) {
			// KineticPop: elastic back-out overshoot on entry
			const double u = std::clamp(age / 0.22, 0.0, 1.0);
			const double c1 = 2.1;
			const double c3 = c1 + 1.0;
			const double pop = 1.0 + c3 * std::pow(u - 1.0, 3.0) + c1 * std::pow(u - 1.0, 2.0);
			scale = 0.62 + 0.38 * pop;
			if (rem < 0.14) {
				scale *= 0.92 + 0.08 * fadeOut;
			}
		} else {
			// Smooth kinetic rise-in
			const double ease = 1.0 - std::pow(1.0 - fadeIn, 3.0);
			anchorY += (1.0 - ease) * (outH * 0.024);
		}

		p.save();
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::TextAntialiasing, true);
		p.setOpacity(alpha);
		p.translate(anchorX, anchorY);
		p.scale(scale, scale);

		const int bw = std::max(2, pxSize / 14);
		if (cap.style == 1) {
			// CinemaBox: frosted translucent dark pill
			const QRectF pill = textBox.adjusted(-14, -6, 14, 6);
			p.setPen(QPen(QColor(255, 255, 255, 48), std::max(1.0, outH / 540.0)));
			p.setBrush(QColor(12, 14, 20, 200));
			p.drawRoundedRect(pill, std::max(6.0, pxSize * 0.25), std::max(6.0, pxSize * 0.25));
			p.setPen(cap.color);
			p.drawText(textBox, textFlags, text);
		} else if (cap.style == 2) {
			// NeonGlow: multi-layer outer glow halo + bright core
			const double pulse = 0.85 + 0.15 * std::sin(timelineSec * 8.0);
			const QColor glowBase = cap.color;
			for (int layer = 3; layer >= 1; --layer) {
				const int off = layer * std::max(2, bw);
				QColor gc = glowBase;
				gc.setAlpha(int(std::clamp((55.0 / layer) * pulse, 18.0, 140.0)));
				p.setPen(gc);
				for (int dx = -off; dx <= off; dx += off) {
					for (int dy = -off; dy <= off; dy += off) {
						if (dx != 0 || dy != 0) {
							p.drawText(textBox.translated(dx, dy), textFlags, text);
						}
					}
				}
			}
			// Crisp bright core blended toward white
			const QColor core(
				std::min(255, cap.color.red() + 95),
				std::min(255, cap.color.green() + 95),
				std::min(255, cap.color.blue() + 95));
			p.setPen(core);
			p.drawText(textBox, textFlags, text);
		} else {
			// BoldOutline (0) & KineticPop (3): heavy shadow + crisp black outline + vibrant fill
			p.setPen(QColor(0, 0, 0, 150));
			p.drawText(textBox.translated(bw * 1.4, bw * 1.6), textFlags, text);
			p.setPen(Qt::black);
			for (int dx = -bw; dx <= bw; dx += bw) {
				for (int dy = -bw; dy <= bw; dy += bw) {
					if (dx != 0 || dy != 0) {
						p.drawText(textBox.translated(dx, dy), textFlags, text);
					}
				}
			}
			p.setPen(cap.color);
			p.drawText(textBox, textFlags, text);
		}
		p.restore();
	}
}

// Shared WYSIWYG Frame Compositor (Per-Clip FX, Keyframes, Reverse, Freeze, Chroma Key, Blend Modes, Captions!)
[[nodiscard]] QImage RenderCompositeFrame(
		const Project &proj,
		double timelineSec,
		int outW,
		int outH,
		std::map<QString, std::unique_ptr<NativeVideoDecoder>> &decoders) {
	QImage canvas(outW, outH, QImage::Format_RGBA8888);
	const QColor bgCol = (proj.bgFillMode == 2) ? QColor(0x14, 0x16, 0x1c) : QColor(0, 0, 0);
	canvas.fill(bgCol);

	auto getDec = [&](const QString &path) -> NativeVideoDecoder * {
		auto &ptr = decoders[path];
		if (!ptr) {
			ptr = std::make_unique<NativeVideoDecoder>(path);
		}
		return ptr.get();
	};

	if (!proj.clips.empty()) {
		const auto spans = ComputeClipSpans(proj);

		// Find active clip(s) at timelineSec (up to 2 during transition overlap!)
		int idxA = -1, idxB = -1;
		double tA = 0.0, tB = 0.0, transAlpha = 0.0;
		TransitionKind activeTrans = TransitionKind::Cut;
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
					activeTrans = sp.transIn;
					break;
				}
			}
		}
		if (idxA < 0) {
			idxA = int(proj.clips.size()) - 1;
			tA = proj.clips[idxA].outputDuration();
		}

		const int maxDecW = std::max(outW, outH);
		const QRectF rect(0, 0, outW, outH);

		auto decodeClipFrame = [&](const Clip &c, double localT, double &quantOut) -> QImage {
			quantOut = (c.fx.posterizeFps > 0)
				? (std::floor(localT * c.fx.posterizeFps) / double(c.fx.posterizeFps))
				: localT;
			double srcT = 0.0;
			if (c.isFreezeFrame) {
				srcT = c.freezeSourceSec;
			} else if (c.reversed) {
				srcT = std::clamp(c.trimEnd - quantOut * c.speed, c.trimStart, c.trimEnd);
			} else {
				srcT = std::clamp(c.trimStart + quantOut * c.speed, c.trimStart, c.trimEnd);
			}
			return getDec(c.path)->decodeAt(srcT, maxDecW);
		};

		const auto &cA = proj.clips[idxA];
		double qA = tA;
		const QImage fA = decodeClipFrame(cA, tA, qA);

		if (idxB < 0) {
			QPainter p(&canvas);
			p.setRenderHint(QPainter::Antialiasing, true);
			p.setRenderHint(QPainter::SmoothPixmapTransform, true);
			DrawClipIntoCanvas(p, rect, fA, cA, proj, qA, 1.0);
			p.end();
			ApplyClipFxToImage(canvas, cA.fx, int(qA * std::max(1, proj.compFps)), qA);
		} else {
			const auto &cB = proj.clips[idxB];
			double qB = tB;
			const QImage fB = decodeClipFrame(cB, tB, qB);

			// Render each clip onto its own layer with its own independent Per-Clip FX!
			QImage layerA(outW, outH, QImage::Format_RGBA8888);
			layerA.fill(bgCol);
			{
				QPainter pa(&layerA);
				pa.setRenderHint(QPainter::Antialiasing, true);
				pa.setRenderHint(QPainter::SmoothPixmapTransform, true);
				DrawClipIntoCanvas(pa, rect, fA, cA, proj, qA, 1.0);
			}
			ApplyClipFxToImage(layerA, cA.fx, int(qA * std::max(1, proj.compFps)), qA);

			QImage layerB(outW, outH, QImage::Format_RGBA8888);
			layerB.fill(bgCol);
			{
				QPainter pb(&layerB);
				pb.setRenderHint(QPainter::Antialiasing, true);
				pb.setRenderHint(QPainter::SmoothPixmapTransform, true);
				DrawClipIntoCanvas(pb, rect, fB, cB, proj, qB, 1.0);
			}
			ApplyClipFxToImage(layerB, cB.fx, int(qB * std::max(1, proj.compFps)), qB);

			QPainter p(&canvas);
			p.setRenderHint(QPainter::Antialiasing, true);
			p.setRenderHint(QPainter::SmoothPixmapTransform, true);
			switch (activeTrans) {
			case TransitionKind::FadeBlack:
				if (transAlpha < 0.5) {
					p.setOpacity(1.0 - transAlpha * 2.0);
					p.drawImage(0, 0, layerA);
				} else {
					p.setOpacity((transAlpha - 0.5) * 2.0);
					p.drawImage(0, 0, layerB);
				}
				break;
			case TransitionKind::SlideLeft: {
				const double dx = transAlpha * outW;
				p.drawImage(QPointF(-dx, 0), layerA);
				p.drawImage(QPointF(outW - dx, 0), layerB);
			} break;
			case TransitionKind::WipeLeft: {
				p.drawImage(0, 0, layerA);
				p.save();
				p.setClipRect(QRectF(0, 0, outW * transAlpha, outH));
				p.drawImage(0, 0, layerB);
				p.restore();
			} break;
			case TransitionKind::CircleOpen: {
				p.drawImage(0, 0, layerA);
				p.save();
				QPainterPath cp;
				const double rad = std::hypot(outW, outH) * 0.55 * transAlpha;
				cp.addEllipse(rect.center(), rad, rad);
				p.setClipPath(cp);
				p.drawImage(0, 0, layerB);
				p.restore();
			} break;
			case TransitionKind::Crossfade:
			case TransitionKind::Cut:
			default:
				p.setOpacity(1.0 - transAlpha);
				p.drawImage(0, 0, layerA);
				p.setOpacity(transAlpha);
				p.drawImage(0, 0, layerB);
				break;
			}
		}
	}

	// Draw V2..Vn Overlays (Images, Memes, Stickers, PiP Videos) with Keyframes, Chroma Key & Blend Modes!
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
				const double ovLocalT = std::max(0.0, timelineSec - ov.startSec);
				if (ov.isVideo && !ov.path.isEmpty()) {
					const double localT = std::clamp(
						ov.trimStart + ovLocalT * std::max(0.25, ov.speed),
						0.0,
						std::max(0.05, ov.sourceDuration));
					const QImage frame = getDec(ov.path)->decodeAt(localT, std::max(outW, outH));
					if (!frame.isNull()) srcImg = frame;
				}
				if (srcImg.isNull()) continue;
				if (ov.chromaKey) {
					srcImg = srcImg.copy();
					ApplyChromaKey(srcImg, ov.chromaColor, ov.chromaTolerance, ov.chromaSpill);
				}
				const EvalTransform otf = EvaluateOverlayTransform(ov, ovLocalT);
				const double alpha = std::clamp(otf.opacity / 100.0, 0.0, 1.0);
				if (alpha <= 0.005) continue;
				op.save();
				op.setCompositionMode(BlendModeForIndex(ov.blendMode));
				op.setOpacity(alpha);
				op.translate(
					outW * 0.5 + (otf.posX / 100.0) * outW,
					outH * 0.5 + (otf.posY / 100.0) * outH);
				op.rotate(otf.rotation);
				const double targetSide = std::min(outW, outH) * (std::clamp(otf.scale, 5.0, 250.0) / 100.0);
				const QSizeF sz = QSizeF(srcImg.size()).scaled(QSizeF(targetSide, targetSide), Qt::KeepAspectRatio);
				op.drawImage(QRectF(-sz.width() * 0.5, -sz.height() * 0.5, sz.width(), sz.height()), srcImg);
				op.restore();
			}
		}
	}

	// Draw Timed Animated Captions on top
	if (!proj.captions.empty()) {
		QPainter cp(&canvas);
		DrawAnimatedCaptions(cp, proj, timelineSec, outW, outH);
	}

	// Draw Legacy Global Title Overlay if present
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

void ReverseStereoPairs(std::vector<float> &interleaved) {
	const size_t frames = interleaved.size() / 2;
	for (size_t i = 0; i < frames / 2; ++i) {
		const size_t j = frames - 1 - i;
		std::swap(interleaved[i * 2], interleaved[j * 2]);
		std::swap(interleaved[i * 2 + 1], interleaved[j * 2 + 1]);
	}
}

void PitchShiftStereoInPlace(std::vector<float> &interleavedStereo, double pitchRatio) {
	const size_t frames = interleavedStereo.size() / 2;
	if (frames < 64 || std::abs(pitchRatio - 1.0) < 0.01) return;
	const std::vector<float> src = interleavedStereo;
	constexpr double kGrain = 2048.0;
	constexpr double kTwoPi = 6.283185307179586;
	const double phaseStep = (pitchRatio - 1.0) / kGrain;
	double phase = 0.0;

	auto sampleAt = [&](double pos, float &outL, float &outR) {
		const double clamped = std::clamp(pos, 0.0, double(frames - 1));
		const size_t i0 = size_t(clamped);
		const size_t i1 = std::min(frames - 1, i0 + 1);
		const float frac = float(clamped - double(i0));
		outL = src[i0 * 2] * (1.0f - frac) + src[i1 * 2] * frac;
		outR = src[i0 * 2 + 1] * (1.0f - frac) + src[i1 * 2 + 1] * frac;
	};

	for (size_t i = 0; i < frames; ++i) {
		phase += phaseStep;
		phase -= std::floor(phase);
		const double pA = phase;
		const double pB = pA + 0.5 - std::floor(pA + 0.5);
		const float wA = float(0.5 * (1.0 - std::cos(kTwoPi * pA)));
		const float wB = float(0.5 * (1.0 - std::cos(kTwoPi * pB)));
		float lA = 0.f, rA = 0.f, lB = 0.f, rB = 0.f;
		sampleAt(double(i) + (pA - 0.5) * kGrain, lA, rA);
		sampleAt(double(i) + (pB - 0.5) * kGrain, lB, rB);
		interleavedStereo[i * 2] = lA * wA + lB * wB;
		interleavedStereo[i * 2 + 1] = rA * wA + rB * wB;
	}
}

void ApplyInProcessAudioFx(std::vector<float> &interleavedStereo, AudioPreset preset) {
	if (interleavedStereo.empty() || preset == AudioPreset::Clean) return;
	if (preset == AudioPreset::Chipmunk) {
		PitchShiftStereoInPlace(interleavedStereo, 1.42);
	} else if (preset == AudioPreset::DemonDeep) {
		PitchShiftStereoInPlace(interleavedStereo, 0.68);
	} else if (preset == AudioPreset::SlowedReverb) {
		PitchShiftStereoInPlace(interleavedStereo, 0.86);
	}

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
		case AudioPreset::Chipmunk:
			l = std::tanh(l * 1.15f);
			r = std::tanh(r * 1.15f);
			break;
		case AudioPreset::DemonDeep:
			lpL = lpL * 0.92f + l * 0.08f;
			lpR = lpR * 0.92f + r * 0.08f;
			l = std::tanh((l + lpL * 1.6f) * 1.35f);
			r = std::tanh((r + lpR * 1.6f) * 1.35f);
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

// Shared Multi-Track Audio Mixer (A1..An independent clips + OBS multi-stream + Per-Clip FX + Fades + Keyframe Volume + Reverse!)
void MixAllProjectAudioStereo44k(
		const Project &proj,
		double windowStartSec,
		double windowDurSec,
		std::vector<float> &mix) {
	constexpr uint32_t kRate = 44100;
	const double windowEndSec = windowStartSec + windowDurSec;
	const size_t totalFrames = mix.size() / 2;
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

	const auto spans = ComputeClipSpans(proj);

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
				double srcStart = 0.0, srcEnd = 0.0;
				if (ac.reversed) {
					srcStart = std::clamp(ac.trimEnd - (visEnd - st) * ac.speed, ac.trimStart, ac.trimEnd);
					srcEnd = std::clamp(ac.trimEnd - (visStart - st) * ac.speed, ac.trimStart, ac.trimEnd);
				} else {
					srcStart = ac.trimStart + (visStart - st) * ac.speed;
					srcEnd = ac.trimStart + (visEnd - st) * ac.speed;
				}
				auto slice = DecodeAudioSliceStereo44k(ac.path, srcStart, srcEnd, ac.speed, gain, ac.audioStreamIndex);
				if (ac.reversed) {
					ReverseStereoPairs(slice);
				}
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
		for (const auto &sp : spans) {
			const auto &c = proj.clips[sp.idx];
			if (!c.hasAudio || c.isFreezeFrame || sp.end <= windowStartSec || sp.start >= windowEndSec) continue;
			const double visStart = std::max(sp.start, windowStartSec);
			const double visEnd = std::min(sp.end, windowEndSec);
			double srcStart = 0.0, srcEnd = 0.0;
			if (c.reversed) {
				srcStart = std::clamp(c.trimEnd - (visEnd - sp.start) * c.speed, c.trimStart, c.trimEnd);
				srcEnd = std::clamp(c.trimEnd - (visStart - sp.start) * c.speed, c.trimStart, c.trimEnd);
			} else {
				srcStart = c.trimStart + (visStart - sp.start) * c.speed;
				srcEnd = c.trimStart + (visEnd - sp.start) * c.speed;
			}
			auto slice = DecodeAudioSliceStereo44k(c.path, srcStart, srcEnd, c.speed, vol);
			if (c.reversed) {
				ReverseStereoPairs(slice);
			}
			const size_t dstOff = size_t(std::max(0.0, (visStart - windowStartSec) * double(kRate))) * 2;
			const size_t n = std::min(slice.size(), (dstOff < mix.size()) ? (mix.size() - dstOff) : 0);
			for (size_t k = 0; k < n; ++k) {
				mix[dstOff + k] += slice[k];
			}
		}
	}

	// Apply per-clip Fade-In / Fade-Out, Keyframe-interpolated Volume, and Per-Clip Audio FX!
	if (!spans.empty()) {
		for (const auto &sp : spans) {
			if (sp.end <= windowStartSec || sp.start >= windowEndSec) continue;
			const auto &c = proj.clips[sp.idx];
			const double clipDur = std::max(0.05, sp.end - sp.start);
			const double visStart = std::max(sp.start, windowStartSec);
			const double visEnd = std::min(sp.end, windowEndSec);
			const size_t fStart = std::min(totalFrames, size_t(std::max(0.0, (visStart - windowStartSec) * double(kRate))));
			const size_t fEnd = std::min(totalFrames, size_t(std::max(0.0, (visEnd - windowStartSec) * double(kRate))));
			if (fEnd <= fStart) continue;

			const bool needEnv = c.fadeInSec > 0.005 || c.fadeOutSec > 0.005
				|| !c.keyframes.empty() || std::abs(c.volumePct - 100.0) > 0.5;
			if (needEnv) {
				for (size_t f = fStart; f < fEnd; ++f) {
					const double tGlobal = windowStartSec + double(f) / double(kRate);
					const double localT = std::clamp(tGlobal - sp.start, 0.0, clipDur);
					double env = EvaluateClipTransform(c, localT).volume / 100.0;
					if (c.fadeInSec > 0.005 && localT < c.fadeInSec) {
						env *= std::clamp(localT / c.fadeInSec, 0.0, 1.0);
					}
					if (c.fadeOutSec > 0.005 && (clipDur - localT) < c.fadeOutSec) {
						env *= std::clamp((clipDur - localT) / c.fadeOutSec, 0.0, 1.0);
					}
					const float g = float(std::clamp(env, 0.0, 2.5));
					mix[f * 2] *= g;
					mix[f * 2 + 1] *= g;
				}
			}

			if (c.fx.audioPreset != AudioPreset::Clean) {
				std::vector<float> sub((fEnd - fStart) * 2);
				std::memcpy(sub.data(), mix.data() + fStart * 2, sub.size() * sizeof(float));
				ApplyInProcessAudioFx(sub, c.fx.audioPreset);
				std::memcpy(mix.data() + fStart * 2, sub.data(), sub.size() * sizeof(float));
			}
		}
	} else if (proj.audioPreset != AudioPreset::Clean) {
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

[[nodiscard]] bool WriteStereoFloatAsWavFile(
		const QString &path,
		const std::vector<float> &interleavedStereo,
		uint32_t sampleRate = 44100) {
	const size_t totalSamples = interleavedStereo.size() / 2;
	if (totalSamples == 0) return false;
	const uint32_t dataBytes = uint32_t(totalSamples * 2 * sizeof(int16_t));
	QByteArray buf(int(44 + dataBytes), Qt::Uninitialized);
	auto *out = reinterpret_cast<uint8_t*>(buf.data());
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
	putU32(24, sampleRate);
	putU32(28, sampleRate * 4);
	putU16(32, 4);
	putU16(34, 16);
	std::memcpy(out + 36, "data", 4);
	putU32(40, dataBytes);
	auto *pcm16 = reinterpret_cast<int16_t*>(out + 44);
	for (size_t i = 0; i < totalSamples * 2; ++i) {
		pcm16[i] = int16_t(std::clamp(int(std::lround(interleavedStereo[i] * 32767.0f)), -32768, 32767));
	}
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly)) return false;
	return f.write(buf) == buf.size();
}

struct PreviewAudioBundle {
	bytes::vector wav;
	std::vector<float> meterL;
	std::vector<float> meterR;
	double startSec = 0.0;
	double stepSec = 0.02;
};

// Mixes active multi-track audio from `startPlayhead` into an in-memory 44.1kHz stereo WAV buffer
// + 50 Hz Stereo L/R VU level envelopes for live OpenAL playback & Studio VU Metering.
[[nodiscard]] PreviewAudioBundle BuildPreviewAudioBundle(const Project &proj, double startPlayhead) {
	PreviewAudioBundle res;
	res.startSec = startPlayhead;
	const double totalDur = proj.totalDuration();
	const double remDur = std::min(45.0, std::max(0.0, totalDur - startPlayhead));
	if (remDur < 0.05) {
		return res;
	}
	const bool hasAudio = !proj.audioClips.empty()
		|| (!proj.muteClipAudio && proj.origVolumePct > 0)
		|| (!proj.muteBgm && !proj.bgmPath.isEmpty() && proj.bgmVolumePct > 0);
	if (!hasAudio) {
		return res;
	}
	constexpr uint32_t kRate = 44100;
	const size_t totalSamples = size_t(std::ceil(remDur * double(kRate)));
	std::vector<float> mix(totalSamples * 2, 0.0f);
	MixAllProjectAudioStereo44k(proj, startPlayhead, remDur, mix);

	// Compute 50 Hz (20ms) L/R stereo VU meter envelopes
	const size_t bucketFrames = size_t(std::max<int>(1, int(std::lround(double(kRate) * res.stepSec))));
	const size_t numBuckets = (totalSamples + bucketFrames - 1) / bucketFrames;
	res.meterL.assign(numBuckets, 0.0f);
	res.meterR.assign(numBuckets, 0.0f);
	for (size_t b = 0; b < numBuckets; ++b) {
		const size_t s = b * bucketFrames;
		const size_t e = std::min(totalSamples, s + bucketFrames);
		float pkL = 0.0f, pkR = 0.0f;
		double sqL = 0.0, sqR = 0.0;
		for (size_t i = s; i < e; ++i) {
			const float l = std::abs(mix[i * 2]);
			const float r = std::abs(mix[i * 2 + 1]);
			pkL = std::max(pkL, l);
			pkR = std::max(pkR, r);
			sqL += double(l) * double(l);
			sqR += double(r) * double(r);
		}
		const double cnt = std::max(1.0, double(e - s));
		const float rmsL = float(std::sqrt(sqL / cnt));
		const float rmsR = float(std::sqrt(sqR / cnt));
		res.meterL[b] = std::clamp(rmsL * 0.65f + pkL * 0.55f, 0.0f, 1.0f);
		res.meterR[b] = std::clamp(rmsR * 0.65f + pkR * 0.55f, 0.0f, 1.0f);
	}

	const uint32_t dataBytes = uint32_t(totalSamples * 2 * sizeof(int16_t));
	res.wav.resize(44 + dataBytes);
	auto *out = reinterpret_cast<uint8_t*>(res.wav.data());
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
	return res;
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
					Api::RoundVideoSource{},
					rpl::producer<HistoryTranscription>{},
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
	const bool wantAudio = !isWebm && ((!proj.muteClipAudio && proj.origVolumePct > 0 && (!proj.audioClips.empty() || !proj.clips.empty())) || (!proj.muteBgm && !proj.bgmPath.isEmpty() && proj.bgmVolumePct > 0));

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
// Project Save / Open (.xomotion JSON Serialization)
// ============================================================================

[[nodiscard]] QJsonObject SerializeClipFx(const ClipFx &fx) {
	return QJsonObject{
		{ u"lookPreset"_q, int(fx.lookPreset) },
		{ u"fxIntensity"_q, fx.fxIntensity },
		{ u"brightness"_q, fx.brightness },
		{ u"contrast"_q, fx.contrast },
		{ u"saturation"_q, fx.saturation },
		{ u"temperature"_q, fx.temperature },
		{ u"posterizeFps"_q, fx.posterizeFps },
		{ u"transitionIn"_q, int(fx.transitionIn) },
		{ u"audioPreset"_q, int(fx.audioPreset) },
		{ u"shakeAmp"_q, fx.shakeAmp },
		{ u"shakeFreq"_q, fx.shakeFreq },
		{ u"strobeFlicker"_q, fx.strobeFlicker },
		{ u"deepGlow"_q, fx.deepGlow },
		{ u"halftoneDots"_q, fx.halftoneDots },
		{ u"pixelMosaic"_q, fx.pixelMosaic },
		{ u"chromaticRgb"_q, fx.chromaticRgb },
		{ u"filmGrain"_q, fx.filmGrain },
		{ u"vignette"_q, fx.vignette },
	};
}

[[nodiscard]] ClipFx DeserializeClipFx(const QJsonObject &o) {
	ClipFx fx;
	fx.lookPreset = LookPreset(std::clamp(o.value(u"lookPreset"_q).toInt(0), 0, int(LookPreset::Invert)));
	fx.fxIntensity = std::clamp(o.value(u"fxIntensity"_q).toInt(85), 0, 100);
	fx.brightness = std::clamp(o.value(u"brightness"_q).toInt(0), -50, 50);
	fx.contrast = std::clamp(o.value(u"contrast"_q).toInt(0), -50, 50);
	fx.saturation = std::clamp(o.value(u"saturation"_q).toInt(0), -100, 100);
	fx.temperature = std::clamp(o.value(u"temperature"_q).toInt(0), -50, 50);
	fx.posterizeFps = std::clamp(o.value(u"posterizeFps"_q).toInt(0), 0, 60);
	fx.transitionIn = TransitionKind(std::clamp(o.value(u"transitionIn"_q).toInt(0), 0, int(TransitionKind::CircleOpen)));
	fx.audioPreset = AudioPreset(std::clamp(o.value(u"audioPreset"_q).toInt(0), 0, int(AudioPreset::Megaphone)));
	fx.shakeAmp = std::clamp(o.value(u"shakeAmp"_q).toInt(0), 0, 100);
	fx.shakeFreq = std::clamp(o.value(u"shakeFreq"_q).toInt(50), 10, 100);
	fx.strobeFlicker = std::clamp(o.value(u"strobeFlicker"_q).toInt(0), 0, 100);
	fx.deepGlow = std::clamp(o.value(u"deepGlow"_q).toInt(0), 0, 100);
	fx.halftoneDots = std::clamp(o.value(u"halftoneDots"_q).toInt(0), 0, 100);
	fx.pixelMosaic = std::clamp(o.value(u"pixelMosaic"_q).toInt(0), 0, 100);
	fx.chromaticRgb = std::clamp(o.value(u"chromaticRgb"_q).toInt(0), 0, 100);
	fx.filmGrain = std::clamp(o.value(u"filmGrain"_q).toInt(0), 0, 100);
	fx.vignette = std::clamp(o.value(u"vignette"_q).toInt(0), 0, 100);
	return fx;
}

[[nodiscard]] QJsonArray SerializeKeyframes(const std::vector<Keyframe> &kfs) {
	QJsonArray arr;
	for (const auto &k : kfs) {
		arr.append(QJsonObject{
			{ u"timeSec"_q, k.timeSec },
			{ u"posX"_q, k.posX },
			{ u"posY"_q, k.posY },
			{ u"scale"_q, k.scale },
			{ u"rotation"_q, k.rotation },
			{ u"opacity"_q, k.opacity },
			{ u"volume"_q, k.volume },
			{ u"interp"_q, k.interp },
		});
	}
	return arr;
}

[[nodiscard]] std::vector<Keyframe> DeserializeKeyframes(const QJsonArray &arr) {
	std::vector<Keyframe> kfs;
	kfs.reserve(size_t(arr.size()));
	for (const auto &v : arr) {
		const auto o = v.toObject();
		Keyframe k;
		k.timeSec = std::max(0.0, o.value(u"timeSec"_q).toDouble(0.0));
		k.posX = std::clamp(o.value(u"posX"_q).toDouble(0.0), -100.0, 100.0);
		k.posY = std::clamp(o.value(u"posY"_q).toDouble(0.0), -100.0, 100.0);
		k.scale = std::clamp(o.value(u"scale"_q).toDouble(100.0), 5.0, 300.0);
		k.rotation = std::clamp(o.value(u"rotation"_q).toDouble(0.0), -180.0, 180.0);
		k.opacity = std::clamp(o.value(u"opacity"_q).toDouble(100.0), 0.0, 100.0);
		k.volume = std::clamp(o.value(u"volume"_q).toDouble(100.0), 0.0, 200.0);
		k.interp = std::clamp(o.value(u"interp"_q).toInt(1), 0, 2);
		kfs.push_back(k);
	}
	std::sort(kfs.begin(), kfs.end(), [](const Keyframe &a, const Keyframe &b) {
		return a.timeSec < b.timeSec;
	});
	return kfs;
}

[[nodiscard]] bool SaveProjectToJsonFile(const Project &proj, const QString &filePath, QString *errorOut) {
	QJsonArray vTracksArr;
	for (const auto &vt : proj.extraVideoTracks) {
		vTracksArr.append(QJsonObject{ { u"name"_q, vt.name }, { u"visible"_q, vt.visible } });
	}
	QJsonArray aTracksArr;
	for (const auto &at : proj.audioTracks) {
		aTracksArr.append(QJsonObject{
			{ u"name"_q, at.name },
			{ u"volumePct"_q, at.volumePct },
			{ u"muted"_q, at.muted },
			{ u"solo"_q, at.solo },
		});
	}
	QJsonArray clipsArr;
	for (const auto &c : proj.clips) {
		clipsArr.append(QJsonObject{
			{ u"path"_q, c.path },
			{ u"label"_q, c.label },
			{ u"sourceDuration"_q, c.sourceDuration },
			{ u"trimStart"_q, c.trimStart },
			{ u"trimEnd"_q, c.trimEnd },
			{ u"speed"_q, c.speed },
			{ u"hasAudio"_q, c.hasAudio },
			{ u"width"_q, c.width },
			{ u"height"_q, c.height },
			{ u"sourceFps"_q, c.sourceFps },
			{ u"color"_q, c.color.name(QColor::HexRgb) },
			{ u"reversed"_q, c.reversed },
			{ u"isFreezeFrame"_q, c.isFreezeFrame },
			{ u"freezeSourceSec"_q, c.freezeSourceSec },
			{ u"posX"_q, c.posX },
			{ u"posY"_q, c.posY },
			{ u"scalePct"_q, c.scalePct },
			{ u"rotateDeg"_q, c.rotateDeg },
			{ u"opacityPct"_q, c.opacityPct },
			{ u"volumePct"_q, c.volumePct },
			{ u"fadeInSec"_q, c.fadeInSec },
			{ u"fadeOutSec"_q, c.fadeOutSec },
			{ u"animateMotion"_q, c.animateMotion },
			{ u"endScalePct"_q, c.endScalePct },
			{ u"endPosX"_q, c.endPosX },
			{ u"endPosY"_q, c.endPosY },
			{ u"endRotateDeg"_q, c.endRotateDeg },
			{ u"fx"_q, SerializeClipFx(c.fx) },
			{ u"keyframes"_q, SerializeKeyframes(c.keyframes) },
		});
	}
	QJsonArray overlaysArr;
	for (const auto &ov : proj.overlays) {
		overlaysArr.append(QJsonObject{
			{ u"path"_q, ov.path },
			{ u"label"_q, ov.label },
			{ u"isVideo"_q, ov.isVideo },
			{ u"trackIndex"_q, ov.trackIndex },
			{ u"startSec"_q, ov.startSec },
			{ u"durationSec"_q, ov.durationSec },
			{ u"sourceDuration"_q, ov.sourceDuration },
			{ u"trimStart"_q, ov.trimStart },
			{ u"speed"_q, ov.speed },
			{ u"posX"_q, ov.posX },
			{ u"posY"_q, ov.posY },
			{ u"scalePct"_q, ov.scalePct },
			{ u"rotateDeg"_q, ov.rotateDeg },
			{ u"opacityPct"_q, ov.opacityPct },
			{ u"color"_q, ov.color.name(QColor::HexRgb) },
			{ u"blendMode"_q, ov.blendMode },
			{ u"chromaKey"_q, ov.chromaKey },
			{ u"chromaColor"_q, ov.chromaColor.name(QColor::HexRgb) },
			{ u"chromaTolerance"_q, ov.chromaTolerance },
			{ u"chromaSpill"_q, ov.chromaSpill },
			{ u"keyframes"_q, SerializeKeyframes(ov.keyframes) },
		});
	}
	QJsonArray audioClipsArr;
	for (const auto &ac : proj.audioClips) {
		audioClipsArr.append(QJsonObject{
			{ u"path"_q, ac.path },
			{ u"label"_q, ac.label },
			{ u"audioStreamIndex"_q, ac.audioStreamIndex },
			{ u"trackIndex"_q, ac.trackIndex },
			{ u"startSec"_q, ac.startSec },
			{ u"sourceDuration"_q, ac.sourceDuration },
			{ u"trimStart"_q, ac.trimStart },
			{ u"trimEnd"_q, ac.trimEnd },
			{ u"speed"_q, ac.speed },
			{ u"volumePct"_q, ac.volumePct },
			{ u"reversed"_q, ac.reversed },
			{ u"color"_q, ac.color.name(QColor::HexRgb) },
		});
	}
	QJsonArray captionsArr;
	for (const auto &cap : proj.captions) {
		captionsArr.append(QJsonObject{
			{ u"startSec"_q, cap.startSec },
			{ u"endSec"_q, cap.endSec },
			{ u"text"_q, cap.text },
			{ u"style"_q, cap.style },
			{ u"yPos"_q, cap.yPos },
			{ u"color"_q, cap.color.name(QColor::HexRgb) },
			{ u"fontSize"_q, cap.fontSize },
		});
	}
	QJsonArray markersArr;
	for (const auto &m : proj.markers) {
		markersArr.append(QJsonObject{
			{ u"time"_q, m.time },
			{ u"label"_q, m.label },
			{ u"color"_q, m.color.name(QColor::HexRgb) },
		});
	}

	QJsonObject root{
		{ u"format"_q, u"xogram-motion"_q },
		{ u"version"_q, 2 },
		{ u"compWidth"_q, proj.compWidth },
		{ u"compHeight"_q, proj.compHeight },
		{ u"compFps"_q, proj.compFps },
		{ u"exportCrf"_q, proj.exportCrf },
		{ u"bgFillMode"_q, proj.bgFillMode },
		{ u"playhead"_q, proj.playhead },
		{ u"transition"_q, int(proj.transition) },
		{ u"transitionDur"_q, proj.transitionDur },
		{ u"transformMode"_q, proj.transformMode },
		{ u"defaultFx"_q, SerializeClipFx(proj.defaultFx) },
		{ u"audioPreset"_q, int(proj.audioPreset) },
		{ u"origVolumePct"_q, proj.origVolumePct },
		{ u"muteClipAudio"_q, proj.muteClipAudio },
		{ u"bgmPath"_q, proj.bgmPath },
		{ u"bgmVolumePct"_q, proj.bgmVolumePct },
		{ u"muteBgm"_q, proj.muteBgm },
		{ u"titleText"_q, proj.titleText },
		{ u"titlePosition"_q, proj.titlePosition },
		{ u"titleStyle"_q, proj.titleStyle },
		{ u"exportPreset"_q, int(proj.exportPreset) },
		{ u"extraVideoTracks"_q, vTracksArr },
		{ u"audioTracks"_q, aTracksArr },
		{ u"clips"_q, clipsArr },
		{ u"overlays"_q, overlaysArr },
		{ u"audioClips"_q, audioClipsArr },
		{ u"captions"_q, captionsArr },
		{ u"markers"_q, markersArr },
	};

	QFile f(filePath);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		if (errorOut) *errorOut = u"Cannot open file for writing: %1"_q.arg(filePath);
		return false;
	}
	const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
	if (f.write(bytes) != bytes.size()) {
		if (errorOut) *errorOut = u"Failed writing project data."_q;
		return false;
	}
	return true;
}

[[nodiscard]] bool LoadProjectFromJsonFile(
		const QString &filePath,
		Project &outProj,
		QStringList *missingMedia,
		QString *errorOut) {
	QFile f(filePath);
	if (!f.open(QIODevice::ReadOnly)) {
		if (errorOut) *errorOut = u"Cannot open project file."_q;
		return false;
	}
	QJsonParseError parseErr;
	const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parseErr);
	if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
		if (errorOut) *errorOut = u"Invalid .xomotion JSON: %1"_q.arg(parseErr.errorString());
		return false;
	}
	const QJsonObject root = doc.object();
	if (root.value(u"format"_q).toString() != u"xogram-motion"_q) {
		if (errorOut) *errorOut = u"File is not a valid xogram Motion (.xomotion) project."_q;
		return false;
	}

	Project p;
	p.compWidth = std::clamp(root.value(u"compWidth"_q).toInt(1280) & ~1, 64, 3840);
	p.compHeight = std::clamp(root.value(u"compHeight"_q).toInt(720) & ~1, 64, 3840);
	p.compFps = std::clamp(root.value(u"compFps"_q).toInt(30), 12, 60);
	p.exportCrf = std::clamp(root.value(u"exportCrf"_q).toInt(21), 16, 32);
	p.bgFillMode = std::clamp(root.value(u"bgFillMode"_q).toInt(0), 0, 2);
	p.playhead = std::max(0.0, root.value(u"playhead"_q).toDouble(0.0));
	p.transition = TransitionKind(std::clamp(root.value(u"transition"_q).toInt(0), 0, int(TransitionKind::CircleOpen)));
	p.transitionDur = std::clamp(root.value(u"transitionDur"_q).toDouble(0.4), 0.05, 3.0);
	p.transformMode = std::clamp(root.value(u"transformMode"_q).toInt(0), 0, 4);
	p.defaultFx = DeserializeClipFx(root.value(u"defaultFx"_q).toObject());
	p.audioPreset = AudioPreset(std::clamp(root.value(u"audioPreset"_q).toInt(0), 0, int(AudioPreset::Megaphone)));
	p.origVolumePct = std::clamp(root.value(u"origVolumePct"_q).toInt(100), 0, 200);
	p.muteClipAudio = root.value(u"muteClipAudio"_q).toBool(false);
	p.bgmPath = root.value(u"bgmPath"_q).toString();
	p.bgmVolumePct = std::clamp(root.value(u"bgmVolumePct"_q).toInt(45), 0, 150);
	p.muteBgm = root.value(u"muteBgm"_q).toBool(false);
	p.titleText = root.value(u"titleText"_q).toString();
	p.titlePosition = std::clamp(root.value(u"titlePosition"_q).toInt(3), 0, 3);
	p.titleStyle = std::clamp(root.value(u"titleStyle"_q).toInt(0), 0, 2);
	p.exportPreset = ExportPreset(std::clamp(root.value(u"exportPreset"_q).toInt(0), 0, int(ExportPreset::CustomSequence)));

	if (root.contains(u"extraVideoTracks"_q)) {
		p.extraVideoTracks.clear();
		for (const auto &v : root.value(u"extraVideoTracks"_q).toArray()) {
			const auto o = v.toObject();
			p.extraVideoTracks.push_back({ o.value(u"name"_q).toString(u"PiP / Memes"_q), o.value(u"visible"_q).toBool(true) });
		}
		if (p.extraVideoTracks.empty()) {
			p.extraVideoTracks.push_back({ u"PiP / Memes"_q, true });
		}
	}
	if (root.contains(u"audioTracks"_q)) {
		p.audioTracks.clear();
		for (const auto &v : root.value(u"audioTracks"_q).toArray()) {
			const auto o = v.toObject();
			p.audioTracks.push_back({
				o.value(u"name"_q).toString(u"Audio"_q),
				std::clamp(o.value(u"volumePct"_q).toInt(100), 0, 200),
				o.value(u"muted"_q).toBool(false),
				o.value(u"solo"_q).toBool(false),
			});
		}
		if (p.audioTracks.empty()) {
			p.audioTracks.push_back({ u"Audio 1"_q, 100, false, false });
		}
	}

	auto trackMissing = [&](const QString &mediaPath) {
		if (!mediaPath.isEmpty() && !QFileInfo::exists(mediaPath) && missingMedia && !missingMedia->contains(mediaPath)) {
			missingMedia->append(mediaPath);
		}
	};

	for (const auto &v : root.value(u"clips"_q).toArray()) {
		const auto o = v.toObject();
		Clip c;
		c.path = o.value(u"path"_q).toString();
		c.label = o.value(u"label"_q).toString(QFileInfo(c.path).completeBaseName());
		c.sourceDuration = std::max(0.2, o.value(u"sourceDuration"_q).toDouble(5.0));
		c.trimStart = std::clamp(o.value(u"trimStart"_q).toDouble(0.0), 0.0, c.sourceDuration);
		c.trimEnd = std::clamp(o.value(u"trimEnd"_q).toDouble(c.sourceDuration), c.trimStart + 0.2, std::max(c.trimStart + 0.2, c.sourceDuration));
		c.speed = std::clamp(o.value(u"speed"_q).toDouble(1.0), 0.25, 4.0);
		c.hasAudio = o.value(u"hasAudio"_q).toBool(true);
		c.width = std::max(16, o.value(u"width"_q).toInt(1280));
		c.height = std::max(16, o.value(u"height"_q).toInt(720));
		c.sourceFps = std::clamp(o.value(u"sourceFps"_q).toDouble(30.0), 6.0, 120.0);
		const QColor col(o.value(u"color"_q).toString());
		c.color = col.isValid() ? col : ClipColorForIndex(int(p.clips.size()));
		c.reversed = o.value(u"reversed"_q).toBool(false);
		c.isFreezeFrame = o.value(u"isFreezeFrame"_q).toBool(false);
		c.freezeSourceSec = std::max(0.0, o.value(u"freezeSourceSec"_q).toDouble(0.0));
		c.posX = std::clamp(o.value(u"posX"_q).toDouble(0.0), -100.0, 100.0);
		c.posY = std::clamp(o.value(u"posY"_q).toDouble(0.0), -100.0, 100.0);
		c.scalePct = std::clamp(o.value(u"scalePct"_q).toDouble(100.0), 10.0, 300.0);
		c.rotateDeg = std::clamp(o.value(u"rotateDeg"_q).toDouble(0.0), -180.0, 180.0);
		c.opacityPct = std::clamp(o.value(u"opacityPct"_q).toDouble(100.0), 0.0, 100.0);
		c.volumePct = std::clamp(o.value(u"volumePct"_q).toDouble(100.0), 0.0, 200.0);
		c.fadeInSec = std::clamp(o.value(u"fadeInSec"_q).toDouble(0.0), 0.0, 3.0);
		c.fadeOutSec = std::clamp(o.value(u"fadeOutSec"_q).toDouble(0.0), 0.0, 3.0);
		c.animateMotion = o.value(u"animateMotion"_q).toBool(false);
		c.endScalePct = std::clamp(o.value(u"endScalePct"_q).toDouble(118.0), 10.0, 300.0);
		c.endPosX = std::clamp(o.value(u"endPosX"_q).toDouble(0.0), -100.0, 100.0);
		c.endPosY = std::clamp(o.value(u"endPosY"_q).toDouble(0.0), -100.0, 100.0);
		c.endRotateDeg = std::clamp(o.value(u"endRotateDeg"_q).toDouble(0.0), -180.0, 180.0);
		c.fx = DeserializeClipFx(o.value(u"fx"_q).toObject());
		c.keyframes = DeserializeKeyframes(o.value(u"keyframes"_q).toArray());
		trackMissing(c.path);
		p.clips.push_back(std::move(c));
	}

	for (const auto &v : root.value(u"overlays"_q).toArray()) {
		const auto o = v.toObject();
		OverlayItem ov;
		ov.path = o.value(u"path"_q).toString();
		ov.label = o.value(u"label"_q).toString(QFileInfo(ov.path).fileName());
		ov.isVideo = o.value(u"isVideo"_q).toBool(false);
		ov.trackIndex = std::clamp(o.value(u"trackIndex"_q).toInt(0), 0, std::max(0, int(p.extraVideoTracks.size()) - 1));
		ov.startSec = std::max(0.0, o.value(u"startSec"_q).toDouble(0.0));
		ov.durationSec = std::max(0.2, o.value(u"durationSec"_q).toDouble(3.0));
		ov.sourceDuration = std::max(0.2, o.value(u"sourceDuration"_q).toDouble(3.0));
		ov.trimStart = std::max(0.0, o.value(u"trimStart"_q).toDouble(0.0));
		ov.speed = std::clamp(o.value(u"speed"_q).toDouble(1.0), 0.25, 4.0);
		ov.posX = std::clamp(o.value(u"posX"_q).toDouble(0.0), -100.0, 100.0);
		ov.posY = std::clamp(o.value(u"posY"_q).toDouble(0.0), -100.0, 100.0);
		ov.scalePct = std::clamp(o.value(u"scalePct"_q).toDouble(38.0), 5.0, 250.0);
		ov.rotateDeg = std::clamp(o.value(u"rotateDeg"_q).toDouble(0.0), -180.0, 180.0);
		ov.opacityPct = std::clamp(o.value(u"opacityPct"_q).toDouble(100.0), 0.0, 100.0);
		const QColor col(o.value(u"color"_q).toString());
		if (col.isValid()) ov.color = col;
		ov.blendMode = std::clamp(o.value(u"blendMode"_q).toInt(0), 0, 4);
		ov.chromaKey = o.value(u"chromaKey"_q).toBool(false);
		const QColor ccol(o.value(u"chromaColor"_q).toString());
		if (ccol.isValid()) ov.chromaColor = ccol;
		ov.chromaTolerance = std::clamp(o.value(u"chromaTolerance"_q).toInt(35), 5, 100);
		ov.chromaSpill = std::clamp(o.value(u"chromaSpill"_q).toInt(45), 0, 100);
		ov.keyframes = DeserializeKeyframes(o.value(u"keyframes"_q).toArray());
		if (!ov.isVideo && QFileInfo::exists(ov.path)) {
			QImage img(ov.path);
			if (!img.isNull()) ov.image = img.convertToFormat(QImage::Format_RGBA8888);
		}
		trackMissing(ov.path);
		p.overlays.push_back(std::move(ov));
	}

	for (const auto &v : root.value(u"audioClips"_q).toArray()) {
		const auto o = v.toObject();
		AudioClip ac;
		ac.path = o.value(u"path"_q).toString();
		ac.label = o.value(u"label"_q).toString(QFileInfo(ac.path).completeBaseName());
		ac.audioStreamIndex = o.value(u"audioStreamIndex"_q).toInt(-1);
		ac.trackIndex = std::clamp(o.value(u"trackIndex"_q).toInt(0), 0, std::max(0, int(p.audioTracks.size()) - 1));
		ac.startSec = std::max(0.0, o.value(u"startSec"_q).toDouble(0.0));
		ac.sourceDuration = std::max(0.15, o.value(u"sourceDuration"_q).toDouble(5.0));
		ac.trimStart = std::clamp(o.value(u"trimStart"_q).toDouble(0.0), 0.0, ac.sourceDuration);
		ac.trimEnd = std::clamp(o.value(u"trimEnd"_q).toDouble(ac.sourceDuration), ac.trimStart + 0.15, std::max(ac.trimStart + 0.15, ac.sourceDuration));
		ac.speed = std::clamp(o.value(u"speed"_q).toDouble(1.0), 0.25, 4.0);
		ac.volumePct = std::clamp(o.value(u"volumePct"_q).toInt(100), 0, 200);
		ac.reversed = o.value(u"reversed"_q).toBool(false);
		const QColor col(o.value(u"color"_q).toString());
		if (col.isValid()) ac.color = col;
		trackMissing(ac.path);
		p.audioClips.push_back(std::move(ac));
	}

	for (const auto &v : root.value(u"captions"_q).toArray()) {
		const auto o = v.toObject();
		CaptionItem cap;
		cap.startSec = std::max(0.0, o.value(u"startSec"_q).toDouble(0.0));
		cap.endSec = std::max(cap.startSec + 0.2, o.value(u"endSec"_q).toDouble(cap.startSec + 2.5));
		cap.text = o.value(u"text"_q).toString();
		cap.style = std::clamp(o.value(u"style"_q).toInt(0), 0, 3);
		cap.yPos = std::clamp(o.value(u"yPos"_q).toDouble(0.84), 0.08, 0.95);
		const QColor col(o.value(u"color"_q).toString());
		cap.color = col.isValid() ? col : QColor(Qt::white);
		cap.fontSize = std::clamp(o.value(u"fontSize"_q).toInt(42), 14, 120);
		p.captions.push_back(std::move(cap));
	}

	for (const auto &v : root.value(u"markers"_q).toArray()) {
		const auto o = v.toObject();
		Marker m;
		m.time = std::max(0.0, o.value(u"time"_q).toDouble(0.0));
		m.label = o.value(u"label"_q).toString();
		const QColor col(o.value(u"color"_q).toString());
		if (col.isValid()) m.color = col;
		p.markers.push_back(std::move(m));
	}

	trackMissing(p.bgmPath);
	p.selectedClip = p.clips.empty() ? -1 : 0;
	p.selectedOverlay = -1;
	p.selectedAudioClip = -1;
	p.selectedCaption = p.captions.empty() ? -1 : 0;
	p.playhead = std::clamp(p.playhead, 0.0, std::max(0.0, p.totalDuration()));
	outProj = std::move(p);
	return true;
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
// Live Studio Stereo L/R VU Level Meter (dBFS Segmented LEDs + Peak Hold)
// ============================================================================

class StereoVuMeter final : public QWidget {
public:
	explicit StereoVuMeter(QWidget *parent) : QWidget(parent) {
		setFixedWidth(30);
		setMinimumHeight(140);
		setToolTip(u"Master Stereo Audio Level (L / R dBFS)"_q);
	}

	void setLevels(float leftLinear, float rightLinear) {
		const float l = toMeterNorm(leftLinear);
		const float r = toMeterNorm(rightLinear);
		// Fast attack, smooth studio ballistic release
		_lvlL = (l > _lvlL) ? l : (_lvlL * 0.84f + l * 0.16f);
		_lvlR = (r > _lvlR) ? r : (_lvlR * 0.84f + r * 0.16f);
		if (_lvlL >= _peakL) { _peakL = _lvlL; _holdL = 26; }
		else if (_holdL > 0) { --_holdL; }
		else { _peakL = std::max(_lvlL, _peakL - 0.025f); }
		if (_lvlR >= _peakR) { _peakR = _lvlR; _holdR = 26; }
		else if (_holdR > 0) { --_holdR; }
		else { _peakR = std::max(_lvlR, _peakR - 0.025f); }
		update();
	}

	void reset() {
		_lvlL = _lvlR = _peakL = _peakR = 0.0f;
		_holdL = _holdR = 0;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.fillRect(rect(), QColor(0x13, 0x13, 0x17));
		p.setPen(QColor(0x2c, 0x2c, 0x35));
		p.drawLine(0, 0, 0, height());

		const int topPad = 14;
		const int botPad = 16;
		const int barH = std::max(20, height() - topPad - botPad);
		const int barW = 8;
		const int xL = 5;
		const int xR = 16;

		auto drawBar = [&](int x, float lvl, float pk) {
			p.fillRect(x, topPad, barW, barH, QColor(0x1d, 0x1d, 0x24));
			constexpr int kSegs = 28;
			const double segStep = double(barH) / double(kSegs);
			const int lit = int(std::round(std::clamp(lvl, 0.0f, 1.0f) * kSegs));
			for (int s = 0; s < kSegs; ++s) {
				const int sy = topPad + barH - int(std::round((s + 1) * segStep)) + 1;
				const int sh = std::max(1, int(std::round(segStep)) - 2);
				const float frac = float(s + 1) / float(kSegs);
				QColor col = (frac > 0.88f) ? QColor(0xef, 0x44, 0x44)
					: (frac > 0.68f) ? QColor(0xf5, 0xb8, 0x2e)
					: QColor(0x28, 0xc7, 0x6f);
				if (s >= lit) {
					col = QColor(col.red() / 6, col.green() / 6, col.blue() / 6);
				}
				p.fillRect(x + 1, sy, barW - 2, sh, col);
			}
			if (pk > 0.02f) {
				const int py = topPad + barH - int(std::round(std::clamp(pk, 0.0f, 1.0f) * barH));
				p.fillRect(x + 1, std::clamp(py, topPad, topPad + barH - 2), barW - 2, 2,
					(pk > 0.88f) ? QColor(0xff, 0x55, 0x55) : QColor(0xff, 0xff, 0xff));
			}
		};

		drawBar(xL, _lvlL, _peakL);
		drawBar(xR, _lvlR, _peakR);

		auto f = font();
		f.setPixelSize(9);
		f.setBold(true);
		p.setFont(f);
		p.setPen(QColor(0x8a, 0x8a, 0x9c));
		p.drawText(QRect(0, 1, width(), 12), Qt::AlignCenter, u"VU"_q);
		p.drawText(QRect(xL, height() - 14, barW, 13), Qt::AlignCenter, u"L"_q);
		p.drawText(QRect(xR, height() - 14, barW, 13), Qt::AlignCenter, u"R"_q);
	}

private:
	[[nodiscard]] static float toMeterNorm(float lin) {
		if (lin <= 0.0008f) return 0.0f;
		const float db = 20.0f * std::log10(std::clamp(lin, 0.0008f, 1.0f));
		return std::clamp((db + 48.0f) / 48.0f, 0.0f, 1.0f);
	}

	float _lvlL = 0.0f;
	float _lvlR = 0.0f;
	float _peakL = 0.0f;
	float _peakR = 0.0f;
	int _holdL = 0;
	int _holdR = 0;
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
	static constexpr int kVExtraH = 36;
	static constexpr int kV1H = 62;
	static constexpr int kT1H = 34;
	static constexpr int kAudioH = 42;

	[[nodiscard]] int numExtraV() const {
		return std::max(1, int(_proj->extraVideoTracks.size()));
	}
	[[nodiscard]] int numAudioT() const {
		return std::max(1, int(_proj->audioTracks.size()));
	}
	// Top-down layout: V(n)...V2, V1, T1 (Captions), A1...A(m)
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

	// Magnetic snap to playhead, clip cuts, keyframes, captions, overlays, audio clips, and markers.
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
		const auto spans = ComputeClipSpans(*_proj);
		for (const auto &sp : spans) {
			tryTarget(sp.start);
			tryTarget(sp.end);
			for (const auto &kf : _proj->clips[sp.idx].keyframes) {
				tryTarget(sp.start + kf.timeSec);
			}
		}
		for (const auto &m : _proj->markers) {
			tryTarget(m.time);
		}
		for (const auto &o : _proj->overlays) {
			tryTarget(o.startSec);
			tryTarget(o.startSec + o.durationSec);
			for (const auto &kf : o.keyframes) {
				tryTarget(o.startSec + kf.timeSec);
			}
		}
		for (const auto &cap : _proj->captions) {
			tryTarget(cap.startSec);
			tryTarget(cap.endSec);
		}
		for (const auto &ac : _proj->audioClips) {
			tryTarget(ac.startSec);
			tryTarget(ac.startSec + ac.outputDuration());
		}
		return std::max(0.0, best);
	}

	struct HitKeyframe {
		bool found = false;
		bool isOverlay = false;
		int itemIndex = -1;
		int kfIndex = -1;
		double itemStart = 0.0;
		double itemDur = 0.0;
	};

	[[nodiscard]] HitKeyframe hitTestKeyframe(QPoint pt) const {
		HitKeyframe h;
		if (pt.x() < kHeaderW || pt.y() < kRulerH) return h;

		// Check V1 clip keyframe diamonds
		const int y1 = yV1();
		const int kyClip = y1 + kV1H - 11;
		if (std::abs(pt.y() - kyClip) <= 9) {
			const auto spans = ComputeClipSpans(*_proj);
			for (const auto &sp : spans) {
				const auto &c = _proj->clips[sp.idx];
				for (int ki = 0; ki < int(c.keyframes.size()); ++ki) {
					const int kx = timeToX(sp.start + c.keyframes[ki].timeSec);
					if (std::abs(pt.x() - kx) <= 8) {
						h.found = true;
						h.isOverlay = false;
						h.itemIndex = sp.idx;
						h.kfIndex = ki;
						h.itemStart = sp.start;
						h.itemDur = sp.end - sp.start;
						return h;
					}
				}
			}
		}

		// Check V2..Vn overlay keyframe diamonds
		if (pt.y() >= kRulerH && pt.y() < y1) {
			for (int i = int(_proj->overlays.size()) - 1; i >= 0; --i) {
				const auto &ov = _proj->overlays[i];
				const int y = yForExtraV(ov.trackIndex);
				const int kyOv = y + kVExtraH - 8;
				if (std::abs(pt.y() - kyOv) > 8) continue;
				for (int ki = 0; ki < int(ov.keyframes.size()); ++ki) {
					const int kx = timeToX(ov.startSec + ov.keyframes[ki].timeSec);
					if (std::abs(pt.x() - kx) <= 8) {
						h.found = true;
						h.isOverlay = true;
						h.itemIndex = i;
						h.kfIndex = ki;
						h.itemStart = ov.startSec;
						h.itemDur = ov.durationSec;
						return h;
					}
				}
			}
		}
		return h;
	}

	struct HitCaption {
		int index = -1;
		bool nearLeft = false;
		bool nearRight = false;
	};

	[[nodiscard]] HitCaption hitTestCaption(QPoint pt) const {
		HitCaption h;
		const int yt = yT1();
		if (pt.x() < kHeaderW || pt.y() < yt || pt.y() >= yt + kT1H) return h;
		for (int i = int(_proj->captions.size()) - 1; i >= 0; --i) {
			const auto &cap = _proj->captions[i];
			const int x0 = timeToX(cap.startSec);
			const int x1 = timeToX(cap.endSec);
			const QRect r(x0, yt + 3, std::max(14, x1 - x0 - 1), kT1H - 6);
			if (r.contains(pt)) {
				h.index = i;
				h.nearLeft = (pt.x() - r.left() <= 7) && r.width() >= 22;
				h.nearRight = (r.right() - pt.x() <= 7) && r.width() >= 22;
				return h;
			}
		}
		return h;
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
		const auto spans = ComputeClipSpans(*_proj);
		for (const auto &sp : spans) {
			const int x0 = timeToX(sp.start);
			const int x1 = timeToX(sp.end);
			const QRect r(x0, y1 + 4, std::max(8, x1 - x0 - 2), kV1H - 8);
			if (r.contains(pt)) {
				h.index = sp.idx;
				h.clipStart = sp.start;
				h.clipDur = sp.end - sp.start;
				h.rect = r;
				h.nearLeft = (pt.x() - r.left() <= 7) && r.width() >= 20;
				h.nearRight = (r.right() - pt.x() <= 7) && r.width() >= 20;
				return h;
			}
		}
		return h;
	}

	void drawKeyframeDiamond(QPainter &p, int cx, int cy, bool active, int interp) const {
		const double r = active ? 5.6 : 4.5;
		QPolygonF dia;
		dia << QPointF(cx, cy - r) << QPointF(cx + r, cy) << QPointF(cx, cy + r) << QPointF(cx - r, cy);
		const QColor fill = active
			? QColor(0x52, 0xe5, 0xff)
			: (interp == 2 ? QColor(0xff, 0x7b, 0x54) : (interp == 0 ? QColor(0xe2, 0xe8, 0xf0) : QColor(0xff, 0xd4, 0x3b)));
		p.setPen(QPen(QColor(0x10, 0x12, 0x18), 1.3));
		p.setBrush(fill);
		p.drawPolygon(dia);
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
		p.fillRect(kHeaderW, yt, trackAreaW, kT1H, QColor(0x18, 0x17, 0x1d));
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

		// V2..Vn Overlays & PiP Videos (with Chroma Key badge + Keyframe Diamonds!)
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
			QString prefix = ov.isVideo ? u"🎬 "_q : u"✦ "_q;
			if (ov.chromaKey) prefix += u"[CK] "_q;
			if (ov.blendMode != 0) prefix += u"[%1] "_q.arg(BlendModeName(ov.blendMode).left(3));
			p.setPen(Qt::white);
			auto of = font(); of.setPixelSize(10); of.setBold(selOv); p.setFont(of);
			p.drawText(orRect.adjusted(orRect.width() > 30 ? (orRect.height() + 4) : 4, 0, -5, ov.keyframes.empty() ? 0 : -8),
				Qt::AlignVCenter | Qt::AlignLeft,
				QFontMetrics(of).elidedText(prefix + ov.label, Qt::ElideRight, std::max(8, orRect.width() - 28)));

			// Overlay Keyframe Diamonds
			if (!ov.keyframes.empty()) {
				const int ky = y + kVExtraH - 8;
				if (ov.keyframes.size() >= 2) {
					const int xFirst = timeToX(ov.startSec + ov.keyframes.front().timeSec);
					const int xLast = timeToX(ov.startSec + ov.keyframes.back().timeSec);
					p.setPen(QPen(QColor(0xff, 0xd4, 0x3b, 150), 1.2, Qt::DotLine));
					p.drawLine(xFirst, ky, xLast, ky);
				}
				for (const auto &kf : ov.keyframes) {
					const double tAbs = ov.startSec + kf.timeSec;
					const bool atPlay = std::abs(_proj->playhead - tAbs) < 0.05;
					drawKeyframeDiamond(p, timeToX(tAbs), ky, atPlay, kf.interp);
				}
			}
		}

		// V1 Main Video Track (Filmstrip, Diagonal Fade Triangles, FX/Reverse/Freeze badges, Per-Clip Transitions, Keyframe Diamonds!)
		const auto spans = ComputeClipSpans(*_proj);
		for (int i = 0; i < int(spans.size()); ++i) {
			const auto &sp = spans[i];
			const auto &c = _proj->clips[sp.idx];
			const double d = sp.end - sp.start;
			const int x0 = timeToX(sp.start);
			const int x1 = timeToX(sp.end);
			const int cw = std::max(8, x1 - x0 - 2);
			const bool sel = (sp.idx == _proj->selectedClip);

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
				scrim.setColorAt(0.0, QColor(10, 14, 22, 185));
				scrim.setColorAt(0.55, QColor(10, 14, 22, 75));
				scrim.setColorAt(1.0, QColor(10, 14, 22, 180));
				p.fillRect(vr.adjusted(1, 5, -1, -1), scrim);
				p.restore();
			}
			p.fillRect(vr.left() + 1, vr.top() + 1, vr.width() - 2, 4, sel ? QColor(0x7c, 0xc2, 0xff) : c.color.lighter(140));

			// Diagonal Fade-In & Fade-Out triangles on V1 clips
			if (c.fadeInSec > 0.02 && vr.width() > 16) {
				const int fw = std::clamp(int(std::round(c.fadeInSec * _pxPerSec)), 6, vr.width() / 2);
				QPolygonF tri;
				tri << QPointF(vr.left() + 1, vr.top() + 5)
					<< QPointF(vr.left() + 1 + fw, vr.top() + 5)
					<< QPointF(vr.left() + 1, vr.bottom() - 1);
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(8, 10, 16, 155));
				p.drawPolygon(tri);
				p.setPen(QPen(QColor(0x80, 0xc8, 0xff, 220), 1.4));
				p.drawLine(QPointF(vr.left() + 1, vr.bottom() - 1), QPointF(vr.left() + 1 + fw, vr.top() + 5));
			}
			if (c.fadeOutSec > 0.02 && vr.width() > 16) {
				const int fw = std::clamp(int(std::round(c.fadeOutSec * _pxPerSec)), 6, vr.width() / 2);
				QPolygonF tri;
				tri << QPointF(vr.right() - 1 - fw, vr.top() + 5)
					<< QPointF(vr.right() - 1, vr.top() + 5)
					<< QPointF(vr.right() - 1, vr.bottom() - 1);
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(8, 10, 16, 155));
				p.drawPolygon(tri);
				p.setPen(QPen(QColor(0x80, 0xc8, 0xff, 220), 1.4));
				p.drawLine(QPointF(vr.right() - 1 - fw, vr.top() + 5), QPointF(vr.right() - 1, vr.bottom() - 1));
			}

			if (sel && vr.width() > 24) {
				p.fillRect(vr.left() + 2, vr.top() + 12, 3, vr.height() - 22, QColor(255, 255, 255, 195));
				p.fillRect(vr.right() - 4, vr.top() + 12, 3, vr.height() - 22, QColor(255, 255, 255, 195));
			}

			// Clip Title + Badges (Freeze / Reverse / FX)
			QString titlePrefix;
			if (c.isFreezeFrame) titlePrefix += u"❄ "_q;
			if (c.reversed) titlePrefix += u"⇄ "_q;
			const bool hasFxBadge = c.fx.hasAnyVisualFx() || c.fx.audioPreset != AudioPreset::Clean;
			const int rightPad = (hasFxBadge && vr.width() > 64) ? -32 : -6;
			p.setPen(Qt::white);
			auto lf = font(); lf.setPixelSize(11); lf.setBold(true); p.setFont(lf);
			p.drawText(vr.adjusted(8, 6, rightPad, -26), Qt::AlignLeft | Qt::AlignVCenter,
				QFontMetrics(lf).elidedText(titlePrefix + c.label, Qt::ElideRight, std::max(10, vr.width() - (hasFxBadge ? 42 : 14))));
			if (hasFxBadge && vr.width() > 64) {
				const QRect fxPill(vr.right() - 28, vr.top() + 8, 22, 14);
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(0xa8, 0x55, 0xf7, 215));
				p.drawRoundedRect(fxPill, 3, 3);
				auto bf = font(); bf.setPixelSize(8); bf.setBold(true); p.setFont(bf);
				p.setPen(Qt::white);
				p.drawText(fxPill, Qt::AlignCenter, u"FX"_q);
			}
			lf.setBold(false); lf.setPixelSize(10); p.setFont(lf);
			p.setPen(QColor(225, 236, 255, 215));
			QStringList metaParts;
			metaParts << u"%1s"_q.arg(d, 0, 'f', 1);
			if (std::abs(c.speed - 1.0) > 0.02) metaParts << u"%1x"_q.arg(c.speed, 0, 'f', 2);
			if (c.fx.lookPreset != LookPreset::None) metaParts << LookName(c.fx.lookPreset);
			if (!c.keyframes.empty()) metaParts << u"◆%1"_q.arg(c.keyframes.size());
			p.drawText(vr.adjusted(8, 22, -6, -12), Qt::AlignLeft | Qt::AlignVCenter,
				QFontMetrics(lf).elidedText(metaParts.join(u" · "_q), Qt::ElideRight, std::max(10, vr.width() - 14)));

			// Keyframe Diamonds along bottom rail of V1 clip bar
			if (!c.keyframes.empty()) {
				const int ky = y1 + kV1H - 11;
				if (c.keyframes.size() >= 2) {
					const int xFirst = timeToX(sp.start + c.keyframes.front().timeSec);
					const int xLast = timeToX(sp.start + c.keyframes.back().timeSec);
					p.setPen(QPen(QColor(0xff, 0xd4, 0x3b, 175), 1.4, Qt::DotLine));
					p.drawLine(xFirst, ky, xLast, ky);
				}
				for (const auto &kf : c.keyframes) {
					const double tAbs = sp.start + kf.timeSec;
					const bool atPlay = std::abs(_proj->playhead - tAbs) < 0.05;
					drawKeyframeDiamond(p, timeToX(tAbs), ky, atPlay, kf.interp);
				}
			}

			// Per-Clip Incoming Transition Diamond
			if (i > 0 && sp.transIn != TransitionKind::Cut) {
				QPolygonF dia;
				const int mx = x0 - 1;
				const int my = y1 + kV1H / 2;
				dia << QPointF(mx, my - 7) << QPointF(mx + 7, my) << QPointF(mx, my + 7) << QPointF(mx - 7, my);
				p.setPen(QPen(QColor(0x16, 0x16, 0x19), 1.5));
				p.setBrush(QColor(0xf5, 0xa6, 0x23));
				p.drawPolygon(dia);
			}
		}

		// T1 Titles / Timed Captions Track Lane
		if (!_proj->captions.empty()) {
			static const std::array<QColor, 4> kCapCols = {
				QColor(0x9b, 0x3b, 0x52), // BoldOutline
				QColor(0x4a, 0x51, 0x8e), // CinemaBox
				QColor(0x1c, 0x7a, 0x8a), // NeonGlow
				QColor(0xa6, 0x62, 0x24), // KineticPop
			};
			for (int i = 0; i < int(_proj->captions.size()); ++i) {
				const auto &cap = _proj->captions[i];
				const int cx0 = timeToX(cap.startSec);
				const int cx1 = timeToX(cap.endSec);
				const QRect cr(cx0, yt + 3, std::max(14, cx1 - cx0 - 2), kT1H - 6);
				const bool selC = (i == _proj->selectedCaption);
				const QColor base = kCapCols[std::clamp(cap.style, 0, 3)];
				p.setPen(QPen(selC ? QColor(0xff, 0xd4, 0x3b) : base.lighter(135), selC ? 1.8 : 1.0));
				p.setBrush(selC ? base.lighter(118) : base);
				p.drawRoundedRect(cr, 4, 4);
				if (selC && cr.width() > 22) {
					p.fillRect(cr.left() + 2, cr.top() + 5, 2, cr.height() - 10, QColor(255, 255, 255, 210));
					p.fillRect(cr.right() - 3, cr.top() + 5, 2, cr.height() - 10, QColor(255, 255, 255, 210));
				}
				p.setPen(Qt::white);
				auto cf = font(); cf.setPixelSize(10); cf.setBold(selC); p.setFont(cf);
				const QString txt = cap.text.trimmed().isEmpty() ? u"(empty)"_q : cap.text.trimmed();
				p.drawText(cr.adjusted(6, 0, -5, 0), Qt::AlignVCenter | Qt::AlignLeft,
					QFontMetrics(cf).elidedText(u"T  "_q + txt, Qt::ElideRight, std::max(8, cr.width() - 10)));
			}
		} else if (_proj->totalDuration() > 0.05 && !_proj->titleText.trimmed().isEmpty() && _proj->titlePosition > 0) {
			const int tx0 = timeToX(0.0);
			const int tx1 = timeToX(_proj->totalDuration());
			const QRect tr(tx0, yt + 3, std::max(14, tx1 - tx0 - 2), kT1H - 6);
			p.setPen(QPen(QColor(0xc4, 0x62, 0x6c), 1));
			p.setBrush(QColor(0x88, 0x3e, 0x47));
			p.drawRoundedRect(tr, 3, 3);
			p.setPen(QColor(0xff, 0xe8, 0xea));
			p.drawText(tr.adjusted(8, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft, u"T: \"%1\""_q.arg(_proj->titleText.trimmed()));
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
					const double f = ac.reversed ? (frac1 - u * (frac1 - frac0)) : (frac0 + u * (frac1 - frac0));
					const int pi = std::clamp(int(f * ac.peaks.size()), 0, int(ac.peaks.size()) - 1);
					const int bh = std::max(2, int(ac.peaks[pi] * (ar.height() - 14)));
					p.drawRect(wx, midY - bh / 2, 2, bh);
				}
			}
			p.setPen(trMuted ? QColor(0x90, 0x92, 0x9c) : Qt::white);
			auto af = font(); af.setPixelSize(10); af.setBold(selA); p.setFont(af);
			p.drawText(ar.adjusted(6, 1, -4, -14), Qt::AlignLeft | Qt::AlignVCenter,
				QFontMetrics(af).elidedText((ac.reversed ? u"⇄ ♪ "_q : u"♪ "_q) + ac.label, Qt::ElideRight, std::max(8, ar.width() - 10)));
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
		drawTag(yt, kT1H, u"T"_q, u"Captions"_q, QColor(0x9b, 0x3b, 0x52));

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

		// 1. Hit-test Keyframe Diamonds first (click jumps playhead directly to KF; drag re-times KF!)
		if (_tool == TimelineTool::Select) {
			const auto kfHit = hitTestKeyframe(pt);
			if (kfHit.found) {
				if (kfHit.isOverlay) {
					_proj->selectedOverlay = kfHit.itemIndex;
					_proj->selectedAudioClip = -1;
					_proj->selectedCaption = -1;
					_proj->playhead = std::clamp(kfHit.itemStart + _proj->overlays[kfHit.itemIndex].keyframes[kfHit.kfIndex].timeSec, 0.0, std::max(0.0, _proj->totalDuration()));
					_dragOrigVal = _proj->overlays[kfHit.itemIndex].keyframes[kfHit.kfIndex].timeSec;
				} else {
					_proj->selectedClip = kfHit.itemIndex;
					_proj->selectedOverlay = -1;
					_proj->selectedAudioClip = -1;
					_proj->selectedCaption = -1;
					_proj->playhead = std::clamp(kfHit.itemStart + _proj->clips[kfHit.itemIndex].keyframes[kfHit.kfIndex].timeSec, 0.0, std::max(0.0, _proj->totalDuration()));
					_dragOrigVal = _proj->clips[kfHit.itemIndex].keyframes[kfHit.kfIndex].timeSec;
				}
				if (_onBeforeMutate) _onBeforeMutate();
				_dragMode = DragMode::MoveKeyframe;
				_dragKfIsOverlay = kfHit.isOverlay;
				_dragClipIdx = kfHit.itemIndex;
				_dragKfIdx = kfHit.kfIndex;
				_dragKfItemStart = kfHit.itemStart;
				_dragKfItemDur = kfHit.itemDur;
				_dragStartX = pt.x();
				update();
				if (_onClipChanged) _onClipChanged();
				if (_onPlayhead) _onPlayhead();
				return;
			}
		}

		// 2. Hit test T1 Timed Captions
		const auto capHit = hitTestCaption(pt);
		if (capHit.index >= 0) {
			_proj->selectedCaption = capHit.index;
			_proj->selectedOverlay = -1;
			_proj->selectedAudioClip = -1;
			if (_onBeforeMutate) _onBeforeMutate();
			_dragClipIdx = capHit.index;
			_dragStartX = pt.x();
			auto &cap = _proj->captions[capHit.index];
			if (_tool == TimelineTool::Razor) {
				const double clickTime = snapTime(xToTime(pt.x()), altHeld, true);
				if (clickTime > cap.startSec + 0.2 && clickTime < cap.endSec - 0.2) {
					CaptionItem right = cap;
					right.startSec = clickTime;
					cap.endSec = clickTime;
					_proj->captions.insert(_proj->captions.begin() + capHit.index + 1, std::move(right));
					_proj->selectedCaption = capHit.index + 1;
					update();
					if (_onClipChanged) _onClipChanged();
				}
				return;
			}
			if (capHit.nearLeft) {
				_dragMode = DragMode::TrimCaptionLeft;
				_dragOrigVal = cap.startSec;
			} else if (capHit.nearRight) {
				_dragMode = DragMode::TrimCaptionRight;
				_dragOrigVal = cap.endSec;
			} else {
				_dragMode = DragMode::MoveCaption;
				_dragOrigVal = cap.startSec;
				_dragSrcSpan = std::max(0.2, cap.endSec - cap.startSec);
			}
			update();
			if (_onClipChanged) _onClipChanged();
			return;
		}

		// 3. Hit test V2..Vn Overlay / PiP
		const auto ovHit = hitTestOverlay(pt);
		if (ovHit.index >= 0) {
			_proj->selectedOverlay = ovHit.index;
			_proj->selectedAudioClip = -1;
			_proj->selectedCaption = -1;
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

		// 4. Hit test A1..An independent Audio Clips
		const auto audHit = hitTestAudio(pt);
		if (audHit.index >= 0) {
			_proj->selectedAudioClip = audHit.index;
			_proj->selectedOverlay = -1;
			_proj->selectedCaption = -1;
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

		// 5. Hit test V1 Main Video clips
		const auto hit = hitTestClip(pt);
		if (hit.index >= 0) {
			if (_tool == TimelineTool::Razor) {
				const double clickTime = snapTime(xToTime(pt.x()), altHeld, true);
				const auto &c = _proj->clips[hit.index];
				const double splitSrc = c.reversed
					? (c.trimEnd - (clickTime - hit.clipStart) * c.speed)
					: (c.trimStart + (clickTime - hit.clipStart) * c.speed);
				if (_onRazorSlice) _onRazorSlice(hit.index, splitSrc);
				_snapGuideTime = -1.0;
				return;
			}
			_proj->selectedClip = hit.index;
			_proj->selectedOverlay = -1;
			_proj->selectedAudioClip = -1;
			_proj->selectedCaption = -1;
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
		if (_dragMode == DragMode::MoveKeyframe && _dragKfIdx >= 0) {
			const double dt = double(e->pos().x() - _dragStartX) / _pxPerSec;
			const double newLocal = std::clamp(_dragOrigVal + dt, 0.0, std::max(0.05, _dragKfItemDur));
			auto *kfs = _dragKfIsOverlay
				? ((_dragClipIdx >= 0 && _dragClipIdx < int(_proj->overlays.size())) ? &_proj->overlays[_dragClipIdx].keyframes : nullptr)
				: ((_dragClipIdx >= 0 && _dragClipIdx < int(_proj->clips.size())) ? &_proj->clips[_dragClipIdx].keyframes : nullptr);
			if (kfs && _dragKfIdx < int(kfs->size())) {
				(*kfs)[_dragKfIdx].timeSec = newLocal;
				_proj->playhead = std::clamp(_dragKfItemStart + newLocal, 0.0, std::max(0.0, _proj->totalDuration()));
				update();
				if (_onPlayhead) _onPlayhead();
			}
			return;
		}
		if ((_dragMode == DragMode::MoveCaption || _dragMode == DragMode::TrimCaptionLeft || _dragMode == DragMode::TrimCaptionRight)
			&& _dragClipIdx >= 0 && _dragClipIdx < int(_proj->captions.size())) {
			auto &cap = _proj->captions[_dragClipIdx];
			const double dt = double(e->pos().x() - _dragStartX) / _pxPerSec;
			if (_dragMode == DragMode::MoveCaption) {
				const double ns = snapTime(std::max(0.0, _dragOrigVal + dt), altHeld, true);
				cap.startSec = ns;
				cap.endSec = ns + _dragSrcSpan;
			} else if (_dragMode == DragMode::TrimCaptionLeft) {
				const double ns = snapTime(std::clamp(_dragOrigVal + dt, 0.0, cap.endSec - 0.2), altHeld, true);
				cap.startSec = std::clamp(ns, 0.0, cap.endSec - 0.2);
			} else {
				const double ne = snapTime(std::max(cap.startSec + 0.2, _dragOrigVal + dt), altHeld, true);
				cap.endSec = std::max(cap.startSec + 0.2, ne);
			}
			update();
			if (_onClipChanged) _onClipChanged();
			return;
		}
		if ((_dragMode == DragMode::MoveOverlay || _dragMode == DragMode::ResizeOverlay)
			&& _dragClipIdx >= 0 && _dragClipIdx < int(_proj->overlays.size())) {
			auto &ov = _proj->overlays[_dragClipIdx];
			const double dt = double(e->pos().x() - _dragStartX) / _pxPerSec;
			if (_dragMode == DragMode::MoveOverlay) {
				ov.startSec = snapTime(std::max(0.0, _dragOrigVal + dt), altHeld, true);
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
			const auto kfHit = hitTestKeyframe(e->pos());
			const auto capHit = hitTestCaption(e->pos());
			const auto ovHit = hitTestOverlay(e->pos());
			const auto audHit = hitTestAudio(e->pos());
			if (kfHit.found) {
				setCursor(Qt::PointingHandCursor);
			} else if (capHit.index >= 0) {
				setCursor((capHit.nearLeft || capHit.nearRight) ? Qt::SizeHorCursor : Qt::OpenHandCursor);
			} else if (ovHit.index >= 0) {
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
		if (_dragMode == DragMode::MoveKeyframe) {
			auto *kfs = _dragKfIsOverlay
				? ((_dragClipIdx >= 0 && _dragClipIdx < int(_proj->overlays.size())) ? &_proj->overlays[_dragClipIdx].keyframes : nullptr)
				: ((_dragClipIdx >= 0 && _dragClipIdx < int(_proj->clips.size())) ? &_proj->clips[_dragClipIdx].keyframes : nullptr);
			if (kfs) {
				std::sort(kfs->begin(), kfs->end(), [](const Keyframe &a, const Keyframe &b) {
					return a.timeSec < b.timeSec;
				});
				if (_onClipChanged) _onClipChanged();
			}
		}
		_dragMode = DragMode::None;
		_dragClipIdx = -1;
		_dragKfIdx = -1;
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
	enum class DragMode {
		None, Scrub, TrimLeft, TrimRight, RateStretch,
		MoveOverlay, ResizeOverlay,
		MoveAudio, TrimAudioLeft, TrimAudioRight,
		MoveCaption, TrimCaptionLeft, TrimCaptionRight,
		MoveKeyframe,
	};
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
	int _dragKfIdx = -1;
	bool _dragKfIsOverlay = false;
	double _dragKfItemStart = 0.0;
	double _dragKfItemDur = 0.0;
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
		Ui::PreventDelayedActivation();
		QWidget::show();
		raise();
		Ui::ActivateWindow(this);
#ifdef Q_OS_WIN
		QTimer::singleShot(220, this, [this] {
			if (!isVisible() || isMinimized() || isActiveWindow()) {
				return;
			}
			if (const auto active = QApplication::activeWindow(); active && active != this) {
				raise();
				activateWindow();
			}
		});
#endif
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
			if (ext == u"xomotion"_q) {
				loadProjectFromPath(path);
				handled = true;
				break;
			} else if (kAudioExts.contains(ext)) {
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
		if (e->key() == Qt::Key_S && (e->modifiers() & Qt::ControlModifier)) {
			saveProjectFile();
			e->accept();
			return;
		}
		if (e->key() == Qt::Key_O && (e->modifiers() & Qt::ControlModifier)) {
			openProjectFile();
			e->accept();
			return;
		}
		if (e->key() == Qt::Key_Space) { togglePlayback(); e->accept(); return; }
		if (e->key() == Qt::Key_V) { setTool(TimelineTool::Select); return; }
		if (e->key() == Qt::Key_C && !(e->modifiers() & Qt::ControlModifier)) { setTool(TimelineTool::Razor); return; }
		if (e->key() == Qt::Key_R) { setTool(TimelineTool::RateStretch); return; }
		if (e->key() == Qt::Key_M) { addMarkerAtPlayhead(); return; }
		if (e->key() == Qt::Key_F && !(e->modifiers() & Qt::ControlModifier)) { freezeFrameAtPlayhead(); return; }
		if ((e->key() == Qt::Key_K && (e->modifiers() & Qt::ControlModifier))
			|| (e->key() == Qt::Key_S && !(e->modifiers() & Qt::ControlModifier))) {
			splitAtPlayhead(); return;
		}
		if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) { deleteSelectedClip(); return; }
		if (e->key() == Qt::Key_Left || e->key() == Qt::Key_J) { stepPlayhead((e->modifiers() & Qt::ShiftModifier) ? -1.0 : -(1.0 / std::max(1, _proj.compFps))); return; }
		if (e->key() == Qt::Key_Right || e->key() == Qt::Key_L) { stepPlayhead((e->modifiers() & Qt::ShiftModifier) ? 1.0 : (1.0 / std::max(1, _proj.compFps))); return; }
		if (e->key() == Qt::Key_K) { stopPlayback(); return; }
		if (e->key() == Qt::Key_Home) { _proj.playhead = 0.0; refreshMonitorFrame(); updateTimecodes(); syncInspector(); _timeline->update(); return; }
		if (e->key() == Qt::Key_End) { _proj.playhead = _proj.totalDuration(); refreshMonitorFrame(); updateTimecodes(); syncInspector(); _timeline->update(); return; }
		QWidget::keyPressEvent(e);
	}

private:
	[[nodiscard]] ClipFx &activeClipFx() {
		if (_proj.selectedClip >= 0 && _proj.selectedClip < int(_proj.clips.size())) {
			return _proj.clips[_proj.selectedClip].fx;
		}
		return _proj.defaultFx;
	}

	[[nodiscard]] const ClipFx &activeClipFx() const {
		if (_proj.selectedClip >= 0 && _proj.selectedClip < int(_proj.clips.size())) {
			return _proj.clips[_proj.selectedClip].fx;
		}
		return _proj.defaultFx;
	}

	void applyActiveFxToAllClips() {
		if (_proj.clips.empty()) return;
		pushUndo();
		const ClipFx src = activeClipFx();
		_proj.defaultFx = src;
		_proj.transition = src.transitionIn;
		_proj.audioPreset = src.audioPreset;
		for (auto &c : _proj.clips) {
			c.fx = src;
		}
		syncInspector();
		refreshMonitorFrame();
		_timeline->update();
	}

	void setActiveTransition(TransitionKind kind) {
		if (_proj.selectedClip > 0 && _proj.selectedClip < int(_proj.clips.size())) {
			_proj.clips[_proj.selectedClip].fx.transitionIn = kind;
		} else {
			_proj.transition = kind;
			_proj.defaultFx.transitionIn = kind;
			for (int i = 0; i < int(_proj.clips.size()); ++i) {
				_proj.clips[i].fx.transitionIn = kind;
			}
		}
		refreshMonitorFrame();
		updateTimecodes();
		_timeline->update();
	}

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
		tb->setContentsMargins(8, 4, 8, 4);
		tb->setSpacing(5);

		auto *brand = new QLabel(u"◆  xogram Motion"_q, topBar);
		brand->setStyleSheet(u"background:transparent; color:#52a8ff; font-weight:700; font-size:13px; padding-right:4px;"_q);
		tb->addWidget(brand);

		auto addTopBtn = [&](const QString &txt, const QString &tip, Fn<void()> cb) {
			auto *b = new QPushButton(txt, topBar);
			b->setToolTip(tip);
			connect(b, &QPushButton::clicked, this, [=] { cb(); });
			tb->addWidget(b);
		};
		addTopBtn(u"📂 Open"_q, u"Open Project (.xomotion) (Ctrl+O)"_q, [=] { openProjectFile(); });
		addTopBtn(u"💾 Save"_q, u"Save Project (.xomotion) (Ctrl+S)"_q, [=] { saveProjectFile(); });
		addTopBtn(u"+ Video"_q, u"Import video (auto-splits all OBS audio tracks)"_q, [=] { pickAndAddVideos(); });
		addTopBtn(u"+ PiP"_q, u"Add Picture-in-Picture / meme video on V2+"_q, [=] { pickAndAddPipVideo(); });
		addTopBtn(u"+ Sticker"_q, u"Add PNG / meme image overlay on V2+"_q, [=] { pickAndAddOverlay(); });
		addTopBtn(u"+ Audio"_q, u"Add Music / SFX audio track"_q, [=] { pickBgmAudio(); });
		addTopBtn(u"↶"_q, u"Undo (Ctrl+Z)"_q, [=] { undo(); });
		addTopBtn(u"↷"_q, u"Redo (Ctrl+Shift+Z)"_q, [=] { redo(); });

		tb->addStretch(1);

		const QStringList wsNames = { u"Edit"_q, u"Color & FX"_q, u"Captions"_q, u"Audio"_q, u"Seq"_q, u"Export"_q };
		for (int i = 0; i < wsNames.size(); ++i) {
			auto *wbtn = new QPushButton(wsNames[i], topBar);
			wbtn->setObjectName(u"WorkspaceTab"_q);
			wbtn->setCheckable(true);
			connect(wbtn, &QPushButton::clicked, this, [=] { switchWorkspace(i); });
			tb->addWidget(wbtn);
			_wsBtns.push_back(wbtn);
		}

		tb->addStretch(1);

		auto *saveTopBtn = new QPushButton(u"Export…"_q, topBar);
		saveTopBtn->setToolTip(u"Render and save video to disk"_q);
		connect(saveTopBtn, &QPushButton::clicked, this, [=] { runExport(true); });
		tb->addWidget(saveTopBtn);

		auto *exportCta = new QPushButton(_onExport ? u"Render & Send"_q : u"✈ Send"_q, topBar);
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
				refreshMonitorFrame();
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
		auto *l1 = new QLabel(u"PER-CLIP LOOKS"_q, fxPage); l1->setObjectName(u"PanelTitle"_q);
		intRow->addWidget(l1);
		intRow->addStretch(1);
		_leftFxIntVal = new QLabel(u"85%"_q, fxPage); _leftFxIntVal->setObjectName(u"BlueReadout"_q);
		intRow->addWidget(_leftFxIntVal);
		fxLay->addLayout(intRow);
		_leftFxIntSlider = new QSlider(Qt::Horizontal, fxPage);
		_leftFxIntSlider->setRange(0, 100);
		_leftFxIntSlider->setValue(85);
		connect(_leftFxIntSlider, &QSlider::valueChanged, this, [=](int v) {
			_leftFxIntVal->setText(u"%1%"_q.arg(v));
			if (_updatingUi) return;
			activeClipFx().fxIntensity = v;
			syncInspector();
			refreshMonitorFrame();
			_timeline->update();
		});
		fxLay->addWidget(_leftFxIntSlider);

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
				activeClipFx().lookPreset = kind;
				syncInspector();
				refreshMonitorFrame();
				_timeline->update();
			});
			fxGrid->addWidget(btn, i / 2, i % 2);
		}
		fxScroll->setWidget(fxHost);
		fxLay->addWidget(fxScroll, 3);

		auto *leftApplyAllBtn = new QPushButton(u"✦ Apply FX to All Clips"_q, fxPage);
		connect(leftApplyAllBtn, &QPushButton::clicked, this, [=] { applyActiveFxToAllClips(); });
		fxLay->addWidget(leftApplyAllBtn);

		auto *l2 = new QLabel(u"TRANSITION IN (CLIP)"_q, fxPage); l2->setObjectName(u"PanelTitle"_q); fxLay->addWidget(l2);
		auto *trGrid = new QGridLayout();
		trGrid->setSpacing(4);
		for (int i = 0; i <= int(TransitionKind::CircleOpen); ++i) {
			auto *tb2 = new QPushButton(TransitionName(TransitionKind(i)), fxPage);
			connect(tb2, &QPushButton::clicked, this, [=] {
				pushUndo();
				setActiveTransition(TransitionKind(i));
				syncInspector();
			});
			trGrid->addWidget(tb2, i / 2, i % 2);
		}
		fxLay->addLayout(trGrid);
		_leftTabs->addTab(fxPage, u"Effects"_q);

		auto *audPage = new QWidget();
		auto *audLay = new QVBoxLayout(audPage);
		audLay->setContentsMargins(8, 8, 8, 8);
		auto *l3 = new QLabel(u"PER-CLIP VOICE FX"_q, audPage); l3->setObjectName(u"PanelTitle"_q); audLay->addWidget(l3);
		_leftVoiceList = new QListWidget(audPage);
		for (int i = 0; i <= int(AudioPreset::Megaphone); ++i) _leftVoiceList->addItem(AudioPresetName(AudioPreset(i)));
		connect(_leftVoiceList, &QListWidget::currentRowChanged, this, [=](int row) {
			if (!_updatingUi && row >= 0) {
				pushUndo();
				activeClipFx().audioPreset = AudioPreset(row);
				syncInspector();
				refreshMonitorFrame();
				_timeline->update();
			}
		});
		audLay->addWidget(_leftVoiceList, 1);
		auto *audAllBtn = new QPushButton(u"✦ Apply Audio FX to All"_q, audPage);
		connect(audAllBtn, &QPushButton::clicked, this, [=] {
			if (_proj.clips.empty()) return;
			pushUndo();
			const auto ap = activeClipFx().audioPreset;
			_proj.audioPreset = ap;
			_proj.defaultFx.audioPreset = ap;
			for (auto &c : _proj.clips) c.fx.audioPreset = ap;
			syncInspector();
			refreshMonitorFrame();
			_timeline->update();
		});
		audLay->addWidget(audAllBtn);
		_leftTabs->addTab(audPage, u"Audio FX"_q);
		leftLay->addWidget(_leftTabs);

		// CENTER: Program Monitor + Live Stereo VU Meter + Transport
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

		auto *stageRow = new QHBoxLayout();
		stageRow->setContentsMargins(0, 0, 0, 0);
		stageRow->setSpacing(0);
		_monitor = new ProgramMonitor(monCard);
		_vuMeter = new StereoVuMeter(monCard);
		stageRow->addWidget(_monitor, 1);
		stageRow->addWidget(_vuMeter);
		monLay->addLayout(stageRow, 1);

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
		mkTr(u"⏮"_q, u"Start (Home)"_q, [=] { stopPlayback(); _proj.playhead = 0.0; refreshMonitorFrame(); updateTimecodes(); syncInspector(); _timeline->update(); });
		mkTr(u"◀"_q, u"Prev frame (Left)"_q, [=] { stepPlayhead(-(1.0 / std::max(1, _proj.compFps))); });
		_playBtn = mkTr(u"▶"_q, u"Real-time Play/Pause (Space)"_q, [=] { togglePlayback(); }, true);
		mkTr(u"▶|"_q, u"Next frame (Right)"_q, [=] { stepPlayhead(1.0 / std::max(1, _proj.compFps)); });
		mkTr(u"⏭"_q, u"End (End)"_q, [=] { stopPlayback(); _proj.playhead = _proj.totalDuration(); refreshMonitorFrame(); updateTimecodes(); syncInspector(); _timeline->update(); });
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

		// RIGHT: Inspector (Clip / FX / Captions / Audio / Sequence / Export)
		auto *rightCard = new QFrame(upperSplit);
		rightCard->setObjectName(u"PanelCard"_q);
		rightCard->setMinimumWidth(315);
		auto *rightLay = new QVBoxLayout(rightCard);
		rightLay->setContentsMargins(0, 0, 0, 0);
		_rightTabs = new QTabWidget(rightCard);
		buildClipTab();
		buildColorFxTab();
		buildCaptionsTab();
		buildAudioTab();
		buildSequenceTab();
		buildExportTab();
		rightLay->addWidget(_rightTabs);

		upperSplit->setSizes({ 250, 740, 365 });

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
		tbl->setSpacing(4);

		auto *tlTitle = new QLabel(u"TIMELINE  ≡"_q, tlBar); tlTitle->setObjectName(u"PanelTitle"_q); tbl->addWidget(tlTitle);
		tbl->addSpacing(4);

		_selectBtn = new QPushButton(u"⬉ Select (V)"_q, tlBar); _selectBtn->setCheckable(true); _selectBtn->setChecked(true);
		connect(_selectBtn, &QPushButton::clicked, this, [=] { setTool(TimelineTool::Select); }); tbl->addWidget(_selectBtn);
		_razorBtn = new QPushButton(u"✂ Razor (C)"_q, tlBar); _razorBtn->setCheckable(true);
		connect(_razorBtn, &QPushButton::clicked, this, [=] { setTool(TimelineTool::Razor); }); tbl->addWidget(_razorBtn);
		_rateBtn = new QPushButton(u"⏱ Stretch (R)"_q, tlBar); _rateBtn->setCheckable(true);
		connect(_rateBtn, &QPushButton::clicked, this, [=] { setTool(TimelineTool::RateStretch); }); tbl->addWidget(_rateBtn);
		auto *snapToggle = new QPushButton(u"🧲 Snap"_q, tlBar);
		snapToggle->setCheckable(true);
		snapToggle->setChecked(true);
		snapToggle->setToolTip(u"Magnetic snap to playhead, cuts, keyframes & captions (hold Alt to bypass)"_q);
		connect(snapToggle, &QPushButton::toggled, this, [=](bool on) { _timeline->setSnapEnabled(on); });
		tbl->addWidget(snapToggle);

		auto mkTlBtn = [&](const QString &t, const QString &tip, Fn<void()> cb) {
			auto *b = new QPushButton(t, tlBar);
			if (!tip.isEmpty()) b->setToolTip(tip);
			connect(b, &QPushButton::clicked, this, [=] { cb(); });
			tbl->addWidget(b);
		};
		mkTlBtn(u"✂ Split"_q, u"Split active clip at playhead (Ctrl+K / S)"_q, [=] { splitAtPlayhead(); });
		mkTlBtn(u"❄ Freeze"_q, u"Insert 2s Freeze Frame hold at playhead (F)"_q, [=] { freezeFrameAtPlayhead(); });
		mkTlBtn(u"⚑"_q, u"Add timeline marker at playhead (M)"_q, [=] { addMarkerAtPlayhead(); });
		mkTlBtn(u"◀"_q, u"Move selected clip earlier"_q, [=] { reorderSelected(-1); });
		mkTlBtn(u"▶"_q, u"Move selected clip later"_q, [=] { reorderSelected(+1); });
		mkTlBtn(u"Dup"_q, u"Duplicate selected clip"_q, [=] { duplicateSelectedClip(); });
		mkTlBtn(u"🗑"_q, u"Delete selected item (Del)"_q, [=] { deleteSelectedClip(); });
		mkTlBtn(u"+ V"_q, u"Add overlay / PiP video track"_q, [=] {
			pushUndo();
			_proj.extraVideoTracks.push_back({ u"Video %1"_q.arg(_proj.extraVideoTracks.size() + 2), true });
			_timeline->refreshHeight();
		});
		mkTlBtn(u"+ A"_q, u"Add audio track"_q, [=] {
			pushUndo();
			_proj.audioTracks.push_back({ u"Audio %1"_q.arg(_proj.audioTracks.size() + 1), 100, false, false });
			_timeline->refreshHeight();
		});

		tbl->addStretch(1);
		auto *zLbl = new QLabel(u"Zoom"_q, tlBar); zLbl->setObjectName(u"Muted"_q); tbl->addWidget(zLbl);
		_zoomSlider = new QSlider(Qt::Horizontal, tlBar);
		_zoomSlider->setRange(20, 200); _zoomSlider->setValue(60); _zoomSlider->setFixedWidth(95);
		connect(_zoomSlider, &QSlider::valueChanged, this, [=](int v) { _timeline->setZoom(double(v)); });
		tbl->addWidget(_zoomSlider);
		mkTlBtn(u"Fit"_q, u"Fit timeline to window"_q, [=] {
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
			[=] {
				refreshMonitorFrame();
				updateTimecodes();
				if (!_playTimer->isActive()) syncInspector();
			},
			[=] { syncMediaList(); syncInspector(); refreshMonitorFrame(); updateTimecodes(); },
			[=](int idx, double splitSrc) { sliceClipAtSourceTime(idx, splitSrc); },
			[=] { pickBgmAudio(); });
		tlScroll->setWidget(_timeline);
		tlLay->addWidget(tlScroll, 1);

		mainSplit->setSizes({ 530, 280 });
		root->addWidget(mainSplit, 1);

		// Real-time wall-clock synced playback timer + Live Stereo VU Meter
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
					_proj.playhead = 0.0;
					_playStartHead = 0.0;
					_playClock.restart();
					startPreviewAudioFrom(0.0);
					next = 0.0;
				} else {
					next = total;
					stopPlayback();
				}
			}
			_proj.playhead = next;
			if (_playTimer->isActive() && !_previewMeterL.empty()) {
				const int bi = int(std::floor((_proj.playhead - _previewMeterStartSec) / _previewMeterStepSec));
				if (bi >= 0 && bi < int(_previewMeterL.size())) {
					_vuMeter->setLevels(_previewMeterL[bi], _previewMeterR[bi]);
				} else {
					_vuMeter->setLevels(0.0f, 0.0f);
				}
			}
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

		auto *h1 = new QLabel(u"CLIP TIMING, SPEED & PLAYBACK"_q, pg); h1->setObjectName(u"PanelTitle"_q); lay->addWidget(h1);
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
		_fadeInSpin = mkDbl(3, u"Fade In (A/V)"_q, 0.0, 3.0, 0.1, u" s"_q, [=](double v) {
			if (_proj.selectedClip < 0) return;
			_proj.clips[_proj.selectedClip].fadeInSec = std::clamp(v, 0.0, 3.0);
			_timeline->update(); refreshMonitorFrame();
		});
		_fadeOutSpin = mkDbl(4, u"Fade Out (A/V)"_q, 0.0, 3.0, 0.1, u" s"_q, [=](double v) {
			if (_proj.selectedClip < 0) return;
			_proj.clips[_proj.selectedClip].fadeOutSec = std::clamp(v, 0.0, 3.0);
			_timeline->update(); refreshMonitorFrame();
		});
		lay->addLayout(g);

		auto *proRow = new QHBoxLayout();
		_reverseCheck = new QCheckBox(u"⇄ Reverse Clip"_q, pg);
		connect(_reverseCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (_updatingUi || _proj.selectedClip < 0 || _proj.selectedClip >= int(_proj.clips.size())) return;
			pushUndo();
			auto &c = _proj.clips[_proj.selectedClip];
			c.reversed = on;
			const auto spans = ComputeClipSpans(_proj);
			if (_proj.selectedClip < int(spans.size())) {
				const auto &sp = spans[_proj.selectedClip];
				for (auto &ac : _proj.audioClips) {
					if (ac.path == c.path && ac.startSec < sp.end && ac.startSec + ac.outputDuration() > sp.start) {
						ac.reversed = on;
					}
				}
			}
			refreshMonitorFrame();
			_timeline->update();
		});
		proRow->addWidget(_reverseCheck);
		auto *freezeBtn = new QPushButton(u"❄ Freeze Frame"_q, pg);
		freezeBtn->setToolTip(u"Insert a 2.0s still freeze-frame hold at the playhead (F)"_q);
		connect(freezeBtn, &QPushButton::clicked, this, [=] { freezeFrameAtPlayhead(); });
		proRow->addWidget(freezeBtn);
		lay->addLayout(proRow);

		auto *h2 = new QLabel(u"CLIP TRANSFORM, OPACITY & VOLUME"_q, pg); h2->setObjectName(u"PanelTitle"_q); lay->addWidget(h2);
		auto *tg = new QGridLayout();
		auto mkT = [&](int row, const QString &lbl, double lo, double hi, double step, const QString &suf, Fn<void(EvalTransform&, double)> cb) {
			tg->addWidget(new QLabel(lbl, pg), row, 0);
			auto *sp = new QDoubleSpinBox(pg);
			sp->setRange(lo, hi); sp->setSingleStep(step); sp->setDecimals(1); sp->setSuffix(suf);
			connect(sp, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [=](double v) {
				if (!_updatingUi) {
					mutateSelectedClipTransform([=](EvalTransform &tf) { cb(tf, v); });
				}
			});
			tg->addWidget(sp, row, 1);
			return sp;
		};
		_scaleSpin = mkT(0, u"Scale"_q, 10.0, 300.0, 5.0, u"%"_q, [](EvalTransform &tf, double v) { tf.scale = v; });
		_posXSpin = mkT(1, u"Pos X"_q, -100.0, 100.0, 2.0, u"%"_q, [](EvalTransform &tf, double v) { tf.posX = v; });
		_posYSpin = mkT(2, u"Pos Y"_q, -100.0, 100.0, 2.0, u"%"_q, [](EvalTransform &tf, double v) { tf.posY = v; });
		_rotSpin = mkT(3, u"Rotation"_q, -180.0, 180.0, 5.0, u"°"_q, [](EvalTransform &tf, double v) { tf.rotation = v; });
		_opSpin = mkT(4, u"Opacity"_q, 0.0, 100.0, 5.0, u"%"_q, [](EvalTransform &tf, double v) { tf.opacity = v; });
		_volSpin = mkT(5, u"Clip Volume"_q, 0.0, 200.0, 5.0, u"%"_q, [](EvalTransform &tf, double v) { tf.volume = v; });
		lay->addLayout(tg);

		// True Multi-Keyframe Animation Controls (for active Clip OR Overlay!)
		auto *hKf = new QLabel(u"MULTI-KEYFRAME ANIMATION (◆ TIMELINE)"_q, pg); hKf->setObjectName(u"PanelTitle"_q); lay->addWidget(hKf);
		_kfTargetLbl = new QLabel(u"No clip or overlay selected"_q, pg); _kfTargetLbl->setObjectName(u"Muted"_q); lay->addWidget(_kfTargetLbl);
		auto *kfRow1 = new QHBoxLayout();
		_kfAddBtn = new QPushButton(u"+ ◆ Keyframe"_q, pg);
		_kfAddBtn->setToolTip(u"Add or update keyframe at current playhead"_q);
		connect(_kfAddBtn, &QPushButton::clicked, this, [=] { addOrUpdateKeyframeAtPlayhead(); });
		_kfDelBtn = new QPushButton(u"✕ Del KF"_q, pg);
		_kfDelBtn->setToolTip(u"Delete keyframe at/near playhead"_q);
		connect(_kfDelBtn, &QPushButton::clicked, this, [=] { deleteKeyframeAtPlayhead(); });
		kfRow1->addWidget(_kfAddBtn, 2);
		kfRow1->addWidget(_kfDelBtn, 1);
		lay->addLayout(kfRow1);

		auto *kfRow2 = new QHBoxLayout();
		_kfPrevBtn = new QPushButton(u"◀ Prev KF"_q, pg);
		connect(_kfPrevBtn, &QPushButton::clicked, this, [=] { jumpKeyframe(-1); });
		_kfNextBtn = new QPushButton(u"Next KF ▶"_q, pg);
		connect(_kfNextBtn, &QPushButton::clicked, this, [=] { jumpKeyframe(+1); });
		kfRow2->addWidget(_kfPrevBtn);
		kfRow2->addWidget(_kfNextBtn);
		lay->addLayout(kfRow2);

		auto *kfIntRow = new QHBoxLayout();
		kfIntRow->addWidget(new QLabel(u"Interpolation"_q, pg));
		_kfInterpCombo = new QComboBox(pg);
		_kfInterpCombo->addItems({ u"Linear"_q, u"Easy Ease"_q, u"Hold"_q });
		_kfInterpCombo->setCurrentIndex(1);
		connect(_kfInterpCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (!_updatingUi) setKeyframeInterpAtPlayhead(idx);
		});
		kfIntRow->addWidget(_kfInterpCombo, 1);
		lay->addLayout(kfIntRow);

		// V2+ Overlay (Sticker / PNG / PiP) + Chroma Key + Blend Modes Inspector
		auto *hOv = new QLabel(u"V2+ OVERLAY / PiP COMPOSITING"_q, pg); hOv->setObjectName(u"PanelTitle"_q); lay->addWidget(hOv);
		_ovInfoLbl = new QLabel(u"Click + PiP / + Sticker or select on V2+ track"_q, pg); _ovInfoLbl->setObjectName(u"Muted"_q); lay->addWidget(_ovInfoLbl);
		auto *og = new QGridLayout();
		auto mkOv = [&](int row, const QString &lbl, double lo, double hi, double step, const QString &suf, Fn<void(EvalTransform&, double)> cb) {
			og->addWidget(new QLabel(lbl, pg), row, 0);
			auto *sp = new QDoubleSpinBox(pg);
			sp->setRange(lo, hi); sp->setSingleStep(step); sp->setDecimals(1); sp->setSuffix(suf);
			connect(sp, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [=](double v) {
				if (!_updatingUi) {
					mutateSelectedOverlayTransform([=](EvalTransform &tf) { cb(tf, v); });
				}
			});
			og->addWidget(sp, row, 1);
			return sp;
		};
		_ovScaleSpin = mkOv(0, u"Ov Scale"_q, 5.0, 250.0, 5.0, u"%"_q, [](EvalTransform &tf, double v) { tf.scale = v; });
		_ovPosXSpin = mkOv(1, u"Ov Pos X"_q, -100.0, 100.0, 2.0, u"%"_q, [](EvalTransform &tf, double v) { tf.posX = v; });
		_ovPosYSpin = mkOv(2, u"Ov Pos Y"_q, -100.0, 100.0, 2.0, u"%"_q, [](EvalTransform &tf, double v) { tf.posY = v; });
		_ovRotSpin = mkOv(3, u"Ov Rotate"_q, -180.0, 180.0, 5.0, u"°"_q, [](EvalTransform &tf, double v) { tf.rotation = v; });
		_ovOpSpin = mkOv(4, u"Ov Opacity"_q, 0.0, 100.0, 5.0, u"%"_q, [](EvalTransform &tf, double v) { tf.opacity = v; });
		lay->addLayout(og);

		auto *blendRow = new QHBoxLayout();
		blendRow->addWidget(new QLabel(u"Blend Mode"_q, pg));
		_ovBlendCombo = new QComboBox(pg);
		for (int i = 0; i <= 4; ++i) _ovBlendCombo->addItem(BlendModeName(i));
		connect(_ovBlendCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (!_updatingUi && _proj.selectedOverlay >= 0 && _proj.selectedOverlay < int(_proj.overlays.size())) {
				_proj.overlays[_proj.selectedOverlay].blendMode = idx;
				refreshMonitorFrame();
				_timeline->update();
			}
		});
		blendRow->addWidget(_ovBlendCombo, 1);
		lay->addLayout(blendRow);

		_ovChromaCheck = new QCheckBox(u"Chroma Key (Green / Blue Screen)"_q, pg);
		connect(_ovChromaCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (!_updatingUi && _proj.selectedOverlay >= 0 && _proj.selectedOverlay < int(_proj.overlays.size())) {
				_proj.overlays[_proj.selectedOverlay].chromaKey = on;
				refreshMonitorFrame();
				_timeline->update();
			}
		});
		lay->addWidget(_ovChromaCheck);

		auto *ckColRow = new QHBoxLayout();
		_ovChromaColorBtn = new QPushButton(u"Key Color"_q, pg);
		connect(_ovChromaColorBtn, &QPushButton::clicked, this, [=] {
			if (_proj.selectedOverlay < 0 || _proj.selectedOverlay >= int(_proj.overlays.size())) return;
			auto &ov = _proj.overlays[_proj.selectedOverlay];
			const QColor chosen = QColorDialog::getColor(ov.chromaColor, this, u"Pick Chroma Key Color"_q);
			if (chosen.isValid()) {
				pushUndo();
				ov.chromaColor = chosen;
				ov.chromaKey = true;
				syncInspector();
				refreshMonitorFrame();
				_timeline->update();
			}
		});
		auto *ckGreenBtn = new QPushButton(u"Green"_q, pg);
		connect(ckGreenBtn, &QPushButton::clicked, this, [=] {
			if (_proj.selectedOverlay < 0 || _proj.selectedOverlay >= int(_proj.overlays.size())) return;
			pushUndo();
			auto &ov = _proj.overlays[_proj.selectedOverlay];
			ov.chromaColor = QColor(0x00, 0xd8, 0x28);
			ov.chromaKey = true;
			syncInspector(); refreshMonitorFrame(); _timeline->update();
		});
		auto *ckBlueBtn = new QPushButton(u"Blue"_q, pg);
		connect(ckBlueBtn, &QPushButton::clicked, this, [=] {
			if (_proj.selectedOverlay < 0 || _proj.selectedOverlay >= int(_proj.overlays.size())) return;
			pushUndo();
			auto &ov = _proj.overlays[_proj.selectedOverlay];
			ov.chromaColor = QColor(0x14, 0x48, 0xe8);
			ov.chromaKey = true;
			syncInspector(); refreshMonitorFrame(); _timeline->update();
		});
		ckColRow->addWidget(_ovChromaColorBtn, 2);
		ckColRow->addWidget(ckGreenBtn, 1);
		ckColRow->addWidget(ckBlueBtn, 1);
		lay->addLayout(ckColRow);

		auto addOvSl = [&](const QString &lbl, int lo, int hi, QLabel *&valOut, Fn<void(int)> cb) {
			auto *r = new QHBoxLayout();
			r->addWidget(new QLabel(lbl, pg));
			valOut = new QLabel(u"0"_q, pg); valOut->setObjectName(u"BlueReadout"_q);
			r->addStretch(1); r->addWidget(valOut);
			lay->addLayout(r);
			auto *sl = new QSlider(Qt::Horizontal, pg);
			sl->setRange(lo, hi);
			connect(sl, &QSlider::valueChanged, this, [=](int v) {
				valOut->setText(QString::number(v));
				if (!_updatingUi && _proj.selectedOverlay >= 0 && _proj.selectedOverlay < int(_proj.overlays.size())) {
					cb(v);
					refreshMonitorFrame();
				}
			});
			lay->addWidget(sl);
			return sl;
		};
		_ovChromaTolSlider = addOvSl(u"Key Tolerance"_q, 5, 100, _ovChromaTolLbl, [=](int v) {
			_proj.overlays[_proj.selectedOverlay].chromaTolerance = v;
		});
		_ovChromaSpillSlider = addOvSl(u"Spill Suppression"_q, 0, 100, _ovChromaSpillLbl, [=](int v) {
			_proj.overlays[_proj.selectedOverlay].chromaSpill = v;
		});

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

		auto *h3 = new QLabel(u"TRANSITION IN & QUICK TITLE"_q, pg); h3->setObjectName(u"PanelTitle"_q); lay->addWidget(h3);
		_transCombo = new QComboBox(pg);
		for (int i = 0; i <= int(TransitionKind::CircleOpen); ++i) _transCombo->addItem(TransitionName(TransitionKind(i)));
		connect(_transCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (!_updatingUi) setActiveTransition(TransitionKind(idx));
		});
		lay->addWidget(_transCombo);

		_titleEdit = new QLineEdit(pg); _titleEdit->setPlaceholderText(u"Persistent global watermark / title…"_q);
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
		lay->setContentsMargins(10, 10, 10, 10); lay->setSpacing(6);

		auto *h0 = new QLabel(u"PER-CLIP LOOK & COLOR GRADING"_q, pg); h0->setObjectName(u"PanelTitle"_q); lay->addWidget(h0);
		_fxTargetLbl = new QLabel(u"Editing: Default FX"_q, pg); _fxTargetLbl->setObjectName(u"BlueReadout"_q); lay->addWidget(_fxTargetLbl);

		_lookCombo = new QComboBox(pg);
		for (int i = 0; i <= int(LookPreset::Invert); ++i) _lookCombo->addItem(LookName(LookPreset(i)));
		connect(_lookCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (!_updatingUi) {
				activeClipFx().lookPreset = LookPreset(idx);
				refreshMonitorFrame();
				_timeline->update();
			}
		});
		lay->addWidget(_lookCombo);

		auto addFxSlider = [&](const QString &name, int lo, int hi, bool showPlus, const QString &suf, QLabel *&valLbl, Fn<void(ClipFx&, int)> setter) {
			auto *row = new QHBoxLayout();
			row->addWidget(new QLabel(name, pg));
			valLbl = new QLabel(u"0"_q + suf, pg); valLbl->setObjectName(u"BlueReadout"_q);
			row->addStretch(1); row->addWidget(valLbl);
			lay->addLayout(row);
			auto *sl = new QSlider(Qt::Horizontal, pg); sl->setRange(lo, hi); sl->setValue(0);
			connect(sl, &QSlider::valueChanged, this, [=](int v) {
				valLbl->setText((showPlus && v > 0 ? u"+%1"_q.arg(v) : QString::number(v)) + suf);
				if (!_updatingUi) {
					setter(activeClipFx(), v);
					refreshMonitorFrame();
					_timeline->update();
				}
			});
			lay->addWidget(sl);
			return sl;
		};

		_fxIntSlider = addFxSlider(u"Look Intensity"_q, 0, 100, false, u"%"_q, _fxIntLbl, [](ClipFx &fx, int v) { fx.fxIntensity = v; });

		_posterizeCombo = new QComboBox(pg);
		_posterizeCombo->addItems({ u"Posterize: Sequence FPS"_q, u"Posterize: 15 FPS (Anime)"_q, u"Posterize: 12 FPS (Spider-Verse)"_q, u"Posterize: 8 FPS"_q, u"Posterize: 6 FPS"_q });
		connect(_posterizeCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (_updatingUi) return;
			static constexpr int kFps[] = { 0, 15, 12, 8, 6 };
			activeClipFx().posterizeFps = kFps[std::clamp(idx, 0, 4)];
			refreshMonitorFrame(); _timeline->update();
		});
		lay->addWidget(_posterizeCombo);

		auto *h2 = new QLabel(u"COLOR WHEELS / GRADING"_q, pg); h2->setObjectName(u"PanelTitle"_q); lay->addWidget(h2);
		_brightSlider = addFxSlider(u"Brightness"_q, -50, 50, true, QString(), _brightLbl, [](ClipFx &fx, int v) { fx.brightness = v; });
		_contrastSlider = addFxSlider(u"Contrast"_q, -50, 50, true, QString(), _contrastLbl, [](ClipFx &fx, int v) { fx.contrast = v; });
		_satSlider = addFxSlider(u"Saturation"_q, -100, 100, true, QString(), _satLbl, [](ClipFx &fx, int v) { fx.saturation = v; });
		_tempSlider = addFxSlider(u"Temperature"_q, -50, 50, true, QString(), _tempLbl, [](ClipFx &fx, int v) { fx.temperature = v; });

		auto *h3 = new QLabel(u"EFFECTCRAFT STACKABLE FX"_q, pg); h3->setObjectName(u"PanelTitle"_q); lay->addWidget(h3);
		_shakeAmpSlider = addFxSlider(u"Camera Shake Amp"_q, 0, 100, false, u"%"_q, _shakeAmpLbl, [](ClipFx &fx, int v) { fx.shakeAmp = v; });
		_shakeFreqSlider = addFxSlider(u"Camera Shake Freq"_q, 10, 100, false, u"%"_q, _shakeFreqLbl, [](ClipFx &fx, int v) { fx.shakeFreq = v; });
		_strobeSlider = addFxSlider(u"Strobe Flicker"_q, 0, 100, false, u"%"_q, _strobeLbl, [](ClipFx &fx, int v) { fx.strobeFlicker = v; });
		_glowSlider = addFxSlider(u"Deep Glow / Bloom"_q, 0, 100, false, u"%"_q, _glowLbl, [](ClipFx &fx, int v) { fx.deepGlow = v; });
		_halftoneSlider = addFxSlider(u"Halftone Dots"_q, 0, 100, false, u"%"_q, _halftoneLbl, [](ClipFx &fx, int v) { fx.halftoneDots = v; });
		_mosaicSlider = addFxSlider(u"Pixel Art / Mosaic"_q, 0, 100, false, u"%"_q, _mosaicLbl, [](ClipFx &fx, int v) { fx.pixelMosaic = v; });
		_rgbSlider = addFxSlider(u"Chromatic RGB Split"_q, 0, 100, false, u"%"_q, _rgbLbl, [](ClipFx &fx, int v) { fx.chromaticRgb = v; });
		_grainSlider = addFxSlider(u"35mm Film Grain"_q, 0, 100, false, u"%"_q, _grainLbl, [](ClipFx &fx, int v) { fx.filmGrain = v; });
		_vigSlider = addFxSlider(u"Cinema Vignette"_q, 0, 100, false, u"%"_q, _vigLbl, [](ClipFx &fx, int v) { fx.vignette = v; });

		auto *btnRow = new QHBoxLayout();
		auto *applyAll = new QPushButton(u"✦ Apply FX to All Clips"_q, pg);
		applyAll->setObjectName(u"AccentBtn"_q);
		connect(applyAll, &QPushButton::clicked, this, [=] { applyActiveFxToAllClips(); });
		auto *rst = new QPushButton(u"Reset Clip FX"_q, pg);
		connect(rst, &QPushButton::clicked, this, [=] {
			pushUndo();
			const auto keepTrans = activeClipFx().transitionIn;
			activeClipFx() = ClipFx{};
			activeClipFx().transitionIn = keepTrans;
			syncInspector(); refreshMonitorFrame(); _timeline->update();
		});
		btnRow->addWidget(applyAll, 2);
		btnRow->addWidget(rst, 1);
		lay->addLayout(btnRow);

		lay->addStretch(1);
		sc->setWidget(pg);
		_rightTabs->addTab(sc, u"FX"_q);
	}

	void buildCaptionsTab() {
		auto *sc = new QScrollArea(); sc->setWidgetResizable(true);
		auto *pg = new QWidget(); auto *lay = new QVBoxLayout(pg);
		lay->setContentsMargins(10, 10, 10, 10); lay->setSpacing(7);

		auto *h1 = new QLabel(u"TIMED CAPTIONS & AUTO-SUBTITLES"_q, pg); h1->setObjectName(u"PanelTitle"_q); lay->addWidget(h1);

		auto *topActions = new QHBoxLayout();
		auto *addCapBtn = new QPushButton(u"+ Add Caption at Playhead"_q, pg);
		connect(addCapBtn, &QPushButton::clicked, this, [=] { addCaptionAtPlayhead(); });
		topActions->addWidget(addCapBtn);
		lay->addLayout(topActions);

		_whisperBtn = new QPushButton(u"🎙 Auto-Subtitles (Whisper)"_q, pg);
		_whisperBtn->setObjectName(u"AccentBtn"_q);
		_whisperBtn->setToolTip(u"Extract project audio to WAV and transcribe timed captions offline via built-in Whisper"_q);
		connect(_whisperBtn, &QPushButton::clicked, this, [=] { runAutoSubtitlesWhisper(); });
		lay->addWidget(_whisperBtn);

		_whisperStatusLbl = new QLabel(
			Xogram::LocalWhisper::IsModelInstalled()
				? u"Whisper ready (%1)"_q.arg(Xogram::LocalWhisper::BackendLabel())
				: u"Offline Whisper model not downloaded yet (Settings → Voice)"_q,
			pg);
		_whisperStatusLbl->setObjectName(u"Muted"_q);
		_whisperStatusLbl->setWordWrap(true);
		lay->addWidget(_whisperStatusLbl);

		_captionList = new QListWidget(pg);
		_captionList->setMaximumHeight(135);
		connect(_captionList, &QListWidget::currentRowChanged, this, [=](int row) {
			if (_updatingUi) return;
			if (row >= 0 && row < int(_proj.captions.size())) {
				_proj.selectedCaption = row;
				_proj.playhead = std::clamp(_proj.captions[row].startSec + 0.05, 0.0, std::max(0.0, _proj.totalDuration()));
				syncInspector();
				refreshMonitorFrame();
				updateTimecodes();
				_timeline->update();
			}
		});
		lay->addWidget(_captionList);

		auto *h2 = new QLabel(u"SELECTED CAPTION STYLE"_q, pg); h2->setObjectName(u"PanelTitle"_q); lay->addWidget(h2);
		_capTextEdit = new QLineEdit(pg);
		_capTextEdit->setPlaceholderText(u"Caption text…"_q);
		connect(_capTextEdit, &QLineEdit::textChanged, this, [=](const QString &txt) {
			if (_updatingUi || _proj.selectedCaption < 0 || _proj.selectedCaption >= int(_proj.captions.size())) return;
			_proj.captions[_proj.selectedCaption].text = txt;
			syncCaptionListOnly();
			refreshMonitorFrame();
			_timeline->update();
		});
		lay->addWidget(_capTextEdit);

		auto *cg = new QGridLayout();
		cg->addWidget(new QLabel(u"Start"_q, pg), 0, 0);
		_capStartSpin = new QDoubleSpinBox(pg);
		_capStartSpin->setRange(0.0, 3600.0); _capStartSpin->setSingleStep(0.1); _capStartSpin->setDecimals(2); _capStartSpin->setSuffix(u" s"_q);
		connect(_capStartSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [=](double v) {
			if (_updatingUi || _proj.selectedCaption < 0 || _proj.selectedCaption >= int(_proj.captions.size())) return;
			auto &cap = _proj.captions[_proj.selectedCaption];
			cap.startSec = std::clamp(v, 0.0, std::max(0.0, cap.endSec - 0.2));
			syncCaptionListOnly(); refreshMonitorFrame(); updateTimecodes(); _timeline->update();
		});
		cg->addWidget(_capStartSpin, 0, 1);

		cg->addWidget(new QLabel(u"End"_q, pg), 1, 0);
		_capEndSpin = new QDoubleSpinBox(pg);
		_capEndSpin->setRange(0.2, 3600.0); _capEndSpin->setSingleStep(0.1); _capEndSpin->setDecimals(2); _capEndSpin->setSuffix(u" s"_q);
		connect(_capEndSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [=](double v) {
			if (_updatingUi || _proj.selectedCaption < 0 || _proj.selectedCaption >= int(_proj.captions.size())) return;
			auto &cap = _proj.captions[_proj.selectedCaption];
			cap.endSec = std::max(cap.startSec + 0.2, v);
			syncCaptionListOnly(); refreshMonitorFrame(); updateTimecodes(); _timeline->update();
		});
		cg->addWidget(_capEndSpin, 1, 1);

		cg->addWidget(new QLabel(u"Animation Style"_q, pg), 2, 0);
		_capStyleCombo = new QComboBox(pg);
		for (int i = 0; i <= 3; ++i) _capStyleCombo->addItem(CaptionStyleName(i));
		connect(_capStyleCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (_updatingUi || _proj.selectedCaption < 0 || _proj.selectedCaption >= int(_proj.captions.size())) return;
			_proj.captions[_proj.selectedCaption].style = idx;
			refreshMonitorFrame(); _timeline->update();
		});
		cg->addWidget(_capStyleCombo, 2, 1);

		cg->addWidget(new QLabel(u"Font Size"_q, pg), 3, 0);
		_capSizeSpin = new QSpinBox(pg);
		_capSizeSpin->setRange(14, 120); _capSizeSpin->setSingleStep(2); _capSizeSpin->setSuffix(u" px"_q);
		connect(_capSizeSpin, qOverload<int>(&QSpinBox::valueChanged), this, [=](int v) {
			if (_updatingUi || _proj.selectedCaption < 0 || _proj.selectedCaption >= int(_proj.captions.size())) return;
			_proj.captions[_proj.selectedCaption].fontSize = v;
			refreshMonitorFrame();
		});
		cg->addWidget(_capSizeSpin, 3, 1);
		lay->addLayout(cg);

		auto *yRow = new QHBoxLayout();
		yRow->addWidget(new QLabel(u"Vertical Position (Y)"_q, pg));
		_capYPosLbl = new QLabel(u"84%"_q, pg); _capYPosLbl->setObjectName(u"BlueReadout"_q);
		yRow->addStretch(1); yRow->addWidget(_capYPosLbl);
		lay->addLayout(yRow);
		_capYPosSlider = new QSlider(Qt::Horizontal, pg);
		_capYPosSlider->setRange(8, 94);
		_capYPosSlider->setValue(84);
		connect(_capYPosSlider, &QSlider::valueChanged, this, [=](int v) {
			_capYPosLbl->setText(u"%1%"_q.arg(v));
			if (_updatingUi || _proj.selectedCaption < 0 || _proj.selectedCaption >= int(_proj.captions.size())) return;
			_proj.captions[_proj.selectedCaption].yPos = double(v) / 100.0;
			refreshMonitorFrame();
		});
		lay->addWidget(_capYPosSlider);

		auto *colRow = new QHBoxLayout();
		_capColorBtn = new QPushButton(u"Text Color"_q, pg);
		connect(_capColorBtn, &QPushButton::clicked, this, [=] {
			if (_proj.selectedCaption < 0 || _proj.selectedCaption >= int(_proj.captions.size())) return;
			auto &cap = _proj.captions[_proj.selectedCaption];
			const QColor chosen = QColorDialog::getColor(cap.color, this, u"Pick Caption Color"_q);
			if (chosen.isValid()) {
				pushUndo();
				cap.color = chosen;
				syncInspector();
				refreshMonitorFrame();
			}
		});
		colRow->addWidget(_capColorBtn, 2);
		static const std::array<QColor, 5> kSwatches = {
			QColor(0xff, 0xff, 0xff), QColor(0xff, 0xe8, 0x3b),
			QColor(0x00, 0xe5, 0xff), QColor(0xff, 0x4d, 0xb8), QColor(0x52, 0xff, 0x6b),
		};
		for (const auto &sw : kSwatches) {
			auto *sb = new QPushButton(pg);
			sb->setFixedSize(22, 22);
			sb->setStyleSheet(u"QPushButton { background-color:%1; border:1px solid #484854; border-radius:4px; padding:0; }"_q.arg(sw.name()));
			connect(sb, &QPushButton::clicked, this, [=, col = sw] {
				if (_proj.selectedCaption < 0 || _proj.selectedCaption >= int(_proj.captions.size())) return;
				pushUndo();
				_proj.captions[_proj.selectedCaption].color = col;
				syncInspector();
				refreshMonitorFrame();
			});
			colRow->addWidget(sb);
		}
		lay->addLayout(colRow);

		auto *delRow = new QHBoxLayout();
		auto *delCapBtn = new QPushButton(u"🗑 Delete Caption"_q, pg);
		connect(delCapBtn, &QPushButton::clicked, this, [=] {
			if (_proj.selectedCaption >= 0 && _proj.selectedCaption < int(_proj.captions.size())) {
				pushUndo();
				_proj.captions.erase(_proj.captions.begin() + _proj.selectedCaption);
				_proj.selectedCaption = _proj.captions.empty() ? -1 : std::min(_proj.selectedCaption, int(_proj.captions.size()) - 1);
				syncAllUi();
			}
		});
		auto *clrCapBtn = new QPushButton(u"Clear All"_q, pg);
		connect(clrCapBtn, &QPushButton::clicked, this, [=] {
			if (_proj.captions.empty()) return;
			pushUndo();
			_proj.captions.clear();
			_proj.selectedCaption = -1;
			syncAllUi();
		});
		delRow->addWidget(delCapBtn, 2);
		delRow->addWidget(clrCapBtn, 1);
		lay->addLayout(delRow);

		lay->addStretch(1);
		sc->setWidget(pg);
		_rightTabs->addTab(sc, u"Captions"_q);
	}

	void buildAudioTab() {
		auto *sc = new QScrollArea(); sc->setWidgetResizable(true);
		auto *pg = new QWidget(); auto *lay = new QVBoxLayout(pg);
		lay->setContentsMargins(10, 10, 10, 10); lay->setSpacing(8);

		auto *h1 = new QLabel(u"PER-CLIP AUDIO & MEME VOICE"_q, pg); h1->setObjectName(u"PanelTitle"_q); lay->addWidget(h1);
		_voiceCombo = new QComboBox(pg);
		for (int i = 0; i <= int(AudioPreset::Megaphone); ++i) _voiceCombo->addItem(AudioPresetName(AudioPreset(i)));
		connect(_voiceCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (!_updatingUi) {
				activeClipFx().audioPreset = AudioPreset(idx);
				syncInspector();
				refreshMonitorFrame();
				_timeline->update();
			}
		});
		lay->addWidget(_voiceCombo);

		auto *vRow = new QHBoxLayout();
		vRow->addWidget(new QLabel(u"Master Clip Volume"_q, pg));
		_origVolLbl = new QLabel(u"100%"_q, pg); _origVolLbl->setObjectName(u"BlueReadout"_q);
		vRow->addStretch(1); vRow->addWidget(_origVolLbl); lay->addLayout(vRow);
		_origVolSlider = new QSlider(Qt::Horizontal, pg); _origVolSlider->setRange(0, 200); _origVolSlider->setValue(100);
		connect(_origVolSlider, &QSlider::valueChanged, this, [=](int v) { _proj.origVolumePct = v; _origVolLbl->setText(u"%1%"_q.arg(v)); });
		lay->addWidget(_origVolSlider);

		_muteClipCheck = new QCheckBox(u"Mute All Clip Audio"_q, pg);
		connect(_muteClipCheck, &QCheckBox::toggled, this, [=](bool on) { if (!_updatingUi) { _proj.muteClipAudio = on; _timeline->update(); } });
		lay->addWidget(_muteClipCheck);

		auto *h2 = new QLabel(u"BGM / MUSIC TRACK"_q, pg); h2->setObjectName(u"PanelTitle"_q); lay->addWidget(h2);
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
		connect(_cancelExportBtn, &QPushButton::clicked, this, [=] { if (_cancelExport) _cancelExport->store(true); });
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
		if (idx == 0 || idx == 2) _leftTabs->setCurrentIndex(0);
		else if (idx == 1) _leftTabs->setCurrentIndex(1);
		else if (idx == 3) _leftTabs->setCurrentIndex(2);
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
		if (_proj.clips.empty()) {
			c.fx = _proj.defaultFx;
		} else {
			c.fx.transitionIn = _proj.transition;
		}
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

	// ---- Multi-Keyframe Animation Helpers (Clips & V2+ Overlays) ----

	bool selectedClipSpan(double &startOut, double &durOut) const {
		if (_proj.selectedClip < 0 || _proj.selectedClip >= int(_proj.clips.size())) return false;
		const auto spans = ComputeClipSpans(_proj);
		if (_proj.selectedClip >= int(spans.size())) return false;
		startOut = spans[_proj.selectedClip].start;
		durOut = spans[_proj.selectedClip].end - spans[_proj.selectedClip].start;
		return true;
	}

	void mutateSelectedClipTransform(Fn<void(EvalTransform&)> mutate) {
		if (_proj.selectedClip < 0 || _proj.selectedClip >= int(_proj.clips.size())) return;
		auto &c = _proj.clips[_proj.selectedClip];
		if (!c.keyframes.empty()) {
			double st = 0.0, dur = c.outputDuration();
			selectedClipSpan(st, dur);
			const double localT = std::clamp(_proj.playhead - st, 0.0, dur);
			int nearIdx = -1;
			for (int i = 0; i < int(c.keyframes.size()); ++i) {
				if (std::abs(c.keyframes[i].timeSec - localT) < 0.045) {
					nearIdx = i;
					break;
				}
			}
			if (nearIdx >= 0) {
				auto &kf = c.keyframes[nearIdx];
				EvalTransform tf{ kf.posX, kf.posY, kf.scale, kf.rotation, kf.opacity, kf.volume };
				mutate(tf);
				kf.posX = tf.posX; kf.posY = tf.posY; kf.scale = tf.scale;
				kf.rotation = tf.rotation; kf.opacity = tf.opacity; kf.volume = tf.volume;
			} else {
				EvalTransform tf = EvaluateClipTransform(c, localT);
				mutate(tf);
				Keyframe kf;
				kf.timeSec = localT;
				kf.posX = tf.posX; kf.posY = tf.posY; kf.scale = tf.scale;
				kf.rotation = tf.rotation; kf.opacity = tf.opacity; kf.volume = tf.volume;
				kf.interp = _kfInterpCombo ? _kfInterpCombo->currentIndex() : 1;
				c.keyframes.push_back(kf);
				std::sort(c.keyframes.begin(), c.keyframes.end(), [](const Keyframe &a, const Keyframe &b) {
					return a.timeSec < b.timeSec;
				});
			}
		} else {
			EvalTransform tf{ c.posX, c.posY, c.scalePct, c.rotateDeg, c.opacityPct, c.volumePct };
			mutate(tf);
			c.posX = tf.posX; c.posY = tf.posY; c.scalePct = tf.scale;
			c.rotateDeg = tf.rotation; c.opacityPct = tf.opacity; c.volumePct = tf.volume;
		}
		refreshMonitorFrame();
		_timeline->update();
	}

	void mutateSelectedOverlayTransform(Fn<void(EvalTransform&)> mutate) {
		if (_proj.selectedOverlay < 0 || _proj.selectedOverlay >= int(_proj.overlays.size())) return;
		auto &ov = _proj.overlays[_proj.selectedOverlay];
		if (!ov.keyframes.empty()) {
			const double localT = std::clamp(_proj.playhead - ov.startSec, 0.0, ov.durationSec);
			int nearIdx = -1;
			for (int i = 0; i < int(ov.keyframes.size()); ++i) {
				if (std::abs(ov.keyframes[i].timeSec - localT) < 0.045) {
					nearIdx = i;
					break;
				}
			}
			if (nearIdx >= 0) {
				auto &kf = ov.keyframes[nearIdx];
				EvalTransform tf{ kf.posX, kf.posY, kf.scale, kf.rotation, kf.opacity, 100.0 };
				mutate(tf);
				kf.posX = tf.posX; kf.posY = tf.posY; kf.scale = tf.scale;
				kf.rotation = tf.rotation; kf.opacity = tf.opacity;
			} else {
				EvalTransform tf = EvaluateOverlayTransform(ov, localT);
				mutate(tf);
				Keyframe kf;
				kf.timeSec = localT;
				kf.posX = tf.posX; kf.posY = tf.posY; kf.scale = tf.scale;
				kf.rotation = tf.rotation; kf.opacity = tf.opacity; kf.volume = 100.0;
				kf.interp = _kfInterpCombo ? _kfInterpCombo->currentIndex() : 1;
				ov.keyframes.push_back(kf);
				std::sort(ov.keyframes.begin(), ov.keyframes.end(), [](const Keyframe &a, const Keyframe &b) {
					return a.timeSec < b.timeSec;
				});
			}
		} else {
			EvalTransform tf{ ov.posX, ov.posY, ov.scalePct, ov.rotateDeg, ov.opacityPct, 100.0 };
			mutate(tf);
			ov.posX = tf.posX; ov.posY = tf.posY; ov.scalePct = tf.scale;
			ov.rotateDeg = tf.rotation; ov.opacityPct = tf.opacity;
		}
		refreshMonitorFrame();
		_timeline->update();
	}

	void addOrUpdateKeyframeAtPlayhead() {
		const int interp = _kfInterpCombo ? _kfInterpCombo->currentIndex() : 1;
		if (_proj.selectedOverlay >= 0 && _proj.selectedOverlay < int(_proj.overlays.size())) {
			pushUndo();
			auto &ov = _proj.overlays[_proj.selectedOverlay];
			const double localT = std::clamp(_proj.playhead - ov.startSec, 0.0, ov.durationSec);
			Keyframe kf;
			kf.timeSec = localT;
			kf.scale = _ovScaleSpin->value();
			kf.posX = _ovPosXSpin->value();
			kf.posY = _ovPosYSpin->value();
			kf.rotation = _ovRotSpin->value();
			kf.opacity = _ovOpSpin->value();
			kf.volume = 100.0;
			kf.interp = interp;
			bool updated = false;
			for (auto &ex : ov.keyframes) {
				if (std::abs(ex.timeSec - localT) < 0.045) {
					ex = kf;
					updated = true;
					break;
				}
			}
			if (!updated) {
				ov.keyframes.push_back(kf);
				std::sort(ov.keyframes.begin(), ov.keyframes.end(), [](const Keyframe &a, const Keyframe &b) {
					return a.timeSec < b.timeSec;
				});
			}
			syncInspector(); refreshMonitorFrame(); _timeline->update();
			return;
		}
		if (_proj.selectedClip >= 0 && _proj.selectedClip < int(_proj.clips.size())) {
			pushUndo();
			auto &c = _proj.clips[_proj.selectedClip];
			double st = 0.0, dur = c.outputDuration();
			selectedClipSpan(st, dur);
			const double localT = std::clamp(_proj.playhead - st, 0.0, dur);
			Keyframe kf;
			kf.timeSec = localT;
			kf.scale = _scaleSpin->value();
			kf.posX = _posXSpin->value();
			kf.posY = _posYSpin->value();
			kf.rotation = _rotSpin->value();
			kf.opacity = _opSpin->value();
			kf.volume = _volSpin->value();
			kf.interp = interp;
			bool updated = false;
			for (auto &ex : c.keyframes) {
				if (std::abs(ex.timeSec - localT) < 0.045) {
					ex = kf;
					updated = true;
					break;
				}
			}
			if (!updated) {
				c.keyframes.push_back(kf);
				std::sort(c.keyframes.begin(), c.keyframes.end(), [](const Keyframe &a, const Keyframe &b) {
					return a.timeSec < b.timeSec;
				});
			}
			syncInspector(); refreshMonitorFrame(); _timeline->update();
		}
	}

	void deleteKeyframeAtPlayhead() {
		auto findNear = [](const std::vector<Keyframe> &kfs, double localT) -> int {
			int best = -1;
			double bestD = 0.25;
			for (int i = 0; i < int(kfs.size()); ++i) {
				const double d = std::abs(kfs[i].timeSec - localT);
				if (d < bestD) { bestD = d; best = i; }
			}
			return best;
		};
		if (_proj.selectedOverlay >= 0 && _proj.selectedOverlay < int(_proj.overlays.size())) {
			auto &ov = _proj.overlays[_proj.selectedOverlay];
			const int idx = findNear(ov.keyframes, _proj.playhead - ov.startSec);
			if (idx >= 0) {
				pushUndo();
				auto &ov2 = _proj.overlays[_proj.selectedOverlay];
				ov2.keyframes.erase(ov2.keyframes.begin() + idx);
				syncInspector(); refreshMonitorFrame(); _timeline->update();
			}
			return;
		}
		if (_proj.selectedClip >= 0 && _proj.selectedClip < int(_proj.clips.size())) {
			double st = 0.0, dur = 0.0;
			if (!selectedClipSpan(st, dur)) return;
			const int idx = findNear(_proj.clips[_proj.selectedClip].keyframes, _proj.playhead - st);
			if (idx >= 0) {
				pushUndo();
				auto &c2 = _proj.clips[_proj.selectedClip];
				c2.keyframes.erase(c2.keyframes.begin() + idx);
				syncInspector(); refreshMonitorFrame(); _timeline->update();
			}
		}
	}

	void jumpKeyframe(int dir) {
		auto jumpIn = [&](const std::vector<Keyframe> &kfs, double itemStart) {
			if (kfs.empty()) return;
			const double curLocal = _proj.playhead - itemStart;
			double targetLocal = -1.0;
			if (dir < 0) {
				for (int i = int(kfs.size()) - 1; i >= 0; --i) {
					if (kfs[i].timeSec < curLocal - 0.03) { targetLocal = kfs[i].timeSec; break; }
				}
				if (targetLocal < 0.0) targetLocal = kfs.front().timeSec;
			} else {
				for (int i = 0; i < int(kfs.size()); ++i) {
					if (kfs[i].timeSec > curLocal + 0.03) { targetLocal = kfs[i].timeSec; break; }
				}
				if (targetLocal < 0.0) targetLocal = kfs.back().timeSec;
			}
			stopPlayback();
			_proj.playhead = std::clamp(itemStart + targetLocal, 0.0, std::max(0.0, _proj.totalDuration()));
			syncInspector();
			refreshMonitorFrame();
			updateTimecodes();
			_timeline->update();
		};
		if (_proj.selectedOverlay >= 0 && _proj.selectedOverlay < int(_proj.overlays.size())) {
			const auto &ov = _proj.overlays[_proj.selectedOverlay];
			jumpIn(ov.keyframes, ov.startSec);
			return;
		}
		if (_proj.selectedClip >= 0 && _proj.selectedClip < int(_proj.clips.size())) {
			double st = 0.0, dur = 0.0;
			if (selectedClipSpan(st, dur)) {
				jumpIn(_proj.clips[_proj.selectedClip].keyframes, st);
			}
		}
	}

	void setKeyframeInterpAtPlayhead(int interp) {
		auto upd = [&](std::vector<Keyframe> &kfs, double localT) {
			for (auto &kf : kfs) {
				if (std::abs(kf.timeSec - localT) < 0.06) {
					kf.interp = interp;
					refreshMonitorFrame();
					_timeline->update();
					return;
				}
			}
		};
		if (_proj.selectedOverlay >= 0 && _proj.selectedOverlay < int(_proj.overlays.size())) {
			auto &ov = _proj.overlays[_proj.selectedOverlay];
			upd(ov.keyframes, _proj.playhead - ov.startSec);
		} else if (_proj.selectedClip >= 0 && _proj.selectedClip < int(_proj.clips.size())) {
			double st = 0.0, dur = 0.0;
			if (selectedClipSpan(st, dur)) {
				upd(_proj.clips[_proj.selectedClip].keyframes, _proj.playhead - st);
			}
		}
	}

	// ---- Timed Captions & Whisper Auto-Subtitles ----

	void addCaptionAtPlayhead() {
		pushUndo();
		CaptionItem cap;
		cap.startSec = std::max(0.0, _proj.playhead);
		cap.endSec = cap.startSec + 2.5;
		cap.text = u"New Caption"_q;
		cap.style = 0;
		cap.yPos = 0.84;
		cap.color = Qt::white;
		cap.fontSize = 42;
		_proj.captions.push_back(std::move(cap));
		std::sort(_proj.captions.begin(), _proj.captions.end(), [](const CaptionItem &a, const CaptionItem &b) {
			return a.startSec < b.startSec;
		});
		int selIdx = int(_proj.captions.size()) - 1;
		for (int i = 0; i < int(_proj.captions.size()); ++i) {
			if (std::abs(_proj.captions[i].startSec - _proj.playhead) < 0.01) {
				selIdx = i;
				break;
			}
		}
		_proj.selectedCaption = selIdx;
		_proj.selectedOverlay = -1;
		_proj.selectedAudioClip = -1;
		switchWorkspace(2);
		syncAllUi();
		if (_capTextEdit) {
			_capTextEdit->setFocus();
			_capTextEdit->selectAll();
		}
	}

	void syncCaptionListOnly() {
		if (!_captionList) return;
		_captionList->blockSignals(true);
		_captionList->clear();
		for (int i = 0; i < int(_proj.captions.size()); ++i) {
			const auto &cap = _proj.captions[i];
			const QString txt = cap.text.trimmed().isEmpty() ? u"(empty)"_q : cap.text.trimmed();
			_captionList->addItem(u"[%1 – %2]  %3"_q
				.arg(FormatShortTime(cap.startSec))
				.arg(FormatShortTime(cap.endSec))
				.arg(txt));
		}
		if (_proj.selectedCaption >= 0 && _proj.selectedCaption < _captionList->count()) {
			_captionList->setCurrentRow(_proj.selectedCaption);
		}
		_captionList->blockSignals(false);
	}

	void runAutoSubtitlesWhisper() {
		if (_whisperBusy) return;
		if (_proj.clips.empty() && _proj.audioClips.empty()) {
			QMessageBox::information(this, u"Auto-Subtitles (Whisper)"_q, u"Import a video or audio clip first."_q);
			return;
		}
		if (!Xogram::LocalWhisper::IsModelInstalled()) {
			const auto reply = QMessageBox::question(
				this,
				u"Offline Whisper Model Not Installed"_q,
				u"The built-in offline Whisper speech model is not downloaded yet.\n\n"
				"Would you like to download it now (once) and generate timed subtitles automatically?\n"
				"(You can also manage Whisper models in Settings → Voice.)"_q,
				QMessageBox::Yes | QMessageBox::Cancel);
			if (reply != QMessageBox::Yes) {
				_whisperStatusLbl->setText(u"Whisper model not downloaded yet (configure in Settings → Voice)."_q);
				return;
			}
		}

		stopPlayback();
		_whisperBusy = true;
		_whisperBtn->setEnabled(false);
		_whisperStatusLbl->setText(u"Extracting project audio to WAV…"_q);

		const Project snap = _proj;
		const double totalDur = std::max(0.5, snap.totalDuration());
		const auto weak = QPointer<MotionWindow>(this);

		struct WhisperChunk {
			double startSec = 0.0;
			double endSec = 0.0;
			QString wavPath;
		};

		crl::async([=] {
			constexpr uint32_t kRate = 44100;
			const size_t totalFrames = size_t(std::ceil(totalDur * double(kRate)));
			std::vector<float> mix(totalFrames * 2, 0.0f);
			MixAllProjectAudioStereo44k(snap, 0.0, totalDur, mix);

			// Energy-based speech chunking (100ms RMS windows) so subtitles align with real speech pauses!
			constexpr double kWinSec = 0.10;
			const size_t winFrames = size_t(std::lround(double(kRate) * kWinSec));
			const size_t numWins = (totalFrames + winFrames - 1) / winFrames;
			std::vector<float> rms(numWins, 0.0f);
			float maxRms = 0.0f;
			for (size_t w = 0; w < numWins; ++w) {
				const size_t s = w * winFrames;
				const size_t e = std::min(totalFrames, s + winFrames);
				double sq = 0.0;
				for (size_t i = s; i < e; ++i) {
					const float m = 0.5f * (mix[i * 2] + mix[i * 2 + 1]);
					sq += double(m) * double(m);
				}
				rms[w] = float(std::sqrt(sq / std::max<double>(1.0, double(e - s))));
				maxRms = std::max(maxRms, rms[w]);
			}

			std::vector<std::pair<double, double>> segs;
			if (maxRms > 0.004f) {
				const float thresh = std::max(0.010f, maxRms * 0.12f);
				bool inSpeech = false;
				size_t segStart = 0;
				size_t silentRun = 0;
				for (size_t w = 0; w < numWins; ++w) {
					if (rms[w] >= thresh) {
						if (!inSpeech) {
							inSpeech = true;
							segStart = w;
						}
						silentRun = 0;
					} else if (inSpeech) {
						++silentRun;
						if (silentRun >= 5) { // 0.5s pause splits speech chunk
							const size_t segEnd = w - silentRun + 1;
							const double sSec = std::max(0.0, double(segStart) * kWinSec - 0.15);
							const double eSec = std::min(totalDur, double(segEnd) * kWinSec + 0.15);
							if (eSec - sSec >= 0.35) {
								segs.emplace_back(sSec, eSec);
							}
							inSpeech = false;
							silentRun = 0;
						}
					}
				}
				if (inSpeech) {
					const double sSec = std::max(0.0, double(segStart) * kWinSec - 0.15);
					const double eSec = totalDur;
					if (eSec - sSec >= 0.35) segs.emplace_back(sSec, eSec);
				}
			}
			if (segs.empty() && maxRms > 0.001f) {
				segs.emplace_back(0.0, totalDur);
			}

			// Split any long segment > 12s into <= 10s sub-chunks (max 24 total chunks)
			std::vector<std::pair<double, double>> finalSegs;
			for (const auto &[s, e] : segs) {
				double cur = s;
				while (cur < e - 0.25 && finalSegs.size() < 24) {
					const double nxt = std::min(e, cur + 10.0);
					finalSegs.emplace_back(cur, nxt);
					cur = nxt;
				}
			}

			auto chunks = std::make_shared<std::vector<WhisperChunk>>();
			const qint64 stamp = QDateTime::currentMSecsSinceEpoch();
			for (size_t i = 0; i < finalSegs.size(); ++i) {
				const auto &[sSec, eSec] = finalSegs[i];
				const size_t f0 = std::min(totalFrames, size_t(std::max(0.0, sSec * double(kRate))));
				const size_t f1 = std::min(totalFrames, size_t(std::max(0.0, eSec * double(kRate))));
				if (f1 <= f0 + 400) continue;
				std::vector<float> sub(mix.begin() + ptrdiff_t(f0 * 2), mix.begin() + ptrdiff_t(f1 * 2));
				const QString wavPath = QDir(OutputDir()).filePath(u"xogram-whisper-%1-%2.wav"_q.arg(stamp).arg(i));
				if (WriteStereoFloatAsWavFile(wavPath, sub, kRate)) {
					chunks->push_back({ sSec, eSec, wavPath });
				}
			}

			crl::on_main([=] {
				if (!weak) {
					for (const auto &ch : *chunks) QFile::remove(ch.wavPath);
					return;
				}
				if (chunks->empty()) {
					weak->_whisperBusy = false;
					weak->_whisperBtn->setEnabled(true);
					weak->_whisperStatusLbl->setText(u"No audible speech found in project audio."_q);
					return;
				}

				auto generated = std::make_shared<std::vector<CaptionItem>>();
				auto lastErr = std::make_shared<QString>();
				auto step = std::make_shared<Fn<void(int)>>();

				*step = [=](int idx) {
					if (!weak) {
						for (int k = idx; k < int(chunks->size()); ++k) QFile::remove((*chunks)[k].wavPath);
						return;
					}
					if (idx >= int(chunks->size())) {
						weak->_whisperBusy = false;
						weak->_whisperBtn->setEnabled(true);
						if (!generated->empty()) {
							weak->pushUndo();
							for (auto &cap : *generated) {
								weak->_proj.captions.push_back(std::move(cap));
							}
							std::sort(weak->_proj.captions.begin(), weak->_proj.captions.end(),
								[](const CaptionItem &a, const CaptionItem &b) { return a.startSec < b.startSec; });
							weak->_proj.selectedCaption = 0;
							weak->syncAllUi();
							weak->_whisperStatusLbl->setText(u"✓ Added %1 timed subtitles!"_q.arg(generated->size()));
						} else {
							weak->_whisperStatusLbl->setText(lastErr->isEmpty()
								? u"Whisper found no recognizable speech."_q
								: (u"Whisper: "_q + *lastErr));
						}
						return;
					}

					const auto ch = (*chunks)[idx];
					weak->_whisperStatusLbl->setText(u"Whisper (%1/%2): Preparing…"_q.arg(idx + 1).arg(chunks->size()));
					Xogram::LocalWhisper::TranscribeFile(
						ch.wavPath,
						[=](QString stage, int pct) {
							if (!weak) return;
							const QString suffix = (pct >= 0) ? u" (%1%)"_q.arg(pct) : QString();
							weak->_whisperStatusLbl->setText(u"Whisper (%1/%2): %3%4"_q.arg(idx + 1).arg(chunks->size()).arg(stage, suffix));
						},
						[=](QString text, QString err) {
							QFile::remove(ch.wavPath);
							if (!err.isEmpty()) *lastErr = err;
							const QString clean = text.simplified();
							if (!clean.isEmpty()) {
								// Split into readable 4-6 word timed subtitle blocks across [ch.startSec, ch.endSec]
								const QStringList words = clean.split(QRegularExpression(u"\\s+"_q), Qt::SkipEmptyParts);
								QStringList phrases;
								QString cur;
								int wCount = 0;
								for (const QString &wd : words) {
									if (!cur.isEmpty()) cur += QChar(' ');
									cur += wd;
									++wCount;
									const bool punctBreak = wd.endsWith(QChar('.')) || wd.endsWith(QChar('!')) || wd.endsWith(QChar('?'));
									if (wCount >= 6 || cur.size() >= 36 || (punctBreak && wCount >= 2)) {
										phrases << cur;
										cur.clear();
										wCount = 0;
									}
								}
								if (!cur.isEmpty()) phrases << cur;

								int totalChars = 0;
								for (const auto &ph : phrases) totalChars += std::max<int>(1, int(ph.size()));
								double cursor = ch.startSec;
								const double span = std::max(0.4, ch.endSec - ch.startSec);
								for (int pi = 0; pi < phrases.size(); ++pi) {
									const double frac = double(std::max<int>(1, int(phrases[pi].size()))) / double(std::max(1, totalChars));
									const double dur = (pi == phrases.size() - 1)
										? std::max(0.35, ch.endSec - cursor)
										: std::max(0.35, span * frac);
									CaptionItem cap;
									cap.startSec = cursor;
									cap.endSec = std::min(ch.endSec, cursor + dur);
									if (cap.endSec <= cap.startSec + 0.15) cap.endSec = cap.startSec + 0.35;
									cap.text = phrases[pi];
									cap.style = 0;
									cap.yPos = 0.84;
									cap.color = Qt::white;
									cap.fontSize = 42;
									generated->push_back(std::move(cap));
									cursor = cap.endSec;
								}
							}
							(*step)(idx + 1);
						});
				};
				(*step)(0);
			});
		});
	}

	// ---- Freeze Frame, Split, Delete, Project Save/Open ----

	void freezeFrameAtPlayhead() {
		if (_proj.clips.empty()) return;
		const auto spans = ComputeClipSpans(_proj);
		int targetIdx = -1;
		double localT = 0.0;
		double spanDur = 0.0;
		for (const auto &sp : spans) {
			if (_proj.playhead >= sp.start - 1e-4 && _proj.playhead <= sp.end + 1e-4) {
				targetIdx = sp.idx;
				localT = std::clamp(_proj.playhead - sp.start, 0.0, sp.end - sp.start);
				spanDur = sp.end - sp.start;
				break;
			}
		}
		if (targetIdx < 0) {
			targetIdx = (_proj.selectedClip >= 0 && _proj.selectedClip < int(_proj.clips.size()))
				? _proj.selectedClip
				: (int(_proj.clips.size()) - 1);
			localT = _proj.clips[targetIdx].outputDuration();
			spanDur = localT;
		}
		const auto &srcClip = _proj.clips[targetIdx];
		double srcSec = srcClip.freezeSourceSec;
		if (!srcClip.isFreezeFrame) {
			srcSec = srcClip.reversed
				? std::clamp(srcClip.trimEnd - localT * srcClip.speed, srcClip.trimStart, srcClip.trimEnd)
				: std::clamp(srcClip.trimStart + localT * srcClip.speed, srcClip.trimStart, srcClip.trimEnd);
		}

		pushUndo();
		Clip freeze = srcClip;
		const EvalTransform tf = EvaluateClipTransform(srcClip, localT);
		freeze.posX = tf.posX;
		freeze.posY = tf.posY;
		freeze.scalePct = tf.scale;
		freeze.rotateDeg = tf.rotation;
		freeze.opacityPct = tf.opacity;
		freeze.volumePct = 0.0;
		freeze.keyframes.clear();
		freeze.animateMotion = false;
		freeze.isFreezeFrame = true;
		freeze.freezeSourceSec = srcSec;
		freeze.reversed = false;
		freeze.hasAudio = false;
		freeze.sourceDuration = 60.0;
		freeze.trimStart = 0.0;
		freeze.trimEnd = 2.0;
		freeze.speed = 1.0;
		freeze.fadeInSec = 0.0;
		freeze.fadeOutSec = 0.0;
		freeze.fx.transitionIn = TransitionKind::Cut;
		freeze.label = srcClip.label + u" [Freeze]"_q;
		freeze.color = QColor(0x28, 0x7c, 0x99);
		freeze.thumbs.clear();
		{
			NativeVideoDecoder dec(srcClip.path);
			QImage thumb = dec.decodeAt(srcSec, 128);
			if (!thumb.isNull()) freeze.thumbs.push_back(std::move(thumb));
		}

		if (!srcClip.isFreezeFrame && localT > 0.25 && (spanDur - localT) > 0.25) {
			auto &orig = _proj.clips[targetIdx];
			Clip right = orig;
			if (orig.reversed) {
				right.trimEnd = srcSec;
				orig.trimStart = srcSec;
			} else {
				right.trimStart = srcSec;
				orig.trimEnd = srcSec;
			}
			right.label = orig.label + u" [B]"_q;
			right.fx.transitionIn = TransitionKind::Cut;
			orig.label = orig.label + u" [A]"_q;
			// Partition keyframes cleanly across the split
			std::vector<Keyframe> leftKfs, rightKfs;
			for (const auto &kf : orig.keyframes) {
				if (kf.timeSec < localT) {
					leftKfs.push_back(kf);
				} else {
					Keyframe rkf = kf;
					rkf.timeSec = std::max(0.0, kf.timeSec - localT);
					rightKfs.push_back(rkf);
				}
			}
			orig.keyframes = std::move(leftKfs);
			right.keyframes = std::move(rightKfs);
			_proj.clips.insert(_proj.clips.begin() + targetIdx + 1, std::move(freeze));
			_proj.clips.insert(_proj.clips.begin() + targetIdx + 2, std::move(right));
			_proj.selectedClip = targetIdx + 1;
		} else {
			_proj.clips.insert(_proj.clips.begin() + targetIdx + 1, std::move(freeze));
			_proj.selectedClip = targetIdx + 1;
		}
		syncAllUi();
	}

	void sliceClipAtSourceTime(int idx, double splitSrc) {
		if (idx < 0 || idx >= int(_proj.clips.size())) return;
		auto &orig = _proj.clips[idx];
		if (splitSrc <= orig.trimStart + 0.25 || splitSrc >= orig.trimEnd - 0.25) return;
		pushUndo();
		const double splitLocal = orig.reversed
			? ((orig.trimEnd - splitSrc) / std::max(0.25, orig.speed))
			: ((splitSrc - orig.trimStart) / std::max(0.25, orig.speed));
		Clip second = orig;
		if (orig.reversed) {
			second.trimEnd = splitSrc;
			orig.trimStart = splitSrc;
		} else {
			second.trimStart = splitSrc;
			orig.trimEnd = splitSrc;
		}
		second.label = orig.label + u" [B]"_q;
		second.color = ClipColorForIndex(int(_proj.clips.size()));
		second.fx.transitionIn = TransitionKind::Cut;
		orig.label = orig.label + u" [A]"_q;

		std::vector<Keyframe> leftKfs, rightKfs;
		for (const auto &kf : orig.keyframes) {
			if (kf.timeSec < splitLocal) {
				leftKfs.push_back(kf);
			} else {
				Keyframe rkf = kf;
				rkf.timeSec = std::max(0.0, kf.timeSec - splitLocal);
				rightKfs.push_back(rkf);
			}
		}
		orig.keyframes = std::move(leftKfs);
		second.keyframes = std::move(rightKfs);

		_proj.clips.insert(_proj.clips.begin() + idx + 1, std::move(second));
		_proj.selectedClip = idx + 1;
		syncAllUi();
	}

	void splitAtPlayhead() {
		if (_proj.clips.empty()) return;
		const auto spans = ComputeClipSpans(_proj);
		for (const auto &sp : spans) {
			if (_proj.playhead >= sp.start && _proj.playhead <= sp.end) {
				const auto &c = _proj.clips[sp.idx];
				const double splitSrc = c.reversed
					? (c.trimEnd - (_proj.playhead - sp.start) * c.speed)
					: (c.trimStart + (_proj.playhead - sp.start) * c.speed);
				sliceClipAtSourceTime(sp.idx, splitSrc);
				return;
			}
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
		if (_proj.selectedCaption >= 0 && _proj.selectedCaption < int(_proj.captions.size())) {
			pushUndo();
			_proj.captions.erase(_proj.captions.begin() + _proj.selectedCaption);
			_proj.selectedCaption = _proj.captions.empty() ? -1 : std::min(_proj.selectedCaption, int(_proj.captions.size()) - 1);
			syncAllUi();
			return;
		}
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

	void saveProjectFile() {
		const QString defaultPath = _currentProjectPath.isEmpty() ? u"untitled.xomotion"_q : _currentProjectPath;
		QString path = QFileDialog::getSaveFileName(
			this,
			u"Save xogram Motion Project"_q,
			defaultPath,
			u"xogram Motion Project (*.xomotion);;JSON (*.json)"_q);
		if (path.isEmpty()) return;
		if (!path.endsWith(u".xomotion"_q, Qt::CaseInsensitive) && !path.endsWith(u".json"_q, Qt::CaseInsensitive)) {
			path += u".xomotion"_q;
		}
		QString err;
		if (!SaveProjectToJsonFile(_proj, path, &err)) {
			QMessageBox::critical(this, u"Save Project Failed"_q, err);
			return;
		}
		_currentProjectPath = path;
		setWindowTitle(u"xogram Motion — %1"_q.arg(QFileInfo(path).fileName()));
		if (_renderStatus) {
			_renderStatus->setText(u"Saved project: %1"_q.arg(QFileInfo(path).fileName()));
		}
	}

	void openProjectFile() {
		const QString path = QFileDialog::getOpenFileName(
			this,
			u"Open xogram Motion Project"_q,
			_currentProjectPath.isEmpty() ? QString() : QFileInfo(_currentProjectPath).absolutePath(),
			u"xogram Motion Project (*.xomotion *.json);;All Files (*)"_q);
		if (!path.isEmpty()) {
			loadProjectFromPath(path);
		}
	}

	void loadProjectFromPath(const QString &path) {
		stopPlayback();
		Project loaded;
		QStringList missing;
		QString err;
		if (!LoadProjectFromJsonFile(path, loaded, &missing, &err)) {
			QMessageBox::critical(this, u"Open Project Failed"_q, err);
			return;
		}
		pushUndo();
		_previewDecoders.clear();
		_proj = std::move(loaded);
		_currentProjectPath = path;
		setWindowTitle(u"xogram Motion — %1"_q.arg(QFileInfo(path).fileName()));
		syncAllUi();
		_timeline->fitToWindow();
		_zoomSlider->blockSignals(true);
		_zoomSlider->setValue(int(_timeline->zoom()));
		_zoomSlider->blockSignals(false);

		if (!missing.isEmpty()) {
			QMessageBox::warning(
				this,
				u"Missing Media Files"_q,
				u"Project loaded, but %1 media file(s) were not found on disk:\n\n%2"_q
					.arg(missing.size())
					.arg(missing.mid(0, 6).join(u"\n"_q)));
		}

		// Regenerate filmstrip thumbs & audio waveform peaks asynchronously without freezing UI!
		++_projectLoadGen;
		const uint64 gen = _projectLoadGen;
		const Project snap = _proj;
		const auto weak = QPointer<MotionWindow>(this);
		crl::async([=] {
			struct LoadedCaches {
				std::vector<std::vector<QImage>> clipThumbs;
				std::vector<std::vector<float>> clipPeaks;
				std::vector<QImage> ovThumbs;
				std::vector<std::vector<float>> audioPeaks;
			};
			LoadedCaches caches;
			caches.clipThumbs.resize(snap.clips.size());
			caches.clipPeaks.resize(snap.clips.size());
			for (size_t i = 0; i < snap.clips.size(); ++i) {
				const auto &c = snap.clips[i];
				if (!QFileInfo::exists(c.path)) continue;
				NativeVideoDecoder dec(c.path);
				if (c.isFreezeFrame) {
					QImage img = dec.decodeAt(c.freezeSourceSec, 128);
					if (!img.isNull()) caches.clipThumbs[i].push_back(std::move(img));
				} else {
					constexpr int kThumbs = 5;
					for (int ti = 0; ti < kThumbs; ++ti) {
						const double t = (c.sourceDuration * (ti + 0.5)) / double(kThumbs);
						QImage img = dec.decodeAt(t, 128);
						if (!img.isNull()) caches.clipThumbs[i].push_back(std::move(img));
					}
					if (c.hasAudio) caches.clipPeaks[i] = ExtractAudioPeaksNative(c.path, 96);
				}
			}
			caches.ovThumbs.resize(snap.overlays.size());
			for (size_t i = 0; i < snap.overlays.size(); ++i) {
				const auto &ov = snap.overlays[i];
				if (ov.isVideo && QFileInfo::exists(ov.path)) {
					NativeVideoDecoder dec(ov.path);
					caches.ovThumbs[i] = dec.decodeAt(ov.sourceDuration * 0.25, 160);
				}
			}
			caches.audioPeaks.resize(snap.audioClips.size());
			for (size_t i = 0; i < snap.audioClips.size(); ++i) {
				const auto &ac = snap.audioClips[i];
				if (QFileInfo::exists(ac.path)) {
					caches.audioPeaks[i] = ExtractAudioPeaksNative(ac.path, 96, ac.audioStreamIndex);
				}
			}
			crl::on_main([=, caches = std::move(caches)]() mutable {
				if (!weak || weak->_projectLoadGen != gen) return;
				for (size_t i = 0; i < std::min(weak->_proj.clips.size(), caches.clipThumbs.size()); ++i) {
					if (!caches.clipThumbs[i].empty()) weak->_proj.clips[i].thumbs = std::move(caches.clipThumbs[i]);
					if (!caches.clipPeaks[i].empty()) weak->_proj.clips[i].peaks = std::move(caches.clipPeaks[i]);
				}
				for (size_t i = 0; i < std::min(weak->_proj.overlays.size(), caches.ovThumbs.size()); ++i) {
					if (!caches.ovThumbs[i].isNull()) weak->_proj.overlays[i].image = std::move(caches.ovThumbs[i]);
				}
				for (size_t i = 0; i < std::min(weak->_proj.audioClips.size(), caches.audioPeaks.size()); ++i) {
					if (!caches.audioPeaks[i].empty()) weak->_proj.audioClips[i].peaks = std::move(caches.audioPeaks[i]);
				}
				weak->_timeline->update();
			});
		});
	}

	void startPreviewAudioFrom(double startAt) {
		++_audioPlayGen;
		const uint64 gen = _audioPlayGen;
		const Project snap = _proj;
		const auto weak = QPointer<MotionWindow>(this);
		crl::async([=] {
			auto bundle = BuildPreviewAudioBundle(snap, startAt);
			crl::on_main([=, bundle = std::move(bundle)]() mutable {
				if (!weak || weak->_audioPlayGen != gen || !weak->_playTimer->isActive()) {
					return;
				}
				weak->_previewMeterL = std::move(bundle.meterL);
				weak->_previewMeterR = std::move(bundle.meterR);
				weak->_previewMeterStartSec = bundle.startSec;
				weak->_previewMeterStepSec = bundle.stepSec;
				if (!bundle.wav.empty()) {
					weak->_previewAudio = Media::Audio::Current().createTrack();
					weak->_previewAudio->fillFromData(std::move(bundle.wav));
					weak->_previewAudio->playOnce();
					// Re-anchor play clock right when audio starts for crisp A/V sync!
					weak->_playStartHead = startAt;
					weak->_playClock.restart();
				}
			});
		});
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
			startPreviewAudioFrom(_playStartHead);
		}
	}

	void stopPlayback() {
		++_audioPlayGen;
		_previewAudio.reset();
		_previewMeterL.clear();
		_previewMeterR.clear();
		if (_vuMeter) _vuMeter->reset();
		_playTimer->stop();
		_playBtn->setChecked(false);
		_playBtn->setText(u"▶"_q);
	}

	void stepPlayhead(double dt) {
		stopPlayback();
		_proj.playhead = std::clamp(_proj.playhead + dt, 0.0, std::max(0.0, _proj.totalDuration()));
		refreshMonitorFrame();
		updateTimecodes();
		syncInspector();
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
			QString tag;
			if (c.isFreezeFrame) tag += u"❄ "_q;
			if (c.reversed) tag += u"⇄ "_q;
			_mediaList->addItem(u"%1. %2%3  (%4×%5 · %6s)"_q
				.arg(i + 1).arg(tag, c.label).arg(c.width).arg(c.height).arg(c.outputDuration(), 0, 'f', 1));
		}
		if (_proj.selectedClip >= 0 && _proj.selectedClip < _mediaList->count()) {
			_mediaList->setCurrentRow(_proj.selectedClip);
		}
		_mediaList->blockSignals(false);
	}

	void syncInspector() {
		_updatingUi = true;
		const bool hasSel = (_proj.selectedClip >= 0 && _proj.selectedClip < int(_proj.clips.size()));
		for (auto *w : { _trimInSpin, _trimOutSpin, _speedSpin, _fadeInSpin, _fadeOutSpin, _scaleSpin, _posXSpin, _posYSpin, _rotSpin, _opSpin, _volSpin }) {
			w->setEnabled(hasSel);
		}
		_reverseCheck->setEnabled(hasSel);
		if (hasSel) {
			const auto &c = _proj.clips[_proj.selectedClip];
			double st = 0.0, dur = c.outputDuration();
			selectedClipSpan(st, dur);
			const double localT = std::clamp(_proj.playhead - st, 0.0, dur);
			const EvalTransform tf = EvaluateClipTransform(c, localT);
			_clipInfoLbl->setText(u"%1  (%2×%3 @ %4fps%5)"_q
				.arg(c.label).arg(c.width).arg(c.height).arg(int(std::round(c.sourceFps)))
				.arg(c.isFreezeFrame ? u" · FREEZE"_q : (c.reversed ? u" · REV"_q : QString())));
			_trimInSpin->setRange(0.0, std::max(0.0, c.sourceDuration - 0.2));
			_trimOutSpin->setRange(0.2, c.sourceDuration);
			_trimInSpin->setValue(c.trimStart);
			_trimOutSpin->setValue(c.trimEnd);
			_speedSpin->setValue(c.speed);
			_fadeInSpin->setValue(c.fadeInSec);
			_fadeOutSpin->setValue(c.fadeOutSec);
			_reverseCheck->setChecked(c.reversed);
			_scaleSpin->setValue(tf.scale);
			_posXSpin->setValue(tf.posX);
			_posYSpin->setValue(tf.posY);
			_rotSpin->setValue(tf.rotation);
			_opSpin->setValue(tf.opacity);
			_volSpin->setValue(tf.volume);
		} else {
			_clipInfoLbl->setText(u"No clip selected"_q);
			_reverseCheck->setChecked(false);
		}

		// Sync V2+ Overlay Inspector (with Keyframes, Blend Mode & Chroma Key)
		const bool hasOv = (_proj.selectedOverlay >= 0 && _proj.selectedOverlay < int(_proj.overlays.size()));
		for (auto *w : { _ovScaleSpin, _ovPosXSpin, _ovPosYSpin, _ovRotSpin, _ovOpSpin }) {
			w->setEnabled(hasOv);
		}
		_ovBlendCombo->setEnabled(hasOv);
		_ovChromaCheck->setEnabled(hasOv);
		_ovChromaColorBtn->setEnabled(hasOv);
		_ovChromaTolSlider->setEnabled(hasOv);
		_ovChromaSpillSlider->setEnabled(hasOv);
		if (hasOv) {
			const auto &ov = _proj.overlays[_proj.selectedOverlay];
			const double ovLocalT = std::clamp(_proj.playhead - ov.startSec, 0.0, ov.durationSec);
			const EvalTransform otf = EvaluateOverlayTransform(ov, ovLocalT);
			_ovInfoLbl->setText(u"✦ %1  (%2s – %3s)"_q
				.arg(ov.label)
				.arg(ov.startSec, 0, 'f', 1)
				.arg(ov.startSec + ov.durationSec, 0, 'f', 1));
			_ovScaleSpin->setValue(otf.scale);
			_ovPosXSpin->setValue(otf.posX);
			_ovPosYSpin->setValue(otf.posY);
			_ovRotSpin->setValue(otf.rotation);
			_ovOpSpin->setValue(otf.opacity);
			_ovBlendCombo->setCurrentIndex(std::clamp(ov.blendMode, 0, 4));
			_ovChromaCheck->setChecked(ov.chromaKey);
			_ovChromaColorBtn->setStyleSheet(u"QPushButton { border-left: 14px solid %1; }"_q.arg(ov.chromaColor.name()));
			_ovChromaTolSlider->setValue(ov.chromaTolerance);
			_ovChromaTolLbl->setText(QString::number(ov.chromaTolerance));
			_ovChromaSpillSlider->setValue(ov.chromaSpill);
			_ovChromaSpillLbl->setText(QString::number(ov.chromaSpill));
		} else {
			_ovInfoLbl->setText(_proj.overlays.empty()
				? u"Click + PiP / + Sticker to add layer on V2+"_q
				: u"Select an overlay on the V2+ track"_q);
			_ovBlendCombo->setCurrentIndex(0);
			_ovChromaCheck->setChecked(false);
		}

		// Sync Keyframe Bar (targets selected Overlay if active, else selected Clip)
		const bool kfReady = hasOv || hasSel;
		_kfAddBtn->setEnabled(kfReady);
		_kfDelBtn->setEnabled(kfReady);
		_kfPrevBtn->setEnabled(kfReady);
		_kfNextBtn->setEnabled(kfReady);
		_kfInterpCombo->setEnabled(kfReady);
		if (hasOv) {
			const auto &ov = _proj.overlays[_proj.selectedOverlay];
			const double localT = std::clamp(_proj.playhead - ov.startSec, 0.0, ov.durationSec);
			int onKf = -1;
			for (int i = 0; i < int(ov.keyframes.size()); ++i) {
				if (std::abs(ov.keyframes[i].timeSec - localT) < 0.05) { onKf = i; break; }
			}
			_kfAddBtn->setText(onKf >= 0 ? u"◆ Update KF"_q : u"+ ◆ Keyframe"_q);
			if (onKf >= 0) _kfInterpCombo->setCurrentIndex(std::clamp(ov.keyframes[onKf].interp, 0, 2));
			_kfTargetLbl->setText(u"V2 Overlay \"%1\" · %2 KF(s) @ %3s"_q
				.arg(ov.label).arg(ov.keyframes.size()).arg(localT, 0, 'f', 2));
		} else if (hasSel) {
			const auto &c = _proj.clips[_proj.selectedClip];
			double st = 0.0, dur = c.outputDuration();
			selectedClipSpan(st, dur);
			const double localT = std::clamp(_proj.playhead - st, 0.0, dur);
			int onKf = -1;
			for (int i = 0; i < int(c.keyframes.size()); ++i) {
				if (std::abs(c.keyframes[i].timeSec - localT) < 0.05) { onKf = i; break; }
			}
			_kfAddBtn->setText(onKf >= 0 ? u"◆ Update KF"_q : u"+ ◆ Keyframe"_q);
			if (onKf >= 0) _kfInterpCombo->setCurrentIndex(std::clamp(c.keyframes[onKf].interp, 0, 2));
			_kfTargetLbl->setText(u"V1 Clip \"%1\" · %2 KF(s) @ %3s"_q
				.arg(c.label).arg(c.keyframes.size()).arg(localT, 0, 'f', 2));
		} else {
			_kfAddBtn->setText(u"+ ◆ Keyframe"_q);
			_kfTargetLbl->setText(u"Select a clip or overlay to animate"_q);
		}

		// Sync Per-Clip Color, EffectCraft Stack, Transition & Audio FX
		const ClipFx &fx = activeClipFx();
		_fxTargetLbl->setText(hasSel
			? u"Clip #%1: %2"_q.arg(_proj.selectedClip + 1).arg(_proj.clips[_proj.selectedClip].label)
			: u"Default FX (no clip selected)"_q);
		_transCombo->setCurrentIndex(int(fx.transitionIn));
		_lookCombo->setCurrentIndex(int(fx.lookPreset));
		_fxIntSlider->setValue(fx.fxIntensity);
		_fxIntLbl->setText(u"%1%"_q.arg(fx.fxIntensity));
		if (_leftFxIntSlider) {
			_leftFxIntSlider->setValue(fx.fxIntensity);
			_leftFxIntVal->setText(u"%1%"_q.arg(fx.fxIntensity));
		}
		const int pIdx = (fx.posterizeFps == 15) ? 1 : (fx.posterizeFps == 12) ? 2 : (fx.posterizeFps == 8) ? 3 : (fx.posterizeFps == 6) ? 4 : 0;
		_posterizeCombo->setCurrentIndex(pIdx);
		auto setSlVal = [](QSlider *sl, QLabel *lbl, int v, bool plus, const QString &suf) {
			sl->setValue(v);
			lbl->setText((plus && v > 0 ? u"+%1"_q.arg(v) : QString::number(v)) + suf);
		};
		setSlVal(_brightSlider, _brightLbl, fx.brightness, true, QString());
		setSlVal(_contrastSlider, _contrastLbl, fx.contrast, true, QString());
		setSlVal(_satSlider, _satLbl, fx.saturation, true, QString());
		setSlVal(_tempSlider, _tempLbl, fx.temperature, true, QString());
		setSlVal(_shakeAmpSlider, _shakeAmpLbl, fx.shakeAmp, false, u"%"_q);
		setSlVal(_shakeFreqSlider, _shakeFreqLbl, fx.shakeFreq, false, u"%"_q);
		setSlVal(_strobeSlider, _strobeLbl, fx.strobeFlicker, false, u"%"_q);
		setSlVal(_glowSlider, _glowLbl, fx.deepGlow, false, u"%"_q);
		setSlVal(_halftoneSlider, _halftoneLbl, fx.halftoneDots, false, u"%"_q);
		setSlVal(_mosaicSlider, _mosaicLbl, fx.pixelMosaic, false, u"%"_q);
		setSlVal(_rgbSlider, _rgbLbl, fx.chromaticRgb, false, u"%"_q);
		setSlVal(_grainSlider, _grainLbl, fx.filmGrain, false, u"%"_q);
		setSlVal(_vigSlider, _vigLbl, fx.vignette, false, u"%"_q);

		// Sync Captions Panel
		syncCaptionListOnly();
		const bool hasCap = (_proj.selectedCaption >= 0 && _proj.selectedCaption < int(_proj.captions.size()));
		_capTextEdit->setEnabled(hasCap);
		_capStartSpin->setEnabled(hasCap);
		_capEndSpin->setEnabled(hasCap);
		_capStyleCombo->setEnabled(hasCap);
		_capSizeSpin->setEnabled(hasCap);
		_capYPosSlider->setEnabled(hasCap);
		_capColorBtn->setEnabled(hasCap);
		if (hasCap) {
			const auto &cap = _proj.captions[_proj.selectedCaption];
			if (_capTextEdit->text() != cap.text) _capTextEdit->setText(cap.text);
			_capStartSpin->setValue(cap.startSec);
			_capEndSpin->setValue(cap.endSec);
			_capStyleCombo->setCurrentIndex(std::clamp(cap.style, 0, 3));
			_capSizeSpin->setValue(cap.fontSize);
			const int yPct = std::clamp(int(std::round(cap.yPos * 100.0)), 8, 94);
			_capYPosSlider->setValue(yPct);
			_capYPosLbl->setText(u"%1%"_q.arg(yPct));
			_capColorBtn->setStyleSheet(u"QPushButton { border-left: 14px solid %1; }"_q.arg(cap.color.name()));
		} else {
			_capTextEdit->clear();
		}

		// Sync Audio, Sequence & Export
		_voiceCombo->setCurrentIndex(int(fx.audioPreset));
		if (_leftVoiceList && int(fx.audioPreset) < _leftVoiceList->count()) {
			_leftVoiceList->setCurrentRow(int(fx.audioPreset));
		}
		_origVolSlider->setValue(_proj.origVolumePct);
		_origVolLbl->setText(u"%1%"_q.arg(_proj.origVolumePct));
		_muteClipCheck->setChecked(_proj.muteClipAudio);
		_bgmLabel->setText(_proj.bgmPath.isEmpty() ? u"No music/SFX loaded"_q : QFileInfo(_proj.bgmPath).fileName());
		_bgmVolSlider->setValue(_proj.bgmVolumePct);
		_bgmVolLbl->setText(u"%1%"_q.arg(_proj.bgmVolumePct));
		_titleEdit->setText(_proj.titleText);
		_titlePosCombo->setCurrentIndex(std::clamp(_proj.titlePosition, 0, 3));
		_titleStyleCombo->setCurrentIndex(std::clamp(_proj.titleStyle, 0, 2));
		_compWSpin->setValue(_proj.compWidth);
		_compHSpin->setValue(_proj.compHeight);
		const int fIdx = (_proj.compFps == 24) ? 0 : (_proj.compFps == 25) ? 1 : (_proj.compFps == 48) ? 3 : (_proj.compFps >= 60 ? 4 : 2);
		_fpsCombo->setCurrentIndex(fIdx);
		_bgFillCombo->setCurrentIndex(_proj.bgFillMode);
		_crfSlider->setValue(_proj.exportCrf);
		_crfLbl->setText(QString::number(_proj.exportCrf));
		_exportCombo->setCurrentIndex(int(_proj.exportPreset));
		_updatingUi = false;
	}

	void refreshMonitorFrame() {
		const QSize eff = EffectiveOutputSize(_proj);
		_monFormatLbl->setText(u"%1×%2 · %3 fps"_q.arg(eff.width()).arg(eff.height()).arg(_proj.compFps));

		// Build live FX badge from the clip currently under the playhead
		QStringList badges;
		const auto spans = ComputeClipSpans(_proj);
		const Clip *curClip = nullptr;
		for (const auto &sp : spans) {
			if (_proj.playhead >= sp.start - 1e-4 && _proj.playhead <= sp.end + 1e-4) {
				curClip = &_proj.clips[sp.idx];
				break;
			}
		}
		if (!curClip && !_proj.clips.empty()) curClip = &_proj.clips.back();
		const ClipFx &fx = curClip ? curClip->fx : _proj.defaultFx;
		if (curClip && curClip->isFreezeFrame) badges << u"❄ Freeze"_q;
		if (curClip && curClip->reversed) badges << u"⇄ Rev"_q;
		if (fx.lookPreset != LookPreset::None) badges << LookName(fx.lookPreset);
		if (fx.posterizeFps > 0) badges << u"%1 FPS"_q.arg(fx.posterizeFps);
		if (fx.shakeAmp > 0) badges << u"Shake"_q;
		if (fx.strobeFlicker > 0) badges << u"Strobe"_q;
		if (fx.deepGlow > 0) badges << u"Glow"_q;
		if (fx.halftoneDots > 0) badges << u"Halftone"_q;
		if (fx.pixelMosaic > 0) badges << u"Mosaic"_q;
		if (fx.chromaticRgb > 0) badges << u"RGB"_q;
		if (fx.audioPreset != AudioPreset::Clean) badges << AudioPresetName(fx.audioPreset);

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

		switchWorkspace(5);
		_cancelExport = std::make_shared<std::atomic<bool>>(false);
		const auto cancelToken = _cancelExport;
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
				cancelToken.get(),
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
	QString _currentProjectPath;
	std::vector<Project> _undoStack;
	std::vector<Project> _redoStack;
	std::map<QString, std::unique_ptr<NativeVideoDecoder>> _previewDecoders;
	bool _updatingUi = false;
	bool _whisperBusy = false;
	uint64 _projectLoadGen = 0;
	std::shared_ptr<std::atomic<bool>> _cancelExport = std::make_shared<std::atomic<bool>>(false);

	std::vector<QPushButton*> _wsBtns;
	QTabWidget *_leftTabs = nullptr;
	QTabWidget *_rightTabs = nullptr;
	QListWidget *_mediaList = nullptr;
	QSlider *_leftFxIntSlider = nullptr;
	QLabel *_leftFxIntVal = nullptr;
	QListWidget *_leftVoiceList = nullptr;

	ProgramMonitor *_monitor = nullptr;
	StereoVuMeter *_vuMeter = nullptr;
	QLabel *_monFormatLbl = nullptr;
	QLabel *_tcLabel = nullptr;
	QLabel *_durLabel = nullptr;
	QPushButton *_playBtn = nullptr;
	QPushButton *_loopBtn = nullptr;
	QTimer *_playTimer = nullptr;
	QElapsedTimer _playClock;
	double _playStartHead = 0.0;
	std::unique_ptr<Media::Audio::Track> _previewAudio;
	std::vector<float> _previewMeterL;
	std::vector<float> _previewMeterR;
	double _previewMeterStartSec = 0.0;
	double _previewMeterStepSec = 0.02;
	uint64 _audioPlayGen = 0;

	QPushButton *_selectBtn = nullptr;
	QPushButton *_razorBtn = nullptr;
	QPushButton *_rateBtn = nullptr;
	QSlider *_zoomSlider = nullptr;
	MotionTimeline *_timeline = nullptr;

	// Clip Tab Controls
	QLabel *_clipInfoLbl = nullptr;
	QDoubleSpinBox *_trimInSpin = nullptr;
	QDoubleSpinBox *_trimOutSpin = nullptr;
	QDoubleSpinBox *_speedSpin = nullptr;
	QDoubleSpinBox *_fadeInSpin = nullptr;
	QDoubleSpinBox *_fadeOutSpin = nullptr;
	QCheckBox *_reverseCheck = nullptr;
	QDoubleSpinBox *_scaleSpin = nullptr;
	QDoubleSpinBox *_posXSpin = nullptr;
	QDoubleSpinBox *_posYSpin = nullptr;
	QDoubleSpinBox *_rotSpin = nullptr;
	QDoubleSpinBox *_opSpin = nullptr;
	QDoubleSpinBox *_volSpin = nullptr;

	// Keyframe Animation Controls
	QLabel *_kfTargetLbl = nullptr;
	QPushButton *_kfAddBtn = nullptr;
	QPushButton *_kfDelBtn = nullptr;
	QPushButton *_kfPrevBtn = nullptr;
	QPushButton *_kfNextBtn = nullptr;
	QComboBox *_kfInterpCombo = nullptr;

	// Overlay + Chroma Key + Blend Mode Controls
	QLabel *_ovInfoLbl = nullptr;
	QDoubleSpinBox *_ovScaleSpin = nullptr;
	QDoubleSpinBox *_ovPosXSpin = nullptr;
	QDoubleSpinBox *_ovPosYSpin = nullptr;
	QDoubleSpinBox *_ovRotSpin = nullptr;
	QDoubleSpinBox *_ovOpSpin = nullptr;
	QComboBox *_ovBlendCombo = nullptr;
	QCheckBox *_ovChromaCheck = nullptr;
	QPushButton *_ovChromaColorBtn = nullptr;
	QSlider *_ovChromaTolSlider = nullptr;
	QLabel *_ovChromaTolLbl = nullptr;
	QSlider *_ovChromaSpillSlider = nullptr;
	QLabel *_ovChromaSpillLbl = nullptr;

	QComboBox *_transCombo = nullptr;
	QLineEdit *_titleEdit = nullptr;
	QComboBox *_titlePosCombo = nullptr;
	QComboBox *_titleStyleCombo = nullptr;

	// Per-Clip Color & EffectCraft FX Controls
	QLabel *_fxTargetLbl = nullptr;
	QComboBox *_lookCombo = nullptr;
	QSlider *_fxIntSlider = nullptr;
	QLabel *_fxIntLbl = nullptr;
	QComboBox *_posterizeCombo = nullptr;
	QSlider *_brightSlider = nullptr; QLabel *_brightLbl = nullptr;
	QSlider *_contrastSlider = nullptr; QLabel *_contrastLbl = nullptr;
	QSlider *_satSlider = nullptr; QLabel *_satLbl = nullptr;
	QSlider *_tempSlider = nullptr; QLabel *_tempLbl = nullptr;
	QSlider *_shakeAmpSlider = nullptr; QLabel *_shakeAmpLbl = nullptr;
	QSlider *_shakeFreqSlider = nullptr; QLabel *_shakeFreqLbl = nullptr;
	QSlider *_strobeSlider = nullptr; QLabel *_strobeLbl = nullptr;
	QSlider *_glowSlider = nullptr; QLabel *_glowLbl = nullptr;
	QSlider *_halftoneSlider = nullptr; QLabel *_halftoneLbl = nullptr;
	QSlider *_mosaicSlider = nullptr; QLabel *_mosaicLbl = nullptr;
	QSlider *_rgbSlider = nullptr; QLabel *_rgbLbl = nullptr;
	QSlider *_grainSlider = nullptr; QLabel *_grainLbl = nullptr;
	QSlider *_vigSlider = nullptr; QLabel *_vigLbl = nullptr;

	// Captions & Whisper Controls
	QPushButton *_whisperBtn = nullptr;
	QLabel *_whisperStatusLbl = nullptr;
	QListWidget *_captionList = nullptr;
	QLineEdit *_capTextEdit = nullptr;
	QDoubleSpinBox *_capStartSpin = nullptr;
	QDoubleSpinBox *_capEndSpin = nullptr;
	QComboBox *_capStyleCombo = nullptr;
	QSpinBox *_capSizeSpin = nullptr;
	QSlider *_capYPosSlider = nullptr;
	QLabel *_capYPosLbl = nullptr;
	QPushButton *_capColorBtn = nullptr;

	// Audio Controls
	QComboBox *_voiceCombo = nullptr;
	QSlider *_origVolSlider = nullptr;
	QLabel *_origVolLbl = nullptr;
	QCheckBox *_muteClipCheck = nullptr;
	QLabel *_bgmLabel = nullptr;
	QSlider *_bgmVolSlider = nullptr;
	QLabel *_bgmVolLbl = nullptr;

	// Sequence & Export Controls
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
	Ui::PreventDelayedActivation();
	auto sharedOnExport = std::make_shared<Fn<void(QString, bool, bool)>>(std::move(onExport));
	crl::on_main([show = std::move(show), initialPath = std::move(initialPath), sharedOnExport = std::move(sharedOnExport)] {
		Ui::PreventDelayedActivation();
		new MotionWindow(show, initialPath, std::move(*sharedOnExport));
	});
}

} // namespace Xogram::VideoEditor
