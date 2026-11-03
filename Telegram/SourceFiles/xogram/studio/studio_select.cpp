// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/studio/studio_select.h"

#include <QtGui/QPainter>

namespace Xogram::Studio {

QImage WandMask(
		const QImage &source,
		QPoint seed,
		int tolerance,
		bool contiguous) {
	const auto image = (source.format() == QImage::Format_ARGB32_Premultiplied)
		? source
		: source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	const auto w = image.width();
	const auto h = image.height();
	auto result = QImage(image.size(), QImage::Format_Grayscale8);
	result.fill(0);
	if (!QRect(0, 0, w, h).contains(seed)) {
		return result;
	}
	const auto pixels = reinterpret_cast<const uint32*>(image.constBits());
	const auto stride = image.bytesPerLine() / 4;
	const auto at = [&](int x, int y) { return pixels[y * stride + x]; };
	const auto target = at(seed.x(), seed.y());
	const auto similar = [&](uint32 value) {
		if (value == target) {
			return true;
		}
		for (auto shift = 0; shift != 32; shift += 8) {
			const auto a = int((value >> shift) & 0xFF);
			const auto b = int((target >> shift) & 0xFF);
			if (std::abs(a - b) > tolerance) {
				return false;
			}
		}
		return true;
	};
	const auto mask = result.bits();
	const auto maskStride = result.bytesPerLine();
	const auto marked = [&](int x, int y) -> uchar& {
		return mask[y * maskStride + x];
	};
	if (!contiguous) {
		for (auto y = 0; y != h; ++y) {
			for (auto x = 0; x != w; ++x) {
				if (similar(at(x, y))) {
					marked(x, y) = 255;
				}
			}
		}
		return result;
	}
	auto stack = std::vector<QPoint>{ seed };
	while (!stack.empty()) {
		const auto point = stack.back();
		stack.pop_back();
		const auto y = point.y();
		auto x = point.x();
		if (marked(x, y) || !similar(at(x, y))) {
			continue;
		}
		while (x > 0 && !marked(x - 1, y) && similar(at(x - 1, y))) {
			--x;
		}
		auto aboveOpen = false;
		auto belowOpen = false;
		for (; x < w && !marked(x, y) && similar(at(x, y)); ++x) {
			marked(x, y) = 255;
			if (y > 0) {
				const auto open = !marked(x, y - 1) && similar(at(x, y - 1));
				if (open && !aboveOpen) {
					stack.emplace_back(x, y - 1);
				}
				aboveOpen = open;
			}
			if (y + 1 < h) {
				const auto open = !marked(x, y + 1) && similar(at(x, y + 1));
				if (open && !belowOpen) {
					stack.emplace_back(x, y + 1);
				}
				belowOpen = open;
			}
		}
	}
	return result;
}

QImage PathMask(const QPainterPath &path, QSize size, bool smooth) {
	auto result = QImage(size, QImage::Format_Grayscale8);
	result.fill(0);
	if (!path.isEmpty()) {
		auto p = QPainter(&result);
		p.setRenderHint(QPainter::Antialiasing, smooth);
		p.fillPath(path, Qt::white);
	}
	return result;
}

void LimitToSelection(
		QImage &image,
		QRect area,
		const QImage &before,
		const QImage &mask,
		QPoint maskOrigin) {
	area = area.intersected(image.rect());
	for (auto y = area.top(); y <= area.bottom(); ++y) {
		const auto my = y + maskOrigin.y();
		auto line = reinterpret_cast<uint32*>(image.scanLine(y));
		const auto old = reinterpret_cast<const uint32*>(
			before.constScanLine(y - area.top()));
		const auto m = (my >= 0 && my < mask.height())
			? mask.constScanLine(my)
			: nullptr;
		for (auto x = area.left(); x <= area.right(); ++x) {
			const auto mx = x + maskOrigin.x();
			const auto k = (m && mx >= 0 && mx < mask.width()) ? int(m[mx]) : 0;
			const auto b = old[x - area.left()];
			if (k == 255) {
				continue;
			} else if (!k) {
				line[x] = b;
				continue;
			}
			const auto a = line[x];
			auto result = uint32(0);
			for (auto shift = 0; shift != 32; shift += 8) {
				const auto from = int((b >> shift) & 0xFF);
				const auto to = int((a >> shift) & 0xFF);
				result |= uint32(from + ((to - from) * k + 127) / 255) << shift;
			}
			line[x] = result;
		}
	}
}

QPainterPath MaskToPath(const QImage &mask, bool smooth) {
	const auto w = mask.width();
	const auto h = mask.height();
	const auto bits = mask.constBits();
	const auto stride = mask.bytesPerLine();
	const auto inside = [&](int x, int y) {
		return x >= 0 && y >= 0 && x < w && y < h
			&& bits[y * stride + x] >= 128;
	};
	// Pixel sides between selected and not, clockwise around the selected.
	struct Edge {
		quint64 from = 0;
		quint64 to = 0;
	};
	const auto key = [&](int x, int y) {
		return (quint64(y) << 32) | quint64(uint32(x));
	};
	auto edges = std::vector<Edge>();
	for (auto y = 0; y != h; ++y) {
		for (auto x = 0; x != w; ++x) {
			if (!inside(x, y)) {
				continue;
			}
			if (!inside(x, y - 1)) {
				edges.push_back({ key(x, y), key(x + 1, y) });
			}
			if (!inside(x + 1, y)) {
				edges.push_back({ key(x + 1, y), key(x + 1, y + 1) });
			}
			if (!inside(x, y + 1)) {
				edges.push_back({ key(x + 1, y + 1), key(x, y + 1) });
			}
			if (!inside(x - 1, y)) {
				edges.push_back({ key(x, y + 1), key(x, y) });
			}
		}
	}
	auto result = QPainterPath();
	result.setFillRule(Qt::OddEvenFill);
	if (edges.empty()) {
		return result;
	}
	std::sort(edges.begin(), edges.end(), [](const Edge &a, const Edge &b) {
		return a.from < b.from;
	});
	auto used = std::vector<bool>(edges.size(), false);
	const auto point = [](quint64 k) {
		return QPointF(double(int32(uint32(k & 0xFFFFFFFFULL))), double(k >> 32));
	};
	const auto next = [&](quint64 from) -> int {
		auto i = std::lower_bound(
			edges.begin(),
			edges.end(),
			from,
			[](const Edge &e, quint64 value) { return e.from < value; });
		for (; i != edges.end() && i->from == from; ++i) {
			const auto index = int(i - edges.begin());
			if (!used[index]) {
				return index;
			}
		}
		return -1;
	};
	for (auto start = 0; start != int(edges.size()); ++start) {
		if (used[start]) {
			continue;
		}
		auto polygon = QPolygonF();
		auto index = start;
		auto lastDirection = QPointF();
		while (index >= 0) {
			used[index] = true;
			const auto a = point(edges[index].from);
			const auto b = point(edges[index].to);
			const auto direction = b - a;
			if (polygon.isEmpty() || direction != lastDirection) {
				polygon.push_back(a);
			}
			lastDirection = direction;
			if (edges[index].to == edges[start].from) {
				break;
			}
			index = next(edges[index].to);
		}
		if (smooth && polygon.size() > 2) {
			auto cut = QPolygonF();
			cut.reserve(polygon.size() * 2);
			const auto count = int(polygon.size());
			for (auto k = 0; k != count; ++k) {
				const auto a = polygon[k];
				const auto b = polygon[(k + 1) % count];
				const auto length = std::hypot(b.x() - a.x(), b.y() - a.y());
				const auto t = std::min(0.5, length / 2.) / length;
				cut.push_back(a + (b - a) * t);
				if (t < 0.5) {
					cut.push_back(b - (b - a) * t);
				}
			}
			polygon = std::move(cut);
		}
		if (polygon.size() > 2) {
			result.addPolygon(polygon);
			result.closeSubpath();
		}
	}
	return result;
}

QRect FillRegion(
		QImage &image,
		const QImage &region,
		int grow,
		QColor color,
		bool alphaLocked) {
	const auto w = image.width();
	const auto h = image.height();
	// 0: no, 1: the ring, 2: the region.
	auto marks = std::vector<uchar>(size_t(w) * h, 0);
	auto left = w, top = h, right = -1, bottom = -1;
	for (auto y = 0; y != h; ++y) {
		const auto line = region.constScanLine(y);
		for (auto x = 0; x != w; ++x) {
			if (line[x] >= 128) {
				marks[size_t(y) * w + x] = 2;
				left = std::min(left, x);
				right = std::max(right, x);
				top = std::min(top, y);
				bottom = std::max(bottom, y);
			}
		}
	}
	if (right < 0) {
		return QRect();
	}
	if (grow > 0) {
		// Separable growth: rows, then columns.
		auto rows = marks;
		for (auto y = top; y <= bottom; ++y) {
			auto last = -1000000;
			for (auto x = 0; x != w; ++x) {
				if (marks[size_t(y) * w + x] == 2) {
					last = x;
				} else if (x - last <= grow) {
					rows[size_t(y) * w + x] = 1;
				}
			}
			last = 1000000;
			for (auto x = w - 1; x >= 0; --x) {
				if (marks[size_t(y) * w + x] == 2) {
					last = x;
				} else if (last - x <= grow) {
					rows[size_t(y) * w + x] = 1;
				}
			}
		}
		left = std::max(left - grow, 0);
		right = std::min(right + grow, w - 1);
		auto result = rows;
		for (auto x = left; x <= right; ++x) {
			auto last = -1000000;
			for (auto y = 0; y != h; ++y) {
				if (rows[size_t(y) * w + x]) {
					last = y;
				} else if (y - last <= grow) {
					result[size_t(y) * w + x] = 1;
				}
			}
			last = 1000000;
			for (auto y = h - 1; y >= 0; --y) {
				if (rows[size_t(y) * w + x]) {
					last = y;
				} else if (last - y <= grow) {
					result[size_t(y) * w + x] = 1;
				}
			}
		}
		top = std::max(top - grow, 0);
		bottom = std::min(bottom + grow, h - 1);
		marks = std::move(result);
	}
	const auto c = qPremultiply(color.rgba());
	const auto ca = qAlpha(c);
	const auto scale = [](uint32 value, int k) {
		auto result = uint32(0);
		for (auto shift = 0; shift != 32; shift += 8) {
			result |= ((((value >> shift) & 0xFF) * k + 127) / 255) << shift;
		}
		return result;
	};
	const auto add = [](uint32 a, uint32 b) {
		auto result = uint32(0);
		for (auto shift = 0; shift != 32; shift += 8) {
			result |= std::min(((a >> shift) & 0xFF) + ((b >> shift) & 0xFF), 255u) << shift;
		}
		return result;
	};
	for (auto y = top; y <= bottom; ++y) {
		auto line = reinterpret_cast<uint32*>(image.scanLine(y));
		for (auto x = left; x <= right; ++x) {
			const auto mark = marks[size_t(y) * w + x];
			if (!mark) {
				continue;
			}
			const auto d = line[x];
			const auto da = int(qAlpha(d));
			if (mark == 2) {
				line[x] = alphaLocked
					? add(scale(c, da), scale(d, 255 - ca))
					: add(c, scale(d, 255 - ca));
			} else if (!alphaLocked) {
				line[x] = add(d, scale(c, 255 - da));
			}
		}
	}
	return QRect(left, top, right - left + 1, bottom - top + 1);
}

QRect OpaqueBounds(const QImage &image) {
	const auto w = image.width();
	const auto h = image.height();
	auto left = w, top = h, right = -1, bottom = -1;
	for (auto y = 0; y != h; ++y) {
		const auto line = reinterpret_cast<const uint32*>(image.constScanLine(y));
		auto first = -1;
		for (auto x = 0; x != w; ++x) {
			if (line[x] >> 24) {
				first = x;
				break;
			}
		}
		if (first < 0) {
			continue;
		}
		auto last = first;
		for (auto x = w - 1; x > first; --x) {
			if (line[x] >> 24) {
				last = x;
				break;
			}
		}
		left = std::min(left, first);
		right = std::max(right, last);
		top = std::min(top, y);
		bottom = y;
	}
	return (right < 0) ? QRect() : QRect(left, top, right - left + 1, bottom - top + 1);
}

} // namespace Xogram::Studio
