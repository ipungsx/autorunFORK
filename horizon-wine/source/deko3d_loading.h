#ifndef WINE_NX_DEKO3D_LOADING_H
#define WINE_NX_DEKO3D_LOADING_H

#include <stddef.h>
#include <stdint.h>

/* What the shader compile screen shows. Counters cover the whole session. */
struct deko3d_loading_stats
{
    unsigned int compiled;      /* GLSL -> .dksh done this session */
    unsigned int cached;        /* loaded straight from the disk cache */
    unsigned int failed;        /* translate or compile errors */
    int current_is_pixel;       /* stage being compiled right now */
    uint64_t current_hash;      /* hash of the shader being compiled, 0 if idle */
    uint32_t tick;              /* animation frame counter */
};

/* Draws one line of white text at (x, y) with the given pixel height into an
 * RGBA8 buffer. Returns the drawn width, or 0 if text is unavailable. */
typedef int (*deko3d_loading_text_fn)( void *ctx, uint32_t *pixels, uint32_t width, uint32_t height,
                                       int x, int y, int size, uint32_t rgba, const char *text );

/* Packs 8-bit channels the way an RGBA8_Unorm image stores them in memory. */
static inline uint32_t deko3d_rgba( unsigned int r, unsigned int g, unsigned int b, unsigned int a )
{
    return (uint32_t)(r & 0xFFu) | (uint32_t)(g & 0xFFu) << 8 | (uint32_t)(b & 0xFFu) << 16 | (uint32_t)(a & 0xFFu) << 24;
}

#define DEKO3D_LOADING_BG       deko3d_rgba( 0x0E, 0x11, 0x16, 0xFF )
#define DEKO3D_LOADING_TRACK    deko3d_rgba( 0x24, 0x2A, 0x33, 0xFF )
#define DEKO3D_LOADING_ACCENT   deko3d_rgba( 0x3D, 0xA5, 0xF4, 0xFF )
#define DEKO3D_LOADING_TEXT     deko3d_rgba( 0xF2, 0xF4, 0xF8, 0xFF )
#define DEKO3D_LOADING_DIM      deko3d_rgba( 0x9A, 0xA3, 0xB2, 0xFF )

struct deko3d_loading_layout
{
    int bar_x, bar_y, bar_w, bar_h;
    int seg_x, seg_w;           /* moving part of the indeterminate bar */
    int title_y, status_y, stats_y, hint_y;
};

void deko3d_loading_layout( uint32_t width, uint32_t height, uint32_t tick,
                            struct deko3d_loading_layout *out );

/* Fills the four text lines. Each buffer must hold at least 128 bytes. */
void deko3d_loading_lines( const struct deko3d_loading_stats *stats,
                           char *title, char *status, char *counts, char *hint, size_t size );

/* Renders the whole screen into pixels (width * height RGBA8, tightly packed). */
void deko3d_loading_compose( uint32_t *pixels, uint32_t width, uint32_t height,
                             const struct deko3d_loading_stats *stats,
                             deko3d_loading_text_fn text, void *text_ctx );

#endif
