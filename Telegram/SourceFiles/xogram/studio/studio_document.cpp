// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/studio/studio_document.h"

#include "base/zlib_help.h"
#include "xogram/studio/studio_select.h"
#include "xogram/studio/studio_import.h"

#include <QtCore/QBuffer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QFile>
#include <QtCore/QSaveFile>
#include <QtCore/QXmlStreamReader>
#include <QtCore/QXmlStreamWriter>

#include <cmath>
#include <vector>

namespace Xogram::Studio {
namespace {

constexpr auto kMaxSteps = 100;
constexpr auto kMaxHistoryBytes = qint64(768) * 1024 * 1024;

[[nodiscard]] QImage Blank(QSize size) {
	auto result = QImage(size, QImage::Format_ARGB32_Premultiplied);
	result.fill(Qt::transparent);
	return result;
}

// `image` covers the mask from `at`; the gray of the mask scales it.
void MultiplyByMask(QImage &image, QPoint at, const QImage &mask) {
	const auto w = image.width();
	const auto h = image.height();
	for (auto y = 0; y != h; ++y) {
		const auto my = at.y() + y;
		if (my < 0 || my >= mask.height()) {
			continue;
		}
		auto line = reinterpret_cast<uint32*>(image.scanLine(y));
		const auto m = reinterpret_cast<const uint32*>(mask.constScanLine(my));
		for (auto x = 0; x != w; ++x) {
			const auto mx = at.x() + x;
			if (mx < 0 || mx >= mask.width()) {
				continue;
			}
			const auto k = uint32(qGreen(m[mx]));
			if (k == 255) {
				continue;
			} else if (!k) {
				line[x] = 0;
				continue;
			}
			const auto p = line[x];
			const auto scale = [&](int shift) {
				return ((((p >> shift) & 0xFF) * k + 127) / 255) << shift;
			};
			line[x] = scale(24) | scale(16) | scale(8) | scale(0);
		}
	}
}

[[nodiscard]] QImage OpaqueMask(const QImage &mask, QColor background) {
	auto result = QImage(mask.size(), QImage::Format_ARGB32_Premultiplied);
	result.fill(background);
	auto p = QPainter(&result);
	p.drawImage(0, 0, mask);
	return result;
}

[[nodiscard]] QJsonArray SerializeTransform(const QTransform &m) {
	return QJsonArray{
		m.m11(), m.m12(), m.m13(),
		m.m21(), m.m22(), m.m23(),
		m.m31(), m.m32(), m.m33() };
}

[[nodiscard]] QTransform ParseTransform(const QJsonValue &value) {
	const auto m = value.toArray();
	return (m.size() == 9)
		? QTransform(
			m[0].toDouble(), m[1].toDouble(), m[2].toDouble(),
			m[3].toDouble(), m[4].toDouble(), m[5].toDouble(),
			m[6].toDouble(), m[7].toDouble(), m[8].toDouble())
		: QTransform();
}

[[nodiscard]] QString SerializeShape(const ShapeSpec &spec) {
	return QString::fromUtf8(QJsonDocument(QJsonObject{
		{ u"kind"_q, int(spec.kind) },
		{ u"from"_q, QJsonArray{ spec.from.x(), spec.from.y() } },
		{ u"to"_q, QJsonArray{ spec.to.x(), spec.to.y() } },
		{ u"color"_q, spec.color.name(QColor::HexArgb) },
		{ u"width"_q, spec.width },
		{ u"fill"_q, spec.fill },
		{ u"cornerRadius"_q, spec.cornerRadius },
		{ u"sides"_q, spec.sides },
		{ u"innerRatio"_q, spec.innerRatio },
		{ u"transform"_q, SerializeTransform(spec.transform) },
	}).toJson(QJsonDocument::Compact));
}

[[nodiscard]] std::optional<ShapeSpec> ParseShape(const QString &value) {
	const auto object = QJsonDocument::fromJson(value.toUtf8()).object();
	if (object.isEmpty() || !object.contains(u"kind"_q)) {
		return std::nullopt;
	}
	const auto point = [&](const QString &key) {
		const auto a = object.value(key).toArray();
		return (a.size() == 2)
			? QPointF(a[0].toDouble(), a[1].toDouble())
			: QPointF();
	};
	auto result = ShapeSpec();
	result.kind = ShapeSpec::Kind(std::clamp(object.value(u"kind"_q).toInt(), 0, 6));
	result.from = point(u"from"_q);
	result.to = point(u"to"_q);
	result.color = QColor(object.value(u"color"_q).toString());
	result.width = std::clamp(object.value(u"width"_q).toDouble(6.), 0.5, 2000.);
	result.fill = object.value(u"fill"_q).toBool();
	result.cornerRadius = std::clamp(object.value(u"cornerRadius"_q).toDouble(16.), 0., 500.);
	result.sides = std::clamp(object.value(u"sides"_q).toInt(5), 3, 24);
	result.innerRatio = std::clamp(object.value(u"innerRatio"_q).toDouble(0.45), 0.1, 0.9);
	result.transform = ParseTransform(object.value(u"transform"_q));
	return result;
}

[[nodiscard]] QString SerializeLayerStyle(const LayerStyle &s) {
	return QString::fromUtf8(QJsonDocument(QJsonObject{
		{ u"se"_q, s.strokeEnabled },
		{ u"sw"_q, s.strokeWidth },
		{ u"sc"_q, s.strokeColor.name(QColor::HexArgb) },
		{ u"sp"_q, int(s.strokePosition) },
		{ u"de"_q, s.dropShadowEnabled },
		{ u"dc"_q, s.dropShadowColor.name(QColor::HexArgb) },
		{ u"dx"_q, s.dropShadowOffsetX },
		{ u"dy"_q, s.dropShadowOffsetY },
		{ u"db"_q, s.dropShadowBlur },
		{ u"do"_q, s.dropShadowOpacity },
		{ u"ge"_q, s.outerGlowEnabled },
		{ u"gc"_q, s.outerGlowColor.name(QColor::HexArgb) },
		{ u"gr"_q, s.outerGlowRadius },
		{ u"go"_q, s.outerGlowOpacity },
		{ u"ce"_q, s.colorOverlayEnabled },
		{ u"cc"_q, s.colorOverlayColor.name(QColor::HexArgb) },
		{ u"co"_q, s.colorOverlayOpacity },
	}).toJson(QJsonDocument::Compact));
}

[[nodiscard]] LayerStyle ParseLayerStyle(const QString &value) {
	auto s = LayerStyle();
	const auto obj = QJsonDocument::fromJson(value.toUtf8()).object();
	if (obj.isEmpty()) {
		return s;
	}
	s.strokeEnabled = obj.value(u"se"_q).toBool();
	s.strokeWidth = std::clamp(obj.value(u"sw"_q).toInt(6), 0, 80);
	if (const auto c = QColor(obj.value(u"sc"_q).toString()); c.isValid()) {
		s.strokeColor = c;
	}
	s.strokePosition = LayerStyle::StrokePosition(
		std::clamp(obj.value(u"sp"_q).toInt(0), 0, 2));
	s.dropShadowEnabled = obj.value(u"de"_q).toBool();
	if (const auto c = QColor(obj.value(u"dc"_q).toString()); c.isValid()) {
		s.dropShadowColor = c;
	}
	s.dropShadowOffsetX = std::clamp(obj.value(u"dx"_q).toInt(0), -200, 200);
	s.dropShadowOffsetY = std::clamp(obj.value(u"dy"_q).toInt(6), -200, 200);
	s.dropShadowBlur = std::clamp(obj.value(u"db"_q).toInt(10), 0, 80);
	s.dropShadowOpacity = std::clamp(obj.value(u"do"_q).toDouble(0.55), 0., 1.);
	s.outerGlowEnabled = obj.value(u"ge"_q).toBool();
	if (const auto c = QColor(obj.value(u"gc"_q).toString()); c.isValid()) {
		s.outerGlowColor = c;
	}
	s.outerGlowRadius = std::clamp(obj.value(u"gr"_q).toInt(12), 0, 80);
	s.outerGlowOpacity = std::clamp(obj.value(u"go"_q).toDouble(0.75), 0., 1.);
	s.colorOverlayEnabled = obj.value(u"ce"_q).toBool();
	if (const auto c = QColor(obj.value(u"cc"_q).toString()); c.isValid()) {
		s.colorOverlayColor = c;
	}
	s.colorOverlayOpacity = std::clamp(obj.value(u"co"_q).toDouble(0.5), 0., 1.);
	return s;
}

// Fast O(W*H) Felzenszwalb-Huttenlocher exact squared Euclidean distance transform.
constexpr float kDtInf = 1e12f;

void Dt1d(const float *f, float *d, int n, int *v, float *z) {
	int k = 0;
	v[0] = 0;
	z[0] = -kDtInf;
	z[1] = kDtInf;
	for (int q = 1; q < n; ++q) {
		float s = ((f[q] + float(q * q)) - (f[v[k]] + float(v[k] * v[k])))
			/ float(2 * q - 2 * v[k]);
		while (k > 0 && s <= z[k]) {
			--k;
			s = ((f[q] + float(q * q)) - (f[v[k]] + float(v[k] * v[k])))
				/ float(2 * q - 2 * v[k]);
		}
		++k;
		v[k] = q;
		z[k] = s;
		z[k + 1] = kDtInf;
	}
	k = 0;
	for (int q = 0; q < n; ++q) {
		while (z[k + 1] < float(q)) {
			++k;
		}
		const float dx = float(q - v[k]);
		d[q] = dx * dx + f[v[k]];
	}
}

[[nodiscard]] std::vector<float> ComputeEdt2d(
		const std::vector<uint8_t> &alpha,
		int w,
		int h,
		bool fromOpaque) {
	const auto n = size_t(w) * size_t(h);
	auto grid = std::vector<float>(n, kDtInf);
	for (size_t i = 0; i != n; ++i) {
		const bool isFeature = fromOpaque ? (alpha[i] >= 96) : (alpha[i] < 96);
		if (isFeature) {
			grid[i] = 0.f;
		}
	}
	const int maxDim = std::max(w, h);
	auto f = std::vector<float>(maxDim);
	auto d = std::vector<float>(maxDim);
	auto v = std::vector<int>(maxDim);
	auto z = std::vector<float>(maxDim + 1);

	// Transform along columns
	for (int x = 0; x < w; ++x) {
		for (int y = 0; y < h; ++y) {
			f[y] = grid[size_t(y) * w + x];
		}
		Dt1d(f.data(), d.data(), h, v.data(), z.data());
		for (int y = 0; y < h; ++y) {
			grid[size_t(y) * w + x] = d[y];
		}
	}
	// Transform along rows
	for (int y = 0; y < h; ++y) {
		const size_t row = size_t(y) * w;
		Dt1d(&grid[row], d.data(), w, v.data(), z.data());
		for (int x = 0; x < w; ++x) {
			grid[row + x] = std::sqrt(std::max(0.f, d[x]));
		}
	}
	return grid;
}

// Fast 3-pass separable box blur on single-channel alpha buffer (near-Gaussian).
[[nodiscard]] std::vector<uint8_t> BlurAlpha(
		const std::vector<uint8_t> &src,
		int w,
		int h,
		int radius) {
	if (radius <= 0 || w <= 0 || h <= 0) {
		return src;
	}
	auto cur = src;
	auto tmp = std::vector<uint8_t>(src.size(), 0);
	const int r = std::clamp(int(std::lround(radius * 0.55)), 1, 64);
	const int div = 2 * r + 1;

	for (int pass = 0; pass != 3; ++pass) {
		// Horizontal
		for (int y = 0; y < h; ++y) {
			const size_t row = size_t(y) * w;
			int acc = int(cur[row]) * (r + 1);
			for (int k = 1; k <= r; ++k) {
				acc += int(cur[row + std::min(k, w - 1)]);
			}
			for (int x = 0; x < w; ++x) {
				tmp[row + x] = uint8_t(acc / div);
				const int addIdx = std::min(x + r + 1, w - 1);
				const int remIdx = std::max(x - r, 0);
				acc += int(cur[row + addIdx]) - int(cur[row + remIdx]);
			}
		}
		// Vertical
		for (int x = 0; x < w; ++x) {
			int acc = int(tmp[x]) * (r + 1);
			for (int k = 1; k <= r; ++k) {
				acc += int(tmp[size_t(std::min(k, h - 1)) * w + x]);
			}
			for (int y = 0; y < h; ++y) {
				cur[size_t(y) * w + x] = uint8_t(acc / div);
				const int addIdx = std::min(y + r + 1, h - 1);
				const int remIdx = std::max(y - r, 0);
				acc += int(tmp[size_t(addIdx) * w + x]) - int(tmp[size_t(remIdx) * w + x]);
			}
		}
	}
	return cur;
}

[[nodiscard]] QImage TintAlphaMask(
		const std::vector<uint8_t> &mask,
		int w,
		int h,
		QColor color,
		double opacity,
		double boost = 1.) {
	auto out = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
	const int cr = color.red();
	const int cg = color.green();
	const int cb = color.blue();
	const double scale = std::clamp(opacity, 0., 1.) * color.alphaF();
	for (int y = 0; y < h; ++y) {
		auto *dst = reinterpret_cast<QRgb*>(out.scanLine(y));
		const size_t row = size_t(y) * w;
		for (int x = 0; x < w; ++x) {
			const uint8_t m = mask[row + x];
			if (!m) {
				dst[x] = 0;
				continue;
			}
			const int a = std::clamp(int(std::lround(std::min(255., m * boost) * scale)), 0, 255);
			dst[x] = qRgba((cr * a + 127) / 255, (cg * a + 127) / 255, (cb * a + 127) / 255, a);
		}
	}
	return out;
}

[[nodiscard]] QString SerializeText(const TextSpec &spec) {
	const auto &m = spec.transform;
	return QString::fromUtf8(QJsonDocument(QJsonObject{
		{ u"text"_q, spec.text },
		{ u"family"_q, spec.family },
		{ u"size"_q, spec.size },
		{ u"bold"_q, spec.bold },
		{ u"italic"_q, spec.italic },
		{ u"color"_q, spec.color.name(QColor::HexArgb) },
		{ u"align"_q, spec.align },
		{ u"transform"_q, QJsonArray{
			m.m11(), m.m12(), m.m13(),
			m.m21(), m.m22(), m.m23(),
			m.m31(), m.m32(), m.m33() } },
	}).toJson(QJsonDocument::Compact));
}

[[nodiscard]] std::optional<TextSpec> ParseText(const QString &value) {
	const auto object = QJsonDocument::fromJson(value.toUtf8()).object();
	if (object.isEmpty() || !object.contains(u"text"_q)) {
		return std::nullopt;
	}
	auto result = TextSpec();
	result.text = object.value(u"text"_q).toString();
	result.family = object.value(u"family"_q).toString();
	result.size = std::clamp(object.value(u"size"_q).toDouble(48.), 1., 2000.);
	result.bold = object.value(u"bold"_q).toBool();
	result.italic = object.value(u"italic"_q).toBool();
	result.color = QColor(object.value(u"color"_q).toString());
	result.align = std::clamp(object.value(u"align"_q).toInt(), 0, 2);
	const auto m = object.value(u"transform"_q).toArray();
	if (m.size() == 9) {
		result.transform = QTransform(
			m[0].toDouble(), m[1].toDouble(), m[2].toDouble(),
			m[3].toDouble(), m[4].toDouble(), m[5].toDouble(),
			m[6].toDouble(), m[7].toDouble(), m[8].toDouble());
	}
	return result;
}

void Blit(QImage &target, QPoint at, const QImage &source) {
	auto p = QPainter(&target);
	p.setCompositionMode(QPainter::CompositionMode_Source);
	p.drawImage(at, source);
}

[[nodiscard]] QString OraOperation(Blend blend) {
	switch (blend) {
	case Blend::Normal: return u"svg:src-over"_q;
	case Blend::Multiply: return u"svg:multiply"_q;
	case Blend::Screen: return u"svg:screen"_q;
	case Blend::Overlay: return u"svg:overlay"_q;
	case Blend::Darken: return u"svg:darken"_q;
	case Blend::Lighten: return u"svg:lighten"_q;
	case Blend::ColorDodge: return u"svg:color-dodge"_q;
	case Blend::ColorBurn: return u"svg:color-burn"_q;
	case Blend::HardLight: return u"svg:hard-light"_q;
	case Blend::SoftLight: return u"svg:soft-light"_q;
	case Blend::Difference: return u"svg:difference"_q;
	case Blend::Exclusion: return u"svg:exclusion"_q;
	case Blend::Add: return u"svg:plus"_q;
	}
	return u"svg:src-over"_q;
}

[[nodiscard]] Blend OraBlend(const QString &operation) {
	for (auto i = 0; i != kBlendCount; ++i) {
		if (OraOperation(Blend(i)) == operation) {
			return Blend(i);
		}
	}
	return Blend::Normal;
}

[[nodiscard]] QByteArray Png(const QImage &image) {
	auto result = QByteArray();
	auto buffer = QBuffer(&result);
	buffer.open(QIODevice::WriteOnly);
	image.convertToFormat(QImage::Format_ARGB32).save(&buffer, "PNG");
	return result;
}

} // namespace

QString BlendName(Blend blend) {
	switch (blend) {
	case Blend::Normal: return u"Normal"_q;
	case Blend::Multiply: return u"Multiply"_q;
	case Blend::Screen: return u"Screen"_q;
	case Blend::Overlay: return u"Overlay"_q;
	case Blend::Darken: return u"Darken"_q;
	case Blend::Lighten: return u"Lighten"_q;
	case Blend::ColorDodge: return u"Color dodge"_q;
	case Blend::ColorBurn: return u"Color burn"_q;
	case Blend::HardLight: return u"Hard light"_q;
	case Blend::SoftLight: return u"Soft light"_q;
	case Blend::Difference: return u"Difference"_q;
	case Blend::Exclusion: return u"Exclusion"_q;
	case Blend::Add: return u"Add"_q;
	}
	return QString();
}

QPainter::CompositionMode BlendMode(Blend blend) {
	using Mode = QPainter::CompositionMode;
	switch (blend) {
	case Blend::Normal: return Mode::CompositionMode_SourceOver;
	case Blend::Multiply: return Mode::CompositionMode_Multiply;
	case Blend::Screen: return Mode::CompositionMode_Screen;
	case Blend::Overlay: return Mode::CompositionMode_Overlay;
	case Blend::Darken: return Mode::CompositionMode_Darken;
	case Blend::Lighten: return Mode::CompositionMode_Lighten;
	case Blend::ColorDodge: return Mode::CompositionMode_ColorDodge;
	case Blend::ColorBurn: return Mode::CompositionMode_ColorBurn;
	case Blend::HardLight: return Mode::CompositionMode_HardLight;
	case Blend::SoftLight: return Mode::CompositionMode_SoftLight;
	case Blend::Difference: return Mode::CompositionMode_Difference;
	case Blend::Exclusion: return Mode::CompositionMode_Exclusion;
	case Blend::Add: return Mode::CompositionMode_Plus;
	}
	return Mode::CompositionMode_SourceOver;
}

Document::Document(QSize size, QColor background)
: _size(size.expandedTo(QSize(1, 1))) {
	auto image = Blank(_size);
	if (background.alpha() > 0) {
		image.fill(background);
		_layers.push_back(makeLayer(u"Background"_q, image));
		_layers.push_back(makeLayer(u"Layer 1"_q, Blank(_size)));
	} else {
		_layers.push_back(makeLayer(u"Layer 1"_q, image));
	}
	_active = int(_layers.size()) - 1;
}

Document::Document(QImage image)
: _size(image.size().expandedTo(QSize(1, 1))) {
	// Like Photoshop: the photo is the layer being worked on.
	_layers.push_back(makeLayer(
		u"Background"_q,
		image.convertToFormat(QImage::Format_ARGB32_Premultiplied)));
	_active = 0;
}

Layer Document::makeLayer(const QString &name, QImage image) {
	if (image.isNull() || image.size() != _size) {
		auto blank = Blank(_size);
		if (!image.isNull()) {
			auto p = QPainter(&blank);
			p.drawImage(0, 0, image);
		}
		image = std::move(blank);
	}
	return Layer{
		.id = _nextId++,
		.name = name,
		.image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied),
	};
}

Layer *Document::active() {
	return (_active >= 0 && _active < int(_layers.size()))
		? &_layers[_active]
		: nullptr;
}

PixelsTarget Document::activeTarget() const {
	if (_active < 0 || _active >= int(_layers.size())) {
		return PixelsTarget(0);
	}
	const auto &layer = _layers[_active];
	return PixelsTarget(layer.id, _editMask && !layer.mask.isNull());
}

QImage *Document::pixels(PixelsTarget target) {
	const auto i = indexOf(target.layerId);
	if (i < 0) {
		return nullptr;
	}
	auto &layer = _layers[i];
	if (target.mask) {
		return layer.mask.isNull() ? nullptr : &layer.mask;
	}
	return &layer.image;
}

QImage *Document::activePixels() {
	return pixels(activeTarget());
}

bool Document::editingMask() const {
	return activeTarget().mask;
}

void Document::setEditingMask(bool editing) {
	if (_editMask != editing) {
		_editMask = editing;
		_layersChanged.fire({});
		_repaints.fire(QRect());
	}
}

void Document::addMask(bool fromSelection) {
	const auto layer = active();
	if (!layer || !layer->mask.isNull()) {
		return;
	}
	auto mask = QImage(_size, QImage::Format_ARGB32_Premultiplied);
	if (fromSelection && !_selection.isEmpty()) {
		mask.fill(Qt::black);
		auto p = QPainter(&mask);
		p.setRenderHint(QPainter::Antialiasing);
		p.fillPath(_selection, Qt::white);
	} else {
		mask.fill(Qt::white);
	}
	const auto id = layer->id;
	const auto apply = [=](QImage value, bool edit) {
		const auto i = indexOf(id);
		if (i < 0) {
			return;
		}
		_layers[i].mask = value;
		_layers[i].maskEnabled = true;
		_editMask = edit;
		structureChanged();
	};
	apply(mask, true);
	push({
		.name = u"Add mask"_q,
		.undo = [=] { apply(QImage(), false); },
		.redo = [=] { apply(mask, true); },
		.bytes = mask.sizeInBytes(),
	});
}

void Document::removeMask(bool apply) {
	const auto layer = active();
	if (!layer || layer->mask.isNull()) {
		return;
	}
	const auto before = *layer;
	auto after = before;
	if (apply && before.maskEnabled) {
		MultiplyByMask(after.image, QPoint(), after.mask);
	}
	after.mask = QImage();
	const auto id = layer->id;
	const auto set = [=](const Layer &state) {
		const auto i = indexOf(id);
		if (i < 0) {
			return;
		}
		_layers[i].image = state.image;
		_layers[i].mask = state.mask;
		_layers[i].maskEnabled = state.maskEnabled;
		_editMask = false;
		structureChanged();
	};
	set(after);
	push({
		.name = apply ? u"Apply mask"_q : u"Delete mask"_q,
		.undo = [=] { set(before); },
		.redo = [=] { set(after); },
		.bytes = before.mask.sizeInBytes() + (apply
			? (before.image.sizeInBytes() * 2)
			: 0),
	});
}

void Document::setActive(int index) {
	index = std::clamp(index, 0, int(_layers.size()) - 1);
	if (_active != index) {
		_active = index;
		_editMask = false;
		_layersChanged.fire({});
	}
}

int Document::indexOf(int id) const {
	for (auto i = 0; i != int(_layers.size()); ++i) {
		if (_layers[i].id == id) {
			return i;
		}
	}
	return -1;
}

QString Document::nextLayerName() const {
	for (auto i = int(_layers.size());; ++i) {
		const auto name = u"Layer %1"_q.arg(i);
		if (ranges::none_of(_layers, [&](const Layer &l) {
			return l.name == name;
		})) {
			return name;
		}
	}
}

void Document::invalidateStyleCache(int layerId) const {
	if (layerId <= 0) {
		_styleCache.clear();
	} else {
		_styleCache.erase(layerId);
	}
}

const QImage &Document::styledLayerImage(const Layer &layer) const {
	auto &entry = _styleCache[layer.id];
	const auto imgKey = layer.image.cacheKey();
	const auto maskKey = layer.mask.isNull() ? 0 : layer.mask.cacheKey();
	const auto masked = !layer.mask.isNull() && layer.maskEnabled;
	if (!entry.rendered.isNull()
		&& entry.rendered.size() == layer.image.size()
		&& entry.style == layer.style
		&& entry.imageKey == imgKey
		&& entry.maskKey == maskKey
		&& entry.maskEnabled == masked) {
		return entry.rendered;
	}
	auto base = layer.image;
	if (masked) {
		MultiplyByMask(base, QPoint(), layer.mask);
	}
	entry.rendered = RenderLayerStyle(base, layer.style);
	entry.style = layer.style;
	entry.imageKey = imgKey;
	entry.maskKey = maskKey;
	entry.maskEnabled = masked;
	return entry.rendered;
}

void Document::setLayerStylePreview(int layerId, const LayerStyle &style) {
	const auto i = indexOf(layerId);
	if (i < 0) {
		return;
	}
	_layers[i].style = style;
	invalidateStyleCache(layerId);
	_repaints.fire(QRect());
}

void Document::setStickerStyle(const LayerStyle &style) {
	if (_stickerStyle == style) {
		return;
	}
	_stickerStyle = style;
	_repaints.fire(QRect());
}

int Document::activeStylePadding() const {
	int pad = LayerStylePadding(_stickerStyle);
	if (_active >= 0 && _active < int(_layers.size())) {
		pad += LayerStylePadding(_layers[_active].style);
	}
	return pad;
}

void Document::structureChanged() {
	invalidateStyleCache();
	_active = std::clamp(_active, 0, int(_layers.size()) - 1);
	_layersChanged.fire({});
	_repaints.fire(QRect());
}

void Document::push(Step step) {
	if (_position < int(_steps.size())) {
		_steps.erase(_steps.begin() + _position, _steps.end());
		if (_savedPosition > _position) {
			_savedPosition = -1;
		}
	}
	_steps.push_back(std::move(step));
	_position = int(_steps.size());
	auto bytes = qint64(0);
	for (const auto &s : _steps) {
		bytes += s.bytes;
	}
	while (_steps.size() > 1
		&& (int(_steps.size()) > kMaxSteps || bytes > kMaxHistoryBytes)) {
		bytes -= _steps.front().bytes;
		_steps.erase(_steps.begin());
		--_position;
		--_savedPosition;
	}
	_layersChanged.fire({});
}

QFont TextFont(const TextSpec &spec) {
	auto result = QFont();
	if (!spec.family.isEmpty()) {
		result.setFamily(spec.family);
	}
	result.setPixelSize(std::max(int(std::round(spec.size)), 1));
	result.setBold(spec.bold);
	result.setItalic(spec.italic);
	return result;
}

[[nodiscard]] int TextFlags(const TextSpec &spec) {
	return Qt::AlignTop | ((spec.align == 1)
		? Qt::AlignHCenter
		: (spec.align == 2)
		? Qt::AlignRight
		: Qt::AlignLeft);
}

QRectF TextLocalRect(const TextSpec &spec) {
	const auto metrics = QFontMetricsF(TextFont(spec));
	const auto text = spec.text.isEmpty() ? u" "_q : spec.text;
	const auto rect = metrics.boundingRect(
		QRectF(0., 0., 1e6, 1e6),
		Qt::AlignLeft | Qt::AlignTop,
		text);
	return QRectF(0., 0., rect.width(), rect.height());
}

QRectF TextBounds(const TextSpec &spec) {
	const auto margin = spec.size * 0.25 + 2.;
	return spec.transform.map(QPolygonF(TextLocalRect(spec).marginsAdded(
		{ margin, margin, margin, margin }))).boundingRect();
}

QImage RenderText(const TextSpec &spec, QSize size) {
	auto result = Blank(size);
	if (spec.text.isEmpty()) {
		return result;
	}
	auto p = QPainter(&result);
	p.setRenderHint(QPainter::Antialiasing);
	p.setRenderHint(QPainter::TextAntialiasing);
	p.setTransform(spec.transform);
	p.setFont(TextFont(spec));
	p.setPen(spec.color);
	p.drawText(TextLocalRect(spec), TextFlags(spec), spec.text);
	return result;
}

int LayerStylePadding(const LayerStyle &style) {
	if (!style.active()) {
		return 0;
	}
	int pad = 0;
	if (style.strokeEnabled && style.strokeWidth > 0) {
		pad = std::max(pad, style.strokeWidth + 2);
	}
	if (style.outerGlowEnabled && style.outerGlowRadius > 0 && style.outerGlowOpacity > 0.) {
		pad = std::max(pad, style.outerGlowRadius * 2 + 4);
	}
	if (style.dropShadowEnabled && style.dropShadowOpacity > 0.) {
		const int off = std::max(std::abs(style.dropShadowOffsetX), std::abs(style.dropShadowOffsetY));
		pad = std::max(pad, off + style.dropShadowBlur * 2 + 4);
	}
	return pad;
}

QImage RenderLayerStyle(const QImage &source, const LayerStyle &style) {
	if (source.isNull() || !style.active()) {
		return source;
	}
	auto base = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	const int w = base.width();
	const int h = base.height();
	if (w <= 0 || h <= 0) {
		return base;
	}

	// Extract raw alpha channel once for all outer/inner silhouette effects.
	const bool needAlpha = (style.strokeEnabled && style.strokeWidth > 0)
		|| (style.dropShadowEnabled && style.dropShadowOpacity > 0.)
		|| (style.outerGlowEnabled && style.outerGlowRadius > 0 && style.outerGlowOpacity > 0.);
	auto alpha = std::vector<uint8_t>();
	bool hasAnyAlpha = false;
	if (needAlpha) {
		alpha.resize(size_t(w) * size_t(h));
		for (int y = 0; y < h; ++y) {
			const auto *line = reinterpret_cast<const QRgb*>(base.constScanLine(y));
			const size_t row = size_t(y) * w;
			for (int x = 0; x < w; ++x) {
				const uint8_t a = uint8_t(qAlpha(line[x]));
				alpha[row + x] = a;
				if (a > 0) {
					hasAnyAlpha = true;
				}
			}
		}
	}

	// Color Overlay on base pixels (non-destructive tint).
	if (style.colorOverlayEnabled && style.colorOverlayOpacity > 0.) {
		auto p = QPainter(&base);
		p.setCompositionMode(QPainter::CompositionMode_SourceAtop);
		p.setOpacity(std::clamp(style.colorOverlayOpacity, 0., 1.));
		p.fillRect(base.rect(), style.colorOverlayColor);
	}

	if (!needAlpha || !hasAnyAlpha) {
		return base;
	}

	auto out = Blank(base.size());
	auto p = QPainter(&out);
	p.setCompositionMode(QPainter::CompositionMode_SourceOver);

	// 1. Drop Shadow (bottommost)
	if (style.dropShadowEnabled && style.dropShadowOpacity > 0.) {
		const auto blurred = (style.dropShadowBlur > 0)
			? BlurAlpha(alpha, w, h, style.dropShadowBlur)
			: alpha;
		const auto shadowImg = TintAlphaMask(
			blurred,
			w,
			h,
			style.dropShadowColor,
			style.dropShadowOpacity);
		p.drawImage(style.dropShadowOffsetX, style.dropShadowOffsetY, shadowImg);
	}

	// 2. Outer Glow
	if (style.outerGlowEnabled && style.outerGlowRadius > 0 && style.outerGlowOpacity > 0.) {
		const auto blurred = BlurAlpha(alpha, w, h, style.outerGlowRadius);
		const auto glowImg = TintAlphaMask(
			blurred,
			w,
			h,
			style.outerGlowColor,
			style.outerGlowOpacity,
			1.55);
		p.drawImage(0, 0, glowImg);
	}

	// 3. Outside Stroke (or outside half of Center Stroke)
	const bool hasStroke = style.strokeEnabled && style.strokeWidth > 0;
	const double outerStrokeW = hasStroke
		? ((style.strokePosition == LayerStyle::StrokePosition::Outside)
			? double(style.strokeWidth)
			: (style.strokePosition == LayerStyle::StrokePosition::Center)
			? (style.strokeWidth * 0.5)
			: 0.)
		: 0.;
	const double innerStrokeW = hasStroke
		? ((style.strokePosition == LayerStyle::StrokePosition::Inside)
			? double(style.strokeWidth)
			: (style.strokePosition == LayerStyle::StrokePosition::Center)
			? (style.strokeWidth * 0.5)
			: 0.)
		: 0.;

	if (outerStrokeW > 0.) {
		const auto dist = ComputeEdt2d(alpha, w, h, true);
		auto strokeMask = std::vector<uint8_t>(size_t(w) * size_t(h), 0);
		for (size_t i = 0; i != strokeMask.size(); ++i) {
			const double cov = std::clamp(outerStrokeW + 0.5 - double(dist[i]), 0., 1.);
			if (cov > 0.) {
				strokeMask[i] = uint8_t(std::lround(cov * 255.));
			}
		}
		p.drawImage(0, 0, TintAlphaMask(strokeMask, w, h, style.strokeColor, 1.));
	}

	// 4. Inside Stroke clipped onto base pixels
	if (innerStrokeW > 0.) {
		const auto dist = ComputeEdt2d(alpha, w, h, false);
		auto strokeMask = std::vector<uint8_t>(size_t(w) * size_t(h), 0);
		for (size_t i = 0; i != strokeMask.size(); ++i) {
			if (!alpha[i]) {
				continue;
			}
			const double cov = std::clamp(innerStrokeW + 0.5 - double(dist[i]), 0., 1.);
			if (cov > 0.) {
				strokeMask[i] = uint8_t(std::lround(cov * 255.));
			}
		}
		auto bp = QPainter(&base);
		bp.setCompositionMode(QPainter::CompositionMode_SourceAtop);
		bp.drawImage(0, 0, TintAlphaMask(strokeMask, w, h, style.strokeColor, 1.));
	}

	// 5. Base layer pixels on top
	p.drawImage(0, 0, base);
	p.end();
	return out;
}

QPainterPath ShapePath(const ShapeSpec &spec) {
	auto path = QPainterPath();
	using Kind = ShapeSpec::Kind;
	const auto box = QRectF(spec.from, spec.to).normalized();
	if (spec.kind == Kind::Line) {
		path.moveTo(spec.from);
		path.lineTo(spec.to);
	} else if (spec.kind == Kind::Ellipse) {
		path.addEllipse(box);
	} else if (spec.kind == Kind::RoundedRect) {
		const auto rad = std::min({
			std::max(0., spec.cornerRadius),
			box.width() * 0.5,
			box.height() * 0.5,
		});
		path.addRoundedRect(box, rad, rad);
	} else if (spec.kind == Kind::Polygon) {
		const int n = std::clamp(spec.sides, 3, 24);
		const auto c = box.center();
		const auto rx = box.width() * 0.5;
		const auto ry = box.height() * 0.5;
		if (rx > 0.1 && ry > 0.1) {
			auto poly = QPolygonF();
			poly.reserve(n);
			for (int i = 0; i < n; ++i) {
				const double a = -M_PI * 0.5 + (2.0 * M_PI * i) / n;
				poly.append(QPointF(c.x() + std::cos(a) * rx, c.y() + std::sin(a) * ry));
			}
			path.addPolygon(poly);
			path.closeSubpath();
		}
	} else if (spec.kind == Kind::Star) {
		const int n = std::clamp(spec.sides, 3, 24);
		const auto c = box.center();
		const auto rx = box.width() * 0.5;
		const auto ry = box.height() * 0.5;
		const double ratio = std::clamp(spec.innerRatio, 0.15, 0.85);
		if (rx > 0.1 && ry > 0.1) {
			auto poly = QPolygonF();
			poly.reserve(n * 2);
			for (int i = 0; i < n * 2; ++i) {
				const double a = -M_PI * 0.5 + (M_PI * i) / n;
				const double scale = (i % 2 == 0) ? 1.0 : ratio;
				poly.append(QPointF(
					c.x() + std::cos(a) * rx * scale,
					c.y() + std::sin(a) * ry * scale));
			}
			path.addPolygon(poly);
			path.closeSubpath();
		}
	} else if (spec.kind == Kind::Arrow) {
		const auto d = spec.to - spec.from;
		const double len = std::hypot(d.x(), d.y());
		if (len > 1.0) {
			const auto u = QPointF(d.x() / len, d.y() / len);
			const auto n = QPointF(-u.y(), u.x());
			if (spec.fill) {
				const double hl = std::clamp(len * 0.34, spec.width * 2.2, len * 0.65);
				const double hw = std::max(hl * 0.58, spec.width * 1.4);
				const double sw = std::max(hw * 0.42, spec.width * 0.55);
				const auto neck = spec.to - u * hl;
				auto poly = QPolygonF{
					spec.from + n * sw,
					neck + n * sw,
					neck + n * hw,
					spec.to,
					neck - n * hw,
					neck - n * sw,
					spec.from - n * sw,
				};
				path.addPolygon(poly);
				path.closeSubpath();
			} else {
				const double hl = std::clamp(len * 0.28, spec.width * 2.5, len * 0.5);
				const double hw = hl * 0.55;
				const auto neck = spec.to - u * hl;
				path.moveTo(spec.from);
				path.lineTo(spec.to);
				path.moveTo(neck + n * hw);
				path.lineTo(spec.to);
				path.lineTo(neck - n * hw);
			}
		}
	} else {
		path.addRect(box);
	}
	return spec.transform.map(path);
}

[[nodiscard]] bool Filled(const ShapeSpec &spec) {
	return spec.fill && spec.kind != ShapeSpec::Kind::Line;
}

QImage RenderShape(const ShapeSpec &spec, QSize size) {
	auto result = Blank(size);
	auto p = QPainter(&result);
	p.setRenderHint(QPainter::Antialiasing);
	if (Filled(spec)) {
		p.setPen(Qt::NoPen);
		p.setBrush(spec.color);
	} else {
		auto pen = QPen(spec.color, spec.width);
		pen.setCapStyle(Qt::RoundCap);
		pen.setJoinStyle(Qt::RoundJoin);
		p.setPen(pen);
		p.setBrush(Qt::NoBrush);
	}
	p.drawPath(ShapePath(spec));
	return result;
}

bool ShapeHit(const ShapeSpec &spec, QPointF point) {
	const auto path = ShapePath(spec);
	if (Filled(spec)) {
		return path.contains(point);
	}
	auto stroker = QPainterPathStroker();
	stroker.setWidth(spec.width + 8.);
	return stroker.createStroke(path).contains(point);
}

int Document::addVectorLayer(
		QString name,
		VectorState state,
		const QString &what) {
	const auto at = std::min(_active + 1, int(_layers.size()));
	auto layer = makeLayer(name.isEmpty() ? nextLayerName() : name, QImage());
	const auto id = layer.id;
	_layers.insert(_layers.begin() + at, layer);
	applyVector(id, state);
	layer = _layers[at];
	_layers.erase(_layers.begin() + at);
	const auto redo = [=] {
		_layers.insert(_layers.begin() + at, layer);
		_active = at;
		_editMask = false;
		structureChanged();
	};
	redo();
	push({
		.name = what,
		.undo = [=] {
			const auto i = indexOf(id);
			if (i >= 0) {
				_layers.erase(_layers.begin() + i);
				_active = std::max(i - 1, 0);
				structureChanged();
			}
		},
		.redo = redo,
		.bytes = layer.image.sizeInBytes(),
	});
	return id;
}

int Document::addTextLayer(TextSpec spec) {
	const auto name = spec.text.section('\n', 0, 0).trimmed().left(24);
	return addVectorLayer(name, { .text = spec }, u"Text"_q);
}

int Document::addShapeLayer(ShapeSpec spec) {
	using Kind = ShapeSpec::Kind;
	const auto name = [&]() -> QString {
		switch (spec.kind) {
		case Kind::Line: return u"Line"_q;
		case Kind::Rectangle: return u"Rectangle"_q;
		case Kind::Ellipse: return u"Ellipse"_q;
		case Kind::RoundedRect: return u"Rounded rect"_q;
		case Kind::Polygon: return u"Polygon"_q;
		case Kind::Star: return u"Star"_q;
		case Kind::Arrow: return u"Arrow"_q;
		}
		return u"Shape"_q;
	}();
	return addVectorLayer(name, { .shape = spec }, u"Shape"_q);
}

void Document::applyVector(int layerId, const VectorState &state) {
	const auto i = indexOf(layerId);
	if (i < 0) {
		return;
	}
	auto &layer = _layers[i];
	layer.text = state.text;
	layer.shape = state.shape;
	if (state.text) {
		layer.image = RenderText(*state.text, _size);
	} else if (state.shape) {
		layer.image = RenderShape(*state.shape, _size);
	}
	invalidateStyleCache(layerId);
}

void Document::setText(
		int layerId,
		TextSpec spec,
		const QString &what,
		std::vector<PixelsChange> extra) {
	setVector(layerId, { .text = spec }, what, std::move(extra));
}

void Document::setShape(
		int layerId,
		ShapeSpec spec,
		const QString &what,
		std::vector<PixelsChange> extra) {
	setVector(layerId, { .shape = spec }, what, std::move(extra));
}

void Document::setVector(
		int layerId,
		VectorState state,
		const QString &what,
		std::vector<PixelsChange> extra) {
	const auto i = indexOf(layerId);
	if (i < 0 || _layers[i].vector().empty() || _layers[i].vector() == state) {
		return;
	}
	const auto before = _layers[i].vector();
	applyVector(layerId, state);
	struct Applied {
		PixelsTarget target;
		QRect rect;
		QImage before;
		QImage after;
	};
	auto list = std::vector<Applied>();
	for (auto &change : extra) {
		if (const auto image = pixels(change.target)) {
			const auto rect = change.rect.intersected(this->rect());
			list.push_back({
				change.target,
				rect,
				std::move(change.before),
				image->copy(rect),
			});
		}
	}
	const auto apply = [=](const VectorState &value, bool undo) {
		applyVector(layerId, value);
		for (const auto &entry : list) {
			if (const auto image = pixels(entry.target)) {
				Blit(*image, entry.rect.topLeft(), undo ? entry.before : entry.after);
			}
		}
		_repaints.fire(QRect());
		_layersChanged.fire({});
	};
	_repaints.fire(QRect());
	// Slider drags and typing: one step for the whole change.
	if (list.empty()
		&& _position > 0
		&& _position == int(_steps.size())
		&& _steps.back().name == what
		&& _lastVectorLayer == layerId) {
		_steps.back().redo = [=] { apply(state, false); };
		_layersChanged.fire({});
		return;
	}
	auto bytes = qint64(0);
	for (const auto &entry : list) {
		bytes += entry.before.sizeInBytes() + entry.after.sizeInBytes();
	}
	push({
		.name = what,
		.undo = [=] { apply(before, true); },
		.redo = [=] { apply(state, false); },
		.bytes = bytes,
	});
	_lastVectorLayer = layerId;
}

int Document::shapeLayerAt(QPointF point) const {
	for (auto i = int(_layers.size()) - 1; i >= 0; --i) {
		const auto &layer = _layers[i];
		if (layer.visible && layer.shape && ShapeHit(*layer.shape, point)) {
			return layer.id;
		}
	}
	return 0;
}

int Document::textLayerAt(QPointF point) const {
	for (auto i = int(_layers.size()) - 1; i >= 0; --i) {
		const auto &layer = _layers[i];
		if (layer.visible && layer.text) {
			const auto local = layer.text->transform.inverted().map(point);
			if (TextLocalRect(*layer.text).contains(local)) {
				return layer.id;
			}
		}
	}
	return 0;
}

int Document::addLayer(const QString &name, QImage image) {
	const auto at = std::min(_active + 1, int(_layers.size()));
	auto layer = makeLayer(name.isEmpty() ? nextLayerName() : name, image);
	const auto id = layer.id;
	const auto redo = [=] {
		_layers.insert(_layers.begin() + at, layer);
		_active = at;
		structureChanged();
	};
	redo();
	push({
		.name = u"New layer"_q,
		.undo = [=] {
			const auto i = indexOf(id);
			if (i >= 0) {
				_layers.erase(_layers.begin() + i);
				_active = std::max(i - 1, 0);
				structureChanged();
			}
		},
		.redo = redo,
	});
	return at;
}

void Document::duplicateLayer() {
	const auto source = active();
	if (!source) {
		return;
	}
	auto copy = *source;
	copy.id = _nextId++;
	copy.name = source->name + u" copy"_q;
	const auto at = _active + 1;
	const auto redo = [=] {
		_layers.insert(_layers.begin() + at, copy);
		_active = at;
		structureChanged();
	};
	redo();
	push({
		.name = u"Duplicate layer"_q,
		.undo = [=] {
			const auto i = indexOf(copy.id);
			if (i >= 0) {
				_layers.erase(_layers.begin() + i);
				_active = std::max(i - 1, 0);
				structureChanged();
			}
		},
		.redo = redo,
		.bytes = copy.image.sizeInBytes() + copy.mask.sizeInBytes(),
	});
}

void Document::removeLayer() {
	if (_layers.size() < 2 || !active()) {
		return;
	}
	const auto at = _active;
	const auto layer = _layers[at];
	const auto redo = [=] {
		const auto i = indexOf(layer.id);
		if (i >= 0) {
			_layers.erase(_layers.begin() + i);
			_active = std::max(i - 1, 0);
			structureChanged();
		}
	};
	redo();
	push({
		.name = u"Delete layer"_q,
		.undo = [=] {
			_layers.insert(_layers.begin() + at, layer);
			_active = at;
			structureChanged();
		},
		.redo = redo,
		.bytes = layer.image.sizeInBytes(),
	});
}

void Document::moveLayer(int delta) {
	const auto from = _active;
	const auto to = std::clamp(from + delta, 0, int(_layers.size()) - 1);
	if (from == to) {
		return;
	}
	const auto move = [=](int a, int b) {
		auto layer = _layers[a];
		_layers.erase(_layers.begin() + a);
		_layers.insert(_layers.begin() + b, layer);
		_active = b;
		structureChanged();
	};
	move(from, to);
	push({
		.name = u"Move layer"_q,
		.undo = [=] { move(to, from); },
		.redo = [=] { move(from, to); },
	});
}

void Document::mergeDown() {
	if (_active <= 0 || !active()) {
		return;
	}
	const auto at = _active;
	const auto upper = _layers[at];
	const auto lower = _layers[at - 1];
	auto merged = lower;
	merged.text = std::nullopt;
	merged.shape = std::nullopt;
	if (!merged.mask.isNull()) {
		if (merged.maskEnabled) {
			MultiplyByMask(merged.image, QPoint(), merged.mask);
		}
		merged.mask = QImage();
	}
	if (merged.style.active()) {
		merged.image = RenderLayerStyle(merged.image, merged.style);
		merged.style = LayerStyle();
	}
	{
		auto upperImage = upper.image;
		if (!upper.mask.isNull() && upper.maskEnabled) {
			MultiplyByMask(upperImage, QPoint(), upper.mask);
		}
		if (upper.style.active()) {
			upperImage = RenderLayerStyle(upperImage, upper.style);
		}
		auto p = QPainter(&merged.image);
		p.setOpacity(upper.visible ? upper.opacity : 0.);
		p.setCompositionMode(BlendMode(upper.blend));
		p.drawImage(0, 0, upperImage);
	}
	const auto redo = [=] {
		_layers[at - 1] = merged;
		_layers.erase(_layers.begin() + at);
		_active = at - 1;
		structureChanged();
	};
	redo();
	push({
		.name = u"Merge down"_q,
		.undo = [=] {
			_layers[at - 1] = lower;
			_layers.insert(_layers.begin() + at, upper);
			_active = at;
			structureChanged();
		},
		.redo = redo,
		.bytes = merged.image.sizeInBytes() + upper.image.sizeInBytes(),
	});
}

void Document::setLayerProperty(
		int index,
		const QString &what,
		Fn<void(Layer&)> change) {
	if (index < 0 || index >= int(_layers.size())) {
		return;
	}
	const auto id = _layers[index].id;
	auto before = _layers[index];
	before.image = before.mask = QImage(); // the pixels stay
	change(_layers[index]);
	auto after = _layers[index];
	after.image = after.mask = QImage();
	const auto apply = [=](const Layer &state) {
		const auto i = indexOf(id);
		if (i < 0) {
			return;
		}
		auto &layer = _layers[i];
		layer.name = state.name;
		layer.opacity = state.opacity;
		layer.blend = state.blend;
		layer.visible = state.visible;
		layer.locked = state.locked;
		layer.alphaLocked = state.alphaLocked;
		layer.maskEnabled = state.maskEnabled;
		layer.maskLinked = state.maskLinked;
		layer.style = state.style;
		structureChanged();
	};
	structureChanged();
	// Slider drags: one step for the whole drag.
	if (_position > 0
		&& _position == int(_steps.size())
		&& _steps.back().name == what
		&& what.startsWith(u"Layer opacity"_q)) {
		auto &last = _steps.back();
		last.redo = [=] { apply(after); };
		return;
	}
	push({
		.name = what,
		.undo = [=] { apply(before); },
		.redo = [=] { apply(after); },
	});
}

void Document::clearLayer() {
	const auto layer = active();
	const auto target = activeTarget();
	const auto image = activePixels();
	if (!layer || layer->locked || !image) {
		return;
	}
	const auto area = _selection.isEmpty()
		? rect()
		: _selection.boundingRect().toAlignedRect().intersected(rect());
	const auto before = image->copy(area);
	{
		auto p = QPainter(image);
		// A mask is cleared to black: hiding, as the eraser does.
		const auto fill = target.mask ? QColor(Qt::black) : QColor(Qt::transparent);
		p.setCompositionMode(target.mask
			? QPainter::CompositionMode_Source
			: QPainter::CompositionMode_Clear);
		if (!_selection.isEmpty()) {
			p.setRenderHint(QPainter::Antialiasing);
			p.fillPath(_selection, fill);
		} else {
			p.fillRect(rect(), fill);
		}
	}
	pushPixels(target, area, before, u"Clear"_q);
	_repaints.fire_copy(area);
}

void Document::flattenImage() {
	if (_layers.size() < 2) {
		return;
	}
	const auto before = _layers;
	const auto activeBefore = _active;
	auto flat = makeLayer(u"Background"_q, flatten());
	const auto redo = [=] {
		_layers = { flat };
		_active = 0;
		structureChanged();
	};
	redo();
	auto bytes = qint64(0);
	for (const auto &layer : before) {
		bytes += layer.image.sizeInBytes();
	}
	push({
		.name = u"Flatten image"_q,
		.undo = [=] {
			_layers = before;
			_active = activeBefore;
			structureChanged();
		},
		.redo = redo,
		.bytes = bytes,
	});
}

void Document::transformImage(
		const QString &what,
		QSize size,
		Fn<QImage(const QImage &layer)> transform) {
	size = size.expandedTo(QSize(1, 1));
	const auto before = _layers;
	const auto beforeSize = _size;
	const auto beforeSelection = _selection;
	auto after = _layers;
	for (auto &layer : after) {
		layer.image = transform(layer.image).convertToFormat(
			QImage::Format_ARGB32_Premultiplied);
		layer.text = std::nullopt;
		layer.shape = std::nullopt;
		if (!layer.mask.isNull()) {
			// New space shows the layer; what was hidden stays hidden.
			layer.mask = OpaqueMask(
				transform(OpaqueMask(layer.mask, Qt::black)),
				Qt::white);
		}
	}
	const auto apply = [=](
			const std::vector<Layer> &layers,
			QSize value,
			const QPainterPath &selection) {
		_layers = layers;
		_size = value;
		_selection = selection;
		structureChanged();
	};
	apply(after, size, QPainterPath());
	auto bytes = qint64(0);
	for (const auto &layer : before) {
		bytes += (layer.image.sizeInBytes() + layer.mask.sizeInBytes()) * 2;
	}
	push({
		.name = what,
		.undo = [=] { apply(before, beforeSize, beforeSelection); },
		.redo = [=] { apply(after, size, QPainterPath()); },
		.bytes = bytes,
	});
}

QImage Document::OraPicture(const QString &path) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return QImage();
	}
	auto zip = zlib::FileToRead(file.readAll());
	if (zip.locateFile("mergedimage.png", zlib::kCaseSensitive) != UNZ_OK) {
		return QImage();
	}
	auto result = QImage();
	result.loadFromData(zip.readCurrentFileContent(256 * 1024 * 1024), "PNG");
	return result;
}

const QImage &Document::selectionCoverage() const {
	if (_coverage.size() != _size || _coverageOf != _selection) {
		_coverage = PathMask(_selection, _size, true);
		_coverageOf = _selection;
	}
	return _coverage;
}

void Document::setSelection(QPainterPath path, const QString &what) {
	const auto before = _selection;
	const auto apply = [=](const QPainterPath &value) {
		_selection = value;
		_repaints.fire(QRect());
		_layersChanged.fire({});
	};
	apply(path);
	push({
		.name = what,
		.undo = [=] { apply(before); },
		.redo = [=] { apply(path); },
	});
}

void Document::pushPixels(
		PixelsTarget target,
		QRect rect,
		QImage before,
		const QString &what,
		std::optional<QPainterPath> selection) {
	pushPixels(
		{ PixelsChange{ target, rect, std::move(before) } },
		what,
		std::move(selection));
}

void Document::pushPixels(
		std::vector<PixelsChange> changes,
		const QString &what,
		std::optional<QPainterPath> selection) {
	struct Applied {
		PixelsTarget target;
		QRect rect;
		QImage before;
		QImage after;
		VectorState vector; // painting turns text and shapes into pixels
	};
	auto list = std::vector<Applied>();
	auto bytes = qint64(0);
	auto bounds = QRect();
	for (auto &change : changes) {
		const auto image = pixels(change.target);
		const auto rect = change.rect.intersected(this->rect());
		if (!image || rect.isEmpty()) {
			continue;
		}
		auto after = image->copy(rect);
		bytes += change.before.sizeInBytes() + after.sizeInBytes();
		bounds = bounds.united(rect);
		const auto i = indexOf(change.target.layerId);
		auto vector = change.target.mask
			? VectorState()
			: _layers[i].vector();
		if (!change.target.mask) {
			_layers[i].text = std::nullopt;
			_layers[i].shape = std::nullopt;
		}
		invalidateStyleCache(change.target.layerId);
		list.push_back({
			change.target,
			rect,
			std::move(change.before),
			std::move(after),
			std::move(vector),
		});
	}
	if (list.empty()) {
		return;
	}
	const auto selectionBefore = _selection;
	const auto apply = [=](bool undo, const QPainterPath &path) {
		for (const auto &entry : list) {
			if (const auto image = pixels(entry.target)) {
				Blit(*image, entry.rect.topLeft(), undo ? entry.before : entry.after);
				invalidateStyleCache(entry.target.layerId);
				if (!entry.vector.empty()) {
					auto &layer = _layers[indexOf(entry.target.layerId)];
					layer.text = undo ? entry.vector.text : std::nullopt;
					layer.shape = undo ? entry.vector.shape : std::nullopt;
				}
			}
		}
		const auto pad = activeStylePadding();
		if (selection) {
			_selection = path;
			_repaints.fire(QRect());
		} else if (pad > 0) {
			_repaints.fire_copy(bounds.adjusted(-pad, -pad, pad, pad).intersected(this->rect()));
		} else {
			_repaints.fire_copy(bounds);
		}
		_layersChanged.fire({});
	};
	if (selection) {
		_selection = *selection;
		_repaints.fire(QRect());
	}
	const auto selectionAfter = selection.value_or(QPainterPath());
	push({
		.name = what,
		.undo = [=] { apply(true, selectionBefore); },
		.redo = [=] { apply(false, selectionAfter); },
		.bytes = bytes,
	});
}

void Document::setAnimation(Animation value) {
	if (_animation == value) {
		return;
	}
	_animation = value;
	if (!value.on) {
		_shownFrame = std::nullopt;
	}
	_repaints.fire(QRect());
}

void Document::setShownFrame(std::optional<int> layerIndex) {
	if (_shownFrame != layerIndex) {
		_shownFrame = layerIndex;
		_repaints.fire(QRect());
	}
}

std::vector<int> Document::frames() const {
	auto result = std::vector<int>();
	const auto from = (_animation.background && _layers.size() > 1) ? 1 : 0;
	for (auto i = from; i < int(_layers.size()); ++i) {
		result.push_back(i);
	}
	return result;
}

QImage Document::frameImage(int layerIndex) const {
	auto result = Blank(_size);
	compositeFrame(result, rect(), nullptr, layerIndex, false);
	return result;
}

void Document::composite(
		QImage &target,
		QRect rect,
		const Overlay *overlay) const {
	compositeFrame(
		target,
		rect,
		overlay,
		_animation.on ? _shownFrame.value_or(_active) : std::optional<int>(),
		_animation.on && _animation.onion && !_shownFrame);
}

void Document::compositeFrame(
		QImage &target,
		QRect rect,
		const Overlay *overlay,
		std::optional<int> frame,
		bool onion) const {
	rect = rect.intersected(this->rect());
	if (rect.isEmpty()) {
		return;
	}
	const auto order = frame ? frames() : std::vector<int>();
	const auto position = [&](int index) {
		const auto i = ranges::find(order, index);
		return (i == end(order)) ? -1 : int(i - begin(order));
	};
	const auto current = frame ? position(*frame) : -1;

	const auto compositeLayers = [&](QImage &dst, QRect r) {
		auto p = QPainter(&dst);
		p.setCompositionMode(QPainter::CompositionMode_Source);
		p.fillRect(r, Qt::transparent);
		for (auto i = 0; i != int(_layers.size()); ++i) {
			const auto &layer = _layers[i];
			if (!layer.visible || layer.opacity <= 0.) {
				continue;
			}
			if (frame && i != *frame) {
				const auto at = position(i);
				if (at < 0) {
					// The background.
				} else if (!onion || current < 0) {
					continue;
				} else {
					const auto distance = at - current;
					if (distance < -2 || distance > 1 || !distance) {
						continue;
					}
					// The neighbours: earlier red, later green.
					auto temp = layer.image.copy(r);
					{
						auto q = QPainter(&temp);
						q.setCompositionMode(QPainter::CompositionMode_SourceAtop);
						q.setOpacity(0.5);
						q.fillRect(temp.rect(), (distance < 0)
							? QColor(230, 60, 60)
							: QColor(40, 170, 90));
					}
					p.setOpacity((distance == -1 || distance == 1) ? 0.3 : 0.14);
					p.setCompositionMode(QPainter::CompositionMode_SourceOver);
					p.drawImage(r.topLeft(), temp);
					continue;
				}
			}
			const auto special = overlay && (i == _active);
			const auto masked = !layer.mask.isNull()
				&& (layer.maskEnabled || (special && _editMask));
			const auto styled = layer.style.active();
			if (!special && styled) {
				// Fast cached path for non-destructive live LayerStyle.
				const auto &cached = styledLayerImage(layer);
				p.setOpacity(layer.opacity);
				p.setCompositionMode(BlendMode(layer.blend));
				p.drawImage(r.topLeft(), cached, r);
				continue;
			}
			if (!special && !masked) {
				p.setOpacity(layer.opacity);
				p.setCompositionMode(BlendMode(layer.blend));
				p.drawImage(r.topLeft(), layer.image, r);
				continue;
			}
			const auto pad = (styled && special) ? LayerStylePadding(layer.style) : 0;
			const auto workRect = (pad > 0)
				? r.adjusted(-pad, -pad, pad, pad).intersected(this->rect())
				: r;
			const auto editMask = special && _editMask && !layer.mask.isNull();
			// What is drawn and not committed goes over the pixels it edits.
			const auto overlaid = [&](const QImage &base, bool image) {
				auto temp = overlay->hideActive
					? Blank(workRect.size())
					: (image && overlay->replacement)
					? overlay->replacement->copy(workRect)
					: base.copy(workRect);
				auto q = QPainter(&temp);
				q.translate(-workRect.topLeft());
				if (overlay->cutout) {
					q.setCompositionMode(QPainter::CompositionMode_DestinationOut);
					q.drawImage(0, 0, *overlay->cutout);
				}
				if (overlay->stroke) {
					const auto limited = !_selection.isEmpty();
					const auto unpainted = limited ? temp.copy() : QImage();
					auto mode = overlay->mode;
					if (layer.alphaLocked
						&& !editMask
						&& mode == QPainter::CompositionMode_SourceOver) {
						mode = QPainter::CompositionMode_SourceAtop;
					}
					q.setCompositionMode(mode);
					q.setOpacity(overlay->opacity);
					q.drawImage(0, 0, *overlay->stroke);
					for (const auto &copy : overlay->copies) {
						q.save();
						q.setTransform(copy, true);
						q.setRenderHint(QPainter::SmoothPixmapTransform);
						q.drawImage(0, 0, *overlay->stroke);
						q.restore();
					}
					if (limited) {
						q.end();
						LimitToSelection(
							temp,
							temp.rect(),
							unpainted,
							selectionCoverage(),
							workRect.topLeft());
						q.begin(&temp);
						q.translate(-workRect.topLeft());
					}
				}
				if (overlay->floating) {
					q.setOpacity(1.);
					q.setCompositionMode(QPainter::CompositionMode_SourceOver);
					if (overlay->floatingTransform) {
						q.setRenderHint(QPainter::SmoothPixmapTransform);
						q.setRenderHint(QPainter::Antialiasing);
						q.setTransform(*overlay->floatingTransform, true);
						q.drawImage(0, 0, *overlay->floating);
					} else {
						q.drawImage(overlay->floatingAt, *overlay->floating);
					}
				}
				return temp;
			};
			// A linked mask: emptied where its pixels were taken, shown moved.
			const auto movedMask = [&](const QImage &base) {
				auto temp = QImage(workRect.size(), QImage::Format_ARGB32_Premultiplied);
				temp.fill(overlay->maskFill);
				auto q = QPainter(&temp);
				q.translate(-workRect.topLeft());
				if (!overlay->hideActive) {
					q.drawImage(workRect.topLeft(), base, workRect);
					if (overlay->cutout) {
						q.drawImage(0, 0, *overlay->cutout);
					}
				}
				if (overlay->floatingTransform) {
					q.setRenderHint(QPainter::SmoothPixmapTransform);
					q.setRenderHint(QPainter::Antialiasing);
					q.setTransform(*overlay->floatingTransform, true);
					q.drawImage(overlay->maskShift, *overlay->maskFloating);
				} else {
					q.drawImage(
						overlay->floatingAt + overlay->maskShift,
						*overlay->maskFloating);
				}
				q.end();
				return temp;
			};
			auto temp = (special && !editMask)
				? overlaid(layer.image, true)
				: layer.image.copy(workRect);
			if (masked) {
				if (editMask) {
					MultiplyByMask(temp, QPoint(), overlaid(layer.mask, false));
				} else if (special && overlay->maskFloating) {
					MultiplyByMask(temp, QPoint(), movedMask(layer.mask));
				} else {
					MultiplyByMask(temp, workRect.topLeft(), layer.mask);
				}
			}
			if (styled) {
				temp = RenderLayerStyle(temp, layer.style);
			}
			p.setOpacity(layer.opacity);
			p.setCompositionMode(BlendMode(layer.blend));
			if (workRect == r) {
				p.drawImage(r.topLeft(), temp);
			} else {
				p.drawImage(r.topLeft(), temp, r.translated(-workRect.topLeft()));
			}
		}
	};

	if (!_stickerStyle.active()) {
		compositeLayers(target, rect);
		return;
	}
	const auto pad = LayerStylePadding(_stickerStyle);
	const auto padded = rect.adjusted(-pad, -pad, pad, pad).intersected(this->rect());
	if (_preStickerBuffer.size() != _size) {
		_preStickerBuffer = Blank(_size);
	}
	compositeLayers(_preStickerBuffer, padded);
	const auto patch = (padded == this->rect())
		? _preStickerBuffer
		: _preStickerBuffer.copy(padded);
	const auto styled = RenderLayerStyle(patch, _stickerStyle);
	auto tp = QPainter(&target);
	tp.setCompositionMode(QPainter::CompositionMode_Source);
	tp.drawImage(rect.topLeft(), styled, rect.translated(-padded.topLeft()));
}

QImage Document::flatten() const {
	auto result = Blank(_size);
	compositeFrame(
		result,
		rect(),
		nullptr,
		_animation.on ? std::make_optional(_active) : std::nullopt,
		false);
	return result;
}

QImage Document::thumbnail(int layerIndex, QSize size, bool mask) const {
	if (layerIndex < 0 || layerIndex >= int(_layers.size())) {
		return QImage();
	}
	const auto &layer = _layers[layerIndex];
	if (mask) {
		return layer.mask.isNull()
			? QImage()
			: OpaqueMask(layer.mask, Qt::black).scaled(
				size,
				Qt::KeepAspectRatio,
				Qt::SmoothTransformation);
	}
	return layer.image.scaled(
		size,
		Qt::KeepAspectRatio,
		Qt::SmoothTransformation);
}

bool Document::canUndo() const {
	return _position > 0;
}

bool Document::canRedo() const {
	return _position < int(_steps.size());
}

void Document::undo() {
	if (canUndo()) {
		_historyMoves.fire({});
		_steps[--_position].undo();
		_layersChanged.fire({});
	}
}

void Document::redo() {
	if (canRedo()) {
		_historyMoves.fire({});
		_steps[_position++].redo();
		_layersChanged.fire({});
	}
}

QStringList Document::historyNames() const {
	auto result = QStringList();
	for (const auto &step : _steps) {
		result.push_back(step.name);
	}
	return result;
}

int Document::historyPosition() const {
	return _position;
}

void Document::goToHistory(int position) {
	position = std::clamp(position, 0, int(_steps.size()));
	while (_position > position) {
		undo();
	}
	while (_position < position) {
		redo();
	}
}

bool Document::modified() const {
	return _position != _savedPosition;
}

void Document::markSaved() {
	_savedPosition = _position;
}

rpl::producer<QRect> Document::repaints() const {
	return _repaints.events();
}

rpl::producer<> Document::layersChanged() const {
	return _layersChanged.events();
}

rpl::producer<> Document::historyMoves() const {
	return _historyMoves.events();
}

void Document::repaint(QRect rect) {
	if (rect.isEmpty()) {
		invalidateStyleCache();
	} else if (const auto layer = active()) {
		invalidateStyleCache(layer->id);
	}
	_repaints.fire_copy(rect);
}

bool Document::saveOra(const QString &path) const {
	auto zip = zlib::FileToWrite();
	const auto add = [&](const QString &name, const QByteArray &data, bool store) {
		auto info = zip_fileinfo();
		memset(&info, 0, sizeof(info));
		zip.openNewFile(
			name.toUtf8().constData(),
			&info,
			nullptr,
			0,
			nullptr,
			0,
			nullptr,
			store ? 0 : Z_DEFLATED,
			store ? 0 : Z_DEFAULT_COMPRESSION);
		zip.writeInFile(data.constData(), data.size());
		zip.closeFile();
	};
	// The mimetype goes first and uncompressed, as the format says.
	add(u"mimetype"_q, "image/openraster", true);
	auto stack = QByteArray();
	{
		auto xml = QXmlStreamWriter(&stack);
		xml.setAutoFormatting(true);
		xml.writeStartDocument();
		xml.writeStartElement(u"image"_q);
		xml.writeAttribute(u"version"_q, u"0.0.3"_q);
		xml.writeAttribute(u"w"_q, QString::number(_size.width()));
		xml.writeAttribute(u"h"_q, QString::number(_size.height()));
		if (_animation.on) {
			xml.writeAttribute(
				u"xogram-animation"_q,
				u"%1,%2,%3"_q.arg(_animation.fps).arg(
					_animation.onion ? 1 : 0).arg(
					_animation.background ? 1 : 0));
		}
		if (_stickerStyle.active()) {
			xml.writeAttribute(
				u"xogram-sticker-style"_q,
				SerializeLayerStyle(_stickerStyle));
		}
		xml.writeStartElement(u"stack"_q);
		for (auto i = int(_layers.size()) - 1; i >= 0; --i) {
			const auto &layer = _layers[i];
			xml.writeStartElement(u"layer"_q);
			xml.writeAttribute(u"name"_q, layer.name);
			xml.writeAttribute(u"src"_q, u"data/layer%1.png"_q.arg(i));
			xml.writeAttribute(u"x"_q, u"0"_q);
			xml.writeAttribute(u"y"_q, u"0"_q);
			xml.writeAttribute(
				u"opacity"_q,
				QString::number(layer.opacity, 'f', 3));
			xml.writeAttribute(
				u"visibility"_q,
				layer.visible ? u"visible"_q : u"hidden"_q);
			xml.writeAttribute(u"composite-op"_q, OraOperation(layer.blend));
			if (layer.locked) {
				xml.writeAttribute(u"edit-locked"_q, u"true"_q);
			}
			if (layer.text) {
				xml.writeAttribute(u"xogram-text"_q, SerializeText(*layer.text));
			}
			if (layer.shape) {
				xml.writeAttribute(u"xogram-shape"_q, SerializeShape(*layer.shape));
			}
			if (layer.style.active()) {
				xml.writeAttribute(u"xogram-style"_q, SerializeLayerStyle(layer.style));
			}
			if (!layer.mask.isNull()) {
				// Other apps show `src`, masked; xogram keeps both apart.
				xml.writeAttribute(
					u"xogram-content"_q,
					u"data/layer%1-content.png"_q.arg(i));
				xml.writeAttribute(
					u"xogram-mask"_q,
					u"data/layer%1-mask.png"_q.arg(i));
				xml.writeAttribute(
					u"xogram-mask-enabled"_q,
					layer.maskEnabled ? u"true"_q : u"false"_q);
				xml.writeAttribute(
					u"xogram-mask-linked"_q,
					layer.maskLinked ? u"true"_q : u"false"_q);
			}
			xml.writeEndElement();
		}
		xml.writeEndElement();
		xml.writeEndElement();
		xml.writeEndDocument();
	}
	add(u"stack.xml"_q, stack, false);
	for (auto i = 0; i != int(_layers.size()); ++i) {
		const auto &layer = _layers[i];
		if (layer.mask.isNull()) {
			add(u"data/layer%1.png"_q.arg(i), Png(layer.image), false);
			continue;
		}
		auto shown = layer.image;
		if (layer.maskEnabled) {
			MultiplyByMask(shown, QPoint(), layer.mask);
		}
		add(u"data/layer%1.png"_q.arg(i), Png(shown), false);
		add(u"data/layer%1-content.png"_q.arg(i), Png(layer.image), false);
		add(
			u"data/layer%1-mask.png"_q.arg(i),
			Png(OpaqueMask(layer.mask, Qt::black).convertToFormat(
				QImage::Format_Grayscale8)),
			false);
	}
	const auto flat = flatten();
	add(u"mergedimage.png"_q, Png(flat), false);
	add(u"Thumbnails/thumbnail.png"_q, Png(flat.scaled(
		256,
		256,
		Qt::KeepAspectRatio,
		Qt::SmoothTransformation)), false);
	zip.close();
	if (zip.error() != ZIP_OK) {
		return false;
	}
	const auto bytes = zip.result();
	auto file = QSaveFile(path);
	if (!file.open(QIODevice::WriteOnly)
		|| file.write(bytes) != bytes.size()) {
		return false;
	}
	return file.commit();
}

std::unique_ptr<Document> Document::Import(
		const QString &path,
		QString *error) {
	auto imported = path.endsWith(u".psd"_q, Qt::CaseInsensitive)
		? ImportPsd(path)
		: ImportKra(path);
	if (imported.layers.empty()) {
		if (error) {
			*error = imported.error;
		}
		return nullptr;
	}
	auto result = std::make_unique<Document>(
		imported.size,
		QColor(Qt::transparent));
	result->_layers.clear();
	for (auto &layer : imported.layers) {
		auto made = result->makeLayer(
			layer.name.isEmpty() ? result->nextLayerName() : layer.name,
			std::move(layer.image));
		made.opacity = std::clamp(layer.opacity, 0., 1.);
		made.visible = layer.visible;
		made.blend = layer.blend;
		result->_layers.push_back(std::move(made));
	}
	result->_active = int(result->_layers.size()) - 1;
	result->markSaved();
	return result;
}

std::unique_ptr<Document> Document::LoadOra(const QString &path) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return nullptr;
	}
	auto zip = zlib::FileToRead(file.readAll());
	if (zip.locateFile("stack.xml", zlib::kCaseSensitive) != UNZ_OK) {
		return nullptr;
	}
	const auto stack = zip.readCurrentFileContent(16 * 1024 * 1024);
	struct Entry {
		QString name;
		QString src;
		QPoint at;
		double opacity = 1.;
		bool visible = true;
		bool locked = false;
		Blend blend = Blend::Normal;
		QString content;
		QString mask;
		bool maskEnabled = true;
		bool maskLinked = true;
		QString text;
		QString shape;
		QString style;
	};
	auto entries = std::vector<Entry>();
	auto size = QSize();
	auto animation = Animation();
	auto stickerStyle = LayerStyle();
	auto xml = QXmlStreamReader(stack);
	while (!xml.atEnd()) {
		if (!xml.readNextStartElement()) {
			continue;
		}
		const auto attributes = xml.attributes();
		if (xml.name() == u"image"_q) {
			size = QSize(
				attributes.value(u"w"_q).toInt(),
				attributes.value(u"h"_q).toInt());
			const auto parts = attributes.value(
				u"xogram-animation"_q).toString().split(',');
			if (parts.size() == 3) {
				animation = Animation{
					.on = true,
					.fps = std::clamp(parts[0].toInt(), 1, 60),
					.onion = (parts[1] == u"1"_q),
					.background = (parts[2] == u"1"_q),
				};
			}
			if (const auto ss = attributes.value(u"xogram-sticker-style"_q).toString(); !ss.isEmpty()) {
				stickerStyle = ParseLayerStyle(ss);
			}
		} else if (xml.name() == u"layer"_q) {
			entries.push_back({
				.name = attributes.value(u"name"_q).toString(),
				.src = attributes.value(u"src"_q).toString(),
				.at = QPoint(
					attributes.value(u"x"_q).toInt(),
					attributes.value(u"y"_q).toInt()),
				.opacity = attributes.hasAttribute(u"opacity"_q)
					? attributes.value(u"opacity"_q).toDouble()
					: 1.,
				.visible = (attributes.value(u"visibility"_q) != u"hidden"_q),
				.locked = (attributes.value(u"edit-locked"_q) == u"true"_q),
				.blend = OraBlend(
					attributes.value(u"composite-op"_q).toString()),
				.content = attributes.value(u"xogram-content"_q).toString(),
				.mask = attributes.value(u"xogram-mask"_q).toString(),
				.maskEnabled = (attributes.value(u"xogram-mask-enabled"_q)
					!= u"false"_q),
				.maskLinked = (attributes.value(u"xogram-mask-linked"_q)
					!= u"false"_q),
				.text = attributes.value(u"xogram-text"_q).toString(),
				.shape = attributes.value(u"xogram-shape"_q).toString(),
				.style = attributes.value(u"xogram-style"_q).toString(),
			});
		}
	}
	if (size.isEmpty()
		|| size.width() > 16384
		|| size.height() > 16384
		|| entries.empty()) {
		return nullptr;
	}
	auto result = std::make_unique<Document>(size, QColor(Qt::transparent));
	result->_layers.clear();
	// The stack lists the top first.
	for (auto i = int(entries.size()) - 1; i >= 0; --i) {
		const auto &entry = entries[i];
		const auto read = [&](const QString &name) {
			auto image = QImage();
			if (!name.isEmpty()
				&& zip.locateFile(
					name.toUtf8().constData(),
					zlib::kCaseSensitive) == UNZ_OK) {
				image.loadFromData(
					zip.readCurrentFileContent(256 * 1024 * 1024),
					"PNG");
			}
			return image;
		};
		const auto place = [&](const QImage &image, QColor background) {
			auto placed = Blank(size);
			auto p = QPainter(&placed);
			if (background.alpha()) {
				p.fillRect(placed.rect(), background);
			}
			if (!image.isNull()) {
				p.drawImage(entry.at, image);
			}
			p.end();
			return placed;
		};
		const auto content = read(entry.content);
		const auto mask = content.isNull() ? QImage() : read(entry.mask);
		const auto masked = !mask.isNull();
		auto layer = result->makeLayer(
			entry.name,
			place(masked ? content : read(entry.src), Qt::transparent));
		if (masked) {
			layer.mask = place(mask, Qt::white);
			layer.maskEnabled = entry.maskEnabled;
			layer.maskLinked = entry.maskLinked;
		}
		if (!entry.text.isEmpty()) {
			layer.text = ParseText(entry.text);
		}
		if (!entry.shape.isEmpty()) {
			layer.shape = ParseShape(entry.shape);
		}
		if (!entry.style.isEmpty()) {
			layer.style = ParseLayerStyle(entry.style);
		}
		layer.opacity = std::clamp(entry.opacity, 0., 1.);
		layer.visible = entry.visible;
		layer.locked = entry.locked;
		layer.blend = entry.blend;
		result->_layers.push_back(std::move(layer));
	}
	result->_active = int(result->_layers.size()) - 1;
	result->_animation = animation;
	result->_stickerStyle = stickerStyle;
	result->markSaved();
	return result;
}

} // namespace Xogram::Studio
