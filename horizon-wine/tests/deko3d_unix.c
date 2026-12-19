#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define WINE_UNIX_LIB
#include "../source/deko3d_unix.c"

static int mock_uam_calls;

int deko3d_uam_compile_glsl_to_dksh( int is_pixel, const char *glsl_source, const char *dksh_path )
{
    unsigned char fake_dksh[64];
    FILE *f;

    (void)is_pixel;
    if (!strstr( glsl_source, "#version 460" )) return 0;
    memset( fake_dksh, 0x7A, sizeof(fake_dksh) );
    memcpy( fake_dksh, "DKSH", 4 );
    if (!(f = fopen( dksh_path, "wb" ))) return 0;
    fwrite( fake_dksh, 1, sizeof(fake_dksh), f );
    fclose( f );
    mock_uam_calls++;
    return 1;
}

int main( void )
{
    char root[] = "/tmp/deko3d-unix-test-XXXXXX";
    struct nx_deko3d_caps_params caps = {0};
    struct nx_deko3d_create_device_params create_dev = { 1280, 720, 21, 1, 1, 0 };
    struct nx_deko3d_clear_params clear_p = { 0, 1, 0xFF102030u, 1.0f, 0 };
    struct nx_deko3d_viewport_params vp_p = { 0, 0, 0, 1280, 720, 0.0f, 1.0f };
    struct nx_deko3d_present_params present_p = { 0, 0 };
    struct nx_deko3d_render_state_params rs_p = { 0, 7, 1 };
    struct nx_deko3d_create_buffer_params vb_c = { 0, NX_DEKO3D_BUFFER_VERTEX, 128, 0, 0, 0 };
    struct nx_deko3d_update_buffer_params vb_u = {0};
    struct nx_deko3d_create_buffer_params ib_c = { 0, NX_DEKO3D_BUFFER_INDEX, 64, 0, 101, 0 };
    struct nx_deko3d_create_texture_params tex_c = { 0, 64, 64, 1, 21, 0, 0 };
    struct nx_deko3d_update_texture_params tex_u = {0};
    struct nx_deko3d_bind_stream_params bs_p = {0};
    struct nx_deko3d_bind_indices_params bi_p = {0};
    struct nx_deko3d_bind_texture_params bt_p = {0};
    struct nx_deko3d_shader_constants_params sc_p = {0};
    struct nx_deko3d_draw_params draw_p = { 0, 4, 0, 2, 0, 0 };
    struct nx_deko3d_draw_indexed_params dip_p = { 0, 4, 0, 0, 4, 0, 2, 0, 0 };
    struct nx_deko3d_create_shader_params sh_p = {0};
    struct nx_deko3d_destroy_shader_params dsh_p = {0};
    struct nx_deko3d_destroy_device_params ddev_p = {0};
    float verts[12] = { 0.0f, 0.5f, 0.0f, 1.0f };
    float consts[4] = { 1.0f, 0.5f, 0.25f, 1.0f };
    unsigned char pixels[64 * 64 * 4];
    const uint32_t ps_bc[] = { 0xFFFF0300u, (2u << 24) | 1u, 0x800F0000u, 0x80E40000u, 0x0000FFFFu };

    assert( mkdtemp( root ) );
    assert( deko3d_backend_init( root ) );
    assert( deko3d_runtime_compiler_available() == 1 );
    assert( wine_nx_deko3d_unix_count == nx_deko3d_funcs_count );
    assert( wine_nx_deko3d_wow64_unix_count == nx_deko3d_funcs_count );

    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_query_caps]( &caps ) == STATUS_SUCCESS );
    assert( caps.abi_version == NX_DEKO3D_ABI_VERSION && caps.vram_mib == 1024 );

    assert( wine_nx_deko3d_wow64_unix_funcs[nx_deko3d_create_device]( &create_dev ) == STATUS_SUCCESS );
    assert( create_dev.device_id == 1 && deko3d_backend_status()->swapchain_ready == 1 );

    vb_c.device_id = create_dev.device_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_create_buffer]( &vb_c ) == STATUS_SUCCESS && vb_c.buffer_id == 1 );
    vb_u.device_id = create_dev.device_id;
    vb_u.buffer_id = vb_c.buffer_id;
    vb_u.size = sizeof(verts);
    vb_u.data_ptr = (uint64_t)(uintptr_t)verts;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_update_buffer]( &vb_u ) == STATUS_SUCCESS );

    ib_c.device_id = create_dev.device_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_create_buffer]( &ib_c ) == STATUS_SUCCESS && ib_c.buffer_id == 2 );

    tex_c.device_id = create_dev.device_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_create_texture]( &tex_c ) == STATUS_SUCCESS && tex_c.texture_id == 1 );
    memset( pixels, 0xFF, sizeof(pixels) );
    tex_u.device_id = create_dev.device_id;
    tex_u.texture_id = tex_c.texture_id;
    tex_u.pitch = 64 * 4;
    tex_u.size = sizeof(pixels);
    tex_u.data_ptr = (uint64_t)(uintptr_t)pixels;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_update_texture]( &tex_u ) == STATUS_SUCCESS );

    bs_p.device_id = create_dev.device_id; bs_p.stream = 0; bs_p.buffer_id = vb_c.buffer_id; bs_p.stride = 16;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_set_stream_source]( &bs_p ) == STATUS_SUCCESS );
    bi_p.device_id = create_dev.device_id; bi_p.buffer_id = ib_c.buffer_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_set_indices]( &bi_p ) == STATUS_SUCCESS );
    bt_p.device_id = create_dev.device_id; bt_p.stage = 0; bt_p.texture_id = tex_c.texture_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_set_texture]( &bt_p ) == STATUS_SUCCESS );

    sc_p.device_id = create_dev.device_id; sc_p.stage = NX_DEKO3D_STAGE_PIXEL; sc_p.vec4_count = 1;
    sc_p.data_ptr = (uint64_t)(uintptr_t)consts;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_set_shader_constants]( &sc_p ) == STATUS_SUCCESS );

    /* First run: cache miss -> auto-translate D3D9 -> GLSL -> compile .dksh -> save to cache -> load GPU */
    sh_p.device_id = create_dev.device_id;
    sh_p.stage = NX_DEKO3D_STAGE_PIXEL;
    sh_p.bytecode_ptr = (uint64_t)(uintptr_t)ps_bc;
    sh_p.bytecode_size = sizeof(ps_bc);
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_create_shader]( &sh_p ) == STATUS_SUCCESS );
    assert( sh_p.shader_id == 1 && sh_p.cache_hit == 0 && sh_p.glsl_translated == 1 && sh_p.dksh_compiled == 1 );
    assert( mock_uam_calls == 1 );

    /* Second run: instant cache hit without invoking compiler again */
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_create_shader]( &sh_p ) == STATUS_SUCCESS );
    assert( sh_p.shader_id == 2 && sh_p.cache_hit == 1 && sh_p.dksh_compiled == 0 );
    assert( mock_uam_calls == 1 );

    vp_p.device_id = create_dev.device_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_set_viewport]( &vp_p ) == STATUS_SUCCESS );
    clear_p.device_id = create_dev.device_id;
    assert( wine_nx_deko3d_wow64_unix_funcs[nx_deko3d_clear]( &clear_p ) == STATUS_SUCCESS );
    rs_p.device_id = create_dev.device_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_set_render_state]( &rs_p ) == STATUS_SUCCESS );
    draw_p.device_id = create_dev.device_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_draw_primitive]( &draw_p ) == STATUS_SUCCESS );
    dip_p.device_id = create_dev.device_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_draw_indexed_primitive]( &dip_p ) == STATUS_SUCCESS );

    present_p.device_id = create_dev.device_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_present]( &present_p ) == STATUS_SUCCESS && present_p.frame_index == 1 );

    dsh_p.device_id = create_dev.device_id; dsh_p.shader_id = 1;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_destroy_shader]( &dsh_p ) == STATUS_SUCCESS );
    ddev_p.device_id = create_dev.device_id;
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_destroy_device]( &ddev_p ) == STATUS_SUCCESS );
    assert( wine_nx_deko3d_unix_funcs[nx_deko3d_present]( &present_p ) == STATUS_INVALID_HANDLE );

    deko3d_backend_shutdown();
    puts( "deko3d_unix: ABI v2 buffers, textures, constants, GLSL shader translator, and indexed draws passed" );
    return 0;
}
