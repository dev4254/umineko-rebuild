#pragma once

#include <SDL2/SDL.h>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "graphics/textbox/text.h"

namespace umi::graphics
{
    class overlay_engine
    {
    public:
        overlay_engine() = default;
        ~overlay_engine();

        overlay_engine(const overlay_engine &) = delete;
        overlay_engine &operator=(const overlay_engine &) = delete;

        bool init(
            SDL_Renderer *renderer,
            const std::string &assets_base_dir,
            const std::string &font_path,
            int screen_w = 1920,
            int screen_h = 1080);
        void shutdown();

        void set_screen_size(int w, int h);

        void load_sprite(int id, const std::string &path_or_text, int x, int y, bool visible);
        void set_visible(int id, bool visible);
        void move_sprite(int id, int x, int y, int duration_ms = 0, bool relative = false);
        void set_x(int id, int x, int duration_ms = 0);
        void set_y(int id, int y, int duration_ms = 0);
        void set_alpha(int id, int alpha, int duration_ms = 0, int easing = 0);
        void set_scale(int id, float sx_pct, float sy_pct);

        void clear_sprite(int id);
        void clear_all();

        bool has_sprite(int id) const;
        bool is_animating() const;
        bool hit_test(int id, int win_x, int win_y, bool pixel_accurate) const;

        void update();
        void render();

    private:
        struct overlay_item
        {
            int id = 0;
            SDL_Texture *tex = nullptr;
            int tex_w = 0;
            int tex_h = 0;
            std::vector<uint8_t> alpha_mask; // w * h for accurate hitting on opaque pixels

            bool is_text = false;
            std::string plain_text;
            text_color_id text_col = text_color_id::white;

            bool visible = true;

            float x = 0.0f;
            float y = 0.0f;
            float start_x = 0.0f;
            float start_y = 0.0f;
            float target_x = 0.0f;
            float target_y = 0.0f;
            uint64_t move_start_ms = 0;
            uint32_t move_dur_ms = 0;
            bool move_animating = false;

            float alpha = 255.0f;
            float start_alpha = 255.0f;
            float target_alpha = 255.0f;
            uint64_t alpha_start_ms = 0;
            uint32_t alpha_dur_ms = 0;
            int alpha_easing = 0; // 0 = linear, 5 = sinusoidal cycle (glow)
            bool alpha_animating = false;

            float scale_x = 1.0f;
            float scale_y = 1.0f;
        };

        std::string resolve_asset_path(const std::string &raw_path) const;
        void parse_text_sprite(const std::string &spec, overlay_item &out_item) const;

        SDL_Renderer *m_ren = nullptr;
        std::string m_assets_dir;
        std::string m_font_path;
        int m_screen_w = 1920;
        int m_screen_h = 1080;

        text_engine m_text;
        std::map<int, overlay_item> m_items;
    };

} // namespace umi::graphics
