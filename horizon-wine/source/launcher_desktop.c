/*
 * Winlator-style Windows Desktop shell for Autorun.
 *
 * Classic Windows chrome (teal desktop, 3D beveled windows, taskbar, Start menu,
 * File Explorer for C:/Z:/USB drives, desktop game shortcuts, and a virtual
 * cursor driven by the right stick, touchscreen, or host mouse alongside D-pad).
 */
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "launcher_desktop.h"

#define DESKTOP_W            1280
#define DESKTOP_H            720
#define TASKBAR_H            40
#define WORK_H               (DESKTOP_H - TASKBAR_H)

#define ICON_CELL_W          136
#define ICON_CELL_H          98
#define ICON_MARGIN_X        14
#define ICON_MARGIN_Y        14
#define ICON_ROWS            6
#define ICON_MAX             48

#define EXPLORER_MAX_ENTRIES 1024
#define EXPLORER_ROW_H       30
#define TITLEBAR_H           28
#define TOOLBAR_H            34
#define COLHDR_H             24
#define STATUSBAR_H          24
#define SCROLLBAR_W          20

#define START_MENU_W         276
#define START_BANNER_W       28
#define START_ITEM_H         36
#define SUBMENU_W            280
#define SUBMENU_ITEM_H       30
#define SUBMENU_MAX_ROWS     14

#define DBLCLICK_MS          550
#define STICK_DEADZONE       5000
#define CURSOR_SPEED         11.0f

/* Classic Winlator / Windows 98-XP palette. */
static const SDL_Color COL_BG_TOP      = {   0, 124, 124, 255 };
static const SDL_Color COL_BG_BOT      = {   0,  88,  88, 255 };
static const SDL_Color COL_FACE        = { 192, 192, 192, 255 };
static const SDL_Color COL_FACE_ALT    = { 212, 208, 200, 255 };
static const SDL_Color COL_LIGHT       = { 255, 255, 255, 255 };
static const SDL_Color COL_LIGHT2      = { 223, 223, 223, 255 };
static const SDL_Color COL_SHADOW      = { 128, 128, 128, 255 };
static const SDL_Color COL_DARK        = {  32,  32,  32, 255 };
static const SDL_Color COL_NAVY        = {   0,   0, 128, 255 };
static const SDL_Color COL_TITLE_R     = {  16, 132, 208, 255 };
static const SDL_Color COL_INACTIVE_L  = { 120, 120, 120, 255 };
static const SDL_Color COL_INACTIVE_R  = { 164, 164, 164, 255 };
static const SDL_Color COL_WHITE       = { 255, 255, 255, 255 };
static const SDL_Color COL_BLACK       = {   0,   0,   0, 255 };
static const SDL_Color COL_MUTED       = {  52,  52,  52, 255 };
static const SDL_Color COL_SCRIM       = {   0,  46,  46, 195 };
static const SDL_Color COL_ROW_ALT     = { 244, 246, 248, 255 };
static const SDL_Color COL_FOLDER_FILL = { 242, 201,  76, 255 };
static const SDL_Color COL_FOLDER_EDGE = { 166, 124,  24, 255 };

enum icon_kind
{
    DICON_COMPUTER,
    DICON_DRIVE_C,
    DICON_EXPLORER,
    DICON_SETTINGS,
    DICON_GAME,
};

struct desktop_icon
{
    enum icon_kind kind;
    int game_index;
    char label[128];
    SDL_Rect rect;
};

enum explorer_entry_kind
{
    EENTRY_DRIVE,
    EENTRY_DIR,
    EENTRY_EXE,
    EENTRY_FILE,
};

struct explorer_entry
{
    enum explorer_entry_kind kind;
    char name[256];
    char path[512];
    char type_label[40];
    char size_label[24];
    unsigned short machine;
};

enum start_item
{
    START_PROGRAMS,
    START_EXPLORER,
    START_RUN,
    START_SETTINGS,
    START_LAUNCHER,
    START_EXIT,
    START_COUNT,
};

enum focus_area
{
    FOCUS_DESKTOP,
    FOCUS_EXPLORER,
    FOCUS_START,
    FOCUS_PROGRAMS,
};

struct desktop_state
{
    struct launcher_desktop_ctx *ctx;
    struct ui *ui;

    /* Virtual cursor */
    float cursor_x, cursor_y;
    int pointer_mode;
    Uint32 last_tick;

    /* Double-click tracking */
    Uint32 click_time;
    int click_area;
    int click_index;

    /* Desktop icons */
    struct desktop_icon icons[ICON_MAX];
    int icon_count;
    int icon_sel;

    /* Start menu and Programs submenu */
    int start_open;
    int start_sel;
    int programs_open;
    int programs_sel;
    int programs_scroll;

    /* File Explorer window */
    int exp_open;
    int exp_minimized;
    int exp_maximized;
    SDL_Rect exp_rect;
    SDL_Rect exp_saved;
    int dragging;
    int drag_ox, drag_oy;

    char exp_dir[512];
    char exp_dos[520];
    char exp_error[560];
    struct explorer_entry entries[EXPLORER_MAX_ENTRIES];
    int entry_count;
    int entry_sel;
    int entry_scroll;

    struct wine_nx_launcher_usb_volume usb[LAUNCHER_MAX_USB_VOLUMES];
    int usb_count;

    /* Status bar clock and battery */
    int status_bits;
    int clock_hour, clock_minute;
    int battery, charging;
    Uint32 status_tick;

    enum focus_area focus;
};

static int clamp_int( int v, int lo, int hi )
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int point_in( int x, int y, SDL_Rect r )
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static void draw_rect_fill( struct ui *ui, SDL_Rect r, SDL_Color c )
{
    ui_fill( ui, r.x, r.y, r.w, r.h, c );
}

/* Classic 3D beveled frame: raised (outer light, inner dark) or sunken. */
static void draw_bevel( struct ui *ui, SDL_Rect r, int sunken, SDL_Color face )
{
    SDL_Color tl1 = sunken ? COL_SHADOW : COL_LIGHT;
    SDL_Color tl2 = sunken ? COL_DARK   : COL_LIGHT2;
    SDL_Color br1 = sunken ? COL_LIGHT  : COL_DARK;
    SDL_Color br2 = sunken ? COL_LIGHT2 : COL_SHADOW;

    draw_rect_fill( ui, r, face );
    ui_fill( ui, r.x, r.y, r.w, 1, tl1 );
    ui_fill( ui, r.x, r.y, 1, r.h, tl1 );
    ui_fill( ui, r.x, r.y + r.h - 1, r.w, 1, br1 );
    ui_fill( ui, r.x + r.w - 1, r.y, 1, r.h, br1 );
    if (r.w > 3 && r.h > 3)
    {
        ui_fill( ui, r.x + 1, r.y + 1, r.w - 2, 1, tl2 );
        ui_fill( ui, r.x + 1, r.y + 1, 1, r.h - 2, tl2 );
        ui_fill( ui, r.x + 1, r.y + r.h - 2, r.w - 2, 1, br2 );
        ui_fill( ui, r.x + r.w - 2, r.y + 1, 1, r.h - 2, br2 );
    }
}

static void draw_sunken_thin( struct ui *ui, SDL_Rect r, SDL_Color fill )
{
    draw_rect_fill( ui, r, fill );
    ui_fill( ui, r.x, r.y, r.w, 1, COL_SHADOW );
    ui_fill( ui, r.x, r.y, 1, r.h, COL_SHADOW );
    ui_fill( ui, r.x, r.y + r.h - 1, r.w, 1, COL_LIGHT );
    ui_fill( ui, r.x + r.w - 1, r.y, 1, r.h, COL_LIGHT );
}

/* Classic 4-pane window glyph for the Start button. */
static void draw_win_mark( struct ui *ui, int x, int y, int s )
{
    int half = (s - 2) / 2;

    ui_fill( ui, x, y, half, half, (SDL_Color){ 214, 54, 42, 255 } );
    ui_fill( ui, x + half + 2, y, half, half, (SDL_Color){ 56, 166, 68, 255 } );
    ui_fill( ui, x, y + half + 2, half, half, (SDL_Color){ 36, 114, 214, 255 } );
    ui_fill( ui, x + half + 2, y + half + 2, half, half, (SDL_Color){ 232, 182, 34, 255 } );
}

/* Vector-drawn classic icons so every item is sharp at 720p. */
static void draw_icon_computer( struct ui *ui, int x, int y, int size )
{
    int mx = x + size / 8;
    int mw = size * 3 / 4;
    int mh = size * 5 / 9;

    draw_bevel( ui, (SDL_Rect){ mx, y + 2, mw, mh }, 0, COL_FACE_ALT );
    ui_fill( ui, mx + 4, y + 6, mw - 8, mh - 8, (SDL_Color){ 0, 96, 128, 255 } );
    ui_fill( ui, mx + 6, y + 8, mw - 12, 4, (SDL_Color){ 48, 168, 200, 255 } );
    ui_fill( ui, x + size / 2 - 5, y + mh + 2, 10, 5, COL_SHADOW );
    draw_bevel( ui, (SDL_Rect){ mx - 2, y + mh + 7, mw + 4, size / 5 }, 0, COL_FACE );
    ui_fill( ui, mx + mw - 8, y + mh + 10, 4, 3, (SDL_Color){ 44, 184, 76, 255 } );
}

static void draw_icon_drive( struct ui *ui, int x, int y, int size )
{
    int dy = y + size / 4;
    int dh = size / 2;

    draw_bevel( ui, (SDL_Rect){ x + 2, dy, size - 4, dh }, 0, COL_FACE );
    ui_fill( ui, x + 6, dy + 4, size - 12, 3, COL_SHADOW );
    ui_fill( ui, x + 6, dy + dh - 8, size - 20, 4, COL_DARK );
    ui_fill( ui, x + size - 11, dy + dh - 8, 5, 4, (SDL_Color){ 44, 192, 76, 255 } );
}

static void draw_icon_folder( struct ui *ui, int x, int y, int size )
{
    int tab_w = size * 2 / 5;
    int tab_h = size / 6 + 2;
    int body_y = y + size / 5;
    int body_h = size * 3 / 5;

    ui_fill( ui, x + 3, body_y - tab_h + 3, tab_w, tab_h, COL_FOLDER_EDGE );
    ui_fill( ui, x + 4, body_y - tab_h + 4, tab_w - 2, tab_h - 1, COL_FOLDER_FILL );
    ui_fill( ui, x + 2, body_y, size - 4, body_h, COL_FOLDER_EDGE );
    ui_fill( ui, x + 3, body_y + 1, size - 6, body_h - 2, COL_FOLDER_FILL );
    ui_fill( ui, x + 4, body_y + 2, size - 8, 2, (SDL_Color){ 255, 236, 150, 255 } );
}

static void draw_icon_exe( struct ui *ui, int x, int y, int size )
{
    int pad = size >= 32 ? 3 : 2;
    SDL_Rect r = { x + pad, y + pad, size - pad * 2, size - pad * 2 };

    draw_bevel( ui, r, 0, COL_WHITE );
    ui_fill( ui, r.x + 2, r.y + 2, r.w - 4, size >= 32 ? 9 : 6, COL_NAVY );
    if (size >= 32)
    {
        ui_fill( ui, r.x + r.w - 9, r.y + 4, 5, 5, COL_FACE );
        ui_fill( ui, r.x + 6, r.y + 16, r.w - 12, 3, COL_SHADOW );
        ui_fill( ui, r.x + 6, r.y + 22, r.w - 18, 3, COL_SHADOW );
    }
}

static void draw_icon_file( struct ui *ui, int x, int y, int size )
{
    int pad = size >= 32 ? 5 : 3;
    SDL_Rect r = { x + pad, y + 2, size - pad * 2, size - 4 };

    ui_fill( ui, r.x, r.y, r.w, r.h, COL_SHADOW );
    ui_fill( ui, r.x + 1, r.y + 1, r.w - 2, r.h - 2, COL_WHITE );
    ui_fill( ui, r.x + 4, r.y + 6, r.w - 8, 2, COL_SHADOW );
    ui_fill( ui, r.x + 4, r.y + 11, r.w - 10, 2, COL_SHADOW );
}

static void draw_icon_settings( struct ui *ui, int x, int y, int size )
{
    draw_icon_exe( ui, x, y, size );
    ui_fill( ui, x + 10, y + 18, size - 20, 2, COL_NAVY );
    ui_fill( ui, x + 16, y + 15, 6, 8, COL_FACE );
    ui_fill( ui, x + 10, y + 28, size - 20, 2, COL_NAVY );
    ui_fill( ui, x + size - 22, y + 25, 6, 8, COL_FACE );
}

/* Classic white arrow mouse pointer with 1px black outline. */
static void draw_cursor( struct ui *ui, int x, int y )
{
    static const int outline[18][2] =
    {
        { 0, 1 }, { 0, 2 }, { 0, 3 }, { 0, 4 }, { 0, 5 }, { 0, 6 },
        { 0, 7 }, { 0, 8 }, { 0, 9 }, { 0, 10 }, { 0, 11 }, { 0, 12 },
        { 0, 13 }, { 0, 14 }, { 0, 15 }, { 0, 16 }, { 0, 17 }, { 0, 18 },
    };
    static const int span[18] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 8, 9, 6, 7, 4, 2 };
    int row;

    (void)outline;
    for (row = 0; row < 18; row++)
    {
        int w = span[row];
        int ox = (row >= 13) ? (row - 10) : 0;

        if (row < 13)
        {
            ui_fill( ui, x, y + row, w + 1, 1, COL_BLACK );
            if (w > 2) ui_fill( ui, x + 1, y + row, w - 2, 1, COL_WHITE );
        }
        else
        {
            ui_fill( ui, x + ox, y + row, 5, 1, COL_BLACK );
            ui_fill( ui, x + ox + 1, y + row, 3, 1, COL_WHITE );
        }
    }
    ui_fill( ui, x, y + 12, 6, 1, COL_BLACK );
    ui_fill( ui, x + 1, y + 11, 3, 1, COL_WHITE );
}

static void refresh_usb( struct desktop_state *d )
{
    d->usb_count = d->ctx->list_usb ? d->ctx->list_usb( d->usb, LAUNCHER_MAX_USB_VOLUMES ) : 0;
}

static void path_to_dos( const struct desktop_state *d, const char *path, char *dos, size_t size )
{
    size_t clen = strlen( d->ctx->drive_c );
    int i;

    if (!path || !path[0])
    {
        snprintf( dos, size, "My Computer" );
        return;
    }
    if (!strncasecmp( path, d->ctx->drive_c, clen ) && (!path[clen] || path[clen] == '/'))
    {
        snprintf( dos, size, "C:\\%s", path[clen] == '/' ? path + clen + 1 : "" );
    }
    else
    {
        int matched = 0;
        for (i = 0; i < d->usb_count; i++)
        {
            size_t ulen = strlen( d->usb[i].path );
            if (ulen && !strncasecmp( path, d->usb[i].path, ulen ) &&
                (!path[ulen] || path[ulen] == '/'))
            {
                snprintf( dos, size, "%c:\\%s", d->usb[i].drive,
                          path[ulen] == '/' ? path + ulen + 1 : "" );
                matched = 1;
                break;
            }
        }
        if (!matched)
        {
            if (!strncasecmp( path, "sdmc:/", 6 ))
                snprintf( dos, size, "Z:\\%s", path + 6 );
            else if (!strcasecmp( path, "sdmc:" ))
                snprintf( dos, size, "Z:\\" );
            else
                snprintf( dos, size, "%s", path );
        }
    }
    for (i = 0; dos[i]; i++)
        if (dos[i] == '/') dos[i] = '\\';
}

static void format_size( unsigned long long bytes, char *out, size_t size )
{
    if (bytes >= 1024ull * 1024 * 1024)
        snprintf( out, size, "%.1f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0) );
    else if (bytes >= 1024ull * 1024)
        snprintf( out, size, "%.1f MB", (double)bytes / (1024.0 * 1024.0) );
    else if (bytes >= 1024ull)
        snprintf( out, size, "%llu KB", (bytes + 1023) / 1024 );
    else
        snprintf( out, size, "%llu B", bytes );
}

static int compare_entries( const void *a, const void *b )
{
    const struct explorer_entry *ea = a;
    const struct explorer_entry *eb = b;
    int ra = ea->kind == EENTRY_DRIVE ? 0 : ea->kind == EENTRY_DIR ? 1 : ea->kind == EENTRY_EXE ? 2 : 3;
    int rb = eb->kind == EENTRY_DRIVE ? 0 : eb->kind == EENTRY_DIR ? 1 : eb->kind == EENTRY_EXE ? 2 : 3;

    if (ra != rb) return ra - rb;
    return strcasecmp( ea->name, eb->name );
}

static int has_exe_ext( const char *name )
{
    const char *dot = strrchr( name, '.' );
    return dot && !strcasecmp( dot, ".exe" );
}

static void explorer_load_dir( struct desktop_state *d, const char *dir )
{
    DIR *dp;
    struct dirent *de;

    refresh_usb( d );
    d->entry_count = 0;
    d->entry_sel = 0;
    d->entry_scroll = 0;
    d->exp_error[0] = 0;

    if (!dir || !dir[0])
    {
        int i;

        d->exp_dir[0] = 0;
        snprintf( d->exp_dos, sizeof(d->exp_dos), "My Computer" );

        /* C: drive */
        {
            struct explorer_entry *e = &d->entries[d->entry_count++];
            memset( e, 0, sizeof(*e) );
            e->kind = EENTRY_DRIVE;
            snprintf( e->name, sizeof(e->name), "Local Disk (C:)" );
            snprintf( e->path, sizeof(e->path), "%s", d->ctx->drive_c );
            snprintf( e->type_label, sizeof(e->type_label), "Wine Drive C" );
        }
        /* Z: SD card root */
        {
            struct explorer_entry *e = &d->entries[d->entry_count++];
            memset( e, 0, sizeof(*e) );
            e->kind = EENTRY_DRIVE;
            snprintf( e->name, sizeof(e->name), "SD Card (Z:)" );
            snprintf( e->path, sizeof(e->path), "sdmc:" );
            snprintf( e->type_label, sizeof(e->type_label), "Removable Disk" );
        }
        /* Mounted USB volumes */
        for (i = 0; i < d->usb_count && d->entry_count < EXPLORER_MAX_ENTRIES; i++)
        {
            struct explorer_entry *e = &d->entries[d->entry_count++];
            memset( e, 0, sizeof(*e) );
            e->kind = EENTRY_DRIVE;
            if (d->usb[i].label[0])
                snprintf( e->name, sizeof(e->name), "%s (%c:)", d->usb[i].label, d->usb[i].drive );
            else
                snprintf( e->name, sizeof(e->name), "USB Drive (%c:)", d->usb[i].drive );
            snprintf( e->path, sizeof(e->path), "%s", d->usb[i].path );
            snprintf( e->type_label, sizeof(e->type_label), "USB Storage" );
        }
        return;
    }

    if (dir != d->exp_dir) snprintf( d->exp_dir, sizeof(d->exp_dir), "%s", dir );
    path_to_dos( d, d->exp_dir, d->exp_dos, sizeof(d->exp_dos) );

    dp = opendir( d->exp_dir );
    if (!dp)
    {
        snprintf( d->exp_error, sizeof(d->exp_error), "Cannot open folder: %s", d->exp_dos );
        return;
    }
    while ((de = readdir( dp )) && d->entry_count < EXPLORER_MAX_ENTRIES)
    {
        struct explorer_entry *e;
        struct stat st;
        char full[780];
        int is_dir = 0;

        if (!strcmp( de->d_name, "." ) || !strcmp( de->d_name, ".." )) continue;
        if (d->exp_dir[strlen( d->exp_dir ) - 1] == '/')
            snprintf( full, sizeof(full), "%s%s", d->exp_dir, de->d_name );
        else
            snprintf( full, sizeof(full), "%s/%s", d->exp_dir, de->d_name );
        if (strlen( full ) >= sizeof(e->path)) continue;
        if (stat( full, &st ) != 0) continue;
        is_dir = S_ISDIR( st.st_mode );

        e = &d->entries[d->entry_count++];
        memset( e, 0, sizeof(*e) );
        snprintf( e->name, sizeof(e->name), "%.255s", de->d_name );
        snprintf( e->path, sizeof(e->path), "%.511s", full );
        if (is_dir)
        {
            e->kind = EENTRY_DIR;
            snprintf( e->type_label, sizeof(e->type_label), "Folder" );
        }
        else if (has_exe_ext( de->d_name ))
        {
            unsigned short machine = 0;

            e->kind = EENTRY_EXE;
            format_size( (unsigned long long)st.st_size, e->size_label, sizeof(e->size_label) );
            if (d->ctx->machine_of && !d->ctx->machine_of( full, &machine ))
            {
                e->machine = machine;
                snprintf( e->type_label, sizeof(e->type_label),
                          machine == 0x8664 ? "Application (x64)" :
                          machine == 0x014c ? "Application (x86)" : "Application" );
            }
            else snprintf( e->type_label, sizeof(e->type_label), "Executable" );
        }
        else
        {
            e->kind = EENTRY_FILE;
            format_size( (unsigned long long)st.st_size, e->size_label, sizeof(e->size_label) );
            snprintf( e->type_label, sizeof(e->type_label), "File" );
        }
    }
    closedir( dp );
    if (d->entry_count > 1)
        qsort( d->entries, (size_t)d->entry_count, sizeof(d->entries[0]), compare_entries );
}

static void explorer_go_up( struct desktop_state *d )
{
    char parent[512];
    char *slash;
    int i;

    if (!d->exp_dir[0]) return;
    if (!strcasecmp( d->exp_dir, d->ctx->drive_c ) || !strcasecmp( d->exp_dir, "sdmc:" ) ||
        !strcasecmp( d->exp_dir, "sdmc:/" ))
    {
        explorer_load_dir( d, "" );
        return;
    }
    for (i = 0; i < d->usb_count; i++)
    {
        if (!strcasecmp( d->exp_dir, d->usb[i].path ))
        {
            explorer_load_dir( d, "" );
            return;
        }
    }
    snprintf( parent, sizeof(parent), "%s", d->exp_dir );
    while (strlen( parent ) > 1 && parent[strlen( parent ) - 1] == '/')
        parent[strlen( parent ) - 1] = 0;
    slash = strrchr( parent, '/' );
    if (!slash)
    {
        explorer_load_dir( d, "" );
        return;
    }
    *slash = 0;
    if (!strcasecmp( parent, "sdmc:" ))
        explorer_load_dir( d, "sdmc:" );
    else
        explorer_load_dir( d, parent );
}

static void rebuild_desktop_icons( struct desktop_state *d )
{
    static const struct { enum icon_kind kind; const char *label; } builtins[] =
    {
        { DICON_COMPUTER, "My Computer" },
        { DICON_DRIVE_C,  "C: Drive" },
        { DICON_EXPLORER, "File Explorer" },
        { DICON_SETTINGS, "Control Panel" },
    };
    int i, count = 0, games = d->ctx->game_count ? d->ctx->game_count( d->ctx->opaque ) : 0;

    for (i = 0; i < (int)(sizeof(builtins) / sizeof(builtins[0])) && count < ICON_MAX; i++)
    {
        struct desktop_icon *ic = &d->icons[count];
        ic->kind = builtins[i].kind;
        ic->game_index = -1;
        snprintf( ic->label, sizeof(ic->label), "%s", builtins[i].label );
        ic->rect = (SDL_Rect){
            ICON_MARGIN_X + (count / ICON_ROWS) * ICON_CELL_W,
            ICON_MARGIN_Y + (count % ICON_ROWS) * ICON_CELL_H,
            ICON_CELL_W - 8, ICON_CELL_H - 8
        };
        count++;
    }
    for (i = 0; i < games && count < ICON_MAX; i++)
    {
        struct launcher_desktop_game g;
        struct desktop_icon *ic = &d->icons[count];

        memset( &g, 0, sizeof(g) );
        d->ctx->game_info( d->ctx->opaque, i, &g );
        ic->kind = DICON_GAME;
        ic->game_index = i;
        snprintf( ic->label, sizeof(ic->label), "%s", g.title[0] ? g.title : "Program" );
        ic->rect = (SDL_Rect){
            ICON_MARGIN_X + (count / ICON_ROWS) * ICON_CELL_W,
            ICON_MARGIN_Y + (count % ICON_ROWS) * ICON_CELL_H,
            ICON_CELL_W - 8, ICON_CELL_H - 8
        };
        count++;
    }
    d->icon_count = count;
    if (d->icon_sel >= d->icon_count) d->icon_sel = d->icon_count > 0 ? d->icon_count - 1 : 0;
}

static void open_explorer( struct desktop_state *d, const char *dir )
{
    if (!d->exp_open || dir != NULL) explorer_load_dir( d, dir ? dir : d->exp_dir );
    d->exp_open = 1;
    d->exp_minimized = 0;
    d->start_open = 0;
    d->programs_open = 0;
    d->focus = FOCUS_EXPLORER;
}

/* Geometry helpers so drawing and hit-testing always agree. */
static SDL_Rect explorer_active_rect( const struct desktop_state *d )
{
    if (d->exp_maximized) return (SDL_Rect){ 0, 0, DESKTOP_W, WORK_H };
    return d->exp_rect;
}

static void explorer_parts( const struct desktop_state *d, SDL_Rect *win, SDL_Rect *title,
                            SDL_Rect *btn_min, SDL_Rect *btn_max, SDL_Rect *btn_close,
                            SDL_Rect *btn_up, SDL_Rect *btn_drives, SDL_Rect *btn_c, SDL_Rect *btn_z,
                            SDL_Rect *addr, SDL_Rect *list, SDL_Rect *sb_up, SDL_Rect *sb_down,
                            SDL_Rect *status )
{
    SDL_Rect w = explorer_active_rect( d );
    int bw = 24, bh = 22, by = w.y + 6;
    int ty = w.y + 3 + TITLEBAR_H + 4;
    int list_y = ty + TOOLBAR_H + COLHDR_H;
    int list_h = w.y + w.h - STATUSBAR_H - 4 - list_y;

    *win = w;
    *title = (SDL_Rect){ w.x + 3, w.y + 3, w.w - 6, TITLEBAR_H };
    *btn_close = (SDL_Rect){ w.x + w.w - 6 - bw, by, bw, bh };
    *btn_max   = (SDL_Rect){ btn_close->x - bw - 3, by, bw, bh };
    *btn_min   = (SDL_Rect){ btn_max->x - bw - 2, by, bw, bh };

    *btn_up     = (SDL_Rect){ w.x + 8, ty + 2, 54, 28 };
    *btn_drives = (SDL_Rect){ btn_up->x + 58, ty + 2, 74, 28 };
    *btn_c      = (SDL_Rect){ btn_drives->x + 78, ty + 2, 42, 28 };
    *btn_z      = (SDL_Rect){ btn_c->x + 46, ty + 2, 42, 28 };
    *addr       = (SDL_Rect){ btn_z->x + 50, ty + 3,
                              (w.x + w.w - 8) - (btn_z->x + 50), 26 };

    *list    = (SDL_Rect){ w.x + 6, list_y, w.w - 12 - SCROLLBAR_W, list_h > 40 ? list_h : 40 };
    *sb_up   = (SDL_Rect){ list->x + list->w, list->y, SCROLLBAR_W, SCROLLBAR_W };
    *sb_down = (SDL_Rect){ list->x + list->w, list->y + list->h - SCROLLBAR_W, SCROLLBAR_W, SCROLLBAR_W };
    *status  = (SDL_Rect){ w.x + 6, w.y + w.h - STATUSBAR_H - 3, w.w - 12, STATUSBAR_H };
}

static SDL_Rect start_button_rect(void)
{
    return (SDL_Rect){ 6, WORK_H + 5, 102, TASKBAR_H - 10 };
}

static SDL_Rect taskbar_explorer_rect(void)
{
    return (SDL_Rect){ 116, WORK_H + 5, 210, TASKBAR_H - 10 };
}

static SDL_Rect taskbar_launcher_rect( const struct desktop_state *d )
{
    int x = d->exp_open ? 334 : 116;
    return (SDL_Rect){ x, WORK_H + 5, 168, TASKBAR_H - 10 };
}

static SDL_Rect start_menu_rect(void)
{
    int h = START_COUNT * START_ITEM_H + 16;
    return (SDL_Rect){ 4, WORK_H - h, START_MENU_W, h };
}

static SDL_Rect programs_submenu_rect( const struct desktop_state *d )
{
    SDL_Rect sm = start_menu_rect();
    int games = d->ctx->game_count ? d->ctx->game_count( d->ctx->opaque ) : 0;
    int rows = games > 0 ? (games < SUBMENU_MAX_ROWS ? games : SUBMENU_MAX_ROWS) : 1;
    int h = rows * SUBMENU_ITEM_H + 10;
    int y = sm.y + 4;

    if (y + h > WORK_H) y = WORK_H - h;
    return (SDL_Rect){ sm.x + sm.w - 2, y, SUBMENU_W, h };
}

static void draw_desktop_icons( struct desktop_state *d )
{
    struct ui *ui = d->ui;
    int i;

    for (i = 0; i < d->icon_count; i++)
    {
        const struct desktop_icon *ic = &d->icons[i];
        int selected = (d->focus == FOCUS_DESKTOP && d->icon_sel == i);
        int ix = ic->rect.x + (ic->rect.w - 44) / 2;
        int iy = ic->rect.y + 6;
        SDL_Rect label_bg = { ic->rect.x + 2, ic->rect.y + 54, ic->rect.w - 4, 34 };

        if (selected)
        {
            ui_fill( ui, ic->rect.x, ic->rect.y, ic->rect.w, ic->rect.h, (SDL_Color){ 0, 0, 128, 120 } );
            ui_border( ui, ic->rect.x, ic->rect.y, ic->rect.w, ic->rect.h, 1, COL_WHITE );
        }

        switch (ic->kind)
        {
        case DICON_COMPUTER: draw_icon_computer( ui, ix, iy, 44 ); break;
        case DICON_DRIVE_C:  draw_icon_drive( ui, ix, iy, 44 ); break;
        case DICON_EXPLORER: draw_icon_folder( ui, ix, iy, 44 ); break;
        case DICON_SETTINGS: draw_icon_settings( ui, ix, iy, 44 ); break;
        case DICON_GAME:
        {
            struct launcher_desktop_game g;
            memset( &g, 0, sizeof(g) );
            d->ctx->game_info( d->ctx->opaque, ic->game_index, &g );
            if (g.icon)
            {
                SDL_Rect dst = { ix, iy, 44, 44 };
                draw_bevel( ui, (SDL_Rect){ ix - 2, iy - 2, 48, 48 }, 0, COL_FACE );
                SDL_SetTextureColorMod( g.icon, 255, 255, 255 );
                SDL_SetTextureAlphaMod( g.icon, 255 );
                SDL_RenderCopy( ui->renderer, g.icon, NULL, &dst );
            }
            else draw_icon_exe( ui, ix, iy, 44 );
            break;
        }
        }

        draw_rect_fill( ui, label_bg, selected ? COL_NAVY : COL_SCRIM );
        ui_text_fit( ui, ui->small, label_bg.x + 4,
                     label_bg.y + (label_bg.h - TTF_FontHeight( ui->small )) / 2,
                     label_bg.w - 8, ic->label, COL_WHITE, selected );
    }
}

static void draw_explorer( struct desktop_state *d )
{
    struct ui *ui = d->ui;
    SDL_Rect win, title, bmin, bmax, bclose, bup, bdrv, bc, bz, addr, list, sb_up, sb_down, status;
    int active = (d->focus == FOCUS_EXPLORER);
    int visible_rows, i, ty_text;
    char title_buf[560], status_buf[160];

    if (!d->exp_open || d->exp_minimized) return;
    explorer_parts( d, &win, &title, &bmin, &bmax, &bclose,
                    &bup, &bdrv, &bc, &bz, &addr, &list, &sb_up, &sb_down, &status );

    /* Window outer frame */
    draw_bevel( ui, win, 0, COL_FACE );

    /* Titlebar */
    ui_gradient( ui, title.x, title.y, title.w, title.h,
                 active ? COL_NAVY : COL_INACTIVE_L,
                 active ? COL_TITLE_R : COL_INACTIVE_R, 1 );
    draw_icon_folder( ui, title.x + 5, title.y + 4, 20 );
    snprintf( title_buf, sizeof(title_buf), "File Explorer - %s", d->exp_dos );
    ui_text_fit( ui, ui->small, title.x + 30,
                 title.y + (title.h - TTF_FontHeight( ui->small )) / 2,
                 bmin.x - (title.x + 36), title_buf, COL_WHITE, 0 );

    /* Titlebar buttons */
    draw_bevel( ui, bmin, 0, COL_FACE );
    ui_fill( ui, bmin.x + 6, bmin.y + bmin.h - 7, 11, 2, COL_BLACK );

    draw_bevel( ui, bmax, 0, COL_FACE );
    ui_border( ui, bmax.x + 6, bmax.y + 5, 12, 11, 1, COL_BLACK );
    ui_fill( ui, bmax.x + 6, bmax.y + 5, 12, 3, COL_BLACK );

    draw_bevel( ui, bclose, 0, COL_FACE );
    ui_text_centered( ui, ui->small, bclose.x + bclose.w / 2,
                      bclose.y + (bclose.h - TTF_FontHeight( ui->small )) / 2 - 1,
                      "X", COL_BLACK );

    /* Toolbar */
    ty_text = (bup.h - TTF_FontHeight( ui->small )) / 2;
    draw_bevel( ui, bup, 0, COL_FACE );
    ui_text_centered( ui, ui->small, bup.x + bup.w / 2, bup.y + ty_text, "Up", COL_BLACK );
    draw_bevel( ui, bdrv, 0, COL_FACE );
    ui_text_centered( ui, ui->small, bdrv.x + bdrv.w / 2, bdrv.y + ty_text, "Drives", COL_BLACK );
    draw_bevel( ui, bc, 0, COL_FACE );
    ui_text_centered( ui, ui->small, bc.x + bc.w / 2, bc.y + ty_text, "C:", COL_BLACK );
    draw_bevel( ui, bz, 0, COL_FACE );
    ui_text_centered( ui, ui->small, bz.x + bz.w / 2, bz.y + ty_text, "Z:", COL_BLACK );

    draw_sunken_thin( ui, addr, COL_WHITE );
    ui_text_fit( ui, ui->small, addr.x + 8,
                 addr.y + (addr.h - TTF_FontHeight( ui->small )) / 2,
                 addr.w - 16, d->exp_dos, COL_BLACK, 0 );

    /* Column header */
    {
        SDL_Rect hdr = { list.x, list.y - COLHDR_H, list.w + SCROLLBAR_W, COLHDR_H };
        int type_x = list.x + list.w * 56 / 100;
        int size_x = list.x + list.w * 82 / 100;

        draw_bevel( ui, hdr, 0, COL_FACE );
        ui_text( ui, ui->small, list.x + 8, hdr.y + 2, "Name", COL_BLACK );
        ui_fill( ui, type_x - 6, hdr.y + 3, 1, hdr.h - 6, COL_SHADOW );
        ui_text( ui, ui->small, type_x, hdr.y + 2, "Type", COL_BLACK );
        ui_fill( ui, size_x - 6, hdr.y + 3, 1, hdr.h - 6, COL_SHADOW );
        ui_text( ui, ui->small, size_x, hdr.y + 2, "Size", COL_BLACK );
    }

    /* File list */
    draw_sunken_thin( ui, list, COL_WHITE );
    visible_rows = (list.h - 4) / EXPLORER_ROW_H;
    if (visible_rows < 1) visible_rows = 1;
    if (d->entry_sel < d->entry_scroll) d->entry_scroll = d->entry_sel;
    if (d->entry_sel >= d->entry_scroll + visible_rows)
        d->entry_scroll = d->entry_sel - visible_rows + 1;
    if (d->entry_scroll < 0) d->entry_scroll = 0;

    if (d->exp_error[0])
    {
        ui_text( ui, ui->small, list.x + 14, list.y + 14, d->exp_error, (SDL_Color){ 160, 0, 0, 255 } );
    }
    else if (d->entry_count == 0)
    {
        ui_text( ui, ui->small, list.x + 14, list.y + 14, "This folder is empty.", COL_MUTED );
    }
    else
    {
        int type_x = list.x + list.w * 56 / 100;
        int size_x = list.x + list.w * 82 / 100;

        for (i = 0; i < visible_rows && d->entry_scroll + i < d->entry_count; i++)
        {
            int idx = d->entry_scroll + i;
            const struct explorer_entry *e = &d->entries[idx];
            SDL_Rect row = { list.x + 2, list.y + 2 + i * EXPLORER_ROW_H, list.w - 4, EXPLORER_ROW_H };
            int sel = (idx == d->entry_sel);
            SDL_Color fg = sel ? COL_WHITE : COL_BLACK;
            SDL_Color sub = sel ? COL_LIGHT2 : COL_MUTED;
            int ty = row.y + (row.h - TTF_FontHeight( ui->small )) / 2;

            if (sel) draw_rect_fill( ui, row, active ? COL_NAVY : COL_SHADOW );
            else if (i & 1) draw_rect_fill( ui, row, COL_ROW_ALT );

            switch (e->kind)
            {
            case EENTRY_DRIVE: draw_icon_drive( ui, row.x + 4, row.y + 4, 22 ); break;
            case EENTRY_DIR:   draw_icon_folder( ui, row.x + 4, row.y + 4, 22 ); break;
            case EENTRY_EXE:   draw_icon_exe( ui, row.x + 4, row.y + 4, 22 ); break;
            default:           draw_icon_file( ui, row.x + 4, row.y + 4, 22 ); break;
            }
            ui_text_fit( ui, ui->small, row.x + 32, ty, type_x - (row.x + 42), e->name, fg, sel && active );
            ui_text_fit( ui, ui->small, type_x, ty, size_x - type_x - 8, e->type_label, sub, 0 );
            if (e->size_label[0])
                ui_text_fit( ui, ui->small, size_x, ty, (row.x + row.w - 8) - size_x, e->size_label, sub, 0 );
        }
    }

    /* Scrollbar */
    ui_fill( ui, sb_up.x, list.y, SCROLLBAR_W, list.h, COL_LIGHT2 );
    draw_bevel( ui, sb_up, 0, COL_FACE );
    ui_text_centered( ui, ui->small, sb_up.x + sb_up.w / 2, sb_up.y, "^", COL_BLACK );
    draw_bevel( ui, sb_down, 0, COL_FACE );
    ui_text_centered( ui, ui->small, sb_down.x + sb_down.w / 2, sb_down.y - 1, "v", COL_BLACK );
    if (d->entry_count > visible_rows)
    {
        int track_y = sb_up.y + sb_up.h;
        int track_h = sb_down.y - track_y;
        int thumb_h = clamp_int( track_h * visible_rows / d->entry_count, 24, track_h );
        int max_scroll = d->entry_count - visible_rows;
        int thumb_y = track_y + (track_h - thumb_h) * d->entry_scroll / (max_scroll > 0 ? max_scroll : 1);

        draw_bevel( ui, (SDL_Rect){ sb_up.x, thumb_y, SCROLLBAR_W, thumb_h }, 0, COL_FACE );
    }

    /* Status bar */
    draw_sunken_thin( ui, status, COL_FACE );
    if (d->entry_count > 0 && d->entry_sel < d->entry_count && d->entries[d->entry_sel].kind == EENTRY_EXE)
        snprintf( status_buf, sizeof(status_buf), "%d items  |  A: Run .exe  Y: Add to Library  B: Up",
                  d->entry_count );
    else
        snprintf( status_buf, sizeof(status_buf), "%d items  |  A: Open  B: Up  +: Start Menu",
                  d->entry_count );
    ui_text_fit( ui, ui->small, status.x + 8,
                 status.y + (status.h - TTF_FontHeight( ui->small )) / 2,
                 status.w - 16, status_buf, COL_MUTED, 0 );
}

static void draw_start_menu( struct desktop_state *d )
{
    static const char *const labels[START_COUNT] =
    {
        [START_PROGRAMS] = "Programs  >",
        [START_EXPLORER] = "File Explorer",
        [START_RUN]      = "Run...",
        [START_SETTINGS] = "Control Panel",
        [START_LAUNCHER] = "Autorun Launcher",
        [START_EXIT]     = "Shut Down...",
    };
    struct ui *ui = d->ui;
    SDL_Rect sm = start_menu_rect();
    int i;

    if (!d->start_open) return;

    draw_bevel( ui, sm, 0, COL_FACE );
    /* Left vertical brand strip */
    ui_gradient( ui, sm.x + 3, sm.y + 3, START_BANNER_W, sm.h - 6, COL_NAVY, COL_TITLE_R, 0 );

    for (i = 0; i < START_COUNT; i++)
    {
        SDL_Rect item = { sm.x + 3 + START_BANNER_W + 2, sm.y + 6 + i * START_ITEM_H,
                          sm.w - START_BANNER_W - 8, START_ITEM_H };
        int sel = ((d->focus == FOCUS_START || d->focus == FOCUS_PROGRAMS) && d->start_sel == i);
        int ty = item.y + (item.h - TTF_FontHeight( ui->small )) / 2;

        if (i == START_EXIT)
            ui_fill( ui, item.x + 2, item.y - 1, item.w - 4, 1, COL_SHADOW );
        if (sel) draw_rect_fill( ui, item, COL_NAVY );
        ui_text( ui, ui->small, item.x + 12, ty, labels[i], sel ? COL_WHITE : COL_BLACK );
    }

    if (d->programs_open)
    {
        SDL_Rect sub = programs_submenu_rect( d );
        int games = d->ctx->game_count ? d->ctx->game_count( d->ctx->opaque ) : 0;
        int rows = games > 0 ? (games < SUBMENU_MAX_ROWS ? games : SUBMENU_MAX_ROWS) : 1;

        draw_bevel( ui, sub, 0, COL_FACE );
        if (games == 0)
        {
            ui_text( ui, ui->small, sub.x + 12, sub.y + 8, "(No games in library)", COL_MUTED );
        }
        else
        {
            if (d->programs_sel < d->programs_scroll) d->programs_scroll = d->programs_sel;
            if (d->programs_sel >= d->programs_scroll + rows)
                d->programs_scroll = d->programs_sel - rows + 1;
            for (i = 0; i < rows && d->programs_scroll + i < games; i++)
            {
                int idx = d->programs_scroll + i;
                struct launcher_desktop_game g;
                SDL_Rect row = { sub.x + 4, sub.y + 5 + i * SUBMENU_ITEM_H,
                                 sub.w - 8, SUBMENU_ITEM_H };
                int sel = (d->focus == FOCUS_PROGRAMS && idx == d->programs_sel);

                memset( &g, 0, sizeof(g) );
                d->ctx->game_info( d->ctx->opaque, idx, &g );
                if (sel) draw_rect_fill( ui, row, COL_NAVY );
                draw_icon_exe( ui, row.x + 4, row.y + 4, 22 );
                ui_text_fit( ui, ui->small, row.x + 30,
                             row.y + (row.h - TTF_FontHeight( ui->small )) / 2,
                             row.w - 36, g.title, sel ? COL_WHITE : COL_BLACK, sel );
            }
        }
    }
}

static void draw_taskbar( struct desktop_state *d )
{
    struct ui *ui = d->ui;
    SDL_Rect bar = { 0, WORK_H, DESKTOP_W, TASKBAR_H };
    SDL_Rect start_btn = start_button_rect();
    SDL_Rect exp_btn = taskbar_explorer_rect();
    SDL_Rect lnch_btn = taskbar_launcher_rect( d );
    SDL_Rect tray = { DESKTOP_W - 178, WORK_H + 5, 172, TASKBAR_H - 10 };
    char tray_text[64] = "";
    int ty;

    draw_rect_fill( ui, bar, COL_FACE );
    ui_fill( ui, 0, WORK_H, DESKTOP_W, 1, COL_LIGHT );
    ui_fill( ui, 0, WORK_H + 1, DESKTOP_W, 1, COL_LIGHT2 );

    /* Start button */
    draw_bevel( ui, start_btn, d->start_open, d->start_open ? COL_LIGHT2 : COL_FACE );
    draw_win_mark( ui, start_btn.x + 10, start_btn.y + (start_btn.h - 16) / 2, 16 );
    ty = start_btn.y + (start_btn.h - TTF_FontHeight( ui->small )) / 2;
    ui_text( ui, ui->small, start_btn.x + 34, ty, "Start", COL_BLACK );

    /* File Explorer task button */
    if (d->exp_open)
    {
        int active = (!d->exp_minimized && d->focus == FOCUS_EXPLORER);
        draw_bevel( ui, exp_btn, active, active ? COL_LIGHT2 : COL_FACE );
        draw_icon_folder( ui, exp_btn.x + 6, exp_btn.y + 4, 20 );
        ui_text_fit( ui, ui->small, exp_btn.x + 30, ty, exp_btn.w - 36, "File Explorer", COL_BLACK, 0 );
    }

    /* Quick Launcher switch button */
    draw_bevel( ui, lnch_btn, 0, COL_FACE );
    ui_text_centered( ui, ui->small, lnch_btn.x + lnch_btn.w / 2, ty, "Autorun Launcher", COL_BLACK );

    /* Hint text in middle-right open space */
    ui_text_right( ui, ui->small, tray.x - 14, ty, "+: Start   R-Stick: Cursor", COL_MUTED );

    /* System tray (battery + clock) */
    draw_sunken_thin( ui, tray, COL_FACE );
    if ((d->status_bits & (LAUNCHER_STATUS_BATTERY | LAUNCHER_STATUS_CLOCK)) ==
        (LAUNCHER_STATUS_BATTERY | LAUNCHER_STATUS_CLOCK))
        snprintf( tray_text, sizeof(tray_text), "%d%%%s  %02d:%02d",
                  d->battery, d->charging ? "+" : "", d->clock_hour, d->clock_minute );
    else if (d->status_bits & LAUNCHER_STATUS_CLOCK)
        snprintf( tray_text, sizeof(tray_text), "%02d:%02d", d->clock_hour, d->clock_minute );
    else if (d->status_bits & LAUNCHER_STATUS_BATTERY)
        snprintf( tray_text, sizeof(tray_text), "%d%%%s", d->battery, d->charging ? "+" : "" );
    else
        snprintf( tray_text, sizeof(tray_text), "Autorun" );
    ui_text_centered( ui, ui->small, tray.x + tray.w / 2, ty, tray_text, COL_BLACK );
}

static int activate_desktop_icon( struct desktop_state *d, int idx, char *target, size_t size )
{
    if (idx < 0 || idx >= d->icon_count) return 0;
    switch (d->icons[idx].kind)
    {
    case DICON_COMPUTER:
        open_explorer( d, "" );
        return 0;
    case DICON_DRIVE_C:
        open_explorer( d, d->ctx->drive_c );
        return 0;
    case DICON_EXPLORER:
        open_explorer( d, d->exp_dir[0] ? d->exp_dir : d->ctx->drive_c );
        return 0;
    case DICON_SETTINGS:
        if (d->ctx->open_settings) d->ctx->open_settings( d->ctx->opaque );
        rebuild_desktop_icons( d );
        ui_start_screen( d->ui );
        return 0;
    case DICON_GAME:
        if (d->ctx->launch_game && d->ctx->launch_game( d->ctx->opaque, d->icons[idx].game_index, target, size ))
            return 1;
        rebuild_desktop_icons( d );
        ui_start_screen( d->ui );
        return 0;
    }
    return 0;
}

static int activate_explorer_entry( struct desktop_state *d, int idx, char *target, size_t size )
{
    const struct explorer_entry *e;

    if (idx < 0 || idx >= d->entry_count) return 0;
    e = &d->entries[idx];
    if (e->kind == EENTRY_DRIVE || e->kind == EENTRY_DIR)
    {
        explorer_load_dir( d, e->path );
        return 0;
    }
    if (e->kind == EENTRY_EXE)
    {
        if (d->ctx->launch_path && d->ctx->launch_path( d->ctx->opaque, e->path, target, size ))
            return 1;
        ui_start_screen( d->ui );
        return 0;
    }
    ui_toast( d->ui, "Only .exe programs can be launched.", 2400 );
    return 0;
}

static int run_dialog( struct desktop_state *d, char *target, size_t size )
{
    char path[512];

    snprintf( path, sizeof(path), "%s", d->exp_dir[0] ? d->exp_dir : d->ctx->drive_c );
    if (!launcher_platform_prompt( "Run program (enter path to .exe)", path, path, sizeof(path) ) || !path[0])
    {
        ui_start_screen( d->ui );
        return 0;
    }
    if (d->ctx->launch_path && d->ctx->launch_path( d->ctx->opaque, path, target, size ))
        return 1;
    ui_start_screen( d->ui );
    return 0;
}

/* Returns -1 to stay in desktop, or enum launcher_desktop_result to leave. */
static int activate_start_item( struct desktop_state *d, int item, char *target, size_t size )
{
    switch (item)
    {
    case START_PROGRAMS:
        d->programs_open = 1;
        d->programs_sel = 0;
        d->programs_scroll = 0;
        d->focus = FOCUS_PROGRAMS;
        return -1;
    case START_EXPLORER:
        open_explorer( d, d->exp_open ? NULL : d->ctx->drive_c );
        return -1;
    case START_RUN:
        d->start_open = 0;
        d->programs_open = 0;
        d->focus = (d->exp_open && !d->exp_minimized) ? FOCUS_EXPLORER : FOCUS_DESKTOP;
        if (run_dialog( d, target, size )) return LAUNCHER_DESKTOP_LAUNCH;
        return -1;
    case START_SETTINGS:
        d->start_open = 0;
        d->programs_open = 0;
        if (d->ctx->open_settings) d->ctx->open_settings( d->ctx->opaque );
        rebuild_desktop_icons( d );
        d->focus = (d->exp_open && !d->exp_minimized) ? FOCUS_EXPLORER : FOCUS_DESKTOP;
        ui_start_screen( d->ui );
        return -1;
    case START_LAUNCHER:
        return LAUNCHER_DESKTOP_TO_LAUNCHER;
    case START_EXIT:
        d->start_open = 0;
        d->programs_open = 0;
        if (ui_confirm( d->ui, "Shut Down Autorun", "Close Autorun and go back to the Homebrew Menu?", "Shut Down" ))
            return LAUNCHER_DESKTOP_EXIT;
        d->focus = (d->exp_open && !d->exp_minimized) ? FOCUS_EXPLORER : FOCUS_DESKTOP;
        ui_start_screen( d->ui );
        return -1;
    }
    return -1;
}

/* Handle a left-click or tap at (x, y). Returns -1 to keep running, or result code. */
static int handle_click( struct desktop_state *d, int x, int y, char *target, size_t size )
{
    Uint32 now = SDL_GetTicks();
    SDL_Rect start_btn = start_button_rect();
    SDL_Rect exp_btn = taskbar_explorer_rect();
    SDL_Rect lnch_btn = taskbar_launcher_rect( d );

    /* 1. Start Menu & Programs submenu take priority when open */
    if (d->start_open)
    {
        SDL_Rect sm = start_menu_rect();

        if (d->programs_open)
        {
            SDL_Rect sub = programs_submenu_rect( d );
            if (point_in( x, y, sub ))
            {
                int games = d->ctx->game_count ? d->ctx->game_count( d->ctx->opaque ) : 0;
                int row = (y - (sub.y + 5)) / SUBMENU_ITEM_H;
                int idx = d->programs_scroll + row;

                if (games > 0 && idx >= 0 && idx < games)
                {
                    d->programs_sel = idx;
                    d->start_open = 0;
                    d->programs_open = 0;
                    if (d->ctx->launch_game && d->ctx->launch_game( d->ctx->opaque, idx, target, size ))
                        return LAUNCHER_DESKTOP_LAUNCH;
                    rebuild_desktop_icons( d );
                    ui_start_screen( d->ui );
                }
                return -1;
            }
        }
        if (point_in( x, y, sm ))
        {
            int idx = (y - (sm.y + 6)) / START_ITEM_H;
            if (idx >= 0 && idx < START_COUNT)
            {
                d->start_sel = idx;
                ui_sound( d->ui, LAUNCHER_SOUND_ACCEPT );
                return activate_start_item( d, idx, target, size );
            }
            return -1;
        }
        if (!point_in( x, y, start_btn ))
        {
            d->start_open = 0;
            d->programs_open = 0;
            d->focus = (d->exp_open && !d->exp_minimized) ? FOCUS_EXPLORER : FOCUS_DESKTOP;
        }
    }

    /* 2. Taskbar */
    if (y >= WORK_H)
    {
        if (point_in( x, y, start_btn ))
        {
            d->start_open = !d->start_open;
            d->programs_open = 0;
            d->start_sel = 0;
            d->focus = d->start_open ? FOCUS_START :
                       (d->exp_open && !d->exp_minimized ? FOCUS_EXPLORER : FOCUS_DESKTOP);
            ui_sound( d->ui, LAUNCHER_SOUND_ACCEPT );
            return -1;
        }
        if (d->exp_open && point_in( x, y, exp_btn ))
        {
            if (d->exp_minimized)
            {
                d->exp_minimized = 0;
                d->focus = FOCUS_EXPLORER;
            }
            else if (d->focus == FOCUS_EXPLORER)
            {
                d->exp_minimized = 1;
                d->focus = FOCUS_DESKTOP;
            }
            else d->focus = FOCUS_EXPLORER;
            ui_sound( d->ui, LAUNCHER_SOUND_ACCEPT );
            return -1;
        }
        if (point_in( x, y, lnch_btn ))
        {
            ui_sound( d->ui, LAUNCHER_SOUND_ACCEPT );
            return LAUNCHER_DESKTOP_TO_LAUNCHER;
        }
        return -1;
    }

    /* 3. File Explorer window */
    if (d->exp_open && !d->exp_minimized)
    {
        SDL_Rect win, title, bmin, bmax, bclose, bup, bdrv, bc, bz, addr, list, sb_up, sb_down, status;
        explorer_parts( d, &win, &title, &bmin, &bmax, &bclose,
                        &bup, &bdrv, &bc, &bz, &addr, &list, &sb_up, &sb_down, &status );
        if (point_in( x, y, win ))
        {
            d->focus = FOCUS_EXPLORER;
            if (point_in( x, y, bclose ))
            {
                d->exp_open = 0;
                d->exp_minimized = 0;
                d->focus = FOCUS_DESKTOP;
                ui_sound( d->ui, LAUNCHER_SOUND_BACK );
                return -1;
            }
            if (point_in( x, y, bmin ))
            {
                d->exp_minimized = 1;
                d->focus = FOCUS_DESKTOP;
                ui_sound( d->ui, LAUNCHER_SOUND_BACK );
                return -1;
            }
            if (point_in( x, y, bmax ))
            {
                if (!d->exp_maximized) d->exp_saved = d->exp_rect;
                else d->exp_rect = d->exp_saved;
                d->exp_maximized = !d->exp_maximized;
                ui_sound( d->ui, LAUNCHER_SOUND_ACCEPT );
                return -1;
            }
            if (point_in( x, y, bup ))    { explorer_go_up( d ); return -1; }
            if (point_in( x, y, bdrv ))   { explorer_load_dir( d, "" ); return -1; }
            if (point_in( x, y, bc ))     { explorer_load_dir( d, d->ctx->drive_c ); return -1; }
            if (point_in( x, y, bz ))     { explorer_load_dir( d, "sdmc:" ); return -1; }
            if (point_in( x, y, sb_up ))
            {
                if (d->entry_scroll > 0) d->entry_scroll--;
                if (d->entry_sel > 0) d->entry_sel--;
                return -1;
            }
            if (point_in( x, y, sb_down ))
            {
                if (d->entry_sel + 1 < d->entry_count) d->entry_sel++;
                return -1;
            }
            if (point_in( x, y, list ) && d->entry_count > 0)
            {
                int row = (y - (list.y + 2)) / EXPLORER_ROW_H;
                int idx = d->entry_scroll + row;
                if (idx >= 0 && idx < d->entry_count)
                {
                    int dbl = (d->click_area == FOCUS_EXPLORER && d->click_index == idx &&
                               now - d->click_time <= DBLCLICK_MS);
                    d->entry_sel = idx;
                    d->click_area = FOCUS_EXPLORER;
                    d->click_index = idx;
                    d->click_time = now;
                    if (dbl)
                    {
                        ui_sound( d->ui, LAUNCHER_SOUND_ACCEPT );
                        if (activate_explorer_entry( d, idx, target, size ))
                            return LAUNCHER_DESKTOP_LAUNCH;
                    }
                }
            }
            return -1;
        }
    }

    /* 4. Desktop icons */
    d->focus = FOCUS_DESKTOP;
    {
        int i;
        for (i = 0; i < d->icon_count; i++)
        {
            if (point_in( x, y, d->icons[i].rect ))
            {
                int dbl = (d->click_area == FOCUS_DESKTOP && d->click_index == i &&
                           now - d->click_time <= DBLCLICK_MS);
                d->icon_sel = i;
                d->click_area = FOCUS_DESKTOP;
                d->click_index = i;
                d->click_time = now;
                if (dbl)
                {
                    ui_sound( d->ui, LAUNCHER_SOUND_ACCEPT );
                    if (activate_desktop_icon( d, i, target, size ))
                        return LAUNCHER_DESKTOP_LAUNCH;
                }
                return -1;
            }
        }
    }
    return -1;
}

static void update_cursor_and_drag( struct desktop_state *d )
{
    struct ui *ui = d->ui;
    Uint32 now = SDL_GetTicks();
    float dt = d->last_tick ? (float)(now - d->last_tick) / 16.667f : 1.0f;
    int rx = ui->axes[SDL_CONTROLLER_AXIS_RIGHTX];
    int ry = ui->axes[SDL_CONTROLLER_AXIS_RIGHTY];

    if (dt > 3.0f) dt = 3.0f;
    d->last_tick = now;

    if (ui->pointer_moved)
    {
        d->cursor_x = (float)clamp_int( ui->pointer_x, 0, DESKTOP_W - 1 );
        d->cursor_y = (float)clamp_int( ui->pointer_y, 0, DESKTOP_H - 1 );
        d->pointer_mode = 1;
        ui->pointer_moved = 0;
    }
    if (abs( rx ) > STICK_DEADZONE || abs( ry ) > STICK_DEADZONE)
    {
        float nx = abs( rx ) > STICK_DEADZONE ? (float)rx / 32767.0f : 0.0f;
        float ny = abs( ry ) > STICK_DEADZONE ? (float)ry / 32767.0f : 0.0f;
        d->cursor_x = clamp_int( (int)(d->cursor_x + nx * CURSOR_SPEED * dt), 0, DESKTOP_W - 1 );
        d->cursor_y = clamp_int( (int)(d->cursor_y + ny * CURSOR_SPEED * dt), 0, DESKTOP_H - 1 );
        d->pointer_mode = 1;
        ui->busy_until = now + 80;
    }

    /* Titlebar drag with touchscreen or host mouse */
    if (d->exp_open && !d->exp_minimized && !d->exp_maximized)
    {
        if (ui->pointer_down)
        {
            if (!d->dragging)
            {
                SDL_Rect win, title, bmin, bmax, bclose, bup, bdrv, bc, bz, addr, list, sb_up, sb_down, status;
                explorer_parts( d, &win, &title, &bmin, &bmax, &bclose,
                                &bup, &bdrv, &bc, &bz, &addr, &list, &sb_up, &sb_down, &status );
                if (point_in( ui->pointer_x, ui->pointer_y, title ) &&
                    !point_in( ui->pointer_x, ui->pointer_y, bmin ) &&
                    !point_in( ui->pointer_x, ui->pointer_y, bmax ) &&
                    !point_in( ui->pointer_x, ui->pointer_y, bclose ))
                {
                    d->dragging = 1;
                    d->drag_ox = ui->pointer_x - d->exp_rect.x;
                    d->drag_oy = ui->pointer_y - d->exp_rect.y;
                    d->focus = FOCUS_EXPLORER;
                }
            }
            else
            {
                d->exp_rect.x = clamp_int( ui->pointer_x - d->drag_ox, -d->exp_rect.w + 160, DESKTOP_W - 160 );
                d->exp_rect.y = clamp_int( ui->pointer_y - d->drag_oy, 0, WORK_H - TITLEBAR_H - 8 );
            }
        }
        else d->dragging = 0;
    }
    else d->dragging = 0;
}

enum launcher_desktop_result launcher_desktop_run( struct launcher_desktop_ctx *ctx,
                                                   char *target, size_t target_size )
{
    struct desktop_state d;
    struct ui *ui = ctx->ui;
    struct ui_input input;

    memset( &d, 0, sizeof(d) );
    d.ctx = ctx;
    d.ui = ui;
    d.cursor_x = DESKTOP_W / 2.0f;
    d.cursor_y = WORK_H / 2.0f;
    d.exp_rect = (SDL_Rect){ 300, 44, 910, 586 };
    d.exp_saved = d.exp_rect;
    d.focus = FOCUS_DESKTOP;

    rebuild_desktop_icons( &d );
    explorer_load_dir( &d, ctx->drive_c );
    d.exp_open = 1;
    d.focus = FOCUS_EXPLORER;

    ui_start_screen( ui );
    while (ui_begin_frame( ui ))
    {
        Uint32 now = SDL_GetTicks();

        if (ctx->pump_icons) ctx->pump_icons( ctx->opaque );
        if (!d.status_tick || now - d.status_tick >= 5000)
        {
            d.status_bits = launcher_platform_status( &d.clock_hour, &d.clock_minute,
                                                      &d.battery, &d.charging );
            d.status_tick = now;
        }
        update_cursor_and_drag( &d );

        while (ui_poll( ui, &input ))
        {
            if (input.touch == UI_TOUCH_TAP)
            {
                int res;
                d.cursor_x = (float)clamp_int( input.x, 0, DESKTOP_W - 1 );
                d.cursor_y = (float)clamp_int( input.y, 0, DESKTOP_H - 1 );
                d.pointer_mode = 1;
                res = handle_click( &d, input.x, input.y, target, target_size );
                if (res >= 0) return (enum launcher_desktop_result)res;
                continue;
            }
            if ((input.touch == UI_TOUCH_SCROLL_UP || input.touch == UI_TOUCH_SCROLL_DOWN) &&
                d.exp_open && !d.exp_minimized && d.entry_count > 0)
            {
                int delta = (input.touch == UI_TOUCH_SCROLL_UP ? 1 : -1) * (input.steps ? input.steps : 1);
                d.entry_sel = clamp_int( d.entry_sel + delta, 0, d.entry_count - 1 );
                continue;
            }

            if (input.button == UI_NONE) continue;

            if (input.button == UI_PLUS)
            {
                d.start_open = !d.start_open;
                d.programs_open = 0;
                d.start_sel = 0;
                d.pointer_mode = 0;
                d.focus = d.start_open ? FOCUS_START :
                          (d.exp_open && !d.exp_minimized ? FOCUS_EXPLORER : FOCUS_DESKTOP);
                ui_sound( ui, LAUNCHER_SOUND_ACCEPT );
                continue;
            }
            if (input.button == UI_L)
            {
                ui_sound( ui, LAUNCHER_SOUND_ACCEPT );
                return LAUNCHER_DESKTOP_TO_LAUNCHER;
            }
            if (input.button == UI_R)
            {
                if (d.exp_open && !d.exp_minimized)
                    d.focus = (d.focus == FOCUS_EXPLORER) ? FOCUS_DESKTOP : FOCUS_EXPLORER;
                else
                    open_explorer( &d, d.exp_dir[0] ? d.exp_dir : ctx->drive_c );
                d.start_open = 0;
                d.programs_open = 0;
                d.pointer_mode = 0;
                continue;
            }

            /* D-pad / Left stick navigation switches cleanly to focus mode */
            if (input.button == UI_UP || input.button == UI_DOWN ||
                input.button == UI_LEFT || input.button == UI_RIGHT)
            {
                d.pointer_mode = 0;
                if (d.focus == FOCUS_PROGRAMS)
                {
                    int games = ctx->game_count ? ctx->game_count( ctx->opaque ) : 0;
                    if (input.button == UI_LEFT) { d.programs_open = 0; d.focus = FOCUS_START; }
                    else if (input.button == UI_UP && d.programs_sel > 0) d.programs_sel--;
                    else if (input.button == UI_DOWN && d.programs_sel + 1 < games) d.programs_sel++;
                }
                else if (d.focus == FOCUS_START)
                {
                    if (input.button == UI_UP) d.start_sel = (d.start_sel + START_COUNT - 1) % START_COUNT;
                    else if (input.button == UI_DOWN) d.start_sel = (d.start_sel + 1) % START_COUNT;
                    else if (input.button == UI_RIGHT && d.start_sel == START_PROGRAMS)
                    {
                        d.programs_open = 1;
                        d.programs_sel = 0;
                        d.focus = FOCUS_PROGRAMS;
                    }
                }
                else if (d.focus == FOCUS_EXPLORER && d.exp_open && !d.exp_minimized)
                {
                    if (input.button == UI_UP && d.entry_sel > 0) d.entry_sel--;
                    else if (input.button == UI_DOWN && d.entry_sel + 1 < d.entry_count) d.entry_sel++;
                    else if (input.button == UI_LEFT) explorer_go_up( &d );
                }
                else if (d.icon_count > 0)
                {
                    if (input.button == UI_UP && d.icon_sel > 0) d.icon_sel--;
                    else if (input.button == UI_DOWN && d.icon_sel + 1 < d.icon_count) d.icon_sel++;
                    else if (input.button == UI_LEFT && d.icon_sel >= ICON_ROWS) d.icon_sel -= ICON_ROWS;
                    else if (input.button == UI_RIGHT && d.icon_sel + ICON_ROWS < d.icon_count) d.icon_sel += ICON_ROWS;
                }
                continue;
            }

            if (input.button == UI_ZL || input.button == UI_ZR)
            {
                if (d.focus == FOCUS_EXPLORER && d.entry_count > 0)
                {
                    int step = input.button == UI_ZL ? -8 : 8;
                    d.entry_sel = clamp_int( d.entry_sel + step, 0, d.entry_count - 1 );
                }
                continue;
            }

            if (input.button == UI_A)
            {
                if (d.pointer_mode)
                {
                    int res = handle_click( &d, (int)d.cursor_x, (int)d.cursor_y, target, target_size );
                    if (res >= 0) return (enum launcher_desktop_result)res;
                }
                else if (d.focus == FOCUS_PROGRAMS)
                {
                    int games = ctx->game_count ? ctx->game_count( ctx->opaque ) : 0;
                    if (games > 0 && d.programs_sel < games)
                    {
                        d.start_open = 0;
                        d.programs_open = 0;
                        ui_sound( ui, LAUNCHER_SOUND_ACCEPT );
                        if (ctx->launch_game && ctx->launch_game( ctx->opaque, d.programs_sel, target, target_size ))
                            return LAUNCHER_DESKTOP_LAUNCH;
                        rebuild_desktop_icons( &d );
                        ui_start_screen( ui );
                    }
                }
                else if (d.focus == FOCUS_START)
                {
                    int res;
                    ui_sound( ui, LAUNCHER_SOUND_ACCEPT );
                    res = activate_start_item( &d, d.start_sel, target, target_size );
                    if (res >= 0) return (enum launcher_desktop_result)res;
                }
                else if (d.focus == FOCUS_EXPLORER && d.exp_open && !d.exp_minimized)
                {
                    ui_sound( ui, LAUNCHER_SOUND_ACCEPT );
                    if (activate_explorer_entry( &d, d.entry_sel, target, target_size ))
                        return LAUNCHER_DESKTOP_LAUNCH;
                }
                else if (d.focus == FOCUS_DESKTOP)
                {
                    ui_sound( ui, LAUNCHER_SOUND_ACCEPT );
                    if (activate_desktop_icon( &d, d.icon_sel, target, target_size ))
                        return LAUNCHER_DESKTOP_LAUNCH;
                }
                continue;
            }

            if (input.button == UI_B)
            {
                ui_sound( ui, LAUNCHER_SOUND_BACK );
                if (d.programs_open)
                {
                    d.programs_open = 0;
                    d.focus = FOCUS_START;
                }
                else if (d.start_open)
                {
                    d.start_open = 0;
                    d.focus = (d.exp_open && !d.exp_minimized) ? FOCUS_EXPLORER : FOCUS_DESKTOP;
                }
                else if (d.focus == FOCUS_EXPLORER && d.exp_open && !d.exp_minimized)
                {
                    if (d.exp_dir[0]) explorer_go_up( &d );
                    else
                    {
                        d.exp_minimized = 1;
                        d.focus = FOCUS_DESKTOP;
                    }
                }
                continue;
            }

            if (input.button == UI_Y)
            {
                if (d.focus == FOCUS_EXPLORER && d.exp_open && !d.exp_minimized &&
                    d.entry_sel >= 0 && d.entry_sel < d.entry_count &&
                    d.entries[d.entry_sel].kind == EENTRY_EXE)
                {
                    if (ctx->add_path && ctx->add_path( ctx->opaque, d.entries[d.entry_sel].path ))
                    {
                        rebuild_desktop_icons( &d );
                        ui_toast( ui, "Added shortcut to Desktop and Library.", 2600 );
                    }
                    ui_start_screen( ui );
                }
                else if (d.focus == FOCUS_DESKTOP && d.icon_sel >= 0 && d.icon_sel < d.icon_count &&
                         d.icons[d.icon_sel].kind == DICON_GAME)
                {
                    if (ctx->game_options &&
                        ctx->game_options( ctx->opaque, d.icons[d.icon_sel].game_index, target, target_size ))
                        return LAUNCHER_DESKTOP_LAUNCH;
                    rebuild_desktop_icons( &d );
                    ui_start_screen( ui );
                }
                continue;
            }

            if (input.button == UI_X)
            {
                if (d.focus == FOCUS_EXPLORER && d.exp_open && !d.exp_minimized)
                    explorer_load_dir( &d, "" );
                else
                    open_explorer( &d, "" );
                continue;
            }

            if (input.button == UI_MINUS)
            {
                if (ctx->open_settings) ctx->open_settings( ctx->opaque );
                rebuild_desktop_icons( &d );
                ui_start_screen( ui );
                continue;
            }
        }

        /* Draw frame */
        ui_gradient( ui, 0, 0, DESKTOP_W, WORK_H, COL_BG_TOP, COL_BG_BOT, 0 );
        draw_desktop_icons( &d );
        draw_explorer( &d );
        draw_taskbar( &d );
        draw_start_menu( &d );
        draw_cursor( ui, (int)d.cursor_x, (int)d.cursor_y );
        ui_fade( ui );
        ui_present( ui );
        ui_wait( ui );
    }
    return LAUNCHER_DESKTOP_EXIT;
}
