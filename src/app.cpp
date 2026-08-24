#include "bifrost/app.hpp"

#include "bifrost/config.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>
#include <unistd.h>

namespace bifrost {
namespace {

const size_t maxVisibleDesktopEntries = config().layout.max_visible_entries;

} // namespace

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

} // namespace bifrost
