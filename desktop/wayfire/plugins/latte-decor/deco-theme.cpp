#include "deco-theme.hpp"
#include <wayfire/core.hpp>
#include <wayfire/opengl.hpp>
#include <wayfire/plugins/common/cairo-util.hpp>
#include <algorithm>
#include <cassert>
#include <cmath>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace wf
{
namespace decor
{
namespace
{
constexpr double TITLEBAR_CORNER_RADIUS = 20.0;
constexpr double TITLE_FONT_SIZE_LOGICAL = 14.0;
constexpr double BUTTON_DOT_DIAMETER = 14.0;

bool color_near(const wf::color_t& a, const wf::color_t& b, double eps = 0.01)
{
    return std::fabs(a.r - b.r) < eps &&
           std::fabs(a.g - b.g) < eps &&
           std::fabs(a.b - b.b) < eps &&
           std::fabs(a.a - b.a) < eps;
}

bool is_wayfire_default_color(const wf::color_t& c, bool active)
{
    if (c.a <= 1e-3)
    {
        return true;
    }

    if (active)
    {
        const wf::color_t stock_active{
            0x22 / 255.0, 0x22 / 255.0, 0x22 / 255.0, 0xAA / 255.0
        };
        return color_near(c, stock_active);
    }

    const wf::color_t stock_inactive_aa{
        0x33 / 255.0, 0x33 / 255.0, 0x33 / 255.0, 0xAA / 255.0
    };
    const wf::color_t stock_inactive_dd{
        0x33 / 255.0, 0x33 / 255.0, 0x33 / 255.0, 0xDD / 255.0
    };
    return color_near(c, stock_inactive_aa) || color_near(c, stock_inactive_dd);
}

wf::color_t resolve_glass_color(const wf::color_t& configured, bool active)
{
    if (!is_wayfire_default_color(configured, active))
    {
        return configured;
    }

    if (active)
    {
        // Translucent sky-glass between Theme.qml glassWindow (#DEF6FAFF) and glassPanel (#82F4F8FF)
        return {245.0 / 255.0, 249.0 / 255.0, 255.0 / 255.0, 0.80};
    }

    // More transparent when inactive (near glassPanel #82F4F8FF)
    return {244.0 / 255.0, 248.0 / 255.0, 255.0 / 255.0, 0.55};
}

void trace_top_rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r)
{
    r = std::max(0.0, std::min({r, w / 2.0, h}));
    cairo_new_sub_path(cr);
    cairo_move_to(cr, x, y + h);
    cairo_line_to(cr, x, y + r);
    if (r > 0.0)
    {
        cairo_arc(cr, x + r, y + r, r, M_PI, 1.5 * M_PI);
    }
    cairo_line_to(cr, x + w - r, y);
    if (r > 0.0)
    {
        cairo_arc(cr, x + w - r, y + r, r, 1.5 * M_PI, 2.0 * M_PI);
    }
    cairo_line_to(cr, x + w, y + h);
    cairo_close_path(cr);
}

cairo_surface_t *create_titlebar_background_surface(int width, int height,
    double scale, const wf::color_t& base, bool active)
{
    int tex_w = std::max(1, static_cast<int>(std::lround(width * scale)));
    int tex_h = std::max(1, static_cast<int>(std::lround(height * scale)));

    auto surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, tex_w, tex_h);
    auto cr = cairo_create(surface);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    cairo_scale(cr, static_cast<double>(tex_w) / width,
        static_cast<double>(tex_h) / height);

    const double w = static_cast<double>(width);
    const double h = static_cast<double>(height);
    const double r = std::min({TITLEBAR_CORNER_RADIUS, w / 2.0, h});

    // Clip to top-rounded, bottom-square titlebar shape
    trace_top_rounded_rect(cr, 0.0, 0.0, w, h, r);
    cairo_save(cr);
    cairo_clip(cr);

    // Subtle vertical frosted glass gradient
    cairo_pattern_t *grad = cairo_pattern_create_linear(0.0, 0.0, 0.0, h);
    double top_alpha = std::clamp(base.a + (active ? 0.04 : 0.02), 0.0, 1.0);
    double bot_alpha = std::clamp(base.a - (active ? 0.03 : 0.02), 0.0, 1.0);
    double top_r = std::clamp(base.r + 0.015, 0.0, 1.0);
    double top_g = std::clamp(base.g + 0.01, 0.0, 1.0);
    double top_b = std::clamp(base.b, 0.0, 1.0);
    cairo_pattern_add_color_stop_rgba(grad, 0.0, top_r, top_g, top_b, top_alpha);
    cairo_pattern_add_color_stop_rgba(grad, 1.0, base.r, base.g, base.b, bot_alpha);
    cairo_set_source(cr, grad);
    cairo_paint(cr);
    cairo_pattern_destroy(grad);

    // Subtle outer glass rim (Theme.qml edgeSubtle) + inner top specular highlight (edgeBright)
    if (h >= 3.0 && w >= 3.0)
    {
        double outer_r = std::max(0.0, r - 0.5);
        trace_top_rounded_rect(cr, 0.5, 0.5, w - 1.0, h, outer_r);
        cairo_set_line_width(cr, 1.0);
        cairo_set_source_rgba(cr, 120.0 / 255.0, 158.0 / 255.0, 196.0 / 255.0,
            active ? 0.24 : 0.14);
        cairo_stroke(cr);

        double inner_r = std::max(0.0, r - 1.5);
        cairo_new_sub_path(cr);
        cairo_move_to(cr, 1.5, h);
        cairo_line_to(cr, 1.5, 1.5 + inner_r);
        if (inner_r > 0.0)
        {
            cairo_arc(cr, 1.5 + inner_r, 1.5 + inner_r, inner_r, M_PI, 1.5 * M_PI);
        }
        cairo_line_to(cr, w - 1.5 - inner_r, 1.5);
        if (inner_r > 0.0)
        {
            cairo_arc(cr, w - 1.5 - inner_r, 1.5 + inner_r, inner_r, 1.5 * M_PI, 2.0 * M_PI);
        }
        cairo_line_to(cr, w - 1.5, h);
        cairo_set_line_width(cr, 1.0);
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, active ? 0.52 : 0.28);
        cairo_stroke(cr);
    }

    // Subtle bottom hairline separating titlebar from client content (Theme.qml divider)
    if (h >= 1.0)
    {
        cairo_move_to(cr, 0.0, h - 0.5);
        cairo_line_to(cr, w, h - 0.5);
        cairo_set_line_width(cr, 1.0);
        cairo_set_source_rgba(cr, 48.0 / 255.0, 78.0 / 255.0, 112.0 / 255.0,
            active ? 0.13 : 0.08);
        cairo_stroke(cr);
    }

    cairo_restore(cr);
    cairo_destroy(cr);
    return surface;
}
}

/** Create a new theme with the default parameters */
decoration_theme_t::decoration_theme_t()
{}

/** @return The available height for displaying the title */
int decoration_theme_t::get_title_height() const
{
    return title_height;
}

/** @return The available border for resizing */
int decoration_theme_t::get_border_size() const
{
    return border_size;
}

/** @return The available border for resizing */
void decoration_theme_t::set_buttons(button_type_t flags)
{
    button_flags = flags;
}

/**
 * Fill the given rectangle with the background color(s).
 *
 * @param fb The target framebuffer, must have been bound already
 * @param rectangle The rectangle to redraw.
 * @param scissor The GL scissor rectangle to use.
 * @param active Whether to use active or inactive colors
 */
void decoration_theme_t::render_background(const wf::render_target_t& fb,
    wf::geometry_t rectangle, const wf::geometry_t& scissor, bool active) const
{
    if (rectangle.width <= 0 || rectangle.height <= 0)
    {
        return;
    }

    wf::color_t configured = active ? active_color : inactive_color;
    wf::color_t color = resolve_glass_color(configured, active);

    const double scale = fb.scale > 0.0 ? fb.scale : 1.0;
    const int title_h = get_title_height() + get_border_size();
    const int bg_h = title_h > 0 ? std::min(rectangle.height, title_h) : rectangle.height;
    wf::geometry_t title_rect{rectangle.x, rectangle.y, rectangle.width, bg_h};

    OpenGL::render_begin(fb);

    if (title_rect.width > 0 && title_rect.height > 0)
    {
        bool needs_rebuild = !bg_cache.valid ||
            bg_cache.width != title_rect.width ||
            bg_cache.height != title_rect.height ||
            std::fabs(bg_cache.scale - scale) > 1e-3 ||
            bg_cache.active != active ||
            !color_near(bg_cache.color, color, 1e-3);

        if (needs_rebuild)
        {
            auto surface = create_titlebar_background_surface(
                title_rect.width, title_rect.height, scale, color, active);
            cairo_surface_upload_to_texture(surface, bg_cache.tex);
            cairo_surface_destroy(surface);

            bg_cache.width  = title_rect.width;
            bg_cache.height = title_rect.height;
            bg_cache.scale  = scale;
            bg_cache.active = active;
            bg_cache.color  = color;
            bg_cache.valid  = true;
        }

        fb.logic_scissor(scissor);
        OpenGL::render_texture(bg_cache.tex.tex, fb, title_rect, {1, 1, 1, 1},
            OpenGL::TEXTURE_TRANSFORM_INVERT_Y);
    }

    // If border_size > 0, also fill the remaining side/bottom border area below the titlebar
    if (get_border_size() > 0 && rectangle.height > bg_h)
    {
        wf::geometry_t border_rect{
            rectangle.x,
            rectangle.y + bg_h,
            rectangle.width,
            rectangle.height - bg_h,
        };
        fb.logic_scissor(scissor);
        OpenGL::render_rectangle(border_rect, color, fb.get_orthographic_projection());
    }

    OpenGL::render_end();
}

/**
 * Render the given text on a cairo_surface_t with the given size.
 * The caller is responsible for freeing the memory afterwards.
 */
cairo_surface_t*decoration_theme_t::render_text(std::string text,
    int width, int height, bool active, double scale) const
{
    const auto format = CAIRO_FORMAT_ARGB32;
    if (width <= 0 || height <= 0)
    {
        return cairo_image_surface_create(format, std::max(1, width), std::max(1, height));
    }

    auto surface = cairo_image_surface_create(format, width, height);
    auto cr = cairo_create(surface);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    const double effective_scale = scale > 0.0 ? scale : 1.0;
    const double font_size = std::min(TITLE_FONT_SIZE_LOGICAL * effective_scale,
        height * 0.7);

    std::string font_name = (std::string)font;
    if (font_name.empty() || font_name == "serif" || font_name == "sans-serif")
    {
        font_name = "WenQuanYi Zen Hei";
    }

    PangoFontDescription *font_desc = pango_font_description_from_string(font_name.c_str());
    pango_font_description_set_absolute_size(font_desc, font_size * PANGO_SCALE);

    PangoLayout *layout = pango_cairo_create_layout(cr);
    pango_layout_set_font_description(layout, font_desc);
    pango_layout_set_text(layout, text.c_str(), text.size());
    pango_layout_set_single_paragraph_mode(layout, TRUE);

    const double pad_x = std::min(12.0 * effective_scale, width * 0.15);
    const int avail_w = std::max(1, static_cast<int>(std::floor(width - 2.0 * pad_x)));
    pango_layout_set_width(layout, avail_w * PANGO_SCALE);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);

    int text_w = 0;
    int text_h = 0;
    pango_layout_get_pixel_size(layout, &text_w, &text_h);
    const double draw_y = std::floor((height - text_h) / 2.0);

    if (active)
    {
        // #16263B (Theme.qml ink)
        cairo_set_source_rgba(cr, 22.0 / 255.0, 38.0 / 255.0, 59.0 / 255.0, 1.0);
    } else
    {
        // #5C738F (Theme.qml muted)
        cairo_set_source_rgba(cr, 92.0 / 255.0, 115.0 / 255.0, 143.0 / 255.0, 1.0);
    }

    cairo_move_to(cr, pad_x, draw_y);
    pango_cairo_show_layout(cr, layout);

    pango_font_description_free(font_desc);
    g_object_unref(layout);
    cairo_destroy(cr);

    return surface;
}

cairo_surface_t*decoration_theme_t::get_button_surface(button_type_t button,
    const button_state_t& state) const
{
    const double scale = state.scale > 0.0 ? state.scale : 1.0;
    const double logical_w = std::max(1.0, state.width);
    const double logical_h = std::max(1.0, state.height);
    const int tex_w = std::max(1, static_cast<int>(std::lround(logical_w * scale)));
    const int tex_h = std::max(1, static_cast<int>(std::lround(logical_h * scale)));

    cairo_surface_t *button_surface = cairo_image_surface_create(
        CAIRO_FORMAT_ARGB32, tex_w, tex_h);

    auto cr = cairo_create(button_surface);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    /* Clear the button background */
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    cairo_scale(cr, static_cast<double>(tex_w) / logical_w,
        static_cast<double>(tex_h) / logical_h);

    const double cx = logical_w / 2.0;
    const double cy = logical_h / 2.0;

    // Pressed animation progress [0, 1] and hover progress [0, 1]
    const double press_t = std::clamp(-state.hover_progress / 0.7, 0.0, 1.0);
    const double hover_t = std::clamp(state.hover_progress, 0.0, 1.0);
    const double press_scale = 1.0 - 0.10 * press_t;
    const double darken = 1.0 - 0.14 * press_t;

    const double max_dot = std::min(logical_w, logical_h) - 2.0;
    const double dot_diameter = std::min(BUTTON_DOT_DIAMETER, std::max(6.0, max_dot));
    const double dot_radius = (dot_diameter / 2.0) * press_scale;
    const double border_w = std::max(0.5, state.border);

    wf::color_t fill_color{200.0 / 255.0, 200.0 / 255.0, 200.0 / 255.0, 1.0};
    wf::color_t border_color{176.0 / 255.0, 176.0 / 255.0, 176.0 / 255.0, 1.0};

    if (state.active)
    {
        switch (button)
        {
          case BUTTON_CLOSE:
            // #FF5F57 fill, #E0443E border
            fill_color   = {255.0 / 255.0, 95.0 / 255.0, 87.0 / 255.0, 1.0};
            border_color = {224.0 / 255.0, 68.0 / 255.0, 62.0 / 255.0, 1.0};
            break;

          case BUTTON_MINIMIZE:
            // #FEBC2E fill, #D89E24 border
            fill_color   = {254.0 / 255.0, 188.0 / 255.0, 46.0 / 255.0, 1.0};
            border_color = {216.0 / 255.0, 158.0 / 255.0, 36.0 / 255.0, 1.0};
            break;

          case BUTTON_TOGGLE_MAXIMIZE:
            // #28C840 fill, #1AAB29 border
            fill_color   = {40.0 / 255.0, 200.0 / 255.0, 64.0 / 255.0, 1.0};
            border_color = {26.0 / 255.0, 171.0 / 255.0, 41.0 / 255.0, 1.0};
            break;

          default:
            assert(false);
        }
    }

    // Draw the macOS dot fill
    cairo_set_source_rgba(cr,
        fill_color.r * darken,
        fill_color.g * darken,
        fill_color.b * darken,
        fill_color.a);
    cairo_arc(cr, cx, cy, dot_radius, 0.0, 2.0 * M_PI);
    cairo_fill(cr);

    // Draw the 1px inset dot border
    cairo_set_line_width(cr, border_w);
    cairo_set_source_rgba(cr,
        border_color.r * darken,
        border_color.g * darken,
        border_color.b * darken,
        border_color.a);
    cairo_arc(cr, cx, cy, std::max(0.5, dot_radius - 0.5 * border_w), 0.0, 2.0 * M_PI);
    cairo_stroke(cr);

    // Draw dark symbol only when active and hovered/pressed (inactive never shows symbols)
    const double symbol_t = state.active
        ? ((state.pressed || (state.hovered && press_t > 0.0)) ? 1.0 : hover_t)
        : 0.0;

    if (symbol_t > 1e-3)
    {
        // Symbol color rgba(58, 29, 20, 0.53), ~10px bold weight
        cairo_set_source_rgba(cr,
            58.0 / 255.0,
            29.0 / 255.0,
            20.0 / 255.0,
            0.53 * symbol_t);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_width(cr, 1.6 * press_scale);

        switch (button)
        {
          case BUTTON_CLOSE:
          {
              const double d = 2.8 * press_scale;
              cairo_move_to(cr, cx - d, cy - d);
              cairo_line_to(cr, cx + d, cy + d);
              cairo_move_to(cr, cx + d, cy - d);
              cairo_line_to(cr, cx - d, cy + d);
              cairo_stroke(cr);
              break;
          }

          case BUTTON_MINIMIZE:
          {
              const double d = 3.4 * press_scale;
              cairo_move_to(cr, cx - d, cy);
              cairo_line_to(cr, cx + d, cy);
              cairo_stroke(cr);
              break;
          }

          case BUTTON_TOGGLE_MAXIMIZE:
          {
              const double d = 3.2 * press_scale;
              cairo_move_to(cr, cx - d, cy);
              cairo_line_to(cr, cx + d, cy);
              cairo_move_to(cr, cx, cy - d);
              cairo_line_to(cr, cx, cy + d);
              cairo_stroke(cr);
              break;
          }

          default:
            assert(false);
        }
    }

    cairo_destroy(cr);

    return button_surface;
}
}
}
