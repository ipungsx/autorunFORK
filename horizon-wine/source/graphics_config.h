#ifndef WINE_NX_GRAPHICS_CONFIG_H
#define WINE_NX_GRAPHICS_CONFIG_H

void wine_nx_graphics_configure(int frame_limit, int vsync);
void wine_nx_upscaling_configure(int mode, float sharpness);
void wine_nx_render_scale_configure(int percent);
int wine_nx_screen_width(void);
int wine_nx_screen_height(void);

#endif
