#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "deko3d_shader.h"

/* D3D9 shader bytecode opcodes */
#define D3DSIO_NOP   0
#define D3DSIO_MOV   1
#define D3DSIO_ADD   2
#define D3DSIO_SUB   3
#define D3DSIO_MAD   4
#define D3DSIO_MUL   5
#define D3DSIO_RCP   6
#define D3DSIO_RSQ   7
#define D3DSIO_DP3   8
#define D3DSIO_DP4   9
#define D3DSIO_MIN   10
#define D3DSIO_MAX   11
#define D3DSIO_SLT   12
#define D3DSIO_SGE   13
#define D3DSIO_FRC   19
#define D3DSIO_DCL   31
#define D3DSIO_TEX   66
#define D3DSIO_DEF   81
#define D3DSIO_COMMENT 0xFFFE
#define D3DSIO_END     0xFFFF

/* Register types */
#define D3DSPR_TEMP        0
#define D3DSPR_INPUT       1
#define D3DSPR_CONST       2
#define D3DSPR_ADDR_TEX    3
#define D3DSPR_RASTOUT     4
#define D3DSPR_ATTROUT     5
#define D3DSPR_OUTPUT      6
#define D3DSPR_COLOROUT    8
#define D3DSPR_SAMPLER     10

struct glsl_writer
{
    char *buf;
    size_t cap;
    size_t len;
    int overflow;
};

static void emit( struct glsl_writer *w, const char *fmt, ... )
{
    va_list ap;
    int n;

    if (w->overflow) return;
    va_start( ap, fmt );
    n = vsnprintf( w->buf + w->len, w->cap - w->len, fmt, ap );
    va_end( ap );
    if (n < 0 || (size_t)n >= w->cap - w->len) w->overflow = 1;
    else w->len += (size_t)n;
}

static unsigned int reg_type( uint32_t token )
{
    return ((token >> 28) & 0x7u) | (((token >> 11) & 0x3u) << 3);
}

static unsigned int reg_num( uint32_t token )
{
    return token & 0x7FFu;
}

static void format_swizzle( uint32_t token, char out[6] )
{
    static const char ch[4] = { 'x', 'y', 'z', 'w' };
    unsigned int sw = (token >> 16) & 0xFFu;

    out[0] = '.';
    out[1] = ch[(sw >> 0) & 3u];
    out[2] = ch[(sw >> 2) & 3u];
    out[3] = ch[(sw >> 4) & 3u];
    out[4] = ch[(sw >> 6) & 3u];
    out[5] = 0;
}

static void format_writemask( uint32_t token, char out[6], int *count )
{
    static const char ch[4] = { 'x', 'y', 'z', 'w' };
    unsigned int mask = (token >> 16) & 0xFu;
    int i, n = 0;

    if (!mask) mask = 0xFu;
    out[0] = '.';
    for (i = 0; i < 4; i++)
        if (mask & (1u << i)) out[1 + n++] = ch[i];
    out[1 + n] = 0;
    *count = n;
}

static void format_reg_name( uint32_t token, int is_pixel, int is_dst, char out[32] )
{
    unsigned int type = reg_type( token );
    unsigned int num = reg_num( token );

    switch (type)
    {
    case D3DSPR_TEMP:
        snprintf( out, 32, "r%u", num & 31u );
        break;
    case D3DSPR_INPUT:
        snprintf( out, 32, "v%u", num & 15u );
        break;
    case D3DSPR_CONST:
        snprintf( out, 32, "c[%u]", num & 255u );
        break;
    case D3DSPR_ADDR_TEX:
        snprintf( out, 32, is_pixel ? "v%u" : "a0", num & 7u );
        break;
    case D3DSPR_RASTOUT:
        snprintf( out, 32, num == 0 ? "gl_Position" : "oFog" );
        break;
    case D3DSPR_ATTROUT:
        snprintf( out, 32, "oD%u", num & 1u );
        break;
    case D3DSPR_OUTPUT:
        snprintf( out, 32, is_pixel ? "oC%u" : "o%u", num & 15u );
        break;
    case D3DSPR_COLOROUT:
        snprintf( out, 32, "oC%u", num & 3u );
        break;
    case D3DSPR_SAMPLER:
        snprintf( out, 32, "s%u", num & 15u );
        break;
    default:
        snprintf( out, 32, is_dst ? "r0" : "vec4(0.0)" );
        break;
    }
}

static void format_src( uint32_t token, int is_pixel, char out[64] )
{
    char base[32], sw[6];
    unsigned int mod = (token >> 24) & 0xFu;

    format_reg_name( token, is_pixel, 0, base );
    format_swizzle( token, sw );
    if (mod == 1) snprintf( out, 64, "(-%s%s)", base, sw );
    else if (mod == 11) snprintf( out, 64, "abs(%s%s)", base, sw );
    else snprintf( out, 64, "%s%s", base, sw );
}

int deko3d_translate_d3d9_to_glsl( const uint32_t *tokens, size_t word_count,
                                   char *glsl_out, size_t glsl_size,
                                   struct deko3d_shader_info *info_out )
{
    struct deko3d_shader_info info;
    struct glsl_writer w;
    size_t pos = 1;
    uint32_t header;
    unsigned int i;

    if (!tokens || word_count < 2 || !glsl_out || glsl_size < 128) return 0;
    header = tokens[0];
    memset( &info, 0, sizeof(info) );
    if ((header >> 16) == 0xFFFFu) info.is_pixel = 1;
    else if ((header >> 16) == 0xFFFEu) info.is_pixel = 0;
    else return 0;
    info.major_version = (header >> 8) & 0xFFu;
    info.minor_version = header & 0xFFu;

    /* First pass: collect referenced temporaries & samplers */
    while (pos < word_count)
    {
        uint32_t inst = tokens[pos++];
        unsigned int op = inst & 0xFFFFu;
        unsigned int len;

        if (op == D3DSIO_END) break;
        if (op == D3DSIO_COMMENT)
        {
            len = (inst >> 16) & 0x7FFFu;
            if (pos + len > word_count) return 0;
            pos += len;
            continue;
        }
        len = (inst >> 24) & 0xFu;
        if (info.major_version < 2)
        {
            if (op == D3DSIO_DEF) len = 5;
            else if (op == D3DSIO_DCL) len = 2;
            else if (op == D3DSIO_MOV || op == D3DSIO_RCP || op == D3DSIO_RSQ || op == D3DSIO_FRC) len = 2;
            else if (op == D3DSIO_MAD) len = 4;
            else if (op == D3DSIO_NOP) len = 0;
            else len = 3;
        }
        if (pos + len > word_count) return 0;
        for (i = 0; i < len; i++)
        {
            unsigned int rt = reg_type( tokens[pos + i] );
            unsigned int rn = reg_num( tokens[pos + i] );
            if (rt == D3DSPR_TEMP && rn < 32) info.temp_mask |= (1u << rn);
            if (rt == D3DSPR_SAMPLER && rn < 16) info.sampler_mask |= (1u << rn);
        }
        info.instruction_count++;
        pos += len;
    }

    w.buf = glsl_out;
    w.cap = glsl_size;
    w.len = 0;
    w.overflow = 0;

    emit( &w, "#version 460\n" );
    emit( &w, "layout(std140, binding = 0) uniform Constants { vec4 c[256]; };\n" );
    if (info.is_pixel)
    {
        for (i = 0; i < 8; i++) emit( &w, "layout(location = %u) in vec4 v%u;\n", i, i );
        for (i = 0; i < 4; i++) emit( &w, "layout(location = %u) out vec4 oC%u;\n", i, i );
        for (i = 0; i < 16; i++)
            if (info.sampler_mask & (1u << i))
                emit( &w, "layout(binding = %u) uniform sampler2D s%u;\n", i, i );
    }
    else
    {
        for (i = 0; i < 8; i++) emit( &w, "layout(location = %u) in vec4 v%u;\n", i, i );
        for (i = 0; i < 8; i++) emit( &w, "layout(location = %u) out vec4 o%u;\n", i, i );
        emit( &w, "vec4 oD0 = vec4(1.0), oD1 = vec4(0.0), oFog = vec4(0.0), a0 = vec4(0.0);\n" );
    }
    emit( &w, "void main() {\n" );
    for (i = 0; i < 32; i++)
        if (info.temp_mask & (1u << i))
            emit( &w, "  vec4 r%u = vec4(0.0);\n", i );
    if (info.is_pixel) emit( &w, "  oC0 = vec4(0.0, 0.0, 0.0, 1.0);\n" );
    else emit( &w, "  gl_Position = vec4(0.0, 0.0, 0.0, 1.0);\n" );

    /* Second pass: emit GLSL statements */
    pos = 1;
    while (pos < word_count && !w.overflow)
    {
        uint32_t inst = tokens[pos++];
        unsigned int op = inst & 0xFFFFu;
        unsigned int len;
        char dst[32], mask[6], s0[64], s1[64], s2[64];
        int mcnt = 4;

        if (op == D3DSIO_END) break;
        if (op == D3DSIO_COMMENT)
        {
            len = (inst >> 16) & 0x7FFFu;
            pos += len;
            continue;
        }
        len = (inst >> 24) & 0xFu;
        if (info.major_version < 2)
        {
            if (op == D3DSIO_DEF) len = 5;
            else if (op == D3DSIO_DCL) len = 2;
            else if (op == D3DSIO_MOV || op == D3DSIO_RCP || op == D3DSIO_RSQ || op == D3DSIO_FRC) len = 2;
            else if (op == D3DSIO_MAD) len = 4;
            else if (op == D3DSIO_NOP) len = 0;
            else len = 3;
        }
        if (op == D3DSIO_NOP || op == D3DSIO_DCL || op == D3DSIO_DEF || len < 2)
        {
            pos += len;
            continue;
        }

        format_reg_name( tokens[pos], info.is_pixel, 1, dst );
        format_writemask( tokens[pos], mask, &mcnt );
        format_src( tokens[pos + 1], info.is_pixel, s0 );
        if (len >= 3) format_src( tokens[pos + 2], info.is_pixel, s1 );
        if (len >= 4) format_src( tokens[pos + 3], info.is_pixel, s2 );

        switch (op)
        {
        case D3DSIO_MOV:
            emit( &w, "  %s%s = (%s)%s;\n", dst, mask, s0, mask );
            break;
        case D3DSIO_ADD:
            emit( &w, "  %s%s = (%s + %s)%s;\n", dst, mask, s0, s1, mask );
            break;
        case D3DSIO_SUB:
            emit( &w, "  %s%s = (%s - %s)%s;\n", dst, mask, s0, s1, mask );
            break;
        case D3DSIO_MUL:
            emit( &w, "  %s%s = (%s * %s)%s;\n", dst, mask, s0, s1, mask );
            break;
        case D3DSIO_MAD:
            emit( &w, "  %s%s = (%s * %s + %s)%s;\n", dst, mask, s0, s1, s2, mask );
            break;
        case D3DSIO_DP3:
            emit( &w, "  %s%s = vec4(dot((%s).xyz, (%s).xyz))%s;\n", dst, mask, s0, s1, mask );
            break;
        case D3DSIO_DP4:
            emit( &w, "  %s%s = vec4(dot(%s, %s))%s;\n", dst, mask, s0, s1, mask );
            break;
        case D3DSIO_RCP:
            emit( &w, "  %s%s = (1.0 / (%s))%s;\n", dst, mask, s0, mask );
            break;
        case D3DSIO_RSQ:
            emit( &w, "  %s%s = inversesqrt(abs(%s))%s;\n", dst, mask, s0, mask );
            break;
        case D3DSIO_MIN:
            emit( &w, "  %s%s = min(%s, %s)%s;\n", dst, mask, s0, s1, mask );
            break;
        case D3DSIO_MAX:
            emit( &w, "  %s%s = max(%s, %s)%s;\n", dst, mask, s0, s1, mask );
            break;
        case D3DSIO_FRC:
            emit( &w, "  %s%s = fract(%s)%s;\n", dst, mask, s0, mask );
            break;
        case D3DSIO_SLT:
            emit( &w, "  %s%s = vec4(lessThan(%s, %s))%s;\n", dst, mask, s0, s1, mask );
            break;
        case D3DSIO_SGE:
            emit( &w, "  %s%s = vec4(greaterThanEqual(%s, %s))%s;\n", dst, mask, s0, s1, mask );
            break;
        case D3DSIO_TEX:
            if (len >= 3)
            {
                char samp[32];
                format_reg_name( tokens[pos + 2], info.is_pixel, 0, samp );
                emit( &w, "  %s%s = texture(%s, (%s).xy)%s;\n", dst, mask, samp, s0, mask );
            }
            break;
        default:
            break;
        }
        pos += len;
    }

    emit( &w, "}\n" );
    if (w.overflow) return 0;
    if (info_out) *info_out = info;
    return 1;
}

extern int deko3d_uam_compile_glsl_to_dksh( int is_pixel, const char *glsl_source, const char *dksh_path )
    __attribute__((weak));

int deko3d_runtime_compiler_available( void )
{
    return &deko3d_uam_compile_glsl_to_dksh != NULL;
}

int deko3d_compile_glsl_to_dksh( int is_pixel, const char *glsl_source, const char *dksh_path )
{
    char temp[896];

    if (!glsl_source || !glsl_source[0] || !dksh_path || !dksh_path[0]) return 0;
    if (!&deko3d_uam_compile_glsl_to_dksh) return 0;
    if ((size_t)snprintf( temp, sizeof(temp), "%s.new", dksh_path ) >= sizeof(temp)) return 0;
    if (!deko3d_uam_compile_glsl_to_dksh( is_pixel, glsl_source, temp ))
    {
        remove( temp );
        return 0;
    }
    remove( dksh_path );
    if (rename( temp, dksh_path ))
    {
        remove( temp );
        return 0;
    }
    return 1;
}
