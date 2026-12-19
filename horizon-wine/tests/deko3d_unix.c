#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define WINE_UNIX_LIB
#include "../source/deko3d_unix.c"

int main( void )
{
    char root[] = "/tmp/deko3d-unix-test-XXXXXX";
    struct nx_deko3d_caps_params caps = {0};
    struct nx_deko3d_create_device_params create_dev = { 1280, 720, 21, 1, 1, 0 };
    struct nx_deko3d_clear_params clear_p = { 0, 1, 0xFF102030u, 1.0f, 0 };
    struct nx_deko3d_present_params present_p = { 0, 0 };
    struct nx_deko3d_render_state_params rs_p = { 0, 7, 1 };
    struct nx_deko3d_draw_params draw_p = { 0, 4, 0, 2, 0, 0 };
    struct nx_deko3d_create_shader_params sh_p = {0};
    struct nx_deko3d_destroy_shader_params dsh_p = {0};
    struct nx_deko3d_destroy_device_params ddev_p = {0};
    unsigned char bytecode[16] = { 0x00, 0x03, 0xFF, 0xFE, 9, 8, 7, 6, 5, 4, 3, 2, 0xFF, 0xFF, 0, 0 };
    unsigned char dksh[64];

    assert( mkdtemp( root ) );
    assert( deko3d_backend_init( root ) );
    assert( wine_nx_deko3d_unix_count == nx_deko3d_funcs_count );
    assert( wine_nx_deko3d_wow64_unix_count == nx_deko3d_funcs_count );

    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_query_caps]( &caps ) == STATUS_SUCCESS );
    assert( caps.abi_version == NX_DEKO3D_ABI_VERSION && caps.vram_mib == 1024 );
    assert( strstr( caps.adapter_name, "Deko3D" ) != NULL );

    assert( wine_nx_deko3d_wow64_unix_funcs[nx_deko3d_create_device]( &create_dev ) == STATUS_SUCCESS );
    assert( create_dev.device_id == 1 );

    clear_p.device_id = create_dev.device_id;
    assert( wine_nx_deko3d_wow64_unix_funcs[nx_deko3d_clear]( &clear_p ) == STATUS_SUCCESS );

    memset( dksh, 0x42, sizeof(dksh) );
    memcpy( dksh, "DKSH", 4 );
    sh_p.device_id = create_dev.device_id;
    sh_p.stage = NX_DEKO3D_STAGE_PIXEL;
    sh_p.bytecode_ptr = (uint64_t)(uintptr_t)bytecode;
    sh_p.bytecode_size = sizeof(bytecode);
    sh_p.dksh_ptr = (uint64_t)(uintptr_t)dksh;
    sh_p.dksh_size = sizeof(dksh);
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_create_shader]( &sh_p ) == STATUS_SUCCESS );
    assert( sh_p.shader_id == 1 && sh_p.shader_hash != 0 && sh_p.cache_hit == 0 );

    /* Second creation with same bytecode must hit the on-disk .dksh cache without needing dksh_ptr. */
    sh_p.dksh_ptr = 0;
    sh_p.dksh_size = 0;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_create_shader]( &sh_p ) == STATUS_SUCCESS );
    assert( sh_p.shader_id == 2 && sh_p.cache_hit == 1 );

    rs_p.device_id = create_dev.device_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_set_render_state]( &rs_p ) == STATUS_SUCCESS );

    draw_p.device_id = create_dev.device_id;
    draw_p.pixel_shader_id = sh_p.shader_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_draw_primitive]( &draw_p ) == STATUS_SUCCESS );

    present_p.device_id = create_dev.device_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_present]( &present_p ) == STATUS_SUCCESS );
    assert( present_p.frame_index == 1 );

    dsh_p.device_id = create_dev.device_id;
    dsh_p.shader_id = 1;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_destroy_shader]( &dsh_p ) == STATUS_SUCCESS );

    ddev_p.device_id = create_dev.device_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_destroy_device]( &ddev_p ) == STATUS_SUCCESS );
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_present]( &present_p ) == STATUS_INVALID_HANDLE );

    deko3d_backend_shutdown();
    puts( "deko3d_unix: unixlib dispatch, shader cache, and device lifecycle passed" );
    return 0;
}
