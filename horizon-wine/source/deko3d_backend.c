#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "deko3d_backend.h"
#include "deko3d_loading.h"
#include "deko3d_shader.h"
#include "deko3d_unixlib.h"
#include "launcher_settings.h"

#ifdef WINE_NX_DEKO3D
#include <switch.h>
#include <deko3d.h>
#include <SDL.h>
#include <SDL_ttf.h>
#endif

static struct deko3d_backend_state backend_state;

#ifdef WINE_NX_DEKO3D
#define DEKO3D_FB_COUNT 2u
#define DEKO3D_CODE_POOL_SIZE      (32u * 1024u * 1024u)
#define DEKO3D_DATA_POOL_SIZE      (16u * 1024u * 1024u)
#define DEKO3D_CMD_POOL_SIZE       (2u * 1024u * 1024u)
#define DEKO3D_UPLOAD_CMD_SIZE     (64u * 1024u)
#define DEKO3D_UBO_POOL_SIZE       (64u * 1024u)
#define DEKO3D_TEX_POOL_SIZE       (128u * 1024u * 1024u)
#define DEKO3D_TEX_STAGE_SIZE      (8u * 1024u * 1024u)
#define DEKO3D_MAX_GPU_SHADERS     8192u
#define DEKO3D_MAX_GPU_TEXTURES    4096u
#define DEKO3D_MAX_GPU_SAMPLERS    16u

static DkDevice deko_device;
static DkQueue deko_queue;
static DkMemBlock deko_code_mem;
static DkMemBlock deko_data_mem;
static DkMemBlock deko_cmd_mem;
static DkMemBlock deko_upload_cmd_mem;
static DkMemBlock deko_ubo_mem;
static DkMemBlock deko_tex_mem;
static DkMemBlock deko_tex_stage_mem;
static DkMemBlock deko_desc_mem;
static DkMemBlock deko_fb_mem;
static DkMemBlock deko_loading_mem;
static DkCmdBuf deko_cmdbuf;
static DkCmdBuf deko_upload_cmdbuf;
static DkImage deko_color_imgs[DEKO3D_FB_COUNT];
static DkImage deko_depth_img;
static DkSwapchain deko_swapchain;
static int deko_frame_slot = -1;
static uint32_t deko_code_cursor;
static uint32_t deko_data_cursor;
static uint32_t deko_tex_cursor;
static uint32_t deko_sampler_desc_offset;
static DkShader deko_shaders[DEKO3D_MAX_GPU_SHADERS];
static int deko_shader_loaded[DEKO3D_MAX_GPU_SHADERS];
static DkShader deko_ffp_vs;
static DkShader deko_ffp_ps;
static int deko_ffp_ready;
static int deko_ffp_tried;
static int deko_ffp_has_diffuse;
static int deko_ffp_is_rhw;
static DkImage deko_textures[DEKO3D_MAX_GPU_TEXTURES];
static uint32_t deko_tex_w[DEKO3D_MAX_GPU_TEXTURES];
static uint32_t deko_tex_h[DEKO3D_MAX_GPU_TEXTURES];
static uint32_t deko_tex_fmt[DEKO3D_MAX_GPU_TEXTURES];
static int deko_tex_loaded[DEKO3D_MAX_GPU_TEXTURES];
static int deko_tex_is_rt[DEKO3D_MAX_GPU_TEXTURES];
static uint32_t deko_active_rt_tex;
static uint64_t deko_loading_last_ns;
static DkVtxBufferState deko_vbo_states[16];
static uint64_t deko_vbo_addrs[16];
static uint32_t deko_vbo_sizes[16];
static uint64_t deko_ibo_addr;
static int deko_ibo_32;
static uint32_t deko_tex_bound[16];
static DkVtxAttribState deko_vtx_attribs[16];
static uint32_t deko_vtx_attrib_count;
static int deko_has_vs;
static int deko_has_ps;
static int deko_has_vbo;
static int deko_has_ibo;
static uint32_t deko_draws_submitted;
static uint32_t deko_draws_skipped;
static DkDepthStencilState deko_ds_state;
static DkColorState deko_color_state;
static DkBlendState deko_blend_state;
static DkRasterizerState deko_rast_state;
static int deko_state_initialized;
static int deko_alpha_test_enable;
static uint32_t deko_alpha_func;
static float deko_alpha_ref;
static int deko_sep_alpha_blend;
#endif

#define DEKO3D_PACK_MAGIC   0x43534B44u /* "DKSC" */
#define DEKO3D_PACK_VERSION 1u

struct deko3d_pack_entry
{
    uint64_t hash;
    uint64_t offset;
    uint32_t size;
};

struct deko3d_pack_index
{
    char path[832];
    int loaded;
    struct deko3d_pack_entry *entries;
    size_t count;
    size_t cap;
};

static char deko_game_name[128] = "default";
static struct deko3d_pack_index deko_pack;

static void pack_reset( void )
{
    free( deko_pack.entries );
    memset( &deko_pack, 0, sizeof(deko_pack) );
}

static int pack_append_entry( uint64_t hash, uint64_t offset, uint32_t size )
{
    if (deko_pack.count >= deko_pack.cap)
    {
        size_t new_cap = deko_pack.cap ? deko_pack.cap * 2u : 128u;
        struct deko3d_pack_entry *grown = realloc( deko_pack.entries, new_cap * sizeof(*grown) );
        if (!grown) return 0;
        deko_pack.entries = grown;
        deko_pack.cap = new_cap;
    }
    deko_pack.entries[deko_pack.count].hash = hash;
    deko_pack.entries[deko_pack.count].offset = offset;
    deko_pack.entries[deko_pack.count].size = size;
    deko_pack.count++;
    return 1;
}

static const struct deko3d_pack_entry *pack_find_entry( uint64_t hash )
{
    size_t i;
    for (i = 0; i < deko_pack.count; i++)
        if (deko_pack.entries[i].hash == hash)
            return &deko_pack.entries[i];
    return NULL;
}

static void pack_ensure_loaded( const char *pack_path )
{
    FILE *f;
    uint32_t hdr[4];
    long file_size;

    if (!pack_path || !pack_path[0]) return;
    if (deko_pack.loaded && !strcmp( deko_pack.path, pack_path )) return;

    pack_reset();
    snprintf( deko_pack.path, sizeof(deko_pack.path), "%s", pack_path );
    deko_pack.loaded = 1;

    f = fopen( pack_path, "rb" );
    if (!f) return;
    if (fseek( f, 0, SEEK_END ) || (file_size = ftell( f )) < 16 || fseek( f, 0, SEEK_SET ))
    {
        fclose( f );
        return;
    }
    if (fread( hdr, sizeof(uint32_t), 4, f ) != 4 ||
        hdr[0] != DEKO3D_PACK_MAGIC || hdr[1] != DEKO3D_PACK_VERSION)
    {
        fclose( f );
        return;
    }
    while (1)
    {
        uint64_t hash = 0;
        uint32_t rec[2];
        long data_off;

        if (fread( &hash, sizeof(hash), 1, f ) != 1 ||
            fread( rec, sizeof(uint32_t), 2, f ) != 2)
            break;
        data_off = ftell( f );
        if (data_off < 0 || rec[0] < DEKO3D_DKSH_MIN_SIZE || rec[0] > 16u * 1024u * 1024u ||
            rec[1] != DEKO3D_DKSH_MAGIC || (uint64_t)data_off + (uint64_t)rec[0] > (uint64_t)file_size)
            break;
        if (!pack_find_entry( hash ))
            pack_append_entry( hash, (uint64_t)data_off, rec[0] );
        if (fseek( f, (long)rec[0], SEEK_CUR )) break;
    }
    fclose( f );
}

static void sanitize_token( const char *src, size_t len, char *out, size_t out_size )
{
    size_t i, j = 0;
    for (i = 0; i < len && j + 1 < out_size; i++)
    {
        unsigned char c = (unsigned char)src[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-')
            out[j++] = (char)c;
        else if (c == ' ' || c == '.')
        {
            if (j > 0 && out[j - 1] != '_') out[j++] = '_';
        }
    }
    while (j > 0 && out[j - 1] == '_') j--;
    out[j] = 0;
}

static int is_generic_exe_stem( const char *stem )
{
    static const char *const generic[] = {
        "game", "launcher", "main", "start", "app", "client", "bin", "run"
    };
    size_t i;
    for (i = 0; i < sizeof(generic) / sizeof(generic[0]); i++)
    {
        const char *a = stem, *b = generic[i];
        while (*a && *b)
        {
            char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
            if (ca != *b) break;
            a++; b++;
        }
        if (!*a && !*b) return 1;
    }
    return 0;
}

void deko3d_backend_set_game_name( const char *target_path )
{
    const char *base, *dot, *slash1 = NULL, *slash2 = NULL, *p;
    char stem[64] = "", parent[64] = "";

    if (!target_path || !target_path[0])
    {
        snprintf( deko_game_name, sizeof(deko_game_name), "default" );
        return;
    }
    for (p = target_path; *p; p++)
    {
        if (*p == '/' || *p == '\\')
        {
            slash2 = slash1;
            slash1 = p;
        }
    }
    base = slash1 ? slash1 + 1 : target_path;
    dot = strrchr( base, '.' );
    sanitize_token( base, dot ? (size_t)(dot - base) : strlen( base ), stem, sizeof(stem) );
    if (!stem[0]) snprintf( stem, sizeof(stem), "default" );

    if (is_generic_exe_stem( stem ) && slash1 && slash2 && slash1 > slash2 + 1)
    {
        sanitize_token( slash2 + 1, (size_t)(slash1 - (slash2 + 1)), parent, sizeof(parent) );
    }
    if (parent[0])
        snprintf( deko_game_name, sizeof(deko_game_name), "%s_%s", parent, stem );
    else
        snprintf( deko_game_name, sizeof(deko_game_name), "%s", stem );
}

static int make_directory( const char *path )
{
    if (!mkdir( path, 0777 ) || errno == EEXIST) return 1;
    return 0;
}

static int make_directories( const char *path )
{
    char copy[768], *p;

    if (!path || strlen( path ) >= sizeof(copy)) return 0;
    strcpy( copy, path );
    for (p = strchr( copy, '/' ); p; p = strchr( p + 1, '/' ))
    {
        if (p == copy || p[-1] == ':') continue;
        *p = 0;
        if (!make_directory( copy )) return 0;
        *p = '/';
    }
    return make_directory( copy );
}

int deko3d_backend_available( void )
{
#ifdef WINE_NX_DEKO3D
    return 1;
#else
    return 0;
#endif
}

uint64_t deko3d_shader_hash( const void *bytecode, size_t size )
{
    const unsigned char *bytes = (const unsigned char *)bytecode;
    uint64_t salt = (size >= 4 && bytes[2] == 0xFFu && bytes[3] == 0xFFu && bytes[1] < 2u)
                        ? 0x0500000000000000ULL
                        : 0x0400000000000000ULL;
    uint64_t hash = 14695981039346656037ULL ^ salt;
    size_t i;

    if (!bytes || !size) return 0;
    for (i = 0; i < size; i++)
    {
        hash ^= (uint64_t)bytes[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

int deko3d_dksh_valid( const void *data, size_t size )
{
    const unsigned char *bytes = (const unsigned char *)data;
    uint32_t magic;

    if (!bytes || size < DEKO3D_DKSH_MIN_SIZE) return 0;
    magic = (uint32_t)bytes[0] |
            ((uint32_t)bytes[1] << 8) |
            ((uint32_t)bytes[2] << 16) |
            ((uint32_t)bytes[3] << 24);
    return magic == DEKO3D_DKSH_MAGIC;
}

int deko3d_shader_cache_pack_path( const char *runtime_dir, char *out, size_t out_size )
{
    int length;

    if (!runtime_dir || !runtime_dir[0] || !out || !out_size) return 0;
    length = snprintf( out, out_size, "%s/cache/deko3d/%s.bin",
                       runtime_dir, deko_game_name[0] ? deko_game_name : "default" );
    return length > 0 && (size_t)length < out_size;
}

int deko3d_shader_cache_path( const char *runtime_dir, uint64_t hash, char *out, size_t out_size )
{
    int length;

    if (!runtime_dir || !runtime_dir[0] || !hash || !out || !out_size) return 0;
    length = snprintf( out, out_size, "%s/cache/deko3d/_tmp_%016llx.dksh",
                       runtime_dir, (unsigned long long)hash );
    return length > 0 && (size_t)length < out_size;
}

int deko3d_shader_cache_store( const char *runtime_dir, uint64_t hash, const void *dksh_data, size_t dksh_size )
{
    char folder[768], pack_path[832];
    FILE *file;
    uint32_t rec[2];
    long data_off;
    int ok = 0;

    if (!hash || !deko3d_dksh_valid( dksh_data, dksh_size ) || dksh_size > 16u * 1024u * 1024u)
        return 0;
    if ((size_t)snprintf( folder, sizeof(folder), "%s/cache/deko3d", runtime_dir ) >= sizeof(folder) ||
        !make_directories( folder ) ||
        !deko3d_shader_cache_pack_path( runtime_dir, pack_path, sizeof(pack_path) ))
        return 0;

    pack_ensure_loaded( pack_path );
    if (pack_find_entry( hash )) return 1;

    file = fopen( pack_path, "r+b" );
    if (!file)
    {
        uint32_t hdr[4] = { DEKO3D_PACK_MAGIC, DEKO3D_PACK_VERSION, 0u, 0u };
        file = fopen( pack_path, "wb" );
        if (!file) return 0;
        if (fwrite( hdr, sizeof(uint32_t), 4, file ) != 4)
        {
            fclose( file );
            remove( pack_path );
            return 0;
        }
    }
    else
    {
        if (fseek( file, 0, SEEK_END ))
        {
            fclose( file );
            return 0;
        }
    }

    rec[0] = (uint32_t)dksh_size;
    rec[1] = DEKO3D_DKSH_MAGIC;
    if (fwrite( &hash, sizeof(hash), 1, file ) == 1 &&
        fwrite( rec, sizeof(uint32_t), 2, file ) == 2)
    {
        data_off = ftell( file );
        if (data_off >= 16 &&
            fwrite( dksh_data, 1, dksh_size, file ) == dksh_size &&
            !fflush( file ))
        {
            ok = 1;
        }
    }
    if (fclose( file )) ok = 0;
    if (ok) pack_append_entry( hash, (uint64_t)data_off, (uint32_t)dksh_size );
    return ok;
}

int deko3d_shader_cache_lookup( const char *runtime_dir, uint64_t hash, void **out_data, size_t *out_size )
{
    char pack_path[832];
    const struct deko3d_pack_entry *entry;
    FILE *file;
    void *buffer;

    if (!out_data || !out_size) return 0;
    *out_data = NULL;
    *out_size = 0;
    if (!hash || !deko3d_shader_cache_pack_path( runtime_dir, pack_path, sizeof(pack_path) ))
    {
        backend_state.cache_misses++;
        return 0;
    }

    pack_ensure_loaded( pack_path );
    entry = pack_find_entry( hash );
    if (!entry || entry->size < DEKO3D_DKSH_MIN_SIZE)
    {
        backend_state.cache_misses++;
        return 0;
    }
    file = fopen( pack_path, "rb" );
    if (!file)
    {
        backend_state.cache_misses++;
        return 0;
    }
    buffer = malloc( entry->size );
    if (!buffer || fseek( file, (long)entry->offset, SEEK_SET ) ||
        fread( buffer, 1, entry->size, file ) != entry->size ||
        !deko3d_dksh_valid( buffer, entry->size ))
    {
        fclose( file );
        free( buffer );
        backend_state.cache_misses++;
        return 0;
    }
    fclose( file );
    *out_data = buffer;
    *out_size = entry->size;
    backend_state.cache_hits++;
    return 1;
}

int deko3d_backend_payload_ready( const char *runtime_dir, unsigned short machine )
{
    const char *dir = launcher_deko3d_directory( machine );
    char path[832];
    struct stat st;

    if (!runtime_dir || !runtime_dir[0] || !dir) return 0;
    if ((size_t)snprintf( path, sizeof(path), "%s/drive_c/%s/d3d9.dll", runtime_dir, dir ) >= sizeof(path))
        return 0;
    return !stat( path, &st ) && S_ISREG( st.st_mode );
}

#ifdef WINE_NX_DEKO3D
static uint32_t align_up( uint32_t value, uint32_t align )
{
    return (value + align - 1u) & ~(align - 1u);
}

static DkPrimitive map_d3d9_primitive( uint32_t prim_type, uint32_t prim_count, uint32_t *vertex_count )
{
    switch (prim_type)
    {
    case 1: *vertex_count = prim_count; return DkPrimitive_Points;
    case 2: *vertex_count = prim_count * 2u; return DkPrimitive_Lines;
    case 3: *vertex_count = prim_count + 1u; return DkPrimitive_LineStrip;
    case 5: *vertex_count = prim_count + 2u; return DkPrimitive_TriangleStrip;
    case 6: *vertex_count = prim_count + 2u; return DkPrimitive_TriangleFan;
    case 4:
    default: *vertex_count = prim_count * 3u; return DkPrimitive_Triangles;
    }
}
#endif

#ifdef WINE_NX_DEKO3D
extern void *wine_nx_gl_acquire_window( void ) __attribute__((weak));
extern void wine_nx_gl_release_window( void ) __attribute__((weak));
static int deko_window_acquired;
#endif

int deko3d_backend_create_swapchain( uint32_t width, uint32_t height )
{
    if (!width) width = 1280;
    if (!height) height = 720;
    deko3d_backend_destroy_swapchain();
    backend_state.swapchain_width = width;
    backend_state.swapchain_height = height;

#ifdef WINE_NX_DEKO3D
    if (backend_state.native_device_ready)
    {
        DkImageLayoutMaker layout_maker;
        DkImageLayout color_layout, depth_layout;
        DkMemBlockMaker mem_maker;
        DkSwapchainMaker sc_maker;
        DkImage const *fb_ptrs[DEKO3D_FB_COUNT];
        NWindow *win = NULL;
        uint32_t color_size, depth_size, total_size, i;

        if (&wine_nx_gl_acquire_window)
        {
            win = (NWindow *)wine_nx_gl_acquire_window();
            if (win) deko_window_acquired = 1;
        }
        if (!win) win = nwindowGetDefault();

        dkImageLayoutMakerDefaults( &layout_maker, deko_device );
        layout_maker.flags = DkImageFlags_UsageRender | DkImageFlags_UsagePresent |
                             DkImageFlags_Usage2DEngine | DkImageFlags_HwCompression;
        layout_maker.format = DkImageFormat_RGBA8_Unorm;
        layout_maker.dimensions[0] = width;
        layout_maker.dimensions[1] = height;
        dkImageLayoutInitialize( &color_layout, &layout_maker );
        color_size = align_up( (uint32_t)dkImageLayoutGetSize( &color_layout ), DK_MEMBLOCK_ALIGNMENT );

        dkImageLayoutMakerDefaults( &layout_maker, deko_device );
        layout_maker.flags = DkImageFlags_UsageRender | DkImageFlags_HwCompression;
        layout_maker.format = DkImageFormat_Z24S8;
        layout_maker.dimensions[0] = width;
        layout_maker.dimensions[1] = height;
        dkImageLayoutInitialize( &depth_layout, &layout_maker );
        depth_size = align_up( (uint32_t)dkImageLayoutGetSize( &depth_layout ), DK_MEMBLOCK_ALIGNMENT );

        total_size = color_size * DEKO3D_FB_COUNT + depth_size;
        dkMemBlockMakerDefaults( &mem_maker, deko_device, total_size );
        mem_maker.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
        deko_fb_mem = dkMemBlockCreate( &mem_maker );
        if (!deko_fb_mem)
        {
            if (deko_window_acquired && &wine_nx_gl_release_window) wine_nx_gl_release_window();
            deko_window_acquired = 0;
            return 0;
        }

        for (i = 0; i < DEKO3D_FB_COUNT; i++)
        {
            dkImageInitialize( &deko_color_imgs[i], &color_layout, deko_fb_mem, i * color_size );
            fb_ptrs[i] = &deko_color_imgs[i];
        }
        dkImageInitialize( &deko_depth_img, &depth_layout, deko_fb_mem, DEKO3D_FB_COUNT * color_size );

        dkSwapchainMakerDefaults( &sc_maker, deko_device, win, fb_ptrs, DEKO3D_FB_COUNT );
        deko_swapchain = dkSwapchainCreate( &sc_maker );
        if (!deko_swapchain)
        {
            dkMemBlockDestroy( deko_fb_mem );
            deko_fb_mem = NULL;
            if (deko_window_acquired && &wine_nx_gl_release_window) wine_nx_gl_release_window();
            deko_window_acquired = 0;
            return 0;
        }
        backend_state.swapchain_ready = 1;
        return 1;
    }
#endif

    backend_state.swapchain_ready = 1;
    return 1;
}

void deko3d_backend_destroy_swapchain( void )
{
#ifdef WINE_NX_DEKO3D
    if (deko_queue) dkQueueWaitIdle( deko_queue );
    if (deko_loading_mem) { dkMemBlockDestroy( deko_loading_mem ); deko_loading_mem = NULL; }
    if (deko_swapchain) { dkSwapchainDestroy( deko_swapchain ); deko_swapchain = NULL; }
    if (deko_fb_mem) { dkMemBlockDestroy( deko_fb_mem ); deko_fb_mem = NULL; }
    if (deko_window_acquired && &wine_nx_gl_release_window) wine_nx_gl_release_window();
    deko_window_acquired = 0;
    deko_frame_slot = -1;
    deko_loading_last_ns = 0;
#endif
    backend_state.swapchain_ready = 0;
}

#ifdef WINE_NX_DEKO3D
static void deko_init_render_states( void )
{
    if (deko_state_initialized) return;
    dkDepthStencilStateDefaults( &deko_ds_state );
    deko_ds_state.depthTestEnable = false;
    deko_ds_state.depthWriteEnable = false;
    deko_ds_state.depthCompareOp = DkCompareOp_Lequal;

    dkRasterizerStateDefaults( &deko_rast_state );
    deko_rast_state.cullMode = DkFace_None;

    dkColorStateDefaults( &deko_color_state );
    deko_color_state.blendEnableMask = 0u;
    deko_color_state.alphaCompareOp = DkCompareOp_Always;

    dkBlendStateDefaults( &deko_blend_state );
    deko_blend_state.colorBlendOp = DkBlendOp_Add;
    deko_blend_state.srcColorBlendFactor = DkBlendFactor_One;
    deko_blend_state.dstColorBlendFactor = DkBlendFactor_Zero;
    deko_blend_state.alphaBlendOp = DkBlendOp_Add;
    deko_blend_state.srcAlphaBlendFactor = DkBlendFactor_One;
    deko_blend_state.dstAlphaBlendFactor = DkBlendFactor_Zero;

    deko_alpha_test_enable = 0;
    deko_alpha_func = 8u; /* D3DCMP_ALWAYS */
    deko_alpha_ref = 0.0f;
    deko_sep_alpha_blend = 0;
    deko_state_initialized = 1;
}

static DkBlendFactor map_d3d9_blend( uint32_t v )
{
    if (v >= 1u && v <= 11u) return (DkBlendFactor)v;
    if (v == 14u) return DkBlendFactor_ConstColor;
    if (v == 15u) return DkBlendFactor_InvConstColor;
    return DkBlendFactor_One;
}

static DkBlendOp map_d3d9_blend_op( uint32_t v )
{
    if (v >= 1u && v <= 5u) return (DkBlendOp)v;
    return DkBlendOp_Add;
}
#endif

int deko3d_backend_begin_frame( void )
{
#ifdef WINE_NX_DEKO3D
    if (deko_swapchain && deko_cmdbuf && deko_frame_slot < 0)
    {
        DkImageView color_view, depth_view;
        DkViewport vp = { 0.0f, 0.0f, (float)backend_state.swapchain_width, (float)backend_state.swapchain_height, 0.0f, 1.0f };
        DkScissor sc = { 0, 0, backend_state.swapchain_width, backend_state.swapchain_height };
        DkColorWriteState color_write;
        DkVtxAttribState fallback_attrib = { 0, 0, 0, DkVtxAttribSize_3x32, DkVtxAttribType_Float, 0 };
        uint32_t s;

        deko_has_vs = 0;
        deko_has_ps = 0;
        deko_init_render_states();

        deko_frame_slot = dkQueueAcquireImage( deko_queue, deko_swapchain );
        dkCmdBufClear( deko_cmdbuf );
        dkCmdBufBarrier( deko_cmdbuf, DkBarrier_None,
                         DkInvalidateFlags_Image | DkInvalidateFlags_Shader |
                         DkInvalidateFlags_Descriptors | DkInvalidateFlags_L2Cache );
        dkImageViewDefaults( &color_view, &deko_color_imgs[deko_frame_slot] );
        dkImageViewDefaults( &depth_view, &deko_depth_img );
        dkCmdBufBindRenderTarget( deko_cmdbuf, &color_view, &depth_view );
        dkCmdBufClearDepthStencil( deko_cmdbuf, true, 1.0f, 0xFFu, 0u );
        dkCmdBufSetViewports( deko_cmdbuf, 0, &vp, 1 );
        dkCmdBufSetScissors( deko_cmdbuf, 0, &sc, 1 );

        if (deko_desc_mem)
        {
            DkGpuAddr base = dkMemBlockGetGpuAddr( deko_desc_mem );
            dkCmdBufBindImageDescriptorSet( deko_cmdbuf, base, DEKO3D_MAX_GPU_TEXTURES );
            dkCmdBufBindSamplerDescriptorSet( deko_cmdbuf, base + deko_sampler_desc_offset, DEKO3D_MAX_GPU_SAMPLERS );
        }
        if (deko_ubo_mem)
        {
            DkGpuAddr ubo_base = dkMemBlockGetGpuAddr( deko_ubo_mem );
            dkCmdBufBindUniformBuffer( deko_cmdbuf, DkStage_Vertex, 0, ubo_base, 16384u );
            dkCmdBufBindUniformBuffer( deko_cmdbuf, DkStage_Fragment, 0, ubo_base + 16384u, 16384u );
        }

        dkColorWriteStateDefaults( &color_write );
        dkCmdBufBindRasterizerState( deko_cmdbuf, &deko_rast_state );
        dkCmdBufBindColorState( deko_cmdbuf, &deko_color_state );
        dkCmdBufBindBlendStates( deko_cmdbuf, 0, &deko_blend_state, 1 );
        dkCmdBufSetAlphaRef( deko_cmdbuf, deko_alpha_ref );
        dkCmdBufBindColorWriteState( deko_cmdbuf, &color_write );
        dkCmdBufBindDepthStencilState( deko_cmdbuf, &deko_ds_state );
        if (deko_vtx_attrib_count)
            dkCmdBufBindVtxAttribState( deko_cmdbuf, deko_vtx_attribs, deko_vtx_attrib_count );
        else
            dkCmdBufBindVtxAttribState( deko_cmdbuf, &fallback_attrib, 1 );

        /* Re-bind persistent D3D9 VBOs, IBO, and textures for this frame's cmdbuf. */
        deko_has_vbo = 0;
        dkCmdBufBindVtxBufferState( deko_cmdbuf, deko_vbo_states, 16 );
        for (s = 0; s < 16u; s++)
        {
            if (deko_vbo_addrs[s] && deko_vbo_sizes[s] && deko_vbo_states[s].stride)
            {
                dkCmdBufBindVtxBuffer( deko_cmdbuf, s, (DkGpuAddr)deko_vbo_addrs[s], deko_vbo_sizes[s] );
                deko_has_vbo = 1;
            }
        }
        if (deko_ibo_addr)
        {
            dkCmdBufBindIdxBuffer( deko_cmdbuf, deko_ibo_32 ? DkIdxFormat_Uint32 : DkIdxFormat_Uint16,
                                   (DkGpuAddr)deko_ibo_addr );
            deko_has_ibo = 1;
        }
        else deko_has_ibo = 0;
        for (s = 0; s < 16u; s++)
        {
            uint32_t tid = deko_tex_bound[s];
            if (tid && tid <= DEKO3D_MAX_GPU_TEXTURES && deko_tex_loaded[tid - 1u])
            {
                DkResHandle h = dkMakeTextureHandle( tid - 1u, 0u );
                dkCmdBufBindTextures( deko_cmdbuf, DkStage_Fragment, s, &h, 1 );
            }
        }
    }
#endif
    return backend_state.swapchain_ready;
}

void deko3d_backend_set_render_state( uint32_t state, uint32_t value )
{
#ifdef WINE_NX_DEKO3D
    int ds_dirty = 0, color_dirty = 0, blend_dirty = 0, alpha_ref_dirty = 0;
    deko_init_render_states();

    switch (state)
    {
    case 7u: /* D3DRS_ZENABLE */
        deko_ds_state.depthTestEnable = (value != 0u);
        ds_dirty = 1;
        break;
    case 14u: /* D3DRS_ZWRITEENABLE */
        deko_ds_state.depthWriteEnable = (value != 0u);
        ds_dirty = 1;
        break;
    case 23u: /* D3DRS_ZFUNC */
        if (value >= 1u && value <= 8u)
        {
            deko_ds_state.depthCompareOp = (DkCompareOp)value;
            ds_dirty = 1;
        }
        break;
    case 15u: /* D3DRS_ALPHATESTENABLE */
        deko_alpha_test_enable = (value != 0u);
        deko_color_state.alphaCompareOp = deko_alpha_test_enable ? (DkCompareOp)deko_alpha_func : DkCompareOp_Always;
        color_dirty = 1;
        break;
    case 24u: /* D3DRS_ALPHAREF */
        deko_alpha_ref = (float)(value & 0xFFu) / 255.0f;
        alpha_ref_dirty = 1;
        break;
    case 25u: /* D3DRS_ALPHAFUNC */
        if (value >= 1u && value <= 8u)
        {
            deko_alpha_func = value;
            if (deko_alpha_test_enable)
            {
                deko_color_state.alphaCompareOp = (DkCompareOp)deko_alpha_func;
                color_dirty = 1;
            }
        }
        break;
    case 27u: /* D3DRS_ALPHABLENDENABLE */
        dkColorStateSetBlendEnable( &deko_color_state, 0, value != 0u );
        color_dirty = 1;
        break;
    case 19u: /* D3DRS_SRCBLEND */
        deko_blend_state.srcColorBlendFactor = map_d3d9_blend( value );
        if (!deko_sep_alpha_blend) deko_blend_state.srcAlphaBlendFactor = deko_blend_state.srcColorBlendFactor;
        blend_dirty = 1;
        break;
    case 20u: /* D3DRS_DESTBLEND */
        deko_blend_state.dstColorBlendFactor = map_d3d9_blend( value );
        if (!deko_sep_alpha_blend) deko_blend_state.dstAlphaBlendFactor = deko_blend_state.dstColorBlendFactor;
        blend_dirty = 1;
        break;
    case 171u: /* D3DRS_BLENDOP */
        deko_blend_state.colorBlendOp = map_d3d9_blend_op( value );
        if (!deko_sep_alpha_blend) deko_blend_state.alphaBlendOp = deko_blend_state.colorBlendOp;
        blend_dirty = 1;
        break;
    case 206u: /* D3DRS_SEPARATEALPHABLENDENABLE */
        deko_sep_alpha_blend = (value != 0u);
        if (!deko_sep_alpha_blend)
        {
            deko_blend_state.srcAlphaBlendFactor = deko_blend_state.srcColorBlendFactor;
            deko_blend_state.dstAlphaBlendFactor = deko_blend_state.dstColorBlendFactor;
            deko_blend_state.alphaBlendOp = deko_blend_state.colorBlendOp;
            blend_dirty = 1;
        }
        break;
    case 207u: /* D3DRS_SRCBLENDALPHA */
        deko_blend_state.srcAlphaBlendFactor = map_d3d9_blend( value );
        blend_dirty = 1;
        break;
    case 208u: /* D3DRS_DESTBLENDALPHA */
        deko_blend_state.dstAlphaBlendFactor = map_d3d9_blend( value );
        blend_dirty = 1;
        break;
    case 209u: /* D3DRS_BLENDOPALPHA */
        deko_blend_state.alphaBlendOp = map_d3d9_blend_op( value );
        blend_dirty = 1;
        break;
    default:
        break;
    }

    if (deko_swapchain && deko_cmdbuf && deko_frame_slot >= 0)
    {
        if (ds_dirty) dkCmdBufBindDepthStencilState( deko_cmdbuf, &deko_ds_state );
        if (color_dirty) dkCmdBufBindColorState( deko_cmdbuf, &deko_color_state );
        if (blend_dirty) dkCmdBufBindBlendStates( deko_cmdbuf, 0, &deko_blend_state, 1 );
        if (alpha_ref_dirty) dkCmdBufSetAlphaRef( deko_cmdbuf, deko_alpha_ref );
    }
#else
    (void)state; (void)value;
#endif
}

void deko3d_backend_clear( uint32_t flags, uint32_t color_argb, float z, uint32_t stencil )
{
#ifdef WINE_NX_DEKO3D
    if (deko_swapchain && deko_cmdbuf)
    {
        if (deko_frame_slot < 0) deko3d_backend_begin_frame();
        if (flags & 1u)
        {
            float r = ((color_argb >> 16) & 0xFFu) / 255.0f;
            float g = ((color_argb >> 8) & 0xFFu) / 255.0f;
            float b = (color_argb & 0xFFu) / 255.0f;
            float a = ((color_argb >> 24) & 0xFFu) / 255.0f;
            dkCmdBufClearColorFloat( deko_cmdbuf, 0, DkColorMask_RGBA, r, g, b, a );
        }
        if (flags & 6u)
            dkCmdBufClearDepthStencil( deko_cmdbuf, (flags & 2u) != 0, z, (flags & 4u) ? 0xFFu : 0u, stencil & 0xFFu );
    }
#else
    (void)flags; (void)color_argb; (void)z; (void)stencil;
#endif
}

void deko3d_backend_set_viewport( float x, float y, float w, float h, float min_z, float max_z )
{
#ifdef WINE_NX_DEKO3D
    if (deko_swapchain && deko_cmdbuf)
    {
        DkViewport vp = { x, y, w, h, min_z, max_z };
        DkScissor sc = { (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h };
        if (deko_frame_slot < 0) deko3d_backend_begin_frame();
        dkCmdBufSetViewports( deko_cmdbuf, 0, &vp, 1 );
        dkCmdBufSetScissors( deko_cmdbuf, 0, &sc, 1 );
    }
#else
    (void)x; (void)y; (void)w; (void)h; (void)min_z; (void)max_z;
#endif
}

int deko3d_backend_upload_buffer( uint32_t slot_id, const void *data, size_t size, uint64_t *gpu_addr_out )
{
    (void)slot_id;
    if (!data || !size) return 0;
    if (gpu_addr_out) *gpu_addr_out = 0;

#ifdef WINE_NX_DEKO3D
    if (deko_data_mem)
    {
        uint32_t aligned = align_up( (uint32_t)size, 256u );
        uint32_t offset;
        if (aligned > DEKO3D_DATA_POOL_SIZE) return 0;
        if (deko_data_cursor + aligned > DEKO3D_DATA_POOL_SIZE) deko_data_cursor = 0;
        offset = deko_data_cursor;
        deko_data_cursor += aligned;
        memcpy( (unsigned char *)dkMemBlockGetCpuAddr( deko_data_mem ) + offset, data, size );
        if (gpu_addr_out) *gpu_addr_out = (uint64_t)(dkMemBlockGetGpuAddr( deko_data_mem ) + offset);
    }
#endif
    backend_state.gpu_buffers_uploaded++;
    return 1;
}

void deko3d_backend_bind_vbo( uint32_t stream, uint64_t gpu_addr, uint32_t size, uint32_t stride )
{
#ifdef WINE_NX_DEKO3D
    if (stream >= 16u) return;
    deko_vbo_addrs[stream] = gpu_addr;
    deko_vbo_sizes[stream] = size;
    deko_vbo_states[stream].stride = stride;
    deko_vbo_states[stream].divisor = 0;
    if (deko_swapchain && deko_cmdbuf && gpu_addr && size && stride)
    {
        if (deko_frame_slot < 0) deko3d_backend_begin_frame();
        dkCmdBufBindVtxBufferState( deko_cmdbuf, deko_vbo_states, 16 );
        dkCmdBufBindVtxBuffer( deko_cmdbuf, stream, (DkGpuAddr)gpu_addr, size );
        deko_has_vbo = 1;
    }
#else
    (void)stream; (void)gpu_addr; (void)size; (void)stride;
#endif
}

void deko3d_backend_bind_ibo( uint64_t gpu_addr, int is_32bit )
{
#ifdef WINE_NX_DEKO3D
    deko_ibo_addr = gpu_addr;
    deko_ibo_32 = is_32bit;
    if (!gpu_addr) { deko_has_ibo = 0; return; }
    if (deko_swapchain && deko_cmdbuf)
    {
        if (deko_frame_slot < 0) deko3d_backend_begin_frame();
        dkCmdBufBindIdxBuffer( deko_cmdbuf, is_32bit ? DkIdxFormat_Uint32 : DkIdxFormat_Uint16, (DkGpuAddr)gpu_addr );
        deko_has_ibo = 1;
    }
#else
    (void)gpu_addr; (void)is_32bit;
#endif
}

#ifdef WINE_NX_DEKO3D
static void map_d3d9_decl_type( uint8_t d3d_type, DkVtxAttribSize *size_out, DkVtxAttribType *type_out )
{
    switch (d3d_type)
    {
    case 0:  *size_out = DkVtxAttribSize_1x32; *type_out = DkVtxAttribType_Float; break; /* FLOAT1 */
    case 1:  *size_out = DkVtxAttribSize_2x32; *type_out = DkVtxAttribType_Float; break; /* FLOAT2 */
    case 2:  *size_out = DkVtxAttribSize_3x32; *type_out = DkVtxAttribType_Float; break; /* FLOAT3 */
    case 3:  *size_out = DkVtxAttribSize_4x32; *type_out = DkVtxAttribType_Float; break; /* FLOAT4 */
    case 4:  *size_out = DkVtxAttribSize_4x8;  *type_out = DkVtxAttribType_Unorm; break; /* D3DCOLOR */
    case 5:  *size_out = DkVtxAttribSize_4x8;  *type_out = DkVtxAttribType_Uint;  break; /* UBYTE4 */
    case 6:  *size_out = DkVtxAttribSize_2x16; *type_out = DkVtxAttribType_Sscaled; break; /* SHORT2 */
    case 7:  *size_out = DkVtxAttribSize_4x16; *type_out = DkVtxAttribType_Sscaled; break; /* SHORT4 */
    case 8:  *size_out = DkVtxAttribSize_4x8;  *type_out = DkVtxAttribType_Unorm; break; /* UBYTE4N */
    case 9:  *size_out = DkVtxAttribSize_2x16; *type_out = DkVtxAttribType_Snorm; break; /* SHORT2N */
    case 10: *size_out = DkVtxAttribSize_4x16; *type_out = DkVtxAttribType_Snorm; break; /* SHORT4N */
    case 11: *size_out = DkVtxAttribSize_2x16; *type_out = DkVtxAttribType_Unorm; break; /* USHORT2N */
    case 12: *size_out = DkVtxAttribSize_4x16; *type_out = DkVtxAttribType_Unorm; break; /* USHORT4N */
    case 15: *size_out = DkVtxAttribSize_2x16; *type_out = DkVtxAttribType_Float; break; /* FLOAT16_2 */
    case 16: *size_out = DkVtxAttribSize_4x16; *type_out = DkVtxAttribType_Float; break; /* FLOAT16_4 */
    default: *size_out = DkVtxAttribSize_4x32; *type_out = DkVtxAttribType_Float; break;
    }
}

static DkImageFormat map_d3d9_tex_format( uint32_t fmt )
{
    switch (fmt)
    {
    case 0x31545844u: return DkImageFormat_RGBA_BC1;        /* DXT1 */
    case 0x32545844u:
    case 0x33545844u: return DkImageFormat_RGBA_BC2;        /* DXT2/3 */
    case 0x34545844u:
    case 0x35545844u: return DkImageFormat_RGBA_BC3;        /* DXT4/5 */
    case 21u:
    case 22u:         return DkImageFormat_BGRA8_Unorm;     /* A8R8G8B8 / X8R8G8B8 */
    case 32u:
    case 33u:         return DkImageFormat_RGBA8_Unorm;     /* A8B8G8R8 / X8B8G8R8 */
    case 23u:         return DkImageFormat_BGR565_Unorm;    /* R5G6B5 */
    case 28u:
    case 50u:         return DkImageFormat_R8_Unorm;        /* A8 / L8 */
    case 113u:        return DkImageFormat_RGBA16_Float;    /* A16B16G16R16F */
    case 116u:        return DkImageFormat_RGBA32_Float;    /* A32B32G32R32F */
    default:          return DkImageFormat_BGRA8_Unorm;
    }
}
#endif

void deko3d_backend_set_vertex_attribs( const struct nx_deko3d_vtx_attrib *attribs, uint32_t count )
{
#ifdef WINE_NX_DEKO3D
    uint32_t i;
    if (!attribs || !count) return;
    if (count > 16u) count = 16u;
    memset( deko_vtx_attribs, 0, sizeof(deko_vtx_attribs) );
    for (i = 0; i < count; i++)
    {
        DkVtxAttribSize sz;
        DkVtxAttribType ty;
        map_d3d9_decl_type( attribs[i].d3d_type, &sz, &ty );
        deko_vtx_attribs[i].bufferId = attribs[i].stream < 16u ? attribs[i].stream : 0u;
        deko_vtx_attribs[i].isFixed = 0;
        deko_vtx_attribs[i].offset = attribs[i].offset;
        deko_vtx_attribs[i].size = sz;
        deko_vtx_attribs[i].type = ty;
        deko_vtx_attribs[i].isBgra = (attribs[i].d3d_type == 4u) ? 1u : 0u;
    }
    deko_vtx_attrib_count = count;
    deko_ffp_is_rhw = (attribs[0].d3d_type == 3u) ? 1 : 0; /* FLOAT4 = XYZRHW */
    deko_ffp_has_diffuse = (count >= 3u && attribs[1].d3d_type == 4u) ? 1 : 0;
    if (deko_swapchain && deko_cmdbuf && deko_frame_slot >= 0)
        dkCmdBufBindVtxAttribState( deko_cmdbuf, deko_vtx_attribs, deko_vtx_attrib_count );
#else
    (void)attribs; (void)count;
#endif
}

int deko3d_backend_alloc_render_target( uint32_t slot_id, uint32_t width, uint32_t height, uint32_t d3d_format )
{
    if (!slot_id || !width || !height) return 0;

#ifdef WINE_NX_DEKO3D
    if (deko_device && deko_tex_mem && deko_desc_mem && slot_id <= DEKO3D_MAX_GPU_TEXTURES)
    {
        uint32_t idx = slot_id - 1u;
        DkImageFormat dk_fmt = map_d3d9_tex_format( d3d_format );
        DkImageLayoutMaker lm;
        DkImageLayout layout;
        DkImageView view;
        DkImageDescriptor *img_descs;
        uint32_t img_size, img_align, offset;

        if (dk_fmt == DkImageFormat_RGBA_BC1 || dk_fmt == DkImageFormat_RGBA_BC2 ||
            dk_fmt == DkImageFormat_RGBA_BC3)
            dk_fmt = DkImageFormat_RGBA8_Unorm;

        dkImageLayoutMakerDefaults( &lm, deko_device );
        lm.flags = DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine;
        lm.format = dk_fmt;
        lm.dimensions[0] = width;
        lm.dimensions[1] = height;
        dkImageLayoutInitialize( &layout, &lm );
        img_size = (uint32_t)dkImageLayoutGetSize( &layout );
        img_align = dkImageLayoutGetAlignment( &layout );
        if (img_align < 256u) img_align = 256u;
        offset = align_up( deko_tex_cursor, img_align );
        if (offset + img_size > DEKO3D_TEX_POOL_SIZE) return 0;

        dkImageInitialize( &deko_textures[idx], &layout, deko_tex_mem, offset );
        deko_tex_cursor = offset + img_size;
        deko_tex_w[idx] = width;
        deko_tex_h[idx] = height;
        deko_tex_fmt[idx] = d3d_format;
        deko_tex_loaded[idx] = 1;
        deko_tex_is_rt[idx] = 1;

        dkImageViewDefaults( &view, &deko_textures[idx] );
        img_descs = (DkImageDescriptor *)dkMemBlockGetCpuAddr( deko_desc_mem );
        dkImageDescriptorInitialize( &img_descs[idx], &view, false, false );
        return 1;
    }
#else
    (void)d3d_format;
#endif
    return 1;
}

void deko3d_backend_set_render_target( uint32_t tex_slot_id )
{
#ifdef WINE_NX_DEKO3D
    if (!deko_swapchain || !deko_cmdbuf)
    {
        deko_active_rt_tex = tex_slot_id;
        return;
    }
    if (deko_frame_slot < 0) deko3d_backend_begin_frame();
    dkCmdBufBarrier( deko_cmdbuf, DkBarrier_Full,
                     DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache );
    if (tex_slot_id && tex_slot_id <= DEKO3D_MAX_GPU_TEXTURES &&
        deko_tex_loaded[tex_slot_id - 1u] && deko_tex_is_rt[tex_slot_id - 1u])
    {
        uint32_t idx = tex_slot_id - 1u;
        DkImageView color_view, depth_view;
        DkImageView const *depth_ptr = NULL;
        DkViewport vp = { 0.0f, 0.0f, (float)deko_tex_w[idx], (float)deko_tex_h[idx], 0.0f, 1.0f };
        DkScissor sc = { 0, 0, deko_tex_w[idx], deko_tex_h[idx] };

        dkImageViewDefaults( &color_view, &deko_textures[idx] );
        if (deko_tex_w[idx] <= backend_state.swapchain_width &&
            deko_tex_h[idx] <= backend_state.swapchain_height)
        {
            dkImageViewDefaults( &depth_view, &deko_depth_img );
            depth_ptr = &depth_view;
        }
        dkCmdBufBindRenderTarget( deko_cmdbuf, &color_view, depth_ptr );
        dkCmdBufSetViewports( deko_cmdbuf, 0, &vp, 1 );
        dkCmdBufSetScissors( deko_cmdbuf, 0, &sc, 1 );
        deko_active_rt_tex = tex_slot_id;
    }
    else
    {
        DkImageView color_view, depth_view;
        DkViewport vp = { 0.0f, 0.0f, (float)backend_state.swapchain_width, (float)backend_state.swapchain_height, 0.0f, 1.0f };
        DkScissor sc = { 0, 0, backend_state.swapchain_width, backend_state.swapchain_height };

        dkImageViewDefaults( &color_view, &deko_color_imgs[deko_frame_slot] );
        dkImageViewDefaults( &depth_view, &deko_depth_img );
        dkCmdBufBindRenderTarget( deko_cmdbuf, &color_view, &depth_view );
        dkCmdBufSetViewports( deko_cmdbuf, 0, &vp, 1 );
        dkCmdBufSetScissors( deko_cmdbuf, 0, &sc, 1 );
        deko_active_rt_tex = 0;
    }
#else
    (void)tex_slot_id;
#endif
}

int deko3d_backend_upload_texture( uint32_t slot_id, uint32_t width, uint32_t height,
                                   uint32_t d3d_format, uint32_t pitch, const void *data, size_t size )
{
    if (!slot_id || !width || !height || !data || !size) return 0;

#ifdef WINE_NX_DEKO3D
    if (deko_device && deko_queue && deko_tex_mem && deko_tex_stage_mem &&
        deko_desc_mem && deko_upload_cmdbuf && slot_id <= DEKO3D_MAX_GPU_TEXTURES)
    {
        uint32_t idx = slot_id - 1u;
        DkImageFormat dk_fmt = map_d3d9_tex_format( d3d_format );
        DkImageView view;
        DkCopyBuf src_buf;
        DkImageRect dst_rect;
        DkCmdList list;

        if (size > DEKO3D_TEX_STAGE_SIZE) return 0;

        if (!deko_tex_loaded[idx] || deko_tex_w[idx] != width ||
            deko_tex_h[idx] != height || deko_tex_fmt[idx] != d3d_format)
        {
            DkImageLayoutMaker lm;
            DkImageLayout layout;
            uint32_t img_size, img_align, offset;
            DkImageDescriptor *img_descs;

            dkImageLayoutMakerDefaults( &lm, deko_device );
            lm.flags = deko_tex_is_rt[idx] ? (DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine)
                                           : DkImageFlags_Usage2DEngine;
            lm.format = dk_fmt;
            lm.dimensions[0] = width;
            lm.dimensions[1] = height;
            dkImageLayoutInitialize( &layout, &lm );
            img_size = (uint32_t)dkImageLayoutGetSize( &layout );
            img_align = dkImageLayoutGetAlignment( &layout );
            if (img_align < 256u) img_align = 256u;
            offset = align_up( deko_tex_cursor, img_align );
            if (offset + img_size > DEKO3D_TEX_POOL_SIZE) return 0;

            dkImageInitialize( &deko_textures[idx], &layout, deko_tex_mem, offset );
            deko_tex_cursor = offset + img_size;
            deko_tex_w[idx] = width;
            deko_tex_h[idx] = height;
            deko_tex_fmt[idx] = d3d_format;
            deko_tex_loaded[idx] = 1;

            dkImageViewDefaults( &view, &deko_textures[idx] );
            img_descs = (DkImageDescriptor *)dkMemBlockGetCpuAddr( deko_desc_mem );
            dkImageDescriptorInitialize( &img_descs[idx], &view, false, false );
        }
        else
        {
            dkImageViewDefaults( &view, &deko_textures[idx] );
        }

        memcpy( dkMemBlockGetCpuAddr( deko_tex_stage_mem ), data, size );
        dkCmdBufClear( deko_upload_cmdbuf );
        src_buf.addr = dkMemBlockGetGpuAddr( deko_tex_stage_mem );
        src_buf.rowLength = pitch;
        src_buf.imageHeight = height;
        dst_rect.x = 0;
        dst_rect.y = 0;
        dst_rect.z = 0;
        dst_rect.width = width;
        dst_rect.height = height;
        dst_rect.depth = 1;
        dkCmdBufCopyBufferToImage( deko_upload_cmdbuf, &src_buf, &view, &dst_rect, 0 );
        dkCmdBufBarrier( deko_upload_cmdbuf, DkBarrier_Full,
                         DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors | DkInvalidateFlags_L2Cache );
        list = dkCmdBufFinishList( deko_upload_cmdbuf );
        dkQueueSubmitCommands( deko_queue, list );
        dkQueueWaitIdle( deko_queue );
        return 1;
    }
#else
    (void)d3d_format; (void)pitch;
#endif
    return 1;
}

void deko3d_backend_bind_texture( uint32_t stage, uint32_t slot_id )
{
#ifdef WINE_NX_DEKO3D
    if (stage < 16u) deko_tex_bound[stage] = slot_id;
    if (deko_swapchain && deko_cmdbuf && stage < 16u &&
        slot_id && slot_id <= DEKO3D_MAX_GPU_TEXTURES && deko_tex_loaded[slot_id - 1u])
    {
        DkResHandle handle = dkMakeTextureHandle( slot_id - 1u, 0u );
        if (deko_frame_slot < 0) deko3d_backend_begin_frame();
        dkCmdBufBindTextures( deko_cmdbuf, DkStage_Fragment, stage, &handle, 1 );
    }
#else
    (void)stage; (void)slot_id;
#endif
}

void deko3d_backend_blit_surface( uint32_t width, uint32_t height, uint32_t d3d_format,
                                  uint32_t pitch, const void *data, size_t size )
{
#ifdef WINE_NX_DEKO3D
    uint32_t sw, sh, y, x;
    uint32_t *dst;
    const unsigned char *src = (const unsigned char *)data;
    DkImageView dst_view;
    DkCopyBuf src_buf;
    DkImageRect dst_rect;

    if (!deko_swapchain || !deko_cmdbuf || !data || !width || !height || !pitch || !size) return;
    sw = backend_state.swapchain_width;
    sh = backend_state.swapchain_height;
    if (!sw || !sh) return;

    if (!deko_loading_mem)
    {
        DkMemBlockMaker maker;
        uint32_t bytes = align_up( sw * sh * 4u, DK_MEMBLOCK_ALIGNMENT );
        dkMemBlockMakerDefaults( &maker, deko_device, bytes );
        maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
        deko_loading_mem = dkMemBlockCreate( &maker );
        if (!deko_loading_mem) return;
    }

    dst = (uint32_t *)dkMemBlockGetCpuAddr( deko_loading_mem );
    for (y = 0; y < sh; y++)
    {
        uint32_t sy = (y * height) / sh;
        size_t row_off = (size_t)sy * (size_t)pitch;
        if (row_off + (size_t)width * 4u > size) break;
        const uint32_t *srow = (const uint32_t *)(src + row_off);
        uint32_t *drow = dst + (size_t)y * sw;
        for (x = 0; x < sw; x++)
        {
            uint32_t sx = (x * width) / sw;
            uint32_t p = srow[sx];
            if (d3d_format == 32u || d3d_format == 33u) /* ABGR/XBGR already RGBA8 */
                drow[x] = p | 0xFF000000u;
            else /* D3D9 A8R8G8B8 / X8R8G8B8 (BGRA in memory) -> RGBA8 */
                drow[x] = ((p & 0x00FF0000u) >> 16) | (p & 0x0000FF00u) |
                          ((p & 0x000000FFu) << 16) | 0xFF000000u;
        }
    }

    if (deko_frame_slot < 0) deko3d_backend_begin_frame();
    dkImageViewDefaults( &dst_view, &deko_color_imgs[deko_frame_slot] );
    src_buf.addr = dkMemBlockGetGpuAddr( deko_loading_mem );
    src_buf.rowLength = sw * 4u;
    src_buf.imageHeight = sh;
    dst_rect.x = 0;
    dst_rect.y = 0;
    dst_rect.z = 0;
    dst_rect.width = sw;
    dst_rect.height = sh;
    dst_rect.depth = 1;
    dkCmdBufCopyBufferToImage( deko_cmdbuf, &src_buf, &dst_view, &dst_rect, 0 );
#else
    (void)width; (void)height; (void)d3d_format; (void)pitch; (void)data; (void)size;
#endif
}

void deko3d_backend_upload_constants( int is_pixel, const float *data, uint32_t vec4_count )
{
#ifdef WINE_NX_DEKO3D
    if (deko_ubo_mem && deko_cmdbuf && data && vec4_count)
    {
        uint32_t bytes = vec4_count * 16u;
        uint32_t offset = is_pixel ? 16384u : 0u;
        DkGpuAddr ubo_addr;
        if (bytes > 16384u) bytes = 16384u;
        if (deko_frame_slot < 0) deko3d_backend_begin_frame();
        ubo_addr = dkMemBlockGetGpuAddr( deko_ubo_mem ) + offset;
        dkCmdBufPushConstants( deko_cmdbuf, ubo_addr, 16384u, 0, bytes, data );
        dkCmdBufBindUniformBuffer( deko_cmdbuf,
                                   is_pixel ? DkStage_Fragment : DkStage_Vertex, 0,
                                   ubo_addr, 16384u );
    }
#else
    (void)is_pixel; (void)data; (void)vec4_count;
#endif
}

int deko3d_backend_load_shader( uint32_t slot_id, const void *dksh_data, size_t dksh_size )
{
    if (!slot_id || !deko3d_dksh_valid( dksh_data, dksh_size )) return 0;

#ifdef WINE_NX_DEKO3D
    if (deko_code_mem && slot_id <= DEKO3D_MAX_GPU_SHADERS)
    {
        DkShaderMaker maker;
        uint32_t aligned = align_up( (uint32_t)dksh_size, DK_SHADER_CODE_ALIGNMENT );
        if (deko_code_cursor + aligned > DEKO3D_CODE_POOL_SIZE) return 0;
        memcpy( (unsigned char *)dkMemBlockGetCpuAddr( deko_code_mem ) + deko_code_cursor, dksh_data, dksh_size );
        dkShaderMakerDefaults( &maker, deko_code_mem, deko_code_cursor );
        dkShaderInitialize( &deko_shaders[slot_id - 1], &maker );
        deko_shader_loaded[slot_id - 1] = 1;
        deko_code_cursor += aligned;
    }
#endif
    backend_state.gpu_shaders_loaded++;
    return 1;
}

#ifdef WINE_NX_DEKO3D
static int load_dksh_mem_into_shader( const void *buf, size_t len, DkShader *out_shader )
{
    DkShaderMaker maker;
    uint32_t aligned;

    if (!deko_code_mem || !out_shader || !deko3d_dksh_valid( buf, len )) return 0;
    aligned = align_up( (uint32_t)len, DK_SHADER_CODE_ALIGNMENT );
    if (deko_code_cursor + aligned > DEKO3D_CODE_POOL_SIZE) return 0;
    memcpy( (unsigned char *)dkMemBlockGetCpuAddr( deko_code_mem ) + deko_code_cursor, buf, len );
    dkShaderMakerDefaults( &maker, deko_code_mem, deko_code_cursor );
    dkShaderInitialize( out_shader, &maker );
    deko_code_cursor += aligned;
    return 1;
}

static int load_or_compile_ffp_shader( int is_pixel, uint64_t hash, const char *glsl, DkShader *out_shader )
{
    char root[768], tmp_path[832];
    const char *suffix;
    void *data = NULL;
    size_t size = 0;
    FILE *f;
    long len;
    int ok = 0;

    suffix = strstr( backend_state.cache_dir, "/cache/deko3d" );
    if (!suffix || (size_t)(suffix - backend_state.cache_dir) >= sizeof(root)) return 0;
    memcpy( root, backend_state.cache_dir, (size_t)(suffix - backend_state.cache_dir) );
    root[suffix - backend_state.cache_dir] = 0;

    if (deko3d_shader_cache_lookup( root, hash, &data, &size ))
    {
        ok = load_dksh_mem_into_shader( data, size, out_shader );
        free( data );
        return ok;
    }
    if (!deko3d_shader_cache_path( root, hash, tmp_path, sizeof(tmp_path) ) ||
        !deko3d_compile_glsl_to_dksh( is_pixel, glsl, tmp_path ))
        return 0;
    f = fopen( tmp_path, "rb" );
    if (f)
    {
        if (!fseek( f, 0, SEEK_END ) && (len = ftell( f )) >= (long)DEKO3D_DKSH_MIN_SIZE &&
            len <= 1024 * 1024 && !fseek( f, 0, SEEK_SET ))
        {
            data = malloc( (size_t)len );
            if (data && fread( data, 1, (size_t)len, f ) == (size_t)len &&
                deko3d_dksh_valid( data, (size_t)len ))
            {
                deko3d_shader_cache_store( root, hash, data, (size_t)len );
                ok = load_dksh_mem_into_shader( data, (size_t)len, out_shader );
            }
            free( data );
        }
        fclose( f );
    }
    remove( tmp_path );
    return ok;
}

static int ensure_ffp_shaders( void )
{
    static const char ffp_vs_glsl[] =
        "#version 460\n"
        "layout(location = 0) in vec4 in_pos;\n"
        "layout(location = 1) in vec4 in_a1;\n"
        "layout(location = 2) in vec4 in_a2;\n"
        "layout(location = 3) in vec4 in_a3;\n"
        "layout(location = 4) in vec4 in_a4;\n"
        "layout(std140, binding = 0) uniform FfpConstants { vec4 vp_inv; };\n"
        "layout(location = 0) out vec4 o0;\n"
        "layout(location = 1) out vec4 o1;\n"
        "layout(location = 2) out vec4 o2;\n"
        "layout(location = 3) out vec4 o3;\n"
        "layout(location = 8) out vec4 oD0;\n"
        "layout(location = 9) out vec4 oD1;\n"
        "void main() {\n"
        "  if (vp_inv.w > 0.5) {\n"
        "    gl_Position = vec4(in_pos.x * vp_inv.x - 1.0, 1.0 - in_pos.y * vp_inv.y, 0.0, 1.0);\n"
        "  } else {\n"
        "    gl_Position = vec4(in_pos.xyz, 1.0);\n"
        "  }\n"
        "  if (vp_inv.z > 0.5) {\n"
        "    o0 = in_a2;\n"
        "    o1 = in_a3;\n"
        "    o2 = in_a4;\n"
        "    o3 = vec4(0.0);\n"
        "    oD0 = in_a1;\n"
        "  } else {\n"
        "    o0 = in_a1;\n"
        "    o1 = in_a2;\n"
        "    o2 = in_a3;\n"
        "    o3 = in_a4;\n"
        "    oD0 = vec4(1.0);\n"
        "  }\n"
        "  oD1 = vec4(0.0);\n"
        "}\n";
    static const char ffp_ps_glsl[] =
        "#version 460\n"
        "layout(location = 0) in vec4 t0;\n"
        "layout(location = 8) in vec4 v0;\n"
        "layout(binding = 0) uniform sampler2D s0;\n"
        "layout(location = 0) out vec4 oC0;\n"
        "void main() {\n"
        "  oC0 = texture(s0, t0.xy) * v0;\n"
        "}\n";

    if (deko_ffp_ready) return 1;
    if (deko_ffp_tried || !backend_state.cache_dir[0]) return 0;
    deko_ffp_tried = 1;
    if (!load_or_compile_ffp_shader( 0, 0xFFFFFFFF00000003ULL, ffp_vs_glsl, &deko_ffp_vs ))
        return 0;
    if (!load_or_compile_ffp_shader( 1, 0xFFFFFFFF00000004ULL, ffp_ps_glsl, &deko_ffp_ps ))
        return 0;
    deko_ffp_ready = 1;
    return 1;
}
#endif

void deko3d_backend_bind_shaders( uint32_t vs_slot_id, uint32_t ps_slot_id )
{
#ifdef WINE_NX_DEKO3D
    deko_has_vs = 0;
    deko_has_ps = 0;
    if (deko_swapchain && deko_cmdbuf)
    {
        DkShader const *list[2];
        uint32_t count = 0;
        int using_ffp_vs = 0;

        if (vs_slot_id && vs_slot_id <= DEKO3D_MAX_GPU_SHADERS && deko_shader_loaded[vs_slot_id - 1])
        {
            list[count++] = &deko_shaders[vs_slot_id - 1];
            deko_has_vs = 1;
        }
        else if (ensure_ffp_shaders())
        {
            list[count++] = &deko_ffp_vs;
            deko_has_vs = 1;
            using_ffp_vs = 1;
        }

        if (ps_slot_id && ps_slot_id <= DEKO3D_MAX_GPU_SHADERS && deko_shader_loaded[ps_slot_id - 1])
        {
            list[count++] = &deko_shaders[ps_slot_id - 1];
            deko_has_ps = 1;
        }
        else if (ensure_ffp_shaders())
        {
            list[count++] = &deko_ffp_ps;
            deko_has_ps = 1;
        }

        if (deko_has_vs && deko_has_ps)
        {
            if (deko_frame_slot < 0) deko3d_backend_begin_frame();
            if (deko_ubo_mem)
            {
                DkGpuAddr ubo_base = dkMemBlockGetGpuAddr( deko_ubo_mem );
                if (using_ffp_vs)
                {
                    float vp_inv[4];
                    DkGpuAddr ffp_ubo = ubo_base + 32768u;
                    vp_inv[0] = backend_state.swapchain_width ? (2.0f / (float)backend_state.swapchain_width) : (2.0f / 1280.0f);
                    vp_inv[1] = backend_state.swapchain_height ? (2.0f / (float)backend_state.swapchain_height) : (2.0f / 720.0f);
                    vp_inv[2] = deko_ffp_has_diffuse ? 1.0f : 0.0f;
                    vp_inv[3] = deko_ffp_is_rhw ? 1.0f : 0.0f;
                    dkCmdBufPushConstants( deko_cmdbuf, ffp_ubo, 256u, 0, sizeof(vp_inv), vp_inv );
                    dkCmdBufBindUniformBuffer( deko_cmdbuf, DkStage_Vertex, 0, ffp_ubo, 256u );
                }
                else
                {
                    dkCmdBufBindUniformBuffer( deko_cmdbuf, DkStage_Vertex, 0, ubo_base, 16384u );
                }
                dkCmdBufBindUniformBuffer( deko_cmdbuf, DkStage_Fragment, 0, ubo_base + 16384u, 16384u );
            }
            dkCmdBufBindShaders( deko_cmdbuf, DkStageFlag_GraphicsMask, list, count );
        }
    }
#else
    (void)vs_slot_id; (void)ps_slot_id;
#endif
}

void deko3d_backend_draw( uint32_t prim_type, uint32_t start_vertex, uint32_t prim_count )
{
#ifdef WINE_NX_DEKO3D
    if (deko_swapchain && deko_cmdbuf && prim_count && deko_has_vs && deko_has_ps && deko_has_vbo)
    {
        uint32_t vcount = 0;
        DkPrimitive prim = map_d3d9_primitive( prim_type, prim_count, &vcount );
        if (!vcount) { deko_draws_skipped++; return; }
        if (deko_frame_slot < 0) deko3d_backend_begin_frame();
        dkCmdBufDraw( deko_cmdbuf, prim, vcount, 1, start_vertex, 0 );
        deko_draws_submitted++;
    }
    else
    {
        deko_draws_skipped++;
    }
#else
    (void)prim_type; (void)start_vertex; (void)prim_count;
#endif
}

void deko3d_backend_draw_indexed( uint32_t prim_type, int32_t base_vertex, uint32_t start_index, uint32_t prim_count )
{
#ifdef WINE_NX_DEKO3D
    if (deko_swapchain && deko_cmdbuf && prim_count && deko_has_vs && deko_has_ps && deko_has_vbo && deko_has_ibo)
    {
        uint32_t icount = 0;
        DkPrimitive prim = map_d3d9_primitive( prim_type, prim_count, &icount );
        if (!icount) { deko_draws_skipped++; return; }
        if (deko_frame_slot < 0) deko3d_backend_begin_frame();
        dkCmdBufDrawIndexed( deko_cmdbuf, prim, icount, 1, start_index, base_vertex, 0 );
        deko_draws_submitted++;
    }
    else
    {
        deko_draws_skipped++;
    }
#else
    (void)prim_type; (void)base_vertex; (void)start_index; (void)prim_count;
#endif
}

void deko3d_backend_debug_state( char *out, size_t out_size )
{
    if (!out || !out_size) return;
#ifdef WINE_NX_DEKO3D
    snprintf( out, out_size, "sub=%u skip=%u ffp=%d rhw=%d vbo=%d ibo=%d tex0=%u attr=%u",
              deko_draws_submitted, deko_draws_skipped, deko_ffp_ready, deko_ffp_is_rhw,
              deko_has_vbo, deko_has_ibo, deko_tex_bound[0], deko_vtx_attrib_count );
#else
    snprintf( out, out_size, "stub" );
#endif
}

int deko3d_backend_present( void )
{
#ifdef WINE_NX_DEKO3D
    if (deko_swapchain && deko_cmdbuf && deko_queue)
    {
        DkCmdList list;
        if (deko_frame_slot < 0) deko3d_backend_begin_frame();
        dkCmdBufBarrier( deko_cmdbuf, DkBarrier_Full, 0 );
        list = dkCmdBufFinishList( deko_cmdbuf );
        dkQueueSubmitCommands( deko_queue, list );
        dkQueuePresentImage( deko_queue, deko_swapchain, deko_frame_slot );
        dkQueueWaitIdle( deko_queue );
        deko_frame_slot = -1;
        deko_has_vs = 0;
        deko_has_ps = 0;
    }
#endif
    backend_state.frames_presented++;
    return 1;
}

#ifdef WINE_NX_DEKO3D
extern int wine_nx_osk_font( const void **data, size_t *size ) __attribute__((weak));

struct deko_font_slot
{
    int size;
    TTF_Font *font;
};

static struct deko_font_slot deko_loading_fonts[4];
static int deko_loading_font_failed;

static TTF_Font *deko_loading_font( int size )
{
    const void *data = NULL;
    size_t bytes = 0;
    size_t i;

    if (size < 10) size = 10;
    for (i = 0; i < sizeof(deko_loading_fonts) / sizeof(deko_loading_fonts[0]); i++)
        if (deko_loading_fonts[i].font && deko_loading_fonts[i].size == size)
            return deko_loading_fonts[i].font;
    if (deko_loading_font_failed || !&wine_nx_osk_font) return NULL;
    if (!TTF_WasInit() && TTF_Init() != 0) { deko_loading_font_failed = 1; return NULL; }
    if (!wine_nx_osk_font( &data, &bytes ) || !data || !bytes) { deko_loading_font_failed = 1; return NULL; }
    for (i = 0; i < sizeof(deko_loading_fonts) / sizeof(deko_loading_fonts[0]); i++)
    {
        if (!deko_loading_fonts[i].font)
        {
            deko_loading_fonts[i].font = TTF_OpenFontRW( SDL_RWFromConstMem( data, (int)bytes ), 1, size );
            deko_loading_fonts[i].size = size;
            return deko_loading_fonts[i].font;
        }
    }
    return deko_loading_fonts[0].font;
}

static int deko_loading_text_cb( void *ctx, uint32_t *pixels, uint32_t width, uint32_t height,
                                 int x, int y, int size, uint32_t rgba, const char *text )
{
    TTF_Font *font;
    SDL_Color col;
    SDL_Surface *raw, *conv;
    int tw = 0, th = 0, row, col_x;

    (void)ctx;
    if (!text || !text[0]) return 0;
    font = deko_loading_font( size );
    if (!font) return 0;
    if (y >= (int)height)
    {
        if (TTF_SizeUTF8( font, text, &tw, &th ) != 0) return 0;
        return tw;
    }
    col.r = (Uint8)(rgba & 0xFFu);
    col.g = (Uint8)((rgba >> 8) & 0xFFu);
    col.b = (Uint8)((rgba >> 16) & 0xFFu);
    col.a = 255;
    raw = TTF_RenderUTF8_Blended( font, text, col );
    if (!raw) return 0;
    conv = SDL_ConvertSurfaceFormat( raw, SDL_PIXELFORMAT_RGBA32, 0 );
    SDL_FreeSurface( raw );
    if (!conv) return 0;
    tw = conv->w;
    for (row = 0; row < conv->h; row++)
    {
        int dy = y + row;
        const uint32_t *src;
        if (dy < 0 || dy >= (int)height) continue;
        src = (const uint32_t *)((const unsigned char *)conv->pixels + (size_t)row * (size_t)conv->pitch);
        for (col_x = 0; col_x < conv->w; col_x++)
        {
            int dx = x + col_x;
            uint32_t s, d, a, ia, r, g, b;
            if (dx < 0 || dx >= (int)width) continue;
            s = src[col_x];
            a = (s >> 24) & 0xFFu;
            if (!a) continue;
            if (a == 255u)
            {
                pixels[(size_t)dy * width + (size_t)dx] = s;
                continue;
            }
            d = pixels[(size_t)dy * width + (size_t)dx];
            ia = 255u - a;
            r = (((d & 0xFFu) * ia) + ((s & 0xFFu) * a)) / 255u;
            g = ((((d >> 8) & 0xFFu) * ia) + (((s >> 8) & 0xFFu) * a)) / 255u;
            b = ((((d >> 16) & 0xFFu) * ia) + (((s >> 16) & 0xFFu) * a)) / 255u;
            pixels[(size_t)dy * width + (size_t)dx] = deko3d_rgba( r, g, b, 255u );
        }
    }
    SDL_FreeSurface( conv );
    return tw;
}
#endif

void deko3d_backend_show_loading( const struct deko3d_loading_stats *stats, int force )
{
#ifdef WINE_NX_DEKO3D
    uint32_t w, h;
    uint64_t now_ns;
    int slot;
    DkImageView dst_view;
    DkCopyBuf src_buf;
    DkImageRect dst_rect;
    DkCmdList list;

    if (!stats || !deko_swapchain || !deko_cmdbuf || !deko_queue) return;
    /* Do not clobber an in-progress game frame command buffer. */
    if (deko_frame_slot >= 0) return;

    now_ns = armTicksToNs( armGetSystemTick() );
    if (!force && deko_loading_last_ns && (now_ns - deko_loading_last_ns) < 60000000ULL)
        return;

    w = backend_state.swapchain_width;
    h = backend_state.swapchain_height;
    if (!w || !h) return;

    if (!deko_loading_mem)
    {
        DkMemBlockMaker maker;
        uint32_t bytes = align_up( w * h * 4u, DK_MEMBLOCK_ALIGNMENT );
        dkMemBlockMakerDefaults( &maker, deko_device, bytes );
        maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
        deko_loading_mem = dkMemBlockCreate( &maker );
        if (!deko_loading_mem) return;
    }

    deko3d_loading_compose( (uint32_t *)dkMemBlockGetCpuAddr( deko_loading_mem ),
                            w, h, stats, deko_loading_text_cb, NULL );

    slot = dkQueueAcquireImage( deko_queue, deko_swapchain );
    dkCmdBufClear( deko_cmdbuf );
    dkImageViewDefaults( &dst_view, &deko_color_imgs[slot] );
    src_buf.addr = dkMemBlockGetGpuAddr( deko_loading_mem );
    src_buf.rowLength = w * 4u;
    src_buf.imageHeight = h;
    dst_rect.x = 0;
    dst_rect.y = 0;
    dst_rect.z = 0;
    dst_rect.width = w;
    dst_rect.height = h;
    dst_rect.depth = 1;
    dkCmdBufCopyBufferToImage( deko_cmdbuf, &src_buf, &dst_view, &dst_rect, 0 );
    dkCmdBufBarrier( deko_cmdbuf, DkBarrier_Full, 0 );
    list = dkCmdBufFinishList( deko_cmdbuf );
    dkQueueSubmitCommands( deko_queue, list );
    dkQueuePresentImage( deko_queue, deko_swapchain, slot );
    dkQueueWaitIdle( deko_queue );
    deko_loading_last_ns = now_ns;
#else
    (void)stats;
    (void)force;
#endif
}

int deko3d_backend_init( const char *runtime_dir )
{
    if (backend_state.initialized) return 1;
    memset( &backend_state, 0, sizeof(backend_state) );
    pack_reset();
    if (runtime_dir && runtime_dir[0])
    {
        if ((size_t)snprintf( backend_state.cache_dir, sizeof(backend_state.cache_dir),
                              "%s/cache/deko3d", runtime_dir ) < sizeof(backend_state.cache_dir))
            make_directories( backend_state.cache_dir );
        if (deko3d_shader_cache_pack_path( runtime_dir, backend_state.cache_file, sizeof(backend_state.cache_file) ))
            pack_ensure_loaded( backend_state.cache_file );
    }

#ifdef WINE_NX_DEKO3D
    {
        DkDeviceMaker device_maker;
        DkQueueMaker queue_maker;
        DkMemBlockMaker mem_maker;
        DkCmdBufMaker cmd_maker;
        uint32_t img_desc_bytes, samp_desc_bytes, desc_total;

        deko_code_cursor = 0;
        deko_data_cursor = 0;
        deko_tex_cursor = 0;
        deko_vtx_attrib_count = 0;
        deko_state_initialized = 0;
        deko_ffp_ready = 0;
        deko_ffp_tried = 0;
        deko_active_rt_tex = 0;
        memset( deko_shader_loaded, 0, sizeof(deko_shader_loaded) );
        memset( deko_tex_loaded, 0, sizeof(deko_tex_loaded) );
        memset( deko_tex_is_rt, 0, sizeof(deko_tex_is_rt) );

        dkDeviceMakerDefaults( &device_maker );
        deko_device = dkDeviceCreate( &device_maker );
        if (deko_device)
        {
            dkQueueMakerDefaults( &queue_maker, deko_device );
            queue_maker.flags = DkQueueFlags_Graphics;
            deko_queue = dkQueueCreate( &queue_maker );

            dkMemBlockMakerDefaults( &mem_maker, deko_device, DEKO3D_CODE_POOL_SIZE );
            mem_maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
            deko_code_mem = dkMemBlockCreate( &mem_maker );

            dkMemBlockMakerDefaults( &mem_maker, deko_device, DEKO3D_DATA_POOL_SIZE );
            mem_maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
            deko_data_mem = dkMemBlockCreate( &mem_maker );

            dkMemBlockMakerDefaults( &mem_maker, deko_device, DEKO3D_CMD_POOL_SIZE );
            mem_maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
            deko_cmd_mem = dkMemBlockCreate( &mem_maker );

            dkMemBlockMakerDefaults( &mem_maker, deko_device, DEKO3D_UPLOAD_CMD_SIZE );
            mem_maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
            deko_upload_cmd_mem = dkMemBlockCreate( &mem_maker );

            dkMemBlockMakerDefaults( &mem_maker, deko_device, DEKO3D_UBO_POOL_SIZE );
            mem_maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
            deko_ubo_mem = dkMemBlockCreate( &mem_maker );

            dkMemBlockMakerDefaults( &mem_maker, deko_device, DEKO3D_TEX_POOL_SIZE );
            mem_maker.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
            deko_tex_mem = dkMemBlockCreate( &mem_maker );

            dkMemBlockMakerDefaults( &mem_maker, deko_device, DEKO3D_TEX_STAGE_SIZE );
            mem_maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
            deko_tex_stage_mem = dkMemBlockCreate( &mem_maker );

            img_desc_bytes = align_up( DEKO3D_MAX_GPU_TEXTURES * (uint32_t)sizeof(DkImageDescriptor), 256u );
            samp_desc_bytes = DEKO3D_MAX_GPU_SAMPLERS * (uint32_t)sizeof(DkSamplerDescriptor);
            desc_total = align_up( img_desc_bytes + samp_desc_bytes, DK_MEMBLOCK_ALIGNMENT );
            deko_sampler_desc_offset = img_desc_bytes;
            dkMemBlockMakerDefaults( &mem_maker, deko_device, desc_total );
            mem_maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
            deko_desc_mem = dkMemBlockCreate( &mem_maker );
            if (deko_desc_mem)
            {
                DkSampler samp;
                DkSamplerDescriptor *samp_descs;
                uint32_t s;
                memset( dkMemBlockGetCpuAddr( deko_desc_mem ), 0, desc_total );
                dkSamplerDefaults( &samp );
                samp.minFilter = DkFilter_Linear;
                samp.magFilter = DkFilter_Linear;
                samp.wrapMode[0] = DkWrapMode_Repeat;
                samp.wrapMode[1] = DkWrapMode_Repeat;
                samp.wrapMode[2] = DkWrapMode_Repeat;
                samp_descs = (DkSamplerDescriptor *)((unsigned char *)dkMemBlockGetCpuAddr( deko_desc_mem ) + deko_sampler_desc_offset);
                for (s = 0; s < DEKO3D_MAX_GPU_SAMPLERS; s++)
                    dkSamplerDescriptorInitialize( &samp_descs[s], &samp );
            }

            dkCmdBufMakerDefaults( &cmd_maker, deko_device );
            deko_cmdbuf = dkCmdBufCreate( &cmd_maker );
            if (deko_cmdbuf && deko_cmd_mem)
                dkCmdBufAddMemory( deko_cmdbuf, deko_cmd_mem, 0, DEKO3D_CMD_POOL_SIZE );

            dkCmdBufMakerDefaults( &cmd_maker, deko_device );
            deko_upload_cmdbuf = dkCmdBufCreate( &cmd_maker );
            if (deko_upload_cmdbuf && deko_upload_cmd_mem)
                dkCmdBufAddMemory( deko_upload_cmdbuf, deko_upload_cmd_mem, 0, DEKO3D_UPLOAD_CMD_SIZE );

            if (deko_queue && deko_code_mem && deko_data_mem && deko_cmd_mem &&
                deko_ubo_mem && deko_cmdbuf && deko_upload_cmdbuf && deko_upload_cmd_mem &&
                deko_tex_mem && deko_tex_stage_mem && deko_desc_mem)
                backend_state.native_device_ready = 1;
            else
                deko3d_backend_shutdown();
        }
    }
#endif

    backend_state.initialized = 1;
    return 1;
}

void deko3d_backend_shutdown( void )
{
    deko3d_backend_destroy_swapchain();
#ifdef WINE_NX_DEKO3D
    if (deko_queue) dkQueueWaitIdle( deko_queue );
    if (deko_upload_cmdbuf) { dkCmdBufDestroy( deko_upload_cmdbuf ); deko_upload_cmdbuf = NULL; }
    if (deko_cmdbuf) { dkCmdBufDestroy( deko_cmdbuf ); deko_cmdbuf = NULL; }
    if (deko_desc_mem) { dkMemBlockDestroy( deko_desc_mem ); deko_desc_mem = NULL; }
    if (deko_tex_stage_mem) { dkMemBlockDestroy( deko_tex_stage_mem ); deko_tex_stage_mem = NULL; }
    if (deko_tex_mem) { dkMemBlockDestroy( deko_tex_mem ); deko_tex_mem = NULL; }
    if (deko_ubo_mem) { dkMemBlockDestroy( deko_ubo_mem ); deko_ubo_mem = NULL; }
    if (deko_upload_cmd_mem) { dkMemBlockDestroy( deko_upload_cmd_mem ); deko_upload_cmd_mem = NULL; }
    if (deko_cmd_mem) { dkMemBlockDestroy( deko_cmd_mem ); deko_cmd_mem = NULL; }
    if (deko_data_mem) { dkMemBlockDestroy( deko_data_mem ); deko_data_mem = NULL; }
    if (deko_code_mem) { dkMemBlockDestroy( deko_code_mem ); deko_code_mem = NULL; }
    if (deko_queue) { dkQueueDestroy( deko_queue ); deko_queue = NULL; }
    if (deko_device) { dkDeviceDestroy( deko_device ); deko_device = NULL; }
    memset( deko_shader_loaded, 0, sizeof(deko_shader_loaded) );
    memset( deko_tex_loaded, 0, sizeof(deko_tex_loaded) );
    deko_vtx_attrib_count = 0;
    deko_state_initialized = 0;
    deko_ffp_ready = 0;
    deko_ffp_tried = 0;
#endif
    pack_reset();
    backend_state.native_device_ready = 0;
    backend_state.initialized = 0;
}

const struct deko3d_backend_state *deko3d_backend_status( void )
{
    return &backend_state;
}
