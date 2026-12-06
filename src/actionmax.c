/*
 * Core Action Max pour Game & Watch retro-go SD
 *
 * Action Max (Worlds of Wonder, 1987) : console de salon a cassettes VHS.
 * Pas de processeur a emuler : la cassette se deroule du debut a la fin,
 * et le pistolet ne fait que regarder l'ecran.
 *   - un rond blanc en bas a droite de l'image s'allume quand une cible est
 *     "tirable" (le capteur colle a la TV le voyait) ;
 *   - les cibles portent un point blanc que voyait le pistolet.
 * On refait les deux : viseur a la croix, A/B = tir, touche si le rond est
 * allume et si le viseur est sur un point clair.
 *
 * Jeux : 38 Ambush Alley, Blue Thunder, Hydrosub 2021,
 *        The Rescue of Pops Ghostly, Sonic Fury
 * (Captain Power et Video Driver = jeux Singe : src/ld/, choisi par main.c)
 * Videos : fichiers .gwld (meme format que le core laserdisc) dans /roms/actionmax/
 *          (crees par actionmax_tool.py, ou ceux deja faits pour le core laserdisc)
 *
 * Commandes :
 *   Croix      : viseur (accelere si on garde la direction)
 *   A ou B     : tir
 *   START      : pause
 *   SELECT 2 s : recommencer la cassette
 */
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

#include "main.h"            /* CMSIS : SCB_CleanDCache_by_Addr */
#include "common.h"
#include "gw_lcd.h"
#include "gw_audio.h"
#include "rom_manager.h"
#include "odroid_system.h"
#include "appid.h"
#include "odroid_overlay.h"
#include "odroid_settings.h"

#ifndef HOST_BUILD
#include "gw_core_bridge.h"   /* toujours APRES les en-tetes du firmware */
#else
#include "host_compat.h"
#endif

/* Decodeur JPEG materiel (fourni par le firmware via l'ABI) */
uint32_t JPEG_DecodeToFrameInit(uint32_t JPEG_Buffer, uint32_t JPEG_Buffer_Size);
uint32_t JPEG_DecodeToFrame(uint32_t SrcAddress, uint32_t DestAddress, uint16_t x, uint16_t y, uint8_t luma_alpha);

enum {
    N_SMP   = 919,            /* echantillons audio par image (22050 / 24) */
    JPG_MAX = 48 * 1024,
};

/* ------------------------------------------------------------------------ */
/* Format .gwld                                                             */
/* v1/v3 : magic, ver, frames, first_disc_frame | offsets[frames] | data    */
/* v2    : magic, ver=2, frames, nseg, out_fps, disc_fps | seg[nseg] | ...  */
/* data  : u32 jpg_len | jpg | int16 pcm[N_SMP]                             */
/* ------------------------------------------------------------------------ */
typedef struct { uint32_t magic, ver, frames, field3; } gwld_hdr_t;

static FILE      *gwld_file = NULL;
static gwld_hdr_t hdr;
static uint32_t   out_fps_milli = 24000;
static uint32_t   table_pos = 16;
static int32_t    stream_next_idx = -1;
static char       open_err[64];
static bool       bad_jpeg;

/* JPEG buffers shared with the Singe player (src/ld/ld_main.c): only one of the two runs */
enum { JPEG_WORK_SIZE = 116 * 1024 };   /* 320x240 YCbCr 4:2:0 = 115 200 bytes */
extern uint8_t jpg_in[JPG_MAX];
extern uint8_t jpeg_work[JPEG_WORK_SIZE];
static int16_t audio_buf[N_SMP];

/* ------------------------------------------------------------------------ */
/* Etat (sauvegarde telle quelle)                                           */
/* ------------------------------------------------------------------------ */
#define STATE_MAGIC 0x31584D41 /* "AMX1" */
typedef struct {
    uint32_t magic;
    uint32_t cur_idx, hits, shots;
    int32_t  x, y;            /* viseur, en 1/16 de pixel */
    uint8_t  paused, ended;
} am_state_t;
static am_state_t st;

static int32_t  speed;        /* vitesse du viseur */
static uint8_t  lit_hist;     /* rond "tirable" sur les 8 dernieres images */
static int16_t  flash;        /* >0 : touche (vert), <0 : rate (rouge)     */
static int32_t  beep;         /* echantillons de bip restant a jouer       */

/* ------------------------------------------------------------------------ */
/* Son : la bande son des cassettes est faible, on la nivelle               */
/* ------------------------------------------------------------------------ */
static int16_t soft_clip(int32_t y)
{
    if (y > 30000) y = 30000 + (y - 30000) / 4;
    else if (y < -30000) y = -30000 + (y + 30000) / 4;
    if (y > 32767) y = 32767; else if (y < -32768) y = -32768;
    return (int16_t)y;
}
static void level(int16_t *buf, int n)
{
    /* gain calcule sur le pic de l'image entiere : jamais de deformation de la voix */
    static int32_t env = 3500, g_prev = 256 * 8;
    int32_t pk = 0;
    for (int i = 0; i < n; i++) { int32_t a = buf[i] < 0 ? -buf[i] : buf[i]; if (a > pk) pk = a; }
    if (pk > env) env = pk; else env -= env / 10;
    if (env < 3500) env = 3500;
    int32_t g = (28000 << 8) / env;
    if (g > 256 * 8) g = 256 * 8;
    for (int i = 0; i < n; i++) {
        int32_t gi = g <= g_prev ? g : g_prev + (g - g_prev) * i / n;
        buf[i] = soft_clip((buf[i] * gi) >> 8);
    }
    g_prev = g;
}

/* ------------------------------------------------------------------------ */
/* Video                                                                    */
/* ------------------------------------------------------------------------ */
static bool open_gwld(const char *path)
{
    open_err[0] = 0;
    gwld_file = fopen(path, "rb");
    if (!gwld_file) { snprintf(open_err, sizeof(open_err), "cannot open the file"); return false; }
    if (fread(&hdr, sizeof(hdr), 1, gwld_file) != 1 || hdr.magic != 0x444C5747 || hdr.frames == 0) {
        snprintf(open_err, sizeof(open_err), "bad header %08lX v%lu n%lu", (unsigned long)hdr.magic,
                 (unsigned long)hdr.ver, (unsigned long)hdr.frames);
        goto fail;
    }
    if (hdr.ver == 1 || hdr.ver == 3) {
        out_fps_milli = hdr.ver == 3 ? 23976 : 24000;
        table_pos = 16;
    } else if (hdr.ver == 2) {
        uint32_t fps[2];
        if (fread(fps, 4, 2, gwld_file) != 2) { snprintf(open_err, sizeof(open_err), "v2: cannot read fps"); goto fail; }
        out_fps_milli = fps[0] ? fps[0] : 24000;
        table_pos = 24 + hdr.field3 * 16;
    } else {
        snprintf(open_err, sizeof(open_err), "unknown version %lu", (unsigned long)hdr.ver);
        goto fail;
    }
    return true;
fail:
    fclose(gwld_file);
    gwld_file = NULL;
    return false;
}

/* Le decodeur JPEG materiel n'accepte que du 320x240 maxi en 4:2:0 */
static bool jpeg_ok(const uint8_t *j, uint32_t n)
{
    for (uint32_t i = 2; i + 18 < n && i < 2048; ) {
        if (j[i] != 0xFF) return false;
        uint8_t m = j[i + 1];
        uint32_t len = ((uint32_t)j[i + 2] << 8) | j[i + 3];
        if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            uint32_t h = ((uint32_t)j[i + 5] << 8) | j[i + 6], w = ((uint32_t)j[i + 7] << 8) | j[i + 8];
            uint8_t nc = j[i + 9];
            if (w > 320 || h > 240) return false;
            if (nc == 1) return true;
            return nc == 3 && j[i + 11] == 0x22 && j[i + 14] == 0x11 && j[i + 17] == 0x11;
        }
        if (m == 0xDA) return false;
        i += 2 + len;
    }
    return false;
}

/* La cassette se lit d'un bout a l'autre : lecture en continu, on ne cherche
   dans la table que pour un saut (recommencer, sauvegarde). */
static void read_frame(uint32_t idx)
{
    if (!gwld_file || idx >= hdr.frames) { memset(audio_buf, 0, sizeof(audio_buf)); return; }
    if ((int32_t)idx != stream_next_idx) {
        uint32_t off = 0;
        fseek(gwld_file, table_pos + idx * 4, SEEK_SET);
        if (fread(&off, 4, 1, gwld_file) != 1) goto err;
        fseek(gwld_file, off, SEEK_SET);
    }
    uint32_t jlen = 0;
    if (fread(&jlen, 4, 1, gwld_file) != 1) goto err;
    bool ok = jlen <= JPG_MAX;
    if (ok) { if (fread(jpg_in, 1, jlen, gwld_file) != jlen) goto err; }
    else fseek(gwld_file, jlen, SEEK_CUR);
    if (fread(audio_buf, 2, N_SMP, gwld_file) != N_SMP) goto err;
    stream_next_idx = idx + 1;

    if (ok && !jpeg_ok(jpg_in, jlen)) { ok = false; bad_jpeg = true; }
    if (ok) {
#ifndef HOST_BUILD
        SCB_CleanDCache_by_Addr((uint32_t *)jpg_in, (jlen + 31) & ~31);
#endif
        JPEG_DecodeToFrame((uint32_t)jpg_in, (uint32_t)lcd_get_active_buffer(), 0, 0, 0xFF);
    }
    return;
err:
    stream_next_idx = -1;
    memset(audio_buf, 0, sizeof(audio_buf));
}

/* ------------------------------------------------------------------------ */
/* Pistolet                                                                 */
/* ------------------------------------------------------------------------ */
static void cursor_step(const uint8_t *now)
{
    int dx = (now[ODROID_INPUT_RIGHT] ? 1 : 0) - (now[ODROID_INPUT_LEFT] ? 1 : 0);
    int dy = (now[ODROID_INPUT_DOWN] ? 1 : 0) - (now[ODROID_INPUT_UP] ? 1 : 0);
    if (dx || dy) { if (speed < 14 * 16) speed += 16; } else speed = 5 * 16;
    st.x += dx * speed; st.y += dy * speed;
    if (st.x < 0) st.x = 0;
    if (st.x > 319 << 4) st.x = 319 << 4;
    if (st.y < 0) st.y = 0;
    if (st.y > 239 << 4) st.y = 239 << 4;
}

static inline int px_luma(const uint16_t *fb, int x, int y)
{
    if (x < 0 || y < 0 || x >= 320 || y >= 240) return 0;
    uint16_t c = fb[y * 320 + x];
    int r = (c >> 11) << 3, g = ((c >> 5) & 63) << 2, b = (c & 31) << 3;
    return (r * 77 + g * 150 + b * 29) >> 8;
}

/* rond du capteur : centre ~(279,204) dans l'image 320x240 ; il clignote */
static bool indicator_lit(const uint16_t *fb)
{
    int sum = 0, n = 0;
    for (int y = 198; y <= 210; y += 2)
        for (int x = 273; x <= 285; x += 2) { sum += px_luma(fb, x, y); n++; }
    return sum / n > 110;              /* allume ~175, eteint ~2 */
}

/* point clair nettement plus lumineux que ce qui l'entoure, a 12 px du viseur */
static bool on_target(const uint16_t *fb, int cx, int cy)
{
    int mx = 0, sum = 0, n = 0;
    for (int y = cy - 12; y <= cy + 12; y += 2)
        for (int x = cx - 12; x <= cx + 12; x += 2) {
            int l = px_luma(fb, x, y);
            if (l > mx) mx = l;
            sum += l; n++;
        }
    return mx >= 165 && mx - sum / n >= 45;
}

static void draw_cross(uint16_t *fb, int cx, int cy, uint16_t col)
{
    for (int d = -9; d <= 9; d++) {
        if (d > -3 && d < 3) continue;
        for (int o = -1; o <= 1; o++) {
            uint16_t c = o ? 0x0000 : col;
            int x1 = cx + d, y1 = cy + o, x2 = cx + o, y2 = cy + d;
            if (x1 >= 0 && x1 < 320 && y1 >= 0 && y1 < 240) fb[y1 * 320 + x1] = c;
            if (x2 >= 0 && x2 < 320 && y2 >= 0 && y2 < 240) fb[y2 * 320 + x2] = c;
        }
    }
    if (cx >= 0 && cx < 320 && cy >= 0 && cy < 240) fb[cy * 320 + cx] = col;
}

static void restart(void)
{
    st.cur_idx = 0; st.hits = st.shots = 0; st.ended = 0; st.paused = 0;
}

static void tick(const uint8_t *now, const uint8_t *prev)
{
#define EDGE(k) (now[k] && !prev[k])
    uint16_t *fb = (uint16_t *)lcd_get_active_buffer();
    bool lit = indicator_lit(fb);
    lit_hist = (uint8_t)((lit_hist << 1) | (lit ? 1 : 0));

    cursor_step(now);
    int cx = st.x >> 4, cy = st.y >> 4;

    /* SELECT maintenu 2 s : recommencer (un appui bref ne fait rien) */
    static uint16_t sel_hold;
    if (now[ODROID_INPUT_Y]) { if (++sel_hold == 48) restart(); }
    else sel_hold = 0;
    if (EDGE(ODROID_INPUT_X)) st.paused = !st.paused;     /* START : pause */

    if (!st.paused && !st.ended && (EDGE(ODROID_INPUT_A) || EDGE(ODROID_INPUT_B))) {
        st.shots++;
        if ((lit_hist & 0x0F) && on_target(fb, cx, cy)) { st.hits++; flash = 6; beep = 2400; }
        else flash = -4;
    }

    uint16_t col = flash > 0 ? 0x07E0 : flash < 0 ? 0xF800 : 0xFFFF;
    draw_cross(fb, cx, cy, col);
    char txt[48];
    uint32_t pct = st.shots ? st.hits * 100 / st.shots : 0;
    snprintf(txt, sizeof(txt), "HITS %lu  SHOTS %lu  %lu%%%s", (unsigned long)st.hits,
             (unsigned long)st.shots, (unsigned long)pct,
             sel_hold > 6 && sel_hold < 48 ? "  RESTART..." :
             st.ended ? "  END (HOLD SELECT)" : st.paused ? "  PAUSE" : "");
    odroid_overlay_draw_text(0, 0, 320, txt, 0xFFFF, 0x0000);
    if (flash > 0) flash--; else if (flash < 0) flash++;

    if (!st.paused && !st.ended) {
        if (st.cur_idx + 1 < hdr.frames) st.cur_idx++;
        else st.ended = 1;
    }
#undef EDGE
}

/* bip de touche (comme le haut-parleur de l'Action Max) */
static void mix_beep(int16_t *buf, int n)
{
    for (int i = 0; i < n && beep > 0; i++, beep--) {
        int32_t v = buf[i] + (((beep / 11) & 1) ? 3000 : -3000);
        buf[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
}

/* ------------------------------------------------------------------------ */
/* Sauvegardes                                                              */
/* ------------------------------------------------------------------------ */
static bool SaveState(const char *p)
{
    FILE *f = fopen(p, "wb");
    if (!f) return false;
    st.magic = STATE_MAGIC;
    bool ok = fwrite(&st, sizeof(st), 1, f) == 1;
    fclose(f);
    return ok;
}

static bool LoadState(const char *p)
{
    FILE *f = fopen(p, "rb");
    if (!f) return false;
    am_state_t t;
    bool ok = fread(&t, sizeof(t), 1, f) == 1 && t.magic == STATE_MAGIC && t.cur_idx < hdr.frames;
    fclose(f);
    if (ok) { st = t; stream_next_idx = -1; }
    return ok;
}

static void *Screenshot(void) { return lcd_get_active_buffer(); }
static void blit(void) { common_ingame_overlay(); }

static void show_errors(void)
{
    if (!gwld_file) {
        odroid_overlay_draw_text(8, 100, 312, "Cannot read the video:", 0xF800, 0x0000);
        odroid_overlay_draw_text(8, 112, 312, open_err[0] ? open_err : "?", 0xFFFF, 0x0000);
    } else if (bad_jpeg) {
        odroid_overlay_draw_text(8, 100, 312, "Video in the wrong format (4:2:2):", 0xF800, 0x0000);
        odroid_overlay_draw_text(8, 112, 312, "convert it again with actionmax_tool.py", 0xFFFF, 0x0000);
    }
}

/* ------------------------------------------------------------------------ */
/* Point d'entree                                                           */
/* ------------------------------------------------------------------------ */
void am_main(uint8_t load_state, uint8_t start_paused, int8_t save_slot)
{
    gw_core_bridge_init();

    if (start_paused) {
        common_emu_state.pause_after_frames = 2;
        odroid_audio_mute(true);
    } else {
        common_emu_state.pause_after_frames = 0;
    }
    common_emu_state.frame_time_10us = 4166;

    odroid_system_init(APPID_CORE, 22050);
    odroid_system_emu_init(&LoadState, &SaveState, &Screenshot, NULL, NULL, NULL, NULL);

    JPEG_DecodeToFrameInit((uint32_t)jpeg_work, JPEG_WORK_SIZE);
    lcd_clear_buffers();

    memset(&st, 0, sizeof(st));
    st.x = 160 << 4; st.y = 120 << 4;
    speed = 5 * 16;
    open_gwld(ACTIVE_FILE->path);
    if (gwld_file && load_state) odroid_system_emu_load_state(save_slot);

    odroid_dialog_choice_t opts[] = { ODROID_DIALOG_CHOICE_LAST };
    odroid_gamepad_state_t joy;
    uint8_t now[ODROID_INPUT_MAX], prev[ODROID_INPUT_MAX];
    memset(prev, 0, sizeof(prev));

    common_emu_state.frame_time_10us = (uint16_t)(100000000ULL / out_fps_milli);
    audio_start_playing(N_SMP);

    while (true) {
        wdog_refresh();
        (void)common_emu_frame_loop();     /* le tir regarde l'image : on la decode toujours */
        odroid_input_read_gamepad(&joy);
        common_emu_input_loop(&joy, opts, &blit);
        common_emu_input_loop_handle_turbo(&joy);
        for (int k = 0; k < ODROID_INPUT_MAX; k++) now[k] = joy.values[k] ? 1 : 0;

        read_frame(st.cur_idx);
        show_errors();
        if (gwld_file) tick(now, prev);
        memcpy(prev, now, sizeof(prev));

        static int16_t mix[N_SMP];
        memcpy(mix, audio_buf, sizeof(mix));
        level(mix, N_SMP);
        mix_beep(mix, N_SMP);
        int16_t *out = audio_get_active_buffer();
        int32_t vol = common_emu_sound_get_volume();
        bool mute = st.paused || st.ended || !gwld_file;
        for (int i = 0; i < N_SMP; i++) out[i] = mute ? 0 : (int16_t)((mix[i] * vol) >> 8);

        blit();
        lcd_swap();
        common_emu_sound_sync(false);
    }
}
