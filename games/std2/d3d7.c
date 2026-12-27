/* SPDX-License-Identifier: GPL-3.0-or-later
 * DirectDraw 7 and Direct3D 7 for Stunt Track Driver 2, drawn by the kit's GPU display list (its Glide layer, whose
 * list, textures and frame hand-over are used from here without the Glide API). The game draws screen-space triangles
 * with one texture, and locks the 16-bit back buffer to draw its 2D parts (menus, HUD) itself.
 *
 * Every operation goes into two lists: `list` in window pixels for the GPU, and `lo` in the game's own 640 x 480, which
 * the CPU draws when the game locks the back buffer, so that it reads and blends with the picture so far. At unlock the
 * pixels it changed become an operation in both lists. */
/* the CPU's drawing keeps one work buffer: the game's thread (lo_sync) and glide.c's worker take turns */
#include "glide/glide_int.h"
#include <pthread.h>
static pthread_mutex_t raster_mutex = PTHREAD_MUTEX_INITIALIZER;
static void raster_in_turn(const GList *l, GTarget *t) {
    pthread_mutex_lock(&raster_mutex);
    glide_raster(l, t);
    pthread_mutex_unlock(&raster_mutex);
}
#define glide_raster raster_in_turn
#include "glide/glide.c"
#undef glide_raster
#define glide_raster raster_in_turn
#include "video.h"
#include <stddef.h>

enum { D3D_OK = 0, DDERR_NOTFOUND7 = (int)0x887600ff };
#define DD_FAIL 0x80004005u
enum { DDSD_CAPS = 1, DDSD_HEIGHT = 2, DDSD_WIDTH = 4, DDSD_PITCH = 8, DDSD_BACKBUFFERCOUNT = 0x20, DDSD_LPSURFACE = 0x800,
       DDSD_PIXELFORMAT = 0x1000 };
enum { CAPS_BACK = 4, CAPS_TEXTURE = 0x1000, CAPS_PRIMARY = 0x200, CAPS_Z = 0x20000 };

typedef struct Surf {
    uint32_t obj, mem, caps, back;
    int w, h, pitch, bpp;
    uint32_t mr, mg, mb, ma;            /* pixel format masks */
    int dirty;                          /* a texture whose pixels changed since tex was made */
    GTex *tex;
} Surf;

static uint32_t vt_dd, vt_surf, vt_d3d, vt_dev;
static Surf *primary, *backbuf;
static int vtrace;
#define VTRACE(...) do { if (vtrace) x86_log("[d3d] " __VA_ARGS__); } while (0)

static void unimpl(X86 *c) {
    x86_fatal("DirectX method %s is not implemented (return address %08x)", x86_current_thunk, rd32(c->r[ESP]));
}

/* ---- the picture at the game's own size */
static GList lo;
static GTarget lot;                     /* the back buffer */
static uint32_t *lo_front;              /* the front buffer's pixels: Flip exchanges the two */
static unsigned lo_drawn;               /* operations of lo that are in lot */
static uint16_t *lock_before;
static int lock_synced;                 /* the guest's copy of the back buffer is lot's picture */
static int locked;
VideoStats video_stats;

static uint32_t from565(uint32_t v) {
    return (v >> 11) * 255 / 31 | ((v >> 5 & 63) * 255 / 63) << 8 | ((v & 31) * 255 / 31) << 16 | 0xff000000u;
}

/* In a race the game locks the back buffer and draws nothing with it: after some such pictures lot is no longer drawn
 * (lazy). The first lock that does draw brings it back; what it drew is found by comparing, without the picture. */
static int lazy, quiet;
static GTex *lo_retired;                /* textures the game changed or released while lo still draws with them */
static int lo_waits;                    /* lo is the picture already shown: it belongs into lo_front */
static void lo_sync(void);
static void lo_drop(void) {
    for (unsigned k = 0; k < lo.nops; k++) if (lo.ops[k].kind == OP_LFB) free(lo.ops[k].lfb);
    lo.nops = lo.nstates = lo_drawn = 0;
    lo_waits = 0;
    while (lo_retired) { GTex *t = lo_retired; lo_retired = t->next; t->next = retired; retired = t; }
}
static void lo_retire(GTex *t) {
    GTex **l = lo.nops ? &lo_retired : &retired;
    t->next = *l;
    *l = t;
}

static GOp *lo_op(const GOp *o) {
    if (lo_waits) {                     /* the next picture begins: with everything cleared, nobody needs the last one */
        const GState *st = &list.states[o->state];
        if (o->kind == OP_CLEAR && st->rgb_mask && st->depth_mask) lo_drop();
        else lo_sync();
    }
    if (lo.nops == lo.capops) { lo.capops = lo.capops ? lo.capops * 2 : 4096; lo.ops = realloc(lo.ops, lo.capops * sizeof *lo.ops); }
    if (!lo.nstates || memcmp(&lo.states[lo.nstates - 1], &list.states[o->state], offsetof(GState, clip))) {
        if (lo.nstates == lo.capstates) { lo.capstates = lo.capstates ? lo.capstates * 2 : 256; lo.states = realloc(lo.states, lo.capstates * sizeof *lo.states); }
        GState *s = &lo.states[lo.nstates++];
        *s = list.states[o->state];
        s->clip[0] = s->clip[1] = 0; s->clip[2] = game_w; s->clip[3] = game_h;
    }
    GOp *l = &lo.ops[lo.nops++];
    *l = *o;
    l->state = lo.nstates - 1;
    return l;
}

/* draw what lot does not have yet */
static void lo_sync(void) {
    if (lo_drawn < lo.nops) {
        uint64_t t0 = host_ticks_ns();
        GList part = lo;
        part.ops += lo_drawn;
        part.nops -= lo_drawn;
        GTarget at = lot;
        if (lo_waits) at.color = lo_front;
        glide_raster(&part, &at);
        lock_synced = 0;
        video_stats.lo_ms += (double)(host_ticks_ns() - t0) / 1e6;
    }
    lo_drop();
}

static void full_box(GOp *o) { o->bb[0] = o->bb[1] = 0; o->bb[2] = tgt.w; o->bb[3] = tgt.h; }

/* a rectangle of game pixels (RGBA; alpha 0: unchanged) into the GPU's list; lot has it already */
static void add_pixels(int x, int y, int w, int h, uint32_t *px) {
    GOp *o = new_op(OP_LFB);
    o->state = state_index();
    o->lx = x; o->ly = y; o->lw = w; o->lh = h;
    o->lfb = px;
    o->bb[0] = (int)floorf(x * tgt.sx + tgt.ox); o->bb[1] = (int)floorf(y * tgt.sy);
    o->bb[2] = (int)ceilf((x + w) * tgt.sx + tgt.ox); o->bb[3] = (int)ceilf((y + h) * tgt.sy);
    video_stats.pixels += (unsigned)(w * h);
}

static void add_clear(int color, int depth, uint32_t rgba, float z, int lo_too) {
    uint8_t rm = cur.rgb_mask, dm = cur.depth_mask;
    cur.rgb_mask = (uint8_t)color; cur.depth_mask = (uint8_t)depth;
    dirty = 1;
    GOp *o = new_op(OP_CLEAR);
    o->state = state_index();
    o->color = rgba;
    o->depth = z;
    full_box(o);
    if (lo_too) { GOp *l = lo_op(o); l->bb[2] = game_w; l->bb[3] = game_h; lock_synced = 0; }
    cur.rgb_mask = rm; cur.depth_mask = dm;
    dirty = 1;
}

/* the first operation of a picture: unless it clears everything, the back buffer's old picture lies under it */
static void begin_picture(void) {
    if (list.nops) return;
    lo_sync();
    add_clear(1, 1, 0xff000000u, 0, 0);
    uint32_t *px = malloc((size_t)game_w * game_h * 4);
    for (int k = 0; k < game_w * game_h; k++) px[k] = lot.color[k] | 0xff000000u;
    add_pixels(0, 0, game_w, game_h, px);
}

static void set_mode(int w, int h) {
    game_w = w; game_h = h;
    color_fmt = 0;
    host_set_mode(w, h, 16);
    setup_target();
    free(lot.color); free(lot.depth); free(lo_front); free(lock_before);
    lot = (GTarget){ .w = w, .h = h, .sx = 1, .sy = 1, .ox = 0, .color = calloc((size_t)w * h, 4), .depth = calloc((size_t)w * h, 4) };
    lo_front = calloc((size_t)w * h, 4);
    lock_before = calloc((size_t)w * h, 2);
    memset(&cur, 0, sizeof cur);
    cur.cc_fn = 1; cur.ac_fn = 1; cur.tc_fn = 1; cur.tc_afn = 1;
    cur.bl_s = 4; cur.bl_as = 4;
    cur.at_fn = 7;
    cur.depth_fn = 3; cur.depth_mask = 1;
    cur.rgb_mask = 1; cur.a_mask = 1;
    cur.filt_min = cur.filt_mag = 1; cur.mip_mode = 1;
    set_clip_full();
    dirty = 1;
}

/* ---- surfaces */
static Surf *S(uint32_t obj) { return obj ? com_host(obj) : NULL; }

static void put_desc(uint32_t p, const Surf *s, int mem) {
    uint32_t size = rd32(p);
    if (size != 124) size = 124;
    memset(M + p, 0, size);
    wr32(p, size);
    wr32(p + 4, DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT | (mem ? DDSD_LPSURFACE : 0));
    wr32(p + 8, (uint32_t)s->h); wr32(p + 12, (uint32_t)s->w); wr32(p + 16, (uint32_t)s->pitch);
    if (mem) wr32(p + 36, s->mem);
    wr32(p + 72, 32);
    wr32(p + 76, s->caps & CAPS_Z ? 0x400 : 0x40 | (s->ma ? 1 : 0));
    wr32(p + 84, (uint32_t)s->bpp);
    wr32(p + 88, s->mr); wr32(p + 92, s->mg); wr32(p + 96, s->mb); wr32(p + 100, s->ma);
    wr32(p + 104, s->caps);
}

static Surf *new_surf(int w, int h, int bpp, uint32_t caps) {
    Surf *s = calloc(1, sizeof *s);
    s->w = w; s->h = h; s->bpp = bpp; s->caps = caps;
    s->pitch = (w * bpp / 8 + 7) & ~7;
    s->mr = 0xf800; s->mg = 0x7e0; s->mb = 0x1f;
    s->mem = x86_alloc((uint32_t)(s->pitch * h), 4096);
    s->obj = com_new(vt_surf, 0, s);
    return s;
}

static void Surf_Release(X86 *c) {
    uint32_t o = ARG(0), n = rd32(o + 4);
    Surf *s = S(o);
    com_Release(c);
    if (n > 1 || !s || !(s->caps & CAPS_TEXTURE)) return;
    if (cur.tex == s->tex) { cur.tex = NULL; dirty = 1; }
    if (s->tex) { lo_retire(s->tex); s->tex = NULL; }
    if (s->mem) { x86_free(s->mem); s->mem = 0; }
}

static void present(void) {
    /* NFSPC_VIDEO_STATS=1: every 2 s */
    static int stats = -1;
    static uint64_t since;
    if (stats < 0) stats = getenv("NFSPC_VIDEO_STATS") != NULL;
    begin_picture();                    /* nothing drawn: the back buffer as it is */
    if (!lazy) lo_sync();
    unsigned tris = 0;
    for (unsigned k = 0; k < list.nops; k++) tris += list.ops[k].kind == OP_TRI;
    video_stats.frames++; video_stats.tris += tris; video_stats.last_tris = tris;
    if (stats) {
        uint64_t now = host_ticks_ns();
        if (!since) since = now;
        if (now - since >= 2000000000ull) {
            double f = video_stats.frames;
            x86_log("[video] %.1f pictures a second; each: %.0f triangles, %.2f locks, %.0f pixels copied, %.2f ms at game size\n",
                    f * 1e9 / (double)(now - since), video_stats.tris / f, video_stats.locks / f, video_stats.pixels / f, video_stats.lo_ms / f);
            memset(&video_stats, 0, sizeof video_stats);
            since = now;
        }
    }
    video_frame();
    hand_over();
    setup_target();
}

static void Surf_Flip(X86 *c) {
    VTRACE("Flip\n");
    present();
    uint32_t *t = lot.color; lot.color = lo_front; lo_front = t;
    lo_waits = lo.nops != 0;
    lock_synced = 0;
    RET(c, 3, D3D_OK);
}

static void Surf_Lock(X86 *c) {
    Surf *s = S(ARG(0));
    uint32_t rect = ARG(1), d = ARG(2);
    if (s == backbuf && lazy) {
        locked = 1;                     /* its memory is as the last Unlock left it, and lock_before the same */
        video_stats.locks++;
    } else if (s == backbuf || s == primary) {
        if (s == primary) lazy = quiet = 0;
        if (lo_waits) lo_sync();
        if (s == primary && !list.nops) memcpy(lot.color, lo_front, (size_t)game_w * game_h * 4), lock_synced = 0;
        lo_sync();
        if (!lock_synced) {
            for (int y = 0; y < game_h; y++) {
                uint16_t *r = (uint16_t *)(M + s->mem + (uint32_t)(y * s->pitch));
                const uint32_t *q = lot.color + (size_t)y * game_w;
                for (int x = 0; x < game_w; x++) lock_before[y * game_w + x] = r[x] = to565(q[x]);
            }
            lock_synced = 1;
        }
        locked = 1;
        video_stats.locks++;
    }
    put_desc(d, s, 1);
    if (rect) wr32(d + 36, s->mem + rd32(rect + 4) * (uint32_t)s->pitch + rd32(rect) * (uint32_t)(s->bpp / 8));
    VTRACE("Lock %08x %dx%d from %08x\n", s->obj, s->w, s->h, rd32(c->r[ESP]));
    RET(c, 5, D3D_OK);
}

static void Surf_Unlock(X86 *c) {
    Surf *s = S(ARG(0));
    if ((s == backbuf || s == primary) && locked) {
        locked = 0;
        int x0 = game_w, y0 = game_h, x1 = 0, y1 = 0;
        for (int y = 0; y < game_h; y++) {
            const uint16_t *r = (const uint16_t *)(M + s->mem + (uint32_t)(y * s->pitch)), *b = lock_before + (size_t)y * game_w;
            if (!memcmp(r, b, (size_t)game_w * 2)) continue;
            int a = 0, z = game_w;
            while (r[a] == b[a]) a++;
            while (r[z - 1] == b[z - 1]) z--;
            if (a < x0) x0 = a;
            if (z > x1) x1 = z;
            if (y < y0) y0 = y;
            y1 = y + 1;
        }
        if (x0 >= x1) { if (s == backbuf && ++quiet > 20) lazy = 1; }
        else {
            quiet = 0;
            if (lazy) { lazy = 0; lo_sync(); }
            int first = !list.nops, w = x1 - x0, h = y1 - y0;
            uint32_t *px = first ? NULL : malloc((size_t)w * h * 4);
            for (int y = y0; y < y1; y++) {
                const uint16_t *r = (const uint16_t *)(M + s->mem + (uint32_t)(y * s->pitch));
                uint16_t *b = lock_before + (size_t)y * game_w;
                uint32_t *q = lot.color + (size_t)y * game_w;
                for (int x = x0; x < x1; x++) {
                    uint32_t v = 0;
                    if (r[x] != b[x]) { q[x] = v = from565(r[x]); b[x] = r[x]; }
                    if (px) px[(y - y0) * w + x - x0] = v;
                }
            }
            if (first) begin_picture();     /* takes all of lot, these pixels too */
            else add_pixels(x0, y0, w, h, px);
        }
        if (s == primary) present();
    } else s->dirty = 1;
    RET(c, 2, D3D_OK);
}

static void Surf_Blt(X86 *c) {
    uint32_t flags = ARG(4), fx = ARG(5), src = ARG(2);
    Surf *s = S(ARG(0));
    if (flags & 0x400) {                    /* a colour fill */
        if (s != backbuf || ARG(1)) x86_fatal("Blt: a colour fill of part of a surface (from %08x)", rd32(c->r[ESP]));
        add_clear(1, 0, from565(rd32(fx + 80)), 0, 1);
    } else if (s == primary && S(src) == backbuf) {     /* windowed: back to front, without exchanging them */
        lazy = 0;
        present();
        memcpy(lo_front, lot.color, (size_t)game_w * game_h * 4);
    } else x86_fatal("Blt with flags %x from %08x", flags, rd32(c->r[ESP]));
    RET(c, 6, D3D_OK);
}

static void Surf_GetAttached(X86 *c) {
    Surf *s = S(ARG(0));
    if (!s->back) { wr32(ARG(2), 0); RET(c, 3, 0x887600ffu); return; }
    wr32(s->back + 4, rd32(s->back + 4) + 1);
    wr32(ARG(2), s->back);
    RET(c, 3, D3D_OK);
}
static void Surf_GetDesc(X86 *c) { put_desc(ARG(1), S(ARG(0)), 0); RET(c, 2, D3D_OK); }
static void Surf_GetPF(X86 *c) {
    uint32_t t = x86_alloc(124, 16);
    wr32(t, 124);
    put_desc(t, S(ARG(0)), 0);
    memmove(M + ARG(1), M + t + 72, 32);
    x86_free(t);
    RET(c, 2, D3D_OK);
}
static void ok1(X86 *c) { RET(c, 1, D3D_OK); }
static void ok2(X86 *c) { RET(c, 2, D3D_OK); }
static void ok3(X86 *c) { RET(c, 3, D3D_OK); }

/* ---- textures: decoded with their smaller levels made here, so that distant track and scenery do not shimmer */
static uint32_t widen_bits(uint32_t v, uint32_t mask) {
    if (!mask) return 255;
    int sh = __builtin_ctz(mask);
    uint32_t top = mask >> sh;
    return ((v & mask) >> sh) * 255 / top;
}

static GTex *make_tex(Surf *s) {
    GTex *t = calloc(1, sizeof *t);
    int w = s->w, h = s->h;
    t->scale = 1;
    t->lev[0] = malloc((size_t)w * h * 4);
    int cut = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t a = s->mem + (uint32_t)(y * s->pitch + x * s->bpp / 8), v = s->bpp == 16 ? rd16(a) : rd32(a);
            uint32_t al = widen_bits(v, s->ma);
            cut |= al < 255;
            t->lev[0][y * w + x] = widen_bits(v, s->mr) | widen_bits(v, s->mg) << 8 | widen_bits(v, s->mb) << 16 | al << 24;
        }
    t->w[0] = w; t->h[0] = h; t->nlev = 1;
    if (cut) {
        /* fully clear texels take their neighbours' colour: the smooth filter would mix their (black) one into the edge */
        uint32_t *p = t->lev[0];
        for (int pass = 0; pass < 2; pass++) {
            uint32_t *q = malloc((size_t)w * h * 4);
            memcpy(q, p, (size_t)w * h * 4);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    if (p[y * w + x] >> 24 || (pass && p[y * w + x] & 0xffffff)) continue;
                    unsigned r = 0, g = 0, b = 0, n = 0;
                    for (int dy = -1; dy <= 1; dy++)
                        for (int dx = -1; dx <= 1; dx++) {
                            int xx = x + dx, yy = y + dy;
                            if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                            uint32_t v = p[yy * w + xx];
                            if (!(v >> 24) && !(pass && v & 0xffffff)) continue;
                            r += v & 255; g += v >> 8 & 255; b += v >> 16 & 255; n++;
                        }
                    if (n) q[y * w + x] = r / n | g / n << 8 | b / n << 16;
                }
            memcpy(p, q, (size_t)w * h * 4);
            free(q);
        }
    }
    while (t->nlev < 9 && (w > 1 || h > 1)) {
        int k = t->nlev, nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
        const uint32_t *p = t->lev[k - 1];
        uint32_t *q = t->lev[k] = malloc((size_t)nw * nh * 4);
        for (int y = 0; y < nh; y++)
            for (int x = 0; x < nw; x++) {
                int xa = w > 1 ? 2 * x : 0, xb = w > 1 ? xa + 1 : 0, ya = h > 1 ? 2 * y : 0, yb = h > 1 ? ya + 1 : 0;
                uint32_t v[4] = { p[ya * w + xa], p[ya * w + xb], p[yb * w + xa], p[yb * w + xb] }, o = 0;
                for (int sh = 0; sh < 32; sh += 8) o |= (((v[0] >> sh & 255) + (v[1] >> sh & 255) + (v[2] >> sh & 255) + (v[3] >> sh & 255) + 2) / 4) << sh;
                q[y * nw + x] = o;
            }
        t->w[k] = w = nw; t->h[k] = h = nh;
        t->nlev++;
    }
    glide_stats.tex_decodes++;
    return t;
}

static GTex *tex_of(Surf *s) {
    if (s->dirty || !s->tex) {
        if (s->tex) lo_retire(s->tex);
        s->tex = make_tex(s);
        s->dirty = 0;
    }
    return s->tex;
}

/* ---- IDirectDraw7 */
static void DD_CreateSurface(X86 *c) {
    uint32_t d = ARG(1), caps = rd32(d + 104), flags = rd32(d + 4);
    int w = flags & DDSD_WIDTH ? (int)rd32(d + 12) : game_w, h = flags & DDSD_HEIGHT ? (int)rd32(d + 8) : game_h;
    Surf *s;
    if (caps & CAPS_PRIMARY) {
        s = primary = new_surf(game_w, game_h, 16, caps);
        if (flags & DDSD_BACKBUFFERCOUNT) {
            backbuf = new_surf(game_w, game_h, 16, (caps & ~CAPS_PRIMARY) | CAPS_BACK);
            s->back = backbuf->obj;
        }
    } else {
        int bpp = flags & DDSD_PIXELFORMAT ? (int)rd32(d + 84) : 16;
        if (!bpp) bpp = 16;
        s = new_surf(w, h, bpp, caps);
        if (flags & DDSD_PIXELFORMAT) {
            s->mr = rd32(d + 88); s->mg = rd32(d + 92); s->mb = rd32(d + 96);
            s->ma = rd32(d + 76) & 1 ? rd32(d + 100) : 0;
        }
        if (!(caps & (CAPS_TEXTURE | CAPS_Z)) && !backbuf) backbuf = s;     /* a windowed game's own back buffer */
    }
    VTRACE("CreateSurface %dx%d %d bits caps %x masks %x %x %x %x -> %08x\n", s->w, s->h, s->bpp, caps, s->mr, s->mg, s->mb, s->ma, s->obj);
    wr32(ARG(2), s->obj);
    RET(c, 4, D3D_OK);
}

static void DD_QueryInterface(X86 *c) {
    if (rd32(ARG(1)) == 0xf5049e77u) { wr32(ARG(2), com_new(vt_d3d, 0, NULL)); RET(c, 3, D3D_OK); return; }     /* IDirect3D7 */
    if (rd32(ARG(1)) == 0x15e65ec0u) { wr32(ARG(2), ARG(0)); RET(c, 3, D3D_OK); return; }
    wr32(ARG(2), 0);
    RET(c, 3, E_NOINTERFACE);
}

static void DD_EnumDisplayModes(X86 *c) {
    static const short modes[][2] = {{640, 480}, {800, 600}, {1024, 768}};
    uint32_t ctx = ARG(3), cb = ARG(4), d = x86_alloc(124, 16);
    Surf s = { .bpp = 16, .mr = 0xf800, .mg = 0x7e0, .mb = 0x1f };
    for (unsigned k = 0; k < sizeof modes / sizeof modes[0]; k++) {
        s.w = modes[k][0]; s.h = modes[k][1]; s.pitch = s.w * 2;
        wr32(d, 124);
        put_desc(d, &s, 0);
        uint32_t a[2] = { d, ctx };
        if (!x86_callback(c, cb, 2, a)) break;
    }
    x86_free(d);
    RET(c, 5, D3D_OK);
}

static void DD_GetCaps(X86 *c) {
    for (int k = 1; k < 3; k++) {
        uint32_t p = ARG(k);
        if (!p) continue;
        uint32_t n = rd32(p);
        if (n < 64 || n > 380) n = 380;
        memset(M + p, 0, n);
        wr32(p, n);
        wr32(p + 4, 0x04000000u | 0x40 | 1 | 0x80000000u);      /* colour fill, Blt, 3D, clipping */
        wr32(p + 60, 64u << 20); wr32(p + 64, 64u << 20);       /* video memory */
    }
    RET(c, 3, D3D_OK);
}

static void DD_SetDisplayMode(X86 *c) {
    x86_log("[video] the game's mode: %u x %u, %u bits\n", ARG(1), ARG(2), ARG(3));
    set_mode((int)ARG(1), (int)ARG(2));
    RET(c, 6, D3D_OK);
}
static void DD_GetAvailableVidMem(X86 *c) {
    if (ARG(2)) wr32(ARG(2), 64u << 20);
    if (ARG(3)) wr32(ARG(3), 60u << 20);
    RET(c, 4, D3D_OK);
}
static void DD_GetDeviceIdentifier(X86 *c) {        /* DDDEVICEIDENTIFIER2 */
    uint32_t p = ARG(1);
    memset(M + p, 0, 1068);
    snprintf((char *)M + p, 512, "display.drv");
    snprintf((char *)M + p + 512, 512, "3D graphics");
    wr32(p + 1024, 1); wr32(p + 1028, 0x00040000);          /* driver version, vendor, device */
    wr32(p + 1032, 0x1234); wr32(p + 1036, 1);
    /* the adapter's GUID: the game takes its last word (a wrong offset of its own) for "has Direct3D", so it is not 0 */
    for (uint32_t k = 0; k < 4; k++) wr32(p + 1048 + 4 * k, 0x3d3d0001u + k);
    RET(c, 3, D3D_OK);
}

/* ---- IDirect3D7 */
static const uint32_t hal_guid[4] = {0x84e63de0u, 0x11cf46aau, 0x00006f81u, 0x6e1520c0u};

static void device_desc(uint32_t p) {               /* D3DDEVICEDESC7 */
    memset(M + p, 0, 236);
    wr32(p, 0x10 | 0x40 | 0x100 | 0x200 | 0x400 | 0x800 | 0x4000 | 0x80000);      /* ... drawing in hardware */
    for (int k = 0; k < 2; k++) {                   /* D3DPRIMCAPS for lines and triangles */
        uint32_t q = p + 4 + 56u * (uint32_t)k;
        wr32(q, 56);
        for (uint32_t f = 4; f < 48; f += 4) wr32(q + f, 0xffffffffu);
        wr32(q + 32, 0x1 | 0x4 | 0x100);            /* textures: perspective, alpha, transparency; any aspect, powers of 2 */
    }
    wr32(p + 116, 0x400); wr32(p + 120, 0x400);     /* 16-bit picture and depth */
    wr32(p + 124, 1); wr32(p + 128, 1); wr32(p + 132, 1024); wr32(p + 136, 1024);
    wr32(p + 140, 256); wr32(p + 144, 1024); wr32(p + 148, 1);
    wr32(p + 176, 1);
    wr32(p + 180, 0x3ffff);
    wr16(p + 184, 1); wr16(p + 186, 1);
    memcpy(M + p + 196, hal_guid, 16);
}

static void D3D_EnumDevices(X86 *c) {
    uint32_t cb = ARG(1), ctx = ARG(2), m = x86_alloc(512, 16);
    snprintf((char *)M + m, 100, "Direct3D HAL");
    snprintf((char *)M + m + 100, 100, "Direct3D HAL");
    device_desc(m + 200);
    uint32_t a[4] = { m, m + 100, m + 200, ctx };
    x86_callback(c, cb, 4, a);
    x86_free(m);
    RET(c, 3, D3D_OK);
}

/* D3DX's pixel formats: 16 bits, without and with alpha */
static void put_pf(uint32_t p, uint32_t flags, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    memset(M + p, 0, 32);
    wr32(p, 32); wr32(p + 4, flags); wr32(p + 12, 16);
    wr32(p + 16, r); wr32(p + 20, g); wr32(p + 24, b); wr32(p + 28, a);
}
static void D3D_EnumZ(X86 *c) {
    uint32_t p = x86_alloc(32, 16);
    put_pf(p, 0x400, 0, 0xffff, 0, 0);              /* a 16-bit z buffer (the kit's is a float) */
    uint32_t a[2] = { p, ARG(3) };
    x86_callback(c, ARG(2), 2, a);
    x86_free(p);
    RET(c, 4, D3D_OK);
}
static void Dev_EnumTextureFormats(X86 *c) {
    static const uint32_t f[3][5] = {{0x40, 0xf800, 0x7e0, 0x1f, 0}, {0x41, 0x7c00, 0x3e0, 0x1f, 0x8000}, {0x41, 0xf00, 0xf0, 0xf, 0xf000}};
    uint32_t p = x86_alloc(32, 16);
    for (int k = 0; k < 3; k++) {
        put_pf(p, f[k][0], f[k][1], f[k][2], f[k][3], f[k][4]);
        uint32_t a[2] = { p, ARG(2) };
        if (!x86_callback(c, ARG(1), 2, a)) break;
    }
    x86_free(p);
    RET(c, 3, D3D_OK);
}
static void D3D_CreateDevice(X86 *c) { wr32(ARG(3), com_new(vt_dev, 0, NULL)); RET(c, 4, D3D_OK); }

/* ---- IDirect3DDevice7 */
static Surf *stage_tex;
static uint32_t rs[256], tss[40];

static uint8_t blend_of(uint32_t v) {
    static const uint8_t m[] = {4, 0, 4, 2, 6, 1, 5, 3, 7, 2, 6, 15};
    return v < sizeof m ? m[v] : 4;
}

static void apply_state(void) {
    GState n = cur;
    n.tex = stage_tex ? tex_of(stage_tex) : NULL;
    /* colour and alpha: 2 the texture, 3 the vertex colour, 4 both multiplied */
    uint32_t co = n.tex ? tss[1] : 3, ao = n.tex ? tss[4] : 3;
    n.cc_fn = co == 3 ? 1 : 3; n.cc_fac = co == 2 ? 8 : 1; n.cc_loc = 0; n.cc_oth = co == 3 ? 0 : 1;
    n.ac_fn = ao == 3 ? 1 : 3; n.ac_fac = ao == 2 ? 8 : 1; n.ac_loc = 0; n.ac_oth = ao == 3 ? 0 : 1;
    n.clamp_s = n.clamp_t = tss[12] == 3;
    n.depth_mode = rs[7] ? 1 : 0;
    n.depth_fn = (uint8_t)(rs[23] ? rs[23] - 1 : 3);
    n.depth_mask = rs[14] != 0;
    n.at_fn = rs[15] && rs[25] ? (uint8_t)(rs[25] - 1) : 7;
    n.at_ref = (uint8_t)rs[24];
    n.bl_s = rs[27] ? blend_of(rs[19]) : 4;
    n.bl_d = rs[27] ? blend_of(rs[20]) : 0;
    n.bl_as = 4; n.bl_ad = 0;
    n.cull = 0;
    if (memcmp(&n, &cur, sizeof n)) { cur = n; dirty = 1; }
}

static void Dev_GetCaps(X86 *c) { device_desc(ARG(1)); RET(c, 2, D3D_OK); }

static void Dev_Clear(X86 *c) {             /* this, count, rects, flags, colour, z, stencil; the game's one rect is the screen */
    uint32_t f = ARG(3), v = ARG(4), zb = ARG(5);
    float z;
    memcpy(&z, &zb, 4);
    if (ARG(1) && (rd32(ARG(2)) || rd32(ARG(2) + 4) || (int)rd32(ARG(2) + 8) < game_w || (int)rd32(ARG(2) + 12) < game_h)) {
        static int told;
        if (!told++) x86_log("[video] Clear of part of the picture: %d,%d %d,%d\n", rd32(ARG(2)), rd32(ARG(2) + 4), rd32(ARG(2) + 8), rd32(ARG(2) + 12));
    }
    VTRACE("Clear flags %x colour %08x z %g\n", f, v, z);
    if (!(f & 1)) begin_picture();
    add_clear(f & 1, (f & 2) != 0, (v >> 16 & 255) | (v & 0xff00) | (v & 255) << 16 | 0xff000000u, z * 65535.0f, 1);
    RET(c, 7, D3D_OK);
}

static void Dev_SetViewport(X86 *c) {
    uint32_t v = ARG(1);
    VTRACE("SetViewport %u,%u %ux%u\n", rd32(v), rd32(v + 4), rd32(v + 8), rd32(v + 12));
    RET(c, 2, D3D_OK);
}
static void Dev_SetRenderState(X86 *c) {
    uint32_t s = ARG(1);
    if (s < 256) {
        if (vtrace && rs[s] != ARG(2)) VTRACE("render state %u = %u\n", s, ARG(2));
        rs[s] = ARG(2);
    }
    RET(c, 3, D3D_OK);
}
static void Dev_SetTexture(X86 *c) { if (!ARG(1)) stage_tex = S(ARG(2)); RET(c, 3, D3D_OK); }
static void Dev_SetTSS(X86 *c) {
    uint32_t s = ARG(2);
    if (!ARG(1) && s < 40) {
        if (vtrace && tss[s] != ARG(3)) VTRACE("texture state %u = %u\n", s, ARG(3));
        tss[s] = ARG(3);
    }
    RET(c, 4, D3D_OK);
}

static void tl_vertex(uint32_t p, GVtx *v) {        /* D3DTLVERTEX: x y z rhw colour specular u v */
    float f[4];
    memcpy(f, M + p, 16);
    uint32_t col = rd32(p + 16);
    v->x = f[0] + 0.5f; v->y = f[1] + 0.5f;         /* Direct3D 7's pixel centres are at whole numbers */
    v->ooz = f[2] * 65535.0f;
    v->oow = f[3] > 0 ? f[3] : 1.0f;
    v->a = (float)(col >> 24); v->r = (float)(col >> 16 & 255); v->g = (float)(col >> 8 & 255); v->b = (float)(col & 255);
    v->sow = v->tow = 0;
    if (cur.tex) {
        v->sow = rdf(p + 24) * (float)cur.tex->w[0] * v->oow;
        v->tow = rdf(p + 28) * (float)cur.tex->h[0] * v->oow;
    }
}

static void tl_triangle(const GVtx v[3]) {
    GVtx s[3];
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int k = 0; k < 3; k++) {
        if (!isfinite(v[k].x) || !isfinite(v[k].y)) return;
        x0 = fminf(x0, v[k].x); x1 = fmaxf(x1, v[k].x); y0 = fminf(y0, v[k].y); y1 = fmaxf(y1, v[k].y);
        s[k] = v[k];
        s[k].x = v[k].x * tgt.sx + tgt.ox;
        s[k].y = v[k].y * tgt.sy;
    }
    if (x1 <= 0 || y1 <= 0 || x0 >= game_w || y0 >= game_h) return;
    unsigned n = list.nops;
    add_tri(&s[0], &s[1], &s[2]);
    if (list.nops == n) return;
    GOp *l = lo_op(&list.ops[n]);
    for (int k = 0; k < 3; k++) l->v[k] = v[k];
    l->bb[0] = x0 > 0 ? (int)x0 : 0; l->bb[1] = y0 > 0 ? (int)y0 : 0;
    l->bb[2] = x1 + 2 < game_w ? (int)x1 + 2 : game_w; l->bb[3] = y1 + 2 < game_h ? (int)y1 + 2 : game_h;
}

static void Dev_DrawPrimitive(X86 *c) {             /* this, type, vertex format, vertices, count, flags */
    uint32_t type = ARG(1), fvf = ARG(2), p = ARG(3), n = ARG(4);
    if (fvf != 0x1c4) x86_fatal("DrawPrimitive: vertex format %x", fvf);
    begin_picture();
    apply_state();
    GVtx v[3];
    if (vtrace > 1) {
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
        for (uint32_t k = 0; k < n; k++) {
            float x = rdf(p + 32 * k), y = rdf(p + 32 * k + 4), z = rdf(p + 32 * k + 8);
            x0 = fminf(x0, x); x1 = fmaxf(x1, x); y0 = fminf(y0, y); y1 = fmaxf(y1, y); z0 = fminf(z0, z); z1 = fmaxf(z1, z);
        }
        VTRACE("draw %u: %.0f,%.0f to %.0f,%.0f z %g to %g colour %08x texture %08x %dx%d; blend %u, test %u, z write %u, colour %u, alpha %u\n",
            n, x0, y0, x1, y1, z0, z1, rd32(p + 16), stage_tex ? stage_tex->obj : 0, stage_tex ? stage_tex->w : 0, stage_tex ? stage_tex->h : 0,
            rs[27], rs[24], rs[14], tss[1], tss[4]);
    }
    if (type == 4) for (uint32_t k = 0; k + 2 < n; k += 3) {
        for (uint32_t j = 0; j < 3; j++) tl_vertex(p + 32 * (k + j), &v[j]);
        tl_triangle(v);
    } else if (type == 5 || type == 6) for (uint32_t k = 2; k < n; k++) {
        tl_vertex(p + 32 * (type == 6 ? 0 : k - 2), &v[0]);
        tl_vertex(p + 32 * (k - 1), &v[1]);
        tl_vertex(p + 32 * k, &v[2]);
        tl_triangle(v);
    } else x86_fatal("DrawPrimitive: type %u", type);
    RET(c, 6, D3D_OK);
}

/* ---- ddraw.dll */
static void DirectDrawCreateEx(X86 *c) { wr32(ARG(1), com_new(vt_dd, 0, NULL)); RET(c, 4, D3D_OK); }

static void DirectDrawEnumerateExA(X86 *c) {        /* callback(guid, description, name, context, monitor) */
    uint32_t m = x86_alloc(256, 16);
    snprintf((char *)M + m, 128, "Primary Display Driver");
    snprintf((char *)M + m + 128, 128, "display");
    uint32_t a[5] = { 0, m, m + 128, ARG(1), 0 };
    x86_callback(c, ARG(0), 5, a);
    x86_free(m);
    RET(c, 3, D3D_OK);
}

#define N(a) (int)(sizeof a / sizeof a[0])
static uint32_t table(const char *iface, const char *const *names, int n, const ComMethod *have, int nhave) {
    ComMethod *m = calloc((size_t)n, sizeof *m);
    for (int k = 0; k < n; k++) {
        char b[96];
        snprintf(b, sizeof b, "%s::%s", iface, names[k]);
        m[k].name = strdup(b);
        m[k].fn = unimpl;
        for (int j = 0; j < nhave; j++) if (!strcmp(have[j].name, names[k])) m[k].fn = have[j].fn;
    }
    return com_vtable(m, n);
}

void video_init(void) {
    vtrace = getenv("NFSPC_D3D_TRACE") ? atoi(getenv("NFSPC_D3D_TRACE")) : 0;
    tss[1] = 4; tss[4] = 2; tss[12] = 1;                /* the defaults of stage 0, and of the render states */
    rs[7] = 1; rs[14] = 1; rs[19] = 2; rs[20] = 1; rs[23] = 4; rs[25] = 8;
    static const char *const dd[] = {"QueryInterface", "AddRef", "Release", "Compact", "CreateClipper", "CreatePalette", "CreateSurface",
        "DuplicateSurface", "EnumDisplayModes", "EnumSurfaces", "FlipToGDISurface", "GetCaps", "GetDisplayMode", "GetFourCCCodes",
        "GetGDISurface", "GetMonitorFrequency", "GetScanLine", "GetVerticalBlankStatus", "Initialize", "RestoreDisplayMode",
        "SetCooperativeLevel", "SetDisplayMode", "WaitForVerticalBlank", "GetAvailableVidMem", "GetSurfaceFromDC", "RestoreAllSurfaces",
        "TestCooperativeLevel", "GetDeviceIdentifier", "StartModeTest", "EvaluateMode"};
    static const ComMethod ddm[] = {{"QueryInterface", DD_QueryInterface}, {"AddRef", com_AddRef}, {"Release", com_Release},
        {"CreateSurface", DD_CreateSurface}, {"EnumDisplayModes", DD_EnumDisplayModes}, {"GetCaps", DD_GetCaps},
        {"RestoreDisplayMode", ok1}, {"SetCooperativeLevel", ok3}, {"SetDisplayMode", DD_SetDisplayMode}, {"WaitForVerticalBlank", ok3},
        {"GetAvailableVidMem", DD_GetAvailableVidMem}, {"RestoreAllSurfaces", ok1}, {"TestCooperativeLevel", ok1},
        {"FlipToGDISurface", ok1}, {"GetDeviceIdentifier", DD_GetDeviceIdentifier}};
    vt_dd = table("IDirectDraw7", dd, N(dd), ddm, N(ddm));
    static const char *const sf[] = {"QueryInterface", "AddRef", "Release", "AddAttachedSurface", "AddOverlayDirtyRect", "Blt", "BltBatch",
        "BltFast", "DeleteAttachedSurface", "EnumAttachedSurfaces", "EnumOverlayZOrders", "Flip", "GetAttachedSurface", "GetBltStatus",
        "GetCaps", "GetClipper", "GetColorKey", "GetDC", "GetFlipStatus", "GetOverlayPosition", "GetPalette", "GetPixelFormat",
        "GetSurfaceDesc", "Initialize", "IsLost", "Lock", "ReleaseDC", "Restore", "SetClipper", "SetColorKey", "SetOverlayPosition",
        "SetPalette", "Unlock", "UpdateOverlay", "UpdateOverlayDisplay", "UpdateOverlayZOrder", "GetDDInterface", "PageLock", "PageUnlock",
        "SetSurfaceDesc", "SetPrivateData", "GetPrivateData", "FreePrivateData", "GetUniquenessValue", "ChangeUniquenessValue",
        "SetPriority", "GetPriority", "SetLOD", "GetLOD"};
    static const ComMethod sfm[] = {{"AddRef", com_AddRef}, {"Release", Surf_Release}, {"AddAttachedSurface", ok2}, {"Blt", Surf_Blt},
        {"Flip", Surf_Flip}, {"GetAttachedSurface", Surf_GetAttached}, {"GetFlipStatus", ok2}, {"GetPixelFormat", Surf_GetPF},
        {"GetSurfaceDesc", Surf_GetDesc}, {"IsLost", ok1}, {"Lock", Surf_Lock}, {"Restore", ok1}, {"Unlock", Surf_Unlock},
        {"SetColorKey", ok3}};
    vt_surf = table("IDirectDrawSurface7", sf, N(sf), sfm, N(sfm));
    static const char *const d3[] = {"QueryInterface", "AddRef", "Release", "EnumDevices", "CreateDevice", "CreateVertexBuffer",
        "EnumZBufferFormats", "EvictManagedTextures"};
    static const ComMethod d3m[] = {{"AddRef", com_AddRef}, {"Release", com_Release}, {"EnumDevices", D3D_EnumDevices},
        {"CreateDevice", D3D_CreateDevice}, {"EnumZBufferFormats", D3D_EnumZ}, {"EvictManagedTextures", ok1}};
    vt_d3d = table("IDirect3D7", d3, N(d3), d3m, N(d3m));
    static const char *const dv[] = {"QueryInterface", "AddRef", "Release", "GetCaps", "EnumTextureFormats", "BeginScene", "EndScene",
        "GetDirect3D", "SetRenderTarget", "GetRenderTarget", "Clear", "SetTransform", "GetTransform", "SetViewport", "MultiplyTransform",
        "GetViewport", "SetMaterial", "GetMaterial", "SetLight", "GetLight", "SetRenderState", "GetRenderState", "BeginStateBlock",
        "EndStateBlock", "PreLoad", "DrawPrimitive", "DrawIndexedPrimitive", "SetClipStatus", "GetClipStatus", "DrawPrimitiveStrided",
        "DrawIndexedPrimitiveStrided", "DrawPrimitiveVB", "DrawIndexedPrimitiveVB", "ComputeSphereVisibility", "GetTexture", "SetTexture",
        "GetTextureStageState", "SetTextureStageState", "ValidateDevice", "ApplyStateBlock", "CaptureStateBlock", "DeleteStateBlock",
        "CreateStateBlock", "Load", "LightEnable", "GetLightEnable", "SetClipPlane", "GetClipPlane", "GetInfo"};
    static const ComMethod dvm[] = {{"AddRef", com_AddRef}, {"Release", com_Release}, {"GetCaps", Dev_GetCaps},
        {"EnumTextureFormats", Dev_EnumTextureFormats}, {"BeginScene", ok1}, {"EndScene", ok1}, {"Clear", Dev_Clear},
        {"SetViewport", Dev_SetViewport}, {"SetRenderState", Dev_SetRenderState}, {"DrawPrimitive", Dev_DrawPrimitive},
        {"SetTexture", Dev_SetTexture}, {"SetTextureStageState", Dev_SetTSS}};
    vt_dev = table("IDirect3DDevice7", dv, N(dv), dvm, N(dvm));
    static const Win32Export exp[] = {{"ddraw.dll!DirectDrawCreateEx", DirectDrawCreateEx},
        {"ddraw.dll!DirectDrawEnumerateExA", DirectDrawEnumerateExA}, {0, 0}};
    win32_register(exp);
}
