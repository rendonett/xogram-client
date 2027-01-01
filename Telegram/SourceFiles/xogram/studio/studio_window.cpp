// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/studio/studio_window.h"

#include "xogram/studio/studio_import.h"
#include "xogram/studio/studio_select.h"
#include "xogram/studio/studio_timeline.h"
#include "media/media_video_encode.h"
#include "xogram/media/sticker_pack_box.h"
#include "xogram/plugins/xogram_plugins.h"
#include "base/random.h"
#include "base/timer.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_thread.h"
#include "main/main_session.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/delayed_activation.h"
#include "ui/painter.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_controller.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "xogram/editor/shortcuts.h"
#include "xogram/studio/studio_adjust.h"
#include "xogram/studio/studio_canvas.h"
#include "xogram/studio/studio_document.h"
#include "xogram/studio/studio_panels.h"
#include "xogram/studio/studio_widgets.h"
#include "xogram/ui/in_window_peer_picker.h"
#include "styles/style_basic.h"
#include "styles/style_widgets.h"

#include <QtCore/QBuffer>
#include <QtCore/QMimeData>
#include <QtCore/QUrl>
#include <QtGui/QDesktopServices>
#include <QtGui/QDragEnterEvent>
#include <QtGui/QDropEvent>
#include <QtGui/QImageReader>
#include <QtGui/QImageWriter>
#include <QtWidgets/QColorDialog>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QComboBox>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtCore/QTimer>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtGui/QScreen>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace Xogram::Studio {
namespace {

constexpr auto kMaxSide = 16384;

[[nodiscard]] QString SettingsPath() {
	return cWorkingDir() + u"xogram/studio.json"_q;
}

[[nodiscard]] QString DialogStyle() {
	const auto &t = CurrentTheme();
	return u"QDialog { background: %1; } QLabel, QCheckBox { color: %2; } "
		"QSpinBox, QLineEdit, QPlainTextEdit, QComboBox { background: %3; color: %2; "
		"border: 1px solid %4; border-radius: 6px; padding: 4px 6px; "
		"selection-background-color: %5; } "
		"QPushButton { background: %3; color: %2; border: 1px solid %4; "
		"border-radius: 7px; padding: 6px 14px; } "
		"QPushButton:hover { background: %6; } "
		"QPushButton:checked { background: %5; color: %7; border: none; } "
		"QPushButton#accent { background: %5; color: %7; border: none; }"_q
		.arg(t.window.name(), t.fg.name(), t.panel.name(), t.border.name(),
			t.accent.name(), t.hover.name(), t.accentFg.name());
}

struct NewCanvas {
	QSize size;
	QColor background;
};

[[nodiscard]] std::optional<NewCanvas> AskNewCanvas(
		QWidget *parent,
		QSize initial,
		QColor second) {
	auto dialog = QDialog(parent);
	dialog.setWindowTitle(u"New picture"_q);
	dialog.setStyleSheet(DialogStyle());
	auto layout = new QVBoxLayout(&dialog);
	layout->setSpacing(10);
	auto title = new QLabel(u"Size of the picture"_q);
	auto titleFont = st::semiboldFont->f;
	titleFont.setPixelSize(st::semiboldFont->f.pixelSize() + 3);
	title->setFont(titleFont);
	layout->addWidget(title);
	auto presets = new QGridLayout();
	struct Preset {
		const char *name;
		QSize size;
	};
	const auto list = std::array<Preset, 8>{ {
		{ "Screen 1920×1080", { 1920, 1080 } },
		{ "4K 3840×2160", { 3840, 2160 } },
		{ "Square 2048", { 2048, 2048 } },
		{ "Phone 1080×1920", { 1080, 1920 } },
		{ "A4 300 dpi", { 2480, 3508 } },
		{ "A5 300 dpi", { 1748, 2480 } },
		{ "Sticker 512", { 512, 512 } },
		{ "Note 1600×1000", { 1600, 1000 } },
	} };
	auto width = new QSpinBox();
	auto height = new QSpinBox();
	for (const auto box : { width, height }) {
		box->setRange(1, kMaxSide);
		box->setSuffix(u" px"_q);
	}
	width->setValue(initial.width());
	height->setValue(initial.height());
	for (auto i = 0; i != int(list.size()); ++i) {
		auto button = new QPushButton(QString::fromUtf8(list[i].name));
		const auto size = list[i].size;
		QObject::connect(button, &QPushButton::clicked, [=] {
			width->setValue(size.width());
			height->setValue(size.height());
		});
		presets->addWidget(button, i / 2, i % 2);
	}
	layout->addLayout(presets);
	auto sizes = new QHBoxLayout();
	sizes->addWidget(new QLabel(u"Width"_q));
	sizes->addWidget(width);
	sizes->addSpacing(8);
	sizes->addWidget(new QLabel(u"Height"_q));
	sizes->addWidget(height);
	auto swap = new QPushButton(u"⇄"_q);
	QObject::connect(swap, &QPushButton::clicked, [=] {
		const auto w = width->value();
		width->setValue(height->value());
		height->setValue(w);
	});
	sizes->addWidget(swap);
	layout->addLayout(sizes);
	layout->addWidget(new QLabel(u"Background"_q));
	auto backgrounds = new QHBoxLayout();
	auto white = new QPushButton(u"White"_q);
	auto clear = new QPushButton(u"Transparent"_q);
	auto colored = new QPushButton(u"Second color"_q);
	for (const auto button : { white, clear, colored }) {
		button->setCheckable(true);
		button->setAutoExclusive(true);
		backgrounds->addWidget(button);
	}
	white->setChecked(true);
	layout->addLayout(backgrounds);
	auto buttons = new QHBoxLayout();
	buttons->addStretch();
	auto cancel = new QPushButton(u"Cancel"_q);
	auto create = new QPushButton(u"Create"_q);
	create->setObjectName(u"accent"_q);
	create->setDefault(true);
	buttons->addWidget(cancel);
	buttons->addWidget(create);
	layout->addLayout(buttons);
	QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
	QObject::connect(create, &QPushButton::clicked, &dialog, &QDialog::accept);
	if (dialog.exec() != QDialog::Accepted) {
		return std::nullopt;
	}
	return NewCanvas{
		.size = QSize(width->value(), height->value()),
		.background = white->isChecked()
			? QColor(255, 255, 255)
			: clear->isChecked()
			? QColor(Qt::transparent)
			: second,
	};
}

[[nodiscard]] std::optional<QSize> AskSize(
		QWidget *parent,
		const QString &title,
		QSize current,
		bool keepRatio) {
	auto dialog = QDialog(parent);
	dialog.setWindowTitle(title);
	dialog.setStyleSheet(DialogStyle());
	auto layout = new QVBoxLayout(&dialog);
	auto row = new QHBoxLayout();
	auto width = new QSpinBox();
	auto height = new QSpinBox();
	for (const auto box : { width, height }) {
		box->setRange(1, kMaxSide);
		box->setSuffix(u" px"_q);
	}
	width->setValue(current.width());
	height->setValue(current.height());
	row->addWidget(new QLabel(u"Width"_q));
	row->addWidget(width);
	row->addWidget(new QLabel(u"Height"_q));
	row->addWidget(height);
	layout->addLayout(row);
	auto ratio = new QCheckBox(u"Keep the proportions"_q);
	ratio->setChecked(keepRatio);
	layout->addWidget(ratio);
	const auto aspect = current.width() / double(std::max(current.height(), 1));
	auto guard = std::make_shared<bool>(false);
	QObject::connect(width, &QSpinBox::valueChanged, [=](int value) {
		if (ratio->isChecked() && !*guard) {
			*guard = true;
			height->setValue(std::max(1, int(std::round(value / aspect))));
			*guard = false;
		}
	});
	QObject::connect(height, &QSpinBox::valueChanged, [=](int value) {
		if (ratio->isChecked() && !*guard) {
			*guard = true;
			width->setValue(std::max(1, int(std::round(value * aspect))));
			*guard = false;
		}
	});
	auto buttons = new QHBoxLayout();
	buttons->addStretch();
	auto cancel = new QPushButton(u"Cancel"_q);
	auto ok = new QPushButton(u"Apply"_q);
	ok->setObjectName(u"accent"_q);
	ok->setDefault(true);
	buttons->addWidget(cancel);
	buttons->addWidget(ok);
	layout->addLayout(buttons);
	QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
	QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
	if (dialog.exec() != QDialog::Accepted) {
		return std::nullopt;
	}
	return QSize(width->value(), height->value());
}

[[nodiscard]] std::optional<QString> AskText(
		QWidget *parent,
		const QString &initial = QString()) {
	auto dialog = QDialog(parent);
	dialog.setWindowTitle(u"Text"_q);
	dialog.setStyleSheet(DialogStyle());
	auto layout = new QVBoxLayout(&dialog);
	auto field = new QPlainTextEdit();
	field->setMinimumSize(360, 120);
	field->setPlainText(initial);
	field->selectAll();
	layout->addWidget(field);
	auto buttons = new QHBoxLayout();
	buttons->addStretch();
	auto cancel = new QPushButton(u"Cancel"_q);
	auto ok = new QPushButton(initial.isEmpty() ? u"Add"_q : u"Save"_q);
	ok->setObjectName(u"accent"_q);
	buttons->addWidget(cancel);
	buttons->addWidget(ok);
	layout->addLayout(buttons);
	QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
	QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
	field->setFocus();
	if (dialog.exec() != QDialog::Accepted
		|| field->toPlainText().trimmed().isEmpty()) {
		return std::nullopt;
	}
	return field->toPlainText();
}


[[nodiscard]] QImage Watermarked(QImage image, const QString &text) {
	if (text.trimmed().isEmpty()) {
		return image;
	}
	auto font = QFont();
	font.setPixelSize(std::max(
		int(std::min(image.width(), image.height()) * 0.045),
		12));
	font.setBold(true);
	const auto metrics = QFontMetrics(font);
	const auto margin = font.pixelSize();
	const auto at = QPoint(
		image.width() - metrics.horizontalAdvance(text) - margin,
		image.height() - margin - metrics.descent());
	auto p = QPainter(&image);
	p.setRenderHint(QPainter::TextAntialiasing);
	p.setFont(font);
	p.setOpacity(0.75);
	p.setPen(QColor(0, 0, 0, 160));
	p.drawText(at + QPoint(1, 2), text);
	p.setPen(QColor(255, 255, 255));
	p.drawText(at, text);
	return image;
}

void ShowBatch(QWidget *parent) {
	auto dialog = QDialog(parent);
	dialog.setWindowTitle(u"Process many pictures"_q);
	dialog.setStyleSheet(DialogStyle());
	dialog.setMinimumWidth(460);
	auto layout = new QVBoxLayout(&dialog);
	auto paths = std::make_shared<QStringList>();
	auto folder = std::make_shared<QString>();
	auto filesRow = new QHBoxLayout();
	auto filesLabel = new QLabel(u"No pictures chosen"_q);
	auto choose = new QPushButton(u"Choose pictures…"_q);
	filesRow->addWidget(filesLabel, 1);
	filesRow->addWidget(choose);
	layout->addLayout(filesRow);
	const auto combo = [&](const QString &label, QStringList items) {
		auto row = new QHBoxLayout();
		row->addWidget(new QLabel(label), 1);
		auto box = new QComboBox();
		box->addItems(items);
		row->addWidget(box);
		layout->addLayout(row);
		return box;
	};
	const auto sizes = std::vector<int>{ 0, 2560, 1920, 1280, 1080, 512 };
	auto size = combo(u"Longest side"_q, {
		u"Keep"_q, u"2560 px"_q, u"1920 px"_q, u"1280 px"_q, u"1080 px"_q,
		u"512 px"_q });
	auto looks = QStringList{ u"None"_q };
	looks.append(PresetNames());
	auto look = combo(u"Look"_q, looks);
	auto format = combo(u"Save as"_q, {
		u"Same format"_q, u"JPEG"_q, u"PNG"_q, u"WebP"_q });
	auto markRow = new QHBoxLayout();
	markRow->addWidget(new QLabel(u"Watermark"_q), 1);
	auto mark = new QLineEdit();
	mark->setPlaceholderText(u"none, or text like @me"_q);
	markRow->addWidget(mark);
	layout->addLayout(markRow);
	auto outRow = new QHBoxLayout();
	auto outLabel = new QLabel(u"Into: next to the pictures, folder xogram"_q);
	auto outChoose = new QPushButton(u"Folder…"_q);
	outRow->addWidget(outLabel, 1);
	outRow->addWidget(outChoose);
	layout->addLayout(outRow);
	auto status = new QLabel(QString());
	layout->addWidget(status);
	auto buttons = new QHBoxLayout();
	buttons->addStretch();
	auto close = new QPushButton(u"Close"_q);
	auto run = new QPushButton(u"Process"_q);
	run->setObjectName(u"accent"_q);
	buttons->addWidget(close);
	buttons->addWidget(run);
	layout->addLayout(buttons);
	QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
	QObject::connect(choose, &QPushButton::clicked, [&] {
		const auto chosen = QFileDialog::getOpenFileNames(
			&dialog,
			u"Pictures"_q,
			QString(),
			u"Pictures (*.png *.jpg *.jpeg *.webp *.bmp)"_q);
		if (!chosen.isEmpty()) {
			*paths = chosen;
			filesLabel->setText(u"%1 pictures"_q.arg(chosen.size()));
		}
	});
	QObject::connect(outChoose, &QPushButton::clicked, [&] {
		const auto chosen = QFileDialog::getExistingDirectory(
			&dialog,
			u"Save into"_q);
		if (!chosen.isEmpty()) {
			*folder = chosen;
			outLabel->setText(u"Into: "_q + chosen);
		}
	});
	const auto guard = std::make_shared<bool>(true);
	QObject::connect(run, &QPushButton::clicked, [&] {
		if (paths->isEmpty()) {
			status->setText(u"Choose the pictures first."_q);
			return;
		}
		const auto list = *paths;
		const auto target = folder->isEmpty()
			? QDir(QFileInfo(list.front()).absolutePath()).filePath(u"xogram"_q)
			: *folder;
		const auto side = sizes[size->currentIndex()];
		const auto preset = (look->currentIndex() > 0)
			? look->currentText()
			: QString();
		const auto kind = format->currentIndex();
		const auto text = mark->text().trimmed();
		const auto weakStatus = QPointer<QLabel>(status);
		const auto weakRun = QPointer<QPushButton>(run);
		run->setEnabled(false);
		status->setText(u"Working…"_q);
		crl::async([=] {
			QDir().mkpath(target);
			auto done = 0;
			for (const auto &path : list) {
				auto reader = QImageReader(path);
				reader.setAutoTransform(true);
				auto image = reader.read().convertToFormat(
					QImage::Format_ARGB32_Premultiplied);
				if (image.isNull()) {
					continue;
				}
				if (!preset.isEmpty()) {
					image = ApplyAdjustments(
						image,
						PresetAdjustments(preset, image));
				}
				if (side && std::max(image.width(), image.height()) > side) {
					image = image.scaled(
						side,
						side,
						Qt::KeepAspectRatio,
						Qt::SmoothTransformation);
				}
				image = Watermarked(std::move(image), text);
				const auto source = QFileInfo(path);
				const auto extension = (kind == 1)
					? u"jpg"_q
					: (kind == 2)
					? u"png"_q
					: (kind == 3)
					? u"webp"_q
					: source.suffix().toLower();
				if (extension == u"jpg"_q || extension == u"jpeg"_q) {
					auto opaque = QImage(image.size(), QImage::Format_RGB32);
					opaque.fill(Qt::white);
					auto p = QPainter(&opaque);
					p.drawImage(0, 0, image);
					p.end();
					image = std::move(opaque);
				}
				auto out = QDir(target).filePath(
					source.completeBaseName() + u"."_q + extension);
				for (auto i = 2; QFile::exists(out); ++i) {
					out = QDir(target).filePath(u"%1 (%2).%3"_q.arg(
						source.completeBaseName()).arg(i).arg(extension));
				}
				if (image.save(out, nullptr, 90)) {
					++done;
				}
				crl::on_main([=] {
					if (weakStatus) {
						weakStatus->setText(u"%1 of %2…"_q.arg(done).arg(list.size()));
					}
				});
			}
			crl::on_main([=] {
				if (weakStatus) {
					weakStatus->setText(u"Done: %1 of %2 pictures in %3"_q
						.arg(done).arg(list.size()).arg(target));
				}
				if (weakRun) {
					weakRun->setEnabled(true);
				}
				QDesktopServices::openUrl(QUrl::fromLocalFile(target));
			});
		});
	});
	dialog.exec();
}

// Live Telegram Chat Sticker Preview + Non-Destructive Sticker Finishing Dock.
class StickerPreviewDock final : public Ui::RpWidget {
public:
	StickerPreviewDock(
		QWidget *parent,
		Fn<Document*()> document,
		Fn<void()> onStyleChanged,
		Fn<void()> onCutBg)
	: RpWidget(parent)
	, _document(std::move(document))
	, _onStyleChanged(std::move(onStyleChanged))
	, _onCutBg(std::move(onCutBg)) {
		setMouseTracking(true);
		const auto bgNames = std::array<QString, 3>{
			u"Dark"_q, u"Light"_q, u"Wallpaper"_q,
		};
		for (int i = 0; i != 3; ++i) {
			auto *btn = Ui::CreateChild<TextButton>(this, bgNames[i]);
			btn->setActive(i == _bgMode);
			btn->setClickedCallback([=](QPoint) {
				_bgMode = i;
				for (int k = 0; k != 3; ++k) {
					_bgBtns[k]->setActive(k == _bgMode);
				}
				update();
			});
			_bgBtns[i] = btn;
		}
		_outlineSlider = Ui::CreateChild<ValueSlider>(this, ValueSlider::Args{
			.label = u"Outline"_q,
			.value = 0.,
			.min = 0.,
			.max = 20.,
			.suffix = u" px"_q,
			.changed = [=](double v) {
				updateStickerStyle([=](LayerStyle &s) {
					s.strokeWidth = std::clamp(int(std::lround(v)), 0, 20);
					s.strokeEnabled = (s.strokeWidth > 0);
					s.strokePosition = LayerStyle::StrokePosition::Outside;
				});
			},
		});
		_shadowToggle = Ui::CreateChild<TextButton>(this, u"Drop Shadow: OFF"_q);
		_shadowToggle->setClickedCallback([=](QPoint) {
			updateStickerStyle([](LayerStyle &s) {
				s.dropShadowEnabled = !s.dropShadowEnabled;
			});
			syncFromDocument();
		});
		_shadowBlur = Ui::CreateChild<ValueSlider>(this, ValueSlider::Args{
			.label = u"Shadow Blur"_q,
			.value = 10.,
			.min = 2.,
			.max = 24.,
			.suffix = u" px"_q,
			.changed = [=](double v) {
				updateStickerStyle([=](LayerStyle &s) {
					s.dropShadowBlur = std::clamp(int(std::lround(v)), 2, 24);
					if (!s.dropShadowEnabled) {
						s.dropShadowEnabled = true;
					}
				});
				syncFromDocument();
			},
		});
		_shadowOpacity = Ui::CreateChild<ValueSlider>(this, ValueSlider::Args{
			.label = u"Shadow Opacity"_q,
			.value = 0.5,
			.min = 0.05,
			.max = 1.,
			.suffix = u"%"_q,
			.display = 100.,
			.changed = [=](double v) {
				updateStickerStyle([=](LayerStyle &s) {
					s.dropShadowOpacity = std::clamp(v, 0.05, 1.);
					if (!s.dropShadowEnabled) {
						s.dropShadowEnabled = true;
					}
				});
				syncFromDocument();
			},
		});
		_cutBgBtn = Ui::CreateChild<TextButton>(this, u"✂ Cut Background"_q, true);
		_cutBgBtn->setClickedCallback([=](QPoint) {
			if (!_cuttingBg && _onCutBg) {
				_onCutBg();
			}
		});
		ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());
	}

	void setPreviewImage(const QImage &img) {
		if (img.isNull()) {
			_chatPix = QPixmap();
			_trayPix = QPixmap();
		} else {
			_chatPix = QPixmap::fromImage(img.scaled(
				Px(160), Px(160), Qt::KeepAspectRatio, Qt::SmoothTransformation));
			_trayPix = QPixmap::fromImage(img.scaled(
				Px(48), Px(48), Qt::KeepAspectRatio, Qt::SmoothTransformation));
		}
		update();
	}

	void setEstimatedBytes(qint64 bytes) {
		_estimatedBytes = bytes;
		update();
	}

	void setCuttingBg(bool cutting) {
		_cuttingBg = cutting;
		_cutBgBtn->setText(cutting ? u"✂ Cutting BG…"_q : u"✂ Cut Background"_q);
		relayout();
		update();
	}

	void syncFromDocument() {
		const auto doc = _document();
		if (!doc) {
			return;
		}
		const auto &s = doc->stickerStyle();
		_outlineSlider->setValue(s.strokeEnabled ? double(s.strokeWidth) : 0.);
		_outlineColor = s.strokeColor.isValid() ? s.strokeColor : QColor(Qt::white);
		_shadowToggle->setActive(s.dropShadowEnabled);
		_shadowToggle->setText(s.dropShadowEnabled
			? u"Drop Shadow: ON"_q
			: u"Drop Shadow: OFF"_q);
		_shadowBlur->setValue(double(s.dropShadowBlur));
		_shadowOpacity->setValue(s.dropShadowOpacity);
		relayout();
		update();
	}

protected:
	void resizeEvent(QResizeEvent *) override {
		relayout();
	}

	void paintEvent(QPaintEvent *) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto &theme = CurrentTheme();
		p.fillRect(rect(), theme.window);
		p.fillRect(0, 0, 1, height(), theme.border);

		const auto hdrH = Px(24);
		const auto drawHdr = [&](int y, const QString &title, const QString &rightText, QColor rightCol) {
			p.fillRect(1, y, width() - 1, hdrH, QColor(0x23, 0x23, 0x28));
			p.fillRect(1, y + hdrH - 1, width() - 1, 1, theme.border);
			auto f = st::semiboldFont->f;
			f.setPixelSize(std::max(10, f.pixelSize() - 1));
			p.setFont(f);
			p.setPen(theme.sub);
			p.drawText(QRect(Px(10), y, width() - Px(20), hdrH), Qt::AlignVCenter | Qt::AlignLeft, title);
			if (!rightText.isEmpty()) {
				p.setPen(rightCol);
				p.drawText(QRect(Px(10), y, width() - Px(20), hdrH), Qt::AlignVCenter | Qt::AlignRight, rightText);
			}
		};

		// Header 1: Telegram Chat Preview + WebP Size badge
		QString sizeTxt = u"…"_q;
		QColor sizeCol = theme.sub;
		if (_estimatedBytes >= 0) {
			const int kb = int(std::ceil(_estimatedBytes / 1024.0));
			sizeTxt = u"~%1 KB"_q.arg(kb);
			sizeCol = (_estimatedBytes > 512 * 1024)
				? QColor(0xff, 0x52, 0x60)
				: (_estimatedBytes > 380 * 1024)
				? QColor(0xff, 0xb0, 0x20)
				: QColor(0x3d, 0xdc, 0x84);
		}
		drawHdr(0, u"TELEGRAM CHAT PREVIEW"_q, sizeTxt, sizeCol);

		// Live Chat Mockup box
		if (!_chatRect.isEmpty()) {
			p.save();
			QPainterPath clip;
			clip.addRoundedRect(QRectF(_chatRect), Px(10), Px(10));
			p.setClipPath(clip);
			if (_bgMode == 0) {
				// Dark Telegram chat background
				QLinearGradient g(_chatRect.topLeft(), _chatRect.bottomRight());
				g.setColorAt(0., QColor(0x0e, 0x16, 0x21));
				g.setColorAt(1., QColor(0x13, 0x1e, 0x2c));
				p.fillRect(_chatRect, g);
			} else if (_bgMode == 1) {
				// Light Telegram chat background
				QLinearGradient g(_chatRect.topLeft(), _chatRect.bottomRight());
				g.setColorAt(0., QColor(0xd7, 0xe8, 0xd4));
				g.setColorAt(1., QColor(0xc7, 0xde, 0xc9));
				p.fillRect(_chatRect, g);
			} else {
				// Telegram Gradient Wallpaper
				QLinearGradient g(_chatRect.topLeft(), _chatRect.bottomRight());
				g.setColorAt(0., QColor(0x1d, 0x3b, 0x70));
				g.setColorAt(0.5, QColor(0x3b, 0x4f, 0x99));
				g.setColorAt(1., QColor(0x7c, 0x43, 0x99));
				p.fillRect(_chatRect, g);
				QRadialGradient glow(
					QPointF(_chatRect.right() - Px(28), _chatRect.top() + Px(30)),
					_chatRect.width() * 0.65);
				glow.setColorAt(0., QColor(0x6c, 0xd4, 0xff, 55));
				glow.setColorAt(1., QColor(0, 0, 0, 0));
				p.fillRect(_chatRect, glow);
			}

			// Neighbor incoming chat bubble at top-left
			const bool lightBg = (_bgMode == 1);
			const auto bubbleRect = QRect(
				_chatRect.left() + Px(8),
				_chatRect.top() + Px(8),
				std::min(Px(148), _chatRect.width() - Px(24)),
				Px(28));
			p.setPen(Qt::NoPen);
			p.setBrush(lightBg ? QColor(255, 255, 255, 240) : QColor(0x18, 0x25, 0x33, 235));
			p.drawRoundedRect(bubbleRect, Px(10), Px(10));
			auto bf = st::normalFont->f;
			bf.setPixelSize(Px(11));
			p.setFont(bf);
			p.setPen(lightBg ? QColor(0x1b, 0x1e, 0x23) : QColor(0xf0, 0xf2, 0xf5));
			p.drawText(bubbleRect.adjusted(Px(9), 0, -Px(34), 0), Qt::AlignVCenter | Qt::AlignLeft, u"Nice sticker!"_q);
			bf.setPixelSize(Px(9));
			p.setFont(bf);
			p.setPen(lightBg ? QColor(0x78, 0x85, 0x92) : QColor(0x6c, 0x7e, 0x91));
			p.drawText(bubbleRect.adjusted(0, 0, -Px(7), -Px(2)), Qt::AlignBottom | Qt::AlignRight, u"14:20"_q);

			// Tray 48px inset preview card at bottom-left
			const auto trayCard = QRect(
				_chatRect.left() + Px(8),
				_chatRect.bottom() - Px(72),
				Px(62),
				Px(64));
			p.setBrush(lightBg ? QColor(255, 255, 255, 215) : QColor(0x16, 0x20, 0x2c, 215));
			p.setPen(QPen(lightBg ? QColor(0, 0, 0, 28) : QColor(255, 255, 255, 28), 1.));
			p.drawRoundedRect(trayCard, Px(8), Px(8));
			if (!_trayPix.isNull()) {
				const auto tsz = _trayPix.size().scaled(Px(44), Px(44), Qt::KeepAspectRatio);
				const auto tdst = QRect(
					trayCard.center().x() - tsz.width() / 2,
					trayCard.top() + Px(4) + (Px(44) - tsz.height()) / 2,
					tsz.width(),
					tsz.height());
				p.setRenderHint(QPainter::SmoothPixmapTransform, true);
				p.drawPixmap(tdst, _trayPix);
			}
			bf.setPixelSize(Px(9));
			p.setFont(bf);
			p.setPen(lightBg ? QColor(0x4b, 0x56, 0x62) : QColor(0x9a, 0xaa, 0xbc));
			p.drawText(QRect(trayCard.left(), trayCard.bottom() - Px(14), trayCard.width(), Px(13)),
				Qt::AlignCenter, u"Tray 48px"_q);

			// Actual chat size (~160px) outgoing sticker on the right
			const auto chatArea = QRect(
				trayCard.right() + Px(6),
				bubbleRect.bottom() + Px(6),
				_chatRect.right() - (trayCard.right() + Px(14)),
				_chatRect.bottom() - (bubbleRect.bottom() + Px(14)));
			const auto displaySide = std::min({ Px(160), chatArea.width(), chatArea.height() });
			if (!_chatPix.isNull() && displaySide > 8) {
				const auto ssz = _chatPix.size().scaled(displaySide, displaySide, Qt::KeepAspectRatio);
				const auto sdst = QRect(
					chatArea.right() - ssz.width(),
					chatArea.center().y() - ssz.height() / 2,
					ssz.width(),
					ssz.height());
				p.setRenderHint(QPainter::SmoothPixmapTransform, true);
				p.drawPixmap(sdst, _chatPix);
			}
			// Floating Telegram time pill at bottom-right
			const auto timePill = QRect(_chatRect.right() - Px(54), _chatRect.bottom() - Px(22), Px(46), Px(16));
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0, 0, 0, 115));
			p.drawRoundedRect(timePill, Px(8), Px(8));
			p.setPen(QColor(255, 255, 255, 235));
			p.drawText(timePill, Qt::AlignCenter, u"14:21 ✓✓"_q);

			p.restore();
			p.setPen(QPen(theme.border, 1.));
			p.setBrush(Qt::NoBrush);
			p.drawRoundedRect(QRectF(_chatRect), Px(10), Px(10));
		}

		// Header 2: Non-destructive Sticker Finishing
		drawHdr(_finishingHdrY, u"STICKER FINISHING (LIVE)"_q, QString(), theme.sub);

		// Outline color swatches
		p.setFont(st::normalFont->f);
		p.setPen(theme.sub);
		p.drawText(QRect(Px(10), _swatchLabelY, width() - Px(20), Px(18)), Qt::AlignVCenter | Qt::AlignLeft, u"Outline Color"_q);
		for (int i = 0; i != 6; ++i) {
			const auto r = _swatchRects[i];
			const bool isCustom = (i == 5);
			const QColor col = isCustom ? _outlineColor : kSwatches[i];
			const bool selected = isCustom
				? std::none_of(kSwatches.begin(), kSwatches.end(), [&](const QColor &c) { return c == _outlineColor; })
				: (_outlineColor == col);
			if (isCustom) {
				QConicalGradient cg(QRectF(r).center(), 0);
				cg.setColorAt(0., QColor(255, 70, 80));
				cg.setColorAt(0.33, QColor(80, 230, 120));
				cg.setColorAt(0.66, QColor(70, 150, 255));
				cg.setColorAt(1., QColor(255, 70, 80));
				p.setBrush(cg);
			} else {
				p.setBrush(col);
			}
			p.setPen(selected ? QPen(theme.accent, 2.2) : QPen(theme.border, 1.));
			p.drawRoundedRect(QRectF(r), Px(5), Px(5));
			if (isCustom) {
				p.setPen(QColor(255, 255, 255));
				p.setFont(st::semiboldFont->f);
				p.drawText(r, Qt::AlignCenter, u"+"_q);
			}
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) {
			return;
		}
		for (int i = 0; i != 6; ++i) {
			if (!_swatchRects[i].contains(e->pos())) {
				continue;
			}
			QColor picked;
			if (i == 5) {
				picked = QColorDialog::getColor(_outlineColor, this, u"Sticker Outline Color"_q);
				if (!picked.isValid()) {
					return;
				}
			} else {
				picked = kSwatches[i];
			}
			_outlineColor = picked;
			updateStickerStyle([=](LayerStyle &s) {
				s.strokeColor = picked;
				if (!s.strokeEnabled) {
					s.strokeEnabled = true;
					if (s.strokeWidth <= 0) {
						s.strokeWidth = 6;
					}
				}
			});
			syncFromDocument();
			return;
		}
	}

private:
	const std::array<QColor, 5> kSwatches = {
		QColor(255, 255, 255),
		QColor(20, 20, 24),
		QColor(255, 212, 59),
		QColor(255, 77, 90),
		QColor(56, 217, 255),
	};

	void updateStickerStyle(Fn<void(LayerStyle&)> mutate) {
		const auto doc = _document();
		if (!doc) {
			return;
		}
		auto style = doc->stickerStyle();
		mutate(style);
		doc->setStickerStyle(style);
		if (_onStyleChanged) {
			_onStyleChanged();
		}
	}

	void relayout() {
		const auto pad = Px(10);
		const auto w = std::max(0, width() - pad * 2);
		auto y = Px(24) + Px(6);
		// Background mode toggle row
		const auto btnGap = Px(4);
		const auto btnW = std::max(Px(40), (w - btnGap * 2) / 3);
		for (int i = 0; i != 3; ++i) {
			_bgBtns[i]->setGeometry(pad + i * (btnW + btnGap), y, btnW, Px(24));
		}
		y += Px(24) + Px(8);
		// Live Telegram Chat Mockup
		const auto chatH = std::clamp(height() - Px(330), Px(176), Px(236));
		_chatRect = QRect(pad, y, w, chatH);
		y += chatH + Px(10);

		// Sticker Finishing Header
		_finishingHdrY = y;
		y += Px(24) + Px(8);

		_outlineSlider->setGeometry(pad, y, w, Px(26));
		y += Px(30);

		_swatchLabelY = y;
		y += Px(20);
		const auto swGap = Px(5);
		const auto swW = std::max(Px(20), (w - swGap * 5) / 6);
		const auto swH = Px(24);
		for (int i = 0; i != 6; ++i) {
			_swatchRects[i] = QRect(pad + i * (swW + swGap), y, swW, swH);
		}
		y += swH + Px(10);

		_shadowToggle->setGeometry(pad, y, w, Px(26));
		y += Px(30);
		_shadowBlur->setGeometry(pad, y, w, Px(26));
		y += Px(30);
		_shadowOpacity->setGeometry(pad, y, w, Px(26));
		y += Px(34);
		_cutBgBtn->setGeometry(pad, y, w, Px(30));
	}

	const Fn<Document*()> _document;
	const Fn<void()> _onStyleChanged;
	const Fn<void()> _onCutBg;
	std::array<TextButton*, 3> _bgBtns = {};
	int _bgMode = 0; // 0 Dark, 1 Light, 2 Wallpaper
	QRect _chatRect;
	int _finishingHdrY = 0;
	int _swatchLabelY = 0;
	std::array<QRect, 6> _swatchRects = {};
	ValueSlider *_outlineSlider = nullptr;
	QColor _outlineColor = Qt::white;
	TextButton *_shadowToggle = nullptr;
	ValueSlider *_shadowBlur = nullptr;
	ValueSlider *_shadowOpacity = nullptr;
	TextButton *_cutBgBtn = nullptr;
	QPixmap _chatPix;
	QPixmap _trayPix;
	qint64 _estimatedBytes = -1;
	bool _cuttingBg = false;
};

class Window final : public Ui::RpWidget {
public:
	explicit Window(OpenArgs args);

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void leaveEventHook(QEvent *e) override;
	void keyPressEvent(QKeyEvent *e) override;
	void keyReleaseEvent(QKeyEvent *e) override;
	void closeEvent(QCloseEvent *e) override;
	void dragEnterEvent(QDragEnterEvent *e) override;
	void dropEvent(QDropEvent *e) override;
	bool eventHook(QEvent *e) override;
	bool focusNextPrevChild(bool next) override {
		return false; // Tab hides the panels
	}

private:
	struct DocTab {
		std::unique_ptr<Document> document;
		QString title;
		QString projectPath;
		QPointF center;
		double zoom = 1.;
		double angle = 0.;
		bool mirror = false;
		bool hasView = false;
	};

	void setDocument(std::unique_ptr<Document> document);
	void addDocumentTab(
		std::unique_ptr<Document> document,
		QString title,
		QString projectPath = QString(),
		bool replaceEmptyUntouched = false);
	void switchDocumentTab(int index);
	void closeDocumentTab(int index);
	void saveActiveTabView();
	void updateDocTabRects();
	void layout();
	void selectTool(Tool tool);
	void settingsChanged();
	void applyStyle();
	void setAnimationMode(bool on);
	void exportAnimation();
	void syncStyle();
	void refreshPanels();
	void scheduleStickerPreview();
	void refreshStickerPreview();
	void cutActiveLayerBgAsync();
	void showTab(int index);
	void showMenu(int index, QPoint at);
	void loadSettings();
	void saveSettings();
	void updateTitle();

	void newCanvas();
	void openFile();
	void saveProject(Fn<void()> after = nullptr);
	void exportPicture();
	void sendPictureToFriend();
	void finish();
	void copySelection(bool cut);
	void paste();
	void selectAll();
	void invertSelection();
	void fillSelection();
	void canvasSize();
	void imageSize();
	void flip(bool horizontal);
	void readyFor(int kind);
	void addWatermark();
	void turn(bool clockwise);
	void addText(QPoint at);
	void setPrimary(QColor color);
	bool handleKey(QKeyEvent *e, bool press);
	[[nodiscard]] QString statusText() const;
	[[nodiscard]] std::unique_ptr<Document> buildStickerDocument() const;

	OpenArgs _args;
	ToolSettings _settings;
	std::vector<DocTab> _docTabs;
	int _activeDocTab = -1;
	Document *_document = nullptr;
	rpl::lifetime _documentLifetime;
	QString _projectPath;
	bool _finished = false;
	bool _panelsHidden = false;
	int _tab = 0;
	QPoint _cursor;

	// Multi-document tab strip hitboxes
	std::vector<QRect> _docTabRects;
	std::vector<QRect> _docTabCloseRects;
	QRect _docTabAddRect;
	int _hoverDocTab = -1;
	int _hoverDocTabClose = -1;
	bool _hoverDocTabAdd = false;

	std::vector<TextButton*> _menus;
	std::vector<TextButton*> _workspaces;
	std::vector<TextButton*> _docActions;
	std::vector<TextButton*> _quickFx;
	TextButton *_sendBtn = nullptr;
	int _workspace = 0;
	bool _showRulers = true;
	std::array<float, 64> _histR{};
	std::array<float, 64> _histG{};
	std::array<float, 64> _histB{};
	TextButton *_done = nullptr;
	OptionsBar *_options = nullptr;
	Toolbox *_toolbox = nullptr;
	Canvas *_canvas = nullptr;
	StickerPreviewDock *_stickerDock = nullptr;
	base::Timer _stickerPreviewTimer;
	uint64 _stickerEstGen = 0;
	ColorDock *_color = nullptr;
	Timeline *_timeline = nullptr;
	int _styleOf = 0; // the text/shape layer the options show
	std::vector<TextButton*> _tabs;
	LayersDock *_layers = nullptr;
	BrushesDock *_brushes = nullptr;
	HistoryDock *_history = nullptr;
	AdjustDock *_adjust = nullptr;
	void applyWorkspace(int index);
	void addMemeCaption();
	void openCropDialog();
	void openLayerStylesDialog();
	void rebuildHistogram();
	void applyFilter(Filter filter);
	void applyPluginFilter(QString name, Fn<void(QVariantMap)> run);
	base::unique_qptr<Ui::PopupMenu> _menu;

};

Window::Window(OpenArgs args)
: RpWidget(nullptr)
, _args(std::move(args))
, _stickerPreviewTimer([=] { refreshStickerPreview(); }) {
	setAttribute(Qt::WA_DeleteOnClose);
	setAcceptDrops(true);
	setMouseTracking(true);
	setMinimumSize(Px(900), Px(560));
	if (const auto main = Core::App().activePrimaryWindow()) {
		setWindowIcon(main->widget()->windowIcon());
	}
	loadSettings();

	const auto menus = std::array<QString, 7>{
		u"File"_q, u"Edit"_q, u"Select"_q, u"Layer"_q, u"Image"_q,
		u"Filters"_q, u"View"_q,
	};
	for (auto i = 0; i != int(menus.size()); ++i) {
		const auto button = Ui::CreateChild<TextButton>(this, menus[i]);
		button->setClickedCallback([=](QPoint at) { showMenu(i, at); });
		_menus.push_back(button);
	}
	// PhotoCraft Workspace Switcher (ArtCraft style top-right pills)
	const auto workspaces = std::array<QString, 4>{
		u"Essentials"_q, u"Paint"_q, u"Retouch"_q, u"FX"_q,
	};
	for (auto i = 0; i != int(workspaces.size()); ++i) {
		const auto btn = Ui::CreateChild<TextButton>(this, workspaces[i]);
		btn->setClickedCallback([=](QPoint) { applyWorkspace(i); });
		_workspaces.push_back(btn);
	}
	// Document Tab Strip quick actions (right side above canvas)
	struct DocAct { QString label; Fn<void()> run; };
	const auto docActs = std::vector<DocAct>{
		{ u"↶"_q, [=] { if (_document) _document->undo(); } },
		{ u"↷"_q, [=] { if (_document) _document->redo(); } },
		{ u"Crop"_q, [=] { selectTool(Tool::Crop); } },
		{ u"fx"_q, [=] { openLayerStylesDialog(); } },
		{ u"Rulers"_q, [=] { _showRulers = !_showRulers; layout(); update(); } },
		{ u"3×3"_q, [=] {
			auto &g = EditorExt::CurrentGrid();
			g.thirds = !g.thirds;
			EditorExt::NotifyGridChanged();
			_canvas->update();
		} },
		{ u"Fit"_q, [=] { _canvas->fit(); } },
		{ u"100%"_q, [=] { _canvas->zoomTo(1.0); } },
		{ u"⇄"_q, [=] { _canvas->setMirror(!_canvas->mirror()); } },
	};
	for (const auto &a : docActs) {
		const auto btn = Ui::CreateChild<TextButton>(this, a.label);
		btn->setClickedCallback([cb = a.run](QPoint) { cb(); });
		_docActions.push_back(btn);
	}
	// PhotoCraft Quick FX Strip inside Inspector dock
	struct QuickFxDef { QString label; Fn<void()> run; };
	const auto quickFx = std::vector<QuickFxDef>{
		{ u"Cut BG"_q, [=] { cutActiveLayerBgAsync(); } },
		{ u"Outline"_q, [=] { applyFilter(Filter::StickerOutline); } },
		{ u"Meme"_q, [=] { addMemeCaption(); } },
		{ u"Prism"_q, [=] { applyFilter(Filter::ChromaticPrism); } },
		{ u"VHS"_q, [=] { applyFilter(Filter::VhsScanlines); } },
		{ u"Glow"_q, [=] { applyFilter(Filter::DeepGlow); } },
		{ u"PSX"_q, [=] { applyFilter(Filter::PsxRetro); } },
		{ u"Manga"_q, [=] { applyFilter(Filter::HalftoneManga); } },
	};
	for (const auto &fx : quickFx) {
		const auto btn = Ui::CreateChild<TextButton>(this, fx.label);
		btn->setClickedCallback([cb = fx.run](QPoint) { cb(); });
		_quickFx.push_back(btn);
	}
	if (!_args.done) {
		_sendBtn = Ui::CreateChild<TextButton>(this, u"✈ Send"_q, true);
		_sendBtn->setClickedCallback([=](QPoint) { sendPictureToFriend(); });
	}
	const auto doneLabel = _args.stickerMode
		? u"✓ Apply to Sticker Pack"_q
		: (_args.done ? u"Done"_q : u"Save…"_q);
	_done = Ui::CreateChild<TextButton>(
		this,
		doneLabel,
		bool(_args.done) || _args.stickerMode);
	_done->setClickedCallback([=](QPoint) {
		if (_args.done) {
			finish();
		} else {
			exportPicture();
		}
	});
	_options = Ui::CreateChild<OptionsBar>(this, &_settings, [=] {
		settingsChanged();
	});
	_toolbox = Ui::CreateChild<Toolbox>(
		this,
		&_settings,
		[=](Tool tool) { selectTool(tool); },
		[=](bool) { showTab(0); },
		[=] {
			std::swap(_settings.primary, _settings.secondary);
			_color->setColor(_settings.primary);
			_toolbox->refresh();
		});
	_canvas = Ui::CreateChild<Canvas>(this, &_settings);
	_canvas->setStickerMode(_args.stickerMode);
	_timeline = Ui::CreateChild<Timeline>(
		this,
		[=] { return _document; },
		[=] { exportAnimation(); });
	_timeline->hide();
	_options->setStyleCallback([=] { applyStyle(); });
	_options->setTransformCallback([=](TransformAction action) {
		_canvas->transformAction(action);
	});
	_options->setCropCallback([=](CropAction action) {
		_canvas->cropAction(action);
	});
	if (_args.stickerMode) {
		_stickerDock = Ui::CreateChild<StickerPreviewDock>(
			this,
			[=] { return _document; },
			[=] { scheduleStickerPreview(); },
			[=] { cutActiveLayerBgAsync(); });
	}
	_color = Ui::CreateChild<ColorDock>(this, [=](QColor color) {
		_settings.primary = color;
		_toolbox->refresh();
		applyStyle();
	});
	_color->setColor(_settings.primary);
	const auto tabs = std::array<QString, 4>{
		u"Layers"_q, u"Brushes"_q, u"Adjust"_q, u"History"_q,
	};
	for (auto i = 0; i != int(tabs.size()); ++i) {
		const auto button = Ui::CreateChild<TextButton>(this, tabs[i]);
		button->setClickedCallback([=](QPoint) { showTab(i); });
		_tabs.push_back(button);
	}
	const auto document = [=] { return _document; };
	_layers = Ui::CreateChild<LayersDock>(this, document);
	_layers->setStylesCallback([=] { openLayerStylesDialog(); });
	_brushes = Ui::CreateChild<BrushesDock>(this, &_settings, [=] {
		settingsChanged();
	});
	_history = Ui::CreateChild<HistoryDock>(this, document);
	_adjust = Ui::CreateChild<AdjustDock>(this, document, [=](
			std::optional<QImage> image) {
		_canvas->setPreview(std::move(image));
	});

	_canvas->viewChanges() | rpl::on_next([=] { update(); }, lifetime());
	_canvas->cursorMoves() | rpl::on_next([=](QPoint point) {
		_cursor = point;
		update(0, height() - Px(26), width(), Px(26));
	}, lifetime());
	_canvas->colorPicked() | rpl::on_next([=](QColor color) {
		setPrimary(color);
	}, lifetime());
	_canvas->textRequests() | rpl::on_next([=](QPoint at) {
		addText(at);
	}, lifetime());
	ThemeChanges() | rpl::on_next([=] { update(); }, lifetime());

	// The document.
	auto loaded = std::unique_ptr<Document>();
	auto ask = false;
	if (_args.stickerMode) {
		loaded = buildStickerDocument();
	} else {
		if (!_args.projectPath.isEmpty() && QFile::exists(_args.projectPath)) {
			loaded = Document::LoadOra(_args.projectPath);
			if (loaded) {
				_projectPath = _args.projectPath;
			}
		}
		if (!loaded && !_args.image.isNull()) {
			loaded = std::make_unique<Document>(_args.image);
			loaded->markSaved();
		}
		ask = !loaded;
		if (!loaded) {
			loaded = std::make_unique<Document>(_args.newSize, QColor(255, 255, 255));
			loaded->markSaved();
		}
	}
	const auto initTitle = _args.title.isEmpty()
		? (_args.stickerMode ? u"Sticker 512×512"_q : u"Untitled"_q)
		: _args.title;
	addDocumentTab(std::move(loaded), initTitle, _projectPath);
	selectTool(_settings.tool);
	applyWorkspace(0);
	if (_stickerDock) {
		_stickerDock->syncFromDocument();
		refreshStickerPreview();
	}

	const auto screen = Core::App().activePrimaryWindow()
		? Core::App().activePrimaryWindow()->widget()->screen()
		: QGuiApplication::primaryScreen();
	const auto available = screen
		? screen->availableGeometry()
		: QRect(0, 0, 1280, 800);
	const auto wantW = _args.stickerMode ? Px(1520) : Px(1360);
	const auto size = QSize(
		std::min(wantW, available.width() - Px(40)),
		std::min(Px(860), available.height() - Px(40)));
	setGeometry(QRect(
		available.center() - QPoint(size.width() / 2, size.height() / 2),
		size));
	Ui::PreventDelayedActivation();
	show();
	raise();
	Ui::ActivateWindow(this);
	_canvas->setFocus();
#ifdef Q_OS_WIN
	QTimer::singleShot(220, this, [this] {
		if (!isVisible() || isMinimized() || isActiveWindow()) {
			return;
		}
		if (const auto active = QApplication::activeWindow(); active && active != this) {
			raise();
			activateWindow();
			if (_canvas) {
				_canvas->setFocus();
			}
		}
	});
#endif
	if (ask) {
		crl::on_main(this, [=] {
			if (const auto chosen = AskNewCanvas(this, _args.newSize, _settings.secondary)) {
				auto document = std::make_unique<Document>(
					chosen->size,
					chosen->background);
				document->markSaved();
				setDocument(std::move(document));
			}
		});
	}
}

std::unique_ptr<Document> Window::buildStickerDocument() const {
	// 1. Restore full layered .ora draft if it exists and loads cleanly.
	if (!_args.draftOraPath.isEmpty() && QFile::exists(_args.draftOraPath)) {
		if (auto restored = Document::LoadOra(_args.draftOraPath)) {
			return restored;
		}
	}
	// 2. Otherwise create a true 512x512 transparent sticker canvas,
	// scaling/centering any incoming image cleanly inside the 464x464 safe box (24px margin).
	auto doc = std::make_unique<Document>(QSize(512, 512), QColor(Qt::transparent));
	if (!_args.image.isNull() && !doc->layers().empty()) {
		auto &layer = doc->layers().front();
		layer.name = u"Sticker"_q;
		const auto src = _args.image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
		constexpr int kSafe = 464; // 512 - 24*2 safe margin for outline/shadow
		const auto scaled = (src.width() > kSafe || src.height() > kSafe || (src.width() < 256 && src.height() < 256))
			? src.scaled(kSafe, kSafe, Qt::KeepAspectRatio, Qt::SmoothTransformation)
			: src;
		QPainter p(&layer.image);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		p.drawImage(
			(512 - scaled.width()) / 2,
			(512 - scaled.height()) / 2,
			scaled);
	}
	if (_args.stickerOutlinePx > 0 || _args.stickerDropShadow) {
		LayerStyle ss;
		ss.strokeEnabled = (_args.stickerOutlinePx > 0);
		ss.strokeWidth = std::clamp(_args.stickerOutlinePx, 0, 20);
		ss.strokeColor = _args.stickerOutlineColor.isValid()
			? _args.stickerOutlineColor
			: QColor(Qt::white);
		ss.strokePosition = LayerStyle::StrokePosition::Outside;
		ss.dropShadowEnabled = _args.stickerDropShadow;
		ss.dropShadowBlur = 10;
		ss.dropShadowOpacity = 0.50;
		ss.dropShadowOffsetY = 6;
		doc->setStickerStyle(ss);
	}
	doc->markSaved();
	return doc;
}

void Window::loadSettings() {
	auto file = QFile(SettingsPath());
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto object = QJsonDocument::fromJson(file.readAll()).object();
	_settings.brushSize = std::clamp(object.value(u"brush_size"_q).toDouble(12.), 1., 1000.);
	_settings.eraserSize = std::clamp(object.value(u"eraser_size"_q).toDouble(40.), 1., 1000.);
	const auto primary = QColor(object.value(u"primary"_q).toString());
	const auto secondary = QColor(object.value(u"secondary"_q).toString());
	if (primary.isValid()) {
		_settings.primary = primary;
	}
	if (secondary.isValid()) {
		_settings.secondary = secondary;
	}
	const auto brush = object.value(u"brush"_q).toString();
	if (!brush.isEmpty()) {
		auto all = EditorExt::BuiltinBrushes();
		const auto user = EditorExt::UserBrushes();
		all.insert(all.end(), user.begin(), user.end());
		for (const auto &preset : all) {
			if (preset.id == brush) {
				_settings.brush = preset;
			}
		}
	}
}

void Window::saveSettings() {
	const auto object = QJsonObject{
		{ u"brush_size"_q, _settings.brushSize },
		{ u"eraser_size"_q, _settings.eraserSize },
		{ u"primary"_q, _settings.primary.name(QColor::HexArgb) },
		{ u"secondary"_q, _settings.secondary.name(QColor::HexArgb) },
		{ u"brush"_q, _settings.brush ? _settings.brush->id : QString() },
	};
	QDir().mkpath(cWorkingDir() + u"xogram"_q);
	auto file = QSaveFile(SettingsPath());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(object).toJson());
		file.commit();
	}
}

void Window::saveActiveTabView() {
	if (_activeDocTab >= 0 && _activeDocTab < int(_docTabs.size()) && _canvas) {
		auto &t = _docTabs[_activeDocTab];
		t.center = _canvas->center();
		t.zoom = _canvas->zoom();
		t.angle = _canvas->angle();
		t.mirror = _canvas->mirror();
		t.hasView = true;
		t.projectPath = _projectPath;
		t.title = _args.title;
	}
}

void Window::addDocumentTab(
		std::unique_ptr<Document> document,
		QString title,
		QString projectPath,
		bool replaceEmptyUntouched) {
	if (!document) {
		return;
	}
	if (title.isEmpty()) {
		title = u"Untitled"_q;
	}
	if (replaceEmptyUntouched
		&& _docTabs.size() == 1
		&& _activeDocTab == 0
		&& _docTabs[0].document
		&& !_docTabs[0].document->modified()
		&& _docTabs[0].projectPath.isEmpty()
		&& _docTabs[0].title == u"Untitled"_q) {
		_documentLifetime.destroy();
		_canvas->setDocument(nullptr);
		_docTabs[0].document = std::move(document);
		_docTabs[0].title = std::move(title);
		_docTabs[0].projectPath = std::move(projectPath);
		_docTabs[0].hasView = false;
		switchDocumentTab(0);
		return;
	}
	saveActiveTabView();
	_docTabs.push_back(DocTab{
		.document = std::move(document),
		.title = std::move(title),
		.projectPath = std::move(projectPath),
	});
	switchDocumentTab(int(_docTabs.size()) - 1);
}

void Window::switchDocumentTab(int index) {
	if (index < 0 || index >= int(_docTabs.size())) {
		return;
	}
	if (_activeDocTab != index) {
		saveActiveTabView();
	}
	_documentLifetime.destroy();
	_canvas->setDocument(nullptr);
	_activeDocTab = index;
	auto &tab = _docTabs[_activeDocTab];
	_document = tab.document.get();
	_projectPath = tab.projectPath;
	_args.title = tab.title;
	_canvas->setDocument(_document);
	if (tab.hasView) {
		_canvas->setView(tab.center, tab.zoom, tab.angle, tab.mirror);
	}
	_document->layersChanged() | rpl::on_next([=] {
		refreshPanels();
		syncStyle();
		if (_stickerDock) {
			scheduleStickerPreview();
		}
	}, _documentLifetime);
	_document->repaints() | rpl::on_next([=](QRect) {
		if (_stickerDock) {
			scheduleStickerPreview();
		}
	}, _documentLifetime);
	if (_stickerDock) {
		_stickerDock->syncFromDocument();
		scheduleStickerPreview();
	}
	refreshPanels();
	updateTitle();
	layout();
}

void Window::closeDocumentTab(int index) {
	if (index < 0 || index >= int(_docTabs.size())) {
		return;
	}
	if (_docTabs.size() <= 1) {
		close();
		return;
	}
	auto &tab = _docTabs[index];
	if (tab.document && tab.document->modified() && !_args.done) {
		auto box = QMessageBox(this);
		box.setStyleSheet(DialogStyle());
		box.setWindowTitle(u"xogram Canvas"_q);
		box.setText(u"Close \"%1\" without saving?"_q.arg(tab.title));
		const auto discard = box.addButton(u"Discard"_q, QMessageBox::DestructiveRole);
		box.addButton(u"Cancel"_q, QMessageBox::RejectRole);
		box.exec();
		if (box.clickedButton() != discard) {
			return;
		}
	}
	if (index == _activeDocTab) {
		_documentLifetime.destroy();
		_canvas->setDocument(nullptr);
		_document = nullptr;
	}
	_docTabs.erase(_docTabs.begin() + index);
	if (_activeDocTab >= int(_docTabs.size())) {
		_activeDocTab = int(_docTabs.size()) - 1;
	} else if (index < _activeDocTab) {
		--_activeDocTab;
	}
	switchDocumentTab(_activeDocTab);
}

void Window::setDocument(std::unique_ptr<Document> document) {
	if (_docTabs.empty() || _activeDocTab < 0) {
		addDocumentTab(std::move(document), _args.title, _projectPath);
		return;
	}
	_documentLifetime.destroy();
	_canvas->setDocument(nullptr);
	_docTabs[_activeDocTab].document = std::move(document);
	_docTabs[_activeDocTab].projectPath = _projectPath;
	_docTabs[_activeDocTab].title = _args.title.isEmpty() ? u"Untitled"_q : _args.title;
	_docTabs[_activeDocTab].hasView = false;
	switchDocumentTab(_activeDocTab);
}

void Window::scheduleStickerPreview() {
	if (!_stickerDock || !_document) {
		return;
	}
	_stickerPreviewTimer.callOnce(75);
}

void Window::refreshStickerPreview() {
	if (!_stickerDock || !_document) {
		return;
	}
	const auto flat = _document->flatten();
	_stickerDock->setPreviewImage(flat);
	const auto gen = ++_stickerEstGen;
	const auto weak = base::make_weak(this);
	crl::async([=] {
		QByteArray buf;
		QBuffer qbuf(&buf);
		qbuf.open(QIODevice::WriteOnly);
		const bool hasWebp = QImageWriter::supportedImageFormats().contains("webp");
		QImageWriter writer(&qbuf, hasWebp ? "webp" : "png");
		if (hasWebp) {
			writer.setQuality(85);
		}
		writer.write(flat);
		const auto bytes = qint64(buf.size());
		crl::on_main(weak, [=] {
			if (gen == _stickerEstGen) {
				if (_stickerDock) {
					_stickerDock->setEstimatedBytes(bytes);
				}
				if (_canvas) {
					_canvas->setStickerEstimatedBytes(bytes);
				}
			}
		});
	});
}

void Window::cutActiveLayerBgAsync() {
	if (!_document) {
		return;
	}
	const auto layer = _document->active();
	const auto target = _document->activeTarget();
	const auto pixels = _document->activePixels();
	if (!layer || layer->locked || !pixels || pixels->isNull()) {
		return;
	}
	const auto before = *pixels;
	const auto docPtr = _document;
	const auto weak = base::make_weak(this);
	if (_stickerDock) {
		_stickerDock->setCuttingBg(true);
	}
	setCursor(Qt::BusyCursor);
	crl::async([=] {
		auto cut = Xogram::MediaTools::RemoveBackgroundSmart(before, 34)
			.convertToFormat(QImage::Format_ARGB32_Premultiplied);
		crl::on_main(weak, [=, cut = std::move(cut)]() mutable {
			unsetCursor();
			if (_stickerDock) {
				_stickerDock->setCuttingBg(false);
			}
			if (_document != docPtr || !_document) {
				return;
			}
			const auto now = _document->pixels(target);
			if (!now || now->size() != cut.size()) {
				return;
			}
			const auto &selection = _document->selection();
			if (!selection.isEmpty()) {
				LimitToSelection(
					cut,
					cut.rect(),
					before,
					_document->selectionCoverage());
			}
			*now = std::move(cut);
			_document->pushPixels(target, _document->rect(), before, u"Remove background"_q);
			_document->repaint();
		});
	});
}

void Window::updateTitle() {
	auto title = _args.title.isEmpty() ? u"Untitled"_q : _args.title;
	if (_document) {
		title += u" — %1×%2"_q.arg(_document->size().width()).arg(
			_document->size().height());
		if (_document->modified()) {
			title += u" •"_q;
		}
	}
	setWindowTitle(title + u" — xogram Canvas"_q);
}

void Window::refreshPanels() {
	_timeline->stop();
	_timeline->refresh();
	_layers->refresh();
	_history->refresh();
	rebuildHistogram();
	if (_tab == 2) {
		_adjust->activate();
	}
	updateTitle();
	update();
}

void Window::selectTool(Tool tool) {
	_settings.tool = tool;
	if (tool == Tool::Line) {
		_settings.shapeKind = ShapeSpec::Kind::Line;
	} else if (tool == Tool::Ellipse) {
		_settings.shapeKind = ShapeSpec::Kind::Ellipse;
	} else if (tool == Tool::Rectangle
		&& (_settings.shapeKind == ShapeSpec::Kind::Line
			|| _settings.shapeKind == ShapeSpec::Kind::Ellipse)) {
		_settings.shapeKind = ShapeSpec::Kind::Rectangle;
	}
	_styleOf = 0;
	syncStyle();
	_options->rebuild();
	_toolbox->refresh();
	_canvas->toolChanged();
	update();
}

void Window::settingsChanged() {
	applyStyle();
	_options->rebuild();
	_toolbox->refresh();
	_brushes->refresh();
	_canvas->toolChanged();
}

void Window::setPrimary(QColor color) {
	_settings.primary = color;
	_color->setColor(color);
	_color->remember(color);
	_toolbox->refresh();
	applyStyle();
}

namespace {

[[nodiscard]] bool IsShapeTool(Tool tool) {
	return (tool == Tool::Line)
		|| (tool == Tool::Rectangle)
		|| (tool == Tool::Ellipse);
}

} // namespace

void Window::applyStyle() {
	const auto layer = _document ? _document->active() : nullptr;
	if (!layer) {
		return;
	}
	if (_settings.tool == Tool::Text && layer->text) {
		auto spec = *layer->text;
		spec.family = _settings.textFamily;
		spec.size = _settings.textSize;
		spec.bold = _settings.textBold;
		spec.italic = _settings.textItalic;
		spec.align = _settings.textAlign;
		spec.color = _settings.primary;
		_document->setText(layer->id, spec, u"Text style"_q);
	} else if (IsShapeTool(_settings.tool) && layer->shape) {
		auto spec = *layer->shape;
		spec.kind = _settings.shapeKind;
		spec.width = _settings.shapeWidth;
		spec.cornerRadius = _settings.shapeCornerRadius;
		spec.sides = _settings.shapeSides;
		spec.fill = _settings.shapeFill;
		spec.color = _settings.primary;
		_document->setShape(layer->id, spec, u"Shape style"_q);
	}
}

void Window::syncStyle() {
	const auto layer = _document ? _document->active() : nullptr;
	if (!layer || layer->id == _styleOf) {
		return;
	}
	// The options show the chosen text or shape, to change it.
	if (_settings.tool == Tool::Text && layer->text) {
		const auto &spec = *layer->text;
		_settings.textFamily = spec.family;
		_settings.textSize = spec.size;
		_settings.textBold = spec.bold;
		_settings.textItalic = spec.italic;
		_settings.textAlign = spec.align;
		_settings.primary = spec.color;
	} else if (IsShapeTool(_settings.tool) && layer->shape) {
		const auto &spec = *layer->shape;
		_settings.shapeKind = spec.kind;
		_settings.shapeWidth = spec.width;
		_settings.shapeCornerRadius = spec.cornerRadius;
		_settings.shapeSides = spec.sides;
		_settings.shapeFill = spec.fill;
		_settings.primary = spec.color;
	} else {
		return;
	}
	_styleOf = layer->id;
	crl::on_main(this, [=] {
		_color->setColor(_settings.primary);
		_options->rebuild();
		_toolbox->refresh();
	});
}

void Window::applyWorkspace(int index) {
	_workspace = std::clamp(index, 0, int(_workspaces.size()) - 1);
	for (auto i = 0; i != int(_workspaces.size()); ++i) {
		_workspaces[i]->setActive(i == _workspace);
	}
	// Essentials -> Layers, Paint -> Brushes, Retouch -> Adjust, FX -> Adjust + Quick FX
	if (_workspace == 0) {
		showTab(0);
	} else if (_workspace == 1) {
		showTab(1);
	} else if (_workspace == 2 || _workspace == 3) {
		showTab(2);
	}
	update();
}

void Window::addMemeCaption() {
	if (!_document) {
		return;
	}
	const auto raw = AskText(this, u"TOP TEXT | BOTTOM TEXT"_q);
	if (!raw || raw->trimmed().isEmpty()) {
		return;
	}
	const auto parts = raw->split('|');
	const auto topText = parts.value(0).trimmed().toUpper();
	const auto botText = parts.value(1).trimmed().toUpper();
	const auto size = _document->size();
	const auto addLine = [&](const QString &txt, bool bottom) {
		if (txt.isEmpty()) {
			return;
		}
		auto spec = TextSpec{
			.text = txt,
			.size = std::max(std::min(size.width(), size.height()) * 0.085, 20.),
			.bold = true,
			.color = QColor(255, 255, 255),
		};
		const auto local = TextLocalRect(spec);
		const auto x = std::max(8., (size.width() - local.width()) * 0.5);
		const auto y = bottom
			? std::max(8., size.height() - local.height() - spec.size * 0.45)
			: std::max(8., spec.size * 0.35);
		spec.transform = QTransform::fromTranslate(x, y);
		_document->addTextLayer(spec);
	};
	addLine(topText, false);
	addLine(botText, true);
}

void Window::rebuildHistogram() {
	_histR.fill(0.f);
	_histG.fill(0.f);
	_histB.fill(0.f);
	if (!_document) {
		return;
	}
	const auto flat = _document->flatten();
	if (flat.isNull()) {
		return;
	}
	const auto sample = (std::max(flat.width(), flat.height()) > 256)
		? flat.scaled(256, 256, Qt::KeepAspectRatio, Qt::FastTransformation)
		: flat;
	const auto rgba = sample.convertToFormat(QImage::Format_RGBA8888);
	std::array<int, 64> r{}, g{}, b{};
	int peak = 1;
	for (int y = 0; y < rgba.height(); ++y) {
		const uint8_t *row = rgba.constScanLine(y);
		for (int x = 0; x < rgba.width(); ++x) {
			const int a = row[x * 4 + 3];
			if (a < 16) continue;
			peak = std::max(peak, ++r[row[x * 4 + 0] >> 2]);
			peak = std::max(peak, ++g[row[x * 4 + 1] >> 2]);
			peak = std::max(peak, ++b[row[x * 4 + 2] >> 2]);
		}
	}
	for (int i = 0; i < 64; ++i) {
		_histR[i] = float(r[i]) / float(peak);
		_histG[i] = float(g[i]) / float(peak);
		_histB[i] = float(b[i]) / float(peak);
	}
}

void Window::openCropDialog() {
	if (!_document) return;
	const QSize cur = _document->size();
	QDialog dlg(this);
	dlg.setWindowTitle(u"Crop Canvas — xogram Canvas"_q);
	dlg.setStyleSheet(DialogStyle());
	auto *lay = new QVBoxLayout(&dlg);
	lay->setSpacing(10);

	auto *xSpin = new QSpinBox(&dlg); xSpin->setRange(0, std::max(0, cur.width() - 1)); xSpin->setValue(0); xSpin->setSuffix(u" px"_q);
	auto *ySpin = new QSpinBox(&dlg); ySpin->setRange(0, std::max(0, cur.height() - 1)); ySpin->setValue(0); ySpin->setSuffix(u" px"_q);
	auto *wSpin = new QSpinBox(&dlg); wSpin->setRange(1, cur.width()); wSpin->setValue(cur.width()); wSpin->setSuffix(u" px"_q);
	auto *hSpin = new QSpinBox(&dlg); hSpin->setRange(1, cur.height()); hSpin->setValue(cur.height()); hSpin->setSuffix(u" px"_q);

	auto *preRow = new QHBoxLayout();
	auto addRatio = [&](const QString &name, double num, double den) {
		auto *b = new QPushButton(name, &dlg);
		QObject::connect(b, &QPushButton::clicked, &dlg, [=] {
			int nw = cur.width();
			int nh = int(std::round(nw * den / num));
			if (nh > cur.height()) {
				nh = cur.height();
				nw = int(std::round(nh * num / den));
			}
			xSpin->setValue((cur.width() - nw) / 2);
			ySpin->setValue((cur.height() - nh) / 2);
			wSpin->setValue(std::max(1, nw));
			hSpin->setValue(std::max(1, nh));
		});
		preRow->addWidget(b);
	};
	addRatio(u"1:1"_q, 1, 1);
	addRatio(u"4:5"_q, 4, 5);
	addRatio(u"16:9"_q, 16, 9);
	addRatio(u"9:16"_q, 9, 16);
	addRatio(u"4:3"_q, 4, 3);
	lay->addLayout(preRow);

	auto *grid = new QGridLayout();
	grid->addWidget(new QLabel(u"Left (X)"_q, &dlg), 0, 0); grid->addWidget(xSpin, 0, 1);
	grid->addWidget(new QLabel(u"Top (Y)"_q, &dlg), 0, 2); grid->addWidget(ySpin, 0, 3);
	grid->addWidget(new QLabel(u"Width"_q, &dlg), 1, 0); grid->addWidget(wSpin, 1, 1);
	grid->addWidget(new QLabel(u"Height"_q, &dlg), 1, 2); grid->addWidget(hSpin, 1, 3);
	lay->addLayout(grid);

	auto *btns = new QHBoxLayout();
	btns->addStretch(1);
	auto *cancel = new QPushButton(u"Cancel"_q, &dlg);
	auto *ok = new QPushButton(u"Crop"_q, &dlg); ok->setObjectName(u"accent"_q); ok->setDefault(true);
	btns->addWidget(cancel); btns->addWidget(ok);
	lay->addLayout(btns);
	QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
	QObject::connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
	if (dlg.exec() != QDialog::Accepted) return;

	const QRect cropRect = QRect(xSpin->value(), ySpin->value(), wSpin->value(), hSpin->value()).intersected(QRect(QPoint(0, 0), cur));
	if (cropRect.isEmpty()) return;
	_document->transformImage(u"Crop"_q, cropRect.size(), [=](const QImage &img) {
		return img.copy(cropRect);
	});
}

void Window::openLayerStylesDialog() {
	if (!_document) {
		return;
	}
	const auto layer = _document->active();
	if (!layer || layer->locked) {
		return;
	}
	const int layerId = layer->id;
	const LayerStyle originalStyle = layer->style;
	auto cur = std::make_shared<LayerStyle>(originalStyle);

	QDialog dlg(this);
	dlg.setWindowTitle(u"Live Layer Styles (fx) — %1"_q.arg(layer->name));
	dlg.setStyleSheet(DialogStyle());
	dlg.setMinimumWidth(420);
	auto *lay = new QVBoxLayout(&dlg);
	lay->setSpacing(10);

	auto *subHint = new QLabel(
		u"Non-destructive live effects — Text and Shape layers stay fully editable!"_q,
		&dlg);
	subHint->setWordWrap(true);
	lay->addWidget(subHint);

	const auto previewNow = [&] {
		if (_document) {
			_document->setLayerStylePreview(layerId, *cur);
			if (_stickerDock) {
				scheduleStickerPreview();
			}
		}
	};

	const auto styleColorBtn = [](QPushButton *btn, QColor col) {
		btn->setText(col.name().toUpper());
		const bool bright = qGray(col.rgb()) > 150;
		btn->setStyleSheet(u"QPushButton { background: %1; color: %2; border: 1px solid #4a4a55; "
			"border-radius: 6px; padding: 4px 10px; font-weight: bold; }"_q
			.arg(col.name(), bright ? u"#111116"_q : u"#ffffff"_q));
	};

	// --- 1. Stroke ---
	auto *strokeChk = new QCheckBox(u"Stroke / Outline"_q, &dlg);
	strokeChk->setChecked(cur->strokeEnabled);
	lay->addWidget(strokeChk);
	auto *strokeGrid = new QGridLayout();
	auto *strokeW = new QSpinBox(&dlg); strokeW->setRange(1, 40); strokeW->setValue(std::clamp(cur->strokeWidth, 1, 40)); strokeW->setSuffix(u" px"_q);
	auto *strokePos = new QComboBox(&dlg); strokePos->addItems({ u"Outside"_q, u"Center"_q, u"Inside"_q }); strokePos->setCurrentIndex(int(cur->strokePosition));
	auto *strokeCol = new QPushButton(&dlg); styleColorBtn(strokeCol, cur->strokeColor);
	strokeGrid->addWidget(new QLabel(u"Width"_q, &dlg), 0, 0); strokeGrid->addWidget(strokeW, 0, 1);
	strokeGrid->addWidget(new QLabel(u"Position"_q, &dlg), 0, 2); strokeGrid->addWidget(strokePos, 0, 3);
	strokeGrid->addWidget(new QLabel(u"Color"_q, &dlg), 1, 0); strokeGrid->addWidget(strokeCol, 1, 1);
	lay->addLayout(strokeGrid);

	// --- 2. Drop Shadow ---
	auto *shadowChk = new QCheckBox(u"Drop Shadow"_q, &dlg);
	shadowChk->setChecked(cur->dropShadowEnabled);
	lay->addWidget(shadowChk);
	auto *shadowGrid = new QGridLayout();
	auto *shBlur = new QSpinBox(&dlg); shBlur->setRange(0, 40); shBlur->setValue(cur->dropShadowBlur); shBlur->setSuffix(u" px"_q);
	auto *shOp = new QSpinBox(&dlg); shOp->setRange(0, 100); shOp->setValue(int(std::lround(cur->dropShadowOpacity * 100.))); shOp->setSuffix(u"%"_q);
	auto *shOx = new QSpinBox(&dlg); shOx->setRange(-60, 60); shOx->setValue(cur->dropShadowOffsetX); shOx->setSuffix(u" px"_q);
	auto *shOy = new QSpinBox(&dlg); shOy->setRange(-60, 60); shOy->setValue(cur->dropShadowOffsetY); shOy->setSuffix(u" px"_q);
	auto *shCol = new QPushButton(&dlg); styleColorBtn(shCol, cur->dropShadowColor);
	shadowGrid->addWidget(new QLabel(u"Blur"_q, &dlg), 0, 0); shadowGrid->addWidget(shBlur, 0, 1);
	shadowGrid->addWidget(new QLabel(u"Opacity"_q, &dlg), 0, 2); shadowGrid->addWidget(shOp, 0, 3);
	shadowGrid->addWidget(new QLabel(u"Offset X"_q, &dlg), 1, 0); shadowGrid->addWidget(shOx, 1, 1);
	shadowGrid->addWidget(new QLabel(u"Offset Y"_q, &dlg), 1, 2); shadowGrid->addWidget(shOy, 1, 3);
	shadowGrid->addWidget(new QLabel(u"Color"_q, &dlg), 2, 0); shadowGrid->addWidget(shCol, 2, 1);
	lay->addLayout(shadowGrid);

	// --- 3. Outer Glow ---
	auto *glowChk = new QCheckBox(u"Outer Glow"_q, &dlg);
	glowChk->setChecked(cur->outerGlowEnabled);
	lay->addWidget(glowChk);
	auto *glowGrid = new QGridLayout();
	auto *glRad = new QSpinBox(&dlg); glRad->setRange(1, 40); glRad->setValue(std::clamp(cur->outerGlowRadius, 1, 40)); glRad->setSuffix(u" px"_q);
	auto *glOp = new QSpinBox(&dlg); glOp->setRange(0, 100); glOp->setValue(int(std::lround(cur->outerGlowOpacity * 100.))); glOp->setSuffix(u"%"_q);
	auto *glCol = new QPushButton(&dlg); styleColorBtn(glCol, cur->outerGlowColor);
	glowGrid->addWidget(new QLabel(u"Radius"_q, &dlg), 0, 0); glowGrid->addWidget(glRad, 0, 1);
	glowGrid->addWidget(new QLabel(u"Opacity"_q, &dlg), 0, 2); glowGrid->addWidget(glOp, 0, 3);
	glowGrid->addWidget(new QLabel(u"Color"_q, &dlg), 1, 0); glowGrid->addWidget(glCol, 1, 1);
	lay->addLayout(glowGrid);

	// --- 4. Color Overlay ---
	auto *ovChk = new QCheckBox(u"Color Overlay"_q, &dlg);
	ovChk->setChecked(cur->colorOverlayEnabled);
	lay->addWidget(ovChk);
	auto *ovGrid = new QGridLayout();
	auto *ovOp = new QSpinBox(&dlg); ovOp->setRange(0, 100); ovOp->setValue(int(std::lround(cur->colorOverlayOpacity * 100.))); ovOp->setSuffix(u"%"_q);
	auto *ovCol = new QPushButton(&dlg); styleColorBtn(ovCol, cur->colorOverlayColor);
	ovGrid->addWidget(new QLabel(u"Opacity"_q, &dlg), 0, 0); ovGrid->addWidget(ovOp, 0, 1);
	ovGrid->addWidget(new QLabel(u"Color"_q, &dlg), 0, 2); ovGrid->addWidget(ovCol, 0, 3);
	lay->addLayout(ovGrid);

	// Live connections
	QObject::connect(strokeChk, &QCheckBox::toggled, &dlg, [&](bool v) { cur->strokeEnabled = v; previewNow(); });
	QObject::connect(strokeW, &QSpinBox::valueChanged, &dlg, [&](int v) { cur->strokeWidth = v; if (!cur->strokeEnabled) { strokeChk->setChecked(true); } else { previewNow(); } });
	QObject::connect(strokePos, &QComboBox::currentIndexChanged, &dlg, [&](int i) { cur->strokePosition = LayerStyle::StrokePosition(std::clamp(i, 0, 2)); previewNow(); });
	QObject::connect(strokeCol, &QPushButton::clicked, &dlg, [&] {
		const auto c = QColorDialog::getColor(cur->strokeColor, &dlg, u"Stroke Color"_q);
		if (c.isValid()) { cur->strokeColor = c; styleColorBtn(strokeCol, c); strokeChk->setChecked(true); previewNow(); }
	});

	QObject::connect(shadowChk, &QCheckBox::toggled, &dlg, [&](bool v) { cur->dropShadowEnabled = v; previewNow(); });
	QObject::connect(shBlur, &QSpinBox::valueChanged, &dlg, [&](int v) { cur->dropShadowBlur = v; if (!cur->dropShadowEnabled) { shadowChk->setChecked(true); } else { previewNow(); } });
	QObject::connect(shOp, &QSpinBox::valueChanged, &dlg, [&](int v) { cur->dropShadowOpacity = v / 100.; if (!cur->dropShadowEnabled) { shadowChk->setChecked(true); } else { previewNow(); } });
	QObject::connect(shOx, &QSpinBox::valueChanged, &dlg, [&](int v) { cur->dropShadowOffsetX = v; previewNow(); });
	QObject::connect(shOy, &QSpinBox::valueChanged, &dlg, [&](int v) { cur->dropShadowOffsetY = v; previewNow(); });
	QObject::connect(shCol, &QPushButton::clicked, &dlg, [&] {
		const auto c = QColorDialog::getColor(cur->dropShadowColor, &dlg, u"Drop Shadow Color"_q);
		if (c.isValid()) { cur->dropShadowColor = c; styleColorBtn(shCol, c); shadowChk->setChecked(true); previewNow(); }
	});

	QObject::connect(glowChk, &QCheckBox::toggled, &dlg, [&](bool v) { cur->outerGlowEnabled = v; previewNow(); });
	QObject::connect(glRad, &QSpinBox::valueChanged, &dlg, [&](int v) { cur->outerGlowRadius = v; if (!cur->outerGlowEnabled) { glowChk->setChecked(true); } else { previewNow(); } });
	QObject::connect(glOp, &QSpinBox::valueChanged, &dlg, [&](int v) { cur->outerGlowOpacity = v / 100.; if (!cur->outerGlowEnabled) { glowChk->setChecked(true); } else { previewNow(); } });
	QObject::connect(glCol, &QPushButton::clicked, &dlg, [&] {
		const auto c = QColorDialog::getColor(cur->outerGlowColor, &dlg, u"Outer Glow Color"_q);
		if (c.isValid()) { cur->outerGlowColor = c; styleColorBtn(glCol, c); glowChk->setChecked(true); previewNow(); }
	});

	QObject::connect(ovChk, &QCheckBox::toggled, &dlg, [&](bool v) { cur->colorOverlayEnabled = v; previewNow(); });
	QObject::connect(ovOp, &QSpinBox::valueChanged, &dlg, [&](int v) { cur->colorOverlayOpacity = v / 100.; if (!cur->colorOverlayEnabled) { ovChk->setChecked(true); } else { previewNow(); } });
	QObject::connect(ovCol, &QPushButton::clicked, &dlg, [&] {
		const auto c = QColorDialog::getColor(cur->colorOverlayColor, &dlg, u"Color Overlay"_q);
		if (c.isValid()) { cur->colorOverlayColor = c; styleColorBtn(ovCol, c); ovChk->setChecked(true); previewNow(); }
	});

	auto *btns = new QHBoxLayout();
	auto *resetBtn = new QPushButton(u"Clear All"_q, &dlg);
	btns->addWidget(resetBtn);
	btns->addStretch(1);
	auto *cancel = new QPushButton(u"Cancel"_q, &dlg);
	auto *ok = new QPushButton(u"Apply Live Styles"_q, &dlg);
	ok->setObjectName(u"accent"_q);
	ok->setDefault(true);
	btns->addWidget(cancel);
	btns->addWidget(ok);
	lay->addLayout(btns);

	QObject::connect(resetBtn, &QPushButton::clicked, &dlg, [&] {
		*cur = LayerStyle();
		strokeChk->setChecked(false);
		shadowChk->setChecked(false);
		glowChk->setChecked(false);
		ovChk->setChecked(false);
		previewNow();
	});
	QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
	QObject::connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);

	if (dlg.exec() != QDialog::Accepted) {
		if (_document) {
			_document->setLayerStylePreview(layerId, originalStyle);
			if (_stickerDock) {
				scheduleStickerPreview();
			}
		}
		return;
	}
	if (_document && *cur != originalStyle) {
		const auto idx = _document->indexOf(layerId);
		if (idx >= 0) {
			// Restore original before setLayerProperty so Undo cleanly reverts to originalStyle.
			_document->setLayerStylePreview(layerId, originalStyle);
			const LayerStyle finalStyle = *cur;
			_document->setLayerProperty(idx, u"Layer styles"_q, [=](Layer &l) {
				l.style = finalStyle;
			});
		}
	}
}

void Window::showTab(int index) {
	_tab = index;
	for (auto i = 0; i != int(_tabs.size()); ++i) {
		_tabs[i]->setActive(i == index);
	}
	_layers->setVisible(index == 0 && !_panelsHidden);
	_brushes->setVisible(index == 1 && !_panelsHidden);
	_adjust->setVisible(index == 2 && !_panelsHidden);
	_history->setVisible(index == 3 && !_panelsHidden);
	if (index == 2) {
		_adjust->activate();
	} else {
		_adjust->deactivate();
	}
	layout();
}

void Window::updateDocTabRects() {
	_docTabRects.clear();
	_docTabCloseRects.clear();
	_docTabAddRect = QRect();
	const auto menu = Px(36);
	const auto options = Px(40);
	const auto docTab = Px(30);
	const auto tools = _panelsHidden ? 0 : Px(72);
	const auto dock = _panelsHidden ? 0 : Px(308);
	const auto stickerW = (_stickerDock && !_panelsHidden) ? Px(264) : 0;
	const auto top = menu + (_panelsHidden ? 0 : options);
	const auto centerW = std::max(0, width() - tools - dock - stickerW);

	int rightBound = tools + centerW - Px(6);
	if (!_docActions.empty() && _docActions.front()->isVisible()) {
		rightBound = _docActions.front()->x() - Px(8);
	}
	const int addW = _args.stickerMode ? 0 : Px(24);
	const int avail = std::max(0, rightBound - (tools + Px(4)) - addW - Px(4));
	const int count = int(_docTabs.size());
	if (count <= 0 || avail < Px(48)) {
		return;
	}
	int x = tools + Px(4);
	const int maxPerTab = std::max(Px(88), std::min(Px(220), avail / count));
	for (int i = 0; i != count; ++i) {
		const auto &t = _docTabs[i];
		const bool active = (i == _activeDocTab);
		auto label = t.title.isEmpty() ? u"Untitled"_q : t.title;
		if (t.document && t.document->modified()) {
			label += u" •"_q;
		}
		if (active && _canvas) {
			label += u" @ %1%"_q.arg(int(std::round(_canvas->zoom() * 100)));
		}
		const int closeSpace = (count > 1 || !_args.stickerMode) ? Px(22) : Px(8);
		const int wantW = st::semiboldFont->width(label) + Px(18) + closeSpace;
		const int w = std::min(maxPerTab, std::max(Px(76), wantW));
		if (x + w > rightBound - addW) {
			break;
		}
		const QRect tabR(x, top + Px(2), w, docTab - Px(2));
		_docTabRects.push_back(tabR);
		if (count > 1) {
			_docTabCloseRects.push_back(QRect(
				tabR.right() - Px(19),
				tabR.top() + (tabR.height() - Px(16)) / 2,
				Px(16),
				Px(16)));
		} else {
			_docTabCloseRects.push_back(QRect());
		}
		x += w + Px(2);
	}
	if (addW > 0 && x + addW <= rightBound) {
		_docTabAddRect = QRect(x + Px(2), top + Px(4), Px(22), docTab - Px(8));
	}
}

void Window::layout() {
	const auto menu = Px(36);
	const auto options = Px(40);
	const auto docTab = Px(30);
	const auto status = Px(26);
	const auto tools = _panelsHidden ? 0 : Px(72);
	const auto dock = _panelsHidden ? 0 : Px(308);
	const auto stickerW = (_stickerDock && !_panelsHidden) ? Px(264) : 0;

	// Top bar: brand badge (34px) + menus on left; Workspace switcher + Export CTA on right
	auto x = Px(36);
	for (const auto button : _menus) {
		button->moveToLeft(x, (menu - button->height()) / 2);
		x += button->width();
	}
	auto rightX = width() - Px(10);
	if (_sendBtn) {
		rightX -= _sendBtn->width();
		_sendBtn->moveToLeft(rightX, (menu - _sendBtn->height()) / 2);
		rightX -= Px(6);
	}
	rightX -= _done->width();
	_done->moveToLeft(rightX, (menu - _done->height()) / 2);
	rightX -= Px(14);
	for (int i = int(_workspaces.size()) - 1; i >= 0; --i) {
		auto *ws = _workspaces[i];
		rightX -= ws->width();
		ws->setVisible(rightX > x + Px(16));
		ws->moveToLeft(rightX, (menu - ws->height()) / 2);
		rightX -= Px(2);
	}

	_options->setGeometry(0, menu, width(), options);
	_options->setVisible(!_panelsHidden);

	const auto top = menu + (_panelsHidden ? 0 : options);
	const auto bottom = height() - status;
	const auto animation = _document && _document->animation().on;
	const auto strip = animation ? Px(124) : 0;

	_toolbox->setGeometry(0, top, tools, bottom - top);
	_toolbox->setVisible(!_panelsHidden);

	// Center column: Document Tab Strip + Optional Rulers + Canvas + optional Animation Timeline
	const auto centerW = std::max(0, width() - tools - dock - stickerW);
	auto actX = tools + centerW - Px(6);
	for (int i = int(_docActions.size()) - 1; i >= 0; --i) {
		auto *btn = _docActions[i];
		btn->resize(btn->naturalWidth() - Px(6), Px(24));
		actX -= btn->width();
		btn->moveToLeft(actX, top + (docTab - btn->height()) / 2);
		btn->setVisible(centerW > Px(260));
		actX -= Px(3);
	}
	updateDocTabRects();
	const auto ruler = (_showRulers && !_panelsHidden) ? Px(18) : 0;
	_canvas->setGeometry(
		tools + ruler,
		top + docTab + ruler,
		std::max(0, centerW - ruler),
		std::max(0, bottom - top - docTab - ruler - strip));
	_timeline->setGeometry(tools, bottom - strip, centerW, strip);
	_timeline->setVisible(animation);

	// Optional Live Telegram Chat Sticker Preview Dock (right of canvas when stickerMode == true)
	if (_stickerDock) {
		_stickerDock->setGeometry(tools + centerW, top, stickerW, std::max(0, bottom - top));
		_stickerDock->setVisible(!_panelsHidden);
	}

	// Right docked Inspector:
	//   [Color header + ColorDock] -> [Histogram 44px] -> [Quick FX 2-row grid] -> [Tab strip] -> [Active Panel]
	const auto dockX = width() - dock;
	const auto sectionHdr = Px(24);
	const auto colorTop = top + sectionHdr;
	const auto colorHeight = (_workspace == 3)
		? 0
		: _color->heightForWidth(dock);
	_color->setGeometry(dockX, colorTop, dock, colorHeight);
	_color->setVisible(!_panelsHidden && colorHeight > 0);

	const auto histH = Px(44);
	const auto histTop = (colorHeight > 0) ? (colorTop + colorHeight + Px(2)) : top;

	// Quick FX 2-row compact button grid (4×2)
	const auto qfxHeaderTop = histTop + histH + Px(4);
	const auto qfxRowTop = qfxHeaderTop + sectionHdr + Px(4);
	const auto cols = 4;
	const auto gap = Px(4);
	const auto pad = Px(8);
	const auto btnW = (dock - pad * 2 - gap * (cols - 1)) / cols;
	const auto btnH = Px(24);
	for (int i = 0; i < int(_quickFx.size()); ++i) {
		const auto r = i / cols;
		const auto c = i % cols;
		auto *b = _quickFx[i];
		b->setGeometry(dockX + pad + c * (btnW + gap), qfxRowTop + r * (btnH + gap), btnW, btnH);
		b->setVisible(!_panelsHidden);
	}
	const auto qfxBottom = qfxRowTop + 2 * (btnH + gap) + Px(4);

	auto tabX = dockX + Px(6);
	const auto tabY = qfxBottom + Px(4);
	for (const auto tab : _tabs) {
		tab->moveToLeft(tabX, tabY);
		tab->setVisible(!_panelsHidden);
		tabX += tab->width() + Px(2);
	}
	const auto panelTop = tabY + Px(32);
	for (const auto panel : { (QWidget*)_layers, (QWidget*)_brushes, (QWidget*)_adjust, (QWidget*)_history }) {
		panel->setGeometry(dockX, panelTop, dock, std::max(bottom - panelTop, 0));
	}
}

void Window::mousePressEvent(QMouseEvent *e) {
	const auto pos = e->pos();
	if (e->button() == Qt::LeftButton && _docTabAddRect.contains(pos)) {
		newCanvas();
		return;
	}
	for (int i = 0; i != int(_docTabRects.size()); ++i) {
		if (e->button() == Qt::LeftButton
			&& i < int(_docTabCloseRects.size())
			&& _docTabCloseRects[i].contains(pos)) {
			closeDocumentTab(i);
			return;
		}
		if (_docTabRects[i].contains(pos)) {
			if (e->button() == Qt::MiddleButton && _docTabs.size() > 1) {
				closeDocumentTab(i);
				return;
			}
			if (e->button() == Qt::LeftButton) {
				switchDocumentTab(i);
				return;
			}
		}
	}
	RpWidget::mousePressEvent(e);
}

void Window::mouseMoveEvent(QMouseEvent *e) {
	const auto pos = e->pos();
	int overTab = -1;
	int overClose = -1;
	for (int i = 0; i != int(_docTabRects.size()); ++i) {
		if (_docTabRects[i].contains(pos)) {
			overTab = i;
			if (i < int(_docTabCloseRects.size()) && _docTabCloseRects[i].contains(pos)) {
				overClose = i;
			}
			break;
		}
	}
	const bool overAdd = _docTabAddRect.contains(pos);
	if (overTab != _hoverDocTab || overClose != _hoverDocTabClose || overAdd != _hoverDocTabAdd) {
		_hoverDocTab = overTab;
		_hoverDocTabClose = overClose;
		_hoverDocTabAdd = overAdd;
		setCursor((overTab >= 0 || overAdd) ? style::cur_pointer : style::cur_default);
		update();
	}
	RpWidget::mouseMoveEvent(e);
}

void Window::leaveEventHook(QEvent *e) {
	if (_hoverDocTab >= 0 || _hoverDocTabClose >= 0 || _hoverDocTabAdd) {
		_hoverDocTab = -1;
		_hoverDocTabClose = -1;
		_hoverDocTabAdd = false;
		setCursor(style::cur_default);
		update();
	}
	RpWidget::leaveEventHook(e);
}

void Window::resizeEvent(QResizeEvent *e) {
	layout();
}

QString Window::statusText() const {
	if (!_document) {
		return QString();
	}
	auto parts = QStringList{
		u"%1 × %2 px · 8 bpc"_q.arg(_document->size().width()).arg(_document->size().height()),
		u"%1%"_q.arg(int(std::round(_canvas->zoom() * 100))),
	};
	if (_canvas->angle() != 0.) {
		parts.push_back(QString::number(int(std::round(_canvas->angle()))) + QChar(0x00B0));
	}
	if (_canvas->mirror()) {
		parts.push_back(u"mirrored"_q);
	}
	if (_document->rect().contains(_cursor)) {
		parts.push_back(u"X:%1  Y:%2"_q.arg(_cursor.x()).arg(_cursor.y()));
	}
	if (const auto layer = _document->active()) {
		parts.push_back(layer->name);
	}
	parts.push_back(ToolName(_settings.tool));
	return parts.join(u"   ·   "_q);
}

void Window::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.setRenderHint(QPainter::Antialiasing, true);
	const auto &theme = CurrentTheme();
	p.fillRect(e->rect(), theme.window);

	const auto menu = Px(36);
	const auto options = Px(40);
	const auto docTab = Px(30);
	const auto status = Px(26);
	const auto tools = _panelsHidden ? 0 : Px(72);
	const auto dock = _panelsHidden ? 0 : Px(308);
	const auto stickerW = (_stickerDock && !_panelsHidden) ? Px(264) : 0;
	const auto top = menu + (_panelsHidden ? 0 : options);

	// Top bar slightly deeper ArtCraft chrome + PhotoCraft diamond prism badge
	p.fillRect(0, 0, width(), menu, QColor(0x18, 0x18, 0x1b));
	p.fillRect(0, menu - 1, width(), 1, theme.border);
	{
		const auto cx = Px(18);
		const auto cy = menu / 2;
		const auto r = Px(9);
		QPolygonF diamond;
		diamond << QPointF(cx, cy - r) << QPointF(cx + r, cy)
			<< QPointF(cx, cy + r) << QPointF(cx - r, cy);
		QLinearGradient g(cx - r, cy - r, cx + r, cy + r);
		g.setColorAt(0.0, QColor(0x3b, 0x9e, 0xff));
		g.setColorAt(1.0, QColor(0x8a, 0x5c, 0xf6));
		p.setPen(Qt::NoPen);
		p.setBrush(g);
		p.drawPolygon(diamond);
		p.setBrush(QColor(255, 255, 255, 210));
		QPolygonF inner;
		inner << QPointF(cx, cy - r * 0.42) << QPointF(cx + r * 0.42, cy)
			<< QPointF(cx, cy + r * 0.42) << QPointF(cx - r * 0.42, cy);
		p.drawPolygon(inner);
	}

	// Multi-Document Tab Strip above Canvas (PhotoCraft / EffectCraft style)
	const auto centerW = std::max(0, width() - tools - dock - stickerW);
	p.fillRect(tools, top, centerW, docTab, QColor(0x19, 0x19, 0x1c));
	p.fillRect(tools, top + docTab - 1, centerW, 1, theme.border);
	updateDocTabRects();
	for (int i = 0; i != int(_docTabRects.size()) && i < int(_docTabs.size()); ++i) {
		const auto &t = _docTabs[i];
		const auto &tabRect = _docTabRects[i];
		const bool active = (i == _activeDocTab);
		const bool hover = (i == _hoverDocTab);
		p.fillRect(tabRect, active ? theme.panel : (hover ? theme.hover : QColor(0x1f, 0x1f, 0x24)));
		if (active) {
			p.fillRect(tabRect.left(), tabRect.top(), tabRect.width(), 2, theme.accent);
		}
		p.fillRect(tabRect.right(), tabRect.top(), 1, tabRect.height(), theme.border);
		auto label = t.title.isEmpty() ? u"Untitled"_q : t.title;
		if (t.document && t.document->modified()) {
			label += u" •"_q;
		}
		if (active && _canvas) {
			label += u" @ %1%"_q.arg(int(std::round(_canvas->zoom() * 100)));
		}
		const auto closeR = (i < int(_docTabCloseRects.size())) ? _docTabCloseRects[i] : QRect();
		const int textRight = closeR.isEmpty() ? Px(8) : Px(22);
		const auto textRect = tabRect.adjusted(Px(8), 0, -textRight, 0);
		p.setFont(active ? st::semiboldFont->f : st::normalFont->f);
		p.setPen(active ? theme.fg : theme.sub);
		p.drawText(
			textRect,
			Qt::AlignVCenter | Qt::AlignLeft,
			(active ? st::semiboldFont : st::normalFont)->elided(label, std::max(10, textRect.width())));
		if (!closeR.isEmpty()) {
			if (i == _hoverDocTabClose) {
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(255, 255, 255, 32));
				p.drawRoundedRect(closeR, Px(3), Px(3));
			}
			p.setPen((i == _hoverDocTabClose) ? theme.fg : theme.sub);
			p.setFont(st::semiboldFont->f);
			p.drawText(closeR, Qt::AlignCenter, u"×"_q);
		}
	}
	if (!_docTabAddRect.isEmpty()) {
		p.setPen(Qt::NoPen);
		p.setBrush(_hoverDocTabAdd ? theme.hover : Qt::transparent);
		p.drawRoundedRect(_docTabAddRect, Px(4), Px(4));
		p.setPen(_hoverDocTabAdd ? theme.fg : theme.sub);
		p.setFont(st::semiboldFont->f);
		p.drawText(_docTabAddRect, Qt::AlignCenter, u"+"_q);
	}

	// Canvas Rulers (top + left bars with live electric-blue cursor markers)
	const auto ruler = (_showRulers && !_panelsHidden) ? Px(18) : 0;
	if (ruler > 0 && centerW > ruler) {
		const auto rTop = top + docTab;
		const auto cH = std::max(0, height() - status - rTop);
		p.fillRect(tools, rTop, centerW, ruler, QColor(0x1b, 0x1b, 0x20));
		p.fillRect(tools, rTop, ruler, cH, QColor(0x1b, 0x1b, 0x20));
		p.setPen(theme.border);
		p.drawLine(tools, rTop + ruler - 1, tools + centerW, rTop + ruler - 1);
		p.drawLine(tools + ruler - 1, rTop, tools + ruler - 1, rTop + cH);
		// Tick marks
		p.setPen(QColor(0x56, 0x56, 0x64));
		for (int tx = tools + ruler; tx < tools + centerW; tx += Px(12)) {
			const bool major = ((tx - tools - ruler) % Px(60) == 0);
			p.drawLine(tx, rTop + ruler - (major ? Px(8) : Px(4)), tx, rTop + ruler - 1);
		}
		for (int ty = rTop + ruler; ty < rTop + cH; ty += Px(12)) {
			const bool major = ((ty - rTop - ruler) % Px(60) == 0);
			p.drawLine(tools + ruler - (major ? Px(8) : Px(4)), ty, tools + ruler - 1, ty);
		}
		// Corner origin square
		p.fillRect(tools, rTop, ruler - 1, ruler - 1, QColor(0x23, 0x23, 0x29));
	}

	// Dock separator lines + Inspector section headers + Live RGB Histogram
	if (!_panelsHidden) {
		const auto dockX = width() - dock;
		p.fillRect(tools - 1, top, 1, height() - top - status, theme.border);
		p.fillRect(dockX, top, 1, height() - top - status, theme.border);

		const auto sectionHdr = Px(24);
		const auto drawHdr = [&](int y, const QString &title) {
			p.fillRect(dockX + 1, y, dock - 1, sectionHdr, QColor(0x23, 0x23, 0x28));
			p.fillRect(dockX + 1, y + sectionHdr - 1, dock - 1, 1, theme.border);
			auto f = st::semiboldFont->f;
			f.setPixelSize(std::max(10, f.pixelSize() - 1));
			p.setFont(f);
			p.setPen(theme.sub);
			p.drawText(QRect(dockX + Px(10), y, dock - Px(20), sectionHdr), Qt::AlignVCenter | Qt::AlignLeft, title);
		};
		const auto colorHeight = (_workspace == 3) ? 0 : _color->heightForWidth(dock);
		if (colorHeight > 0) {
			drawHdr(top, u"COLOR  ≡"_q);
		}
		const auto histH = Px(44);
		const auto histTop = (colorHeight > 0) ? (top + sectionHdr + colorHeight + Px(2)) : top;
		// Paint Live RGB Histogram
		const QRect hr(dockX + Px(8), histTop + Px(2), dock - Px(16), histH - Px(4));
		p.fillRect(hr, QColor(0x14, 0x14, 0x17));
		p.setPen(theme.border);
		p.drawRect(hr);
		const double bw = double(hr.width() - 2) / 64.0;
		p.setPen(Qt::NoPen);
		for (int i = 0; i < 64; ++i) {
			const double bx = hr.left() + 1 + i * bw;
			const auto drawBar = [&](float v, QColor c) {
				const double bh = v * (hr.height() - 4);
				if (bh > 0.5) {
					p.setBrush(c);
					p.drawRect(QRectF(bx, hr.bottom() - 1 - bh, std::max(1.5, bw), bh));
				}
			};
			drawBar(_histR[i], QColor(0xff, 0x4d, 0x5a, 105));
			drawBar(_histG[i], QColor(0x4d, 0xe8, 0x7a, 105));
			drawBar(_histB[i], QColor(0x4d, 0x9e, 0xff, 115));
		}

		const auto qfxHeaderTop = histTop + histH + Px(4);
		drawHdr(qfxHeaderTop, u"QUICK FX & CUTOUT  ≡"_q);
	}

	// PhotoCraft Status Bar
	p.fillRect(0, height() - status, width(), status, QColor(0x18, 0x18, 0x1b));
	p.fillRect(0, height() - status, width(), 1, theme.border);
	p.setFont(st::normalFont->f);
	if (_document) {
		const auto zoomTxt = u"%1%"_q.arg(int(std::round(_canvas->zoom() * 100)));
		const auto zoomW = st::semiboldFont->width(zoomTxt) + Px(14);
		p.setFont(st::semiboldFont->f);
		p.setPen(QColor(0x52, 0xa8, 0xff));
		p.drawText(QRect(Px(10), height() - status, zoomW, status), Qt::AlignLeft | Qt::AlignVCenter, zoomTxt);
		p.setFont(st::normalFont->f);
		p.setPen(theme.sub);
		p.drawText(
			QRect(Px(14) + zoomW, height() - status, width() - Px(28) - zoomW, status),
			Qt::AlignLeft | Qt::AlignVCenter,
			statusText());
	}
}

void Window::showMenu(int index, QPoint at) {
	_menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	const auto add = [&](QString text, QString keys, Fn<void()> action) {
		_menu->addAction(
			keys.isEmpty() ? text : (text + u"\t"_q + keys),
			crl::guard(this, action));
	};
	const auto document = _document;
	switch (index) {
	case 0:
		add(u"New picture…"_q, u"Ctrl+N"_q, [=] { newCanvas(); });
		add(u"Open…"_q, u"Ctrl+O"_q, [=] { openFile(); });
		add(u"Save project (.ora)…"_q, u"Ctrl+S"_q, [=] { saveProject(); });
		add(u"Export picture…"_q, u"Ctrl+Shift+E"_q, [=] { exportPicture(); });
		add(u"Send to Telegram friend…"_q, QString(), [=] { sendPictureToFriend(); });
		add(u"Process many pictures…"_q, QString(), [=] { ShowBatch(this); });
		add(u"Copy the picture"_q, u"Ctrl+Shift+C"_q, [=] {
			QGuiApplication::clipboard()->setImage(_document->flatten());
		});
		if (_args.done) {
			_menu->addSeparator();
			add(_args.stickerMode ? u"Apply to Sticker Pack"_q : u"Done"_q, u"Ctrl+Enter"_q, [=] { finish(); });
		}
		_menu->addSeparator();
		if (_docTabs.size() > 1) {
			add(u"Close tab"_q, u"Ctrl+W"_q, [=] { closeDocumentTab(_activeDocTab); });
		}
		add(u"Close window"_q, QString(), [=] { close(); });
		break;
	case 1:
		add(u"Undo"_q, u"Ctrl+Z"_q, [=] { _document->undo(); });
		add(u"Redo"_q, u"Ctrl+Shift+Z"_q, [=] { _document->redo(); });
		_menu->addSeparator();
		add(u"Cut"_q, u"Ctrl+X"_q, [=] { copySelection(true); });
		add(u"Copy"_q, u"Ctrl+C"_q, [=] { copySelection(false); });
		add(u"Paste as a layer"_q, u"Ctrl+V"_q, [=] { paste(); });
		add(u"Clear"_q, u"Delete"_q, [=] { _document->clearLayer(); });
		add(u"Fill with the color"_q, u"Shift+Backspace"_q, [=] { fillSelection(); });
		_menu->addSeparator();
		add(u"Free transform"_q, u"Ctrl+T"_q, [=] { selectTool(Tool::Transform); });
		add(u"Flip horizontally"_q, QString(), [=] {
			_canvas->transformAction(TransformAction::FlipHorizontal);
		});
		add(u"Flip vertically"_q, QString(), [=] {
			_canvas->transformAction(TransformAction::FlipVertical);
		});
		break;
	case 2:
		add(u"Everything"_q, u"Ctrl+A"_q, [=] { selectAll(); });
		add(u"Nothing"_q, u"Ctrl+D"_q, [=] {
			if (!_document->selection().isEmpty()) {
				_document->setSelection(QPainterPath(), u"Deselect"_q);
			}
		});
		add(u"Invert"_q, u"Ctrl+Shift+I"_q, [=] { invertSelection(); });
		_menu->addSeparator();
		add(u"Magic wand"_q, u"W"_q, [=] { selectTool(Tool::Wand); });
		break;
	case 3:
		add(u"New layer"_q, u"Ctrl+Shift+N"_q, [=] { _document->addLayer(QString()); });
		add(u"Duplicate"_q, u"Ctrl+J"_q, [=] { _document->duplicateLayer(); });
		add(u"Merge down"_q, u"Ctrl+E"_q, [=] { _document->mergeDown(); });
		add(u"Delete"_q, QString(), [=] { _document->removeLayer(); });
		_menu->addSeparator();
		add(u"Live Layer Styles (fx)…"_q, QString(), [=] { openLayerStylesDialog(); });
		add(u"Flatten the picture"_q, QString(), [=] { _document->flattenImage(); });
		_menu->addSeparator();
		if (const auto layer = _document->active(); layer && !layer->mask.isNull()) {
			const auto editing = _document->editingMask();
			add(editing ? u"Edit the layer, not the mask"_q : u"Edit the mask"_q, QString(), [=] {
				_document->setEditingMask(!editing);
			});
			add(layer->maskEnabled ? u"Turn the mask off"_q : u"Turn the mask on"_q, QString(), [=] {
				_document->setLayerProperty(
					_document->activeIndex(),
					u"Turn mask on / off"_q,
					[](Layer &l) { l.maskEnabled = !l.maskEnabled; });
			});
			add(u"Apply the mask"_q, QString(), [=] { _document->removeMask(true); });
			add(u"Delete the mask"_q, QString(), [=] { _document->removeMask(false); });
		} else {
			add(u"Add a mask"_q, QString(), [=] { _document->addMask(false); });
			if (!_document->selection().isEmpty()) {
				add(u"Add a mask from the selection"_q, QString(), [=] {
					_document->addMask(true);
				});
			}
		}
		break;
	case 4:
		add(u"Crop (Interactive)"_q, u"C"_q, [=] { selectTool(Tool::Crop); });
		add(u"Crop exact pixels…"_q, QString(), [=] { openCropDialog(); });
		_menu->addSeparator();
		add(u"Canvas size…"_q, QString(), [=] { canvasSize(); });
		add(u"Picture size…"_q, QString(), [=] { imageSize(); });
		_menu->addSeparator();
		add(u"Flip horizontally"_q, QString(), [=] { flip(true); });
		add(u"Flip vertically"_q, QString(), [=] { flip(false); });
		add(u"Turn right 90°"_q, QString(), [=] { turn(true); });
		add(u"Turn left 90°"_q, QString(), [=] { turn(false); });
		_menu->addSeparator();
		add(u"Ready for: avatar (square)"_q, QString(), [=] { readyFor(0); });
		add(u"Ready for: sticker (512 px)"_q, QString(), [=] { readyFor(1); });
		add(u"Ready for: story (1080×1920)"_q, QString(), [=] { readyFor(2); });
		_menu->addSeparator();
		add(u"Sticker magic: remove background"_q, QString(), [=] { cutActiveLayerBgAsync(); });
		add(u"Sticker magic: white outline + shadow"_q, QString(), [=] { applyFilter(Filter::StickerOutline); });
		add(u"Meme caption (Top | Bottom)…"_q, QString(), [=] {
			const auto raw = AskText(this, u"TOP TEXT | BOTTOM TEXT"_q);
			if (!raw || raw->trimmed().isEmpty()) {
				return;
			}
			const auto parts = raw->split('|');
			const auto topText = parts.value(0).trimmed().toUpper();
			const auto botText = parts.value(1).trimmed().toUpper();
			const auto size = _document->size();
			const auto addLine = [&](const QString &txt, bool bottom) {
				if (txt.isEmpty()) return;
				auto spec = TextSpec{
					.text = txt,
					.size = std::max(std::min(size.width(), size.height()) * 0.085, 20.),
					.bold = true,
					.color = QColor(255, 255, 255),
				};
				const auto local = TextLocalRect(spec);
				const auto x = std::max(8., (size.width() - local.width()) * 0.5);
				const auto y = bottom
					? std::max(8., size.height() - local.height() - spec.size * 0.45)
					: std::max(8., spec.size * 0.35);
				spec.transform = QTransform::fromTranslate(x, y);
				_document->addTextLayer(spec);
			};
			addLine(topText, false);
			addLine(botText, true);
		});
		add(u"Watermark…"_q, QString(), [=] { addWatermark(); });
		break;
	case 5:
		add(u"Adjust: light, color, curve…"_q, QString(), [=] { showTab(2); });
		_menu->addSeparator();
		for (const auto filter : {
				Filter::Grayscale, Filter::Sepia, Filter::Invert,
				Filter::Posterize, Filter::Pixelate, Filter::Blur,
				Filter::Sharpen, Filter::Emboss, Filter::Noise }) {
			add(FilterName(filter), QString(), [=] { applyFilter(filter); });
		}
		_menu->addSeparator();
		for (const auto filter : {
				Filter::RemoveBg, Filter::StickerOutline,
				Filter::ChromaticPrism, Filter::VhsScanlines,
				Filter::DeepGlow, Filter::ThermalVision,
				Filter::HalftoneManga, Filter::PsxRetro }) {
			add(FilterName(filter), QString(), [=] { applyFilter(filter); });
		}
		{
			auto first = true;
			Xogram::Plugins::FillStudioFilters([&](
					QString text,
					Fn<void(QVariantMap)> run) {
				if (std::exchange(first, false)) {
					_menu->addSeparator();
				}
				add(text, QString(), [=] { applyPluginFilter(text, run); });
			});
		}
		break;
	case 6:
		add(u"Zoom in"_q, u"Ctrl+="_q, [=] { _canvas->zoomBy(1.25); });
		add(u"Zoom out"_q, u"Ctrl+-"_q, [=] { _canvas->zoomBy(0.8); });
		add(u"Fit to the window"_q, u"Ctrl+0"_q, [=] { _canvas->fit(); });
		add(u"Actual pixels"_q, u"Ctrl+1"_q, [=] { _canvas->zoomTo(1.); });
		_menu->addSeparator();
		add(u"Turn the view left"_q, u"4"_q, [=] { _canvas->rotateTo(_canvas->angle() - 15.); });
		add(u"Turn the view right"_q, u"6"_q, [=] { _canvas->rotateTo(_canvas->angle() + 15.); });
		add(u"Straighten the view"_q, u"5"_q, [=] { _canvas->rotateTo(0.); });
		add(u"Mirror the view"_q, u"F"_q, [=] { _canvas->setMirror(!_canvas->mirror()); });
		_menu->addSeparator();
		add(_panelsHidden ? u"Show the panels"_q : u"Hide the panels"_q, u"Tab"_q, [=] {
			_panelsHidden = !_panelsHidden;
			showTab(_tab);
			update();
		});
		_menu->addSeparator();
		const auto animation = _document->animation().on;
		add(animation ? u"Leave the animation"_q : u"Animation, frame by frame"_q, QString(), [=] {
			setAnimationMode(!animation);
		});
		if (animation) {
			add(u"Export the animation…"_q, QString(), [=] { exportAnimation(); });
		}
		break;
	}
	(void)document;
	_menu->popup(at);
}

void Window::newCanvas() {
	const auto initSize = _document ? _document->size() : _args.newSize;
	const auto chosen = AskNewCanvas(this, initSize, _settings.secondary);
	if (!chosen) {
		return;
	}
	auto document = std::make_unique<Document>(chosen->size, chosen->background);
	document->markSaved();
	const auto tabTitle = (_docTabs.empty())
		? u"Untitled"_q
		: u"Untitled %1"_q.arg(int(_docTabs.size()) + 1);
	addDocumentTab(std::move(document), tabTitle);
}

void Window::openFile() {
	FileDialog::GetOpenPaths(
		this,
		u"Open pictures or projects"_q,
		u"Pictures and projects (*.ora *.kra *.psd *.png *.jpg *.jpeg *.webp *.bmp *.gif);;All files (*)"_q,
		crl::guard(this, [=](FileDialog::OpenResult &&result) {
			if (result.paths.isEmpty()) {
				return;
			}
			for (const auto &path : result.paths) {
				auto document = std::unique_ptr<Document>();
				auto error = QString();
				auto nextProjectPath = QString();
				if (path.endsWith(u".ora"_q, Qt::CaseInsensitive)) {
					document = Document::LoadOra(path);
					nextProjectPath = path;
				} else if (IsImportable(path)) {
					document = Document::Import(path, &error);
				} else {
					QImageReader reader(path);
					reader.setAutoTransform(true);
					auto image = reader.read();
					if (!image.isNull()) {
						document = std::make_unique<Document>(image);
						document->markSaved();
					}
				}
				if (!document) {
					QMessageBox::warning(
						this,
						u"xogram Canvas"_q,
						error.isEmpty() ? u"Could not open the file."_q : error);
					continue;
				}
				addDocumentTab(
					std::move(document),
					QFileInfo(path).completeBaseName(),
					nextProjectPath,
					true);
			}
		}));
}

void Window::saveProject(Fn<void()> after) {
	const auto save = [=](const QString &path) {
		if (_document->saveOra(path)) {
			_projectPath = path;
			if (_activeDocTab >= 0 && _activeDocTab < int(_docTabs.size())) {
				_docTabs[_activeDocTab].projectPath = path;
			}
			_document->markSaved();
			updateTitle();
			if (after) {
				after();
			}
		} else {
			QMessageBox::warning(this, u"xogram Canvas"_q, u"Could not save the project."_q);
		}
	};
	if (!_projectPath.isEmpty() && !_args.done) {
		save(_projectPath);
		return;
	}
	FileDialog::GetWritePath(
		this,
		u"Save the project"_q,
		u"OpenRaster (*.ora)"_q,
		QDir::home().filePath((_args.title.isEmpty() ? u"picture"_q : _args.title) + u".ora"_q),
		crl::guard(this, [=](QString &&path) {
			if (!path.isEmpty()) {
				if (!path.endsWith(u".ora"_q, Qt::CaseInsensitive)) {
					path += u".ora"_q;
				}
				save(path);
			}
		}));
}

void Window::exportPicture() {
	FileDialog::GetWritePath(
		this,
		u"Export the picture"_q,
		u"PNG (*.png);;JPEG (*.jpg);;WebP (*.webp)"_q,
		QDir::home().filePath((_args.title.isEmpty() ? u"picture"_q : _args.title) + u".png"_q),
		crl::guard(this, [=](QString &&path) {
			if (path.isEmpty()) {
				return;
			}
			auto image = _document->flatten();
			const auto lower = path.toLower();
			if (lower.endsWith(u".jpg"_q) || lower.endsWith(u".jpeg"_q)) {
				auto opaque = QImage(image.size(), QImage::Format_RGB32);
				opaque.fill(Qt::white);
				auto p = QPainter(&opaque);
				p.drawImage(0, 0, image);
				p.end();
				image = opaque;
			} else if (!lower.endsWith(u".png"_q) && !lower.endsWith(u".webp"_q)) {
				path += u".png"_q;
			}
			if (!image.save(path, nullptr, 95)) {
				QMessageBox::warning(this, u"xogram Canvas"_q, u"Could not export the picture."_q);
			}
		}));
}

void Window::sendPictureToFriend() {
	if (!_document) {
		return;
	}
	const auto dir = QDir(cWorkingDir() + u"xogram/canvas_exports"_q);
	dir.mkpath(u"."_q);
	const auto tmpPath = dir.filePath(
		u"xogram-canvas-%1.png"_q.arg(QDateTime::currentMSecsSinceEpoch()));
	if (!_document->flatten().save(tmpPath, "PNG")) {
		QMessageBox::warning(this, u"xogram Canvas"_q, u"Could not prepare image for sending."_q);
		return;
	}
	Xogram::UiTools::PickRecipientInWindow(
		this,
		u"Send Picture to Chat"_q,
		[=](not_null<Data::Thread*> thread) {
			const auto session = &thread->session();
			auto list = Storage::PrepareMediaList(
				QStringList{ tmpPath },
				st::sendMediaPreviewSize,
				session->premium());
			if (list.error != Ui::PreparedList::Error::None || list.files.empty()) {
				QMessageBox::warning(this, u"xogram Canvas"_q, u"Could not prepare image."_q);
				return;
			}
			session->api().sendFiles(
				std::move(list),
				SendMediaType::Photo,
				nullptr,
				Api::SendAction(thread, Api::SendOptions()));
			if (const auto w = Core::App().activePrimaryWindow()) {
				if (const auto c = w->sessionController()) {
					c->showToast(u"Picture sent!"_q);
				}
			}
		});
}

void Window::dragEnterEvent(QDragEnterEvent *e) {
	if (e->mimeData()->hasUrls() || e->mimeData()->hasImage()) {
		e->acceptProposedAction();
		return;
	}
	RpWidget::dragEnterEvent(e);
}

void Window::dropEvent(QDropEvent *e) {
	const auto *mime = e->mimeData();
	auto addImageAsLayer = [&](const QImage &src, const QString &name) {
		if (src.isNull() || !_document) return;
		const QSize docSz = _document->size();
		QImage placed(docSz, QImage::Format_ARGB32_Premultiplied);
		placed.fill(Qt::transparent);
		QImage scaled = src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
		const QSize fitBox = _args.stickerMode
			? QSize(std::max(64, docSz.width() - 48), std::max(64, docSz.height() - 48))
			: docSz;
		if (scaled.width() > fitBox.width() || scaled.height() > fitBox.height()) {
			scaled = scaled.scaled(fitBox, Qt::KeepAspectRatio, Qt::SmoothTransformation);
		}
		QPainter p(&placed);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		p.drawImage(
			(docSz.width() - scaled.width()) / 2,
			(docSz.height() - scaled.height()) / 2,
			scaled);
		_document->addLayer(name, std::move(placed));
		refreshPanels();
		rebuildHistogram();
	};
	if (mime->hasUrls()) {
		QStringList localPaths;
		for (const QUrl &url : mime->urls()) {
			if (url.isLocalFile()) {
				localPaths.push_back(url.toLocalFile());
			}
		}
		const bool openAsTabs = !_args.stickerMode && (localPaths.size() > 1);
		bool handled = false;
		for (const QString &path : localPaths) {
			if (path.endsWith(u".ora"_q, Qt::CaseInsensitive)) {
				if (auto doc = Document::LoadOra(path)) {
					addDocumentTab(std::move(doc), QFileInfo(path).completeBaseName(), path, true);
					handled = true;
				}
			} else if (IsImportable(path)) {
				QString err;
				if (auto doc = Document::Import(path, &err)) {
					addDocumentTab(std::move(doc), QFileInfo(path).completeBaseName(), QString(), true);
					handled = true;
				}
			} else {
				QImageReader reader(path);
				reader.setAutoTransform(true);
				const QImage img = reader.read();
				if (!img.isNull()) {
					if (openAsTabs) {
						auto doc = std::make_unique<Document>(img);
						doc->markSaved();
						addDocumentTab(std::move(doc), QFileInfo(path).completeBaseName(), QString(), true);
					} else {
						addImageAsLayer(img, QFileInfo(path).completeBaseName());
					}
					handled = true;
				}
			}
		}
		if (handled) {
			e->acceptProposedAction();
			return;
		}
	}
	if (mime->hasImage()) {
		const QImage img = qvariant_cast<QImage>(mime->imageData());
		if (!img.isNull()) {
			addImageAsLayer(img, u"Dropped Image"_q);
			e->acceptProposedAction();
			return;
		}
	}
	RpWidget::dropEvent(e);
}

void Window::setAnimationMode(bool on) {
	auto value = _document->animation();
	value.on = on;
	_document->setAnimation(value);
	if (on && _document->layers().size() < 2) {
		_document->addLayer(QString());
	}
	_timeline->refresh();
	layout();
	update();
}

void Window::exportAnimation() {
	const auto frames = _document->frames();
	if (frames.empty()) {
		return;
	}
	FileDialog::GetWritePath(
		this,
		u"Export the animation"_q,
		u"WebM video, with transparency (*.webm);;PNG frames (*.png)"_q,
		QDir::home().filePath((_args.title.isEmpty() ? u"animation"_q : _args.title) + u".webm"_q),
		crl::guard(this, [=](QString &&path) {
			if (path.isEmpty()) {
				return;
			}
			auto images = std::vector<QImage>();
			for (const auto index : frames) {
				images.push_back(_document->frameImage(index));
			}
			if (path.toLower().endsWith(u".png"_q)) {
				const auto base = path.left(path.size() - 4);
				for (auto i = 0; i != int(images.size()); ++i) {
					images[i].save(u"%1_%2.png"_q.arg(base).arg(i + 1, 3, 10, QChar('0')));
				}
				return;
			}
			if (!path.toLower().endsWith(u".webm"_q)) {
				path += u".webm"_q;
			}
			const auto fps = double(_document->animation().fps);
			setCursor(Qt::BusyCursor);
			crl::async([=, images = std::move(images)] {
				const auto result = Media::Encode::RunFramesWebmSticker(
					images,
					fps,
					std::numeric_limits<int64>::max());
				auto saved = false;
				if (!result.empty()) {
					auto file = QFile(path);
					saved = file.open(QIODevice::WriteOnly)
						&& (file.write(result.bytes) == result.bytes.size());
				}
				crl::on_main(this, [=] {
					unsetCursor();
					if (!saved) {
						QMessageBox::warning(
							this,
							u"xogram Canvas"_q,
							u"Could not export the animation."_q);
					}
				});
			});
		}));
}

void Window::finish() {
	if (!_args.done || _finished || !_document) {
		return;
	}
	_finished = true;
	if (_args.stickerMode && !_args.draftOraPath.isEmpty()) {
		QDir().mkpath(QFileInfo(_args.draftOraPath).absolutePath());
		(void)_document->saveOra(_args.draftOraPath);
	}
	// Flatten bakes all live LayerStyles + Sticker Finishing (outline/shadow) at 512x512 RGBA.
	auto baked = _document->flatten();
	if (_args.stickerMode && baked.size() != QSize(512, 512)) {
		baked = baked.scaled(512, 512, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	}
	_args.done(std::move(baked), *_document);
	_document->markSaved();
	close();
}

void Window::copySelection(bool cut) {
	const auto layer = _document->active();
	if (!layer) {
		return;
	}
	const auto &selection = _document->selection();
	auto image = layer->image;
	auto area = _document->rect();
	if (!selection.isEmpty()) {
		area = selection.boundingRect().toAlignedRect().intersected(area);
		image = image.copy(area);
		auto mask = QImage(area.size(), QImage::Format_ARGB32_Premultiplied);
		mask.fill(Qt::transparent);
		{
			auto p = QPainter(&mask);
			p.setRenderHint(QPainter::Antialiasing);
			p.translate(-area.topLeft());
			p.fillPath(selection, Qt::white);
		}
		auto p = QPainter(&image);
		p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
		p.drawImage(0, 0, mask);
	}
	QGuiApplication::clipboard()->setImage(image);
	if (cut) {
		_document->clearLayer();
	}
}

void Window::paste() {
	auto image = QGuiApplication::clipboard()->image();
	if (image.isNull()) {
		return;
	}
	const auto &selection = _document->selection();
	const auto at = selection.isEmpty()
		? QPoint(
			(_document->size().width() - image.width()) / 2,
			(_document->size().height() - image.height()) / 2)
		: selection.boundingRect().toAlignedRect().topLeft();
	auto placed = QImage(_document->size(), QImage::Format_ARGB32_Premultiplied);
	placed.fill(Qt::transparent);
	{
		auto p = QPainter(&placed);
		p.drawImage(at, image);
	}
	_document->addLayer(u"Pasted"_q, placed);
	selectTool(Tool::Move);
}

void Window::selectAll() {
	auto path = QPainterPath();
	path.addRect(QRectF(_document->rect()));
	_document->setSelection(path, u"Select all"_q);
}

void Window::invertSelection() {
	auto all = QPainterPath();
	all.addRect(QRectF(_document->rect()));
	const auto &selection = _document->selection();
	_document->setSelection(
		selection.isEmpty() ? all : all.subtracted(selection),
		u"Invert selection"_q);
}

void Window::fillSelection() {
	const auto layer = _document->active();
	if (!layer || layer->locked) {
		return;
	}
	const auto &selection = _document->selection();
	const auto area = selection.isEmpty()
		? _document->rect()
		: selection.boundingRect().toAlignedRect().intersected(_document->rect());
	const auto target = _document->activeTarget();
	const auto image = _document->activePixels();
	const auto gray = qGray(_settings.primary.rgb());
	const auto color = target.mask ? QColor(gray, gray, gray) : _settings.primary;
	const auto before = image->copy(area);
	{
		auto p = QPainter(image);
		p.setRenderHint(QPainter::Antialiasing);
		if (layer->alphaLocked && !target.mask) {
			p.setCompositionMode(QPainter::CompositionMode_SourceAtop);
		}
		if (selection.isEmpty()) {
			p.fillRect(area, color);
		} else {
			p.fillPath(selection, color);
		}
	}
	_document->pushPixels(target, area, before, u"Fill selection"_q);
	_document->repaint(area);
}

void Window::applyFilter(Filter filter) {
	const auto layer = _document->active();
	if (!layer || layer->locked) {
		return;
	}
	const auto target = _document->activeTarget();
	const auto image = _document->activePixels();
	const auto before = *image;
	auto result = ApplyFilter(before, filter);
	const auto &selection = _document->selection();
	if (!selection.isEmpty()) {
		result = result.convertToFormat(QImage::Format_ARGB32_Premultiplied);
		LimitToSelection(
			result,
			result.rect(),
			before,
			_document->selectionCoverage());
	}
	*image = result;
	_document->pushPixels(target, _document->rect(), before, FilterName(filter));
	_document->repaint();
}

void Window::applyPluginFilter(QString name, Fn<void(QVariantMap)> run) {
	const auto layer = _document->active();
	const auto target = _document->activeTarget();
	const auto image = _document->activePixels();
	if (!layer || layer->locked || !image) {
		return;
	}
	const auto w = image->width();
	const auto h = image->height();
	const auto rgba = image->convertToFormat(QImage::Format_RGBA8888);
	auto input = QByteArray();
	input.reserve(qsizetype(w) * h * 4);
	for (auto y = 0; y != h; ++y) {
		input.append(
			reinterpret_cast<const char*>(rgba.constScanLine(y)),
			w * 4);
	}
	const auto base = QDir(QDir::tempPath()).filePath(
		u"xogram-studio-%1"_q.arg(base::RandomValue<uint32>()));
	const auto inputPath = base + u".rgba"_q;
	const auto outputPath = base + u"-out.rgba"_q;
	{
		auto file = QFile(inputPath);
		if (!file.open(QIODevice::WriteOnly) || file.write(input) != input.size()) {
			return;
		}
	}
	setCursor(Qt::BusyCursor);
	run({
		{ u"input"_q, inputPath },
		{ u"output"_q, outputPath },
		{ u"width"_q, w },
		{ u"height"_q, h },
		{ u"format"_q, u"RGBA8888"_q },
		{ u"mask"_q, target.mask },
	});
	unsetCursor();
	auto output = QByteArray();
	{
		auto file = QFile(outputPath);
		if (file.open(QIODevice::ReadOnly)) {
			output = file.readAll();
		}
	}
	QFile::remove(inputPath);
	QFile::remove(outputPath);
	if (output.size() != input.size() || output == input) {
		return;
	}
	auto result = QImage(w, h, QImage::Format_RGBA8888);
	for (auto y = 0; y != h; ++y) {
		memcpy(result.scanLine(y), output.constData() + qsizetype(y) * w * 4, w * 4);
	}
	result = result.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	// The layer may be gone while the plugin worked.
	const auto now = _document->pixels(target);
	if (!now || now->size() != result.size()) {
		return;
	}
	const auto before = *now;
	if (!_document->selection().isEmpty()) {
		LimitToSelection(
			result,
			result.rect(),
			before,
			_document->selectionCoverage());
	}
	*now = result;
	_document->pushPixels(target, _document->rect(), before, name);
	_document->repaint();
}

void Window::canvasSize() {
	const auto chosen = AskSize(this, u"Canvas size"_q, _document->size(), false);
	if (!chosen || *chosen == _document->size()) {
		return;
	}
	const auto size = *chosen;
	const auto old = _document->size();
	const auto shift = QPoint(
		(size.width() - old.width()) / 2,
		(size.height() - old.height()) / 2);
	_document->transformImage(u"Canvas size"_q, size, [=](const QImage &image) {
		auto result = QImage(size, QImage::Format_ARGB32_Premultiplied);
		result.fill(Qt::transparent);
		auto p = QPainter(&result);
		p.drawImage(shift, image);
		return result;
	});
	_canvas->setDocument(_document);
}

void Window::imageSize() {
	const auto chosen = AskSize(this, u"Picture size"_q, _document->size(), true);
	if (!chosen || *chosen == _document->size()) {
		return;
	}
	const auto size = *chosen;
	_document->transformImage(u"Picture size"_q, size, [=](const QImage &image) {
		return image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
	});
	_canvas->setDocument(_document);
}

void Window::readyFor(int kind) {
	const auto old = _document->size();
	if (kind == 0) {
		const auto side = std::min(old.width(), old.height());
		const auto out = std::min(side, 1024);
		const auto crop = QRect(
			(old.width() - side) / 2,
			(old.height() - side) / 2,
			side,
			side);
		_document->transformImage(u"Avatar"_q, QSize(out, out), [=](
				const QImage &image) {
			return image.copy(crop).scaled(
				out,
				out,
				Qt::IgnoreAspectRatio,
				Qt::SmoothTransformation);
		});
	} else if (kind == 1) {
		const auto size = old.scaled(512, 512, Qt::KeepAspectRatio);
		_document->transformImage(u"Sticker size"_q, size, [=](
				const QImage &image) {
			return image.scaled(
				size,
				Qt::IgnoreAspectRatio,
				Qt::SmoothTransformation);
		});
	} else {
		const auto story = QSize(1080, 1920);
		const auto fitted = old.scaled(story, Qt::KeepAspectRatio);
		const auto at = QPoint(
			(story.width() - fitted.width()) / 2,
			(story.height() - fitted.height()) / 2);
		_document->transformImage(u"Story size"_q, story, [=](
				const QImage &image) {
			auto result = QImage(story, QImage::Format_ARGB32_Premultiplied);
			result.fill(Qt::transparent);
			auto p = QPainter(&result);
			p.setRenderHint(QPainter::SmoothPixmapTransform);
			p.drawImage(QRect(at, fitted), image);
			return result;
		});
	}
	_canvas->setDocument(_document);
	_canvas->fit();
}

void Window::addWatermark() {
	const auto text = AskText(this, u"@"_q);
	if (!text || text->trimmed().isEmpty()) {
		return;
	}
	const auto size = _document->size();
	auto spec = TextSpec{
		.text = text->trimmed(),
		.size = std::max(std::min(size.width(), size.height()) * 0.045, 12.),
		.bold = true,
	};
	// Dark or light, whichever the corner is not.
	const auto corner = _document->flatten().copy(
		size.width() * 3 / 4,
		size.height() * 3 / 4,
		size.width() / 4,
		size.height() / 4).scaled(1, 1, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
	const auto light = corner.isNull() || qGray(corner.pixel(0, 0)) < 128;
	spec.color = light ? QColor(255, 255, 255) : QColor(24, 24, 28);
	const auto local = TextLocalRect(spec);
	spec.transform = QTransform::fromTranslate(
		size.width() - local.width() - spec.size,
		size.height() - local.height() - spec.size * 0.6);
	const auto id = _document->addTextLayer(spec);
	_document->setLayerProperty(
		_document->indexOf(id),
		u"Watermark"_q,
		[](Layer &layer) { layer.opacity = 0.7; });
}

void Window::flip(bool horizontal) {
	_document->transformImage(
		horizontal ? u"Flip horizontally"_q : u"Flip vertically"_q,
		_document->size(),
		[=](const QImage &image) { return image.mirrored(horizontal, !horizontal); });
}

void Window::turn(bool clockwise) {
	const auto size = _document->size().transposed();
	_document->transformImage(
		clockwise ? u"Turn right"_q : u"Turn left"_q,
		size,
		[=](const QImage &image) {
			return image.transformed(QTransform().rotate(clockwise ? 90 : -90));
		});
	_canvas->setDocument(_document);
}

void Window::addText(QPoint at) {
	if (const auto id = _document->textLayerAt(at)) {
		const auto index = _document->indexOf(id);
		_document->setActive(index);
		auto spec = *_document->layers()[index].text;
		const auto text = AskText(this, spec.text);
		if (!text) {
			return;
		}
		spec.text = *text;
		_document->setText(id, spec, u"Edit text"_q);
		return;
	}
	const auto text = AskText(this);
	if (!text) {
		return;
	}
	_styleOf = _document->addTextLayer({
		.text = *text,
		.family = _settings.textFamily,
		.size = _settings.textSize,
		.bold = _settings.textBold,
		.italic = _settings.textItalic,
		.color = _settings.primary,
		.align = _settings.textAlign,
		.transform = QTransform::fromTranslate(at.x(), at.y()),
	});
}

bool Window::handleKey(QKeyEvent *e, bool press) {
	const auto chord = EditorExt::EditorChord(e);
	const auto key = chord.key();
	const auto mods = chord.keyboardModifiers();
	if (!press) {
		if (!e->isAutoRepeat()) {
			if (key == Qt::Key_Space) {
				_canvas->setHeldTool(std::nullopt);
				return true;
			} else if (key == Qt::Key_R) {
				_canvas->setRotateHeld(false);
				return true;
			}
		}
		return false;
	}
	const auto none = (mods == Qt::NoModifier);
	const auto ctrl = (mods == Qt::ControlModifier);
	const auto shift = (mods == Qt::ShiftModifier);
	const auto ctrlShift = (mods == (Qt::ControlModifier | Qt::ShiftModifier));
	if (e->isAutoRepeat()) {
		return (key == Qt::Key_Space || key == Qt::Key_R) && none;
	}
	const auto tool = [&](Tool t) { selectTool(t); return true; };
	if (none) {
		switch (key) {
		case Qt::Key_B: return tool(Tool::Brush);
		case Qt::Key_E: return tool(Tool::Eraser);
		case Qt::Key_S: return tool(Tool::CloneStamp);
		case Qt::Key_O: return tool(Tool::DodgeBurn);
		case Qt::Key_C: return tool(Tool::Crop);
		case Qt::Key_G: return tool(Tool::Fill);
		case Qt::Key_I: return tool(Tool::Picker);
		case Qt::Key_V: return tool(Tool::Move);
		case Qt::Key_M: return tool(Tool::SelectRect);
		case Qt::Key_L: return tool(Tool::SelectLasso);
		case Qt::Key_W: return tool(Tool::Wand);
		case Qt::Key_Return:
		case Qt::Key_Enter:
			if (_canvas->cropping()) {
				_canvas->cropAction(CropAction::Apply);
				return true;
			} else if (_canvas->transforming()) {
				_canvas->transformAction(TransformAction::Apply);
				return true;
			} else if (_document->animation().on) {
				_timeline->togglePlay();
				return true;
			}
			return false;
		case Qt::Key_Comma:
		case Qt::Key_Period:
			if (_document->animation().on) {
				const auto frames = _document->frames();
				const auto i = ranges::find(frames, _document->activeIndex());
				if (i != end(frames)) {
					const auto at = int(i - begin(frames))
						+ ((key == Qt::Key_Period) ? 1 : -1);
					const auto count = int(frames.size());
					_document->setActive(frames[(at + count) % count]);
				}
				return true;
			}
			return false;
		case Qt::Key_T: return tool(Tool::Text);
		case Qt::Key_H: return tool(Tool::Hand);
		case Qt::Key_Z: return tool(Tool::Zoom);
		case Qt::Key_U:
			return tool((_settings.tool == Tool::Line)
				? Tool::Rectangle
				: (_settings.tool == Tool::Rectangle)
				? Tool::Ellipse
				: Tool::Line);
		case Qt::Key_Space: _canvas->setHeldTool(Tool::Hand); return true;
		case Qt::Key_R: _canvas->setRotateHeld(true); return true;
		case Qt::Key_X:
			std::swap(_settings.primary, _settings.secondary);
			_color->setColor(_settings.primary);
			_toolbox->refresh();
			return true;
		case Qt::Key_D:
			_settings.primary = QColor(24, 24, 28);
			_settings.secondary = QColor(255, 255, 255);
			_color->setColor(_settings.primary);
			_toolbox->refresh();
			return true;
		case Qt::Key_BracketLeft:
		case Qt::Key_BracketRight: {
			const auto factor = (key == Qt::Key_BracketRight) ? 1.15 : (1. / 1.15);
			auto &size = (_settings.tool == Tool::Eraser)
				? _settings.eraserSize
				: (_settings.tool == Tool::CloneStamp)
				? _settings.cloneSize
				: (_settings.tool == Tool::DodgeBurn)
				? _settings.dodgeSize
				: _settings.brushSize;
			size = std::clamp(size * factor, 1., 1000.);
			_options->syncSize();
			_canvas->update();
			return true;
		}
		case Qt::Key_4: _canvas->rotateTo(_canvas->angle() - 15.); return true;
		case Qt::Key_6: _canvas->rotateTo(_canvas->angle() + 15.); return true;
		case Qt::Key_5: _canvas->rotateTo(0.); return true;
		case Qt::Key_F: _canvas->setMirror(!_canvas->mirror()); return true;
		case Qt::Key_Tab:
			_panelsHidden = !_panelsHidden;
			showTab(_tab);
			update();
			return true;
		case Qt::Key_Delete:
		case Qt::Key_Backspace:
			_document->clearLayer();
			return true;
		case Qt::Key_Escape:
			_canvas->cancelGesture();
			return true;
		}
	} else if (shift) {
		switch (key) {
		case Qt::Key_G: return tool(Tool::Gradient);
		case Qt::Key_M: return tool(Tool::SelectEllipse);
		case Qt::Key_Backspace: fillSelection(); return true;
		}
	} else if (ctrl) {
		switch (key) {
		case Qt::Key_Z: _document->undo(); return true;
		case Qt::Key_Y: _document->redo(); return true;
		case Qt::Key_A: selectAll(); return true;
		case Qt::Key_D:
			if (!_document->selection().isEmpty()) {
				_document->setSelection(QPainterPath(), u"Deselect"_q);
			}
			return true;
		case Qt::Key_C: copySelection(false); return true;
		case Qt::Key_X: copySelection(true); return true;
		case Qt::Key_V: paste(); return true;
		case Qt::Key_J: _document->duplicateLayer(); return true;
		case Qt::Key_T: return tool(Tool::Transform);
		case Qt::Key_E: _document->mergeDown(); return true;
		case Qt::Key_S: saveProject(); return true;
		case Qt::Key_O: openFile(); return true;
		case Qt::Key_N: newCanvas(); return true;
		case Qt::Key_W:
			if (_docTabs.size() > 1) {
				closeDocumentTab(_activeDocTab);
			} else {
				close();
			}
			return true;
		case Qt::Key_Tab:
			if (_docTabs.size() > 1) {
				switchDocumentTab((_activeDocTab + 1) % int(_docTabs.size()));
				return true;
			}
			return false;
		case Qt::Key_Equal: _canvas->zoomBy(1.25); return true;
		case Qt::Key_Minus: _canvas->zoomBy(0.8); return true;
		case Qt::Key_0: _canvas->fit(); return true;
		case Qt::Key_1: _canvas->zoomTo(1.); return true;
		case Qt::Key_Return:
		case Qt::Key_Enter:
			if (_args.done) {
				finish();
			} else {
				exportPicture();
			}
			return true;
		}
	} else if (ctrlShift) {
		switch (key) {
		case Qt::Key_Tab:
		case Qt::Key_Backtab:
			if (_docTabs.size() > 1) {
				switchDocumentTab((_activeDocTab + int(_docTabs.size()) - 1) % int(_docTabs.size()));
				return true;
			}
			return false;
		case Qt::Key_Z: _document->redo(); return true;
		case Qt::Key_N: _document->addLayer(QString()); return true;
		case Qt::Key_I: invertSelection(); return true;
		case Qt::Key_A:
			if (!_document->selection().isEmpty()) {
				_document->setSelection(QPainterPath(), u"Deselect"_q);
			}
			return true;
		case Qt::Key_E: exportPicture(); return true;
		case Qt::Key_C:
			QGuiApplication::clipboard()->setImage(_document->flatten());
			return true;
		}
	}
	return false;
}

void Window::keyPressEvent(QKeyEvent *e) {
	if (!handleKey(e, true)) {
		RpWidget::keyPressEvent(e);
	}
}

void Window::keyReleaseEvent(QKeyEvent *e) {
	if (!handleKey(e, false)) {
		RpWidget::keyReleaseEvent(e);
	}
}

bool Window::eventHook(QEvent *e) {
	if (e->type() == QEvent::ShortcutOverride) {
		// The keys are the Studio's while it is in front.
		e->accept();
		return true;
	} else if (e->type() == QEvent::WindowDeactivate) {
		_canvas->setHeldTool(std::nullopt);
		_canvas->setRotateHeld(false);
	}
	return RpWidget::eventHook(e);
}

void Window::closeEvent(QCloseEvent *e) {
	saveSettings();
	const bool anyModified = std::any_of(_docTabs.begin(), _docTabs.end(), [](const DocTab &t) {
		return t.document && t.document->modified();
	});
	if (!_document || !anyModified || _finished) {
		e->accept();
		return;
	}
	auto box = QMessageBox(this);
	box.setStyleSheet(DialogStyle());
	box.setWindowTitle(u"xogram Canvas"_q);
	box.setText(_args.stickerMode
		? u"Apply changes to Sticker Pack before closing?"_q
		: _args.done
		? u"Keep the changes of the picture?"_q
		: u"Save the project before closing?"_q);
	const auto keep = box.addButton(
		_args.stickerMode ? u"Apply to Pack"_q : (_args.done ? u"Done"_q : u"Save…"_q),
		QMessageBox::AcceptRole);
	const auto discard = box.addButton(u"Discard"_q, QMessageBox::DestructiveRole);
	box.addButton(u"Cancel"_q, QMessageBox::RejectRole);
	box.exec();
	if (box.clickedButton() == discard) {
		e->accept();
	} else if (box.clickedButton() == keep) {
		e->ignore();
		if (_args.done) {
			crl::on_main(this, [=] { finish(); });
		} else {
			saveProject([=] { close(); });
		}
	} else {
		e->ignore();
	}
}

} // namespace

void OpenStudio(OpenArgs args) {
	Ui::PreventDelayedActivation();
	auto shared = std::make_shared<OpenArgs>(std::move(args));
	crl::on_main([shared = std::move(shared)] {
		Ui::PreventDelayedActivation();
		new Window(std::move(*shared));
	});
}

} // namespace Xogram::Studio
