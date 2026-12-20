#ifndef WINE_NX_DEKO3D_BACKEND_H
#define WINE_NX_DEKO3D_BACKEND_H

#include <stddef.h>
#include <stdint.h>

#define DEKO3D_DKSH_MAGIC 0x48534B44u /* "DKSH" */
#define DEKO3D_DKSH_MIN_SIZE 32u

struct deko3d_backend_state
{
    int initialized;
    int native_device_ready;
    int swapchain_ready;
    uint32_t swapchain_width;
    uint32_t swapchain_height;
    char cache_dir[768];
    char cache_file[832];
    unsigned int cache_hits;
    unsigned int cache_misses;
    unsigned int frames_presented;
    unsigned int gpu_buffers_uploaded;
    unsigned int gpu_shaders_loaded;
};

int deko3d_backend_available( void );
void deko3d_backend_set_game_name( const char *target_path );
int deko3d_backend_init( const char *runtime_dir );
void deko3d_backend_shutdown( void );
const struct deko3d_backend_state *deko3d_backend_status( void );

int deko3d_backend_payload_ready( const char *runtime_dir, unsigned short machine );

int deko3d_backend_create_swapchain( uint32_t width, uint32_t height );
void deko3d_backend_destroy_swapchain( void );
int deko3d_backend_begin_frame( void );
void deko3d_backend_clear( uint32_t flags, uint32_t color_argb, float z, uint32_t stencil );
void deko3d_backend_set_viewport( float x, float y, float w, float h, float min_z, float max_z );
void deko3d_backend_set_render_state( uint32_t state, uint32_t value );
int deko3d_backend_upload_buffer( uint32_t slot_id, const void *data, size_t size, uint64_t *gpu_addr_out );
void deko3d_backend_bind_vbo( uint32_t stream, uint64_t gpu_addr, uint32_t size, uint32_t stride );
void deko3d_backend_bind_ibo( uint64_t gpu_addr, int is_32bit );
struct nx_deko3d_vtx_attrib;
void deko3d_backend_set_vertex_attribs( const struct nx_deko3d_vtx_attrib *attribs, uint32_t count );
int deko3d_backend_alloc_render_target( uint32_t slot_id, uint32_t width, uint32_t height, uint32_t d3d_format );
void deko3d_backend_set_render_target( uint32_t tex_slot_id );
int deko3d_backend_upload_texture( uint32_t slot_id, uint32_t width, uint32_t height,
                                   uint32_t d3d_format, uint32_t pitch, const void *data, size_t size );
void deko3d_backend_bind_texture( uint32_t stage, uint32_t slot_id );
void deko3d_backend_blit_surface( uint32_t width, uint32_t height, uint32_t d3d_format,
                                  uint32_t pitch, const void *data, size_t size );
void deko3d_backend_upload_constants( int is_pixel, const float *data, uint32_t vec4_count );
int deko3d_backend_load_shader( uint32_t slot_id, const void *dksh_data, size_t dksh_size );
void deko3d_backend_bind_shaders( uint32_t vs_slot_id, uint32_t ps_slot_id );
void deko3d_backend_draw( uint32_t prim_type, uint32_t start_vertex, uint32_t prim_count );
void deko3d_backend_draw_indexed( uint32_t prim_type, int32_t base_vertex, uint32_t start_index, uint32_t prim_count );
int deko3d_backend_present( void );

struct deko3d_loading_stats;
void deko3d_backend_show_loading( const struct deko3d_loading_stats *stats, int force );
void deko3d_backend_debug_state( char *out, size_t out_size );

uint64_t deko3d_shader_hash( const void *bytecode, size_t size );
int deko3d_dksh_valid( const void *data, size_t size );
int deko3d_shader_cache_path( const char *runtime_dir, uint64_t hash, char *out, size_t out_size );
int deko3d_shader_cache_pack_path( const char *runtime_dir, char *out, size_t out_size );
int deko3d_shader_cache_store( const char *runtime_dir, uint64_t hash, const void *dksh_data, size_t dksh_size );
int deko3d_shader_cache_lookup( const char *runtime_dir, uint64_t hash, void **out_data, size_t *out_size );

#endif
