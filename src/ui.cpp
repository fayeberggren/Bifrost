#include "bifrost/ui.hpp"

#include "bifrost/texture_atlas.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <ft2build.h>
#include FT_FREETYPE_H

namespace bifrost::ui {
namespace {

std::string lowercase(std::string value)
{
    std::ranges::transform(value, value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

void appendColonSeparatedPaths(std::vector<std::filesystem::path>& paths, std::string_view value)
{
    while (!value.empty()) {
        const size_t separator = value.find(':');
        const std::string_view path = value.substr(0, separator);
        if (!path.empty()) {
            paths.emplace_back(path);
        }
        if (separator == std::string_view::npos) {
            break;
        }
        value.remove_prefix(separator + 1);
    }
}

std::vector<std::filesystem::path> fontDirectories()
{
    std::vector<std::filesystem::path> directories;
    const char* home = std::getenv("HOME");
    if (const char* dataHome = std::getenv("XDG_DATA_HOME"); dataHome != nullptr && *dataHome != '\0') {
        directories.emplace_back(std::filesystem::path(dataHome) / "fonts");
    } else if (home != nullptr && *home != '\0') {
        directories.emplace_back(std::filesystem::path(home) / ".local/share/fonts");
    }
    if (home != nullptr && *home != '\0') {
        directories.emplace_back(std::filesystem::path(home) / ".fonts");
    }

    if (const char* dataDirectories = std::getenv("XDG_DATA_DIRS");
        dataDirectories != nullptr && *dataDirectories != '\0') {
        std::vector<std::filesystem::path> roots;
        appendColonSeparatedPaths(roots, dataDirectories);
        for (std::filesystem::path& root : roots) {
            directories.push_back(std::move(root) / "fonts");
        }
    } else {
        directories.emplace_back("/usr/local/share/fonts");
        directories.emplace_back("/usr/share/fonts");
    }
    return directories;
}

int fontPreference(const std::filesystem::path& path)
{
    const std::string name = lowercase(path.filename().string());
    int score = lowercase(path.extension().string()) == ".ttf" ? 0 : 100;

    constexpr std::array preferredNames = {
        "adwaitasans-regular.ttf",
        "notosans-regular.ttf",
        "dejavusans.ttf",
        "liberationsans-regular.ttf",
        "cantarell-vf.otf",
    };
    for (size_t index = 0; index < preferredNames.size(); ++index) {
        if (name == preferredNames[index]) {
            score -= 1000 - static_cast<int>(index);
            break;
        }
    }

    const auto adjust = [&](std::string_view text, int amount) {
        if (name.find(text) != std::string::npos) {
            score += amount;
        }
    };
    adjust("sans", -200);
    adjust("regular", -80);
    adjust("book", -60);
    adjust("medium", -20);
    adjust("mono", 300);
    adjust("serif", 300);
    adjust("bold", 250);
    adjust("italic", 250);
    adjust("oblique", 250);
    adjust("thin", 150);
    adjust("light", 100);
    adjust("black", 250);
    adjust("condensed", 100);
    adjust("emoji", 500);
    adjust("symbol", 500);
    return score;
}

std::vector<std::filesystem::path> discoverFonts()
{
    std::vector<std::filesystem::path> paths;
    std::unordered_set<std::string> seenPaths;
    constexpr auto options = std::filesystem::directory_options::skip_permission_denied;
    for (const std::filesystem::path& directory : fontDirectories()) {
        std::error_code error;
        std::filesystem::recursive_directory_iterator iterator(directory, options, error);
        const std::filesystem::recursive_directory_iterator end;
        while (!error && iterator != end) {
            if (iterator->is_regular_file(error)) {
                const std::string extension = lowercase(iterator->path().extension().string());
                if ((extension == ".ttf" || extension == ".otf") &&
                    seenPaths.insert(iterator->path().string()).second) {
                    paths.push_back(iterator->path());
                }
            }
            iterator.increment(error);
        }
    }

    std::ranges::sort(paths, [](const std::filesystem::path& first, const std::filesystem::path& second) {
        const int firstPreference = fontPreference(first);
        const int secondPreference = fontPreference(second);
        if (firstPreference != secondPreference) {
            return firstPreference < secondPreference;
        }
        return first.string() < second.string();
    });
    return paths;
}

struct FontFace {
    std::filesystem::path path;
    FT_Face face = nullptr;
};

struct FontResources {
    FT_Library library = nullptr;
    std::vector<FontFace> faces;
    std::unordered_map<uint32_t, uint32_t> faceIndexByCodepoint;

    FontResources()
    {
        if (FT_Init_FreeType(&library) != 0) {
            return;
        }
        for (std::filesystem::path& path : discoverFonts()) {
            faces.push_back({.path = std::move(path)});
        }
    }

    ~FontResources()
    {
        for (FontFace& fontFace : faces) {
            if (fontFace.face != nullptr) {
                FT_Done_Face(fontFace.face);
            }
        }
        if (library != nullptr) {
            FT_Done_FreeType(library);
        }
    }

    [[nodiscard]] bool loadFace(size_t index)
    {
        if (index >= faces.size()) {
            return false;
        }
        if (faces[index].face != nullptr) {
            return true;
        }

        return FT_New_Face(library, faces[index].path.c_str(), 0, &faces[index].face) == 0;
    }

    [[nodiscard]] std::pair<FT_Face, uint32_t> faceForCodepoint(uint32_t codepoint)
    {
        if (const auto cached = faceIndexByCodepoint.find(codepoint); cached != faceIndexByCodepoint.end()) {
            const uint32_t faceIndex = cached->second;
            if (loadFace(faceIndex)) {
                return {faces[faceIndex].face, faceIndex};
            }
        }

        for (size_t i = 0; i < faces.size(); ++i) {
            if (!loadFace(i)) {
                continue;
            }
            if (FT_Get_Char_Index(faces[i].face, codepoint) != 0) {
                faceIndexByCodepoint.emplace(codepoint, static_cast<uint32_t>(i));
                return {faces[i].face, static_cast<uint32_t>(i)};
            }
        }

        if (!faces.empty() && loadFace(0)) {
            faceIndexByCodepoint.emplace(codepoint, 0);
            return {faces[0].face, 0};
        }
        return {nullptr, 0};
    }
};

[[nodiscard]] FontResources& fontResources()
{
    static FontResources resources;
    return resources;
}

[[nodiscard]] bool setFontSize(FT_Face face, float size)
{
    const auto pixelSize = static_cast<FT_UInt>(std::max(std::round(size), 1.0f));
    return FT_Set_Pixel_Sizes(face, 0, pixelSize) == 0;
}

[[nodiscard]] uint32_t fontPixelSize(float size)
{
    return static_cast<uint32_t>(std::max(std::round(size), 1.0f));
}

struct TextVerticalMetrics {
    float baseline = 0.0f;
    float inkTop = 0.0f;
    float inkBottom = 0.0f;
};

struct CachedGlyph {
    float advance = 0.0f;
    int bitmapLeft = 0;
    int bitmapTop = 0;
    uint32_t width = 0;
    uint32_t rows = 0;
    std::vector<uint8_t> alpha;
};

struct Utf8Codepoint {
    uint32_t value = 0;
    size_t start = 0;
    size_t end = 0;
};

enum class GlyphContent {
    metrics,
    bitmap,
};

[[nodiscard]] bool isContinuationByte(unsigned char value)
{
    return (value & 0xc0u) == 0x80u;
}

[[nodiscard]] Utf8Codepoint nextCodepoint(std::string_view value, size_t index)
{
    const unsigned char first = static_cast<unsigned char>(value[index]);
    if (first < 0x80u) {
        return {.value = first, .start = index, .end = index + 1};
    }

    uint32_t codepoint = 0xfffdu;
    size_t length = 1;
    if ((first & 0xe0u) == 0xc0u) {
        codepoint = first & 0x1fu;
        length = 2;
    } else if ((first & 0xf0u) == 0xe0u) {
        codepoint = first & 0x0fu;
        length = 3;
    } else if ((first & 0xf8u) == 0xf0u) {
        codepoint = first & 0x07u;
        length = 4;
    }

    if (index + length > value.size()) {
        return {.value = 0xfffdu, .start = index, .end = index + 1};
    }

    for (size_t i = 1; i < length; ++i) {
        const unsigned char next = static_cast<unsigned char>(value[index + i]);
        if (!isContinuationByte(next)) {
            return {.value = 0xfffdu, .start = index, .end = index + 1};
        }
        codepoint = (codepoint << 6u) | (next & 0x3fu);
    }

    const bool overlong = (length == 2 && codepoint < 0x80u) || (length == 3 && codepoint < 0x800u) ||
                          (length == 4 && codepoint < 0x10000u);
    const bool surrogate = codepoint >= 0xd800u && codepoint <= 0xdfffu;
    if (overlong || surrogate || codepoint > 0x10ffffu) {
        return {.value = 0xfffdu, .start = index, .end = index + 1};
    }

    return {.value = codepoint, .start = index, .end = index + length};
}

[[nodiscard]] uint64_t glyphCacheKey(uint32_t pixelSize, uint32_t faceIndex, uint32_t codepoint)
{
    return (static_cast<uint64_t>(pixelSize & 0xffffu) << 37u) |
           (static_cast<uint64_t>(faceIndex & 0xffffu) << 21u) |
           static_cast<uint64_t>(codepoint & 0x1fffffu);
}

[[nodiscard]] const CachedGlyph* cachedGlyph(
    FT_Face face,
    uint32_t faceIndex,
    float size,
    uint32_t codepoint,
    GlyphContent content
)
{
    static std::unordered_map<uint64_t, CachedGlyph> renderedGlyphs;
    static std::unordered_map<uint64_t, CachedGlyph> metricGlyphs;

    const uint32_t pixelSize = fontPixelSize(size);
    const bool render = content == GlyphContent::bitmap;
    auto& cache = render ? renderedGlyphs : metricGlyphs;
    const uint64_t key = glyphCacheKey(pixelSize, faceIndex, codepoint);
    if (const auto cached = cache.find(key); cached != cache.end()) {
        return &cached->second;
    }

    const int loadFlags = render ? FT_LOAD_RENDER : FT_LOAD_DEFAULT;
    if (!setFontSize(face, size) || FT_Load_Char(face, codepoint, loadFlags) != 0) {
        return nullptr;
    }

    const auto* glyph = face->glyph;
    CachedGlyph cached{
        .advance = static_cast<float>(glyph->advance.x >> 6),
        .bitmapLeft = glyph->bitmap_left,
        .bitmapTop = glyph->bitmap_top,
        .alpha = {},
    };

    if (render) {
        const FT_Bitmap& bitmap = glyph->bitmap;
        cached.width = bitmap.width;
        cached.rows = bitmap.rows;
        cached.alpha.reserve(static_cast<size_t>(cached.width) * cached.rows);
        for (uint32_t row = 0; row < cached.rows; ++row) {
            const auto rowOffset = static_cast<ptrdiff_t>(
                bitmap.pitch >= 0 ? row : cached.rows - row - 1
            ) * std::abs(static_cast<ptrdiff_t>(bitmap.pitch));
            const unsigned char* sourceRow = bitmap.buffer + rowOffset;
            for (uint32_t column = 0; column < cached.width; ++column) {
                cached.alpha.push_back(sourceRow[column]);
            }
        }
    }

    const auto [inserted, _] = cache.emplace(key, std::move(cached));
    return &inserted->second;
}

[[nodiscard]] TextVerticalMetrics textVerticalMetrics(Rect bounds, TextStyle style)
{
    static std::unordered_map<uint32_t, std::pair<float, float>> inkBoundsBySize;

    auto& font = fontResources();
    if (font.faces.empty()) {
        const float fallbackTop = bounds.y + (bounds.height - style.size) * 0.5f;
        return {
            .baseline = fallbackTop + style.size,
            .inkTop = fallbackTop,
            .inkBottom = fallbackTop + style.size,
        };
    }

    const uint32_t pixelSize = fontPixelSize(style.size);
    auto cachedBounds = inkBoundsBySize.find(pixelSize);
    if (cachedBounds == inkBoundsBySize.end()) {
        float minY = 0.0f;
        float maxY = style.size;
        bool hasInk = false;
        constexpr std::string_view representativeGlyphs = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
        for (const char rawCharacter : representativeGlyphs) {
            const auto character = static_cast<unsigned char>(rawCharacter);
            auto [face, faceIndex] = font.faceForCodepoint(character);
            if (face == nullptr) {
                continue;
            }
            const CachedGlyph* glyph = cachedGlyph(
                face,
                faceIndex,
                style.size,
                character,
                GlyphContent::bitmap
            );
            if (glyph == nullptr || glyph->rows == 0) {
                continue;
            }

            const float glyphTop = -static_cast<float>(glyph->bitmapTop);
            const float glyphBottom = glyphTop + static_cast<float>(glyph->rows);
            if (!hasInk) {
                minY = glyphTop;
                maxY = glyphBottom;
                hasInk = true;
            } else {
                minY = std::min(minY, glyphTop);
                maxY = std::max(maxY, glyphBottom);
            }
        }

        if (!hasInk) {
            minY = -style.size * 0.78f;
            maxY = style.size * 0.22f;
        }
        cachedBounds = inkBoundsBySize.emplace(pixelSize, std::pair{minY, maxY}).first;
    }

    const auto [minY, maxY] = cachedBounds->second;
    const float inkHeight = maxY - minY;
    const float baseline = bounds.y + (bounds.height - inkHeight) * 0.5f - minY;
    return {
        .baseline = baseline,
        .inkTop = baseline + minY,
        .inkBottom = baseline + maxY,
    };
}

} // namespace

float textWidth(std::string_view value, TextStyle style, size_t endIndex)
{
    auto& font = fontResources();
    if (font.faces.empty()) {
        return 0.0f;
    }

    float width = 0.0f;
    const size_t clippedEnd = std::min(endIndex, value.size());
    for (size_t i = 0; i < clippedEnd;) {
        const Utf8Codepoint codepoint = nextCodepoint(value, i);
        if (codepoint.end > clippedEnd) {
            break;
        }
        i = codepoint.end;

        auto [face, faceIndex] = font.faceForCodepoint(codepoint.value);
        if (face == nullptr) {
            continue;
        }
        const CachedGlyph* glyph = cachedGlyph(
            face,
            faceIndex,
            style.size,
            codepoint.value,
            GlyphContent::metrics
        );
        if (glyph != nullptr) {
            width += glyph->advance;
        }
    }
    return width;
}

size_t textIndexAtOffset(std::string_view value, float offset, TextStyle style)
{
    if (offset <= 0.0f) {
        return 0;
    }

    auto& font = fontResources();
    if (font.faces.empty()) {
        return 0;
    }

    float x = 0.0f;
    for (size_t i = 0; i < value.size();) {
        const Utf8Codepoint codepoint = nextCodepoint(value, i);
        float advance = 0.0f;
        auto [face, faceIndex] = font.faceForCodepoint(codepoint.value);
        const CachedGlyph* glyph = face == nullptr ? nullptr : cachedGlyph(
            face,
            faceIndex,
            style.size,
            codepoint.value,
            GlyphContent::metrics
        );
        if (glyph != nullptr) {
            advance = glyph->advance;
        }
        if (offset < x + advance * 0.5f) {
            return codepoint.start;
        }
        x += advance;
        i = codepoint.end;
    }
    return value.size();
}

float textFieldScrollOffset(std::string_view value, TextStyle style, size_t cursorIndex, float visibleWidth)
{
    const float cursorX = textWidth(value, style, std::min(cursorIndex, value.size()));
    return std::max(cursorX - std::max(visibleWidth - 3.0f, 0.0f), 0.0f);
}

Canvas::Canvas(float width, float height, TextureAtlas& textureAtlas, std::vector<Vertex> reusableVertices)
    : width_(std::max(width, 1.0f)),
      height_(std::max(height, 1.0f)),
      textureAtlas_(textureAtlas),
      vertices_(std::move(reusableVertices))
{
    vertices_.clear();
}

void Canvas::pushClip(Rect rect)
{
    if (!clips_.empty()) {
        const Rect& current = clips_.back();
        const float left = std::max(rect.x, current.x);
        const float top = std::max(rect.y, current.y);
        const float right = std::min(rect.x + rect.width, current.x + current.width);
        const float bottom = std::min(rect.y + rect.height, current.y + current.height);
        rect = {
            left,
            top,
            std::max(right - left, 0.0f),
            std::max(bottom - top, 0.0f),
        };
    }
    clips_.push_back(rect);
}

void Canvas::popClip()
{
    if (!clips_.empty()) {
        clips_.pop_back();
    }
}

void Canvas::box(Rect rect, BoxStyle style)
{
    fillRect(rect, style.fill);
    if (style.borderWidth > 0.0f) {
        strokeRect(rect, style.borderWidth, style.border);
    }
}

void Canvas::bitmap(Rect rect, const Bitmap& bitmap)
{
    const size_t pixelCount = static_cast<size_t>(bitmap.width) * bitmap.height;
    if (bitmap.width == 0 || bitmap.height == 0 || bitmap.pixels.size() < pixelCount) {
        return;
    }
    fillTexturedRect(rect, textureAtlas_.bitmapRegion(bitmap), {});
}

void Canvas::text(Rect bounds, std::string_view value, TextStyle style)
{
    clippedText(bounds, bounds.x, value, style);
}

void Canvas::clippedText(Rect bounds, float startX, std::string_view value, TextStyle style)
{
    if (value.empty()) {
        return;
    }

    auto& font = fontResources();
    if (font.faces.empty()) {
        return;
    }

    const float baseline = textVerticalMetrics(bounds, style).baseline;
    float x = startX;
    const float minX = bounds.x;
    const float maxX = bounds.x + bounds.width;

    for (size_t i = 0; i < value.size();) {
        const Utf8Codepoint codepoint = nextCodepoint(value, i);
        i = codepoint.end;

        auto [face, faceIndex] = font.faceForCodepoint(codepoint.value);
        const CachedGlyph* glyph = face == nullptr ? nullptr : cachedGlyph(
            face,
            faceIndex,
            style.size,
            codepoint.value,
            GlyphContent::bitmap
        );
        if (glyph == nullptr) {
            continue;
        }

        const float advance = glyph->advance;
        if (x >= maxX) {
            break;
        }
        if (x + advance <= minX) {
            x += advance;
            continue;
        }

        if (glyph->width > 0 && glyph->rows > 0) {
            const float glyphX = x + static_cast<float>(glyph->bitmapLeft);
            const float glyphY = baseline - static_cast<float>(glyph->bitmapTop);
            const float glyphRight = glyphX + static_cast<float>(glyph->width);
            const float clippedGlyphX = std::max(glyphX, minX);
            const float clippedGlyphRight = std::min(glyphRight, maxX);
            if (clippedGlyphRight > clippedGlyphX) {
                TextureRegion region = textureAtlas_.alphaMaskRegion(
                    glyphCacheKey(fontPixelSize(style.size), faceIndex, codepoint.value),
                    glyph->width,
                    glyph->rows,
                    glyph->alpha
                );
                const float leftFraction = (clippedGlyphX - glyphX) / static_cast<float>(glyph->width);
                const float rightFraction = (clippedGlyphRight - glyphX) / static_cast<float>(glyph->width);
                const float textureWidth = region.bottomRight.x - region.topLeft.x;
                region.bottomRight.x = region.topLeft.x + textureWidth * rightFraction;
                region.topLeft.x += textureWidth * leftFraction;
                fillTexturedRect(
                    {
                        clippedGlyphX,
                        glyphY,
                        clippedGlyphRight - clippedGlyphX,
                        static_cast<float>(glyph->rows),
                    },
                    region,
                    style.color
                );
            }
        }

        x += advance;
    }
}

void Canvas::textField(
    Rect rect,
    std::string_view value,
    bool focused,
    TextFieldStyle style,
    size_t cursorIndex,
    size_t selectionAnchor,
    std::string_view placeholder
)
{
    box(rect, style.box);

    cursorIndex = std::min(cursorIndex, value.size());
    selectionAnchor = std::min(selectionAnchor, value.size());
    constexpr float horizontalTextInset = 8.0f;
    const Rect textBounds{
        rect.x + horizontalTextInset,
        rect.y,
        rect.width - horizontalTextInset * 2.0f,
        rect.height,
    };
    const float selectionHeight = std::min(rect.height - 4.0f, style.text.size + 2.0f);
    const float selectionY = rect.y + (rect.height - selectionHeight) * 0.5f;
    const float cursorHeight = std::min(rect.height - 6.0f, style.text.size);
    const float cursorY = rect.y + (rect.height - cursorHeight) * 0.5f;
    const bool hasSelection = cursorIndex != selectionAnchor;
    const float scrollOffset = textFieldScrollOffset(value, style.text, cursorIndex, textBounds.width);

    if (hasSelection) {
        const size_t selectionStart = std::min(cursorIndex, selectionAnchor);
        const size_t selectionEnd = std::max(cursorIndex, selectionAnchor);
        const float selectionX = textBounds.x - scrollOffset + textWidth(value, style.text, selectionStart);
        const float selectionRight = textBounds.x - scrollOffset + textWidth(value, style.text, selectionEnd);
        const float clippedSelectionX = std::max(selectionX, textBounds.x);
        const float clippedSelectionRight = std::min(selectionRight, textBounds.x + textBounds.width);
        if (clippedSelectionRight > clippedSelectionX) {
            fillRect({clippedSelectionX, selectionY, clippedSelectionRight - clippedSelectionX, selectionHeight}, style.selection);
        }
    }

    if (value.empty()) {
        text(textBounds, placeholder, style.placeholder);
    } else {
        clippedText(textBounds, textBounds.x - scrollOffset, value, style.text);
    }

    if (focused && !hasSelection) {
        const float cursorX = textBounds.x - scrollOffset + textWidth(value, style.text, cursorIndex) + 2.0f;
        fillRect({cursorX - 1.0f, cursorY, 2.0f, cursorHeight}, style.cursor);
    }
}

std::vector<Vertex> Canvas::takeVertices()
{
    return std::move(vertices_);
}

size_t Canvas::vertexCount() const
{
    return vertices_.size();
}

Vec2 Canvas::toClipSpace(Vec2 point) const
{
    return {
        (point.x / width_) * 2.0f - 1.0f,
        (point.y / height_) * 2.0f - 1.0f,
    };
}

void Canvas::fillRect(Rect rect, Color color)
{
    fillTexturedRect(rect, textureAtlas_.solidRegion(), color);
}

void Canvas::fillTexturedRect(Rect rect, TextureRegion region, Color color)
{
    if (rect.width <= 0.0f || rect.height <= 0.0f) {
        return;
    }
    const Rect original = rect;
    if (!clips_.empty()) {
        const Rect& clip = clips_.back();
        const float left = std::max(rect.x, clip.x);
        const float top = std::max(rect.y, clip.y);
        const float right = std::min(rect.x + rect.width, clip.x + clip.width);
        const float bottom = std::min(rect.y + rect.height, clip.y + clip.height);
        rect = {
            left,
            top,
            std::max(right - left, 0.0f),
            std::max(bottom - top, 0.0f),
        };
    }
    if (rect.width <= 0.0f || rect.height <= 0.0f) {
        return;
    }

    const float leftFraction = (rect.x - original.x) / original.width;
    const float rightFraction = (rect.x + rect.width - original.x) / original.width;
    const float topFraction = (rect.y - original.y) / original.height;
    const float bottomFraction = (rect.y + rect.height - original.y) / original.height;
    const float textureWidth = region.bottomRight.x - region.topLeft.x;
    const float textureHeight = region.bottomRight.y - region.topLeft.y;
    const Vec2 textureTopLeft{
        region.topLeft.x + textureWidth * leftFraction,
        region.topLeft.y + textureHeight * topFraction,
    };
    const Vec2 textureTopRight{
        region.topLeft.x + textureWidth * rightFraction,
        textureTopLeft.y,
    };
    const Vec2 textureBottomRight{
        textureTopRight.x,
        region.topLeft.y + textureHeight * bottomFraction,
    };
    const Vec2 textureBottomLeft{
        textureTopLeft.x,
        textureBottomRight.y,
    };

    const auto topLeft = toClipSpace({rect.x, rect.y});
    const auto topRight = toClipSpace({rect.x + rect.width, rect.y});
    const auto bottomRight = toClipSpace({rect.x + rect.width, rect.y + rect.height});
    const auto bottomLeft = toClipSpace({rect.x, rect.y + rect.height});

    vertices_.insert(
        vertices_.end(),
        {
            {topLeft, color, textureTopLeft},
            {bottomLeft, color, textureBottomLeft},
            {bottomRight, color, textureBottomRight},
            {topLeft, color, textureTopLeft},
            {bottomRight, color, textureBottomRight},
            {topRight, color, textureTopRight},
        }
    );
}

void Canvas::strokeRect(Rect rect, float thickness, Color color)
{
    fillRect({rect.x, rect.y, rect.width, thickness}, color);
    fillRect({rect.x, rect.y + rect.height - thickness, rect.width, thickness}, color);
    fillRect({rect.x, rect.y, thickness, rect.height}, color);
    fillRect({rect.x + rect.width - thickness, rect.y, thickness, rect.height}, color);
}

} // namespace bifrost::ui
