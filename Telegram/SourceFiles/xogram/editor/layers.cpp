// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/editor/layers.h"

#include <QtGui/QPainter>
#include <QtWidgets/QGraphicsEffect>
#include <QtWidgets/QGraphicsScene>

namespace Xogram::EditorExt {
namespace {

// Layers stay below the drawing canvas and the editor's helper items,
// which are top-level items with z >= 0.
constexpr auto kLayerBaseZ = -100000.;

struct State {
	QPointer<QGraphicsScene> scene;
	LayerItem *active = nullptr;
	Fn<void(not_null<QGraphicsItem*>)> remover;
	rpl::event_stream<> changes;
};

State &S() {
	static auto result = State();
	return result;
}

[[nodiscard]] bool IsContent(not_null<QGraphicsItem*> item) {
	// The editor's own items: strokes, text, stickers, shapes, actions.
	return (item->type() > QGraphicsItem::UserType)
		&& (item->type() != LayerItem::Type)
		&& !item->parentItem();
}

[[nodiscard]] std::vector<not_null<LayerItem*>> Collect(QGraphicsScene *scene) {
	auto result = std::vector<not_null<LayerItem*>>();
	if (!scene) {
		return result;
	}
	for (const auto item : scene->items()) {
		if (item->type() == LayerItem::Type) {
			result.push_back(static_cast<LayerItem*>(item));
		}
	}
	ranges::sort(result, [](not_null<LayerItem*> a, not_null<LayerItem*> b) {
		return a->zValue() < b->zValue();
	});
	return result;
}

void Renumber(const std::vector<not_null<LayerItem*>> &layers) {
	for (auto i = 0; i != int(layers.size()); ++i) {
		layers[i]->setZValue(kLayerBaseZ + i);
	}
}

void Adopt(not_null<LayerItem*> layer, not_null<QGraphicsItem*> item) {
	// Not scenePos(): that is mapToScene(0, 0) and includes the item's own
	// transform (the select tool rotates / scales strokes with it).
	const auto parent = item->parentItem();
	const auto position = parent ? parent->mapToScene(item->pos()) : item->pos();
	item->setParentItem(layer);
	item->setPos(layer->mapFromScene(position));
}

[[nodiscard]] QString NextName(const std::vector<not_null<LayerItem*>> &layers) {
	for (auto i = int(layers.size()) + 1;; ++i) {
		const auto name = u"Layer %1"_q.arg(i);
		if (ranges::none_of(layers, [&](not_null<LayerItem*> l) {
			return l->name() == name;
		})) {
			return name;
		}
	}
}

[[nodiscard]] QPainter::CompositionMode Composition(LayerBlend blend) {
	using Mode = QPainter::CompositionMode;
	switch (blend) {
	case LayerBlend::Normal: return Mode::CompositionMode_SourceOver;
	case LayerBlend::Multiply: return Mode::CompositionMode_Multiply;
	case LayerBlend::Screen: return Mode::CompositionMode_Screen;
	case LayerBlend::Overlay: return Mode::CompositionMode_Overlay;
	case LayerBlend::Darken: return Mode::CompositionMode_Darken;
	case LayerBlend::Lighten: return Mode::CompositionMode_Lighten;
	case LayerBlend::ColorDodge: return Mode::CompositionMode_ColorDodge;
	case LayerBlend::ColorBurn: return Mode::CompositionMode_ColorBurn;
	case LayerBlend::HardLight: return Mode::CompositionMode_HardLight;
	case LayerBlend::SoftLight: return Mode::CompositionMode_SoftLight;
	case LayerBlend::Difference: return Mode::CompositionMode_Difference;
	case LayerBlend::Exclusion: return Mode::CompositionMode_Exclusion;
	case LayerBlend::Add: return Mode::CompositionMode_Plus;
	}
	return Mode::CompositionMode_SourceOver;
}

// Paints the whole layer (all its items) into one picture, then puts it on
// what is below with the layer's opacity and blend mode, like in Krita.
// Overlapping strokes of a semi-transparent layer don't show through each
// other this way.
class LayerEffect final : public QGraphicsEffect {
public:
	void set(double opacity, QPainter::CompositionMode mode) {
		_opacity = opacity;
		_mode = mode;
		update();
	}

protected:
	void draw(QPainter *painter) override {
		auto offset = QPoint();
		const auto pixmap = sourcePixmap(
			Qt::DeviceCoordinates,
			&offset,
			QGraphicsEffect::PadToEffectiveBoundingRect);
		if (pixmap.isNull()) {
			return;
		}
		painter->save();
		painter->setWorldTransform(QTransform());
		painter->setOpacity(painter->opacity() * _opacity);
		painter->setCompositionMode(_mode);
		painter->drawPixmap(offset, pixmap);
		painter->restore();
	}

private:
	double _opacity = 1.;
	QPainter::CompositionMode _mode = QPainter::CompositionMode_SourceOver;

};

} // namespace

QString LayerBlendName(LayerBlend blend) {
	switch (blend) {
	case LayerBlend::Normal: return u"Normal"_q;
	case LayerBlend::Multiply: return u"Multiply"_q;
	case LayerBlend::Screen: return u"Screen"_q;
	case LayerBlend::Overlay: return u"Overlay"_q;
	case LayerBlend::Darken: return u"Darken"_q;
	case LayerBlend::Lighten: return u"Lighten"_q;
	case LayerBlend::ColorDodge: return u"Color dodge"_q;
	case LayerBlend::ColorBurn: return u"Color burn"_q;
	case LayerBlend::HardLight: return u"Hard light"_q;
	case LayerBlend::SoftLight: return u"Soft light"_q;
	case LayerBlend::Difference: return u"Difference"_q;
	case LayerBlend::Exclusion: return u"Exclusion"_q;
	case LayerBlend::Add: return u"Add"_q;
	}
	return QString();
}

LayerItem::LayerItem(QString name)
: _name(std::move(name)) {
	setFlag(QGraphicsItem::ItemHasNoContents);
}

const QString &LayerItem::name() const {
	return _name;
}

void LayerItem::setName(QString name) {
	_name = std::move(name);
}

double LayerItem::layerOpacity() const {
	return _opacity;
}

void LayerItem::setLayerOpacity(double opacity) {
	_opacity = std::clamp(opacity, 0., 1.);
	updateEffect();
}

LayerBlend LayerItem::blend() const {
	return _blend;
}

void LayerItem::setBlend(LayerBlend blend) {
	_blend = blend;
	updateEffect();
}

void LayerItem::updateEffect() {
	// A plain layer draws its items directly, it's cheaper.
	if (_opacity >= 1. && _blend == LayerBlend::Normal) {
		setGraphicsEffect(nullptr);
		return;
	}
	auto effect = dynamic_cast<LayerEffect*>(graphicsEffect());
	if (!effect) {
		effect = new LayerEffect();
		setGraphicsEffect(effect);
	}
	effect->set(_opacity, Composition(_blend));
}

QRectF LayerItem::boundingRect() const {
	return QRectF();
}

void LayerItem::paint(QPainter*, const QStyleOptionGraphicsItem*, QWidget*) {
}

int LayerItem::type() const {
	return Type;
}

std::vector<not_null<LayerItem*>> Layers(QGraphicsScene *scene) {
	auto result = Collect(scene);
	if (!scene || !result.empty()) {
		return result;
	}
	const auto first = new LayerItem(u"Layer 1"_q);
	first->setZValue(kLayerBaseZ);
	scene->addItem(first); // the scene owns layers
	for (const auto item : scene->items()) {
		if (IsContent(item)) {
			Adopt(first, item);
		}
	}
	S().scene = scene;
	S().active = first;
	return { first };
}

LayerItem *ActiveLayer(QGraphicsScene *scene) {
	const auto layers = Layers(scene);
	if (layers.empty()) {
		return nullptr;
	}
	auto &s = S();
	if (s.scene != scene
		|| !ranges::contains(layers, s.active, [](auto l) { return l.get(); })) {
		s.scene = scene;
		s.active = layers.back();
	}
	return s.active;
}

void SetActiveLayer(LayerItem *layer) {
	S().active = layer;
	NotifyLayersChanged();
}

int CountItems(not_null<LayerItem*> layer) {
	auto result = 0;
	for (const auto child : layer->childItems()) {
		// Seen within the layer: a hidden frame still counts its items.
		if (child->isVisibleTo(layer) && child->boundingRect().isValid()) {
			++result;
		}
	}
	return result;
}

void AdoptItem(QGraphicsScene *scene, not_null<QGraphicsItem*> item) {
	if (!scene || !IsContent(item)) {
		return;
	}
	if (const auto layer = ActiveLayer(scene)) {
		Adopt(layer, item);
	}
}

bool InActiveLayer(not_null<QGraphicsItem*> item) {
	auto top = item.get();
	while (top->parentItem()) {
		top = top->parentItem();
	}
	if (top->type() != LayerItem::Type) {
		return true; // no layers in play
	}
	return ActiveLayer(item->scene()) == top;
}

void SetItemRemover(Fn<void(not_null<QGraphicsItem*>)> remover) {
	S().remover = std::move(remover);
}

LayerItem *AddLayer(QGraphicsScene *scene) {
	auto layers = Layers(scene);
	if (!scene) {
		return nullptr;
	}
	const auto active = ActiveLayer(scene);
	const auto layer = new LayerItem(NextName(layers));
	scene->addItem(layer);
	// Right above the active layer.
	const auto at = ranges::find(layers, active, [](auto l) { return l.get(); });
	layers.insert(
		(at == end(layers)) ? end(layers) : (at + 1),
		not_null<LayerItem*>(layer));
	Renumber(layers);
	SetActiveLayer(layer);
	return layer;
}

void RemoveLayer(QGraphicsScene *scene, not_null<LayerItem*> layer) {
	auto layers = Layers(scene);
	if (layers.size() < 2) {
		return; // there is always one layer
	}
	// Items are removed through the editor, so undo can bring them back
	// as top-level items; the layer itself goes away.
	for (const auto child : layer->childItems()) {
		if (S().remover) {
			S().remover(child);
		}
		const auto position = child->scenePos();
		child->setParentItem(nullptr);
		child->setPos(position);
		child->setVisible(false);
	}
	layers.erase(ranges::remove(layers, layer), end(layers));
	if (S().active == layer) {
		S().active = layers.back();
	}
	scene->removeItem(layer);
	delete layer.get();
	Renumber(layers);
	NotifyLayersChanged();
}

void MoveLayer(QGraphicsScene *scene, not_null<LayerItem*> layer, int delta) {
	auto layers = Layers(scene);
	const auto at = int(ranges::find(layers, layer) - begin(layers));
	const auto to = std::clamp(at + delta, 0, int(layers.size()) - 1);
	if (at == to || at >= int(layers.size())) {
		return;
	}
	std::swap(layers[at], layers[to]);
	Renumber(layers);
	NotifyLayersChanged();
}

void MergeDown(QGraphicsScene *scene, not_null<LayerItem*> layer) {
	auto layers = Layers(scene);
	const auto at = int(ranges::find(layers, layer) - begin(layers));
	if (at <= 0 || at >= int(layers.size())) {
		return;
	}
	const auto below = layers[at - 1];
	// Keep the upper layer's items above everything of the lower one.
	auto top = 0.;
	for (const auto child : below->childItems()) {
		top = std::max(top, child->zValue());
	}
	auto bottom = std::numeric_limits<double>::max();
	const auto children = layer->childItems();
	for (const auto child : children) {
		bottom = std::min(bottom, child->zValue());
	}
	const auto shift = children.isEmpty() ? 0. : (top - bottom + 1.);
	for (const auto child : children) {
		child->setZValue(child->zValue() + std::max(shift, 0.));
		Adopt(below, child);
	}
	if (S().active == layer) {
		S().active = below;
	}
	layers.erase(begin(layers) + at);
	scene->removeItem(layer);
	delete layer.get();
	Renumber(layers);
	NotifyLayersChanged();
}

void MoveSelectionTo(QGraphicsScene *scene, not_null<LayerItem*> layer) {
	if (!scene) {
		return;
	}
	for (const auto item : scene->selectedItems()) {
		if (item->type() > QGraphicsItem::UserType && item->type() != LayerItem::Type) {
			Adopt(layer, item);
		}
	}
	NotifyLayersChanged();
}

rpl::producer<> LayersChanged() {
	return S().changes.events();
}

void NotifyLayersChanged() {
	S().changes.fire({});
}

} // namespace Xogram::EditorExt
