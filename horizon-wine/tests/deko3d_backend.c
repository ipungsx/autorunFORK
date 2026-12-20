#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "deko3d_backend.h"

int main( void )
{
    char root[] = "/tmp/deko3d-test-XXXXXX";
    char path[1024];
    unsigned char fake_bytecode[16] = { 0x00, 0x03, 0xff, 0xff, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    unsigned char valid_dksh[64];
    unsigned char invalid_dksh[64];
    uint64_t hash;
    void *loaded = NULL;
    size_t loaded_size = 0;
    FILE *file;

    assert( mkdtemp( root ) );
    deko3d_backend_set_game_name( "sdmc:/games/Kung Fu Panda/game.exe" );
    assert( deko3d_backend_init( root ) );
    assert( deko3d_backend_status()->initialized == 1 );
    assert( strstr( deko3d_backend_status()->cache_file, "Kung_Fu_Panda_game.bin" ) != NULL );
    assert( !deko3d_backend_payload_ready( root, 0x014c ) );
    assert( !deko3d_backend_payload_ready( root, 0x8664 ) );

    hash = deko3d_shader_hash( fake_bytecode, sizeof(fake_bytecode) );
    assert( hash != 0 );
    assert( hash == deko3d_shader_hash( fake_bytecode, sizeof(fake_bytecode) ) );
    assert( !deko3d_shader_cache_lookup( root, hash, &loaded, &loaded_size ) );
    assert( deko3d_backend_status()->cache_misses == 1 );

    memset( invalid_dksh, 0xAA, sizeof(invalid_dksh) );
    assert( !deko3d_dksh_valid( invalid_dksh, sizeof(invalid_dksh) ) );
    assert( !deko3d_shader_cache_store( root, hash, invalid_dksh, sizeof(invalid_dksh) ) );

    memset( valid_dksh, 0x55, sizeof(valid_dksh) );
    valid_dksh[0] = 'D';
    valid_dksh[1] = 'K';
    valid_dksh[2] = 'S';
    valid_dksh[3] = 'H';
    assert( deko3d_dksh_valid( valid_dksh, sizeof(valid_dksh) ) );
    assert( deko3d_shader_cache_store( root, hash, valid_dksh, sizeof(valid_dksh) ) );
    assert( deko3d_shader_cache_store( root, hash ^ 1ULL, valid_dksh, sizeof(valid_dksh) ) );

    assert( deko3d_shader_cache_lookup( root, hash, &loaded, &loaded_size ) );
    assert( loaded && loaded_size == sizeof(valid_dksh) );
    assert( !memcmp( loaded, valid_dksh, sizeof(valid_dksh) ) );
    assert( deko3d_backend_status()->cache_hits == 1 );
    free( loaded );

    /* Verify single .bin file persists across shutdown + re-init */
    deko3d_backend_shutdown();
    assert( deko3d_backend_status()->initialized == 0 );
    assert( deko3d_backend_init( root ) );
    loaded = NULL; loaded_size = 0;
    assert( deko3d_shader_cache_lookup( root, hash ^ 1ULL, &loaded, &loaded_size ) );
    assert( loaded && loaded_size == sizeof(valid_dksh) );
    assert( !memcmp( loaded, valid_dksh, sizeof(valid_dksh) ) );
    free( loaded );

    snprintf( path, sizeof(path), "%s/drive_c", root );
    assert( !mkdir( path, 0777 ) );
    snprintf( path, sizeof(path), "%s/drive_c/deko3d", root );
    assert( !mkdir( path, 0777 ) );
    snprintf( path, sizeof(path), "%s/drive_c/deko3d/d3d9.dll", root );
    assert( (file = fopen( path, "wb" )) );
    assert( fwrite( "MZ", 1, 2, file ) == 2 );
    assert( !fclose( file ) );
    assert( deko3d_backend_payload_ready( root, 0x014c ) );
    assert( !deko3d_backend_payload_ready( root, 0x8664 ) );

    deko3d_backend_shutdown();
    assert( deko3d_backend_status()->initialized == 0 );
    puts( "deko3d_backend: single .bin shader cache and lifecycle tests passed" );
    return 0;
}
