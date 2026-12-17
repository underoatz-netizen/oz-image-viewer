#include "image_dpi.hpp"

#include <cmath>
#include <cstring>

namespace oz::viewer_core::image_dpi_detail {

namespace {

constexpr double kFallbackDpi = 96.0;
constexpr double kMinDpi = 1.0;
constexpr double kMaxDpi = 10000.0;

std::uint16_t rd_le16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0] |
                                      (static_cast<std::uint16_t>(p[1]) << 8));
}

std::uint32_t rd_le32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint16_t rd_be16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) |
                                      p[1]);
}

std::uint32_t rd_be32(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[0]) << 24) |
           (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) |
           static_cast<std::uint32_t>(p[3]);
}

bool read_rational(const std::uint8_t* tiff, std::size_t size,
                   std::uint32_t offset, bool big_endian,
                   double& out) noexcept {
    if (offset > size || size - offset < 8) {
        return false;
    }
    const std::uint32_t num = big_endian ? rd_be32(tiff + offset)
                                         : rd_le32(tiff + offset);
    const std::uint32_t den = big_endian ? rd_be32(tiff + offset + 4)
                                         : rd_le32(tiff + offset + 4);
    if (den == 0 || num == 0) {
        return false;
    }
    out = static_cast<double>(num) / static_cast<double>(den);
    return std::isfinite(out) && out > 0.0;
}

}  // namespace

double sanitize_dpi(double dpi) noexcept {
    if (!std::isfinite(dpi) || dpi < kMinDpi || dpi > kMaxDpi) {
        return kFallbackDpi;
    }
    return dpi;
}

dpi_values normalize(double x, double y) noexcept {
    dpi_values out;
    out.x = sanitize_dpi(x);
    out.y = sanitize_dpi(y);
    return out;
}

bool parse_exif_tiff(const std::uint8_t* tiff, std::size_t size, double& dx,
                     double& dy) noexcept {
    if (tiff == nullptr || size < 8) {
        return false;
    }
    bool big_endian = false;
    if (tiff[0] == 'I' && tiff[1] == 'I') {
        big_endian = false;
    } else if (tiff[0] == 'M' && tiff[1] == 'M') {
        big_endian = true;
    } else {
        return false;
    }
    const std::uint16_t magic =
        big_endian ? rd_be16(tiff + 2) : rd_le16(tiff + 2);
    if (magic != 42) {
        return false;
    }
    const std::uint32_t ifd_offset =
        big_endian ? rd_be32(tiff + 4) : rd_le32(tiff + 4);
    if (ifd_offset > size || size - ifd_offset < 2) {
        return false;
    }
    const std::uint16_t count = big_endian ? rd_be16(tiff + ifd_offset)
                                           : rd_le16(tiff + ifd_offset);
    const std::size_t entries_off = static_cast<std::size_t>(ifd_offset) + 2;
    if (count == 0 || static_cast<std::uint64_t>(count) * 12u >
                         static_cast<std::uint64_t>(size - entries_off)) {
        return false;
    }
    double x_res = 0.0;
    double y_res = 0.0;
    int unit = 2;  // EXIF default: inches
    bool have_x = false;
    bool have_y = false;
    for (std::uint16_t i = 0; i < count; ++i) {
        const std::uint8_t* e = tiff + entries_off + static_cast<std::size_t>(i) * 12;
        const std::uint16_t tag = big_endian ? rd_be16(e) : rd_le16(e);
        const std::uint16_t type = big_endian ? rd_be16(e + 2) : rd_le16(e + 2);
        const std::uint32_t cnt = big_endian ? rd_be32(e + 4) : rd_le32(e + 4);
        if (tag == 282 || tag == 283) {
            if (type != 5 || cnt < 1) {
                continue;
            }
            const std::uint32_t val_off =
                big_endian ? rd_be32(e + 8) : rd_le32(e + 8);
            double v = 0.0;
            if (!read_rational(tiff, size, val_off, big_endian, v)) {
                continue;
            }
            if (tag == 282) {
                x_res = v;
                have_x = true;
            } else {
                y_res = v;
                have_y = true;
            }
        } else if (tag == 296) {
            if (type == 3 && cnt >= 1) {
                unit = static_cast<int>(
                    big_endian ? rd_be16(e + 8) : rd_le16(e + 8));
            }
        }
    }
    if (!have_x || !have_y || x_res <= 0.0 || y_res <= 0.0) {
        return false;
    }
    double scale = 1.0;
    if (unit == 2) {
        scale = 1.0;
    } else if (unit == 3) {
        scale = 2.54;  // dots per cm -> dots per inch
    } else {
        return false;
    }
    dx = x_res * scale;
    dy = y_res * scale;
    if (!std::isfinite(dx) || !std::isfinite(dy) || dx <= 0.0 || dy <= 0.0) {
        return false;
    }
    return true;
}

bool parse_exif_payload(const std::uint8_t* data, std::size_t size, double& dx,
                        double& dy) noexcept {
    if (data == nullptr || size < 6) {
        return false;
    }
    std::size_t off = 0;
    if (std::memcmp(data, "Exif\0\0", 6) == 0) {
        off = 6;
    }
    if (off >= size || size - off < 8) {
        return false;
    }
    return parse_exif_tiff(data + off, size - off, dx, dy);
}

dpi_values from_jpeg(const std::uint8_t* data, std::size_t size) noexcept {
    dpi_values out{};
    if (data == nullptr || size < 4 || data[0] != 0xFF || data[1] != 0xD8) {
        return out;
    }
    bool have_jfif = false;
    double jfif_x = 0.0;
    double jfif_y = 0.0;
    std::size_t pos = 2;
    while (pos + 4 <= size) {
        if (data[pos] != 0xFF) {
            break;
        }
        while (pos < size && data[pos] == 0xFF) {
            ++pos;
        }
        if (pos >= size) {
            break;
        }
        const std::uint8_t marker = data[pos++];
        if (marker == 0xD9 || marker == 0xDA) {
            break;
        }
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) {
            continue;
        }
        if (pos + 2 > size) {
            break;
        }
        const std::uint16_t len = rd_be16(data + pos);
        if (len < 2 || pos + len > size) {
            break;
        }
        const std::uint8_t* payload = data + pos + 2;
        const std::size_t payload_len = static_cast<std::size_t>(len) - 2;
        if (marker == 0xE0 && payload_len >= 12 &&
            std::memcmp(payload, "JFIF\0", 5) == 0) {
            const std::uint8_t units = payload[7];
            const int xd = static_cast<int>(rd_be16(payload + 8));
            const int yd = static_cast<int>(rd_be16(payload + 10));
            if (xd > 0 && yd > 0) {
                if (units == 1) {
                    jfif_x = static_cast<double>(xd);
                    jfif_y = static_cast<double>(yd);
                    have_jfif = true;
                } else if (units == 2) {
                    jfif_x = static_cast<double>(xd) * 2.54;
                    jfif_y = static_cast<double>(yd) * 2.54;
                    have_jfif = true;
                }
            }
        } else if (marker == 0xE1 && payload_len >= 8) {
            double ex = 0.0;
            double ey = 0.0;
            if (parse_exif_payload(payload, payload_len, ex, ey)) {
                return normalize(ex, ey);
            }
        }
        pos += len;
    }
    if (have_jfif) {
        return normalize(jfif_x, jfif_y);
    }
    return out;
}

dpi_values from_png(const std::uint8_t* data, std::size_t size) noexcept {
    dpi_values out{};
    static constexpr std::uint8_t kSig[8] = {0x89, 0x50, 0x4E, 0x47,
                                             0x0D, 0x0A, 0x1A, 0x0A};
    if (data == nullptr || size < 8 || std::memcmp(data, kSig, 8) != 0) {
        return out;
    }
    std::size_t pos = 8;
    while (pos + 8 <= size) {
        const std::uint32_t len = rd_be32(data + pos);
        if (len > size - pos - 8) {
            break;
        }
        const std::uint8_t* type = data + pos + 4;
        const std::uint8_t* chunk = data + pos + 8;
        if (std::memcmp(type, "pHYs", 4) == 0) {
            if (len == 9) {
                const std::uint32_t ppu_x = rd_be32(chunk);
                const std::uint32_t ppu_y = rd_be32(chunk + 4);
                const std::uint8_t unit = chunk[8];
                if (unit == 1 && ppu_x > 0 && ppu_y > 0) {
                    return normalize(static_cast<double>(ppu_x) * 0.0254,
                                     static_cast<double>(ppu_y) * 0.0254);
                }
            }
            return out;
        }
        if (std::memcmp(type, "IDAT", 4) == 0) {
            break;
        }
        pos += 12u + static_cast<std::size_t>(len);
    }
    return out;
}

dpi_values from_webp(const std::uint8_t* data, std::size_t size) noexcept {
    dpi_values out{};
    if (data == nullptr || size < 12 || std::memcmp(data, "RIFF", 4) != 0 ||
        std::memcmp(data + 8, "WEBP", 4) != 0) {
        return out;
    }
    std::size_t pos = 12;
    while (pos + 8 <= size) {
        const std::uint8_t* fourcc = data + pos;
        const std::uint32_t len = rd_le32(data + pos + 4);
        if (len > size - pos - 8) {
            break;
        }
        if (std::memcmp(fourcc, "EXIF", 4) == 0) {
            double dx = 0.0;
            double dy = 0.0;
            if (parse_exif_payload(data + pos + 8, len, dx, dy)) {
                return normalize(dx, dy);
            }
            return out;
        }
        const std::size_t advance = 8u + static_cast<std::size_t>(len) +
                                    (static_cast<std::size_t>(len) & 1u);
        if (advance > size - pos) {
            break;
        }
        pos += advance;
    }
    return out;
}

namespace {

constexpr std::size_t kMaxExifItemBytes = 1u * 1024u * 1024u;
constexpr std::size_t kMaxMetaScanBytes = 1u * 1024u * 1024u;
constexpr int kMaxBoxDepth = 8;
constexpr std::size_t kMaxBoxesPerContainer = 4096;
constexpr std::uint32_t kMaxItems = 4096;
constexpr std::size_t kMaxExifItems = 8;

bool box_type_is(const std::uint8_t* type, const char* name) noexcept {
    return std::memcmp(type, name, 4) == 0;
}

struct isobmff_box {
    const std::uint8_t* type = nullptr;
    std::size_t payload_offset = 0;  // relative to the buffer base passed in
    std::size_t payload_length = 0;
    std::size_t next_offset = 0;     // relative to the buffer base passed in
};

// Reads one ISO-BMFF box header at `offset` within [0, limit) of `data`.
// Supports 32-bit sizes, 64-bit extended sizes (size == 1) and size == 0
// (box extends to the container end); every box must fit inside the container.
bool read_isobmff_box(const std::uint8_t* data, std::size_t limit,
                      std::size_t offset, isobmff_box& out) noexcept {
    if (offset > limit || limit - offset < 8) {
        return false;
    }
    const std::uint32_t size32 = rd_be32(data + offset);
    std::uint64_t size64 = size32;
    std::size_t header = 8;
    if (size32 == 1) {
        if (limit - offset < 16) {
            return false;
        }
        size64 = (static_cast<std::uint64_t>(rd_be32(data + offset + 8)) << 32) |
                 static_cast<std::uint64_t>(rd_be32(data + offset + 12));
        header = 16;
    } else if (size32 == 0) {
        size64 = static_cast<std::uint64_t>(limit - offset);
    }
    if (size64 < header ||
        size64 > static_cast<std::uint64_t>(limit - offset)) {
        return false;
    }
    out.type = data + offset + 4;
    out.payload_offset = offset + header;
    out.payload_length = static_cast<std::size_t>(size64) - header;
    out.next_offset = offset + static_cast<std::size_t>(size64);
    return true;
}

bool parse_exif_blob(const std::uint8_t* data, std::size_t size, double& dx,
                     double& dy) noexcept {
    if (data == nullptr || size == 0 || size > kMaxExifItemBytes) {
        return false;
    }
    if (parse_exif_payload(data, size, dx, dy)) {
        return true;
    }
    // HEIF/AVIF Exif items start with a 4-byte big-endian offset to the TIFF
    // header measured from the end of that field.
    if (size > 4) {
        const std::uint32_t offset = rd_be32(data);
        if (static_cast<std::size_t>(offset) <= size - 4) {
            if (parse_exif_payload(
                    data + 4 + static_cast<std::size_t>(offset),
                    size - 4 - static_cast<std::size_t>(offset), dx, dy)) {
                return true;
            }
            if (parse_exif_payload(data + 4, size - 4, dx, dy)) {
                return true;
            }
        }
    }
    return false;
}

bool collect_exif_item_ids(const std::uint8_t* data, const isobmff_box& box,
                           std::uint32_t* ids, std::size_t max_ids,
                           std::size_t& count) noexcept {
    count = 0;
    const std::size_t len = box.payload_length;
    if (len < 6) {
        return false;
    }
    const std::uint8_t* p = data + box.payload_offset;
    const std::uint8_t version = p[0];
    std::size_t pos = 4;
    std::uint32_t entry_count = 0;
    if (version == 0) {
        entry_count = rd_be16(p + pos);
        pos += 2;
    } else {
        if (len - pos < 4) {
            return false;
        }
        entry_count = rd_be32(p + pos);
        pos += 4;
    }
    if (entry_count > kMaxItems) {
        return false;
    }
    for (std::uint32_t i = 0; i < entry_count; ++i) {
        isobmff_box infe;
        if (!read_isobmff_box(p, len, pos, infe)) {
            return false;
        }
        if (box_type_is(infe.type, "infe") && infe.payload_length >= 4) {
            const std::uint8_t* q = p + infe.payload_offset;
            const std::uint8_t iver = q[0];
            std::size_t qpos = 4;
            if (iver == 2 || iver == 3) {
                const std::size_t id_size = (iver == 3) ? 4 : 2;
                if (infe.payload_length >= qpos + id_size + 2 + 4) {
                    std::uint32_t item_id = 0;
                    if (iver == 3) {
                        item_id = rd_be32(q + qpos);
                    } else {
                        item_id = rd_be16(q + qpos);
                    }
                    qpos += id_size;
                    qpos += 2;  // item_protection_index
                    if (box_type_is(q + qpos, "Exif") && count < max_ids) {
                        ids[count++] = item_id;
                    }
                }
            }
        }
        pos = infe.next_offset;
    }
    return true;
}

std::uint64_t read_be_var(const std::uint8_t* p, std::size_t bytes) noexcept {
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < bytes; ++i) {
        v = (v << 8) | p[i];
    }
    return v;
}

bool read_iloc_exif(const std::uint8_t* file, std::size_t file_size,
                    const std::uint8_t* p, std::size_t len,
                    const std::uint32_t* exif_ids, std::size_t exif_id_count,
                    double& dx, double& dy) noexcept {
    if (len < 8) {
        return false;
    }
    const std::uint8_t version = p[0];
    if (version > 2) {
        return false;
    }
    const std::uint8_t b0 = p[4];
    const std::uint8_t b1 = p[5];
    const std::size_t offset_size = b0 >> 4;
    const std::size_t length_size = b0 & 0x0F;
    const std::size_t base_offset_size = b1 >> 4;
    const std::size_t index_size =
        (version == 1 || version == 2) ? (b1 & 0x0F) : 0;
    if (offset_size > 8 || length_size > 8 || base_offset_size > 8 ||
        index_size > 8) {
        return false;
    }
    std::size_t pos = 6;
    auto need = [&](std::size_t n) noexcept { return pos <= len && n <= len - pos; };
    std::uint32_t item_count = 0;
    if (version < 2) {
        if (!need(2)) {
            return false;
        }
        item_count = rd_be16(p + pos);
        pos += 2;
    } else {
        if (!need(4)) {
            return false;
        }
        item_count = rd_be32(p + pos);
        pos += 4;
    }
    if (item_count > kMaxItems) {
        return false;
    }
    for (std::uint32_t i = 0; i < item_count; ++i) {
        std::uint32_t item_id = 0;
        if (version < 2) {
            if (!need(2)) {
                return false;
            }
            item_id = rd_be16(p + pos);
            pos += 2;
        } else {
            if (!need(4)) {
                return false;
            }
            item_id = rd_be32(p + pos);
            pos += 4;
        }
        std::uint8_t construction_method = 0;
        if (version == 1 || version == 2) {
            if (!need(2)) {
                return false;
            }
            construction_method =
                static_cast<std::uint8_t>(rd_be16(p + pos) & 0x0F);
            pos += 2;
        }
        if (!need(2)) {
            return false;
        }
        pos += 2;  // data_reference_index
        if (!need(base_offset_size)) {
            return false;
        }
        const std::uint64_t base_offset =
            read_be_var(p + pos, base_offset_size);
        pos += base_offset_size;
        if (!need(2)) {
            return false;
        }
        const std::uint16_t extent_count = rd_be16(p + pos);
        pos += 2;
        if (extent_count > 64) {
            return false;
        }
        bool is_exif = false;
        for (std::size_t k = 0; k < exif_id_count; ++k) {
            if (exif_ids[k] == item_id) {
                is_exif = true;
                break;
            }
        }
        for (std::uint16_t e = 0; e < extent_count; ++e) {
            if ((version == 1 || version == 2) && index_size > 0) {
                if (!need(index_size)) {
                    return false;
                }
                pos += index_size;
            }
            if (!need(offset_size)) {
                return false;
            }
            const std::uint64_t extent_offset =
                read_be_var(p + pos, offset_size);
            pos += offset_size;
            if (!need(length_size)) {
                return false;
            }
            const std::uint64_t extent_length =
                read_be_var(p + pos, length_size);
            pos += length_size;
            if (!is_exif || construction_method != 0) {
                continue;
            }
            if (extent_length == 0 || extent_length > kMaxExifItemBytes) {
                continue;
            }
            if (base_offset > UINT64_MAX - extent_offset) {
                continue;
            }
            const std::uint64_t abs = base_offset + extent_offset;
            if (abs > file_size ||
                extent_length > file_size - static_cast<std::size_t>(abs)) {
                continue;
            }
            if (parse_exif_blob(file + static_cast<std::size_t>(abs),
                                static_cast<std::size_t>(extent_length), dx,
                                dy)) {
                return true;
            }
        }
    }
    return false;
}

bool process_meta_box(const std::uint8_t* file, std::size_t file_size,
                      const isobmff_box& box, double& dx, double& dy) noexcept {
    const std::uint8_t* p = file + box.payload_offset;
    const std::size_t len = box.payload_length;
    std::size_t children_start = 0;
    isobmff_box probe;
    // ISO 'meta' is a FullBox (4-byte version/flags) followed by children;
    // some writers emit plain boxes directly. Probe both layouts.
    if (len >= 4 && read_isobmff_box(p, len, 4, probe)) {
        children_start = 4;
    } else if (read_isobmff_box(p, len, 0, probe)) {
        children_start = 0;
    } else if (len >= 4) {
        children_start = 4;
    }

    isobmff_box iinf{};
    isobmff_box iloc{};
    bool have_iinf = false;
    bool have_iloc = false;
    std::size_t pos = children_start;
    std::size_t boxes = 0;
    while (pos < len && boxes++ < kMaxBoxesPerContainer) {
        isobmff_box child;
        if (!read_isobmff_box(p, len, pos, child)) {
            break;
        }
        if (box_type_is(child.type, "iinf")) {
            iinf = child;
            have_iinf = true;
        } else if (box_type_is(child.type, "iloc")) {
            iloc = child;
            have_iloc = true;
        } else if (box_type_is(child.type, "Exif")) {
            if (parse_exif_blob(p + child.payload_offset,
                                child.payload_length, dx, dy)) {
                return true;
            }
        }
        pos = child.next_offset;
    }

    if (have_iinf && have_iloc) {
        std::uint32_t exif_ids[kMaxExifItems]{};
        std::size_t id_count = 0;
        if (collect_exif_item_ids(p, iinf, exif_ids, kMaxExifItems,
                                  id_count) &&
            id_count > 0) {
            if (read_iloc_exif(file, file_size, p + iloc.payload_offset,
                               iloc.payload_length, exif_ids, id_count, dx,
                               dy)) {
                return true;
            }
        }
    }

    // Bounded fallback: raw Exif payload stored directly in the meta box
    // (never scans the whole file / mdat). Capped to 1 MiB of meta payload.
    const std::size_t scan = len < kMaxMetaScanBytes ? len : kMaxMetaScanBytes;
    for (std::size_t i = 0; i + 6 + 8 <= scan; ++i) {
        if (p[i] == 'E' && p[i + 1] == 'x' && p[i + 2] == 'i' &&
            p[i + 3] == 'f' && p[i + 4] == 0 && p[i + 5] == 0) {
            if (parse_exif_tiff(p + i + 6, scan - (i + 6), dx, dy)) {
                return true;
            }
        }
    }
    return false;
}

bool process_isobmff_container(const std::uint8_t* file, std::size_t file_size,
                               std::size_t start, std::size_t limit,
                               int depth, double& dx, double& dy) noexcept {
    if (depth > kMaxBoxDepth) {
        return false;
    }
    std::size_t pos = start;
    std::size_t boxes = 0;
    while (pos < limit && boxes++ < kMaxBoxesPerContainer) {
        isobmff_box box;
        if (!read_isobmff_box(file, limit, pos, box)) {
            return false;
        }
        if (box_type_is(box.type, "meta")) {
            if (process_meta_box(file, file_size, box, dx, dy)) {
                return true;
            }
        } else if (box_type_is(box.type, "moov") ||
                   box_type_is(box.type, "trak") ||
                   box_type_is(box.type, "udta") ||
                   box_type_is(box.type, "mdia") ||
                   box_type_is(box.type, "minf")) {
            if (process_isobmff_container(file, file_size,
                                          box.payload_offset, box.next_offset,
                                          depth + 1, dx, dy)) {
                return true;
            }
        } else if (box_type_is(box.type, "Exif") ||
                   box_type_is(box.type, "exif")) {
            if (box.payload_length <= kMaxExifItemBytes &&
                parse_exif_blob(file + box.payload_offset, box.payload_length,
                                dx, dy)) {
                return true;
            }
        }
        pos = box.next_offset;
    }
    return false;
}

}  // namespace

dpi_values from_isobmff_exif(const std::uint8_t* data, std::size_t size) noexcept {
    dpi_values out{};
    if (data == nullptr || size < 8) {
        return out;
    }
    double dx = 0.0;
    double dy = 0.0;
    if (process_isobmff_container(data, size, 0, size, 0, dx, dy) &&
        dx > 0.0 && dy > 0.0) {
        return normalize(dx, dy);
    }
    return out;
}

dpi_values for_codec(const std::uint8_t* data, std::size_t size,
                     codec_id codec) noexcept {
    switch (codec) {
        case codec_id::jpeg: return from_jpeg(data, size);
        case codec_id::png_wic: return from_png(data, size);
        case codec_id::webp: return from_webp(data, size);
        case codec_id::avif:
        case codec_id::heic: return from_isobmff_exif(data, size);
        case codec_id::bmp_wic:
        case codec_id::gif_wic:
        case codec_id::tiff_wic:
        case codec_id::ico_wic:
        case codec_id::cur_wic:
        case codec_id::tga:
        default: return dpi_values{};
    }
}

}  // namespace oz::viewer_core::image_dpi_detail
