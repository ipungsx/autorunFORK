#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "deko3d_shader.h"

/* D3D9 shader bytecode opcodes (exact values from d3d9types.h) */
#define D3DSIO_NOP       0
#define D3DSIO_MOV       1
#define D3DSIO_ADD       2
#define D3DSIO_SUB       3
#define D3DSIO_MAD       4
#define D3DSIO_MUL       5
#define D3DSIO_RCP       6
#define D3DSIO_RSQ       7
#define D3DSIO_DP3       8
#define D3DSIO_DP4       9
#define D3DSIO_MIN       10
#define D3DSIO_MAX       11
#define D3DSIO_SLT       12
#define D3DSIO_SGE       13
#define D3DSIO_EXP       14
#define D3DSIO_LOG       15
#define D3DSIO_LIT       16
#define D3DSIO_DST       17
#define D3DSIO_LRP       18
#define D3DSIO_FRC       19
#define D3DSIO_M4x4      20
#define D3DSIO_M4x3      21
#define D3DSIO_M3x4      22
#define D3DSIO_M3x3      23
#define D3DSIO_M3x2      24
#define D3DSIO_LOOP      27
#define D3DSIO_ENDLOOP   29
#define D3DSIO_DCL       31
#define D3DSIO_POW       32
#define D3DSIO_CRS       33
#define D3DSIO_SGN       34
#define D3DSIO_ABS       35
#define D3DSIO_NRM       36
#define D3DSIO_SINCOS    37
#define D3DSIO_REP       38
#define D3DSIO_ENDREP    39
#define D3DSIO_IF        40
#define D3DSIO_IFC       41
#define D3DSIO_ELSE      42
#define D3DSIO_ENDIF     43
#define D3DSIO_BREAK     44
#define D3DSIO_BREAKC    45
#define D3DSIO_MOVA      46
#define D3DSIO_DEFB      47
#define D3DSIO_DEFI      48
#define D3DSIO_TEXCOORD  64
#define D3DSIO_TEXKILL   65
#define D3DSIO_TEX       66
#define D3DSIO_EXPP      78
#define D3DSIO_LOGP      79
#define D3DSIO_CND       80
#define D3DSIO_DEF       81
#define D3DSIO_CMP       88
#define D3DSIO_DP2ADD    90
#define D3DSIO_DSX       91
#define D3DSIO_DSY       92
#define D3DSIO_TEXLDD    93
#define D3DSIO_TEXLDL    95
#define D3DSIO_PHASE     0xFFFD
#define D3DSIO_COMMENT   0xFFFE
#define D3DSIO_END       0xFFFF

/* Register types */
#define D3DSPR_TEMP        0
#define D3DSPR_INPUT       1
#define D3DSPR_CONST       2
#define D3DSPR_ADDR_TEX    3
#define D3DSPR_RASTOUT     4
#define D3DSPR_ATTROUT     5
#define D3DSPR_OUTPUT      6
#define D3DSPR_CONSTINT    7
#define D3DSPR_COLOROUT    8
#define D3DSPR_DEPTHOUT    9
#define D3DSPR_SAMPLER     10
#define D3DSPR_CONST2      11
#define D3DSPR_CONST3      12
#define D3DSPR_CONST4      13
#define D3DSPR_CONSTBOOL   14
#define D3DSPR_LOOP        15
#define D3DSPR_MISCTYPE    17
#define D3DSPR_PREDICATE   19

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

static float bits_to_safe_float( uint32_t bits )
{
    float f;
    memcpy( &f, &bits, sizeof(f) );
    if (!isfinite( f )) return 0.0f;
    return f;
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

static char rel_component( uint32_t rel_tok )
{
    static const char ch[4] = { 'x', 'y', 'z', 'w' };
    return ch[(rel_tok >> 16) & 3u];
}

static void format_reg_name( uint32_t token, int has_rel, uint32_t rel_tok,
                             int is_pixel, unsigned int major_ver, int is_dst,
                             const uint32_t def_mask[8], char out[64] )
{
    unsigned int type = reg_type( token );
    unsigned int num = reg_num( token );

    switch (type)
    {
    case D3DSPR_TEMP:
        snprintf( out, 64, "r%u", num & 31u );
        break;
    case D3DSPR_INPUT:
        if (is_dst)
            snprintf( out, 64, "_discard" );
        else if (is_pixel && major_ver < 3u)
            snprintf( out, 64, "v%u", num & 1u );
        else
            snprintf( out, 64, "v%u", num < 10u ? num : 0u );
        break;
    case D3DSPR_CONST:
        num &= 255u;
        if (is_dst)
            snprintf( out, 64, "_discard" );
        else if (has_rel)
        {
            const char *idx_var = (reg_type( rel_tok ) == D3DSPR_LOOP) ? "aL" : "a0";
            snprintf( out, 64, "c[clamp(int(%s.%c) + %u, 0, 255)]",
                      idx_var, rel_component( rel_tok ), num );
        }
        else if (def_mask && (def_mask[num >> 5] & (1u << (num & 31u))))
            snprintf( out, 64, "dc%u", num );
        else
            snprintf( out, 64, "c[%u]", num );
        break;
    case D3DSPR_ADDR_TEX:
        if (is_pixel)
        {
            if (major_ver < 2u)
                snprintf( out, 64, "t%u", num & 7u );
            else
                snprintf( out, 64, is_dst ? "_discard" : (major_ver < 3u ? "t%u" : "v%u"), num & 7u );
        }
        else
            snprintf( out, 64, "a0" );
        break;
    case D3DSPR_RASTOUT:
        if (is_pixel)
            snprintf( out, 64, "_discard" );
        else
            snprintf( out, 64, num == 0 ? "gl_Position" : "oFog" );
        break;
    case D3DSPR_ATTROUT:
        snprintf( out, 64, is_pixel ? "_discard" : "oD%u", num & 1u );
        break;
    case D3DSPR_OUTPUT:
        if (is_pixel)
            snprintf( out, 64, "oC%u", num & 3u );
        else
            snprintf( out, 64, "o%u", num & 7u );
        break;
    case D3DSPR_COLOROUT:
        snprintf( out, 64, is_pixel ? "oC%u" : "_discard", num & 3u );
        break;
    case D3DSPR_SAMPLER:
        snprintf( out, 64, "s%u", num & 15u );
        break;
    case D3DSPR_MISCTYPE:
        if (!is_dst && is_pixel)
            snprintf( out, 64, num == 0 ? "gl_FragCoord" : "vec4(gl_FrontFacing ? 1.0 : -1.0)" );
        else
            snprintf( out, 64, is_dst ? "_discard" : "vec4(0.0)" );
        break;
    case D3DSPR_LOOP:
        snprintf( out, 64, is_dst ? "_discard" : "aL" );
        break;
    case D3DSPR_CONSTBOOL:
    case D3DSPR_CONSTINT:
    case D3DSPR_DEPTHOUT:
    case D3DSPR_PREDICATE:
    default:
        snprintf( out, 64, is_dst ? "_discard" : "vec4(0.0)" );
        break;
    }
}

static void format_src( uint32_t token, int has_rel, uint32_t rel_tok,
                        int is_pixel, unsigned int major_ver,
                        const uint32_t def_mask[8], char out[96] )
{
    char base[64], sw[6];
    unsigned int mod = (token >> 24) & 0xFu;

    format_reg_name( token, has_rel, rel_tok, is_pixel, major_ver, 0, def_mask, base );
    format_swizzle( token, sw );
    if (mod == 1) snprintf( out, 96, "(-%s%s)", base, sw );
    else if (mod == 2) snprintf( out, 96, "(%s%s - 0.5)", base, sw );
    else if (mod == 3) snprintf( out, 96, "(-(%s%s - 0.5))", base, sw );
    else if (mod == 4) snprintf( out, 96, "(%s%s * 2.0 - 1.0)", base, sw );
    else if (mod == 5) snprintf( out, 96, "(-(%s%s * 2.0 - 1.0))", base, sw );
    else if (mod == 6) snprintf( out, 96, "(1.0 - %s%s)", base, sw );
    else if (mod == 7) snprintf( out, 96, "(%s%s * 2.0)", base, sw );
    else if (mod == 11) snprintf( out, 96, "abs(%s%s)", base, sw );
    else if (mod == 12) snprintf( out, 96, "(-abs(%s%s))", base, sw );
    else snprintf( out, 96, "%s%s", base, sw );
}

static void emit_assign( struct glsl_writer *w, const char *dst, const char *mask, int sat, const char *expr )
{
    if (sat)
        emit( w, "  %s%s = clamp((%s)%s, 0.0, 1.0);\n", dst, mask, expr, mask );
    else
        emit( w, "  %s%s = (%s)%s;\n", dst, mask, expr, mask );
}

static unsigned int sm1_inst_len( unsigned int op, int is_pixel, unsigned int minor_ver )
{
    if (op == D3DSIO_DEF || op == D3DSIO_DEFI) return 5;
    if (op == D3DSIO_DEFB || op == D3DSIO_DCL) return 2;
    if (op == D3DSIO_NOP || op == D3DSIO_PHASE || op == D3DSIO_ELSE ||
        op == D3DSIO_ENDIF || op == D3DSIO_ENDREP || op == D3DSIO_ENDLOOP ||
        op == D3DSIO_BREAK) return 0;
    if (is_pixel)
    {
        if (op == D3DSIO_TEX) return minor_ver >= 4u ? 2u : 1u;
        if (op == D3DSIO_TEXCOORD) return minor_ver >= 4u ? 2u : 1u;
        if (op == D3DSIO_TEXKILL || op == 87u /* TEXDEPTH */) return 1;
        if ((op >= 67u && op <= 75u) || op == 77u || op == 82u || op == 83u ||
            op == 84u || op == 85u || op == 86u) return 2; /* TEXBEM/TEXREG2AR/TEXM3x3*/
        if (op == 76u /* TEXM3x3SPEC */) return 3;
    }
    if (op == D3DSIO_TEXKILL || op == D3DSIO_TEXCOORD || op == D3DSIO_IF || op == D3DSIO_REP) return 1;
    if (op == D3DSIO_MOV || op == D3DSIO_RCP || op == D3DSIO_RSQ || op == D3DSIO_FRC ||
        op == D3DSIO_ABS || op == D3DSIO_NRM || op == D3DSIO_EXP || op == D3DSIO_LOG ||
        op == D3DSIO_EXPP || op == D3DSIO_LOGP || op == D3DSIO_LIT || op == D3DSIO_MOVA ||
        op == D3DSIO_DSX || op == D3DSIO_DSY) return 2;
    if (op == D3DSIO_MAD || op == D3DSIO_LRP || op == D3DSIO_CMP || op == D3DSIO_CND ||
        op == D3DSIO_DP2ADD || op == D3DSIO_SGN) return 4;
    return 3;
}

static const char *compare_op_str( unsigned int comp )
{
    switch (comp)
    {
    case 1u: return ">";
    case 2u: return "==";
    case 3u: return ">=";
    case 4u: return "<";
    case 5u: return "!=";
    case 6u: return "<=";
    default: return "!=";
    }
}

/* Unpack instruction operand tokens, coalescing SM 2.0+ relative-address tokens. */
static unsigned int unpack_operands( const uint32_t *tokens, unsigned int len,
                                     unsigned int major_ver,
                                     uint32_t op_tok[6], int op_has_rel[6], uint32_t op_rel[6] )
{
    unsigned int i = 0, n = 0;
    while (i < len && n < 6u)
    {
        uint32_t tok = tokens[i++];
        op_tok[n] = tok;
        op_has_rel[n] = 0;
        op_rel[n] = 0;
        if (major_ver >= 2u && (tok & 0x2000u) && i < len)
        {
            op_has_rel[n] = 1;
            op_rel[n] = tokens[i++];
        }
        n++;
    }
    return n;
}

int deko3d_translate_d3d9_to_glsl( const uint32_t *tokens, size_t word_count,
                                   char *glsl_out, size_t glsl_size,
                                   struct deko3d_shader_info *info_out )
{
    struct deko3d_shader_info info;
    struct glsl_writer w;
    uint32_t def_mask[8];
    float def_vals[256][4];
    size_t pos = 1;
    uint32_t header;
    unsigned int i;
    int pos_out_reg = -1;
    int brace_depth = 0;

    if (!tokens || word_count < 2 || !glsl_out || glsl_size < 128) return 0;
    header = tokens[0];
    memset( &info, 0, sizeof(info) );
    memset( def_mask, 0, sizeof(def_mask) );
    memset( def_vals, 0, sizeof(def_vals) );
    if ((header >> 16) == 0xFFFFu) info.is_pixel = 1;
    else if ((header >> 16) == 0xFFFEu) info.is_pixel = 0;
    else return 0;
    info.major_version = (header >> 8) & 0xFFu;
    info.minor_version = header & 0xFFu;
    if (info.is_pixel && info.major_version < 2u) info.temp_mask |= 1u; /* ps_1_x outputs r0 */

    /* First pass: collect referenced temporaries, samplers, DEF constants, and SM 3.0 position out */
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
        len = (info.major_version >= 2u) ? ((inst >> 24) & 0xFu)
                                         : sm1_inst_len( op, info.is_pixel, info.minor_version );
        if (pos + len > word_count) return 0;
        if (op == D3DSIO_DEF && len >= 5)
        {
            unsigned int rn = reg_num( tokens[pos] ) & 255u;
            def_mask[rn >> 5] |= (1u << (rn & 31u));
            def_vals[rn][0] = bits_to_safe_float( tokens[pos + 1] );
            def_vals[rn][1] = bits_to_safe_float( tokens[pos + 2] );
            def_vals[rn][2] = bits_to_safe_float( tokens[pos + 3] );
            def_vals[rn][3] = bits_to_safe_float( tokens[pos + 4] );
        }
        else if (op == D3DSIO_DEFI || op == D3DSIO_DEFB || op == D3DSIO_PHASE)
        {
            /* Immediate integer/bool constants: do not scan raw literal tokens as registers */
        }
        else if (op == D3DSIO_DCL && len >= 2)
        {
            unsigned int usage = tokens[pos] & 0x1Fu;
            unsigned int usage_idx = (tokens[pos] >> 16) & 0xFu;
            unsigned int rt = reg_type( tokens[pos + 1] );
            unsigned int rn = reg_num( tokens[pos + 1] );
            if (rt == D3DSPR_SAMPLER && rn < 16) info.sampler_mask |= (1u << rn);
            if (!info.is_pixel && info.major_version >= 3u &&
                rt == D3DSPR_OUTPUT && usage == 0u && usage_idx == 0u && rn < 8u)
                pos_out_reg = (int)rn;
        }
        else
        {
            uint32_t op_tok[6], op_rel[6];
            int op_has_rel[6];
            unsigned int nops = unpack_operands( tokens + pos, len, info.major_version,
                                                 op_tok, op_has_rel, op_rel );
            if (info.is_pixel && info.major_version < 2u && op == D3DSIO_TEX && nops >= 1)
            {
                unsigned int sidx = reg_num( op_tok[0] ) & 7u;
                info.sampler_mask |= (1u << sidx);
            }
            for (i = 0; i < nops; i++)
            {
                unsigned int rt = reg_type( op_tok[i] );
                unsigned int rn = reg_num( op_tok[i] );
                if (rt == D3DSPR_TEMP && rn < 32) info.temp_mask |= (1u << rn);
                if (rt == D3DSPR_SAMPLER && rn < 16) info.sampler_mask |= (1u << rn);
            }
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
        if (info.major_version < 2u)
        {
            for (i = 0; i < 8; i++) emit( &w, "layout(location = %u) in vec4 in_t%u;\n", i, i );
            emit( &w, "layout(location = 8) in vec4 v0;\n" );
            emit( &w, "layout(location = 9) in vec4 v1;\n" );
        }
        else if (info.major_version < 3u)
        {
            for (i = 0; i < 8; i++) emit( &w, "layout(location = %u) in vec4 t%u;\n", i, i );
            emit( &w, "layout(location = 8) in vec4 v0;\n" );
            emit( &w, "layout(location = 9) in vec4 v1;\n" );
        }
        else
        {
            for (i = 0; i < 10; i++) emit( &w, "layout(location = %u) in vec4 v%u;\n", i, i );
        }
        for (i = 0; i < 4; i++) emit( &w, "layout(location = %u) out vec4 oC%u;\n", i, i );
    }
    else
    {
        for (i = 0; i < 10; i++) emit( &w, "layout(location = %u) in vec4 v%u;\n", i, i );
        for (i = 0; i < 8; i++) emit( &w, "layout(location = %u) out vec4 o%u;\n", i, i );
        emit( &w, "layout(location = 8) out vec4 oD0;\n" );
        emit( &w, "layout(location = 9) out vec4 oD1;\n" );
        emit( &w, "vec4 oFog = vec4(0.0), a0 = vec4(0.0);\n" );
    }
    for (i = 0; i < 16; i++)
        if (info.sampler_mask & (1u << i))
            emit( &w, "layout(binding = %u) uniform sampler2D s%u;\n", i, i );
    emit( &w, "void main() {\n" );
    emit( &w, "  vec4 _discard = vec4(0.0), aL = vec4(0.0);\n" );
    if (info.is_pixel && info.major_version < 2u)
        for (i = 0; i < 8; i++) emit( &w, "  vec4 t%u = in_t%u;\n", i, i );
    for (i = 0; i < 256; i++)
        if (def_mask[i >> 5] & (1u << (i & 31u)))
            emit( &w, "  const vec4 dc%u = vec4(%.8g, %.8g, %.8g, %.8g);\n",
                  i, def_vals[i][0], def_vals[i][1], def_vals[i][2], def_vals[i][3] );
    for (i = 0; i < 32; i++)
        if (info.temp_mask & (1u << i))
            emit( &w, "  vec4 r%u = vec4(0.0);\n", i );
    if (info.is_pixel)
    {
        emit( &w, "  oC0 = vec4(0.0, 0.0, 0.0, 1.0);\n" );
    }
    else
    {
        emit( &w, "  gl_Position = vec4(0.0, 0.0, 0.0, 1.0);\n" );
        emit( &w, "  oD0 = vec4(1.0);\n" );
        emit( &w, "  oD1 = vec4(0.0);\n" );
    }

    /* Second pass: emit GLSL statements */
    pos = 1;
    while (pos < word_count && !w.overflow)
    {
        uint32_t inst = tokens[pos++];
        unsigned int op = inst & 0xFFFFu;
        unsigned int len;
        uint32_t op_tok[6], op_rel[6];
        int op_has_rel[6];
        unsigned int nops;
        char dst[64], mask[6], s0[96], s1[96], s2[96], expr[768];
        int mcnt = 4, sat = 0;

        if (op == D3DSIO_END) break;
        if (op == D3DSIO_COMMENT)
        {
            len = (inst >> 16) & 0x7FFFu;
            pos += len;
            continue;
        }
        len = (info.major_version >= 2u) ? ((inst >> 24) & 0xFu)
                                         : sm1_inst_len( op, info.is_pixel, info.minor_version );
        if (op == D3DSIO_NOP || op == D3DSIO_DCL || op == D3DSIO_DEF ||
            op == D3DSIO_DEFI || op == D3DSIO_DEFB || op == D3DSIO_PHASE)
        {
            pos += len;
            continue;
        }

        nops = unpack_operands( tokens + pos, len, info.major_version, op_tok, op_has_rel, op_rel );

        /* Control flow & single-operand special instructions */
        if (op == D3DSIO_IF)
        {
            emit( &w, "  if (true) {\n" );
            brace_depth++;
            pos += len;
            continue;
        }
        if (op == D3DSIO_IFC && nops >= 2)
        {
            unsigned int comp = (inst >> 16) & 0x7u;
            format_src( op_tok[0], op_has_rel[0], op_rel[0], info.is_pixel, info.major_version, def_mask, s0 );
            format_src( op_tok[1], op_has_rel[1], op_rel[1], info.is_pixel, info.major_version, def_mask, s1 );
            emit( &w, "  if ((%s).x %s (%s).x) {\n", s0, compare_op_str( comp ), s1 );
            brace_depth++;
            pos += len;
            continue;
        }
        if (op == D3DSIO_ELSE)
        {
            if (brace_depth > 0) emit( &w, "  } else {\n" );
            pos += len;
            continue;
        }
        if (op == D3DSIO_ENDIF)
        {
            if (brace_depth > 0) { emit( &w, "  }\n" ); brace_depth--; }
            pos += len;
            continue;
        }
        if (op == D3DSIO_TEXKILL && nops >= 1 && info.is_pixel)
        {
            format_src( op_tok[0], op_has_rel[0], op_rel[0], info.is_pixel, info.major_version, def_mask, s0 );
            emit( &w, "  if (any(lessThan((%s).xyz, vec3(0.0)))) discard;\n", s0 );
            pos += len;
            continue;
        }
        if (info.is_pixel && info.major_version < 2u && op == D3DSIO_TEX && nops == 1)
        {
            unsigned int sidx = reg_num( op_tok[0] ) & 7u;
            emit( &w, "  t%u = texture(s%u, t%u.xy);\n", sidx, sidx, sidx );
            pos += len;
            continue;
        }

        if (nops < 2)
        {
            pos += len;
            continue;
        }

        sat = ((op_tok[0] >> 20) & 1u) ? 1 : 0;
        format_reg_name( op_tok[0], op_has_rel[0], op_rel[0], info.is_pixel, info.major_version, 1, def_mask, dst );
        format_writemask( op_tok[0], mask, &mcnt );
        format_src( op_tok[1], op_has_rel[1], op_rel[1], info.is_pixel, info.major_version, def_mask, s0 );
        if (nops >= 3) format_src( op_tok[2], op_has_rel[2], op_rel[2], info.is_pixel, info.major_version, def_mask, s1 );
        if (nops >= 4) format_src( op_tok[3], op_has_rel[3], op_rel[3], info.is_pixel, info.major_version, def_mask, s2 );

        switch (op)
        {
        case D3DSIO_MOV:
            emit_assign( &w, dst, mask, sat, s0 );
            break;
        case D3DSIO_MOVA:
            snprintf( expr, sizeof(expr), "floor((%s) + 0.5)", s0 );
            emit_assign( &w, dst, mask, 0, expr );
            break;
        case D3DSIO_ADD:
            if (nops >= 3) { snprintf( expr, sizeof(expr), "%s + %s", s0, s1 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_SUB:
            if (nops >= 3) { snprintf( expr, sizeof(expr), "%s - %s", s0, s1 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_MUL:
            if (nops >= 3) { snprintf( expr, sizeof(expr), "%s * %s", s0, s1 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_MAD:
            if (nops >= 4) { snprintf( expr, sizeof(expr), "%s * %s + %s", s0, s1, s2 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_LRP:
            if (nops >= 4) { snprintf( expr, sizeof(expr), "mix(%s, %s, %s)", s2, s1, s0 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_DP3:
            if (nops >= 3) { snprintf( expr, sizeof(expr), "vec4(dot((%s).xyz, (%s).xyz))", s0, s1 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_DP4:
            if (nops >= 3) { snprintf( expr, sizeof(expr), "vec4(dot(%s, %s))", s0, s1 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_DP2ADD:
            if (nops >= 4) { snprintf( expr, sizeof(expr), "vec4(dot((%s).xy, (%s).xy) + (%s).x)", s0, s1, s2 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_CRS:
            if (nops >= 3) { snprintf( expr, sizeof(expr), "vec4(cross((%s).xyz, (%s).xyz), 0.0)", s0, s1 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_SGN:
            snprintf( expr, sizeof(expr), "sign(%s)", s0 );
            emit_assign( &w, dst, mask, sat, expr );
            break;
        case D3DSIO_SINCOS:
            snprintf( expr, sizeof(expr), "vec4(cos((%s).x), sin((%s).x), 0.0, 1.0)", s0, s0 );
            emit_assign( &w, dst, mask, sat, expr );
            break;
        case D3DSIO_LIT:
            snprintf( expr, sizeof(expr),
                      "vec4(1.0, max((%s).x, 0.0), ((%s).x > 0.0 && (%s).y > 0.0) ? pow(max((%s).y, 1e-6), clamp((%s).w, -128.0, 128.0)) : 0.0, 1.0)",
                      s0, s0, s0, s0, s0 );
            emit_assign( &w, dst, mask, sat, expr );
            break;
        case D3DSIO_DST:
            if (nops >= 3)
            {
                snprintf( expr, sizeof(expr), "vec4(1.0, (%s).y * (%s).y, (%s).z, (%s).w)", s0, s1, s0, s1 );
                emit_assign( &w, dst, mask, sat, expr );
            }
            break;
        case D3DSIO_RCP:
            snprintf( expr, sizeof(expr), "1.0 / (%s)", s0 );
            emit_assign( &w, dst, mask, sat, expr );
            break;
        case D3DSIO_RSQ:
            snprintf( expr, sizeof(expr), "inversesqrt(max(abs(%s), vec4(1e-6)))", s0 );
            emit_assign( &w, dst, mask, sat, expr );
            break;
        case D3DSIO_EXP:
        case D3DSIO_EXPP:
            snprintf( expr, sizeof(expr), "vec4(exp2((%s).x))", s0 );
            emit_assign( &w, dst, mask, sat, expr );
            break;
        case D3DSIO_LOG:
        case D3DSIO_LOGP:
            snprintf( expr, sizeof(expr), "vec4(log2(max(abs((%s).x), 1e-6)))", s0 );
            emit_assign( &w, dst, mask, sat, expr );
            break;
        case D3DSIO_POW:
            if (nops >= 3) { snprintf( expr, sizeof(expr), "vec4(pow(max(abs((%s).x), 1e-6), (%s).x))", s0, s1 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_ABS:
            snprintf( expr, sizeof(expr), "abs(%s)", s0 );
            emit_assign( &w, dst, mask, sat, expr );
            break;
        case D3DSIO_NRM:
            snprintf( expr, sizeof(expr), "vec4(normalize((%s).xyz), 0.0)", s0 );
            emit_assign( &w, dst, mask, sat, expr );
            break;
        case D3DSIO_MIN:
            if (nops >= 3) { snprintf( expr, sizeof(expr), "min(%s, %s)", s0, s1 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_MAX:
            if (nops >= 3) { snprintf( expr, sizeof(expr), "max(%s, %s)", s0, s1 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_FRC:
            snprintf( expr, sizeof(expr), "fract(%s)", s0 );
            emit_assign( &w, dst, mask, sat, expr );
            break;
        case D3DSIO_SLT:
            if (nops >= 3) { snprintf( expr, sizeof(expr), "vec4(lessThan(%s, %s))", s0, s1 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_SGE:
            if (nops >= 3) { snprintf( expr, sizeof(expr), "vec4(greaterThanEqual(%s, %s))", s0, s1 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_CMP:
            if (nops >= 4) { snprintf( expr, sizeof(expr), "mix(%s, %s, vec4(greaterThanEqual(%s, vec4(0.0))))", s2, s1, s0 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_CND:
            if (nops >= 4) { snprintf( expr, sizeof(expr), "mix(%s, %s, vec4(greaterThan(%s, vec4(0.5))))", s2, s1, s0 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_DSX:
            if (info.is_pixel) { snprintf( expr, sizeof(expr), "dFdx(%s)", s0 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_DSY:
            if (info.is_pixel) { snprintf( expr, sizeof(expr), "dFdy(%s)", s0 ); emit_assign( &w, dst, mask, sat, expr ); }
            break;
        case D3DSIO_M4x4:
            if (nops >= 3)
            {
                unsigned int c0 = reg_num( op_tok[2] ) & 255u;
                if (c0 > 252u) c0 = 252u;
                if (op_has_rel[2])
                {
                    char rc = rel_component( op_rel[2] );
                    snprintf( expr, sizeof(expr),
                              "vec4(dot(%s, c[clamp(int(a0.%c)+%u,0,255)]), dot(%s, c[clamp(int(a0.%c)+%u,0,255)]), dot(%s, c[clamp(int(a0.%c)+%u,0,255)]), dot(%s, c[clamp(int(a0.%c)+%u,0,255)]))",
                              s0, rc, c0, s0, rc, c0 + 1u, s0, rc, c0 + 2u, s0, rc, c0 + 3u );
                }
                else
                {
                    snprintf( expr, sizeof(expr),
                              "vec4(dot(%s, c[%u]), dot(%s, c[%u]), dot(%s, c[%u]), dot(%s, c[%u]))",
                              s0, c0, s0, c0 + 1u, s0, c0 + 2u, s0, c0 + 3u );
                }
                emit_assign( &w, dst, mask, sat, expr );
            }
            break;
        case D3DSIO_M4x3:
            if (nops >= 3)
            {
                unsigned int c0 = reg_num( op_tok[2] ) & 255u;
                if (c0 > 253u) c0 = 253u;
                if (op_has_rel[2])
                {
                    char rc = rel_component( op_rel[2] );
                    snprintf( expr, sizeof(expr),
                              "vec4(dot(%s, c[clamp(int(a0.%c)+%u,0,255)]), dot(%s, c[clamp(int(a0.%c)+%u,0,255)]), dot(%s, c[clamp(int(a0.%c)+%u,0,255)]), 1.0)",
                              s0, rc, c0, s0, rc, c0 + 1u, s0, rc, c0 + 2u );
                }
                else
                {
                    snprintf( expr, sizeof(expr),
                              "vec4(dot(%s, c[%u]), dot(%s, c[%u]), dot(%s, c[%u]), 1.0)",
                              s0, c0, s0, c0 + 1u, s0, c0 + 2u );
                }
                emit_assign( &w, dst, mask, sat, expr );
            }
            break;
        case D3DSIO_M3x3:
            if (nops >= 3)
            {
                unsigned int c0 = reg_num( op_tok[2] ) & 255u;
                if (c0 > 253u) c0 = 253u;
                if (op_has_rel[2])
                {
                    char rc = rel_component( op_rel[2] );
                    snprintf( expr, sizeof(expr),
                              "vec4(dot((%s).xyz, c[clamp(int(a0.%c)+%u,0,255)].xyz), dot((%s).xyz, c[clamp(int(a0.%c)+%u,0,255)].xyz), dot((%s).xyz, c[clamp(int(a0.%c)+%u,0,255)].xyz), 1.0)",
                              s0, rc, c0, s0, rc, c0 + 1u, s0, rc, c0 + 2u );
                }
                else
                {
                    snprintf( expr, sizeof(expr),
                              "vec4(dot((%s).xyz, c[%u].xyz), dot((%s).xyz, c[%u].xyz), dot((%s).xyz, c[%u].xyz), 1.0)",
                              s0, c0, s0, c0 + 1u, s0, c0 + 2u );
                }
                emit_assign( &w, dst, mask, sat, expr );
            }
            break;
        case D3DSIO_TEXCOORD:
            if (info.is_pixel && info.major_version < 2u && nops >= 2)
                emit_assign( &w, dst, mask, sat, s0 );
            break;
        case D3DSIO_TEX:
        case D3DSIO_TEXLDD:
            if (nops >= 3)
            {
                char samp[64];
                format_reg_name( op_tok[2], 0, 0, info.is_pixel, info.major_version, 0, def_mask, samp );
                snprintf( expr, sizeof(expr), "texture(%s, (%s).xy)", samp, s0 );
                emit_assign( &w, dst, mask, sat, expr );
            }
            else if (info.is_pixel && info.major_version < 2u && nops == 2)
            {
                unsigned int sidx = reg_num( op_tok[0] ) & 7u;
                snprintf( expr, sizeof(expr), "texture(s%u, (%s).xy)", sidx, s0 );
                emit_assign( &w, dst, mask, sat, expr );
            }
            break;
        case D3DSIO_TEXLDL:
            if (nops >= 3)
            {
                char samp[64];
                format_reg_name( op_tok[2], 0, 0, info.is_pixel, info.major_version, 0, def_mask, samp );
                snprintf( expr, sizeof(expr), "textureLod(%s, (%s).xy, (%s).w)", samp, s0, s0 );
                emit_assign( &w, dst, mask, sat, expr );
            }
            break;
        default:
            break;
        }
        pos += len;
    }

    while (brace_depth > 0)
    {
        emit( &w, "  }\n" );
        brace_depth--;
    }
    if (info.is_pixel && info.major_version < 2u)
        emit( &w, "  oC0 = r0;\n" );
    if (!info.is_pixel && pos_out_reg >= 0)
        emit( &w, "  gl_Position = o%d;\n", pos_out_reg );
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
