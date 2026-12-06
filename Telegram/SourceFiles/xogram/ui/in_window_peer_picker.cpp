// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/ui/in_window_peer_picker.h"

#include "core/application.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "data/data_user.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "history/history.h"
#include "main/main_session.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "xogram/appearance/appearance_settings.h"

#include <QtWidgets/QDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <vector>

namespace Xogram::UiTools {

void PickRecipientInWindow(
		QWidget *parentWindow,
		const QString &title,
		Fn<void(not_null<Data::Thread*>)> onChosen) {
	const auto mainWin = Core::App().activePrimaryWindow();
	const auto controller = mainWin ? mainWin->sessionController() : nullptr;
	if (!controller) {
		QMessageBox::warning(parentWindow, u"xogram"_q, u"No active Telegram session found."_q);
		return;
	}
	auto &session = controller->session();

	struct Entry {
		Data::Thread *thread = nullptr;
		QString label;
		QString searchKey;
	};
	std::vector<Entry> all;

	// 1. Saved Messages first
	if (auto *self = session.user().get()) {
		if (auto *h = session.data().history(self).get()) {
			all.push_back(Entry{ h, u"★  Saved Messages"_q, u"saved messages избранное me"_q });
		}
	}

	// 2. Active chat next (if not Saved Messages)
	if (auto *active = controller->activeChatCurrent().thread()) {
		if (auto *p = active->peer().get()) {
			if (!p->isSelf()) {
				const auto un = p->username();
				const auto lbl = un.isEmpty()
					? (u"●  "_q + p->name() + u"  (Current Chat)"_q)
					: (u"●  "_q + p->name() + u" (@"_q + un + u")  (Current Chat)"_q);
				all.push_back(Entry{ active, lbl, (p->name() + ' ' + un).toLower() });
			}
		}
	}

	// 3. Recent chats from main chats list
	const auto chatsList = session.data().chatsList();
	for (const auto &row : chatsList->indexed()->all()) {
		if (all.size() >= 150) break;
		auto *h = row->history();
		if (!h) continue;
		auto *p = h->peer.get();
		if (!p || p->isSelf()) continue;
		bool dup = false;
		for (const auto &e : all) {
			if (e.thread == h) { dup = true; break; }
		}
		if (dup) continue;
		const auto un = p->username();
		const auto prefix = p->isUser() ? u"👤  "_q : (p->isBroadcast() ? u"📢  "_q : u"👥  "_q);
		const auto lbl = un.isEmpty() ? (prefix + p->name()) : (prefix + p->name() + u"  (@"_q + un + u")"_q);
		all.push_back(Entry{ h, lbl, (p->name() + ' ' + un).toLower() });
	}

	QDialog dlg(parentWindow);
	dlg.setWindowTitle(title.isEmpty() ? u"Send to Chat"_q : title);
	dlg.setModal(true);
	dlg.resize(420, 500);

	const auto &cfg = Xogram::Appearance::Current();
	const QColor acc = cfg.palette.enabled ? cfg.palette.accent : QColor(0x4f, 0xa8, 0xff);
	const QColor bg = cfg.palette.enabled ? cfg.palette.windowBg : QColor(0x16, 0x18, 0x20);
	const QColor panel = cfg.palette.enabled ? cfg.palette.popupBg : QColor(0x1f, 0x22, 0x2d);
	const QColor fg = cfg.palette.enabled ? cfg.palette.primaryText : QColor(0xf0, 0xf4, 0xfc);
	const QColor border = cfg.palette.enabled ? cfg.palette.divider : QColor(0x2e, 0x33, 0x44);

	dlg.setStyleSheet(QString::fromLatin1(R"(
		QDialog { background: %1; color: %3; }
		QLineEdit { background: %2; color: %3; border: 1px solid %4; border-radius: 8px; padding: 7px 10px; font-size: 13px; }
		QLineEdit:focus { border-color: %5; }
		QListWidget { background: %2; color: %3; border: 1px solid %4; border-radius: 8px; padding: 4px; outline: none; font-size: 13px; }
		QListWidget::item { padding: 8px 10px; border-radius: 6px; margin-bottom: 2px; }
		QListWidget::item:selected { background: %5; color: #ffffff; font-weight: 600; }
		QPushButton { background: %2; color: %3; border: 1px solid %4; border-radius: 8px; padding: 7px 16px; font-weight: 600; }
		QPushButton#SendBtn { background: %5; border-color: %5; color: #ffffff; }
	)").arg(bg.name(), panel.name(), fg.name(), border.name(), acc.name()));

	auto *lay = new QVBoxLayout(&dlg);
	lay->setContentsMargins(14, 14, 14, 14);
	lay->setSpacing(10);

	auto *search = new QLineEdit(&dlg);
	search->setPlaceholderText(u"Search friend, group or channel…"_q);
	lay->addWidget(search);

	auto *list = new QListWidget(&dlg);
	lay->addWidget(list, 1);

	std::vector<int> filtered;
	auto rebuild = [&](const QString &q) {
		list->clear();
		filtered.clear();
		const auto low = q.trimmed().toLower();
		for (int i = 0; i < int(all.size()); ++i) {
			if (!low.isEmpty() && !all[i].searchKey.contains(low)) continue;
			filtered.push_back(i);
			list->addItem(all[i].label);
		}
		if (list->count() > 0) list->setCurrentRow(0);
	};
	rebuild(QString());
	QObject::connect(search, &QLineEdit::textChanged, &dlg, rebuild);

	Data::Thread *chosen = nullptr;
	auto acceptCurrent = [&] {
		const int row = list->currentRow();
		if (row >= 0 && row < int(filtered.size())) {
			chosen = all[filtered[row]].thread;
			dlg.accept();
		}
	};
	QObject::connect(list, &QListWidget::itemDoubleClicked, &dlg, [&](QListWidgetItem *) { acceptCurrent(); });

	auto *btnRow = new QHBoxLayout();
	btnRow->addStretch(1);
	auto *cancelBtn = new QPushButton(u"Cancel"_q, &dlg);
	QObject::connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
	auto *sendBtn = new QPushButton(u"✈ Send"_q, &dlg);
	sendBtn->setObjectName(u"SendBtn"_q);
	sendBtn->setDefault(true);
	QObject::connect(sendBtn, &QPushButton::clicked, &dlg, acceptCurrent);
	btnRow->addWidget(cancelBtn);
	btnRow->addWidget(sendBtn);
	lay->addLayout(btnRow);

	search->setFocus();
	if (dlg.exec() == QDialog::Accepted && chosen && onChosen) {
		onChosen(chosen);
	}
}

} // namespace Xogram::UiTools
