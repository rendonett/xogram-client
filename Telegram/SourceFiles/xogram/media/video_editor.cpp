// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/media/video_editor.h"

#include "core/application.h"
#include "core/file_utilities.h"
#include "ui/layers/show.h"
#include "window/window_controller.h"
#include "xogram/studio/studio_window.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimer>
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
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSlider>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <cmath>
#include <vector>

namespace Xogram::VideoEditor {
namespace {

constexpr auto kFfmpegTimeoutMs = 300 * 1000;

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
	QColor color = QColor(0x3a, 0x62, 0x9e);

	[[nodiscard]] double outputDuration() const {
		return std::max(0.2, (trimEnd - trimStart) / std::max(0.25, speed));
	}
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
	PsxRetro,
	DeepGlow,
	Thermal,
	BwFilm,
	VintageWarm,
	HighContrast,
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
	AnimatedGif,
};

enum class TimelineTool {
	Select,
	Razor,
};

struct Project {
	std::vector<Clip> clips;
	int selectedClip = -1;
	double playhead = 0.0; // timeline seconds

	// Transitions & transform
	TransitionKind transition = TransitionKind::Cut;
	double transitionDur = 0.4;
	int transformMode = 0; // 0=none, 1=flipH, 2=rot90, 3=rot180, 4=rot270

	// Color & Overdrive FX + Posterize Time
	LookPreset look = LookPreset::None;
	int posterizeFps = 0; // 0=orig, 15, 12, 8, 6
	int brightness = 0;   // -50..50
	int contrast = 0;     // -50..50
	int saturation = 0;   // -100..100
	bool chromaticSplit = false;
	bool filmGrain = false;
	bool vignette = false;

	// Audio & BGM
	AudioPreset audioPreset = AudioPreset::Clean;
	int origVolumePct = 100; // 0..200
	bool muteClipAudio = false;
	QString bgmPath;
	int bgmVolumePct = 45;   // 0..150
	bool muteBgm = false;

	// Titles
	QString titleText;
	int titlePosition = 3; // 0=off, 1=top, 2=center, 3=bottom
	int titleStyle = 0;    // 0=white bold, 1=yellow meme, 2=cyan cyber

	// Export
	ExportPreset exportPreset = ExportPreset::Mp4Standard;

	[[nodiscard]] double totalDuration() const {
		double t = 0.0;
		for (const auto &c : clips) {
			t += c.outputDuration();
		}
		return t;
	}
};

[[nodiscard]] QString FindTool(const QString &name) {
	return QStandardPaths::findExecutable(name);
}

[[nodiscard]] QString OutputDir() {
	const auto dir = QDir::tempPath() + u"/xogram-filmcraft"_q;
	QDir().mkpath(dir);
	return dir;
}

[[nodiscard]] QString FormatTimecode(double sec) {
	sec = std::max(0.0, sec);
	const int totalFrames = int(std::round(sec * 30.0));
	const int ff = totalFrames % 30;
	const int totalSec = totalFrames / 30;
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
		QColor(0x3a, 0x62, 0x9e), // ArtCraft steel blue
		QColor(0x47, 0x57, 0x9c), // Indigo
		QColor(0x33, 0x70, 0x8f), // Slate cyan
		QColor(0x5b, 0x4f, 0x96), // Muted violet
		QColor(0x39, 0x6e, 0x76), // Deep teal
	};
	return kColors[std::abs(idx) % 5];
}

[[nodiscard]] QString LookName(LookPreset p) {
	switch (p) {
	case LookPreset::None: return u"None (Original)"_q;
	case LookPreset::Cinematic: return u"Cinematic Teal & Orange"_q;
	case LookPreset::CyberNeon: return u"Cyber Neon Overdrive"_q;
	case LookPreset::VhsSignal: return u"VHS / CRT Signal"_q;
	case LookPreset::PsxRetro: return u"PSX Retro Lo-Fi"_q;
	case LookPreset::DeepGlow: return u"Deep Glow Bloom"_q;
	case LookPreset::Thermal: return u"Thermal Vision"_q;
	case LookPreset::BwFilm: return u"B&W Noir Film"_q;
	case LookPreset::VintageWarm: return u"Vintage Warm Sepia"_q;
	case LookPreset::HighContrast: return u"Punchy High Contrast"_q;
	}
	return u"None"_q;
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
	case ExportPreset::AnimatedGif: return u"Animated GIF (Palette 15fps)"_q;
	}
	return u"MP4 Video"_q;
}

[[nodiscard]] QString ExportPresetSpec(ExportPreset p) {
	switch (p) {
	case ExportPreset::Mp4Standard: return u"Max 1280px · H.264 + AAC 128k · Faststart MP4"_q;
	case ExportPreset::TelegramRound: return u"480×480 1:1 Center Crop · H.264 + AAC · Circle Ready"_q;
	case ExportPreset::VideoSticker: return u"512px VP9 WebM · Max 3.0s · No Audio · ≤256 KB Target"_q;
	case ExportPreset::Shorts916: return u"720×1280 9:16 · Blurred BG Fill · H.264 + AAC"_q;
	case ExportPreset::AnimatedGif: return u"480px · 2-Pass PaletteGen · 15 FPS Looping GIF"_q;
	}
	return QString();
}

[[nodiscard]] bool ProbeMedia(const QString &path, Clip &out) {
	out.path = path;
	out.label = QFileInfo(path).completeBaseName();
	const auto ffprobe = FindTool(u"ffprobe"_q);
	if (ffprobe.isEmpty()) {
		out.sourceDuration = 5.0;
		out.trimStart = 0.0;
		out.trimEnd = 5.0;
		return true;
	}
	QProcess p;
	p.start(ffprobe, {
		u"-v"_q, u"error"_q,
		u"-show_entries"_q, u"format=duration:stream=codec_type,width,height"_q,
		u"-of"_q, u"default=noprint_wrappers=1"_q,
		path,
	});
	if (!p.waitForFinished(8000) || p.exitCode() != 0) {
		return false;
	}
	const auto text = QString::fromUtf8(p.readAllStandardOutput());
	double dur = 0.0;
	bool hasAudio = false;
	int w = 0, h = 0;
	for (const auto &line : text.split('\n', Qt::SkipEmptyParts)) {
		if (line.startsWith(u"duration="_q)) {
			dur = std::max(dur, line.mid(9).toDouble());
		} else if (line == u"codec_type=audio"_q) {
			hasAudio = true;
		} else if (line.startsWith(u"width="_q) && w == 0) {
			w = line.mid(6).toInt();
		} else if (line.startsWith(u"height="_q) && h == 0) {
			h = line.mid(7).toInt();
		}
	}
	if (dur <= 0.05) {
		dur = 3.0;
	}
	out.sourceDuration = dur;
	out.trimStart = 0.0;
	out.trimEnd = dur;
	out.hasAudio = hasAudio;
	out.width = (w > 0) ? w : 1280;
	out.height = (h > 0) ? h : 720;
	return true;
}

[[nodiscard]] QImage ExtractPreviewFrame(const QString &path, double sourceTimeSec, int maxW = 720) {
	const auto ffmpeg = FindTool(u"ffmpeg"_q);
	if (ffmpeg.isEmpty() || path.isEmpty()) {
		return QImage();
	}
	QProcess p;
	p.start(ffmpeg, {
		u"-hide_banner"_q, u"-loglevel"_q, u"error"_q,
		u"-ss"_q, QString::number(std::max(0.0, sourceTimeSec), 'f', 2),
		u"-i"_q, path,
		u"-frames:v"_q, u"1"_q,
		u"-vf"_q, u"scale='min(%1,iw)':-2"_q.arg(maxW),
		u"-f"_q, u"image2pipe"_q,
		u"-vcodec"_q, u"png"_q,
		u"-"_q,
	});
	if (!p.waitForFinished(5000) || p.exitCode() != 0) {
		return QImage();
	}
	QImage img;
	img.loadFromData(p.readAllStandardOutput(), "PNG");
	return img;
}

[[nodiscard]] QString AtempoChain(double speed) {
	speed = std::clamp(speed, 0.25, 4.0);
	QStringList parts;
	double rem = speed;
	while (rem > 2.0) {
		parts << u"atempo=2.0"_q;
		rem /= 2.0;
	}
	while (rem < 0.5) {
		parts << u"atempo=0.5"_q;
		rem /= 0.5;
	}
	parts << u"atempo=%1"_q.arg(rem, 0, 'f', 3);
	return parts.join(',');
}

[[nodiscard]] QString BuildVideoFxFilter(const Project &proj) {
	QStringList vf;
	switch (proj.transformMode) {
	case 1: vf << u"hflip"_q; break;
	case 2: vf << u"transpose=1"_q; break;
	case 3: vf << u"hflip,vflip"_q; break;
	case 4: vf << u"transpose=2"_q; break;
	default: break;
	}
	if (proj.brightness != 0 || proj.contrast != 0 || proj.saturation != 0) {
		const double b = proj.brightness / 100.0;
		const double c = 1.0 + proj.contrast / 100.0;
		const double s = std::max(0.0, 1.0 + proj.saturation / 100.0);
		vf << u"eq=brightness=%1:contrast=%2:saturation=%3"_q
			.arg(b, 0, 'f', 2).arg(c, 0, 'f', 2).arg(s, 0, 'f', 2);
	}
	switch (proj.look) {
	case LookPreset::None: break;
	case LookPreset::Cinematic:
		vf << u"eq=contrast=1.14:saturation=1.18:brightness=-0.02,colorbalance=rs=-0.06:bs=0.10:rh=0.08:bh=-0.05"_q;
		break;
	case LookPreset::CyberNeon:
		vf << u"eq=contrast=1.22:saturation=1.55,hue=h=12,colorbalance=bs=0.18:rm=0.10:bm=0.16"_q;
		break;
	case LookPreset::VhsSignal:
		vf << u"eq=contrast=1.10:saturation=1.25,rgbashift=rh=-4:bh=4,noise=alls=18:allf=t+u"_q;
		break;
	case LookPreset::PsxRetro:
		vf << u"scale=320:-2:flags=neighbor,scale=iw*3:-2:flags=neighbor,eq=contrast=1.15:saturation=1.2"_q;
		break;
	case LookPreset::DeepGlow:
		vf << u"split[g0][g1];[g1]eq=brightness=0.08:contrast=1.25,gblur=sigma=12[gb];[g0][gb]blend=all_mode=screen:all_opacity=0.45"_q;
		break;
	case LookPreset::Thermal:
		vf << u"hue=s=0,lutrgb=r='clip(val*1.8,0,255)':g='clip(abs(val-128)*2,0,255)':b='clip((255-val)*1.6,0,255)'"_q;
		break;
	case LookPreset::BwFilm:
		vf << u"hue=s=0,eq=contrast=1.28:brightness=-0.03,noise=alls=12:allf=t"_q;
		break;
	case LookPreset::VintageWarm:
		vf << u"colorchannelmixer=.393:.769:.189:0:.349:.686:.168:0:.272:.534:.131,eq=contrast=1.08:brightness=0.02"_q;
		break;
	case LookPreset::HighContrast:
		vf << u"eq=contrast=1.35:saturation=1.32:gamma=0.95"_q;
		break;
	}
	if (proj.chromaticSplit && proj.look != LookPreset::VhsSignal) {
		vf << u"rgbashift=rh=-5:bh=5:rv=1:bv=-1"_q;
	}
	if (proj.filmGrain && proj.look != LookPreset::VhsSignal && proj.look != LookPreset::BwFilm) {
		vf << u"noise=alls=14:allf=t+u"_q;
	}
	if (proj.vignette) {
		vf << u"vignette=PI/4"_q;
	}
	if (proj.posterizeFps > 0) {
		vf << u"fps=%1"_q.arg(proj.posterizeFps);
	}
	if (proj.titlePosition > 0 && !proj.titleText.trimmed().isEmpty()) {
		auto safe = proj.titleText.trimmed();
		safe.replace('\\', u"\\\\"_q);
		safe.replace(':', u"\\:"_q);
		safe.replace('\'', u"\\'"_q);
		safe.replace('%', u"\\%"_q);
		const auto yExpr = (proj.titlePosition == 1)
			? u"h*0.08"_q
			: (proj.titlePosition == 2)
			? u"(h-text_h)/2"_q
			: u"h-text_h-h*0.09"_q;
		const auto color = (proj.titleStyle == 1)
			? u"yellow"_q
			: (proj.titleStyle == 2)
			? u"0x00e5ff"_q
			: u"white"_q;
		vf << u"drawtext=text='%1':fontcolor=%2:fontsize=h/14:borderw=4:bordercolor=black:x=(w-text_w)/2:y=%3"_q
			.arg(safe, color, yExpr);
	}
	return vf.join(',');
}

[[nodiscard]] QString BuildMemeVoiceFilter(AudioPreset preset) {
	switch (preset) {
	case AudioPreset::Clean:
		return QString();
	case AudioPreset::StudioVoice:
		return u"highpass=f=80,acompressor=threshold=-18dB:ratio=3:attack=5:release=60,equalizer=f=3200:t=q:w=1.2:g=3,alimiter=limit=0.95"_q;
	case AudioPreset::BassBoost:
		return u"bass=g=14:f=95:w=0.6,acompressor=threshold=-14dB:ratio=4,alimiter=limit=0.92"_q;
	case AudioPreset::SafeEarrape:
		return u"bass=g=20:f=110,volume=12dB,acrusher=bits=6:mode=log,alimiter=limit=0.88"_q;
	case AudioPreset::Chipmunk:
		return u"asetrate=44100*1.45,aresample=44100,atempo=0.69,alimiter=limit=0.95"_q;
	case AudioPreset::DemonDeep:
		return u"asetrate=44100*0.70,aresample=44100,atempo=1.42,bass=g=8:f=90,alimiter=limit=0.95"_q;
	case AudioPreset::Robot:
		return u"afftfilt=real='hypot(re,im)*sin(0)':imag='hypot(re,im)*cos(0)',aecho=0.8:0.88:12:0.5,alimiter=limit=0.92"_q;
	case AudioPreset::Telephone:
		return u"highpass=f=350,lowpass=f=3100,acompressor=threshold=-20dB:ratio=5,alimiter=limit=0.92"_q;
	case AudioPreset::CaveEcho:
		return u"aecho=0.8:0.88:180|360:0.45|0.25,lowpass=f=4500,alimiter=limit=0.95"_q;
	case AudioPreset::SlowedReverb:
		return u"asetrate=44100*0.86,aresample=44100,aecho=0.8:0.85:90|180:0.35|0.2,alimiter=limit=0.95"_q;
	case AudioPreset::Bitcrusher8Bit:
		return u"acrusher=bits=5:samples=6:mode=lin,alimiter=limit=0.92"_q;
	case AudioPreset::Underwater:
		return u"lowpass=f=420,aecho=0.6:0.7:60:0.35,alimiter=limit=0.95"_q;
	case AudioPreset::Megaphone:
		return u"highpass=f=500,lowpass=f=2800,volume=8dB,acrusher=bits=8:mode=log,alimiter=limit=0.90"_q;
	}
	return QString();
}

[[nodiscard]] QString TransitionXfadeName(TransitionKind t) {
	switch (t) {
	case TransitionKind::Cut: return QString();
	case TransitionKind::Crossfade: return u"fade"_q;
	case TransitionKind::FadeBlack: return u"fadeblack"_q;
	case TransitionKind::SlideLeft: return u"slideleft"_q;
	case TransitionKind::WipeLeft: return u"wipeleft"_q;
	case TransitionKind::CircleOpen: return u"circleopen"_q;
	}
	return QString();
}

[[nodiscard]] QString RenderProject(
		const Project &proj,
		const QString &customOutPath,
		QString *errorOut) {
	const auto ffmpeg = FindTool(u"ffmpeg"_q);
	if (ffmpeg.isEmpty()) {
		if (errorOut) *errorOut = u"ffmpeg not found in PATH."_q;
		return QString();
	}
	if (proj.clips.empty()) {
		if (errorOut) *errorOut = u"Add at least one video clip to the timeline."_q;
		return QString();
	}

	int outW = 1280;
	int outH = 720;
	const auto &first = proj.clips.front();
	if (proj.exportPreset == ExportPreset::TelegramRound) {
		outW = 480;
		outH = 480;
	} else if (proj.exportPreset == ExportPreset::VideoSticker) {
		outW = (first.width >= first.height) ? 512 : std::max(64, (int(std::lround(double(first.width) * 512 / std::max(1, first.height))) & ~1));
		outH = (first.width >= first.height) ? std::max(64, (int(std::lround(double(first.height) * 512 / std::max(1, first.width))) & ~1)) : 512;
	} else if (proj.exportPreset == ExportPreset::Shorts916) {
		outW = 720;
		outH = 1280;
	} else if (proj.exportPreset == ExportPreset::AnimatedGif) {
		outW = 480;
		outH = std::max(64, (int(std::lround(double(first.height) * 480 / std::max(1, first.width))) & ~1));
	} else {
		const auto scale = (std::max(first.width, first.height) > 1280)
			? (1280.0 / std::max(first.width, first.height))
			: 1.0;
		outW = std::max(64, int(std::lround(first.width * scale)) & ~1);
		outH = std::max(64, int(std::lround(first.height * scale)) & ~1);
	}

	const int effOrigVol = proj.muteClipAudio ? 0 : proj.origVolumePct;
	const bool hasBgm = !proj.muteBgm && !proj.bgmPath.isEmpty() && QFileInfo::exists(proj.bgmPath);
	const auto wantAudio = (proj.exportPreset != ExportPreset::VideoSticker)
		&& (proj.exportPreset != ExportPreset::AnimatedGif)
		&& ((effOrigVol > 0) || hasBgm);

	QStringList args;
	args << u"-y"_q << u"-hide_banner"_q << u"-loglevel"_q << u"error"_q;
	for (const auto &clip : proj.clips) {
		args << u"-ss"_q << QString::number(clip.trimStart, 'f', 3)
			<< u"-to"_q << QString::number(clip.trimEnd, 'f', 3)
			<< u"-i"_q << clip.path;
	}
	const int bgmInputIdx = hasBgm ? int(proj.clips.size()) : -1;
	if (bgmInputIdx >= 0) {
		args << u"-stream_loop"_q << u"-1"_q << u"-i"_q << proj.bgmPath;
	}

	QStringList fc;
	const int n = int(proj.clips.size());
	const auto xfadeName = TransitionXfadeName(proj.transition);
	const auto useXfade = (n > 1 && !xfadeName.isEmpty());
	const double transDur = std::clamp(proj.transitionDur, 0.15, 1.5);

	for (int i = 0; i != n; ++i) {
		const auto &c = proj.clips[i];
		QString vChain;
		if (proj.exportPreset == ExportPreset::TelegramRound) {
			vChain = u"[%1:v]setpts=(PTS-STARTPTS)/%2,fps=30,scale=%3:%4:force_original_aspect_ratio=increase,crop=%3:%4,setsar=1,format=yuv420p[v%1]"_q
				.arg(i).arg(c.speed, 0, 'f', 3).arg(outW).arg(outH);
		} else if (proj.exportPreset == ExportPreset::Shorts916) {
			vChain = u"[%1:v]setpts=(PTS-STARTPTS)/%2,fps=30,split[bg%1][fg%1];"
				"[bg%1]scale=%3:%4:force_original_aspect_ratio=increase,crop=%3:%4,boxblur=20:2[bgb%1];"
				"[fg%1]scale=%3:%4:force_original_aspect_ratio=decrease[fgs%1];"
				"[bgb%1][fgs%1]overlay=(W-w)/2:(H-h)/2,setsar=1,format=yuv420p[v%1]"_q
				.arg(i).arg(c.speed, 0, 'f', 3).arg(outW).arg(outH);
		} else {
			vChain = u"[%1:v]setpts=(PTS-STARTPTS)/%2,fps=30,scale=%3:%4:force_original_aspect_ratio=decrease,pad=%3:%4:(ow-iw)/2:(oh-ih)/2:black,setsar=1,format=yuv420p[v%1]"_q
				.arg(i).arg(c.speed, 0, 'f', 3).arg(outW).arg(outH);
		}
		fc << vChain;

		if (wantAudio) {
			if (c.hasAudio && effOrigVol > 0) {
				fc << u"[%1:a]asetpts=PTS-STARTPTS,%2,aresample=44100,aformat=channel_layouts=stereo,volume=%3[a%1]"_q
					.arg(i).arg(AtempoChain(c.speed)).arg(effOrigVol / 100.0, 0, 'f', 2);
			} else {
				fc << u"anullsrc=r=44100:cl=stereo,atrim=0:%2[a%1]"_q
					.arg(i).arg(c.outputDuration(), 0, 'f', 3);
			}
		}
	}

	QString vCur = u"[v0]"_q;
	QString aCur = u"[a0]"_q;
	if (n > 1) {
		if (useXfade) {
			double offset = proj.clips[0].outputDuration();
			for (int i = 1; i != n; ++i) {
				const double d = std::min(transDur, std::min(offset * 0.45, proj.clips[i].outputDuration() * 0.45));
				const double off = std::max(0.0, offset - d);
				const auto vNext = (i == n - 1) ? u"[vcat]"_q : u"[vx%1]"_q.arg(i);
				fc << u"%1[v%2]xfade=transition=%3:duration=%4:offset=%5%6"_q
					.arg(vCur).arg(i).arg(xfadeName).arg(d, 0, 'f', 3).arg(off, 0, 'f', 3).arg(vNext);
				vCur = vNext;
				if (wantAudio) {
					const auto aNext = (i == n - 1) ? u"[acat]"_q : u"[ax%1]"_q.arg(i);
					fc << u"%1[a%2]acrossfade=d=%3:c1=tri:c2=tri%4"_q
						.arg(aCur).arg(i).arg(d, 0, 'f', 3).arg(aNext);
					aCur = aNext;
				}
				offset = off + proj.clips[i].outputDuration();
			}
		} else {
			QString inputs;
			for (int i = 0; i != n; ++i) {
				inputs += u"[v%1]"_q.arg(i);
				if (wantAudio) inputs += u"[a%1]"_q.arg(i);
			}
			fc << u"%1concat=n=%2:v=1:a=%3[vcat]%4"_q
				.arg(inputs).arg(n).arg(wantAudio ? 1 : 0).arg(wantAudio ? u"[acat]"_q : QString());
			vCur = u"[vcat]"_q;
			aCur = u"[acat]"_q;
		}
	}

	const auto fx = BuildVideoFxFilter(proj);
	if (!fx.isEmpty()) {
		fc << u"%1%2[vfx]"_q.arg(vCur, fx);
		vCur = u"[vfx]"_q;
	}

	if (wantAudio) {
		const auto voiceFx = BuildMemeVoiceFilter(proj.audioPreset);
		if (!voiceFx.isEmpty()) {
			fc << u"%1%2[afx]"_q.arg(aCur, voiceFx);
			aCur = u"[afx]"_q;
		}
		if (bgmInputIdx >= 0) {
			fc << u"[%1:a]aresample=44100,aformat=channel_layouts=stereo,volume=%2[bgm]"_q
				.arg(bgmInputIdx).arg(proj.bgmVolumePct / 100.0, 0, 'f', 2);
			fc << u"%1[bgm]amix=inputs=2:duration=first:dropout_transition=2,alimiter=limit=0.95[amix]"_q
				.arg(aCur);
			aCur = u"[amix]"_q;
		}
	}

	if (proj.exportPreset == ExportPreset::AnimatedGif) {
		fc << u"%1fps=15,split[g0][g1];[g0]palettegen[p];[g1][p]paletteuse[vgif]"_q.arg(vCur);
		vCur = u"[vgif]"_q;
	}

	const auto ext = (proj.exportPreset == ExportPreset::VideoSticker)
		? u"webm"_q
		: (proj.exportPreset == ExportPreset::AnimatedGif)
		? u"gif"_q
		: u"mp4"_q;
	const auto outPath = customOutPath.isEmpty()
		? QDir(OutputDir()).filePath(u"xogram-filmcraft-%1.%2"_q.arg(QDateTime::currentMSecsSinceEpoch()).arg(ext))
		: customOutPath;

	args << u"-filter_complex"_q << fc.join(';');
	args << u"-map"_q << vCur;
	if (wantAudio) {
		args << u"-map"_q << aCur;
	}

	if (proj.exportPreset == ExportPreset::VideoSticker) {
		args << u"-t"_q << u"2.99"_q
			<< u"-an"_q
			<< u"-c:v"_q << u"libvpx-vp9"_q
			<< u"-b:v"_q << u"550k"_q
			<< u"-crf"_q << u"32"_q
			<< u"-deadline"_q << u"good"_q;
	} else if (proj.exportPreset == ExportPreset::AnimatedGif) {
		args << u"-an"_q;
	} else {
		args << u"-c:v"_q << u"libx264"_q
			<< u"-preset"_q << u"veryfast"_q
			<< u"-crf"_q << u"22"_q
			<< u"-pix_fmt"_q << u"yuv420p"_q
			<< u"-movflags"_q << u"+faststart"_q;
		if (wantAudio) {
			args << u"-c:a"_q << u"aac"_q << u"-b:a"_q << u"128k"_q;
		} else {
			args << u"-an"_q;
		}
	}
	args << outPath;

	QProcess p;
	p.start(ffmpeg, args);
	if (!p.waitForFinished(kFfmpegTimeoutMs) || p.exitCode() != 0 || !QFileInfo::exists(outPath)) {
		if (errorOut) {
			const auto err = QString::fromUtf8(p.readAllStandardError()).trimmed();
			*errorOut = err.isEmpty() ? u"ffmpeg export failed."_q : err.right(400);
		}
		return QString();
	}
	return outPath;
}

// ============================================================================
// ArtCraft / FilmCraft QSS Dark Pro Chrome
// ============================================================================

[[nodiscard]] QString FilmCraftStyleSheet() {
	return QStringLiteral(R"(
QWidget {
	background-color: #1e1e21;
	color: #e6e6eb;
	font-size: 12px;
}
QFrame#TopBar {
	background-color: #18181b;
	border-bottom: 1px solid #34343c;
}
QFrame#PanelCard {
	background-color: #1e1e21;
	border: 1px solid #32323a;
	border-radius: 3px;
}
QFrame#MonitorCard {
	background-color: #141416;
	border: 1px solid #2b82f6;
	border-radius: 3px;
}
QFrame#PanelHeader {
	background-color: #242429;
	border-bottom: 1px solid #32323a;
}
QLabel#PanelTitle {
	background: transparent;
	color: #d0d0da;
	font-weight: 600;
	font-size: 11px;
	letter-spacing: 0.4px;
}
QLabel#BlueReadout {
	background: transparent;
	color: #52a8ff;
	font-family: monospace;
	font-weight: 700;
	font-size: 13px;
}
QLabel#Muted {
	background: transparent;
	color: #9696a2;
	font-size: 11px;
}
QPushButton {
	background-color: #28282e;
	color: #e2e2ea;
	border: 1px solid #3a3a44;
	border-radius: 4px;
	padding: 4px 10px;
}
QPushButton:hover {
	background-color: #34343d;
	border-color: #4a4a57;
}
QPushButton:pressed {
	background-color: #3e3e48;
}
QPushButton:checked {
	background-color: #2b82f6;
	border-color: #3b93ff;
	color: #ffffff;
	font-weight: 600;
}
QPushButton#AccentBtn {
	background-color: #2b82f6;
	border: 1px solid #3b93ff;
	color: #ffffff;
	font-weight: 600;
	padding: 5px 14px;
}
QPushButton#AccentBtn:hover {
	background-color: #3b8ef8;
}
QPushButton#WorkspaceTab {
	background: transparent;
	border: none;
	border-bottom: 2px solid transparent;
	border-radius: 0px;
	color: #9a9aa6;
	padding: 6px 10px;
	font-weight: 500;
}
QPushButton#WorkspaceTab:hover {
	color: #ffffff;
}
QPushButton#WorkspaceTab:checked {
	background: transparent;
	color: #ffffff;
	border-bottom: 2px solid #2b82f6;
	font-weight: 600;
}
QPushButton#TransportBtn {
	background-color: #25252b;
	border: 1px solid #363640;
	border-radius: 4px;
	min-width: 28px;
	min-height: 24px;
	padding: 2px 6px;
}
QPushButton#TransportBtn:hover {
	background-color: #34343d;
}
QPushButton#TransportBtn:checked {
	background-color: #2b82f6;
	border-color: #3b93ff;
}
QTabWidget::pane {
	border: none;
	background-color: #1e1e21;
}
QTabBar::tab {
	background-color: #242429;
	color: #9898a6;
	padding: 6px 12px;
	border: none;
	border-bottom: 2px solid transparent;
	font-weight: 500;
}
QTabBar::tab:hover {
	color: #e6e6eb;
}
QTabBar::tab:selected {
	background-color: #1e1e21;
	color: #ffffff;
	border-bottom: 2px solid #2b82f6;
	font-weight: 600;
}
QListWidget {
	background-color: #19191c;
	border: 1px solid #2f2f37;
	border-radius: 3px;
	outline: none;
}
QListWidget::item {
	padding: 6px 8px;
	border-bottom: 1px solid #24242a;
}
QListWidget::item:hover {
	background-color: #26262d;
}
QListWidget::item:selected {
	background-color: #253d63;
	color: #ffffff;
}
QComboBox, QLineEdit, QDoubleSpinBox {
	background-color: #26262c;
	color: #e6e6eb;
	border: 1px solid #393943;
	border-radius: 4px;
	padding: 4px 7px;
	selection-background-color: #2b82f6;
}
QComboBox:focus, QLineEdit:focus, QDoubleSpinBox:focus {
	border-color: #2b82f6;
}
QDoubleSpinBox {
	color: #52a8ff;
	font-weight: 600;
}
QSlider::groove:horizontal {
	height: 4px;
	background: #303038;
	border-radius: 2px;
}
QSlider::sub-page:horizontal {
	background: #2b82f6;
	border-radius: 2px;
}
QSlider::handle:horizontal {
	background: #e6e6eb;
	border: 1px solid #2b82f6;
	width: 12px;
	height: 12px;
	margin: -4px 0;
	border-radius: 6px;
}
QCheckBox {
	spacing: 6px;
	color: #d8d8e2;
}
QCheckBox::indicator {
	width: 14px;
	height: 14px;
	border-radius: 3px;
	border: 1px solid #484854;
	background: #25252b;
}
QCheckBox::indicator:checked {
	background: #2b82f6;
	border-color: #3b93ff;
}
QProgressBar {
	background-color: #25252b;
	border: 1px solid #353540;
	border-radius: 3px;
	text-align: center;
	color: #ffffff;
	height: 16px;
}
QProgressBar::chunk {
	background-color: #2b82f6;
	border-radius: 2px;
}
QSplitter::handle {
	background-color: #111113;
}
QScrollArea {
	border: none;
	background: transparent;
}
)");
}

// ============================================================================
// Program Monitor Widget (Live Frame + Safe Guides + Title Preview)
// ============================================================================

class ProgramMonitor final : public QWidget {
public:
	explicit ProgramMonitor(QWidget *parent) : QWidget(parent) {
		setMinimumSize(360, 240);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	}

	void setFrame(const QImage &img) {
		_frame = img;
		update();
	}

	[[nodiscard]] const QImage &currentFrame() const {
		return _frame;
	}

	void setOverlayInfo(
			const QString &title,
			int titlePos,
			int titleStyle,
			ExportPreset exportPreset,
			const QString &fxBadge) {
		_title = title;
		_titlePos = titlePos;
		_titleStyle = titleStyle;
		_exportPreset = exportPreset;
		_fxBadge = fxBadge;
		update();
	}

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
			auto f = font();
			f.setPointSize(11);
			p.setFont(f);
			p.drawText(stage, Qt::AlignCenter, u"Program Monitor\nImport a video clip (+ Media) to start editing"_q);
			return;
		}

		// Compute target frame aspect box
		double aspect = double(_frame.width()) / std::max(1, _frame.height());
		if (_exportPreset == ExportPreset::TelegramRound) {
			aspect = 1.0;
		} else if (_exportPreset == ExportPreset::Shorts916) {
			aspect = 9.0 / 16.0;
		}
		int dw = stage.width();
		int dh = int(std::round(dw / aspect));
		if (dh > stage.height()) {
			dh = stage.height();
			dw = int(std::round(dh * aspect));
		}
		const QRect target(
			stage.center().x() - dw / 2,
			stage.center().y() - dh / 2,
			dw,
			dh);

		// Draw frame (crop-fill for Round, blurred-style backdrop for Shorts, contain otherwise)
		p.save();
		p.setClipRect(target);
		if (_exportPreset == ExportPreset::TelegramRound) {
			const auto scaled = _frame.scaled(target.size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
			const QPoint off((target.width() - scaled.width()) / 2, (target.height() - scaled.height()) / 2);
			p.drawImage(target.topLeft() + off, scaled);
		} else if (_exportPreset == ExportPreset::Shorts916) {
			// Dim blurred-feel BG + centered sharp FG
			p.fillRect(target, QColor(0x16, 0x19, 0x22));
			p.setOpacity(0.32);
			const auto bg = _frame.scaled(target.size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
			p.drawImage(target.topLeft() + QPoint((target.width() - bg.width()) / 2, (target.height() - bg.height()) / 2), bg);
			p.setOpacity(1.0);
			const auto fg = _frame.scaled(target.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
			p.drawImage(target.center() - QPoint(fg.width() / 2, fg.height() / 2), fg);
		} else {
			p.fillRect(target, Qt::black);
			const auto fg = _frame.scaled(target.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
			p.drawImage(target.center() - QPoint(fg.width() / 2, fg.height() / 2), fg);
		}

		// Live title overlay preview
		if (_titlePos > 0 && !_title.trimmed().isEmpty()) {
			auto tf = font();
			tf.setBold(true);
			tf.setPixelSize(std::clamp(target.height() / 13, 12, 28));
			p.setFont(tf);
			const int flags = Qt::AlignHCenter | ((_titlePos == 1) ? Qt::AlignTop : (_titlePos == 2) ? Qt::AlignVCenter : Qt::AlignBottom);
			const auto textBox = target.adjusted(10, 14, -10, -14);
			p.setPen(Qt::black);
			for (const auto &d : { QPoint(-2, 0), QPoint(2, 0), QPoint(0, -2), QPoint(0, 2) }) {
				p.drawText(textBox.translated(d), flags, _title.trimmed());
			}
			p.setPen((_titleStyle == 1) ? QColor(0xff, 0xe8, 0x3b) : (_titleStyle == 2) ? QColor(0x00, 0xe5, 0xff) : Qt::white);
			p.drawText(textBox, flags, _title.trimmed());
		}
		p.restore();

		// Safe-zone guide border
		if (_exportPreset == ExportPreset::TelegramRound) {
			p.setPen(QPen(QColor(0x3b, 0x9e, 0xff, 210), 1.6, Qt::DashLine));
			p.setBrush(Qt::NoBrush);
			p.drawEllipse(target.adjusted(2, 2, -2, -2));
		} else {
			p.setPen(QPen(QColor(0x38, 0x38, 0x44), 1));
			p.setBrush(Qt::NoBrush);
			p.drawRect(target);
		}

		// Active FX pill in top-left of monitor
		if (!_fxBadge.isEmpty()) {
			auto bf = font();
			bf.setPixelSize(11);
			bf.setBold(true);
			p.setFont(bf);
			const int bw = QFontMetrics(bf).horizontalAdvance(_fxBadge) + 16;
			const QRect pill(stage.left() + 6, stage.top() + 4, bw, 20);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0x18, 0x23, 0x38, 220));
			p.drawRoundedRect(pill, 4, 4);
			p.setPen(QColor(0x63, 0xb3, 0xff));
			p.drawText(pill, Qt::AlignCenter, _fxBadge);
		}
	}

private:
	QImage _frame;
	QString _title;
	int _titlePos = 3;
	int _titleStyle = 0;
	ExportPreset _exportPreset = ExportPreset::Mp4Standard;
	QString _fxBadge;
};

// ============================================================================
// Multi-Track Interactive FilmCraft Timeline Widget
// ============================================================================

class FilmCraftTimeline final : public QWidget {
public:
	FilmCraftTimeline(
		QWidget *parent,
		Project *proj,
		Fn<void()> onPlayheadMoved,
		Fn<void()> onClipChanged,
		Fn<void(int clipIndex, double splitSecInClip)> onRazorSlice,
		Fn<void()> onAddBgm)
	: QWidget(parent)
	, _proj(proj)
	, _onPlayhead(std::move(onPlayheadMoved))
	, _onClipChanged(std::move(onClipChanged))
	, _onRazorSlice(std::move(onRazorSlice))
	, _onAddBgm(std::move(onAddBgm)) {
		setMinimumHeight(206);
		setMouseTracking(true);
	}

	void setTool(TimelineTool t) {
		_tool = t;
		setCursor((_tool == TimelineTool::Razor) ? Qt::SplitHCursor : Qt::ArrowCursor);
		update();
	}

	void setZoom(double pxPerSec) {
		_pxPerSec = std::clamp(pxPerSec, 18.0, 220.0);
		update();
	}

	[[nodiscard]] double zoom() const {
		return _pxPerSec;
	}

	void fitToWindow() {
		const double total = std::max(3.0, _proj->totalDuration());
		const double trackW = std::max(120.0, double(width() - kHeaderW - 24));
		_pxPerSec = std::clamp(trackW / total, 18.0, 180.0);
		_scrollSec = 0.0;
		update();
	}

protected:
	static constexpr int kHeaderW = 156;
	static constexpr int kRulerH = 26;
	static constexpr int kV1H = 56;
	static constexpr int kT1H = 30;
	static constexpr int kA1H = 44;
	static constexpr int kA2H = 40;

	[[nodiscard]] double xToTime(int x) const {
		return std::max(0.0, _scrollSec + double(x - kHeaderW) / _pxPerSec);
	}

	[[nodiscard]] int timeToX(double t) const {
		return kHeaderW + int(std::round((t - _scrollSec) * _pxPerSec));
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
		if (pt.x() < kHeaderW || pt.y() < kRulerH || pt.y() > kRulerH + kV1H) {
			return h;
		}
		double acc = 0.0;
		for (int i = 0; i < int(_proj->clips.size()); ++i) {
			const double d = _proj->clips[i].outputDuration();
			const int x0 = timeToX(acc);
			const int x1 = timeToX(acc + d);
			const QRect r(x0, kRulerH + 4, std::max(8, x1 - x0 - 2), kV1H - 8);
			if (r.contains(pt)) {
				h.index = i;
				h.clipStart = acc;
				h.clipDur = d;
				h.rect = r;
				h.nearLeft = (pt.x() - r.left() <= 7) && r.width() >= 20;
				h.nearRight = (r.right() - pt.x() <= 7) && r.width() >= 20;
				return h;
			}
			acc += d;
		}
		return h;
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.fillRect(rect(), QColor(0x16, 0x16, 0x19));

		const int yV1 = kRulerH;
		const int yT1 = yV1 + kV1H;
		const int yA1 = yT1 + kT1H;
		const int yA2 = yA1 + kA1H;
		const int trackAreaW = std::max(0, width() - kHeaderW);

		// 1. Track lane alternating dark backgrounds
		p.fillRect(kHeaderW, yV1, trackAreaW, kV1H, QColor(0x1a, 0x1a, 0x1e));
		p.fillRect(kHeaderW, yT1, trackAreaW, kT1H, QColor(0x17, 0x17, 0x1b));
		p.fillRect(kHeaderW, yA1, trackAreaW, kA1H, QColor(0x1a, 0x1a, 0x1e));
		p.fillRect(kHeaderW, yA2, trackAreaW, kA2H, QColor(0x17, 0x17, 0x1b));

		// Horizontal track dividers
		p.setPen(QColor(0x28, 0x28, 0x30));
		for (int y : { yV1, yT1, yA1, yA2, yA2 + kA2H }) {
			p.drawLine(0, y, width(), y);
		}

		// 2. Time Ruler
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
			// Minor half-tick
			const int xMid = timeToX(t + secStep * 0.5);
			if (xMid > kHeaderW && xMid < width()) {
				p.setPen(QColor(0x3a, 0x3a, 0x45));
				p.drawLine(xMid, kRulerH - 5, xMid, kRulerH - 1);
			}
		}

		// 3. Draw Clips on V1 & Audio Waveforms on A1
		p.save();
		p.setClipRect(kHeaderW, kRulerH, trackAreaW, height() - kRulerH);

		double acc = 0.0;
		for (int i = 0; i < int(_proj->clips.size()); ++i) {
			const auto &c = _proj->clips[i];
			const double d = c.outputDuration();
			const int x0 = timeToX(acc);
			const int x1 = timeToX(acc + d);
			const int cw = std::max(8, x1 - x0 - 2);
			const bool sel = (i == _proj->selectedClip);

			// V1 Video Clip Block (ArtCraft steel-blue with crisp top accent strip)
			const QRect vr(x0, yV1 + 4, cw, kV1H - 8);
			p.setPen(QPen(sel ? QColor(0x52, 0xa8, 0xff) : QColor(0x28, 0x3a, 0x58), sel ? 2.0 : 1.0));
			p.setBrush(sel ? c.color.lighter(118) : c.color);
			p.drawRoundedRect(vr, 4, 4);
			// Top highlight strip
			p.fillRect(vr.left() + 1, vr.top() + 1, vr.width() - 2, 4, sel ? QColor(0x7c, 0xc2, 0xff) : c.color.lighter(140));

			// Trim edge grip markers on selected clip
			if (sel && vr.width() > 24) {
				p.fillRect(vr.left() + 2, vr.top() + 12, 3, vr.height() - 20, QColor(255, 255, 255, 190));
				p.fillRect(vr.right() - 4, vr.top() + 12, 3, vr.height() - 20, QColor(255, 255, 255, 190));
			}

			// Clip label + duration + speed badge
			p.setPen(Qt::white);
			auto lf = font();
			lf.setPixelSize(11);
			lf.setBold(true);
			p.setFont(lf);
			p.drawText(vr.adjusted(8, 6, -6, -18), Qt::AlignLeft | Qt::AlignVCenter,
				QFontMetrics(lf).elidedText(c.label, Qt::ElideRight, std::max(10, vr.width() - 14)));
			lf.setBold(false);
			lf.setPixelSize(10);
			p.setFont(lf);
			p.setPen(QColor(225, 236, 255, 210));
			const auto meta = (std::abs(c.speed - 1.0) > 0.02)
				? u"%1s · %2x"_q.arg(d, 0, 'f', 1).arg(c.speed, 0, 'f', 2)
				: u"%1s"_q.arg(d, 0, 'f', 1);
			p.drawText(vr.adjusted(8, 22, -6, -3), Qt::AlignLeft | Qt::AlignVCenter, meta);

			// Transition diamond badge at clip boundary
			if (i > 0 && _proj->transition != TransitionKind::Cut) {
				QPolygonF dia;
				const int mx = x0 - 1;
				const int my = yV1 + kV1H / 2;
				dia << QPointF(mx, my - 7) << QPointF(mx + 7, my) << QPointF(mx, my + 7) << QPointF(mx - 7, my);
				p.setPen(QPen(QColor(0x16, 0x16, 0x19), 1.5));
				p.setBrush(QColor(0xf5, 0xa6, 0x23));
				p.drawPolygon(dia);
			}

			// A1 Audio Block with procedural waveform bars
			const QRect ar(x0, yA1 + 4, cw, kA1H - 8);
			const QColor aCol = (_proj->muteClipAudio || !c.hasAudio) ? QColor(0x32, 0x35, 0x3c) : QColor(0x25, 0x5c, 0x4d);
			p.setPen(QPen(sel ? QColor(0x52, 0xd1, 0xa8) : QColor(0x1d, 0x42, 0x38), 1.0));
			p.setBrush(aCol);
			p.drawRoundedRect(ar, 3, 3);
			if (c.hasAudio && !_proj->muteClipAudio && ar.width() > 12) {
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(0x58, 0xd6, 0xb0, 175));
				const int midY = ar.center().y();
				for (int wx = ar.left() + 3; wx < ar.right() - 3; wx += 4) {
					const double phase = double(wx - ar.left()) * 0.23 + i * 1.7;
					const double amp = 0.25 + 0.75 * std::abs(std::sin(phase) * std::cos(phase * 0.41));
					const int bh = std::max(3, int(amp * (ar.height() - 10)));
					p.drawRect(wx, midY - bh / 2, 2, bh);
				}
			}

			acc += d;
		}

		// T1 Titles & Overdrive FX span bar
		const double total = _proj->totalDuration();
		if (total > 0.05 && (!_proj->titleText.trimmed().isEmpty() || _proj->look != LookPreset::None || _proj->posterizeFps > 0)) {
			const int tx0 = timeToX(0.0);
			const int tx1 = timeToX(total);
			const QRect tr(tx0, yT1 + 4, std::max(14, tx1 - tx0 - 2), kT1H - 8);
			p.setPen(QPen(QColor(0xc4, 0x62, 0x6c), 1));
			p.setBrush(QColor(0x88, 0x3e, 0x47));
			p.drawRoundedRect(tr, 3, 3);
			QStringList tags;
			if (!_proj->titleText.trimmed().isEmpty() && _proj->titlePosition > 0) {
				tags << u"T: \"%1\""_q.arg(_proj->titleText.trimmed());
			}
			if (_proj->look != LookPreset::None) {
				tags << u"FX: %1"_q.arg(LookName(_proj->look));
			}
			if (_proj->posterizeFps > 0) {
				tags << u"%1 FPS"_q.arg(_proj->posterizeFps);
			}
			p.setPen(QColor(0xff, 0xe8, 0xea));
			p.drawText(tr.adjusted(8, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft, tags.join(u"  ·  "_q));
		}

		// A2 BGM / SFX Track bar
		if (!_proj->bgmPath.isEmpty() && total > 0.05) {
			const int bx0 = timeToX(0.0);
			const int bx1 = timeToX(total);
			const QRect br(bx0, yA2 + 4, std::max(14, bx1 - bx0 - 2), kA2H - 8);
			p.setPen(QPen(_proj->muteBgm ? QColor(0x44, 0x44, 0x50) : QColor(0x7c, 0x68, 0xc9), 1));
			p.setBrush(_proj->muteBgm ? QColor(0x2d, 0x2d, 0x34) : QColor(0x46, 0x3b, 0x73));
			p.drawRoundedRect(br, 3, 3);
			if (!_proj->muteBgm && br.width() > 14) {
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(0xa6, 0x94, 0xf5, 130));
				const int midY = br.center().y();
				for (int wx = br.left() + 3; wx < br.right() - 3; wx += 4) {
					const double amp = 0.25 + 0.7 * std::abs(std::sin(wx * 0.14) * std::sin(wx * 0.05));
					const int bh = std::max(2, int(amp * (br.height() - 10)));
					p.drawRect(wx, midY - bh / 2, 2, bh);
				}
			}
			p.setPen(Qt::white);
			p.drawText(br.adjusted(8, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft,
				u"♪ %1 (%2%)"_q.arg(QFileInfo(_proj->bgmPath).fileName()).arg(_proj->bgmVolumePct));
		}

		// Razor hover red guide line
		if (_tool == TimelineTool::Razor && _hoverPos.x() >= kHeaderW && _hoverPos.y() >= yV1 && _hoverPos.y() <= yV1 + kV1H) {
			p.setPen(QPen(QColor(0xff, 0x47, 0x57), 1.5, Qt::DashLine));
			p.drawLine(_hoverPos.x(), yV1, _hoverPos.x(), yA1 + kA1H);
		}
		p.restore();

		// 4. Left Track Headers Column (ArtCraft / FilmCraft style)
		p.fillRect(0, kRulerH, kHeaderW, height() - kRulerH, QColor(0x1f, 0x1f, 0x24));
		p.setPen(QColor(0x34, 0x34, 0x3e));
		p.drawLine(kHeaderW - 1, 0, kHeaderW - 1, height());

		auto drawTrackHeader = [&](int y, int h, const QString &tag, const QString &title, QColor badgeCol, const QString &extra = QString(), bool muted = false) {
			p.fillRect(4, y + 4, 24, h - 8, badgeCol);
			auto bf = font();
			bf.setPixelSize(10);
			bf.setBold(true);
			p.setFont(bf);
			p.setPen(Qt::white);
			p.drawText(QRect(4, y + 4, 24, h - 8), Qt::AlignCenter, tag);
			p.setPen(muted ? QColor(0x70, 0x70, 0x7c) : QColor(0xd8, 0xd8, 0xe2));
			bf.setBold(false);
			p.setFont(bf);
			p.drawText(QRect(34, y, kHeaderW - 66, h), Qt::AlignVCenter | Qt::AlignLeft, title);
			if (!extra.isEmpty()) {
				p.setPen(muted ? QColor(0xff, 0x6b, 0x6b) : QColor(0x8c, 0x8c, 0x9c));
				p.drawText(QRect(kHeaderW - 34, y, 28, h), Qt::AlignCenter, extra);
			}
		};
		drawTrackHeader(yV1, kV1H, u"V1"_q, u"Video"_q, QColor(0x3a, 0x62, 0x9e), u"👁"_q);
		drawTrackHeader(yT1, kT1H, u"T1"_q, u"Titles / FX"_q, QColor(0x88, 0x3e, 0x47));
		drawTrackHeader(yA1, kA1H, u"A1"_q, u"Clip Audio"_q, QColor(0x25, 0x5c, 0x4d), _proj->muteClipAudio ? u"M"_q : u"🔊"_q, _proj->muteClipAudio);
		drawTrackHeader(yA2, kA2H, u"A2"_q, _proj->bgmPath.isEmpty() ? u"+ Music/SFX"_q : u"BGM / SFX"_q, QColor(0x4e, 0x3f, 0x82), _proj->muteBgm ? u"M"_q : u"+"_q, _proj->muteBgm);

		// Ruler left header label
		p.setPen(QColor(0x52, 0xa8, 0xff));
		auto tf = font();
		tf.setFamily(u"monospace"_q);
		tf.setBold(true);
		tf.setPixelSize(11);
		p.setFont(tf);
		p.drawText(QRect(8, 0, kHeaderW - 14, kRulerH), Qt::AlignVCenter | Qt::AlignLeft, FormatTimecode(_proj->playhead));

		// 5. Electric-Blue ArtCraft Pentagon Playhead
		const int px = timeToX(_proj->playhead);
		if (px >= kHeaderW && px <= width()) {
			QPolygonF head;
			head << QPointF(px - 6, 3) << QPointF(px + 6, 3)
				<< QPointF(px + 6, 13) << QPointF(px, 21) << QPointF(px - 6, 13);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0x2b, 0x82, 0xf6));
			p.drawPolygon(head);
			p.setPen(QPen(QColor(0x2b, 0x82, 0xf6), 1.6));
			p.drawLine(px, 21, px, height());
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) {
			return;
		}
		const auto pt = e->pos();
		const int yV1 = kRulerH;
		const int yT1 = yV1 + kV1H;
		const int yA1 = yT1 + kT1H;
		const int yA2 = yA1 + kA1H;

		// Track header quick clicks (A1 mute, A2 add/mute)
		if (pt.x() < kHeaderW) {
			if (pt.y() >= yA1 && pt.y() < yA2) {
				_proj->muteClipAudio = !_proj->muteClipAudio;
				update();
				if (_onClipChanged) _onClipChanged();
				return;
			}
			if (pt.y() >= yA2 && pt.y() < yA2 + kA2H) {
				if (_proj->bgmPath.isEmpty() || pt.x() < kHeaderW - 34) {
					if (_onAddBgm) _onAddBgm();
				} else {
					_proj->muteBgm = !_proj->muteBgm;
					update();
					if (_onClipChanged) _onClipChanged();
				}
				return;
			}
			return;
		}

		// Ruler scrubbing
		if (pt.y() < kRulerH) {
			_dragMode = DragMode::Scrub;
			_proj->playhead = std::clamp(xToTime(pt.x()), 0.0, std::max(0.0, _proj->totalDuration()));
			update();
			if (_onPlayhead) _onPlayhead();
			return;
		}

		// Clip hit test on V1
		const auto hit = hitTestClip(pt);
		if (hit.index >= 0) {
			if (_tool == TimelineTool::Razor) {
				const double clickTime = xToTime(pt.x());
				const double offsetInOut = clickTime - hit.clipStart;
				const auto &c = _proj->clips[hit.index];
				const double splitSrc = c.trimStart + offsetInOut * c.speed;
				if (_onRazorSlice) {
					_onRazorSlice(hit.index, splitSrc);
				}
				return;
			}
			_proj->selectedClip = hit.index;
			if (hit.nearLeft) {
				_dragMode = DragMode::TrimLeft;
				_dragClipIdx = hit.index;
				_dragStartX = pt.x();
				_dragOrigTrim = _proj->clips[hit.index].trimStart;
			} else if (hit.nearRight) {
				_dragMode = DragMode::TrimRight;
				_dragClipIdx = hit.index;
				_dragStartX = pt.x();
				_dragOrigTrim = _proj->clips[hit.index].trimEnd;
			} else {
				_dragMode = DragMode::Scrub;
				_proj->playhead = std::clamp(xToTime(pt.x()), 0.0, std::max(0.0, _proj->totalDuration()));
			}
			update();
			if (_onClipChanged) _onClipChanged();
			if (_dragMode == DragMode::Scrub && _onPlayhead) _onPlayhead();
			return;
		}

		// Clicking anywhere else in tracks scrubs playhead
		_dragMode = DragMode::Scrub;
		_proj->playhead = std::clamp(xToTime(pt.x()), 0.0, std::max(0.0, _proj->totalDuration()));
		update();
		if (_onPlayhead) _onPlayhead();
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		_hoverPos = e->pos();
		if (_dragMode == DragMode::Scrub) {
			_proj->playhead = std::clamp(xToTime(e->pos().x()), 0.0, std::max(0.0, _proj->totalDuration()));
			update();
			if (_onPlayhead) _onPlayhead();
			return;
		}
		if ((_dragMode == DragMode::TrimLeft || _dragMode == DragMode::TrimRight)
			&& _dragClipIdx >= 0 && _dragClipIdx < int(_proj->clips.size())) {
			auto &c = _proj->clips[_dragClipIdx];
			const double dtSrc = (double(e->pos().x() - _dragStartX) / _pxPerSec) * c.speed;
			if (_dragMode == DragMode::TrimLeft) {
				c.trimStart = std::clamp(_dragOrigTrim + dtSrc, 0.0, c.trimEnd - 0.25);
			} else {
				c.trimEnd = std::clamp(_dragOrigTrim + dtSrc, c.trimStart + 0.25, c.sourceDuration);
			}
			update();
			if (_onClipChanged) _onClipChanged();
			return;
		}

		// Hover cursor feedback
		if (_tool == TimelineTool::Razor) {
			setCursor(Qt::SplitHCursor);
			update();
		} else {
			const auto hit = hitTestClip(e->pos());
			setCursor((hit.nearLeft || hit.nearRight) ? Qt::SizeHorCursor : Qt::ArrowCursor);
		}
	}

	void mouseReleaseEvent(QMouseEvent *) override {
		_dragMode = DragMode::None;
		_dragClipIdx = -1;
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
	enum class DragMode { None, Scrub, TrimLeft, TrimRight };

	Project *_proj = nullptr;
	Fn<void()> _onPlayhead;
	Fn<void()> _onClipChanged;
	Fn<void(int, double)> _onRazorSlice;
	Fn<void()> _onAddBgm;
	TimelineTool _tool = TimelineTool::Select;
	double _pxPerSec = 58.0;
	double _scrollSec = 0.0;
	DragMode _dragMode = DragMode::None;
	int _dragClipIdx = -1;
	int _dragStartX = 0;
	double _dragOrigTrim = 0.0;
	QPoint _hoverPos;
};

// ============================================================================
// Full Standalone FilmCraft NLE Window
// ============================================================================

class FilmCraftWindow final : public QWidget {
public:
	FilmCraftWindow(
		std::shared_ptr<Ui::Show> uiShow,
		const QString &initialPath,
		Fn<void(QString, bool, bool)> onExport)
	: QWidget(nullptr)
	, _show(std::move(uiShow))
	, _onExport(std::move(onExport)) {
		setAttribute(Qt::WA_DeleteOnClose);
		setWindowTitle(u"xogram FilmCraft — Video Editor"_q);
		setMinimumSize(1040, 660);
		setStyleSheet(FilmCraftStyleSheet());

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
		const QSize sz(
			std::min(1380, avail.width() - 48),
			std::min(840, avail.height() - 48));
		setGeometry(QRect(avail.center() - QPoint(sz.width() / 2, sz.height() / 2), sz));
		show();
		activateWindow();
	}

protected:
	void keyPressEvent(QKeyEvent *e) override {
		if (qobject_cast<QLineEdit*>(focusWidget())) {
			QWidget::keyPressEvent(e);
			return;
		}
		if (e->key() == Qt::Key_Space) {
			togglePlayback();
			e->accept();
			return;
		}
		if (e->key() == Qt::Key_V) {
			setTool(TimelineTool::Select);
			return;
		}
		if (e->key() == Qt::Key_C && !(e->modifiers() & Qt::ControlModifier)) {
			setTool(TimelineTool::Razor);
			return;
		}
		if ((e->key() == Qt::Key_K && (e->modifiers() & Qt::ControlModifier))
			|| (e->key() == Qt::Key_S && !(e->modifiers() & Qt::ControlModifier))) {
			splitAtPlayhead();
			return;
		}
		if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) {
			deleteSelectedClip();
			return;
		}
		if (e->key() == Qt::Key_Left || e->key() == Qt::Key_J) {
			stepPlayhead((e->modifiers() & Qt::ShiftModifier) ? -1.0 : -0.1);
			return;
		}
		if (e->key() == Qt::Key_Right || e->key() == Qt::Key_L) {
			stepPlayhead((e->modifiers() & Qt::ShiftModifier) ? 1.0 : 0.1);
			return;
		}
		if (e->key() == Qt::Key_K) {
			stopPlayback();
			return;
		}
		if (e->key() == Qt::Key_Home) {
			_proj.playhead = 0.0;
			refreshMonitorFrame();
			_timeline->update();
			return;
		}
		if (e->key() == Qt::Key_End) {
			_proj.playhead = _proj.totalDuration();
			refreshMonitorFrame();
			_timeline->update();
			return;
		}
		QWidget::keyPressEvent(e);
	}

private:
	void buildUi() {
		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(0, 0, 0, 0);
		root->setSpacing(0);

		// ---- 1. Top FilmCraft Menu & Workspace Bar ----
		auto *topBar = new QFrame(this);
		topBar->setObjectName(u"TopBar"_q);
		topBar->setFixedHeight(40);
		auto *tb = new QHBoxLayout(topBar);
		tb->setContentsMargins(10, 4, 10, 4);
		tb->setSpacing(6);

		// FilmCraft Prism Badge
		auto *brand = new QLabel(u"◆  xogram FilmCraft"_q, topBar);
		brand->setStyleSheet(u"background:transparent; color:#52a8ff; font-weight:700; font-size:13px; padding-right:8px;"_q);
		tb->addWidget(brand);

		auto *addVidBtn = new QPushButton(u"+ Media"_q, topBar);
		connect(addVidBtn, &QPushButton::clicked, this, [=] { pickAndAddVideos(); });
		tb->addWidget(addVidBtn);

		auto *addAudBtn = new QPushButton(u"+ Audio/SFX"_q, topBar);
		connect(addAudBtn, &QPushButton::clicked, this, [=] { pickBgmAudio(); });
		tb->addWidget(addAudBtn);

		auto *splitTopBtn = new QPushButton(u"✂ Split"_q, topBar);
		splitTopBtn->setToolTip(u"Split selected clip at playhead (Ctrl+K / S)"_q);
		connect(splitTopBtn, &QPushButton::clicked, this, [=] { splitAtPlayhead(); });
		tb->addWidget(splitTopBtn);

		auto *dupBtn = new QPushButton(u"Duplicate"_q, topBar);
		connect(dupBtn, &QPushButton::clicked, this, [=] { duplicateSelectedClip(); });
		tb->addWidget(dupBtn);

		tb->addStretch(1);

		// Workspace Tabs (FilmCraft / EffectCraft style)
		const QStringList wsNames = { u"Editing"_q, u"Color & FX"_q, u"Audio"_q, u"Export"_q };
		for (int i = 0; i < wsNames.size(); ++i) {
			auto *wbtn = new QPushButton(wsNames[i], topBar);
			wbtn->setObjectName(u"WorkspaceTab"_q);
			wbtn->setCheckable(true);
			connect(wbtn, &QPushButton::clicked, this, [=] { switchWorkspace(i); });
			tb->addWidget(wbtn);
			_wsBtns.push_back(wbtn);
		}

		tb->addStretch(1);

		auto *exportCta = new QPushButton(_onExport ? u"Render & Send"_q : u"Export Video…"_q, topBar);
		exportCta->setObjectName(u"AccentBtn"_q);
		connect(exportCta, &QPushButton::clicked, this, [=] {
			if (_onExport) {
				runExport(false);
			} else {
				runExport(true);
			}
		});
		tb->addWidget(exportCta);
		root->addWidget(topBar);

		// ---- 2. Main Vertical Splitter (Top 3-Panel Dock / Bottom Timeline) ----
		auto *mainSplit = new QSplitter(Qt::Vertical, this);
		mainSplit->setHandleWidth(4);

		auto *upperSplit = new QSplitter(Qt::Horizontal, mainSplit);
		upperSplit->setHandleWidth(4);

		// --- LEFT PANEL: Project Bin / Effects / Audio FX ---
		auto *leftCard = new QFrame(upperSplit);
		leftCard->setObjectName(u"PanelCard"_q);
		leftCard->setMinimumWidth(235);
		auto *leftLay = new QVBoxLayout(leftCard);
		leftLay->setContentsMargins(0, 0, 0, 0);
		leftLay->setSpacing(0);

		_leftTabs = new QTabWidget(leftCard);
		// Tab 1: Project Media Bin
		auto *projPage = new QWidget();
		auto *projLay = new QVBoxLayout(projPage);
		projLay->setContentsMargins(8, 8, 8, 8);
		projLay->setSpacing(6);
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
		auto *binAddV = new QPushButton(u"+ Video"_q, projPage);
		auto *binAddA = new QPushButton(u"+ Music"_q, projPage);
		connect(binAddV, &QPushButton::clicked, this, [=] { pickAndAddVideos(); });
		connect(binAddA, &QPushButton::clicked, this, [=] { pickBgmAudio(); });
		binRow->addWidget(binAddV);
		binRow->addWidget(binAddA);
		projLay->addLayout(binRow);
		_leftTabs->addTab(projPage, u"Project"_q);

		// Tab 2: Effects & Transitions Browser
		auto *fxPage = new QWidget();
		auto *fxLay = new QVBoxLayout(fxPage);
		fxLay->setContentsMargins(8, 8, 8, 8);
		fxLay->setSpacing(6);
		auto *fxLbl1 = new QLabel(u"OVERDRIVE LOOK PRESETS"_q, fxPage);
		fxLbl1->setObjectName(u"PanelTitle"_q);
		fxLay->addWidget(fxLbl1);
		auto *lookList = new QListWidget(fxPage);
		for (int i = 0; i <= int(LookPreset::HighContrast); ++i) {
			lookList->addItem(LookName(LookPreset(i)));
		}
		connect(lookList, &QListWidget::currentRowChanged, this, [=](int row) {
			if (row >= 0) {
				_proj.look = LookPreset(row);
				syncInspector();
				refreshMonitorOverlay();
				_timeline->update();
			}
		});
		fxLay->addWidget(lookList, 2);
		auto *fxLbl2 = new QLabel(u"CLIP TRANSITIONS (XFADE)"_q, fxPage);
		fxLbl2->setObjectName(u"PanelTitle"_q);
		fxLay->addWidget(fxLbl2);
		auto *transList = new QListWidget(fxPage);
		for (int i = 0; i <= int(TransitionKind::CircleOpen); ++i) {
			transList->addItem(TransitionName(TransitionKind(i)));
		}
		connect(transList, &QListWidget::currentRowChanged, this, [=](int row) {
			if (row >= 0) {
				_proj.transition = TransitionKind(row);
				syncInspector();
				_timeline->update();
			}
		});
		fxLay->addWidget(transList, 1);
		_leftTabs->addTab(fxPage, u"Effects"_q);

		// Tab 3: Audio FX (Meme Voice)
		auto *audPage = new QWidget();
		auto *audLay = new QVBoxLayout(audPage);
		audLay->setContentsMargins(8, 8, 8, 8);
		audLay->setSpacing(6);
		auto *audLbl = new QLabel(u"OVERDRIVE MEME VOICE (ALIMITER)"_q, audPage);
		audLbl->setObjectName(u"PanelTitle"_q);
		audLay->addWidget(audLbl);
		auto *voiceList = new QListWidget(audPage);
		for (int i = 0; i <= int(AudioPreset::Megaphone); ++i) {
			voiceList->addItem(AudioPresetName(AudioPreset(i)));
		}
		connect(voiceList, &QListWidget::currentRowChanged, this, [=](int row) {
			if (row >= 0) {
				_proj.audioPreset = AudioPreset(row);
				syncInspector();
				refreshMonitorOverlay();
			}
		});
		audLay->addWidget(voiceList, 1);
		_leftTabs->addTab(audPage, u"Audio FX"_q);
		leftLay->addWidget(_leftTabs);

		// --- CENTER PANEL: Program Monitor + Transport Bar ---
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
		_monFormatLbl = new QLabel(u"MP4 · 16:9"_q, monHdr);
		_monFormatLbl->setObjectName(u"Muted"_q);
		mhl->addWidget(_monFormatLbl);
		monLay->addWidget(monHdr);

		_monitor = new ProgramMonitor(monCard);
		monLay->addWidget(_monitor, 1);

		// Transport bar right below Program Monitor
		auto *transBar = new QFrame(monCard);
		transBar->setObjectName(u"PanelHeader"_q);
		transBar->setFixedHeight(36);
		auto *trl = new QHBoxLayout(transBar);
		trl->setContentsMargins(10, 4, 10, 4);
		trl->setSpacing(5);

		_tcLabel = new QLabel(u"00:00:00:00"_q, transBar);
		_tcLabel->setObjectName(u"BlueReadout"_q);
		trl->addWidget(_tcLabel);

		_durLabel = new QLabel(u"/ 00:00:00:00"_q, transBar);
		_durLabel->setObjectName(u"Muted"_q);
		trl->addWidget(_durLabel);

		trl->addStretch(1);

		auto mkTrBtn = [&](const QString &txt, const QString &tip, Fn<void()> cb, bool checkable = false) {
			auto *b = new QPushButton(txt, transBar);
			b->setObjectName(u"TransportBtn"_q);
			b->setToolTip(tip);
			b->setCheckable(checkable);
			connect(b, &QPushButton::clicked, this, [=] { cb(); });
			trl->addWidget(b);
			return b;
		};
		mkTrBtn(u"⏮"_q, u"Jump to start (Home)"_q, [=] {
			_proj.playhead = 0.0;
			refreshMonitorFrame();
			_timeline->update();
		});
		mkTrBtn(u"◀"_q, u"Step back 0.1s (Left)"_q, [=] { stepPlayhead(-0.1); });
		_playBtn = mkTrBtn(u"▶"_q, u"Play / Pause preview (Space)"_q, [=] { togglePlayback(); }, true);
		mkTrBtn(u"▶|"_q, u"Step forward 0.1s (Right)"_q, [=] { stepPlayhead(0.1); });
		mkTrBtn(u"⏭"_q, u"Jump to end (End)"_q, [=] {
			_proj.playhead = _proj.totalDuration();
			refreshMonitorFrame();
			_timeline->update();
		});
		_loopBtn = mkTrBtn(u"🔁"_q, u"Loop playback"_q, [=] {}, true);
		_loopBtn->setChecked(true);

		trl->addStretch(1);

		auto *snapBtn = new QPushButton(u"📷 → PhotoCraft"_q, transBar);
		snapBtn->setToolTip(u"Open current frame in xogram PhotoCraft Studio"_q);
		connect(snapBtn, &QPushButton::clicked, this, [=] {
			if (!_monitor->currentFrame().isNull()) {
				Xogram::Studio::OpenStudio({
					.image = _monitor->currentFrame(),
					.title = u"Video Frame "_q + FormatTimecode(_proj.playhead),
				});
			}
		});
		trl->addWidget(snapBtn);
		monLay->addWidget(transBar);

		// --- RIGHT PANEL: Inspector (Clip / Color & FX / Audio / Export) ---
		auto *rightCard = new QFrame(upperSplit);
		rightCard->setObjectName(u"PanelCard"_q);
		rightCard->setMinimumWidth(295);
		auto *rightLay = new QVBoxLayout(rightCard);
		rightLay->setContentsMargins(0, 0, 0, 0);
		rightLay->setSpacing(0);

		_rightTabs = new QTabWidget(rightCard);
		buildClipInspectorTab();
		buildColorFxTab();
		buildAudioTab();
		buildExportTab();
		rightLay->addWidget(_rightTabs);

		upperSplit->setSizes({ 260, 740, 340 });

		// ---- 3. Bottom Full-Width FilmCraft Multi-Track Timeline ----
		auto *tlCard = new QFrame(mainSplit);
		tlCard->setObjectName(u"PanelCard"_q);
		auto *tlLay = new QVBoxLayout(tlCard);
		tlLay->setContentsMargins(0, 0, 0, 0);
		tlLay->setSpacing(0);

		// Timeline Toolbar
		auto *tlBar = new QFrame(tlCard);
		tlBar->setObjectName(u"PanelHeader"_q);
		tlBar->setFixedHeight(34);
		auto *tbl = new QHBoxLayout(tlBar);
		tbl->setContentsMargins(8, 3, 8, 3);
		tbl->setSpacing(5);

		auto *tlTitle = new QLabel(u"TIMELINE  ≡"_q, tlBar);
		tlTitle->setObjectName(u"PanelTitle"_q);
		tbl->addWidget(tlTitle);
		tbl->addSpacing(8);

		_selectToolBtn = new QPushButton(u"⬉ Select (V)"_q, tlBar);
		_selectToolBtn->setCheckable(true);
		_selectToolBtn->setChecked(true);
		connect(_selectToolBtn, &QPushButton::clicked, this, [=] { setTool(TimelineTool::Select); });
		tbl->addWidget(_selectToolBtn);

		_razorToolBtn = new QPushButton(u"✂ Razor (C)"_q, tlBar);
		_razorToolBtn->setCheckable(true);
		connect(_razorToolBtn, &QPushButton::clicked, this, [=] { setTool(TimelineTool::Razor); });
		tbl->addWidget(_razorToolBtn);

		auto *splitHereBtn = new QPushButton(u"Split at Playhead"_q, tlBar);
		connect(splitHereBtn, &QPushButton::clicked, this, [=] { splitAtPlayhead(); });
		tbl->addWidget(splitHereBtn);

		auto *moveLeftBtn = new QPushButton(u"◀"_q, tlBar);
		moveLeftBtn->setToolTip(u"Move selected clip earlier"_q);
		connect(moveLeftBtn, &QPushButton::clicked, this, [=] { reorderSelected(-1); });
		tbl->addWidget(moveLeftBtn);

		auto *moveRightBtn = new QPushButton(u"▶"_q, tlBar);
		moveRightBtn->setToolTip(u"Move selected clip later"_q);
		connect(moveRightBtn, &QPushButton::clicked, this, [=] { reorderSelected(+1); });
		tbl->addWidget(moveRightBtn);

		auto *delBtn = new QPushButton(u"🗑 Delete"_q, tlBar);
		connect(delBtn, &QPushButton::clicked, this, [=] { deleteSelectedClip(); });
		tbl->addWidget(delBtn);

		tbl->addStretch(1);

		auto *zoomLbl = new QLabel(u"Zoom"_q, tlBar);
		zoomLbl->setObjectName(u"Muted"_q);
		tbl->addWidget(zoomLbl);
		_zoomSlider = new QSlider(Qt::Horizontal, tlBar);
		_zoomSlider->setRange(20, 180);
		_zoomSlider->setValue(58);
		_zoomSlider->setFixedWidth(110);
		connect(_zoomSlider, &QSlider::valueChanged, this, [=](int v) {
			_timeline->setZoom(double(v));
		});
		tbl->addWidget(_zoomSlider);

		auto *fitTlBtn = new QPushButton(u"Fit"_q, tlBar);
		connect(fitTlBtn, &QPushButton::clicked, this, [=] {
			_timeline->fitToWindow();
			_zoomSlider->blockSignals(true);
			_zoomSlider->setValue(int(_timeline->zoom()));
			_zoomSlider->blockSignals(false);
		});
		tbl->addWidget(fitTlBtn);
		tlLay->addWidget(tlBar);

		_timeline = new FilmCraftTimeline(
			tlCard,
			&_proj,
			[=] {
				refreshMonitorFrame();
				updateTimecodes();
			},
			[=] {
				syncMediaList();
				syncInspector();
				refreshMonitorFrame();
				updateTimecodes();
			},
			[=](int idx, double splitSrc) {
				sliceClipAtSourceTime(idx, splitSrc);
			},
			[=] { pickBgmAudio(); });
		tlLay->addWidget(_timeline, 1);

		mainSplit->setSizes({ 530, 260 });
		root->addWidget(mainSplit, 1);

		// Playback timer (scrubs frames smoothly at ~8 fps)
		_playTimer = new QTimer(this);
		_playTimer->setInterval(125);
		connect(_playTimer, &QTimer::timeout, this, [=] {
			const double total = _proj.totalDuration();
			if (total <= 0.05) {
				stopPlayback();
				return;
			}
			_proj.playhead += 0.125;
			if (_proj.playhead >= total) {
				if (_loopBtn->isChecked()) {
					_proj.playhead = 0.0;
				} else {
					_proj.playhead = total;
					stopPlayback();
				}
			}
			refreshMonitorFrame();
			updateTimecodes();
			_timeline->update();
		});

		switchWorkspace(0);
	}

	void buildClipInspectorTab() {
		auto *scroll = new QScrollArea();
		scroll->setWidgetResizable(true);
		auto *page = new QWidget();
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(10, 10, 10, 10);
		lay->setSpacing(8);

		auto *hdr1 = new QLabel(u"SELECTED CLIP"_q, page);
		hdr1->setObjectName(u"PanelTitle"_q);
		lay->addWidget(hdr1);

		_clipInfoLbl = new QLabel(u"No clip selected"_q, page);
		_clipInfoLbl->setObjectName(u"Muted"_q);
		lay->addWidget(_clipInfoLbl);

		auto *trimRow = new QGridLayout();
		trimRow->addWidget(new QLabel(u"Trim In (s)"_q, page), 0, 0);
		_trimInSpin = new QDoubleSpinBox(page);
		_trimInSpin->setRange(0.0, 3600.0);
		_trimInSpin->setSingleStep(0.1);
		_trimInSpin->setDecimals(2);
		connect(_trimInSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [=](double v) {
			if (_updatingUi || _proj.selectedClip < 0 || _proj.selectedClip >= int(_proj.clips.size())) return;
			auto &c = _proj.clips[_proj.selectedClip];
			c.trimStart = std::clamp(v, 0.0, c.trimEnd - 0.2);
			_timeline->update();
			updateTimecodes();
			refreshMonitorFrame();
		});
		trimRow->addWidget(_trimInSpin, 0, 1);

		trimRow->addWidget(new QLabel(u"Trim Out (s)"_q, page), 1, 0);
		_trimOutSpin = new QDoubleSpinBox(page);
		_trimOutSpin->setRange(0.2, 3600.0);
		_trimOutSpin->setSingleStep(0.1);
		_trimOutSpin->setDecimals(2);
		connect(_trimOutSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [=](double v) {
			if (_updatingUi || _proj.selectedClip < 0 || _proj.selectedClip >= int(_proj.clips.size())) return;
			auto &c = _proj.clips[_proj.selectedClip];
			c.trimEnd = std::clamp(v, c.trimStart + 0.2, c.sourceDuration);
			_timeline->update();
			updateTimecodes();
		});
		trimRow->addWidget(_trimOutSpin, 1, 1);

		trimRow->addWidget(new QLabel(u"Speed"_q, page), 2, 0);
		_speedSpin = new QDoubleSpinBox(page);
		_speedSpin->setRange(0.25, 4.0);
		_speedSpin->setSingleStep(0.25);
		_speedSpin->setSuffix(u"x"_q);
		connect(_speedSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [=](double v) {
			if (_updatingUi || _proj.selectedClip < 0 || _proj.selectedClip >= int(_proj.clips.size())) return;
			_proj.clips[_proj.selectedClip].speed = std::clamp(v, 0.25, 4.0);
			_timeline->update();
			updateTimecodes();
		});
		trimRow->addWidget(_speedSpin, 2, 1);
		lay->addLayout(trimRow);

		// Speed quick chips
		auto *spdChips = new QHBoxLayout();
		for (double sp : { 0.5, 1.0, 1.5, 2.0, 3.0 }) {
			auto *b = new QPushButton(u"%1x"_q.arg(sp, 0, 'g'), page);
			connect(b, &QPushButton::clicked, this, [=] { _speedSpin->setValue(sp); });
			spdChips->addWidget(b);
		}
		lay->addLayout(spdChips);

		auto *hdr2 = new QLabel(u"TRANSFORM & TRANSITION"_q, page);
		hdr2->setObjectName(u"PanelTitle"_q);
		lay->addWidget(hdr2);

		_transformCombo = new QComboBox(page);
		_transformCombo->addItems({ u"Original Orientation"_q, u"Flip Horizontal"_q, u"Rotate 90° CW"_q, u"Rotate 180°"_q, u"Rotate 90° CCW"_q });
		connect(_transformCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (_updatingUi) return;
			_proj.transformMode = idx;
		});
		lay->addWidget(_transformCombo);

		_transCombo = new QComboBox(page);
		for (int i = 0; i <= int(TransitionKind::CircleOpen); ++i) {
			_transCombo->addItem(TransitionName(TransitionKind(i)));
		}
		connect(_transCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (_updatingUi) return;
			_proj.transition = TransitionKind(idx);
			_timeline->update();
		});
		lay->addWidget(_transCombo);

		auto *hdr3 = new QLabel(u"TITLES OVERLAY"_q, page);
		hdr3->setObjectName(u"PanelTitle"_q);
		lay->addWidget(hdr3);

		_titleEdit = new QLineEdit(page);
		_titleEdit->setPlaceholderText(u"Type on-screen caption / meme text…"_q);
		connect(_titleEdit, &QLineEdit::textChanged, this, [=](const QString &t) {
			if (_updatingUi) return;
			_proj.titleText = t;
			refreshMonitorOverlay();
			_timeline->update();
		});
		lay->addWidget(_titleEdit);

		auto *titleOpts = new QHBoxLayout();
		_titlePosCombo = new QComboBox(page);
		_titlePosCombo->addItems({ u"Hidden"_q, u"Top"_q, u"Center"_q, u"Bottom"_q });
		_titlePosCombo->setCurrentIndex(3);
		connect(_titlePosCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (_updatingUi) return;
			_proj.titlePosition = idx;
			refreshMonitorOverlay();
		});
		_titleStyleCombo = new QComboBox(page);
		_titleStyleCombo->addItems({ u"White Bold"_q, u"Yellow Meme"_q, u"Cyber Cyan"_q });
		connect(_titleStyleCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (_updatingUi) return;
			_proj.titleStyle = idx;
			refreshMonitorOverlay();
		});
		titleOpts->addWidget(_titlePosCombo);
		titleOpts->addWidget(_titleStyleCombo);
		lay->addLayout(titleOpts);

		lay->addStretch(1);
		scroll->setWidget(page);
		_rightTabs->addTab(scroll, u"Clip"_q);
	}

	void buildColorFxTab() {
		auto *scroll = new QScrollArea();
		scroll->setWidgetResizable(true);
		auto *page = new QWidget();
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(10, 10, 10, 10);
		lay->setSpacing(8);

		auto *hdr = new QLabel(u"OVERDRIVE LOOK & POSTERIZE TIME"_q, page);
		hdr->setObjectName(u"PanelTitle"_q);
		lay->addWidget(hdr);

		_lookCombo = new QComboBox(page);
		for (int i = 0; i <= int(LookPreset::HighContrast); ++i) {
			_lookCombo->addItem(LookName(LookPreset(i)));
		}
		connect(_lookCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (_updatingUi) return;
			_proj.look = LookPreset(idx);
			refreshMonitorOverlay();
			_timeline->update();
		});
		lay->addWidget(_lookCombo);

		auto *pfRow = new QHBoxLayout();
		pfRow->addWidget(new QLabel(u"Posterize FPS"_q, page));
		_posterizeCombo = new QComboBox(page);
		_posterizeCombo->addItems({ u"Original (30 fps)"_q, u"15 FPS (Anime)"_q, u"12 FPS (Spider-Verse)"_q, u"8 FPS (Stop-Motion)"_q, u"6 FPS (Ultra Choppy)"_q });
		connect(_posterizeCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (_updatingUi) return;
			static constexpr int kFps[] = { 0, 15, 12, 8, 6 };
			_proj.posterizeFps = kFps[std::clamp(idx, 0, 4)];
			refreshMonitorOverlay();
			_timeline->update();
		});
		pfRow->addWidget(_posterizeCombo, 1);
		lay->addLayout(pfRow);

		auto *hdr2 = new QLabel(u"COLOR GRADING"_q, page);
		hdr2->setObjectName(u"PanelTitle"_q);
		lay->addWidget(hdr2);

		auto addColorSlider = [&](const QString &name, int lo, int hi, int *target) {
			auto *row = new QHBoxLayout();
			row->addWidget(new QLabel(name, page));
			auto *valLbl = new QLabel(u"0"_q, page);
			valLbl->setObjectName(u"BlueReadout"_q);
			valLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
			row->addWidget(valLbl);
			lay->addLayout(row);
			auto *sl = new QSlider(Qt::Horizontal, page);
			sl->setRange(lo, hi);
			sl->setValue(0);
			connect(sl, &QSlider::valueChanged, this, [=](int v) {
				*target = v;
				valLbl->setText(v > 0 ? u"+%1"_q.arg(v) : QString::number(v));
			});
			lay->addWidget(sl);
			return sl;
		};
		_brightSlider = addColorSlider(u"Brightness"_q, -50, 50, &_proj.brightness);
		_contrastSlider = addColorSlider(u"Contrast"_q, -50, 50, &_proj.contrast);
		_satSlider = addColorSlider(u"Saturation"_q, -100, 100, &_proj.saturation);

		auto *hdr3 = new QLabel(u"OPTICAL EFFECTS"_q, page);
		hdr3->setObjectName(u"PanelTitle"_q);
		lay->addWidget(hdr3);

		_rgbCheck = new QCheckBox(u"RGB Chromatic Split"_q, page);
		connect(_rgbCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (!_updatingUi) { _proj.chromaticSplit = on; refreshMonitorOverlay(); }
		});
		lay->addWidget(_rgbCheck);

		_grainCheck = new QCheckBox(u"35mm Film Grain"_q, page);
		connect(_grainCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (!_updatingUi) { _proj.filmGrain = on; refreshMonitorOverlay(); }
		});
		lay->addWidget(_grainCheck);

		_vigCheck = new QCheckBox(u"Cinema Vignette"_q, page);
		connect(_vigCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (!_updatingUi) { _proj.vignette = on; refreshMonitorOverlay(); }
		});
		lay->addWidget(_vigCheck);

		auto *resetFxBtn = new QPushButton(u"Reset All Color & FX"_q, page);
		connect(resetFxBtn, &QPushButton::clicked, this, [=] {
			_proj.look = LookPreset::None;
			_proj.posterizeFps = 0;
			_proj.brightness = 0;
			_proj.contrast = 0;
			_proj.saturation = 0;
			_proj.chromaticSplit = false;
			_proj.filmGrain = false;
			_proj.vignette = false;
			syncInspector();
			refreshMonitorOverlay();
			_timeline->update();
		});
		lay->addWidget(resetFxBtn);
		lay->addStretch(1);

		scroll->setWidget(page);
		_rightTabs->addTab(scroll, u"Color & FX"_q);
	}

	void buildAudioTab() {
		auto *scroll = new QScrollArea();
		scroll->setWidgetResizable(true);
		auto *page = new QWidget();
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(10, 10, 10, 10);
		lay->setSpacing(8);

		auto *hdr1 = new QLabel(u"A1 — CLIP AUDIO & MEME VOICE"_q, page);
		hdr1->setObjectName(u"PanelTitle"_q);
		lay->addWidget(hdr1);

		_voiceCombo = new QComboBox(page);
		for (int i = 0; i <= int(AudioPreset::Megaphone); ++i) {
			_voiceCombo->addItem(AudioPresetName(AudioPreset(i)));
		}
		connect(_voiceCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (!_updatingUi) { _proj.audioPreset = AudioPreset(idx); refreshMonitorOverlay(); }
		});
		lay->addWidget(_voiceCombo);

		auto *vRow = new QHBoxLayout();
		vRow->addWidget(new QLabel(u"Clip Volume"_q, page));
		_origVolLbl = new QLabel(u"100%"_q, page);
		_origVolLbl->setObjectName(u"BlueReadout"_q);
		vRow->addStretch(1);
		vRow->addWidget(_origVolLbl);
		lay->addLayout(vRow);

		_origVolSlider = new QSlider(Qt::Horizontal, page);
		_origVolSlider->setRange(0, 200);
		_origVolSlider->setValue(100);
		connect(_origVolSlider, &QSlider::valueChanged, this, [=](int v) {
			_proj.origVolumePct = v;
			_origVolLbl->setText(u"%1%"_q.arg(v));
		});
		lay->addWidget(_origVolSlider);

		_muteClipCheck = new QCheckBox(u"Mute A1 Clip Audio"_q, page);
		connect(_muteClipCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (!_updatingUi) { _proj.muteClipAudio = on; _timeline->update(); }
		});
		lay->addWidget(_muteClipCheck);

		auto *hdr2 = new QLabel(u"A2 — MUSIC / SFX TRACK"_q, page);
		hdr2->setObjectName(u"PanelTitle"_q);
		lay->addWidget(hdr2);

		_bgmLabel = new QLabel(u"No music/SFX loaded"_q, page);
		_bgmLabel->setObjectName(u"Muted"_q);
		lay->addWidget(_bgmLabel);

		auto *bgmBtns = new QHBoxLayout();
		auto *pickBgmBtn = new QPushButton(u"+ Load Audio/SFX"_q, page);
		connect(pickBgmBtn, &QPushButton::clicked, this, [=] { pickBgmAudio(); });
		auto *clearBgmBtn = new QPushButton(u"Remove"_q, page);
		connect(clearBgmBtn, &QPushButton::clicked, this, [=] {
			_proj.bgmPath.clear();
			syncInspector();
			_timeline->update();
		});
		bgmBtns->addWidget(pickBgmBtn);
		bgmBtns->addWidget(clearBgmBtn);
		lay->addLayout(bgmBtns);

		auto *bRow = new QHBoxLayout();
		bRow->addWidget(new QLabel(u"BGM Volume"_q, page));
		_bgmVolLbl = new QLabel(u"45%"_q, page);
		_bgmVolLbl->setObjectName(u"BlueReadout"_q);
		bRow->addStretch(1);
		bRow->addWidget(_bgmVolLbl);
		lay->addLayout(bRow);

		_bgmVolSlider = new QSlider(Qt::Horizontal, page);
		_bgmVolSlider->setRange(0, 150);
		_bgmVolSlider->setValue(45);
		connect(_bgmVolSlider, &QSlider::valueChanged, this, [=](int v) {
			_proj.bgmVolumePct = v;
			_bgmVolLbl->setText(u"%1%"_q.arg(v));
			_timeline->update();
		});
		lay->addWidget(_bgmVolSlider);

		lay->addStretch(1);
		scroll->setWidget(page);
		_rightTabs->addTab(scroll, u"Audio"_q);
	}

	void buildExportTab() {
		auto *scroll = new QScrollArea();
		scroll->setWidgetResizable(true);
		auto *page = new QWidget();
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(10, 10, 10, 10);
		lay->setSpacing(8);

		auto *hdr = new QLabel(u"EXPORT PRESET"_q, page);
		hdr->setObjectName(u"PanelTitle"_q);
		lay->addWidget(hdr);

		_exportCombo = new QComboBox(page);
		for (int i = 0; i <= int(ExportPreset::AnimatedGif); ++i) {
			_exportCombo->addItem(ExportPresetName(ExportPreset(i)));
		}
		connect(_exportCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (_updatingUi) return;
			_proj.exportPreset = ExportPreset(idx);
			_exportSpecLbl->setText(ExportPresetSpec(_proj.exportPreset));
			refreshMonitorOverlay();
		});
		lay->addWidget(_exportCombo);

		_exportSpecLbl = new QLabel(ExportPresetSpec(_proj.exportPreset), page);
		_exportSpecLbl->setObjectName(u"Muted"_q);
		_exportSpecLbl->setWordWrap(true);
		lay->addWidget(_exportSpecLbl);

		_renderProgress = new QProgressBar(page);
		_renderProgress->setRange(0, 100);
		_renderProgress->setValue(0);
		_renderProgress->hide();
		lay->addWidget(_renderProgress);

		_renderStatus = new QLabel(u"Ready to render"_q, page);
		_renderStatus->setObjectName(u"Muted"_q);
		_renderStatus->setWordWrap(true);
		lay->addWidget(_renderStatus);

		if (_onExport) {
			auto *sendBtn = new QPushButton(u"Render & Send to Chat"_q, page);
			sendBtn->setObjectName(u"AccentBtn"_q);
			connect(sendBtn, &QPushButton::clicked, this, [=] { runExport(false); });
			lay->addWidget(sendBtn);
		}
		auto *saveBtn = new QPushButton(u"Render & Save to File…"_q, page);
		if (!_onExport) saveBtn->setObjectName(u"AccentBtn"_q);
		connect(saveBtn, &QPushButton::clicked, this, [=] { runExport(true); });
		lay->addWidget(saveBtn);

		lay->addStretch(1);
		scroll->setWidget(page);
		_rightTabs->addTab(scroll, u"Export"_q);
	}

	void switchWorkspace(int idx) {
		for (int i = 0; i < int(_wsBtns.size()); ++i) {
			_wsBtns[i]->setChecked(i == idx);
		}
		_rightTabs->setCurrentIndex(std::clamp(idx, 0, _rightTabs->count() - 1));
		if (idx == 0) _leftTabs->setCurrentIndex(0);
		else if (idx == 1) _leftTabs->setCurrentIndex(1);
		else if (idx == 2) _leftTabs->setCurrentIndex(2);
	}

	void setTool(TimelineTool t) {
		_selectToolBtn->setChecked(t == TimelineTool::Select);
		_razorToolBtn->setChecked(t == TimelineTool::Razor);
		_timeline->setTool(t);
	}

	void addVideoPath(const QString &path) {
		Clip c;
		if (!ProbeMedia(path, c)) {
			return;
		}
		c.color = ClipColorForIndex(int(_proj.clips.size()));
		_proj.clips.push_back(std::move(c));
		_proj.selectedClip = int(_proj.clips.size()) - 1;
		syncAllUi();
		_timeline->fitToWindow();
		_zoomSlider->blockSignals(true);
		_zoomSlider->setValue(int(_timeline->zoom()));
		_zoomSlider->blockSignals(false);
	}

	void pickAndAddVideos() {
		const auto files = QFileDialog::getOpenFileNames(
			this,
			u"Import Video Clips"_q,
			QString(),
			u"Videos (*.mp4 *.mkv *.webm *.mov *.avi *.gif);;All Files (*)"_q);
		for (const auto &f : files) {
			addVideoPath(f);
		}
	}

	void pickBgmAudio() {
		const auto f = QFileDialog::getOpenFileName(
			this,
			u"Import Audio / Music / SFX"_q,
			QString(),
			u"Audio (*.mp3 *.wav *.ogg *.flac *.m4a *.opus);;All Files (*)"_q);
		if (!f.isEmpty()) {
			_proj.bgmPath = f;
			_proj.muteBgm = false;
			syncInspector();
			_timeline->update();
		}
	}

	void sliceClipAtSourceTime(int idx, double splitSrc) {
		if (idx < 0 || idx >= int(_proj.clips.size())) return;
		auto &orig = _proj.clips[idx];
		if (splitSrc <= orig.trimStart + 0.25 || splitSrc >= orig.trimEnd - 0.25) {
			return;
		}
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
		double acc = 0.0;
		for (int i = 0; i < int(_proj.clips.size()); ++i) {
			const double d = _proj.clips[i].outputDuration();
			if (_proj.playhead >= acc && _proj.playhead <= acc + d) {
				const double splitSrc = _proj.clips[i].trimStart + (_proj.playhead - acc) * _proj.clips[i].speed;
				sliceClipAtSourceTime(i, splitSrc);
				return;
			}
			acc += d;
		}
	}

	void duplicateSelectedClip() {
		if (_proj.selectedClip < 0 || _proj.selectedClip >= int(_proj.clips.size())) return;
		Clip copy = _proj.clips[_proj.selectedClip];
		copy.label += u" (copy)"_q;
		copy.color = ClipColorForIndex(int(_proj.clips.size()));
		_proj.clips.insert(_proj.clips.begin() + _proj.selectedClip + 1, std::move(copy));
		_proj.selectedClip++;
		syncAllUi();
	}

	void deleteSelectedClip() {
		if (_proj.selectedClip < 0 || _proj.selectedClip >= int(_proj.clips.size())) return;
		_proj.clips.erase(_proj.clips.begin() + _proj.selectedClip);
		_proj.selectedClip = _proj.clips.empty() ? -1 : std::min(_proj.selectedClip, int(_proj.clips.size()) - 1);
		_proj.playhead = std::min(_proj.playhead, _proj.totalDuration());
		syncAllUi();
	}

	void reorderSelected(int dir) {
		const int i = _proj.selectedClip;
		const int j = i + dir;
		if (i < 0 || j < 0 || j >= int(_proj.clips.size())) return;
		std::swap(_proj.clips[i], _proj.clips[j]);
		_proj.selectedClip = j;
		syncAllUi();
	}

	void togglePlayback() {
		if (_playTimer->isActive()) {
			stopPlayback();
		} else {
			if (_proj.playhead >= _proj.totalDuration() - 0.05) {
				_proj.playhead = 0.0;
			}
			_playBtn->setChecked(true);
			_playBtn->setText(u"⏸"_q);
			_playTimer->start();
		}
	}

	void stopPlayback() {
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
		_tcLabel->setText(FormatTimecode(_proj.playhead));
		_durLabel->setText(u"/ %1"_q.arg(FormatTimecode(_proj.totalDuration())));
	}

	void syncMediaList() {
		_mediaList->blockSignals(true);
		_mediaList->clear();
		for (int i = 0; i < int(_proj.clips.size()); ++i) {
			const auto &c = _proj.clips[i];
			_mediaList->addItem(u"%1. %2  (%3×%4 · %5s)"_q
				.arg(i + 1)
				.arg(c.label)
				.arg(c.width)
				.arg(c.height)
				.arg(c.outputDuration(), 0, 'f', 1));
		}
		if (_proj.selectedClip >= 0 && _proj.selectedClip < _mediaList->count()) {
			_mediaList->setCurrentRow(_proj.selectedClip);
		}
		_mediaList->blockSignals(false);
	}

	void syncInspector() {
		_updatingUi = true;
		if (_proj.selectedClip >= 0 && _proj.selectedClip < int(_proj.clips.size())) {
			const auto &c = _proj.clips[_proj.selectedClip];
			_clipInfoLbl->setText(u"%1  (%2×%3 · src %4s)"_q
				.arg(c.label).arg(c.width).arg(c.height).arg(c.sourceDuration, 0, 'f', 1));
			_trimInSpin->setEnabled(true);
			_trimOutSpin->setEnabled(true);
			_speedSpin->setEnabled(true);
			_trimInSpin->setRange(0.0, std::max(0.0, c.sourceDuration - 0.2));
			_trimOutSpin->setRange(0.2, c.sourceDuration);
			_trimInSpin->setValue(c.trimStart);
			_trimOutSpin->setValue(c.trimEnd);
			_speedSpin->setValue(c.speed);
		} else {
			_clipInfoLbl->setText(u"No clip selected"_q);
			_trimInSpin->setEnabled(false);
			_trimOutSpin->setEnabled(false);
			_speedSpin->setEnabled(false);
		}
		_transformCombo->setCurrentIndex(_proj.transformMode);
		_transCombo->setCurrentIndex(int(_proj.transition));
		_lookCombo->setCurrentIndex(int(_proj.look));
		const int pIdx = (_proj.posterizeFps == 15) ? 1 : (_proj.posterizeFps == 12) ? 2 : (_proj.posterizeFps == 8) ? 3 : (_proj.posterizeFps == 6) ? 4 : 0;
		_posterizeCombo->setCurrentIndex(pIdx);
		_brightSlider->setValue(_proj.brightness);
		_contrastSlider->setValue(_proj.contrast);
		_satSlider->setValue(_proj.saturation);
		_rgbCheck->setChecked(_proj.chromaticSplit);
		_grainCheck->setChecked(_proj.filmGrain);
		_vigCheck->setChecked(_proj.vignette);
		_voiceCombo->setCurrentIndex(int(_proj.audioPreset));
		_muteClipCheck->setChecked(_proj.muteClipAudio);
		_bgmLabel->setText(_proj.bgmPath.isEmpty() ? u"No music/SFX loaded"_q : QFileInfo(_proj.bgmPath).fileName());
		_exportCombo->setCurrentIndex(int(_proj.exportPreset));
		_exportSpecLbl->setText(ExportPresetSpec(_proj.exportPreset));
		_updatingUi = false;
	}

	void refreshMonitorOverlay() {
		QStringList badges;
		if (_proj.look != LookPreset::None) badges << LookName(_proj.look);
		if (_proj.posterizeFps > 0) badges << u"%1 FPS"_q.arg(_proj.posterizeFps);
		if (_proj.audioPreset != AudioPreset::Clean) badges << AudioPresetName(_proj.audioPreset);
		if (_proj.chromaticSplit) badges << u"RGB Split"_q;
		_monitor->setOverlayInfo(
			_proj.titleText,
			_proj.titlePosition,
			_proj.titleStyle,
			_proj.exportPreset,
			badges.join(u" · "_q));
		_monFormatLbl->setText(ExportPresetName(_proj.exportPreset));
	}

	void refreshMonitorFrame() {
		refreshMonitorOverlay();
		if (_proj.clips.empty()) {
			_monitor->setFrame(QImage());
			return;
		}
		double acc = 0.0;
		const Clip *active = &_proj.clips.back();
		double srcTime = active->trimStart;
		for (const auto &c : _proj.clips) {
			const double d = c.outputDuration();
			if (_proj.playhead <= acc + d + 1e-4) {
				active = &c;
				srcTime = std::clamp(c.trimStart + (_proj.playhead - acc) * c.speed, c.trimStart, c.trimEnd);
				break;
			}
			acc += d;
		}
		const auto frame = ExtractPreviewFrame(active->path, srcTime, 760);
		if (!frame.isNull()) {
			_monitor->setFrame(frame);
		}
	}

	void syncAllUi() {
		syncMediaList();
		syncInspector();
		updateTimecodes();
		refreshMonitorFrame();
		_timeline->update();
	}

	void runExport(bool saveToFile) {
		stopPlayback();
		if (_proj.clips.empty()) {
			QMessageBox::warning(this, u"xogram FilmCraft"_q, u"Import at least one video clip first."_q);
			return;
		}
		QString customPath;
		if (saveToFile) {
			const auto ext = (_proj.exportPreset == ExportPreset::VideoSticker)
				? u"webm"_q
				: (_proj.exportPreset == ExportPreset::AnimatedGif)
				? u"gif"_q
				: u"mp4"_q;
			customPath = QFileDialog::getSaveFileName(
				this,
				u"Export Video"_q,
				u"xogram-filmcraft.%1"_q.arg(ext),
				u"Video (*.%1)"_q.arg(ext));
			if (customPath.isEmpty()) {
				return;
			}
		}

		switchWorkspace(3);
		_renderProgress->setRange(0, 0);
		_renderProgress->show();
		_renderStatus->setText(u"Rendering with FFmpeg…"_q);
		setEnabled(false);

		const auto snapshot = _proj;
		const auto weak = QPointer<FilmCraftWindow>(this);
		crl::async([=] {
			QString err;
			const auto out = RenderProject(snapshot, customPath, &err);
			crl::on_main([=] {
				if (!weak) return;
				weak->setEnabled(true);
				weak->_renderProgress->setRange(0, 100);
				weak->_renderProgress->setValue(out.isEmpty() ? 0 : 100);
				if (out.isEmpty()) {
					weak->_renderStatus->setText(u"Export failed: "_q + err);
					QMessageBox::critical(weak, u"Export failed"_q, err);
					return;
				}
				const auto kb = QFileInfo(out).size() / 1024;
				weak->_renderStatus->setText(u"Rendered %1 (%2 KB)"_q.arg(QFileInfo(out).fileName()).arg(kb));
				if (!saveToFile && weak->_onExport) {
					const bool asRound = (snapshot.exportPreset == ExportPreset::TelegramRound);
					const bool asSticker = (snapshot.exportPreset == ExportPreset::VideoSticker);
					const auto cb = weak->_onExport;
					weak->close();
					cb(out, asRound, asSticker);
				} else {
					QMessageBox::information(
						weak,
						u"Export complete"_q,
						u"Saved to:\n%1 (%2 KB)"_q.arg(out).arg(kb));
				}
			});
		});
	}

	std::shared_ptr<Ui::Show> _show;
	Fn<void(QString, bool, bool)> _onExport;
	Project _proj;
	bool _updatingUi = false;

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

	QPushButton *_selectToolBtn = nullptr;
	QPushButton *_razorToolBtn = nullptr;
	QSlider *_zoomSlider = nullptr;
	FilmCraftTimeline *_timeline = nullptr;

	// Inspector controls
	QLabel *_clipInfoLbl = nullptr;
	QDoubleSpinBox *_trimInSpin = nullptr;
	QDoubleSpinBox *_trimOutSpin = nullptr;
	QDoubleSpinBox *_speedSpin = nullptr;
	QComboBox *_transformCombo = nullptr;
	QComboBox *_transCombo = nullptr;
	QLineEdit *_titleEdit = nullptr;
	QComboBox *_titlePosCombo = nullptr;
	QComboBox *_titleStyleCombo = nullptr;

	QComboBox *_lookCombo = nullptr;
	QComboBox *_posterizeCombo = nullptr;
	QSlider *_brightSlider = nullptr;
	QSlider *_contrastSlider = nullptr;
	QSlider *_satSlider = nullptr;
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

	QComboBox *_exportCombo = nullptr;
	QLabel *_exportSpecLbl = nullptr;
	QProgressBar *_renderProgress = nullptr;
	QLabel *_renderStatus = nullptr;
};

} // namespace

void OpenEditor(
		std::shared_ptr<Ui::Show> show,
		QString initialPath,
		Fn<void(QString exportedPath, bool asRound, bool asSticker)> onExport) {
	new FilmCraftWindow(std::move(show), initialPath, std::move(onExport));
}

} // namespace Xogram::VideoEditor
