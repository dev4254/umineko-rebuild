// file: bg.h
#pragma once

#include <SDL2/SDL.h>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>
#include "core/cleaner/cleaner.h"
#include "graphics/sprite/sprite.h"

#define BG_TIME_OF_MEM_UPDATE 1000 / 4 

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
        fit,     // Preserve aspect ratio with black bars (4:3 on 16:9)
        fill     // Preserve aspect ratio and crop edges to fill screen
    };

    class bg_engine
    {
    public:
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

        void evict_bg(const std::string &image_id);
        bool load_default_pivots(const std::filesystem::path &default_cfg_path);

        void set_quality(const std::string &quality_subdir);
        void set_bg_subdir(const std::string &bg_subdir);
        void set_aspect_mode(aspect_mode mode) { m_aspect_mode = mode; }
        void set_screen_size(int w, int h);

        bool load_bg(const std::string &slot, const std::string &image_id);
        void load_bg_file(const std::string &slot, const std::string &image_id, const std::string &full_path);
        void load_color(const std::string &slot, uint8_t r, uint8_t g, uint8_t b);

        void clear_slot(const std::string &slot);
        void clear_all_slots();

        void set_slot_alpha(const std::string &slot, uint8_t alpha);
        void set_slot_color_mod(const std::string &slot, uint8_t r, uint8_t g, uint8_t b);
        void set_slot_visible(const std::string &slot, bool visible);
        void set_slot_blend_mode(const std::string &slot, const std::string &mode);
        void set_z_order_override(const std::string &target_slot, const std::string &ref_slot);

        void set_slot_x(const std::string &slot, float x, int duration_ms = 0);
        void set_slot_y(const std::string &slot, float y, int duration_ms = 0);

        bool is_rotating() const
        {
            for (const auto &kv : m_front_slots)
                if (kv.second.rot_animating || kv.second.x_animating || kv.second.y_animating)
                    return true;
            return false;
        }

        void set_slot_scale_x(const std::string &slot, float scale_percent);
        void set_slot_scale_y(const std::string &slot, float scale_percent);
        void set_slot_rot(const std::string &slot, double deg, int duration_ms = 0);

        float get_slot_x(const std::string &slot) const;
        float get_slot_y(const std::string &slot) const;
        float get_slot_scale_x(const std::string &slot) const;
        float get_slot_scale_y(const std::string &slot) const;
        uint8_t get_slot_alpha(const std::string &slot) const;
        double get_slot_rot(const std::string &slot) const;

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

        void set_set_mask(int set_id, const std::string &mask_id, const std::string &mask_image);
        void clear_mask_by_id(const std::string &mask_id);
        void clear_set_mask(int set_id);

        void set_set_x(int set_id, float x);
        void set_set_y(int set_id, float y);
        void set_set_alpha(int set_id, uint8_t alpha);
        void render_slot(int slot_order);

        umi::core::texture_gc m_gc{48 * 1024 * 1024, 10000};
        uint64_t m_last_gc_ms = 0;

    private:
        uint8_t m_tint_r = 0;
        uint8_t m_tint_g = 0;
        uint8_t m_tint_b = 0;

        void set_global_tint(uint8_t r, uint8_t g, uint8_t b)
        {
            m_tint_r = r; m_tint_g = g; m_tint_b = b;
        }

        enum class layer_kind
        {
            none,
            solid_black,
            solid_white,
            solid_yellow,
            solid_color,
            texture
        };

        struct pivot_info
        {
            float left = 0.0f;
            float top = 0.0f;
            bool has_left = false;
            bool has_top = false;
        };

        struct bg_layer
        {
            float x_start = 0.0f, x_target = 0.0f;
            uint64_t x_start_ms = 0;
            uint32_t x_dur_ms = 0;
            bool x_animating = false;

            float y_start = 0.0f, y_target = 0.0f;
            uint64_t y_start_ms = 0;
            uint32_t y_dur_ms = 0;
            bool y_animating = false;

            layer_kind kind = layer_kind::none;
            SDL_Texture *tex = nullptr; // non-owning (owned by m_cache)
            uint8_t alpha = 255;
            uint8_t mod_r = 255;
            uint8_t mod_g = 255;
            uint8_t mod_b = 255;

            float pivot_x = 0.0f;
            float pivot_y = 0.0f;
            bool has_pivot = false;

            float xpos = 0.0f;
            float ypos = 0.0f;
            float scale_x = 1.0f;
            float scale_y = 1.0f;
            double rot = 0.0;

            bool visible = true;
            SDL_BlendMode blend_mode = SDL_BLENDMODE_BLEND;

            double rot_start = 0.0;
            double rot_target = 0.0;
            double angular_vel = 0.0;
            uint64_t rot_start_ms = 0;
            uint32_t rot_dur_ms = 0;
            bool rot_animating = false;

            bool grayscale = false;
            SDL_Texture *gray_tex = nullptr;
        };

        SDL_Texture *get_or_create_gray_texture(SDL_Texture *src_tex);
        std::unordered_map<SDL_Texture *, SDL_Texture *> m_gray_cache;

        bool are_slots_identical() const;
        void prune_unused_slot_order();

        SDL_Texture *m_back_target = nullptr;
        int m_target_w = 0;
        int m_target_h = 0;

        static int parse_slot_order(const std::string &slot);
        static std::string normalize_dir(std::string dir);
        void register_slot_in_order(int order);
        void remove_slot_from_order(int order);

        std::string resolve_bg_path(const std::string &image_id) const;
        SDL_Texture *load_or_get_texture(const std::string &path);
        SDL_Rect compute_dst_rect(int tex_w, int tex_h) const;
        SDL_FRect compute_layer_rect_f(const bg_layer &layer, int tex_w, int tex_h) const;
        void draw_layer(const bg_layer &layer, float global_alpha);

        std::string m_anim_dir;

        SDL_Renderer *m_ren = nullptr;
        int m_screen_w = 1920;
        int m_screen_h = 1080;
        aspect_mode m_aspect_mode = aspect_mode::fit;

        std::string m_base_dir = "D:/umineko/game/assets/";
        std::string m_bg_subdir = "bg/";
        std::string m_quality_dir = "1080p/";
        std::string m_mask_dir = "D:/umineko-rebuild/assets/bg/";

        std::unordered_map<std::string, pivot_info> m_pivots;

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

        struct set_mask_info
        {
            std::string mask_id;
            SDL_Texture *mask_tex = nullptr; // owned by m_mask_cache
        };

        SDL_Texture *load_or_get_mask_texture(const std::string &mask_image);

        std::unordered_map<int, set_mask_info> m_set_masks;
        std::unordered_map<std::string, SDL_Texture *> m_mask_cache;
        SDL_Texture *m_set_compose_target = nullptr;
    };

} // namespace umi::graphics
