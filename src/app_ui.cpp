#include "bifrost/app.hpp"

#include "bifrost/config.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace bifrost {
namespace {

const AnimationConfig& animationSettings()
{
    return config().animation;
}

const ColourConfig& colourSettings()
{
    return config().colours;
}

const LayoutConfig& layoutSettings()
{
    return config().layout;
}

const TextConfig& textSettings()
{
    return config().text;
}

size_t maxVisibleDesktopEntries()
{
    return config().layout.max_visible_entries;
}

ui::Color transparentPanelFill()
{
    ui::Color color = colourSettings().panel_fill;
    color.a = 0.0f;
    return color;
}

ui::TextStyle textFieldPlaceholderStyle()
{
    return {.color = colourSettings().placeholder, .size = textSettings().text_field_size};
}

ui::TextStyle textFieldTextStyle()
{
    return {.color = colourSettings().text, .size = textSettings().text_field_size};
}

ui::TextStyle desktopEntryTextStyle()
{
    return {.color = colourSettings().text, .size = textSettings().entry_size};
}

ui::Color colorWithOpacity(ui::Color color, float opacity)
{
    color.r *= opacity;
    color.g *= opacity;
    color.b *= opacity;
    color.a *= opacity;
    return color;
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
           std::chrono::steady_clock::now() - start < duration + animationSettings().frame_timeout;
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
                    {.fill = colourSettings().match_highlight, .borderWidth = 0.0f}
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
                            {.fill = colourSettings().match_highlight, .borderWidth = 0.0f}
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
        .selectedFill = config().colours.selected_fill,
        .padding = config().layout.list_padding,
        .itemHeight = config().layout.list_item_height,
        .itemGap = config().layout.list_item_gap,
    };
}

} // namespace

float App::backgroundTintFadeProgress() const
{
    return smoothAnimationProgress(backgroundTintFadeStart, animationSettings().background_tint_duration);
}

bool App::backgroundTintFadeActive() const
{
    return animationActive(backgroundTintFadeStart, animationSettings().background_tint_duration);
}

float App::closeFadeOutProgress() const
{
    if (!closing) {
        return 0.0f;
    }

    return animationProgress(closeFadeOutStart, animationSettings().close_duration);
}

float App::closeFadeOutOpacity() const
{
    return 1.0f - closeFadeOutProgress();
}

bool App::closeFadeOutActive() const
{
    return closing && animationActive(closeFadeOutStart, animationSettings().close_duration);
}

float App::mainMenuFadeProgress() const
{
    return smoothAnimationProgress(mainMenuAnimationStart, animationSettings().open_fade_duration);
}

float App::mainMenuSlideProgress() const
{
    return smoothAnimationProgress(mainMenuAnimationStart, animationSettings().open_slide_duration);
}

float App::listPopulationProgress() const
{
    return smoothAnimationProgress(listAnimationStart, animationSettings().list_duration);
}

bool App::listPopulationAnimationActive() const
{
    return animationActive(listAnimationStart, animationSettings().list_duration);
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
    const float progress = animationProgress(listScrollAnimationStart, animationSettings().scroll_duration);
    const float remaining = 1.0f - progress;
    return 1.0f - remaining * remaining * remaining;
}

bool App::listScrollAnimationActive() const
{
    return animationActive(listScrollAnimationStart, animationSettings().scroll_duration);
}

float App::animatedListScrollOffset() const
{
    return listScrollAnimationStartOffset * (1.0f - listScrollProgress());
}

bool App::selectionHighlightAnimationActive() const
{
    return animationActive(selectionHighlightAnimationStart, selectionHighlightAnimationDuration);
}

App::SelectionHighlightSample App::selectionHighlightSample() const
{
    const float progress = animationProgress(selectionHighlightAnimationStart, selectionHighlightAnimationDuration);
    if (progress >= 1.0f) {
        return {.y = selectionHighlightAnimationTargetY};
    }

    const float durationSeconds = std::chrono::duration<float>(selectionHighlightAnimationDuration).count();
    const float progressSquared = progress * progress;
    const float progressCubed = progressSquared * progress;
    const float startWeight = 2.0f * progressCubed - 3.0f * progressSquared + 1.0f;
    const float velocityWeight = progressCubed - 2.0f * progressSquared + progress;
    const float targetWeight = -2.0f * progressCubed + 3.0f * progressSquared;
    const float startVelocityDistance = selectionHighlightAnimationStartVelocity * durationSeconds;

    const float derivativeByProgress =
        (6.0f * progressSquared - 6.0f * progress) * selectionHighlightAnimationStartY +
        (3.0f * progressSquared - 4.0f * progress + 1.0f) * startVelocityDistance +
        (-6.0f * progressSquared + 6.0f * progress) * selectionHighlightAnimationTargetY;

    return {
        .y = startWeight * selectionHighlightAnimationStartY +
             velocityWeight * startVelocityDistance +
             targetWeight * selectionHighlightAnimationTargetY,
        .velocity = derivativeByProgress / durationSeconds,
    };
}

float App::animatedSelectionHighlightY() const
{
    return selectionHighlightSample().y;
}

float App::multiLaunchModeProgress() const
{
    const float targetProgress = multiLaunchMode ? 1.0f : 0.0f;
    if (!multiLaunchModeAnimationActive()) {
        return targetProgress;
    }

    const float rawProgress = animationProgress(multiLaunchModeAnimationStart, animationSettings().multi_launch_duration);
    const float easedProgress = rawProgress * rawProgress * (3.0f - 2.0f * rawProgress);
    return multiLaunchModeAnimationStartProgress +
           (targetProgress - multiLaunchModeAnimationStartProgress) * easedProgress;
}

bool App::multiLaunchModeAnimationActive() const
{
    return animationActive(multiLaunchModeAnimationStart, animationSettings().multi_launch_duration);
}

bool App::mainMenuAnimationActive() const
{
    return animationActive(mainMenuAnimationStart, animationSettings().open_slide_duration);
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

ui::Rect App::textFieldRect() const
{
    const ui::Rect panel = panelRect(visibleDesktopEntryCount());

    return {
        panel.x + layoutSettings().panel_padding,
        panel.y + layoutSettings().panel_padding,
        panel.width - layoutSettings().panel_padding * 2.0f,
        layoutSettings().text_field_height,
    };
}

ui::Rect App::desktopListRect() const
{
    const size_t visibleCount = std::min(visibleDesktopEntryCount(), maxVisibleDesktopEntries());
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
        panel.x + layoutSettings().panel_padding,
        field.y + field.height + layoutSettings().list_top_gap,
        panel.width - layoutSettings().panel_padding * 2.0f,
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
    if (row >= maxVisibleDesktopEntries() || row >= count ||
        localY - static_cast<float>(row) * rowStride > listStyle.itemHeight) {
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
    const size_t cappedResultCount = std::min(visibleResultCount, maxVisibleDesktopEntries());
    const float listHeight = cappedResultCount == 0
        ? 0.0f
        : listStyle.padding * 2.0f +
              static_cast<float>(cappedResultCount) * listStyle.itemHeight +
              static_cast<float>(cappedResultCount - 1) * listStyle.itemGap;
    const float panelHeight =
        layoutSettings().panel_padding * 2.0f + layoutSettings().text_field_height + (cappedResultCount == 0 ? 0.0f : layoutSettings().list_top_gap + listHeight);
    const float panelWidth = static_cast<float>(swapchainExtent.width) * config().layout.panel_width_fraction;

    return {
        (static_cast<float>(swapchainExtent.width) - panelWidth) * 0.5f,
        (static_cast<float>(swapchainExtent.height) - panelHeight) * 0.5f,
        panelWidth,
        panelHeight,
    };
}

size_t App::textIndexAtPointer(float x) const
{
    const ui::Rect field = textFieldRect();
    const float visibleTextWidth = field.width - layoutSettings().text_field_horizontal_inset * 2.0f;
    const float scrollOffset = ui::textFieldScrollOffset(
        textFieldValue,
        textFieldTextStyle(),
        textCursorIndex,
        visibleTextWidth
    );
    return ui::textIndexAtOffset(
        textFieldValue,
        std::max(x - field.x - layoutSettings().text_field_horizontal_inset + scrollOffset, 0.0f),
        textFieldTextStyle()
    );
}

void App::rebuildUi()
{
    uiVertices.clear();
    clampDesktopNavigation();

    ui::Canvas canvas(
        static_cast<float>(swapchainExtent.width),
        static_cast<float>(swapchainExtent.height),
        textureAtlas,
        std::move(uiVertices)
    );
    ensureDesktopEntryCaches();
    const std::string& query = filteredDesktopEntryQuery;
    const ui::ListStyle listStyle = desktopListStyle();
    const auto listEntryVisibilityAtPanelHeight = [&](size_t row, float panelHeight) {
        const float entryBottom = layoutSettings().panel_padding + layoutSettings().text_field_height + layoutSettings().list_top_gap + listStyle.padding +
                                  static_cast<float>(row) * (listStyle.itemHeight + listStyle.itemGap) +
                                  listStyle.itemHeight;
        const float fadeDistance = std::max(layoutSettings().panel_padding + listStyle.padding, 1.0f);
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
                maxVisibleDesktopEntries()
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
        listAnimationTargetVisibleCount = std::min(visibleEntries.size(), maxVisibleDesktopEntries());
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

    canvas.box(renderedPanel, {.fill = colourSettings().panel_fill, .border = colourSettings().panel_border, .borderWidth = 1.0f});

    const ui::Rect textField{
        renderedPanel.x + layoutSettings().panel_padding,
        renderedPanel.y + layoutSettings().panel_padding,
        renderedPanel.width - layoutSettings().panel_padding * 2.0f,
        layoutSettings().text_field_height,
    };
    canvas.textField(
        textField,
        textFieldValue,
        true,
        {
            .box = {.fill = colourSettings().text_field_fill, .borderWidth = 0.0f},
            .placeholder = textFieldPlaceholderStyle(),
            .text = textFieldTextStyle(),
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

    const float listX = renderedPanel.x + layoutSettings().panel_padding;
    const float listY = textField.y + textField.height + layoutSettings().list_top_gap;
    const float listWidth = renderedPanel.width - layoutSettings().panel_padding * 2.0f;
    const bool listAnimating = listPopulationAnimationActive();
    const float rowStride = listStyle.itemHeight + listStyle.itemGap;
    const float multiLaunchProgress = multiLaunchModeProgress();
    if (lastAnimatedFirstVisibleDesktopEntryIndex != firstVisibleDesktopEntryIndex) {
        const float currentOffset = listScrollAnimationActive() ? animatedListScrollOffset() : 0.0f;
        const auto previousFirst = static_cast<int64_t>(lastAnimatedFirstVisibleDesktopEntryIndex);
        const auto nextFirst = static_cast<int64_t>(firstVisibleDesktopEntryIndex);
        const float requestedOffset = currentOffset + static_cast<float>(nextFirst - previousFirst) * rowStride;
        const float maxScrollAnimationOffset = rowStride * static_cast<float>(maxVisibleDesktopEntries());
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
        const float listBottom = renderedPanel.y + renderedPanel.height - layoutSettings().panel_padding - listStyle.padding;
        const float edgeFadeDistance = std::max(layoutSettings().list_edge_fade_distance, 1.0f);
        const float topOpacity = smoothStep((y + listStyle.itemHeight - listTop) / edgeFadeDistance);
        const float bottomOpacity = smoothStep((listBottom - y) / edgeFadeDistance);
        return std::min(topOpacity, bottomOpacity);
    };

    const float listTop = listY + listStyle.padding;
    const float listBottom = renderedPanel.y + renderedPanel.height - layoutSettings().panel_padding - listStyle.padding;
    canvas.pushClip({
        listX + listStyle.padding,
        listTop,
        listWidth - listStyle.padding * 2.0f,
        std::max(listBottom - listTop, 0.0f),
    });

    const bool hasSelectedRow = selectedDesktopEntryIndex >= firstVisibleDesktopEntryIndex &&
                                selectedDesktopEntryIndex < firstVisibleDesktopEntryIndex + maxVisibleDesktopEntries() &&
                                selectedDesktopEntryIndex < visibleDesktopEntryCount();
    const size_t selectedRow = hasSelectedRow ? selectedDesktopEntryIndex - firstVisibleDesktopEntryIndex : 0;
    if (hasSelectedRow) {
        const float targetY = finalRowY(selectedRow);
        if (lastAnimatedSelectedDesktopEntryIndex != selectedDesktopEntryIndex) {
            SelectionHighlightSample start = selectionHighlightSample();
            const auto retargetedAt = std::chrono::steady_clock::now();
            const auto configuredDuration = animationSettings().selection_duration;
            const float displacement = targetY - start.y;
            if (displacement == 0.0f || displacement * start.velocity < 0.0f) {
                start.velocity = 0.0f;
            }

            selectionHighlightAnimationDuration = configuredDuration;
            if (configuredDuration > std::chrono::milliseconds{0} && start.velocity != 0.0f) {
                // A cubic with zero velocity at the target stays monotonic while v0*T <= 3*distance.
                const float monotonicDurationSeconds = 3.0f * std::abs(displacement / start.velocity);
                const auto monotonicDuration = std::max(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::duration<float>{monotonicDurationSeconds}
                    ),
                    std::chrono::milliseconds{1}
                );
                selectionHighlightAnimationDuration = std::min(configuredDuration, monotonicDuration);
            }

            selectionHighlightAnimationStartY = start.y;
            selectionHighlightAnimationStartVelocity = start.velocity;
            selectionHighlightAnimationTargetY = targetY;
            selectionHighlightAnimationStart = retargetedAt;
            lastAnimatedSelectedDesktopEntryIndex = selectedDesktopEntryIndex;
        } else if (!selectionHighlightAnimationActive()) {
            selectionHighlightAnimationStartY = targetY;
            selectionHighlightAnimationStartVelocity = 0.0f;
            selectionHighlightAnimationTargetY = targetY;
        }

        const float highlightTop = listY + listStyle.padding;
        const float highlightBottom = renderedPanel.y + renderedPanel.height - layoutSettings().panel_padding - listStyle.itemHeight;
        const float rawHighlightY = selectionHighlightAnimationActive()
            ? animatedSelectionHighlightY()
            : targetY;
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
            const float markerY = itemRect.y + (itemRect.height - layoutSettings().multi_launch_marker_size) * 0.5f;
            const float markerX = contentX - layoutSettings().multi_launch_marker_slide_offset * (1.0f - multiLaunchProgress);
            const ui::Rect markerRect{markerX, markerY, layoutSettings().multi_launch_marker_size, layoutSettings().multi_launch_marker_size};
            canvas.box(
                markerRect,
                {
                    .fill = transparentPanelFill(),
                    .border = colorWithOpacity(colourSettings().multi_launch_border, multiLaunchProgress),
                    .borderWidth = 1.0f,
                }
            );
            if (isMultiLaunchEntrySelected(&entry)) {
                canvas.box(
                    {markerRect.x + 4.0f, markerRect.y + 4.0f, markerRect.width - 8.0f, markerRect.height - 8.0f},
                    {.fill = colorWithOpacity(colourSettings().multi_launch_fill, multiLaunchProgress), .borderWidth = 0.0f}
                );
            }
            contentX += (layoutSettings().multi_launch_marker_size + layoutSettings().multi_launch_marker_text_gap) * multiLaunchProgress;
        }

        const float iconY = itemRect.y + (itemRect.height - layoutSettings().desktop_icon_size) * 0.5f;
        const ui::Rect iconRect{contentX, iconY, layoutSettings().desktop_icon_size, layoutSettings().desktop_icon_size};
        if (!entry.icon.pixels.empty()) {
            canvas.bitmap(iconRect, entry.icon);
        }

        const float textX = iconRect.x + iconRect.width + layoutSettings().desktop_icon_text_gap;
        const float pinIconX = itemRect.x + itemRect.width - rowInset - layoutSettings().pin_icon_size;
        const float textWidth = std::max(
            entry.pinned
                ? itemRect.x + itemRect.width - textX - layoutSettings().pin_icon_size - layoutSettings().pin_icon_text_gap - rowInset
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
            desktopEntryTextStyle()
        );
        if (entry.pinned) {
            const float pinIconY = itemRect.y + (itemRect.height - layoutSettings().pin_icon_size) * 0.5f;
            canvas.bitmap({pinIconX, pinIconY, layoutSettings().pin_icon_size, layoutSettings().pin_icon_size}, desktop::pinIcon());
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
              maxVisibleDesktopEntries()
          )
        : std::min(visibleEntries.size(), maxVisibleDesktopEntries());

    if (listScrollAnimationActive()) {
        const std::vector<const DesktopEntry*>& filteredEntries = filteredDesktopEntries();
        const size_t scrollBufferRows =
            static_cast<size_t>(std::ceil(std::abs(scrollOffset) / rowStride)) + 1;
        const size_t firstBufferedIndex = firstVisibleDesktopEntryIndex > scrollBufferRows
            ? firstVisibleDesktopEntryIndex - scrollBufferRows
            : 0;
        const size_t lastBufferedIndex = std::min(
            filteredEntries.size(),
            firstVisibleDesktopEntryIndex + maxVisibleDesktopEntries() + scrollBufferRows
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
        const float yOffset = (1.0f - slideProgress) * animationSettings().open_offset_px * 2.0f /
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

}

} // namespace bifrost
