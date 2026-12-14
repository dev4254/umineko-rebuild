#include "graphics/bg/bg.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <random>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif

#define STB_IMAGE_IMPLEMENTATION
#include "stb/stb_image.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace fs = std::filesystem;

namespace umi::graphics
{

    bg_engine::~bg_engine()
    {
        shutdown();
    }

    std::string bg_engine::normalize_dir(std::string dir)
    {
        std::replace(dir.begin(), dir.end(), '\\', '/');
        if (!dir.empty() && dir.back() != '/')
            dir.push_back('/');
        return dir;
    }

    int bg_engine::parse_slot_order(const std::string &slot)
    {
        // Native integer index: s0_3 -> 3, s0_21 -> 21, s1_3 -> 1003
        size_t underscore = slot.rfind('_');
        if (underscore != std::string::npos && underscore + 1 < slot.size())
        {
            int idx = std::atoi(slot.c_str() + underscore + 1);
            int layer = 0;
            if (slot.size() > 1 && std::isdigit((unsigned char)slot.at(1)))
                layer = (slot.at(1) - '0') * 1000;
            return layer + idx;
        }
        return std::atoi(slot.c_str());
    }

    void bg_engine::register_slot_in_order(int order)
    {
        if (std::find(m_slot_order.begin(), m_slot_order.end(), order) == m_slot_order.end())
        {
            auto pos = std::lower_bound(m_slot_order.begin(), m_slot_order.end(), order);
            m_slot_order.insert(pos, order);
        }
    }

    void bg_engine::remove_slot_from_order(int order)
    {
        m_slot_order.erase(std::remove(m_slot_order.begin(), m_slot_order.end(), order), m_slot_order.end());
    }

    bool bg_engine::init(
        SDL_Renderer *renderer,
        int screen_w,
        int screen_h,
        const std::string &assets_base_dir)
    {
        shutdown();
        if (!renderer)
            return false;

        m_ren = renderer;
        m_screen_w = screen_w;
        m_screen_h = screen_h;
        m_base_dir = normalize_dir(assets_base_dir);

        // Default base layer s0_3 to solid black
        bg_layer black_layer;
        black_layer.kind = layer_kind::solid_black;
        m_front_slots.emplace(3, black_layer);
        m_back_slots.emplace(3, black_layer);
        register_slot_in_order(3);

        return true;
    }

    void bg_engine::shutdown()
    {
        clear_cache();
        m_front_slots.clear();
        m_back_slots.clear();
        m_slot_order.clear();
        m_transitioning = false;
        m_ren = nullptr;
    }

    void bg_engine::clear_cache()
    {
        for (auto &kv : m_cache)
        {
            if (kv.second)
                SDL_DestroyTexture(kv.second);
        }
        m_cache.clear();
    }

    void bg_engine::set_quality(const std::string &quality_subdir)
    {
        m_quality_dir = normalize_dir(quality_subdir);
    }

    void bg_engine::set_bg_subdir(const std::string &bg_subdir)
    {
        m_bg_subdir = normalize_dir(bg_subdir);
    }

    void bg_engine::set_screen_size(int w, int h)
    {
        if (w > 0 && h > 0)
        {
            m_screen_w = w;
            m_screen_h = h;
        }
    }

    void bg_engine::set_slot_visible(const std::string &slot, bool visible)
    {
        const int order = parse_slot_order(slot);
        if (auto it = m_back_slots.find(order); it != m_back_slots.end())
            it->second.visible = visible;
        if (auto it = m_front_slots.find(order); it != m_front_slots.end())
            it->second.visible = visible;
    }

    void bg_engine::set_slot_blend_mode(const std::string &slot, const std::string &mode)
    {
        const int order = parse_slot_order(slot);
        const SDL_BlendMode bm = (mode == "add") ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND;
        if (auto it = m_back_slots.find(order); it != m_back_slots.end())
            it->second.blend_mode = bm;
        if (auto it = m_front_slots.find(order); it != m_front_slots.end())
            it->second.blend_mode = bm;
    }

    void bg_engine::load_color(const std::string &slot, uint8_t r, uint8_t g, uint8_t b)
    {
        const int order = parse_slot_order(slot);
        register_slot_in_order(order);
        bg_layer layer;
        layer.kind = layer_kind::solid_color;
        layer.mod_r = r;
        layer.mod_g = g;
        layer.mod_b = b;
        m_back_slots.insert_or_assign(order, layer);
    }

    void bg_engine::set_z_order_override(const std::string &target_slot, const std::string &ref_slot)
    {
        const int target_order = parse_slot_order(target_slot);
        if (ref_slot.empty())
        {
            remove_slot_from_order(target_order);
            register_slot_in_order(target_order);
            return;
        }
        const int ref_order = parse_slot_order(ref_slot);
        if (target_order == ref_order)
            return;

        register_slot_in_order(target_order);
        register_slot_in_order(ref_order);

        // Move target_order directly before ref_order in m_slot_order
        remove_slot_from_order(target_order);
        auto ref_it = std::find(m_slot_order.begin(), m_slot_order.end(), ref_order);
        m_slot_order.insert(ref_it, target_order);
    }

    std::string bg_engine::resolve_bg_path(const std::string &image_id) const
    {
        if (image_id.empty())
            return "";

        fs::path direct(image_id);
        if (direct.is_absolute() && fs::exists(direct))
            return direct.string();

        const std::string bg_root = m_base_dir + m_bg_subdir;
        const std::string candidates[] = {
            bg_root + m_quality_dir,
            bg_root + "1080p/",
            bg_root + "720p/",
            bg_root + "480p/",
            bg_root,
            m_base_dir};

        static const char *exts[] = {".png", ".jpg", ".jpeg", ".bmp", ".webp"};

        for (const std::string &dir : candidates)
        {
            if (dir.empty() || !fs::exists(dir))
                continue;

            if (image_id.find('.') != std::string::npos)
            {
                fs::path p = fs::path(dir) / image_id;
                if (fs::exists(p))
                    return p.string();
            }
            else
            {
                for (const char *ext : exts)
                {
                    fs::path p = fs::path(dir) / (image_id + ext);
                    if (fs::exists(p))
                        return p.string();
                }
            }
        }

        return "";
    }

    SDL_Texture *bg_engine::load_or_get_texture(const std::string &path)
    {
        if (!m_ren || path.empty())
            return nullptr;

        auto it = m_cache.find(path);
        if (it != m_cache.end())
            return it->second;

        int w = 0;
        int h = 0;
        int comp = 0;
        unsigned char *data = stbi_load(path.c_str(), &w, &h, &comp, 4);
        if (!data)
        {
            SDL_Log("bg_engine: failed to load '%s'", path.c_str());
            return nullptr;
        }

        SDL_Texture *tex = SDL_CreateTexture(m_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
        if (tex)
        {
            SDL_UpdateTexture(tex, nullptr, data, w * 4);
            SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
            m_cache.emplace(path, tex);
        }
        stbi_image_free(data);
        return tex;
    }

    void bg_engine::load_bg(const std::string &slot, const std::string &image_id)
    {
        const std::string resolved = (image_id == "black" || image_id == "white")
                                         ? ""
                                         : resolve_bg_path(image_id);
        if (resolved.empty() && image_id != "black" && image_id != "white")
        {
            SDL_Log("bg_engine: MISSING bg '%s' for slot '%s'", image_id.c_str(), slot.c_str());
        }
        load_bg_file(slot, image_id, resolved);
    }

    void bg_engine::load_bg_file(const std::string &slot, const std::string &image_id, const std::string &full_path)
    {
        const int order = parse_slot_order(slot);

        if (image_id == "white")
        {
            register_slot_in_order(order);
            bg_layer layer;
            layer.kind = layer_kind::solid_white;
            m_back_slots.insert_or_assign(order, layer);
            return;
        }
        if (image_id == "black")
        {
            register_slot_in_order(order);
            bg_layer layer;
            layer.kind = layer_kind::solid_black;
            m_back_slots.insert_or_assign(order, layer);
            return;
        }

        // Ignore missing auxiliary *_bg layers without wiping the main scene
        if (image_id.size() > 3 && image_id.substr(image_id.size() - 3) == "_bg")
        {
            SDL_Texture *bg_tex = load_or_get_texture(full_path);
            if (!bg_tex)
                return;
            register_slot_in_order(order);
            bg_layer layer;
            layer.kind = layer_kind::texture;
            layer.tex = bg_tex;
            m_back_slots.insert_or_assign(order, layer);
            return;
        }

        SDL_Texture *tex = load_or_get_texture(full_path);
        if (tex)
        {
            if (order == 1 || order == 2)
            {
                auto it3 = m_back_slots.find(3);
                if (it3 != m_back_slots.end() && it3->second.kind == layer_kind::solid_black)
                {
                    m_back_slots.erase(it3);
                    remove_slot_from_order(3);
                }
            }
            register_slot_in_order(order);
            bg_layer layer;
            layer.kind = layer_kind::texture;
            layer.tex = tex;
            m_back_slots.insert_or_assign(order, layer);
        }
        else
        {
            register_slot_in_order(order);
            bg_layer missing_layer;
            missing_layer.kind = layer_kind::solid_yellow;
            m_back_slots.insert_or_assign(order, missing_layer);
        }
    }
    void bg_engine::play_anim(const std::string &slot, const std::string &anim_name, int mode)
    {
        const int order = parse_slot_order(slot);
        std::vector<SDL_Texture *> frames;
        auto resolve_anim_frame = [&](const std::string &rel_name) -> std::string
        {
            if (!m_anim_dir.empty())
            {
                for (const char *ext : {".png", ".jpg", ".webp"})
                {
                    fs::path p = fs::path(m_anim_dir) / (rel_name + ext);
                    if (fs::exists(p))
                        return p.string();
                }
            }
            return resolve_bg_path(rel_name);
        };
        char buf[32];
        for (int idx = 1; idx <= 300; ++idx)
        {
            std::snprintf(buf, sizeof(buf), "_%04d", idx);
            std::string path = resolve_anim_frame(anim_name + buf);
            if (path.empty())
            {
                std::snprintf(buf, sizeof(buf), "/%04d", idx);
                path = resolve_anim_frame(anim_name + buf);
            }
            if (path.empty())
            {
                if (idx == 1)
                    continue;
                break;
            }
            if (SDL_Texture *tex = load_or_get_texture(path))
                frames.push_back(tex);
        }
        if (frames.empty())
        {
            SDL_Log("bg_engine: MISSING anim sequence '%s' for slot '%s'", anim_name.c_str(), slot.c_str());
            return;
        }
        register_slot_in_order(order);
        bg_layer layer;
        layer.kind = layer_kind::texture;
        layer.tex = frames.front();
        layer.anim_frames = std::move(frames);
        layer.anim_index = 0;
        layer.anim_last_ms = SDL_GetTicks64();
        layer.anim_frame_ms = 33;
        layer.anim_loop = (mode == 0);
        layer.anim_finished = false;
        m_back_slots.insert_or_assign(order, layer);
        m_front_slots.insert_or_assign(order, layer);
    }
    bool bg_engine::is_anim_playing() const
    {
        for (const auto &kv : m_front_slots)
        {
            const auto &layer = kv.second;
            if (!layer.anim_frames.empty() && !layer.anim_loop && !layer.anim_finished)
                return true;
        }
        return false;
    }
    void bg_engine::clear_slot(const std::string &slot)
    {
        const int order = parse_slot_order(slot);
        m_back_slots.erase(order);
        remove_slot_from_order(order);
    }
    void bg_engine::clear_all_slots()
    {
        m_back_slots.clear();
        m_slot_order.clear();
    }
    void bg_engine::set_slot_alpha(const std::string &slot, uint8_t alpha)
    {
        const int order = parse_slot_order(slot);
        if (auto it = m_back_slots.find(order); it != m_back_slots.end())
            it->second.alpha = alpha;
        if (auto it = m_front_slots.find(order); it != m_front_slots.end())
            it->second.alpha = alpha;
    }
    void bg_engine::set_slot_color_mod(const std::string &slot, uint8_t r, uint8_t g, uint8_t b)
    {
        const int order = parse_slot_order(slot);
        if (auto it = m_back_slots.find(order); it != m_back_slots.end())
        {
            it->second.mod_r = r;
            it->second.mod_g = g;
            it->second.mod_b = b;
        }
        if (auto it = m_front_slots.find(order); it != m_front_slots.end())
        {
            it->second.mod_r = r;
            it->second.mod_g = g;
            it->second.mod_b = b;
        }
    }
    transition_type bg_engine::resolve_transition_type(int effect_id, transition_type requested)
    {
        if (requested != transition_type::auto_from_id)
            return requested;
        if (effect_id == 24 || effect_id == 26 || effect_id == 42)
            return transition_type::fade_through_black;
        if (effect_id == 18)
            return transition_type::wipe_horizontal;
        if (effect_id == 2 || effect_id == 6)
            return transition_type::wipe_vertical;
        return transition_type::crossfade;
    }
    void bg_engine::init_dissolve_grid()
    {
        constexpr int k_cols = 48;
        constexpr int k_rows = 27;
        const size_t total = size_t(k_cols * k_rows);
        m_dissolve_thresholds.resize(total);
        for (size_t i = 0; i < total; ++i)
        {
            m_dissolve_thresholds.at(i) = float(i) / float(total);
        }
        static std::mt19937 rng{std::random_device{}()};
        std::shuffle(m_dissolve_thresholds.begin(), m_dissolve_thresholds.end(), rng);
    }
    void bg_engine::render_pixel_dissolve()
    {
        render_slot_map(m_front_slots, 1.0f);
        constexpr int k_cols = 48;
        constexpr int k_rows = 27;
        const float cell_w = float(m_screen_w) / float(k_cols);
        const float cell_h = float(m_screen_h) / float(k_rows);
        for (int r = 0; r < k_rows; ++r)
        {
            const int y0 = int(std::lround(float(r) * cell_h));
            const int y1 = int(std::lround(float(r + 1) * cell_h));
            const int h = y1 - y0;
            if (h <= 0)
                continue;
            for (int c = 0; c < k_cols; ++c)
            {
                const float threshold = m_dissolve_thresholds.at(size_t(r * k_cols + c));
                if (m_trans_alpha < threshold)
                    continue;
                const int x0 = int(std::lround(float(c) * cell_w));
                const int x1 = int(std::lround(float(c + 1) * cell_w));
                const int w = x1 - x0;
                if (w <= 0)
                    continue;
                const SDL_Rect clip{x0, y0, w, h};
                SDL_RenderSetClipRect(m_ren, &clip);
                render_slot_map(m_back_slots, 1.0f);
            }
        }
        SDL_RenderSetClipRect(m_ren, nullptr);
    }
    void bg_engine::flush(int effect_id, int duration_ms, transition_type type)
    {
        if (m_transitioning)
        {
            m_front_slots = m_back_slots;
            m_transitioning = false;
        }
        int actual_dur = duration_ms;
        if (effect_id == 1)
        {
            actual_dur = 0;
        }
        else if (effect_id == 80)
        {
            actual_dur = 160;
        }
        else if (effect_id == 10 && duration_ms <= 167)
        {
            actual_dur = 220;
        }
        else if (actual_dur == 167)
        {
            actual_dur = (effect_id == 2 || effect_id == 6) ? 450 : 620;
        }
        else if (actual_dur < 0)
        {
            actual_dur = 450;
        }
        if (actual_dur == 0)
        {
            m_front_slots = m_back_slots;
            m_transitioning = false;
            m_trans_alpha = 1.0f;
            return;
        }
        m_trans_type = resolve_transition_type(effect_id, type);
        if (m_trans_type == transition_type::pixel_dissolve)
            init_dissolve_grid();
        m_transitioning = true;
        m_trans_start = SDL_GetTicks64();
        m_trans_dur_ms = uint32_t(actual_dur);
        m_trans_alpha = 0.0f;
    }
    void bg_engine::render_slot_map(const std::map<int, bg_layer> &slots, float global_alpha)
    {
        bool has_lower_texture = false;
        for (const auto &kv : slots)
        {
            if (kv.first < 3 && kv.second.kind == layer_kind::texture)
            {
                has_lower_texture = true;
                break;
            }
        }

        for (int order : m_slot_order)
        {
            auto it = slots.find(order);
            if (it == slots.end())
                continue;
            if (order == 3 && it->second.kind == layer_kind::solid_black && has_lower_texture)
                continue;
            draw_layer(it->second, global_alpha);
        }

        for (const auto &kv : slots)
        {
            if (std::find(m_slot_order.begin(), m_slot_order.end(), kv.first) != m_slot_order.end())
                continue;
            if (kv.first == 3 && kv.second.kind == layer_kind::solid_black && has_lower_texture)
                continue;
            draw_layer(kv.second, global_alpha);
        }
    }
    void bg_engine::render_wipe_transition(bool horizontal)
    {
        render_slot_map(m_front_slots, 1.0f);
        constexpr int k_strips = 32;
        const int total_dim = horizontal ? m_screen_w : m_screen_h;
        const float strip_size = float(total_dim) / float(k_strips);
        for (int i = 0; i < k_strips; ++i)
        {
            const float stagger = (float(i) / float(k_strips)) * 0.35f;
            const float local_t = std::clamp((m_trans_alpha - stagger) / (1.0f - stagger), 0.0f, 1.0f);
            if (local_t <= 0.0f)
                continue;
            SDL_Rect clip{};
            if (horizontal)
            {
                const int x0 = int(std::lround(float(i) * strip_size));
                const int x1 = int(std::lround(float(i + 1) * strip_size));
                const int w = int(std::lround(float(x1 - x0) * local_t));
                clip = SDL_Rect{x0, 0, w, m_screen_h};
            }
            else
            {
                const int y0 = int(std::lround(float(i) * strip_size));
                const int y1 = int(std::lround(float(i + 1) * strip_size));
                const int h = int(std::lround(float(y1 - y0) * local_t));
                clip = SDL_Rect{0, y0, m_screen_w, h};
            }
            if (clip.w > 0 && clip.h > 0)
            {
                SDL_RenderSetClipRect(m_ren, &clip);
                render_slot_map(m_back_slots, 1.0f);
            }
        }
        SDL_RenderSetClipRect(m_ren, nullptr);
    }
    void bg_engine::finish_transition()
    {
        if (!m_transitioning)
            return;
        m_front_slots = m_back_slots;
        m_transitioning = false;
        m_trans_alpha = 1.0f;
    }
    void bg_engine::update()
    {
        const uint64_t now = SDL_GetTicks64();
        for (auto &kv : m_front_slots)
        {
            bg_layer &layer = kv.second;
            if (layer.anim_frames.empty() || layer.anim_finished)
                continue;
            if (now - layer.anim_last_ms >= layer.anim_frame_ms)
            {
                layer.anim_last_ms = now;
                if (layer.anim_index + 1 < layer.anim_frames.size())
                {
                    ++layer.anim_index;
                    layer.tex = layer.anim_frames.at(layer.anim_index);
                }
                else if (layer.anim_loop)
                {
                    layer.anim_index = 0;
                    layer.tex = layer.anim_frames.at(0);
                }
                else
                {
                    layer.anim_finished = true;
                }
            }
        }
        if (!m_transitioning)
            return;
        const uint64_t elapsed = (now >= m_trans_start) ? (now - m_trans_start) : 0;
        if (elapsed >= m_trans_dur_ms)
        {
            finish_transition();
        }
        else
        {
            const float t = float(elapsed) / float(m_trans_dur_ms);
            m_trans_alpha = t * t * (3.0f - 2.0f * t);
        }
    }
    SDL_Rect bg_engine::compute_dst_rect(int tex_w, int tex_h) const
    {
        if (m_aspect_mode == aspect_mode::stretch || tex_w <= 0 || tex_h <= 0)
            return SDL_Rect{0, 0, m_screen_w, m_screen_h};
        const float src_aspect = float(tex_w) / float(tex_h);
        const float dst_aspect = float(m_screen_w) / float(m_screen_h);
        SDL_Rect dst{0, 0, m_screen_w, m_screen_h};
        if (m_aspect_mode == aspect_mode::fit)
        {
            if (src_aspect > dst_aspect)
            {
                dst.w = m_screen_w;
                dst.h = int(std::lround(float(m_screen_w) / src_aspect));
                dst.y = (m_screen_h - dst.h) / 2;
            }
            else
            {
                dst.h = m_screen_h;
                dst.w = int(std::lround(float(m_screen_h) * src_aspect));
                dst.x = (m_screen_w - dst.w) / 2;
            }
        }
        else
        {
            if (src_aspect > dst_aspect)
            {
                dst.h = m_screen_h;
                dst.w = int(std::lround(float(m_screen_h) * src_aspect));
                dst.x = (m_screen_w - dst.w) / 2;
            }
            else
            {
                dst.w = m_screen_w;
                dst.h = int(std::lround(float(m_screen_w) / src_aspect));
                dst.y = (m_screen_h - dst.h) / 2;
            }
        }
        return dst;
    }
    void bg_engine::draw_layer(const bg_layer &layer, float global_alpha)
    {
        if (!layer.visible || layer.kind == layer_kind::none || global_alpha <= 0.0f)
            return;
        const Uint8 final_alpha = Uint8(std::lround((float(layer.alpha) / 255.0f) * global_alpha * 255.0f));
        if (final_alpha == 0)
            return;
        if (layer.kind == layer_kind::solid_black)
        {
            const SDL_Rect full{0, 0, m_screen_w, m_screen_h};
            SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(m_ren, 0, 0, 0, final_alpha);
            SDL_RenderFillRect(m_ren, &full);
            return;
        }
        if (layer.kind == layer_kind::solid_white)
        {
            const SDL_Rect full{0, 0, m_screen_w, m_screen_h};
            SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(m_ren, 255, 255, 255, final_alpha);
            SDL_RenderFillRect(m_ren, &full);
            return;
        }
        if (layer.kind == layer_kind::solid_yellow)
        {
            const SDL_Rect full{0, 0, m_screen_w, m_screen_h};
            SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(m_ren, 255, 220, 0, final_alpha);
            SDL_RenderFillRect(m_ren, &full);
            return;
        }
        if (layer.kind == layer_kind::solid_color)
        {
            const SDL_Rect full{0, 0, m_screen_w, m_screen_h};
            SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(m_ren, layer.mod_r, layer.mod_g, layer.mod_b, final_alpha);
            SDL_RenderFillRect(m_ren, &full);
            return;
        }
        if (layer.kind == layer_kind::texture && layer.tex)
        {
            int tex_w = 0;
            int tex_h = 0;
            SDL_QueryTexture(layer.tex, nullptr, nullptr, &tex_w, &tex_h);
            const SDL_Rect dst = compute_dst_rect(tex_w, tex_h);
            SDL_SetTextureBlendMode(layer.tex, layer.blend_mode);
            SDL_SetTextureColorMod(layer.tex, layer.mod_r, layer.mod_g, layer.mod_b);
            SDL_SetTextureAlphaMod(layer.tex, final_alpha);
            SDL_RenderCopy(m_ren, layer.tex, nullptr, &dst);
            SDL_SetTextureBlendMode(layer.tex, SDL_BLENDMODE_BLEND);
        }
    }
    void bg_engine::render()
    {
        if (!m_ren)
            return;
        if (!m_transitioning)
        {
            render_slot_map(m_front_slots, 1.0f);
            return;
        }
        switch (m_trans_type)
        {
        case transition_type::fade_through_black:
        {
            if (m_trans_alpha < 0.5f)
            {
                render_slot_map(m_front_slots, 1.0f);
                const Uint8 black_a = Uint8(std::lround((m_trans_alpha * 2.0f) * 255.0f));
                SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
                SDL_SetRenderDrawColor(m_ren, 0, 0, 0, black_a);
                const SDL_Rect full{0, 0, m_screen_w, m_screen_h};
                SDL_RenderFillRect(m_ren, &full);
            }
            else
            {
                render_slot_map(m_back_slots, 1.0f);
                const Uint8 black_a = Uint8(std::lround((1.0f - (m_trans_alpha - 0.5f) * 2.0f) * 255.0f));
                SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
                SDL_SetRenderDrawColor(m_ren, 0, 0, 0, black_a);
                const SDL_Rect full{0, 0, m_screen_w, m_screen_h};
                SDL_RenderFillRect(m_ren, &full);
            }
            break;
        }
        case transition_type::wipe_horizontal:
            render_wipe_transition(true);
            break;
        case transition_type::wipe_vertical:
            render_wipe_transition(false);
            break;
        case transition_type::pixel_dissolve:
            render_pixel_dissolve();
            break;
        case transition_type::crossfade:
        case transition_type::auto_from_id:
        default:
        {
            render_slot_map(m_front_slots, 1.0f);
            render_slot_map(m_back_slots, m_trans_alpha);
            break;
        }
        }
    }
} // namespace umi::graphics
