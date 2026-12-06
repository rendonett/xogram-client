// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/studio/studio_window.h"

#include "xogram/studio/studio_import.h"
#include "xogram/studio/studio_select.h"
#include "xogram/studio/studio_timeline.h"
#include "media/media_video_encode.h"
#include "xogram/plugins/xogram_plugins.h"
#include "base/random.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_thread.h"
#include "main/main_session.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/chat/attach/attach_prepare.h"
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

#include <QtCore/QMimeData>
#include <QtCore/QUrl>
#include <QtGui/QDesktopServices>
#include <QtGui/QDragEnterEvent>
#include <QtGui/QDropEvent>
#include <QtGui/QImageReader>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QComboBox>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtGui/QScreen>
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

namespace Xogram::Studio {
namespace {

constexpr auto kMaxSide = 16384;

[[nodiscard]] QString SettingsPath() {
	return cWorkingDir() + u"xogram/studio.json"_q;
}

[[nodiscard]] QString DialogStyle() {
	const auto &t = CurrentTheme();
	return u"QDialog { background: %1; } QLabel, QCheckBox { color: %2; } "
		"QSpinBox, QLineEdit, QPlainTextEdit { background: %3; color: %2; "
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

class Window final : public Ui::RpWidget {
public:
	explicit Window(OpenArgs args);

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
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
	void setDocument(std::unique_ptr<Document> document);
	void layout();
	void selectTool(Tool tool);
	void settingsChanged();
	void applyStyle();
	void setAnimationMode(bool on);
	void exportAnimation();
	void syncStyle();
	void refreshPanels();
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

	OpenArgs _args;
	ToolSettings _settings;
	std::unique_ptr<Document> _document;
	rpl::lifetime _documentLifetime;
	QString _projectPath;
	bool _finished = false;
	bool _panelsHidden = false;
	int _tab = 0;
	QPoint _cursor;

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
	ColorDock *_color = nullptr;
	Timeline *_timeline = nullptr;
	int _styleOf = 0; // the text layer the options show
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
, _args(std::move(args)) {
	setAttribute(Qt::WA_DeleteOnClose);
	setAcceptDrops(true);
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
		{ u"Crop"_q, [=] { openCropDialog(); } },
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
		{ u"Cut BG"_q, [=] { applyFilter(Filter::RemoveBg); } },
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
	_done = Ui::CreateChild<TextButton>(
		this,
		_args.done ? u"Done"_q : u"Save…"_q,
		bool(_args.done));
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
	_timeline = Ui::CreateChild<Timeline>(
		this,
		[=] { return _document.get(); },
		[=] { exportAnimation(); });
	_timeline->hide();
	_options->setStyleCallback([=] { applyStyle(); });
	_options->setTransformCallback([=](TransformAction action) {
		_canvas->transformAction(action);
	});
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
	const auto document = [=] { return _document.get(); };
	_layers = Ui::CreateChild<LayersDock>(this, document);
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
	const auto ask = !loaded;
	if (!loaded) {
		loaded = std::make_unique<Document>(_args.newSize, QColor(255, 255, 255));
		loaded->markSaved();
	}
	setDocument(std::move(loaded));
	selectTool(_settings.tool);
	applyWorkspace(0);

	const auto screen = Core::App().activePrimaryWindow()
		? Core::App().activePrimaryWindow()->widget()->screen()
		: QGuiApplication::primaryScreen();
	const auto available = screen
		? screen->availableGeometry()
		: QRect(0, 0, 1280, 800);
	const auto size = QSize(
		std::min(Px(1360), available.width() - Px(40)),
		std::min(Px(860), available.height() - Px(40)));
	setGeometry(QRect(
		available.center() - QPoint(size.width() / 2, size.height() / 2),
		size));
	show();
	activateWindow();
	_canvas->setFocus();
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

void Window::setDocument(std::unique_ptr<Document> document) {
	_documentLifetime.destroy();
	_canvas->setDocument(nullptr);
	_document = std::move(document);
	_canvas->setDocument(_document.get());
	_document->layersChanged() | rpl::on_next([=] {
		refreshPanels();
		syncStyle();
	}, _documentLifetime);
	refreshPanels();
	updateTitle();
	layout();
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
		spec.width = _settings.shapeWidth;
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
		_settings.shapeWidth = spec.width;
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
	if (!_document) return;
	const auto layer = _document->active();
	if (!layer || layer->locked) return;
	const auto pixels = _document->activePixels();
	if (!pixels || pixels->isNull()) return;

	QDialog dlg(this);
	dlg.setWindowTitle(u"Layer Styles (fx) — xogram Canvas"_q);
	dlg.setStyleSheet(DialogStyle());
	auto *lay = new QVBoxLayout(&dlg);
	lay->setSpacing(8);

	auto *modeBox = new QComboBox(&dlg);
	modeBox->addItems({ u"Drop Shadow"_q, u"Outer Glow"_q, u"Outline / Stroke"_q });
	lay->addWidget(modeBox);

	auto *radSpin = new QSpinBox(&dlg); radSpin->setRange(1, 60); radSpin->setValue(12); radSpin->setSuffix(u" px"_q);
	auto *oxSpin = new QSpinBox(&dlg); oxSpin->setRange(-80, 80); oxSpin->setValue(6); oxSpin->setSuffix(u" px"_q);
	auto *oySpin = new QSpinBox(&dlg); oySpin->setRange(-80, 80); oySpin->setValue(8); oySpin->setSuffix(u" px"_q);
	auto *grid = new QGridLayout();
	grid->addWidget(new QLabel(u"Size / Radius"_q, &dlg), 0, 0); grid->addWidget(radSpin, 0, 1);
	grid->addWidget(new QLabel(u"Offset X"_q, &dlg), 1, 0); grid->addWidget(oxSpin, 1, 1);
	grid->addWidget(new QLabel(u"Offset Y"_q, &dlg), 2, 0); grid->addWidget(oySpin, 2, 1);
	lay->addLayout(grid);

	auto *hint = new QLabel(u"Uses active Primary Color for Glow & Stroke; dark shadow for Drop Shadow."_q, &dlg);
	hint->setWordWrap(true);
	lay->addWidget(hint);

	auto *btns = new QHBoxLayout();
	btns->addStretch(1);
	auto *cancel = new QPushButton(u"Cancel"_q, &dlg);
	auto *ok = new QPushButton(u"Apply Layer Style"_q, &dlg); ok->setObjectName(u"accent"_q); ok->setDefault(true);
	btns->addWidget(cancel); btns->addWidget(ok);
	lay->addLayout(btns);
	QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
	QObject::connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
	if (dlg.exec() != QDialog::Accepted) return;

	const QImage before = *pixels;
	const int mode = modeBox->currentIndex();
	const int rad = radSpin->value();
	const int ox = (mode == 0) ? oxSpin->value() : 0;
	const int oy = (mode == 0) ? oySpin->value() : 0;
	const QColor col = (mode == 0) ? QColor(0, 0, 0, 165) : _settings.primary;

	// Build tinted silhouette & dilate/soft-blur cleanly in-process
	QImage matte(before.size(), QImage::Format_ARGB32_Premultiplied);
	matte.fill(Qt::transparent);
	{
		QPainter mp(&matte);
		mp.drawImage(0, 0, before);
		mp.setCompositionMode(QPainter::CompositionMode_SourceIn);
		mp.fillRect(matte.rect(), col);
	}
	QImage effect(before.size(), QImage::Format_ARGB32_Premultiplied);
	effect.fill(Qt::transparent);
	{
		QPainter ep(&effect);
		if (mode == 2) {
			// Crisp Outline / Stroke around alpha contour
			const int steps = 16;
			for (int i = 0; i < steps; ++i) {
				const double ang = i * (6.28318530718 / steps);
				ep.drawImage(int(std::round(std::cos(ang) * rad)), int(std::round(std::sin(ang) * rad)), matte);
			}
		} else {
			// Soft multi-pass shadow / glow
			const int rings = std::max(4, rad / 2);
			ep.setOpacity(1.0 / (rings * 1.35));
			for (int r = 1; r <= rings; ++r) {
				const double dist = (double(r) / rings) * rad;
				for (int a = 0; a < 8; ++a) {
					const double ang = a * (6.28318530718 / 8.0);
					ep.drawImage(ox + int(std::round(std::cos(ang) * dist)), oy + int(std::round(std::sin(ang) * dist)), matte);
				}
			}
		}
		ep.setOpacity(1.0);
		ep.drawImage(0, 0, before);
	}
	*pixels = std::move(effect);
	_document->pushPixels(_document->activeTarget(), before.rect(), before, u"Layer style"_q);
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

void Window::layout() {
	const auto menu = Px(36);
	const auto options = Px(40);
	const auto docTab = Px(30);
	const auto status = Px(26);
	const auto tools = _panelsHidden ? 0 : Px(50);
	const auto dock = _panelsHidden ? 0 : Px(316);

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
	const auto centerW = std::max(0, width() - tools - dock);
	auto actX = tools + centerW - Px(6);
	for (int i = int(_docActions.size()) - 1; i >= 0; --i) {
		auto *btn = _docActions[i];
		btn->resize(btn->naturalWidth() - Px(6), Px(24));
		actX -= btn->width();
		btn->moveToLeft(actX, top + (docTab - btn->height()) / 2);
		btn->setVisible(centerW > Px(260));
		actX -= Px(3);
	}
	const auto ruler = (_showRulers && !_panelsHidden) ? Px(18) : 0;
	_canvas->setGeometry(
		tools + ruler,
		top + docTab + ruler,
		std::max(0, centerW - ruler),
		std::max(0, bottom - top - docTab - ruler - strip));
	_timeline->setGeometry(tools, bottom - strip, centerW, strip);
	_timeline->setVisible(animation);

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
	const auto tools = _panelsHidden ? 0 : Px(50);
	const auto dock = _panelsHidden ? 0 : Px(316);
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

	// Document Tab Strip above Canvas (PhotoCraft / EffectCraft style)
	const auto centerW = std::max(0, width() - tools - dock);
	p.fillRect(tools, top, centerW, docTab, QColor(0x19, 0x19, 0x1c));
	p.fillRect(tools, top + docTab - 1, centerW, 1, theme.border);
	if (_document && centerW > Px(120)) {
		const auto docName = _args.title.isEmpty() ? u"Untitled"_q : _args.title;
		const auto tabLabel = u"%1%2  @ %3%  (RGBA/8)"_q
			.arg(docName)
			.arg(_document->modified() ? u" •"_q : QString())
			.arg(int(std::round(_canvas->zoom() * 100)));
		const auto tabW = std::min(centerW - Px(180), st::semiboldFont->width(tabLabel) + Px(28));
		if (tabW > Px(80)) {
			const auto tabRect = QRect(tools + Px(4), top + Px(2), tabW, docTab - Px(2));
			p.fillRect(tabRect, theme.panel);
			p.fillRect(tabRect.left(), tabRect.top(), tabRect.width(), 2, theme.accent);
			p.setFont(st::semiboldFont->f);
			p.setPen(theme.fg);
			p.drawText(tabRect.adjusted(Px(10), 0, -Px(8), 0), Qt::AlignVCenter | Qt::AlignLeft, tabLabel);
		}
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
	const auto document = _document.get();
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
			add(u"Done"_q, u"Ctrl+Enter"_q, [=] { finish(); });
		}
		_menu->addSeparator();
		add(u"Close"_q, u"Ctrl+W"_q, [=] { close(); });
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
		add(u"Sticker magic: remove background"_q, QString(), [=] { applyFilter(Filter::RemoveBg); });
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
	const auto chosen = AskNewCanvas(this, _document->size(), _settings.secondary);
	if (!chosen) {
		return;
	}
	const auto apply = [=] {
		auto document = std::make_unique<Document>(chosen->size, chosen->background);
		document->markSaved();
		_projectPath = QString();
		setDocument(std::move(document));
	};
	if (_document->modified() && !_args.done) {
		saveProject(apply);
	} else {
		apply();
	}
}

void Window::openFile() {
	FileDialog::GetOpenPath(
		this,
		u"Open a picture"_q,
		u"Pictures and projects (*.ora *.kra *.psd *.png *.jpg *.jpeg *.webp *.bmp *.gif);;All files (*)"_q,
		crl::guard(this, [=](FileDialog::OpenResult &&result) {
			if (result.paths.isEmpty()) {
				return;
			}
			const auto path = result.paths.front();
			auto document = std::unique_ptr<Document>();
			auto error = QString();
			auto nextProjectPath = QString();
			if (path.endsWith(u".ora"_q, Qt::CaseInsensitive)) {
				document = Document::LoadOra(path);
				nextProjectPath = path;
			} else if (IsImportable(path)) {
				document = Document::Import(path, &error);
			} else {
				auto image = QImage(path);
				if (!image.isNull()) {
					document = std::make_unique<Document>(image);
					document->markSaved();
				}
			}
			if (!document) {
				QMessageBox::warning(
					this,
					u"xogram Studio"_q,
					error.isEmpty() ? u"Could not open the file."_q : error);
				return;
			}
			_projectPath = nextProjectPath;
			_args.title = QFileInfo(path).completeBaseName();
			setDocument(std::move(document));
		}));
}

void Window::saveProject(Fn<void()> after) {
	const auto save = [=](const QString &path) {
		if (_document->saveOra(path)) {
			_projectPath = path;
			_document->markSaved();
			updateTitle();
			if (after) {
				after();
			}
		} else {
			QMessageBox::warning(this, u"xogram Studio"_q, u"Could not save the project."_q);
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
		if (scaled.width() > docSz.width() || scaled.height() > docSz.height()) {
			scaled = scaled.scaled(docSz, Qt::KeepAspectRatio, Qt::SmoothTransformation);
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
		bool handled = false;
		for (const QUrl &url : mime->urls()) {
			if (!url.isLocalFile()) continue;
			const QString path = url.toLocalFile();
			if (path.endsWith(u".ora"_q, Qt::CaseInsensitive)) {
				if (auto doc = Document::LoadOra(path)) {
					_projectPath = path;
					setDocument(std::move(doc));
					handled = true;
				}
			} else if (IsImportable(path)) {
				QString err;
				if (auto doc = Document::Import(path, &err)) {
					_projectPath.clear();
					setDocument(std::move(doc));
					handled = true;
				}
			} else {
				QImage img(path);
				if (!img.isNull()) {
					addImageAsLayer(img, QFileInfo(path).completeBaseName());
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
							u"xogram Studio"_q,
							u"Could not export the animation."_q);
					}
				});
			});
		}));
}

void Window::finish() {
	if (!_args.done || _finished) {
		return;
	}
	_finished = true;
	_args.done(_document->flatten(), *_document);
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
	_canvas->setDocument(_document.get());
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
	_canvas->setDocument(_document.get());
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
	_canvas->setDocument(_document.get());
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
	_canvas->setDocument(_document.get());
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
		case Qt::Key_G: return tool(Tool::Fill);
		case Qt::Key_I: return tool(Tool::Picker);
		case Qt::Key_V: return tool(Tool::Move);
		case Qt::Key_M: return tool(Tool::SelectRect);
		case Qt::Key_L: return tool(Tool::SelectLasso);
		case Qt::Key_W: return tool(Tool::Wand);
		case Qt::Key_Return:
		case Qt::Key_Enter:
			if (_canvas->transforming()) {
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
		case Qt::Key_W: close(); return true;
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
	if (!_document || !_document->modified() || _finished) {
		e->accept();
		return;
	}
	auto box = QMessageBox(this);
	box.setStyleSheet(DialogStyle());
	box.setWindowTitle(u"xogram Studio"_q);
	box.setText(_args.done
		? u"Keep the changes of the picture?"_q
		: u"Save the project before closing?"_q);
	const auto keep = box.addButton(
		_args.done ? u"Done"_q : u"Save…"_q,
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
	new Window(std::move(args));
}

} // namespace Xogram::Studio
