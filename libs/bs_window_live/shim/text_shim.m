#include "text_shim.h"
#include "window_shim.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <pthread.h>

#define BS_TEXT_MAX_BYTES 1024u
#define BS_TEXT_MAX_DIM 4096u
#define BS_TEXT_MAX_BOX_W 4096
#define BS_TEXT_MAX_BOX_H 512
#define BS_TEXT_FONT_CACHE_CAP 64u
#define BS_PNG_MAX_DIM 16384u
#define BS_PNG_MAX_PATH_BYTES 4096u

typedef struct {
    bool used;
    uint32_t key_bits;
    uint32_t half_pt;
    CTFontRef font;
} BsFontEntry;

static pthread_mutex_t g_font_mu = PTHREAD_MUTEX_INITIALIZER;
static BsFontEntry g_font_cache[BS_TEXT_FONT_CACHE_CAP];
static uint32_t g_font_next = 0u;

static CTFontRef bs_create_system_ctfont(double font_size, uint32_t style_flags) {
    bool mono = (style_flags & BS_TEXT_STYLE_MONO) != 0u;
    NSFontWeight weight = NSFontWeightRegular;
    if ((style_flags & BS_TEXT_STYLE_BOLD) != 0u) {
        weight = NSFontWeightBold;
    } else if ((style_flags & BS_TEXT_STYLE_SEMIBOLD) != 0u) {
        weight = NSFontWeightSemibold;
    } else if ((style_flags & BS_TEXT_STYLE_MEDIUM) != 0u) {
        weight = NSFontWeightMedium;
    }
    NSFont *ns_font = mono
        ? [NSFont monospacedSystemFontOfSize:(CGFloat)font_size weight:weight]
        : [NSFont systemFontOfSize:(CGFloat)font_size weight:weight];
    if (ns_font != nil) {
        return (CTFontRef)CFRetain((__bridge CFTypeRef)ns_font);
    }
    CFStringRef fallback = mono
        ? (((style_flags & (BS_TEXT_STYLE_BOLD | BS_TEXT_STYLE_SEMIBOLD)) != 0u)
            ? CFSTR("Menlo-Bold")
            : CFSTR("Menlo-Regular"))
        : CFSTR("HelveticaNeue");
    return CTFontCreateWithName(fallback, (CGFloat)font_size, NULL);
}

static CTFontRef bs_retain_cached_font(double font_size, uint32_t style_flags) {
    uint32_t key_bits = style_flags & (BS_TEXT_STYLE_BOLD | BS_TEXT_STYLE_MONO | BS_TEXT_STYLE_SEMIBOLD | BS_TEXT_STYLE_MEDIUM);
    uint32_t half_pt = (uint32_t)llround(font_size * 2.0);
    pthread_mutex_lock(&g_font_mu);
    for (uint32_t i = 0u; i < BS_TEXT_FONT_CACHE_CAP; i++) {
        if (g_font_cache[i].used &&
            g_font_cache[i].key_bits == key_bits &&
            g_font_cache[i].half_pt == half_pt &&
            g_font_cache[i].font != NULL) {
            CTFontRef f = (CTFontRef)CFRetain(g_font_cache[i].font);
            pthread_mutex_unlock(&g_font_mu);
            return f;
        }
    }
    pthread_mutex_unlock(&g_font_mu);

    CTFontRef created = bs_create_system_ctfont((double)half_pt * 0.5, key_bits);
    if (created == NULL) {
        return NULL;
    }
    pthread_mutex_lock(&g_font_mu);
    uint32_t slot = g_font_next % BS_TEXT_FONT_CACHE_CAP;
    g_font_next++;
    if (g_font_cache[slot].used && g_font_cache[slot].font != NULL) {
        CFRelease(g_font_cache[slot].font);
    }
    g_font_cache[slot].used = true;
    g_font_cache[slot].key_bits = key_bits;
    g_font_cache[slot].half_pt = half_pt;
    g_font_cache[slot].font = (CTFontRef)CFRetain(created);
    pthread_mutex_unlock(&g_font_mu);
    return created;
}

static CTLineRef bs_make_line(
    const uint8_t *text,
    size_t text_len,
    CTFontRef font,
    CGColorRef fg_color,
    double *out_advance,
    double *out_ascent,
    double *out_descent) {
    NSString *ns_str = [[NSString alloc] initWithBytes:text
                                                length:(NSUInteger)text_len
                                              encoding:NSUTF8StringEncoding];
    if (ns_str == nil) {
        ns_str = [[NSString alloc] initWithBytes:text
                                          length:(NSUInteger)text_len
                                        encoding:NSISOLatin1StringEncoding];
    }
    if (ns_str == nil) {
        return NULL;
    }
    NSDictionary *attrs = @{
        (__bridge id)kCTFontAttributeName: (__bridge id)font,
        (__bridge id)kCTForegroundColorAttributeName: (__bridge id)fg_color,
    };
    NSAttributedString *attr = [[NSAttributedString alloc] initWithString:ns_str attributes:attrs];
    CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)attr);
    if (line == NULL) {
        return NULL;
    }
    CGFloat ascent = 0.0;
    CGFloat descent = 0.0;
    CGFloat leading = 0.0;
    double adv = CTLineGetTypographicBounds(line, &ascent, &descent, &leading);
    if (out_advance != NULL) *out_advance = adv;
    if (out_ascent != NULL) *out_ascent = (double)ascent;
    if (out_descent != NULL) *out_descent = (double)descent;
    return line;
}

static uint8_t bs_clamp_u8(double v) {
    if (v <= 0.0) return 0u;
    if (v >= 255.0) return 255u;
    return (uint8_t)(v + 0.5);
}

int32_t bs_win_measure_text_rgba(
    const uint8_t *text,
    size_t text_len,
    double font_size,
    uint32_t style_flags,
    double *out_advance,
    double *out_height) {
    if (out_advance == NULL || out_height == NULL) {
        bs_win_shim_set_error("measure_text output pointer is null");
        return BS_WIN_ERR_INVALID;
    }
    *out_advance = 0.0;
    *out_height = 0.0;
    if (!isfinite(font_size) || font_size < 4.0 || font_size > 256.0) {
        bs_win_shim_set_error("text font_size out of range (4..=256)");
        return BS_WIN_ERR_RANGE;
    }
    if (text_len > BS_TEXT_MAX_BYTES) {
        bs_win_shim_set_error("text length exceeds max 1024 bytes");
        return BS_WIN_ERR_RANGE;
    }
    if (text_len == 0u || text == NULL) {
        return BS_WIN_OK;
    }
    @autoreleasepool {
        CTFontRef font = bs_retain_cached_font(font_size, style_flags);
        if (font == NULL) {
            bs_win_shim_set_error("failed to create CoreText font");
            return BS_WIN_ERR_OS;
        }
        CGColorRef white = CGColorCreateGenericGray(1.0, 1.0);
        double adv = 0.0, asc = 0.0, desc = 0.0;
        CTLineRef line = bs_make_line(text, text_len, font, white, &adv, &asc, &desc);
        CGColorRelease(white);
        CFRelease(font);
        if (line == NULL) {
            bs_win_shim_set_error("failed to create CTLine");
            return BS_WIN_ERR_OS;
        }
        CFRelease(line);
        *out_advance = adv;
        *out_height = asc + desc;
    }
    return BS_WIN_OK;
}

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
    double *out_advance) {
    if (out_advance != NULL) *out_advance = 0.0;
    if (rgba == NULL || width == 0u || height == 0u ||
        width > BS_TEXT_MAX_DIM || height > BS_TEXT_MAX_DIM) {
        bs_win_shim_set_error("invalid RGBA buffer dimensions for text draw");
        return BS_WIN_ERR_INVALID;
    }
    if ((uint64_t)stride < (uint64_t)width * 4u ||
        (uint64_t)stride * (uint64_t)height > (uint64_t)rgba_len) {
        bs_win_shim_set_error("RGBA buffer stride or length too small");
        return BS_WIN_ERR_RANGE;
    }
    if (!isfinite(x) || !isfinite(y) || !isfinite(font_size) ||
        font_size < 4.0 || font_size > 256.0) {
        bs_win_shim_set_error("text coordinates or font_size out of range");
        return BS_WIN_ERR_RANGE;
    }
    if (text_len > BS_TEXT_MAX_BYTES) {
        bs_win_shim_set_error("text length exceeds max 1024 bytes");
        return BS_WIN_ERR_RANGE;
    }
    if (text_len == 0u || text == NULL) {
        return BS_WIN_OK;
    }

    @autoreleasepool {
        CTFontRef font = bs_retain_cached_font(font_size, style_flags);
        if (font == NULL) {
            bs_win_shim_set_error("failed to create CoreText font");
            return BS_WIN_ERR_OS;
        }
        CGColorRef white = CGColorCreateGenericGray(1.0, 1.0);
        double adv = 0.0, asc = 0.0, desc = 0.0;
        CTLineRef line = bs_make_line(text, text_len, font, white, &adv, &asc, &desc);
        CGColorRelease(white);
        CFRelease(font);
        if (line == NULL) {
            bs_win_shim_set_error("failed to create CTLine");
            return BS_WIN_ERR_OS;
        }
        if (out_advance != NULL) *out_advance = adv;

        CGRect img_bounds = CTLineGetImageBounds(line, NULL);
        int pad = (int)ceil(font_size * 0.22) + 3;
        double min_x = fmin(0.0, (double)img_bounds.origin.x);
        double max_x = fmax(adv, (double)CGRectGetMaxX(img_bounds));
        double min_y = fmin(-desc, (double)img_bounds.origin.y);
        double max_y = fmax(asc, (double)CGRectGetMaxY(img_bounds));
        int bw = (int)ceil(max_x - min_x) + pad * 2;
        int bh = (int)ceil(max_y - min_y) + pad * 2;
        if (bw <= 0 || bh <= 0) {
            CFRelease(line);
            return BS_WIN_OK;
        }
        if (bw > BS_TEXT_MAX_BOX_W) bw = BS_TEXT_MAX_BOX_W;
        if (bh > BS_TEXT_MAX_BOX_H) bh = BS_TEXT_MAX_BOX_H;

        size_t mask_bytes = (size_t)bw * (size_t)bh;
        uint8_t *mask = (uint8_t *)calloc(mask_bytes, 1u);
        if (mask == NULL) {
            CFRelease(line);
            bs_win_shim_set_error("failed to allocate CoreText mask buffer");
            return BS_WIN_ERR_OS;
        }

        CGColorSpaceRef gray_cs = CGColorSpaceCreateDeviceGray();
        CGContextRef ctx = CGBitmapContextCreate(
            mask, (size_t)bw, (size_t)bh, 8u, (size_t)bw, gray_cs,
            (CGBitmapInfo)kCGImageAlphaNone);
        CGColorSpaceRelease(gray_cs);
        if (ctx == NULL) {
            free(mask);
            CFRelease(line);
            bs_win_shim_set_error("failed to create CoreGraphics grayscale context");
            return BS_WIN_ERR_OS;
        }

        CGContextSetAllowsAntialiasing(ctx, true);
        CGContextSetShouldAntialias(ctx, true);
        CGContextSetAllowsFontSmoothing(ctx, false);
        CGContextSetShouldSmoothFonts(ctx, false);
        CGContextSetAllowsFontSubpixelPositioning(ctx, true);
        CGContextSetShouldSubpixelPositionFonts(ctx, true);
        CGContextSetTextDrawingMode(ctx, kCGTextFill);

        double origin_in_mask_x = (double)pad - min_x;
        double origin_in_mask_y = (double)pad - min_y;
        CGContextSetTextPosition(ctx, (CGFloat)origin_in_mask_x, (CGFloat)origin_in_mask_y);
        CTLineDraw(line, ctx);
        CGContextRelease(ctx);
        CFRelease(line);

        uint32_t align = style_flags & BS_TEXT_ALIGN_MASK;
        double dst_origin_x = x;
        if (align == BS_TEXT_ALIGN_CENTER) {
            dst_origin_x = x - adv * 0.5;
        } else if (align == BS_TEXT_ALIGN_RIGHT) {
            dst_origin_x = x - adv;
        }
        double dst_baseline_y = ((style_flags & BS_TEXT_VALIGN_MIDDLE) != 0u)
            ? (y + (asc - desc) * 0.5)
            : (y + asc);
        int64_t base_dst_x = (int64_t)llround(dst_origin_x - origin_in_mask_x);
        int64_t base_dst_y = (int64_t)llround(dst_baseline_y - ((double)bh - origin_in_mask_y));

        double sr_c = (double)((color_rgba >> 24) & 0xFFu);
        double sg_c = (double)((color_rgba >> 16) & 0xFFu);
        double sb_c = (double)((color_rgba >> 8) & 0xFFu);
        double sa_c = (double)(color_rgba & 0xFFu) / 255.0;

        int64_t w_i = (int64_t)width;
        int64_t h_i = (int64_t)height;
        for (int my = 0; my < bh; my++) {
            int64_t dy = base_dst_y + (int64_t)my;
            if (dy < 0 || dy >= h_i) continue;
            uint8_t *dst_row = rgba + (size_t)dy * (size_t)stride;
            const uint8_t *mask_row = mask + (size_t)my * (size_t)bw;
            for (int mx = 0; mx < bw; mx++) {
                uint8_t cov_u8 = mask_row[mx];
                if (cov_u8 == 0u) continue;
                int64_t dx = base_dst_x + (int64_t)mx;
                if (dx < 0 || dx >= w_i) continue;
                double sa = sa_c * ((double)cov_u8 / 255.0);
                if (sa <= 0.0005) continue;
                uint8_t *p = dst_row + (size_t)dx * 4u;
                if (sa >= 0.9995) {
                    p[0] = (uint8_t)((color_rgba >> 24) & 0xFFu);
                    p[1] = (uint8_t)((color_rgba >> 16) & 0xFFu);
                    p[2] = (uint8_t)((color_rgba >> 8) & 0xFFu);
                    p[3] = 255u;
                } else {
                    double inv_sa = 1.0 - sa;
                    double da = (double)p[3] / 255.0;
                    double out_a = sa + da * inv_sa;
                    if (out_a <= 0.0005) continue;
                    double w_dst = da * inv_sa;
                    p[0] = bs_clamp_u8((sr_c * sa + (double)p[0] * w_dst) / out_a);
                    p[1] = bs_clamp_u8((sg_c * sa + (double)p[1] * w_dst) / out_a);
                    p[2] = bs_clamp_u8((sb_c * sa + (double)p[2] * w_dst) / out_a);
                    p[3] = bs_clamp_u8(out_a * 255.0);
                }
            }
        }
        free(mask);
    }
    return BS_WIN_OK;
}

int32_t bs_write_png_rgba(
    const uint8_t *path,
    size_t path_len,
    const uint8_t *rgba,
    size_t rgba_len,
    uint32_t width,
    uint32_t height,
    uint32_t stride) {
    if (path == NULL || path_len == 0u || path_len > BS_PNG_MAX_PATH_BYTES) {
        bs_win_shim_set_error("PNG path length out of bounds (1..=4096)");
        return BS_WIN_ERR_INVALID;
    }
    for (size_t i = 0u; i < path_len; i++) {
        if (path[i] == 0u) {
            bs_win_shim_set_error("PNG path contains NUL byte");
            return BS_WIN_ERR_INVALID;
        }
    }
    if (rgba == NULL || width == 0u || height == 0u ||
        width > BS_PNG_MAX_DIM || height > BS_PNG_MAX_DIM) {
        bs_win_shim_set_error("invalid PNG dimensions");
        return BS_WIN_ERR_RANGE;
    }
    if ((uint64_t)stride < (uint64_t)width * 4u ||
        (uint64_t)stride * (uint64_t)height > (uint64_t)rgba_len) {
        bs_win_shim_set_error("PNG pixel buffer stride or length too small");
        return BS_WIN_ERR_RANGE;
    }

    @autoreleasepool {
        NSString *ns_path = [[NSString alloc] initWithBytes:path
                                                     length:(NSUInteger)path_len
                                                   encoding:NSUTF8StringEncoding];
        if (ns_path == nil || ns_path.length == 0u) {
            bs_win_shim_set_error("PNG path is not valid UTF-8");
            return BS_WIN_ERR_INVALID;
        }
        size_t total = (size_t)stride * (size_t)height;
        CFDataRef cf_data = CFDataCreate(NULL, rgba, (CFIndex)total);
        if (cf_data == NULL) {
            bs_win_shim_set_error("failed to copy RGBA data for PNG");
            return BS_WIN_ERR_OS;
        }
        CGDataProviderRef provider = CGDataProviderCreateWithCFData(cf_data);
        CFRelease(cf_data);
        if (provider == NULL) {
            bs_win_shim_set_error("failed to create CGDataProvider");
            return BS_WIN_ERR_OS;
        }
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (cs == NULL) {
            cs = CGColorSpaceCreateDeviceRGB();
        }
        CGBitmapInfo info = (CGBitmapInfo)(kCGBitmapByteOrder32Big | kCGImageAlphaLast);
        CGImageRef img = CGImageCreate(
            (size_t)width, (size_t)height, 8u, 32u, (size_t)stride,
            cs, info, provider, NULL, false, kCGRenderingIntentDefault);
        CGColorSpaceRelease(cs);
        CGDataProviderRelease(provider);
        if (img == NULL) {
            bs_win_shim_set_error("failed to create CGImage for PNG");
            return BS_WIN_ERR_OS;
        }
        NSURL *url = [NSURL fileURLWithPath:ns_path isDirectory:NO];
        CFStringRef png_uti = (__bridge CFStringRef)UTTypePNG.identifier;
        CGImageDestinationRef dest = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, png_uti, 1u, NULL);
        if (dest == NULL) {
            CGImageRelease(img);
            bs_win_shim_set_error("failed to create CGImageDestination for PNG");
            return BS_WIN_ERR_OS;
        }
        CGImageDestinationAddImage(dest, img, NULL);
        bool ok = CGImageDestinationFinalize(dest);
        CFRelease(dest);
        CGImageRelease(img);
        if (!ok) {
            bs_win_shim_set_error("CGImageDestinationFinalize failed writing PNG");
            return BS_WIN_ERR_OS;
        }
    }
    return BS_WIN_OK;
}

static void bs_edt_1d(const double *f, uint32_t n, double *d, int32_t *v, double *z) {
    int32_t k = 0;
    v[0] = 0;
    z[0] = -1e20;
    z[1] = 1e20;
    for (uint32_t q = 1u; q < n; q++) {
        double fq = f[q] + (double)q * (double)q;
        double s = 0.0;
        for (;;) {
            int32_t r = v[k];
            double fr = f[r] + (double)r * (double)r;
            s = (fq - fr) / (2.0 * ((double)q - (double)r));
            if (s > z[k]) break;
            k--;
        }
        k++;
        v[k] = (int32_t)q;
        z[k] = s;
        z[k + 1] = 1e20;
    }
    k = 0;
    for (uint32_t q = 0u; q < n; q++) {
        while (z[k + 1] < (double)q) k++;
        double dx = (double)q - (double)v[k];
        d[q] = dx * dx + f[v[k]];
    }
}

static void bs_edt_2d(double *grid, uint32_t w, uint32_t h, double *f_buf, double *d_buf, int32_t *v_idx, double *z_pos) {
    for (uint32_t x = 0u; x < w; x++) {
        for (uint32_t y = 0u; y < h; y++) {
            f_buf[y] = grid[(size_t)y * (size_t)w + (size_t)x];
        }
        bs_edt_1d(f_buf, h, d_buf, v_idx, z_pos);
        for (uint32_t y = 0u; y < h; y++) {
            grid[(size_t)y * (size_t)w + (size_t)x] = d_buf[y];
        }
    }
    for (uint32_t y = 0u; y < h; y++) {
        double *row = grid + (size_t)y * (size_t)w;
        bs_edt_1d(row, w, d_buf, v_idx, z_pos);
        memcpy(row, d_buf, (size_t)w * sizeof(double));
    }
}

int32_t bs_win_bake_sdf_atlas_r8(
    uint8_t *out_r8,
    size_t out_len,
    uint32_t atlas_w,
    uint32_t atlas_h,
    uint32_t cell_px,
    uint32_t grid_cols,
    double font_size,
    double spread_px,
    uint32_t *out_populated) {
    if (out_populated != NULL) *out_populated = 0u;
    if (out_r8 == NULL || atlas_w == 0u || atlas_h == 0u || atlas_w > 2048u || atlas_h > 2048u) {
        bs_win_shim_set_error("invalid SDF atlas dimensions");
        return BS_WIN_ERR_INVALID;
    }
    if ((uint64_t)atlas_w * (uint64_t)atlas_h > (uint64_t)out_len) {
        bs_win_shim_set_error("SDF atlas output buffer too small");
        return BS_WIN_ERR_RANGE;
    }
    if (cell_px < 8u || cell_px > 128u || grid_cols == 0u || grid_cols > 64u) {
        bs_win_shim_set_error("SDF atlas cell or grid size out of range");
        return BS_WIN_ERR_RANGE;
    }
    const uint32_t ascii_count = 95u;
    uint32_t grid_rows = (ascii_count + grid_cols - 1u) / grid_cols;
    if ((uint64_t)grid_cols * (uint64_t)cell_px > (uint64_t)atlas_w ||
        (uint64_t)grid_rows * (uint64_t)cell_px > (uint64_t)atlas_h) {
        bs_win_shim_set_error("SDF atlas grid exceeds texture bounds");
        return BS_WIN_ERR_RANGE;
    }
    if (!isfinite(font_size) || font_size < 4.0 || font_size > 128.0 ||
        !isfinite(spread_px) || spread_px < 1.0 || spread_px > 32.0) {
        bs_win_shim_set_error("SDF atlas font_size or spread_px out of range");
        return BS_WIN_ERR_RANGE;
    }

    memset(out_r8, 0, (size_t)atlas_w * (size_t)atlas_h);
    const uint32_t ss = 4u;
    uint32_t sw = cell_px * ss;
    uint32_t sh = cell_px * ss;
    size_t s_count = (size_t)sw * (size_t)sh;
    int32_t rc = BS_WIN_OK;
    uint32_t populated = 0u;

    uint8_t *mask = (uint8_t *)calloc(s_count, 1u);
    double *d_in = (double *)malloc(s_count * sizeof(double));
    double *d_out = (double *)malloc(s_count * sizeof(double));
    double *f_buf = (double *)malloc((size_t)sw * sizeof(double));
    double *d_buf = (double *)malloc((size_t)sw * sizeof(double));
    int32_t *v_idx = (int32_t *)malloc((size_t)sw * sizeof(int32_t));
    double *z_pos = (double *)malloc(((size_t)sw + 1u) * sizeof(double));
    if (mask == NULL || d_in == NULL || d_out == NULL ||
        f_buf == NULL || d_buf == NULL || v_idx == NULL || z_pos == NULL) {
        free(mask); free(d_in); free(d_out);
        free(f_buf); free(d_buf); free(v_idx); free(z_pos);
        bs_win_shim_set_error("failed to allocate SDF atlas scratch buffers");
        return BS_WIN_ERR_OS;
    }

    @autoreleasepool {
        CTFontRef font = bs_retain_cached_font(font_size * (double)ss, BS_TEXT_STYLE_MONO | BS_TEXT_STYLE_MEDIUM);
        if (font == NULL) {
            bs_win_shim_set_error("failed to create CoreText monospace font for SDF atlas");
            rc = BS_WIN_ERR_OS;
        } else {
            CGColorSpaceRef gray_cs = CGColorSpaceCreateDeviceGray();
            CGContextRef ctx = CGBitmapContextCreate(
                mask, (size_t)sw, (size_t)sh, 8u, (size_t)sw, gray_cs,
                (CGBitmapInfo)kCGImageAlphaNone);
            CGColorSpaceRelease(gray_cs);
            CGColorRef white = CGColorCreateGenericGray(1.0, 1.0);
            if (ctx == NULL || white == NULL) {
                if (ctx != NULL) CGContextRelease(ctx);
                if (white != NULL) CGColorRelease(white);
                CFRelease(font);
                bs_win_shim_set_error("failed to create CoreGraphics context for SDF atlas");
                rc = BS_WIN_ERR_OS;
            } else {
                CGContextSetAllowsAntialiasing(ctx, true);
                CGContextSetShouldAntialias(ctx, true);
                CGContextSetAllowsFontSmoothing(ctx, false);
                CGContextSetShouldSmoothFonts(ctx, false);
                CGContextSetAllowsFontSubpixelPositioning(ctx, true);
                CGContextSetShouldSubpixelPositionFonts(ctx, true);
                CGContextSetTextDrawingMode(ctx, kCGTextFill);
                double asc = (double)CTFontGetAscent(font);
                double desc = (double)CTFontGetDescent(font);
                double baseline_y = ((double)sh - (asc - desc)) * 0.5;
                double inf = (double)(sw * sw + sh * sh + 16u);
                for (uint32_t slot = 0u; slot < ascii_count; slot++) {
                    if (slot == 0u) {
                        populated++;
                        continue;
                    }
                    uint8_t ch = (uint8_t)(32u + slot);
                    memset(mask, 0, s_count);
                    double adv = 0.0;
                    CTLineRef line = bs_make_line(&ch, 1u, font, white, &adv, NULL, NULL);
                    if (line == NULL) {
                        continue;
                    }
                    double ox = ((double)sw - adv) * 0.5;
                    CGContextSetTextPosition(ctx, (CGFloat)ox, (CGFloat)baseline_y);
                    CTLineDraw(line, ctx);
                    CFRelease(line);

                    bool any_on = false;
                    bool any_off = false;
                    for (size_t p = 0u; p < s_count; p++) {
                        bool inside = mask[p] >= 128u;
                        if (inside) any_on = true;
                        else any_off = true;
                        d_out[p] = inside ? 0.0 : inf;
                        d_in[p] = inside ? inf : 0.0;
                    }
                    if (!any_on || !any_off) {
                        continue;
                    }
                    bs_edt_2d(d_out, sw, sh, f_buf, d_buf, v_idx, z_pos);
                    bs_edt_2d(d_in, sw, sh, f_buf, d_buf, v_idx, z_pos);

                    uint32_t bx = (slot % grid_cols) * cell_px;
                    uint32_t by = (slot / grid_cols) * cell_px;
                    for (uint32_t cy = 0u; cy < cell_px; cy++) {
                        for (uint32_t cx = 0u; cx < cell_px; cx++) {
                            double sum_sd = 0.0;
                            for (uint32_t sy = 1u; sy <= 2u; sy++) {
                                uint32_t py = cy * ss + sy;
                                for (uint32_t sx = 1u; sx <= 2u; sx++) {
                                    uint32_t px = cx * ss + sx;
                                    size_t idx = (size_t)py * (size_t)sw + (size_t)px;
                                    double di = sqrt(d_in[idx]);
                                    double do_ = sqrt(d_out[idx]);
                                    double sd_sub = (di > 0.0 ? di - 0.5 : 0.0) - (do_ > 0.0 ? do_ - 0.5 : 0.0);
                                    sum_sd += sd_sub;
                                }
                            }
                            double sd_px = (sum_sd * 0.25) / (double)ss;
                            double raw_v = 127.5 + (sd_px / spread_px) * 127.5;
                            out_r8[(size_t)(by + cy) * (size_t)atlas_w + (size_t)(bx + cx)] = bs_clamp_u8(raw_v);
                        }
                    }
                    populated++;
                }
                CGColorRelease(white);
                CGContextRelease(ctx);
                CFRelease(font);
            }
        }
    }

    free(mask); free(d_in); free(d_out);
    free(f_buf); free(d_buf); free(v_idx); free(z_pos);
    if (rc == BS_WIN_OK && out_populated != NULL) {
        *out_populated = populated;
    }
    return rc;
}

#else

int32_t bs_win_measure_text_rgba(
    const uint8_t *text, size_t text_len, double font_size, uint32_t style_flags,
    double *out_advance, double *out_height) {
    (void)text; (void)text_len; (void)font_size; (void)style_flags;
    if (out_advance != NULL) *out_advance = 0.0;
    if (out_height != NULL) *out_height = 0.0;
    bs_win_shim_set_error("CoreText rasterization is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}

int32_t bs_win_draw_text_rgba(
    uint8_t *rgba, size_t rgba_len, uint32_t width, uint32_t height, uint32_t stride,
    const uint8_t *text, size_t text_len, double x, double y, double font_size,
    uint32_t style_flags, uint32_t color_rgba, double *out_advance) {
    (void)rgba; (void)rgba_len; (void)width; (void)height; (void)stride;
    (void)text; (void)text_len; (void)x; (void)y; (void)font_size;
    (void)style_flags; (void)color_rgba;
    if (out_advance != NULL) *out_advance = 0.0;
    bs_win_shim_set_error("CoreText rasterization is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}

int32_t bs_write_png_rgba(
    const uint8_t *path, size_t path_len, const uint8_t *rgba, size_t rgba_len,
    uint32_t width, uint32_t height, uint32_t stride) {
    (void)path; (void)path_len; (void)rgba; (void)rgba_len;
    (void)width; (void)height; (void)stride;
    bs_win_shim_set_error("CoreGraphics PNG writing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}

int32_t bs_win_bake_sdf_atlas_r8(
    uint8_t *out_r8, size_t out_len, uint32_t atlas_w, uint32_t atlas_h,
    uint32_t cell_px, uint32_t grid_cols, double font_size, double spread_px,
    uint32_t *out_populated) {
    (void)out_r8; (void)out_len; (void)atlas_w; (void)atlas_h;
    (void)cell_px; (void)grid_cols; (void)font_size; (void)spread_px;
    if (out_populated != NULL) *out_populated = 0u;
    bs_win_shim_set_error("CoreText SDF atlas baking is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}

#endif
