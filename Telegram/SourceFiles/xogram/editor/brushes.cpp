// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/editor/brushes.h"

#include "base/random.h"

#include <QtCore/QBuffer>
#include <QtCore/QDir>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtGui/QPainterPath>
#include <QtGui/QTabletEvent>
#include <QtWidgets/QWidget>

#include <cmath>

namespace Xogram::EditorExt {
namespace {

constexpr auto kTipSize = 128;
constexpr auto kPi = 3.14159265358979323846;
constexpr auto kMaxColoredTips = 256;
constexpr auto kFormat = "xobrush";

// --- tips --------------------------------------------------------------------

[[nodiscard]] uint32 Hash(int x, int y, uint32 seed) {
	auto h = uint32(x) * 374761393u + uint32(y) * 668265263u + seed * 2246822519u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return h ^ (h >> 16);
}

[[nodiscard]] double Lattice(int x, int y, uint32 seed) {
	return (Hash(x, y, seed) & 0xFFFF) / 65535.;
}

// Smooth value noise in 0..1.
[[nodiscard]] double Noise(double x, double y, uint32 seed) {
	const auto x0 = int(std::floor(x));
	const auto y0 = int(std::floor(y));
	const auto fx = x - x0;
	const auto fy = y - y0;
	const auto sx = fx * fx * (3 - 2 * fx);
	const auto sy = fy * fy * (3 - 2 * fy);
	const auto a = Lattice(x0, y0, seed);
	const auto b = Lattice(x0 + 1, y0, seed);
	const auto c = Lattice(x0, y0 + 1, seed);
	const auto d = Lattice(x0 + 1, y0 + 1, seed);
	return (a + (b - a) * sx) + ((c + (d - c) * sx) - (a + (b - a) * sx)) * sy;
}

[[nodiscard]] QImage EmptyTip() {
	auto result = QImage(
		kTipSize,
		kTipSize,
		QImage::Format_ARGB32_Premultiplied);
	result.fill(Qt::transparent);
	return result;
}

// Fills the tip pixel by pixel from an alpha function of (dx, dy) in -1..1.
template <typename Alpha>
[[nodiscard]] QImage TipFromAlpha(Alpha &&alpha) {
	auto result = EmptyTip();
	for (auto y = 0; y != kTipSize; ++y) {
		const auto line = reinterpret_cast<QRgb*>(result.scanLine(y));
		for (auto x = 0; x != kTipSize; ++x) {
			const auto dx = (x + 0.5) / kTipSize * 2. - 1.;
			const auto dy = (y + 0.5) / kTipSize * 2. - 1.;
			const auto a = int(std::clamp(alpha(dx, dy), 0., 1.) * 255);
			line[x] = qRgba(a, a, a, a);
		}
	}
	return result;
}

// Shapes are described in -1..1 and scaled to pixels before any boolean
// operation: those flatten curves at the path's own scale.
[[nodiscard]] QPainterPath Px(const QPainterPath &path) {
	return QTransform::fromScale(kTipSize / 2., kTipSize / 2.).map(path);
}

[[nodiscard]] QImage TipFromPath(const QPainterPath &path) {
	auto result = EmptyTip();
	auto p = QPainter(&result);
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(Qt::NoPen);
	p.setBrush(Qt::white);
	p.translate(kTipSize / 2., kTipSize / 2.);
	p.drawPath(path);
	return result;
}

[[nodiscard]] QImage RoundTip(double hardness) {
	const auto inner = std::clamp(hardness, 0., 0.999);
	return TipFromAlpha([&](double dx, double dy) {
		const auto r = std::sqrt(dx * dx + dy * dy);
		if (r >= 1.) {
			return 0.;
		} else if (r <= inner) {
			return 1.;
		}
		const auto t = (r - inner) / (1. - inner);
		return 1. - t * t * (3 - 2 * t);
	});
}

[[nodiscard]] QImage PencilTip() {
	return TipFromAlpha([](double dx, double dy) {
		const auto r = std::sqrt(dx * dx + dy * dy);
		if (r >= 1.) {
			return 0.;
		}
		const auto grain = Noise((dx + 1) * 40, (dy + 1) * 40, 7);
		return (grain > 0.42 ? 0.95 : 0.25) * (1. - std::pow(r, 6));
	});
}

[[nodiscard]] QImage ChalkTip() {
	return TipFromAlpha([](double dx, double dy) {
		const auto a = std::atan2(dy, dx);
		const auto edge = 0.82 + 0.12 * Noise(a * 3 + 10, 1, 3);
		const auto r = std::sqrt(dx * dx + dy * dy);
		if (r >= edge) {
			return 0.;
		}
		const auto coarse = Noise((dx + 1) * 6, (dy + 1) * 6, 11);
		const auto fine = Noise((dx + 1) * 30, (dy + 1) * 30, 5);
		return ((coarse * 0.6 + fine * 0.4) > 0.38) ? 1. : 0.1;
	});
}

[[nodiscard]] QImage CharcoalTip() {
	return TipFromAlpha([](double dx, double dy) {
		const auto r = std::sqrt(dx * dx * 0.6 + dy * dy * 1.6);
		if (r >= 1.) {
			return 0.;
		}
		const auto streak = Noise(dx * 2 + 5, (dy + 1) * 26, 21);
		return std::clamp((streak - 0.25) * 1.6, 0., 1.) * (1. - r * r);
	});
}

[[nodiscard]] QImage WatercolorTip() {
	return TipFromAlpha([](double dx, double dy) {
		const auto a = std::atan2(dy, dx);
		const auto edge = 0.78
			+ 0.1 * std::sin(a * 3 + 1)
			+ 0.08 * Noise(a * 2 + 4, 2, 9);
		const auto r = std::sqrt(dx * dx + dy * dy) / edge;
		if (r >= 1.) {
			return 0.;
		}
		// Pigment collects at the rim, like real watercolor.
		const auto rim = 0.45 + 0.55 * std::pow(r, 4);
		return rim * (0.85 + 0.15 * Noise((dx + 1) * 12, (dy + 1) * 12, 2));
	});
}

[[nodiscard]] QPainterPath StarPath(int points, double inner) {
	auto path = QPainterPath();
	for (auto i = 0; i != points * 2; ++i) {
		const auto r = (i % 2) ? inner : 0.95;
		const auto a = -kPi / 2 + i * kPi / points;
		const auto point = QPointF(std::cos(a) * r, std::sin(a) * r);
		if (!i) {
			path.moveTo(point);
		} else {
			path.lineTo(point);
		}
	}
	path.closeSubpath();
	return Px(path);
}

[[nodiscard]] QPainterPath HeartPath() {
	auto path = QPainterPath(QPointF(0, 0.85));
	path.cubicTo(-1.1, 0.05, -0.65, -0.95, 0, -0.35);
	path.cubicTo(0.65, -0.95, 1.1, 0.05, 0, 0.85);
	return Px(path);
}

[[nodiscard]] QPainterPath LeafPath() {
	auto path = QPainterPath(QPointF(-0.95, 0));
	path.cubicTo(-0.55, -0.95, 0.55, -0.8, 0.95, 0);
	path.cubicTo(0.55, 0.8, -0.55, 0.95, -0.95, 0);
	auto vein = QPainterPath();
	vein.addRect(QRectF(-0.75, -0.035, 1.5, 0.07));
	return Px(path).subtracted(Px(vein));
}

[[nodiscard]] QPainterPath SparklePath() {
	auto path = QPainterPath(QPointF(0, -0.95));
	path.quadTo(0.1, -0.1, 0.95, 0);
	path.quadTo(0.1, 0.1, 0, 0.95);
	path.quadTo(-0.1, 0.1, -0.95, 0);
	path.quadTo(-0.1, -0.1, 0, -0.95);
	return Px(path);
}

[[nodiscard]] QPainterPath GrassPath() {
	auto path = QPainterPath(QPointF(-0.12, 0.95));
	path.quadTo(-0.1, 0, 0.05, -0.95);
	path.quadTo(0.05, 0, 0.14, 0.95);
	path.closeSubpath();
	return Px(path);
}

[[nodiscard]] QPainterPath RingPath() {
	auto path = QPainterPath();
	path.addEllipse(QPointF(), 0.9, 0.9);
	auto hole = QPainterPath();
	hole.addEllipse(QPointF(), 0.62, 0.62);
	return Px(path).subtracted(Px(hole));
}

[[nodiscard]] QPainterPath SquarePath() {
	auto path = QPainterPath();
	path.addRoundedRect(QRectF(-0.8, -0.8, 1.6, 1.6), 0.15, 0.15);
	return Px(path);
}

[[nodiscard]] QPainterPath SnowflakePath() {
	auto path = QPainterPath();
	for (auto i = 0; i != 6; ++i) {
		auto arm = QPainterPath();
		arm.addRect(QRectF(-0.06, -0.95, 0.12, 0.95));
		arm.addRect(QRectF(-0.3, -0.7, 0.6, 0.08));
		auto rotate = QTransform();
		rotate.rotate(i * 60.);
		path = path.united(rotate.map(Px(arm)));
	}
	return path;
}

[[nodiscard]] QPainterPath PetalPath() {
	auto path = QPainterPath();
	for (auto i = 0; i != 5; ++i) {
		auto petal = QPainterPath();
		petal.addEllipse(QPointF(0, -0.5), 0.3, 0.45);
		auto rotate = QTransform();
		rotate.rotate(i * 72.);
		path = path.united(rotate.map(Px(petal)));
	}
	auto center = QPainterPath();
	center.addEllipse(QPointF(), 0.18, 0.18);
	return path.subtracted(Px(center));
}

[[nodiscard]] BrushPreset Preset(
		const QString &id,
		const QString &name,
		Fn<void(BrushPreset&)> setup) {
	auto result = BrushPreset{ .id = id, .name = name, .builtin = true };
	setup(result);
	if (result.tip == BrushPreset::Tip::Round && result.tipImage.isNull()) {
		result.tipImage = RoundTip(result.hardness);
	}
	return result;
}

[[nodiscard]] QString BlendKey(BrushPreset::Blend blend) {
	switch (blend) {
	case BrushPreset::Blend::Multiply: return u"multiply"_q;
	case BrushPreset::Blend::Screen: return u"screen"_q;
	case BrushPreset::Blend::Overlay: return u"overlay"_q;
	case BrushPreset::Blend::Darken: return u"darken"_q;
	case BrushPreset::Blend::Lighten: return u"lighten"_q;
	case BrushPreset::Blend::Add: return u"add"_q;
	case BrushPreset::Blend::Normal: break;
	}
	return u"normal"_q;
}

[[nodiscard]] BrushPreset::Blend BlendFromKey(const QString &key) {
	using Blend = BrushPreset::Blend;
	return (key == u"multiply"_q) ? Blend::Multiply
		: (key == u"screen"_q) ? Blend::Screen
		: (key == u"overlay"_q) ? Blend::Overlay
		: (key == u"darken"_q) ? Blend::Darken
		: (key == u"lighten"_q) ? Blend::Lighten
		: (key == u"add"_q) ? Blend::Add
		: Blend::Normal;
}

// Three box blur passes, close to a gaussian; premultiplied ARGB.
void BoxBlurPass(QImage &image, int radius, bool horizontal) {
	const auto w = image.width();
	const auto h = image.height();
	const auto lines = horizontal ? h : w;
	const auto length = horizontal ? w : h;
	const auto stride = image.bytesPerLine() / 4;
	const auto data = reinterpret_cast<QRgb*>(image.bits());
	const auto step = horizontal ? 1 : stride;
	auto buffer = std::vector<QRgb>(length);
	const auto window = 2 * radius + 1;
	for (auto line = 0; line != lines; ++line) {
		const auto start = data + (horizontal ? line * stride : line);
		for (auto i = 0; i != length; ++i) {
			buffer[i] = start[i * step];
		}
		auto sum = std::array<int, 4>{ 0, 0, 0, 0 };
		const auto add = [&](QRgb pixel, int sign) {
			sum[0] += sign * qAlpha(pixel);
			sum[1] += sign * qRed(pixel);
			sum[2] += sign * qGreen(pixel);
			sum[3] += sign * qBlue(pixel);
		};
		const auto at = [&](int i) {
			return buffer[std::clamp(i, 0, length - 1)];
		};
		for (auto i = -radius; i <= radius; ++i) {
			add(at(i), 1);
		}
		for (auto i = 0; i != length; ++i) {
			start[i * step] = qRgba(
				sum[1] / window,
				sum[2] / window,
				sum[3] / window,
				sum[0] / window);
			add(at(i + radius + 1), 1);
			add(at(i - radius), -1);
		}
	}
}

[[nodiscard]] QImage Blur(QImage image, int radius) {
	image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	const auto pass = std::max(radius / 2, 1);
	for (auto i = 0; i != 3; ++i) {
		BoxBlurPass(image, pass, true);
		BoxBlurPass(image, pass, false);
	}
	return image;
}

struct ActiveState {
	std::optional<BrushPreset> brush;
	rpl::event_stream<> changes;
};

ActiveState &Active() {
	static auto result = ActiveState();
	return result;
}

} // namespace

const std::vector<BrushPreset> &BuiltinBrushes() {
	using Blend = BrushPreset::Blend;
	using Tip = BrushPreset::Tip;
	static const auto result = std::vector<BrushPreset>{
		Preset(u"ink"_q, u"Ink pen"_q, [](BrushPreset &b) {
			b.hardness = 0.95;
			b.spacing = 0.04;
			b.velocity = 0.55;
			b.taper = 0.25;
		}),
		Preset(u"pencil"_q, u"Pencil"_q, [](BrushPreset &b) {
			b.tip = Tip::Image;
			b.tipImage = PencilTip();
			b.sizeScale = 0.55;
			b.spacing = 0.12;
			b.flow = 0.55;
			b.opacity = 0.9;
			b.angleJitter = 180;
		}),
		Preset(u"marker"_q, u"Felt marker"_q, [](BrushPreset &b) {
			b.hardness = 0.75;
			b.roundness = 0.7;
			b.angle = 35;
			b.spacing = 0.06;
			b.flow = 0.35;
			b.opacity = 0.85;
			b.blend = Blend::Multiply;
		}),
		Preset(u"airbrush"_q, u"Soft airbrush"_q, [](BrushPreset &b) {
			b.hardness = 0.;
			b.sizeScale = 2.4;
			b.spacing = 0.06;
			b.flow = 0.07;
		}),
		Preset(u"spray"_q, u"Spray can"_q, [](BrushPreset &b) {
			b.hardness = 0.9;
			b.sizeScale = 0.25;
			b.count = 24;
			b.scatter = 3.;
			b.spacing = 1.2;
			b.sizeJitter = 0.6;
			b.opacityJitter = 0.5;
		}),
		Preset(u"chalk"_q, u"Chalk"_q, [](BrushPreset &b) {
			b.tip = Tip::Image;
			b.tipImage = ChalkTip();
			b.spacing = 0.14;
			b.angleJitter = 180;
			b.sizeJitter = 0.2;
			b.opacity = 0.95;
		}),
		Preset(u"charcoal"_q, u"Charcoal"_q, [](BrushPreset &b) {
			b.tip = Tip::Image;
			b.tipImage = CharcoalTip();
			b.sizeScale = 1.3;
			b.spacing = 0.08;
			b.flow = 0.45;
			b.followDirection = true;
			b.angle = 90;
			b.angleJitter = 12;
		}),
		Preset(u"watercolor"_q, u"Watercolor"_q, [](BrushPreset &b) {
			b.tip = Tip::Image;
			b.tipImage = WatercolorTip();
			b.sizeScale = 1.8;
			b.spacing = 0.12;
			b.flow = 0.16;
			b.sizeJitter = 0.3;
			b.scatter = 0.12;
			b.angleJitter = 180;
			b.hueJitter = 4;
			b.blend = Blend::Multiply;
		}),
		Preset(u"calligraphy"_q, u"Calligraphy"_q, [](BrushPreset &b) {
			b.hardness = 0.95;
			b.roundness = 0.22;
			b.angle = 45;
			b.spacing = 0.03;
			b.sizeScale = 1.4;
		}),
		Preset(u"neon"_q, u"Neon"_q, [](BrushPreset &b) {
			b.hardness = 0.9;
			b.spacing = 0.04;
			b.glow = 1.;
		}),
		Preset(u"rainbow"_q, u"Rainbow"_q, [](BrushPreset &b) {
			b.hardness = 0.85;
			b.spacing = 0.04;
			b.rainbow = 60;
		}),
		Preset(u"stars"_q, u"Stars"_q, [](BrushPreset &b) {
			b.tip = Tip::Image;
			b.tipImage = TipFromPath(StarPath(5, 0.42));
			b.sizeScale = 4.;
			b.spacing = 1.3;
			b.sizeJitter = 0.55;
			b.scatter = 0.7;
			b.angleJitter = 180;
			b.hueJitter = 25;
		}),
		Preset(u"hearts"_q, u"Hearts"_q, [](BrushPreset &b) {
			b.tip = Tip::Image;
			b.tipImage = TipFromPath(HeartPath());
			b.sizeScale = 4.;
			b.spacing = 1.4;
			b.sizeJitter = 0.45;
			b.scatter = 0.45;
			b.angleJitter = 25;
			b.valueJitter = 0.15;
		}),
		Preset(u"leaves"_q, u"Leaves"_q, [](BrushPreset &b) {
			b.tip = Tip::Image;
			b.tipImage = TipFromPath(LeafPath());
			b.sizeScale = 4.5;
			b.spacing = 0.7;
			b.followDirection = true;
			b.angleJitter = 45;
			b.sizeJitter = 0.4;
			b.scatter = 0.3;
			b.hueJitter = 14;
			b.valueJitter = 0.25;
		}),
		Preset(u"flowers"_q, u"Flowers"_q, [](BrushPreset &b) {
			b.tip = Tip::Image;
			b.tipImage = TipFromPath(PetalPath());
			b.sizeScale = 4.;
			b.spacing = 1.2;
			b.sizeJitter = 0.5;
			b.scatter = 0.6;
			b.angleJitter = 180;
			b.hueJitter = 40;
		}),
		Preset(u"confetti"_q, u"Confetti"_q, [](BrushPreset &b) {
			b.tip = Tip::Image;
			b.tipImage = TipFromPath(SquarePath());
			b.roundness = 0.5;
			b.sizeScale = 1.2;
			b.count = 3;
			b.spacing = 1.;
			b.scatter = 3.;
			b.sizeJitter = 0.5;
			b.angleJitter = 180;
			b.hueJitter = 180;
		}),
		Preset(u"sparkles"_q, u"Sparkles"_q, [](BrushPreset &b) {
			b.tip = Tip::Image;
			b.tipImage = TipFromPath(SparklePath());
			b.sizeScale = 3.5;
			b.spacing = 1.5;
			b.sizeJitter = 0.75;
			b.scatter = 0.9;
			b.angleJitter = 20;
		}),
		Preset(u"snow"_q, u"Snowflakes"_q, [](BrushPreset &b) {
			b.tip = Tip::Image;
			b.tipImage = TipFromPath(SnowflakePath());
			b.sizeScale = 3.5;
			b.spacing = 1.5;
			b.sizeJitter = 0.6;
			b.scatter = 0.9;
			b.angleJitter = 180;
			b.opacityJitter = 0.4;
		}),
		Preset(u"grass"_q, u"Grass"_q, [](BrushPreset &b) {
			b.tip = Tip::Image;
			b.tipImage = TipFromPath(GrassPath());
			b.sizeScale = 4.;
			b.spacing = 0.18;
			b.angleJitter = 22;
			b.sizeJitter = 0.5;
			b.scatter = 0.25;
			b.hueJitter = 10;
			b.valueJitter = 0.3;
		}),
		Preset(u"chain"_q, u"Rings"_q, [](BrushPreset &b) {
			b.tip = Tip::Image;
			b.tipImage = TipFromPath(RingPath());
			b.sizeScale = 2.5;
			b.spacing = 0.85;
		}),
		Preset(u"dots"_q, u"Dotted line"_q, [](BrushPreset &b) {
			b.hardness = 0.95;
			b.spacing = 1.7;
		}),
	};
	return result;
}

QString UserBrushesFolder() {
	return cWorkingDir() + u"xogram/brushes"_q;
}

std::vector<BrushPreset> UserBrushes() {
	auto result = std::vector<BrushPreset>();
	const auto dir = QDir(UserBrushesFolder());
	for (const auto &name : dir.entryList({ u"*.xobrush"_q }, QDir::Files)) {
		auto file = QFile(dir.filePath(name));
		if (!file.open(QIODevice::ReadOnly)) {
			continue;
		}
		if (auto brush = ParseBrush(file.readAll())) {
			brush->id = name.chopped(8);
			result.push_back(std::move(*brush));
		}
	}
	ranges::sort(result, [](const BrushPreset &a, const BrushPreset &b) {
		return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
	});
	return result;
}

QByteArray SerializeBrush(const BrushPreset &b) {
	auto object = QJsonObject{
		{ u"format"_q, QString::fromLatin1(kFormat) },
		{ u"version"_q, 1 },
		{ u"name"_q, b.name },
		{ u"author"_q, b.author },
		{ u"tip"_q, (b.tip == BrushPreset::Tip::Round)
			? u"round"_q
			: u"image"_q },
		{ u"hardness"_q, b.hardness },
		{ u"roundness"_q, b.roundness },
		{ u"angle"_q, b.angle },
		{ u"follow_direction"_q, b.followDirection },
		{ u"size_scale"_q, b.sizeScale },
		{ u"spacing"_q, b.spacing },
		{ u"count"_q, b.count },
		{ u"scatter"_q, b.scatter },
		{ u"opacity"_q, b.opacity },
		{ u"flow"_q, b.flow },
		{ u"size_jitter"_q, b.sizeJitter },
		{ u"angle_jitter"_q, b.angleJitter },
		{ u"opacity_jitter"_q, b.opacityJitter },
		{ u"hue_jitter"_q, b.hueJitter },
		{ u"saturation_jitter"_q, b.saturationJitter },
		{ u"value_jitter"_q, b.valueJitter },
		{ u"rainbow"_q, b.rainbow },
		{ u"taper"_q, b.taper },
		{ u"velocity"_q, b.velocity },
		{ u"glow"_q, b.glow },
		{ u"pressure_size"_q, b.pressureSize },
		{ u"pressure_opacity"_q, b.pressureOpacity },
		{ u"blend"_q, BlendKey(b.blend) },
	};
	if (b.tip == BrushPreset::Tip::Image && !b.tipImage.isNull()) {
		auto bytes = QByteArray();
		auto buffer = QBuffer(&bytes);
		buffer.open(QIODevice::WriteOnly);
		b.tipImage.save(&buffer, "PNG");
		object.insert(
			u"tip_image"_q,
			QString::fromLatin1(bytes.toBase64()));
	}
	return QJsonDocument(object).toJson(QJsonDocument::Indented);
}

std::optional<BrushPreset> ParseBrush(const QByteArray &data) {
	const auto document = QJsonDocument::fromJson(data);
	if (!document.isObject()) {
		return std::nullopt;
	}
	const auto o = document.object();
	if (o.value(u"format"_q).toString() != QString::fromLatin1(kFormat)) {
		return std::nullopt;
	}
	const auto number = [&](const char *key, double fallback, double min, double max) {
		return std::clamp(
			o.value(QString::fromLatin1(key)).toDouble(fallback),
			min,
			max);
	};
	auto b = BrushPreset();
	b.name = o.value(u"name"_q).toString().left(64);
	if (b.name.isEmpty()) {
		b.name = u"Brush"_q;
	}
	b.author = o.value(u"author"_q).toString().left(64);
	b.hardness = number("hardness", 0.9, 0., 1.);
	b.roundness = number("roundness", 1., 0.05, 1.);
	b.angle = number("angle", 0., -360., 360.);
	b.followDirection = o.value(u"follow_direction"_q).toBool();
	b.sizeScale = number("size_scale", 1., 0.02, 8.);
	b.spacing = number("spacing", 0.1, 0.01, 10.);
	b.count = int(number("count", 1, 1, 40));
	b.scatter = number("scatter", 0., 0., 5.);
	b.opacity = number("opacity", 1., 0.02, 1.);
	b.flow = number("flow", 1., 0.01, 1.);
	b.sizeJitter = number("size_jitter", 0., 0., 1.);
	b.angleJitter = number("angle_jitter", 0., 0., 180.);
	b.opacityJitter = number("opacity_jitter", 0., 0., 1.);
	b.hueJitter = number("hue_jitter", 0., 0., 180.);
	b.saturationJitter = number("saturation_jitter", 0., 0., 1.);
	b.valueJitter = number("value_jitter", 0., 0., 1.);
	b.rainbow = number("rainbow", 0., 0., 720.);
	b.taper = number("taper", 0., 0., 1.);
	b.velocity = number("velocity", 0., -1., 1.);
	b.glow = number("glow", 0., 0., 2.);
	b.pressureSize = number("pressure_size", 1., 0., 1.);
	b.pressureOpacity = number("pressure_opacity", 0., 0., 1.);
	b.blend = BlendFromKey(o.value(u"blend"_q).toString());
	const auto tip = o.value(u"tip"_q).toString();
	if (tip == u"image"_q) {
		const auto bytes = QByteArray::fromBase64(
			o.value(u"tip_image"_q).toString().toLatin1());
		auto image = QImage::fromData(bytes);
		if (image.isNull() || image.width() > 1024 || image.height() > 1024) {
			return std::nullopt;
		}
		b.tip = BrushPreset::Tip::Image;
		b.tipImage = image.convertToFormat(
			QImage::Format_ARGB32_Premultiplied);
	} else {
		b.tip = BrushPreset::Tip::Round;
		b.tipImage = RoundTip(b.hardness);
	}
	return b;
}

bool SaveUserBrush(BrushPreset &brush) {
	if (brush.id.isEmpty() || brush.builtin) {
		brush.builtin = false;
		brush.id = u"brush-%1"_q.arg(
			QString::number(base::RandomValue<uint32>(), 16));
	}
	QDir().mkpath(UserBrushesFolder());
	auto file = QSaveFile(
		UserBrushesFolder() + '/' + brush.id + u".xobrush"_q);
	return file.open(QIODevice::WriteOnly)
		&& (file.write(SerializeBrush(brush)) > 0)
		&& file.commit();
}

void RemoveUserBrush(const QString &id) {
	if (!id.isEmpty()) {
		QFile::remove(UserBrushesFolder() + '/' + id + u".xobrush"_q);
	}
}

// Any picture becomes a stamp: dark or opaque pixels make the tip.
std::optional<BrushPreset> BrushFromTipImage(const QString &path) {
	auto image = QImage(path);
	if (image.isNull()) {
		return std::nullopt;
	}
	image = image.scaled(
		256,
		256,
		Qt::KeepAspectRatio,
		Qt::SmoothTransformation
	).convertToFormat(QImage::Format_ARGB32);
	auto result = QImage(
		256,
		256,
		QImage::Format_ARGB32_Premultiplied);
	result.fill(Qt::transparent);
	auto opaque = true;
	for (auto y = 0; y != image.height() && opaque; ++y) {
		const auto line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
		for (auto x = 0; x != image.width(); ++x) {
			if (qAlpha(line[x]) < 250) {
				opaque = false;
				break;
			}
		}
	}
	const auto left = (256 - image.width()) / 2;
	const auto top = (256 - image.height()) / 2;
	for (auto y = 0; y != image.height(); ++y) {
		const auto from = reinterpret_cast<const QRgb*>(image.constScanLine(y));
		const auto to = reinterpret_cast<QRgb*>(result.scanLine(y + top));
		for (auto x = 0; x != image.width(); ++x) {
			const auto pixel = from[x];
			const auto a = opaque
				? (255 - qGray(pixel)) // black on white paper
				: qAlpha(pixel);
			to[x + left] = qRgba(a, a, a, a);
		}
	}
	auto brush = BrushPreset();
	brush.name = QFileInfo(path).completeBaseName().left(64);
	brush.tip = BrushPreset::Tip::Image;
	brush.tipImage = result;
	brush.spacing = 0.25;
	return brush;
}

const BrushPreset *ActiveBrush() {
	const auto &brush = Active().brush;
	return brush ? &*brush : nullptr;
}

void SetActiveBrush(std::optional<BrushPreset> brush) {
	Active().brush = std::move(brush);
	Active().changes.fire({});
}

rpl::producer<> ActiveBrushChanges() {
	return Active().changes.events();
}

namespace {

struct PressureState {
	double pressure = 1.;
	crl::time when = 0;
};

PressureState &Pressure() {
	static auto result = PressureState();
	return result;
}

class PressureFilter final : public QObject {
public:
	using QObject::QObject;

protected:
	bool eventFilter(QObject *watched, QEvent *e) override {
		const auto type = e->type();
		if (type == QEvent::TabletPress || type == QEvent::TabletMove) {
			const auto tablet = static_cast<QTabletEvent*>(e);
			Pressure() = {
				.pressure = std::clamp(double(tablet->pressure()), 0., 1.),
				.when = crl::now(),
			};
		}
		return false; // Qt turns it into mouse events for the scene
	}

};

} // namespace

void TrackPressure(not_null<QWidget*> viewport) {
	viewport->setAttribute(Qt::WA_TabletTracking);
	viewport->installEventFilter(new PressureFilter(viewport));
}

double CurrentPressure() {
	constexpr auto kFresh = crl::time(150);
	const auto &state = Pressure();
	return (state.when && crl::now() - state.when < kFresh)
		? std::max(state.pressure, 0.05)
		: 1.;
}

QPainter::CompositionMode CompositionFor(BrushPreset::Blend blend) {
	using Blend = BrushPreset::Blend;
	switch (blend) {
	case Blend::Multiply: return QPainter::CompositionMode_Multiply;
	case Blend::Screen: return QPainter::CompositionMode_Screen;
	case Blend::Overlay: return QPainter::CompositionMode_Overlay;
	case Blend::Darken: return QPainter::CompositionMode_Darken;
	case Blend::Lighten: return QPainter::CompositionMode_Lighten;
	case Blend::Add: return QPainter::CompositionMode_Plus;
	case Blend::Normal: break;
	}
	return QPainter::CompositionMode_SourceOver;
}

// --- stroke ------------------------------------------------------------------

double StrokeRenderer::random() {
	_seed ^= _seed << 13;
	_seed ^= _seed >> 17;
	_seed ^= _seed << 5;
	return (_seed & 0xFFFFFF) / double(0xFFFFFF);
}

bool StrokeRenderer::active() const {
	return _brush.has_value();
}

double StrokeRenderer::margin() const {
	if (!_brush) {
		return 0.;
	}
	const auto &b = *_brush;
	return _size * (b.sizeScale * 0.75 + b.scatter + b.glow * 1.5) + 4.;
}

const QImage &StrokeRenderer::coloredTip(QColor color, double pixels) {
	color.setAlpha(255);
	const auto key = color.rgb();
	auto i = _colored.find(key);
	if (i == _colored.end()) {
		if (_colored.size() >= kMaxColoredTips) {
			_colored.clear();
		}
		auto image = QImage(_tip.size(), QImage::Format_ARGB32_Premultiplied);
		image.fill(color);
		auto p = QPainter(&image);
		p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
		p.drawImage(0, 0, _tip);
		p.end();
		auto mips = std::vector<QImage>{ std::move(image) };
		while (mips.back().width() > 4) {
			const auto &last = mips.back();
			mips.push_back(last.scaled(
				std::max(last.width() / 2, 1),
				std::max(last.height() / 2, 1),
				Qt::IgnoreAspectRatio,
				Qt::SmoothTransformation));
		}
		i = _colored.emplace(key, std::move(mips)).first;
	}
	const auto &mips = i->second;
	auto level = 0;
	while (level + 1 < int(mips.size())
		&& mips[level + 1].width() >= pixels) {
		++level;
	}
	return mips[level];
}

void StrokeRenderer::begin(
		QPainter *p,
		const BrushPreset &brush,
		QColor color,
		double size,
		QPointF position,
		crl::time time) {
	_p = p;
	_brush = brush;
	_tip = brush.tipImage.isNull() ? RoundTip(brush.hardness) : brush.tipImage;
	_color = color;
	_size = std::max(size, 1.);
	_last = position;
	_lastTime = time;
	_carry = 0.;
	_length = 0.;
	_speed = 0.;
	_direction = 0.;
	_seed = base::RandomValue<uint32>() | 1;
	_pressure = CurrentPressure();
	_colored.clear();
	_placed = false;
	_wash = brush.tipImage.isNull()
		&& brush.count <= 1
		&& brush.hueJitter <= 0.
		&& brush.saturationJitter <= 0.
		&& brush.valueJitter <= 0.
		&& brush.rainbow <= 0.;
}

QRectF StrokeRenderer::finishSingle() {
	if (!_brush || _placed) {
		return QRectF();
	}
	_placed = true;
	return dab(_last, _direction, 0.);
}

void StrokeRenderer::end() {
	_p = nullptr;
	_brush = std::nullopt;
	_colored.clear();
}

QRectF StrokeRenderer::add(
		QPointF position,
		crl::time time,
		double pressure) {
	if (!_brush || !_p) {
		return QRectF();
	}
	_pressure = std::clamp(pressure, 0.05, 1.);
	const auto delta = position - _last;
	const auto distance = std::hypot(delta.x(), delta.y());
	if (distance <= 0.) {
		return QRectF();
	}
	const auto elapsed = std::max(double(time - _lastTime), 1.);
	_speed = _speed * 0.7 + (distance / elapsed) * 0.3;
	_direction = std::atan2(delta.y(), delta.x()) * 180. / kPi;
	const auto &b = *_brush;
	const auto step = std::max(b.spacing * _size * b.sizeScale, 0.6);
	auto result = QRectF();
	if (!_placed) {
		_placed = true;
		result |= dab(_last, _direction, _speed);
	}
	const auto unit = delta / distance;
	auto t = step - _carry;
	while (t <= distance) {
		_length += step;
		result |= dab(_last + unit * t, _direction, _speed);
		t += step;
	}
	_carry = distance - (t - step);
	_last = position;
	_lastTime = time;
	return result;
}

QRectF StrokeRenderer::dab(QPointF position, double direction, double speed) {
	const auto &b = *_brush;
	auto base = _size * b.sizeScale;
	base *= 1. - b.pressureSize * (1. - _pressure);
	if (b.taper > 0.) {
		const auto ramp = b.taper * 10. * _size;
		base *= std::clamp(0.12 + 0.88 * (_length / ramp), 0.12, 1.);
	}
	if (b.velocity != 0.) {
		base *= std::clamp(
			1. - b.velocity * std::min(speed, 3.) / 3.,
			0.2,
			1.8);
	}
	auto result = QRectF();
	const auto jitterColor = (b.hueJitter > 0.)
		|| (b.saturationJitter > 0.)
		|| (b.valueJitter > 0.)
		|| (b.rainbow > 0.);
	for (auto i = 0; i != std::max(b.count, 1); ++i) {
		const auto size = base * (1. - b.sizeJitter * random());
		if (size < 0.4) {
			continue;
		}
		auto offset = QPointF();
		if (b.scatter > 0.) {
			const auto radius = b.scatter * _size * std::sqrt(random());
			const auto angle = random() * 2. * kPi;
			offset = QPointF(std::cos(angle), std::sin(angle)) * radius;
		}
		const auto angle = b.angle
			+ (b.followDirection ? direction : 0.)
			+ (random() * 2. - 1.) * b.angleJitter;
		auto color = _color;
		if (jitterColor) {
			auto hf = 0.f;
			auto sf = 0.f;
			auto vf = 0.f;
			auto af = 0.f;
			color.getHsvF(&hf, &sf, &vf, &af);
			auto h = double(hf);
			auto s = double(sf);
			auto v = double(vf);
			const auto a = double(af);
			if (h < 0.) {
				h = 0.;
				if (b.rainbow > 0. || b.hueJitter > 0.) {
					s = std::max(s, 0.8); // grays get a hue to cycle
					v = std::max(v, 0.85);
				}
			}
			h += (b.rainbow * _length / 100.
				+ (random() * 2. - 1.) * b.hueJitter) / 360.;
			h -= std::floor(h);
			s = std::clamp(s + (random() * 2. - 1.) * b.saturationJitter, 0., 1.);
			v = std::clamp(v + (random() * 2. - 1.) * b.valueJitter, 0., 1.);
			color = QColor::fromHsvF(h, s, v, a);
		}
		const auto alpha = std::clamp(
			b.flow
				* (1. - b.opacityJitter * random())
				* (1. - b.pressureOpacity * (1. - _pressure)),
			0.,
			1.);
		const auto center = position + offset;
		_p->save();
		_p->setOpacity(alpha);
		_p->setRenderHint(QPainter::SmoothPixmapTransform);
		_p->translate(center);
		_p->rotate(angle);
		_p->scale(1., b.roundness);
		const auto world = _p->transform();
		const auto device = world.map(QLineF(0., 0., size, 0.)).length();
		const auto local = QRectF(-size / 2., -size / 2., size, size);
		const auto target = _wash
			? dynamic_cast<QImage*>(_p->device())
			: nullptr;
		if (target
			&& target->format() == QImage::Format_ARGB32_Premultiplied
			&& !_p->hasClipping()) {
			const auto bounds = world.mapRect(local).toAlignedRect()
				.adjusted(-1, -1, 1, 1)
				.intersected(target->rect());
			if (!bounds.isEmpty()) {
				if (_scratch.width() < bounds.width()
					|| _scratch.height() < bounds.height()) {
					_scratch = QImage(
						bounds.size().expandedTo(_scratch.size()),
						QImage::Format_ARGB32_Premultiplied);
				}
				auto q = QPainter(&_scratch);
				q.setCompositionMode(QPainter::CompositionMode_Source);
				q.fillRect(QRect(QPoint(), bounds.size()), Qt::transparent);
				q.setCompositionMode(QPainter::CompositionMode_SourceOver);
				q.setRenderHint(QPainter::SmoothPixmapTransform);
				q.setOpacity(alpha);
				q.setTransform(world
					* QTransform::fromTranslate(-bounds.x(), -bounds.y()));
				q.drawImage(local, coloredTip(color, device));
				q.end();
				for (auto y = 0; y != bounds.height(); ++y) {
					auto to = reinterpret_cast<uint32*>(
						target->scanLine(bounds.y() + y)) + bounds.x();
					const auto from = reinterpret_cast<const uint32*>(
						_scratch.constScanLine(y));
					for (auto x = 0; x != bounds.width(); ++x) {
						if ((from[x] >> 24) > (to[x] >> 24)) {
							to[x] = from[x];
						}
					}
				}
			}
		} else {
			_p->drawImage(local, coloredTip(color, device));
		}
		_p->restore();
		const auto half = size * 0.75;
		result |= QRectF(center.x() - half, center.y() - half, 2 * half, 2 * half);
	}
	return result;
}

QPixmap StrokeRenderer::Finalize(
		QPixmap stroke,
		const BrushPreset &brush,
		QColor color,
		double size) {
	if (stroke.isNull()
		|| (brush.opacity >= 1. && brush.glow <= 0.)) {
		return stroke;
	}
	const auto dpr = stroke.devicePixelRatio();
	auto image = stroke.toImage().convertToFormat(
		QImage::Format_ARGB32_Premultiplied);
	if (brush.glow > 0.) {
		auto halo = QImage(image.size(), QImage::Format_ARGB32_Premultiplied);
		halo.fill(color);
		{
			auto p = QPainter(&halo);
			p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
			p.drawImage(0, 0, image);
		}
		const auto radius = std::clamp(
			int(size * brush.glow * dpr * 0.6),
			2,
			64);
		halo = Blur(std::move(halo), radius);
		auto result = QImage(image.size(), QImage::Format_ARGB32_Premultiplied);
		result.fill(Qt::transparent);
		{
			auto p = QPainter(&result);
			p.drawImage(0, 0, halo);
			p.drawImage(0, 0, halo); // twice, a brighter halo
			// A light core makes the "tube" glow.
			auto core = image;
			{
				auto q = QPainter(&core);
				q.setCompositionMode(QPainter::CompositionMode_SourceAtop);
				q.fillRect(core.rect(), QColor(255, 255, 255, 100));
			}
			p.drawImage(0, 0, core);
		}
		image = std::move(result);
	}
	if (brush.opacity < 1.) {
		auto p = QPainter(&image);
		p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
		p.fillRect(image.rect(), QColor(0, 0, 0, int(brush.opacity * 255)));
	}
	auto result = QPixmap::fromImage(std::move(image));
	result.setDevicePixelRatio(dpr);
	return result;
}

QImage BlurImage(QImage image, int radius) {
	return Blur(std::move(image), radius);
}

QColor PreviewColorFor(const BrushPreset &brush) {
	if (brush.rainbow > 0.) {
		return QColor(235, 64, 80);
	} else if (brush.hueJitter > 5.
		|| brush.saturationJitter > 0.1
		|| brush.valueJitter > 0.2) {
		return QColor(64, 132, 240);
	} else if (brush.glow > 0.) {
		return QColor(30, 190, 255);
	}
	return QColor(24, 24, 28);
}

QImage BrushPreview(
		const BrushPreset &brush,
		QSize size,
		QColor color,
		QColor background) {
	const auto ratio = style::DevicePixelRatio();
	auto layer = QImage(size * ratio, QImage::Format_ARGB32_Premultiplied);
	layer.setDevicePixelRatio(ratio);
	layer.fill(Qt::transparent);
	{
		auto p = QPainter(&layer);
		p.setRenderHint(QPainter::Antialiasing);
		auto renderer = StrokeRenderer();
		const auto width = size.width();
		const auto height = size.height();
		// Fit big stamps and wide scatter into the tile.
		const auto brushSize = std::min({
			height * 0.28,
			height * 0.55 / std::max(brush.sizeScale, 0.01),
			brush.scatter > 0. ? (height * 0.3 / brush.scatter) : height,
		});
		const auto margin = brushSize * (brush.sizeScale * 0.5 + brush.scatter) + 4;
		const auto left = std::min(margin, width / 4.);
		const auto right = width - left;
		const auto point = [&](double t) {
			return QPointF(
				left + (right - left) * t,
				height / 2. + std::sin(t * kPi * 2.) * height * 0.18);
		};
		renderer.begin(&p, brush, color, brushSize, point(0), 0);
		const auto steps = 80;
		for (auto i = 1; i <= steps; ++i) {
			(void)renderer.add(point(i / double(steps)), i * 6);
		}
		renderer.end();
	}
	auto stroke = StrokeRenderer::Finalize(
		QPixmap::fromImage(layer),
		brush,
		color,
		std::min(size.height() * 0.28, size.height() * 0.55 / std::max(brush.sizeScale, 0.01))).toImage();
	auto result = QImage(size * ratio, QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(ratio);
	result.fill(background);
	{
		auto p = QPainter(&result);
		p.setCompositionMode(CompositionFor(brush.blend));
		p.drawImage(QRect(QPoint(), size), stroke);
	}
	return result;
}

} // namespace Xogram::EditorExt
