// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "base/unique_qptr.h"
#include "ui/rp_widget.h"

namespace Ui {
class IconButton;
class ResizeArea;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Xogram::Notes {

class Panel;

// Owns the notes panel inside MainWidget and decides where it goes:
// with no chat open it covers the whole area right of the chats list,
// with a chat open it is a resizable column on the right.
class Host final {
public:
	Host(
		not_null<Ui::RpWidget*> parent,
		not_null<Window::SessionController*> controller,
		Fn<void()> relayout);
	~Host();

	// `area` is the full-height space between the chats list and the third column.
	// `topBarsHeight` is the height of top bars (player/call/export) above the chat.
	// Returns how much width the panel takes away from the chat.
	[[nodiscard]] int layout(
		QRect area,
		bool chatShown,
		bool oneColumn,
		int topBarsHeight = 0);
	void raise();

private:
	void ensurePanel();
	void destroyPanel();

	const not_null<Ui::RpWidget*> _parent;
	const not_null<Window::SessionController*> _controller;
	const Fn<void()> _relayout;
	base::unique_qptr<Panel> _panel;
	base::unique_qptr<Ui::IconButton> _floating;
	base::unique_qptr<Ui::ResizeArea> _resize;
	int _areaRight = 0;
	int _areaWidth = 0;
	rpl::lifetime _lifetime;

};

} // namespace Xogram::Notes
