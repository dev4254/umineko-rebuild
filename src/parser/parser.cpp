// file: parser.cpp

#include "parser/parser.h"
#include "platform/include/filesystem.h"

#include <iostream>
#include <map>
#include <algorithm>
#include <charconv>
#include <limits>
#include <cmath>

namespace umi
{
    namespace
    {
        std::string utf16_to_utf8(std::u16string_view u16)
        {
            std::string u8;
            u8.reserve(u16.size() * 2);

            for (size_t i = 0; i < u16.size(); ++i)
            {
                uint32_t cp = u16[i];
                if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < u16.size())
                {
                    uint32_t low = u16[i + 1];
                    if (low >= 0xDC00 && low <= 0xDFFF)
                    {
                        cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                        ++i;
                    }
                }

                if (cp <= 0x7F)
                {
                    u8.push_back(static_cast<char>(cp));
                }
                else if (cp <= 0x7FF)
                {
                    u8.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
                    u8.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
                else if (cp <= 0xFFFF)
                {
                    u8.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
                    u8.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    u8.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
                else
                {
                    u8.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
                    u8.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                    u8.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    u8.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
            }
            return u8;
        }

        std::string to_lower_ascii(std::u16string_view s)
        {
            std::string res;
            res.reserve(s.size());
            for (char16_t c : s)
            {
                if (c >= u'A' && c <= u'Z')
                    res.push_back(static_cast<char>(c - u'A' + u'a'));
                else
                    res.push_back(static_cast<char>(c & 0xFF));
            }
            return res;
        }

        std::vector<std::vector<lexer::token>> split_args(const std::vector<lexer::token> &tokens, size_t start_idx)
        {
            std::vector<std::vector<lexer::token>> args;
            std::vector<lexer::token> current;

            for (size_t i = start_idx; i < tokens.size(); ++i)
            {
                if (tokens[i].kind == lexer::token_kind::COMMA)
                {
                    args.push_back(std::move(current));
                    current.clear();
                }
                else
                {
                    current.push_back(tokens[i]);
                }
            }
            if (!current.empty() || !args.empty())
            {
                args.push_back(std::move(current));
            }
            return args;
        }

        int get_int(const std::vector<std::vector<lexer::token>> &args, size_t idx, int def = 0)
        {
            if (idx >= args.size() || args[idx].empty())
                return def;
            const auto &tok = args[idx][0];
            return (tok.kind == lexer::token_kind::NUMBER) ? tok.number : def;
        }

        std::string get_str(const std::vector<std::vector<lexer::token>> &args, size_t idx, std::string def = "")
        {
            if (idx >= args.size() || args[idx].empty())
                return def;
            return utf16_to_utf8(args[idx][0].text);
        }

        parse_types::text_color unpack_rgb(int32_t rgb)
        {
            return {
                static_cast<uint8_t>((rgb >> 16) & 0xFF),
                static_cast<uint8_t>((rgb >> 8) & 0xFF),
                static_cast<uint8_t>(rgb & 0xFF)};
        }

        struct inline_tag_info
        {
            std::string voice_char;
            std::string voice_file;
            int pause_ms = 0;
        };

        void extract_bracket_tags(std::u16string_view raw, inline_tag_info &info)
        {
            size_t pos = 0;
            while ((pos = raw.find(u'[', pos)) != std::u16string_view::npos)
            {
                size_t end = raw.find(u']', pos);
                if (end == std::u16string_view::npos)
                    break;

                std::u16string_view tag = raw.substr(pos + 1, end - pos - 1);

                // [lv 0*"46"*"64500973"]
                if (tag.starts_with(u"lv "))
                {
                    size_t q1 = tag.find(u'"');
                    size_t q2 = (q1 != std::u16string_view::npos) ? tag.find(u'"', q1 + 1) : std::u16string_view::npos;
                    size_t q3 = (q2 != std::u16string_view::npos) ? tag.find(u'"', q2 + 1) : std::u16string_view::npos;
                    size_t q4 = (q3 != std::u16string_view::npos) ? tag.find(u'"', q3 + 1) : std::u16string_view::npos;

                    if (q4 != std::u16string_view::npos)
                    {
                        info.voice_char = utf16_to_utf8(tag.substr(q1 + 1, q2 - q1 - 1));
                        info.voice_file = utf16_to_utf8(tag.substr(q3 + 1, q4 - q3 - 1));
                    }
                }
                // [!w333]
                else if (tag.starts_with(u"!w"))
                {
                    int val = 0;
                    for (size_t k = 2; k < tag.size(); ++k)
                    {
                        if (tag[k] >= u'0' && tag[k] <= u'9')
                            val = val * 10 + (tag[k] - u'0');
                    }
                    info.pause_ms += val;
                }
                pos = end + 1;
            }
        }

        void append_formatted_text(
            std::u16string_view raw,
            std::string &tag_stack,
            parse_types::text_color &cur_color,
            parse_types::truth_color &cur_truth,
            bool &cur_italic,
            parse_types::text_color &seg_color,
            parse_types::truth_color &seg_truth,
            bool &seg_italic,
            std::string &out_utf8)
        {
            auto sync_style = [&]()
            {
                cur_truth = parse_types::truth_color::NONE;
                cur_color = {255, 255, 255};
                cur_italic = false;
                for (char tag : tag_stack)
                {
                    if (tag == 'r')
                    {
                        cur_truth = parse_types::truth_color::RED;
                        cur_color = {255, 60, 60};
                        seg_truth = cur_truth;
                        seg_color = cur_color;
                    }
                    else if (tag == 'b')
                    {
                        cur_truth = parse_types::truth_color::BLUE;
                        cur_color = {80, 170, 255};
                        seg_truth = cur_truth;
                        seg_color = cur_color;
                    }
                    else if (tag == 'g')
                    {
                        cur_truth = parse_types::truth_color::GOLD;
                        cur_color = {255, 215, 0};
                        seg_truth = cur_truth;
                        seg_color = cur_color;
                    }
                    else if (tag == 'i')
                    {
                        cur_italic = true;
                        seg_italic = true;
                    }
                }
            };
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
                    if (raw.substr(i).starts_with(u"{p:1:"))
                    {
                        tag_stack.push_back('r');
                        sync_style();
                        i += 5;
                        continue;
                    }
                    if (raw.substr(i).starts_with(u"{p:2:"))
                    {
                        tag_stack.push_back('b');
                        sync_style();
                        i += 5;
                        continue;
                    }
                    if (raw.substr(i).starts_with(u"{p:3:"))
                    {
                        tag_stack.push_back('g');
                        sync_style();
                        i += 5;
                        continue;
                    }
                    if (raw.substr(i).starts_with(u"{i:"))
                    {
                        tag_stack.push_back('i');
                        sync_style();
                        i += 3;
                        continue;
                    }
                    if (raw.substr(i).starts_with(u"{n}"))
                    {
                        out_utf8.push_back('\n');
                        i += 3;
                        continue;
                    }
                    if (raw.substr(i).starts_with(u"{0}") || raw.substr(i).starts_with(u"{-}"))
                    {
                        i += 3;
                        continue;
                    }
                    if (raw.substr(i).starts_with(u"{f:") ||
                        raw.substr(i).starts_with(u"{y:") ||
                        raw.substr(i).starts_with(u"{n:") ||
                        raw.substr(i).starts_with(u"{a:"))
                    {
                        size_t second_colon = raw.find(u':', i + 3);
                        if (second_colon != std::u16string_view::npos)
                        {
                            tag_stack.push_back('o');
                            i = second_colon + 1;
                            continue;
                        }
                    }
                    if (raw.substr(i).starts_with(u"{nobr:"))
                    {
                        tag_stack.push_back('o');
                        i += 6;
                        continue;
                    }
                }
                if (raw[i] == u'}')
                {
                    if (!tag_stack.empty())
                    {
                        tag_stack.pop_back();
                        sync_style();
                    }
                    ++i;
                    continue;
                }
                size_t char_len = 1;
                if (raw[i] >= 0xD800 && raw[i] <= 0xDBFF && i + 1 < raw.size())
                    char_len = 2;
                out_utf8 += utf16_to_utf8(raw.substr(i, char_len));
                i += char_len;
            }
        }
        std::u16string strip_all_tags(std::u16string_view raw)
        {
            std::u16string out;
            out.reserve(raw.size());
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
                        raw.substr(i).starts_with(u"{a:"))
                    {
                        size_t second_colon = raw.find(u':', i + 3);
                        if (second_colon != std::u16string_view::npos)
                        {
                            i = second_colon + 1;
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
                out.push_back(raw[i]);
                ++i;
            }
            return out;
        }
        struct block_features
        {
            bool starts_with_quote = false;
            bool ends_with_quote = false;
            bool has_red = false;
            bool has_blue = false;
            bool starts_with_continuation = false;
            bool has_gold = false;
            bool has_newline = false;
        };
        block_features analyze_block(std::u16string_view raw)
        {
            block_features f;
            f.has_red = (raw.find(u"{p:1:") != std::u16string_view::npos);
            f.has_blue = (raw.find(u"{p:2:") != std::u16string_view::npos);
            f.has_gold = (raw.find(u"{p:3:") != std::u16string_view::npos);
            f.has_newline = (raw.find(u"{n}") != std::u16string_view::npos);

            std::u16string clean = strip_all_tags(raw);
            size_t first = clean.find_first_not_of(u" \t\r\n");
            if (first != std::u16string::npos)
            {
                char16_t ch = clean.at(first);
                f.starts_with_quote = (ch == u'"' || ch == u'「' || ch == u'『' ||
                                       ch == 0x201C || ch == u'«' || ch == 0x2014);

                if (first != std::u16string::npos)
                {
                    char16_t ch = clean.at(first);
                    f.starts_with_quote = (ch == u'"' || ch == u'「' || ch == u'『' ||
                                           ch == 0x201C || ch == u'«' || ch == 0x2014);

                    std::u16string_view tail = std::u16string_view(clean).substr(first);
                    f.starts_with_continuation =
                        (ch >= u'a' && ch <= u'z') ||
                        (tail.starts_with(u"...") && !tail.starts_with(u"......"));
                }
            }
            size_t last = clean.find_last_not_of(u" \t\r\n");
            if (last != std::u16string::npos)
            {
                char16_t ch = clean.at(last);
                if (ch == u'"' || ch == u'」' || ch == u'』' || ch == 0x201D || ch == u'»')
                {
                    f.ends_with_quote = true;
                }
                else if (last > 0 && (ch == u')' || ch == u']' || ch == u'）'))
                {
                    char16_t prev_ch = clean.at(last - 1);
                    if (prev_ch == u'"' || prev_ch == u'」' || prev_ch == u'』' || prev_ch == 0x201D || prev_ch == u'»')
                        f.ends_with_quote = true;
                }
            }
            return f;
        }

        std::u16string utf8_to_utf16(std::string_view u8)
        {
            std::u16string u16;
            u16.reserve(u8.size());
            size_t i = 0;
            while (i < u8.size())
            {
                uint32_t cp = 0;
                uint8_t c = static_cast<uint8_t>(u8.at(i));
                if (c <= 0x7F)
                {
                    cp = c;
                    i += 1;
                }
                else if ((c & 0xE0) == 0xC0 && i + 1 < u8.size())
                {
                    cp = ((c & 0x1F) << 6) | (static_cast<uint8_t>(u8.at(i + 1)) & 0x3F);
                    i += 2;
                }
                else if ((c & 0xF0) == 0xE0 && i + 2 < u8.size())
                {
                    cp = ((c & 0x0F) << 12) |
                         ((static_cast<uint8_t>(u8.at(i + 1)) & 0x3F) << 6) |
                         (static_cast<uint8_t>(u8.at(i + 2)) & 0x3F);
                    i += 3;
                }
                else if ((c & 0xF8) == 0xF0 && i + 3 < u8.size())
                {
                    cp = ((c & 0x07) << 18) |
                         ((static_cast<uint8_t>(u8.at(i + 1)) & 0x3F) << 12) |
                         ((static_cast<uint8_t>(u8.at(i + 2)) & 0x3F) << 6) |
                         (static_cast<uint8_t>(u8.at(i + 3)) & 0x3F);
                    i += 4;
                }
                else if (c == 0x96 || c == 0x97)
                {
                    cp = 0x2014;
                    i += 1;
                }
                else
                {
                    ++i;
                    continue;
                }
                if (cp <= 0xFFFF)
                {
                    u16.push_back(static_cast<char16_t>(cp));
                }
                else
                {
                    cp -= 0x10000;
                    u16.push_back(static_cast<char16_t>(0xD800 + ((cp >> 10) & 0x3FF)));
                    u16.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
                }
            }
            return u16;
        }
        std::optional<std::u16string> read_script_auto(const std::filesystem::path &path)
        {
            auto bin = fs::read_binary(path);
            if (!bin)
                return std::nullopt;
            const auto &bytes = *bin;
            if (bytes.empty())
                return std::u16string{};
            if (bytes.size() >= 2 && bytes.at(0) == 0xFF && bytes.at(1) == 0xFE)
            {
                std::u16string u16;
                u16.reserve((bytes.size() - 2) / 2);
                for (size_t i = 2; i + 1 < bytes.size(); i += 2)
                {
                    char16_t ch = static_cast<char16_t>(bytes.at(i) | (bytes.at(i + 1) << 8));
                    u16.push_back(ch);
                }
                return u16;
            }
            size_t offset = 0;
            if (bytes.size() >= 3 && bytes.at(0) == 0xEF && bytes.at(1) == 0xBB && bytes.at(2) == 0xBF)
            {
                offset = 3;
            }
            std::string_view utf8_view(
                reinterpret_cast<const char *>(bytes.data() + offset),
                bytes.size() - offset);
            return utf8_to_utf16(utf8_view);
        }
    } // namespace

    // PARSER IMPLEMENTATION

    parser::parser()
    {
        register_factories();
    }
    void parser::clear_localization()
    {
        loc_blocks_.clear();
    }
    bool parser::load_localization(const std::filesystem::path &loc_filepath)
    {
        auto content = read_script_auto(loc_filepath);
        if (!content)
            return false;
        loc_blocks_.clear();
        std::u16string_view view = *content;
        constexpr char16_t k_backtick = 0x0060;
        std::vector<std::u16string> raw_blocks;
        size_t pos = 0;
        while (pos < view.size())
        {
            size_t line_start = view.rfind(u'\n', pos);
            line_start = (line_start == std::u16string_view::npos) ? 0 : line_start + 1;
            size_t first_non_ws = view.find_first_not_of(u" \t\r", line_start);
            if (first_non_ws != std::u16string_view::npos && first_non_ws <= pos && view[first_non_ws] == u';')
            {
                size_t next_nl = view.find(u'\n', first_non_ws);
                if (next_nl == std::u16string_view::npos)
                    break;
                pos = next_nl + 1;
                continue;
            }
            size_t open_tick = view.find(k_backtick, pos);
            if (open_tick == std::u16string_view::npos)
                break;
            size_t close_tick = view.find(k_backtick, open_tick + 1);
            if (close_tick == std::u16string_view::npos)
                break;
            raw_blocks.emplace_back(view.substr(open_tick + 1, close_tick - open_tick - 1));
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
                    if (close_b != std::u16string_view::npos)
                    {
                        i = close_b + 1;
                        continue;
                    }
                    size_t last_colon = s.rfind(u':');
                    if (last_colon != std::u16string_view::npos && last_colon > i)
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
        for (size_t i = 0; i < raw_blocks.size(); ++i)
        {
            std::u16string &blk = raw_blocks[i];
            if (is_tag_only(blk))
            {
                if (!loc_blocks_.empty() && blk.find(u'{') == std::u16string::npos)
                    loc_blocks_.back() += blk;
                else
                    pending_prefix += blk;
            }
            else
            {
                if (!pending_prefix.empty())
                {
                    loc_blocks_.push_back(pending_prefix + blk);
                    pending_prefix.clear();
                }
                else
                {
                    loc_blocks_.push_back(std::move(blk));
                }
            }
        }
        return !loc_blocks_.empty();
    }
    parse_types::script_data parser::parse_file(const std::filesystem::path &script_filepath)
    {
        auto content = read_script_auto(script_filepath);
        if (!content)
        {
            parse_types::script_data empty;
            empty.diagnostics.push_back({lexer::diag_severity::ERROR,
                                         {script_filepath.string(), 0, 0},
                                         "Failed to read script file"});
            return empty;
        }
        return parse_source(*content, script_filepath.filename().string());
    }
    parse_types::script_data parser::parse_source(std::u16string_view source, std::string_view file_name)
    {
        parse_types::script_data result;
        active_label_.clear();
        lexer::lex_result lex = lexer::tokenize(source, file_name);
        result.diagnostics = std::move(lex.diagnostics);
        std::vector<raw_dialogue_line> raw_dialogues;
        std::vector<lexer::token> line_tokens;
        for (const auto &tok : lex.tokens)
        {
            if (tok.kind == lexer::token_kind::END_OF_FILE)
                break;
            if (tok.kind == lexer::token_kind::END_OF_LINE)
            {
                if (line_tokens.empty())
                    continue;
                const auto &first = line_tokens[0];
                if (first.kind == lexer::token_kind::LABEL)
                {
                    active_label_ = utf16_to_utf8(first.text);
                    result.labels[active_label_] = result.commands.size();
                }
                else if (first.kind == lexer::token_kind::IDENTIFIER &&
                         (first.text == u"d" || first.text == u"d2"))
                {
                    bool is_async = (first.text == u"d2");
                    size_t cmd_idx = result.commands.size();
                    parse_types::dialogue placeholder;
                    placeholder.label_id = active_label_;
                    placeholder.is_async = is_async;
                    result.commands.push_back(std::move(placeholder));
                    raw_dialogues.push_back({cmd_idx, active_label_, is_async, line_tokens});
                }
                else if (first.kind == lexer::token_kind::IDENTIFIER)
                {
                    std::string cmd_name = to_lower_ascii(first.text);
                    if (cmd_name.starts_with("msgwnd_"))
                    {
                        result.commands.push_back(parse_types::speaker{cmd_name.substr(7)});
                    }
                    else
                    {
                        auto it = factories_.find(cmd_name);
                        if (it != factories_.end())
                        {
                            if (auto cmd = it->second(line_tokens))
                                result.commands.push_back(std::move(*cmd));
                        }
                        else
                        {
                            parse_types::custom_call cc;
                            cc.name = cmd_name;
                            auto a = split_args(line_tokens, 1);
                            for (size_t idx = 0; idx < a.size(); ++idx)
                            {
                                cc.args.push_back(get_str(a, idx));
                            }
                            result.commands.push_back(std::move(cc));
                        }
                    }
                }
                line_tokens.clear();
            }
            else
            {
                line_tokens.push_back(tok);
            }
        }
        if (!raw_dialogues.empty())
        {
            if (!loc_blocks_.empty())
            {
                apply_localization_to_dialogues(result, raw_dialogues);
            }
            else
            {
                for (const auto &rd : raw_dialogues)
                {
                    auto &dlg = std::get<parse_types::dialogue>(result.commands[rd.command_index]);
                    dlg.segments = parse_japanese_segments(rd.tokens);
                }
            }
        }
        return result;
    }

    void parser::apply_localization_to_dialogues(
        parse_types::script_data &result,
        const std::vector<raw_dialogue_line> &dialogues) const
    {
        struct line_meta
        {
            std::string voice_char;
            std::string voice_file;
            int pause_ms = 0;
            parse_types::segment_end_act end_act = parse_types::segment_end_act::WAIT_CLEAR;
        };

        struct script_dialogue_spec
        {
            std::vector<line_meta> expected_lines;
            block_features features;
        };

        std::vector<script_dialogue_spec> specs(dialogues.size());

        for (size_t d_idx = 0; d_idx < dialogues.size(); ++d_idx)
        {
            const auto &tokens = dialogues.at(d_idx).tokens;
            auto &spec = specs.at(d_idx);

            std::vector<inline_tag_info> orig_tags;
            std::vector<parse_types::segment_end_act> orig_acts;
            inline_tag_info current_tag;
            std::u16string full_jp_raw;

            for (size_t i = 1; i < tokens.size(); ++i)
            {
                const auto &tok = tokens.at(i);
                if (tok.kind == lexer::token_kind::TEXT)
                {
                    for (char16_t ch : tok.text)
                    {
                        if (ch != u'`')
                            full_jp_raw.push_back(ch);
                    }
                    extract_bracket_tags(tok.text, current_tag);
                }
                else if (tok.kind == lexer::token_kind::SEGMENT_END)
                {
                    parse_types::segment_end_act act = parse_types::segment_end_act::WAIT_CLEAR;
                    if (!tok.text.empty())
                    {
                        char16_t m = tok.text.front();
                        if (m == u'|')
                            act = parse_types::segment_end_act::CONTINUE;
                        else if (m == u'@')
                            act = parse_types::segment_end_act::WAIT_KEEP;
                        else if (m == u'\\')
                            act = parse_types::segment_end_act::WAIT_CLEAR;
                        else if (m == u'#' || m == u'*')
                            act = parse_types::segment_end_act::ASYNC_MARKER;
                    }
                    orig_tags.push_back(current_tag);
                    orig_acts.push_back(act);
                    current_tag = {};
                }
            }

            spec.features = analyze_block(full_jp_raw);

            line_meta acc;
            for (size_t k = 0; k < orig_acts.size(); ++k)
            {
                if (acc.voice_file.empty() && !orig_tags.at(k).voice_file.empty())
                {
                    acc.voice_char = orig_tags.at(k).voice_char;
                    acc.voice_file = orig_tags.at(k).voice_file;
                }
                acc.pause_ms += orig_tags.at(k).pause_ms;

                if (orig_acts.at(k) != parse_types::segment_end_act::ASYNC_MARKER)
                {
                    acc.end_act = orig_acts.at(k);
                    spec.expected_lines.push_back(std::move(acc));
                    acc = {};
                }
            }
            if (spec.expected_lines.empty())
            {
                spec.expected_lines.push_back(std::move(acc));
            }
        }

        const size_t M = loc_blocks_.size();
        std::vector<block_features> loc_feats(M);
        for (size_t j = 0; j < M; ++j)
        {
            loc_feats.at(j) = analyze_block(loc_blocks_.at(j));
        }

        const size_t N = dialogues.size();
        constexpr int64_t kInf = std::numeric_limits<int64_t>::max() / 4;
        constexpr size_t kMaxSpan = 40;

        std::vector<std::vector<int64_t>> dp(N + 1, std::vector<int64_t>(M + 1, kInf));
        std::vector<std::vector<int32_t>> parent_span(N + 1, std::vector<int32_t>(M + 1, -1));
        dp.at(0).at(0) = 0;

        for (size_t i = 0; i < N; ++i)
        {
            const auto &spec = specs.at(i);
            const int32_t expected_len = static_cast<int32_t>(spec.expected_lines.size());

            for (size_t j = 0; j < M; ++j)
            {
                if (dp.at(i).at(j) >= kInf)
                    continue;

                bool span_has_red = false;
                bool span_has_blue = false;
                bool span_has_gold = false;
                bool span_has_nl = false;
                bool inner_starts_with_quote = false;

                size_t max_k = std::min(M - j, kMaxSpan);
                for (size_t len = 1; len <= max_k; ++len)
                {
                    const auto &bf_cur = loc_feats.at(j + len - 1);

                    if (len > 1 && bf_cur.starts_with_quote)
                        inner_starts_with_quote = true;

                    span_has_red |= bf_cur.has_red;
                    span_has_blue |= bf_cur.has_blue;
                    span_has_gold |= bf_cur.has_gold;
                    span_has_nl |= bf_cur.has_newline;

                    const auto &bf_first = loc_feats.at(j);
                    const auto &bf_last = bf_cur;

                    int64_t cost = 0;

                    int32_t diff = std::abs(static_cast<int32_t>(len) - expected_len);
                    if (diff == 0)
                        cost += 0;
                    else if (diff == 1)
                        cost += (static_cast<int32_t>(len) > expected_len) ? 80 : 60;
                    else
                        cost += 120 * diff;

                    if (j + len < M && loc_feats.at(j + len).starts_with_continuation)
                        cost += 500;

                    if (spec.features.starts_with_quote != bf_first.starts_with_quote)
                        cost += 100000;
                    if (spec.features.ends_with_quote != bf_last.ends_with_quote)
                        cost += 100000;

                    if (inner_starts_with_quote)
                        cost += 500000;

                    if (spec.features.has_red != span_has_red)
                        cost += 200000;
                    if (spec.features.has_blue != span_has_blue)
                        cost += 200000;
                    if (spec.features.has_gold != span_has_gold)
                        cost += 200000;

                    if (spec.features.has_newline != span_has_nl)
                        cost += 30;

                    if (dp.at(i).at(j) + cost < dp.at(i + 1).at(j + len))
                    {
                        dp.at(i + 1).at(j + len) = dp.at(i).at(j) + cost;
                        parent_span.at(i + 1).at(j + len) = static_cast<int32_t>(len);
                    }
                }
            }
        }

        size_t best_j = M;
        if (dp.at(N).at(M) >= kInf)
        {
            int64_t best_cost = kInf;
            for (size_t j = 1; j <= M; ++j)
            {
                if (dp.at(N).at(j) < best_cost)
                {
                    best_cost = dp.at(N).at(j);
                    best_j = j;
                }
            }
        }

        if (best_j == 0 || dp.at(N).at(best_j) >= kInf)
        {
            for (const auto &rd : dialogues)
            {
                auto &dlg = std::get<parse_types::dialogue>(result.commands.at(rd.command_index));
                dlg.segments = parse_japanese_segments(rd.tokens);
            }
            return;
        }

        std::vector<std::pair<size_t, size_t>> assigned_ranges(N, {0, 0});
        size_t cur_j = best_j;
        for (size_t i = N; i > 0; --i)
        {
            int32_t span = parent_span.at(i).at(cur_j);
            if (span <= 0)
                span = 1;
            size_t start_j = cur_j - static_cast<size_t>(span);
            assigned_ranges.at(i - 1) = {start_j, cur_j};
            cur_j = start_j;
        }

        for (size_t d_idx = 0; d_idx < N; ++d_idx)
        {
            const auto &rd = dialogues.at(d_idx);
            const auto &spec = specs.at(d_idx);
            auto &dlg = std::get<parse_types::dialogue>(result.commands.at(rd.command_index));
            auto [start_j, end_j] = assigned_ranges.at(d_idx);

            if (start_j >= end_j)
            {
                dlg.segments = parse_japanese_segments(rd.tokens);
                continue;
            }

            const size_t part_count = end_j - start_j;
            parse_types::text_color cur_color;
            parse_types::truth_color cur_truth = parse_types::truth_color::NONE;
            bool cur_italic = false;

            for (size_t p = 0; p < part_count; ++p)
            {
                std::u16string_view part = loc_blocks_.at(start_j + p);

                size_t meta_idx = std::min(p, spec.expected_lines.size() - 1);
                parse_types::segment_end_act end_act = spec.expected_lines.at(meta_idx).end_act;
                if (p + 1 < part_count && end_act == parse_types::segment_end_act::WAIT_CLEAR)
                    end_act = parse_types::segment_end_act::WAIT_KEEP;
                else if (p + 1 == part_count)
                    end_act = spec.expected_lines.back().end_act;

                parse_types::dialogue_segment seg;
                seg.color = cur_color;
                seg.truth = cur_truth;
                seg.is_italic = cur_italic;

                std::string tag_stack;
                append_formatted_text(
                    part, tag_stack,
                    cur_color, cur_truth, cur_italic,
                    seg.color, seg.truth, seg.is_italic,
                    seg.text);

                if (p < spec.expected_lines.size())
                {
                    seg.voice_char_id = spec.expected_lines.at(p).voice_char;
                    seg.voice_file_id = spec.expected_lines.at(p).voice_file;
                    seg.pause_ms = spec.expected_lines.at(p).pause_ms;
                }
                seg.end_act = end_act;

                dlg.segments.push_back(std::move(seg));
            }
        }
    }

    std::vector<parse_types::dialogue_segment> parser::parse_japanese_segments(
        const std::vector<lexer::token> &tokens) const
    {
        std::vector<parse_types::dialogue_segment> segments;
        parse_types::dialogue_segment current_seg;
        parse_types::text_color cur_color;
        parse_types::truth_color cur_truth = parse_types::truth_color::NONE;
        bool cur_italic = false;
        for (size_t i = 1; i < tokens.size(); ++i)
        {
            const auto &tok = tokens[i];
            if (tok.kind == lexer::token_kind::COLOR)
            {
                cur_color = unpack_rgb(tok.number);
                current_seg.color = cur_color;
            }
            else if (tok.kind == lexer::token_kind::TEXT)
            {
                inline_tag_info info;
                extract_bracket_tags(tok.text, info);
                if (!info.voice_file.empty())
                {
                    current_seg.voice_char_id = std::move(info.voice_char);
                    current_seg.voice_file_id = std::move(info.voice_file);
                }
                current_seg.pause_ms += info.pause_ms;
                current_seg.color = cur_color;
                current_seg.truth = cur_truth;
                current_seg.is_italic = cur_italic;
                std::string tag_stack;
                append_formatted_text(
                    tok.text, tag_stack,
                    cur_color, cur_truth, cur_italic,
                    current_seg.color, current_seg.truth, current_seg.is_italic,
                    current_seg.text);
            }
            else if (tok.kind == lexer::token_kind::SEGMENT_END)
            {
                if (tok.text == u"|")
                    current_seg.end_act = parse_types::segment_end_act::CONTINUE;
                else if (tok.text == u"@")
                    current_seg.end_act = parse_types::segment_end_act::WAIT_KEEP;
                else if (tok.text == u"\\")
                    current_seg.end_act = parse_types::segment_end_act::WAIT_CLEAR;
                else if (tok.text == u"#" || tok.text == u"*")
                    current_seg.end_act = parse_types::segment_end_act::ASYNC_MARKER;
                segments.push_back(std::move(current_seg));
                current_seg = {};
                current_seg.color = cur_color;
                current_seg.truth = cur_truth;
                current_seg.is_italic = cur_italic;
            }
        }
        if (!current_seg.text.empty())
        {
            segments.push_back(std::move(current_seg));
        }
        return segments;
    }
    // =========================================================================
    // COMMAND FACTORIES REGISTRATION
    // =========================================================================
    void parser::register_factories()
    {
        using namespace parse_types;
        using ret_t = command_factory::result_type;
        factories_["lbg"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return lbg{get_str(a, 0), get_str(a, 1)};
        };
        factories_["lss"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return lss{get_str(a, 0), get_str(a, 1), get_str(a, 2)};
        };
        factories_["lsp"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return lsp{get_int(a, 0), get_str(a, 1), get_int(a, 2), get_int(a, 3), true};
        };
        factories_["csp_slot"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return csp_slot{get_str(a, 0)};
        };
        factories_["csp"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return csp{get_int(a, 0, -1)};
        };
        factories_["spt"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return spt{get_str(a, 0), get_str(a, 1), get_int(a, 2)};
        };
        factories_["aspt2"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            std::string type = get_str(a, 0);
            int val = get_int(a, 2);
            int dur = get_int(a, 3, 0);
            aspt2 cmd{type, get_str(a, 1), 0, 0, dur};
            if (type == "ypos")
                cmd.y = val;
            else
                cmd.x = val;
            return cmd;
        };
        auto sptwait_fn = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return sptwait{get_str(a, 1), get_str(a, 0)};
        };
        factories_["sptwait"] = sptwait_fn;
        factories_["sptwait2"] = sptwait_fn;
        factories_["monocro"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (!a.empty() && !a[0].empty() && a[0][0].kind == lexer::token_kind::COLOR)
            {
                auto c = unpack_rgb(a[0][0].number);
                return monocro{true, c.r, c.g, c.b};
            }
            return monocro{false, 255, 255, 255};
        };
        factories_["flush"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            const int eff = get_int(a, 0, 10);
            int def_dur = 350;
            if (eff <= 1)
                def_dur = 0; // Instant cut
            else if (eff == 2 || eff == 6 || eff == 10)
                def_dur = 180; // Fast flash / quick crossfade
            else if (eff == 80)
                def_dur = 120; // Expression change
            else if (eff >= 22 && eff <= 28)
                def_dur = 550; // Smooth scene fade / wipe
            else if (eff >= 40)
                def_dur = 700; // Slow dramatic fade
            return flush{eff, get_int(a, 1, def_dur)};
        };
        auto wait_fn = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return waits{get_int(a, 0)};
        };
        factories_["wait"] = wait_fn;
        factories_["waits"] = wait_fn;
        factories_["bgmplay"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return bgmplay{2, get_int(a, 0, 0), get_int(a, 2, 0), get_int(a, 1, 100), ""};
        };
        factories_["bgmstop"] = [](const arg_list &) -> ret_t
        {
            return bgmstop{};
        };
        factories_["bgmfade"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return bgmfade{get_int(a, 0, 1000)};
        };
        factories_["seplay"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return seplay{get_int(a, 0, 0), get_int(a, 1, 0), get_int(a, 2, 100), ""};
        };
        factories_["sestop"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return sestop{get_int(a, 0, -1)};
        };
        factories_["meplay"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return meplay{get_int(a, 0, 1), get_int(a, 1), get_int(a, 2, 100)};
        };
        factories_["mestop"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return mestop{get_int(a, 0, -1)};
        };
        factories_["mpegplay"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return movie{get_str(a, 0), get_int(a, 1, 1) != 0};
        };
        factories_["textoff"] = [](const arg_list &) -> ret_t
        {
            return textoff{};
        };
        factories_["goto"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return jump{get_str(a, 0), false};
        };
        factories_["gosub"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return jump{get_str(a, 0), true};
        };
        factories_["return"] = [](const arg_list &) -> ret_t
        {
            return ret{};
        };
        factories_["mov"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() >= 2 && !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE)
            {
                return set_var{a[0][0].number, get_int(a, 1), false};
            }
            return std::nullopt;
        };
        factories_["add"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() >= 2 && !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE)
            {
                return set_var{a[0][0].number, get_int(a, 1), true};
            }
            return std::nullopt;
        };
        factories_["if"] = [](const arg_list &toks) -> ret_t
        {
            if (toks.size() < 6)
                return std::nullopt;
            if (toks[1].kind != lexer::token_kind::VARIABLE)
                return std::nullopt;
            cmp_op op = cmp_op::EQ;
            const auto &op_txt = toks[2].text;
            if (op_txt == u"==" || op_txt == u"=")
                op = cmp_op::EQ;
            else if (op_txt == u"!=" || op_txt == u"<>")
                op = cmp_op::NEQ;
            else if (op_txt == u"<")
                op = cmp_op::LT;
            else if (op_txt == u">")
                op = cmp_op::GT;
            else if (op_txt == u"<=")
                op = cmp_op::LTE;
            else if (op_txt == u">=")
                op = cmp_op::GTE;
            int val = (toks[3].kind == lexer::token_kind::NUMBER) ? toks[3].number : 0;
            bool is_gosub = (toks[4].text == u"gosub");
            std::string target = utf16_to_utf8(toks[5].text);
            return cond_jump{toks[1].number, op, val, std::move(target), is_gosub};
        };
        factories_["select"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            select_menu menu;
            for (size_t i = 0; i + 1 < a.size(); i += 2)
            {
                menu.options.push_back({get_str(a, i), get_str(a, i + 1)});
            }
            return menu;
        };
        factories_["spriteset_enable"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return spriteset_enable{get_int(a, 0, 0)};
        };
        factories_["aspritesetpt"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return aspritesetpt{
                get_str(a, 0),
                get_int(a, 1, 0),
                get_int(a, 2, 0),
                get_int(a, 3, 0)};
        };
        factories_["spritesetptwait"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return spritesetptwait{get_int(a, 1, 0), get_str(a, 0)};
        };
        factories_["reset_set"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return reset_set{get_int(a, 0, 0)};
        };

        factories_["wait_on_d"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return wait_on_d{get_int(a, 0, -1)};
        };
        factories_["d_continue"] = [](const arg_list &) -> ret_t
        {
            return d_continue{};
        };
        factories_["gstc"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return gstc{get_int(a, 0)};
        };
        factories_["agpt"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return agpt{get_str(a, 0), get_int(a, 1), get_int(a, 2), get_int(a, 3)};
        };
        factories_["rumble"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return rumble{get_int(a, 0), get_int(a, 1)};
        };
        factories_["gptwait"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return gptwait{get_str(a, 0)};
        };
        factories_["rain_load"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return rain_load{get_str(a, 0)};
        };
        factories_["rain_params"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return rain_params{get_str(a, 0), get_int(a, 1), get_int(a, 2), get_int(a, 3)};
        };
        factories_["rain_pause"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return rain_state{get_str(a, 0, "s0_11"), true};
        };
        factories_["rain_resume"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return rain_state{get_str(a, 0, "s0_11"), false};
        };
        factories_["vol_bgm"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return vol_bgm{get_int(a, 0), get_int(a, 1)};
        };
        factories_["vol_me"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return vol_me{get_int(a, 0), get_int(a, 1), get_int(a, 2)};
        };
        factories_["vol_mix_fade"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return vol_mix_fade{get_int(a, 0)};
        };
        factories_["waitvideo"] = [](const arg_list &) -> ret_t
        {
            return waitvideo{};
        };
        factories_["color_mod2"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            text_color col;
            if (a.size() >= 2 && !a[1].empty() && a[1][0].kind == lexer::token_kind::COLOR)
            {
                col = unpack_rgb(a[1][0].number);
            }
            return color_mod2{get_str(a, 0), col};
        };
        factories_["show_glass"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return screen_fx{"show_glass", get_int(a, 0)};
        };
        factories_["break_glass3"] = [](const arg_list &) -> ret_t
        {
            return screen_fx{"break_glass3", 0};
        };
        factories_["show_whirl"] = [](const arg_list &) -> ret_t
        {
            return screen_fx{"show_whirl", 0};
        };
        factories_["texton"] = [](const arg_list &) -> ret_t
        {
            return texton{};
        };
        factories_["set_window_simple"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return set_window_mode{true, get_int(a, 0, 80)};
        };
        factories_["set_name_window_non"] = [](const arg_list &) -> ret_t
        {
            return set_window_mode{false, 0};
        };
        auto z_order_fn = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return z_order_override{get_str(a, 0), get_str(a, 1)};
        };
        factories_["z_order_override"] = z_order_fn;
        factories_["z_order_override2"] = z_order_fn;
        factories_["blend_mode2"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return blend_mode2{get_str(a, 0), get_str(a, 1)};
        };
        factories_["lips_sprite"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return lips_sprite{get_str(a, 0), get_str(a, 1)};
        };
        factories_["new_chapter"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return chapter_flag{false, get_str(a, 0), get_str(a, 1)};
        };
        factories_["ch_done"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return chapter_flag{true, get_str(a, 0), ""};
        };
        factories_["bg"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            std::string target = get_str(a, 0);
            if (!a.empty() && !a[0].empty() && a[0][0].kind == lexer::token_kind::COLOR)
            {
                char hex_buf[16];
                std::snprintf(hex_buf, sizeof(hex_buf), "#%06x", uint32_t(a[0][0].number) & 0xFFFFFFu);
                target = hex_buf;
            }
            return bg{target, get_int(a, 1, 1), get_int(a, 2, 0)};
        };
        factories_["vsp"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return sprite_vis{get_int(a, 0), get_int(a, 1, 1) != 0};
        };
        factories_["msp"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return sprite_move{get_int(a, 0), get_int(a, 1), get_int(a, 2), 0};
        };
        factories_["amsp"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return sprite_move{get_int(a, 0), get_int(a, 1), get_int(a, 2), get_int(a, 3)};
        };
        factories_["print"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return print_frame{get_int(a, 0, 1), get_int(a, 1, 0)};
        };
        auto bgm_file_fn = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return audio_file{"bgm", 0, get_str(a, 0)};
        };
        factories_["bgm"] = bgm_file_fn;
        factories_["mp3loop"] = bgm_file_fn;
        factories_["wave"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return audio_file{"wave", 0, get_str(a, 0)};
        };
        factories_["waveloop"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return audio_file{"waveloop", 0, get_str(a, 0)};
        };
        factories_["dwave"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return audio_file{"dwave", get_int(a, 0), get_str(a, 1)};
        };
        factories_["spbtn"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return ui_button{get_int(a, 1), get_int(a, 0), 0, 0, 0, 0};
        };
        factories_["btn"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return ui_button{get_int(a, 0), -1, get_int(a, 1), get_int(a, 2), get_int(a, 3), get_int(a, 4)};
        };
        factories_["btnwait"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            int var_idx = (!a.empty() && !a[0].empty()) ? a[0][0].number : 0;
            return btn_wait{var_idx};
        };
        factories_["skip_on"] = [](const arg_list &) -> ret_t
        {
            return skip_on{};
        };
        factories_["skip_off"] = [](const arg_list &) -> ret_t
        {
            return skip_off{};
        };
        factories_["log_reset"] = [](const arg_list &) -> ret_t
        {
            return log_reset{};
        };

        auto anim_fn = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return anim2{get_str(a, 0), get_str(a, 1), get_int(a, 2, 1)};
        };
        factories_["anim"] = anim_fn;
        factories_["anim2"] = anim_fn;
        factories_["waittimer"] = wait_fn;
        factories_["gstt"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return gstc{get_int(a, 0)};
        };
        auto blend_fn = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return blend_mode2{get_str(a, 0), get_str(a, 1)};
        };
        factories_["blend_mode"] = blend_fn;
        factories_["blend_mode2"] = blend_fn;
        factories_["set_scale_center"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return set_scale_center{get_str(a, 0), get_int(a, 1, 0), get_int(a, 2, 0)};
        };
        factories_["vsp2"] = [](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return vsp2{get_str(a, 0), get_int(a, 1, 1) != 0};
        };
    }
    // =========================================================================
    // CONVENIENCE FACADE
    // =========================================================================
    parse_types::script_data load_and_parse_script(
        const std::filesystem::path &script_path,
        const std::filesystem::path &loc_path)
    {
        parser p;
        if (!loc_path.empty())
        {
            p.load_localization(loc_path);
        }
        return p.parse_file(script_path);
    }

    void log_unknown_commands(const parse_types::script_data &script, std::string_view script_name)
    {
        std::map<std::string, std::pair<size_t, std::string>> unknown;

        for (const auto &cmd : script.commands)
        {
            if (const auto *cc = std::get_if<parse_types::custom_call>(&cmd))
            {
                auto &entry = unknown[cc->name];
                entry.first += 1;
                if (entry.second.empty() && !cc->args.empty())
                {
                    for (size_t i = 0; i < cc->args.size(); ++i)
                    {
                        if (i > 0)
                            entry.second += ", ";
                        entry.second += cc->args[i];
                    }
                }
            }
        }

        if (unknown.empty())
        {
            std::cout << "[PARSER] No unknown commands in " << (script_name.empty() ? "<script>" : script_name) << "\n";
            return;
        }

        std::cout << "[PARSER] Unknown commands in " << (script_name.empty() ? "<script>" : script_name)
                  << " (" << unknown.size() << " unique):\n";
        for (const auto &[name, info] : unknown)
        {
            std::cout << "  - " << name << " (x" << info.first << ")";
            if (!info.second.empty())
                std::cout << "  e.g. " << name << " " << info.second;
            std::cout << "\n";
        }
    }

} // namespace umi
