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
#include "ui/layers/box_content.h"
#include "styles/style_basic.h"

#include "base/platform/base_platform_haptic.h"
#include "core/file_utilities.h"
#include "core/mime_type.h"
#include "editor/controllers/controllers.h"
#include "editor/scene/scene_item_canvas.h"
#include "editor/scene/scene_item_image.h"
#include "editor/scene/scene_item_shape.h"
#include "editor/scene/scene_item_sticker.h"
#include "editor/scene/scene_item_text.h"
#include "editor/scene/scene_item_video.h"
#include "editor/scene/scene.h"
#include "lang/lang_keys.h"
#include "lottie/lottie_single_player.h"
#include "platform/platform_file_utilities.h"
#include "storage/storage_media_prepare.h"
#include "ui/boxes/confirm_box.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/rect.h"
#include "ui/ui_utility.h"

#include <QGraphicsView>
#include <QtWidgets/QApplication>
#include <QNativeGestureEvent>
#include <QScrollBar>
#include <QWheelEvent>
#include <QtCore/QMimeData>

namespace Editor {
namespace {

constexpr auto kMaxBrush = 25.;
constexpr auto kMinBrush = 1.;
constexpr auto kShapeSizeRatio = 2. / 5.;
constexpr auto kMediaSizeRatio = 1. / 2.;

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
, _composeAnimated(data.composeAnimated) {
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

	if (controllers->stickersPanelController) {
		using ShowRequest = StickersPanelController::ShowRequest;

		controllers->stickersPanelController->setShowRequestChanges(
			rpl::merge(
				controllers->stickersPanelController->stickerChosen(
				) | rpl::map_to(ShowRequest::HideAnimated),
				controllers->stickersPanelController->photoRequests(
				) | rpl::map_to(ShowRequest::HideAnimated)));

		controllers->stickersPanelController->stickerChosen(
		) | rpl::on_next([=](not_null<DocumentData*> document) {
			addMediaItem(std::make_shared<ItemSticker>(
				document,
				itemBaseData()));
		}, lifetime());

		controllers->stickersPanelController->photoRequests(
		) | rpl::on_next([=] {
			choosePhotoFile();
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
	const auto center = rect::center(_scene->sceneRect());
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
	if (_imageGeometry.isEmpty()) {
		return;
	}
	const auto target = xogramFree() ? _outerGeometry : _imageGeometry;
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

void Paint::applyTransform(QRect geometry, int angle, bool flipped) {
	if (geometry.isEmpty()) {
		return;
	}
	_imageGeometry = geometry;
	_outerGeometry = parentWidget() ? parentWidget()->rect() : geometry;

	const auto center = (_transform.fitZoom <= 0.)
		|| _view->viewport()->rect().isEmpty()
		? rect::center(_scene->sceneRect())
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
	return _scene->items().empty()
		? nullptr
		: _scene;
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
	if ((e->key() == Qt::Key_Escape) && _scene->hasPendingShape()) {
		disarmShapeTool();
		return true;
	}
	return false;
}

void Paint::clearSelection() {
	_scene->clearSelection();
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

rpl::producer<> Paint::shapeItemDeselections() const {
	return _scene->shapeItemDeselections();
}

rpl::producer<bool> Paint::shapeToolStates() const {
	return _scene->pendingShapeStates();
}

bool Paint::canHandleMimeData(const QMimeData *data) const {
	return data
		&& !_textEditing.current()
		&& Storage::ValidatePhotoEditorMediaDragData(data, _composeAnimated);
}

void Paint::handleMimeData(const QMimeData *data) {
	const auto urls = Core::ReadMimeUrls(data);
	if (urls.size() == 1 && urls.front().isLocalFile()) {
		readMediaFile(
			Platform::File::UrlToLocal(urls.front()),
			QByteArray());
	} else if (auto read = Core::ReadMimeImage(data)) {
		addMedia({ .image = std::move(read.image) });
	} else {
		addMedia({});
	}
}

void Paint::readMediaFile(const QString &path, const QByteArray &content) {
	const auto done = crl::guard(this, [=](
			Storage::PhotoEditorMedia &&media) {
		addMedia(std::move(media));
	});
	crl::async([=] {
		auto media = Storage::ReadPhotoEditorMedia(path, content);
		crl::on_main([=, media = std::move(media)]() mutable {
			done(std::move(media));
		});
	});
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

void Paint::addMedia(Storage::PhotoEditorMedia &&media) {
	const auto &image = media.image;
	if (!media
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
	addMediaItem(std::make_shared<ItemVideo>(
		std::make_shared<ItemVideo::Source>(ItemVideo::Source{
			.path = std::move(media.videoPath),
			.content = std::move(media.videoContent),
			.thumbnail = std::move(media.image),
			.duration = media.videoDuration,
		}),
		data));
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
	const auto data = mediaItemData(image.size());
	addMediaItem(std::make_shared<ItemImage>(
		Ui::PixmapFromImage(std::move(image)),
		data));
}

void Paint::addMediaItem(std::shared_ptr<ItemBase> item) {
	disarmShapeTool();
	_scene->addItem(item);
	_scene->clearSelection();
	item->setSelected(true);
	item->setFocus();
	_view->setFocus();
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
	_view->centerOn(rect::center(_scene->sceneRect()));
	if (const auto parent = parentWidget()) {
		parent->update(geometry());
	}
}

ItemBase::Data Paint::itemBaseData() const {
	const auto s = _scene->sceneRect().toRect().size();
	const auto size = std::min(s.width(), s.height()) / 2;
	const auto x = s.width() / 2;
	const auto y = s.height() / 2;
	return ItemBase::Data{
		.initialZoom = _transform.zoom,
		.zPtr = _scene->lastZ(),
		.size = size,
		.x = x,
		.y = y,
		.flipped = _transform.flipped,
		.rotation = -_transform.angle,
		.imageSize = _imageSize,
	};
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
		zoomCanvas(
			std::pow(kCanvasZoomStep, step),
			wheel->position().toPoint(),
			false);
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
	return _imageGeometry.center();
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
	if (_fixedCrop || _imageGeometry.isEmpty()) {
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
	if (_fixedCrop || _imageGeometry.isEmpty()) {
		return;
	}
	_zoomAnimation.stop();
	auto zoom = kFitCanvasZoom;
	if (_viewAngle) {
		// The turned canvas fits in the window.
		const auto radians = _viewAngle * M_PI / 180.;
		const auto c = std::abs(std::cos(radians));
		const auto s = std::abs(std::sin(radians));
		const auto w = float64(_imageGeometry.width());
		const auto h = float64(_imageGeometry.height());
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
