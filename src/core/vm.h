#pragma once

#include <SDL2/SDL.h>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "audio/audio.h"
#include "core/config.h"
#include "core/button_manager.h"
#include "graphics/bg/bg.h"
#include "graphics/eq/eq.h"
#include "graphics/sprite/mouth.h"
#include "graphics/sprite/sprite.h"
#include "graphics/textbox/box.h"
#include "graphics/textbox/text.h"
#include "graphics/overlay/overlay.h"
#include "parser/parser.h"
#include "video/video.h"

namespace umi::core
{
    struct backlog_entry
    {
        std::string speaker_name;
        std::string text;
        parse_types::truth_color truth = parse_types::truth_color::NONE;
        std::string voice_char_id;
        std::string voice_file_id;
    };

    enum class vm_wait_state : uint8_t
    {
        running,       // executing commands sequentially
        wait_dialogue, // waiting for player click after dialogue segment
        wait_timer,    // waiting for 'wait' / 'waits' duration
        wait_flush,    // waiting for BG/Sprite flush transition
        wait_video,    // waiting for mpegplay video playback to finish
        wait_voice,    // waiting for voice line playback to finish (waitvoice / waitlips)
        wait_select,   // waiting for choice menu selection
        wait_btn,
        wait_shsm,
        finished // end of script reached
    };

    class script_vm
    {
    public:
        script_vm() = default;
        ~script_vm();

        script_vm(const script_vm &) = delete;
        script_vm &operator=(const script_vm &) = delete;

        // Initializes SDL window/renderer and all engine subsystems from config
        bool init(const engine_config &cfg);
        void shutdown();

        // Loads and parses a chapter script + optional localization file
        bool load_chapter(int episode, int chapter);
        bool load_script_files(const std::filesystem::path &script_path);

        // Jumps execution to a specific label (e.g. "d47851")
        bool jump_to_label(const std::string &label);

        // Runs the main SDL event/update/render loop until window close or script end
        void run_main_loop();

        // Single-frame step API (if driving VM externally)
        void handle_event(const SDL_Event &e);
        void update();
        void render();

        bool is_running() const { return m_window_open && m_wait_state != vm_wait_state::finished; }

        void set_master_volume(float vol);
        void set_bgm_volume(float vol);
        void set_se_volume(float vol);
        void set_voice_volume(float vol);

    private:
        struct shsm_state
        {
            SDL_Texture *tex = nullptr;
            int tex_w = 0;
            int tex_h = 0;
            uint64_t start_ms = 0;
            uint32_t dur_ms = 0;
            bool active = false;
        } m_shsm;

        void clear_shsm();

        uint32_t m_skip_render_tick = 0;
        bool m_frame_dirty = true;

        SDL_Texture *m_stage_cache_tex = nullptr;
        int m_stage_cache_w = 0;
        int m_stage_cache_h = 0;
        bool m_stage_cache_valid = false;

        button_manager m_buttons;

        umi::graphics::overlay_engine m_overlay;
        parse_types::script_data m_stdlib;
        void load_functions_lib(const std::filesystem::path &lib_path);

        void step_commands();
        void execute_command(const parse_types::command &cmd);
        void begin_dialogue(const parse_types::dialogue &dlg);
        void present_next_segment();
        void update_ui_layout();
        void switch_to_nvl_mode(bool nvl);
        std::string resolve_speaker_name(const std::string &char_id) const;

        void push_backlog(const std::string &speaker, const std::string &text,
                          parse_types::truth_color truth,
                          const std::string &v_char, const std::string &v_file);
        void open_backlog();
        void close_backlog();
        void rebuild_backlog_view();

        void open_settings();
        void close_settings();
        void rebuild_settings_view();

        // audio Settings overlay
        bool m_settings_open = false;
        int m_settings_cursor = 0; // 0 = Master, 1 = BGM, 2 = SE, 3 = Voice
        umi::graphics::frame_box m_settings_box;
        umi::graphics::text_engine m_settings_text;

        uint64_t m_skip_next_ms = 0;

        // async d2 / wait_on_d synchronization & agpt quake state
        int m_async_d_step = 0;
        int m_waiting_d_target = -1;
        int m_quake_amp_x = 0;
        int m_quake_amp_y = 0;
        int m_quake_cycle_ms = 50;

        // backlog (history overlay)
        bool m_backlog_open = false;
        std::vector<backlog_entry> m_backlog;
        size_t m_backlog_scroll = 0; 
        umi::graphics::frame_box m_backlog_box;
        umi::graphics::text_engine m_backlog_text;

        engine_config m_cfg;
        SDL_Window *m_window = nullptr;
        SDL_Renderer *m_ren = nullptr;
        int m_win_w = 1280;
        int m_win_h = 720;
        bool m_window_open = false;

        // independent subsystems
        umi::audio::audio_engine m_audio;
        umi::video m_video;
        umi::graphics::bg_engine m_bg;
        umi::graphics::sprite_engine m_sprites;
        umi::graphics::mouth_engine m_mouths;
        umi::graphics::eq_engine m_eq;
        umi::graphics::text_engine m_text;
        umi::graphics::text_engine m_name_text;
        umi::graphics::frame_box m_dialogue_box;
        umi::graphics::frame_box m_name_box;

        std::unordered_map<std::string, std::string> m_str_aliases;
        std::unordered_map<std::string, int> m_num_aliases;

        void show_audio_toast(const std::string &label);

        // audio debug toast (top-right corner)
        umi::graphics::frame_box m_toast_box;
        umi::graphics::text_engine m_toast_text;
        uint64_t m_toast_hide_ms = 0;

        // script state
        parse_types::script_data m_script;
        size_t m_pc = 0;
        std::vector<size_t> m_call_stack;
        std::vector<int> m_int_vars = std::vector<int>(16384, 0);
        std::vector<std::string> m_str_vars = std::vector<std::string>(16384);
        std::unordered_map<std::string, std::string> m_speaker_aliases;

        // execution and wait state
        vm_wait_state m_wait_state = vm_wait_state::finished;
        uint64_t m_wait_until_ms = 0;

        // active dialogue staging
        parse_types::dialogue m_active_dialogue;
        size_t m_segment_index = 0;
        std::string m_current_speaker;
        bool m_nvl_mode = false;
        bool m_ui_hidden = false;

        // player QoL modes
        bool m_auto_mode = false;
        bool m_skip_mode = false;
        uint64_t m_auto_next_ms = 0;
        bool m_pending_box_hide = false;
        bool m_skip_allowed = true;
        bool m_wait_skippable = true;

        inline int eval(const parse_types::int_arg &arg) const
        {
            int val = arg.literal;
            if (arg.var_idx >= 0 && size_t(arg.var_idx) < m_int_vars.size())
                val += arg.var_sign * m_int_vars[size_t(arg.var_idx)];
            return val;
        }

        std::string resolve_str(const std::string &raw) const;
        bool invoke_script_func(const std::string &raw_name, const std::vector<std::string> &args);

        struct select_item_ui
        {
            std::string text;
            std::string target_label;
            SDL_Rect rect{0, 0, 0, 0};
            umi::graphics::frame_box box;
            umi::graphics::text_engine label;
        };

        std::vector<std::unique_ptr<select_item_ui>> m_select_items;
        int m_select_cursor = 0;

        void begin_select(const parse_types::select &sel);
        void clear_select();
        void update_select_layout();

        std::vector<uint8_t> extract_voice_amplitudes(const std::string &char_id, const std::string &voice_id) const;
        
        std::unordered_map<std::string, std::vector<int>> m_int_arrays;
        std::unordered_map<std::string, std::vector<std::string>> m_str_arrays;
    };

} // namespace umi::core
