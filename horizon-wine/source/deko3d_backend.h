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
    char cache_dir[768];
    unsigned int cache_hits;
    unsigned int cache_misses;
};

int deko3d_backend_available( void );
int deko3d_backend_init( const char *runtime_dir );
void deko3d_backend_shutdown( void );
const struct deko3d_backend_state *deko3d_backend_status( void );

int deko3d_backend_payload_ready( const char *runtime_dir, unsigned short machine );

uint64_t deko3d_shader_hash( const void *bytecode, size_t size );
int deko3d_dksh_valid( const void *data, size_t size );
int deko3d_shader_cache_path( const char *runtime_dir, uint64_t hash, char *out, size_t out_size );
int deko3d_shader_cache_store( const char *runtime_dir, uint64_t hash, const void *dksh_data, size_t dksh_size );
int deko3d_shader_cache_lookup( const char *runtime_dir, uint64_t hash, void **out_data, size_t *out_size );

#endif
