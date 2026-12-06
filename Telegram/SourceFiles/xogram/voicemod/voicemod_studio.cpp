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
#include "media/audio/media_audio_capture.h"
#include "media/audio/media_audio_capture_common.h"
#include "media/audio/media_audio_track.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/rp_widget.h"
#include "window/window_controller.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"
#include "xogram/appearance/appearance_settings.h"
#include "xogram/voicemod/voicemod_engine.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QInputDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSlider>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <cmath>

namespace Xogram::VoiceMod {
namespace {

[[nodiscard]] QString PanelStyleSheet() {
	const auto st = Xogram::Appearance::ResolveUiSurfaceTheme(
		QColor(0x3a, 0x8d, 0xff),
		QColor(0x16, 0x18, 0x20),
		QColor(0xee, 0xf2, 0xfb),
		QColor(0x94, 0x9e, 0xb4));
	const QColor acc = st.accent;
	const QColor bg = st.surface;
	const QColor card = bg.lightness() < 128 ? bg.lighter(118) : bg.darker(106);
	const QColor fg = st.text;
	const QColor sub = st.subText;
	const QColor border = bg.lightness() < 128 ? bg.lighter(155) : bg.darker(122);

	return QString::fromLatin1(R"(
		QWidget { background: transparent; color: %3; font-size: 12px; }
		QFrame#Card { background: %2; border: 1px solid %5; border-radius: 11px; }
		QLabel#SectionLbl { color: %4; font-size: 10px; font-weight: 700; letter-spacing: 0.6px; }
		QLabel#Muted { color: %4; font-size: 11px; }
		QPushButton { background: %2; border: 1px solid %5; border-radius: 8px; padding: 5px 10px; color: %3; font-weight: 600; }
		QPushButton:hover { border-color: %6; }
		QPushButton#TabBtn { padding: 7px 14px; border-radius: 9px; font-size: 12px; }
		QPushButton#TabBtn:checked { background: %6; border-color: %6; color: #ffffff; }
		QPushButton#ChipBtn { padding: 5px 8px; border-radius: 8px; font-size: 11px; text-align: left; }
		QPushButton#ChipBtn:checked { background: %6; border-color: %6; color: #ffffff; }
		QPushButton#AccentBtn { background: %6; border-color: %6; color: #ffffff; }
		QPushButton#AccentBtn:hover { background: %7; }
		QPushButton#RecBtn { background: #d93848; border-color: #d93848; color: #ffffff; }
		QPushButton#RecBtn:hover { background: #ef4455; }
		QComboBox { background: %1; border: 1px solid %5; border-radius: 7px; padding: 4px 8px; color: %3; }
		QCheckBox { spacing: 6px; font-weight: 600; }
		QSlider::groove:horizontal { height: 4px; background: %5; border-radius: 2px; }
		QSlider::handle:horizontal { width: 13px; height: 13px; margin: -5px 0; border-radius: 6px; background: %6; }
		QScrollArea { border: none; background: transparent; }
		QScrollBar:vertical { width: 6px; background: transparent; }
		QScrollBar::handle:vertical { background: %5; border-radius: 3px; min-height: 24px; }
		QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
	)")
		.arg(bg.name())
		.arg(card.name())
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

class RoundMaskPreviewWidget final : public QWidget {
public:
	explicit RoundMaskPreviewWidget(QWidget *parent) : QWidget(parent) {
		setFixedSize(196, 196);
		_basePortrait = DemoPortraitImage(188);
		_timer.setInterval(33);
		connect(&_timer, &QTimer::timeout, this, [=] {
			if (isVisible()) {
				++_frameIdx;
				update();
			}
		});
		_timer.start();
	}

	void reloadPortrait() {
		_basePortrait = DemoPortraitImage(188);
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

		const QRectF circle(6, 6, width() - 12, height() - 12);
		QPainterPath clip;
		clip.addEllipse(circle);
		p.save();
		p.setClipPath(clip);
		p.drawImage(circle, frame);
		p.restore();

		const auto st = Xogram::Appearance::ResolveUiSurfaceTheme(
			QColor(0x3a, 0x8d, 0xff),
			QColor(0x16, 0x18, 0x20),
			QColor(0xee, 0xf2, 0xfb),
			QColor(0x94, 0x9e, 0xb4));
		p.setPen(QPen(QColor(st.accent.red(), st.accent.green(), st.accent.blue(), 195), 2.2));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(circle);
	}

private:
	QImage _basePortrait;
	RoundMaskPreset _preset;
	QTimer _timer;
	int _frameIdx = 0;
};

class VoiceModPanelWidget final : public Ui::RpWidget {
public:
	VoiceModPanelWidget(QWidget *parent, int initialTab)
	: Ui::RpWidget(parent) {
		Init();
		setStyleSheet(PanelStyleSheet());

		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(16, 4, 16, 12);
		root->setSpacing(10);

		// Top bar: segmented tabs + quick master switch
		auto *topBar = new QHBoxLayout();
		topBar->setSpacing(8);
		_tabVoiceBtn = new QPushButton(u"VoiceMod"_q, this);
		_tabVoiceBtn->setObjectName(u"TabBtn"_q);
		_tabVoiceBtn->setCheckable(true);
		_tabMaskBtn = new QPushButton(u"Round Masks"_q, this);
		_tabMaskBtn->setObjectName(u"TabBtn"_q);
		_tabMaskBtn->setCheckable(true);
		auto *tabGroup = new QButtonGroup(this);
		tabGroup->setExclusive(true);
		tabGroup->addButton(_tabVoiceBtn, 0);
		tabGroup->addButton(_tabMaskBtn, 1);

		topBar->addWidget(_tabVoiceBtn);
		topBar->addWidget(_tabMaskBtn);
		topBar->addStretch(1);

		_voiceEnableCheck = new QCheckBox(u"Voice FX ON"_q, this);
		connect(_voiceEnableCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().voiceEnabled = on;
			Save();
		});
		_roundEnableCheck = new QCheckBox(u"Mask FX ON"_q, this);
		connect(_roundEnableCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().roundEnabled = on;
			Save();
		});
		topBar->addWidget(_voiceEnableCheck);
		topBar->addWidget(_roundEnableCheck);
		root->addLayout(topBar);

		_stack = new QStackedWidget(this);
		_stack->addWidget(buildVoiceTab());
		_stack->addWidget(buildMasksTab());
		root->addWidget(_stack, 1);

		auto switchTab = [=](int idx) {
			idx = std::clamp(idx, 0, 1);
			_stack->setCurrentIndex(idx);
			_tabVoiceBtn->setChecked(idx == 0);
			_tabMaskBtn->setChecked(idx == 1);
			_voiceEnableCheck->setVisible(idx == 0);
			_roundEnableCheck->setVisible(idx == 1);
		};
		connect(_tabVoiceBtn, &QPushButton::clicked, this, [=] { switchTab(0); });
		connect(_tabMaskBtn, &QPushButton::clicked, this, [=] { switchTab(1); });

		_recTimer.setInterval(100);
		connect(&_recTimer, &QTimer::timeout, this, [=] {
			if (!_recordingSample) return;
			const int elapsedMs = int(QDateTime::currentMSecsSinceEpoch() - _recStartMs);
			if (elapsedMs >= 3500) {
				stopMicSampleRecord();
			} else {
				_recBtn->setText(u"■ Stop (%1s)"_q.arg(elapsedMs / 1000.0, 0, 'f', 1));
			}
		});

		syncVoiceUi();
		syncMaskUi();
		switchTab(initialTab);
		setMinimumHeight(560);
	}

	~VoiceModPanelWidget() override {
		if (_recordingSample) {
			_recordingSample = false;
			_recTimer.stop();
			if (const auto cap = Media::Capture::instance(); cap && cap->started()) {
				cap->stop(nullptr);
			}
		}
		_previewTrack.reset();
	}

private:
	QWidget *buildVoiceTab() {
		auto *page = new QWidget(this);
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(10);

		// 1. Human Voice Audition Bar (Record your own real voice via mic!)
		auto *audCard = new QFrame(page);
		audCard->setObjectName(u"Card"_q);
		auto *al = new QVBoxLayout(audCard);
		al->setContentsMargins(10, 8, 10, 8);
		al->setSpacing(6);

		auto *audRow = new QHBoxLayout();
		audRow->setSpacing(6);
		_recBtn = new QPushButton(u"🎙 Record My Voice (3s)"_q, audCard);
		_recBtn->setObjectName(u"RecBtn"_q);
		connect(_recBtn, &QPushButton::clicked, this, [=] {
			if (_recordingSample) stopMicSampleRecord();
			else startMicSampleRecord();
		});
		auto *playBtn = new QPushButton(u"▶ Listen"_q, audCard);
		playBtn->setObjectName(u"AccentBtn"_q);
		connect(playBtn, &QPushButton::clicked, this, [=] { previewVoice(Current().activeVoice); });
		auto *stopBtn = new QPushButton(u"■"_q, audCard);
		stopBtn->setFixedWidth(34);
		connect(stopBtn, &QPushButton::clicked, this, [=] { _previewTrack.reset(); });
		auto *fileBtn = new QPushButton(u"📁 WAV/MP3"_q, audCard);
		connect(fileBtn, &QPushButton::clicked, this, [=] {
			const auto path = QFileDialog::getOpenFileName(
				this, u"Choose Voice Sample"_q, QString(),
				u"Audio (*.wav *.mp3 *.ogg *.opus *.flac *.m4a);;All (*)"_q);
			if (!path.isEmpty()) {
				Current().customSamplePath = path;
				Save();
				syncSampleLabel();
				previewVoice(Current().activeVoice);
			}
		});
		auto *clrBtn = new QPushButton(u"↺"_q, audCard);
		clrBtn->setFixedWidth(34);
		clrBtn->setToolTip(u"Clear recorded sample"_q);
		connect(clrBtn, &QPushButton::clicked, this, [=] {
			ClearRecordedVoiceSample();
			syncSampleLabel();
		});
		audRow->addWidget(_recBtn, 2);
		audRow->addWidget(playBtn, 1);
		audRow->addWidget(stopBtn);
		audRow->addWidget(fileBtn);
		audRow->addWidget(clrBtn);
		al->addLayout(audRow);

		_sampleLbl = new QLabel(audCard);
		_sampleLbl->setObjectName(u"Muted"_q);
		al->addWidget(_sampleLbl);

		_liveSegCheck = new QCheckBox(u"Live FX segments (toggle mid-recording affects only ON parts)"_q, audCard);
		connect(_liveSegCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().liveSegmentToggle = on;
			Save();
		});
		al->addWidget(_liveSegCheck);
		lay->addWidget(audCard);

		// 2. Preset Chip Grid (21 built-in + custom presets)
		auto *presetsCard = new QFrame(page);
		presetsCard->setObjectName(u"Card"_q);
		auto *pl = new QVBoxLayout(presetsCard);
		pl->setContentsMargins(10, 8, 10, 8);
		pl->setSpacing(6);
		auto *pHdr = new QLabel(u"PRESETS"_q, presetsCard);
		pHdr->setObjectName(u"SectionLbl"_q);
		pl->addWidget(pHdr);

		auto *pScroll = new QScrollArea(presetsCard);
		pScroll->setWidgetResizable(true);
		pScroll->setFixedHeight(178);
		_voiceChipHost = new QWidget(pScroll);
		_voiceChipGrid = new QGridLayout(_voiceChipHost);
		_voiceChipGrid->setContentsMargins(0, 0, 4, 0);
		_voiceChipGrid->setSpacing(6);
		pScroll->setWidget(_voiceChipHost);
		pl->addWidget(pScroll);
		lay->addWidget(presetsCard);

		// 3. Compact DSP Sliders (2-column grid)
		auto *dspCard = new QFrame(page);
		dspCard->setObjectName(u"Card"_q);
		auto *dl = new QVBoxLayout(dspCard);
		dl->setContentsMargins(10, 8, 10, 8);
		dl->setSpacing(6);

		auto *slScroll = new QScrollArea(dspCard);
		slScroll->setWidgetResizable(true);
		slScroll->setFixedHeight(172);
		auto *slHost = new QWidget(slScroll);
		auto *grid = new QGridLayout(slHost);
		grid->setContentsMargins(0, 0, 6, 0);
		grid->setHorizontalSpacing(14);
		grid->setVerticalSpacing(6);

		int slIdx = 0;
		auto addSl = [&](const QString &name, int minV, int maxV, auto fmt, auto onChange) {
			const int row = slIdx / 2;
			const int col = (slIdx % 2) * 3;
			++slIdx;
			auto *lbl = new QLabel(name, slHost);
			lbl->setFixedWidth(68);
			auto *sl = new QSlider(Qt::Horizontal, slHost);
			sl->setRange(minV, maxV);
			auto *val = new QLabel(slHost);
			val->setFixedWidth(44);
			val->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
			val->setObjectName(u"Muted"_q);
			connect(sl, &QSlider::valueChanged, this, [=](int v) {
				val->setText(fmt(v));
				if (_updating) return;
				onChange(v);
				Save();
			});
			grid->addWidget(lbl, row, col);
			grid->addWidget(sl, row, col + 1);
			grid->addWidget(val, row, col + 2);
			return sl;
		};

		_slPitch = addSl(u"Pitch"_q, -120, 120,
			[](int v) { return u"%1st"_q.arg(v / 10.0, 0, 'f', 1); },
			[](int v) { Current().activeVoice.pitchSemitones = v / 10.0; });
		_slFormant = addSl(u"Timbre"_q, -100, 100,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeVoice.formantShift = v; });
		_slRingMod = addSl(u"Robot"_q, 0, 320,
			[](int v) { return v == 0 ? u"Off"_q : u"%1Hz"_q.arg(v); },
			[](int v) { Current().activeVoice.ringModHz = v; });
		_slRadio = addSl(u"Radio"_q, 0, 100,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeVoice.radioBandpass = v; });
		_slDrive = addSl(u"Drive"_q, 0, 100,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeVoice.driveDistortion = v; });
		_slReverb = addSl(u"Reverb"_q, 0, 100,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeVoice.reverbMix = v; });
		_slEcho = addSl(u"Echo"_q, 0, 450,
			[](int v) { return v == 0 ? u"Off"_q : u"%1ms"_q.arg(v); },
			[](int v) { Current().activeVoice.echoDelayMs = v; });
		_slBass = addSl(u"Bass"_q, 0, 100,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeVoice.bassBoost = v; });
		_slBitcrush = addSl(u"8-Bit"_q, 0, 12,
			[](int v) { return v < 3 ? u"Off"_q : u"%1b"_q.arg(v); },
			[](int v) { Current().activeVoice.bitcrushBits = (v < 3 ? 0 : v); });
		_slVibrato = addSl(u"Vibrato"_q, 0, 100,
			[](int v) { return u"%1%"_q.arg(v); },
			[](int v) { Current().activeVoice.vibratoDepth = v; });

		_chk8D = new QCheckBox(u"8D Spatial Pan"_q, slHost);
		connect(_chk8D, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().activeVoice.spatial8D = on;
			Save();
		});
		grid->addWidget(_chk8D, (slIdx + 1) / 2, 0, 1, 6);

		slScroll->setWidget(slHost);
		dl->addWidget(slScroll);
		lay->addWidget(dspCard);

		// 4. Compact Preset Actions
		auto *act = new QHBoxLayout();
		act->setSpacing(6);
		auto *saveBtn = new QPushButton(u"+ Save"_q, page);
		connect(saveBtn, &QPushButton::clicked, this, [=] {
			bool ok = false;
			const auto name = QInputDialog::getText(this, u"Save Voice Preset"_q, u"Name:"_q, QLineEdit::Normal, u"My Voice"_q, &ok);
			if (!ok || name.trimmed().isEmpty()) return;
			auto p = Current().activeVoice;
			p.id.clear();
			p.name = name.trimmed();
			p.category = u"Custom"_q;
			SaveCustomVoicePreset(p);
			syncVoiceUi();
		});
		auto *delBtn = new QPushButton(u"🗑"_q, page);
		delBtn->setFixedWidth(34);
		delBtn->setToolTip(u"Delete custom preset"_q);
		connect(delBtn, &QPushButton::clicked, this, [=] {
			if (!Current().activeVoice.builtIn && !Current().activeVoice.id.isEmpty()) {
				DeleteCustomVoicePreset(Current().activeVoice.id);
				syncVoiceUi();
			}
		});
		auto *expBtn = new QPushButton(u"Export .xgvoice"_q, page);
		connect(expBtn, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getSaveFileName(this, u"Export Voice Preset"_q, u"voice.xgvoice"_q, u"xogram Voice (*.xgvoice)"_q);
			if (!f.isEmpty()) (void)ExportVoicePresetFile(Current().activeVoice, f);
		});
		auto *impBtn = new QPushButton(u"Import"_q, page);
		connect(impBtn, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getOpenFileName(this, u"Import Voice Preset"_q, QString(), u"xogram Voice (*.xgvoice);;All (*)"_q);
			if (!f.isEmpty()) {
				QString err;
				if (ImportVoicePresetFile(f, nullptr, &err)) syncVoiceUi();
				else QMessageBox::warning(this, u"Import Failed"_q, err);
			}
		});
		auto *shareBtn = new QPushButton(u"✈ Share"_q, page);
		shareBtn->setObjectName(u"AccentBtn"_q);
		connect(shareBtn, &QPushButton::clicked, this, [=] {
			const auto tmp = QDir::temp().filePath(u"%1.xgvoice"_q.arg(Current().activeVoice.name.simplified().replace(' ', '_')));
			if (ExportVoicePresetFile(Current().activeVoice, tmp)) {
				SharePresetFileToFriend(tmp, u"Voice preset (.xgvoice) sent!"_q);
			}
		});
		act->addWidget(saveBtn);
		act->addWidget(delBtn);
		act->addWidget(expBtn);
		act->addWidget(impBtn);
		act->addStretch(1);
		act->addWidget(shareBtn);
		lay->addLayout(act);

		return page;
	}

	QWidget *buildMasksTab() {
		auto *page = new QWidget(this);
		auto *lay = new QVBoxLayout(page);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(10);

		// Top split: Live 30 FPS circular preview on left + Presets grid on right
		auto *topRow = new QHBoxLayout();
		topRow->setSpacing(10);

		auto *prevCard = new QFrame(page);
		prevCard->setObjectName(u"Card"_q);
		auto *pvl = new QVBoxLayout(prevCard);
		pvl->setContentsMargins(10, 10, 10, 8);
		pvl->setSpacing(6);
		_maskPreview = new RoundMaskPreviewWidget(prevCard);
		pvl->addWidget(_maskPreview, 0, Qt::AlignCenter);

		auto *phRow = new QHBoxLayout();
		phRow->setSpacing(6);
		auto *phBtn = new QPushButton(u"Photo…"_q, prevCard);
		connect(phBtn, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getOpenFileName(this, u"Preview Photo"_q, QString(), u"Images (*.png *.jpg *.jpeg *.webp);;All (*)"_q);
			if (!f.isEmpty()) {
				Current().customPreviewPhotoPath = f;
				Save();
				_maskPreview->reloadPortrait();
			}
		});
		auto *phRst = new QPushButton(u"↺"_q, prevCard);
		phRst->setFixedWidth(34);
		connect(phRst, &QPushButton::clicked, this, [=] {
			Current().customPreviewPhotoPath.clear();
			Save();
			_maskPreview->reloadPortrait();
		});
		phRow->addWidget(phBtn, 1);
		phRow->addWidget(phRst);
		pvl->addLayout(phRow);
		topRow->addWidget(prevCard);

		auto *mPresetsCard = new QFrame(page);
		mPresetsCard->setObjectName(u"Card"_q);
		auto *mpl = new QVBoxLayout(mPresetsCard);
		mpl->setContentsMargins(10, 8, 10, 8);
		mpl->setSpacing(6);
		auto *mpHdr = new QLabel(u"ROUND MASKS"_q, mPresetsCard);
		mpHdr->setObjectName(u"SectionLbl"_q);
		mpl->addWidget(mpHdr);
		auto *mScroll = new QScrollArea(mPresetsCard);
		mScroll->setWidgetResizable(true);
		_maskChipHost = new QWidget(mScroll);
		_maskChipGrid = new QGridLayout(_maskChipHost);
		_maskChipGrid->setContentsMargins(0, 0, 4, 0);
		_maskChipGrid->setSpacing(6);
		mScroll->setWidget(_maskChipHost);
		mpl->addWidget(mScroll, 1);
		topRow->addWidget(mPresetsCard, 1);
		lay->addLayout(topRow);

		// Controls card
		auto *ctrlCard = new QFrame(page);
		ctrlCard->setObjectName(u"Card"_q);
		auto *cl = new QVBoxLayout(ctrlCard);
		cl->setContentsMargins(10, 8, 10, 8);
		cl->setSpacing(8);

		auto *pickRow = new QHBoxLayout();
		pickRow->setSpacing(8);
		_filterCombo = new QComboBox(ctrlCard);
		_filterCombo->addItems({
			u"No Filter"_q, u"Cyber Neon"_q, u"VHS 90s"_q, u"Thermal"_q,
			u"Anime Glow"_q, u"8-Bit Pixel"_q, u"RGB Glitch"_q, u"B&W Noir"_q,
			u"Vintage Warm"_q, u"Dreamy Bokeh"_q, u"Comic Manga"_q, u"Matrix"_q,
		});
		connect(_filterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
			if (_updating) return;
			Current().activeMask.filter = RoundFilterKind(idx);
			_maskPreview->setPreviewPreset(Current().activeMask);
			Save();
		});
		_overlayCombo = new QComboBox(ctrlCard);
		_overlayCombo->addItems({
			u"No Mask"_q, u"Neko Ears"_q, u"Cyber Visor"_q, u"Deal Glasses"_q,
			u"Gold Crown"_q, u"Angel Halo"_q, u"Devil Horns"_q, u"Neon LIVE"_q,
			u"Heart Aura"_q, u"Anime Blush"_q, u"Custom PNG"_q,
		});
		connect(_overlayCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int idx) {
			if (_updating) return;
			Current().activeMask.overlay = RoundMaskOverlay(idx);
			_maskPreview->setPreviewPreset(Current().activeMask);
			Save();
		});
		auto *loadPng = new QPushButton(u"+ PNG"_q, ctrlCard);
		connect(loadPng, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getOpenFileName(this, u"Load Transparent PNG Mask"_q, QString(), u"PNG/WebP (*.png *.webp);;All (*)"_q);
			if (f.isEmpty()) return;
			QImage img(f);
			if (img.isNull()) return;
			auto &m = Current().activeMask;
			m.overlay = RoundMaskOverlay::CustomImage;
			m.customImagePath = f;
			m.cachedImage = img;
			Current().roundEnabled = true;
			Save();
			syncMaskUi();
		});
		_trackFaceCheck = new QCheckBox(u"Face Track"_q, ctrlCard);
		connect(_trackFaceCheck, &QCheckBox::toggled, this, [=](bool on) {
			if (_updating) return;
			Current().activeMask.trackFace = on;
			_maskPreview->setPreviewPreset(Current().activeMask);
			Save();
		});
		pickRow->addWidget(_filterCombo, 1);
		pickRow->addWidget(_overlayCombo, 1);
		pickRow->addWidget(loadPng);
		pickRow->addWidget(_trackFaceCheck);
		cl->addLayout(pickRow);

		auto *mGrid = new QGridLayout();
		mGrid->setHorizontalSpacing(14);
		mGrid->setVerticalSpacing(6);
		int mi = 0;
		auto addMSl = [&](const QString &name, int minV, int maxV, const QString &suf, auto onChange) {
			const int row = mi / 2;
			const int col = (mi % 2) * 3;
			++mi;
			auto *lbl = new QLabel(name, ctrlCard);
			lbl->setFixedWidth(56);
			auto *sl = new QSlider(Qt::Horizontal, ctrlCard);
			sl->setRange(minV, maxV);
			auto *val = new QLabel(ctrlCard);
			val->setFixedWidth(40);
			val->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
			val->setObjectName(u"Muted"_q);
			connect(sl, &QSlider::valueChanged, this, [=](int v) {
				val->setText(u"%1%2"_q.arg(v).arg(suf));
				if (_updating) return;
				onChange(v);
				_maskPreview->setPreviewPreset(Current().activeMask);
				Save();
			});
			mGrid->addWidget(lbl, row, col);
			mGrid->addWidget(sl, row, col + 1);
			mGrid->addWidget(val, row, col + 2);
			return sl;
		};
		_slFiltInt = addMSl(u"Filter"_q, 0, 100, u"%"_q, [](int v) { Current().activeMask.filterIntensity = v; });
		_slMaskScale = addMSl(u"Scale"_q, 25, 220, u"%"_q, [](int v) { Current().activeMask.scalePct = v; });
		_slMaskOffX = addMSl(u"Offset X"_q, -60, 60, u"%"_q, [](int v) { Current().activeMask.offsetX = v; });
		_slMaskOffY = addMSl(u"Offset Y"_q, -60, 60, u"%"_q, [](int v) { Current().activeMask.offsetY = v; });
		_slMaskRot = addMSl(u"Rotate"_q, -45, 45, u"°"_q, [](int v) { Current().activeMask.rotateDeg = v; });
		_slMaskOp = addMSl(u"Opacity"_q, 10, 100, u"%"_q, [](int v) { Current().activeMask.opacityPct = v; });
		cl->addLayout(mGrid);
		lay->addWidget(ctrlCard);

		// Bottom mask actions
		auto *mAct = new QHBoxLayout();
		mAct->setSpacing(6);
		auto *saveM = new QPushButton(u"+ Save"_q, page);
		connect(saveM, &QPushButton::clicked, this, [=] {
			bool ok = false;
			const auto name = QInputDialog::getText(this, u"Save Mask Preset"_q, u"Name:"_q, QLineEdit::Normal, u"My Mask"_q, &ok);
			if (!ok || name.trimmed().isEmpty()) return;
			auto m = Current().activeMask;
			m.id.clear();
			m.name = name.trimmed();
			SaveCustomMaskPreset(m);
			syncMaskUi();
		});
		auto *delM = new QPushButton(u"🗑"_q, page);
		delM->setFixedWidth(34);
		connect(delM, &QPushButton::clicked, this, [=] {
			if (!Current().activeMask.builtIn && !Current().activeMask.id.isEmpty()) {
				DeleteCustomMaskPreset(Current().activeMask.id);
				syncMaskUi();
			}
		});
		auto *expM = new QPushButton(u"Export .xgmask"_q, page);
		connect(expM, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getSaveFileName(this, u"Export Mask"_q, u"mask.xgmask"_q, u"xogram Mask (*.xgmask)"_q);
			if (!f.isEmpty()) (void)ExportMaskPresetFile(Current().activeMask, f);
		});
		auto *impM = new QPushButton(u"Import"_q, page);
		connect(impM, &QPushButton::clicked, this, [=] {
			const auto f = QFileDialog::getOpenFileName(this, u"Import Mask"_q, QString(), u"xogram Mask (*.xgmask);;All (*)"_q);
			if (!f.isEmpty()) {
				QString err;
				if (ImportMaskPresetFile(f, nullptr, &err)) syncMaskUi();
				else QMessageBox::warning(this, u"Import Failed"_q, err);
			}
		});
		auto *shareM = new QPushButton(u"✈ Share"_q, page);
		shareM->setObjectName(u"AccentBtn"_q);
		connect(shareM, &QPushButton::clicked, this, [=] {
			const auto tmp = QDir::temp().filePath(u"%1.xgmask"_q.arg(Current().activeMask.name.simplified().replace(' ', '_')));
			if (ExportMaskPresetFile(Current().activeMask, tmp)) {
				SharePresetFileToFriend(tmp, u"Round mask (.xgmask) sent!"_q);
			}
		});
		mAct->addWidget(saveM);
		mAct->addWidget(delM);
		mAct->addWidget(expM);
		mAct->addWidget(impM);
		mAct->addStretch(1);
		mAct->addWidget(shareM);
		lay->addLayout(mAct);

		return page;
	}

	void startMicSampleRecord() {
		const auto cap = Media::Capture::instance();
		if (!cap) {
			_sampleLbl->setText(u"Microphone capture unavailable."_q);
			return;
		}
		cap->check();
		if (!cap->available()) {
			_sampleLbl->setText(u"No microphone detected."_q);
			return;
		}
		_previewTrack.reset();
		_recordingSample = true;
		_recStartMs = QDateTime::currentMSecsSinceEpoch();
		_recBtn->setText(u"■ Stop (0.0s)"_q);
		_sampleLbl->setText(u"Speak now — recording up to 3.5s for real voice preview…"_q);
		cap->start();
		_recTimer.start();
	}

	void stopMicSampleRecord() {
		if (!_recordingSample) return;
		_recordingSample = false;
		_recTimer.stop();
		_recBtn->setText(u"🎙 Record My Voice (3s)"_q);
		const auto cap = Media::Capture::instance();
		if (!cap) return;
		const auto weak = QPointer<VoiceModPanelWidget>(this);
		cap->stop([=](Media::Capture::Result &&res) {
			crl::on_main([weak, bytes = std::move(res.bytes)] {
				if (!weak) return;
				if (!bytes.isEmpty() && SaveRecordedVoiceSample(bytes)) {
					weak->syncSampleLabel();
					weak->previewVoice(Current().activeVoice);
				} else {
					weak->_sampleLbl->setText(u"Recording too short — hold & speak 1-3s."_q);
				}
			});
		});
	}

	void previewVoice(const VoicePreset &preset) {
		_previewTrack.reset();
		const auto weak = QPointer<VoiceModPanelWidget>(this);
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

	void syncSampleLabel() {
		const auto &path = Current().customSamplePath;
		if (path.isEmpty() || !QFileInfo::exists(path)) {
			_sampleLbl->setText(u"Tip: click Record My Voice (3s) to test effects on your own voice"_q);
		} else if (QFileInfo(path).fileName() == u"my_voice_sample.ogg"_q) {
			_sampleLbl->setText(u"Active preview: Your recorded voice (click any preset + Listen)"_q);
		} else {
			_sampleLbl->setText(u"Active preview: %1"_q.arg(QFileInfo(path).fileName()));
		}
	}

	void rebuildVoiceChips() {
		while (auto *item = _voiceChipGrid->takeAt(0)) {
			if (auto *w = item->widget()) w->deleteLater();
			delete item;
		}
		const auto &s = Current();
		int idx = 0;
		auto addChip = [&](const VoicePreset &p, bool custom) {
			auto *btn = new QPushButton(custom ? (u"★ "_q + p.name) : p.name, _voiceChipHost);
			btn->setObjectName(u"ChipBtn"_q);
			btn->setCheckable(true);
			btn->setChecked(p.id == s.activeVoicePresetId);
			connect(btn, &QPushButton::clicked, this, [=, id = p.id] {
				SelectVoicePreset(id);
				Current().voiceEnabled = (id != u"off"_q);
				Save();
				syncVoiceUi();
				if (!Current().customSamplePath.isEmpty() && QFileInfo::exists(Current().customSamplePath)) {
					previewVoice(Current().activeVoice);
				}
			});
			_voiceChipGrid->addWidget(btn, idx / 3, idx % 3);
			++idx;
		};
		for (const auto &p : BuiltInVoicePresets()) addChip(p, false);
		for (const auto &p : s.customVoicePresets) addChip(p, true);
	}

	void rebuildMaskChips() {
		while (auto *item = _maskChipGrid->takeAt(0)) {
			if (auto *w = item->widget()) w->deleteLater();
			delete item;
		}
		const auto &s = Current();
		int idx = 0;
		auto addChip = [&](const RoundMaskPreset &m, bool custom) {
			auto *btn = new QPushButton(custom ? (u"★ "_q + m.name) : m.name, _maskChipHost);
			btn->setObjectName(u"ChipBtn"_q);
			btn->setCheckable(true);
			btn->setChecked(m.id == s.activeMaskPresetId);
			connect(btn, &QPushButton::clicked, this, [=, id = m.id] {
				SelectMaskPreset(id);
				Current().roundEnabled = (id != u"none"_q);
				Save();
				syncMaskUi();
			});
			_maskChipGrid->addWidget(btn, idx / 2, idx % 2);
			++idx;
		};
		for (const auto &m : BuiltInMaskPresets()) addChip(m, false);
		for (const auto &m : s.customMaskPresets) addChip(m, true);
	}

	void syncVoiceUi() {
		_updating = true;
		const auto &s = Current();
		_voiceEnableCheck->setChecked(s.voiceEnabled);
		if (_liveSegCheck) _liveSegCheck->setChecked(s.liveSegmentToggle);
		syncSampleLabel();
		rebuildVoiceChips();

		const auto &v = s.activeVoice;
		_slPitch->setValue(int(std::lround(v.pitchSemitones * 10.0)));
		_slFormant->setValue(v.formantShift);
		_slRingMod->setValue(v.ringModHz);
		_slRadio->setValue(v.radioBandpass);
		_slDrive->setValue(v.driveDistortion);
		_slReverb->setValue(v.reverbMix);
		_slEcho->setValue(v.echoDelayMs);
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
		rebuildMaskChips();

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

	QPushButton *_tabVoiceBtn = nullptr;
	QPushButton *_tabMaskBtn = nullptr;
	QStackedWidget *_stack = nullptr;
	bool _updating = false;
	bool _recordingSample = false;
	qint64 _recStartMs = 0;
	QTimer _recTimer;
	std::unique_ptr<Media::Audio::Track> _previewTrack;

	// Voice tab
	QCheckBox *_voiceEnableCheck = nullptr;
	QCheckBox *_liveSegCheck = nullptr;
	QPushButton *_recBtn = nullptr;
	QLabel *_sampleLbl = nullptr;
	QWidget *_voiceChipHost = nullptr;
	QGridLayout *_voiceChipGrid = nullptr;
	QSlider *_slPitch = nullptr;
	QSlider *_slFormant = nullptr;
	QSlider *_slRingMod = nullptr;
	QSlider *_slRadio = nullptr;
	QSlider *_slDrive = nullptr;
	QSlider *_slReverb = nullptr;
	QSlider *_slEcho = nullptr;
	QSlider *_slBass = nullptr;
	QSlider *_slBitcrush = nullptr;
	QSlider *_slVibrato = nullptr;
	QCheckBox *_chk8D = nullptr;

	// Masks tab
	QCheckBox *_roundEnableCheck = nullptr;
	RoundMaskPreviewWidget *_maskPreview = nullptr;
	QWidget *_maskChipHost = nullptr;
	QGridLayout *_maskChipGrid = nullptr;
	QComboBox *_filterCombo = nullptr;
	QComboBox *_overlayCombo = nullptr;
	QCheckBox *_trackFaceCheck = nullptr;
	QSlider *_slFiltInt = nullptr;
	QSlider *_slMaskScale = nullptr;
	QSlider *_slMaskOffX = nullptr;
	QSlider *_slMaskOffY = nullptr;
	QSlider *_slMaskRot = nullptr;
	QSlider *_slMaskOp = nullptr;
};

} // namespace

void ShowBox(std::shared_ptr<Ui::Show> show, int initialTab) {
	if (!show) {
		const auto window = Core::App().activePrimaryWindow();
		const auto controller = window ? window->sessionController() : nullptr;
		if (!controller) return;
		show = controller->uiShow();
	}
	show->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(620);
		box->setTitle(rpl::single(u"VoiceMod & Round Masks"_q));
		box->addRow(
			object_ptr<VoiceModPanelWidget>(box, initialTab),
			QMargins(0, 0, 0, 0));
		box->addButton(rpl::single(u"Done"_q), [=] {
			box->closeBox();
		});
	}));
}

void OpenStudio(std::shared_ptr<Ui::Show> show, int initialTab) {
	ShowBox(std::move(show), initialTab);
}

} // namespace Xogram::VoiceMod
