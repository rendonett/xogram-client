// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/studio/studio_adjust.h"

#include "xogram/appearance/appearance_background.h"
#include "xogram/media/sticker_pack_box.h"

#include "xogram/studio/studio_select.h"

#include "base/timer.h"
#include "ui/painter.h"
#include "ui/widgets/scroll_area.h"
#include "xogram/editor/brushes.h"
#include "xogram/studio/studio_document.h"
#include "xogram/studio/studio_widgets.h"
#include "styles/style_basic.h"
#include "styles/style_widgets.h"

#include <QtCore/QRandomGenerator>

#include <algorithm>
#include <cmath>

namespace Xogram::Studio {
namespace {

[[nodiscard]] double Clamp01(double value) {
	return std::clamp(value, 0., 1.);
}

[[nodiscard]] int Clamp255(double value) {
	return std::clamp(int(std::lround(value)), 0, 255);
}

// Fritsch-Carlson: a smooth curve through the points that never wiggles.
class MonotoneCurve final {
public:
	explicit MonotoneCurve(std::vector<QPointF> points) {
		ranges::sort(points, ranges::less(), &QPointF::x);
		_points = std::move(points);
		const auto n = int(_points.size());
		if (n < 2) {
			return;
		}
		auto delta = std::vector<double>(n - 1);
		for (auto i = 0; i + 1 < n; ++i) {
			const auto dx = std::max(_points[i + 1].x() - _points[i].x(), 1e-6);
			delta[i] = (_points[i + 1].y() - _points[i].y()) / dx;
		}
		_tangents.resize(n);
		_tangents[0] = delta[0];
		_tangents[n - 1] = delta[n - 2];
		for (auto i = 1; i + 1 < n; ++i) {
			_tangents[i] = (delta[i - 1] * delta[i] <= 0.)
				? 0.
				: (delta[i - 1] + delta[i]) / 2.;
		}
		for (auto i = 0; i + 1 < n; ++i) {
			if (std::abs(delta[i]) < 1e-9) {
				_tangents[i] = _tangents[i + 1] = 0.;
				continue;
			}
			const auto a = _tangents[i] / delta[i];
			const auto b = _tangents[i + 1] / delta[i];
			const auto s = a * a + b * b;
			if (s > 9.) {
				const auto t = 3. / std::sqrt(s);
				_tangents[i] = t * a * delta[i];
				_tangents[i + 1] = t * b * delta[i];
			}
		}
	}

	[[nodiscard]] double at(double x) const {
		const auto n = int(_points.size());
		if (n < 2) {
			return x;
		}
		if (x <= _points.front().x()) {
			return _points.front().y();
		} else if (x >= _points.back().x()) {
			return _points.back().y();
		}
		auto i = 0;
		while (i + 1 < n && _points[i + 1].x() < x) {
			++i;
		}
		const auto &p0 = _points[i];
		const auto &p1 = _points[i + 1];
		const auto h = std::max(p1.x() - p0.x(), 1e-6);
		const auto t = (x - p0.x()) / h;
		const auto t2 = t * t;
		const auto t3 = t2 * t;
		return (2 * t3 - 3 * t2 + 1) * p0.y()
			+ (t3 - 2 * t2 + t) * h * _tangents[i]
			+ (-2 * t3 + 3 * t2) * p1.y()
			+ (t3 - t2) * h * _tangents[i + 1];
	}

private:
	std::vector<QPointF> _points;
	std::vector<double> _tangents;

};

[[nodiscard]] std::array<uchar, 256> ChannelToneLut(
		const Adjustments &a,
		const std::vector<QPointF> &channelCurve) {
	auto result = std::array<uchar, 256>();
	const auto masterCurve = MonotoneCurve(a.curve);
	const auto subCurve = MonotoneCurve(channelCurve);
	const auto gain = std::pow(2., a.exposure);
	const auto black = -a.blacks / 100. * 0.25;
	const auto white = 1. - a.whites / 100. * 0.25;
	const auto lvlBlack = std::clamp(a.levelsBlack, 0., 245.) / 255.;
	const auto lvlWhite = std::max(lvlBlack + 0.01, std::clamp(a.levelsWhite, 10., 255.) / 255.);
	const auto invGamma = 1. / std::clamp(a.levelsGamma, 0.1, 3.0);
	const auto hasLevels = (a.levelsBlack > 0. || a.levelsWhite < 255. || std::abs(a.levelsGamma - 1.) > 1e-4);
	const auto contrast = 1. + a.contrast / 100. * ((a.contrast > 0) ? 0.9 : 0.7);
	for (auto i = 0; i != 256; ++i) {
		auto x = i / 255. * gain;
		x = (x - black) / std::max(white - black, 0.01);
		if (hasLevels) {
			x = Clamp01((x - lvlBlack) / (lvlWhite - lvlBlack));
			x = std::pow(x, invGamma);
		}
		const auto bump = [&](double center) {
			const auto d = (x - center) / 0.22;
			return std::exp(-d * d);
		};
		x += a.shadows / 100. * 0.25 * bump(0.2);
		x += a.highlights / 100. * 0.25 * bump(0.8);
		x = 0.5 + (x - 0.5) * contrast;
		x = masterCurve.at(Clamp01(x));
		x = subCurve.at(Clamp01(x));
		result[i] = uchar(Clamp255(Clamp01(x) * 255.));
	}
	return result;
}

void RgbToHsl(double r, double g, double b, double &h, double &s, double &l) {
	const auto mx = std::max({ r, g, b });
	const auto mn = std::min({ r, g, b });
	const auto d = mx - mn;
	l = (mx + mn) * 0.5;
	if (d < 1e-6) {
		h = 0.;
		s = 0.;
		return;
	}
	s = (l > 0.5) ? (d / (2. - mx - mn)) : (d / (mx + mn));
	if (mx == r) {
		h = 60. * std::fmod(((g - b) / d) + 6., 6.);
	} else if (mx == g) {
		h = 60. * (((b - r) / d) + 2.);
	} else {
		h = 60. * (((r - g) / d) + 4.);
	}
}

void HslToRgb(double h, double s, double l, double &r, double &g, double &b) {
	if (s < 1e-6) {
		r = g = b = l;
		return;
	}
	const auto q = (l < 0.5) ? (l * (1. + s)) : (l + s - l * s);
	const auto p = 2. * l - q;
	const auto hue2rgb = [&](double t) {
		if (t < 0.) t += 1.;
		if (t > 1.) t -= 1.;
		if (t < 1. / 6.) return p + (q - p) * 6. * t;
		if (t < 0.5) return q;
		if (t < 2. / 3.) return p + (q - p) * (2. / 3. - t) * 6.;
		return p;
	};
	const auto hk = h / 360.;
	r = hue2rgb(hk + 1. / 3.);
	g = hue2rgb(hk);
	b = hue2rgb(hk - 1. / 3.);
}

[[nodiscard]] QImage Premultiplied(QImage image) {
	return image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

[[nodiscard]] QImage UnsharpMask(const QImage &image, double amount, int radius) {
	const auto blurred = EditorExt::BlurImage(image, radius);
	auto result = image;
	for (auto y = 0; y != result.height(); ++y) {
		auto line = reinterpret_cast<QRgb*>(result.scanLine(y));
		const auto soft = reinterpret_cast<const QRgb*>(blurred.constScanLine(y));
		for (auto x = 0; x != result.width(); ++x) {
			const auto c = line[x];
			const auto b = soft[x];
			const auto alpha = qAlpha(c);
			const auto ch = [&](int v, int w) {
				return std::clamp(int(v + amount * (v - w)), 0, alpha);
			};
			line[x] = qRgba(
				ch(qRed(c), qRed(b)),
				ch(qGreen(c), qGreen(b)),
				ch(qBlue(c), qBlue(b)),
				alpha);
		}
	}
	return result;
}

} // namespace

bool Adjustments::identity() const {
	return *this == Adjustments();
}

QImage ApplyAdjustments(const QImage &source, const Adjustments &a) {
	auto result = Premultiplied(source);
	if (a.identity()) {
		return result;
	}
	const auto lutR = ChannelToneLut(a, a.curveR);
	const auto lutG = ChannelToneLut(a, a.curveG);
	const auto lutB = ChannelToneLut(a, a.curveB);
	const auto hasHsl = std::any_of(a.hsl.begin(), a.hsl.end(), [](const HslBand &b) {
		return !b.identity();
	});
	const auto temperature = a.temperature / 100.;
	const auto tint = a.tint / 100.;
	const auto saturation = 1. + a.saturation / 100.;
	const auto vibrance = a.vibrance / 100.;
	const auto vignette = a.vignette / 100.;
	const auto noise = a.noise / 100. * 70.;
	const auto w = result.width();
	const auto h = result.height();
	const auto cx = w / 2.;
	const auto cy = h / 2.;
	const auto radius = std::hypot(cx, cy);
	auto random = QRandomGenerator(7);
	constexpr std::array<double, 6> kBandCenters = { 0., 60., 120., 180., 240., 300. };
	for (auto y = 0; y != h; ++y) {
		auto line = reinterpret_cast<QRgb*>(result.scanLine(y));
		for (auto x = 0; x != w; ++x) {
			const auto c = line[x];
			const auto alpha = qAlpha(c);
			if (!alpha) {
				continue;
			}
			const auto un = 255. / alpha;
			auto r = qRed(c) * un;
			auto g = qGreen(c) * un;
			auto b = qBlue(c) * un;
			if (temperature != 0. || tint != 0.) {
				r *= 1. + 0.18 * temperature + 0.05 * tint;
				b *= 1. - 0.18 * temperature + 0.05 * tint;
				g *= 1. - 0.15 * tint;
			}
			r = lutR[Clamp255(r)];
			g = lutG[Clamp255(g)];
			b = lutB[Clamp255(b)];
			if (hasHsl) {
				double hh = 0., ss = 0., ll = 0.;
				RgbToHsl(r / 255., g / 255., b / 255., hh, ss, ll);
				double dh = a.hsl[0].hue;
				double ds = a.hsl[0].saturation;
				double dl = a.hsl[0].lightness;
				if (ss > 0.01) {
					const double satGate = Clamp01(ss * 4.0);
					for (int bi = 0; bi != 6; ++bi) {
						const auto &band = a.hsl[bi + 1];
						if (band.identity()) {
							continue;
						}
						double dist = std::abs(hh - kBandCenters[bi]);
						if (dist > 180.) {
							dist = 360. - dist;
						}
						const double t = Clamp01(1. - dist / 60.);
						const double wgt = t * t * (3. - 2. * t) * satGate;
						dh += band.hue * wgt;
						ds += band.saturation * wgt;
						dl += band.lightness * wgt;
					}
				}
				hh = std::fmod(hh + dh + 3600., 360.);
				ss = Clamp01(ss * (1. + ds / 100.));
				ll = Clamp01(ll + dl / 200.);
				double nr = 0., ng = 0., nb = 0.;
				HslToRgb(hh, ss, ll, nr, ng, nb);
				r = nr * 255.;
				g = ng * 255.;
				b = nb * 255.;
			}
			if (saturation != 1. || vibrance != 0.) {
				const auto gray = 0.299 * r + 0.587 * g + 0.114 * b;
				const auto level = (std::max({ r, g, b }) - std::min({ r, g, b })) / 255.;
				auto factor = saturation;
				if (vibrance != 0.) {
					factor *= 1. + vibrance * (1. - level);
				}
				factor = std::max(factor, 0.);
				r = gray + (r - gray) * factor;
				g = gray + (g - gray) * factor;
				b = gray + (b - gray) * factor;
			}
			if (vignette != 0.) {
				const auto d = std::hypot(x - cx, y - cy) / radius;
				const auto t = Clamp01((d - 0.35) / 0.65);
				const auto weight = t * t * (3. - 2. * t);
				const auto factor = 1. + vignette * weight;
				r *= factor;
				g *= factor;
				b *= factor;
			}
			if (noise > 0.) {
				const auto n = (random.generateDouble() - 0.5) * noise;
				r += n;
				g += n;
				b += n;
			}
			const auto k = alpha / 255.;
			line[x] = qRgba(
				Clamp255(Clamp01(r / 255.) * 255. * k),
				Clamp255(Clamp01(g / 255.) * 255. * k),
				Clamp255(Clamp01(b / 255.) * 255. * k),
				alpha);
		}
	}
	if (a.blur > 0.5) {
		result = EditorExt::BlurImage(result, int(std::round(a.blur)));
	}
	if (a.sharpen > 0.) {
		result = UnsharpMask(result, a.sharpen / 100. * 1.6, 2);
	}
	return result;
}

std::array<int, 256> Histogram(const QImage &image) {
	auto result = std::array<int, 256>();
	result.fill(0);
	const auto source = (image.width() * image.height() > 1'000'000)
		? image.scaled(1000, 1000, Qt::KeepAspectRatio)
		: image;
	const auto converted = Premultiplied(source);
	for (auto y = 0; y != converted.height(); ++y) {
		const auto line = reinterpret_cast<const QRgb*>(converted.constScanLine(y));
		for (auto x = 0; x != converted.width(); ++x) {
			const auto c = line[x];
			const auto alpha = qAlpha(c);
			if (alpha < 16) {
				continue;
			}
			const auto luma = (0.299 * qRed(c) + 0.587 * qGreen(c) + 0.114 * qBlue(c))
				* 255. / alpha;
			++result[Clamp255(luma)];
		}
	}
	return result;
}

QStringList PresetNames() {
	return {
		u"Auto"_q,
		u"B&W"_q,
		u"Vivid"_q,
		u"Warm"_q,
		u"Cool"_q,
		u"Fade"_q,
		u"Film"_q,
	};
}

Adjustments PresetAdjustments(const QString &name, const QImage &image) {
	auto a = Adjustments();
	if (name == u"Auto"_q) {
		const auto tone = AutoTone(image);
		a.blacks = tone.blacks;
		a.whites = tone.whites;
		a.vibrance = 10.;
	} else if (name == u"B&W"_q) {
		a.saturation = -100.;
		a.contrast = 15.;
	} else if (name == u"Vivid"_q) {
		a.vibrance = 45.;
		a.contrast = 12.;
		a.sharpen = 15.;
	} else if (name == u"Warm"_q) {
		a.temperature = 35.;
		a.vibrance = 10.;
	} else if (name == u"Cool"_q) {
		a.temperature = -35.;
		a.tint = 5.;
	} else if (name == u"Fade"_q) {
		a.curve = { { 0., 0.12 }, { 0.5, 0.52 }, { 1., 0.92 } };
		a.saturation = -20.;
	} else if (name == u"Film"_q) {
		a.curve = { { 0., 0.06 }, { 0.25, 0.2 }, { 0.75, 0.82 }, { 1., 0.96 } };
		a.temperature = 12.;
		a.noise = 18.;
		a.vignette = -25.;
	}
	return a;
}

Adjustments AutoTone(const QImage &image) {
	const auto histogram = Histogram(image);
	auto total = 0;
	for (const auto count : histogram) {
		total += count;
	}
	auto result = Adjustments();
	if (!total) {
		return result;
	}
	const auto edge = std::max(total / 200, 1);
	auto low = 0;
	for (auto sum = 0; low < 255 && (sum += histogram[low]) < edge; ++low) {
	}
	auto high = 255;
	for (auto sum = 0; high > 0 && (sum += histogram[high]) < edge; --high) {
	}
	result.blacks = std::clamp(-(low / 255.) * 400., -100., 100.);
	result.whites = std::clamp((1. - high / 255.) * 400., -100., 100.);
	return result;
}

QString FilterName(Filter filter) {
	switch (filter) {
	case Filter::Grayscale: return u"Black and white"_q;
	case Filter::Sepia: return u"Sepia"_q;
	case Filter::Invert: return u"Invert colors"_q;
	case Filter::Posterize: return u"Posterize"_q;
	case Filter::Pixelate: return u"Pixelate"_q;
	case Filter::Blur: return u"Blur"_q;
	case Filter::Sharpen: return u"Sharpen"_q;
	case Filter::Emboss: return u"Emboss"_q;
	case Filter::Noise: return u"Film grain"_q;
	case Filter::RemoveBg: return u"Remove background (Smart Auto)"_q;
	case Filter::StickerOutline: return u"Sticker outline + drop shadow"_q;
	case Filter::ChromaticPrism: return u"Overdrive: Chromatic Prism (RGB)"_q;
	case Filter::VhsScanlines: return u"Overdrive: VHS / CRT Scanlines"_q;
	case Filter::DeepGlow: return u"Overdrive: Deep Glow / Bloom"_q;
	case Filter::ThermalVision: return u"Overdrive: Thermal Vision"_q;
	case Filter::HalftoneManga: return u"Overdrive: Halftone Manga"_q;
	case Filter::PsxRetro: return u"Overdrive: PSX Retro"_q;
	}
	return QString();
}

QImage ApplyFilter(const QImage &source, Filter filter) {
	auto image = Premultiplied(source);
	const auto perPixel = [&](Fn<QRgb(int r, int g, int b, int a)> map) {
		for (auto y = 0; y != image.height(); ++y) {
			auto line = reinterpret_cast<QRgb*>(image.scanLine(y));
			for (auto x = 0; x != image.width(); ++x) {
				const auto c = line[x];
				const auto a = qAlpha(c);
				if (!a) {
					continue;
				}
				line[x] = map(qRed(c), qGreen(c), qBlue(c), a);
			}
		}
	};
	switch (filter) {
	case Filter::Grayscale:
		perPixel([](int r, int g, int b, int a) {
			const auto v = Clamp255(0.299 * r + 0.587 * g + 0.114 * b);
			return qRgba(v, v, v, a);
		});
		break;
	case Filter::Sepia:
		perPixel([](int r, int g, int b, int a) {
			return qRgba(
				std::min(Clamp255(0.393 * r + 0.769 * g + 0.189 * b), a),
				std::min(Clamp255(0.349 * r + 0.686 * g + 0.168 * b), a),
				std::min(Clamp255(0.272 * r + 0.534 * g + 0.131 * b), a),
				a);
		});
		break;
	case Filter::Invert:
		perPixel([](int r, int g, int b, int a) {
			return qRgba(a - r, a - g, a - b, a);
		});
		break;
	case Filter::Posterize:
		perPixel([](int r, int g, int b, int a) {
			const auto step = [&](int v) {
				const auto straight = v * 255. / a;
				const auto level = std::round(straight / 255. * 4.) / 4. * 255.;
				return Clamp255(level * a / 255.);
			};
			return qRgba(step(r), step(g), step(b), a);
		});
		break;
	case Filter::Pixelate: {
		const auto block = std::max(std::max(image.width(), image.height()) / 120, 4);
		const auto small = image.scaled(
			std::max(image.width() / block, 1),
			std::max(image.height() / block, 1),
			Qt::IgnoreAspectRatio,
			Qt::SmoothTransformation);
		image = small.scaled(image.size(), Qt::IgnoreAspectRatio, Qt::FastTransformation);
	} break;
	case Filter::Blur:
		image = EditorExt::BlurImage(image, std::max(image.width() / 300, 3));
		break;
	case Filter::Sharpen:
		image = UnsharpMask(image, 1.2, 2);
		break;
	case Filter::Emboss: {
		const auto copy = image;
		for (auto y = 1; y + 1 < image.height(); ++y) {
			auto line = reinterpret_cast<QRgb*>(image.scanLine(y));
			const auto up = reinterpret_cast<const QRgb*>(copy.constScanLine(y - 1));
			const auto down = reinterpret_cast<const QRgb*>(copy.constScanLine(y + 1));
			for (auto x = 1; x + 1 < image.width(); ++x) {
				const auto a = qAlpha(line[x]);
				if (!a) {
					continue;
				}
				const auto luma = [](QRgb c) {
					return 0.299 * qRed(c) + 0.587 * qGreen(c) + 0.114 * qBlue(c);
				};
				const auto v = Clamp255(128. + luma(down[x + 1]) - luma(up[x - 1]));
				const auto p = v * a / 255;
				line[x] = qRgba(p, p, p, a);
			}
		}
	} break;
	case Filter::Noise: {
		auto values = Adjustments();
		values.noise = 30.;
		image = ApplyAdjustments(image, values);
	} break;
	case Filter::RemoveBg: {
		image = Premultiplied(Xogram::MediaTools::RemoveBackgroundSmart(image, 34));
	} break;
	case Filter::StickerOutline: {
		const auto origSize = image.size();
		auto out = Xogram::MediaTools::RenderStickerImage(
			image, false, 34, std::max(4, std::min(origSize.width(), origSize.height()) / 64), Qt::white, true);
		if (!out.isNull()) {
			auto canvas = QImage(origSize, QImage::Format_ARGB32_Premultiplied);
			canvas.fill(Qt::transparent);
			const auto scaled = out.scaled(origSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
			QPainter p(&canvas);
			p.drawImage((origSize.width() - scaled.width()) / 2, (origSize.height() - scaled.height()) / 2, scaled);
			image = std::move(canvas);
		}
	} break;
	case Filter::ChromaticPrism: {
		const auto copy = image.convertToFormat(QImage::Format_ARGB32);
		const auto w = copy.width();
		const auto h = copy.height();
		const auto shift = std::max(3, w / 90);
		auto out = QImage(w, h, QImage::Format_ARGB32);
		for (int y = 0; y != h; ++y) {
			const auto *src = reinterpret_cast<const QRgb*>(copy.constScanLine(y));
			auto *dst = reinterpret_cast<QRgb*>(out.scanLine(y));
			for (int x = 0; x != w; ++x) {
				const auto rx = std::clamp(x - shift, 0, w - 1);
				const auto bx = std::clamp(x + shift, 0, w - 1);
				dst[x] = qRgba(qRed(src[rx]), qGreen(src[x]), qBlue(src[bx]), qAlpha(src[x]));
			}
		}
		image = Premultiplied(out);
	} break;
	case Filter::VhsScanlines: {
		const auto copy = image.convertToFormat(QImage::Format_ARGB32);
		const auto w = copy.width();
		const auto h = copy.height();
		const auto shift = std::max(2, w / 140);
		auto out = QImage(w, h, QImage::Format_ARGB32);
		for (int y = 0; y != h; ++y) {
			const auto *src = reinterpret_cast<const QRgb*>(copy.constScanLine(y));
			auto *dst = reinterpret_cast<QRgb*>(out.scanLine(y));
			const double darkLine = (y % 3 == 0) ? 0.72 : 1.0;
			for (int x = 0; x != w; ++x) {
				const auto rx = std::clamp(x - shift, 0, w - 1);
				const auto bx = std::clamp(x + shift, 0, w - 1);
				const int r = int(std::clamp(qRed(src[rx]) * darkLine * 1.08, 0.0, 255.0));
				const int g = int(std::clamp(qGreen(src[x]) * darkLine, 0.0, 255.0));
				const int b = int(std::clamp(qBlue(src[bx]) * darkLine * 1.05, 0.0, 255.0));
				dst[x] = qRgba(r, g, b, qAlpha(src[x]));
			}
		}
		image = Premultiplied(out);
	} break;
	case Filter::DeepGlow: {
		auto bright = image.convertToFormat(QImage::Format_ARGB32);
		for (int y = 0; y != bright.height(); ++y) {
			auto *line = reinterpret_cast<QRgb*>(bright.scanLine(y));
			for (int x = 0; x != bright.width(); ++x) {
				const auto c = line[x];
				const auto lum = (qRed(c) * 77 + qGreen(c) * 150 + qBlue(c) * 29) >> 8;
				if (lum < 130) {
					line[x] = qRgba(0, 0, 0, qAlpha(c));
				} else {
					const auto k = (lum - 130) / 125.0;
					line[x] = qRgba(int(qRed(c) * k), int(qGreen(c) * k), int(qBlue(c) * k), qAlpha(c));
				}
			}
		}
		auto bloom = Xogram::Appearance::FastBlurImage(Premultiplied(bright), 18);
		QPainter p(&image);
		p.setCompositionMode(QPainter::CompositionMode_Screen);
		p.setOpacity(0.75);
		p.drawImage(0, 0, bloom);
	} break;
	case Filter::ThermalVision: {
		perPixel([](int r, int g, int b, int a) {
			const int ur = r * 255 / a;
			const int ug = g * 255 / a;
			const int ub = b * 255 / a;
			const int lum = (ur * 77 + ug * 150 + ub * 29) >> 8;
			const int nr = std::clamp(int(lum * 1.8), 0, 255);
			const int ng = std::clamp(255 - std::abs(lum - 140) * 2, 0, 255);
			const int nb = std::clamp(int((255 - lum) * 1.6), 0, 255);
			return qRgba(nr * a / 255, ng * a / 255, nb * a / 255, a);
		});
	} break;
	case Filter::HalftoneManga: {
		const auto copy = image.convertToFormat(QImage::Format_ARGB32);
		const auto w = copy.width();
		const auto h = copy.height();
		const auto cell = std::max(4, std::min(w, h) / 110);
		auto out = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
		out.fill(Qt::white);
		QPainter p(&out);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(18, 20, 26));
		for (int y = 0; y < h; y += cell) {
			for (int x = 0; x < w; x += cell) {
				const auto c = copy.pixel(std::min(x + cell / 2, w - 1), std::min(y + cell / 2, h - 1));
				if (qAlpha(c) < 16) continue;
				const double lum = (qRed(c) * 0.299 + qGreen(c) * 0.587 + qBlue(c) * 0.114) / 255.0;
				const double radius = (1.0 - lum) * (cell * 0.62);
				if (radius > 0.4) {
					p.drawEllipse(QPointF(x + cell * 0.5, y + cell * 0.5), radius, radius);
				}
			}
		}
		image = std::move(out);
	} break;
	case Filter::PsxRetro: {
		const auto origSize = image.size();
		const auto small = image.scaled(
			std::max(64, origSize.width() / 4),
			std::max(64, origSize.height() / 4),
			Qt::IgnoreAspectRatio,
			Qt::FastTransformation).convertToFormat(QImage::Format_ARGB32);
		auto quant = small;
		for (int y = 0; y != quant.height(); ++y) {
			auto *line = reinterpret_cast<QRgb*>(quant.scanLine(y));
			for (int x = 0; x != quant.width(); ++x) {
				const auto c = line[x];
				// 15-bit PSX color quantization (5 bits per channel) + subtle Bayer dither
				const int d = ((x & 1) * 2 + (y & 1)) * 2 - 3;
				const int r = (std::clamp(qRed(c) + d, 0, 255) & 0xF8);
				const int g = (std::clamp(qGreen(c) + d, 0, 255) & 0xF8);
				const int b = (std::clamp(qBlue(c) + d, 0, 255) & 0xF8);
				line[x] = qRgba(r, g, b, qAlpha(c));
			}
		}
		image = Premultiplied(quant.scaled(origSize, Qt::IgnoreAspectRatio, Qt::FastTransformation));
	} break;
	}
	return image;
}

// --- The panel -----------------------------------------------------------------

class AdjustDock::Content final : public Ui::RpWidget {
public:
	Content(QWidget *parent, not_null<Adjustments*> values, Fn<void()> changed)
	: RpWidget(parent)
	, _values(values)
	, _changed(std::move(changed)) {
		setMouseTracking(true);
		_presets = Ui::CreateChild<FlowRow>(this, Px(4));
		for (const auto &name : PresetNames()) {
			const auto button = Ui::CreateChild<TextButton>(_presets, name);
			button->setClickedCallback([=](QPoint) {
				*_values = PresetAdjustments(name, _image);
				sync();
				_changed();
			});
		}
		const auto section = [&](QString title) {
			_sections.push_back({ title, int(_sliders.size()) });
		};
		const auto slider = [&](QString label, double *field, double min, double max, int decimals = 0) {
			const auto widget = Ui::CreateChild<ValueSlider>(this, ValueSlider::Args{
				.label = label,
				.value = *field,
				.min = min,
				.max = max,
				.decimals = decimals,
				.changed = [=](double value) {
					*field = value;
					_changed();
				},
			});
			_sliders.push_back({ widget, field });
		};
		section(u"Light"_q);
		slider(u"Exposure"_q, &values->exposure, -3., 3., 2);
		slider(u"Contrast"_q, &values->contrast, -100., 100.);
		slider(u"Highlights"_q, &values->highlights, -100., 100.);
		slider(u"Shadows"_q, &values->shadows, -100., 100.);
		slider(u"Whites"_q, &values->whites, -100., 100.);
		slider(u"Blacks"_q, &values->blacks, -100., 100.);
		section(u"Levels"_q);
		slider(u"Black point"_q, &values->levelsBlack, 0., 240.);
		slider(u"Midtone"_q, &values->levelsGamma, 0.1, 3.0, 2);
		slider(u"White point"_q, &values->levelsWhite, 15., 255.);
		section(u"Color"_q);
		slider(u"Temperature"_q, &values->temperature, -100., 100.);
		slider(u"Tint"_q, &values->tint, -100., 100.);
		slider(u"Vibrance"_q, &values->vibrance, -100., 100.);
		slider(u"Saturation"_q, &values->saturation, -100., 100.);
		section(u"HSL Selective"_q);
		_hslRow = Ui::CreateChild<FlowRow>(this, Px(3));
		{
			const auto names = std::array<QString, 7>{
				u"All"_q, u"Reds"_q, u"Yel"_q, u"Grn"_q, u"Cyn"_q, u"Blu"_q, u"Mag"_q,
			};
			for (int i = 0; i != 7; ++i) {
				const auto btn = Ui::CreateChild<TextButton>(_hslRow, names[i]);
				btn->setActive(i == _hslBand);
				btn->setClickedCallback([=](QPoint) {
					_hslBand = i;
					syncHsl();
				});
				_hslButtons.push_back(btn);
			}
		}
		_hslHue = Ui::CreateChild<ValueSlider>(this, ValueSlider::Args{
			.label = u"Hue"_q,
			.value = 0.,
			.min = -180.,
			.max = 180.,
			.suffix = u"°"_q,
			.changed = [=](double value) {
				_values->hsl[_hslBand].hue = value;
				_changed();
			},
		});
		_hslSat = Ui::CreateChild<ValueSlider>(this, ValueSlider::Args{
			.label = u"Sat"_q,
			.value = 0.,
			.min = -100.,
			.max = 100.,
			.changed = [=](double value) {
				_values->hsl[_hslBand].saturation = value;
				_changed();
			},
		});
		_hslLight = Ui::CreateChild<ValueSlider>(this, ValueSlider::Args{
			.label = u"Light"_q,
			.value = 0.,
			.min = -100.,
			.max = 100.,
			.changed = [=](double value) {
				_values->hsl[_hslBand].lightness = value;
				_changed();
			},
		});
		section(u"Curve"_q);
		_curveRow = Ui::CreateChild<FlowRow>(this, Px(4));
		{
			const auto names = std::array<QString, 4>{
				u"RGB"_q, u"Red"_q, u"Green"_q, u"Blue"_q,
			};
			for (int i = 0; i != 4; ++i) {
				const auto btn = Ui::CreateChild<TextButton>(_curveRow, names[i]);
				btn->setActive(i == _curveChannel);
				btn->setClickedCallback([=](QPoint) {
					_curveChannel = i;
					for (int k = 0; k != int(_curveButtons.size()); ++k) {
						_curveButtons[k]->setActive(k == _curveChannel);
					}
					update();
				});
				_curveButtons.push_back(btn);
			}
			const auto resetCh = Ui::CreateChild<TextButton>(_curveRow, u"Reset"_q);
			resetCh->setClickedCallback([=](QPoint) {
				activeCurve() = { { 0., 0. }, { 1., 1. } };
				_changed();
				update();
			});
		}
		section(u"Detail and effects"_q);
		slider(u"Sharpen"_q, &values->sharpen, 0., 100.);
		slider(u"Blur"_q, &values->blur, 0., 60.);
		slider(u"Grain"_q, &values->noise, 0., 100.);
		slider(u"Vignette"_q, &values->vignette, -100., 100.);
		ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());
	}

	void setImage(QImage image) {
		_image = std::move(image);
		_histogram = Histogram(_image);
		update();
	}

	void sync() {
		for (const auto &[slider, field] : _sliders) {
			slider->setValue(*field);
		}
		syncHsl();
		update();
	}

	void relayout(int width) {
		const auto pad = Px(10);
		auto y = pad;
		_histogramRect = QRect(pad, y, width - pad * 2, Px(64));
		y += Px(64) + Px(8);
		_presets->resize(width - pad * 2, _presets->heightForWidth(width - pad * 2));
		_presets->move(pad, y);
		_presets->relayout();
		y += _presets->height() + Px(6);
		_titles.clear();
		auto section = 0;
		for (auto i = 0; i <= int(_sliders.size()); ++i) {
			while (section < int(_sections.size())
				&& _sections[section].second == i) {
				_titles.push_back({ QRect(pad, y, width - pad * 2, Px(28)), _sections[section].first });
				y += Px(28);
				if (_sections[section].first == u"HSL Selective"_q) {
					_hslRow->resize(width - pad * 2, _hslRow->heightForWidth(width - pad * 2));
					_hslRow->move(pad, y);
					_hslRow->relayout();
					y += _hslRow->height() + Px(6);
					for (auto *s : { _hslHue, _hslSat, _hslLight }) {
						s->setGeometry(pad, y, width - pad * 2, Px(26));
						y += Px(30);
					}
				} else if (_sections[section].first == u"Curve"_q) {
					_curveRow->resize(width - pad * 2, _curveRow->heightForWidth(width - pad * 2));
					_curveRow->move(pad, y);
					_curveRow->relayout();
					y += _curveRow->height() + Px(6);
					const auto side = width - pad * 2;
					_curveRect = QRect(pad, y, side, std::min(side, Px(190)));
					y += _curveRect.height() + Px(8);
				}
				++section;
			}
			if (i < int(_sliders.size())) {
				_sliders[i].first->setGeometry(pad, y, width - pad * 2, Px(26));
				y += Px(30);
			}
		}
		resize(width, y + pad);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto &theme = CurrentTheme();
		p.fillRect(rect(), theme.window);
		// Histogram.
		p.setPen(Qt::NoPen);
		p.setBrush(theme.panel);
		p.drawRoundedRect(_histogramRect, Px(6), Px(6));
		auto peak = 1;
		for (const auto count : _histogram) {
			peak = std::max(peak, count);
		}
		auto path = QPainterPath(QPointF(_histogramRect.left(), _histogramRect.bottom()));
		for (auto i = 0; i != 256; ++i) {
			const auto x = _histogramRect.left() + _histogramRect.width() * i / 255.;
			const auto v = std::sqrt(_histogram[i] / double(peak));
			path.lineTo(x, _histogramRect.bottom() - v * (_histogramRect.height() - 4));
		}
		path.lineTo(_histogramRect.right(), _histogramRect.bottom());
		path.closeSubpath();
		p.setBrush(Mix(theme.fg, theme.panel, 0.55));
		p.drawPath(path);
		// Titles.
		p.setFont(st::semiboldFont->f);
		p.setPen(theme.fg);
		for (const auto &[rect, title] : _titles) {
			p.drawText(rect, Qt::AlignLeft | Qt::AlignVCenter, title);
		}
		// The curve (active channel bold + inactive channel curves subtly behind).
		if (!_curveRect.isEmpty()) {
			p.setPen(QPen(theme.border, 1));
			p.setBrush(theme.panel);
			p.drawRoundedRect(_curveRect, Px(6), Px(6));
			p.setPen(QPen(Mix(theme.border, theme.panel, 0.3), 1, Qt::DashLine));
			for (auto i = 1; i != 4; ++i) {
				const auto x = _curveRect.left() + _curveRect.width() * i / 4.;
				const auto y = _curveRect.top() + _curveRect.height() * i / 4.;
				p.drawLine(QPointF(x, _curveRect.top()), QPointF(x, _curveRect.bottom()));
				p.drawLine(QPointF(_curveRect.left(), y), QPointF(_curveRect.right(), y));
			}
			const auto channelColor = [&](int ch, bool active) {
				QColor c = (ch == 1)
					? QColor(0xff, 0x52, 0x60)
					: (ch == 2)
					? QColor(0x4d, 0xe8, 0x7a)
					: (ch == 3)
					? QColor(0x52, 0xa8, 0xff)
					: theme.fg;
				if (!active) {
					c.setAlpha(70);
				}
				return c;
			};
			const auto drawCurve = [&](const std::vector<QPointF> &pts, QColor col, double width) {
				const auto curve = MonotoneCurve(pts);
				auto line = QPainterPath();
				for (auto i = 0; i <= 100; ++i) {
					const auto x = i / 100.;
					const auto point = toCurve(QPointF(x, Clamp01(curve.at(x))));
					if (!i) {
						line.moveTo(point);
					} else {
						line.lineTo(point);
					}
				}
				p.setPen(QPen(col, width));
				p.setBrush(Qt::NoBrush);
				p.drawPath(line);
			};
			for (int ch = 0; ch != 4; ++ch) {
				if (ch != _curveChannel) {
					drawCurve(curveAt(ch), channelColor(ch, false), 1.2);
				}
			}
			const auto &activePts = activeCurve();
			const auto activeCol = channelColor(_curveChannel, true);
			drawCurve(activePts, activeCol, 2.2);
			p.setBrush(theme.window);
			p.setPen(QPen((_curveChannel == 0) ? theme.accent : activeCol, 2));
			for (auto i = 0; i != int(activePts.size()); ++i) {
				const auto point = toCurve(activePts[i]);
				p.drawEllipse(point, Px(5), Px(5));
			}
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (!_curveRect.contains(e->pos())) {
			return;
		}
		auto &points = activeCurve();
		const auto value = fromCurve(e->position());
		for (auto i = 0; i != int(points.size()); ++i) {
			if ((toCurve(points[i]) - e->position()).manhattanLength() < Px(10)) {
				if (e->button() == Qt::RightButton
					&& i > 0
					&& i + 1 < int(points.size())) {
					points.erase(points.begin() + i);
					_changed();
					update();
					return;
				}
				_dragging = i;
				return;
			}
		}
		if (e->button() == Qt::LeftButton) {
			points.push_back(value);
			ranges::sort(points, ranges::less(), &QPointF::x);
			_dragging = int(ranges::find(points, value) - begin(points));
			_changed();
			update();
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_dragging < 0) {
			setCursor(_curveRect.contains(e->pos())
				? style::cur_pointer
				: style::cur_default);
			return;
		}
		auto &points = activeCurve();
		auto value = fromCurve(e->position());
		// The ends stay at the ends, others between their neighbors.
		if (_dragging == 0) {
			value.setX(0.);
		} else if (_dragging + 1 == int(points.size())) {
			value.setX(1.);
		} else {
			const auto lo = points[_dragging - 1].x() + 0.01;
			const auto hi = points[_dragging + 1].x() - 0.01;
			value.setX((lo <= hi) ? std::clamp(value.x(), lo, hi) : ((lo + hi) / 2.));
		}
		points[_dragging] = value;
		_changed();
		update();
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		_dragging = -1;
	}

private:
	void syncHsl() {
		for (int i = 0; i != int(_hslButtons.size()); ++i) {
			_hslButtons[i]->setActive(i == _hslBand);
		}
		const auto &b = _values->hsl[_hslBand];
		_hslHue->setValue(b.hue);
		_hslSat->setValue(b.saturation);
		_hslLight->setValue(b.lightness);
	}

	[[nodiscard]] std::vector<QPointF> &curveAt(int ch) {
		if (ch == 1) return _values->curveR;
		if (ch == 2) return _values->curveG;
		if (ch == 3) return _values->curveB;
		return _values->curve;
	}

	[[nodiscard]] std::vector<QPointF> &activeCurve() {
		return curveAt(_curveChannel);
	}

	[[nodiscard]] QPointF toCurve(QPointF value) const {
		return QPointF(
			_curveRect.left() + value.x() * _curveRect.width(),
			_curveRect.bottom() - value.y() * _curveRect.height());
	}

	[[nodiscard]] QPointF fromCurve(QPointF point) const {
		return QPointF(
			Clamp01((point.x() - _curveRect.left()) / std::max(_curveRect.width(), 1)),
			Clamp01((_curveRect.bottom() - point.y()) / std::max(_curveRect.height(), 1)));
	}

	const not_null<Adjustments*> _values;
	const Fn<void()> _changed;
	FlowRow *_presets = nullptr;
	FlowRow *_hslRow = nullptr;
	std::vector<TextButton*> _hslButtons;
	ValueSlider *_hslHue = nullptr;
	ValueSlider *_hslSat = nullptr;
	ValueSlider *_hslLight = nullptr;
	int _hslBand = 0;
	FlowRow *_curveRow = nullptr;
	std::vector<TextButton*> _curveButtons;
	int _curveChannel = 0;
	std::vector<std::pair<ValueSlider*, double*>> _sliders;
	std::vector<std::pair<QString, int>> _sections;
	std::vector<std::pair<QRect, QString>> _titles;
	QRect _histogramRect;
	QRect _curveRect;
	QImage _image;
	std::array<int, 256> _histogram = {};
	int _dragging = -1;

};

AdjustDock::AdjustDock(
	QWidget *parent,
	Fn<Document*()> document,
	Fn<void(std::optional<QImage>)> preview)
: RpWidget(parent)
, _document(std::move(document))
, _preview(std::move(preview)) {
	_scroll = Ui::CreateChild<Ui::ScrollArea>(this, st::defaultScrollArea);
	_content = _scroll->setOwnedWidget(object_ptr<Content>(
		_scroll,
		&_values,
		[=] { changed(); }));
	_apply = Ui::CreateChild<TextButton>(this, u"Apply to the layer"_q, true);
	_apply->setClickedCallback([=](QPoint) { apply(); });
	_reset = Ui::CreateChild<TextButton>(this, u"Reset"_q);
	_reset->setClickedCallback([=](QPoint) { reset(); });
	ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());
}

void AdjustDock::activate() {
	const auto document = _document();
	const auto layer = document ? document->active() : nullptr;
	if (!layer) {
		return;
	}
	if (_active && _layerId == layer->id
		&& _source.cacheKey() == layer->image.cacheKey()) {
		return;
	}
	_active = true;
	_layerId = layer->id;
	_source = layer->image;
	_content->setImage(_source);
	if (!_values.identity()) {
		compute();
	}
}

void AdjustDock::deactivate() {
	_active = false;
	++_generation;
	_preview(std::nullopt);
}

void AdjustDock::changed() {
	const auto weak = base::make_weak(this);
	const auto generation = ++_generation;
	// The last change in a frame wins.
	crl::on_main(this, [=] {
		if (generation == _generation) {
			compute();
		}
	});
}

void AdjustDock::compute() {
	if (!_active || _source.isNull()) {
		return;
	}
	if (_values.identity()) {
		_preview(std::nullopt);
		return;
	}
	const auto generation = ++_generation;
	const auto source = _source;
	const auto values = _values;
	const auto document = _document();
	const auto selection = document ? document->selection() : QPainterPath();
	const auto weak = base::make_weak(this);
	crl::async([=] {
		auto result = ApplyAdjustments(source, values);
		if (!selection.isEmpty()) {
			result = result.convertToFormat(QImage::Format_ARGB32_Premultiplied);
			LimitToSelection(
				result,
				result.rect(),
				source.convertToFormat(QImage::Format_ARGB32_Premultiplied),
				PathMask(selection, result.size(), true));
		}
		crl::on_main(weak, [=, result = std::move(result)] {
			if (generation == _generation && _active) {
				_preview(result);
			}
		});
	});
}

void AdjustDock::apply() {
	const auto document = _document();
	if (!document || _values.identity()) {
		return;
	}
	const auto index = document->indexOf(_layerId);
	if (index < 0) {
		return;
	}
	auto &layer = document->layers()[index];
	if (layer.locked) {
		return;
	}
	auto result = ApplyAdjustments(_source, _values);
	const auto &selection = document->selection();
	if (!selection.isEmpty()) {
		result = result.convertToFormat(QImage::Format_ARGB32_Premultiplied);
		LimitToSelection(
			result,
			result.rect(),
			_source.convertToFormat(QImage::Format_ARGB32_Premultiplied),
			document->selectionCoverage());
	}
	const auto before = layer.image;
	layer.image = result;
	++_generation;
	_preview(std::nullopt);
	_values = Adjustments();
	_content->sync();
	_source = layer.image;
	_content->setImage(_source);
	document->pushPixels(layer.id, document->rect(), before, u"Adjustments"_q);
	document->repaint();
}

void AdjustDock::reset() {
	_values = Adjustments();
	_content->sync();
	changed();
}

void AdjustDock::resizeEvent(QResizeEvent *e) {
	const auto bottom = Px(44);
	_scroll->setGeometry(0, 0, width(), height() - bottom);
	_content->relayout(width());
	_reset->moveToLeft(width() - _reset->width() - Px(10), height() - bottom + Px(8));
	_apply->moveToLeft(_reset->x() - _apply->width() - Px(6), height() - bottom + Px(8));
}

void AdjustDock::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto &theme = CurrentTheme();
	p.fillRect(e->rect(), theme.window);
	p.fillRect(0, height() - Px(44), width(), 1, theme.border);
}

} // namespace Xogram::Studio
