/*
 * Winlator-style multi-window Windows Desktop shell for Autorun.
 *
 * Manages multiple concurrent windows (File Explorer, Notepad, Properties,
 * Run, System Info), right-click context menus, real PE .exe icons, Windows
 * .lnk shortcut discovery, file copy/cut/paste/rename/delete, and direct
 * .exe / .msi / Wine tool launching with child-process handoff support.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "launcher_desktop.h"
#include "launcher_image.h"
#include "launcher_pe.h"
#include "launcher_settings.h"

#define SCREEN_W           1280
#define SCREEN_H           720
#define TASKBAR_H          44
#define DESK_H             (SCREEN_H - TASKBAR_H)
#define TITLEBAR_H         30
#define TOOLBAR_H          34
#define ADDRBAR_H          30
#define STATUSBAR_H        24

#define ICON_CELL_W        108
#define ICON_CELL_H        104
#define ICON_PAD_X         16
#define ICON_PAD_Y         14
#define ICON_MAX           96
#define ICON_CACHE_MAX     48

#define WIN_MAX            8
#define WIN_MIN_W          380
#define WIN_MIN_H          240
#define FS_MAX_ENTRIES     320
#define NOTEPAD_MAX_LINES  512
#define LNK_MAX            48
#define CTX_MAX_ITEMS      16
#define DBLCLICK_MS        480
#define LONGPRESS_MS       520

/* Classic Winlator / Windows 2000 high-contrast palette. */
static const SDL_Color COL_WALL_TOP    = { 0, 123, 128, 255 };
static const SDL_Color COL_WALL_BOT    = { 0,  86,  92, 255 };
static const SDL_Color COL_FACE        = { 212, 208, 200, 255 };
static const SDL_Color COL_FACE_ALT    = { 226, 223, 216, 255 };
static const SDL_Color COL_HILITE      = { 255, 255, 255, 255 };
static const SDL_Color COL_LIGHT       = { 236, 233, 226, 255 };
static const SDL_Color COL_SHADOW      = { 128, 128, 128, 255 };
static const SDL_Color COL_DARK        = {  64,  64,  64, 255 };
static const SDL_Color COL_TITLE_L     = {  10,  36, 106, 255 };
static const SDL_Color COL_TITLE_R     = {  58, 110, 165, 255 };
static const SDL_Color COL_INACT_L     = { 112, 118, 128, 255 };
static const SDL_Color COL_INACT_R     = { 156, 162, 170, 255 };
static const SDL_Color COL_SEL         = {  10,  36, 106, 255 };
static const SDL_Color COL_SEL_SOFT    = {  10,  36, 106, 165 };
static const SDL_Color COL_INK         = {  16,  20,  26, 255 };
static const SDL_Color COL_INK_DIM     = {  88,  92, 100, 255 };
static const SDL_Color COL_WHITE       = { 255, 255, 255, 255 };
static const SDL_Color COL_LIST_BG     = { 255, 255, 255, 255 };
static const SDL_Color COL_LIST_ALT    = { 245, 247, 250, 255 };
static const SDL_Color COL_FOLDER_Y    = { 238, 196,  72, 255 };
static const SDL_Color COL_FOLDER_D    = { 176, 134,  28, 255 };
static const SDL_Color COL_EXE_B       = {  38, 102, 178, 255 };
static const SDL_Color COL_MSI_G       = {  36, 132,  82, 255 };
static const SDL_Color COL_CLOSE_R     = { 184,  48,  48, 255 };
static const SDL_Color COL_TEXT_SHAD   = {   0,  34,  38, 220 };

enum icon_kind
{
    ICON_COMPUTER,
    ICON_DRIVE_C,
    ICON_EXPLORER,
    ICON_CONTROL,
    ICON_GAME,
    ICON_LNK,
};

struct lnk_entry
{
    char title[128];
    char lnk_path[512];
    char target_path[512];
    char dos_target[256];
    char args[256];
    char cwd[256];
};

struct desktop_icon
{
    enum icon_kind kind;
    int ref_index;      /* game index for ICON_GAME, lnk index for ICON_LNK */
    char label[128];
    char path[512];
    int x, y;
};

struct pe_icon_slot
{
    char path[512];
    SDL_Texture *tex;
    int w, h;
    int failed;
    unsigned int use;
};

struct fs_entry
{
    char name[128];
    char path[512];
    int is_dir;
    int is_drive;
    int is_exe;
    int is_msi;
    int is_lnk;
    int is_text;
    unsigned long long size;
};

enum win_kind
{
    WIN_EXPLORER = 0,
    WIN_NOTEPAD,
    WIN_PROPERTIES,
    WIN_RUN,
    WIN_SYSINFO,
};

struct win_explorer
{
    char dir[512];
    struct fs_entry *entries;
    int count;
    int sel;
    int scroll;
    char history[16][512];
    int hist_len;
    int hist_pos;
    Uint32 last_click_ms;
    int last_click_idx;
};

struct win_notepad
{
    char path[512];
    char **lines;
    int count;
    int cap;
    int sel;
    int scroll;
    int modified;
};

struct win_props
{
    char title[128];
    char path[512];
    char dos[256];
    char type_str[64];
    char arch_str[32];
    char size_str[48];
    char args[256];
    char cwd[256];
    int is_dir;
    int is_exe;
    int is_msi;
    int is_lnk;
    int game_index;
};

struct win_run
{
    char path[512];
    char args[256];
    int installer_mode;
    int windowed_mode;
};

struct desk_win
{
    int active;
    int id;
    enum win_kind kind;
    int minimized;
    int maximized;
    SDL_Rect rect;
    SDL_Rect saved_rect;
    char title[128];
    struct win_explorer ex;
    struct win_notepad np;
    struct win_props pr;
    struct win_run rn;
};

enum ctx_action
{
    ACT_NONE = 0,
    ACT_SEP,
    ACT_DESK_NEW_FOLDER,
    ACT_DESK_EXPLORER,
    ACT_DESK_NOTEPAD,
    ACT_DESK_RUN,
    ACT_DESK_WINE_EXPLORER,
    ACT_DESK_WINECFG,
    ACT_DESK_REFRESH,
    ACT_DESK_SORT,
    ACT_DESK_SYSINFO,
    ACT_DESK_SETTINGS,
    ACT_ICON_OPEN,
    ACT_ICON_RUN_INSTALLER,
    ACT_ICON_OPTIONS,
    ACT_ICON_ADD_LIB,
    ACT_ICON_RENAME,
    ACT_ICON_REMOVE_LIB,
    ACT_ICON_DELETE_LNK,
    ACT_ICON_OPEN_LOC,
    ACT_ICON_PROPS,
    ACT_FS_OPEN,
    ACT_FS_OPEN_NEW_WIN,
    ACT_FS_RUN_INSTALLER,
    ACT_FS_RUN_WINDOWED,
    ACT_FS_MSI_INSTALL,
    ACT_FS_MSI_UNINSTALL,
    ACT_FS_EDIT_NOTEPAD,
    ACT_FS_WINE_NOTEPAD,
    ACT_FS_ADD_LIB,
    ACT_FS_CUT,
    ACT_FS_COPY,
    ACT_FS_PASTE,
    ACT_FS_NEW_FOLDER,
    ACT_FS_NEW_TEXT,
    ACT_FS_RENAME,
    ACT_FS_DELETE,
    ACT_FS_REFRESH,
    ACT_FS_PROPS,
};

struct ctx_menu_item
{
    char label[48];
    enum ctx_action action;
    int enabled;
};

struct ctx_menu
{
    int open;
    int x, y, w, h;
    int sel;
    int target_win;
    int target_idx;
    struct ctx_menu_item items[CTX_MAX_ITEMS];
    int count;
};

enum clip_mode { CLIP_NONE = 0, CLIP_COPY, CLIP_CUT };

struct fs_clipboard
{
    enum clip_mode mode;
    char path[512];
    char name[128];
    int is_dir;
};

enum start_item
{
    START_PROGRAMS = 0,
    START_WINTOOLS,
    START_EXPLORER,
    START_NOTEPAD,
    START_RUN,
    START_CONTROL,
    START_SYSINFO,
    START_LAUNCHER,
    START_SHUTDOWN,
    START_COUNT,
};

struct wine_tool_def
{
    const char *label;
    const char *exe;
    const char *args;
};

static const struct wine_tool_def wine_tools[] =
{
    { "Wine Explorer (explorer)",      "explorer.exe", NULL },
    { "Wine File Manager (winefile)",  "winefile.exe", NULL },
    { "Wine Config (winecfg)",         "winecfg.exe",  NULL },
    { "Registry Editor (regedit)",     "regedit.exe",  NULL },
    { "Command Prompt (cmd)",          "cmd.exe",      NULL },
    { "Task Manager (taskmgr)",        "taskmgr.exe",  NULL },
    { "Wine Notepad (notepad)",        "notepad.exe",  NULL },
    { "Wine Control Panel (control)",  "control.exe",  NULL },
};
#define WINE_TOOL_COUNT ((int)(sizeof(wine_tools) / sizeof(wine_tools[0])))

enum drag_kind { DRAG_NONE = 0, DRAG_WIN_MOVE, DRAG_WIN_RESIZE, DRAG_ICON };

struct desktop_state
{
    struct launcher_desktop_ctx *ctx;
    struct ui *ui;

    struct wine_nx_launcher_usb_volume usb[LAUNCHER_MAX_USB_VOLUMES];
    int usb_count;

    struct lnk_entry lnks[LNK_MAX];
    int lnk_count;

    struct desktop_icon icons[ICON_MAX];
    int icon_count;
    int icon_sel;
    Uint32 icon_click_ms;
    int icon_click_idx;

    struct pe_icon_slot pe_cache[ICON_CACHE_MAX];
    unsigned int pe_cache_use;

    struct desk_win wins[WIN_MAX];
    int z_order[WIN_MAX];
    int z_count;
    int next_win_id;
    int cascade_step;

    struct fs_clipboard clip;
    struct ctx_menu ctx_menu;

    int start_open;
    int start_sel;
    int sub_mode;       /* 0 = none, 1 = programs, 2 = wine tools */
    int sub_sel;
    int sub_scroll;

    float cur_x, cur_y;
    int pointer_mode;
    int prev_pointer_down;
    enum drag_kind drag_kind;
    int drag_target;
    int drag_off_x, drag_off_y;
    int drag_start_x, drag_start_y;
    int drag_moved;

    int touch_long_fired;
    Uint32 last_tick;
};


static int ascii_lower( int c )
{
    return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

static int strcasestr_ascii( const char *haystack, const char *needle )
{
    size_t nlen;

    if (!haystack || !needle || !needle[0]) return 0;
    nlen = strlen( needle );
    for (; *haystack; haystack++)
    {
        size_t i = 0;

        while (i < nlen && haystack[i] &&
               ascii_lower( (unsigned char)haystack[i] ) == ascii_lower( (unsigned char)needle[i] ))
            i++;
        if (i == nlen) return 1;
    }
    return 0;
}

static int has_ext( const char *name, const char *ext )
{
    size_t nlen = strlen( name ), elen = strlen( ext );

    return nlen >= elen && !strcasecmp( name + nlen - elen, ext );
}

static int is_text_ext( const char *name )
{
    return has_ext( name, ".txt" ) || has_ext( name, ".ini" ) || has_ext( name, ".cfg" ) ||
           has_ext( name, ".conf" ) || has_ext( name, ".log" ) || has_ext( name, ".bat" ) ||
           has_ext( name, ".cmd" ) || has_ext( name, ".reg" ) || has_ext( name, ".json" ) ||
           has_ext( name, ".xml" );
}

static int looks_like_installer( const char *path )
{
    const char *base = strrchr( path, '/' );

    base = base ? base + 1 : path;
    if (has_ext( base, ".tmp" ) || has_ext( base, ".msi" )) return 1;
    return strcasestr_ascii( base, "setup" ) || strcasestr_ascii( base, "install" ) ||
           strcasestr_ascii( base, "unins" ) || strcasestr_ascii( base, "redist" ) ||
           strcasestr_ascii( base, "dxsetup" ) || strcasestr_ascii( base, "oalinst" ) ||
           strcasestr_ascii( base, "physx" ) || strcasestr_ascii( base, "dotnet" ) ||
           strcasestr_ascii( base, "patch" ) || strcasestr_ascii( base, "update" ) ||
           strcasestr_ascii( base, "sfx" ) || strcasestr_ascii( base, "extract" );
}

static const char *path_base( const char *path )
{
    const char *s = strrchr( path, '/' );

    return s ? s + 1 : path;
}

static void path_dirname( const char *path, char *out, size_t size )
{
    const char *s = strrchr( path, '/' );
    size_t len;

    if (!s || s == path)
    {
        snprintf( out, size, "%s", path );
        return;
    }
    len = (size_t)(s - path);
    if (len >= size) len = size - 1;
    memcpy( out, path, len );
    out[len] = 0;
}

static int pt_in( int x, int y, SDL_Rect r )
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static int clamp_int( int v, int lo, int hi )
{
    return v < lo ? lo : v > hi ? hi : v;
}

static void format_size_bytes( unsigned long long bytes, char *out, size_t size )
{
    if (bytes >= 1024ull * 1024ull * 1024ull)
        snprintf( out, size, "%.1f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0) );
    else if (bytes >= 1024ull * 1024ull)
        snprintf( out, size, "%.1f MB", (double)bytes / (1024.0 * 1024.0) );
    else if (bytes >= 1024ull)
        snprintf( out, size, "%.1f KB", (double)bytes / 1024.0 );
    else
        snprintf( out, size, "%llu B", bytes );
}

static int path_exists( const char *path )
{
    struct stat st;

    return path && path[0] && !stat( path, &st );
}

static int path_is_dir( const char *path )
{
    struct stat st;

    return path && path[0] && !stat( path, &st ) && S_ISDIR( st.st_mode );
}

static void refresh_usb( struct desktop_state *d )
{
    d->usb_count = d->ctx->list_usb ? d->ctx->list_usb( d->usb, LAUNCHER_MAX_USB_VOLUMES ) : 0;
}

static void path_to_dos( const struct desktop_state *d, const char *path, char *dos, size_t size )
{
    size_t dc_len = strlen( d->ctx->drive_c );
    int i;

    if (!path || !path[0])
    {
        snprintf( dos, size, "My Computer" );
        return;
    }
    if (!strncasecmp( path, d->ctx->drive_c, dc_len ) &&
        (path[dc_len] == 0 || path[dc_len] == '/'))
    {
        snprintf( dos, size, "C:%s", path[dc_len] ? path + dc_len : "\\" );
    }
    else if (!strncasecmp( path, "sdmc:", 5 ))
    {
        snprintf( dos, size, "Z:%s", path[5] ? path + 5 : "\\" );
    }
    else
    {
        int matched = 0;

        for (i = 0; i < d->usb_count; i++)
        {
            size_t mlen = strlen( d->usb[i].path );
            while (mlen > 0 && d->usb[i].path[mlen - 1] == '/') mlen--;
            if (mlen > 0 && !strncasecmp( path, d->usb[i].path, mlen ))
            {
                snprintf( dos, size, "%c:%s", d->usb[i].drive, path[mlen] ? path + mlen : "\\" );
                matched = 1;
                break;
            }
        }
        if (!matched) snprintf( dos, size, "%s", path );
    }
    for (i = 0; dos[i]; i++)
        if (dos[i] == '/') dos[i] = '\\';
}

/* Convert a Windows DOS path (C:\..., Z:\..., D:\...) to native SD/USB path,
 * resolving case-insensitively on POSIX filesystems. */
static int dos_to_native_path( const struct desktop_state *d, const char *dos, char *out, size_t size )
{
    char drive, rest[512], cur[512];
    const char *base_root = NULL;
    char *p, *tok;
    int i;

    if (!dos || strlen( dos ) < 2 || dos[1] != ':') return 0;
    drive = (char)toupper( (unsigned char)dos[0] );
    if (drive == 'C') base_root = d->ctx->drive_c;
    else if (drive == 'Z') base_root = "sdmc:";
    else
    {
        for (i = 0; i < d->usb_count; i++)
            if (toupper( (unsigned char)d->usb[i].drive ) == drive)
            {
                base_root = d->usb[i].path;
                break;
            }
    }
    if (!base_root) return 0;

    snprintf( rest, sizeof(rest), "%s", dos + 2 );
    for (i = 0; rest[i]; i++)
        if (rest[i] == '\\') rest[i] = '/';

    snprintf( cur, sizeof(cur), "%s", base_root );
    p = rest;
    while (*p == '/') p++;
    while (*p)
    {
        char next[512];
        size_t clen;

        tok = p;
        while (*p && *p != '/') p++;
        if (*p == '/') *p++ = 0;
        while (*p == '/') p++;
        if (!tok[0] || !strcmp( tok, "." )) continue;

        clen = strlen( cur );
        if (clen > 0 && cur[clen - 1] == '/')
            snprintf( next, sizeof(next), "%s%s", cur, tok );
        else
            snprintf( next, sizeof(next), "%s/%s", cur, tok );

        if (path_exists( next ))
        {
            snprintf( cur, sizeof(cur), "%s", next );
            continue;
        }
        /* Case-insensitive directory lookup for POSIX host or case-sensitive mounts. */
        {
            DIR *dir = opendir( cur );
            struct dirent *de;
            int found = 0;

            if (dir)
            {
                while ((de = readdir( dir )))
                {
                    if (!strcasecmp( de->d_name, tok ))
                    {
                        if (clen > 0 && cur[clen - 1] == '/')
                            snprintf( next, sizeof(next), "%s%s", cur, de->d_name );
                        else
                            snprintf( next, sizeof(next), "%s/%s", cur, de->d_name );
                        snprintf( cur, sizeof(cur), "%s", next );
                        found = 1;
                        break;
                    }
                }
                closedir( dir );
            }
            if (!found) snprintf( cur, sizeof(cur), "%s", next );
        }
    }
    snprintf( out, size, "%s", cur );
    return 1;
}

/* Locate a bundled Wine tool under system32 (native ARM64) or syswow64 (x86). */
static int find_wine_tool( const struct desktop_state *d, const char *exe, int prefer_wow64,
                           char *out, size_t size )
{
    const char *first = prefer_wow64 ? "syswow64" : "system32";
    const char *second = prefer_wow64 ? "system32" : "syswow64";
    char candidate[512];

    snprintf( candidate, sizeof(candidate), "%s/windows/%s/%s", d->ctx->drive_c, first, exe );
    if (path_exists( candidate ))
    {
        snprintf( out, size, "%s", candidate );
        return 1;
    }
    snprintf( candidate, sizeof(candidate), "%s/windows/%s/%s", d->ctx->drive_c, second, exe );
    if (path_exists( candidate ))
    {
        snprintf( out, size, "%s", candidate );
        return 1;
    }
    return 0;
}


static void pe_icon_cache_clear( struct desktop_state *d )
{
    int i;

    for (i = 0; i < ICON_CACHE_MAX; i++)
    {
        if (d->pe_cache[i].tex) SDL_DestroyTexture( d->pe_cache[i].tex );
        memset( &d->pe_cache[i], 0, sizeof(d->pe_cache[i]) );
    }
}

static SDL_Texture *pe_icon_get( struct desktop_state *d, const char *path, int *out_w, int *out_h )
{
    int i, slot = -1;
    unsigned int oldest = ~0u;
    struct launcher_icon icon = {0};

    if (!path || !path[0]) return NULL;
    for (i = 0; i < ICON_CACHE_MAX; i++)
    {
        if (d->pe_cache[i].path[0] && !strcmp( d->pe_cache[i].path, path ))
        {
            d->pe_cache[i].use = ++d->pe_cache_use;
            if (out_w) *out_w = d->pe_cache[i].w;
            if (out_h) *out_h = d->pe_cache[i].h;
            return d->pe_cache[i].tex;
        }
        if (!d->pe_cache[i].path[0] && slot < 0) slot = i;
    }
    if (slot < 0)
    {
        for (i = 0; i < ICON_CACHE_MAX; i++)
            if (d->pe_cache[i].use < oldest)
            {
                oldest = d->pe_cache[i].use;
                slot = i;
            }
        if (d->pe_cache[slot].tex) SDL_DestroyTexture( d->pe_cache[slot].tex );
        memset( &d->pe_cache[slot], 0, sizeof(d->pe_cache[slot]) );
    }

    snprintf( d->pe_cache[slot].path, sizeof(d->pe_cache[slot].path), "%s", path );
    d->pe_cache[slot].use = ++d->pe_cache_use;
    d->pe_cache[slot].failed = 1;

    if (launcher_pe_describe( path, 48, &icon, NULL, 0 ))
    {
        if (icon.kind == LAUNCHER_ICON_PNG)
        {
            struct launcher_icon decoded = {0};
            if (launcher_image_decode( icon.data, icon.size, &decoded ))
            {
                launcher_icon_free( &icon );
                icon = decoded;
            }
            else
                launcher_icon_free( &icon );
        }
        if (icon.kind == LAUNCHER_ICON_RGBA && launcher_icon_fit( &icon, 48 ))
        {
            SDL_Texture *tex = SDL_CreateTexture( d->ui->renderer, SDL_PIXELFORMAT_RGBA32,
                                                  SDL_TEXTUREACCESS_STATIC, icon.width, icon.height );
            if (tex)
            {
                SDL_SetTextureBlendMode( tex, SDL_BLENDMODE_BLEND );
                SDL_UpdateTexture( tex, NULL, icon.data, icon.width * 4 );
                d->pe_cache[slot].tex = tex;
                d->pe_cache[slot].w = icon.width;
                d->pe_cache[slot].h = icon.height;
                d->pe_cache[slot].failed = 0;
            }
        }
        launcher_icon_free( &icon );
    }

    if (out_w) *out_w = d->pe_cache[slot].w;
    if (out_h) *out_h = d->pe_cache[slot].h;
    return d->pe_cache[slot].tex;
}


static uint16_t rd_u16( const unsigned char *p )
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_u32( const unsigned char *p )
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int lnk_read_stringdata( const unsigned char *buf, size_t len, size_t *pos, int unicode,
                                char *out, size_t out_size )
{
    uint16_t chars;
    size_t bytes;

    if (*pos + 2 > len) return 0;
    chars = rd_u16( buf + *pos );
    *pos += 2;
    bytes = (size_t)chars * (unicode ? 2 : 1);
    if (*pos + bytes > len) return 0;
    if (out && out_size)
    {
        if (unicode)
            launcher_utf16_to_utf8( buf + *pos, bytes, out, out_size );
        else
        {
            size_t copy = bytes < out_size - 1 ? bytes : out_size - 1;
            memcpy( out, buf + *pos, copy );
            out[copy] = 0;
        }
    }
    *pos += bytes;
    return 1;
}

static int parse_lnk_file( const struct desktop_state *d, const char *lnk_path, struct lnk_entry *out )
{
    static const unsigned char clsid[16] =
    {
        0x01, 0x14, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
        0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46
    };
    unsigned char *buf = NULL;
    FILE *f;
    long fsize;
    size_t len, pos;
    uint32_t flags;
    char dos_target[256] = "", rel_path[256] = "", cwd[256] = "", args[256] = "";
    const char *base;
    int unicode;

    memset( out, 0, sizeof(*out) );
    if (!(f = fopen( lnk_path, "rb" ))) return 0;
    if (fseek( f, 0, SEEK_END ) || (fsize = ftell( f )) < 76 || fsize > 262144)
    {
        fclose( f );
        return 0;
    }
    rewind( f );
    if (!(buf = malloc( (size_t)fsize ))) { fclose( f ); return 0; }
    len = fread( buf, 1, (size_t)fsize, f );
    fclose( f );
    if (len < 76 || rd_u32( buf ) != 0x4cu || memcmp( buf + 4, clsid, 16 ))
    {
        free( buf );
        return 0;
    }

    flags = rd_u32( buf + 20 );
    unicode = !!(flags & 0x80u);
    pos = 76;

    /* HasLinkTargetIDList */
    if (flags & 0x01u)
    {
        uint16_t id_size;
        if (pos + 2 > len) { free( buf ); return 0; }
        id_size = rd_u16( buf + pos );
        pos += 2 + id_size;
        if (pos > len) { free( buf ); return 0; }
    }

    /* HasLinkInfo */
    if (flags & 0x02u)
    {
        if (pos + 28 <= len)
        {
            uint32_t li_size = rd_u32( buf + pos );
            uint32_t li_hdr = rd_u32( buf + pos + 4 );
            uint32_t li_flags = rd_u32( buf + pos + 8 );
            uint32_t local_off = rd_u32( buf + pos + 16 );
            uint32_t suffix_off = rd_u32( buf + pos + 24 );

            if (li_size >= 28 && pos + li_size <= len)
            {
                if (li_flags & 0x01u)
                {
                    if (li_hdr >= 36 && pos + 36 <= len)
                    {
                        uint32_t local_u = rd_u32( buf + pos + 28 );
                        if (local_u && local_u < li_size)
                            launcher_utf16_to_utf8( buf + pos + local_u, li_size - local_u,
                                                    dos_target, sizeof(dos_target) );
                    }
                    if (!dos_target[0] && local_off && local_off < li_size)
                    {
                        size_t avail = li_size - local_off;
                        size_t slen = strnlen( (const char *)(buf + pos + local_off), avail );
                        if (slen >= sizeof(dos_target)) slen = sizeof(dos_target) - 1;
                        memcpy( dos_target, buf + pos + local_off, slen );
                        dos_target[slen] = 0;
                    }
                    if (dos_target[0] && suffix_off && suffix_off < li_size && buf[pos + suffix_off])
                    {
                        size_t cur = strlen( dos_target );
                        size_t avail = li_size - suffix_off;
                        size_t slen = strnlen( (const char *)(buf + pos + suffix_off), avail );
                        if (cur + slen < sizeof(dos_target))
                        {
                            memcpy( dos_target + cur, buf + pos + suffix_off, slen );
                            dos_target[cur + slen] = 0;
                        }
                    }
                }
                pos += li_size;
            }
        }
    }

    /* StringData sections in spec order: Name, RelativePath, WorkingDir, Arguments, IconLocation */
    if (flags & 0x04u) lnk_read_stringdata( buf, len, &pos, unicode, NULL, 0 );
    if (flags & 0x08u) lnk_read_stringdata( buf, len, &pos, unicode, rel_path, sizeof(rel_path) );
    if (flags & 0x10u) lnk_read_stringdata( buf, len, &pos, unicode, cwd, sizeof(cwd) );
    if (flags & 0x20u) lnk_read_stringdata( buf, len, &pos, unicode, args, sizeof(args) );
    free( buf );

    if (!dos_target[0] && rel_path[0])
    {
        if (strlen( rel_path ) > 2 && rel_path[1] == ':')
            snprintf( dos_target, sizeof(dos_target), "%s", rel_path );
        else if (cwd[0])
            snprintf( dos_target, sizeof(dos_target), "%s\\%s", cwd, rel_path );
    }
    if (!dos_target[0]) return 0;

    if (!dos_to_native_path( d, dos_target, out->target_path, sizeof(out->target_path) ))
        return 0;
    if (!path_exists( out->target_path )) return 0;

    snprintf( out->lnk_path, sizeof(out->lnk_path), "%s", lnk_path );
    snprintf( out->dos_target, sizeof(out->dos_target), "%s", dos_target );
    snprintf( out->args, sizeof(out->args), "%s", args );
    snprintf( out->cwd, sizeof(out->cwd), "%s", cwd );

    base = path_base( lnk_path );
    snprintf( out->title, sizeof(out->title), "%s", base );
    if (has_ext( out->title, ".lnk" ))
        out->title[strlen( out->title ) - 4] = 0;
    return 1;
}

static void scan_lnk_dir( struct desktop_state *d, const char *dir_path )
{
    DIR *dir = opendir( dir_path );
    struct dirent *de;

    if (!dir) return;
    while ((de = readdir( dir )) && d->lnk_count < LNK_MAX)
    {
        char full[512];
        struct lnk_entry entry;
        int i, dup = 0;

        if (de->d_name[0] == '.' || !has_ext( de->d_name, ".lnk" )) continue;
        snprintf( full, sizeof(full), "%s/%s", dir_path, de->d_name );
        if (!parse_lnk_file( d, full, &entry )) continue;
        for (i = 0; i < d->lnk_count; i++)
            if (!strcasecmp( d->lnks[i].target_path, entry.target_path )) { dup = 1; break; }
        if (!dup) d->lnks[d->lnk_count++] = entry;
    }
    closedir( dir );
}

static void scan_windows_desktop_shortcuts( struct desktop_state *d )
{
    char users_dir[512];
    DIR *dir;
    struct dirent *de;

    d->lnk_count = 0;
    snprintf( users_dir, sizeof(users_dir), "%s/users", d->ctx->drive_c );
    if (!(dir = opendir( users_dir ))) return;
    while ((de = readdir( dir )) && d->lnk_count < LNK_MAX)
    {
        char desk_path[512];

        if (de->d_name[0] == '.') continue;
        snprintf( desk_path, sizeof(desk_path), "%s/%s/Desktop", users_dir, de->d_name );
        if (path_is_dir( desk_path )) scan_lnk_dir( d, desk_path );
    }
    closedir( dir );
}


static int copy_file_data( const char *src, const char *dst )
{
    FILE *in, *out;
    unsigned char *buf;
    size_t n;
    int ok = 1;

    if (!(in = fopen( src, "rb" ))) return 0;
    if (!(out = fopen( dst, "wb" ))) { fclose( in ); return 0; }
    if (!(buf = malloc( 65536 ))) { fclose( in ); fclose( out ); return 0; }
    while ((n = fread( buf, 1, 65536, in )) > 0)
    {
        if (fwrite( buf, 1, n, out ) != n) { ok = 0; break; }
    }
    if (ferror( in )) ok = 0;
    free( buf );
    fclose( in );
    if (fclose( out )) ok = 0;
    return ok;
}

static int copy_recursive( const char *src, const char *dst, int depth )
{
    struct stat st;

    if (depth > 24 || stat( src, &st )) return 0;
    if (!S_ISDIR( st.st_mode ))
        return copy_file_data( src, dst );

    if (mkdir( dst, 0755 ) && errno != EEXIST) return 0;
    {
        DIR *dir = opendir( src );
        struct dirent *de;
        int ok = 1;

        if (!dir) return 0;
        while ((de = readdir( dir )))
        {
            char s_child[512], d_child[512];
            if (!strcmp( de->d_name, "." ) || !strcmp( de->d_name, ".." )) continue;
            snprintf( s_child, sizeof(s_child), "%s/%s", src, de->d_name );
            snprintf( d_child, sizeof(d_child), "%s/%s", dst, de->d_name );
            if (!copy_recursive( s_child, d_child, depth + 1 )) { ok = 0; break; }
        }
        closedir( dir );
        return ok;
    }
}

static int remove_recursive( const char *path, int depth )
{
    struct stat st;

    if (depth > 24 || stat( path, &st )) return 0;
    if (!S_ISDIR( st.st_mode ))
        return !remove( path );
    {
        DIR *dir = opendir( path );
        struct dirent *de;
        int ok = 1;

        if (!dir) return 0;
        while ((de = readdir( dir )))
        {
            char child[512];
            if (!strcmp( de->d_name, "." ) || !strcmp( de->d_name, ".." )) continue;
            snprintf( child, sizeof(child), "%s/%s", path, de->d_name );
            if (!remove_recursive( child, depth + 1 )) { ok = 0; break; }
        }
        closedir( dir );
        return ok && !rmdir( path );
    }
}


static void draw_bevel_out( struct ui *ui, int x, int y, int w, int h )
{
    ui_fill( ui, x, y, w, 1, COL_HILITE );
    ui_fill( ui, x, y, 1, h, COL_HILITE );
    ui_fill( ui, x + 1, y + 1, w - 2, 1, COL_LIGHT );
    ui_fill( ui, x + 1, y + 1, 1, h - 2, COL_LIGHT );
    ui_fill( ui, x, y + h - 1, w, 1, COL_DARK );
    ui_fill( ui, x + w - 1, y, 1, h, COL_DARK );
    ui_fill( ui, x + 1, y + h - 2, w - 2, 1, COL_SHADOW );
    ui_fill( ui, x + w - 2, y + 1, 1, h - 2, COL_SHADOW );
}

static void draw_bevel_in( struct ui *ui, int x, int y, int w, int h )
{
    ui_fill( ui, x, y, w, 1, COL_SHADOW );
    ui_fill( ui, x, y, 1, h, COL_SHADOW );
    ui_fill( ui, x + 1, y + 1, w - 2, 1, COL_DARK );
    ui_fill( ui, x + 1, y + 1, 1, h - 2, COL_DARK );
    ui_fill( ui, x, y + h - 1, w, 1, COL_HILITE );
    ui_fill( ui, x + w - 1, y, 1, h, COL_HILITE );
    ui_fill( ui, x + 1, y + h - 2, w - 2, 1, COL_LIGHT );
    ui_fill( ui, x + w - 2, y + 1, 1, h - 2, COL_LIGHT );
}

static void draw_win_button( struct ui *ui, SDL_Rect r, const char *label, int pressed, int disabled )
{
    SDL_Color fg = disabled ? COL_INK_DIM : COL_INK;
    int tw = ui_text_width( ui, ui->small, label );
    int th = TTF_FontHeight( ui->small );
    int off = pressed ? 1 : 0;

    ui_fill( ui, r.x, r.y, r.w, r.h, pressed ? COL_FACE_ALT : COL_FACE );
    if (pressed) draw_bevel_in( ui, r.x, r.y, r.w, r.h );
    else draw_bevel_out( ui, r.x, r.y, r.w, r.h );
    ui_text_fit( ui, ui->small, r.x + (r.w - (tw < r.w - 8 ? tw : r.w - 8)) / 2 + off,
                 r.y + (r.h - th) / 2 + off, r.w - 8, label, fg, 0 );
}

static void draw_windows_flag( struct ui *ui, int x, int y, int s )
{
    int half = s / 2;

    ui_fill( ui, x, y, half - 1, half - 1, (SDL_Color){ 232, 74, 48, 255 } );
    ui_fill( ui, x + half + 1, y, half - 1, half - 1, (SDL_Color){ 108, 186, 48, 255 } );
    ui_fill( ui, x, y + half + 1, half - 1, half - 1, (SDL_Color){ 42, 148, 228, 255 } );
    ui_fill( ui, x + half + 1, y + half + 1, half - 1, half - 1, (SDL_Color){ 244, 188, 36, 255 } );
}

static void draw_glyph_folder( struct ui *ui, int x, int y, int s )
{
    int tab_w = s * 4 / 10, tab_h = s / 5;

    ui_fill( ui, x + 2, y + 3, tab_w, tab_h + 2, COL_FOLDER_D );
    ui_fill( ui, x + 3, y + 4, tab_w - 2, tab_h, COL_FOLDER_Y );
    ui_fill( ui, x + 1, y + 3 + tab_h, s - 2, s - tab_h - 5, COL_FOLDER_D );
    ui_fill( ui, x + 2, y + 4 + tab_h, s - 4, s - tab_h - 7, COL_FOLDER_Y );
    ui_fill( ui, x + 2, y + 4 + tab_h, s - 4, 2, (SDL_Color){ 252, 232, 144, 255 } );
}

static void draw_glyph_computer( struct ui *ui, int x, int y, int s )
{
    int mon_h = s * 6 / 10;

    ui_fill( ui, x + 4, y + 2, s - 8, mon_h, COL_DARK );
    ui_fill( ui, x + 5, y + 3, s - 10, mon_h - 2, COL_FACE );
    ui_fill( ui, x + 8, y + 6, s - 16, mon_h - 8, (SDL_Color){ 22, 128, 168, 255 } );
    ui_fill( ui, x + 10, y + 8, (s - 20) / 2, 3, (SDL_Color){ 136, 224, 248, 255 } );
    ui_fill( ui, x + s / 2 - 4, y + 2 + mon_h, 8, 4, COL_SHADOW );
    ui_fill( ui, x + 3, y + 6 + mon_h, s - 6, s - mon_h - 8, COL_DARK );
    ui_fill( ui, x + 4, y + 7 + mon_h, s - 8, s - mon_h - 10, COL_FACE );
    ui_fill( ui, x + s - 12, y + 10 + mon_h, 4, 3, (SDL_Color){ 48, 200, 92, 255 } );
}

static void draw_glyph_drive( struct ui *ui, int x, int y, int s )
{
    int h = s * 5 / 10, top = y + (s - h) / 2;

    ui_fill( ui, x + 2, top, s - 4, h, COL_DARK );
    ui_fill( ui, x + 3, top + 1, s - 6, h - 2, COL_FACE );
    ui_fill( ui, x + 3, top + 1, s - 6, 3, COL_HILITE );
    ui_fill( ui, x + 6, top + h - 7, s - 20, 3, COL_SHADOW );
    ui_fill( ui, x + s - 11, top + h - 7, 5, 3, (SDL_Color){ 54, 198, 96, 255 } );
}

static void draw_glyph_exe( struct ui *ui, int x, int y, int s )
{
    ui_fill( ui, x + 3, y + 3, s - 6, s - 6, COL_DARK );
    ui_fill( ui, x + 4, y + 4, s - 8, s - 8, COL_LIST_BG );
    ui_fill( ui, x + 4, y + 4, s - 8, s / 4 + 1, COL_EXE_B );
    ui_fill( ui, x + 7, y + s / 4 + 9, s - 14, 3, COL_SHADOW );
    ui_fill( ui, x + 7, y + s / 4 + 15, s - 18, 3, COL_SHADOW );
}

static void draw_glyph_msi( struct ui *ui, int x, int y, int s )
{
    ui_fill( ui, x + 3, y + 4, s - 6, s - 8, COL_DARK );
    ui_fill( ui, x + 4, y + 5, s - 8, s - 10, COL_MSI_G );
    ui_fill( ui, x + 4, y + 5, s - 8, s / 4, (SDL_Color){ 64, 174, 114, 255 } );
    ui_fill( ui, x + s / 2 - 2, y + 5, 4, s - 10, (SDL_Color){ 234, 210, 128, 255 } );
}

static void draw_glyph_file( struct ui *ui, int x, int y, int s )
{
    ui_fill( ui, x + 5, y + 2, s - 10, s - 4, COL_DARK );
    ui_fill( ui, x + 6, y + 3, s - 12, s - 6, COL_LIST_BG );
    ui_fill( ui, x + 9, y + 8, s - 18, 2, COL_SHADOW );
    ui_fill( ui, x + 9, y + 13, s - 18, 2, COL_SHADOW );
    ui_fill( ui, x + 9, y + 18, s - 22, 2, COL_SHADOW );
}

static void draw_glyph_control( struct ui *ui, int x, int y, int s )
{
    ui_fill( ui, x + 4, y + 4, s - 8, s - 8, COL_DARK );
    ui_fill( ui, x + 5, y + 5, s - 10, s - 10, COL_FACE );
    ui_fill( ui, x + 9, y + 10, s - 18, 3, COL_SHADOW );
    ui_fill( ui, x + 13, y + 8, 6, 7, COL_EXE_B );
    ui_fill( ui, x + 9, y + 21, s - 18, 3, COL_SHADOW );
    ui_fill( ui, x + s - 20, y + 19, 6, 7, COL_EXE_B );
    ui_fill( ui, x + 9, y + 32, s - 18, 3, COL_SHADOW );
    ui_fill( ui, x + 18, y + 30, 6, 7, COL_EXE_B );
}

static void draw_shortcut_badge( struct ui *ui, int x, int y )
{
    ui_fill( ui, x, y, 12, 12, COL_WHITE );
    ui_border( ui, x, y, 12, 12, 1, COL_DARK );
    ui_fill( ui, x + 4, y + 3, 5, 2, COL_INK );
    ui_fill( ui, x + 7, y + 3, 2, 5, COL_INK );
    ui_fill( ui, x + 3, y + 7, 2, 2, COL_INK );
    ui_fill( ui, x + 5, y + 5, 2, 2, COL_INK );
}

static void draw_scaled_tex( struct ui *ui, SDL_Texture *tex, int tw, int th, int x, int y, int box )
{
    int dw = box, dh = box;
    SDL_Rect dst;

    if (tw > 0 && th > 0)
    {
        if (tw > th) dh = box * th / tw;
        else dw = box * tw / th;
        if (dw < 4) dw = 4;
        if (dh < 4) dh = 4;
    }
    dst = (SDL_Rect){ x + (box - dw) / 2, y + (box - dh) / 2, dw, dh };
    SDL_RenderCopy( ui->renderer, tex, NULL, &dst );
}

static void draw_cursor( struct ui *ui, int x, int y )
{
    static const char *const shape[15] =
    {
        "B",
        "BB",
        "BWB",
        "BWWB",
        "BWWWB",
        "BWWWWB",
        "BWWWWWB",
        "BWWWWWWB",
        "BWWWWWWWB",
        "BWWWWBBBB",
        "BWWBWWB",
        "BWB BWWB",
        "BB   BWWB",
        "     BWWB",
        "      BB",
    };
    int r, c;

    for (r = 0; r < 15; r++)
    {
        for (c = 0; shape[r][c]; c++)
        {
            char ch = shape[r][c];
            if (ch == 'B') ui_fill( ui, x + c, y + r, 1, 1, COL_INK );
            else if (ch == 'W') ui_fill( ui, x + c, y + r, 1, 1, COL_WHITE );
        }
    }
}


static int win_top_index( const struct desktop_state *d )
{
    int i;

    for (i = d->z_count - 1; i >= 0; i--)
    {
        int idx = d->z_order[i];
        if (d->wins[idx].active && !d->wins[idx].minimized) return idx;
    }
    return -1;
}

static void win_focus( struct desktop_state *d, int idx )
{
    int i, pos = -1;

    if (idx < 0 || idx >= WIN_MAX || !d->wins[idx].active) return;
    d->wins[idx].minimized = 0;
    for (i = 0; i < d->z_count; i++)
        if (d->z_order[i] == idx) { pos = i; break; }
    if (pos >= 0)
    {
        for (i = pos; i + 1 < d->z_count; i++) d->z_order[i] = d->z_order[i + 1];
        d->z_order[d->z_count - 1] = idx;
    }
    else if (d->z_count < WIN_MAX)
    {
        d->z_order[d->z_count++] = idx;
    }
}

static void notepad_free_lines( struct win_notepad *np )
{
    int i;

    if (np->lines)
    {
        for (i = 0; i < np->count; i++) free( np->lines[i] );
        free( np->lines );
    }
    np->lines = NULL;
    np->count = np->cap = 0;
}

static void win_close( struct desktop_state *d, int idx )
{
    int i, pos = -1;

    if (idx < 0 || idx >= WIN_MAX || !d->wins[idx].active) return;
    if (d->wins[idx].kind == WIN_EXPLORER)
    {
        free( d->wins[idx].ex.entries );
        d->wins[idx].ex.entries = NULL;
    }
    else if (d->wins[idx].kind == WIN_NOTEPAD)
    {
        notepad_free_lines( &d->wins[idx].np );
    }
    memset( &d->wins[idx], 0, sizeof(d->wins[idx]) );
    for (i = 0; i < d->z_count; i++)
        if (d->z_order[i] == idx) { pos = i; break; }
    if (pos >= 0)
    {
        for (i = pos; i + 1 < d->z_count; i++) d->z_order[i] = d->z_order[i + 1];
        d->z_count--;
    }
}

static int win_alloc( struct desktop_state *d, enum win_kind kind, int w, int h )
{
    int i, slot = -1;
    int ox, oy;

    for (i = 0; i < WIN_MAX; i++)
        if (!d->wins[i].active) { slot = i; break; }
    if (slot < 0)
    {
        ui_toast( d->ui, "Maximum 8 windows open", 1800 );
        return -1;
    }
    memset( &d->wins[slot], 0, sizeof(d->wins[slot]) );
    d->wins[slot].active = 1;
    d->wins[slot].id = ++d->next_win_id;
    d->wins[slot].kind = kind;
    ox = 150 + (d->cascade_step % 6) * 32;
    oy = 40 + (d->cascade_step % 6) * 28;
    d->cascade_step++;
    if (ox + w > SCREEN_W - 12) ox = SCREEN_W - w - 12;
    if (oy + h > DESK_H - 12) oy = DESK_H - h - 12;
    if (ox < 8) ox = 8;
    if (oy < 8) oy = 8;
    d->wins[slot].rect = (SDL_Rect){ ox, oy, w, h };
    win_focus( d, slot );
    return slot;
}

static SDL_Rect win_active_rect( const struct desk_win *w )
{
    if (w->maximized) return (SDL_Rect){ 0, 0, SCREEN_W, DESK_H };
    return w->rect;
}

static void win_title_buttons( const struct desk_win *w, SDL_Rect *title,
                               SDL_Rect *btn_min, SDL_Rect *btn_max, SDL_Rect *btn_close,
                               SDL_Rect *resize_grip )
{
    SDL_Rect r = win_active_rect( w );
    int by = r.y + 6, bw = 22, bh = 22;

    if (title) *title = (SDL_Rect){ r.x + 3, r.y + 3, r.w - 6, TITLEBAR_H };
    if (btn_close) *btn_close = (SDL_Rect){ r.x + r.w - 6 - bw, by, bw, bh };
    if (btn_max) *btn_max = (SDL_Rect){ r.x + r.w - 8 - bw * 2, by, bw, bh };
    if (btn_min) *btn_min = (SDL_Rect){ r.x + r.w - 10 - bw * 3, by, bw, bh };
    if (resize_grip)
        *resize_grip = w->maximized ? (SDL_Rect){ 0, 0, 0, 0 }
                                    : (SDL_Rect){ r.x + r.w - 18, r.y + r.h - 18, 18, 18 };
}


static int compare_fs_entry( const void *a, const void *b )
{
    const struct fs_entry *ea = a, *eb = b;

    if (ea->is_dir != eb->is_dir) return eb->is_dir - ea->is_dir;
    return strcasecmp( ea->name, eb->name );
}

static void explorer_load_dir( struct desktop_state *d, struct desk_win *w, const char *dir, int push_hist )
{
    struct win_explorer *ex = &w->ex;
    char dir_copy[512], dos[256];

    snprintf( dir_copy, sizeof(dir_copy), "%s", dir ? dir : "" );
    if (!ex->entries)
    {
        ex->entries = calloc( FS_MAX_ENTRIES, sizeof(*ex->entries) );
        if (!ex->entries) return;
    }

    ex->count = 0;
    ex->sel = 0;
    ex->scroll = 0;
    snprintf( ex->dir, sizeof(ex->dir), "%s", dir_copy );

    if (push_hist)
    {
        if (ex->hist_pos < ex->hist_len - 1) ex->hist_len = ex->hist_pos + 1;
        if (ex->hist_len == 0 || strcmp( ex->history[ex->hist_len - 1], dir_copy ))
        {
            if (ex->hist_len >= 16)
            {
                memmove( ex->history, ex->history + 1, 15 * sizeof(ex->history[0]) );
                ex->hist_len = 15;
            }
            snprintf( ex->history[ex->hist_len], sizeof(ex->history[0]), "%s", dir_copy );
            ex->hist_pos = ex->hist_len++;
        }
    }

    if (!ex->dir[0])
    {
        int i;

        refresh_usb( d );
        snprintf( ex->entries[ex->count].name, sizeof(ex->entries[0].name), "Local Disk (C:)" );
        snprintf( ex->entries[ex->count].path, sizeof(ex->entries[0].path), "%s", d->ctx->drive_c );
        ex->entries[ex->count].is_dir = 1;
        ex->entries[ex->count].is_drive = 1;
        ex->count++;

        snprintf( ex->entries[ex->count].name, sizeof(ex->entries[0].name), "SD Card (Z:)" );
        snprintf( ex->entries[ex->count].path, sizeof(ex->entries[0].path), "sdmc:/" );
        ex->entries[ex->count].is_dir = 1;
        ex->entries[ex->count].is_drive = 1;
        ex->count++;

        for (i = 0; i < d->usb_count && ex->count < FS_MAX_ENTRIES; i++)
        {
            size_t plen = strlen( d->usb[i].path );
            snprintf( ex->entries[ex->count].name, sizeof(ex->entries[0].name), "%s (%c:)",
                      d->usb[i].label[0] ? d->usb[i].label : "USB Drive", d->usb[i].drive );
            if (plen > 0 && d->usb[i].path[plen - 1] == '/')
                snprintf( ex->entries[ex->count].path, sizeof(ex->entries[0].path), "%s", d->usb[i].path );
            else
                snprintf( ex->entries[ex->count].path, sizeof(ex->entries[0].path), "%s/", d->usb[i].path );
            ex->entries[ex->count].is_dir = 1;
            ex->entries[ex->count].is_drive = 1;
            ex->count++;
        }
        snprintf( w->title, sizeof(w->title), "My Computer" );
        return;
    }

    {
        DIR *dp = opendir( ex->dir );
        struct dirent *de;
        size_t dlen = strlen( ex->dir );
        int has_slash = dlen > 0 && ex->dir[dlen - 1] == '/';

        if (dp)
        {
            while ((de = readdir( dp )) && ex->count < FS_MAX_ENTRIES)
            {
                struct fs_entry *e = &ex->entries[ex->count];
                struct stat st;

                if (!strcmp( de->d_name, "." ) || !strcmp( de->d_name, ".." )) continue;
                memset( e, 0, sizeof(*e) );
                snprintf( e->name, sizeof(e->name), "%s", de->d_name );
                if (has_slash) snprintf( e->path, sizeof(e->path), "%s%s", ex->dir, de->d_name );
                else snprintf( e->path, sizeof(e->path), "%s/%s", ex->dir, de->d_name );
                if (!stat( e->path, &st ))
                {
                    e->is_dir = S_ISDIR( st.st_mode );
                    e->size = (unsigned long long)st.st_size;
                }
                if (!e->is_dir)
                {
                    e->is_exe = has_ext( e->name, ".exe" ) || has_ext( e->name, ".tmp" );
                    e->is_msi = has_ext( e->name, ".msi" );
                    e->is_lnk = has_ext( e->name, ".lnk" );
                    e->is_text = is_text_ext( e->name );
                }
                ex->count++;
            }
            closedir( dp );
            if (ex->count > 1)
                qsort( ex->entries, (size_t)ex->count, sizeof(ex->entries[0]), compare_fs_entry );
        }
    }

    path_to_dos( d, ex->dir, dos, sizeof(dos) );
    snprintf( w->title, sizeof(w->title), "%s - File Explorer", dos );
}

static void explorer_refresh_all( struct desktop_state *d )
{
    int i;

    for (i = 0; i < WIN_MAX; i++)
    {
        if (d->wins[i].active && d->wins[i].kind == WIN_EXPLORER)
        {
            char cur[512];
            int prev_sel = d->wins[i].ex.sel;

            snprintf( cur, sizeof(cur), "%s", d->wins[i].ex.dir );
            explorer_load_dir( d, &d->wins[i], cur, 0 );
            if (prev_sel < d->wins[i].ex.count) d->wins[i].ex.sel = prev_sel;
        }
    }
}

static void explorer_go_up( struct desktop_state *d, struct desk_win *w )
{
    char parent[512];
    size_t len;
    char *slash;
    int i;

    if (!w->ex.dir[0]) return;
    if (!strcasecmp( w->ex.dir, d->ctx->drive_c ) ||
        !strcasecmp( w->ex.dir, "sdmc:/" ) || !strcasecmp( w->ex.dir, "sdmc:" ))
    {
        explorer_load_dir( d, w, "", 1 );
        return;
    }
    for (i = 0; i < d->usb_count; i++)
    {
        char root[48];
        size_t plen = strlen( d->usb[i].path );
        while (plen > 0 && d->usb[i].path[plen - 1] == '/') plen--;
        snprintf( root, sizeof(root), "%.*s/", (int)plen, d->usb[i].path );
        if (!strcasecmp( w->ex.dir, d->usb[i].path ) || !strcasecmp( w->ex.dir, root ))
        {
            explorer_load_dir( d, w, "", 1 );
            return;
        }
    }
    snprintf( parent, sizeof(parent), "%s", w->ex.dir );
    len = strlen( parent );
    while (len > 1 && parent[len - 1] == '/') parent[--len] = 0;
    slash = strrchr( parent, '/' );
    if (!slash)
    {
        explorer_load_dir( d, w, "", 1 );
        return;
    }
    if (slash > parent && slash[-1] == ':') slash[1] = 0;
    else *slash = 0;
    explorer_load_dir( d, w, parent, 1 );
}

static int open_explorer_win( struct desktop_state *d, const char *dir )
{
    int idx = win_alloc( d, WIN_EXPLORER, 780, 480 );

    if (idx < 0) return -1;
    explorer_load_dir( d, &d->wins[idx], dir ? dir : d->ctx->drive_c, 1 );
    return idx;
}


static int notepad_push_line( struct win_notepad *np, const char *text )
{
    if (np->count >= NOTEPAD_MAX_LINES) return 0;
    if (np->count >= np->cap)
    {
        int ncap = np->cap ? np->cap * 2 : 32;
        char **nlines;
        if (ncap > NOTEPAD_MAX_LINES) ncap = NOTEPAD_MAX_LINES;
        nlines = realloc( np->lines, (size_t)ncap * sizeof(*nlines) );
        if (!nlines) return 0;
        np->lines = nlines;
        np->cap = ncap;
    }
    np->lines[np->count] = strdup( text ? text : "" );
    if (!np->lines[np->count]) return 0;
    np->count++;
    return 1;
}

static void notepad_load_file( struct desk_win *w, const char *path )
{
    struct win_notepad *np = &w->np;
    FILE *f;
    char buf[512];

    notepad_free_lines( np );
    np->sel = 0;
    np->scroll = 0;
    np->modified = 0;
    snprintf( np->path, sizeof(np->path), "%s", path ? path : "" );
    if (np->path[0] && (f = fopen( np->path, "r" )))
    {
        while (fgets( buf, sizeof(buf), f ) && np->count < NOTEPAD_MAX_LINES)
        {
            size_t len = strlen( buf );
            while (len && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) buf[--len] = 0;
            if (!notepad_push_line( np, buf )) break;
        }
        fclose( f );
    }
    if (np->count == 0) notepad_push_line( np, "" );
    snprintf( w->title, sizeof(w->title), "%s - Notepad",
              np->path[0] ? path_base( np->path ) : "Untitled.txt" );
}

static int notepad_save_file( struct desktop_state *d, struct desk_win *w )
{
    struct win_notepad *np = &w->np;
    FILE *f;
    int i;

    if (!np->path[0])
    {
        char name[128] = "notes.txt";
        if (!launcher_platform_prompt( "Save file name (in C:\\)", name, name, sizeof(name) ) || !name[0])
            return 0;
        snprintf( np->path, sizeof(np->path), "%s/%s", d->ctx->drive_c, name );
    }
    if (!(f = fopen( np->path, "w" )))
    {
        ui_toast( d->ui, "Could not save file", 2000 );
        return 0;
    }
    for (i = 0; i < np->count; i++)
        fprintf( f, "%s\n", np->lines[i] ? np->lines[i] : "" );
    fclose( f );
    np->modified = 0;
    snprintf( w->title, sizeof(w->title), "%s - Notepad", path_base( np->path ) );
    ui_toast( d->ui, "Saved", 1400 );
    explorer_refresh_all( d );
    return 1;
}

static int open_notepad_win( struct desktop_state *d, const char *path )
{
    int idx = win_alloc( d, WIN_NOTEPAD, 680, 440 );

    if (idx < 0) return -1;
    notepad_load_file( &d->wins[idx], path );
    return idx;
}


static int open_properties_win( struct desktop_state *d, const char *title, const char *path,
                                int is_dir, int game_index, const char *args, const char *cwd )
{
    int idx = win_alloc( d, WIN_PROPERTIES, 480, 390 );
    struct desk_win *w;
    struct stat st;
    unsigned short machine = 0;

    if (idx < 0) return -1;
    w = &d->wins[idx];
    snprintf( w->title, sizeof(w->title), "%s Properties", title && title[0] ? title : path_base( path ) );
    snprintf( w->pr.title, sizeof(w->pr.title), "%s", title && title[0] ? title : path_base( path ) );
    snprintf( w->pr.path, sizeof(w->pr.path), "%s", path ? path : "" );
    path_to_dos( d, w->pr.path, w->pr.dos, sizeof(w->pr.dos) );
    w->pr.is_dir = is_dir;
    w->pr.game_index = game_index;
    if (args) snprintf( w->pr.args, sizeof(w->pr.args), "%s", args );
    if (cwd) snprintf( w->pr.cwd, sizeof(w->pr.cwd), "%s", cwd );

    if (is_dir)
    {
        snprintf( w->pr.type_str, sizeof(w->pr.type_str), "File Folder" );
        snprintf( w->pr.size_str, sizeof(w->pr.size_str), "--" );
        snprintf( w->pr.arch_str, sizeof(w->pr.arch_str), "--" );
    }
    else
    {
        w->pr.is_exe = has_ext( w->pr.path, ".exe" ) || has_ext( w->pr.path, ".tmp" );
        w->pr.is_msi = has_ext( w->pr.path, ".msi" );
        w->pr.is_lnk = has_ext( w->pr.path, ".lnk" );
        if (w->pr.is_exe) snprintf( w->pr.type_str, sizeof(w->pr.type_str), "Windows Application (.exe)" );
        else if (w->pr.is_msi) snprintf( w->pr.type_str, sizeof(w->pr.type_str), "Windows Installer Package (.msi)" );
        else if (w->pr.is_lnk) snprintf( w->pr.type_str, sizeof(w->pr.type_str), "Windows Shortcut (.lnk)" );
        else if (is_text_ext( w->pr.path )) snprintf( w->pr.type_str, sizeof(w->pr.type_str), "Text / Configuration File" );
        else snprintf( w->pr.type_str, sizeof(w->pr.type_str), "File" );

        if (!stat( w->pr.path, &st ))
            format_size_bytes( (unsigned long long)st.st_size, w->pr.size_str, sizeof(w->pr.size_str) );
        else
            snprintf( w->pr.size_str, sizeof(w->pr.size_str), "Unknown" );

        if (w->pr.is_exe && d->ctx->machine_of && !d->ctx->machine_of( w->pr.path, &machine ))
        {
            if (machine == 0x014c) snprintf( w->pr.arch_str, sizeof(w->pr.arch_str), "x86 (32-bit, Box64)" );
            else if (machine == 0x8664) snprintf( w->pr.arch_str, sizeof(w->pr.arch_str), "AMD64 (64-bit, FEX)" );
            else if (machine == 0xaa64) snprintf( w->pr.arch_str, sizeof(w->pr.arch_str), "ARM64 (Native)" );
            else snprintf( w->pr.arch_str, sizeof(w->pr.arch_str), "0x%04x", machine );
        }
        else
            snprintf( w->pr.arch_str, sizeof(w->pr.arch_str), "--" );
    }
    return idx;
}

static int open_run_win( struct desktop_state *d, const char *initial_path )
{
    int i, idx;

    for (i = 0; i < WIN_MAX; i++)
        if (d->wins[i].active && d->wins[i].kind == WIN_RUN)
        {
            win_focus( d, i );
            if (initial_path && initial_path[0])
                snprintf( d->wins[i].rn.path, sizeof(d->wins[i].rn.path), "%s", initial_path );
            return i;
        }
    idx = win_alloc( d, WIN_RUN, 520, 290 );
    if (idx < 0) return -1;
    snprintf( d->wins[idx].title, sizeof(d->wins[idx].title), "Run" );
    if (initial_path && initial_path[0])
        snprintf( d->wins[idx].rn.path, sizeof(d->wins[idx].rn.path), "%s", initial_path );
    else
        snprintf( d->wins[idx].rn.path, sizeof(d->wins[idx].rn.path), "C:\\windows\\system32\\cmd.exe" );
    d->wins[idx].rn.installer_mode = 1;
    d->wins[idx].rn.windowed_mode = 1;
    return idx;
}

static int open_sysinfo_win( struct desktop_state *d )
{
    int i, idx;

    for (i = 0; i < WIN_MAX; i++)
        if (d->wins[i].active && d->wins[i].kind == WIN_SYSINFO)
        {
            win_focus( d, i );
            return i;
        }
    idx = win_alloc( d, WIN_SYSINFO, 640, 420 );
    if (idx < 0) return -1;
    snprintf( d->wins[idx].title, sizeof(d->wins[idx].title), "System Properties" );
    return idx;
}


static void arrange_desktop_icons( struct desktop_state *d )
{
    int max_rows = (DESK_H - ICON_PAD_Y * 2) / ICON_CELL_H;
    int i;

    if (max_rows < 1) max_rows = 1;
    for (i = 0; i < d->icon_count; i++)
    {
        int col = i / max_rows, row = i % max_rows;
        d->icons[i].x = ICON_PAD_X + col * ICON_CELL_W;
        d->icons[i].y = ICON_PAD_Y + row * ICON_CELL_H;
    }
}

static void rebuild_desktop_icons( struct desktop_state *d, int keep_positions )
{
    static const struct { enum icon_kind kind; const char *label; } builtins[] =
    {
        { ICON_COMPUTER, "My Computer" },
        { ICON_DRIVE_C,  "C: Drive" },
        { ICON_EXPLORER, "File Explorer" },
        { ICON_CONTROL,  "Control Panel" },
    };
    struct desktop_icon prev[ICON_MAX];
    int prev_count = keep_positions ? d->icon_count : 0;
    int count = 0, games = d->ctx->game_count ? d->ctx->game_count( d->ctx->opaque ) : 0;
    int i, j;

    if (prev_count > 0) memcpy( prev, d->icons, (size_t)prev_count * sizeof(prev[0]) );
    scan_windows_desktop_shortcuts( d );

    for (i = 0; i < (int)(sizeof(builtins) / sizeof(builtins[0])) && count < ICON_MAX; i++)
    {
        struct desktop_icon *ic = &d->icons[count];
        memset( ic, 0, sizeof(*ic) );
        ic->kind = builtins[i].kind;
        ic->ref_index = -1;
        snprintf( ic->label, sizeof(ic->label), "%s", builtins[i].label );
        if (builtins[i].kind == ICON_DRIVE_C)
            snprintf( ic->path, sizeof(ic->path), "%s", d->ctx->drive_c );
        count++;
    }

    for (i = 0; i < games && count < ICON_MAX; i++)
    {
        struct launcher_desktop_game g;
        struct desktop_icon *ic = &d->icons[count];

        memset( &g, 0, sizeof(g) );
        d->ctx->game_info( d->ctx->opaque, i, &g );
        memset( ic, 0, sizeof(*ic) );
        ic->kind = ICON_GAME;
        ic->ref_index = i;
        snprintf( ic->label, sizeof(ic->label), "%s", g.title );
        snprintf( ic->path, sizeof(ic->path), "%s", g.path );
        count++;
    }

    for (i = 0; i < d->lnk_count && count < ICON_MAX; i++)
    {
        int dup = 0;
        for (j = 0; j < count; j++)
            if (d->icons[j].path[0] && !strcasecmp( d->icons[j].path, d->lnks[i].target_path ))
            {
                dup = 1;
                break;
            }
        if (dup) continue;
        {
            struct desktop_icon *ic = &d->icons[count];
            memset( ic, 0, sizeof(*ic) );
            ic->kind = ICON_LNK;
            ic->ref_index = i;
            snprintf( ic->label, sizeof(ic->label), "%s", d->lnks[i].title );
            snprintf( ic->path, sizeof(ic->path), "%s", d->lnks[i].target_path );
            count++;
        }
    }

    d->icon_count = count;
    arrange_desktop_icons( d );

    /* Preserve custom dragged icon coordinates when refreshing. */
    if (prev_count > 0)
    {
        for (i = 0; i < d->icon_count; i++)
        {
            for (j = 0; j < prev_count; j++)
            {
                if (d->icons[i].kind == prev[j].kind && !strcmp( d->icons[i].label, prev[j].label ))
                {
                    d->icons[i].x = prev[j].x;
                    d->icons[i].y = prev[j].y;
                    break;
                }
            }
        }
    }
    if (d->icon_sel >= d->icon_count) d->icon_sel = d->icon_count > 0 ? d->icon_count - 1 : 0;
}


static int desktop_launch( struct desktop_state *d, const char *path,
                           const char *args, const char *cwd,
                           int windowed, int installer_handoff, int return_desktop,
                           char *target, size_t size )
{
    struct launcher_desktop_launch_opts opts = {
        .args = args,
        .cwd = cwd,
        .windowed = windowed,
        .installer_handoff = installer_handoff,
        .return_to_desktop = return_desktop,
    };

    if (d->ctx->launch_path_ex)
        return d->ctx->launch_path_ex( d->ctx->opaque, path, &opts, target, size );
    return d->ctx->launch_path( d->ctx->opaque, path, target, size );
}

static int launch_msi_package( struct desktop_state *d, const char *msi_path, int uninstall,
                               char *target, size_t size )
{
    char msiexec_path[512], dos_msi[256], msi_args[320];

    if (!find_wine_tool( d, "msiexec.exe", 1, msiexec_path, sizeof(msiexec_path) ))
    {
        ui_message( d->ui, "Windows Installer",
                    "msiexec.exe was not found in C:\\windows\\syswow64 or system32. Download Windows DLLs in Settings." );
        return 0;
    }
    path_to_dos( d, msi_path, dos_msi, sizeof(dos_msi) );
    snprintf( msi_args, sizeof(msi_args), "%s \"%s\"", uninstall ? "/x" : "/i", dos_msi );
    return desktop_launch( d, msiexec_path, msi_args, NULL, 1, 1, 1, target, size );
}

static int launch_wine_tool_by_name( struct desktop_state *d, const char *exe, const char *args,
                                     char *target, size_t size )
{
    char tool_path[512];

    if (!find_wine_tool( d, exe, 0, tool_path, sizeof(tool_path) ))
    {
        char msg[192];
        snprintf( msg, sizeof(msg), "%s was not found in C:\\windows\\system32 or syswow64.", exe );
        ui_message( d->ui, "Windows Tool", msg );
        return 0;
    }
    return desktop_launch( d, tool_path, args, NULL, 1, 1, 1, target, size );
}

static int launch_lnk_entry( struct desktop_state *d, const struct lnk_entry *e, int force_installer,
                             char *target, size_t size )
{
    int inst = force_installer || looks_like_installer( e->target_path );

    if (has_ext( e->target_path, ".msi" ))
        return launch_msi_package( d, e->target_path, 0, target, size );
    return desktop_launch( d, e->target_path, e->args[0] ? e->args : NULL,
                           e->cwd[0] ? e->cwd : NULL, inst, inst, 1, target, size );
}

static int launch_file_auto( struct desktop_state *d, const char *path, int force_installer,
                             int force_windowed, char *target, size_t size )
{
    if (has_ext( path, ".msi" ))
        return launch_msi_package( d, path, 0, target, size );
    if (has_ext( path, ".lnk" ))
    {
        struct lnk_entry entry;
        if (!parse_lnk_file( d, path, &entry ))
        {
            ui_message( d->ui, "Shortcut", "This shortcut target could not be resolved." );
            return 0;
        }
        return launch_lnk_entry( d, &entry, force_installer, target, size );
    }
    if (is_text_ext( path ))
    {
        open_notepad_win( d, path );
        return 0;
    }
    if (has_ext( path, ".exe" ) || has_ext( path, ".tmp" ))
    {
        int inst = force_installer || looks_like_installer( path );
        int win_mode = force_windowed || inst;
        return desktop_launch( d, path, NULL, NULL, win_mode, inst, 1, target, size );
    }
    ui_toast( d->ui, "Unsupported file type", 1600 );
    return 0;
}


static void explorer_parts( const struct desk_win *w, SDL_Rect *win,
                            SDL_Rect *btn_back, SDL_Rect *btn_up, SDL_Rect *btn_drives,
                            SDL_Rect *btn_c, SDL_Rect *btn_z, SDL_Rect *btn_newdir,
                            SDL_Rect *btn_paste, SDL_Rect *addr_bar, SDL_Rect *list_area,
                            SDL_Rect *status_bar )
{
    SDL_Rect r = win_active_rect( w );
    int y = r.y + 3 + TITLEBAR_H + 3;
    int bx = r.x + 8;

    if (win) *win = r;
    if (btn_back) *btn_back = (SDL_Rect){ bx, y + 3, 62, 26 };
    bx += 66;
    if (btn_up) *btn_up = (SDL_Rect){ bx, y + 3, 46, 26 };
    bx += 50;
    if (btn_drives) *btn_drives = (SDL_Rect){ bx, y + 3, 76, 26 };
    bx += 80;
    if (btn_c) *btn_c = (SDL_Rect){ bx, y + 3, 40, 26 };
    bx += 44;
    if (btn_z) *btn_z = (SDL_Rect){ bx, y + 3, 40, 26 };
    bx += 44;
    if (btn_newdir) *btn_newdir = (SDL_Rect){ bx, y + 3, 94, 26 };
    bx += 98;
    if (btn_paste) *btn_paste = (SDL_Rect){ bx, y + 3, 70, 26 };

    y += TOOLBAR_H;
    if (addr_bar) *addr_bar = (SDL_Rect){ r.x + 8, y + 2, r.w - 16, ADDRBAR_H - 4 };
    y += ADDRBAR_H + 2;
    if (list_area) *list_area = (SDL_Rect){ r.x + 8, y, r.w - 16, r.y + r.h - y - STATUSBAR_H - 6 };
    if (status_bar) *status_bar = (SDL_Rect){ r.x + 6, r.y + r.h - STATUSBAR_H - 3, r.w - 12, STATUSBAR_H };
}

static void notepad_parts( const struct desk_win *w, SDL_Rect *b_save, SDL_Rect *b_edit,
                           SDL_Rect *b_add, SDL_Rect *b_del, SDL_Rect *b_wine,
                           SDL_Rect *text_area, SDL_Rect *status_bar )
{
    SDL_Rect r = win_active_rect( w );
    int y = r.y + 3 + TITLEBAR_H + 3;
    int bx = r.x + 8;

    if (b_save) *b_save = (SDL_Rect){ bx, y + 3, 70, 26 };
    bx += 74;
    if (b_edit) *b_edit = (SDL_Rect){ bx, y + 3, 96, 26 };
    bx += 100;
    if (b_add) *b_add = (SDL_Rect){ bx, y + 3, 92, 26 };
    bx += 96;
    if (b_del) *b_del = (SDL_Rect){ bx, y + 3, 86, 26 };
    bx += 90;
    if (b_wine) *b_wine = (SDL_Rect){ bx, y + 3, 134, 26 };

    y += TOOLBAR_H + 2;
    if (text_area) *text_area = (SDL_Rect){ r.x + 8, y, r.w - 16, r.y + r.h - y - STATUSBAR_H - 6 };
    if (status_bar) *status_bar = (SDL_Rect){ r.x + 6, r.y + r.h - STATUSBAR_H - 3, r.w - 12, STATUSBAR_H };
}

static SDL_Rect start_button_rect( void )
{
    return (SDL_Rect){ 6, DESK_H + 6, 94, TASKBAR_H - 12 };
}

static SDL_Rect taskbar_launcher_rect( void )
{
    return (SDL_Rect){ SCREEN_W - 236, DESK_H + 6, 112, TASKBAR_H - 12 };
}

static SDL_Rect taskbar_win_rect( const struct desktop_state *d, int order_slot )
{
    int left = 108, right = SCREEN_W - 244, avail = right - left;
    int count = d->z_count > 0 ? d->z_count : 1;
    int w = (avail - (count - 1) * 4) / count;

    if (w > 190) w = 190;
    if (w < 84) w = 84;
    return (SDL_Rect){ left + order_slot * (w + 4), DESK_H + 6, w, TASKBAR_H - 12 };
}

static SDL_Rect start_menu_rect( void )
{
    int h = START_COUNT * 34 + 22;

    return (SDL_Rect){ 6, DESK_H - h, 244, h };
}

static int start_programs_count( const struct desktop_state *d )
{
    int games = d->ctx->game_count ? d->ctx->game_count( d->ctx->opaque ) : 0;
    int extra = 0, i;

    for (i = 0; i < d->icon_count; i++)
        if (d->icons[i].kind == ICON_LNK) extra++;
    return games + extra;
}

static SDL_Rect start_submenu_rect( const struct desktop_state *d )
{
    SDL_Rect sm = start_menu_rect();
    int rows;

    if (d->sub_mode == 1)
    {
        int total = start_programs_count( d );
        rows = total > 0 ? (total < 12 ? total : 12) : 1;
        return (SDL_Rect){ sm.x + sm.w - 2, sm.y + 8, 330, rows * 30 + 12 };
    }
    rows = WINE_TOOL_COUNT;
    return (SDL_Rect){ sm.x + sm.w - 2, sm.y + 42, 330, rows * 30 + 12 };
}


static void ctx_clear( struct ctx_menu *m )
{
    m->open = 0;
    m->count = 0;
    m->sel = -1;
    m->target_win = -1;
    m->target_idx = -1;
}

static void ctx_add( struct ctx_menu *m, const char *label, enum ctx_action act, int enabled )
{
    if (m->count >= CTX_MAX_ITEMS) return;
    snprintf( m->items[m->count].label, sizeof(m->items[0].label), "%s", label ? label : "" );
    m->items[m->count].action = act;
    m->items[m->count].enabled = enabled;
    m->count++;
}

static void ctx_finalize( struct ctx_menu *m, int x, int y )
{
    int i, h = 8, w = 224;

    if (m->count <= 0) { m->open = 0; return; }
    for (i = 0; i < m->count; i++)
        h += m->items[i].action == ACT_SEP ? 9 : 26;
    if (x + w > SCREEN_W - 6) x = SCREEN_W - w - 6;
    if (y + h > DESK_H - 6) y = DESK_H - h - 6;
    if (x < 6) x = 6;
    if (y < 6) y = 6;
    m->x = x;
    m->y = y;
    m->w = w;
    m->h = h;
    m->open = 1;
    m->sel = 0;
}

static void open_context_menu_at( struct desktop_state *d, int x, int y )
{
    int i, hit_win = -1;
    struct ctx_menu *m = &d->ctx_menu;

    d->start_open = 0;
    d->sub_mode = 0;
    ctx_clear( m );
    if (y >= DESK_H) return;

    /* Check open windows top-to-bottom first. */
    for (i = d->z_count - 1; i >= 0; i--)
    {
        int widx = d->z_order[i];
        struct desk_win *w = &d->wins[widx];
        if (!w->active || w->minimized) continue;
        if (pt_in( x, y, win_active_rect( w ) )) { hit_win = widx; break; }
    }

    if (hit_win >= 0)
    {
        struct desk_win *w = &d->wins[hit_win];
        win_focus( d, hit_win );
        if (w->kind == WIN_EXPLORER)
        {
            SDL_Rect list_area;
            int row_h = 26, hit_row = -1;

            explorer_parts( w, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &list_area, NULL );
            if (pt_in( x, y, list_area ))
            {
                int row = (y - (list_area.y + 4)) / row_h + w->ex.scroll;
                if (row >= 0 && row < w->ex.count) hit_row = row;
            }
            m->target_win = hit_win;
            m->target_idx = hit_row;
            if (hit_row >= 0)
            {
                const struct fs_entry *e = &w->ex.entries[hit_row];
                w->ex.sel = hit_row;
                if (e->is_drive)
                {
                    ctx_add( m, "Open", ACT_FS_OPEN, 1 );
                    ctx_add( m, "Open in New Window", ACT_FS_OPEN_NEW_WIN, 1 );
                    ctx_add( m, "", ACT_SEP, 0 );
                    ctx_add( m, "Properties", ACT_FS_PROPS, 1 );
                }
                else if (e->is_dir)
                {
                    ctx_add( m, "Open", ACT_FS_OPEN, 1 );
                    ctx_add( m, "Open in New Window", ACT_FS_OPEN_NEW_WIN, 1 );
                    ctx_add( m, "", ACT_SEP, 0 );
                    ctx_add( m, "Cut", ACT_FS_CUT, 1 );
                    ctx_add( m, "Copy", ACT_FS_COPY, 1 );
                    ctx_add( m, "", ACT_SEP, 0 );
                    ctx_add( m, "Rename", ACT_FS_RENAME, 1 );
                    ctx_add( m, "Delete", ACT_FS_DELETE, 1 );
                    ctx_add( m, "Properties", ACT_FS_PROPS, 1 );
                }
                else if (e->is_exe)
                {
                    ctx_add( m, "Run", ACT_FS_OPEN, 1 );
                    ctx_add( m, "Run as Installer (Handoff)", ACT_FS_RUN_INSTALLER, 1 );
                    ctx_add( m, "Run Windowed", ACT_FS_RUN_WINDOWED, 1 );
                    ctx_add( m, "", ACT_SEP, 0 );
                    ctx_add( m, "Add to Library", ACT_FS_ADD_LIB, 1 );
                    ctx_add( m, "", ACT_SEP, 0 );
                    ctx_add( m, "Cut", ACT_FS_CUT, 1 );
                    ctx_add( m, "Copy", ACT_FS_COPY, 1 );
                    ctx_add( m, "Rename", ACT_FS_RENAME, 1 );
                    ctx_add( m, "Delete", ACT_FS_DELETE, 1 );
                    ctx_add( m, "Properties", ACT_FS_PROPS, 1 );
                }
                else if (e->is_msi)
                {
                    ctx_add( m, "Install (.msi)", ACT_FS_MSI_INSTALL, 1 );
                    ctx_add( m, "Uninstall (.msi)", ACT_FS_MSI_UNINSTALL, 1 );
                    ctx_add( m, "", ACT_SEP, 0 );
                    ctx_add( m, "Cut", ACT_FS_CUT, 1 );
                    ctx_add( m, "Copy", ACT_FS_COPY, 1 );
                    ctx_add( m, "Rename", ACT_FS_RENAME, 1 );
                    ctx_add( m, "Delete", ACT_FS_DELETE, 1 );
                    ctx_add( m, "Properties", ACT_FS_PROPS, 1 );
                }
                else if (e->is_lnk)
                {
                    ctx_add( m, "Open Shortcut", ACT_FS_OPEN, 1 );
                    ctx_add( m, "Run as Installer", ACT_FS_RUN_INSTALLER, 1 );
                    ctx_add( m, "", ACT_SEP, 0 );
                    ctx_add( m, "Cut", ACT_FS_CUT, 1 );
                    ctx_add( m, "Copy", ACT_FS_COPY, 1 );
                    ctx_add( m, "Rename", ACT_FS_RENAME, 1 );
                    ctx_add( m, "Delete", ACT_FS_DELETE, 1 );
                    ctx_add( m, "Properties", ACT_FS_PROPS, 1 );
                }
                else if (e->is_text)
                {
                    ctx_add( m, "Edit in Notepad", ACT_FS_EDIT_NOTEPAD, 1 );
                    ctx_add( m, "Open in Wine Notepad", ACT_FS_WINE_NOTEPAD, 1 );
                    ctx_add( m, "", ACT_SEP, 0 );
                    ctx_add( m, "Cut", ACT_FS_CUT, 1 );
                    ctx_add( m, "Copy", ACT_FS_COPY, 1 );
                    ctx_add( m, "Rename", ACT_FS_RENAME, 1 );
                    ctx_add( m, "Delete", ACT_FS_DELETE, 1 );
                    ctx_add( m, "Properties", ACT_FS_PROPS, 1 );
                }
                else
                {
                    ctx_add( m, "Open in Notepad", ACT_FS_EDIT_NOTEPAD, 1 );
                    ctx_add( m, "", ACT_SEP, 0 );
                    ctx_add( m, "Cut", ACT_FS_CUT, 1 );
                    ctx_add( m, "Copy", ACT_FS_COPY, 1 );
                    ctx_add( m, "Rename", ACT_FS_RENAME, 1 );
                    ctx_add( m, "Delete", ACT_FS_DELETE, 1 );
                    ctx_add( m, "Properties", ACT_FS_PROPS, 1 );
                }
            }
            else if (w->ex.dir[0])
            {
                ctx_add( m, "Paste", ACT_FS_PASTE, d->clip.mode != CLIP_NONE );
                ctx_add( m, "New Folder", ACT_FS_NEW_FOLDER, 1 );
                ctx_add( m, "New Text File", ACT_FS_NEW_TEXT, 1 );
                ctx_add( m, "", ACT_SEP, 0 );
                ctx_add( m, "Open in New Window", ACT_FS_OPEN_NEW_WIN, 1 );
                ctx_add( m, "Refresh", ACT_FS_REFRESH, 1 );
            }
            else
            {
                ctx_add( m, "Refresh Drives", ACT_FS_REFRESH, 1 );
            }
            ctx_finalize( m, x, y );
        }
        return;
    }

    /* Check desktop icons. */
    for (i = d->icon_count - 1; i >= 0; i--)
    {
        SDL_Rect cell = { d->icons[i].x, d->icons[i].y, ICON_CELL_W - 8, ICON_CELL_H - 6 };
        if (pt_in( x, y, cell ))
        {
            const struct desktop_icon *ic = &d->icons[i];
            d->icon_sel = i;
            m->target_idx = i;
            if (ic->kind == ICON_GAME)
            {
                ctx_add( m, "Run", ACT_ICON_OPEN, 1 );
                ctx_add( m, "Run as Installer (Handoff)", ACT_ICON_RUN_INSTALLER, 1 );
                ctx_add( m, "Game Options...", ACT_ICON_OPTIONS, 1 );
                ctx_add( m, "", ACT_SEP, 0 );
                ctx_add( m, "Open File Location", ACT_ICON_OPEN_LOC, 1 );
                ctx_add( m, "Rename", ACT_ICON_RENAME, d->ctx->rename_game != NULL );
                ctx_add( m, "Remove from Library", ACT_ICON_REMOVE_LIB, d->ctx->remove_game != NULL );
                ctx_add( m, "", ACT_SEP, 0 );
                ctx_add( m, "Properties", ACT_ICON_PROPS, 1 );
            }
            else if (ic->kind == ICON_LNK)
            {
                ctx_add( m, "Open", ACT_ICON_OPEN, 1 );
                ctx_add( m, "Run as Installer (Handoff)", ACT_ICON_RUN_INSTALLER, 1 );
                ctx_add( m, "Add to Library", ACT_ICON_ADD_LIB, 1 );
                ctx_add( m, "Open File Location", ACT_ICON_OPEN_LOC, 1 );
                ctx_add( m, "", ACT_SEP, 0 );
                ctx_add( m, "Delete Shortcut", ACT_ICON_DELETE_LNK, 1 );
                ctx_add( m, "Properties", ACT_ICON_PROPS, 1 );
            }
            else
            {
                ctx_add( m, "Open", ACT_ICON_OPEN, 1 );
                ctx_add( m, "Properties", ACT_ICON_PROPS, 1 );
            }
            ctx_finalize( m, x, y );
            return;
        }
    }

    /* Desktop background context menu. */
    ctx_add( m, "Open File Explorer", ACT_DESK_EXPLORER, 1 );
    ctx_add( m, "Open Notepad", ACT_DESK_NOTEPAD, 1 );
    ctx_add( m, "Run Program...", ACT_DESK_RUN, 1 );
    ctx_add( m, "New Folder (C:\\)", ACT_DESK_NEW_FOLDER, 1 );
    ctx_add( m, "", ACT_SEP, 0 );
    ctx_add( m, "Wine Explorer", ACT_DESK_WINE_EXPLORER, 1 );
    ctx_add( m, "Wine Config (winecfg)", ACT_DESK_WINECFG, 1 );
    ctx_add( m, "", ACT_SEP, 0 );
    ctx_add( m, "Refresh Desktop", ACT_DESK_REFRESH, 1 );
    ctx_add( m, "Arrange Icons", ACT_DESK_SORT, 1 );
    ctx_add( m, "System Properties", ACT_DESK_SYSINFO, 1 );
    ctx_add( m, "Autorun Settings", ACT_DESK_SETTINGS, 1 );
    ctx_finalize( m, x, y );
}


static void draw_desktop_icons( struct desktop_state *d )
{
    struct ui *ui = d->ui;
    int i, any_top = win_top_index( d ) >= 0;

    for (i = 0; i < d->icon_count; i++)
    {
        const struct desktop_icon *ic = &d->icons[i];
        int selected = (!any_top && !d->start_open && !d->ctx_menu.open && i == d->icon_sel);
        int ix = ic->x + (ICON_CELL_W - 8 - 44) / 2;
        int iy = ic->y + 6;
        SDL_Rect cell = { ic->x, ic->y, ICON_CELL_W - 8, ICON_CELL_H - 6 };

        if (selected)
        {
            ui_fill( ui, cell.x, cell.y, cell.w, cell.h, COL_SEL_SOFT );
            ui_border( ui, cell.x, cell.y, cell.w, cell.h, 1, COL_WHITE );
        }

        if (ic->kind == ICON_COMPUTER) draw_glyph_computer( ui, ix, iy, 44 );
        else if (ic->kind == ICON_DRIVE_C) draw_glyph_drive( ui, ix, iy, 44 );
        else if (ic->kind == ICON_EXPLORER) draw_glyph_folder( ui, ix, iy, 44 );
        else if (ic->kind == ICON_CONTROL) draw_glyph_control( ui, ix, iy, 44 );
        else if (ic->kind == ICON_GAME)
        {
            struct launcher_desktop_game g;
            SDL_Texture *tex = NULL;
            int tw = 0, th = 0;

            memset( &g, 0, sizeof(g) );
            d->ctx->game_info( d->ctx->opaque, ic->ref_index, &g );
            if (g.icon) { tex = g.icon; tw = g.icon_w; th = g.icon_h; }
            else tex = pe_icon_get( d, ic->path, &tw, &th );

            if (tex) draw_scaled_tex( ui, tex, tw, th, ix, iy, 44 );
            else draw_glyph_exe( ui, ix, iy, 44 );
        }
        else if (ic->kind == ICON_LNK)
        {
            int tw = 0, th = 0;
            SDL_Texture *tex = pe_icon_get( d, ic->path, &tw, &th );

            if (tex) draw_scaled_tex( ui, tex, tw, th, ix, iy, 44 );
            else if (has_ext( ic->path, ".msi" )) draw_glyph_msi( ui, ix, iy, 44 );
            else draw_glyph_exe( ui, ix, iy, 44 );
            draw_shortcut_badge( ui, ix + 1, iy + 31 );
        }

        ui_text_wrapped( ui, ui->small, cell.x + cell.w / 2 + 1, iy + 49, cell.w - 6, 2,
                         ic->label, COL_TEXT_SHAD, 1 );
        ui_text_wrapped( ui, ui->small, cell.x + cell.w / 2, iy + 48, cell.w - 6, 2,
                         ic->label, COL_WHITE, 1 );
    }
}

static void draw_window_frame( struct desktop_state *d, const struct desk_win *w, int focused )
{
    struct ui *ui = d->ui;
    SDL_Rect r = win_active_rect( w ), title, bmin, bmax, bclose, grip;

    win_title_buttons( w, &title, &bmin, &bmax, &bclose, &grip );
    if (!w->maximized)
        ui_fill( ui, r.x + 5, r.y + 5, r.w, r.h, (SDL_Color){ 0, 0, 0, 72 } );

    ui_fill( ui, r.x, r.y, r.w, r.h, COL_FACE );
    draw_bevel_out( ui, r.x, r.y, r.w, r.h );

    ui_gradient( ui, title.x, title.y, title.w, title.h,
                 focused ? COL_TITLE_L : COL_INACT_L,
                 focused ? COL_TITLE_R : COL_INACT_R, 1 );

    if (w->kind == WIN_EXPLORER) draw_glyph_folder( ui, title.x + 6, title.y + 6, 18 );
    else if (w->kind == WIN_NOTEPAD) draw_glyph_file( ui, title.x + 6, title.y + 6, 18 );
    else if (w->kind == WIN_SYSINFO) draw_glyph_computer( ui, title.x + 6, title.y + 6, 18 );
    else draw_glyph_exe( ui, title.x + 6, title.y + 6, 18 );

    ui_text_fit( ui, ui->small, title.x + 28, title.y + (title.h - TTF_FontHeight( ui->small )) / 2,
                 title.w - 110, w->title, COL_WHITE, 0 );

    draw_win_button( ui, bmin, "_", 0, 0 );
    draw_win_button( ui, bmax, w->maximized ? "=" : "[]", 0, 0 );
    ui_fill( ui, bclose.x, bclose.y, bclose.w, bclose.h, COL_CLOSE_R );
    draw_bevel_out( ui, bclose.x, bclose.y, bclose.w, bclose.h );
    ui_text_centered( ui, ui->small, bclose.x + bclose.w / 2,
                      bclose.y + (bclose.h - TTF_FontHeight( ui->small )) / 2, "X", COL_WHITE );

    if (grip.w > 0)
    {
        ui_fill( ui, grip.x + 12, grip.y + 4, 2, 10, COL_SHADOW );
        ui_fill( ui, grip.x + 8, grip.y + 8, 2, 6, COL_SHADOW );
        ui_fill( ui, grip.x + 4, grip.y + 12, 10, 2, COL_SHADOW );
    }
}

static void draw_explorer_win( struct desktop_state *d, struct desk_win *w, int focused )
{
    struct ui *ui = d->ui;
    SDL_Rect r, b_back, b_up, b_drv, b_c, b_z, b_new, b_paste, addr, list, status;
    char dos[256], st_text[160];
    int row_h = 26, visible, i;

    draw_window_frame( d, w, focused );
    explorer_parts( w, &r, &b_back, &b_up, &b_drv, &b_c, &b_z, &b_new, &b_paste, &addr, &list, &status );

    draw_win_button( ui, b_back, "Back", 0, w->ex.hist_pos <= 0 );
    draw_win_button( ui, b_up, "Up", 0, !w->ex.dir[0] );
    draw_win_button( ui, b_drv, "Drives", 0, 0 );
    draw_win_button( ui, b_c, "C:", 0, 0 );
    draw_win_button( ui, b_z, "Z:", 0, 0 );
    draw_win_button( ui, b_new, "New Dir", 0, !w->ex.dir[0] );
    draw_win_button( ui, b_paste, "Paste", 0, !w->ex.dir[0] || d->clip.mode == CLIP_NONE );

    ui_fill( ui, addr.x, addr.y, addr.w, addr.h, COL_LIST_BG );
    draw_bevel_in( ui, addr.x, addr.y, addr.w, addr.h );
    path_to_dos( d, w->ex.dir, dos, sizeof(dos) );
    ui_text_fit( ui, ui->small, addr.x + 8, addr.y + (addr.h - TTF_FontHeight( ui->small )) / 2,
                 addr.w - 16, dos, COL_INK, 0 );

    ui_fill( ui, list.x, list.y, list.w, list.h, COL_LIST_BG );
    draw_bevel_in( ui, list.x, list.y, list.w, list.h );

    visible = (list.h - 8) / row_h;
    if (visible < 1) visible = 1;
    if (w->ex.sel < w->ex.scroll) w->ex.scroll = w->ex.sel;
    if (w->ex.sel >= w->ex.scroll + visible) w->ex.scroll = w->ex.sel - visible + 1;
    if (w->ex.scroll < 0) w->ex.scroll = 0;

    if (w->ex.count == 0)
    {
        ui_text_centered( ui, ui->small, list.x + list.w / 2, list.y + list.h / 2 - 10,
                          "This folder is empty.", COL_INK_DIM );
    }
    for (i = w->ex.scroll; i < w->ex.count && i < w->ex.scroll + visible; i++)
    {
        const struct fs_entry *e = &w->ex.entries[i];
        int ry = list.y + 4 + (i - w->ex.scroll) * row_h;
        int selected = (i == w->ex.sel);
        SDL_Color fg = selected ? COL_WHITE : COL_INK;
        SDL_Color meta_fg = selected ? (SDL_Color){ 216, 228, 255, 255 } : COL_INK_DIM;
        char meta[48] = "";
        int meta_w;

        if (selected) ui_fill( ui, list.x + 3, ry, list.w - 18, row_h - 1, focused ? COL_SEL : COL_SHADOW );
        else if ((i & 1)) ui_fill( ui, list.x + 3, ry, list.w - 18, row_h - 1, COL_LIST_ALT );

        if (e->is_drive) draw_glyph_drive( ui, list.x + 8, ry + 3, 18 );
        else if (e->is_dir) draw_glyph_folder( ui, list.x + 8, ry + 3, 18 );
        else if (e->is_exe)
        {
            int tw = 0, th = 0;
            SDL_Texture *tex = pe_icon_get( d, e->path, &tw, &th );
            if (tex) draw_scaled_tex( ui, tex, tw, th, list.x + 8, ry + 3, 18 );
            else draw_glyph_exe( ui, list.x + 8, ry + 3, 18 );
        }
        else if (e->is_msi) draw_glyph_msi( ui, list.x + 8, ry + 3, 18 );
        else draw_glyph_file( ui, list.x + 8, ry + 3, 18 );

        if (e->is_drive) snprintf( meta, sizeof(meta), "Drive" );
        else if (e->is_dir) snprintf( meta, sizeof(meta), "Folder" );
        else if (e->is_exe)
        {
            char sz[24];
            format_size_bytes( e->size, sz, sizeof(sz) );
            snprintf( meta, sizeof(meta), "%s  %s", looks_like_installer( e->name ) ? "Installer" : "App", sz );
        }
        else if (e->is_msi)
        {
            char sz[24];
            format_size_bytes( e->size, sz, sizeof(sz) );
            snprintf( meta, sizeof(meta), "MSI  %s", sz );
        }
        else if (e->is_lnk) snprintf( meta, sizeof(meta), "Shortcut" );
        else format_size_bytes( e->size, meta, sizeof(meta) );

        meta_w = ui_text_width( ui, ui->small, meta );
        ui_text( ui, ui->small, list.x + list.w - 24 - meta_w,
                 ry + (row_h - TTF_FontHeight( ui->small )) / 2, meta, meta_fg );
        ui_text_fit( ui, ui->small, list.x + 32, ry + (row_h - TTF_FontHeight( ui->small )) / 2,
                     list.w - 64 - meta_w, e->name, fg, 0 );
    }

    if (w->ex.count > visible)
    {
        int sb_x = list.x + list.w - 13, sb_y = list.y + 3, sb_h = list.h - 6;
        int thumb_h = sb_h * visible / w->ex.count;
        int thumb_y;
        if (thumb_h < 22) thumb_h = 22;
        thumb_y = sb_y + (sb_h - thumb_h) * w->ex.scroll / (w->ex.count - visible);
        ui_fill( ui, sb_x, sb_y, 10, sb_h, COL_FACE_ALT );
        ui_fill( ui, sb_x, thumb_y, 10, thumb_h, COL_SHADOW );
    }

    ui_fill( ui, status.x, status.y, status.w, status.h, COL_FACE );
    draw_bevel_in( ui, status.x, status.y, status.w, status.h );
    if (d->clip.mode != CLIP_NONE)
        snprintf( st_text, sizeof(st_text), "%d item%s   |   Clipboard (%s): %s   |   ZL / Right-Click: Menu",
                  w->ex.count, w->ex.count == 1 ? "" : "s",
                  d->clip.mode == CLIP_CUT ? "Cut" : "Copy", d->clip.name );
    else
        snprintf( st_text, sizeof(st_text), "%d item%s   |   Double-click to open/install   |   ZL / Right-Click: Menu",
                  w->ex.count, w->ex.count == 1 ? "" : "s" );
    ui_text_fit( ui, ui->small, status.x + 8, status.y + (status.h - TTF_FontHeight( ui->small )) / 2,
                 status.w - 24, st_text, COL_INK, 0 );
}

static void draw_notepad_win( struct desktop_state *d, struct desk_win *w, int focused )
{
    struct ui *ui = d->ui;
    SDL_Rect b_save, b_edit, b_add, b_del, b_wine, area, status;
    int row_h = 22, visible, i;
    char st[128];

    draw_window_frame( d, w, focused );
    notepad_parts( w, &b_save, &b_edit, &b_add, &b_del, &b_wine, &area, &status );

    draw_win_button( ui, b_save, w->np.modified ? "Save*" : "Save", 0, 0 );
    draw_win_button( ui, b_edit, "Edit Line", 0, w->np.count <= 0 );
    draw_win_button( ui, b_add, "Add Line", 0, w->np.count >= NOTEPAD_MAX_LINES );
    draw_win_button( ui, b_del, "Del Line", 0, w->np.count <= 1 );
    draw_win_button( ui, b_wine, "Wine Notepad", 0, 0 );

    ui_fill( ui, area.x, area.y, area.w, area.h, COL_LIST_BG );
    draw_bevel_in( ui, area.x, area.y, area.w, area.h );

    visible = (area.h - 8) / row_h;
    if (visible < 1) visible = 1;
    if (w->np.sel < w->np.scroll) w->np.scroll = w->np.sel;
    if (w->np.sel >= w->np.scroll + visible) w->np.scroll = w->np.sel - visible + 1;
    if (w->np.scroll < 0) w->np.scroll = 0;

    for (i = w->np.scroll; i < w->np.count && i < w->np.scroll + visible; i++)
    {
        int ry = area.y + 4 + (i - w->np.scroll) * row_h;
        int selected = (i == w->np.sel);
        char lnum[12];

        if (selected) ui_fill( ui, area.x + 3, ry, area.w - 6, row_h, (SDL_Color){ 216, 230, 250, 255 } );
        snprintf( lnum, sizeof(lnum), "%3d", i + 1 );
        ui_text( ui, ui->small, area.x + 8, ry + 2, lnum, COL_INK_DIM );
        ui_fill( ui, area.x + 42, ry, 1, row_h, COL_FACE );
        ui_text_fit( ui, ui->small, area.x + 50, ry + 2, area.w - 58,
                     w->np.lines[i] ? w->np.lines[i] : "", COL_INK, 0 );
    }

    ui_fill( ui, status.x, status.y, status.w, status.h, COL_FACE );
    draw_bevel_in( ui, status.x, status.y, status.w, status.h );
    snprintf( st, sizeof(st), "Line %d / %d   |   %s",
              w->np.sel + 1, w->np.count, w->np.path[0] ? w->np.path : "Unsaved buffer" );
    ui_text_fit( ui, ui->small, status.x + 8, status.y + (status.h - TTF_FontHeight( ui->small )) / 2,
                 status.w - 24, st, COL_INK, 0 );
}

static void draw_properties_win( struct desktop_state *d, struct desk_win *w, int focused )
{
    struct ui *ui = d->ui;
    SDL_Rect r = win_active_rect( w );
    int x = r.x + 18, y = r.y + TITLEBAR_H + 18, vw = r.w - 136;
    SDL_Rect b1, b2, b3, b4;

    draw_window_frame( d, w, focused );

    if (w->pr.is_dir) draw_glyph_folder( ui, x, y, 42 );
    else if (w->pr.is_exe)
    {
        int tw = 0, th = 0;
        SDL_Texture *tex = pe_icon_get( d, w->pr.path, &tw, &th );
        if (tex) draw_scaled_tex( ui, tex, tw, th, x, y, 42 );
        else draw_glyph_exe( ui, x, y, 42 );
    }
    else if (w->pr.is_msi) draw_glyph_msi( ui, x, y, 42 );
    else draw_glyph_file( ui, x, y, 42 );

    ui_text_fit( ui, ui->normal, x + 54, y + 6, r.w - 86, w->pr.title, COL_INK, 0 );
    y += 54;
    ui_fill( ui, x, y, r.w - 36, 1, COL_SHADOW );
    ui_fill( ui, x, y + 1, r.w - 36, 1, COL_HILITE );
    y += 14;

    ui_text( ui, ui->small, x, y, "Type:", COL_INK_DIM );
    ui_text_fit( ui, ui->small, x + 96, y, vw, w->pr.type_str, COL_INK, 0 ); y += 26;

    ui_text( ui, ui->small, x, y, "Windows:", COL_INK_DIM );
    ui_text_fit( ui, ui->small, x + 96, y, vw, w->pr.dos, COL_INK, 0 ); y += 26;

    ui_text( ui, ui->small, x, y, "Storage:", COL_INK_DIM );
    ui_text_fit( ui, ui->small, x + 96, y, vw, w->pr.path, COL_INK, 0 ); y += 26;

    ui_text( ui, ui->small, x, y, "Size:", COL_INK_DIM );
    ui_text_fit( ui, ui->small, x + 96, y, vw, w->pr.size_str, COL_INK, 0 ); y += 26;

    ui_text( ui, ui->small, x, y, "Binary:", COL_INK_DIM );
    ui_text_fit( ui, ui->small, x + 96, y, vw, w->pr.arch_str, COL_INK, 0 ); y += 26;

    if (w->pr.args[0])
    {
        ui_text( ui, ui->small, x, y, "Args:", COL_INK_DIM );
        ui_text_fit( ui, ui->small, x + 96, y, vw, w->pr.args, COL_INK, 0 );
    }

    b1 = (SDL_Rect){ r.x + 16, r.y + r.h - 42, 92, 28 };
    b2 = (SDL_Rect){ r.x + 116, r.y + r.h - 42, 128, 28 };
    b3 = (SDL_Rect){ r.x + 252, r.y + r.h - 42, 114, 28 };
    b4 = (SDL_Rect){ r.x + r.w - 94, r.y + r.h - 42, 78, 28 };

    draw_win_button( ui, b1, w->pr.is_msi ? "Install" : "Open", 0, !w->pr.path[0] );
    draw_win_button( ui, b2, "Run Installer", 0, !(w->pr.is_exe || w->pr.is_msi || w->pr.is_lnk) );
    draw_win_button( ui, b3, w->pr.game_index >= 0 ? "Options..." : "Add Library", 0,
                     !(w->pr.game_index >= 0 || w->pr.is_exe) );
    draw_win_button( ui, b4, "Close", 0, 0 );
}

static void draw_run_win( struct desktop_state *d, struct desk_win *w, int focused )
{
    struct ui *ui = d->ui;
    SDL_Rect r = win_active_rect( w );
    int x = r.x + 18, y = r.y + TITLEBAR_H + 16;
    SDL_Rect f_path = { x, y + 40, r.w - 134, 28 };
    SDL_Rect b_browse = { r.x + r.w - 108, y + 40, 90, 28 };
    SDL_Rect f_args = { x, y + 96, r.w - 36, 28 };
    SDL_Rect c_inst = { x, y + 138, 224, 26 };
    SDL_Rect c_win  = { x + 236, y + 138, 170, 26 };
    SDL_Rect b_ok   = { r.x + r.w - 188, r.y + r.h - 42, 80, 28 };
    SDL_Rect b_canc = { r.x + r.w - 98,  r.y + r.h - 42, 80, 28 };

    draw_window_frame( d, w, focused );

    ui_text_fit( ui, ui->small, x, y, r.w - 36,
                 "Enter a Windows path (C:\\...) or SD path to run an .exe or .msi:", COL_INK, 0 );
    ui_text( ui, ui->small, x, y + 20, "Program (click box to edit):", COL_INK_DIM );
    ui_fill( ui, f_path.x, f_path.y, f_path.w, f_path.h, COL_LIST_BG );
    draw_bevel_in( ui, f_path.x, f_path.y, f_path.w, f_path.h );
    ui_text_fit( ui, ui->small, f_path.x + 6, f_path.y + 4, f_path.w - 12, w->rn.path, COL_INK, 0 );
    draw_win_button( ui, b_browse, "Browse...", 0, 0 );

    ui_text( ui, ui->small, x, y + 76, "Arguments (optional, click to edit):", COL_INK_DIM );
    ui_fill( ui, f_args.x, f_args.y, f_args.w, f_args.h, COL_LIST_BG );
    draw_bevel_in( ui, f_args.x, f_args.y, f_args.w, f_args.h );
    ui_text_fit( ui, ui->small, f_args.x + 6, f_args.y + 4, f_args.w - 12,
                 w->rn.args[0] ? w->rn.args : "(none)", w->rn.args[0] ? COL_INK : COL_INK_DIM, 0 );

    draw_win_button( ui, c_inst, w->rn.installer_mode ? "[x] Installer Handoff" : "[ ] Installer Handoff",
                     w->rn.installer_mode, 0 );
    draw_win_button( ui, c_win, w->rn.windowed_mode ? "[x] Windowed Mode" : "[ ] Windowed Mode",
                     w->rn.windowed_mode, 0 );

    draw_win_button( ui, b_ok, "OK", 0, !w->rn.path[0] );
    draw_win_button( ui, b_canc, "Cancel", 0, 0 );
}

static void draw_sysinfo_win( struct desktop_state *d, struct desk_win *w, int focused )
{
    struct ui *ui = d->ui;
    SDL_Rect r = win_active_rect( w );
    int x = r.x + 18, y = r.y + TITLEBAR_H + 16;
    struct statvfs vfs;
    char buf[160], free_s[32], tot_s[32];
    SDL_Rect bt1, bt2, bt3, bt4;

    draw_window_frame( d, w, focused );

    draw_glyph_computer( ui, x, y, 48 );
    ui_text( ui, ui->normal, x + 62, y + 4, "Autorun Windows Environment", COL_INK );
    snprintf( buf, sizeof(buf), "Build %s   |   Wine 11.18 on Horizon OS",
              d->ctx->build ? d->ctx->build : "dev" );
    ui_text_fit( ui, ui->small, x + 62, y + 32, r.w - 92, buf, COL_INK_DIM, 0 );
    y += 62;
    ui_fill( ui, x, y, r.w - 36, 1, COL_SHADOW );
    ui_fill( ui, x, y + 1, r.w - 36, 1, COL_HILITE );
    y += 14;

    ui_text( ui, ui->small, x, y, "CPU Engine:", COL_INK_DIM );
    ui_text_fit( ui, ui->small, x + 152, y, r.w - 186, "FEX-2612 (AMD64) + Box64 (x86) + Native ARM64", COL_INK, 0 );
    y += 26;

    ui_text( ui, ui->small, x, y, "Graphics:", COL_INK_DIM );
    ui_text_fit( ui, ui->small, x + 152, y, r.w - 186, "Mesa NVK Vulkan + DXVK / VKD3D / WineD3D", COL_INK, 0 );
    y += 26;

    ui_text( ui, ui->small, x, y, "Address Space:", COL_INK_DIM );
    snprintf( buf, sizeof(buf), "%d-bit (%s)",
              d->ctx->address_space_bits ? d->ctx->address_space_bits : 39,
              d->ctx->emummc ? "emuMMC" : "Host / sysMMC" );
    ui_text_fit( ui, ui->small, x + 152, y, r.w - 186, buf, COL_INK, 0 );
    y += 26;

    ui_text( ui, ui->small, x, y, "Process Mode:", COL_INK_DIM );
    ui_text_fit( ui, ui->small, x + 152, y, r.w - 186, "Installer Child-Process Handoff (.exe / .msi)", COL_INK, 0 );
    y += 30;

    ui_text( ui, ui->small, x, y, "Storage Volumes:", COL_INK );
    y += 24;
    if (!statvfs( d->ctx->drive_c, &vfs ))
    {
        unsigned long long tot = (unsigned long long)vfs.f_blocks * vfs.f_frsize;
        unsigned long long avail = (unsigned long long)vfs.f_bavail * vfs.f_frsize;
        format_size_bytes( avail, free_s, sizeof(free_s) );
        format_size_bytes( tot, tot_s, sizeof(tot_s) );
        snprintf( buf, sizeof(buf), "C: / Z: (SD Card)   %s free of %s", free_s, tot_s );
    }
    else
        snprintf( buf, sizeof(buf), "C: / Z: (SD Card)   Mounted" );
    ui_text_fit( ui, ui->small, x + 14, y, r.w - 46, buf, COL_INK, 0 );
    y += 22;

    if (d->usb_count > 0)
    {
        snprintf( buf, sizeof(buf), "USB Storage: %d drive(s) mounted (%c: ..)", d->usb_count, d->usb[0].drive );
        ui_text_fit( ui, ui->small, x + 14, y, r.w - 46, buf, COL_INK, 0 );
    }
    else
    {
        ui_text_fit( ui, ui->small, x + 14, y, r.w - 46, "USB Storage: None connected", COL_INK_DIM, 0 );
    }

    y = r.y + r.h - 76;
    ui_text( ui, ui->small, x, y, "Quick Launch Native Wine Tools:", COL_INK );
    y += 24;
    bt1 = (SDL_Rect){ x, y, 142, 28 };
    bt2 = (SDL_Rect){ x + 154, y, 142, 28 };
    bt3 = (SDL_Rect){ x + 308, y, 142, 28 };
    bt4 = (SDL_Rect){ x + 462, y, 142, 28 };
    draw_win_button( ui, bt1, "winecfg", 0, 0 );
    draw_win_button( ui, bt2, "regedit", 0, 0 );
    draw_win_button( ui, bt3, "taskmgr", 0, 0 );
    draw_win_button( ui, bt4, "cmd.exe", 0, 0 );
}

static void draw_start_menu( struct desktop_state *d )
{
    static const char *const labels[START_COUNT] =
    {
        "Programs  >",
        "Windows Tools  >",
        "File Explorer",
        "Notepad",
        "Run...",
        "Control Panel",
        "System Info",
        "Autorun Launcher",
        "Shut Down...",
    };
    struct ui *ui = d->ui;
    SDL_Rect r = start_menu_rect();
    int i, y;

    if (!d->start_open) return;

    ui_fill( ui, r.x + 4, r.y + 4, r.w, r.h, (SDL_Color){ 0, 0, 0, 72 } );
    ui_fill( ui, r.x, r.y, r.w, r.h, COL_FACE );
    draw_bevel_out( ui, r.x, r.y, r.w, r.h );

    ui_gradient( ui, r.x + 3, r.y + 3, 36, r.h - 6, COL_TITLE_L, COL_TITLE_R, 0 );
    ui_text_centered( ui, ui->small, r.x + 21, r.y + r.h - 28, "NX", COL_WHITE );

    y = r.y + 8;
    for (i = 0; i < START_COUNT; i++)
    {
        SDL_Rect row = { r.x + 41, y, r.w - 45, 32 };
        int selected = (i == d->start_sel);
        SDL_Color fg = selected ? COL_WHITE : COL_INK;

        if (i == START_LAUNCHER)
        {
            ui_fill( ui, row.x + 4, y, row.w - 8, 1, COL_SHADOW );
            ui_fill( ui, row.x + 4, y + 1, row.w - 8, 1, COL_HILITE );
            y += 6;
            row.y = y;
        }
        if (selected) ui_fill( ui, row.x, row.y, row.w, row.h, COL_SEL );
        ui_text_fit( ui, ui->small, row.x + 10, row.y + (row.h - TTF_FontHeight( ui->small )) / 2,
                     row.w - 18, labels[i], fg, 0 );
        y += 34;
    }

    if (d->sub_mode == 1)
    {
        SDL_Rect sub = start_submenu_rect( d );
        int games = d->ctx->game_count ? d->ctx->game_count( d->ctx->opaque ) : 0;
        int total = start_programs_count( d );
        int visible = 12, shown = 0, idx = 0;

        ui_fill( ui, sub.x + 4, sub.y + 4, sub.w, sub.h, (SDL_Color){ 0, 0, 0, 72 } );
        ui_fill( ui, sub.x, sub.y, sub.w, sub.h, COL_FACE );
        draw_bevel_out( ui, sub.x, sub.y, sub.w, sub.h );

        if (total == 0)
        {
            ui_text( ui, ui->small, sub.x + 12, sub.y + 10, "(No programs installed)", COL_INK_DIM );
            return;
        }
        if (d->sub_sel < d->sub_scroll) d->sub_scroll = d->sub_sel;
        if (d->sub_sel >= d->sub_scroll + visible) d->sub_scroll = d->sub_sel - visible + 1;

        for (i = 0; i < games && shown < visible; i++, idx++)
        {
            if (idx < d->sub_scroll) continue;
            {
                struct launcher_desktop_game g;
                SDL_Rect row = { sub.x + 4, sub.y + 6 + shown * 30, sub.w - 8, 28 };
                int selected = (idx == d->sub_sel);

                memset( &g, 0, sizeof(g) );
                d->ctx->game_info( d->ctx->opaque, i, &g );
                if (selected) ui_fill( ui, row.x, row.y, row.w, row.h, COL_SEL );
                if (g.icon) draw_scaled_tex( ui, g.icon, g.icon_w, g.icon_h, row.x + 6, row.y + 5, 18 );
                else draw_glyph_exe( ui, row.x + 6, row.y + 5, 18 );
                ui_text_fit( ui, ui->small, row.x + 30, row.y + (row.h - TTF_FontHeight( ui->small )) / 2,
                             row.w - 38, g.title, selected ? COL_WHITE : COL_INK, 0 );
                shown++;
            }
        }
        for (i = 0; i < d->icon_count && shown < visible; i++)
        {
            if (d->icons[i].kind != ICON_LNK) continue;
            if (idx++ < d->sub_scroll) continue;
            {
                SDL_Rect row = { sub.x + 4, sub.y + 6 + shown * 30, sub.w - 8, 28 };
                int selected = (idx - 1 == d->sub_sel);
                int tw = 0, th = 0;
                SDL_Texture *tex = pe_icon_get( d, d->icons[i].path, &tw, &th );

                if (selected) ui_fill( ui, row.x, row.y, row.w, row.h, COL_SEL );
                if (tex) draw_scaled_tex( ui, tex, tw, th, row.x + 6, row.y + 5, 18 );
                else draw_glyph_exe( ui, row.x + 6, row.y + 5, 18 );
                ui_text_fit( ui, ui->small, row.x + 30, row.y + (row.h - TTF_FontHeight( ui->small )) / 2,
                             row.w - 38, d->icons[i].label, selected ? COL_WHITE : COL_INK, 0 );
                shown++;
            }
        }
    }
    else if (d->sub_mode == 2)
    {
        SDL_Rect sub = start_submenu_rect( d );

        ui_fill( ui, sub.x + 4, sub.y + 4, sub.w, sub.h, (SDL_Color){ 0, 0, 0, 72 } );
        ui_fill( ui, sub.x, sub.y, sub.w, sub.h, COL_FACE );
        draw_bevel_out( ui, sub.x, sub.y, sub.w, sub.h );
        for (i = 0; i < WINE_TOOL_COUNT; i++)
        {
            SDL_Rect row = { sub.x + 4, sub.y + 6 + i * 30, sub.w - 8, 28 };
            int selected = (i == d->sub_sel);

            if (selected) ui_fill( ui, row.x, row.y, row.w, row.h, COL_SEL );
            draw_glyph_exe( ui, row.x + 6, row.y + 5, 18 );
            ui_text_fit( ui, ui->small, row.x + 30, row.y + (row.h - TTF_FontHeight( ui->small )) / 2,
                         row.w - 38, wine_tools[i].label, selected ? COL_WHITE : COL_INK, 0 );
        }
    }
}

static void draw_context_menu( struct desktop_state *d )
{
    struct ui *ui = d->ui;
    const struct ctx_menu *m = &d->ctx_menu;
    int i, y;

    if (!m->open) return;
    ui_fill( ui, m->x + 3, m->y + 3, m->w, m->h, (SDL_Color){ 0, 0, 0, 72 } );
    ui_fill( ui, m->x, m->y, m->w, m->h, COL_FACE );
    draw_bevel_out( ui, m->x, m->y, m->w, m->h );

    y = m->y + 4;
    for (i = 0; i < m->count; i++)
    {
        if (m->items[i].action == ACT_SEP)
        {
            ui_fill( ui, m->x + 6, y + 3, m->w - 12, 1, COL_SHADOW );
            ui_fill( ui, m->x + 6, y + 4, m->w - 12, 1, COL_HILITE );
            y += 9;
        }
        else
        {
            int selected = (i == m->sel && m->items[i].enabled);
            SDL_Color fg = !m->items[i].enabled ? COL_INK_DIM : selected ? COL_WHITE : COL_INK;

            if (selected) ui_fill( ui, m->x + 3, y, m->w - 6, 26, COL_SEL );
            ui_text_fit( ui, ui->small, m->x + 14, y + (26 - TTF_FontHeight( ui->small )) / 2,
                         m->w - 22, m->items[i].label, fg, 0 );
            y += 26;
        }
    }
}

static void draw_taskbar( struct desktop_state *d )
{
    struct ui *ui = d->ui;
    SDL_Rect sb = start_button_rect();
    SDL_Rect lb = taskbar_launcher_rect();
    SDL_Rect tray = { SCREEN_W - 118, DESK_H + 6, 112, TASKBAR_H - 12 };
    int hour = 12, minute = 0, battery = 100, charging = 0;
    int status, i, top = win_top_index( d );
    char clock_buf[32];

    ui_fill( ui, 0, DESK_H, SCREEN_W, TASKBAR_H, COL_FACE );
    ui_fill( ui, 0, DESK_H, SCREEN_W, 1, COL_HILITE );
    ui_fill( ui, 0, DESK_H + 1, SCREEN_W, 1, COL_LIGHT );

    ui_fill( ui, sb.x, sb.y, sb.w, sb.h, d->start_open ? COL_FACE_ALT : COL_FACE );
    if (d->start_open) draw_bevel_in( ui, sb.x, sb.y, sb.w, sb.h );
    else draw_bevel_out( ui, sb.x, sb.y, sb.w, sb.h );
    draw_windows_flag( ui, sb.x + 10, sb.y + (sb.h - 16) / 2, 16 );
    ui_text( ui, ui->small, sb.x + 32, sb.y + (sb.h - TTF_FontHeight( ui->small )) / 2, "Start", COL_INK );

    for (i = 0; i < d->z_count; i++)
    {
        int widx = d->z_order[i];
        const struct desk_win *w = &d->wins[widx];
        SDL_Rect wb = taskbar_win_rect( d, i );
        int pressed = (widx == top && !w->minimized);

        ui_fill( ui, wb.x, wb.y, wb.w, wb.h, pressed ? COL_FACE_ALT : COL_FACE );
        if (pressed) draw_bevel_in( ui, wb.x, wb.y, wb.w, wb.h );
        else draw_bevel_out( ui, wb.x, wb.y, wb.w, wb.h );
        if (w->kind == WIN_EXPLORER) draw_glyph_folder( ui, wb.x + 6, wb.y + 7, 16 );
        else if (w->kind == WIN_NOTEPAD) draw_glyph_file( ui, wb.x + 6, wb.y + 7, 16 );
        else if (w->kind == WIN_SYSINFO) draw_glyph_computer( ui, wb.x + 6, wb.y + 7, 16 );
        else draw_glyph_exe( ui, wb.x + 6, wb.y + 7, 16 );
        ui_text_fit( ui, ui->small, wb.x + 26, wb.y + (wb.h - TTF_FontHeight( ui->small )) / 2,
                     wb.w - 32, w->title, w->minimized ? COL_INK_DIM : COL_INK, 0 );
    }

    draw_win_button( ui, lb, "Launcher", 0, 0 );

    ui_fill( ui, tray.x, tray.y, tray.w, tray.h, COL_FACE );
    draw_bevel_in( ui, tray.x, tray.y, tray.w, tray.h );
    status = launcher_platform_status( &hour, &minute, &battery, &charging );
    if (status & LAUNCHER_STATUS_CLOCK)
        snprintf( clock_buf, sizeof(clock_buf), "%02d:%02d", hour, minute );
    else
        snprintf( clock_buf, sizeof(clock_buf), "12:00" );
    if (status & LAUNCHER_STATUS_BATTERY)
    {
        char full[32];
        snprintf( full, sizeof(full), "%s %d%%", clock_buf, battery );
        ui_text_centered( ui, ui->small, tray.x + tray.w / 2,
                          tray.y + (tray.h - TTF_FontHeight( ui->small )) / 2, full, COL_INK );
    }
    else
    {
        ui_text_centered( ui, ui->small, tray.x + tray.w / 2,
                          tray.y + (tray.h - TTF_FontHeight( ui->small )) / 2, clock_buf, COL_INK );
    }
}


static int activate_desktop_icon( struct desktop_state *d, int idx, int force_installer,
                                  char *target, size_t size )
{
    const struct desktop_icon *ic;

    if (idx < 0 || idx >= d->icon_count) return 0;
    ic = &d->icons[idx];
    switch (ic->kind)
    {
    case ICON_COMPUTER:
        open_explorer_win( d, "" );
        return 0;
    case ICON_DRIVE_C:
    case ICON_EXPLORER:
        open_explorer_win( d, d->ctx->drive_c );
        return 0;
    case ICON_CONTROL:
        d->ctx->open_settings( d->ctx->opaque );
        rebuild_desktop_icons( d, 1 );
        return 0;
    case ICON_GAME:
        if (force_installer)
            return desktop_launch( d, ic->path, NULL, NULL, 1, 1, 1, target, size );
        return d->ctx->launch_game( d->ctx->opaque, ic->ref_index, target, size );
    case ICON_LNK:
        if (ic->ref_index >= 0 && ic->ref_index < d->lnk_count)
            return launch_lnk_entry( d, &d->lnks[ic->ref_index], force_installer, target, size );
        return 0;
    }
    return 0;
}

static int activate_explorer_entry( struct desktop_state *d, struct desk_win *w, int idx,
                                    int force_installer, int force_windowed,
                                    char *target, size_t size )
{
    const struct fs_entry *e;

    if (idx < 0 || idx >= w->ex.count) return 0;
    e = &w->ex.entries[idx];
    if (e->is_dir)
    {
        char next[512];
        snprintf( next, sizeof(next), "%s", e->path );
        explorer_load_dir( d, w, next, 1 );
        return 0;
    }
    return launch_file_auto( d, e->path, force_installer, force_windowed, target, size );
}

static void fs_do_new_folder( struct desktop_state *d, const char *parent_dir )
{
    char name[128] = "New Folder", full[512];
    size_t plen;

    if (!parent_dir || !parent_dir[0]) return;
    if (!launcher_platform_prompt( "New folder name", name, name, sizeof(name) ) || !name[0]) return;
    plen = strlen( parent_dir );
    if (plen > 0 && parent_dir[plen - 1] == '/')
        snprintf( full, sizeof(full), "%s%s", parent_dir, name );
    else
        snprintf( full, sizeof(full), "%s/%s", parent_dir, name );
    if (mkdir( full, 0755 ))
        ui_toast( d->ui, "Could not create folder", 1800 );
    else
    {
        ui_toast( d->ui, "Folder created", 1400 );
        explorer_refresh_all( d );
    }
}

static void fs_do_new_text( struct desktop_state *d, const char *parent_dir )
{
    char name[128] = "notes.txt", full[512];
    size_t plen;
    FILE *f;

    if (!parent_dir || !parent_dir[0]) return;
    if (!launcher_platform_prompt( "New text file name", name, name, sizeof(name) ) || !name[0]) return;
    plen = strlen( parent_dir );
    if (plen > 0 && parent_dir[plen - 1] == '/')
        snprintf( full, sizeof(full), "%s%s", parent_dir, name );
    else
        snprintf( full, sizeof(full), "%s/%s", parent_dir, name );
    if ((f = fopen( full, "w" )))
    {
        fclose( f );
        explorer_refresh_all( d );
        open_notepad_win( d, full );
    }
    else
        ui_toast( d->ui, "Could not create file", 1800 );
}

static void fs_do_paste( struct desktop_state *d, const char *dest_dir )
{
    char dst[512];
    size_t dlen;
    int ok;

    if (d->clip.mode == CLIP_NONE || !dest_dir || !dest_dir[0]) return;
    dlen = strlen( dest_dir );
    if (dlen > 0 && dest_dir[dlen - 1] == '/')
        snprintf( dst, sizeof(dst), "%s%s", dest_dir, d->clip.name );
    else
        snprintf( dst, sizeof(dst), "%s/%s", dest_dir, d->clip.name );

    if (!strcmp( dst, d->clip.path ) || path_exists( dst ))
    {
        if (dlen > 0 && dest_dir[dlen - 1] == '/')
            snprintf( dst, sizeof(dst), "%sCopy of %s", dest_dir, d->clip.name );
        else
            snprintf( dst, sizeof(dst), "%s/Copy of %s", dest_dir, d->clip.name );
    }

    if (d->clip.mode == CLIP_CUT)
    {
        ok = !rename( d->clip.path, dst );
        if (!ok) ok = copy_recursive( d->clip.path, dst, 0 ) && remove_recursive( d->clip.path, 0 );
        if (ok) d->clip.mode = CLIP_NONE;
    }
    else
    {
        ok = copy_recursive( d->clip.path, dst, 0 );
    }

    ui_toast( d->ui, ok ? "Pasted" : "Paste failed", 1600 );
    explorer_refresh_all( d );
}

static int execute_context_action( struct desktop_state *d, enum ctx_action act,
                                   int target_win, int target_idx, char *target, size_t size )
{
    struct desk_win *w = (target_win >= 0 && target_win < WIN_MAX && d->wins[target_win].active)
                         ? &d->wins[target_win] : NULL;

    switch (act)
    {
    case ACT_DESK_NEW_FOLDER:
        fs_do_new_folder( d, d->ctx->drive_c );
        return 0;
    case ACT_DESK_EXPLORER:
        open_explorer_win( d, d->ctx->drive_c );
        return 0;
    case ACT_DESK_NOTEPAD:
        open_notepad_win( d, NULL );
        return 0;
    case ACT_DESK_RUN:
        open_run_win( d, NULL );
        return 0;
    case ACT_DESK_WINE_EXPLORER:
        return launch_wine_tool_by_name( d, "explorer.exe", NULL, target, size );
    case ACT_DESK_WINECFG:
        return launch_wine_tool_by_name( d, "winecfg.exe", NULL, target, size );
    case ACT_DESK_REFRESH:
        pe_icon_cache_clear( d );
        rebuild_desktop_icons( d, 1 );
        explorer_refresh_all( d );
        ui_toast( d->ui, "Desktop refreshed", 1200 );
        return 0;
    case ACT_DESK_SORT:
        arrange_desktop_icons( d );
        return 0;
    case ACT_DESK_SYSINFO:
        open_sysinfo_win( d );
        return 0;
    case ACT_DESK_SETTINGS:
        d->ctx->open_settings( d->ctx->opaque );
        rebuild_desktop_icons( d, 1 );
        return 0;

    case ACT_ICON_OPEN:
        return activate_desktop_icon( d, target_idx, 0, target, size );
    case ACT_ICON_RUN_INSTALLER:
        return activate_desktop_icon( d, target_idx, 1, target, size );
    case ACT_ICON_OPTIONS:
        if (target_idx >= 0 && target_idx < d->icon_count && d->icons[target_idx].kind == ICON_GAME)
        {
            if (d->ctx->game_options( d->ctx->opaque, d->icons[target_idx].ref_index, target, size ))
                return 1;
            rebuild_desktop_icons( d, 1 );
        }
        return 0;
    case ACT_ICON_ADD_LIB:
        if (target_idx >= 0 && target_idx < d->icon_count && d->icons[target_idx].path[0])
        {
            if (d->ctx->add_path( d->ctx->opaque, d->icons[target_idx].path ))
            {
                rebuild_desktop_icons( d, 1 );
                ui_toast( d->ui, "Added to Library", 1500 );
            }
        }
        return 0;
    case ACT_ICON_RENAME:
        if (target_idx >= 0 && target_idx < d->icon_count &&
            d->icons[target_idx].kind == ICON_GAME && d->ctx->rename_game)
        {
            char name[128];
            snprintf( name, sizeof(name), "%s", d->icons[target_idx].label );
            if (launcher_platform_prompt( "Rename program", name, name, sizeof(name) ) && name[0])
            {
                d->ctx->rename_game( d->ctx->opaque, d->icons[target_idx].ref_index, name );
                rebuild_desktop_icons( d, 1 );
            }
        }
        return 0;
    case ACT_ICON_REMOVE_LIB:
        if (target_idx >= 0 && target_idx < d->icon_count &&
            d->icons[target_idx].kind == ICON_GAME && d->ctx->remove_game)
        {
            if (ui_confirm( d->ui, "Remove from Library", "Remove this game from the Autorun library?", "Remove" ))
            {
                d->ctx->remove_game( d->ctx->opaque, d->icons[target_idx].ref_index );
                rebuild_desktop_icons( d, 1 );
            }
        }
        return 0;
    case ACT_ICON_DELETE_LNK:
        if (target_idx >= 0 && target_idx < d->icon_count && d->icons[target_idx].kind == ICON_LNK)
        {
            int lidx = d->icons[target_idx].ref_index;
            if (lidx >= 0 && lidx < d->lnk_count &&
                ui_confirm( d->ui, "Delete Shortcut", "Delete this Windows Desktop .lnk shortcut?", "Delete" ))
            {
                remove( d->lnks[lidx].lnk_path );
                rebuild_desktop_icons( d, 1 );
            }
        }
        return 0;
    case ACT_ICON_OPEN_LOC:
        if (target_idx >= 0 && target_idx < d->icon_count && d->icons[target_idx].path[0])
        {
            char dir[512];
            path_dirname( d->icons[target_idx].path, dir, sizeof(dir) );
            open_explorer_win( d, dir );
        }
        return 0;
    case ACT_ICON_PROPS:
        if (target_idx >= 0 && target_idx < d->icon_count)
        {
            const struct desktop_icon *ic = &d->icons[target_idx];
            if (ic->kind == ICON_COMPUTER)
                open_sysinfo_win( d );
            else if (ic->kind == ICON_LNK && ic->ref_index >= 0 && ic->ref_index < d->lnk_count)
                open_properties_win( d, ic->label, ic->path, 0, -1,
                                     d->lnks[ic->ref_index].args, d->lnks[ic->ref_index].cwd );
            else
                open_properties_win( d, ic->label, ic->path, ic->kind != ICON_GAME,
                                     ic->kind == ICON_GAME ? ic->ref_index : -1, NULL, NULL );
        }
        return 0;

    case ACT_FS_OPEN:
        if (w && w->kind == WIN_EXPLORER)
            return activate_explorer_entry( d, w, target_idx, 0, 0, target, size );
        return 0;
    case ACT_FS_OPEN_NEW_WIN:
        if (w && w->kind == WIN_EXPLORER)
        {
            if (target_idx >= 0 && target_idx < w->ex.count && w->ex.entries[target_idx].is_dir)
                open_explorer_win( d, w->ex.entries[target_idx].path );
            else
                open_explorer_win( d, w->ex.dir );
        }
        return 0;
    case ACT_FS_RUN_INSTALLER:
        if (w && w->kind == WIN_EXPLORER)
            return activate_explorer_entry( d, w, target_idx, 1, 1, target, size );
        return 0;
    case ACT_FS_RUN_WINDOWED:
        if (w && w->kind == WIN_EXPLORER)
            return activate_explorer_entry( d, w, target_idx, 0, 1, target, size );
        return 0;
    case ACT_FS_MSI_INSTALL:
        if (w && w->kind == WIN_EXPLORER && target_idx >= 0 && target_idx < w->ex.count)
            return launch_msi_package( d, w->ex.entries[target_idx].path, 0, target, size );
        return 0;
    case ACT_FS_MSI_UNINSTALL:
        if (w && w->kind == WIN_EXPLORER && target_idx >= 0 && target_idx < w->ex.count)
            return launch_msi_package( d, w->ex.entries[target_idx].path, 1, target, size );
        return 0;
    case ACT_FS_EDIT_NOTEPAD:
        if (w && w->kind == WIN_EXPLORER && target_idx >= 0 && target_idx < w->ex.count)
            open_notepad_win( d, w->ex.entries[target_idx].path );
        return 0;
    case ACT_FS_WINE_NOTEPAD:
        if (w && w->kind == WIN_EXPLORER && target_idx >= 0 && target_idx < w->ex.count)
        {
            char dos[256], arg[320];
            path_to_dos( d, w->ex.entries[target_idx].path, dos, sizeof(dos) );
            snprintf( arg, sizeof(arg), "\"%s\"", dos );
            return launch_wine_tool_by_name( d, "notepad.exe", arg, target, size );
        }
        return 0;
    case ACT_FS_ADD_LIB:
        if (w && w->kind == WIN_EXPLORER && target_idx >= 0 && target_idx < w->ex.count)
        {
            if (d->ctx->add_path( d->ctx->opaque, w->ex.entries[target_idx].path ))
            {
                rebuild_desktop_icons( d, 1 );
                ui_toast( d->ui, "Added to Library", 1500 );
            }
        }
        return 0;
    case ACT_FS_CUT:
    case ACT_FS_COPY:
        if (w && w->kind == WIN_EXPLORER && target_idx >= 0 && target_idx < w->ex.count)
        {
            const struct fs_entry *e = &w->ex.entries[target_idx];
            d->clip.mode = act == ACT_FS_CUT ? CLIP_CUT : CLIP_COPY;
            snprintf( d->clip.path, sizeof(d->clip.path), "%s", e->path );
            snprintf( d->clip.name, sizeof(d->clip.name), "%s", e->name );
            d->clip.is_dir = e->is_dir;
            ui_toast( d->ui, act == ACT_FS_CUT ? "Cut to clipboard" : "Copied to clipboard", 1300 );
        }
        return 0;
    case ACT_FS_PASTE:
        if (w && w->kind == WIN_EXPLORER) fs_do_paste( d, w->ex.dir );
        return 0;
    case ACT_FS_NEW_FOLDER:
        if (w && w->kind == WIN_EXPLORER) fs_do_new_folder( d, w->ex.dir );
        return 0;
    case ACT_FS_NEW_TEXT:
        if (w && w->kind == WIN_EXPLORER) fs_do_new_text( d, w->ex.dir );
        return 0;
    case ACT_FS_RENAME:
        if (w && w->kind == WIN_EXPLORER && target_idx >= 0 && target_idx < w->ex.count)
        {
            const struct fs_entry *e = &w->ex.entries[target_idx];
            char name[128], dst[512];
            size_t dlen = strlen( w->ex.dir );
            snprintf( name, sizeof(name), "%s", e->name );
            if (launcher_platform_prompt( "Rename", name, name, sizeof(name) ) && name[0] && strcmp( name, e->name ))
            {
                if (dlen > 0 && w->ex.dir[dlen - 1] == '/')
                    snprintf( dst, sizeof(dst), "%s%s", w->ex.dir, name );
                else
                    snprintf( dst, sizeof(dst), "%s/%s", w->ex.dir, name );
                if (!rename( e->path, dst ))
                {
                    ui_toast( d->ui, "Renamed", 1300 );
                    explorer_refresh_all( d );
                }
                else
                    ui_toast( d->ui, "Rename failed", 1800 );
            }
        }
        return 0;
    case ACT_FS_DELETE:
        if (w && w->kind == WIN_EXPLORER && target_idx >= 0 && target_idx < w->ex.count)
        {
            const struct fs_entry *e = &w->ex.entries[target_idx];
            char msg[192];
            snprintf( msg, sizeof(msg), "Permanently delete '%s'?", e->name );
            if (ui_confirm( d->ui, "Delete", msg, "Delete" ))
            {
                if (remove_recursive( e->path, 0 ))
                {
                    ui_toast( d->ui, "Deleted", 1400 );
                    explorer_refresh_all( d );
                    rebuild_desktop_icons( d, 1 );
                }
                else
                    ui_toast( d->ui, "Delete failed", 1800 );
            }
        }
        return 0;
    case ACT_FS_REFRESH:
        explorer_refresh_all( d );
        return 0;
    case ACT_FS_PROPS:
        if (w && w->kind == WIN_EXPLORER && target_idx >= 0 && target_idx < w->ex.count)
        {
            const struct fs_entry *e = &w->ex.entries[target_idx];
            open_properties_win( d, e->name, e->path, e->is_dir, -1, NULL, NULL );
        }
        return 0;
    default:
        return 0;
    }
}

/* Returns -1 to stay in desktop, or enum launcher_desktop_result to leave. */
static int activate_start_item( struct desktop_state *d, int item, char *target, size_t size )
{
    switch (item)
    {
    case START_PROGRAMS:
        d->sub_mode = d->sub_mode == 1 ? 0 : 1;
        d->sub_sel = 0;
        d->sub_scroll = 0;
        return -1;
    case START_WINTOOLS:
        d->sub_mode = d->sub_mode == 2 ? 0 : 2;
        d->sub_sel = 0;
        d->sub_scroll = 0;
        return -1;
    case START_EXPLORER:
        d->start_open = 0;
        d->sub_mode = 0;
        open_explorer_win( d, d->ctx->drive_c );
        return -1;
    case START_NOTEPAD:
        d->start_open = 0;
        d->sub_mode = 0;
        open_notepad_win( d, NULL );
        return -1;
    case START_RUN:
        d->start_open = 0;
        d->sub_mode = 0;
        open_run_win( d, NULL );
        return -1;
    case START_CONTROL:
        d->start_open = 0;
        d->sub_mode = 0;
        d->ctx->open_settings( d->ctx->opaque );
        rebuild_desktop_icons( d, 1 );
        return -1;
    case START_SYSINFO:
        d->start_open = 0;
        d->sub_mode = 0;
        open_sysinfo_win( d );
        return -1;
    case START_LAUNCHER:
        return LAUNCHER_DESKTOP_TO_LAUNCHER;
    case START_SHUTDOWN:
        d->start_open = 0;
        d->sub_mode = 0;
        if (ui_confirm( d->ui, "Shut Down", "Close Autorun and exit to the console menu?", "Exit" ))
            return LAUNCHER_DESKTOP_EXIT;
        return -1;
    }
    (void)target;
    (void)size;
    return -1;
}

static int activate_programs_sub( struct desktop_state *d, int sel, char *target, size_t size )
{
    int games = d->ctx->game_count ? d->ctx->game_count( d->ctx->opaque ) : 0;
    int i, idx = games;

    d->start_open = 0;
    d->sub_mode = 0;
    if (sel < games)
        return d->ctx->launch_game( d->ctx->opaque, sel, target, size );
    for (i = 0; i < d->icon_count; i++)
    {
        if (d->icons[i].kind != ICON_LNK) continue;
        if (idx == sel)
            return activate_desktop_icon( d, i, 0, target, size );
        idx++;
    }
    return 0;
}


static int handle_click( struct desktop_state *d, int x, int y, char *target, size_t size )
{
    int i;

    /* 1. Context menu (always topmost). */
    if (d->ctx_menu.open)
    {
        SDL_Rect mr = { d->ctx_menu.x, d->ctx_menu.y, d->ctx_menu.w, d->ctx_menu.h };
        if (pt_in( x, y, mr ))
        {
            int cy = mr.y + 4;
            for (i = 0; i < d->ctx_menu.count; i++)
            {
                if (d->ctx_menu.items[i].action == ACT_SEP) { cy += 9; continue; }
                if (y >= cy && y < cy + 26)
                {
                    if (d->ctx_menu.items[i].enabled)
                    {
                        enum ctx_action act = d->ctx_menu.items[i].action;
                        int tw = d->ctx_menu.target_win, ti = d->ctx_menu.target_idx;
                        ctx_clear( &d->ctx_menu );
                        if (execute_context_action( d, act, tw, ti, target, size ))
                            return LAUNCHER_DESKTOP_LAUNCH;
                    }
                    return -1;
                }
                cy += 26;
            }
            return -1;
        }
        ctx_clear( &d->ctx_menu );
    }

    /* 2. Taskbar. */
    if (y >= DESK_H)
    {
        if (pt_in( x, y, start_button_rect() ))
        {
            d->start_open = !d->start_open;
            d->sub_mode = 0;
            d->start_sel = 0;
            return -1;
        }
        d->start_open = 0;
        d->sub_mode = 0;
        if (pt_in( x, y, taskbar_launcher_rect() ))
            return LAUNCHER_DESKTOP_TO_LAUNCHER;
        for (i = 0; i < d->z_count; i++)
        {
            if (pt_in( x, y, taskbar_win_rect( d, i ) ))
            {
                int widx = d->z_order[i];
                int top = win_top_index( d );
                if (widx == top && !d->wins[widx].minimized)
                    d->wins[widx].minimized = 1;
                else
                    win_focus( d, widx );
                return -1;
            }
        }
        return -1;
    }

    /* 3. Start menu & submenus. */
    if (d->start_open)
    {
        SDL_Rect sm = start_menu_rect();
        if (d->sub_mode > 0)
        {
            SDL_Rect sub = start_submenu_rect( d );
            if (pt_in( x, y, sub ))
            {
                int row = (y - (sub.y + 6)) / 30;
                if (d->sub_mode == 1)
                {
                    int total = start_programs_count( d );
                    int pick = d->sub_scroll + row;
                    if (pick >= 0 && pick < total && activate_programs_sub( d, pick, target, size ))
                        return LAUNCHER_DESKTOP_LAUNCH;
                }
                else if (d->sub_mode == 2 && row >= 0 && row < WINE_TOOL_COUNT)
                {
                    d->start_open = 0;
                    d->sub_mode = 0;
                    if (launch_wine_tool_by_name( d, wine_tools[row].exe, wine_tools[row].args, target, size ))
                        return LAUNCHER_DESKTOP_LAUNCH;
                }
                return -1;
            }
        }
        if (pt_in( x, y, sm ))
        {
            int sy = sm.y + 8;
            for (i = 0; i < START_COUNT; i++)
            {
                SDL_Rect row = { sm.x + 41, sy, sm.w - 45, 32 };
                if (i == START_LAUNCHER) { sy += 6; row.y = sy; }
                if (pt_in( x, y, row ))
                {
                    d->start_sel = i;
                    return activate_start_item( d, i, target, size );
                }
                sy += 34;
            }
            return -1;
        }
        d->start_open = 0;
        d->sub_mode = 0;
    }

    /* 4. Open windows (top to bottom in Z-order). */
    for (i = d->z_count - 1; i >= 0; i--)
    {
        int widx = d->z_order[i];
        struct desk_win *w = &d->wins[widx];
        SDL_Rect r, title, bmin, bmax, bclose;

        if (!w->active || w->minimized) continue;
        r = win_active_rect( w );
        if (!pt_in( x, y, r )) continue;

        win_focus( d, widx );
        win_title_buttons( w, &title, &bmin, &bmax, &bclose, NULL );
        if (pt_in( x, y, bclose )) { win_close( d, widx ); return -1; }
        if (pt_in( x, y, bmin )) { w->minimized = 1; return -1; }
        if (pt_in( x, y, bmax ))
        {
            if (w->maximized) { w->maximized = 0; w->rect = w->saved_rect; }
            else { w->saved_rect = w->rect; w->maximized = 1; }
            return -1;
        }

        if (w->kind == WIN_EXPLORER)
        {
            SDL_Rect b_back, b_up, b_drv, b_c, b_z, b_new, b_paste, list;
            explorer_parts( w, NULL, &b_back, &b_up, &b_drv, &b_c, &b_z, &b_new, &b_paste, NULL, &list, NULL );
            if (pt_in( x, y, b_back ) && w->ex.hist_pos > 0)
            {
                w->ex.hist_pos--;
                explorer_load_dir( d, w, w->ex.history[w->ex.hist_pos], 0 );
                return -1;
            }
            if (pt_in( x, y, b_up )) { explorer_go_up( d, w ); return -1; }
            if (pt_in( x, y, b_drv )) { explorer_load_dir( d, w, "", 1 ); return -1; }
            if (pt_in( x, y, b_c )) { explorer_load_dir( d, w, d->ctx->drive_c, 1 ); return -1; }
            if (pt_in( x, y, b_z )) { explorer_load_dir( d, w, "sdmc:/", 1 ); return -1; }
            if (pt_in( x, y, b_new ) && w->ex.dir[0]) { fs_do_new_folder( d, w->ex.dir ); return -1; }
            if (pt_in( x, y, b_paste ) && w->ex.dir[0] && d->clip.mode != CLIP_NONE)
            {
                fs_do_paste( d, w->ex.dir );
                return -1;
            }
            if (pt_in( x, y, list ))
            {
                int row = (y - (list.y + 4)) / 26 + w->ex.scroll;
                Uint32 now = SDL_GetTicks();
                if (row >= 0 && row < w->ex.count)
                {
                    int dbl = (row == w->ex.last_click_idx && now - w->ex.last_click_ms < DBLCLICK_MS);
                    w->ex.sel = row;
                    w->ex.last_click_idx = row;
                    w->ex.last_click_ms = now;
                    if (dbl && activate_explorer_entry( d, w, row, 0, 0, target, size ))
                        return LAUNCHER_DESKTOP_LAUNCH;
                }
            }
        }
        else if (w->kind == WIN_NOTEPAD)
        {
            SDL_Rect b_save, b_edit, b_add, b_del, b_wine, area;
            notepad_parts( w, &b_save, &b_edit, &b_add, &b_del, &b_wine, &area, NULL );
            if (pt_in( x, y, b_save )) { notepad_save_file( d, w ); return -1; }
            if (pt_in( x, y, b_edit ) && w->np.sel >= 0 && w->np.sel < w->np.count)
            {
                char buf[512];
                snprintf( buf, sizeof(buf), "%s", w->np.lines[w->np.sel] ? w->np.lines[w->np.sel] : "" );
                if (launcher_platform_prompt( "Edit line", buf, buf, sizeof(buf) ))
                {
                    free( w->np.lines[w->np.sel] );
                    w->np.lines[w->np.sel] = strdup( buf );
                    w->np.modified = 1;
                }
                return -1;
            }
            if (pt_in( x, y, b_add ) && w->np.count < NOTEPAD_MAX_LINES)
            {
                char buf[512] = "";
                if (launcher_platform_prompt( "New line", "", buf, sizeof(buf) ))
                {
                    if (notepad_push_line( &w->np, buf ))
                    {
                        w->np.sel = w->np.count - 1;
                        w->np.modified = 1;
                    }
                }
                return -1;
            }
            if (pt_in( x, y, b_del ) && w->np.count > 1)
            {
                int j;
                free( w->np.lines[w->np.sel] );
                for (j = w->np.sel; j + 1 < w->np.count; j++) w->np.lines[j] = w->np.lines[j + 1];
                w->np.count--;
                if (w->np.sel >= w->np.count) w->np.sel = w->np.count - 1;
                w->np.modified = 1;
                return -1;
            }
            if (pt_in( x, y, b_wine ))
            {
                char dos[256], arg[320] = "";
                if (w->np.path[0])
                {
                    if (w->np.modified) notepad_save_file( d, w );
                    path_to_dos( d, w->np.path, dos, sizeof(dos) );
                    snprintf( arg, sizeof(arg), "\"%s\"", dos );
                }
                if (launch_wine_tool_by_name( d, "notepad.exe", arg[0] ? arg : NULL, target, size ))
                    return LAUNCHER_DESKTOP_LAUNCH;
                return -1;
            }
            if (pt_in( x, y, area ))
            {
                int row = (y - (area.y + 4)) / 22 + w->np.scroll;
                if (row >= 0 && row < w->np.count) w->np.sel = row;
            }
        }
        else if (w->kind == WIN_PROPERTIES)
        {
            SDL_Rect b1 = { r.x + 16, r.y + r.h - 42, 92, 28 };
            SDL_Rect b2 = { r.x + 116, r.y + r.h - 42, 128, 28 };
            SDL_Rect b3 = { r.x + 252, r.y + r.h - 42, 114, 28 };
            SDL_Rect b4 = { r.x + r.w - 94, r.y + r.h - 42, 78, 28 };

            if (pt_in( x, y, b4 )) { win_close( d, widx ); return -1; }
            if (pt_in( x, y, b1 ) && w->pr.path[0])
            {
                if (w->pr.is_dir) open_explorer_win( d, w->pr.path );
                else if (w->pr.game_index >= 0)
                {
                    if (d->ctx->launch_game( d->ctx->opaque, w->pr.game_index, target, size ))
                        return LAUNCHER_DESKTOP_LAUNCH;
                }
                else if (launch_file_auto( d, w->pr.path, 0, 0, target, size ))
                    return LAUNCHER_DESKTOP_LAUNCH;
                return -1;
            }
            if (pt_in( x, y, b2 ) && (w->pr.is_exe || w->pr.is_msi || w->pr.is_lnk))
            {
                if (launch_file_auto( d, w->pr.path, 1, 1, target, size ))
                    return LAUNCHER_DESKTOP_LAUNCH;
                return -1;
            }
            if (pt_in( x, y, b3 ))
            {
                if (w->pr.game_index >= 0)
                {
                    if (d->ctx->game_options( d->ctx->opaque, w->pr.game_index, target, size ))
                        return LAUNCHER_DESKTOP_LAUNCH;
                    rebuild_desktop_icons( d, 1 );
                }
                else if (w->pr.is_exe && d->ctx->add_path( d->ctx->opaque, w->pr.path ))
                {
                    rebuild_desktop_icons( d, 1 );
                    ui_toast( d->ui, "Added to Library", 1500 );
                }
                return -1;
            }
        }
        else if (w->kind == WIN_RUN)
        {
            int bx = r.x + 18, by = r.y + TITLEBAR_H + 16;
            SDL_Rect f_path   = { bx, by + 40, r.w - 134, 28 };
            SDL_Rect b_browse = { r.x + r.w - 108, by + 40, 90, 28 };
            SDL_Rect f_args   = { bx, by + 96, r.w - 36, 28 };
            SDL_Rect c_inst   = { bx, by + 138, 224, 26 };
            SDL_Rect c_win    = { bx + 236, by + 138, 170, 26 };
            SDL_Rect b_ok     = { r.x + r.w - 188, r.y + r.h - 42, 80, 28 };
            SDL_Rect b_canc   = { r.x + r.w - 98,  r.y + r.h - 42, 80, 28 };

            if (pt_in( x, y, b_canc )) { win_close( d, widx ); return -1; }
            if (pt_in( x, y, f_path ))
                launcher_platform_prompt( "Program path (C:\\... or sdmc:/...)", w->rn.path,
                                          w->rn.path, sizeof(w->rn.path) );
            else if (pt_in( x, y, b_browse ))
                open_explorer_win( d, d->ctx->drive_c );
            else if (pt_in( x, y, f_args ))
                launcher_platform_prompt( "Command-line arguments", w->rn.args, w->rn.args, sizeof(w->rn.args) );
            else if (pt_in( x, y, c_inst ))
                w->rn.installer_mode = !w->rn.installer_mode;
            else if (pt_in( x, y, c_win ))
                w->rn.windowed_mode = !w->rn.windowed_mode;
            else if (pt_in( x, y, b_ok ) && w->rn.path[0])
            {
                char resolved[512];
                if (strlen( w->rn.path ) > 2 && w->rn.path[1] == ':')
                {
                    if (!dos_to_native_path( d, w->rn.path, resolved, sizeof(resolved) ))
                        snprintf( resolved, sizeof(resolved), "%s", w->rn.path );
                }
                else
                    snprintf( resolved, sizeof(resolved), "%s", w->rn.path );

                if (has_ext( resolved, ".msi" ))
                {
                    if (launch_msi_package( d, resolved, 0, target, size ))
                        return LAUNCHER_DESKTOP_LAUNCH;
                }
                else if (desktop_launch( d, resolved, w->rn.args[0] ? w->rn.args : NULL, NULL,
                                         w->rn.windowed_mode, w->rn.installer_mode, 1, target, size ))
                    return LAUNCHER_DESKTOP_LAUNCH;
            }
        }
        else if (w->kind == WIN_SYSINFO)
        {
            int bx = r.x + 18, by = r.y + r.h - 52;
            SDL_Rect bt1 = { bx, by, 142, 28 };
            SDL_Rect bt2 = { bx + 154, by, 142, 28 };
            SDL_Rect bt3 = { bx + 308, by, 142, 28 };
            SDL_Rect bt4 = { bx + 462, by, 142, 28 };
            if (pt_in( x, y, bt1 ) && launch_wine_tool_by_name( d, "winecfg.exe", NULL, target, size ))
                return LAUNCHER_DESKTOP_LAUNCH;
            if (pt_in( x, y, bt2 ) && launch_wine_tool_by_name( d, "regedit.exe", NULL, target, size ))
                return LAUNCHER_DESKTOP_LAUNCH;
            if (pt_in( x, y, bt3 ) && launch_wine_tool_by_name( d, "taskmgr.exe", NULL, target, size ))
                return LAUNCHER_DESKTOP_LAUNCH;
            if (pt_in( x, y, bt4 ) && launch_wine_tool_by_name( d, "cmd.exe", NULL, target, size ))
                return LAUNCHER_DESKTOP_LAUNCH;
        }
        return -1;
    }

    /* 5. Desktop icons. */
    for (i = d->icon_count - 1; i >= 0; i--)
    {
        SDL_Rect cell = { d->icons[i].x, d->icons[i].y, ICON_CELL_W - 8, ICON_CELL_H - 6 };
        if (pt_in( x, y, cell ))
        {
            Uint32 now = SDL_GetTicks();
            int dbl = (i == d->icon_click_idx && now - d->icon_click_ms < DBLCLICK_MS);
            d->icon_sel = i;
            d->icon_click_idx = i;
            d->icon_click_ms = now;
            if (dbl && activate_desktop_icon( d, i, 0, target, size ))
                return LAUNCHER_DESKTOP_LAUNCH;
            return -1;
        }
    }
    return -1;
}


static void update_pointer_and_drag( struct desktop_state *d )
{
    struct ui *ui = d->ui;
    Uint32 now = SDL_GetTicks();
    float dt = (now - d->last_tick) / 1000.0f;
    float ax, ay;
    int px, py, i;

    d->last_tick = now;
    if (dt > 0.05f) dt = 0.05f;

    /* Analog sticks move the cursor smoothly (left or right stick). */
    ax = (float)ui->axes[SDL_CONTROLLER_AXIS_RIGHTX];
    ay = (float)ui->axes[SDL_CONTROLLER_AXIS_RIGHTY];
    if (fabsf( ax ) < 4500.0f && fabsf( ay ) < 4500.0f)
    {
        ax = (float)ui->axes[SDL_CONTROLLER_AXIS_LEFTX];
        ay = (float)ui->axes[SDL_CONTROLLER_AXIS_LEFTY];
    }
    if (fabsf( ax ) > 4500.0f || fabsf( ay ) > 4500.0f)
    {
        d->cur_x += (ax / 32768.0f) * 580.0f * dt;
        d->cur_y += (ay / 32768.0f) * 580.0f * dt;
        if (d->cur_x < 0) d->cur_x = 0;
        if (d->cur_x > SCREEN_W - 1) d->cur_x = SCREEN_W - 1;
        if (d->cur_y < 0) d->cur_y = 0;
        if (d->cur_y > SCREEN_H - 1) d->cur_y = SCREEN_H - 1;
        d->pointer_mode = 1;
        ui->busy_until = now + 100;
    }

    if (ui->pointer_moved)
    {
        d->cur_x = (float)ui->pointer_x;
        d->cur_y = (float)ui->pointer_y;
        d->pointer_mode = 1;
        ui->pointer_moved = 0;
    }

    if (ui->pointer_rclick)
    {
        ui->pointer_rclick = 0;
        d->cur_x = (float)ui->pointer_rx;
        d->cur_y = (float)ui->pointer_ry;
        d->pointer_mode = 1;
        open_context_menu_at( d, ui->pointer_rx, ui->pointer_ry );
    }

    /* Hover highlights for context menu items. */
    if (d->ctx_menu.open && d->pointer_mode)
    {
        SDL_Rect mr = { d->ctx_menu.x, d->ctx_menu.y, d->ctx_menu.w, d->ctx_menu.h };
        int mx = (int)d->cur_x, my = (int)d->cur_y;
        if (pt_in( mx, my, mr ))
        {
            int cy = mr.y + 4;
            for (i = 0; i < d->ctx_menu.count; i++)
            {
                if (d->ctx_menu.items[i].action == ACT_SEP) { cy += 9; continue; }
                if (my >= cy && my < cy + 26) { d->ctx_menu.sel = i; break; }
                cy += 26;
            }
        }
    }

    /* Touch long-press triggers right-click context menu. */
    if (ui->touch.active && d->drag_kind == DRAG_NONE)
    {
        float dx = d->cur_x - ui->touch.start_x;
        float dy = d->cur_y - ui->touch.start_y;
        if (dx * dx + dy * dy <= 196.0f && !d->touch_long_fired &&
            now - ui->touch.started >= LONGPRESS_MS)
        {
            d->touch_long_fired = 1;
            open_context_menu_at( d, (int)ui->touch.start_x, (int)ui->touch.start_y );
        }
    }
    else if (!ui->touch.active)
    {
        d->touch_long_fired = 0;
    }

    px = (int)d->cur_x;
    py = (int)d->cur_y;

    /* Start drag on press edge (titlebar move, resize grip, or desktop icon drag). */
    if (ui->pointer_down && !d->prev_pointer_down && !d->ctx_menu.open && !d->start_open && py < DESK_H)
    {
        int hit_win = -1;
        for (i = d->z_count - 1; i >= 0; i--)
        {
            int widx = d->z_order[i];
            struct desk_win *w = &d->wins[widx];
            if (!w->active || w->minimized) continue;
            if (pt_in( px, py, win_active_rect( w ) )) { hit_win = widx; break; }
        }
        if (hit_win >= 0)
        {
            struct desk_win *w = &d->wins[hit_win];
            SDL_Rect title, bmin, bmax, bclose, grip;

            win_focus( d, hit_win );
            win_title_buttons( w, &title, &bmin, &bmax, &bclose, &grip );
            if (!w->maximized && pt_in( px, py, grip ))
            {
                d->drag_kind = DRAG_WIN_RESIZE;
                d->drag_target = hit_win;
                d->drag_start_x = px;
                d->drag_start_y = py;
                d->drag_off_x = w->rect.w;
                d->drag_off_y = w->rect.h;
                d->drag_moved = 0;
            }
            else if (!w->maximized && pt_in( px, py, title ) &&
                     !pt_in( px, py, bmin ) && !pt_in( px, py, bmax ) && !pt_in( px, py, bclose ))
            {
                d->drag_kind = DRAG_WIN_MOVE;
                d->drag_target = hit_win;
                d->drag_off_x = px - w->rect.x;
                d->drag_off_y = py - w->rect.y;
                d->drag_start_x = px;
                d->drag_start_y = py;
                d->drag_moved = 0;
            }
        }
        else
        {
            for (i = d->icon_count - 1; i >= 0; i--)
            {
                SDL_Rect cell = { d->icons[i].x, d->icons[i].y, ICON_CELL_W - 8, ICON_CELL_H - 6 };
                if (pt_in( px, py, cell ))
                {
                    d->drag_kind = DRAG_ICON;
                    d->drag_target = i;
                    d->drag_off_x = px - d->icons[i].x;
                    d->drag_off_y = py - d->icons[i].y;
                    d->drag_start_x = px;
                    d->drag_start_y = py;
                    d->drag_moved = 0;
                    break;
                }
            }
        }
    }

    if (ui->pointer_down && d->drag_kind != DRAG_NONE)
    {
        if (abs( px - d->drag_start_x ) > 8 || abs( py - d->drag_start_y ) > 8)
            d->drag_moved = 1;
        if (d->drag_kind == DRAG_WIN_MOVE && d->wins[d->drag_target].active)
        {
            struct desk_win *w = &d->wins[d->drag_target];
            w->rect.x = clamp_int( px - d->drag_off_x, 0, SCREEN_W - 120 );
            w->rect.y = clamp_int( py - d->drag_off_y, 0, DESK_H - 48 );
        }
        else if (d->drag_kind == DRAG_WIN_RESIZE && d->wins[d->drag_target].active)
        {
            struct desk_win *w = &d->wins[d->drag_target];
            int nw = d->drag_off_x + (px - d->drag_start_x);
            int nh = d->drag_off_y + (py - d->drag_start_y);
            w->rect.w = clamp_int( nw, WIN_MIN_W, SCREEN_W - w->rect.x );
            w->rect.h = clamp_int( nh, WIN_MIN_H, DESK_H - w->rect.y );
        }
        else if (d->drag_kind == DRAG_ICON && d->drag_moved && d->drag_target < d->icon_count)
        {
            d->icons[d->drag_target].x = clamp_int( px - d->drag_off_x, 6, SCREEN_W - ICON_CELL_W );
            d->icons[d->drag_target].y = clamp_int( py - d->drag_off_y, 6, DESK_H - ICON_CELL_H );
        }
        ui->busy_until = now + 80;
    }

    if (!ui->pointer_down) d->drag_kind = DRAG_NONE;
    d->prev_pointer_down = ui->pointer_down;
}


enum launcher_desktop_result launcher_desktop_run( struct launcher_desktop_ctx *ctx,
                                                   char *target, size_t target_size )
{
    struct ui *ui = ctx->ui;
    struct desktop_state d;
    struct ui_input input;
    int old_hide = ui->hide_overlays;
    enum launcher_desktop_result result = LAUNCHER_DESKTOP_EXIT;
    int i;

    memset( &d, 0, sizeof(d) );
    d.ctx = ctx;
    d.ui = ui;
    d.cur_x = SCREEN_W * 0.5f;
    d.cur_y = DESK_H * 0.45f;
    d.icon_click_idx = -1;
    d.last_tick = SDL_GetTicks();

    refresh_usb( &d );
    rebuild_desktop_icons( &d, 0 );

    ui->hide_overlays = 0;
    ui->footer_count = 0;
    ui_start_screen( ui );

    while (ui_begin_frame( ui ))
    {
        int top;

        if (ctx->pump_icons) ctx->pump_icons( ctx->opaque );
        while (ui_poll( ui, &input ))
        {
            if (input.touch == UI_TOUCH_TAP)
            {
                if (d.touch_long_fired) { d.touch_long_fired = 0; continue; }
                d.cur_x = (float)input.x;
                d.cur_y = (float)input.y;
                d.pointer_mode = 1;
                {
                    int res = handle_click( &d, input.x, input.y, target, target_size );
                    if (res >= 0) { result = (enum launcher_desktop_result)res; goto cleanup; }
                }
                continue;
            }
            if (input.touch == UI_TOUCH_SCROLL_UP || input.touch == UI_TOUCH_SCROLL_DOWN)
            {
                int delta = (input.touch == UI_TOUCH_SCROLL_UP ? 1 : -1) * (input.steps ? input.steps : 2);
                top = win_top_index( &d );
                if (top >= 0 && d.wins[top].kind == WIN_EXPLORER && d.wins[top].ex.count > 0)
                    d.wins[top].ex.sel = clamp_int( d.wins[top].ex.sel + delta, 0, d.wins[top].ex.count - 1 );
                else if (top >= 0 && d.wins[top].kind == WIN_NOTEPAD && d.wins[top].np.count > 0)
                    d.wins[top].np.sel = clamp_int( d.wins[top].np.sel + delta, 0, d.wins[top].np.count - 1 );
                continue;
            }

            switch (input.button)
            {
            case UI_PLUS:
                ctx_clear( &d.ctx_menu );
                d.start_open = !d.start_open;
                d.sub_mode = 0;
                d.start_sel = 0;
                break;

            case UI_MINUS:
                /* Cycle between open windows (Alt+Tab behavior), or open Launcher if none. */
                ctx_clear( &d.ctx_menu );
                d.start_open = 0;
                if (d.z_count > 1)
                    win_focus( &d, d.z_order[0] );
                else if (d.z_count == 1)
                {
                    int widx = d.z_order[0];
                    d.wins[widx].minimized = !d.wins[widx].minimized;
                }
                else
                {
                    result = LAUNCHER_DESKTOP_TO_LAUNCHER;
                    goto cleanup;
                }
                break;

            case UI_ZL:
                /* Open right-click context menu at cursor (or selected item). */
                if (d.ctx_menu.open)
                {
                    ctx_clear( &d.ctx_menu );
                }
                else if (d.pointer_mode)
                {
                    open_context_menu_at( &d, (int)d.cur_x, (int)d.cur_y );
                }
                else
                {
                    top = win_top_index( &d );
                    if (top >= 0 && d.wins[top].kind == WIN_EXPLORER)
                    {
                        SDL_Rect list;
                        int ry;
                        explorer_parts( &d.wins[top], NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &list, NULL );
                        ry = list.y + 12 + (d.wins[top].ex.sel - d.wins[top].ex.scroll) * 26;
                        open_context_menu_at( &d, list.x + 120, clamp_int( ry, list.y + 8, list.y + list.h - 8 ) );
                    }
                    else if (d.icon_sel >= 0 && d.icon_sel < d.icon_count)
                        open_context_menu_at( &d, d.icons[d.icon_sel].x + 36, d.icons[d.icon_sel].y + 36 );
                    else
                        open_context_menu_at( &d, 420, 260 );
                }
                break;

            case UI_ZR:
                open_run_win( &d, NULL );
                break;

            case UI_UP:
            case UI_DOWN:
            case UI_LEFT:
            case UI_RIGHT:
                d.pointer_mode = 0;
                if (d.ctx_menu.open)
                {
                    int dir = (input.button == UI_DOWN || input.button == UI_RIGHT) ? 1 : -1;
                    int tries = d.ctx_menu.count;
                    while (tries-- > 0)
                    {
                        d.ctx_menu.sel = (d.ctx_menu.sel + dir + d.ctx_menu.count) % d.ctx_menu.count;
                        if (d.ctx_menu.items[d.ctx_menu.sel].action != ACT_SEP &&
                            d.ctx_menu.items[d.ctx_menu.sel].enabled)
                            break;
                    }
                }
                else if (d.start_open)
                {
                    if (d.sub_mode > 0)
                    {
                        int total = d.sub_mode == 1 ? start_programs_count( &d ) : WINE_TOOL_COUNT;
                        if (input.button == UI_LEFT) d.sub_mode = 0;
                        else if (total > 0 && input.button == UI_UP)
                            d.sub_sel = (d.sub_sel + total - 1) % total;
                        else if (total > 0 && input.button == UI_DOWN)
                            d.sub_sel = (d.sub_sel + 1) % total;
                    }
                    else
                    {
                        if (input.button == UI_UP) d.start_sel = (d.start_sel + START_COUNT - 1) % START_COUNT;
                        else if (input.button == UI_DOWN) d.start_sel = (d.start_sel + 1) % START_COUNT;
                        else if (input.button == UI_RIGHT && d.start_sel == START_PROGRAMS)
                            { d.sub_mode = 1; d.sub_sel = 0; d.sub_scroll = 0; }
                        else if (input.button == UI_RIGHT && d.start_sel == START_WINTOOLS)
                            { d.sub_mode = 2; d.sub_sel = 0; d.sub_scroll = 0; }
                    }
                }
                else if ((top = win_top_index( &d )) >= 0)
                {
                    struct desk_win *w = &d.wins[top];
                    if (w->kind == WIN_EXPLORER && w->ex.count > 0)
                    {
                        if (input.button == UI_UP && w->ex.sel > 0) w->ex.sel--;
                        else if (input.button == UI_DOWN && w->ex.sel + 1 < w->ex.count) w->ex.sel++;
                        else if (input.button == UI_LEFT) explorer_go_up( &d, w );
                    }
                    else if (w->kind == WIN_NOTEPAD && w->np.count > 0)
                    {
                        if (input.button == UI_UP && w->np.sel > 0) w->np.sel--;
                        else if (input.button == UI_DOWN && w->np.sel + 1 < w->np.count) w->np.sel++;
                    }
                }
                else if (d.icon_count > 0)
                {
                    int max_rows = (DESK_H - ICON_PAD_Y * 2) / ICON_CELL_H;
                    if (max_rows < 1) max_rows = 1;
                    if (input.button == UI_UP && d.icon_sel > 0) d.icon_sel--;
                    else if (input.button == UI_DOWN && d.icon_sel + 1 < d.icon_count) d.icon_sel++;
                    else if (input.button == UI_LEFT && d.icon_sel >= max_rows) d.icon_sel -= max_rows;
                    else if (input.button == UI_RIGHT && d.icon_sel + max_rows < d.icon_count) d.icon_sel += max_rows;
                }
                break;

            case UI_A:
                if (d.ctx_menu.open)
                {
                    int sel = d.ctx_menu.sel;
                    if (sel >= 0 && sel < d.ctx_menu.count && d.ctx_menu.items[sel].enabled)
                    {
                        enum ctx_action act = d.ctx_menu.items[sel].action;
                        int tw = d.ctx_menu.target_win, ti = d.ctx_menu.target_idx;
                        ctx_clear( &d.ctx_menu );
                        if (execute_context_action( &d, act, tw, ti, target, target_size ))
                        {
                            result = LAUNCHER_DESKTOP_LAUNCH;
                            goto cleanup;
                        }
                    }
                }
                else if (d.pointer_mode)
                {
                    int res = handle_click( &d, (int)d.cur_x, (int)d.cur_y, target, target_size );
                    if (res >= 0) { result = (enum launcher_desktop_result)res; goto cleanup; }
                }
                else if (d.start_open)
                {
                    if (d.sub_mode == 1)
                    {
                        if (activate_programs_sub( &d, d.sub_sel, target, target_size ))
                        {
                            result = LAUNCHER_DESKTOP_LAUNCH;
                            goto cleanup;
                        }
                    }
                    else if (d.sub_mode == 2)
                    {
                        int sel = d.sub_sel;
                        d.start_open = 0;
                        d.sub_mode = 0;
                        if (sel >= 0 && sel < WINE_TOOL_COUNT &&
                            launch_wine_tool_by_name( &d, wine_tools[sel].exe, wine_tools[sel].args, target, target_size ))
                        {
                            result = LAUNCHER_DESKTOP_LAUNCH;
                            goto cleanup;
                        }
                    }
                    else
                    {
                        int res = activate_start_item( &d, d.start_sel, target, target_size );
                        if (res >= 0) { result = (enum launcher_desktop_result)res; goto cleanup; }
                    }
                }
                else if ((top = win_top_index( &d )) >= 0)
                {
                    struct desk_win *w = &d.wins[top];
                    if (w->kind == WIN_EXPLORER)
                    {
                        if (activate_explorer_entry( &d, w, w->ex.sel, 0, 0, target, target_size ))
                        {
                            result = LAUNCHER_DESKTOP_LAUNCH;
                            goto cleanup;
                        }
                    }
                    else if (w->kind == WIN_NOTEPAD && w->np.sel >= 0 && w->np.sel < w->np.count)
                    {
                        char buf[512];
                        snprintf( buf, sizeof(buf), "%s", w->np.lines[w->np.sel] ? w->np.lines[w->np.sel] : "" );
                        if (launcher_platform_prompt( "Edit line", buf, buf, sizeof(buf) ))
                        {
                            free( w->np.lines[w->np.sel] );
                            w->np.lines[w->np.sel] = strdup( buf );
                            w->np.modified = 1;
                        }
                    }
                }
                else if (activate_desktop_icon( &d, d.icon_sel, 0, target, target_size ))
                {
                    result = LAUNCHER_DESKTOP_LAUNCH;
                    goto cleanup;
                }
                break;

            case UI_B:
                if (d.ctx_menu.open)
                {
                    ctx_clear( &d.ctx_menu );
                }
                else if (d.start_open)
                {
                    if (d.sub_mode > 0) d.sub_mode = 0;
                    else d.start_open = 0;
                }
                else if (d.pointer_mode)
                {
                    /* Right-click at cursor in pointer mode for quick Winlator ergonomics. */
                    open_context_menu_at( &d, (int)d.cur_x, (int)d.cur_y );
                }
                else if ((top = win_top_index( &d )) >= 0)
                {
                    if (d.wins[top].kind == WIN_EXPLORER && d.wins[top].ex.dir[0])
                        explorer_go_up( &d, &d.wins[top] );
                    else
                        win_close( &d, top );
                }
                else
                {
                    result = LAUNCHER_DESKTOP_TO_LAUNCHER;
                    goto cleanup;
                }
                break;

            case UI_X:
                if ((top = win_top_index( &d )) >= 0 && d.wins[top].kind == WIN_EXPLORER)
                {
                    struct desk_win *w = &d.wins[top];
                    if (w->ex.sel >= 0 && w->ex.sel < w->ex.count && w->ex.entries[w->ex.sel].is_exe)
                    {
                        if (ctx->add_path( ctx->opaque, w->ex.entries[w->ex.sel].path ))
                        {
                            rebuild_desktop_icons( &d, 1 );
                            ui_toast( ui, "Added to Library", 1500 );
                        }
                    }
                    else if (w->ex.dir[0])
                        fs_do_new_folder( &d, w->ex.dir );
                }
                else
                    open_explorer_win( &d, ctx->drive_c );
                break;

            case UI_Y:
                if ((top = win_top_index( &d )) >= 0 && d.wins[top].kind == WIN_EXPLORER)
                {
                    struct desk_win *w = &d.wins[top];
                    if (w->ex.sel >= 0 && w->ex.sel < w->ex.count)
                    {
                        const struct fs_entry *e = &w->ex.entries[w->ex.sel];
                        open_properties_win( &d, e->name, e->path, e->is_dir, -1, NULL, NULL );
                    }
                }
                else if (d.icon_sel >= 0 && d.icon_sel < d.icon_count)
                {
                    const struct desktop_icon *ic = &d.icons[d.icon_sel];
                    if (ic->kind == ICON_GAME)
                    {
                        if (ctx->game_options( ctx->opaque, ic->ref_index, target, target_size ))
                        {
                            result = LAUNCHER_DESKTOP_LAUNCH;
                            goto cleanup;
                        }
                        rebuild_desktop_icons( &d, 1 );
                    }
                    else
                        open_properties_win( &d, ic->label, ic->path, ic->kind != ICON_LNK, -1, NULL, NULL );
                }
                break;

            case UI_L:
                if ((top = win_top_index( &d )) >= 0 && d.wins[top].kind == WIN_EXPLORER)
                    explorer_go_up( &d, &d.wins[top] );
                break;

            case UI_R:
                if ((top = win_top_index( &d )) >= 0)
                {
                    struct desk_win *w = &d.wins[top];
                    if (w->kind == WIN_EXPLORER && w->ex.count > 0)
                        w->ex.sel = clamp_int( w->ex.sel + 8, 0, w->ex.count - 1 );
                    else if (w->kind == WIN_NOTEPAD && w->np.count > 0)
                        w->np.sel = clamp_int( w->np.sel + 8, 0, w->np.count - 1 );
                }
                break;
            }
        }

        if (!ui->running) { result = LAUNCHER_DESKTOP_EXIT; break; }
        update_pointer_and_drag( &d );

        /* Render: wallpaper -> desktop icons -> windows in Z-order -> Start -> Context -> Taskbar -> Cursor. */
        ui_gradient( ui, 0, 0, SCREEN_W, DESK_H, COL_WALL_TOP, COL_WALL_BOT, 0 );
        draw_desktop_icons( &d );

        top = win_top_index( &d );
        for (i = 0; i < d.z_count; i++)
        {
            int widx = d.z_order[i];
            struct desk_win *w = &d.wins[widx];
            int focused = (widx == top);

            if (!w->active || w->minimized) continue;
            switch (w->kind)
            {
            case WIN_EXPLORER:   draw_explorer_win( &d, w, focused ); break;
            case WIN_NOTEPAD:    draw_notepad_win( &d, w, focused ); break;
            case WIN_PROPERTIES: draw_properties_win( &d, w, focused ); break;
            case WIN_RUN:        draw_run_win( &d, w, focused ); break;
            case WIN_SYSINFO:    draw_sysinfo_win( &d, w, focused ); break;
            }
        }

        draw_start_menu( &d );
        draw_context_menu( &d );
        draw_taskbar( &d );
        if (d.pointer_mode) draw_cursor( ui, (int)d.cur_x, (int)d.cur_y );

        ui_present( ui );
        ui_wait( ui );
    }

cleanup:
    for (i = 0; i < WIN_MAX; i++)
        if (d.wins[i].active) win_close( &d, i );
    pe_icon_cache_clear( &d );
    ui->hide_overlays = old_hide;
    ui_start_screen( ui );
    return result;
}
