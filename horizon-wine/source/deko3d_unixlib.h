#ifndef WINE_NX_DEKO3D_UNIXLIB_H
#define WINE_NX_DEKO3D_UNIXLIB_H

#include <stdint.h>

#define NX_DEKO3D_ABI_VERSION 1u
#define NX_DEKO3D_MAX_DEVICES 8u
#define NX_DEKO3D_MAX_SHADERS 256u

enum nx_deko3d_shader_stage
{
    NX_DEKO3D_STAGE_VERTEX = 0,
    NX_DEKO3D_STAGE_PIXEL  = 1
};

struct nx_deko3d_caps_params
{
    uint32_t abi_version;
    uint32_t available;
    uint32_t native_ready;
    uint32_t vram_mib;
    uint32_t max_texture_width;
    uint32_t max_texture_height;
    uint32_t cache_hits;
    uint32_t cache_misses;
    char     adapter_name[128];
};

struct nx_deko3d_create_device_params
{
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t windowed;
    uint32_t vsync;
    uint32_t device_id;
};

struct nx_deko3d_destroy_device_params
{
    uint32_t device_id;
};

struct nx_deko3d_clear_params
{
    uint32_t device_id;
    uint32_t flags;
    uint32_t color_argb;
    float    z;
    uint32_t stencil;
};

struct nx_deko3d_present_params
{
    uint32_t device_id;
    uint32_t frame_index;
};

struct nx_deko3d_create_shader_params
{
    uint32_t device_id;
    uint32_t stage;
    uint64_t bytecode_ptr;
    uint32_t bytecode_size;
    uint64_t dksh_ptr;
    uint32_t dksh_size;
    uint64_t shader_hash;
    uint32_t shader_id;
    uint32_t cache_hit;
};

struct nx_deko3d_destroy_shader_params
{
    uint32_t device_id;
    uint32_t shader_id;
};

struct nx_deko3d_render_state_params
{
    uint32_t device_id;
    uint32_t state;
    uint32_t value;
};

struct nx_deko3d_draw_params
{
    uint32_t device_id;
    uint32_t prim_type;
    uint32_t start_vertex;
    uint32_t prim_count;
    uint32_t vertex_shader_id;
    uint32_t pixel_shader_id;
};

enum nx_deko3d_funcs
{
    nx_deko3d_query_caps,
    nx_deko3d_create_device,
    nx_deko3d_destroy_device,
    nx_deko3d_clear,
    nx_deko3d_present,
    nx_deko3d_create_shader,
    nx_deko3d_destroy_shader,
    nx_deko3d_set_render_state,
    nx_deko3d_draw_primitive,
    nx_deko3d_funcs_count
};

#endif
