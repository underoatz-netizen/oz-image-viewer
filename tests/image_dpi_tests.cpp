// image_dpi_tests.cpp - dependency-free synthetic-header tests for embedded
// DPI extraction (src/viewer_core/image_dpi.cpp). No decoder, no files.
#include "image_dpi.hpp"

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>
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

using namespace oz::viewer_core::image_dpi_detail;
using oz::viewer_core::codec_id;

bool approx(double a, double b, double eps = 1e-4) {
    return std::fabs(a - b) <= eps;
}

bool dpi_eq(const dpi_values& v, double x, double y, double eps = 1e-4) {
    return approx(v.x, x, eps) && approx(v.y, y, eps);
}

void put_le16(std::vector<std::uint8_t>& v, std::size_t off, std::uint16_t x) {
    v[off] = static_cast<std::uint8_t>(x & 0xFF);
    v[off + 1] = static_cast<std::uint8_t>((x >> 8) & 0xFF);
}

void put_le32(std::vector<std::uint8_t>& v, std::size_t off, std::uint32_t x) {
    for (int i = 0; i < 4; ++i) {
        v[off + static_cast<std::size_t>(i)] =
            static_cast<std::uint8_t>((x >> (8 * i)) & 0xFF);
    }
}

void put_be16(std::vector<std::uint8_t>& v, std::size_t off, std::uint16_t x) {
    v[off] = static_cast<std::uint8_t>((x >> 8) & 0xFF);
    v[off + 1] = static_cast<std::uint8_t>(x & 0xFF);
}

void put_be32(std::vector<std::uint8_t>& v, std::size_t off, std::uint32_t x) {
    for (int i = 0; i < 4; ++i) {
        v[off + static_cast<std::size_t>(i)] =
            static_cast<std::uint8_t>((x >> (24 - 8 * i)) & 0xFF);
    }
}

// Minimal TIFF/EXIF header: IFD0 with XResolution(282), YResolution(283),
// ResolutionUnit(296=unit) and two rational values at offsets 50/58.
std::vector<std::uint8_t> make_tiff(bool big_endian, std::uint32_t x_num,
                                    std::uint32_t x_den, std::uint32_t y_num,
                                    std::uint32_t y_den, std::uint16_t unit) {
    std::vector<std::uint8_t> t(66, 0);
    if (!big_endian) {
        t[0] = 'I';
        t[1] = 'I';
        put_le16(t, 2, 42);
        put_le32(t, 4, 8);
        put_le16(t, 8, 3);
        // Entry 0: 282 RATIONAL 1 @ 50.
        put_le16(t, 10, 282);
        put_le16(t, 12, 5);
        put_le32(t, 14, 1);
        put_le32(t, 18, 50);
        // Entry 1: 283 RATIONAL 1 @ 58.
        put_le16(t, 22, 283);
        put_le16(t, 24, 5);
        put_le32(t, 26, 1);
        put_le32(t, 30, 58);
        // Entry 2: 296 SHORT 1 inline.
        put_le16(t, 34, 296);
        put_le16(t, 36, 3);
        put_le32(t, 38, 1);
        put_le16(t, 42, unit);
        put_le32(t, 46, 0);
        put_le32(t, 50, x_num);
        put_le32(t, 54, x_den);
        put_le32(t, 58, y_num);
        put_le32(t, 62, y_den);
    } else {
        t[0] = 'M';
        t[1] = 'M';
        put_be16(t, 2, 42);
        put_be32(t, 4, 8);
        put_be16(t, 8, 3);
        put_be16(t, 10, 282);
        put_be16(t, 12, 5);
        put_be32(t, 14, 1);
        put_be32(t, 18, 50);
        put_be16(t, 22, 283);
        put_be16(t, 24, 5);
        put_be32(t, 26, 1);
        put_be32(t, 30, 58);
        put_be16(t, 34, 296);
        put_be16(t, 36, 3);
        put_be32(t, 38, 1);
        put_be16(t, 42, unit);
        put_be32(t, 46, 0);
        put_be32(t, 50, x_num);
        put_be32(t, 54, x_den);
        put_be32(t, 58, y_num);
        put_be32(t, 62, y_den);
    }
    return t;
}

std::vector<std::uint8_t> exif_payload(const std::vector<std::uint8_t>& tiff,
                                       bool with_prefix = true) {
    std::vector<std::uint8_t> out;
    if (with_prefix) {
        out.insert(out.end(), {'E', 'x', 'i', 'f', 0, 0});
    }
    out.insert(out.end(), tiff.begin(), tiff.end());
    return out;
}

void append_segment(std::vector<std::uint8_t>& j, std::uint8_t marker,
                    const std::vector<std::uint8_t>& payload) {
    j.push_back(0xFF);
    j.push_back(marker);
    const std::uint16_t len =
        static_cast<std::uint16_t>(payload.size() + 2);
    j.push_back(static_cast<std::uint8_t>(len >> 8));
    j.push_back(static_cast<std::uint8_t>(len & 0xFF));
    j.insert(j.end(), payload.begin(), payload.end());
}

std::vector<std::uint8_t> jfif_payload(std::uint8_t units, std::uint16_t xd,
                                       std::uint16_t yd) {
    // "JFIF\0" version 1.1 units Xdensity Ydensity; 12-byte minimum payload.
    return {'J', 'F', 'I', 'F', 0, 0x01, 0x01, units,
            static_cast<std::uint8_t>((xd >> 8) & 0xFF),
            static_cast<std::uint8_t>(xd & 0xFF),
            static_cast<std::uint8_t>((yd >> 8) & 0xFF),
            static_cast<std::uint8_t>(yd & 0xFF)};
}

std::vector<std::uint8_t> make_jpeg_jfif(std::uint8_t units, std::uint16_t xd,
                                         std::uint16_t yd) {
    std::vector<std::uint8_t> j{0xFF, 0xD8};
    append_segment(j, 0xE0, jfif_payload(units, xd, yd));
    j.push_back(0xFF);
    j.push_back(0xD9);
    return j;
}

std::vector<std::uint8_t> make_jpeg_app1(
    const std::vector<std::uint8_t>& app1_payload,
    bool include_jfif = false, std::uint8_t units = 1,
    std::uint16_t xd = 72, std::uint16_t yd = 72) {
    std::vector<std::uint8_t> j{0xFF, 0xD8};
    if (include_jfif) {
        append_segment(j, 0xE0, jfif_payload(units, xd, yd));
    }
    append_segment(j, 0xE1, app1_payload);
    j.push_back(0xFF);
    j.push_back(0xD9);
    return j;
}

const std::vector<std::uint8_t> kPngSig{0x89, 0x50, 0x4E, 0x47,
                                        0x0D, 0x0A, 0x1A, 0x0A};

void append_png_chunk(std::vector<std::uint8_t>& p, const char type[4],
                      const std::vector<std::uint8_t>& data) {
    const std::uint32_t len = static_cast<std::uint32_t>(data.size());
    const std::size_t off = p.size();
    p.resize(off + 12 + data.size(), 0);
    put_be32(p, off, len);
    std::memcpy(p.data() + off + 4, type, 4);
    if (!data.empty()) {
        std::memcpy(p.data() + off + 8, data.data(), data.size());
    }
    // CRC bytes left zero (not validated by the extractor).
}

std::vector<std::uint8_t> make_png_phys_chunk(std::uint32_t x,
                                              std::uint32_t y,
                                              std::uint8_t unit) {
    std::vector<std::uint8_t> d(9, 0);
    put_be32(d, 0, x);
    put_be32(d, 4, y);
    d[8] = unit;
    return d;
}

std::vector<std::uint8_t> make_png_phys(std::uint32_t x, std::uint32_t y,
                                        std::uint8_t unit) {
    std::vector<std::uint8_t> p = kPngSig;
    append_png_chunk(p, "pHYs", make_png_phys_chunk(x, y, unit));
    return p;
}

void append_le32(std::vector<std::uint8_t>& v, std::uint32_t x) {
    v.push_back(static_cast<std::uint8_t>(x & 0xFF));
    v.push_back(static_cast<std::uint8_t>((x >> 8) & 0xFF));
    v.push_back(static_cast<std::uint8_t>((x >> 16) & 0xFF));
    v.push_back(static_cast<std::uint8_t>((x >> 24) & 0xFF));
}

std::vector<std::uint8_t> make_webp(
    const std::vector<std::pair<const char*, std::vector<std::uint8_t>>>&
        chunks) {
    std::vector<std::uint8_t> body;
    for (const auto& c : chunks) {
        body.insert(body.end(), c.first, c.first + 4);
        append_le32(body, static_cast<std::uint32_t>(c.second.size()));
        body.insert(body.end(), c.second.begin(), c.second.end());
        if ((c.second.size() & 1u) != 0u) {
            body.push_back(0);
        }
    }
    std::vector<std::uint8_t> w{'R', 'I', 'F', 'F'};
    append_le32(w, static_cast<std::uint32_t>(body.size() + 4));
    w.insert(w.end(), {'W', 'E', 'B', 'P'});
    w.insert(w.end(), body.begin(), body.end());
    return w;
}

void push_be32(std::vector<std::uint8_t>& v, std::uint32_t x) {
    v.push_back(static_cast<std::uint8_t>((x >> 24) & 0xFF));
    v.push_back(static_cast<std::uint8_t>((x >> 16) & 0xFF));
    v.push_back(static_cast<std::uint8_t>((x >> 8) & 0xFF));
    v.push_back(static_cast<std::uint8_t>(x & 0xFF));
}

void append_iso_box(std::vector<std::uint8_t>& out, const char type[4],
                    const std::vector<std::uint8_t>& payload) {
    const std::size_t off = out.size();
    out.resize(off + 8 + payload.size(), 0);
    put_be32(out, off, static_cast<std::uint32_t>(8 + payload.size()));
    std::memcpy(out.data() + off + 4, type, 4);
    if (!payload.empty()) {
        std::memcpy(out.data() + off + 8, payload.data(), payload.size());
    }
}

// meta FullBox with iinf (one Exif item id=1) + iloc v0 (one 4/4 extent).
std::vector<std::uint8_t> make_iso_meta_with_iloc(
    std::uint32_t extent_offset, std::uint32_t extent_length) {
    std::vector<std::uint8_t> infe_payload = {2, 0, 0, 0, 0, 1, 0, 0,
                                              'E', 'x', 'i', 'f', 0};
    std::vector<std::uint8_t> infe;
    append_iso_box(infe, "infe", infe_payload);

    std::vector<std::uint8_t> iinf_payload = {0, 0, 0, 0, 0, 1};
    iinf_payload.insert(iinf_payload.end(), infe.begin(), infe.end());
    std::vector<std::uint8_t> iinf;
    append_iso_box(iinf, "iinf", iinf_payload);

    std::vector<std::uint8_t> iloc_payload = {0, 0, 0, 0, 0x44, 0x00,
                                              0, 1, 0, 1, 0, 0, 0, 1};
    push_be32(iloc_payload, extent_offset);
    push_be32(iloc_payload, extent_length);
    std::vector<std::uint8_t> iloc;
    append_iso_box(iloc, "iloc", iloc_payload);

    std::vector<std::uint8_t> meta_payload = {0, 0, 0, 0};
    meta_payload.insert(meta_payload.end(), iinf.begin(), iinf.end());
    meta_payload.insert(meta_payload.end(), iloc.begin(), iloc.end());
    std::vector<std::uint8_t> meta;
    append_iso_box(meta, "meta", meta_payload);
    return meta;
}

// ftyp (+ optional free padding box) + meta(iinf/iloc -> mdat item) + mdat.
std::vector<std::uint8_t> make_isobmff_item_with_exif(
    const std::vector<std::uint8_t>& exif_item, std::size_t pad_bytes = 0) {
    std::vector<std::uint8_t> out;
    append_iso_box(out, "ftyp",
                   std::vector<std::uint8_t>{'a', 'v', 'i', 'f', 0, 0, 0, 0,
                                             'm', 'i', 'f', '1'});
    if (pad_bytes > 0) {
        append_iso_box(out, "free", std::vector<std::uint8_t>(pad_bytes, 0));
    }
    auto meta = make_iso_meta_with_iloc(0, static_cast<std::uint32_t>(
                                               exif_item.size()));
    const std::size_t item_offset = out.size() + meta.size() + 8;
    auto meta2 = make_iso_meta_with_iloc(static_cast<std::uint32_t>(item_offset),
                                         static_cast<std::uint32_t>(
                                             exif_item.size()));
    out.insert(out.end(), meta2.begin(), meta2.end());
    append_iso_box(out, "mdat", exif_item);
    return out;
}

// Standard HEIF/AVIF Exif item: 4-byte big-endian TIFF offset (6) + prefix.
std::vector<std::uint8_t> heif_exif_item(
    const std::vector<std::uint8_t>& tiff) {
    std::vector<std::uint8_t> out = {0, 0, 0, 6};
    const auto pay = exif_payload(tiff, true);
    out.insert(out.end(), pay.begin(), pay.end());
    return out;
}

void test_sanitize_and_normalize() {
    const dpi_values def{};
    CHECK(approx(def.x, 96.0));
    CHECK(approx(def.y, 96.0));
    CHECK(approx(sanitize_dpi(300.0), 300.0));
    CHECK(approx(sanitize_dpi(96.0), 96.0));
    CHECK(approx(sanitize_dpi(1.0), 1.0));
    CHECK(approx(sanitize_dpi(10000.0), 10000.0));
    CHECK(approx(sanitize_dpi(0.0), 96.0));
    CHECK(approx(sanitize_dpi(-5.0), 96.0));
    CHECK(approx(sanitize_dpi(0.5), 96.0));
    CHECK(approx(sanitize_dpi(10000.1), 96.0));
    CHECK(approx(sanitize_dpi(
                     std::numeric_limits<double>::quiet_NaN()),
                 96.0));
    CHECK(approx(sanitize_dpi(
                     std::numeric_limits<double>::infinity()),
                 96.0));
    CHECK(approx(sanitize_dpi(
                     -std::numeric_limits<double>::infinity()),
                 96.0));

    const auto n = normalize(300.0, 0.0);
    CHECK(approx(n.x, 300.0));
    CHECK(approx(n.y, 96.0));
    const auto n2 = normalize(
        std::numeric_limits<double>::quiet_NaN(), 600.0);
    CHECK(approx(n2.x, 96.0));
    CHECK(approx(n2.y, 600.0));
    const auto n3 = normalize(20000.0, -1.0);
    CHECK(approx(n3.x, 96.0));
    CHECK(approx(n3.y, 96.0));
}

void test_exif_parsing() {
    double dx = 0.0;
    double dy = 0.0;
    // Little-endian inches.
    {
        const auto t = make_tiff(false, 300, 1, 150, 1, 2);
        CHECK(parse_exif_tiff(t.data(), t.size(), dx, dy));
        CHECK(approx(dx, 300.0));
        CHECK(approx(dy, 150.0));
        CHECK(parse_exif_payload(t.data(), t.size(), dx, dy));
        CHECK(approx(dx, 300.0));
        const auto payload = exif_payload(t, true);
        CHECK(parse_exif_payload(payload.data(), payload.size(), dx, dy));
        CHECK(approx(dx, 300.0));
        CHECK(approx(dy, 150.0));
    }
    // Big-endian inches.
    {
        const auto t = make_tiff(true, 300, 1, 150, 1, 2);
        CHECK(parse_exif_tiff(t.data(), t.size(), dx, dy));
        CHECK(approx(dx, 300.0));
        CHECK(approx(dy, 150.0));
    }
    // Centimeters (unit 3) scaled to inches by 2.54.
    {
        const auto t = make_tiff(false, 100, 1, 50, 1, 3);
        CHECK(parse_exif_tiff(t.data(), t.size(), dx, dy));
        CHECK(approx(dx, 254.0));
        CHECK(approx(dy, 127.0));
    }
    // Fractional rational (600/2 = 300).
    {
        const auto t = make_tiff(false, 600, 2, 300, 2, 2);
        CHECK(parse_exif_tiff(t.data(), t.size(), dx, dy));
        CHECK(approx(dx, 300.0));
        CHECK(approx(dy, 150.0));
    }
    // Invalid headers / units / zero denominator / truncation.
    {
        const auto ok = make_tiff(false, 300, 1, 300, 1, 2);
        CHECK(!parse_exif_tiff(nullptr, 0, dx, dy));
        CHECK(!parse_exif_tiff(ok.data(), 7, dx, dy));
        std::vector<std::uint8_t> bad_tag = ok;
        bad_tag[0] = 'X';
        CHECK(!parse_exif_tiff(bad_tag.data(), bad_tag.size(), dx, dy));
        std::vector<std::uint8_t> bad_magic = ok;
        bad_magic[2] = 43;
        CHECK(!parse_exif_tiff(bad_magic.data(), bad_magic.size(), dx, dy));
        const auto unit1 = make_tiff(false, 300, 1, 300, 1, 1);
        CHECK(!parse_exif_tiff(unit1.data(), unit1.size(), dx, dy));
        const auto zero_den = make_tiff(false, 300, 0, 300, 1, 2);
        CHECK(!parse_exif_tiff(zero_den.data(), zero_den.size(), dx, dy));
        // IFD offset beyond buffer.
        std::vector<std::uint8_t> bad_ifd = ok;
        put_le32(bad_ifd, 4, 1000);
        CHECK(!parse_exif_tiff(bad_ifd.data(), bad_ifd.size(), dx, dy));
        // Truncated before entries finish.
        CHECK(!parse_exif_tiff(ok.data(), 20, dx, dy));
        // Zero-entry IFD.
        std::vector<std::uint8_t> zero_entries(12, 0);
        zero_entries[0] = 'I';
        zero_entries[1] = 'I';
        put_le16(zero_entries, 2, 42);
        put_le32(zero_entries, 4, 8);
        put_le16(zero_entries, 8, 0);
        CHECK(!parse_exif_tiff(zero_entries.data(), zero_entries.size(), dx,
                               dy));
    }
    // parse_exif_payload guard checks.
    {
        CHECK(!parse_exif_payload(nullptr, 0, dx, dy));
        const std::uint8_t tiny[6] = {'E', 'x', 'i', 'f', 0, 0};
        CHECK(!parse_exif_payload(tiny, 5, dx, dy));
        CHECK(!parse_exif_payload(tiny, 6, dx, dy));
        const auto t = make_tiff(false, 300, 1, 300, 1, 2);
        const auto payload = exif_payload(t, true);
        CHECK(!parse_exif_payload(payload.data(), 10, dx, dy));
        // Non-Exif junk.
        const std::uint8_t junk[20] = {1, 2, 3, 4, 5, 6, 7, 8};
        CHECK(!parse_exif_payload(junk, sizeof(junk), dx, dy));
    }
}

void test_jpeg_extraction() {
    // JFIF units 1 (dots per inch).
    {
        const auto j = make_jpeg_jfif(1, 300, 300);
        CHECK(dpi_eq(from_jpeg(j.data(), j.size()), 300.0, 300.0));
    }
    // JFIF units 2 (dots per cm) converted by 2.54.
    {
        const auto j = make_jpeg_jfif(2, 118, 100);
        CHECK(dpi_eq(from_jpeg(j.data(), j.size()), 118.0 * 2.54,
                     100.0 * 2.54));
    }
    // Units 0 / unknown units / zero density fall back to 96.
    {
        const auto j0 = make_jpeg_jfif(0, 300, 300);
        CHECK(dpi_eq(from_jpeg(j0.data(), j0.size()), 96.0, 96.0));
        const auto j3 = make_jpeg_jfif(3, 300, 300);
        CHECK(dpi_eq(from_jpeg(j3.data(), j3.size()), 96.0, 96.0));
        const auto jz = make_jpeg_jfif(1, 0, 300);
        CHECK(dpi_eq(from_jpeg(jz.data(), jz.size()), 96.0, 96.0));
    }
    // Absurd one-axis density is normalized per axis.
    {
        const auto j = make_jpeg_jfif(1, 20000, 300);
        CHECK(dpi_eq(from_jpeg(j.data(), j.size()), 96.0, 300.0));
    }
    // EXIF APP1 (little endian inches) with and without "Exif\0\0".
    {
        const auto t = make_tiff(false, 300, 1, 150, 1, 2);
        const auto pay = exif_payload(t, true);
        const auto j = make_jpeg_app1(pay);
        CHECK(dpi_eq(from_jpeg(j.data(), j.size()), 300.0, 150.0));
        const auto raw = exif_payload(t, false);
        const auto jraw = make_jpeg_app1(raw);
        CHECK(dpi_eq(from_jpeg(jraw.data(), jraw.size()), 300.0, 150.0));
    }
    // EXIF APP1 centimeters and big-endian.
    {
        const auto tcm = make_tiff(false, 100, 1, 50, 1, 3);
        const auto jcm = make_jpeg_app1(exif_payload(tcm, true));
        CHECK(dpi_eq(from_jpeg(jcm.data(), jcm.size()), 254.0, 127.0));
        const auto tbe = make_tiff(true, 300, 1, 150, 1, 2);
        const auto jbe = make_jpeg_app1(exif_payload(tbe, true));
        CHECK(dpi_eq(from_jpeg(jbe.data(), jbe.size()), 300.0, 150.0));
    }
    // EXIF takes precedence over JFIF when valid.
    {
        const auto t = make_tiff(false, 300, 1, 150, 1, 2);
        const auto j = make_jpeg_app1(exif_payload(t, true), true, 1, 72, 72);
        CHECK(dpi_eq(from_jpeg(j.data(), j.size()), 300.0, 150.0));
    }
    // Invalid EXIF falls back to valid JFIF, else 96.
    {
        std::vector<std::uint8_t> bad_exif{'E', 'x', 'i', 'f', 0, 0, 1, 2, 3};
        const auto j = make_jpeg_app1(bad_exif, true, 1, 72, 72);
        CHECK(dpi_eq(from_jpeg(j.data(), j.size()), 72.0, 72.0));
        const auto j2 = make_jpeg_app1(bad_exif);
        CHECK(dpi_eq(from_jpeg(j2.data(), j2.size()), 96.0, 96.0));
        std::vector<std::uint8_t> not_exif(16, 0xAB);
        const auto j3 = make_jpeg_app1(not_exif);
        CHECK(dpi_eq(from_jpeg(j3.data(), j3.size()), 96.0, 96.0));
    }
    // Malformed / non-JPEG input.
    {
        CHECK(dpi_eq(from_jpeg(nullptr, 0), 96.0, 96.0));
        const std::uint8_t not_jpeg[] = {'P', 'N', 'G', 0, 0, 0};
        CHECK(dpi_eq(from_jpeg(not_jpeg, sizeof(not_jpeg)), 96.0, 96.0));
        const std::uint8_t truncated[] = {0xFF, 0xD8, 0xFF, 0xE0, 0x00};
        CHECK(dpi_eq(from_jpeg(truncated, sizeof(truncated)), 96.0, 96.0));
        const auto full = make_jpeg_jfif(1, 300, 300);
        CHECK(dpi_eq(from_jpeg(full.data(), 4), 96.0, 96.0));
    }
}

void test_png_extraction() {
    {
        const auto p = make_png_phys(10000, 5000, 1);
        CHECK(dpi_eq(from_png(p.data(), p.size()), 254.0, 127.0));
    }
    {
        const auto p = make_png_phys(11811, 11811, 1);
        CHECK(dpi_eq(from_png(p.data(), p.size()), 11811.0 * 0.0254,
                     11811.0 * 0.0254));
    }
    // Unit 0 / zero ppu / bad chunk length fall back to 96.
    {
        const auto unit0 = make_png_phys(10000, 10000, 0);
        CHECK(dpi_eq(from_png(unit0.data(), unit0.size()), 96.0, 96.0));
        const auto zero = make_png_phys(0, 10000, 1);
        CHECK(dpi_eq(from_png(zero.data(), zero.size()), 96.0, 96.0));
        std::vector<std::uint8_t> p = kPngSig;
        append_png_chunk(p, "pHYs", std::vector<std::uint8_t>(10, 0));
        CHECK(dpi_eq(from_png(p.data(), p.size()), 96.0, 96.0));
    }
    // No pHYs (IDAT first) or pHYs after IDAT -> 96.
    {
        std::vector<std::uint8_t> p = kPngSig;
        append_png_chunk(p, "IDAT", {});
        CHECK(dpi_eq(from_png(p.data(), p.size()), 96.0, 96.0));
        append_png_chunk(p, "pHYs", make_png_phys_chunk(10000, 10000, 1));
        CHECK(dpi_eq(from_png(p.data(), p.size()), 96.0, 96.0));
    }
    // Bad signature / null / truncated chunk.
    {
        CHECK(dpi_eq(from_png(nullptr, 0), 96.0, 96.0));
        const std::uint8_t bad[] = {0, 1, 2, 3, 4, 5, 6, 7};
        CHECK(dpi_eq(from_png(bad, sizeof(bad)), 96.0, 96.0));
        std::vector<std::uint8_t> p = kPngSig;
        p.insert(p.end(), {0, 0, 0, 9, 'p', 'H', 'Y', 's', 0, 0});
        CHECK(dpi_eq(from_png(p.data(), p.size()), 96.0, 96.0));
        std::vector<std::uint8_t> sig_only = kPngSig;
        CHECK(dpi_eq(from_png(sig_only.data(), sig_only.size()), 96.0, 96.0));
    }
}

void test_webp_extraction() {
    const auto t = make_tiff(false, 300, 1, 150, 1, 2);
    // Raw TIFF payload in EXIF chunk.
    {
        const auto w = make_webp({{"EXIF", t}});
        CHECK(dpi_eq(from_webp(w.data(), w.size()), 300.0, 150.0));
    }
    // Prefixed payload in EXIF chunk.
    {
        const auto pay = exif_payload(t, true);
        const auto w = make_webp({{"EXIF", pay}});
        CHECK(dpi_eq(from_webp(w.data(), w.size()), 300.0, 150.0));
    }
    // Odd-length chunk before EXIF padded to even boundary.
    {
        const std::vector<std::uint8_t> odd{0x01};
        const auto w = make_webp({{"VP8X", odd}, {"EXIF", t}});
        CHECK(dpi_eq(from_webp(w.data(), w.size()), 300.0, 150.0));
    }
    // Missing EXIF -> 96.
    {
        const std::vector<std::uint8_t> data{1, 2, 3};
        const auto w = make_webp({{"VP8 ", data}});
        CHECK(dpi_eq(from_webp(w.data(), w.size()), 96.0, 96.0));
    }
    // Invalid EXIF payload -> 96.
    {
        const std::vector<std::uint8_t> junk{1, 2, 3, 4};
        const auto w = make_webp({{"EXIF", junk}});
        CHECK(dpi_eq(from_webp(w.data(), w.size()), 96.0, 96.0));
    }
    // Malformed container.
    {
        CHECK(dpi_eq(from_webp(nullptr, 0), 96.0, 96.0));
        const std::uint8_t short_buf[] = {'R', 'I', 'F', 'F', 0, 0};
        CHECK(dpi_eq(from_webp(short_buf, sizeof(short_buf)), 96.0, 96.0));
        const auto full = make_webp({{"EXIF", t}});
        std::vector<std::uint8_t> bad_riff = full;
        bad_riff[0] = 'X';
        CHECK(dpi_eq(from_webp(bad_riff.data(), bad_riff.size()), 96.0, 96.0));
        std::vector<std::uint8_t> bad_webp = full;
        bad_webp[8] = 'X';
        CHECK(dpi_eq(from_webp(bad_webp.data(), bad_webp.size()), 96.0, 96.0));
        // Chunk length larger than remaining buffer.
        std::vector<std::uint8_t> trunc = full;
        put_le32(trunc, 16, 9999);
        CHECK(dpi_eq(from_webp(trunc.data(), trunc.size()), 96.0, 96.0));
    }
}

void test_isobmff_extraction() {
    const auto t = make_tiff(false, 300, 1, 150, 1, 2);
    // Structural: ftyp + meta(iinf/iloc -> mdat) Exif item with 4-byte offset.
    {
        const auto b = make_isobmff_item_with_exif(heif_exif_item(t));
        CHECK(dpi_eq(from_isobmff_exif(b.data(), b.size()), 300.0, 150.0));
    }
    // Item payload that carries "Exif\0\0" + TIFF directly.
    {
        const auto b = make_isobmff_item_with_exif(exif_payload(t, true));
        CHECK(dpi_eq(from_isobmff_exif(b.data(), b.size()), 300.0, 150.0));
    }
    // Large unrelated box before meta is skipped by size, still found.
    {
        const auto b =
            make_isobmff_item_with_exif(heif_exif_item(t), 128 * 1024);
        CHECK(dpi_eq(from_isobmff_exif(b.data(), b.size()), 300.0, 150.0));
    }
    // No EXIF -> 96.
    {
        const std::vector<std::uint8_t> b(32, 0x11);
        CHECK(dpi_eq(from_isobmff_exif(b.data(), b.size()), 96.0, 96.0));
        std::vector<std::uint8_t> no_meta;
        append_iso_box(no_meta, "ftyp",
                       std::vector<std::uint8_t>{'a', 'v', 'i', 'f', 0, 0, 0,
                                                 0, 'm', 'i', 'f', '1'});
        append_iso_box(no_meta, "mdat", heif_exif_item(t));
        CHECK(dpi_eq(from_isobmff_exif(no_meta.data(), no_meta.size()), 96.0,
                     96.0));
    }
    // Null / too short / truncated or malformed boxes -> 96, no crash.
    {
        CHECK(dpi_eq(from_isobmff_exif(nullptr, 0), 96.0, 96.0));
        const std::uint8_t tiny[10] = {'E', 'x', 'i', 'f', 0, 0, 0, 0, 1, 2};
        CHECK(dpi_eq(from_isobmff_exif(tiny, sizeof(tiny)), 96.0, 96.0));
        // Raw Exif bytes outside any valid box are not scanned.
        const auto bad = make_isobmff_item_with_exif(
            std::vector<std::uint8_t>{'E', 'x', 'i', 'f', 0, 0, 1, 2});
        CHECK(dpi_eq(from_isobmff_exif(bad.data(), bad.size()), 96.0, 96.0));
        // Box size smaller than the header.
        std::vector<std::uint8_t> small_size = {0, 0, 0, 4, 'f', 't', 'y',
                                                'p', 0, 0, 0, 0};
        CHECK(dpi_eq(from_isobmff_exif(small_size.data(), small_size.size()),
                     96.0, 96.0));
        // Truncated ftyp box (declared size beyond buffer).
        std::vector<std::uint8_t> truncated = {0, 0, 0, 0x40, 'f', 't', 'y',
                                               'p', 'a', 'v', 'i', 'f'};
        CHECK(dpi_eq(from_isobmff_exif(truncated.data(), truncated.size()),
                     96.0, 96.0));
    }
    // iloc extent out of bounds / zero length -> 96.
    {
        const auto item = heif_exif_item(t);
        std::vector<std::uint8_t> out_of_bounds;
        append_iso_box(out_of_bounds, "ftyp",
                       std::vector<std::uint8_t>{'a', 'v', 'i', 'f', 0, 0, 0,
                                                 0, 'm', 'i', 'f', '1'});
        auto meta = make_iso_meta_with_iloc(0xFFFFFF00u,
                                            static_cast<std::uint32_t>(
                                                item.size()));
        out_of_bounds.insert(out_of_bounds.end(), meta.begin(), meta.end());
        append_iso_box(out_of_bounds, "mdat", item);
        CHECK(dpi_eq(from_isobmff_exif(out_of_bounds.data(),
                                       out_of_bounds.size()),
                     96.0, 96.0));
    }
    // Raw Exif directly in the bounded meta payload fallback.
    {
        std::vector<std::uint8_t> meta_payload = {0, 0, 0, 0};
        const auto pay = exif_payload(t, true);
        meta_payload.insert(meta_payload.end(), pay.begin(), pay.end());
        std::vector<std::uint8_t> b;
        append_iso_box(b, "ftyp",
                       std::vector<std::uint8_t>{'a', 'v', 'i', 'f', 0, 0, 0,
                                                 0, 'm', 'i', 'f', '1'});
        append_iso_box(b, "meta", meta_payload);
        CHECK(dpi_eq(from_isobmff_exif(b.data(), b.size()), 300.0, 150.0));
    }
}

void test_for_codec_dispatch() {
    const auto jpeg = make_jpeg_jfif(1, 300, 150);
    const auto png = make_png_phys(10000, 5000, 1);
    const auto tiff = make_tiff(false, 300, 1, 150, 1, 2);
    const auto webp = make_webp({{"EXIF", tiff}});
    const auto isobmff = make_isobmff_item_with_exif(heif_exif_item(tiff));

    CHECK(dpi_eq(for_codec(jpeg.data(), jpeg.size(), codec_id::jpeg), 300.0,
                 150.0));
    CHECK(dpi_eq(for_codec(png.data(), png.size(), codec_id::png_wic), 254.0,
                 127.0));
    CHECK(dpi_eq(for_codec(webp.data(), webp.size(), codec_id::webp), 300.0,
                 150.0));
    CHECK(dpi_eq(for_codec(isobmff.data(), isobmff.size(), codec_id::avif),
                 300.0, 150.0));
    CHECK(dpi_eq(for_codec(isobmff.data(), isobmff.size(), codec_id::heic),
                 300.0, 150.0));

    // Dispatch is by codec id, not by sniffing the bytes.
    CHECK(dpi_eq(for_codec(jpeg.data(), jpeg.size(), codec_id::png_wic), 96.0,
                 96.0));
    CHECK(dpi_eq(for_codec(png.data(), png.size(), codec_id::jpeg), 96.0,
                 96.0));

    // WIC containers and TGA keep the 96 DPI fallback even with DPI bytes.
    for (codec_id id : {codec_id::bmp_wic, codec_id::gif_wic,
                        codec_id::tiff_wic, codec_id::ico_wic,
                        codec_id::cur_wic, codec_id::tga}) {
        CHECK(dpi_eq(for_codec(jpeg.data(), jpeg.size(), id), 96.0, 96.0));
        CHECK(dpi_eq(for_codec(nullptr, 0, id), 96.0, 96.0));
    }
    // Null/empty on parsing codecs is safe.
    CHECK(dpi_eq(for_codec(nullptr, 0, codec_id::jpeg), 96.0, 96.0));
    CHECK(dpi_eq(for_codec(nullptr, 0, codec_id::png_wic), 96.0, 96.0));
    CHECK(dpi_eq(for_codec(nullptr, 0, codec_id::webp), 96.0, 96.0));
    CHECK(dpi_eq(for_codec(nullptr, 0, codec_id::avif), 96.0, 96.0));
    CHECK(dpi_eq(for_codec(nullptr, 0, codec_id::heic), 96.0, 96.0));
}

}  // namespace

int main() {
    test_sanitize_and_normalize();
    test_exif_parsing();
    test_jpeg_extraction();
    test_png_extraction();
    test_webp_extraction();
    test_isobmff_extraction();
    test_for_codec_dispatch();

    std::printf("image_dpi_tests: %d checks, %d failures\n", g_checks,
                g_failures);
    return g_failures == 0 ? 0 : 1;
}
