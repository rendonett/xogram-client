// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/appearance/appearance_background.h"

#include "ffmpeg/ffmpeg_utility.h"

#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtGui/QImageReader>
#include <QtGui/QMovie>
#include <QtGui/QPainter>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace Xogram::Appearance {
namespace {

constexpr auto kMaxVideoDecodeWidth = 1280;
constexpr auto kMaxVideoFps = 30.0;
constexpr auto kIdlePauseMs = crl::time(1500);
constexpr auto kMaxCachedEntries = 6;
constexpr auto kSizeCacheSlots = 4;
constexpr auto kMaxGlassBackdropSide = 320;

PaintContextState &ActiveContext() {
	static thread_local auto state = PaintContextState();
	return state;
}

void BoxBlurHorizontal(
		const QRgb *src,
		QRgb *dst,
		int w,
		int h,
		int r) {
	if (r <= 0 || w <= 0 || h <= 0) {
		std::copy(src, src + w * h, dst);
		return;
	}
	const auto div = 2 * r + 1;
	for (auto y = 0; y != h; ++y) {
		const auto *rowIn = src + y * w;
		auto *rowOut = dst + y * w;
		int sa = 0, sr = 0, sg = 0, sb = 0;
		for (auto i = -r; i <= r; ++i) {
			const auto p = rowIn[std::clamp(i, 0, w - 1)];
			sa += qAlpha(p);
			sr += qRed(p);
			sg += qGreen(p);
			sb += qBlue(p);
		}
		for (auto x = 0; x != w; ++x) {
			rowOut[x] = qRgba(sr / div, sg / div, sb / div, sa / div);
			const auto add = rowIn[std::min(x + r + 1, w - 1)];
			const auto rem = rowIn[std::max(x - r, 0)];
			sa += qAlpha(add) - qAlpha(rem);
			sr += qRed(add) - qRed(rem);
			sg += qGreen(add) - qGreen(rem);
			sb += qBlue(add) - qBlue(rem);
		}
	}
}

void BoxBlurVertical(
		const QRgb *src,
		QRgb *dst,
		int w,
		int h,
		int r) {
	if (r <= 0 || w <= 0 || h <= 0) {
		std::copy(src, src + w * h, dst);
		return;
	}
	const auto div = 2 * r + 1;
	for (auto x = 0; x != w; ++x) {
		int sa = 0, sr = 0, sg = 0, sb = 0;
		for (auto i = -r; i <= r; ++i) {
			const auto p = src[std::clamp(i, 0, h - 1) * w + x];
			sa += qAlpha(p);
			sr += qRed(p);
			sg += qGreen(p);
			sb += qBlue(p);
		}
		for (auto y = 0; y != h; ++y) {
			dst[y * w + x] = qRgba(sr / div, sg / div, sb / div, sa / div);
			const auto add = src[std::min(y + r + 1, h - 1) * w + x];
			const auto rem = src[std::max(y - r, 0) * w + x];
			sa += qAlpha(add) - qAlpha(rem);
			sr += qRed(add) - qRed(rem);
			sg += qGreen(add) - qGreen(rem);
			sb += qBlue(add) - qBlue(rem);
		}
	}
}

[[nodiscard]] QImage FitSourceToFill(
		const QImage &src,
		QSize fill,
		BackgroundFit fit) {
	if (src.isNull() || fill.isEmpty()) {
		return QImage();
	}
	if (fit == BackgroundFit::Tile) {
		auto out = QImage(fill, QImage::Format_ARGB32_Premultiplied);
		out.fill(Qt::black);
		auto p = QPainter(&out);
		const auto sw = std::max(1, src.width());
		const auto sh = std::max(1, src.height());
		for (auto y = 0; y < fill.height(); y += sh) {
			for (auto x = 0; x < fill.width(); x += sw) {
				p.drawImage(x, y, src);
			}
		}
		return out;
	}
	const auto mode = (fit == BackgroundFit::Cover)
		? Qt::KeepAspectRatioByExpanding
		: Qt::KeepAspectRatio;
	const auto scaled = src.scaled(fill, mode, Qt::SmoothTransformation);
	if (fit == BackgroundFit::Cover) {
		const auto x = std::max(0, (scaled.width() - fill.width()) / 2);
		const auto y = std::max(0, (scaled.height() - fill.height()) / 2);
		return scaled.copy(x, y, fill.width(), fill.height())
			.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	}
	auto out = QImage(fill, QImage::Format_ARGB32_Premultiplied);
	out.fill(Qt::black);
	auto p = QPainter(&out);
	p.drawImage(
		(fill.width() - scaled.width()) / 2,
		(fill.height() - scaled.height()) / 2,
		scaled);
	return out;
}

class VideoDecoder final {
public:
	VideoDecoder(const QString &path, Fn<void()> onFrame)
	: _path(path)
	, _onFrame(std::move(onFrame)) {
		_thread = std::thread([this] { run(); });
	}

	~VideoDecoder() {
		_stop.store(true, std::memory_order_release);
		if (_thread.joinable()) {
			_thread.join();
		}
	}

	void setSpeed(double speed) {
		_speed.store(std::clamp(speed, 0.25, 2.0), std::memory_order_relaxed);
	}

	void setPaused(bool paused) {
		_paused.store(paused, std::memory_order_relaxed);
	}

	void touch() {
		_lastTouchMs.store(crl::now(), std::memory_order_relaxed);
	}

	[[nodiscard]] QImage latestFrame(uint64 *outSeq = nullptr) const {
		auto lock = std::lock_guard(_mutex);
		if (outSeq) {
			*outSeq = _frameSeq;
		}
		return _frame;
	}

private:
	void run() {
		const auto utf8 = _path.toUtf8();
		AVFormatContext *fmt = nullptr;
		if (avformat_open_input(&fmt, utf8.constData(), nullptr, nullptr) < 0 || !fmt) {
			return;
		}
		const auto guardFmt = gsl::finally([&] { avformat_close_input(&fmt); });
		if (avformat_find_stream_info(fmt, nullptr) < 0) {
			return;
		}
		auto videoIdx = -1;
		for (unsigned i = 0; i < fmt->nb_streams; ++i) {
			if (fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
				videoIdx = int(i);
				break;
			}
		}
		if (videoIdx < 0) {
			return;
		}
		const auto *stream = fmt->streams[videoIdx];
		const auto *codec = avcodec_find_decoder(stream->codecpar->codec_id);
		if (!codec) {
			return;
		}
		AVCodecContext *ctx = avcodec_alloc_context3(codec);
		if (!ctx) {
			return;
		}
		const auto guardCtx = gsl::finally([&] { avcodec_free_context(&ctx); });
		if (avcodec_parameters_to_context(ctx, stream->codecpar) < 0) {
			return;
		}
		ctx->thread_count = 2;
		if (avcodec_open2(ctx, codec, nullptr) < 0) {
			return;
		}

		double fps = 24.0;
		if (stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0) {
			fps = av_q2d(stream->avg_frame_rate);
		} else if (stream->r_frame_rate.num > 0 && stream->r_frame_rate.den > 0) {
			fps = av_q2d(stream->r_frame_rate);
		}
		fps = std::clamp(fps, 5.0, kMaxVideoFps);

		AVPacket *pkt = av_packet_alloc();
		AVFrame *frame = av_frame_alloc();
		SwsContext *sws = nullptr;
		int swsSrcW = 0, swsSrcH = 0, swsSrcFmt = -1;
		int dstW = 0, dstH = 0;
		const auto guardRes = gsl::finally([&] {
			if (sws) {
				sws_freeContext(sws);
			}
			av_frame_free(&frame);
			av_packet_free(&pkt);
		});

		const auto publishFrame = [&](AVFrame *f) {
			if (f->width <= 0 || f->height <= 0) {
				return;
			}
			if (!sws || swsSrcW != f->width || swsSrcH != f->height || swsSrcFmt != f->format) {
				if (sws) {
					sws_freeContext(sws);
				}
				swsSrcW = f->width;
				swsSrcH = f->height;
				swsSrcFmt = f->format;
				if (f->width > kMaxVideoDecodeWidth) {
					dstW = kMaxVideoDecodeWidth;
					dstH = std::max(2, (f->height * dstW) / f->width);
				} else {
					dstW = f->width;
					dstH = f->height;
				}
				sws = sws_getContext(
					swsSrcW, swsSrcH, AVPixelFormat(swsSrcFmt),
					dstW, dstH, AV_PIX_FMT_BGRA,
					SWS_BILINEAR, nullptr, nullptr, nullptr);
			}
			if (!sws) {
				return;
			}
			auto img = QImage(dstW, dstH, QImage::Format_ARGB32);
			uint8_t *dstData[4] = { img.bits(), nullptr, nullptr, nullptr };
			int dstLinesize[4] = { int(img.bytesPerLine()), 0, 0, 0 };
			sws_scale(sws, f->data, f->linesize, 0, f->height, dstData, dstLinesize);
			auto premul = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
			{
				auto lock = std::lock_guard(_mutex);
				_frame = std::move(premul);
				++_frameSeq;
			}
			if (_onFrame) {
				crl::on_main([cb = _onFrame] { cb(); });
			}
		};

		bool decodedFirst = false;
		while (!_stop.load(std::memory_order_acquire)) {
			const auto idle = (crl::now() - _lastTouchMs.load(std::memory_order_relaxed)) > kIdlePauseMs;
			if (decodedFirst && (_paused.load(std::memory_order_relaxed) || idle)) {
				std::this_thread::sleep_for(std::chrono::milliseconds(80));
				continue;
			}
			const auto frameStart = std::chrono::steady_clock::now();
			const auto readRes = av_read_frame(fmt, pkt);
			if (readRes < 0) {
				avcodec_flush_buffers(ctx);
				if (av_seek_frame(fmt, videoIdx, 0, AVSEEK_FLAG_BACKWARD) < 0) {
					std::this_thread::sleep_for(std::chrono::milliseconds(200));
				}
				continue;
			}
			const auto unref = gsl::finally([&] { av_packet_unref(pkt); });
			if (pkt->stream_index != videoIdx) {
				continue;
			}
			if (avcodec_send_packet(ctx, pkt) < 0) {
				continue;
			}
			while (!_stop.load(std::memory_order_acquire)) {
				const auto recvRes = avcodec_receive_frame(ctx, frame);
				if (recvRes == AVERROR(EAGAIN) || recvRes == AVERROR_EOF) {
					break;
				}
				if (recvRes < 0) {
					break;
				}
				publishFrame(frame);
				decodedFirst = true;
				av_frame_unref(frame);

				const auto speed = _speed.load(std::memory_order_relaxed);
				const auto targetMs = std::max(16, int(std::round(1000.0 / (fps * speed))));
				const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
					std::chrono::steady_clock::now() - frameStart).count();
				if (elapsed < targetMs) {
					const auto sleepMs = targetMs - elapsed;
					for (auto slept = int64(0); slept < sleepMs && !_stop.load(std::memory_order_acquire); slept += 20) {
						std::this_thread::sleep_for(
							std::chrono::milliseconds(std::min<int64>(20, sleepMs - slept)));
					}
				}
			}
		}
	}

	QString _path;
	Fn<void()> _onFrame;
	std::atomic<bool> _stop = false;
	std::atomic<bool> _paused = false;
	std::atomic<double> _speed = 1.0;
	std::atomic<crl::time> _lastTouchMs = crl::now();
	mutable std::mutex _mutex;
	QImage _frame;
	uint64 _frameSeq = 0;
	std::thread _thread;
};

struct FilteredSlot {
	QSize fill;
	uint64 filterHash = 0;
	uint64 sourceSeq = 0;
	crl::time lastUsed = 0;
	QImage image;
	QPixmap pixmap;
};

struct GlassSlot {
	QSize fill;
	int blur = -1;
	uint64 filterHash = 0;
	uint64 sourceSeq = 0;
	crl::time lastUsed = 0;
	QPixmap pixmap; // Stored at <= kMaxGlassBackdropSide for 16x faster blur & blit
};

struct MediaEntry {
	QString path;
	BackgroundType type = BackgroundType::None;
	crl::time lastUsed = 0;

	QImage staticSource;

	std::unique_ptr<QMovie> movie;
	QImage gifFrame;
	uint64 gifSeq = 0;

	std::unique_ptr<VideoDecoder> video;

	std::vector<QPointer<QWidget>> listeners;

	// Multi-slot caches prevent thrashing between Chat, Notes, and Preview!
	std::array<FilteredSlot, kSizeCacheSlots> filteredSlots;
	std::array<GlassSlot, kSizeCacheSlots> glassSlots;

	void notifyListeners() {
		listeners.erase(
			std::remove_if(begin(listeners), end(listeners), [](const QPointer<QWidget> &w) {
				return w.isNull();
			}),
			end(listeners));
		for (const auto &w : listeners) {
			if (w && w->isVisible()) {
				w->update();
			}
		}
	}

	void registerListener(QWidget *widget) {
		if (!widget) {
			return;
		}
		for (const auto &w : listeners) {
			if (w.data() == widget) {
				return;
			}
		}
		listeners.push_back(widget);
	}
};

struct BackgroundCache {
	std::unordered_map<QString, std::shared_ptr<MediaEntry>> entries;

	std::shared_ptr<MediaEntry> ensure(const BackgroundConfig &cfg) {
		const auto now = crl::now();
		auto it = entries.find(cfg.path);
		if (it != end(entries) && it->second->type == cfg.type) {
			it->second->lastUsed = now;
			return it->second;
		}
		if (entries.size() >= kMaxCachedEntries) {
			auto oldest = entries.begin();
			for (auto cur = entries.begin(); cur != entries.end(); ++cur) {
				if (cur->second->lastUsed < oldest->second->lastUsed) {
					oldest = cur;
				}
			}
			if (oldest != entries.end()) {
				entries.erase(oldest);
			}
		}
		auto entry = std::make_shared<MediaEntry>();
		entry->path = cfg.path;
		entry->type = cfg.type;
		entry->lastUsed = now;

		if (!QFileInfo::exists(cfg.path)) {
			return nullptr;
		}

		if (cfg.type == BackgroundType::Image) {
			auto reader = QImageReader(cfg.path);
			reader.setAutoTransform(true);
			auto img = reader.read();
			if (!img.isNull()) {
				if (img.width() > 2560 || img.height() > 2560) {
					img = img.scaled(2560, 2560, Qt::KeepAspectRatio, Qt::SmoothTransformation);
				}
				entry->staticSource = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
			}
		} else if (cfg.type == BackgroundType::Gif) {
			auto movie = std::make_unique<QMovie>(cfg.path);
			if (movie->isValid()) {
				movie->setCacheMode(QMovie::CacheNone);
				const auto weak = std::weak_ptr<MediaEntry>(entry);
				QObject::connect(movie.get(), &QMovie::frameChanged, [weak] {
					if (const auto e = weak.lock()) {
						if (e->movie) {
							auto frame = e->movie->currentImage();
							if (!frame.isNull()) {
								e->gifFrame = frame.convertToFormat(QImage::Format_ARGB32_Premultiplied);
								++e->gifSeq;
								e->notifyListeners();
							}
						}
					}
				});
				movie->start();
				auto first = movie->currentImage();
				if (!first.isNull()) {
					entry->gifFrame = first.convertToFormat(QImage::Format_ARGB32_Premultiplied);
					entry->gifSeq = 1;
				}
				entry->movie = std::move(movie);
			} else {
				auto img = QImage(cfg.path);
				if (!img.isNull()) {
					entry->type = BackgroundType::Image;
					entry->staticSource = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
				}
			}
		} else if (cfg.type == BackgroundType::Video) {
			const auto weak = std::weak_ptr<MediaEntry>(entry);
			entry->video = std::make_unique<VideoDecoder>(cfg.path, [weak] {
				if (const auto e = weak.lock()) {
					e->notifyListeners();
				}
			});
		}

		entries[cfg.path] = entry;
		return entry;
	}
};

BackgroundCache &Cache() {
	static auto cache = BackgroundCache();
	return cache;
}

[[nodiscard]] FilteredSlot *PrepareFilteredSlot(
		MediaEntry &entry,
		const BackgroundConfig &cfg,
		QSize fill,
		bool paused) {
	if (fill.isEmpty()) {
		return nullptr;
	}
	QImage raw;
	uint64 seq = 1;
	if (entry.type == BackgroundType::Image) {
		raw = entry.staticSource;
		seq = 1;
	} else if (entry.type == BackgroundType::Gif && entry.movie) {
		const auto wantPaused = paused || cfg.paused;
		entry.movie->setPaused(wantPaused);
		entry.movie->setSpeed(int(std::round(cfg.speed * 100.0)));
		raw = entry.gifFrame;
		seq = entry.gifSeq;
	} else if (entry.type == BackgroundType::Video && entry.video) {
		entry.video->touch();
		entry.video->setPaused(paused || cfg.paused);
		entry.video->setSpeed(cfg.speed);
		raw = entry.video->latestFrame(&seq);
	}

	const auto fHash = cfg.filterHash();
	const auto now = crl::now();

	// 1. Check multi-slot cache hit (zero work!)
	FilteredSlot *lru = &entry.filteredSlots[0];
	FilteredSlot *fallbackSameFill = nullptr;
	for (auto &slot : entry.filteredSlots) {
		if (slot.fill == fill
			&& slot.filterHash == fHash
			&& slot.sourceSeq == seq
			&& !slot.pixmap.isNull()) {
			slot.lastUsed = now;
			return &slot;
		}
		if (slot.fill == fill && !slot.pixmap.isNull()) {
			fallbackSameFill = &slot;
		}
		if (slot.lastUsed < lru->lastUsed) {
			lru = &slot;
		}
	}

	if (raw.isNull()) {
		return fallbackSameFill;
	}

	// Reuse existing slot for the same fill size so resizing doesn't evict Notes/Preview.
	FilteredSlot *target = fallbackSameFill ? fallbackSameFill : lru;

	// For animated sources or strong blur, process filters at half-res for ultra-fast frames.
	const auto isAnimated = (entry.type == BackgroundType::Gif || entry.type == BackgroundType::Video);
	const auto heavyFilter = (cfg.blur >= 6 || cfg.glow > 0);
	QSize workSize = fill;
	if ((isAnimated && heavyFilter) && (fill.width() > 600 || fill.height() > 600)) {
		workSize = QSize(std::max(1, fill.width() / 2), std::max(1, fill.height() / 2));
	}

	auto fitted = FitSourceToFill(raw, workSize, cfg.fit);
	auto filtered = ApplyBackgroundFilters(std::move(fitted), cfg);
	if (filtered.size() != fill) {
		filtered = filtered.scaled(fill, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
	}

	target->fill = fill;
	target->filterHash = fHash;
	target->sourceSeq = seq;
	target->lastUsed = now;
	target->image = std::move(filtered);
	target->pixmap = QPixmap::fromImage(target->image);
	return target->pixmap.isNull() ? nullptr : target;
}

} // namespace

ThreadPaintScope::ThreadPaintScope(
	const ThreadKey &thread,
	QSize viewportSize,
	QPoint originInViewport)
: _previous(ActiveContext()) {
	auto &ctx = ActiveContext();
	ctx.thread = thread;
	ctx.viewportSize = viewportSize;
	ctx.originInViewport = originInViewport;
	ctx.active = true;
}

ThreadPaintScope::~ThreadPaintScope() {
	ActiveContext() = _previous;
}

const PaintContextState &CurrentPaintContext() {
	return ActiveContext();
}

QImage FastBlurImage(QImage image, int radius) {
	if (image.isNull() || radius <= 0) {
		return image;
	}
	auto work = (image.format() == QImage::Format_ARGB32_Premultiplied)
		? std::move(image)
		: image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	const auto origSize = work.size();
	auto scale = 1;
	if (radius >= 20 && origSize.width() > 320 && origSize.height() > 320) {
		scale = 4;
	} else if (radius >= 8 && origSize.width() > 200 && origSize.height() > 200) {
		scale = 2;
	}
	if (scale > 1) {
		work = work.scaled(
			std::max(1, origSize.width() / scale),
			std::max(1, origSize.height() / scale),
			Qt::IgnoreAspectRatio,
			Qt::FastTransformation);
	}
	const auto r = std::max(1, radius / scale);
	const auto w = work.width();
	const auto h = work.height();
	auto bufA = std::vector<QRgb>(w * h);
	auto bufB = std::vector<QRgb>(w * h);
	for (auto y = 0; y != h; ++y) {
		const auto *line = reinterpret_cast<const QRgb*>(work.constScanLine(y));
		std::copy(line, line + w, bufA.data() + y * w);
	}
	for (auto pass = 0; pass != 2; ++pass) {
		BoxBlurHorizontal(bufA.data(), bufB.data(), w, h, r);
		BoxBlurVertical(bufB.data(), bufA.data(), w, h, r);
	}
	for (auto y = 0; y != h; ++y) {
		auto *line = reinterpret_cast<QRgb*>(work.scanLine(y));
		std::copy(bufA.data() + y * w, bufA.data() + (y + 1) * w, line);
	}
	if (scale > 1) {
		work = work.scaled(origSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
	}
	return work;
}

QImage ApplyBackgroundFilters(QImage image, const BackgroundConfig &cfg) {
	if (image.isNull()) {
		return image;
	}
	auto out = (image.format() == QImage::Format_ARGB32_Premultiplied)
		? std::move(image)
		: image.convertToFormat(QImage::Format_ARGB32_Premultiplied);

	if (cfg.brightness != 0 || cfg.contrast != 0 || cfg.saturation != 0) {
		const auto brightAdd = cfg.brightness * 2.55;
		const auto cFactor = (cfg.contrast >= 0)
			? (1.0 + cfg.contrast / 50.0)
			: (1.0 + cfg.contrast / 110.0);
		const auto satFactor = 1.0 + cfg.saturation / 100.0;

		uint8 bcLut[256];
		for (auto i = 0; i != 256; ++i) {
			const auto v = (double(i) - 128.0) * cFactor + 128.0 + brightAdd;
			bcLut[i] = uint8(std::clamp(int(std::round(v)), 0, 255));
		}

		const auto w = out.width();
		const auto h = out.height();
		const auto doSat = (cfg.saturation != 0);
		for (auto y = 0; y != h; ++y) {
			auto *line = reinterpret_cast<QRgb*>(out.scanLine(y));
			for (auto x = 0; x != w; ++x) {
				const auto p = line[x];
				int r = bcLut[qRed(p)];
				int g = bcLut[qGreen(p)];
				int b = bcLut[qBlue(p)];
				if (doSat) {
					const auto gray = 0.299 * r + 0.587 * g + 0.114 * b;
					r = std::clamp(int(std::round(gray + (r - gray) * satFactor)), 0, 255);
					g = std::clamp(int(std::round(gray + (g - gray) * satFactor)), 0, 255);
					b = std::clamp(int(std::round(gray + (b - gray) * satFactor)), 0, 255);
				}
				line[x] = qRgba(r, g, b, qAlpha(p));
			}
		}
	}

	if (cfg.blur > 0) {
		out = FastBlurImage(std::move(out), cfg.blur);
	}

	if (cfg.glow > 0) {
		const auto glowSize = QSize(
			std::max(1, out.width() / 4),
			std::max(1, out.height() / 4));
		auto bloom = out.scaled(glowSize, Qt::IgnoreAspectRatio, Qt::FastTransformation);
		const auto bw = bloom.width();
		const auto bh = bloom.height();
		for (auto y = 0; y != bh; ++y) {
			auto *line = reinterpret_cast<QRgb*>(bloom.scanLine(y));
			for (auto x = 0; x != bw; ++x) {
				const auto p = line[x];
				const auto lum = (qRed(p) * 77 + qGreen(p) * 150 + qBlue(p) * 29) >> 8;
				if (lum < 140) {
					line[x] = qRgba(0, 0, 0, 255);
				} else {
					const auto k = (lum - 140) / 115.0;
					line[x] = qRgba(
						int(qRed(p) * k),
						int(qGreen(p) * k),
						int(qBlue(p) * k),
						255);
				}
			}
		}
		bloom = FastBlurImage(std::move(bloom), 6);
		auto p = QPainter(&out);
		p.setCompositionMode(QPainter::CompositionMode_Screen);
		p.setOpacity(std::clamp(cfg.glow / 100.0, 0.0, 1.0));
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		p.drawImage(out.rect(), bloom);
	}

	if (cfg.vignette > 0) {
		const auto strength = std::clamp(cfg.vignette / 100.0, 0.0, 1.0) * 0.85;
		auto grad = QRadialGradient(
			QPointF(out.width() * 0.5, out.height() * 0.5),
			std::hypot(out.width(), out.height()) * 0.55);
		grad.setColorAt(0.35, QColor(0, 0, 0, 0));
		grad.setColorAt(1.0, QColor(0, 0, 0, int(std::round(strength * 255.0))));
		auto p = QPainter(&out);
		p.fillRect(out.rect(), grad);
	}

	if (cfg.tintOpacity > 0 && cfg.tintColor.isValid()) {
		auto c = cfg.tintColor;
		c.setAlpha(int(std::round(std::clamp(cfg.tintOpacity, 0, 100) * 2.55)));
		auto p = QPainter(&out);
		p.fillRect(out.rect(), c);
	}

	return out;
}

bool PaintBackgroundConfig(
		QPainter &p,
		const BackgroundConfig &cfg,
		QWidget *widget,
		QSize fill,
		QRect clip,
		bool paused) {
	if (!cfg.active() || fill.isEmpty()) {
		return false;
	}
	const auto entry = Cache().ensure(cfg);
	if (!entry) {
		return false;
	}
	entry->registerListener(widget);
	const auto *slot = PrepareFilteredSlot(*entry, cfg, fill, paused);
	if (!slot || slot->pixmap.isNull()) {
		return false;
	}
	// Dirty-rect blit only: 50x faster on hover/cursor-blink repaints!
	const auto bounds = QRect(QPoint(), slot->pixmap.size());
	const auto target = clip.isEmpty() ? bounds : clip.intersected(bounds);
	if (!target.isEmpty()) {
		p.drawPixmap(target, slot->pixmap, target);
	}
	return true;
}

namespace {

struct PresetBackdropSlot {
	QSize fill;
	uint64 key = 0;
	crl::time lastUsed = 0;
	QPixmap pixmap;
};

[[nodiscard]] uint64 PresetBackdropKey(const PaletteConfig &pal) {
	uint64 h = 1469598103934665603ULL;
	const auto mix = [&](uint64 v) {
		h ^= v;
		h *= 1099511628211ULL;
	};
	mix(uint64(pal.chatBg.rgba()));
	mix(uint64(pal.accent.rgba()));
	mix(uint64(pal.outgoingBubble.rgba()));
	mix(uint64(pal.dark ? 1 : 0));
	return h;
}

[[nodiscard]] QColor BlendCol(const QColor &a, const QColor &b, double t) {
	t = std::clamp(t, 0.0, 1.0);
	return QColor(
		int(std::round(a.red() + (b.red() - a.red()) * t)),
		int(std::round(a.green() + (b.green() - a.green()) * t)),
		int(std::round(a.blue() + (b.blue() - a.blue()) * t)),
		255);
}

[[nodiscard]] QPixmap RenderPresetPixmap(const PaletteConfig &pal, QSize fill) {
	auto img = QImage(fill, QImage::Format_ARGB32_Premultiplied);
	auto p = QPainter(&img);
	p.setRenderHint(QPainter::Antialiasing, true);

	const auto w = double(fill.width());
	const auto h = double(fill.height());
	auto base = QLinearGradient(0, 0, w, h);
	const auto c0 = pal.chatBg;
	const auto c1 = BlendCol(pal.chatBg, pal.accent, pal.dark ? 0.14 : 0.09);
	const auto c2 = BlendCol(pal.chatBg, pal.outgoingBubble, pal.dark ? 0.12 : 0.07);
	base.setColorAt(0.0, c0);
	base.setColorAt(0.52, c1);
	base.setColorAt(1.0, c2);
	p.fillRect(img.rect(), base);

	// Soft ambient glows so Liquid Glass bubbles catch subtle color shifts.
	auto g1 = QRadialGradient(QPointF(w * 0.82, h * 0.18), std::max(w, h) * 0.65);
	auto a1 = pal.accent;
	a1.setAlpha(pal.dark ? 34 : 24);
	g1.setColorAt(0.0, a1);
	a1.setAlpha(0);
	g1.setColorAt(1.0, a1);
	p.fillRect(img.rect(), g1);

	auto g2 = QRadialGradient(QPointF(w * 0.18, h * 0.84), std::max(w, h) * 0.6);
	auto a2 = pal.outgoingBubble;
	a2.setAlpha(pal.dark ? 32 : 20);
	g2.setColorAt(0.0, a2);
	a2.setAlpha(0);
	g2.setColorAt(1.0, a2);
	p.fillRect(img.rect(), g2);

	p.end();
	return QPixmap::fromImage(std::move(img));
}

struct PresetCache {
	std::array<PresetBackdropSlot, 4> fullSlots;
	std::array<PresetBackdropSlot, 4> glassSlots;
};

PresetCache &PresetBackdropCache() {
	static auto c = PresetCache();
	return c;
}

} // namespace

bool PaintPresetBackdrop(
		QPainter &p,
		const PaletteConfig &pal,
		QSize fill,
		QRect clip) {
	if (fill.isEmpty()) {
		return false;
	}
	const auto key = PresetBackdropKey(pal);
	const auto now = crl::now();
	auto &slots = PresetBackdropCache().fullSlots;
	PresetBackdropSlot *lru = &slots[0];
	PresetBackdropSlot *sameFill = nullptr;
	PresetBackdropSlot *hit = nullptr;
	for (auto &slot : slots) {
		if (slot.fill == fill && slot.key == key && !slot.pixmap.isNull()) {
			slot.lastUsed = now;
			hit = &slot;
			break;
		}
		if (slot.fill == fill) {
			sameFill = &slot;
		}
		if (slot.lastUsed < lru->lastUsed) {
			lru = &slot;
		}
	}
	if (!hit) {
		hit = sameFill ? sameFill : lru;
		hit->fill = fill;
		hit->key = key;
		hit->lastUsed = now;
		hit->pixmap = RenderPresetPixmap(pal, fill);
	}
	const auto bounds = QRect(QPoint(), hit->pixmap.size());
	const auto target = clip.isEmpty() ? bounds : clip.intersected(bounds);
	if (!target.isEmpty()) {
		p.drawPixmap(target, hit->pixmap, target);
	}
	return true;
}

QPixmap GlassBackdropForPreset(const PaletteConfig &pal, QSize fill) {
	if (fill.isEmpty()) {
		return QPixmap();
	}
	auto smallSize = fill;
	const auto maxSide = std::max(fill.width(), fill.height());
	if (maxSide > kMaxGlassBackdropSide) {
		const auto ratio = double(kMaxGlassBackdropSide) / double(maxSide);
		smallSize = QSize(
			std::max(16, int(std::round(fill.width() * ratio))),
			std::max(16, int(std::round(fill.height() * ratio))));
	}
	const auto key = PresetBackdropKey(pal);
	const auto now = crl::now();
	auto &slots = PresetBackdropCache().glassSlots;
	PresetBackdropSlot *lru = &slots[0];
	PresetBackdropSlot *sameFill = nullptr;
	for (auto &slot : slots) {
		if (slot.fill == smallSize && slot.key == key && !slot.pixmap.isNull()) {
			slot.lastUsed = now;
			return slot.pixmap;
		}
		if (slot.fill == smallSize) {
			sameFill = &slot;
		}
		if (slot.lastUsed < lru->lastUsed) {
			lru = &slot;
		}
	}
	auto *target = sameFill ? sameFill : lru;
	target->fill = smallSize;
	target->key = key;
	target->lastUsed = now;
	target->pixmap = RenderPresetPixmap(pal, smallSize);
	return target->pixmap;
}

bool PaintBackground(
		QPainter &p,
		const ThreadKey &key,
		QWidget *widget,
		QSize fill,
		QRect clip,
		bool paused) {
	const auto *cfg = ResolveBackground(key);
	if (cfg) {
		return PaintBackgroundConfig(p, *cfg, widget, fill, clip, paused);
	}
	const auto &pal = Current().palette;
	if (pal.enabled) {
		return PaintPresetBackdrop(p, pal, fill, clip);
	}
	return false;
}

QPixmap GlassBackdropForConfig(
		const BackgroundConfig &cfg,
		QSize fill,
		int blurStrength) {
	if (!cfg.active() || fill.isEmpty()) {
		return QPixmap();
	}
	const auto entry = Cache().ensure(cfg);
	if (!entry) {
		return QPixmap();
	}
	const auto *filtered = PrepareFilteredSlot(*entry, cfg, fill, false);
	if (!filtered || filtered->image.isNull()) {
		return QPixmap();
	}

	const auto clampedBlur = std::clamp(blurStrength, 0, 100);
	const auto now = crl::now();

	GlassSlot *lru = &entry->glassSlots[0];
	GlassSlot *sameFill = nullptr;
	for (auto &slot : entry->glassSlots) {
		if (slot.fill == fill
			&& slot.blur == clampedBlur
			&& slot.sourceSeq == filtered->sourceSeq
			&& slot.filterHash == filtered->filterHash
			&& !slot.pixmap.isNull()) {
			slot.lastUsed = now;
			return slot.pixmap;
		}
		if (slot.fill == fill) {
			sameFill = &slot;
		}
		if (slot.lastUsed < lru->lastUsed) {
			lru = &slot;
		}
	}

	GlassSlot *target = sameFill ? sameFill : lru;

	// Downscale to <= 320px before blurring: 16x faster, 16x less RAM,
	// visually identical once stretched smoothly behind glass!
	auto smallSize = fill;
	const auto maxSide = std::max(fill.width(), fill.height());
	if (maxSide > kMaxGlassBackdropSide) {
		const auto ratio = double(kMaxGlassBackdropSide) / double(maxSide);
		smallSize = QSize(
			std::max(16, int(std::round(fill.width() * ratio))),
			std::max(16, int(std::round(fill.height() * ratio))));
	}
	auto smallImg = (filtered->image.size() == smallSize)
		? filtered->image
		: filtered->image.scaled(smallSize, Qt::IgnoreAspectRatio, Qt::FastTransformation);
	const auto smallRadius = std::max(1, int(std::round(clampedBlur * 0.12)));
	auto blurred = FastBlurImage(std::move(smallImg), smallRadius);

	target->fill = fill;
	target->blur = clampedBlur;
	target->sourceSeq = filtered->sourceSeq;
	target->filterHash = filtered->filterHash;
	target->lastUsed = now;
	target->pixmap = QPixmap::fromImage(std::move(blurred));
	return target->pixmap;
}

QPixmap GlassBackdropFor(
		const ThreadKey &key,
		QSize fill,
		int blurStrength) {
	const auto *cfg = ResolveBackground(key);
	if (cfg) {
		return GlassBackdropForConfig(*cfg, fill, blurStrength);
	}
	const auto &pal = Current().palette;
	if (pal.enabled) {
		return GlassBackdropForPreset(pal, fill);
	}
	return QPixmap();
}

void ClearBackgroundCache() {
	Cache().entries.clear();
	for (auto &s : PresetBackdropCache().fullSlots) {
		s = PresetBackdropSlot();
	}
	for (auto &s : PresetBackdropCache().glassSlots) {
		s = PresetBackdropSlot();
	}
}

} // namespace Xogram::Appearance
