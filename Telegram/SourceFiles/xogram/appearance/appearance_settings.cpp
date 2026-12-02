// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/appearance/appearance_settings.h"

#include "base/timer.h"
#include "core/application.h"
#include "window/themes/window_theme.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>

#include <algorithm>
#include <cmath>

namespace Xogram::Appearance {
namespace {

constexpr auto kSaveDelay = crl::time(400);

struct State {
	Settings settings;
	bool loaded = false;
	rpl::event_stream<> changes;
	base::Timer saveTimer;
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
	o[u"chatListBg"_q] = ColorToHex(p.chatListBg);
	o[u"chatListSelected"_q] = ColorToHex(p.chatListSelected);
	o[u"topBarBg"_q] = ColorToHex(p.topBarBg);
	o[u"composeBarBg"_q] = ColorToHex(p.composeBarBg);
	o[u"primaryText"_q] = ColorToHex(p.primaryText);
	o[u"secondaryText"_q] = ColorToHex(p.secondaryText);
	o[u"accent"_q] = ColorToHex(p.accent);
	o[u"incomingBubble"_q] = ColorToHex(p.incomingBubble);
	o[u"outgoingBubble"_q] = ColorToHex(p.outgoingBubble);
	o[u"incomingText"_q] = ColorToHex(p.incomingText);
	o[u"outgoingText"_q] = ColorToHex(p.outgoingText);
	o[u"divider"_q] = ColorToHex(p.divider);
	o[u"buttonBg"_q] = ColorToHex(p.buttonBg);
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
	p.chatListBg = ColorFromHex(o[u"chatListBg"_q].toString(), p.chatListBg);
	p.chatListSelected = ColorFromHex(o[u"chatListSelected"_q].toString(), p.chatListSelected);
	p.topBarBg = ColorFromHex(o[u"topBarBg"_q].toString(), p.topBarBg);
	p.composeBarBg = ColorFromHex(o[u"composeBarBg"_q].toString(), p.composeBarBg);
	p.primaryText = ColorFromHex(o[u"primaryText"_q].toString(), p.primaryText);
	p.secondaryText = ColorFromHex(o[u"secondaryText"_q].toString(), p.secondaryText);
	p.accent = ColorFromHex(o[u"accent"_q].toString(), p.accent);
	p.incomingBubble = ColorFromHex(o[u"incomingBubble"_q].toString(), p.incomingBubble);
	p.outgoingBubble = ColorFromHex(o[u"outgoingBubble"_q].toString(), p.outgoingBubble);
	p.incomingText = ColorFromHex(o[u"incomingText"_q].toString(), p.incomingText);
	p.outgoingText = ColorFromHex(o[u"outgoingText"_q].toString(), p.outgoingText);
	p.divider = ColorFromHex(o[u"divider"_q].toString(), p.divider);
	p.buttonBg = ColorFromHex(o[u"buttonBg"_q].toString(), p.buttonBg);
	p.notesBg = ColorFromHex(o[u"notesBg"_q].toString(), p.notesBg);
	p.notesAccent = ColorFromHex(o[u"notesAccent"_q].toString(), p.notesAccent);
	return p;
}

[[nodiscard]] QJsonObject SerializeNotes(const NotesAppearance &n) {
	auto o = QJsonObject();
	o[u"syncWithTheme"_q] = n.syncWithTheme;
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

[[nodiscard]] QJsonObject SerializeAll(const Settings &s, bool includeThreads) {
	auto root = QJsonObject();
	root[u"version"_q] = 1;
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
	}
	auto bubbles = QJsonObject();
	bubbles[u"unifyAll"_q] = s.bubbles.unifyAll;
	bubbles[u"incoming"_q] = SerializeBubble(s.bubbles.incoming);
	bubbles[u"outgoing"_q] = SerializeBubble(s.bubbles.outgoing);
	bubbles[u"channel"_q] = SerializeBubble(s.bubbles.channel);
	root[u"bubbles"_q] = bubbles;
	root[u"palette"_q] = SerializePalette(s.palette);
	root[u"notes"_q] = SerializeNotes(s.notes);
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
}

void LoadFromDisk() {
	auto &st = S();
	if (st.loaded) {
		return;
	}
	st.loaded = true;
	st.saveTimer.setCallback([] { SaveNow(); });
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
	case ThemeElement::ChatListBg: return chatListBg;
	case ThemeElement::ChatListSelected: return chatListSelected;
	case ThemeElement::TopBarBg: return topBarBg;
	case ThemeElement::ComposeBarBg: return composeBarBg;
	case ThemeElement::PrimaryText: return primaryText;
	case ThemeElement::SecondaryText: return secondaryText;
	case ThemeElement::Accent: return accent;
	case ThemeElement::IncomingBubble: return incomingBubble;
	case ThemeElement::OutgoingBubble: return outgoingBubble;
	case ThemeElement::IncomingText: return incomingText;
	case ThemeElement::OutgoingText: return outgoingText;
	case ThemeElement::Divider: return divider;
	case ThemeElement::ButtonBg: return buttonBg;
	case ThemeElement::NotesBg: return notesBg;
	case ThemeElement::NotesAccent: return notesAccent;
	case ThemeElement::Count: break;
	}
	return windowBg;
}

void PaletteConfig::setColorOf(ThemeElement el, const QColor &c) {
	switch (el) {
	case ThemeElement::WindowBg: windowBg = c; break;
	case ThemeElement::ChatListBg: chatListBg = c; break;
	case ThemeElement::ChatListSelected: chatListSelected = c; break;
	case ThemeElement::TopBarBg: topBarBg = c; break;
	case ThemeElement::ComposeBarBg: composeBarBg = c; break;
	case ThemeElement::PrimaryText: primaryText = c; break;
	case ThemeElement::SecondaryText: secondaryText = c; break;
	case ThemeElement::Accent: accent = c; break;
	case ThemeElement::IncomingBubble: incomingBubble = c; break;
	case ThemeElement::OutgoingBubble: outgoingBubble = c; break;
	case ThemeElement::IncomingText: incomingText = c; break;
	case ThemeElement::OutgoingText: outgoingText = c; break;
	case ThemeElement::Divider: divider = c; break;
	case ThemeElement::ButtonBg: buttonBg = c; break;
	case ThemeElement::NotesBg: notesBg = c; break;
	case ThemeElement::NotesAccent: notesAccent = c; break;
	case ThemeElement::Count: break;
	}
}

void Init() {
	LoadFromDisk();
	if (S().settings.palette.enabled) {
		ApplyLivePalette();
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

void NotifyChanged(bool applyPalette) {
	if (applyPalette && S().settings.palette.enabled) {
		ApplyLivePalette();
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
			p.palette.chatListBg = QColor(0x0d, 0x11, 0x19);
			p.palette.chatListSelected = QColor(0x1e, 0x35, 0x56);
			p.palette.topBarBg = QColor(0x11, 0x17, 0x22);
			p.palette.composeBarBg = QColor(0x11, 0x17, 0x22);
			p.palette.primaryText = QColor(0xf2, 0xf6, 0xff);
			p.palette.secondaryText = QColor(0x8c, 0x9c, 0xb8);
			p.palette.accent = QColor(0x52, 0xb2, 0xff);
			p.palette.incomingBubble = QColor(0x1c, 0x26, 0x38);
			p.palette.outgoingBubble = QColor(0x21, 0x52, 0x8f);
			p.palette.incomingText = QColor(0xf4, 0xf8, 0xff);
			p.palette.outgoingText = QColor(0xff, 0xff, 0xff);
			p.palette.divider = QColor(0x24, 0x31, 0x46);
			p.palette.buttonBg = QColor(0x3a, 0x94, 0xf2);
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
			p.palette.chatListBg = QColor(0xec, 0xf1, 0xf8);
			p.palette.chatListSelected = QColor(0xd2, 0xe4, 0xfc);
			p.palette.topBarBg = QColor(0xf6, 0xf9, 0xfe);
			p.palette.composeBarBg = QColor(0xf6, 0xf9, 0xfe);
			p.palette.primaryText = QColor(0x16, 0x1d, 0x2b);
			p.palette.secondaryText = QColor(0x64, 0x74, 0x8b);
			p.palette.accent = QColor(0x25, 0x7c, 0xf4);
			p.palette.incomingBubble = QColor(0xff, 0xff, 0xff);
			p.palette.outgoingBubble = QColor(0xdc, 0xec, 0xff);
			p.palette.incomingText = QColor(0x14, 0x1b, 0x29);
			p.palette.outgoingText = QColor(0x0f, 0x26, 0x48);
			p.palette.divider = QColor(0xd7, 0xe1, 0xee);
			p.palette.buttonBg = QColor(0x25, 0x7c, 0xf4);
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
			p.palette.chatListBg = QColor(0x0a, 0x0b, 0x0d);
			p.palette.chatListSelected = QColor(0x22, 0x25, 0x2c);
			p.palette.topBarBg = QColor(0x10, 0x11, 0x15);
			p.palette.composeBarBg = QColor(0x10, 0x11, 0x15);
			p.palette.primaryText = QColor(0xf4, 0xf5, 0xf7);
			p.palette.secondaryText = QColor(0x88, 0x8d, 0x98);
			p.palette.accent = QColor(0xbd, 0xc7, 0xd8);
			p.palette.incomingBubble = QColor(0x19, 0x1b, 0x20);
			p.palette.outgoingBubble = QColor(0x2b, 0x2f, 0x38);
			p.palette.incomingText = QColor(0xf2, 0xf3, 0xf5);
			p.palette.outgoingText = QColor(0xff, 0xff, 0xff);
			p.palette.divider = QColor(0x23, 0x26, 0x2e);
			p.palette.buttonBg = QColor(0x46, 0x4d, 0x5c);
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
			p.palette.chatListBg = QColor(0x09, 0x07, 0x13);
			p.palette.chatListSelected = QColor(0x28, 0x16, 0x45);
			p.palette.topBarBg = QColor(0x10, 0x0d, 0x20);
			p.palette.composeBarBg = QColor(0x10, 0x0d, 0x20);
			p.palette.primaryText = QColor(0xf2, 0xee, 0xff);
			p.palette.secondaryText = QColor(0x98, 0x8b, 0xbc);
			p.palette.accent = QColor(0x00, 0xe5, 0xff);
			p.palette.incomingBubble = QColor(0x17, 0x12, 0x2c);
			p.palette.outgoingBubble = QColor(0x2b, 0x16, 0x4a);
			p.palette.incomingText = QColor(0xf4, 0xf0, 0xff);
			p.palette.outgoingText = QColor(0xff, 0xff, 0xff);
			p.palette.divider = QColor(0x2e, 0x21, 0x4f);
			p.palette.buttonBg = QColor(0xc8, 0x2e, 0xff);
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
			p.palette.chatListBg = QColor(0x14, 0x10, 0x0d);
			p.palette.chatListSelected = QColor(0x3a, 0x28, 0x19);
			p.palette.topBarBg = QColor(0x1c, 0x16, 0x12);
			p.palette.composeBarBg = QColor(0x1c, 0x16, 0x12);
			p.palette.primaryText = QColor(0xfa, 0xf2, 0xe8);
			p.palette.secondaryText = QColor(0xb0, 0x9b, 0x86);
			p.palette.accent = QColor(0xf5, 0xa6, 0x42);
			p.palette.incomingBubble = QColor(0x28, 0x20, 0x1a);
			p.palette.outgoingBubble = QColor(0x5a, 0x3b, 0x1e);
			p.palette.incomingText = QColor(0xfc, 0xf4, 0xeb);
			p.palette.outgoingText = QColor(0xff, 0xfa, 0xf2);
			p.palette.divider = QColor(0x36, 0x2b, 0x22);
			p.palette.buttonBg = QColor(0xd9, 0x85, 0x29);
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
			p.notes.transparent = true;
			p.notes.opacity = 70;
			p.notes.sidebarOpacity = 62;
			p.notes.glassBlur = 75;
			list.push_back(std::move(p));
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
	const auto accentHover = Mix(p.accent, white, 0.12);
	const auto buttonHover = Mix(p.buttonBg, white, 0.12);
	const auto buttonRipple = Mix(p.buttonBg, black, 0.12);
	const auto inSel = Mix(p.incomingBubble, p.accent, 0.25);
	const auto outSel = Mix(p.outgoingBubble, p.accent, 0.28);
	const auto activeFg = ((0.299 * p.chatListSelected.red()
		+ 0.587 * p.chatListSelected.green()
		+ 0.114 * p.chatListSelected.blue()) > 155.)
		? QColor(0x14, 0x1a, 0x24)
		: QColor(0xff, 0xff, 0xff);
	const auto btnFg = ((0.299 * p.buttonBg.red()
		+ 0.587 * p.buttonBg.green()
		+ 0.114 * p.buttonBg.blue()) > 170.)
		? QColor(0x14, 0x1a, 0x24)
		: QColor(0xff, 0xff, 0xff);

	auto lines = QStringList();
	const auto set = [&](const char *key, const QColor &c) {
		lines.push_back(u"%1: %2;"_q
			.arg(QLatin1String(key))
			.arg(ColorToHex(c)));
	};

	// Window & general surfaces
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
	set("boxTitleFg", p.primaryText);
	set("boxDividerBg", Mix(p.windowBg, p.divider, 0.55));
	set("boxDividerFg", p.secondaryText);
	set("boxSearchBg", p.windowBg);
	set("menuBg", p.windowBg);
	set("menuBgOver", bgOver);
	set("menuBgRipple", bgRipple);
	set("menuIconFg", p.secondaryText);
	set("menuIconFgOver", p.primaryText);
	set("menuSubmenuArrowFg", p.secondaryText);
	set("menuSeparatorFg", p.divider);
	set("mainMenuBg", p.chatListBg);
	set("mainMenuCoverBg", p.topBarBg);
	set("mainMenuCoverFg", p.primaryText);

	// Title & top bar
	set("titleBg", p.topBarBg);
	set("titleBgActive", p.topBarBg);
	set("titleFg", p.secondaryText);
	set("titleFgActive", p.primaryText);
	set("titleShadow", p.divider);
	set("topBarBg", p.topBarBg);
	set("historyPeerUserpicBg", p.accent);

	// Chat list / dialogs
	set("dialogsBg", p.chatListBg);
	set("dialogsNameFg", p.primaryText);
	set("dialogsChatIconFg", p.secondaryText);
	set("dialogsDateFg", p.secondaryText);
	set("dialogsTextFg", p.secondaryText);
	set("dialogsTextFgService", p.accent);
	set("dialogsDraftFg", QColor(0xe6, 0x55, 0x55));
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
	set("dialogsUnreadBg", p.accent);
	set("dialogsUnreadBgMuted", Mix(p.divider, p.secondaryText, 0.45));
	set("dialogsUnreadFg", btnFg);
	set("dialogsPinnedIconFg", p.secondaryText);
	set("dialogsPinnedIconFgActive", activeFg);
	set("filterInputInactiveBg", listOver);
	set("filterInputActiveBg", bgOver);
	set("filterInputBorderFg", p.accent);

	// Filters bar (leftmost folder rail)
	set("sideBarBg", Mix(p.chatListBg, black, dark ? 0.16 : 0.04));
	set("sideBarBgActive", p.chatListSelected);
	set("sideBarBgRipple", listRipple);
	set("sideBarTextFg", p.secondaryText);
	set("sideBarTextFgActive", p.accent);
	set("sideBarIconFg", p.secondaryText);
	set("sideBarIconFgActive", p.accent);
	set("sideBarBadgeBg", p.accent);
	set("sideBarBadgeBgMuted", Mix(p.divider, p.secondaryText, 0.5));
	set("sideBarBadgeFg", btnFg);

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

	// Message bubbles & text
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
	set("msgOutReplyBarColor", dark ? Mix(p.accent, white, 0.35) : p.accent);
	set("historyOutIconFg", p.accent);
	set("historyOutIconFgSelected", p.accent);
	set("msgServiceBg", WithAlpha(p.topBarBg, 0xb8));
	set("msgServiceBgSelected", WithAlpha(p.chatListSelected, 0xd0));
	set("msgServiceFg", p.primaryText);

	// Buttons & controls
	set("activeButtonBg", p.buttonBg);
	set("activeButtonBgOver", buttonHover);
	set("activeButtonBgRipple", buttonRipple);
	set("activeButtonFg", btnFg);
	set("activeButtonFgOver", btnFg);
	set("lightButtonFg", p.accent);
	set("lightButtonFgOver", accentHover);
	set("lightButtonBg", WithAlpha(p.windowBg, 0x00));
	set("lightButtonBgOver", WithAlpha(p.accent, 0x22));
	set("lightButtonBgRipple", WithAlpha(p.accent, 0x38));
	set("outlineButtonBg", p.windowBg);
	set("outlineButtonBgOver", bgOver);
	set("outlineButtonBgRipple", bgRipple);
	set("outlineButtonOutlineFg", p.divider);
	set("checkboxFg", p.secondaryText);
	set("sliderBgActive", p.accent);
	set("sliderBgInactive", p.divider);
	set("profileVerifiedCheckBg", p.accent);
	set("profileVerifiedCheckFg", btnFg);

	// Scrollbars
	set("scrollBarBg", WithAlpha(p.primaryText, 0x44));
	set("scrollBarBgOver", WithAlpha(p.primaryText, 0x66));
	set("scrollBg", WithAlpha(p.primaryText, 0x10));
	set("scrollBgOver", WithAlpha(p.primaryText, 0x18));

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
	case ThemeElement::ChatListBg: return u"Chat List"_q;
	case ThemeElement::ChatListSelected: return u"Active Chat"_q;
	case ThemeElement::TopBarBg: return u"Top Header Bar"_q;
	case ThemeElement::ComposeBarBg: return u"Compose Bar"_q;
	case ThemeElement::PrimaryText: return u"Primary Text"_q;
	case ThemeElement::SecondaryText: return u"Secondary Text"_q;
	case ThemeElement::Accent: return u"Accent Color"_q;
	case ThemeElement::IncomingBubble: return u"Incoming Bubble"_q;
	case ThemeElement::OutgoingBubble: return u"Outgoing Bubble"_q;
	case ThemeElement::IncomingText: return u"Incoming Text"_q;
	case ThemeElement::OutgoingText: return u"Outgoing Text"_q;
	case ThemeElement::Divider: return u"Borders & Dividers"_q;
	case ThemeElement::ButtonBg: return u"Buttons"_q;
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
		ApplyLivePalette();
	}
	SaveNow();
	S().changes.fire({});
	return true;
}

} // namespace Xogram::Appearance
