/*
 * singe.c : moteur Singe pour Game & Watch.
 * Ecrit pour ce projet d'apres le comportement documente de Singe/Hypseus
 * (aucun code de Hypseus n'est repris). Lua 5.1.5 (licence MIT).
 *
 * Ecran 320x240 RGB565. Les scripts dessinent dans un "overlay" logique
 * (360x240 en mode Minimal) converti a l'echelle de l'ecran.
 */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "gw_singe.h"
void wdog_busy(void);      /* wdog_refresh + silence si le calcul dure (main.c) */
void wdog_refresh(void);   /* chien de garde WWDG (~0,2 s) : a rafraichir pendant les longs calculs */
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "lobject.h"
#include "lstate.h"
#include "lundump.h"

double pow(double, double);

/* ---- stb_truetype ---- */
static void *gw_malloc_gc(size_t n);   /* gw_malloc + collecte Lua si l'arene est pleine */
#define STBTT_malloc(x, u)  ((void)(u), gw_malloc_gc(x))
#define STBTT_free(x, u)    ((void)(u), gw_free(x))
#define STBTT_ifloor(x)     ((int)gwm_floor(x))
#define STBTT_iceil(x)      ((int)gwm_ceil(x))
#define STBTT_sqrt(x)       gwm_sqrt(x)
#define STBTT_pow(x, y)     pow(x, y)
#define STBTT_fmod(x, y)    gwm_fmod(x, y)
#define STBTT_cos(x)        gwm_cos(x)
#define STBTT_acos(x)       gwm_acos(x)
#define STBTT_fabs(x)       gwm_fabs(x)
#define STBTT_assert(x)     ((void)0)
#define STBTT_strlen(x)     strlen(x)
#define STBTT_memcpy        memcpy
#define STBTT_memset        memset
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#define SCR_W 320
#define SCR_H 240

/* ========================================================================= */
/* Etat                                                                      */
/* ========================================================================= */
void gw_lua_open_libs(lua_State *L);

static lua_State *L = NULL;
static bool running = false, quit_req = false;
static char err_msg[160];
volatile char singe_last_file[64] __attribute__((used));   /* sonde : dernier dofile */
static uint32_t ticks = 0;
static uint32_t choose_tick;

static float disc_pos = 0, disc_fps = 29.97f;
static bool  disc_play = false, disc_seeked = false;
static bool  aud_l = true, aud_r = true;

/* Taille de l'overlay comme Hypseus : 320x240 pendant le chargement du script ; a chaque image
   (repaint) la taille demandee par setOverlaySize/setOverlayResolution, sinon la moitie de la video
   (360x240). Les scripts qui lisent overlayGetWidth() au chargement (resX des jeux ALG) recoivent
   donc 320 alors que l'overlay fait 360 : leurs zones de tir sont calees sur la video comme cela.
   Avant : resX = 360 -> zones de Gallagher decalees de x1,125 (bouteilles touchees a cote). */
static int   ovl_w = 320, ovl_h = 240;
static int   want_w = 360, want_h = 240;
static float sx = SCR_W / 320.0f, sy = 1.0f;
static uint16_t *g_fb = NULL;           /* NULL = pas de dessin cette image */

static uint8_t fg_r = 255, fg_g = 255, fg_b = 255, fg_a = 255;

/* os.clock : part de 2 s (sur PC le moteur a deja tourne au chargement du script ;
   Platoon fait math.random(os.clock()), qui exige >= 1) */
double gw_singe_clock(void) { return 2.0 + ticks / 24.0; }

static void set_overlay(int w, int h)
{
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    ovl_w = w; ovl_h = h;
    sx = (float)SCR_W / w; sy = (float)SCR_H / h;
}

static void fail(const char *fmt, const char *a)
{
    snprintf(err_msg, sizeof(err_msg), fmt, a ? a : "");
    printf("singe: %s\n", err_msg);
    running = false;
}

/* Memoire : Lua 5.1 ne collecte pas de lui-meme quand l'arene est pleine. Les chargements
   faits depuis l'API (images, polices, glyphes) refont une collecte complete puis reessaient. */
extern bool (*singe_lowmem_hook)(void);
static bool spr_text_drop_idle(void);
static void *gw_malloc_gc(size_t n)
{
    void *p = gw_malloc(n);
    if (!p && L) { wdog_busy(); lua_gc(L, LUA_GCCOLLECT, 0); wdog_busy(); p = gw_malloc(n); }
    while (!p && singe_lowmem_hook && singe_lowmem_hook()) p = gw_malloc(n);   /* index video dense rendu */
    if (!p && spr_text_drop_idle()) p = gw_malloc(n);                           /* pixels des textes non dessines a ce tour */
    if (!p) { extern volatile int32_t singe_dbg[8]; singe_dbg[2] = 0x7000000 | (int32_t)n; }
    return p;
}
static uint8_t *gwlp_load_gc(int e, uint32_t *sz)
{
    uint8_t *p = gwlp_load(e, sz);
    if (!p && L) { wdog_busy(); lua_gc(L, LUA_GCCOLLECT, 0); wdog_busy(); p = gwlp_load(e, sz); }
    while (!p && singe_lowmem_hook && singe_lowmem_hook()) p = gwlp_load(e, sz);   /* index video dense rendu */
    if (!p && spr_text_drop_idle()) p = gwlp_load(e, sz);                           /* pixels des textes inactifs */
    if (!p) { extern volatile int32_t singe_dbg[8]; singe_dbg[2] = 0x5000000 | (e & 0xFFFF); }   /* image non chargee */
    return p;
}

/* ========================================================================= */
/* Dessin RGB565                                                             */
/* ========================================================================= */
static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) { return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3); }
static inline uint16_t blend(uint16_t d, uint16_t s, unsigned a)
{
    if (a >= 255) return s;
    unsigned ia = 256 - a; a++;
    unsigned r = (((s >> 11) * a) + ((d >> 11) * ia)) >> 8;
    unsigned g = ((((s >> 5) & 63) * a) + (((d >> 5) & 63) * ia)) >> 8;
    unsigned b = (((s & 31) * a) + ((d & 31) * ia)) >> 8;
    return (uint16_t)((r << 11) | (g << 5) | b);
}
static inline int iround(float v) { return (int)(v >= 0 ? v + 0.5f : v - 0.5f); }

/* ========================================================================= */
/* Sprites                                                                   */
/* ========================================================================= */
enum { SPR_PAL = 0, SPR_MONO = 1 };
typedef struct {
    uint32_t key;
    uint16_t w, h, sw, sh;            /* taille logique / taille stockee (ecran) */
    uint8_t  kind, used;
    uint16_t refs, color;
    uint16_t frames;                   /* spriteLoadFrames : planche horizontale de N images */
    int16_t  rot;                      /* spriteRotate (degres) */
    float    scale;                    /* spriteScale (1 = taille normale) */
    int16_t  owner;                    /* >= 0 : copie d'un autre sprite (pixels partages) */
    uint8_t *pix;                      /* index (PAL) ou alpha (MONO) */
    uint16_t *pal;                     /* PAL : couleurs */
    uint8_t *pal_a;                    /* PAL : alpha */
    void    *block;                    /* bloc a liberer */
    char    *txt;                      /* fontToSprite : texte (cache, re-rendu si pixels liberes) */
    int16_t  font;                     /* fontToSprite : police */
    uint32_t last;                     /* derniere image ou il a ete dessine */
    int32_t  ent;                      /* PAL : entree du paquet (pixels charges au 1er dessin) */
} spr_t;
#define MAX_SPR 384
static spr_t sprites[MAX_SPR];

static int spr_alloc(void)
{
    for (int i = 0; i < MAX_SPR; i++) if (!sprites[i].used) { memset(&sprites[i], 0, sizeof(spr_t)); sprites[i].used = 1; sprites[i].scale = 1; sprites[i].frames = 1; sprites[i].owner = -1; sprites[i].ent = -1; return i; }
    return -1;
}
static void spr_release(int i)
{
    spr_t *s = &sprites[i];
    if (!s->used) return;
    if (s->owner >= 0) { int o = s->owner; memset(s, 0, sizeof(*s)); spr_release(o); return; }
    if (s->refs > 1) { s->refs--; return; }
    gw_free(s->block); gw_free(s->pal); gw_free(s->pal_a); gw_free(s->txt);
    if (s->kind == SPR_MONO && s->pix != s->block) gw_free(s->pix);
    memset(s, 0, sizeof(*s));
}
static bool spr_ok(int i) { return i >= 0 && i < MAX_SPR && sprites[i].used; }

static inline void spr_put(const spr_t *s, uint16_t *d, uint8_t v)
{
    if (s->kind == SPR_PAL) {
        if (!v) return;
        unsigned a = s->pal_a[v];
        if (a) *d = blend(*d, s->pal[v], a);
    } else if (v) {
        *d = blend(*d, s->color, v);
    }
}

/* dessine les colonnes [x0, x0+cw) de l'image stockee dans le rectangle ecran (dx,dy,dw,dh) */
static void spr_draw_part(const spr_t *s, int x0, int cw, int dx, int dy, int dw, int dh)
{
    if (!g_fb || dw <= 0 || dh <= 0 || cw <= 0 || !s->sh || !s->pix) return;
    for (int y = 0; y < dh; y++) {
        int Y = dy + y;
        if (Y < 0 || Y >= SCR_H) continue;
        int syy = dh == s->sh ? y : y * s->sh / dh;
        const uint8_t *row = s->pix + syy * s->sw + x0;
        uint16_t *dst = g_fb + Y * SCR_W;
        for (int x = 0; x < dw; x++) {
            int X = dx + x;
            if (X < 0 || X >= SCR_W) continue;
            spr_put(s, &dst[X], row[dw == cw ? x : x * cw / dw]);
        }
    }
}
/* sinus d'un angle en degres (approximation de Bhaskara, erreur < 0,2 %) : pas de libm dans le core */
static float dsin(int d)
{
    d %= 360; if (d < 0) d += 360;
    float sg = 1;
    if (d >= 180) { d -= 180; sg = -1; }
    float p = (float)(d * (180 - d));
    return sg * 4 * p / (40500 - p);
}

/* version tournee (spriteRotate) : rotation autour du centre du rectangle, plus proche voisin */
static void spr_draw_rot(const spr_t *s, int x0, int cw, int dx, int dy, int dw, int dh, int deg)
{
    if (!g_fb || dw <= 0 || dh <= 0 || cw <= 0 || !s->sh || !s->pix) return;
    float c = dsin(deg + 90), sn = dsin(deg);
    float cx = dx + dw * 0.5f, cy = dy + dh * 0.5f;
    int half = (dw > dh ? dw : dh) * 3 / 4 + 1;            /* >= demi-diagonale */
    for (int Y = (int)cy - half; Y <= (int)cy + half; Y++) {
        if (Y < 0 || Y >= SCR_H) continue;
        uint16_t *dst = g_fb + Y * SCR_W;
        for (int X = (int)cx - half; X <= (int)cx + half; X++) {
            if (X < 0 || X >= SCR_W) continue;
            float px = X + 0.5f - cx, py = Y + 0.5f - cy;
            float u = c * px + sn * py + dw * 0.5f, v = -sn * px + c * py + dh * 0.5f;   /* repere de l'image */
            if (!(u >= 0 && v >= 0)) continue;
            int iu = (int)u, iv = (int)v;                        /* bornes testees sur les entiers */
            if (iu < 0 || iv < 0 || iu >= dw || iv >= dh) continue;
            int sxx = iu * cw / dw, syy = iv * s->sh / dh;
            if (sxx >= cw || syy >= s->sh) continue;
            spr_put(s, &dst[X], s->pix[syy * s->sw + x0 + sxx]);
        }
    }
}

/* dessin commun spriteDraw / spriteDrawFrame : image k (0..frames-1), echelle et rotation du sprite.
   x, y, w, h en coordonnees de l'overlay ; echelle/rotation appliquees autour du centre. */
static bool spr_text_restore(spr_t *s);
/* images (PAL) : pixels lus dans le paquet au premier dessin, liberes apres ~5 s sans dessin
   (Last Bounty Hunter charge ~130 Ko d'images au demarrage, dont celles du joueur 2) */
#define SPR_IDLE_TICKS 120
static bool spr_pal_fill(spr_t *o)
{
    uint32_t sz;
    uint8_t *blk = gwlp_load_gc(o->ent, &sz);
    if (!blk) return false;
    int nc = blk[0] | (blk[1] << 8);
    uint16_t *pal = gw_malloc_gc(nc * 2);
    uint8_t *pa = pal ? gw_malloc_gc(nc) : NULL;
    if (!pal || !pa) { gw_free(blk); gw_free(pal); return false; }
    for (int i = 0; i < nc; i++) {
        const uint8_t *p = blk + 2 + i * 3;
        pal[i] = (uint16_t)(p[0] | (p[1] << 8)); pa[i] = p[2];
        /* comme Hypseus (cle de couleur 0 sur les images) : le noir est transparent
           (ex. hit.png/miss.png RGB de Marbella Vice et Tierras -> rectangles noirs au tir) */
        if (pal[i] == 0) pa[i] = 0;
    }
    o->block = blk; o->pal = pal; o->pal_a = pa; o->pix = blk + 2 + nc * 3;
    return true;
}
static void spr_pal_drop(spr_t *o)
{
    gw_free(o->block); gw_free(o->pal); gw_free(o->pal_a);
    o->block = NULL; o->pal = NULL; o->pal_a = NULL; o->pix = NULL;
}
/* libere les images non dessinees depuis 'idle' images (0 = toutes sauf celles de cette image) */
static void spr_pal_evict(uint32_t idle)
{
    for (int i = 0; i < MAX_SPR; i++) {
        spr_t *o = &sprites[i];
        if (o->used && o->kind == SPR_PAL && o->owner < 0 && o->ent >= 0 && o->pix && ticks - o->last > idle)
            spr_pal_drop(o);
    }
}
static const spr_t *spr_pal_ready(const spr_t *s)
{
    spr_t *o = s->owner >= 0 ? &sprites[s->owner] : (spr_t *)s;
    o->last = ticks;
    if (o->pix) return o;
    if (o->ent < 0) return NULL;
    if (!spr_pal_fill(o)) { spr_pal_evict(0); if (!spr_pal_fill(o)) return NULL; }
    return o;
}
#define TEXT_BIG(s) ((uint32_t)(s)->sw * (s)->sh > 24 * 1024)
static void text_render(int f, const char *t, float lx, float ly, uint16_t color, uint8_t alpha,
                        uint8_t *mask, int mw, int mh);
static bool font_ok(int f);
static float recenter_x(float x, float w);
static void spr_draw_frame(const spr_t *s, int k, float x, float y, float w, float h)
{
    ((spr_t *)s)->last = ticks;
    if (s->kind == SPR_MONO && s->txt) x = recenter_x(x, w);     /* texte mis en image (fontToSprite) */
    /* grand texte (ex. police 144 sur toute une ligne : 177 Ko) : pas d'image en memoire,
       dessine glyphe par glyphe directement a l'ecran quand il n'est ni agrandi ni tourne */
    if (s->kind == SPR_MONO && !s->pix && s->txt && TEXT_BIG(s) && s->scale == 1.0f && !(s->rot % 360)
        && abs(iround(w * sx) - s->sw) <= 1 && abs(iround(h * sy) - s->sh) <= 1) {
        if (font_ok(s->font)) text_render(s->font, s->txt, x, y, s->color, 255, NULL, 0, 0);
        return;
    }
    if (s->kind == SPR_MONO && !s->pix && s->txt && !spr_text_restore((spr_t *)s)) {
        if (font_ok(s->font) && !(s->rot % 360)) text_render(s->font, s->txt, x, y, s->color, 255, NULL, 0, 0);   /* sans place : direct */
        return;
    }
    spr_t tmp;
    if (s->kind == SPR_PAL) {
        const spr_t *o = spr_pal_ready(s);
        if (!o) return;
        if (o != s) { tmp = *s; tmp.pix = o->pix; tmp.pal = o->pal; tmp.pal_a = o->pal_a; s = &tmp; }
    }
    int n = s->frames ? s->frames : 1;
    if (k < 0) k = 0;
    if (k >= n) k = n - 1;
    int x0 = k * s->sw / n, cw = (k + 1) * s->sw / n - x0;
    if (s->scale != 1.0f) {
        float nw = w * s->scale, nh = h * s->scale;
        x += (w - nw) / 2; y += (h - nh) / 2; w = nw; h = nh;
    }
    int dx = iround(x * sx), dy = iround(y * sy), dw = iround(w * sx), dh = iround(h * sy);
    if (abs(dw - cw) <= 1 && abs(dh - s->sh) <= 1) { dw = cw; dh = s->sh; }
    if (s->rot % 360) spr_draw_rot(s, x0, cw, dx, dy, dw, dh, s->rot);
    else spr_draw_part(s, x0, cw, dx, dy, dw, dh);
}

/* ========================================================================= */
/* Polices (stb_truetype)                                                    */
/* ========================================================================= */
typedef struct { uint32_t key; uint8_t *data; stbtt_fontinfo info; int refs; } ttf_t;
typedef struct { int ttf; float size, scale; float ascent, descent; uint8_t used; } font_t;
typedef struct { uint16_t font, cp; int16_t xoff, yoff; uint16_t w, h; float adv; uint8_t *bm; } glyph_t;
#define MAX_TTF 8
#define MAX_FONT 32
#define MAX_GLYPH 320
static ttf_t   ttfs[MAX_TTF];
static font_t  fonts[MAX_FONT];
static glyph_t glyphs[MAX_GLYPH];
static bool font_ok(int f) { return f >= 0 && f < MAX_FONT && fonts[f].used; }
static int     n_glyph = 0, cur_font = -1;

/* sonde : 0 fontPrint, 1 avec dessin, 2 echec d'allocation (0x7000000|taille), 3 Lua Ko, 4 glyphes octets, 5 arene Ko, 6 image disque */
volatile int32_t singe_dbg[8] __attribute__((used));
static uint32_t glyph_bytes;            /* taille des bitmaps en cache */
#define GLYPH_BUDGET (24 * 1024)
static void glyph_flush(void)
{
    for (int i = 0; i < n_glyph; i++) gw_free(glyphs[i].bm);
    n_glyph = 0; glyph_bytes = 0;
}

static const glyph_t *glyph_get(int f, int cp)
{
    for (int i = 0; i < n_glyph; i++)
        if (glyphs[i].font == f && glyphs[i].cp == cp) return &glyphs[i];
    if (n_glyph >= MAX_GLYPH || glyph_bytes > GLYPH_BUDGET) glyph_flush();   /* les glyphes deja rendus cette image restent valides jusqu'au flush suivant */
    const font_t *ft = &fonts[f];
    stbtt_fontinfo *info = &ttfs[ft->ttf].info;
    glyph_t *g = &glyphs[n_glyph];
    int adv, lsb, x0, y0, x1, y1;
    int gi = stbtt_FindGlyphIndex(info, cp);
    stbtt_GetGlyphHMetrics(info, gi, &adv, &lsb);
    float ssx = ft->scale * sx, ssy = ft->scale * sy;
    stbtt_GetGlyphBitmapBox(info, gi, ssx, ssy, &x0, &y0, &x1, &y1);
    g->font = (uint16_t)f; g->cp = (uint16_t)cp;
    g->adv = (float)iround(adv * ft->scale);        /* logique ; arrondie au pixel (hinting de SDL_ttf) */
    g->xoff = (int16_t)x0; g->yoff = (int16_t)y0;
    g->w = (uint16_t)(x1 > x0 ? x1 - x0 : 0); g->h = (uint16_t)(y1 > y0 ? y1 - y0 : 0);
    g->bm = NULL;
    if (g->w && g->h) {
        g->bm = gw_malloc_gc(g->w * g->h);
        if (g->bm) glyph_bytes += g->w * g->h;
        if (g->bm) { memset(g->bm, 0, g->w * g->h); stbtt_MakeGlyphBitmap(info, g->bm, g->w, g->h, g->w, ssx, ssy, gi); wdog_busy(); }
    }
    n_glyph++;
    return g;
}

static int utf8_next(const char **p)
{
    const unsigned char *s = (const unsigned char *)*p;
    int c = *s++;
    if (c >= 0xC0 && (*s & 0xC0) == 0x80) {
        if (c < 0xE0) { c = ((c & 31) << 6) | (*s++ & 63); }
        else if (c < 0xF0 && (s[1] & 0xC0) == 0x80) { c = ((c & 15) << 12) | ((s[0] & 63) << 6) | (s[1] & 63); s += 2; }
    }
    *p = (const char *)s;
    return c;
}

/* largeur logique : metriques seulement (mesurer un texte en police 144 ne rasterise rien) */
static float text_width(int f, const char *t)
{
    const font_t *ft = &fonts[f];
    stbtt_fontinfo *info = &ttfs[ft->ttf].info;
    float w = 0;
    while (*t) {
        int cp = utf8_next(&t), adv, lsb, i;
        for (i = 0; i < n_glyph; i++)
            if (glyphs[i].font == f && glyphs[i].cp == cp) break;
        if (i < n_glyph) { w += glyphs[i].adv; continue; }
        stbtt_GetGlyphHMetrics(info, stbtt_FindGlyphIndex(info, cp), &adv, &lsb);
        w += (float)iround(adv * ft->scale);
    }
    return w;
}

/* dessine dans fb (ecran) ou dans un masque alpha (mask != NULL) */
static void text_render(int f, const char *t, float lx, float ly, uint16_t color, uint8_t alpha,
                        uint8_t *mask, int mw, int mh)
{
    const font_t *ft = &fonts[f];
    float pen = lx * sx;
    int base = iround((ly + ft->ascent) * sy);
    while (*t) {
        const glyph_t *g = glyph_get(f, utf8_next(&t));
        if (g->bm) {
            int gx = iround(pen) + g->xoff, gy = base + g->yoff;
            for (int y = 0; y < g->h; y++) {
                int Y = gy + y;
                if (mask ? (Y < 0 || Y >= mh) : (Y < 0 || Y >= SCR_H)) continue;
                for (int x = 0; x < g->w; x++) {
                    int X = gx + x;
                    unsigned a = g->bm[y * g->w + x];
                    if (!a) continue;
                    if (mask) {
                        if (X < 0 || X >= mw) continue;
                        uint8_t *m = &mask[Y * mw + X];
                        if (a > *m) *m = (uint8_t)a;
                    } else {
                        if (X < 0 || X >= SCR_W) continue;
                        a = a * alpha / 255;
                        g_fb[Y * SCR_W + X] = blend(g_fb[Y * SCR_W + X], color, a);
                    }
                }
            }
        }
        pen += g->adv * sx;
    }
}

/* ========================================================================= */
/* Sons (IMA ADPCM, lus a la volee dans le paquet)                           */
/* ========================================================================= */
#define ADPCM_BLOCK 512
#define ADPCM_SPB   (1 + (ADPCM_BLOCK - 4) * 2)
static const int16_t step_tab[89] = { 7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60,
    66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
    724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086,
    29794, 32767 };
static const int8_t idx_tab[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

typedef struct { uint32_t key, off, size, nsmp; uint8_t used; } snd_t;
typedef struct { int snd; uint32_t done, block; int16_t buf[ADPCM_SPB]; int n, i; uint8_t active, paused, loop; } voice_t;
#define MAX_SND 96
#define MAX_VOICE 6
static snd_t   sounds[MAX_SND];
static voice_t voices[MAX_VOICE];
static int     mus_vol = 180;     /* musique (musicPlay) : 180/512 = un peu moins que le son du disque */

static bool voice_fill(voice_t *v)
{
    const snd_t *s = &sounds[v->snd];
    uint32_t nblocks = (s->size + ADPCM_BLOCK - 1) / ADPCM_BLOCK;
    if (v->block >= nblocks) return false;
    uint8_t raw[ADPCM_BLOCK];
    FILE *f = gwlp_file();
    fseek(f, s->off + v->block * ADPCM_BLOCK, SEEK_SET);
    size_t got = fread(raw, 1, ADPCM_BLOCK, f);
    if (got < 4) return false;
    int pred = (int16_t)(raw[0] | (raw[1] << 8)), idx = raw[2];
    if (idx > 88) idx = 88;
    int k = 0;
    v->buf[k++] = (int16_t)pred;
    for (size_t b = 4; b < got; b++) {
        for (int h = 0; h < 2; h++) {
            int code = h ? raw[b] >> 4 : raw[b] & 15;
            int step = step_tab[idx], delta = step >> 3;
            if (code & 4) delta += step;
            if (code & 2) delta += step >> 1;
            if (code & 1) delta += step >> 2;
            pred += (code & 8) ? -delta : delta;
            if (pred > 32767) pred = 32767; else if (pred < -32768) pred = -32768;
            idx += idx_tab[code & 7];
            if (idx < 0) idx = 0; else if (idx > 88) idx = 88;
            v->buf[k++] = (int16_t)pred;
        }
    }
    v->n = k; v->i = 0; v->block++;
    return true;
}

#ifndef SFX_GAIN
#define SFX_GAIN 100            /* /256 */
#endif
void singe_mix(int16_t *out, int n)
{
    for (int c = 0; c < MAX_VOICE; c++) {
        voice_t *v = &voices[c];
        if (!v->active || v->paused) continue;
        const snd_t *s = &sounds[v->snd];
        for (int k = 0; k < n; k++) {
            if (v->i >= v->n) {
                if (v->done >= s->nsmp || !voice_fill(v)) {
                    if (v->loop) { v->block = 0; v->done = 0; if (!voice_fill(v)) { v->active = 0; break; } }
                    else { v->active = 0; break; }
                }
            }
            if (v->done >= s->nsmp) { v->i = v->n; continue; }
            /* bruitages a ~40 % : dans les jeux Singe ils sont mixes bien plus fort que la
             * bande son du film (le niveleur de sortie remonte ensuite l'ensemble) */
            int m = out[k] + ((v->buf[v->i++] * (v->loop ? mus_vol : SFX_GAIN)) >> 9);   /* moitie, comme le disque (main.c) */
            v->done++;
            out[k] = (int16_t)(m > 32767 ? 32767 : (m < -32768 ? -32768 : m));
        }
    }
}

/* ========================================================================= */
/* Chargement des scripts (bytecode mis en cache sur la carte SD)            */
/* ========================================================================= */
bool (*singe_lowmem_hook)(void);
static void *l_alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
    (void)ud; (void)osize;
    if (nsize == 0) { gw_free(ptr); return NULL; }
    void *q = gw_realloc(ptr, nsize);
    while (!q && singe_lowmem_hook && singe_lowmem_hook()) q = gw_realloc(ptr, nsize);   /* place rendue par le core, cran par cran */
    if (!q && spr_text_drop_idle()) q = gw_realloc(ptr, nsize);       /* pixels des textes inactifs (re-rendus au dessin) */
    if (!q && n_glyph) { glyph_flush(); q = gw_realloc(ptr, nsize); }  /* cache de glyphes */
    if (!q) { spr_pal_evict(0); q = gw_realloc(ptr, nsize); }          /* images non dessinees a ce tour */
    if (!q) { extern volatile int32_t singe_dbg[8]; singe_dbg[2] = 0x6000000 | (int32_t)nsize; singe_dbg[7] = (int32_t)osize; }
    return q;
}

#ifndef GW_SAVE_ROOT
#define GW_SAVE_ROOT "/data/laserdisc"
#endif
static void cache_path(int e, char *out, size_t n)
{
    char flat[128];
    const char *nm = gwlp_name(e);
    const char *p = strrchr(nm, '/');
    p = p ? p + 1 : nm;
    size_t k = 0;
    for (; *p && k + 1 < sizeof(flat); p++) flat[k++] = (*p == '.') ? '_' : *p;
    flat[k] = 0;
    snprintf(out, n, "%s/%s/bc_%s_%08lx.luac", GW_SAVE_ROOT, gwlp_id(), flat, (unsigned long)gw_hash(nm));
}

static int dump_writer(lua_State *Ls, const void *p, size_t sz, void *ud)
{
    (void)Ls;
    return fwrite(p, 1, sz, (FILE *)ud) == sz ? 0 : 1;
}

/* compile un script dans un etat Lua temporaire et ecrit son bytecode */
static bool precompile(int e)
{
    gwlp_info_t inf;
    gwlp_info(e, &inf);
    char cp[200];
    cache_path(e, cp, sizeof(cp));
    FILE *f = fopen(cp, "rb");
    if (f) {
        uint32_t h[3] = { 0 };
        bool ok = fread(h, 4, 3, f) == 3 && h[0] == 0x43425747u && h[1] == inf.off && h[2] == inf.raw;
        fclose(f);
        if (ok) return true;
    }
    uint32_t sz;
    uint8_t *src = gwlp_load(e, &sz);
    if (!src) return false;
    if (sz > 12 && src[0] == 0x1b && src[1] == 'L' && src[10] == sizeof(lua_Number)) {
        /* deja du bytecode de la console (gwld_tool) : copie directe, sans etat Lua */
        char dir[128];
        snprintf(dir, sizeof(dir), "%s/%s", GW_SAVE_ROOT, gwlp_id());
        gw_mkdir(GW_SAVE_ROOT); gw_mkdir(dir);
        f = fopen(cp, "wb");
        if (f) {
            uint32_t h[3] = { 0x43425747u, inf.off, inf.raw };
            fwrite(h, 4, 3, f);
            fwrite(src, 1, sz, f);
            fclose(f);
        }
        gw_free(src);
        return true;
    }
    lua_State *T = lua_newstate(l_alloc, NULL);
    if (!T) { gw_free(src); return false; }
    char chunk[100];
    snprintf(chunk, sizeof(chunk), "@%s", gwlp_name(e));
    int st = luaL_loadbuffer(T, (const char *)src, sz, chunk);
    gw_free(src);
    if (st) {
        { char m[160]; snprintf(m, sizeof(m), "compile %s: %s (peak %u KB)", gwlp_name(e), lua_tostring(T, -1), (unsigned)(gw_arena_peak() / 1024)); fail("%s", m); }
        lua_close(T);
        return false;
    }
    char dir[128];
    snprintf(dir, sizeof(dir), "%s/%s", GW_SAVE_ROOT, gwlp_id());
    gw_mkdir(GW_SAVE_ROOT); gw_mkdir(dir);
    f = fopen(cp, "wb");
    if (f) {
        uint32_t h[3] = { 0x43425747u, inf.off, inf.raw };
        fwrite(h, 4, 3, f);
        const Proto *pr = clvalue(T->top - 1)->l.p;
        luaU_dump(T, pr, dump_writer, f, 1);
        fclose(f);
    }
    lua_close(T);
    return true;
}

typedef struct { FILE *f; char *buf; } file_rd_t;
static const char *file_reader(lua_State *Ls, void *ud, size_t *sz)
{
    wdog_busy();
    (void)Ls;
    file_rd_t *r = ud;
    *sz = fread(r->buf, 1, 2048, r->f);
    return *sz ? r->buf : NULL;
}

/* empile la fonction du script, ou un message d'erreur */
static int load_script(lua_State *Ls, const char *path)
{
    int e = gwlp_find(path);
    if (e < 0) { lua_pushfstring(Ls, "cannot open %s", path); return LUA_ERRFILE; }
    gwlp_info_t inf;
    gwlp_info(e, &inf);
    char cp[200];
    cache_path(e, cp, sizeof(cp));
    FILE *f = fopen(cp, "rb");
    if (f) {
        uint32_t h[3] = { 0 };
        if (fread(h, 4, 3, f) == 3 && h[0] == 0x43425747u && h[1] == inf.off && h[2] == inf.raw) {
            /* lecture par morceaux : le bytecode entier ne passe pas en memoire en plus des
               fonctions qu'il cree (script principal des jeux au pistolet : ~180 Ko) */
            file_rd_t rd = { f, gw_malloc(2048) };
            if (rd.buf) {
                char chunk[100];
                snprintf(chunk, sizeof(chunk), "@%s", gwlp_name(e));
                int st = lua_load(Ls, file_reader, &rd, chunk);
                gw_free(rd.buf);
                fclose(f);
                return st;
            }
        }
        fclose(f);
    }
    /* pas de cache : compilation directe */
    uint32_t sz;
    uint8_t *src = gwlp_load(e, &sz);
    if (!src) { lua_pushfstring(Ls, "cannot read %s", path); return LUA_ERRFILE; }
    char chunk[100];
    snprintf(chunk, sizeof(chunk), "@%s", gwlp_name(e));
    int st = luaL_loadbuffer(Ls, (const char *)src, sz, chunk);
    gw_free(src);
    return st;
}

static int l_dofile(lua_State *Ls)
{
    const char *p = luaL_checkstring(Ls, 1);
    strncpy((char *)singe_last_file, p, sizeof(singe_last_file) - 1);
    int top = lua_gettop(Ls);
    if (load_script(Ls, p)) return lua_error(Ls);
    lua_call(Ls, 0, LUA_MULTRET);
    return lua_gettop(Ls) - top;
}
static int l_loadfile(lua_State *Ls)
{
    if (load_script(Ls, luaL_checkstring(Ls, 1))) { lua_pushnil(Ls); lua_insert(Ls, -2); return 2; }
    return 1;
}

/* ========================================================================= */
/* API Singe                                                                 */
/* ========================================================================= */
#define API(n) static int n(lua_State *Ls)
static int nint(lua_State *Ls, int i, int def) { return lua_isnumber(Ls, i) ? (int)lua_tonumber(Ls, i) : def; }

/* --- disque --- */
API(a_discSearch)     { disc_pos = (float)nint(Ls, 1, 0); disc_play = false; disc_seeked = true; return 0; }
API(a_discSkipToFrame){ disc_pos = (float)nint(Ls, 1, 0); disc_play = true;  disc_seeked = true; return 0; }
API(a_discPlay)       { (void)Ls; disc_play = true; return 0; }
API(a_discPause)      { (void)Ls; disc_play = false; return 0; }
API(a_discStop)       { (void)Ls; disc_play = false; return 0; }
API(a_discStepFwd)    { (void)Ls; disc_pos += 1; disc_play = false; disc_seeked = true; return 0; }
API(a_discStepBack)   { (void)Ls; if (disc_pos >= 1) disc_pos -= 1; disc_play = false; disc_seeked = true; return 0; }
API(a_discSkipFwd)    { disc_pos += nint(Ls, 1, 0); disc_seeked = true; return 0; }
API(a_discSkipBack)   { disc_pos -= nint(Ls, 1, 0); if (disc_pos < 0) disc_pos = 0; disc_seeked = true; return 0; }
API(a_discGetFrame)   { lua_pushnumber(Ls, (int)disc_pos); return 1; }
API(a_discSetFPS)     { float f = (float)luaL_optnumber(Ls, 1, 29.97); if (f > 1 && f < 121) disc_fps = f; return 0; }
API(a_discAudio)
{
    int ch = nint(Ls, 1, 1);
    int on = lua_isboolean(Ls, 2) ? lua_toboolean(Ls, 2) : nint(Ls, 2, 1);
    if (ch == 1) aud_l = on; else aud_r = on;
    return 0;
}
API(a_discGetState)   { lua_pushnumber(Ls, disc_play ? 2 : 1); return 1; }

/* --- overlay --- */
static void want_overlay(int w, int h) { if (w > 0 && h > 0) { want_w = w; want_h = h; } }
API(a_setOverlayResolution) { want_overlay(nint(Ls, 1, 360), nint(Ls, 2, 240)); return 0; }
/* setOverlaySize(taille[, l, h]) (Hypseus) : 1 = taille video (720x480), 2 = moitie, 3 = 360x240,
   4 = personnalisee (Fast Draw : 240 x 360, ecran vertical -> "DRAW" dessine en y = 310) */
API(a_setOverlaySize)
{
    int k = nint(Ls, 1, 2);
    if (k == 1) want_overlay(720, 480);
    else if (k == 2 || k == 3) want_overlay(360, 240);
    else if (k == 4) {   /* personnalisee : la HAUTEUR tout de suite (Fast Draw lit overlayGetHeight juste apres pour UnY ;
                            avec 240 au lieu de 360 tout son ecran etait tasse en haut), la LARGEUR au rafraichissement
                            comme les autres tailles : les jeux ALG lisent resX = overlayGetWidth() juste apres et leurs
                            zones de tir veulent 320 (Gallagher 360 -> zones x1,125 a droite des cibles ; Fast Draw 240 ->
                            textes tasses a gauche) */
        want_overlay(nint(Ls, 2, 0), nint(Ls, 3, 0));
        set_overlay(ovl_w, want_h);
    }
    return 0;
}
API(a_overlayGetWidth)      { lua_pushnumber(Ls, ovl_w); return 1; }
API(a_overlayGetHeight)     { lua_pushnumber(Ls, ovl_h); return 1; }
API(a_vldpGetWidth)         { lua_pushnumber(Ls, 640); return 1; }
API(a_vldpGetHeight)        { lua_pushnumber(Ls, 480); return 1; }
API(a_overlayClear)         { (void)Ls; return 0; }
API(a_colorForeground)
{
    fg_r = (uint8_t)nint(Ls, 1, 255); fg_g = (uint8_t)nint(Ls, 2, 255); fg_b = (uint8_t)nint(Ls, 3, 255);
    fg_a = (uint8_t)nint(Ls, 4, 255);
    return 0;
}
API(a_overlayPrint)
{
    const char *t = luaL_optstring(Ls, 3, "");
    if (g_fb) gw_draw_text(iround(nint(Ls, 1, 0) * sx), iround(nint(Ls, 2, 0) * sy), t, rgb565(fg_r, fg_g, fg_b));
    return 0;
}
API(a_overlayBox)
{
    if (!g_fb) return 0;
    int x0 = iround(nint(Ls, 1, 0) * sx), y0 = iround(nint(Ls, 2, 0) * sy);
    int x1 = iround(nint(Ls, 3, 0) * sx), y1 = iround(nint(Ls, 4, 0) * sy);
    uint16_t c = rgb565(fg_r, fg_g, fg_b);
    for (int y = y0 < 0 ? 0 : y0; y <= y1 && y < SCR_H; y++)
        for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < SCR_W; x++)
            g_fb[y * SCR_W + x] = blend(g_fb[y * SCR_W + x], c, fg_a);
    return 0;
}

/* overlayPlot / overlayLine / overlayCircle / overlayEllipse (Singe 2) : couleur de colorForeground.
   Captain Power (lasers, particules des tirs). Trait de 1 point de la superposition (ecran : sx, sy). */
static void ov_px(int x, int y, uint16_t c)
{
    if ((unsigned)x < SCR_W && (unsigned)y < SCR_H) g_fb[y * SCR_W + x] = blend(g_fb[y * SCR_W + x], c, fg_a);
}
static void ov_line(float fx0, float fy0, float fx1, float fy1, uint16_t c)
{
    int x0 = iround(fx0 * sx), y0 = iround(fy0 * sy), x1 = iround(fx1 * sx), y1 = iround(fy1 * sy);
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int stx = x0 < x1 ? 1 : -1, sty = y0 < y1 ? 1 : -1, err = dx + dy;
    for (int n = 0; n < 2000; n++) {
        ov_px(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += stx; }
        if (e2 <= dx) { err += dx; y0 += sty; }
    }
}
API(a_overlayPlot)
{
    if (g_fb) ov_px(iround(lua_tonumber(Ls, 1) * sx), iround(lua_tonumber(Ls, 2) * sy), rgb565(fg_r, fg_g, fg_b));
    return 0;
}
API(a_overlayLine)
{
    if (g_fb) ov_line((float)lua_tonumber(Ls, 1), (float)lua_tonumber(Ls, 2), (float)lua_tonumber(Ls, 3),
                      (float)lua_tonumber(Ls, 4), rgb565(fg_r, fg_g, fg_b));
    return 0;
}
/* overlayCircle(x, y, r) / overlayEllipse(x0, y0, x1, y1) : contour */
static void ov_ellipse(float cx, float cy, float rx, float ry)
{
    if (!g_fb || rx < 0 || ry < 0) return;
    uint16_t c = rgb565(fg_r, fg_g, fg_b);
    int n = (int)((rx * sx + ry * sy) * 2) + 8;
    if (n > 400) n = 400;
    /* pas de libm dans le core : rotation pas a pas (cos/sin du petit angle par Taylor) */
    float d = 6.2831853f / n, cd = 1 - d * d / 2 + d * d * d * d / 24, sd = d - d * d * d / 6;
    float co = 1, si = 0, px = cx + rx, py = cy;
    for (int i = 1; i <= n; i++) {
        float t = co * cd - si * sd; si = si * cd + co * sd; co = t;
        float qx = cx + rx * co, qy = cy + ry * si;
        ov_line(px, py, qx, qy, c);
        px = qx; py = qy;
    }
}
API(a_overlayCircle)  { ov_ellipse((float)lua_tonumber(Ls, 1), (float)lua_tonumber(Ls, 2), (float)lua_tonumber(Ls, 3), (float)lua_tonumber(Ls, 3)); return 0; }
API(a_overlayEllipse)
{
    float x0 = (float)lua_tonumber(Ls, 1), y0 = (float)lua_tonumber(Ls, 2), x1 = (float)lua_tonumber(Ls, 3), y1 = (float)lua_tonumber(Ls, 4);
    ov_ellipse((x0 + x1) / 2, (y0 + y1) / 2, (x1 > x0 ? x1 - x0 : x0 - x1) / 2, (y1 > y0 ? y1 - y0 : y0 - y1) / 2);
    return 0;
}

/* --- sprites --- */
API(a_spriteLoad)
{
    char np[256];
    gw_norm_path(luaL_checkstring(Ls, 1), np, sizeof(np));
    uint32_t key = gw_hash(np);
    for (int i = 0; i < MAX_SPR; i++)
        if (sprites[i].used && sprites[i].key == key && sprites[i].kind == SPR_PAL && sprites[i].owner < 0) {
            /* deja charge : pixels partages, mais identifiant propre (echelle, rotation,
               nombre d'images sont propres a chaque chargement) */
            int id = spr_alloc();
            if (id < 0) return luaL_error(Ls, "trop d'images chargees");
            sprites[id] = sprites[i];
            sprites[id].pix = NULL; sprites[id].pal = NULL; sprites[id].pal_a = NULL; sprites[id].block = NULL;
            sprites[id].owner = (int16_t)i; sprites[id].refs = 1;
            sprites[id].scale = 1; sprites[id].rot = 0; sprites[id].frames = 1;
            sprites[i].refs++;
            lua_pushnumber(Ls, id); return 1;
        }
    int e = gwlp_find(np);
    gwlp_info_t inf;
    if (e < 0 || (gwlp_info(e, &inf), inf.type != GWLP_IMAGE)) {
        printf("singe: image introuvable %s\n", np);
        lua_pushnumber(Ls, -1); return 1;
    }
    int id = spr_alloc();
    if (id < 0) return luaL_error(Ls, "trop d'images chargees");
    spr_t *s = &sprites[id];
    s->key = key; s->refs = 1; s->kind = SPR_PAL; s->ent = e;
    s->w = inf.w; s->h = inf.h; s->sw = inf.sw; s->sh = inf.sh;
    lua_pushnumber(Ls, id);
    return 1;
}
/* spriteLoadData(donnees) : image donnee en memoire (Captain Power : avertissement dechiffre de
   captainpower.ram). Pas de decodeur PNG sur la console : gwld_tool met l'image convertie dans le
   paquet sous "__sld/<md5 des donnees>.png" quand il sait la produire ; sinon pas d'image (-1). */
void gw_md5_hex(const void *p, size_t n, char out[33]);
__attribute__((weak)) void singe_sld_miss(const char *hex, const void *d, size_t n) { (void)hex; (void)d; (void)n; }
API(a_spriteLoadData)
{
    size_t n; const char *d = luaL_checklstring(Ls, 1, &n);
    char hex[33], np[64];
    gw_md5_hex(d, n, hex);
    snprintf(np, sizeof(np), "__sld/%s.png", hex);
    if (gwlp_find(np) < 0) { printf("singe: spriteLoadData %s absent du paquet\n", hex); singe_sld_miss(hex, d, n); lua_pushnumber(Ls, -1); return 1; }
    lua_settop(Ls, 0);
    lua_pushstring(Ls, np);
    return a_spriteLoad(Ls);
}
API(a_spriteUnload) { int i = nint(Ls, 1, -1); if (spr_ok(i)) spr_release(i); return 0; }
API(a_spriteGetWidth)  { int i = nint(Ls, 1, -1); lua_pushnumber(Ls, spr_ok(i) ? sprites[i].w : -1); return 1; }
API(a_spriteFrameWidth) { int i = nint(Ls, 1, -1); lua_pushnumber(Ls, spr_ok(i) ? sprites[i].w / (sprites[i].frames ? sprites[i].frames : 1) : -1); return 1; }
API(a_spriteGetHeight) { int i = nint(Ls, 1, -1); lua_pushnumber(Ls, spr_ok(i) ? sprites[i].h : -1); return 1; }
API(a_spriteDraw)
{
    int n = lua_gettop(Ls), id = -1;
    bool center = false;
    float x = (float)nint(Ls, 1, 0), y = (float)nint(Ls, 2, 0), w = -1, h = -1;
    if (n == 3) id = nint(Ls, 3, -1);
    else if (n == 4) { center = lua_toboolean(Ls, 3); id = nint(Ls, 4, -1); }
    else if (n >= 5) {
        w = (float)nint(Ls, 3, 0) - x + 1; h = (float)nint(Ls, 4, 0) - y + 1;
        if (n == 6) { center = lua_toboolean(Ls, 5); id = nint(Ls, 6, -1); } else id = nint(Ls, 5, -1);
    }
    if (!spr_ok(id) || !g_fb) return 0;
    const spr_t *s = &sprites[id];
    if (w < 0) { w = (float)s->w / (s->frames ? s->frames : 1); h = s->h; }
    if (center) { x -= w / 2; y -= h / 2; }
    spr_draw_frame(s, 0, x, y, w, h);
    return 0;
}
/* Singe 2 : planche de N images cote a cote. spriteLoadFrames(N, fichier) -> id */
API(a_spriteLoadFrames)
{
    int n = nint(Ls, 1, 1);
    lua_remove(Ls, 1);
    a_spriteLoad(Ls);
    int id = (int)lua_tonumber(Ls, -1);
    if (spr_ok(id) && n > 1 && n <= sprites[id].sw) sprites[id].frames = (uint16_t)n;
    return 1;
}
/* spriteDrawFrame(x, y, image (1..N), id) ; ou (x, y, x2, y2, image, id) */
API(a_spriteDrawFrame)
{
    int n = lua_gettop(Ls);
    if (n < 4) return 0;
    int id = nint(Ls, n, -1);
    int k = (int)lua_tonumber(Ls, n - 1);
    if (!spr_ok(id) || !g_fb) return 0;
    const spr_t *s = &sprites[id];
    float x = (float)lua_tonumber(Ls, 1), y = (float)lua_tonumber(Ls, 2);
    float w = (float)s->w / (s->frames ? s->frames : 1), h = s->h;
    if (n >= 6) { w = (float)lua_tonumber(Ls, 3) - x + 1; h = (float)lua_tonumber(Ls, 4) - y + 1; }
    spr_draw_frame(s, k - 1, x, y, w, h);
    return 0;
}
API(a_spriteScale)  { int id = nint(Ls, 2, -1); if (spr_ok(id)) { float v = (float)lua_tonumber(Ls, 1); sprites[id].scale = v < 0 ? 0 : v; } return 0; }
API(a_spriteRotate) { int id = nint(Ls, 2, -1); if (spr_ok(id)) sprites[id].rot = (int16_t)((int)lua_tonumber(Ls, 1) % 360); return 0; }
API(a_vldpGetScale) { lua_pushnumber(Ls, 100); return 1; }

/* --- polices --- */
API(a_fontLoad)
{
    char np[256];
    gw_norm_path(luaL_checkstring(Ls, 1), np, sizeof(np));
    /* comme Hypseus : taille en points ENTIERS (int points = lua_tonumber), ex. 42 * 0,25 = 10,5 -> 10.
       Avec 10,5 les textes calcules au pixel pres (Who Shot Johnny Rock...) debordaient a droite. */
    float size = (float)(int)luaL_optnumber(Ls, 2, 16);
    if (size < 4) size = 4;
    /* cle = position des donnees dans le paquet : deux noms pour le meme fichier
       (ex. score.ttf = default.ttf, dedoublonnes par gwld_tool) ne chargent qu'une copie */
    int e = gwlp_find(np);
    if (e < 0) { printf("singe: police introuvable %s\n", np); lua_pushnumber(Ls, -1); return 1; }
    gwlp_info_t inf;
    gwlp_info(e, &inf);
    uint32_t key = inf.off;
    int t = -1;
    for (int i = 0; i < MAX_TTF; i++) if (ttfs[i].data && ttfs[i].key == key) { t = i; break; }
    if (t < 0) {
        for (int i = 0; i < MAX_TTF; i++) if (!ttfs[i].data) { t = i; break; }
        if (t < 0) return luaL_error(Ls, "trop de polices");
        ttfs[t].data = gwlp_load_gc(e, NULL);
        if (!ttfs[t].data || !stbtt_InitFont(&ttfs[t].info, ttfs[t].data, stbtt_GetFontOffsetForIndex(ttfs[t].data, 0))) {
            gw_free(ttfs[t].data); ttfs[t].data = NULL;
            return luaL_error(Ls, "cannot read font %s", np);
        }
        ttfs[t].key = key;
    }
    int f = -1;
    for (int i = 0; i < MAX_FONT; i++) if (!fonts[i].used) { f = i; break; }
    if (f < 0) return luaL_error(Ls, "trop de polices chargees");
    font_t *ft = &fonts[f];
    int asc, desc, gap;
    ft->ttf = t; ft->size = size; ft->used = 1;
    ft->scale = stbtt_ScaleForMappingEmToPixels(&ttfs[t].info, size);
    stbtt_GetFontVMetrics(&ttfs[t].info, &asc, &desc, &gap);
    ft->ascent = asc * ft->scale; ft->descent = desc * ft->scale;
    ttfs[t].refs++;
    cur_font = f;
    lua_pushnumber(Ls, f);
    return 1;
}
API(a_fontSelect)  { int f = nint(Ls, 1, -1); if (f >= 0 && f < MAX_FONT && fonts[f].used) cur_font = f; return 0; }
API(a_fontQuality) { (void)Ls; return 0; }
API(a_fontUnload)  { (void)Ls; return 0; }

/* Textes recentres : les ecrans des jeux ALG (Who Shot Johnny Rock...) placent leurs titres a des
   positions fixes qui, avec leur police, tombent 5 a 10 % a droite du centre (deja vrai sous Hypseus).
   Un texte large (>= 1/4 de l'ecran) dont le milieu est a moins de 12 % du centre est centre exactement ;
   les textes poses volontairement a gauche ou a droite (scores, joueur 1 / 2) ne bougent pas. */
static float recenter_x(float x, float w)
{
    float mid = ovl_w * 0.5f, c = x + w * 0.5f, d = c - mid;
    if (w >= ovl_w * 0.25f && w < ovl_w * 0.98f && d > -ovl_w * 0.12f && d < ovl_w * 0.12f) return mid - w * 0.5f;
    return x;
}
/* Colonnes gauche / droite d'une meme ligne (ex. PLAYER 1 ... PLAYER 2) : un texte colle au bord droit
   prend la meme marge que le texte de gauche de sa ligne (vu a l'image precedente ou dans celle-ci). */
static struct { float y, x; uint32_t t; } lcol[16];
static float mirror_x(float x, float y, float w)
{
    if (x + w <= ovl_w * 0.5f && x < ovl_w * 0.3f) {            /* texte de gauche : retenu */
        int k = 0;
        for (int i = 0; i < 16; i++) {
            if (lcol[i].t && lcol[i].y == y) { k = i; break; }
            if (lcol[i].t < lcol[k].t) k = i;
        }
        lcol[k].y = y; lcol[k].x = x; lcol[k].t = ticks + 1;
        return x;
    }
    if (x > ovl_w * 0.5f && x + w > ovl_w * 0.96f)
        for (int i = 0; i < 16; i++)
            if (lcol[i].t && lcol[i].t + 3 >= ticks + 1 && lcol[i].y > y - 1 && lcol[i].y < y + 1) {
                float nx = ovl_w - lcol[i].x - w;
                return nx > ovl_w * 0.5f ? nx : x;
            }
    return x;
}
API(a_fontPrint)
{
    singe_dbg[0]++;
    if (g_fb) singe_dbg[1]++;
    if (!g_fb || cur_font < 0) return 0;
    float x = (float)luaL_optnumber(Ls, 1, 0), y = (float)luaL_optnumber(Ls, 2, 0);
    const char *t = lua_tostring(Ls, 3);
    if (t && (strstr(t, "CHOOSE WHICH PLAYER") || strstr(t, "SOLO"))) choose_tick = ticks;   /* ecrans MP : START attendu */
    if (t) {
        float w = text_width(cur_font, t);
        x = mirror_x(recenter_x(x, w), y, w);
        text_render(cur_font, t, x, y, rgb565(fg_r, fg_g, fg_b), fg_a, NULL, 0, 0);
    }
    return 0;
}
/* pixels d'un texte : (re)rendus depuis s->txt */
static bool spr_text_restore(spr_t *s)
{
    if (!s->sw || !s->sh) return true;
    if (s->font < 0 || s->font >= MAX_FONT || !fonts[s->font].used) return false;
    s->pix = gw_malloc_gc(s->sw * s->sh);
    if (!s->pix) return false;
    memset(s->pix, 0, s->sw * s->sh);
    text_render(s->font, s->txt, 0, 0, 0, 255, s->pix, s->sw, s->sh);
    s->block = s->pix;
    return true;
}
/* memoire pleine (Ninja Hayate, Lua ~345 Ko) : les pixels des textes pas encore dessines a ce tour sont
   rendus (ils seront re-rendus a leur prochain dessin) */
static bool spr_text_drop_idle(void)
{
    bool any = false;
    for (int i = 0; i < MAX_SPR; i++) {
        spr_t *q = &sprites[i];
        if (q->used && q->kind == SPR_MONO && q->txt && q->pix && q->last != ticks) { gw_free(q->pix); q->pix = NULL; q->block = NULL; any = true; }
    }
    return any;
}
/* Certains jeux (Platoon) refont fontToSprite a chaque image sans spriteUnload : sur PC la
   memoire suffit, ici non. Un meme texte (police, couleur) reprend donc la meme image, et les
   pixels des textes qui ne sont plus dessines depuis 2 s sont liberes (re-rendus au besoin). */
API(a_fontToSprite)
{
    const char *t = luaL_optstring(Ls, 1, "");
    if (cur_font < 0) { lua_pushnumber(Ls, -1); return 1; }
    uint16_t col = rgb565(fg_r, fg_g, fg_b);
    size_t tl = strlen(t);
    int nt = 0, oldest = -1;
    for (int i = 0; i < MAX_SPR; i++) {
        spr_t *q = &sprites[i];
        if (!q->used || q->kind != SPR_MONO || !q->txt) continue;
        if (q->font == cur_font && q->color == col && !strcmp(q->txt, t)) {
            if (q->refs < 60000) q->refs++;
            q->last = ticks;
            lua_pushnumber(Ls, i); return 1;
        }
        nt++;
        if (oldest < 0 || q->last < sprites[oldest].last) oldest = i;
        if (q->pix && ticks - q->last > 48) { gw_free(q->pix); q->pix = NULL; q->block = NULL; }
    }
    const font_t *ft = &fonts[cur_font];
    float lw = text_width(cur_font, t), lh = ft->ascent - ft->descent;
    int id = spr_alloc();
    if (id < 0 && oldest >= 0) {                    /* plus de place : on reprend le plus ancien texte */
        spr_t *o = &sprites[oldest];
        gw_free(o->pix); gw_free(o->txt); memset(o, 0, sizeof(*o));
        id = spr_alloc();
    }
    if (id < 0) return luaL_error(Ls, "trop d'images chargees");
    spr_t *s = &sprites[id];
    s->kind = SPR_MONO; s->refs = 1; s->color = col; s->font = (int16_t)cur_font; s->last = ticks;
    s->w = (uint16_t)iround(lw); s->h = (uint16_t)iround(lh);
    s->sw = (uint16_t)iround(lw * sx); s->sh = (uint16_t)iround(lh * sy);
    s->txt = gw_malloc_gc(tl + 1);
    if (!s->txt) { s->used = 0; return luaL_error(Ls, "not enough memory"); }
    memcpy(s->txt, t, tl + 1);
    if (!TEXT_BIG(s)) spr_text_restore(s);   /* sans place : texte dessine directement a l'ecran (spr_draw_frame) */
    (void)nt;
    lua_pushnumber(Ls, id);
    return 1;
}

/* --- sons --- */
API(a_soundLoad)
{
    char np[256];
    gw_norm_path(luaL_checkstring(Ls, 1), np, sizeof(np));
    uint32_t key = gw_hash(np);
    for (int i = 0; i < MAX_SND; i++) if (sounds[i].used && sounds[i].key == key) { lua_pushnumber(Ls, i); return 1; }
    int e = gwlp_find(np);
    gwlp_info_t inf;
    if (e < 0 || (gwlp_info(e, &inf), inf.type != GWLP_SOUND)) {
        printf("singe: son introuvable %s\n", np);
        lua_pushnumber(Ls, -1); return 1;
    }
    for (int i = 0; i < MAX_SND; i++) if (!sounds[i].used) {
        sounds[i] = (snd_t){ key, inf.off, inf.stored, inf.extra, 1 };
        lua_pushnumber(Ls, i); return 1;
    }
    return luaL_error(Ls, "trop de sons");
}
static int play_sound(lua_State *Ls, bool loop)
{
    int id = nint(Ls, 1, -1);
    if (id < 0 || id >= MAX_SND || !sounds[id].used) { lua_pushnumber(Ls, -1); return 1; }
    int c = -1;
    for (int i = 0; i < MAX_VOICE; i++) if (!voices[i].active) { c = i; break; }
    if (c < 0) c = 0;                               /* on remplace la plus ancienne */
    voice_t *v = &voices[c];
    v->snd = id; v->done = 0; v->block = 0; v->n = v->i = 0; v->paused = 0; v->loop = loop; v->active = 1;
    lua_pushnumber(Ls, c);
    return 1;
}
API(a_soundPlay)     { return play_sound(Ls, false); }
API(a_musicPlay)     { for (int i = 0; i < MAX_VOICE; i++) if (voices[i].loop) voices[i].active = 0; return play_sound(Ls, true); }   /* une seule musique a la fois */
API(a_soundStop)     { int c = nint(Ls, 1, -1); if (c >= 0 && c < MAX_VOICE) voices[c].active = 0; return 0; }
API(a_soundPause)    { int c = nint(Ls, 1, -1); if (c >= 0 && c < MAX_VOICE) voices[c].paused = 1; return 0; }
API(a_soundResume)   { int c = nint(Ls, 1, -1); if (c >= 0 && c < MAX_VOICE) voices[c].paused = 0; return 0; }
API(a_soundIsPlaying){ int c = nint(Ls, 1, -1); lua_pushboolean(Ls, c >= 0 && c < MAX_VOICE && voices[c].active); return 1; }
API(a_soundFullStop) { (void)Ls; for (int i = 0; i < MAX_VOICE; i++) if (!voices[i].loop) voices[i].active = 0; return 0; }   /* pas la musique (Hypseus) */
API(a_musicStop)     { (void)Ls; for (int i = 0; i < MAX_VOICE; i++) if (voices[i].loop) voices[i].active = 0; return 0; }
static void music_pause(bool on) { for (int i = 0; i < MAX_VOICE; i++) if (voices[i].loop) voices[i].paused = on; }
API(a_musicPause)    { (void)Ls; music_pause(true); return 0; }
API(a_musicResume)   { (void)Ls; music_pause(false); return 0; }
API(a_musicIsPlaying){ bool on = false; for (int i = 0; i < MAX_VOICE; i++) if (voices[i].loop && voices[i].active) on = true; lua_pushboolean(Ls, on); return 1; }
/* volume 0-1 (videoGetVolume = 1) : fondu de la musique de Cops */
API(a_musicSetVolume){ float v = (float)luaL_optnumber(Ls, 1, 1); if (v < 0) v = 0; if (v > 1) v = 1; mus_vol = (int)(v * 180); return 0; }

/* --- divers --- */
API(a_singeVersion)       { lua_pushnumber(Ls, 3.0002); return 1; }
API(a_singeGetScriptPath) { lua_pushstring(Ls, gwlp_script()); return 1; }
API(a_singeQuit)          { (void)Ls; quit_req = true; return 0; }
API(a_debugPrint)         { printf("singe: %s\n", luaL_optstring(Ls, 1, "")); return 0; }
API(a_false)              { lua_pushboolean(Ls, 0); return 1; }
API(a_true)               { lua_pushboolean(Ls, 1); return 1; }
API(a_zero)               { lua_pushnumber(Ls, 0); return 1; }
API(a_zero3)              { lua_pushnumber(Ls, 0); lua_pushnumber(Ls, 0); lua_pushnumber(Ls, 0); return 3; }

/* ---- pixels de la video (vldpGetPixel / vldpGetYUVPixel) et zoom (vldpFocusArea) ----
   Video Driver (sortie de route = pixel clair sous la voiture) et Captain Power (cible touchee = couleur
   du tir sous le viseur) lisent la video. Copie 160x120 de l'image du disque, AVANT le zoom et la
   superposition (comme Hypseus : le pixel est pris aux coordonnees d'origine de la video), allouee au
   1er appel seulement (38 Ko) ; coordonnees = celles de la superposition. */
#define VS_W 160
#define VS_H 120
static uint16_t *vsnap;
static bool vsnap_ok;
static bool focus_on;
static int16_t foc_x, foc_y, foc_w, foc_h;      /* zone de la video (pixels ecran 320x240) */

/* Video Driver : scripts prevus pour une video 16:9 (800x450) dont l'image 4:3 occupe le centre (600x450) ; gwld_tool
   retire les bandes noires -> les abscisses (zone agrandie, pixel sous la voiture) sont ramenees a l'image seule. */
static bool v_pillar(void) { const char *s = gwlp_script(); return s && strstr(s, "videodriver"); }

static bool vpix(lua_State *Ls, int *r, int *g, int *b)
{
    if (!vsnap) { vsnap = gw_malloc_gc(VS_W * VS_H * 2); vsnap_ok = false; }
    if (!vsnap || !vsnap_ok) return false;
    int x = (int)(lua_tonumber(Ls, 1) * VS_W / ovl_w), y = (int)(lua_tonumber(Ls, 2) * VS_H / ovl_h);
    if (v_pillar()) x = (x - VS_W / 8) * 4 / 3;
    if (x < 0) x = 0; if (x >= VS_W) x = VS_W - 1;
    if (y < 0) y = 0; if (y >= VS_H) y = VS_H - 1;
    uint16_t c = vsnap[y * VS_W + x];
    *r = ((c >> 11) & 31) * 255 / 31; *g = ((c >> 5) & 63) * 255 / 63; *b = (c & 31) * 255 / 31;
    return true;
}
API(a_vldpGetPixel)
{
    int r = 0, g = 0, b = 0;
    vpix(Ls, &r, &g, &b);
    lua_pushnumber(Ls, r); lua_pushnumber(Ls, g); lua_pushnumber(Ls, b);
    return 3;
}

/* Captain Power : carte des cibles qui clignotent (entree "__flash.bin" du paquet, faite par gwld_tool sur la
   video source a 59,94 im/s ; la video de la console, a 24 im/s, a perdu le clignotement). Lue par blocs de
   64 images, a la demande (aucune grosse table en memoire). vldpGetYUVPixel repond "allume" si la case 8x8
   (image 160x120) sous le point est allumee a l'image courante du disque, sinon "eteint". */
static int8_t   fl_state = -1;          /* -1 = pas encore cherche, 0 = absente, 1 = chargee */
static uint32_t fl_off, fl_f0, fl_n, fl_nb, *fl_tab;
static int32_t  fl_blk = -1;
static uint16_t fl_len;
static uint8_t *fl_buf;
#define FL_REC (4 + 38)
static bool flash_init(void)
{
    if (fl_state >= 0) return fl_state == 1;
    fl_state = 0;
    int i = gwlp_find("__flash.bin");
    FILE *f = gwlp_file();
    if (i < 0 || !f) return false;
    gwlp_info_t inf; gwlp_info(i, &inf);
    if (inf.comp) return false;
    uint8_t h[12];
    fseek(f, inf.off, SEEK_SET);
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "GWFL", 4)) return false;
    memcpy(&fl_f0, h + 4, 4); memcpy(&fl_n, h + 8, 4);
    fl_nb = (fl_n + 63) / 64;
    fl_tab = gw_malloc((fl_nb + 1) * 4);
    fl_buf = gw_malloc(64 * FL_REC);
    if (!fl_tab || !fl_buf) return false;
    if (fread(fl_tab, 4, fl_nb + 1, f) != fl_nb + 1) return false;
    fl_off = inf.off;
    fl_state = 1;
    return true;
}
static bool flash_lit(int frame, int x, int y)      /* x, y : image 160x120 */
{
    if (frame < (int)fl_f0 || frame >= (int)(fl_f0 + fl_n)) return false;
    int b = (frame - (int)fl_f0) >> 6;
    if (b != fl_blk) {
        FILE *f = gwlp_file();
        uint32_t a = fl_tab[b], e = fl_tab[b + 1];
        fl_blk = b; fl_len = 0;
        if (!f || e < a || e - a > 64 * FL_REC) return false;
        fseek(f, fl_off + a, SEEK_SET);
        if (fread(fl_buf, 1, e - a, f) != e - a) return false;
        fl_len = (uint16_t)(e - a);
    }
    for (int o = 0; o + FL_REC <= fl_len; o += FL_REC) {
        uint32_t fr; memcpy(&fr, fl_buf + o, 4);
        if ((int)fr != frame) continue;
        int c = (y >> 3) * (160 / 8) + (x >> 3);
        return (fl_buf[o + 4 + (c >> 3)] >> (7 - (c & 7))) & 1;
    }
    return false;
}
API(a_vldpGetYUVPixel)
{
    int r = 0, g = 0, b = 0, y = 16, u = 128, v = 128;
    if (flash_init()) {
        int fx = (int)(lua_tonumber(Ls, 1) * 160 / ovl_w), fy = (int)(lua_tonumber(Ls, 2) * 120 / ovl_h);
        if (fx < 0) fx = 0; if (fx > 159) fx = 159; if (fy < 0) fy = 0; if (fy > 119) fy = 119;
        bool lit = flash_lit((int)disc_pos, fx, fy);
        lua_pushnumber(Ls, lit ? 230 : 60); lua_pushnumber(Ls, lit ? 30 : 128); lua_pushnumber(Ls, lit ? 235 : 128);   /* "allume" passe les seuils pMatch de tous les episodes */
        return 3;
    }
    if (vpix(Ls, &r, &g, &b)) {     /* BT.601, plage video (Y 16-235) comme le decodeur MPEG */
        y = 16 + ((66 * r + 129 * g + 25 * b + 128) >> 8);
        u = 128 + ((-38 * r - 74 * g + 112 * b + 128) >> 8);
        v = 128 + ((112 * r - 94 * g - 18 * b + 128) >> 8);
    }
    lua_pushnumber(Ls, y); lua_pushnumber(Ls, u); lua_pushnumber(Ls, v);
    return 3;
}
/* vldpFocusArea(x, y, l, h) : zone de la video (640x480 annonces par vldpGetWidth/Height) agrandie a tout l'ecran */
API(a_vldpFocusArea)
{
    int x = (int)(luaL_optnumber(Ls, 1, 0) / 2), y = (int)(luaL_optnumber(Ls, 2, 0) / 2);
    int w = (int)(luaL_optnumber(Ls, 3, 640) / 2), h = (int)(luaL_optnumber(Ls, 4, 480) / 2);
    if (v_pillar()) {
        int e = (x + w - SCR_W / 8) * 4 / 3;
        x = (x - SCR_W / 8) * 4 / 3;
        w = e - (x < 0 ? 0 : x);
    }
    if (x < 0) x = 0; if (y < 0) y = 0;
    if (x + w > SCR_W) w = SCR_W - x;
    if (y + h > SCR_H) h = SCR_H - y;
    focus_on = w >= 16 && h >= 16 && (w < SCR_W || h < SCR_H);
    foc_x = (int16_t)x; foc_y = (int16_t)y; foc_w = (int16_t)w; foc_h = (int16_t)h;
    return 0;
}
API(a_vldpResetFocus) { (void)Ls; focus_on = false; return 0; }

/* agrandit sur place la zone foc_* a tout l'ecran (lignes source <= destination vers le haut, sinon vers le bas) */
static void focus_zoom(uint16_t *fb)
{
    static uint16_t line[SCR_W];
    uint16_t xs[SCR_W];
    for (int x = 0; x < SCR_W; x++) xs[x] = (uint16_t)(foc_x + x * foc_w / SCR_W);
    /* src(y) = foc_y + y*foc_h/SCR_H ; src >= y pour y <= ys, src < y apres */
    int ys = foc_h < SCR_H ? foc_y * SCR_H / (SCR_H - foc_h) : SCR_H;
    if (ys > SCR_H) ys = SCR_H;
    for (int pass = 0; pass < 2; pass++) {
        int a = pass ? SCR_H - 1 : 0, e = pass ? ys - 1 : ys, d = pass ? -1 : 1;
        for (int y = a; y != e; y += d) {
            int sy_ = foc_y + y * foc_h / SCR_H;
            if (sy_ >= SCR_H) sy_ = SCR_H - 1;
            memcpy(line, fb + sy_ * SCR_W, sizeof(line));
            uint16_t *o = fb + y * SCR_W;
            for (int x = 0; x < SCR_W; x++) o[x] = line[xs[x]];
        }
    }
}
unsigned int common_emu_get_dwt_cycles(void);
API(a_gwcyc)              { lua_pushnumber(Ls, (lua_Number)common_emu_get_dwt_cycles()); return 1; }   /* sonde : mesures */
API(a_one)                { lua_pushnumber(Ls, 1); return 1; }
API(a_noop)               { (void)Ls; return 0; }
API(a_empty)              { lua_pushstring(Ls, ""); return 1; }

/* ========================================================================= */
/* Tableaux de zones de tir compacts (jeux au pistolet)                      */
/* ========================================================================= */
/* Les fonctions GetXxxArray() des jeux American Laser Games creent des milliers de
 * petites tables {x1, y1, x2, y2} (~70 octets chacune) : trop pour le tas de la console.
 * Le packer (gwld_tool.py) les remplace par __gwbox("donnees") / __gwboxf("entree") : n lignes
 * de w entiers dans un seul bloc. tab[i] rend une "ligne" qui se lit et s'ecrit comme une
 * table (ligne[1], ligne[2] = v, #ligne) ; #tab marche aussi. Une ligne remplacee par une
 * vraie table (tab[i] = {...}) est gardee a part (table "ovr" de l'environnement).
 * Donnees : n (16 bits), w (8 bits), es (8 bits : taille 2 ou 4 dans les bits 0-2,
 * 0x10 = 16 bits sans signe, 0x20 = motif repete), [p (16 bits) si motif], p longueurs
 * (255 = nil ; p = n sans motif), puis p*w entiers de es octets.
 * Motif : la ligne i vaut la ligne ((i-1) mod p) + 1 (zones identiques a chaque image ;
 * le packer verifie que le jeu n'ecrit jamais dans ces tableaux).
 * Colonnes au-dela de w mais dans la longueur de la ligne : 0 (colonnes nulles non stockees). */
typedef struct { uint16_t n, w, maxo, p, novr; uint8_t es, uns, owned; uint8_t *len; uint8_t *v; } gwbox_t;
/* lecture octet par octet : v pointe d'abord dans la chaine Lua (pas d'alignement garanti) */
static inline int32_t box_get(const gwbox_t *a, unsigned k)
{
    if (a->es == 2) {
        if (a->uns) { uint16_t x; memcpy(&x, a->v + 2 * k, 2); return x; }
        int16_t x; memcpy(&x, a->v + 2 * k, 2); return x;
    }
    int32_t x; memcpy(&x, a->v + 4 * k, 4); return x;
}
/* premiere ecriture : copie privee des valeurs (gardee en vie par env.buf) */
static void box_own(lua_State *Ls, gwbox_t *a, int envidx)
{
    if (a->owned) return;
    size_t sz = (size_t)a->p * a->w * a->es;
    uint8_t *b = lua_newuserdata(Ls, sz ? sz : 1);
    memcpy(b, a->v, sz);
    lua_setfield(Ls, envidx, "buf");
    a->v = b; a->owned = 1;
}
static inline void box_set(gwbox_t *a, unsigned k, int32_t v)
{
    if (a->es == 2) {
        if (a->uns) { uint16_t x = (uint16_t)(v > 65535 ? 65535 : v < 0 ? 0 : v); memcpy(a->v + 2 * k, &x, 2); }
        else { int16_t x = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); memcpy(a->v + 2 * k, &x, 2); }
    }
    else memcpy(a->v + 4 * k, &v, 4);
}
typedef struct { gwbox_t *a; uint16_t i; } gwrow_t;
enum { ROW_NIL = 255, ROW_OVR = 254 };

static void box_ovr(lua_State *Ls, int ud)      /* empile env(ud).ovr */
{
    lua_getfenv(Ls, ud);
    lua_getfield(Ls, -1, "ovr");
    lua_remove(Ls, -2);
}
/* en-tete -> champs ; rend la taille des valeurs, (size_t)-1 si incoherent */
static size_t box_header(gwbox_t *a, const uint8_t *h, const uint8_t *p2)
{
    a->n = (uint16_t)(h[0] | (h[1] << 8)); a->w = h[2];
    a->es = h[3] & 7; a->uns = (h[3] & 0x10) != 0;
    a->p = (h[3] & 0x20) ? (uint16_t)(p2[0] | (p2[1] << 8)) : a->n;
    a->maxo = 0; a->novr = 0;
    if ((a->es != 2 && a->es != 4) || (a->p == 0 && a->n != 0) || a->p > a->n) return (size_t)-1;
    return (size_t)a->p * a->w * a->es;
}
static void box_finish(lua_State *Ls, int src_idx)
{
    luaL_getmetatable(Ls, "gwbox");
    lua_setmetatable(Ls, -2);
    lua_createtable(Ls, 1, 3);                      /* env = { [1] = tableau, ovr = {}, src = chaine } */
    lua_pushvalue(Ls, -2); lua_rawseti(Ls, -2, 1);
    lua_newtable(Ls); lua_setfield(Ls, -2, "ovr");
    if (src_idx) { lua_pushvalue(Ls, src_idx); lua_setfield(Ls, -2, "src"); }
    lua_setfenv(Ls, -2);
}
/* Les valeurs restent dans la chaine passee a __gwbox (une seule copie en memoire,
   la chaine est gardee par env.src) ; elles ne sont copiees qu'a la premiere ecriture. */
API(a_gwbox)
{
    size_t sz;
    const uint8_t *s = (const uint8_t *)luaL_checklstring(Ls, 1, &sz);
    if (sz < 4 || ((s[3] & 0x20) && sz < 6)) return luaL_error(Ls, "__gwbox : donnees courtes");
    gwbox_t t;
    size_t hl = (s[3] & 0x20) ? 6 : 4;
    size_t dsz = box_header(&t, s, s + 4);
    if (dsz == (size_t)-1 || sz != hl + t.p + dsz) return luaL_error(Ls, "__gwbox : taille incoherente");
    gwbox_t *a = lua_newuserdata(Ls, sizeof(gwbox_t) + t.p);
    *a = t; a->owned = 0;
    a->len = (uint8_t *)(a + 1);
    a->v = (uint8_t *)s + hl + t.p;
    memcpy(a->len, s + hl, t.p);
    box_finish(Ls, 1);
    return 1;
}
API(a_box_index)
{
    gwbox_t *a = luaL_checkudata(Ls, 1, "gwbox");
    if (!lua_isnumber(Ls, 2)) { lua_pushnil(Ls); return 1; }
    int i = (int)lua_tonumber(Ls, 2);
    if (a->novr) {                                  /* motif : lignes remplacees une a une */
        box_ovr(Ls, 1);
        lua_rawgeti(Ls, -1, i);
        if (!lua_isnil(Ls, -1)) { if (lua_isboolean(Ls, -1)) lua_pushnil(Ls); return 1; }
        lua_pop(Ls, 2);
    }
    unsigned s = (i >= 1 && i <= a->n) ? (unsigned)(i - 1) % a->p : 0;
    if (i >= 1 && i <= a->n && a->len[s] < ROW_OVR) {
        /* derniere ligne rendue gardee dans l'env : hitbox[i][1] ... hitbox[i][4] dans une boucle
           ne cree plus un objet par acces (Last Bounty Hunter recale ~3000 zones par niveau) */
        lua_getfenv(Ls, 1);
        int env = lua_gettop(Ls);
        lua_getfield(Ls, env, "rc");
        gwrow_t *c = lua_touserdata(Ls, -1);
        if (c && c->a == a && c->i == (uint16_t)s) return 1;
        lua_pop(Ls, 1);
        gwrow_t *r = lua_newuserdata(Ls, sizeof(gwrow_t));
        r->a = a; r->i = (uint16_t)s;
        luaL_getmetatable(Ls, "gwboxrow");
        lua_setmetatable(Ls, -2);
        lua_pushvalue(Ls, env);                     /* l'env garde le tableau en vie */
        lua_setfenv(Ls, -2);
        lua_pushvalue(Ls, -1);
        lua_setfield(Ls, env, "rc");
        return 1;
    }
    if (i >= 1 && i <= a->n && a->len[s] == ROW_NIL) { lua_pushnil(Ls); return 1; }
    box_ovr(Ls, 1);
    lua_rawgeti(Ls, -1, i);
    return 1;
}
API(a_box_newindex)
{
    gwbox_t *a = luaL_checkudata(Ls, 1, "gwbox");
    int i = (int)luaL_checknumber(Ls, 2);
    if (i >= 1 && i <= a->n && a->p != a->n) {    /* motif : la ligne stockee est partagee */
        box_ovr(Ls, 1);
        if (lua_isnil(Ls, 3)) lua_pushboolean(Ls, 0); else lua_pushvalue(Ls, 3);
        lua_rawseti(Ls, -2, i);
        if (a->novr < 65535) a->novr++;
        return 0;
    }
    if (i >= 1 && i <= a->n) a->len[i - 1] = lua_isnil(Ls, 3) ? ROW_NIL : ROW_OVR;
    else if (!lua_isnil(Ls, 3) && i > a->maxo && i < 65536) a->maxo = (uint16_t)i;
    box_ovr(Ls, 1);
    lua_pushvalue(Ls, 3);
    lua_rawseti(Ls, -2, i);
    return 0;
}
API(a_box_len)
{
    gwbox_t *a = luaL_checkudata(Ls, 1, "gwbox");
    int r = 0;
    if (a->maxo) {
        box_ovr(Ls, 1);
        for (int i = a->maxo; i > a->n && !r; i--) { lua_rawgeti(Ls, -1, i); if (!lua_isnil(Ls, -1)) r = i; lua_pop(Ls, 1); }
        lua_pop(Ls, 1);
    }
    if (!r) { r = a->n; while (r > 0 && a->len[(unsigned)(r - 1) % a->p] == ROW_NIL) r--; }
    lua_pushnumber(Ls, r);
    return 1;
}
API(a_row_index)
{
    gwrow_t *r = luaL_checkudata(Ls, 1, "gwboxrow");
    int k = lua_isnumber(Ls, 2) ? (int)lua_tonumber(Ls, 2) : 0;
    if (k >= 1 && k <= r->a->len[r->i]) lua_pushnumber(Ls, k <= r->a->w ? box_get(r->a, r->i * r->a->w + k - 1) : 0);
    else lua_pushnil(Ls);
    return 1;
}
API(a_row_newindex)
{
    gwrow_t *r = luaL_checkudata(Ls, 1, "gwboxrow");
    int k = (int)luaL_checknumber(Ls, 2);
    if (k < 1 || k > r->a->w || !lua_isnumber(Ls, 3)) return 0;   /* hors format : ignore */
    float v = (float)lua_tonumber(Ls, 3);
    lua_getfenv(Ls, 1);
    box_own(Ls, r->a, lua_gettop(Ls));
    lua_pop(Ls, 1);
    box_set(r->a, r->i * r->a->w + k - 1, (int32_t)(v >= 0 ? v + 0.5f : v - 0.5f));
    if (k > r->a->len[r->i]) r->a->len[r->i] = (uint8_t)k;
    return 0;
}
API(a_row_len) { gwrow_t *r = luaL_checkudata(Ls, 1, "gwboxrow"); lua_pushnumber(Ls, r->a->len[r->i]); return 1; }
/* __gwrecal(t) : recalage des zones de tir des versions MP (setupLevel : x1 = floor(x1 - 3.6 + x1/50),
   x2 = ceil(x2 - 3.6 + x1/50), bornes 1 / 359 / 239), fait en C sur le tableau __gwbox : en Lua, ~220 ms
   par niveau (Crime Patrol 2 : saccade a chaque choix du menu). Rend faux si le tableau n'est pas
   un simple __gwbox complet : le script fait alors sa boucle d'origine. */
API(a_gwrecal)
{
    gwbox_t *a = lua_touserdata(Ls, 1);
    if (!a || !lua_getmetatable(Ls, 1)) { lua_pushboolean(Ls, 0); return 1; }
    luaL_getmetatable(Ls, "gwbox");
    int same = lua_rawequal(Ls, -1, -2);
    lua_pop(Ls, 2);
    if (!same || a->maxo || a->novr || a->p != a->n || a->w < 4) { lua_pushboolean(Ls, 0); return 1; }
    for (unsigned s = 0; s < a->n; s++)
        if (a->len[s] < 4 || a->len[s] >= ROW_OVR) { lua_pushboolean(Ls, 0); return 1; }
    lua_getfenv(Ls, 1);
    box_own(Ls, a, lua_gettop(Ls));
    lua_pop(Ls, 1);
    for (unsigned s = 0; s < a->n; s++) {
        unsigned b = s * a->w;
        float x1 = (float)box_get(a, b), x2 = (float)box_get(a, b + 2);
        x1 = floorf((x1 - 3.6f) + x1 / 50.0f);
        x2 = ceilf((x2 - 3.6f) + x1 / 50.0f);
        if (x1 <= 0) x1 = 1;
        if (box_get(a, b + 1) <= 0) box_set(a, b + 1, 1);
        if (x2 >= 360) x2 = 359;
        if (box_get(a, b + 3) >= 240) box_set(a, b + 3, 239);
        box_set(a, b, (int32_t)x1);
        box_set(a, b + 2, (int32_t)x2);
    }
    lua_pushboolean(Ls, 1);
    return 1;
}

/* __gwboxf(chemin) : meme tableau, mais lu dans une entree du paquet (une seule copie
   en memoire, rien a garder en plus) */
API(a_gwboxf)
{
    char np[256];
    gw_norm_path(luaL_checkstring(Ls, 1), np, sizeof(np));
    int e = gwlp_find(np);
    if (e < 0) return luaL_error(Ls, "__gwboxf: %s not found", np);
    gwlp_info_t inf;
    gwlp_info(e, &inf);
    uint8_t hd[6] = { 0 }, *blk = NULL;
    FILE *f = gwlp_file();
    if (inf.comp == 0) {
        fseek(f, inf.off, SEEK_SET);
        if (inf.raw < 4 || fread(hd, 1, 4, f) != 4) return luaL_error(Ls, "__gwboxf : lecture %s", np);
        if ((hd[3] & 0x20) && fread(hd + 4, 1, 2, f) != 2) return luaL_error(Ls, "__gwboxf : lecture %s", np);
    } else {
        blk = gwlp_load_gc(e, NULL);
        if (!blk) return luaL_error(Ls, "not enough memory (%s)", np);
        memcpy(hd, blk, inf.raw < 6 ? inf.raw : 6);
    }
    size_t hl = (hd[3] & 0x20) ? 6 : 4;
    gwbox_t t;
    size_t dsz = box_header(&t, hd, hd + 4);
    if (dsz == (size_t)-1 || inf.raw != hl + t.p + dsz) { if (blk) gw_free(blk); return luaL_error(Ls, "__gwboxf : taille incoherente"); }
    size_t head = (sizeof(gwbox_t) + t.p + 3) & ~(size_t)3;
    /* collecte complete (~200 ms avec un gros tas, Crime Patrol 2 : menus lents) seulement si la place manque */
    if (gw_arena_total() - gw_arena_used() < head + dsz + 96 * 1024) {
        wdog_busy();
        lua_gc(Ls, LUA_GCCOLLECT, 0);               /* les anciennes zones viennent d'etre lachees */
        wdog_busy();
    }
    gwbox_t *a = lua_newuserdata(Ls, head + dsz);
    *a = t; a->owned = 1;
    a->len = (uint8_t *)(a + 1);
    a->v = (uint8_t *)a + head;
    if (blk) { memcpy(a->len, blk + hl, t.p); memcpy(a->v, blk + hl + t.p, dsz); gw_free(blk); }
    else if (fread(a->len, 1, t.p, f) != t.p || fread(a->v, 1, dsz, f) != dsz) return luaL_error(Ls, "__gwboxf : lecture %s", np);
    box_finish(Ls, 0);
    return 1;
}

static void register_gwbox(void)
{
    luaL_newmetatable(L, "gwbox");
    lua_pushcfunction(L, a_box_index);    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, a_box_newindex); lua_setfield(L, -2, "__newindex");
    lua_pushcfunction(L, a_box_len);      lua_setfield(L, -2, "__len");
    lua_pop(L, 1);
    luaL_newmetatable(L, "gwboxrow");
    lua_pushcfunction(L, a_row_index);    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, a_row_newindex); lua_setfield(L, -2, "__newindex");
    lua_pushcfunction(L, a_row_len);      lua_setfield(L, -2, "__len");
    lua_pop(L, 1);
    lua_register(L, "__gwbox", a_gwbox);
    lua_register(L, "__gwboxf", a_gwboxf);
}

static void register_api(void)
{
    register_gwbox();
    static const struct { const char *n; lua_CFunction f; } t[] = {
        {"discSearch", a_discSearch}, {"discSearchBlanking", a_discSearch}, {"discSkipToFrame", a_discSkipToFrame},
        {"discPlay", a_discPlay}, {"discPause", a_discPause}, {"discStop", a_discStop},
        {"discStepForward", a_discStepFwd}, {"discStepBackward", a_discStepBack},
        {"discSkipForward", a_discSkipFwd}, {"discSkipBackward", a_discSkipBack}, {"discSkipBlanking", a_noop},
        {"discGetFrame", a_discGetFrame}, {"discSetFPS", a_discSetFPS}, {"discAudio", a_discAudio},
        {"discGetState", a_discGetState}, {"discChangeSpeed", a_noop}, {"discAudioSuffix", a_noop},
        {"setOverlayResolution", a_setOverlayResolution}, {"overlaySetResolution", a_setOverlayResolution},
        {"setOverlaySize", a_setOverlaySize}, {"setOverlayLinearScale", a_noop}, {"setOverlayOpacity", a_noop},
        {"setOverlayFullAlpha", a_noop}, {"setOverlayOnTop", a_noop},
        {"overlayGetWidth", a_overlayGetWidth}, {"overlayGetHeight", a_overlayGetHeight},
        {"overlayClear", a_overlayClear}, {"overlayPrint", a_overlayPrint}, {"overlayBox", a_overlayBox},
        {"overlaySetMonochrome", a_noop}, {"overlayPlot", a_overlayPlot}, {"overlayLine", a_overlayLine},
        {"overlayCircle", a_overlayCircle}, {"overlayEllipse", a_overlayEllipse},
        {"vldpGetWidth", a_vldpGetWidth}, {"vldpGetHeight", a_vldpGetHeight},
        {"vldpSetVerbose", a_noop}, {"vldpSetMonochrome", a_noop}, {"vldpSetLuma", a_noop}, {"vldpSetBlend", a_noop},
        {"hypseusGetWidth", a_vldpGetWidth}, {"hypseusGetHeight", a_vldpGetHeight},
        {"colorForeground", a_colorForeground}, {"colorBackground", a_noop}, {"drawTransparent", a_noop},
        {"spriteLoad", a_spriteLoad}, {"spriteUnload", a_spriteUnload}, {"spriteDraw", a_spriteDraw},
        {"spriteGetWidth", a_spriteGetWidth}, {"spriteGetHeight", a_spriteGetHeight},
        {"spriteFrameWidth", a_spriteFrameWidth}, {"spriteLoadData", a_spriteLoadData}, {"spriteFrameHeight", a_spriteGetHeight},
        {"spriteQuality", a_noop}, {"spriteBlend", a_noop},
        {"spriteLoadFrames", a_spriteLoadFrames}, {"spriteDrawFrame", a_spriteDrawFrame},
        {"spriteScale", a_spriteScale}, {"spriteRotate", a_spriteRotate}, {"spriteResetColorKey", a_noop},
        {"vldpGetScale", a_vldpGetScale},
        {"fontLoad", a_fontLoad}, {"fontSelect", a_fontSelect}, {"fontQuality", a_fontQuality},
        {"fontPrint", a_fontPrint}, {"fontToSprite", a_fontToSprite}, {"fontUnload", a_fontUnload},
        {"soundLoad", a_soundLoad}, {"soundPlay", a_soundPlay}, {"soundStop", a_soundStop},
        {"soundPause", a_soundPause}, {"soundResume", a_soundResume}, {"soundIsPlaying", a_soundIsPlaying},
        {"soundFullStop", a_soundFullStop}, {"soundUnload", a_noop},
        {"soundGetVolume", a_one}, {"soundSetVolume", a_noop}, {"videoGetVolume", a_one}, {"videoSetVolume", a_noop},
        {"musicLoad", a_soundLoad}, {"musicPlay", a_musicPlay}, {"musicStop", a_musicStop},
        {"musicPause", a_musicPause}, {"musicResume", a_musicResume}, {"musicIsPlaying", a_musicIsPlaying},
        {"musicSetVolume", a_musicSetVolume}, {"musicUnload", a_noop},
        {"singeVersion", a_singeVersion}, {"singeGetScriptPath", a_singeGetScriptPath}, {"singeQuit", a_singeQuit},
        {"singeSetGameName", a_noop}, {"singeWantsCrosshairs", a_true}   /* pas de pistolet optique : le jeu dessine son viseur */,
        {"singeGetPauseFlag", a_false}, {"singeSetPauseFlag", a_noop},
        {"debugPrint", a_debugPrint}, {"keyboardCatchQuit", a_noop}, {"keyboardGetMode", a_zero},
        {"keyboardSetMode", a_noop}, {"keyboardIsDown", a_false},
        {"mouseHowMany", a_one}, {"mouseHowManyReal", a_one}, {"controllerHowMany", a_one},
        {"controllerDoRumble", a_noop}, {"joyMouseEnable", a_noop},
        {"controllerSetPadding", a_noop}, {"controllerGetPadding", a_false}, {"vldpFlash", a_noop},
        {"controllerIsValid", a_false}, {"rewriteStatus", a_noop}, {"vldpGetPixel", a_vldpGetPixel},
        {"vldpGetYUVPixel", a_vldpGetYUVPixel}, {"vldpFocusArea", a_vldpFocusArea}, {"vldpResetFocus", a_vldpResetFocus},
        {"__gwcyc", a_gwcyc}, {"__gwrecal", a_gwrecal},
        {"mainBezelLoaded", a_false}, {"scoreBezelEnable", a_noop}, {"scoreBezelClear", a_noop},
        {"scoreBezelCredits", a_noop}, {"scoreBezelTwinScoreOn", a_noop}, {"scoreBezelScore", a_noop},
        {"scoreBezelLives", a_noop}, {"scoreBezelGetState", a_false},
        {"ratioGetX", a_one}, {"ratioGetY", a_one}, {"getUserString", a_empty}, {"allowSocketCall", a_false},
        {"takeScreenshot", a_noop}, {"srtLoad", a_noop}, {"srtClear", a_noop}, {"srtEnable", a_noop},
        {"srtPosition", a_noop},
        {"dofile", l_dofile}, {"loadfile", l_loadfile},
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) lua_register(L, t[i].n, t[i].f);
}

/* ========================================================================= */
/* Boucle                                                                    */
/* ========================================================================= */
static void call_cb4(const char *fn, int nargs, int a, int b, int c, int d, int *ret);
static void call_cb(const char *fn, int nargs, int a, int b, int *ret)
{
    call_cb4(fn, nargs, a, b, 0, 0, ret);
}
/* garde-fou : un rappel du script qui tourne sans fin ferait redemarrer la console
   (chien de garde) ; on l'arrete avec un message qui nomme la fonction en cours */
static int hook_n;
static void busy_hook(lua_State *Ls, lua_Debug *ar)
{
    (void)ar;
    wdog_busy();                                 /* chargement d'un niveau : plusieurs images de calcul */
    if (++hook_n < 2000) return;                    /* 2000 x 20 000 instructions */
    lua_Debug d;
    const char *nm = "?";
    if (lua_getstack(Ls, 0, &d) && lua_getinfo(Ls, "n", &d) && d.name) nm = d.name;
    luaL_error(Ls, "script bloque (boucle sans fin ?) dans %s, %s", nm, (const char *)singe_last_file);
}
static void call_cb4(const char *fn, int nargs, int a, int b, int c, int d, int *ret)
{
    if (!running) return;
    hook_n = 0;
    lua_sethook(L, busy_hook, LUA_MASKCOUNT, 20000);
    lua_getglobal(L, fn);
    if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return; }
    if (nargs >= 1) lua_pushnumber(L, a);
    if (nargs >= 2) lua_pushnumber(L, b);
    if (nargs >= 3) lua_pushnumber(L, c);
    if (nargs >= 4) lua_pushnumber(L, d);
    if (nargs >= 5) lua_pushnumber(L, 0);       /* onMouseMoved : numero de souris (0) */
    if (lua_pcall(L, nargs, 1, 0)) {
        fail("%s", lua_tostring(L, -1));
        lua_pop(L, 1);
        return;
    }
    if (ret) *ret = lua_isnumber(L, -1) ? (int)lua_tonumber(L, -1) : 0;
    lua_pop(L, 1);
}

/* collectgarbage("collect") des scripts (et du prelude de gwld_tool avant chaque chargement a la demande) :
   une collecte complete coute ~200 ms avec un tas de 250 Ko (Crime Patrol 2 : menus lents). Faite seulement
   quand la place manque ; sinon une etape de la collecte incrementale. */
static int l_collectgarbage(lua_State *Ls)
{
    const char *o = luaL_optstring(Ls, 1, "collect");
    if (!strcmp(o, "collect") && gw_arena_total() - gw_arena_used() > 96 * 1024) {
        lua_gc(Ls, LUA_GCSTEP, 0);
        lua_pushinteger(Ls, 0);
        return 1;
    }
    if (!strcmp(o, "collect")) wdog_busy();
    lua_pushvalue(Ls, lua_upvalueindex(1));
    lua_insert(Ls, 1);
    lua_call(Ls, lua_gettop(Ls) - 1, LUA_MULTRET);
    return lua_gettop(Ls);
}

bool singe_start(void)
{
    err_msg[0] = 0;
    /* 1. compilation des scripts (une seule fois, mise en cache) */
    for (int i = 0; i < gwlp_count(); i++)
        if (gwlp_type(i) == GWLP_SCRIPT && !precompile(i)) {
            if (!err_msg[0]) fail("cannot compile %s", gwlp_name(i));
            return false;
        }
    /* 2. etat Lua principal */
    L = lua_newstate(l_alloc, NULL);
    if (!L) { fail("%s", "not enough memory (Lua)"); return false; }
    lua_gc(L, LUA_GCSETPAUSE, 110);       /* collecte des que le tas grossit de 10 % (200 par defaut) */
    lua_gc(L, LUA_GCSETSTEPMUL, 400);
    gw_lua_open_libs(L);
    register_api();
    lua_getglobal(L, "collectgarbage");
    lua_pushcclosure(L, l_collectgarbage, 1);
    lua_setglobal(L, "collectgarbage");
    /* bibliotheque "random" du Singe 1 (generateur : random.new(graine), g:value(a, b), g:seed(n)) */
    (void)(luaL_loadstring(L,
        "local mt = {__index = {}} "
        "function mt.__index:value(a, b) if a == nil then return math.random() end "
        "if b == nil then return math.random(a) end return math.random(a, b) end "
        "function mt.__index:seed(s) if s then math.randomseed(s) end end "
        "random = {new = function(s) if s then math.randomseed(s) end return setmetatable({}, mt) end}"
        ) || lua_pcall(L, 0, 0, 0));
    set_overlay(320, 240); want_w = 360; want_h = 240;
    running = true;
    if (load_script(L, gwlp_script())) { { char m[160]; snprintf(m, sizeof(m), "loading: %s (peak %u KB)", lua_tostring(L, -1), (unsigned)(gw_arena_peak() / 1024)); fail("%s", m); } return false; }
    if (lua_pcall(L, 0, 0, 0)) { { char m[160]; snprintf(m, sizeof(m), "startup: %s (%u/%u KB, lua %d KB)", lua_tostring(L, -1), (unsigned)(gw_arena_used() / 1024), (unsigned)(gw_arena_peak() / 1024), lua_gc(L, LUA_GCCOUNT, 0)); fail("%s", m); } return false; }
    printf("singe: demarre, memoire %u Ko / %u Ko\n", (unsigned)(gw_arena_used() / 1024), (unsigned)(gw_arena_total() / 1024));
    return running;
}

/* Jeux de tir (Mad Dog, Johnny Rock...) : viseur pilote par la croix.
 * x, y en pixels de l'ecran 320x240 -> coordonnees de l'overlay du jeu. */
/* valeur d'une variable globale numerique du script (ex. offsetDeath), ou def */
double singe_global_number(const char *name, double def)
{
    if (!running) return def;
    lua_getglobal(L, name);
    double v = lua_isnumber(L, -1) ? (double)lua_tonumber(L, -1) : def;
    lua_pop(L, 1);
    return v;
}

/* versions "multijoueur" (Hypseus MP) : un numero de souris par joueur (player1index),
   detente = BUTTON3 */
/* ecran "CHOOSE WHICH PLAYER TO CONTROL" des paquets MP (un seul pistolet) affiche a l'instant :
   il n'attend que START ; main.c laisse A (tir) le valider aussi */
bool singe_choose_player(void)
{
    return running && choose_tick && ticks - choose_tick < 3;
}
bool singe_gun_mp(void)
{
    if (!running) return false;
    lua_getglobal(L, "player1index");
    bool r = lua_type(L, -1) == LUA_TNUMBER;
    lua_pop(L, 1);
    return r;
}

bool singe_wants_mouse(void)
{
    if (!running) return false;
    lua_getglobal(L, "onMouseMoved");
    bool f = lua_isfunction(L, -1);
    lua_pop(L, 1);
    return f;
}

void singe_mouse_move(int x, int y)
{
    static int lx = -1, ly = -1, idle;
    int ox = (int)(x / sx), oy = (int)(y / sy);
    /* immobile : renvoye toutes les 15 images (le jeu ignore la souris tant que le
       joueur 1 n'est pas choisi ; sans cela le viseur resterait en 0,0) */
    if (ox == lx && oy == ly && ++idle < 15) return;
    idle = 0;
    call_cb4("onMouseMoved", 5, ox, oy, lx < 0 ? 0 : ox - lx, ly < 0 ? 0 : oy - ly, NULL);
    lx = ox; ly = oy;
}

void singe_input(int sw, bool pressed)
{
    call_cb(pressed ? "onInputPressed" : "onInputReleased", 2, sw, 0, NULL);
}

static void draw_error(void)
{
    if (!g_fb || !err_msg[0]) return;
    char line[41];
    int y = 40;
    for (const char *p = err_msg; *p && y < 220; y += 12) {
        size_t n = strlen(p) > 40 ? 40 : strlen(p);
        memcpy(line, p, n); line[n] = 0; p += n;
        gw_draw_text(0, y, line, 0xF800);
    }
}

/* Debug par la sonde : la sonde ecrit du Lua dans ld_eval puis incremente ld_eval_seq ;
   au tour suivant le jeu l'execute et met le resultat (tostring) dans ld_eval_out. */
volatile char ld_eval[512] __attribute__((used));
volatile char ld_eval_out[1024] __attribute__((used));
volatile uint32_t ld_eval_seq __attribute__((used)), ld_eval_done __attribute__((used));
static void eval_poll(void)
{
    if (ld_eval_seq == ld_eval_done || !running) return;
    char code[512];
    memcpy(code, (const char *)ld_eval, sizeof(code));
    code[sizeof(code) - 1] = 0;
    const char *r;
    if (luaL_loadstring(L, code) || lua_pcall(L, 0, 1, 0)) r = lua_tostring(L, -1);
    else { lua_getglobal(L, "tostring"); lua_insert(L, -2); lua_call(L, 1, 1); r = lua_tostring(L, -1); }
    strncpy((char *)ld_eval_out, r ? r : "(nil)", sizeof(ld_eval_out) - 1);
    lua_pop(L, 1);
    ld_eval_done = ld_eval_seq;
}

void singe_frame(uint16_t *fb, bool draw)
{
    eval_poll();
    if (ovl_w != want_w || ovl_h != want_h) set_overlay(want_w, want_h);   /* repaint d'Hypseus */
    /* Le disque avance de 29,97/24 = 1,25 image par tour : un numero sur 4 est saute.
       Des scripts attendent une image exacte (Mad Dog MP : "if currentFrame == 41626") :
       on leur fait voir l'image sautee par un tour supplementaire, sans dessin. */
    static float last_pos = -1;
    int ret = 1;
    static int8_t dbl = -1;   /* voir plus bas (Freedom Fighter) */
    if (dbl < 0) { const char *sc = gwlp_script(); dbl = sc && (strstr(sc, "freedomfighter") || strstr(sc, "timetraveler")) ? 1 : 0; }
    float step = disc_fps / 24.0f;
    /* Captain Power : le script suit la couleur sous le viseur image par image (il remet tout a zero si
       currentFrame ne vaut pas la precedente + 1) -> un appel sans dessin pour chaque image sautee. */
    static int8_t cpw = -1;
    if (cpw < 0) { const char *sc = gwlp_script(); cpw = sc && (strstr(sc, "cpower") || strstr(sc, "captainpower")) ? 1 : 0; }
    if (cpw && disc_play && last_pos >= 0 && (int)disc_pos > (int)last_pos + 1 && (int)disc_pos - (int)last_pos <= 4) {
        float saved = disc_pos;
        for (int k = (int)last_pos + 1; k < (int)saved; k++) {
            disc_pos = (float)k; g_fb = NULL;
            call_cb("onOverlayUpdate", 0, 0, 0, &ret);
            if ((int)disc_pos != k || !disc_play) { saved = -1; break; }    /* le script a cherche */
        }
        if (saved >= 0) disc_pos = saved;
    } else
    if (disc_play && last_pos >= 0 && (int)disc_pos == (int)last_pos + 2 &&
        disc_pos - last_pos > step - 0.01f && disc_pos - last_pos < step + 0.01f) {
        float saved = disc_pos;
        disc_pos = (float)((int)last_pos + 1);
        g_fb = NULL;
        call_cb("onOverlayUpdate", 0, 0, 0, &ret);
        if (dbl && disc_pos == (float)((int)last_pos + 1)) call_cb("onOverlayUpdate", 0, 0, 0, &ret);
        if (disc_pos == (float)((int)last_pos + 1) && disc_play) disc_pos = saved;   /* sinon : le script a cherche */
    }
    /* Hypseus appelle onOverlayUpdate ~2 fois par image du disque : Freedom Fighter attend la fin d'un clip
       de mort par "currentFrame == iFrameEnd" dans DEUX etats successifs (lvlPlayDeath puis branch07) ;
       vue une seule fois, la 2e attente ne finissait jamais et la video deroulait tous les clips de mort
       ("le personnage enchaine les morts"). Pour ce jeu : un tour de plus sans dessin, meme image.
       Time Traveler (meme auteur) : fin de scene -> lvlEnd -> lvlSetup -> saut = 3 tours ; le clip de mort qui suit
       sur le disque (tete de mort, niveau 1870) s'affichait un instant apres une action reussie. */
    if (dbl && running) { g_fb = NULL; call_cb("onOverlayUpdate", 0, 0, 0, &ret); }
    g_fb = draw ? fb : NULL;
    if (draw && fb) {
        if (vsnap) {        /* image du disque telle quelle (avant zoom et superposition) */
            for (int y = 0; y < VS_H; y++) {
                const uint16_t *i = fb + (y * 2) * SCR_W;
                uint16_t *o = vsnap + y * VS_W;
                for (int x = 0; x < VS_W; x++) o[x] = i[x * 2];
            }
            vsnap_ok = true;
        }
        if (focus_on) focus_zoom(fb);
    }
    if (running) { singe_dbg[3] = lua_gc(L, LUA_GCCOUNT, 0); singe_dbg[4] = (int32_t)glyph_bytes; singe_dbg[5] = (int32_t)(gw_arena_used() / 1024); singe_dbg[6] = (int32_t)disc_pos; }
    call_cb("onOverlayUpdate", 0, 0, 0, &ret);
    last_pos = disc_pos;
    draw_error();
    g_fb = NULL;
}

void singe_advance(void)
{
    ticks++;
    /* images inactives liberees seulement si la place manque : sinon chaque retour au menu les
       redecompressait (Crime Patrol 2 : ~230 ms a chaque passage dans le menu) */
    if (!(ticks % 24) && gw_arena_total() - gw_arena_used() < 128 * 1024) spr_pal_evict(SPR_IDLE_TICKS);
    /* place juste (Dragon's Lair / Space Ace Enhanced, FrameworkKimmy : ~320 Ko de Lua vivant) : la
       collecte incrementale (pause 110) laissait ~30 Ko de dechets s'accumuler et une allocation de
       Lua finissait par echouer ("not enough memory"). Etapes de collecte en plus, a chaque image. */
    if (running && L) {
        size_t fr = gw_arena_total() - gw_arena_used();
        if (fr < 80 * 1024) lua_gc(L, LUA_GCSTEP, fr < 32 * 1024 ? 64 : 16);
    }
    if (disc_play && !disc_seeked) disc_pos += disc_fps / 24.0f;
    disc_seeked = false;
}

int32_t     singe_disc_frame(void)     { return (int32_t)disc_pos; }
bool        singe_video_audio_on(void) { return (aud_l || aud_r) && disc_play; }
bool        singe_running(void)        { return running; }
bool        singe_quit_requested(void) { return quit_req; }
const char *singe_error(void)          { return err_msg; }
