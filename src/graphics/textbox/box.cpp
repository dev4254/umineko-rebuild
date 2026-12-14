#include "graphics/textbox/box.h"

#include <algorithm>
#include <cmath>

namespace umi::graphics
{

    namespace
    {
        constexpr float k_pi = 3.14159265358979f;

        inline float sat(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
        inline float fmin2(float a, float b) { return a < b ? a : b; }
        inline float fmax2(float a, float b) { return a > b ? a : b; }
        inline float smooth01(float t)
        {
            t = sat(t);
            return t * t * (3.0f - 2.0f * t);
        }

        // Straight (unpremultiplied) alpha color: r, g, b in 0..255, a in 0..1
        struct rgba
        {
            float r, g, b, a;
        };

        inline rgba to_rgba(const SDL_Color &c)
        {
            return rgba{float(c.r), float(c.g), float(c.b), float(c.a) / 255.0f};
        }

        inline rgba mix(const rgba &x, const rgba &y, float t)
        {
            return rgba{
                x.r + (y.r - x.r) * t,
                x.g + (y.g - x.g) * t,
                x.b + (y.b - x.b) * t,
                x.a + (y.a - x.a) * t};
        }

        // Porter-Duff source-over compositing with extra source alpha factor k
        inline void over(rgba &d, const rgba &s, float k)
        {
            const float sa = s.a * sat(k);
            if (sa <= 0.0f)
                return;
            const float wd = d.a * (1.0f - sa);
            const float oa = sa + wd;
            d.r = (s.r * sa + d.r * wd) / oa;
            d.g = (s.g * sa + d.g * wd) / oa;
            d.b = (s.b * sa + d.b * wd) / oa;
            d.a = oa;
        }

        inline Uint32 pack_argb(const rgba &c)
        {
            const Uint32 a = Uint32(sat(c.a) * 255.0f + 0.5f);
            const Uint32 r = Uint32(fmin2(fmax2(c.r, 0.0f), 255.0f) + 0.5f);
            const Uint32 g = Uint32(fmin2(fmax2(c.g, 0.0f), 255.0f) + 0.5f);
            const Uint32 b = Uint32(fmin2(fmax2(c.b, 0.0f), 255.0f) + 0.5f);
            return (a << 24) | (r << 16) | (g << 8) | b;
        }

        struct sdf_sample
        {
            float d;
            float nx;
            float ny;
        };

        // Signed distance from center-relative point (px, py) to rounded rect (hw, hh, r)
        inline sdf_sample sdf_round_rect(float px, float py, float hw, float hh, float r)
        {
            const float qx = std::fabs(px) - (hw - r);
            const float qy = std::fabs(py) - (hh - r);
            const float sx = px < 0.0f ? -1.0f : 1.0f;
            const float sy = py < 0.0f ? -1.0f : 1.0f;

            sdf_sample o{};
            if (qx > 0.0f && qy > 0.0f)
            {
                const float len = std::sqrt(qx * qx + qy * qy);
                o.d = len - r;
                o.nx = sx * qx / len;
                o.ny = sy * qy / len;
            }
            else
            {
                o.d = fmax2(qx, qy) - r;
                if (qx > qy)
                {
                    o.nx = sx;
                    o.ny = 0.0f;
                }
                else
                {
                    o.nx = 0.0f;
                    o.ny = sy;
                }
            }
            return o;
        }

        struct frame_shader
        {
            float hw, hh, r;
            float bw, ew, soft;
            float lx, ly, linv;
            rgba c_light, c_shadow, c_border;
            bool has_edge, has_border;

            Uint32 operator()(int x, float py, const rgba &row) const
            {
                const float px = (float(x) + 0.5f) - hw;
                const sdf_sample s = sdf_round_rect(px, py, hw, hh, r);
                const float cov = sat(0.5f - s.d);

                if (cov <= 0.0f)
                {
                    rgba t = row;
                    t.a = 0.0f;
                    return pack_argb(t);
                }

                const float depth = -s.d;
                rgba acc = row;

                // Beveled rim lines directly inside the outer border
                if (has_edge)
                {
                    const float band = sat(0.5f + depth - bw) - sat(0.5f + depth - bw - ew);
                    if (band > 0.0f)
                    {
                        float k = (s.nx * lx + s.ny * ly) * linv;
                        k = fmax2(-1.0f, fmin2(1.0f, k));
                        const float fall = 1.0f - soft * sat((depth - bw) / ew);
                        const float w = fmin2(1.0f, band / cov) * fall;
                        over(acc, c_light, smooth01(k) * w);
                        over(acc, c_shadow, smooth01(-k) * w);
                    }
                }

                // Solid outer border
                if (has_border)
                {
                    const float band = sat(0.5f + depth) - sat(0.5f + depth - bw);
                    over(acc, c_border, fmin2(1.0f, band / cov));
                }

                acc.a *= cov;
                return pack_argb(acc);
            }
        };
    } // namespace

    frame_style frame_style::adv_default()
    {
        frame_style st;
        st.radius = 12;
        st.fill = SDL_Color{32, 14, 18, 225};
        st.fill_bottom = SDL_Color{16, 8, 12, 235};
        st.gradient = true;
        st.border = SDL_Color{195, 160, 95, 220};
        st.border_width = 2;
        st.edge_light = SDL_Color{255, 235, 180, 95};
        st.edge_shadow = SDL_Color{0, 0, 0, 160};
        st.edge_width = 2;
        st.edge_softness = 0.35f;
        return st;
    }

    frame_style frame_style::nvl_fullscreen()
    {
        frame_style st;
        st.radius = 0;
        st.fill = SDL_Color{8, 8, 14, 185};
        st.fill_bottom = SDL_Color{8, 8, 14, 185};
        st.gradient = false;
        st.border_width = 0;
        st.edge_width = 0;
        return st;
    }

    frame_style frame_style::nameplate()
    {
        frame_style st;
        st.radius = 8;
        st.fill = SDL_Color{48, 18, 24, 240};
        st.fill_bottom = SDL_Color{26, 10, 14, 245};
        st.gradient = true;
        st.border = SDL_Color{210, 175, 105, 235};
        st.border_width = 2;
        st.edge_light = SDL_Color{255, 240, 195, 110};
        st.edge_shadow = SDL_Color{0, 0, 0, 170};
        st.edge_width = 1;
        return st;
    }

    float ease_value(ease_type e, float t)
    {
        t = sat(t);
        switch (e)
        {
        case ease_type::linear:
            return t;
        case ease_type::in_quad:
            return t * t;
        case ease_type::out_quad:
            return 1.0f - (1.0f - t) * (1.0f - t);
        case ease_type::in_out_quad:
            return t < 0.5f ? 2.0f * t * t : 1.0f - 2.0f * (1.0f - t) * (1.0f - t);
        case ease_type::in_cubic:
            return t * t * t;
        case ease_type::out_cubic:
        {
            const float u = 1.0f - t;
            return 1.0f - u * u * u;
        }
        case ease_type::in_out_cubic:
        {
            if (t < 0.5f)
                return 4.0f * t * t * t;
            const float u = 1.0f - t;
            return 1.0f - 4.0f * u * u * u;
        }
        case ease_type::in_out_sine:
            return 0.5f - 0.5f * std::cos(k_pi * t);
        }
        return t;
    }

    std::vector<Uint32> render_frame_pixels(int w, int h, const frame_style &st)
    {
        std::vector<Uint32> out;
        if (w <= 0 || h <= 0 || w > 16384 || h > 16384)
            return out;
        out.resize(size_t(w) * size_t(h));

        frame_shader sh{};
        sh.hw = float(w) * 0.5f;
        sh.hh = float(h) * 0.5f;
        sh.r = fmin2(fmax2(float(st.radius), 0.0f), fmin2(sh.hw, sh.hh));
        sh.bw = float(st.border_width > 0 ? st.border_width : 0);
        sh.ew = float(st.edge_width > 0 ? st.edge_width : 0);
        sh.soft = sat(st.edge_softness);

        const float ang = st.light_angle * (k_pi / 180.0f);
        sh.lx = std::cos(ang);
        sh.ly = std::sin(ang);
        sh.linv = 1.0f / fmax2(std::fabs(sh.lx), std::fabs(sh.ly));

        sh.c_light = to_rgba(st.edge_light);
        sh.c_shadow = to_rgba(st.edge_shadow);
        sh.c_border = to_rgba(st.border);
        sh.has_border = sh.bw > 0.0f && st.border.a > 0;
        sh.has_edge = sh.ew > 0.0f && (st.edge_light.a > 0 || st.edge_shadow.a > 0);

        const rgba top = to_rgba(st.fill);
        const rgba bot = st.gradient ? to_rgba(st.fill_bottom) : top;

        const float margin = sh.bw + sh.ew + 1.5f;
        const int xl = int(std::ceil(margin));

        for (int y = 0; y < h; ++y)
        {
            const float cy = float(y) + 0.5f;
            const float py = cy - sh.hh;
            const rgba row = mix(top, bot, cy / float(h));
            Uint32 *line = &out[size_t(y) * size_t(w)];

#ifndef UMI_BOX_NO_FASTPATH
            const bool near_top_bottom = (sh.hh - std::fabs(py)) < (sh.r + margin);
            if (!near_top_bottom && 2 * xl < w)
            {
                for (int x = 0; x < xl; ++x)
                    line[x] = sh(x, py, row);
                std::fill(line + xl, line + (w - xl), pack_argb(row));
                for (int x = w - xl; x < w; ++x)
                    line[x] = sh(x, py, row);
                continue;
            }
#endif
            for (int x = 0; x < w; ++x)
                line[x] = sh(x, py, row);
        }
        return out;
    }

    SDL_Texture *create_frame_texture(SDL_Renderer *ren, int w, int h, const frame_style &style)
    {
        if (!ren || w <= 0 || h <= 0)
        {
            SDL_SetError("create_frame_texture: invalid arguments");
            return nullptr;
        }
        const std::vector px = render_frame_pixels(w, h, style);
        if (px.empty())
        {
            SDL_SetError("create_frame_texture: invalid frame dimensions");
            return nullptr;
        }
        SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
        if (!tex)
            return nullptr;
        if (SDL_UpdateTexture(tex, nullptr, px.data(), w * int(sizeof(Uint32))) != 0)
        {
            SDL_DestroyTexture(tex);
            return nullptr;
        }
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        return tex;
    }
    void draw_frame(SDL_Renderer *ren, const SDL_Rect &rect, const frame_style &style, float opacity)
    {
        if (!ren || opacity <= 0.0f)
            return;
        SDL_Texture *tex = create_frame_texture(ren, rect.w, rect.h, style);
        if (!tex)
            return;
        SDL_SetTextureAlphaMod(tex, Uint8(sat(opacity) * 255.0f + 0.5f));
        SDL_RenderCopy(ren, tex, nullptr, &rect);
        SDL_DestroyTexture(tex);
    }

    frame_box::frame_box(const SDL_Rect &rect, const frame_style &style)
        : m_rect(rect), m_style(style)
    {
    }
    void frame_box::set_rect(const SDL_Rect &rect) { m_rect = rect; }
    void frame_box::set_position(int x, int y)
    {
        m_rect.x = x;
        m_rect.y = y;
    }
    void frame_box::set_size(int w, int h)
    {
        m_rect.w = w;
        m_rect.h = h;
    }
    void frame_box::set_style(const frame_style &style)
    {
        m_style = style;
        m_dirty = true;
    }
    void frame_box::set_radius(int radius)
    {
        m_style.radius = radius < 0 ? 0 : radius;
        m_dirty = true;
    }
    void frame_box::set_fill_color(SDL_Color color)
    {
        m_style.fill = color;
        m_dirty = true;
    }
    void frame_box::set_border(SDL_Color color, int width)
    {
        m_style.border = color;
        m_style.border_width = width < 0 ? 0 : width;
        m_dirty = true;
    }
    void frame_box::set_edge_colors(SDL_Color light, SDL_Color shadow, int width)
    {
        m_style.edge_light = light;
        m_style.edge_shadow = shadow;
        m_style.edge_width = width < 0 ? 0 : width;
        m_dirty = true;
    }
    void frame_box::set_opacity(float opacity) { m_opacity = sat(opacity); }
    void frame_box::set_fade_time(float show_sec, float hide_sec)
    {
        m_fade_in = show_sec < 0.0f ? 0.0f : show_sec;
        m_fade_out = hide_sec < 0.0f ? 0.0f : hide_sec;
    }
    void frame_box::set_slide(int dx, int dy)
    {
        m_slide_x = dx;
        m_slide_y = dy;
    }
    void frame_box::show()
    {
        if (!m_target)
            m_last_tick = 0;
        m_target = true;
    }
    void frame_box::hide()
    {
        if (m_target)
            m_last_tick = 0;
        m_target = false;
    }
    void frame_box::toggle()
    {
        if (m_target)
            hide();
        else
            show();
    }
    void frame_box::show_now()
    {
        m_target = true;
        m_progress = 1.0f;
    }
    void frame_box::hide_now()
    {
        m_target = false;
        m_progress = 0.0f;
    }
    void frame_box::update(float dt_sec)
    {
        if (dt_sec < 0.0f)
            dt_sec = 0.0f;
        if (m_target)
            m_progress = (m_fade_in <= 0.0f) ? 1.0f : fmin2(1.0f, m_progress + dt_sec / m_fade_in);
        else
            m_progress = (m_fade_out <= 0.0f) ? 0.0f : fmax2(0.0f, m_progress - dt_sec / m_fade_out);
    }
    void frame_box::update()
    {
        const Uint64 now = SDL_GetPerformanceCounter();
        float dt = 0.0f;
        if (m_last_tick != 0)
            dt = float(double(now - m_last_tick) / double(SDL_GetPerformanceFrequency()));
        m_last_tick = now;
        update(dt);
    }
    float frame_box::alpha() const
    {
        return ease_value(m_ease, m_progress) * m_opacity;
    }
    SDL_Point frame_box::offset() const
    {
        const float k = 1.0f - ease_value(m_ease, m_progress);
        return SDL_Point{
            int(std::lround(k * float(m_slide_x))),
            int(std::lround(k * float(m_slide_y)))};
    }
    bool frame_box::ensure_texture(SDL_Renderer *ren)
    {
        if (m_tex && !m_dirty && m_tex_renderer == ren && m_tex_w == m_rect.w && m_tex_h == m_rect.h)
            return true;
        m_tex.reset();
        m_tex_renderer = nullptr;
        SDL_Texture *tex = create_frame_texture(ren, m_rect.w, m_rect.h, m_style);
        if (!tex)
            return false;
        m_tex.reset(tex);
        m_tex_renderer = ren;
        m_tex_w = m_rect.w;
        m_tex_h = m_rect.h;
        m_dirty = false;
        return true;
    }
    void frame_box::render(SDL_Renderer *ren)
    {
        if (!ren || m_rect.w <= 0 || m_rect.h <= 0)
            return;
        const float a = alpha();
        if (a <= 0.0f)
            return;
        if (!ensure_texture(ren))
            return;
        const SDL_Point o = offset();
        const SDL_Rect dst{m_rect.x + o.x, m_rect.y + o.y, m_rect.w, m_rect.h};
        SDL_SetTextureAlphaMod(m_tex.get(), Uint8(sat(a) * 255.0f + 0.5f));
        SDL_RenderCopy(ren, m_tex.get(), nullptr, &dst);
    }
    void frame_box::set_padding(int left, int top, int right, int bottom)
    {
        m_pad_l = left;
        m_pad_t = top;
        m_pad_r = right;
        m_pad_b = bottom;
    }
    SDL_Rect frame_box::content_rect() const
    {
        SDL_Rect r{
            m_rect.x + m_pad_l,
            m_rect.y + m_pad_t,
            m_rect.w - m_pad_l - m_pad_r,
            m_rect.h - m_pad_t - m_pad_b};
        if (r.w < 0)
            r.w = 0;
        if (r.h < 0)
            r.h = 0;
        return r;
    }
} // namespace umi::graphics
