#pragma once

#include <SDL2/SDL.h>
#include <memory>
#include <vector>

namespace umi::graphics
{

    enum class ease_type
    {
        linear,
        in_quad,
        out_quad,
        in_out_quad,
        in_cubic,
        out_cubic,
        in_out_cubic,
        in_out_sine
    };

    float ease_value(ease_type e, float t);

    struct frame_style
    {
        int radius = 10;

        SDL_Color fill{53, 25, 25, 230};
        SDL_Color fill_bottom{53, 25, 25, 230};
        bool gradient = false;

        // Outer border (optional)
        SDL_Color border{255, 255, 255, 255};
        int border_width = 0;

        // Beveled button-like rim highlights
        SDL_Color edge_light{255, 255, 255, 85};
        SDL_Color edge_shadow{0, 0, 0, 130};
        int edge_width = 1;
        float edge_softness = 0.0f;
        float light_angle = -135.0f; // Degrees in screen space (-135 = top-left)

        // Built-in Umineko PS3 presets
        static frame_style adv_default();
        static frame_style nvl_fullscreen();
        static frame_style nameplate();
    };

    std::vector<Uint32> render_frame_pixels(int w, int h, const frame_style &style);
    SDL_Texture *create_frame_texture(SDL_Renderer *ren, int w, int h, const frame_style &style);
    void draw_frame(SDL_Renderer *ren, const SDL_Rect &rect, const frame_style &style, float opacity = 1.0f);

    class frame_box
    {
    public:
        frame_box() = default;
        explicit frame_box(const SDL_Rect &rect, const frame_style &style = frame_style::adv_default());

        frame_box(frame_box &&) noexcept = default;
        frame_box &operator=(frame_box &&) noexcept = default;

        // Position & size (resizing rebuilds texture; moving is free)
        void set_rect(const SDL_Rect &rect);
        void set_position(int x, int y);
        void set_size(int w, int h);
        const SDL_Rect &rect() const { return m_rect; }

        // Appearance
        void set_style(const frame_style &style);
        const frame_style &style() const { return m_style; }

        void set_radius(int radius);
        void set_fill_color(SDL_Color color);
        void set_border(SDL_Color color, int width);
        void set_edge_colors(SDL_Color light, SDL_Color shadow, int width = 1);

        // Opacity
        void set_opacity(float opacity);
        float opacity() const { return m_opacity; }

        // Animation
        void set_fade_time(float show_sec, float hide_sec);
        void set_easing(ease_type e) { m_ease = e; }
        void set_slide(int dx, int dy);

        void show();
        void hide();
        void toggle();
        void show_now();
        void hide_now();

        void update(float dt_sec);
        void update(); // Automatically computes delta time via SDL_GetPerformanceCounter

        bool is_shown() const { return m_target; }
        bool is_hidden() const { return !m_target && m_progress <= 0.0f; }
        bool is_fully_shown() const { return m_target && m_progress >= 1.0f; }
        bool is_animating() const { return m_target ? (m_progress < 1.0f) : (m_progress > 0.0f); }

        float alpha() const;
        SDL_Point offset() const;

        // Rendering
        void render(SDL_Renderer *ren);

        // Text content layout
        void set_padding(int left, int top, int right, int bottom);
        void set_padding(int all) { set_padding(all, all, all, all); }
        SDL_Rect content_rect() const;

        void invalidate() { m_dirty = true; }
        void release()
        {
            m_tex.reset();
            m_tex_renderer = nullptr;
            m_dirty = true;
        }

    private:
        struct tex_deleter
        {
            void operator()(SDL_Texture *t) const
            {
                if (t)
                    SDL_DestroyTexture(t);
            }
        };

        bool ensure_texture(SDL_Renderer *ren);

        SDL_Rect m_rect{0, 0, 0, 0};
        frame_style m_style;
        int m_pad_l = 20;
        int m_pad_t = 16;
        int m_pad_r = 20;
        int m_pad_b = 16;

        float m_opacity = 1.0f;
        float m_fade_in = 0.25f;
        float m_fade_out = 0.20f;
        ease_type m_ease = ease_type::in_out_quad;
        int m_slide_x = 0;
        int m_slide_y = 0;

        bool m_target = false;
        float m_progress = 0.0f;
        Uint64 m_last_tick = 0;

        std::unique_ptr<SDL_Texture, tex_deleter> m_tex;
        SDL_Renderer *m_tex_renderer = nullptr;
        int m_tex_w = 0;
        int m_tex_h = 0;
        bool m_dirty = true;
    };

} // namespace umi::graphics
