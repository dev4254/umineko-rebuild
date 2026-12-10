#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <variant>
#include <cstdint>

namespace umi
{

namespace parse_types
{

enum class segment_end_act : uint8_t
{
    CONTINUE,      // [|]
    WAIT_KEEP,     // [@]
    WAIT_CLEAR,    // [\]
    ASYNC_MARKER   // [#] or [*]
};

struct dialogue_segment
{
    std::string text;
    std::string voice_char_id;
    std::string voice_file_id;
    int pause_ms = 0;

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

struct aspt2            // aspt2 xpos, s0_08, 100
{
    std::string move_type;
    std::string slot;
    int x = 0;          // if xpos
    int y = 0;          // if ypos
    int duration_ms = 0;
};

struct csp_slot         // csp_slot s0_08
{
    std::string slot;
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

struct seplay           // seplay 0, 28, 100
{
    int channel = 1;
    int sound_id = 0;
    int volume = 100;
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

struct jump             // goto *label / gosub *label
{
    std::string target_label;
    bool is_gosub = false;
};

struct ret              // return
{
};

using command = std::variant<
    lbg,
    lss,
    aspt2,
    csp_slot,
    flush,
    waits,
    bgmplay,
    seplay,
    speaker,
    textoff,
    dialogue,
    jump,
    ret
>;

struct script_data
{
    std::vector<command> commands;
    std::unordered_map<std::string, size_t> labels;
};

} // parse_types

} // umi
