#include "bifrost/app.hpp"

#include "bifrost/config.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cctype>
#include <cstddef>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <poll.h>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <unordered_map>
#include <unistd.h>

#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <linux/input-event-codes.h>
#include <librsvg/rsvg.h>
#include <wayland-client-protocol.h>

namespace bifrost {
namespace {

const std::chrono::milliseconds backgroundTintFadeDuration = config().animation.background_tint_duration;
const std::chrono::milliseconds closeFadeOutDuration = config().animation.close_duration;
const std::chrono::milliseconds mainMenuFadeDuration = config().animation.open_fade_duration;
const std::chrono::milliseconds mainMenuSlideDuration = config().animation.open_slide_duration;
const std::chrono::milliseconds listPopulationDuration = config().animation.list_duration;
const std::chrono::milliseconds listScrollDuration = config().animation.scroll_duration;
const std::chrono::milliseconds selectionHighlightSlideDuration = config().animation.selection_duration;
const std::chrono::milliseconds multiLaunchModeSlideDuration = config().animation.multi_launch_duration;
const float listEdgeFadeDistance = config().layout.list_edge_fade_distance;
const float mainMenuAnimationOffsetPixels = config().animation.open_offset_px;
const std::chrono::milliseconds animationFrameTimeout = config().animation.frame_timeout;

const ui::Color panelFill = config().colours.panel_fill;
const ui::Color panelBorder = config().colours.panel_border;
const ui::Color textFieldFill = config().colours.text_field_fill;
const ui::Color transparent = ui::Color{panelFill.r, panelFill.g, panelFill.b, 0.0f};
const ui::TextStyle textFieldPlaceholderStyle{.color = config().colours.placeholder, .size = config().text.text_field_size};
const ui::TextStyle textFieldText{.color = config().colours.text, .size = config().text.text_field_size};
const float panelPadding = config().layout.panel_padding;
const float textFieldHeight = config().layout.text_field_height;
const float textFieldHorizontalTextInset = config().layout.text_field_horizontal_inset;
const size_t maxVisibleDesktopEntries = config().layout.max_visible_entries;
const float listTopGap = config().layout.list_top_gap;
const float desktopIconSize = config().layout.desktop_icon_size;
const float desktopIconTextGap = config().layout.desktop_icon_text_gap;
const float desktopPinIconSize = config().layout.pin_icon_size;
const float desktopPinTextGap = config().layout.pin_icon_text_gap;
const ui::TextStyle desktopEntryText{.color = config().colours.text, .size = config().text.entry_size};
const ui::Color desktopEntryMatchHighlight = config().colours.match_highlight;
const float multiLaunchMarkerSize = config().layout.multi_launch_marker_size;
const float multiLaunchMarkerTextGap = config().layout.multi_launch_marker_text_gap;
const float multiLaunchMarkerSlideOffset = config().layout.multi_launch_marker_slide_offset;
const ui::Color multiLaunchMarkerBorder = config().colours.multi_launch_border;
const ui::Color multiLaunchMarkerFill = config().colours.multi_launch_fill;
constexpr double desktopEntryRankingHalfLifeSeconds = 14.0 * 24.0 * 60.0 * 60.0;
constexpr double desktopEntryRankingEpsilon = 0.0001;
constexpr std::string_view pinIconSvg =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="#d3c6aa" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M12 17v5"/><path d="M9 10.76a2 2 0 0 1-1.11 1.79l-1.78.9A2 2 0 0 0 5 15.24V16a1 1 0 0 0 1 1h12a1 1 0 0 0 1-1v-.76a2 2 0 0 0-1.11-1.79l-1.78-.9A2 2 0 0 1 15 10.76V7a1 1 0 0 1 1-1 2 2 0 0 0 0-4H8a2 2 0 0 0 0 4 1 1 0 0 1 1 1z"/></svg>)";

struct CairoDeleter {
    void operator()(cairo_t* cairo) const
    {
        if (cairo != nullptr) {
            cairo_destroy(cairo);
        }
    }
};

struct CairoSurfaceDeleter {
    void operator()(cairo_surface_t* surface) const
    {
        if (surface != nullptr) {
            cairo_surface_destroy(surface);
        }
    }
};

struct GObjectDeleter {
    void operator()(gpointer object) const
    {
        if (object != nullptr) {
            g_object_unref(object);
        }
    }
};

struct WlRegionDeleter {
    void operator()(wl_region* region) const
    {
        if (region != nullptr) {
            wl_region_destroy(region);
        }
    }
};

using CairoPtr = std::unique_ptr<cairo_t, CairoDeleter>;
using CairoSurfacePtr = std::unique_ptr<cairo_surface_t, CairoSurfaceDeleter>;
using GdkPixbufPtr = std::unique_ptr<GdkPixbuf, GObjectDeleter>;
using RsvgHandlePtr = std::unique_ptr<RsvgHandle, GObjectDeleter>;
using WlRegionPtr = std::unique_ptr<wl_region, WlRegionDeleter>;

class MappedMemory {
public:
    MappedMemory(void* data, size_t size)
        : data_(data),
          size_(size)
    {
    }

    MappedMemory(const MappedMemory&) = delete;
    MappedMemory& operator=(const MappedMemory&) = delete;

    ~MappedMemory()
    {
        if (valid()) {
            munmap(data_, size_);
        }
    }

    [[nodiscard]] bool valid() const
    {
        return data_ != MAP_FAILED;
    }

    [[nodiscard]] const char* data() const
    {
        return static_cast<const char*>(data_);
    }

private:
    void* data_ = MAP_FAILED;
    size_t size_ = 0;
};

void clearGError(GError*& error)
{
    if (error != nullptr) {
        g_error_free(error);
        error = nullptr;
    }
}

std::string trim(std::string_view value)
{
    size_t start = 0;
    while (start < value.size() && std::isspace(static_cast<unsigned char>(value[start])) != 0) {
        ++start;
    }

    size_t end = value.size();
    while (end > start && std::isspace(static_cast<unsigned char>(value[end - 1])) != 0) {
        --end;
    }

    return std::string(value.substr(start, end - start));
}

std::string lowercase(std::string_view value)
{
    std::string lowered;
    lowered.reserve(value.size());
    for (const char character : value) {
        lowered.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
    }
    return lowered;
}

ui::Color colorWithOpacity(ui::Color color, float opacity)
{
    color.r *= opacity;
    color.g *= opacity;
    color.b *= opacity;
    color.a *= opacity;
    return color;
}

ui::Color premultipliedColor(ui::Color color)
{
    color.r *= color.a;
    color.g *= color.a;
    color.b *= color.a;
    return color;
}

float linearToSrgb(float channel)
{
    channel = std::clamp(channel, 0.0f, 1.0f);
    if (channel <= 0.0031308f) {
        return channel * 12.92f;
    }
    return 1.055f * std::pow(channel, 1.0f / 2.4f) - 0.055f;
}

float animationProgress(std::chrono::steady_clock::time_point start, std::chrono::milliseconds duration)
{
    if (!config().animation.enabled || duration <= std::chrono::milliseconds{0}) {
        return 1.0f;
    }

    const auto elapsed = std::chrono::steady_clock::now() - start;
    const auto elapsedSeconds = std::chrono::duration<float>(elapsed).count();
    const auto durationSeconds = std::chrono::duration<float>(duration).count();
    return std::clamp(elapsedSeconds / durationSeconds, 0.0f, 1.0f);
}

float smoothAnimationProgress(std::chrono::steady_clock::time_point start, std::chrono::milliseconds duration)
{
    const float progress = animationProgress(start, duration);
    return progress * progress * (3.0f - 2.0f * progress);
}

bool animationActive(std::chrono::steady_clock::time_point start, std::chrono::milliseconds duration)
{
    return config().animation.enabled && duration > std::chrono::milliseconds{0} &&
           std::chrono::steady_clock::now() - start < duration + animationFrameTimeout;
}

std::string searchAcronymImpl(std::string_view value)
{
    std::string acronym;
    bool tokenStart = true;
    bool previousWasLowercase = false;

    for (size_t i = 0; i < value.size(); ++i) {
        const auto unsignedCharacter = static_cast<unsigned char>(value[i]);
        if (std::isalnum(unsignedCharacter) == 0) {
            tokenStart = true;
            previousWasLowercase = false;
            continue;
        }

        const bool uppercase = std::isupper(unsignedCharacter) != 0;
        const bool lowercaseCharacter = std::islower(unsignedCharacter) != 0;
        if (tokenStart || (uppercase && previousWasLowercase)) {
            acronym.push_back(static_cast<char>(std::tolower(unsignedCharacter)));
        }

        tokenStart = false;
        previousWasLowercase = lowercaseCharacter;
    }

    return acronym;
}

std::vector<size_t> searchAcronymSourceIndices(std::string_view value)
{
    std::vector<size_t> sourceIndices;
    sourceIndices.reserve(value.size());
    bool tokenStart = true;
    bool previousWasLowercase = false;

    for (size_t i = 0; i < value.size(); ++i) {
        const auto unsignedCharacter = static_cast<unsigned char>(value[i]);
        if (std::isalnum(unsignedCharacter) == 0) {
            tokenStart = true;
            previousWasLowercase = false;
            continue;
        }

        const bool uppercase = std::isupper(unsignedCharacter) != 0;
        const bool lowercaseCharacter = std::islower(unsignedCharacter) != 0;
        if (tokenStart || (uppercase && previousWasLowercase)) {
            sourceIndices.push_back(i);
        }

        tokenStart = false;
        previousWasLowercase = lowercaseCharacter;
    }

    return sourceIndices;
}

bool desktopEntryMatchesQuery(const DesktopEntry& entry, std::string_view query)
{
    return entry.searchText.find(query) != std::string::npos ||
        entry.searchAcronym.find(query) != std::string::npos;
}

bool desktopEntryNameMatchesQuery(const DesktopEntry& entry, std::string_view query)
{
    return entry.searchNameText.find(query) != std::string::npos ||
        entry.searchNameAcronym.find(query) != std::string::npos;
}

int desktopEntryMatchRank(const DesktopEntry& entry, std::string_view query)
{
    if (desktopEntryNameMatchesQuery(entry, query)) {
        return 0;
    }
    if (desktopEntryMatchesQuery(entry, query)) {
        return 1;
    }
    return 2;
}

int64_t currentUnixTimestamp()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()
    ).count();
}

double desktopEntryRankingScore(const DesktopEntry& entry, int64_t now)
{
    if (entry.rankingScore <= 0.0 || entry.rankingUpdatedAt <= 0) {
        return 0.0;
    }

    const double ageSeconds = static_cast<double>(std::max<int64_t>(now - entry.rankingUpdatedAt, 0));
    return entry.rankingScore * std::pow(0.5, ageSeconds / desktopEntryRankingHalfLifeSeconds);
}

bool desktopEntryOrderLessAt(const DesktopEntry* left, const DesktopEntry* right, int64_t now)
{
    if (left->pinned != right->pinned) {
        return left->pinned;
    }
    if (left->pinned && left->pinOrder != right->pinOrder) {
        return left->pinOrder < right->pinOrder;
    }

    const double leftScore = desktopEntryRankingScore(*left, now);
    const double rightScore = desktopEntryRankingScore(*right, now);
    if (std::abs(leftScore - rightScore) > desktopEntryRankingEpsilon) {
        return leftScore > rightScore;
    }

    return left->name < right->name;
}

template <typename Entry>
void sortDesktopEntryPointers(std::vector<Entry*>& entries, std::string_view query)
{
    const int64_t now = currentUnixTimestamp();
    if (query.empty()) {
        std::ranges::stable_sort(entries, [now](const DesktopEntry* left, const DesktopEntry* right) {
            return desktopEntryOrderLessAt(left, right, now);
        });
        return;
    }

    std::ranges::stable_sort(entries, [query, now](const DesktopEntry* left, const DesktopEntry* right) {
        const int leftRank = desktopEntryMatchRank(*left, query);
        const int rightRank = desktopEntryMatchRank(*right, query);
        if (leftRank != rightRank) {
            return leftRank < rightRank;
        }
        return desktopEntryOrderLessAt(left, right, now);
    });
}

template <typename Entry>
std::vector<Entry*> matchingDesktopEntryPointers(std::span<Entry> desktopEntries, std::string_view query)
{
    std::vector<Entry*> entries;
    entries.reserve(desktopEntries.size());
    for (Entry& entry : desktopEntries) {
        if (query.empty() || desktopEntryMatchesQuery(entry, query)) {
            entries.push_back(&entry);
        }
    }

    sortDesktopEntryPointers(entries, query);
    return entries;
}

bool parseBool(std::string_view value)
{
    const std::string normalized = lowercase(trim(value));
    return normalized == "true" || normalized == "1";
}

void drawHighlightedText(
    ui::Canvas& canvas,
    ui::Rect bounds,
    std::string_view value,
    std::string_view lowercaseValue,
    std::string_view lowercaseQuery,
    ui::TextStyle style
)
{
    if (!lowercaseQuery.empty()) {
        const float highlightHeight = std::min(bounds.height - 8.0f, style.size + 6.0f);
        const float highlightY = bounds.y + (bounds.height - highlightHeight) * 0.5f;
        bool highlightedSubstring = false;
        size_t matchStart = lowercaseValue.find(lowercaseQuery);
        while (matchStart != std::string_view::npos) {
            highlightedSubstring = true;
            const size_t matchEnd = matchStart + lowercaseQuery.size();
            const float highlightX = bounds.x + ui::textWidth(value, style, matchStart);
            const float highlightRight = bounds.x + ui::textWidth(value, style, matchEnd);
            const float clippedHighlightX = std::max(highlightX, bounds.x);
            const float clippedHighlightRight = std::min(highlightRight, bounds.x + bounds.width);
            if (clippedHighlightRight > clippedHighlightX) {
                canvas.box(
                    {clippedHighlightX, highlightY, clippedHighlightRight - clippedHighlightX, highlightHeight},
                    {.fill = desktopEntryMatchHighlight, .borderWidth = 0.0f}
                );
            }

            matchStart = lowercaseValue.find(lowercaseQuery, matchEnd);
        }

        if (!highlightedSubstring) {
            const std::string visibleAcronym = desktop::searchAcronym(value);
            const size_t acronymMatchStart = visibleAcronym.find(lowercaseQuery);
            if (acronymMatchStart != std::string::npos) {
                const std::vector<size_t> sourceIndices = searchAcronymSourceIndices(value);
                const size_t acronymMatchEnd = std::min(acronymMatchStart + lowercaseQuery.size(), sourceIndices.size());
                for (size_t i = acronymMatchStart; i < acronymMatchEnd; ++i) {
                    const size_t sourceIndex = sourceIndices[i];
                    const float highlightX = bounds.x + ui::textWidth(value, style, sourceIndex);
                    const float highlightRight = bounds.x + ui::textWidth(value, style, sourceIndex + 1);
                    const float clippedHighlightX = std::max(highlightX, bounds.x);
                    const float clippedHighlightRight = std::min(highlightRight, bounds.x + bounds.width);
                    if (clippedHighlightRight > clippedHighlightX) {
                        canvas.box(
                            {clippedHighlightX, highlightY, clippedHighlightRight - clippedHighlightX, highlightHeight},
                            {.fill = desktopEntryMatchHighlight, .borderWidth = 0.0f}
                        );
                    }
                }
            }
        }
    }

    canvas.text(bounds, value, style);
}

ui::ListStyle desktopListStyle()
{
    return {
        .container = {.fill = transparent, .borderWidth = 0.0f},
        .item = {.fill = transparent, .borderWidth = 0.0f},
        .selectedFill = config().colours.selected_fill,
        .padding = config().layout.list_padding,
        .itemHeight = config().layout.list_item_height,
        .itemGap = config().layout.list_item_gap,
    };
}

std::vector<std::filesystem::path> xdgDataDirs()
{
    std::vector<std::filesystem::path> dirs;
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        dirs.emplace_back(std::filesystem::path(home) / ".local/share");
    }

    if (const char* dataDirs = std::getenv("XDG_DATA_DIRS"); dataDirs != nullptr && *dataDirs != '\0') {
        std::string_view rawDirs(dataDirs);
        size_t start = 0;
        while (start <= rawDirs.size()) {
            const size_t separator = rawDirs.find(':', start);
            const std::string_view dir = rawDirs.substr(
                start,
                separator == std::string_view::npos ? std::string_view::npos : separator - start
            );
            if (!dir.empty()) {
                dirs.emplace_back(dir);
            }
            if (separator == std::string_view::npos) {
                break;
            }
            start = separator + 1;
        }
    } else {
        dirs.emplace_back("/usr/local/share");
        dirs.emplace_back("/usr/share");
    }

    return dirs;
}

std::vector<std::filesystem::path> resolveIconPaths(std::string_view iconName)
{
    if (iconName.empty()) {
        return {};
    }

    const std::filesystem::path iconPath(iconName);
    std::error_code error;
    if (iconPath.is_absolute() && std::filesystem::is_regular_file(iconPath, error)) {
        return {iconPath};
    }

    std::vector<std::string> filenames;
    if (iconPath.parent_path().empty()) {
        filenames = {
            std::string(iconName) + ".png",
            std::string(iconName) + ".svg",
            std::string(iconName) + ".xpm",
            std::string(iconName),
        };
    } else {
        filenames = {std::string(iconName)};
    }

    std::vector<std::filesystem::path> searchRoots;
    for (const auto& dataDir : xdgDataDirs()) {
        searchRoots.emplace_back(dataDir / "icons");
        searchRoots.emplace_back(dataDir / "pixmaps");
    }

    std::vector<std::filesystem::path> paths;
    const auto addPath = [&](const std::filesystem::path& path) {
        if (std::ranges::find(paths, path) == paths.end()) {
            paths.push_back(path);
        }
    };

    for (const auto& root : searchRoots) {
        if (!std::filesystem::is_directory(root, error)) {
            continue;
        }

        for (const auto& filename : filenames) {
            const std::filesystem::path direct = root / filename;
            if (std::filesystem::is_regular_file(direct, error)) {
                addPath(direct);
            }
        }

        for (std::filesystem::recursive_directory_iterator it(
                 root,
                 std::filesystem::directory_options::skip_permission_denied,
                 error
             ),
             end;
             !error && it != end;
             it.increment(error)) {
            if (!it->is_regular_file(error)) {
                continue;
            }
            for (const auto& filename : filenames) {
                if (it->path().filename() == filename) {
                    addPath(it->path());
                }
            }
        }
    }

    return paths;
}

std::filesystem::path stateDirectory()
{
    if (const char* stateHome = std::getenv("XDG_STATE_HOME"); stateHome != nullptr && *stateHome != '\0') {
        return std::filesystem::path(stateHome) / "bifrost";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        return std::filesystem::path(home) / ".local/state/bifrost";
    }
    return std::filesystem::path(".bifrost-state");
}

std::filesystem::path pinnedDesktopEntriesPath()
{
    return stateDirectory() / "pinned-apps";
}

std::filesystem::path desktopEntryRankingsPath()
{
    return stateDirectory() / "app-rankings";
}

ui::Bitmap pixbufToBitmap(GdkPixbuf* pixbuf)
{
    if (pixbuf == nullptr) {
        return {};
    }

    const int width = gdk_pixbuf_get_width(pixbuf);
    const int height = gdk_pixbuf_get_height(pixbuf);
    const int channels = gdk_pixbuf_get_n_channels(pixbuf);
    const int rowStride = gdk_pixbuf_get_rowstride(pixbuf);
    const bool hasAlpha = gdk_pixbuf_get_has_alpha(pixbuf) != 0;
    const auto* pixels = gdk_pixbuf_get_pixels(pixbuf);

    ui::Bitmap bitmap{
        .width = static_cast<uint32_t>(std::max(width, 0)),
        .height = static_cast<uint32_t>(std::max(height, 0)),
    };
    bitmap.pixels.reserve(static_cast<size_t>(bitmap.width) * bitmap.height);
    for (uint32_t y = 0; y < bitmap.height; ++y) {
        const guchar* row = pixels + static_cast<size_t>(y) * static_cast<size_t>(rowStride);
        for (uint32_t x = 0; x < bitmap.width; ++x) {
            const guchar* pixel = row + static_cast<size_t>(x) * static_cast<size_t>(channels);
            const float alpha = hasAlpha ? static_cast<float>(pixel[3]) / 255.0f : 1.0f;
            bitmap.pixels.push_back(ui::Color::srgb(pixel[0], pixel[1], pixel[2], alpha));
        }
    }

    return bitmap;
}

ui::Bitmap cairoSurfaceToBitmap(cairo_surface_t* surface)
{
    if (surface == nullptr || cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        return {};
    }

    cairo_surface_flush(surface);
    const int width = cairo_image_surface_get_width(surface);
    const int height = cairo_image_surface_get_height(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    const unsigned char* data = cairo_image_surface_get_data(surface);
    if (width <= 0 || height <= 0 || data == nullptr) {
        return {};
    }

    ui::Bitmap bitmap{
        .width = static_cast<uint32_t>(width),
        .height = static_cast<uint32_t>(height),
    };
    bitmap.pixels.reserve(static_cast<size_t>(bitmap.width) * bitmap.height);

    for (uint32_t y = 0; y < bitmap.height; ++y) {
        const unsigned char* row = data + static_cast<size_t>(y) * static_cast<size_t>(stride);
        for (uint32_t x = 0; x < bitmap.width; ++x) {
            const unsigned char* pixel = row + static_cast<size_t>(x) * 4;
            const float alpha = static_cast<float>(pixel[3]) / 255.0f;
            const float red = alpha > 0.0f ? static_cast<float>(pixel[2]) / 255.0f / alpha : 0.0f;
            const float green = alpha > 0.0f ? static_cast<float>(pixel[1]) / 255.0f / alpha : 0.0f;
            const float blue = alpha > 0.0f ? static_cast<float>(pixel[0]) / 255.0f / alpha : 0.0f;
            bitmap.pixels.push_back(ui::Color::srgb(
                static_cast<uint8_t>(std::clamp(red, 0.0f, 1.0f) * 255.0f),
                static_cast<uint8_t>(std::clamp(green, 0.0f, 1.0f) * 255.0f),
                static_cast<uint8_t>(std::clamp(blue, 0.0f, 1.0f) * 255.0f),
                alpha
            ));
        }
    }

    return bitmap;
}

void appendRoundedRectangle(cairo_t* cairo, double x, double y, double width, double height, double radius)
{
    cairo_new_sub_path(cairo);
    cairo_arc(cairo, x + width - radius, y + radius, radius, -std::numbers::pi / 2.0, 0.0);
    cairo_arc(cairo, x + width - radius, y + height - radius, radius, 0.0, std::numbers::pi / 2.0);
    cairo_arc(cairo, x + radius, y + height - radius, radius, std::numbers::pi / 2.0, std::numbers::pi);
    cairo_arc(cairo, x + radius, y + radius, radius, std::numbers::pi, std::numbers::pi * 1.5);
    cairo_close_path(cairo);
}

ui::Bitmap drawDefaultDesktopIconBitmap()
{
    CairoSurfacePtr surface(cairo_image_surface_create(
        CAIRO_FORMAT_ARGB32,
        static_cast<int>(desktopIconSize),
        static_cast<int>(desktopIconSize)
    ));
    CairoPtr cairo(cairo_create(surface.get()));
    cairo_set_operator(cairo.get(), CAIRO_OPERATOR_CLEAR);
    cairo_paint(cairo.get());
    cairo_set_operator(cairo.get(), CAIRO_OPERATOR_OVER);

    constexpr double sourceSize = 24.0;
    const double scale = static_cast<double>(desktopIconSize) / sourceSize;
    cairo_scale(cairo.get(), scale, scale);
    const ui::Color iconColor = config().colours.icon;
    cairo_set_source_rgba(
        cairo.get(),
        linearToSrgb(iconColor.r),
        linearToSrgb(iconColor.g),
        linearToSrgb(iconColor.b),
        iconColor.a
    );
    cairo_set_line_width(cairo.get(), 2.0);
    cairo_set_line_cap(cairo.get(), CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cairo.get(), CAIRO_LINE_JOIN_ROUND);

    appendRoundedRectangle(cairo.get(), 3.0, 3.0, 18.0, 18.0, 2.0);
    cairo_stroke(cairo.get());

    cairo_arc(cairo.get(), 9.0, 9.0, 2.0, 0.0, std::numbers::pi * 2.0);
    cairo_stroke(cairo.get());

    cairo_move_to(cairo.get(), 21.0, 15.0);
    cairo_line_to(cairo.get(), 17.914, 11.914);
    cairo_curve_to(cairo.get(), 17.133, 11.133, 15.867, 11.133, 15.086, 11.914);
    cairo_line_to(cairo.get(), 6.0, 21.0);
    cairo_stroke(cairo.get());

    cairo.reset();
    return cairoSurfaceToBitmap(surface.get());
}

ui::Bitmap loadSvgBitmap(const std::filesystem::path& path)
{
    GError* error = nullptr;
    RsvgHandlePtr handle(rsvg_handle_new_from_file(path.c_str(), &error));
    if (handle == nullptr) {
        clearGError(error);
        return {};
    }

    CairoSurfacePtr surface(cairo_image_surface_create(
        CAIRO_FORMAT_ARGB32,
        static_cast<int>(desktopIconSize),
        static_cast<int>(desktopIconSize)
    ));
    CairoPtr cairo(cairo_create(surface.get()));
    cairo_set_operator(cairo.get(), CAIRO_OPERATOR_CLEAR);
    cairo_paint(cairo.get());
    cairo_set_operator(cairo.get(), CAIRO_OPERATOR_OVER);

    const RsvgRectangle viewport{
        .x = 0.0,
        .y = 0.0,
        .width = static_cast<double>(desktopIconSize),
        .height = static_cast<double>(desktopIconSize),
    };
    const gboolean rendered = rsvg_handle_render_document(handle.get(), cairo.get(), &viewport, &error);
    cairo.reset();

    if (rendered == FALSE) {
        clearGError(error);
        return {};
    }

    clearGError(error);
    return cairoSurfaceToBitmap(surface.get());
}

ui::Bitmap loadPixbufBitmap(const std::filesystem::path& path)
{
    GError* error = nullptr;
    GdkPixbufPtr pixbuf(gdk_pixbuf_new_from_file_at_scale(
        path.c_str(),
        static_cast<int>(desktopIconSize),
        static_cast<int>(desktopIconSize),
        TRUE,
        &error
    ));
    if (pixbuf == nullptr) {
        clearGError(error);
        return {};
    }

    clearGError(error);
    return pixbufToBitmap(pixbuf.get());
}

std::vector<float> renderSvgAlphaMask(std::string_view svg, uint32_t size)
{
    GError* error = nullptr;
    RsvgHandlePtr handle(rsvg_handle_new_from_data(
        reinterpret_cast<const guint8*>(svg.data()),
        svg.size(),
        &error
    ));
    if (handle == nullptr) {
        clearGError(error);
        return {};
    }

    CairoSurfacePtr surface(cairo_image_surface_create(
        CAIRO_FORMAT_ARGB32,
        static_cast<int>(size),
        static_cast<int>(size)
    ));
    CairoPtr cairo(cairo_create(surface.get()));
    cairo_set_operator(cairo.get(), CAIRO_OPERATOR_CLEAR);
    cairo_paint(cairo.get());
    cairo_set_operator(cairo.get(), CAIRO_OPERATOR_OVER);

    const RsvgRectangle viewport{
        .x = 0.0,
        .y = 0.0,
        .width = static_cast<double>(size),
        .height = static_cast<double>(size),
    };
    const gboolean rendered = rsvg_handle_render_document(handle.get(), cairo.get(), &viewport, &error);
    cairo.reset();

    if (rendered == FALSE) {
        clearGError(error);
        return {};
    }

    clearGError(error);
    cairo_surface_flush(surface.get());
    const int stride = cairo_image_surface_get_stride(surface.get());
    const unsigned char* data = cairo_image_surface_get_data(surface.get());
    std::vector<float> alphaMask(static_cast<size_t>(size) * size, 0.0f);
    for (uint32_t y = 0; y < size; ++y) {
        const unsigned char* row = data + static_cast<size_t>(y) * static_cast<size_t>(stride);
        for (uint32_t x = 0; x < size; ++x) {
            alphaMask[static_cast<size_t>(y) * size + x] =
                static_cast<float>(row[static_cast<size_t>(x) * 4 + 3]) / 255.0f;
        }
    }

    return alphaMask;
}

ui::Bitmap sdfBitmapFromAlphaMask(
    std::span<const float> alphaMask,
    uint32_t maskSize,
    uint32_t outputSize,
    ui::Color color
)
{
    if (alphaMask.size() < static_cast<size_t>(maskSize) * maskSize || maskSize == 0 || outputSize == 0) {
        return {};
    }

    ui::Bitmap bitmap{
        .width = outputSize,
        .height = outputSize,
    };
    bitmap.pixels.reserve(static_cast<size_t>(outputSize) * outputSize);

    const float scale = static_cast<float>(maskSize) / static_cast<float>(outputSize);
    const int maxSearchRadius = static_cast<int>(std::ceil(scale * 5.0f));
    constexpr float edgeWidth = 0.85f;

    const auto alphaAt = [&](int x, int y) {
        x = std::clamp(x, 0, static_cast<int>(maskSize) - 1);
        y = std::clamp(y, 0, static_cast<int>(maskSize) - 1);
        return alphaMask[static_cast<size_t>(y) * maskSize + static_cast<size_t>(x)];
    };

    for (uint32_t y = 0; y < outputSize; ++y) {
        for (uint32_t x = 0; x < outputSize; ++x) {
            const float maskX = (static_cast<float>(x) + 0.5f) * scale - 0.5f;
            const float maskY = (static_cast<float>(y) + 0.5f) * scale - 0.5f;
            const int centerX = static_cast<int>(std::round(maskX));
            const int centerY = static_cast<int>(std::round(maskY));
            const bool inside = alphaAt(centerX, centerY) >= 0.5f;

            float nearestDistanceSq = std::numeric_limits<float>::max();
            for (int offsetY = -maxSearchRadius; offsetY <= maxSearchRadius; ++offsetY) {
                for (int offsetX = -maxSearchRadius; offsetX <= maxSearchRadius; ++offsetX) {
                    const int sampleX = centerX + offsetX;
                    const int sampleY = centerY + offsetY;
                    if (sampleX < 0 || sampleY < 0 ||
                        sampleX >= static_cast<int>(maskSize) || sampleY >= static_cast<int>(maskSize)) {
                        continue;
                    }

                    if ((alphaAt(sampleX, sampleY) >= 0.5f) == inside) {
                        continue;
                    }

                    const float dx = static_cast<float>(sampleX) - maskX;
                    const float dy = static_cast<float>(sampleY) - maskY;
                    nearestDistanceSq = std::min(nearestDistanceSq, dx * dx + dy * dy);
                }
            }

            float alpha = inside ? 1.0f : 0.0f;
            if (nearestDistanceSq != std::numeric_limits<float>::max()) {
                const float signedDistance = (inside ? 1.0f : -1.0f) * std::sqrt(nearestDistanceSq) / scale;
                alpha = std::clamp(0.5f + signedDistance / edgeWidth, 0.0f, 1.0f);
            }

            ui::Color pixel = color;
            pixel.a *= alpha;
            bitmap.pixels.push_back(pixel);
        }
    }

    return bitmap;
}

const ui::Bitmap& pinIconBitmap()
{
    static const ui::Bitmap bitmap = [] {
        const uint32_t outputSize = static_cast<uint32_t>(desktopPinIconSize);
        constexpr uint32_t sourceScale = 8;
        const std::vector<float> alphaMask = renderSvgAlphaMask(pinIconSvg, outputSize * sourceScale);
        return sdfBitmapFromAlphaMask(alphaMask, outputSize * sourceScale, outputSize, config().colours.pin_icon);
    }();
    return bitmap;
}

const ui::Bitmap& defaultDesktopIconBitmap()
{
    static const ui::Bitmap bitmap = [] {
        return drawDefaultDesktopIconBitmap();
    }();
    return bitmap;
}

ui::Bitmap loadIconImpl(std::string_view iconName)
{
    static std::unordered_map<std::string, ui::Bitmap> bitmapCache;
    const std::string cacheKey(iconName);
    if (const auto cached = bitmapCache.find(cacheKey); cached != bitmapCache.end()) {
        return cached->second;
    }

    const auto cacheAndReturn = [&](ui::Bitmap bitmap) {
        const auto [cached, _] = bitmapCache.emplace(cacheKey, std::move(bitmap));
        return cached->second;
    };

    std::vector<std::string_view> iconNames = {iconName};
    if (iconName.starts_with("application-x-")) {
        iconNames.push_back("application-x-executable");
        iconNames.push_back("package-x-generic");
    }

    for (const auto name : iconNames) {
        for (const auto& iconPath : resolveIconPaths(name)) {
            const std::string extension = lowercase(iconPath.extension().string());
            ui::Bitmap bitmap = extension == ".svg" ? loadSvgBitmap(iconPath) : loadPixbufBitmap(iconPath);
            if (bitmap.pixels.empty() && extension == ".svg") {
                bitmap = loadPixbufBitmap(iconPath);
            } else if (bitmap.pixels.empty()) {
                bitmap = loadSvgBitmap(iconPath);
            }
            if (!bitmap.pixels.empty()) {
                return cacheAndReturn(std::move(bitmap));
            }
        }
    }

    return cacheAndReturn(defaultDesktopIconBitmap());
}

std::string desktopExecCommand(std::string_view exec)
{
    std::string command;
    command.reserve(exec.size());
    bool inQuote = false;
    for (size_t i = 0; i < exec.size(); ++i) {
        const char character = exec[i];
        if (character == '"') {
            inQuote = !inQuote;
            command.push_back(character);
            continue;
        }

        if (!inQuote && character == '%' && i + 1 < exec.size()) {
            ++i;
            continue;
        }

        command.push_back(character);
    }

    return trim(command);
}

std::string executableBasename(std::string_view executable)
{
    const size_t slash = executable.find_last_of('/');
    if (slash != std::string_view::npos) {
        executable.remove_prefix(slash + 1);
    }
    return lowercase(executable);
}

void execTerminalCommandWith(std::string_view terminal, const std::string& command)
{
    const std::string terminalPath(terminal);
    const std::string terminalName = executableBasename(terminal);
    const char* executable = terminalPath.c_str();

    if (terminalName == "xdg-terminal-exec" || terminalName == "foot" || terminalName == "footclient" ||
        terminalName == "kitty") {
        execlp(executable, executable, "/bin/sh", "-c", command.c_str(), static_cast<char*>(nullptr));
        return;
    }

    if (terminalName == "wezterm") {
        execlp(executable, executable, "start", "--", "/bin/sh", "-c", command.c_str(), static_cast<char*>(nullptr));
        return;
    }

    if (terminalName == "gnome-terminal" || terminalName == "kgx" || terminalName == "mate-terminal") {
        execlp(executable, executable, "--", "/bin/sh", "-c", command.c_str(), static_cast<char*>(nullptr));
        return;
    }

    if (terminalName == "xfce4-terminal" || terminalName == "terminator") {
        execlp(executable, executable, "-x", "/bin/sh", "-c", command.c_str(), static_cast<char*>(nullptr));
        return;
    }

    execlp(executable, executable, "-e", "/bin/sh", "-c", command.c_str(), static_cast<char*>(nullptr));
}

void execTerminalCommandImpl(std::string_view command)
{
    const std::string shellCommand(command);
    if (const char* terminal = std::getenv("TERMINAL"); terminal != nullptr && *terminal != '\0') {
        execTerminalCommandWith(terminal, shellCommand);
    }

    constexpr std::array terminalCommands = {
        "xdg-terminal-exec",
        "foot",
        "kitty",
        "wezterm",
        "alacritty",
        "ghostty",
        "gnome-terminal",
        "kgx",
        "konsole",
        "xfce4-terminal",
        "mate-terminal",
        "lxterminal",
        "tilix",
        "terminator",
        "xterm",
        "urxvt",
        "st",
    };

    for (const char* terminal : terminalCommands) {
        execTerminalCommandWith(terminal, shellCommand);
    }

    std::fprintf(stderr, "bifrost: failed to find a terminal emulator for Terminal=true desktop entry\n");
}

std::optional<DesktopEntry> parseDesktopEntry(const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file) {
        return std::nullopt;
    }

    bool inDesktopEntry = false;
    std::string name;
    std::string iconName;
    std::string genericName;
    std::string exec;
    std::string workingDirectory;
    std::string type;
    bool hidden = false;
    bool noDisplay = false;
    bool terminal = false;

    std::string line;
    while (std::getline(file, line)) {
        const std::string trimmed = trim(line);
        if (trimmed.empty() || trimmed.front() == '#') {
            continue;
        }

        if (trimmed.front() == '[' && trimmed.back() == ']') {
            inDesktopEntry = trimmed == "[Desktop Entry]";
            continue;
        }
        if (!inDesktopEntry) {
            continue;
        }

        const size_t equals = trimmed.find('=');
        if (equals == std::string::npos) {
            continue;
        }

        const std::string key = trimmed.substr(0, equals);
        const std::string value = trimmed.substr(equals + 1);
        if (key == "Name" && name.empty()) {
            name = value;
        } else if (key == "Icon" && iconName.empty()) {
            iconName = value;
        } else if (key == "GenericName" && genericName.empty()) {
            genericName = value;
        } else if (key == "Exec" && exec.empty()) {
            exec = value;
        } else if (key == "Path" && workingDirectory.empty()) {
            workingDirectory = value;
        } else if (key == "Type") {
            type = value;
        } else if (key == "Hidden") {
            hidden = parseBool(value);
        } else if (key == "NoDisplay") {
            noDisplay = parseBool(value);
        } else if (key == "Terminal") {
            terminal = parseBool(value);
        }
    }

    if (name.empty() || hidden || noDisplay || (!type.empty() && type != "Application")) {
        return std::nullopt;
    }

    std::string rawSearchText = name;
    std::string searchText = lowercase(name);
    if (!genericName.empty()) {
        rawSearchText += ' ';
        rawSearchText += genericName;
        searchText += ' ';
        searchText += lowercase(genericName);
    }
    if (!exec.empty()) {
        rawSearchText += ' ';
        rawSearchText += exec;
        searchText += ' ';
        searchText += lowercase(exec);
    }

    return DesktopEntry{
        .name = name,
        .iconName = iconName,
        .execCommand = desktopExecCommand(exec),
        .workingDirectory = workingDirectory,
        .runsInTerminal = terminal,
        .searchText = searchText,
        .searchAcronym = searchAcronymImpl(rawSearchText),
        .searchNameText = lowercase(name),
        .searchNameAcronym = searchAcronymImpl(name),
    };
}

} // namespace

std::string desktop::searchAcronym(std::string_view value)
{
    return searchAcronymImpl(value);
}

ui::Bitmap desktop::loadIcon(std::string_view iconName)
{
    return loadIconImpl(iconName);
}

const ui::Bitmap& desktop::pinIcon()
{
    return pinIconBitmap();
}

void desktop::execTerminalCommand(std::string_view command)
{
    execTerminalCommandImpl(command);
}

void App::run()
{
    try {
        surfaceWidth = defaultWindowWidth;
        surfaceHeight = defaultWindowHeight;
        loadDesktopEntries();
        preloadInitialVisibleAssets();

        initWindow();
        initVulkan();
        mainLoop();
    } catch (...) {
        cleanup();
        throw;
    }
    cleanup();
}

void App::registryGlobal(void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t version)
{
    auto* app = static_cast<App*>(data);
    if (std::strcmp(interface, wl_compositor_interface.name) == 0) {
        app->compositor = static_cast<wl_compositor*>(wl_registry_bind(
            registry,
            name,
            &wl_compositor_interface,
            std::min(version, 4u)
        ));
    } else if (std::strcmp(interface, wl_seat_interface.name) == 0) {
        app->seat = static_cast<wl_seat*>(wl_registry_bind(registry, name, &wl_seat_interface, std::min(version, 9u)));
    } else if (std::strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        app->layerShell = static_cast<zwlr_layer_shell_v1*>(wl_registry_bind(
            registry,
            name,
            &zwlr_layer_shell_v1_interface,
            std::min(version, 5u)
        ));
    }
}

void App::registryGlobalRemove(void*, wl_registry*, uint32_t) {}

void App::layerSurfaceConfigure(
    void* data,
    zwlr_layer_surface_v1* surface,
    uint32_t serial,
    uint32_t width,
    uint32_t height
)
{
    auto* app = static_cast<App*>(data);
    zwlr_layer_surface_v1_ack_configure(surface, serial);

    const uint32_t nextWidth = width == 0 ? defaultWindowWidth : width;
    const uint32_t nextHeight = height == 0 ? defaultWindowHeight : height;
    if (nextWidth != app->surfaceWidth || nextHeight != app->surfaceHeight) {
        app->surfaceWidth = nextWidth;
        app->surfaceHeight = nextHeight;
        app->framebufferResized = app->configured;
    }
    app->setInputRegion();
    app->configured = true;
}

void App::layerSurfaceClosed(void* data, zwlr_layer_surface_v1*)
{
    static_cast<App*>(data)->running = false;
}

void App::frameDone(void* data, wl_callback* callback, uint32_t)
{
    auto* app = static_cast<App*>(data);
    if (app->frameCallback == callback) {
        app->frameCallback = nullptr;
        app->frameReady = true;
    }
    wl_callback_destroy(callback);
}

void App::keyboardKeymap(void* data, wl_keyboard*, uint32_t format, int32_t fd, uint32_t size)
{
    auto* app = static_cast<App*>(data);
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
        close(fd);
        return;
    }

    MappedMemory map(mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0), size);
    close(fd);
    if (!map.valid()) {
        return;
    }

    if (app->xkbContext == nullptr) {
        app->xkbContext = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    }
    if (app->xkbContext == nullptr) {
        return;
    }

    xkb_keymap* keymap = xkb_keymap_new_from_string(
        app->xkbContext,
        map.data(),
        XKB_KEYMAP_FORMAT_TEXT_V1,
        XKB_KEYMAP_COMPILE_NO_FLAGS
    );
    if (keymap == nullptr) {
        return;
    }

    xkb_state* xkbState = xkb_state_new(keymap);
    if (xkbState == nullptr) {
        xkb_keymap_unref(keymap);
        return;
    }

    if (app->xkbState != nullptr) {
        xkb_state_unref(app->xkbState);
    }
    if (app->xkbKeymap != nullptr) {
        xkb_keymap_unref(app->xkbKeymap);
    }
    app->xkbKeymap = keymap;
    app->xkbState = xkbState;
}

void App::keyboardEnter(void*, wl_keyboard*, uint32_t, wl_surface*, wl_array*) {}
void App::keyboardLeave(void* data, wl_keyboard*, uint32_t, wl_surface*)
{
    static_cast<App*>(data)->stopKeyRepeat();
}

void App::keyboardKey(void* data, wl_keyboard*, uint32_t, uint32_t, uint32_t key, uint32_t state)
{
    auto* app = static_cast<App*>(data);

    if (app->closing) {
        app->stopKeyRepeat(key);
        return;
    }

    if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
        app->handleKeyboardRepeat();
        app->stopKeyRepeat(key);
        return;
    }

    if (state != WL_KEYBOARD_KEY_STATE_PRESSED) {
        return;
    }

    const bool handled = app->handleKey(key, true);
    if (handled) {
        app->beginKeyRepeat(key);
    } else {
        app->stopKeyRepeat();
    }
}

void App::keyboardModifiers(
    void* data,
    wl_keyboard*,
    uint32_t,
    uint32_t modsDepressed,
    uint32_t modsLatched,
    uint32_t modsLocked,
    uint32_t group
)
{
    auto* app = static_cast<App*>(data);
    if (app->xkbState != nullptr) {
        xkb_state_update_mask(app->xkbState, modsDepressed, modsLatched, modsLocked, 0, 0, group);
    }
}
void App::keyboardRepeatInfo(void* data, wl_keyboard*, int32_t rate, int32_t delay)
{
    auto* app = static_cast<App*>(data);
    if (rate > 0) {
        app->keyboardRepeatRate = rate;
        app->keyboardRepeatDelay = std::chrono::milliseconds{std::max(delay, 0)};
    }
}

void App::pointerEnter(void* data, wl_pointer*, uint32_t, wl_surface*, wl_fixed_t surfaceX, wl_fixed_t surfaceY)
{
    auto* app = static_cast<App*>(data);
    app->pointerX = static_cast<float>(wl_fixed_to_double(surfaceX));
    app->pointerY = static_cast<float>(wl_fixed_to_double(surfaceY));
}

void App::pointerLeave(void* data, wl_pointer*, uint32_t, wl_surface*)
{
    static_cast<App*>(data)->mouseSelectingText = false;
}

void App::pointerMotion(void* data, wl_pointer*, uint32_t, wl_fixed_t surfaceX, wl_fixed_t surfaceY)
{
    auto* app = static_cast<App*>(data);
    app->pointerX = static_cast<float>(wl_fixed_to_double(surfaceX));
    app->pointerY = static_cast<float>(wl_fixed_to_double(surfaceY));
    if (app->mouseSelectingText) {
        const size_t nextIndex = app->textIndexAtPointer(app->pointerX);
        if (nextIndex != app->textCursorIndex) {
            app->moveCursor(nextIndex, true);
        }
    }
}

void App::pointerButton(void* data, wl_pointer*, uint32_t, uint32_t time, uint32_t button, uint32_t state)
{
    auto* app = static_cast<App*>(data);
    if (app->closing) {
        app->mouseSelectingText = false;
        return;
    }
    if (button != BTN_LEFT) {
        return;
    }

    if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
        const ui::Rect field = app->textFieldRect();
        if (app->pointerX >= field.x && app->pointerX <= field.x + field.width &&
            app->pointerY >= field.y && app->pointerY <= field.y + field.height) {
            app->mouseSelectingText = true;
            app->textCursorIndex = app->textIndexAtPointer(app->pointerX);
            app->textSelectionAnchor = app->textCursorIndex;
            app->refreshUi();
        }
        if (const auto entryIndex = app->desktopEntryIndexAtPointer(); entryIndex.has_value()) {
            const bool doubleClick = app->lastClickedDesktopEntryIndex == *entryIndex &&
                time - app->lastClickTime <= 500;
            app->selectedDesktopEntryIndex = *entryIndex;
            app->clampDesktopNavigation();
            app->lastClickedDesktopEntryIndex = *entryIndex;
            app->lastClickTime = time;
            app->refreshUi();
            if (doubleClick) {
                if (app->multiLaunchMode) {
                    app->toggleSelectedDesktopEntryMultiLaunch();
                } else {
                    app->launchSelectedDesktopEntry();
                }
            }
        }
    } else {
        app->mouseSelectingText = false;
    }
}
void App::pointerAxis(void* data, wl_pointer* pointer, uint32_t, uint32_t axis, wl_fixed_t value)
{
    if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) {
        return;
    }

    auto* app = static_cast<App*>(data);
    app->pointerScroll.pendingAxis += wl_fixed_to_double(value);
    if (wl_proxy_get_version(reinterpret_cast<wl_proxy*>(pointer)) < WL_POINTER_FRAME_SINCE_VERSION) {
        app->flushPointerScroll();
    }
}
void App::pointerFrame(void* data, wl_pointer*)
{
    static_cast<App*>(data)->flushPointerScroll();
}
void App::pointerAxisSource(void*, wl_pointer*, uint32_t) {}
void App::pointerAxisStop(void*, wl_pointer*, uint32_t, uint32_t) {}
void App::pointerAxisDiscrete(void* data, wl_pointer*, uint32_t axis, int32_t discrete)
{
    if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) {
        return;
    }
    auto* app = static_cast<App*>(data);
    app->pointerScroll.pendingDiscrete += discrete;
    app->pointerScroll.hasDiscrete = true;
}
void App::pointerAxisValue120(void* data, wl_pointer*, uint32_t axis, int32_t value120)
{
    if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) {
        return;
    }
    auto* app = static_cast<App*>(data);
    app->pointerScroll.pendingValue120 += value120;
    app->pointerScroll.hasValue120 = true;
}
void App::pointerAxisRelativeDirection(void*, wl_pointer*, uint32_t, uint32_t) {}

void App::seatCapabilities(void* data, wl_seat* seat, uint32_t capabilities)
{
    auto* app = static_cast<App*>(data);

    if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0 && app->keyboard == nullptr) {
        app->keyboard = wl_seat_get_keyboard(seat);
        static constexpr wl_keyboard_listener keyboardListener = {
            keyboardKeymap,
            keyboardEnter,
            keyboardLeave,
            keyboardKey,
            keyboardModifiers,
            keyboardRepeatInfo,
        };
        wl_keyboard_add_listener(app->keyboard, &keyboardListener, app);
    } else if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) == 0 && app->keyboard != nullptr) {
        app->stopKeyRepeat();
        wl_keyboard_release(app->keyboard);
        app->keyboard = nullptr;
    }

    if ((capabilities & WL_SEAT_CAPABILITY_POINTER) != 0 && app->pointer == nullptr) {
        app->pointer = wl_seat_get_pointer(seat);
        static constexpr wl_pointer_listener pointerListener = {
            pointerEnter,
            pointerLeave,
            pointerMotion,
            pointerButton,
            pointerAxis,
            pointerFrame,
            pointerAxisSource,
            pointerAxisStop,
            pointerAxisDiscrete,
            pointerAxisValue120,
            pointerAxisRelativeDirection,
        };
        wl_pointer_add_listener(app->pointer, &pointerListener, app);
    } else if ((capabilities & WL_SEAT_CAPABILITY_POINTER) == 0 && app->pointer != nullptr) {
        wl_pointer_release(app->pointer);
        app->pointer = nullptr;
    }
}

void App::seatName(void*, wl_seat*, const char*) {}

void App::initWindow()
{
    display = wl_display_connect(nullptr);
    if (display == nullptr) {
        throw std::runtime_error("failed to connect to Wayland display");
    }

    registry = wl_display_get_registry(display);
    static constexpr wl_registry_listener registryListener = {
        registryGlobal,
        registryGlobalRemove,
    };
    wl_registry_add_listener(registry, &registryListener, this);
    wl_display_roundtrip(display);

    if (compositor == nullptr) {
        throw std::runtime_error("Wayland compositor global is unavailable");
    }
    if (layerShell == nullptr) {
        throw std::runtime_error("zwlr_layer_shell_v1 global is unavailable");
    }
    if (seat == nullptr) {
        throw std::runtime_error("Wayland seat global is unavailable");
    }

    static constexpr wl_seat_listener seatListener = {
        seatCapabilities,
        seatName,
    };
    wl_seat_add_listener(seat, &seatListener, this);
    wl_display_roundtrip(display);

    waylandSurface = wl_compositor_create_surface(compositor);
    if (waylandSurface == nullptr) {
        throw std::runtime_error("failed to create Wayland surface");
    }

    layerSurface = zwlr_layer_shell_v1_get_layer_surface(
        layerShell,
        waylandSurface,
        nullptr,
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
        "bifrost"
    );
    if (layerSurface == nullptr) {
        throw std::runtime_error("failed to create layer surface");
    }

    static zwlr_layer_surface_v1_listener layerSurfaceListener = {
        layerSurfaceConfigure,
        layerSurfaceClosed,
    };
    wl_proxy_add_listener(
        reinterpret_cast<wl_proxy*>(layerSurface),
        reinterpret_cast<void (**)(void)>(&layerSurfaceListener),
        this
    );

    zwlr_layer_surface_v1_set_anchor(
        layerSurface,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
            ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
            ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
            ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT
    );
    zwlr_layer_surface_v1_set_size(layerSurface, 0, 0);
    zwlr_layer_surface_v1_set_margin(layerSurface, 0, 0, 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(layerSurface, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        layerSurface,
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
    );

    wl_surface_commit(waylandSurface);

    while (!configured && running) {
        if (wl_display_dispatch(display) == -1) {
            throw std::runtime_error("failed while waiting for layer surface configure");
        }
    }
}

void App::loadDesktopEntries()
{
    desktopEntries.clear();
    invalidateDesktopEntryOrder();

    std::vector<std::filesystem::path> applicationDirs;
    for (const auto& dataDir : xdgDataDirs()) {
        applicationDirs.emplace_back(dataDir / "applications");
    }

    std::set<std::string> seenNames;
    for (const auto& dir : applicationDirs) {
        std::error_code error;
        if (!std::filesystem::is_directory(dir, error)) {
            continue;
        }

        for (std::filesystem::recursive_directory_iterator it(
                 dir,
                 std::filesystem::directory_options::skip_permission_denied,
                 error
             ),
             end;
             !error && it != end;
             it.increment(error)) {
            if (!it->is_regular_file(error) || it->path().extension() != ".desktop") {
                continue;
            }

            auto entry = parseDesktopEntry(it->path());
            if (!entry.has_value() || seenNames.contains(entry->name)) {
                continue;
            }

            seenNames.insert(entry->name);
            desktopEntries.push_back(std::move(*entry));
        }
    }

    std::ranges::sort(desktopEntries, {}, &DesktopEntry::name);
    loadPinnedDesktopEntries();
    loadDesktopEntryRankings();
}

void App::preloadInitialVisibleAssets()
{
    const std::vector<DesktopEntry*> entries = visibleDesktopEntries();
    bool needsPinIcon = false;
    for (DesktopEntry* entry : entries) {
        if (entry == nullptr || entry->iconLoaded) {
            needsPinIcon = needsPinIcon || (entry != nullptr && entry->pinned);
            continue;
        }

        entry->icon = desktop::loadIcon(entry->iconName);
        entry->iconLoaded = true;
        needsPinIcon = needsPinIcon || entry->pinned;
    }

    if (needsPinIcon) {
        static_cast<void>(desktop::pinIcon());
    }
}

void App::loadPinnedDesktopEntries()
{
    for (auto& entry : desktopEntries) {
        entry.pinned = false;
        entry.pinOrder = -1;
    }

    std::ifstream file(pinnedDesktopEntriesPath());
    if (!file) {
        return;
    }

    std::unordered_map<std::string, DesktopEntry*> entriesByName;
    entriesByName.reserve(desktopEntries.size());
    for (auto& entry : desktopEntries) {
        entriesByName.emplace(entry.name, &entry);
    }

    int pinOrder = 0;
    std::string name;
    while (std::getline(file, name)) {
        if (name.empty()) {
            continue;
        }

        const auto entry = entriesByName.find(name);
        if (entry != entriesByName.end() && !entry->second->pinned) {
            entry->second->pinned = true;
            entry->second->pinOrder = pinOrder++;
        }
    }
}

void App::savePinnedDesktopEntries() const
{
    std::error_code error;
    std::filesystem::create_directories(stateDirectory(), error);
    if (error) {
        return;
    }

    std::ofstream file(pinnedDesktopEntriesPath());
    if (!file) {
        return;
    }

    for (const DesktopEntry* entry : orderedDesktopEntries()) {
        if (!entry->pinned) {
            break;
        }
        file << entry->name << '\n';
    }
}

void App::loadDesktopEntryRankings()
{
    for (auto& entry : desktopEntries) {
        entry.rankingScore = 0.0;
        entry.rankingUpdatedAt = 0;
    }

    std::ifstream file(desktopEntryRankingsPath());
    if (!file) {
        return;
    }

    std::unordered_map<std::string, DesktopEntry*> entriesByName;
    entriesByName.reserve(desktopEntries.size());
    for (auto& entry : desktopEntries) {
        entriesByName.emplace(entry.name, &entry);
    }

    std::string line;
    while (std::getline(file, line)) {
        if (line.empty()) {
            continue;
        }

        const size_t firstTab = line.find('\t');
        if (firstTab == std::string::npos) {
            continue;
        }
        const size_t secondTab = line.find('\t', firstTab + 1);
        if (secondTab == std::string::npos) {
            continue;
        }

        double score = 0.0;
        int64_t updatedAt = 0;
        std::istringstream valueStream(line.substr(0, secondTab));
        valueStream >> score >> updatedAt;
        if (!valueStream || score <= 0.0 || updatedAt <= 0) {
            continue;
        }

        const std::string name = line.substr(secondTab + 1);
        if (const auto entry = entriesByName.find(name); entry != entriesByName.end()) {
            entry->second->rankingScore = score;
            entry->second->rankingUpdatedAt = updatedAt;
        }
    }
}

void App::saveDesktopEntryRankings() const
{
    std::error_code error;
    std::filesystem::create_directories(stateDirectory(), error);
    if (error) {
        return;
    }

    std::ofstream file(desktopEntryRankingsPath());
    if (!file) {
        return;
    }

    const int64_t now = currentUnixTimestamp();
    for (const DesktopEntry* entry : orderedDesktopEntries()) {
        const double score = desktopEntryRankingScore(*entry, now);
        if (score <= desktopEntryRankingEpsilon) {
            continue;
        }
        file << score << '\t' << now << '\t' << entry->name << '\n';
    }
}

void App::recordDesktopEntryLaunch(DesktopEntry& entry)
{
    const int64_t now = currentUnixTimestamp();
    entry.rankingScore = desktopEntryRankingScore(entry, now) + 1.0;
    entry.rankingUpdatedAt = now;
    invalidateDesktopEntryOrder();
    saveDesktopEntryRankings();
}

void App::ensureDesktopEntryCaches() const
{
    const std::string query = lowercase(textFieldValue);
    const bool rebuildFiltered = desktopEntryOrderDirty || query != filteredDesktopEntryQuery;
    if (desktopEntryOrderDirty) {
        orderedDesktopEntryCache = matchingDesktopEntryPointers(
            std::span<const DesktopEntry>{desktopEntries},
            std::string_view{}
        );
        desktopEntryOrderDirty = false;
    }
    if (!rebuildFiltered) {
        return;
    }

    if (query.empty()) {
        filteredDesktopEntryCache = orderedDesktopEntryCache;
    } else {
        filteredDesktopEntryCache = matchingDesktopEntryPointers(
            std::span<const DesktopEntry>{desktopEntries},
            query
        );
    }
    filteredDesktopEntryQuery = query;
}

void App::invalidateDesktopEntryOrder()
{
    desktopEntryOrderDirty = true;
}

void App::setInputRegion()
{
    WlRegionPtr inputRegion(wl_compositor_create_region(compositor));
    if (inputRegion == nullptr) {
        throw std::runtime_error("failed to create Wayland input region");
    }

    const uint32_t width = swapchainExtent.width == 0 ? surfaceWidth : swapchainExtent.width;
    const uint32_t height = swapchainExtent.height == 0 ? surfaceHeight : swapchainExtent.height;
    if (width > 0 && height > 0) {
        wl_region_add(inputRegion.get(), 0, 0, static_cast<int32_t>(width), static_cast<int32_t>(height));
    }

    wl_surface_set_input_region(waylandSurface, inputRegion.get());
    wl_surface_commit(waylandSurface);
}

void App::requestFrameCallback()
{
    if (frameCallback != nullptr) {
        return;
    }

    frameCallback = wl_surface_frame(waylandSurface);
    if (frameCallback == nullptr) {
        throw std::runtime_error("failed to create Wayland frame callback");
    }

    static constexpr wl_callback_listener listener = {
        frameDone,
    };
    wl_callback_add_listener(frameCallback, &listener, this);
    frameReady = false;
}

void App::cancelFrameCallback()
{
    if (frameCallback != nullptr) {
        wl_callback_destroy(frameCallback);
        frameCallback = nullptr;
    }
    frameReady = true;
}

void App::mainLoop()
{
    bool hadActiveUiAnimation = false;
    while (running) {
        const bool animationActive = uiAnimationActive();
        if (!animationActive && hadActiveUiAnimation) {
            uiDirty = true;
        }
        hadActiveUiAnimation = animationActive;

        if (frameReady && (uiDirty || animationActive)) {
            drawFrame();
        }
        if (closing && !closeFadeOutActive()) {
            running = false;
            break;
        }
        const bool framePending = uiDirty || animationActive;
        const int timeoutMilliseconds = frameReady && framePending
            ? static_cast<int>(animationFrameTimeout.count())
            : -1;
        dispatchWaylandEvents(timeoutMilliseconds);
    }

    vkDeviceWaitIdle(device);
}

void App::cleanup()
{
    if (device != VK_NULL_HANDLE) {
        cleanupSwapchain();

        for (VkSemaphore semaphore : renderFinishedSemaphores) {
            if (semaphore != VK_NULL_HANDLE) {
                vkDestroySemaphore(device, semaphore, nullptr);
            }
        }
        renderFinishedSemaphores.clear();

        for (VkSemaphore semaphore : imageAvailableSemaphores) {
            if (semaphore != VK_NULL_HANDLE) {
                vkDestroySemaphore(device, semaphore, nullptr);
            }
        }
        imageAvailableSemaphores.clear();

        for (VkFence fence : inFlightFences) {
            if (fence != VK_NULL_HANDLE) {
                vkDestroyFence(device, fence, nullptr);
            }
        }
        inFlightFences.clear();

        if (commandPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device, commandPool, nullptr);
            commandPool = VK_NULL_HANDLE;
        }
        vkDestroyDevice(device, nullptr);
        device = VK_NULL_HANDLE;
    }

    if (surface != VK_NULL_HANDLE && instance != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance, surface, nullptr);
        surface = VK_NULL_HANDLE;
    }
    if (instance != VK_NULL_HANDLE) {
        vkDestroyInstance(instance, nullptr);
        instance = VK_NULL_HANDLE;
    }

    if (keyboardRepeatTimerFd != -1) {
        close(keyboardRepeatTimerFd);
        keyboardRepeatTimerFd = -1;
    }
    if (pointer != nullptr) {
        wl_pointer_release(pointer);
        pointer = nullptr;
    }
    if (keyboard != nullptr) {
        wl_keyboard_release(keyboard);
        keyboard = nullptr;
    }
    if (xkbState != nullptr) {
        xkb_state_unref(xkbState);
        xkbState = nullptr;
    }
    if (xkbKeymap != nullptr) {
        xkb_keymap_unref(xkbKeymap);
        xkbKeymap = nullptr;
    }
    if (xkbContext != nullptr) {
        xkb_context_unref(xkbContext);
        xkbContext = nullptr;
    }
    if (layerSurface != nullptr) {
        zwlr_layer_surface_v1_destroy(layerSurface);
        layerSurface = nullptr;
    }
    cancelFrameCallback();
    if (waylandSurface != nullptr) {
        wl_surface_destroy(waylandSurface);
        waylandSurface = nullptr;
    }
    if (seat != nullptr) {
        wl_seat_destroy(seat);
        seat = nullptr;
    }
    if (layerShell != nullptr) {
        zwlr_layer_shell_v1_destroy(layerShell);
        layerShell = nullptr;
    }
    if (compositor != nullptr) {
        wl_compositor_destroy(compositor);
        compositor = nullptr;
    }
    if (registry != nullptr) {
        wl_registry_destroy(registry);
        registry = nullptr;
    }
    if (display != nullptr) {
        wl_display_disconnect(display);
        display = nullptr;
    }
}

float App::backgroundTintFadeProgress() const
{
    return smoothAnimationProgress(backgroundTintFadeStart, backgroundTintFadeDuration);
}

bool App::backgroundTintFadeActive() const
{
    return animationActive(backgroundTintFadeStart, backgroundTintFadeDuration);
}

float App::closeFadeOutProgress() const
{
    if (!closing) {
        return 0.0f;
    }

    return animationProgress(closeFadeOutStart, closeFadeOutDuration);
}

float App::closeFadeOutOpacity() const
{
    return 1.0f - closeFadeOutProgress();
}

bool App::closeFadeOutActive() const
{
    return closing && animationActive(closeFadeOutStart, closeFadeOutDuration);
}

float App::mainMenuFadeProgress() const
{
    return smoothAnimationProgress(mainMenuAnimationStart, mainMenuFadeDuration);
}

float App::mainMenuSlideProgress() const
{
    return smoothAnimationProgress(mainMenuAnimationStart, mainMenuSlideDuration);
}

float App::listPopulationProgress() const
{
    return smoothAnimationProgress(listAnimationStart, listPopulationDuration);
}

bool App::listPopulationAnimationActive() const
{
    return animationActive(listAnimationStart, listPopulationDuration);
}

float App::animatedVisibleListCount() const
{
    const float progress = listPopulationProgress();
    return listAnimationStartVisibleCount +
           (static_cast<float>(listAnimationTargetVisibleCount) - listAnimationStartVisibleCount) * progress;
}

float App::animatedPanelY() const
{
    const float progress = listPopulationProgress();
    return listAnimationStartPanelY + (listAnimationTargetPanelY - listAnimationStartPanelY) * progress;
}

float App::animatedPanelHeight() const
{
    const float progress = listPopulationProgress();
    return listAnimationStartPanelHeight +
           (listAnimationTargetPanelHeight - listAnimationStartPanelHeight) * progress;
}

float App::listScrollProgress() const
{
    const float progress = animationProgress(listScrollAnimationStart, listScrollDuration);
    const float remaining = 1.0f - progress;
    return 1.0f - remaining * remaining * remaining;
}

bool App::listScrollAnimationActive() const
{
    return animationActive(listScrollAnimationStart, listScrollDuration);
}

float App::animatedListScrollOffset() const
{
    return listScrollAnimationStartOffset * (1.0f - listScrollProgress());
}

float App::selectionHighlightProgress() const
{
    return smoothAnimationProgress(selectionHighlightAnimationStart, selectionHighlightSlideDuration);
}

bool App::selectionHighlightAnimationActive() const
{
    return animationActive(selectionHighlightAnimationStart, selectionHighlightSlideDuration);
}

float App::animatedSelectionHighlightY() const
{
    const float progress = selectionHighlightProgress();
    return selectionHighlightAnimationStartY +
           (selectionHighlightAnimationTargetY - selectionHighlightAnimationStartY) * progress;
}

float App::multiLaunchModeProgress() const
{
    const float targetProgress = multiLaunchMode ? 1.0f : 0.0f;
    if (!multiLaunchModeAnimationActive()) {
        return targetProgress;
    }

    const float rawProgress = animationProgress(multiLaunchModeAnimationStart, multiLaunchModeSlideDuration);
    const float easedProgress = rawProgress * rawProgress * (3.0f - 2.0f * rawProgress);
    return multiLaunchModeAnimationStartProgress +
           (targetProgress - multiLaunchModeAnimationStartProgress) * easedProgress;
}

bool App::multiLaunchModeAnimationActive() const
{
    return animationActive(multiLaunchModeAnimationStart, multiLaunchModeSlideDuration);
}

bool App::mainMenuAnimationActive() const
{
    return animationActive(mainMenuAnimationStart, mainMenuSlideDuration);
}

bool App::uiAnimationActive() const
{
    return backgroundTintFadeActive() || closeFadeOutActive() || mainMenuAnimationActive() ||
           listPopulationAnimationActive() || listScrollAnimationActive() ||
           selectionHighlightAnimationActive() || multiLaunchModeAnimationActive();
}

void App::refreshUi()
{
    uiDirty = true;
}

void App::resetDesktopNavigation()
{
    selectedDesktopEntryIndex = 0;
    firstVisibleDesktopEntryIndex = 0;
    lastClickedDesktopEntryIndex = std::numeric_limits<size_t>::max();
    lastClickTime = 0;
}

void App::clampDesktopNavigation()
{
    const size_t count = visibleDesktopEntryCount();
    if (count == 0) {
        selectedDesktopEntryIndex = 0;
        firstVisibleDesktopEntryIndex = 0;
        return;
    }

    selectedDesktopEntryIndex = std::min(selectedDesktopEntryIndex, count - 1);
    if (selectedDesktopEntryIndex < firstVisibleDesktopEntryIndex) {
        firstVisibleDesktopEntryIndex = selectedDesktopEntryIndex;
    } else if (selectedDesktopEntryIndex >= firstVisibleDesktopEntryIndex + maxVisibleDesktopEntries) {
        firstVisibleDesktopEntryIndex = selectedDesktopEntryIndex - maxVisibleDesktopEntries + 1;
    }

    const size_t maxFirstVisible = count > maxVisibleDesktopEntries ? count - maxVisibleDesktopEntries : 0;
    firstVisibleDesktopEntryIndex = std::min(firstVisibleDesktopEntryIndex, maxFirstVisible);
}

void App::moveDesktopSelection(int delta)
{
    const size_t count = visibleDesktopEntryCount();
    if (count == 0 || delta == 0) {
        return;
    }

    const int current = static_cast<int>(selectedDesktopEntryIndex);
    const int last = static_cast<int>(count - 1);
    const size_t next = static_cast<size_t>(std::clamp(current + delta, 0, last));
    if (next == selectedDesktopEntryIndex) {
        return;
    }
    selectedDesktopEntryIndex = next;
    clampDesktopNavigation();
    refreshUi();
}

void App::toggleSelectedDesktopEntryPin()
{
    DesktopEntry* entry = selectedDesktopEntry();
    if (entry == nullptr) {
        return;
    }

    if (entry->pinned) {
        entry->pinned = false;
        entry->pinOrder = -1;
    } else {
        int nextPinOrder = 0;
        for (const auto& desktopEntry : desktopEntries) {
            if (desktopEntry.pinned) {
                nextPinOrder = std::max(nextPinOrder, desktopEntry.pinOrder + 1);
            }
        }
        entry->pinned = true;
        entry->pinOrder = nextPinOrder;
    }

    invalidateDesktopEntryOrder();
    clampDesktopNavigation();
    savePinnedDesktopEntries();
    refreshUi();
}

void App::moveSelectedDesktopEntryPin(int delta)
{
    DesktopEntry* entry = selectedDesktopEntry();
    if (entry == nullptr || !entry->pinned || delta == 0) {
        return;
    }

    std::vector<DesktopEntry*> pins;
    for (auto& desktopEntry : desktopEntries) {
        if (desktopEntry.pinned) {
            pins.push_back(&desktopEntry);
        }
    }
    std::ranges::sort(pins, [](const DesktopEntry* left, const DesktopEntry* right) {
        if (left->pinOrder != right->pinOrder) {
            return left->pinOrder < right->pinOrder;
        }
        return left->name < right->name;
    });

    const auto current = std::ranges::find(pins, entry);
    if (current == pins.end()) {
        return;
    }

    const int currentIndex = static_cast<int>(current - pins.begin());
    const int nextIndex = std::clamp(currentIndex + delta, 0, static_cast<int>(pins.size() - 1));
    if (nextIndex == currentIndex) {
        return;
    }

    std::swap(entry->pinOrder, pins[static_cast<size_t>(nextIndex)]->pinOrder);
    invalidateDesktopEntryOrder();
    selectDesktopEntry(entry);
    savePinnedDesktopEntries();
    refreshUi();
}

void App::toggleMultiLaunchMode()
{
    multiLaunchModeAnimationStartProgress = multiLaunchModeProgress();
    multiLaunchModeAnimationStart = std::chrono::steady_clock::now();
    multiLaunchMode = !multiLaunchMode;
    if (!multiLaunchMode) {
        multiLaunchEntries.clear();
    }
    refreshUi();
}

void App::toggleSelectedDesktopEntryMultiLaunch()
{
    if (!multiLaunchMode) {
        return;
    }

    DesktopEntry* entry = selectedDesktopEntry();
    if (entry == nullptr) {
        return;
    }

    const auto selected = std::ranges::find(multiLaunchEntries, entry);
    if (selected == multiLaunchEntries.end()) {
        multiLaunchEntries.push_back(entry);
    } else {
        multiLaunchEntries.erase(selected);
    }
    refreshUi();
}

void App::launchMultiSelectedDesktopEntries()
{
    if (!multiLaunchMode || multiLaunchEntries.empty()) {
        return;
    }

    bool launched = false;
    for (DesktopEntry* entry : multiLaunchEntries) {
        if (entry == nullptr || entry->execCommand.empty()) {
            continue;
        }

        launchDesktopEntry(*entry, false);
        launched = true;
    }

    if (launched) {
        requestClose();
    }
}

void App::launchSelectedDesktopEntry()
{
    DesktopEntry* entry = selectedDesktopEntry();
    if (entry == nullptr) {
        return;
    }

    launchDesktopEntry(*entry);
}

bool App::isMultiLaunchEntrySelected(const DesktopEntry* entry) const
{
    return std::ranges::find(multiLaunchEntries, entry) != multiLaunchEntries.end();
}

void App::selectDesktopEntry(const DesktopEntry* entry)
{
    if (entry == nullptr) {
        return;
    }

    const std::vector<const DesktopEntry*>& entries = filteredDesktopEntries();
    const auto selected = std::ranges::find(entries, entry);
    if (selected == entries.end()) {
        clampDesktopNavigation();
        return;
    }

    selectedDesktopEntryIndex = static_cast<size_t>(selected - entries.begin());
    clampDesktopNavigation();
}

void App::launchDesktopEntry(DesktopEntry& entry, bool closeAfterLaunch)
{
    if (entry.execCommand.empty()) {
        return;
    }

    const pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (!entry.workingDirectory.empty() && chdir(entry.workingDirectory.c_str()) != 0) {
            std::fprintf(
                stderr,
                "bifrost: failed to enter desktop entry Path '%s': %s\n",
                entry.workingDirectory.c_str(),
                std::strerror(errno)
            );
            _exit(127);
        }
        if (entry.runsInTerminal) {
            desktop::execTerminalCommand(entry.execCommand);
        } else {
            execl("/bin/sh", "sh", "-c", entry.execCommand.c_str(), static_cast<char*>(nullptr));
        }
        _exit(127);
    }

    if (pid > 0) {
        recordDesktopEntryLaunch(entry);
        if (closeAfterLaunch) {
            requestClose();
        }
    }
}

void App::requestClose()
{
    if (closing) {
        return;
    }

    closing = true;
    closeFadeOutStartBackgroundOpacity = backgroundTintFadeProgress();
    closeFadeOutStart = std::chrono::steady_clock::now();
    stopKeyRepeat();
    uiDirty = true;
}

ui::Rect App::textFieldRect() const
{
    const ui::Rect panel = panelRect(visibleDesktopEntryCount());

    return {
        panel.x + panelPadding,
        panel.y + panelPadding,
        panel.width - panelPadding * 2.0f,
        textFieldHeight,
    };
}

ui::Rect App::desktopListRect() const
{
    const size_t visibleCount = std::min(visibleDesktopEntryCount(), maxVisibleDesktopEntries);
    if (visibleCount == 0) {
        return {};
    }

    const ui::ListStyle listStyle = desktopListStyle();
    const ui::Rect field = textFieldRect();
    const ui::Rect panel = panelRect(visibleCount);
    const float listHeight =
        listStyle.padding * 2.0f +
        static_cast<float>(visibleCount) * listStyle.itemHeight +
        static_cast<float>(visibleCount - 1) * listStyle.itemGap;
    return {
        panel.x + panelPadding,
        field.y + field.height + listTopGap,
        panel.width - panelPadding * 2.0f,
        listHeight,
    };
}

std::optional<size_t> App::desktopEntryIndexAtPointer() const
{
    const size_t count = visibleDesktopEntryCount();
    if (count == 0) {
        return std::nullopt;
    }

    const ui::ListStyle listStyle = desktopListStyle();
    const ui::Rect listRect = desktopListRect();
    if (pointerX < listRect.x || pointerX > listRect.x + listRect.width ||
        pointerY < listRect.y || pointerY > listRect.y + listRect.height) {
        return std::nullopt;
    }

    const float localY = pointerY - listRect.y - listStyle.padding;
    const float rowStride = listStyle.itemHeight + listStyle.itemGap;
    if (localY < 0.0f) {
        return std::nullopt;
    }

    const auto row = static_cast<size_t>(localY / rowStride);
    if (row >= maxVisibleDesktopEntries || row >= count || localY - static_cast<float>(row) * rowStride > listStyle.itemHeight) {
        return std::nullopt;
    }

    const size_t entryIndex = firstVisibleDesktopEntryIndex + row;
    if (entryIndex >= count) {
        return std::nullopt;
    }
    return entryIndex;
}

ui::Rect App::panelRect(size_t visibleResultCount) const
{
    const ui::ListStyle listStyle = desktopListStyle();
    const size_t cappedResultCount = std::min(visibleResultCount, maxVisibleDesktopEntries);
    const float listHeight = cappedResultCount == 0
        ? 0.0f
        : listStyle.padding * 2.0f +
              static_cast<float>(cappedResultCount) * listStyle.itemHeight +
              static_cast<float>(cappedResultCount - 1) * listStyle.itemGap;
    const float panelHeight =
        panelPadding * 2.0f + textFieldHeight + (cappedResultCount == 0 ? 0.0f : listTopGap + listHeight);
    const float panelWidth = static_cast<float>(swapchainExtent.width) * config().layout.panel_width_fraction;

    return {
        (static_cast<float>(swapchainExtent.width) - panelWidth) * 0.5f,
        (static_cast<float>(swapchainExtent.height) - panelHeight) * 0.5f,
        panelWidth,
        panelHeight,
    };
}

size_t App::visibleDesktopEntryCount() const
{
    ensureDesktopEntryCaches();
    return filteredDesktopEntryCache.size();
}

const std::vector<const DesktopEntry*>& App::filteredDesktopEntries() const
{
    ensureDesktopEntryCaches();
    return filteredDesktopEntryCache;
}

std::vector<DesktopEntry*> App::visibleDesktopEntries()
{
    ensureDesktopEntryCaches();
    const size_t begin = std::min(firstVisibleDesktopEntryIndex, filteredDesktopEntryCache.size());
    const size_t count = std::min(maxVisibleDesktopEntries, filteredDesktopEntryCache.size() - begin);
    std::vector<DesktopEntry*> entries;
    entries.reserve(count);
    for (size_t index = begin; index < begin + count; ++index) {
        entries.push_back(const_cast<DesktopEntry*>(filteredDesktopEntryCache[index]));
    }
    return entries;
}

std::vector<DesktopEntry*> App::orderedDesktopEntries()
{
    ensureDesktopEntryCaches();
    std::vector<DesktopEntry*> entries;
    entries.reserve(orderedDesktopEntryCache.size());
    for (const DesktopEntry* entry : orderedDesktopEntryCache) {
        entries.push_back(const_cast<DesktopEntry*>(entry));
    }
    return entries;
}

const std::vector<const DesktopEntry*>& App::orderedDesktopEntries() const
{
    ensureDesktopEntryCaches();
    return orderedDesktopEntryCache;
}

DesktopEntry* App::selectedDesktopEntry()
{
    ensureDesktopEntryCaches();
    if (selectedDesktopEntryIndex >= filteredDesktopEntryCache.size()) {
        return nullptr;
    }

    return const_cast<DesktopEntry*>(filteredDesktopEntryCache[selectedDesktopEntryIndex]);
}

size_t App::textIndexAtPointer(float x) const
{
    const ui::Rect field = textFieldRect();
    const float visibleTextWidth = field.width - textFieldHorizontalTextInset * 2.0f;
    const float scrollOffset = ui::textFieldScrollOffset(
        textFieldValue,
        textFieldText,
        textCursorIndex,
        visibleTextWidth
    );
    return ui::textIndexAtOffset(
        textFieldValue,
        std::max(x - field.x - textFieldHorizontalTextInset + scrollOffset, 0.0f),
        textFieldText
    );
}

void App::rebuildUi()
{
    uiVertices.clear();
    clampDesktopNavigation();

    ui::Canvas canvas(static_cast<float>(swapchainExtent.width), static_cast<float>(swapchainExtent.height));
    ensureDesktopEntryCaches();
    const std::string& query = filteredDesktopEntryQuery;
    const ui::ListStyle listStyle = desktopListStyle();
    const auto listEntryVisibilityAtPanelHeight = [&](size_t row, float panelHeight) {
        const float entryBottom = panelPadding + textFieldHeight + listTopGap + listStyle.padding +
                                  static_cast<float>(row) * (listStyle.itemHeight + listStyle.itemGap) +
                                  listStyle.itemHeight;
        const float fadeDistance = std::max(panelPadding + listStyle.padding, 1.0f);
        const float progress = std::clamp((panelHeight - entryBottom) / fadeDistance, 0.0f, 1.0f);
        return progress * progress * (3.0f - 2.0f * progress);
    };

    const std::vector<DesktopEntry*> visibleEntries = visibleDesktopEntries();
    std::vector<const DesktopEntry*> currentVisibleEntries;
    currentVisibleEntries.reserve(visibleEntries.size());
    for (const DesktopEntry* entry : visibleEntries) {
        currentVisibleEntries.push_back(entry);
    }
    const ui::Rect panel = panelRect(visibleEntries.size());
    if (lastAnimatedVisibleEntries != currentVisibleEntries) {
        const ui::Rect collapsedPanel = panelRect(0);
        const bool hasPanelAnimationTarget = listAnimationTargetPanelHeight > 0.0f;
        const float currentPanelY = hasPanelAnimationTarget ? animatedPanelY() : panel.y;
        const float currentPanelHeight = listAnimationTargetPanelHeight > 0.0f
            ? animatedPanelHeight()
            : collapsedPanel.height;
        const float currentVisibleCount = animatedVisibleListCount();
        std::vector<const DesktopEntry*> currentVisualEntries;
        if (hasPanelAnimationTarget) {
            const size_t visualRowCount = std::min(
                std::max(lastAnimatedVisibleEntries.size(), listAnimationPreviousVisibleEntries.size()),
                maxVisibleDesktopEntries
            );
            currentVisualEntries.reserve(visualRowCount);
            for (size_t row = 0; row < visualRowCount; ++row) {
                const DesktopEntry* targetEntry =
                    row < lastAnimatedVisibleEntries.size() ? lastAnimatedVisibleEntries[row] : nullptr;
                const DesktopEntry* outgoingEntry =
                    row < listAnimationPreviousVisibleEntries.size() ? listAnimationPreviousVisibleEntries[row] : nullptr;
                if (targetEntry != nullptr) {
                    currentVisualEntries.push_back(targetEntry);
                } else if (outgoingEntry != nullptr && listEntryVisibilityAtPanelHeight(row, currentPanelHeight) > 0.0f) {
                    currentVisualEntries.push_back(outgoingEntry);
                } else {
                    currentVisualEntries.push_back(nullptr);
                }
            }
        }

        listAnimationStart = std::chrono::steady_clock::now();
        listAnimationStartVisibleCount = currentVisibleCount;
        listAnimationTargetVisibleCount = std::min(visibleEntries.size(), maxVisibleDesktopEntries);
        listAnimationStartPanelY = currentPanelY;
        listAnimationTargetPanelY = panel.y;
        listAnimationStartPanelHeight = currentPanelHeight;
        listAnimationTargetPanelHeight = panel.height;
        listAnimationPreviousVisibleEntries = hasPanelAnimationTarget ? std::move(currentVisualEntries) : lastAnimatedVisibleEntries;
        lastAnimatedVisibleEntries = std::move(currentVisibleEntries);
    }

    ui::Rect renderedPanel = panel;
    if (listPopulationAnimationActive()) {
        renderedPanel.y = animatedPanelY();
        renderedPanel.height = animatedPanelHeight();
    }

    canvas.box(renderedPanel, {.fill = panelFill, .border = panelBorder, .borderWidth = 1.0f});

    const ui::Rect textField{
        renderedPanel.x + panelPadding,
        renderedPanel.y + panelPadding,
        renderedPanel.width - panelPadding * 2.0f,
        textFieldHeight,
    };
    canvas.textField(
        textField,
        textFieldValue,
        true,
        {
            .box = {.fill = textFieldFill, .borderWidth = 0.0f},
            .placeholder = textFieldPlaceholderStyle,
            .text = textFieldText,
            .selection = config().colours.text_selection,
            .cursor = config().colours.cursor,
        },
        textCursorIndex,
        textSelectionAnchor,
        config().text.placeholder
    );

    struct VertexOpacityRange {
        size_t begin = 0;
        size_t end = 0;
        float opacity = 1.0f;
    };
    std::vector<VertexOpacityRange> listEntryOpacityRanges;

    const float listX = renderedPanel.x + panelPadding;
    const float listY = textField.y + textField.height + listTopGap;
    const float listWidth = renderedPanel.width - panelPadding * 2.0f;
    const bool listAnimating = listPopulationAnimationActive();
    const float rowStride = listStyle.itemHeight + listStyle.itemGap;
    const float multiLaunchProgress = multiLaunchModeProgress();
    if (lastAnimatedFirstVisibleDesktopEntryIndex != firstVisibleDesktopEntryIndex) {
        const float currentOffset = listScrollAnimationActive() ? animatedListScrollOffset() : 0.0f;
        const auto previousFirst = static_cast<int64_t>(lastAnimatedFirstVisibleDesktopEntryIndex);
        const auto nextFirst = static_cast<int64_t>(firstVisibleDesktopEntryIndex);
        const float requestedOffset = currentOffset + static_cast<float>(nextFirst - previousFirst) * rowStride;
        const float maxScrollAnimationOffset = rowStride * static_cast<float>(maxVisibleDesktopEntries);
        listScrollAnimationStartOffset = std::clamp(
            requestedOffset,
            -maxScrollAnimationOffset,
            maxScrollAnimationOffset
        );
        listScrollAnimationStart = std::chrono::steady_clock::now();
        lastAnimatedFirstVisibleDesktopEntryIndex = firstVisibleDesktopEntryIndex;
    }
    const float scrollOffset = listScrollAnimationActive() ? animatedListScrollOffset() : 0.0f;

    const auto finalRowY = [&](size_t row) {
        return listY + listStyle.padding + static_cast<float>(row) * rowStride;
    };
    const auto rowY = [&](size_t row) {
        return listY + listStyle.padding + static_cast<float>(row) * rowStride + scrollOffset;
    };
    const auto smoothStep = [](float progress) {
        progress = std::clamp(progress, 0.0f, 1.0f);
        return progress * progress * (3.0f - 2.0f * progress);
    };
    const auto listEdgeOpacity = [&](float y) {
        const float listTop = listY + listStyle.padding;
        const float listBottom = renderedPanel.y + renderedPanel.height - panelPadding - listStyle.padding;
        const float edgeFadeDistance = std::max(listEdgeFadeDistance, 1.0f);
        const float topOpacity = smoothStep((y + listStyle.itemHeight - listTop) / edgeFadeDistance);
        const float bottomOpacity = smoothStep((listBottom - y) / edgeFadeDistance);
        return std::min(topOpacity, bottomOpacity);
    };

    const float listTop = listY + listStyle.padding;
    const float listBottom = renderedPanel.y + renderedPanel.height - panelPadding - listStyle.padding;
    canvas.pushClip({
        listX + listStyle.padding,
        listTop,
        listWidth - listStyle.padding * 2.0f,
        std::max(listBottom - listTop, 0.0f),
    });

    const bool hasSelectedRow = selectedDesktopEntryIndex >= firstVisibleDesktopEntryIndex &&
                                selectedDesktopEntryIndex < firstVisibleDesktopEntryIndex + maxVisibleDesktopEntries &&
                                selectedDesktopEntryIndex < visibleDesktopEntryCount();
    const size_t selectedRow = hasSelectedRow ? selectedDesktopEntryIndex - firstVisibleDesktopEntryIndex : 0;
    if (hasSelectedRow) {
        const float targetY = finalRowY(selectedRow);
        if (lastAnimatedSelectedDesktopEntryIndex != selectedDesktopEntryIndex) {
            float startY = targetY;
            if (listScrollAnimationActive()) {
                startY = targetY;
            } else if (selectionHighlightAnimationActive()) {
                startY = animatedSelectionHighlightY();
            } else if (lastAnimatedSelectedDesktopEntryIndex >= firstVisibleDesktopEntryIndex &&
                       lastAnimatedSelectedDesktopEntryIndex < firstVisibleDesktopEntryIndex + maxVisibleDesktopEntries) {
                startY = finalRowY(lastAnimatedSelectedDesktopEntryIndex - firstVisibleDesktopEntryIndex);
            }
            selectionHighlightAnimationStartY = startY;
            selectionHighlightAnimationTargetY = targetY;
            selectionHighlightAnimationStart = std::chrono::steady_clock::now();
            lastAnimatedSelectedDesktopEntryIndex = selectedDesktopEntryIndex;
        } else if (!selectionHighlightAnimationActive()) {
            selectionHighlightAnimationStartY = targetY;
            selectionHighlightAnimationTargetY = targetY;
        }

        const float highlightTop = listY + listStyle.padding;
        const float highlightBottom = renderedPanel.y + renderedPanel.height - panelPadding - listStyle.itemHeight;
        const float rawHighlightY = listScrollAnimationActive()
            ? targetY
            : (selectionHighlightAnimationActive() ? animatedSelectionHighlightY() : targetY);
        const float highlightY = std::clamp(
            rawHighlightY,
            highlightTop,
            std::max(highlightTop, highlightBottom)
        );
        canvas.box(
            {listX + listStyle.padding, highlightY, listWidth - listStyle.padding * 2.0f, listStyle.itemHeight},
            {.fill = listStyle.selectedFill, .borderWidth = 0.0f}
        );
    }

    const auto drawEntry = [&](const DesktopEntry* entryPointer, float y, float opacity) {
        opacity *= listEdgeOpacity(y);
        if (entryPointer == nullptr || opacity <= 0.0f) {
            return;
        }

        const size_t entryVertexBegin = canvas.vertexCount();
        DesktopEntry& entry = *const_cast<DesktopEntry*>(entryPointer);
        if (!entry.iconLoaded) {
            entry.icon = desktop::loadIcon(entry.iconName);
            entry.iconLoaded = true;
        }

        const ui::Rect itemRect{
            listX + listStyle.padding,
            y,
            listWidth - listStyle.padding * 2.0f,
            listStyle.itemHeight,
        };

        const float rowInset = config().layout.row_horizontal_inset;
        float contentX = itemRect.x + rowInset;
        if (multiLaunchProgress > 0.0f) {
            const float markerY = itemRect.y + (itemRect.height - multiLaunchMarkerSize) * 0.5f;
            const float markerX = contentX - multiLaunchMarkerSlideOffset * (1.0f - multiLaunchProgress);
            const ui::Rect markerRect{markerX, markerY, multiLaunchMarkerSize, multiLaunchMarkerSize};
            canvas.box(
                markerRect,
                {
                    .fill = transparent,
                    .border = colorWithOpacity(multiLaunchMarkerBorder, multiLaunchProgress),
                    .borderWidth = 1.0f,
                }
            );
            if (isMultiLaunchEntrySelected(&entry)) {
                canvas.box(
                    {markerRect.x + 4.0f, markerRect.y + 4.0f, markerRect.width - 8.0f, markerRect.height - 8.0f},
                    {.fill = colorWithOpacity(multiLaunchMarkerFill, multiLaunchProgress), .borderWidth = 0.0f}
                );
            }
            contentX += (multiLaunchMarkerSize + multiLaunchMarkerTextGap) * multiLaunchProgress;
        }

        const float iconY = itemRect.y + (itemRect.height - desktopIconSize) * 0.5f;
        const ui::Rect iconRect{contentX, iconY, desktopIconSize, desktopIconSize};
        if (!entry.icon.pixels.empty()) {
            canvas.bitmap(iconRect, entry.icon);
        }

        const float textX = iconRect.x + iconRect.width + desktopIconTextGap;
        const float pinIconX = itemRect.x + itemRect.width - rowInset - desktopPinIconSize;
        const float textWidth = std::max(
            entry.pinned
                ? itemRect.x + itemRect.width - textX - desktopPinIconSize - desktopPinTextGap - rowInset
                : itemRect.x + itemRect.width - textX - rowInset,
            0.0f
        );
        drawHighlightedText(
            canvas,
            {
                textX,
                itemRect.y,
                textWidth,
                itemRect.height,
            },
            entry.name,
            entry.searchNameText,
            query,
            desktopEntryText
        );
        if (entry.pinned) {
            const float pinIconY = itemRect.y + (itemRect.height - desktopPinIconSize) * 0.5f;
            canvas.bitmap({pinIconX, pinIconY, desktopPinIconSize, desktopPinIconSize}, desktop::pinIcon());
        }

        const size_t entryVertexEnd = canvas.vertexCount();
        if (opacity < 1.0f) {
            listEntryOpacityRanges.push_back({
                .begin = entryVertexBegin,
                .end = entryVertexEnd,
                .opacity = opacity,
            });
        }
    };

    const auto drawEntryAtRow = [&](const DesktopEntry* entryPointer, size_t row, float opacity) {
        drawEntry(entryPointer, rowY(row), opacity);
    };

    const size_t transitionRowCount = listAnimating
        ? std::min(
              std::max(visibleEntries.size(), listAnimationPreviousVisibleEntries.size()),
              maxVisibleDesktopEntries
          )
        : std::min(visibleEntries.size(), maxVisibleDesktopEntries);

    if (listScrollAnimationActive()) {
        const std::vector<const DesktopEntry*>& filteredEntries = filteredDesktopEntries();
        const size_t scrollBufferRows =
            static_cast<size_t>(std::ceil(std::abs(scrollOffset) / rowStride)) + 1;
        const size_t firstBufferedIndex = firstVisibleDesktopEntryIndex > scrollBufferRows
            ? firstVisibleDesktopEntryIndex - scrollBufferRows
            : 0;
        const size_t lastBufferedIndex = std::min(
            filteredEntries.size(),
            firstVisibleDesktopEntryIndex + maxVisibleDesktopEntries + scrollBufferRows
        );
        for (size_t entryIndex = firstBufferedIndex; entryIndex < lastBufferedIndex; ++entryIndex) {
            const auto relativeRow = static_cast<int64_t>(entryIndex) -
                                     static_cast<int64_t>(firstVisibleDesktopEntryIndex);
            const float y = finalRowY(0) + static_cast<float>(relativeRow) * rowStride + scrollOffset;
            const float heightOpacity = listAnimating
                ? listEntryVisibilityAtPanelHeight(
                      static_cast<size_t>(std::max(
                          static_cast<int>(std::floor((y - finalRowY(0)) / rowStride)),
                          0
                      )),
                      renderedPanel.height
                  )
                : 1.0f;
            drawEntry(filteredEntries[entryIndex], y, heightOpacity);
        }
    } else {
        for (size_t row = 0; row < transitionRowCount; ++row) {
            const DesktopEntry* currentEntry = row < visibleEntries.size() ? visibleEntries[row] : nullptr;
            const DesktopEntry* previousEntry =
                listAnimating && row < listAnimationPreviousVisibleEntries.size()
                    ? listAnimationPreviousVisibleEntries[row]
                    : nullptr;
            if (!listAnimating) {
                drawEntryAtRow(currentEntry, row, 1.0f);
                continue;
            }

            if (previousEntry == currentEntry) {
                drawEntryAtRow(currentEntry, row, listEntryVisibilityAtPanelHeight(row, renderedPanel.height));
                continue;
            }

            if (previousEntry != nullptr && currentEntry != nullptr) {
                drawEntryAtRow(currentEntry, row, 1.0f);
                continue;
            }

            if (previousEntry != nullptr) {
                drawEntryAtRow(previousEntry, row, listEntryVisibilityAtPanelHeight(row, renderedPanel.height));
                continue;
            }

            drawEntryAtRow(currentEntry, row, listEntryVisibilityAtPanelHeight(row, renderedPanel.height));
        }
    }
    canvas.popClip();

    uiVertices = canvas.takeVertices();

    const bool premultipliedSwapchain =
        swapchainCompositeAlpha == VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR ||
        swapchainCompositeAlpha == VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    const auto applyVertexOpacity = [&](ui::Vertex& vertex, float opacity) {
        if (premultipliedSwapchain) {
            vertex.color.a *= opacity;
        } else {
            vertex.color = colorWithOpacity(vertex.color, opacity);
        }
    };

    for (const VertexOpacityRange& range : listEntryOpacityRanges) {
        const size_t end = std::min(range.end, uiVertices.size());
        for (size_t index = range.begin; index < end; ++index) {
            applyVertexOpacity(uiVertices[index], range.opacity);
        }
    }

    const float fadeProgress = mainMenuFadeProgress();
    const float slideProgress = mainMenuSlideProgress();
    if (fadeProgress < 1.0f || slideProgress < 1.0f) {
        const float opacity = fadeProgress;
        const float yOffset = (1.0f - slideProgress) * mainMenuAnimationOffsetPixels * 2.0f /
                              std::max(static_cast<float>(swapchainExtent.height), 1.0f);
        for (ui::Vertex& vertex : uiVertices) {
            vertex.position.y += yOffset;
            applyVertexOpacity(vertex, opacity);
        }
    }

    const float closeOpacity = closeFadeOutOpacity();
    if (closeOpacity < 1.0f) {
        for (ui::Vertex& vertex : uiVertices) {
            applyVertexOpacity(vertex, closeOpacity);
        }
    }

    if (premultipliedSwapchain) {
        for (ui::Vertex& vertex : uiVertices) {
            vertex.color = premultipliedColor(vertex.color);
        }
    }
}

void App::dispatchWaylandEvents(int timeoutMilliseconds)
{
    handleKeyboardRepeat();

    if (wl_display_dispatch_pending(display) == -1) {
        running = false;
        return;
    }
    if (!running) {
        return;
    }

    while (wl_display_prepare_read(display) != 0) {
        if (wl_display_dispatch_pending(display) == -1) {
            running = false;
            return;
        }
    }

    wl_display_flush(display);

    std::array<pollfd, 2> polls{};
    nfds_t pollCount = 1;
    polls[0].fd = wl_display_get_fd(display);
    polls[0].events = POLLIN;
    if (keyboardRepeatTimerFd != -1) {
        polls[1].fd = keyboardRepeatTimerFd;
        polls[1].events = POLLIN;
        pollCount = 2;
    }

    const int pollResult = poll(polls.data(), pollCount, uiDirty ? 0 : timeoutMilliseconds);
    if (pollResult <= 0) {
        wl_display_cancel_read(display);
        return;
    }

    if (pollResult > 0 && pollCount > 1 && (polls[1].revents & POLLIN) != 0) {
        handleKeyboardRepeat();
    }

    if ((polls[0].revents & POLLIN) != 0) {
        if (wl_display_read_events(display) == -1) {
            running = false;
            return;
        }
    } else {
        wl_display_cancel_read(display);
    }

    if (wl_display_dispatch_pending(display) == -1) {
        running = false;
        return;
    }

    wl_display_flush(display);
}

} // namespace bifrost
