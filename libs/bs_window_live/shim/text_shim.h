#pragma once
/* CoreText TrueType RGBA8 rasterizer and CoreGraphics PNG writer for bs_window_live. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BS_TEXT_STYLE_BOLD = 1u << 0,
    BS_TEXT_STYLE_MONO = 1u << 1,
    BS_TEXT_STYLE_SEMIBOLD = 1u << 2,
    BS_TEXT_STYLE_MEDIUM = 1u << 3,
    BS_TEXT_ALIGN_MASK = 3u << 4,
    BS_TEXT_ALIGN_LEFT = 0u << 4,
    BS_TEXT_ALIGN_CENTER = 1u << 4,
    BS_TEXT_ALIGN_RIGHT = 2u << 4,
    BS_TEXT_VALIGN_MIDDLE = 1u << 6,
};

void bs_win_shim_set_error(const char *msg);

int32_t bs_win_measure_text_rgba(
    const uint8_t *text,
    size_t text_len,
    double font_size,
    uint32_t style_flags,
    double *out_advance,
    double *out_height);

int32_t bs_win_draw_text_rgba(
    uint8_t *rgba,
    size_t rgba_len,
    uint32_t width,
    uint32_t height,
    uint32_t stride,
    const uint8_t *text,
    size_t text_len,
    double x,
    double y,
    double font_size,
    uint32_t style_flags,
    uint32_t color_rgba,
    double *out_advance);

int32_t bs_write_png_rgba(
    const uint8_t *path,
    size_t path_len,
    const uint8_t *rgba,
    size_t rgba_len,
    uint32_t width,
    uint32_t height,
    uint32_t stride);

int32_t bs_win_bake_sdf_atlas_r8(
    uint8_t *out_r8,
    size_t out_len,
    uint32_t atlas_w,
    uint32_t atlas_h,
    uint32_t cell_px,
    uint32_t grid_cols,
    double font_size,
    double spread_px,
    uint32_t *out_populated);

#ifdef __cplusplus
}
#endif
