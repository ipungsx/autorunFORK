#include "compiler_iface.h"

extern "C" int deko3d_uam_compile_glsl_to_dksh( int is_pixel, const char *glsl_source, const char *dksh_path )
{
    if (!glsl_source || !glsl_source[0] || !dksh_path || !dksh_path[0]) return 0;
    DekoCompiler compiler( is_pixel ? pipeline_stage_fragment : pipeline_stage_vertex, 3 );
    if (!compiler.CompileGlsl( glsl_source )) return 0;
    compiler.OutputDksh( dksh_path );
    return 1;
}
