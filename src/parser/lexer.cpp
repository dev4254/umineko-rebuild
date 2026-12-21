#include "parser/lexer.h"

#include <cstddef>
#include <utility>

namespace umi
{

    namespace lexer
    {

        namespace
        {

            constexpr char16_t k_bom = 0xFEFF;
            constexpr int64_t k_int32_max = 2147483647;
            constexpr int64_t k_int32_cap = 2147483649;

            bool is_blank(char16_t c) { return c == u' ' || c == u'\t'; }
            bool is_newline(char16_t c) { return c == u'\n' || c == u'\r'; }
            bool is_digit(char16_t c) { return c >= u'0' && c <= u'9'; }
            bool is_alpha(char16_t c) { return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z'); }
            bool is_ident_start(char16_t c) { return is_alpha(c) || c == u'_'; }
            bool is_ident_char(char16_t c) { return is_ident_start(c) || is_digit(c); }
            bool is_high_surrogate(char16_t c) { return c >= 0xD800 && c <= 0xDBFF; }
            bool is_low_surrogate(char16_t c) { return c >= 0xDC00 && c <= 0xDFFF; }

            int hex_digit(char16_t c)
            {
                if (c >= u'0' && c <= u'9')
                    return c - u'0';
                if (c >= u'a' && c <= u'f')
                    return c - u'a' + 10;
                if (c >= u'A' && c <= u'F')
                    return c - u'A' + 10;
                return -1;
            }

            std::string describe_char(char16_t c)
            {
                if (c >= 0x20 && c < 0x7F)
                    return std::string("'") + static_cast<char>(c) + "'";

                static const char digits[] = "0123456789ABCDEF";
                std::string s = "U+";
                for (int shift = 12; shift >= 0; shift -= 4)
                    s.push_back(digits[(c >> shift) & 0xF]);
                return s;
            }

            class scanner
            {
            public:
                scanner(std::u16string_view source, std::string_view file_name)
                    : src_(source), file_(file_name)
                {
                }

                lex_result run()
                {
                    out_.tokens.reserve(src_.size() / 4 + 16);

                    if (!src_.empty() && src_.front() == k_bom)
                        ++pos_;

                    while (!at_end())
                        scan_line();

                    emit(token_kind::END_OF_FILE, pos_, 0, 0, here());
                    return std::move(out_);
                }

            private:
                std::u16string_view src_;
                std::string_view file_;
                std::size_t pos_ = 0;
                uint32_t line_ = 1;
                uint32_t col_ = 1;
                std::size_t line_first_token_ = 0;
                lex_result out_;

                bool at_end() const { return pos_ >= src_.size(); }

                char16_t peek(std::size_t ahead = 0) const
                {
                    return pos_ + ahead < src_.size() ? src_[pos_ + ahead] : u'\0';
                }

                void advance(std::size_t count = 1)
                {
                    pos_ += count;
                    col_ += static_cast<uint32_t>(count);
                }

                void consume_newline()
                {
                    if (peek() == u'\r' && peek(1) == u'\n')
                        ++pos_;
                    ++pos_;
                    ++line_;
                    col_ = 1;
                }

                void skip_blanks()
                {
                    while (is_blank(peek()))
                        advance();
                }
                void skip_to_eol()
                {
                    while (!at_end() && !is_newline(peek()))
                        advance();
                }

                source_location here() const { return source_location{file_, line_, col_}; }

                bool preceded_by_blank() const { return pos_ > 0 && is_blank(src_[pos_ - 1]); }

                void emit(token_kind kind, std::size_t begin, std::size_t length, int32_t number, const source_location &loc)
                {
                    token t;
                    t.kind = kind;
                    t.text = src_.substr(begin, length);
                    t.number = number;
                    t.loc = loc;
                    out_.tokens.push_back(t);
                }

                void take(token_kind kind, std::size_t length)
                {
                    emit(kind, pos_, length, 0, here());
                    advance(length);
                }

                void error(const source_location &loc, std::string message)
                {
                    out_.diagnostics.push_back({diag_severity::ERROR, loc, std::move(message)});
                }

                const token *prev() const
                {
                    if (out_.tokens.size() <= line_first_token_)
                        return nullptr;
                    return &out_.tokens.back();
                }

                bool prev_ends_value() const
                {
                    const token *p = prev();
                    if (!p)
                        return false;

                    switch (p->kind)
                    {
                    case token_kind::NUMBER:
                    case token_kind::STRING:
                    case token_kind::VARIABLE:
                    case token_kind::STRING_VARIABLE:
                    case token_kind::COLOR:
                    case token_kind::RPAREN:
                    case token_kind::RBRACKET:
                        return true;
                    default:
                        return false;
                    }
                }

                bool prev_is_identifier() const
                {
                    const token *p = prev();
                    return p && p->kind == token_kind::IDENTIFIER;
                }

                // "csp -1" is a sign, "%1-1" and "alias-1" are subtraction
                bool minus_is_sign() const
                {
                    if (!is_digit(peek(1)) || prev_ends_value())
                        return false;
                    if (prev_is_identifier())
                        return preceded_by_blank();
                    return true;
                }

                // "goto *lbl" is a label, "%1*2" is multiplication
                bool star_is_label() const
                {
                    if (!is_ident_char(peek(1)) || prev_ends_value())
                        return false;
                    if (prev_is_identifier())
                        return preceded_by_blank();
                    return true;
                }

                int64_t read_digits()
                {
                    int64_t v = 0;
                    while (is_digit(peek()))
                    {
                        if (v < k_int32_cap)
                            v = v * 10 + (peek() - u'0');
                        if (v > k_int32_cap)
                            v = k_int32_cap;
                        advance();
                    }
                    return v;
                }

                int32_t to_int32(int64_t raw, bool negative, const source_location &loc)
                {
                    const int64_t limit = negative ? k_int32_max + 1 : k_int32_max;
                    if (raw > limit)
                    {
                        error(loc, "integer literal is out of range");
                        raw = limit;
                    }
                    return static_cast<int32_t>(negative ? -raw : raw);
                }

                void scan_line()
                {
                    line_first_token_ = out_.tokens.size();

                    skip_blanks();
                    if (!at_end() && !is_newline(peek()))
                    {
                        const char16_t c = peek();
                        if (c == u';')
                            skip_to_eol();
                        else if (c == u'*' || c == u'&' || is_ident_start(c))
                            scan_command_line();
                        else
                            scan_text_line();
                    }

                    if (out_.tokens.size() > line_first_token_)
                        emit(token_kind::END_OF_LINE, pos_, 0, 0, here());

                    if (!at_end())
                        consume_newline();
                }

                void scan_command_line()
                {
                    for (;;)
                    {
                        skip_blanks();
                        if (at_end() || is_newline(peek()))
                            return;

                        const char16_t c = peek();

                        if (c == u';')
                        {
                            skip_to_eol();
                            return;
                        }
                        // if (is_ident_start(c)) { scan_identifier(); continue; }
                        if (is_ident_start(c))
                        {
                            scan_identifier();
                            if (out_.tokens.size() == line_first_token_ + 1)
                            {
                                const auto &last_tok = out_.tokens.back();
                                if (last_tok.text == u"d" || last_tok.text == u"d2")
                                {
                                    skip_blanks();
                                    scan_text_line();
                                    return;
                                }
                            }
                            continue;
                        }
                        if (is_digit(c))
                        {
                            scan_number(false);
                            continue;
                        }

                        switch (c)
                        {
                        case u'"':
                            scan_string();
                            break;
                        case u'%':
                            scan_numbered(token_kind::VARIABLE, u'%');
                            break;
                        case u'$':
                            scan_numbered(token_kind::STRING_VARIABLE, u'$');
                            break;
                        case u'?':
                            scan_array_ref();
                            break;
                        case u'#':
                            scan_color();
                            break;

                        case u'-':
                            if (minus_is_sign())
                                scan_number(true);
                            else
                                take(token_kind::MINUS, 1);
                            break;

                        case u'*':
                            if (star_is_label())
                                scan_label();
                            else if (!prev())
                            {
                                error(here(), "expected a label name after '*'");
                                advance();
                            }
                            else
                                take(token_kind::STAR, 1);
                            break;

                        case u'+':
                            take(token_kind::PLUS, 1);
                            break;
                        case u'/':
                            take(token_kind::SLASH, 1);
                            break;
                        case u',':
                            take(token_kind::COMMA, 1);
                            break;
                        case u':':
                            take(token_kind::COLON, 1);
                            break;
                        case u'(':
                            take(token_kind::LPAREN, 1);
                            break;
                        case u')':
                            take(token_kind::RPAREN, 1);
                            break;
                        case u'[':
                            take(token_kind::LBRACKET, 1);
                            break;
                        case u']':
                            take(token_kind::RBRACKET, 1);
                            break;

                        case u'=':
                            take(token_kind::OPERATOR, peek(1) == u'=' ? 2 : 1);
                            break;
                        // case u'&':
                        //     take(token_kind::OPERATOR, peek(1) == u'&' ? 2 : 1);
                        //     break;
                        case u'|':
                            take(token_kind::OPERATOR, peek(1) == u'|' ? 2 : 1);
                            break;
                        case u'<':
                            take(token_kind::OPERATOR, peek(1) == u'>' || peek(1) == u'=' ? 2 : 1);
                            break;
                        case u'>':
                            take(token_kind::OPERATOR, peek(1) == u'=' ? 2 : 1);
                            break;

                        case u'!':
                            if (peek(1) == u'=')
                                take(token_kind::OPERATOR, 2);
                            else
                                skip_unexpected();
                            break;

                        case u'&':
                            if (amp_is_label())
                                scan_func_label();
                            else
                                take(token_kind::OPERATOR, peek(1) == u'&' ? 2 : 1);
                            break;

                        default:
                            skip_unexpected();
                            break;
                        }
                    }
                }

                void skip_unexpected()
                {
                    const char16_t c = peek();
                    error(here(), "unexpected character " + describe_char(c));
                    advance(is_high_surrogate(c) && is_low_surrogate(peek(1)) ? 2 : 1);
                }

                void scan_identifier()
                {
                    const auto loc = here();
                    const auto begin = pos_;
                    while (is_ident_char(peek()))
                        advance();
                    emit(token_kind::IDENTIFIER, begin, pos_ - begin, 0, loc);
                }

                void scan_number(bool negative)
                {
                    const auto loc = here();
                    const auto begin = pos_;
                    if (negative)
                        advance();
                    const int64_t raw = read_digits();
                    emit(token_kind::NUMBER, begin, pos_ - begin, to_int32(raw, negative, loc), loc);
                }

                void scan_string()
                {
                    const auto loc = here();
                    advance();
                    const auto begin = pos_;

                    while (!at_end() && !is_newline(peek()) && peek() != u'"')
                        advance();
                    const auto length = pos_ - begin;

                    if (peek() == u'"')
                    {
                        emit(token_kind::STRING, begin, length, 0, loc);
                        advance();
                    }
                    else
                    {
                        error(loc, "unterminated string literal");
                        emit(token_kind::STRING, begin, length, 0, loc);
                    }
                }

                void scan_numbered(token_kind kind, char16_t prefix)
                {   
                    (void)prefix;

                    const auto loc = here();
                    const auto begin = pos_;
                    advance();

                    if (is_ident_start(peek()))
                    {
                        while (is_ident_char(peek()))
                            advance();
                        emit(kind, begin, pos_ - begin, 0, loc);
                        return;
                    }

                    if (!is_digit(peek()))
                    {
                        // single character '%' or '$' (used as a type marker in `arr name, $, 10`)
                        emit(kind, begin, 1, 0, loc);
                        return;
                    }

                    const int64_t raw = read_digits();
                    emit(kind, begin, pos_ - begin, to_int32(raw, false, loc), loc);
                }

                void scan_array_ref()
                {
                    const auto loc = here();
                    advance();
                    const auto begin = pos_;
                    while (is_ident_char(peek()))
                        advance();

                    if (pos_ == begin)
                    {
                        error(loc, "expected an array name after '?'");
                        return;
                    }
                    emit(token_kind::ARRAY_REF, begin, pos_ - begin, 0, loc);
                }

                void scan_color()
                {
                    const auto loc = here();
                    const auto begin = pos_;
                    advance();

                    int32_t rgb = 0;
                    int digits = 0;
                    while (digits < 6 && hex_digit(peek()) >= 0)
                    {
                        rgb = rgb * 16 + hex_digit(peek());
                        advance();
                        ++digits;
                    }

                    if (digits != 6 || is_ident_char(peek()))
                    {
                        error(loc, "invalid color literal, expected #rrggbb");
                        while (is_ident_char(peek()))
                            advance();
                        return;
                    }
                    emit(token_kind::COLOR, begin, 7, rgb, loc);
                }

                void scan_label()
                {
                    const auto loc = here();
                    advance();
                    const auto begin = pos_;
                    while (is_ident_char(peek()))
                        advance();
                    emit(token_kind::LABEL, begin, pos_ - begin, 0, loc);
                }

                // "gosub &fn" or "&fn" at line start is a func_label, "%1 & %2" or "&&" is an operator
                bool amp_is_label() const
                {
                    if (peek(1) == u'&' || !is_ident_start(peek(1)) || prev_ends_value())
                        return false;
                    if (prev_is_identifier())
                        return preceded_by_blank();
                    return true;
                }

                void scan_func_label()
                {
                    const auto loc = here();
                    advance(); // skip '&'
                    const auto begin = pos_;
                    while (is_ident_char(peek()))
                        advance();
                    emit(token_kind::FUNC_LABEL, begin, pos_ - begin, 0, loc);
                }

                // returns 0xRRGGBB, or -1 if there is no #rrggbb at the cursor
                int32_t color_at_cursor() const
                {
                    if (peek() != u'#')
                        return -1;

                    int32_t rgb = 0;
                    for (std::size_t i = 1; i <= 6; ++i)
                    {
                        const int h = hex_digit(peek(i));
                        if (h < 0)
                            return -1;
                        rgb = rgb * 16 + h;
                    }
                    return rgb;
                }

                static bool is_segment_marker(char16_t c)
                {
                    return c == u'|' || c == u'@' || c == u'\\' || c == u'#' || c == u'*';
                }

                void scan_text_line()
                {
                    if (peek() == u'`')
                        advance();

                    std::size_t run_begin = pos_;
                    auto run_loc = here();

                    auto flush_run = [&]()
                    {
                        if (pos_ > run_begin)
                            emit(token_kind::TEXT, run_begin, pos_ - run_begin, 0, run_loc);
                    };

                    auto restart_run = [&]()
                    {
                        run_begin = pos_;
                        run_loc = here();
                    };

                    while (!at_end() && !is_newline(peek()))
                    {
                        const char16_t c = peek();
                        const int32_t rgb = color_at_cursor();

                        if (c == u'[' && peek(2) == u']' && is_segment_marker(peek(1)))
                        {
                            flush_run();
                            emit(token_kind::SEGMENT_END, pos_ + 1, 1, 0, here());
                            advance(3);
                            restart_run();
                        }
                        else if (c == u'@' || c == u'\\')
                        {
                            flush_run();
                            take(token_kind::SEGMENT_END, 1);
                            restart_run();
                        }
                        else if (rgb >= 0)
                        {
                            flush_run();
                            emit(token_kind::COLOR, pos_, 7, rgb, here());
                            advance(7);
                            restart_run();
                        }
                        else
                        {
                            advance();
                        }
                    }
                    flush_run();
                }
            };

        } // anonymous

        lex_result tokenize(std::u16string_view source, std::string_view file_name)
        {
            return scanner(source, file_name).run();
        }

    } // lexer

} // umi
