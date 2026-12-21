// file: sprite.h
#pragma once

#include <SDL2/SDL.h>
#include <cstdint>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>
#include <filesystem>
#include "core/cleaner/cleaner.h"

#define SPRITE_TIME_OF_MEM_UPDATE 1000 / 4

namespace umi::graphics
{

    enum class sprite_effect
    {
        none,
        witch_breakup 
    };

    struct sprite_preload_item
    {
        std::string char_id;
        std::string pose_name;
    };

    struct active_sprite_info
    {
        std::string slot;
        std::string char_id;
        std::string pose_name;
        SDL_Rect dst_rect{0, 0, 0, 0};
        float x = 0.0f;
        float y = 0.0f;
        float breakup = 0.0f;
        float alpha = 1.0f;
        uint8_t mod_r = 255;
        uint8_t mod_g = 255;
        uint8_t mod_b = 255;
        float scale_x = 1.0f;
        float scale_y = 1.0f;
        bool grayscale = false;
    };

    class sprite_engine
    {
    public:
        sprite_engine() = default;
        ~sprite_engine();

        sprite_engine(const sprite_engine &) = delete;
        sprite_engine &operator=(const sprite_engine &) = delete;

        bool init(
            SDL_Renderer *renderer,
            const std::string &sprites_base_dir = "D:/umineko/game/assets/sprites/",
            int screen_w = 1920,
            int screen_h = 1080);
        void shutdown();

        void set_screen_size(int w, int h);
        void set_costume_folder(const std::string &folder) { m_costume_folder = folder; }

        void preload(const std::vector<sprite_preload_item> &items, size_t max_sprites = 120);

        void load_sprite(const std::string &slot, const std::string &char_id, const std::string &pose_name);
        bool load_sprite_file(const std::string &slot, const std::string &file_path);
        void set_sprite_alpha(const std::string &slot, int alpha_0_to_255, int duration_ms = 0);
        void set_sprite_breakup(const std::string &slot, int breakup_0_to_1000, int duration_ms = 0);
        void set_sprite_darken(const std::string &slot, uint8_t r, uint8_t g, uint8_t b);
        void clear_sprite(const std::string &slot);

        void set_sprite_x(const std::string &slot, int target_x, int duration_ms = 0);
        void set_sprite_y(const std::string &slot, int target_y, int duration_ms = 0);
        void set_sprite_scale_x(const std::string &slot, int scale_x_pct, int duration_ms = 0);
        void set_sprite_scale_y(const std::string &slot, int scale_y_pct, int duration_ms = 0);
        void clear_all();

        void flush(int duration_ms = 350, bool instant_skip = false);

        void update();
        void render();

        bool is_animating() const;
        std::vector<active_sprite_info> get_active_sprites() const;

        void set_sprite_visible(const std::string &slot, bool visible);
        void set_sprite_blend_mode(const std::string &slot, const std::string &mode);
        void set_scale_center(const std::string &slot, int cx, int cy);
        void set_z_order_override(const std::string &target_slot, const std::string &ref_slot);
        void evict_sprite(const std::string &char_id, const std::string &pose_name);

        umi::core::texture_gc m_gc{64 * 1024 * 1024, 10000};  // 64 MB 
        uint64_t m_last_gc_ms = 0;
        bool load_sprite_anchors(const std::filesystem::path &default_cfg_path);

    private:
        struct sprite_state
        {
            bool visible = false;
            std::string char_id;
            std::string pose_name;
            SDL_Texture *tex = nullptr;
            int tex_w = 0;
            int tex_h = 0;

            float x = 0.0f;
            float y = 0.0f;
            float scale_x = 1.0f;
            float scale_y = 1.0f;
            float alpha = 1.0f;
            float breakup = 0.0f;
            uint8_t mod_r = 255;
            uint8_t mod_g = 255;
            uint8_t mod_b = 255;
            sprite_effect effect = sprite_effect::none;

            float scale_cx = 0.0f;
            float scale_cy = 0.0f;
            bool has_scale_center = false;
            SDL_BlendMode blend_mode = SDL_BLENDMODE_BLEND;

            bool grayscale = false;
            SDL_Texture *gray_tex = nullptr;
        };

        struct animated_slot
        {
            sprite_state current;
            sprite_state prev;
            bool fading_prev = false;

            float start_breakup = 0.0f;
            float target_breakup = 0.0f;

            float start_alpha = 1.0f;
            float target_alpha = 1.0f;

            float start_x = 0.0f;
            float target_x = 0.0f;

            float start_y = 0.0f;
            float target_y = 0.0f;

            bool animating = false;
            uint64_t anim_start = 0;
            uint32_t anim_dur_ms = 0;
        };

        struct cached_tex
        {
            SDL_Texture *tex = nullptr;
            int w = 0;
            int h = 0;
            std::list<std::string>::iterator lru_it;
        };

        SDL_Texture *get_or_create_gray_texture(const std::string &char_id, const std::string &pose_name, SDL_Texture *src_tex);
        std::unordered_map<SDL_Texture *, SDL_Texture *> m_gray_cache;

        void register_slot_in_order(const std::string &slot_name);
        void remove_slot_from_order(const std::string &slot_name);

        std::string resolve_sprite_path(const std::string &char_id, const std::string &pose_name) const;
        const cached_tex *load_or_get_texture(const std::string &char_id, const std::string &pose_name);
        void evict_lru_if_needed();
        bool is_texture_in_use(SDL_Texture *tex) const;
        SDL_Rect compute_sprite_rect(const sprite_state &st) const;
        void draw_sprite_state(const sprite_state &st, float override_alpha) const;
        void draw_witch_breakup(const sprite_state &st, const SDL_Rect &dst, Uint8 alpha) const;
        static int extract_slot_order(const std::string &slot_name);

        SDL_Renderer *m_ren = nullptr;
        std::string m_base_dir = "D:/umineko/game/assets/sprites/";
        std::string m_costume_folder = "1";
        int m_screen_w = 1920;
        int m_screen_h = 1080;

        static constexpr size_t k_max_cached_textures = 18;
        std::unordered_map<std::string, cached_tex> m_cache;
        std::list<std::string> m_lru_keys;

        std::unordered_map<std::string, sprite_state> m_back_slots;
        std::unordered_map<std::string, animated_slot> m_front_slots;
        std::vector<std::string> m_slot_order;
        std::unordered_map<std::string, SDL_Point> m_anchors;
    };

} // namespace umi::graphics
