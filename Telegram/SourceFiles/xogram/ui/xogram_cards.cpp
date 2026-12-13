// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/ui/xogram_cards.h"

#include "ui/painter.h"
#include "styles/style_basic.h"
#include "styles/style_widgets.h"
#include "styles/style_xogram_cards.h"

#include <QtWidgets/QLineEdit>

namespace Xogram::Cards {
namespace {

[[nodiscard]] QColor BadgeBg(BadgeKind kind) {
	switch (kind) {
	case BadgeKind::Accent: return st::activeButtonBg->c;
	case BadgeKind::Danger: return st::attentionButtonFg->c;
	case BadgeKind::Success: return QColor(0x3d, 0xaa, 0x5c);
	case BadgeKind::Muted: break;
	}
	auto result = st::windowSubTextFg->c;
	result.setAlphaF(0.18);
	return result;
}

[[nodiscard]] QColor BadgeFg(BadgeKind kind) {
	return (kind == BadgeKind::Muted)
		? st::windowSubTextFg->c
		: (kind == BadgeKind::Accent)
		? st::activeButtonFg->c
		: QColor(255, 255, 255);
}

[[nodiscard]] QColor CardBg(bool over) {
	auto result = over ? st::windowBgRipple->c : st::windowBgOver->c;
	return result;
}

[[nodiscard]] int ControlWidth(const Card &card) {
	if (card.toggle) {
		return st::xoCardToggleSize.width();
	} else if (!card.action.isEmpty()) {
		return st::xoCardButtonFont->width(card.action)
			+ st::xoCardButtonPadding * 2;
	}
	return 0;
}

} // namespace

QImage LetterTile(const QString &id, const QString &title, int size) {
	const auto ratio = style::DevicePixelRatio();
	auto result = QImage(
		QSize(size, size) * ratio,
		QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(ratio);
	result.fill(Qt::transparent);
	const auto hash = qHash(id.isEmpty() ? title : id);
	const auto hue = int(hash % 360);
	auto gradient = QLinearGradient(0, 0, size, size);
	gradient.setColorAt(0., QColor::fromHsv(hue, 140, 235));
	gradient.setColorAt(1., QColor::fromHsv((hue + 40) % 360, 185, 190));
	auto p = QPainter(&result);
	auto hq = PainterHighQualityEnabler(p);
	p.setPen(Qt::NoPen);
	p.setBrush(gradient);
	const auto radius = st::xoCardAvatarRadius * size / double(st::xoCardAvatar);
	p.drawRoundedRect(QRectF(0, 0, size, size), radius, radius);
	const auto letter = title.trimmed().isEmpty()
		? u"?"_q
		: title.trimmed().left(1).toUpper();
	auto font = st::xoCardAvatarFont->f;
	font.setPixelSize(std::max(size * 19 / 44, 8));
	p.setFont(font);
	p.setPen(QColor(255, 255, 255));
	p.drawText(QRect(0, 0, size, size), Qt::AlignCenter, letter);
	return result;
}

QImage ClockTile(QTime time, int size) {
	const auto ratio = style::DevicePixelRatio();
	auto result = QImage(
		QSize(size, size) * ratio,
		QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(ratio);
	result.fill(Qt::transparent);
	const auto hour = time.hour() + time.minute() / 60.;
	// Night blue, morning orange, day azure, evening violet.
	const auto hue = (hour < 6.)
		? 230
		: (hour < 11.)
		? 30
		: (hour < 18.)
		? 200
		: 275;
	const auto dark = (hour < 6. || hour >= 21.);
	auto gradient = QLinearGradient(0, 0, size, size);
	gradient.setColorAt(0., QColor::fromHsv(hue, dark ? 120 : 130, dark ? 150 : 235));
	gradient.setColorAt(1., QColor::fromHsv((hue + 30) % 360, 170, dark ? 100 : 190));
	auto p = QPainter(&result);
	auto hq = PainterHighQualityEnabler(p);
	p.setPen(Qt::NoPen);
	p.setBrush(gradient);
	const auto radius = st::xoCardAvatarRadius * size / double(st::xoCardAvatar);
	p.drawRoundedRect(QRectF(0, 0, size, size), radius, radius);
	const auto c = QPointF(size / 2., size / 2.);
	const auto face = size * 0.32;
	p.setPen(QPen(QColor(255, 255, 255), std::max(size / 18., 1.)));
	p.setBrush(Qt::NoBrush);
	p.drawEllipse(c, face, face);
	const auto hand = [&](double turns, double length) {
		const auto angle = turns * 2. * M_PI - M_PI / 2.;
		p.drawLine(c, c + QPointF(std::cos(angle), std::sin(angle)) * length);
	};
	auto pen = QPen(QColor(255, 255, 255), std::max(size / 14., 1.2));
	pen.setCapStyle(Qt::RoundCap);
	p.setPen(pen);
	hand(std::fmod(hour, 12.) / 12., face * 0.55);
	hand(time.minute() / 60., face * 0.8);
	return result;
}

CardList::CardList(QWidget *parent)
: RpWidget(parent) {
	setMouseTracking(true);
	style::PaletteChanged() | rpl::on_next([=] { update(); }, lifetime());
}

[[nodiscard]] QImage BuildCardAvatar(const Card &card, int size) {
	if (card.preview.isNull()) {
		return LetterTile(card.id, card.title, size);
	}
	const auto ratio = style::DevicePixelRatio();
	auto result = QImage(
		QSize(size, size) * ratio,
		QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(ratio);
	result.fill(Qt::transparent);
	auto p = QPainter(&result);
	auto hq = PainterHighQualityEnabler(p);
	auto path = QPainterPath();
	path.addRoundedRect(
		QRectF(0, 0, size, size),
		st::xoCardAvatarRadius,
		st::xoCardAvatarRadius);
	p.setClipPath(path);
	p.drawImage(QRect(0, 0, size, size), card.preview);
	return result;
}

void CardList::setCards(std::vector<Card> cards) {
	_entries.clear();
	const auto size = avatarSize();
	for (auto &card : cards) {
		auto entry = Entry{ .card = std::move(card) };
		entry.description.setText(
			st::xoCardDescriptionStyle,
			entry.card.description);
		entry.cachedAvatar = BuildCardAvatar(entry.card, size);
		_entries.push_back(std::move(entry));
	}
	_over = _pressed = Hit();
	resizeToWidth(width());
	update();
}

void CardList::setCompact(bool compact) {
	if (_compact == compact) {
		return;
	}
	_compact = compact;
	const auto size = avatarSize();
	for (auto &entry : _entries) {
		entry.cachedAvatar = BuildCardAvatar(entry.card, size);
	}
	resizeToWidth(width());
	update();
}

const style::margins &CardList::padding() const {
	return _compact ? st::xoCardCompactPadding : st::xoCardPadding;
}

int CardList::avatarSize() const {
	return _compact ? st::xoCardCompactAvatar : st::xoCardAvatar;
}

void CardList::setEmptyText(QString text) {
	_empty = std::move(text);
	update();
}

rpl::producer<QString> CardList::clicks() const {
	return _clicks.events();
}

rpl::producer<QString> CardList::actions() const {
	return _actions.events();
}

rpl::producer<std::pair<QString, bool>> CardList::toggles() const {
	return _toggles.events();
}

void CardList::layout(int width) {
	const auto &margin = st::xoCardsMargin;
	const auto &padding = this->padding();
	const auto avatarSize = this->avatarSize();
	auto top = margin.top();
	const auto cardWidth = width - margin.left() - margin.right();
	for (auto &entry : _entries) {
		const auto control = ControlWidth(entry.card);
		const auto textLeft = padding.left() + avatarSize + st::xoCardGap;
		const auto textWidth = std::max(
			cardWidth - textLeft - padding.right()
				- (control ? (control + st::xoCardGap) : 0),
			1);
		auto textHeight = st::xoCardTitleFont->height;
		if (!entry.card.subtitle.isEmpty()) {
			textHeight += st::xoCardSubtitleFont->height;
		}
		if (!entry.card.description.isEmpty() && !_compact) {
			const auto line = st::xoCardDescriptionStyle.font->height;
			const auto most = entry.card.descriptionLines
				? entry.card.descriptionLines
				: st::xoCardDescriptionLines;
			// A line that nearly fits may still wrap when drawn.
			const auto wrapWidth = std::max(textWidth - st::xoCardGap, 1);
			const auto wrapped = QFontMetrics(
				st::xoCardDescriptionStyle.font->f
			).boundingRect(
				QRect(0, 0, wrapWidth, line * (most + 1) * 4),
				Qt::TextWordWrap,
				entry.card.description).height();
			const auto lines = std::clamp(
				(wrapped + line / 2) / std::max(
					QFontMetrics(st::xoCardDescriptionStyle.font->f).lineSpacing(),
					1),
				1,
				most);
			textHeight += st::xoCardDescriptionTop + line * lines;
		}
		const auto inner = std::max(textHeight, avatarSize);
		entry.rect = QRect(
			margin.left(),
			top,
			cardWidth,
			padding.top() + inner + padding.bottom());
		const auto controlHeight = entry.card.toggle
			? st::xoCardToggleSize.height()
			: st::xoCardButtonHeight;
		entry.control = control
			? QRect(
				entry.rect.x() + entry.rect.width() - padding.right() - control,
				entry.rect.y() + (entry.rect.height() - controlHeight) / 2,
				control,
				controlHeight)
			: QRect();
		top += entry.rect.height() + st::xoCardSkip;
	}
	_height = _entries.empty()
		? (st::xoEmptyPadding.top()
			+ st::normalFont->height * 2
			+ st::xoEmptyPadding.bottom())
		: (top - st::xoCardSkip + margin.bottom());
}

int CardList::resizeGetHeight(int newWidth) {
	layout(newWidth);
	return _height;
}

void CardList::paintCard(QPainter &p, const Entry &entry, bool over) const {
	const auto &card = entry.card;
	const auto &padding = this->padding();
	const auto avatarSize = this->avatarSize();
	const auto r = entry.rect;
	if (card.selected) {
		p.setPen(QPen(st::activeButtonBg->c, st::xoCardSelectedBorder));
	} else {
		p.setPen(Qt::NoPen);
	}
	p.setBrush(CardBg(over));
	const auto half = card.selected ? (st::xoCardSelectedBorder / 2.) : 0.;
	p.drawRoundedRect(
		QRectF(r).marginsRemoved({ half, half, half, half }),
		st::xoCardRadius,
		st::xoCardRadius);
	p.setPen(Qt::NoPen);
	if (card.dimmed) {
		p.setOpacity(0.55);
	}

	const auto avatar = QRect(
		r.x() + padding.left(),
		r.y() + (r.height() - avatarSize) / 2,
		avatarSize,
		avatarSize);
	if (!entry.cachedAvatar.isNull()) {
		p.drawImage(avatar, entry.cachedAvatar);
	}

	const auto left = avatar.right() + 1 + st::xoCardGap;
	const auto right = entry.control.isEmpty()
		? (r.x() + r.width() - padding.right())
		: (entry.control.x() - st::xoCardGap);
	const auto width = std::max(right - left, 1);
	auto y = r.y() + padding.top();

	// The title, the badges after it.
	auto badgesWidth = 0;
	for (const auto &badge : card.badges) {
		badgesWidth += st::xoCardBadgeSkip
			+ st::xoCardBadgeFont->width(badge.text)
			+ st::xoCardBadgePadding.left()
			+ st::xoCardBadgePadding.right();
	}
	const auto titleWidth = std::max(width - badgesWidth, width / 2);
	const auto title = st::xoCardTitleFont->elided(card.title, titleWidth);
	p.setFont(st::xoCardTitleFont);
	p.setPen(st::windowFg);
	p.drawText(left, y + st::xoCardTitleFont->ascent, title);
	auto x = left + st::xoCardTitleFont->width(title);
	for (const auto &badge : card.badges) {
		x += st::xoCardBadgeSkip;
		const auto w = st::xoCardBadgeFont->width(badge.text)
			+ st::xoCardBadgePadding.left()
			+ st::xoCardBadgePadding.right();
		if (x + w > right) {
			break;
		}
		const auto h = st::xoCardBadgeFont->height
			+ st::xoCardBadgePadding.top()
			+ st::xoCardBadgePadding.bottom();
		const auto rect = QRect(
			x,
			y + (st::xoCardTitleFont->height - h) / 2,
			w,
			h);
		p.setPen(Qt::NoPen);
		p.setBrush(BadgeBg(badge.kind));
		p.drawRoundedRect(rect, h / 2., h / 2.);
		p.setFont(st::xoCardBadgeFont);
		p.setPen(BadgeFg(badge.kind));
		p.drawText(rect, Qt::AlignCenter, badge.text);
		x += w;
	}
	y += st::xoCardTitleFont->height;

	if (!card.subtitle.isEmpty()) {
		p.setFont(st::xoCardSubtitleFont);
		p.setPen(st::windowSubTextFg);
		p.drawText(
			left,
			y + st::xoCardSubtitleFont->ascent,
			st::xoCardSubtitleFont->elided(card.subtitle, width));
		y += st::xoCardSubtitleFont->height;
	}
	if (!card.description.isEmpty() && !_compact) {
		y += st::xoCardDescriptionTop;
		p.setPen(st::windowFg);
		entry.description.drawElided(
			p,
			left,
			y,
			width,
			card.descriptionLines
				? card.descriptionLines
				: st::xoCardDescriptionLines);
	}
	p.setOpacity(1.);

	// The switch or the button.
	const auto c = entry.control;
	if (card.toggle) {
		const auto on = *card.toggle;
		const auto radius = c.height() / 2.;
		p.setPen(Qt::NoPen);
		auto track = on ? st::activeButtonBg->c : st::windowSubTextFg->c;
		if (!on) {
			track.setAlphaF(0.45);
		}
		p.setBrush(track);
		p.drawRoundedRect(c, radius, radius);
		const auto inner = st::xoCardToggleInner;
		const auto knob = c.height() - inner * 2;
		p.setBrush(QColor(255, 255, 255));
		p.drawEllipse(QRect(
			on ? (c.right() + 1 - inner - knob) : (c.x() + inner),
			c.y() + inner,
			knob,
			knob));
	} else if (!card.action.isEmpty()) {
		const auto overControl = (_over.part == Part::Control)
			&& (_over.index >= 0)
			&& (&_entries[_over.index] == &entry);
		auto bg = st::activeButtonBg->c;
		if (overControl) {
			bg = st::activeButtonBgOver->c;
		}
		p.setPen(Qt::NoPen);
		p.setBrush(bg);
		p.drawRoundedRect(c, c.height() / 2., c.height() / 2.);
		p.setFont(st::xoCardButtonFont);
		p.setPen(st::activeButtonFg);
		p.drawText(c, Qt::AlignCenter, card.action);
	}
}

void CardList::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	if (_entries.empty()) {
		if (!_empty.isEmpty()) {
			p.setFont(st::normalFont);
			p.setPen(st::windowSubTextFg);
			p.drawText(
				rect().marginsRemoved(st::xoEmptyPadding),
				Qt::AlignCenter | Qt::TextWordWrap,
				_empty);
		}
		return;
	}
	for (auto i = 0; i != int(_entries.size()); ++i) {
		const auto &entry = _entries[i];
		if (entry.rect.intersects(e->rect())) {
			paintCard(p, entry, _over.index == i);
		}
	}
}

CardList::Hit CardList::hitTest(QPoint point) const {
	for (auto i = 0; i != int(_entries.size()); ++i) {
		const auto &entry = _entries[i];
		if (!entry.rect.contains(point)) {
			continue;
		}
		const auto overControl = !entry.control.isEmpty()
			&& entry.control.marginsAdded(
				{ st::xoCardGap / 2, st::xoCardGap / 2, st::xoCardGap / 2, st::xoCardGap / 2 }
			).contains(point);
		return { i, overControl ? Part::Control : Part::Card };
	}
	return {};
}

void CardList::mouseMoveEvent(QMouseEvent *e) {
	const auto hit = hitTest(e->pos());
	if (hit.index != _over.index || hit.part != _over.part) {
		const auto prev = _over.index;
		_over = hit;
		setCursor((hit.index >= 0) ? style::cur_pointer : style::cur_default);
		if (prev >= 0 && prev < int(_entries.size())) {
			update(_entries[prev].rect);
		}
		if (hit.index >= 0 && hit.index < int(_entries.size())) {
			update(_entries[hit.index].rect);
		}
	}
}

void CardList::mousePressEvent(QMouseEvent *e) {
	if (e->button() == Qt::LeftButton) {
		_pressed = hitTest(e->pos());
	}
}

void CardList::mouseReleaseEvent(QMouseEvent *e) {
	const auto pressed = std::exchange(_pressed, Hit());
	const auto hit = hitTest(e->pos());
	if (e->button() != Qt::LeftButton
		|| hit.index < 0
		|| hit.index != pressed.index
		|| hit.part != pressed.part) {
		return;
	}
	auto &card = _entries[hit.index].card;
	const auto id = card.id;
	if (hit.part == Part::Control && card.toggle) {
		card.toggle = !*card.toggle;
		update();
		_toggles.fire({ id, *card.toggle });
	} else if (hit.part == Part::Control && !card.action.isEmpty()) {
		_actions.fire_copy(id);
	} else {
		_clicks.fire_copy(id);
	}
}

void CardList::leaveEventHook(QEvent *e) {
	if (_over.index >= 0) {
		const auto prev = _over.index;
		_over = Hit();
		if (prev < int(_entries.size())) {
			update(_entries[prev].rect);
		}
	}
}

Chips::Chips(QWidget *parent, std::vector<QString> labels, int chosen)
: RpWidget(parent)
, _labels(std::move(labels))
, _chosen(chosen) {
	setCursor(style::cur_pointer);
	style::PaletteChanged() | rpl::on_next([=] { update(); }, lifetime());
}

void Chips::setLabels(std::vector<QString> labels) {
	_labels = std::move(labels);
	if (_labels.empty()) {
		_chosen = -1;
	} else if (_chosen >= int(_labels.size())) {
		_chosen = 0;
	}
	resizeToWidth(width());
	update();
}

rpl::producer<int> Chips::chosenChanges() const {
	return _chosenChanges.events();
}

std::vector<QRect> Chips::rects(int width) const {
	auto result = std::vector<QRect>();
	const auto &margin = st::xoChipsMargin;
	auto x = margin.left();
	auto y = margin.top();
	for (const auto &label : _labels) {
		const auto w = st::xoChipFont->width(label) + st::xoChipPadding * 2;
		if (x > margin.left() && x + w > width - margin.right()) {
			x = margin.left();
			y += st::xoChipHeight + st::xoChipSkip;
		}
		result.emplace_back(x, y, w, st::xoChipHeight);
		x += w + st::xoChipSkip;
	}
	return result;
}

int Chips::resizeGetHeight(int newWidth) {
	const auto all = rects(newWidth);
	return (all.empty() ? 0 : (all.back().bottom() + 1))
		+ st::xoChipsMargin.bottom();
}

void Chips::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto all = rects(width());
	p.setFont(st::xoChipFont);
	for (auto i = 0; i != int(all.size()); ++i) {
		const auto r = all[i];
		const auto active = (i == _chosen);
		p.setPen(Qt::NoPen);
		p.setBrush(active ? st::activeButtonBg->c : st::windowBgOver->c);
		p.drawRoundedRect(r, r.height() / 2., r.height() / 2.);
		p.setPen(active ? st::activeButtonFg : st::windowFg);
		p.drawText(r, Qt::AlignCenter, _labels[i]);
	}
}

void Chips::mousePressEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		return;
	}
	const auto all = rects(width());
	for (auto i = 0; i != int(all.size()); ++i) {
		if (all[i].contains(e->pos()) && i != _chosen) {
			_chosen = i;
			update();
			_chosenChanges.fire_copy(i);
			return;
		}
	}
}

SearchField::SearchField(QWidget *parent, QString placeholder)
: RpWidget(parent)
, _field(new QLineEdit(this)) {
	_field->setPlaceholderText(placeholder);
	_field->setFrame(false);
	_field->setFont(st::xoSearchFont->f);
	_field->setClearButtonEnabled(true);
	_field->setAttribute(Qt::WA_MacShowFocusRect, false);
	QObject::connect(_field, &QLineEdit::textChanged, [=](const QString &text) {
		_changes.fire_copy(text);
	});
	applyPalette();
	style::PaletteChanged() | rpl::on_next([=] {
		applyPalette();
		update();
	}, lifetime());
	sizeValue() | rpl::on_next([=](QSize size) {
		const auto &margin = st::xoSearchMargin;
		_field->setGeometry(
			margin.left() + st::xoSearchPadding,
			margin.top(),
			size.width() - margin.left() - margin.right() - st::xoSearchPadding * 2,
			st::xoSearchHeight);
	}, lifetime());
}

void SearchField::applyPalette() {
	auto palette = _field->palette();
	palette.setColor(QPalette::Base, Qt::transparent);
	palette.setColor(QPalette::Text, st::windowFg->c);
	palette.setColor(QPalette::PlaceholderText, st::windowSubTextFg->c);
	palette.setColor(QPalette::Highlight, st::activeButtonBg->c);
	palette.setColor(QPalette::HighlightedText, st::activeButtonFg->c);
	_field->setPalette(palette);
	_field->setStyleSheet(u"QLineEdit { background: transparent; border: none; color: %1; selection-background-color: %2; selection-color: %3; }"_q.arg(
		st::windowFg->c.name(QColor::HexArgb),
		st::activeButtonBg->c.name(QColor::HexArgb),
		st::activeButtonFg->c.name(QColor::HexArgb)));
}

QString SearchField::text() const {
	return _field->text();
}

rpl::producer<QString> SearchField::changes() const {
	return _changes.events();
}

void SearchField::focus() {
	_field->setFocus();
}

int SearchField::resizeGetHeight(int newWidth) {
	return st::xoSearchMargin.top()
		+ st::xoSearchHeight
		+ st::xoSearchMargin.bottom();
}

void SearchField::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	p.setPen(Qt::NoPen);
	p.setBrush(st::windowBgOver);
	const auto &margin = st::xoSearchMargin;
	p.drawRoundedRect(
		QRect(
			margin.left(),
			margin.top(),
			width() - margin.left() - margin.right(),
			st::xoSearchHeight),
		st::xoSearchRadius,
		st::xoSearchRadius);
}

KeyRow::KeyRow(QWidget *parent, QString name, rpl::producer<QString> keys)
: RpWidget(parent)
, _name(std::move(name)) {
	setCursor(style::cur_pointer);
	std::move(keys) | rpl::on_next([=](QString text) {
		_keys = text;
		update();
	}, lifetime());
	style::PaletteChanged() | rpl::on_next([=] { update(); }, lifetime());
}

void KeyRow::setClickedCallback(Fn<void()> callback) {
	_clicked = std::move(callback);
}

int KeyRow::resizeGetHeight(int newWidth) {
	return st::xoKeyRowHeight;
}

void KeyRow::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto &margin = st::xoCardsMargin;
	const auto row = rect().marginsRemoved(
		{ margin.left(), st::xoKeyRowSkip, margin.right(), st::xoKeyRowSkip });
	if (_over) {
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver);
		p.drawRoundedRect(row, st::xoCardRadius, st::xoCardRadius);
	}
	// The keys from the right: "Ctrl+Shift+N" is three caps.
	auto parts = _keys.isEmpty()
		? QStringList{ u"—"_q }
		: _keys.split(u", "_q).front().split('+');
	if (_keys.endsWith(u"++"_q)) {
		parts.removeAll(QString());
		parts.push_back(u"+"_q);
	}
	p.setFont(st::xoKeyFont);
	auto x = row.x() + row.width() - st::xoCardPadding.right();
	const auto h = st::xoKeyHeight;
	const auto y = row.y() + (row.height() - h) / 2;
	for (auto i = int(parts.size()) - 1; i >= 0; --i) {
		const auto text = parts[i];
		const auto w = std::max(
			st::xoKeyFont->width(text) + st::xoKeyPadding * 2,
			h);
		x -= w;
		const auto cap = QRect(x, y, w, h);
		auto shade = st::windowSubTextFg->c;
		shade.setAlphaF(0.35);
		p.setPen(Qt::NoPen);
		p.setBrush(shade);
		p.drawRoundedRect(cap.translated(0, st::xoKeyDepth), st::xoKeyRadius, st::xoKeyRadius);
		p.setBrush(st::windowBg);
		p.setPen(QPen(shade, 1.));
		p.drawRoundedRect(cap, st::xoKeyRadius, st::xoKeyRadius);
		p.setPen(_keys.isEmpty() ? st::windowSubTextFg : st::windowFg);
		p.drawText(cap, Qt::AlignCenter, text);
		x -= st::xoKeySkip;
	}
	p.setFont(st::normalFont);
	p.setPen(st::windowFg);
	const auto left = row.x() + st::xoCardPadding.left();
	p.drawText(
		QRect(left, row.y(), std::max(x - left - st::xoCardGap, 1), row.height()),
		Qt::AlignLeft | Qt::AlignVCenter,
		st::normalFont->elided(_name, std::max(x - left - st::xoCardGap, 1)));
}

void KeyRow::mouseReleaseEvent(QMouseEvent *e) {
	if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && _clicked) {
		_clicked();
	}
}

void KeyRow::enterEventHook(QEnterEvent *e) {
	_over = true;
	update();
}

void KeyRow::leaveEventHook(QEvent *e) {
	_over = false;
	update();
}

} // namespace Xogram::Cards
