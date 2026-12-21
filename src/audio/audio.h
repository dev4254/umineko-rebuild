#pragma once

#include <SDL2/SDL.h>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include "core/cleaner/cleaner.h"

namespace umi::audio
{

    class audio_engine
    {
    public:
        audio_engine() = default;
        ~audio_engine();

        audio_engine(const audio_engine &) = delete;
        audio_engine &operator=(const audio_engine &) = delete;

        // Initialize SDL2 audio device and set fallback base assets directory
        bool init(const std::string &assets_base_dir = "D:/umineko/game/assets/");
        void shutdown();

        // Set explicit full directories from config.ini (e.g. path_to_bgm, path_to_se, path_to_voice)
        void set_category_dirs(
            const std::string &bgm_full_dir,
            const std::string &se_full_dir,
            const std::string &voice_full_dir);

        // Configure relative subdirectories if using single assets_base_dir
        void set_subdirs(const std::string &bgm_dir, const std::string &se_dir, const std::string &voice_dir);
        void set_extension(const std::string &ext) { m_ext = ext; }

        // --- Background Music (bgmplay / vol_bgm) ---
        void play_bgm(int track_id, int volume = 100, int loop = 0);
        void play_bgm_file(int track_id, const std::string &full_path, int volume = 100, int loop = 0);
        void fade_bgm(int target_volume, int duration_ms = 1000);
        void finish_fade();
        void stop_bgm();
        void set_all_volumes(float bgm_vol, float se_vol, float voice_vol);

        // --- Sound Effects (seplay / sestop) ---
        void play_se(int channel, int sound_id, int volume = 100, bool loop = false);
        void play_se_file(int channel, const std::string &full_path, int volume = 100, bool loop = false);
        void stop_se(int channel);
        void stop_all_se();

        // --- Music Effects / Ambient Loops (meplay / mestop / vol_me) ---
        void play_me(int channel, int sound_id, int volume = 100, bool loop = true);
        void fade_me(int channel, int target_volume, int duration_ms = 500);
        void stop_me(int channel);
        void stop_all_me();

        // --- Character Voice ([lv 0*"10"*"10100078"]) ---
        void play_voice(const std::string &char_id, const std::string &file_id, int volume = 100);
        void stop_voice();
        bool is_voice_playing() const { return m_voice_slot.active.load(std::memory_order_acquire); }

        // --- Master Volume Multipliers (0.0f .. 1.0f) ---
        void set_master_volume(float vol);
        void set_bgm_volume(float vol);
        void set_se_volume(float vol);
        void set_me_volume(float vol);
        void set_voice_volume(float vol);

        // Frees cached PCM buffers (stops active playback first for safety)
        void clear_cache();

        // Must be called once per frame in the main loop to process smooth volume fades
        void update();

        umi::core::texture_gc m_gc{48 * 1024 * 1024, 25000}; // 48
        uint64_t m_last_gc_ms = 0;

    private:
        struct sound_buffer
        {
            std::vector<int16_t> samples; // 44100 Hz, Stereo, S16LSB
        };

        struct playback_slot
        {
            std::atomic<bool> active{false};
            bool loop = false;
            const sound_buffer *buffer = nullptr;
            size_t cursor = 0;
            float volume = 1.0f;

            // Per-slot fade state (used by ME channels)
            bool fading = false;
            uint64_t fade_start_ms = 0;
            uint32_t fade_dur_ms = 0;
            float fade_from = 1.0f;
            float fade_to = 1.0f;
        };

        static void SDLCALL audio_callback(void *userdata, Uint8 *stream, int len);
        void mix_audio(int16_t *out_samples, int sample_count);

        const sound_buffer *load_or_get_sound(const std::string &full_path);
        std::string resolve_in_dir(const std::string &dir, const std::string &name) const;
        std::string get_bgm_dir() const;
        std::string get_se_dir() const;
        std::string get_voice_dir() const;
        static std::string normalize_dir(std::string dir);

        std::string m_active_voice_key;

        SDL_AudioDeviceID m_dev = 0;
        SDL_AudioSpec m_spec{};

        std::string m_base_dir = "D:/umineko/game/assets/";
        std::string m_bgm_dir = "bgm/";
        std::string m_se_dir = "se/";
        std::string m_voice_dir = "voice/";

        // Explicit full paths (override m_base_dir + subdir when set)
        std::string m_bgm_full_dir;
        std::string m_se_full_dir;
        std::string m_voice_full_dir;
        std::string m_ext = ".flac";

        // Decoded PCM cache
        std::unordered_map<std::string, std::unique_ptr<sound_buffer>> m_cache;

        // Playback slots
        playback_slot m_bgm_slot;
        int m_current_bgm_id = -1;
        std::vector<playback_slot> m_se_slots;
        std::vector<playback_slot> m_me_slots;
        playback_slot m_voice_slot;

        // BGM fade state
        bool m_bgm_fading = false;
        uint64_t m_fade_start_ms = 0;
        uint32_t m_fade_dur_ms = 0;
        float m_fade_from_vol = 1.0f;
        float m_fade_to_vol = 1.0f;

        // Global volume multipliers
        float m_master_vol = 1.0f;
        float m_bgm_mul = 0.85f;
        float m_se_mul = 1.0f;
        float m_me_mul = 1.0f;
        float m_voice_mul = 1.0f;
    };

} // namespace umi::audio
