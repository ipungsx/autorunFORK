/*
 * Winlator-style Windows Desktop shell for Autorun's SDL2 launcher.
 *
 * Horizon OS runs one Wine process at a time, so the desktop lives in the
 * launcher layer: users browse C:, Z: and USB drives in File Explorer,
 * launch games from desktop icons or the Start menu, and return here when
 * reopen-the-launcher-on-exit is enabled.
 */
#ifndef WINE_NX_LAUNCHER_DESKTOP_H
#define WINE_NX_LAUNCHER_DESKTOP_H

#include <stddef.h>
#include "launcher.h"
#include "launcher_ui.h"

enum launcher_desktop_result
{
    LAUNCHER_DESKTOP_EXIT = 0,
    LAUNCHER_DESKTOP_LAUNCH = 1,
    LAUNCHER_DESKTOP_TO_LAUNCHER = 2,
};

struct launcher_desktop_game
{
    char title[128];
    char path[512];
    char dos[256];
    unsigned short machine;
    SDL_Texture *icon;
    int icon_w;
    int icon_h;
};

struct launcher_desktop_launch_opts
{
    const char *args;
    const char *cwd;
    int windowed;
    int installer_handoff;
    int return_to_desktop;
};

struct launcher_desktop_ctx
{
    struct ui *ui;
    void *opaque;
    const char *runtime_dir;
    const char *drive_c;
    const char *build;
    int address_space_bits;
    int emummc;

    int (*machine_of)( const char *path, unsigned short *machine );
    int (*list_usb)( struct wine_nx_launcher_usb_volume *volumes, int max );

    int  (*game_count)( void *opaque );
    void (*game_info)( void *opaque, int index, struct launcher_desktop_game *out );
    void (*pump_icons)( void *opaque );
    int  (*launch_game)( void *opaque, int index, char *target, size_t size );
    int  (*launch_path)( void *opaque, const char *path, char *target, size_t size );
    int  (*launch_path_ex)( void *opaque, const char *path, const struct launcher_desktop_launch_opts *opts,
                            char *target, size_t size );
    int  (*add_path)( void *opaque, const char *path );
    int  (*remove_game)( void *opaque, int index );
    int  (*rename_game)( void *opaque, int index, const char *new_title );
    int  (*game_options)( void *opaque, int index, char *target, size_t size );
    void (*open_settings)( void *opaque );
};

enum launcher_desktop_result launcher_desktop_run( struct launcher_desktop_ctx *ctx,
                                                   char *target, size_t target_size );

#endif
