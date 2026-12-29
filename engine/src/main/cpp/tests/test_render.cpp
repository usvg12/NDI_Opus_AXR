#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <numeric>
#include <optional>
#include <random>
#include <utility>
#include <vector>

#include "core/base/parallel_copy.h"
#include "core/render/scaler.h"
#include "core/video/color_math.h"
#include "core/video/stereo_detector.h"
#include "core/video/test_pattern.h"
#include "tests/gpu_harness.h"
#include "tests/testing.h"

using namespace lp;
using lptest::GpuHarness;
using lptest::Pixel;
using lptest::Readback;
using lptest::TestFrame;

namespace {

constexpr double kTenBit = 1.0 / 1023;

PictureSettings plain() {
    PictureSettings s;
    s.dither = false;
    return s;
}

double clamp01(double v) { return std::clamp(v, 0.0, 1.0); }

/// The textbook conversion of one limited-range sample triple, in double precision.
Vec3 referenceRgb(Matrix matrix, int bits, double y, double cb, double cr) {
    const double unit = 1 << (bits - 8);
    const Vec3 rgb = yccToRgb(matrix) * Vec3{(y / unit - 16) / 219, (cb / unit - 128) / 224, (cr / unit - 128) / 224};
    return {clamp01(rgb[0]), clamp01(rgb[1]), clamp01(rgb[2])};
}

/// Largest component error over the whole picture.
double worstError(const Readback& actual, const std::function<Pixel(int, int)>& expected) {
    double worst = 0;
    int wx = 0, wy = 0;
    for (int y = 0; y < actual.height; ++y) {
        for (int x = 0; x < actual.width; ++x) {
            const Pixel e = expected(x, y);
            for (std::size_t c = 0; c < 4; ++c) {
                const double error = std::fabs(actual.at(x, y)[c] - e[c]);
                if (error > worst) worst = error, wx = x, wy = y;
            }
        }
    }
    if (worst > 2 * kTenBit) {
        const Pixel a = actual.at(wx, wy), e = expected(wx, wy);
        std::printf("    worst at %d,%d: got %.4f %.4f %.4f %.4f, expected %.4f %.4f %.4f %.4f\n", wx, wy, a[0], a[1], a[2], a[3], e[0], e[1], e[2], e[3]);
    }
    return worst;
}

struct NoValidationErrors {
    const int before = Gpu::validationErrors();
    ~NoValidationErrors() { CHECK_EQ(Gpu::validationErrors(), before); }
};

}  // namespace

// ---------------------------------------------------------------------------------------------------------
// CPU-side pieces

TEST(parallel_copy_copies_everything_exactly_once) {
    ParallelCopier copier(3);
    std::mt19937 rng(1);
    for (int round = 0; round < 30; ++round) {
        const std::size_t rowBytes = 1000 + rng() % 8000, rows = 1 + rng() % 3000;
        const std::size_t fromStride = rowBytes + rng() % 64, toStride = round % 3 ? rowBytes + rng() % 64 : fromStride;
        std::vector<uint8_t> from(fromStride * (rows - 1) + rowBytes), to(toStride * (rows - 1) + rowBytes, 0xEE);
        for (std::size_t i = 0; i < from.size(); ++i) from[i] = static_cast<uint8_t>(i * 31 + i / 251);
        copier.copy({{to.data(), from.data(), rowBytes, toStride, fromStride, rows}});
        bool same = true;
        for (std::size_t y = 0; y < rows; ++y) same = same && std::equal(&from[y * fromStride], &from[y * fromStride] + rowBytes, &to[y * toStride]);
        CHECK(same);
    }
}

TEST(scaler_weights_are_normalised_and_stay_in_their_eye) {
    for (const auto& [in, out, eyes] : {std::tuple{1920, 1280, 1}, {1920, 2880, 1}, {3840, 2400, 2}, {720, 100, 1}, {3840, 200, 1}, {64, 64, 2}}) {
        for (float sharpness : {0.0f, 0.5f, 1.0f}) {
            const AxisPlan p = planAxis(in, out, eyes, sharpness);
            CHECK(p.taps % 4 == 0 && p.taps <= kMaxScalerTaps);
            for (int i = 0; i < out; ++i) {
                double sum = 0;
                for (int t = 0; t < p.taps; ++t) sum += static_cast<double>(p.texels[static_cast<std::size_t>(((1 + t / 4) * out + i) * 4 + t % 4)]);
                CHECK_NEAR(sum, 1, 1e-5);
                const float* head = &p.texels[static_cast<std::size_t>(i * 4)];
                const int eye = i / (out / eyes);
                CHECK_EQ(static_cast<int>(head[1]), eye * in / eyes);
                CHECK_EQ(static_cast<int>(head[2]), (eye + 1) * in / eyes - 1);
                const int nearest = static_cast<int>(head[3]);
                CHECK((nearest >> 8) <= (nearest & 255) && (nearest & 255) < p.taps);
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------------------
// Colour

TEST(every_ycbcr_format_converts_exactly) {
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    std::mt19937 rng(2);
    for (PixelFormat pixel : {PixelFormat::UYVY, PixelFormat::UYVA, PixelFormat::P216, PixelFormat::PA16, PixelFormat::NV12, PixelFormat::I420, PixelFormat::YV12,
                              PixelFormat::NA48, PixelFormat::NB48, PixelFormat::NA4G, PixelFormat::NB4G}) {
        for (Matrix matrix : {Matrix::Bt601, Matrix::Bt709, Matrix::Bt2020}) {
            for (int padding : {0, 32}) {
                // Blocks of flat random colour, so that chroma up-sampling does not come into it.
                TestFrame f = TestFrame::make(pixel, 64, 32, padding);
                const int bits = f.frame.format.bitDepth();
                const int unit = 1 << (bits - 8);
                std::vector<std::array<int, 4>> blocks(32);
                for (auto& b : blocks) b = {16 * unit + static_cast<int>(rng() % static_cast<unsigned>(220 * unit)), 16 * unit + static_cast<int>(rng() % static_cast<unsigned>(225 * unit)), 16 * unit + static_cast<int>(rng() % static_cast<unsigned>(225 * unit)), static_cast<int>(rng() % static_cast<unsigned>(256 * unit))};
                const auto block = [&](int x, int y) -> const std::array<int, 4>& { return blocks[static_cast<std::size_t>(y / 8 * 8 + x / 8)]; };
                for (int y = 0; y < 32; ++y) {
                    for (int x = 0; x < 64; ++x) {
                        f.setYcc(x, y, block(x, y)[0], block(x, y)[1], block(x, y)[2]);
                        if (f.frame.format.hasAlpha()) f.setAlpha(x, y, 255 * unit + unit - 1);
                    }
                }
                f.frame.color.matrix = matrix;
                const Readback r = h.show(f.frame, {64, 32}, plain());
                double worst = 0;
                for (int by = 0; by < 4; ++by) {
                    for (int bx = 0; bx < 8; ++bx) {
                        const int x = bx * 8 + 4, y = by * 8 + 4;  // The middle: away from neighbouring chroma.
                        const Vec3 e = referenceRgb(matrix, bits, block(x, y)[0], block(x, y)[1], block(x, y)[2]);
                        for (std::size_t c = 0; c < 3; ++c) worst = std::max(worst, std::fabs(r.at(x, y)[c] - e[c]));
                        CHECK_NEAR(r.at(x, y)[3], 1, 0);
                    }
                }
                if (!CHECK_NEAR(worst, 0, 0.75 * kTenBit)) std::printf("    format %s matrix %s\n", toString(pixel), toString(matrix));
            }
        }
    }
}

TEST(full_chroma_is_kept_pixel_for_pixel) {
    // Coloured text from a computer: no pixel may borrow colour from its neighbours.
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    std::mt19937 rng(11);
    for (PixelFormat pixel : {PixelFormat::NA48, PixelFormat::NB48, PixelFormat::NA4G, PixelFormat::NB4G}) {
        for (const auto& [width, height] : {std::pair{62, 18}, {61, 17}}) {
            TestFrame f = TestFrame::make(pixel, width, height, 10);
            const int bits = f.frame.format.bitDepth(), unit = 1 << (bits - 8);
            std::vector<Vec3> expected;
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    const auto random = [&](int from, int to) { return unit * from + static_cast<int>(rng() % static_cast<unsigned>(unit * (to - from))); };
                    const int luma = random(16, 236), cb = random(16, 241), cr = random(16, 241);
                    f.setYcc(x, y, luma, cb, cr);
                    if (f.frame.format.hasAlpha()) f.setAlpha(x, y, 255 * unit + unit - 1);
                    expected.push_back(referenceRgb(Matrix::Bt709, bits, luma, cb, cr));
                }
            }
            const Readback r = h.show(f.frame, {width, height}, plain());
            CHECK_NEAR(worstError(r, [&](int x, int y) {
                           const Vec3& e = expected[static_cast<std::size_t>(y * width + x)];
                           return Pixel{e[0], e[1], e[2], 1};
                       }), 0, 0.75 * kTenBit);
        }
    }
}

TEST(rgb_formats_pass_through) {
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    for (PixelFormat pixel : {PixelFormat::BGRA, PixelFormat::BGRX, PixelFormat::RGBA, PixelFormat::RGBX}) {
        TestFrame f = TestFrame::make(pixel, 256, 2, 16);
        for (int x = 0; x < 256; ++x) {
            for (int y = 0; y < 2; ++y) f.setRgb(x, y, x, 255 - x, x / 2, 255);
        }
        const Readback r = h.show(f.frame, {256, 2, VK_FORMAT_R8G8B8A8_UNORM}, plain());
        CHECK_NEAR(worstError(r, [](int x, int) { return Pixel{x / 255.0, (255 - x) / 255.0, x / 2 / 255.0, 1}; }), 0, 1e-6);
    }
}

TEST(thumbnails_look_the_same_from_every_format) {
    constexpr int kWidth = 384, kHeight = 216;
    std::optional<LumaThumbnail> first;
    for (int i = 0; i <= static_cast<int>(PixelFormat::NB4G); ++i) {
        const auto pixel = static_cast<PixelFormat>(i);
        TestFrame frame = TestFrame::make(pixel, kWidth, kHeight, 64);
        const int unit = 1 << (frame.frame.format.bitDepth() - 8);
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < kWidth; ++x) {
                const int luma = 16 + (x * 3 / 4 + y / 2) % 220;
                if (frame.frame.format.isRgb()) frame.setRgb(x, y, luma, luma, luma, 255);
                else frame.setYcc(x, y, luma * unit, 128 * unit, 128 * unit);
            }
        }
        const LumaThumbnail thumbnail = makeThumbnail(frame.frame);
        if (!first) first = thumbnail;
        CHECK(*std::max_element(first->luma.begin(), first->luma.end()) > 200);
        const bool same = thumbnail.luma == first->luma;
        if (!same) std::printf("    format %s\n", toString(pixel));
        CHECK(same);
    }
}

TEST(grey_is_neutral_and_levels_are_exact) {
    GpuHarness& h = GpuHarness::get();
    TestFrame f = TestFrame::make(PixelFormat::UYVY, 256, 2);
    for (int x = 0; x < 256; ++x) f.setYcc(x, 0, x, 128, 128), f.setYcc(x, 1, x, 128, 128);
    const Readback r = h.show(f.frame, {256, 2}, plain());
    for (int x = 0; x < 256; ++x) {
        CHECK_NEAR(r.at(x, 0)[0], clamp01((x - 16) / 219.0), 0.51 * kTenBit);
        CHECK_EQ(r.at(x, 0)[0], r.at(x, 0)[1]);
        CHECK_EQ(r.at(x, 0)[0], r.at(x, 0)[2]);
    }
    PictureSettings full = plain();
    full.fullRange = true;
    const Readback wide = h.draw({256, 2}, full);  // The same picture, redrawn with a different setting.
    for (int x = 0; x < 256; ++x) CHECK_NEAR(wide.at(x, 0)[1], x / 255.0, 0.51 * kTenBit);
}

TEST(picture_adjustments_do_what_they_say) {
    GpuHarness& h = GpuHarness::get();
    TestFrame f = TestFrame::make(PixelFormat::P216, 16, 16);
    const int y0 = 100 * 256, cb = 90 * 256, cr = 170 * 256;
    for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) f.setYcc(x, y, y0, cb, cr);
    h.renderer().upload(f.frame);
    PictureSettings s = plain();
    s.brightness = 0.1f;
    s.contrast = 1.2f;
    s.saturation = 0.5f;
    const Vec3 ycc = {(100 - 16) / 219.0 * 1.2 + 0.1, (90 - 128) / 224.0 * 1.2 * 0.5, (170 - 128) / 224.0 * 1.2 * 0.5};
    const Vec3 e = yccToRgb(Matrix::Bt709) * ycc;
    const Readback r = h.draw({16, 16}, s);
    for (std::size_t c = 0; c < 3; ++c) CHECK_NEAR(r.at(8, 8)[c], e[c], kTenBit);

    s = plain();
    s.saturation = 0;
    const Readback grey = h.draw({16, 16}, s);
    CHECK_NEAR(grey.at(8, 8)[0], (100 - 16) / 219.0, kTenBit);
    CHECK_NEAR(grey.at(8, 8)[2], (100 - 16) / 219.0, kTenBit);

    s.gamma = 2.4f;
    CHECK_NEAR(h.draw({16, 16}, s).at(8, 8)[0], srgbInverseEotf(std::pow((100 - 16) / 219.0, 2.4)), kTenBit);

    s = plain();
    s.matrix = Matrix::Bt601;
    CHECK_NEAR(h.draw({16, 16}, s).at(8, 8)[0], referenceRgb(Matrix::Bt601, 16, y0, cb, cr)[0], kTenBit);
}

TEST(chroma_is_interpolated_at_its_true_position) {
    // A straight chroma ramp must stay straight: a sample taken half a pixel off would show as a constant shift.
    GpuHarness& h = GpuHarness::get();
    for (PixelFormat pixel : {PixelFormat::P216, PixelFormat::UYVY}) {
        TestFrame f = TestFrame::make(pixel, 128, 4);
        const int unit = pixel == PixelFormat::P216 ? 256 : 1;
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 128; ++x) f.setYcc(x, y, 126 * unit, 128 * unit, (64 + x) * unit);
        const Readback r = h.show(f.frame, {128, 4}, plain());
        for (int x = 4; x < 124; ++x) {
            const double red = clamp01((126 - 16) / 219.0 + 1.5748 * (64 + x - 128) / 224.0);
            CHECK_NEAR(r.at(x, 1)[0], red, 0.8 * kTenBit);
        }
    }
}

TEST(hdr_passes_through_untouched) {
    GpuHarness& h = GpuHarness::get();
    TestFrame f = TestFrame::make(PixelFormat::P216, 64, 2);
    f.frame.color = {Matrix::Bt2020, Transfer::Pq, Primaries::Bt2020};
    for (int x = 0; x < 64; ++x) for (int y = 0; y < 2; ++y) f.setYcc(x, y, 4096 + x * 876, 32768 - x * 100, 32768 + x * 60);
    const Readback r = h.show(f.frame, {64, 2, VK_FORMAT_A2B10G10R10_UNORM_PACK32, SurfaceEncoding::Hdr10}, plain());
    for (int x = 0; x < 64; x += 2) {
        const Vec3 e = referenceRgb(Matrix::Bt2020, 16, 4096 + x * 876, 32768 - x * 100, 32768 + x * 60);
        for (std::size_t c = 0; c < 3; ++c) CHECK_NEAR(r.at(x, 0)[c], e[c], 0.6 * kTenBit);
    }
}

namespace {

/// BT.2390-8 section 5.4.1, written out from the report, in double precision.
double bt2390(double nits, double sourcePeak, double displayPeak) {
    const double lw = pqInverseEotf(sourcePeak / 10000), lmax = pqInverseEotf(displayPeak / 10000) / lw;
    const double e1 = std::min(1.0, pqInverseEotf(nits / 10000) / lw);
    const double ks = 1.5 * lmax - 0.5;
    double e2 = e1;
    if (e1 >= ks) {
        const double t = (e1 - ks) / (1 - ks);
        e2 = (2 * t * t * t - 3 * t * t + 1) * ks + (t * t * t - 2 * t * t + t) * (1 - ks) + (-2 * t * t * t + 3 * t * t) * lmax;
    }
    return pqEotf(e2 * lw) * 10000;
}

Vec3 fitted(Vec3 c, Vec3 weights) {
    const double y = c[0] * weights[0] + c[1] * weights[1] + c[2] * weights[2];
    const double low = std::min({c[0], c[1], c[2]});
    if (low < 0 && y > 0) for (double& v : c) v = y + (v - y) * y / (y - low);
    return c;
}

Vec3 toneMapped(Vec3 nits, double sourcePeak, const Mat3& gamut, Vec3 weights) {
    const double top = std::max({nits[0], nits[1], nits[2]});
    const double gain = top > 0 ? bt2390(top, sourcePeak, 203) / top / 203 : 0;
    Vec3 c = fitted(gamut * Vec3{nits[0] * gain, nits[1] * gain, nits[2] * gain}, weights);
    for (double& v : c) v = clamp01(srgbInverseEotf(clamp01(v)));
    return c;
}

Vec3 hlgNits(Vec3 signal) {
    Vec3 scene;
    for (std::size_t i = 0; i < 3; ++i) scene[i] = hlgInverseOetf(signal[i]);
    const double y = 0.2627 * scene[0] + 0.6780 * scene[1] + 0.0593 * scene[2];
    for (double& v : scene) v *= 1000 * std::pow(std::max(y, 1e-6), 0.2);
    return scene;
}

}  // namespace

TEST(hdr_tone_maps_to_the_reference) {
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    std::mt19937 rng(4);
    const Vec3 w709 = {0.2126, 0.7152, 0.0722}, wP3 = {0.2290, 0.6917, 0.0793};
    for (Transfer transfer : {Transfer::Pq, Transfer::Hlg}) {
        TestFrame f = TestFrame::make(PixelFormat::P216, 128, 2);
        f.frame.color = {Matrix::Bt2020, transfer, Primaries::Bt2020};
        std::vector<std::array<int, 3>> codes(64);
        for (auto& c : codes) {
            // Start from a valid R'G'B' so that nothing is clipped before tone mapping.
            const auto random = [&] { return static_cast<double>(rng() % 1000) / 1000 * 0.75; };
            const double red = random(), green = random();
            const Vec3 rgb = {red, green, random()};
            const Vec3 ycc = rgbToYcc(Matrix::Bt2020) * rgb;
            c = {static_cast<int>(256 * (16 + 219 * ycc[0])), static_cast<int>(256 * (128 + 224 * ycc[1])), static_cast<int>(256 * (128 + 224 * ycc[2]))};
        }
        for (int x = 0; x < 128; ++x) for (int y = 0; y < 2; ++y) {
            const auto& c = codes[static_cast<std::size_t>(x / 2)];
            f.setYcc(x, y, c[0], c[1], c[2]);
        }
        h.renderer().upload(f.frame);
        for (SurfaceEncoding surface : {SurfaceEncoding::Srgb, SurfaceEncoding::DisplayP3}) {
            const Readback r = h.draw({128, 2, VK_FORMAT_A2B10G10R10_UNORM_PACK32, surface}, plain());
            const bool p3 = surface == SurfaceEncoding::DisplayP3;
            for (std::size_t i = 0; i < codes.size(); ++i) {
                const Vec3 signal = referenceRgb(Matrix::Bt2020, 16, codes[i][0], codes[i][1], codes[i][2]);
                Vec3 nits = {pqEotf(signal[0]) * 10000, pqEotf(signal[1]) * 10000, pqEotf(signal[2]) * 10000};
                if (transfer == Transfer::Hlg) nits = hlgNits(signal);
                const Vec3 e = toneMapped(nits, 1000, p3 ? bt2020ToDisplayP3() : primariesToPrimaries(Primaries::Bt2020, Primaries::Bt709), p3 ? wP3 : w709);
                for (std::size_t c = 0; c < 3; ++c) CHECK_NEAR(r.at(static_cast<int>(i) * 2, 0)[c], e[c], 2.5 * kTenBit);
            }
        }
        if (transfer == Transfer::Hlg) {
            const Readback r = h.draw({128, 2, VK_FORMAT_A2B10G10R10_UNORM_PACK32, SurfaceEncoding::Hdr10}, plain());
            for (std::size_t i = 0; i < codes.size(); ++i) {
                const Vec3 nits = hlgNits(referenceRgb(Matrix::Bt2020, 16, codes[i][0], codes[i][1], codes[i][2]));
                for (std::size_t c = 0; c < 3; ++c) CHECK_NEAR(r.at(static_cast<int>(i) * 2, 0)[c], pqInverseEotf(nits[c] / 10000), 1.5 * kTenBit);
            }
        }
    }
}

TEST(diffuse_white_stays_bright_after_tone_mapping) {
    // The point of the roll-off: 203 nit "paper white" must not come out grey.
    CHECK(srgbInverseEotf(bt2390(203, 1000, 203) / 203) > 0.8);
    CHECK_NEAR(bt2390(10, 1000, 203), 10, 0.5);
}

TEST(dither_is_unbiased_and_small) {
    GpuHarness& h = GpuHarness::get();
    TestFrame f = TestFrame::make(PixelFormat::P216, 64, 64);
    const double level = 0.3 + 0.4 / 255;
    for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) f.setYcc(x, y, static_cast<int>(256 * (16 + 219 * level)), 32768, 32768);
    PictureSettings s;
    const Readback r = h.show(f.frame, {64, 64, VK_FORMAT_R8G8B8A8_UNORM}, s);
    double sum = 0;
    for (const Pixel& p : r.pixels) {
        sum += p[1];
        CHECK_NEAR(p[1], level, 1.01 / 255);
    }
    CHECK_NEAR(sum / static_cast<double>(r.pixels.size()), level, 0.06 / 255);
}

// ---------------------------------------------------------------------------------------------------------
// Alpha

TEST(alpha_comes_out_straight) {
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    for (PixelFormat pixel : {PixelFormat::UYVA, PixelFormat::PA16, PixelFormat::NB48, PixelFormat::NB4G}) {
        TestFrame f = TestFrame::make(pixel, 64, 4, 16);
        const int unit = f.frame.format.bitDepth() == 16 ? 256 : 1, top = 256 * unit - 1;
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 64; ++x) {
            f.setYcc(x, y, 150 * unit, 100 * unit, 160 * unit);
            f.setAlpha(x, y, top * x / 63);
        }
        const Vec3 e = referenceRgb(Matrix::Bt709, 8, 150, 100, 160);
        const Readback r = h.show(f.frame, {64, 4, VK_FORMAT_R8G8B8A8_UNORM}, plain());
        CHECK_NEAR(r.at(0, 0)[3], 0, 0);
        for (int x = 8; x < 64; ++x) {
            CHECK_NEAR(r.at(x, 1)[3], top * x / 63 / static_cast<double>(top), 0.51 / 255);
            for (std::size_t c = 0; c < 3; ++c) CHECK_NEAR(r.at(x, 1)[c], e[c], 1.0 / 255);  // Not darkened by the alpha.
        }
        // Scaled, the visible colour must still not be contaminated by what is hidden behind alpha 0.
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 32; ++x) f.setYcc(x, y, 235 * unit, 128 * unit, 128 * unit), f.setAlpha(x, y, 0);
        for (int y = 0; y < 4; ++y) for (int x = 32; x < 64; ++x) f.setAlpha(x, y, top);
        const Readback scaled = h.show(f.frame, {96, 6, VK_FORMAT_R8G8B8A8_UNORM}, plain());
        for (int x = 52; x < 96; ++x) for (std::size_t c = 0; c < 3; ++c) CHECK_NEAR(scaled.at(x, 3)[c], e[c], 2.0 / 255);

        PictureSettings opaque = plain();
        opaque.useAlpha = false;
        CHECK_NEAR(h.draw({64, 4, VK_FORMAT_R8G8B8A8_UNORM}, opaque).at(3, 0)[3], 1, 0);
    }
}

TEST(on_black_equals_blending_over_black) {
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    TestFrame f = TestFrame::make(PixelFormat::PA16, 64, 4, 16);
    for (int y = 0; y < 4; ++y) for (int x = 0; x < 64; ++x) {
        f.setYcc(x, y, 150 * 256, 100 * 256, 160 * 256);
        f.setAlpha(x, y, 65535 * x / 63);
    }
    PictureSettings s = plain();
    for (const auto& [w, hgt] : {std::pair{64, 4}, {128, 8}}) {
        s.opaque = false;
        const Readback open = h.show(f.frame, {w, hgt, VK_FORMAT_R8G8B8A8_UNORM}, s);
        s.opaque = true;
        const Readback flat = h.draw({w, hgt, VK_FORMAT_R8G8B8A8_UNORM}, s);
        for (int x = 0; x < w; ++x) {
            CHECK_NEAR(flat.at(x, 1)[3], 1, 0);
            for (std::size_t c = 0; c < 3; ++c) CHECK_NEAR(flat.at(x, 1)[c], open.at(x, 1)[c] * open.at(x, 1)[3], 1.5 / 255);
        }
    }
}

TEST(keying_removes_the_screen_and_its_spill) {
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    const PixelFormat formats[] = {PixelFormat::P216, PixelFormat::NA48, PixelFormat::BGRA, PixelFormat::BGRX, PixelFormat::RGBA, PixelFormat::RGBX};
    for (PixelFormat pixel : formats) {
        TestFrame f = TestFrame::make(pixel, 48, 8);
        const auto paint = [&](int x0, Vec3 rgb) {
            const Vec3 c = rgbToYcc(Matrix::Bt709) * rgb;
            const int unit = 1 << (f.frame.format.bitDepth() - 8);
            const auto code = [](double v) { return static_cast<int>(std::lround(v)); };
            for (int y = 0; y < 8; ++y) for (int x = x0; x < x0 + 16; ++x) {
                if (f.frame.format.isRgb()) f.setRgb(x, y, code(255 * rgb[0]), code(255 * rgb[1]), code(255 * rgb[2]), 255);
                else f.setYcc(x, y, code(unit * (16 + 219 * c[0])), code(unit * (128 + 224 * c[1])), code(unit * (128 + 224 * c[2])));
            }
        };
        paint(0, {0.1, 0.85, 0.15});     // Unevenly lit screen.
        paint(16, {0.8, 0.6, 0.5});      // Skin.
        paint(32, {0.6, 0.72, 0.6});     // Grey hair with green light on it.
        PictureSettings s = plain();
        s.key = true;
        const Readback r = h.show(f.frame, {48, 8, VK_FORMAT_R8G8B8A8_UNORM}, s);
        bool right = CHECK_NEAR(r.at(6, 4)[3], 0, 0.01);
        right &= CHECK_NEAR(r.at(24, 4)[3], 1, 0.01);
        right &= CHECK_NEAR(r.at(24, 4)[0], 0.8, 0.02);
        right &= CHECK_NEAR(r.at(24, 4)[1], 0.6, 0.02);
        right &= CHECK_NEAR(r.at(24, 4)[2], 0.5, 0.02);
        right &= CHECK_NEAR(r.at(40, 4)[3], 1, 0.02);
        right &= CHECK_NEAR(std::max(r.at(40, 4)[1] - r.at(40, 4)[0], 0.0), 0, 0.05);
        if (!right) std::printf("    with %s\n", toString(pixel));
    }
}

TEST(keying_leaves_everything_else_as_it_is) {
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    for (Matrix matrix : {Matrix::Bt601, Matrix::Bt709, Matrix::Bt2020}) {
        TestFrame f = TestFrame::make(PixelFormat::BGRA, 64, 2);
        for (int x = 0; x < 64; ++x) for (int y = 0; y < 2; ++y) f.setRgb(x, y, 100 + x, 60 + x / 2, 90 + x, 100 + 2 * x);
        f.frame.color.matrix = matrix;
        PictureSettings s = plain();
        s.useAlpha = true;
        s.contrast = 1.2f;
        s.brightness = 0.05f;
        s.saturation = 0.7f;
        const Readback without = h.show(f.frame, {64, 2, VK_FORMAT_R8G8B8A8_UNORM}, s);
        s.key = true;
        const Readback with = h.show(f.frame, {64, 2, VK_FORMAT_R8G8B8A8_UNORM}, s);
        CHECK_NEAR(worstError(with, [&](int x, int y) { return without.at(x, y); }), 0, 1.01 / 255);
    }
}

// ---------------------------------------------------------------------------------------------------------
// Stereo

TEST(eyes_never_bleed_into_each_other) {
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    for (StereoLayout layout : {StereoLayout::SideBySide, StereoLayout::TopBottom}) {
        const bool sbs = layout == StereoLayout::SideBySide;
        for (PixelFormat pixel : {PixelFormat::UYVY, PixelFormat::P216}) {
            const int unit = pixel == PixelFormat::P216 ? 256 : 1;
            TestFrame f = TestFrame::make(pixel, 128, 64);
            for (int y = 0; y < 64; ++y) for (int x = 0; x < 128; ++x) {
                const bool second = sbs ? x >= 64 : y >= 32;
                f.setYcc(x, y, (second ? 200 : 60) * unit, (second ? 60 : 180) * unit, (second ? 180 : 60) * unit);
            }
            const Vec3 first = referenceRgb(Matrix::Bt709, 8, 60, 180, 60), last = referenceRgb(Matrix::Bt709, 8, 200, 60, 180);
            for (bool swap : {false, true}) {
                PictureSettings s = plain();
                s.layout = layout;
                s.swapEyes = swap;
                for (const auto& [w, hgt] : {std::pair{128, 64}, {200, 100}, {80, 40}, {128, 90}, {190, 64}}) {
                    const Readback r = h.show(f.frame, {w, hgt}, s);
                    const double worst = worstError(r, [&](int x, int y) {
                        const bool second = (sbs ? x >= w / 2 : y >= hgt / 2) != swap;
                        const Vec3& e = second ? last : first;
                        return Pixel{e[0], e[1], e[2], 1};
                    });
                    if (!CHECK_NEAR(worst, 0, 2 * kTenBit)) std::printf("    layout %d swap %d size %dx%d\n", static_cast<int>(layout), swap, w, hgt);
                }
            }
        }
    }
}

TEST(a_single_eye_fills_the_target) {
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    for (StereoLayout layout : {StereoLayout::Mono, StereoLayout::SideBySide, StereoLayout::TopBottom}) {
        const bool sbs = layout == StereoLayout::SideBySide, tb = layout == StereoLayout::TopBottom;
        // A ramp within each eye proves the scale, its level the choice of eye.
        TestFrame f = TestFrame::make(PixelFormat::P216, 128, 64);
        const int eyeW = sbs ? 64 : 128, eyeH = tb ? 32 : 64;
        for (int y = 0; y < 64; ++y) for (int x = 0; x < 128; ++x) {
            const bool second = (sbs && x >= 64) || (tb && y >= 32);
            const double level = (second ? 0.5 : 0.0) + 0.2 * (x % eyeW + 0.5) / eyeW + 0.2 * (y % eyeH + 0.5) / eyeH;
            f.setYcc(x, y, static_cast<int>(256 * (16 + 219 * level)), 32768, 32768);
        }
        for (bool swap : {false, true}) {
            PictureSettings s = plain();
            s.layout = layout;
            s.swapEyes = swap;
            s.singleEye = true;
            for (const auto& [w, hgt] : {std::pair{eyeW, eyeH}, {200, 100}, {eyeW, 90}, {190, eyeH}}) {
                const Readback r = h.show(f.frame, {w, hgt}, s);
                const double base = swap && layout != StereoLayout::Mono ? 0.5 : 0.0;
                for (const auto& [u, v] : {std::pair{0.25, 0.25}, {0.75, 0.25}, {0.5, 0.5}, {0.25, 0.75}, {0.75, 0.75}}) {
                    const int x = static_cast<int>(u * w), y = static_cast<int>(v * hgt);
                    if (!CHECK_NEAR(r.at(x, y)[1], base + 0.2 * (x + 0.5) / w + 0.2 * (y + 0.5) / hgt, 0.004)) {
                        std::printf("    layout %d swap %d size %dx%d at %d,%d\n", static_cast<int>(layout), swap, w, hgt, x, y);
                    }
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------------------
// Scaling

namespace {

TestFrame greyFrame(int w, int h, const std::function<double(int, int)>& level) {
    TestFrame f = TestFrame::make(PixelFormat::P216, w, h);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) f.setYcc(x, y, static_cast<int>(256 * (16 + 219 * clamp01(level(x, y)))), 32768, 32768);
    return f;
}

}  // namespace

TEST(enlarging_matches_the_reference_filter) {
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    std::mt19937 rng(6);
    std::vector<double> noise(64 * 48);
    for (double& v : noise) v = 0.2 + 0.6 * static_cast<double>(rng() % 1000) / 1000;
    const auto level = [&](int x, int y) { return noise[static_cast<std::size_t>(std::clamp(y, 0, 47) * 64 + std::clamp(x, 0, 63))]; };
    const Readback r = h.show(greyFrame(64, 48, level).frame, {101, 77}, plain());
    // The same two-pass filter, evaluated from the definition of the plan.
    const AxisPlan px = planAxis(64, 101, 1, plain().sharpness), py = planAxis(48, 77, 1, plain().sharpness);
    const auto filter = [](const AxisPlan& p, int i, const std::function<double(int)>& at) {
        const float* head = &p.texels[static_cast<std::size_t>(i * 4)];
        const int nearest = static_cast<int>(head[3]);
        double sum = 0, low = 1e9, high = -1e9;
        for (int t = 0; t < p.taps; ++t) {
            const double v = at(std::clamp(static_cast<int>(head[0]) + t, static_cast<int>(head[1]), static_cast<int>(head[2])));
            sum += v * static_cast<double>(p.texels[static_cast<std::size_t>(((1 + t / 4) * p.outSize + i) * 4 + t % 4)]);
            if (t >= nearest >> 8 && t <= (nearest & 255)) low = std::min(low, v), high = std::max(high, v);
        }
        return std::max(0.0, sum + 0.8 * (std::clamp(sum, low, high) - sum));
    };
    double worst = 0;
    for (int y = 0; y < 77; ++y) {
        for (int x = 0; x < 101; ++x) {
            const double e = filter(py, y, [&](int sy) { return filter(px, x, [&](int sx) { return level(sx, sy); }); });
            worst = std::max(worst, std::fabs(r.at(x, y)[1] - clamp01(e)));
        }
    }
    CHECK_NEAR(worst, 0, 1.5 * kTenBit);
}

TEST(scaling_keeps_flat_areas_flat_and_ramps_straight) {
    GpuHarness& h = GpuHarness::get();
    for (const auto& [w, hgt] : {std::pair{97, 50}, {300, 200}, {128, 72}, {33, 19}, {256, 72}, {128, 144}}) {
        const Readback flat = h.show(greyFrame(128, 72, [](int, int) { return 0.4; }).frame, {w, hgt}, plain());
        CHECK_NEAR(worstError(flat, [](int, int) { return Pixel{0.4, 0.4, 0.4, 1}; }), 0, 1.5 * kTenBit);
        const Readback ramp = h.show(greyFrame(128, 72, [](int x, int) { return 0.1 + 0.8 * (x + 0.5) / 128; }).frame, {w, hgt}, plain());
        for (int x = w / 8; x < w - w / 8; ++x) CHECK_NEAR(ramp.at(x, hgt / 2)[0], 0.1 + 0.8 * (x + 0.5) / w, 3 * kTenBit);
    }
}

TEST(shrinking_averages_light_not_code_values) {
    GpuHarness& h = GpuHarness::get();
    const Readback r = h.show(greyFrame(256, 256, [](int x, int y) { return (x + y) % 2 ? 1.0 : 0.0; }).frame, {64, 64}, plain());
    // Half the pixels at full power: about 0.71 with the square-law approximation, where averaging codes gives 0.5.
    for (int y = 8; y < 56; y += 5) for (int x = 8; x < 56; x += 5) CHECK_NEAR(r.at(x, y)[1], std::sqrt(0.5), 0.02);
}

TEST(sharp_edges_do_not_ring) {
    GpuHarness& h = GpuHarness::get();
    PictureSettings s = plain();
    s.sharpness = 1;
    const auto edge = greyFrame(64, 8, [](int x, int) { return x < 32 ? 0.2 : 0.8; });
    for (int w : {160, 40}) {
        const Readback r = h.show(edge.frame, {w, 8}, s);
        double low = 1, high = 0;
        for (int x = 0; x < w; ++x) low = std::min(low, r.at(x, 4)[0]), high = std::max(high, r.at(x, 4)[0]);
        CHECK(low > 0.2 - 0.02);   // Without the limiter, overshoot is about 0.05.
        CHECK(high < 0.8 + 0.02);
    }
}

// ---------------------------------------------------------------------------------------------------------
// Interlaced video

namespace {

/// One field of a scene that slides sideways by `speed` pixels per field.
TestFrame fieldOf(int index, int width, int height, double speed, bool wrongTiming = false) {
    const int parity = (index + (wrongTiming ? 1 : 0)) & 1;
    TestFrame f = TestFrame::make(PixelFormat::P216, width, height / 2, 0, parity ? FieldMode::Field1 : FieldMode::Field0);
    for (int y = 0; y < height / 2; ++y) for (int x = 0; x < width; ++x) {
        const double u = x - index * speed, v = y * 2 + parity;
        const double level = 0.5 + 0.2 * std::sin(u * 0.4) + 0.2 * std::sin(v * 1.9);  // Fine vertical detail.
        f.setYcc(x, y, static_cast<int>(256 * (16 + 219 * level)), 32768, 32768);
    }
    return f;
}

double sceneLevel(double u, int v) { return 0.5 + 0.2 * std::sin(u * 0.4) + 0.2 * std::sin(v * 1.9); }

}  // namespace

TEST(still_interlaced_pictures_regain_full_detail) {
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    h.reset();
    Readback r;
    for (int i = 0; i < 6; ++i) r = h.show(fieldOf(i, 64, 48, 0).frame, {64, 48}, plain());
    CHECK_NEAR(worstError(r, [](int x, int y) { const double v = sceneLevel(x, y); return Pixel{v, v, v, 1}; }), 0, 2 * kTenBit);

    // Without history only half the lines are real, so the same picture cannot be exact.
    h.reset();
    r = h.show(fieldOf(0, 64, 48, 0).frame, {64, 48}, plain());
    CHECK(worstError(r, [](int x, int y) { const double v = sceneLevel(x, y); return Pixel{v, v, v, 1}; }) > 0.05);
}

TEST(moving_interlaced_pictures_do_not_comb) {
    GpuHarness& h = GpuHarness::get();
    h.reset();
    // A bright bar moving 6 pixels per field over black. Combing would leave bright lines behind it.
    const auto barField = [](int i) {
        const int parity = i & 1;
        TestFrame f = TestFrame::make(PixelFormat::P216, 128, 24, 0, parity ? FieldMode::Field1 : FieldMode::Field0);
        for (int y = 0; y < 24; ++y) for (int x = 0; x < 128; ++x) {
            const bool in = x >= 10 + i * 6 && x < 30 + i * 6;
            f.setYcc(x, y, 256 * (in ? 235 : 16), 32768, 32768);
        }
        return f;
    };
    Readback r;
    int last = 0;
    for (int i = 0; i < 9; ++i) r = h.show(barField(last = i).frame, {128, 48}, plain());
    for (int y = 2; y < 46; ++y) {
        for (int x = 0; x < 128; ++x) {
            const int from = 10 + last * 6, to = 30 + last * 6;
            if (std::abs(x - from) < 3 || std::abs(x - to) < 3) continue;
            CHECK_NEAR(r.at(x, y)[1], x >= from && x < to ? 1 : 0, 0.03);
        }
    }
}

TEST(repeated_field_parity_falls_back_safely) {
    GpuHarness& h = GpuHarness::get();
    h.reset();
    for (int i = 0; i < 5; ++i) h.show(fieldOf(i, 64, 48, 0).frame, {64, 48}, plain());
    // A field went missing, so the next has the same parity as the one before. Its own lines must be exact.
    const Readback r = h.show(fieldOf(6, 64, 48, 0).frame, {64, 48}, plain());
    for (int y = 0; y < 48; y += 2) for (int x = 0; x < 64; ++x) CHECK_NEAR(r.at(x, y)[1], sceneLevel(x, y), 2 * kTenBit);
}

TEST(both_fields_of_a_burst_enter_the_history) {
    GpuHarness& h = GpuHarness::get();
    h.reset();
    Readback r;
    for (int i = 0; i < 6; i += 2) {
        h.renderer().upload(fieldOf(i, 64, 48, 0).frame);
        h.renderer().upload(fieldOf(i + 1, 64, 48, 0).frame);
        r = h.draw({64, 48}, plain());
    }
    CHECK_NEAR(worstError(r, [](int x, int y) { const double v = sceneLevel(x, y); return Pixel{v, v, v, 1}; }), 0, 2 * kTenBit);
    // Redrawing must not advance the history.
    r = h.draw({64, 48}, plain());
    r = h.draw({64, 48}, plain());
    CHECK_NEAR(worstError(r, [](int x, int y) { const double v = sceneLevel(x, y); return Pixel{v, v, v, 1}; }), 0, 2 * kTenBit);
}

TEST(interleaved_frames_are_taken_apart) {
    GpuHarness& h = GpuHarness::get();
    h.reset();
    TestFrame f = TestFrame::make(PixelFormat::UYVY, 64, 48, 8, FieldMode::Interleaved);
    for (int y = 0; y < 48; ++y) for (int x = 0; x < 64; ++x) f.setYcc(x, y, 40 + y * 4, 128, 128);
    Readback r;
    for (int i = 0; i < 3; ++i) r = h.show(f.frame, {64, 48}, plain());
    CHECK_NEAR(worstError(r, [](int, int y) { const double v = (24 + y * 4) / 219.0; return Pixel{v, v, v, 1}; }), 0, 2 * kTenBit);
}

// ---------------------------------------------------------------------------------------------------------
// Robustness

TEST(source_format_may_change_at_any_time) {
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    std::mt19937 rng(8);
    const PixelFormat formats[] = {PixelFormat::UYVY, PixelFormat::P216, PixelFormat::UYVA, PixelFormat::PA16,
                                   PixelFormat::NV12, PixelFormat::BGRA, PixelFormat::NA48, PixelFormat::NB4G};
    for (int i = 0; i < 80; ++i) {
        const int w = 2 * static_cast<int>(1 + rng() % 200), hgt = 2 * static_cast<int>(1 + rng() % 100);
        const FieldMode field = rng() % 3 ? FieldMode::Progressive : (rng() % 2 ? FieldMode::Field0 : FieldMode::Field1);
        TestFrame f = TestFrame::make(formats[rng() % 8], w, hgt, static_cast<int>(rng() % 3) * 16, field);
        f.frame.color = {static_cast<Matrix>(rng() % 3), static_cast<Transfer>(rng() % 3), static_cast<Primaries>(rng() % 2)};
        PictureSettings s;
        s.layout = static_cast<StereoLayout>(rng() % 3);
        s.swapEyes = rng() % 2;
        s.key = rng() % 3 == 0;
        s.sharpness = static_cast<float>(rng() % 11) / 10;
        const int outW = 2 * static_cast<int>(1 + rng() % 300), outH = 2 * static_cast<int>(1 + rng() % 200);
        const VkFormat out = rng() % 2 ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        const Readback r = h.show(f.frame, {outW, outH, out, static_cast<SurfaceEncoding>(rng() % 4)}, s);
        CHECK_EQ(r.pixels.size(), static_cast<std::size_t>(outW * outH));
        if (rng() % 7 == 0) h.renderer().clear();
    }
}

namespace {
std::map<VkDeviceMemory, VkDeviceSize> gMemory;
PFN_vkAllocateMemory gRealAllocate;
PFN_vkFreeMemory gRealFree;

VKAPI_ATTR VkResult VKAPI_CALL allocateAndCount(VkDevice device, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* a, VkDeviceMemory* memory) {
    const VkResult result = gRealAllocate(device, info, a, memory);
    if (result == VK_SUCCESS) gMemory[*memory] = info->allocationSize;
    return result;
}
VKAPI_ATTR void VKAPI_CALL freeAndCount(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* a) {
    gMemory.erase(memory);
    gRealFree(device, memory, a);
}
}  // namespace

TEST(clearing_gives_the_memory_back) {
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    VkApi& vk = h.gpu().vk;
    gRealAllocate = std::exchange(vk.AllocateMemory, allocateAndCount);
    gRealFree = std::exchange(vk.FreeMemory, freeAndCount);
    const auto inUse = [] {
        VkDeviceSize sum = 0;
        for (const auto& [memory, size] : gMemory) sum += size;
        return static_cast<double>(sum) / (1 << 20);
    };
    for (const FieldMode field : {FieldMode::Progressive, FieldMode::Interleaved}) {
        h.reset();
        TestFrame f = TestFrame::make(PixelFormat::P216, 1920, 1080, 0, field);
        for (int y = 0; y < 1080; ++y) for (int x = 0; x < 1920; ++x) f.setYcc(x, y, 256 * (40 + y / 8), 32768, 32768);
        const Readback before = h.show(f.frame, {640, 360}, plain());
        CHECK(inUse() > 16);
        h.renderer().clear();
        CHECK(!h.renderer().hasPicture());
        CHECK(inUse() < 1);
        // It makes no difference to the pictures that follow, whatever their size.
        const Readback after = h.show(f.frame, {640, 360}, plain());
        CHECK(before.pixels == after.pixels);
        h.renderer().clear();
        h.renderer().clear();
        const Readback small = h.show(TestFrame::make(PixelFormat::UYVY, 16, 16).frame, {16, 16}, plain());
        CHECK_EQ(small.pixels.size(), 256u);
        CHECK(inUse() < 1);
    }
    h.reset();
    vk.AllocateMemory = gRealAllocate;
    vk.FreeMemory = gRealFree;
}

TEST(built_in_patterns_render) {
    NoValidationErrors guard;
    GpuHarness& h = GpuHarness::get();
    for (TestPattern pattern : {TestPattern::Motion, TestPattern::Stereo, TestPattern::Cutout, TestPattern::Hdr}) {
        std::vector<uint8_t> pixels(testPatternBytes(pattern));
        drawTestPattern(pattern, 30, pixels.data());
        VideoFrame f;
        f.format = testPatternFormat(pattern);
        f.planes = *describePlanes(f.format);
        f.data = pixels.data();
        if (pattern == TestPattern::Hdr) f.color = {Matrix::Bt2020, Transfer::Pq, Primaries::Bt2020};
        const Readback r = h.show(f, {f.format.width / 2, f.format.height / 2, VK_FORMAT_R8G8B8A8_UNORM}, plain());
        if (pattern == TestPattern::Motion) {
            CHECK_NEAR(r.at(68, 100)[0], 0.75, 0.01);   // First bar: 75% white.
            CHECK_NEAR(r.at(68, 100)[2], 0.75, 0.01);
            CHECK_NEAR(r.at(890, 100)[2], 0.75, 0.01);  // Last bar: blue.
            CHECK_NEAR(r.at(890, 100)[0], 0, 0.01);
        }
        if (pattern == TestPattern::Cutout) {
            CHECK_NEAR(r.at(5, 5)[3], 0, 0);
            CHECK_NEAR(r.at(320, 180)[3], 1, 0);
        }
    }
}
