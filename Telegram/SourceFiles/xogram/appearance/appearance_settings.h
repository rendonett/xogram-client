// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtGui/QColor>
#include <QtCore/QRectF>
#include <QtCore/QString>
#include <map>
#include <vector>

class QPainter;

namespace Xogram::Appearance {

struct ThreadKey {
	uint64 peerId = 0;
	int64 topicRootId = 0;
	bool isChannel = false;

	[[nodiscard]] bool empty() const {
		return peerId == 0;
	}
	[[nodiscard]] bool hasTopic() const {
		return peerId != 0 && topicRootId != 0;
	}
	[[nodiscard]] QString id() const;
	[[nodiscard]] QString peerOnlyId() const;

	friend bool operator==(const ThreadKey &, const ThreadKey &) = default;
};

enum class BackgroundType {
	None,
	Image,
	Gif,
	Video,
};

enum class BackgroundFit {
	Cover,
	Contain,
	Tile,
};

struct BackgroundConfig {
	BackgroundType type = BackgroundType::None;
	QString path;
	BackgroundFit fit = BackgroundFit::Cover;
	int brightness = 0;    // -100..100
	int contrast = 0;      // -100..100
	int saturation = 0;    // -100..100
	int blur = 0;          // 0..60
	int glow = 0;          // 0..100
	int vignette = 0;      // 0..100
	QColor tintColor = QColor(0, 0, 0);
	int tintOpacity = 0;   // 0..100
	double speed = 1.0;    // 0.25..2.0
	bool paused = false;

	[[nodiscard]] bool active() const {
		return (type != BackgroundType::None) && !path.isEmpty();
	}
	[[nodiscard]] uint64 filterHash() const;
};

enum class BubbleStyleMode {
	Default,
	LiquidGlass,
	FrostedGlass,
	OutlineNeon,
	GradientGlow,
	SolidCustom,
};

struct BubbleStyle {
	BubbleStyleMode mode = BubbleStyleMode::Default;
	int opacity = 78;       // 10..100
	int radius = 16;        // 0..24
	int glassBlur = 75;     // 0..100
	int specular = 70;      // 0..100
	int borderWidth = 1;    // 0..3
	int shadow = 45;        // 0..100
	bool useCustomColors = false;
	QColor fillColor1 = QColor(30, 38, 54);
	QColor fillColor2 = QColor(42, 72, 118);
	QColor borderColor = QColor(255, 255, 255, 110);
};

struct BubbleSettings {
	bool unifyAll = true;
	BubbleStyle incoming;
	BubbleStyle outgoing;
	BubbleStyle channel;

	BubbleSettings();
};

enum class ThemeElement {
	WindowBg,
	ChatBg,
	ChatListBg,
	ChatListSelected,
	FolderRailBg,
	TopBarBg,
	ComposeBarBg,
	ProfileCoverBg,
	ProfileButtonBg,
	ProfileButtonFg,
	PrimaryText,
	SecondaryText,
	Accent,
	UnreadBadgeBg,
	IncomingBubble,
	OutgoingBubble,
	IncomingText,
	OutgoingText,
	ServicePillBg,
	ButtonBg,
	DangerFg,
	PopupBg,
	Scrollbar,
	VoiceMedia,
	Divider,
	NotesBg,
	NotesAccent,
	Count,
};

struct PaletteConfig {
	bool enabled = false;
	QString activePreset = u"Default"_q;
	bool dark = true;

	QColor windowBg = QColor(0x16, 0x1b, 0x24);
	QColor chatBg = QColor(0x0f, 0x14, 0x1d);
	QColor chatListBg = QColor(0x12, 0x16, 0x1e);
	QColor chatListSelected = QColor(0x25, 0x3b, 0x5c);
	QColor folderRailBg = QColor(0x0d, 0x10, 0x17);
	QColor topBarBg = QColor(0x15, 0x1a, 0x23);
	QColor composeBarBg = QColor(0x15, 0x1a, 0x23);
	QColor profileCoverBg = QColor(0x1c, 0x23, 0x31);
	QColor profileButtonBg = QColor(0x14, 0x19, 0x24);
	QColor profileButtonFg = QColor(0xf0, 0xf4, 0xfc);
	QColor primaryText = QColor(0xf0, 0xf4, 0xfc);
	QColor secondaryText = QColor(0x8e, 0x9b, 0xb0);
	QColor accent = QColor(0x4f, 0xa8, 0xff);
	QColor unreadBadgeBg = QColor(0x4f, 0xa8, 0xff);
	QColor incomingBubble = QColor(0x1f, 0x27, 0x36);
	QColor outgoingBubble = QColor(0x26, 0x4c, 0x7a);
	QColor incomingText = QColor(0xf2, 0xf5, 0xfc);
	QColor outgoingText = QColor(0xff, 0xff, 0xff);
	QColor servicePillBg = QColor(0x15, 0x1a, 0x23);
	QColor buttonBg = QColor(0x3a, 0x86, 0xe8);
	QColor dangerFg = QColor(0xef, 0x5b, 0x5b);
	QColor popupBg = QColor(0x18, 0x1e, 0x2a);
	QColor scrollbar = QColor(0x7c, 0x96, 0xb8);
	QColor voiceMedia = QColor(0x4f, 0xa8, 0xff);
	QColor divider = QColor(0x28, 0x32, 0x44);
	QColor notesBg = QColor(0x16, 0x1b, 0x24);
	QColor notesAccent = QColor(0x4f, 0xa8, 0xff);

	[[nodiscard]] QColor colorOf(ThemeElement el) const;
	void setColorOf(ThemeElement el, const QColor &c);
};

struct NotesAppearance {
	bool syncWithTheme = true;
	bool overrideNotesTheme = true; // override Notes' own theme preset for 100% unified style
	bool transparent = true;
	int opacity = 72;        // 15..100
	int sidebarOpacity = 64; // 15..100
	int glassBlur = 75;      // 0..100
	bool customColors = false;
	QColor surfaceColor = QColor(0x16, 0x1b, 0x24);
	QColor sidebarColor = QColor(0x11, 0x15, 0x1d);
	QColor accentColor = QColor(0x4f, 0xa8, 0xff);
	QColor textColor = QColor(0xf0, 0xf4, 0xfc);
};

struct ProfileAutomation {
	bool scheduleEnabled = false;
	QString dayProfileRef = u"preset:LiquidGlassLight"_q;
	QString nightProfileRef = u"preset:ObsidianFrost"_q;
	int dayHour = 8;    // 0..23
	int nightHour = 20; // 0..23

	bool streamerSwitchProfile = true;
	QString streamerProfileRef = u"preset:ObsidianFrost"_q;
	bool streamerHidePreviews = true;
	bool streamerHideAvatars = true;
};

enum class ComposeFxPreset : int {
	Off = 0,
	CyberNeon = 1,
	Glitch = 2,
	AnimeSakura = 3,
	Matrix = 4,
	Ember = 5,
	LiquidGlass = 6,
	Lightning = 7,
	PixelArcade = 8,
	Galaxy = 9,
	Snowfall = 10,
	NeonHearts = 11,
	Confetti = 12,
	InkSplash = 13,
	CustomImage = 14,
};

enum class DeleteFxStyle : int {
	MatchPreset = 0,
	Shatter = 1,
	GlitchTear = 2,
	SmokePuff = 3,
	Implode = 4,
	CustomImage = 5,
	Off = 6,
};

struct CustomFxPreset {
	QString name;
	int preset = int(ComposeFxPreset::CustomImage);
	int deleteStyle = int(DeleteFxStyle::CustomImage);
	int intensity = 70;
	int speed = 100;
	bool useAccentColor = false;
	QString customTypeImage;
	QString customDeleteImage;
	QString customSendImage;
	int customSpriteSize = 28;
	int customParticleCount = 4;
	int customGravity = 80;
	int customSpread = 120;
	int customSpin = 180;
	bool customTintAccent = false;
};

struct ComposeFxConfig {
	bool enabled = true;
	ComposeFxPreset preset = ComposeFxPreset::CyberNeon;
	bool onType = true;
	bool onDelete = true;
	bool onSend = true;
	bool onClickRipple = false;
	bool comboHud = true;
	DeleteFxStyle deleteStyle = DeleteFxStyle::Shatter;
	int intensity = 65; // 20..100
	int speed = 100;    // 50..200
	bool useAccentColor = true;

	// Custom Image Sprite particle settings
	QString customTypeImage;
	QString customDeleteImage;
	QString customSendImage;
	int customSpriteSize = 28;    // 10..72 px
	int customParticleCount = 4;  // 1..14
	int customGravity = 80;       // -220..320
	int customSpread = 120;       // 20..280
	int customSpin = 180;         // 0..420 deg/s
	bool customTintAccent = false;

	std::vector<CustomFxPreset> savedPresets;
};

enum class VoicePillStyle : int {
	LiquidGlass = 0,
	NeonGlow = 1,
	SolidAccent = 2,
	MinimalOutline = 3,
};

enum class VoiceBannerAnim : int {
	SoundwaveBars = 0,
	ShimmerGlow = 1,
	PulseRings = 2,
	MatrixSpectrum = 3,
	StaticMinimal = 4,
};

enum class SpeechEngine : int {
	TinyAsr = 0,     // Telegram native tinyasr + tinylid (lightweight, fast, default)
	WhisperCpp = 1,  // Legacy local whisper.cpp (Base / Small / Large-v3-Turbo)
};

enum class OutgoingVoiceMode : int {
	VoiceOnly = 0,         // Normal voice message (manual -> Text pill still works)
	TextOnly = 1,          // Transcribe recorded voice and send as plain text instead of voice
	VoiceWithCaption = 2,  // Transcribe recorded voice and attach text as voice caption
};

enum class WhisperModelTier : int {
	Base = 0,          // ggml-base-q5_1.bin (~57 MB, fast)
	Small = 1,         // ggml-small-q5_1.bin (~182 MB, balanced RU/EN, default)
	LargeV3Turbo = 2,  // ggml-large-v3-turbo-q5_0.bin (~574 MB, pro Russian/multi)
};

struct VoiceUiConfig {
	bool syncWithTheme = true;
	bool unifyAllMenus = true;           // Apply unified pill/card style to Command Palette, Converter, Proxy, Sticker Studio, Aa button
	VoicePillStyle pillStyle = VoicePillStyle::LiquidGlass;
	VoiceBannerAnim bannerAnim = VoiceBannerAnim::SoundwaveBars;
	int pillRadius = 17; // 6..22 px
	QColor customAccent = QColor(0x4f, 0xa8, 0xff);
	QColor customBg = QColor(0x1f, 0x28, 0x3b);
	SpeechEngine speechEngine = SpeechEngine::TinyAsr;
	OutgoingVoiceMode outgoingVoiceMode = OutgoingVoiceMode::VoiceOnly;
	bool outgoingVoiceSendImmediately = true;
	WhisperModelTier whisperModel = WhisperModelTier::Small;
	QString whisperLanguage = u"auto"_q; // "auto", "ru", "en", "uk"
	bool whisperUseGpu = true;           // Vulkan GPU acceleration with automatic CPU fallback
	bool showPluginMessageMenu = false;  // Hide plugin context-menu clutter by default
	bool commandPaletteEnabled = false;  // Command Palette hotkey (Ctrl+Shift+P) toggle
};

struct UiSurfaceTheme {
	QColor accent;
	QColor surface;
	QColor text;
	QColor subText;
	int radius = 14;
	VoicePillStyle style = VoicePillStyle::LiquidGlass;
	bool unified = true;
};

[[nodiscard]] UiSurfaceTheme ResolveUiSurfaceTheme(
	const QColor &fallbackAccent,
	const QColor &fallbackSurface,
	const QColor &fallbackText,
	const QColor &fallbackSub);

void PaintThemedSurface(
	QPainter &p,
	const QRectF &r,
	const UiSurfaceTheme &t,
	bool active,
	bool hovered,
	double customRadius = -1.0);

struct Settings {
	BackgroundConfig globalBackground;
	std::map<QString, BackgroundConfig> threadBackgrounds;
	std::map<QString, QString> threadLabels;
	BubbleSettings bubbles;
	PaletteConfig palette;
	NotesAppearance notes;
	ProfileAutomation automation;
	ComposeFxConfig composeFx;
	VoiceUiConfig voiceUi;
};

struct ThemePreset {
	QString id;
	QString name;
	QString subtitle;
	PaletteConfig palette;
	BubbleSettings bubbles;
	NotesAppearance notes;
};

void Init();
[[nodiscard]] Settings &Current();
void SaveDelayed();
void SaveNow();
void NotifyChanged(bool applyPalette = false, bool immediatePalette = false);
[[nodiscard]] rpl::producer<> Changes();

[[nodiscard]] const BackgroundConfig *ResolveBackground(const ThreadKey &key);
[[nodiscard]] bool HasAnyTransparencyOrWallpaper();
[[nodiscard]] QString ImportBackgroundFile(const QString &sourcePath);
[[nodiscard]] BackgroundType DetectBackgroundType(const QString &path);

[[nodiscard]] const std::vector<ThemePreset> &BuiltInPresets();
void ApplyPreset(const QString &presetId);
void ResetToDefault();
void ApplyLivePalette();
void ApplyLivePaletteDebounced();
[[nodiscard]] QByteArray CompilePaletteBytes(const PaletteConfig &p);

struct VisualProfile {
	QString id;
	QString name;
	QString createdAt;
	QString presetName;
	bool hasWallpaper = false;
};

[[nodiscard]] QString ElementName(ThemeElement el);
[[nodiscard]] bool ExportThemeFile(const QString &path, QString *error = nullptr);
[[nodiscard]] bool ImportThemeFile(const QString &path, QString *error = nullptr);

// Named visual profiles (palette + bubbles + notes + bundled wallpaper),
// plus self-contained .xoprofile archive export/import.
[[nodiscard]] std::vector<VisualProfile> ListProfiles();
[[nodiscard]] bool SaveProfile(const QString &name, QString *error = nullptr);
[[nodiscard]] bool ApplyProfile(const QString &id, QString *error = nullptr);
[[nodiscard]] bool DeleteProfile(const QString &id);
[[nodiscard]] bool ExportProfileArchive(
	const QString &id,
	const QString &destPath,
	QString *error = nullptr);
[[nodiscard]] bool ImportProfileArchive(
	const QString &archivePath,
	QString *error = nullptr);

// Profile automation: Day/Night schedule + Streamer Mode privacy & auto-switch.
// `ref` is either "preset:<id>" or a saved profile id.
bool ApplyProfileOrPreset(const QString &ref);
[[nodiscard]] QString ProfileRefLabel(const QString &ref);
void CheckScheduleNow(bool force = false);
void OnStreamerModeChanged(bool enabled);
[[nodiscard]] bool IsStreamerPrivacyHidePreviews();
[[nodiscard]] bool IsStreamerPrivacyHideAvatars();

} // namespace Xogram::Appearance
