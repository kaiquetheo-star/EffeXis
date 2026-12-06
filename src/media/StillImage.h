#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>


namespace media
{
    // RGBA pixels, top row first, rescaled to a width (its shape kept) as
    // RGBA pixels.
    std::vector<uint8_t> scaleRgba(const uint8_t* rgba, int width, int height, int outWidth);

    // The same pixels as a PNG, reduced to a width (its shape kept); the
    // whole picture when outWidth is 0 or above the width. Empty when the
    // encoder is not there.
    std::vector<uint8_t> encodePng(const uint8_t* rgba, int width, int height, int outWidth = 0);

    // An image file (PNG among others) as RGBA pixels, with its size asked
    // here. Empty when the file is missing or cannot be decoded.
    std::vector<uint8_t> readImage(const std::filesystem::path& path, int& width, int& height);
}
