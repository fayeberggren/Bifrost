#include "bifrost/image.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <stb/stb_image.h>

#include <nanosvg/nanosvg.h>

#include <nanosvg/nanosvgrast.h>

namespace bifrost::image {
namespace {

constexpr uint32_t maximumImageDimension = 8192;
constexpr size_t maximumXpmFileSize = 16 * 1024 * 1024;

struct StbiDeleter {
    void operator()(stbi_uc* pixels) const
    {
        stbi_image_free(pixels);
    }
};

struct SvgImageDeleter {
    void operator()(NSVGimage* image) const
    {
        nsvgDelete(image);
    }
};

struct SvgRasterizerDeleter {
    void operator()(NSVGrasterizer* rasterizer) const
    {
        nsvgDeleteRasterizer(rasterizer);
    }
};

using StbiPixels = std::unique_ptr<stbi_uc, StbiDeleter>;
using SvgImage = std::unique_ptr<NSVGimage, SvgImageDeleter>;
using SvgRasterizer = std::unique_ptr<NSVGrasterizer, SvgRasterizerDeleter>;

ui::Bitmap rgbaBitmap(const uint8_t* bytes, uint32_t width, uint32_t height, size_t stride)
{
    if (bytes == nullptr || width == 0 || height == 0 ||
        width > maximumImageDimension || height > maximumImageDimension) {
        return {};
    }

    const size_t pixelCount = static_cast<size_t>(width) * height;
    ui::Bitmap bitmap{
        .width = width,
        .height = height,
        .pixels = {},
    };
    bitmap.pixels.reserve(pixelCount);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* row = bytes + static_cast<size_t>(y) * stride;
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t* pixel = row + static_cast<size_t>(x) * 4;
            bitmap.pixels.push_back(ui::Color::srgb(
                pixel[0],
                pixel[1],
                pixel[2],
                static_cast<float>(pixel[3]) / 255.0f
            ));
        }
    }
    return bitmap;
}

ui::Color interpolatedColor(const ui::Color& first, const ui::Color& second, float amount)
{
    return {
        .r = first.r + (second.r - first.r) * amount,
        .g = first.g + (second.g - first.g) * amount,
        .b = first.b + (second.b - first.b) * amount,
        .a = first.a + (second.a - first.a) * amount,
    };
}

ui::Color premultiplied(const ui::Color& color)
{
    return {
        .r = color.r * color.a,
        .g = color.g * color.a,
        .b = color.b * color.a,
        .a = color.a,
    };
}

ui::Color unpremultiplied(const ui::Color& color)
{
    if (color.a <= 0.0f) {
        return {.r = 0.0f, .g = 0.0f, .b = 0.0f, .a = 0.0f};
    }
    return {
        .r = color.r / color.a,
        .g = color.g / color.a,
        .b = color.b / color.a,
        .a = color.a,
    };
}

ui::Bitmap scaledBitmap(const ui::Bitmap& source, uint32_t maximumSize)
{
    if (source.width == 0 || source.height == 0 || source.pixels.empty() || maximumSize == 0) {
        return {};
    }

    const float scale = static_cast<float>(maximumSize) /
        static_cast<float>(std::max(source.width, source.height));
    const uint32_t targetWidth = std::clamp(
        static_cast<uint32_t>(std::lround(static_cast<float>(source.width) * scale)),
        1u,
        maximumSize
    );
    const uint32_t targetHeight = std::clamp(
        static_cast<uint32_t>(std::lround(static_cast<float>(source.height) * scale)),
        1u,
        maximumSize
    );
    if (targetWidth == source.width && targetHeight == source.height) {
        return source;
    }

    ui::Bitmap target{
        .width = targetWidth,
        .height = targetHeight,
        .pixels = {},
    };
    target.pixels.reserve(static_cast<size_t>(targetWidth) * targetHeight);

    for (uint32_t y = 0; y < targetHeight; ++y) {
        const float sourceY = (static_cast<float>(y) + 0.5f) *
            static_cast<float>(source.height) / static_cast<float>(targetHeight) - 0.5f;
        const int y0 = std::clamp(static_cast<int>(std::floor(sourceY)), 0, static_cast<int>(source.height) - 1);
        const int y1 = std::min(y0 + 1, static_cast<int>(source.height) - 1);
        const float yAmount = std::clamp(sourceY - static_cast<float>(y0), 0.0f, 1.0f);

        for (uint32_t x = 0; x < targetWidth; ++x) {
            const float sourceX = (static_cast<float>(x) + 0.5f) *
                static_cast<float>(source.width) / static_cast<float>(targetWidth) - 0.5f;
            const int x0 = std::clamp(static_cast<int>(std::floor(sourceX)), 0, static_cast<int>(source.width) - 1);
            const int x1 = std::min(x0 + 1, static_cast<int>(source.width) - 1);
            const float xAmount = std::clamp(sourceX - static_cast<float>(x0), 0.0f, 1.0f);

            const auto pixelAt = [&](int sampleX, int sampleY) -> const ui::Color& {
                return source.pixels[static_cast<size_t>(sampleY) * source.width + static_cast<size_t>(sampleX)];
            };
            const ui::Color top = interpolatedColor(
                premultiplied(pixelAt(x0, y0)),
                premultiplied(pixelAt(x1, y0)),
                xAmount
            );
            const ui::Color bottom = interpolatedColor(
                premultiplied(pixelAt(x0, y1)),
                premultiplied(pixelAt(x1, y1)),
                xAmount
            );
            target.pixels.push_back(unpremultiplied(interpolatedColor(top, bottom, yAmount)));
        }
    }
    return target;
}

ui::Bitmap rasterizedSvg(NSVGimage* image, uint32_t size)
{
    if (image == nullptr || image->width <= 0.0f || image->height <= 0.0f || size == 0) {
        return {};
    }

    SvgRasterizer rasterizer(nsvgCreateRasterizer());
    if (rasterizer == nullptr) {
        return {};
    }

    std::vector<uint8_t> bytes(static_cast<size_t>(size) * size * 4, 0);
    const float scale = std::min(
        static_cast<float>(size) / image->width,
        static_cast<float>(size) / image->height
    );
    const float x = (static_cast<float>(size) - image->width * scale) * 0.5f;
    const float y = (static_cast<float>(size) - image->height * scale) * 0.5f;
    nsvgRasterize(
        rasterizer.get(),
        image,
        x,
        y,
        scale,
        bytes.data(),
        static_cast<int>(size),
        static_cast<int>(size),
        static_cast<int>(size * 4)
    );
    return rgbaBitmap(bytes.data(), size, size, static_cast<size_t>(size) * 4);
}

ui::Bitmap loadSvg(const std::filesystem::path& path, uint32_t size)
{
    SvgImage image(nsvgParseFromFile(path.c_str(), "px", 96.0f));
    return rasterizedSvg(image.get(), size);
}

ui::Bitmap loadPng(const std::filesystem::path& path, uint32_t size)
{
    int width = 0;
    int height = 0;
    int sourceChannels = 0;
    StbiPixels bytes(stbi_load(path.c_str(), &width, &height, &sourceChannels, 4));
    if (bytes == nullptr || width <= 0 || height <= 0 ||
        width > static_cast<int>(maximumImageDimension) || height > static_cast<int>(maximumImageDimension)) {
        return {};
    }

    return scaledBitmap(
        rgbaBitmap(
            bytes.get(),
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(height),
            static_cast<size_t>(width) * 4
        ),
        size
    );
}

std::vector<std::string> xpmStrings(std::string_view source)
{
    std::vector<std::string> strings;
    std::string current;
    bool quoted = false;
    bool escaped = false;

    for (const char character : source) {
        if (!quoted) {
            if (character == '"') {
                quoted = true;
                current.clear();
            }
            continue;
        }

        if (escaped) {
            switch (character) {
            case 'n':
                current.push_back('\n');
                break;
            case 'r':
                current.push_back('\r');
                break;
            case 't':
                current.push_back('\t');
                break;
            default:
                current.push_back(character);
                break;
            }
            escaped = false;
        } else if (character == '\\') {
            escaped = true;
        } else if (character == '"') {
            strings.push_back(current);
            quoted = false;
        } else {
            current.push_back(character);
        }
    }
    return strings;
}

std::optional<uint16_t> hexColorComponent(std::string_view value)
{
    uint16_t component = 0;
    for (const char character : value) {
        component = static_cast<uint16_t>(component << 4u);
        if (character >= '0' && character <= '9') {
            component = static_cast<uint16_t>(component | static_cast<uint16_t>(character - '0'));
        } else if (character >= 'a' && character <= 'f') {
            component = static_cast<uint16_t>(component | static_cast<uint16_t>(character - 'a' + 10));
        } else if (character >= 'A' && character <= 'F') {
            component = static_cast<uint16_t>(component | static_cast<uint16_t>(character - 'A' + 10));
        } else {
            return std::nullopt;
        }
    }
    return component;
}

std::optional<ui::Color> xpmColor(std::string_view value)
{
    std::string lowered(value);
    std::ranges::transform(lowered, lowered.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    if (lowered == "none" || lowered == "transparent") {
        return ui::Color{.r = 0.0f, .g = 0.0f, .b = 0.0f, .a = 0.0f};
    }

    static const std::unordered_map<std::string, std::array<uint8_t, 3>> namedColors = {
        {"black", {0, 0, 0}},
        {"white", {255, 255, 255}},
        {"red", {255, 0, 0}},
        {"green", {0, 128, 0}},
        {"blue", {0, 0, 255}},
        {"gray", {128, 128, 128}},
        {"grey", {128, 128, 128}},
    };
    if (const auto named = namedColors.find(lowered); named != namedColors.end()) {
        return ui::Color::srgb(named->second[0], named->second[1], named->second[2]);
    }

    if (!value.starts_with('#')) {
        return std::nullopt;
    }
    value.remove_prefix(1);
    const size_t digitsPerComponent = value.size() / 3;
    if ((digitsPerComponent != 1 && digitsPerComponent != 2 && digitsPerComponent != 4) ||
        value.size() != digitsPerComponent * 3) {
        return std::nullopt;
    }

    const auto red = hexColorComponent(value.substr(0, digitsPerComponent));
    const auto green = hexColorComponent(value.substr(digitsPerComponent, digitsPerComponent));
    const auto blue = hexColorComponent(value.substr(digitsPerComponent * 2, digitsPerComponent));
    if (!red || !green || !blue) {
        return std::nullopt;
    }
    const uint16_t maximum = static_cast<uint16_t>((1u << static_cast<unsigned>(digitsPerComponent * 4)) - 1u);
    const auto byte = [maximum](uint16_t component) {
        return static_cast<uint8_t>((static_cast<uint32_t>(component) * 255u + maximum / 2u) / maximum);
    };
    return ui::Color::srgb(byte(*red), byte(*green), byte(*blue));
}

ui::Bitmap loadXpm(const std::filesystem::path& path, uint32_t size)
{
    std::error_code error;
    const uintmax_t fileSize = std::filesystem::file_size(path, error);
    if (error || fileSize == 0 || fileSize > maximumXpmFileSize) {
        return {};
    }

    std::ifstream file(path, std::ios::binary);
    std::string source(static_cast<size_t>(fileSize), '\0');
    if (!file.read(source.data(), static_cast<std::streamsize>(source.size()))) {
        return {};
    }
    const std::vector<std::string> strings = xpmStrings(source);
    if (strings.empty()) {
        return {};
    }

    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t colorCount = 0;
    uint32_t charactersPerPixel = 0;
    std::istringstream header(strings.front());
    if (!(header >> width >> height >> colorCount >> charactersPerPixel) ||
        width == 0 || height == 0 || width > maximumImageDimension || height > maximumImageDimension ||
        colorCount == 0 || colorCount > 65536 || charactersPerPixel == 0 || charactersPerPixel > 8 ||
        strings.size() < static_cast<size_t>(1 + colorCount + height)) {
        return {};
    }

    std::unordered_map<std::string, ui::Color> colors;
    colors.reserve(colorCount);
    for (uint32_t i = 0; i < colorCount; ++i) {
        const std::string& definition = strings[static_cast<size_t>(i) + 1];
        if (definition.size() < charactersPerPixel) {
            return {};
        }

        std::istringstream attributes(definition.substr(charactersPerPixel));
        std::string field;
        std::string colorText;
        while (attributes >> field) {
            if (field == "c" && attributes >> colorText) {
                break;
            }
            std::string ignored;
            attributes >> ignored;
        }
        const std::optional<ui::Color> color = xpmColor(colorText);
        if (!color) {
            return {};
        }
        colors.emplace(definition.substr(0, charactersPerPixel), *color);
    }

    ui::Bitmap bitmap{
        .width = width,
        .height = height,
        .pixels = {},
    };
    bitmap.pixels.reserve(static_cast<size_t>(width) * height);
    for (uint32_t y = 0; y < height; ++y) {
        const std::string& row = strings[static_cast<size_t>(1 + colorCount + y)];
        if (row.size() < static_cast<size_t>(width) * charactersPerPixel) {
            return {};
        }
        for (uint32_t x = 0; x < width; ++x) {
            const std::string key = row.substr(static_cast<size_t>(x) * charactersPerPixel, charactersPerPixel);
            const auto color = colors.find(key);
            if (color == colors.end()) {
                return {};
            }
            bitmap.pixels.push_back(color->second);
        }
    }
    return scaledBitmap(bitmap, size);
}

std::string lowercaseExtension(const std::filesystem::path& path)
{
    std::string extension = path.extension().string();
    std::ranges::transform(extension, extension.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return extension;
}

} // namespace

ui::Bitmap load(const std::filesystem::path& path, uint32_t maximumSize)
{
    if (maximumSize == 0 || maximumSize > maximumImageDimension) {
        return {};
    }

    const std::string extension = lowercaseExtension(path);
    if (extension == ".svg") {
        return loadSvg(path, maximumSize);
    }
    if (extension == ".xpm") {
        return loadXpm(path, maximumSize);
    }
    if (extension == ".png") {
        return loadPng(path, maximumSize);
    }

    if (ui::Bitmap bitmap = loadPng(path, maximumSize); !bitmap.pixels.empty()) {
        return bitmap;
    }
    if (ui::Bitmap bitmap = loadSvg(path, maximumSize); !bitmap.pixels.empty()) {
        return bitmap;
    }
    return loadXpm(path, maximumSize);
}

ui::Bitmap renderSvg(std::string_view source, uint32_t size)
{
    if (source.empty() || size == 0 || size > maximumImageDimension) {
        return {};
    }

    std::vector<char> mutableSource(source.begin(), source.end());
    mutableSource.push_back('\0');
    SvgImage image(nsvgParse(mutableSource.data(), "px", 96.0f));
    return rasterizedSvg(image.get(), size);
}

} // namespace bifrost::image
