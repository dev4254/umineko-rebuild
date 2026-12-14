#pragma once

#include <SDL2/SDL.h>
#include <cstdint>
#include <map>
#include <vector>
#include <string>
#include <unordered_map>

namespace umi::graphics
{
    enum class transition_type
    {
        auto_from_id,       // Pick transition automatically from Umineko/NScripter effect_id
        crossfade,          // Direct alpha blend (old -> new)
        fade_through_black, // Fade old to black, then fade new from black (effect 24/26)
        wipe_horizontal,    // Curtain/blinds horizontal dissolve (effect 18)
        wipe_vertical,      // Curtain/blinds vertical dissolve (effect 2/6)
        pixel_dissolve
    };

    enum class aspect_mode
    {
        stretch, // Stretch to fill window
        fit,     // Preserve aspect ratio with black bars
        fill     // Preserve aspect ratio and crop edges to fill screen
    };

    class bg_engine
    {
    public:
        void play_anim(const std::string &slot, const std::string &anim_name, int mode = 1);
        bool is_anim_playing() const;

        bg_engine() = default;
        ~bg_engine();

        bg_engine(const bg_engine &) = delete;
        bg_engine &operator=(const bg_engine &) = delete;

        bool init(
            SDL_Renderer *renderer,
            int screen_w = 1920,
            int screen_h = 1080,
            const std::string &assets_base_dir = "D:/umineko/game/assets/");
        void shutdown();

        void set_quality(const std::string &quality_subdir);
        void set_bg_subdir(const std::string &bg_subdir);
        void set_aspect_mode(aspect_mode mode) { m_aspect_mode = mode; }
        void set_screen_size(int w, int h);

        void load_bg(const std::string &slot, const std::string &image_id);
        void load_bg_file(const std::string &slot, const std::string &image_id, const std::string &full_path);
        void load_color(const std::string &slot, uint8_t r, uint8_t g, uint8_t b);

        void clear_slot(const std::string &slot);
        void clear_all_slots();

        void set_slot_alpha(const std::string &slot, uint8_t alpha);
        void set_slot_color_mod(const std::string &slot, uint8_t r, uint8_t g, uint8_t b);
        void set_slot_visible(const std::string &slot, bool visible);
        void set_slot_blend_mode(const std::string &slot, const std::string &mode);
        void set_z_order_override(const std::string &target_slot, const std::string &ref_slot);

        void flush(int effect_id = 10, int duration_ms = 300, transition_type type = transition_type::auto_from_id);
        void finish_transition();

        void clear_cache();

        void update();
        void render();

        bool is_transitioning() const { return m_transitioning; }

        bool has_visible_window_bg() const
        {
            if (m_transitioning)
                return false;
            auto it = m_front_slots.find(3);
            return (it != m_front_slots.end() && it->second.kind == layer_kind::texture);
        }

        void set_anim_dir(const std::string &dir) { m_anim_dir = normalize_dir(dir); }

    private:
        enum class layer_kind
        {
            none,
            solid_black,
            solid_white,
            solid_yellow,
            solid_color,
            texture
        };

        struct bg_layer
        {
            layer_kind kind = layer_kind::none;
            SDL_Texture *tex = nullptr; // Non-owning (owned by m_cache)
            uint8_t alpha = 255;
            uint8_t mod_r = 255;
            uint8_t mod_g = 255;
            uint8_t mod_b = 255;

            std::vector<SDL_Texture *> anim_frames;
            size_t anim_index = 0;
            uint64_t anim_last_ms = 0;
            uint32_t anim_frame_ms = 33; // ~30 FPS
            bool anim_loop = false;
            bool anim_finished = true;

            bool visible = true;
            SDL_BlendMode blend_mode = SDL_BLENDMODE_BLEND;
        };

        static int parse_slot_order(const std::string &slot);
        static std::string normalize_dir(std::string dir);
        void register_slot_in_order(int order);
        void remove_slot_from_order(int order);

        std::string resolve_bg_path(const std::string &image_id) const;
        SDL_Texture *load_or_get_texture(const std::string &path);
        SDL_Rect compute_dst_rect(int tex_w, int tex_h) const;
        void draw_layer(const bg_layer &layer, float global_alpha);

        std::string m_anim_dir;

        SDL_Renderer *m_ren = nullptr;
        int m_screen_w = 1920;
        int m_screen_h = 1080;
        aspect_mode m_aspect_mode = aspect_mode::fit;

        std::string m_base_dir = "D:/umineko/game/assets/";
        std::string m_bg_subdir = "bg/";
        std::string m_quality_dir = "1080p/";

        // Slots indexed by native integer order (s0_1 -> 1, s0_3 -> 3, s1_3 -> 1003)
        std::map<int, bg_layer> m_front_slots;
        std::map<int, bg_layer> m_back_slots;
        std::vector<int> m_slot_order;

        bool m_transitioning = false;
        uint64_t m_trans_start = 0;
        uint32_t m_trans_dur_ms = 0;
        float m_trans_alpha = 1.0f;

        std::unordered_map<std::string, SDL_Texture *> m_cache;

        static transition_type resolve_transition_type(int effect_id, transition_type requested);
        void render_slot_map(const std::map<int, bg_layer> &slots, float global_alpha);
        void render_wipe_transition(bool horizontal);

        transition_type m_trans_type = transition_type::crossfade;

        void init_dissolve_grid();
        void render_pixel_dissolve();

        std::vector<float> m_dissolve_thresholds;
    };

} // namespace umi::graphics
