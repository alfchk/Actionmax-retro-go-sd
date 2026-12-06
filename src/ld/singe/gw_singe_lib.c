/*
 * gw_singe_lib.c : support du moteur Singe pour le core laserdisc.
 *   - memoire : TLSF sur toute la RAM restante (RAM_EMU + AHB + DTCM)
 *   - mathematiques manquantes (gwm_*)
 *   - paquet .gwlp : repertoire, lecture, decompression LZMA
 *   - bibliotheques Lua adaptees : math, os, io, require, lfs
 */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "gw_singe.h"
/* mesures : temps passe dans les fichiers de sauvegarde (lu par la sonde, voir main.c) */
unsigned int common_emu_get_dwt_cycles(void);
extern volatile uint32_t ld_prof_fs_cyc;
#define FS_T0 uint32_t fs_t0_ = common_emu_get_dwt_cycles()
#define FS_T1 (ld_prof_fs_cyc += common_emu_get_dwt_cycles() - fs_t0_)
#include "tlsf.h"
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"

/* ========================================================================= */
/* Memoire                                                                   */
/* ========================================================================= */
static tlsf_t g_tlsf = NULL;
static size_t g_arena_total = 0;

void gw_arena_init(void *mem, size_t bytes)
{
    g_tlsf = tlsf_create_with_pool(mem, bytes);
    g_arena_total = bytes;
}

void gw_arena_add(void *mem, size_t bytes)
{
    if (g_tlsf && mem && bytes > 4096) {
        tlsf_add_pool(g_tlsf, mem, bytes);
        g_arena_total += bytes;
    }
}

size_t gw_arena_total(void) { return g_arena_total; }

static size_t g_used = 0, g_peak = 0, g_wpeak = 0;   /* g_wpeak : pic depuis gw_arena_wpeak_reset() */
extern bool (*singe_lowmem_hook)(void);
void *gw_malloc(size_t n)
{
    void *p = g_tlsf ? tlsf_malloc(g_tlsf, n) : NULL;
    while (!p && g_tlsf && singe_lowmem_hook && singe_lowmem_hook()) p = tlsf_malloc(g_tlsf, n);   /* index video dense rendu, cran par cran */
    if (p) { g_used += tlsf_block_size(p); if (g_used > g_peak) g_peak = g_used; if (g_used > g_wpeak) g_wpeak = g_used; }
    return p;
}
void gw_free(void *p)
{
    if (!p) return;
    g_used -= tlsf_block_size(p);
    tlsf_free(g_tlsf, p);
}
void *gw_realloc(void *p, size_t n)
{
    size_t old = p ? tlsf_block_size(p) : 0;
    void *q = tlsf_realloc(g_tlsf, p, n);
    if (q || n == 0) {
        g_used -= old;
        if (q) g_used += tlsf_block_size(q);
        if (g_used > g_peak) g_peak = g_used;
        if (g_used > g_wpeak) g_wpeak = g_used;
    }
    return q;
}
size_t gw_arena_used(void) { return g_used; }
size_t gw_arena_peak(void) { return g_peak; }
size_t gw_arena_wpeak(void) { return g_wpeak; }
void gw_arena_wpeak_reset(void) { g_wpeak = g_used; }

/* ========================================================================= */
/* Mathematiques                                                             */
/* ========================================================================= */
#undef floor
#undef ceil
#undef fmod
#undef sqrt
#undef fabs
float  cosf(float);
float  sqrtf(float);
double pow(double, double);
double log10(double);

double gwm_fabs(double x)  { return x < 0 ? -x : x; }
double gwm_floor(double x)
{
    if (x >= 4503599627370496.0 || x <= -4503599627370496.0 || x != x) return x;
    long long t = (long long)x;
    if ((double)t > x) t--;
    return (double)t;
}
double gwm_ceil(double x)  { double f = gwm_floor(x); return f == x ? f : f + 1.0; }
double gwm_fmod(double a, double b)
{
    if (b == 0) return 0;
    double q = a / b;
    q = q < 0 ? -gwm_floor(-q) : gwm_floor(q);          /* troncature */
    return a - q * b;
}
double gwm_sqrt(double x)  { return x <= 0 ? 0 : (double)sqrtf((float)x); }
#define GW_PI 3.14159265358979323846
double gwm_cos(double x)   { return (double)cosf((float)x); }
double gwm_sin(double x)   { return (double)cosf((float)(x - GW_PI / 2)); }
double gwm_tan(double x)   { double c = gwm_cos(x); return c == 0 ? 1e30 : gwm_sin(x) / c; }
double gwm_atan(double x)
{
    /* reduction + approximation rationnelle (erreur < 1e-5) */
    int inv = 0, neg = 0;
    if (x < 0) { x = -x; neg = 1; }
    if (x > 1) { x = 1 / x; inv = 1; }
    double x2 = x * x;
    double r = x * (0.99997726 + x2 * (-0.33262347 + x2 * (0.19354346 + x2 * (-0.11643287 + x2 * (0.05265332 - x2 * 0.01172120)))));
    if (inv) r = GW_PI / 2 - r;
    return neg ? -r : r;
}
double gwm_atan2(double y, double x)
{
    if (x > 0) return gwm_atan(y / x);
    if (x < 0) return gwm_atan(y / x) + (y >= 0 ? GW_PI : -GW_PI);
    return y > 0 ? GW_PI / 2 : (y < 0 ? -GW_PI / 2 : 0);
}
double gwm_acos(double x)  { if (x >= 1) return 0; if (x <= -1) return GW_PI; return gwm_atan2(gwm_sqrt(1 - x * x), x); }
double gwm_exp(double x)   { return pow(2.718281828459045, x); }
double gwm_log(double x)   { return x <= 0 ? -1e30 : log10(x) * 2.302585092994046; }

/* putchar : le compilateur transforme printf("\n") en putchar(), absent de
   l'ABI des cores. Format volatile pour qu'il ne le retransforme pas ici. */
int putchar(int c)
{
    static const char *volatile fmt = "%c";
    printf(fmt, c);
    return c;
}

/* Nombre -> texte, equivalent de "%.7g" sans printf flottant */
void gw_num2str(char *out, double n)
{
    if (n != n) { strcpy(out, "nan"); return; }
    if (n > 3.4e38) { strcpy(out, "inf"); return; }
    if (n < -3.4e38) { strcpy(out, "-inf"); return; }
    char *o = out;
    if (n < 0) { *o++ = '-'; n = -n; }
    if (n == 0) { strcpy(o, "0"); return; }
    /* entier exact : affichage direct */
    if (n < 2147483647.0 && n == gwm_floor(n)) { sprintf(o, "%ld", (long)n); return; }
    /* exposant decimal */
    int e = 0;
    double m = n;
    while (m >= 10.0) { m /= 10.0; e++; }
    while (m < 1.0) { m *= 10.0; e--; }
    /* 7 chiffres significatifs, arrondis */
    long digits = (long)(m * 1000000.0 + 0.5);
    if (digits >= 10000000) { digits /= 10; e++; }
    char d[8];
    for (int i = 6; i >= 0; i--) { d[i] = (char)('0' + digits % 10); digits /= 10; }
    int nd = 7;
    while (nd > 1 && d[nd - 1] == '0') nd--;      /* zeros inutiles */
    if (e >= -4 && e < 7) {
        if (e >= 0) {
            for (int i = 0; i <= e; i++) *o++ = i < nd ? d[i] : '0';
            if (nd > e + 1) { *o++ = '.'; for (int i = e + 1; i < nd; i++) *o++ = d[i]; }
        } else {
            *o++ = '0'; *o++ = '.';
            for (int i = 0; i < -e - 1; i++) *o++ = '0';
            for (int i = 0; i < nd; i++) *o++ = d[i];
        }
        *o = 0;
    } else {
        *o++ = d[0];
        if (nd > 1) { *o++ = '.'; for (int i = 1; i < nd; i++) *o++ = d[i]; }
        sprintf(o, "e%c%02d", e < 0 ? '-' : '+', e < 0 ? -e : e);
    }
}

/* ========================================================================= */
/* Paquet .gwlp                                                              */
/* ========================================================================= */
typedef struct {
    uint32_t hash, off, stored, raw, extra;
    uint16_t w, h, sw, sh;
    uint16_t name;          /* position du nom dans g_names */
    uint8_t  type, comp;
} pk_ent_t;

static FILE     *pk_f = NULL;
static pk_ent_t *pk_ents = NULL;
static char     *pk_names = NULL;
static int       pk_n = 0;
static uint32_t  pk_kind = 0;
static char      pk_id[32], pk_script[64];

uint32_t gw_hash(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; }
    return h;
}

/* minuscules, "/" seul separateur, "./" et ".." resolus */
void gw_norm_path(const char *in, char *out, size_t outsz)
{
    char tmp[256];
    size_t n = 0;
    for (const char *p = in; *p && n + 1 < sizeof(tmp); p++) {
        char c = *p == '\\' ? '/' : *p;
        if (c >= 'A' && c <= 'Z') c += 32;
        if (c == '/' && n > 0 && tmp[n - 1] == '/') continue;
        tmp[n++] = c;
    }
    tmp[n] = 0;
    /* resolution segment par segment */
    char *segs[32]; int ns = 0;
    char *s = tmp;
    while (s && *s) {
        char *e = strchr(s, '/');
        if (e) *e = 0;
        if (!strcmp(s, "..")) { if (ns) ns--; }
        else if (*s && strcmp(s, ".")) { if (ns < 32) segs[ns++] = s; }
        s = e ? e + 1 : NULL;
    }
    size_t o = 0;
    for (int i = 0; i < ns && o + 1 < outsz; i++) {
        size_t l = strlen(segs[i]);
        if (i) out[o++] = '/';
        if (o + l >= outsz) l = outsz - o - 1;
        memcpy(out + o, segs[i], l); o += l;
    }
    out[o] = 0;
}

static char pk_path[256];
/* veille : le firmware demonte la carte SD -> fermer avant, rouvrir au reveil */
void gwlp_suspend(void) { if (pk_f) { fclose(pk_f); pk_f = NULL; } }
void gwlp_resume(void)  { if (!pk_f && pk_path[0]) pk_f = fopen(pk_path, "rb"); }

bool gwlp_open(const char *path)
{
    unsigned char hdr[128];
    strncpy(pk_path, path, sizeof(pk_path) - 1); pk_path[sizeof(pk_path) - 1] = 0;
    pk_f = fopen(path, "rb");
    if (!pk_f) return false;
    if (fread(hdr, 1, 128, pk_f) != 128 || memcmp(hdr, "GWLP", 4)) goto fail;
    uint32_t ver, n, doff;
    memcpy(&ver, hdr + 4, 4); memcpy(&pk_kind, hdr + 8, 4); memcpy(&n, hdr + 12, 4); memcpy(&doff, hdr + 16, 4);
    if (ver != 1 || n == 0 || n > 4096) goto fail;
    memcpy(pk_id, hdr + 32, 31); pk_id[31] = 0;
    memcpy(pk_script, hdr + 64, 63); pk_script[63] = 0;
    /* place des noms mesuree d'abord : les paquets "FrameworkKimmy" (DLe, SAe) ont des chemins
       longs (singe/frameworkkimmy/overlay/...) ; l'ancienne estimation de 48 octets par nom
       debordait -> paquet refuse -> le jeu se jouait comme un simple film */
    size_t names_sz = 64;
    fseek(pk_f, doff, SEEK_SET);
    for (uint32_t i = 0; i < n; i++) {
        unsigned char e[128];
        if (fread(e, 1, 128, pk_f) != 128) goto fail;
        e[95] = 0;
        names_sz += strlen((char *)e) + 1;
    }
    if (names_sz > 65535) goto fail;                   /* d->name est sur 16 bits */
    if (pk_ents) { gw_free(pk_ents); pk_ents = NULL; }
    if (pk_names) { gw_free(pk_names); pk_names = NULL; }
    pk_ents = gw_malloc(n * sizeof(pk_ent_t));
    pk_names = gw_malloc(names_sz);
    if (!pk_ents || !pk_names) goto fail;
    fseek(pk_f, doff, SEEK_SET);
    size_t np = 0;
    for (uint32_t i = 0; i < n; i++) {
        unsigned char e[128];
        if (fread(e, 1, 128, pk_f) != 128) goto fail;
        pk_ent_t *d = &pk_ents[i];
        e[95] = 0;
        size_t l = strlen((char *)e);
        if (np + l + 1 > names_sz) goto fail;
        memcpy(pk_names + np, e, l + 1);
        d->name = (uint16_t)np; np += l + 1;
        d->hash = gw_hash((char *)e);
        d->type = e[96]; d->comp = e[97];
        memcpy(&d->off, e + 100, 4); memcpy(&d->stored, e + 104, 4); memcpy(&d->raw, e + 108, 4);
        memcpy(&d->w, e + 112, 2); memcpy(&d->h, e + 114, 2); memcpy(&d->sw, e + 116, 2); memcpy(&d->sh, e + 118, 2);
        memcpy(&d->extra, e + 120, 4);
    }
    pk_n = (int)n;
    return true;
fail:
    fclose(pk_f); pk_f = NULL;
    return false;
}

uint32_t    gwlp_kind(void)   { return pk_kind; }
const char *gwlp_id(void)     { return pk_id; }
const char *gwlp_script(void) { return pk_script; }
FILE       *gwlp_file(void)   { return pk_f; }
int         gwlp_count(void)  { return pk_n; }
const char *gwlp_name(int i)  { return pk_names + pk_ents[i].name; }
int         gwlp_type(int i)  { return pk_ents[i].type; }

int gwlp_find(const char *path)
{
    char np[256];
    gw_norm_path(path, np, sizeof(np));
    uint32_t h = gw_hash(np);
    for (int i = 0; i < pk_n; i++)
        if (pk_ents[i].hash == h && !strcmp(pk_names + pk_ents[i].name, np)) return i;
    return -1;
}

void gwlp_info(int i, gwlp_info_t *o)
{
    const pk_ent_t *d = &pk_ents[i];
    o->type = d->type; o->raw = d->raw; o->w = d->w; o->h = d->h; o->sw = d->sw; o->sh = d->sh;
    o->extra = d->extra; o->off = d->off; o->stored = d->stored; o->comp = d->comp;
}

size_t lzma_inflate(uint8_t *dst, size_t dst_size, const uint8_t *src, size_t src_size);

/* Lit et decompresse une entree. Retourne un bloc gw_malloc (raw+1 octets, 0 final). */
uint8_t *gwlp_load(int i, uint32_t *out_size)
{
    const pk_ent_t *d = &pk_ents[i];
    uint8_t *dst = gw_malloc(d->raw + 1);
    if (!dst) return NULL;
    if (d->comp == 0) {
        fseek(pk_f, d->off, SEEK_SET);
        if (fread(dst, 1, d->raw, pk_f) != d->raw) { gw_free(dst); return NULL; }
    } else {
        uint8_t *src = gw_malloc(d->stored);
        if (!src) { gw_free(dst); return NULL; }
        fseek(pk_f, d->off, SEEK_SET);
        if (fread(src, 1, d->stored, pk_f) != d->stored) { gw_free(src); gw_free(dst); return NULL; }
        size_t n = lzma_inflate(dst, d->raw, src, d->stored);
        gw_free(src);
        if (n < d->raw) { gw_free(dst); return NULL; }
    }
    dst[d->raw] = 0;
    if (out_size) *out_size = d->raw;
    return dst;
}

/* ========================================================================= */
/* Fichiers du jeu : sauvegardes dans /data/laserdisc/<id>/                  */
/* ========================================================================= */
#ifndef GW_SAVE_ROOT
#define GW_SAVE_ROOT "/data/laserdisc"
#endif
bool gw_mkdir(const char *path);

static void save_path(const char *vpath, char *out, size_t n)
{
    char np[256], flat[200];
    gw_norm_path(vpath, np, sizeof(np));
    /* on retire "singe/<id>/" puis on aplatit le reste */
    const char *rel = np;
    if (!strncmp(rel, "singe/", 6)) {
        rel += 6;
        const char *sl = strchr(rel, '/');
        if (sl) rel = sl + 1;
    }
    size_t k = 0;
    for (; *rel && k + 1 < sizeof(flat); rel++) flat[k++] = *rel == '/' ? '_' : *rel;
    flat[k] = 0;
    snprintf(out, n, "%s/%s/%s", GW_SAVE_ROOT, pk_id, flat);
}

static FILE *gw_game_fopen_raw(const char *vpath, const char *mode);
/* Framework Singe (Time Gal) : dip_PlayStyle 1/2/3 = scenes au hasard / par paliers / carte ; l'utilisateur veut
   l'ordre normal -> 0 dans la copie de sauvegarde du reglage (creee depuis le paquet si absente) */
static void playstyle_fix(const char *vpath, const char *sp)
{
    char buf[1024];
    size_t n = 0;
    FILE *f = gw_fopen_spare(sp, "rb");
    if (f) { n = fread(buf, 1, sizeof(buf) - 1, f); fclose(f); }
    else {
        int e = gwlp_find(vpath);
        if (e < 0) return;
        uint32_t sz; uint8_t *d = gwlp_load(e, &sz);
        if (!d) return;
        n = sz < sizeof(buf) - 1 ? sz : sizeof(buf) - 1;
        memcpy(buf, d, n); gw_free(d);
        if (sz >= sizeof(buf) - 1) return;
    }
    buf[n] = 0;
    char *p = strstr(buf, "dip_PlayStyle = ");
    if (!p || p[16] == '0' || p[16] < '1' || p[16] > '3') { if (!f) { FILE *w = gw_fopen_spare(sp, "wb"); if (w) { fwrite(buf, 1, n, w); fclose(w); } } return; }
    p[16] = '0';
    FILE *w = gw_fopen_spare(sp, "wb");
    if (w) { fwrite(buf, 1, n, w); fclose(w); }
}
FILE *gw_game_fopen(const char *vpath, const char *mode)
{
    FS_T0;
    FILE *f = gw_game_fopen_raw(vpath, mode);
    FS_T1;
    return f;
}
static FILE *gw_game_fopen_raw(const char *vpath, const char *mode)
{
    char sp[300];
    static bool dir_done = false;
    if (!dir_done) {
        char d[128];
        gw_mkdir(GW_SAVE_ROOT);
        snprintf(d, sizeof(d), "%s/%s", GW_SAVE_ROOT, pk_id);
        gw_mkdir(d);
        dir_done = true;
    }
    save_path(vpath, sp, sizeof(sp));
    if (mode[0] == 'r') {
        size_t vl = strlen(vpath);
        if (vl >= 8 && !strcmp(vpath + vl - 8, "game.cfg")) playstyle_fix(vpath, sp);
        FILE *f = gw_fopen_spare(sp, mode);
        if (f) return f;
        int e = gwlp_find(vpath);
        if (e < 0) return NULL;
        /* premiere lecture : on recopie le fichier du paquet dans les sauvegardes */
        uint32_t sz;
        uint8_t *buf = gwlp_load(e, &sz);
        if (!buf) return NULL;
        FILE *w = gw_fopen_spare(sp, "wb");
        if (w) { fwrite(buf, 1, sz, w); fclose(w); }
        gw_free(buf);
        return gw_fopen_spare(sp, mode);
    }
    return gw_fopen_spare(sp, mode);
}

/* ========================================================================= */
/* Bibliotheques Lua adaptees                                                */
/* ========================================================================= */
extern double gw_singe_clock(void);

/* ---- math ---- */
static uint32_t rng_state = 0x12345678u;
static uint32_t rng_next(void)
{
    rng_state ^= rng_state << 13; rng_state ^= rng_state >> 17; rng_state ^= rng_state << 5;
    return rng_state;
}
static int m_abs(lua_State *L)   { lua_pushnumber(L, gwm_fabs(luaL_checknumber(L, 1))); return 1; }
static int m_floor(lua_State *L) { lua_pushnumber(L, gwm_floor(luaL_checknumber(L, 1))); return 1; }
static int m_ceil(lua_State *L)  { lua_pushnumber(L, gwm_ceil(luaL_checknumber(L, 1))); return 1; }
static int m_sqrt(lua_State *L)  { lua_pushnumber(L, gwm_sqrt(luaL_checknumber(L, 1))); return 1; }
static int m_sin(lua_State *L)   { lua_pushnumber(L, gwm_sin(luaL_checknumber(L, 1))); return 1; }
static int m_cos(lua_State *L)   { lua_pushnumber(L, gwm_cos(luaL_checknumber(L, 1))); return 1; }
static int m_tan(lua_State *L)   { lua_pushnumber(L, gwm_tan(luaL_checknumber(L, 1))); return 1; }
static int m_atan(lua_State *L)  { lua_pushnumber(L, gwm_atan(luaL_checknumber(L, 1))); return 1; }
static int m_atan2(lua_State *L) { lua_pushnumber(L, gwm_atan2(luaL_checknumber(L, 1), luaL_checknumber(L, 2))); return 1; }
static int m_acos(lua_State *L)  { lua_pushnumber(L, gwm_acos(luaL_checknumber(L, 1))); return 1; }
static int m_asin(lua_State *L)  { lua_pushnumber(L, GW_PI / 2 - gwm_acos(luaL_checknumber(L, 1))); return 1; }
static int m_exp(lua_State *L)   { lua_pushnumber(L, gwm_exp(luaL_checknumber(L, 1))); return 1; }
static int m_log(lua_State *L)   { lua_pushnumber(L, gwm_log(luaL_checknumber(L, 1))); return 1; }
static int m_log10(lua_State *L) { lua_pushnumber(L, log10(luaL_checknumber(L, 1))); return 1; }
static int m_pow(lua_State *L)   { lua_pushnumber(L, pow(luaL_checknumber(L, 1), luaL_checknumber(L, 2))); return 1; }
static int m_fmod(lua_State *L)  { lua_pushnumber(L, gwm_fmod(luaL_checknumber(L, 1), luaL_checknumber(L, 2))); return 1; }
static int m_modf(lua_State *L)
{
    double x = luaL_checknumber(L, 1);
    double ip = x < 0 ? -gwm_floor(-x) : gwm_floor(x);
    lua_pushnumber(L, ip); lua_pushnumber(L, x - ip); return 2;
}
static int m_deg(lua_State *L)   { lua_pushnumber(L, luaL_checknumber(L, 1) * (180.0 / GW_PI)); return 1; }
static int m_rad(lua_State *L)   { lua_pushnumber(L, luaL_checknumber(L, 1) * (GW_PI / 180.0)); return 1; }
static int m_minmax(lua_State *L, int ismax)
{
    int n = lua_gettop(L);
    lua_Number r = luaL_checknumber(L, 1);
    for (int i = 2; i <= n; i++) {
        lua_Number v = luaL_checknumber(L, i);
        if (ismax ? v > r : v < r) r = v;
    }
    lua_pushnumber(L, r); return 1;
}
static int m_min(lua_State *L) { return m_minmax(L, 0); }
static int m_max(lua_State *L) { return m_minmax(L, 1); }
static int m_random(lua_State *L)
{
    double r = (rng_next() >> 8) / 16777216.0;      /* [0,1) */
    switch (lua_gettop(L)) {
    case 0: lua_pushnumber(L, r); break;
    case 1: { int u = luaL_checkint(L, 1); luaL_argcheck(L, 1 <= u, 1, "interval is empty");
              lua_pushnumber(L, (int)(r * u) + 1); break; }
    default: { int l = luaL_checkint(L, 1), u = luaL_checkint(L, 2);
               luaL_argcheck(L, l <= u, 2, "interval is empty");
               lua_pushnumber(L, (int)(r * (u - l + 1)) + l); break; }
    }
    return 1;
}
static int m_randomseed(lua_State *L)
{
    uint32_t s = (uint32_t)luaL_checkint(L, 1);
    rng_state = s ? s : 0x12345678u;
    for (int i = 0; i < 8; i++) rng_next();
    return 0;
}
static const luaL_Reg mathlib[] = {
    {"abs", m_abs}, {"acos", m_acos}, {"asin", m_asin}, {"atan2", m_atan2}, {"atan", m_atan},
    {"ceil", m_ceil}, {"cos", m_cos}, {"deg", m_deg}, {"exp", m_exp}, {"floor", m_floor},
    {"fmod", m_fmod}, {"log10", m_log10}, {"log", m_log}, {"max", m_max}, {"min", m_min},
    {"modf", m_modf}, {"pow", m_pow}, {"rad", m_rad}, {"sin", m_sin}, {"sqrt", m_sqrt},
    {"tan", m_tan}, {"random", m_random}, {"randomseed", m_randomseed}, {"mod", m_fmod},
    {NULL, NULL}
};

/* ---- os ---- */
static int os_clock(lua_State *L)    { lua_pushnumber(L, gw_singe_clock()); return 1; }
static int os_time(lua_State *L)     { lua_pushnumber(L, (lua_Number)time(NULL)); return 1; }
static int os_difftime(lua_State *L) { lua_pushnumber(L, luaL_checknumber(L, 1) - luaL_optnumber(L, 2, 0)); return 1; }
static int os_date(lua_State *L)     { lua_pushstring(L, ""); return 1; }
static int os_noop(lua_State *L)     { (void)L; return 0; }
static const luaL_Reg oslib[] = {
    {"clock", os_clock}, {"time", os_time}, {"difftime", os_difftime}, {"date", os_date},
    {"exit", os_noop}, {"remove", os_noop}, {"rename", os_noop},
    {NULL, NULL}
};

/* ---- io (fichiers du jeu, rediriges vers /data/laserdisc/<id>/) ---- */
#define IO_MT "GW_FILE"
#define IO_KEY_OUT "GW_IO_OUT"
typedef struct { FILE *f; } lfile_t;
static FILE *io_in = NULL, *io_out = NULL;

static FILE *tofile(lua_State *L, int i)
{
    lfile_t *p = (lfile_t *)luaL_checkudata(L, i, IO_MT);
    if (!p->f) luaL_error(L, "attempt to use a closed file");
    return p->f;
}
static int push_file(lua_State *L, FILE *f)
{
    lfile_t *p = (lfile_t *)lua_newuserdata(L, sizeof(lfile_t));
    p->f = f;
    luaL_getmetatable(L, IO_MT);
    lua_setmetatable(L, -2);
    return 1;
}
static int io_open(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    const char *mode = luaL_optstring(L, 2, "r");
    FILE *f = gw_game_fopen(path, mode);
    if (!f) { printf("io.open echec : %s (%s)\n", path, mode); lua_pushnil(L); lua_pushfstring(L, "%s: cannot open", path); return 2; }
    return push_file(L, f);
}
static int f_close(lua_State *L)
{
    lfile_t *p = (lfile_t *)luaL_checkudata(L, 1, IO_MT);
    if (p->f) {
        if (p->f == io_in) io_in = NULL;
        if (p->f == io_out) io_out = NULL;
        FS_T0;
        fclose(p->f); p->f = NULL;
        FS_T1;
    }
    lua_pushboolean(L, 1); return 1;
}
static int io_close(lua_State *L)
{
    if (lua_isnone(L, 1)) lua_getfield(L, LUA_REGISTRYINDEX, IO_KEY_OUT);
    return f_close(L);
}
static int f_gc(lua_State *L)
{
    lfile_t *p = (lfile_t *)luaL_checkudata(L, 1, IO_MT);
    if (p->f && p->f != io_in && p->f != io_out) { fclose(p->f); p->f = NULL; }
    return 0;
}
static int read_line(lua_State *L, FILE *f)
{
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    int c, any = 0;
    while ((c = fgetc(f)) != EOF) {
        any = 1;
        if (c == '\n') break;
        if (c != '\r') luaL_addchar(&b, (char)c);
    }
    luaL_pushresult(&b);
    if (!any) { lua_pop(L, 1); return 0; }
    return 1;
}
static int read_all(lua_State *L, FILE *f)
{
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    char tmp[256];
    size_t n;
    while ((n = fread(tmp, 1, sizeof(tmp), f)) > 0) luaL_addlstring(&b, tmp, n);
    luaL_pushresult(&b);
    return 1;
}
static int read_number(lua_State *L, FILE *f)
{
    char tmp[64]; int k = 0, c;
    do { c = fgetc(f); } while (c != EOF && (c == ' ' || c == '\t' || c == '\n' || c == '\r'));
    while (c != EOF && k < 63 && (gwc_isdigit(c) || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E')) {
        tmp[k++] = (char)c; c = fgetc(f);
    }
    tmp[k] = 0;
    if (!k) return 0;
    lua_pushnumber(L, (lua_Number)strtod(tmp, NULL));
    return 1;
}
static int g_read(lua_State *L, FILE *f, int first)
{
    int n = lua_gettop(L) - first + 1, ok = 1, i;
    if (!f) { lua_pushnil(L); return 1; }
    if (n <= 0) return read_line(L, f) ? 1 : (lua_pushnil(L), 1);
    for (i = first; i < first + n && ok; i++) {
        if (lua_type(L, i) == LUA_TNUMBER) {
            size_t want = (size_t)lua_tointeger(L, i);
            luaL_Buffer b; luaL_buffinit(L, &b);
            char *p = luaL_prepbuffer(&b);
            size_t got = fread(p, 1, want < LUAL_BUFFERSIZE ? want : LUAL_BUFFERSIZE, f);
            luaL_addsize(&b, got); luaL_pushresult(&b);
            ok = got > 0 || want == 0;
        } else {
            const char *fmt = luaL_checkstring(L, i);
            if (fmt[0] == '*') fmt++;
            if (fmt[0] == 'l') ok = read_line(L, f);
            else if (fmt[0] == 'a') ok = read_all(L, f);
            else if (fmt[0] == 'n') ok = read_number(L, f);
            else return luaL_argerror(L, i, "invalid format");
        }
    }
    if (!ok) { lua_pushnil(L); }
    return i - first;
}
static int g_write(lua_State *L, FILE *f, int first)
{
    int n = lua_gettop(L);
    for (int i = first; i <= n; i++) {
        if (lua_type(L, i) == LUA_TNUMBER) {
            char tmp[32]; gw_num2str(tmp, (double)lua_tonumber(L, i));
            if (f) fwrite(tmp, 1, strlen(tmp), f);
        } else {
            size_t l; const char *s = luaL_checklstring(L, i, &l);
            if (f) fwrite(s, 1, l, f);
        }
    }
    lua_pushboolean(L, 1); return 1;
}
static int f_read(lua_State *L)  { return g_read(L, tofile(L, 1), 2); }
static int f_write(lua_State *L) { FILE *f = tofile(L, 1); g_write(L, f, 2); lua_settop(L, 1); return 1; }
static int f_flush(lua_State *L) { (void)tofile(L, 1); lua_pushboolean(L, 1); return 1; }
static int f_seek(lua_State *L)
{
    FILE *f = tofile(L, 1);
    const char *w = luaL_optstring(L, 2, "cur");
    long off = (long)luaL_optinteger(L, 3, 0);
    int wh = !strcmp(w, "set") ? SEEK_SET : !strcmp(w, "end") ? SEEK_END : SEEK_CUR;
    if (fseek(f, off, wh)) { lua_pushnil(L); return 1; }
    lua_pushnumber(L, (lua_Number)ftell(f)); return 1;
}
static int lines_iter(lua_State *L)
{
    lfile_t *p = (lfile_t *)lua_touserdata(L, lua_upvalueindex(1));
    if (!p->f) return 0;
    if (read_line(L, p->f)) return 1;
    if (lua_toboolean(L, lua_upvalueindex(2))) { fclose(p->f); p->f = NULL; }
    return 0;
}
static int f_lines(lua_State *L)
{
    tofile(L, 1);
    lua_pushvalue(L, 1); lua_pushboolean(L, 0);
    lua_pushcclosure(L, lines_iter, 2); return 1;
}
static int io_lines(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    FILE *f = gw_game_fopen(path, "r");
    if (!f) return luaL_error(L, "%s: cannot open", path);
    push_file(L, f);
    lua_pushboolean(L, 1);
    lua_pushcclosure(L, lines_iter, 2); return 1;
}
/* io.input / io.output : comme Lua 5.1, le fichier courant est garde dans le
   registre et renvoye a l'appelant */
static const char *const IO_KEY[2] = { "GW_IO_IN", "GW_IO_OUT" };
static int g_iofile(lua_State *L, int which, const char *mode)
{
    if (!lua_isnoneornil(L, 1)) {
        if (lua_isstring(L, 1)) {
            FILE *f = gw_game_fopen(lua_tostring(L, 1), mode);
            if (!f) return luaL_error(L, "%s: cannot open", lua_tostring(L, 1));
            push_file(L, f);
        } else {
            tofile(L, 1);
            lua_pushvalue(L, 1);
        }
        lua_setfield(L, LUA_REGISTRYINDEX, IO_KEY[which]);
    }
    lua_getfield(L, LUA_REGISTRYINDEX, IO_KEY[which]);
    FILE *cur = NULL;
    if (lua_isuserdata(L, -1)) cur = ((lfile_t *)lua_touserdata(L, -1))->f;
    if (which == 0) io_in = cur; else io_out = cur;
    return 1;
}
static int io_input(lua_State *L)  { return g_iofile(L, 0, "r"); }
static int io_output(lua_State *L) { return g_iofile(L, 1, "w"); }
static int io_read(lua_State *L)  { FS_T0; int r = g_read(L, io_in, 1); FS_T1; return r; }
static int io_write(lua_State *L) { FS_T0; int r = g_write(L, io_out, 1); FS_T1; return r; }
static int io_type(lua_State *L)
{
    void *u = lua_touserdata(L, 1);
    lua_getfield(L, LUA_REGISTRYINDEX, IO_MT);
    if (!u || !lua_getmetatable(L, 1) || !lua_rawequal(L, -2, -1)) { lua_pushnil(L); return 1; }
    lua_pushstring(L, ((lfile_t *)u)->f ? "file" : "closed file"); return 1;
}
static const luaL_Reg iolib[] = {
    {"open", io_open}, {"close", io_close}, {"read", io_read}, {"write", io_write},
    {"lines", io_lines}, {"input", io_input}, {"output", io_output}, {"type", io_type},
    {NULL, NULL}
};
static const luaL_Reg filemeth[] = {
    {"read", f_read}, {"write", f_write}, {"close", f_close}, {"lines", f_lines},
    {"seek", f_seek}, {"flush", f_flush}, {"__gc", f_gc}, {NULL, NULL}
};

/* ---- lfs (sur le repertoire du paquet) ---- */
static int lfs_iter(lua_State *L)
{
    const char *dir = lua_tostring(L, lua_upvalueindex(1));
    int i = (int)lua_tointeger(L, lua_upvalueindex(2));
    size_t dl = strlen(dir);
    for (; i < pk_n; i++) {
        const char *nm = pk_names + pk_ents[i].name;
        if (strncmp(nm, dir, dl) || nm[dl] != '/') continue;
        const char *rest = nm + dl + 1;
        const char *sl = strchr(rest, '/');
        size_t l = sl ? (size_t)(sl - rest) : strlen(rest);
        /* sous-dossier : ne le renvoyer qu'une fois (premiere entree) */
        if (sl) {
            int seen = 0;
            for (int j = 0; j < i && !seen; j++) {
                const char *o = pk_names + pk_ents[j].name;
                if (!strncmp(o, dir, dl) && o[dl] == '/' && !strncmp(o + dl + 1, rest, l) && o[dl + 1 + l] == '/') seen = 1;
            }
            if (seen) continue;
        }
        lua_pushinteger(L, i + 1);
        lua_replace(L, lua_upvalueindex(2));
        lua_pushlstring(L, rest, l);
        return 1;
    }
    lua_pushinteger(L, pk_n);
    lua_replace(L, lua_upvalueindex(2));
    return 0;
}
static int lfs_dir(lua_State *L)
{
    char np[256];
    gw_norm_path(luaL_checkstring(L, 1), np, sizeof(np));
    lua_pushstring(L, np);
    lua_pushinteger(L, 0);
    lua_pushcclosure(L, lfs_iter, 2);
    return 1;
}
static int lfs_attributes(lua_State *L)
{
    char np[256];
    gw_norm_path(luaL_checkstring(L, 1), np, sizeof(np));
    const char *mode = NULL;
    if (gwlp_find(np) >= 0) mode = "file";
    else {
        size_t l = strlen(np);
        for (int i = 0; i < pk_n && !mode; i++) {
            const char *nm = pk_names + pk_ents[i].name;
            if (!strncmp(nm, np, l) && nm[l] == '/') mode = "directory";
        }
    }
    if (!mode) { lua_pushnil(L); return 1; }
    if (lua_isstring(L, 2)) {
        const char *f = lua_tostring(L, 2);
        if (!strcmp(f, "mode")) lua_pushstring(L, mode); else lua_pushnil(L);
        return 1;
    }
    lua_newtable(L);
    lua_pushstring(L, mode); lua_setfield(L, -2, "mode");
    return 1;
}
static const luaL_Reg lfslib[] = { {"dir", lfs_dir}, {"attributes", lfs_attributes}, {NULL, NULL} };

/* ---- md5 (module "md5" d'Hypseus, d'apres la bibliotheque md5 de Kepler, licence MIT) ----
   Captain Power (Widge) : require("md5") puis md5.decrypt(contenu de captainpower.ram, cle) et
   md5.hexsum(clair) pour valider ses fichiers ("VALIDATION FAILED. QUITTING GAME" sinon).
   MD5 = RFC 1321, ecrit pour ce core. decrypt : octet 0 = longueur du sel, sel, puis blocs de 16 octets
   XOR md5(bloc courant .. cle) ; le bloc courant devient le chiffre lu. */
typedef struct { uint32_t a, b, c, d; uint64_t n; uint8_t buf[64]; } md5_ctx;
static const uint32_t md5_k[64] = {
    0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
    0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
    0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
    0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
    0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
    0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
    0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
    0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391 };
static const uint8_t md5_r[16] = { 7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21 };
static void md5_block(md5_ctx *c, const uint8_t *p)
{
    uint32_t w[16], a = c->a, b = c->b, cc = c->c, d = c->d;
    for (int i = 0; i < 16; i++) w[i] = p[i * 4] | p[i * 4 + 1] << 8 | p[i * 4 + 2] << 16 | (uint32_t)p[i * 4 + 3] << 24;
    for (int i = 0; i < 64; i++) {
        uint32_t f; int g;
        if (i < 16)      { f = (b & cc) | (~b & d); g = i; }
        else if (i < 32) { f = (d & b) | (~d & cc); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = b ^ cc ^ d;          g = (3 * i + 5) & 15; }
        else             { f = cc ^ (b | ~d);       g = (7 * i) & 15; }
        uint32_t t = d; d = cc; cc = b;
        uint32_t x = a + f + md5_k[i] + w[g];
        int r = md5_r[(i >> 4) * 4 + (i & 3)];
        b = b + ((x << r) | (x >> (32 - r)));
        a = t;
    }
    c->a += a; c->b += b; c->c += cc; c->d += d;
}
static void md5_init(md5_ctx *c) { c->a = 0x67452301; c->b = 0xefcdab89; c->c = 0x98badcfe; c->d = 0x10325476; c->n = 0; }
static void md5_add(md5_ctx *c, const uint8_t *p, size_t n)
{
    while (n--) { c->buf[c->n++ & 63] = *p++; if (!(c->n & 63)) md5_block(c, c->buf); }
}
static void md5_end(md5_ctx *c, uint8_t out[16])
{
    uint64_t bits = c->n * 8;
    uint8_t z = 0x80;
    md5_add(c, &z, 1); z = 0;
    while ((c->n & 63) != 56) md5_add(c, &z, 1);
    for (int i = 0; i < 8; i++) { z = (uint8_t)(bits >> (8 * i)); md5_add(c, &z, 1); }
    uint32_t v[4] = { c->a, c->b, c->c, c->d };
    for (int i = 0; i < 16; i++) out[i] = (uint8_t)(v[i >> 2] >> (8 * (i & 3)));
}
static void md5_mem(const void *p, size_t n, uint8_t out[16]) { md5_ctx c; md5_init(&c); md5_add(&c, p, n); md5_end(&c, out); }
void gw_md5_hex(const void *p, size_t n, char out[33])
{
    uint8_t h[16]; static const char hx[] = "0123456789abcdef";
    md5_mem(p, n, h);
    for (int i = 0; i < 16; i++) { out[i * 2] = hx[h[i] >> 4]; out[i * 2 + 1] = hx[h[i] & 15]; }
    out[32] = 0;
}
static int md5_sum(lua_State *L)
{
    size_t n; const char *s = luaL_checklstring(L, 1, &n); uint8_t h[16];
    md5_mem(s, n, h); lua_pushlstring(L, (const char *)h, 16); return 1;
}
static int md5_hex(lua_State *L)
{
    size_t n; const char *s = luaL_checklstring(L, 1, &n); uint8_t h[16]; char x[33];
    md5_mem(s, n, h);
    for (int i = 0; i < 16; i++) { static const char hx[] = "0123456789abcdef"; x[i * 2] = hx[h[i] >> 4]; x[i * 2 + 1] = hx[h[i] & 15]; }
    lua_pushlstring(L, x, 32); return 1;
}
#define MD5_MAXKEY 256
static int md5_stream(lua_State *L, const char *in, size_t n, const char *seed, size_t lseed, bool dec)
{
    size_t lkey; const char *key = luaL_checklstring(L, 2, &lkey);
    if (lkey > MD5_MAXKEY || lseed > 16) return luaL_error(L, "md5: bad key/seed");
    char block[16 + MD5_MAXKEY];
    memset(block, 0, 16); memcpy(block, seed, lseed); memcpy(block + 16, key, lkey);
    luaL_Buffer b; luaL_buffinit(L, &b);
    while (n > 0) {
        uint8_t code[16]; size_t i;
        md5_mem(block, 16 + lkey, code);
        for (i = 0; i < 16 && n > 0; i++, n--) code[i] ^= (uint8_t)*in++;
        luaL_addlstring(&b, (const char *)code, i);
        memcpy(block, dec ? in - i : (const char *)code, i);
    }
    luaL_pushresult(&b);
    return 1;
}
__attribute__((weak)) void gw_md5_key_hook(const char *k, size_t n) { (void)k; (void)n; }   /* banc PC */
static int md5_decrypt(lua_State *L)
{
    size_t n; const char *c = luaL_checklstring(L, 1, &n);
    { size_t kn; const char *k = luaL_checklstring(L, 2, &kn); gw_md5_key_hook(k, kn); }
    size_t ls = n ? (uint8_t)c[0] : 0;
    if (!n || n < ls + 1 || ls > 16) { lua_pushnil(L); lua_pushboolean(L, 0); return 2; }
    md5_stream(L, c + 1 + ls, n - 1 - ls, c + 1, ls, true);
    lua_pushboolean(L, 1);      /* Captain Power lit 2 valeurs : clair, succes */
    return 2;
}
static int md5_crypt(lua_State *L)
{
    size_t n; const char *m = luaL_checklstring(L, 1, &n);
    size_t ls; const char *seed = luaL_optlstring(L, 3, "gw-laserdisc", &ls);
    if (ls > 16) ls = 16;
    char h = (char)ls;
    lua_pushlstring(L, &h, 1); lua_pushlstring(L, seed, ls);
    md5_stream(L, m, n, seed, ls, false);
    lua_concat(L, 3);
    return 1;
}
static const luaL_Reg md5lib[] = { {"sum", md5_sum}, {"sumhexa", md5_hex}, {"hexsum", md5_hex},
                                   {"crypt", md5_crypt}, {"decrypt", md5_decrypt}, {NULL, NULL} };

/* ---- require (paquets prechargés uniquement) ---- */
static int ll_require(lua_State *L)
{
    const char *name = luaL_checkstring(L, 1);
    lua_getglobal(L, "package");
    lua_getfield(L, -1, "loaded");
    lua_getfield(L, -1, name);
    if (!lua_isnil(L, -1)) return 1;
    return luaL_error(L, "module '%s' not found", name);
}

void gw_lua_open_libs(lua_State *L)
{
    lua_pushcfunction(L, luaopen_base);   lua_pushstring(L, "");             lua_call(L, 1, 0);
    lua_pushcfunction(L, luaopen_table);  lua_pushstring(L, LUA_TABLIBNAME); lua_call(L, 1, 0);
    lua_pushcfunction(L, luaopen_string); lua_pushstring(L, LUA_STRLIBNAME); lua_call(L, 1, 0);
    luaL_register(L, LUA_MATHLIBNAME, mathlib);
    lua_pushnumber(L, GW_PI);  lua_setfield(L, -2, "pi");
    lua_pushnumber(L, 3.4e38); lua_setfield(L, -2, "huge");
    lua_pop(L, 1);
    luaL_register(L, LUA_OSLIBNAME, oslib); lua_pop(L, 1);
    luaL_newmetatable(L, IO_MT);
    lua_pushvalue(L, -1); lua_setfield(L, -2, "__index");
    luaL_register(L, NULL, filemeth);
    lua_pop(L, 1);
    luaL_register(L, LUA_IOLIBNAME, iolib); lua_pop(L, 1);
    /* package.loaded + require ; lfs prechargé */
    lua_newtable(L);                                    /* package */
    lua_newtable(L);                                    /* loaded */
    luaL_register(L, "lfs", lfslib);                    /* cree aussi la globale lfs */
    lua_setfield(L, -2, "lfs");
    luaL_register(L, "md5", md5lib);                    /* module md5 d'Hypseus (Captain Power) */
    lua_setfield(L, -2, "md5");
    lua_setfield(L, -2, "loaded");
    lua_setglobal(L, "package");
    lua_register(L, "require", ll_require);
}
