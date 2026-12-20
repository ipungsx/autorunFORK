#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "deko3d_backend.h"
#include "deko3d_loading.h"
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
#define DEKO3D_CODE_POOL_SIZE (16u * 1024u * 1024u)
#define DEKO3D_DATA_POOL_SIZE (16u * 1024u * 1024u)
#define DEKO3D_CMD_POOL_SIZE  (2u * 1024u * 1024u)
#define DEKO3D_UBO_POOL_SIZE  (64u * 1024u)
#define DEKO3D_MAX_GPU_SHADERS 2048u

static DkDevice deko_device;
static DkQueue deko_queue;
static DkMemBlock deko_code_mem;
static DkMemBlock deko_data_mem;
static DkMemBlock deko_cmd_mem;
static DkMemBlock deko_ubo_mem;
static DkMemBlock deko_fb_mem;
static DkMemBlock deko_loading_mem;
static DkCmdBuf deko_cmdbuf;
static DkImage deko_color_imgs[DEKO3D_FB_COUNT];
static DkImage deko_depth_img;
static DkSwapchain deko_swapchain;
static int deko_frame_slot = -1;
static uint32_t deko_code_cursor;
static uint32_t deko_data_cursor;
static DkShader deko_shaders[DEKO3D_MAX_GPU_SHADERS];
static int deko_shader_loaded[DEKO3D_MAX_GPU_SHADERS];
static uint64_t deko_loading_last_ns;
static DkVtxBufferState deko_vbo_states[16];
static int deko_has_vs;
static int deko_has_ps;
static int deko_has_vbo;
static int deko_has_ibo;
#endif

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
    uint64_t hash = 14695981039346656037ULL;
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

int deko3d_shader_cache_path( const char *runtime_dir, uint64_t hash, char *out, size_t out_size )
{
    int length;

    if (!runtime_dir || !runtime_dir[0] || !hash || !out || !out_size) return 0;
    length = snprintf( out, out_size, "%s/cache/deko3d/%016llx.dksh",
                       runtime_dir, (unsigned long long)hash );
    return length > 0 && (size_t)length < out_size;
}

int deko3d_shader_cache_store( const char *runtime_dir, uint64_t hash, const void *dksh_data, size_t dksh_size )
{
    char folder[768], path[832], temp[840];
    FILE *file;
    int ok;

    if (!deko3d_dksh_valid( dksh_data, dksh_size )) return 0;
    if ((size_t)snprintf( folder, sizeof(folder), "%s/cache/deko3d", runtime_dir ) >= sizeof(folder) ||
        !make_directories( folder ) ||
        !deko3d_shader_cache_path( runtime_dir, hash, path, sizeof(path) ) ||
        (size_t)snprintf( temp, sizeof(temp), "%s.new", path ) >= sizeof(temp))
        return 0;
    if (!(file = fopen( temp, "wb" ))) return 0;
    ok = fwrite( dksh_data, 1, dksh_size, file ) == dksh_size && !fflush( file );
    if (fclose( file )) ok = 0;
    if (ok) remove( path );
    if (!ok || rename( temp, path ))
    {
        remove( temp );
        return 0;
    }
    return 1;
}

int deko3d_shader_cache_lookup( const char *runtime_dir, uint64_t hash, void **out_data, size_t *out_size )
{
    char path[832];
    FILE *file;
    long length;
    void *buffer;

    if (!out_data || !out_size) return 0;
    *out_data = NULL;
    *out_size = 0;
    if (!deko3d_shader_cache_path( runtime_dir, hash, path, sizeof(path) ) ||
        !(file = fopen( path, "rb" )))
    {
        backend_state.cache_misses++;
        return 0;
    }
    if (fseek( file, 0, SEEK_END ) || (length = ftell( file )) < (long)DEKO3D_DKSH_MIN_SIZE ||
        length > 16 * 1024 * 1024 || fseek( file, 0, SEEK_SET ) ||
        !(buffer = malloc( (size_t)length )))
    {
        fclose( file );
        backend_state.cache_misses++;
        return 0;
    }
    if (fread( buffer, 1, (size_t)length, file ) != (size_t)length ||
        !deko3d_dksh_valid( buffer, (size_t)length ))
    {
        fclose( file );
        free( buffer );
        backend_state.cache_misses++;
        return 0;
    }
    fclose( file );
    *out_data = buffer;
    *out_size = (size_t)length;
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

int deko3d_backend_begin_frame( void )
{
#ifdef WINE_NX_DEKO3D
    if (deko_swapchain && deko_cmdbuf && deko_frame_slot < 0)
    {
        DkImageView color_view, depth_view;
        DkViewport vp = { 0.0f, 0.0f, (float)backend_state.swapchain_width, (float)backend_state.swapchain_height, 0.0f, 1.0f };
        DkScissor sc = { 0, 0, backend_state.swapchain_width, backend_state.swapchain_height };
        DkRasterizerState rast;
        DkColorState color_state;
        DkColorWriteState color_write;
        DkDepthStencilState ds_state;
        DkVtxAttribState attrib = { 0, 0, 0, DkVtxAttribSize_3x32, DkVtxAttribType_Float, 0 };

        deko_has_vs = 0;
        deko_has_ps = 0;
        deko_has_vbo = 0;
        deko_has_ibo = 0;
        memset( deko_vbo_states, 0, sizeof(deko_vbo_states) );

        deko_frame_slot = dkQueueAcquireImage( deko_queue, deko_swapchain );
        dkCmdBufClear( deko_cmdbuf );
        dkImageViewDefaults( &color_view, &deko_color_imgs[deko_frame_slot] );
        dkImageViewDefaults( &depth_view, &deko_depth_img );
        dkCmdBufBindRenderTarget( deko_cmdbuf, &color_view, &depth_view );
        dkCmdBufSetViewports( deko_cmdbuf, 0, &vp, 1 );
        dkCmdBufSetScissors( deko_cmdbuf, 0, &sc, 1 );

        dkRasterizerStateDefaults( &rast );
        rast.cullMode = DkFace_None;
        dkColorStateDefaults( &color_state );
        dkColorWriteStateDefaults( &color_write );
        dkDepthStencilStateDefaults( &ds_state );
        dkCmdBufBindRasterizerState( deko_cmdbuf, &rast );
        dkCmdBufBindColorState( deko_cmdbuf, &color_state );
        dkCmdBufBindColorWriteState( deko_cmdbuf, &color_write );
        dkCmdBufBindDepthStencilState( deko_cmdbuf, &ds_state );
        dkCmdBufBindVtxAttribState( deko_cmdbuf, &attrib, 1 );
    }
#endif
    return backend_state.swapchain_ready;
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
    if (deko_swapchain && deko_cmdbuf && stream < 16u && gpu_addr && size && stride)
    {
        if (deko_frame_slot < 0) deko3d_backend_begin_frame();
        deko_vbo_states[stream].stride = stride;
        deko_vbo_states[stream].divisor = 0;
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

void deko3d_backend_upload_constants( int is_pixel, const float *data, uint32_t vec4_count )
{
#ifdef WINE_NX_DEKO3D
    if (deko_ubo_mem && deko_cmdbuf && data && vec4_count)
    {
        uint32_t bytes = vec4_count * 16u;
        uint32_t offset = is_pixel ? 16384u : 0u;
        if (bytes > 16384u) bytes = 16384u;
        if (deko_frame_slot < 0) deko3d_backend_begin_frame();
        memcpy( (unsigned char *)dkMemBlockGetCpuAddr( deko_ubo_mem ) + offset, data, bytes );
        dkCmdBufBindUniformBuffer( deko_cmdbuf,
                                   is_pixel ? DkStage_Fragment : DkStage_Vertex, 0,
                                   dkMemBlockGetGpuAddr( deko_ubo_mem ) + offset, bytes );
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

void deko3d_backend_bind_shaders( uint32_t vs_slot_id, uint32_t ps_slot_id )
{
#ifdef WINE_NX_DEKO3D
    deko_has_vs = 0;
    deko_has_ps = 0;
    if (deko_swapchain && deko_cmdbuf)
    {
        DkShader const *list[2];
        uint32_t count = 0;
        if (vs_slot_id && vs_slot_id <= DEKO3D_MAX_GPU_SHADERS && deko_shader_loaded[vs_slot_id - 1])
        {
            list[count++] = &deko_shaders[vs_slot_id - 1];
            deko_has_vs = 1;
        }
        if (ps_slot_id && ps_slot_id <= DEKO3D_MAX_GPU_SHADERS && deko_shader_loaded[ps_slot_id - 1])
        {
            list[count++] = &deko_shaders[ps_slot_id - 1];
            deko_has_ps = 1;
        }
        if (deko_has_vs && deko_has_ps)
        {
            if (deko_frame_slot < 0) deko3d_backend_begin_frame();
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
        if (!vcount) return;
        if (deko_frame_slot < 0) deko3d_backend_begin_frame();
        dkCmdBufDraw( deko_cmdbuf, prim, vcount, 1, start_vertex, 0 );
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
        if (!icount) return;
        if (deko_frame_slot < 0) deko3d_backend_begin_frame();
        dkCmdBufDrawIndexed( deko_cmdbuf, prim, icount, 1, start_index, base_vertex, 0 );
    }
#else
    (void)prim_type; (void)base_vertex; (void)start_index; (void)prim_count;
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
        deko_has_vbo = 0;
        deko_has_ibo = 0;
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
    if (runtime_dir && runtime_dir[0])
    {
        if ((size_t)snprintf( backend_state.cache_dir, sizeof(backend_state.cache_dir),
                              "%s/cache/deko3d", runtime_dir ) < sizeof(backend_state.cache_dir))
            make_directories( backend_state.cache_dir );
    }

#ifdef WINE_NX_DEKO3D
    {
        DkDeviceMaker device_maker;
        DkQueueMaker queue_maker;
        DkMemBlockMaker mem_maker;
        DkCmdBufMaker cmd_maker;

        deko_code_cursor = 0;
        deko_data_cursor = 0;
        memset( deko_shader_loaded, 0, sizeof(deko_shader_loaded) );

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

            dkMemBlockMakerDefaults( &mem_maker, deko_device, DEKO3D_UBO_POOL_SIZE );
            mem_maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
            deko_ubo_mem = dkMemBlockCreate( &mem_maker );

            dkCmdBufMakerDefaults( &cmd_maker, deko_device );
            deko_cmdbuf = dkCmdBufCreate( &cmd_maker );
            if (deko_cmdbuf && deko_cmd_mem)
                dkCmdBufAddMemory( deko_cmdbuf, deko_cmd_mem, 0, DEKO3D_CMD_POOL_SIZE );

            if (deko_queue && deko_code_mem && deko_data_mem && deko_cmd_mem && deko_ubo_mem && deko_cmdbuf)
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
    if (deko_cmdbuf) { dkCmdBufDestroy( deko_cmdbuf ); deko_cmdbuf = NULL; }
    if (deko_ubo_mem) { dkMemBlockDestroy( deko_ubo_mem ); deko_ubo_mem = NULL; }
    if (deko_cmd_mem) { dkMemBlockDestroy( deko_cmd_mem ); deko_cmd_mem = NULL; }
    if (deko_data_mem) { dkMemBlockDestroy( deko_data_mem ); deko_data_mem = NULL; }
    if (deko_code_mem) { dkMemBlockDestroy( deko_code_mem ); deko_code_mem = NULL; }
    if (deko_queue) { dkQueueDestroy( deko_queue ); deko_queue = NULL; }
    if (deko_device) { dkDeviceDestroy( deko_device ); deko_device = NULL; }
    memset( deko_shader_loaded, 0, sizeof(deko_shader_loaded) );
#endif
    backend_state.native_device_ready = 0;
    backend_state.initialized = 0;
}

const struct deko3d_backend_state *deko3d_backend_status( void )
{
    return &backend_state;
}
