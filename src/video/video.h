#pragma once

#include <SDL2/SDL.h>
#include <cstdint>
#include <string>
#include <vector>

struct AVFormatContext;
struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwsContext;
struct SwrContext;

namespace umi
{

    enum class skip_mode
    {
        none,
        enter_or_mouse
    };

    class video
    {
    public:
        video() = default;
        ~video();

        video(const video &) = delete;
        video &operator=(const video &) = delete;

        // movie_dir - folder of movies
        bool init(SDL_Renderer *renderer, const std::string &movie_dir, int screen_w = 1920, int screen_h = 1080);
        void shutdown();

        bool play(const std::string &filename_or_id, skip_mode mode = skip_mode::enter_or_mouse);

        void stop();
        void handle_event(const SDL_Event &e);

        void update();
        void render();

        bool is_playing() const { return m_playing; }
        void set_volume(float vol_0_to_1);

    private:
        std::string resolve_movie_path(const std::string &filename_or_id) const;
        bool decode_next_frame();

        SDL_Renderer *m_ren = nullptr;
        std::string m_movie_dir;
        int m_screen_w = 1920;
        int m_screen_h = 1080;

        bool m_playing = false;
        skip_mode m_skip_mode = skip_mode::enter_or_mouse;
        float m_volume = 0.35f;

        AVFormatContext *m_fmt_ctx = nullptr;
        AVCodecContext *m_vdec_ctx = nullptr;
        AVCodecContext *m_adec_ctx = nullptr;
        SwsContext *m_sws_ctx = nullptr;
        SwrContext *m_swr_ctx = nullptr;
        AVFrame *m_vframe = nullptr;
        AVFrame *m_aframe = nullptr;
        AVFrame *m_yuv_frame = nullptr;
        AVPacket *m_packet = nullptr;
        uint8_t *m_yuv_buffer = nullptr;
        std::vector<int16_t> m_audio_buf;

        int m_video_stream = -1;
        int m_audio_stream = -1;
        int m_video_w = 0;
        int m_video_h = 0;
        double m_time_base = 0.0;

        SDL_Texture *m_video_tex = nullptr;
        SDL_AudioDeviceID m_audio_dev = 0;

        uint64_t m_start_ms = 0;
        double m_current_pts = 0.0;
        bool m_has_frame = false;
        bool m_eof = false;
        bool m_video_finished = false;
    };

} // namespace umi
