// file:   eq.cpp
// Author: dev4254 (github)
// Copyright (c) 2026 dev4254
// Low-level Screen Camera Shake, Color Overlays & Generic Particle Emitter

#include "graphics/eq/eq.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>

#include "stb/stb_image.h"

namespace stdfs = std::filesystem;

namespace umi::graphics
{
    namespace
    {
        constexpr float k_pi = 3.1415926535f;
    } // namespace

    eq_engine::~eq_engine()
    {
        shutdown();
    }

    bool eq_engine::init(SDL_Renderer *renderer, int screen_w, int screen_h)
    {
        shutdown();
        if (!renderer)
            return false;

        m_ren = renderer;
        m_screen_w = screen_w;
        m_screen_h = screen_h;
        m_last_update_ms = SDL_GetTicks64();
        return true;
    }

    void eq_engine::shutdown()
    {
        m_emitters.clear();
        m_z_overrides.clear();
        for (auto &kv : m_tex_cache)
        {
            if (kv.second)
                SDL_DestroyTexture(kv.second);
        }
        m_tex_cache.clear();

        m_shake = shake_state{};
        m_camera_offset = SDL_Point{0, 0};
        m_monocro_enabled = false;
        m_flash_active = false;
        m_ren = nullptr;
    }

    void eq_engine::set_screen_size(int w, int h)
    {
        if (w > 0 && h > 0)
        {
            m_screen_w = w;
            m_screen_h = h;
        }
    }

    // --- Screen Shake ---------------------------------------------------------

    void eq_engine::trigger_shake(int amp_x, int amp_y, int duration_ms, int cycle_ms, bool decay)
    {
        if (duration_ms <= 0 || (amp_x == 0 && amp_y == 0))
        {
            stop_shake();
            return;
        }

        m_shake.active = true;
        m_shake.amp_x = float(std::abs(amp_x));
        m_shake.amp_y = float(std::abs(amp_y));
        m_shake.cycle_ms = std::max(16, cycle_ms);
        m_shake.decay = decay;
        m_shake.start_ms = SDL_GetTicks64();
        m_shake.duration_ms = uint32_t(duration_ms);
    }

    void eq_engine::stop_shake()
    {
        m_shake.active = false;
        m_camera_offset = SDL_Point{0, 0};
    }

    void eq_engine::set_shake_intensity(float multiplier)
    {
        m_shake_intensity = std::clamp(multiplier, 0.0f, 3.0f);
    }

    // --- Overlays -------------------------------------------------------------

    void eq_engine::set_monochrome(bool enabled, uint8_t r, uint8_t g, uint8_t b)
    {
        m_monocro_enabled = enabled;
        m_monocro_color = SDL_Color{r, g, b, 255};
    }

    void eq_engine::trigger_flash(uint8_t r, uint8_t g, uint8_t b, int duration_ms)
    {
        if (duration_ms <= 0)
            return;

        m_flash_active = true;
        m_flash_color = SDL_Color{r, g, b, 255};
        m_flash_start_ms = SDL_GetTicks64();
        m_flash_dur_ms = uint32_t(duration_ms);
    }

    // --- Generic Slot Particle Emitter ----------------------------------------

    SDL_Texture *eq_engine::load_or_get_particle_tex(const std::string &path, int &out_w, int &out_h)
    {
        out_w = 0;
        out_h = 0;
        if (!m_ren || path.empty())
            return nullptr;

        if (auto it = m_tex_cache.find(path); it != m_tex_cache.end() && it->second)
        {
            SDL_QueryTexture(it->second, nullptr, nullptr, &out_w, &out_h);
            return it->second;
        }

        std::error_code ec;
        if (!stdfs::is_regular_file(path, ec))
            return nullptr;

        int w = 0, h = 0, comp = 0;
        unsigned char *pixels = stbi_load(path.c_str(), &w, &h, &comp, 4);
        if (!pixels || w <= 0 || h <= 0)
        {
            if (pixels)
                stbi_image_free(pixels);
            return nullptr;
        }

        // convert black backed particle sprites to alpha if opaque
        const size_t total = size_t(w) * size_t(h);
        for (size_t i = 0; i < total; ++i)
        {
            const uint8_t r = pixels[i * 4 + 0];
            const uint8_t g = pixels[i * 4 + 1];
            const uint8_t b = pixels[i * 4 + 2];
            const uint8_t a = pixels[i * 4 + 3];
            const uint8_t luma = std::max({r, g, b});
            pixels[i * 4 + 3] = (a < 250) ? a : luma;
        }

        SDL_Texture *tex = SDL_CreateTexture(m_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
        if (tex)
        {
            SDL_UpdateTexture(tex, nullptr, pixels, w * 4);
            SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_ADD);
            SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);
            m_tex_cache.emplace(path, tex);
            out_w = w;
            out_h = h;
        }
        stbi_image_free(pixels);
        return tex;
    }

    void eq_engine::set_particle_base(const std::string &slot, const std::string &tex_path)
    {
        if (slot.empty())
            return;

        particle_emitter &em = m_emitters[slot];
        em.active = true;
        em.paused = false;
        if (auto ov = m_z_overrides.find(slot); ov != m_z_overrides.end())
            em.z_order = ov->second;
        else
            em.z_order = std::atoi(slot.c_str());

        em.tex = load_or_get_particle_tex(tex_path, em.tex_w, em.tex_h);
        if (em.amount <= 0)
            em.amount = 200;
        respawn_emitter(em, true);
    }

    void eq_engine::set_particle_blend(const std::string &slot, const std::string &mode)
    {
        auto it = m_emitters.find(slot);
        if (it == m_emitters.end())
            return;
        it->second.blend_mode = (mode == "add") ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND;
    }

    void eq_engine::set_particle_amount(const std::string &slot, int count)
    {
        if (slot.empty())
            return;
        if (count <= 0)
        {
            clear_particles(slot);
            return;
        }
        particle_emitter &em = m_emitters[slot];
        em.active = true;
        em.amount = std::clamp(count, 1, 1200);
        respawn_emitter(em, true);
    }

    void eq_engine::set_particle_speed(const std::string &slot, int speed)
    {
        if (slot.empty())
            return;
        particle_emitter &em = m_emitters[slot];
        em.base_speed = std::max(10.0f, float(speed));
        respawn_emitter(em, true);
    }

    void eq_engine::set_particle_wind(const std::string &slot, int wind)
    {
        if (slot.empty())
            return;
        particle_emitter &em = m_emitters[slot];
        em.wind_x = float(wind);
        em.angle_rad = (em.base_speed > 1.0f) ? std::atan2(em.wind_x, em.base_speed) : 0.0f;
    }

    void eq_engine::set_particle_style(const std::string &slot, int style)
    {
        if (slot.empty())
            return;
        particle_emitter &em = m_emitters[slot];
        em.style = style;
        respawn_emitter(em, true);
    }

    void eq_engine::set_particle_pause(const std::string &slot, bool paused)
    {
        auto it = m_emitters.find(slot);
        if (it != m_emitters.end())
            it->second.paused = paused;
    }

    void eq_engine::cover_particles(const std::string &slot)
    {
        auto it = m_emitters.find(slot);
        if (it != m_emitters.end())
            respawn_emitter(it->second, true);
    }

    void eq_engine::set_particle_z_order(const std::string &slot, const std::string &ref_slot)
    {
        if (slot.empty())
            return;
        if (ref_slot.empty())
        {
            m_z_overrides.erase(slot);
            if (auto it = m_emitters.find(slot); it != m_emitters.end())
                it->second.z_order = std::atoi(slot.c_str());
            return;
        }
        const int ref_ord = std::atoi(ref_slot.c_str());
        const int target_z = (ref_ord < 3) ? 2 : ref_ord;
        m_z_overrides[slot] = target_z;
        if (auto it = m_emitters.find(slot); it != m_emitters.end())
            it->second.z_order = target_z;
    }

    void eq_engine::clear_particles(const std::string &slot)
    {
        if (slot.empty())
            return;
        if (slot == "*" || slot == "-1")
        {
            m_emitters.clear();
            return;
        }
        m_emitters.erase(slot);
    }

    void eq_engine::clear_all_particles()
    {
        m_emitters.clear();
    }

    bool eq_engine::has_active_particles() const
    {
        for (const auto &kv : m_emitters)
            if (kv.second.active && !kv.second.paused && !kv.second.items.empty())
                return true;
        return false;
    }

    void eq_engine::respawn_emitter(particle_emitter &em, bool spread_full_screen)
    {
        if (em.amount <= 0)
            return;
        em.items.resize(size_t(em.amount));

        const float sx = float(m_screen_w) / 1920.0f;
        const float sy = float(m_screen_h) / 1080.0f;
        const float margin_x = float(m_screen_h) * std::abs(std::tan(em.angle_rad)) + 160.0f;

        std::uniform_real_distribution<float> dist_x(-margin_x, float(m_screen_w) + margin_x);
        std::uniform_real_distribution<float> dist_y(
            spread_full_screen ? -float(m_screen_h) : -float(m_screen_h) * 0.4f,
            spread_full_screen ? float(m_screen_h) : 0.0f);
        std::uniform_real_distribution<float> dist_01(0.0f, 1.0f);
        std::uniform_real_distribution<float> dist_phase(0.0f, 2.0f * k_pi);

        const float base_w = (em.tex_w > 0) ? float(em.tex_w) : 4.0f;
        const float base_h = (em.tex_h > 0) ? float(em.tex_h) : 96.0f;

        for (auto &p : em.items)
        {
            const float u = dist_01(m_rng);
            const float z = u * u;
            p.x = dist_x(m_rng);
            p.y = dist_y(m_rng);
            p.phase = dist_phase(m_rng);

            if (em.style == 2)
            {
                // floating glowing particles / orbs
                p.speed = (45.0f + 85.0f * z) * sy;
                p.sway_amp = (18.0f + 35.0f * (1.0f - z)) * sx;
                const float sc = (0.45f + 0.65f * z);
                p.width = std::max(6.0f, base_w * sc * sx);
                p.length = std::max(6.0f, base_h * sc * sy);
                p.alpha = uint8_t(std::clamp(110.0f + 130.0f * z, 90.0f, 245.0f));
            }
            else
            {
                // falling streaks (rain / heavy rain)
                p.speed = em.base_speed * (0.65f + 0.85f * z) * sy;
                p.sway_amp = 0.0f;
                const float sc = (0.85f + 1.05f * z);
                p.width = std::max(4.0f, base_w * (0.95f + 0.90f * z) * sx);
                p.length = std::max(70.0f, base_h * sc * sy);
                p.alpha = uint8_t(std::clamp(160.0f + 95.0f * z, 150.0f, 255.0f));
            }
        }
    }
    // --- Frame Update ---------------------------------------------------------
    void eq_engine::update()
    {
        const uint64_t now = SDL_GetTicks64();
        const float dt = std::clamp(float(now - m_last_update_ms) / 1000.0f, 0.0f, 0.05f);
        m_last_update_ms = now;
        if (m_shake.active)
        {
            const uint64_t elapsed = (now >= m_shake.start_ms) ? (now - m_shake.start_ms) : 0;
            if (elapsed >= m_shake.duration_ms)
            {
                stop_shake();
            }
            else
            {
                const float progress = float(elapsed) / float(m_shake.duration_ms);
                const float env = m_shake.decay ? (1.0f - progress) : 1.0f;
                const float phase = (float(elapsed) / float(m_shake.cycle_ms)) * (2.0f * k_pi);
                const float scale_x = (float(m_screen_w) / 1920.0f) * m_shake_intensity;
                const float scale_y = (float(m_screen_h) / 1080.0f) * m_shake_intensity;
                m_camera_offset.x = int(std::lround(std::sin(phase) * m_shake.amp_x * env * scale_x));
                m_camera_offset.y = int(std::lround(std::cos(phase * 1.15f) * m_shake.amp_y * env * scale_y));
            }
        }
        for (auto &kv : m_emitters)
        {
            particle_emitter &em = kv.second;
            if (!em.active || em.paused || em.items.empty())
                continue;
            const float margin_x = float(m_screen_h) * std::abs(std::tan(em.angle_rad)) + 160.0f;
            const int span_x = std::max(1, int(float(m_screen_w) + margin_x * 2.0f));
            for (auto &p : em.items)
            {
                if (em.style == 2)
                {
                    p.phase += dt * 1.8f;
                    p.y -= p.speed * dt;
                    p.x += (em.wind_x * 0.25f + std::cos(p.phase) * p.sway_amp) * dt;
                    if (p.y + p.length < 0.0f)
                    {
                        p.y = float(m_screen_h) + p.length;
                        p.x = float(int(m_rng() % span_x)) - margin_x;
                    }
                }
                else
                {
                    p.x += em.wind_x * dt;
                    p.y += p.speed * dt;
                    if (p.y - p.length > float(m_screen_h))
                    {
                        p.y = -p.length - float(m_rng() % 120);
                        p.x = float(int(m_rng() % span_x)) - margin_x;
                    }
                }
            }
        }
        if (m_flash_active)
        {
            const uint64_t elapsed = (now >= m_flash_start_ms) ? (now - m_flash_start_ms) : 0;
            if (elapsed >= m_flash_dur_ms)
                m_flash_active = false;
        }
    }
    // ----------------------------------- Rendering ------------------------------------------------------------
    void eq_engine::render_emitter(const particle_emitter &em)
    {
        if (!m_ren || !em.active || em.items.empty())
            return;
        if (em.tex)
        {
            const double angle_deg = double(-em.angle_rad * 180.0f / k_pi);
            SDL_SetTextureBlendMode(em.tex, em.blend_mode);
            SDL_SetTextureColorMod(em.tex, 240, 248, 255);
            for (const auto &p : em.items)
            {
                SDL_SetTextureAlphaMod(em.tex, p.alpha);
                const SDL_FRect dst{p.x - p.width * 0.5f, p.y - p.length, p.width, p.length};
                const SDL_FPoint pivot{p.width * 0.5f, p.length};
                SDL_RenderCopyExF(m_ren, em.tex, nullptr, &dst, angle_deg, &pivot, SDL_FLIP_NONE);
            }
            return;
        }

        SDL_SetRenderDrawBlendMode(m_ren, em.blend_mode);
        const float sin_a = std::sin(em.angle_rad);
        const float cos_a = std::cos(em.angle_rad);
        for (const auto &p : em.items)
        {
            SDL_SetRenderDrawColor(m_ren, 235, 245, 255, p.alpha);
            const int x1 = int(std::lround(p.x));
            const int y1 = int(std::lround(p.y));
            const int x2 = int(std::lround(p.x - sin_a * p.length));
            const int y2 = int(std::lround(p.y - cos_a * p.length));
            SDL_RenderDrawLine(m_ren, x1, y1, x2, y2);
            SDL_RenderDrawLine(m_ren, x1 + 1, y1, x2 + 1, y2);
        }
    }
    void eq_engine::render_particles_at(int before_slot)
    {
        if (!m_ren)
            return;
        for (const auto &kv : m_emitters)
            if (kv.second.z_order == before_slot)
                render_emitter(kv.second);
    }
    void eq_engine::render_front_fx()
    {
        if (!m_ren)
            return;
        for (const auto &kv : m_emitters)
            if (kv.second.z_order >= 8)
                render_emitter(kv.second);
        if (m_monocro_enabled)
        {
            SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_MOD);
            SDL_SetRenderDrawColor(m_ren, m_monocro_color.r, m_monocro_color.g, m_monocro_color.b, 255);
            const SDL_Rect full{0, 0, m_screen_w, m_screen_h};
            SDL_RenderFillRect(m_ren, &full);
            SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
        }
        if (m_flash_active)
        {
            const uint64_t now = SDL_GetTicks64();
            const float t = std::clamp(float(now - m_flash_start_ms) / float(m_flash_dur_ms), 0.0f, 1.0f);
            const Uint8 alpha = Uint8(std::lround((1.0f - t) * float(m_flash_color.a)));
            SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(m_ren, m_flash_color.r, m_flash_color.g, m_flash_color.b, alpha);
            const SDL_Rect full{0, 0, m_screen_w, m_screen_h};
            SDL_RenderFillRect(m_ren, &full);
        }
    }
} // namespace umi::graphics
