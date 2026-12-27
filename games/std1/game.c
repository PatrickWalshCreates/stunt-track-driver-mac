/* SPDX-License-Identifier: GPL-3.0-or-later
 * Hot Wheels Stunt Track Driver (1998): stunt.exe, a Watcom program drawing in software through DirectDraw. */
#include "win32/win32.h"
#include "host/host.h"
#include "overlay_options.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

const char game_title[] = "Hot Wheels Stunt Track Driver";
const char game_exe[] = "stunt.exe";
const char game_volume_label[] = "Sle";

/* ---- F1 > Extras. The menu's thread asks; the game's thread does it, at the pointer's next turn. */
static volatile int open_tracks;
static void ask_tracks(void) { open_tracks = 1; }
static void add_rows(void) {
    static const OverlayOption row = {.page = "Extras", .label = "Open All Tracks",
        .help = "Opens the two hidden tracks, as winning does. The game keeps them open.",
        .where = "The track selection: when it is next opened.", .action = ask_tracks, .action_label = "Open"};
    host_add_option(&row);
    if (getenv("HWSTD_OPEN_TRACKS")) ask_tracks();      /* tests */
}

void game_setup(void) {
    add_rows();
    /* the installer's one registry value: where the big files stayed on the CD */
    win32_reg_set_string("SOFTWARE\\MATTEL\\STUNT TRACK DRIVER\\1.0", "CDDATADIR", "C:\\data");
}

/* ---- the menus' pointer. The game adds up DirectInput movements from wherever its pointer (two floats) was, so in a
 * window it drifts from the real one. Each movement of the real mouse now gives the step that lands on it; until the
 * mouse moves, the arrow keys' and the pad's place stands. */
enum { G_POINTER_X = 0x48544c, G_POINTER_Y = 0x485450, G_MOUSE_X = 0x5fc410, G_MOUSE_Y = 0x5fc414 };
void win32_cursor(int *x, int *y, uint32_t *buttons);
static float rdf(uint32_t a) { float v; memcpy(&v, M + a, 4); return v; }

extern void orig_f_00428cd4(X86 *c);
void f_00428cd4(X86 *c) {
    static int seen_x = -1, seen_y;
    if (open_tracks) {
        open_tracks = 0;
        char path[1200];
        for (uint32_t k = 1; k <= 6; k++) { wr32(0x5fa110 + 4 * k, 1); wr32(0x485918 + 4 * k, 1); }
        snprintf(path, sizeof path, "%s/saves", win32_save_dir);        /* and what the game writes then */
        mkdir(path, 0755);
        strlcat(path, "/onoff.dat", sizeof path);
        FILE *f = fopen(path, "wb");
        if (f) { fwrite(M + 0x48591c, 4, 7, f); fclose(f); }
    }
    int x, y;
    uint32_t b;
    win32_cursor(&x, &y, &b);
    if (seen_x < 0) { seen_x = 320; seen_y = 240; }
    int moved = x != seen_x || y != seen_y;
    seen_x = x;
    seen_y = y;
    wr32(G_MOUSE_X, moved ? (uint32_t)(int)(x - rdf(G_POINTER_X)) : 0);
    wr32(G_MOUSE_Y, moved ? (uint32_t)(int)(y - rdf(G_POINTER_Y)) : 0);
    orig_f_00428cd4(c);
}

/* ---- the frame rate. Nothing in the game waits for the screen: the menus drew thousands of pictures a second. */
extern void orig_f_00414e88(X86 *c);
void f_00414e88(X86 *c) {
    static uint64_t next;
    uint64_t now = host_ticks_ns(), step = 1000000000ull / 60;
    if (now < next) win32_unlocked_sleep_ns(next - now);
    else if (now > next + step) next = now;
    next += step;
    orig_f_00414e88(c);
}
