// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

class QGraphicsItem;
class QGraphicsScene;

namespace Xogram::EditorExt {

// Font and effects of a text item in the photo editor. Sizes are relative
// to the font size so they survive scaling.
struct TextLook {
	QString family; // empty: the editor's own typeface choice
	int weight = 600;
	bool italic = false;
	bool underline = false;
	double letterSpacing = 0.; // percent of the normal spacing, -20..60

	double outline = 0.; // 0..0.25 of the font size
	QColor outlineColor = QColor(0, 0, 0);
	double shadow = 0.; // blur, 0..0.5
	QColor shadowColor = QColor(0, 0, 0, 170);
	double glow = 0.; // 0..0.6
	QColor glowColor = QColor(255, 255, 255);
	bool gradient = false;
	QColor gradientColor = QColor(255, 80, 160);
	double gradientAngle = 90.; // degrees, 90 is top to bottom
	double depth = 0.; // 3D extrusion, 0..0.3
	QColor depthColor = QColor(40, 40, 60);

	[[nodiscard]] bool hasEffects() const;
	[[nodiscard]] bool isDefault() const;
	friend inline bool operator==(const TextLook &, const TextLook &) = default;
};

struct TextStylePreset {
	QString id;
	QString name;
	TextLook look;
	std::optional<QColor> color; // the text color the style sets
};

[[nodiscard]] const std::vector<TextStylePreset> &TextStylePresets();

[[nodiscard]] QByteArray SerializeLook(const TextLook &look);
[[nodiscard]] TextLook ParseLook(const QByteArray &data);

// The look for new text and for the text being edited.
[[nodiscard]] const TextLook &CurrentTextLook();
void SetCurrentTextLook(const TextLook &look);
[[nodiscard]] rpl::producer<> CurrentTextLookChanges();

// Text items keep their look in QGraphicsItem::data().
void StoreLook(not_null<QGraphicsItem*> item, const TextLook &look);
[[nodiscard]] std::optional<TextLook> LookOf(not_null<QGraphicsItem*> item);

// While a guard lives, LookForFont() returns its look: the editor's text
// layout code asks for fonts without knowing the item.
class LookGuard final {
public:
	explicit LookGuard(const TextLook *look);
	~LookGuard();

private:
	const TextLook *_was = nullptr;

};
[[nodiscard]] const TextLook &LookForFont();
void ApplyLookToFont(QFont &font);

[[nodiscard]] int EffectMargin(const TextLook &look, double fontSize);

// Draws text produced by `draw` (it paints with any pen, only the shape
// matters) with the fill color and all effects of the look.
void PaintStyledText(
	QPainter &p,
	QSize size, // logical
	const TextLook &look,
	QColor color,
	double fontSize,
	Fn<void(QPainter&)> draw);

// The scene of the open editor, to restyle selected text items.
void SetActiveScene(QGraphicsScene *scene);
[[nodiscard]] QGraphicsScene *ActiveScene();
// Restyles a text item, returns false for other items.
using TextRefresher = Fn<bool(
	not_null<QGraphicsItem*> item,
	std::optional<QColor> color)>;
void SetTextRefresher(TextRefresher refresh);
void ApplyLookToSelection(const TextLook &look, std::optional<QColor> color);
[[nodiscard]] std::optional<TextLook> SelectedTextLook();

// Opens the brushes and text styles panel of the open editor.
void SetStudioOpener(Fn<void(bool text)> open);
void OpenStudio(bool text);

// Editor state kept between sessions: recent colors and the brush.
[[nodiscard]] std::vector<QColor> RecentColors();
void AddRecentColor(QColor color);
[[nodiscard]] QString SavedBrushId();
void SetSavedBrushId(const QString &id);

} // namespace Xogram::EditorExt
