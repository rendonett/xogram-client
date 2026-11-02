// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtWidgets/QGraphicsItem>

class QGraphicsScene;

namespace Xogram::EditorExt {

// How a layer mixes with the layers (and the photo) below it.
enum class LayerBlend {
	Normal,
	Multiply,
	Screen,
	Overlay,
	Darken,
	Lighten,
	ColorDodge,
	ColorBurn,
	HardLight,
	SoftLight,
	Difference,
	Exclusion,
	Add,
};
inline constexpr auto kLayerBlendCount = 13;
[[nodiscard]] QString LayerBlendName(LayerBlend blend);

// A layer of the photo editor: an empty item that parents strokes, text,
// stickers and shapes, so their stacking, visibility and opacity follow it.
class LayerItem final : public QGraphicsItem {
public:
	enum { Type = UserType + 0x4C41 };

	explicit LayerItem(QString name);

	[[nodiscard]] const QString &name() const;
	void setName(QString name);
	[[nodiscard]] double layerOpacity() const;
	void setLayerOpacity(double opacity);
	[[nodiscard]] LayerBlend blend() const;
	void setBlend(LayerBlend blend);

	QRectF boundingRect() const override;
	void paint(QPainter*, const QStyleOptionGraphicsItem*, QWidget*) override;
	int type() const override;

private:
	void updateEffect();

	QString _name;
	double _opacity = 1.;
	LayerBlend _blend = LayerBlend::Normal;

};

// Bottom layer first. Creates "Layer 1" with every existing item if the
// scene has no layers yet.
[[nodiscard]] std::vector<not_null<LayerItem*>> Layers(QGraphicsScene *scene);
[[nodiscard]] LayerItem *ActiveLayer(QGraphicsScene *scene);
void SetActiveLayer(LayerItem *layer);
[[nodiscard]] int CountItems(not_null<LayerItem*> layer);

// Called by the scene for every new item.
void AdoptItem(QGraphicsScene *scene, not_null<QGraphicsItem*> item);
[[nodiscard]] bool InActiveLayer(not_null<QGraphicsItem*> item);

// Marks an item removed in the editor's undo history.
void SetItemRemover(Fn<void(not_null<QGraphicsItem*>)> remover);

LayerItem *AddLayer(QGraphicsScene *scene);
void RemoveLayer(QGraphicsScene *scene, not_null<LayerItem*> layer);
void MoveLayer(QGraphicsScene *scene, not_null<LayerItem*> layer, int delta);
void MergeDown(QGraphicsScene *scene, not_null<LayerItem*> layer);
void MoveSelectionTo(QGraphicsScene *scene, not_null<LayerItem*> layer);

[[nodiscard]] rpl::producer<> LayersChanged();
void NotifyLayersChanged();

} // namespace Xogram::EditorExt
