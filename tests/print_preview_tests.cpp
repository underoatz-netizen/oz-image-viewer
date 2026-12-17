// print_preview_tests.cpp - dependency-free tests for the pure print preview
// helpers in src/viewer/print_job.hpp: white-matted area-average thumbnail,
// BGR24 downscale, and quarter-turn rotation.
#include "print_job.hpp"

#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(expr) do { \
    ++g_checks; \
    if (!(expr)) { \
        ++g_failures; \
        std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #expr, __FILE__, __LINE__); \
    } \
} while (0)

using namespace oz::viewer;

struct rgb {
    std::uint8_t b = 0;
    std::uint8_t g = 0;
    std::uint8_t r = 0;
};

rgb pixel_at(const print_bgr24_dib& dib, int x, int y) {
    const std::size_t off = static_cast<std::size_t>(y) *
                                static_cast<std::size_t>(dib.stride) +
                            static_cast<std::size_t>(x) * 3u;
    return rgb{dib.pixels[off], dib.pixels[off + 1], dib.pixels[off + 2]};
}

bool pixel_is(const print_bgr24_dib& dib, int x, int y, std::uint8_t b,
              std::uint8_t g, std::uint8_t r) {
    const rgb p = pixel_at(dib, x, y);
    return p.b == b && p.g == g && p.r == r;
}

// Build a validated opaque BGR24 DIB via the PBGRA composition helper.
print_bgr24_dib make_dib(
    int w, int h,
    const std::function<rgb(int x, int y)>& fn) {
    std::vector<std::uint8_t> pbgra(
        static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const rgb c = fn(x, y);
            const std::size_t off =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                 static_cast<std::size_t>(x)) *
                4u;
            pbgra[off + 0] = c.b;
            pbgra[off + 1] = c.g;
            pbgra[off + 2] = c.r;
            pbgra[off + 3] = 255;
        }
    }
    return compose_pbgra_over_white_to_bgr24(pbgra.data(), w, h, w * 4);
}

void test_thumbnail_white_matte_and_stride() {
    // 3x1: opaque, semi-transparent (A=128), fully transparent (A=0).
    std::vector<std::uint8_t> src(3 * 4, 0);
    src[0] = 10; src[1] = 20; src[2] = 30; src[3] = 255;
    src[4] = 64; src[5] = 32; src[6] = 0;  src[7] = 128;
    src[8] = 0;  src[9] = 0;  src[10] = 0; src[11] = 0;
    const auto t = make_print_preview_thumbnail(src.data(), 3, 1, 12, 256);
    CHECK(t.error == print_error::none);
    CHECK(t.is_valid());
    CHECK(t.width == 3 && t.height == 1);
    CHECK(t.stride == 12);  // 9 bytes aligned to 4
    if (t.width == 3 && t.height == 1) {
        CHECK(pixel_is(t, 0, 0, 10, 20, 30));
        CHECK(pixel_is(t, 1, 0, 191, 159, 127));  // premul + (255-128)=127
        CHECK(pixel_is(t, 2, 0, 255, 255, 255));  // transparent -> white
    }

    // Source row padding is skipped; destination padding bytes are zero.
    std::vector<std::uint8_t> padded(8 * 2, 0xEE);
    padded[0] = 5; padded[1] = 6; padded[2] = 7; padded[3] = 255;
    padded[8] = 0; padded[9] = 0; padded[10] = 0; padded[11] = 0;
    const auto t2 = make_print_preview_thumbnail(padded.data(), 1, 2, 8, 256);
    CHECK(t2.error == print_error::none);
    CHECK(t2.is_valid());
    CHECK(t2.width == 1 && t2.height == 2);
    CHECK(t2.stride == 4);  // 3 bytes aligned to 4
    if (t2.width == 1 && t2.height == 2) {
        CHECK(pixel_is(t2, 0, 0, 5, 6, 7));
        CHECK(pixel_is(t2, 0, 1, 255, 255, 255));
        CHECK(t2.pixels.size() == 8u);
        if (t2.pixels.size() == 8u) {
            CHECK(t2.pixels[3] == 0);
            CHECK(t2.pixels[7] == 0);
        }
    }
}

void test_thumbnail_downscale_and_no_upscale() {
    // 2x2 -> 1x1 area-average downscale.
    std::vector<std::uint8_t> src(4 * 4, 0);
    const std::uint8_t bvals[4] = {0, 100, 200, 100};
    for (int i = 0; i < 4; ++i) {
        src[static_cast<std::size_t>(i) * 4u + 0] = bvals[i];
        src[static_cast<std::size_t>(i) * 4u + 3] = 255;
    }
    {
        const auto t = make_print_preview_thumbnail(src.data(), 2, 2, 8, 1);
        CHECK(t.error == print_error::none);
        CHECK(t.is_valid());
        CHECK(t.width == 1 && t.height == 1);
        CHECK(pixel_is(t, 0, 0, 100, 0, 0));
    }
    // 4x1 -> 2x1 (two source columns averaged per destination pixel).
    {
        std::vector<std::uint8_t> row(4 * 4, 0);
        const std::uint8_t bs[4] = {10, 30, 50, 70};
        for (int i = 0; i < 4; ++i) {
            row[static_cast<std::size_t>(i) * 4u + 0] = bs[i];
            row[static_cast<std::size_t>(i) * 4u + 3] = 255;
        }
        const auto t = make_print_preview_thumbnail(row.data(), 4, 1, 16, 2);
        CHECK(t.error == print_error::none);
        CHECK(t.width == 2 && t.height == 1);
        CHECK(t.stride == 8);  // 6 bytes aligned to 4
        if (t.width == 2 && t.height == 1) {
            CHECK(pixel_is(t, 0, 0, 20, 0, 0));
            CHECK(pixel_is(t, 1, 0, 60, 0, 0));
        }
    }
    // Small image is never upscaled.
    {
        std::vector<std::uint8_t> small(2 * 4, 0);
        small[0] = 11; small[3] = 255;
        small[4] = 22; small[7] = 255;
        const auto t =
            make_print_preview_thumbnail(small.data(), 2, 1, 8, 256);
        CHECK(t.error == print_error::none);
        CHECK(t.width == 2 && t.height == 1);
        CHECK(pixel_is(t, 0, 0, 11, 0, 0));
        CHECK(pixel_is(t, 1, 0, 22, 0, 0));
        const auto t16 =
            make_print_preview_thumbnail(small.data(), 2, 1, 8, 16);
        CHECK(t16.width == 2 && t16.height == 1);
    }
}

void test_thumbnail_invalid_and_budget() {
    std::uint8_t bytes[4 * 4 * 4] = {0};
    CHECK(make_print_preview_thumbnail(nullptr, 1, 1, 4)
              .error == print_error::invalid_request);
    CHECK(make_print_preview_thumbnail(bytes, 0, 1, 4)
              .error == print_error::invalid_request);
    CHECK(make_print_preview_thumbnail(bytes, 1, 0, 4)
              .error == print_error::invalid_request);
    CHECK(make_print_preview_thumbnail(bytes, -1, 1, 4)
              .error == print_error::invalid_request);
    CHECK(make_print_preview_thumbnail(bytes, 1, 1, 4, 0)
              .error == print_error::invalid_request);
    CHECK(make_print_preview_thumbnail(bytes, 1, 1, 4, -5)
              .error == print_error::invalid_request);
    CHECK(make_print_preview_thumbnail(bytes, 2, 1, 4)
              .error == print_error::invalid_request);  // stride too small
    CHECK(make_print_preview_thumbnail(bytes, 65536, 1, 65536 * 4)
              .error == print_error::invalid_request);
    CHECK(make_print_preview_thumbnail(bytes, 1, 65536, 4)
              .error == print_error::invalid_request);

    // 4x4 opaque DIB = 12-byte stride * 4 rows = 48 bytes.
    std::vector<std::uint8_t> opaque16(16 * 4, 0);
    for (std::size_t i = 0; i < 16; ++i) {
        opaque16[i * 4 + 3] = 255;
    }
    {
        const auto denied =
            make_print_preview_thumbnail(opaque16.data(), 4, 4, 16, 256, 47);
        CHECK(denied.error == print_error::admission_denied);
        CHECK(denied.pixels.empty());
        const auto exact =
            make_print_preview_thumbnail(opaque16.data(), 4, 4, 16, 256, 48);
        CHECK(exact.error == print_error::none);
        CHECK(exact.is_valid());
        CHECK(exact.width == 4 && exact.height == 4);
        const auto unbounded =
            make_print_preview_thumbnail(opaque16.data(), 4, 4, 16, 256, 0);
        CHECK(unbounded.error == print_error::none);
        // Downscale changes the required budget: 2x2 dst = 8-byte stride * 2.
        const auto small_budget =
            make_print_preview_thumbnail(opaque16.data(), 4, 4, 16, 2, 16);
        CHECK(small_budget.error == print_error::none);
        CHECK(small_budget.width == 2 && small_budget.height == 2);
    }
}

void test_from_bgr24_thumbnail() {
    const auto src = make_dib(2, 2, [](int x, int y) -> rgb {
        const int i = y * 2 + x;
        return rgb{static_cast<std::uint8_t>(i == 0 ? 0 : i == 1 ? 100 : i == 2 ? 200 : 100),
                   static_cast<std::uint8_t>(10 + i * 10),
                   static_cast<std::uint8_t>(50 + i * 10)};
    });
    CHECK(src.is_valid());
    CHECK(src.width == 2 && src.height == 2);

    // No upscale keeps dimensions.
    {
        const auto same = make_print_preview_thumbnail_from_bgr24(src, 256);
        CHECK(same.error == print_error::none);
        CHECK(same.is_valid());
        CHECK(same.width == 2 && same.height == 2);
        CHECK(pixel_is(same, 0, 0, 0, 10, 50));
        CHECK(pixel_is(same, 1, 1, 100, 40, 80));
    }
    // Downscale to 1x1 averages all four pixels.
    {
        const auto t = make_print_preview_thumbnail_from_bgr24(src, 1);
        CHECK(t.error == print_error::none);
        CHECK(t.is_valid());
        CHECK(t.width == 1 && t.height == 1);
        // B avg = (0+100+200+100)/4 = 100
        // G avg = (10+20+30+40)/4 = 25
        // R avg = (50+60+70+80)/4 = 65
        CHECK(pixel_is(t, 0, 0, 100, 25, 65));
    }
    // Invalid source / max_dim.
    {
        const print_bgr24_dib empty;
        CHECK(make_print_preview_thumbnail_from_bgr24(empty)
                  .error == print_error::invalid_request);
        CHECK(make_print_preview_thumbnail_from_bgr24(src, 0)
                  .error == print_error::invalid_request);
        CHECK(make_print_preview_thumbnail_from_bgr24(src, -3)
                  .error == print_error::invalid_request);
        print_bgr24_dib bad;
        bad.width = 2;
        bad.height = 2;
        bad.stride = 8;
        bad.pixels.resize(4);
        CHECK(make_print_preview_thumbnail_from_bgr24(bad)
                  .error == print_error::invalid_request);
    }
    // Budget admission on the opaque-DIB helper.
    {
        const auto src4 = make_dib(4, 4, [](int x, int y) -> rgb {
            return rgb{static_cast<std::uint8_t>(x * 10),
                       static_cast<std::uint8_t>(y * 10), 0};
        });
        CHECK(src4.is_valid());
        const auto denied =
            make_print_preview_thumbnail_from_bgr24(src4, 256, 47);
        CHECK(denied.error == print_error::admission_denied);
        CHECK(denied.pixels.empty());
        const auto exact =
            make_print_preview_thumbnail_from_bgr24(src4, 256, 48);
        CHECK(exact.error == print_error::none);
        CHECK(exact.is_valid());
        const auto unbounded =
            make_print_preview_thumbnail_from_bgr24(src4, 256, 0);
        CHECK(unbounded.error == print_error::none);
    }
}

void test_rotation() {
    // 2x3 opaque source, pixel index i = y*2 + x encoded in B/G/R.
    const auto src = make_dib(2, 3, [](int x, int y) -> rgb {
        const int i = y * 2 + x;
        return rgb{static_cast<std::uint8_t>(i * 40),
                   static_cast<std::uint8_t>(i * 30),
                   static_cast<std::uint8_t>(i * 20)};
    });
    CHECK(src.is_valid());
    CHECK(src.width == 2 && src.height == 3);
    CHECK(src.stride == 8);  // 6 bytes aligned to 4

    auto expect_idx = [&](const print_bgr24_dib& d, int x, int y, int idx) {
        return pixel_is(d, x, y, static_cast<std::uint8_t>(idx * 40),
                        static_cast<std::uint8_t>(idx * 30),
                        static_cast<std::uint8_t>(idx * 20));
    };

    // q = 0.
    {
        const auto r0 = rotate_bgr24_quarters(src, 0);
        CHECK(r0.error == print_error::none);
        CHECK(r0.width == 2 && r0.height == 3 && r0.stride == 8);
        for (int y = 0; y < 3; ++y) {
            for (int x = 0; x < 2; ++x) {
                CHECK(expect_idx(r0, x, y, y * 2 + x));
            }
        }
    }
    // q = 1 (90 CW): (x,y) -> (h-1-y, x); dims 3x2; stride 12.
    {
        const auto r1 = rotate_bgr24_quarters(src, 1);
        CHECK(r1.error == print_error::none);
        CHECK(r1.width == 3 && r1.height == 2);
        CHECK(r1.stride == 12);  // 9 bytes aligned to 4
        if (r1.width == 3 && r1.height == 2) {
            CHECK(expect_idx(r1, 0, 0, 4));
            CHECK(expect_idx(r1, 0, 1, 5));
            CHECK(expect_idx(r1, 1, 0, 2));
            CHECK(expect_idx(r1, 1, 1, 3));
            CHECK(expect_idx(r1, 2, 0, 0));
            CHECK(expect_idx(r1, 2, 1, 1));
            // Row padding bytes stay zero.
            CHECK(r1.pixels.size() == 24u);
            if (r1.pixels.size() == 24u) {
                CHECK(r1.pixels[9] == 0);
                CHECK(r1.pixels[10] == 0);
                CHECK(r1.pixels[11] == 0);
                CHECK(r1.pixels[21] == 0);
                CHECK(r1.pixels[22] == 0);
                CHECK(r1.pixels[23] == 0);
            }
        }
    }
    // q = 2 (180): dims 2x3.
    {
        const auto r2 = rotate_bgr24_quarters(src, 2);
        CHECK(r2.error == print_error::none);
        CHECK(r2.width == 2 && r2.height == 3);
        CHECK(r2.stride == 8);
        if (r2.width == 2 && r2.height == 3) {
            CHECK(expect_idx(r2, 0, 0, 5));
            CHECK(expect_idx(r2, 1, 0, 4));
            CHECK(expect_idx(r2, 0, 1, 3));
            CHECK(expect_idx(r2, 1, 1, 2));
            CHECK(expect_idx(r2, 0, 2, 1));
            CHECK(expect_idx(r2, 1, 2, 0));
        }
    }
    // q = 3 (90 CCW): dims 3x2.
    {
        const auto r3 = rotate_bgr24_quarters(src, 3);
        CHECK(r3.error == print_error::none);
        CHECK(r3.width == 3 && r3.height == 2);
        CHECK(r3.stride == 12);
        if (r3.width == 3 && r3.height == 2) {
            CHECK(expect_idx(r3, 0, 0, 1));
            CHECK(expect_idx(r3, 0, 1, 0));
            CHECK(expect_idx(r3, 1, 0, 3));
            CHECK(expect_idx(r3, 1, 1, 2));
            CHECK(expect_idx(r3, 2, 0, 5));
            CHECK(expect_idx(r3, 2, 1, 4));
        }
    }
    // Negative and modulo-4 rotations.
    {
        const auto rn1 = rotate_bgr24_quarters(src, -1);
        const auto rp3 = rotate_bgr24_quarters(src, 3);
        CHECK(rn1.error == print_error::none && rp3.error == print_error::none);
        CHECK(rn1.width == rp3.width && rn1.height == rp3.height);
        CHECK(rn1.pixels == rp3.pixels);
        const auto r5 = rotate_bgr24_quarters(src, 5);
        const auto r1 = rotate_bgr24_quarters(src, 1);
        CHECK(r5.width == r1.width && r5.height == r1.height);
        CHECK(r5.pixels == r1.pixels);
    }
    // Round trips.
    {
        const auto r1 = rotate_bgr24_quarters(src, 1);
        const auto back = rotate_bgr24_quarters(r1, 3);
        CHECK(back.error == print_error::none);
        CHECK(back.width == src.width && back.height == src.height);
        CHECK(back.pixels == src.pixels);
        const auto r2 = rotate_bgr24_quarters(src, 2);
        const auto back2 = rotate_bgr24_quarters(r2, 2);
        CHECK(back2.width == src.width && back2.height == src.height);
        CHECK(back2.pixels == src.pixels);
    }
    // Invalid source and budget admission.
    {
        const print_bgr24_dib empty;
        CHECK(rotate_bgr24_quarters(empty, 1).error ==
              print_error::invalid_request);
        // 2x3 required = 8*3 = 24 bytes; 3x2 required = 12*2 = 24 bytes.
        const auto denied = rotate_bgr24_quarters(src, 0, 23);
        CHECK(denied.error == print_error::admission_denied);
        CHECK(denied.pixels.empty());
        const auto exact = rotate_bgr24_quarters(src, 1, 24);
        CHECK(exact.error == print_error::none);
        CHECK(exact.is_valid());
        const auto unbounded = rotate_bgr24_quarters(src, 2, 0);
        CHECK(unbounded.error == print_error::none);
    }
}

void test_cancel_checks() {
    std::vector<std::uint8_t> pbgra(4u * 4u * 4u, 0);
    for (std::size_t i = 0; i < 16u; ++i) {
        pbgra[i * 4 + 0] = 40;
        pbgra[i * 4 + 1] = 80;
        pbgra[i * 4 + 2] = 120;
        pbgra[i * 4 + 3] = 255;
    }
    const auto always_cancel = [] { return true; };
    {
        const auto t = make_print_preview_thumbnail(
            pbgra.data(), 4, 4, 16, 256, 0, always_cancel);
        CHECK(t.error == print_error::cancelled);
        CHECK(!t.is_valid());
        CHECK(t.pixels.empty());
    }
    const auto src = make_dib(4, 4, [](int, int) -> rgb {
        return rgb{10, 20, 30};
    });
    CHECK(src.is_valid());
    {
        const auto t = make_print_preview_thumbnail_from_bgr24(
            src, 256, 0, always_cancel);
        CHECK(t.error == print_error::cancelled);
        CHECK(!t.is_valid());
        CHECK(t.pixels.empty());
    }
    {
        const auto r = rotate_bgr24_quarters(src, 1, 0, always_cancel);
        CHECK(r.error == print_error::cancelled);
        CHECK(!r.is_valid());
        CHECK(r.pixels.empty());
    }
    // Mid-loop cancel must drop partially built output too.
    {
        int calls = 0;
        const auto cancel_mid = [&calls] {
            ++calls;
            return calls > 1;  // initial probe passes, loop probe trips
        };
        const auto t = make_print_preview_thumbnail(
            pbgra.data(), 4, 4, 16, 2, 0, cancel_mid);
        CHECK(t.error == print_error::cancelled);
        CHECK(t.pixels.empty());
    }
    {
        int calls = 0;
        const auto cancel_mid = [&calls] {
            ++calls;
            return calls > 1;
        };
        const auto t = make_print_preview_thumbnail_from_bgr24(
            src, 2, 0, cancel_mid);
        CHECK(t.error == print_error::cancelled);
        CHECK(t.pixels.empty());
    }
    {
        int calls = 0;
        const auto cancel_mid = [&calls] {
            ++calls;
            return calls > 1;  // row 0 passes, row 1 trips
        };
        const auto r = rotate_bgr24_quarters(src, 1, 0, cancel_mid);
        CHECK(r.error == print_error::cancelled);
        CHECK(r.pixels.empty());
    }
}

}  // namespace

int main() {
    test_thumbnail_white_matte_and_stride();
    test_thumbnail_downscale_and_no_upscale();
    test_thumbnail_invalid_and_budget();
    test_from_bgr24_thumbnail();
    test_rotation();
    test_cancel_checks();

    std::printf("print_preview_tests: %d checks, %d failures\n", g_checks,
                g_failures);
    return g_failures == 0 ? 0 : 1;
}
