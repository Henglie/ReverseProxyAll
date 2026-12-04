#pragma once

#include <filesystem>
#include <string>

namespace rpa::win {

// Sends a file or directory to the Windows Recycle Bin (FOF_ALLOWUNDO).
// Never performs permanent hard deletion.
bool SendToRecycleBin(const std::filesystem::path& path, std::string* err = nullptr);

}  // namespace rpa::win
