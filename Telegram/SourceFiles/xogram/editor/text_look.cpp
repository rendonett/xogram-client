// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/editor/text_look.h"

#include "xogram/editor/brushes.h"

#include <QtCore/QDir>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtGui/QFontDatabase>
#include <QtGui/QPainter>
#include <QtWidgets/QGraphicsItem>
#include <QtWidgets/QGraphicsScene>

#include <cmath>

namespace Xogram::EditorExt {
namespace {

constexpr auto kLookKey = 0x584F4C4B; // "XOLK", QGraphicsItem data key
constexpr auto kRecentLimit = 16;
constexpr auto kPi = 3.14159265358979323846;

struct State {
	bool loaded = false;
	TextLook current;
	std::vector<QColor> recent;
	QString brushId;
	const TextLook *guarded = nullptr;
	QGraphicsScene *scene = nullptr;
	TextRefresher refresher;
	Fn<void(bool)> studio;
	rpl::event_stream<> changes;
};

State &S() {
	static auto result = State();
	return result;
}

[[nodiscard]] QString StatePath() {
	return cWorkingDir() + u"xogram/editor.json"_q;
}

void Load() {
	auto &s = S();
	s.loaded = true;
	auto file = QFile(StatePath());
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto object = QJsonDocument::fromJson(file.readAll()).object();
	s.current = ParseLook(QJsonDocument(
		object.value(u"text_look"_q).toObject()).toJson());
	for (const auto &value : object.value(u"recent_colors"_q).toArray()) {
		const auto color = QColor::fromString(value.toString());
		if (color.isValid()) {
			s.recent.push_back(color);
		}
	}
	s.brushId = object.value(u"brush"_q).toString();
}

void Save() {
	auto &s = S();
	auto recent = QJsonArray();
	for (const auto &color : s.recent) {
		recent.push_back(color.name(QColor::HexArgb));
	}
	QDir().mkpath(cWorkingDir() + u"xogram"_q);
	auto file = QSaveFile(StatePath());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(QJsonObject{
			{ u"text_look"_q, QJsonDocument::fromJson(
				SerializeLook(s.current)).object() },
			{ u"recent_colors"_q, recent },
			{ u"brush"_q, s.brushId },
		}).toJson(QJsonDocument::Indented));
		file.commit();
	}
}

State &Loaded() {
	if (!S().loaded) {
		Load();
	}
	return S();
}

[[nodiscard]] QString FirstFamily(const QStringList &candidates) {
	const auto families = QFontDatabase::families();
	for (const auto &candidate : candidates) {
		for (const auto &family : families) {
			if (!family.compare(candidate, Qt::CaseInsensitive)) {
				return family;
			}
		}
	}
	return QString();
}

[[nodiscard]] QImage Tinted(const QImage &mask, QColor color) {
	auto result = QImage(mask.size(), QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(mask.devicePixelRatio());
	result.fill(color);
	auto p = QPainter(&result);
	p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
	p.drawImage(QRect(QPoint(), mask.size() / mask.devicePixelRatio()), mask);
	return result;
}

[[nodiscard]] QImage Dilated(const QImage &mask, double radius) {
	if (radius <= 0.) {
		return mask;
	}
	auto result = QImage(mask.size(), QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(mask.devicePixelRatio());
	result.fill(Qt::transparent);
	auto p = QPainter(&result);
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	const auto logical = QSizeF(mask.size()) / mask.devicePixelRatio();
	const auto steps = std::clamp(int(radius * 3), 12, 48);
	for (auto i = 0; i != steps; ++i) {
		const auto a = 2. * kPi * i / steps;
		for (const auto r : { radius, radius * 0.5 }) {
			p.drawImage(
				QRectF(QPointF(std::cos(a) * r, std::sin(a) * r), logical),
				mask);
		}
	}
	p.drawImage(QRectF(QPointF(), logical), mask);
	return result;
}

} // namespace

bool TextLook::hasEffects() const {
	return (outline > 0.)
		|| (shadow > 0.)
		|| (glow > 0.)
		|| gradient
		|| (depth > 0.);
}

bool TextLook::isDefault() const {
	return *this == TextLook();
}

const std::vector<TextStylePreset> &TextStylePresets() {
	static const auto result = [] {
		const auto look = [](Fn<void(TextLook&)> setup) {
			auto result = TextLook();
			setup(result);
			return result;
		};
		const auto comic = FirstFamily({
			u"Comic Neue"_q, u"Comic Sans MS"_q, u"Comic Relief"_q });
		const auto mono = FirstFamily({
			u"Courier Prime"_q, u"Courier New"_q,
			u"DejaVu Sans Mono"_q, u"Liberation Mono"_q, u"Monospace"_q });
		const auto serif = FirstFamily({
			u"Playfair Display"_q, u"Georgia"_q, u"Times New Roman"_q,
			u"DejaVu Serif"_q, u"Liberation Serif"_q, u"Noto Serif"_q });
		const auto impact = FirstFamily({
			u"Impact"_q, u"Anton"_q, u"Oswald"_q, u"Bebas Neue"_q });
		return std::vector<TextStylePreset>{
			{ u"classic"_q, u"Classic"_q, TextLook() },
			{ u"meme"_q, u"Meme"_q, look([&](TextLook &l) {
				l.family = impact;
				l.weight = 900;
				l.outline = 0.11;
				l.outlineColor = QColor(0, 0, 0);
			}), QColor(255, 255, 255) },
			{ u"shadow"_q, u"Soft shadow"_q, look([](TextLook &l) {
				l.weight = 700;
				l.shadow = 0.25;
			}) },
			{ u"neon"_q, u"Neon"_q, look([](TextLook &l) {
				l.glow = 0.45;
				l.glowColor = QColor(255, 40, 200);
				l.outline = 0.03;
				l.outlineColor = QColor(255, 120, 230);
			}), QColor(255, 255, 255) },
			{ u"retro"_q, u"Retro 3D"_q, look([](TextLook &l) {
				l.weight = 900;
				l.depth = 0.12;
				l.depthColor = QColor(120, 40, 160);
				l.outline = 0.035;
				l.outlineColor = QColor(255, 255, 255);
			}), QColor(255, 205, 0) },
			{ u"sunset"_q, u"Sunset"_q, look([](TextLook &l) {
				l.weight = 800;
				l.gradient = true;
				l.gradientColor = QColor(255, 60, 140);
			}), QColor(255, 175, 0) },
			{ u"ocean"_q, u"Ocean"_q, look([](TextLook &l) {
				l.weight = 800;
				l.gradient = true;
				l.gradientColor = QColor(70, 70, 255);
			}), QColor(0, 210, 255) },
			{ u"gold"_q, u"Gold"_q, look([&](TextLook &l) {
				l.family = serif;
				l.weight = 800;
				l.gradient = true;
				l.gradientColor = QColor(180, 110, 20);
				l.outline = 0.025;
				l.outlineColor = QColor(90, 50, 0);
				l.shadow = 0.12;
			}), QColor(255, 232, 150) },
			{ u"fire"_q, u"Fire"_q, look([](TextLook &l) {
				l.weight = 900;
				l.gradient = true;
				l.gradientColor = QColor(230, 30, 0);
				l.glow = 0.3;
				l.glowColor = QColor(255, 120, 0);
			}), QColor(255, 230, 60) },
			{ u"ice"_q, u"Ice"_q, look([](TextLook &l) {
				l.weight = 800;
				l.outline = 0.05;
				l.outlineColor = QColor(70, 150, 255);
				l.glow = 0.25;
				l.glowColor = QColor(130, 210, 255);
			}), QColor(240, 250, 255) },
			{ u"sticker"_q, u"Sticker"_q, look([](TextLook &l) {
				l.weight = 800;
				l.outline = 0.14;
				l.outlineColor = QColor(255, 255, 255);
				l.shadow = 0.18;
			}), QColor(30, 30, 30) },
			{ u"comic"_q, u"Comic"_q, look([&](TextLook &l) {
				l.family = comic;
				l.weight = 800;
				l.outline = 0.08;
				l.outlineColor = QColor(0, 0, 0);
				l.depth = 0.05;
				l.depthColor = QColor(0, 0, 0);
			}), QColor(255, 225, 0) },
			{ u"typewriter"_q, u"Typewriter"_q, look([&](TextLook &l) {
				l.family = mono;
				l.weight = 400;
			}), QColor(40, 40, 40) },
			{ u"elegant"_q, u"Elegant"_q, look([&](TextLook &l) {
				l.family = serif;
				l.weight = 400;
				l.italic = true;
				l.letterSpacing = 4;
			}) },
			{ u"wide"_q, u"Spaced"_q, look([](TextLook &l) {
				l.weight = 300;
				l.letterSpacing = 40;
			}) },
		};
	}();
	return result;
}

QByteArray SerializeLook(const TextLook &l) {
	return QJsonDocument(QJsonObject{
		{ u"family"_q, l.family },
		{ u"weight"_q, l.weight },
		{ u"italic"_q, l.italic },
		{ u"underline"_q, l.underline },
		{ u"letter_spacing"_q, l.letterSpacing },
		{ u"outline"_q, l.outline },
		{ u"outline_color"_q, l.outlineColor.name(QColor::HexArgb) },
		{ u"shadow"_q, l.shadow },
		{ u"shadow_color"_q, l.shadowColor.name(QColor::HexArgb) },
		{ u"glow"_q, l.glow },
		{ u"glow_color"_q, l.glowColor.name(QColor::HexArgb) },
		{ u"gradient"_q, l.gradient },
		{ u"gradient_color"_q, l.gradientColor.name(QColor::HexArgb) },
		{ u"gradient_angle"_q, l.gradientAngle },
		{ u"depth"_q, l.depth },
		{ u"depth_color"_q, l.depthColor.name(QColor::HexArgb) },
	}).toJson(QJsonDocument::Compact);
}

TextLook ParseLook(const QByteArray &data) {
	const auto o = QJsonDocument::fromJson(data).object();
	auto l = TextLook();
	if (o.isEmpty()) {
		return l;
	}
	const auto color = [&](const char *key, QColor fallback) {
		const auto result = QColor::fromString(
			o.value(QString::fromLatin1(key)).toString());
		return result.isValid() ? result : fallback;
	};
	const auto number = [&](const char *key, double fallback, double min, double max) {
		return std::clamp(
			o.value(QString::fromLatin1(key)).toDouble(fallback),
			min,
			max);
	};
	l.family = o.value(u"family"_q).toString().left(128);
	l.weight = int(number("weight", 600, 100, 900));
	l.italic = o.value(u"italic"_q).toBool();
	l.underline = o.value(u"underline"_q).toBool();
	l.letterSpacing = number("letter_spacing", 0., -20., 60.);
	l.outline = number("outline", 0., 0., 0.25);
	l.outlineColor = color("outline_color", l.outlineColor);
	l.shadow = number("shadow", 0., 0., 0.5);
	l.shadowColor = color("shadow_color", l.shadowColor);
	l.glow = number("glow", 0., 0., 0.6);
	l.glowColor = color("glow_color", l.glowColor);
	l.gradient = o.value(u"gradient"_q).toBool();
	l.gradientColor = color("gradient_color", l.gradientColor);
	l.gradientAngle = number("gradient_angle", 90., -360., 360.);
	l.depth = number("depth", 0., 0., 0.3);
	l.depthColor = color("depth_color", l.depthColor);
	return l;
}

const TextLook &CurrentTextLook() {
	return Loaded().current;
}

void SetCurrentTextLook(const TextLook &look) {
	auto &s = Loaded();
	if (s.current == look) {
		return;
	}
	s.current = look;
	Save();
	s.changes.fire({});
}

rpl::producer<> CurrentTextLookChanges() {
	return S().changes.events();
}

void StoreLook(not_null<QGraphicsItem*> item, const TextLook &look) {
	item->setData(kLookKey, SerializeLook(look));
}

std::optional<TextLook> LookOf(not_null<QGraphicsItem*> item) {
	const auto data = item->data(kLookKey);
	if (!data.isValid()) {
		return std::nullopt;
	}
	return ParseLook(data.toByteArray());
}

LookGuard::LookGuard(const TextLook *look)
: _was(S().guarded) {
	S().guarded = look;
}

LookGuard::~LookGuard() {
	S().guarded = _was;
}

const TextLook &LookForFont() {
	const auto guarded = S().guarded;
	return guarded ? *guarded : CurrentTextLook();
}

void ApplyLookToFont(QFont &font) {
	const auto &look = LookForFont();
	if (!look.family.isEmpty()) {
		font.setFamily(look.family);
		font.setStyleHint(QFont::AnyStyle);
	}
	if (look.weight != 600) {
		font.setWeight(QFont::Weight(look.weight));
	}
	if (look.italic) {
		font.setItalic(true);
	}
	if (look.underline) {
		font.setUnderline(true);
	}
	if (look.letterSpacing != 0.) {
		font.setLetterSpacing(
			QFont::PercentageSpacing,
			100. + look.letterSpacing);
	}
}

int EffectMargin(const TextLook &look, double fontSize) {
	if (!look.hasEffects()) {
		return 0;
	}
	const auto shadow = (look.shadow > 0.) ? (look.shadow * 1.6 + 0.1) : 0.;
	const auto spread = std::max({ shadow, look.glow * 1.3, look.depth * 1.2 });
	return int(std::ceil(fontSize * (look.outline + spread))) + 2;
}

void PaintStyledText(
		QPainter &p,
		QSize size,
		const TextLook &look,
		QColor color,
		double fontSize,
		Fn<void(QPainter&)> draw) {
	const auto ratio = p.device()->devicePixelRatioF();
	auto mask = QImage(size * ratio, QImage::Format_ARGB32_Premultiplied);
	mask.setDevicePixelRatio(ratio);
	mask.fill(Qt::transparent);
	{
		auto q = QPainter(&mask);
		q.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
		q.setPen(Qt::white);
		draw(q);
	}
	const auto full = QRectF(QPointF(), QSizeF(size));
	const auto outlined = Dilated(mask, look.outline * fontSize);
	const auto blurPx = [&](double factor) {
		return std::clamp(int(fontSize * factor * ratio), 1, 120);
	};
	if (look.glow > 0.) {
		const auto halo = BlurImage(
			Tinted(outlined, look.glowColor),
			blurPx(look.glow * 0.5));
		p.drawImage(full, halo);
		p.drawImage(full, halo);
	}
	if (look.shadow > 0.) {
		const auto shadow = BlurImage(
			Tinted(outlined, look.shadowColor),
			blurPx(look.shadow * 0.45));
		p.drawImage(
			full.translated(fontSize * 0.04, fontSize * 0.07),
			shadow);
	}
	if (look.depth > 0.) {
		const auto solid = Tinted(outlined, look.depthColor);
		const auto steps = std::max(int(look.depth * fontSize), 1);
		for (auto i = steps; i > 0; --i) {
			p.drawImage(full.translated(i * 0.7, i), solid);
		}
	}
	if (look.outline > 0.) {
		p.drawImage(full, Tinted(outlined, look.outlineColor));
	}
	if (look.gradient) {
		const auto a = look.gradientAngle * kPi / 180.;
		const auto center = full.center();
		const auto reach = std::abs(std::cos(a)) * full.width() / 2.
			+ std::abs(std::sin(a)) * full.height() / 2.;
		const auto direction = QPointF(std::cos(a), std::sin(a)) * reach;
		auto gradient = QLinearGradient(center - direction, center + direction);
		gradient.setColorAt(0., color);
		gradient.setColorAt(1., look.gradientColor);
		auto fill = QImage(mask.size(), QImage::Format_ARGB32_Premultiplied);
		fill.setDevicePixelRatio(ratio);
		fill.fill(Qt::transparent);
		{
			auto q = QPainter(&fill);
			q.fillRect(full, gradient);
			q.setCompositionMode(QPainter::CompositionMode_DestinationIn);
			q.drawImage(full, mask);
		}
		p.drawImage(full, fill);
	} else {
		p.drawImage(full, Tinted(mask, color));
	}
}

void SetActiveScene(QGraphicsScene *scene) {
	S().scene = scene;
}

QGraphicsScene *ActiveScene() {
	return S().scene;
}

void SetTextRefresher(TextRefresher refresh) {
	S().refresher = std::move(refresh);
}

void ApplyLookToSelection(const TextLook &look, std::optional<QColor> color) {
	SetCurrentTextLook(look);
	const auto scene = S().scene;
	if (!scene || !S().refresher) {
		return;
	}
	for (const auto item : scene->selectedItems()) {
		const auto previous = LookOf(item);
		StoreLook(item, look);
		if (!S().refresher(item, color) && !previous) {
			item->setData(kLookKey, QVariant()); // not a text item
		}
	}
}

std::optional<TextLook> SelectedTextLook() {
	const auto scene = S().scene;
	if (!scene) {
		return std::nullopt;
	}
	for (const auto item : scene->selectedItems()) {
		if (auto look = LookOf(item)) {
			return look;
		}
	}
	return std::nullopt;
}

void SetStudioOpener(Fn<void(bool text)> open) {
	S().studio = std::move(open);
}

void OpenStudio(bool text) {
	if (S().studio) {
		S().studio(text);
	}
}

std::vector<QColor> RecentColors() {
	return Loaded().recent;
}

void AddRecentColor(QColor color) {
	auto &s = Loaded();
	s.recent.erase(
		ranges::remove(s.recent, color),
		end(s.recent));
	s.recent.insert(begin(s.recent), color);
	if (s.recent.size() > kRecentLimit) {
		s.recent.resize(kRecentLimit);
	}
	Save();
}

QString SavedBrushId() {
	return Loaded().brushId;
}

void SetSavedBrushId(const QString &id) {
	auto &s = Loaded();
	if (s.brushId != id) {
		s.brushId = id;
		Save();
	}
}

} // namespace Xogram::EditorExt
