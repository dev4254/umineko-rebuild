#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace umi
{
    class preprocessor
    {
    public:
        void clear();

        // sets the base directory in which #include will search for included files
        void set_include_dir(std::filesystem::path dir) { m_include_dir = std::move(dir); }
        const std::filesystem::path &include_dir() const { return m_include_dir; }

        // processes the source text of the script: #include, #ifdef / #endif, #define NAME VALUE, #change and #locale
        std::u16string process(std::u16string_view source, const std::filesystem::path &current_file = {});

        const std::unordered_map<std::u16string, std::u16string> &defines() const { return m_defines; }
        void set_defines(std::unordered_map<std::u16string, std::u16string> defs) { m_defines = std::move(defs); }

        const std::vector<std::pair<std::u16string, std::u16string>> &changes() const { return m_changes; }
        void set_changes(std::vector<std::pair<std::u16string, std::u16string>> chg) { m_changes = std::move(chg); }

    private:
        struct cond_frame
        {
            bool parent_active = true;
            bool branch_taken = false;
            bool current_active = true;
        };

        static bool parse_paren_two_args(std::u16string_view sv, std::u16string &out_first, std::u16string &out_second);
        std::u16string apply_locale_merge(const std::filesystem::path &loc_path, const std::filesystem::path &script_path) const;

        static bool is_valid_ident(std::u16string_view name);
        static bool is_ident_char(char16_t ch);
        static std::u16string_view strip_comment_and_trim(std::u16string_view sv);
        static std::u16string merge_adjacent_quotes(std::u16string_view sv);
        static bool parse_two_args(std::u16string_view sv, std::u16string &out_first, std::u16string &out_second);
        static std::string u16_to_utf8_path(std::u16string_view sv);
        static std::u16string utf8_to_u16_path(std::string_view sv);

        std::filesystem::path resolve_include_path(std::u16string_view raw_target, const std::filesystem::path &current_file) const;
        std::u16string load_file_u16(const std::filesystem::path &path) const;

        bool is_currently_active() const;
        std::u16string expand_defines_only(std::u16string_view line) const;
        std::u16string apply_changes(std::u16string_view line) const;
        std::u16string expand_line(std::u16string_view line) const;

        std::filesystem::path m_include_dir;
        std::unordered_set<std::string> m_active_includes;

        std::unordered_map<std::u16string, std::u16string> m_defines;
        std::vector<std::pair<std::u16string, std::u16string>> m_changes;
        std::vector<cond_frame> m_cond_stack;
    };

} // namespace umi
