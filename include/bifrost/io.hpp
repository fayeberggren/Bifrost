#pragma once

#include <string>
#include <vector>

namespace bifrost {

[[nodiscard]] std::vector<char> readFile(const std::string& path);

} // namespace bifrost
