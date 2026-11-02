// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/editor/project.h"

#include "editor/scene/scene.h"
#include "editor/scene/scene_item_image.h"
#include "editor/scene/scene_item_line.h"
#include "editor/scene/scene_item_shape.h"
#include "editor/scene/scene_item_text.h"
#include "xogram/editor/layers.h"
#include "xogram/editor/text_look.h"

#include <QtCore/QBuffer>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDataStream>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QSaveFile>
#include <QtGui/QPainter>
#include <QtWidgets/QStyleOptionGraphicsItem>

namespace Xogram::EditorExt {
namespace {

constexpr auto kMagic = quint32(0x58444157); // "XDAW"
constexpr auto kVersion = quint32(1);
constexpr auto kStreamVersion = QDataStream::Qt_6_5;

enum class Kind : qint32 {
	Line = 1,
	Text = 2,
	Shape = 3,
	Image = 4,
};

[[nodiscard]] QByteArray Png(const QImage &image) {
	auto result = QByteArray();
	auto buffer = QBuffer(&result);
	buffer.open(QIODevice::WriteOnly);
	image.save(&buffer, "PNG");
	return result;
}

[[nodiscard]] QImage FromPng(const QByteArray &data) {
	auto result = QImage();
	result.loadFromData(data, "PNG");
	return result;
}

void Write(QDataStream &out, const Editor::ItemBase::Placement &p) {
	out << p.position
		<< double(p.rotation)
		<< double(p.scale)
		<< double(p.zValue)
		<< double(p.size)
		<< double(p.aspectRatio)
		<< double(p.bend)
		<< double(p.fontSize)
		<< p.flipped;
}

[[nodiscard]] Editor::ItemBase::Placement ReadPlacement(QDataStream &in) {
	auto result = Editor::ItemBase::Placement();
	double rotation = 0., scale = 1., z = 0., size = 0., aspect = 1.;
	double bend = 0., fontSize = 0.;
	in >> result.position
		>> rotation
		>> scale
		>> z
		>> size
		>> aspect
		>> bend
		>> fontSize
		>> result.flipped;
	result.rotation = rotation;
	result.scale = scale;
	result.zValue = z;
	result.size = size;
	result.aspectRatio = aspect;
	result.bend = bend;
	result.fontSize = fontSize;
	return result;
}

// A sticker or a video frame: kept as a picture.
[[nodiscard]] QImage RenderItem(not_null<Editor::ItemBase*> item) {
	const auto rect = item->xogramContentRect();
	if (rect.isEmpty()) {
		return QImage();
	}
	const auto ratio = std::clamp(item->scale() * 2., 1., 4.);
	auto result = QImage(
		(rect.size() * ratio).toSize(),
		QImage::Format_ARGB32_Premultiplied);
	result.fill(Qt::transparent);
	{
		auto p = QPainter(&result);
		p.setRenderHint(QPainter::SmoothPixmapTransform);
		p.scale(ratio, ratio);
		p.translate(-rect.topLeft());
		auto option = QStyleOptionGraphicsItem();
		item->paint(&p, &option, nullptr);
	}
	// The item mirrors its picture when flipped; keep it straight.
	return item->flipped() ? result.mirrored(true, false) : result;
}

[[nodiscard]] int LayerIndex(
		const std::vector<not_null<LayerItem*>> &layers,
		QGraphicsItem *item) {
	auto top = item;
	while (top && top->parentItem()) {
		top = top->parentItem();
	}
	for (auto i = 0; i != int(layers.size()); ++i) {
		if (static_cast<QGraphicsItem*>(layers[i].get()) == top) {
			return i;
		}
	}
	return 0;
}

[[nodiscard]] Editor::ItemBase::Data BaseData(
		not_null<Editor::Scene*> scene,
		const Editor::ItemBase::Placement &placement) {
	const auto size = scene->sceneRect().size().toSize();
	return Editor::ItemBase::Data{
		.initialZoom = 1.,
		.zPtr = scene->lastZ(),
		.size = int(std::round(placement.size)),
		.x = int(placement.position.x()),
		.y = int(placement.position.y()),
		.flipped = false,
		.rotation = 0,
		.imageSize = size,
	};
}

} // namespace

QByteArray PictureFingerprint(const QImage &picture) {
	const auto image = picture.convertToFormat(QImage::Format_ARGB32);
	auto hash = QCryptographicHash(QCryptographicHash::Sha256);
	const auto w = image.width();
	const auto h = image.height();
	hash.addData(QByteArray::number(w) + 'x' + QByteArray::number(h));
	for (auto y = 0; y != h; ++y) {
		hash.addData(QByteArrayView(
			reinterpret_cast<const char*>(image.constScanLine(y)),
			w * 4));
	}
	return hash.result().toHex();
}

bool SaveDrawingProject(
		const QString &path,
		const QImage &base,
		not_null<Editor::Scene*> scene,
		const QImage &picture) {
	auto data = QByteArray();
	{
		auto out = QDataStream(&data, QIODevice::WriteOnly);
		out.setVersion(kStreamVersion);
		out << kMagic << kVersion;
		out << PictureFingerprint(picture);
		out << Png(base);
		out << scene->sceneRect().size();

		const auto layers = Layers(scene.get());
		out << quint32(layers.size());
		for (const auto &layer : layers) {
			out << layer->name()
				<< layer->layerOpacity()
				<< qint32(layer->blend())
				<< layer->isVisible();
		}
		const auto active = ActiveLayer(scene.get());
		out << qint32(LayerIndex(layers, active));

		// In the stacking order: layer by layer, bottom to top.
		auto items = std::vector<std::shared_ptr<Editor::NumberedItem>>();
		for (const auto &layer : layers) {
			for (const auto child : layer->childItems()) {
				const auto item = scene->itemShared(child);
				if (item && item->isNormalStatus()) {
					items.push_back(item);
				}
			}
		}
		auto written = QByteArray();
		auto count = quint32(0);
		auto body = QDataStream(&written, QIODevice::WriteOnly);
		body.setVersion(kStreamVersion);
		for (const auto &item : items) {
			const auto raw = item.get();
			const auto layer = qint32(LayerIndex(layers, raw));
			if (const auto line = dynamic_cast<Editor::ItemLine*>(raw)) {
				const auto &pixmap = line->pixmap();
				body << qint32(Kind::Line) << layer << line->zValue()
					<< Png(pixmap.toImage())
					<< double(pixmap.devicePixelRatio())
					<< line->pos()
					<< line->transform()
					<< qint32(line->compositionMode());
			} else if (const auto text = dynamic_cast<Editor::ItemText*>(raw)) {
				body << qint32(Kind::Text) << layer << text->zValue();
				Write(body, text->placement());
				const auto look = LookOf(text);
				body << text->text()
					<< text->color()
					<< double(text->fontSize())
					<< qint32(text->textStyle())
					<< qint32(text->typeface())
					<< qint32(text->alignment())
					<< (look ? SerializeLook(*look) : QByteArray());
			} else if (const auto shape = dynamic_cast<Editor::ItemShape*>(raw)) {
				body << qint32(Kind::Shape) << layer << shape->zValue();
				Write(body, shape->placement());
				body << qint32(shape->xogramShape())
					<< shape->color()
					<< double(shape->xogramStrokeWidth())
					<< shape->xogramFill();
			} else if (const auto image = dynamic_cast<Editor::ItemImage*>(raw)) {
				auto pixels = image->xogramPixmap().toImage();
				if (image->flipped()) {
					pixels = pixels.mirrored(true, false);
				}
				body << qint32(Kind::Image) << layer << image->zValue();
				Write(body, image->placement());
				body << Png(pixels);
			} else if (const auto other = dynamic_cast<Editor::ItemBase*>(raw)) {
				const auto pixels = RenderItem(other);
				if (pixels.isNull()) {
					continue;
				}
				body << qint32(Kind::Image) << layer << other->zValue();
				Write(body, other->placement());
				body << Png(pixels);
			} else {
				continue;
			}
			++count;
		}
		out << count;
		out.writeRawData(written.constData(), written.size());
		if (out.status() != QDataStream::Ok) {
			return false;
		}
	}
	QDir().mkpath(QFileInfo(path).absolutePath());
	auto file = QSaveFile(path);
	if (!file.open(QIODevice::WriteOnly)) {
		return false;
	}
	file.write(data);
	return file.commit();
}

std::optional<DrawingProject> LoadDrawingProject(
		const QString &path,
		const QImage &picture) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return std::nullopt;
	}
	auto in = QDataStream(&file);
	in.setVersion(kStreamVersion);
	auto magic = quint32();
	auto version = quint32();
	in >> magic >> version;
	if (magic != kMagic || version != kVersion) {
		return std::nullopt;
	}
	auto fingerprint = QByteArray();
	auto basePng = QByteArray();
	auto size = QSizeF();
	in >> fingerprint >> basePng >> size;
	if (in.status() != QDataStream::Ok
		|| fingerprint != PictureFingerprint(picture)) {
		return std::nullopt;
	}
	auto base = FromPng(basePng);
	if (base.isNull() || base.size() != size.toSize()) {
		return std::nullopt;
	}
	auto scene = std::make_shared<Editor::Scene>(QRectF(QPointF(), size));

	auto layerCount = quint32();
	in >> layerCount;
	if (!layerCount || layerCount > 1000) {
		return std::nullopt;
	}
	auto layers = std::vector<LayerItem*>();
	for (auto i = quint32(0); i != layerCount; ++i) {
		auto name = QString();
		auto opacity = 1.;
		auto blend = qint32();
		auto visible = true;
		in >> name >> opacity >> blend >> visible;
		const auto layer = (i == 0)
			? Layers(scene.get()).front().get()
			: AddLayer(scene.get());
		if (!layer) {
			return std::nullopt;
		}
		layer->setName(name);
		layer->setLayerOpacity(std::clamp(opacity, 0., 1.));
		layer->setBlend((blend >= 0 && blend < kLayerBlendCount)
			? LayerBlend(blend)
			: LayerBlend::Normal);
		layer->setVisible(visible);
		layers.push_back(layer);
	}
	auto active = qint32();
	in >> active;

	auto count = quint32();
	in >> count;
	auto lastZ = 0.;
	const auto place = [&](
			const std::shared_ptr<Editor::NumberedItem> &item,
			int layer,
			double z) {
		item->setUndoable(false); // the start of this session
		scene->addItem(item);
		const auto target = layers[std::clamp(layer, 0, int(layers.size()) - 1)];
		if (item->parentItem() != target) {
			const auto position = item->pos();
			item->setParentItem(target);
			item->setPos(position);
		}
		item->setZValue(z);
		lastZ = std::max(lastZ, z);
	};
	for (auto i = quint32(0); i != count; ++i) {
		auto kind = qint32();
		auto layer = qint32();
		auto z = 0.;
		in >> kind >> layer >> z;
		if (in.status() != QDataStream::Ok) {
			return std::nullopt;
		}
		switch (Kind(kind)) {
		case Kind::Line: {
			auto png = QByteArray();
			auto ratio = 1.;
			auto position = QPointF();
			auto transform = QTransform();
			auto composition = qint32();
			in >> png >> ratio >> position >> transform >> composition;
			// Lines measure themselves in the screen's pixel ratio.
			auto image = FromPng(png);
			const auto now = double(style::DevicePixelRatio());
			ratio = std::max(ratio, 0.1);
			if (std::abs(ratio - now) > 0.01 && !image.isNull()) {
				image = image.scaled(
					(QSizeF(image.size()) * now / ratio).toSize(),
					Qt::IgnoreAspectRatio,
					Qt::SmoothTransformation);
			}
			auto pixmap = QPixmap::fromImage(std::move(image));
			pixmap.setDevicePixelRatio(now);
			const auto line = std::make_shared<Editor::ItemLine>(
				std::move(pixmap));
			line->setPos(position);
			line->setTransform(transform);
			line->setCompositionMode(QPainter::CompositionMode(composition));
			place(line, layer, z);
		} break;
		case Kind::Text: {
			const auto placement = ReadPlacement(in);
			auto text = QString();
			auto color = QColor();
			auto fontSize = 0.;
			auto style = qint32();
			auto typeface = qint32();
			auto alignment = qint32();
			auto look = QByteArray();
			in >> text >> color >> fontSize >> style >> typeface
				>> alignment >> look;
			const auto item = std::make_shared<Editor::ItemText>(
				text,
				color,
				fontSize,
				Editor::TextStyle(style),
				Editor::TextTypeface(typeface),
				Editor::TextAlignment(alignment),
				size.toSize(),
				BaseData(scene.get(), placement));
			if (!look.isEmpty()) {
				StoreLook(item.get(), ParseLook(look));
				item->xogramRestyle();
			}
			item->applyPlacement(placement);
			place(item, layer, z);
		} break;
		case Kind::Shape: {
			const auto placement = ReadPlacement(in);
			auto shape = qint32();
			auto color = QColor();
			auto width = 1.;
			auto fill = false;
			in >> shape >> color >> width >> fill;
			const auto item = std::make_shared<Editor::ItemShape>(
				Editor::ShapeType(shape),
				color,
				width,
				fill,
				BaseData(scene.get(), placement));
			item->applyPlacement(placement);
			place(item, layer, z);
		} break;
		case Kind::Image: {
			const auto placement = ReadPlacement(in);
			auto png = QByteArray();
			in >> png;
			auto pixmap = QPixmap::fromImage(FromPng(png));
			const auto item = std::make_shared<Editor::ItemImage>(
				std::move(pixmap),
				BaseData(scene.get(), placement));
			item->applyPlacement(placement);
			place(item, layer, z);
		} break;
		default: return std::nullopt;
		}
	}
	if (in.status() != QDataStream::Ok) {
		return std::nullopt;
	}
	*scene->lastZ() = std::max(*scene->lastZ(), lastZ + 1.);
	if (active >= 0 && active < int(layers.size())) {
		SetActiveLayer(layers[active]);
	}
	return DrawingProject{
		.base = std::move(base),
		.scene = std::move(scene),
	};
}

} // namespace Xogram::EditorExt
