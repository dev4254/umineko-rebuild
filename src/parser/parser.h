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
#include "parser/prep.h"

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

        struct int_arg
        {
            int literal = 0;
            int var_idx = -1;
            int var_sign = 1;

            std::string arr_name;
            int arr_idx_lit = 0;
            int arr_idx_var = -1;

            int_arg() = default;
            int_arg(int val) : literal(val) {}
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

        struct dialogue // d / d2
        {
            std::string label_id;
            bool is_async = false;
            std::vector<dialogue_segment> segments;
        };

        // --- Standard NScripter commands ---

        struct lsp // lsp 10, "effect/red_slash.png", 0, 0
        {
            int_arg sprite_id = 0;
            std::string img_path;
            int_arg x = 0;
            int_arg y = 0;
            bool visible = true;
        };

        struct csp // csp -1, csp -11 or csp msk1
        {
            int_arg sprite_id = -1;
            std::string slot_or_mask;
        };

        struct vsp // vsp 10, 0
        {
            int_arg sprite_id = 0;
            bool visible = true;
        };

        struct msp // msp 10, 100, 50
        {
            int_arg sprite_id = 0;
            int_arg dx = 0;
            int_arg dy = 0;
        };

        struct amsp // amsp 10, 100, 50, 500
        {
            int_arg sprite_id = 0;
            int_arg dx = 0;
            int_arg dy = 0;
            int_arg duration_ms = 0;
        };

        struct bg // bg "bg01.jpg", 10, 500
        {
            std::string img_path;
            int_arg effect_id = 1;
            int_arg duration_ms = 0;
        };

        struct print // print 10, 500
        {
            int_arg effect_id = 1;
            int_arg duration_ms = 0;
        };

        struct flush // flush 10, 167
        {
            int_arg effect_id = 1;
            int_arg duration_ms = 0;
            std::string mask_dll;
        };

        struct flush2 // flush2 99, 2000, "whirl.dll/r"
        {
            int_arg effect_id = 1;
            int_arg duration_ms = 0;
            std::string mask_dll;
        };

        struct monocro // monocro #808080 or monocro off
        {
            bool enabled = false;
            uint8_t r = 255;
            uint8_t g = 255;
            uint8_t b = 255;
        };

        struct waits // wait 2000 / waits 2000
        {
            int_arg duration_ms = 0;
        };

        struct wait2 // wait2 10000
        {
            int_arg duration_ms = 0;
        };

        struct bgm // bgm "track.ogg"
        {
            std::string file_path;
        };

        struct wave // wave "se.wav"
        {
            std::string file_path;
        };

        struct waveloop // waveloop "se.wav"
        {
            std::string file_path;
        };

        struct dwave // dwave 0, "voice.ogg"
        {
            int_arg channel = 0;
            std::string file_path;
        };

        struct mpegplay // mpegplay "op1.mp4", 1
        {
            std::string file_path;
            bool click_to_skip = true;
        };

        struct textoff // textoff
        {
        };

        struct texton // texton
        {
        };

        struct goto_cmd // goto *label
        {
            std::string target_label;
        };

        struct gosub // gosub *label
        {
            std::string target_label;
        };

        struct return_cmd // return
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

        struct mov // mov %105, 1 or mov $1, "Hello"
        {
            int var_index = 0;
            int_arg value = 0;
            bool is_str = false;
            std::string str_value;
        };

        struct add // add %105, 1 or add $1, $2
        {
            int var_index = 0;
            int_arg value = 0;
            bool is_str = false;
            std::string str_value;
        };

        enum class logic_op : uint8_t
        {
            NONE = 0,
            AND = 1,
            OR = 2
        };

        struct cond_expr
        {
            int_arg lhs = 0;
            cmp_op op = cmp_op::EQ;
            int_arg rhs = 0;
            bool is_str = false;
            int lhs_str_var = -1;
            std::string rhs_str;
        };

        struct if_cmd // if %1 == 1 and %2 == 2 then | if %1 == 1 goto *lbl
        {
            cond_expr first;
            logic_op join_op = logic_op::NONE;
            cond_expr second;
            std::string target_label;
            bool is_gosub = false;
            size_t skip_to_pc = 0;
            size_t inline_token_idx = 0;
        };

        struct else_cmd // unconditional jump over else branch
        {
            size_t skip_to_pc = 0;
        };

        struct if_end
        {
        };

        struct select_option
        {
            std::string text;
            std::string target_label;
        };

        struct select // select "opt1", *lbl1, "opt2", *lbl2
        {
            std::vector<select_option> options;
        };

        struct spbtn // spbtn 10, 1
        {
            int_arg sprite_id = 0;
            int_arg btn_id = 0;
        };

        struct btn // btn 1, x, y, w, h
        {
            int_arg btn_id = 0;
            int_arg x = 0;
            int_arg y = 0;
            int_arg w = 0;
            int_arg h = 0;
        };

        struct btnwait // btnwait %0
        {
            int target_var = 0;
        };

        struct btndef // btndef ""
        {
        };

        struct transbtn // transbtn
        {
        };

        struct exbtn // exbtn 201, 1, "P201"
        {
            int_arg sprite_id = 0;
            int_arg btn_id = 0;
            std::string hover_action;
        };

        struct exbtn_d // exbtn_d "C201-215"
        {
            std::string default_action;
        };

        struct custom_call
        {
            std::string name;
            std::vector<std::string> args;
        };

        struct end
        {
        };

        struct call // call func, arg1, arg2 ...
        {
            std::string func_name;
            std::vector<std::string> args;
        };

        struct sub // sub %10, 5
        {
            int var_index = 0;
            int_arg value = 0;
        };

        struct mul // mul %10, 5
        {
            int var_index = 0;
            int_arg value = 0;
        };

        struct div // div %10, 5
        {
            int var_index = 0;
            int_arg value = 0;
        };

        struct for_loop // for %x to %y do
        {
            int var_index = 0;
            int_arg limit_val = 0;
            size_t end_pc = 0;
        };

        struct for_end // closing end for for ... do block
        {
            int var_index = 0;
            size_t start_pc = 0;
        };

        struct inc // inc %10
        {
            int var_index = 0;
        };

        struct dec // dec %10
        {
            int var_index = 0;
        };

        struct rnd_cmd // rnd %1, 100
        {
            int var_index = 0;
            int_arg max_val = 100;
        };

        struct rnd2_cmd // rnd2 %1, -50, 50
        {
            int var_index = 0;
            int_arg min_val = 0;
            int_arg max_val = 100;
        };

        struct mod_cmd // mod %1, 12
        {
            int var_index = 0;
            int_arg divisor = 1;
        };

        struct abs_cmd // abs %1
        {
            int var_index = 0;
        };

        struct len_cmd // len %1, $1
        {
            int dst_var = 0;
            std::string src_str;
        };

        struct mid_cmd // mid $1, $2, 0, 5
        {
            int dst_var = 0;
            std::string src_str;
            int_arg start = 0;
            int_arg count = 0;
        };

        struct split_cmd // split $1, $2, "_", 1
        {
            int dst_var = 0;
            std::string src_str;
            std::string delim;
            int_arg index = 0;
        };

        struct atoi_cmd // atoi %1, $1
        {
            int dst_var = 0;
            std::string src_str;
        };

        struct itoa_cmd // itoa $1, %1
        {
            int dst_var = 0;
            int_arg src_val = 0;
        };

        struct gettimer_cmd // gettimer %1
        {
            int dst_var = 0;
        };

        // --- Umineko Language Native & Low-level HAL Primitives ---

        struct cprint // cprint "text", %10
        {
            std::vector<std::string> parts;
        };

        struct get_screen_size_cmd // get_screen_size %w, %h
        {
            int w_var = 0;
            int h_var = 0;
        };
        struct get_param_target
        {
            bool is_str = false;
            int var_index = 0;
        };
        struct get_cmd // get %int, $string1, $string2, %int2
        {
            std::vector<get_param_target> targets;
        };
        struct rotate // rotate s0_16, 90, 500
        {
            std::string slot;
            int_arg angle_deg = 0;
            int_arg duration_ms = 0;
        };
        struct play_bgm_file_cmd // play_bgm "assets/bgm/umib_013.ogg", 100, 1
        {
            std::string file_path;
            int_arg volume = 100;
            int_arg loop = 1;
        };
        struct play_se_file_cmd // play_se 0, "assets/se/umise_072.ogg", 100
        {
            int_arg channel = 0;
            std::string file_path;
            int_arg volume = 100;
        };
        struct play_me_file_cmd // play_me 1, "assets/se/umilse_015.ogg", 80
        {
            int_arg channel = 1;
            std::string file_path;
            int_arg volume = 100;
        };
        struct evict_res_cmd // evict_res "c_e0305_a" (or "" / "all" to clear all)
        {
            std::string asset_id;
        };
        struct load_tex_cmd // load_tex s0_8, "assets/sprites/but/1/but_a11_defo1.png"
        {
            std::string slot;
            std::string file_path;
        };
        struct free_slot_cmd // free_slot s0_8
        {
            std::string slot;
        };
        struct set_slot_cmd // set_slot s0_8, "xpos", -360, 500 | set_slot s0_9, "color", "#ffffff", 0
        {
            std::string slot;
            std::string prop;
            int_arg target_val = 0;
            int_arg duration_ms = 0;
            std::string str_val;
        };

                // --- Standard NScripter Audio / Camera / Window Commands ---

        struct stop_cmd // stop
        {
        };

        struct bgmvol_cmd // bgmvol 80
        {
            int_arg volume = 100;
            int_arg duration_ms = 0;
        };

        struct dwavestop_cmd // dwavestop 0 (-1 = all)
        {
            int_arg channel = -1;
        };

        struct chvol_cmd // chvol 0, 80
        {
            int_arg channel = 0;
            int_arg volume = 100;
            int_arg duration_ms = 0;
        };

        struct quakex_cmd // quakex 20, 500
        {
            int_arg amp = 0;
            int_arg duration_ms = 0;
        };

        struct quakey_cmd // quakey 20, 500
        {
            int_arg amp = 0;
            int_arg duration_ms = 0;
        };

        struct d_name_cmd // d_name "but"
        {
            std::string char_id;
        };

        struct setwindow4_cmd // setwindow4 0 (0=normal, 1=simple, 2=no_name)
        {
            int_arg mode = 0;
        };

        struct stopvideo_cmd // stopvideo
        {
        };
        struct msgwnd {};
        struct vcutplay // vcutplay "no80", 960, 512
        {
            std::string file_path;
            int_arg crop_w = 0;
            int_arg crop_h = 0;
            bool click_to_skip = false;
        };

        struct animationplay // animationplay s0_5, "no80", 1
        {
            std::string slot;
            std::string file_path;
            int_arg mode = 1; // 1 = once, 0 = loop
        };
        struct skip_on // skip_on
        {
        };

        struct skip_off // skip_off
        {
        };
        struct waitvideo // waitvideo
        {
        };

        struct waitvoice // waitvoice 0
        {
            int_arg channel = 0;
        };

        struct wait_on_d // wait_on_d 1
        {
            int marker_index = -1;
        };

        struct d_continue // d_continue
        {
        };

        struct shsm_cmd // shsm "end_7c", 120000
        {
            std::string file_path;
            int_arg duration_ms = 10000;
        };

        struct arr_decl // arr name, % | $, size
        {
            std::string name;
            bool is_str = false;
            int_arg size = 0;
        };

        struct arr_set // mov name[idx], val
        {
            std::string name;
            int_arg index = 0;
            int_arg int_val = 0;
            std::string str_val;
        };
      
        using command = std::variant<
            dialogue,
            lsp, csp, vsp, msp, amsp, bg, print, flush, flush2, monocro, waits, wait2,
            bgm, wave, waveloop, dwave, mpegplay,
            textoff, texton, goto_cmd, gosub, return_cmd, mov, add, if_cmd, select,
            spbtn, btn, btnwait, btndef, transbtn, exbtn, exbtn_d, custom_call, end, call,
            sub, mul, div, for_loop, for_end, inc, dec, if_end, else_cmd,
            rnd_cmd, rnd2_cmd, mod_cmd, abs_cmd, len_cmd, mid_cmd,
            split_cmd, atoi_cmd, itoa_cmd, gettimer_cmd,
            cprint, get_screen_size_cmd, get_cmd, rotate,
            play_bgm_file_cmd, play_se_file_cmd, play_me_file_cmd, evict_res_cmd,
            load_tex_cmd, free_slot_cmd, set_slot_cmd, 
            stop_cmd, bgmvol_cmd, dwavestop_cmd, chvol_cmd, quakex_cmd, quakey_cmd, d_name_cmd,
            setwindow4_cmd, stopvideo_cmd, msgwnd, vcutplay, animationplay, skip_on, skip_off,
            waitvideo, waitvoice, wait_on_d, d_continue, shsm_cmd, arr_decl, arr_set>;
        struct script_data
        {
            std::vector<command> commands;
            std::unordered_map<std::string, size_t> labels;
            std::vector<lexer::diagnostic> diagnostics;
            std::unordered_map<std::u16string, std::u16string> defines;
            std::vector<std::pair<std::u16string, std::u16string>> changes;
        };
    } // namespace parse_types
    // -------------------- PARSER --------------------
    class parser
    {
    public:
        using arg_list = std::vector<lexer::token>;
        using command_factory = std::function<std::optional<parse_types::command>(const arg_list &args)>;
        parser();

        void set_defines(std::unordered_map<std::u16string, std::u16string> defs) { prep_.set_defines(std::move(defs)); }
        void set_changes(std::vector<std::pair<std::u16string, std::u16string>> chg) { prep_.set_changes(std::move(chg)); }
        void set_include_dir(std::filesystem::path dir) { prep_.set_include_dir(std::move(dir)); }

        parse_types::script_data parse_file(const std::filesystem::path &script_filepath);
        parse_types::script_data parse_source(
            std::u16string_view source,
            std::string_view file_name = "",
            const std::filesystem::path &current_file = {});

    private:
        enum class block_kind : uint8_t
        {
            for_block,
            if_block
        };
        preprocessor prep_;
        struct block_entry
        {
            block_kind kind;
            size_t start_pc;
            size_t else_pc = 0; // command index of else_cmd (0 if no else branch yet)
        };
        std::vector<block_entry> block_stack_;
        std::string active_label_;
        std::unordered_map<std::string, command_factory> factories_;
        void register_factories();

        std::vector<parse_types::dialogue_segment> parse_japanese_segments(
            const std::vector<lexer::token> &tokens) const;
        int resolve_var_index(const lexer::token &tok, bool is_str);
        std::unordered_map<std::string, int> named_int_vars_;
        std::unordered_map<std::string, int> named_str_vars_;
        int next_named_int_idx_ = 10000;
        int next_named_str_idx_ = 10000;
        std::string get_str(const std::vector<std::vector<lexer::token>> &args, size_t idx, std::string def = "");
    };
    parse_types::script_data load_and_parse_script(
        const std::filesystem::path &script_path,
        const std::unordered_map<std::u16string, std::u16string> &base_defines = {},
        const std::vector<std::pair<std::u16string, std::u16string>> &base_changes = {},
        const std::filesystem::path &include_dir = {});
    void log_unknown_commands(const parse_types::script_data &script, std::string_view script_name = "");
} // namespace umi
