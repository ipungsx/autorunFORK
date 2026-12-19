#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "deko3d_backend.h"
#include "launcher_settings.h"

#ifdef WINE_NX_DEKO3D
#include <deko3d.h>
#endif

static struct deko3d_backend_state backend_state;

#ifdef WINE_NX_DEKO3D
static DkDevice deko_device;
static DkQueue deko_queue;
static DkMemBlock deko_code_mem;
static DkMemBlock deko_data_mem;
static DkCmdBuf deko_cmdbuf;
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

        dkDeviceMakerDefaults( &device_maker );
        deko_device = dkDeviceCreate( &device_maker );
        if (deko_device)
        {
            dkQueueMakerDefaults( &queue_maker, deko_device );
            queue_maker.flags = DkQueueFlags_Graphics;
            deko_queue = dkQueueCreate( &queue_maker );

            dkMemBlockMakerDefaults( &mem_maker, deko_device, 4u * 1024u * 1024u );
            mem_maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
            deko_code_mem = dkMemBlockCreate( &mem_maker );

            dkMemBlockMakerDefaults( &mem_maker, deko_device, 8u * 1024u * 1024u );
            mem_maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
            deko_data_mem = dkMemBlockCreate( &mem_maker );

            dkCmdBufMakerDefaults( &cmd_maker, deko_device );
            deko_cmdbuf = dkCmdBufCreate( &cmd_maker );

            if (deko_queue && deko_code_mem && deko_data_mem && deko_cmdbuf)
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
#ifdef WINE_NX_DEKO3D
    if (deko_queue) dkQueueWaitIdle( deko_queue );
    if (deko_cmdbuf) { dkCmdBufDestroy( deko_cmdbuf ); deko_cmdbuf = NULL; }
    if (deko_data_mem) { dkMemBlockDestroy( deko_data_mem ); deko_data_mem = NULL; }
    if (deko_code_mem) { dkMemBlockDestroy( deko_code_mem ); deko_code_mem = NULL; }
    if (deko_queue) { dkQueueDestroy( deko_queue ); deko_queue = NULL; }
    if (deko_device) { dkDeviceDestroy( deko_device ); deko_device = NULL; }
#endif
    backend_state.native_device_ready = 0;
    backend_state.initialized = 0;
}

const struct deko3d_backend_state *deko3d_backend_status( void )
{
    return &backend_state;
}
