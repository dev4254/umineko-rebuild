#include "parser/prep.h"
#include "platform/include/filesystem.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>

namespace umi
{
    void preprocessor::clear()
    {
        m_defines.clear();
        m_changes.clear();
        m_cond_stack.clear();
        m_active_includes.clear();
    }

    bool preprocessor::is_ident_char(char16_t ch)
    {
        return (ch >= u'a' && ch <= u'z') ||
               (ch >= u'A' && ch <= u'Z') ||
               (ch >= u'0' && ch <= u'9') ||
               (ch == u'_');
    }

    bool preprocessor::parse_two_args(std::u16string_view sv, std::u16string &out_first, std::u16string &out_second)
    {
        size_t idx = 0;
        while (idx < sv.size() && (sv[idx] == u' ' || sv[idx] == u'\t'))
            ++idx;
        if (idx >= sv.size())
            return false;

        // read the first argument (one string literal in quotes or one identifier)
        const size_t first_start = idx;
        if (sv[idx] == u'"')
        {
            ++idx;
            while (idx < sv.size() && sv[idx] != u'"')
                ++idx;
            if (idx >= sv.size())
                return false;
            ++idx;
        }
        else
        {
            while (idx < sv.size() && sv[idx] != u' ' && sv[idx] != u'\t' && sv[idx] != u',')
                ++idx;
        }
        out_first.assign(sv.substr(first_start, idx - first_start));

        // omit spaces and an optional comma before the second argument
        while (idx < sv.size() && (sv[idx] == u' ' || sv[idx] == u'\t' || sv[idx] == u','))
            ++idx;
        if (idx >= sv.size())
            return false;

        // everything else until the end of the term is the second argument
        out_second.assign(strip_comment_and_trim(sv.substr(idx)));
        return !out_first.empty() && !out_second.empty();
    }

    bool preprocessor::is_valid_ident(std::u16string_view name)
    {
        if (name.empty())
            return false;
        const char16_t first = name[0];
        if (!((first >= u'a' && first <= u'z') || (first >= u'A' && first <= u'Z') || first == u'_'))
            return false;
        for (char16_t ch : name)
        {
            if (!is_ident_char(ch))
                return false;
        }
        return true;
    }

    bool preprocessor::is_currently_active() const
    {
        return m_cond_stack.empty() || m_cond_stack.back().current_active;
    }

    std::string preprocessor::u16_to_utf8_path(std::u16string_view sv)
    {
        std::string out;
        out.reserve(sv.size() * 2);
        for (size_t i = 0; i < sv.size(); ++i)
        {
            uint32_t cp = sv[i];
            if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < sv.size())
            {
                uint32_t low = sv[i + 1];
                if (low >= 0xDC00 && low <= 0xDFFF)
                {
                    cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                    ++i;
                }
            }
            if (cp <= 0x7F)
                out.push_back(static_cast<char>(cp));
            else if (cp <= 0x7FF)
            {
                out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            else if (cp <= 0xFFFF)
            {
                out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            else
            {
                out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
        }
        return out;
    }

    std::u16string preprocessor::utf8_to_u16_path(std::string_view sv)
    {
        std::u16string out;
        out.reserve(sv.size());
        size_t i = 0;
        while (i < sv.size())
        {
            uint32_t cp = 0;
            uint8_t c = static_cast<uint8_t>(sv[i]);
            if (c <= 0x7F)
            {
                cp = c;
                i += 1;
            }
            else if ((c & 0xE0) == 0xC0 && i + 1 < sv.size())
            {
                cp = ((c & 0x1F) << 6) | (static_cast<uint8_t>(sv[i + 1]) & 0x3F);
                i += 2;
            }
            else if ((c & 0xF0) == 0xE0 && i + 2 < sv.size())
            {
                cp = ((c & 0x0F) << 12) | ((static_cast<uint8_t>(sv[i + 1]) & 0x3F) << 6) | (static_cast<uint8_t>(sv[i + 2]) & 0x3F);
                i += 3;
            }
            else if ((c & 0xF8) == 0xF0 && i + 3 < sv.size())
            {
                cp = ((c & 0x07) << 18) | ((static_cast<uint8_t>(sv[i + 1]) & 0x3F) << 12) |
                     ((static_cast<uint8_t>(sv[i + 2]) & 0x3F) << 6) | (static_cast<uint8_t>(sv[i + 3]) & 0x3F);
                i += 4;
            }
            else
            {
                ++i;
                continue;
            }
            if (cp <= 0xFFFF)
                out.push_back(static_cast<char16_t>(cp));
            else
            {
                cp -= 0x10000;
                out.push_back(static_cast<char16_t>(0xD800 + ((cp >> 10) & 0x3FF)));
                out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
            }
        }
        return out;
    }

    std::filesystem::path preprocessor::resolve_include_path(
        std::u16string_view raw_target,
        const std::filesystem::path &current_file) const
    {
        std::u16string_view clean = strip_comment_and_trim(raw_target);
        if (clean.size() >= 2 &&
            ((clean.front() == u'"' && clean.back() == u'"') ||
             (clean.front() == u'<' && clean.back() == u'>')))
        {
            clean = clean.substr(1, clean.size() - 2);
        }
        if (clean.empty())
            return {};

        const std::filesystem::path rel(u16_to_utf8_path(clean));
        if (rel.is_absolute() && umi::fs::exists(rel))
            return rel;

        if (!m_include_dir.empty())
        {
            const auto candidate = m_include_dir / rel;
            if (umi::fs::exists(candidate))
                return candidate;
        }

        if (!current_file.empty() && current_file.has_parent_path())
        {
            const auto candidate = current_file.parent_path() / rel;
            if (umi::fs::exists(candidate))
                return candidate;
        }

        if (umi::fs::exists(rel))
            return rel;

        return {};
    }

    std::u16string preprocessor::load_file_u16(const std::filesystem::path &path) const
    {
        auto bin = umi::fs::read_binary(path);
        if (!bin || bin->empty())
            return {};

        const auto &bytes = *bin;
        if (bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE)
        {
            std::u16string u16;
            u16.reserve((bytes.size() - 2) / 2);
            for (size_t i = 2; i + 1 < bytes.size(); i += 2)
                u16.push_back(static_cast<char16_t>(bytes[i] | (bytes[i + 1] << 8)));
            return u16;
        }

        size_t offset = (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) ? 3 : 0;
        std::string_view utf8_view(reinterpret_cast<const char *>(bytes.data() + offset), bytes.size() - offset);
        return utf8_to_u16_path(utf8_view);
    }

    std::u16string_view preprocessor::strip_comment_and_trim(std::u16string_view sv)
    {
        bool in_q = false;
        bool in_bt = false;
        for (size_t i = 0; i < sv.size(); ++i)
        {
            if (sv[i] == u'"' && !in_bt)
                in_q = !in_q;
            else if (sv[i] == u'`' && !in_q)
                in_bt = !in_bt;
            else if (!in_q && !in_bt && sv[i] == u';')
            {
                sv = sv.substr(0, i);
                break;
            }
        }
        while (!sv.empty() && (sv.front() == u' ' || sv.front() == u'\t'))
            sv.remove_prefix(1);
        while (!sv.empty() && (sv.back() == u' ' || sv.back() == u'\t'))
            sv.remove_suffix(1);
        return sv;
    }

    std::u16string preprocessor::merge_adjacent_quotes(std::u16string_view sv)
    {
        std::u16string out;
        out.reserve(sv.size());

        bool in_q = false;
        bool in_bt = false;
        size_t i = 0;

        while (i < sv.size())
        {
            const char16_t ch = sv[i];
            if (!in_q && !in_bt && ch == u';')
            {
                out.append(sv.substr(i));
                break;
            }
            if (ch == u'`' && !in_q)
            {
                in_bt = !in_bt;
                out.push_back(ch);
                ++i;
                continue;
            }
            if (ch == u'"' && !in_bt)
            {
                if (in_q)
                {
                    size_t look = i + 1;
                    while (look < sv.size() && (sv[look] == u' ' || sv[look] == u'\t'))
                        ++look;
                    if (look < sv.size() && sv[look] == u'"')
                    {
                        i = look + 1;
                        continue;
                    }
                }
                in_q = !in_q;
                out.push_back(ch);
                ++i;
                continue;
            }
            out.push_back(ch);
            ++i;
        }
        return out;
    }

    bool preprocessor::parse_paren_two_args(std::u16string_view sv, std::u16string &out_first, std::u16string &out_second)
    {
        auto read_group = [&](size_t &idx, std::u16string &dst) -> bool
        {
            while (idx < sv.size() && (sv[idx] == u' ' || sv[idx] == u'\t' || sv[idx] == u','))
                ++idx;
            if (idx >= sv.size() || sv[idx] != u'(')
                return false;
            ++idx; // skip '('
            const size_t start = idx;
            int depth = 1;
            bool in_q = false;
            while (idx < sv.size() && depth > 0)
            {
                if (sv[idx] == u'"')
                    in_q = !in_q;
                else if (!in_q)
                {
                    if (sv[idx] == u'(')
                        ++depth;
                    else if (sv[idx] == u')')
                        --depth;
                }
                if (depth > 0)
                    ++idx;
            }
            if (depth != 0)
                return false;
            dst.assign(strip_comment_and_trim(sv.substr(start, idx - start)));
            ++idx; // skip ')'
            return !dst.empty();
        };
        size_t pos = 0;
        return read_group(pos, out_first) && read_group(pos, out_second);
    }
    std::u16string preprocessor::apply_locale_merge(
        const std::filesystem::path &loc_path,
        const std::filesystem::path &script_path) const
    {
        const std::u16string loc_src = load_file_u16(loc_path);
        const std::u16string scr_src = load_file_u16(script_path);
        if (scr_src.empty())
        {
            std::cerr << "[LOCALE WARN] Script file is empty or not found: " << script_path << "\n";
            return {};
        }
        if (loc_src.empty())
        {
            std::cerr << "[LOCALE WARN] Locale file is empty or not found: " << loc_path << "\n";
            return scr_src;
        }
        // extract all the blocks ... from the localization file
        std::vector<std::u16string> loc_blocks;
        {
            std::vector<std::u16string> raw_blocks;
            size_t pos = 0;
            while (pos < loc_src.size())
            {
                size_t line_start = loc_src.rfind(u'\n', pos);
                line_start = (line_start == std::u16string::npos) ? 0 : line_start + 1;
                size_t first_non_ws = loc_src.find_first_not_of(u" \t\r", line_start);
                if (first_non_ws != std::u16string::npos && first_non_ws <= pos && loc_src[first_non_ws] == u';')
                {
                    size_t next_nl = loc_src.find(u'\n', first_non_ws);
                    if (next_nl == std::u16string::npos)
                        break;
                    pos = next_nl + 1;
                    continue;
                }
                const size_t open_tick = loc_src.find(char16_t(0x0060), pos);
                if (open_tick == std::u16string::npos)
                    break;
                const size_t close_tick = loc_src.find(char16_t(0x0060), open_tick + 1);
                if (close_tick == std::u16string::npos)
                    break;
                raw_blocks.emplace_back(loc_src.substr(open_tick + 1, close_tick - open_tick - 1));
                pos = close_tick + 1;
            }
            auto is_tag_only = [](std::u16string_view s) -> bool
            {
                size_t i = 0;
                bool has_tag = false;
                while (i < s.size())
                {
                    if (s[i] == u' ' || s[i] == u'\t' || s[i] == u'\r' || s[i] == u'\n')
                    {
                        ++i;
                        continue;
                    }
                    if (s[i] == u'{')
                    {
                        has_tag = true;
                        size_t close_b = s.find(u'}', i);
                        if (close_b != std::u16string::npos)
                        {
                            i = close_b + 1;
                            continue;
                        }
                        size_t last_colon = s.rfind(u':');
                        if (last_colon != std::u16string::npos && last_colon > i)
                        {
                            i = last_colon + 1;
                            continue;
                        }
                        return false;
                    }
                    if (s[i] == u'}' || s[i] == u'.' || s[i] == u'!')
                    {
                        ++i;
                        continue;
                    }
                    return false;
                }
                return has_tag;
            };
            std::u16string pending_prefix;
            for (auto &blk : raw_blocks)
            {
                if (is_tag_only(blk))
                {
                    if (!loc_blocks.empty() && blk.find(u'{') == std::u16string::npos)
                        loc_blocks.back() += blk;
                    else
                        pending_prefix += blk;
                }
                else
                {
                    if (!pending_prefix.empty())
                    {
                        loc_blocks.push_back(pending_prefix + blk);
                        pending_prefix.clear();
                    }
                    else
                    {
                        loc_blocks.push_back(std::move(blk));
                    }
                }
            }
        }
        if (loc_blocks.empty())
            return scr_src;
        auto strip_tags = [](std::u16string_view raw) -> std::u16string
        {
            std::u16string res;
            res.reserve(raw.size());
            size_t i = 0;
            while (i < raw.size())
            {
                if (raw[i] == u'[')
                {
                    size_t close = raw.find(u']', i);
                    if (close != std::u16string_view::npos)
                    {
                        i = close + 1;
                        continue;
                    }
                }
                if (raw[i] == u'{')
                {
                    if (raw.substr(i).starts_with(u"{p:1:") ||
                        raw.substr(i).starts_with(u"{p:2:") ||
                        raw.substr(i).starts_with(u"{p:3:"))
                    {
                        i += 5;
                        continue;
                    }
                    if (raw.substr(i).starts_with(u"{i:") ||
                        raw.substr(i).starts_with(u"{n}") ||
                        raw.substr(i).starts_with(u"{0}") ||
                        raw.substr(i).starts_with(u"{-}"))
                    {
                        i += 3;
                        continue;
                    }
                    if (raw.substr(i).starts_with(u"{f:") ||
                        raw.substr(i).starts_with(u"{y:") ||
                        raw.substr(i).starts_with(u"{n:") ||
                        raw.substr(i).starts_with(u"{a:") ||
                        raw.substr(i).starts_with(u"{e:") ||
                        raw.substr(i).starts_with(u"{m:") ||
                        raw.substr(i).starts_with(u"{c:"))
                    {
                        size_t sc = raw.find(u':', i + 3);
                        if (sc != std::u16string_view::npos)
                        {
                            i = sc + 1;
                            continue;
                        }
                    }
                    if (raw.substr(i).starts_with(u"{nobr:"))
                    {
                        i += 6;
                        continue;
                    }
                }
                if (raw[i] == u'}')
                {
                    ++i;
                    continue;
                }
                res.push_back(raw[i]);
                ++i;
            }
            return res;
        };
        struct features
        {
            bool starts_quote = false;
            bool ends_quote = false;
            bool has_red = false;
            bool has_blue = false;
            bool has_gold = false;
            bool has_nl = false;
            bool starts_cont = false;
        };
        auto analyze = [&](std::u16string_view raw) -> features
        {
            features f;
            f.has_red = (raw.find(u"{p:1:") != std::u16string_view::npos);
            f.has_blue = (raw.find(u"{p:2:") != std::u16string_view::npos);
            f.has_gold = (raw.find(u"{p:3:") != std::u16string_view::npos);
            f.has_nl = (raw.find(u"{n}") != std::u16string_view::npos);
            std::u16string clean = strip_tags(raw);
            size_t first = clean.find_first_not_of(u" \t\r\n");
            if (first != std::u16string::npos)
            {
                char16_t ch = clean[first];
                f.starts_quote = (ch == u'"' || ch == u'「' || ch == u'『' ||
                                  ch == 0x201C || ch == u'«' || ch == u'—');
                std::u16string_view tail = std::u16string_view(clean).substr(first);
                f.starts_cont = (ch >= u'a' && ch <= u'z') ||
                                (tail.starts_with(u"...") && !tail.starts_with(u"......"));
            }
            size_t last = clean.find_last_not_of(u" \t\r\n");
            if (last != std::u16string::npos)
            {
                char16_t ch = clean[last];
                if (ch == u'"' || ch == u'」' || ch == u'』' || ch == 0x201D || ch == u'»')
                    f.ends_quote = true;
                else if (last > 0 && (ch == u')' || ch == u']' || ch == u'）'))
                {
                    char16_t pch = clean[last - 1];
                    if (pch == u'"' || pch == u'」' || pch == u'』' || pch == 0x201D || pch == u'»')
                        f.ends_quote = true;
                }
            }
            return f;
        };
        // divide the original script into terms and find all the terms of dialogues d / d2
        struct script_line
        {
            std::u16string raw;
            bool is_dialogue = false;
            bool skip_line = false;
            int expected_clicks = 1;
            features feat;
            std::vector<std::u16string> click_tags;
            std::u16string cmd_prefix;
            std::u16string end_marker;
        };
        std::vector<script_line> lines;
        std::vector<size_t> dlg_indices;
        size_t pos = 0;
        while (pos <= scr_src.size())
        {
            const size_t nl = scr_src.find(u'\n', pos);
            const size_t le = (nl == std::u16string_view::npos) ? scr_src.size() : nl;
            std::u16string_view raw_line = scr_src.substr(pos, le - pos);
            if (!raw_line.empty() && raw_line.back() == u'\r')
                raw_line.remove_suffix(1);
            std::u16string_view tr = strip_comment_and_trim(raw_line);
            script_line sl;
            sl.raw.assign(raw_line);
            auto detect_broken_voice_tag = [](std::u16string_view line, size_t &out_tag_pos) -> bool
            {
                for (size_t k = 0; k + 6 < line.size(); ++k)
                {
                    if (line[k] == u'"' &&
                        (line[k + 1] >= u'0' && line[k + 1] <= u'9') &&
                        (line[k + 2] >= u'0' && line[k + 2] <= u'9') &&
                        line[k + 3] == u'"' && line[k + 4] == u'*' && line[k + 5] == u'"')
                    {
                        out_tag_pos = k;
                        return true;
                    }
                }
                return false;
            };
            size_t broken_tag_pos = 0;
            const bool is_normal_dlg =
                tr.starts_with(u"d ") || tr.starts_with(u"d\t") || tr.starts_with(u"d") || tr.starts_with(u"d[") || tr.starts_with(u"d2 ") || tr.starts_with(u"d2\t") || tr.starts_with(u"d2") || tr.starts_with(u"d2[");
            const bool is_broken_dlg = !is_normal_dlg && detect_broken_voice_tag(tr, broken_tag_pos);
            if (tr.starts_with(u"#locale") && (tr.size() == 7 || tr[7] == u' ' || tr[7] == u'\t'))
            {
                sl.skip_line = true;
            }
            else if (is_normal_dlg || is_broken_dlg)
            {
                std::u16string repaired_line;
                if (is_broken_dlg)
                {
                    repaired_line = u"d [lv 0*";
                    repaired_line.append(tr.substr(broken_tag_pos));
                    tr = repaired_line;
                }
                sl.is_dialogue = true;
                const bool is_d2 = tr.starts_with(u"d2");
                sl.cmd_prefix = is_d2 ? u"d2 " : u"d ";
                std::u16string full_jp;
                std::u16string cur_tags;
                int clicks = 0;
                size_t i = is_d2 ? 2 : 1;
                while (i < tr.size() && (tr[i] == u' ' || tr[i] == u'\t'))
                    ++i;
                while (i < tr.size())
                {
                    if (tr[i] == u'`')
                    {
                        ++i;
                        continue;
                    }
                    if (tr[i] == u'[')
                    {
                        size_t close = tr.find(u']', i);
                        if (close != std::u16string_view::npos)
                        {
                            std::u16string_view bracket = tr.substr(i, close - i + 1);
                            if (bracket == u"[@]" || bracket == u"[\\]" || bracket == u"[|]" || bracket == u"[#]")
                            {
                                if (bracket != u"[|]")
                                {
                                    if (bracket == u"[#]")
                                        cur_tags.append(u"[#][*]");
                                    sl.click_tags.push_back(cur_tags);
                                    cur_tags.clear();
                                    ++clicks;
                                    if (bracket != u"[#]")
                                        sl.end_marker = std::u16string(bracket);
                                }
                            }
                            else if (bracket != u"[*]")
                            {
                                cur_tags.append(bracket);
                            }
                            else
                            {
                                cur_tags.append(bracket);
                            }
                            i = close + 1;
                            continue;
                        }
                    }
                    full_jp.push_back(tr[i]);
                    ++i;
                }
                if (clicks == 0)
                {
                    sl.click_tags.push_back(cur_tags);
                    clicks = 1;
                    sl.end_marker = u"[\\]";
                }
                else if (!cur_tags.empty())
                {
                    sl.click_tags.back().append(cur_tags);
                }
                sl.expected_clicks = clicks;
                sl.feat = analyze(full_jp);
                dlg_indices.push_back(lines.size());
            }
            lines.push_back(std::move(sl));
            if (nl == std::u16string_view::npos)
                break;
            pos = nl + 1;
        }
        // align the translated segments (M) according to the dialog commands of the original (N)
        const size_t N = dlg_indices.size();
        const size_t M = loc_blocks.size();
        if (N > 0 && M > 0)
        {
            std::vector<features> loc_feats(M);
            for (size_t j = 0; j < M; ++j)
                loc_feats[j] = analyze(loc_blocks[j]);
            constexpr int64_t kInf = 1000000000000LL;
            constexpr size_t kMaxSpan = 40;
            std::vector<std::vector<int64_t>> dp(N + 1, std::vector<int64_t>(M + 1, kInf));
            std::vector<std::vector<int32_t>> parent_span(N + 1, std::vector<int32_t>(M + 1, -1));
            dp[0][0] = 0;
            for (size_t i = 0; i < N; ++i)
            {
                const auto &sl = lines[dlg_indices[i]];
                const int32_t exp_len = sl.expected_clicks;
                for (size_t j = 0; j < M; ++j)
                {
                    if (dp[i][j] >= kInf)
                        continue;
                    bool span_red = false, span_blue = false, span_gold = false, span_nl = false, inner_quote = false;
                    const size_t max_k = std::min(M - j, kMaxSpan);
                    for (size_t len = 1; len <= max_k; ++len)
                    {
                        const auto &bf_cur = loc_feats[j + len - 1];
                        if (len > 1 && bf_cur.starts_quote)
                            inner_quote = true;
                        span_red |= bf_cur.has_red;
                        span_blue |= bf_cur.has_blue;
                        span_gold |= bf_cur.has_gold;
                        span_nl |= bf_cur.has_nl;
                        const auto &bf_first = loc_feats[j];
                        int64_t cost = 0;
                        const int32_t diff = std::abs(int32_t(len) - exp_len);
                        if (diff == 1)
                            cost += (int32_t(len) > exp_len) ? 450 : 350;
                        else if (diff > 1)
                            cost += 900 * diff;
                        if (j + len < M && loc_feats[j + len].starts_cont)
                            cost += 1200;
                        if (sl.feat.starts_quote != bf_first.starts_quote)
                            cost += 100000;
                        if (sl.feat.ends_quote != bf_cur.ends_quote)
                            cost += 100000;
                        if (inner_quote && bf_cur.ends_quote)
                            cost += 500000;
                        if (sl.feat.has_red != span_red)
                            cost += 200000;
                        if (sl.feat.has_blue != span_blue)
                            cost += 200000;
                        if (sl.feat.has_gold != span_gold)
                            cost += 200000;
                        if (sl.feat.has_nl != span_nl)
                            cost += 30;
                        if (dp[i][j] + cost < dp[i + 1][j + len])
                        {
                            dp[i + 1][j + len] = dp[i][j] + cost;
                            parent_span[i + 1][j + len] = int32_t(len);
                        }
                    }
                }
            }
            size_t best_j = M;
            if (dp[N][M] >= kInf)
            {
                int64_t best_cost = kInf;
                for (size_t j = 1; j <= M; ++j)
                {
                    if (dp[N][j] < best_cost)
                    {
                        best_cost = dp[N][j];
                        best_j = j;
                    }
                }
            }
            if (best_j > 0 && dp[N][best_j] < kInf)
            {
                std::vector<std::pair<size_t, size_t>> ranges(N, {0, 0});
                size_t cur_j = best_j;
                for (size_t i = N; i > 0; --i)
                {
                    int32_t span = parent_span[i][cur_j];
                    if (span <= 0)
                        span = 1;
                    size_t start_j = cur_j - size_t(span);
                    ranges[i - 1] = {start_j, cur_j};
                    cur_j = start_j;
                }
                for (size_t d_i = 0; d_i < N; ++d_i)
                {
                    auto &sl = lines[dlg_indices[d_i]];
                    const auto [sj, ej] = ranges[d_i];
                    if (sj >= ej)
                        continue;
                    const size_t part_cnt = ej - sj;
                    std::u16string rebuilt = sl.cmd_prefix;
                    for (size_t p = 0; p < part_cnt; ++p)
                    {
                        bool is_async_seg = false;
                        if (p < sl.click_tags.size() && !sl.click_tags[p].empty())
                        {
                            rebuilt.append(sl.click_tags[p]);
                            is_async_seg = sl.click_tags[p].ends_with(u"[#][*]");
                        }

                                                rebuilt.push_back(char16_t(0x0060));
                        rebuilt.append(loc_blocks[sj + p]);
                        rebuilt.push_back(char16_t(0x0060));


                        if (p + 1 < part_cnt)
                            rebuilt.append(is_async_seg ? u"[|]" : u"[@]");
                        else
                            rebuilt.append(sl.end_marker.empty() ? u"[\\]" : sl.end_marker);
                    }

                    sl.raw = std::move(rebuilt);
                }
            }
        }
        // collect the final text of the script
        std::u16string out;
        out.reserve(scr_src.size() + loc_src.size() / 2);
        for (size_t i = 0; i < lines.size(); ++i)
        {
            if (!lines[i].skip_line)
                out.append(lines[i].raw);
            if (i + 1 < lines.size())
                out.push_back(u'\n');
        }
        std::cout << "[LOCALE] Merged " << N << " dialogue commands with " << M << " translated segments\n";
        return out;
    }
    std::u16string preprocessor::expand_defines_only(std::u16string_view line) const
    {
        if (line.empty() || m_defines.empty())
            return std::u16string(line);
        std::u16string current(line);
        for (int pass = 0; pass < 8; ++pass)
        {
            bool replaced_any = false;
            std::u16string next;
            next.reserve(current.size() + 16);
            bool in_quotes = false;
            bool in_backticks = false;
            size_t i = 0;
            while (i < current.size())
            {
                const char16_t ch = current[i];
                if (!in_quotes && !in_backticks && ch == u';')
                {
                    next.append(current.substr(i));
                    break;
                }
                if (ch == u'"' && !in_backticks)
                {
                    in_quotes = !in_quotes;
                    next.push_back(ch);
                    ++i;
                    continue;
                }
                if (ch == u'`' && !in_quotes)
                {
                    in_backticks = !in_backticks;
                    next.push_back(ch);
                    ++i;
                    continue;
                }
                if (!in_quotes && !in_backticks && is_ident_char(ch))
                {
                    const bool has_sigil_prefix = (i > 0) &&
                                                  (current[i - 1] == u'%' || current[i - 1] == u'$' ||
                                                   current[i - 1] == u'*' || current[i - 1] == u'&');
                    size_t end = i + 1;
                    while (end < current.size() && is_ident_char(current[end]))
                        ++end;
                    const std::u16string_view token = std::u16string_view(current).substr(i, end - i);
                    if (!has_sigil_prefix)
                    {
                        auto it = m_defines.find(std::u16string(token));
                        if (it != m_defines.end())
                        {
                            next.append(it->second);
                            replaced_any = true;
                            i = end;
                            continue;
                        }
                    }
                    next.append(token);
                    i = end;
                    continue;
                }
                next.push_back(ch);
                ++i;
            }
            current = std::move(next);
            if (!replaced_any)
                break;
        }
        return current;
    }
    std::u16string preprocessor::apply_changes(std::u16string_view line) const
    {
        if (m_changes.empty() || line.empty())
            return std::u16string(line);
        size_t comment_pos = std::u16string_view::npos;
        bool in_q = false;
        bool in_bt = false;
        for (size_t i = 0; i < line.size(); ++i)
        {
            if (line[i] == u'"' && !in_bt)
                in_q = !in_q;
            else if (line[i] == u'`' && !in_q)
                in_bt = !in_bt;
            else if (!in_q && !in_bt && line[i] == u';')
            {
                comment_pos = i;
                break;
            }
        }
        std::u16string code(line.substr(0, comment_pos));
        const std::u16string_view comment = (comment_pos != std::u16string_view::npos)
                                                ? line.substr(comment_pos)
                                                : std::u16string_view{};
        for (const auto &[from, to] : m_changes)
        {
            if (from.empty() || from == to)
                continue;
            size_t search_pos = 0;
            while ((search_pos = code.find(from, search_pos)) != std::u16string::npos)
            {
                code.replace(search_pos, from.size(), to);
                search_pos += to.size();
            }
        }
        if (!comment.empty())
            code.append(comment);
        return code;
    }
    std::u16string preprocessor::expand_line(std::u16string_view line) const
    {
        if (line.empty())
            return std::u16string{};
        std::u16string current = apply_changes(line);
        if (m_defines.empty())
            return merge_adjacent_quotes(current);
        current = expand_defines_only(current);
        return merge_adjacent_quotes(current);
    }
    std::u16string preprocessor::process(std::u16string_view source, const std::filesystem::path &current_file)
    {
        std::vector<cond_frame> saved_cond_stack;
        saved_cond_stack.swap(m_cond_stack);
        std::string canonical_key;
        if (!current_file.empty())
        {
            std::error_code ec;
            auto canon = std::filesystem::weakly_canonical(current_file, ec);
            canonical_key = ec ? current_file.string() : canon.string();
            m_active_includes.insert(canonical_key);
        }
        std::u16string output;
        output.reserve(source.size());
        size_t pos = 0;
        while (pos <= source.size())
        {
            const size_t nl = source.find(u'\n', pos);
            const size_t line_end = (nl == std::u16string_view::npos) ? source.size() : nl;
            std::u16string_view raw_line = source.substr(pos, line_end - pos);
            if (!raw_line.empty() && raw_line.back() == u'\r')
                raw_line.remove_suffix(1);
            size_t ws = 0;
            while (ws < raw_line.size() && (raw_line[ws] == u' ' || raw_line[ws] == u'\t'))
                ++ws;
            const std::u16string_view trimmed = raw_line.substr(ws);
            auto emit_blank_line = [&]()
            {
                if (nl != std::u16string_view::npos)
                    output.push_back(u'\n');
            };
            const bool is_ifdef = trimmed.starts_with(u"#ifdef") &&
                                  (trimmed.size() == 6 || trimmed[6] == u' ' || trimmed[6] == u'\t');
            const bool is_ifndef = trimmed.starts_with(u"#ifndef") &&
                                   (trimmed.size() == 7 || trimmed[7] == u' ' || trimmed[7] == u'\t');
            if (is_ifdef || is_ifndef)
            {
                const size_t kw_len = is_ifdef ? 6 : 7;
                const std::u16string_view macro_name = strip_comment_and_trim(trimmed.substr(kw_len));
                const bool defined = is_valid_ident(macro_name) &&
                                     (m_defines.find(std::u16string(macro_name)) != m_defines.end());
                const bool cond = is_ifdef ? defined : !defined;
                const bool parent_ok = is_currently_active();
                const bool active = parent_ok && cond;
                m_cond_stack.push_back(cond_frame{parent_ok, active, active});
                emit_blank_line();
            }
            else if (trimmed.starts_with(u"#elif") &&
                     (trimmed.size() == 5 || trimmed[5] == u' ' || trimmed[5] == u'\t'))
            {
                if (!m_cond_stack.empty())
                {
                    auto &top = m_cond_stack.back();
                    if (top.parent_active && !top.branch_taken)
                    {
                        const std::u16string_view macro_name = strip_comment_and_trim(trimmed.substr(5));
                        const bool defined = is_valid_ident(macro_name) &&
                                             (m_defines.find(std::u16string(macro_name)) != m_defines.end());
                        top.current_active = defined;
                        if (defined)
                            top.branch_taken = true;
                    }
                    else
                    {
                        top.current_active = false;
                    }
                }
                emit_blank_line();
            }
            else if (is_currently_active() && trimmed.starts_with(u"#undef") &&
                     (trimmed.size() == 6 || trimmed[6] == u' ' || trimmed[6] == u'\t'))
            {
                const std::u16string_view macro_name = strip_comment_and_trim(trimmed.substr(6));
                if (is_valid_ident(macro_name))
                    m_defines.erase(std::u16string(macro_name));
                emit_blank_line();
            }
            else if (trimmed.starts_with(u"#else") &&
                     (trimmed.size() == 5 || trimmed[5] == u' ' || trimmed[5] == u'\t' || trimmed[5] == u';'))
            {
                if (!m_cond_stack.empty())
                {
                    auto &top = m_cond_stack.back();
                    top.current_active = top.parent_active && !top.branch_taken;
                    top.branch_taken = true;
                }
                emit_blank_line();
            }
            else if (trimmed.starts_with(u"#endif") &&
                     (trimmed.size() == 6 || trimmed[6] == u' ' || trimmed[6] == u'\t' || trimmed[6] == u';'))
            {
                if (!m_cond_stack.empty())
                    m_cond_stack.pop_back();
                emit_blank_line();
            }
            else if (!is_currently_active())
            {
                emit_blank_line();
            }
            else if (trimmed.starts_with(u"#include") &&
                     (trimmed.size() == 8 || trimmed[8] == u' ' || trimmed[8] == u'\t'))
            {
                const std::filesystem::path inc_path = resolve_include_path(trimmed.substr(8), current_file);
                if (inc_path.empty())
                {
                    std::cerr << "[PREP WARN] #include file not found: "
                              << u16_to_utf8_path(strip_comment_and_trim(trimmed.substr(8))) << "\n";
                }
                else
                {
                    std::error_code ec;
                    auto canon = std::filesystem::weakly_canonical(inc_path, ec);
                    const std::string inc_key = ec ? inc_path.string() : canon.string();
                    if (m_active_includes.find(inc_key) != m_active_includes.end())
                    {
                        std::cerr << "[PREP WARN] Cyclic #include skipped: " << inc_path.filename().string() << "\n";
                    }
                    else
                    {
                        const std::u16string inc_src = load_file_u16(inc_path);
                        if (!inc_src.empty())
                        {
                            output.append(process(inc_src, inc_path));
                            if (output.empty() || output.back() != u'\n')
                                output.push_back(u'\n');
                        }
                    }
                }
            }
            else if (trimmed.starts_with(u"#define") &&
                     (trimmed.size() == 7 || trimmed[7] == u' ' || trimmed[7] == u'\t'))
            {
                size_t name_start = 7;
                while (name_start < trimmed.size() && (trimmed[name_start] == u' ' || trimmed[name_start] == u'\t'))
                    ++name_start;
                size_t name_end = name_start;
                while (name_end < trimmed.size() && trimmed[name_end] != u' ' && trimmed[name_end] != u'\t')
                    ++name_end;
                const std::u16string_view name = trimmed.substr(name_start, name_end - name_start);
                if (is_valid_ident(name))
                {
                    const std::u16string_view val = strip_comment_and_trim(trimmed.substr(name_end));
                    m_defines[std::u16string(name)] = expand_line(val);
                }
                emit_blank_line();
            }
            else if (trimmed.starts_with(u"#change") &&
                     (trimmed.size() == 7 || trimmed[7] == u' ' || trimmed[7] == u'\t'))
            {
                const std::u16string_view args_sv = strip_comment_and_trim(trimmed.substr(7));
                std::u16string raw_first;
                std::u16string raw_second;
                if (parse_two_args(args_sv, raw_first, raw_second))
                {
                    std::u16string from_str = merge_adjacent_quotes(expand_defines_only(raw_first));
                    std::u16string to_str = merge_adjacent_quotes(expand_defines_only(raw_second));
                    for (auto &p : m_changes)
                    {
                        if (p.first == from_str)
                        {
                            p.second = to_str;
                            from_str.clear();
                            break;
                        }
                    }
                    if (!from_str.empty())
                        m_changes.emplace_back(std::move(from_str), std::move(to_str));
                }
                emit_blank_line();
            }
            else if (trimmed.starts_with(u"#locale") &&
                     (trimmed.size() == 7 || trimmed[7] == u' ' || trimmed[7] == u'\t'))
            {
                const std::u16string_view args_sv = strip_comment_and_trim(trimmed.substr(7));
                std::u16string raw_loc;
                std::u16string raw_scr;
                if (parse_paren_two_args(args_sv, raw_loc, raw_scr))
                {
                    auto resolve_expr_path = [&](std::u16string_view expr) -> std::filesystem::path
                    {
                        std::u16string expanded = merge_adjacent_quotes(expand_defines_only(expr));
                        std::u16string_view clean = strip_comment_and_trim(expanded);
                        if (clean.size() >= 2 && clean.front() == u'"' && clean.back() == u'"')
                            clean = clean.substr(1, clean.size() - 2);
                        return std::filesystem::path(u16_to_utf8_path(clean));
                    };
                    const std::filesystem::path loc_path = resolve_expr_path(raw_loc);
                    const std::filesystem::path scr_path = resolve_expr_path(raw_scr);
                    const std::u16string merged_u16 = apply_locale_merge(loc_path, scr_path);
                    if (!merged_u16.empty())
                    {
                        output.append(process(merged_u16, scr_path));
                        if (output.empty() || output.back() != u'\n')
                            output.push_back(u'\n');
                    }
                }
                else
                {
                    std::cerr << "[PREP WARN] Invalid #locale syntax, expected: #locale (LOC_PATH) (SCRIPT_PATH)\n";
                }
                emit_blank_line();
            }
            else
            {
                output.append(expand_line(raw_line));
                if (nl != std::u16string_view::npos)
                    output.push_back(u'\n');
            }
            if (nl == std::u16string_view::npos)
                break;
            pos = nl + 1;
        }
        if (!canonical_key.empty())
            m_active_includes.erase(canonical_key);
        m_cond_stack.swap(saved_cond_stack);
        return output;
    }
} // namespace umi
