#pragma once

#include "bifrost/ui.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>

namespace bifrost::icon_cache {

[[nodiscard]] std::optional<ui::Bitmap> load(
    const std::filesystem::path& sourcePath,
    uint32_t requestedSize
);
void store(
    const std::filesystem::path& sourcePath,
    uint32_t requestedSize,
    const ui::Bitmap& bitmap
);

} // namespace bifrost::icon_cache
