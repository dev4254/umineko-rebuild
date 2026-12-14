// file:   parser.h
// Author: dev4254 (github)
// Copyright (c) 2026 dev4254
// this module provides basic structures for parsing onscripter commands

#pragma once

#include <string>
#include <string_view>
#include <vector>
#include <unordered_map>
#include <variant>
#include <functional>
#include <optional>
#include <filesystem>
#include <cstdint>

#include "parser/lexer.h"

namespace umi
{

    namespace parse_types
    {

        enum class segment_end_act : uint8_t
        {
            CONTINUE,    // [|]
            WAIT_KEEP,   // [@]
            WAIT_CLEAR,  // [\]
            ASYNC_MARKER // [#] or [*]
        };

        enum class truth_color : uint8_t
        {
            NONE = 0,
            RED = 1,  // {p:1:...}
            BLUE = 2, // {p:2:...}
            GOLD = 3  // {p:3:...}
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
            truth_color truth = truth_color::NONE;
            bool is_italic = false;

            segment_end_act end_act = segment_end_act::WAIT_CLEAR;
        };

        struct lbg // lbg s0_03, "air_in1e"
        {
            std::string slot;
            std::string img_name;
        };

        struct lss // lss s0_08, "but", "a11_warai1"
        {
            std::string slot;
            std::string char_id;
            std::string pose_name;
        };

        struct lsp // lsp 10, "effect/red_slash.png", 0, 0
        {
            int sprite_id = 0;
            std::string img_path;
            int x = 0;
            int y = 0;
            bool visible = true;
        };

        struct csp_slot // csp_slot s0_08
        {
            std::string slot;
        };

        struct csp // csp -1 or csp 10
        {
            int sprite_id = -1;
        };

        struct spt // spt alpha, s0_8, 255
        {
            std::string prop_name;
            std::string slot;
            int value = 0;
        };

        struct aspt2 // aspt2 xpos, s0_08, 100, 2000
        {
            std::string move_type;
            std::string slot;
            int x = 0;
            int y = 0;
            int duration_ms = 0;
        };

        struct sptwait // sptwait s0_8, xpos / sptwait2 breakup, s0_10
        {
            std::string slot;
            std::string prop_name;
        };

        struct monocro // monocro #808080 or monocro off
        {
            bool enabled = false;
            uint8_t r = 255;
            uint8_t g = 255;
            uint8_t b = 255;
        };

        struct flush // flush 10, 167
        {
            int effect_id = 10;
            int duration = 167;
        };

        struct waits // 'wait 2000' or 'waits 2000'
        {
            int duration_ms = 0;
        };

        struct bgmplay
        {
            int channel = 2;
            int track_id = 0;
            int loop = 0;
            int volume = 100;
            std::string track_alias;
        };

        struct bgmstop
        {
        };

        struct bgmfade // bgmfade 1000
        {
            int duration_ms = 1000;
        };

        struct seplay
        {
            int channel = 0;
            int sound_id = 0;
            int volume = 100;
            std::string sound_alias;
        };

        struct sestop // sestop 0
        {
            int channel = -1;
        };

        struct meplay // meplay 1, 15, 80
        {
            int channel = 1;
            int sound_id = 0;
            int volume = 100;
        };

        struct mestop // mestop 1
        {
            int channel = -1;
        };

        struct movie // mpegplay "op1.mp4", 1
        {
            std::string file_path;
            bool click_to_skip = true;
        };

        struct speaker // msgwnd_but
        {
            std::string char_id;
        };

        struct textoff
        {
        };

        struct dialogue
        {
            std::string label_id;
            bool is_async = false;
            std::vector<dialogue_segment> segments;
        };

        struct jump // goto *label or gosub *label
        {
            std::string target_label;
            bool is_gosub = false;
        };

        struct ret
        {
        };

        enum class cmp_op : uint8_t
        {
            EQ,  // ==
            NEQ, // !=, <>
            LT,  // <
            GT,  // >
            LTE, // <=
            GTE  // >=
        };

        struct set_var // mov %105, 1
        {
            int var_index = 0;
            int value = 0;
            bool is_add = false;
        };

        struct cond_jump // if %105 == 1 goto *tea_party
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

        struct select_menu
        {
            std::vector<select_option> options;
        };

        struct wait_on_d
        {
            int marker_index = -1;
        };

        struct d_continue
        {
        };

        struct gstc
        {
            int channel = 0;
        };

        struct agpt
        {
            std::string prop_name;
            int target_value = 0;
            int duration_ms = 0;
            int easing_type = 0;
        };

        struct rumble
        {
            int intensity = 0;
            int duration_ms = 0;
        };

        struct gptwait
        {
            std::string prop_name;
        };

        /*struct script_data
        {
            std::vector<command> commands;
            std::unordered_map<std::string, size_t> labels;
            std::vector<lexer::diagnostic> diagnostics;
        };*/

        struct rain_load // rain_load s0_11
        {
            std::string slot;
        };

        struct rain_params // rain_params s0_11, 400, 800, 0
        {
            std::string slot;
            int density = 0;
            int speed = 0;
            int angle = 0;
        };

        struct rain_state // rain_pause s0_11 / rain_resume s0_11
        {
            std::string slot;
            bool paused = true;
        };

        struct vol_bgm // vol_bgm 70, 100
        {
            int volume = 100;
            int duration_ms = 0;
        };

        struct vol_me // vol_me 1, 50, 100
        {
            int channel = 1;
            int volume = 100;
            int duration_ms = 0;
        };

        struct vol_mix_fade // vol_mix_fade 1000
        {
            int duration_ms = 0;
        };

        struct anim2 // anim2 s0_5, "no83", 1
        {
            std::string slot;
            std::string anim_name;
            int mode = 1;
        };

        struct waitvideo
        {
        };

        struct color_mod2 // color_mod2 s0_1, #ffffff
        {
            std::string slot;
            text_color color;
        };

        struct screen_fx // show_glass 0 / break_glass3 / show_whirl
        {
            std::string fx_name;
            int param = 0;
        };

        struct texton
        {
        };

        struct set_window_mode // set_window_simple 80 / set_name_window_non
        {
            bool is_simple = false;
            int param = 0;
        };

        struct z_order_override // z_order_override s0_11, s0_1
        {
            std::string target_slot;
            std::string ref_slot;
        };

        struct blend_mode2 // blend_mode2 add, s0_17
        {
            std::string mode;
            std::string slot;
        };

        struct lips_sprite // lips_sprite s0_8_b, "eri"
        {
            std::string slot;
            std::string char_id;
        };

        struct chapter_flag // new_chapter date_id, scen_id / ch_done flag_id
        {
            bool is_done = false;
            std::string first_id;
            std::string second_id;
        };

        struct bg // bg "bg01.jpg", 10, 500
        {
            std::string img_path;
            int effect_id = 1;
            int duration_ms = 0;
        };

        struct sprite_vis // vsp 10, 0
        {
            int sprite_id = 0;
            bool visible = true;
        };

        struct sprite_move // msp 10, 100, 50 / amsp 10, 100, 50, 500
        {
            int sprite_id = 0;
            int dx = 0;
            int dy = 0;
            int duration_ms = 0;
        };

        struct print_frame // print 10, 500
        {
            int effect_id = 1;
            int duration_ms = 0;
        };

        struct audio_file // bgm "track.ogg" / wave "se.wav" / dwave 0, "voice.ogg"
        {
            std::string kind; // "bgm", "wave", "waveloop", "dwave"
            int channel = 0;
            std::string file_path;
        };

        struct ui_button // spbtn 10, 1 / btn 1, x, y, w, h, sx, sy
        {
            int btn_id = 0;
            int sprite_id = -1;
            int x = 0;
            int y = 0;
            int w = 0;
            int h = 0;
        };

        struct btn_wait // btnwait %0
        {
            int target_var = 0;
        };

        struct custom_call
        {
            std::string name;
            std::vector<std::string> args;
        };

        struct spriteset_enable // spriteset_enable 1
        {
            int set_id = 0;
        };

        struct aspritesetpt // aspritesetpt breakup, 1, 1000, 3000
        {
            std::string move_type;
            int set_id = 0;
            int value = 0;
            int duration_ms = 0;
        };

        struct spritesetptwait // spritesetptwait breakup, 1
        {
            int set_id = 0;
            std::string prop_name;
        };

        struct reset_set // reset_set 1
        {
            int set_id = 0;
        };

        struct skip_on // skip_on
        {
        };

        struct skip_off // skip_off
        {
        };

        struct log_reset // log_reset
        {
        };

        struct set_scale_center // set_scale_center s0_10, 0, -850
        {
            std::string slot;
            int cx = 0;
            int cy = 0;
        };

        struct vsp2 // vsp2 s0_4, 0
        {
            std::string slot;
            bool visible = true;
        };

        using command = std::variant<
            lbg, lss, lsp, csp_slot, csp, spt, aspt2, sptwait,
            spriteset_enable, aspritesetpt, spritesetptwait, reset_set,
            monocro, flush, waits, bgmplay, bgmstop, bgmfade,
            seplay, sestop, meplay, mestop, movie, speaker,
            textoff, dialogue, jump, ret, set_var, cond_jump,
            select_menu, wait_on_d, d_continue, gstc, agpt,
            rumble, gptwait, rain_load, rain_params, rain_state,
            vol_bgm, vol_me, vol_mix_fade, anim2, waitvideo,
            color_mod2, screen_fx, texton, set_window_mode, z_order_override,
            blend_mode2, lips_sprite, chapter_flag, bg, sprite_vis,
            sprite_move, print_frame, audio_file, ui_button, btn_wait,
            custom_call, skip_on, skip_off, log_reset, set_scale_center,
            vsp2>;

        struct script_data
        {
            std::vector<command> commands;
            std::unordered_map<std::string, size_t> labels;
            std::vector<lexer::diagnostic> diagnostics;
        };
    } // parse_types

    // -------------------- PARSER --------------------

    class parser
    {
    public:
        using arg_list = std::vector<lexer::token>;
        using command_factory = std::function<std::optional<parse_types::command>(const arg_list &args)>;

        parser();

        bool load_localization(const std::filesystem::path &loc_filepath);
        void clear_localization();

        parse_types::script_data parse_file(const std::filesystem::path &script_filepath);

        parse_types::script_data parse_source(std::u16string_view source, std::string_view file_name = "<memory>");

    private:
        std::vector<std::u16string> loc_blocks_;
        std::string active_label_;

        std::unordered_map<std::string, command_factory> factories_;

        void register_factories();

        struct raw_dialogue_line
        {
            size_t command_index = 0;
            std::string label_id;
            bool is_async = false;
            std::vector<lexer::token> tokens;
        };

        void apply_localization_to_dialogues(
            parse_types::script_data &result,
            const std::vector<raw_dialogue_line> &dialogues) const;

        std::vector<parse_types::dialogue_segment> parse_japanese_segments(
            const std::vector<lexer::token> &tokens) const;
    };

    parse_types::script_data load_and_parse_script(
        const std::filesystem::path &script_path,
        const std::filesystem::path &loc_path = {});

    void log_unknown_commands(const parse_types::script_data &script, std::string_view script_name = "");

} // namespace umi
