// -----       WIN32 fs       -----
// ----- filesystem_win32.cpp -----
// code written by AI! 

#include "platform/include/filesystem.h"

#if !defined(_WIN32) || !defined(_M_X64)
    #error "filesystem_win32.cpp targets Windows x86_64 only!"
#endif

#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
    #define NOMINMAX
#endif
#include <windows.h>

#include <cstring>
#include <filesystem>
#include <limits>

namespace umi
{

namespace fs
{

namespace
{
    // RAII wrapper for Win32 HANDLE to prevent resource leaks
    class scoped_handle
    {
    public:
        explicit scoped_handle(HANDLE handle) noexcept
            : m_handle(handle)
        {
        }

        ~scoped_handle() noexcept
        {
            if (is_valid())
            {
                ::CloseHandle(m_handle);
            }
        }

        scoped_handle(const scoped_handle&) = delete;
        scoped_handle& operator=(const scoped_handle&) = delete;

        [[nodiscard]] bool is_valid() const noexcept
        {
            return m_handle != nullptr && m_handle != INVALID_HANDLE_VALUE;
        }

        [[nodiscard]] HANDLE get() const noexcept
        {
            return m_handle;
        }

    private:
        HANDLE m_handle;
    };
}

// 1. Read raw binary data via Win32 API
std::optional<std::vector<uint8_t>> read_binary(const std::filesystem::path& file_path)
{
    scoped_handle file(::CreateFileW(
        file_path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr
    ));

    if (!file.is_valid())
    {
        return std::nullopt;
    }

    LARGE_INTEGER file_size{};
    if (!::GetFileSizeEx(file.get(), &file_size) || file_size.QuadPart < 0)
    {
        return std::nullopt;
    }

    const uint64_t total_bytes = static_cast<uint64_t>(file_size.QuadPart);
    std::vector<uint8_t> buffer(static_cast<size_t>(total_bytes));

    uint64_t total_read = 0;
    while (total_read < total_bytes)
    {
        const uint64_t remaining = total_bytes - total_read;
        const DWORD chunk_size = (remaining > static_cast<uint64_t>(std::numeric_limits<DWORD>::max()))
            ? std::numeric_limits<DWORD>::max()
            : static_cast<DWORD>(remaining);

        DWORD bytes_read = 0;
        if (!::ReadFile(file.get(), buffer.data() + total_read, chunk_size, &bytes_read, nullptr))
        {
            return std::nullopt;
        }

        if (bytes_read == 0)
        {
            break;
        }

        total_read += bytes_read;
    }

    if (total_read != total_bytes)
    {
        return std::nullopt;
    }

    return buffer;
}

// 2. Write dynamic binary vector via Win32 API
bool write_binary(const std::filesystem::path& file_path, const std::vector<uint8_t>& data)
{
    if (file_path.has_parent_path())
    {
        std::error_code ec;
        std::filesystem::create_directories(file_path.parent_path(), ec);
    }

    scoped_handle file(::CreateFileW(
        file_path.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    ));

    if (!file.is_valid())
    {
        return false;
    }

    const uint64_t total_bytes = data.size();
    uint64_t total_written = 0;

    while (total_written < total_bytes)
    {
        const uint64_t remaining = total_bytes - total_written;
        const DWORD chunk_size = (remaining > static_cast<uint64_t>(std::numeric_limits<DWORD>::max()))
            ? std::numeric_limits<DWORD>::max()
            : static_cast<DWORD>(remaining);

        DWORD bytes_written = 0;
        if (!::WriteFile(file.get(), data.data() + total_written, chunk_size, &bytes_written, nullptr))
        {
            return false;
        }

        if (bytes_written == 0)
        {
            return false;
        }

        total_written += bytes_written;
    }

    return true;
}

// 3. Read 2-byte text (UTF-16 LE / BE)
std::optional<std::u16string> read_text_utf16(const std::filesystem::path& file_path)
{
    auto raw_opt = read_binary(file_path);
    if (!raw_opt.has_value())
    {
        return std::nullopt;
    }

    const std::vector<uint8_t>& raw = raw_opt.value();
    if (raw.empty())
    {
        return u"";
    }

    if (raw.size() % sizeof(char16_t) != 0)
    {
        return std::nullopt;
    }

    size_t offset = 0;
    bool is_big_endian = false;

    if (raw.size() >= 2)
    {
        if (raw[0] == 0xFF && raw[1] == 0xFE)
        {
            offset = 2; // UTF-16 LE (Native on x86_64)
        }
        else if (raw[0] == 0xFE && raw[1] == 0xFF)
        {
            offset = 2; // UTF-16 BE
            is_big_endian = true;
        }
    }

    const size_t char_count = (raw.size() - offset) / sizeof(char16_t);
    std::u16string result(char_count, u'\0');

    if (char_count > 0)
    {
        std::memcpy(result.data(), raw.data() + offset, char_count * sizeof(char16_t));

        if (is_big_endian)
        {
            for (char16_t& ch : result)
            {
                ch = static_cast<char16_t>((ch >> 8) | (ch << 8));
            }
        }
    }

    return result;
}

// 4. Write 2-byte text (UTF-16 LE) directly without intermediate buffer copies
bool write_text_utf16(const std::filesystem::path& file_path, const std::u16string& text, bool include_bom)
{
    if (file_path.has_parent_path())
    {
        std::error_code ec;
        std::filesystem::create_directories(file_path.parent_path(), ec);
    }

    scoped_handle file(::CreateFileW(
        file_path.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    ));

    if (!file.is_valid())
    {
        return false;
    }

    if (include_bom)
    {
        const uint8_t bom[2] = { 0xFF, 0xFE };
        DWORD bom_written = 0;
        if (!::WriteFile(file.get(), bom, sizeof(bom), &bom_written, nullptr) || bom_written != sizeof(bom))
        {
            return false;
        }
    }

    const uint64_t total_bytes = text.size() * sizeof(char16_t);
    const uint8_t* raw_ptr = reinterpret_cast<const uint8_t*>(text.data());
    uint64_t total_written = 0;

    while (total_written < total_bytes)
    {
        const uint64_t remaining = total_bytes - total_written;
        const DWORD chunk_size = (remaining > static_cast<uint64_t>(std::numeric_limits<DWORD>::max()))
            ? std::numeric_limits<DWORD>::max()
            : static_cast<DWORD>(remaining);

        DWORD bytes_written = 0;
        if (!::WriteFile(file.get(), raw_ptr + total_written, chunk_size, &bytes_written, nullptr))
        {
            return false;
        }

        if (bytes_written == 0)
        {
            return false;
        }

        total_written += bytes_written;
    }

    return true;
}

// 5. Fast Win32 existence check
bool exists(const std::filesystem::path& file_path)
{
    const DWORD attrs = ::GetFileAttributesW(file_path.c_str());
    return (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

} // fs

} // umi
