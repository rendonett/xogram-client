// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtGui/QPainter>

namespace Xogram::EditorExt {

// A stamp ("dab") brush, close to what Krita or Procreate call a brush
// engine: a tip image is stamped along the stroke with spacing, scatter
// and jitter. Saved as a .xobrush JSON file, the tip as base64 PNG.
struct BrushPreset {
	enum class Tip {
		Round,
		Image,
	};
	enum class Blend {
		Normal,
		Multiply,
		Screen,
		Overlay,
		Darken,
		Lighten,
		Add,
	};

	QString id;
	QString name;
	QString author;
	bool builtin = false;

	Tip tip = Tip::Round;
	QImage tipImage; // white with alpha
	double hardness = 0.9; // round tip edge, 0 is soft
	double roundness = 1.; // tip squash
	double angle = 0.; // degrees
	bool followDirection = false;

	double sizeScale = 1.; // dab size relative to the chosen size
	double spacing = 0.1; // relative to the dab size
	int count = 1; // dabs per step
	double scatter = 0.; // relative to the chosen size

	double opacity = 1.; // the whole stroke
	double flow = 1.; // each dab

	double sizeJitter = 0.;
	double angleJitter = 0.; // degrees
	double opacityJitter = 0.;
	double hueJitter = 0.; // degrees
	double saturationJitter = 0.;
	double valueJitter = 0.;
	double rainbow = 0.; // hue degrees per 100 px of the stroke

	double taper = 0.; // thin start
	double velocity = 0.; // thinner when fast, negative is thicker
	double glow = 0.; // neon halo around the stroke

	double pressureSize = 1.; // pen pressure thins the dabs
	double pressureOpacity = 0.; // pen pressure fades the dabs

	Blend blend = Blend::Normal;
};

[[nodiscard]] const std::vector<BrushPreset> &BuiltinBrushes();
[[nodiscard]] std::vector<BrushPreset> UserBrushes();
[[nodiscard]] QString UserBrushesFolder();

[[nodiscard]] QByteArray SerializeBrush(const BrushPreset &brush);
[[nodiscard]] std::optional<BrushPreset> ParseBrush(const QByteArray &data);
bool SaveUserBrush(BrushPreset &brush); // assigns an id if needed
void RemoveUserBrush(const QString &id);
[[nodiscard]] std::optional<BrushPreset> BrushFromTipImage(
	const QString &path);

// The brush the pen tool draws with, none means the classic pen.
[[nodiscard]] const BrushPreset *ActiveBrush();
void SetActiveBrush(std::optional<BrushPreset> brush);
[[nodiscard]] rpl::producer<> ActiveBrushChanges();

// Pen tablets: the pressure of the latest tablet event over the canvas,
// 1 for a mouse.
void TrackPressure(not_null<QWidget*> viewport);
[[nodiscard]] double CurrentPressure();

[[nodiscard]] QPainter::CompositionMode CompositionFor(
	BrushPreset::Blend blend);

class StrokeRenderer final {
public:
	void begin(
		QPainter *p,
		const BrushPreset &brush,
		QColor color,
		double size,
		QPointF position,
		crl::time time);
	[[nodiscard]] QRectF add(
		QPointF position,
		crl::time time,
		double pressure = 1.);
	[[nodiscard]] QRectF finishSingle(); // a click without moving
	void end();

	[[nodiscard]] bool active() const;
	[[nodiscard]] double margin() const;

	// Applies the stroke opacity and the glow to the grabbed stroke.
	[[nodiscard]] static QPixmap Finalize(
		QPixmap stroke,
		const BrushPreset &brush,
		QColor color,
		double size);

private:
	QRectF dab(QPointF position, double direction, double speed);
	double _pressure = 1.;
	[[nodiscard]] double random();
	// The tip of the color, scaled down close to `pixels` beforehand:
	// a big tip shrunk at once by the painter has ragged edges.
	[[nodiscard]] const QImage &coloredTip(QColor color, double pixels);

	QPainter *_p = nullptr;
	std::optional<BrushPreset> _brush;
	QImage _tip;
	QColor _color;
	double _size = 0.;
	QPointF _last;
	crl::time _lastTime = 0;
	double _carry = 0.;
	double _length = 0.;
	double _speed = 0.;
	double _direction = 0.;
	uint32 _seed = 1;
	bool _placed = false;
	// Round one-color tips: a pixel keeps the strongest dab over it
	// instead of summing all of them, so the edges stay smooth.
	bool _wash = false;
	QImage _scratch;
	base::flat_map<QRgb, std::vector<QImage>> _colored;

};

// Gaussian-like blur of a premultiplied image, radius in pixels.
[[nodiscard]] QImage BlurImage(QImage image, int radius);

// The color a preview is drawn with: black on white, so every brush reads
// the same; brushes that change colors get one their changes show on.
[[nodiscard]] QColor PreviewColorFor(const BrushPreset &brush);

// Small preview of a brush stroke, for the library.
[[nodiscard]] QImage BrushPreview(
	const BrushPreset &brush,
	QSize size,
	QColor color,
	QColor background);

} // namespace Xogram::EditorExt
