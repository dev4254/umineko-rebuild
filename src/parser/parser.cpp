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
            parse_types::dialogue_segment &current_seg,
            std::vector<parse_types::dialogue_segment> &out_segments)
        {
            auto flush_style_change = [&](parse_types::text_color next_col,
                                          parse_types::truth_color next_truth,
                                          bool next_italic)
            {
                const bool changed = (next_col.r != cur_color.r ||
                                      next_col.g != cur_color.g ||
                                      next_col.b != cur_color.b ||
                                      next_truth != cur_truth ||
                                      next_italic != cur_italic);

                if (changed && !current_seg.text.empty())
                {
                    current_seg.end_act = parse_types::segment_end_act::CONTINUE;
                    out_segments.push_back(std::move(current_seg));
                    current_seg = {};
                }

                cur_color = next_col;
                cur_truth = next_truth;
                cur_italic = next_italic;

                current_seg.color = cur_color;
                current_seg.truth = cur_truth;
                current_seg.is_italic = cur_italic;
            };

            auto sync_style = [&]()
            {
                parse_types::truth_color next_truth = parse_types::truth_color::NONE;
                parse_types::text_color next_color{255, 255, 255};
                bool next_italic = false;

                for (char tag : tag_stack)
                {
                    if (tag == 'r')
                    {
                        next_truth = parse_types::truth_color::RED;
                        next_color = {255, 60, 60};
                    }
                    else if (tag == 'b')
                    {
                        next_truth = parse_types::truth_color::BLUE;
                        next_color = {80, 170, 255};
                    }
                    else if (tag == 'g')
                    {
                        next_truth = parse_types::truth_color::GOLD;
                        next_color = {255, 215, 0};
                    }
                    else if (tag == 'i')
                    {
                        next_italic = true;
                    }
                }
                flush_style_change(next_color, next_truth, next_italic);
            };

            size_t i = 0;
            while (i < raw.size())
            {
                if (raw[i] == u'`')
                {
                    ++i;
                    continue;
                }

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
                        current_seg.text.push_back('\n');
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
                        raw.substr(i).starts_with(u"{a:") ||
                        raw.substr(i).starts_with(u"{e:") ||
                        raw.substr(i).starts_with(u"{m:"))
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
                current_seg.text += utf16_to_utf8(raw.substr(i, char_len));
                i += char_len;
            }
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
    // =========================================================================
    // PARSER IMPLEMENTATION
    // =========================================================================

    int parser::resolve_var_index(const lexer::token &tok, bool is_str)
    {
        const std::string raw = to_lower_ascii(tok.text);
        // if '%' or '$' is followed by a number (for example, %10, %900, $1) - we return its number as it is
        if (!raw.empty() && std::isdigit(static_cast<unsigned char>(raw[0])))
            return tok.number;
        if (raw.size() > 1 && (raw[0] == '%' || raw[0] == '$') && std::isdigit(static_cast<unsigned char>(raw[1])))
            return tok.number;

        // if the name is alphabetic %blabla - we issue our unique slot >= 10000
        std::string key = raw;
        if (!key.empty() && (key[0] == '%' || key[0] == '$'))
            key.erase(0, 1);

        auto &table = is_str ? named_str_vars_ : named_int_vars_;
        int &next_id = is_str ? next_named_str_idx_ : next_named_int_idx_;

        if (auto it = table.find(key); it != table.end())
            return it->second;

        const int assigned = next_id++;
        table.emplace(std::move(key), assigned);
        return assigned;
    }

    std::string parser::get_str(const std::vector<std::vector<lexer::token>> &args, size_t idx, std::string def)
    {
        if (idx >= args.size() || args[idx].empty())
            return def;
        if (args[idx].size() == 1 && args[idx][0].kind == lexer::token_kind::STRING_VARIABLE)
            return "$" + std::to_string(resolve_var_index(args[idx][0], true));

        std::string res;
        for (size_t i = 0; i < args[idx].size(); ++i)
        {
            const auto &tok = args[idx][i];
            if (tok.kind == lexer::token_kind::IDENTIFIER &&
                i + 3 < args[idx].size() &&
                args[idx][i + 1].kind == lexer::token_kind::LBRACKET &&
                args[idx][i + 3].kind == lexer::token_kind::RBRACKET)
            {
                const std::string arr_name = to_lower_ascii(tok.text);
                const auto &idx_tok = args[idx][i + 2];
                int lit = 0, v_idx = -1;
                if (idx_tok.kind == lexer::token_kind::VARIABLE)
                    v_idx = resolve_var_index(idx_tok, false);
                else if (idx_tok.kind == lexer::token_kind::NUMBER)
                    lit = idx_tok.number;

                res += "@arr:" + arr_name + ":" + std::to_string(lit) + ":" + std::to_string(v_idx);
                i += 3;
            }
            else if (tok.kind == lexer::token_kind::VARIABLE)
                res += "%" + std::to_string(resolve_var_index(tok, false));
            else if (tok.kind == lexer::token_kind::STRING_VARIABLE)
                res += "$" + std::to_string(resolve_var_index(tok, true));
            else if (tok.kind == lexer::token_kind::COLOR)
                res += std::to_string(tok.number);
            else
                res += utf16_to_utf8(tok.text);
        }
        return res;
    }

    parser::parser()
    {
        register_factories();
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
        return parse_source(*content, script_filepath.filename().string(), script_filepath);
    }
    parse_types::script_data parser::parse_source(std::u16string_view source, std::string_view file_name, const std::filesystem::path &current_file)
    {
        named_int_vars_.clear();
        named_str_vars_.clear();
        next_named_int_idx_ = 10000;
        next_named_str_idx_ = 10000;

        block_stack_.clear();

        // auxiliary lambda for parsing one command from a slice of tokens (for inline if / inline else)
        auto parse_inline_tokens = [&](const std::vector<lexer::token> &sub_toks) -> std::optional<parse_types::command>
        {
            if (sub_toks.empty() || sub_toks[0].kind != lexer::token_kind::IDENTIFIER)
                return std::nullopt;

            const std::string sub_name = to_lower_ascii(sub_toks[0].text);
            if (sub_name.starts_with("msgwnd_"))
                return parse_types::custom_call{"msgwnd", {sub_name.substr(7)}};


            if (auto sub_it = factories_.find(sub_name); sub_it != factories_.end())
                return sub_it->second(sub_toks);

            size_t a_start = (sub_toks.size() > 1 && sub_toks[1].kind == lexer::token_kind::COMMA) ? 2 : 1;
            auto a = split_args(sub_toks, a_start);
            parse_types::custom_call cc{sub_name, {}};
            for (size_t k = 0; k < a.size(); ++k)
                cc.args.push_back(get_str(a, k));
            return cc;
        };

        // stores the index of the previous one-line if_cmd so that the next line `else <cmd>` can be tied to it
        std::optional<size_t> last_standalone_if_pc;

        std::optional<std::string> active_func_skip_label;
        size_t func_skip_counter = 0;

        parse_types::script_data result;
        active_label_.clear();
        const std::u16string preprocessed = prep_.process(source, current_file);
        lexer::lex_result lex = lexer::tokenize(preprocessed, file_name);
        result.diagnostics = std::move(lex.diagnostics);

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
                else if (first.kind == lexer::token_kind::FUNC_LABEL)
                {
                    // if the previous function was not closed with an explicit return before the announcement of the new one, we close its label here
                    if (active_func_skip_label.has_value())
                    {
                        result.labels[*active_func_skip_label] = result.commands.size();
                        active_func_skip_label.reset();
                    }

                    const std::string skip_lbl = "__fn_skip_" + std::to_string(++func_skip_counter);
                    active_func_skip_label = skip_lbl;
                    result.commands.push_back(parse_types::goto_cmd{skip_lbl});

                    std::string fn_label = "&" + to_lower_ascii(first.text);
                    result.labels[fn_label] = result.commands.size();
                }

                else if (first.kind == lexer::token_kind::IDENTIFIER &&
                        (first.text == u"d" || first.text == u"d2"))
                {
                    parse_types::dialogue dlg;
                    dlg.label_id = active_label_;
                    dlg.is_async = (first.text == u"d2");
                    dlg.segments = parse_japanese_segments(line_tokens);
                    result.commands.push_back(std::move(dlg));
                }

                else if (first.kind == lexer::token_kind::IDENTIFIER)
                {
                    std::string cmd_name = to_lower_ascii(first.text);
                    if (cmd_name.starts_with("msgwnd_"))
                    {
                        result.commands.push_back(parse_types::custom_call{"msgwnd", {cmd_name.substr(7)}});
                    }
                    else {
                    
                        const size_t current_line_pc = result.commands.size();
                        bool is_standalone_if_line = false;

                        auto it = factories_.find(cmd_name);
                        if (it != factories_.end())
                        {
                            if (cmd_name == "end" && !block_stack_.empty())
                            {
                                const auto blk = block_stack_.back();
                                block_stack_.pop_back();

                                if (blk.kind == block_kind::for_block)
                                {
                                    auto &fl = std::get<parse_types::for_loop>(result.commands[blk.start_pc]);
                                    fl.end_pc = result.commands.size() + 1;
                                    result.commands.push_back(parse_types::for_end{fl.var_index, blk.start_pc});
                                }
                                else if (blk.kind == block_kind::if_block)
                                {
                                    const size_t after_end_pc = result.commands.size() + 1;
                                    if (blk.else_pc > 0)
                                    {
                                        auto &ec = std::get<parse_types::else_cmd>(result.commands[blk.else_pc]);
                                        ec.skip_to_pc = after_end_pc;
                                    }
                                    else
                                    {
                                        auto &ic = std::get<parse_types::if_cmd>(result.commands[blk.start_pc]);
                                        ic.skip_to_pc = after_end_pc;
                                    }
                                    result.commands.push_back(parse_types::if_end{});
                                }
                            }
                            else if (cmd_name == "else")
                            {
                                const bool has_inline_body = (line_tokens.size() > 1);

                                // Option A: 'else' closes a multi-line 'if ... then' block
                                if (!block_stack_.empty() && block_stack_.back().kind == block_kind::if_block)
                                {
                                    auto &blk = block_stack_.back();
                                    const size_t else_idx = result.commands.size();
                                    result.commands.push_back(parse_types::else_cmd{0});

                                    auto &ic = std::get<parse_types::if_cmd>(result.commands[blk.start_pc]);
                                    ic.skip_to_pc = else_idx + 1;
                                    blk.else_pc = else_idx;

                                    // support for one-line `else <cmd>` inside `if ... then ... else <cmd>`
                                    if (has_inline_body)
                                    {
                                        std::vector<lexer::token> sub_toks(line_tokens.begin() + 1, line_tokens.end());
                                        if (auto sub_cmd = parse_inline_tokens(sub_toks))
                                            result.commands.push_back(std::move(*sub_cmd));

                                        auto &ec = std::get<parse_types::else_cmd>(result.commands[else_idx]);
                                        ec.skip_to_pc = result.commands.size();
                                        block_stack_.pop_back();
                                    }
                                }
                                // 'else <cmd>' immediately after the one-line 'if'
                                else if (last_standalone_if_pc.has_value() && has_inline_body)
                                {
                                    const size_t if_pc = *last_standalone_if_pc;
                                    const size_t else_idx = result.commands.size();
                                    result.commands.push_back(parse_types::else_cmd{0});

                                    auto &ic = std::get<parse_types::if_cmd>(result.commands[if_pc]);
                                    ic.skip_to_pc = else_idx + 1;

                                    std::vector<lexer::token> sub_toks(line_tokens.begin() + 1, line_tokens.end());
                                    if (auto sub_cmd = parse_inline_tokens(sub_toks))
                                        result.commands.push_back(std::move(*sub_cmd));

                                    auto &ec = std::get<parse_types::else_cmd>(result.commands[else_idx]);
                                    ec.skip_to_pc = result.commands.size();
                                }
                            }
                            else if (auto cmd = it->second(line_tokens))
                            {
                                if (cmd_name == "for")
                                {
                                    block_stack_.push_back({block_kind::for_block, result.commands.size(), 0});
                                    result.commands.push_back(std::move(*cmd));
                                }
                                else if (cmd_name == "if")
                                {
                                    auto &ic = std::get<parse_types::if_cmd>(*cmd);
                                    if (ic.target_label == "__THEN__")
                                    {
                                        block_stack_.push_back({block_kind::if_block, result.commands.size(), 0});
                                        result.commands.push_back(std::move(*cmd));
                                    }
                                    else if (ic.target_label == "__INLINE__")
                                    {
                                        const size_t sub_idx = ic.inline_token_idx;
                                        if (sub_idx > 0 && sub_idx < line_tokens.size())
                                        {
                                            std::vector<lexer::token> sub_toks(line_tokens.begin() + sub_idx, line_tokens.end());
                                            ic.skip_to_pc = result.commands.size() + 2;
                                            result.commands.push_back(std::move(*cmd));

                                            if (auto sub_cmd = parse_inline_tokens(sub_toks))
                                                result.commands.push_back(std::move(*sub_cmd));

                                            is_standalone_if_line = true;
                                        }
                                    }
                                    else
                                    {
                                        // one-line `if ... goto / gosub / return`
                                        ic.skip_to_pc = result.commands.size() + 1;
                                        result.commands.push_back(std::move(*cmd));
                                        is_standalone_if_line = true;
                                    }
                                }
                                else
                                {
                                    result.commands.push_back(std::move(*cmd));
                                    if (cmd_name == "return" && active_func_skip_label.has_value() && block_stack_.empty())
                                    {
                                        result.labels[*active_func_skip_label] = result.commands.size();
                                        active_func_skip_label.reset();
                                    }
                                }
                            }
                        }
                        else
                        {
                            parse_types::custom_call cc;
                            cc.name = cmd_name;
                            size_t a_start = (line_tokens.size() > 1 && line_tokens[1].kind == lexer::token_kind::COMMA) ? 2 : 1;
                            auto a = split_args(line_tokens, a_start);
                            for (size_t idx = 0; idx < a.size(); ++idx)
                                cc.args.push_back(get_str(a, idx));
                            result.commands.push_back(std::move(cc));
                        }
                        last_standalone_if_pc = is_standalone_if_line ? std::optional<size_t>(current_line_pc) : std::nullopt;
                    }
                }
                line_tokens.clear();
            }
            else
            {
                line_tokens.push_back(tok);
            }
        }

        if (active_func_skip_label.has_value())
            result.labels[*active_func_skip_label] = result.commands.size();

        result.changes = prep_.changes();
        result.defines = prep_.defines();
        return result;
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
                if (!current_seg.text.empty())
                {
                    current_seg.end_act = parse_types::segment_end_act::CONTINUE;
                    segments.push_back(std::move(current_seg));
                    current_seg = {};
                }
                cur_color = unpack_rgb(tok.number);
                current_seg.color = cur_color;
                current_seg.truth = cur_truth;
                current_seg.is_italic = cur_italic;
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
                    current_seg, segments);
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

        auto get_int = [](const std::vector<std::vector<lexer::token>> &args, size_t idx, int def = 0) -> int
        {
            if (idx >= args.size() || args[idx].empty())
                return def;
            const auto &tok = args[idx][0];
            if (tok.kind == lexer::token_kind::NUMBER)
                return tok.number;
            if (tok.kind == lexer::token_kind::IDENTIFIER)
            {
                std::string key = to_lower_ascii(tok.text);
                if (key == "on")
                    return 1;
                if (key == "off")
                    return 0;
            }
            return def;
        };

        auto get_int_arg = [this](const std::vector<std::vector<lexer::token>> &args, size_t idx, int def = 0) -> int_arg
        {
            if (idx >= args.size() || args[idx].empty())
                return int_arg{def};

            const auto &toks = args[idx];
            int_arg res;
            int sign = 1;

            for (size_t i = 0; i < toks.size(); ++i)
            {
                const auto &t = toks[i];
                if (t.kind == lexer::token_kind::MINUS)
                {
                    sign = -1;
                }
                else if (t.kind == lexer::token_kind::PLUS)
                {
                    sign = 1;
                }
                else if (t.kind == lexer::token_kind::VARIABLE)
                {
                    res.var_idx = resolve_var_index(t, false);
                    res.var_sign = sign;
                    sign = 1;
                }
                else if (t.kind == lexer::token_kind::NUMBER)
                {
                    res.literal += sign * t.number;
                    sign = 1;
                }
                else if (t.kind == lexer::token_kind::IDENTIFIER)
                {
                    std::string key = to_lower_ascii(t.text);
                    int v = 0;
                    if (key == "on")
                        v = 1;
                    else if (key == "off")
                        v = 0;
                    res.literal += sign * v;
                    sign = 1;
                }
                else if (t.kind == lexer::token_kind::IDENTIFIER &&
                      i + 3 < toks.size() &&
                      toks[i + 1].kind == lexer::token_kind::LBRACKET &&
                      toks[i + 3].kind == lexer::token_kind::RBRACKET)
                {
                    res.arr_name = to_lower_ascii(t.text);
                    res.var_sign = sign;
                    const auto &idx_t = toks[i + 2];
                    if (idx_t.kind == lexer::token_kind::VARIABLE)
                        res.arr_idx_var = resolve_var_index(idx_t, false);
                    else if (idx_t.kind == lexer::token_kind::NUMBER)
                        res.arr_idx_lit = idx_t.number;
                    sign = 1;
                    i += 3;
                }
            }
            return res;
        };

        auto default_flush_dur = [](int eff) -> int
        {
            if (eff <= 1)
                return 0;
            if (eff == 2 || eff == 6 || eff == 10)
                return 180;
            if (eff == 80)
                return 120;
            if (eff >= 22 && eff <= 28)
                return 550;
            if (eff >= 40)
                return 700;
            return 350;
        };
        factories_["flush"] = [this, get_int, get_int_arg, default_flush_dur](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            const int eff = get_int(a, 0, 10);
            return flush{get_int_arg(a, 0, 10), get_int_arg(a, 1, default_flush_dur(eff)), get_str(a, 2)};
        };
        factories_["flush2"] = [this, get_int, get_int_arg, default_flush_dur](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            const int eff = get_int(a, 0, 10);
            return flush2{get_int_arg(a, 0, 10), get_int_arg(a, 1, default_flush_dur(eff)), get_str(a, 2)};
        };
        
        // --- Standard NScripter / ONScripter-RU commands ---
        factories_["lsp"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return lsp{get_int_arg(a, 0), get_str(a, 1), get_int_arg(a, 2), get_int_arg(a, 3), true};
        };
        factories_["lsph"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return lsp{get_int_arg(a, 0), get_str(a, 1), get_int_arg(a, 2), get_int_arg(a, 3), false};
        };
        factories_["vsp"] = [get_int, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return vsp{get_int_arg(a, 0), get_int(a, 1, 1) != 0};
        };
        factories_["msp"] = [get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return msp{get_int_arg(a, 0), get_int_arg(a, 1), get_int_arg(a, 2)};
        };
        factories_["amsp"] = [get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return amsp{get_int_arg(a, 0), get_int_arg(a, 1), get_int_arg(a, 2), get_int_arg(a, 3)};
        };
        factories_["evict_res"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return evict_res_cmd{get_str(a, 0)};
        };

        factories_["bg"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            std::string target = get_str(a, 0);
            if (!a.empty() && !a[0].empty() && a[0][0].kind == lexer::token_kind::COLOR)
            {
                char hex_buf[16];
                std::snprintf(hex_buf, sizeof(hex_buf), "#%06x", uint32_t(a[0][0].number) & 0xFFFFFFu);
                target = hex_buf;
            }
            return bg{target, get_int_arg(a, 1, 1), get_int_arg(a, 2, 0)};
        };
        factories_["print"] = [get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return print{get_int_arg(a, 0, 1), get_int_arg(a, 1, 0)};
        };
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
        auto wait_fn = [get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return waits{get_int_arg(a, 0)};
        };
        factories_["wait"] = wait_fn;
        factories_["waits"] = wait_fn;
        factories_["waittimer"] = wait_fn;
        factories_["wait2"] = [get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return wait2{get_int_arg(a, 0)};
        };
        auto bgm_fn = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return bgm{get_str(a, 0)};
        };
        factories_["bgm"] = bgm_fn;
        factories_["mp3loop"] = bgm_fn;
        factories_["wave"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return wave{get_str(a, 0)};
        };
        factories_["waveloop"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return waveloop{get_str(a, 0)};
        };
        factories_["dwave"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return dwave{get_int_arg(a, 0), get_str(a, 1)};
        };
        factories_["mpegplay"] = [this, get_int](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return mpegplay{get_str(a, 0), get_int(a, 1, 1) != 0};
        };
        factories_["textoff"] = [](const arg_list &) -> ret_t
        {
            return textoff{};
        };
        factories_["texton"] = [](const arg_list &) -> ret_t
        {
            return texton{};
        };
        factories_["goto"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return goto_cmd{get_str(a, 0)};
        };
        factories_["gosub"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return gosub{get_str(a, 0)};
        };
        factories_["end"] = [](const arg_list &) -> ret_t
        {
            return end{};
        };
        factories_["return"] = [](const arg_list &) -> ret_t
        {
            return return_cmd{};
        };
        factories_["mov"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() < 2 || a[0].empty())
                return std::nullopt;
            if (a[0][0].kind == lexer::token_kind::VARIABLE)
                return mov{resolve_var_index(a[0][0], false), get_int_arg(a, 1), false, ""};
            if (a[0][0].kind == lexer::token_kind::STRING_VARIABLE)
                return mov{resolve_var_index(a[0][0], true), 0, true, get_str(a, 1)};
            if (a[0].size() >= 4 &&
                a[0][0].kind == lexer::token_kind::IDENTIFIER &&
                a[0][1].kind == lexer::token_kind::LBRACKET &&
                a[0][3].kind == lexer::token_kind::RBRACKET)
            {
                const std::string name = to_lower_ascii(a[0][0].text);
                std::vector<std::vector<lexer::token>> idx_wrap = {{a[0][2]}};
                return arr_set{name, get_int_arg(idx_wrap, 0, 0), get_int_arg(a, 1, 0), get_str(a, 1)};
            }

            return std::nullopt;
        };
        factories_["add"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() < 2 || a[0].empty())
                return std::nullopt;
            if (a[0][0].kind == lexer::token_kind::VARIABLE)
                return add{resolve_var_index(a[0][0], false), get_int_arg(a, 1), false, ""};
            if (a[0][0].kind == lexer::token_kind::STRING_VARIABLE)
                return add{resolve_var_index(a[0][0], true), 0, true, get_str(a, 1)};
            return std::nullopt;
        };
        factories_["else"] = [](const arg_list &) -> ret_t
        {
            return else_cmd{0};
        };
        factories_["if"] = [this](const arg_list &toks) -> ret_t
        {
            auto parse_single_cond = [&](size_t &idx, cond_expr &out) -> bool
            {
                if (toks[idx].kind == lexer::token_kind::STRING_VARIABLE)
                {
                    out.is_str = true;
                    out.lhs_str_var = resolve_var_index(toks[idx], true);
                    ++idx;
                    if (idx >= toks.size())
                        return false;
                    const auto &op_tok = toks[idx].text;
                    if (op_tok == u"==" || op_tok == u"=")
                        out.op = cmp_op::EQ;
                    else if (op_tok == u"!=" || op_tok == u"<>")
                        out.op = cmp_op::NEQ;
                    else
                        return false;
                    ++idx;
                    if (idx >= toks.size())
                        return false;
                    out.rhs_str = utf16_to_utf8(toks[idx].text);
                    if (toks[idx].kind == lexer::token_kind::STRING_VARIABLE)
                        out.rhs_str = "$" + std::to_string(resolve_var_index(toks[idx], true));
                    ++idx;
                    return true;
                }

                if (idx >= toks.size())
                    return false;
                if (toks[idx].kind == lexer::token_kind::VARIABLE)
                {
                    out.lhs.var_idx = resolve_var_index(toks[idx], false);
                    out.lhs.var_sign = 1;
                }
                else if (toks[idx].kind == lexer::token_kind::NUMBER)
                {
                    out.lhs.literal = toks[idx].number;
                }
                else
                {
                    return false;
                }
                ++idx;
                if (idx >= toks.size())
                    return false;
                const auto &t1 = toks[idx].text;
                if (idx + 1 < toks.size() && (toks[idx + 1].text == u"=" || toks[idx + 1].text == u">"))
                {
                    if (t1 == u"=")
                        out.op = cmp_op::EQ;
                    else if (t1 == u"!")
                        out.op = cmp_op::NEQ;
                    else if (t1 == u"<" && toks[idx + 1].text == u"=")
                        out.op = cmp_op::LTE;
                    else if (t1 == u"<" && toks[idx + 1].text == u">")
                        out.op = cmp_op::NEQ;
                    else if (t1 == u">" && toks[idx + 1].text == u"=")
                        out.op = cmp_op::GTE;
                    else
                        return false;
                    idx += 2;
                }
                else
                {
                    if (t1 == u"==" || t1 == u"=")
                        out.op = cmp_op::EQ;
                    else if (t1 == u"!=" || t1 == u"<>")
                        out.op = cmp_op::NEQ;
                    else if (t1 == u"<")
                        out.op = cmp_op::LT;
                    else if (t1 == u">")
                        out.op = cmp_op::GT;
                    else if (t1 == u"<=")
                        out.op = cmp_op::LTE;
                    else if (t1 == u">=")
                        out.op = cmp_op::GTE;
                    else
                        return false;
                    idx += 1;
                }
                if (idx >= toks.size())
                    return false;
                if (toks[idx].kind == lexer::token_kind::VARIABLE)
                {
                    out.rhs.var_idx = resolve_var_index(toks[idx], false);
                    out.rhs.var_sign = 1;
                }
                else if (toks[idx].kind == lexer::token_kind::NUMBER)
                {
                    out.rhs.literal = toks[idx].number;
                }
                else
                {
                    return false;
                }
                ++idx;
                return true;
            };
            size_t idx = 1;
            cond_expr c1;
            if (!parse_single_cond(idx, c1) || idx >= toks.size())
                return std::nullopt;
            logic_op join = logic_op::NONE;
            cond_expr c2;
            const std::string maybe_logic = to_lower_ascii(toks[idx].text);
            if (maybe_logic == "and" || maybe_logic == "or")
            {
                join = (maybe_logic == "and") ? logic_op::AND : logic_op::OR;
                ++idx;
                if (!parse_single_cond(idx, c2) || idx >= toks.size())
                    return std::nullopt;
            }

            const std::string kw = to_lower_ascii(toks[idx].text);

            if (kw == "then")
                return if_cmd{c1, join, c2, "__THEN__", false, 0, idx};

            if (kw == "return")
                return if_cmd{c1, join, c2, "__RETURN__", false, 0, idx};

            if ((kw == "goto" || kw == "gosub") && idx + 1 < toks.size())
            {
                std::string target = utf16_to_utf8(toks[idx + 1].text);
                return if_cmd{c1, join, c2, std::move(target), (kw == "gosub"), 0, idx};
            }

            return if_cmd{c1, join, c2, "__INLINE__", false, 0, idx};

        };
        factories_["select"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            select menu;
            for (size_t i = 0; i + 1 < a.size(); i += 2)
                menu.options.push_back({get_str(a, i), get_str(a, i + 1)});
            return menu;
        };
        factories_["spbtn"] = [get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return spbtn{get_int_arg(a, 0), get_int_arg(a, 1)};
        };
        factories_["btn"] = [get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return btn{get_int_arg(a, 0), get_int_arg(a, 1), get_int_arg(a, 2), get_int_arg(a, 3), get_int_arg(a, 4)};
        };
        factories_["btnwait"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            int var_idx = (!a.empty() && !a[0].empty()) ? resolve_var_index(a[0][0], false) : 0;
            return btnwait{var_idx};
        };
        factories_["call"] = [this](const arg_list &toks) -> ret_t
        {
            if (toks.size() < 2)
                return std::nullopt;
            std::string fn_name = to_lower_ascii(toks[1].text);
            if (!fn_name.empty() && fn_name.front() == '&')
                fn_name.erase(0, 1);
            size_t arg_start = 2;
            if (arg_start < toks.size() && toks[arg_start].kind == lexer::token_kind::COMMA)
                ++arg_start;
            auto a = split_args(toks, arg_start);
            call cmd;
            cmd.func_name = std::move(fn_name);
            for (size_t i = 0; i < a.size(); ++i)
                cmd.args.push_back(get_str(a, i));
            return cmd;
        };
        factories_["rotate"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() < 2)
                return std::nullopt;
            return rotate{get_str(a, 0), get_int_arg(a, 1, 0), get_int_arg(a, 2, 0)};
        };

        factories_["csp"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (!a.empty() && !a[0].empty() && a[0][0].kind == lexer::token_kind::IDENTIFIER)
            {
                return csp{0, get_str(a, 0)};
            }
            return csp{get_int_arg(a, 0, -1), ""};
        };

        factories_["btndef"] = [](const arg_list &) -> ret_t
        {
            return btndef{};
        };
        factories_["transbtn"] = [](const arg_list &) -> ret_t
        {
            return transbtn{};
        };
        factories_["exbtn"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() < 2)
                return std::nullopt;
            return exbtn{get_int_arg(a, 0), get_int_arg(a, 1), get_str(a, 2)};
        };
        factories_["exbtn_d"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return exbtn_d{get_str(a, 0)};
        };
        factories_["sub"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() >= 2 && !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE)
                return sub{resolve_var_index(a[0][0], false), get_int_arg(a, 1)};
            return std::nullopt;
        };
        factories_["mul"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() >= 2 && !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE)
                return mul{resolve_var_index(a[0][0], false), get_int_arg(a, 1)};
            return std::nullopt;
        };
        factories_["div"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() >= 2 && !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE)
                return div{resolve_var_index(a[0][0], false), get_int_arg(a, 1)};
            return std::nullopt;
        };
        factories_["cprint"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            cprint cmd;
            for (size_t i = 0; i < a.size(); ++i)
                cmd.parts.push_back(get_str(a, i));
            return cmd;
        };
        factories_["for"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            if (toks.size() < 4 || toks[1].kind != lexer::token_kind::VARIABLE)
                return std::nullopt;
            const int loop_var = resolve_var_index(toks[1], false);
            size_t to_idx = 0;
            size_t do_idx = toks.size();
            for (size_t i = 2; i < toks.size(); ++i)
            {
                if (toks[i].kind == lexer::token_kind::IDENTIFIER)
                {
                    const std::string kw = to_lower_ascii(toks[i].text);
                    if (kw == "to" && to_idx == 0)
                        to_idx = i;
                    else if (kw == "do")
                        do_idx = i;
                }
            }
            if (to_idx == 0 || to_idx + 1 >= do_idx)
                return std::nullopt;
            std::vector<lexer::token> limit_toks(toks.begin() + to_idx + 1, toks.begin() + do_idx);
            std::vector<std::vector<lexer::token>> wrapped = {std::move(limit_toks)};
            return for_loop{loop_var, get_int_arg(wrapped, 0, 0), 0};
        };
        factories_["inc"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (!a.empty() && !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE)
                return inc{resolve_var_index(a[0][0], false)};
            return std::nullopt;
        };
        factories_["dec"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (!a.empty() && !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE)
                return dec{resolve_var_index(a[0][0], false)};
            return std::nullopt;
        };
        factories_["rnd"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() >= 2 && !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE)
                return rnd_cmd{resolve_var_index(a[0][0], false), get_int_arg(a, 1, 100)};
            return std::nullopt;
        };
        factories_["rnd2"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() >= 3 && !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE)
                return rnd2_cmd{resolve_var_index(a[0][0], false), get_int_arg(a, 1, 0), get_int_arg(a, 2, 100)};
            return std::nullopt;
        };
        factories_["mod"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() >= 2 && !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE)
                return mod_cmd{resolve_var_index(a[0][0], false), get_int_arg(a, 1, 1)};
            return std::nullopt;
        };
        factories_["abs"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (!a.empty() && !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE)
                return abs_cmd{resolve_var_index(a[0][0], false)};
            return std::nullopt;
        };
        factories_["len"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() >= 2 && !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE)
                return len_cmd{resolve_var_index(a[0][0], false), get_str(a, 1)};
            return std::nullopt;
        };
        factories_["mid"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() >= 4 && !a[0].empty() && a[0][0].kind == lexer::token_kind::STRING_VARIABLE)
                return mid_cmd{resolve_var_index(a[0][0], true), get_str(a, 1), get_int_arg(a, 2, 0), get_int_arg(a, 3, 0)};
            return std::nullopt;
        };
        factories_["split"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() >= 4 && !a[0].empty() && a[0][0].kind == lexer::token_kind::STRING_VARIABLE)
                return split_cmd{resolve_var_index(a[0][0], true), get_str(a, 1), get_str(a, 2), get_int_arg(a, 3, 0)};
            return std::nullopt;
        };
        factories_["atoi"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() >= 2 && !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE)
                return atoi_cmd{resolve_var_index(a[0][0], false), get_str(a, 1)};
            return std::nullopt;
        };
        factories_["itoa"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() >= 2 && !a[0].empty() && a[0][0].kind == lexer::token_kind::STRING_VARIABLE)
                return itoa_cmd{resolve_var_index(a[0][0], true), get_int_arg(a, 1, 0)};
            return std::nullopt;
        };
        factories_["gettimer"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (!a.empty() && !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE)
                return gettimer_cmd{resolve_var_index(a[0][0], false)};
            return std::nullopt;
        };
        factories_["get_screen_size"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() >= 2 &&
                !a[0].empty() && a[0][0].kind == lexer::token_kind::VARIABLE &&
                !a[1].empty() && a[1][0].kind == lexer::token_kind::VARIABLE)
            {
                return get_screen_size_cmd{resolve_var_index(a[0][0], false), resolve_var_index(a[1][0], false)};
            }
            return std::nullopt;
        };
        factories_["get"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            get_cmd cmd;
            for (size_t i = 0; i < a.size(); ++i)
            {
                if (a[i].empty())
                    continue;
                if (a[i][0].kind == lexer::token_kind::VARIABLE)
                {
                    cmd.targets.push_back({false, resolve_var_index(a[i][0], false)});
                }
                else if (a[i][0].kind == lexer::token_kind::STRING_VARIABLE)
                {
                    cmd.targets.push_back({true, resolve_var_index(a[i][0], true)});
                }
            }
            if (cmd.targets.empty())
                return std::nullopt;
            return cmd;
        };
        factories_["play_bgm"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.empty())
                return std::nullopt;
            return play_bgm_file_cmd{get_str(a, 0), get_int_arg(a, 1, 100), get_int_arg(a, 2, 1)};
        };

        factories_["play_se"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() < 2)
                return std::nullopt;
            return play_se_file_cmd{get_int_arg(a, 0, 0), get_str(a, 1), get_int_arg(a, 2, 100)};
        };

        factories_["play_me"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() < 2)
                return std::nullopt;
            return play_me_file_cmd{get_int_arg(a, 0, 1), get_str(a, 1), get_int_arg(a, 2, 100)};
        };

        // --- Low-level HAL Stage Slot Primitives ---

        factories_["load_tex"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() < 2)
                return std::nullopt;
            return load_tex_cmd{get_str(a, 0), get_str(a, 1)};
        };

        factories_["free_slot"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.empty())
                return std::nullopt;
            return free_slot_cmd{get_str(a, 0)};
        };

        factories_["set_slot"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() < 3)
                return std::nullopt;
            return set_slot_cmd{
                get_str(a, 0),
                get_str(a, 1),
                get_int_arg(a, 2, 0),
                get_int_arg(a, 3, 0),
                get_str(a, 2)};
        };


        // --- Standard NScripter Audio / Camera / Window Commands ---

        factories_["stop"] = [](const arg_list &) -> ret_t
        {
            return stop_cmd{};
        };

        factories_["bgmvol"] = [get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return bgmvol_cmd{get_int_arg(a, 0, 100), get_int_arg(a, 1, 0)};
        };

        factories_["dwavestop"] = [get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return dwavestop_cmd{get_int_arg(a, 0, -1)};
        };

        factories_["chvol"] = [get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() < 2)
                return std::nullopt;
            return chvol_cmd{get_int_arg(a, 0, 0), get_int_arg(a, 1, 100), get_int_arg(a, 2, 0)};
        };

        factories_["quakex"] = [get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() < 2)
                return std::nullopt;
            return quakex_cmd{get_int_arg(a, 0, 0), get_int_arg(a, 1, 0)};
        };

        factories_["quakey"] = [get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() < 2)
                return std::nullopt;
            return quakey_cmd{get_int_arg(a, 0, 0), get_int_arg(a, 1, 0)};
        };

        factories_["d_name"] = [this](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return d_name_cmd{get_str(a, 0)};
        };

        factories_["setwindow4"] = [get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return setwindow4_cmd{get_int_arg(a, 0, 0)};
        };

        factories_["stopvideo"] = [](const arg_list &) -> ret_t
        {
            return stopvideo_cmd{};
        };
        factories_["vcutplay"] = [this, get_int, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.empty())
                return std::nullopt;
            return vcutplay{
                get_str(a, 0),
                get_int_arg(a, 1, 0),
                get_int_arg(a, 2, 0),
                get_int(a, 3, 0) != 0};
        };

        factories_["animationplay"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() < 2)
                return std::nullopt;
            return animationplay{get_str(a, 0), get_str(a, 1), get_int_arg(a, 2, 1)};
        };
        factories_["skip_on"] = [](const arg_list &) -> ret_t
        {
            return skip_on{};
        };
        factories_["skip_off"] = [](const arg_list &) -> ret_t
        {
            return skip_off{};
        };
        factories_["waitvideo"] = [](const arg_list &) -> ret_t
        {
            return waitvideo{};
        };
        factories_["waitvoice"] = [get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return waitvoice{get_int_arg(a, 0, 0)};
        };
        factories_["wait_on_d"] = [get_int](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            return wait_on_d{get_int(a, 0, -1)};
        };
        factories_["d_continue"] = [](const arg_list &) -> ret_t
        {
            return d_continue{};
        };
        factories_["shsm"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.empty())
                return std::nullopt;
            return shsm_cmd{get_str(a, 0), get_int_arg(a, 1, 10000)};
        };
        factories_["arr"] = [this, get_int_arg](const arg_list &toks) -> ret_t
        {
            auto a = split_args(toks, 1);
            if (a.size() < 3 || a[0].empty() || a[1].empty())
                return std::nullopt;
            const std::string name = to_lower_ascii(a[0][0].text);
            const bool is_str = (a[1][0].kind == lexer::token_kind::STRING_VARIABLE);
            return arr_decl{name, is_str, get_int_arg(a, 2, 0)};
        };
    }

    // =========================================================================
    // CONVENIENCE FACADE
    // =========================================================================

    parse_types::script_data load_and_parse_script(
        const std::filesystem::path &script_path,
        const std::unordered_map<std::u16string, std::u16string> &base_defines,
        const std::vector<std::pair<std::u16string, std::u16string>> &base_changes,
        const std::filesystem::path &include_dir)
    {
        parser p;
        if (!include_dir.empty())
            p.set_include_dir(include_dir);
        if (!base_defines.empty())
            p.set_defines(base_defines);
        if (!base_changes.empty())
            p.set_changes(base_changes);
        return p.parse_file(script_path);
    }

    void log_unknown_commands(const parse_types::script_data &script, std::string_view script_name)
    {
        std::map<std::string, std::pair<size_t, std::string>> unknown;

        for (const auto &cmd : script.commands)
        {
            if (const auto *cc = std::get_if<parse_types::custom_call>(&cmd))
            {
                std::string fn_key = cc->name;
                for (char &ch : fn_key)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (!fn_key.empty() && fn_key.front() != '&')
                    fn_key.insert(fn_key.begin(), '&');

                // if the function is declared in include.txt (or in the chapter itself), we do not consider it unknown
                if (script.labels.find(fn_key) != script.labels.end())
                    continue;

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
