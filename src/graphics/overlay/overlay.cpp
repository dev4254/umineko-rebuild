#include "graphics/overlay/overlay.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>

#include "stb/stb_image.h"

namespace stdfs = std::filesystem;

namespace umi::graphics
{
    overlay_engine::~overlay_engine()
    {
        shutdown();
    }

    bool overlay_engine::init(
        SDL_Renderer *renderer,
        const std::string &assets_base_dir,
        const std::string &font_path,
        int screen_w,
        int screen_h)
    {
        shutdown();
        if (!renderer)
            return false;

        m_ren = renderer;
        m_assets_dir = assets_base_dir;
        std::replace(m_assets_dir.begin(), m_assets_dir.end(), '\\', '/');
        if (!m_assets_dir.empty() && m_assets_dir.back() != '/')
            m_assets_dir.push_back('/');

        m_font_path = font_path;
        m_screen_w = screen_w;
        m_screen_h = screen_h;

        if (!m_font_path.empty())
            m_text.init(m_ren, m_font_path, 32);

        return true;
    }

    void overlay_engine::shutdown()
    {
        clear_all();
        m_text.shutdown();
        m_ren = nullptr;
    }

    void overlay_engine::set_screen_size(int w, int h)
    {
        if (w > 0 && h > 0)
        {
            m_screen_w = w;
            m_screen_h = h;
        }
    }

    std::string overlay_engine::resolve_asset_path(const std::string &raw_path) const
    {
        std::string clean = raw_path;
        if (!clean.empty() && clean[0] == ':')
        {
            const size_t semi = clean.find(';');
            if (semi != std::string::npos)
                clean = clean.substr(semi + 1);
        }
        std::replace(clean.begin(), clean.end(), '\\', '/');

        stdfs::path direct(clean);
        if (direct.is_absolute() && stdfs::exists(direct))
            return direct.string();

        const stdfs::path candidates[] = {
            stdfs::path(m_assets_dir) / clean,
            stdfs::path(m_assets_dir) / "bg" / "1080p" / clean,
            stdfs::path(m_assets_dir) / "bg" / "720p" / clean,
            stdfs::path(m_assets_dir) / "bg" / "480p" / clean,
            stdfs::path(m_assets_dir) / "bg" / clean,
            stdfs::path(m_assets_dir) / "picture" / clean,
            stdfs::path(m_assets_dir) / "effect" / clean,
            stdfs::path("assets") / clean};

        static const char *exts[] = {"", ".png", ".jpg", ".bmp", ".webp"};
        for (const auto &base_p : candidates)
        {
            for (const char *ext : exts)
            {
                stdfs::path p = base_p;
                if (ext[0] != '\0')
                    p += ext;
                std::error_code ec;
                if (stdfs::is_regular_file(p, ec))
                    return p.string();
            }
        }
        return "";
    }

    void overlay_engine::parse_text_sprite(const std::string &spec, overlay_item &out_item) const
    {
        std::string body = spec;
        if (body.starts_with(":s;"))
            body = body.substr(3);

        out_item.text_col = text_color_id::white;
        if (!body.empty() && body[0] == '#' && body.size() >= 7)
        {
            const uint32_t rgb = uint32_t(std::strtoul(body.substr(1, 6).c_str(), nullptr, 16));
            const uint8_t r = uint8_t((rgb >> 16) & 0xFF);
            const uint8_t g = uint8_t((rgb >> 8) & 0xFF);
            const uint8_t b = uint8_t(rgb & 0xFF);

            if (r > 200 && g > 180 && b < 100)
                out_item.text_col = text_color_id::yellow;
            else if (r > 200 && g < 100 && b < 100)
                out_item.text_col = text_color_id::red;
            else if (b > 200 && r < 120)
                out_item.text_col = text_color_id::blue;
            else if (r < 160 && g < 160 && b < 160)
                out_item.text_col = text_color_id::gray;

            body = body.substr(7);
        }

        const size_t t1 = body.find('`');
        const size_t t2 = (t1 != std::string::npos) ? body.rfind('`') : std::string::npos;
        if (t1 != std::string::npos && t2 != std::string::npos && t2 > t1)
            body = body.substr(t1 + 1, t2 - t1 - 1);

        std::string plain;
        plain.reserve(body.size());
        for (size_t i = 0; i < body.size(); ++i)
        {
            if (body[i] == '{')
            {
                const size_t colon = body.find(':', i);
                if (colon != std::string::npos)
                {
                    i = colon;
                    continue;
                }
            }
            if (body[i] == '}')
                continue;
            plain.push_back(body[i]);
        }

        out_item.is_text = true;
        out_item.plain_text = plain.empty() ? " " : std::move(plain);
        out_item.tex_w = std::max(40, int(out_item.plain_text.size()) * 18);
        out_item.tex_h = 42;
    }

    void overlay_engine::load_sprite(int id, const std::string &path_or_text, int x, int y, bool visible)
    {
        if (!m_ren || id < 0)
            return;

        clear_sprite(id);

        overlay_item item;
        item.id = id;
        item.x = item.start_x = item.target_x = float(x);
        item.y = item.start_y = item.target_y = float(y);
        item.visible = visible;

        if (path_or_text.starts_with(":s;"))
        {
            parse_text_sprite(path_or_text, item);
            m_items.insert_or_assign(id, std::move(item));
            return;
        }

        const std::string resolved = resolve_asset_path(path_or_text);
        if (resolved.empty())
        {
            SDL_Log("overlay_engine: MISSING sprite #%d '%s'", id, path_or_text.c_str());
            return;
        }

        int w = 0, h = 0, comp = 0;
        unsigned char *pixels = stbi_load(resolved.c_str(), &w, &h, &comp, 4);
        if (!pixels)
            return;

        item.tex_w = w;
        item.tex_h = h;
        item.alpha_mask.resize(size_t(w) * size_t(h));
        for (size_t i = 0; i < item.alpha_mask.size(); ++i)
            item.alpha_mask[i] = pixels[i * 4 + 3];

        SDL_Texture *tex = SDL_CreateTexture(m_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
        if (tex)
        {
            SDL_UpdateTexture(tex, nullptr, pixels, w * 4);
            SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
            SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);
        }
        stbi_image_free(pixels);
        item.tex = tex;

        if (item.tex)
            m_items.insert_or_assign(id, std::move(item));
    }

    void overlay_engine::set_visible(int id, bool visible)
    {
        if (auto it = m_items.find(id); it != m_items.end())
            it->second.visible = visible;
    }

    void overlay_engine::move_sprite(int id, int x, int y, int duration_ms, bool relative)
    {
        auto it = m_items.find(id);
        if (it == m_items.end())
            return;

        overlay_item &sp = it->second;
        const float dst_x = relative ? (sp.x + float(x)) : float(x);
        const float dst_y = relative ? (sp.y + float(y)) : float(y);

        if (duration_ms <= 0)
        {
            sp.x = sp.start_x = sp.target_x = dst_x;
            sp.y = sp.start_y = sp.target_y = dst_y;
            sp.move_animating = false;
        }
        else
        {
            sp.start_x = sp.x;
            sp.start_y = sp.y;
            sp.target_x = dst_x;
            sp.target_y = dst_y;
            sp.move_start_ms = SDL_GetTicks64();
            sp.move_dur_ms = uint32_t(duration_ms);
            sp.move_animating = true;
        }
    }

    void overlay_engine::set_x(int id, int x, int duration_ms)
    {
        auto it = m_items.find(id);
        if (it != m_items.end())
            move_sprite(id, x, int(std::lround(it->second.target_y)), duration_ms, false);
    }

    void overlay_engine::set_y(int id, int y, int duration_ms)
    {
        auto it = m_items.find(id);
        if (it != m_items.end())
            move_sprite(id, int(std::lround(it->second.target_x)), y, duration_ms, false);
    }

    void overlay_engine::set_alpha(int id, int alpha, int duration_ms, int easing)
    {
        auto it = m_items.find(id);
        if (it == m_items.end())
            return;

        overlay_item &sp = it->second;
        const float dst_a = float(std::clamp(alpha, 0, 255));
        if (duration_ms <= 0)
        {
            sp.alpha = sp.start_alpha = sp.target_alpha = dst_a;
            sp.alpha_animating = false;
        }
        else
        {
            sp.start_alpha = sp.alpha;
            sp.target_alpha = dst_a;
            sp.alpha_start_ms = SDL_GetTicks64();
            sp.alpha_dur_ms = uint32_t(duration_ms);
            sp.alpha_easing = easing;
            sp.alpha_animating = true;
        }
    }

    void overlay_engine::set_scale(int id, float sx_pct, float sy_pct)
    {
        if (auto it = m_items.find(id); it != m_items.end())
        {
            it->second.scale_x = sx_pct / 100.0f;
            it->second.scale_y = sy_pct / 100.0f;
        }
    }

    void overlay_engine::clear_sprite(int id)
    {
        auto it = m_items.find(id);
        if (it == m_items.end())
            return;
        if (it->second.tex)
            SDL_DestroyTexture(it->second.tex);
        m_items.erase(it);
    }

    void overlay_engine::clear_all()
    {
        for (auto &kv : m_items)
        {
            if (kv.second.tex)
                SDL_DestroyTexture(kv.second.tex);
        }
        m_items.clear();
    }

    bool overlay_engine::has_sprite(int id) const
    {
        return m_items.find(id) != m_items.end();
    }

    bool overlay_engine::is_animating() const
    {
        for (const auto &kv : m_items)
        {
            if (kv.second.move_animating || (kv.second.alpha_animating && kv.second.alpha_easing != 5))
                return true;
        }
        return false;
    }

    bool overlay_engine::hit_test(int id, int win_x, int win_y, bool pixel_accurate) const
    {
        auto it = m_items.find(id);
        if (it == m_items.end())
            return false;

        const overlay_item &sp = it->second;
        if (sp.tex_w <= 0 || sp.tex_h <= 0)
            return false;
        const float vx = float(win_x) * (1920.0f / float(std::max(1, m_screen_w)));
        const float vy = float(win_y) * (1080.0f / float(std::max(1, m_screen_h)));
        const float w = float(sp.tex_w) * sp.scale_x;
        const float h = float(sp.tex_h) * sp.scale_y;
        if (vx < sp.x || vx >= sp.x + w || vy < sp.y || vy >= sp.y + h)
            return false;
        if (!pixel_accurate || sp.is_text || sp.alpha_mask.empty())
            return true;
        const int px = int((vx - sp.x) / std::max(0.001f, sp.scale_x));
        const int py = int((vy - sp.y) / std::max(0.001f, sp.scale_y));
        if (px < 0 || px >= sp.tex_w || py < 0 || py >= sp.tex_h)
            return false;
        return sp.alpha_mask[size_t(py) * size_t(sp.tex_w) + size_t(px)] > 24;
    }
    void overlay_engine::update()
    {
        const uint64_t now = SDL_GetTicks64();
        for (auto &kv : m_items)
        {
            overlay_item &sp = kv.second;
            if (sp.move_animating)
            {
                const uint64_t el = (now >= sp.move_start_ms) ? (now - sp.move_start_ms) : 0;
                if (el >= sp.move_dur_ms)
                {
                    sp.x = sp.target_x;
                    sp.y = sp.target_y;
                    sp.move_animating = false;
                }
                else
                {
                    const float t = float(el) / float(sp.move_dur_ms);
                    const float inv = 1.0f - t;
                    const float ease = 1.0f - (inv * inv * inv);
                    sp.x = sp.start_x + (sp.target_x - sp.start_x) * ease;
                    sp.y = sp.start_y + (sp.target_y - sp.start_y) * ease;
                }
            }
            if (sp.alpha_animating)
            {
                const uint64_t el = (now >= sp.alpha_start_ms) ? (now - sp.alpha_start_ms) : 0;
                if (sp.alpha_easing == 5 && sp.alpha_dur_ms > 0)
                {
                    const float phase = (float(el) / float(sp.alpha_dur_ms)) * 2.0f * 3.14159265f;
                    const float wave = 0.5f - 0.5f * std::cos(phase);
                    sp.alpha = sp.start_alpha + (sp.target_alpha - sp.start_alpha) * wave;
                }
                else if (el >= sp.alpha_dur_ms)
                {
                    sp.alpha = sp.target_alpha;
                    sp.alpha_animating = false;
                }
                else
                {
                    const float t = float(el) / float(sp.alpha_dur_ms);
                    sp.alpha = sp.start_alpha + (sp.target_alpha - sp.start_alpha) * t;
                }
            }
        }
    }
    void overlay_engine::render()
    {
        if (!m_ren || m_items.empty())
            return;
        const float sx = float(m_screen_w) / 1920.0f;
        const float sy = float(m_screen_h) / 1080.0f;
        for (auto it = m_items.rbegin(); it != m_items.rend(); ++it)
        {
            const overlay_item &sp = it->second;
            if (!sp.visible || sp.alpha <= 0.5f)
                continue;
            const int draw_x = int(std::lround(sp.x * sx));
            const int draw_y = int(std::lround(sp.y * sy));
            if (sp.is_text)
            {
                m_text.clear();
                m_text.set_box(std::max(0, draw_x), std::max(0, draw_y), std::max(200, m_screen_w - draw_x));
                m_text.set_opacity(sp.alpha / 255.0f);
                m_text.print(sp.plain_text, sp.text_col, static_cast<uint16_t>(text_speed::instant));
                m_text.update();
                m_text.render();
                continue;
            }
            if (!sp.tex)
                continue;
            SDL_FRect dst{
                sp.x * sx,
                sp.y * sy,
                float(sp.tex_w) * sp.scale_x * sx,
                float(sp.tex_h) * sp.scale_y * sy};
            SDL_SetTextureAlphaMod(sp.tex, Uint8(std::lround(std::clamp(sp.alpha, 0.0f, 255.0f))));
            SDL_RenderCopyF(m_ren, sp.tex, nullptr, &dst);
        }
    }
} // namespace umi::graphics
