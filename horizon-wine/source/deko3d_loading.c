#include <stdio.h>
#include <string.h>

#include "deko3d_loading.h"

void deko3d_loading_layout( uint32_t width, uint32_t height, uint32_t tick,
                            struct deko3d_loading_layout *out )
{
    int travel, phase, period;

    out->bar_w = (int)width / 2;
    out->bar_h = height >= 600 ? 8 : 6;
    out->bar_x = ((int)width - out->bar_w) / 2;
    out->bar_y = (int)height * 52 / 100;
    out->seg_w = out->bar_w / 4;
    travel = out->bar_w - out->seg_w;
    period = 60;                         /* frames for one sweep each way */
    phase = (int)(tick % (uint32_t)(period * 2));
    if (phase >= period) phase = period * 2 - phase;
    out->seg_x = out->bar_x + (travel * phase) / period;
    out->title_y = (int)height * 38 / 100;
    out->status_y = out->title_y + (int)height * 7 / 100;
    out->stats_y = out->bar_y + out->bar_h + (int)height * 4 / 100;
    out->hint_y = (int)height * 88 / 100;
}

void deko3d_loading_lines( const struct deko3d_loading_stats *stats,
                           char *title, char *status, char *counts, char *hint, size_t size )
{
    snprintf( title, size, "Compiling shaders" );
    if (stats->current_hash)
        snprintf( status, size, "%s shader %016llx",
                  stats->current_is_pixel ? "Pixel" : "Vertex", (unsigned long long)stats->current_hash );
    else
        snprintf( status, size, "Preparing" );
    if (stats->failed)
        snprintf( counts, size, "Compiled %u  /  From cache %u  /  Failed %u",
                  stats->compiled, stats->cached, stats->failed );
    else
        snprintf( counts, size, "Compiled %u  /  From cache %u", stats->compiled, stats->cached );
    snprintf( hint, size, "Only the first run compiles. Saved shaders load instantly next time." );
}

static void fill_rect( uint32_t *pixels, uint32_t width, uint32_t height,
                       int x0, int y0, int w, int h, uint32_t color )
{
    int x, y, x1 = x0 + w, y1 = y0 + h;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)width) x1 = (int)width;
    if (y1 > (int)height) y1 = (int)height;
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++)
            pixels[(size_t)y * width + (size_t)x] = color;
}

static int centered_text( deko3d_loading_text_fn text, void *ctx, uint32_t *pixels,
                          uint32_t width, uint32_t height, int y, int size, uint32_t rgba, const char *line )
{
    int drawn;

    if (!text) return 0;
    /* Measure off-screen first (y beyond the buffer draws nothing), then draw centred. */
    drawn = text( ctx, pixels, width, height, 0, (int)height + size, size, rgba, line );
    if (drawn <= 0) return 0;
    return text( ctx, pixels, width, height, ((int)width - drawn) / 2, y, size, rgba, line );
}

void deko3d_loading_compose( uint32_t *pixels, uint32_t width, uint32_t height,
                             const struct deko3d_loading_stats *stats,
                             deko3d_loading_text_fn text, void *text_ctx )
{
    struct deko3d_loading_layout l;
    char title[128], status[128], counts[128], hint[128];
    size_t i, count = (size_t)width * height;
    int scale = (int)height;

    if (!pixels || !width || !height || !stats) return;
    for (i = 0; i < count; i++) pixels[i] = DEKO3D_LOADING_BG;

    deko3d_loading_layout( width, height, stats->tick, &l );
    fill_rect( pixels, width, height, l.bar_x, l.bar_y, l.bar_w, l.bar_h, DEKO3D_LOADING_TRACK );
    fill_rect( pixels, width, height, l.seg_x, l.bar_y, l.seg_w, l.bar_h, DEKO3D_LOADING_ACCENT );

    deko3d_loading_lines( stats, title, status, counts, hint, sizeof(title) );
    centered_text( text, text_ctx, pixels, width, height, l.title_y, scale * 5 / 100, DEKO3D_LOADING_TEXT, title );
    centered_text( text, text_ctx, pixels, width, height, l.status_y, scale * 3 / 100, DEKO3D_LOADING_DIM, status );
    centered_text( text, text_ctx, pixels, width, height, l.stats_y, scale * 3 / 100, DEKO3D_LOADING_TEXT, counts );
    centered_text( text, text_ctx, pixels, width, height, l.hint_y, scale * 25 / 1000, DEKO3D_LOADING_DIM, hint );
}
