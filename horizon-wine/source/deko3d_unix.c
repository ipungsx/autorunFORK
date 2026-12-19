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
#include "deko3d_unixlib.h"

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#endif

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
};

struct deko3d_shader_slot
{
    int in_use;
    uint32_t device_id;
    uint32_t stage;
    uint64_t hash;
    void *dksh_data;
    size_t dksh_size;
};

static pthread_mutex_t deko3d_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct deko3d_device_slot device_slots[NX_DEKO3D_MAX_DEVICES];
static struct deko3d_shader_slot shader_slots[NX_DEKO3D_MAX_SHADERS];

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
            params->device_id = i + 1;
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
    uint32_t i;

    if (!params || !params->device_id || params->device_id > NX_DEKO3D_MAX_DEVICES)
        return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    if (!device_slots[params->device_id - 1].in_use)
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    for (i = 0; i < NX_DEKO3D_MAX_SHADERS; i++)
    {
        if (shader_slots[i].in_use && shader_slots[i].device_id == params->device_id)
        {
            free( shader_slots[i].dksh_data );
            memset( &shader_slots[i], 0, sizeof(shader_slots[i]) );
        }
    }
    memset( &device_slots[params->device_id - 1], 0, sizeof(device_slots[0]) );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_clear_unix( void *args )
{
    struct nx_deko3d_clear_params *params = args;

    if (!params || !params->device_id || params->device_id > NX_DEKO3D_MAX_DEVICES)
        return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    if (!device_slots[params->device_id - 1].in_use)
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_present_unix( void *args )
{
    struct nx_deko3d_present_params *params = args;
    struct deko3d_device_slot *slot;

    if (!params || !params->device_id || params->device_id > NX_DEKO3D_MAX_DEVICES)
        return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    slot = &device_slots[params->device_id - 1];
    if (!slot->in_use)
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    slot->frame_index++;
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
    uint32_t i;

    if (!params || !params->device_id || params->device_id > NX_DEKO3D_MAX_DEVICES ||
        !params->bytecode_ptr || !params->bytecode_size)
        return STATUS_INVALID_PARAMETER;

    bytecode = (const void *)(uintptr_t)params->bytecode_ptr;
    dksh_in = (const void *)(uintptr_t)params->dksh_ptr;
    hash = deko3d_shader_hash( bytecode, params->bytecode_size );
    params->shader_hash = hash;
    params->cache_hit = 0;
    params->shader_id = 0;

    pthread_mutex_lock( &deko3d_mutex );
    if (!device_slots[params->device_id - 1].in_use)
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    root = current_cache_root();
    if (root && deko3d_shader_cache_lookup( root, hash, &cached, &cached_size ))
    {
        params->cache_hit = 1;
    }
    else if (dksh_in && params->dksh_size && deko3d_dksh_valid( dksh_in, params->dksh_size ))
    {
        cached = malloc( params->dksh_size );
        if (cached)
        {
            memcpy( cached, dksh_in, params->dksh_size );
            cached_size = params->dksh_size;
            if (root) deko3d_shader_cache_store( root, hash, cached, cached_size );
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
            params->shader_id = i + 1;
            pthread_mutex_unlock( &deko3d_mutex );
            return STATUS_SUCCESS;
        }
    }
    free( cached );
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
    memset( slot, 0, sizeof(*slot) );
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_set_render_state_unix( void *args )
{
    struct nx_deko3d_render_state_params *params = args;
    struct deko3d_device_slot *slot;

    if (!params || !params->device_id || params->device_id > NX_DEKO3D_MAX_DEVICES)
        return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    slot = &device_slots[params->device_id - 1];
    if (!slot->in_use)
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    if (params->state < 256) slot->render_states[params->state] = params->value;
    pthread_mutex_unlock( &deko3d_mutex );
    return STATUS_SUCCESS;
}

static NTSTATUS nx_deko3d_draw_primitive_unix( void *args )
{
    struct nx_deko3d_draw_params *params = args;
    struct deko3d_device_slot *slot;

    if (!params || !params->device_id || params->device_id > NX_DEKO3D_MAX_DEVICES)
        return STATUS_INVALID_HANDLE;
    pthread_mutex_lock( &deko3d_mutex );
    slot = &device_slots[params->device_id - 1];
    if (!slot->in_use)
    {
        pthread_mutex_unlock( &deko3d_mutex );
        return STATUS_INVALID_HANDLE;
    }
    slot->draw_calls++;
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
    nx_deko3d_draw_primitive_unix,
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
    nx_deko3d_draw_primitive_unix,
};
C_ASSERT( ARRAY_SIZE(wine_nx_deko3d_unix_funcs) == nx_deko3d_funcs_count );
const unsigned int wine_nx_deko3d_unix_count = ARRAY_SIZE(wine_nx_deko3d_unix_funcs);
