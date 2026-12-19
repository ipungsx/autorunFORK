#ifndef WINE_NX_DEKO3D_SHADER_H
#define WINE_NX_DEKO3D_SHADER_H

#include <stddef.h>
#include <stdint.h>

struct deko3d_shader_info
{
    int is_pixel;
    unsigned int major_version;
    unsigned int minor_version;
    unsigned int instruction_count;
    unsigned int sampler_mask;
    unsigned int temp_mask;
};

/* Decodes D3D9 SM 1.x/2.0/3.0 shader bytecode into GLSL 460 source suitable for
 * offline or runtime compilation into Maxwell .dksh binaries. Returns 1 on success. */
int deko3d_translate_d3d9_to_glsl( const uint32_t *tokens, size_t word_count,
                                   char *glsl_out, size_t glsl_size,
                                   struct deko3d_shader_info *info_out );

int deko3d_runtime_compiler_available( void );
int deko3d_compile_glsl_to_dksh( int is_pixel, const char *glsl_source, const char *dksh_path );

#endif
