#include "bifrost/texture_atlas.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace bifrost::ui {
namespace {

constexpr uint32_t padding = 1;

uint8_t normalizedByte(float value)
{
    return static_cast<uint8_t>(std::round(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

} // namespace

TextureAtlas::TextureAtlas()
{
    const Allocation solid = allocate(1, 1);
    solidRegion_ = solid.region;
    writePixel(solid.x, solid.y, {});
    ++generation_;
}

const TextureRegion& TextureAtlas::solidRegion() const
{
    return solidRegion_;
}

TextureRegion TextureAtlas::bitmapRegion(const Bitmap& bitmap)
{
    if (const auto found = bitmapRegions_.find(&bitmap); found != bitmapRegions_.end()) {
        return found->second;
    }

    const size_t pixelCount = static_cast<size_t>(bitmap.width) * bitmap.height;
    if (bitmap.width == 0 || bitmap.height == 0 || bitmap.pixels.size() < pixelCount) {
        return solidRegion_;
    }

    const Allocation allocation = allocate(bitmap.width, bitmap.height);
    for (uint32_t y = 0; y < bitmap.height; ++y) {
        for (uint32_t x = 0; x < bitmap.width; ++x) {
            writePixel(allocation.x + x, allocation.y + y, bitmap.pixels[static_cast<size_t>(y) * bitmap.width + x]);
        }
    }
    ++generation_;
    bitmapRegions_.emplace(&bitmap, allocation.region);
    return allocation.region;
}

TextureRegion TextureAtlas::alphaMaskRegion(
    uint64_t key,
    uint32_t width,
    uint32_t height,
    std::span<const uint8_t> alpha
)
{
    if (const auto found = alphaMaskRegions_.find(key); found != alphaMaskRegions_.end()) {
        return found->second;
    }

    const size_t pixelCount = static_cast<size_t>(width) * height;
    if (width == 0 || height == 0 || alpha.size() < pixelCount) {
        return solidRegion_;
    }

    const Allocation allocation = allocate(width, height);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t value = alpha[static_cast<size_t>(y) * width + x];
            const size_t offset = (static_cast<size_t>(allocation.y + y) * extent + allocation.x + x) * 4;
            pixels_[offset] = std::numeric_limits<uint8_t>::max();
            pixels_[offset + 1] = std::numeric_limits<uint8_t>::max();
            pixels_[offset + 2] = std::numeric_limits<uint8_t>::max();
            pixels_[offset + 3] = value;
        }
    }
    ++generation_;
    alphaMaskRegions_.emplace(key, allocation.region);
    return allocation.region;
}

std::span<const uint8_t> TextureAtlas::pixels() const
{
    return pixels_;
}

uint32_t TextureAtlas::usedHeight() const
{
    return usedHeight_;
}

uint64_t TextureAtlas::generation() const
{
    return generation_;
}

TextureAtlas::Allocation TextureAtlas::allocate(uint32_t width, uint32_t height)
{
    const uint32_t packedWidth = width + padding * 2;
    const uint32_t packedHeight = height + padding * 2;
    if (packedWidth > extent || packedHeight > extent) {
        throw std::runtime_error("UI texture is larger than the texture atlas");
    }

    if (nextX_ + packedWidth > extent) {
        nextX_ = 0;
        nextY_ += rowHeight_;
        rowHeight_ = 0;
    }
    if (nextY_ + packedHeight > extent) {
        throw std::runtime_error("UI texture atlas is full");
    }

    const uint32_t x = nextX_ + padding;
    const uint32_t y = nextY_ + padding;
    nextX_ += packedWidth;
    rowHeight_ = std::max(rowHeight_, packedHeight);
    usedHeight_ = std::max(usedHeight_, nextY_ + packedHeight);
    pixels_.resize(static_cast<size_t>(extent) * usedHeight_ * 4, 0);

    return {
        .x = x,
        .y = y,
        .region = {
            .topLeft = {
                static_cast<float>(x) / static_cast<float>(extent),
                static_cast<float>(y) / static_cast<float>(extent),
            },
            .bottomRight = {
                static_cast<float>(x + width) / static_cast<float>(extent),
                static_cast<float>(y + height) / static_cast<float>(extent),
            },
        },
    };
}

void TextureAtlas::writePixel(uint32_t x, uint32_t y, Color color)
{
    const size_t offset = (static_cast<size_t>(y) * extent + x) * 4;
    pixels_[offset] = normalizedByte(color.r);
    pixels_[offset + 1] = normalizedByte(color.g);
    pixels_[offset + 2] = normalizedByte(color.b);
    pixels_[offset + 3] = normalizedByte(color.a);
}

} // namespace bifrost::ui
