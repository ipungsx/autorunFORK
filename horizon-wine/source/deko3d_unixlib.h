#ifndef WINE_NX_DEKO3D_UNIXLIB_H
#define WINE_NX_DEKO3D_UNIXLIB_H

#include <stdint.h>

#define NX_DEKO3D_ABI_VERSION 2u
#define NX_DEKO3D_MAX_DEVICES 8u
#define NX_DEKO3D_MAX_SHADERS 8192u
#define NX_DEKO3D_MAX_BUFFERS 4096u
#define NX_DEKO3D_MAX_TEXTURES 4096u
#define NX_DEKO3D_MAX_STREAMS 16u
#define NX_DEKO3D_MAX_SAMPLERS 16u

enum nx_deko3d_shader_stage
{
    NX_DEKO3D_STAGE_VERTEX = 0,
    NX_DEKO3D_STAGE_PIXEL  = 1
};

enum nx_deko3d_buffer_kind
{
    NX_DEKO3D_BUFFER_VERTEX = 0,
    NX_DEKO3D_BUFFER_INDEX  = 1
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
    uint32_t glsl_translated;
    uint32_t dksh_compiled;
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

struct nx_deko3d_viewport_params
{
    uint32_t device_id;
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
    float    min_z;
    float    max_z;
};

struct nx_deko3d_create_buffer_params
{
    uint32_t device_id;
    uint32_t kind;
    uint32_t size;
    uint32_t usage;
    uint32_t format;
    uint32_t buffer_id;
};

struct nx_deko3d_update_buffer_params
{
    uint32_t device_id;
    uint32_t buffer_id;
    uint32_t offset;
    uint32_t size;
    uint64_t data_ptr;
};

struct nx_deko3d_destroy_buffer_params
{
    uint32_t device_id;
    uint32_t buffer_id;
};

struct nx_deko3d_create_texture_params
{
    uint32_t device_id;
    uint32_t width;
    uint32_t height;
    uint32_t levels;
    uint32_t format;
    uint32_t usage;
    uint32_t texture_id;
};

struct nx_deko3d_update_texture_params
{
    uint32_t device_id;
    uint32_t texture_id;
    uint32_t level;
    uint32_t pitch;
    uint32_t size;
    uint64_t data_ptr;
};

struct nx_deko3d_destroy_texture_params
{
    uint32_t device_id;
    uint32_t texture_id;
};

struct nx_deko3d_bind_stream_params
{
    uint32_t device_id;
    uint32_t stream;
    uint32_t buffer_id;
    uint32_t offset;
    uint32_t stride;
};

struct nx_deko3d_bind_indices_params
{
    uint32_t device_id;
    uint32_t buffer_id;
};

struct nx_deko3d_bind_texture_params
{
    uint32_t device_id;
    uint32_t stage;
    uint32_t texture_id;
};

struct nx_deko3d_shader_constants_params
{
    uint32_t device_id;
    uint32_t stage;
    uint32_t start_register;
    uint32_t vec4_count;
    uint64_t data_ptr;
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

struct nx_deko3d_draw_indexed_params
{
    uint32_t device_id;
    uint32_t prim_type;
    int32_t  base_vertex;
    uint32_t min_vertex_index;
    uint32_t num_vertices;
    uint32_t start_index;
    uint32_t prim_count;
    uint32_t vertex_shader_id;
    uint32_t pixel_shader_id;
};

#define NX_DEKO3D_MAX_ATTRIBS 16u

struct nx_deko3d_vtx_attrib
{
    uint16_t stream;
    uint16_t offset;
    uint8_t  d3d_type;
    uint8_t  usage;
    uint8_t  usage_index;
    uint8_t  reserved;
};

struct nx_deko3d_vertex_decl_params
{
    uint32_t device_id;
    uint32_t attrib_count;
    struct nx_deko3d_vtx_attrib attribs[NX_DEKO3D_MAX_ATTRIBS];
};

struct nx_deko3d_blit_surface_params
{
    uint32_t device_id;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t pitch;
    uint32_t size;
    uint64_t data_ptr;
};

struct nx_deko3d_render_target_params
{
    uint32_t device_id;
    uint32_t rt_index;
    uint32_t texture_id; /* 0 = backbuffer */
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
    nx_deko3d_set_viewport,
    nx_deko3d_create_buffer,
    nx_deko3d_update_buffer,
    nx_deko3d_destroy_buffer,
    nx_deko3d_create_texture,
    nx_deko3d_update_texture,
    nx_deko3d_destroy_texture,
    nx_deko3d_set_stream_source,
    nx_deko3d_set_indices,
    nx_deko3d_set_texture,
    nx_deko3d_set_shader_constants,
    nx_deko3d_draw_primitive,
    nx_deko3d_draw_indexed_primitive,
    nx_deko3d_set_vertex_decl,
    nx_deko3d_blit_surface,
    nx_deko3d_set_render_target,
    nx_deko3d_funcs_count
};

#endif
