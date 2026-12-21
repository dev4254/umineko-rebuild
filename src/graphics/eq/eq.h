// file:   eq.h
// Author: dev4254 (github)
// Copyright (c) 2026 dev4254
// Low-level Screen Camera Shake, Color Overlays & Generic Particle Emitter

#pragma once

#include <SDL2/SDL.h>
#include <cstdint>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

namespace umi::graphics
{
    class eq_engine
    {
    public:
        eq_engine() = default;
        ~eq_engine();

        eq_engine(const eq_engine &) = delete;
        eq_engine &operator=(const eq_engine &) = delete;

        bool init(SDL_Renderer *renderer, int screen_w = 1920, int screen_h = 1080);
        void shutdown();
        void set_screen_size(int w, int h);

        // --- Camera Shake (quakex / quakey) ---
        void trigger_shake(int amp_x, int amp_y, int duration_ms, int cycle_ms = 50, bool decay = true);
        void stop_shake();
        void set_shake_intensity(float multiplier);
        bool is_shaking() const { return m_shake.active; }
        SDL_Point get_camera_offset() const { return m_camera_offset; }

        // --- Screen Overlays (monocro / truth flash) ---
        void set_monochrome(bool enabled, uint8_t r = 255, uint8_t g = 255, uint8_t b = 255);
        void trigger_flash(uint8_t r, uint8_t g, uint8_t b, int duration_ms = 200);

        // --- Generic Slot Particle Emitter (driven by set_slot from script) ---
        void set_particle_base(const std::string &slot, const std::string &tex_path);
        void set_particle_blend(const std::string &slot, const std::string &mode);
        void set_particle_amount(const std::string &slot, int count);
        void set_particle_speed(const std::string &slot, int speed);
        void set_particle_wind(const std::string &slot, int wind);
        void set_particle_style(const std::string &slot, int style);
        void set_particle_pause(const std::string &slot, bool paused);
        void cover_particles(const std::string &slot);
        void set_particle_z_order(const std::string &slot, const std::string &ref_slot);
        void clear_particles(const std::string &slot);
        void clear_all_particles();
        bool has_active_particles() const;

        void update();

        // Render particle layers matching z_order == before_slot (called per slot during stage render)
        void render_particles_at(int before_slot);

        // Render foreground particles (z_order >= 8) and screen overlays (monocro / flash)
        void render_front_fx();

    private:
        struct shake_state
        {
            bool active = false;
            float amp_x = 0.0f;
            float amp_y = 0.0f;
            int cycle_ms = 50;
            bool decay = true;
            uint64_t start_ms = 0;
            uint32_t duration_ms = 0;
        };

        struct particle
        {
            float x = 0.0f;
            float y = 0.0f;
            float speed = 900.0f;
            float phase = 0.0f;
            float sway_amp = 0.0f;
            float width = 4.0f;
            float length = 64.0f;
            uint8_t alpha = 150;
        };

        struct particle_emitter
        {
            bool active = false;
            bool paused = false;
            int z_order = 11;
            int amount = 0;
            int style = 0; // 0 = rain, 1 = heavy rain, 2 = floating orbs/butterflies
            float base_speed = 900.0f;
            float wind_x = 0.0f;
            float angle_rad = 0.0f;
            SDL_BlendMode blend_mode = SDL_BLENDMODE_ADD;
            SDL_Texture *tex = nullptr;
            int tex_w = 0;
            int tex_h = 0;
            std::vector<particle> items;
        };

        SDL_Texture *load_or_get_particle_tex(const std::string &path, int &out_w, int &out_h);
        void respawn_emitter(particle_emitter &em, bool spread_full_screen);
        void render_emitter(const particle_emitter &em);

        SDL_Renderer *m_ren = nullptr;
        int m_screen_w = 1920;
        int m_screen_h = 1080;
        uint64_t m_last_update_ms = 0;

        shake_state m_shake;
        float m_shake_intensity = 1.0f;
        SDL_Point m_camera_offset{0, 0};

        bool m_monocro_enabled = false;
        SDL_Color m_monocro_color{255, 255, 255, 255};

        bool m_flash_active = false;
        SDL_Color m_flash_color{255, 255, 255, 255};
        uint64_t m_flash_start_ms = 0;
        uint32_t m_flash_dur_ms = 0;

        std::unordered_map<std::string, particle_emitter> m_emitters;
        std::unordered_map<std::string, int> m_z_overrides;
        std::unordered_map<std::string, SDL_Texture *> m_tex_cache;

        std::mt19937 m_rng{std::random_device{}()};
    };

} // namespace umi::graphics
