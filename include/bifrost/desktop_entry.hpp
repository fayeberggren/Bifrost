#pragma once

#include "bifrost/ui.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bifrost {

struct DesktopEntry {
    std::string name;
    std::string iconName;
    std::string execCommand;
    std::string workingDirectory;
    bool runsInTerminal = false;
    std::string searchText;
    std::string searchAcronym;
    std::string searchNameText;
    std::string searchNameAcronym;
    ui::Bitmap icon;
    bool iconLoaded = false;
    bool pinned = false;
    int pinOrder = -1;
    double rankingScore = 0.0;
    int64_t rankingUpdatedAt = 0;
};

namespace desktop {

[[nodiscard]] std::string searchAcronym(std::string_view value);
[[nodiscard]] std::string normalizeSearchText(std::string_view value);
[[nodiscard]] std::vector<DesktopEntry> loadEntries();
[[nodiscard]] ui::Bitmap loadIcon(std::string_view iconName);
[[nodiscard]] const ui::Bitmap& pinIcon();
void execTerminalCommand(std::string_view command);

} // namespace desktop
} // namespace bifrost
