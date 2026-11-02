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

QImage PathMask(const QPainterPath &path, QSize size) {
	auto result = QImage(size, QImage::Format_Grayscale8);
	result.fill(0);
	if (!path.isEmpty()) {
		auto p = QPainter(&result);
		p.fillPath(path, Qt::white);
	}
	return result;
}

QPainterPath MaskToPath(const QImage &mask) {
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
		if (polygon.size() > 2) {
			result.addPolygon(polygon);
			result.closeSubpath();
		}
	}
	return result;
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
