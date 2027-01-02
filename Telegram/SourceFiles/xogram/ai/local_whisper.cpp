// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/ai/local_whisper.h"

#include "base/debug_log.h"
#include "core/application.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "speech/speech_catalog.h"
#include "speech/speech_native.h"
#include "speech/speech_recognizer.h"
#include "speech/speech_routing.h"
#include "speech/speech_settings.h"
#include "speech/speech_store.h"
#include "xogram/appearance/appearance_settings.h"

#include <whisper.h>

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QSaveFile>
#include <QtCore/QThread>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

namespace Xogram::LocalWhisper {
namespace {

struct ModelSpec {
	const char *fileName;
	const char *url;
	const char *label;
	qint64 minBytes;
	const char *sizeLabel;
};

constexpr ModelSpec kModelSpecs[3] = {
	{
		"ggml-base-q5_1.bin",
		"https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-base-q5_1.bin",
		"Base (57 MB · Fast)",
		30LL * 1024 * 1024,
		"57 MB",
	},
	{
		"ggml-small-q5_1.bin",
		"https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-small-q5_1.bin",
		"Small (182 MB · Balanced RU/EN)",
		100LL * 1024 * 1024,
		"182 MB",
	},
	{
		"ggml-large-v3-turbo-q5_0.bin",
		"https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q5_0.bin",
		"Large-v3-Turbo (574 MB · Pro Russian)",
		350LL * 1024 * 1024,
		"574 MB",
	},
};

[[nodiscard]] int ActiveTier() {
	return std::clamp(int(Xogram::Appearance::Current().voiceUi.whisperModel), 0, 2);
}

[[nodiscard]] const ModelSpec &SpecForTier(int tier) {
	return kModelSpecs[std::clamp(tier, 0, 2)];
}

constexpr int kTargetSampleRate = 16000;

struct MemoryIo {
	const uint8_t *data = nullptr;
	size_t size = 0;
	size_t pos = 0;
};

int ReadMemoryPacket(void *opaque, uint8_t *buf, int bufSize) {
	auto *io = static_cast<MemoryIo*>(opaque);
	if (!io || io->pos >= io->size) {
		return AVERROR_EOF;
	}
	const size_t avail = io->size - io->pos;
	const size_t toRead = std::min<size_t>(avail, size_t(std::max(0, bufSize)));
	std::memcpy(buf, io->data + io->pos, toRead);
	io->pos += toRead;
	return int(toRead);
}

int64_t SeekMemoryPacket(void *opaque, int64_t offset, int whence) {
	auto *io = static_cast<MemoryIo*>(opaque);
	if (!io) {
		return -1;
	}
	if (whence == AVSEEK_SIZE) {
		return int64_t(io->size);
	}
	int64_t next = 0;
	if (whence == SEEK_SET) {
		next = offset;
	} else if (whence == SEEK_CUR) {
		next = int64_t(io->pos) + offset;
	} else if (whence == SEEK_END) {
		next = int64_t(io->size) + offset;
	} else {
		return -1;
	}
	if (next < 0 || size_t(next) > io->size) {
		return -1;
	}
	io->pos = size_t(next);
	return next;
}

// Decodes an open AVFormatContext's best audio stream into 16 kHz mono float32 PCM.
[[nodiscard]] bool DecodeFormatTo16kMono(
		AVFormatContext *fmt,
		std::vector<float> &pcmOut,
		QString *errorOut) {
	if (avformat_find_stream_info(fmt, nullptr) < 0) {
		if (errorOut) *errorOut = u"Failed to read audio stream info."_q;
		return false;
	}
	const AVCodec *codec = nullptr;
	const int streamIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
	if (streamIdx < 0 || !codec) {
		if (errorOut) *errorOut = u"No audio stream found."_q;
		return false;
	}
	AVCodecContext *dec = avcodec_alloc_context3(codec);
	if (!dec) {
		if (errorOut) *errorOut = u"Failed to allocate audio decoder."_q;
		return false;
	}
	if (avcodec_parameters_to_context(dec, fmt->streams[streamIdx]->codecpar) < 0
		|| avcodec_open2(dec, codec, nullptr) < 0) {
		avcodec_free_context(&dec);
		if (errorOut) *errorOut = u"Failed to open audio decoder."_q;
		return false;
	}

	SwrContext *swr = nullptr;
	AVChannelLayout outLayout;
	av_channel_layout_default(&outLayout, 1);
	AVChannelLayout inLayout;
	if (dec->ch_layout.nb_channels > 0) {
		av_channel_layout_copy(&inLayout, &dec->ch_layout);
	} else {
		av_channel_layout_default(&inLayout, 1);
	}

	if (swr_alloc_set_opts2(
			&swr,
			&outLayout,
			AV_SAMPLE_FMT_FLT,
			kTargetSampleRate,
			&inLayout,
			dec->sample_fmt,
			dec->sample_rate > 0 ? dec->sample_rate : 48000,
			0,
			nullptr) < 0
		|| !swr
		|| swr_init(swr) < 0) {
		av_channel_layout_uninit(&outLayout);
		av_channel_layout_uninit(&inLayout);
		if (swr) swr_free(&swr);
		avcodec_free_context(&dec);
		if (errorOut) *errorOut = u"Failed to initialize audio resampler."_q;
		return false;
	}

	AVPacket *pkt = av_packet_alloc();
	AVFrame *frame = av_frame_alloc();
	pcmOut.clear();
	pcmOut.reserve(kTargetSampleRate * 10);

	auto drainFrame = [&] {
		while (avcodec_receive_frame(dec, frame) == 0) {
			const int maxOut = int(av_rescale_rnd(
				swr_get_delay(swr, dec->sample_rate) + frame->nb_samples,
				kTargetSampleRate,
				dec->sample_rate > 0 ? dec->sample_rate : 48000,
				AV_ROUND_UP));
			if (maxOut <= 0) continue;
			const size_t oldSz = pcmOut.size();
			pcmOut.resize(oldSz + size_t(maxOut));
			uint8_t *outPtr = reinterpret_cast<uint8_t*>(pcmOut.data() + oldSz);
			const int got = swr_convert(
				swr,
				&outPtr,
				maxOut,
				const_cast<const uint8_t**>(frame->extended_data),
				frame->nb_samples);
			pcmOut.resize(oldSz + size_t(std::max(0, got)));
		}
	};

	while (av_read_frame(fmt, pkt) >= 0) {
		if (pkt->stream_index == streamIdx) {
			if (avcodec_send_packet(dec, pkt) == 0) {
				drainFrame();
			}
		}
		av_packet_unref(pkt);
	}
	avcodec_send_packet(dec, nullptr);
	drainFrame();

	// Flush resampler
	const int flushOut = int(swr_get_delay(swr, kTargetSampleRate)) + 128;
	if (flushOut > 0) {
		const size_t oldSz = pcmOut.size();
		pcmOut.resize(oldSz + size_t(flushOut));
		uint8_t *outPtr = reinterpret_cast<uint8_t*>(pcmOut.data() + oldSz);
		const int got = swr_convert(swr, &outPtr, flushOut, nullptr, 0);
		pcmOut.resize(oldSz + size_t(std::max(0, got)));
	}

	av_frame_free(&frame);
	av_packet_free(&pkt);
	av_channel_layout_uninit(&outLayout);
	av_channel_layout_uninit(&inLayout);
	swr_free(&swr);
	avcodec_free_context(&dec);
	return !pcmOut.empty();
}

[[nodiscard]] bool DecodeBytesTo16kMono(
		const QByteArray &bytes,
		std::vector<float> &pcmOut,
		QString *errorOut) {
	if (bytes.isEmpty()) {
		if (errorOut) *errorOut = u"Recorded audio is empty."_q;
		return false;
	}
	constexpr int kBufSize = 32768;
	auto *avioBuf = static_cast<uint8_t*>(av_malloc(kBufSize));
	if (!avioBuf) {
		return false;
	}
	MemoryIo io{
		reinterpret_cast<const uint8_t*>(bytes.constData()),
		size_t(bytes.size()),
		0,
	};
	AVIOContext *avio = avio_alloc_context(
		avioBuf,
		kBufSize,
		0,
		&io,
		&ReadMemoryPacket,
		nullptr,
		&SeekMemoryPacket);
	if (!avio) {
		av_free(avioBuf);
		return false;
	}
	AVFormatContext *fmt = avformat_alloc_context();
	fmt->pb = avio;
	fmt->flags |= AVFMT_FLAG_CUSTOM_IO;

	bool ok = false;
	if (avformat_open_input(&fmt, nullptr, nullptr, nullptr) == 0) {
		ok = DecodeFormatTo16kMono(fmt, pcmOut, errorOut);
		avformat_close_input(&fmt);
	} else {
		avformat_free_context(fmt);
		if (errorOut) *errorOut = u"Failed to open audio stream."_q;
	}
	av_freep(&avio->buffer);
	avio_context_free(&avio);
	return ok;
}

[[nodiscard]] bool DecodeFileTo16kMono(
		const QString &filePath,
		std::vector<float> &pcmOut,
		QString *errorOut) {
	AVFormatContext *fmt = nullptr;
	const auto utf8 = filePath.toUtf8();
	if (avformat_open_input(&fmt, utf8.constData(), nullptr, nullptr) != 0) {
		if (errorOut) *errorOut = u"Failed to open audio file."_q;
		return false;
	}
	const bool ok = DecodeFormatTo16kMono(fmt, pcmOut, errorOut);
	avformat_close_input(&fmt);
	return ok;
}

struct WhisperEngineState {
	std::mutex mutex;
	whisper_context *ctx = nullptr;
	QString loadedModel;
	bool loadedUseGpu = false;
	bool actualGpuActive = false;
};

WhisperEngineState &Engine() {
	static WhisperEngineState s;
	return s;
}

[[nodiscard]] QString UserModelPath(int tier) {
	const auto dir = cWorkingDir() + u"xogram/models"_q;
	QDir().mkpath(dir);
	return dir + '/' + QString::fromLatin1(SpecForTier(tier).fileName);
}

[[nodiscard]] QString BundledModelPath(int tier) {
	const auto exeDir = QCoreApplication::applicationDirPath();
	return QDir::cleanPath(
		exeDir + u"/../share/xogram/models/"_q + QString::fromLatin1(SpecForTier(tier).fileName));
}

// Gentle RMS/peak normalization + 0.25s silence padding at both ends.
// Telegram voice Opus recordings are often quiet (-20 dBFS) and tight-cropped,
// which causes Whisper to clip initial/final words or misdetect speech.
void PreprocessSpeechPcm(std::vector<float> &pcm) {
	if (pcm.empty()) {
		return;
	}
	// Remove DC offset
	double mean = 0.0;
	for (float s : pcm) {
		mean += double(s);
	}
	mean /= double(pcm.size());
	float peak = 0.0f;
	double sumSq = 0.0;
	for (float &s : pcm) {
		s -= float(mean);
		peak = std::max(peak, std::abs(s));
		sumSq += double(s) * double(s);
	}
	const float rms = float(std::sqrt(sumSq / double(pcm.size())));
	if (peak > 1e-4f && rms > 1e-5f) {
		// Target ~0.12 RMS (-18 dBFS) capped so peaks stay <= 0.92
		const float targetGain = std::min(0.14f / rms, 0.92f / peak);
		const float gain = std::clamp(targetGain, 0.5f, 8.0f);
		for (float &s : pcm) {
			s = std::clamp(s * gain, -0.98f, 0.98f);
		}
	}
	// Pad 250ms silence before & after so Whisper never truncates boundary words
	constexpr size_t kPad = size_t(kTargetSampleRate / 4);
	std::vector<float> padded(kPad + pcm.size() + kPad, 0.0f);
	std::memcpy(padded.data() + kPad, pcm.data(), pcm.size() * sizeof(float));
	pcm.swap(padded);
}

[[nodiscard]] QString RunWhisperOnPcm(
		const QString &modelPath,
		const QString &langCode,
		bool wantGpu,
		std::vector<float> pcm,
		QString *errorOut) {
	if (pcm.empty()) {
		if (errorOut) *errorOut = u"No speech audio captured."_q;
		return QString();
	}
	PreprocessSpeechPcm(pcm);

#ifndef XOGRAM_WHISPER_VULKAN
	wantGpu = false;
#endif

	auto &eng = Engine();
	std::lock_guard<std::mutex> lock(eng.mutex);

	if (!eng.ctx || eng.loadedModel != modelPath || eng.loadedUseGpu != wantGpu) {
		if (eng.ctx) {
			whisper_free(eng.ctx);
			eng.ctx = nullptr;
		}
		const auto pathUtf8 = modelPath.toUtf8();
		bool usedGpu = false;
		if (wantGpu) {
			auto cparams = whisper_context_default_params();
			cparams.use_gpu = true;
			cparams.flash_attn = true;
			eng.ctx = whisper_init_from_file_with_params(pathUtf8.constData(), cparams);
			if (eng.ctx) {
				usedGpu = true;
			}
		}
		if (!eng.ctx) {
			// Safe automatic CPU fallback if Vulkan device is unavailable or init failed.
			auto cparams = whisper_context_default_params();
			cparams.use_gpu = false;
			eng.ctx = whisper_init_from_file_with_params(pathUtf8.constData(), cparams);
		}
		if (!eng.ctx) {
			if (errorOut) *errorOut = u"Failed to load local Whisper model."_q;
			return QString();
		}
		eng.loadedModel = modelPath;
		eng.loadedUseGpu = wantGpu;
		eng.actualGpuActive = usedGpu;
	}

	auto wparams = whisper_full_default_params(WHISPER_SAMPLING_BEAM_SEARCH);
	wparams.n_threads = std::clamp(QThread::idealThreadCount() - 1, 2, 8);
	wparams.beam_search.beam_size = 2;
	wparams.beam_search.patience = -1.0f;
	wparams.temperature = 0.0f;
	wparams.temperature_inc = 0.2f;
	wparams.no_speech_thold = 0.55f;
	wparams.entropy_thold = 2.4f;
	wparams.translate = false;
	const QByteArray langUtf8 = (langCode.isEmpty() ? u"auto"_q : langCode).toUtf8();
	wparams.language = langUtf8.constData();
	wparams.print_realtime = false;
	wparams.print_progress = false;
	wparams.print_timestamps = false;
	wparams.print_special = false;
	wparams.no_timestamps = true;
	wparams.suppress_blank = true;
	wparams.suppress_nst = true;

	if (whisper_full(eng.ctx, wparams, pcm.data(), int(pcm.size())) != 0) {
		if (errorOut) *errorOut = u"Local Whisper transcription failed."_q;
		return QString();
	}

	QString result;
	const int nSeg = whisper_full_n_segments(eng.ctx);
	for (int i = 0; i < nSeg; ++i) {
		const char *seg = whisper_full_get_segment_text(eng.ctx, i);
		if (seg) {
			result += QString::fromUtf8(seg);
		}
	}
	result = result.trimmed();
	if (result.isEmpty()) {
		if (errorOut) *errorOut = u"No speech recognized."_q;
	}
	return result;
}

void EnsureModelThenRun(
		int tier,
		Fn<void(QString stageText, int progressPct)> onProgress,
		Fn<void(QString modelPath, QString error)> onReady) {
	const auto &spec = SpecForTier(tier);
	const auto existing = ModelPathForTier(tier);
	if (QFileInfo::exists(existing) && QFileInfo(existing).size() >= spec.minBytes) {
		onReady(existing, QString());
		return;
	}

	const auto destPath = UserModelPath(tier);
	if (onProgress) {
		onProgress(
			u"Downloading %1 (%2, once)…"_q
				.arg(QString::fromLatin1(spec.label))
				.arg(QString::fromLatin1(spec.sizeLabel)),
			0);
	}

	auto *nam = new QNetworkAccessManager();
	QNetworkRequest req{ QUrl(QString::fromLatin1(spec.url)) };
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	req.setHeader(QNetworkRequest::UserAgentHeader, u"xogram/7.5.4"_q);

	QNetworkReply *reply = nam->get(req);
	auto file = std::make_shared<QSaveFile>(destPath);
	if (!file->open(QIODevice::WriteOnly)) {
		reply->abort();
		reply->deleteLater();
		nam->deleteLater();
		onReady(QString(), u"Cannot write speech model to disk."_q);
		return;
	}

	QObject::connect(reply, &QNetworkReply::readyRead, [reply, file] {
		file->write(reply->readAll());
	});
	QObject::connect(reply, &QNetworkReply::downloadProgress, [onProgress](qint64 rx, qint64 total) {
		if (onProgress && total > 0) {
			const int pct = std::clamp(int((rx * 100) / total), 0, 99);
			onProgress(u"Downloading speech model… %1%"_q.arg(pct), pct);
		}
	});
	QObject::connect(reply, &QNetworkReply::finished, [reply, nam, file, destPath, onReady] {
		file->write(reply->readAll());
		const bool ok = (reply->error() == QNetworkReply::NoError);
		const auto errStr = reply->errorString();
		reply->deleteLater();
		nam->deleteLater();
		if (!ok) {
			file->cancelWriting();
			onReady(QString(), u"Model download failed: %1"_q.arg(errStr));
			return;
		}
		if (!file->commit()) {
			onReady(QString(), u"Failed to save speech model."_q);
			return;
		}
		onReady(destPath, QString());
	});
}

// ============================================================================
// Telegram Native TinyASR + TinyLID Engine (lightweight Rust/ONNX on-device)
// ============================================================================
[[nodiscard]] Main::Session *ActiveSpeechSession() {
	auto &catalog = Core::App().speechCatalog();
	if (const auto src = catalog.source()) {
		return src;
	}
	const auto account = Core::App().domain().maybeProductionAccount();
	return account ? account->maybeSession() : nullptr;
}

[[nodiscard]] bool TinyAsrCatalogReady(Main::Session **sessionOut = nullptr) {
	const auto session = ActiveSpeechSession();
	if (sessionOut) *sessionOut = session;
	if (!session) return false;
	const auto &catalog = Core::App().speechCatalog();
	return catalog.supported(session) && !catalog.list().models.empty();
}

[[nodiscard]] std::optional<Speech::Route> PickFallbackTinyAsrRoute(
		const Speech::Catalog &catalog,
		const Speech::Store &store,
		const QString &preferredLang) {
	const auto makeForBase = [&](const QString &base) -> std::optional<Speech::Route> {
		if (base.isEmpty()) return std::nullopt;
		if (const auto model = catalog.model(base)) {
			return Speech::Route{ .key = model->key, .bases = { base } };
		}
		return std::nullopt;
	};
	if (!preferredLang.isEmpty() && preferredLang != u"auto"_q) {
		if (auto r = makeForBase(preferredLang)) return r;
	}
	if (auto r = makeForBase(Speech::RememberedLanguage())) {
		if (store.downloaded(r->key)) return r;
	}
	for (const auto &lang : Speech::EnabledLanguages()) {
		if (auto r = makeForBase(lang)) return r;
	}
	for (const auto &cand : { u"ru"_q, u"en"_q, u"uk"_q }) {
		if (auto r = makeForBase(cand)) {
			if (store.downloaded(r->key)) return r;
		}
	}
	for (const auto &model : catalog.list().models) {
		if (store.downloaded(model.key) && !model.bases.empty()) {
			return Speech::Route{ .key = model.key, .bases = { model.bases.front() } };
		}
	}
	for (const auto &cand : { u"ru"_q, u"en"_q }) {
		if (auto r = makeForBase(cand)) return r;
	}
	if (!catalog.list().models.empty()) {
		const auto &first = catalog.list().models.front();
		return Speech::Route{ .key = first.key, .bases = first.bases };
	}
	return std::nullopt;
}

void RunTinyAsrWithRoute(
		not_null<Main::Session*> session,
		Speech::Route route,
		std::vector<float> pcm,
		Fn<void(QString stageText, int progressPct)> onProgress,
		Fn<void(QString text, QString error)> onDone,
		Fn<void()> onFallback) {
	auto &catalog = Core::App().speechCatalog();
	auto &store = catalog.store();
	const auto codes = Speech::Joined(Speech::Codes(route));
	const auto routeKey = route.key;
	const auto weakSession = base::make_weak(session);
	auto pcmShared = std::make_shared<std::vector<float>>(std::move(pcm));

	auto startRecognize = [=] {
		const auto strongSession = weakSession.get();
		if (!strongSession) {
			if (onFallback) onFallback();
			return;
		}
		auto &st = Core::App().speechCatalog().store();
		st.acquireRecognizer(strongSession, routeKey, [=](std::shared_ptr<const tinyasr_models> models) mutable {
			if (!models) {
				if (onFallback) {
					onFallback();
				} else if (onDone) {
					onDone(QString(), u"Не удалось загрузить модель Telegram TinyASR."_q);
				}
				return;
			}
			if (onProgress) {
				onProgress(u"Расшифровываем (Telegram TinyASR)…"_q, -1);
			}
			crl::async([models = std::move(models), codes, pcmShared, onDone]() mutable {
				// 160ms lead silence padding (matching Speech::Transcriber) for crisp first word.
				constexpr size_t kLead = size_t(160 * (kTargetSampleRate / 1000));
				std::vector<float> padded(kLead + pcmShared->size(), 0.0f);
				if (!pcmShared->empty()) {
					std::memcpy(padded.data() + kLead, pcmShared->data(), pcmShared->size() * sizeof(float));
				}
				auto pass = Speech::RecognitionFile(std::move(models), padded, codes);
				QString text;
				QString err;
				if (!pass.valid()) {
					err = u"Ошибка запуска Telegram TinyASR."_q;
				} else {
					while (true) {
						const auto words = pass.next();
						if (words.isNull()) break;
						const auto units = Speech::ParseUnits(QJsonDocument::fromJson(words).array());
						for (const auto &unit : units) {
							if (!text.isEmpty() && !unit.join) {
								text.append(QLatin1Char(' '));
							}
							text.append(unit.text);
						}
					}
					text = text.trimmed();
					if (text.isEmpty()) {
						err = u"Речь не распознана."_q;
					}
				}
				crl::on_main([=] {
					if (onDone) onDone(text, err);
				});
			});
		});
	};

	if (store.downloaded(routeKey)) {
		startRecognize();
		return;
	}

	if (onProgress) {
		onProgress(u"Скачиваем модель Telegram TinyASR (один раз)…"_q, 0);
	}
	auto progressLife = std::make_shared<rpl::lifetime>();
	if (onProgress) {
		store.progressValue(routeKey) | rpl::on_next([=](Speech::Progress prog) {
			if (prog.total > 0) {
				const int pct = std::clamp(int((prog.ready * 100) / prog.total), 0, 99);
				onProgress(u"Скачиваем модель Telegram TinyASR… %1%"_q.arg(pct), pct);
			}
		}, *progressLife);
	}
	store.download(session, routeKey, [=, progressLife = std::move(progressLife)](bool ok) mutable {
		progressLife->destroy();
		if (!ok) {
			if (onFallback) {
				onFallback();
			} else if (onDone) {
				onDone(QString(), u"Не удалось скачать модель Telegram TinyASR."_q);
			}
			return;
		}
		startRecognize();
	});
}

void TryTranscribePcmWithTinyAsr(
		std::vector<float> pcm,
		const QString &langPref,
		Fn<void(QString stageText, int progressPct)> onProgress,
		Fn<void(QString text, QString error)> onDone,
		Fn<void()> onFallback) {
	Main::Session *session = nullptr;
	if (!TinyAsrCatalogReady(&session) || !session || pcm.empty()) {
		if (onFallback) onFallback();
		return;
	}
	auto &catalog = Core::App().speechCatalog();
	auto &store = catalog.store();

	// Explicit language configured (ru / en / uk) -> direct route without tinylid pass!
	if (!langPref.isEmpty() && langPref != u"auto"_q) {
		if (const auto route = PickFallbackTinyAsrRoute(catalog, store, langPref)) {
			RunTinyAsrWithRoute(session, *route, std::move(pcm), std::move(onProgress), std::move(onDone), std::move(onFallback));
			return;
		}
	}

	// Auto-detect language via Telegram's native tinylid when available!
	const auto weakSession = base::make_weak(session);
	auto pcmShared = std::make_shared<std::vector<float>>(std::move(pcm));
	store.acquireLanguageIdentifier(session, [=](std::shared_ptr<const TinylidModel> identifier) mutable {
		const auto strongSession = weakSession.get();
		if (!strongSession) {
			if (onFallback) onFallback();
			return;
		}
		if (!identifier) {
			auto &cat = Core::App().speechCatalog();
			if (const auto route = PickFallbackTinyAsrRoute(cat, cat.store(), langPref)) {
				RunTinyAsrWithRoute(strongSession, *route, std::move(*pcmShared), onProgress, onDone, onFallback);
			} else if (onFallback) {
				onFallback();
			}
			return;
		}
		crl::async([=, identifier = std::move(identifier)]() mutable {
			constexpr size_t kMaxLid = 90 * kTargetSampleRate;
			const size_t n = std::min(pcmShared->size(), kMaxLid);
			std::vector<int16> s16(n);
			for (size_t i = 0; i < n; ++i) {
				s16[i] = int16(std::clamp(std::lround((*pcmShared)[i] * 32767.0f), -32768L, 32767L));
			}
			const auto speech = Speech::SpeechOnly(gsl::make_span(s16.data(), s16.size()));
			auto labels = Speech::LanguageLabels(identifier.get());
			std::vector<float> probs;
			if (Speech::FinalCheckDue(int(speech.size()) / (kTargetSampleRate / 1000))) {
				probs = Speech::IdentifyLanguage(identifier.get(), speech, QByteArray());
			}
			crl::on_main([=, labels = std::move(labels), probs = std::move(probs)]() mutable {
				const auto s2 = weakSession.get();
				if (!s2) {
					if (onFallback) onFallback();
					return;
				}
				auto &cat = Core::App().speechCatalog();
				auto &st = cat.store();
				auto route = Speech::RecordedRoute(
					cat.list(),
					[&](const QString &k) { return st.downloaded(k); },
					labels,
					probs);
				if (!route) {
					route = PickFallbackTinyAsrRoute(cat, st, langPref);
				}
				if (!route) {
					if (onFallback) onFallback();
					return;
				}
				RunTinyAsrWithRoute(s2, *route, std::move(*pcmShared), onProgress, onDone, onFallback);
			});
		});
	});
}

void RunWhisperFallbackFromPcm(
		std::vector<float> pcm,
		int tier,
		const QString &lang,
		bool wantGpu,
		Fn<void(QString stageText, int progressPct)> onProgress,
		Fn<void(QString text, QString error)> onDone) {
	auto pcmShared = std::make_shared<std::vector<float>>(std::move(pcm));
	EnsureModelThenRun(tier, onProgress, [=](QString modelPath, QString err) {
		if (!err.isEmpty()) {
			if (onDone) onDone(QString(), err);
			return;
		}
		if (onProgress) {
			onProgress(
				wantGpu && HasVulkanSupport()
					? u"Transcribing on GPU (Vulkan)…"_q
					: u"Transcribing locally (Whisper)…"_q,
				-1);
		}
		crl::async([=] {
			QString runErr;
			QString text = RunWhisperOnPcm(modelPath, lang, wantGpu, *pcmShared, &runErr);
			crl::on_main([=] {
				if (onDone) onDone(text, runErr);
			});
		});
	});
}

} // namespace

QString ModelPathForTier(int tier) {
	const auto &spec = SpecForTier(tier);
	const auto userPath = UserModelPath(tier);
	if (QFileInfo::exists(userPath) && QFileInfo(userPath).size() >= spec.minBytes) {
		return userPath;
	}
	const auto bundled = BundledModelPath(tier);
	if (QFileInfo::exists(bundled) && QFileInfo(bundled).size() >= spec.minBytes) {
		return bundled;
	}
	return userPath;
}

QString ModelLabelForTier(int tier) {
	return QString::fromLatin1(SpecForTier(tier).label);
}

bool HasVulkanSupport() {
#ifdef XOGRAM_WHISPER_VULKAN
	return true;
#else
	return false;
#endif
}

bool IsTinyAsrAvailable() {
	return TinyAsrCatalogReady();
}

QString ActiveEngineSummary() {
	const auto &vui = Xogram::Appearance::Current().voiceUi;
	if (vui.speechEngine == Xogram::Appearance::SpeechEngine::TinyAsr) {
		if (TinyAsrCatalogReady()) {
			return u"TinyASR"_q;
		}
		return u"TinyASR → Whisper"_q;
	}
	return u"Whisper"_q;
}

QString BackendLabel() {
	const auto &vui = Xogram::Appearance::Current().voiceUi;
	if (vui.speechEngine == Xogram::Appearance::SpeechEngine::TinyAsr) {
		if (TinyAsrCatalogReady()) {
			return u"Telegram TinyASR (Rust · ONNX)"_q;
		}
		return u"Telegram TinyASR (ожидание каталога / Whisper фолбэк)"_q;
	}
#ifdef XOGRAM_WHISPER_VULKAN
	if (vui.whisperUseGpu) {
		return u"Whisper.cpp · Vulkan GPU"_q;
	}
#endif
	return u"Whisper.cpp · CPU (AVX2)"_q;
}

QString ModelPath() {
	return ModelPathForTier(ActiveTier());
}

bool IsModelInstalledForTier(int tier) {
	const auto p = ModelPathForTier(tier);
	return QFileInfo::exists(p) && QFileInfo(p).size() >= SpecForTier(tier).minBytes;
}

bool IsModelInstalled() {
	const auto &vui = Xogram::Appearance::Current().voiceUi;
	if (vui.speechEngine == Xogram::Appearance::SpeechEngine::TinyAsr && TinyAsrCatalogReady()) {
		return true;
	}
	return IsModelInstalledForTier(ActiveTier());
}

void DownloadModelForTier(
		int tier,
		Fn<void(QString stageText, int progressPct)> onProgress,
		Fn<void(bool ok, QString error)> onDone) {
	EnsureModelThenRun(tier, std::move(onProgress), [=](QString, QString err) {
		if (onDone) {
			onDone(err.isEmpty(), err);
		}
	});
}

void TranscribeBytes(
		QByteArray audioBytes,
		Fn<void(QString stageText, int progressPct)> onProgress,
		Fn<void(QString text, QString error)> onDone) {
	const int tier = ActiveTier();
	const auto &vui = Xogram::Appearance::Current().voiceUi;
	const QString lang = vui.whisperLanguage;
	const bool wantGpu = vui.whisperUseGpu;
	const bool useTinyAsr = (vui.speechEngine == Xogram::Appearance::SpeechEngine::TinyAsr);

	if (useTinyAsr && TinyAsrCatalogReady()) {
		if (onProgress) onProgress(u"Декодируем аудио…"_q, -1);
		crl::async([=] {
			std::vector<float> pcm;
			QString decErr;
			const bool decoded = DecodeBytesTo16kMono(audioBytes, pcm, &decErr);
			crl::on_main([=, pcm = std::move(pcm)]() mutable {
				if (!decoded || pcm.empty()) {
					if (onDone) onDone(QString(), decErr.isEmpty() ? u"Recorded audio is empty."_q : decErr);
					return;
				}
				auto fallbackPcm = pcm;
				TryTranscribePcmWithTinyAsr(
					std::move(pcm),
					lang,
					onProgress,
					onDone,
					[=, fallbackPcm = std::move(fallbackPcm)]() mutable {
						RunWhisperFallbackFromPcm(std::move(fallbackPcm), tier, lang, wantGpu, onProgress, onDone);
					});
			});
		});
		return;
	}

	EnsureModelThenRun(tier, onProgress, [=](QString modelPath, QString err) {
		if (!err.isEmpty()) {
			if (onDone) onDone(QString(), err);
			return;
		}
		if (onProgress) {
			onProgress(
				wantGpu && HasVulkanSupport()
					? u"Transcribing on GPU (Vulkan)…"_q
					: u"Transcribing locally…"_q,
				-1);
		}
		crl::async([=] {
			std::vector<float> pcm;
			QString decErr;
			QString text;
			if (DecodeBytesTo16kMono(audioBytes, pcm, &decErr)) {
				text = RunWhisperOnPcm(modelPath, lang, wantGpu, std::move(pcm), &decErr);
			}
			crl::on_main([=] {
				if (onDone) onDone(text, decErr);
			});
		});
	});
}

void TranscribeFile(
		const QString &filePath,
		Fn<void(QString stageText, int progressPct)> onProgress,
		Fn<void(QString text, QString error)> onDone) {
	const int tier = ActiveTier();
	const auto &vui = Xogram::Appearance::Current().voiceUi;
	const QString lang = vui.whisperLanguage;
	const bool wantGpu = vui.whisperUseGpu;
	const bool useTinyAsr = (vui.speechEngine == Xogram::Appearance::SpeechEngine::TinyAsr);

	if (useTinyAsr && TinyAsrCatalogReady()) {
		if (onProgress) onProgress(u"Декодируем аудиофайл…"_q, -1);
		crl::async([=] {
			std::vector<float> pcm;
			QString decErr;
			const bool decoded = DecodeFileTo16kMono(filePath, pcm, &decErr);
			crl::on_main([=, pcm = std::move(pcm)]() mutable {
				if (!decoded || pcm.empty()) {
					if (onDone) onDone(QString(), decErr.isEmpty() ? u"Failed to open audio file."_q : decErr);
					return;
				}
				auto fallbackPcm = pcm;
				TryTranscribePcmWithTinyAsr(
					std::move(pcm),
					lang,
					onProgress,
					onDone,
					[=, fallbackPcm = std::move(fallbackPcm)]() mutable {
						RunWhisperFallbackFromPcm(std::move(fallbackPcm), tier, lang, wantGpu, onProgress, onDone);
					});
			});
		});
		return;
	}

	EnsureModelThenRun(tier, onProgress, [=](QString modelPath, QString err) {
		if (!err.isEmpty()) {
			if (onDone) onDone(QString(), err);
			return;
		}
		if (onProgress) {
			onProgress(
				wantGpu && HasVulkanSupport()
					? u"Transcribing on GPU (Vulkan)…"_q
					: u"Transcribing locally…"_q,
				-1);
		}
		crl::async([=] {
			std::vector<float> pcm;
			QString decErr;
			QString text;
			if (DecodeFileTo16kMono(filePath, pcm, &decErr)) {
				text = RunWhisperOnPcm(modelPath, lang, wantGpu, std::move(pcm), &decErr);
			}
			crl::on_main([=] {
				if (onDone) onDone(text, decErr);
			});
		});
	});
}

} // namespace Xogram::LocalWhisper
