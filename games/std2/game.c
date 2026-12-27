/* SPDX-License-Identifier: GPL-3.0-or-later
 * Hot Wheels Stunt Track Driver 2: Get'n Dirty (2000): stunt2.exe, DirectDraw 7 and Direct3D 7. */
#include "win32/win32.h"
#include "host/host.h"
#include "glide/glide.h"
#include "overlay_options.h"
#include "video.h"

#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>

const char game_title[] = "Hot Wheels Stunt Track Driver 2";
const char game_exe[] = "stunt2.exe";
const char game_volume_label[] = "HotWheelsStuntTrackDriver2";

/* ---- the few Windows calls the kit does not have */
static void GetDC(X86 *c) { RET(c, 1, 0x4dc); }
static void SetRect(X86 *c) {
    for (uint32_t k = 0; k < 4; k++) wr32(ARG(0) + 4 * k, ARG(1 + k));
    RET(c, 5, 1);
}
static void GetFileInformationByHandle(X86 *c) {
    Handle *h = handle_get(ARG(0), H_FILE);
    struct stat st;
    if (!h || fstat((int)(intptr_t)h->obj, &st)) { win32_set_last_error(6); RET(c, 2, 0); return; }
    uint32_t p = ARG(1);
    uint64_t t = ((uint64_t)st.st_mtime + 11644473600ull) * 10000000ull;       /* a FILETIME */
    memset(M + p, 0, 52);
    wr32(p, 0x80);
    for (uint32_t k = 4; k < 28; k += 8) { wr32(p + k, (uint32_t)t); wr32(p + k + 4, (uint32_t)(t >> 32)); }
    wr32(p + 32, (uint32_t)((uint64_t)st.st_size >> 32)); wr32(p + 36, (uint32_t)st.st_size);
    wr32(p + 40, 1); wr32(p + 48, (uint32_t)st.st_ino);
    RET(c, 2, 1);
}
static const Win32Export more[] = {{"user32.dll!GetDC", GetDC}, {"user32.dll!SetRect", SetRect},
    {"kernel32.dll!GetFileInformationByHandle", GetFileInformationByHandle}, {0, 0}};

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
    video_init();
    win32_register(more);
    /* what the installer wrote: the disc, for the movies and big files that a small installation leaves there; here
     * they lie in the game's own data folder */
    win32_reg_set_string("SOFTWARE\\Mattel\\Stunt Track Driver 2\\1.0", "CDDATADIR", "C:");
    glide_set_size(640 * 3, 480 * 3);
    glide_add_rows();
}

void video_frame(void) {
}

/* ---- the menus' pointer (two whole numbers) adds up DirectInput movements, so in a window it drifts from the real one.
 * Each movement of the real mouse gives the step that lands on it; until it moves, the pad's or the arrow keys' place stands. */
enum { G_POINTER_X = 0x4c0bc0, G_POINTER_Y = 0x4dcc64, G_MOVED_X = 0x67c900, G_MOVED_Y = 0x67c904 };
void win32_cursor(int *x, int *y, uint32_t *buttons);
extern void orig_f_004a2210(X86 *c);
void f_004a2210(X86 *c) {
    static int seen_x = -1, seen_y;
    if (open_tracks) {
        open_tracks = 0;
        for (uint32_t k = 0; k < 6; k++) wr32(0x4c346c + 0x114 * k, 0);
        x86_callback(c, 0x478d60, 0, NULL);          /* the game writes them to track.bin */
    }
    int x, y;
    uint32_t b;
    win32_cursor(&x, &y, &b);
    if (seen_x < 0) { seen_x = x; seen_y = y; }
    int moved = x != seen_x || y != seen_y;
    seen_x = x;
    seen_y = y;
    wr32(G_MOVED_X, moved ? (uint32_t)(x - (int)rd32(G_POINTER_X)) : 0);
    wr32(G_MOVED_Y, moved ? (uint32_t)(y - (int)rd32(G_POINTER_Y)) : 0);
    orig_f_004a2210(c);
}
