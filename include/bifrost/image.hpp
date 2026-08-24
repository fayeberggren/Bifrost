#pragma once

#include "bifrost/ui.hpp"

#include <cstdint>
#include <filesystem>
#include <string_view>

namespace bifrost::image {

[[nodiscard]] ui::Bitmap load(const std::filesystem::path& path, uint32_t maximumSize);
[[nodiscard]] ui::Bitmap renderSvg(std::string_view source, uint32_t size);

} // namespace bifrost::image
