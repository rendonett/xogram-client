// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/editor/animation.h"

#include "apiwrap.h"
#include "base/timer.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "history/history.h"
#include "main/main_session.h"
#include "media/media_video_encode.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/layers/show.h"
#include "window/window_controller.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"
#include "xogram/editor/layers.h"
#include "xogram/editor/text_look.h"
#include "xogram/editor/tools.h"
#include "styles/style_boxes.h"

#include <QtCore/QDir>
#include <QtCore/QSaveFile>
#include <QtGui/QPainter>
#include <QtWidgets/QGraphicsScene>

namespace Xogram::EditorExt {
namespace {

constexpr auto kOnionOpacity = 0.28;
constexpr auto kStickerSide = 512;

struct Saved {
	bool visible = true;
	double opacity = 1.;
};

struct State {
	AnimationSettings settings;
	QGraphicsScene *scene = nullptr;
	bool enabled = false;
	bool playing = false;
	base::flat_map<LayerItem*, Saved> saved;
	std::unique_ptr<base::Timer> timer;
	rpl::event_stream<> changes;
};

State &S() {
	static auto result = State();
	return result;
}

void Changed() {
	S().changes.fire({});
}

[[nodiscard]] QString StickerTmpPath() {
	const auto dir = cWorkingDir() + u"xogram/tmp"_q;
	QDir().mkpath(dir);
	return dir + u"/sticker-"_q
		+ QDateTime::currentDateTime().toString(u"yyyyMMdd-HHmmss"_q)
		+ u".webm"_q;
}

// Shows `index` (and what every frame shows); -1 shows all, as saved.
void Apply(QGraphicsScene *scene, int index, bool onion) {
	const auto frames = Frames(scene);
	const auto &saved = S().saved;
	for (const auto &layer : Layers(scene)) {
		const auto i = saved.find(layer.get());
		const auto was = (i != end(saved)) ? i->second : Saved();
		if (index < 0 || IsBackgroundLayer(layer)) {
			layer->setVisible(was.visible);
			layer->setOpacity(1.);
			continue;
		}
		const auto at = int(ranges::find(frames, layer) - begin(frames));
		if (at == index) {
			layer->setVisible(true);
			layer->setOpacity(1.);
		} else if (onion && at == index - 1) {
			layer->setVisible(true);
			layer->setOpacity(kOnionOpacity);
		} else {
			layer->setVisible(false);
		}
	}
	scene->update();
}

[[nodiscard]] QSize StickerSize(QSizeF canvas) {
	const auto longer = std::max(canvas.width(), canvas.height());
	if (longer <= 0.) {
		return QSize();
	}
	const auto even = [](double value) {
		return std::max(2, int(std::round(value)) & ~1);
	};
	return QSize(
		even(canvas.width() * kStickerSide / longer),
		even(canvas.height() * kStickerSide / longer));
}

} // namespace

AnimationSettings &CurrentAnimation() {
	return S().settings;
}

bool IsBackgroundLayer(not_null<LayerItem*> layer) {
	const auto name = layer->name().trimmed().toLower();
	return name.startsWith(u"background"_q)
		|| name.startsWith(u"bg"_q)
		|| name.startsWith(u"фон"_q);
}

std::vector<not_null<LayerItem*>> Frames(QGraphicsScene *scene) {
	auto result = std::vector<not_null<LayerItem*>>();
	if (!scene) {
		return result;
	}
	for (const auto &layer : Layers(scene)) {
		if (!IsBackgroundLayer(layer)) {
			result.push_back(layer);
		}
	}
	return result;
}

int CurrentFrameIndex(QGraphicsScene *scene) {
	const auto frames = Frames(scene);
	const auto active = ActiveLayer(scene);
	const auto i = ranges::find(frames, active, [](auto l) { return l.get(); });
	return (i == end(frames)) ? (frames.empty() ? -1 : 0) : int(i - begin(frames));
}

bool AnimationMode(QGraphicsScene *scene) {
	return scene && S().enabled && S().scene == scene;
}

void SetAnimationMode(QGraphicsScene *scene, bool enabled) {
	auto &s = S();
	if (!scene) {
		return;
	}
	if (enabled) {
		if (s.enabled && s.scene == scene) {
			return;
		}
		if (s.enabled && s.scene) {
			SetAnimationMode(s.scene, false);
		}
		s.saved.clear();
		for (const auto &layer : Layers(scene)) {
			s.saved[layer.get()] = { layer->isVisible(), layer->opacity() };
		}
		s.scene = scene;
		s.enabled = true;
		ShowFrame(scene, std::max(CurrentFrameIndex(scene), 0));
	} else {
		if (!s.enabled || s.scene != scene) {
			return;
		}
		SetPlaying(scene, false);
		Apply(scene, -1, false);
		s.enabled = false;
		s.scene = nullptr;
		s.saved.clear();
	}
	Changed();
}

void ShowFrame(QGraphicsScene *scene, int index) {
	const auto frames = Frames(scene);
	if (frames.empty()) {
		return;
	}
	index = std::clamp(index, 0, int(frames.size()) - 1);
	if (ActiveLayer(scene) != frames[index]) {
		SetActiveLayer(frames[index]);
	}
	if (AnimationMode(scene)) {
		Apply(scene, index, S().settings.onion && !S().playing);
	}
	Changed();
}

void StepFrame(QGraphicsScene *scene, int delta) {
	const auto count = int(Frames(scene).size());
	if (!count) {
		return;
	}
	const auto index = (CurrentFrameIndex(scene) + delta + count) % count;
	ShowFrame(scene, index);
}

void AddFrame(QGraphicsScene *scene, bool copyCurrent) {
	if (!scene) {
		return;
	}
	if (!AnimationMode(scene)) {
		SetAnimationMode(scene, true);
	}
	const auto frames = Frames(scene);
	const auto current = frames.empty()
		? nullptr
		: frames[std::max(CurrentFrameIndex(scene), 0)].get();
	const auto layer = AddLayer(scene); // above the active one, active now
	if (!layer) {
		return;
	}
	S().saved[layer] = Saved();
	layer->setName(u"Frame %1"_q.arg(Frames(scene).size()));
	if (copyCurrent && current) {
		if (const auto tools = ActiveCanvasTools()) {
			auto items = std::vector<QGraphicsItem*>();
			for (const auto child : current->childItems()) {
				if (child->isVisible()) {
					items.push_back(child);
				}
			}
			(void)tools->copyItems(items);
		}
	}
	const auto now = Frames(scene);
	const auto at = ranges::find(now, layer, [](auto l) { return l.get(); });
	ShowFrame(scene, int(at - begin(now)));
}

void RemoveFrame(QGraphicsScene *scene) {
	const auto frames = Frames(scene);
	const auto index = CurrentFrameIndex(scene);
	if (frames.size() < 2 || index < 0) {
		return;
	}
	const auto layer = frames[index];
	S().saved.remove(layer.get());
	RemoveLayer(scene, layer);
	ShowFrame(scene, std::max(index - 1, 0));
}

void MoveFrame(QGraphicsScene *scene, int delta) {
	const auto frames = Frames(scene);
	const auto index = CurrentFrameIndex(scene);
	if (index < 0) {
		return;
	}
	MoveLayer(scene, frames[index], delta);
	const auto now = Frames(scene);
	const auto at = ranges::find(now, frames[index]);
	ShowFrame(scene, int(at - begin(now)));
}

void RefreshAnimation(QGraphicsScene *scene) {
	if (AnimationMode(scene)) {
		ShowFrame(scene, CurrentFrameIndex(scene));
		if (S().playing && S().timer) {
			S().timer->callEach(1000 / std::clamp(S().settings.fps, 1, 30));
		}
	}
	Changed();
}

bool Playing() {
	return S().playing;
}

void SetPlaying(QGraphicsScene *scene, bool playing) {
	auto &s = S();
	if (playing && !AnimationMode(scene)) {
		SetAnimationMode(scene, true);
	}
	if (s.playing == playing) {
		return;
	}
	s.playing = playing;
	if (playing) {
		if (!s.timer) {
			s.timer = std::make_unique<base::Timer>([] {
				if (S().scene) {
					StepFrame(S().scene, 1);
				}
			});
		}
		s.timer->callEach(1000 / std::clamp(s.settings.fps, 1, 30));
	} else if (s.timer) {
		s.timer->cancel();
	}
	if (scene) {
		ShowFrame(scene, CurrentFrameIndex(scene));
	}
	Changed();
}

rpl::producer<> AnimationChanges() {
	return S().changes.events();
}

void EncodeSticker(
		QGraphicsScene *scene,
		Fn<void(QByteArray sticker, QString error)> done) {
	const auto frames = Frames(scene);
	const auto &settings = S().settings;
	const auto fps = std::clamp(settings.fps, 1, 30);
	if (frames.empty()) {
		done({}, u"There are no frames: every layer is a frame."_q);
		return;
	}
	const auto duration = crl::time(frames.size() * 1000 / fps);
	if (duration > kMaxStickerDuration) {
		done({}, u"A sticker lasts up to 3 seconds: %1 frames at %2 fps is "
			"%3 s. Use fewer frames or more frames per second."_q
				.arg(frames.size())
				.arg(fps)
				.arg(duration / 1000., 0, 'f', 1));
		return;
	}
	const auto rect = scene->sceneRect();
	const auto size = StickerSize(rect.size());
	const auto wasMode = AnimationMode(scene);
	const auto wasPlaying = Playing();
	const auto current = CurrentFrameIndex(scene);
	if (wasPlaying) {
		SetPlaying(scene, false);
	}
	if (!wasMode) {
		SetAnimationMode(scene, true);
	}
	scene->clearSelection();
	auto images = std::vector<QImage>();
	const auto tools = ActiveCanvasTools();
	for (auto i = 0; i != int(frames.size()); ++i) {
		Apply(scene, i, false);
		auto image = QImage(size, QImage::Format_ARGB32_Premultiplied);
		image.fill(Qt::transparent);
		auto p = QPainter(&image);
		p.setRenderHint(QPainter::Antialiasing);
		p.setRenderHint(QPainter::SmoothPixmapTransform);
		if (!settings.transparent && tools && tools->scene() == scene) {
			p.drawImage(QRect(QPoint(), size), tools->composite(false));
		} else {
			scene->render(&p, QRectF(QPointF(), QSizeF(size)), rect);
		}
		p.end();
		images.push_back(std::move(image));
	}
	if (!wasMode) {
		SetAnimationMode(scene, false);
	} else {
		ShowFrame(scene, current);
		if (wasPlaying) {
			SetPlaying(scene, true);
		}
	}
	crl::async([=, images = std::move(images)] {
		auto result = Media::Encode::RunFramesWebmSticker(
			images,
			double(fps),
			kMaxStickerBytes);
		crl::on_main([=, sticker = std::move(result.bytes)] {
			if (sticker.isEmpty()) {
				done({}, u"Could not encode the sticker."_q);
			} else if (sticker.size() > kMaxStickerBytes) {
				done({}, u"The sticker is over 256 KB even at the lowest "
					"quality: try fewer frames or a smaller picture."_q);
			} else {
				done(sticker, QString());
			}
		});
	});
}

void ExportSticker(std::shared_ptr<Ui::Show> show, bool send) {
	const auto scene = ActiveScene();
	if (!scene) {
		return;
	}
	show->showToast(u"Making the sticker…"_q);
	EncodeSticker(scene, [=](QByteArray sticker, QString error) {
		if (!error.isEmpty()) {
			show->showToast(error);
			return;
		}
		const auto write = [=](const QString &path) {
			auto file = QSaveFile(path);
			return file.open(QIODevice::WriteOnly)
				&& (file.write(sticker) == sticker.size())
				&& file.commit();
		};
		if (!send) {
			FileDialog::GetWritePath(
				QPointer<QWidget>(),
				u"Save the sticker"_q,
				u"WebM sticker (*.webm)"_q,
				QDir::home().filePath(u"sticker.webm"_q),
				[=](QString &&path) {
					if (path.isEmpty()) {
						return;
					}
					show->showToast(write(path)
						? u"Saved: %1 KB."_q.arg((sticker.size() + 1023) / 1024)
						: u"Could not save the sticker."_q);
				});
			return;
		}
		const auto path = StickerTmpPath();
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (!controller || !write(path)) {
			show->showToast(u"Could not prepare the sticker."_q);
			return;
		}
		const auto weak = base::make_weak(controller);
		Window::ShowChooseRecipientBox(controller, [=](
				not_null<Data::Thread*> thread) {
			const auto strong = weak.get();
			if (!strong) {
				return false;
			}
			const auto session = &thread->session();
			auto list = Storage::PrepareMediaList(
				QStringList{ path },
				st::sendMediaPreviewSize,
				session->premium());
			if (list.error != Ui::PreparedList::Error::None
				|| list.files.empty()) {
				show->showToast(u"Could not prepare the sticker."_q);
				return true;
			}
			session->api().sendFiles(
				std::move(list),
				SendMediaType::File,
				nullptr,
				Api::SendAction(thread, Api::SendOptions()));
			show->showToast(u"Sent."_q);
			return true;
		});
	});
}

} // namespace Xogram::EditorExt
