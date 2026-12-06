// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/voicemod/voicemod_studio.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "core/application.h"
#include "data/data_thread.h"
#include "main/main_session.h"
#include "media/audio/media_audio.h"
#include "media/audio/media_audio_track.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/layers/show.h"
#include "window/window_controller.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"
#include "xogram/appearance/appearance_settings.h"
#include "xogram/voicemod/voicemod_engine.h"
#include "styles/style_boxes.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QScreen>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QInputDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSlider>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <cmath>

namespace Xogram::VoiceMod {
namespace {

[[nodiscard]] QString StudioStyleSheet() {
	const auto &cfg = Xogram::Appearance::Current();
	const QColor acc = cfg.palette.enabled ? cfg.palette.accent : QColor(0x3a, 0x8d, 0xff);
	const QColor bg = cfg.palette.enabled ? cfg.palette.windowBg : QColor(0x16, 0x18, 0x20);
	const QColor panel = cfg.palette.enabled ? cfg.palette.popupBg : QColor(0x1e, 0x21, 0x2c);
	const QColor fg = cfg.palette.enabled ? cfg.palette.primaryText : QColor(0xee, 0xf2, 0xfb);
	const QColor sub = cfg.palette.enabled ? cfg.palette.secondaryText : QColor(0x94, 0x9e, 0xb4);
	const QColor border = cfg.palette.enabled ? cfg.palette.divider : QColor(0x2d, 0x33, 0x45);

	return QString::fromLatin1(R"(
		QWidget { background: %1; color: %3; font-size: 12px; }
		QFrame#Card { background: %2; border: 1px solid %5; border-radius: 12px; }
		QLabel#Title { color: %4; font-size: 10px; font-weight: 700; letter-spacing: 0.7px; background: transparent; }
		QLabel#Muted { color: %4; font-size: 11px; background: transparent; }
		QTabWidget::pane { border: none; background: transparent; }
		QTabBar::tab { background: %2; color: %4; padding: 8px 18px; border-radius: 8px; margin-right: 6px; font-weight: 600; }
		QTabBar::tab:selected { background: %6; color: #ffffff; }
		QListWidget { background: %1; border: 1px solid %5; border-radius: 8px; padding: 4px; outline: none; }
		QListWidget::item { padding: 7px 10px; border-radius: 6px; margin-bottom: 2px; }
		QListWidget::item:selected { background: %6; color: #ffffff; font-weight: 600; }
		QListWidget::item:hover:!selected { background: %2; }
		QPushButton { background: %2; border: 1px solid %5; border-radius: 7px; padding: 6px 12px; color: %3; font-weight: 600; }
		QPushButton:hover { border-color: %6; }
		QPushButton#AccentBtn { background: %6; border-color: %6; color: #ffffff; }
		QPushButton#AccentBtn:hover { background: %7; }
		QComboBox, QDoubleSpinBox { background: %1; border: 1px solid %5; border-radius: 6px; padding: 4px 8px; color: %3; }
		QCheckBox { background: transparent; spacing: 7px; font-weight: 600; }
		QSlider::groove:horizontal { height: 5px; background: %5; border-radius: 3px; }
		QSlider::handle:horizontal { width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; background: %6; }
		QScrollArea { border: none; background: transparent; }
	)")
		.arg(bg.name())
		.arg(panel.name())
		.arg(fg.name())
		.arg(sub.name())
		.arg(border.name())
		.arg(acc.name())
		.arg(acc.lighter(115).name());
}

void SharePresetFileToFriend(const QString &filePath, const QString &toastOk) {
	const auto window = Core::App().activePrimaryWindow();
	const auto controller = window ? window->sessionController() : nullptr;
	if (!controller || filePath.isEmpty() || !QFileInfo::exists(filePath)) return;
	window->widget()->activateWindow();
	const auto weak = base::make_weak(controller);
	::Window::ShowChooseRecipientBox(controller, [=](not_null<Data::Thread*> thread) {
		const auto strong = weak.get();
		if (!strong) return false;
		const auto session = &thread->session();
		auto list = Storage::PrepareMediaList(
			QStringList{ filePath },
			st::sendMediaPreviewSize,
			session->premium());
		if (list.error != Ui::PreparedList::Error::None || list.files.empty()) {
			strong->showToast(u"Could not prepare preset file."_q);
			return true;
		}
		session->api().sendFiles(
			std::move(list),
			SendMediaType::File,
			nullptr,
			Api::SendAction(thread, Api::SendOptions()));
		strong->showToast(toastOk);
		return true;
	});
}

// Live animated circular preview widget for Round Video FX & TikTok-style Masks
class RoundMaskPreviewWidget final : public QWidget {
public:
	explicit RoundMaskPreviewWidget(QWidget *parent) : QWidget(parent) {
		setFixedSize(276, 276);
		_basePortrait = DemoPortraitImage(260);
		_timer.setInterval(33); // ~30 FPS live animated mask preview
		connect(&_timer, &QTimer::timeout, this, [=] {
			if (isVisible()) {
				++_frameIdx;
				update();
			}
		});
		_timer.start();
	}

	void reloadPortrait() {
		_basePortrait = DemoPortraitImage(260);
		update();
	}

	void setPreviewPreset(const RoundMaskPreset &p) {
		_preset = p;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		QImage frame = _basePortrait.copy();
		ApplyRoundFx(frame, _frameIdx, _preset);

		const QRectF circle(8, 8, width() - 16, height() - 16);
		QPainterPath clip;
		clip.addEllipse(circle);
		p.save();
		p.setClipPath(clip);
		p.drawImage(circle, frame);
		p.restore();

		// Telegram-style subtle round video outer ring
		const auto &cfg = Xogram::Appearance::Current();
		const QColor acc = cfg.palette.enabled ? cfg.palette.accent : QColor(0x3a, 0x8d, 0xff);
		p.setPen(QPen(QColor(acc.red(), acc.green(), acc.blue(), 190), 2.5));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(circle);
	}

private:
	QImage _basePortrait;
	RoundMaskPreset _preset;
	QTimer _timer;
	int _frameIdx = 0;
};

class VoiceModStudioWindow final : public QWidget {
public:
	explicit VoiceModStudioWindow(int initialTab)
	: QWidget(nullptr) {
		Init();
		setAttribute(Qt::WA_DeleteOnClose);
		setWindowTitle(u"xogram VoiceMod & Round Masks Studio"_q);
		setMinimumSize(940, 660);
		setStyleSheet(StudioStyleSheet());
		if (const auto main = Core::App().activePrimaryWindow()) {
			setWindowIcon(main->widget()->windowIcon());
		}

		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(14, 12, 14, 12);
		root->setSpacing(10);

		// Header
		auto *hdr = new QHBoxLayout();
		auto *title = new QLabel(u"🎙  xogram VoiceMod & Round Video Masks Studio"_q, this);
		title->setStyleSheet(u"font-size: 16px; font-weight: 700; background: transparent;"_q);
		hdr->addWidget(title);
		hdr->addStretch(1);
		auto *hint = new QLabel(u"100% offline in-process DSP & real-time camera masks"_q, this);
		hint->setObjectName(u"Muted"_q);
		hdr->addWidget(hint);
		root->addLayout(hdr);

		_tabs = new QTabWidget(this);
		_tabs->addTab(buildVoiceTab(), u"🎙 VoiceMod (Voice Messages)"_q);
		_tabs->addTab(buildMasksTab(), u"🎭 Round Video FX & Masks"_q);
		_tabs->setCurrentIndex(std::clamp(initialTab, 0, 1));
		root->addWidget(_tabs, 1);

		syncVoiceUi();
		syncMaskUi();

		const auto screen = Core::App().activePrimaryWindow()
			? Core::App().activePrimaryWindow()->widget()->screen()
			: QGuiApplication::primaryScreen();
		const auto avail = screen ? screen->availableGeometry() : QRect(0, 0, 1366, 860);
		const QSize sz(std::min(1040, avail.width() - 60), std::min(720, avail.height() - 60));
		setGeometry(QRect(avail.center() - QPoint(sz.width() / 2, sz.height() / 2), sz));
		show();
		activateWindow();
	}

	~VoiceModStudioWindow() override {
		_previewTrack.reset();
	}

private:
	QWidget *buildVoiceTab() {
		auto *page = new QWidget(this);
		auto *lay = new QHBoxLayout(page);
		lay->setContentsMargins(0, 8, 0, 0);
		lay->setSpacing(12);

		// LEFT: Preset Library + Built-in Demo Sample Preview
		auto *leftCard = new QFrame(page);
		leftCard->setObjectName(u"Card"_q);
		leftCard->setFixedWidth(310);
		auto *ll = new QVBoxLayout(leftCard);
		ll->setContentsMargins(12, 12, 12, 12);
		ll->setSpacing(8);

		_voiceEnableCheck = new QCheckBox(u"Enable VoiceMod on outgoing voice"_q, leftCard);
		connect(_voiceEnableCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (!_updating) { Current().voiceEnabled = on; Save(); }
		});
		ll->addWidget(_voiceEnableCheck);

		auto *libTitle = new QLabel(u"PRESET LIBRARY (BUILT-IN + CUSTOM)"_q, leftCard);
		libTitle->setObjectName(u"Title"_q);
		ll->addWidget(libTitle);

		_voiceList = new QListWidget(leftCard);
		connect(_voiceList, &QListWidget::currentRowChanged, this, [=](int row) {
			if (_updating || row < 0 || row >= int(_voiceIds.size())) return;
			SelectVoicePreset(_voiceIds[row]);
			syncVoiceUi();
		});
		ll->addWidget(_voiceList, 1);

		auto *audRow = new QHBoxLayout();
		auto *playBtn = new QPushButton(u"▶ Preview Voice"_q, leftCard);
		playBtn->setObjectName(u"AccentBtn"_q);
		connect(playBtn, &QPushButton::clicked, this, [=] { previewVoice(Current().activeVoice); });
		auto *stopBtn = new QPushButton(u"■ Stop"_q, leftCard);
		connect(stopBtn, &QPushButton::clicked, this, [=] { _previewTrack.reset(); });
		audRow->addWidget(playBtn, 1);
		audRow->addWidget(stopBtn);
		ll->addLayout(audRow);

		auto *sampleRow = new QHBoxLayout();
		auto *loadSample = new QPushButton(u"Load Sample Audio…"_q, leftCard);
		connect(loadSample, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getOpenFileName(this, u"Pick Voice Preview Sample"_q, QString(),
				u"Audio (*.ogg *.wav *.mp3 *.m4a *.opus);;All Files (*)"_q);
			if (!f.isEmpty()) {
				Current().customSamplePath = f;
				Save();
				_sampleLbl->setText(u"Sample: "_q + QFileInfo(f).fileName());
			}
		});
		auto *resetSample = new QPushButton(u"Built-in"_q, leftCard);
		connect(resetSample, &QPushButton::clicked, this, [=] {
			Current().customSamplePath.clear();
			Save();
			_sampleLbl->setText(u"Sample: Built-in vocal demo"_q);
		});
		sampleRow->addWidget(loadSample, 1);
		sampleRow->addWidget(resetSample);
		ll->addLayout(sampleRow);

		_sampleLbl = new QLabel(leftCard);
		_sampleLbl->setObjectName(u"Muted"_q);
		ll->addWidget(_sampleLbl);

		lay->addWidget(leftCard);

		// RIGHT: Custom DSP Preset Builder + Share (.xgvoice)
		auto *rightCard = new QFrame(page);
		rightCard->setObjectName(u"Card"_q);
		auto *rl = new QVBoxLayout(rightCard);
		rl->setContentsMargins(14, 12, 14, 12);
		rl->setSpacing(8);

		auto *dspHdr = new QLabel(u"MODULAR VOICE DSP BUILDER (REAL-TIME TUNING)"_q, rightCard);
		dspHdr->setObjectName(u"Title"_q);
		rl->addWidget(dspHdr);

		auto *sc = new QScrollArea(rightCard);
		sc->setWidgetResizable(true);
		auto *scBody = new QWidget();
		auto *grid = new QGridLayout(scBody);
		grid->setHorizontalSpacing(10);
		grid->setVerticalSpacing(8);

		auto addSlider = [&](int row, const QString &name, int lo, int hi, QLabel *&valLbl, Fn<QString(int)> fmt, Fn<void(int)> onVal) {
			grid->addWidget(new QLabel(name, scBody), row, 0);
			auto *sl = new QSlider(Qt::Horizontal, scBody);
			sl->setRange(lo, hi);
			valLbl = new QLabel(scBody);
			valLbl->setFixedWidth(64);
			valLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
			connect(sl, &QSlider::valueChanged, this, [=](int v) {
				valLbl->setText(fmt(v));
				if (!_updating) {
					onVal(v);
					Save();
				}
			});
			grid->addWidget(sl, row, 1);
			grid->addWidget(valLbl, row, 2);
			return sl;
		};

		_slPitch = addSlider(0, u"Pitch Shift"_q, -120, 120, _lblPitch,
			[](int v) { return u"%1 st"_q.arg(v / 10.0, 0, 'f', 1); },
			[](int v) { Current().activeVoice.pitchSemitones = v / 10.0; });
		_slFormant = addSlider(1, u"Formant / Timbre"_q, -100, 100, _lblFormant,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeVoice.formantShift = v; });
		_slRingMod = addSlider(2, u"Robot RingMod"_q, 0, 300, _lblRingMod,
			[](int v) { return v == 0 ? u"Off"_q : u"%1 Hz"_q.arg(v); },
			[](int v) { Current().activeVoice.ringModHz = v; });
		_slRadio = addSlider(3, u"Radio / Walkie"_q, 0, 100, _lblRadio,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeVoice.radioBandpass = v; });
		_slDrive = addSlider(4, u"Drive / Megaphone"_q, 0, 100, _lblDrive,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeVoice.driveDistortion = v; });
		_slReverb = addSlider(5, u"Cathedral Reverb"_q, 0, 100, _lblReverb,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeVoice.reverbMix = v; });
		_slEcho = addSlider(6, u"Echo Delay"_q, 0, 450, _lblEcho,
			[](int v) { return v == 0 ? u"Off"_q : u"%1 ms"_q.arg(v); },
			[](int v) { Current().activeVoice.echoDelayMs = v; });
		_slEchoFb = addSlider(7, u"Echo Feedback"_q, 0, 75, _lblEchoFb,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeVoice.echoFeedback = v; });
		_slBass = addSlider(8, u"Bass Boost"_q, 0, 100, _lblBass,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeVoice.bassBoost = v; });
		_slBitcrush = addSlider(9, u"8-Bit Bitcrusher"_q, 0, 12, _lblBitcrush,
			[](int v) { return v < 3 ? u"Off"_q : u"%1-bit"_q.arg(v); },
			[](int v) { Current().activeVoice.bitcrushBits = (v < 3 ? 0 : v); });
		_slVibrato = addSlider(10, u"Vibrato / Tremolo"_q, 0, 100, _lblVibrato,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeVoice.vibratoDepth = v; });

		_chk8D = new QCheckBox(u"8D Spatial Panning Sweep"_q, scBody);
		connect(_chk8D, &QCheckBox::toggled, this, [=](bool on) {
			if (!_updating) { Current().activeVoice.spatial8D = on; Save(); }
		});
		grid->addWidget(_chk8D, 11, 0, 1, 3);
		grid->setRowStretch(12, 1);
		sc->setWidget(scBody);
		rl->addWidget(sc, 1);

		// Bottom Preset Actions + Share (.xgvoice)
		auto *act1 = new QHBoxLayout();
		auto *saveP = new QPushButton(u"💾 Save Custom Preset"_q, rightCard);
		connect(saveP, &QPushButton::clicked, this, [=] {
			bool ok = false;
			const auto name = QInputDialog::getText(this, u"Save Voice Preset"_q, u"Preset name:"_q, QLineEdit::Normal, u"My Voice"_q, &ok);
			if (!ok || name.trimmed().isEmpty()) return;
			auto p = Current().activeVoice;
			p.id.clear();
			p.name = name.trimmed();
			p.category = u"Custom"_q;
			SaveCustomVoicePreset(p);
			syncVoiceUi();
		});
		auto *delP = new QPushButton(u"🗑 Delete"_q, rightCard);
		connect(delP, &QPushButton::clicked, this, [=] {
			if (!Current().activeVoice.builtIn && !Current().activeVoice.id.isEmpty()) {
				DeleteCustomVoicePreset(Current().activeVoice.id);
				syncVoiceUi();
			}
		});
		act1->addWidget(saveP, 1);
		act1->addWidget(delP);
		rl->addLayout(act1);

		auto *act2 = new QHBoxLayout();
		auto *expBtn = new QPushButton(u"Export .xgvoice"_q, rightCard);
		connect(expBtn, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getSaveFileName(this, u"Export Voice Preset"_q, u"voice-preset.xgvoice"_q, u"xogram Voice (*.xgvoice)"_q);
			if (!f.isEmpty()) (void)ExportVoicePresetFile(Current().activeVoice, f);
		});
		auto *impBtn = new QPushButton(u"Import .xgvoice"_q, rightCard);
		connect(impBtn, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getOpenFileName(this, u"Import Voice Preset"_q, QString(), u"xogram Voice (*.xgvoice);;All (*)"_q);
			if (!f.isEmpty()) {
				QString err;
				if (ImportVoicePresetFile(f, nullptr, &err)) syncVoiceUi();
				else QMessageBox::warning(this, u"Import Failed"_q, err);
			}
		});
		auto *shareBtn = new QPushButton(u"✈ Share to Friend"_q, rightCard);
		shareBtn->setObjectName(u"AccentBtn"_q);
		connect(shareBtn, &QPushButton::clicked, this, [=] {
			const auto tmp = QDir::temp().filePath(u"%1.xgvoice"_q.arg(Current().activeVoice.name.simplified().replace(' ', '_')));
			if (ExportVoicePresetFile(Current().activeVoice, tmp)) {
				SharePresetFileToFriend(tmp, u"Voice preset (.xgvoice) sent!"_q);
			}
		});
		act2->addWidget(expBtn);
		act2->addWidget(impBtn);
		act2->addWidget(shareBtn, 1);
		rl->addLayout(act2);

		lay->addWidget(rightCard, 1);
		return page;
	}

	QWidget *buildMasksTab() {
		auto *page = new QWidget(this);
		auto *lay = new QHBoxLayout(page);
		lay->setContentsMargins(0, 8, 0, 0);
		lay->setSpacing(12);

		// LEFT: Live Animated Round Monitor + Preset Gallery
		auto *leftCard = new QFrame(page);
		leftCard->setObjectName(u"Card"_q);
		leftCard->setFixedWidth(320);
		auto *ll = new QVBoxLayout(leftCard);
		ll->setContentsMargins(12, 12, 12, 12);
		ll->setSpacing(8);

		_roundEnableCheck = new QCheckBox(u"Enable FX & Masks on round videos"_q, leftCard);
		connect(_roundEnableCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (!_updating) { Current().roundEnabled = on; Save(); }
		});
		ll->addWidget(_roundEnableCheck);

		auto *prevWrap = new QHBoxLayout();
		prevWrap->addStretch(1);
		_maskPreview = new RoundMaskPreviewWidget(leftCard);
		prevWrap->addWidget(_maskPreview);
		prevWrap->addStretch(1);
		ll->addLayout(prevWrap);

		auto *photoRow = new QHBoxLayout();
		auto *loadPh = new QPushButton(u"Load Preview Photo…"_q, leftCard);
		connect(loadPh, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getOpenFileName(this, u"Pick Preview Portrait"_q, QString(), u"Images (*.png *.jpg *.jpeg *.webp)"_q);
			if (!f.isEmpty()) {
				Current().customPreviewPhotoPath = f;
				Save();
				_maskPreview->reloadPortrait();
			}
		});
		auto *resetPh = new QPushButton(u"Demo"_q, leftCard);
		connect(resetPh, &QPushButton::clicked, this, [=] {
			Current().customPreviewPhotoPath.clear();
			Save();
			_maskPreview->reloadPortrait();
		});
		photoRow->addWidget(loadPh, 1);
		photoRow->addWidget(resetPh);
		ll->addLayout(photoRow);

		_maskList = new QListWidget(leftCard);
		connect(_maskList, &QListWidget::currentRowChanged, this, [=](int row) {
			if (_updating || row < 0 || row >= int(_maskIds.size())) return;
			SelectMaskPreset(_maskIds[row]);
			syncMaskUi();
		});
		ll->addWidget(_maskList, 1);

		lay->addWidget(leftCard);

		// RIGHT: Mask Builder + Custom PNG + Share (.xgmask)
		auto *rightCard = new QFrame(page);
		rightCard->setObjectName(u"Card"_q);
		auto *rl = new QVBoxLayout(rightCard);
		rl->setContentsMargins(14, 12, 14, 12);
		rl->setSpacing(8);

		auto *hdr = new QLabel(u"ROUND VIDEO FILTER & AR MASK BUILDER (.xgmask)"_q, rightCard);
		hdr->setObjectName(u"Title"_q);
		rl->addWidget(hdr);

		auto *grid = new QGridLayout();
		grid->setHorizontalSpacing(10);
		grid->setVerticalSpacing(8);

		grid->addWidget(new QLabel(u"Video Filter"_q, rightCard), 0, 0);
		_filterCombo = new QComboBox(rightCard);
		_filterCombo->addItems({
			u"None"_q, u"Cyberpunk Neon"_q, u"VHS Retro"_q, u"Thermal Vision"_q,
			u"Anime Glow"_q, u"Pixel 8-Bit"_q, u"Glitch RGB Split"_q, u"B&W Noir"_q,
			u"Vintage Warm"_q, u"Dreamy Bokeh"_q, u"Comic Halftone"_q, u"Matrix Green"_q,
		});
		connect(_filterCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (!_updating) {
				Current().activeMask.filter = RoundFilterKind(idx);
				Save();
				_maskPreview->setPreviewPreset(Current().activeMask);
			}
		});
		grid->addWidget(_filterCombo, 0, 1, 1, 2);

		grid->addWidget(new QLabel(u"AR Mask Overlay"_q, rightCard), 1, 0);
		_overlayCombo = new QComboBox(rightCard);
		_overlayCombo->addItems({
			u"None"_q, u"Cat Ears (Neko)"_q, u"Cyberpunk Visor"_q, u"Deal With It Glasses"_q,
			u"Golden Crown"_q, u"Angel Halo"_q, u"Devil Horns"_q, u"Neon LIVE Frame"_q,
			u"Heart Aura Particles"_q, u"Anime Blush + Stars"_q, u"Custom PNG / WebP Mask…"_q,
		});
		connect(_overlayCombo, &QComboBox::currentIndexChanged, this, [=](int idx) {
			if (!_updating) {
				Current().activeMask.overlay = RoundMaskOverlay(idx);
				Save();
				_maskPreview->setPreviewPreset(Current().activeMask);
			}
		});
		grid->addWidget(_overlayCombo, 1, 1, 1, 2);

		auto *pickPngBtn = new QPushButton(u"🖼 Load Custom PNG / WebP Mask Image…"_q, rightCard);
		connect(pickPngBtn, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getOpenFileName(this, u"Load Custom AR Mask (Transparent PNG/WebP)"_q, QString(),
				u"Images (*.png *.webp *.gif *.jpg);;All (*)"_q);
			if (!f.isEmpty()) {
				QImage img(f);
				if (!img.isNull()) {
					auto &m = Current().activeMask;
					m.overlay = RoundMaskOverlay::CustomImage;
					m.customImagePath = f;
					m.cachedImage = img.convertToFormat(QImage::Format_RGBA8888);
					Save();
					syncMaskUi();
				}
			}
		});
		grid->addWidget(pickPngBtn, 2, 0, 1, 3);

		auto addMSlider = [&](int row, const QString &name, int lo, int hi, QLabel *&lbl, Fn<QString(int)> fmt, Fn<void(int)> cb) {
			grid->addWidget(new QLabel(name, rightCard), row, 0);
			auto *sl = new QSlider(Qt::Horizontal, rightCard);
			sl->setRange(lo, hi);
			lbl = new QLabel(rightCard);
			lbl->setFixedWidth(56);
			lbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
			connect(sl, &QSlider::valueChanged, this, [=](int v) {
				lbl->setText(fmt(v));
				if (!_updating) {
					cb(v);
					Save();
					_maskPreview->setPreviewPreset(Current().activeMask);
				}
			});
			grid->addWidget(sl, row, 1);
			grid->addWidget(lbl, row, 2);
			return sl;
		};

		_slFiltInt = addMSlider(3, u"Filter Intensity"_q, 0, 100, _lblFiltInt,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeMask.filterIntensity = v; });
		_slMaskScale = addMSlider(4, u"Mask Scale"_q, 25, 220, _lblMaskScale,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeMask.scalePct = double(v); });
		_slMaskOffX = addMSlider(5, u"Mask Pos X"_q, -60, 60, _lblMaskOffX,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeMask.offsetX = double(v); });
		_slMaskOffY = addMSlider(6, u"Mask Pos Y"_q, -60, 60, _lblMaskOffY,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeMask.offsetY = double(v); });
		_slMaskRot = addMSlider(7, u"Mask Rotation"_q, -45, 45, _lblMaskRot,
			[](int v) { return u"%1°"_q.arg(v); },
			[](int v) { Current().activeMask.rotateDeg = double(v); });
		_slMaskOp = addMSlider(8, u"Mask Opacity"_q, 10, 100, _lblMaskOp,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeMask.opacityPct = v; });

		_trackFaceCheck = new QCheckBox(u"Auto Face Tracking (mask follows head smoothly)"_q, rightCard);
		connect(_trackFaceCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (!_updating) {
				Current().activeMask.trackFace = on;
				Save();
				_maskPreview->setPreviewPreset(Current().activeMask);
			}
		});
		grid->addWidget(_trackFaceCheck, 9, 0, 1, 3);
		rl->addLayout(grid);
		rl->addStretch(1);

		auto *mAct1 = new QHBoxLayout();
		auto *saveM = new QPushButton(u"💾 Save Custom Mask"_q, rightCard);
		connect(saveM, &QPushButton::clicked, this, [=] {
			bool ok = false;
			const auto name = QInputDialog::getText(this, u"Save Round Mask"_q, u"Mask name:"_q, QLineEdit::Normal, u"My Mask"_q, &ok);
			if (!ok || name.trimmed().isEmpty()) return;
			auto m = Current().activeMask;
			m.id.clear();
			m.name = name.trimmed();
			SaveCustomMaskPreset(m);
			syncMaskUi();
		});
		auto *delM = new QPushButton(u"🗑 Delete"_q, rightCard);
		connect(delM, &QPushButton::clicked, this, [=] {
			if (!Current().activeMask.builtIn && !Current().activeMask.id.isEmpty()) {
				DeleteCustomMaskPreset(Current().activeMask.id);
				syncMaskUi();
			}
		});
		mAct1->addWidget(saveM, 1);
		mAct1->addWidget(delM);
		rl->addLayout(mAct1);

		auto *mAct2 = new QHBoxLayout();
		auto *expM = new QPushButton(u"Export .xgmask"_q, rightCard);
		connect(expM, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getSaveFileName(this, u"Export Shareable Mask"_q, u"my-mask.xgmask"_q, u"xogram Mask (*.xgmask)"_q);
			if (!f.isEmpty()) (void)ExportMaskPresetFile(Current().activeMask, f);
		});
		auto *impM = new QPushButton(u"Import .xgmask"_q, rightCard);
		connect(impM, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getOpenFileName(this, u"Import Shareable Mask"_q, QString(), u"xogram Mask (*.xgmask);;All (*)"_q);
			if (!f.isEmpty()) {
				QString err;
				if (ImportMaskPresetFile(f, nullptr, &err)) syncMaskUi();
				else QMessageBox::warning(this, u"Import Failed"_q, err);
			}
		});
		auto *shareM = new QPushButton(u"✈ Share .xgmask"_q, rightCard);
		shareM->setObjectName(u"AccentBtn"_q);
		connect(shareM, &QPushButton::clicked, this, [=] {
			const auto tmp = QDir::temp().filePath(u"%1.xgmask"_q.arg(Current().activeMask.name.simplified().replace(' ', '_')));
			if (ExportMaskPresetFile(Current().activeMask, tmp)) {
				SharePresetFileToFriend(tmp, u"Mask pack (.xgmask) sent!"_q);
			}
		});
		mAct2->addWidget(expM);
		mAct2->addWidget(impM);
		mAct2->addWidget(shareM, 1);
		rl->addLayout(mAct2);

		lay->addWidget(rightCard, 1);
		return page;
	}

	void previewVoice(const VoicePreset &preset) {
		_previewTrack.reset();
		const auto weak = QPointer<VoiceModStudioWindow>(this);
		crl::async([=] {
			auto wav = BuildVoicePreviewWav(preset);
			crl::on_main([=, wav = std::move(wav)]() mutable {
				if (!weak || wav.empty()) return;
				weak->_previewTrack = Media::Audio::Current().createTrack();
				weak->_previewTrack->fillFromData(std::move(wav));
				weak->_previewTrack->playOnce();
			});
		});
	}

	void syncVoiceUi() {
		_updating = true;
		const auto &s = Current();
		_voiceEnableCheck->setChecked(s.voiceEnabled);
		_sampleLbl->setText(s.customSamplePath.isEmpty()
			? u"Sample: Built-in vocal demo"_q
			: (u"Sample: "_q + QFileInfo(s.customSamplePath).fileName()));

		_voiceList->clear();
		_voiceIds.clear();
		int selRow = 0;
		for (const auto &p : BuiltInVoicePresets()) {
			if (p.id == s.activeVoicePresetId) selRow = int(_voiceIds.size());
			_voiceIds.push_back(p.id);
			_voiceList->addItem(u"[%1]  %2"_q.arg(p.category, p.name));
		}
		for (const auto &p : s.customVoicePresets) {
			if (p.id == s.activeVoicePresetId) selRow = int(_voiceIds.size());
			_voiceIds.push_back(p.id);
			_voiceList->addItem(u"★ %1"_q.arg(p.name));
		}
		if (!_voiceIds.empty()) _voiceList->setCurrentRow(selRow);

		const auto &v = s.activeVoice;
		_slPitch->setValue(int(std::lround(v.pitchSemitones * 10.0)));
		_slFormant->setValue(v.formantShift);
		_slRingMod->setValue(v.ringModHz);
		_slRadio->setValue(v.radioBandpass);
		_slDrive->setValue(v.driveDistortion);
		_slReverb->setValue(v.reverbMix);
		_slEcho->setValue(v.echoDelayMs);
		_slEchoFb->setValue(v.echoFeedback);
		_slBass->setValue(v.bassBoost);
		_slBitcrush->setValue(v.bitcrushBits);
		_slVibrato->setValue(v.vibratoDepth);
		_chk8D->setChecked(v.spatial8D);
		_updating = false;
	}

	void syncMaskUi() {
		_updating = true;
		const auto &s = Current();
		_roundEnableCheck->setChecked(s.roundEnabled);

		_maskList->clear();
		_maskIds.clear();
		int selRow = 0;
		for (const auto &m : BuiltInMaskPresets()) {
			if (m.id == s.activeMaskPresetId) selRow = int(_maskIds.size());
			_maskIds.push_back(m.id);
			_maskList->addItem(m.name);
		}
		for (const auto &m : s.customMaskPresets) {
			if (m.id == s.activeMaskPresetId) selRow = int(_maskIds.size());
			_maskIds.push_back(m.id);
			_maskList->addItem(u"★ %1"_q.arg(m.name));
		}
		if (!_maskIds.empty()) _maskList->setCurrentRow(selRow);

		const auto &m = s.activeMask;
		_filterCombo->setCurrentIndex(int(m.filter));
		_overlayCombo->setCurrentIndex(int(m.overlay));
		_slFiltInt->setValue(m.filterIntensity);
		_slMaskScale->setValue(int(std::lround(m.scalePct)));
		_slMaskOffX->setValue(int(std::lround(m.offsetX)));
		_slMaskOffY->setValue(int(std::lround(m.offsetY)));
		_slMaskRot->setValue(int(std::lround(m.rotateDeg)));
		_slMaskOp->setValue(m.opacityPct);
		_trackFaceCheck->setChecked(m.trackFace);
		_maskPreview->setPreviewPreset(m);
		_updating = false;
	}

	QTabWidget *_tabs = nullptr;
	bool _updating = false;
	std::unique_ptr<Media::Audio::Track> _previewTrack;

	// Voice tab
	QCheckBox *_voiceEnableCheck = nullptr;
	QListWidget *_voiceList = nullptr;
	std::vector<QString> _voiceIds;
	QLabel *_sampleLbl = nullptr;
	QSlider *_slPitch = nullptr, *_slFormant = nullptr, *_slRingMod = nullptr, *_slRadio = nullptr;
	QSlider *_slDrive = nullptr, *_slReverb = nullptr, *_slEcho = nullptr, *_slEchoFb = nullptr;
	QSlider *_slBass = nullptr, *_slBitcrush = nullptr, *_slVibrato = nullptr;
	QLabel *_lblPitch = nullptr, *_lblFormant = nullptr, *_lblRingMod = nullptr, *_lblRadio = nullptr;
	QLabel *_lblDrive = nullptr, *_lblReverb = nullptr, *_lblEcho = nullptr, *_lblEchoFb = nullptr;
	QLabel *_lblBass = nullptr, *_lblBitcrush = nullptr, *_lblVibrato = nullptr;
	QCheckBox *_chk8D = nullptr;

	// Masks tab
	QCheckBox *_roundEnableCheck = nullptr;
	RoundMaskPreviewWidget *_maskPreview = nullptr;
	QListWidget *_maskList = nullptr;
	std::vector<QString> _maskIds;
	QComboBox *_filterCombo = nullptr;
	QComboBox *_overlayCombo = nullptr;
	QSlider *_slFiltInt = nullptr, *_slMaskScale = nullptr, *_slMaskOffX = nullptr;
	QSlider *_slMaskOffY = nullptr, *_slMaskRot = nullptr, *_slMaskOp = nullptr;
	QLabel *_lblFiltInt = nullptr, *_lblMaskScale = nullptr, *_lblMaskOffX = nullptr;
	QLabel *_lblMaskOffY = nullptr, *_lblMaskRot = nullptr, *_lblMaskOp = nullptr;
	QCheckBox *_trackFaceCheck = nullptr;
};

} // namespace

void OpenStudio(std::shared_ptr<Ui::Show>, int initialTab) {
	new VoiceModStudioWindow(initialTab);
}

} // namespace Xogram::VoiceMod
