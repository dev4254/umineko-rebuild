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

        // Screen Shake (rumble / quake / agpt quakexamp & quakeyamp)
        void trigger_shake(int amp_x, int amp_y, int duration_ms, int cycle_ms = 50, bool decay = true);
        void stop_shake();
        void set_shake_intensity(float multiplier);
        bool is_shaking() const { return m_shake.active; }

        SDL_Point get_camera_offset() const { return m_camera_offset; }

        // Rain Particle System (rain_load / rain_params / rain_pause / z_order_override)
        void load_rain(const std::string &slot);
        void set_rain_params(const std::string &slot, int density, int speed, int angle_deg = 0);
        void set_rain_paused(const std::string &slot, bool paused);
        void set_rain_behind_bg(const std::string &slot, bool behind);
        void clear_rain(const std::string &slot);
        void clear_all_rain();

        // Screen Overlays & Special FX (monocro / show_glass / break_glass3 / show_whirl)
        void set_monochrome(bool enabled, uint8_t r = 255, uint8_t g = 255, uint8_t b = 255);
        void trigger_flash(uint8_t r, uint8_t g, uint8_t b, int duration_ms = 200);
        void trigger_screen_fx(const std::string &fx_name, int param = 0);
        void clear_screen_fx();

        void update();

        // Render rain slots placed behind the main room background (z_order_override s0_11, s0_1)
        void render_window_weather();

        // Render background-level weather (between BG and Sprites)
        void render_back_weather();

        // Render foreground weather, flashes, glass shards, and monochrome filter (after Sprites)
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

        struct rain_drop
        {
            float x = 0.0f;
            float y = 0.0f;
            float speed = 900.0f;
            float length = 24.0f;
            uint8_t alpha = 120;
        };

        struct rain_layer
        {
            bool active = true;
            bool paused = false;
            bool behind_bg = false;
            int density = 300;
            float base_speed = 900.0f;
            float angle_rad = 0.08f;
            std::vector<rain_drop> drops;
        };

        struct glass_shard
        {
            float x = 0.0f;
            float y = 0.0f;
            float vx = 0.0f;
            float vy = 0.0f;
            float size = 30.0f;
            float angle = 0.0f;
            float vangle = 0.0f;
        };

        void respawn_rain_layer(rain_layer &layer);
        void render_rain_layer(const rain_layer &layer);
        void spawn_glass_shards(bool shatter);

        SDL_Renderer *m_ren = nullptr;
        int m_screen_w = 1920;
        int m_screen_h = 1080;
        uint64_t m_last_update_ms = 0;

        shake_state m_shake;
        float m_shake_intensity = 1.0f;
        SDL_Point m_camera_offset{0, 0};

        std::unordered_map<std::string, rain_layer> m_rain_layers;

        bool m_monocro_enabled = false;
        SDL_Color m_monocro_color{255, 255, 255, 255};

        bool m_flash_active = false;
        SDL_Color m_flash_color{255, 255, 255, 255};
        uint64_t m_flash_start_ms = 0;
        uint32_t m_flash_dur_ms = 0;

        bool m_glass_cracked = false;
        bool m_glass_shattering = false;
        uint64_t m_fx_start_ms = 0;
        std::vector<glass_shard> m_shards;

        bool m_whirl_active = false;
        uint64_t m_whirl_start_ms = 0;
        uint32_t m_whirl_dur_ms = 900;

        std::mt19937 m_rng{std::random_device{}()};
    };

} // namespace umi::graphics
