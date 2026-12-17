/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_VIDEO_PS5_H
#define PS5PCGL_VIDEO_PS5_H

/* Optional, on the main thread after root selection. video_show_screen takes ownership. */
void video_loading_start(void);
int video_show_screen(unsigned seconds, const char *build, int interactive);
#endif
