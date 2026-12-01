// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/studio/studio_import.h"

#include "base/zlib_help.h"

#include <QtCore/QFile>
#include <QtCore/QXmlStreamReader>

namespace Xogram::Studio {
namespace {

constexpr auto kMaxSide = 16384;

[[nodiscard]] QImage Blank(QSize size) {
	auto result = QImage(size, QImage::Format_ARGB32_Premultiplied);
	result.fill(Qt::transparent);
	return result;
}

// --- Krita ------------------------------------------------------------------

// liblzf, as Krita's tiles use it.
[[nodiscard]] QByteArray LzfDecompress(
		const uchar *in,
		int inSize,
		int outSize) {
	auto out = QByteArray(outSize, Qt::Uninitialized);
	auto op = reinterpret_cast<uchar*>(out.data());
	const auto outEnd = op + outSize;
	const auto inEnd = in + inSize;
	while (in < inEnd) {
		auto ctrl = uint(*in++);
		if (ctrl < 32) {
			const auto length = ctrl + 1;
			if (op + length > outEnd || in + length > inEnd) {
				return QByteArray();
			}
			memcpy(op, in, length);
			op += length;
			in += length;
		} else {
			auto length = ctrl >> 5;
			auto ref = op - ((ctrl & 0x1F) << 8) - 1;
			if (length == 7) {
				if (in >= inEnd) {
					return QByteArray();
				}
				length += *in++;
			}
			if (in >= inEnd) {
				return QByteArray();
			}
			ref -= *in++;
			length += 2;
			if (op + length > outEnd
				|| ref < reinterpret_cast<uchar*>(out.data())) {
				return QByteArray();
			}
			while (length--) {
				*op++ = *ref++;
			}
		}
	}
	return (op == outEnd) ? out : QByteArray();
}

[[nodiscard]] Blend KraBlend(const QString &op) {
	static const auto map = base::flat_map<QString, Blend>{
		{ u"multiply"_q, Blend::Multiply },
		{ u"screen"_q, Blend::Screen },
		{ u"overlay"_q, Blend::Overlay },
		{ u"darken"_q, Blend::Darken },
		{ u"lighten"_q, Blend::Lighten },
		{ u"dodge"_q, Blend::ColorDodge },
		{ u"burn"_q, Blend::ColorBurn },
		{ u"hard_light"_q, Blend::HardLight },
		{ u"soft_light"_q, Blend::SoftLight },
		{ u"soft_light_svg"_q, Blend::SoftLight },
		{ u"diff"_q, Blend::Difference },
		{ u"exclusion"_q, Blend::Exclusion },
		{ u"add"_q, Blend::Add },
		{ u"linear_dodge"_q, Blend::Add },
	};
	const auto i = map.find(op);
	return (i != map.end()) ? i->second : Blend::Normal;
}

// A layer of Krita's tiled format, drawn into the picture at `offset`.
[[nodiscard]] bool ReadKraTiles(
		const QByteArray &data,
		QPoint offset,
		QImage &target) {
	auto position = 0;
	const auto line = [&] {
		const auto end = data.indexOf('\n', position);
		if (end < 0) {
			return QByteArray();
		}
		const auto result = data.mid(position, end - position);
		position = end + 1;
		return result;
	};
	auto tileWidth = 64;
	auto tileHeight = 64;
	auto pixelSize = 4;
	auto count = -1;
	while (count < 0) {
		const auto header = line();
		if (header.isEmpty()) {
			return false;
		} else if (header.startsWith("TILEWIDTH ")) {
			tileWidth = header.mid(10).toInt();
		} else if (header.startsWith("TILEHEIGHT ")) {
			tileHeight = header.mid(11).toInt();
		} else if (header.startsWith("PIXELSIZE ")) {
			pixelSize = header.mid(10).toInt();
		} else if (header.startsWith("DATA ")) {
			count = header.mid(5).toInt();
		}
	}
	if (pixelSize != 4 || tileWidth <= 0 || tileHeight <= 0) {
		return false;
	}
	const auto tileBytes = tileWidth * tileHeight * pixelSize;
	for (auto i = 0; i != count; ++i) {
		const auto parts = line().split(',');
		if (parts.size() < 4) {
			return false;
		}
		const auto x = parts[0].toInt();
		const auto y = parts[1].toInt();
		const auto size = parts[3].toInt();
		if (size <= 1 || position + size > data.size()) {
			return false;
		}
		const auto raw = reinterpret_cast<const uchar*>(
			data.constData() + position);
		position += size;
		const auto planar = (raw[0] == 1)
			? LzfDecompress(raw + 1, size - 1, tileBytes)
			: QByteArray(reinterpret_cast<const char*>(raw + 1), size - 1);
		if (planar.size() != tileBytes) {
			return false;
		}
		const auto plane = tileWidth * tileHeight;
		const auto p = reinterpret_cast<const uchar*>(planar.constData());
		for (auto ty = 0; ty != tileHeight; ++ty) {
			const auto py = offset.y() + y + ty;
			if (py < 0 || py >= target.height()) {
				continue;
			}
			auto row = reinterpret_cast<uint32*>(target.scanLine(py));
			for (auto tx = 0; tx != tileWidth; ++tx) {
				const auto px = offset.x() + x + tx;
				if (px < 0 || px >= target.width()) {
					continue;
				}
				const auto k = ty * tileWidth + tx;
				// Krita keeps 8 bit RGBA as B, G, R, A planes.
				row[px] = qPremultiply(qRgba(
					p[k + plane * 2],
					p[k + plane],
					p[k],
					p[k + plane * 3]));
			}
		}
	}
	return true;
}

void ReadKraLayers(
		QXmlStreamReader &xml,
		zlib::FileToRead &zip,
		const QString &folder,
		QSize size,
		std::vector<ImportedLayer> &top) {
	while (xml.readNextStartElement()) {
		if (xml.name() != u"layer"_q) {
			xml.skipCurrentElement();
			continue;
		}
		const auto a = xml.attributes();
		const auto type = a.value(u"nodetype"_q).toString();
		if (type == u"grouplayer"_q) {
			while (xml.readNextStartElement()) {
				if (xml.name() == u"layers"_q) {
					ReadKraLayers(xml, zip, folder, size, top);
				} else {
					xml.skipCurrentElement();
				}
			}
			continue;
		}
		auto layer = ImportedLayer{
			.name = a.value(u"name"_q).toString(),
			.opacity = a.value(u"opacity"_q).toInt() / 255.,
			.visible = (a.value(u"visible"_q) != u"0"_q),
			.blend = KraBlend(a.value(u"compositeop"_q).toString()),
		};
		const auto file = a.value(u"filename"_q).toString();
		const auto offset = QPoint(
			a.value(u"x"_q).toInt(),
			a.value(u"y"_q).toInt());
		const auto colors = a.value(u"colorspacename"_q).toString();
		xml.skipCurrentElement();
		if (type != u"paintlayer"_q || colors != u"RGBA"_q) {
			continue;
		}
		const auto path = folder + u"/layers/"_q + file;
		if (zip.locateFile(path.toUtf8().constData(), zlib::kCaseSensitive)
			!= UNZ_OK) {
			continue;
		}
		const auto data = zip.readCurrentFileContent(512 * 1024 * 1024);
		layer.image = Blank(size);
		if (ReadKraTiles(data, offset, layer.image)) {
			top.push_back(std::move(layer));
		}
	}
}

// --- Photoshop --------------------------------------------------------------

class Reader {
public:
	explicit Reader(const QByteArray &data) : _data(data) {
	}

	[[nodiscard]] bool ok() const {
		return !_failed;
	}
	[[nodiscard]] int position() const {
		return _position;
	}
	void seek(int position) {
		if (position < 0 || position > _data.size()) {
			_failed = true;
		} else {
			_position = position;
		}
	}
	void skip(qint64 count) {
		seek(int(_position + count));
	}
	[[nodiscard]] uint32 u(int bytes) {
		if (_position + bytes > _data.size()) {
			_failed = true;
			return 0;
		}
		auto result = uint32(0);
		for (auto i = 0; i != bytes; ++i) {
			result = (result << 8) | uchar(_data[_position++]);
		}
		return result;
	}
	[[nodiscard]] int32 s32() {
		return int32(u(4));
	}
	[[nodiscard]] int16 s16() {
		return int16(u(2));
	}
	[[nodiscard]] QByteArray bytes(int count) {
		if (count < 0 || _position + count > _data.size()) {
			_failed = true;
			return QByteArray();
		}
		const auto result = _data.mid(_position, count);
		_position += count;
		return result;
	}

private:
	const QByteArray &_data;
	int _position = 0;
	bool _failed = false;

};

[[nodiscard]] Blend PsdBlend(const QByteArray &key) {
	static const auto map = base::flat_map<QByteArray, Blend>{
		{ "mul ", Blend::Multiply },
		{ "scrn", Blend::Screen },
		{ "over", Blend::Overlay },
		{ "dark", Blend::Darken },
		{ "lite", Blend::Lighten },
		{ "div ", Blend::ColorDodge },
		{ "idiv", Blend::ColorBurn },
		{ "hLit", Blend::HardLight },
		{ "sLit", Blend::SoftLight },
		{ "diff", Blend::Difference },
		{ "smud", Blend::Exclusion },
		{ "lddg", Blend::Add },
	};
	const auto i = map.find(key);
	return (i != map.end()) ? i->second : Blend::Normal;
}

// One channel: raw or PackBits rows, `width` x `height` bytes.
[[nodiscard]] QByteArray ReadChannel(
		Reader &reader,
		int compression,
		int width,
		int height) {
	if (compression == 0) {
		return reader.bytes(width * height);
	} else if (compression != 1) {
		return QByteArray();
	}
	auto counts = std::vector<int>(height);
	for (auto &count : counts) {
		count = int(reader.u(2));
	}
	auto result = QByteArray();
	result.reserve(width * height);
	for (const auto count : counts) {
		const auto row = reader.bytes(count);
		auto out = QByteArray();
		for (auto i = 0; i < row.size();) {
			const auto n = int(int8(row[i++]));
			if (n >= 0) {
				out.append(row.mid(i, n + 1));
				i += n + 1;
			} else if (n != -128 && i < row.size()) {
				out.append(QByteArray(1 - n, row[i++]));
			}
		}
		out.resize(width, '\0');
		result.append(out);
	}
	return reader.ok() ? result : QByteArray();
}

} // namespace

bool IsImportable(const QString &path) {
	const auto lower = path.toLower();
	return lower.endsWith(u".kra"_q) || lower.endsWith(u".psd"_q);
}

Imported ImportKra(const QString &path) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return { .error = u"Could not read the file."_q };
	}
	auto zip = zlib::FileToRead(file.readAll());
	if (zip.locateFile("maindoc.xml", zlib::kCaseSensitive) != UNZ_OK) {
		return { .error = u"Not a Krita document."_q };
	}
	const auto main = zip.readCurrentFileContent(16 * 1024 * 1024);
	auto xml = QXmlStreamReader(main);
	auto result = Imported();
	while (!xml.atEnd()) {
		if (!xml.readNextStartElement()) {
			continue;
		}
		if (xml.name() == u"IMAGE"_q) {
			const auto a = xml.attributes();
			result.size = QSize(
				a.value(u"width"_q).toInt(),
				a.value(u"height"_q).toInt());
			if (result.size.isEmpty()
				|| result.size.width() > kMaxSide
				|| result.size.height() > kMaxSide) {
				return { .error = u"The picture size is not supported."_q };
			}
			const auto folder = a.value(u"name"_q).toString();
			while (xml.readNextStartElement()) {
				if (xml.name() == u"layers"_q) {
					auto top = std::vector<ImportedLayer>();
					ReadKraLayers(xml, zip, folder, result.size, top);
					result.layers.assign(top.rbegin(), top.rend());
				} else {
					xml.skipCurrentElement();
				}
			}
			break;
		}
	}
	if (result.layers.empty()) {
		// Other color models: at least the merged picture.
		if (zip.locateFile("mergedimage.png", zlib::kCaseSensitive) == UNZ_OK) {
			auto image = QImage();
			image.loadFromData(zip.readCurrentFileContent(512 * 1024 * 1024));
			if (!image.isNull()) {
				result.size = image.size();
				result.layers.push_back({
					.name = u"Picture"_q,
					.image = image.convertToFormat(
						QImage::Format_ARGB32_Premultiplied),
				});
				return result;
			}
		}
		return { .error = u"No layers that xogram can read."_q };
	}
	return result;
}

Imported ImportPsd(const QString &path) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return { .error = u"Could not read the file."_q };
	}
	const auto data = file.readAll();
	auto reader = Reader(data);
	if (reader.bytes(4) != "8BPS" || reader.u(2) != 1) {
		return { .error = u"Not a Photoshop document."_q };
	}
	reader.skip(6);
	const auto channels = int(reader.u(2));
	const auto height = int(reader.u(4));
	const auto width = int(reader.u(4));
	const auto depth = reader.u(2);
	const auto mode = reader.u(2);
	if (!reader.ok() || depth != 8 || mode != 3
		|| width <= 0 || height <= 0
		|| width > kMaxSide || height > kMaxSide) {
		return { .error = u"Only 8 bit RGB Photoshop files can be opened."_q };
	}
	auto result = Imported{ .size = QSize(width, height) };
	reader.skip(reader.u(4)); // color mode data
	reader.skip(reader.u(4)); // image resources
	const auto layerAndMaskLength = reader.u(4);
	const auto layerAndMaskEnd = reader.position() + int(layerAndMaskLength);
	if (layerAndMaskLength > 0) {
		const auto layerInfoLength = reader.u(4);
		const auto layerInfoEnd = reader.position() + int(layerInfoLength);
		if (layerInfoLength > 0) {
			const auto count = std::abs(int(reader.s16()));
			struct Record {
				QRect rect;
				std::vector<std::pair<int, uint32>> channels;
				QByteArray blend;
				int opacity = 255;
				bool visible = true;
				QString name;
			};
			auto records = std::vector<Record>(count);
			for (auto &record : records) {
				const auto top = reader.s32();
				const auto left = reader.s32();
				const auto bottom = reader.s32();
				const auto right = reader.s32();
				record.rect = QRect(left, top, right - left, bottom - top);
				const auto channelCount = int(reader.u(2));
				for (auto c = 0; c != channelCount; ++c) {
					const auto id = int(reader.s16());
					record.channels.emplace_back(id, reader.u(4));
				}
				reader.skip(4); // 8BIM
				record.blend = reader.bytes(4);
				record.opacity = int(reader.u(1));
				reader.skip(1); // clipping
				record.visible = !(reader.u(1) & 0x02);
				reader.skip(1);
				const auto extra = int(reader.u(4));
				const auto extraEnd = reader.position() + extra;
				reader.skip(reader.u(4)); // the mask
				reader.skip(reader.u(4)); // blending ranges
				const auto nameLength = int(reader.u(1));
				record.name = QString::fromLatin1(reader.bytes(nameLength));
				reader.skip((4 - ((nameLength + 1) % 4)) % 4);
				while (reader.ok() && reader.position() + 12 <= extraEnd) {
					reader.skip(4); // 8BIM
					const auto key = reader.bytes(4);
					const auto rawLength = reader.u(4);
					const auto start = reader.position();
					if (rawLength > quint32(std::max(0, extraEnd - start))) {
						break;
					}
					const auto length = int(rawLength);
					if (key == "luni") {
						const auto chars = reader.u(4);
						const auto maxChars = quint32(std::max(0, (length - 4) / 2));
						const auto safeChars = int(std::min(chars, maxChars));
						auto name = QString();
						name.reserve(safeChars);
						for (auto i = 0; i != safeChars && reader.ok(); ++i) {
							name.append(QChar(ushort(reader.u(2))));
						}
						record.name = name;
					} else if (key == "lsct" || key == "lsdk") {
						record.rect = QRect(); // a group marker
					}
					const auto next = start + length + (length % 2);
					if (next <= start || next > extraEnd) {
						break;
					}
					reader.seek(next);
				}
				reader.seek(extraEnd);
			}
			for (const auto &record : records) {
				const auto w = record.rect.width();
				const auto h = record.rect.height();
				auto planes = base::flat_map<int, QByteArray>();
				for (const auto &[id, length] : record.channels) {
					const auto start = reader.position();
					const auto compression = int(reader.u(2));
					if (w > 0 && h > 0 && id >= -1 && id <= 2) {
						planes[id] = ReadChannel(reader, compression, w, h);
					}
					reader.seek(start + int(length));
				}
				if (!reader.ok()) {
					break;
				}
				if (w <= 0 || h <= 0 || w > kMaxSide || h > kMaxSide
					|| !planes.contains(0)
					|| !planes.contains(1) || !planes.contains(2)) {
					continue;
				}
				const auto pixels = qint64(w) * qint64(h);
				if (pixels > qint64(kMaxSide) * qint64(kMaxSide)) {
					continue;
				}
				auto image = Blank(result.size);
				const auto &r = planes[0];
				const auto &g = planes[1];
				const auto &b = planes[2];
				const auto alpha = planes.contains(-1)
					? planes[-1]
					: QByteArray(int(pixels), char(0xFF));
				if (r.size() < pixels || g.size() < pixels
					|| b.size() < pixels || alpha.size() < pixels) {
					continue;
				}
				for (auto y = 0; y != h; ++y) {
					const auto py = record.rect.y() + y;
					if (py < 0 || py >= height) {
						continue;
					}
					auto row = reinterpret_cast<uint32*>(image.scanLine(py));
					for (auto x = 0; x != w; ++x) {
						const auto px = record.rect.x() + x;
						if (px < 0 || px >= width) {
							continue;
						}
						const auto k = y * w + x;
						row[px] = qPremultiply(qRgba(
							uchar(r[k]),
							uchar(g[k]),
							uchar(b[k]),
							uchar(alpha[k])));
					}
				}
				result.layers.push_back({
					.name = record.name,
					.image = std::move(image),
					.opacity = record.opacity / 255.,
					.visible = record.visible,
					.blend = PsdBlend(record.blend),
				});
			}
		}
		reader.seek(std::max(layerInfoEnd, reader.position()));
	}
	if (!result.layers.empty()) {
		return result;
	}
	// No layers: the merged picture after the layer section.
	reader.seek(layerAndMaskEnd);
	const auto compression = int(reader.u(2));
	auto planes = std::vector<QByteArray>();
	if (compression == 1) {
		if (channels <= 0 || channels > 64) {
			result.error = u"Unsupported channel count in PSD."_q;
			return result;
		}
		// PackBits: all the row counts come first, for every channel.
		auto counts = std::vector<int>(channels * height);
		for (auto &count : counts) {
			count = int(reader.u(2));
		}
		for (auto c = 0; c != std::min(channels, 4); ++c) {
			auto plane = QByteArray();
			for (auto y = 0; y != height; ++y) {
				const auto row = reader.bytes(counts[c * height + y]);
				auto out = QByteArray();
				for (auto i = 0; i < row.size();) {
					const auto n = int(int8(row[i++]));
					if (n >= 0) {
						out.append(row.mid(i, n + 1));
						i += n + 1;
					} else if (n != -128 && i < row.size()) {
						out.append(QByteArray(1 - n, row[i++]));
					}
				}
				out.resize(width, '\0');
				plane.append(out);
			}
			planes.push_back(plane);
		}
	} else if (compression == 0) {
		for (auto c = 0; c != std::min(channels, 4); ++c) {
			planes.push_back(reader.bytes(width * height));
		}
	}
	if (!reader.ok() || planes.size() < 3) {
		return { .error = u"Could not read the Photoshop picture."_q };
	}
	auto image = Blank(result.size);
	for (auto y = 0; y != height; ++y) {
		auto row = reinterpret_cast<uint32*>(image.scanLine(y));
		for (auto x = 0; x != width; ++x) {
			const auto k = y * width + x;
			row[x] = qPremultiply(qRgba(
				uchar(planes[0][k]),
				uchar(planes[1][k]),
				uchar(planes[2][k]),
				(planes.size() > 3) ? uchar(planes[3][k]) : 0xFF));
		}
	}
	result.layers.push_back({ .name = u"Picture"_q, .image = std::move(image) });
	return result;
}

} // namespace Xogram::Studio
