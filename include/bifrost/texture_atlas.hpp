#pragma once

#include "bifrost/ui.hpp"

#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace bifrost::ui {

struct TextureRegion {
    Vec2 topLeft;
    Vec2 bottomRight;
};

class TextureAtlas {
public:
    static constexpr uint32_t extent = 2048;

    TextureAtlas();

    [[nodiscard]] const TextureRegion& solidRegion() const;
    [[nodiscard]] TextureRegion bitmapRegion(const Bitmap& bitmap);
    [[nodiscard]] TextureRegion alphaMaskRegion(
        uint64_t key,
        uint32_t width,
        uint32_t height,
        std::span<const uint8_t> alpha
    );

    [[nodiscard]] std::span<const uint8_t> pixels() const;
    [[nodiscard]] uint32_t usedHeight() const;
    [[nodiscard]] uint64_t generation() const;

private:
    struct Allocation {
        uint32_t x = 0;
        uint32_t y = 0;
        TextureRegion region;
    };

    std::vector<uint8_t> pixels_;
    std::unordered_map<const Bitmap*, TextureRegion> bitmapRegions_;
    std::unordered_map<uint64_t, TextureRegion> alphaMaskRegions_;
    TextureRegion solidRegion_;
    uint32_t nextX_ = 0;
    uint32_t nextY_ = 0;
    uint32_t rowHeight_ = 0;
    uint32_t usedHeight_ = 0;
    uint64_t generation_ = 0;

    [[nodiscard]] Allocation allocate(uint32_t width, uint32_t height);
    void writePixel(uint32_t x, uint32_t y, Color color);
};

} // namespace bifrost::ui
