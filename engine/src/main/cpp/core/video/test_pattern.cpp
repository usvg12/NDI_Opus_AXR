#include "core/video/test_pattern.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <numbers>

#include "core/base/clock.h"
#include "core/video/color_math.h"

namespace lp {
namespace {

constexpr int kFps = 60;
constexpr int kSampleRate = 48000;

struct Rgb {
    double r, g, b;
};

/// Draws non-linear R'G'B' into any of the formats the patterns use.
class Canvas {
public:
    Canvas(const VideoFormat& format, Matrix matrix, uint8_t* data)
        : format_(format), planes_(*describePlanes(format)), toYcc_(rgbToYcc(matrix)), data_(data) {}

    int width() const { return format_.width; }
    int height() const { return format_.height; }

    void rect(int x0, int y0, int w, int h, Rgb color, double alpha = 1) {
        const Code c = encode(color);
        const int x1 = std::min(x0 + w, format_.width), y1 = std::min(y0 + h, format_.height);
        for (int y = std::max(y0, 0); y < y1; ++y) {
            for (int x = std::max(x0, 0); x < x1; ++x) put(x, y, c, alpha);
        }
    }

    void clear(Rgb color, double alpha) { rect(0, 0, format_.width, format_.height, color, alpha); }

    enum class Blend {
        Opaque,       ///< Overwrites; the frame has no alpha.
        Alpha,        ///< Overwrites, and the edge fades out through the alpha channel.
        AlphaBehind,  ///< The same, but hidden by whatever is already drawn.
    };

    /// A disc shaded like a ball.
    void ball(double cx, double cy, double radius, Rgb color, double feather, Blend blend) {
        const int x0 = static_cast<int>(cx - radius - feather), x1 = static_cast<int>(cx + radius + feather) + 1;
        const int y0 = static_cast<int>(cy - radius - feather), y1 = static_cast<int>(cy + radius + feather) + 1;
        for (int y = std::max(y0, 0); y < std::min(y1, format_.height); ++y) {
            for (int x = std::max(x0, 0); x < std::min(x1, format_.width); ++x) {
                if (blend == Blend::AlphaBehind && alphaAt(x, y) != 0) continue;
                const double dx = (x - cx) / radius, dy = (y - cy) / radius;
                const double d = std::sqrt(dx * dx + dy * dy);
                const double coverage = std::clamp((1 - d) * radius / feather + 0.5, 0.0, 1.0);
                if (coverage <= 0) continue;
                const double light = std::clamp(0.35 + 0.65 * (1 - std::hypot(dx + 0.35, dy + 0.35)), 0.08, 1.0);
                const Code c = encode({color.r * light, color.g * light, color.b * light});
                if (blend != Blend::Opaque) put(x, y, c, coverage);
                else if (coverage >= 0.5) put(x, y, c, 1);
            }
        }
    }

    void digits(int x, int y, int scale, std::string_view text, Rgb color) {
        // 3x5 glyphs for 0-9, one row per octal digit.
        static constexpr std::array<uint16_t, 10> kGlyphs = {075557, 026227, 071747, 071717, 055711,
                                                             074717, 074757, 071111, 075757, 075717};
        for (char ch : text) {
            if (ch >= '0' && ch <= '9') {
                const uint16_t glyph = kGlyphs[static_cast<std::size_t>(ch - '0')];
                for (int row = 0; row < 5; ++row) {
                    for (int col = 0; col < 3; ++col) {
                        if (glyph >> ((4 - row) * 3 + (2 - col)) & 1) rect(x + col * scale, y + row * scale, scale, scale, color);
                    }
                }
            }
            x += scale * 4;
        }
    }

private:
    struct Code {
        double y, cb, cr;  // 8-bit limited-range code values, not yet rounded.
    };

    Code encode(Rgb c) const {
        const Vec3 ycc = toYcc_ * Vec3{c.r, c.g, c.b};
        return {16 + 219 * ycc[0], 128 + 224 * ycc[1], 128 + 224 * ycc[2]};
    }

    uint8_t alphaAt(int x, int y) const {
        const PlaneLayout& p = planes_.plane[1];
        return data_[p.offset + p.strideBytes * static_cast<std::size_t>(y) + static_cast<std::size_t>(x)];
    }

    void put(int x, int y, const Code& c, double alpha) {
        const auto row = [&](int plane) {
            const PlaneLayout& p = planes_.plane[static_cast<std::size_t>(plane)];
            return data_ + p.offset + p.strideBytes * static_cast<std::size_t>(y);
        };
        const auto to8 = [](double v) { return static_cast<uint8_t>(std::clamp(v + 0.5, 0.0, 255.0)); };
        const auto put16 = [](uint8_t* at, double v) {
            const auto code = static_cast<uint16_t>(std::clamp(v * 256 + 0.5, 0.0, 65535.0));
            std::memcpy(at, &code, sizeof code);
        };
        if (format_.bitDepth() == 8) {
            uint8_t* p = row(0) + x * 2;
            p[1] = to8(c.y);
            if ((x & 1) == 0) {
                p[0] = to8(c.cb);
                p[2] = to8(c.cr);
            }
            if (format_.pixel == PixelFormat::UYVA) row(1)[x] = to8(alpha * 255);
        } else {
            put16(row(0) + x * 2, c.y);
            if ((x & 1) == 0) {
                put16(row(1) + x * 2, c.cb);
                put16(row(1) + x * 2 + 2, c.cr);
            }
        }
    }

    const VideoFormat format_;
    const FramePlanes planes_;
    const Mat3 toYcc_;
    uint8_t* const data_;
};

/// The 75% bars engineers expect, over a full-range ramp and a near-black pluge.
void drawBars(Canvas& c) {
    static constexpr Rgb kBars[7] = {{.75, .75, .75}, {.75, .75, 0}, {0, .75, .75}, {0, .75, 0},
                                     {.75, 0, .75},   {.75, 0, 0},   {0, 0, .75}};
    const int w = c.width(), h = c.height();
    const int barsH = h * 6 / 10;
    for (int i = 0; i < 7; ++i) {
        const int x0 = (w * i / 7) & ~1, x1 = (w * (i + 1) / 7 + 1) & ~1;
        c.rect(x0, 0, x1 - x0, barsH, kBars[i]);
    }
    const int rampH = h * 2 / 10;
    for (int x = 0; x < w; x += 2) {
        const double v = static_cast<double>(x) / (w - 2);
        c.rect(x, barsH, 2, rampH, {v, v, v});
    }
    c.rect(0, barsH + rampH, w, h - barsH - rampH, {0.06, 0.06, 0.07});
    for (int i = 0; i < 6; ++i) {
        const double v = i * 0.02;
        c.rect(w - (6 - i) * 80, barsH + rampH, 80, h - barsH - rampH, {v, v, v});
    }
}

struct StereoBall {
    double x, y, radius, disparity;
    Rgb color;
};

/// Crossed disparity (the right eye's image further left) brings a shape in front of the screen.
void drawStereoBall(Canvas& c, const StereoBall& b) {
    const int eyeW = c.width() / 2;
    c.ball(b.x * eyeW + b.disparity / 2, b.y * c.height(), b.radius, b.color, 1.5, Canvas::Blend::Opaque);
    c.ball(eyeW + b.x * eyeW - b.disparity / 2, b.y * c.height(), b.radius, b.color, 1.5, Canvas::Blend::Opaque);
}

void drawStereoBackground(Canvas& c) {
    const int eyeW = c.width() / 2;
    c.clear({0.05, 0.07, 0.11}, 1);
    for (int eye = 0; eye < 2; ++eye) {
        for (int x = 0; x < eyeW; x += 120) c.rect(eye * eyeW + x, 0, 2, c.height(), {0.16, 0.22, 0.32});
        for (int y = 0; y < c.height(); y += 120) c.rect(eye * eyeW, y, eyeW, 2, {0.16, 0.22, 0.32});
        // Labels so that swapped eyes are obvious when one is closed: a bar on the left for L, right for R.
        c.rect(eye * eyeW + (eye == 0 ? 40 : eyeW - 64), 40, 24, 120, {0.95, 0.75, 0.2});
    }
    drawStereoBall(c, {0.22, 0.35, 90, -36, {0.35, 0.55, 1.0}});
    drawStereoBall(c, {0.78, 0.35, 110, 0, {0.4, 0.95, 0.5}});
    drawStereoBall(c, {0.36, 0.68, 130, 30, {1.0, 0.45, 0.35}});
}

void drawHdrBackground(Canvas& c) {
    const int w = c.width(), h = c.height();
    static constexpr double kNits[12] = {0, 0.1, 1, 10, 50, 100, 203, 400, 600, 1000, 2000, 4000};
    for (int i = 0; i < 12; ++i) {
        const double v = pqInverseEotf(kNits[i] / 10000);
        const int x0 = (w * i / 12) & ~1, x1 = (w * (i + 1) / 12) & ~1;
        c.rect(x0, 0, x1 - x0, h / 2, {v, v, v});
    }
    const double peak = pqInverseEotf(1000.0 / 10000);
    for (int x = 0; x < w; x += 2) {
        const double v = peak * x / w;
        c.rect(x, h / 2, 2, h / 8, {v, v, v});
        c.rect(x, h / 2 + h / 8, 2, h / 8, {v, 0, 0});
        c.rect(x, h / 2 + h / 4, 2, h / 8, {0, v, 0});
        c.rect(x, h / 2 + h * 3 / 8, 2, h - h / 2 - h * 3 / 8, {0, 0, v});
    }
}

/// The part of each pattern that never changes, drawn once.
const std::vector<uint8_t>& background(TestPattern pattern) {
    static std::mutex mutex;
    static std::map<TestPattern, std::vector<uint8_t>> cache;
    std::lock_guard lock(mutex);
    std::vector<uint8_t>& pixels = cache[pattern];
    if (pixels.empty()) {
        pixels.resize(testPatternBytes(pattern));
        Canvas c(testPatternFormat(pattern), pattern == TestPattern::Hdr ? Matrix::Bt2020 : Matrix::Bt709, pixels.data());
        switch (pattern) {
            case TestPattern::Motion: drawBars(c); break;
            case TestPattern::Stereo: drawStereoBackground(c); break;
            case TestPattern::Cutout:
                c.clear({0, 0, 0}, 0);
                c.ball(c.width() / 2.0, c.height() / 2.0, 210, {0.25, 0.6, 1.0}, 3, Canvas::Blend::Alpha);
                break;
            case TestPattern::Hdr: drawHdrBackground(c); break;
        }
    }
    return pixels;
}

std::string padded(uint64_t value, int width) {
    std::string text = std::to_string(value);
    if (static_cast<int>(text.size()) < width) text.insert(0, static_cast<std::size_t>(width) - text.size(), '0');
    return text;
}

int64_t utcNow100ns() {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 10'000'000 + ts.tv_nsec / 100;
}

}  // namespace

std::optional<TestPattern> testPatternFromUrl(std::string_view url) {
    for (TestPattern p : {TestPattern::Motion, TestPattern::Stereo, TestPattern::Cutout, TestPattern::Hdr}) {
        if (url == testPatternUrl(p)) return p;
    }
    return std::nullopt;
}

std::string testPatternUrl(TestPattern pattern) {
    switch (pattern) {
        case TestPattern::Motion: return "test:motion";
        case TestPattern::Stereo: return "test:stereo";
        case TestPattern::Cutout: return "test:cutout";
        case TestPattern::Hdr: return "test:hdr";
    }
    return {};
}

VideoFormat testPatternFormat(TestPattern pattern) {
    switch (pattern) {
        case TestPattern::Motion: return {PixelFormat::UYVY, 1920, 1080, 1920 * 2, FieldMode::Progressive};
        case TestPattern::Stereo: return {PixelFormat::UYVY, 3840, 1080, 3840 * 2, FieldMode::Progressive};
        case TestPattern::Cutout: return {PixelFormat::UYVA, 1280, 720, 1280 * 2, FieldMode::Progressive};
        case TestPattern::Hdr: return {PixelFormat::P216, 1920, 1080, 1920 * 2, FieldMode::Progressive};
    }
    return {};
}

std::size_t testPatternBytes(TestPattern pattern) {
    const VideoFormat f = testPatternFormat(pattern);
    const auto colour = static_cast<std::size_t>(f.strideBytes) * static_cast<std::size_t>(f.height);
    if (f.pixel == PixelFormat::P216) return colour * 2;
    if (f.pixel == PixelFormat::UYVA) return colour + colour / 2;
    return colour;
}

void drawTestPattern(TestPattern pattern, uint64_t frameIndex, uint8_t* buffer) {
    const std::vector<uint8_t>& still = background(pattern);
    std::memcpy(buffer, still.data(), still.size());
    Canvas c(testPatternFormat(pattern), pattern == TestPattern::Hdr ? Matrix::Bt2020 : Matrix::Bt709, buffer);
    const double seconds = static_cast<double>(frameIndex) / kFps;
    const int w = c.width(), h = c.height();
    switch (pattern) {
        case TestPattern::Motion: {
            c.rect(static_cast<int>(frameIndex * 8 % static_cast<uint64_t>(w)) & ~1, 0, 8, h * 6 / 10, {1, 1, 1});
            const bool flash = frameIndex % kFps < 3;
            c.rect(60, h - 170, 120, 120, flash ? Rgb{1, 1, 1} : Rgb{0.15, 0.15, 0.17});
            c.digits(240, h - 170, 24, padded(frameIndex / kFps % 1000, 3), {0.9, 0.9, 0.9});
            c.digits(560, h - 170, 24, padded(frameIndex % kFps, 2), {0.3, 0.8, 1.0});
            break;
        }
        case TestPattern::Stereo:
            drawStereoBall(c, {0.62, 0.62, 120, 28 * std::sin(seconds * std::numbers::pi / 3), {1.0, 0.8, 0.3}});
            break;
        case TestPattern::Cutout: {
            const double angle = seconds * std::numbers::pi / 2;
            const double depth = std::sin(angle);
            c.ball(w / 2.0 + std::cos(angle) * 330, h / 2.0 + depth * 120, 60, {1.0, 0.7, 0.2}, 2,
                   depth < 0 ? Canvas::Blend::AlphaBehind : Canvas::Blend::Alpha);
            break;
        }
        case TestPattern::Hdr: {
            const double nits = 1000 * (0.5 + 0.5 * std::sin(seconds * std::numbers::pi / 2));
            const double v = pqInverseEotf(nits / 10000);
            c.rect(w / 2 - 80, h / 4 - 80, 160, 160, {v, v, v});
            break;
        }
    }
}

TestPatternSource::TestPatternSource(TestPattern pattern, StreamListener& listener)
    : pattern_(pattern), listener_(listener), startNs_(nowNs()) {
    videoWorker_.start("lp-pattern", ThreadRole::Display, [this] { runVideo(); });
    if (pattern_ == TestPattern::Motion) audioWorker_.start("lp-tone", ThreadRole::Audio, [this] { runAudio(); });
}

TestPatternSource::~TestPatternSource() {
    videoWorker_.requestStop();
    audioWorker_.requestStop();
    videoWorker_.stop();
    audioWorker_.stop();
}

StreamHealth TestPatternSource::health() {
    StreamHealth h;
    h.connected = true;
    h.videoFrames = videoFrames_.load(std::memory_order_relaxed);
    h.audioFrames = audioFrames_.load(std::memory_order_relaxed);
    return h;
}

void TestPatternSource::runVideo() {
    const VideoFormat format = testPatternFormat(pattern_);
    FramePool pool(testPatternBytes(pattern_), 4);
    background(pattern_);  // Takes a moment the first time; do it before the schedule starts.
    uint64_t index = static_cast<uint64_t>((nowNs() - startNs_) * kFps / kNsPerSec);
    while (!videoWorker_.stopping()) {
        const int64_t dueNs = startNs_ + static_cast<int64_t>(index) * kNsPerSec / kFps;
        const int64_t now = nowNs();
        if (dueNs > now && !videoWorker_.sleepFor(std::chrono::nanoseconds(dueNs - now))) break;
        if (now - dueNs > kNsPerSec / 4) index = static_cast<uint64_t>((now - startNs_) * kFps / kNsPerSec);

        if (auto lease = pool.acquire()) {
            drawTestPattern(pattern_, index, lease.data);
            VideoFrame frame;
            frame.format = format;
            frame.planes = *describePlanes(format);
            if (pattern_ == TestPattern::Hdr) {
                frame.color = {Matrix::Bt2020, Transfer::Pq, Primaries::Bt2020};
                frame.colorFromMetadata = true;
            }
            frame.rate = {kFps, 1};
            frame.pictureAspect = static_cast<float>(format.width) / static_cast<float>(format.height);
            frame.timestamp100ns = frame.timecode100ns = utcNow100ns();
            frame.arrivalNs = nowNs();
            frame.sequence = index;
            frame.data = lease.data;
            frame.storage = std::move(lease.storage);
            videoFrames_.fetch_add(1, std::memory_order_relaxed);
            listener_.onVideoFrame(std::move(frame));
        }
        ++index;
    }
}

void TestPatternSource::runAudio() {
    constexpr int kBlock = kSampleRate / kFps;
    std::vector<float> planar(static_cast<std::size_t>(kBlock) * 2);
    int64_t block = 0;
    while (!audioWorker_.stopping()) {
        const int64_t dueNs = startNs_ + block * kNsPerSec / kFps;
        const int64_t now = nowNs();
        if (dueNs > now && !audioWorker_.sleepFor(std::chrono::nanoseconds(dueNs - now))) break;
        if (now - dueNs > kNsPerSec / 4) {
            block = (now - startNs_) * kFps / kNsPerSec;
            continue;
        }
        // A 50 ms beep as the square flashes, alternating between the left and right channels.
        const bool beep = block % kFps < 3;
        const auto side = static_cast<std::size_t>(block / kFps % 2);
        std::fill(planar.begin(), planar.end(), 0.0f);
        if (beep) {
            for (int i = 0; i < kBlock; ++i) {
                const double t = static_cast<double>(block * kBlock + i) / kSampleRate;
                planar[side * kBlock + static_cast<std::size_t>(i)] =
                    static_cast<float>(0.2 * std::sin(2 * std::numbers::pi * 1000 * t));
            }
        }
        AudioBlock out;
        out.sampleRate = kSampleRate;
        out.channels = 2;
        out.samples = kBlock;
        out.data = reinterpret_cast<const uint8_t*>(planar.data());
        out.channelStrideBytes = kBlock * static_cast<int>(sizeof(float));
        out.timestamp100ns = out.timecode100ns = utcNow100ns();
        out.arrivalNs = nowNs();
        audioFrames_.fetch_add(1, std::memory_order_relaxed);
        listener_.onAudioBlock(out);
        ++block;
    }
}

}  // namespace lp
