#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "deko3d_shader.h"

static uint32_t dst_tok( unsigned int type, unsigned int num, unsigned int mask )
{
    return 0x80000000u | ((type & 7u) << 28) | (((type >> 3) & 3u) << 11) | ((mask & 0xFu) << 16) | (num & 0x7FFu);
}

static uint32_t src_tok( unsigned int type, unsigned int num, unsigned int swizzle )
{
    return 0x80000000u | ((type & 7u) << 28) | (((type >> 3) & 3u) << 11) | ((swizzle & 0xFFu) << 16) | (num & 0x7FFu);
}

int main( void )
{
    char glsl[8192];
    struct deko3d_shader_info info;

    /* Minimal SM 3.0 vertex shader: dp4 o0.x, v0, c0 ; mov o1, v1 ; end */
    const uint32_t vs[] = {
        0xFFFE0300u,
        (3u << 24) | 9u, dst_tok( 6, 0, 1 ), src_tok( 1, 0, 0xE4 ), src_tok( 2, 0, 0xE4 ),
        (2u << 24) | 1u, dst_tok( 6, 1, 0xF ), src_tok( 1, 1, 0xE4 ),
        0x0000FFFFu
    };
    assert( deko3d_translate_d3d9_to_glsl( vs, sizeof(vs) / 4, glsl, sizeof(glsl), &info ) );
    assert( !info.is_pixel && info.major_version == 3 && info.instruction_count == 2 );
    assert( strstr( glsl, "#version 460" ) );
    assert( strstr( glsl, "dot(v0.xyzw, c[0].xyzw)" ) );
    assert( strstr( glsl, "o1.xyzw = (v1.xyzw).xyzw;" ) );

    /* Minimal SM 3.0 pixel shader: texld r0, v0, s0 ; mul oC0, r0, c0 ; end */
    const uint32_t ps[] = {
        0xFFFF0300u,
        (3u << 24) | 66u, dst_tok( 0, 0, 0xF ), src_tok( 1, 0, 0xE4 ), src_tok( 10, 0, 0xE4 ),
        (3u << 24) | 5u,  dst_tok( 8, 0, 0xF ), src_tok( 0, 0, 0xE4 ), src_tok( 2, 0, 0xE4 ),
        0x0000FFFFu
    };
    assert( deko3d_translate_d3d9_to_glsl( ps, sizeof(ps) / 4, glsl, sizeof(glsl), &info ) );
    assert( info.is_pixel && info.major_version == 3 && (info.sampler_mask & 1u) && (info.temp_mask & 1u) );
    assert( strstr( glsl, "uniform sampler2D s0;" ) );
    assert( strstr( glsl, "texture(s0, (v0.xyzw).xy)" ) );
    assert( strstr( glsl, "oC0.xyzw = (r0.xyzw * c[0].xyzw).xyzw;" ) );

    /* SM 2.0 pixel shader: texld r0, t0, s0 ; mul oC0, r0, v0 ; end */
    {
        const uint32_t ps2[] = {
            0xFFFF0200u,
            (3u << 24) | 66u, dst_tok( 0, 0, 0xF ), src_tok( 3, 0, 0xE4 ), src_tok( 10, 0, 0xE4 ),
            (3u << 24) | 5u,  dst_tok( 8, 0, 0xF ), src_tok( 0, 0, 0xE4 ), src_tok( 1, 0, 0xE4 ),
            0x0000FFFFu
        };
        assert( deko3d_translate_d3d9_to_glsl( ps2, sizeof(ps2) / 4, glsl, sizeof(glsl), &info ) );
        assert( strstr( glsl, "layout(location = 0) in vec4 t0;" ) );
        assert( strstr( glsl, "layout(location = 8) in vec4 v0;" ) );
        assert( strstr( glsl, "texture(s0, (t0.xyzw).xy)" ) );
        assert( strstr( glsl, "oC0.xyzw = (r0.xyzw * v0.xyzw).xyzw;" ) );
    }

    /* SM 3.0 VS with dcl_position o0 and m4x4 o0, v0, c1 */
    {
        const uint32_t vs3[] = {
            0xFFFE0300u,
            (2u << 24) | 31u, 0x80000000u, dst_tok( 6, 0, 0xF ),
            (3u << 24) | 20u, dst_tok( 6, 0, 0xF ), src_tok( 1, 0, 0xE4 ), src_tok( 2, 1, 0xE4 ),
            0x0000FFFFu
        };
        assert( deko3d_translate_d3d9_to_glsl( vs3, sizeof(vs3) / 4, glsl, sizeof(glsl), &info ) );
        assert( strstr( glsl, "layout(location = 8) out vec4 oD0;" ) );
        assert( strstr( glsl, "dot(v0.xyzw, c[1])" ) );
        assert( strstr( glsl, "dot(v0.xyzw, c[4])" ) );
        assert( strstr( glsl, "gl_Position = o0;" ) );
    }

    /* ps_1_1 pixel shader: tex t0 ; mul r0, t0, v0 ; end */
    {
        const uint32_t ps11[] = {
            0xFFFF0101u,
            66u, dst_tok( 3, 0, 0xF ),
            5u,  dst_tok( 0, 0, 0xF ), src_tok( 3, 0, 0xE4 ), src_tok( 1, 0, 0xE4 ),
            0x0000FFFFu
        };
        assert( deko3d_translate_d3d9_to_glsl( ps11, sizeof(ps11) / 4, glsl, sizeof(glsl), &info ) );
        assert( info.is_pixel && info.major_version == 1 && (info.sampler_mask & 1u) );
        assert( strstr( glsl, "vec4 t0 = in_t0;" ) );
        assert( strstr( glsl, "t0 = texture(s0, t0.xy);" ) );
        assert( strstr( glsl, "oC0 = r0;" ) );
    }

    /* ps_1_4 pixel shader: texld r0, t0 ; end */
    {
        const uint32_t ps14[] = {
            0xFFFF0104u,
            66u, dst_tok( 0, 0, 0xF ), src_tok( 3, 0, 0xE4 ),
            0x0000FFFFu
        };
        assert( deko3d_translate_d3d9_to_glsl( ps14, sizeof(ps14) / 4, glsl, sizeof(glsl), &info ) );
        assert( info.is_pixel && info.major_version == 1 && (info.sampler_mask & 1u) );
        assert( strstr( glsl, "texture(s0, (t0.xyzw).xy)" ) );
        assert( strstr( glsl, "oC0 = r0;" ) );
    }

    puts( "deko3d_shader: D3D9 SM 1.x/2.0/3.0 vertex & pixel bytecode to GLSL 460 tests passed" );
    return 0;
}
