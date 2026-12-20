#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deko3d_loading.h"

struct mock_text_log
{
    int calls;
    int drawn_calls;
    char last_lines[8][128];
};

static int mock_text( void *ctx, uint32_t *pixels, uint32_t width, uint32_t height,
                      int x, int y, int size, uint32_t rgba, const char *text )
{
    struct mock_text_log *log = (struct mock_text_log *)ctx;
    int w;

    (void)pixels; (void)width; (void)rgba;
    log->calls++;
    w = (int)strlen( text ) * (size > 0 ? size / 2 : 8);
    if (y < (int)height)
    {
        assert( x >= 0 );
        if (log->drawn_calls < 8)
            snprintf( log->last_lines[log->drawn_calls], sizeof(log->last_lines[0]), "%s", text );
        log->drawn_calls++;
    }
    return w;
}

int main( void )
{
    struct deko3d_loading_layout l0, l30, l60, l90;
    struct deko3d_loading_stats stats;
    struct mock_text_log log;
    uint32_t *fb;
    uint32_t w = 320, h = 180;
    size_t i, bg_count = 0, track_count = 0, accent_count = 0;

    deko3d_loading_layout( w, h, 0, &l0 );
    deko3d_loading_layout( w, h, 30, &l30 );
    deko3d_loading_layout( w, h, 60, &l60 );
    deko3d_loading_layout( w, h, 90, &l90 );

    assert( l0.seg_x == l0.bar_x );
    assert( l30.seg_x > l0.seg_x );
    assert( l60.seg_x == l60.bar_x + l60.bar_w - l60.seg_w );
    assert( l90.seg_x == l30.seg_x );

    memset( &stats, 0, sizeof(stats) );
    stats.compiled = 12;
    stats.cached = 5;
    stats.current_is_pixel = 1;
    stats.current_hash = 0x123456789abcdef0ULL;
    stats.tick = 15;

    memset( &log, 0, sizeof(log) );
    fb = calloc( (size_t)w * h, sizeof(uint32_t) );
    assert( fb != NULL );

    deko3d_loading_compose( fb, w, h, &stats, mock_text, &log );
    assert( log.drawn_calls == 4 );
    assert( strcmp( log.last_lines[0], "Compiling shaders" ) == 0 );
    assert( strstr( log.last_lines[1], "Pixel shader 123456789abcdef0" ) != NULL );
    assert( strstr( log.last_lines[2], "Compiled 12" ) != NULL );
    assert( strstr( log.last_lines[2], "From cache 5" ) != NULL );

    for (i = 0; i < (size_t)w * h; i++)
    {
        if (fb[i] == DEKO3D_LOADING_BG) bg_count++;
        else if (fb[i] == DEKO3D_LOADING_TRACK) track_count++;
        else if (fb[i] == DEKO3D_LOADING_ACCENT) accent_count++;
    }
    assert( bg_count > 0 );
    assert( track_count > 0 );
    assert( accent_count > 0 );

    free( fb );
    printf( "deko3d_loading tests passed\n" );
    return 0;
}
