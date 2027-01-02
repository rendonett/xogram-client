// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/appearance/appearance_settings.h"

#include "ayu/ayu_settings.h"
#include "base/timer.h"
#include "core/application.h"
#include "window/themes/window_theme.h"
#include "xogram/plugins/xogram_plugins.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

#include <algorithm>
#include <cmath>

namespace Xogram::Appearance {
namespace {

constexpr auto kSaveDelay = crl::time(450);
constexpr auto kPaletteDebounceDelay = crl::time(45);
constexpr auto kScheduleCheckMs = crl::time(60 * 1000);

struct State {
	Settings settings;
	bool loaded = false;
	rpl::event_stream<> changes;
	base::Timer saveTimer;
	base::Timer paletteTimer;
	base::Timer scheduleTimer;
	int lastSchedulePeriod = -1; // 0 = night, 1 = day
	bool streamerActive = false;
	std::optional<Settings> preStreamerSnapshot;
};

State &S() {
	static auto state = State();
	return state;
}

[[nodiscard]] QString StorageDir() {
	return cWorkingDir() + u"xogram"_q;
}

[[nodiscard]] QString ConfigPath() {
	return StorageDir() + u"/appearance.json"_q;
}

[[nodiscard]] QString BackgroundsDir() {
	return StorageDir() + u"/backgrounds"_q;
}

[[nodiscard]] QString ProfilesDir() {
	return StorageDir() + u"/profiles"_q;
}

[[nodiscard]] QString ColorToHex(const QColor &c) {
	if (!c.isValid()) {
		return u"#000000"_q;
	}
	if (c.alpha() < 255) {
		return u"#%1%2%3%4"_q
			.arg(c.red(), 2, 16, QChar('0'))
			.arg(c.green(), 2, 16, QChar('0'))
			.arg(c.blue(), 2, 16, QChar('0'))
			.arg(c.alpha(), 2, 16, QChar('0'));
	}
	return u"#%1%2%3"_q
		.arg(c.red(), 2, 16, QChar('0'))
		.arg(c.green(), 2, 16, QChar('0'))
		.arg(c.blue(), 2, 16, QChar('0'));
}

[[nodiscard]] QColor ColorFromHex(const QString &s, const QColor &fallback) {
	const auto t = s.trimmed();
	if (!t.startsWith('#')) {
		return fallback;
	}
	const auto hex = t.mid(1);
	bool ok = false;
	if (hex.size() == 6) {
		const auto v = hex.toUInt(&ok, 16);
		if (ok) {
			return QColor((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff, 255);
		}
	} else if (hex.size() == 8) {
		const auto v = hex.toUInt(&ok, 16);
		if (ok) {
			return QColor(
				(v >> 24) & 0xff,
				(v >> 16) & 0xff,
				(v >> 8) & 0xff,
				v & 0xff);
		}
	}
	return fallback;
}

[[nodiscard]] QColor Mix(const QColor &a, const QColor &b, double t) {
	t = std::clamp(t, 0., 1.);
	return QColor(
		int(std::round(a.red() + (b.red() - a.red()) * t)),
		int(std::round(a.green() + (b.green() - a.green()) * t)),
		int(std::round(a.blue() + (b.blue() - a.blue()) * t)),
		int(std::round(a.alpha() + (b.alpha() - a.alpha()) * t)));
}

[[nodiscard]] QColor WithAlpha(QColor c, int a) {
	c.setAlpha(std::clamp(a, 0, 255));
	return c;
}

[[nodiscard]] QColor ContrastFg(const QColor &bg) {
	const auto lum = 0.299 * bg.red() + 0.587 * bg.green() + 0.114 * bg.blue();
	return (lum > 160.0) ? QColor(0x14, 0x1a, 0x24) : QColor(0xff, 0xff, 0xff);
}

[[nodiscard]] QJsonObject SerializeBackground(const BackgroundConfig &b) {
	auto o = QJsonObject();
	o[u"type"_q] = int(b.type);
	o[u"path"_q] = b.path;
	o[u"fit"_q] = int(b.fit);
	o[u"brightness"_q] = b.brightness;
	o[u"contrast"_q] = b.contrast;
	o[u"saturation"_q] = b.saturation;
	o[u"blur"_q] = b.blur;
	o[u"glow"_q] = b.glow;
	o[u"vignette"_q] = b.vignette;
	o[u"tintColor"_q] = ColorToHex(b.tintColor);
	o[u"tintOpacity"_q] = b.tintOpacity;
	o[u"speed"_q] = b.speed;
	o[u"paused"_q] = b.paused;
	return o;
}

[[nodiscard]] BackgroundConfig DeserializeBackground(const QJsonObject &o) {
	auto b = BackgroundConfig();
	const auto typeVal = o[u"type"_q].toInt(0);
	if (typeVal >= int(BackgroundType::None) && typeVal <= int(BackgroundType::Video)) {
		b.type = BackgroundType(typeVal);
	}
	b.path = o[u"path"_q].toString();
	const auto fitVal = o[u"fit"_q].toInt(0);
	if (fitVal >= int(BackgroundFit::Cover) && fitVal <= int(BackgroundFit::Tile)) {
		b.fit = BackgroundFit(fitVal);
	}
	b.brightness = std::clamp(o[u"brightness"_q].toInt(0), -100, 100);
	b.contrast = std::clamp(o[u"contrast"_q].toInt(0), -100, 100);
	b.saturation = std::clamp(o[u"saturation"_q].toInt(0), -100, 100);
	b.blur = std::clamp(o[u"blur"_q].toInt(0), 0, 60);
	b.glow = std::clamp(o[u"glow"_q].toInt(0), 0, 100);
	b.vignette = std::clamp(o[u"vignette"_q].toInt(0), 0, 100);
	b.tintColor = ColorFromHex(o[u"tintColor"_q].toString(), QColor(0, 0, 0));
	b.tintOpacity = std::clamp(o[u"tintOpacity"_q].toInt(0), 0, 100);
	b.speed = std::clamp(o[u"speed"_q].toDouble(1.0), 0.25, 2.0);
	b.paused = o[u"paused"_q].toBool(false);
	if (b.type == BackgroundType::None && !b.path.isEmpty()) {
		b.type = DetectBackgroundType(b.path);
	}
	return b;
}

[[nodiscard]] QJsonObject SerializeBubble(const BubbleStyle &s) {
	auto o = QJsonObject();
	o[u"mode"_q] = int(s.mode);
	o[u"opacity"_q] = s.opacity;
	o[u"radius"_q] = s.radius;
	o[u"glassBlur"_q] = s.glassBlur;
	o[u"specular"_q] = s.specular;
	o[u"borderWidth"_q] = s.borderWidth;
	o[u"shadow"_q] = s.shadow;
	o[u"useCustomColors"_q] = s.useCustomColors;
	o[u"fillColor1"_q] = ColorToHex(s.fillColor1);
	o[u"fillColor2"_q] = ColorToHex(s.fillColor2);
	o[u"borderColor"_q] = ColorToHex(s.borderColor);
	return o;
}

[[nodiscard]] BubbleStyle DeserializeBubble(const QJsonObject &o, const BubbleStyle &def) {
	auto s = def;
	const auto m = o[u"mode"_q].toInt(int(def.mode));
	if (m >= int(BubbleStyleMode::Default) && m <= int(BubbleStyleMode::SolidCustom)) {
		s.mode = BubbleStyleMode(m);
	}
	s.opacity = std::clamp(o[u"opacity"_q].toInt(def.opacity), 10, 100);
	s.radius = std::clamp(o[u"radius"_q].toInt(def.radius), 0, 24);
	s.glassBlur = std::clamp(o[u"glassBlur"_q].toInt(def.glassBlur), 0, 100);
	s.specular = std::clamp(o[u"specular"_q].toInt(def.specular), 0, 100);
	s.borderWidth = std::clamp(o[u"borderWidth"_q].toInt(def.borderWidth), 0, 3);
	s.shadow = std::clamp(o[u"shadow"_q].toInt(def.shadow), 0, 100);
	s.useCustomColors = o[u"useCustomColors"_q].toBool(def.useCustomColors);
	s.fillColor1 = ColorFromHex(o[u"fillColor1"_q].toString(), def.fillColor1);
	s.fillColor2 = ColorFromHex(o[u"fillColor2"_q].toString(), def.fillColor2);
	s.borderColor = ColorFromHex(o[u"borderColor"_q].toString(), def.borderColor);
	return s;
}

[[nodiscard]] QJsonObject SerializePalette(const PaletteConfig &p) {
	auto o = QJsonObject();
	o[u"enabled"_q] = p.enabled;
	o[u"activePreset"_q] = p.activePreset;
	o[u"dark"_q] = p.dark;
	o[u"windowBg"_q] = ColorToHex(p.windowBg);
	o[u"chatBg"_q] = ColorToHex(p.chatBg);
	o[u"chatListBg"_q] = ColorToHex(p.chatListBg);
	o[u"chatListSelected"_q] = ColorToHex(p.chatListSelected);
	o[u"folderRailBg"_q] = ColorToHex(p.folderRailBg);
	o[u"topBarBg"_q] = ColorToHex(p.topBarBg);
	o[u"composeBarBg"_q] = ColorToHex(p.composeBarBg);
	o[u"profileCoverBg"_q] = ColorToHex(p.profileCoverBg);
	o[u"profileButtonBg"_q] = ColorToHex(p.profileButtonBg);
	o[u"profileButtonFg"_q] = ColorToHex(p.profileButtonFg);
	o[u"primaryText"_q] = ColorToHex(p.primaryText);
	o[u"secondaryText"_q] = ColorToHex(p.secondaryText);
	o[u"accent"_q] = ColorToHex(p.accent);
	o[u"unreadBadgeBg"_q] = ColorToHex(p.unreadBadgeBg);
	o[u"incomingBubble"_q] = ColorToHex(p.incomingBubble);
	o[u"outgoingBubble"_q] = ColorToHex(p.outgoingBubble);
	o[u"incomingText"_q] = ColorToHex(p.incomingText);
	o[u"outgoingText"_q] = ColorToHex(p.outgoingText);
	o[u"servicePillBg"_q] = ColorToHex(p.servicePillBg);
	o[u"buttonBg"_q] = ColorToHex(p.buttonBg);
	o[u"dangerFg"_q] = ColorToHex(p.dangerFg);
	o[u"popupBg"_q] = ColorToHex(p.popupBg);
	o[u"scrollbar"_q] = ColorToHex(p.scrollbar);
	o[u"voiceMedia"_q] = ColorToHex(p.voiceMedia);
	o[u"divider"_q] = ColorToHex(p.divider);
	o[u"notesBg"_q] = ColorToHex(p.notesBg);
	o[u"notesAccent"_q] = ColorToHex(p.notesAccent);
	return o;
}

[[nodiscard]] PaletteConfig DeserializePalette(const QJsonObject &o) {
	auto p = PaletteConfig();
	p.enabled = o[u"enabled"_q].toBool(false);
	p.activePreset = o[u"activePreset"_q].toString(u"Default"_q);
	p.dark = o[u"dark"_q].toBool(true);
	p.windowBg = ColorFromHex(o[u"windowBg"_q].toString(), p.windowBg);
	p.chatBg = ColorFromHex(o[u"chatBg"_q].toString(), Mix(p.windowBg, p.dark ? Qt::black : Qt::white, p.dark ? 0.28 : 0.08));
	p.chatListBg = ColorFromHex(o[u"chatListBg"_q].toString(), p.chatListBg);
	p.chatListSelected = ColorFromHex(o[u"chatListSelected"_q].toString(), p.chatListSelected);
	p.folderRailBg = ColorFromHex(o[u"folderRailBg"_q].toString(), Mix(p.chatListBg, Qt::black, p.dark ? 0.2 : 0.04));
	p.topBarBg = ColorFromHex(o[u"topBarBg"_q].toString(), p.topBarBg);
	p.composeBarBg = ColorFromHex(o[u"composeBarBg"_q].toString(), p.composeBarBg);
	p.profileCoverBg = ColorFromHex(o[u"profileCoverBg"_q].toString(), Mix(p.windowBg, p.divider, 0.45));
	p.profileButtonBg = ColorFromHex(o[u"profileButtonBg"_q].toString(), p.windowBg);
	p.profileButtonFg = ColorFromHex(o[u"profileButtonFg"_q].toString(), p.primaryText);
	p.primaryText = ColorFromHex(o[u"primaryText"_q].toString(), p.primaryText);
	p.secondaryText = ColorFromHex(o[u"secondaryText"_q].toString(), p.secondaryText);
	p.accent = ColorFromHex(o[u"accent"_q].toString(), p.accent);
	p.unreadBadgeBg = ColorFromHex(o[u"unreadBadgeBg"_q].toString(), p.accent);
	p.incomingBubble = ColorFromHex(o[u"incomingBubble"_q].toString(), p.incomingBubble);
	p.outgoingBubble = ColorFromHex(o[u"outgoingBubble"_q].toString(), p.outgoingBubble);
	p.incomingText = ColorFromHex(o[u"incomingText"_q].toString(), p.incomingText);
	p.outgoingText = ColorFromHex(o[u"outgoingText"_q].toString(), p.outgoingText);
	p.servicePillBg = ColorFromHex(o[u"servicePillBg"_q].toString(), p.topBarBg);
	p.buttonBg = ColorFromHex(o[u"buttonBg"_q].toString(), p.buttonBg);
	p.dangerFg = ColorFromHex(o[u"dangerFg"_q].toString(), p.dangerFg);
	p.popupBg = ColorFromHex(o[u"popupBg"_q].toString(), p.windowBg);
	p.scrollbar = ColorFromHex(o[u"scrollbar"_q].toString(), Mix(p.secondaryText, p.accent, 0.35));
	p.voiceMedia = ColorFromHex(o[u"voiceMedia"_q].toString(), p.accent);
	p.divider = ColorFromHex(o[u"divider"_q].toString(), p.divider);
	p.notesBg = ColorFromHex(o[u"notesBg"_q].toString(), p.notesBg);
	p.notesAccent = ColorFromHex(o[u"notesAccent"_q].toString(), p.notesAccent);
	return p;
}

[[nodiscard]] QJsonObject SerializeNotes(const NotesAppearance &n) {
	auto o = QJsonObject();
	o[u"syncWithTheme"_q] = n.syncWithTheme;
	o[u"overrideNotesTheme"_q] = n.overrideNotesTheme;
	o[u"transparent"_q] = n.transparent;
	o[u"opacity"_q] = n.opacity;
	o[u"sidebarOpacity"_q] = n.sidebarOpacity;
	o[u"glassBlur"_q] = n.glassBlur;
	o[u"customColors"_q] = n.customColors;
	o[u"surfaceColor"_q] = ColorToHex(n.surfaceColor);
	o[u"sidebarColor"_q] = ColorToHex(n.sidebarColor);
	o[u"accentColor"_q] = ColorToHex(n.accentColor);
	o[u"textColor"_q] = ColorToHex(n.textColor);
	return o;
}

[[nodiscard]] NotesAppearance DeserializeNotes(const QJsonObject &o) {
	auto n = NotesAppearance();
	n.syncWithTheme = o[u"syncWithTheme"_q].toBool(true);
	n.overrideNotesTheme = o[u"overrideNotesTheme"_q].toBool(true);
	n.transparent = o[u"transparent"_q].toBool(true);
	n.opacity = std::clamp(o[u"opacity"_q].toInt(72), 15, 100);
	n.sidebarOpacity = std::clamp(o[u"sidebarOpacity"_q].toInt(64), 15, 100);
	n.glassBlur = std::clamp(o[u"glassBlur"_q].toInt(75), 0, 100);
	n.customColors = o[u"customColors"_q].toBool(false);
	n.surfaceColor = ColorFromHex(o[u"surfaceColor"_q].toString(), n.surfaceColor);
	n.sidebarColor = ColorFromHex(o[u"sidebarColor"_q].toString(), n.sidebarColor);
	n.accentColor = ColorFromHex(o[u"accentColor"_q].toString(), n.accentColor);
	n.textColor = ColorFromHex(o[u"textColor"_q].toString(), n.textColor);
	return n;
}

[[nodiscard]] QJsonObject SerializeAutomation(const ProfileAutomation &a) {
	auto o = QJsonObject();
	o[u"scheduleEnabled"_q] = a.scheduleEnabled;
	o[u"dayProfileRef"_q] = a.dayProfileRef;
	o[u"nightProfileRef"_q] = a.nightProfileRef;
	o[u"dayHour"_q] = a.dayHour;
	o[u"nightHour"_q] = a.nightHour;
	o[u"streamerSwitchProfile"_q] = a.streamerSwitchProfile;
	o[u"streamerProfileRef"_q] = a.streamerProfileRef;
	o[u"streamerHidePreviews"_q] = a.streamerHidePreviews;
	o[u"streamerHideAvatars"_q] = a.streamerHideAvatars;
	return o;
}

[[nodiscard]] ProfileAutomation DeserializeAutomation(const QJsonObject &o) {
	auto a = ProfileAutomation();
	a.scheduleEnabled = o[u"scheduleEnabled"_q].toBool(false);
	a.dayProfileRef = o[u"dayProfileRef"_q].toString(a.dayProfileRef);
	a.nightProfileRef = o[u"nightProfileRef"_q].toString(a.nightProfileRef);
	a.dayHour = std::clamp(o[u"dayHour"_q].toInt(8), 0, 23);
	a.nightHour = std::clamp(o[u"nightHour"_q].toInt(20), 0, 23);
	a.streamerSwitchProfile = o[u"streamerSwitchProfile"_q].toBool(true);
	a.streamerProfileRef = o[u"streamerProfileRef"_q].toString(a.streamerProfileRef);
	a.streamerHidePreviews = o[u"streamerHidePreviews"_q].toBool(true);
	a.streamerHideAvatars = o[u"streamerHideAvatars"_q].toBool(true);
	return a;
}

[[nodiscard]] QJsonObject SerializeComposeFx(const ComposeFxConfig &c) {
	auto o = QJsonObject();
	o[u"enabled"_q] = c.enabled;
	o[u"preset"_q] = int(c.preset);
	o[u"onType"_q] = c.onType;
	o[u"onDelete"_q] = c.onDelete;
	o[u"onSend"_q] = c.onSend;
	o[u"onClickRipple"_q] = c.onClickRipple;
	o[u"comboHud"_q] = c.comboHud;
	o[u"deleteStyle"_q] = int(c.deleteStyle);
	o[u"intensity"_q] = c.intensity;
	o[u"speed"_q] = c.speed;
	o[u"useAccentColor"_q] = c.useAccentColor;
	o[u"customTypeImage"_q] = c.customTypeImage;
	o[u"customDeleteImage"_q] = c.customDeleteImage;
	o[u"customSendImage"_q] = c.customSendImage;
	o[u"customSpriteSize"_q] = c.customSpriteSize;
	o[u"customParticleCount"_q] = c.customParticleCount;
	o[u"customGravity"_q] = c.customGravity;
	o[u"customSpread"_q] = c.customSpread;
	o[u"customSpin"_q] = c.customSpin;
	o[u"customTintAccent"_q] = c.customTintAccent;
	QJsonArray arr;
	for (const auto &sp : c.savedPresets) {
		QJsonObject p;
		p[u"name"_q] = sp.name;
		p[u"preset"_q] = sp.preset;
		p[u"deleteStyle"_q] = sp.deleteStyle;
		p[u"intensity"_q] = sp.intensity;
		p[u"speed"_q] = sp.speed;
		p[u"useAccentColor"_q] = sp.useAccentColor;
		p[u"customTypeImage"_q] = sp.customTypeImage;
		p[u"customDeleteImage"_q] = sp.customDeleteImage;
		p[u"customSendImage"_q] = sp.customSendImage;
		p[u"customSpriteSize"_q] = sp.customSpriteSize;
		p[u"customParticleCount"_q] = sp.customParticleCount;
		p[u"customGravity"_q] = sp.customGravity;
		p[u"customSpread"_q] = sp.customSpread;
		p[u"customSpin"_q] = sp.customSpin;
		p[u"customTintAccent"_q] = sp.customTintAccent;
		arr.push_back(p);
	}
	o[u"savedPresets"_q] = arr;
	return o;
}

[[nodiscard]] ComposeFxConfig DeserializeComposeFx(const QJsonObject &o) {
	auto c = ComposeFxConfig();
	c.enabled = o[u"enabled"_q].toBool(true);
	c.preset = ComposeFxPreset(std::clamp(o[u"preset"_q].toInt(int(ComposeFxPreset::CyberNeon)), 0, 14));
	c.onType = o[u"onType"_q].toBool(true);
	c.onDelete = o[u"onDelete"_q].toBool(true);
	c.onSend = o[u"onSend"_q].toBool(true);
	c.onClickRipple = o[u"onClickRipple"_q].toBool(false);
	c.comboHud = o[u"comboHud"_q].toBool(true);
	c.deleteStyle = DeleteFxStyle(std::clamp(o[u"deleteStyle"_q].toInt(int(DeleteFxStyle::Shatter)), 0, 6));
	c.intensity = std::clamp(o[u"intensity"_q].toInt(65), 20, 100);
	c.speed = std::clamp(o[u"speed"_q].toInt(100), 50, 200);
	c.useAccentColor = o[u"useAccentColor"_q].toBool(true);
	c.customTypeImage = o[u"customTypeImage"_q].toString();
	c.customDeleteImage = o[u"customDeleteImage"_q].toString();
	c.customSendImage = o[u"customSendImage"_q].toString();
	c.customSpriteSize = std::clamp(o[u"customSpriteSize"_q].toInt(28), 10, 72);
	c.customParticleCount = std::clamp(o[u"customParticleCount"_q].toInt(4), 1, 14);
	c.customGravity = std::clamp(o[u"customGravity"_q].toInt(80), -220, 320);
	c.customSpread = std::clamp(o[u"customSpread"_q].toInt(120), 20, 280);
	c.customSpin = std::clamp(o[u"customSpin"_q].toInt(180), 0, 420);
	c.customTintAccent = o[u"customTintAccent"_q].toBool(false);
	const auto arr = o[u"savedPresets"_q].toArray();
	for (const auto &v : arr) {
		const auto p = v.toObject();
		CustomFxPreset sp;
		sp.name = p[u"name"_q].toString();
		if (sp.name.isEmpty()) continue;
		sp.preset = std::clamp(p[u"preset"_q].toInt(14), 0, 14);
		sp.deleteStyle = std::clamp(p[u"deleteStyle"_q].toInt(5), 0, 6);
		sp.intensity = std::clamp(p[u"intensity"_q].toInt(70), 20, 100);
		sp.speed = std::clamp(p[u"speed"_q].toInt(100), 50, 200);
		sp.useAccentColor = p[u"useAccentColor"_q].toBool(false);
		sp.customTypeImage = p[u"customTypeImage"_q].toString();
		sp.customDeleteImage = p[u"customDeleteImage"_q].toString();
		sp.customSendImage = p[u"customSendImage"_q].toString();
		sp.customSpriteSize = std::clamp(p[u"customSpriteSize"_q].toInt(28), 10, 72);
		sp.customParticleCount = std::clamp(p[u"customParticleCount"_q].toInt(4), 1, 14);
		sp.customGravity = std::clamp(p[u"customGravity"_q].toInt(80), -220, 320);
		sp.customSpread = std::clamp(p[u"customSpread"_q].toInt(120), 20, 280);
		sp.customSpin = std::clamp(p[u"customSpin"_q].toInt(180), 0, 420);
		sp.customTintAccent = p[u"customTintAccent"_q].toBool(false);
		c.savedPresets.push_back(std::move(sp));
	}
	return c;
}

[[nodiscard]] QJsonObject SerializeVoiceUi(const VoiceUiConfig &v) {
	auto o = QJsonObject();
	o[u"syncWithTheme"_q] = v.syncWithTheme;
	o[u"unifyAllMenus"_q] = v.unifyAllMenus;
	o[u"pillStyle"_q] = int(v.pillStyle);
	o[u"bannerAnim"_q] = int(v.bannerAnim);
	o[u"pillRadius"_q] = v.pillRadius;
	o[u"customAccent"_q] = ColorToHex(v.customAccent);
	o[u"customBg"_q] = ColorToHex(v.customBg);
	o[u"speechEngine"_q] = int(v.speechEngine);
	o[u"outgoingVoiceMode"_q] = int(v.outgoingVoiceMode);
	o[u"outgoingVoiceSendImmediately"_q] = v.outgoingVoiceSendImmediately;
	o[u"whisperModel"_q] = int(v.whisperModel);
	o[u"whisperLanguage"_q] = v.whisperLanguage;
	o[u"whisperUseGpu"_q] = v.whisperUseGpu;
	o[u"showPluginMessageMenu"_q] = v.showPluginMessageMenu;
	o[u"commandPaletteEnabled"_q] = v.commandPaletteEnabled;
	return o;
}

[[nodiscard]] VoiceUiConfig DeserializeVoiceUi(const QJsonObject &o) {
	auto v = VoiceUiConfig();
	v.syncWithTheme = o[u"syncWithTheme"_q].toBool(true);
	v.unifyAllMenus = o[u"unifyAllMenus"_q].toBool(true);
	v.pillStyle = VoicePillStyle(std::clamp(o[u"pillStyle"_q].toInt(0), 0, 3));
	v.bannerAnim = VoiceBannerAnim(std::clamp(o[u"bannerAnim"_q].toInt(0), 0, 4));
	v.pillRadius = std::clamp(o[u"pillRadius"_q].toInt(17), 6, 22);
	v.customAccent = ColorFromHex(o[u"customAccent"_q].toString(), v.customAccent);
	v.customBg = ColorFromHex(o[u"customBg"_q].toString(), v.customBg);
	v.speechEngine = SpeechEngine(std::clamp(o[u"speechEngine"_q].toInt(0), 0, 1));
	v.outgoingVoiceMode = OutgoingVoiceMode(std::clamp(o[u"outgoingVoiceMode"_q].toInt(0), 0, 2));
	v.outgoingVoiceSendImmediately = o[u"outgoingVoiceSendImmediately"_q].toBool(true);
	v.whisperModel = WhisperModelTier(std::clamp(o[u"whisperModel"_q].toInt(1), 0, 2));
	v.whisperLanguage = o[u"whisperLanguage"_q].toString(u"auto"_q);
	v.whisperUseGpu = o[u"whisperUseGpu"_q].toBool(true);
	v.showPluginMessageMenu = o[u"showPluginMessageMenu"_q].toBool(false);
	v.commandPaletteEnabled = o[u"commandPaletteEnabled"_q].toBool(false);
	return v;
}

[[nodiscard]] QJsonObject SerializeAll(const Settings &s, bool includeThreads) {
	auto root = QJsonObject();
	root[u"version"_q] = 2;
	root[u"globalBackground"_q] = SerializeBackground(s.globalBackground);
	if (includeThreads) {
		auto threads = QJsonObject();
		for (const auto &[k, bg] : s.threadBackgrounds) {
			threads[k] = SerializeBackground(bg);
		}
		root[u"threadBackgrounds"_q] = threads;
		auto labels = QJsonObject();
		for (const auto &[k, label] : s.threadLabels) {
			labels[k] = label;
		}
		root[u"threadLabels"_q] = labels;
		root[u"automation"_q] = SerializeAutomation(s.automation);
	}
	auto bubbles = QJsonObject();
	bubbles[u"unifyAll"_q] = s.bubbles.unifyAll;
	bubbles[u"incoming"_q] = SerializeBubble(s.bubbles.incoming);
	bubbles[u"outgoing"_q] = SerializeBubble(s.bubbles.outgoing);
	bubbles[u"channel"_q] = SerializeBubble(s.bubbles.channel);
	root[u"bubbles"_q] = bubbles;
	root[u"palette"_q] = SerializePalette(s.palette);
	root[u"notes"_q] = SerializeNotes(s.notes);
	root[u"composeFx"_q] = SerializeComposeFx(s.composeFx);
	root[u"voiceUi"_q] = SerializeVoiceUi(s.voiceUi);
	return root;
}

void DeserializeInto(const QJsonObject &root, Settings &s, bool includeThreads) {
	if (root.contains(u"globalBackground"_q)) {
		s.globalBackground = DeserializeBackground(
			root[u"globalBackground"_q].toObject());
	}
	if (includeThreads) {
		s.threadBackgrounds.clear();
		const auto threads = root[u"threadBackgrounds"_q].toObject();
		for (auto it = threads.begin(); it != threads.end(); ++it) {
			auto bg = DeserializeBackground(it.value().toObject());
			if (bg.active()) {
				s.threadBackgrounds.emplace(it.key(), std::move(bg));
			}
		}
		s.threadLabels.clear();
		const auto labels = root[u"threadLabels"_q].toObject();
		for (auto it = labels.begin(); it != labels.end(); ++it) {
			s.threadLabels.emplace(it.key(), it.value().toString());
		}
		if (root.contains(u"automation"_q)) {
			s.automation = DeserializeAutomation(root[u"automation"_q].toObject());
		}
	}
	if (root.contains(u"bubbles"_q)) {
		const auto b = root[u"bubbles"_q].toObject();
		BubbleSettings defaults;
		s.bubbles.unifyAll = b[u"unifyAll"_q].toBool(true);
		s.bubbles.incoming = DeserializeBubble(b[u"incoming"_q].toObject(), defaults.incoming);
		s.bubbles.outgoing = DeserializeBubble(b[u"outgoing"_q].toObject(), defaults.outgoing);
		s.bubbles.channel = DeserializeBubble(b[u"channel"_q].toObject(), defaults.channel);
	}
	if (root.contains(u"palette"_q)) {
		s.palette = DeserializePalette(root[u"palette"_q].toObject());
	}
	if (root.contains(u"notes"_q)) {
		s.notes = DeserializeNotes(root[u"notes"_q].toObject());
	}
	if (root.contains(u"composeFx"_q)) {
		s.composeFx = DeserializeComposeFx(root[u"composeFx"_q].toObject());
	}
	if (root.contains(u"voiceUi"_q)) {
		s.voiceUi = DeserializeVoiceUi(root[u"voiceUi"_q].toObject());
	}
}

void LoadFromDisk() {
	auto &st = S();
	if (st.loaded) {
		return;
	}
	st.loaded = true;
	st.saveTimer.setCallback([] { SaveNow(); });
	st.paletteTimer.setCallback([] { ApplyLivePalette(); });
	auto f = QFile(ConfigPath());
	if (!f.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(f.readAll());
	if (doc.isObject()) {
		DeserializeInto(doc.object(), st.settings, true);
	}
}

} // namespace

QString ThreadKey::id() const {
	if (!peerId) {
		return QString();
	}
	if (topicRootId) {
		return u"%1:%2"_q.arg(peerId).arg(topicRootId);
	}
	return QString::number(peerId);
}

QString ThreadKey::peerOnlyId() const {
	return peerId ? QString::number(peerId) : QString();
}

uint64 BackgroundConfig::filterHash() const {
	uint64 h = 1469598103934665603ULL;
	const auto mix = [&](uint64 v) {
		h ^= v;
		h *= 1099511628211ULL;
	};
	mix(uint64(type));
	mix(uint64(fit));
	mix(uint64(brightness + 200));
	mix(uint64(contrast + 200));
	mix(uint64(saturation + 200));
	mix(uint64(blur));
	mix(uint64(glow));
	mix(uint64(vignette));
	mix(uint64(tintColor.rgba()));
	mix(uint64(tintOpacity));
	return h;
}

BubbleSettings::BubbleSettings() {
	incoming.mode = BubbleStyleMode::Default;
	incoming.opacity = 72;
	incoming.radius = 16;
	incoming.glassBlur = 78;
	incoming.specular = 72;
	incoming.borderWidth = 1;
	incoming.shadow = 42;
	incoming.fillColor1 = QColor(28, 36, 52);
	incoming.fillColor2 = QColor(36, 48, 70);
	incoming.borderColor = QColor(255, 255, 255, 95);

	outgoing.mode = BubbleStyleMode::Default;
	outgoing.opacity = 78;
	outgoing.radius = 16;
	outgoing.glassBlur = 72;
	outgoing.specular = 80;
	outgoing.borderWidth = 1;
	outgoing.shadow = 45;
	outgoing.fillColor1 = QColor(42, 92, 168);
	outgoing.fillColor2 = QColor(68, 132, 224);
	outgoing.borderColor = QColor(255, 255, 255, 130);

	channel = incoming;
}

QColor PaletteConfig::colorOf(ThemeElement el) const {
	switch (el) {
	case ThemeElement::WindowBg: return windowBg;
	case ThemeElement::ChatBg: return chatBg;
	case ThemeElement::ChatListBg: return chatListBg;
	case ThemeElement::ChatListSelected: return chatListSelected;
	case ThemeElement::FolderRailBg: return folderRailBg;
	case ThemeElement::TopBarBg: return topBarBg;
	case ThemeElement::ComposeBarBg: return composeBarBg;
	case ThemeElement::ProfileCoverBg: return profileCoverBg;
	case ThemeElement::ProfileButtonBg: return profileButtonBg;
	case ThemeElement::ProfileButtonFg: return profileButtonFg;
	case ThemeElement::PrimaryText: return primaryText;
	case ThemeElement::SecondaryText: return secondaryText;
	case ThemeElement::Accent: return accent;
	case ThemeElement::UnreadBadgeBg: return unreadBadgeBg;
	case ThemeElement::IncomingBubble: return incomingBubble;
	case ThemeElement::OutgoingBubble: return outgoingBubble;
	case ThemeElement::IncomingText: return incomingText;
	case ThemeElement::OutgoingText: return outgoingText;
	case ThemeElement::ServicePillBg: return servicePillBg;
	case ThemeElement::ButtonBg: return buttonBg;
	case ThemeElement::DangerFg: return dangerFg;
	case ThemeElement::PopupBg: return popupBg;
	case ThemeElement::Scrollbar: return scrollbar;
	case ThemeElement::VoiceMedia: return voiceMedia;
	case ThemeElement::Divider: return divider;
	case ThemeElement::NotesBg: return notesBg;
	case ThemeElement::NotesAccent: return notesAccent;
	case ThemeElement::Count: break;
	}
	return windowBg;
}

void PaletteConfig::setColorOf(ThemeElement el, const QColor &c) {
	switch (el) {
	case ThemeElement::WindowBg: windowBg = c; break;
	case ThemeElement::ChatBg: chatBg = c; break;
	case ThemeElement::ChatListBg: chatListBg = c; break;
	case ThemeElement::ChatListSelected: chatListSelected = c; break;
	case ThemeElement::FolderRailBg: folderRailBg = c; break;
	case ThemeElement::TopBarBg: topBarBg = c; break;
	case ThemeElement::ComposeBarBg: composeBarBg = c; break;
	case ThemeElement::ProfileCoverBg: profileCoverBg = c; break;
	case ThemeElement::ProfileButtonBg: profileButtonBg = c; break;
	case ThemeElement::ProfileButtonFg: profileButtonFg = c; break;
	case ThemeElement::PrimaryText: primaryText = c; break;
	case ThemeElement::SecondaryText: secondaryText = c; break;
	case ThemeElement::Accent: accent = c; break;
	case ThemeElement::UnreadBadgeBg: unreadBadgeBg = c; break;
	case ThemeElement::IncomingBubble: incomingBubble = c; break;
	case ThemeElement::OutgoingBubble: outgoingBubble = c; break;
	case ThemeElement::IncomingText: incomingText = c; break;
	case ThemeElement::OutgoingText: outgoingText = c; break;
	case ThemeElement::ServicePillBg: servicePillBg = c; break;
	case ThemeElement::ButtonBg: buttonBg = c; break;
	case ThemeElement::DangerFg: dangerFg = c; break;
	case ThemeElement::PopupBg: popupBg = c; break;
	case ThemeElement::Scrollbar: scrollbar = c; break;
	case ThemeElement::VoiceMedia: voiceMedia = c; break;
	case ThemeElement::Divider: divider = c; break;
	case ThemeElement::NotesBg: notesBg = c; break;
	case ThemeElement::NotesAccent: notesAccent = c; break;
	case ThemeElement::Count: break;
	}
}

void Init() {
	LoadFromDisk();
	auto &st = S();
	st.scheduleTimer.setCallback([] { CheckScheduleNow(false); });
	st.scheduleTimer.callEach(kScheduleCheckMs);
	if (st.settings.palette.enabled) {
		ApplyLivePalette();
	}
	if (st.settings.automation.scheduleEnabled) {
		CheckScheduleNow(true);
	}
}

Settings &Current() {
	LoadFromDisk();
	return S().settings;
}

void SaveDelayed() {
	LoadFromDisk();
	S().saveTimer.callOnce(kSaveDelay);
}

void SaveNow() {
	LoadFromDisk();
	S().saveTimer.cancel();
	QDir().mkpath(StorageDir());
	auto file = QSaveFile(ConfigPath());
	if (!file.open(QIODevice::WriteOnly)) {
		return;
	}
	const auto doc = QJsonDocument(SerializeAll(S().settings, true));
	file.write(doc.toJson(QJsonDocument::Indented));
	file.commit();
}

void ApplyLivePaletteDebounced() {
	LoadFromDisk();
	if (!S().settings.palette.enabled) {
		return;
	}
	S().paletteTimer.callOnce(kPaletteDebounceDelay);
}

void NotifyChanged(bool applyPalette, bool immediatePalette) {
	if (applyPalette && S().settings.palette.enabled) {
		if (immediatePalette) {
			S().paletteTimer.cancel();
			ApplyLivePalette();
		} else {
			ApplyLivePaletteDebounced();
		}
	}
	SaveDelayed();
	S().changes.fire({});
}

rpl::producer<> Changes() {
	return S().changes.events();
}

const BackgroundConfig *ResolveBackground(const ThreadKey &key) {
	const auto &s = Current();
	if (key.hasTopic()) {
		const auto it = s.threadBackgrounds.find(key.id());
		if (it != end(s.threadBackgrounds) && it->second.active()) {
			return &it->second;
		}
	}
	if (!key.empty()) {
		const auto it = s.threadBackgrounds.find(key.peerOnlyId());
		if (it != end(s.threadBackgrounds) && it->second.active()) {
			return &it->second;
		}
	}
	if (s.globalBackground.active()) {
		return &s.globalBackground;
	}
	return nullptr;
}

bool HasAnyTransparencyOrWallpaper() {
	const auto &s = Current();
	if (s.globalBackground.active()) {
		return true;
	}
	const auto isGlass = [](BubbleStyleMode m) {
		return m == BubbleStyleMode::LiquidGlass
			|| m == BubbleStyleMode::FrostedGlass;
	};
	return isGlass(s.bubbles.incoming.mode)
		|| isGlass(s.bubbles.outgoing.mode)
		|| isGlass(s.bubbles.channel.mode);
}

BackgroundType DetectBackgroundType(const QString &path) {
	const auto ext = QFileInfo(path).suffix().toLower();
	if (ext == u"gif"_q || ext == u"webp"_q) {
		return BackgroundType::Gif;
	}
	if (ext == u"mp4"_q || ext == u"webm"_q || ext == u"mov"_q
		|| ext == u"mkv"_q || ext == u"m4v"_q || ext == u"avi"_q) {
		return BackgroundType::Video;
	}
	if (!ext.isEmpty()) {
		return BackgroundType::Image;
	}
	return BackgroundType::None;
}

QString ImportBackgroundFile(const QString &sourcePath) {
	if (sourcePath.isEmpty() || !QFileInfo::exists(sourcePath)) {
		return QString();
	}
	const auto dir = BackgroundsDir();
	QDir().mkpath(dir);
	const auto info = QFileInfo(sourcePath);
	const auto canonicalSrc = info.canonicalFilePath();
	const auto canonicalDir = QDir(dir).canonicalPath();
	if (!canonicalDir.isEmpty() && canonicalSrc.startsWith(canonicalDir + '/')) {
		return sourcePath;
	}
	auto hash = QCryptographicHash(QCryptographicHash::Sha256);
	hash.addData(sourcePath.toUtf8());
	hash.addData(QByteArray::number(info.size()));
	hash.addData(QByteArray::number(info.lastModified().toMSecsSinceEpoch()));
	const auto ext = info.suffix().isEmpty() ? u"bin"_q : info.suffix().toLower();
	const auto dest = u"%1/%2.%3"_q
		.arg(dir)
		.arg(QString::fromLatin1(hash.result().toHex().left(16)))
		.arg(ext);
	if (QFileInfo::exists(dest)) {
		return dest;
	}
	if (QFile::copy(sourcePath, dest)) {
		return dest;
	}
	return sourcePath;
}

const std::vector<ThemePreset> &BuiltInPresets() {
	static const auto presets = [] {
		auto list = std::vector<ThemePreset>();

		// 1. Default Telegram
		{
			ThemePreset p;
			p.id = u"Default"_q;
			p.name = u"Default"_q;
			p.subtitle = u"Standard Telegram colors & bubbles"_q;
			p.palette.enabled = false;
			p.palette.activePreset = p.id;
			p.notes.syncWithTheme = true;
			p.notes.overrideNotesTheme = true;
			p.notes.transparent = false;
			list.push_back(std::move(p));
		}

		// 2. Liquid Glass Dark
		{
			ThemePreset p;
			p.id = u"LiquidGlassDark"_q;
			p.name = u"Liquid Glass Dark"_q;
			p.subtitle = u"Translucent glass bubbles, icy specular highlights"_q;
			p.palette.enabled = true;
			p.palette.activePreset = p.id;
			p.palette.dark = true;
			p.palette.windowBg = QColor(0x10, 0x15, 0x1f);
			p.palette.chatBg = QColor(0x0b, 0x10, 0x1a);
			p.palette.chatListBg = QColor(0x0d, 0x11, 0x19);
			p.palette.chatListSelected = QColor(0x1e, 0x35, 0x56);
			p.palette.folderRailBg = QColor(0x09, 0x0c, 0x12);
			p.palette.topBarBg = QColor(0x11, 0x17, 0x22);
			p.palette.composeBarBg = QColor(0x11, 0x17, 0x22);
			p.palette.profileCoverBg = QColor(0x17, 0x20, 0x30);
			p.palette.profileButtonBg = QColor(0x10, 0x16, 0x22);
			p.palette.profileButtonFg = QColor(0xf2, 0xf6, 0xff);
			p.palette.primaryText = QColor(0xf2, 0xf6, 0xff);
			p.palette.secondaryText = QColor(0x8c, 0x9c, 0xb8);
			p.palette.accent = QColor(0x52, 0xb2, 0xff);
			p.palette.unreadBadgeBg = QColor(0x52, 0xb2, 0xff);
			p.palette.incomingBubble = QColor(0x1c, 0x26, 0x38);
			p.palette.outgoingBubble = QColor(0x21, 0x52, 0x8f);
			p.palette.incomingText = QColor(0xf4, 0xf8, 0xff);
			p.palette.outgoingText = QColor(0xff, 0xff, 0xff);
			p.palette.servicePillBg = QColor(0x12, 0x19, 0x26);
			p.palette.buttonBg = QColor(0x3a, 0x94, 0xf2);
			p.palette.dangerFg = QColor(0xff, 0x62, 0x62);
			p.palette.popupBg = QColor(0x13, 0x1a, 0x26);
			p.palette.scrollbar = QColor(0x52, 0xb2, 0xff);
			p.palette.divider = QColor(0x24, 0x31, 0x46);
			p.palette.notesBg = QColor(0x12, 0x18, 0x24);
			p.palette.notesAccent = QColor(0x52, 0xb2, 0xff);

			p.bubbles.unifyAll = false;
			p.bubbles.incoming.mode = BubbleStyleMode::LiquidGlass;
			p.bubbles.incoming.opacity = 58;
			p.bubbles.incoming.radius = 18;
			p.bubbles.incoming.glassBlur = 85;
			p.bubbles.incoming.specular = 85;
			p.bubbles.incoming.borderWidth = 1;
			p.bubbles.incoming.shadow = 55;
			p.bubbles.incoming.useCustomColors = true;
			p.bubbles.incoming.fillColor1 = QColor(28, 38, 56);
			p.bubbles.incoming.fillColor2 = QColor(18, 26, 40);
			p.bubbles.incoming.borderColor = QColor(210, 232, 255, 115);

			p.bubbles.outgoing = p.bubbles.incoming;
			p.bubbles.outgoing.opacity = 66;
			p.bubbles.outgoing.specular = 90;
			p.bubbles.outgoing.fillColor1 = QColor(42, 116, 210);
			p.bubbles.outgoing.fillColor2 = QColor(26, 76, 152);
			p.bubbles.outgoing.borderColor = QColor(180, 224, 255, 145);

			p.bubbles.channel = p.bubbles.incoming;
			p.notes.syncWithTheme = true;
			p.notes.overrideNotesTheme = true;
			p.notes.transparent = true;
			p.notes.opacity = 64;
			p.notes.sidebarOpacity = 56;
			p.notes.glassBlur = 85;
			list.push_back(std::move(p));
		}

		// 3. Liquid Glass Light
		{
			ThemePreset p;
			p.id = u"LiquidGlassLight"_q;
			p.name = u"Liquid Glass Light"_q;
			p.subtitle = u"Bright frosted alabaster glass & sky accent"_q;
			p.palette.enabled = true;
			p.palette.activePreset = p.id;
			p.palette.dark = false;
			p.palette.windowBg = QColor(0xf4, 0xf7, 0xfc);
			p.palette.chatBg = QColor(0xe6, 0xee, 0xf9);
			p.palette.chatListBg = QColor(0xec, 0xf1, 0xf8);
			p.palette.chatListSelected = QColor(0xd2, 0xe4, 0xfc);
			p.palette.folderRailBg = QColor(0xe4, 0xeb, 0xf5);
			p.palette.topBarBg = QColor(0xf6, 0xf9, 0xfe);
			p.palette.composeBarBg = QColor(0xf6, 0xf9, 0xfe);
			p.palette.profileCoverBg = QColor(0xe6, 0xee, 0xf8);
			p.palette.profileButtonBg = QColor(0xff, 0xff, 0xff);
			p.palette.profileButtonFg = QColor(0x16, 0x1d, 0x2b);
			p.palette.primaryText = QColor(0x16, 0x1d, 0x2b);
			p.palette.secondaryText = QColor(0x64, 0x74, 0x8b);
			p.palette.accent = QColor(0x25, 0x7c, 0xf4);
			p.palette.unreadBadgeBg = QColor(0x25, 0x7c, 0xf4);
			p.palette.incomingBubble = QColor(0xff, 0xff, 0xff);
			p.palette.outgoingBubble = QColor(0xdc, 0xec, 0xff);
			p.palette.incomingText = QColor(0x14, 0x1b, 0x29);
			p.palette.outgoingText = QColor(0x0f, 0x26, 0x48);
			p.palette.servicePillBg = QColor(0xe8, 0xf0, 0xfa);
			p.palette.buttonBg = QColor(0x25, 0x7c, 0xf4);
			p.palette.dangerFg = QColor(0xd9, 0x3b, 0x3b);
			p.palette.popupBg = QColor(0xff, 0xff, 0xff);
			p.palette.scrollbar = QColor(0x7c, 0x93, 0xb5);
			p.palette.divider = QColor(0xd7, 0xe1, 0xee);
			p.palette.notesBg = QColor(0xf6, 0xf9, 0xff);
			p.palette.notesAccent = QColor(0x25, 0x7c, 0xf4);

			p.bubbles.unifyAll = false;
			p.bubbles.incoming.mode = BubbleStyleMode::LiquidGlass;
			p.bubbles.incoming.opacity = 72;
			p.bubbles.incoming.radius = 18;
			p.bubbles.incoming.glassBlur = 80;
			p.bubbles.incoming.specular = 92;
			p.bubbles.incoming.borderWidth = 1;
			p.bubbles.incoming.shadow = 30;
			p.bubbles.incoming.useCustomColors = true;
			p.bubbles.incoming.fillColor1 = QColor(255, 255, 255);
			p.bubbles.incoming.fillColor2 = QColor(238, 244, 255);
			p.bubbles.incoming.borderColor = QColor(255, 255, 255, 210);

			p.bubbles.outgoing = p.bubbles.incoming;
			p.bubbles.outgoing.opacity = 76;
			p.bubbles.outgoing.fillColor1 = QColor(214, 234, 255);
			p.bubbles.outgoing.fillColor2 = QColor(186, 218, 255);
			p.bubbles.outgoing.borderColor = QColor(255, 255, 255, 220);

			p.bubbles.channel = p.bubbles.incoming;
			p.notes.syncWithTheme = true;
			p.notes.overrideNotesTheme = true;
			p.notes.transparent = true;
			p.notes.opacity = 76;
			p.notes.sidebarOpacity = 70;
			p.notes.glassBlur = 80;
			list.push_back(std::move(p));
		}

		// 4. Obsidian Frost
		{
			ThemePreset p;
			p.id = u"ObsidianFrost"_q;
			p.name = u"Obsidian Frost"_q;
			p.subtitle = u"Deep monochrome charcoal & crisp silver frost"_q;
			p.palette.enabled = true;
			p.palette.activePreset = p.id;
			p.palette.dark = true;
			p.palette.windowBg = QColor(0x0d, 0x0e, 0x11);
			p.palette.chatBg = QColor(0x08, 0x09, 0x0c);
			p.palette.chatListBg = QColor(0x0a, 0x0b, 0x0d);
			p.palette.chatListSelected = QColor(0x22, 0x25, 0x2c);
			p.palette.folderRailBg = QColor(0x06, 0x07, 0x09);
			p.palette.topBarBg = QColor(0x10, 0x11, 0x15);
			p.palette.composeBarBg = QColor(0x10, 0x11, 0x15);
			p.palette.profileCoverBg = QColor(0x16, 0x18, 0x1e);
			p.palette.profileButtonBg = QColor(0x0f, 0x10, 0x14);
			p.palette.profileButtonFg = QColor(0xf4, 0xf5, 0xf7);
			p.palette.primaryText = QColor(0xf4, 0xf5, 0xf7);
			p.palette.secondaryText = QColor(0x88, 0x8d, 0x98);
			p.palette.accent = QColor(0xbd, 0xc7, 0xd8);
			p.palette.unreadBadgeBg = QColor(0x9a, 0xa5, 0xb8);
			p.palette.incomingBubble = QColor(0x19, 0x1b, 0x20);
			p.palette.outgoingBubble = QColor(0x2b, 0x2f, 0x38);
			p.palette.incomingText = QColor(0xf2, 0xf3, 0xf5);
			p.palette.outgoingText = QColor(0xff, 0xff, 0xff);
			p.palette.servicePillBg = QColor(0x14, 0x16, 0x1b);
			p.palette.buttonBg = QColor(0x46, 0x4d, 0x5c);
			p.palette.dangerFg = QColor(0xf0, 0x62, 0x62);
			p.palette.popupBg = QColor(0x12, 0x13, 0x18);
			p.palette.scrollbar = QColor(0x9a, 0xa5, 0xb8);
			p.palette.divider = QColor(0x23, 0x26, 0x2e);
			p.palette.notesBg = QColor(0x0f, 0x10, 0x14);
			p.palette.notesAccent = QColor(0xc8, 0xd2, 0xe2);

			p.bubbles.unifyAll = false;
			p.bubbles.incoming.mode = BubbleStyleMode::FrostedGlass;
			p.bubbles.incoming.opacity = 70;
			p.bubbles.incoming.radius = 15;
			p.bubbles.incoming.glassBlur = 85;
			p.bubbles.incoming.specular = 55;
			p.bubbles.incoming.borderWidth = 1;
			p.bubbles.incoming.shadow = 50;
			p.bubbles.incoming.useCustomColors = true;
			p.bubbles.incoming.fillColor1 = QColor(24, 26, 32);
			p.bubbles.incoming.fillColor2 = QColor(18, 20, 25);
			p.bubbles.incoming.borderColor = QColor(220, 228, 240, 75);

			p.bubbles.outgoing = p.bubbles.incoming;
			p.bubbles.outgoing.fillColor1 = QColor(44, 48, 58);
			p.bubbles.outgoing.fillColor2 = QColor(34, 38, 46);
			p.bubbles.outgoing.borderColor = QColor(240, 245, 255, 110);

			p.bubbles.channel = p.bubbles.incoming;
			p.notes.syncWithTheme = true;
			p.notes.overrideNotesTheme = true;
			p.notes.transparent = true;
			p.notes.opacity = 72;
			p.notes.sidebarOpacity = 64;
			p.notes.glassBlur = 80;
			list.push_back(std::move(p));
		}

		// 5. Cyber Neon
		{
			ThemePreset p;
			p.id = u"CyberNeon"_q;
			p.name = u"Cyber Neon"_q;
			p.subtitle = u"Midnight synthwave with glowing neon outlines"_q;
			p.palette.enabled = true;
			p.palette.activePreset = p.id;
			p.palette.dark = true;
			p.palette.windowBg = QColor(0x0c, 0x0a, 0x18);
			p.palette.chatBg = QColor(0x07, 0x05, 0x12);
			p.palette.chatListBg = QColor(0x09, 0x07, 0x13);
			p.palette.chatListSelected = QColor(0x28, 0x16, 0x45);
			p.palette.folderRailBg = QColor(0x06, 0x05, 0x0e);
			p.palette.topBarBg = QColor(0x10, 0x0d, 0x20);
			p.palette.composeBarBg = QColor(0x10, 0x0d, 0x20);
			p.palette.profileCoverBg = QColor(0x18, 0x11, 0x30);
			p.palette.profileButtonBg = QColor(0x11, 0x0c, 0x24);
			p.palette.profileButtonFg = QColor(0x00, 0xe5, 0xff);
			p.palette.primaryText = QColor(0xf2, 0xee, 0xff);
			p.palette.secondaryText = QColor(0x98, 0x8b, 0xbc);
			p.palette.accent = QColor(0x00, 0xe5, 0xff);
			p.palette.unreadBadgeBg = QColor(0xd9, 0x38, 0xff);
			p.palette.incomingBubble = QColor(0x17, 0x12, 0x2c);
			p.palette.outgoingBubble = QColor(0x2b, 0x16, 0x4a);
			p.palette.incomingText = QColor(0xf4, 0xf0, 0xff);
			p.palette.outgoingText = QColor(0xff, 0xff, 0xff);
			p.palette.servicePillBg = QColor(0x15, 0x10, 0x2a);
			p.palette.buttonBg = QColor(0xc8, 0x2e, 0xff);
			p.palette.dangerFg = QColor(0xff, 0x4d, 0x88);
			p.palette.popupBg = QColor(0x12, 0x0e, 0x24);
			p.palette.scrollbar = QColor(0x00, 0xe5, 0xff);
			p.palette.divider = QColor(0x2e, 0x21, 0x4f);
			p.palette.notesBg = QColor(0x0e, 0x0b, 0x1c);
			p.palette.notesAccent = QColor(0x00, 0xe5, 0xff);

			p.bubbles.unifyAll = false;
			p.bubbles.incoming.mode = BubbleStyleMode::OutlineNeon;
			p.bubbles.incoming.opacity = 62;
			p.bubbles.incoming.radius = 16;
			p.bubbles.incoming.glassBlur = 70;
			p.bubbles.incoming.specular = 75;
			p.bubbles.incoming.borderWidth = 2;
			p.bubbles.incoming.shadow = 70;
			p.bubbles.incoming.useCustomColors = true;
			p.bubbles.incoming.fillColor1 = QColor(20, 15, 38);
			p.bubbles.incoming.fillColor2 = QColor(14, 11, 28);
			p.bubbles.incoming.borderColor = QColor(0, 229, 255, 220);

			p.bubbles.outgoing = p.bubbles.incoming;
			p.bubbles.outgoing.fillColor1 = QColor(42, 18, 72);
			p.bubbles.outgoing.fillColor2 = QColor(26, 12, 48);
			p.bubbles.outgoing.borderColor = QColor(225, 70, 255, 230);

			p.bubbles.channel = p.bubbles.incoming;
			p.notes.syncWithTheme = true;
			p.notes.overrideNotesTheme = true;
			p.notes.transparent = true;
			p.notes.opacity = 68;
			p.notes.sidebarOpacity = 60;
			p.notes.glassBlur = 75;
			list.push_back(std::move(p));
		}

		// 6. Warm Amber Glass
		{
			ThemePreset p;
			p.id = u"WarmAmber"_q;
			p.name = u"Warm Amber"_q;
			p.subtitle = u"Cozy espresso glass with golden amber glow"_q;
			p.palette.enabled = true;
			p.palette.activePreset = p.id;
			p.palette.dark = true;
			p.palette.windowBg = QColor(0x19, 0x14, 0x10);
			p.palette.chatBg = QColor(0x12, 0x0e, 0x0b);
			p.palette.chatListBg = QColor(0x14, 0x10, 0x0d);
			p.palette.chatListSelected = QColor(0x3a, 0x28, 0x19);
			p.palette.folderRailBg = QColor(0x0f, 0x0c, 0x0a);
			p.palette.topBarBg = QColor(0x1c, 0x16, 0x12);
			p.palette.composeBarBg = QColor(0x1c, 0x16, 0x12);
			p.palette.profileCoverBg = QColor(0x26, 0x1e, 0x17);
			p.palette.profileButtonBg = QColor(0x1a, 0x14, 0x0f);
			p.palette.profileButtonFg = QColor(0xfa, 0xf2, 0xe8);
			p.palette.primaryText = QColor(0xfa, 0xf2, 0xe8);
			p.palette.secondaryText = QColor(0xb0, 0x9b, 0x86);
			p.palette.accent = QColor(0xf5, 0xa6, 0x42);
			p.palette.unreadBadgeBg = QColor(0xe8, 0x92, 0x2d);
			p.palette.incomingBubble = QColor(0x28, 0x20, 0x1a);
			p.palette.outgoingBubble = QColor(0x5a, 0x3b, 0x1e);
			p.palette.incomingText = QColor(0xfc, 0xf4, 0xeb);
			p.palette.outgoingText = QColor(0xff, 0xfa, 0xf2);
			p.palette.servicePillBg = QColor(0x22, 0x1b, 0x15);
			p.palette.buttonBg = QColor(0xd9, 0x85, 0x29);
			p.palette.dangerFg = QColor(0xf2, 0x5f, 0x5c);
			p.palette.popupBg = QColor(0x1f, 0x19, 0x14);
			p.palette.scrollbar = QColor(0xf5, 0xa6, 0x42);
			p.palette.divider = QColor(0x36, 0x2b, 0x22);
			p.palette.notesBg = QColor(0x1b, 0x15, 0x11);
			p.palette.notesAccent = QColor(0xf5, 0xa6, 0x42);

			p.bubbles.unifyAll = false;
			p.bubbles.incoming.mode = BubbleStyleMode::LiquidGlass;
			p.bubbles.incoming.opacity = 66;
			p.bubbles.incoming.radius = 16;
			p.bubbles.incoming.glassBlur = 75;
			p.bubbles.incoming.specular = 72;
			p.bubbles.incoming.borderWidth = 1;
			p.bubbles.incoming.shadow = 50;
			p.bubbles.incoming.useCustomColors = true;
			p.bubbles.incoming.fillColor1 = QColor(42, 33, 26);
			p.bubbles.incoming.fillColor2 = QColor(30, 23, 18);
			p.bubbles.incoming.borderColor = QColor(255, 224, 182, 95);

			p.bubbles.outgoing = p.bubbles.incoming;
			p.bubbles.outgoing.mode = BubbleStyleMode::GradientGlow;
			p.bubbles.outgoing.opacity = 78;
			p.bubbles.outgoing.fillColor1 = QColor(140, 82, 32);
			p.bubbles.outgoing.fillColor2 = QColor(92, 52, 22);
			p.bubbles.outgoing.borderColor = QColor(255, 206, 130, 145);

			p.bubbles.channel = p.bubbles.incoming;
			p.notes.syncWithTheme = true;
			p.notes.overrideNotesTheme = true;
			p.notes.transparent = true;
			p.notes.opacity = 70;
			p.notes.sidebarOpacity = 62;
			p.notes.glassBlur = 75;
			list.push_back(std::move(p));
		}

		// 7. Midnight OLED Glass
		{
			ThemePreset p;
			p.id = u"MidnightOled"_q;
			p.name = u"Midnight OLED"_q;
			p.subtitle = u"True pitch-black OLED surfaces & emerald glass"_q;
			p.palette.enabled = true;
			p.palette.activePreset = p.id;
			p.palette.dark = true;
			p.palette.windowBg = QColor(0x04, 0x05, 0x07);
			p.palette.chatBg = QColor(0x01, 0x02, 0x03);
			p.palette.chatListBg = QColor(0x02, 0x03, 0x04);
			p.palette.chatListSelected = QColor(0x10, 0x2e, 0x26);
			p.palette.folderRailBg = QColor(0x00, 0x00, 0x00);
			p.palette.topBarBg = QColor(0x06, 0x08, 0x0a);
			p.palette.composeBarBg = QColor(0x06, 0x08, 0x0a);
			p.palette.profileCoverBg = QColor(0x0b, 0x12, 0x10);
			p.palette.profileButtonBg = QColor(0x06, 0x0a, 0x09);
			p.palette.profileButtonFg = QColor(0x34, 0xe8, 0xa8);
			p.palette.primaryText = QColor(0xf4, 0xfa, 0xf7);
			p.palette.secondaryText = QColor(0x7c, 0x91, 0x89);
			p.palette.accent = QColor(0x2d, 0xd4, 0x9b);
			p.palette.unreadBadgeBg = QColor(0x2d, 0xd4, 0x9b);
			p.palette.incomingBubble = QColor(0x10, 0x15, 0x16);
			p.palette.outgoingBubble = QColor(0x11, 0x45, 0x36);
			p.palette.incomingText = QColor(0xf2, 0xfa, 0xf7);
			p.palette.outgoingText = QColor(0xff, 0xff, 0xff);
			p.palette.servicePillBg = QColor(0x0a, 0x0e, 0x0f);
			p.palette.buttonBg = QColor(0x1f, 0xa8, 0x7a);
			p.palette.dangerFg = QColor(0xff, 0x5c, 0x5c);
			p.palette.popupBg = QColor(0x09, 0x0b, 0x0e);
			p.palette.scrollbar = QColor(0x2d, 0xd4, 0x9b);
			p.palette.divider = QColor(0x18, 0x22, 0x20);
			p.palette.notesBg = QColor(0x05, 0x07, 0x08);
			p.palette.notesAccent = QColor(0x2d, 0xd4, 0x9b);

			p.bubbles.unifyAll = false;
			p.bubbles.incoming.mode = BubbleStyleMode::LiquidGlass;
			p.bubbles.incoming.opacity = 54;
			p.bubbles.incoming.radius = 18;
			p.bubbles.incoming.glassBlur = 85;
			p.bubbles.incoming.specular = 78;
			p.bubbles.incoming.borderWidth = 1;
			p.bubbles.incoming.shadow = 60;
			p.bubbles.incoming.useCustomColors = true;
			p.bubbles.incoming.fillColor1 = QColor(14, 22, 22);
			p.bubbles.incoming.fillColor2 = QColor(8, 12, 13);
			p.bubbles.incoming.borderColor = QColor(160, 255, 220, 88);

			p.bubbles.outgoing = p.bubbles.incoming;
			p.bubbles.outgoing.opacity = 64;
			p.bubbles.outgoing.fillColor1 = QColor(20, 96, 74);
			p.bubbles.outgoing.fillColor2 = QColor(12, 62, 48);
			p.bubbles.outgoing.borderColor = QColor(120, 255, 205, 135);

			p.bubbles.channel = p.bubbles.incoming;
			p.notes.syncWithTheme = true;
			p.notes.overrideNotesTheme = true;
			p.notes.transparent = true;
			p.notes.opacity = 62;
			p.notes.sidebarOpacity = 54;
			p.notes.glassBlur = 85;
			list.push_back(std::move(p));
		}

		// 8. Sakura Rose Glass
		{
			ThemePreset p;
			p.id = u"SakuraGlass"_q;
			p.name = u"Sakura Glass"_q;
			p.subtitle = u"Soft twilight plum with blossom rose liquid glass"_q;
			p.palette.enabled = true;
			p.palette.activePreset = p.id;
			p.palette.dark = true;
			p.palette.windowBg = QColor(0x19, 0x13, 0x1d);
			p.palette.chatBg = QColor(0x13, 0x0d, 0x17);
			p.palette.chatListBg = QColor(0x14, 0x0f, 0x18);
			p.palette.chatListSelected = QColor(0x42, 0x23, 0x3c);
			p.palette.folderRailBg = QColor(0x0f, 0x0b, 0x13);
			p.palette.topBarBg = QColor(0x1d, 0x16, 0x22);
			p.palette.composeBarBg = QColor(0x1d, 0x16, 0x22);
			p.palette.profileCoverBg = QColor(0x28, 0x1c, 0x2d);
			p.palette.profileButtonBg = QColor(0x1b, 0x14, 0x20);
			p.palette.profileButtonFg = QColor(0xff, 0xd6, 0xe8);
			p.palette.primaryText = QColor(0xfc, 0xf2, 0xf8);
			p.palette.secondaryText = QColor(0xb8, 0x9b, 0xb2);
			p.palette.accent = QColor(0xff, 0x7a, 0xb8);
			p.palette.unreadBadgeBg = QColor(0xff, 0x6b, 0xb0);
			p.palette.incomingBubble = QColor(0x29, 0x1e, 0x2e);
			p.palette.outgoingBubble = QColor(0x6b, 0x2c, 0x54);
			p.palette.incomingText = QColor(0xfc, 0xf2, 0xf8);
			p.palette.outgoingText = QColor(0xff, 0xff, 0xff);
			p.palette.servicePillBg = QColor(0x23, 0x19, 0x29);
			p.palette.buttonBg = QColor(0xe6, 0x55, 0x9c);
			p.palette.dangerFg = QColor(0xff, 0x59, 0x73);
			p.palette.popupBg = QColor(0x20, 0x17, 0x26);
			p.palette.scrollbar = QColor(0xff, 0x7a, 0xb8);
			p.palette.divider = QColor(0x3a, 0x2a, 0x42);
			p.palette.notesBg = QColor(0x1b, 0x14, 0x20);
			p.palette.notesAccent = QColor(0xff, 0x7a, 0xb8);

			p.bubbles.unifyAll = false;
			p.bubbles.incoming.mode = BubbleStyleMode::LiquidGlass;
			p.bubbles.incoming.opacity = 62;
			p.bubbles.incoming.radius = 18;
			p.bubbles.incoming.glassBlur = 82;
			p.bubbles.incoming.specular = 86;
			p.bubbles.incoming.borderWidth = 1;
			p.bubbles.incoming.shadow = 48;
			p.bubbles.incoming.useCustomColors = true;
			p.bubbles.incoming.fillColor1 = QColor(44, 30, 50);
			p.bubbles.incoming.fillColor2 = QColor(30, 20, 36);
			p.bubbles.incoming.borderColor = QColor(255, 205, 232, 115);

			p.bubbles.outgoing = p.bubbles.incoming;
			p.bubbles.outgoing.opacity = 70;
			p.bubbles.outgoing.fillColor1 = QColor(148, 56, 108);
			p.bubbles.outgoing.fillColor2 = QColor(102, 36, 78);
			p.bubbles.outgoing.borderColor = QColor(255, 190, 224, 155);

			p.bubbles.channel = p.bubbles.incoming;
			p.notes.syncWithTheme = true;
			p.notes.overrideNotesTheme = true;
			p.notes.transparent = true;
			p.notes.opacity = 66;
			p.notes.sidebarOpacity = 58;
			p.notes.glassBlur = 80;
			list.push_back(std::move(p));
		}

		// Sync voice/media play & waveform accent to each preset's accent so no
		// default green Telegram theme colors ever leak into voice messages.
		for (auto &pr : list) {
			pr.palette.voiceMedia = pr.palette.accent;
		}
		return list;
	}();
	return presets;
}

void ApplyPreset(const QString &presetId) {
	auto &s = Current();
	for (const auto &preset : BuiltInPresets()) {
		if (preset.id == presetId) {
			s.palette = preset.palette;
			s.bubbles = preset.bubbles;
			s.notes = preset.notes;
			if (!s.palette.enabled) {
				Window::Theme::ResetToSomeDefault();
			} else {
				S().paletteTimer.cancel();
				ApplyLivePalette();
			}
			SaveDelayed();
			S().changes.fire({});
			return;
		}
	}
}

void ResetToDefault() {
	auto &s = Current();
	s = Settings();
	S().paletteTimer.cancel();
	Window::Theme::ResetToSomeDefault();
	SaveNow();
	S().changes.fire({});
}

QByteArray CompilePaletteBytes(const PaletteConfig &p) {
	const auto dark = p.dark;
	const auto white = QColor(255, 255, 255);
	const auto black = QColor(0, 0, 0);
	const auto hoverMix = dark ? white : black;

	const auto bgOver = Mix(p.windowBg, hoverMix, dark ? 0.07 : 0.05);
	const auto bgRipple = Mix(p.windowBg, hoverMix, dark ? 0.13 : 0.09);
	const auto listOver = Mix(p.chatListBg, hoverMix, dark ? 0.07 : 0.05);
	const auto listRipple = Mix(p.chatListBg, hoverMix, dark ? 0.13 : 0.09);
	const auto popOver = Mix(p.popupBg, hoverMix, dark ? 0.08 : 0.05);
	const auto popRipple = Mix(p.popupBg, hoverMix, dark ? 0.15 : 0.10);
	const auto accentHover = Mix(p.accent, white, 0.12);
	const auto buttonHover = Mix(p.buttonBg, white, 0.12);
	const auto buttonRipple = Mix(p.buttonBg, black, 0.12);
	const auto inSel = Mix(p.incomingBubble, p.accent, 0.25);
	const auto outSel = Mix(p.outgoingBubble, p.accent, 0.28);
	const auto activeFg = ContrastFg(p.chatListSelected);
	const auto btnFg = ContrastFg(p.buttonBg);
	const auto badgeFg = ContrastFg(p.unreadBadgeBg);

	auto lines = QStringList();
	const auto set = [&](const char *key, const QColor &c) {
		lines.push_back(u"%1: %2;"_q
			.arg(QLatin1String(key))
			.arg(ColorToHex(c)));
	};

	// Window, boxes, and general surfaces
	set("windowBg", p.windowBg);
	set("windowFg", p.primaryText);
	set("windowBgOver", bgOver);
	set("windowBgRipple", bgRipple);
	set("windowFgOver", p.primaryText);
	set("windowSubTextFg", p.secondaryText);
	set("windowSubTextFgOver", Mix(p.secondaryText, p.primaryText, 0.25));
	set("windowBoldFg", p.primaryText);
	set("windowBoldFgOver", p.primaryText);
	set("windowBgActive", p.accent);
	set("windowFgActive", btnFg);
	set("windowActiveTextFg", p.accent);
	set("windowShadowFg", WithAlpha(black, dark ? 0x55 : 0x22));
	set("windowShadowFgFallback", p.divider);
	set("shadowFg", WithAlpha(p.divider, dark ? 0x80 : 0x60));
	set("slideFadeOutBg", WithAlpha(black, 0x3c));
	set("boxBg", p.windowBg);
	set("boxTextFg", p.primaryText);
	set("boxTextFgGood", QColor(0x4a, 0xc9, 0x6b));
	set("boxTextFgError", p.dangerFg);
	set("boxTitleFg", p.primaryText);
	set("boxTitleAdditionalFg", p.secondaryText);
	set("boxTitleCloseFg", p.secondaryText);
	set("boxTitleCloseFgOver", p.primaryText);
	set("cancelIconFg", p.secondaryText);
	set("cancelIconFgOver", p.primaryText);
	set("boxDividerBg", p.profileCoverBg);
	set("boxDividerFg", p.divider);
	set("boxSearchBg", p.windowBg);
	set("placeholderFg", p.secondaryText);
	set("placeholderFgActive", Mix(p.secondaryText, p.primaryText, 0.25));
	set("inputBorderFg", p.divider);
	set("filterInputBorderFg", p.accent);
	set("filterInputInactiveBg", listOver);
	set("filterInputActiveBg", bgOver);

	// Popups, context menus, emoji/sticker panels, tooltips, toasts
	set("menuBg", p.popupBg);
	set("menuBgOver", popOver);
	set("menuBgRipple", popRipple);
	set("menuIconFg", p.secondaryText);
	set("menuIconFgOver", p.primaryText);
	set("menuSubmenuArrowFg", p.secondaryText);
	set("menuSeparatorFg", p.divider);
	set("emojiPanBg", p.popupBg);
	set("emojiPanCategories", Mix(p.popupBg, p.divider, 0.35));
	set("emojiPanHeaderFg", p.secondaryText);
	set("emojiPanHeaderBg", WithAlpha(p.popupBg, 0xf2));
	set("stickerPanDeleteBg", WithAlpha(black, 0xcc));
	set("stickerPanDeleteFg", white);
	set("toastBg", WithAlpha(p.popupBg, 0xe8));
	set("toastFg", p.primaryText);
	set("tooltipBg", p.popupBg);
	set("tooltipFg", p.primaryText);
	set("tooltipBorderFg", p.divider);
	set("mainMenuBg", p.chatListBg);
	set("mainMenuCoverBg", p.profileCoverBg);
	set("mainMenuCoverFg", p.primaryText);
	set("mainMenuCloudBg", p.buttonBg);
	set("mainMenuCloudFg", btnFg);

	// Title & top bar
	set("titleBg", p.topBarBg);
	set("titleBgActive", p.topBarBg);
	set("titleFg", p.secondaryText);
	set("titleFgActive", p.primaryText);
	set("titleShadow", p.divider);
	set("titleButtonBg", p.topBarBg);
	set("titleButtonBgActive", p.topBarBg);
	set("titleButtonBgOver", bgOver);
	set("titleButtonBgActiveOver", bgOver);
	set("titleButtonFg", p.secondaryText);
	set("titleButtonFgActive", p.primaryText);
	set("titleButtonFgOver", p.primaryText);
	set("titleButtonFgActiveOver", p.primaryText);
	set("topBarBg", p.topBarBg);

	// Profile & calls & media viewer
	set("profileStatusFgOver", p.accent);
	set("profileVerifiedCheckBg", p.accent);
	set("profileVerifiedCheckFg", btnFg);
	set("profileAdminStartFg", p.accent);
	set("historyPeerUserpicBg", p.accent);
	set("mediaviewBg", WithAlpha(Mix(p.windowBg, black, 0.45), 0xee));
	set("mediaviewMenuBg", p.popupBg);
	set("mediaviewFileBg", p.windowBg);
	set("groupCallBg", p.windowBg);
	set("groupCallActiveFg", p.accent);
	set("groupCallMembersBg", p.profileCoverBg);
	set("groupCallMembersBgOver", bgOver);
	set("groupCallMembersBgRipple", bgRipple);
	set("groupCallMembersFg", p.primaryText);

	// Chat list / dialogs
	set("dialogsBg", p.chatListBg);
	set("dialogsNameFg", p.primaryText);
	set("dialogsChatIconFg", p.secondaryText);
	set("dialogsDateFg", p.secondaryText);
	set("dialogsTextFg", p.secondaryText);
	set("dialogsTextFgService", p.accent);
	set("dialogsDraftFg", p.dangerFg);
	set("dialogsBgOver", listOver);
	set("dialogsNameFgOver", p.primaryText);
	set("dialogsTextFgOver", Mix(p.secondaryText, p.primaryText, 0.2));
	set("dialogsDateFgOver", p.secondaryText);
	set("dialogsBgActive", p.chatListSelected);
	set("dialogsNameFgActive", activeFg);
	set("dialogsChatIconFgActive", activeFg);
	set("dialogsDateFgActive", Mix(activeFg, p.secondaryText, 0.25));
	set("dialogsTextFgActive", Mix(activeFg, p.secondaryText, 0.18));
	set("dialogsTextFgServiceActive", activeFg);
	set("dialogsRippleBg", listRipple);
	set("dialogsRippleBgActive", Mix(p.chatListSelected, hoverMix, 0.1));
	set("dialogsUnreadBg", p.unreadBadgeBg);
	set("dialogsUnreadBgMuted", Mix(p.divider, p.secondaryText, 0.45));
	set("dialogsUnreadFg", badgeFg);
	set("dialogsUnreadBgActive", activeFg);
	set("dialogsUnreadFgActive", p.chatListSelected);
	set("dialogsPinnedIconFg", p.secondaryText);
	set("dialogsPinnedIconFgActive", activeFg);
	set("dialogsMenuIconFg", p.secondaryText);
	set("dialogsMenuIconFgOver", p.primaryText);

	// Folder rail (leftmost sidebar)
	set("sideBarBg", p.folderRailBg);
	set("sideBarBgActive", p.chatListSelected);
	set("sideBarBgRipple", listRipple);
	set("sideBarTextFg", p.secondaryText);
	set("sideBarTextFgActive", p.accent);
	set("sideBarIconFg", p.secondaryText);
	set("sideBarIconFgActive", p.accent);
	set("sideBarBadgeBg", p.unreadBadgeBg);
	set("sideBarBadgeBgMuted", Mix(p.divider, p.secondaryText, 0.5));
	set("sideBarBadgeFg", badgeFg);

	// Compose / input bar
	set("historyComposeAreaBg", p.composeBarBg);
	set("historyComposeAreaFg", p.primaryText);
	set("historyComposeAreaFgService", p.secondaryText);
	set("historyComposeIconFg", p.secondaryText);
	set("historyComposeIconFgOver", p.primaryText);
	set("historySendIconFg", p.accent);
	set("historySendIconFgOver", accentHover);
	set("historyPinnedBg", p.topBarBg);
	set("historyReplyBg", p.composeBarBg);
	set("historyReplyIconFg", p.accent);
	set("historyReplyCancelFg", p.secondaryText);
	set("historyReplyCancelFgOver", p.primaryText);
	set("historyComposeButtonBg", p.composeBarBg);
	set("historyComposeButtonBgOver", bgOver);
	set("historyComposeButtonBgRipple", bgRipple);
	set("historyToDownBg", p.popupBg);
	set("historyToDownBgOver", popOver);
	set("historyToDownBgRipple", popRipple);
	set("historyToDownFg", p.secondaryText);
	set("historyToDownFgOver", p.primaryText);

	// Message bubbles, text, service pills
	set("msgInBg", p.incomingBubble);
	set("msgInBgSelected", inSel);
	set("msgOutBg", p.outgoingBubble);
	set("msgOutBgSelected", outSel);
	set("msgInShadow", WithAlpha(black, dark ? 0x35 : 0x18));
	set("msgInShadowSelected", WithAlpha(black, dark ? 0x45 : 0x22));
	set("msgOutShadow", WithAlpha(black, dark ? 0x35 : 0x18));
	set("msgOutShadowSelected", WithAlpha(black, dark ? 0x45 : 0x22));
	set("historyTextInFg", p.incomingText);
	set("historyTextInFgSelected", p.incomingText);
	set("historyTextOutFg", p.outgoingText);
	set("historyTextOutFgSelected", p.outgoingText);
	set("historyLinkInFg", p.accent);
	set("historyLinkInFgSelected", p.accent);
	set("historyLinkOutFg", dark ? Mix(p.accent, white, 0.35) : p.accent);
	set("historyLinkOutFgSelected", dark ? Mix(p.accent, white, 0.35) : p.accent);
	set("msgInDateFg", Mix(p.incomingText, p.secondaryText, 0.65));
	set("msgInDateFgSelected", Mix(p.incomingText, p.secondaryText, 0.45));
	set("msgOutDateFg", Mix(p.outgoingText, p.secondaryText, 0.55));
	set("msgOutDateFgSelected", Mix(p.outgoingText, p.secondaryText, 0.35));
	set("msgInServiceFg", p.accent);
	set("msgInServiceFgSelected", p.accent);
	set("msgOutServiceFg", dark ? Mix(p.accent, white, 0.35) : p.accent);
	set("msgOutServiceFgSelected", dark ? Mix(p.accent, white, 0.35) : p.accent);
	set("msgInReplyBarColor", p.accent);
	set("msgInReplyBarSelColor", white);
	set("msgOutReplyBarColor", dark ? Mix(p.accent, white, 0.35) : p.accent);
	set("msgOutReplyBarSelColor", white);
	set("msgInMonoFg", p.accent);
	set("msgInMonoFgSelected", white);
	set("msgOutMonoFg", dark ? Mix(p.accent, white, 0.40) : p.accent);
	set("msgOutMonoFgSelected", white);
	set("historyOutIconFg", p.accent);
	set("historyOutIconFgSelected", white);
	set("historySendingOutIconFg", Mix(p.outgoingText, p.accent, 0.45));
	set("historySendingInIconFg", p.secondaryText);
	set("historyCallArrowInFg", p.accent);
	set("historyCallArrowOutFg", p.outgoingText);
	set("msgServiceBg", WithAlpha(p.servicePillBg, 0xc8));
	set("msgServiceBgSelected", WithAlpha(p.chatListSelected, 0xd8));
	set("msgServiceFg", ContrastFg(p.servicePillBg));

	// Voice messages, waveforms, file play/download circles & Telegram media player
	// (overrides default green #5dc452 / #11bfab from base Telegram themes!)
	const QColor vm = p.voiceMedia;
	const QColor vmOver = Mix(vm, dark ? white : black, 0.14);
	const QColor vmIcon = ContrastFg(vm);
	const QColor vmWaveInactiveIn = Mix(p.secondaryText, vm, 0.25);
	const QColor vmWaveInactiveOut = Mix(p.outgoingText, vm, 0.35);
	set("msgFileInBg", vm);
	set("msgFileInBgOver", vmOver);
	set("msgFileInBgSelected", white);
	set("msgFileOutBg", vm);
	set("msgFileOutBgOver", vmOver);
	set("msgFileOutBgSelected", white);
	set("historyFileInIconFg", vmIcon);
	set("historyFileInIconFgSelected", vm);
	set("historyFileInRadialFg", vmIcon);
	set("historyFileInRadialFgSelected", vm);
	set("historyFileOutIconFg", vmIcon);
	set("historyFileOutIconFgSelected", vm);
	set("historyFileOutRadialFg", vmIcon);
	set("historyFileOutRadialFgSelected", vm);
	set("msgFileThumbLinkInFg", vm);
	set("msgFileThumbLinkInFgSelected", white);
	set("msgFileThumbLinkOutFg", dark ? Mix(vm, white, 0.30) : vm);
	set("msgFileThumbLinkOutFgSelected", white);
	set("msgWaveformInActive", vm);
	set("msgWaveformInActiveSelected", white);
	set("msgWaveformInInactive", WithAlpha(vmWaveInactiveIn, 0xa8));
	set("msgWaveformInInactiveSelected", Mix(white, vm, 0.35));
	set("msgWaveformOutActive", vm);
	set("msgWaveformOutActiveSelected", white);
	set("msgWaveformOutInactive", WithAlpha(vmWaveInactiveOut, 0x98));
	set("msgWaveformOutInactiveSelected", Mix(white, vm, 0.35));
	set("mediaInFg", Mix(p.incomingText, p.secondaryText, 0.55));
	set("mediaInFgSelected", white);
	set("mediaOutFg", Mix(p.outgoingText, p.secondaryText, 0.45));
	set("mediaOutFgSelected", white);
	set("historyFileNameInFg", p.incomingText);
	set("historyFileNameOutFg", p.outgoingText);
	set("mediaPlayerBg", p.topBarBg);
	set("mediaPlayerActiveFg", vm);
	set("mediaPlayerInactiveFg", p.divider);
	set("mediaPlayerDisabledFg", WithAlpha(vm, 0x66));
	set("dialogsSentIconFg", p.accent);
	set("dialogsSentIconFgOver", accentHover);
	set("dialogsSentIconFgActive", activeFg);
	set("dialogsSendingIconFg", p.secondaryText);
	set("dialogsOnlineBadgeFg", p.accent);
	set("dialogsOnlineBadgeFgActive", activeFg);
	set("dialogsUnreadBgOver", Mix(p.unreadBadgeBg, hoverMix, 0.12));
	set("dialogsUnreadBgMutedOver", Mix(p.divider, p.secondaryText, 0.55));
	set("dialogsUnreadBgMutedActive", Mix(activeFg, p.chatListSelected, 0.25));
	set("contactsStatusFgOnline", p.accent);
	set("historyUnreadBarBg", p.servicePillBg);
	set("historyUnreadBarFg", p.accent);
	set("msgStickerOverlay", WithAlpha(p.accent, 0x66));
	set("profileVerifiedCheckBg", p.accent);
	set("profileVerifiedCheckFg", ContrastFg(p.accent));

	// Buttons, switches, sliders & controls
	set("activeButtonBg", p.buttonBg);
	set("activeButtonBgOver", buttonHover);
	set("activeButtonBgRipple", buttonRipple);
	set("activeButtonFg", btnFg);
	set("activeButtonFgOver", btnFg);
	set("activeButtonSecondaryFg", Mix(btnFg, p.buttonBg, 0.2));
	set("lightButtonFg", p.accent);
	set("lightButtonFgOver", accentHover);
	set("lightButtonBg", WithAlpha(p.windowBg, 0x00));
	set("lightButtonBgOver", WithAlpha(p.accent, 0x22));
	set("lightButtonBgRipple", WithAlpha(p.accent, 0x38));
	set("attentionButtonFg", p.dangerFg);
	set("attentionButtonFgOver", p.dangerFg);
	set("attentionButtonBgOver", WithAlpha(p.dangerFg, 0x22));
	set("attentionButtonBgRipple", WithAlpha(p.dangerFg, 0x38));
	set("outlineButtonBg", p.windowBg);
	set("outlineButtonBgOver", bgOver);
	set("outlineButtonBgRipple", bgRipple);
	set("outlineButtonOutlineFg", p.divider);
	set("checkboxFg", p.secondaryText);
	set("sliderBgActive", p.accent);
	set("sliderBgInactive", p.divider);
	set("radialFg", btnFg);
	set("radialBg", WithAlpha(black, 0x66));

	// Scrollbars (global + chat history scrollbar — overrides default green #517c41!)
	set("scrollBarBg", WithAlpha(p.scrollbar, 0x78));
	set("scrollBarBgOver", WithAlpha(p.scrollbar, 0xbe));
	set("scrollBg", WithAlpha(p.scrollbar, 0x18));
	set("scrollBgOver", WithAlpha(p.scrollbar, 0x2e));
	set("historyScrollBarBg", WithAlpha(p.scrollbar, 0x82));
	set("historyScrollBarBgOver", WithAlpha(p.scrollbar, 0xc8));
	set("historyScrollBg", WithAlpha(p.scrollbar, 0x1c));
	set("historyScrollBgOver", WithAlpha(p.scrollbar, 0x34));

	return lines.join('\n').toUtf8();
}

void ApplyLivePalette() {
	const auto &p = Current().palette;
	if (!p.enabled) {
		return;
	}
	const auto bytes = CompilePaletteBytes(p);
	Window::Theme::ApplyEditedPalette(bytes);
}

QString ElementName(ThemeElement el) {
	switch (el) {
	case ThemeElement::WindowBg: return u"Window Background"_q;
	case ThemeElement::ChatBg: return u"Chat Background"_q;
	case ThemeElement::ChatListBg: return u"Chat List"_q;
	case ThemeElement::ChatListSelected: return u"Active Chat"_q;
	case ThemeElement::FolderRailBg: return u"Folder Rail"_q;
	case ThemeElement::TopBarBg: return u"Top Header Bar"_q;
	case ThemeElement::ComposeBarBg: return u"Compose Bar"_q;
	case ThemeElement::ProfileCoverBg: return u"Profile Header"_q;
	case ThemeElement::ProfileButtonBg: return u"Profile Buttons"_q;
	case ThemeElement::ProfileButtonFg: return u"Profile Btn Text"_q;
	case ThemeElement::PrimaryText: return u"Primary Text"_q;
	case ThemeElement::SecondaryText: return u"Secondary Text"_q;
	case ThemeElement::Accent: return u"Accent Color"_q;
	case ThemeElement::UnreadBadgeBg: return u"Unread Badges"_q;
	case ThemeElement::IncomingBubble: return u"Incoming Bubble"_q;
	case ThemeElement::OutgoingBubble: return u"Outgoing Bubble"_q;
	case ThemeElement::IncomingText: return u"Incoming Text"_q;
	case ThemeElement::OutgoingText: return u"Outgoing Text"_q;
	case ThemeElement::ServicePillBg: return u"Date / Service Pill"_q;
	case ThemeElement::ButtonBg: return u"Action Buttons"_q;
	case ThemeElement::DangerFg: return u"Danger / Warnings"_q;
	case ThemeElement::PopupBg: return u"Menus & Emoji Panel"_q;
	case ThemeElement::Scrollbar: return u"Scrollbar / Slider"_q;
	case ThemeElement::VoiceMedia: return u"Voice & Media Play"_q;
	case ThemeElement::Divider: return u"Borders & Dividers"_q;
	case ThemeElement::NotesBg: return u"Notes Surface"_q;
	case ThemeElement::NotesAccent: return u"Notes Accent"_q;
	case ThemeElement::Count: break;
	}
	return QString();
}

bool ExportThemeFile(const QString &path, QString *error) {
	auto file = QSaveFile(path);
	if (!file.open(QIODevice::WriteOnly)) {
		if (error) {
			*error = u"Cannot write file: %1"_q.arg(path);
		}
		return false;
	}
	const auto doc = QJsonDocument(SerializeAll(Current(), false));
	file.write(doc.toJson(QJsonDocument::Indented));
	if (!file.commit()) {
		if (error) {
			*error = u"Failed to save theme file."_q;
		}
		return false;
	}
	return true;
}

bool ImportThemeFile(const QString &path, QString *error) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		if (error) {
			*error = u"Cannot read file: %1"_q.arg(path);
		}
		return false;
	}
	const auto doc = QJsonDocument::fromJson(file.readAll());
	if (!doc.isObject()) {
		if (error) {
			*error = u"Invalid .xotheme JSON file."_q;
		}
		return false;
	}
	auto &s = Current();
	DeserializeInto(doc.object(), s, false);
	if (s.palette.enabled) {
		S().paletteTimer.cancel();
		ApplyLivePalette();
	}
	SaveNow();
	S().changes.fire({});
	return true;
}

std::vector<VisualProfile> ListProfiles() {
	auto list = std::vector<VisualProfile>();
	const auto dir = QDir(ProfilesDir());
	if (!dir.exists()) {
		return list;
	}
	const auto entries = dir.entryInfoList(
		QDir::Dirs | QDir::NoDotAndDotDot,
		QDir::Time);
	for (const auto &entry : entries) {
		QFile f(entry.absoluteFilePath() + u"/profile.json"_q);
		if (!f.open(QIODevice::ReadOnly)) {
			continue;
		}
		const auto doc = QJsonDocument::fromJson(f.readAll());
		if (!doc.isObject()) {
			continue;
		}
		const auto obj = doc.object();
		const auto meta = obj[u"meta"_q].toObject();
		VisualProfile p;
		p.id = entry.fileName();
		p.name = meta[u"name"_q].toString(p.id);
		p.createdAt = meta[u"createdAt"_q].toString();
		p.presetName = obj[u"palette"_q].toObject()[u"activePreset"_q].toString(u"Custom"_q);
		p.hasWallpaper = !meta[u"wallpaperFile"_q].toString().isEmpty();
		list.push_back(std::move(p));
	}
	return list;
}

bool SaveProfile(const QString &name, QString *error) {
	const auto cleanName = name.trimmed();
	if (cleanName.isEmpty()) {
		if (error) {
			*error = u"Profile name cannot be empty."_q;
		}
		return false;
	}
	auto slug = cleanName.toLower();
	slug.replace(QRegularExpression(u"[^a-z0-9_-]+"_q), u"-"_q);
	slug.remove(QRegularExpression(u"^-+|-+$"_q));
	if (slug.isEmpty()) {
		slug = u"profile"_q;
	}
	const auto id = u"%1-%2"_q
		.arg(slug.left(28))
		.arg(QDateTime::currentSecsSinceEpoch());
	const auto profDir = ProfilesDir() + '/' + id;
	if (!QDir().mkpath(profDir)) {
		if (error) {
			*error = u"Cannot create profile directory."_q;
		}
		return false;
	}
	auto root = SerializeAll(Current(), false);
	auto meta = QJsonObject();
	meta[u"name"_q] = cleanName;
	meta[u"createdAt"_q] = QDateTime::currentDateTime().toString(u"yyyy-MM-dd HH:mm"_q);

	// Copy global wallpaper into the profile directory so profiles are self-contained.
	const auto &bg = Current().globalBackground;
	if (bg.active() && QFileInfo::exists(bg.path)) {
		const auto ext = QFileInfo(bg.path).suffix().toLower();
		const auto wpName = u"wallpaper.%1"_q.arg(ext.isEmpty() ? u"png"_q : ext);
		const auto wpDest = profDir + '/' + wpName;
		QFile::remove(wpDest);
		if (QFile::copy(bg.path, wpDest)) {
			meta[u"wallpaperFile"_q] = wpName;
		}
	}
	root[u"meta"_q] = meta;

	auto file = QSaveFile(profDir + u"/profile.json"_q);
	if (!file.open(QIODevice::WriteOnly)) {
		if (error) {
			*error = u"Cannot write profile.json."_q;
		}
		return false;
	}
	file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
	if (!file.commit()) {
		if (error) {
			*error = u"Failed to save profile."_q;
		}
		return false;
	}
	return true;
}

bool ApplyProfile(const QString &id, QString *error) {
	if (id.isEmpty() || id.contains('/') || id.contains('\\') || id.contains(u".."_q)) {
		if (error) {
			*error = u"Invalid profile ID."_q;
		}
		return false;
	}
	const auto profDir = ProfilesDir() + '/' + id;
	QFile f(profDir + u"/profile.json"_q);
	if (!f.open(QIODevice::ReadOnly)) {
		if (error) {
			*error = u"Profile not found."_q;
		}
		return false;
	}
	const auto doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isObject()) {
		if (error) {
			*error = u"Corrupted profile JSON."_q;
		}
		return false;
	}
	const auto root = doc.object();
	auto &s = Current();
	DeserializeInto(root, s, false);

	const auto wpFile = root[u"meta"_q].toObject()[u"wallpaperFile"_q].toString();
	if (!wpFile.isEmpty() && !wpFile.contains('/') && !wpFile.contains('\\')) {
		const auto wpPath = profDir + '/' + wpFile;
		if (QFileInfo::exists(wpPath)) {
			s.globalBackground.path = ImportBackgroundFile(wpPath);
			s.globalBackground.type = DetectBackgroundType(s.globalBackground.path);
		}
	} else if (!s.globalBackground.path.isEmpty()
		&& !QFileInfo::exists(s.globalBackground.path)) {
		s.globalBackground = BackgroundConfig();
	}

	S().paletteTimer.cancel();
	if (s.palette.enabled) {
		ApplyLivePalette();
	} else {
		Window::Theme::ResetToSomeDefault();
	}
	SaveNow();
	S().changes.fire({});
	return true;
}

bool DeleteProfile(const QString &id) {
	if (id.isEmpty() || id.contains('/') || id.contains('\\') || id.contains(u".."_q)) {
		return false;
	}
	return QDir(ProfilesDir() + '/' + id).removeRecursively();
}

bool ExportProfileArchive(
		const QString &id,
		const QString &destPath,
		QString *error) {
	if (id.isEmpty() || id.contains('/') || id.contains('\\') || id.contains(u".."_q)) {
		if (error) {
			*error = u"Invalid profile ID."_q;
		}
		return false;
	}
	const auto profDir = ProfilesDir() + '/' + id;
	if (!QDir(profDir).exists()) {
		if (error) {
			*error = u"Profile directory not found."_q;
		}
		return false;
	}
	auto py = Xogram::Plugins::CurrentPythonPaths().executable;
	if (py.isEmpty()) {
		py = QStandardPaths::findExecutable(u"python3"_q);
	}
	if (py.isEmpty()) {
		py = QStandardPaths::findExecutable(u"python"_q);
	}
	if (py.isEmpty()) {
		if (error) {
			*error = u"Python 3 is required to export .xoprofile archives."_q;
		}
		return false;
	}
	const auto script = uR"PY(
import os, sys, zipfile
src, dst = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(dst, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
    for fn in sorted(os.listdir(src)):
        full = os.path.join(src, fn)
        if os.path.isfile(full):
            z.write(full, fn)
)PY"_q;
	QProcess proc;
	proc.start(py, { u"-I"_q, u"-c"_q, script, profDir, destPath });
	if (!proc.waitForFinished(30000) || proc.exitCode() != 0) {
		if (error) {
			*error = u"Failed to pack .xoprofile archive."_q;
		}
		return false;
	}
	return QFileInfo::exists(destPath) && QFileInfo(destPath).size() > 0;
}

bool ImportProfileArchive(const QString &archivePath, QString *error) {
	if (!QFileInfo::exists(archivePath)) {
		if (error) {
			*error = u"Archive file not found."_q;
		}
		return false;
	}
	// Support plain .xotheme JSON as well as .xoprofile ZIP archives.
	if (archivePath.endsWith(u".xotheme"_q, Qt::CaseInsensitive)
		|| archivePath.endsWith(u".json"_q, Qt::CaseInsensitive)) {
		return ImportThemeFile(archivePath, error);
	}
	auto py = Xogram::Plugins::CurrentPythonPaths().executable;
	if (py.isEmpty()) {
		py = QStandardPaths::findExecutable(u"python3"_q);
	}
	if (py.isEmpty()) {
		py = QStandardPaths::findExecutable(u"python"_q);
	}
	if (py.isEmpty()) {
		if (error) {
			*error = u"Python 3 is required to import .xoprofile archives."_q;
		}
		return false;
	}
	const auto id = u"imported-%1"_q.arg(QDateTime::currentSecsSinceEpoch());
	const auto profDir = ProfilesDir() + '/' + id;
	QDir().mkpath(profDir);
	const auto script = uR"PY(
import os, sys, shutil, zipfile
src, dst = sys.argv[1], sys.argv[2]
base = os.path.realpath(dst)
with zipfile.ZipFile(src, 'r') as z:
    for info in z.infolist():
        if info.is_dir() or ((info.external_attr >> 16) & 0o120000 == 0o120000):
            continue
        name = os.path.basename(info.filename)
        if not name or name in ('.', '..'):
            continue
        target = os.path.realpath(os.path.join(base, name))
        if not target.startswith(base + os.sep):
            raise RuntimeError('Unsafe path')
        with z.open(info, 'r') as r, open(target, 'wb') as w:
            shutil.copyfileobj(r, w)
if not os.path.isfile(os.path.join(base, 'profile.json')):
    raise RuntimeError('Archive is missing profile.json')
)PY"_q;
	QProcess proc;
	proc.start(py, { u"-I"_q, u"-c"_q, script, archivePath, profDir });
	if (!proc.waitForFinished(30000) || proc.exitCode() != 0) {
		QDir(profDir).removeRecursively();
		if (error) {
			*error = u"Invalid .xoprofile archive."_q;
		}
		return false;
	}
	return ApplyProfile(id, error);
}

bool ApplyProfileOrPreset(const QString &ref) {
	if (ref.isEmpty()) {
		return false;
	}
	if (ref.startsWith(u"preset:"_q)) {
		const auto id = ref.mid(7);
		ApplyPreset(id);
		return true;
	}
	return ApplyProfile(ref, nullptr);
}

QString ProfileRefLabel(const QString &ref) {
	if (ref.isEmpty()) {
		return u"None"_q;
	}
	if (ref.startsWith(u"preset:"_q)) {
		const auto id = ref.mid(7);
		for (const auto &p : BuiltInPresets()) {
			if (p.id == id) {
				return p.name + u" (Preset)"_q;
			}
		}
		return id;
	}
	for (const auto &p : ListProfiles()) {
		if (p.id == ref) {
			return p.name + u" (Profile)"_q;
		}
	}
	return ref;
}

void CheckScheduleNow(bool force) {
	auto &st = S();
	LoadFromDisk();
	if (!st.settings.automation.scheduleEnabled || st.streamerActive) {
		return;
	}
	const auto hour = QTime::currentTime().hour();
	const auto dayH = st.settings.automation.dayHour;
	const auto nightH = st.settings.automation.nightHour;
	const auto isDay = (dayH < nightH)
		? (hour >= dayH && hour < nightH)
		: (hour >= dayH || hour < nightH);
	const auto period = isDay ? 1 : 0;
	if (!force && period == st.lastSchedulePeriod) {
		return;
	}
	st.lastSchedulePeriod = period;
	const auto &target = isDay
		? st.settings.automation.dayProfileRef
		: st.settings.automation.nightProfileRef;
	if (!target.isEmpty()) {
		ApplyProfileOrPreset(target);
	}
}

void OnStreamerModeChanged(bool enabled) {
	auto &st = S();
	LoadFromDisk();
	if (st.streamerActive == enabled) {
		return;
	}
	st.streamerActive = enabled;
	if (enabled) {
		if (st.settings.automation.streamerSwitchProfile
			&& !st.settings.automation.streamerProfileRef.isEmpty()) {
			st.preStreamerSnapshot = st.settings;
			ApplyProfileOrPreset(st.settings.automation.streamerProfileRef);
		}
	} else {
		if (st.preStreamerSnapshot.has_value()) {
			auto restored = std::move(*st.preStreamerSnapshot);
			st.preStreamerSnapshot.reset();
			// Keep any automation edits made while streaming.
			restored.automation = st.settings.automation;
			st.settings = std::move(restored);
			st.paletteTimer.cancel();
			if (st.settings.palette.enabled) {
				ApplyLivePalette();
			} else {
				Window::Theme::ResetToSomeDefault();
			}
			SaveDelayed();
		}
	}
	st.changes.fire({});
}

bool IsStreamerPrivacyHidePreviews() {
	return AyuSettings::getInstance().streamerMode()
		&& Current().automation.streamerHidePreviews;
}

bool IsStreamerPrivacyHideAvatars() {
	return AyuSettings::getInstance().streamerMode()
		&& Current().automation.streamerHideAvatars;
}

UiSurfaceTheme ResolveUiSurfaceTheme(
		const QColor &fallbackAccent,
		const QColor &fallbackSurface,
		const QColor &fallbackText,
		const QColor &fallbackSub) {
	const auto &cfg = Current();
	const auto &v = cfg.voiceUi;
	const auto &pal = cfg.palette;

	UiSurfaceTheme out;
	out.unified = v.unifyAllMenus;
	out.style = v.pillStyle;
	out.radius = std::clamp(v.pillRadius, 6, 22);

	if (v.syncWithTheme && pal.enabled) {
		out.accent = pal.accent;
		out.surface = pal.popupBg;
		out.text = pal.primaryText;
		out.subText = pal.secondaryText;
	} else if (v.syncWithTheme) {
		out.accent = fallbackAccent;
		out.surface = fallbackSurface;
		out.text = fallbackText;
		out.subText = fallbackSub;
	} else {
		out.accent = v.customAccent;
		out.surface = v.customBg;
		out.text = fallbackText;
		out.subText = fallbackSub;
	}
	return out;
}

void PaintThemedSurface(
		QPainter &p,
		const QRectF &r,
		const UiSurfaceTheme &t,
		bool active,
		bool hovered,
		double customRadius) {
	const double rad = std::clamp(
		customRadius >= 0.0 ? customRadius : double(t.radius),
		4.0,
		std::min(r.width(), r.height()) * 0.5);

	p.save();
	p.setRenderHint(QPainter::Antialiasing, true);

	if (!t.unified) {
		QColor fill = t.surface;
		if (active) {
			fill = QColor(
				(fill.red() * 5 + t.accent.red()) / 6,
				(fill.green() * 5 + t.accent.green()) / 6,
				(fill.blue() * 5 + t.accent.blue()) / 6,
				255);
		} else if (hovered) {
			fill = fill.lighter(112);
		}
		p.setBrush(fill);
		p.setPen(active
			? QPen(t.accent, 1.5)
			: QPen(QColor(t.text.red(), t.text.green(), t.text.blue(), hovered ? 42 : 22), 1.0));
		p.drawRoundedRect(r, rad, rad);
		p.restore();
		return;
	}

	if (t.style == VoicePillStyle::SolidAccent) {
		QColor fill = active
			? (hovered ? t.accent.lighter(114) : t.accent)
			: (hovered ? Mix(t.surface, t.accent, 0.22) : t.surface);
		fill.setAlpha(active ? 240 : 232);
		p.setBrush(fill);
		p.setPen(QPen(active
			? QColor(255, 255, 255, 130)
			: QColor(t.accent.red(), t.accent.green(), t.accent.blue(), hovered ? 115 : 40), 1.1));
		p.drawRoundedRect(r, rad, rad);
	} else if (t.style == VoicePillStyle::MinimalOutline) {
		QColor fill = t.surface;
		fill.setAlpha(active ? 236 : (hovered ? 220 : 196));
		p.setBrush(fill);
		p.setPen(QPen(active
			? t.accent
			: QColor(t.accent.red(), t.accent.green(), t.accent.blue(), hovered ? 150 : 65),
			active ? 1.6 : 1.1));
		p.drawRoundedRect(r, rad, rad);
	} else if (t.style == VoicePillStyle::NeonGlow) {
		if (active || hovered) {
			QColor glow = t.accent;
			glow.setAlpha(active ? 68 : 34);
			p.setPen(QPen(glow, 3.0));
			p.setBrush(Qt::NoBrush);
			p.drawRoundedRect(r.adjusted(-0.5, -0.5, 0.5, 0.5), rad, rad);
		}
		QColor fill = active ? Mix(t.surface.darker(118), t.accent, 0.22) : t.surface.darker(112);
		fill.setAlpha(238);
		p.setBrush(fill);
		p.setPen(QPen(active
			? t.accent.lighter(120)
			: QColor(t.accent.red(), t.accent.green(), t.accent.blue(), hovered ? 170 : 75),
			active ? 1.5 : 1.0));
		p.drawRoundedRect(r, rad, rad);
	} else {
		// LiquidGlass (default): frosted subtle diagonal gradient + top specular hairline
		QLinearGradient bg(r.topLeft(), r.bottomRight());
		if (active) {
			QColor a = Mix(t.surface, t.accent, hovered ? 0.42 : 0.30); a.setAlpha(242);
			QColor b = Mix(t.surface, t.accent.darker(130), hovered ? 0.50 : 0.36); b.setAlpha(242);
			bg.setColorAt(0.0, a);
			bg.setColorAt(1.0, b);
		} else {
			QColor a = hovered ? t.surface.lighter(112) : t.surface; a.setAlpha(228);
			QColor b = Mix(a, t.accent, hovered ? 0.14 : 0.06); b.setAlpha(228);
			bg.setColorAt(0.0, a);
			bg.setColorAt(1.0, b);
		}
		p.setBrush(bg);
		p.setPen(QPen(active
			? QColor(t.accent.red(), t.accent.green(), t.accent.blue(), 210)
			: QColor(255, 255, 255, hovered ? 52 : 26),
			active ? 1.4 : 1.0));
		p.drawRoundedRect(r, rad, rad);

		// Subtle glass top highlight
		QPainterPath clip;
		clip.addRoundedRect(r, rad, rad);
		p.setClipPath(clip);
		QLinearGradient spec(r.topLeft(), QPointF(r.left(), r.top() + std::min(16.0, r.height() * 0.45)));
		spec.setColorAt(0.0, QColor(255, 255, 255, active ? 32 : 16));
		spec.setColorAt(1.0, QColor(255, 255, 255, 0));
		p.setPen(Qt::NoPen);
		p.setBrush(spec);
		p.drawRect(r);
	}

	p.restore();
}

} // namespace Xogram::Appearance
