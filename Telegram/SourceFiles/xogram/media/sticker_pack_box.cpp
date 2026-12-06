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

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QMimeDatabase>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtGui/QImageReader>
#include <QtGui/QImageWriter>
#include <QtGui/QPainterPath>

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

class StickerPreviewWidget final : public Ui::RpWidget {
public:
	explicit StickerPreviewWidget(QWidget *parent)
	: Ui::RpWidget(parent) {
		resize(width(), 220);
	}

	void setPreviewImage(const QImage &img, const QString &caption) {
		_preview = img.isNull()
			? QPixmap()
			: QPixmap::fromImage(img.scaled(
				192, 192, Qt::KeepAspectRatio, Qt::SmoothTransformation));
		_caption = caption;
		update();
	}

protected:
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
			false,
			false,
			double(theme.radius));

		// Transparency checkerboard in center square
		const auto side = std::min(box.height() - 28, 176);
		const auto sq = QRect(
			box.center().x() - side / 2,
			box.top() + 8,
			side,
			side);
		p.save();
		QPainterPath clip;
		clip.addRoundedRect(sq, std::min(theme.radius - 2, 12), std::min(theme.radius - 2, 12));
		p.setClipPath(clip);
		constexpr int cell = 12;
		for (int y = sq.top(); y < sq.bottom(); y += cell) {
			for (int x = sq.left(); x < sq.right(); x += cell) {
				const auto dark = (((x - sq.left()) / cell + (y - sq.top()) / cell) % 2) == 0;
				p.fillRect(x, y, cell, cell, dark ? QColor(33, 34, 39) : QColor(42, 43, 49));
			}
		}
		if (!_preview.isNull()) {
			const auto scaled = _preview.size().scaled(sq.size() - QSize(12, 12), Qt::KeepAspectRatio);
			const auto dst = QRect(
				sq.center().x() - scaled.width() / 2,
				sq.center().y() - scaled.height() / 2,
				scaled.width(),
				scaled.height());
			p.setRenderHint(QPainter::SmoothPixmapTransform, true);
			p.drawPixmap(dst, _preview);
		}
		p.restore();

		auto f = font();
		f.setPointSize(8);
		p.setFont(f);
		p.setPen(st::windowSubTextFg->c);
		p.drawText(
			QRect(box.left() + 12, sq.bottom() + 4, box.width() - 24, 18),
			Qt::AlignCenter,
			_caption.isEmpty() ? u"Add images or videos to build your sticker pack"_q : _caption);
	}

private:
	QPixmap _preview;
	QString _caption;
};

struct StickerEntry {
	QString path;
	QString emoji = u"✨"_q;
	bool isVideo = false;
	QImage loadedImage;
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
		box->setWidth(520);
		const auto content = box->verticalLayout();

		struct State {
			std::vector<StickerEntry> items;
			int selected = -1;
			bool removeBg = false;
			int bgTolerance = 34;
			int outlinePx = 6;
			bool dropShadow = true;
			bool busy = false;
		};
		const auto st = std::make_shared<State>();

		const auto loadPath = [=](const QString &path) {
			const auto mime = QMimeDatabase().mimeTypeForFile(path).name();
			StickerEntry e;
			e.path = path;
			e.isVideo = mime.startsWith(u"video/"_q) || mime == u"image/gif"_q;
			if (!e.isVideo) {
				QImageReader reader(path);
				reader.setAutoTransform(true);
				e.loadedImage = reader.read();
				if (e.loadedImage.isNull()) {
					return false;
				}
			}
			st->items.push_back(std::move(e));
			if (st->selected < 0) {
				st->selected = 0;
			}
			return true;
		};
		for (const auto &p : initialPaths) {
			loadPath(p);
		}

		const auto preview = content->add(object_ptr<StickerPreviewWidget>(content));
		const auto packNameField = content->add(
			object_ptr<Ui::InputField>(
				content,
				st::defaultInputField,
				rpl::single(u"Sticker pack name (e.g. MyCoolPack)"_q),
				u"xogram_pack"_q),
			st::boxRowPadding);

		const auto list = content->add(object_ptr<Cards::CardList>(content));
		list->setEmptyText(u"No stickers yet. Tap \"+ Add Files\" below to add PNG/JPG/WebP/MP4/GIF files."_q);

		const auto refreshPreview = [=] {
			if (st->selected < 0 || st->selected >= int(st->items.size())) {
				preview->setPreviewImage(QImage(), QString());
				return;
			}
			const auto &cur = st->items[st->selected];
			if (cur.isVideo) {
				preview->setPreviewImage(
					QImage(),
					u"Video sticker: %1 (auto 512px WebM VP9, ≤3s, ≤256 KB)"_q
						.arg(QFileInfo(cur.path).fileName()));
				return;
			}
			const auto rendered = RenderStickerImage(
				cur.loadedImage,
				st->removeBg,
				st->bgTolerance,
				st->outlinePx,
				Qt::white,
				st->dropShadow);
			preview->setPreviewImage(
				rendered,
				u"%1 · %2×%3 px · Emoji: %4"_q
					.arg(QFileInfo(cur.path).fileName())
					.arg(rendered.width())
					.arg(rendered.height())
					.arg(cur.emoji));
		};

		const auto rebuildList = [=] {
			auto cards = std::vector<Cards::Card>();
			for (auto i = 0; i != int(st->items.size()); ++i) {
				const auto &it = st->items[i];
				auto badges = std::vector<Cards::Badge>();
				badges.push_back({
					it.isVideo ? u"video 512px"_q : u"static 512px"_q,
					(i == st->selected) ? Cards::BadgeKind::Accent : Cards::BadgeKind::Muted,
				});
				cards.push_back({
					.id = QString::number(i),
					.title = u"%1  %2"_q.arg(it.emoji, QFileInfo(it.path).fileName()),
					.subtitle = (i == st->selected) ? u"Selected for preview & Studio edit"_q : u"Click to preview"_q,
					.badges = std::move(badges),
					.action = u"Remove"_q,
				});
			}
			list->setCards(std::move(cards));
			refreshPreview();
		};

		// Sticker styling controls
		const auto bgBtn = Settings::AddButtonWithIcon(
			content,
			rpl::single(u"Auto-remove background (smart cutout)"_q),
			st::settingsButtonNoIcon);
		bgBtn->toggleOn(rpl::single(st->removeBg));
		bgBtn->toggledChanges() | rpl::on_next([=](bool v) {
			st->removeBg = v;
			refreshPreview();
		}, bgBtn->lifetime());

		const auto outlineChips = content->add(object_ptr<Cards::Chips>(
			content,
			std::vector<QString>{
				u"Outline: Off"_q,
				u"Outline: 4px"_q,
				u"Outline: 6px"_q,
				u"Outline: 10px"_q,
			},
			2));
		outlineChips->chosenChanges() | rpl::on_next([=](int idx) {
			constexpr int px[4] = { 0, 4, 6, 10 };
			st->outlinePx = px[std::clamp(idx, 0, 3)];
			refreshPreview();
		}, outlineChips->lifetime());

		const auto shadowBtn = Settings::AddButtonWithIcon(
			content,
			rpl::single(u"Soft drop shadow"_q),
			st::settingsButtonNoIcon);
		shadowBtn->toggleOn(rpl::single(st->dropShadow));
		shadowBtn->toggledChanges() | rpl::on_next([=](bool v) {
			st->dropShadow = v;
			refreshPreview();
		}, shadowBtn->lifetime());

		list->clicks() | rpl::on_next([=](QString id) {
			const auto idx = id.toInt();
			if (idx >= 0 && idx < int(st->items.size())) {
				st->selected = idx;
				rebuildList();
			}
		}, list->lifetime());
		list->actions() | rpl::on_next([=](QString id) {
			const auto idx = id.toInt();
			if (idx >= 0 && idx < int(st->items.size())) {
				st->items.erase(st->items.begin() + idx);
				if (st->selected >= int(st->items.size())) {
					st->selected = int(st->items.size()) - 1;
				}
				rebuildList();
			}
		}, list->lifetime());

		// Action buttons row inside content
		Settings::AddButtonWithIcon(
			content,
			rpl::single(u"+ Add Images / Videos to Pack…"_q),
			st::settingsButton,
			{ &st::menuIconAddToFolder }
		)->addClickHandler([=] {
			FileDialog::GetOpenPaths(
				box.get(),
				u"Choose images or videos for stickers"_q,
				u"Media (*.png *.jpg *.jpeg *.webp *.bmp *.gif *.mp4 *.webm *.mov);;All Files (*)"_q,
				crl::guard(box, [=](FileDialog::OpenResult &&res) {
					int added = 0;
					for (const auto &p : res.paths) {
						if (loadPath(p)) {
							++added;
						}
					}
					if (added > 0) {
						rebuildList();
					}
				}));
		});

		Settings::AddButtonWithIcon(
			content,
			rpl::single(u"Edit Selected Sticker in xogram Studio"_q),
			st::settingsButton,
			{ &st::menuIconDraw }
		)->addClickHandler([=] {
			if (st->selected < 0 || st->selected >= int(st->items.size())) {
				box->showToast(u"Add and select an image sticker first."_q);
				return;
			}
			const auto idx = st->selected;
			if (st->items[idx].isVideo) {
				box->showToast(u"Studio edits static images; videos auto-convert to 512px WebM."_q);
				return;
			}
			const auto initial = RenderStickerImage(
				st->items[idx].loadedImage,
				st->removeBg,
				st->bgTolerance,
				0,
				Qt::white,
				false);
			Xogram::Studio::OpenStudio({
				.image = initial,
				.title = QFileInfo(st->items[idx].path).fileName(),
				.done = crl::guard(box, [=](QImage edited, const Xogram::Studio::Document &) {
					if (!edited.isNull() && idx < int(st->items.size())) {
						st->items[idx].loadedImage = edited;
						st->removeBg = false;
						refreshPreview();
						box->showToast(u"Sticker updated from xogram Studio!"_q);
					}
				}),
			});
		});

		const auto buildAndExport = [=](bool openStickersBot) {
			if (st->busy) {
				return;
			}
			if (st->items.empty()) {
				box->showToast(u"Add at least one image or video first."_q);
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

			box->showToast(u"Building %1 Telegram sticker(s)…"_q.arg(st->items.size()));
			const auto weakBox = base::make_weak(box.get());
			const auto weakCtrl = base::make_weak(controller.get());
			const auto itemsCopy = st->items;
			const auto removeBg = st->removeBg;
			const auto tol = st->bgTolerance;
			const auto outline = st->outlinePx;
			const auto shadow = st->dropShadow;

			const auto built = std::make_shared<QStringList>();
			const auto next = std::make_shared<Fn<void(int)>>();
			*next = [=](int idx) {
				if (idx >= int(itemsCopy.size())) {
					st->busy = false;
					// Write manifest.txt
					QFile mf(QDir(outDir).filePath(u"manifest.txt"_q));
					if (mf.open(QIODevice::WriteOnly)) {
						QStringList lines;
						lines << u"Pack: %1"_q.arg(packName);
						lines << u"How to publish: open @Stickers -> /newpack (or /addsticker) -> send each file as File (uncompressed)!"_q;
						lines << QString();
						for (const auto &f : *built) {
							lines << QFileInfo(f).fileName();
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
							ctrl->showToast(u"Exported %1 sticker(s) + copied %2! Drop files into @Stickers."_q
								.arg(built->size())
								.arg(cmd));
						}
						if (const auto b = weakBox.get()) {
							b->closeBox();
						}
					} else {
						QDesktopServices::openUrl(QUrl::fromLocalFile(outDir));
						if (const auto b = weakBox.get()) {
							b->showToast(u"Saved %1 sticker(s) to %2"_q.arg(built->size()).arg(outDir));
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
									u"%1_%2.webm"_q.arg(idx + 1, 2, 10, QChar('0')).arg(QFileInfo(item.path).completeBaseName()));
								QFile::remove(dst);
								if (QFile::copy(res, dst)) {
									built->push_back(dst);
								}
							}
							(*next)(idx + 1);
						});
				} else {
					crl::async([=] {
						const auto rendered = RenderStickerImage(
							item.loadedImage, removeBg, tol, outline, Qt::white, shadow);
						const auto dst = QDir(outDir).filePath(
							u"%1_%2.webp"_q.arg(idx + 1, 2, 10, QChar('0')).arg(QFileInfo(item.path).completeBaseName()));
						const auto ok = !rendered.isNull() && SaveStickerWebp(rendered, dst);
						crl::on_main([=] {
							if (ok) {
								built->push_back(dst);
							}
							(*next)(idx + 1);
						});
					});
				}
			};
			(*next)(0);
		};

		rebuildList();

		box->addLeftButton(rpl::single(u"Export Folder"_q), [=] {
			buildAndExport(false);
		});
		box->addButton(rpl::single(u"Publish via @Stickers"_q), [=] {
			buildAndExport(true);
		});
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
}

} // namespace Xogram::MediaTools
