#define COBJMACROS
#define CINTERFACE
#include <windows.h>
#include <initguid.h>
#include <d3d9.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../source/deko3d_unixlib.h"

#define WINE_MEMORY_UNIX_FUNCS 1000

typedef LONG (WINAPI *pfn_NtQueryVirtualMemory)( HANDLE, const void *, int, void *, SIZE_T, SIZE_T * );
typedef LONG (WINAPI *pfn_wine_unix_call_dispatcher)( uint64_t, unsigned int, void * );

static uint64_t g_unix_handle;
static pfn_wine_unix_call_dispatcher g_unix_dispatch;

static int deko3d_unix_init( HMODULE self )
{
    HMODULE ntdll;
    FARPROC proc;
    pfn_NtQueryVirtualMemory query_vm;
    pfn_wine_unix_call_dispatcher *disp_ptr;

    if (g_unix_handle && g_unix_dispatch) return 1;
    ntdll = GetModuleHandleA( "ntdll.dll" );
    if (!ntdll) return 0;
    proc = GetProcAddress( ntdll, "NtQueryVirtualMemory" );
    query_vm = (pfn_NtQueryVirtualMemory)(void *)proc;
    disp_ptr = (pfn_wine_unix_call_dispatcher *)(void *)GetProcAddress( ntdll, "__wine_unix_call_dispatcher" );
    if (!query_vm || !disp_ptr || !*disp_ptr) return 0;
    if (query_vm( GetCurrentProcess(), self, WINE_MEMORY_UNIX_FUNCS,
                  &g_unix_handle, sizeof(g_unix_handle), NULL ) != 0 || !g_unix_handle)
        return 0;
    g_unix_dispatch = *disp_ptr;
    return 1;
}

static LONG deko3d_call( unsigned int code, void *args )
{
    if (!g_unix_handle || !g_unix_dispatch) return -1;
    return g_unix_dispatch( g_unix_handle, code, args );
}

struct d3d9_deko_shader
{
    const void *lpVtbl;
    LONG refcount;
    uint32_t device_id;
    uint32_t shader_id;
    uint32_t stage;
};

struct d3d9_deko_buffer
{
    const void *lpVtbl;
    LONG refcount;
    uint32_t device_id;
    uint32_t buffer_id;
    uint32_t kind;
    uint32_t size;
    uint32_t lock_offset;
    uint32_t lock_size;
    unsigned char *staging;
};

struct d3d9_deko_surface
{
    IDirect3DSurface9Vtbl *lpVtbl;
    LONG refcount;
    D3DSURFACE_DESC desc;
    uint32_t pitch;
    uint32_t texture_id;
    unsigned char *staging;
};

struct d3d9_deko_vdecl
{
    IDirect3DVertexDeclaration9Vtbl *lpVtbl;
    LONG refcount;
    D3DVERTEXELEMENT9 *elements;
    UINT count;
};

struct d3d9_deko_query
{
    IDirect3DQuery9Vtbl *lpVtbl;
    LONG refcount;
    D3DQUERYTYPE type;
};

struct d3d9_deko_texture
{
    IDirect3DTexture9Vtbl *lpVtbl;
    LONG refcount;
    uint32_t device_id;
    uint32_t texture_id;
    uint32_t width;
    uint32_t height;
    uint32_t levels;
    uint32_t format;
    uint32_t pitch;
    uint32_t locked_level;
    unsigned char *staging;
    size_t staging_size;
};

#define DEKO_MAX_STAGES 16
#define DEKO_MAX_STREAMS 16

struct d3d9_deko_stream
{
    IDirect3DVertexBuffer9 *vb;
    UINT offset;
    UINT stride;
};

struct d3d9_deko_device
{
    IDirect3DDevice9Vtbl *lpVtbl;
    LONG refcount;
    IDirect3D9 *parent;
    HWND focus_wnd;
    DWORD behavior_flags;
    uint32_t device_id;
    uint32_t width;
    uint32_t height;
    D3DVIEWPORT9 viewport;
    D3DPRESENT_PARAMETERS pp;
    struct d3d9_deko_surface *backbuffer;
    struct d3d9_deko_surface *rt[4];
    struct d3d9_deko_surface *depth_stencil;
    struct d3d9_deko_vdecl *vdecl;
    struct d3d9_deko_shader *vs;
    struct d3d9_deko_shader *ps;
    IDirect3DIndexBuffer9 *indices;
    IDirect3DBaseTexture9 *textures[DEKO_MAX_STAGES];
    struct d3d9_deko_stream streams[DEKO_MAX_STREAMS];
    DWORD fvf;
    DWORD render_states[256];
    DWORD sampler_states[DEKO_MAX_STAGES][16];
    DWORD tss[DEKO_MAX_STAGES][33];
    D3DMATRIX transforms[512];
    D3DMATERIAL9 material;
    RECT scissor;
    BOOL in_state_block;
    uint32_t up_vb_id;
    uint32_t up_vb_size;
    uint32_t up_ib_id;
    uint32_t up_ib_size;
};

struct d3d9_deko_obj
{
    IDirect3D9Vtbl *lpVtbl;
    LONG refcount;
    struct nx_deko3d_caps_params caps;
};

/* Simple ref-counted object used for swap chains, state blocks and other
 * interfaces whose methods only need correct prototypes, not real work. */
struct d3d9_deko_simple
{
    const void *lpVtbl;
    LONG refcount;
    struct d3d9_deko_device *device;
    UINT width;
    UINT height;
    UINT depth;
    UINT levels;
    D3DFORMAT format;
    unsigned char *staging;
    size_t staging_size;
};

#include "d3d9_stubs.h"

static void d3d9_format_layout( D3DFORMAT fmt, UINT w, UINT h, UINT *pitch_out, size_t *size_out )
{
    UINT pitch;
    size_t size;

    if (!w) w = 1;
    if (!h) h = 1;
    switch ((DWORD)fmt)
    {
    case MAKEFOURCC( 'D', 'X', 'T', '1' ):
    case MAKEFOURCC( 'A', 'T', 'I', '1' ):
        pitch = ((w + 3u) / 4u) * 8u;
        size = (size_t)pitch * (size_t)((h + 3u) / 4u);
        break;
    case MAKEFOURCC( 'D', 'X', 'T', '2' ):
    case MAKEFOURCC( 'D', 'X', 'T', '3' ):
    case MAKEFOURCC( 'D', 'X', 'T', '4' ):
    case MAKEFOURCC( 'D', 'X', 'T', '5' ):
    case MAKEFOURCC( 'A', 'T', 'I', '2' ):
        pitch = ((w + 3u) / 4u) * 16u;
        size = (size_t)pitch * (size_t)((h + 3u) / 4u);
        break;
    case D3DFMT_A32B32G32R32F:
        pitch = w * 16u;
        size = (size_t)pitch * (size_t)h;
        break;
    case D3DFMT_A16B16G16R16:
    case D3DFMT_Q16W16V16U16:
    case D3DFMT_A16B16G16R16F:
    case D3DFMT_G32R32F:
        pitch = w * 8u;
        size = (size_t)pitch * (size_t)h;
        break;
    case D3DFMT_R5G6B5:
    case D3DFMT_X1R5G5B5:
    case D3DFMT_A1R5G5B5:
    case D3DFMT_A4R4G4B4:
    case D3DFMT_A8L8:
    case D3DFMT_D16:
    case D3DFMT_L16:
    case D3DFMT_R16F:
        pitch = w * 2u;
        size = (size_t)pitch * (size_t)h;
        break;
    case D3DFMT_A8:
    case D3DFMT_L8:
    case D3DFMT_P8:
        pitch = w;
        size = (size_t)pitch * (size_t)h;
        break;
    default:
        pitch = w * 4u;
        size = (size_t)pitch * (size_t)h;
        break;
    }
    if (pitch < 4u) pitch = 4u;
    if (size < 64u) size = 64u;
    if (pitch_out) *pitch_out = pitch;
    if (size_out) *size_out = size;
}

/* --- Surface COM object (IDirect3DSurface9) --- */

static HRESULT WINAPI deko_surf_QueryInterface( IDirect3DSurface9 *iface, REFIID riid, void **out )
{
    struct d3d9_deko_surface *s = (struct d3d9_deko_surface *)iface;
    if (!out) return E_POINTER;
    if (IsEqualGUID( riid, &IID_IUnknown ) || IsEqualGUID( riid, &IID_IDirect3DResource9 ) ||
        IsEqualGUID( riid, &IID_IDirect3DSurface9 ))
    {
        InterlockedIncrement( &s->refcount );
        *out = s;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI deko_surf_AddRef( IDirect3DSurface9 *iface )
{
    struct d3d9_deko_surface *s = (struct d3d9_deko_surface *)iface;
    return (ULONG)InterlockedIncrement( &s->refcount );
}

static ULONG WINAPI deko_surf_Release( IDirect3DSurface9 *iface )
{
    struct d3d9_deko_surface *s = (struct d3d9_deko_surface *)iface;
    LONG ref = InterlockedDecrement( &s->refcount );
    if (!ref)
    {
        free( s->staging );
        free( s );
    }
    return (ULONG)ref;
}

static HRESULT WINAPI deko_surf_GetDesc( IDirect3DSurface9 *iface, D3DSURFACE_DESC *desc )
{
    struct d3d9_deko_surface *s = (struct d3d9_deko_surface *)iface;
    if (!desc) return D3DERR_INVALIDCALL;
    *desc = s->desc;
    return D3D_OK;
}

static HRESULT WINAPI deko_surf_LockRect( IDirect3DSurface9 *iface, D3DLOCKED_RECT *locked,
                                          const RECT *rect, DWORD flags )
{
    struct d3d9_deko_surface *s = (struct d3d9_deko_surface *)iface;
    UINT pitch = 0;
    size_t bytes = 0;
    (void)rect; (void)flags;
    if (!locked) return D3DERR_INVALIDCALL;
    d3d9_format_layout( s->desc.Format, s->desc.Width, s->desc.Height, &pitch, &bytes );
    if (!s->staging)
    {
        s->staging = calloc( 1, bytes );
        if (!s->staging) return E_OUTOFMEMORY;
    }
    s->pitch = pitch;
    locked->Pitch = (INT)pitch;
    locked->pBits = s->staging;
    return D3D_OK;
}

static HRESULT WINAPI deko_surf_UnlockRect( IDirect3DSurface9 *iface ) { (void)iface; return D3D_OK; }

static IDirect3DSurface9Vtbl g_surf_vtbl;

static void init_surface_vtbl( void )
{
    gstub_fill_IDirect3DSurface9( &g_surf_vtbl );
    g_surf_vtbl.QueryInterface = deko_surf_QueryInterface;
    g_surf_vtbl.AddRef = deko_surf_AddRef;
    g_surf_vtbl.Release = deko_surf_Release;
    g_surf_vtbl.GetDesc = deko_surf_GetDesc;
    g_surf_vtbl.LockRect = deko_surf_LockRect;
    g_surf_vtbl.UnlockRect = deko_surf_UnlockRect;
}

static struct d3d9_deko_surface *create_surface_obj( UINT w, UINT h, D3DFORMAT fmt, DWORD usage, D3DPOOL pool )
{
    struct d3d9_deko_surface *s = calloc( 1, sizeof(*s) );
    UINT pitch = 0;
    if (!s) return NULL;
    s->lpVtbl = &g_surf_vtbl;
    s->refcount = 1;
    s->desc.Format = fmt ? fmt : D3DFMT_A8R8G8B8;
    s->desc.Type = D3DRTYPE_SURFACE;
    s->desc.Usage = usage;
    s->desc.Pool = pool;
    s->desc.MultiSampleType = D3DMULTISAMPLE_NONE;
    s->desc.Width = w ? w : 1;
    s->desc.Height = h ? h : 1;
    d3d9_format_layout( s->desc.Format, s->desc.Width, s->desc.Height, &pitch, NULL );
    s->pitch = pitch;
    return s;
}

/* --- Vertex Declaration COM object --- */

static HRESULT WINAPI deko_vdecl_QueryInterface( IDirect3DVertexDeclaration9 *iface, REFIID riid, void **out )
{
    struct d3d9_deko_vdecl *v = (struct d3d9_deko_vdecl *)iface;
    if (!out) return E_POINTER;
    if (IsEqualGUID( riid, &IID_IUnknown ) || IsEqualGUID( riid, &IID_IDirect3DVertexDeclaration9 ))
    {
        InterlockedIncrement( &v->refcount );
        *out = v;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI deko_vdecl_AddRef( IDirect3DVertexDeclaration9 *iface )
{
    struct d3d9_deko_vdecl *v = (struct d3d9_deko_vdecl *)iface;
    return (ULONG)InterlockedIncrement( &v->refcount );
}

static ULONG WINAPI deko_vdecl_Release( IDirect3DVertexDeclaration9 *iface )
{
    struct d3d9_deko_vdecl *v = (struct d3d9_deko_vdecl *)iface;
    LONG ref = InterlockedDecrement( &v->refcount );
    if (!ref)
    {
        free( v->elements );
        free( v );
    }
    return (ULONG)ref;
}

static HRESULT WINAPI deko_vdecl_GetDeclaration( IDirect3DVertexDeclaration9 *iface,
                                                 D3DVERTEXELEMENT9 *elems, UINT *num )
{
    struct d3d9_deko_vdecl *v = (struct d3d9_deko_vdecl *)iface;
    if (!num) return D3DERR_INVALIDCALL;
    *num = v->count;
    if (elems && v->elements && v->count)
        memcpy( elems, v->elements, v->count * sizeof(*elems) );
    return D3D_OK;
}

static IDirect3DVertexDeclaration9Vtbl g_vdecl_vtbl;

static void init_vdecl_vtbl( void )
{
    gstub_fill_IDirect3DVertexDeclaration9( &g_vdecl_vtbl );
    g_vdecl_vtbl.QueryInterface = deko_vdecl_QueryInterface;
    g_vdecl_vtbl.AddRef = deko_vdecl_AddRef;
    g_vdecl_vtbl.Release = deko_vdecl_Release;
    g_vdecl_vtbl.GetDeclaration = deko_vdecl_GetDeclaration;
}

/* --- Query COM object --- */

static HRESULT WINAPI deko_query_QueryInterface( IDirect3DQuery9 *iface, REFIID riid, void **out )
{
    struct d3d9_deko_query *q = (struct d3d9_deko_query *)iface;
    if (!out) return E_POINTER;
    if (IsEqualGUID( riid, &IID_IUnknown ) || IsEqualGUID( riid, &IID_IDirect3DQuery9 ))
    {
        InterlockedIncrement( &q->refcount );
        *out = q;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI deko_query_AddRef( IDirect3DQuery9 *iface )
{
    struct d3d9_deko_query *q = (struct d3d9_deko_query *)iface;
    return (ULONG)InterlockedIncrement( &q->refcount );
}

static ULONG WINAPI deko_query_Release( IDirect3DQuery9 *iface )
{
    struct d3d9_deko_query *q = (struct d3d9_deko_query *)iface;
    LONG ref = InterlockedDecrement( &q->refcount );
    if (!ref) free( q );
    return (ULONG)ref;
}

static D3DQUERYTYPE WINAPI deko_query_GetType( IDirect3DQuery9 *iface )
{
    return ((struct d3d9_deko_query *)iface)->type;
}

static DWORD WINAPI deko_query_GetDataSize( IDirect3DQuery9 *iface )
{
    (void)iface;
    return sizeof(DWORD);
}

static HRESULT WINAPI deko_query_Issue( IDirect3DQuery9 *iface, DWORD flags )
{
    (void)iface; (void)flags;
    return D3D_OK;
}

static HRESULT WINAPI deko_query_GetData( IDirect3DQuery9 *iface, void *data, DWORD size, DWORD flags )
{
    struct d3d9_deko_query *q = (struct d3d9_deko_query *)iface;
    (void)flags;
    if (data && size)
    {
        memset( data, 0, size );
        if (q->type == D3DQUERYTYPE_EVENT && size >= sizeof(BOOL)) *(BOOL *)data = TRUE;
        else if (q->type == D3DQUERYTYPE_OCCLUSION && size >= sizeof(DWORD)) *(DWORD *)data = 1;
    }
    return S_OK;
}

static IDirect3DQuery9Vtbl g_query_vtbl;

static void init_query_vtbl( void )
{
    gstub_fill_IDirect3DQuery9( &g_query_vtbl );
    g_query_vtbl.QueryInterface = deko_query_QueryInterface;
    g_query_vtbl.AddRef = deko_query_AddRef;
    g_query_vtbl.Release = deko_query_Release;
    g_query_vtbl.GetType = deko_query_GetType;
    g_query_vtbl.GetDataSize = deko_query_GetDataSize;
    g_query_vtbl.Issue = deko_query_Issue;
    g_query_vtbl.GetData = deko_query_GetData;
}

/* --- Vertex / Pixel Shader COM objects --- */

static HRESULT WINAPI deko_shader_QueryInterface( void *iface, REFIID riid, void **out )
{
    struct d3d9_deko_shader *s = iface;
    if (!out) return E_POINTER;
    if (IsEqualGUID( riid, &IID_IUnknown ) ||
        (s->stage == NX_DEKO3D_STAGE_VERTEX && IsEqualGUID( riid, &IID_IDirect3DVertexShader9 )) ||
        (s->stage == NX_DEKO3D_STAGE_PIXEL && IsEqualGUID( riid, &IID_IDirect3DPixelShader9 )))
    {
        InterlockedIncrement( &s->refcount );
        *out = s;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI deko_shader_AddRef( void *iface )
{
    struct d3d9_deko_shader *s = iface;
    return (ULONG)InterlockedIncrement( &s->refcount );
}

static ULONG WINAPI deko_shader_Release( void *iface )
{
    struct d3d9_deko_shader *s = iface;
    LONG ref = InterlockedDecrement( &s->refcount );
    if (!ref)
    {
        struct nx_deko3d_destroy_shader_params params = { s->device_id, s->shader_id };
        deko3d_call( nx_deko3d_destroy_shader, &params );
        free( s );
    }
    return (ULONG)ref;
}

static HRESULT WINAPI deko_shader_GetDevice( void *iface, IDirect3DDevice9 **dev )
{
    (void)iface;
    if (!dev) return D3DERR_INVALIDCALL;
    *dev = NULL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI deko_shader_GetFunction( void *iface, void *data, UINT *size )
{
    (void)iface; (void)data;
    if (size) *size = 0;
    return D3D_OK;
}

static const void *deko_shader_vtbl[5] =
{
    (const void *)deko_shader_QueryInterface,
    (const void *)deko_shader_AddRef,
    (const void *)deko_shader_Release,
    (const void *)deko_shader_GetDevice,
    (const void *)deko_shader_GetFunction,
};

/* --- Vertex / Index Buffer COM objects --- */

static HRESULT WINAPI deko_buf_QueryInterface( void *iface, REFIID riid, void **out )
{
    struct d3d9_deko_buffer *b = iface;
    if (!out) return E_POINTER;
    if (IsEqualGUID( riid, &IID_IUnknown ) || IsEqualGUID( riid, &IID_IDirect3DResource9 ) ||
        (b->kind == NX_DEKO3D_BUFFER_VERTEX && IsEqualGUID( riid, &IID_IDirect3DVertexBuffer9 )) ||
        (b->kind == NX_DEKO3D_BUFFER_INDEX && IsEqualGUID( riid, &IID_IDirect3DIndexBuffer9 )))
    {
        InterlockedIncrement( &b->refcount );
        *out = b;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI deko_buf_AddRef( void *iface )
{
    struct d3d9_deko_buffer *b = iface;
    return (ULONG)InterlockedIncrement( &b->refcount );
}

static ULONG WINAPI deko_buf_Release( void *iface )
{
    struct d3d9_deko_buffer *b = iface;
    LONG ref = InterlockedDecrement( &b->refcount );
    if (!ref)
    {
        struct nx_deko3d_destroy_buffer_params params = { b->device_id, b->buffer_id };
        deko3d_call( nx_deko3d_destroy_buffer, &params );
        free( b->staging );
        free( b );
    }
    return (ULONG)ref;
}

static HRESULT WINAPI deko_buf_Lock( void *iface, UINT offset, UINT size, void **data, DWORD flags )
{
    struct d3d9_deko_buffer *b = iface;
    (void)flags;
    if (!data || offset > b->size) return D3DERR_INVALIDCALL;
    if (!size || offset + size > b->size) size = b->size - offset;
    b->lock_offset = offset;
    b->lock_size = size;
    *data = b->staging + offset;
    return D3D_OK;
}

static HRESULT WINAPI deko_buf_Unlock( void *iface )
{
    struct d3d9_deko_buffer *b = iface;
    struct nx_deko3d_update_buffer_params params = {
        b->device_id, b->buffer_id, b->lock_offset, b->lock_size,
        (uint64_t)(uintptr_t)(b->staging + b->lock_offset)
    };
    if (b->lock_size) deko3d_call( nx_deko3d_update_buffer, &params );
    b->lock_offset = b->lock_size = 0;
    return D3D_OK;
}

static IDirect3DVertexBuffer9Vtbl g_vb_vtbl;
static IDirect3DIndexBuffer9Vtbl g_ib_vtbl;

static void init_buffer_vtbls( void )
{
    gstub_fill_IDirect3DVertexBuffer9( &g_vb_vtbl );
    gstub_fill_IDirect3DIndexBuffer9( &g_ib_vtbl );

    g_vb_vtbl.QueryInterface = (void *)deko_buf_QueryInterface;
    g_vb_vtbl.AddRef = (void *)deko_buf_AddRef;
    g_vb_vtbl.Release = (void *)deko_buf_Release;
    g_vb_vtbl.Lock = (void *)deko_buf_Lock;
    g_vb_vtbl.Unlock = (void *)deko_buf_Unlock;

    g_ib_vtbl.QueryInterface = (void *)deko_buf_QueryInterface;
    g_ib_vtbl.AddRef = (void *)deko_buf_AddRef;
    g_ib_vtbl.Release = (void *)deko_buf_Release;
    g_ib_vtbl.Lock = (void *)deko_buf_Lock;
    g_ib_vtbl.Unlock = (void *)deko_buf_Unlock;
}

/* --- 2D Texture COM object --- */

static HRESULT WINAPI deko_tex_QueryInterface( IDirect3DTexture9 *iface, REFIID riid, void **out )
{
    struct d3d9_deko_texture *t = (struct d3d9_deko_texture *)iface;
    if (!out) return E_POINTER;
    if (IsEqualGUID( riid, &IID_IUnknown ) || IsEqualGUID( riid, &IID_IDirect3DResource9 ) ||
        IsEqualGUID( riid, &IID_IDirect3DBaseTexture9 ) || IsEqualGUID( riid, &IID_IDirect3DTexture9 ))
    {
        InterlockedIncrement( &t->refcount );
        *out = t;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI deko_tex_AddRef( IDirect3DTexture9 *iface )
{
    struct d3d9_deko_texture *t = (struct d3d9_deko_texture *)iface;
    return (ULONG)InterlockedIncrement( &t->refcount );
}

static ULONG WINAPI deko_tex_Release( IDirect3DTexture9 *iface )
{
    struct d3d9_deko_texture *t = (struct d3d9_deko_texture *)iface;
    LONG ref = InterlockedDecrement( &t->refcount );
    if (!ref)
    {
        struct nx_deko3d_destroy_texture_params params = { t->device_id, t->texture_id };
        deko3d_call( nx_deko3d_destroy_texture, &params );
        free( t->staging );
        free( t );
    }
    return (ULONG)ref;
}

static DWORD WINAPI deko_tex_GetLevelCount( IDirect3DTexture9 *iface )
{
    return ((struct d3d9_deko_texture *)iface)->levels;
}

static HRESULT WINAPI deko_tex_GetLevelDesc( IDirect3DTexture9 *iface, UINT level, D3DSURFACE_DESC *desc )
{
    struct d3d9_deko_texture *t = (struct d3d9_deko_texture *)iface;
    if (!desc) return D3DERR_INVALIDCALL;
    memset( desc, 0, sizeof(*desc) );
    desc->Format = (D3DFORMAT)t->format;
    desc->Type = D3DRTYPE_SURFACE;
    desc->Width = (t->width >> level) ? (t->width >> level) : 1;
    desc->Height = (t->height >> level) ? (t->height >> level) : 1;
    return D3D_OK;
}

static HRESULT WINAPI deko_tex_GetSurfaceLevel( IDirect3DTexture9 *iface, UINT level, IDirect3DSurface9 **out )
{
    struct d3d9_deko_texture *t = (struct d3d9_deko_texture *)iface;
    struct d3d9_deko_surface *surf;
    UINT w, h;
    if (!out) return D3DERR_INVALIDCALL;
    w = (t->width >> level) ? (t->width >> level) : 1;
    h = (t->height >> level) ? (t->height >> level) : 1;
    surf = create_surface_obj( w, h, (D3DFORMAT)t->format, 0, D3DPOOL_DEFAULT );
    if (!surf) return E_OUTOFMEMORY;
    if (level == 0) surf->texture_id = t->texture_id;
    *out = (IDirect3DSurface9 *)surf;
    return D3D_OK;
}

static HRESULT WINAPI deko_tex_LockRect( IDirect3DTexture9 *iface, UINT level, D3DLOCKED_RECT *locked,
                                         const RECT *rect, DWORD flags )
{
    struct d3d9_deko_texture *t = (struct d3d9_deko_texture *)iface;
    UINT mw, mh, pitch = 0;
    size_t bytes = 0;
    (void)rect; (void)flags;
    if (!locked) return D3DERR_INVALIDCALL;
    mw = (t->width >> level) ? (t->width >> level) : 1;
    mh = (t->height >> level) ? (t->height >> level) : 1;
    d3d9_format_layout( (D3DFORMAT)t->format, mw, mh, &pitch, &bytes );
    if (!t->staging || t->staging_size < bytes)
    {
        unsigned char *buf = calloc( 1, bytes );
        if (!buf) return E_OUTOFMEMORY;
        free( t->staging );
        t->staging = buf;
        t->staging_size = bytes;
    }
    t->locked_level = level;
    t->pitch = pitch;
    locked->Pitch = (INT)pitch;
    locked->pBits = t->staging;
    return D3D_OK;
}

static HRESULT WINAPI deko_tex_UnlockRect( IDirect3DTexture9 *iface, UINT level )
{
    struct d3d9_deko_texture *t = (struct d3d9_deko_texture *)iface;
    if (t->staging && t->staging_size)
    {
        struct nx_deko3d_update_texture_params params = {
            t->device_id, t->texture_id, level, t->pitch, (uint32_t)t->staging_size,
            (uint64_t)(uintptr_t)t->staging
        };
        deko3d_call( nx_deko3d_update_texture, &params );
    }
    return D3D_OK;
}

static IDirect3DTexture9Vtbl g_tex_vtbl;

static void init_texture_vtbl( void )
{
    gstub_fill_IDirect3DTexture9( &g_tex_vtbl );
    g_tex_vtbl.QueryInterface = deko_tex_QueryInterface;
    g_tex_vtbl.AddRef = deko_tex_AddRef;
    g_tex_vtbl.Release = deko_tex_Release;
    g_tex_vtbl.GetLevelCount = deko_tex_GetLevelCount;
    g_tex_vtbl.GetLevelDesc = deko_tex_GetLevelDesc;
    g_tex_vtbl.GetSurfaceLevel = deko_tex_GetSurfaceLevel;
    g_tex_vtbl.LockRect = deko_tex_LockRect;
    g_tex_vtbl.UnlockRect = deko_tex_UnlockRect;
}

static void fill_caps( D3DCAPS9 *caps )
{
    memset( caps, 0, sizeof(*caps) );
    caps->DeviceType = D3DDEVTYPE_HAL;
    caps->AdapterOrdinal = 0;
    caps->Caps = D3DCAPS_READ_SCANLINE;
    caps->Caps2 = D3DCAPS2_DYNAMICTEXTURES | D3DCAPS2_CANAUTOGENMIPMAP | D3DCAPS2_FULLSCREENGAMMA;
    caps->Caps3 = D3DCAPS3_ALPHA_FULLSCREEN_FLIP_OR_DISCARD | D3DCAPS3_COPY_TO_VIDMEM | D3DCAPS3_COPY_TO_SYSTEMMEM;
    caps->PresentationIntervals = D3DPRESENT_INTERVAL_ONE | D3DPRESENT_INTERVAL_IMMEDIATE;
    caps->DevCaps = D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_EXECUTEVIDEOMEMORY |
                    D3DDEVCAPS_TLVERTEXSYSTEMMEMORY | D3DDEVCAPS_TLVERTEXVIDEOMEMORY |
                    D3DDEVCAPS_TEXTUREVIDEOMEMORY | D3DDEVCAPS_DRAWPRIMTLVERTEX |
                    D3DDEVCAPS_CANRENDERAFTERFLIP | D3DDEVCAPS_TEXTURENONLOCALVIDMEM |
                    D3DDEVCAPS_DRAWPRIMITIVES2 | D3DDEVCAPS_DRAWPRIMITIVES2EX |
                    D3DDEVCAPS_HWTRANSFORMANDLIGHT | D3DDEVCAPS_CANBLTSYSTONONLOCAL |
                    D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_PUREDEVICE;
    caps->DevCaps2 = D3DDEVCAPS2_STREAMOFFSET | D3DDEVCAPS2_CAN_STRETCHRECT_FROM_TEXTURES |
                     D3DDEVCAPS2_VERTEXELEMENTSCANSHARESTREAMOFFSET;
    caps->PrimitiveMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW |
                              D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_COLORWRITEENABLE |
                              D3DPMISCCAPS_CLIPTLVERTS | D3DPMISCCAPS_TSSARGTEMP |
                              D3DPMISCCAPS_BLENDOP | D3DPMISCCAPS_INDEPENDENTWRITEMASKS |
                              D3DPMISCCAPS_FOGANDSPECULARALPHA | D3DPMISCCAPS_SEPARATEALPHABLEND |
                              D3DPMISCCAPS_MRTINDEPENDENTBITDEPTHS | D3DPMISCCAPS_MRTPOSTPIXELSHADERBLENDING |
                              D3DPMISCCAPS_FOGVERTEXCLAMPED;
    caps->RasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_FOGVERTEX |
                       D3DPRASTERCAPS_FOGTABLE | D3DPRASTERCAPS_MIPMAPLODBIAS | D3DPRASTERCAPS_ZBUFFERLESSHSR |
                       D3DPRASTERCAPS_FOGRANGE | D3DPRASTERCAPS_ANISOTROPY | D3DPRASTERCAPS_WFOG |
                       D3DPRASTERCAPS_ZFOG | D3DPRASTERCAPS_COLORPERSPECTIVE | D3DPRASTERCAPS_SCISSORTEST |
                       D3DPRASTERCAPS_SLOPESCALEDEPTHBIAS | D3DPRASTERCAPS_DEPTHBIAS;
    caps->ZCmpCaps = D3DPCMPCAPS_NEVER | D3DPCMPCAPS_LESS | D3DPCMPCAPS_EQUAL | D3DPCMPCAPS_LESSEQUAL |
                     D3DPCMPCAPS_GREATER | D3DPCMPCAPS_NOTEQUAL | D3DPCMPCAPS_GREATEREQUAL | D3DPCMPCAPS_ALWAYS;
    caps->SrcBlendCaps = D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCCOLOR | D3DPBLENDCAPS_INVSRCCOLOR |
                         D3DPBLENDCAPS_SRCALPHA | D3DPBLENDCAPS_INVSRCALPHA | D3DPBLENDCAPS_DESTALPHA |
                         D3DPBLENDCAPS_INVDESTALPHA | D3DPBLENDCAPS_DESTCOLOR | D3DPBLENDCAPS_INVDESTCOLOR |
                         D3DPBLENDCAPS_SRCALPHASAT | D3DPBLENDCAPS_BOTHSRCALPHA | D3DPBLENDCAPS_BOTHINVSRCALPHA |
                         D3DPBLENDCAPS_BLENDFACTOR;
    caps->DestBlendCaps = caps->SrcBlendCaps;
    caps->AlphaCmpCaps = caps->ZCmpCaps;
    caps->ShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB |
                      D3DPSHADECAPS_ALPHAGOURAUDBLEND | D3DPSHADECAPS_FOGGOURAUD;
    caps->TextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE |
                        D3DPTEXTURECAPS_ALPHAPALETTE | D3DPTEXTURECAPS_PROJECTED | D3DPTEXTURECAPS_CUBEMAP |
                        D3DPTEXTURECAPS_VOLUMEMAP | D3DPTEXTURECAPS_MIPMAP | D3DPTEXTURECAPS_MIPVOLUMEMAP |
                        D3DPTEXTURECAPS_MIPCUBEMAP | D3DPTEXTURECAPS_NONPOW2CONDITIONAL;
    caps->TextureFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MINFANISOTROPIC |
                              D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR |
                              D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MAGFANISOTROPIC;
    caps->CubeTextureFilterCaps = caps->TextureFilterCaps;
    caps->VolumeTextureFilterCaps = caps->TextureFilterCaps;
    caps->TextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR | D3DPTADDRESSCAPS_CLAMP |
                               D3DPTADDRESSCAPS_BORDER | D3DPTADDRESSCAPS_INDEPENDENTUV | D3DPTADDRESSCAPS_MIRRORONCE;
    caps->VolumeTextureAddressCaps = caps->TextureAddressCaps;
    caps->LineCaps = D3DLINECAPS_TEXTURE | D3DLINECAPS_ZTEST | D3DLINECAPS_BLEND | D3DLINECAPS_ALPHACMP | D3DLINECAPS_FOG;
    caps->MaxTextureWidth = 8192;
    caps->MaxTextureHeight = 8192;
    caps->MaxVolumeExtent = 2048;
    caps->MaxTextureRepeat = 8192;
    caps->MaxTextureAspectRatio = 8192;
    caps->MaxAnisotropy = 16;
    caps->MaxVertexW = 1e10f;
    caps->GuardBandLeft = -8192.0f;
    caps->GuardBandTop = -8192.0f;
    caps->GuardBandRight = 8192.0f;
    caps->GuardBandBottom = 8192.0f;
    caps->StencilCaps = D3DSTENCILCAPS_KEEP | D3DSTENCILCAPS_ZERO | D3DSTENCILCAPS_REPLACE |
                        D3DSTENCILCAPS_INCRSAT | D3DSTENCILCAPS_DECRSAT | D3DSTENCILCAPS_INVERT |
                        D3DSTENCILCAPS_INCR | D3DSTENCILCAPS_DECR | D3DSTENCILCAPS_TWOSIDED;
    caps->FVFCaps = D3DFVFCAPS_TEXCOORDCOUNTMASK | D3DFVFCAPS_DONOTSTRIPELEMENTS | D3DFVFCAPS_PSIZE;
    caps->TextureOpCaps = D3DTEXOPCAPS_DISABLE | D3DTEXOPCAPS_SELECTARG1 | D3DTEXOPCAPS_SELECTARG2 |
                          D3DTEXOPCAPS_MODULATE | D3DTEXOPCAPS_MODULATE2X | D3DTEXOPCAPS_MODULATE4X |
                          D3DTEXOPCAPS_ADD | D3DTEXOPCAPS_ADDSIGNED | D3DTEXOPCAPS_SUBTRACT |
                          D3DTEXOPCAPS_BLENDDIFFUSEALPHA | D3DTEXOPCAPS_BLENDTEXTUREALPHA |
                          D3DTEXOPCAPS_BLENDFACTORALPHA | D3DTEXOPCAPS_BLENDCURRENTALPHA |
                          D3DTEXOPCAPS_DOTPRODUCT3 | D3DTEXOPCAPS_MULTIPLYADD | D3DTEXOPCAPS_LERP;
    caps->MaxTextureBlendStages = 8;
    caps->MaxSimultaneousTextures = 8;
    caps->VertexProcessingCaps = D3DVTXPCAPS_TEXGEN | D3DVTXPCAPS_MATERIALSOURCE7 | D3DVTXPCAPS_DIRECTIONALLIGHTS |
                                 D3DVTXPCAPS_POSITIONALLIGHTS | D3DVTXPCAPS_LOCALVIEWER | D3DVTXPCAPS_TWEENING;
    caps->MaxActiveLights = 8;
    caps->MaxUserClipPlanes = 6;
    caps->MaxVertexBlendMatrices = 4;
    caps->MaxVertexBlendMatrixIndex = 255;
    caps->MaxPointSize = 64.0f;
    caps->MaxPrimitiveCount = 0x00FFFFFF;
    caps->MaxVertexIndex = 0x00FFFFFF;
    caps->MaxStreams = 16;
    caps->MaxStreamStride = 508;
    caps->VertexShaderVersion = D3DVS_VERSION( 3, 0 );
    caps->MaxVertexShaderConst = 256;
    caps->PixelShaderVersion = D3DPS_VERSION( 3, 0 );
    caps->PixelShader1xMaxValue = 65504.0f;
    caps->DeclTypes = D3DDTCAPS_UBYTE4 | D3DDTCAPS_UBYTE4N | D3DDTCAPS_SHORT2N | D3DDTCAPS_SHORT4N |
                      D3DDTCAPS_USHORT2N | D3DDTCAPS_USHORT4N | D3DDTCAPS_UDEC3 | D3DDTCAPS_DEC3N |
                      D3DDTCAPS_FLOAT16_2 | D3DDTCAPS_FLOAT16_4;
    caps->NumSimultaneousRTs = 4;
    caps->StretchRectFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
                                  D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR;
    caps->VS20Caps.Caps = D3DVS20CAPS_PREDICATION;
    caps->VS20Caps.DynamicFlowControlDepth = 24;
    caps->VS20Caps.NumTemps = 32;
    caps->VS20Caps.StaticFlowControlDepth = 4;
    caps->PS20Caps.Caps = D3DPS20CAPS_ARBITRARYSWIZZLE | D3DPS20CAPS_GRADIENTINSTRUCTIONS |
                          D3DPS20CAPS_PREDICATION | D3DPS20CAPS_NODEPENDENTREADLIMIT | D3DPS20CAPS_NOTEXINSTRUCTIONLIMIT;
    caps->PS20Caps.DynamicFlowControlDepth = 24;
    caps->PS20Caps.NumTemps = 32;
    caps->PS20Caps.StaticFlowControlDepth = 4;
    caps->PS20Caps.NumInstructionSlots = 512;
    caps->VertexTextureFilterCaps = caps->TextureFilterCaps;
    caps->MaxVShaderInstructionsExecuted = 65535;
    caps->MaxPShaderInstructionsExecuted = 65535;
    caps->MaxVertexShader30InstructionSlots = 4096;
    caps->MaxPixelShader30InstructionSlots = 4096;
}

/* --- IDirect3DDevice9 --- */

static HRESULT WINAPI dev_QueryInterface( IDirect3DDevice9 *iface, REFIID riid, void **out )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!out) return E_POINTER;
    if (IsEqualGUID( riid, &IID_IUnknown ) || IsEqualGUID( riid, &IID_IDirect3DDevice9 ))
    {
        InterlockedIncrement( &d->refcount );
        *out = d;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI dev_AddRef( IDirect3DDevice9 *iface )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    return (ULONG)InterlockedIncrement( &d->refcount );
}

static ULONG WINAPI dev_Release( IDirect3DDevice9 *iface )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    LONG ref = InterlockedDecrement( &d->refcount );
    if (!ref)
    {
        struct nx_deko3d_destroy_device_params params = { d->device_id };
        deko3d_call( nx_deko3d_destroy_device, &params );
        if (d->backbuffer) IDirect3DSurface9_Release( (IDirect3DSurface9 *)d->backbuffer );
        if (d->depth_stencil) IDirect3DSurface9_Release( (IDirect3DSurface9 *)d->depth_stencil );
        if (d->parent) IDirect3D9_Release( d->parent );
        free( d );
    }
    return (ULONG)ref;
}

static HRESULT WINAPI dev_TestCooperativeLevel( IDirect3DDevice9 *iface ) { (void)iface; return D3D_OK; }

static UINT WINAPI dev_GetAvailableTextureMem( IDirect3DDevice9 *iface )
{
    (void)iface;
    return 1024u * 1024u * 1024u;
}

static HRESULT WINAPI dev_GetDirect3D( IDirect3DDevice9 *iface, IDirect3D9 **out )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!out) return D3DERR_INVALIDCALL;
    *out = d->parent;
    if (d->parent) IDirect3D9_AddRef( d->parent );
    return D3D_OK;
}

static HRESULT WINAPI dev_GetDeviceCaps( IDirect3DDevice9 *iface, D3DCAPS9 *caps )
{
    (void)iface;
    if (!caps) return D3DERR_INVALIDCALL;
    fill_caps( caps );
    return D3D_OK;
}

static HRESULT WINAPI dev_GetDisplayMode( IDirect3DDevice9 *iface, UINT swapchain, D3DDISPLAYMODE *mode )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    (void)swapchain;
    if (!mode) return D3DERR_INVALIDCALL;
    mode->Width = d->width;
    mode->Height = d->height;
    mode->RefreshRate = 60;
    mode->Format = D3DFMT_X8R8G8B8;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetCreationParameters( IDirect3DDevice9 *iface, D3DDEVICE_CREATION_PARAMETERS *p )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!p) return D3DERR_INVALIDCALL;
    p->AdapterOrdinal = 0;
    p->DeviceType = D3DDEVTYPE_HAL;
    p->hFocusWindow = d->focus_wnd;
    p->BehaviorFlags = d->behavior_flags;
    return D3D_OK;
}

static HRESULT WINAPI dev_Present( IDirect3DDevice9 *iface, const RECT *src, const RECT *dst,
                                   HWND wnd, const RGNDATA *dirty )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct nx_deko3d_present_params params = { d->device_id, 0 };
    (void)src; (void)dst; (void)wnd; (void)dirty;
    return deko3d_call( nx_deko3d_present, &params ) == 0 ? D3D_OK : D3DERR_DEVICELOST;
}

static HRESULT WINAPI dev_GetBackBuffer( IDirect3DDevice9 *iface, UINT sc, UINT idx,
                                         D3DBACKBUFFER_TYPE type, IDirect3DSurface9 **out )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    (void)sc; (void)idx; (void)type;
    if (!out || !d->backbuffer) return D3DERR_INVALIDCALL;
    IDirect3DSurface9_AddRef( (IDirect3DSurface9 *)d->backbuffer );
    *out = (IDirect3DSurface9 *)d->backbuffer;
    return D3D_OK;
}

static HRESULT WINAPI dev_CreateTexture( IDirect3DDevice9 *iface, UINT w, UINT h, UINT levels,
                                         DWORD usage, D3DFORMAT format, D3DPOOL pool,
                                         IDirect3DTexture9 **out, HANDLE *shared )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct nx_deko3d_create_texture_params params = { d->device_id, w, h, levels, (uint32_t)format, usage, 0 };
    struct d3d9_deko_texture *tex;
    UINT pitch = 0;

    (void)pool; (void)shared;
    if (!w || !h || !out) return D3DERR_INVALIDCALL;
    if (deko3d_call( nx_deko3d_create_texture, &params ) != 0 || !params.texture_id)
        return D3DERR_OUTOFVIDEOMEMORY;
    tex = calloc( 1, sizeof(*tex) );
    if (!tex) return E_OUTOFMEMORY;
    d3d9_format_layout( format, w, h, &pitch, NULL );
    tex->lpVtbl = &g_tex_vtbl;
    tex->refcount = 1;
    tex->device_id = d->device_id;
    tex->texture_id = params.texture_id;
    tex->width = w;
    tex->height = h;
    tex->levels = levels ? levels : 1;
    tex->format = (uint32_t)format;
    tex->pitch = pitch;
    *out = (IDirect3DTexture9 *)tex;
    return D3D_OK;
}

static HRESULT create_buffer_common( struct d3d9_deko_device *d, uint32_t kind, UINT length,
                                     DWORD usage, uint32_t format, void **out )
{
    struct nx_deko3d_create_buffer_params params = { d->device_id, kind, length, usage, format, 0 };
    struct d3d9_deko_buffer *buf;

    if (!length || !out) return D3DERR_INVALIDCALL;
    if (deko3d_call( nx_deko3d_create_buffer, &params ) != 0 || !params.buffer_id)
        return D3DERR_OUTOFVIDEOMEMORY;
    buf = calloc( 1, sizeof(*buf) );
    if (!buf || !(buf->staging = calloc( 1, length )))
    {
        free( buf );
        return E_OUTOFMEMORY;
    }
    buf->lpVtbl = kind == NX_DEKO3D_BUFFER_VERTEX ? (const void *)&g_vb_vtbl : (const void *)&g_ib_vtbl;
    buf->refcount = 1;
    buf->device_id = d->device_id;
    buf->buffer_id = params.buffer_id;
    buf->kind = kind;
    buf->size = length;
    *out = buf;
    return D3D_OK;
}

static HRESULT WINAPI dev_CreateVertexBuffer( IDirect3DDevice9 *iface, UINT length, DWORD usage,
                                              DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer9 **out, HANDLE *shared )
{
    (void)pool; (void)shared;
    return create_buffer_common( (struct d3d9_deko_device *)iface, NX_DEKO3D_BUFFER_VERTEX, length, usage, fvf, (void **)out );
}

static HRESULT WINAPI dev_CreateIndexBuffer( IDirect3DDevice9 *iface, UINT length, DWORD usage,
                                             D3DFORMAT format, D3DPOOL pool, IDirect3DIndexBuffer9 **out, HANDLE *shared )
{
    (void)pool; (void)shared;
    return create_buffer_common( (struct d3d9_deko_device *)iface, NX_DEKO3D_BUFFER_INDEX, length, usage, (uint32_t)format, (void **)out );
}

static HRESULT WINAPI dev_CreateRenderTarget( IDirect3DDevice9 *iface, UINT w, UINT h, D3DFORMAT fmt,
                                              D3DMULTISAMPLE_TYPE ms, DWORD q, BOOL lockable,
                                              IDirect3DSurface9 **out, HANDLE *shared )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct d3d9_deko_surface *surf;
    struct nx_deko3d_create_texture_params params = { d->device_id, w, h, 1, (uint32_t)fmt, D3DUSAGE_RENDERTARGET, 0 };
    (void)ms; (void)q; (void)lockable; (void)shared;
    if (!out) return D3DERR_INVALIDCALL;
    surf = create_surface_obj( w, h, fmt, D3DUSAGE_RENDERTARGET, D3DPOOL_DEFAULT );
    if (!surf) return E_OUTOFMEMORY;
    if (deko3d_call( nx_deko3d_create_texture, &params ) == 0 && params.texture_id)
        surf->texture_id = params.texture_id;
    *out = (IDirect3DSurface9 *)surf;
    return D3D_OK;
}

static HRESULT WINAPI dev_CreateDepthStencilSurface( IDirect3DDevice9 *iface, UINT w, UINT h, D3DFORMAT fmt,
                                                     D3DMULTISAMPLE_TYPE ms, DWORD q, BOOL discard,
                                                     IDirect3DSurface9 **out, HANDLE *shared )
{
    (void)iface; (void)ms; (void)q; (void)discard; (void)shared;
    if (!out) return D3DERR_INVALIDCALL;
    *out = (IDirect3DSurface9 *)create_surface_obj( w, h, fmt, D3DUSAGE_DEPTHSTENCIL, D3DPOOL_DEFAULT );
    return *out ? D3D_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI dev_CreateOffscreenPlainSurface( IDirect3DDevice9 *iface, UINT w, UINT h, D3DFORMAT fmt,
                                                       D3DPOOL pool, IDirect3DSurface9 **out, HANDLE *shared )
{
    (void)iface; (void)shared;
    if (!out) return D3DERR_INVALIDCALL;
    *out = (IDirect3DSurface9 *)create_surface_obj( w, h, fmt, 0, pool );
    return *out ? D3D_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI dev_SetRenderTarget( IDirect3DDevice9 *iface, DWORD idx, IDirect3DSurface9 *rt )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct d3d9_deko_surface *surf = (struct d3d9_deko_surface *)rt;
    if (idx >= 4) return D3DERR_INVALIDCALL;
    d->rt[idx] = surf;
    if (idx == 0)
    {
        struct nx_deko3d_render_target_params params;
        params.device_id = d->device_id;
        params.rt_index = 0;
        params.texture_id = (surf && surf != d->backbuffer) ? surf->texture_id : 0;
        deko3d_call( nx_deko3d_set_render_target, &params );
    }
    return D3D_OK;
}

static HRESULT WINAPI dev_GetRenderTarget( IDirect3DDevice9 *iface, DWORD idx, IDirect3DSurface9 **out )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct d3d9_deko_surface *rt;
    if (idx >= 4 || !out) return D3DERR_INVALIDCALL;
    rt = d->rt[idx] ? d->rt[idx] : (idx == 0 ? d->backbuffer : NULL);
    if (!rt) { *out = NULL; return D3DERR_NOTFOUND; }
    IDirect3DSurface9_AddRef( (IDirect3DSurface9 *)rt );
    *out = (IDirect3DSurface9 *)rt;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetDepthStencilSurface( IDirect3DDevice9 *iface, IDirect3DSurface9 *ds )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (ds) IDirect3DSurface9_AddRef( ds );
    if (d->depth_stencil) IDirect3DSurface9_Release( (IDirect3DSurface9 *)d->depth_stencil );
    d->depth_stencil = (struct d3d9_deko_surface *)ds;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetDepthStencilSurface( IDirect3DDevice9 *iface, IDirect3DSurface9 **out )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!out) return D3DERR_INVALIDCALL;
    if (!d->depth_stencil) { *out = NULL; return D3DERR_NOTFOUND; }
    IDirect3DSurface9_AddRef( (IDirect3DSurface9 *)d->depth_stencil );
    *out = (IDirect3DSurface9 *)d->depth_stencil;
    return D3D_OK;
}

static HRESULT WINAPI dev_BeginScene( IDirect3DDevice9 *iface ) { (void)iface; return D3D_OK; }
static HRESULT WINAPI dev_EndScene( IDirect3DDevice9 *iface ) { (void)iface; return D3D_OK; }

static HRESULT WINAPI dev_Clear( IDirect3DDevice9 *iface, DWORD count, const D3DRECT *rects,
                                 DWORD flags, D3DCOLOR color, float z, DWORD stencil )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct nx_deko3d_clear_params params = { d->device_id, flags, (uint32_t)color, z, stencil };
    (void)count; (void)rects;
    return deko3d_call( nx_deko3d_clear, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI dev_SetViewport( IDirect3DDevice9 *iface, const D3DVIEWPORT9 *vp )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct nx_deko3d_viewport_params params;

    if (!vp) return D3DERR_INVALIDCALL;
    d->viewport = *vp;
    params.device_id = d->device_id;
    params.x = vp->X;
    params.y = vp->Y;
    params.width = vp->Width;
    params.height = vp->Height;
    params.min_z = vp->MinZ;
    params.max_z = vp->MaxZ;
    return deko3d_call( nx_deko3d_set_viewport, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI dev_GetViewport( IDirect3DDevice9 *iface, D3DVIEWPORT9 *vp )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!vp) return D3DERR_INVALIDCALL;
    *vp = d->viewport;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetRenderState( IDirect3DDevice9 *iface, D3DRENDERSTATETYPE state, DWORD value )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct nx_deko3d_render_state_params params = { d->device_id, (uint32_t)state, (uint32_t)value };
    if ((uint32_t)state < 256u) d->render_states[state] = value;
    return deko3d_call( nx_deko3d_set_render_state, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI dev_GetRenderState( IDirect3DDevice9 *iface, D3DRENDERSTATETYPE state, DWORD *value )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!value) return D3DERR_INVALIDCALL;
    *value = ((uint32_t)state < 256u) ? d->render_states[state] : 0;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetTexture( IDirect3DDevice9 *iface, DWORD stage, IDirect3DBaseTexture9 *tex )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct d3d9_deko_texture *t = (struct d3d9_deko_texture *)tex;
    struct nx_deko3d_bind_texture_params params = { d->device_id, stage, t ? t->texture_id : 0 };
    if (stage < DEKO_MAX_STAGES) d->textures[stage] = tex;
    return deko3d_call( nx_deko3d_set_texture, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI dev_GetTexture( IDirect3DDevice9 *iface, DWORD stage, IDirect3DBaseTexture9 **out )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!out) return D3DERR_INVALIDCALL;
    *out = (stage < DEKO_MAX_STAGES) ? d->textures[stage] : NULL;
    if (*out) IDirect3DBaseTexture9_AddRef( *out );
    return D3D_OK;
}

static HRESULT WINAPI dev_DrawPrimitive( IDirect3DDevice9 *iface, D3DPRIMITIVETYPE type,
                                         UINT start_vertex, UINT prim_count )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct nx_deko3d_draw_params params = {
        d->device_id, (uint32_t)type, start_vertex, prim_count,
        d->vs ? d->vs->shader_id : 0, d->ps ? d->ps->shader_id : 0
    };
    return deko3d_call( nx_deko3d_draw_primitive, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI dev_DrawIndexedPrimitive( IDirect3DDevice9 *iface, D3DPRIMITIVETYPE type,
                                                INT base_vertex, UINT min_idx, UINT num_verts,
                                                UINT start_idx, UINT prim_count )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct nx_deko3d_draw_indexed_params params = {
        d->device_id, (uint32_t)type, base_vertex, min_idx, num_verts, start_idx, prim_count,
        d->vs ? d->vs->shader_id : 0, d->ps ? d->ps->shader_id : 0
    };
    return deko3d_call( nx_deko3d_draw_indexed_primitive, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
}

static UINT prim_vertex_count( D3DPRIMITIVETYPE type, UINT prim_count )
{
    switch (type)
    {
    case D3DPT_POINTLIST:     return prim_count;
    case D3DPT_LINELIST:      return prim_count * 2u;
    case D3DPT_LINESTRIP:     return prim_count + 1u;
    case D3DPT_TRIANGLESTRIP: return prim_count + 2u;
    case D3DPT_TRIANGLEFAN:   return prim_count + 2u;
    case D3DPT_TRIANGLELIST:
    default:                  return prim_count * 3u;
    }
}

static uint32_t ensure_up_buffer( struct d3d9_deko_device *d, uint32_t kind, uint32_t format,
                                  uint32_t needed, uint32_t *id_slot, uint32_t *size_slot )
{
    if (*id_slot && *size_slot >= needed) return *id_slot;
    if (*id_slot)
    {
        struct nx_deko3d_destroy_buffer_params dp = { d->device_id, *id_slot };
        deko3d_call( nx_deko3d_destroy_buffer, &dp );
        *id_slot = 0;
        *size_slot = 0;
    }
    {
        uint32_t alloc = needed < 65536u ? 65536u : needed;
        struct nx_deko3d_create_buffer_params cp = { d->device_id, kind, alloc, D3DUSAGE_DYNAMIC, format, 0 };
        if (deko3d_call( nx_deko3d_create_buffer, &cp ) != 0 || !cp.buffer_id) return 0;
        *id_slot = cp.buffer_id;
        *size_slot = alloc;
        return cp.buffer_id;
    }
}

static HRESULT WINAPI dev_DrawPrimitiveUP( IDirect3DDevice9 *iface, D3DPRIMITIVETYPE type,
                                           UINT prim_count, const void *verts, UINT stride )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    UINT vcount, bytes;
    uint32_t vb_id;

    if (!verts || !stride || !prim_count) return D3D_OK;
    vcount = prim_vertex_count( type, prim_count );
    bytes = vcount * stride;
    vb_id = ensure_up_buffer( d, NX_DEKO3D_BUFFER_VERTEX, 0, bytes, &d->up_vb_id, &d->up_vb_size );
    if (!vb_id) return D3DERR_OUTOFVIDEOMEMORY;
    {
        struct nx_deko3d_update_buffer_params up = { d->device_id, vb_id, 0, bytes, (uint64_t)(uintptr_t)verts };
        struct nx_deko3d_bind_stream_params sp = { d->device_id, 0, vb_id, 0, stride };
        struct nx_deko3d_draw_params dp = {
            d->device_id, (uint32_t)type, 0, prim_count,
            d->vs ? d->vs->shader_id : 0, d->ps ? d->ps->shader_id : 0
        };
        deko3d_call( nx_deko3d_update_buffer, &up );
        deko3d_call( nx_deko3d_set_stream_source, &sp );
        deko3d_call( nx_deko3d_draw_primitive, &dp );
    }
    return D3D_OK;
}

static HRESULT WINAPI dev_DrawIndexedPrimitiveUP( IDirect3DDevice9 *iface, D3DPRIMITIVETYPE type,
                                                  UINT min_idx, UINT num_verts, UINT prim_count,
                                                  const void *indices, D3DFORMAT idx_fmt,
                                                  const void *verts, UINT stride )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    UINT vbytes, icount, ibytes, idx_stride;
    uint32_t vb_id, ib_id;

    if (!verts || !indices || !stride || !prim_count || !num_verts) return D3D_OK;
    idx_stride = (idx_fmt == D3DFMT_INDEX32) ? 4u : 2u;
    icount = prim_vertex_count( type, prim_count );
    vbytes = (min_idx + num_verts) * stride;
    ibytes = icount * idx_stride;
    vb_id = ensure_up_buffer( d, NX_DEKO3D_BUFFER_VERTEX, 0, vbytes, &d->up_vb_id, &d->up_vb_size );
    ib_id = ensure_up_buffer( d, NX_DEKO3D_BUFFER_INDEX, (uint32_t)idx_fmt, ibytes, &d->up_ib_id, &d->up_ib_size );
    if (!vb_id || !ib_id) return D3DERR_OUTOFVIDEOMEMORY;
    {
        struct nx_deko3d_update_buffer_params vup = { d->device_id, vb_id, 0, vbytes, (uint64_t)(uintptr_t)verts };
        struct nx_deko3d_update_buffer_params iup = { d->device_id, ib_id, 0, ibytes, (uint64_t)(uintptr_t)indices };
        struct nx_deko3d_bind_stream_params sp = { d->device_id, 0, vb_id, 0, stride };
        struct nx_deko3d_bind_indices_params ip = { d->device_id, ib_id };
        struct nx_deko3d_draw_indexed_params dp = {
            d->device_id, (uint32_t)type, 0, min_idx, num_verts, 0, prim_count,
            d->vs ? d->vs->shader_id : 0, d->ps ? d->ps->shader_id : 0
        };
        deko3d_call( nx_deko3d_update_buffer, &vup );
        deko3d_call( nx_deko3d_update_buffer, &iup );
        deko3d_call( nx_deko3d_set_stream_source, &sp );
        deko3d_call( nx_deko3d_set_indices, &ip );
        deko3d_call( nx_deko3d_draw_indexed_primitive, &dp );
    }
    return D3D_OK;
}

static HRESULT blit_surface_to_target( struct d3d9_deko_device *d,
                                       struct d3d9_deko_surface *src,
                                       struct d3d9_deko_surface *dst )
{
    if (!src || !dst || !src->staging) return D3D_OK;
    if (dst == d->backbuffer)
    {
        UINT pitch = 0;
        size_t bytes = 0;
        struct nx_deko3d_blit_surface_params bp;
        d3d9_format_layout( src->desc.Format, src->desc.Width, src->desc.Height, &pitch, &bytes );
        bp.device_id = d->device_id;
        bp.width = src->desc.Width;
        bp.height = src->desc.Height;
        bp.format = (uint32_t)src->desc.Format;
        bp.pitch = pitch;
        bp.size = (uint32_t)bytes;
        bp.data_ptr = (uint64_t)(uintptr_t)src->staging;
        deko3d_call( nx_deko3d_blit_surface, &bp );
    }
    return D3D_OK;
}

static HRESULT WINAPI dev_UpdateSurface( IDirect3DDevice9 *iface, IDirect3DSurface9 *src, const RECT *sr,
                                         IDirect3DSurface9 *dst, const POINT *dp )
{
    (void)sr; (void)dp;
    return blit_surface_to_target( (struct d3d9_deko_device *)iface,
                                   (struct d3d9_deko_surface *)src,
                                   (struct d3d9_deko_surface *)dst );
}

static HRESULT WINAPI dev_StretchRect( IDirect3DDevice9 *iface, IDirect3DSurface9 *src, const RECT *sr,
                                       IDirect3DSurface9 *dst, const RECT *dr, D3DTEXTUREFILTERTYPE filter )
{
    (void)sr; (void)dr; (void)filter;
    return blit_surface_to_target( (struct d3d9_deko_device *)iface,
                                   (struct d3d9_deko_surface *)src,
                                   (struct d3d9_deko_surface *)dst );
}

static HRESULT WINAPI dev_CreateVertexDeclaration( IDirect3DDevice9 *iface, const D3DVERTEXELEMENT9 *elems,
                                                   IDirect3DVertexDeclaration9 **out )
{
    struct d3d9_deko_vdecl *v;
    UINT count = 0;

    (void)iface;
    if (!elems || !out) return D3DERR_INVALIDCALL;
    while (count < 64 && elems[count].Stream != 0xFF) count++;
    count++;
    v = calloc( 1, sizeof(*v) );
    if (!v || !(v->elements = calloc( count, sizeof(*elems) )))
    {
        free( v );
        return E_OUTOFMEMORY;
    }
    memcpy( v->elements, elems, count * sizeof(*elems) );
    v->lpVtbl = &g_vdecl_vtbl;
    v->refcount = 1;
    v->count = count;
    *out = (IDirect3DVertexDeclaration9 *)v;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetVertexDeclaration( IDirect3DDevice9 *iface, IDirect3DVertexDeclaration9 *decl )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct d3d9_deko_vdecl *v = (struct d3d9_deko_vdecl *)decl;
    d->vdecl = v;
    if (v && v->elements && v->count)
    {
        struct nx_deko3d_vertex_decl_params params;
        UINT i, out_n = 0;
        memset( &params, 0, sizeof(params) );
        params.device_id = d->device_id;
        for (i = 0; i < v->count && out_n < NX_DEKO3D_MAX_ATTRIBS; i++)
        {
            if (v->elements[i].Stream == 0xFF) break;
            params.attribs[out_n].stream = (uint16_t)v->elements[i].Stream;
            params.attribs[out_n].offset = (uint16_t)v->elements[i].Offset;
            params.attribs[out_n].d3d_type = (uint8_t)v->elements[i].Type;
            params.attribs[out_n].usage = (uint8_t)v->elements[i].Usage;
            params.attribs[out_n].usage_index = (uint8_t)v->elements[i].UsageIndex;
            out_n++;
        }
        if (out_n)
        {
            params.attrib_count = out_n;
            deko3d_call( nx_deko3d_set_vertex_decl, &params );
        }
    }
    return D3D_OK;
}

static HRESULT WINAPI dev_GetVertexDeclaration( IDirect3DDevice9 *iface, IDirect3DVertexDeclaration9 **out )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!out) return D3DERR_INVALIDCALL;
    *out = (IDirect3DVertexDeclaration9 *)d->vdecl;
    if (d->vdecl) IDirect3DVertexDeclaration9_AddRef( *out );
    return D3D_OK;
}

static HRESULT WINAPI dev_SetStreamSource( IDirect3DDevice9 *iface, UINT stream,
                                           IDirect3DVertexBuffer9 *vb, UINT offset, UINT stride )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct d3d9_deko_buffer *b = (struct d3d9_deko_buffer *)vb;
    struct nx_deko3d_bind_stream_params params = { d->device_id, stream, b ? b->buffer_id : 0, offset, stride };
    if (stream < DEKO_MAX_STREAMS)
    {
        d->streams[stream].vb = vb;
        d->streams[stream].offset = offset;
        d->streams[stream].stride = stride;
    }
    return deko3d_call( nx_deko3d_set_stream_source, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI dev_GetStreamSource( IDirect3DDevice9 *iface, UINT stream,
                                           IDirect3DVertexBuffer9 **out, UINT *offset, UINT *stride )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!out || stream >= DEKO_MAX_STREAMS) return D3DERR_INVALIDCALL;
    *out = d->streams[stream].vb;
    if (*out) IDirect3DVertexBuffer9_AddRef( *out );
    if (offset) *offset = d->streams[stream].offset;
    if (stride) *stride = d->streams[stream].stride;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetIndices( IDirect3DDevice9 *iface, IDirect3DIndexBuffer9 *ib )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct d3d9_deko_buffer *b = (struct d3d9_deko_buffer *)ib;
    struct nx_deko3d_bind_indices_params params = { d->device_id, b ? b->buffer_id : 0 };
    d->indices = ib;
    return deko3d_call( nx_deko3d_set_indices, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI dev_GetIndices( IDirect3DDevice9 *iface, IDirect3DIndexBuffer9 **out )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!out) return D3DERR_INVALIDCALL;
    *out = d->indices;
    if (*out) IDirect3DIndexBuffer9_AddRef( *out );
    return D3D_OK;
}

static size_t d3d9_shader_bytecode_size( const DWORD *func )
{
    size_t words = 1;
    if (!func) return 0;
    while (words < 65536 && func[words] != 0x0000FFFFu) words++;
    return (words + 1) * sizeof(DWORD);
}

static HRESULT create_shader_common( struct d3d9_deko_device *d, uint32_t stage,
                                     const DWORD *func, void **out )
{
    struct nx_deko3d_create_shader_params params;
    struct d3d9_deko_shader *shader;
    size_t size;

    if (!func || !out) return D3DERR_INVALIDCALL;
    size = d3d9_shader_bytecode_size( func );
    memset( &params, 0, sizeof(params) );
    params.device_id = d->device_id;
    params.stage = stage;
    params.bytecode_ptr = (uint64_t)(uintptr_t)func;
    params.bytecode_size = (uint32_t)size;
    if (deko3d_call( nx_deko3d_create_shader, &params ) != 0 || !params.shader_id)
        return D3DERR_OUTOFVIDEOMEMORY;
    shader = calloc( 1, sizeof(*shader) );
    if (!shader) return E_OUTOFMEMORY;
    shader->lpVtbl = deko_shader_vtbl;
    shader->refcount = 1;
    shader->device_id = d->device_id;
    shader->shader_id = params.shader_id;
    shader->stage = stage;
    *out = shader;
    return D3D_OK;
}

static HRESULT WINAPI dev_CreateVertexShader( IDirect3DDevice9 *iface, const DWORD *func,
                                              IDirect3DVertexShader9 **out )
{
    return create_shader_common( (struct d3d9_deko_device *)iface, NX_DEKO3D_STAGE_VERTEX, func, (void **)out );
}

static HRESULT WINAPI dev_SetVertexShader( IDirect3DDevice9 *iface, IDirect3DVertexShader9 *shader )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    d->vs = (struct d3d9_deko_shader *)shader;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetVertexShader( IDirect3DDevice9 *iface, IDirect3DVertexShader9 **out )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!out) return D3DERR_INVALIDCALL;
    *out = (IDirect3DVertexShader9 *)d->vs;
    if (*out) IDirect3DVertexShader9_AddRef( *out );
    return D3D_OK;
}

static HRESULT WINAPI dev_SetVertexShaderConstantF( IDirect3DDevice9 *iface, UINT start,
                                                    const float *data, UINT count )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct nx_deko3d_shader_constants_params params = {
        d->device_id, NX_DEKO3D_STAGE_VERTEX, start, count, (uint64_t)(uintptr_t)data
    };
    return deko3d_call( nx_deko3d_set_shader_constants, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI dev_CreatePixelShader( IDirect3DDevice9 *iface, const DWORD *func,
                                             IDirect3DPixelShader9 **out )
{
    return create_shader_common( (struct d3d9_deko_device *)iface, NX_DEKO3D_STAGE_PIXEL, func, (void **)out );
}

static HRESULT WINAPI dev_SetPixelShader( IDirect3DDevice9 *iface, IDirect3DPixelShader9 *shader )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    d->ps = (struct d3d9_deko_shader *)shader;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetPixelShader( IDirect3DDevice9 *iface, IDirect3DPixelShader9 **out )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!out) return D3DERR_INVALIDCALL;
    *out = (IDirect3DPixelShader9 *)d->ps;
    if (*out) IDirect3DPixelShader9_AddRef( *out );
    return D3D_OK;
}

static HRESULT WINAPI dev_SetPixelShaderConstantF( IDirect3DDevice9 *iface, UINT start,
                                                   const float *data, UINT count )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct nx_deko3d_shader_constants_params params = {
        d->device_id, NX_DEKO3D_STAGE_PIXEL, start, count, (uint64_t)(uintptr_t)data
    };
    return deko3d_call( nx_deko3d_set_shader_constants, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI dev_CreateQuery( IDirect3DDevice9 *iface, D3DQUERYTYPE type, IDirect3DQuery9 **out )
{
    struct d3d9_deko_query *q;
    (void)iface;
    if (!out) return D3D_OK;
    q = calloc( 1, sizeof(*q) );
    if (!q) return E_OUTOFMEMORY;
    q->lpVtbl = &g_query_vtbl;
    q->refcount = 1;
    q->type = type;
    *out = (IDirect3DQuery9 *)q;
    return D3D_OK;
}

/* --- Simple COM objects (SwapChain, StateBlock, CubeTexture, VolumeTexture) --- */

static HRESULT WINAPI simple_QueryInterface( void *iface, REFIID riid, void **out )
{
    struct d3d9_deko_simple *s = iface;
    (void)riid;
    if (!out) return E_POINTER;
    InterlockedIncrement( &s->refcount );
    *out = s;
    return S_OK;
}

static ULONG WINAPI simple_AddRef( void *iface )
{
    struct d3d9_deko_simple *s = iface;
    return (ULONG)InterlockedIncrement( &s->refcount );
}

static ULONG WINAPI simple_Release( void *iface )
{
    struct d3d9_deko_simple *s = iface;
    LONG ref = InterlockedDecrement( &s->refcount );
    if (!ref)
    {
        free( s->staging );
        free( s );
    }
    return (ULONG)ref;
}

static HRESULT WINAPI sc_Present( IDirect3DSwapChain9 *iface, const RECT *src, const RECT *dst,
                                  HWND wnd, const RGNDATA *dirty, DWORD flags )
{
    struct d3d9_deko_simple *s = (struct d3d9_deko_simple *)iface;
    (void)flags;
    return dev_Present( (IDirect3DDevice9 *)s->device, src, dst, wnd, dirty );
}

static HRESULT WINAPI sc_GetBackBuffer( IDirect3DSwapChain9 *iface, UINT idx, D3DBACKBUFFER_TYPE type,
                                        IDirect3DSurface9 **out )
{
    struct d3d9_deko_simple *s = (struct d3d9_deko_simple *)iface;
    return dev_GetBackBuffer( (IDirect3DDevice9 *)s->device, 0, idx, type, out );
}

static HRESULT WINAPI sc_GetPresentParameters( IDirect3DSwapChain9 *iface, D3DPRESENT_PARAMETERS *pp )
{
    struct d3d9_deko_simple *s = (struct d3d9_deko_simple *)iface;
    if (!pp || !s->device) return D3DERR_INVALIDCALL;
    *pp = s->device->pp;
    return D3D_OK;
}

static DWORD WINAPI simple_GetLevelCount( void *iface )
{
    struct d3d9_deko_simple *s = iface;
    return s->levels ? s->levels : 1;
}

static HRESULT WINAPI cube_GetLevelDesc( IDirect3DCubeTexture9 *iface, UINT level, D3DSURFACE_DESC *desc )
{
    struct d3d9_deko_simple *s = (struct d3d9_deko_simple *)iface;
    UINT edge;
    if (!desc) return D3DERR_INVALIDCALL;
    memset( desc, 0, sizeof(*desc) );
    edge = (s->width >> level) ? (s->width >> level) : 1;
    desc->Format = s->format ? s->format : D3DFMT_A8R8G8B8;
    desc->Type = D3DRTYPE_SURFACE;
    desc->Width = edge;
    desc->Height = edge;
    return D3D_OK;
}

static HRESULT WINAPI cube_GetCubeMapSurface( IDirect3DCubeTexture9 *iface, D3DCUBEMAP_FACES face,
                                              UINT level, IDirect3DSurface9 **out )
{
    struct d3d9_deko_simple *s = (struct d3d9_deko_simple *)iface;
    UINT edge;
    (void)face;
    if (!out) return D3DERR_INVALIDCALL;
    edge = (s->width >> level) ? (s->width >> level) : 1;
    *out = (IDirect3DSurface9 *)create_surface_obj( edge, edge, s->format, 0, D3DPOOL_DEFAULT );
    return *out ? D3D_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI cube_LockRect( IDirect3DCubeTexture9 *iface, D3DCUBEMAP_FACES face, UINT level,
                                     D3DLOCKED_RECT *locked, const RECT *rect, DWORD flags )
{
    struct d3d9_deko_simple *s = (struct d3d9_deko_simple *)iface;
    UINT edge, pitch = 0;
    size_t bytes = 0;
    (void)face; (void)rect; (void)flags;
    if (!locked) return D3DERR_INVALIDCALL;
    edge = (s->width >> level) ? (s->width >> level) : 1;
    d3d9_format_layout( s->format, edge, edge, &pitch, &bytes );
    if (!s->staging || s->staging_size < bytes)
    {
        unsigned char *buf = calloc( 1, bytes );
        if (!buf) return E_OUTOFMEMORY;
        free( s->staging );
        s->staging = buf;
        s->staging_size = bytes;
    }
    locked->Pitch = (INT)pitch;
    locked->pBits = s->staging;
    return D3D_OK;
}

static HRESULT WINAPI voltex_GetLevelDesc( IDirect3DVolumeTexture9 *iface, UINT level, D3DVOLUME_DESC *desc )
{
    struct d3d9_deko_simple *s = (struct d3d9_deko_simple *)iface;
    if (!desc) return D3DERR_INVALIDCALL;
    memset( desc, 0, sizeof(*desc) );
    desc->Format = s->format ? s->format : D3DFMT_A8R8G8B8;
    desc->Type = D3DRTYPE_VOLUME;
    desc->Width = (s->width >> level) ? (s->width >> level) : 1;
    desc->Height = (s->height >> level) ? (s->height >> level) : 1;
    desc->Depth = (s->depth >> level) ? (s->depth >> level) : 1;
    return D3D_OK;
}

static HRESULT WINAPI voltex_LockBox( IDirect3DVolumeTexture9 *iface, UINT level, D3DLOCKED_BOX *locked,
                                      const D3DBOX *box, DWORD flags )
{
    struct d3d9_deko_simple *s = (struct d3d9_deko_simple *)iface;
    UINT mw, mh, md, pitch = 0;
    size_t slice = 0, total;
    (void)box; (void)flags;
    if (!locked) return D3DERR_INVALIDCALL;
    mw = (s->width >> level) ? (s->width >> level) : 1;
    mh = (s->height >> level) ? (s->height >> level) : 1;
    md = (s->depth >> level) ? (s->depth >> level) : 1;
    d3d9_format_layout( s->format, mw, mh, &pitch, &slice );
    total = slice * (size_t)md;
    if (!s->staging || s->staging_size < total)
    {
        unsigned char *buf = calloc( 1, total );
        if (!buf) return E_OUTOFMEMORY;
        free( s->staging );
        s->staging = buf;
        s->staging_size = total;
    }
    locked->RowPitch = (INT)pitch;
    locked->SlicePitch = (INT)slice;
    locked->pBits = s->staging;
    return D3D_OK;
}

static IDirect3DSwapChain9Vtbl g_sc_vtbl;
static IDirect3DStateBlock9Vtbl g_sb_vtbl;
static IDirect3DCubeTexture9Vtbl g_cube_vtbl;
static IDirect3DVolumeTexture9Vtbl g_voltex_vtbl;

static struct d3d9_deko_simple *create_simple_obj( const void *vtbl, struct d3d9_deko_device *dev )
{
    struct d3d9_deko_simple *s = calloc( 1, sizeof(*s) );
    if (!s) return NULL;
    s->lpVtbl = vtbl;
    s->refcount = 1;
    s->device = dev;
    return s;
}

static HRESULT WINAPI dev_GetSwapChain( IDirect3DDevice9 *iface, UINT idx, IDirect3DSwapChain9 **out )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!out || idx != 0) return D3DERR_INVALIDCALL;
    *out = (IDirect3DSwapChain9 *)create_simple_obj( &g_sc_vtbl, d );
    return *out ? D3D_OK : E_OUTOFMEMORY;
}

static UINT WINAPI dev_GetNumberOfSwapChains( IDirect3DDevice9 *iface )
{
    (void)iface;
    return 1;
}

static HRESULT WINAPI dev_Reset( IDirect3DDevice9 *iface, D3DPRESENT_PARAMETERS *pp )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (pp)
    {
        d->pp = *pp;
        if (pp->BackBufferWidth) d->width = pp->BackBufferWidth;
        if (pp->BackBufferHeight) d->height = pp->BackBufferHeight;
        d->viewport.X = 0;
        d->viewport.Y = 0;
        d->viewport.Width = d->width;
        d->viewport.Height = d->height;
        d->viewport.MinZ = 0.0f;
        d->viewport.MaxZ = 1.0f;
    }
    return D3D_OK;
}

static HRESULT WINAPI dev_CreateCubeTexture( IDirect3DDevice9 *iface, UINT edge, UINT levels, DWORD usage,
                                             D3DFORMAT fmt, D3DPOOL pool, IDirect3DCubeTexture9 **out, HANDLE *shared )
{
    struct d3d9_deko_simple *s;
    (void)usage; (void)pool; (void)shared;
    if (!out) return D3DERR_INVALIDCALL;
    s = create_simple_obj( &g_cube_vtbl, (struct d3d9_deko_device *)iface );
    if (!s) return E_OUTOFMEMORY;
    s->width = edge ? edge : 1;
    s->height = s->width;
    s->depth = 1;
    s->levels = levels ? levels : 1;
    s->format = fmt ? fmt : D3DFMT_A8R8G8B8;
    *out = (IDirect3DCubeTexture9 *)s;
    return D3D_OK;
}

static HRESULT WINAPI dev_CreateVolumeTexture( IDirect3DDevice9 *iface, UINT w, UINT h, UINT depth, UINT levels,
                                               DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                                               IDirect3DVolumeTexture9 **out, HANDLE *shared )
{
    struct d3d9_deko_simple *s;
    (void)usage; (void)pool; (void)shared;
    if (!out) return D3DERR_INVALIDCALL;
    s = create_simple_obj( &g_voltex_vtbl, (struct d3d9_deko_device *)iface );
    if (!s) return E_OUTOFMEMORY;
    s->width = w ? w : 1;
    s->height = h ? h : 1;
    s->depth = depth ? depth : 1;
    s->levels = levels ? levels : 1;
    s->format = fmt ? fmt : D3DFMT_A8R8G8B8;
    *out = (IDirect3DVolumeTexture9 *)s;
    return D3D_OK;
}

static HRESULT WINAPI dev_CreateStateBlock( IDirect3DDevice9 *iface, D3DSTATEBLOCKTYPE type,
                                            IDirect3DStateBlock9 **out )
{
    (void)type;
    if (!out) return D3DERR_INVALIDCALL;
    *out = (IDirect3DStateBlock9 *)create_simple_obj( &g_sb_vtbl, (struct d3d9_deko_device *)iface );
    return *out ? D3D_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI dev_BeginStateBlock( IDirect3DDevice9 *iface )
{
    ((struct d3d9_deko_device *)iface)->in_state_block = TRUE;
    return D3D_OK;
}

static HRESULT WINAPI dev_EndStateBlock( IDirect3DDevice9 *iface, IDirect3DStateBlock9 **out )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    d->in_state_block = FALSE;
    if (!out) return D3DERR_INVALIDCALL;
    *out = (IDirect3DStateBlock9 *)create_simple_obj( &g_sb_vtbl, d );
    return *out ? D3D_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI dev_SetTransform( IDirect3DDevice9 *iface, D3DTRANSFORMSTATETYPE state, const D3DMATRIX *mat )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!mat) return D3DERR_INVALIDCALL;
    if ((uint32_t)state < 512u) d->transforms[state] = *mat;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetTransform( IDirect3DDevice9 *iface, D3DTRANSFORMSTATETYPE state, D3DMATRIX *mat )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!mat) return D3DERR_INVALIDCALL;
    if ((uint32_t)state < 512u) *mat = d->transforms[state];
    else memset( mat, 0, sizeof(*mat) );
    return D3D_OK;
}

static HRESULT WINAPI dev_SetMaterial( IDirect3DDevice9 *iface, const D3DMATERIAL9 *mat )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!mat) return D3DERR_INVALIDCALL;
    d->material = *mat;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetMaterial( IDirect3DDevice9 *iface, D3DMATERIAL9 *mat )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!mat) return D3DERR_INVALIDCALL;
    *mat = d->material;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetTextureStageState( IDirect3DDevice9 *iface, DWORD stage,
                                                D3DTEXTURESTAGESTATETYPE type, DWORD value )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (stage < DEKO_MAX_STAGES && (uint32_t)type < 33u) d->tss[stage][type] = value;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetTextureStageState( IDirect3DDevice9 *iface, DWORD stage,
                                                D3DTEXTURESTAGESTATETYPE type, DWORD *value )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!value) return D3DERR_INVALIDCALL;
    *value = (stage < DEKO_MAX_STAGES && (uint32_t)type < 33u) ? d->tss[stage][type] : 0;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetSamplerState( IDirect3DDevice9 *iface, DWORD sampler,
                                           D3DSAMPLERSTATETYPE type, DWORD value )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (sampler < DEKO_MAX_STAGES && (uint32_t)type < 16u) d->sampler_states[sampler][type] = value;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetSamplerState( IDirect3DDevice9 *iface, DWORD sampler,
                                           D3DSAMPLERSTATETYPE type, DWORD *value )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!value) return D3DERR_INVALIDCALL;
    *value = (sampler < DEKO_MAX_STAGES && (uint32_t)type < 16u) ? d->sampler_states[sampler][type] : 0;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetFVF( IDirect3DDevice9 *iface, DWORD fvf )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    d->fvf = fvf;
    if (fvf)
    {
        struct nx_deko3d_vertex_decl_params params;
        uint16_t off = 0;
        UINT n = 0, tex_count, t;

        memset( &params, 0, sizeof(params) );
        params.device_id = d->device_id;
        if ((fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW)
        {
            params.attribs[n].offset = off; params.attribs[n].d3d_type = D3DDECLTYPE_FLOAT4; n++; off += 16;
        }
        else if (fvf & D3DFVF_XYZ)
        {
            params.attribs[n].offset = off; params.attribs[n].d3d_type = D3DDECLTYPE_FLOAT3; n++; off += 12;
        }
        if ((fvf & D3DFVF_NORMAL) && n < NX_DEKO3D_MAX_ATTRIBS)
        {
            params.attribs[n].offset = off; params.attribs[n].d3d_type = D3DDECLTYPE_FLOAT3; n++; off += 12;
        }
        if ((fvf & D3DFVF_DIFFUSE) && n < NX_DEKO3D_MAX_ATTRIBS)
        {
            params.attribs[n].offset = off; params.attribs[n].d3d_type = D3DDECLTYPE_D3DCOLOR; n++; off += 4;
        }
        if ((fvf & D3DFVF_SPECULAR) && n < NX_DEKO3D_MAX_ATTRIBS)
        {
            params.attribs[n].offset = off; params.attribs[n].d3d_type = D3DDECLTYPE_D3DCOLOR; n++; off += 4;
        }
        tex_count = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
        for (t = 0; t < tex_count && n < NX_DEKO3D_MAX_ATTRIBS; t++)
        {
            params.attribs[n].offset = off; params.attribs[n].d3d_type = D3DDECLTYPE_FLOAT2; n++; off += 8;
        }
        if (n)
        {
            params.attrib_count = n;
            deko3d_call( nx_deko3d_set_vertex_decl, &params );
        }
    }
    return D3D_OK;
}

static HRESULT WINAPI dev_GetFVF( IDirect3DDevice9 *iface, DWORD *fvf )
{
    if (!fvf) return D3DERR_INVALIDCALL;
    *fvf = ((struct d3d9_deko_device *)iface)->fvf;
    return D3D_OK;
}

static HRESULT WINAPI dev_SetScissorRect( IDirect3DDevice9 *iface, const RECT *rect )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!rect) return D3DERR_INVALIDCALL;
    d->scissor = *rect;
    return D3D_OK;
}

static HRESULT WINAPI dev_GetScissorRect( IDirect3DDevice9 *iface, RECT *rect )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    if (!rect) return D3DERR_INVALIDCALL;
    *rect = d->scissor;
    return D3D_OK;
}

static IDirect3DDevice9Vtbl g_device_vtbl;

static void init_device_vtbl( void )
{
    gstub_fill_IDirect3DSwapChain9( &g_sc_vtbl );
    g_sc_vtbl.QueryInterface = (void *)simple_QueryInterface;
    g_sc_vtbl.AddRef = (void *)simple_AddRef;
    g_sc_vtbl.Release = (void *)simple_Release;
    g_sc_vtbl.Present = sc_Present;
    g_sc_vtbl.GetBackBuffer = sc_GetBackBuffer;
    g_sc_vtbl.GetPresentParameters = sc_GetPresentParameters;

    gstub_fill_IDirect3DStateBlock9( &g_sb_vtbl );
    g_sb_vtbl.QueryInterface = (void *)simple_QueryInterface;
    g_sb_vtbl.AddRef = (void *)simple_AddRef;
    g_sb_vtbl.Release = (void *)simple_Release;

    gstub_fill_IDirect3DCubeTexture9( &g_cube_vtbl );
    g_cube_vtbl.QueryInterface = (void *)simple_QueryInterface;
    g_cube_vtbl.AddRef = (void *)simple_AddRef;
    g_cube_vtbl.Release = (void *)simple_Release;
    g_cube_vtbl.GetLevelCount = (void *)simple_GetLevelCount;
    g_cube_vtbl.GetLevelDesc = cube_GetLevelDesc;
    g_cube_vtbl.GetCubeMapSurface = cube_GetCubeMapSurface;
    g_cube_vtbl.LockRect = cube_LockRect;

    gstub_fill_IDirect3DVolumeTexture9( &g_voltex_vtbl );
    g_voltex_vtbl.QueryInterface = (void *)simple_QueryInterface;
    g_voltex_vtbl.AddRef = (void *)simple_AddRef;
    g_voltex_vtbl.Release = (void *)simple_Release;
    g_voltex_vtbl.GetLevelCount = (void *)simple_GetLevelCount;
    g_voltex_vtbl.GetLevelDesc = voltex_GetLevelDesc;
    g_voltex_vtbl.LockBox = voltex_LockBox;

    gstub_fill_IDirect3DDevice9( &g_device_vtbl );
    g_device_vtbl.QueryInterface = dev_QueryInterface;
    g_device_vtbl.AddRef = dev_AddRef;
    g_device_vtbl.Release = dev_Release;
    g_device_vtbl.TestCooperativeLevel = dev_TestCooperativeLevel;
    g_device_vtbl.GetAvailableTextureMem = dev_GetAvailableTextureMem;
    g_device_vtbl.GetDirect3D = dev_GetDirect3D;
    g_device_vtbl.GetDeviceCaps = dev_GetDeviceCaps;
    g_device_vtbl.GetDisplayMode = dev_GetDisplayMode;
    g_device_vtbl.GetCreationParameters = dev_GetCreationParameters;
    g_device_vtbl.GetSwapChain = dev_GetSwapChain;
    g_device_vtbl.GetNumberOfSwapChains = dev_GetNumberOfSwapChains;
    g_device_vtbl.Reset = dev_Reset;
    g_device_vtbl.Present = dev_Present;
    g_device_vtbl.GetBackBuffer = dev_GetBackBuffer;
    g_device_vtbl.CreateTexture = dev_CreateTexture;
    g_device_vtbl.CreateVolumeTexture = dev_CreateVolumeTexture;
    g_device_vtbl.CreateCubeTexture = dev_CreateCubeTexture;
    g_device_vtbl.CreateVertexBuffer = dev_CreateVertexBuffer;
    g_device_vtbl.CreateIndexBuffer = dev_CreateIndexBuffer;
    g_device_vtbl.CreateRenderTarget = dev_CreateRenderTarget;
    g_device_vtbl.CreateDepthStencilSurface = dev_CreateDepthStencilSurface;
    g_device_vtbl.UpdateSurface = dev_UpdateSurface;
    g_device_vtbl.StretchRect = dev_StretchRect;
    g_device_vtbl.CreateOffscreenPlainSurface = dev_CreateOffscreenPlainSurface;
    g_device_vtbl.SetRenderTarget = dev_SetRenderTarget;
    g_device_vtbl.GetRenderTarget = dev_GetRenderTarget;
    g_device_vtbl.SetDepthStencilSurface = dev_SetDepthStencilSurface;
    g_device_vtbl.GetDepthStencilSurface = dev_GetDepthStencilSurface;
    g_device_vtbl.BeginScene = dev_BeginScene;
    g_device_vtbl.EndScene = dev_EndScene;
    g_device_vtbl.Clear = dev_Clear;
    g_device_vtbl.SetTransform = dev_SetTransform;
    g_device_vtbl.GetTransform = dev_GetTransform;
    g_device_vtbl.SetViewport = dev_SetViewport;
    g_device_vtbl.GetViewport = dev_GetViewport;
    g_device_vtbl.SetMaterial = dev_SetMaterial;
    g_device_vtbl.GetMaterial = dev_GetMaterial;
    g_device_vtbl.SetRenderState = dev_SetRenderState;
    g_device_vtbl.GetRenderState = dev_GetRenderState;
    g_device_vtbl.CreateStateBlock = dev_CreateStateBlock;
    g_device_vtbl.BeginStateBlock = dev_BeginStateBlock;
    g_device_vtbl.EndStateBlock = dev_EndStateBlock;
    g_device_vtbl.SetTexture = dev_SetTexture;
    g_device_vtbl.GetTexture = dev_GetTexture;
    g_device_vtbl.SetTextureStageState = dev_SetTextureStageState;
    g_device_vtbl.GetTextureStageState = dev_GetTextureStageState;
    g_device_vtbl.SetSamplerState = dev_SetSamplerState;
    g_device_vtbl.GetSamplerState = dev_GetSamplerState;
    g_device_vtbl.SetScissorRect = dev_SetScissorRect;
    g_device_vtbl.GetScissorRect = dev_GetScissorRect;
    g_device_vtbl.DrawPrimitive = dev_DrawPrimitive;
    g_device_vtbl.DrawIndexedPrimitive = dev_DrawIndexedPrimitive;
    g_device_vtbl.DrawPrimitiveUP = dev_DrawPrimitiveUP;
    g_device_vtbl.DrawIndexedPrimitiveUP = dev_DrawIndexedPrimitiveUP;
    g_device_vtbl.CreateVertexDeclaration = dev_CreateVertexDeclaration;
    g_device_vtbl.SetVertexDeclaration = dev_SetVertexDeclaration;
    g_device_vtbl.GetVertexDeclaration = dev_GetVertexDeclaration;
    g_device_vtbl.SetFVF = dev_SetFVF;
    g_device_vtbl.GetFVF = dev_GetFVF;
    g_device_vtbl.SetStreamSource = dev_SetStreamSource;
    g_device_vtbl.GetStreamSource = dev_GetStreamSource;
    g_device_vtbl.SetIndices = dev_SetIndices;
    g_device_vtbl.GetIndices = dev_GetIndices;
    g_device_vtbl.CreateVertexShader = dev_CreateVertexShader;
    g_device_vtbl.SetVertexShader = dev_SetVertexShader;
    g_device_vtbl.GetVertexShader = dev_GetVertexShader;
    g_device_vtbl.SetVertexShaderConstantF = dev_SetVertexShaderConstantF;
    g_device_vtbl.CreatePixelShader = dev_CreatePixelShader;
    g_device_vtbl.SetPixelShader = dev_SetPixelShader;
    g_device_vtbl.GetPixelShader = dev_GetPixelShader;
    g_device_vtbl.SetPixelShaderConstantF = dev_SetPixelShaderConstantF;
    g_device_vtbl.CreateQuery = dev_CreateQuery;
}

/* --- IDirect3D9 --- */

static HRESULT WINAPI d3d9_QueryInterface( IDirect3D9 *iface, REFIID riid, void **out )
{
    struct d3d9_deko_obj *o = (struct d3d9_deko_obj *)iface;
    if (!out) return E_POINTER;
    if (IsEqualGUID( riid, &IID_IUnknown ) || IsEqualGUID( riid, &IID_IDirect3D9 ))
    {
        InterlockedIncrement( &o->refcount );
        *out = o;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI d3d9_AddRef( IDirect3D9 *iface )
{
    struct d3d9_deko_obj *o = (struct d3d9_deko_obj *)iface;
    return (ULONG)InterlockedIncrement( &o->refcount );
}

static ULONG WINAPI d3d9_Release( IDirect3D9 *iface )
{
    struct d3d9_deko_obj *o = (struct d3d9_deko_obj *)iface;
    LONG ref = InterlockedDecrement( &o->refcount );
    if (!ref) free( o );
    return (ULONG)ref;
}

static HRESULT WINAPI d3d9_RegisterSoftwareDevice( IDirect3D9 *iface, void *fn )
{ (void)iface; (void)fn; return D3D_OK; }

static UINT WINAPI d3d9_GetAdapterCount( IDirect3D9 *iface ) { (void)iface; return 1; }

static HRESULT WINAPI d3d9_GetAdapterIdentifier( IDirect3D9 *iface, UINT adapter, DWORD flags,
                                                 D3DADAPTER_IDENTIFIER9 *id )
{
    struct d3d9_deko_obj *o = (struct d3d9_deko_obj *)iface;
    (void)flags;
    if (adapter != 0 || !id) return D3DERR_INVALIDCALL;
    memset( id, 0, sizeof(*id) );
    snprintf( id->Driver, sizeof(id->Driver), "d3d9_deko3d.dll" );
    snprintf( id->Description, sizeof(id->Description), "%s",
              o->caps.adapter_name[0] ? o->caps.adapter_name : "NVIDIA Tegra X1 (Deko3D)" );
    snprintf( id->DeviceName, sizeof(id->DeviceName), "\\\\.\\DISPLAY1" );
    id->VendorId = 0x10DE;
    id->DeviceId = 0x0FA0;
    return D3D_OK;
}

static const struct { UINT w; UINT h; } g_display_modes[] = {
    { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 720 }
};

static UINT WINAPI d3d9_GetAdapterModeCount( IDirect3D9 *iface, UINT adapter, D3DFORMAT fmt )
{ (void)iface; (void)fmt; return adapter == 0 ? (UINT)(sizeof(g_display_modes) / sizeof(g_display_modes[0])) : 0; }

static HRESULT WINAPI d3d9_EnumAdapterModes( IDirect3D9 *iface, UINT adapter, D3DFORMAT fmt,
                                             UINT mode, D3DDISPLAYMODE *out )
{
    (void)iface;
    if (adapter != 0 || !out || mode >= (UINT)(sizeof(g_display_modes) / sizeof(g_display_modes[0])))
        return D3DERR_INVALIDCALL;
    out->Width = g_display_modes[mode].w;
    out->Height = g_display_modes[mode].h;
    out->RefreshRate = 60;
    out->Format = fmt ? fmt : D3DFMT_X8R8G8B8;
    return D3D_OK;
}

static HRESULT WINAPI d3d9_GetAdapterDisplayMode( IDirect3D9 *iface, UINT adapter, D3DDISPLAYMODE *out )
{
    return d3d9_EnumAdapterModes( iface, adapter, D3DFMT_X8R8G8B8, 3, out );
}

static HRESULT WINAPI d3d9_CheckDeviceType( IDirect3D9 *i, UINT a, D3DDEVTYPE t, D3DFORMAT f1, D3DFORMAT f2, BOOL w )
{ (void)i; (void)a; (void)t; (void)f1; (void)f2; (void)w; return D3D_OK; }

static HRESULT WINAPI d3d9_CheckDeviceFormat( IDirect3D9 *i, UINT a, D3DDEVTYPE t, D3DFORMAT af, DWORD u, D3DRESOURCETYPE rt, D3DFORMAT cf )
{ (void)i; (void)a; (void)t; (void)af; (void)u; (void)rt; (void)cf; return D3D_OK; }

static HRESULT WINAPI d3d9_CheckDeviceMultiSampleType( IDirect3D9 *i, UINT a, D3DDEVTYPE t, D3DFORMAT f, BOOL w, D3DMULTISAMPLE_TYPE m, DWORD *q )
{ (void)i; (void)a; (void)t; (void)f; (void)w; (void)m; if (q) *q = 1; return D3D_OK; }

static HRESULT WINAPI d3d9_CheckDepthStencilMatch( IDirect3D9 *i, UINT a, D3DDEVTYPE t, D3DFORMAT af, D3DFORMAT rtf, D3DFORMAT dsf )
{ (void)i; (void)a; (void)t; (void)af; (void)rtf; (void)dsf; return D3D_OK; }

static HRESULT WINAPI d3d9_CheckDeviceFormatConversion( IDirect3D9 *i, UINT a, D3DDEVTYPE t, D3DFORMAT sf, D3DFORMAT tf )
{ (void)i; (void)a; (void)t; (void)sf; (void)tf; return D3D_OK; }

static HRESULT WINAPI d3d9_GetDeviceCaps( IDirect3D9 *iface, UINT adapter, D3DDEVTYPE type, D3DCAPS9 *caps )
{
    (void)iface; (void)type;
    if (adapter != 0 || !caps) return D3DERR_INVALIDCALL;
    fill_caps( caps );
    return D3D_OK;
}

static HMONITOR WINAPI d3d9_GetAdapterMonitor( IDirect3D9 *iface, UINT adapter )
{ (void)iface; (void)adapter; return (HMONITOR)(uintptr_t)1; }

static HRESULT WINAPI d3d9_CreateDevice( IDirect3D9 *iface, UINT adapter, D3DDEVTYPE type, HWND focus,
                                         DWORD flags, D3DPRESENT_PARAMETERS *pp, IDirect3DDevice9 **out )
{
    struct nx_deko3d_create_device_params params;
    struct d3d9_deko_device *dev;

    (void)type;
    if (adapter != 0 || !pp || !out) return D3DERR_INVALIDCALL;
    memset( &params, 0, sizeof(params) );
    params.width = pp->BackBufferWidth ? pp->BackBufferWidth : 1280;
    params.height = pp->BackBufferHeight ? pp->BackBufferHeight : 720;
    params.format = (uint32_t)pp->BackBufferFormat;
    params.windowed = pp->Windowed ? 1 : 0;
    params.vsync = pp->PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE ? 1 : 0;
    if (deko3d_call( nx_deko3d_create_device, &params ) != 0 || !params.device_id)
        return D3DERR_NOTAVAILABLE;

    dev = calloc( 1, sizeof(*dev) );
    if (!dev) return E_OUTOFMEMORY;
    dev->lpVtbl = &g_device_vtbl;
    dev->refcount = 1;
    dev->parent = iface;
    IDirect3D9_AddRef( iface );
    dev->focus_wnd = focus;
    dev->behavior_flags = flags;
    dev->device_id = params.device_id;
    dev->pp = *pp;
    dev->pp.BackBufferWidth = params.width;
    dev->pp.BackBufferHeight = params.height;
    if (!dev->pp.BackBufferCount) dev->pp.BackBufferCount = 1;
    dev->scissor.right = (LONG)params.width;
    dev->scissor.bottom = (LONG)params.height;
    {
        unsigned int i;
        for (i = 0; i < 512; i++)
        {
            dev->transforms[i]._11 = dev->transforms[i]._22 = 1.0f;
            dev->transforms[i]._33 = dev->transforms[i]._44 = 1.0f;
        }
    }
    dev->width = params.width;
    dev->height = params.height;
    dev->viewport.X = 0;
    dev->viewport.Y = 0;
    dev->viewport.Width = params.width;
    dev->viewport.Height = params.height;
    dev->viewport.MinZ = 0.0f;
    dev->viewport.MaxZ = 1.0f;
    dev->backbuffer = create_surface_obj( params.width, params.height, D3DFMT_A8R8G8B8, D3DUSAGE_RENDERTARGET, D3DPOOL_DEFAULT );
    dev->depth_stencil = create_surface_obj( params.width, params.height, D3DFMT_D24S8, D3DUSAGE_DEPTHSTENCIL, D3DPOOL_DEFAULT );
    dev->rt[0] = dev->backbuffer;
    *out = (IDirect3DDevice9 *)dev;
    return D3D_OK;
}

static IDirect3D9Vtbl g_d3d9_vtbl =
{
    d3d9_QueryInterface,
    d3d9_AddRef,
    d3d9_Release,
    d3d9_RegisterSoftwareDevice,
    d3d9_GetAdapterCount,
    d3d9_GetAdapterIdentifier,
    d3d9_GetAdapterModeCount,
    d3d9_EnumAdapterModes,
    d3d9_GetAdapterDisplayMode,
    d3d9_CheckDeviceType,
    d3d9_CheckDeviceFormat,
    d3d9_CheckDeviceMultiSampleType,
    d3d9_CheckDepthStencilMatch,
    d3d9_CheckDeviceFormatConversion,
    d3d9_GetDeviceCaps,
    d3d9_GetAdapterMonitor,
    d3d9_CreateDevice,
};

IDirect3D9 *WINAPI Direct3DCreate9( UINT sdk_version )
{
    struct d3d9_deko_obj *obj;
    (void)sdk_version;
    obj = calloc( 1, sizeof(*obj) );
    if (!obj) return NULL;
    obj->lpVtbl = &g_d3d9_vtbl;
    obj->refcount = 1;
    deko3d_call( nx_deko3d_query_caps, &obj->caps );
    return (IDirect3D9 *)obj;
}

HRESULT WINAPI Direct3DCreate9Ex( UINT sdk_version, IDirect3D9Ex **out )
{
    (void)sdk_version;
    if (!out) return D3DERR_INVALIDCALL;
    /* IDirect3D9Ex is not implemented; returning a plain IDirect3D9 here would
     * leave the Ex vtable slots pointing past the end of the table. */
    *out = NULL;
    return D3DERR_NOTAVAILABLE;
}

int WINAPI D3DPERF_BeginEvent( D3DCOLOR col, LPCWSTR name ) { (void)col; (void)name; return 0; }
int WINAPI D3DPERF_EndEvent( void ) { return 0; }
void WINAPI D3DPERF_SetMarker( D3DCOLOR col, LPCWSTR name ) { (void)col; (void)name; }
void WINAPI D3DPERF_SetRegion( D3DCOLOR col, LPCWSTR name ) { (void)col; (void)name; }
BOOL WINAPI D3DPERF_QueryRepeatFrame( void ) { return FALSE; }
void WINAPI D3DPERF_SetOptions( DWORD opts ) { (void)opts; }
DWORD WINAPI D3DPERF_GetStatus( void ) { return 0; }

BOOL WINAPI DllMain( HINSTANCE hinst, DWORD reason, void *reserved )
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls( hinst );
        init_surface_vtbl();
        init_vdecl_vtbl();
        init_query_vtbl();
        init_buffer_vtbls();
        init_texture_vtbl();
        init_device_vtbl();
        deko3d_unix_init( hinst );
    }
    return TRUE;
}
