#include "video/video.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace fs = std::filesystem;

namespace umi
{

    video::~video()
    {
        shutdown();
    }

    bool video::init(SDL_Renderer *renderer, const std::string &movie_dir, int screen_w, int screen_h)
    {
        shutdown();
        if (!renderer)
            return false;

        m_ren = renderer;
        m_screen_w = screen_w;
        m_screen_h = screen_h;

        m_movie_dir = movie_dir;
        std::replace(m_movie_dir.begin(), m_movie_dir.end(), '\\', '/');
        if (!m_movie_dir.empty() && m_movie_dir.back() != '/')
            m_movie_dir.push_back('/');

        return true;
    }

    void video::shutdown()
    {
        stop();
        m_ren = nullptr;
    }

    void video::set_blend_mode(SDL_BlendMode bm)
    {
        m_blend_mode = bm;
        if (m_video_tex)
            SDL_SetTextureBlendMode(m_video_tex, m_blend_mode);
    }

    void video::stop_slot(const std::string &slot)
    {
        if (m_playing && m_overlay_mode && (slot == m_target_slot || slot == "*" || slot == "-1"))
            stop();
    }

    bool video::play_animation(
        const std::string &slot,
        const std::string &filename_or_id,
        bool loop,
        bool force_luma_matte)
    {
        if (!play(filename_or_id, skip_mode::none, 0, 0))
            return false;

        m_overlay_mode = true;
        m_loop = loop;
        m_target_slot = slot;
        m_blend_mode = SDL_BLENDMODE_BLEND;

        const std::string full_path = resolve_movie_path(filename_or_id);
        std::string ext = fs::path(full_path).extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c)
                       { return static_cast<char>(std::tolower(c)); });

        // For .m2v, turn on the splicing of the upper (RGB) and lower (Alpha) halves
        const bool use_matte = (ext == ".m2v") && force_luma_matte && (m_video_h >= 512);
        if (use_matte)
        {
            m_luma_matte = true;
            if (m_video_tex)
                SDL_DestroyTexture(m_video_tex);
            if (m_sws_ctx)
                sws_freeContext(m_sws_ctx);

            const int out_h = m_video_h / 2;
            m_video_tex = SDL_CreateTexture(
                m_ren,
                SDL_PIXELFORMAT_RGBA32,
                SDL_TEXTUREACCESS_STREAMING,
                m_video_w,
                out_h);
            SDL_SetTextureBlendMode(m_video_tex, m_blend_mode);
            SDL_SetTextureScaleMode(m_video_tex, SDL_ScaleModeLinear);

            m_sws_ctx = sws_getContext(
                m_video_w, m_video_h, m_vdec_ctx->pix_fmt,
                m_video_w, m_video_h, AV_PIX_FMT_RGBA,
                SWS_BILINEAR, nullptr, nullptr, nullptr);

            m_rgba_buffer.resize(size_t(m_video_w) * size_t(m_video_h) * 4);
            m_has_frame = false;
            decode_next_frame();
        }
        return true;
    }

    void video::set_volume(float vol_0_to_1)
    {
        m_volume = std::clamp(vol_0_to_1, 0.0f, 1.0f);
    }

    void video::stop()
    {
        m_playing = false;
        m_has_frame = false;
        m_video_finished = false;
        m_overlay_mode = false;
        m_loop = false;
        m_luma_matte = false;
        m_target_slot.clear();
        m_rgba_buffer.clear();
        m_crop_w = 0;
        m_crop_h = 0;

        if (m_audio_dev > 0)
        {
            SDL_ClearQueuedAudio(m_audio_dev);
            SDL_CloseAudioDevice(m_audio_dev);
            m_audio_dev = 0;
        }

        if (m_video_tex)
        {
            SDL_DestroyTexture(m_video_tex);
            m_video_tex = nullptr;
        }

        if (m_sws_ctx)
        {
            sws_freeContext(m_sws_ctx);
            m_sws_ctx = nullptr;
        }

        if (m_swr_ctx)
        {
            swr_free(&m_swr_ctx);
            m_swr_ctx = nullptr;
        }

        if (m_yuv_buffer)
        {
            av_free(m_yuv_buffer);
            m_yuv_buffer = nullptr;
        }

        if (m_yuv_frame)
        {
            av_frame_free(&m_yuv_frame);
            m_yuv_frame = nullptr;
        }

        if (m_vframe)
        {
            av_frame_free(&m_vframe);
            m_vframe = nullptr;
        }

        if (m_aframe)
        {
            av_frame_free(&m_aframe);
            m_aframe = nullptr;
        }

        if (m_packet)
        {
            av_packet_free(&m_packet);
            m_packet = nullptr;
        }

        if (m_vdec_ctx)
        {
            avcodec_free_context(&m_vdec_ctx);
            m_vdec_ctx = nullptr;
        }

        if (m_adec_ctx)
        {
            avcodec_free_context(&m_adec_ctx);
            m_adec_ctx = nullptr;
        }

        if (m_fmt_ctx)
        {
            avformat_close_input(&m_fmt_ctx);
            m_fmt_ctx = nullptr;
        }

        m_video_stream = -1;
        m_audio_stream = -1;
    }

    std::string video::resolve_movie_path(const std::string &filename_or_id) const
    {
        if (filename_or_id.empty())
            return "";

        std::string clean_id = filename_or_id;
        std::replace(clean_id.begin(), clean_id.end(), '\\', '/');
        if (clean_id.rfind("movie/", 0) == 0)
            clean_id = clean_id.substr(6);

        fs::path direct(clean_id);
        if (direct.is_absolute() && fs::exists(direct))
            return direct.string();

        fs::path in_dir = fs::path(m_movie_dir) / clean_id;
        if (fs::exists(in_dir))
            return in_dir.string();

        static const char *exts[] = {".mp4", ".m2v", ".mkv", ".avi", ".wmv", ".mpg", ".mpeg", ".webm", ".mov"};
        for (const char *ext : exts)
        {
            fs::path cand = fs::path(m_movie_dir) / (clean_id + ext);
            if (fs::exists(cand))
                return cand.string();
        }

        if (fs::exists(m_movie_dir) && fs::is_directory(m_movie_dir))
        {
            std::string target_stem = fs::path(clean_id).stem().string();
            std::transform(target_stem.begin(), target_stem.end(), target_stem.begin(),
                           [](unsigned char c)
                           { return static_cast<char>(std::tolower(c)); });

            for (const auto &entry : fs::recursive_directory_iterator(m_movie_dir))
            {
                if (!entry.is_regular_file())
                    continue;
                std::string stem = entry.path().stem().string();
                std::transform(stem.begin(), stem.end(), stem.begin(),
                               [](unsigned char c)
                               { return static_cast<char>(std::tolower(c)); });
                if (stem == target_stem)
                    return entry.path().string();
            }
        }

        return "";
    }

    bool video::play(const std::string &filename_or_id, skip_mode mode, int crop_w, int crop_h)
    {
        stop();
        if (!m_ren)
            return false;

        const std::string full_path = resolve_movie_path(filename_or_id);
        if (full_path.empty())
        {
            SDL_Log("video: movie not found '%s' in '%s'", filename_or_id.c_str(), m_movie_dir.c_str());
            return false;
        }

        std::string ext = fs::path(full_path).extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c)
                       { return static_cast<char>(std::tolower(c)); });

        if (ext == ".mp4")
        {
            m_crop_w = 0;
            m_crop_h = 0;
        }
        else
        {
            m_crop_w = crop_w;
            m_crop_h = crop_h;
        }

        if (avformat_open_input(&m_fmt_ctx, full_path.c_str(), nullptr, nullptr) < 0)
        {
            SDL_Log("video: failed to open '%s'", full_path.c_str());
            stop();
            return false;
        }

        if (avformat_find_stream_info(m_fmt_ctx, nullptr) < 0)
        {
            stop();
            return false;
        }

        m_video_stream = -1;
        m_audio_stream = -1;
        for (unsigned int i = 0; i < m_fmt_ctx->nb_streams; ++i)
        {
            const AVMediaType type = m_fmt_ctx->streams[i]->codecpar->codec_type;
            if (type == AVMEDIA_TYPE_VIDEO && m_video_stream < 0)
                m_video_stream = static_cast<int>(i);
            else if (type == AVMEDIA_TYPE_AUDIO && m_audio_stream < 0)
                m_audio_stream = static_cast<int>(i);
        }

        if (m_video_stream < 0)
        {
            stop();
            return false;
        }

        AVStream *vstream = m_fmt_ctx->streams[m_video_stream];
        const AVCodec *vcodec = avcodec_find_decoder(vstream->codecpar->codec_id);
        if (!vcodec)
        {
            stop();
            return false;
        }

        m_vdec_ctx = avcodec_alloc_context3(vcodec);
        avcodec_parameters_to_context(m_vdec_ctx, vstream->codecpar);
        if (avcodec_open2(m_vdec_ctx, vcodec, nullptr) < 0)
        {
            stop();
            return false;
        }

        m_video_w = m_vdec_ctx->width;
        m_video_h = m_vdec_ctx->height;
        m_time_base = av_q2d(vstream->time_base);

        m_video_tex = SDL_CreateTexture(
            m_ren,
            SDL_PIXELFORMAT_IYUV,
            SDL_TEXTUREACCESS_STREAMING,
            m_video_w,
            m_video_h);
        if (!m_video_tex)
        {
            stop();
            return false;
        }

        m_sws_ctx = sws_getContext(
            m_video_w, m_video_h, m_vdec_ctx->pix_fmt,
            m_video_w, m_video_h, AV_PIX_FMT_YUV420P,
            SWS_BILINEAR, nullptr, nullptr, nullptr);

        m_vframe = av_frame_alloc();
        m_aframe = av_frame_alloc();
        m_yuv_frame = av_frame_alloc();
        m_packet = av_packet_alloc();

        const int num_bytes = av_image_get_buffer_size(AV_PIX_FMT_YUV420P, m_video_w, m_video_h, 1);
        m_yuv_buffer = static_cast<uint8_t *>(av_malloc(static_cast<size_t>(num_bytes)));
        av_image_fill_arrays(
            m_yuv_frame->data, m_yuv_frame->linesize,
            m_yuv_buffer, AV_PIX_FMT_YUV420P,
            m_video_w, m_video_h, 1);

        if (m_audio_stream >= 0)
        {
            AVStream *astream = m_fmt_ctx->streams[m_audio_stream];
            const AVCodec *acodec = avcodec_find_decoder(astream->codecpar->codec_id);
            if (acodec)
            {
                m_adec_ctx = avcodec_alloc_context3(acodec);
                avcodec_parameters_to_context(m_adec_ctx, astream->codecpar);
                if (avcodec_open2(m_adec_ctx, acodec, nullptr) >= 0)
                {
                    AVChannelLayout out_ch_layout = AV_CHANNEL_LAYOUT_STEREO;
                    if (swr_alloc_set_opts2(
                            &m_swr_ctx,
                            &out_ch_layout, AV_SAMPLE_FMT_S16, 44100,
                            &m_adec_ctx->ch_layout, m_adec_ctx->sample_fmt, m_adec_ctx->sample_rate,
                            0, nullptr) >= 0 &&
                        swr_init(m_swr_ctx) >= 0)
                    {
                        SDL_AudioSpec wanted{};
                        wanted.freq = 44100;
                        wanted.format = AUDIO_S16SYS;
                        wanted.channels = 2;
                        wanted.samples = 2048;

                        m_audio_dev = SDL_OpenAudioDevice(nullptr, 0, &wanted, nullptr, 0);
                        if (m_audio_dev > 0)
                            SDL_PauseAudioDevice(m_audio_dev, 0);
                    }
                }
            }
        }

        // m_allow_skip = allow_skip;
        m_skip_mode = mode;
        m_playing = true;
        m_eof = false;
        m_video_finished = false;
        m_has_frame = false;
        m_current_pts = 0.0;
        m_start_ms = SDL_GetTicks64();

        decode_next_frame();
        return true;
    }

    void video::handle_event(const SDL_Event &e)
    {
        if (!m_playing || m_skip_mode == skip_mode::none)
            return;

        const bool is_left_click =
            (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT);

        const bool is_enter_key =
            (e.type == SDL_KEYDOWN &&
             (e.key.keysym.sym == SDLK_RETURN || e.key.keysym.sym == SDLK_KP_ENTER));

        if (is_left_click || is_enter_key)
            stop();
    }

    bool video::decode_next_frame()
    {
        if (!m_fmt_ctx || !m_vdec_ctx)
            return false;

        while (true)
        {
            int ret = avcodec_receive_frame(m_vdec_ctx, m_vframe);
            if (ret == 0)
            {
                if (m_luma_matte && !m_rgba_buffer.empty())
                {
                    uint8_t *dst_planes[4] = {m_rgba_buffer.data(), nullptr, nullptr, nullptr};
                    int dst_linesize[4] = {m_video_w * 4, 0, 0, 0};

                    sws_scale(
                        m_sws_ctx,
                        m_vframe->data, m_vframe->linesize,
                        0, m_video_h,
                        dst_planes, dst_linesize);

                    const int half_h = m_video_h / 2;
                    const size_t row_bytes = size_t(m_video_w) * 4;

                    // We copy the brightness from the lower half of the frame to the alpha channel of the upper half
                    for (int y = 0; y < half_h; ++y)
                    {
                        uint8_t *top_row = m_rgba_buffer.data() + size_t(y) * row_bytes;
                        const uint8_t *bot_row = m_rgba_buffer.data() + size_t(y + half_h) * row_bytes;
                        for (int x = 0; x < m_video_w; ++x)
                        {
                            const uint8_t mr = bot_row[x * 4 + 0];
                            const uint8_t mg = bot_row[x * 4 + 1];
                            const uint8_t mb = bot_row[x * 4 + 2];
                            const uint8_t alpha = uint8_t((int(mr) * 77 + int(mg) * 150 + int(mb) * 29) >> 8);
                            top_row[x * 4 + 3] = alpha;
                        }
                    }

                    SDL_UpdateTexture(m_video_tex, nullptr, m_rgba_buffer.data(), m_video_w * 4);
                }
                else
                {
                    sws_scale(
                        m_sws_ctx,
                        m_vframe->data, m_vframe->linesize,
                        0, m_video_h,
                        m_yuv_frame->data, m_yuv_frame->linesize);

                    SDL_UpdateYUVTexture(
                        m_video_tex, nullptr,
                        m_yuv_frame->data[0], m_yuv_frame->linesize[0],
                        m_yuv_frame->data[1], m_yuv_frame->linesize[1],
                        m_yuv_frame->data[2], m_yuv_frame->linesize[2]);
                }

                const int64_t best_ts = (m_vframe->best_effort_timestamp != AV_NOPTS_VALUE)
                                            ? m_vframe->best_effort_timestamp
                                            : m_vframe->pts;
                if (best_ts != AV_NOPTS_VALUE)
                    m_current_pts = double(best_ts) * m_time_base;

                m_has_frame = true;
                av_frame_unref(m_vframe);
                return true;
            }

            if (m_eof)
                return false;

            int read_res = av_read_frame(m_fmt_ctx, m_packet);
            if (read_res < 0)
            {
                m_eof = true;
                avcodec_send_packet(m_vdec_ctx, nullptr);
                if (m_adec_ctx)
                    avcodec_send_packet(m_adec_ctx, nullptr);
                continue;
            }

            if (m_packet->stream_index == m_video_stream)
            {
                avcodec_send_packet(m_vdec_ctx, m_packet);
            }
            else if (m_packet->stream_index == m_audio_stream && m_adec_ctx && m_swr_ctx && m_audio_dev > 0)
            {
                if (avcodec_send_packet(m_adec_ctx, m_packet) >= 0)
                {
                    while (avcodec_receive_frame(m_adec_ctx, m_aframe) == 0)
                    {
                        const int max_out_samples = swr_get_out_samples(m_swr_ctx, m_aframe->nb_samples);
                        if (max_out_samples > 0)
                        {
                            const size_t needed = size_t(max_out_samples) * 2;
                            if (m_audio_buf.size() < needed)
                                m_audio_buf.resize(needed);

                            uint8_t *out_ptr = reinterpret_cast<uint8_t *>(m_audio_buf.data());
                            const int conv_samples = swr_convert(
                                m_swr_ctx,
                                &out_ptr, max_out_samples,
                                const_cast<const uint8_t **>(m_aframe->extended_data), m_aframe->nb_samples);

                            if (conv_samples > 0)
                            {
                                const size_t total_samples = size_t(conv_samples) * 2;
                                for (size_t s = 0; s < total_samples; ++s)
                                    m_audio_buf[s] = int16_t(std::lround(float(m_audio_buf[s]) * m_volume));

                                SDL_QueueAudio(m_audio_dev, m_audio_buf.data(), Uint32(total_samples * sizeof(int16_t)));
                            }
                        }
                        av_frame_unref(m_aframe);
                    }
                }
            }
            av_packet_unref(m_packet);
        }
    }

    void video::update()
    {
        if (!m_playing)
            return;

        if (!m_video_finished)
        {
            const double elapsed_sec = double(SDL_GetTicks64() - m_start_ms) / 1000.0;
            while (elapsed_sec >= m_current_pts)
            {
                if (!decode_next_frame())
                {
                    m_video_finished = true;
                    break;
                }
            }
        }

        if (m_video_finished)
        {
            if (m_loop && m_fmt_ctx && m_vdec_ctx)
            {
                av_seek_frame(m_fmt_ctx, m_video_stream, 0, AVSEEK_FLAG_BACKWARD);
                avcodec_flush_buffers(m_vdec_ctx);
                if (m_adec_ctx)
                    avcodec_flush_buffers(m_adec_ctx);
                m_eof = false;
                m_video_finished = false;
                m_current_pts = 0.0;
                m_start_ms = SDL_GetTicks64();
                decode_next_frame();
                return;
            }

            const bool audio_done = (m_audio_dev == 0) || (SDL_GetQueuedAudioSize(m_audio_dev) == 0);
            if (audio_done)
                stop();
        }
    }

    void video::render()
    {
        if (!m_ren || !m_playing || !m_video_tex || !m_has_frame)
            return;

        if (m_overlay_mode)
        {
            // stretch 960x512 directly to the current window resolution (m_screen_w x m_screen_h)
            const SDL_Rect dst{0, 0, m_screen_w, m_screen_h};
            SDL_SetTextureBlendMode(m_video_tex, m_blend_mode);
            SDL_RenderCopy(m_ren, m_video_tex, nullptr, &dst);
            return;
        }

        SDL_SetRenderDrawColor(m_ren, 0, 0, 0, 255);
        SDL_RenderClear(m_ren);

        const bool has_crop = (m_crop_w > 0 && m_crop_h > 0 && m_video_w > 0 && m_video_h > 0);
        SDL_Rect src{
            0,
            0,
            has_crop ? std::min(m_crop_w, m_video_w) : m_video_w,
            has_crop ? std::min(m_crop_h, m_video_h) : m_video_h};

        SDL_Rect dst = {0, 0, m_screen_w, m_screen_h};
        if (src.w > 0 && src.h > 0)
        {
            const float src_aspect = float(src.w) / float(src.h);
            const float dst_aspect = float(m_screen_w) / float(m_screen_h);
            if (src_aspect > dst_aspect)
            {
                dst.w = m_screen_w;
                dst.h = int(std::lround(float(m_screen_w) / src_aspect));
                dst.x = 0;
                dst.y = (m_screen_h - dst.h) / 2;
            }
            else
            {
                dst.h = m_screen_h;
                dst.w = int(std::lround(float(m_screen_h) * src_aspect));
                dst.x = (m_screen_w - dst.w) / 2;
                dst.y = 0;
            }
        }
        SDL_RenderCopy(m_ren, m_video_tex, has_crop ? &src : nullptr, &dst);
    }

} // namespace umi
