// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/appearance/appearance_customizer.h"

#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/themes/window_theme.h"
#include "window/window_session_controller.h"
#include "settings/sections/settings_dictation.h"
#include "xogram/ai/local_whisper.h"
#include "xogram/appearance/appearance_background.h"
#include "xogram/appearance/appearance_bubbles.h"
#include "xogram/appearance/compose_fx_overlay.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QFileInfo>
#include <QtGui/QLinearGradient>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainterPath>
#include <QtWidgets/QColorDialog>
#include <QtWidgets/QFileDialog>

#include <algorithm>
#include <cmath>
#include <vector>

namespace Xogram::Appearance {
namespace {

constexpr auto kCustomizerWidth = 600;

[[nodiscard]] QColor Blend(const QColor &a, const QColor &b, double t) {
	t = std::clamp(t, 0.0, 1.0);
	return QColor(
		int(std::round(a.red() + (b.red() - a.red()) * t)),
		int(std::round(a.green() + (b.green() - a.green()) * t)),
		int(std::round(a.blue() + (b.blue() - a.blue()) * t)),
		int(std::round(a.alpha() + (b.alpha() - a.alpha()) * t)));
}

[[nodiscard]] QColor Alpha(QColor c, int a) {
	c.setAlpha(std::clamp(a, 0, 255));
	return c;
}

[[nodiscard]] bool IsDarkColor(const QColor &c) {
	return (0.299 * c.red() + 0.587 * c.green() + 0.114 * c.blue()) < 135.0;
}

[[nodiscard]] QString BubbleModeName(BubbleStyleMode m) {
	switch (m) {
	case BubbleStyleMode::Default: return u"Default"_q;
	case BubbleStyleMode::LiquidGlass: return u"Liquid Glass"_q;
	case BubbleStyleMode::FrostedGlass: return u"Frosted Glass"_q;
	case BubbleStyleMode::OutlineNeon: return u"Outline Neon"_q;
	case BubbleStyleMode::GradientGlow: return u"Gradient Glow"_q;
	case BubbleStyleMode::SolidCustom: return u"Custom Solid"_q;
	}
	return u"Default"_q;
}

// --- Sleek interactive slider row --------------------------------------------

class SliderRow final : public Ui::RpWidget {
public:
	SliderRow(
		QWidget *parent,
		QString label,
		int minVal,
		int maxVal,
		int initial,
		Fn<QString(int)> format,
		Fn<void(int)> onChange)
	: RpWidget(parent)
	, _label(std::move(label))
	, _min(minVal)
	, _max(maxVal)
	, _value(std::clamp(initial, minVal, maxVal))
	, _format(std::move(format))
	, _onChange(std::move(onChange)) {
		setCursor(style::cur_pointer);
		setMouseTracking(true);
		resize(width(), 44);
	}

	void setValue(int v) {
		v = std::clamp(v, _min, _max);
		if (_value != v) {
			_value = v;
			update();
		}
	}

protected:
	int resizeGetHeight(int newWidth) override {
		return 44;
	}

	void paintEvent(QPaintEvent *) override {
		auto p = QPainter(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const auto pad = 16;
		const auto trackTop = 28;
		const auto trackH = 5;
		const auto trackLeft = pad;
		const auto trackW = std::max(40, width() - pad * 2);

		p.setFont(st::normalFont);
		p.setPen(st::windowFg);
		p.drawText(QRect(pad, 4, trackW - 70, 18), _label, style::al_left);

		p.setPen(st::windowActiveTextFg);
		const auto valText = _format ? _format(_value) : QString::number(_value);
		p.drawText(QRect(width() - pad - 74, 4, 74, 18), valText, style::al_right);

		const auto ratio = (_max > _min)
			? (double(_value - _min) / double(_max - _min))
			: 0.0;
		const auto fillW = int(std::round(trackW * ratio));

		// Track background
		p.setPen(Qt::NoPen);
		p.setBrush(st::sliderBgInactive);
		p.drawRoundedRect(QRectF(trackLeft, trackTop, trackW, trackH), 2.5, 2.5);

		// Active track
		p.setBrush(st::windowBgActive);
		p.drawRoundedRect(QRectF(trackLeft, trackTop, std::max(4, fillW), trackH), 2.5, 2.5);

		// Knob
		const auto knobX = trackLeft + fillW;
		const auto knobY = trackTop + trackH / 2.0;
		const auto knobR = _dragging ? 7.5 : (_hovered ? 7.0 : 6.0);
		p.setBrush(st::windowBgActive);
		p.setPen(QPen(st::windowBg->c, 2.0));
		p.drawEllipse(QPointF(knobX, knobY), knobR, knobR);
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton) {
			_dragging = true;
			updateFromX(e->pos().x());
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		_hovered = true;
		if (_dragging) {
			updateFromX(e->pos().x());
		} else {
			update();
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && _dragging) {
			_dragging = false;
			update();
		}
	}

	void leaveEventHook(QEvent *) override {
		_hovered = false;
		update();
	}

private:
	void updateFromX(int x) {
		const auto pad = 16;
		const auto trackW = std::max(1, width() - pad * 2);
		const auto ratio = std::clamp(double(x - pad) / double(trackW), 0.0, 1.0);
		const auto next = _min + int(std::round(ratio * (_max - _min)));
		if (next != _value) {
			_value = next;
			update();
			if (_onChange) {
				_onChange(_value);
			}
		}
	}

	QString _label;
	int _min = 0;
	int _max = 100;
	int _value = 0;
	Fn<QString(int)> _format;
	Fn<void(int)> _onChange;
	bool _dragging = false;
	bool _hovered = false;
};

// --- Clickable chip strip (tabs, modes, presets, elements) -------------------

struct ChipItem {
	QString id;
	QString label;
	std::optional<QColor> dotColor;
};

class ChipStrip final : public Ui::RpWidget {
public:
	ChipStrip(
		QWidget *parent,
		std::vector<ChipItem> items,
		QString selectedId,
		Fn<void(QString)> onSelect,
		bool wrapRows = true)
	: RpWidget(parent)
	, _items(std::move(items))
	, _selected(std::move(selectedId))
	, _onSelect(std::move(onSelect))
	, _wrap(wrapRows) {
		setCursor(style::cur_pointer);
		setMouseTracking(true);
	}

	void setSelected(const QString &id) {
		if (_selected != id) {
			_selected = id;
			update();
		}
	}

	void setItems(std::vector<ChipItem> items) {
		_items = std::move(items);
		relayout(width());
		resize(width(), _contentHeight);
		update();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		relayout(newWidth);
		return _contentHeight;
	}

	void paintEvent(QPaintEvent *) override {
		auto p = QPainter(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setFont(st::normalFont);

		for (auto i = 0; i != int(_items.size()); ++i) {
			if (i >= int(_rects.size())) {
				break;
			}
			const auto &item = _items[i];
			const auto &r = _rects[i];
			const auto active = (item.id == _selected);
			const auto hovered = (i == _hovered);

			const auto bg = active
				? st::windowBgActive->c
				: (hovered ? st::windowBgRipple->c : st::windowBgOver->c);
			p.setPen(active
				? QPen(Alpha(Qt::white, 90), 1.0)
				: QPen(st::shadowFg->c, 1.0));
			p.setBrush(bg);
			p.drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 10.0, 10.0);

			auto textLeft = r.left() + 10;
			if (item.dotColor) {
				p.setPen(QPen(Alpha(Qt::white, 170), 1.0));
				p.setBrush(*item.dotColor);
				p.drawEllipse(QRectF(textLeft, r.center().y() - 5.5, 11.0, 11.0));
				textLeft += 16;
			}
			p.setPen(active ? st::windowFgActive->c : st::windowFg->c);
			p.drawText(
				QRect(textLeft, r.top(), r.right() - textLeft - 8, r.height()),
				item.label,
				style::al_left);
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		auto next = -1;
		for (auto i = 0; i != int(_rects.size()); ++i) {
			if (_rects[i].contains(e->pos())) {
				next = i;
				break;
			}
		}
		if (next != _hovered) {
			_hovered = next;
			update();
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) {
			return;
		}
		for (auto i = 0; i != int(_rects.size()); ++i) {
			if (_rects[i].contains(e->pos())) {
				_selected = _items[i].id;
				update();
				if (_onSelect) {
					_onSelect(_items[i].id);
				}
				return;
			}
		}
	}

	void leaveEventHook(QEvent *) override {
		_hovered = -1;
		update();
	}

private:
	void relayout(int w) {
		_rects.clear();
		if (w <= 0) {
			_contentHeight = 36;
			return;
		}
		const auto padX = 16;
		const auto padY = 6;
		const auto gap = 6;
		const auto chipH = 28;
		auto x = padX;
		auto y = padY;
		const auto maxRight = std::max(padX + 60, w - padX);
		for (const auto &item : _items) {
			const auto dotW = item.dotColor ? 16 : 0;
			const auto chipW = std::min(
				maxRight - padX,
				st::normalFont->width(item.label) + 22 + dotW);
			if (_wrap && x > padX && (x + chipW) > maxRight) {
				x = padX;
				y += chipH + gap;
			}
			_rects.emplace_back(x, y, chipW, chipH);
			x += chipW + gap;
		}
		_contentHeight = y + chipH + padY;
	}

	std::vector<ChipItem> _items;
	std::vector<QRect> _rects;
	QString _selected;
	Fn<void(QString)> _onSelect;
	bool _wrap = true;
	int _hovered = -1;
	int _contentHeight = 36;
};

// --- Color Swatch Row (quick picks + QColorDialog) ---------------------------

class ColorSwatchRow final : public Ui::RpWidget {
public:
	ColorSwatchRow(
		QWidget *parent,
		QString label,
		QColor initial,
		bool allowAlpha,
		Fn<void(QColor)> onChange)
	: RpWidget(parent)
	, _label(std::move(label))
	, _color(initial)
	, _allowAlpha(allowAlpha)
	, _onChange(std::move(onChange)) {
		setCursor(style::cur_pointer);
		resize(width(), 40);
	}

	void setColor(const QColor &c) {
		_color = c;
		update();
	}

protected:
	int resizeGetHeight(int) override {
		return 40;
	}

	void paintEvent(QPaintEvent *) override {
		auto p = QPainter(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const auto pad = 16;

		p.setFont(st::normalFont);
		p.setPen(st::windowFg);
		p.drawText(QRect(pad, 0, width() - 180, height()), _label, style::al_left);

		// Quick curated swatches + main color pill
		const auto pillW = 92;
		const auto pillH = 26;
		_pillRect = QRect(width() - pad - pillW, (height() - pillH) / 2, pillW, pillH);

		// Checkerboard under transparent colors
		p.setPen(QPen(st::shadowFg->c, 1.0));
		p.setBrush(_color);
		p.drawRoundedRect(QRectF(_pillRect).adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);

		const auto hex = _color.name(QColor::HexRgb).toUpper();
		p.setPen(IsDarkColor(_color) ? Qt::white : QColor(20, 24, 32));
		p.drawText(_pillRect, hex, style::al_center);
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) {
			return;
		}
		auto opts = QColorDialog::ColorDialogOptions();
		if (_allowAlpha) {
			opts |= QColorDialog::ShowAlphaChannel;
		}
		const auto chosen = QColorDialog::getColor(
			_color,
			window(),
			_label,
			opts);
		if (chosen.isValid()) {
			_color = chosen;
			update();
			if (_onChange) {
				_onChange(chosen);
			}
		}
	}

private:
	QString _label;
	QColor _color;
	bool _allowAlpha = false;
	Fn<void(QColor)> _onChange;
	QRect _pillRect;
};

// --- Interactive Live Mini-Telegram Preview Widget ---------------------------

struct HitZone {
	ThemeElement element = ThemeElement::WindowBg;
	QRect rect;
	QString label;
};

class LivePreviewWidget final : public Ui::RpWidget {
public:
	LivePreviewWidget(
		QWidget *parent,
		ThreadKey threadKey,
		QString chatTitle,
		Fn<void(ThemeElement)> onPickElement)
	: RpWidget(parent)
	, _threadKey(std::move(threadKey))
	, _chatTitle(chatTitle.isEmpty() ? u"xogram Chat"_q : std::move(chatTitle))
	, _onPick(std::move(onPickElement)) {
		setMouseTracking(true);
		setCursor(style::cur_pointer);
		resize(width(), 246);
	}

	void setSelectedElement(ThemeElement el) {
		if (_selected != el) {
			_selected = el;
			update();
		}
	}

	void setPreviewScopeGlobal(bool globalOnly) {
		if (_previewGlobalOnly != globalOnly) {
			_previewGlobalOnly = globalOnly;
			update();
		}
	}

	void setProfileMode(bool profileMode) {
		if (_profileMode != profileMode) {
			_profileMode = profileMode;
			_hoveredZone = -1;
			update();
		}
	}

protected:
	int resizeGetHeight(int) override {
		return 246;
	}

	void paintEvent(QPaintEvent *) override {
		auto p = QPainter(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const auto &s = Current();
		const auto &pal = s.palette;
		const auto useCustomPal = pal.enabled;

		const auto col = [&](ThemeElement el, const QColor &fallback) {
			return useCustomPal ? pal.colorOf(el) : fallback;
		};

		const auto cWindow = col(ThemeElement::WindowBg, st::windowBg->c);
		const auto cChatList = col(ThemeElement::ChatListBg, st::dialogsBg->c);
		const auto cChatSel = col(ThemeElement::ChatListSelected, st::dialogsBgActive->c);
		const auto cRail = col(ThemeElement::FolderRailBg, st::sideBarBg->c);
		const auto cTopBar = col(ThemeElement::TopBarBg, st::topBarBg->c);
		const auto cCompose = col(ThemeElement::ComposeBarBg, st::historyComposeAreaBg->c);
		const auto cProfileCover = col(ThemeElement::ProfileCoverBg, st::boxDividerBg->c);
		const auto cProfileBtn = col(ThemeElement::ProfileButtonBg, st::windowBg->c);
		const auto cProfileBtnFg = col(ThemeElement::ProfileButtonFg, st::windowBoldFg->c);
		const auto cText = col(ThemeElement::PrimaryText, st::windowFg->c);
		const auto cSub = col(ThemeElement::SecondaryText, st::windowSubTextFg->c);
		const auto cAccent = col(ThemeElement::Accent, st::windowBgActive->c);
		const auto cBadge = col(ThemeElement::UnreadBadgeBg, st::dialogsUnreadBg->c);
		const auto cInBubble = col(ThemeElement::IncomingBubble, st::msgInBg->c);
		const auto cOutBubble = col(ThemeElement::OutgoingBubble, st::msgOutBg->c);
		const auto cInText = col(ThemeElement::IncomingText, st::historyTextInFg->c);
		const auto cOutText = col(ThemeElement::OutgoingText, st::historyTextOutFg->c);
		const auto cService = col(ThemeElement::ServicePillBg, st::msgServiceBg->c);
		const auto cButton = col(ThemeElement::ButtonBg, st::activeButtonBg->c);
		const auto cDanger = col(ThemeElement::DangerFg, st::attentionButtonFg->c);
		const auto cPopup = col(ThemeElement::PopupBg, st::menuBg->c);
		const auto cDivider = col(ThemeElement::Divider, st::shadowFg->c);
		const auto cNotesBg = s.notes.customColors
			? s.notes.surfaceColor
			: col(ThemeElement::NotesBg, cWindow);
		const auto cNotesAccent = s.notes.customColors
			? s.notes.accentColor
			: col(ThemeElement::NotesAccent, cAccent);

		const auto outer = rect().adjusted(14, 6, -14, -6);
		auto outerClip = QPainterPath();
		outerClip.addRoundedRect(QRectF(outer), 14.0, 14.0);

		p.save();
		p.setClipPath(outerClip);

		if (_profileMode) {
			// --- Interactive Profile + Menus & Controls Preview ---
			const auto leftW = outer.width() * 58 / 100;
			const auto profRect = QRect(outer.left(), outer.top(), leftW, outer.height());
			const auto rightRect = QRect(profRect.right() + 1, outer.top(), outer.width() - leftW - 1, outer.height());

			// Profile Cover Header
			const auto coverH = 128;
			const auto coverRect = QRect(profRect.left(), profRect.top(), profRect.width(), coverH);
			const auto infoRect = QRect(profRect.left(), coverRect.bottom() + 1, profRect.width(), profRect.height() - coverH - 1);
			p.fillRect(coverRect, cProfileCover);
			p.fillRect(infoRect, cWindow);
			p.fillRect(profRect.left(), coverRect.bottom(), profRect.width(), 1, cDivider);

			// Avatar & Name
			const auto av = QRect(coverRect.center().x() - 21, coverRect.top() + 10, 42, 42);
			p.setPen(Qt::NoPen);
			p.setBrush(cAccent);
			p.drawEllipse(av);
			p.setFont(st::semiboldFont);
			p.setPen(cText);
			p.drawText(QRect(coverRect.left() + 10, av.bottom() + 4, coverRect.width() - 20, 18), u"Telegram ✓"_q, style::al_center);
			p.setFont(st::normalFont);
			p.setPen(cSub);
			p.drawText(QRect(coverRect.left() + 10, av.bottom() + 21, coverRect.width() - 20, 15), u"online · profile preview"_q, style::al_center);

			// 3 Profile Action Buttons (Message, Mute, More)
			const auto btnGap = 8;
			const auto btnW = (coverRect.width() - 24 - btnGap * 2) / 3;
			const auto btnY = coverRect.bottom() - 36;
			const auto btn1 = QRect(coverRect.left() + 12, btnY, btnW, 30);
			const auto btn2 = QRect(btn1.right() + btnGap, btnY, btnW, 30);
			const auto btn3 = QRect(btn2.right() + btnGap, btnY, btnW, 30);
			const QString labels[3] = { u"Message"_q, u"Mute"_q, u"More"_q };
			const QRect btns[3] = { btn1, btn2, btn3 };
			for (auto i = 0; i != 3; ++i) {
				p.setPen(QPen(Alpha(cDivider, 120), 1.0));
				p.setBrush(cProfileBtn);
				p.drawRoundedRect(btns[i], 8, 8);
				p.setPen(cProfileBtnFg);
				p.drawText(btns[i], labels[i], style::al_center);
			}

			// Profile Info rows
			p.setPen(cText);
			p.drawText(QRect(infoRect.left() + 14, infoRect.top() + 10, infoRect.width() - 28, 18), u"@xogramo"_q, style::al_left);
			p.setPen(cSub);
			p.drawText(QRect(infoRect.left() + 14, infoRect.top() + 28, infoRect.width() - 28, 16), u"Username"_q, style::al_left);
			p.setPen(cAccent);
			p.drawText(QRect(infoRect.left() + 14, infoRect.top() + 52, infoRect.width() - 28, 18), u"ADD TO CONTACTS"_q, style::al_left);
			p.setPen(cDanger);
			const auto dangerRect = QRect(infoRect.left() + 14, infoRect.top() + 76, infoRect.width() - 28, 18);
			p.drawText(dangerRect, u"Block User / Danger"_q, style::al_left);

			// Right side: Popup Menu + Action Button + Unread Badge + Service Pill
			p.fillRect(rightRect, cChatList);
			p.fillRect(profRect.right(), outer.top(), 1, outer.height(), cDivider);

			const auto popupRect = QRect(rightRect.left() + 12, rightRect.top() + 12, rightRect.width() - 24, 96);
			p.setPen(QPen(cDivider, 1.0));
			p.setBrush(cPopup);
			p.drawRoundedRect(popupRect, 10, 10);
			p.setFont(st::semiboldFont);
			p.setPen(cText);
			p.drawText(QRect(popupRect.left() + 12, popupRect.top() + 10, popupRect.width() - 24, 18), u"Menu & Emoji Panel"_q, style::al_left);
			p.setFont(st::normalFont);
			p.setPen(cSub);
			p.drawText(QRect(popupRect.left() + 12, popupRect.top() + 34, popupRect.width() - 24, 16), u"Reply · Copy · Pin"_q, style::al_left);
			p.drawText(QRect(popupRect.left() + 12, popupRect.top() + 56, popupRect.width() - 24, 16), u"😀 🔥 ✨ ❤️ 🎉"_q, style::al_left);

			const auto actBtnRect = QRect(rightRect.left() + 12, popupRect.bottom() + 14, rightRect.width() - 24, 32);
			p.setPen(Qt::NoPen);
			p.setBrush(cButton);
			p.drawRoundedRect(actBtnRect, 9, 9);
			p.setFont(st::semiboldFont);
			p.setPen(IsDarkColor(cButton) ? Qt::white : QColor(20, 24, 32));
			p.drawText(actBtnRect, u"Primary Action Button"_q, style::al_center);

			const auto pillRect = QRect(rightRect.left() + 12, actBtnRect.bottom() + 12, rightRect.width() - 64, 24);
			p.setBrush(Alpha(cService, 215));
			p.drawRoundedRect(pillRect, 12, 12);
			p.setFont(st::normalFont);
			p.setPen(IsDarkColor(cService) ? Qt::white : QColor(20, 24, 32));
			p.drawText(pillRect, u"Today · Date Pill"_q, style::al_center);

			const auto badgeRect = QRect(pillRect.right() + 8, pillRect.top(), 32, 24);
			p.setBrush(cBadge);
			p.drawRoundedRect(badgeRect, 12, 12);
			p.setPen(IsDarkColor(cBadge) ? Qt::white : QColor(20, 24, 32));
			p.drawText(badgeRect, u"99"_q, style::al_center);

			_zones = {
				{ ThemeElement::ProfileButtonBg, btn1, u"Profile Buttons"_q },
				{ ThemeElement::ProfileButtonFg, btn2, u"Profile Btn Text"_q },
				{ ThemeElement::ProfileButtonBg, btn3, u"Profile Buttons"_q },
				{ ThemeElement::ProfileCoverBg, coverRect, u"Profile Header"_q },
				{ ThemeElement::DangerFg, dangerRect, u"Danger / Warnings"_q },
				{ ThemeElement::WindowBg, infoRect, u"Window Background"_q },
				{ ThemeElement::PopupBg, popupRect, u"Menus & Emoji Panel"_q },
				{ ThemeElement::ButtonBg, actBtnRect, u"Action Buttons"_q },
				{ ThemeElement::ServicePillBg, pillRect, u"Date / Service Pill"_q },
				{ ThemeElement::UnreadBadgeBg, badgeRect, u"Unread Badges"_q },
				{ ThemeElement::ChatListBg, rightRect, u"Chat List"_q },
			};
		} else {
			// --- Interactive Chat + Folder Rail + Notes Preview ---
			const auto railW = 28;
			const auto sideW = 120;
			const auto notesW = 122;
			const auto chatW = std::max(140, outer.width() - railW - sideW - notesW);
			const auto topH = 34;
			const auto composeH = 34;

			const auto railRect = QRect(outer.left(), outer.top(), railW, outer.height());
			const auto listRect = QRect(railRect.right() + 1, outer.top(), sideW, outer.height());
			const auto chatAllRect = QRect(listRect.right() + 1, outer.top(), chatW, outer.height());
			const auto topBarRect = QRect(chatAllRect.left(), chatAllRect.top(), chatAllRect.width(), topH);
			const auto composeRect = QRect(chatAllRect.left(), chatAllRect.bottom() - composeH + 1, chatAllRect.width(), composeH);
			const auto chatAreaRect = QRect(
				chatAllRect.left(),
				topBarRect.bottom() + 1,
				chatAllRect.width(),
				std::max(40, composeRect.top() - topBarRect.bottom() - 1));
			const auto notesRect = QRect(chatAllRect.right() + 1, outer.top(), notesW, outer.height());

			// 0. Folder rail
			p.fillRect(railRect, cRail);
			p.setPen(Qt::NoPen);
			p.setBrush(cAccent);
			p.drawRoundedRect(QRect(railRect.left() + 6, railRect.top() + 14, 16, 16), 5, 5);
			p.setBrush(Alpha(cSub, 140));
			p.drawRoundedRect(QRect(railRect.left() + 6, railRect.top() + 40, 16, 16), 5, 5);
			p.drawRoundedRect(QRect(railRect.left() + 6, railRect.top() + 66, 16, 16), 5, 5);

			// 1. Paint Chat List
			p.fillRect(listRect, cChatList);
			const auto rowH = 44;
			const auto activeRowRect = QRect(listRect.left() + 6, listRect.top() + 36, listRect.width() - 12, rowH);
			p.setPen(Qt::NoPen);
			p.setBrush(cChatSel);
			p.drawRoundedRect(activeRowRect, 8, 8);

			p.setBrush(Blend(cChatList, IsDarkColor(cChatList) ? Qt::white : Qt::black, 0.08));
			p.drawRoundedRect(QRect(listRect.left() + 8, listRect.top() + 8, listRect.width() - 16, 20), 9, 9);

			auto unreadDotRect = QRect();
			const auto drawRow = [&](int idx, const QString &name, const QString &msg, bool active, bool badge) {
				const auto ry = listRect.top() + 36 + idx * (rowH + 4);
				const auto avRect = QRect(listRect.left() + 10, ry + 9, 24, 24);
				p.setBrush(active ? cAccent : Blend(cAccent, cSub, 0.45));
				p.drawEllipse(avRect);
				p.setFont(st::semiboldFont);
				p.setPen(active ? (IsDarkColor(cChatSel) ? Qt::white : QColor(20, 24, 32)) : cText);
				p.drawText(QRect(avRect.right() + 6, ry + 6, listRect.width() - 50, 16), name, style::al_left);
				p.setFont(st::normalFont);
				p.setPen(active ? Alpha(IsDarkColor(cChatSel) ? Qt::white : QColor(20, 24, 32), 190) : cSub);
				p.drawText(QRect(avRect.right() + 6, ry + 22, listRect.width() - 50, 15), msg, style::al_left);
				if (badge) {
					unreadDotRect = QRect(listRect.right() - 22, ry + 21, 14, 14);
					p.setBrush(cBadge);
					p.drawEllipse(unreadDotRect);
				}
			};
			drawRow(0, _chatTitle.left(9), u"Liquid glass…"_q, true, false);
			drawRow(1, u"Channel"_q, u"New update!"_q, false, true);
			drawRow(2, u"Topics #1"_q, u"Design ideas"_q, false, false);

			// 2. Paint Chat Background (REAL wallpaper + filters!)
			const auto *activeBg = _previewGlobalOnly
				? (s.globalBackground.active() ? &s.globalBackground : nullptr)
				: ResolveBackground(_threadKey);

			auto paintedWallpaper = false;
			if (activeBg) {
				p.save();
				p.translate(chatAreaRect.topLeft());
				paintedWallpaper = PaintBackgroundConfig(
					p,
					*activeBg,
					this,
					chatAreaRect.size(),
					QRect(QPoint(), chatAreaRect.size()),
					false);
				p.restore();
			}
			if (!paintedWallpaper) {
				if (pal.enabled) {
					p.save();
					p.translate(chatAreaRect.topLeft());
					(void)PaintPresetBackdrop(p, pal, chatAreaRect.size(), QRect(QPoint(), chatAreaRect.size()));
					p.restore();
				} else {
					auto bgGrad = QLinearGradient(chatAreaRect.topLeft(), chatAreaRect.bottomRight());
					bgGrad.setColorAt(0.0, Blend(cWindow, cAccent, 0.16));
					bgGrad.setColorAt(1.0, Blend(cWindow, Qt::black, IsDarkColor(cWindow) ? 0.35 : 0.08));
					p.fillRect(chatAreaRect, bgGrad);
				}
			}

			// Service / date pill
			const auto serviceRect = QRect(chatAreaRect.center().x() - 34, chatAreaRect.top() + 5, 68, 17);
			p.setPen(Qt::NoPen);
			p.setBrush(Alpha(cService, 200));
			p.drawRoundedRect(serviceRect, 8, 8);
			p.setFont(st::normalFont);
			p.setPen(IsDarkColor(cService) ? Qt::white : QColor(20, 24, 32));
			p.drawText(serviceRect, u"Today"_q, style::al_center);

			// Glass backdrop for bubbles (scaled cleanly to 1/4-res backdrop!)
			const auto &inStyle = s.bubbles.incoming;
			const auto &outStyle = s.bubbles.unifyAll ? s.bubbles.incoming : s.bubbles.outgoing;
			auto backdropIn = activeBg
				? GlassBackdropForConfig(*activeBg, chatAreaRect.size(), inStyle.glassBlur)
				: (pal.enabled ? GlassBackdropForPreset(pal, chatAreaRect.size()) : QPixmap());
			auto backdropOut = activeBg
				? GlassBackdropForConfig(*activeBg, chatAreaRect.size(), outStyle.glassBlur)
				: (pal.enabled ? GlassBackdropForPreset(pal, chatAreaRect.size()) : QPixmap());

			const auto inRect = QRect(chatAreaRect.left() + 10, serviceRect.bottom() + 8, std::min(176, chatAreaRect.width() - 30), 46);
			const auto outRect = QRect(
				chatAreaRect.right() - 10 - std::min(170, chatAreaRect.width() - 30),
				inRect.bottom() + 10,
				std::min(170, chatAreaRect.width() - 30),
				46);

			auto roundIn = Ui::BubbleRounding{
				Ui::BubbleCornerRounding::Large,
				Ui::BubbleCornerRounding::Large,
				Ui::BubbleCornerRounding::Tail,
				Ui::BubbleCornerRounding::Large,
			};
			auto roundOut = Ui::BubbleRounding{
				Ui::BubbleCornerRounding::Large,
				Ui::BubbleCornerRounding::Large,
				Ui::BubbleCornerRounding::Large,
				Ui::BubbleCornerRounding::Tail,
			};

			const auto drawPreviewBubble = [&](
					const QRect &r,
					const Ui::BubbleRounding &rounding,
					const BubbleStyle &bs,
					const QColor &baseC,
					const QColor &txtC,
					bool outbg,
					const QPixmap &backdrop,
					const QString &line1,
					const QString &line2) {
				if (bs.mode == BubbleStyleMode::Default) {
					p.setPen(Qt::NoPen);
					p.setBrush(baseC);
					p.drawRoundedRect(r, 14, 14);
				} else {
					auto src = QRect();
					if (!backdrop.isNull()) {
						const auto rel = r.topLeft() - chatAreaRect.topLeft();
						const auto sx = double(backdrop.width()) / std::max(1, chatAreaRect.width());
						const auto sy = double(backdrop.height()) / std::max(1, chatAreaRect.height());
						src = QRect(
							std::clamp(int(std::floor(rel.x() * sx)), 0, std::max(0, backdrop.width() - 1)),
							std::clamp(int(std::floor(rel.y() * sy)), 0, std::max(0, backdrop.height() - 1)),
							std::max(1, int(std::ceil(r.width() * sx))),
							std::max(1, int(std::ceil(r.height() * sy))));
					}
					PaintBubbleStyled(
						p, r, rounding, bs, baseC, cAccent, outbg, false, true, backdrop, src);
				}
				p.setFont(st::normalFont);
				p.setPen(txtC);
				p.drawText(QRect(r.left() + 10, r.top() + 6, r.width() - 20, 18), line1, style::al_left);
				p.setPen(Alpha(txtC, 180));
				p.drawText(QRect(r.left() + 10, r.top() + 23, r.width() - 20, 16), line2, style::al_left);
			};

			drawPreviewBubble(
				inRect, roundIn, inStyle, cInBubble, cInText, false, backdropIn,
				u"Look at this glass ✨"_q, u"12:41"_q);
			drawPreviewBubble(
				outRect, roundOut, outStyle, cOutBubble, cOutText, true, backdropOut,
				u"Click any element!"_q, u"12:42 ✓✓"_q);

			// 3. Top bar & Compose bar
			p.fillRect(topBarRect, cTopBar);
			p.setFont(st::semiboldFont);
			p.setPen(cText);
			p.drawText(QRect(topBarRect.left() + 10, topBarRect.top(), topBarRect.width() - 44, topBarRect.height()),
				_chatTitle, style::al_left);
			const auto accentDotRect = QRect(topBarRect.right() - 24, topBarRect.top() + 9, 16, 16);
			p.setPen(Qt::NoPen);
			p.setBrush(cAccent);
			p.drawEllipse(accentDotRect);

			p.fillRect(composeRect, cCompose);
			p.setPen(Qt::NoPen);
			p.setBrush(Blend(cCompose, IsDarkColor(cCompose) ? Qt::white : Qt::black, 0.08));
			p.drawRoundedRect(QRect(composeRect.left() + 10, composeRect.top() + 7, composeRect.width() - 46, 20), 10, 10);
			p.setFont(st::normalFont);
			p.setPen(cSub);
			p.drawText(QRect(composeRect.left() + 18, composeRect.top() + 7, composeRect.width() - 60, 20), u"Message…"_q, style::al_left);
			const auto sendBtnRect = QRect(composeRect.right() - 28, composeRect.top() + 6, 22, 22);
			p.setBrush(cAccent);
			p.drawEllipse(sendBtnRect);

			// 4. Mini Notes Panel (synced unified style!)
			const auto notesGlass = s.notes.transparent
				&& (!s.notes.syncWithTheme || HasAnyTransparencyOrWallpaper());
			if (notesGlass && activeBg) {
				const auto nBackdrop = GlassBackdropForConfig(*activeBg, notesRect.size(), s.notes.glassBlur);
				if (!nBackdrop.isNull()) {
					p.drawPixmap(notesRect, nBackdrop);
				}
				const auto alpha = int(std::round(std::clamp(s.notes.opacity, 15, 100) * 2.55));
				p.fillRect(notesRect, Alpha(cNotesBg, alpha));
				auto nGloss = QLinearGradient(notesRect.topLeft(), QPointF(notesRect.left(), notesRect.top() + 40));
				nGloss.setColorAt(0.0, Alpha(Qt::white, IsDarkColor(cNotesBg) ? 28 : 75));
				nGloss.setColorAt(1.0, QColor(255, 255, 255, 0));
				p.fillRect(notesRect, nGloss);
			} else {
				p.fillRect(notesRect, cNotesBg);
			}
			p.setFont(st::semiboldFont);
			p.setPen(cNotesAccent);
			p.drawText(QRect(notesRect.left() + 10, notesRect.top() + 9, notesRect.width() - 16, 18), u"Notes"_q, style::al_left);
			p.setFont(st::normalFont);
			p.setPen(IsDarkColor(cNotesBg) ? QColor(235, 240, 250) : QColor(28, 32, 42));
			p.drawText(QRect(notesRect.left() + 10, notesRect.top() + 34, notesRect.width() - 18, 16), u"# Unified"_q, style::al_left);
			p.setPen(Alpha(IsDarkColor(cNotesBg) ? Qt::white : Qt::black, 165));
			p.drawText(QRect(notesRect.left() + 10, notesRect.top() + 54, notesRect.width() - 18, 16), u"• Glass UI"_q, style::al_left);
			p.drawText(QRect(notesRect.left() + 10, notesRect.top() + 72, notesRect.width() - 18, 16), u"• 60fps fast"_q, style::al_left);

			// Scrollbar preview along right edge of chatAreaRect (clickable!)
			const auto cScroll = pal.enabled ? pal.scrollbar : st::historyScrollBarBg->c;
			const auto scrollTrackRect = QRect(chatAreaRect.right() - 7, chatAreaRect.top() + 6, 4, chatAreaRect.height() - 12);
			const auto scrollThumbRect = QRect(chatAreaRect.right() - 7, chatAreaRect.top() + 26, 4, std::max(28, chatAreaRect.height() / 3));
			const auto scrollHitRect = QRect(chatAreaRect.right() - 14, chatAreaRect.top() + 4, 14, chatAreaRect.height() - 8);
			p.setPen(Qt::NoPen);
			p.setBrush(Alpha(cScroll, 48));
			p.drawRoundedRect(scrollTrackRect, 2, 2);
			p.setBrush(Alpha(cScroll, 195));
			p.drawRoundedRect(scrollThumbRect, 2, 2);

			// Dividers
			p.fillRect(railRect.right(), outer.top(), 1, outer.height(), cDivider);
			p.fillRect(listRect.right(), outer.top(), 1, outer.height(), cDivider);
			p.fillRect(chatAllRect.right(), outer.top(), 1, outer.height(), cDivider);
			p.fillRect(topBarRect.left(), topBarRect.bottom(), topBarRect.width(), 1, cDivider);
			p.fillRect(composeRect.left(), composeRect.top(), composeRect.width(), 1, cDivider);

			_zones = {
				{ ThemeElement::Scrollbar, scrollHitRect, u"Scrollbar / Slider"_q },
				{ ThemeElement::OutgoingBubble, outRect, u"Outgoing Bubble"_q },
				{ ThemeElement::IncomingBubble, inRect, u"Incoming Bubble"_q },
				{ ThemeElement::ServicePillBg, serviceRect, u"Date / Service Pill"_q },
				{ ThemeElement::Accent, sendBtnRect, u"Accent Color"_q },
				{ ThemeElement::Accent, accentDotRect, u"Accent Color"_q },
				{ ThemeElement::UnreadBadgeBg, unreadDotRect, u"Unread Badges"_q },
				{ ThemeElement::ChatListSelected, activeRowRect, u"Active Chat"_q },
				{ ThemeElement::TopBarBg, topBarRect, u"Top Header Bar"_q },
				{ ThemeElement::ComposeBarBg, composeRect, u"Compose Bar"_q },
				{ ThemeElement::NotesAccent, QRect(notesRect.left(), notesRect.top(), notesRect.width(), 30), u"Notes Accent"_q },
				{ ThemeElement::NotesBg, notesRect, u"Notes Surface"_q },
				{ ThemeElement::FolderRailBg, railRect, u"Folder Rail"_q },
				{ ThemeElement::ChatListBg, listRect, u"Chat List"_q },
				{ ThemeElement::ChatBg, chatAreaRect, u"Chat Background"_q },
			};
		}

		// Highlight selected & hovered zone
		const auto drawOutline = [&](const QRect &r, const QColor &c, bool dashed) {
			if (r.isEmpty()) {
				return;
			}
			auto pen = QPen(c, 2.0);
			if (dashed) {
				pen.setStyle(Qt::DashLine);
			}
			p.setPen(pen);
			p.setBrush(Qt::NoBrush);
			p.drawRoundedRect(QRectF(r).adjusted(1, 1, -1, -1), 8.0, 8.0);
		};
		for (const auto &z : _zones) {
			if (z.element == _selected) {
				drawOutline(z.rect, cAccent, false);
				break;
			}
		}
		if (_hoveredZone >= 0 && _hoveredZone < int(_zones.size())) {
			const auto &hz = _zones[_hoveredZone];
			drawOutline(hz.rect, Alpha(Qt::white, 220), true);
			const auto tip = u"Click: "_q + hz.label;
			const auto tw = st::normalFont->width(tip) + 18;
			const auto th = 22;
			const auto tx = std::clamp(hz.rect.center().x() - tw / 2, outer.left() + 8, outer.right() - tw - 8);
			const auto ty = std::max(outer.top() + 6, hz.rect.top() - th - 4);
			const auto tr = QRect(tx, ty, tw, th);
			p.setPen(QPen(Alpha(Qt::white, 110), 1.0));
			p.setBrush(QColor(14, 18, 26, 220));
			p.drawRoundedRect(tr, 8, 8);
			p.setFont(st::normalFont);
			p.setPen(Qt::white);
			p.drawText(tr, tip, style::al_center);
		}

		p.restore();

		// Outer crisp frame border
		p.setPen(QPen(Alpha(cDivider, 180), 1.2));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(QRectF(outer).adjusted(0.5, 0.5, -0.5, -0.5), 14.0, 14.0);
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		auto hit = -1;
		for (auto i = 0; i != int(_zones.size()); ++i) {
			if (_zones[i].rect.contains(e->pos())) {
				hit = i;
				break;
			}
		}
		if (hit != _hoveredZone) {
			_hoveredZone = hit;
			update();
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) {
			return;
		}
		for (const auto &z : _zones) {
			if (z.rect.contains(e->pos())) {
				_selected = z.element;
				update();
				if (_onPick) {
					_onPick(z.element);
				}
				return;
			}
		}
	}

	void leaveEventHook(QEvent *) override {
		_hoveredZone = -1;
		update();
	}

private:
	ThreadKey _threadKey;
	QString _chatTitle;
	Fn<void(ThemeElement)> _onPick;
	std::vector<HitZone> _zones;
	ThemeElement _selected = ThemeElement::OutgoingBubble;
	bool _previewGlobalOnly = false;
	bool _profileMode = false;
	int _hoveredZone = -1;
};

} // namespace

void ShowCustomizerBox(
		not_null<Window::SessionController*> controller,
		ThreadKey initialThread,
		QString initialTitle) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(kCustomizerWidth);
		box->setTitle(rpl::single(initialThread.empty()
			? u"Appearance & Liquid Glass"_q
			: u"Customize: %1"_q.arg(initialTitle.isEmpty() ? initialThread.id() : initialTitle)));

		struct UiState {
			QString activeTab = u"backgrounds"_q;
			bool scopePerThread = false;
			QString bubbleTarget = u"all"_q;
			ThemeElement selectedElement = ThemeElement::Accent;
			LivePreviewWidget *preview = nullptr;
			ComposeFxOverlay *previewFx = nullptr;
			ChipStrip *tabStrip = nullptr;
			Ui::VerticalLayout *bodyHost = nullptr;
			Fn<void()> rebuildBody;
		};
		const auto st = box->lifetime().make_state<UiState>();
		st->scopePerThread = !initialThread.empty();

		const auto content = box->verticalLayout();

		// 1. Live Interactive Mini-Telegram Preview (pinned at top)
		st->preview = content->add(object_ptr<LivePreviewWidget>(
			content,
			initialThread,
			initialTitle,
			[=](ThemeElement el) {
				st->selectedElement = el;
				if (st->activeTab != u"colors"_q) {
					st->activeTab = u"colors"_q;
					if (st->tabStrip) {
						st->tabStrip->setSelected(u"colors"_q);
					}
				}
				if (st->rebuildBody) {
					st->rebuildBody();
				}
			}));
		st->preview->setPreviewScopeGlobal(!st->scopePerThread);
		st->previewFx = Ui::CreateChild<ComposeFxOverlay>(st->preview);

		// 1b. Preview Mode Switch (Chat + Notes vs Profile & Controls)
		content->add(object_ptr<ChipStrip>(
			content,
			std::vector<ChipItem>{
				{ u"chat"_q, u"Preview: Chat & Notes"_q, std::nullopt },
				{ u"profile"_q, u"Preview: Profile & Menus"_q, std::nullopt },
			},
			u"chat"_q,
			[=](QString m) {
				if (st->preview) {
					st->preview->setProfileMode(m == u"profile"_q);
				}
			},
			false));

		// 2. Main Tab Strip
		st->tabStrip = content->add(object_ptr<ChipStrip>(
			content,
			std::vector<ChipItem>{
				{ u"backgrounds"_q, u"Backgrounds"_q, std::nullopt },
				{ u"messages"_q, u"Messages & Glass"_q, std::nullopt },
				{ u"colors"_q, u"Colors & Presets"_q, std::nullopt },
				{ u"fx"_q, u"FX & Anim"_q, std::nullopt },
				{ u"voice"_q, u"Voice & Menus"_q, std::nullopt },
				{ u"notes"_q, u"Notes"_q, std::nullopt },
				{ u"profiles"_q, u"Profiles"_q, std::nullopt },
			},
			st->activeTab,
			[=](QString tab) {
				st->activeTab = std::move(tab);
				if (st->rebuildBody) {
					st->rebuildBody();
				}
			},
			false));

		Ui::AddDivider(content);
		st->bodyHost = content->add(object_ptr<Ui::VerticalLayout>(content));

		const auto refreshAll = [=](bool applyPal = false, bool immediatePal = false) {
			NotifyChanged(applyPal, immediatePal);
			if (st->preview) {
				st->preview->update();
			}
		};

		const auto activeBgPtr = [=]() -> BackgroundConfig & {
			auto &cur = Current();
			if (st->scopePerThread && !initialThread.empty()) {
				return cur.threadBackgrounds[initialThread.id()];
			}
			return cur.globalBackground;
		};

		const auto activeBubblePtr = [=]() -> BubbleStyle & {
			auto &b = Current().bubbles;
			if (st->bubbleTarget == u"outgoing"_q) {
				return b.outgoing;
			} else if (st->bubbleTarget == u"channel"_q) {
				return b.channel;
			}
			return b.incoming;
		};

		st->rebuildBody = [=] {
			while (st->bodyHost->count() > 0) {
				delete st->bodyHost->widgetAt(0);
			}
			const auto host = st->bodyHost;

			// ================================================================
			// TAB 1: BACKGROUNDS (Static / GIF / Video + Filters + Per-Thread)
			// ================================================================
			if (st->activeTab == u"backgrounds"_q) {
				if (!initialThread.empty()) {
					const auto threadDesc = initialThread.hasTopic()
						? u"This Topic (%1)"_q.arg(initialTitle.isEmpty() ? initialThread.id() : initialTitle)
						: u"This Chat (%1)"_q.arg(initialTitle.isEmpty() ? initialThread.id() : initialTitle);
					host->add(object_ptr<ChipStrip>(
						host,
						std::vector<ChipItem>{
							{ u"thread"_q, threadDesc, std::nullopt },
							{ u"global"_q, u"Global (All Chats)"_q, std::nullopt },
						},
						st->scopePerThread ? u"thread"_q : u"global"_q,
						[=](QString sc) {
							st->scopePerThread = (sc == u"thread"_q);
							if (st->preview) {
								st->preview->setPreviewScopeGlobal(!st->scopePerThread);
							}
							st->rebuildBody();
						}));
				}

				auto &bg = activeBgPtr();
				const auto statusText = bg.active()
					? u"%1 (%2)"_q
						.arg(QFileInfo(bg.path).fileName())
						.arg(bg.type == BackgroundType::Video
							? u"Video"_q
							: (bg.type == BackgroundType::Gif ? u"GIF / Animated"_q : u"Image"_q))
					: u"No custom background set (using default)"_q;
				Ui::AddSubsectionTitle(host, rpl::single(statusText));

				host->add(object_ptr<ChipStrip>(
					host,
					std::vector<ChipItem>{
						{ u"pick"_q, u"Choose Image / GIF / Video…"_q, std::nullopt },
						{ u"clear"_q, u"Clear Background"_q, std::nullopt },
						{ u"pause"_q, bg.paused ? u"Resume Animation"_q : u"Pause Animation"_q, std::nullopt },
					},
					QString(),
					[=](QString act) {
						if (act == u"pick"_q) {
							const auto file = QFileDialog::getOpenFileName(
								box->window(),
								u"Choose Background (Image, GIF, Video)"_q,
								QString(),
								u"Media (*.png *.jpg *.jpeg *.webp *.bmp *.gif *.mp4 *.webm *.mov *.mkv *.m4v);;All Files (*)"_q);
							if (!file.isEmpty()) {
								const auto imported = ImportBackgroundFile(file);
								if (!imported.isEmpty()) {
									auto &target = activeBgPtr();
									target.path = imported;
									target.type = DetectBackgroundType(imported);
									target.paused = false;
									if (st->scopePerThread && !initialThread.empty() && !initialTitle.isEmpty()) {
										Current().threadLabels[initialThread.id()] = initialTitle;
									}
									refreshAll(false);
									st->rebuildBody();
								}
							}
						} else if (act == u"clear"_q) {
							if (st->scopePerThread && !initialThread.empty()) {
								Current().threadBackgrounds.erase(initialThread.id());
								Current().threadLabels.erase(initialThread.id());
							} else {
								Current().globalBackground = BackgroundConfig();
							}
							refreshAll(false);
							st->rebuildBody();
						} else if (act == u"pause"_q) {
							auto &target = activeBgPtr();
							target.paused = !target.paused;
							refreshAll(false);
							st->rebuildBody();
						}
					}));

				// Fit mode
				host->add(object_ptr<ChipStrip>(
					host,
					std::vector<ChipItem>{
						{ u"0"_q, u"Fit: Cover"_q, std::nullopt },
						{ u"1"_q, u"Fit: Contain"_q, std::nullopt },
						{ u"2"_q, u"Fit: Tile"_q, std::nullopt },
					},
					QString::number(int(bg.fit)),
					[=](QString v) {
						activeBgPtr().fit = BackgroundFit(v.toInt());
						refreshAll(false);
					}));

				// Filter sliders
				host->add(object_ptr<SliderRow>(
					host, u"Brightness"_q, -100, 100, bg.brightness,
					[](int v) { return u"%1%2"_q.arg(v > 0 ? u"+"_q : QString()).arg(v); },
					[=](int v) { activeBgPtr().brightness = v; refreshAll(false); }));

				host->add(object_ptr<SliderRow>(
					host, u"Contrast"_q, -100, 100, bg.contrast,
					[](int v) { return u"%1%2"_q.arg(v > 0 ? u"+"_q : QString()).arg(v); },
					[=](int v) { activeBgPtr().contrast = v; refreshAll(false); }));

				host->add(object_ptr<SliderRow>(
					host, u"Saturation"_q, -100, 100, bg.saturation,
					[](int v) { return u"%1%2"_q.arg(v > 0 ? u"+"_q : QString()).arg(v); },
					[=](int v) { activeBgPtr().saturation = v; refreshAll(false); }));

				host->add(object_ptr<SliderRow>(
					host, u"Blur"_q, 0, 60, bg.blur,
					[](int v) { return u"%1 px"_q.arg(v); },
					[=](int v) { activeBgPtr().blur = v; refreshAll(false); }));

				host->add(object_ptr<SliderRow>(
					host, u"Glow / Bloom"_q, 0, 100, bg.glow,
					[](int v) { return u"%1%"_q.arg(v); },
					[=](int v) { activeBgPtr().glow = v; refreshAll(false); }));

				host->add(object_ptr<SliderRow>(
					host, u"Vignette"_q, 0, 100, bg.vignette,
					[](int v) { return u"%1%"_q.arg(v); },
					[=](int v) { activeBgPtr().vignette = v; refreshAll(false); }));

				host->add(object_ptr<SliderRow>(
					host, u"Tint Overlay Opacity"_q, 0, 100, bg.tintOpacity,
					[](int v) { return u"%1%"_q.arg(v); },
					[=](int v) { activeBgPtr().tintOpacity = v; refreshAll(false); }));

				host->add(object_ptr<ColorSwatchRow>(
					host, u"Tint Color"_q, bg.tintColor, false,
					[=](QColor c) { activeBgPtr().tintColor = c; refreshAll(false); }));

				if (bg.type == BackgroundType::Gif || bg.type == BackgroundType::Video) {
					host->add(object_ptr<SliderRow>(
						host, u"Playback Speed"_q, 25, 200, int(std::round(bg.speed * 100.0)),
						[](int v) { return u"%1x"_q.arg(v / 100.0, 0, 'f', 2); },
						[=](int v) { activeBgPtr().speed = v / 100.0; refreshAll(false); }));
				}

				// List existing per-chat / per-topic custom overrides
				if (!Current().threadBackgrounds.empty()) {
					Ui::AddDivider(host);
					Ui::AddSubsectionTitle(host, rpl::single(u"Custom Chat / Topic Backgrounds"_q));
					auto overrideChips = std::vector<ChipItem>();
					for (const auto &[tid, tbg] : Current().threadBackgrounds) {
						if (!tbg.active()) {
							continue;
						}
						const auto lit = Current().threadLabels.find(tid);
						const auto name = (lit != end(Current().threadLabels) && !lit->second.isEmpty())
							? lit->second
							: tid;
						overrideChips.push_back({ tid, u"× "_q + name, std::nullopt });
					}
					host->add(object_ptr<ChipStrip>(
						host,
						std::move(overrideChips),
						QString(),
						[=](QString tid) {
							Current().threadBackgrounds.erase(tid);
							Current().threadLabels.erase(tid);
							refreshAll(false);
							st->rebuildBody();
						}));
				}
			}

			// ================================================================
			// TAB 2: MESSAGES & LIQUID GLASS
			// ================================================================
			else if (st->activeTab == u"messages"_q) {
				auto &bubbles = Current().bubbles;
				if (bubbles.unifyAll && st->bubbleTarget != u"all"_q) {
					st->bubbleTarget = u"all"_q;
				}
				host->add(object_ptr<ChipStrip>(
					host,
					std::vector<ChipItem>{
						{ u"all"_q, u"All Messages (Unified)"_q, std::nullopt },
						{ u"incoming"_q, u"Incoming"_q, std::nullopt },
						{ u"outgoing"_q, u"Outgoing"_q, std::nullopt },
						{ u"channel"_q, u"Channels"_q, std::nullopt },
					},
					bubbles.unifyAll ? u"all"_q : st->bubbleTarget,
					[=](QString t) {
						st->bubbleTarget = t;
						Current().bubbles.unifyAll = (t == u"all"_q);
						refreshAll(false);
						st->rebuildBody();
					}));

				auto &bs = activeBubblePtr();
				Ui::AddSubsectionTitle(host, rpl::single(u"Bubble Visual Style"_q));
				host->add(object_ptr<ChipStrip>(
					host,
					std::vector<ChipItem>{
						{ u"0"_q, BubbleModeName(BubbleStyleMode::Default), std::nullopt },
						{ u"1"_q, BubbleModeName(BubbleStyleMode::LiquidGlass), std::nullopt },
						{ u"2"_q, BubbleModeName(BubbleStyleMode::FrostedGlass), std::nullopt },
						{ u"3"_q, BubbleModeName(BubbleStyleMode::OutlineNeon), std::nullopt },
						{ u"4"_q, BubbleModeName(BubbleStyleMode::GradientGlow), std::nullopt },
						{ u"5"_q, BubbleModeName(BubbleStyleMode::SolidCustom), std::nullopt },
					},
					QString::number(int(bs.mode)),
					[=](QString v) {
						activeBubblePtr().mode = BubbleStyleMode(v.toInt());
						refreshAll(false);
						st->rebuildBody();
					}));

				if (bs.mode != BubbleStyleMode::Default) {
					host->add(object_ptr<SliderRow>(
						host, u"Bubble Opacity"_q, 10, 100, bs.opacity,
						[](int v) { return u"%1%"_q.arg(v); },
						[=](int v) { activeBubblePtr().opacity = v; refreshAll(false); }));

					host->add(object_ptr<SliderRow>(
						host, u"Corner Radius"_q, 0, 24, bs.radius,
						[](int v) { return u"%1 px"_q.arg(v); },
						[=](int v) { activeBubblePtr().radius = v; refreshAll(false); }));

					host->add(object_ptr<SliderRow>(
						host, u"Glass Frost Blur"_q, 0, 100, bs.glassBlur,
						[](int v) { return u"%1%"_q.arg(v); },
						[=](int v) { activeBubblePtr().glassBlur = v; refreshAll(false); }));

					host->add(object_ptr<SliderRow>(
						host, u"Specular Highlight"_q, 0, 100, bs.specular,
						[](int v) { return u"%1%"_q.arg(v); },
						[=](int v) { activeBubblePtr().specular = v; refreshAll(false); }));

					host->add(object_ptr<SliderRow>(
						host, u"Glass / Neon Border Width"_q, 0, 3, bs.borderWidth,
						[](int v) { return u"%1 px"_q.arg(v); },
						[=](int v) { activeBubblePtr().borderWidth = v; refreshAll(false); }));

					host->add(object_ptr<SliderRow>(
						host, u"Shadow / Glow Intensity"_q, 0, 100, bs.shadow,
						[](int v) { return u"%1%"_q.arg(v); },
						[=](int v) { activeBubblePtr().shadow = v; refreshAll(false); }));

					const auto customColBtn = host->add(
						object_ptr<Ui::SettingsButton>(
							host,
							rpl::single(u"Use Custom Bubble Colors"_q),
							st::settingsButtonNoIcon));
					customColBtn->toggleOn(rpl::single(bs.useCustomColors));
					customColBtn->toggledChanges(
					) | rpl::on_next([=](bool on) {
						activeBubblePtr().useCustomColors = on;
						refreshAll(false);
						st->rebuildBody();
					}, customColBtn->lifetime());

					if (bs.useCustomColors) {
						host->add(object_ptr<ColorSwatchRow>(
							host, u"Primary Fill Color"_q, bs.fillColor1, false,
							[=](QColor c) { activeBubblePtr().fillColor1 = c; refreshAll(false); }));
						host->add(object_ptr<ColorSwatchRow>(
							host, u"Secondary / Gradient Color"_q, bs.fillColor2, false,
							[=](QColor c) { activeBubblePtr().fillColor2 = c; refreshAll(false); }));
						host->add(object_ptr<ColorSwatchRow>(
							host, u"Border / Neon Color"_q, bs.borderColor, true,
							[=](QColor c) { activeBubblePtr().borderColor = c; refreshAll(false); }));
					}
				}
			}

			// ================================================================
			// TAB 3: COLORS & PRESETS (Click-to-Paint Visual Theme Studio)
			// ================================================================
			else if (st->activeTab == u"colors"_q) {
				Ui::AddSubsectionTitle(host, rpl::single(u"Curated Styles (One-Click)"_q));
				auto presetChips = std::vector<ChipItem>();
				for (const auto &pr : BuiltInPresets()) {
					presetChips.push_back({ pr.id, pr.name, pr.palette.accent });
				}
				host->add(object_ptr<ChipStrip>(
					host,
					std::move(presetChips),
					Current().palette.activePreset,
					[=](QString pid) {
						ApplyPreset(pid);
						if (st->preview) {
							st->preview->update();
						}
						st->rebuildBody();
					}));

				auto &pal = Current().palette;
				const auto enablePal = host->add(
					object_ptr<Ui::SettingsButton>(
						host,
						rpl::single(u"Enable Custom Color Palette"_q),
						st::settingsButtonNoIcon));
				enablePal->toggleOn(rpl::single(pal.enabled));
				enablePal->toggledChanges(
				) | rpl::on_next([=](bool on) {
					Current().palette.enabled = on;
					if (on) {
						refreshAll(true);
					} else {
						Window::Theme::ResetToSomeDefault();
						refreshAll(false);
					}
					st->rebuildBody();
				}, enablePal->lifetime());

				Ui::AddSubsectionTitle(host, rpl::single(u"Pick Any Element (or click preview above)"_q));
				auto elChips = std::vector<ChipItem>();
				for (auto i = 0; i != int(ThemeElement::Count); ++i) {
					const auto el = ThemeElement(i);
					elChips.push_back({
						QString::number(i),
						ElementName(el),
						Current().palette.colorOf(el),
					});
				}
				host->add(object_ptr<ChipStrip>(
					host,
					std::move(elChips),
					QString::number(int(st->selectedElement)),
					[=](QString idx) {
						st->selectedElement = ThemeElement(idx.toInt());
						if (st->preview) {
							st->preview->setSelectedElement(st->selectedElement);
						}
						st->rebuildBody();
					}));

				const auto curEl = st->selectedElement;
				const auto curColor = Current().palette.colorOf(curEl);
				const auto setElColor = [=](const QColor &c) {
					auto &p = Current().palette;
					p.enabled = true;
					p.activePreset = u"Custom"_q;
					p.setColorOf(curEl, c);
					if (curEl == ThemeElement::WindowBg) {
						p.dark = IsDarkColor(c);
					}
					refreshAll(true);
				};

				host->add(object_ptr<ColorSwatchRow>(
					host,
					u"Color: "_q + ElementName(curEl),
					curColor,
					false,
					[=](QColor c) {
						setElColor(c);
						st->rebuildBody();
					}));

				int h = 0, sVal = 0, lVal = 0;
				curColor.getHsl(&h, &sVal, &lVal);
				if (h < 0) {
					h = 0;
				}
				host->add(object_ptr<SliderRow>(
					host, u"Hue"_q, 0, 359, h,
					[](int v) { return u"%1°"_q.arg(v); },
					[=](int nh) {
						auto c = Current().palette.colorOf(curEl);
						int oh = 0, os = 0, ol = 0;
						c.getHsl(&oh, &os, &ol);
						c.setHsl(nh, std::max(os, 12), ol);
						setElColor(c);
					}));
				host->add(object_ptr<SliderRow>(
					host, u"Saturation"_q, 0, 255, sVal,
					[](int v) { return u"%1%"_q.arg(int(std::round(v * 100.0 / 255.0))); },
					[=](int ns) {
						auto c = Current().palette.colorOf(curEl);
						int oh = 0, os = 0, ol = 0;
						c.getHsl(&oh, &os, &ol);
						c.setHsl(std::max(oh, 0), ns, ol);
						setElColor(c);
					}));
				host->add(object_ptr<SliderRow>(
					host, u"Lightness"_q, 0, 255, lVal,
					[](int v) { return u"%1%"_q.arg(int(std::round(v * 100.0 / 255.0))); },
					[=](int nl) {
						auto c = Current().palette.colorOf(curEl);
						int oh = 0, os = 0, ol = 0;
						c.getHsl(&oh, &os, &ol);
						c.setHsl(std::max(oh, 0), os, nl);
						setElColor(c);
					}));

				Ui::AddDivider(host);
				host->add(object_ptr<ChipStrip>(
					host,
					std::vector<ChipItem>{
						{ u"export"_q, u"Export .xotheme…"_q, std::nullopt },
						{ u"import"_q, u"Import .xotheme…"_q, std::nullopt },
						{ u"reset"_q, u"Reset Everything"_q, std::nullopt },
					},
					QString(),
					[=](QString act) {
						if (act == u"export"_q) {
							const auto p = QFileDialog::getSaveFileName(
								box->window(),
								u"Export xogram Theme"_q,
								u"my_style.xotheme"_q,
								u"xogram Theme (*.xotheme *.json)"_q);
							if (!p.isEmpty()) {
								QString err;
								if (ExportThemeFile(p, &err)) {
									Ui::Toast::Show(u"Theme exported"_q);
								} else {
									Ui::Toast::Show(err);
								}
							}
						} else if (act == u"import"_q) {
							const auto p = QFileDialog::getOpenFileName(
								box->window(),
								u"Import xogram Theme"_q,
								QString(),
								u"xogram Theme (*.xotheme *.json)"_q);
							if (!p.isEmpty()) {
								QString err;
								if (ImportThemeFile(p, &err)) {
									Ui::Toast::Show(u"Theme imported"_q);
									if (st->preview) {
										st->preview->update();
									}
									st->rebuildBody();
								} else {
									Ui::Toast::Show(err);
								}
							}
						} else if (act == u"reset"_q) {
							ResetToDefault();
							if (st->preview) {
								st->preview->update();
							}
							st->rebuildBody();
							Ui::Toast::Show(u"Reset to default appearance"_q);
						}
					}));
			}

			// ================================================================
			// TAB 4: NOTES TRANSPARENCY & STYLE SYNC
			// ================================================================
			else if (st->activeTab == u"notes"_q) {
				auto &n = Current().notes;
				const auto syncBtn = host->add(
					object_ptr<Ui::SettingsButton>(
						host,
						rpl::single(u"Sync Notes style with app theme & glass"_q),
						st::settingsButtonNoIcon));
				syncBtn->toggleOn(rpl::single(n.syncWithTheme));
				syncBtn->toggledChanges(
				) | rpl::on_next([=](bool on) {
					Current().notes.syncWithTheme = on;
					refreshAll(false);
					st->rebuildBody();
				}, syncBtn->lifetime());

				if (n.syncWithTheme) {
					const auto overrideBtn = host->add(
						object_ptr<Ui::SettingsButton>(
							host,
							rpl::single(u"Override Notes' own theme preset (unified Telegram look)"_q),
							st::settingsButtonNoIcon));
					overrideBtn->toggleOn(rpl::single(n.overrideNotesTheme));
					overrideBtn->toggledChanges(
					) | rpl::on_next([=](bool on) {
						Current().notes.overrideNotesTheme = on;
						refreshAll(false);
						st->rebuildBody();
					}, overrideBtn->lifetime());
				}

				const auto transBtn = host->add(
					object_ptr<Ui::SettingsButton>(
						host,
						rpl::single(u"Translucent glass Notes background"_q),
						st::settingsButtonNoIcon));
				transBtn->toggleOn(rpl::single(n.transparent));
				transBtn->toggledChanges(
				) | rpl::on_next([=](bool on) {
					Current().notes.transparent = on;
					refreshAll(false);
					st->rebuildBody();
				}, transBtn->lifetime());

				host->add(object_ptr<SliderRow>(
					host, u"Notes Surface Opacity"_q, 15, 100, n.opacity,
					[](int v) { return u"%1%"_q.arg(v); },
					[=](int v) { Current().notes.opacity = v; refreshAll(false); }));

				host->add(object_ptr<SliderRow>(
					host, u"Notes Sidebar Opacity"_q, 15, 100, n.sidebarOpacity,
					[](int v) { return u"%1%"_q.arg(v); },
					[=](int v) { Current().notes.sidebarOpacity = v; refreshAll(false); }));

				host->add(object_ptr<SliderRow>(
					host, u"Notes Glass Blur"_q, 0, 100, n.glassBlur,
					[](int v) { return u"%1%"_q.arg(v); },
					[=](int v) { Current().notes.glassBlur = v; refreshAll(false); }));

				const auto customNotesBtn = host->add(
					object_ptr<Ui::SettingsButton>(
						host,
						rpl::single(u"Custom Notes Colors (override sync)"_q),
						st::settingsButtonNoIcon));
				customNotesBtn->toggleOn(rpl::single(n.customColors));
				customNotesBtn->toggledChanges(
				) | rpl::on_next([=](bool on) {
					Current().notes.customColors = on;
					refreshAll(false);
					st->rebuildBody();
				}, customNotesBtn->lifetime());

				if (n.customColors) {
					host->add(object_ptr<ColorSwatchRow>(
						host, u"Notes Surface Color"_q, n.surfaceColor, false,
						[=](QColor c) { Current().notes.surfaceColor = c; refreshAll(false); }));
					host->add(object_ptr<ColorSwatchRow>(
						host, u"Notes Sidebar Color"_q, n.sidebarColor, false,
						[=](QColor c) { Current().notes.sidebarColor = c; refreshAll(false); }));
					host->add(object_ptr<ColorSwatchRow>(
						host, u"Notes Accent Color"_q, n.accentColor, false,
						[=](QColor c) { Current().notes.accentColor = c; refreshAll(false); }));
					host->add(object_ptr<ColorSwatchRow>(
						host, u"Notes Text Color"_q, n.textColor, false,
						[=](QColor c) { Current().notes.textColor = c; refreshAll(false); }));
				}
			}

			// ================================================================
			// TAB 5: VISUAL PROFILES (.xoprofile Save / Switch / Export / Import)
			// ================================================================
			else if (st->activeTab == u"profiles"_q) {
				Ui::AddSubsectionTitle(host, rpl::single(u"Save Current Look as Profile"_q));
				Ui::AddDividerText(
					host,
					rpl::single(u"Profiles save your colors, Liquid Glass bubbles, Notes style, "
						"and global wallpaper together. Export as .xoprofile to share with friends!"_q));

				const auto nameField = host->add(
					object_ptr<Ui::InputField>(
						host,
						st::defaultInputField,
						rpl::single(u"Profile name (e.g. Night Cyber, Clean Work…)"_q),
						QString()),
					st::boxRowPadding);

				host->add(object_ptr<ChipStrip>(
					host,
					std::vector<ChipItem>{
						{ u"save"_q, u"Save Current Profile"_q, std::nullopt },
						{ u"import"_q, u"Import .xoprofile / .xotheme…"_q, std::nullopt },
					},
					QString(),
					[=](QString act) {
						if (act == u"save"_q) {
							auto name = nameField->getLastText().trimmed();
							if (name.isEmpty()) {
								name = Current().palette.activePreset.isEmpty()
									? u"My Profile"_q
									: Current().palette.activePreset;
							}
							QString err;
							if (SaveProfile(name, &err)) {
								box->showToast(u"Saved profile \"%1\""_q.arg(name));
								st->rebuildBody();
							} else {
								box->showToast(err);
							}
						} else if (act == u"import"_q) {
							const auto file = QFileDialog::getOpenFileName(
								box->window(),
								u"Import xogram Profile or Theme"_q,
								QString(),
								u"xogram Profiles (*.xoprofile *.xotheme *.json);;All Files (*)"_q);
							if (!file.isEmpty()) {
								QString err;
								if (ImportProfileArchive(file, &err)) {
									box->showToast(u"Profile imported & applied!"_q);
									if (st->preview) {
										st->preview->update();
									}
									st->rebuildBody();
								} else {
									box->showToast(err);
								}
							}
						}
					}));

				Ui::AddDivider(host);
				const auto profiles = ListProfiles();
				Ui::AddSubsectionTitle(
					host,
					rpl::single(u"Saved Profiles (%1)"_q.arg(profiles.size())));
				if (profiles.empty()) {
					Ui::AddDividerText(
						host,
						rpl::single(u"No saved profiles yet. Customize your look and tap Save Current Profile above."_q));
				} else {
					for (const auto &prof : profiles) {
						const auto pid = prof.id;
						const auto pname = prof.name;
						const auto sub = u"%1 · %2%3"_q
							.arg(prof.presetName)
							.arg(prof.createdAt)
							.arg(prof.hasWallpaper ? u" · with wallpaper"_q : QString());
						Ui::AddDividerText(host, rpl::single(u"%1  (%2)"_q.arg(pname, sub)));
						host->add(object_ptr<ChipStrip>(
							host,
							std::vector<ChipItem>{
								{ u"apply"_q, u"Apply"_q, std::nullopt },
								{ u"export"_q, u"Export .xoprofile"_q, std::nullopt },
								{ u"delete"_q, u"Delete"_q, std::nullopt },
							},
							QString(),
							[=](QString act) {
								if (act == u"apply"_q) {
									QString err;
									if (ApplyProfile(pid, &err)) {
										box->showToast(u"Switched to \"%1\""_q.arg(pname));
										if (st->preview) {
											st->preview->update();
										}
									} else {
										box->showToast(err);
									}
								} else if (act == u"export"_q) {
									const auto dest = QFileDialog::getSaveFileName(
										box->window(),
										u"Export Visual Profile"_q,
										pname + u".xoprofile"_q,
										u"xogram Profile (*.xoprofile)"_q);
									if (!dest.isEmpty()) {
										QString err;
										if (ExportProfileArchive(pid, dest, &err)) {
											box->showToast(u"Exported %1"_q.arg(QFileInfo(dest).fileName()));
										} else {
											box->showToast(err);
										}
									}
								} else if (act == u"delete"_q) {
									if (DeleteProfile(pid)) {
										box->showToast(u"Deleted \"%1\""_q.arg(pname));
										st->rebuildBody();
									}
								}
							}));
					}
				}
			}

			// ================================================================
			// TAB 4: TYPING / DELETING / SENDING VISUAL FX (Client-Side Only)
			// ================================================================
			else if (st->activeTab == u"fx"_q) {
				auto &fx = Current().composeFx;
				Ui::AddSubsectionTitle(host, rpl::single(u"Visual FX & Custom Particle Studio"_q));
				Ui::AddDividerText(
					host,
					rpl::single(u"Purely local 60 FPS animations inside xogram — never edits your messages. Pick any of 14 presets or load your own PNG/WebP/GIF sprites!"_q));

				const auto enableBtn = host->add(
					object_ptr<Ui::SettingsButton>(
						host,
						rpl::single(u"Enable Client-Side Visual FX"_q),
						st::settingsButtonNoIcon));
				enableBtn->toggleOn(rpl::single(fx.enabled));
				enableBtn->toggledChanges(
				) | rpl::on_next([=](bool on) {
					Current().composeFx.enabled = on;
					refreshAll(false);
					st->rebuildBody();
				}, enableBtn->lifetime());

				if (fx.enabled) {
					Ui::AddSubsectionTitle(host, rpl::single(u"Visual Style Presets (14 + Custom Image)"_q));
					const auto presetKey = QString::number(int(fx.preset));
					host->add(object_ptr<ChipStrip>(
						host,
						std::vector<ChipItem>{
							{ u"1"_q, u"Cyber Neon"_q, std::nullopt },
							{ u"2"_q, u"Glitch"_q, std::nullopt },
							{ u"3"_q, u"Anime Sakura"_q, std::nullopt },
							{ u"4"_q, u"Matrix Rain"_q, std::nullopt },
							{ u"5"_q, u"Ember Fire"_q, std::nullopt },
							{ u"6"_q, u"Liquid Glass"_q, std::nullopt },
							{ u"7"_q, u"Lightning"_q, std::nullopt },
							{ u"8"_q, u"Pixel 8-Bit"_q, std::nullopt },
							{ u"9"_q, u"Galaxy"_q, std::nullopt },
							{ u"10"_q, u"Snowfall"_q, std::nullopt },
							{ u"11"_q, u"Neon Hearts"_q, std::nullopt },
							{ u"12"_q, u"Confetti"_q, std::nullopt },
							{ u"13"_q, u"Ink Splash"_q, std::nullopt },
							{ u"14"_q, u"Custom Image"_q, std::nullopt },
							{ u"0"_q, u"Off"_q, std::nullopt },
						},
						presetKey,
						[=](QString id) {
							Current().composeFx.preset = ComposeFxPreset(id.toInt());
							refreshAll(false);
							if (st->previewFx && st->preview) {
								const auto r = st->preview->rect();
								st->previewFx->triggerSend(
									QPointF(r.width() * 0.62, r.height() - 28.0),
									QRectF(r.width() * 0.25, r.height() - 36.0, r.width() * 0.42, 24.0));
							}
							if (id == u"14"_q) {
								st->rebuildBody();
							}
						},
						true));

					Ui::AddSubsectionTitle(host, rpl::single(u"Live Preview (Watch Top Box)"_q));
					host->add(object_ptr<ChipStrip>(
						host,
						std::vector<ChipItem>{
							{ u"type"_q, u"Test Typing"_q, std::nullopt },
							{ u"del"_q, u"Test Backspace"_q, std::nullopt },
							{ u"send"_q, u"Test Send Burst"_q, std::nullopt },
							{ u"click"_q, u"Test Click"_q, std::nullopt },
						},
						QString(),
						[=](QString act) {
							if (!st->previewFx || !st->preview) return;
							const auto r = st->preview->rect();
							if (act == u"type"_q) {
								st->previewFx->triggerType(QPointF(r.width() * 0.45, r.height() - 26.0));
							} else if (act == u"del"_q) {
								st->previewFx->triggerDelete(QPointF(r.width() * 0.45, r.height() - 26.0));
							} else if (act == u"send"_q) {
								st->previewFx->triggerSend(
									QPointF(r.width() * 0.62, r.height() - 28.0),
									QRectF(r.width() * 0.25, r.height() - 36.0, r.width() * 0.42, 24.0));
							} else if (act == u"click"_q) {
								const bool prev = Current().composeFx.onClickRipple;
								Current().composeFx.onClickRipple = true;
								st->previewFx->triggerClick(QPointF(r.width() * 0.50, r.height() * 0.48));
								Current().composeFx.onClickRipple = prev;
							}
						},
						false));

					// Custom Image Particle Studio (load PNG/WebP/JPG/GIF sprites!)
					Ui::AddSubsectionTitle(host, rpl::single(u"Custom Image Particles (PNG / WebP / GIF)"_q));
					const auto pickSprite = [=](const QString &title, QString *field, bool switchToCustom) {
						const auto path = QFileDialog::getOpenFileName(
							box->window(),
							title,
							QString(),
							u"Images (*.png *.webp *.jpg *.jpeg *.gif);;All Files (*)"_q);
						if (!path.isEmpty()) {
							const auto saved = ImportBackgroundFile(path);
							*field = saved.isEmpty() ? path : saved;
							if (switchToCustom) {
								Current().composeFx.preset = ComposeFxPreset::CustomImage;
							}
							refreshAll(false);
							st->rebuildBody();
							if (st->previewFx && st->preview) {
								const auto r = st->preview->rect();
								st->previewFx->triggerType(QPointF(r.width() * 0.45, r.height() - 26.0));
							}
						}
					};
					const auto typeImgLabel = fx.customTypeImage.isEmpty()
						? u"Typing Sprite: Not set (click to load)"_q
						: u"Typing Sprite: "_q + QFileInfo(fx.customTypeImage).fileName();
					host->add(object_ptr<Ui::SettingsButton>(
						host, rpl::single(typeImgLabel), st::settingsButtonNoIcon)
					)->setClickedCallback([=] {
						pickSprite(u"Pick Typing Particle Image"_q, &Current().composeFx.customTypeImage, true);
					});

					const auto delImgLabel = fx.customDeleteImage.isEmpty()
						? u"Delete Sprite: Same as Typing (optional)"_q
						: u"Delete Sprite: "_q + QFileInfo(fx.customDeleteImage).fileName();
					host->add(object_ptr<Ui::SettingsButton>(
						host, rpl::single(delImgLabel), st::settingsButtonNoIcon)
					)->setClickedCallback([=] {
						pickSprite(u"Pick Delete Particle Image"_q, &Current().composeFx.customDeleteImage, false);
						Current().composeFx.deleteStyle = DeleteFxStyle::CustomImage;
						refreshAll(false);
					});

					const auto sendImgLabel = fx.customSendImage.isEmpty()
						? u"Send Burst Sprite: Same as Typing (optional)"_q
						: u"Send Burst Sprite: "_q + QFileInfo(fx.customSendImage).fileName();
					host->add(object_ptr<Ui::SettingsButton>(
						host, rpl::single(sendImgLabel), st::settingsButtonNoIcon)
					)->setClickedCallback([=] {
						pickSprite(u"Pick Send Burst Image"_q, &Current().composeFx.customSendImage, true);
					});

					if (fx.preset == ComposeFxPreset::CustomImage
						|| fx.deleteStyle == DeleteFxStyle::CustomImage
						|| !fx.customTypeImage.isEmpty()) {
						host->add(object_ptr<SliderRow>(
							host, u"Custom Sprite Size"_q, 10, 72, fx.customSpriteSize,
							[](int v) { return u"%1 px"_q.arg(v); },
							[=](int v) { Current().composeFx.customSpriteSize = v; refreshAll(false); }));

						host->add(object_ptr<SliderRow>(
							host, u"Sprites per Keystroke"_q, 1, 14, fx.customParticleCount,
							[](int v) { return QString::number(v); },
							[=](int v) { Current().composeFx.customParticleCount = v; refreshAll(false); }));

						host->add(object_ptr<SliderRow>(
							host, u"Sprite Gravity (-Float / +Fall)"_q, -220, 320, fx.customGravity,
							[](int v) { return v > 0 ? u"+%1"_q.arg(v) : QString::number(v); },
							[=](int v) { Current().composeFx.customGravity = v; refreshAll(false); }));

						host->add(object_ptr<SliderRow>(
							host, u"Sprite Spread Velocity"_q, 20, 280, fx.customSpread,
							[](int v) { return QString::number(v); },
							[=](int v) { Current().composeFx.customSpread = v; refreshAll(false); }));

						host->add(object_ptr<SliderRow>(
							host, u"Sprite Spin Speed"_q, 0, 420, fx.customSpin,
							[](int v) { return u"%1°/s"_q.arg(v); },
							[=](int v) { Current().composeFx.customSpin = v; refreshAll(false); }));
					}

					Ui::AddSubsectionTitle(host, rpl::single(u"Triggers & Extra Animations"_q));
					auto addFxSwitch = [&](const QString &label, bool cur, Fn<void(bool)> set) {
						const auto btn = host->add(object_ptr<Ui::SettingsButton>(
							host, rpl::single(label), st::settingsButtonNoIcon));
						btn->toggleOn(rpl::single(cur));
						btn->toggledChanges() | rpl::on_next([=](bool on) {
							set(on);
							refreshAll(false);
						}, btn->lifetime());
					};
					addFxSwitch(u"Animate Typing at Cursor"_q, fx.onType, [](bool on) { Current().composeFx.onType = on; });
					addFxSwitch(u"Animate Deleting / Backspace"_q, fx.onDelete, [](bool on) { Current().composeFx.onDelete = on; });
					addFxSwitch(u"Animate Message Send Burst"_q, fx.onSend, [](bool on) { Current().composeFx.onSend = on; });
					addFxSwitch(u"Typing Speed Combo HUD (x12 COMBO)"_q, fx.comboHud, [](bool on) { Current().composeFx.comboHud = on; });
					addFxSwitch(u"Click Ripple / Sprite Burst in Chat"_q, fx.onClickRipple, [](bool on) { Current().composeFx.onClickRipple = on; });

					Ui::AddSubsectionTitle(host, rpl::single(u"Backspace / Delete Effect"_q));
					host->add(object_ptr<ChipStrip>(
						host,
						std::vector<ChipItem>{
							{ u"1"_q, u"Shatter"_q, std::nullopt },
							{ u"2"_q, u"Glitch Tear"_q, std::nullopt },
							{ u"3"_q, u"Smoke Puff"_q, std::nullopt },
							{ u"4"_q, u"Implode"_q, std::nullopt },
							{ u"5"_q, u"Custom Image"_q, std::nullopt },
							{ u"0"_q, u"Match Preset"_q, std::nullopt },
							{ u"6"_q, u"Off"_q, std::nullopt },
						},
						QString::number(int(fx.deleteStyle)),
						[=](QString id) {
							Current().composeFx.deleteStyle = DeleteFxStyle(id.toInt());
							refreshAll(false);
							if (st->previewFx && st->preview) {
								const auto r = st->preview->rect();
								st->previewFx->triggerDelete(QPointF(r.width() * 0.45, r.height() - 26.0));
							}
						},
						true));

					Ui::AddSubsectionTitle(host, rpl::single(u"Tuning"_q));
					host->add(object_ptr<SliderRow>(
						host, u"Particle Intensity"_q, 20, 100, fx.intensity,
						[](int v) { return u"%1%"_q.arg(v); },
						[=](int v) { Current().composeFx.intensity = v; refreshAll(false); }));

					host->add(object_ptr<SliderRow>(
						host, u"Animation Speed"_q, 50, 200, fx.speed,
						[](int v) { return u"%1%"_q.arg(v); },
						[=](int v) { Current().composeFx.speed = v; refreshAll(false); }));

					addFxSwitch(u"Sync Effect Color with Theme Accent"_q, fx.useAccentColor, [](bool on) { Current().composeFx.useAccentColor = on; });

					// User-Saved Custom FX Presets
					Ui::AddSubsectionTitle(host, rpl::single(u"Save / Load Custom FX Presets"_q));
					const auto nameField = host->add(
						object_ptr<Ui::InputField>(
							host,
							st::defaultInputField,
							rpl::single(u"Preset name (e.g. My Anime Cat)..."_q)),
						QMargins(18, 4, 18, 6));
					host->add(object_ptr<Ui::SettingsButton>(
						host, rpl::single(u"+ Save Current FX as Custom Preset"_q), st::settingsButtonNoIcon)
					)->setClickedCallback([=] {
						const auto name = nameField->getLastText().trimmed();
						if (name.isEmpty()) {
							box->showToast(u"Enter a name for your FX preset first."_q);
							return;
						}
						const auto &cur = Current().composeFx;
						CustomFxPreset sp{
							.name = name,
							.preset = int(cur.preset),
							.deleteStyle = int(cur.deleteStyle),
							.intensity = cur.intensity,
							.speed = cur.speed,
							.useAccentColor = cur.useAccentColor,
							.customTypeImage = cur.customTypeImage,
							.customDeleteImage = cur.customDeleteImage,
							.customSendImage = cur.customSendImage,
							.customSpriteSize = cur.customSpriteSize,
							.customParticleCount = cur.customParticleCount,
							.customGravity = cur.customGravity,
							.customSpread = cur.customSpread,
							.customSpin = cur.customSpin,
							.customTintAccent = cur.customTintAccent,
						};
						auto &list = Current().composeFx.savedPresets;
						list.erase(std::remove_if(list.begin(), list.end(), [&](const CustomFxPreset &x) { return x.name == name; }), list.end());
						list.push_back(std::move(sp));
						refreshAll(false);
						box->showToast(u"Saved FX preset \"%1\""_q.arg(name));
						st->rebuildBody();
					});

					if (!fx.savedPresets.empty()) {
						std::vector<ChipItem> savedChips;
						for (int i = 0; i < int(fx.savedPresets.size()); ++i) {
							savedChips.push_back({ QString::number(i), fx.savedPresets[i].name, std::nullopt });
						}
						host->add(object_ptr<ChipStrip>(
							host,
							std::move(savedChips),
							QString(),
							[=](QString idxStr) {
								const int idx = idxStr.toInt();
								auto &cur = Current().composeFx;
								if (idx < 0 || idx >= int(cur.savedPresets.size())) return;
								const auto &sp = cur.savedPresets[idx];
								cur.preset = ComposeFxPreset(sp.preset);
								cur.deleteStyle = DeleteFxStyle(sp.deleteStyle);
								cur.intensity = sp.intensity;
								cur.speed = sp.speed;
								cur.useAccentColor = sp.useAccentColor;
								cur.customTypeImage = sp.customTypeImage;
								cur.customDeleteImage = sp.customDeleteImage;
								cur.customSendImage = sp.customSendImage;
								cur.customSpriteSize = sp.customSpriteSize;
								cur.customParticleCount = sp.customParticleCount;
								cur.customGravity = sp.customGravity;
								cur.customSpread = sp.customSpread;
								cur.customSpin = sp.customSpin;
								cur.customTintAccent = sp.customTintAccent;
								refreshAll(false);
								box->showToast(u"Applied FX preset \"%1\""_q.arg(sp.name));
								st->rebuildBody();
							},
							true));
					}
				}
			}

			// ================================================================
			// TAB: VOICE-TO-TEXT & CONTEXT MENUS
			// ================================================================
			if (st->activeTab == u"voice"_q) {
				auto &vcfg = Current().voiceUi;

				Ui::AddSubsectionTitle(
					host,
					rpl::single(u"Расшифровка ГС при отправке"_q));
				host->add(object_ptr<ChipStrip>(
					host,
					std::vector<ChipItem>{
						{ u"0"_q, u"Обычное ГС"_q, std::nullopt },
						{ u"1"_q, u"Только текст вместо ГС"_q, std::nullopt },
						{ u"2"_q, u"ГС + текст подписью"_q, std::nullopt },
					},
					QString::number(int(vcfg.outgoingVoiceMode)),
					[=](QString id) {
						Current().voiceUi.outgoingVoiceMode = OutgoingVoiceMode(std::clamp(id.toInt(), 0, 2));
						refreshAll(false);
						st->rebuildBody();
					},
					false));

				const auto sendImmBtn = host->add(object_ptr<Ui::SettingsButton>(
					host,
					rpl::single(u"Отправлять текст сразу (Shift — вставить в поле ввода)"_q),
					st::settingsButtonNoIcon));
				sendImmBtn->toggleOn(rpl::single(vcfg.outgoingVoiceSendImmediately));
				sendImmBtn->toggledChanges() | rpl::on_next([=](bool on) {
					Current().voiceUi.outgoingVoiceSendImmediately = on;
					refreshAll(false);
				}, sendImmBtn->lifetime());

				Ui::AddSubsectionTitle(
					host,
					rpl::single(u"Движок распознавания (%1)"_q.arg(Xogram::LocalWhisper::BackendLabel())));
				host->add(object_ptr<ChipStrip>(
					host,
					std::vector<ChipItem>{
						{ u"0"_q, u"Telegram TinyASR (рекомендуется · быстрый)"_q, std::nullopt },
						{ u"1"_q, u"Whisper.cpp (Base / Small / Large)"_q, std::nullopt },
					},
					QString::number(int(vcfg.speechEngine)),
					[=](QString id) {
						Current().voiceUi.speechEngine = SpeechEngine(std::clamp(id.toInt(), 0, 1));
						refreshAll(false);
						st->rebuildBody();
					},
					false));

				if (vcfg.speechEngine == SpeechEngine::TinyAsr) {
					const auto dictBtn = host->add(object_ptr<Ui::SettingsButton>(
						host,
						rpl::single(u"⚙ Модели и языки Telegram TinyASR…"_q),
						st::settingsButtonNoIcon));
					dictBtn->setClickedCallback([=] {
						controller->show(Box(::Settings::DictationBox, controller->uiShow()));
					});
				} else {
					if (Xogram::LocalWhisper::HasVulkanSupport()) {
						const auto gpuBtn = host->add(object_ptr<Ui::SettingsButton>(
							host,
							rpl::single(u"GPU Acceleration (Vulkan — fast Large-v3-Turbo)"_q),
							st::settingsButtonNoIcon));
						gpuBtn->toggleOn(rpl::single(vcfg.whisperUseGpu));
						gpuBtn->toggledChanges() | rpl::on_next([=](bool on) {
							Current().voiceUi.whisperUseGpu = on;
							refreshAll(false);
							st->rebuildBody();
						}, gpuBtn->lifetime());
					}
					const auto tierLabel = [&](int t) {
						const bool installed = Xogram::LocalWhisper::IsModelInstalledForTier(t);
						return Xogram::LocalWhisper::ModelLabelForTier(t)
							+ (installed ? u" ✓"_q : u" ⬇"_q);
					};
					host->add(object_ptr<ChipStrip>(
						host,
						std::vector<ChipItem>{
							{ u"0"_q, tierLabel(0), std::nullopt },
							{ u"1"_q, tierLabel(1), std::nullopt },
							{ u"2"_q, tierLabel(2), std::nullopt },
						},
						QString::number(int(vcfg.whisperModel)),
						[=](QString id) {
							const int tier = std::clamp(id.toInt(), 0, 2);
							Current().voiceUi.whisperModel = WhisperModelTier(tier);
							refreshAll(false);
							if (!Xogram::LocalWhisper::IsModelInstalledForTier(tier)) {
								box->showToast(u"Downloading %1…"_q.arg(Xogram::LocalWhisper::ModelLabelForTier(tier)));
								const auto guard = QPointer<QWidget>(box.get());
								Xogram::LocalWhisper::DownloadModelForTier(
									tier,
									nullptr,
									[=](bool ok, QString err) {
										if (!guard) return;
										if (ok) {
											box->showToast(u"Speech model ready!"_q);
											st->rebuildBody();
										} else {
											box->showToast(err);
										}
									});
							} else {
								box->showToast(u"Switched speech model to %1"_q.arg(Xogram::LocalWhisper::ModelLabelForTier(tier)));
								st->rebuildBody();
							}
						},
						true));
				}

				Ui::AddSubsectionTitle(host, rpl::single(u"Speech Recognition Language"_q));
				host->add(object_ptr<ChipStrip>(
					host,
					std::vector<ChipItem>{
						{ u"auto"_q, u"Auto Detect"_q, std::nullopt },
						{ u"ru"_q, u"Russian (RU) — Best for RU"_q, std::nullopt },
						{ u"en"_q, u"English (EN)"_q, std::nullopt },
						{ u"uk"_q, u"Ukrainian (UK)"_q, std::nullopt },
					},
					vcfg.whisperLanguage,
					[=](QString lang) {
						Current().voiceUi.whisperLanguage = lang;
						refreshAll(false);
					},
					false));

				Ui::AddSubsectionTitle(host, rpl::single(u"Voice Pill, Popups & Menus Style"_q));
				const auto syncBtn = host->add(object_ptr<Ui::SettingsButton>(
					host,
					rpl::single(u"Sync pill & menu colors with active xogram theme"_q),
					st::settingsButtonNoIcon));
				syncBtn->toggleOn(rpl::single(vcfg.syncWithTheme));
				syncBtn->toggledChanges() | rpl::on_next([=](bool on) {
					Current().voiceUi.syncWithTheme = on;
					refreshAll(false);
					st->rebuildBody();
				}, syncBtn->lifetime());

				const auto unifyBtn = host->add(object_ptr<Ui::SettingsButton>(
					host,
					rpl::single(u"Apply unified style to all xogram popups (Palette, Converter, Proxy, Aa)"_q),
					st::settingsButtonNoIcon));
				unifyBtn->toggleOn(rpl::single(vcfg.unifyAllMenus));
				unifyBtn->toggledChanges() | rpl::on_next([=](bool on) {
					Current().voiceUi.unifyAllMenus = on;
					refreshAll(false);
				}, unifyBtn->lifetime());

				host->add(object_ptr<ChipStrip>(
					host,
					std::vector<ChipItem>{
						{ u"0"_q, u"Liquid Glass"_q, std::nullopt },
						{ u"1"_q, u"Neon Glow"_q, std::nullopt },
						{ u"2"_q, u"Solid Accent"_q, std::nullopt },
						{ u"3"_q, u"Minimal Outline"_q, std::nullopt },
					},
					QString::number(int(vcfg.pillStyle)),
					[=](QString id) {
						Current().voiceUi.pillStyle = VoicePillStyle(id.toInt());
						refreshAll(false);
					},
					false));

				host->add(object_ptr<SliderRow>(
					host,
					u"Pill & Banner Corner Radius"_q,
					6,
					22,
					vcfg.pillRadius,
					[](int v) { return u"%1 px"_q.arg(v); },
					[=](int v) {
						Current().voiceUi.pillRadius = v;
						refreshAll(false);
					}));

				if (!vcfg.syncWithTheme) {
					host->add(object_ptr<ChipStrip>(
						host,
						std::vector<ChipItem>{
							{ u"accent"_q, u"Pick Custom Accent"_q, vcfg.customAccent },
							{ u"bg"_q, u"Pick Custom Background"_q, vcfg.customBg },
						},
						QString(),
						[=](QString act) {
							auto &cur = Current().voiceUi;
							const QColor init = (act == u"accent"_q) ? cur.customAccent : cur.customBg;
							const QColor chosen = QColorDialog::getColor(init, box->window(), u"Pick Voice UI Color"_q);
							if (chosen.isValid()) {
								if (act == u"accent"_q) cur.customAccent = chosen;
								else cur.customBg = chosen;
								refreshAll(false);
								st->rebuildBody();
							}
						},
						false));
				}

				Ui::AddSubsectionTitle(host, rpl::single(u"Transcribe Banner Animation"_q));
				host->add(object_ptr<ChipStrip>(
					host,
					std::vector<ChipItem>{
						{ u"0"_q, u"Soundwave Bars"_q, std::nullopt },
						{ u"1"_q, u"Shimmer Glow"_q, std::nullopt },
						{ u"2"_q, u"Pulse Rings"_q, std::nullopt },
						{ u"3"_q, u"Matrix Spectrum"_q, std::nullopt },
						{ u"4"_q, u"Static Minimal"_q, std::nullopt },
					},
					QString::number(int(vcfg.bannerAnim)),
					[=](QString id) {
						Current().voiceUi.bannerAnim = VoiceBannerAnim(id.toInt());
						refreshAll(false);
					},
					true));

				Ui::AddSubsectionTitle(host, rpl::single(u"Message Right-Click Menu"_q));
				const auto menuBtn = host->add(object_ptr<Ui::SettingsButton>(
					host,
					rpl::single(u"Show plugin actions in message context menu"_q),
					st::settingsButtonNoIcon));
				menuBtn->toggleOn(rpl::single(vcfg.showPluginMessageMenu));
				menuBtn->toggledChanges() | rpl::on_next([=](bool on) {
					Current().voiceUi.showPluginMessageMenu = on;
					refreshAll(false);
				}, menuBtn->lifetime());
			}

			host->resizeToWidth(box->width());
		};

		st->rebuildBody();

		box->addButton(rpl::single(u"Done"_q), [=] {
			SaveNow();
			box->closeBox();
		});
	}));
}

} // namespace Xogram::Appearance
