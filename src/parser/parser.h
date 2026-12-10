// file:   parser.h
// Author: dev4254 (github)
// Copyright (c) 2026 dev4254
// this module provides basic structures for parsing onscripter commands

#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <variant>
#include <functional>
#include <optional>
#include <filesystem>
#include <cstdint>

namespace umi
{

// -------------------- TYPES FOR PARSER --------------------

namespace parse_types
{

enum class segment_end_act : uint8_t
{
    CONTINUE,      // [|]
    WAIT_KEEP,     // [@]
    WAIT_CLEAR,    // [\]
    ASYNC_MARKER   // [#] or [*]
};

struct text_color
{
    uint8_t r = 255;
    uint8_t g = 255;
    uint8_t b = 255;
};

struct dialogue_segment
{
    std::string text;
    std::string voice_char_id;
    std::string voice_file_id;
    int pause_ms = 0;
    text_color color;

    segment_end_act end_act = segment_end_act::WAIT_CLEAR;
};

struct lbg              // lbg s0_03, "air_in1e"
{
    std::string slot;
    std::string img_name;
};

struct lss              // lss s0_08, "but", "a11_warai1"
{
    std::string slot;
    std::string char_id;
    std::string pose_name;
};

struct lsp              // lsp 10, "effect/red_slash.png", 0, 0
{
    int sprite_id = 0;
    std::string img_path;
    int x = 0;
    int y = 0;
    bool visible = true;
};

struct csp_slot         // csp_slot s0_08
{
    std::string slot;
};

struct csp              // csp -1 or csp 10
{
    int sprite_id = -1;
};

struct spt              // spt alpha, s0_8, 255
{
    std::string prop_name;
    std::string slot;
    int value = 0;
};

struct aspt2            // aspt2 xpos, s0_08, 100
{
    std::string move_type;
    std::string slot;
    int x = 0;          // if xpos
    int y = 0;          // if ypos
    int duration_ms = 0;
};

struct sptwait          // sptwait s0_8, xpos
{
    std::string slot;
    std::string prop_name;
};

struct monocro          // monocro #808080 or monocro off
{
    bool enabled = false;
    uint8_t r = 255;
    uint8_t g = 255;
    uint8_t b = 255;
};

struct flush            // flush 10, 167
{
    int effect_id = 10;
    int duration = 167;
};

struct waits            // 'wait 2000' or 'waits 2000'
{
    int duration_ms = 0;
};

struct bgmplay          // bgmplay 2, 71, 0
{
    int track_id = 0;
    int volume = 100;   // 0...100
    int loop = 0;
};

struct bgmstop          // bgmstop
{
};

struct bgmfade          // bgmfade 1000
{
    int duration_ms = 1000;
};

struct seplay           // seplay 0, 28, 100
{
    int channel = 1;
    int sound_id = 0;
    int volume = 100;
};

struct sestop           // sestop 0
{
    int channel = -1;
};

struct meplay           // meplay 1, 15, 80
{
    int channel = 1;
    int sound_id = 0;
    int volume = 100;
};

struct mestop           // mestop 1
{
    int channel = -1;
};

struct movie            // mpegplay "op1.mp4", 1
{
    std::string file_path;
    bool click_to_skip = true;
};

struct speaker          // msgwnd_but
{
    std::string char_id;
};

struct textoff
{
    // just hide text window
};

struct dialogue
{
    std::string label_id;
    bool is_async = false;
    std::vector<dialogue_segment> segments;
};

struct jump             // goto *label or gosub *label
{
    std::string target_label;
    bool is_gosub = false;
};

struct ret              // return
{
};

enum class cmp_op : uint8_t
{
    EQ,     // ==
    NEQ,    // !=
    LT,     // <
    GT,     // >
    LTE,    // <=
    GTE     // >=
};

struct set_var          // mov %105, 1
{
    int var_index = 0;
    int value = 0;
    bool is_add = false;
};

struct cond_jump        // if %105 == 1 goto *tea_party
{
    int var_index = 0;
    cmp_op op = cmp_op::EQ;
    int compare_value = 0;
    std::string target_label;
    bool is_gosub = false;
};

struct select_option
{
    std::string text;
    std::string target_label;
};

struct select_menu      // select "option 1", *lbl1, "option 2", *lbl2
{
    std::vector<select_option> options;
};

struct wait_on_d        // wait_on_d 0 / wait_on_d -1
{
    int marker_index = -1;
};

struct d_continue       // d_continue
{
};

struct gstc             // gstc 2
{
    int channel = 0;
};

struct agpt             // agpt quakeyamp, 0, 1000, 1
{
    std::string prop_name;
    int target_value = 0;
    int duration_ms = 0;
    int easing_type = 0;
};

struct rumble           // rumble 63, 500
{
    int intensity = 0;
    int duration_ms = 0;
};

struct gptwait          // gptwait quakeyamp
{
    std::string prop_name;
};

using command = std::variant<
    lbg,
    lss,
    lsp,
    csp_slot,
    csp,
    spt,
    aspt2,
    sptwait,
    monocro,
    flush,
    waits,
    bgmplay,
    bgmstop,
    bgmfade,
    seplay,
    sestop,
    meplay,
    mestop,
    movie,
    speaker,
    textoff,
    dialogue,
    jump,
    ret,
    set_var,
    cond_jump,
    select_menu,
    wait_on_d,
    d_continue,
    gstc,
    agpt,
    rumble,
    gptwait
>;

struct script_data
{
    std::vector<command> commands;
    std::unordered_map<std::string, size_t> labels;
};

} // parse_types

// -------------------- PARSER --------------------

class parser
{
public:
    using command_factory = std::function<std::optional<parse_types::command>(
        const std::vector<std::string>& args,
        const std::string& current_label
    )>;

    parser();

    // load localization file (UTF-8 and UTF-16) mapped by label ID
    bool load_localization(const std::filesystem::path& loc_filepath);

    parse_types::script_data parse_file(const std::filesystem::path& script_filepath);

    parse_types::script_data parse_lines(const std::vector<std::string>& raw_lines);

    // clear loaded localization data
    void clear_localization();

private:
    std::unordered_map<std::string, std::string> local_map;

    // converting raw string args into typed parse_types::command struct
    std::unordered_map<std::string, command_factory> command_factories;

    // currently active label during file traversal
    std::string active_dialogue_label;

    void register_factories();
};

} // umi
