
// -----       LINUX fs       -----
// ----- filesystem_linux.cpp -----

#include "platform/include/filesystem.h"

#if !defined(__linux__)
#error "filesystem_linux.cpp targets Linux only!"
#endif

#include <fstream>
#include <cstring>
#include <system_error>
#include <limits>

namespace umi
{
    namespace fs
    {

        // 1. Read raw binary data
        std::optional<std::vector<uint8_t>> read_binary(
            const std::filesystem::path &file_path)
        {
            std::ifstream file(file_path, std::ios::binary | std::ios::ate);

            if (!file.is_open())
                return std::nullopt;

            const std::streampos end = file.tellg();

            if (end < 0)
                return std::nullopt;

            const auto file_size = static_cast<uintmax_t>(end);

            if (file_size > std::numeric_limits<size_t>::max() ||
                file_size > static_cast<uintmax_t>(
                                std::numeric_limits<std::streamsize>::max()))
            {
                return std::nullopt;
            }

            std::vector<uint8_t> buffer(
                static_cast<size_t>(file_size));

            file.seekg(0, std::ios::beg);

            if (!file)
                return std::nullopt;

            if (!buffer.empty())
            {
                file.read(
                    reinterpret_cast<char *>(buffer.data()),
                    static_cast<std::streamsize>(buffer.size()));

                if (!file || file.gcount() !=
                                 static_cast<std::streamsize>(buffer.size()))
                {
                    return std::nullopt;
                }
            }

            return buffer;
        }

        // 2. Write binary data
        bool write_binary(
            const std::filesystem::path &file_path,
            const std::vector<uint8_t> &data)
        {
            if (file_path.has_parent_path())
            {
                std::error_code ec;

                std::filesystem::create_directories(
                    file_path.parent_path(), ec);

                if (ec)
                    return false;
            }

            std::ofstream file(
                file_path,
                std::ios::binary | std::ios::trunc);

            if (!file.is_open())
                return false;

            if (!data.empty())
            {
                file.write(
                    reinterpret_cast<const char *>(data.data()),
                    static_cast<std::streamsize>(data.size()));
            }

            return file.good();
        }

        // 3. Read UTF-16 text (LE / BE)
        std::optional<std::u16string> read_text_utf16(
            const std::filesystem::path &file_path)
        {
            auto raw_opt = read_binary(file_path);

            if (!raw_opt.has_value())
                return std::nullopt;

            const auto &raw = raw_opt.value();

            if (raw.empty())
                return u"";

            if (raw.size() % 2 != 0)
                return std::nullopt;

            size_t offset = 0;
            bool is_big_endian = false;

            // Detect BOM
            if (raw.size() >= 2)
            {
                if (raw[0] == 0xFF && raw[1] == 0xFE)
                {
                    offset = 2;
                }
                else if (raw[0] == 0xFE && raw[1] == 0xFF)
                {
                    offset = 2;
                    is_big_endian = true;
                }
            }

            const size_t char_count =
                (raw.size() - offset) / 2;

            std::u16string result;
            result.resize(char_count);

            for (size_t i = 0; i < char_count; ++i)
            {
                const uint8_t b1 = raw[offset + i * 2];
                const uint8_t b2 = raw[offset + i * 2 + 1];

                if (is_big_endian)
                {
                    result[i] = static_cast<char16_t>(
                        (b1 << 8) | b2);
                }
                else
                {
                    result[i] = static_cast<char16_t>(
                        b1 | (b2 << 8));
                }
            }

            return result;
        }

        // 4. Write UTF-16 LE text
        bool write_text_utf16(
            const std::filesystem::path &file_path,
            const std::u16string &text,
            bool include_bom)
        {
            if (file_path.has_parent_path())
            {
                std::error_code ec;

                std::filesystem::create_directories(
                    file_path.parent_path(), ec);

                if (ec)
                    return false;
            }

            std::ofstream file(
                file_path,
                std::ios::binary | std::ios::trunc);

            if (!file.is_open())
                return false;

            // UTF-16 LE BOM
            if (include_bom)
            {
                const uint8_t bom[] = {0xFF, 0xFE};

                file.write(
                    reinterpret_cast<const char *>(bom),
                    sizeof(bom));

                if (!file)
                    return false;
            }

            // Write explicitly in little-endian format
            for (const char16_t ch : text)
            {
                const uint8_t bytes[] = {
                    static_cast<uint8_t>(ch & 0xFF),
                    static_cast<uint8_t>((ch >> 8) & 0xFF)};

                file.write(
                    reinterpret_cast<const char *>(bytes),
                    sizeof(bytes));

                if (!file)
                    return false;
            }

            return file.good();
        }

        // 5. Check whether a regular file exists
        bool exists(const std::filesystem::path &file_path)
        {
            std::error_code ec;

            return std::filesystem::is_regular_file(
                file_path, ec);
        }

    } // namespace fs
} // namespace umi
