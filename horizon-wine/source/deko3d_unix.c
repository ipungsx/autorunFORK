#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winternl.h"
#include "wine/unixlib.h"

#include "deko3d_backend.h"
#include "deko3d_loading.h"
#include "deko3d_shader.h"
#include "deko3d_unixlib.h"

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#endif

extern void wine_nx_runtime_trace( const char *message ) __attribute__((weak));

static void deko3d_trace( const char *message )
{
    if (&wine_nx_runtime_trace) wine_nx_runtime_trace( message );
}

struct deko3d_stream_binding
{
    uint32_t buffer_id;
    uint32_t offset;
    uint32_t stride;
};

struct deko3d_device_slot
{
    int in_use;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t windowed;
    uint32_t vsync;
    uint32_t frame_index;
    uint32_t draw_calls;
    uint32_t render_states[256];
    struct deko3d_stream_binding streams[NX_DEKO3D_MAX_STREAMS];
    uint32_t index_buffer_id;
    uint32_t bound_textures[NX_DEKO3D_MAX_SAMPLERS];
    float vs_constants[256 * 4];
    float ps_constants[256 * 4];
};

struct deko3d_shader_slot
{
    int in_use;
    uint32_t device_id;
    uint32_t stage;
    uint64_t hash;
    void *dksh_data;
    size_t dksh_size;
    char *glsl_source;
};

struct deko3d_buffer_slot
{
    int in_use;
    uint32_t device_id;
    uint32_t kind;
    uint32_t size;
    uint32_t usage;
    uint32_t format;
    uint64_t gpu_addr;
    void *data;
};

struct deko3d_texture_slot
{
    int in_use;
    uint32_t device_id;
    uint32_t width;
    uint32_t height;
    uint32_t levels;
    uint32_t format;
    uint32_t usage;
    void *level0_data;
    size_t level0_size;
};

static pthread_mutex_t deko3d_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct deko3d_device_slot device_slots[NX_DEKO3D_MAX_DEVICES];
static struct deko3d_shader_slot shader_slots[NX_DEKO3D_MAX_SHADERS];
static struct deko3d_buffer_slot buffer_slots[NX_DEKO3D_MAX_BUFFERS];
static struct deko3d_texture_slot texture_slots[NX_DEKO3D_MAX_TEXTURES];
static struct deko3d_loading_stats loading_stats;

static const char *current_cache_root( void )
{
    static char root[768];
    const struct deko3d_backend_state *state = deko3d_backend_status();
    const char *suffix;

    if (!state->cache_dir[0]) return NULL;
    suffix = strstr( state->cache_dir, "/cache/deko3d" );
    if (!suffix || (size_t)(suffix - state->cache_dir) >= sizeof(root)) return NULL;
    memcpy( root, state->cache_dir, (size_t)(suffix - state->cache_dir) );
    root[suffix - state->cache_dir] = 0;
    return root;
}

static struct deko3d_device_slot *get_device_locked( uint32_t device_id )
{
    if (!device_id || device_id > NX_DEKO3D_MAX_DEVICES) return NULL;
    if (!device_slots[device_id - 1].in_use) return NULL;
    return &device_slots[device_id - 1];
}

static NTSTATUS nx_deko3d_query_caps_unix( void *args )
{
    struct nx_deko3d_caps_params *params = args;
    const struct deko3d_backend_state *state;

    if (!params) return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock( &deko3d_mutex );
    state = deko3d_backend_status();
    params->abi_version = NX_DEKO3D_ABI_VERSION;
    params->available = deko3d_backend_available();
    params->native_ready = state->native_device_ready;
    params->vram_mib = 1024;
    params->max_texture_width = 8192;
    params->max_texture_height = 8192;
    params->cache_hits = state->cache_hits;
    params->cache_misses = state->cache_misses;
    snprintf( params->adapter_name, sizeof(params->adapter_name), "NVIDIA Tegra X1 (Deko3D)" );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_create_device_unix( void *args )
{
    struct nx_deko3d_create_device_params *params = args;
    uint32_t i;

    if (!params) return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock( &deko3d_mutex );
    for (i = 0; i < NX_DEKO3D_MAX_DEVICES; i++)
    {
        if (!device_slots[i].in_use)
        {
            memset( &device_slots[i], 0, sizeof(device_slots[i]) );
            device_slots[i].in_use = 1;
            device_slots[i].width = params->width ? params->width : 1280;
            device_slots[i].height = params->height ? params->height : 720;
            device_slots[i].format = params->format;
            device_slots[i].windowed = params->windowed;
            device_slots[i].vsync = params->vsync;
            deko3d_backend_create_swapchain( device_slots[i].width, device_slots[i].height );
            memset( &loading_stats, 0, sizeof(loading_stats) );
            deko3d_backend_show_loading( &loading_stats, 1 );
            params->device_id = i + 1;
            {
                char msg[192];
                snprintf( msg, sizeof(msg), "[DEKO3D] device %u created (%ux%u, swapchain=%d, uam=%d)",
                          params->device_id, device_slots[i].width, device_slots[i].height,
                          deko3d_backend_status()->swapchain_ready, deko3d_runtime_compiler_available() );
                deko3d_trace( msg );
            }
            pthread_mutex_unlock( &deko3d_mutex );
            return STATUS_SUCCESS;
        }
    }
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_INSUFFICIENT_RESOURCES;
}

static NTSTATUS nx_deko3d_destroy_device_unix( void *args )
{
    struct nx_deko3d_destroy_device_params *params = args;
    struct deko3d_device_slot *slot;
    uint32_t i;

    if (!params) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    if (!(slot = get_device_locked( params->device_id )))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    for (i = 0; i < NX_DEKO3D_MAX_SHADERS; i++)
        if (shader_slots[i].in_use && shader_slots[i].device_id == params->device_id)
        {
            free( shader_slots[i].dksh_data );
            free( shader_slots[i].glsl_source );
            memset( &shader_slots[i], 0, sizeof(shader_slots[i]) );
        }
    for (i = 0; i < NX_DEKO3D_MAX_BUFFERS; i++)
        if (buffer_slots[i].in_use && buffer_slots[i].device_id == params->device_id)
        {
            free( buffer_slots[i].data );
            memset( &buffer_slots[i], 0, sizeof(buffer_slots[i]) );
        }
    for (i = 0; i < NX_DEKO3D_MAX_TEXTURES; i++)
        if (texture_slots[i].in_use && texture_slots[i].device_id == params->device_id)
        {
            free( texture_slots[i].level0_data );
            memset( &texture_slots[i], 0, sizeof(texture_slots[i]) );
        }
    deko3d_backend_destroy_swapchain();
    memset( slot, 0, sizeof(*slot) );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_clear_unix( void *args )
{
    struct nx_deko3d_clear_params *params = args;

    if (!params) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    if (!get_device_locked( params->device_id ))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    deko3d_backend_clear( params->flags, params->color_argb, params->z, params->stencil );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_present_unix( void *args )
{
    struct nx_deko3d_present_params *params = args;
    struct deko3d_device_slot *slot;

    if (!params) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    if (!(slot = get_device_locked( params->device_id )))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    deko3d_backend_present();
    slot->frame_index++;
    if (slot->frame_index <= 2 || slot->frame_index == 5 || slot->frame_index == 10 ||
        slot->frame_index == 60 || (slot->frame_index % 300u) == 0)
    {
        char dbg[128], msg[256];
        deko3d_backend_debug_state( dbg, sizeof(dbg) );
        snprintf( msg, sizeof(msg), "[DEKO3D] present frame=%u draws=%u shaders=%u (%s)",
                  slot->frame_index, slot->draw_calls, deko3d_backend_status()->gpu_shaders_loaded, dbg );
        deko3d_trace( msg );
    }
    slot->draw_calls = 0;
    params->frame_index = slot->frame_index;
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_create_shader_unix( void *args )
{
    struct nx_deko3d_create_shader_params *params = args;
    const void *bytecode, *dksh_in;
    const char *root;
    uint64_t hash;
    void *cached = NULL;
    size_t cached_size = 0;
    char *glsl = NULL;
    uint32_t i;

    if (!params || !params->bytecode_ptr || !params->bytecode_size)
        return STATUS_INVALID_PARAMETER;

    bytecode = (const void *)(uintptr_t)params->bytecode_ptr;
    dksh_in = (const void *)(uintptr_t)params->dksh_ptr;
    hash = deko3d_shader_hash( bytecode, params->bytecode_size );
    params->shader_hash = hash;
    params->cache_hit = 0;
    params->glsl_translated = 0;
    params->dksh_compiled = 0;
    params->shader_id = 0;

    pthread_mutex_lock( &deko3d_mutex );
    if (!get_device_locked( params->device_id ))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    root = current_cache_root();
    if (root && deko3d_shader_cache_lookup( root, hash, &cached, &cached_size ))
    {
        params->cache_hit = 1;
        loading_stats.cached++;
    }
    else
    {
        if (dksh_in && params->dksh_size && deko3d_dksh_valid( dksh_in, params->dksh_size ))
        {
            cached = malloc( params->dksh_size );
            if (cached)
            {
                memcpy( cached, dksh_in, params->dksh_size );
                cached_size = params->dksh_size;
                if (root) deko3d_shader_cache_store( root, hash, cached, cached_size );
            }
        }
        if (params->bytecode_size >= 8 && (params->bytecode_size & 3u) == 0)
        {
            char *tmp = malloc( 262144 );
            if (tmp)
            {
                if (deko3d_translate_d3d9_to_glsl( (const uint32_t *)bytecode,
                                                   params->bytecode_size / 4u, tmp, 262144, NULL ))
                {
                    glsl = tmp;
                    params->glsl_translated = 1;
                    if (!cached && root && deko3d_runtime_compiler_available())
                    {
                        char cache_path[832];
                        int first_compile = (loading_stats.compiled == 0 && loading_stats.failed == 0);
                        int compiled_ok = 0;
                        loading_stats.current_is_pixel = (params->stage == NX_DEKO3D_STAGE_PIXEL);
                        loading_stats.current_hash = hash;
                        loading_stats.tick++;
                        deko3d_backend_show_loading( &loading_stats, first_compile );
                        if (deko3d_shader_cache_path( root, hash, cache_path, sizeof(cache_path) ) &&
                            deko3d_compile_glsl_to_dksh( params->stage == NX_DEKO3D_STAGE_PIXEL, glsl, cache_path ))
                        {
                            FILE *f = fopen( cache_path, "rb" );
                            if (f)
                            {
                                long len;
                                if (!fseek( f, 0, SEEK_END ) && (len = ftell( f )) >= (long)DEKO3D_DKSH_MIN_SIZE &&
                                    len <= 16 * 1024 * 1024 && !fseek( f, 0, SEEK_SET ))
                                {
                                    void *buf = malloc( (size_t)len );
                                    if (buf && fread( buf, 1, (size_t)len, f ) == (size_t)len &&
                                        deko3d_dksh_valid( buf, (size_t)len ))
                                    {
                                        deko3d_shader_cache_store( root, hash, buf, (size_t)len );
                                        cached = buf;
                                        cached_size = (size_t)len;
                                        compiled_ok = 1;
                                    }
                                    else
                                    {
                                        free( buf );
                                    }
                                }
                                fclose( f );
                            }
                            remove( cache_path );
                        }
                        if (compiled_ok)
                        {
                            params->dksh_compiled = 1;
                            loading_stats.compiled++;
                        }
                        else
                        {
                            loading_stats.failed++;
                            if (loading_stats.failed <= 5u)
                            {
                                char msg[256];
                                snprintf( msg, sizeof(msg),
                                          "[DEKO3D] uam FAILED %016llx (%s, glsl_len=%u, bc=%u)",
                                          (unsigned long long)hash,
                                          params->stage == NX_DEKO3D_STAGE_PIXEL ? "PS" : "VS",
                                          (unsigned)strlen( glsl ), (unsigned)params->bytecode_size );
                                deko3d_trace( msg );
                            }
                        }
                        loading_stats.tick++;
                        deko3d_backend_show_loading( &loading_stats, 0 );
                        {
                            unsigned int total = loading_stats.compiled + loading_stats.failed;
                            if (total <= 5 || (total % 25u) == 0)
                            {
                                char msg[192];
                                snprintf( msg, sizeof(msg),
                                          "[DEKO3D] shader %016llx (%s) compiled=%u cached=%u failed=%u",
                                          (unsigned long long)hash,
                                          params->stage == NX_DEKO3D_STAGE_PIXEL ? "PS" : "VS",
                                          loading_stats.compiled, loading_stats.cached, loading_stats.failed );
                                deko3d_trace( msg );
                            }
                        }
                    }
                }
                else
                {
                    loading_stats.failed++;
                    if (loading_stats.failed <= 5u)
                    {
                        char msg[192];
                        snprintf( msg, sizeof(msg),
                                  "[DEKO3D] translate FAILED %016llx (%s, bc=%u)",
                                  (unsigned long long)hash,
                                  params->stage == NX_DEKO3D_STAGE_PIXEL ? "PS" : "VS",
                                  (unsigned)params->bytecode_size );
                        deko3d_trace( msg );
                    }
                    free( tmp );
                }
            }
        }
    }

    for (i = 0; i < NX_DEKO3D_MAX_SHADERS; i++)
    {
        if (!shader_slots[i].in_use)
        {
            shader_slots[i].in_use = 1;
            shader_slots[i].device_id = params->device_id;
            shader_slots[i].stage = params->stage;
            shader_slots[i].hash = hash;
            shader_slots[i].dksh_data = cached;
            shader_slots[i].dksh_size = cached_size;
            shader_slots[i].glsl_source = glsl;
            params->shader_id = i + 1;
            if (cached && cached_size)
                deko3d_backend_load_shader( params->shader_id, cached, cached_size );
            pthread_mutex_unlock( &deko3d_mutex );
            return STATUS_SUCCESS;
        }
    }
    free( cached );
    free( glsl );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_INSUFFICIENT_RESOURCES;
}

static NTSTATUS nx_deko3d_destroy_shader_unix( void *args )
{
    struct nx_deko3d_destroy_shader_params *params = args;
    struct deko3d_shader_slot *slot;

    if (!params || !params->shader_id || params->shader_id > NX_DEKO3D_MAX_SHADERS)
        return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    slot = &shader_slots[params->shader_id - 1];
    if (!slot->in_use || (params->device_id && slot->device_id != params->device_id))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    free( slot->dksh_data );
    free( slot->glsl_source );
    memset( slot, 0, sizeof(*slot) );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_set_render_state_unix( void *args )
{
    struct nx_deko3d_render_state_params *params = args;
    struct deko3d_device_slot *slot;

    if (!params) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    if (!(slot = get_device_locked( params->device_id )))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    if (params->state < 256) slot->render_states[params->state] = params->value;
    deko3d_backend_set_render_state( params->state, params->value );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_set_viewport_unix( void *args )
{
    struct nx_deko3d_viewport_params *params = args;

    if (!params) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    if (!get_device_locked( params->device_id ))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    deko3d_backend_set_viewport( (float)params->x, (float)params->y,
                                 (float)params->width, (float)params->height,
                                 params->min_z, params->max_z );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_create_buffer_unix( void *args )
{
    struct nx_deko3d_create_buffer_params *params = args;
    uint32_t i;

    if (!params || !params->size || params->size > 64u * 1024u * 1024u)
        return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock( &deko3d_mutex );
    if (!get_device_locked( params->device_id ))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    for (i = 0; i < NX_DEKO3D_MAX_BUFFERS; i++)
    {
        if (!buffer_slots[i].in_use)
        {
            void *mem = calloc( 1, params->size );
            if (!mem)
            {
                pthread_mutex_unlock( &deko3d_mutex );
                return STATUS_NO_MEMORY;
            }
            buffer_slots[i].in_use = 1;
            buffer_slots[i].device_id = params->device_id;
            buffer_slots[i].kind = params->kind;
            buffer_slots[i].size = params->size;
            buffer_slots[i].usage = params->usage;
            buffer_slots[i].format = params->format;
            buffer_slots[i].data = mem;
            params->buffer_id = i + 1;
            pthread_mutex_unlock( &deko3d_mutex );
            return STATUS_SUCCESS;
        }
    }
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_INSUFFICIENT_RESOURCES;
}

static NTSTATUS nx_deko3d_update_buffer_unix( void *args )
{
    struct nx_deko3d_update_buffer_params *params = args;
    struct deko3d_buffer_slot *buf;

    if (!params || !params->buffer_id || params->buffer_id > NX_DEKO3D_MAX_BUFFERS || !params->data_ptr)
        return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock( &deko3d_mutex );
    buf = &buffer_slots[params->buffer_id - 1];
    if (!buf->in_use || buf->device_id != params->device_id ||
        params->offset > buf->size || params->size > buf->size - params->offset)
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_PARAMETER;
    }
    memcpy( (unsigned char *)buf->data + params->offset, (const void *)(uintptr_t)params->data_ptr, params->size );
    deko3d_backend_upload_buffer( params->buffer_id, buf->data, buf->size, &buf->gpu_addr );
    if (buf->gpu_addr)
    {
        struct deko3d_device_slot *dev = get_device_locked( params->device_id );
        if (dev)
        {
            uint32_t s;
            for (s = 0; s < NX_DEKO3D_MAX_STREAMS; s++)
            {
                if (dev->streams[s].buffer_id == params->buffer_id && dev->streams[s].offset < buf->size)
                    deko3d_backend_bind_vbo( s, buf->gpu_addr + dev->streams[s].offset,
                                             buf->size - dev->streams[s].offset, dev->streams[s].stride );
            }
            if (dev->index_buffer_id == params->buffer_id)
                deko3d_backend_bind_ibo( buf->gpu_addr, buf->format == 102 );
        }
    }
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_destroy_buffer_unix( void *args )
{
    struct nx_deko3d_destroy_buffer_params *params = args;
    struct deko3d_buffer_slot *buf;

    if (!params || !params->buffer_id || params->buffer_id > NX_DEKO3D_MAX_BUFFERS)
        return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    buf = &buffer_slots[params->buffer_id - 1];
    if (!buf->in_use || (params->device_id && buf->device_id != params->device_id))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    free( buf->data );
    memset( buf, 0, sizeof(*buf) );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_create_texture_unix( void *args )
{
    struct nx_deko3d_create_texture_params *params = args;
    uint32_t i;

    if (!params || !params->width || !params->height || params->width > 8192 || params->height > 8192)
        return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock( &deko3d_mutex );
    if (!get_device_locked( params->device_id ))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    for (i = 0; i < NX_DEKO3D_MAX_TEXTURES; i++)
    {
        if (!texture_slots[i].in_use)
        {
            memset( &texture_slots[i], 0, sizeof(texture_slots[i]) );
            texture_slots[i].in_use = 1;
            texture_slots[i].device_id = params->device_id;
            texture_slots[i].width = params->width;
            texture_slots[i].height = params->height;
            texture_slots[i].levels = params->levels ? params->levels : 1;
            texture_slots[i].format = params->format;
            texture_slots[i].usage = params->usage;
            params->texture_id = i + 1;
            if (params->usage & 1u) /* D3DUSAGE_RENDERTARGET */
                deko3d_backend_alloc_render_target( params->texture_id, params->width, params->height, params->format );
            pthread_mutex_unlock( &deko3d_mutex );
            return STATUS_SUCCESS;
        }
    }
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_INSUFFICIENT_RESOURCES;
}

static NTSTATUS nx_deko3d_update_texture_unix( void *args )
{
    struct nx_deko3d_update_texture_params *params = args;
    struct deko3d_texture_slot *tex;

    if (!params || !params->texture_id || params->texture_id > NX_DEKO3D_MAX_TEXTURES ||
        !params->data_ptr || !params->size || params->size > 64u * 1024u * 1024u)
        return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock( &deko3d_mutex );
    tex = &texture_slots[params->texture_id - 1];
    if (!tex->in_use || tex->device_id != params->device_id)
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    if (params->level == 0)
    {
        void *copy = malloc( params->size );
        if (!copy)
        {
            pthread_mutex_unlock( &deko3d_mutex );
            return STATUS_NO_MEMORY;
        }
        memcpy( copy, (const void *)(uintptr_t)params->data_ptr, params->size );
        free( tex->level0_data );
        tex->level0_data = copy;
        tex->level0_size = params->size;
        deko3d_backend_upload_texture( params->texture_id, tex->width, tex->height,
                                       tex->format, params->pitch, copy, params->size );
    }
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_destroy_texture_unix( void *args )
{
    struct nx_deko3d_destroy_texture_params *params = args;
    struct deko3d_texture_slot *tex;

    if (!params || !params->texture_id || params->texture_id > NX_DEKO3D_MAX_TEXTURES)
        return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    tex = &texture_slots[params->texture_id - 1];
    if (!tex->in_use || (params->device_id && tex->device_id != params->device_id))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    free( tex->level0_data );
    memset( tex, 0, sizeof(*tex) );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_set_stream_source_unix( void *args )
{
    struct nx_deko3d_bind_stream_params *params = args;
    struct deko3d_device_slot *slot;

    if (!params || params->stream >= NX_DEKO3D_MAX_STREAMS) return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock( &deko3d_mutex );
    if (!(slot = get_device_locked( params->device_id )))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    slot->streams[params->stream].buffer_id = params->buffer_id;
    slot->streams[params->stream].offset = params->offset;
    slot->streams[params->stream].stride = params->stride;
    if (params->buffer_id && params->buffer_id <= NX_DEKO3D_MAX_BUFFERS && buffer_slots[params->buffer_id - 1].in_use)
    {
        struct deko3d_buffer_slot *b = &buffer_slots[params->buffer_id - 1];
        if (b->gpu_addr && params->offset < b->size)
            deko3d_backend_bind_vbo( params->stream, b->gpu_addr + params->offset, b->size - params->offset, params->stride );
    }
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_set_indices_unix( void *args )
{
    struct nx_deko3d_bind_indices_params *params = args;
    struct deko3d_device_slot *slot;

    if (!params) return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock( &deko3d_mutex );
    if (!(slot = get_device_locked( params->device_id )))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    slot->index_buffer_id = params->buffer_id;
    if (params->buffer_id && params->buffer_id <= NX_DEKO3D_MAX_BUFFERS && buffer_slots[params->buffer_id - 1].in_use)
    {
        struct deko3d_buffer_slot *b = &buffer_slots[params->buffer_id - 1];
        deko3d_backend_bind_ibo( b->gpu_addr, b->format == 102 ); /* D3DFMT_INDEX32 = 102 */
    }
    else
    {
        deko3d_backend_bind_ibo( 0, 0 );
    }
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_set_texture_unix( void *args )
{
    struct nx_deko3d_bind_texture_params *params = args;
    struct deko3d_device_slot *slot;

    if (!params || params->stage >= NX_DEKO3D_MAX_SAMPLERS) return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock( &deko3d_mutex );
    if (!(slot = get_device_locked( params->device_id )))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    slot->bound_textures[params->stage] = params->texture_id;
    deko3d_backend_bind_texture( params->stage, params->texture_id );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_set_shader_constants_unix( void *args )
{
    struct nx_deko3d_shader_constants_params *params = args;
    struct deko3d_device_slot *slot;
    float *bank;

    if (!params || !params->data_ptr || params->start_register >= 256 ||
        params->vec4_count > 256 - params->start_register)
        return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock( &deko3d_mutex );
    if (!(slot = get_device_locked( params->device_id )))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    bank = params->stage == NX_DEKO3D_STAGE_PIXEL ? slot->ps_constants : slot->vs_constants;
    memcpy( bank + params->start_register * 4u,
            (const void *)(uintptr_t)params->data_ptr,
            (size_t)params->vec4_count * 4u * sizeof(float) );
    deko3d_backend_upload_constants( params->stage == NX_DEKO3D_STAGE_PIXEL, bank, 256 );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_draw_primitive_unix( void *args )
{
    struct nx_deko3d_draw_params *params = args;
    struct deko3d_device_slot *slot;

    if (!params) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    if (!(slot = get_device_locked( params->device_id )))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    deko3d_backend_bind_shaders( params->vertex_shader_id, params->pixel_shader_id );
    deko3d_backend_draw( params->prim_type, params->start_vertex, params->prim_count );
    slot->draw_calls++;
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_draw_indexed_primitive_unix( void *args )
{
    struct nx_deko3d_draw_indexed_params *params = args;
    struct deko3d_device_slot *slot;

    if (!params) return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    if (!(slot = get_device_locked( params->device_id )))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    deko3d_backend_bind_shaders( params->vertex_shader_id, params->pixel_shader_id );
    deko3d_backend_draw_indexed( params->prim_type, params->base_vertex,
                                 params->start_index, params->prim_count );
    slot->draw_calls++;
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_set_vertex_decl_unix( void *args )
{
    struct nx_deko3d_vertex_decl_params *params = args;

    if (!params) return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock( &deko3d_mutex );
    if (!get_device_locked( params->device_id ))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    deko3d_backend_set_vertex_attribs( params->attribs, params->attrib_count );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_blit_surface_unix( void *args )
{
    struct nx_deko3d_blit_surface_params *params = args;

    if (!params || !params->data_ptr || !params->size) return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock( &deko3d_mutex );
    if (!get_device_locked( params->device_id ))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    deko3d_backend_blit_surface( params->width, params->height, params->format,
                                 params->pitch, (const void *)(uintptr_t)params->data_ptr, params->size );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_set_render_target_unix( void *args )
{
    struct nx_deko3d_render_target_params *params = args;

    if (!params) return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock( &deko3d_mutex );
    if (!get_device_locked( params->device_id ))
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    if (params->rt_index == 0)
        deko3d_backend_set_render_target( params->texture_id );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

const unixlib_entry_t wine_nx_deko3d_wow64_unix_funcs[] =
{
    nx_deko3d_query_caps_unix,
    nx_deko3d_create_device_unix,
    nx_deko3d_destroy_device_unix,
    nx_deko3d_clear_unix,
    nx_deko3d_present_unix,
    nx_deko3d_create_shader_unix,
    nx_deko3d_destroy_shader_unix,
    nx_deko3d_set_render_state_unix,
    nx_deko3d_set_viewport_unix,
    nx_deko3d_create_buffer_unix,
    nx_deko3d_update_buffer_unix,
    nx_deko3d_destroy_buffer_unix,
    nx_deko3d_create_texture_unix,
    nx_deko3d_update_texture_unix,
    nx_deko3d_destroy_texture_unix,
    nx_deko3d_set_stream_source_unix,
    nx_deko3d_set_indices_unix,
    nx_deko3d_set_texture_unix,
    nx_deko3d_set_shader_constants_unix,
    nx_deko3d_draw_primitive_unix,
    nx_deko3d_draw_indexed_primitive_unix,
    nx_deko3d_set_vertex_decl_unix,
    nx_deko3d_blit_surface_unix,
    nx_deko3d_set_render_target_unix,
};
C_ASSERT( ARRAY_SIZE(wine_nx_deko3d_wow64_unix_funcs) == nx_deko3d_funcs_count );
const unsigned int wine_nx_deko3d_wow64_unix_count = ARRAY_SIZE(wine_nx_deko3d_wow64_unix_funcs);

const unixlib_entry_t wine_nx_deko3d_unix_funcs[] =
{
    nx_deko3d_query_caps_unix,
    nx_deko3d_create_device_unix,
    nx_deko3d_destroy_device_unix,
    nx_deko3d_clear_unix,
    nx_deko3d_present_unix,
    nx_deko3d_create_shader_unix,
    nx_deko3d_destroy_shader_unix,
    nx_deko3d_set_render_state_unix,
    nx_deko3d_set_viewport_unix,
    nx_deko3d_create_buffer_unix,
    nx_deko3d_update_buffer_unix,
    nx_deko3d_destroy_buffer_unix,
    nx_deko3d_create_texture_unix,
    nx_deko3d_update_texture_unix,
    nx_deko3d_destroy_texture_unix,
    nx_deko3d_set_stream_source_unix,
    nx_deko3d_set_indices_unix,
    nx_deko3d_set_texture_unix,
    nx_deko3d_set_shader_constants_unix,
    nx_deko3d_draw_primitive_unix,
    nx_deko3d_draw_indexed_primitive_unix,
    nx_deko3d_set_vertex_decl_unix,
    nx_deko3d_blit_surface_unix,
    nx_deko3d_set_render_target_unix,
};
C_ASSERT( ARRAY_SIZE(wine_nx_deko3d_unix_funcs) == nx_deko3d_funcs_count );
const unsigned int wine_nx_deko3d_unix_count = ARRAY_SIZE(wine_nx_deko3d_unix_funcs);
