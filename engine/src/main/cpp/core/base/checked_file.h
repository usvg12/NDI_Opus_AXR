#pragma once

#include <string>
#include <vector>

namespace lp {

/// Replaces a file in one step, so that nobody ever sees half of it. Several threads may do so at the same moment.
bool saveChecked(const std::string& path, const std::vector<char>& data);

/// What saveChecked() has written. Empty if there is no such file, or if it has been damaged since.
std::vector<char> loadChecked(const std::string& path);

}  // namespace lp
