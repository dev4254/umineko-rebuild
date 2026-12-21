#include "audio/audio.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#endif

#define DR_MP3_IMPLEMENTATION
#include "stb/dr_mp3.h"

#define DR_FLAC_IMPLEMENTATION
#include "stb/dr_flac.h"

#define STB_VORBIS_NO_PUSHDATA_API
#include "stb/stb_vorbis.c"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace fs = std::filesystem;

namespace umi::audio
{

    namespace
    {
        constexpr int k_out_freq = 44100;
        constexpr Uint8 k_out_channels = 2;
        constexpr SDL_AudioFormat k_out_format = AUDIO_S16LSB;
        constexpr size_t k_max_se_channels = 16;
        constexpr size_t k_max_me_channels = 8;

        float clamp01(float v)
        {
            return std::clamp(v, 0.0f, 1.0f);
        }

        bool ends_with_icase(const std::string &str, const std::string &suffix)
        {
            if (str.size() < suffix.size())
                return false;
            const size_t offset = str.size() - suffix.size();
            for (size_t i = 0; i < suffix.size(); ++i)
            {
                const char a = char(std::tolower((unsigned char)str[offset + i]));
                const char b = char(std::tolower((unsigned char)suffix[i]));
                if (a != b)
                    return false;
            }
            return true;
        }
    } // namespace

    audio_engine::~audio_engine()
    {
        shutdown();
    }

    std::string audio_engine::normalize_dir(std::string dir)
    {
        std::replace(dir.begin(), dir.end(), '\\', '/');
        if (!dir.empty() && dir.back() != '/')
            dir.push_back('/');
        return dir;
    }

    bool audio_engine::init(const std::string &assets_base_dir)
    {
        shutdown();

        if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0)
        {
            if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
            {
                SDL_Log("audio_engine: SDL_InitSubSystem(AUDIO) failed: %s", SDL_GetError());
                return false;
            }
        }

        m_base_dir = normalize_dir(assets_base_dir);
        m_se_slots = std::vector<playback_slot>(k_max_se_channels);
        m_me_slots = std::vector<playback_slot>(k_max_me_channels);

        SDL_AudioSpec desired{};
        desired.freq = k_out_freq;
        desired.format = k_out_format;
        desired.channels = k_out_channels;
        desired.samples = 2048;
        desired.callback = &audio_engine::audio_callback;
        desired.userdata = this;

        m_dev = SDL_OpenAudioDevice(nullptr, 0, &desired, &m_spec, 0);
        if (m_dev == 0)
        {
            SDL_Log("audio_engine: SDL_OpenAudioDevice failed: %s", SDL_GetError());
            return false;
        }

        SDL_PauseAudioDevice(m_dev, 0);
        return true;
    }

    void audio_engine::shutdown()
    {
        if (m_dev != 0)
        {
            SDL_LockAudioDevice(m_dev);
            m_bgm_slot.active.store(false, std::memory_order_release);
            m_bgm_slot.buffer = nullptr;
            m_voice_slot.active.store(false, std::memory_order_release);
            m_voice_slot.buffer = nullptr;
            m_se_slots.clear();
            m_me_slots.clear();
            m_active_voice_key.clear();
            SDL_UnlockAudioDevice(m_dev);

            SDL_CloseAudioDevice(m_dev);
            m_dev = 0;
        }

        m_cache.clear();
        m_gc.clear();
        m_current_bgm_id = -1;
        m_bgm_fading = false;
    }

    void audio_engine::clear_cache()
    {
        stop_bgm();
        stop_all_se();
        stop_all_me();
        stop_voice();
        m_gc.clear();
        m_cache.clear();
        m_active_voice_key.clear();
    }

    void audio_engine::set_category_dirs(
        const std::string &bgm_full_dir,
        const std::string &se_full_dir,
        const std::string &voice_full_dir)
    {
        if (!bgm_full_dir.empty())
            m_bgm_full_dir = normalize_dir(bgm_full_dir);
        if (!se_full_dir.empty())
            m_se_full_dir = normalize_dir(se_full_dir);
        if (!voice_full_dir.empty())
            m_voice_full_dir = normalize_dir(voice_full_dir);
    }

    void audio_engine::set_subdirs(const std::string &bgm_dir, const std::string &se_dir, const std::string &voice_dir)
    {
        m_bgm_dir = normalize_dir(bgm_dir);
        m_se_dir = normalize_dir(se_dir);
        m_voice_dir = normalize_dir(voice_dir);
    }

    std::string audio_engine::get_bgm_dir() const
    {
        return !m_bgm_full_dir.empty() ? m_bgm_full_dir : (m_base_dir + m_bgm_dir);
    }

    std::string audio_engine::get_se_dir() const
    {
        return !m_se_full_dir.empty() ? m_se_full_dir : (m_base_dir + m_se_dir);
    }

    std::string audio_engine::get_voice_dir() const
    {
        return !m_voice_full_dir.empty() ? m_voice_full_dir : (m_base_dir + m_voice_dir);
    }

    std::string audio_engine::resolve_in_dir(const std::string &dir, const std::string &name) const
    {
        const fs::path dir_path(dir);
        if (!fs::exists(dir_path) || !fs::is_directory(dir_path))
        {
            std::cerr << "[AUDIO WARN] Directory does not exist: " << dir << "\n";
            return dir + name + m_ext;
        }

        if (name.find('.') != std::string::npos)
        {
            fs::path p = dir_path / name;
            if (!fs::exists(p))
                std::cerr << "[AUDIO WARN] File not found: " << p.string() << "\n";
            return p.string();
        }

        // 1. Check exact filename with supported audio extensions
        for (const char *ext : {".flac", ".ogg", ".mp3", ".wav"})
        {
            fs::path exact = dir_path / (name + ext);
            if (fs::exists(exact))
                return exact.string();
        }

        // 2. Match numeric ID in filename (handles "071.flac", "bgm_125.ogg", "125_song.flac", etc.)
        bool name_is_number = !name.empty();
        for (unsigned char ch : name)
        {
            if (!std::isdigit(ch))
            {
                name_is_number = false;
                break;
            }
        }

        if (name_is_number)
        {
            const int target_num = std::atoi(name.c_str());
            for (const auto &entry : fs::directory_iterator(dir_path))
            {
                if (!entry.is_regular_file())
                    continue;

                const std::string stem = entry.path().stem().string();
                size_t i = 0;
                while (i < stem.size())
                {
                    if (std::isdigit(static_cast<unsigned char>(stem[i])))
                    {
                        size_t j = i;
                        while (j < stem.size() && std::isdigit(static_cast<unsigned char>(stem[j])))
                            ++j;
                        const int file_num = std::atoi(stem.substr(i, j - i).c_str());
                        if (file_num == target_num)
                            return entry.path().string();
                        i = j;
                    }
                    else
                    {
                        ++i;
                    }
                }
            }
        }

        const std::string fallback = (dir_path / (name + m_ext)).string();
        std::cerr << "[AUDIO WARN] File not found for '" << name << "' in '" << dir << "'\n";
        return fallback;
    }

    const audio_engine::sound_buffer *audio_engine::load_or_get_sound(const std::string &full_path)
    {
        if (full_path.empty())
            return nullptr;

        auto it = m_cache.find(full_path);
        if (it != m_cache.end())
        {
            m_gc.touch(full_path, it->second->samples.size() * sizeof(int16_t), SDL_GetTicks64());
            return it->second.get();
        }

        SDL_AudioSpec src_spec{};
        std::vector<Uint8> raw_bytes;

        if (ends_with_icase(full_path, ".flac"))
        {
            unsigned int channels = 0;
            unsigned int sample_rate = 0;
            drflac_uint64 total_frames = 0;
            drflac_int16 *pcm = drflac_open_file_and_read_pcm_frames_s16(
                full_path.c_str(), &channels, &sample_rate, &total_frames, nullptr);
            if (!pcm)
            {
                SDL_Log("audio_engine: cannot load flac '%s'", full_path.c_str());
                return nullptr;
            }

            src_spec.freq = int(sample_rate);
            src_spec.channels = Uint8(channels);
            src_spec.format = AUDIO_S16LSB;

            const size_t byte_len = size_t(total_frames) * channels * sizeof(int16_t);
            raw_bytes.resize(byte_len);
            std::memcpy(raw_bytes.data(), pcm, byte_len);
            drflac_free(pcm, nullptr);
        }
        else if (ends_with_icase(full_path, ".mp3"))
        {
            drmp3_config cfg{};
            drmp3_uint64 total_frames = 0;
            drmp3_int16 *pcm = drmp3_open_file_and_read_pcm_frames_s16(
                full_path.c_str(), &cfg, &total_frames, nullptr);
            if (!pcm)
            {
                SDL_Log("audio_engine: cannot load mp3 '%s'", full_path.c_str());
                return nullptr;
            }

            src_spec.freq = int(cfg.sampleRate);
            src_spec.channels = Uint8(cfg.channels);
            src_spec.format = AUDIO_S16LSB;

            const size_t byte_len = size_t(total_frames) * cfg.channels * sizeof(int16_t);
            raw_bytes.resize(byte_len);
            std::memcpy(raw_bytes.data(), pcm, byte_len);
            drmp3_free(pcm, nullptr);
        }
        else if (ends_with_icase(full_path, ".ogg"))
        {
            int channels = 0;
            int sample_rate = 0;
            short *pcm = nullptr;
            int total_frames = stb_vorbis_decode_filename(full_path.c_str(), &channels, &sample_rate, &pcm);
            if (total_frames <= 0 || !pcm)
            {
                SDL_Log("audio_engine: cannot load ogg '%s'", full_path.c_str());
                return nullptr;
            }
            src_spec.freq = sample_rate;
            src_spec.channels = Uint8(channels);
            src_spec.format = AUDIO_S16LSB;
            const size_t byte_len = size_t(total_frames) * size_t(channels) * sizeof(int16_t);
            raw_bytes.resize(byte_len);
            std::memcpy(raw_bytes.data(), pcm, byte_len);
            std::free(pcm);
        }
        else
        {
            Uint8 *wav_buf = nullptr;
            Uint32 wav_len = 0;
            if (!SDL_LoadWAV(full_path.c_str(), &src_spec, &wav_buf, &wav_len))
            {
                SDL_Log("audio_engine: cannot load wav '%s': %s", full_path.c_str(), SDL_GetError());
                return nullptr;
            }
            raw_bytes.assign(wav_buf, wav_buf + wav_len);
            SDL_FreeWAV(wav_buf);
        }
        SDL_AudioCVT cvt{};
        if (SDL_BuildAudioCVT(&cvt, src_spec.format, src_spec.channels, src_spec.freq,
                              k_out_format, k_out_channels, k_out_freq) < 0)
        {
            return nullptr;
        }
        auto sb = std::make_unique<sound_buffer>();
        if (cvt.needed)
        {
            cvt.len = int(raw_bytes.size());
            std::vector<Uint8> temp(size_t(cvt.len) * size_t(cvt.len_mult));
            std::memcpy(temp.data(), raw_bytes.data(), raw_bytes.size());
            cvt.buf = temp.data();
            if (SDL_ConvertAudio(&cvt) != 0)
                return nullptr;
            const size_t sample_count = size_t(cvt.len_cvt) / sizeof(int16_t);
            sb->samples.resize(sample_count);
            std::memcpy(sb->samples.data(), cvt.buf, size_t(cvt.len_cvt));
        }
        else
        {
            const size_t sample_count = raw_bytes.size() / sizeof(int16_t);
            sb->samples.resize(sample_count);
            std::memcpy(sb->samples.data(), raw_bytes.data(), raw_bytes.size());
        }
        const sound_buffer *ptr = sb.get();
        const size_t bytes = sb->samples.size() * sizeof(int16_t);
        m_cache.emplace(full_path, std::move(sb));
        m_gc.touch(full_path, bytes, SDL_GetTicks64());
        return ptr;

    }
    // --- BGM ------------------------------------------------------------------
    void audio_engine::play_bgm(int track_id, int volume, int loop)
    {
        if (m_dev == 0)
            return;
        const std::string path = resolve_in_dir(get_bgm_dir(), std::to_string(track_id));
        play_bgm_file(track_id, path, volume, loop);
    }
    void audio_engine::play_bgm_file(int track_id, const std::string &full_path, int volume, int loop)
    {
        if (m_dev == 0 || full_path.empty())
            return;
        const sound_buffer *buf = load_or_get_sound(full_path);
        if (!buf || buf->samples.empty())
            return;
        const float vol = clamp01(float(volume) / 100.0f);
        SDL_LockAudioDevice(m_dev);
        if (m_bgm_slot.active.load(std::memory_order_relaxed) &&
            m_current_bgm_id == track_id &&
            m_bgm_slot.buffer == buf)
        {
            m_bgm_slot.volume = vol;
        }
        else
        {
            m_bgm_slot.loop = (loop == 0);
            m_bgm_slot.buffer = buf;
            m_bgm_slot.cursor = 0;
            m_bgm_slot.volume = vol;
            m_bgm_slot.active.store(true, std::memory_order_release);
            m_current_bgm_id = track_id;
        }
        m_bgm_fading = false;
        SDL_UnlockAudioDevice(m_dev);
    }
    void audio_engine::fade_bgm(int target_volume, int duration_ms)
    {
        if (m_dev == 0)
            return;
        const float target = clamp01(float(target_volume) / 100.0f);
        SDL_LockAudioDevice(m_dev);
        if (!m_bgm_slot.active.load(std::memory_order_relaxed))
        {
            m_bgm_fading = false;
            SDL_UnlockAudioDevice(m_dev);
            return;
        }
        if (duration_ms <= 0)
        {
            m_bgm_slot.volume = target;
            m_bgm_fading = false;
            SDL_UnlockAudioDevice(m_dev);
            return;
        }
        m_fade_from_vol = m_bgm_slot.volume;
        m_fade_to_vol = target;
        m_fade_start_ms = SDL_GetTicks64();
        m_fade_dur_ms = uint32_t(duration_ms);
        m_bgm_fading = true;
        SDL_UnlockAudioDevice(m_dev);
    }
    void audio_engine::finish_fade()
    {
        if (m_dev == 0 || !m_bgm_fading)
            return;
        SDL_LockAudioDevice(m_dev);
        m_bgm_slot.volume = m_fade_to_vol;
        m_bgm_fading = false;
        SDL_UnlockAudioDevice(m_dev);
    }
    void audio_engine::stop_bgm()
    {
        if (m_dev == 0)
            return;
        SDL_LockAudioDevice(m_dev);
        m_bgm_slot.active.store(false, std::memory_order_release);
        m_bgm_slot.buffer = nullptr;
        m_current_bgm_id = -1;
        m_bgm_fading = false;
        SDL_UnlockAudioDevice(m_dev);
    }
    // --- SE -------------------------------------------------------------------
    void audio_engine::play_se(int channel, int sound_id, int volume, bool loop)
    {
        if (m_dev == 0 || m_se_slots.empty())
            return;
        const std::string path = resolve_in_dir(get_se_dir(), std::to_string(sound_id));
        play_se_file(channel, path, volume, loop);
    }
    void audio_engine::play_se_file(int channel, const std::string &full_path, int volume, bool loop)
    {
        if (m_dev == 0 || m_se_slots.empty() || full_path.empty())
            return;
        const size_t ch = (channel >= 0) ? (size_t(channel) % m_se_slots.size()) : 0;
        const sound_buffer *buf = load_or_get_sound(full_path);
        if (!buf || buf->samples.empty())
            return;
        const float vol = clamp01(float(volume) / 100.0f);
        SDL_LockAudioDevice(m_dev);
        m_se_slots[ch].loop = loop;
        m_se_slots[ch].buffer = buf;
        m_se_slots[ch].cursor = 0;
        m_se_slots[ch].volume = vol;
        m_se_slots[ch].fading = false;
        m_se_slots[ch].active.store(true, std::memory_order_release);
        SDL_UnlockAudioDevice(m_dev);
    }
    void audio_engine::stop_se(int channel)
    {
        if (m_dev == 0 || m_se_slots.empty())
            return;
        const size_t ch = (channel >= 0) ? (size_t(channel) % m_se_slots.size()) : 0;
        SDL_LockAudioDevice(m_dev);
        m_se_slots[ch].active.store(false, std::memory_order_release);
        m_se_slots[ch].buffer = nullptr;
        SDL_UnlockAudioDevice(m_dev);
    }
    void audio_engine::stop_all_se()
    {
        if (m_dev == 0)
            return;
        SDL_LockAudioDevice(m_dev);
        for (auto &slot : m_se_slots)
        {
            slot.active.store(false, std::memory_order_release);
            slot.buffer = nullptr;
        }
        SDL_UnlockAudioDevice(m_dev);
    }
    // --- ME (Ambient Loops) ---------------------------------------------------
    void audio_engine::play_me(int channel, int sound_id, int volume, bool loop)
    {
        if (m_dev == 0 || m_me_slots.empty())
            return;
        const size_t ch = (channel >= 0) ? (size_t(channel) % m_me_slots.size()) : 0;
        const std::string path = resolve_in_dir(get_se_dir(), std::to_string(sound_id));
        const sound_buffer *buf = load_or_get_sound(path);
        if (!buf || buf->samples.empty())
            return;
        const float vol = clamp01(float(volume) / 100.0f);
        SDL_LockAudioDevice(m_dev);
        m_me_slots[ch].loop = loop;
        m_me_slots[ch].buffer = buf;
        m_me_slots[ch].cursor = 0;
        m_me_slots[ch].volume = vol;
        m_me_slots[ch].fading = false;
        m_me_slots[ch].active.store(true, std::memory_order_release);
        SDL_UnlockAudioDevice(m_dev);
    }
    void audio_engine::fade_me(int channel, int target_volume, int duration_ms)
    {
        if (m_dev == 0 || m_me_slots.empty())
            return;
        const size_t ch = (channel >= 0) ? (size_t(channel) % m_me_slots.size()) : 0;
        const float target = clamp01(float(target_volume) / 100.0f);
        SDL_LockAudioDevice(m_dev);
        auto &slot = m_me_slots[ch];
        if (!slot.active.load(std::memory_order_relaxed))
        {
            slot.fading = false;
            SDL_UnlockAudioDevice(m_dev);
            return;
        }
        if (duration_ms <= 0)
        {
            slot.volume = target;
            slot.fading = false;
            SDL_UnlockAudioDevice(m_dev);
            return;
        }
        slot.fade_from = slot.volume;
        slot.fade_to = target;
        slot.fade_start_ms = SDL_GetTicks64();
        slot.fade_dur_ms = uint32_t(duration_ms);
        slot.fading = true;
        SDL_UnlockAudioDevice(m_dev);
    }
    void audio_engine::stop_me(int channel)
    {
        if (m_dev == 0 || m_me_slots.empty())
            return;
        if (channel < 0)
        {
            stop_all_me();
            return;
        }
        const size_t ch = size_t(channel) % m_me_slots.size();
        SDL_LockAudioDevice(m_dev);
        m_me_slots[ch].active.store(false, std::memory_order_release);
        m_me_slots[ch].buffer = nullptr;
        m_me_slots[ch].fading = false;
        SDL_UnlockAudioDevice(m_dev);
    }
    void audio_engine::stop_all_me()
    {
        if (m_dev == 0)
            return;
        SDL_LockAudioDevice(m_dev);
        for (auto &slot : m_me_slots)
        {
            slot.active.store(false, std::memory_order_release);
            slot.buffer = nullptr;
            slot.fading = false;
        }
        SDL_UnlockAudioDevice(m_dev);
    }
    // -------------------------------------------- Voice ----------------------------------------------------------------
    void audio_engine::play_voice(const std::string &char_id, const std::string &file_id, int volume)
    {
        if (m_dev == 0 || file_id.empty())
            return;

        // we immediately stop and unload the previous volume from the RAM
        stop_voice();

        const std::string voice_root = get_voice_dir();
        std::string resolved_path;

        if (!char_id.empty())
        {
            std::vector<std::string> cid_variants = {char_id};
            if (char_id.size() == 1 && std::isdigit((unsigned char)char_id[0]))
                cid_variants.push_back("0" + char_id);
            for (const char *pack : {"v1/", "v2/", "v3/", "v4/"})
            {
                for (const std::string &cid : cid_variants)
                {
                    const fs::path sub = fs::path(voice_root) / pack / cid;
                    if (!fs::exists(sub))
                        continue;
                    for (const char *ext : {".flac", ".ogg", ".mp3", ".wav"})
                    {
                        fs::path candidate = sub / (file_id + ext);
                        if (fs::exists(candidate))
                        {
                            resolved_path = candidate.string();
                            break;
                        }
                    }
                    if (!resolved_path.empty())
                        break;
                }
                if (!resolved_path.empty())
                    break;
            }
        }
        if (resolved_path.empty() && !char_id.empty())
        {
            const fs::path sub = fs::path(voice_root) / char_id;
            if (fs::exists(sub))
                resolved_path = resolve_in_dir(sub.string() + "/", file_id);
        }
        if (resolved_path.empty())
            resolved_path = resolve_in_dir(voice_root, file_id);

        const sound_buffer *buf = load_or_get_sound(resolved_path);
        if (!buf || buf->samples.empty())
            return;

        m_active_voice_key = resolved_path;

        const float vol = clamp01(float(volume) / 100.0f);
        SDL_LockAudioDevice(m_dev);
        m_voice_slot.loop = false;
        m_voice_slot.buffer = buf;
        m_voice_slot.cursor = 0;
        m_voice_slot.volume = vol;
        m_voice_slot.active.store(true, std::memory_order_release);
        SDL_UnlockAudioDevice(m_dev);
    }

    void audio_engine::stop_voice()
    {
        if (m_dev == 0)
            return;

        SDL_LockAudioDevice(m_dev);
        m_voice_slot.active.store(false, std::memory_order_release);
        m_voice_slot.buffer = nullptr;
        SDL_UnlockAudioDevice(m_dev);

        if (!m_active_voice_key.empty())
        {
            m_cache.erase(m_active_voice_key);
            m_gc.remove(m_active_voice_key);
            m_active_voice_key.clear();
        }
    }

    // --- Volume & Update ------------------------------------------------------
    void audio_engine::set_master_volume(float vol) { m_master_vol = clamp01(vol); }
    void audio_engine::set_bgm_volume(float vol) { m_bgm_mul = clamp01(vol); }
    void audio_engine::set_se_volume(float vol) { m_se_mul = clamp01(vol); }
    void audio_engine::set_me_volume(float vol) { m_me_mul = clamp01(vol); }
    void audio_engine::set_voice_volume(float vol) { m_voice_mul = clamp01(vol); }
    void audio_engine::update()
    {
        if (m_dev == 0)
            return;
        if (!m_active_voice_key.empty() && !m_voice_slot.active.load(std::memory_order_acquire))
        {
            stop_voice();
        }

        const uint64_t now = SDL_GetTicks64();
        SDL_LockAudioDevice(m_dev);
        if (m_bgm_fading)
        {
            const uint64_t elapsed = (now >= m_fade_start_ms) ? (now - m_fade_start_ms) : 0;
            if (elapsed >= m_fade_dur_ms)
            {
                m_bgm_slot.volume = m_fade_to_vol;
                m_bgm_fading = false;
            }
            else
            {
                const float t = float(elapsed) / float(m_fade_dur_ms);
                m_bgm_slot.volume = m_fade_from_vol + (m_fade_to_vol - m_fade_from_vol) * t;
            }
        }
        for (auto &slot : m_me_slots)
        {
            if (slot.fading)
            {
                const uint64_t elapsed = (now >= slot.fade_start_ms) ? (now - slot.fade_start_ms) : 0;
                if (elapsed >= slot.fade_dur_ms)
                {
                    slot.volume = slot.fade_to;
                    slot.fading = false;
                    if (slot.fade_to <= 0.0001f)
                    {
                        slot.active.store(false, std::memory_order_release);
                        slot.buffer = nullptr;
                    }
                }
                else
                {
                    const float t = float(elapsed) / float(slot.fade_dur_ms);
                    slot.volume = slot.fade_from + (slot.fade_to - slot.fade_from) * t;
                }
            }
        }
        SDL_UnlockAudioDevice(m_dev);

        if (now - m_last_gc_ms >= 1000)
        {
            m_last_gc_ms = now;
            m_gc.collect(
                now,
                [this](const std::string &path) -> bool
                {
                    auto cit = m_cache.find(path);
                    if (cit == m_cache.end())
                        return false;
                    const sound_buffer *target = cit->second.get();

                    SDL_LockAudioDevice(m_dev);
                    bool busy = false;
                    if (m_bgm_slot.active.load(std::memory_order_relaxed) && m_bgm_slot.buffer == target)
                        busy = true;
                    if (!busy && m_voice_slot.active.load(std::memory_order_relaxed) && m_voice_slot.buffer == target)
                        busy = true;
                    if (!busy)
                    {
                        for (const auto &s : m_se_slots)
                            if (s.active.load(std::memory_order_relaxed) && s.buffer == target)
                            {
                                busy = true;
                                break;
                            }
                    }
                    if (!busy)
                    {
                        for (const auto &m : m_me_slots)
                            if (m.active.load(std::memory_order_relaxed) && m.buffer == target)
                            {
                                busy = true;
                                break;
                            }
                    }
                    SDL_UnlockAudioDevice(m_dev);
                    return busy;
                },
                [this](const std::string &path)
                {
                    m_cache.erase(path);
                });
        }

    }
    // --- SDL Audio Callback Mixer ---------------------------------------------
    void SDLCALL audio_engine::audio_callback(void *userdata, Uint8 *stream, int len)
    {
        std::memset(stream, 0, size_t(len));
        auto *self = reinterpret_cast<audio_engine *>(userdata);
        if (!self)
            return;
        const int sample_count = len / int(sizeof(int16_t));
        self->mix_audio(reinterpret_cast<int16_t *>(stream), sample_count);
    }
    void audio_engine::mix_audio(int16_t *out_samples, int sample_count)
    {
        auto mix_slot = [&](playback_slot &slot, float category_mul)
        {
            if (!slot.active.load(std::memory_order_acquire) || !slot.buffer || slot.buffer->samples.empty())
                return;
            const float gain = slot.volume * category_mul * m_master_vol;
            const auto &src = slot.buffer->samples;
            const size_t total = src.size();
            for (int i = 0; i < sample_count; ++i)
            {
                if (slot.cursor >= total)
                {
                    if (slot.loop)
                    {
                        slot.cursor = 0;
                    }
                    else
                    {
                        slot.active.store(false, std::memory_order_release);
                        break;
                    }
                }
                const int current_out = int(out_samples[i]);
                const float sample_val = float(src[slot.cursor++]) * gain;
                const int mixed = current_out + int(sample_val);
                out_samples[i] = int16_t(std::clamp(mixed, -32768, 32767));
            }
        };
        mix_slot(m_bgm_slot, m_bgm_mul);
        for (auto &se : m_se_slots)
            mix_slot(se, m_se_mul);
        for (auto &me : m_me_slots)
            mix_slot(me, m_me_mul);
        mix_slot(m_voice_slot, m_voice_mul);
    }

    void audio_engine::set_all_volumes(float bgm_vol, float se_vol, float voice_vol)
    {
        m_bgm_mul = clamp01(bgm_vol);
        m_se_mul = clamp01(se_vol);
        m_me_mul = clamp01(se_vol);
        m_voice_mul = clamp01(voice_vol);
    }
} // namespace umi::audio
