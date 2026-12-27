/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
void video_init(void);                  /* d3d7.c: registers ddraw.dll's DirectX 7 exports */
void video_frame(void);                 /* game.c: before each picture is shown */
typedef struct { unsigned frames, tris, last_tris, locks, pixels; double lo_ms; } VideoStats;
extern VideoStats video_stats;
