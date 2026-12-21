#include "graphics/bg/bg.h"
#include "platform/include/filesystem.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <sstream>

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

namespace stdfs = std::filesystem;

namespace umi::graphics
{

    bg_engine::~bg_engine()
    {
        shutdown();
    }

    void bg_engine::render_slot(int slot_order)
    {
        if (!m_ren)
            return;
        if (!m_transitioning)
        {
            if (auto it = m_front_slots.find(slot_order); it != m_front_slots.end())
                draw_layer(it->second, 1.0f);
            return;
        }
        if (auto it = m_front_slots.find(slot_order); it != m_front_slots.end())
            draw_layer(it->second, 1.0f - m_trans_alpha);
        if (auto it = m_back_slots.find(slot_order); it != m_back_slots.end())
            draw_layer(it->second, m_trans_alpha);
    }

    std::string bg_engine::normalize_dir(std::string dir)
    {
        std::replace(dir.begin(), dir.end(), '\\', '/');
        if (!dir.empty() && dir.back() != '/')
            dir.push_back('/');
        return dir;
    }

    SDL_Texture *bg_engine::load_or_get_mask_texture(const std::string &mask_image)
    {
        if (!m_ren || mask_image.empty())
            return nullptr;

        if (auto it = m_mask_cache.find(mask_image); it != m_mask_cache.end())
            return it->second;

        std::string found_path = resolve_bg_path(mask_image);
        if (found_path.empty())
        {
            const std::string extra_dirs[] = {
                m_base_dir + "effect/",
                m_base_dir + "effect/1080p/",
                m_base_dir + "picture/",
                m_base_dir + "picture/1080p/"};
            static const char *exts[] = {".png", ".jpg", ".bmp", ".webp"};
            for (const auto &d : extra_dirs)
            {
                if (!stdfs::exists(d))
                    continue;
                for (const char *ext : exts)
                {
                    stdfs::path p = stdfs::path(d) / (mask_image + ext);
                    if (stdfs::exists(p))
                    {
                        found_path = p.string();
                        break;
                    }
                }
                if (!found_path.empty())
                    break;
            }
        }

        if (found_path.empty())
        {
            SDL_Log("bg_engine: MISSING mask image '%s'", mask_image.c_str());
            return nullptr;
        }

        int w = 0, h = 0, comp = 0;
        unsigned char *data = stbi_load(found_path.c_str(), &w, &h, &comp, 4);
        if (!data)
            return nullptr;

        // Convert the black and white mask to the alpha channel (white color + brightness in A)
        // If the PNG already has transparency, multiply the brightness by the original alpha
        const size_t total = size_t(w) * size_t(h);
        for (size_t i = 0; i < total; ++i)
        {
            const uint8_t r = data[i * 4 + 0];
            const uint8_t g = data[i * 4 + 1];
            const uint8_t b = data[i * 4 + 2];
            const uint8_t a = data[i * 4 + 3];
            const uint8_t luma = uint8_t((int(r) * 77 + int(g) * 150 + int(b) * 29) >> 8);
            const uint8_t final_a = uint8_t((int(luma) * int(a)) / 255);
            data[i * 4 + 0] = 255;
            data[i * 4 + 1] = 255;
            data[i * 4 + 2] = 255;
            data[i * 4 + 3] = final_a;
        }

        SDL_Texture *tex = SDL_CreateTexture(m_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
        if (tex)
        {
            SDL_UpdateTexture(tex, nullptr, data, w * 4);
            SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);

            // We multiply only the alpha channel of the target buffer by the alpha of the mask, without touching the RGB
            SDL_BlendMode mask_bm = SDL_ComposeCustomBlendMode(
                SDL_BLENDFACTOR_ZERO,
                SDL_BLENDFACTOR_ONE,
                SDL_BLENDOPERATION_ADD,
                SDL_BLENDFACTOR_ZERO,
                SDL_BLENDFACTOR_SRC_ALPHA,
                SDL_BLENDOPERATION_ADD);
            SDL_SetTextureBlendMode(tex, mask_bm);
            m_mask_cache.emplace(mask_image, tex);
        }
        stbi_image_free(data);
        return tex;
    }

    bool bg_engine::load_bg(const std::string &slot, const std::string &image_id)
    {
        if (image_id == "black" || image_id == "white")
        {
            load_bg_file(slot, image_id, "");
            return true;
        }

        const std::string resolved = resolve_bg_path(image_id);
        if (resolved.empty())
            return false;

        // we check the title of the picture through stbi_info: if there is an alpha channel and the size is smaller than the screen, it is a sprite
        int w = 0, h = 0, comp = 0;
        if (stbi_info(resolved.c_str(), &w, &h, &comp))
        {
            std::string stem = stdfs::path(resolved).stem().string();
            for (char &ch : stem)
                ch = (char)std::tolower((unsigned char)ch);

            const bool is_picture_layer = (m_pivots.find(stem) != m_pivots.end());
            const bool is_sprite_like = !is_picture_layer && (comp == 4) && (w < 1920 || h < 1080);
            if (is_sprite_like)
                return false;
        }

        load_bg_file(slot, image_id, resolved);
        return true;
    }

    void bg_engine::set_set_mask(int set_id, const std::string &mask_id, const std::string &mask_image)
    {
        SDL_Texture *mtex = load_or_get_mask_texture(mask_image);
        if (!mtex)
            return;
        m_set_masks[set_id] = set_mask_info{mask_id, mtex};
    }

    void bg_engine::clear_mask_by_id(const std::string &mask_id)
    {
        for (auto it = m_set_masks.begin(); it != m_set_masks.end();)
        {
            if (it->second.mask_id == mask_id)
                it = m_set_masks.erase(it);
            else
                ++it;
        }
    }

    void bg_engine::clear_set_mask(int set_id)
    {
        m_set_masks.erase(set_id);
    }

    void bg_engine::set_set_x(int set_id, float x)
    {
        const int min_ord = set_id * 1000;
        const int max_ord = min_ord + 999;
        for (auto &kv : m_back_slots)
            if (kv.first >= min_ord && kv.first <= max_ord)
                kv.second.xpos = x;
        for (auto &kv : m_front_slots)
            if (kv.first >= min_ord && kv.first <= max_ord)
                kv.second.xpos = x;
    }

    void bg_engine::set_set_y(int set_id, float y)
    {
        const int min_ord = set_id * 1000;
        const int max_ord = min_ord + 999;
        for (auto &kv : m_back_slots)
            if (kv.first >= min_ord && kv.first <= max_ord)
                kv.second.ypos = y;
        for (auto &kv : m_front_slots)
            if (kv.first >= min_ord && kv.first <= max_ord)
                kv.second.ypos = y;
    }

    void bg_engine::set_set_alpha(int set_id, uint8_t alpha)
    {
        const int min_ord = set_id * 1000;
        const int max_ord = min_ord + 999;
        for (auto &kv : m_back_slots)
            if (kv.first >= min_ord && kv.first <= max_ord)
                kv.second.alpha = alpha;
        for (auto &kv : m_front_slots)
            if (kv.first >= min_ord && kv.first <= max_ord)
                kv.second.alpha = alpha;
    }

    SDL_Texture *bg_engine::get_or_create_gray_texture(SDL_Texture *src_tex)
    {
        if (!m_ren || !src_tex)
            return nullptr;
        if (auto it = m_gray_cache.find(src_tex); it != m_gray_cache.end())
            return it->second;

        // Find source file path in m_cache
        std::string src_path;
        for (const auto &kv : m_cache)
        {
            if (kv.second == src_tex)
            {
                src_path = kv.first;
                break;
            }
        }
        if (src_path.empty())
            return nullptr;

        int w = 0, h = 0, comp = 0;
        unsigned char *data = stbi_load(src_path.c_str(), &w, &h, &comp, 4);
        if (!data)
            return nullptr;

        const size_t total = size_t(w) * size_t(h);
        for (size_t i = 0; i < total; ++i)
        {
            const uint8_t r = data[i * 4 + 0];
            const uint8_t g = data[i * 4 + 1];
            const uint8_t b = data[i * 4 + 2];
            const uint8_t y = uint8_t((int(r) * 77 + int(g) * 150 + int(b) * 29) >> 8);
            data[i * 4 + 0] = y;
            data[i * 4 + 1] = y;
            data[i * 4 + 2] = y;
        }

        SDL_Texture *gtex = SDL_CreateTexture(m_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
        if (gtex)
        {
            SDL_UpdateTexture(gtex, nullptr, data, w * 4);
            SDL_SetTextureBlendMode(gtex, SDL_BLENDMODE_BLEND);
            SDL_SetTextureScaleMode(gtex, SDL_ScaleModeLinear);
            m_gray_cache.emplace(src_tex, gtex);
        }
        stbi_image_free(data);
        return gtex;
    }

    int bg_engine::parse_slot_order(const std::string &slot)
    {
        if (slot.empty())
            return 0;

        if (std::all_of(slot.begin(), slot.end(), [](unsigned char c) { return std::isdigit(c); }))
            return std::atoi(slot.c_str());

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

    bool bg_engine::load_default_pivots(const std::filesystem::path &default_cfg_path)
    {
        auto bin = umi::fs::read_binary(default_cfg_path);
        if (!bin || bin->empty())
            return false;

        std::string content;
        const auto &bytes = *bin;
        if (bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE)
        {
            content.reserve(bytes.size() / 2);
            for (size_t i = 2; i + 1 < bytes.size(); i += 2)
            {
                char16_t ch = static_cast<char16_t>(bytes[i] | (bytes[i + 1] << 8));
                if (ch < 0x80)
                    content.push_back(static_cast<char>(ch));
            }
        }
        else
        {
            size_t offset = (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) ? 3 : 0;
            content.assign(reinterpret_cast<const char *>(bytes.data() + offset), bytes.size() - offset);
        }

        auto trim_ws = [](std::string_view sv) -> std::string
        {
            size_t a = 0;
            while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a])))
                ++a;
            size_t b = sv.size();
            while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1])))
                --b;
            return std::string(sv.substr(a, b - a));
        };

        auto unquote = [&](std::string_view sv) -> std::string
        {
            std::string s = trim_ws(sv);
            if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
                return s.substr(1, s.size() - 2);
            return s;
        };

        auto to_lower = [](std::string s) -> std::string
        {
            for (char &c : s)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };

        m_pivots.clear();
        bool in_picture_section = false;
        std::istringstream iss(content);
        std::string line;

        while (std::getline(iss, line))
        {
            const size_t semi = line.find(';');
            if (semi != std::string::npos)
                line.erase(semi);

            const std::string clean = trim_ws(line);
            if (clean.empty())
                continue;

            if (clean.front() == '[' && clean.back() == ']')
            {
                const std::string sec = to_lower(trim_ws(std::string_view(clean).substr(1, clean.size() - 2)));
                in_picture_section = (sec == "picture" || sec == "bg");
                continue;
            }

            if (!in_picture_section)
                continue;

            const size_t eq = clean.find('=');
            if (eq == std::string::npos)
                continue;

            const std::string raw_key = to_lower(unquote(std::string_view(clean).substr(0, eq)));
            const std::string raw_val = unquote(std::string_view(clean).substr(eq + 1));
            if (raw_key.empty() || raw_val.empty())
                continue;

            const float val = std::strtof(raw_val.c_str(), nullptr);
            if (raw_key.size() > 5 && raw_key.ends_with("_left"))
            {
                const std::string img_key = raw_key.substr(0, raw_key.size() - 5);
                auto &p = m_pivots[img_key];
                p.left = val;
                p.has_left = true;
            }
            else if (raw_key.size() > 4 && raw_key.ends_with("_top"))
            {
                const std::string img_key = raw_key.substr(0, raw_key.size() - 4);
                auto &p = m_pivots[img_key];
                p.top = val;
                p.has_top = true;
            }
        }

        SDL_Log("bg_engine: loaded %llu picture pivots from '%s'",
                (unsigned long long)m_pivots.size(), default_cfg_path.filename().string().c_str());

        return !m_pivots.empty();
    }

    void bg_engine::shutdown()
    {
        if (m_back_target)
        {
            SDL_DestroyTexture(m_back_target);
            m_back_target = nullptr;
            m_target_w = 0;
            m_target_h = 0;
        }

        if (m_set_compose_target)
        {
            SDL_DestroyTexture(m_set_compose_target);
            m_set_compose_target = nullptr;
        }

        clear_cache();
        m_front_slots.clear();
        m_back_slots.clear();
        m_slot_order.clear();
        m_gray_cache.clear();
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

        for (auto &kv : m_mask_cache)
        {
            if (kv.second)
                SDL_DestroyTexture(kv.second);
        }

        m_cache.clear();
        m_mask_cache.clear();
        m_set_masks.clear();
        m_gray_cache.clear();
        m_gc.clear();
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

    void bg_engine::set_slot_x(const std::string &slot, float x, int duration_ms)
    {
        const int order = parse_slot_order(slot);
        const uint64_t now = SDL_GetTicks64();
        auto apply = [&](std::map<int, bg_layer> &map)
        {
            auto it = map.find(order);
            if (it == map.end())
                return;
            if (duration_ms <= 0)
            {
                it->second.xpos = x;
                it->second.x_target = x;
                it->second.x_animating = false;
            }
            else
            {
                it->second.x_start = it->second.xpos;
                it->second.x_target = x;
                it->second.x_start_ms = now;
                it->second.x_dur_ms = uint32_t(duration_ms);
                it->second.x_animating = true;
            }
        };
        apply(m_back_slots);
        apply(m_front_slots);
    }

    void bg_engine::set_slot_y(const std::string &slot, float y, int duration_ms)
    {
        const int order = parse_slot_order(slot);
        const uint64_t now = SDL_GetTicks64();
        auto apply = [&](std::map<int, bg_layer> &map)
        {
            auto it = map.find(order);
            if (it == map.end())
                return;
            if (duration_ms <= 0)
            {
                it->second.ypos = y;
                it->second.y_target = y;
                it->second.y_animating = false;
            }
            else
            {
                it->second.y_start = it->second.ypos;
                it->second.y_target = y;
                it->second.y_start_ms = now;
                it->second.y_dur_ms = uint32_t(duration_ms);
                it->second.y_animating = true;
            }
        };
        apply(m_back_slots);
        apply(m_front_slots);
    }

    void bg_engine::set_slot_scale_x(const std::string &slot, float scale_percent)
    {
        const int order = parse_slot_order(slot);
        const float s = scale_percent / 100.0f;
        if (auto it = m_back_slots.find(order); it != m_back_slots.end())
            it->second.scale_x = s;
        if (auto it = m_front_slots.find(order); it != m_front_slots.end())
            it->second.scale_x = s;
    }

    void bg_engine::set_slot_scale_y(const std::string &slot, float scale_percent)
    {
        const int order = parse_slot_order(slot);
        const float s = scale_percent / 100.0f;
        if (auto it = m_back_slots.find(order); it != m_back_slots.end())
            it->second.scale_y = s;
        if (auto it = m_front_slots.find(order); it != m_front_slots.end())
            it->second.scale_y = s;
    }

    void bg_engine::set_slot_rot(const std::string &slot, double deg, int duration_ms)
    {
        const int order = parse_slot_order(slot);
        const uint64_t now = SDL_GetTicks64();

        auto apply = [&](std::map<int, bg_layer> &map)
        {
            auto it = map.find(order);
            if (it == map.end())
                return;
            if (duration_ms <= 0)
            {
                it->second.rot = deg;
                it->second.rot_target = deg;
                it->second.angular_vel = 0.0;
                it->second.rot_animating = false;
            }
            else
            {
                it->second.rot_start = it->second.rot;
                it->second.rot_target = deg;
                it->second.angular_vel = (deg - it->second.rot_start) / double(duration_ms);
                it->second.rot_start_ms = now;
                it->second.rot_dur_ms = uint32_t(duration_ms);
                it->second.rot_animating = true;
            }
        };
        apply(m_back_slots);
        apply(m_front_slots);
    }

    void bg_engine::evict_bg(const std::string &image_id)
    {
        const std::string path = resolve_bg_path(image_id);
        if (path.empty())
            return;
        auto it = m_cache.find(path);
        if (it == m_cache.end())
            return;

        // check whether the texture is still hanging in active or draft slots
        for (const auto &kv : m_front_slots)
            if (kv.second.tex == it->second)
                return;
        for (const auto &kv : m_back_slots)
            if (kv.second.tex == it->second)
                return;

        if (it->second)
            SDL_DestroyTexture(it->second);
        m_gc.remove(path);
        m_cache.erase(it);
    }

    float bg_engine::get_slot_x(const std::string &slot) const
    {
        const int order = parse_slot_order(slot);
        if (auto it = m_back_slots.find(order); it != m_back_slots.end())
            return it->second.xpos;
        if (auto it = m_front_slots.find(order); it != m_front_slots.end())
            return it->second.xpos;
        return 0.0f;
    }
    float bg_engine::get_slot_y(const std::string &slot) const
    {
        const int order = parse_slot_order(slot);
        if (auto it = m_back_slots.find(order); it != m_back_slots.end())
            return it->second.ypos;
        if (auto it = m_front_slots.find(order); it != m_front_slots.end())
            return it->second.ypos;
        return 0.0f;
    }
    float bg_engine::get_slot_scale_x(const std::string &slot) const
    {
        const int order = parse_slot_order(slot);
        if (auto it = m_back_slots.find(order); it != m_back_slots.end())
            return it->second.scale_x * 100.0f;
        if (auto it = m_front_slots.find(order); it != m_front_slots.end())
            return it->second.scale_x * 100.0f;
        return 100.0f;
    }
    float bg_engine::get_slot_scale_y(const std::string &slot) const
    {
        const int order = parse_slot_order(slot);
        if (auto it = m_back_slots.find(order); it != m_back_slots.end())
            return it->second.scale_y * 100.0f;
        if (auto it = m_front_slots.find(order); it != m_front_slots.end())
            return it->second.scale_y * 100.0f;
        return 100.0f;
    }
    uint8_t bg_engine::get_slot_alpha(const std::string &slot) const
    {
        const int order = parse_slot_order(slot);
        if (auto it = m_back_slots.find(order); it != m_back_slots.end())
            return it->second.alpha;
        if (auto it = m_front_slots.find(order); it != m_front_slots.end())
            return it->second.alpha;
        return 255;
    }
    double bg_engine::get_slot_rot(const std::string &slot) const
    {
        const int order = parse_slot_order(slot);
        if (auto it = m_back_slots.find(order); it != m_back_slots.end())
            return it->second.rot;
        if (auto it = m_front_slots.find(order); it != m_front_slots.end())
            return it->second.rot;
        return 0.0;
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
        remove_slot_from_order(target_order);
        auto ref_it = std::find(m_slot_order.begin(), m_slot_order.end(), ref_order);
        m_slot_order.insert(ref_it, target_order);
    }
    std::string bg_engine::resolve_bg_path(const std::string &image_id) const
    {
        if (image_id.empty())
            return "";

        stdfs::path direct(image_id);
        if (direct.is_absolute() && stdfs::exists(direct))
            return direct.string();

        const std::string bg_root = m_base_dir + m_bg_subdir;
        const std::string candidates[6] = {
            bg_root + m_quality_dir,
            bg_root + "1080p/",
            bg_root + "720p/",
            bg_root + "480p/",
            bg_root,
            m_base_dir};

        static const char *exts[5] = {".png", ".jpg", ".jpeg", ".bmp", ".webp"};

        for (const std::string &dir : candidates)
        {
            if (dir.empty() || !stdfs::exists(dir))
                continue;

            if (image_id.find('.') != std::string::npos)
            {
                stdfs::path p = stdfs::path(dir) / image_id;
                if (stdfs::exists(p))
                    return p.string();
            }
            else
            {
                for (const char *ext : exts)
                {
                    stdfs::path p = stdfs::path(dir) / (image_id + ext);
                    if (stdfs::exists(p))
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
        {
            int tw = 0, th = 0;
            SDL_QueryTexture(it->second, nullptr, nullptr, &tw, &th);
            m_gc.touch(path, size_t(tw) * size_t(th) * 4, SDL_GetTicks64());
            return it->second;
        }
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
            SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);
            m_cache.emplace(path, tex);
            m_gc.touch(path, size_t(w) * size_t(h) * 4, SDL_GetTicks64());
        }
        stbi_image_free(data);
        return tex;
    }

    void bg_engine::load_bg_file(const std::string &slot, const std::string &image_id, const std::string &full_path)
    {
        const int order = parse_slot_order(slot);
        auto apply_pivot = [&](bg_layer &layer, SDL_Texture *t)
        {
            if (!t)
                return;

            int tw = 0, th = 0;
            SDL_QueryTexture(t, nullptr, nullptr, &tw, &th);
            // if the picture is full-screen (1920x1080 and larger) - ignore the pivot and draw on the entire screen
            if (tw >= 1920 && th >= 1080)
                return;

            std::string key = stdfs::path(image_id).stem().string();
            for (char &c : key)
                c = (char)std::tolower((unsigned char)c);

            if (auto it = m_pivots.find(key); it != m_pivots.end())
            {
                layer.pivot_x = it->second.left;
                layer.pivot_y = it->second.top;
                layer.has_pivot = true;
            }

        };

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
            apply_pivot(layer, tex);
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
    void bg_engine::clear_slot(const std::string &slot)
    {
        const int order = parse_slot_order(slot);
        m_back_slots.erase(order);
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
        auto apply = [&](std::map<int, bg_layer> &map)
        {
            auto it = map.find(order);
            if (it == map.end())
                return;
            if (r == 0 && g == 0 && b == 0)
            {
                it->second.grayscale = false;
                it->second.gray_tex = nullptr;
                it->second.mod_r = 255;
                it->second.mod_g = 255;
                it->second.mod_b = 255;
            }
            else if (r == g && g == b)
            {
                it->second.grayscale = true;
                it->second.gray_tex = get_or_create_gray_texture(it->second.tex);
                it->second.mod_r = 255;
                it->second.mod_g = 255;
                it->second.mod_b = 255;
            }
            else
            {
                it->second.grayscale = false;
                it->second.gray_tex = nullptr;
                it->second.mod_r = r;
                it->second.mod_g = g;
                it->second.mod_b = b;
            }
        };
        apply(m_back_slots);
        apply(m_front_slots);
    }

    transition_type bg_engine::resolve_transition_type(int effect_id, transition_type requested)
    {
        if (requested != transition_type::auto_from_id)
            return requested;
        if (effect_id == 24 || effect_id == 26 || effect_id == 42)
            return transition_type::fade_through_black;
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
            prune_unused_slot_order();
        }
        // if only the sprites of the characters changed, and the background layers remained the same, do not start the background fade
        if (are_slots_identical())
        {
            m_trans_alpha = 1.0f;
            return;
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
            prune_unused_slot_order();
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

        // we collect an ordered list of pairs (order, layer)
        std::vector<std::pair<int, const bg_layer *>> ordered;
        ordered.reserve(slots.size());
        for (int order : m_slot_order)
        {
            auto it = slots.find(order);
            if (it != slots.end())
                ordered.emplace_back(order, &it->second);
        }
        for (const auto &kv : slots)
        {
            if (std::find(m_slot_order.begin(), m_slot_order.end(), kv.first) == m_slot_order.end())
                ordered.emplace_back(kv.first, &kv.second);
        }

        // group the layers by set (set_id = order / 1000) and apply the mask if there is one
        int active_masked_set = -1;
        SDL_Texture *prev_target = nullptr;
        SDL_Rect prev_vp{};

        auto flush_masked_set = [&]()
        {
            if (active_masked_set < 0 || !m_set_compose_target)
                return;

            auto mit = m_set_masks.find(active_masked_set);
            if (mit != m_set_masks.end() && mit->second.mask_tex)
            {
                SDL_RenderCopy(m_ren, mit->second.mask_tex, nullptr, nullptr);
            }

            SDL_SetRenderTarget(m_ren, prev_target);
            SDL_RenderSetViewport(m_ren, &prev_vp);

            SDL_SetTextureAlphaMod(m_set_compose_target, 255);
            SDL_RenderCopy(m_ren, m_set_compose_target, nullptr, nullptr);
            active_masked_set = -1;
        };

        for (const auto &[order, layer_ptr] : ordered)
        {
            if (order == 3 && layer_ptr->kind == layer_kind::solid_black && has_lower_texture)
                continue;

            const int set_id = order / 1000;
            const bool is_masked = (set_id > 0 && m_set_masks.find(set_id) != m_set_masks.end());

            if (is_masked && active_masked_set != set_id)
            {
                flush_masked_set();

                if (!m_set_compose_target || m_target_w != m_screen_w || m_target_h != m_screen_h)
                {
                    if (m_set_compose_target)
                        SDL_DestroyTexture(m_set_compose_target);
                    m_set_compose_target = SDL_CreateTexture(
                        m_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, m_screen_w, m_screen_h);
                    if (m_set_compose_target)
                        SDL_SetTextureBlendMode(m_set_compose_target, SDL_BLENDMODE_BLEND);
                }

                if (m_set_compose_target)
                {
                    prev_target = SDL_GetRenderTarget(m_ren);
                    SDL_RenderGetViewport(m_ren, &prev_vp);

                    SDL_SetRenderTarget(m_ren, m_set_compose_target);
                    SDL_RenderSetViewport(m_ren, nullptr);
                    SDL_SetRenderDrawColor(m_ren, 0, 0, 0, 0);
                    SDL_RenderClear(m_ren);
                    active_masked_set = set_id;
                }
            }
            else if (!is_masked && active_masked_set >= 0)
            {
                flush_masked_set();
            }

            draw_layer(*layer_ptr, global_alpha);
        }

        flush_masked_set();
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
    void bg_engine::prune_unused_slot_order()
    {
        m_slot_order.erase(
            std::remove_if(m_slot_order.begin(), m_slot_order.end(),
                           [this](int ord)
                           {
                               return m_front_slots.find(ord) == m_front_slots.end() &&
                                      m_back_slots.find(ord) == m_back_slots.end();
                           }),
            m_slot_order.end());
    }

    bool bg_engine::are_slots_identical() const
    {
        if (m_front_slots.size() != m_back_slots.size())
            return false;

        auto it1 = m_front_slots.begin();
        auto it2 = m_back_slots.begin();
        for (; it1 != m_front_slots.end(); ++it1, ++it2)
        {
            if (it1->first != it2->first)
                return false;
            const bg_layer &a = it1->second;
            const bg_layer &b = it2->second;
            if (a.kind != b.kind || a.tex != b.tex || a.alpha != b.alpha ||
                a.visible != b.visible || a.blend_mode != b.blend_mode ||
                a.mod_r != b.mod_r || a.mod_g != b.mod_g || a.mod_b != b.mod_b ||
                a.xpos != b.xpos || a.ypos != b.ypos ||
                a.scale_x != b.scale_x || a.scale_y != b.scale_y || a.rot != b.rot)
            {
                return false;
            }
        }
        return true;
    }

    void bg_engine::finish_transition()
    {
        if (!m_transitioning)
            return;
        m_front_slots = m_back_slots;
        m_transitioning = false;
        m_trans_alpha = 1.0f;
        prune_unused_slot_order();
    }

    void bg_engine::update()
    {
        const uint64_t now = SDL_GetTicks64();
        for (auto &kv : m_front_slots)
        {
            bg_layer &layer = kv.second;

            if (layer.rot_animating)
            {
                const uint64_t el = (now >= layer.rot_start_ms) ? (now - layer.rot_start_ms) : 0;
                if (el >= layer.rot_dur_ms)
                {
                    layer.rot = layer.rot_target;
                    layer.angular_vel = 0.0;
                    layer.rot_animating = false;
                }
                else
                {
                    layer.rot = layer.rot_start + layer.angular_vel * double(el);
                }
            }
            if (layer.x_animating)
            {
                const uint64_t el = (now >= layer.x_start_ms) ? (now - layer.x_start_ms) : 0;
                if (el >= layer.x_dur_ms)
                {
                    layer.xpos = layer.x_target;
                    layer.x_animating = false;
                }
                else
                {
                    layer.xpos = layer.x_start + (layer.x_target - layer.x_start) * (float(el) / float(layer.x_dur_ms));
                }
            }
            if (layer.y_animating)
            {
                const uint64_t el = (now >= layer.y_start_ms) ? (now - layer.y_start_ms) : 0;
                if (el >= layer.y_dur_ms)
                {
                    layer.ypos = layer.y_target;
                    layer.y_animating = false;
                }
                else
                {
                    layer.ypos = layer.y_start + (layer.y_target - layer.y_start) * (float(el) / float(layer.y_dur_ms));
                }
            }
        }

        if (!m_transitioning && now - m_last_gc_ms >= BG_TIME_OF_MEM_UPDATE)
        {
            m_last_gc_ms = now;
            m_gc.collect(
                now,
                [this](const std::string &path) -> bool
                {
                    auto cit = m_cache.find(path);
                    if (cit == m_cache.end())
                        return false;
                    SDL_Texture *t = cit->second;
                    for (const auto &kv : m_front_slots)
                        if (kv.second.tex == t)
                            return true;
                    for (const auto &kv : m_back_slots)
                        if (kv.second.tex == t)
                            return true;
                    return false;
                },
                                [this](const std::string &path)
                {
                auto cit = m_cache.find(path);
                if (cit != m_cache.end())
                {
                    SDL_Texture *t = cit->second;
                    if (auto git = m_gray_cache.find(t); git != m_gray_cache.end())
                    {
                        if (git->second)
                            SDL_DestroyTexture(git->second);
                        m_gray_cache.erase(git);
                    }
                    if (t)
                        SDL_DestroyTexture(t);
                    m_cache.erase(cit);
                }
            });
        }

        
        const uint64_t elapsed = (now >= m_trans_start) ? (now - m_trans_start) : 0;
        if (!m_transitioning) return;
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
    SDL_FRect bg_engine::compute_layer_rect_f(const bg_layer &layer, int tex_w, int tex_h) const
    {
        const float sx = float(m_screen_w) / 1920.0f;
        const float sy = float(m_screen_h) / 1080.0f;

        const float aspect = (tex_h > 0) ? (float(tex_w) / float(tex_h)) : 1.777f;
        const bool is_long_panorama = (tex_w >= 1920 && tex_h >= 1080) && (aspect < 1.55f || aspect > 1.95f);

        if (is_long_panorama)
        {
            const float w = float(tex_w) * layer.scale_x * sx;
            const float h = float(tex_h) * layer.scale_y * sy;
            const float x = layer.xpos * sx;
            const float y = layer.ypos * sy;
            return SDL_FRect{x, y, w, h};
        }

        if (layer.has_pivot)
        {
            const float w = float(tex_w) * layer.scale_x * sx;
            const float h = float(tex_h) * layer.scale_y * sy;
            const float x = (layer.xpos + layer.pivot_x * layer.scale_x) * sx;
            const float y = (layer.ypos + layer.pivot_y * layer.scale_y) * sy;
            return SDL_FRect{x, y, w, h};
        }

        const SDL_Rect base = compute_dst_rect(tex_w, tex_h);
        const float w = float(base.w) * layer.scale_x;
        const float h = float(base.h) * layer.scale_y;
        float cx = float(base.x) + float(base.w) * 0.5f + layer.xpos * sx;
        float cy = float(base.y) + float(base.h) * 0.5f + layer.ypos * sy;

        // do not allow the full-screen background (16:9) to go beyond the screen with black stripes around the edges
        if (!is_long_panorama && tex_w >= 1920 && tex_h >= 1080)
        {
            const float half_w = w * 0.5f;
            const float half_h = h * 0.5f;
            if (w >= float(m_screen_w))
                cx = std::clamp(cx, float(m_screen_w) - half_w, half_w);
            else
                cx = float(m_screen_w) * 0.5f;

            if (h >= float(m_screen_h))
                cy = std::clamp(cy, float(m_screen_h) - half_h, half_h);
            else
                cy = float(m_screen_h) * 0.5f;
        }

        return SDL_FRect{cx - w * 0.5f, cy - h * 0.5f, w, h};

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
            SDL_Texture *active_tex = (layer.grayscale && layer.gray_tex) ? layer.gray_tex : layer.tex;

            int tex_w = 0;
            int tex_h = 0;
            SDL_QueryTexture(active_tex, nullptr, nullptr, &tex_w, &tex_h);
            const SDL_FRect dst = compute_layer_rect_f(layer, tex_w, tex_h);
            const float sx = float(m_screen_w) / 1920.0f;
            const float sy = float(m_screen_h) / 1080.0f;
            const SDL_FPoint center = layer.has_pivot
                                          ? SDL_FPoint{-layer.pivot_x * layer.scale_x * sx, -layer.pivot_y * layer.scale_y * sy}
                                          : SDL_FPoint{dst.w * 0.5f, dst.h * 0.5f};

            SDL_SetTextureBlendMode(active_tex, layer.blend_mode);
            SDL_SetTextureColorMod(active_tex, layer.mod_r, layer.mod_g, layer.mod_b);
            SDL_SetTextureAlphaMod(active_tex, final_alpha);
            SDL_RenderCopyExF(m_ren, active_tex, nullptr, &dst, layer.rot, &center, SDL_FLIP_NONE);
            SDL_SetTextureBlendMode(active_tex, SDL_BLENDMODE_BLEND);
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

            if (!m_back_target || m_target_w != m_screen_w || m_target_h != m_screen_h)
            {
                if (m_back_target)
                    SDL_DestroyTexture(m_back_target);
                m_back_target = SDL_CreateTexture(
                    m_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, m_screen_w, m_screen_h);
                if (m_back_target)
                    SDL_SetTextureBlendMode(m_back_target, SDL_BLENDMODE_BLEND);
                m_target_w = m_screen_w;
                m_target_h = m_screen_h;
            }

            if (m_back_target)
            {
                SDL_Texture *prev_target = SDL_GetRenderTarget(m_ren);
                SDL_Rect prev_vp{};
                SDL_RenderGetViewport(m_ren, &prev_vp);

                SDL_SetRenderTarget(m_ren, m_back_target);
                SDL_RenderSetViewport(m_ren, nullptr);
                SDL_SetRenderDrawColor(m_ren, 0, 0, 0, 0);
                SDL_RenderClear(m_ren);

                render_slot_map(m_back_slots, 1.0f);

                SDL_SetRenderTarget(m_ren, prev_target);
                SDL_RenderSetViewport(m_ren, &prev_vp);

                const Uint8 a = Uint8(std::lround(std::clamp(m_trans_alpha, 0.0f, 1.0f) * 255.0f));
                SDL_SetTextureAlphaMod(m_back_target, a);
                SDL_RenderCopy(m_ren, m_back_target, nullptr, nullptr);
            }
            else
            {
                render_slot_map(m_back_slots, m_trans_alpha);
            }
            break;
        }
        }
    }
} // namespace umi::graphics
