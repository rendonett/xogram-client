// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

class QGraphicsScene;

namespace Ui {
class Show;
} // namespace Ui

namespace Xogram::EditorExt {

class LayerItem;

// Frame by frame animation: every layer is a frame, bottom to top, except
// the layers named "Background…" / "Фон…", seen in every frame. In the
// frames mode one frame is shown, with the one before it faint (onion
// skin); the export makes a video sticker of all of them.
struct AnimationSettings {
	int fps = 12; // 1..30
	bool onion = true;
	bool transparent = true; // or the picture under the drawing
};
[[nodiscard]] AnimationSettings &CurrentAnimation();

inline constexpr auto kMaxStickerDuration = crl::time(3000);
inline constexpr auto kMaxStickerBytes = int64(256 * 1024);

[[nodiscard]] bool IsBackgroundLayer(not_null<LayerItem*> layer);
[[nodiscard]] std::vector<not_null<LayerItem*>> Frames(QGraphicsScene *scene);
[[nodiscard]] int CurrentFrameIndex(QGraphicsScene *scene); // -1 if none

[[nodiscard]] bool AnimationMode(QGraphicsScene *scene);
// Off brings every layer back as it was (before saving the picture too).
void SetAnimationMode(QGraphicsScene *scene, bool enabled);
void ShowFrame(QGraphicsScene *scene, int index);
void StepFrame(QGraphicsScene *scene, int delta);
void AddFrame(QGraphicsScene *scene, bool copyCurrent);
void RemoveFrame(QGraphicsScene *scene);
void MoveFrame(QGraphicsScene *scene, int delta);
void RefreshAnimation(QGraphicsScene *scene); // after settings changes

[[nodiscard]] bool Playing();
void SetPlaying(QGraphicsScene *scene, bool playing);

[[nodiscard]] rpl::producer<> AnimationChanges();

// Renders the frames and encodes a 512 px VP9 webm (in the background);
// `done` gets the bytes, or an error text.
void EncodeSticker(
	QGraphicsScene *scene,
	Fn<void(QByteArray sticker, QString error)> done);

// Save the sticker to a file / send it to a chat of the open window.
void ExportSticker(std::shared_ptr<Ui::Show> show, bool send);

} // namespace Xogram::EditorExt
