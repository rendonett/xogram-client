/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "editor/editor_paint.h"

// xogram includes
#include "xogram/editor/animation.h"
#include "xogram/editor/brushes.h"
#include "xogram/editor/layers.h"
#include "xogram/editor/shortcuts.h"
#include "xogram/editor/text_look.h"
#include "xogram/editor/tools.h"
#include "xogram/music/music_window.h"
#include "ui/layers/box_content.h"
#include "ui/painter.h"
#include "ui/widgets/popup_menu.h"
#include "styles/style_basic.h"
#include "styles/style_menu_icons.h"

#include "apiwrap.h"
#include "base/platform/base_platform_haptic.h"
#include "base/qthelp_url.h"
#include "chat_helpers/compose/compose_show.h"
#include "core/file_utilities.h"
#include "core/mime_type.h"
#include "core/shortcuts.h"
#include "data/stickers/data_stickers.h"
#include "data/data_document.h"
#include "data/data_location.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "editor/controllers/controllers.h"
#include "editor/scene/scene.h"
#include "editor/scene/scene_draft.h"
#include "editor/scene/scene_item_image.h"
#include "editor/scene/scene_item_line.h"
#include "editor/scene/scene_item_link.h"
#include "editor/scene/scene_item_location.h"
#include "editor/scene/scene_item_message.h"
#include "editor/scene/scene_item_reaction.h"
#include "editor/scene/scene_item_shape.h"
#include "editor/scene/scene_item_sticker.h"
#include "editor/scene/scene_item_text.h"
#include "editor/scene/scene_item_video.h"
#include "editor/scene/scene_item_weather.h"
#include "editor/editor_gif.h"
#include "editor/editor_link_box.h"
#include "editor/editor_message_media.h"
#include "editor/editor_message_render.h"
#include "editor/editor_message_source.h"
#include "editor/editor_weather.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "lottie/lottie_single_player.h"
#include "main/main_session.h"
#include "media/media_video_frames.h"
#include "platform/platform_file_utilities.h"
#include "storage/storage_account.h"
#include "storage/storage_media_prepare.h"
#include "ui/boxes/confirm_box.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/controls/location_picker.h"
#include "ui/toast/toast.h"
#include "ui/emoji_config.h"
#include "ui/rect.h"
#include "ui/ui_utility.h"
#include "window/themes/window_theme.h"

#include "styles/style_editor.h"

#include <QGraphicsView>
#include <QtWidgets/QApplication>
#include <QNativeGestureEvent>
#include <QScrollBar>
#include <QWheelEvent>
#include <QtCore/QMimeData>
#include <QtGui/QGuiApplication>

namespace Editor {
namespace {

constexpr auto kMaxBrush = 25.;
constexpr auto kMinBrush = 1.;
constexpr auto kShapeSizeRatio = 2. / 5.;
constexpr auto kMediaSizeRatio = 1. / 2.;
constexpr auto kImageMaxSizeRatio = 4.;

constexpr auto kRoundVideoSideRatio = 0.43;
constexpr auto kRoundVideoRight = 16.;
constexpr auto kRoundVideoTop = 72.;
constexpr auto kAndroidDpPerWidth = 360.;
constexpr auto kRoundVideoThumbnailSide = 400;

constexpr auto kMessageMediaLoadingDelay = crl::time(200);
constexpr auto kMessageMaxWidthRatio = 0.88;
constexpr auto kMessageMaxHeightRatio = 0.7;
constexpr auto kMessagesCascadeRatio = 1. / 20.;

[[nodiscard]] bool IsForwardMimeData(not_null<const QMimeData*> data) {
	return data->hasFormat(u"application/x-td-forward"_q);
}

[[nodiscard]] QString MimeLinkUrl(not_null<const QMimeData*> data) {
	const auto urls = Core::ReadMimeUrls(data);
	const auto text = (urls.size() == 1 && !urls.front().isLocalFile())
		? urls.front().toString()
		: urls.isEmpty()
		? Core::ReadMimeText(data).trimmed()
		: QString();
	if (text.isEmpty() || text.contains('\n') || text.contains(' ')) {
		return QString();
	}
	return qthelp::validate_url(text);
}

[[nodiscard]] float64 BrushSize(const Brush &brush) {
	return kMinBrush + float64(kMaxBrush - kMinBrush) * brush.sizeRatio;
}

[[nodiscard]] int DefaultShapeSize(const QSize &imageSize) {
	return std::max(
		int(std::min(imageSize.width(), imageSize.height())
			* kShapeSizeRatio),
		1);
}

constexpr auto kMinCanvasZoom = 0.1; // xogram: 1. upstream
constexpr auto kFitCanvasZoom = 1.;
constexpr auto kMaxCanvasZoom = 16.; // xogram: 8. upstream
constexpr auto kCanvasZoomStep = 1.15;
constexpr auto kZoomEpsilon = 0.0001;
constexpr auto kMinItemZoom = 0.1;
constexpr auto kMaxItemZoom = 10.;
constexpr auto kCanvasZoomStepFine = 1.015;
constexpr auto kZoomSmoothTau = 60.;
constexpr auto kZoomMaxFrameDelta = crl::time(64);
constexpr auto kTextBakeDelay = crl::time(300);

std::shared_ptr<Scene> EnsureScene(
		PhotoModifications &mods,
		const QSize &size) {
	if (!mods.paint) {
		mods.paint = std::make_shared<Scene>(QRectF(QPointF(), size));
	}
	return mods.paint;
}

} // namespace

using ItemPtr = std::shared_ptr<QGraphicsItem>;

Paint::Paint(
	not_null<Ui::RpWidget*> parent,
	PhotoModifications &modifications,
	const QSize &imageSize,
	std::shared_ptr<Controllers> controllers,
	Fn<QImage(QRect)> blurSource,
	const EditorData &data)
: RpWidget(parent)
, _controllers(controllers)
, _scene(EnsureScene(modifications, imageSize))
, _view(base::make_unique_q<QGraphicsView>(_scene.get(), this))
, _viewport(_view->viewport())
, _imageSize(imageSize)
, _fixedCrop(data.fixedCrop)
, _composeAnimated(data.composeAnimated)
, _composeSound(data.composeSound)
, _storyEditor(data.story.has_value())
, _messageMediaLoadingTimer([=] {
	_messageMediaLoadingToast = Ui::Toast::Show(
		this,
		{
			.text = tr::lng_contacts_loading(tr::now, tr::marked),
			.infinite = true,
		});
}) {
	Xogram::EditorExt::SetActiveScene(_scene.get());
	Xogram::EditorExt::TrackPressure(_view->viewport());
	Expects(modifications.paint != nullptr);

	_scene->setBlurSource(std::move(blurSource));

	{
		constexpr auto kDefaultFontSizeDivisor = 15.;
		const auto shortSide = std::min(
			imageSize.width(),
			imageSize.height());
		_scene->setTextDefaults(
			QColor(255, 255, 255),
			shortSide / kDefaultFontSizeDivisor,
			TextStyle::Plain,
			TextTypeface::Default,
			TextAlignment::Center);
	}

	keepResult();

	_view->show();
	_view->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	_view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	_view->setFrameStyle(int(QFrame::NoFrame) | QFrame::Plain);
	_view->setBackgroundBrush(Qt::transparent);
	_view->setAttribute(Qt::WA_TranslucentBackground, true);
	_viewport->setAutoFillBackground(false);
	_viewport->setAttribute(Qt::WA_TranslucentBackground, true);
	_viewport->installEventFilter(this);
	_view->setAcceptDrops(false);
	_viewport->setAcceptDrops(false);

	_scene->textEditStates(
	) | rpl::on_next([=](bool editing) {
		_textEditing = editing;
		if (editing) {
			_textBakeTimer.cancel();
		}
	}, lifetime());

	_textBakeTimer.setCallback([=] { bakeTextScales(); });

	// Undo / Redo.
	controllers->undoController->performRequestChanges(
	) | rpl::on_next([=](const Undo &command) {
		if (_textEditing.current()) {
			return;
		}
		if (command == Undo::Undo) {
			_scene->performUndo();
		} else {
			_scene->performRedo();
		}

		_hasUndo = _scene->hasUndo();
		_hasRedo = _scene->hasRedo();
	}, lifetime());

	controllers->undoController->setCanPerformChanges(rpl::merge(
		rpl::combine(
			_hasUndo.value(),
			_textEditing.value()
		) | rpl::map([](bool enable, bool editing) {
			return UndoController::EnableRequest{
				.command = Undo::Undo,
				.enable = enable && !editing,
			};
		}),
		rpl::combine(
			_hasRedo.value(),
			_textEditing.value()
		) | rpl::map([](bool enable, bool editing) {
			return UndoController::EnableRequest{
				.command = Undo::Redo,
				.enable = enable && !editing,
			};
		})));

	Shortcuts::Requests(
	) | rpl::on_next([=](not_null<Shortcuts::Request*> request) {
		request->check(Shortcuts::Command::ShowChatPreview, 2)
			&& request->handle([=] {
				const auto item = _scene->focusItem();
				if (item && (item->type() >= ItemBase::Type)) {
					_scene->raiseItem(static_cast<ItemBase*>(item));
				}
				return true;
			});
	}, lifetime());

	if (controllers->stickersPanelController) {
		using ShowRequest = StickersPanelController::ShowRequest;
		const auto panel = controllers->stickersPanelController.get();
		_scene->setTextEmojiPanel(panel->textEmojiPanel());
		panel->textEmojiChosen() | rpl::on_next([=](EmojiPtr emoji) {
			panel->hideTextEmojiPanel();
			_scene->insertText(emoji->text());
		}, lifetime());
		_textEditing.changes() | rpl::filter([](bool editing) {
			return !editing;
		}) | rpl::on_next([=] {
			panel->hideTextEmojiPanel();
		}, lifetime());

		controllers->stickersPanelController->setShowRequestChanges(
			rpl::merge(
				panel->emojiChosen(
				) | rpl::map_to(ShowRequest::HideAnimated),
				panel->gifChosen(
				) | rpl::map_to(ShowRequest::HideAnimated),
				controllers->stickersPanelController->stickerChosen(
				) | rpl::map_to(ShowRequest::HideAnimated),
				controllers->stickersPanelController->photoRequests(
				) | rpl::map_to(ShowRequest::HideAnimated),
				controllers->stickersPanelController->audioRequests(
				) | rpl::map_to(ShowRequest::HideAnimated),
				controllers->stickersPanelController->linkRequests(
				) | rpl::map_to(ShowRequest::HideAnimated),
				controllers->stickersPanelController->locationRequests(
				) | rpl::map_to(ShowRequest::HideAnimated),
				controllers->stickersPanelController->weatherRequests(
				) | rpl::map_to(ShowRequest::HideAnimated),
				controllers->stickersPanelController->reactionRequests(
				) | rpl::map_to(ShowRequest::HideAnimated)));

		controllers->stickersPanelController->stickerChosen(
		) | rpl::on_next([=](not_null<DocumentData*> document) {
			addMediaItem(std::make_shared<ItemSticker>(
				document,
				itemBaseData()));
		}, lifetime());

		panel->emojiChosen() | rpl::on_next([=](EmojiPtr emoji) {
			const auto side = Ui::Emoji::GetSizeLarge();
			auto image = QImage(
				side,
				side,
				QImage::Format_ARGB32_Premultiplied);
			image.setDevicePixelRatio(style::DevicePixelRatio());
			image.fill(Qt::transparent);
			{
				auto p = QPainter(&image);
				Ui::Emoji::Draw(p, emoji, side, 0, 0);
			}
			auto data = itemBaseData();
			data.size /= 2;
			addMediaItem(
				std::make_shared<ItemImage>(
					Ui::PixmapFromImage(std::move(image)),
					data));
		}, lifetime());
		panel->gifChosen() | rpl::on_next([=](
			not_null<DocumentData*> gif) {
			auto addGif = [=](Storage::PhotoEditorMedia &&media) {
				addMedia(std::move(media));
			};
			LoadGif(this, gif, std::move(addGif));
		}, lifetime());

		controllers->stickersPanelController->photoRequests(
		) | rpl::on_next([=] {
			choosePhotoFile();
		}, lifetime());

		controllers->stickersPanelController->audioRequests(
		) | rpl::on_next([=] {
			chooseAudioFile();
		}, lifetime());

		controllers->stickersPanelController->linkRequests(
		) | rpl::on_next([=] {
			chooseLink(QString());
		}, lifetime());

		controllers->stickersPanelController->reactionRequests(
		) | rpl::on_next([=](Data::ReactionId reaction) {
			addStoryReaction(reaction);
		}, lifetime());

		controllers->stickersPanelController->locationRequests(
		) | rpl::on_next([=] {
			chooseLocation();
		}, lifetime());

		controllers->stickersPanelController->weatherRequests(
		) | rpl::on_next([=] {
			chooseWeather();
		}, lifetime());

		_scene->reactionPickRequests(
		) | rpl::on_next([=](not_null<ItemReaction*> item) {
			_pickingReaction = _scene->itemShared(item);
			controllers->stickersPanelController->showReactionsSelector(
				reactionItemRect(item));
		}, lifetime());

		_scene->canvasPresses(
		) | rpl::on_next([=] {
			controllers->stickersPanelController->hideReactionsSelector();
		}, lifetime());

		_scene->canvasReleases(
		) | rpl::on_next([=](Qt::MouseButton button) {
			if (button == Qt::LeftButton) {
				updateReactionSelector();
			}
		}, lifetime());

		_scene->itemContextMenuRequests(
		) | rpl::on_next([=] {
			controllers->stickersPanelController->hideReactionsSelector();
		}, lifetime());

		QObject::connect(
			_scene.get(),
			&QGraphicsScene::selectionChanged,
			this,
			[=] { updateReactionSelector(); });

		_scene->locationPickRequests(
		) | rpl::on_next([=](not_null<ItemLocation*> item) {
			chooseLocation(item.get());
		}, lifetime());

		controllers->stickersPanelController->reactionPicked(
		) | rpl::on_next([=](Data::ReactionId reaction) {
			const auto item = _pickingReaction.lock();
			if (item && (item->type() == ItemReaction::Type)) {
				static_cast<ItemReaction*>(item.get())->setReaction(reaction);
			}
		}, lifetime());
	}

	_scene->pendingShapeStates(
	) | rpl::on_next([=](bool armed) {
		if (!_viewport) {
			return;
		} else if (armed) {
			_viewport->setCursor(Qt::CrossCursor);
		} else {
			_viewport->unsetCursor();
		}
	}, lifetime());

	rpl::merge(
		controllers->stickersPanelController
			? controllers->stickersPanelController->stickerChosen(
				) | rpl::to_empty
			: rpl::never<>() | rpl::type_erased,
		_scene->addsItem()
	) | rpl::on_next([=] {
		clearRedoList();
		updateUndoState();
	}, lifetime());

	_scene->removesItem(
	) | rpl::on_next([=] {
		updateUndoState();
	}, lifetime());

	_zoomAnimation.init([=](crl::time now) {
		return zoomAnimationStep(now);
	});

	xogramInit();
}

bool Paint::zoomSceneItems(float64 wheelDelta, bool fine) {
	if (!wheelDelta) {
		return false;
	}
	const auto step = wheelDelta
		/ float64(QWheelEvent::DefaultDeltasPerStep);
	const auto base = fine ? kCanvasZoomStepFine : kCanvasZoomStep;
	return zoomSceneItemsByFactor(std::pow(base, step));
}

bool Paint::zoomSceneItemsByFactor(float64 factor) {
	const auto center = rect::center(_scene->canvasRect());
	auto applied = false;
	for (const auto &item : _scene->items()) {
		const auto raw = item.get();
		const auto oldScale = raw->scale();
		const auto newScale = std::clamp(
			oldScale * factor,
			kMinItemZoom,
			kMaxItemZoom);
		if (std::abs(newScale - oldScale) < kZoomEpsilon) {
			continue;
		}
		const auto ratio = newScale / oldScale;
		raw->setScale(newScale);
		const auto pos = raw->pos();
		raw->setPos(center + (pos - center) * ratio);
		applied = true;
	}
	if (!applied && std::abs(factor - 1.) > kZoomEpsilon) {
		if (!_zoomAtLimit) {
			_zoomAtLimit = true;
			base::Platform::Haptic();
		}
	} else if (applied) {
		_zoomAtLimit = false;
		_textBakeTimer.callOnce(kTextBakeDelay);
	}
	return applied;
}

void Paint::bakeTextScales() {
	for (const auto &item : _scene->items()) {
		if (item->isNormalStatus()
			&& (item->type() == ItemText::Type)
			&& item->isVisible()) {
			static_cast<ItemText*>(item.get())->bakeScale();
		}
	}
}

void Paint::zoomCanvas(float64 factor, QPoint viewportPoint, bool animated) {
	const auto view = _view.get();
	if (!view || !_viewport) {
		return;
	}
	const auto current = _zoomAnimation.animating()
		? _zoomTarget
		: _transform.userZoom;
	const auto raw = current * factor;
	auto newTarget = std::clamp(raw, kMinCanvasZoom, kMaxCanvasZoom);
	// xogram: the wheel stops once at the fit on its way.
	if ((current > kFitCanvasZoom + kZoomEpsilon
			&& newTarget < kFitCanvasZoom)
		|| (current < kFitCanvasZoom - kZoomEpsilon
			&& newTarget > kFitCanvasZoom)) {
		newTarget = kFitCanvasZoom;
	}
	const auto pushingPastLimit
		= (factor > 1. && raw > kMaxCanvasZoom + kZoomEpsilon)
		|| (factor < 1. && raw < kMinCanvasZoom - kZoomEpsilon);
	if (std::abs(newTarget - current) < kZoomEpsilon) {
		if (pushingPastLimit && !_zoomAtLimit) {
			_zoomAtLimit = true;
			base::Platform::Haptic();
		}
		return;
	}
	_zoomAtLimit = false;
	_zoomTarget = newTarget;
	_zoomFocus = viewportPoint;
	_zoomAnchorScene = view->mapToScene(viewportPoint);
	if (animated) {
		if (!_zoomAnimation.animating()) {
			_zoomLastFrame = crl::now();
			_zoomAnimation.start();
		}
	} else {
		_zoomAnimation.stop();
		applyCanvasZoom(newTarget, false);
	}
}

void Paint::applyCanvasZoom(float64 zoom, bool subpixel) {
	const auto view = _view.get();
	if (!view || !_viewport) {
		return;
	}
	_transform.userZoom = zoom;
	if (!subpixel
		&& std::abs(zoom - kFitCanvasZoom) < kZoomEpsilon
		&& !_viewAngle) {
		_viewMoved = false; // xogram: back at the fit, back in place
	}
	updateViewGeometry();
	applyViewTransform();
	const auto sceneAtFocus = view->mapToScene(_zoomFocus);
	const auto center = view->mapToScene(rect::center(_viewport->rect()));
	view->centerOn(center - (sceneAtFocus - _zoomAnchorScene));
	xogramViewHint();
	if (subpixel) {
		const auto landed = view->viewportTransform().map(_zoomAnchorScene);
		auto residual = QPointF(_zoomFocus) - landed;
		residual.setX(std::clamp(residual.x(), -1., 1.));
		residual.setY(std::clamp(residual.y(), -1., 1.));
		view->setTransform(view->transform()
			* QTransform().translate(residual.x(), residual.y()));
	}
	if (const auto parent = parentWidget()) {
		parent->update();
	}
}

bool Paint::zoomAnimationStep(crl::time now) {
	const auto delta = std::clamp(
		now - _zoomLastFrame,
		crl::time(0),
		kZoomMaxFrameDelta);
	_zoomLastFrame = now;

	const auto shown = _transform.userZoom;
	const auto ratio = 1. - std::exp(-float64(delta) / kZoomSmoothTau);
	auto next = shown + (_zoomTarget - shown) * ratio;
	const auto finished = std::abs(next - _zoomTarget) < kZoomEpsilon;
	if (finished) {
		next = _zoomTarget;
	}
	applyCanvasZoom(next, !finished);
	return !finished;
}

void Paint::panSceneItems(QPointF sceneDelta) {
	if (sceneDelta.isNull()) {
		return;
	}
	for (const auto &item : _scene->items()) {
		item->setPos(item->pos() + sceneDelta);
	}
}

QPointF Paint::mapWidgetDeltaToScene(QPoint delta) const {
	if (!_view) {
		return QPointF(delta);
	}
	return _view->mapToScene(delta) - _view->mapToScene(QPoint());
}

Paint::~Paint() {
	Xogram::EditorExt::SetAnimationMode(_scene.get(), false);
	if (Xogram::EditorExt::ActiveScene() == _scene.get()) {
		Xogram::EditorExt::SetActiveScene(nullptr);
	}
	_scene->setPendingShape(std::nullopt);
	_scene->cancelTextEditing();
	_scene->releaseAnimations();
	if (_viewport) {
		_viewport->removeEventFilter(this);
	}
	qApp->removeEventFilter(this);
	Xogram::EditorExt::SetEditorHintHandler(nullptr);
	Xogram::EditorExt::SetEditorActionHandler(nullptr);
}

void Paint::updateViewGeometry() {
	if (_canvasGeometry.isEmpty()) {
		return;
	}
	const auto target = xogramFree() ? _outerGeometry : _canvasGeometry;
	if (geometry() != target) {
		// xogram: keep the points of the gestures in progress in place.
		const auto shift = geometry().topLeft() - target.topLeft();
		_zoomFocus += shift;
		_pan.point += shift;
		_holdDrag.last += shift;
		_holdDrag.press += shift;
		setGeometry(target);
	}
	_view->setGeometry(rect());
}

void Paint::applyTransform(
		QRect geometry,
		QRect canvasGeometry,
		QRectF canvas,
		int angle,
		bool flipped) {
	if (geometry.isEmpty() || canvasGeometry.isEmpty()) {
		return;
	}
	_canvasGeometry = canvasGeometry;
	_canvas = canvas;
	_outerGeometry = parentWidget() ? parentWidget()->rect() : geometry;
	_view->setSceneRect((canvas == _scene->sceneRect()) ? QRectF() : canvas);
	_scene->setCanvasRect(canvas);

	const auto center = (_transform.fitZoom <= 0.)
		|| _view->viewport()->rect().isEmpty()
		|| (_transform.userZoom == kMinCanvasZoom)
		? rect::center(canvas)
		: _view->mapToScene(_view->viewport()->rect().center());
	const auto size = geometry.size();

	const auto rotatedImageSize = QTransform()
		.rotate(angle)
		.mapRect(QRect(QPoint(), _imageSize));

	const auto ratioW = size.width() / float64(rotatedImageSize.width())
		* (flipped ? -1 : 1);
	const auto ratioH = size.height() / float64(rotatedImageSize.height());

	_view->setGeometry(rect());

	_transform = {
		.angle = angle,
		.flipped = flipped,
		.fitZoom = ((std::abs(ratioW) + std::abs(ratioH)) / 2.),
		.ratioW = ratioW,
		.ratioH = ratioH,
		.userZoom = _transform.userZoom,
	};
	updateViewGeometry();
	applyViewTransform();
	_view->centerOn(center);
	if (const auto parent = parentWidget()) {
		parent->update();
	}
}

std::shared_ptr<Scene> Paint::saveScene() const {
	// xogram: the picture has every layer, not the frame on screen.
	Xogram::EditorExt::SetAnimationMode(_scene.get(), false);
	_scene->save(SaveState::Save);
	return (_scene->items().empty() && !_scene->audio())
		? nullptr
		: _scene;
}

bool Paint::hasItems() const {
	return !_scene->items().empty();
}

void Paint::resetSceneBaseline() {
	_sceneBaseline = SceneFingerprint(_scene.get());
}

bool Paint::sceneChanged() const {
	return SceneFingerprint(_scene.get()) != _sceneBaseline;
}

void Paint::restoreScene() {
	_scene->restore(SaveState::Save);
}

void Paint::cancel() {
	_scene->restore(SaveState::Keep);
}

void Paint::keepResult() {
	_scene->save(SaveState::Keep);
}

void Paint::clearRedoList() {
	_scene->clearRedoList();

	_hasRedo = false;
}

void Paint::updateUndoState() {
	_hasUndo = _scene->hasUndo();
	_hasRedo = _scene->hasRedo();
}

void Paint::applyBrush(const Brush &brush) {
	_scene->applyBrush(
		brush.color,
		BrushSize(brush),
		brush.tool);
	_scene->updatePendingShapeBrush(brush.color, BrushSize(brush));
}

void Paint::applyBrushToSelectedShape(const Brush &brush) {
	_scene->setSelectedShapeBrush(brush.color, BrushSize(brush));
}

void Paint::createTextItem() {
	disarmShapeTool();
	_scene->createTextAtCenter(-_transform.angle, _transform.flipped);
}

void Paint::createShapeItem(ShapeType shape, const Brush &brush, bool fill) {
	disarmShapeTool();
	auto data = itemBaseData();
	data.size = DefaultShapeSize(_imageSize);
	const auto item = std::make_shared<ItemShape>(
		shape,
		brush.color,
		BrushSize(brush),
		fill,
		std::move(data));
	_scene->addItem(item);
	_scene->clearSelection();
	item->setSelected(true);
	item->setFocus();
	_view->setFocus();
}

void Paint::armShapeTool(ShapeType shape, const Brush &brush, bool fill) {
	_scene->setPendingShape(Scene::PendingShape{
		.shape = shape,
		.color = brush.color,
		.strokeWidth = BrushSize(brush),
		.defaultSize = DefaultShapeSize(_imageSize),
		.fill = fill,
		.rotation = -_transform.angle,
		.flipped = _transform.flipped,
	});
}

void Paint::disarmShapeTool() {
	_scene->setPendingShape(std::nullopt);
}

bool Paint::handleKeyPress(not_null<QKeyEvent*> e) {
	const auto key = e->key();
	if ((key == Qt::Key_Escape) && _scene->hasPendingShape()) {
		disarmShapeTool();
		return true;
	} else if (!_scene->audioSelected()) {
		return false;
	} else if (key == Qt::Key_Escape) {
		_scene->setAudioSelected(false);
		return true;
	} else if ((key == Qt::Key_Delete) || (key == Qt::Key_Backspace)) {
		removeAudio();
		return true;
	}
	return false;
}

void Paint::clearSelection() {
	_scene->clearSelection();
}

void Paint::removeAudio() {
	_scene->setAudio(nullptr);
}

void Paint::setAudioSelected(bool selected) {
	_scene->setAudioSelected(selected);
}

bool Paint::canEqualizeDurations() const {
	return _scene->canEqualizeDurations();
}

void Paint::matchDurations(crl::time duration) {
	_scene->matchDurations(duration);
}

bool Paint::durationsLinked() const {
	return _scene->durationsLinked();
}

void Paint::setDurationsLinked(bool linked) {
	_scene->setDurationsLinked(linked);
}

rpl::producer<> Paint::durationsLinkChanges() const {
	return _scene->durationsLinkChanges();
}

std::shared_ptr<AudioTrack> Paint::audio() const {
	return _scene->audio();
}

bool Paint::audioSelected() const {
	return _scene->audioSelected();
}

rpl::producer<> Paint::audioChanges() const {
	return _scene->audioChanges();
}

rpl::producer<bool> Paint::audioSelectedChanges() const {
	return _scene->audioSelectedChanges();
}

void Paint::applyTextPrefs(const TextPrefs &prefs) {
	_scene->applyTextPrefs(prefs);
}

void Paint::setTextColor(const QColor &color) {
	_scene->setTextColor(color);
}

void Paint::setSelectedTextColor(const QColor &color) {
	_scene->setSelectedTextColor(color);
}

rpl::producer<QColor> Paint::textColorRequests() const {
	return _scene->textColorRequests();
}

rpl::producer<TextPrefs> Paint::textPrefsUsed() const {
	return _scene->textPrefsUsed();
}

rpl::producer<QColor> Paint::textItemSelections() const {
	return _scene->textItemSelections();
}

rpl::producer<> Paint::textItemDeselections() const {
	return _scene->textItemDeselections();
}

rpl::producer<bool> Paint::textEditStates() const {
	return _scene->textEditStates();
}

rpl::producer<QColor> Paint::shapeItemSelections() const {
	return _scene->shapeItemSelections();
}

auto Paint::videoClipSelections() const
-> rpl::producer<std::shared_ptr<VideoClip>> {
	return _scene->videoClipSelections();
}

rpl::producer<> Paint::shapeItemDeselections() const {
	return _scene->shapeItemDeselections();
}

rpl::producer<bool> Paint::shapeToolStates() const {
	return _scene->pendingShapeStates();
}

bool Paint::canHandleMimeData(const QMimeData *data) const {
	if (!data || _textEditing.current()) {
		return false;
	} else if (IsForwardMimeData(data)) {
		return session() && !session()->data().mimeForwardIds(data).empty();
	} else if (session() && !MimeLinkUrl(data).isEmpty()) {
		return true;
	}
	return Storage::ValidatePhotoEditorMediaDragData(
		data,
		_composeAnimated,
		_composeSound);
}

void Paint::handleMimeData(const QMimeData *data) {
	if (IsForwardMimeData(data)) {
		if (const auto session = Paint::session()) {
			addMessages(session->data().takeMimeForwardIds(data));
		}
		return;
	}
	const auto urls = Core::ReadMimeUrls(data);
	if (urls.size() == 1 && urls.front().isLocalFile()) {
		readMediaFile(
			Platform::File::UrlToLocal(urls.front()),
			QByteArray());
	} else if (auto read = Core::ReadMimeImage(data)) {
		addMedia({ .image = std::move(read.image) });
	} else if (const auto url = MimeLinkUrl(data); !url.isEmpty()) {
		chooseLink(url);
	} else {
		addMedia({});
	}
}

Main::Session *Paint::session() const {
	const auto &show = _controllers->sessionShow;
	return show ? &show->session() : nullptr;
}

void Paint::addMessages(const MessageIdsList &ids) {
	const auto session = Paint::session();
	if (!session) {
		return;
	}
	auto added = base::flat_set<not_null<HistoryItem*>>();
	auto forbidden = (HistoryItem*)nullptr;
	auto index = 0;
	for (const auto &id : ids) {
		const auto item = session->data().message(id);
		if (!item) {
			continue;
		}
		if (CanImportMessageMedia(item, _composeAnimated, _storyEditor)) {
			if (++_pendingMessageMedia == 1) {
				_messageMediaLoadingTimer.callOnce(kMessageMediaLoadingDelay);
			}
			const auto done = [=](Storage::PhotoEditorMedia &&media) {
				if (--_pendingMessageMedia == 0) {
					_messageMediaLoadingTimer.cancel();
					if (const auto toast = _messageMediaLoadingToast.get()) {
						toast->hide();
						_messageMediaLoadingToast = nullptr;
					}
				}
				addMedia(std::move(media));
			};
			ReadMessageMedia(item, lifetime(), crl::guard(this, done));
			continue;
		}
		const auto render = MessageToRender(item);
		if (!added.emplace(render).second) {
			continue;
		} else if (MessageForbidsRender(render)) {
			forbidden = render;
			continue;
		} else if (!CanRenderMessage(render)) {
			if (render->hasDirectLink()) {
				addLinkItem({
					.url = session->api().exportDirectMessageLink(
						render,
						false),
					.preview = false,
				});
			}
			continue;
		}
		addMessageItem(std::make_shared<MessageSource>(render), index++);
	}
	if (forbidden) {
		_controllers->show->showBox(Ui::MakeInformBox(
			forbidden->history()->peer->isBroadcast()
				? tr::lng_error_noforwards_channel()
				: tr::lng_error_noforwards_group()));
	}
}

void Paint::addMessageItem(
		std::shared_ptr<MessageSource> source,
		int index,
		std::optional<bool> dark,
		std::optional<QPointF> position) {
	auto renderer = std::make_unique<MessageRenderer>(source);
	renderer->setDark(dark);
	auto data = messageItemData(renderer->size());
	const auto scene = _scene->sceneRect().size();
	const auto shift = int(std::min(scene.width(), scene.height())
		* kMessagesCascadeRatio) * index;
	data.x = position ? int(position->x()) : (data.x + shift);
	data.y = position ? int(position->y()) : (data.y + shift);
	const auto item = std::make_shared<ItemMessage>(
		std::move(source),
		std::move(renderer),
		std::move(data),
		dark,
		MessageVideoOptions{
			.play = _composeAnimated,
			.sound = _composeSound,
		});
	item->setEditCallback(crl::guard(this, [=](
			not_null<ItemMessage*> item) {
		const auto &link = item->source()->link();
		chooseLink(link ? link->url : QString(), item);
	}));
	addMediaItem(item);
}

void Paint::addLinkItem(LinkPreview link, std::optional<QPointF> position) {
	auto data = itemBaseData();
	data.size = std::max(
		int(std::ceil(ItemLink::MakePill(link, _imageSize).size().width())),
		1);
	if (position) {
		data.x = int(position->x());
		data.y = int(position->y());
	}
	const auto item = std::make_shared<ItemLink>(std::move(link), data);
	item->setEditCallback(crl::guard(this, [=](not_null<ItemLink*> item) {
		chooseLink(item->link().url, item);
	}));
	addMediaItem(item);
}

void Paint::chooseLink(const QString &url, ItemBase *editing) {
	const auto &show = _controllers->sessionShow;
	if (!show) {
		return;
	}
	auto link = std::optional<LinkPreview>();
	if (!editing) {
	} else if (editing->type() == ItemMessage::Type) {
		const auto item = static_cast<ItemMessage*>(editing);
		link = item->source()->link();
		if (link) {
			link->dark = item->dark().value_or(
				Window::Theme::IsNightMode());
		}
	} else if (editing->type() == ItemLink::Type) {
		link = static_cast<ItemLink*>(editing)->link();
	}
	const auto weak = editing
		? std::weak_ptr(_scene->itemShared(editing))
		: std::weak_ptr<NumberedItem>();
	_controllers->layerShow->showBox(LinkBox({
		.show = show,
		.url = url,
		.editing = link,
		.done = crl::guard(this, [=](LinkBoxResult &&result) {
			applyLinkResult(std::move(result), weak);
		}),
	}));
}

void Paint::addStoryLink(LinkPreview link) {
	addLinkItem(std::move(link), std::nullopt);
}

void Paint::applyLinkResult(
		LinkBoxResult &&result,
		std::weak_ptr<NumberedItem> editing) {
	const auto strong = editing.lock();
	const auto raw = (strong && strong->isNormalStatus())
		? strong.get()
		: nullptr;
	if (raw && result.message && raw->type() == ItemMessage::Type) {
		const auto item = static_cast<ItemMessage*>(raw);
		item->setSource(std::move(result.message));
		item->setDark(result.dark);
		return;
	} else if (raw && result.pill && raw->type() == ItemLink::Type) {
		static_cast<ItemLink*>(raw)->setLink(std::move(*result.pill));
		return;
	}
	const auto position = raw
		? std::make_optional(raw->scenePos())
		: std::nullopt;
	if (raw) {
		_scene->removeItem(strong);
	}
	if (result.message) {
		addMessageItem(std::move(result.message), 0, result.dark, position);
	} else if (result.pill) {
		addLinkItem(std::move(*result.pill), position);
	}
}

void Paint::readMediaFile(const QString &path, const QByteArray &content) {
	Storage::ReadPhotoEditorMediaAsync(path, content, crl::guard(this, [=](
			Storage::PhotoEditorMedia &&media) {
		addMedia(std::move(media));
	}));
}

void Paint::addStoryReaction(Data::ReactionId reaction) {
	const auto controller = _controllers->stickersPanelController.get();
	if (!controller || reaction.empty()) {
		return;
	}
	auto data = itemBaseData();
	data.size = std::min(data.size, _imageSize.width() / 3);
	addMediaItem(std::make_shared<ItemReaction>(
		&controller->session(),
		reaction,
		false,
		std::move(data)));
	Ui::PostponeCall(this, [=] { updateReactionSelector(); });
}

void Paint::updateReactionSelector() {
	const auto controller = _controllers->stickersPanelController.get();
	if (!controller) {
		return;
	}
	ItemReaction *picked = nullptr;
	for (const auto item : _scene->selectedItems()) {
		if (item->type() == ItemReaction::Type) {
			picked = static_cast<ItemReaction*>(item);
			break;
		}
	}
	if (!picked || QGuiApplication::mouseButtons() != Qt::NoButton) {
		controller->hideReactionsSelector();
		return;
	}
	_pickingReaction = _scene->itemShared(picked);
	controller->showReactionsSelector(reactionItemRect(picked));
}

QRect Paint::reactionItemRect(not_null<ItemReaction*> item) const {
	const auto rect = item->contentRect();
	return QRect(
		_view->viewport()->mapToGlobal(_view->mapFromScene(
			item->mapToScene(rect.topLeft()))),
		_view->viewport()->mapToGlobal(_view->mapFromScene(
			item->mapToScene(rect.bottomRight())))
	).normalized();
}

void Paint::addStoryLocation(
		LocationData location,
		std::optional<QPointF> position) {
	auto data = itemBaseData();
	data.size = std::max(
		int(std::ceil(ItemLocation::MakePill(location, _imageSize)
			.size().width())),
		1);
	if (position) {
		data.x = int(position->x());
		data.y = int(position->y());
	}
	const auto item = std::make_shared<ItemLocation>(
		std::move(location),
		std::move(data));
	item->setEditCallback(crl::guard(this, [=](
			not_null<ItemLocation*> item) {
		chooseLocation(item.get());
	}));
	addMediaItem(item);
}

void Paint::chooseLocation(ItemBase *editing) {
	const auto session = Paint::session();
	if (!session) {
		return;
	}
	const auto weak = editing
		? std::weak_ptr(_scene->itemShared(editing))
		: std::weak_ptr<NumberedItem>();
	Ui::LocationPicker::Show({
		.parent = this,
		.config = Ui::ResolveMapsConfig(session),
		.chooseLabel = tr::lng_stories_location_add(),
		.callback = crl::guard(this, [=](
				Data::LocationPoint point,
				Core::GeoAddress address) {
			const auto title = !address.city.isEmpty()
				? (address.country.isEmpty()
					? address.city
					: address.city + u", "_q + address.country)
				: address.name;
			applyLocationResult(LocationData{
				.lat = point.lat(),
				.lon = point.lon(),
				.title = title,
				.address = address.name,
				.countryIso2 = address.countryIso2,
				.city = address.city,
			}, weak);
		}),
		.quit = [] { Shortcuts::Launch(Shortcuts::Command::Quit); },
		.storageId = session->local().resolveStorageIdBots(),
		.closeRequests = death(),
	});
}

void Paint::applyLocationResult(
		LocationData data,
		std::weak_ptr<NumberedItem> editing) {
	const auto strong = editing.lock();
	const auto raw = (strong
		&& strong->isNormalStatus()
		&& strong->type() == ItemLocation::Type)
		? static_cast<ItemLocation*>(strong.get())
		: nullptr;
	if (raw) {
		raw->setLocation(std::move(data));
		return;
	}
	const auto position = strong
		? std::make_optional(strong->scenePos())
		: std::nullopt;
	if (strong) {
		_scene->removeItem(strong);
	}
	addStoryLocation(std::move(data), position);
}

void Paint::addStoryWeather(
		WeatherData weather,
		std::optional<QPointF> position) {
	auto data = itemBaseData();
	data.size = std::max(
		int(std::ceil(ItemWeather::PillSize(weather, _imageSize).width())),
		1);
	if (position) {
		data.x = int(position->x());
		data.y = int(position->y());
	}
	addMediaItem(std::make_shared<ItemWeather>(
		std::move(weather),
		std::move(data)));
}

void Paint::chooseWeather() {
	const auto session = Paint::session();
	if (!session) {
		return;
	}
	for (const auto &item : _scene->items(Qt::AscendingOrder)) {
		if (item->isNormalStatus() && item->type() == ItemWeather::Type) {
			_scene->clearSelection();
			item->setSelected(true);
			return;
		}
	}
	const auto done = crl::guard(this, [=](WeatherInfo info) {
		addStoryWeather(WeatherData{
			.emoji = info.emoji,
			.celsius = info.celsius,
		});
	});
	const auto fail = crl::guard(this, [=] {
		_controllers->show->showToast(tr::lng_story_weather_failed(tr::now));
	});
	for (const auto &item : _scene->items(Qt::AscendingOrder)) {
		if (item->isNormalStatus() && item->type() == ItemLocation::Type) {
			const auto &location = static_cast<ItemLocation*>(
				item.get())->location();
			FetchWeather(
				session,
				QPointF(location.lat, location.lon),
				done,
				fail);
			return;
		}
	}
	FetchWeatherForCurrentLocation(session, done, fail);
}

void Paint::choosePhotoFile() {
	const auto callback = [=](FileDialog::OpenResult &&result) {
		if (result.paths.isEmpty() && result.remoteContent.isEmpty()) {
			return;
		}
		readMediaFile(
			result.paths.isEmpty() ? QString() : result.paths.front(),
			result.remoteContent);
	};
	FileDialog::GetOpenPath(
		this,
		tr::lng_choose_image(tr::now),
		(_composeAnimated
			? FileDialog::PhotoVideoFilesFilter()
			: FileDialog::ImagesFilter()),
		crl::guard(this, callback));
}

void Paint::chooseAudioFile() {
	const auto openDiskFile = crl::guard(this, [=] {
		const auto callback = [=](FileDialog::OpenResult &&result) {
			if (result.paths.isEmpty() && result.remoteContent.isEmpty()) {
				return;
			}
			readAudioFile(
				result.paths.isEmpty() ? QString() : result.paths.front(),
				result.remoteContent);
		};
		FileDialog::GetOpenPath(
			this,
			tr::lng_choose_audio(tr::now),
			FileDialog::AudioFilesFilter(),
			crl::guard(this, callback));
	});

	const auto openXogramMusic = crl::guard(this, [=] {
		Xogram::Music::OpenStoryTrackPicker(
			this,
			crl::guard(this, [=](Xogram::Music::StoryPickedTrack picked) {
				if (picked.filePath.isEmpty()) {
					return;
				}
				const auto done = crl::guard(this, [=](AudioTrack &&track) {
					if (!track.empty() && track.duration > 0) {
						if (track.title.isEmpty()
							|| track.title.startsWith(u"yt_"_q)
							|| track.title.startsWith(u"sc_"_q)) {
							track.title = picked.title;
						}
						if (track.performer.isEmpty() && !picked.artist.isEmpty()) {
							track.performer = picked.artist;
						}
						if (track.cover.isNull() && !picked.cover.isNull()) {
							track.cover = picked.cover;
						}
					}
					addAudio(std::move(track));
				});
				crl::async([=] {
					auto track = Storage::ReadPhotoEditorAudio(
						picked.filePath,
						QByteArray());
					crl::on_main([=, track = std::move(track)]() mutable {
						done(std::move(track));
					});
				});
			}));
	});

	const auto holder = lifetime().make_state<base::unique_qptr<Ui::PopupMenu>>();
	*holder = base::make_unique_q<Ui::PopupMenu>(this, st::photoEditorMediaMenu);
	const auto menu = holder->get();
	menu->addAction(
		u"Выбрать из xogram Music…"_q,
		openXogramMusic,
		&st::menuIconSoundOn);
	menu->addAction(
		u"Выбрать аудиофайл с диска…"_q,
		openDiskFile,
		&st::menuIconShowInFolder);
	menu->popup(QCursor::pos());
}

void Paint::readAudioFile(const QString &path, const QByteArray &content) {
	const auto done = crl::guard(this, [=](AudioTrack &&track) {
		addAudio(std::move(track));
	});
	crl::async([=] {
		auto track = Storage::ReadPhotoEditorAudio(path, content);
		crl::on_main([=, track = std::move(track)]() mutable {
			done(std::move(track));
		});
	});
}

void Paint::addAudio(AudioTrack &&track) {
	if (track.empty() || (track.duration <= 0)) {
		_controllers->show->showBox(
			Ui::MakeInformBox(tr::lng_edit_media_invalid_file()));
		return;
	}
	disarmShapeTool();
	_scene->setAudio(std::make_shared<AudioTrack>(std::move(track)));
	_scene->setAudioSelected(true);
}

void Paint::addMedia(Storage::PhotoEditorMedia &&media) {
	const auto &image = media.image;
	if (!media.audio.empty() && _composeSound) {
		addAudio(std::move(media.audio));
		return;
	} else if (!media
		|| !media.audio.empty()
		|| (media.video() && !_composeAnimated)
		|| !Ui::ValidateThumbDimensions(image.width(), image.height())) {
		_controllers->show->showBox(
			Ui::MakeInformBox(tr::lng_edit_media_invalid_file()));
		return;
	} else if (media.video()) {
		addVideoItem(std::move(media));
	} else {
		addImageItem(std::move(media.image));
	}
}

void Paint::addVideoItem(Storage::PhotoEditorMedia &&media) {
	const auto data = mediaItemData(media.image.size());
	auto item = std::make_shared<ItemVideo>(
		std::make_shared<VideoClipSource>(VideoClipSource{
			.path = std::move(media.videoPath),
			.content = std::move(media.videoContent),
			.thumbnail = std::move(media.image),
			.duration = media.videoDuration,
			.hasAudio = media.videoHasAudio && _composeSound,
		}),
		data);
	item->keepInitialState();
	addMediaItem(std::move(item));
}

void Paint::selectVideoObject() {
	for (const auto &item : _scene->items()) {
		if (item->videoClip() && item->isNormalStatus()) {
			_scene->clearSelection();
			item->setSelected(true);
			item->setFocus();
			_view->setFocus();
			return;
		}
	}
}
ItemVideo *Paint::backgroundVideo() const {
	for (const auto &item : _scene->items()) {
		if ((item->type() == ItemVideo::Type) && item->isNormalStatus()) {
			const auto video = static_cast<ItemVideo*>(item.get());
			if (video->isBackground()) {
				return video;
			}
		}
	}
	return nullptr;
}

void Paint::setBackgroundVideoLocked(bool locked) {
	if (const auto video = backgroundVideo()) {
		video->setBackgroundLocked(locked);
		if (!locked) {
			_scene->clearSelection();
			video->setSelected(true);
			video->setFocus();
			_view->setFocus();
		} else {
			_scene->clearSelection();
		}
	}
}

void Paint::addStoryVideoObject(StoryVideoObject &&object) {
	const auto thumbnail = object.thumbnail;
	auto source = std::make_shared<VideoClipSource>(VideoClipSource{
		.path = object.path,
		.content = std::move(object.content),
		.thumbnail = std::move(object.thumbnail),
		.duration = object.duration,
		.hasAudio = object.hasAudio && _composeSound,
		.initialTrim = { .from = object.from, .till = object.till },
		.initialVolume = object.volume,
	});
	auto data = mediaItemData(thumbnail.size());
	data.maxSizeRatio = kImageMaxSizeRatio;
	data.flipped = object.flipped;
	if (object.size <= 0.
		&& !_scene->canvasRect().isEmpty()
		&& (_transform.zoom > 0.)) {
		const auto canvas = _scene->canvasRect();
		const auto aspect = thumbnail.height() / float64(thumbnail.width());
		const auto margin = st::photoEditorItemHandleSize
			/ (_transform.zoom * 2.);
		const auto width = std::min(canvas.width(), canvas.height() / aspect)
			+ 2. * margin * std::max(1. / aspect, 1.);
		data.size = int(width);
		const auto center = canvas.center();
		data.x = center.x();
		data.y = center.y();
	}
	auto item = std::make_shared<ItemVideo>(std::move(source), data);
	item->setBackground(true);
	item->setBackgroundLocked(true);
	_scene->pinToBottom(item.get());
	if (object.size > 0.) {
		auto placement = item->placement();
		placement.position = object.position;
		placement.size = object.size;
		placement.scale = object.scale;
		placement.rotation = object.rotation;
		item->applyPlacement(placement);
	}
	item->keepInitialState();
	addMediaItem(std::move(item));
}

void Paint::addStoryItems(const QJsonArray &items, Fn<QString(int)> file) {
	const auto parsed = ParseSceneItems(items, std::move(file));
	auto data = itemBaseData();
	data.initialZoom = _scene->currentZoom();
	const auto controllersSession = session();
	for (const auto &sticker : parsed.stickers) {
		const auto document = controllersSession
			? controllersSession->data().document(sticker.documentId).get()
			: nullptr;
		if (!document || document->isNull()) {
			resolveStorySticker(sticker);
			continue;
		}
		auto itemData = data;
		auto item = std::make_shared<ItemSticker>(
			document,
			std::move(itemData));
		item->applyPlacement(sticker.placement);
		addMediaItem(std::move(item));
	}
	for (const auto &text : parsed.texts) {
		auto itemData = data;
		auto item = std::make_shared<ItemText>(
			text.text,
			text.color,
			text.fontSize,
			text.style,
			text.typeface,
			text.alignment,
			_imageSize,
			std::move(itemData));
		item->applyPlacement(text.placement);
		addMediaItem(std::move(item));
	}
	for (const auto &shape : parsed.shapes) {
		auto itemData = data;
		auto item = std::make_shared<ItemShape>(
			shape.shape,
			shape.color,
			shape.strokeWidth,
			shape.fill,
			std::move(itemData));
		item->applyPlacement(shape.placement);
		item->setBend(shape.bend);
		addMediaItem(std::move(item));
	}
	for (const auto &image : parsed.images) {
		if (image.file.isEmpty()) {
			continue;
		}
		auto loaded = QImage(image.file);
		loaded.setDevicePixelRatio(image.dpr);
		auto itemData = data;
		auto item = std::make_shared<ItemImage>(
			Ui::PixmapFromImage(std::move(loaded)),
			std::move(itemData));
		item->applyPlacement(image.placement);
		addMediaItem(std::move(item));
	}
	for (const auto &line : parsed.lines) {
		if (line.file.isEmpty()) {
			continue;
		}
		auto loaded = QImage(line.file);
		loaded.setDevicePixelRatio(line.dpr);
		auto item = std::make_shared<ItemLine>(
			Ui::PixmapFromImage(std::move(loaded)));
		item->setPos(line.position);
		item->setZValue(line.z);
		_scene->addItem(std::move(item));
	}
	for (const auto &message : parsed.messages) {
		const auto history = controllersSession
			? controllersSession->data().message(
				PeerId(message.peerBare),
				MsgId(message.msgBare))
			: nullptr;
		if (!history) {
			continue;
		}
		auto source = std::make_shared<MessageSource>(history);
		auto renderer = std::make_unique<MessageRenderer>(source);
		renderer->setDark(message.dark);
		auto placement = message.placement;
		auto itemData = data;
		if (placement.size <= 0.) {
			itemData = messageItemData(renderer->size());
			itemData.initialZoom = data.initialZoom;
			placement.size = itemData.size;
		}
		if (placement.aspectRatio <= 0.) {
			const auto bubble = renderer->size();
			placement.aspectRatio = bubble.isEmpty()
				? 1.
				: (bubble.height() / float64(bubble.width()));
		}
		auto item = std::make_shared<ItemMessage>(
			std::move(source),
			std::move(renderer),
			std::move(itemData),
			message.dark,
			MessageVideoOptions{
				.play = _composeAnimated,
				.sound = _composeSound,
			});
		item->setEditCallback(crl::guard(this, [=](
				not_null<ItemMessage*> item) {
			const auto &link = item->source()->link();
			chooseLink(link ? link->url : QString(), item);
		}));
		item->applyPlacement(placement);
		addMediaItem(std::move(item));
	}
	for (const auto &video : parsed.videos) {
		if (video.file.isEmpty()) {
			continue;
		}
		const auto thumbnail = Media::Video::ExtractFrame(
			video.file,
			QByteArray(),
			0,
			QSize(kRoundVideoThumbnailSide, kRoundVideoThumbnailSide));
		auto itemData = mediaItemData(thumbnail.size());
		itemData.initialZoom = data.initialZoom;
		itemData.maxSizeRatio = kImageMaxSizeRatio;
		auto item = std::make_shared<ItemVideo>(
			std::make_shared<VideoClipSource>(VideoClipSource{
				.path = video.file,
				.thumbnail = std::move(thumbnail),
				.duration = video.duration,
				.hasAudio = video.hasAudio && _composeSound,
				.initialTrim = { .from = video.from, .till = video.till },
				.initialVolume = video.volume,
				.round = video.round,
			}),
			std::move(itemData));
		item->setBackground(video.background);
		item->setBackgroundLocked(video.backgroundLocked);
		item->applyPlacement(video.placement);
		item->keepInitialState();
		addMediaItem(std::move(item));
	}
	for (const auto &link : parsed.links) {
		auto itemData = data;
		itemData.size = std::max(
			int(std::ceil(ItemLink::MakePill(link.preview, _imageSize)
				.size().width())),
			1);
		auto item = std::make_shared<ItemLink>(
			link.preview,
			std::move(itemData));
		item->setStyle(link.style);
		item->setEditCallback(crl::guard(this, [=](not_null<ItemLink*> item) {
			chooseLink(item->link().url, item);
		}));
		auto placement = link.placement;
		placement.aspectRatio = item->placement().aspectRatio;
		item->applyPlacement(placement);
		addMediaItem(std::move(item));
	}
	const auto controller = _controllers->stickersPanelController.get();
	if (!parsed.reactions.empty() && controller) {
		for (const auto &reaction : parsed.reactions) {
			if (reaction.reaction.empty()) {
				continue;
			}
			auto itemData = data;
			itemData.size = std::min(itemData.size, _imageSize.width() / 3);
			auto item = std::make_shared<ItemReaction>(
				&controller->session(),
				reaction.reaction,
				reaction.dark,
				std::move(itemData));
			item->applyPlacement(reaction.placement);
			addMediaItem(std::move(item));
		}
	}
	for (const auto &location : parsed.locations) {
		auto itemData = data;
		itemData.size = std::max(
			int(std::ceil(ItemLocation::MakePill(
				location.location,
				_imageSize).size().width())),
			1);
		auto item = std::make_shared<ItemLocation>(
			location.location,
			std::move(itemData));
		item->setStyle(location.style);
		item->setEditCallback(crl::guard(this, [=](
				not_null<ItemLocation*> item) {
			chooseLocation(item.get());
		}));
		item->applyPlacement(location.placement);
		addMediaItem(std::move(item));
	}
	for (const auto &weather : parsed.weather) {
		auto itemData = data;
		itemData.size = std::max(
			int(std::ceil(ItemWeather::PillSize(weather.weather, _imageSize)
				.width())),
			1);
		auto item = std::make_shared<ItemWeather>(
			weather.weather,
			std::move(itemData));
		item->applyPlacement(weather.placement);
		addMediaItem(std::move(item));
	}
	_scene->clearSelection();
	*_scene->lastZ() = std::max(*_scene->lastZ(), parsed.maxZ() + 1.);
}

void Paint::resolveStorySticker(const SceneItemSticker &sticker) {
	const auto session = this->session();
	if (!session || (!sticker.setId && sticker.setShortName.isEmpty())) {
		return;
	}
	const auto set = sticker.setId
		? MTP_inputStickerSetID(
			MTP_long(sticker.setId),
			MTP_long(sticker.setAccessHash))
		: MTP_inputStickerSetShortName(MTP_string(sticker.setShortName));
	session->api().request(MTPmessages_GetStickerSet(
		set,
		MTP_int(0)
	)).done(crl::guard(this, [=](const MTPmessages_StickerSet &result) {
		result.match([&](const MTPDmessages_stickerSet &data) {
			session->data().stickers().feedSetFull(data);
		}, [&](const MTPDmessages_stickerSetNotModified &) {
			LOG(("API Error: "
				"Unexpected messages.stickerSetNotModified for a draft."));
		});
		addResolvedStorySticker(sticker);
	})).send();
}

void Paint::addResolvedStorySticker(const SceneItemSticker &sticker) {
	const auto session = this->session();
	const auto document = session
		? session->data().document(sticker.documentId).get()
		: nullptr;
	if (!document || document->isNull()) {
		return;
	}
	const auto pristine = !sceneChanged();
	auto data = itemBaseData();
	auto item = std::make_shared<ItemSticker>(
		document,
		std::move(data));
	item->applyPlacement(sticker.placement);
	addMediaItem(std::move(item));
	if (pristine) {
		keepResult();
		resetSceneBaseline();
	}
}

void Paint::addStoryAudio(AudioTrack track, bool selected) {
	if (track.empty() || (track.duration <= 0)) {
		return;
	}
	_scene->setAudio(std::make_shared<AudioTrack>(std::move(track)));
	_scene->setAudioSelected(selected);
}

void Paint::addRoundVideo(QByteArray content, crl::time duration) {
	if (content.isEmpty()) {
		return;
	}
	const auto thumbnail = Media::Video::ExtractFrame(
		QString(),
		content,
		0,
		QSize(kRoundVideoThumbnailSide, kRoundVideoThumbnailSide));
	const auto scene = _scene->sceneRect().size();
	const auto density = scene.width() / kAndroidDpPerWidth;
	const auto side = int(std::floor(scene.width() * kRoundVideoSideRatio));
	auto data = itemBaseData();
	data.size = side;
	data.x = int(scene.width() - side / 2. - kRoundVideoRight * density);
	data.y = int(kRoundVideoTop * density + side / 2.);
	data.contentMargins = false;
	addMediaItem(std::make_shared<ItemVideo>(
		std::make_shared<VideoClipSource>(VideoClipSource{
			.content = std::move(content),
			.thumbnail = thumbnail,
			.duration = duration,
			.hasAudio = true,
			.round = true,
		}),
		std::move(data)));
}

void Paint::addImageItem(QImage &&image) {
	const auto maxSide = std::max(_imageSize.width(), _imageSize.height());
	if (image.width() > maxSide || image.height() > maxSide) {
		image = image.scaled(
			maxSide,
			maxSide,
			Qt::KeepAspectRatio,
			Qt::SmoothTransformation);
	}
	auto data = mediaItemData(image.size());
	data.maxSizeRatio = kImageMaxSizeRatio;
	addMediaItem(std::make_shared<ItemImage>(
		Ui::PixmapFromImage(std::move(image)),
		data));
}

void Paint::addMediaItem(std::shared_ptr<ItemBase> item) {
	disarmShapeTool();
	_scene->addItem(item);
	_scene->clearSelection();
	if (!item->isBackgroundLocked()) {
		item->setSelected(true);
		item->setFocus();
	}
	_view->setFocus();
}

void Paint::setCanvasBackground(
		const Media::Encode::CanvasBackground &background) {
	_background = background;
}

void Paint::setCropRect(QRectF crop) {
	_cropRect = crop;
}

void Paint::paintCanvas(QPainter &p) const {
	const auto image = QRectF(Rect(_imageSize));
	if (_view->geometry().isEmpty()
		|| !_background.valid()
		|| image.contains(_canvas)) {
		return;
	}
	const auto transform = _view->viewportTransform();
	const auto imageDisplay = transform.mapRect(image).toRect();
	const auto cropDisplay = transform.mapRect(_cropRect).toAlignedRect();
	p.save();
	p.translate(pos());
	p.setClipRegion(
		QRegion(rect()) - QRegion(imageDisplay),
		Qt::IntersectClip);
	Media::Encode::PaintCanvasBackground(p, cropDisplay, _background);
	p.restore();
}

void Paint::paintImage(QPainter &p, const QPixmap &image) const {
	if (_view->geometry().isEmpty()) {
		return;
	}
	p.save();
	p.setClipRect(geometry(), Qt::IntersectClip);
	p.translate(pos());
	p.setTransform(_view->viewportTransform(), true);
	p.drawPixmap(Rect(_imageSize), image);
	p.restore();
}

void Paint::resetView() {
	_zoomAnimation.stop();
	_zoomTarget = kFitCanvasZoom;
	if (_transform.userZoom == kFitCanvasZoom
		&& !_viewAngle
		&& !_viewMirror
		&& !_viewMoved) {
		return;
	}
	_transform.userZoom = kFitCanvasZoom;
	_viewAngle = 0.;
	_viewMirror = false;
	_viewMoved = false;
	updateViewGeometry();
	applyViewTransform();
	_view->centerOn(rect::center(_canvas));
	if (const auto parent = parentWidget()) {
		parent->update(geometry());
	}
}

ItemBase::Data Paint::itemBaseData() const {
	const auto s = _scene->sceneRect().toRect().size();
	const auto size = std::min(s.width(), s.height()) / 2;
	const auto center = rect::center(_scene->canvasRect().toRect());
	return ItemBase::Data{
		.initialZoom = _transform.zoom,
		.zPtr = _scene->lastZ(),
		.size = size,
		.x = center.x(),
		.y = center.y(),
		.flipped = _transform.flipped,
		.rotation = -_transform.angle,
		.imageSize = _imageSize,
	};
}

ItemBase::Data Paint::messageItemData(QSize bubbleSize) const {
	auto result = itemBaseData();
	if (bubbleSize.isEmpty()) {
		return result;
	}
	const auto scene = _scene->sceneRect().size();
	const auto scale = scene.width()
		/ float64(st::photoEditorMessageReferenceWidth);
	const auto width = bubbleSize.width() * scale;
	const auto height = bubbleSize.height() * scale;
	const auto fit = std::min({
		1.,
		scene.width() * kMessageMaxWidthRatio / width,
		scene.height() * kMessageMaxHeightRatio / height,
	});
	result.size = std::max(int(std::ceil(width * fit)), 1);
	return result;
}

ItemBase::Data Paint::mediaItemData(QSize mediaSize) const {
	auto result = itemBaseData();
	if (mediaSize.isEmpty()) {
		return result;
	}
	const auto scene = _scene->sceneRect().size();
	const auto aspect = mediaSize.width() / float64(mediaSize.height());
	const auto width = (aspect > 1.)
		? std::floor(scene.width() * kMediaSizeRatio)
		: std::floor(scene.height() * kMediaSizeRatio) * aspect;
	result.size = int(std::min({
		width,
		scene.width(),
		scene.height() * aspect,
	}));
	return result;
}

void Paint::applyViewTransform() {
	auto transform = QTransform()
		.scale(
			_transform.ratioW * _transform.userZoom,
			_transform.ratioH * _transform.userZoom)
		.rotate(_transform.angle);
	if (_viewMirror) {
		transform *= QTransform::fromScale(-1., 1.);
	}
	if (_viewAngle) {
		transform *= QTransform().rotate(_viewAngle);
	}
	_view->setTransform(transform);
	_transform.zoom = _transform.fitZoom * _transform.userZoom;
	_scene->updateZoom(_transform.zoom);
	xogramUpdateSceneRect();
}

bool Paint::eventFilter(QObject *obj, QEvent *e) {
	if (xogramKey(obj, e)) {
		return true;
	}
	if (obj != _viewport) {
		return RpWidget::eventFilter(obj, e);
	}
	const auto view = _view.get();
	if (!view || !_viewport) {
		return true;
	}
	if (xogramHoldMouse(e)) {
		return true;
	}
	if (e->type() == QEvent::Wheel) {
		const auto wheel = static_cast<QWheelEvent*>(e);
		const auto raw = wheel->angleDelta();
		const auto delta = raw.y() ? raw.y() : raw.x();
		if (!delta) {
			return true;
		}

		if (_fixedCrop) {
			zoomSceneItems(
				delta,
				wheel->modifiers().testFlag(Qt::ShiftModifier));
			return true;
		}
		const auto step = delta / float64(QWheelEvent::DefaultDeltasPerStep);
		if (wheel->modifiers().testFlag(Qt::ControlModifier)) {
			zoomCanvas(
				std::pow(kCanvasZoomStep, step),
				wheel->position().toPoint(),
				false);
		}
		return true;
	} else if (e->type() == QEvent::NativeGesture) {
		const auto gesture = static_cast<QNativeGestureEvent*>(e);
		if (gesture->gestureType() == Qt::RotateNativeGesture
			&& !_fixedCrop) {
			xogramSetView(_viewAngle + gesture->value(), _viewMirror);
			return true;
		}
		if (gesture->gestureType() != Qt::ZoomNativeGesture) {
			return RpWidget::eventFilter(obj, e);
		}
		const auto factor = 1. + gesture->value();
		if (_fixedCrop) {
			zoomSceneItemsByFactor(factor);
		} else {
			zoomCanvas(factor, gesture->pos(), true);
		}
		return true;
	} else if (e->type() == QEvent::MouseButtonPress) {
		const auto mouse = static_cast<QMouseEvent*>(e);
		if (mouse->button() == Qt::MiddleButton) {
			_pan = {
				.active = true, // xogram: the canvas moves at any zoom
				.point = mouse->pos(),
			};
			if (!_fixedCrop) {
				xogramMoved(); // shifts _pan.point with the geometry
			}
			if (_pan.active) {
				_viewport->setCursor(Qt::ClosedHandCursor);
			}
			return true;
		}
	} else if (e->type() == QEvent::MouseMove) {
		const auto mouse = static_cast<QMouseEvent*>(e);
		if (_pan.active) {
			const auto point = mouse->pos();
			const auto delta = point - _pan.point;
			_pan.point = point;

			if (_fixedCrop) {
				panSceneItems(mapWidgetDeltaToScene(delta));
			} else {
				view->horizontalScrollBar()->setValue(
					view->horizontalScrollBar()->value() - delta.x());
				view->verticalScrollBar()->setValue(
					view->verticalScrollBar()->value() - delta.y());
				if (const auto parent = parentWidget()) {
					parent->update(geometry());
				}
			}
			return true;
		}
	} else if (e->type() == QEvent::MouseButtonRelease) {
		const auto mouse = static_cast<QMouseEvent*>(e);
		if (mouse->button() == Qt::MiddleButton) {
			if (_pan.active) {
				_viewport->unsetCursor();
			}
			_pan.active = false;
			return true;
		}
	}
	return RpWidget::eventFilter(obj, e);
}

// xogram: canvas navigation and the editor keys.

namespace {

[[nodiscard]] float64 NormalizeAngle(float64 angle) {
	angle = std::fmod(angle, 360.);
	if (angle > 180.) {
		angle -= 360.;
	} else if (angle <= -180.) {
		angle += 360.;
	}
	return (std::abs(angle) < 0.01) ? 0. : angle;
}

[[nodiscard]] float64 PointAngle(QPointF point) {
	return std::atan2(point.y(), point.x()) * 180. / M_PI;
}

[[nodiscard]] const QCursor &RotateCursor() {
	static const auto result = [] {
		const auto ratio = style::DevicePixelRatio();
		const auto size = 24;
		auto image = QImage(
			QSize(size, size) * ratio,
			QImage::Format_ARGB32_Premultiplied);
		image.setDevicePixelRatio(ratio);
		image.fill(Qt::transparent);
		auto p = QPainter(&image);
		p.setRenderHint(QPainter::Antialiasing);
		const auto draw = [&](QColor color, float64 width) {
			auto pen = QPen(color, width);
			pen.setCapStyle(Qt::RoundCap);
			p.setPen(pen);
			p.setBrush(Qt::NoBrush);
			const auto rect = QRectF(5, 5, 14, 14);
			p.drawArc(rect, 30 * 16, 280 * 16);
			// The arrow head at the start of the arc.
			const auto tip = QPointF(18.1, 8.5);
			p.drawLine(tip, tip + QPointF(-4.5, -0.6));
			p.drawLine(tip, tip + QPointF(0.4, -4.4));
		};
		draw(QColor(255, 255, 255), 4.);
		draw(QColor(0, 0, 0), 1.8);
		p.end();
		return QCursor(QPixmap::fromImage(image), size / 2, size / 2);
	}();
	return result;
}

[[nodiscard]] const QCursor &ZoomCursor() {
	static const auto result = [] {
		const auto ratio = style::DevicePixelRatio();
		const auto size = 24;
		auto image = QImage(
			QSize(size, size) * ratio,
			QImage::Format_ARGB32_Premultiplied);
		image.setDevicePixelRatio(ratio);
		image.fill(Qt::transparent);
		auto p = QPainter(&image);
		p.setRenderHint(QPainter::Antialiasing);
		const auto draw = [&](QColor color, float64 width) {
			auto pen = QPen(color, width);
			pen.setCapStyle(Qt::RoundCap);
			p.setPen(pen);
			p.setBrush(Qt::NoBrush);
			p.drawEllipse(QRectF(3, 3, 12, 12));
			p.drawLine(QPointF(13.5, 13.5), QPointF(20, 20));
			p.drawLine(QPointF(6.5, 9), QPointF(11.5, 9));
			p.drawLine(QPointF(9, 6.5), QPointF(9, 11.5));
		};
		draw(QColor(255, 255, 255), 4.);
		draw(QColor(0, 0, 0), 1.8);
		p.end();
		return QCursor(QPixmap::fromImage(image), 9, 9);
	}();
	return result;
}

} // namespace

void Paint::xogramInit() {
	if (_fixedCrop) {
		return; // the avatar / sticker crop: items move, not the canvas
	}
	qApp->installEventFilter(this);
	Xogram::EditorExt::SetEditorHintHandler(crl::guard(this, [=](
			QString text) {
		xogramHint(text);
	}));
	Xogram::EditorExt::SetEditorActionHandler(crl::guard(this, [=](
			Xogram::EditorExt::EditorAction action) {
		xogramAction(action);
	}));
	_hintTimer.setCallback([=] {
		if (_hint) {
			_hint->hide();
		}
	});
}

bool Paint::xogramFree() const {
	return std::abs(_transform.userZoom - kFitCanvasZoom) > kZoomEpsilon
		|| _viewAngle
		|| _viewMoved;
}

QPoint Paint::xogramPivot() const {
	return _canvasGeometry.center();
}

QPointF Paint::xogramSceneAt(QPoint parentPoint) const {
	return _view->mapToScene(mapFromParent(parentPoint));
}

void Paint::xogramKeep(QPointF scenePoint, QPoint parentPoint) {
	const auto now = _view->viewportTransform().map(scenePoint);
	const auto want = QPointF(mapFromParent(parentPoint));
	const auto delta = (now - want).toPoint();
	if (delta.isNull()) {
		return;
	}
	const auto h = _view->horizontalScrollBar();
	const auto v = _view->verticalScrollBar();
	h->setValue(h->value() + delta.x());
	v->setValue(v->value() + delta.y());
}

void Paint::xogramUpdateSceneRect() {
	const auto canvas = _scene->sceneRect();
	auto target = canvas;
	if (xogramFree() && !_fixedCrop) {
		// Room around the canvas, so it moves anywhere in the window.
		const auto scale = std::max(_transform.zoom, 0.01);
		const auto margin = std::max(
			_outerGeometry.width(),
			_outerGeometry.height()) / scale;
		target = canvas.marginsAdded({ margin, margin, margin, margin });
	}
	if (_view->sceneRect() != target) {
		_view->setSceneRect(target);
	}
}

void Paint::xogramMoved() {
	if (_viewMoved || _fixedCrop) {
		return;
	}
	const auto pivot = xogramPivot();
	const auto scenePoint = xogramSceneAt(pivot);
	_viewMoved = true;
	updateViewGeometry();
	applyViewTransform();
	xogramKeep(scenePoint, pivot);
}

void Paint::xogramSetView(float64 angle, bool mirror) {
	if (_fixedCrop || _canvasGeometry.isEmpty()) {
		return;
	}
	angle = NormalizeAngle(angle);
	if (angle == _viewAngle && mirror == _viewMirror) {
		return;
	}
	const auto pivot = xogramPivot();
	const auto scenePoint = xogramSceneAt(pivot);
	_viewAngle = angle;
	_viewMirror = mirror;
	if (!_viewAngle && !_viewMoved
		&& std::abs(_transform.userZoom - kFitCanvasZoom) < kZoomEpsilon) {
		// Straight again at the fit: the canvas goes back in place.
		updateViewGeometry();
		applyViewTransform();
		_view->centerOn(rect::center(_scene->sceneRect()));
	} else {
		updateViewGeometry();
		applyViewTransform();
		xogramKeep(scenePoint, pivot);
	}
	if (const auto parent = parentWidget()) {
		parent->update();
	}
	xogramViewHint();
}

void Paint::xogramFit() {
	if (_fixedCrop || _canvasGeometry.isEmpty()) {
		return;
	}
	_zoomAnimation.stop();
	auto zoom = kFitCanvasZoom;
	if (_viewAngle) {
		// The turned canvas fits in the window.
		const auto radians = _viewAngle * M_PI / 180.;
		const auto c = std::abs(std::cos(radians));
		const auto s = std::abs(std::sin(radians));
		const auto w = float64(_canvasGeometry.width());
		const auto h = float64(_canvasGeometry.height());
		const auto bw = w * c + h * s;
		const auto bh = w * s + h * c;
		zoom = std::min({
			kFitCanvasZoom,
			_outerGeometry.width() * 0.96 / std::max(bw, 1.),
			_outerGeometry.height() * 0.96 / std::max(bh, 1.),
		});
	}
	_zoomTarget = zoom;
	_transform.userZoom = zoom;
	_viewMoved = false;
	updateViewGeometry();
	applyViewTransform();
	const auto center = rect::center(_scene->sceneRect());
	_view->centerOn(center);
	if (xogramFree()) {
		xogramKeep(center, xogramPivot());
	}
	if (const auto parent = parentWidget()) {
		parent->update();
	}
	xogramViewHint();
}

bool Paint::xogramKeysAllowed() const {
	if (!isVisible()
		|| _fixedCrop
		|| testAttribute(Qt::WA_TransparentForMouseEvents)
		|| _textEditing.current()) {
		return false;
	}
	const auto active = window();
	if (!active || !active->isActiveWindow()) {
		return false;
	}
	if (const auto focus = QApplication::focusWidget()) {
		if (focus->window() != active
			|| focus->inherits("QTextEdit")
			|| focus->inherits("QPlainTextEdit")
			|| focus->inherits("QLineEdit")
			|| focus->inherits("QAbstractSpinBox")) {
			return false;
		}
		for (auto w = focus; w; w = w->parentWidget()) {
			if (dynamic_cast<Ui::BoxContent*>(w)) {
				return false; // a box over the editor has the keys
			}
		}
	}
	return true;
}

bool Paint::xogramKey(QObject *obj, QEvent *e) {
	using namespace Xogram::EditorExt;
	const auto type = e->type();
	if (type == QEvent::WindowDeactivate || type == QEvent::FocusOut) {
		if (_hold && obj == window()) {
			xogramSetHold(std::nullopt);
		}
		return false;
	}
	if (type != QEvent::KeyPress
		&& type != QEvent::KeyRelease
		&& type != QEvent::ShortcutOverride) {
		return false;
	}
	const auto key = static_cast<QKeyEvent*>(e);
	if (type == QEvent::KeyRelease) {
		if (_hold && !key->isAutoRepeat() && EditorReleases(*_hold, key)) {
			xogramSetHold(std::nullopt);
			return true;
		}
		return false;
	}
	if (!xogramKeysAllowed()) {
		return false;
	}
	const auto action = EditorActionFor(key);
	if (!action) {
		return false;
	}
	e->accept();
	if (type == QEvent::ShortcutOverride) {
		return true;
	}
	using A = EditorAction;
	const auto repeats = (*action == A::BrushSmaller)
		|| (*action == A::BrushBigger)
		|| (*action == A::ZoomIn)
		|| (*action == A::ZoomOut)
		|| (*action == A::RotateLeft)
		|| (*action == A::RotateRight);
	if (key->isAutoRepeat() && !repeats) {
		return true; // a held key, or a toggle that shouldn't flicker
	}
	xogramAction(*action);
	return true;
}

void Paint::xogramAction(Xogram::EditorExt::EditorAction action) {
	using namespace Xogram::EditorExt;
	using A = EditorAction;
	const auto &picker = CurrentPickerCommands();
	const auto tool = [&](Brush::Tool tool, const QString &name) {
		if (picker.tool) {
			picker.tool(tool);
			xogramHint(name);
		}
	};
	const auto canvasTool = [&](CanvasTool tool, const QString &name) {
		SetCanvasTool(tool);
		xogramHint(name);
	};
	const auto zoomBy = [&](float64 factor) {
		zoomCanvas(factor, mapFromParent(xogramPivot()), true);
	};
	switch (action) {
	case A::Pen: tool(Brush::Tool::Pen, u"Pen"_q); break;
	case A::Arrow: tool(Brush::Tool::Arrow, u"Arrow"_q); break;
	case A::Marker: tool(Brush::Tool::Marker, u"Marker"_q); break;
	case A::Blur: tool(Brush::Tool::Blur, u"Blur"_q); break;
	case A::Eraser: tool(Brush::Tool::Eraser, u"Eraser"_q); break;
	case A::Fill: canvasTool(CanvasTool::Fill, u"Fill"_q); break;
	case A::Select:
		canvasTool(CanvasTool::Select, u"Select and transform"_q);
		break;
	case A::Lasso: canvasTool(CanvasTool::Lasso, u"Lasso"_q); break;
	case A::Gradient: canvasTool(CanvasTool::Gradient, u"Gradient"_q); break;
	case A::Text: createTextItem(); break;
	case A::BrushSmaller:
	case A::BrushBigger:
		if (picker.size) {
			picker.size((action == A::BrushBigger) ? 1 : -1);
		}
		break;
	case A::Hand:
	case A::Rotate:
	case A::Zoom: xogramSetHold(action); break;
	case A::ZoomIn: zoomBy(1.25); break;
	case A::ZoomOut: zoomBy(0.8); break;
	case A::ZoomFit: xogramFit(); break;
	case A::ZoomActual: {
		const auto current = _zoomAnimation.animating()
			? _zoomTarget
			: _transform.userZoom;
		const auto target = 1. / std::max(_transform.fitZoom, 0.001);
		zoomBy(target / current);
	} break;
	case A::RotateLeft: xogramSetView(_viewAngle - 15., _viewMirror); break;
	case A::RotateRight: xogramSetView(_viewAngle + 15., _viewMirror); break;
	case A::RotateReset: xogramSetView(0., _viewMirror); break;
	case A::Mirror: xogramSetView(_viewAngle, !_viewMirror); break;
	case A::Stabilizer: {
		using Mode = StrokeSettings::Stabilizer;
		static auto last = Mode::Smooth;
		auto &stroke = CurrentStroke();
		if (stroke.stabilizer != Mode::Off) {
			last = stroke.stabilizer;
			stroke.stabilizer = Mode::Off;
		} else {
			stroke.stabilizer = last;
		}
		SaveToolSettings();
		NotifyStrokeChanged();
		xogramHint((stroke.stabilizer == Mode::Off)
			? u"Stabilizer off"_q
			: (stroke.stabilizer == Mode::Rope)
			? u"Stabilizer: rope"_q
			: u"Stabilizer: smooth"_q);
	} break;
	case A::Symmetry: {
		using Mode = StrokeSettings::Symmetry;
		static auto last = Mode::Vertical;
		auto &stroke = CurrentStroke();
		if (stroke.symmetry != Mode::Off) {
			last = stroke.symmetry;
			stroke.symmetry = Mode::Off;
		} else {
			stroke.symmetry = last;
		}
		SaveToolSettings();
		NotifyStrokeChanged();
		xogramHint((stroke.symmetry == Mode::Off)
			? u"Symmetry off"_q
			: u"Symmetry on"_q);
	} break;
	case A::Grid: {
		using Style = GridSettings::Style;
		static auto last = Style::Lines;
		auto &grid = CurrentGrid();
		if (grid.style != Style::Off) {
			last = grid.style;
			grid.style = Style::Off;
		} else {
			grid.style = last;
		}
		SaveToolSettings();
		NotifyGridChanged();
		xogramHint((grid.style == Style::Off)
			? u"Grid off"_q
			: u"Grid on"_q);
	} break;
	case A::Studio:
		if (picker.studio) {
			picker.studio();
		}
		break;
	case A::NewLayer:
		if (AddLayer(_scene.get())) {
			xogramHint(u"New layer"_q);
		}
		break;
	case A::Count: break;
	}
}

void Paint::xogramSetHold(
		std::optional<Xogram::EditorExt::EditorAction> hold) {
	using A = Xogram::EditorExt::EditorAction;
	if (!_viewport || _hold == hold) {
		return;
	}
	if (hold) {
		if (!_holdCursorSaved) {
			_holdCursor = _viewport->testAttribute(Qt::WA_SetCursor)
				? std::make_optional(_viewport->cursor())
				: std::nullopt;
			_holdCursorSaved = true;
		}
		_hold = hold;
		if (!_holdDrag.active) {
			_viewport->setCursor((*hold == A::Rotate)
				? RotateCursor()
				: (*hold == A::Zoom)
				? ZoomCursor()
				: QCursor(Qt::OpenHandCursor));
		}
	} else {
		_hold = std::nullopt;
		if (!_holdDrag.active && _holdCursorSaved) {
			if (_holdCursor) {
				_viewport->setCursor(*_holdCursor);
			} else {
				_viewport->unsetCursor();
			}
			_holdCursorSaved = false;
		}
	}
}

bool Paint::xogramHoldMouse(QEvent *e) {
	using A = Xogram::EditorExt::EditorAction;
	const auto type = e->type();
	if (type != QEvent::MouseButtonPress
		&& type != QEvent::MouseMove
		&& type != QEvent::MouseButtonRelease
		&& type != QEvent::MouseButtonDblClick) {
		return false;
	}
	const auto mouse = static_cast<QMouseEvent*>(e);
	if (!_holdDrag.active) {
		if (!_hold
			|| (type != QEvent::MouseButtonPress
				&& type != QEvent::MouseButtonDblClick)
			|| mouse->button() != Qt::LeftButton) {
			return _hold.has_value() && (type != QEvent::MouseMove);
		}
		_holdDrag = {
			.active = true,
			.last = mouse->pos(),
			.press = mouse->pos(),
			.startAngle = _viewAngle,
		};
		if (*_hold == A::Hand) {
			xogramMoved(); // shifts the points with the geometry
			_viewport->setCursor(Qt::ClosedHandCursor);
		}
		_holdDrag.pressAngle = PointAngle(
			QPointF(_holdDrag.press - mapFromParent(xogramPivot())));
		_holdDrag.startAngle = _viewAngle;
		return true;
	}
	const auto hold = _hold.value_or(A::Hand);
	if (type == QEvent::MouseMove) {
		const auto point = mouse->pos();
		const auto delta = point - _holdDrag.last;
		_holdDrag.last = point;
		if (hold == A::Rotate) {
			const auto now = PointAngle(
				QPointF(point - mapFromParent(xogramPivot())));
			auto angle = _holdDrag.startAngle + (now - _holdDrag.pressAngle);
			if (mouse->modifiers() & Qt::ShiftModifier) {
				angle = std::round(angle / 15.) * 15.;
			} else if (std::abs(NormalizeAngle(angle)) < 3.) {
				angle = 0.;
			}
			xogramSetView(angle, _viewMirror);
		} else if (hold == A::Zoom) {
			const auto factor = std::pow(1.01, delta.x() - delta.y());
			zoomCanvas(factor, _holdDrag.press, false);
		} else {
			const auto h = _view->horizontalScrollBar();
			const auto v = _view->verticalScrollBar();
			h->setValue(h->value() - delta.x());
			v->setValue(v->value() - delta.y());
			if (const auto parent = parentWidget()) {
				parent->update();
			}
		}
		return true;
	} else if (type == QEvent::MouseButtonRelease
		&& mouse->button() == Qt::LeftButton) {
		_holdDrag.active = false;
		if (_hold) {
			const auto still = *_hold;
			_hold = std::nullopt;
			xogramSetHold(still); // the open hand again
		} else if (_holdCursorSaved) {
			if (_holdCursor) {
				_viewport->setCursor(*_holdCursor);
			} else {
				_viewport->unsetCursor();
			}
			_holdCursorSaved = false;
		}
		return true;
	}
	return true;
}

void Paint::xogramViewHint() {
	if (_fixedCrop) {
		return;
	}
	auto parts = QStringList();
	parts.push_back(QString::number(
		int(std::round(_transform.zoom * 100.))) + '%');
	if (_viewAngle) {
		parts.push_back(QString::number(int(std::round(_viewAngle)))
			+ QChar(0x00B0));
	}
	if (_viewMirror) {
		parts.push_back(u"mirrored"_q);
	}
	xogramHint(parts.join(u"  ·  "_q));
}

void Paint::xogramHint(const QString &text) {
	const auto parent = parentWidget();
	if (!parent) {
		return;
	}
	if (!_hint) {
		_hint = base::make_unique_q<Ui::RpWidget>(parent);
		_hint->setAttribute(Qt::WA_TransparentForMouseEvents);
		_hint->paintRequest() | rpl::on_next([=] {
			auto p = QPainter(_hint.get());
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0, 0, 0, 170));
			const auto r = _hint->rect();
			p.drawRoundedRect(r, r.height() / 2., r.height() / 2.);
			p.setPen(QColor(255, 255, 255));
			p.setFont(st::normalFont);
			p.drawText(r, Qt::AlignCenter, _hintText);
		}, _hint->lifetime());
	}
	_hintText = text;
	const auto &font = st::normalFont;
	const auto padding = font->height;
	const auto size = QSize(
		font->width(text) + padding * 2,
		font->height + padding);
	const auto area = _outerGeometry.isEmpty()
		? parent->rect()
		: _outerGeometry;
	_hint->setGeometry(QRect(
		QPoint(
			area.x() + (area.width() - size.width()) / 2,
			area.y() + padding),
		size));
	_hint->show();
	_hint->raise();
	_hint->update();
	_hintTimer.callOnce(1200);
}

} // namespace Editor
