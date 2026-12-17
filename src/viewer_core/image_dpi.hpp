// image_dpi.hpp - bounded pure embedded-DPI extraction (JPEG JFIF/EXIF, PNG
// pHYs, WebP EXIF, AVIF/HEIC EXIF). Internal to ozviewer_core; the registry in
// codec.cpp is the caller. WIC container formats (BMP/GIF/TIFF/ICO/CUR) read
// frame resolution directly from IWICBitmapFrameDecode::GetResolution during
// decode; TGA has no DPI metadata and keeps the 96 DPI fallback.
#pragma once

#include "oz/viewer_core/codec.hpp"

namespace oz::viewer_core::image_dpi_detail {

struct dpi_values {
    double x = 96.0;
    double y = 96.0;
};

// 96 DPI fallback for non-finite, non-positive, or absurd (> 10000) values.
double sanitize_dpi(double dpi) noexcept;
dpi_values normalize(double x, double y) noexcept;

// EXIF TIFF header (II/MM, magic 42) resolution tags 282/283/296.
bool parse_exif_tiff(const std::uint8_t* tiff, std::size_t size, double& dx,
                     double& dy) noexcept;

// EXIF payload with optional leading "Exif\0\0".
bool parse_exif_payload(const std::uint8_t* data, std::size_t size, double& dx,
                        double& dy) noexcept;

dpi_values from_jpeg(const std::uint8_t* data, std::size_t size) noexcept;
dpi_values from_png(const std::uint8_t* data, std::size_t size) noexcept;
dpi_values from_webp(const std::uint8_t* data, std::size_t size) noexcept;
dpi_values from_isobmff_exif(const std::uint8_t* data, std::size_t size) noexcept;

// Pure dispatch by codec; WIC containers and TGA always yield 96.
dpi_values for_codec(const std::uint8_t* data, std::size_t size,
                     codec_id codec) noexcept;

}  // namespace oz::viewer_core::image_dpi
