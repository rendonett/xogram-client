// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/studio/studio_document.h"

#include "base/zlib_help.h"

#include <QtCore/QBuffer>
#include <QtCore/QFile>
#include <QtCore/QSaveFile>
#include <QtCore/QXmlStreamReader>
#include <QtCore/QXmlStreamWriter>

namespace Xogram::Studio {
namespace {

constexpr auto kMaxSteps = 100;
constexpr auto kMaxHistoryBytes = qint64(768) * 1024 * 1024;

[[nodiscard]] QImage Blank(QSize size) {
	auto result = QImage(size, QImage::Format_ARGB32_Premultiplied);
	result.fill(Qt::transparent);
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

void Document::setActive(int index) {
	index = std::clamp(index, 0, int(_layers.size()) - 1);
	if (_active != index) {
		_active = index;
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

void Document::structureChanged() {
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
		.bytes = copy.image.sizeInBytes(),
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
	{
		auto p = QPainter(&merged.image);
		p.setOpacity(upper.visible ? upper.opacity : 0.);
		p.setCompositionMode(BlendMode(upper.blend));
		p.drawImage(0, 0, upper.image);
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
	before.image = QImage(); // the pixels stay
	change(_layers[index]);
	auto after = _layers[index];
	after.image = QImage();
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
	if (!layer || layer->locked) {
		return;
	}
	auto before = layer->image;
	const auto area = _selection.isEmpty()
		? rect()
		: _selection.boundingRect().toAlignedRect().intersected(rect());
	before = before.copy(area);
	{
		auto p = QPainter(&layer->image);
		p.setCompositionMode(QPainter::CompositionMode_Clear);
		if (!_selection.isEmpty()) {
			p.setRenderHint(QPainter::Antialiasing);
			p.fillPath(_selection, Qt::transparent);
		} else {
			p.fillRect(rect(), Qt::transparent);
		}
	}
	pushPixels(layer->id, area, before, u"Clear"_q);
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
		bytes += layer.image.sizeInBytes() * 2;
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
		int layerId,
		QRect rect,
		QImage before,
		const QString &what,
		std::optional<QPainterPath> selection) {
	const auto index = indexOf(layerId);
	rect = rect.intersected(this->rect());
	if (index < 0 || rect.isEmpty()) {
		return;
	}
	const auto after = _layers[index].image.copy(rect);
	const auto selectionBefore = _selection;
	const auto apply = [=](const QImage &pixels, const QPainterPath &path) {
		const auto i = indexOf(layerId);
		if (i >= 0) {
			Blit(_layers[i].image, rect.topLeft(), pixels);
			if (selection) {
				_selection = path;
				_repaints.fire(QRect());
			} else {
				_repaints.fire_copy(rect);
			}
			_layersChanged.fire({});
		}
	};
	if (selection) {
		_selection = *selection;
		_repaints.fire(QRect());
	}
	const auto selectionAfter = selection.value_or(QPainterPath());
	push({
		.name = what,
		.undo = [=] { apply(before, selectionBefore); },
		.redo = [=] { apply(after, selectionAfter); },
		.bytes = before.sizeInBytes() + after.sizeInBytes(),
	});
}

void Document::composite(
		QImage &target,
		QRect rect,
		const Overlay *overlay) const {
	rect = rect.intersected(this->rect());
	if (rect.isEmpty()) {
		return;
	}
	auto p = QPainter(&target);
	p.setCompositionMode(QPainter::CompositionMode_Source);
	p.fillRect(rect, Qt::transparent);
	for (auto i = 0; i != int(_layers.size()); ++i) {
		const auto &layer = _layers[i];
		if (!layer.visible || layer.opacity <= 0.) {
			continue;
		}
		const auto special = overlay && (i == _active);
		if (!special) {
			p.setOpacity(layer.opacity);
			p.setCompositionMode(BlendMode(layer.blend));
			p.drawImage(rect.topLeft(), layer.image, rect);
			continue;
		}
		auto temp = overlay->hideActive
			? Blank(rect.size())
			: overlay->replacement
			? overlay->replacement->copy(rect)
			: layer.image.copy(rect);
		{
			auto q = QPainter(&temp);
			q.translate(-rect.topLeft());
			if (overlay->cutout) {
				q.setCompositionMode(QPainter::CompositionMode_DestinationOut);
				q.drawImage(0, 0, *overlay->cutout);
			}
			if (overlay->stroke) {
				if (!_selection.isEmpty()) {
					q.setClipPath(_selection);
				}
				auto mode = overlay->mode;
				if (layer.alphaLocked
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
				q.setClipping(false);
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
		}
		p.setOpacity(layer.opacity);
		p.setCompositionMode(BlendMode(layer.blend));
		p.drawImage(rect.topLeft(), temp);
	}
}

QImage Document::flatten() const {
	auto result = Blank(_size);
	composite(result, rect(), nullptr);
	return result;
}

QImage Document::thumbnail(int layerIndex, QSize size) const {
	if (layerIndex < 0 || layerIndex >= int(_layers.size())) {
		return QImage();
	}
	return _layers[layerIndex].image.scaled(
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
			xml.writeEndElement();
		}
		xml.writeEndElement();
		xml.writeEndElement();
		xml.writeEndDocument();
	}
	add(u"stack.xml"_q, stack, false);
	for (auto i = 0; i != int(_layers.size()); ++i) {
		add(u"data/layer%1.png"_q.arg(i), Png(_layers[i].image), false);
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
	auto file = QSaveFile(path);
	if (!file.open(QIODevice::WriteOnly)) {
		return false;
	}
	file.write(zip.result());
	return file.commit();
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
	};
	auto entries = std::vector<Entry>();
	auto size = QSize();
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
			});
		}
	}
	if (size.isEmpty() || entries.empty()) {
		return nullptr;
	}
	auto result = std::make_unique<Document>(size, QColor(Qt::transparent));
	result->_layers.clear();
	// The stack lists the top first.
	for (auto i = int(entries.size()) - 1; i >= 0; --i) {
		const auto &entry = entries[i];
		auto image = QImage();
		if (zip.locateFile(
				entry.src.toUtf8().constData(),
				zlib::kCaseSensitive) == UNZ_OK) {
			image.loadFromData(
				zip.readCurrentFileContent(256 * 1024 * 1024),
				"PNG");
		}
		auto placed = Blank(size);
		if (!image.isNull()) {
			auto p = QPainter(&placed);
			p.drawImage(entry.at, image);
		}
		auto layer = result->makeLayer(entry.name, placed);
		layer.opacity = std::clamp(entry.opacity, 0., 1.);
		layer.visible = entry.visible;
		layer.locked = entry.locked;
		layer.blend = entry.blend;
		result->_layers.push_back(std::move(layer));
	}
	result->_active = int(result->_layers.size()) - 1;
	result->markSaved();
	return result;
}

} // namespace Xogram::Studio
