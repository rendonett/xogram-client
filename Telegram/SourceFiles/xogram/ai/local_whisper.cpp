// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/ai/local_whisper.h"

#include "base/debug_log.h"
#include "core/application.h"

#include <whisper.h>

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
#include <cstring>
#include <mutex>
#include <vector>

namespace Xogram::LocalWhisper {
namespace {

constexpr auto kModelFileName = "ggml-base-q5_1.bin";
constexpr auto kModelUrl =
	"https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-base-q5_1.bin";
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
};

WhisperEngineState &Engine() {
	static WhisperEngineState s;
	return s;
}

[[nodiscard]] QString UserModelPath() {
	const auto dir = cWorkingDir() + u"xogram/models"_q;
	QDir().mkpath(dir);
	return dir + '/' + QString::fromLatin1(kModelFileName);
}

[[nodiscard]] QString BundledModelPath() {
	const auto exeDir = QCoreApplication::applicationDirPath();
	return QDir::cleanPath(
		exeDir + u"/../share/xogram/models/"_q + QString::fromLatin1(kModelFileName));
}

[[nodiscard]] QString RunWhisperOnPcm(
		const QString &modelPath,
		const std::vector<float> &pcm,
		QString *errorOut) {
	if (pcm.empty()) {
		if (errorOut) *errorOut = u"No speech audio captured."_q;
		return QString();
	}
	auto &eng = Engine();
	std::lock_guard<std::mutex> lock(eng.mutex);

	if (!eng.ctx || eng.loadedModel != modelPath) {
		if (eng.ctx) {
			whisper_free(eng.ctx);
			eng.ctx = nullptr;
		}
		auto cparams = whisper_context_default_params();
		cparams.use_gpu = false;
		const auto pathUtf8 = modelPath.toUtf8();
		eng.ctx = whisper_init_from_file_with_params(pathUtf8.constData(), cparams);
		if (!eng.ctx) {
			if (errorOut) *errorOut = u"Failed to load local Whisper model."_q;
			return QString();
		}
		eng.loadedModel = modelPath;
	}

	auto wparams = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
	wparams.n_threads = std::clamp(QThread::idealThreadCount() - 1, 2, 6);
	wparams.translate = false;
	wparams.language = "auto";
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
		Fn<void(QString stageText, int progressPct)> onProgress,
		Fn<void(QString modelPath, QString error)> onReady) {
	const auto existing = ModelPath();
	if (QFileInfo::exists(existing) && QFileInfo(existing).size() > 10 * 1024 * 1024) {
		onReady(existing, QString());
		return;
	}

	const auto destPath = UserModelPath();
	if (onProgress) {
		onProgress(u"Downloading offline speech model (57 MB, once)…"_q, 0);
	}

	auto *nam = new QNetworkAccessManager();
	QNetworkRequest req(QUrl(QString::fromLatin1(kModelUrl)));
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	req.setHeader(QNetworkRequest::UserAgentHeader, u"xogram/7.4.7"_q);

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
			onProgress(u"Downloading offline speech model… %1%"_q.arg(pct), pct);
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

} // namespace

QString ModelPath() {
	const auto bundled = BundledModelPath();
	if (QFileInfo::exists(bundled) && QFileInfo(bundled).size() > 10 * 1024 * 1024) {
		return bundled;
	}
	return UserModelPath();
}

bool IsModelInstalled() {
	const auto p = ModelPath();
	return QFileInfo::exists(p) && QFileInfo(p).size() > 10 * 1024 * 1024;
}

void TranscribeBytes(
		QByteArray audioBytes,
		Fn<void(QString stageText, int progressPct)> onProgress,
		Fn<void(QString text, QString error)> onDone) {
	EnsureModelThenRun(onProgress, [=](QString modelPath, QString err) {
		if (!err.isEmpty()) {
			if (onDone) onDone(QString(), err);
			return;
		}
		if (onProgress) {
			onProgress(u"Transcribing locally…"_q, -1);
		}
		crl::async([=] {
			std::vector<float> pcm;
			QString decErr;
			QString text;
			if (DecodeBytesTo16kMono(audioBytes, pcm, &decErr)) {
				text = RunWhisperOnPcm(modelPath, pcm, &decErr);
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
	EnsureModelThenRun(onProgress, [=](QString modelPath, QString err) {
		if (!err.isEmpty()) {
			if (onDone) onDone(QString(), err);
			return;
		}
		if (onProgress) {
			onProgress(u"Transcribing locally…"_q, -1);
		}
		crl::async([=] {
			std::vector<float> pcm;
			QString decErr;
			QString text;
			if (DecodeFileTo16kMono(filePath, pcm, &decErr)) {
				text = RunWhisperOnPcm(modelPath, pcm, &decErr);
			}
			crl::on_main([=] {
				if (onDone) onDone(text, decErr);
			});
		});
	});
}

} // namespace Xogram::LocalWhisper
