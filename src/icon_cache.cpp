#include "bifrost/icon_cache.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace bifrost::icon_cache {
namespace {

constexpr std::array<char, 8> cacheMagic = {'B', 'I', 'F', 'I', 'C', 'O', 'N', '\0'};
constexpr uint32_t cacheVersion = 1;
constexpr uint64_t fnvOffsetBasis = 14'695'981'039'346'656'037ULL;
constexpr uint64_t fnvPrime = 1'099'511'628'211ULL;

struct CacheHeader {
    std::array<char, 8> magic{};
    uint32_t version = 0;
    uint32_t requestedSize = 0;
    uint32_t bitmapWidth = 0;
    uint32_t bitmapHeight = 0;
    uint64_t sourceSize = 0;
    int64_t sourceModifiedAt = 0;
    uint64_t sourcePathHash = 0;
};

static_assert(sizeof(CacheHeader) == 48);

struct SourceState {
    uint64_t size = 0;
    int64_t modifiedAt = 0;
    uint64_t pathHash = 0;
};

uint64_t hashString(std::string_view value)
{
    uint64_t hash = fnvOffsetBasis;
    for (const char character : value) {
        hash ^= static_cast<unsigned char>(character);
        hash *= fnvPrime;
    }
    return hash;
}

std::optional<std::filesystem::path> cacheDirectory()
{
    if (const char* cacheHome = std::getenv("XDG_CACHE_HOME"); cacheHome != nullptr && *cacheHome != '\0') {
        return std::filesystem::path(cacheHome) / "bifrost/icons";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        return std::filesystem::path(home) / ".cache/bifrost/icons";
    }
    return std::nullopt;
}

std::optional<SourceState> sourceState(const std::filesystem::path& sourcePath)
{
    std::error_code error;
    const uintmax_t size = std::filesystem::file_size(sourcePath, error);
    if (error || size > std::numeric_limits<uint64_t>::max()) {
        return std::nullopt;
    }

    const std::filesystem::file_time_type modifiedAt = std::filesystem::last_write_time(sourcePath, error);
    if (error) {
        return std::nullopt;
    }

    return SourceState{
        .size = static_cast<uint64_t>(size),
        .modifiedAt = static_cast<int64_t>(modifiedAt.time_since_epoch().count()),
        .pathHash = hashString(sourcePath.native()),
    };
}

std::string hashText(uint64_t hash)
{
    std::array<char, 16> text{};
    const auto [end, error] = std::to_chars(text.data(), text.data() + text.size(), hash, 16);
    if (error != std::errc{}) {
        return {};
    }
    return std::string(text.data(), end);
}

std::optional<std::filesystem::path> cachePath(
    uint32_t requestedSize,
    const SourceState& state
)
{
    const std::optional<std::filesystem::path> directory = cacheDirectory();
    if (!directory) {
        return std::nullopt;
    }

    std::string filename = hashText(state.pathHash);
    if (filename.empty()) {
        return std::nullopt;
    }
    filename += '-';
    filename += std::to_string(requestedSize);
    filename += ".rgba";
    return *directory / filename;
}

uint8_t normalizedByte(float value)
{
    return static_cast<uint8_t>(std::round(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

bool headerMatches(
    const CacheHeader& header,
    const SourceState& state,
    uint32_t requestedSize,
    uintmax_t fileSize
)
{
    if (header.magic != cacheMagic || header.version != cacheVersion ||
        header.requestedSize != requestedSize || header.sourceSize != state.size ||
        header.sourceModifiedAt != state.modifiedAt || header.sourcePathHash != state.pathHash ||
        header.bitmapWidth == 0 || header.bitmapHeight == 0 ||
        header.bitmapWidth > requestedSize || header.bitmapHeight > requestedSize) {
        return false;
    }

    const uint64_t pixelCount = static_cast<uint64_t>(header.bitmapWidth) * header.bitmapHeight;
    if (pixelCount > (std::numeric_limits<uint64_t>::max() - sizeof(CacheHeader)) / 4) {
        return false;
    }
    const uint64_t expectedSize = sizeof(CacheHeader) + pixelCount * 4;
    return expectedSize == fileSize;
}

} // namespace

std::optional<ui::Bitmap> load(const std::filesystem::path& sourcePath, uint32_t requestedSize)
{
    const std::optional<SourceState> state = sourceState(sourcePath);
    if (!state || requestedSize == 0) {
        return std::nullopt;
    }
    const std::optional<std::filesystem::path> path = cachePath(requestedSize, *state);
    if (!path) {
        return std::nullopt;
    }

    std::error_code error;
    const uintmax_t fileSize = std::filesystem::file_size(*path, error);
    if (error || fileSize < sizeof(CacheHeader)) {
        return std::nullopt;
    }

    std::ifstream file(*path, std::ios::binary);
    CacheHeader header;
    if (!file.read(reinterpret_cast<char*>(&header), sizeof(header)) ||
        !headerMatches(header, *state, requestedSize, fileSize)) {
        return std::nullopt;
    }

    const size_t pixelCount = static_cast<size_t>(header.bitmapWidth) * header.bitmapHeight;
    std::vector<uint8_t> bytes(pixelCount * 4);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        return std::nullopt;
    }

    ui::Bitmap bitmap{
        .width = header.bitmapWidth,
        .height = header.bitmapHeight,
        .pixels = {},
    };
    bitmap.pixels.reserve(pixelCount);
    for (size_t offset = 0; offset < bytes.size(); offset += 4) {
        bitmap.pixels.push_back({
            .r = static_cast<float>(bytes[offset]) / 255.0f,
            .g = static_cast<float>(bytes[offset + 1]) / 255.0f,
            .b = static_cast<float>(bytes[offset + 2]) / 255.0f,
            .a = static_cast<float>(bytes[offset + 3]) / 255.0f,
        });
    }
    return bitmap;
}

void store(
    const std::filesystem::path& sourcePath,
    uint32_t requestedSize,
    const ui::Bitmap& bitmap
)
{
    const size_t pixelCount = static_cast<size_t>(bitmap.width) * bitmap.height;
    if (requestedSize == 0 || bitmap.width == 0 || bitmap.height == 0 ||
        bitmap.width > requestedSize || bitmap.height > requestedSize || bitmap.pixels.size() < pixelCount) {
        return;
    }

    const std::optional<SourceState> state = sourceState(sourcePath);
    if (!state) {
        return;
    }
    const std::optional<std::filesystem::path> path = cachePath(requestedSize, *state);
    if (!path) {
        return;
    }

    std::error_code error;
    std::filesystem::create_directories(path->parent_path(), error);
    if (error) {
        return;
    }

    CacheHeader header{
        .magic = cacheMagic,
        .version = cacheVersion,
        .requestedSize = requestedSize,
        .bitmapWidth = bitmap.width,
        .bitmapHeight = bitmap.height,
        .sourceSize = state->size,
        .sourceModifiedAt = state->modifiedAt,
        .sourcePathHash = state->pathHash,
    };
    std::vector<uint8_t> bytes(pixelCount * 4);
    for (size_t pixelIndex = 0; pixelIndex < pixelCount; ++pixelIndex) {
        const ui::Color color = bitmap.pixels[pixelIndex];
        const size_t offset = pixelIndex * 4;
        bytes[offset] = normalizedByte(color.r);
        bytes[offset + 1] = normalizedByte(color.g);
        bytes[offset + 2] = normalizedByte(color.b);
        bytes[offset + 3] = normalizedByte(color.a);
    }

    std::filesystem::path temporaryPath = *path;
    temporaryPath += ".tmp";
    std::ofstream file(temporaryPath, std::ios::binary | std::ios::trunc);
    if (!file.write(reinterpret_cast<const char*>(&header), sizeof(header)) ||
        !file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        return;
    }
    file.close();
    if (!file) {
        return;
    }

    std::filesystem::rename(temporaryPath, *path, error);
}

} // namespace bifrost::icon_cache
