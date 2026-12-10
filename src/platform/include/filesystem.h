// ----- basic filesystem module ----- 
// -----      filesystem.h       -----

#pragma once

#include <vector>
#include <optional>
#include <string>
#include <filesystem>
#include <cstdint>

namespace umi 
{

namespace fs
{

  std::optional<std::vector<uint8_t>> read_binary      (const std::filesystem::path& file_path);
  
  bool                                write_binary     (const std::filesystem::path& file_path, const std::vector<uint8_t>& data);
  
  std::optional<std::u16string>       read_text_utf16  (const std::filesystem::path& file_path);
  
  bool                                write_text_utf16 (const std::filesystem::path& file_path, const std::u16string& text, bool include_bom = true);
  
  bool                                exists           (const std::filesystem::path& file_path);

}  // fs

}  // umi
