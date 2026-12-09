// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/media/sticker_pack_box.h"

#include "core/file_utilities.h"
#include "settings/settings_common.h"
#include "ui/basic_click_handlers.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "xogram/appearance/appearance_background.h"
#include "xogram/appearance/appearance_settings.h"
#include "xogram/media/converter.h"
#include "xogram/studio/studio_window.h"
#include "xogram/ui/xogram_cards.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#include <QtCore/QBuffer>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QMimeData>
#include <QtCore/QMimeDatabase>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QDragEnterEvent>
#include <QtGui/QDropEvent>
#include <QtGui/QGuiApplication>
#include <QtGui/QImageReader>
#include <QtGui/QImageWriter>
#include <QtGui/QPainterPath>
#include <QtWidgets/QColorDialog>
#include <QtWidgets/QInputDialog>

#include <algorithm>
#include <cmath>
#include <queue>
#include <vector>

namespace Xogram::MediaTools {
namespace {

constexpr auto kStickerSide = 512;
constexpr auto kMaxStaticBytes = qint64(512 * 1024);

[[nodiscard]] double ColorDist(QRgb a, QRgb b) {
	const auto dr = double(qRed(a) - qRed(b));
	const auto dg = double(qGreen(a) - qGreen(b));
	const auto db = double(qBlue(a) - qBlue(b));
	return std::sqrt(0.30 * dr * dr + 0.59 * dg * dg + 0.11 * db * db);
}

[[nodiscard]] QImage TryRembgCli(const QImage &src) {
	const auto rembg = QStandardPaths::findExecutable(u"rembg"_q);
	if (rembg.isEmpty()) {
		return QImage();
	}
	QTemporaryDir tmp;
	if (!tmp.isValid()) {
		return QImage();
	}
	const auto inPath = tmp.filePath(u"in.png"_q);
	const auto outPath = tmp.filePath(u"out.png"_q);
	if (!src.save(inPath, "PNG")) {
		return QImage();
	}
	QProcess proc;
	proc.start(rembg, { u"i"_q, inPath, outPath });
	if (!proc.waitForFinished(45000) || proc.exitCode() != 0) {
		return QImage();
	}
	auto out = QImage(outPath);
	return out.isNull() ? QImage() : out.convertToFormat(QImage::Format_ARGB32);
}

[[nodiscard]] QImage BorderFloodRemoveBg(const QImage &source, int tolerance) {
	auto img = source.convertToFormat(QImage::Format_ARGB32);
	const auto w = img.width();
	const auto h = img.height();
	if (w < 4 || h < 4) {
		return img;
	}
	const auto tol = std::clamp(double(tolerance), 8.0, 120.0);
	const auto feather = tol * 1.45;

	// Estimate border background palette from corners + edge samples.
	auto samples = std::vector<QRgb>();
	samples.reserve(16);
	samples.push_back(img.pixel(0, 0));
	samples.push_back(img.pixel(w - 1, 0));
	samples.push_back(img.pixel(0, h - 1));
	samples.push_back(img.pixel(w - 1, h - 1));
	samples.push_back(img.pixel(w / 2, 0));
	samples.push_back(img.pixel(w / 2, h - 1));
	samples.push_back(img.pixel(0, h / 2));
	samples.push_back(img.pixel(w - 1, h / 2));

	const auto minDistToBg = [&](QRgb px) {
		if (qAlpha(px) < 16) {
			return 0.0;
		}
		auto best = 999.0;
		for (const auto s : samples) {
			if (qAlpha(s) < 16) {
				continue;
			}
			best = std::min(best, ColorDist(px, s));
		}
		return best;
	};

	auto visited = std::vector<uint8_t>(size_t(w) * size_t(h), 0);
	auto bgMask = std::vector<uint8_t>(size_t(w) * size_t(h), 0);
	std::queue<int> q;
	const auto pushBorder = [&](int x, int y) {
		const auto idx = y * w + x;
		if (visited[idx]) {
			return;
		}
		const auto px = img.pixel(x, y);
		if (qAlpha(px) < 16 || minDistToBg(px) <= tol) {
			visited[idx] = 1;
			bgMask[idx] = 1;
			q.push(idx);
		}
	};
	for (auto x = 0; x != w; ++x) {
		pushBorder(x, 0);
		pushBorder(x, h - 1);
	}
	for (auto y = 0; y != h; ++y) {
		pushBorder(0, y);
		pushBorder(w - 1, y);
	}

	constexpr int dx[4] = { 1, -1, 0, 0 };
	constexpr int dy[4] = { 0, 0, 1, -1 };
	while (!q.empty()) {
		const auto idx = q.front();
		q.pop();
		const auto x = idx % w;
		const auto y = idx / w;
		const auto curPx = img.pixel(x, y);
		for (int d = 0; d != 4; ++d) {
			const auto nx = x + dx[d];
			const auto ny = y + dy[d];
			if (nx < 0 || ny < 0 || nx >= w || ny >= h) {
				continue;
			}
			const auto nidx = ny * w + nx;
			if (visited[nidx]) {
				continue;
			}
			const auto npx = img.pixel(nx, ny);
			if (qAlpha(npx) < 16
				|| (minDistToBg(npx) <= tol && ColorDist(curPx, npx) <= tol * 0.85)) {
				visited[nidx] = 1;
				bgMask[nidx] = 1;
				q.push(nidx);
			}
		}
	}

	// Apply mask with smooth edge feathering on 1-pixel rim neighbors.
	for (auto y = 0; y != h; ++y) {
		auto *line = reinterpret_cast<QRgb*>(img.scanLine(y));
		for (auto x = 0; x != w; ++x) {
			const auto idx = y * w + x;
			if (bgMask[idx]) {
				line[x] = qRgba(0, 0, 0, 0);
				continue;
			}
			auto nearBg = false;
			for (int d = 0; d != 4; ++d) {
				const auto nx = x + dx[d];
				const auto ny = y + dy[d];
				if (nx >= 0 && ny >= 0 && nx < w && ny < h && bgMask[ny * w + nx]) {
					nearBg = true;
					break;
				}
			}
			if (nearBg) {
				const auto dist = minDistToBg(line[x]);
				if (dist < feather) {
					const auto factor = std::clamp((dist - tol * 0.5) / std::max(1.0, feather - tol * 0.5), 0.0, 1.0);
					const auto a = int(std::round(qAlpha(line[x]) * factor));
					line[x] = qRgba(qRed(line[x]), qGreen(line[x]), qBlue(line[x]), a);
				}
			}
		}
	}
	return img;
}

[[nodiscard]] bool SaveStickerWebp(const QImage &img, const QString &path) {
	const auto supportsWebp = QImageWriter::supportedImageFormats().contains("webp");
	if (supportsWebp) {
		for (const int q : { 92, 82, 70, 58, 45 }) {
			QFile::remove(path);
			QImageWriter writer(path, "webp");
			writer.setQuality(q);
			if (writer.write(img) && QFileInfo(path).size() <= kMaxStaticBytes) {
				return true;
			}
		}
		return QFileInfo(path).size() > 0;
	}
	return img.save(path, "PNG");
}

[[nodiscard]] qint64 EstimateStickerWebpBytes(const QImage &img) {
	if (img.isNull()) return 0;
	QByteArray buf;
	QBuffer io(&buf);
	io.open(QIODevice::WriteOnly);
	const bool hasWebp = QImageWriter::supportedImageFormats().contains("webp");
	QImageWriter w(&io, hasWebp ? "webp" : "png");
	w.setQuality(86);
	w.write(img);
	return buf.size();
}

class StickerPreviewWidget final : public Ui::RpWidget {
public:
	enum class Backdrop { Checkerboard, TelegramDark, TelegramLight };

	explicit StickerPreviewWidget(QWidget *parent)
	: Ui::RpWidget(parent) {
		setAcceptDrops(true);
		resize(width(), 248);
	}

	void setDropCallback(Fn<void(QStringList)> cb) {
		_onDrop = std::move(cb);
	}

	void setBackdrop(Backdrop b) {
		if (_backdrop != b) {
			_backdrop = b;
			update();
		}
	}

	void setBusy(bool busy) {
		if (_busy != busy) {
			_busy = busy;
			update();
		}
	}

	void setPreviewImage(const QImage &img, const QString &caption, qint64 estimatedBytes = 0) {
		_preview = img.isNull()
			? QPixmap()
			: QPixmap::fromImage(img.scaled(
				192, 192, Qt::KeepAspectRatio, Qt::SmoothTransformation));
		_caption = caption;
		_estimatedBytes = estimatedBytes;
		_busy = false;
		update();
	}

protected:
	void dragEnterEvent(QDragEnterEvent *e) override {
		if (e->mimeData() && e->mimeData()->hasUrls()) {
			e->acceptProposedAction();
			_dragHover = true;
			update();
		}
	}

	void dragLeaveEvent(QDragLeaveEvent *) override {
		_dragHover = false;
		update();
	}

	void dropEvent(QDropEvent *e) override {
		_dragHover = false;
		update();
		if (!e->mimeData() || !e->mimeData()->hasUrls() || !_onDrop) return;
		QStringList paths;
		for (const auto &u : e->mimeData()->urls()) {
			if (u.isLocalFile()) paths << u.toLocalFile();
		}
		if (!paths.isEmpty()) {
			e->acceptProposedAction();
			_onDrop(paths);
		}
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const auto theme = Xogram::Appearance::ResolveUiSurfaceTheme(
			st::windowBgActive->c,
			st::windowBgOver->c,
			st::windowFg->c,
			st::windowSubTextFg->c);
		const auto box = rect().adjusted(16, 4, -16, -4);
		Xogram::Appearance::PaintThemedSurface(
			p,
			QRectF(box),
			theme,
			_dragHover,
			false,
			double(theme.radius));

		const auto stage = QRect(
			box.left() + 10,
			box.top() + 8,
			box.width() - 20,
			box.height() - 34);

		p.save();
		QPainterPath clip;
		clip.addRoundedRect(stage, 12, 12);
		p.setClipPath(clip);

		if (_backdrop == Backdrop::TelegramDark) {
			QLinearGradient bg(stage.topLeft(), stage.bottomRight());
			bg.setColorAt(0.0, QColor(0x0f, 0x17, 0x24));
			bg.setColorAt(0.5, QColor(0x16, 0x20, 0x2f));
			bg.setColorAt(1.0, QColor(0x0d, 0x15, 0x20));
			p.fillRect(stage, bg);
			// Mock incoming chat bubble on the left for true scale context!
			const QRect bubble(stage.left() + 14, stage.top() + 14, 154, 42);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0x1d, 0x29, 0x3b));
			p.drawRoundedRect(bubble, 12, 12);
			auto bf = font(); bf.setPointSize(8); p.setFont(bf);
			p.setPen(QColor(0xe2, 0xe8, 0xf0));
			p.drawText(bubble.adjusted(10, 6, -10, -14), Qt::AlignLeft | Qt::AlignVCenter, u"Скинь стикер 😄"_q);
			p.setPen(QColor(0x88, 0x99, 0xb0));
			p.drawText(bubble.adjusted(10, 22, -8, -4), Qt::AlignRight | Qt::AlignVCenter, u"14:20"_q);
		} else if (_backdrop == Backdrop::TelegramLight) {
			QLinearGradient bg(stage.topLeft(), stage.bottomRight());
			bg.setColorAt(0.0, QColor(0xd7, 0xe6, 0xd4));
			bg.setColorAt(0.5, QColor(0xc9, 0xde, 0xc7));
			bg.setColorAt(1.0, QColor(0xdc, 0xea, 0xd6));
			p.fillRect(stage, bg);
			const QRect bubble(stage.left() + 14, stage.top() + 14, 154, 42);
			p.setPen(Qt::NoPen);
			p.setBrush(Qt::white);
			p.drawRoundedRect(bubble, 12, 12);
			auto bf = font(); bf.setPointSize(8); p.setFont(bf);
			p.setPen(QColor(0x18, 0x1c, 0x22));
			p.drawText(bubble.adjusted(10, 6, -10, -14), Qt::AlignLeft | Qt::AlignVCenter, u"Скинь стикер 😄"_q);
			p.setPen(QColor(0x6b, 0x72, 0x80));
			p.drawText(bubble.adjusted(10, 22, -8, -4), Qt::AlignRight | Qt::AlignVCenter, u"14:20"_q);
		} else {
			constexpr int cell = 12;
			for (int y = stage.top(); y < stage.bottom(); y += cell) {
				for (int x = stage.left(); x < stage.right(); x += cell) {
					const auto dark = (((x - stage.left()) / cell + (y - stage.top()) / cell) % 2) == 0;
					p.fillRect(x, y, cell, cell, dark ? QColor(31, 33, 38) : QColor(42, 44, 51));
				}
			}
		}

		// Sticker placement box (centered in Checkerboard, right-aligned like an outgoing Telegram sticker in Chat modes!)
		const int side = std::min(stage.height() - 16, 178);
		const QRect sq = (_backdrop == Backdrop::Checkerboard)
			? QRect(stage.center().x() - side / 2, stage.center().y() - side / 2, side, side)
			: QRect(stage.right() - side - 24, stage.center().y() - side / 2, side, side);

		if (_backdrop == Backdrop::Checkerboard) {
			// Crisp 512x512 outer bounds + safe margin guide
			p.setPen(QPen(QColor(255, 255, 255, 58), 1.0, Qt::DashLine));
			p.setBrush(Qt::NoBrush);
			p.drawRect(sq);
			const int m = std::max(6, int(std::lround(side * (24.0 / 512.0))));
			p.setPen(QPen(QColor(99, 102, 241, 95), 1.0, Qt::DotLine));
			p.drawRect(sq.adjusted(m, m, -m, -m));
		}

		if (!_preview.isNull()) {
			const auto scaled = _preview.size().scaled(sq.size(), Qt::KeepAspectRatio);
			const auto dst = QRect(
				sq.center().x() - scaled.width() / 2,
				sq.center().y() - scaled.height() / 2,
				scaled.width(),
				scaled.height());
			p.setRenderHint(QPainter::SmoothPixmapTransform, true);
			p.drawPixmap(dst, _preview);

			if (_backdrop != Backdrop::Checkerboard) {
				// Telegram-style translucent timestamp pill in bottom-right of sticker
				const QRect pill(dst.right() - 44, dst.bottom() - 16, 46, 16);
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(0, 0, 0, 115));
				p.drawRoundedRect(pill, 8, 8);
				auto tf = font(); tf.setPointSize(7); p.setFont(tf);
				p.setPen(Qt::white);
				p.drawText(pill, Qt::AlignCenter, u"14:21 ✓✓"_q);
			}
		} else if (!_busy) {
			auto hf = font(); hf.setPointSize(9); p.setFont(hf);
			p.setPen(_backdrop == Backdrop::TelegramLight ? QColor(0x37, 0x41, 0x51) : QColor(220, 226, 238, 175));
			p.drawText(stage, Qt::AlignCenter, u"Перетащи сюда фото / видео\nили нажми «+ Новый пустой 512×512»"_q);
		}

		if (_busy) {
			p.fillRect(stage, QColor(0, 0, 0, 120));
			auto bf = font(); bf.setPointSize(9); bf.setBold(true); p.setFont(bf);
			p.setPen(Qt::white);
			p.drawText(stage, Qt::AlignCenter, u"◌ Вырезаем фон / обновляем превью 512×512…"_q);
		}
		if (_dragHover) {
			p.setPen(QPen(QColor(0x63, 0x66, 0xf1), 2.5, Qt::DashLine));
			p.setBrush(QColor(0x63, 0x66, 0xf1, 35));
			p.drawRoundedRect(stage.adjusted(2, 2, -2, -2), 10, 10);
		}
		p.restore();

		auto f = font();
		f.setPointSize(8);
		p.setFont(f);
		const bool overLimit = (_estimatedBytes > kMaxStaticBytes);
		p.setPen(overLimit ? QColor(0xf4, 0x3f, 0x5e) : st::windowSubTextFg->c);
		QString cap = _caption.isEmpty()
			? u"512×512 Telegram Sticker Studio · Перетащи файлы или создай с нуля"_q
			: _caption;
		if (_estimatedBytes > 0) {
			cap += u" · ~%1 KB%2"_q
				.arg(std::max<qint64>(1, _estimatedBytes / 1024))
				.arg(overLimit ? u" (>512 KB!)"_q : u" ✓"_q);
		}
		p.drawText(
			QRect(box.left() + 12, stage.bottom() + 4, box.width() - 24, 18),
			Qt::AlignCenter,
			cap);
	}

private:
	QPixmap _preview;
	QString _caption;
	qint64 _estimatedBytes = 0;
	Backdrop _backdrop = Backdrop::Checkerboard;
	bool _busy = false;
	bool _dragHover = false;
	Fn<void(QStringList)> _onDrop;
};

struct StickerEntry {
	uint64 id = 0;
	QString path;
	QString displayName;
	QString emoji = u"✨"_q;
	bool isVideo = false;
	QImage loadedImage;
	// Per-sticker styling (so editing one sticker never corrupts the rest of the pack!)
	bool removeBg = false;
	int bgTolerance = 34;
	int outlinePx = 6;
	QColor outlineColor = Qt::white;
	bool dropShadow = true;
	QString draftOraPath;
	// Cached background-cutout image so changing outline/shadow/color is instant!
	QImage cutoutCache;
	int cutoutCacheTolerance = -1;
};

} // namespace

QImage RemoveBackgroundSmart(const QImage &source, int tolerance) {
	if (source.isNull()) {
		return source;
	}
	if (const auto aiCut = TryRembgCli(source); !aiCut.isNull()) {
		return aiCut;
	}
	return BorderFloodRemoveBg(source, tolerance);
}

QImage RenderStickerImage(
		const QImage &source,
		bool removeBg,
		int bgTolerance,
		int outlinePx,
		const QColor &outlineColor,
		bool dropShadow) {
	if (source.isNull()) {
		return QImage();
	}
	auto work = removeBg
		? RemoveBackgroundSmart(source, bgTolerance)
		: source.convertToFormat(QImage::Format_ARGB32);

	// Leave breathing room for outline & drop shadow before final 512px scale.
	const auto pad = std::max(0, outlinePx) + (dropShadow ? 14 : 0);
	const auto innerMax = std::max(64, kStickerSide - pad * 2);
	const auto w = std::max(1, work.width());
	const auto h = std::max(1, work.height());
	const auto scaledSz = (w >= h)
		? QSize(innerMax, std::max(1, int(std::lround(double(h) * innerMax / w))))
		: QSize(std::max(1, int(std::lround(double(w) * innerMax / h))), innerMax);
	work = work.scaled(scaledSz, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
		.convertToFormat(QImage::Format_ARGB32_Premultiplied);

	const auto canvasW = std::min(kStickerSide, work.width() + pad * 2);
	const auto canvasH = std::min(kStickerSide, work.height() + pad * 2);
	// Telegram requires at least one side to be exactly 512px.
	const auto targetSz = (canvasW >= canvasH)
		? QSize(kStickerSide, std::max(1, int(std::lround(double(canvasH) * kStickerSide / std::max(1, canvasW)))))
		: QSize(std::max(1, int(std::lround(double(canvasW) * kStickerSide / std::max(1, canvasH)))), kStickerSide);

	auto canvas = QImage(canvasW, canvasH, QImage::Format_ARGB32_Premultiplied);
	canvas.fill(Qt::transparent);
	const auto ox = (canvasW - work.width()) / 2;
	const auto oy = (canvasH - work.height()) / 2;

	// Build alpha silhouette for outline / shadow
	if (dropShadow || outlinePx > 0) {
		auto mask = QImage(canvasW, canvasH, QImage::Format_ARGB32_Premultiplied);
		mask.fill(Qt::transparent);
		{
			QPainter mp(&mask);
			mp.drawImage(ox, oy, work);
			mp.setCompositionMode(QPainter::CompositionMode_SourceIn);
			mp.fillRect(mask.rect(), Qt::black);
		}
		if (dropShadow) {
			auto shadow = Xogram::Appearance::FastBlurImage(mask, 8);
			QPainter p(&canvas);
			p.setOpacity(0.45);
			p.drawImage(0, 6, shadow);
		}
		if (outlinePx > 0) {
			// Morphological dilation via 16-angle ring stamped with outlineColor
			auto ring = QImage(canvasW, canvasH, QImage::Format_ARGB32_Premultiplied);
			ring.fill(Qt::transparent);
			{
				QPainter rp(&ring);
				rp.drawImage(ox, oy, work);
				rp.setCompositionMode(QPainter::CompositionMode_SourceIn);
				rp.fillRect(ring.rect(), outlineColor);
			}
			QPainter p(&canvas);
			const int steps = std::max(12, outlinePx * 3);
			for (int s = 0; s != steps; ++s) {
				const auto ang = (2.0 * 3.141592653589793 * s) / steps;
				const auto rx = int(std::lround(std::cos(ang) * outlinePx));
				const auto ry = int(std::lround(std::sin(ang) * outlinePx));
				p.drawImage(rx, ry, ring);
			}
			if (outlinePx >= 4) {
				for (int s = 0; s != steps; ++s) {
					const auto ang = (2.0 * 3.141592653589793 * s) / steps;
					const auto rx = int(std::lround(std::cos(ang) * (outlinePx * 0.5)));
					const auto ry = int(std::lround(std::sin(ang) * (outlinePx * 0.5)));
					p.drawImage(rx, ry, ring);
				}
			}
		}
	}

	{
		QPainter p(&canvas);
		p.drawImage(ox, oy, work);
	}

	if (canvas.size() != targetSz) {
		canvas = canvas.scaled(targetSz, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
	}
	return canvas;
}

void ShowStickerPackBox(
		not_null<Window::SessionController*> controller,
		QStringList initialPaths) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Sticker Pack Studio"_q));
		box->setWidth(560);
		const auto content = box->verticalLayout();

		struct State {
			std::vector<StickerEntry> items;
			int selected = -1;
			uint64 nextId = 1;
			uint64 previewGen = 0;
			bool syncingControls = false;
			bool busy = false;
			QString draftDir;
			rpl::event_stream<bool> bgToggleStream;
			rpl::event_stream<bool> shadowToggleStream;
		};
		const auto st = std::make_shared<State>();
		st->draftDir = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
			.filePath(u"xogram-sticker-drafts-%1"_q.arg(QDateTime::currentMSecsSinceEpoch()));
		QDir().mkpath(st->draftDir);

		const auto findById = [=](uint64 id) -> int {
			for (int i = 0; i != int(st->items.size()); ++i) {
				if (st->items[i].id == id) return i;
			}
			return -1;
		};

		const auto loadPath = [=](const QString &path) {
			const auto mime = QMimeDatabase().mimeTypeForFile(path).name();
			StickerEntry e;
			e.id = st->nextId++;
			e.path = path;
			e.displayName = QFileInfo(path).fileName();
			e.isVideo = mime.startsWith(u"video/"_q) || mime == u"image/gif"_q;
			e.draftOraPath = QDir(st->draftDir).filePath(u"sticker_%1.ora"_q.arg(e.id));
			if (!e.isVideo) {
				QImageReader reader(path);
				reader.setAutoTransform(true);
				e.loadedImage = reader.read();
				if (e.loadedImage.isNull()) {
					return false;
				}
			}
			st->items.push_back(std::move(e));
			st->selected = int(st->items.size()) - 1;
			return true;
		};
		for (const auto &p : initialPaths) {
			loadPath(p);
		}
		if (!st->items.empty()) {
			st->selected = 0;
		}

		const auto preview = content->add(object_ptr<StickerPreviewWidget>(content));

		const auto backdropChips = content->add(object_ptr<Cards::Chips>(
			content,
			std::vector<QString>{
				u"512×512 Сетка"_q,
				u"Чат (Тёмный)"_q,
				u"Чат (Светлый)"_q,
			},
			1));
		preview->setBackdrop(StickerPreviewWidget::Backdrop::TelegramDark);
		backdropChips->chosenChanges() | rpl::on_next([=](int idx) {
			if (idx == 0) preview->setBackdrop(StickerPreviewWidget::Backdrop::Checkerboard);
			else if (idx == 1) preview->setBackdrop(StickerPreviewWidget::Backdrop::TelegramDark);
			else preview->setBackdrop(StickerPreviewWidget::Backdrop::TelegramLight);
		}, backdropChips->lifetime());

		const auto packNameField = content->add(
			object_ptr<Ui::InputField>(
				content,
				st::defaultInputField,
				rpl::single(u"Название стикерпака (например MyCoolPack)"_q),
				u"xogram_pack"_q),
			st::boxRowPadding);

		const auto list = content->add(object_ptr<Cards::CardList>(content));
		list->setEmptyText(u"Перетащи сюда фото/видео, нажми «+ Добавить файлы» или «+ Новый пустой 512×512»."_q);

		const auto syncControlsRef = std::make_shared<Fn<void()>>();
		const auto refreshPreviewRef = std::make_shared<Fn<void()>>();
		const auto rebuildListRef = std::make_shared<Fn<void()>>();

		const auto weakBox = base::make_weak(box.get());
		*refreshPreviewRef = [=] {
			if (st->selected < 0 || st->selected >= int(st->items.size())) {
				preview->setPreviewImage(QImage(), QString(), 0);
				return;
			}
			const auto &cur = st->items[st->selected];
			if (cur.isVideo) {
				preview->setPreviewImage(
					QImage(),
					u"Видео-стикер: %1 (авто 512px WebM VP9, ≤3с, ≤256 KB)"_q
						.arg(cur.displayName),
					0);
				return;
			}

			const uint64 gen = ++st->previewGen;
			const uint64 itemId = cur.id;
			const QString name = cur.displayName;
			const QString emoji = cur.emoji;
			const bool wantCutout = cur.removeBg;
			const int tol = cur.bgTolerance;
			const int outPx = cur.outlinePx;
			const QColor outCol = cur.outlineColor;
			const bool shadow = cur.dropShadow;

			const bool hasValidCutout = wantCutout
				&& !cur.cutoutCache.isNull()
				&& cur.cutoutCacheTolerance == tol;
			const QImage srcImg = hasValidCutout ? cur.cutoutCache : cur.loadedImage;
			const bool needCutoutNow = wantCutout && !hasValidCutout;

			preview->setBusy(true);
			crl::async([=] {
				QImage base = srcImg;
				QImage freshCutout;
				if (needCutoutNow) {
					freshCutout = RemoveBackgroundSmart(srcImg, tol);
					base = freshCutout;
				}
				const auto rendered = RenderStickerImage(
					base,
					false,
					tol,
					outPx,
					outCol,
					shadow);
				const qint64 estBytes = EstimateStickerWebpBytes(rendered);
				crl::on_main([=] {
					if (!weakBox) return;
					if (needCutoutNow && !freshCutout.isNull()) {
						const int idx = findById(itemId);
						if (idx >= 0) {
							st->items[idx].cutoutCache = freshCutout;
							st->items[idx].cutoutCacheTolerance = tol;
						}
					}
					if (st->previewGen != gen) return;
					preview->setPreviewImage(
						rendered,
						u"%1 · %2×%3 px · %4"_q
							.arg(name)
							.arg(rendered.width())
							.arg(rendered.height())
							.arg(emoji),
						estBytes);
				});
			});
		};

		*rebuildListRef = [=] {
			auto cards = std::vector<Cards::Card>();
			for (auto i = 0; i != int(st->items.size()); ++i) {
				const auto &it = st->items[i];
				auto badges = std::vector<Cards::Badge>();
				badges.push_back({
					it.isVideo ? u"video 512px"_q : u"512×512"_q,
					(i == st->selected) ? Cards::BadgeKind::Accent : Cards::BadgeKind::Muted,
				});
				if (!it.isVideo && it.outlinePx > 0) {
					badges.push_back({ u"контур %1px"_q.arg(it.outlinePx), Cards::BadgeKind::Muted });
				}
				if (!it.isVideo && QFile::exists(it.draftOraPath)) {
					badges.push_back({ u"Canvas"_q, Cards::BadgeKind::Accent });
				}
				cards.push_back({
					.id = QString::number(i),
					.title = u"%1  %2"_q.arg(it.emoji, it.displayName),
					.subtitle = (i == st->selected)
						? u"Выбран · Настрой контур, эмодзи или открой в xogram Canvas"_q
						: u"Нажми для предпросмотра 512×512"_q,
					.badges = std::move(badges),
					.action = u"Удалить"_q,
				});
			}
			list->setCards(std::move(cards));
			if (*syncControlsRef) (*syncControlsRef)();
			(*refreshPreviewRef)();
		};

		preview->setDropCallback([=](QStringList paths) {
			int added = 0;
			for (const auto &p : paths) {
				if (loadPath(p)) ++added;
			}
			if (added > 0) {
				(*rebuildListRef)();
				box->showToast(u"Добавлено %1 файл(ов) в стикерпак!"_q.arg(added));
			}
		});

		static const std::vector<QString> kEmojis = {
			u"✨"_q, u"🔥"_q, u"😂"_q, u"❤️"_q, u"💀"_q, u"😎"_q, u"🫡"_q, u"👀"_q, u"Другой…"_q
		};
		const auto emojiChips = content->add(object_ptr<Cards::Chips>(
			content,
			kEmojis,
			0));
		emojiChips->chosenChanges() | rpl::on_next([=](int idx) {
			if (st->syncingControls || st->selected < 0 || st->selected >= int(st->items.size())) return;
			if (idx == int(kEmojis.size()) - 1) {
				bool ok = false;
				const auto custom = QInputDialog::getText(
					box.get(), u"Эмодзи стикера"_q, u"Введи эмодзи для выбранного стикера:"_q,
					QLineEdit::Normal, st->items[st->selected].emoji, &ok).trimmed();
				if (ok && !custom.isEmpty()) {
					st->items[st->selected].emoji = custom;
					(*rebuildListRef)();
				}
				return;
			}
			if (idx >= 0 && idx < int(kEmojis.size()) - 1) {
				st->items[st->selected].emoji = kEmojis[idx];
				(*rebuildListRef)();
			}
		}, emojiChips->lifetime());

		const auto bgBtn = Settings::AddButtonWithIcon(
			content,
			rpl::single(u"Авто-удаление фона (умная вырезка)"_q),
			st::settingsButtonNoIcon);
		bgBtn->toggleOn(rpl::single(false) | rpl::then(st->bgToggleStream.events()));
		bgBtn->toggledChanges() | rpl::on_next([=](bool v) {
			if (st->syncingControls || st->selected < 0 || st->selected >= int(st->items.size())) return;
			st->items[st->selected].removeBg = v;
			(*refreshPreviewRef)();
		}, bgBtn->lifetime());

		const auto tolChips = content->add(object_ptr<Cards::Chips>(
			content,
			std::vector<QString>{
				u"Порог фона: Мягкий"_q,
				u"Средний"_q,
				u"Сильный"_q,
				u"Макс"_q,
			},
			1));
		tolChips->chosenChanges() | rpl::on_next([=](int idx) {
			if (st->syncingControls || st->selected < 0 || st->selected >= int(st->items.size())) return;
			constexpr int vals[4] = { 22, 34, 52, 72 };
			st->items[st->selected].bgTolerance = vals[std::clamp(idx, 0, 3)];
			if (st->items[st->selected].removeBg) (*refreshPreviewRef)();
		}, tolChips->lifetime());

		const auto outlineChips = content->add(object_ptr<Cards::Chips>(
			content,
			std::vector<QString>{
				u"Контур: Выкл"_q,
				u"4px"_q,
				u"6px"_q,
				u"10px"_q,
				u"14px"_q,
			},
			2));
		outlineChips->chosenChanges() | rpl::on_next([=](int idx) {
			if (st->syncingControls || st->selected < 0 || st->selected >= int(st->items.size())) return;
			constexpr int px[5] = { 0, 4, 6, 10, 14 };
			st->items[st->selected].outlinePx = px[std::clamp(idx, 0, 4)];
			(*rebuildListRef)();
		}, outlineChips->lifetime());

		const auto colorChips = content->add(object_ptr<Cards::Chips>(
			content,
			std::vector<QString>{
				u"Белый"_q,
				u"Чёрный"_q,
				u"Жёлтый"_q,
				u"Неон"_q,
				u"Розовый"_q,
				u"Свой цвет…"_q,
			},
			0));
		colorChips->chosenChanges() | rpl::on_next([=](int idx) {
			if (st->syncingControls || st->selected < 0 || st->selected >= int(st->items.size())) return;
			if (idx == 5) {
				const QColor c = QColorDialog::getColor(st->items[st->selected].outlineColor, box.get(), u"Цвет контура стикера"_q);
				if (c.isValid()) {
					st->items[st->selected].outlineColor = c;
					(*refreshPreviewRef)();
				}
				return;
			}
			const QColor cols[5] = {
				Qt::white,
				QColor(0x11, 0x13, 0x18),
				QColor(0xfa, 0xcc, 0x15),
				QColor(0x38, 0xbd, 0xf8),
				QColor(0xf4, 0x3f, 0x5e),
			};
			st->items[st->selected].outlineColor = cols[std::clamp(idx, 0, 4)];
			(*refreshPreviewRef)();
		}, colorChips->lifetime());

		const auto shadowBtn = Settings::AddButtonWithIcon(
			content,
			rpl::single(u"Мягкая тень под стикером"_q),
			st::settingsButtonNoIcon);
		shadowBtn->toggleOn(rpl::single(true) | rpl::then(st->shadowToggleStream.events()));
		shadowBtn->toggledChanges() | rpl::on_next([=](bool v) {
			if (st->syncingControls || st->selected < 0 || st->selected >= int(st->items.size())) return;
			st->items[st->selected].dropShadow = v;
			(*refreshPreviewRef)();
		}, shadowBtn->lifetime());

		*syncControlsRef = [=] {
			if (st->selected < 0 || st->selected >= int(st->items.size())) return;
			const auto &cur = st->items[st->selected];
			st->syncingControls = true;
			st->bgToggleStream.fire_copy(cur.removeBg);
			st->shadowToggleStream.fire_copy(cur.dropShadow);
			st->syncingControls = false;
		};

		const auto orderChips = content->add(object_ptr<Cards::Chips>(
			content,
			std::vector<QString>{
				u"↑ Выше"_q,
				u"↓ Ниже"_q,
				u"Дублировать"_q,
				u"Стиль ко всем"_q,
			},
			-1));
		orderChips->chosenChanges() | rpl::on_next([=](int idx) {
			if (st->selected < 0 || st->selected >= int(st->items.size())) return;
			if (idx == 0 && st->selected > 0) {
				std::swap(st->items[st->selected], st->items[st->selected - 1]);
				--st->selected;
				(*rebuildListRef)();
			} else if (idx == 1 && st->selected + 1 < int(st->items.size())) {
				std::swap(st->items[st->selected], st->items[st->selected + 1]);
				++st->selected;
				(*rebuildListRef)();
			} else if (idx == 2) {
				auto copy = st->items[st->selected];
				copy.id = st->nextId++;
				copy.displayName += u" (копия)"_q;
				const QString newDraft = QDir(st->draftDir).filePath(u"sticker_%1.ora"_q.arg(copy.id));
				if (QFile::exists(copy.draftOraPath)) QFile::copy(copy.draftOraPath, newDraft);
				copy.draftOraPath = newDraft;
				st->items.insert(st->items.begin() + st->selected + 1, std::move(copy));
				++st->selected;
				(*rebuildListRef)();
			} else if (idx == 3) {
				const auto src = st->items[st->selected];
				for (auto &it : st->items) {
					if (it.isVideo) continue;
					it.removeBg = src.removeBg;
					it.bgTolerance = src.bgTolerance;
					it.outlinePx = src.outlinePx;
					it.outlineColor = src.outlineColor;
					it.dropShadow = src.dropShadow;
				}
				(*rebuildListRef)();
				box->showToast(u"Стиль применён ко всем стикерам пака!"_q);
			}
		}, orderChips->lifetime());

		list->clicks() | rpl::on_next([=](QString id) {
			const auto idx = id.toInt();
			if (idx >= 0 && idx < int(st->items.size())) {
				st->selected = idx;
				(*rebuildListRef)();
			}
		}, list->lifetime());
		list->actions() | rpl::on_next([=](QString id) {
			const auto idx = id.toInt();
			if (idx >= 0 && idx < int(st->items.size())) {
				st->items.erase(st->items.begin() + idx);
				if (st->selected >= int(st->items.size())) {
					st->selected = int(st->items.size()) - 1;
				}
				(*rebuildListRef)();
			}
		}, list->lifetime());

		const auto openEntryInCanvas = [=](int idx) {
			if (idx < 0 || idx >= int(st->items.size())) return;
			const auto &entry = st->items[idx];
			if (entry.isVideo) {
				box->showToast(u"Canvas редактирует статичные стикеры; видео авто-конвертируются в 512px WebM."_q);
				return;
			}
			const uint64 targetId = entry.id;
			const QString title = entry.displayName;
			const QString draftPath = entry.draftOraPath;
			const int outPx = entry.outlinePx;
			const QColor outCol = entry.outlineColor;
			const bool shadow = entry.dropShadow;

			const bool needCutout = entry.removeBg && entry.cutoutCache.isNull() && !QFile::exists(draftPath);
			const QImage rawSrc = (!entry.cutoutCache.isNull() && entry.removeBg) ? entry.cutoutCache : entry.loadedImage;
			const int tol = entry.bgTolerance;

			auto launch = [=](QImage prepImg) {
				if (!weakBox) return;
				Xogram::Studio::OpenStudio({
					.image = prepImg,
					.title = title,
					.newSize = QSize(kStickerSide, kStickerSide),
					.done = crl::guard(box, [=](QImage edited, const Xogram::Studio::Document &) {
						const int curIdx = findById(targetId);
						if (!edited.isNull() && curIdx >= 0) {
							auto &it = st->items[curIdx];
							it.loadedImage = edited;
							it.cutoutCache = QImage();
							it.cutoutCacheTolerance = -1;
							it.removeBg = false;
							it.outlinePx = 0;
							it.dropShadow = false;
							st->selected = curIdx;
							(*rebuildListRef)();
							box->showToast(u"✓ Стикер обновлён из xogram Canvas (512×512)!"_q);
						}
					}),
					.stickerMode = true,
					.stickerOutlinePx = outPx,
					.stickerOutlineColor = outCol,
					.stickerDropShadow = shadow,
					.draftOraPath = draftPath,
				});
			};

			if (needCutout && !rawSrc.isNull()) {
				preview->setBusy(true);
				box->showToast(u"Подготавливаем вырезку для xogram Canvas…"_q);
				crl::async([=] {
					const auto cut = RemoveBackgroundSmart(rawSrc, tol);
					crl::on_main([=] {
						if (!weakBox) return;
						preview->setBusy(false);
						const int curIdx = findById(targetId);
						if (curIdx >= 0) {
							st->items[curIdx].cutoutCache = cut;
							st->items[curIdx].cutoutCacheTolerance = tol;
						}
						launch(cut);
					});
				});
			} else {
				launch(rawSrc);
			}
		};

		Settings::AddButtonWithIcon(
			content,
			rpl::single(u"+ Добавить фото / видео в пак…"_q),
			st::settingsButton,
			{ &st::menuIconAddToFolder }
		)->addClickHandler([=] {
			FileDialog::GetOpenPaths(
				box.get(),
				u"Выбери фото или видео для стикеров"_q,
				u"Media (*.png *.jpg *.jpeg *.webp *.bmp *.gif *.mp4 *.webm *.mov);;All Files (*)"_q,
				crl::guard(box, [=](FileDialog::OpenResult &&res) {
					int added = 0;
					for (const auto &p : res.paths) {
						if (loadPath(p)) ++added;
					}
					if (added > 0) (*rebuildListRef)();
				}));
		});

		Settings::AddButtonWithIcon(
			content,
			rpl::single(u"+ Новый пустой стикер 512×512 (в xogram Canvas)"_q),
			st::settingsButton,
			{ &st::menuIconStickers }
		)->addClickHandler([=] {
			StickerEntry e;
			e.id = st->nextId++;
			e.displayName = u"sticker_%1.png"_q.arg(e.id);
			e.path = e.displayName;
			e.emoji = u"✨"_q;
			e.isVideo = false;
			e.loadedImage = QImage(kStickerSide, kStickerSide, QImage::Format_ARGB32_Premultiplied);
			e.loadedImage.fill(Qt::transparent);
			e.removeBg = false;
			e.outlinePx = 8;
			e.outlineColor = Qt::white;
			e.dropShadow = true;
			e.draftOraPath = QDir(st->draftDir).filePath(u"sticker_%1.ora"_q.arg(e.id));
			st->items.push_back(std::move(e));
			st->selected = int(st->items.size()) - 1;
			(*rebuildListRef)();
			openEntryInCanvas(st->selected);
		});

		Settings::AddButtonWithIcon(
			content,
			rpl::single(u"Редактировать стикер в xogram Canvas (512×512)"_q),
			st::settingsButton,
			{ &st::menuIconDraw }
		)->addClickHandler([=] {
			if (st->selected < 0 || st->selected >= int(st->items.size())) {
				box->showToast(u"Сначала добавь и выбери стикер (или создай пустой 512×512)."_q);
				return;
			}
			openEntryInCanvas(st->selected);
		});

		const auto buildAndExport = [=](bool openStickersBot) {
			if (st->busy) {
				return;
			}
			if (st->items.empty()) {
				box->showToast(u"Добавь хотя бы один стикер."_q);
				return;
			}
			st->busy = true;
			auto packName = packNameField->getLastText().trimmed();
			if (packName.isEmpty()) {
				packName = u"xogram_pack"_q;
			}
			auto safePack = packName;
			safePack.replace(QRegularExpression(u"[^a-zA-Z0-9_-]+"_q), u"_"_q);
			const auto outDir = QDir(QStandardPaths::writableLocation(
				QStandardPaths::DownloadLocation)).filePath(
					u"xogram-stickers-%1"_q.arg(safePack));
			QDir().mkpath(outDir);

			box->showToast(u"Собираем %1 Telegram стикер(ов)…"_q.arg(st->items.size()));
			const auto weakCtrl = base::make_weak(controller.get());
			const auto itemsCopy = st->items;

			struct BuiltEntry { QString path; QString emoji; };
			const auto built = std::make_shared<std::vector<BuiltEntry>>();
			const auto next = std::make_shared<Fn<void(int)>>();
			*next = [=](int idx) {
				if (idx >= int(itemsCopy.size())) {
					st->busy = false;
					QFile mf(QDir(outDir).filePath(u"manifest.txt"_q));
					if (mf.open(QIODevice::WriteOnly)) {
						QStringList lines;
						lines << u"Pack: %1"_q.arg(packName);
						lines << u"How to publish: open @Stickers -> /newpack (or /addsticker) -> send each file as File (uncompressed)!"_q;
						lines << QString();
						for (const auto &b : *built) {
							lines << u"%1  %2"_q.arg(b.emoji, QFileInfo(b.path).fileName());
						}
						mf.write(lines.join('\n').toUtf8());
					}
					if (openStickersBot) {
						const auto hasVideo = std::any_of(itemsCopy.begin(), itemsCopy.end(), [](const StickerEntry &e) {
							return e.isVideo;
						});
						const auto cmd = hasVideo ? u"/newvideo"_q : u"/newpack"_q;
						QGuiApplication::clipboard()->setText(cmd);
						UrlClickHandler::Open(u"https://t.me/Stickers"_q);
						QDesktopServices::openUrl(QUrl::fromLocalFile(outDir));
						if (const auto ctrl = weakCtrl.get()) {
							ctrl->showToast(u"Экспортировано %1 стикер(ов) + скопировано %2! Отправь файлы в @Stickers."_q
								.arg(built->size())
								.arg(cmd));
						}
						if (const auto b = weakBox.get()) {
							b->closeBox();
						}
					} else {
						QDesktopServices::openUrl(QUrl::fromLocalFile(outDir));
						if (const auto b = weakBox.get()) {
							b->showToast(u"Сохранено %1 стикер(ов) в %2"_q.arg(built->size()).arg(outDir));
						}
					}
					return;
				}
				const auto &item = itemsCopy[idx];
				if (item.isVideo) {
					Xogram::Convert::Run(
						Xogram::Convert::Kind::VideoSticker,
						item.path,
						[=](QString res, QString) {
							if (!res.isEmpty()) {
								const auto dst = QDir(outDir).filePath(
									u"%1_%2.webm"_q.arg(idx + 1, 2, 10, QChar('0')).arg(QFileInfo(item.displayName).completeBaseName()));
								QFile::remove(dst);
								if (QFile::copy(res, dst)) {
									built->push_back({ dst, item.emoji });
								}
							}
							(*next)(idx + 1);
						});
				} else {
					crl::async([=] {
						const bool hasCut = item.removeBg && !item.cutoutCache.isNull() && item.cutoutCacheTolerance == item.bgTolerance;
						const auto rendered = RenderStickerImage(
							hasCut ? item.cutoutCache : item.loadedImage,
							item.removeBg && !hasCut,
							item.bgTolerance,
							item.outlinePx,
							item.outlineColor,
							item.dropShadow);
						const auto dst = QDir(outDir).filePath(
							u"%1_%2.webp"_q.arg(idx + 1, 2, 10, QChar('0')).arg(QFileInfo(item.displayName).completeBaseName()));
						const auto ok = !rendered.isNull() && SaveStickerWebp(rendered, dst);
						crl::on_main([=] {
							if (ok) {
								built->push_back({ dst, item.emoji });
							}
							(*next)(idx + 1);
						});
					});
				}
			};
			(*next)(0);
		};

		(*rebuildListRef)();

		box->addLeftButton(rpl::single(u"Экспорт папки"_q), [=] {
			buildAndExport(false);
		});
		box->addButton(rpl::single(u"Опубликовать в @Stickers"_q), [=] {
			buildAndExport(true);
		});
		box->addButton(rpl::single(u"Закрыть"_q), [=] { box->closeBox(); });
	}));
}

} // namespace Xogram::MediaTools
