// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "base/bytes.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtGui/QImage>

#include <vector>

namespace Xogram::VoiceMod {

struct VoicePreset {
	QString id;
	QString name;
	QString category = u"Voice"_q;
	bool builtIn = false;

	double pitchSemitones = 0.0; // -12..+12 (granular overlap-add pitch shift)
	int formantShift = 0;        // -100..+100 (timbre brightness/warmth)
	int ringModHz = 0;           // 0..320 Hz (Robot / Cyber)
	int radioBandpass = 0;       // 0..100 (Walkie-Talkie / Telephone)
	int driveDistortion = 0;     // 0..100 (Megaphone / Saturation)
	int reverbMix = 0;           // 0..100 (Schroeder multi-tap reverb)
	int echoDelayMs = 0;         // 0..450 ms
	int echoFeedback = 35;       // 0..75 %
	int bassBoost = 0;           // 0..100
	int bitcrushBits = 0;        // 0=off, 3..12 bits
	int vibratoDepth = 0;        // 0..100
	bool spatial8D = false;      // Spatial 8D auto-pan/phase sweep
};

enum class RoundFilterKind : int {
	None = 0,
	CyberNeon = 1,
	VhsRetro = 2,
	Thermal = 3,
	AnimeGlow = 4,
	Pixel8Bit = 5,
	GlitchRgb = 6,
	BwNoir = 7,
	VintageWarm = 8,
	DreamyBokeh = 9,
	ComicHalftone = 10,
	MatrixGreen = 11,
};

enum class RoundMaskOverlay : int {
	None = 0,
	CatEars = 1,
	CyberVisor = 2,
	DealGlasses = 3,
	GoldenCrown = 4,
	AngelHalo = 5,
	DevilHorns = 6,
	NeonLiveFrame = 7,
	HeartAura = 8,
	AnimeBlush = 9,
	CustomImage = 10,
};

struct RoundMaskPreset {
	QString id;
	QString name;
	QString author = u"xogram"_q;
	bool builtIn = false;

	RoundFilterKind filter = RoundFilterKind::None;
	int filterIntensity = 85; // 0..100
	RoundMaskOverlay overlay = RoundMaskOverlay::None;
	QString customImagePath;
	QImage cachedImage;

	bool trackFace = true;
	double offsetX = 0.0;     // -60..+60 %
	double offsetY = 0.0;     // -60..+60 %
	double scalePct = 100.0;  // 25..220 %
	double rotateDeg = 0.0;   // -45..+45 deg
	int opacityPct = 100;     // 10..100 %
};

struct VoiceModSettings {
	bool voiceEnabled = false;
	bool liveSegmentToggle = true; // Toggling FX mid-recording affects only the ON time segments!
	QString activeVoicePresetId = u"off"_q;
	VoicePreset activeVoice;
	std::vector<VoicePreset> customVoicePresets;
	QString customSamplePath;

	bool roundEnabled = false;
	QString activeMaskPresetId = u"none"_q;
	RoundMaskPreset activeMask;
	std::vector<RoundMaskPreset> customMaskPresets;
	QString customPreviewPhotoPath;
};

void Init();
[[nodiscard]] VoiceModSettings &Current();
void Save();

[[nodiscard]] const std::vector<VoicePreset> &BuiltInVoicePresets();
[[nodiscard]] const std::vector<RoundMaskPreset> &BuiltInMaskPresets();

[[nodiscard]] bool HasActiveVoiceFx();
[[nodiscard]] bool HasActiveRoundFx();

// Selects a preset by id (searches built-in + custom).
void SelectVoicePreset(const QString &id);
void SelectMaskPreset(const QString &id);
void SaveCustomVoicePreset(const VoicePreset &preset);
void SaveCustomMaskPreset(const RoundMaskPreset &preset);
void DeleteCustomVoicePreset(const QString &id);
void DeleteCustomMaskPreset(const QString &id);

// Shareable .xgvoice and .xgmask import/export (self-contained JSON with embedded PNG for masks).
[[nodiscard]] bool ExportVoicePresetFile(const VoicePreset &p, const QString &path, QString *err = nullptr);
[[nodiscard]] bool ImportVoicePresetFile(const QString &path, VoicePreset *out, QString *err = nullptr);
[[nodiscard]] bool ExportMaskPresetFile(const RoundMaskPreset &m, const QString &path, QString *err = nullptr);
[[nodiscard]] bool ImportMaskPresetFile(const QString &path, RoundMaskPreset *out, QString *err = nullptr);

// Pure in-process DSP processing on mono/stereo float PCM @ sampleRate.
void ApplyVoiceDsp(std::vector<float> &monoPcm, int sampleRate, const VoicePreset &p);

// Builds an in-memory 44.1kHz stereo 16-bit WAV preview buffer of either the user's
// recorded/custom sample or the built-in demo phrase processed through `preset`.
[[nodiscard]] bytes::vector BuildVoicePreviewWav(const VoicePreset &preset);

// Saves a freshly recorded microphone OGG/Opus clip as the user's real voice sample
// for auditioning VoiceMod presets, and updates Current().customSamplePath.
[[nodiscard]] bool SaveRecordedVoiceSample(const QByteArray &oggBytes);
void ClearRecordedVoiceSample();

// Full in-process OGG/Opus voice message processing (libavformat/libavcodec/libswresample).
// Returns processed OGG/Opus bytes and recomputed Telegram 100-bar waveform.
struct ProcessedVoice {
	QByteArray oggBytes;
	QByteArray waveform; // 100 values in 0..31
	bool ok = false;
};
[[nodiscard]] ProcessedVoice ProcessVoiceOgg(const QByteArray &inOgg, const VoicePreset &preset);

// Live mid-recording segment timeline (keeps OFF segments clean, applies FX only to ON segments!)
void BeginVoiceTimeline();
void MarkVoiceTimelineToggle(qint64 elapsedMs);
[[nodiscard]] bool ShouldProcessRecordedVoice();
[[nodiscard]] ProcessedVoice ProcessRecordedVoiceOgg(const QByteArray &inOgg);

// Real-time round video frame processor (filters + AR mask + smooth skin-centroid face tracking).
void ApplyRoundFx(QImage &frame, int frameIndex, const RoundMaskPreset &preset);
void ApplyActiveRoundFx(QImage &frame, int frameIndex);

// Generates a crisp studio demo portrait image for live round mask previewing.
[[nodiscard]] QImage DemoPortraitImage(int side = 280);

} // namespace Xogram::VoiceMod
