// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/studio/studio_entry.h"

#include "core/application.h"
#include "data/data_file_origin.h"
#include "data/data_media_types.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "history/history.h"
#include "history/history_item.h"
#include "ui/delayed_activation.h"
#include "ui/image/image.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_controller.h"
#include "xogram/studio/studio_window.h"
#include "styles/style_menu_icons.h"

#include <QtCore/QPointer>

namespace Xogram::Studio {

void FillMessageMenu(
		not_null<Ui::PopupMenu*> menu,
		not_null<HistoryItem*> item) {
	const auto media = item->media();
	const auto photo = media ? media->photo() : nullptr;
	if (!photo) {
		return;
	}
	const auto origin = Data::FileOriginMessage(item->fullId());
	const auto weakMenu = QPointer<Ui::PopupMenu>(menu.get());
	menu->addAction(u"Open in xogram Canvas"_q, [=] {
		const auto view = photo->createMediaView();
		const auto image = view->image(Data::PhotoSize::Large);
		if (!image) {
			view->wanted(Data::PhotoSize::Large, origin);
			if (const auto window = Core::App().activePrimaryWindow()) {
				window->showToast(u"The photo is loading, try again in a moment."_q);
			}
			return;
		}
		// Prevent PopupMenu's fade-out hide & destructor from reactivating
		// the main Telegram window on top of xogram Canvas (especially on Windows).
		Ui::PreventDelayedActivation();
		if (const auto m = weakMenu.data()) {
			m->discardParentReActivate();
			m->hideMenu(true);
		}
		OpenStudio({
			.image = image->original(),
			.title = u"Photo"_q,
		});
	}, &st::menuIconDraw);
}

} // namespace Xogram::Studio
