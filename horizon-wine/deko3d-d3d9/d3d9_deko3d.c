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

struct d3d9_deko_device
{
    IDirect3DDevice9Vtbl *lpVtbl;
    LONG refcount;
    IDirect3D9 *parent;
    uint32_t device_id;
    uint32_t width;
    uint32_t height;
    struct d3d9_deko_shader *vs;
    struct d3d9_deko_shader *ps;
};

struct d3d9_deko_obj
{
    IDirect3D9Vtbl *lpVtbl;
    LONG refcount;
    struct nx_deko3d_caps_params caps;
};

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

static HRESULT WINAPI deko_buf_stub_ok( void *iface ) { (void)iface; return D3D_OK; }

static IDirect3DVertexBuffer9Vtbl g_vb_vtbl;
static IDirect3DIndexBuffer9Vtbl g_ib_vtbl;

static void init_buffer_vtbls( void )
{
    void **vslots = (void **)&g_vb_vtbl;
    void **islots = (void **)&g_ib_vtbl;
    size_t i;

    for (i = 0; i < sizeof(g_vb_vtbl) / sizeof(void *); i++) vslots[i] = (void *)deko_buf_stub_ok;
    for (i = 0; i < sizeof(g_ib_vtbl) / sizeof(void *); i++) islots[i] = (void *)deko_buf_stub_ok;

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

static HRESULT WINAPI deko_tex_LockRect( IDirect3DTexture9 *iface, UINT level, D3DLOCKED_RECT *locked,
                                         const RECT *rect, DWORD flags )
{
    struct d3d9_deko_texture *t = (struct d3d9_deko_texture *)iface;
    (void)rect; (void)flags;
    if (!locked) return D3DERR_INVALIDCALL;
    t->locked_level = level;
    locked->Pitch = (INT)t->pitch;
    locked->pBits = t->staging;
    return D3D_OK;
}

static HRESULT WINAPI deko_tex_UnlockRect( IDirect3DTexture9 *iface, UINT level )
{
    struct d3d9_deko_texture *t = (struct d3d9_deko_texture *)iface;
    struct nx_deko3d_update_texture_params params = {
        t->device_id, t->texture_id, level, t->pitch, (uint32_t)t->staging_size,
        (uint64_t)(uintptr_t)t->staging
    };
    deko3d_call( nx_deko3d_update_texture, &params );
    return D3D_OK;
}

static IDirect3DTexture9Vtbl g_tex_vtbl;

static void init_texture_vtbl( void )
{
    void **slots = (void **)&g_tex_vtbl;
    size_t i;
    for (i = 0; i < sizeof(g_tex_vtbl) / sizeof(void *); i++) slots[i] = (void *)deko_buf_stub_ok;
    g_tex_vtbl.QueryInterface = deko_tex_QueryInterface;
    g_tex_vtbl.AddRef = deko_tex_AddRef;
    g_tex_vtbl.Release = deko_tex_Release;
    g_tex_vtbl.LockRect = deko_tex_LockRect;
    g_tex_vtbl.UnlockRect = deko_tex_UnlockRect;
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

static HRESULT WINAPI dev_Present( IDirect3DDevice9 *iface, const RECT *src, const RECT *dst,
                                   HWND wnd, const RGNDATA *dirty )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct nx_deko3d_present_params params = { d->device_id, 0 };
    (void)src; (void)dst; (void)wnd; (void)dirty;
    return deko3d_call( nx_deko3d_present, &params ) == 0 ? D3D_OK : D3DERR_DEVICELOST;
}

static HRESULT WINAPI dev_CreateTexture( IDirect3DDevice9 *iface, UINT w, UINT h, UINT levels,
                                         DWORD usage, D3DFORMAT format, D3DPOOL pool,
                                         IDirect3DTexture9 **out, HANDLE *shared )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct nx_deko3d_create_texture_params params = { d->device_id, w, h, levels, (uint32_t)format, usage, 0 };
    struct d3d9_deko_texture *tex;
    size_t staging_size;

    (void)pool; (void)shared;
    if (!w || !h || !out) return D3DERR_INVALIDCALL;
    if (deko3d_call( nx_deko3d_create_texture, &params ) != 0 || !params.texture_id)
        return D3DERR_OUTOFVIDEOMEMORY;
    staging_size = (size_t)w * (size_t)h * 4u;
    tex = calloc( 1, sizeof(*tex) );
    if (!tex || !(tex->staging = calloc( 1, staging_size )))
    {
        free( tex );
        return E_OUTOFMEMORY;
    }
    tex->lpVtbl = &g_tex_vtbl;
    tex->refcount = 1;
    tex->device_id = d->device_id;
    tex->texture_id = params.texture_id;
    tex->width = w;
    tex->height = h;
    tex->levels = levels ? levels : 1;
    tex->format = (uint32_t)format;
    tex->pitch = w * 4u;
    tex->staging_size = staging_size;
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
    params.device_id = d->device_id;
    params.x = vp->X;
    params.y = vp->Y;
    params.width = vp->Width;
    params.height = vp->Height;
    params.min_z = vp->MinZ;
    params.max_z = vp->MaxZ;
    return deko3d_call( nx_deko3d_set_viewport, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI dev_SetRenderState( IDirect3DDevice9 *iface, D3DRENDERSTATETYPE state, DWORD value )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct nx_deko3d_render_state_params params = { d->device_id, (uint32_t)state, (uint32_t)value };
    return deko3d_call( nx_deko3d_set_render_state, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI dev_SetTexture( IDirect3DDevice9 *iface, DWORD stage, IDirect3DBaseTexture9 *tex )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct d3d9_deko_texture *t = (struct d3d9_deko_texture *)tex;
    struct nx_deko3d_bind_texture_params params = { d->device_id, stage, t ? t->texture_id : 0 };
    return deko3d_call( nx_deko3d_set_texture, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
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

static HRESULT WINAPI dev_SetStreamSource( IDirect3DDevice9 *iface, UINT stream,
                                           IDirect3DVertexBuffer9 *vb, UINT offset, UINT stride )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct d3d9_deko_buffer *b = (struct d3d9_deko_buffer *)vb;
    struct nx_deko3d_bind_stream_params params = { d->device_id, stream, b ? b->buffer_id : 0, offset, stride };
    return deko3d_call( nx_deko3d_set_stream_source, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI dev_SetIndices( IDirect3DDevice9 *iface, IDirect3DIndexBuffer9 *ib )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct d3d9_deko_buffer *b = (struct d3d9_deko_buffer *)ib;
    struct nx_deko3d_bind_indices_params params = { d->device_id, b ? b->buffer_id : 0 };
    return deko3d_call( nx_deko3d_set_indices, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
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

static HRESULT WINAPI dev_SetPixelShaderConstantF( IDirect3DDevice9 *iface, UINT start,
                                                   const float *data, UINT count )
{
    struct d3d9_deko_device *d = (struct d3d9_deko_device *)iface;
    struct nx_deko3d_shader_constants_params params = {
        d->device_id, NX_DEKO3D_STAGE_PIXEL, start, count, (uint64_t)(uintptr_t)data
    };
    return deko3d_call( nx_deko3d_set_shader_constants, &params ) == 0 ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI dev_stub_ok( IDirect3DDevice9 *iface ) { (void)iface; return D3D_OK; }

static IDirect3DDevice9Vtbl g_device_vtbl;

static void init_device_vtbl( void )
{
    void **slots = (void **)&g_device_vtbl;
    size_t i, count = sizeof(g_device_vtbl) / sizeof(void *);

    for (i = 0; i < count; i++) slots[i] = (void *)dev_stub_ok;
    g_device_vtbl.QueryInterface = dev_QueryInterface;
    g_device_vtbl.AddRef = dev_AddRef;
    g_device_vtbl.Release = dev_Release;
    g_device_vtbl.TestCooperativeLevel = dev_TestCooperativeLevel;
    g_device_vtbl.GetAvailableTextureMem = dev_GetAvailableTextureMem;
    g_device_vtbl.GetDirect3D = dev_GetDirect3D;
    g_device_vtbl.Present = dev_Present;
    g_device_vtbl.CreateTexture = dev_CreateTexture;
    g_device_vtbl.CreateVertexBuffer = dev_CreateVertexBuffer;
    g_device_vtbl.CreateIndexBuffer = dev_CreateIndexBuffer;
    g_device_vtbl.BeginScene = dev_BeginScene;
    g_device_vtbl.EndScene = dev_EndScene;
    g_device_vtbl.Clear = dev_Clear;
    g_device_vtbl.SetViewport = dev_SetViewport;
    g_device_vtbl.SetRenderState = dev_SetRenderState;
    g_device_vtbl.SetTexture = dev_SetTexture;
    g_device_vtbl.DrawPrimitive = dev_DrawPrimitive;
    g_device_vtbl.DrawIndexedPrimitive = dev_DrawIndexedPrimitive;
    g_device_vtbl.SetStreamSource = dev_SetStreamSource;
    g_device_vtbl.SetIndices = dev_SetIndices;
    g_device_vtbl.CreateVertexShader = dev_CreateVertexShader;
    g_device_vtbl.SetVertexShader = dev_SetVertexShader;
    g_device_vtbl.SetVertexShaderConstantF = dev_SetVertexShaderConstantF;
    g_device_vtbl.CreatePixelShader = dev_CreatePixelShader;
    g_device_vtbl.SetPixelShader = dev_SetPixelShader;
    g_device_vtbl.SetPixelShaderConstantF = dev_SetPixelShaderConstantF;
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

static UINT WINAPI d3d9_GetAdapterModeCount( IDirect3D9 *iface, UINT adapter, D3DFORMAT fmt )
{ (void)iface; (void)fmt; return adapter == 0 ? 1 : 0; }

static HRESULT WINAPI d3d9_EnumAdapterModes( IDirect3D9 *iface, UINT adapter, D3DFORMAT fmt,
                                             UINT mode, D3DDISPLAYMODE *out )
{
    (void)iface;
    if (adapter != 0 || mode != 0 || !out) return D3DERR_INVALIDCALL;
    out->Width = 1280;
    out->Height = 720;
    out->RefreshRate = 60;
    out->Format = fmt ? fmt : D3DFMT_X8R8G8B8;
    return D3D_OK;
}

static HRESULT WINAPI d3d9_GetAdapterDisplayMode( IDirect3D9 *iface, UINT adapter, D3DDISPLAYMODE *out )
{
    return d3d9_EnumAdapterModes( iface, adapter, D3DFMT_X8R8G8B8, 0, out );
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
    memset( caps, 0, sizeof(*caps) );
    caps->DeviceType = D3DDEVTYPE_HAL;
    caps->AdapterOrdinal = 0;
    caps->MaxTextureWidth = 8192;
    caps->MaxTextureHeight = 8192;
    caps->MaxStreams = 16;
    caps->MaxPrimitiveCount = 0x00FFFFFF;
    caps->MaxVertexIndex = 0x00FFFFFF;
    caps->VertexShaderVersion = D3DVS_VERSION( 3, 0 );
    caps->PixelShaderVersion = D3DPS_VERSION( 3, 0 );
    caps->NumSimultaneousRTs = 4;
    return D3D_OK;
}

static HMONITOR WINAPI d3d9_GetAdapterMonitor( IDirect3D9 *iface, UINT adapter )
{ (void)iface; (void)adapter; return (HMONITOR)(uintptr_t)1; }

static HRESULT WINAPI d3d9_CreateDevice( IDirect3D9 *iface, UINT adapter, D3DDEVTYPE type, HWND focus,
                                         DWORD flags, D3DPRESENT_PARAMETERS *pp, IDirect3DDevice9 **out )
{
    struct nx_deko3d_create_device_params params;
    struct d3d9_deko_device *dev;

    (void)type; (void)focus; (void)flags;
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
    dev->device_id = params.device_id;
    dev->width = params.width;
    dev->height = params.height;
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
    if (!out) return D3DERR_INVALIDCALL;
    *out = (IDirect3D9Ex *)Direct3DCreate9( sdk_version );
    return *out ? D3D_OK : D3DERR_NOTAVAILABLE;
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
        init_buffer_vtbls();
        init_texture_vtbl();
        init_device_vtbl();
        deko3d_unix_init( hinst );
    }
    return TRUE;
}
