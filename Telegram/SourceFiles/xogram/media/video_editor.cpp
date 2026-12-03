// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/media/video_editor.h"

#include "core/file_utilities.h"
#include "settings.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "xogram/ui/xogram_cards.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>
#include <QtGui/QImage>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainterPath>

#include <algorithm>
#include <cmath>
#include <vector>

namespace Xogram::VideoEditor {
namespace {

constexpr auto kEditorWidth = 720;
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
	QColor color = QColor(0x3b, 0x82, 0xf6);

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

struct Project {
	std::vector<Clip> clips;
	int selectedClip = -1;
	double playhead = 0.0; // timeline seconds

	// Transitions & transform
	TransitionKind transition = TransitionKind::Cut;
	int transformMode = 0; // 0=none, 1=flipH, 2=rot90, 3=rot180, 4=rot270

	// Overdrive FX + Posterize Time
	LookPreset look = LookPreset::None;
	int posterizeFps = 0; // 0=off, 6, 12, 15
	bool chromaticSplit = false;
	bool filmGrain = false;
	bool vignette = false;

	// Audio & Meme Voice
	AudioPreset audioPreset = AudioPreset::Clean;
	int origVolumePct = 100; // 0, 50, 100, 150
	QString bgmPath;
	int bgmVolumePct = 60;

	// Title overlay & export
	QString titleText;
	int titlePosition = 0; // 0=off, 1=top, 2=center, 3=bottom
	int titleStyle = 0;    // 0=white, 1=yellow meme, 2=neon cyan
	ExportPreset exportPreset = ExportPreset::Mp4Standard;

	[[nodiscard]] double totalDuration() const {
		double sum = 0.0;
		for (const auto &c : clips) {
			sum += c.outputDuration();
		}
		return sum;
	}
};

[[nodiscard]] QString OutputDir() {
	const auto dir = cWorkingDir() + u"xogram/tmp/video_editor"_q;
	QDir().mkpath(dir);
	return dir;
}

[[nodiscard]] QString FindTool(const QString &name) {
	return QStandardPaths::findExecutable(name);
}

[[nodiscard]] QString FormatTime(double sec) {
	sec = std::max(0.0, sec);
	const auto m = int(sec) / 60;
	const auto s = int(sec) % 60;
	const auto t = int(std::floor((sec - std::floor(sec)) * 10.0));
	return u"%1:%2.%3"_q.arg(m, 2, 10, QChar('0')).arg(s, 2, 10, QChar('0')).arg(t);
}

[[nodiscard]] bool ProbeClip(const QString &path, Clip &out) {
	out.path = path;
	out.label = QFileInfo(path).completeBaseName();
	const auto ffprobe = FindTool(u"ffprobe"_q);
	if (ffprobe.isEmpty()) {
		out.sourceDuration = 5.0;
		out.trimStart = 0.0;
		out.trimEnd = 5.0;
		return QFileInfo::exists(path);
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

[[nodiscard]] QImage ExtractPreviewFrame(const QString &path, double sourceTimeSec) {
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
		u"-vf"_q, u"scale='min(560,iw)':-2"_q,
		u"-f"_q, u"image2pipe"_q,
		u"-vcodec"_q, u"png"_q,
		u"-"_q,
	});
	if (!p.waitForFinished(6000) || p.exitCode() != 0) {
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
	// Every preset ends with a brickwall alimiter to protect ears (inspired by resolve-overdrive/vst3-memevoice).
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

[[nodiscard]] QString RenderProject(const Project &proj, QString *errorOut) {
	const auto ffmpeg = FindTool(u"ffmpeg"_q);
	if (ffmpeg.isEmpty()) {
		if (errorOut) {
			*errorOut = u"ffmpeg is required to export edited videos."_q;
		}
		return QString();
	}
	if (proj.clips.empty()) {
		if (errorOut) {
			*errorOut = u"Add at least one video clip first."_q;
		}
		return QString();
	}

	// Target output geometry per export preset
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
		// Preserve first clip orientation, cap at 1280px for crisp fast Telegram upload
		const auto scale = (std::max(first.width, first.height) > 1280)
			? (1280.0 / std::max(first.width, first.height))
			: 1.0;
		outW = std::max(64, int(std::lround(first.width * scale)) & ~1);
		outH = std::max(64, int(std::lround(first.height * scale)) & ~1);
	}

	const auto wantAudio = (proj.exportPreset != ExportPreset::VideoSticker)
		&& (proj.exportPreset != ExportPreset::AnimatedGif)
		&& ((proj.origVolumePct > 0) || !proj.bgmPath.isEmpty());

	QStringList args;
	args << u"-y"_q << u"-hide_banner"_q << u"-loglevel"_q << u"error"_q;
	for (const auto &clip : proj.clips) {
		args << u"-ss"_q << QString::number(clip.trimStart, 'f', 3)
			<< u"-to"_q << QString::number(clip.trimEnd, 'f', 3)
			<< u"-i"_q << clip.path;
	}
	const int bgmInputIdx = (!proj.bgmPath.isEmpty() && QFileInfo::exists(proj.bgmPath))
		? int(proj.clips.size())
		: -1;
	if (bgmInputIdx >= 0) {
		args << u"-stream_loop"_q << u"-1"_q << u"-i"_q << proj.bgmPath;
	}

	QStringList fc;
	const int n = int(proj.clips.size());
	const auto xfadeName = TransitionXfadeName(proj.transition);
	const auto useXfade = (n > 1 && !xfadeName.isEmpty());
	const double transDur = 0.4;

	for (int i = 0; i != n; ++i) {
		const auto &c = proj.clips[i];
		QString vChain;
		if (proj.exportPreset == ExportPreset::TelegramRound) {
			vChain = u"[%1:v]setpts=(PTS-STARTPTS)/%2,fps=30,scale=%3:%4:force_original_aspect_ratio=increase,crop=%3:%4,setsar=1,format=yuv420p[v%1]"_q
				.arg(i).arg(c.speed, 0, 'f', 3).arg(outW).arg(outH);
		} else if (proj.exportPreset == ExportPreset::Shorts916) {
			// Shorts Factory blurred background 9:16 layout!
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
			if (c.hasAudio && proj.origVolumePct > 0) {
				fc << u"[%1:a]asetpts=PTS-STARTPTS,%2,aresample=44100,aformat=channel_layouts=stereo,volume=%3[a%1]"_q
					.arg(i)
					.arg(AtempoChain(c.speed))
					.arg(proj.origVolumePct / 100.0, 0, 'f', 2);
			} else {
				fc << u"anullsrc=r=44100:cl=stereo,atrim=0:%2[a%1]"_q
					.arg(i)
					.arg(c.outputDuration(), 0, 'f', 3);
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
				if (wantAudio) {
					inputs += u"[a%1]"_q.arg(i);
				}
			}
			fc << u"%1concat=n=%2:v=1:a=%3[vcat]%4"_q
				.arg(inputs)
				.arg(n)
				.arg(wantAudio ? 1 : 0)
				.arg(wantAudio ? u"[acat]"_q : QString());
			vCur = u"[vcat]"_q;
			aCur = u"[acat]"_q;
		}
	}

	// Apply Overdrive FX + Posterize Time + Title overlay
	const auto fx = BuildVideoFxFilter(proj);
	if (!fx.isEmpty()) {
		fc << u"%1%2[vfx]"_q.arg(vCur, fx);
		vCur = u"[vfx]"_q;
	}

	// Apply Meme Voice & optional BGM track mixing
	if (wantAudio) {
		const auto voiceFx = BuildMemeVoiceFilter(proj.audioPreset);
		if (!voiceFx.isEmpty()) {
			fc << u"%1%2[afx]"_q.arg(aCur, voiceFx);
			aCur = u"[afx]"_q;
		}
		if (bgmInputIdx >= 0) {
			fc << u"[%1:a]aresample=44100,aformat=channel_layouts=stereo,volume=%2[bgm]"_q
				.arg(bgmInputIdx)
				.arg(proj.bgmVolumePct / 100.0, 0, 'f', 2);
			fc << u"%1[bgm]amix=inputs=2:duration=first:dropout_transition=2,alimiter=limit=0.95[amix]"_q
				.arg(aCur);
			aCur = u"[amix]"_q;
		}
	}

	// GIF palette pipeline
	if (proj.exportPreset == ExportPreset::AnimatedGif) {
		fc << u"%1fps=15,split[g0][g1];[g0]palettegen[p];[g1][p]paletteuse[vgif]"_q.arg(vCur);
		vCur = u"[vgif]"_q;
	}

	const auto ext = (proj.exportPreset == ExportPreset::VideoSticker)
		? u"webm"_q
		: (proj.exportPreset == ExportPreset::AnimatedGif)
		? u"gif"_q
		: u"mp4"_q;
	const auto outPath = QDir(OutputDir()).filePath(
		u"xogram-cut-%1.%2"_q.arg(QDateTime::currentMSecsSinceEpoch()).arg(ext));

	args << u"-filter_complex"_q << fc.join(';');
	args << u"-map"_q << vCur;
	if (wantAudio) {
		args << u"-map"_q << aCur;
	}

	if (proj.exportPreset == ExportPreset::VideoSticker) {
		args << u"-t"_q << u"3"_q << u"-an"_q
			<< u"-c:v"_q << u"libvpx-vp9"_q << u"-pix_fmt"_q << u"yuva420p"_q
			<< u"-b:v"_q << u"200k"_q << u"-maxrate"_q << u"200k"_q << u"-bufsize"_q << u"256k"_q
			<< u"-deadline"_q << u"good"_q << u"-cpu-used"_q << u"4"_q;
	} else if (proj.exportPreset == ExportPreset::AnimatedGif) {
		args << u"-an"_q << u"-loop"_q << u"0"_q;
	} else {
		if (proj.exportPreset == ExportPreset::TelegramRound) {
			args << u"-t"_q << u"59"_q;
		}
		args << u"-c:v"_q << u"libx264"_q << u"-preset"_q << u"veryfast"_q << u"-crf"_q << u"22"_q
			<< u"-pix_fmt"_q << u"yuv420p"_q << u"-movflags"_q << u"+faststart"_q;
		if (wantAudio) {
			args << u"-c:a"_q << u"aac"_q << u"-b:a"_q << u"160k"_q;
		} else {
			args << u"-an"_q;
		}
	}
	args << outPath;

	QProcess proc;
	proc.start(ffmpeg, args);
	if (!proc.waitForStarted(10000)) {
		if (errorOut) {
			*errorOut = u"Could not start ffmpeg."_q;
		}
		return QString();
	}
	if (!proc.waitForFinished(kFfmpegTimeoutMs)) {
		proc.kill();
		proc.waitForFinished(3000);
		if (errorOut) {
			*errorOut = u"Export timed out."_q;
		}
		return QString();
	}
	if (proc.exitCode() != 0 || !QFileInfo::exists(outPath) || QFileInfo(outPath).size() <= 0) {
		const auto err = QString::fromUtf8(proc.readAllStandardError()).trimmed();
		const auto lines = err.split('\n', Qt::SkipEmptyParts);
		if (errorOut) {
			*errorOut = lines.isEmpty() ? u"Export failed."_q : lines.last().left(220);
		}
		QFile::remove(outPath);
		return QString();
	}
	return outPath;
}

class VideoPreviewWidget final : public Ui::RpWidget {
public:
	explicit VideoPreviewWidget(QWidget *parent)
	: Ui::RpWidget(parent) {
		resize(width(), 220);
	}

	void setFrame(const QImage &img, const Project &proj) {
		_frame = img.isNull() ? QPixmap() : QPixmap::fromImage(img);
		_titleText = (proj.titlePosition > 0) ? proj.titleText.trimmed() : QString();
		_titlePos = proj.titlePosition;
		_titleStyle = proj.titleStyle;
		_info = u"%1 / %2  ·  %3 clip(s)"_q
			.arg(FormatTime(proj.playhead))
			.arg(FormatTime(proj.totalDuration()))
			.arg(proj.clips.size());
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const auto box = rect().adjusted(16, 4, -16, -4);
		p.setPen(QPen(QColor(255, 255, 255, 28), 1));
		p.setBrush(QColor(12, 14, 18));
		p.drawRoundedRect(box, 12, 12);

		if (!_frame.isNull()) {
			const auto avail = box.adjusted(8, 8, -8, -26).size();
			const auto sz = _frame.size().scaled(avail, Qt::KeepAspectRatio);
			const auto dst = QRect(
				box.center().x() - sz.width() / 2,
				box.top() + 8 + (avail.height() - sz.height()) / 2,
				sz.width(),
				sz.height());
			p.setRenderHint(QPainter::SmoothPixmapTransform, true);
			p.drawPixmap(dst, _frame);

			if (!_titleText.isEmpty()) {
				auto f = font();
				f.setPointSize(13);
				f.setBold(true);
				p.setFont(f);
				const auto ty = (_titlePos == 1)
					? (dst.top() + 14)
					: (_titlePos == 2)
					? (dst.center().y() - 12)
					: (dst.bottom() - 32);
				const auto r = QRect(dst.left() + 8, ty, dst.width() - 16, 26);
				p.setPen(Qt::black);
				p.drawText(r.translated(1, 1), Qt::AlignCenter, _titleText);
				p.setPen((_titleStyle == 1) ? QColor(255, 232, 64)
					: (_titleStyle == 2) ? QColor(0, 229, 255) : Qt::white);
				p.drawText(r, Qt::AlignCenter, _titleText);
			}
		} else {
			p.setPen(st::windowSubTextFg->c);
			p.drawText(box.adjusted(12, 0, -12, -18), Qt::AlignCenter,
				u"Add a video clip below to start editing in xogram Cut"_q);
		}

		auto f = font();
		f.setPointSize(8);
		p.setFont(f);
		p.setPen(QColor(180, 190, 210));
		p.drawText(
			QRect(box.left() + 12, box.bottom() - 22, box.width() - 24, 18),
			Qt::AlignCenter,
			_info);
	}

private:
	QPixmap _frame;
	QString _titleText;
	int _titlePos = 0;
	int _titleStyle = 0;
	QString _info;
};

class VideoTimelineWidget final : public Ui::RpWidget {
public:
	VideoTimelineWidget(
		QWidget *parent,
		std::shared_ptr<Project> proj,
		Fn<void()> onScrub,
		Fn<void()> onSelect)
	: Ui::RpWidget(parent)
	, _proj(std::move(proj))
	, _onScrub(std::move(onScrub))
	, _onSelect(std::move(onSelect)) {
		setMouseTracking(true);
		setCursor(style::cur_pointer);
		resize(width(), 96);
	}

protected:
	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) {
			return;
		}
		_dragging = true;
		handlePointer(e->pos(), true);
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_dragging) {
			handlePointer(e->pos(), false);
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton) {
			_dragging = false;
			if (_onScrub) {
				_onScrub();
			}
		}
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const auto track = trackRect();
		const auto fg = st::windowFg->c;
		const auto sub = st::windowSubTextFg->c;
		const auto accent = st::windowBgActive->c;

		// Background lane
		p.setPen(QPen(QColor(fg.red(), fg.green(), fg.blue(), 24), 1));
		p.setBrush(st::windowBgOver->c);
		p.drawRoundedRect(rect().adjusted(16, 2, -16, -2), 10, 10);

		const auto total = std::max(0.2, _proj->totalDuration());
		double acc = 0.0;
		for (int i = 0; i != int(_proj->clips.size()); ++i) {
			const auto &c = _proj->clips[i];
			const auto dur = c.outputDuration();
			const auto x0 = track.left() + int(std::round((acc / total) * track.width()));
			const auto x1 = track.left() + int(std::round(((acc + dur) / total) * track.width()));
			const auto r = QRect(x0 + 1, track.top(), std::max(14, x1 - x0 - 2), 40);
			const auto sel = (i == _proj->selectedClip);

			auto fill = c.color;
			fill.setAlpha(sel ? 215 : 135);
			p.setBrush(fill);
			p.setPen(sel ? QPen(Qt::white, 2) : QPen(QColor(255, 255, 255, 45), 1));
			p.drawRoundedRect(r, 8, 8);

			auto f = font();
			f.setPointSize(8);
			f.setBold(sel);
			p.setFont(f);
			p.setPen(Qt::white);
			const auto txt = u"%1 (%2s)"_q.arg(c.label).arg(dur, 0, 'f', 1);
			p.drawText(r.adjusted(6, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft,
				p.fontMetrics().elidedText(txt, Qt::ElideRight, std::max(8, r.width() - 12)));
			acc += dur;
		}

		// Audio BGM track strip below video clips
		const auto audioR = QRect(track.left(), track.top() + 46, track.width(), 24);
		p.setPen(Qt::NoPen);
		p.setBrush(_proj->bgmPath.isEmpty()
			? QColor(fg.red(), fg.green(), fg.blue(), 14)
			: QColor(0x28, 0xc7, 0x7e, 60));
		p.drawRoundedRect(audioR, 6, 6);
		auto af = font();
		af.setPointSize(8);
		p.setFont(af);
		p.setPen(_proj->bgmPath.isEmpty() ? sub : QColor(0x5a, 0xef, 0xa8));
		const auto audioTxt = _proj->bgmPath.isEmpty()
			? u"🎵 Audio Track: Original clip sound (%1%) — tap '+ Audio / SFX' to add BGM"_q.arg(_proj->origVolumePct)
			: u"🎵 BGM: %1 (%2%) + Original (%3%)"_q
				.arg(QFileInfo(_proj->bgmPath).fileName())
				.arg(_proj->bgmVolumePct)
				.arg(_proj->origVolumePct);
		p.drawText(audioR.adjusted(8, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft,
			p.fontMetrics().elidedText(audioTxt, Qt::ElideRight, audioR.width() - 16));

		// Playhead needle
		if (!_proj->clips.empty()) {
			const auto px = track.left()
				+ int(std::round((std::clamp(_proj->playhead, 0.0, total) / total) * track.width()));
			p.setPen(QPen(QColor(0xff, 0x4b, 0x5c), 2));
			p.drawLine(px, track.top() - 4, px, audioR.bottom() + 2);
			p.setBrush(QColor(0xff, 0x4b, 0x5c));
			p.setPen(Qt::NoPen);
			p.drawEllipse(QPoint(px, track.top() - 4), 4, 4);
		}
		Q_UNUSED(accent);
	}

private:
	[[nodiscard]] QRect trackRect() const {
		return QRect(24, 14, std::max(100, width() - 48), 72);
	}

	void handlePointer(QPoint pos, bool selectClip) {
		const auto total = _proj->totalDuration();
		if (total <= 0.01) {
			return;
		}
		const auto tr = trackRect();
		const auto ratio = std::clamp(double(pos.x() - tr.left()) / std::max(1, tr.width()), 0.0, 1.0);
		_proj->playhead = ratio * total;
		if (selectClip) {
			double acc = 0.0;
			for (int i = 0; i != int(_proj->clips.size()); ++i) {
				const auto dur = _proj->clips[i].outputDuration();
				if (_proj->playhead <= acc + dur || i == int(_proj->clips.size()) - 1) {
					_proj->selectedClip = i;
					break;
				}
				acc += dur;
			}
			if (_onSelect) {
				_onSelect();
			}
		}
		update();
	}

	std::shared_ptr<Project> _proj;
	Fn<void()> _onScrub;
	Fn<void()> _onSelect;
	bool _dragging = false;
};

} // namespace

void OpenEditor(
		std::shared_ptr<Ui::Show> show,
		QString initialPath,
		Fn<void(QString exportedPath, bool asRound, bool asSticker)> onExport) {
	if (!show) {
		return;
	}
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"xogram Cut — Video Editor"_q));
		box->setWidth(kEditorWidth);
		const auto content = box->verticalLayout();

		const auto proj = std::make_shared<Project>();
		const auto activeTab = std::make_shared<int>(0);
		const auto busy = std::make_shared<bool>(false);
		const auto weakBox = base::make_weak(box.get());

		static const QColor kClipPalette[6] = {
			QColor(0x3b, 0x82, 0xf6),
			QColor(0x8b, 0x5c, 0xf6),
			QColor(0xec, 0x48, 0x99),
			QColor(0x10, 0xb9, 0x81),
			QColor(0xf5, 0x9e, 0x0b),
			QColor(0x06, 0xb6, 0xd4),
		};

		const auto addClipFile = [=](const QString &path) {
			Clip c;
			if (!ProbeClip(path, c)) {
				return false;
			}
			c.color = kClipPalette[proj->clips.size() % 6];
			proj->clips.push_back(std::move(c));
			proj->selectedClip = int(proj->clips.size()) - 1;
			return true;
		};
		if (!initialPath.isEmpty()) {
			addClipFile(initialPath);
		}

		const auto preview = content->add(object_ptr<VideoPreviewWidget>(content));
		const auto frameSeq = std::make_shared<int>(0);
		const auto refreshPreview = [=] {
			if (proj->clips.empty()) {
				preview->setFrame(QImage(), *proj);
				return;
			}
			double acc = 0.0;
			int ci = 0;
			double localT = 0.0;
			for (int i = 0; i != int(proj->clips.size()); ++i) {
				const auto dur = proj->clips[i].outputDuration();
				if (proj->playhead <= acc + dur || i == int(proj->clips.size()) - 1) {
					ci = i;
					localT = std::clamp(proj->playhead - acc, 0.0, dur);
					break;
				}
				acc += dur;
			}
			const auto clip = proj->clips[ci];
			const auto srcTime = std::clamp(
				clip.trimStart + localT * clip.speed,
				clip.trimStart,
				std::max(clip.trimStart, clip.trimEnd - 0.05));
			const auto seq = ++(*frameSeq);
			const auto snap = *proj;
			crl::async([=] {
				auto img = ExtractPreviewFrame(clip.path, srcTime);
				crl::on_main([=] {
					if (weakBox && *frameSeq == seq) {
						preview->setFrame(img, snap);
					}
				});
			});
		};

		const auto bodyHost = std::make_shared<Ui::VerticalLayout*>(nullptr);
		const auto rebuildBody = std::make_shared<Fn<void()>>();
		const auto timeline = content->add(object_ptr<VideoTimelineWidget>(
			content,
			proj,
			refreshPreview,
			[=] {
				if (*rebuildBody) {
					(*rebuildBody)();
				}
			}));

		// Quick timeline action chips
		const auto actionBar = content->add(object_ptr<Cards::Chips>(
			content,
			std::vector<QString>{
				u"+ Add Clip"_q,
				u"✂ Split"_q,
				u"Trim In"_q,
				u"Trim Out"_q,
				u"← Move"_q,
				u"Move →"_q,
				u"🗑 Delete"_q,
				u"🎵 + Audio/SFX"_q,
			},
			-1));

		const auto tabChips = content->add(object_ptr<Cards::Chips>(
			content,
			std::vector<QString>{
				u"Clips & Speed"_q,
				u"Overdrive FX"_q,
				u"Audio & Meme Voice"_q,
				u"Titles & Export"_q,
			},
			0));

		const auto statusLabel = content->add(
			object_ptr<Ui::FlatLabel>(
				content,
				u"Click timeline to scrub · Split clips to cut funny moments · Apply Overdrive FX & Meme Voice"_q,
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto host = content->add(object_ptr<Ui::VerticalLayout>(content));
		*bodyHost = host;

		actionBar->chosenChanges() | rpl::on_next([=](int idx) {
			if (idx == 0) {
				FileDialog::GetOpenPath(
					box.get(),
					u"Add video clip"_q,
					u"Videos (*.mp4 *.webm *.mov *.mkv *.gif *.avi);;All Files (*)"_q,
					crl::guard(box, [=](FileDialog::OpenResult &&res) {
						if (!res.paths.isEmpty() && addClipFile(res.paths.front())) {
							timeline->update();
							refreshPreview();
							if (*rebuildBody) (*rebuildBody)();
						}
					}));
			} else if (idx == 1) {
				// Split at playhead
				double acc = 0.0;
				for (int i = 0; i != int(proj->clips.size()); ++i) {
					const auto dur = proj->clips[i].outputDuration();
					if (proj->playhead > acc + 0.25 && proj->playhead < acc + dur - 0.25) {
						const auto localOut = proj->playhead - acc;
						const auto splitSrc = proj->clips[i].trimStart + localOut * proj->clips[i].speed;
						Clip right = proj->clips[i];
						proj->clips[i].trimEnd = splitSrc;
						right.trimStart = splitSrc;
						right.color = kClipPalette[(proj->clips.size() + 2) % 6];
						proj->clips.insert(proj->clips.begin() + i + 1, std::move(right));
						proj->selectedClip = i + 1;
						timeline->update();
						if (*rebuildBody) (*rebuildBody)();
						box->showToast(u"Clip split at %1!"_q.arg(FormatTime(proj->playhead)));
						return;
					}
					acc += dur;
				}
				box->showToast(u"Move playhead inside a clip to split it."_q);
			} else if (idx == 2 || idx == 3) {
				// Trim In / Trim Out selected clip at playhead
				if (proj->selectedClip < 0 || proj->selectedClip >= int(proj->clips.size())) {
					return;
				}
				double acc = 0.0;
				for (int i = 0; i != proj->selectedClip; ++i) {
					acc += proj->clips[i].outputDuration();
				}
				auto &c = proj->clips[proj->selectedClip];
				const auto localOut = std::clamp(proj->playhead - acc, 0.0, c.outputDuration());
				const auto srcAt = c.trimStart + localOut * c.speed;
				if (idx == 2 && srcAt < c.trimEnd - 0.25) {
					c.trimStart = srcAt;
					proj->playhead = acc;
				} else if (idx == 3 && srcAt > c.trimStart + 0.25) {
					c.trimEnd = srcAt;
				}
				timeline->update();
				refreshPreview();
				if (*rebuildBody) (*rebuildBody)();
			} else if (idx == 4 && proj->selectedClip > 0) {
				std::swap(proj->clips[proj->selectedClip], proj->clips[proj->selectedClip - 1]);
				--proj->selectedClip;
				timeline->update();
				refreshPreview();
			} else if (idx == 5 && proj->selectedClip >= 0 && proj->selectedClip + 1 < int(proj->clips.size())) {
				std::swap(proj->clips[proj->selectedClip], proj->clips[proj->selectedClip + 1]);
				++proj->selectedClip;
				timeline->update();
				refreshPreview();
			} else if (idx == 6 && proj->selectedClip >= 0 && proj->selectedClip < int(proj->clips.size())) {
				proj->clips.erase(proj->clips.begin() + proj->selectedClip);
				if (proj->selectedClip >= int(proj->clips.size())) {
					proj->selectedClip = int(proj->clips.size()) - 1;
				}
				proj->playhead = std::min(proj->playhead, proj->totalDuration());
				timeline->update();
				refreshPreview();
				if (*rebuildBody) (*rebuildBody)();
			} else if (idx == 7) {
				FileDialog::GetOpenPath(
					box.get(),
					u"Choose background music or meme SFX"_q,
					u"Audio (*.mp3 *.wav *.ogg *.m4a *.flac);;All Files (*)"_q,
					crl::guard(box, [=](FileDialog::OpenResult &&res) {
						if (!res.paths.isEmpty()) {
							proj->bgmPath = res.paths.front();
							timeline->update();
							if (*rebuildBody) (*rebuildBody)();
							box->showToast(u"Audio track attached!"_q);
						}
					}));
			}
		}, actionBar->lifetime());

		*rebuildBody = [=] {
			while (host->count() > 0) {
				delete host->widgetAt(0);
			}
			const int tab = *activeTab;
			if (tab == 0) {
				// Clips & Speed & Transitions
				Ui::AddSubsectionTitle(host, rpl::single(u"Selected Clip Speed"_q));
				const double speeds[7] = { 0.5, 0.75, 1.0, 1.25, 1.5, 2.0, 3.0 };
				int selSpeed = 2;
				if (proj->selectedClip >= 0 && proj->selectedClip < int(proj->clips.size())) {
					const auto cur = proj->clips[proj->selectedClip].speed;
					for (int i = 0; i != 7; ++i) {
						if (std::abs(speeds[i] - cur) < 0.05) selSpeed = i;
					}
				}
				const auto spChips = host->add(object_ptr<Cards::Chips>(
					host,
					std::vector<QString>{ u"0.5x"_q, u"0.75x"_q, u"1.0x"_q, u"1.25x"_q, u"1.5x"_q, u"2.0x"_q, u"3.0x"_q },
					selSpeed));
				spChips->chosenChanges() | rpl::on_next([=](int i) {
					if (proj->selectedClip >= 0 && proj->selectedClip < int(proj->clips.size()) && i >= 0 && i < 7) {
						proj->clips[proj->selectedClip].speed = speeds[i];
						timeline->update();
						refreshPreview();
					}
				}, spChips->lifetime());

				Ui::AddSubsectionTitle(host, rpl::single(u"Transitions Between Clips"_q));
				const auto trChips = host->add(object_ptr<Cards::Chips>(
					host,
					std::vector<QString>{ u"Hard Cut"_q, u"Crossfade"_q, u"Fade Black"_q, u"Slide Left"_q, u"Wipe Left"_q, u"Circle Open"_q },
					int(proj->transition)));
				trChips->chosenChanges() | rpl::on_next([=](int i) {
					proj->transition = TransitionKind(std::clamp(i, 0, 5));
				}, trChips->lifetime());

				Ui::AddSubsectionTitle(host, rpl::single(u"Orientation / Flip"_q));
				const auto rotChips = host->add(object_ptr<Cards::Chips>(
					host,
					std::vector<QString>{ u"Normal"_q, u"Flip H"_q, u"Rotate 90°"_q, u"Rotate 180°"_q, u"Rotate 270°"_q },
					proj->transformMode));
				rotChips->chosenChanges() | rpl::on_next([=](int i) {
					proj->transformMode = std::clamp(i, 0, 4);
				}, rotChips->lifetime());
			} else if (tab == 1) {
				// Overdrive FX & Posterize Time
				Ui::AddSubsectionTitle(host, rpl::single(u"Overdrive Color & FX Presets"_q));
				const auto fxChips = host->add(object_ptr<Cards::Chips>(
					host,
					std::vector<QString>{
						u"None"_q, u"Cinematic"_q, u"Cyber Neon"_q, u"VHS Signal"_q, u"PSX Retro"_q,
						u"Deep Glow"_q, u"Thermal"_q, u"B&W Film"_q, u"Vintage"_q, u"High Contrast"_q,
					},
					int(proj->look)));
				fxChips->chosenChanges() | rpl::on_next([=](int i) {
					proj->look = LookPreset(std::clamp(i, 0, 9));
				}, fxChips->lifetime());

				Ui::AddSubsectionTitle(host, rpl::single(u"Posterize Time (Stop-Motion / Spider-Verse FPS)"_q));
				const int fpsVals[4] = { 0, 6, 12, 15 };
				int curFpsIdx = (proj->posterizeFps == 6) ? 1 : (proj->posterizeFps == 12) ? 2 : (proj->posterizeFps == 15) ? 3 : 0;
				const auto fpsChips = host->add(object_ptr<Cards::Chips>(
					host,
					std::vector<QString>{ u"Native FPS"_q, u"6 FPS"_q, u"12 FPS"_q, u"15 FPS"_q },
					curFpsIdx));
				fpsChips->chosenChanges() | rpl::on_next([=](int i) {
					proj->posterizeFps = fpsVals[std::clamp(i, 0, 3)];
				}, fpsChips->lifetime());

				const auto addFxToggle = [&](const QString &name, bool init, Fn<void(bool)> fn) {
					const auto b = Settings::AddButtonWithIcon(host, rpl::single(name), st::settingsButtonNoIcon);
					b->toggleOn(rpl::single(init));
					b->toggledChanges() | rpl::on_next(std::move(fn), b->lifetime());
				};
				addFxToggle(u"Chromatic Prism (RGB Split)"_q, proj->chromaticSplit, [=](bool v) { proj->chromaticSplit = v; });
				addFxToggle(u"35mm Film Grain"_q, proj->filmGrain, [=](bool v) { proj->filmGrain = v; });
				addFxToggle(u"Cinematic Vignette"_q, proj->vignette, [=](bool v) { proj->vignette = v; });
			} else if (tab == 2) {
				// Audio & Overdrive Meme Voice
				Ui::AddSubsectionTitle(host, rpl::single(u"Overdrive Meme Voice & Studio FX (Safe Limiter ON)"_q));
				const auto avChips = host->add(object_ptr<Cards::Chips>(
					host,
					std::vector<QString>{
						u"Clean"_q, u"Studio Voice"_q, u"Bass Boost"_q, u"Safe Earrape"_q,
						u"Chipmunk"_q, u"Demon Deep"_q, u"Robot"_q, u"Telephone"_q,
						u"Cave Echo"_q, u"Slowed+Reverb"_q, u"8-Bit"_q, u"Underwater"_q, u"Megaphone"_q,
					},
					int(proj->audioPreset)));
				avChips->chosenChanges() | rpl::on_next([=](int i) {
					proj->audioPreset = AudioPreset(std::clamp(i, 0, 12));
				}, avChips->lifetime());

				Ui::AddSubsectionTitle(host, rpl::single(u"Original Clip Volume"_q));
				const int vols[4] = { 0, 50, 100, 150 };
				int vIdx = (proj->origVolumePct == 0) ? 0 : (proj->origVolumePct == 50) ? 1 : (proj->origVolumePct == 150) ? 3 : 2;
				const auto vChips = host->add(object_ptr<Cards::Chips>(
					host,
					std::vector<QString>{ u"Mute (0%)"_q, u"50%"_q, u"100%"_q, u"150%"_q },
					vIdx));
				vChips->chosenChanges() | rpl::on_next([=](int i) {
					proj->origVolumePct = vols[std::clamp(i, 0, 3)];
					timeline->update();
				}, vChips->lifetime());

				if (!proj->bgmPath.isEmpty()) {
					Ui::AddSubsectionTitle(host, rpl::single(u"Added Music / SFX Track Volume"_q));
					const int bvols[3] = { 30, 60, 100 };
					int bIdx = (proj->bgmVolumePct <= 35) ? 0 : (proj->bgmVolumePct >= 85) ? 2 : 1;
					const auto bChips = host->add(object_ptr<Cards::Chips>(
						host,
						std::vector<QString>{ u"30%"_q, u"60%"_q, u"100%"_q, u"Remove Track"_q },
						bIdx));
					bChips->chosenChanges() | rpl::on_next([=](int i) {
						if (i == 3) {
							proj->bgmPath.clear();
							timeline->update();
							if (*rebuildBody) (*rebuildBody)();
						} else if (i >= 0 && i < 3) {
							proj->bgmVolumePct = bvols[i];
							timeline->update();
						}
					}, bChips->lifetime());
				}
			} else if (tab == 3) {
				// Titles & Export
				Ui::AddSubsectionTitle(host, rpl::single(u"Title / Meme Text Overlay"_q));
				const auto titleField = host->add(
					object_ptr<Ui::InputField>(
						host,
						st::defaultInputField,
						rpl::single(u"Enter text to burn onto video…"_q),
						proj->titleText),
					st::boxRowPadding);
				titleField->changes() | rpl::on_next([=] {
					proj->titleText = titleField->getLastText();
					if (!proj->titleText.trimmed().isEmpty() && proj->titlePosition == 0) {
						proj->titlePosition = 3;
					}
					refreshPreview();
				}, titleField->lifetime());

				const auto posChips = host->add(object_ptr<Cards::Chips>(
					host,
					std::vector<QString>{ u"Text: Off"_q, u"Top"_q, u"Center"_q, u"Bottom"_q },
					proj->titlePosition));
				posChips->chosenChanges() | rpl::on_next([=](int i) {
					proj->titlePosition = std::clamp(i, 0, 3);
					refreshPreview();
				}, posChips->lifetime());

				const auto styChips = host->add(object_ptr<Cards::Chips>(
					host,
					std::vector<QString>{ u"White Outline"_q, u"Yellow Meme"_q, u"Neon Cyan"_q },
					proj->titleStyle));
				styChips->chosenChanges() | rpl::on_next([=](int i) {
					proj->titleStyle = std::clamp(i, 0, 2);
					refreshPreview();
				}, styChips->lifetime());

				Ui::AddSubsectionTitle(host, rpl::single(u"Export Preset"_q));
				const auto expChips = host->add(object_ptr<Cards::Chips>(
					host,
					std::vector<QString>{
						u"MP4 (H.264)"_q,
						u"Round Video (1:1)"_q,
						u"Video Sticker (512px WebM)"_q,
						u"Shorts 9:16 (Blurred BG)"_q,
						u"Animated GIF"_q,
					},
					int(proj->exportPreset)));
				expChips->chosenChanges() | rpl::on_next([=](int i) {
					proj->exportPreset = ExportPreset(std::clamp(i, 0, 4));
				}, expChips->lifetime());
			}
			host->resizeToWidth(box->width());
		};

		tabChips->chosenChanges() | rpl::on_next([=](int i) {
			*activeTab = i;
			(*rebuildBody)();
		}, tabChips->lifetime());

		const auto doExport = [=](bool saveDisk) {
			if (*busy) {
				return;
			}
			if (proj->clips.empty()) {
				box->showToast(u"Add a video clip first."_q);
				return;
			}
			*busy = true;
			statusLabel->setText(u"Rendering video in background with ffmpeg… please wait."_q);
			const auto snapshot = *proj;
			crl::async([=] {
				QString err;
				const auto out = RenderProject(snapshot, &err);
				crl::on_main([=] {
					*busy = false;
					if (out.isEmpty()) {
						const auto msg = err.isEmpty() ? u"Render failed."_q : err;
						if (const auto b = weakBox.get()) {
							statusLabel->setText(u"Error: "_q + msg);
							b->showToast(msg);
						} else {
							show->showToast(msg);
						}
						return;
					}
					const auto asRound = (snapshot.exportPreset == ExportPreset::TelegramRound);
					const auto asSticker = (snapshot.exportPreset == ExportPreset::VideoSticker);
					if (saveDisk || !onExport) {
						const auto destDir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
						FileDialog::GetWritePath(
							weakBox ? weakBox.get() : nullptr,
							u"Save edited video"_q,
							QString(),
							QDir(destDir).filePath(QFileInfo(out).fileName()),
							[=](QString &&target) {
								if (target.isEmpty()) {
									return;
								}
								QFile::remove(target);
								const auto ok = QFile::copy(out, target);
								show->showToast(ok
									? u"Saved: %1"_q.arg(QFileInfo(target).fileName())
									: u"Could not save video."_q);
							});
						if (const auto b = weakBox.get()) {
							b->closeBox();
						}
					} else {
						if (const auto b = weakBox.get()) {
							b->closeBox();
						}
						onExport(out, asRound, asSticker);
					}
				});
			});
		};

		(*rebuildBody)();
		refreshPreview();

		box->addLeftButton(rpl::single(u"Save to Disk"_q), [=] { doExport(true); });
		if (onExport) {
			box->addButton(rpl::single(u"Export & Send"_q), [=] { doExport(false); });
		}
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
}

} // namespace Xogram::VideoEditor
