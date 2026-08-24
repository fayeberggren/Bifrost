#include "bifrost/app.hpp"

#include "bifrost/config.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <sstream>
#include <string>
#include <unordered_map>

namespace bifrost {
namespace {

const size_t maxVisibleDesktopEntries = config().layout.max_visible_entries;
constexpr double desktopEntryRankingHalfLifeSeconds = 14.0 * 24.0 * 60.0 * 60.0;
constexpr double desktopEntryRankingEpsilon = 0.0001;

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


} // namespace


void App::loadDesktopEntries()
{
    desktopEntries = desktop::loadEntries();
    invalidateDesktopEntryOrder();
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
    const std::string query = desktop::normalizeSearchText(textFieldValue);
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

} // namespace bifrost
