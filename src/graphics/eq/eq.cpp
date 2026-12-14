#include "graphics/eq/eq.h"

#include <algorithm>
#include <cmath>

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
        m_rain_layers.clear();
        m_shards.clear();
        m_shake = shake_state{};
        m_camera_offset = SDL_Point{0, 0};
        m_monocro_enabled = false;
        m_flash_active = false;
        m_glass_cracked = false;
        m_glass_shattering = false;
        m_whirl_active = false;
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

    // --- Rain Particle System -------------------------------------------------

    void eq_engine::load_rain(const std::string &slot)
    {
        if (slot.empty())
            return;

        rain_layer &layer = m_rain_layers[slot];
        layer.active = true;
        layer.paused = false;
        layer.behind_bg = false;
        respawn_rain_layer(layer);
    }

    void eq_engine::set_rain_params(const std::string &slot, int density, int speed, int angle_deg)
    {
        if (slot.empty())
            return;
        if (density <= 0)
        {
            clear_rain(slot);
            return;
        }

        rain_layer &layer = m_rain_layers[slot];
        layer.active = true;
        layer.density = std::clamp(int(float(density) * 0.85f), 80, 900);
        layer.base_speed = std::clamp(float(speed) * 2.4f, 450.0f, 2600.0f);
        layer.angle_rad = (angle_deg == 0) ? 0.115f : (float(angle_deg) * k_pi / 180.0f);
        respawn_rain_layer(layer);
    }

    void eq_engine::set_rain_paused(const std::string &slot, bool paused)
    {
        auto it = m_rain_layers.find(slot);
        if (it != m_rain_layers.end())
            it->second.paused = paused;
    }

    void eq_engine::set_rain_behind_bg(const std::string &slot, bool behind)
    {
        auto it = m_rain_layers.find(slot);
        if (it != m_rain_layers.end())
            it->second.behind_bg = behind;
    }

    void eq_engine::clear_rain(const std::string &slot)
    {
        if (slot.empty())
            return;
        if (slot == "*" || slot == "-1")
        {
            m_rain_layers.clear();
            return;
        }
        if (m_rain_layers.erase(slot) > 0)
            return;

        const std::string prefix = slot + "_";
        for (auto it = m_rain_layers.begin(); it != m_rain_layers.end();)
        {
            if (it->first.rfind(prefix, 0) == 0)
                it = m_rain_layers.erase(it);
            else
                ++it;
        }
    }

    void eq_engine::clear_all_rain()
    {
        m_rain_layers.clear();
    }

    void eq_engine::respawn_rain_layer(rain_layer &layer)
    {
        layer.drops.resize(size_t(std::max(1, layer.density)));

        const float margin_x = float(m_screen_h) * std::abs(std::tan(layer.angle_rad)) + 160.0f;
        std::uniform_real_distribution<float> dist_x(-margin_x, float(m_screen_w) + margin_x);
        std::uniform_real_distribution<float> dist_y(-float(m_screen_h), float(m_screen_h));
        std::uniform_real_distribution<float> dist_01(0.0f, 1.0f);
        std::uniform_real_distribution<float> dist_jitter(0.90f, 1.12f);

        const float scale_h = float(m_screen_h) / 1080.0f;

        for (auto &d : layer.drops)
        {
            const float u = dist_01(m_rng);
            const float z = u * u;
            const float jitter = dist_jitter(m_rng);

            d.x = dist_x(m_rng);
            d.y = dist_y(m_rng);

            const float depth_speed = 0.45f + 1.10f * z;
            d.speed = layer.base_speed * depth_speed * jitter * scale_h;

            d.length = (14.0f + 54.0f * z) * jitter * scale_h;

            const float base_alpha = 28.0f + 122.0f * z;
            d.alpha = uint8_t(std::clamp(base_alpha * jitter, 22.0f, 165.0f));
        }
    }

    // --- Overlays & Special FX ------------------------------------------------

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

    void eq_engine::spawn_glass_shards(bool shatter)
    {
        m_shards.clear();
        const int count = shatter ? 48 : 18;
        m_shards.reserve(size_t(count));

        std::uniform_real_distribution<float> dist_x(0.0f, float(m_screen_w));
        std::uniform_real_distribution<float> dist_y(0.0f, float(m_screen_h));
        std::uniform_real_distribution<float> dist_vx(-380.0f, 380.0f);
        std::uniform_real_distribution<float> dist_vy(-250.0f, 150.0f);
        std::uniform_real_distribution<float> dist_sz(24.0f, 75.0f);
        std::uniform_real_distribution<float> dist_ang(0.0f, 6.28f);

        for (int i = 0; i < count; ++i)
        {
            glass_shard s;
            s.x = dist_x(m_rng);
            s.y = dist_y(m_rng);
            s.vx = shatter ? dist_vx(m_rng) : 0.0f;
            s.vy = shatter ? dist_vy(m_rng) : 0.0f;
            s.size = dist_sz(m_rng) * (float(m_screen_h) / 1080.0f);
            s.angle = dist_ang(m_rng);
            s.vangle = shatter ? (dist_vx(m_rng) * 0.01f) : 0.0f;
            m_shards.push_back(s);
        }
    }

    void eq_engine::trigger_screen_fx(const std::string &fx_name, int param)
    {
        (void)param;
        const uint64_t now = SDL_GetTicks64();

        if (fx_name == "show_glass")
        {
            m_glass_cracked = true;
            m_glass_shattering = false;
            m_fx_start_ms = now;
            spawn_glass_shards(false);
            trigger_flash(255, 255, 255, 140);
        }
        else if (fx_name == "break_glass3")
        {
            m_glass_cracked = false;
            m_glass_shattering = true;
            m_fx_start_ms = now;
            spawn_glass_shards(true);
            trigger_flash(255, 255, 255, 260);
            trigger_shake(18, 18, 450, 40, true);
        }
        else if (fx_name == "show_whirl")
        {
            m_whirl_active = true;
            m_whirl_start_ms = now;
            m_whirl_dur_ms = 850;
        }
    }

    void eq_engine::clear_screen_fx()
    {
        m_glass_cracked = false;
        m_glass_shattering = false;
        m_whirl_active = false;
        m_shards.clear();
    }

    // --- Frame Update ---------------------------------------------------------

    void eq_engine::update()
    {
        const uint64_t now = SDL_GetTicks64();
        const float dt = std::clamp(float(now - m_last_update_ms) / 1000.0f, 0.0f, 0.05f);
        m_last_update_ms = now;

        // 1. Update Screen Shake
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

        // 2. Update Rain Particles
        for (auto &kv : m_rain_layers)
        {
            rain_layer &layer = kv.second;
            if (!layer.active || layer.paused)
                continue;

            const float sin_a = std::sin(layer.angle_rad);
            const float cos_a = std::cos(layer.angle_rad);

            for (auto &d : layer.drops)
            {
                d.x += sin_a * d.speed * dt;
                d.y += cos_a * d.speed * dt;

                if (d.y - d.length > float(m_screen_h))
                {
                    d.y = -d.length - float(m_rng() % 120);
                    d.x = float(int(m_rng() % (m_screen_w + 300)) - 150);
                }
            }
        }

        // 3. Update Flash
        if (m_flash_active)
        {
            const uint64_t elapsed = (now >= m_flash_start_ms) ? (now - m_flash_start_ms) : 0;
            if (elapsed >= m_flash_dur_ms)
                m_flash_active = false;
        }

        // 4. Update Glass Shards
        if (m_glass_shattering)
        {
            const float gravity = 1450.0f * (float(m_screen_h) / 1080.0f);
            for (auto &s : m_shards)
            {
                s.vy += gravity * dt;
                s.x += s.vx * dt;
                s.y += s.vy * dt;
                s.angle += s.vangle * dt;
            }
            if (now - m_fx_start_ms > 1800)
            {
                m_glass_shattering = false;
                m_shards.clear();
            }
        }
        else if (m_glass_cracked)
        {
            if (now - m_fx_start_ms > 900)
            {
                m_glass_cracked = false;
                m_shards.clear();
            }
        }
        // 5. Update Whirl Vortex
        if (m_whirl_active)
        {
            if (now - m_whirl_start_ms >= m_whirl_dur_ms)
                m_whirl_active = false;
        }
    }
    // --- Rendering ------------------------------------------------------------
    void eq_engine::render_rain_layer(const rain_layer &layer)
    {
        if (!layer.active || layer.paused || layer.drops.empty())
            return;
        SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
        const float sin_a = std::sin(layer.angle_rad);
        const float cos_a = std::cos(layer.angle_rad);
        for (const auto &d : layer.drops)
        {
            SDL_SetRenderDrawColor(m_ren, 210, 225, 245, d.alpha);
            const int x1 = int(std::lround(d.x));
            const int y1 = int(std::lround(d.y));
            const int x2 = int(std::lround(d.x - sin_a * d.length));
            const int y2 = int(std::lround(d.y - cos_a * d.length));
            SDL_RenderDrawLine(m_ren, x1, y1, x2, y2);
        }
    }
    void eq_engine::render_window_weather()
    {
        if (!m_ren)
            return;
        // Render rain layers pushed behind room walls via z_order_override (e.g. s0_11 -> s0_1)
        for (const auto &kv : m_rain_layers)
        {
            if (kv.second.behind_bg)
                render_rain_layer(kv.second);
        }
    }
    void eq_engine::render_back_weather()
    {
        if (!m_ren)
            return;
        // Render finer background rain slots (e.g. "s0_7") behind sprites
        for (const auto &kv : m_rain_layers)
        {
            if (!kv.second.behind_bg && kv.first == "s0_7")
                render_rain_layer(kv.second);
        }
    }
    void eq_engine::render_front_fx()
    {
        if (!m_ren)
            return;
        const uint64_t now = SDL_GetTicks64();
        // 1. Render foreground rain layers (not pushed behind room walls)
        for (const auto &kv : m_rain_layers)
        {
            if (!kv.second.behind_bg && kv.first != "s0_7")
                render_rain_layer(kv.second);
        }
        // 2. Render Monochrome / Sepia / Red tint overlay
        if (m_monocro_enabled)
        {
            SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_MOD);
            SDL_SetRenderDrawColor(m_ren, m_monocro_color.r, m_monocro_color.g, m_monocro_color.b, 255);
            const SDL_Rect full{0, 0, m_screen_w, m_screen_h};
            SDL_RenderFillRect(m_ren, &full);
            SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
        }
        // 3. Render Glass Cracks / Shattering Shards
        if ((m_glass_cracked || m_glass_shattering) && !m_shards.empty())
        {
            SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
            const float fade = m_glass_shattering
                                   ? std::clamp(1.0f - float(now - m_fx_start_ms) / 1800.0f, 0.0f, 1.0f)
                                   : std::clamp(1.0f - float(now - m_fx_start_ms) / 900.0f, 0.0f, 1.0f);
            const Uint8 alpha = Uint8(std::lround(fade * 190.0f));
            for (const auto &s : m_shards)
            {
                const float c = std::cos(s.angle) * s.size;
                const float sn = std::sin(s.angle) * s.size;
                SDL_Point pts[4] = {
                    {int(s.x - c), int(s.y - sn)},
                    {int(s.x + sn), int(s.y - c * 0.6f)},
                    {int(s.x + c), int(s.y + sn)},
                    {int(s.x - c), int(s.y - sn)}};
                SDL_SetRenderDrawColor(m_ren, 235, 245, 255, alpha);
                SDL_RenderDrawLines(m_ren, pts, 4);
            }
        }
        // 4. Render Witch Board Whirl Transition
        if (m_whirl_active)
        {
            const float t = std::clamp(float(now - m_whirl_start_ms) / float(m_whirl_dur_ms), 0.0f, 1.0f);
            const float env = std::sin(t * k_pi);
            const Uint8 alpha = Uint8(std::lround(env * 160.0f));
            SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(m_ren, 255, 215, 90, alpha);
            const int cx = m_screen_w / 2;
            const int cy = m_screen_h / 2;
            const float max_r = float(std::max(m_screen_w, m_screen_h)) * 0.65f;
            for (int ring = 1; ring <= 6; ++ring)
            {
                const float r = max_r * (float(ring) / 6.0f) * (1.0f - t * 0.5f);
                constexpr int k_segs = 36;
                SDL_Point poly[k_segs + 1];
                for (int i = 0; i <= k_segs; ++i)
                {
                    const float a = (float(i) / float(k_segs)) * 2.0f * k_pi + t * 8.0f + float(ring);
                    poly[i].x = cx + int(std::cos(a) * r);
                    poly[i].y = cy + int(std::sin(a) * r);
                }
                SDL_RenderDrawLines(m_ren, poly, k_segs + 1);
            }
        }
        // 5. Render Screen Flash (Impact / Lightning / Red Truth)
        if (m_flash_active)
        {
            const float t = std::clamp(float(now - m_flash_start_ms) / float(m_flash_dur_ms), 0.0f, 1.0f);
            const Uint8 alpha = Uint8(std::lround((1.0f - t) * float(m_flash_color.a)));
            SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(m_ren, m_flash_color.r, m_flash_color.g, m_flash_color.b, alpha);
            const SDL_Rect full{0, 0, m_screen_w, m_screen_h};
            SDL_RenderFillRect(m_ren, &full);
        }
    }
} // namespace umi::graphics
