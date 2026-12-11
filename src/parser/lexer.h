#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <string_view>

#include "platform/include/filesystem.h"

namespace umi 
{

namespace lexer
{

  struct source_location
  {
    std::string_view file;
    uint32_t line = 0;
    uint32_t column = 0;
  }

  enum class token_kind : uint8_t 
  {
    IDENTIFIER,       // bgmplay, lss, xpos, s0_03
    NUMBER,           // -1, 4, 123
    STRING,           // "text"
    LABEL,            // *d123
    VARIABLE,         // %123
    COLOR,            // #FFF000
    COMMA,            // ,
    OPERATOR,         // <, >, <=, >=, ==, !=
    TEXT,             
    SEGMENT_END,      // [|], [@], [\], [#]
    END_OF_LINE,
    END_OF_FILE
  }

  struct token 
  {
    token_kind kind;
    std::string_view text;
    uint32_t number = 0;
    source_location loc;
  }

  enum class diag_severity : uint8_t 
  { 
    WARNING, 
    ERROR 
  };

  struct diagnostic 
  {
    diag_severity severity;
    source_location loc;
    std::string mesasage;
  }

  struct lex_result 
  {
    std::vector<token> tokens;
    std::vector<diagnostic> diagnostics;
  }

  // source - data from file
  lex_result tokenize(std::string_view source, std::string_view file_name);

} // lexer
 
} // umi
