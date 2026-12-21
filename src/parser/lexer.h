#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <string_view>

namespace umi
{

    namespace lexer
    {

        struct source_location
        {
            std::string_view file;
            uint32_t line = 0;
            uint32_t column = 0;
        };

        enum class token_kind : uint8_t
        {
            IDENTIFIER,      // bgmplay, lss, xpos, s0_03
            NUMBER,          // -1, 4, 123
            STRING,          // "text"
            LABEL,           // *d123
            FUNC_LABEL,      // &func
            VARIABLE,        // %123
            STRING_VARIABLE, // $12
            ARRAY_REF,       // ?arr
            COLOR,           // #FFF000
            COMMA,           // ,
            COLON,           // :
            LPAREN,          // (
            RPAREN,          // )
            LBRACKET,        // [
            RBRACKET,        // ]
            PLUS,            // +
            MINUS,           // -
            STAR,            // *
            SLASH,           // /
            OPERATOR,        // <, >, <=, >=, ==, =, !=, <>, &, &&, |, ||
            TEXT,
            SEGMENT_END, // [|], [@], [\], [#], [*], or bare @ and backslash
            END_OF_LINE,
            END_OF_FILE
        };

        struct token
        {
            token_kind kind = token_kind::END_OF_FILE;
            std::u16string_view text;
            int32_t number = 0;
            source_location loc;
        };

        enum class diag_severity : uint8_t
        {
            WARNING,
            ERROR
        };

        struct diagnostic
        {
            diag_severity severity = diag_severity::ERROR;
            source_location loc;
            std::string message;
        };

        struct lex_result
        {
            std::vector<token> tokens;
            std::vector<diagnostic> diagnostics;
        };

        // source - data from file, must outlive the tokens
        lex_result tokenize(std::u16string_view source, std::string_view file_name);

    } // lexer

} // umi
