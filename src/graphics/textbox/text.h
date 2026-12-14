#pragma once

#include <SDL2/SDL.h>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct stbtt_fontinfo;

namespace umi::graphics
{

    enum class text_color_id : uint8_t
    {
        white = 0,
        red = 1,    // Red truth
        blue = 2,   // Blue truth
        yellow = 3, // Gold truth / system highlight
        gray = 4    // Narration / secondary
    };

    enum class text_speed : uint16_t
    {
        instant = 0,
        fast = 15,
        normal = 30,
        slow = 65
    };

    class text_engine
    {
    public:
        static constexpr uint16_t k_size_default = 0;
        static constexpr uint16_t k_default_font_size = 28;
        static constexpr uint16_t k_min_font_size = 6;
        static constexpr uint16_t k_max_font_size = 256;

        text_engine();
        ~text_engine();

        text_engine(const text_engine &) = delete;
        text_engine &operator=(const text_engine &) = delete;

        bool init(SDL_Renderer *renderer, const std::string &ttf_path, uint16_t font_size = k_default_font_size);
        void shutdown();

        void set_font_size(uint16_t size);
        void set_line_spacing(float multiplier);
        void set_opacity(float opacity);
        void set_shadow(bool enabled, int offset_x = 2, int offset_y = 2, uint8_t alpha = 210);

        void print(
            const std::string &text,
            text_color_id color = text_color_id::white,
            uint16_t speed_ms = static_cast<uint16_t>(text_speed::normal),
            uint16_t font_size = k_size_default);

        void print(
            const std::string &text,
            SDL_Color color,
            uint16_t speed_ms = static_cast<uint16_t>(text_speed::normal),
            uint16_t font_size = k_size_default);

        void add_pause(int pause_ms);

        // Erases all text while keeping cursor position, wrap width, and default size
        void clear();

        // --- Cursor & Text Box ---
        void set_cursor(int x, int y);
        void set_wrap_width(int max_w);
        void set_box(int x, int y, int max_w);

        // Returns where the next character will be placed (useful for "press to continue" icon)
        SDL_Point get_cursor();

        // Frame Loop
        void update();
        void render();

        void skip();              // Reveal all staged text immediately
        bool is_finished() const; // True if all characters have been revealed

        // Click handler: if still typing, reveals all text and returns false
        // if already finished, returns true (ready to advance to next dialogue line).
        bool next();

    private:
        struct glyph_info
        {
            int index = 0;
            float advance = 0.0f;
            int page = -1;
            SDL_Rect src{0, 0, 0, 0};
            int xoff = 0;
            int yoff = 0;
        };

        struct size_metrics
        {
            float scale = 0.0f;
            float ascent = 0.0f;
            float descent = 0.0f;
            float gap = 0.0f;
        };

        struct atlas_page
        {
            SDL_Texture *tex = nullptr;
            int pen_x = 0;
            int pen_y = 0;
            int row_h = 0;
        };

        struct char_cell
        {
            uint32_t cp = 0;
            SDL_Color color{255, 255, 255, 255};
            uint16_t size = k_default_font_size;
            uint16_t delay = 0;
            float rx = 0.0f;
            int line = 0;
            int x = 0;
            int y = 0;
        };

        struct text_block
        {
            int x = 0;
            int y = 0;
            int max_w = 0;
            size_t first = 0;
        };

        static SDL_Color resolve_palette(text_color_id id);
        static uint16_t clamp_font_size(uint32_t size);
        static uint32_t decode_utf8_next(const std::string &s, size_t &i);

        const size_metrics &get_size_metrics(uint16_t size);
        const glyph_info &get_glyph(uint16_t size, uint32_t cp);
        bool create_atlas_page();
        bool alloc_atlas_rect(int w, int h, int &page, SDL_Rect &out);

        void compute_line_metrics(const size_metrics &sm, float &above, float &below) const;
        void ensure_layout();
        void layout_block(const text_block &b, size_t first, size_t last);

        void open_block();
        void tick(uint64_t now);

        SDL_Renderer *m_ren = nullptr;
        std::vector<unsigned char> m_font_blob;
        std::unique_ptr<stbtt_fontinfo> m_font;
        std::unordered_map<uint64_t, glyph_info> m_glyphs;
        std::unordered_map<uint16_t, size_metrics> m_sizes;
        std::vector<atlas_page> m_pages;

        std::vector<char_cell> m_cells;
        std::vector<text_block> m_blocks;
        bool m_block_open = false;

        int m_anchor_x = 10;
        int m_anchor_y = 10;
        int m_wrap_w = 1180;
        uint16_t m_default_size = k_default_font_size;
        float m_opacity = 1.0f;
        float m_line_spacing = 1.0f;
        uint16_t m_pending_pause_ms = 0;

        bool m_shadow_enabled = true;
        int m_shadow_off_x = 2;
        int m_shadow_off_y = 2;
        uint8_t m_shadow_alpha = 210;

        size_t m_visible = 0;
        uint64_t m_last_tick = 0;
        bool m_clock_on = false;

        bool m_layout_dirty = false;
        int m_end_x = 0;
        int m_end_y = 0;
    };

} // namespace umi::graphics
