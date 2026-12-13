/* Shared Singe player sources - do not edit here. */
/*
 * Lecteur video / Singe pour Game & Watch retro-go SD (v2.0.0-rc1-test)
 *
 * MODE JEU   : si <titre>.gwls est present a cote du <titre>.gwld, le moteur
 *              de scenes reproduit la logique de DirkSimple (Ryan C. Gordon,
 *              licence zlib) : sequences, fenetres d'action, sequences
 *              "sans saut" qui continuent la video, morts, vies, game over,
 *              ordre des salles par rangees et salles ratees a rejouer.
 * MODE LIBRE : sans .gwls, lecteur de reperage (temps + image disque).
 *
 * Commandes MODE JEU :
 *   GAME           : jouer (depuis la demo)
 *   Croix          : haut / bas / gauche / droite (diagonales = 2 directions)
 *   A ou B         : epee
 *   Haut+Gauche maintenus en appuyant sur GAME : vies infinies (comme l'arcade)
 * Commandes MODE LIBRE :
 *   A : lecture/pause    Gauche/Droite : -/+10 s    Haut/Bas : +/-1 min
 *   B (en pause) : image suivante
 *
 * Format .gwls (texte, une directive par ligne, # = commentaire) :
 *   gwls 2
 *   lives N                    vies au depart
 *   offset MS                  decalage ajoute a tous les temps video
 *   attract SCENE / intro SCENE / final SCENE   scenes speciales
 *   scene NOM
 *   seq NOM DEBUT FLAGS FIN CIBLE POINTS
 *       DEBUT  = ms sur la video (.gwld), -1 = pas de saut (la video continue)
 *       FLAGS  = k (tue le joueur) s (image fixe) ou -
 *       FIN    = duree (ms) avant passage a CIBLE
 *   act ENTREE DE A CIBLE POINTS
 *       ENTREE = up down left right action start upleft upright downleft downright
 *   row SCENE SCENE SCENE      une rangee de l'ordre des salles
 *   CIBLE = nom de sequence de la meme scene, _end (fin de salle : reussite,
 *           ou mort si la sequence a le flag k), _start_game,
 *           _game_over_complete
 */
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <strings.h>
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
#include "gw_malloc.h"
#include "rg_storage.h"

#ifndef HOST_BUILD
#include "gw_core_bridge.h"   /* toujours APRES les en-tetes du firmware */
#else
#include "host_compat.h"
#endif

#include "gw_singe.h"
#include "gw_rom.h"

/* Decodeur JPEG materiel (fourni par le firmware via l'ABI) */
uint32_t JPEG_DecodeToFrameInit(uint32_t JPEG_Buffer, uint32_t JPEG_Buffer_Size);
uint32_t JPEG_DecodeToFrame(uint32_t SrcAddress, uint32_t DestAddress, uint16_t x, uint16_t y, uint8_t luma_alpha);

/* ------------------------------------------------------------------------ */
/* Limites                                                                  */
/* ------------------------------------------------------------------------ */
enum {
    N_SMP     = 919,          /* echantillons audio par image (22050 / 24) */
    JPG_MAX   = 48 * 1024,
    MAX_SEG   = 512,
    MAX_SCENE = 48,
    MAX_SEQ   = 640,
    MAX_ACT   = 1152,
    MAX_ROWS  = 16,
    MAX_COLS  = 4,
    MAX_FAIL  = 8,
    NAME_LEN  = 32,
    LINE_LEN  = 160,
};

/* Cibles speciales */
enum { T_END = -1, T_START_GAME = -2, T_GAMEOVER_DONE = -3, T_BAD = -100 };

/* Drapeaux de sequence */
enum { F_KILLS = 1, F_SINGLE = 2 };

/* Entrees (bits) */
enum { IN_UP, IN_DOWN, IN_LEFT, IN_RIGHT, IN_ACTION, IN_START,
       IN_UPLEFT, IN_UPRIGHT, IN_DOWNLEFT, IN_DOWNRIGHT, IN_COUNT };
static const char *const in_names[IN_COUNT] = {
    "up", "down", "left", "right", "action", "start",
    "upleft", "upright", "downleft", "downright" };

/* ------------------------------------------------------------------------ */
/* Format .gwld                                                             */
/* v1 : magic, ver=1, frames, first_disc_frame | offsets[frames] | data     */
/* v2 : magic, ver=2, frames, nseg, out_fps_milli, disc_fps_milli           */
/*      | seg[nseg]{disc_start, idx_start, count, rsv} | offsets | data     */
/* data : u32 jpg_len | jpg | int16 pcm[N_SMP]                              */
/* ------------------------------------------------------------------------ */
typedef struct { uint32_t magic, ver, frames, field3; } gwld_hdr_t;
/* fps_milli : cadence de numerotation du disque pour ce clip (0 = globale) */
typedef struct { int32_t disc_start; uint32_t idx_start, count, fps_milli; } gwld_seg_t;  /* disc_start peut etre negatif (ex. tq : -16) */

static FILE      *gwld_file = NULL;
#define NV 3                          /* acces au .gwld : un qui lit + deux gares (voir vseek) */
static FILE      *vh[NV];
static uint32_t   vpos[NV];          /* position (logique) de chaque acces */
static uint8_t    vcur;              /* acces qui lit la video (= gwld_file) */
static char       vpath[256];
static gwld_hdr_t hdr;
static gwld_seg_t segs_static[MAX_SEG];
static gwld_seg_t *segs = segs_static;
static uint32_t   nseg = 0;
static uint32_t   out_fps_milli = 24000, disc_fps_milli = 24000;
static uint32_t   table_pos = 16;
static int32_t    stream_next_idx = -1;

#define LD_DEBUG 0
#define LD_PROF_N (LD_DEBUG ? 512 : 16)   /* version normale : petit journal (memoire Singe) */
/* --- mesures (lues par la sonde ST-Link, sans effet sur le jeu) --------------------
   512 derniers tours de boucle Singe, en cycles CPU (340 MHz). Symbole : ld_prof. */
typedef struct {
    uint16_t idx;        /* image .gwld lue */
    uint8_t  flags;      /* 1 = image affichee, 2 = recherche dans le fichier, 4 = acces fichier Lua */
    uint8_t  hops;       /* petits sauts en avant apres la recherche (table 1/16) */
    uint32_t c_read;     /* lecture SD + decodage JPEG */
    uint32_t c_lua;      /* singe_frame (script Lua) */
    uint32_t c_fs;       /* dont acces aux fichiers de sauvegarde (io.*) */
    uint32_t c_loop;     /* tour complet */
} ld_prof_ent_t;
typedef struct {
    uint32_t magic;      /* 'LDPF' */
    uint32_t pos;        /* prochaine case ecrite (0..511) */
    uint32_t count;      /* tours mesures */
    uint32_t worst_loop; /* pire tour depuis le debut */
    ld_prof_ent_t e[LD_PROF_N];
    int32_t  park_idx;   /* image ou est gare le second acces */
    int32_t  park_seed;  /* offsetDeath du script, converti */
    uint32_t park_step;  /* pas courant (octets) */
    struct {             /* detail des 8 dernieres recherches */
        uint32_t idx, off, vpos0, vpos1, tell0, tell1, used, c_fseek, c_hops, c_data;
    } sk[8];
    uint32_t sk_pos;
} ld_prof_t;
volatile ld_prof_t ld_prof __attribute__((used));
volatile uint32_t ld_prof_fs_cyc;     /* incremente par gw_singe_lib.c */
/* boutons a distance (le firmware de l'utilisateur n'a pas REMOTE_INPUT) : la sonde ecrit
   ici un masque de bits ODROID_INPUT_* (1 = appuye), ajoute aux vrais boutons a chaque tour */
volatile uint32_t ld_remote __attribute__((used));
/* LD_DEBUG : version de test pilotee par la sonde -> pas de pause a la reprise apres veille
   (le firmware relance le jeu "en pause" ; le menu de pause ne lit pas ld_remote). A remettre a 0. */
#if LD_DEBUG && !defined(HOST_BUILD)
#include "ff.h"
/* releve de /bios/laserdisc (2 niveaux) pour la sonde : "dossier/fichier taille\n" */
volatile char ld_dir[2048] __attribute__((used));   /* 8192 pour lister toute la SD */
static size_t dbg_add(size_t o, const char *fmt, const char *s, unsigned long n)
{
    if (o >= sizeof(ld_dir) - 1) return sizeof(ld_dir) - 1;
    int k = snprintf((char *)ld_dir + o, sizeof(ld_dir) - o, fmt, s, n);
    if (k < 0) return o;
    o += (size_t)k;
    return o > sizeof(ld_dir) - 1 ? sizeof(ld_dir) - 1 : o;
}
FILE *gw_fopen_spare(const char *path, const char *mode);
/* sonde : lecture d'un fichier de la SD (seq != done -> lit len octets de path a off dans buf) */
typedef struct { volatile uint32_t seq, done, off, len; volatile int32_t got; char path[120]; uint8_t buf[2048]; } ld_fpull_t;   /* 16384 pour copier vite des ROMs (sdpull.py CH) */
volatile ld_fpull_t ld_fpull __attribute__((used));
static void dbg_fpull_poll(void)
{
    if (ld_fpull.seq == ld_fpull.done) return;
    int32_t got = -1;
    char p[120];
    memcpy(p, (const char *)ld_fpull.path, sizeof(p)); p[sizeof(p) - 1] = 0;
    uint32_t len = ld_fpull.len > sizeof(ld_fpull.buf) ? sizeof(ld_fpull.buf) : ld_fpull.len;
    FILE *f = gw_fopen_spare(p, "rb");
    if (f) {
        if (fseek(f, (long)ld_fpull.off, SEEK_SET) == 0) got = (int32_t)fread((void *)ld_fpull.buf, 1, len, f);
        fclose(f);
    }
    ld_fpull.got = got;
    ld_fpull.done = ld_fpull.seq;
}
static void dbg_list_bios(void)
{
    static DIR d1, d2;
    static FILINFO f1, f2;
    size_t o = 0;
    char sub[200];
    if (f_opendir(&d1, "/roms/laserdisc") == FR_OK) {           /* jeux (.gwld) */
        while (f_readdir(&d1, &f1) == FR_OK && f1.fname[0] && o < sizeof(ld_dir) - 128)
            if (!strstr(f1.fname, ".gwld") && !strstr(f1.fname, ".gwlp") && !strstr(f1.fname, ".gwli") && !strstr(f1.fname, ".txt") && !strstr(f1.fname, ".jpg"))
                o = dbg_add(o, (f1.fattrib & AM_DIR) ? "RD %s %lu\n" : "R %s %lu\n", f1.fname, (unsigned long)f1.fsize);
        f_closedir(&d1);
    }
    static const char *const tops[] = { "/bios", "/roms", "/" };
    for (int t = 0; t < 3; t++)
        if (f_opendir(&d1, tops[t]) == FR_OK) {
            o = dbg_add(o, "== %s %lu\n", tops[t], 0);
            while (f_readdir(&d1, &f1) == FR_OK && f1.fname[0] && o < sizeof(ld_dir) - 128)
                o = dbg_add(o, (f1.fattrib & AM_DIR) ? " D %s %lu\n" : " F %s %lu\n", f1.fname, (unsigned long)f1.fsize);
            f_closedir(&d1);
        }
    if (f_opendir(&d1, "/bios/laserdisc") != FR_OK) { strcpy((char *)ld_dir + o, "pas de /bios/laserdisc\n"); return; }
    while (f_readdir(&d1, &f1) == FR_OK && f1.fname[0] && o < sizeof(ld_dir) - 128) {
        if (f1.fattrib & AM_DIR) {
            o = dbg_add(o, "[%s]\n", f1.fname, 0);
            snprintf(sub, sizeof(sub), "/bios/laserdisc/%s", f1.fname);
            if (f_opendir(&d2, sub) == FR_OK) {
                while (f_readdir(&d2, &f2) == FR_OK && f2.fname[0] && o < sizeof(ld_dir) - 128)
                    o = dbg_add(o, "  %s %lu\n", f2.fname, (unsigned long)f2.fsize);
                f_closedir(&d2);
            }
        } else o = dbg_add(o, "%s %lu\n", f1.fname, (unsigned long)f1.fsize);
    }
    f_closedir(&d1);
}
#endif
static uint8_t prof_seek, prof_hops;
static bool snd_declick;   /* saut dans la video : raccorder le son (sinon "clac" au changement de scene) */

uint8_t jpg_in[JPG_MAX] __attribute__((aligned(32)));
/* tampon de travail du decodeur JPEG materiel (dans le BSS du core) */
enum { JPEG_WORK_SIZE = 116 * 1024 };   /* 320x240 YCbCr 4:2:0 = 115 200 octets */
uint8_t jpeg_work[JPEG_WORK_SIZE] __attribute__((aligned(32)));
static int16_t audio_buf[N_SMP];

/* Niveleur de sortie : les bandes son des films sont bien plus faibles que les jeux
 * cartouche et le haut-parleur est petit. Gain automatique jusqu'a x8 (+18 dB),
 * crete visee ~28000 : attaque immediate (jamais d'ecretage = pas de craquements),
 * relache lente (~0,4 s) pour eviter l'effet de pompe. Puis volume de la console. */
static int16_t soft_clip(int32_t y)
{
    /* au-dela de 24000 on compresse (4:1) au lieu d'ecreter net : pas de craquement */
    if (y > 30000) y = 30000 + (y - 30000) / 4;
    else if (y < -30000) y = -30000 + (y + 30000) / 4;
    if (y > 32767) y = 32767; else if (y < -32768) y = -32768;
    return (int16_t)y;
}
/* niveleur de la bande son du disque (en place), image par image.
   L'ancien suivait l'enveloppe echantillon par echantillon : sur une voix grave et forte
   (Borf dans Space Ace) le gain suivait la forme d'onde elle-meme et la deformait, puis la
   compression au-dela de 24000 gr????????sillait. Ici on connait toute l'image a l'avance (919
   echantillons) : gain calcule sur son pic, jamais de depassement ; baisse immediate,
   remontee progressive (~0,4 s) ; gain max x8 pour les films enregistres trop bas. */
static bool hp_strong;                  /* Space Ace : 400 Hz (voix de Borf trop grave pour le haut-parleur) */
static void ld_level(int16_t *buf, int n)
{
    static int32_t env = 3500, g_prev = 256 * 8;
    int32_t pk = 0;
    for (int i = 0; i < n; i++) { int32_t a = buf[i] < 0 ? -buf[i] : buf[i]; if (a > pk) pk = a; }
    if (pk > env) env = pk; else env -= env / 10;
    if (env < 100) env = 100;
    int32_t g = ((hp_strong ? 20000 : 24000) << 8) / (env < 3500 ? 3500 : env);   /* Q8 : 256 = x1 (marge avant saturation) */
    if (g > 256 * 8) g = 256 * 8;
    /* porte de bruit : un disque presque muet (souffle, pic ~200 au chargement d'Astron Belt)
       n'est pas amplifie ; le rattrapage x8 ne s'applique qu'a un vrai son (pic > 1000) */
    if (env < 500) { if (g > 256) g = 256; }
    else if (env < 1000) { int32_t gm = 256 + (256 * 8 - 256) * (env - 500) / 500; if (g > gm) g = gm; }
    if (g <= g_prev) {                               /* baisse : tout de suite (pas de depassement) */
        for (int i = 0; i < n; i++) buf[i] = soft_clip((buf[i] * g) >> 8);
    } else {                                         /* hausse : en douceur sur l'image */
        for (int i = 0; i < n; i++) {
            int32_t gi = g_prev + (g - g_prev) * i / n;
            buf[i] = soft_clip((buf[i] * gi) >> 8);
        }
    }
    g_prev = g;
}
/* coupe-bas du 2e ordre (Butterworth 250 Hz a 22 050 Hz) sur la sortie finale de tous les jeux :
   le petit haut-parleur ne rend pas les graves, qui le font seulement saturer et craquer
   (voix de Borf dans Space Ace, puces son de Bega's Battle) */
static int16_t hp_out(int32_t x)
{
    static int32_t x1, x2, y1, y2;
    int32_t y = hp_strong
        ? (int32_t)(((int64_t)15115 * (x - 2 * x1 + x2) + (int64_t)30132 * y1 - (int64_t)13945 * y2) >> 14)
        : (int32_t)(((int64_t)15579 * (x - 2 * x1 + x2) + (int64_t)31119 * y1 - (int64_t)14814 * y2) >> 14);
    x2 = x1; x1 = x; y2 = y1; y1 = y;
    return (int16_t)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
}
static void ld_volume(const int16_t *in, int16_t *out, int n, bool mute)
{
    int32_t vol = common_emu_sound_get_volume();
    for (int i = 0; i < n; i++) {
        int16_t v = hp_out(in[i]);
        out[i] = mute ? 0 : (int16_t)((v * vol) >> 8);
    }
}
static void ld_output(const int16_t *in, int16_t *out, int n, bool mute)
{
    static int16_t tmp[N_SMP];
    if (n > N_SMP) n = N_SMP;
    memcpy(tmp, in, (size_t)n * 2);
    if (hp_strong) {   /* Space Ace : aigus +6 dB (relatifs) au-dessus de ~1,5 kHz (articulation de la voix de Borf), avant le niveleur */
        static int32_t lp;
        for (int i = 0; i < n; i++) {
            int32_t x = tmp[i];
            lp += ((x - lp) * 11400) >> 15;
            int32_t y = x - lp / 2;          /* graves x0,5, aigus x1 (pas d ecretage) ; le niveleur remonte */
            tmp[i] = (int16_t)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
        }
    }
    {   /* saut : le son de la nouvelle image part du dernier echantillon joue et rejoint le sien en ~4 ms */
        static int16_t last_in;
        if (snd_declick) {
            int32_t d = last_in - tmp[0];
            const int R = n < 96 ? n : 96;
            for (int i = 0; i < R; i++) {
                int32_t y = tmp[i] + d * (R - i) / R;
                tmp[i] = (int16_t)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
            }
            snd_declick = false;
        }
        if (n > 0) last_in = tmp[n - 1];
    }
    ld_level(tmp, n);
    ld_volume(tmp, out, n, mute);
}

/* ------------------------------------------------------------------------ */
/* Donnees de scenes                                                        */
/* ------------------------------------------------------------------------ */
typedef struct {
    int32_t  start_ms;    /* -1 = pas de saut */
    uint32_t when;        /* fin de sequence (ms) */
    int16_t  target;
    uint16_t points;
    uint16_t first_act;
    uint8_t  nact, flags, scene;
} seq_t;

typedef struct {
    uint16_t from, to;
    int16_t  target;
    uint16_t points;
    uint8_t  input;
} act_t;

typedef struct {
    uint32_t hash;
    uint16_t first_seq, nseq;
    int16_t  start_alive, start_dead, game_over;
} scene_t;

static uint32_t *seq_hash;
static seq_t    *seqs;
static act_t    *acts;
static scene_t  scenes[MAX_SCENE];
static uint8_t  rows[MAX_ROWS][MAX_COLS], row_len[MAX_ROWS];
static int      nseq, nact, nscene, nrows;
static int      start_lives = 5;
static int32_t  time_offset = 0;
static int      attract_scene = -1, intro_scene = -1, final_scene = -1;

/* ------------------------------------------------------------------------ */
/* Etat (sauvegarde telle quelle)                                           */
/* ------------------------------------------------------------------------ */
enum { ST_FREE, ST_GAME, ST_SINGE, ST_ROM };   /* Action Max : core separe (gw-actionmax) */

typedef struct {
    uint32_t magic;
    int32_t  mode;
    uint32_t cur_idx, seq_elapsed, paused, ticks, score;
    int16_t  cur_scene, cur_seq, accepted, lives;
    uint8_t  inf_lives, completed_intro, rerunning, total_failed;
    uint8_t  cur_row, cur_cycle;
    uint8_t  failed[MAX_FAIL];
    uint8_t  chosen[MAX_ROWS];
} ld_state_t;

#define STATE_MAGIC 0x3254444C /* "LDT2" */
static ld_state_t st;

static bool     transitioned;     /* une sequence a demarre pendant ce tick */
static bool     last_noseek;      /* ... et elle ne faisait pas de saut     */
static uint16_t held_mask;        /* boutons maintenus (pour la triche)     */

/* ------------------------------------------------------------------------ */
/* Outils                                                                   */
/* ------------------------------------------------------------------------ */
static uint32_t fnv(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; }
    return h;
}

static inline uint32_t frames_to_ms(uint32_t n) { return (uint32_t)((uint64_t)n * 1000000 / out_fps_milli); }
static inline uint32_t ms_to_frames(uint32_t ms) { return (uint32_t)((uint64_t)ms * out_fps_milli / 1000000); }

static uint32_t video_ms_to_idx(int32_t ms)
{
    int64_t m = (int64_t)ms + time_offset;
    if (m < 0) m = 0;
    uint32_t i = (uint32_t)(((uint64_t)m * out_fps_milli + 500000) / 1000000);
    return i < hdr.frames ? i : hdr.frames - 1;
}

static inline uint32_t seg_fps(const gwld_seg_t *s) { return s->fps_milli ? s->fps_milli : disc_fps_milli; }

/* Lecteur laserdisc virtuel : image disque N -> index dans le .gwld.
   (base commune pour les futurs drivers ROM / Singe) */
uint32_t ldp_disc_to_idx(int32_t disc)
{
    if (nseg == 0) return 0;
    const gwld_seg_t *s = &segs[0];
    for (uint32_t i = 0; i < nseg; i++) {
        if (segs[i].disc_start <= disc) s = &segs[i];
        else break;
    }
    if (disc < s->disc_start) return s->idx_start;
    uint64_t rel = ((uint64_t)(uint32_t)(disc - s->disc_start) * out_fps_milli + seg_fps(s) / 2) / seg_fps(s);
    if (rel >= s->count) rel = s->count ? s->count - 1 : 0;
    return s->idx_start + (uint32_t)rel;
}

/* image du disque au-dela de la fin de la video convertie (ex. clips "extra" des paquets MP absents) :
   on montre du noir sans son au lieu de repeter la derniere image (son en boucle) */
static bool disc_beyond_video(int32_t disc)
{
    if (nseg == 0) return false;
    const gwld_seg_t *s = &segs[nseg - 1];
    int64_t end = s->disc_start + (int64_t)s->count * seg_fps(s) / out_fps_milli;
    return disc > end + 2;
}

static int32_t idx_to_disc(uint32_t idx)
{
    for (uint32_t i = 0; i < nseg; i++) {
        const gwld_seg_t *s = &segs[i];
        if (idx >= s->idx_start && idx < s->idx_start + s->count)
            return s->disc_start + (int32_t)((uint64_t)(idx - s->idx_start) * seg_fps(s) / out_fps_milli);
    }
    return (int32_t)idx;
}

static bool have_gwli = false;

/* Index .gwli cree par gwld_index.py pour les .gwld v1 (Gemini) */
static void parse_gwli(const char *text)
{
    gwld_seg_t *tmp = gw_malloc(MAX_SEG * sizeof(gwld_seg_t));
    if (!tmp) return;
    uint32_t n = 0, total = 0, fps = 24000;
    int sd; unsigned a, b, c, d;
    const char *p = text;
    char line[96];
    while (*p) {
        size_t l = 0;
        while (p[l] && p[l] != '\n' && l < sizeof(line) - 1) l++;
        memcpy(line, p, l); line[l] = 0;
        p += l; if (*p == '\n') p++;
        if (sscanf(line, "fps %u", &a) == 1) fps = a;
        else if (sscanf(line, "seg %d %u %u %u", &sd, &b, &c, &d) == 4 && n < MAX_SEG) {
            tmp[n++] = (gwld_seg_t){ sd, b, c, d };
            total += c;
        }
    }
    /* un seul segment de 1 image (paquet fait sans le .gwld) : on l'etend a tout le fichier */
    if (n == 1 && total != hdr.frames) { tmp[0].count = hdr.frames; total = hdr.frames; }
    /* index compte a 24 i/s pour une video a 23,976 (v3) ou leger ecart : on remet a l'echelle */
    if (n > 1 && total != hdr.frames && total > 0) {
        uint32_t diff = total > hdr.frames ? total - hdr.frames : hdr.frames - total;
        if (diff * 50 <= total) {
            for (uint32_t i = 0; i < n; i++)
                tmp[i].idx_start = (uint32_t)(((uint64_t)tmp[i].idx_start * hdr.frames) / total);
            for (uint32_t i = 0; i < n; i++) {
                uint32_t end = (i + 1 < n) ? tmp[i + 1].idx_start : hdr.frames;
                tmp[i].count = end > tmp[i].idx_start ? end - tmp[i].idx_start : 0;
            }
            total = hdr.frames;
        }
    }
    if (hdr.ver == 3) fps = 23976;          /* les .gwld v3 sont a 23,976 i/s */
    if (n == 0 || total != hdr.frames) {
        printf("gwli: index ignore (%lu images au lieu de %lu)\n", (unsigned long)total, (unsigned long)hdr.frames);
        gw_free(tmp); return;
    }
    /* le framefile n'est pas forcement trie : on trie par image disque */
    for (uint32_t i = 1; i < n; i++)
        for (uint32_t j = i; j > 0 && tmp[j - 1].disc_start > tmp[j].disc_start; j--) {
            gwld_seg_t t = tmp[j]; tmp[j] = tmp[j - 1]; tmp[j - 1] = t;
        }
    /* cadence 59,94 ecrite par un ancien gwld_tool (r_frame_rate d'un MPEG-2 entrelace) alors que
       les numeros d'image comptent a 29,97 : on le voit a la longueur des segments (Mad Dog II
       demarrait sur le generique de fin). Segment suivant = longueur sur le disque. */
    {
        uint32_t ok59 = 0, ok29 = 0;
        for (uint32_t i = 0; i + 1 < n; i++) {
            if (tmp[i].fps_milli < 50000 || tmp[i].count < 24) continue;
            uint64_t dl = (uint64_t)(tmp[i + 1].disc_start - tmp[i].disc_start);
            uint64_t c59 = dl * fps / tmp[i].fps_milli, c29 = dl * fps / 29970u;
            uint64_t e59 = c59 > tmp[i].count ? c59 - tmp[i].count : tmp[i].count - c59;
            uint64_t e29 = c29 > tmp[i].count ? c29 - tmp[i].count : tmp[i].count - c29;
            if (e29 < e59) ok29++; else ok59++;
        }
        if (ok29 > ok59)
            for (uint32_t i = 0; i < n; i++)
                if (tmp[i].fps_milli >= 50000) tmp[i].fps_milli = tmp[i].fps_milli / 2;
    }
    memcpy(segs, tmp, n * sizeof(gwld_seg_t));
    gw_free(tmp);
    nseg = n;
    out_fps_milli = fps;
    have_gwli = true;
    printf("gwli: %lu segments\n", (unsigned long)n);
}

static void sibling_path(const char *path, const char *ext, char *out, size_t n)
{
    strncpy(out, path, n - 8);
    out[n - 8] = 0;
    char *dot = strrchr(out, '.');
    if (dot) strcpy(dot, ext); else strcat(out, ext);
}

/* Index .gwli a cote du .gwld (ou dans le paquet .gwlp, voir app_main) */
static bool load_gwli(const char *gwld_path)
{
    char p[256];
    sibling_path(gwld_path, ".gwli", p, sizeof(p));
    FILE *f = fopen(p, "r");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *t = gw_malloc(sz + 1);
    if (t) {
        size_t got = fread(t, 1, sz, f);
        t[got] = 0;
        parse_gwli(t);
        gw_free(t);
    }
    fclose(f);
    return true;
}

/* ------------------------------------------------------------------------ */
/* Ouverture .gwld et lecture d'image                                       */
/* ------------------------------------------------------------------------ */
/* Lien "une video = plusieurs jeux" : petit .gwld qui contient
   "GWLK" + u32 version + nom du .gwld video (meme dossier), termine par 0.
   Le jeu garde ses propres .txt / .gwli / .gwlp / sauvegardes ; sans .gwli
   a lui, il prend celui de la video. */
static char linked_video[256];
static char open_err[64];

static FILE *vopen(const char *p);
static bool open_gwld(const char *path)
{
    linked_video[0] = 0;
    open_err[0] = 0;
    gwld_file = vopen(path);
    if (!gwld_file) { snprintf(open_err, sizeof(open_err), "cannot open file"); return false; }
    {
        uint8_t lk[8 + 200];
        size_t n = fread(lk, 1, sizeof(lk) - 1, gwld_file);
        if (n > 8 && memcmp(lk, "GWLK", 4) == 0) {
            lk[n] = 0;
            fclose(gwld_file);
            gwld_file = NULL;
            const char *slash = strrchr(path, '/');
            size_t dl = slash ? (size_t)(slash - path + 1) : 0;
            if (dl + strlen((char *)lk + 8) >= sizeof(linked_video)) return false;
            memcpy(linked_video, path, dl);
            strcpy(linked_video + dl, (char *)lk + 8);
            gwld_file = vopen(linked_video);
            if (!gwld_file) { snprintf(open_err, sizeof(open_err), "linked video not found"); return false; }
        } else fseek(gwld_file, 0, SEEK_SET);
    }
    if (fread(&hdr, sizeof(hdr), 1, gwld_file) != 1 || hdr.magic != 0x444C5747 || hdr.frames == 0) {
        snprintf(open_err, sizeof(open_err), "header %08lX v%lu n%lu", (unsigned long)hdr.magic,
                 (unsigned long)hdr.ver, (unsigned long)hdr.frames);
        goto fail;
    }

    if (hdr.ver == 1 || hdr.ver == 3) {
        /* v3 : meme disposition que v1, mais 23,976 images/s (au lieu de 24) */
        nseg = 1;
        segs[0] = (gwld_seg_t){ (int32_t)hdr.field3, 0, hdr.frames, 0 };
        out_fps_milli = disc_fps_milli = (hdr.ver == 3) ? 23976 : 24000;
        table_pos = 16;
        if (!load_gwli(path) && linked_video[0]) load_gwli(linked_video);
    } else if (hdr.ver == 2) {
        uint32_t fps[2];
        nseg = hdr.field3;
        if (nseg == 0 || nseg > 65536) {
            snprintf(open_err, sizeof(open_err), "v2: %lu segments?", (unsigned long)nseg);
            goto fail;
        }
        if (nseg > MAX_SEG) {                 /* beaucoup de clips : table allouee */
            segs = gw_malloc(nseg * sizeof(gwld_seg_t));
            if (!segs) { segs = segs_static; snprintf(open_err, sizeof(open_err), "v2: out of memory"); goto fail; }
        }
        if (fread(fps, 4, 2, gwld_file) != 2) { snprintf(open_err, sizeof(open_err), "v2: cannot read fps"); goto fail; }
        out_fps_milli  = fps[0] ? fps[0] : 24000;
        disc_fps_milli = fps[1] ? fps[1] : 29970;
        if (fread(segs, sizeof(gwld_seg_t), nseg, gwld_file) != nseg) {
            snprintf(open_err, sizeof(open_err), "v2: cannot read segments");
            goto fail;
        }
        table_pos = 24 + nseg * sizeof(gwld_seg_t);
    } else {
        snprintf(open_err, sizeof(open_err), "unknown version %lu", (unsigned long)hdr.ver);
        goto fail;
    }
    {   /* acces principal + chemin pour rouvrir le second acces */
        const char *vp = linked_video[0] ? linked_video : path;
        size_t l = strlen(vp);
        if (l < sizeof(vpath)) memcpy(vpath, vp, l + 1); else vpath[0] = 0;
        vcur = 0; vh[0] = gwld_file; for (int h = 1; h < NV; h++) vh[h] = NULL;
        vpos[0] = (uint32_t)ftell(gwld_file);
    }
    return true;
fail:
    fclose(gwld_file);
    gwld_file = NULL;
    return false;
}

/* Le decodeur JPEG materiel n'a de place que pour du 320x240 en 4:2:0 :
   une image 4:2:2 / 4:4:4 ou plus grande deborderait (plantage). */
static bool bad_jpeg;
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

/* ------------------------------------------------------------------------ */
/* Trois acces au meme .gwld                                                 */
/* FatFs (sans "fast seek") parcourt la chaine de clusters a chaque recherche : */
/* en avant depuis la position courante, en arriere depuis le debut du fichier. */
/* Mesure sur la carte de l'utilisateur : ~1 ms par Mo (Crime Patrol : 180 ms   */
/* pour aller de 230 a 445 Mo a chaque mort). Deux acces sont "gares" pres des  */
/* deux images ou le jeu saute le plus souvent ; ils y sont amenes petit a      */
/* petit, pendant le temps libre de chaque image ; une recherche prend l'acces */
/* le plus proche. Si un fopen echoue, on rend un acces gare (gw_fopen_spare). */
/* ------------------------------------------------------------------------ */
static uint16_t spare_cooldown;      /* tours avant de rouvrir un acces gare */
static int32_t  park_hist[16];       /* images visees par les derniers grands sauts */
static uint8_t  park_n, park_w;
static int32_t  park_seed = -1;      /* indice donne par le jeu (offsetDeath des scripts Singe) */
static int32_t  park_idx[2] = { -1, -1 };   /* images ou garer les acces libres (2 places) */
static uint32_t park_off[2];         /* leur position dans le fichier */
static bool     park_off_ok[2];
static int8_t   park_h[2] = { -1, -1 };     /* acces attribue a chaque place */
static uint32_t park_step = 1u << 20;

static uint32_t *otab;
static uint32_t ostride;             /* 1 = table complete ; 16+ = une position sur 16 (jeux Singe) */
static bool otab_tried;
/* positions exactes des dernieres images visees par un saut (table clairsemee des jeux Singe) :
   ces jeux sautent toujours vers les memes images (debut de scene, touche, rate, mort) ; sans cela
   chaque saut relisait jusqu'a 15 images (15-43 ms mesures dans Space Pirates : petits gels au tir) */
#define JC_N 32
static struct { int32_t idx; uint32_t off; } jcache[JC_N];
static uint8_t jcache_w;

/* table des positions gardee en memoire : une recherche = un seul deplacement */
static void load_otab(bool singe)
{
    if (otab_tried || !gwld_file) return;
    otab_tried = true;
    for (int k = 0; k < JC_N; k++) jcache[k].idx = -1;
    size_t freem = gw_arena_total() - gw_arena_used();
    if (!singe && freem > hdr.frames * 4 + 96 * 1024) ostride = 1;
    else {   /* jeux Singe : 16 Ko au plus, le reste est pour Lua */
        ostride = 16;
        while ((hdr.frames + ostride - 1) / ostride * 4 > 16 * 1024) ostride *= 2;
    }
    uint32_t n = (hdr.frames + ostride - 1) / ostride;
    if (ostride == 1 || freem > n * 4 + 160 * 1024) otab = gw_malloc(n * 4);
    if (!otab) return;
    static uint32_t chunk[256];
    fseek(gwld_file, table_pos, SEEK_SET);
    for (uint32_t i = 0; i < hdr.frames; i += 256) {
        uint32_t k = hdr.frames - i < 256 ? hdr.frames - i : 256;
        if (fread(chunk, 4, k, gwld_file) != k) { gw_free(otab); otab = NULL; break; }
        for (uint32_t j = 0; j < k; j++) if (((i + j) % ostride) == 0) otab[(i + j) / ostride] = chunk[j];
    }
    vpos[vcur] = (uint32_t)ftell(gwld_file);
    stream_next_idx = -1;
}

static bool vparked(int h)
{
    for (int k = 0; k < 2; k++) if (park_h[k] == h && park_off_ok[k] && vpos[h] == park_off[k]) return true;
    return false;
}
static int spare_any(void)
{
    for (int h = 0; h < NV; h++) if (h != vcur && vh[h]) return h;
    return -1;
}
/* ------------------------------------------------------------------------ */
/* Carte des clusters du .gwld. Le FatFs du firmware n'a pas le "fast seek" : une recherche suit
   la chaine de clusters (en lisant la FAT) depuis la position courante, ou depuis le DEBUT du
   fichier pour reculer. Mesure Time Gal (fichier fragmente, clusters de 4 Ko) : 46 ms pour
   58 Mo, jusqu'a ~600 ms pour un saut loin dans le fichier. On releve, en temps libre, le
   cluster de chaque Mo du fichier ; avant un saut, la structure FIL du firmware (file_table,
   trouvee en memoire AHB et verifiee a chaque usage) est placee sur le repere le plus proche :
   f_lseek ne parcourt plus qu'1 Mo au plus. Le tampon newlib (quelques centaines d'octets, pas de
   setvbuf dans l'ABI) place le FIL un peu en avant de la position du core : marges de 64 Ko. */
/* ------------------------------------------------------------------------ */
#define FIL_SZ      88                   /* FatFSFile du firmware : FIL (80) + is_open, aligne 8 */
#define FIL_SCLUST  8
#define FIL_OBJSIZE 16
#define FIL_FPTR    56
#define FIL_CLUST   64
static uint8_t  *fil_base;               /* file_table du firmware (0 = pas trouvee) */
static bool      fil_tried;
static uint32_t *clmap;                  /* paires (fptr, cluster) du FIL relevees vers chaque Mo k >= 1 */
static uint32_t  clmap_n, clmap_done, cl_sclust;
volatile uint32_t ld_clmap_dbg[4] __attribute__((used));   /* base, entrees, sauts aides, refus */

static FILE *vopen(const char *p)
{
    return fopen(p, "rb");
}
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint8_t *fil_of(FILE *f)
{
    int s = f ? f->_file - 3 : -1;
    if (!fil_base || s < 0 || s >= 8) return NULL;
    return fil_base + s * FIL_SZ;
}
/* le FIL d'un acces : objsize plausible, position = celle du core */
static bool fil_ok(const uint8_t *e, uint32_t pos)
{
    uint32_t fs = rd32(e);
    uint64_t sz = rd64(e + FIL_OBJSIZE);
    return fs >= 0x20000000u && fs < 0x40000000u && rd32(e + FIL_SCLUST) >= 2 &&
           sz >= (1u << 20) && sz < 0x100000000ull && rd64(e + FIL_FPTR) >= pos &&
           rd64(e + FIL_FPTR) <= (uint64_t)pos + 65536 && pos <= sz;
}
#ifndef HOST_BUILD
static void fil_find(void)
{
    fil_tried = true;
    /* au moins un acces loin du debut (position distinctive) */
    int h0 = -1;
    for (int h = 0; h < NV; h++) if (vh[h] && vpos[h] >= (1u << 20)) { h0 = h; break; }
    if (h0 < 0) { fil_tried = false; return; }
    int s0 = vh[h0]->_file - 3;
    if (s0 < 0 || s0 >= 8) return;
    for (uint32_t a = 0x30000000u + (uint32_t)s0 * FIL_SZ; a + FIL_SZ <= 0x3001E000u; a += 8) {
        const uint8_t *e = (const uint8_t *)a;
        if (!fil_ok(e, vpos[h0])) continue;
        uint8_t *b = (uint8_t *)(a - (uint32_t)s0 * FIL_SZ);
        bool good = true;
        for (int h = 0; h < NV && good; h++) {
            if (!vh[h]) continue;
            int s = vh[h]->_file - 3;
            if (s < 0 || s >= 8) { good = false; break; }
            const uint8_t *e2 = b + s * FIL_SZ;
            good = fil_ok(e2, vpos[h]) && rd32(e2 + FIL_SCLUST) == rd32(e + FIL_SCLUST) &&
                   rd64(e2 + FIL_OBJSIZE) == rd64(e + FIL_OBJSIZE);
        }
        if (!good) continue;
        fil_base = b;
        cl_sclust = rd32(e + FIL_SCLUST);
        clmap_n = (uint32_t)(rd64(e + FIL_OBJSIZE) >> 20);
        clmap_done = 0;
        if (clmap_n >= 2 && !(clmap = gw_malloc(clmap_n * 8))) clmap_n = 0;
        ld_clmap_dbg[0] = (uint32_t)b;
        return;
    }
}
#else
static void fil_find(void) { fil_tried = true; }
#endif
/* recherche d'un acces, aidee par la carte des clusters */
static void vfseek(int h, uint32_t off)
{
    FILE *f = vh[h];
    uint32_t k = off >> 20;
    /* repere k : position relevee <= off - 64 Ko (newlib ne doit pas croire la cible dans son tampon) */
    if (!clmap) k = 0;
    while (k >= 1 && (k > clmap_done || clmap[(k - 1) * 2] + 65536 > off)) k--;
    if (clmap && k >= 1 && (vpos[h] > off || off >= vpos[h] + (1u << 20))) {
        uint8_t *e = fil_of(f);
        if (e && fil_ok(e, vpos[h]) && rd32(e + FIL_SCLUST) == cl_sclust && f->_ur == 0) {
            /* tampon newlib vide : sinon fseek revient d'abord a la position logique (_fflush_r),
               depuis le repere, soit tout le chemin (mesure : 420 ms) */
            f->_r = 0; f->_p = f->_bf._base;
            uint64_t p = clmap[(k - 1) * 2];
            memcpy(e + FIL_FPTR, &p, 8);
            memcpy(e + FIL_CLUST, &clmap[(k - 1) * 2 + 1], 4);
            ld_clmap_dbg[2]++;
        } else ld_clmap_dbg[3]++;
    } else if (f->_ur == 0 && off + 65536 <= vpos[h]) {
        /* retour en arriere sans repere (ex. lecture de la table d'en-tete avant un saut) : tampon newlib
           vide, sinon fseek revient d'abord a la position logique (~490 Mo) en suivant la FAT depuis le
           debut du fichier = ~410 ms (Space Pirates : saccade avant le vieil homme) */
        f->_r = 0; f->_p = f->_bf._base;
    }
    fseek(f, off, SEEK_SET);
    vpos[h] = off;
}
/* releve de la carte : quelques Mo par appel avec un acces libre (temps libre) */

static bool clmap_step(void)
{
    if (!fil_tried) fil_find();
    if (!clmap || clmap_done + 1 >= clmap_n) return false;
    int p = spare_any();
    if (p < 0) return false;
    for (int k = 0; k < 2; k++) if (park_h[k] == p) park_h[k] = -1;
    for (int n = 0; n < 4 && clmap_done + 1 < clmap_n; n++) {
        uint32_t t = (clmap_done + 1) << 20;
        vfseek(p, t);
        uint8_t *e = fil_of(vh[p]);
        if (!e || !fil_ok(e, t)) { gw_free(clmap); clmap = NULL; ld_clmap_dbg[3] += 1000; return true; }
        clmap[clmap_done * 2] = (uint32_t)rd64(e + FIL_FPTR);
        clmap[clmap_done * 2 + 1] = rd32(e + FIL_CLUST);
        clmap_done++;
    }
    ld_clmap_dbg[1] = clmap_done;
    return true;
}
/* carte complete des le chargement (~1 ms par Mo de fichier, une fois) : sinon les premiers sauts
   loin dans le fichier (ex. Crime Patrol vers 499 Mo pendant "Please Wait") suivaient la FAT (~420 ms) */
void wdog_busy(void);
static void clmap_build_all(void)
{
    if (NV < 2 || !vpath[0] || !gwld_file || vcur != 0) return;
    if (!vh[1]) { if (!(vh[1] = vopen(vpath))) return; vpos[1] = 0; }
    vfseek(1, 1u << 20);
    fil_tried = false;
    fil_find();
    while (clmap_step()) wdog_busy();
}
#ifndef HOST_BUILD
static void sf_init(uint8_t *work);
#endif
static uint32_t hdr_file_size_guard(void) { return clmap_n ? (clmap_n + 1) << 20 : 0xFFFFFFFFu; }
static uint32_t vcost(int h, uint32_t off)
{
    uint32_t c = off >= vpos[h] ? off - vpos[h] : off;
    if (clmap && (off >> 20) >= 1 && (off >> 20) <= clmap_done && c > (off & 0xFFFFF)) c = off & 0xFFFFF;
    return c;
}

/* recherche absolue : on prend l'acces dont la chaine de clusters est la plus courte a suivre */
static void vseek(uint32_t off)
{
    int best = vcur;
    uint32_t bc = vcost(vcur, off);
    for (int h = 0; h < NV; h++) {
        if (h == vcur || !vh[h]) continue;
        uint32_t c = vcost(h, off);
        /* un acces gare deja en place ne sert que s'il fait vraiment gagner du temps
           (sinon on le garde pour le prochain saut, ex. retour a la scene apres une mort) */
        if (vparked(h)) c = c > 0xFFFFFFFFu - (8u << 20) ? 0xFFFFFFFFu : c + (8u << 20);
        if (c < bc) { bc = c; best = h; }
    }
    if (best != vcur) for (int k = 0; k < 2; k++) if (park_h[k] == best) park_h[k] = -1;   /* il quitte sa place */
    vcur = (uint8_t)best;
    gwld_file = vh[vcur];
    vfseek(vcur, off);
}
static size_t vread(void *b, size_t sz, size_t n)
{
    size_t r = fread(b, sz, n, gwld_file);
    vpos[vcur] += (uint32_t)(r * sz);
    return r;
}
/* gros bloc lu d'un seul coup : newlib relit par morceaux de 1 Ko (2 commandes SD chacun, ~1 ms/Ko) ; ici son tampon est
   vide puis remplace, le temps d'un remplissage, par la destination -> une lecture multi-secteurs par cluster */
static size_t vread_big(void *b, size_t n)
{
#ifndef HOST_BUILD
    FILE *f = gwld_file;
    if (f->_ur == 0 && f->_r >= 0 && f->_bf._base && f->_bf._size > 1) {
        uint8_t *d = (uint8_t *)b;
        size_t k = (size_t)f->_r < n ? (size_t)f->_r : n;
        memcpy(d, f->_p, k);
        f->_p += k; f->_r -= (int)k;
        if (n - k < 512) { k += fread(d + k, 1, n - k, f); vpos[vcur] += (uint32_t)k; return k; }
        struct __sbuf sv = f->_bf;
        uint8_t c = 0;
        f->_bf._base = d + k; f->_bf._size = (int)(n - k);
        if (fread(&c, 1, 1, f) == 1) k += (size_t)f->_r + 1;
        f->_bf = sv; f->_p = sv._base; f->_r = 0;
        vpos[vcur] += (uint32_t)k;
        return k;
    }
#endif
    return vread(b, 1, n);
}

#include "sdfast.h"
/* son du disque pris a une autre image que celle montree (musique de Cube Quest : le programme coupe le disque pendant les
   combats, ou la video fait des allers-retours) */
#ifndef HOST_BUILD
/* debut et fin de l'image idx dans le fichier (morceau de la table d'en-tete garde) */
static uint8_t sf_sec[2560] __attribute__((aligned(4)));
static bool sf_range(uint32_t idx, uint32_t *a, uint32_t *e, int w)
{
    static uint32_t tb[2][65], t0[2]; static uint8_t tn[2];
    if (idx < t0[w] || idx + 1 >= t0[w] + tn[w]) {
        const uint32_t k0 = idx >= 20 ? idx - 20 : 0, n = hdr.frames - k0 < 65 ? hdr.frames - k0 : 65;

        tn[w] = 0;
        const uint8_t *p = sf_file(table_pos + k0 * 4, sf_sec, n * 4);
        if (!p) return false;
        memcpy(tb[w], p, n * 4); t0[w] = k0; tn[w] = (uint8_t)n;
    }
    *a = tb[w][idx - t0[w]]; *e = tb[w][idx - t0[w] + 1];
    return *e > *a + 4 + N_SMP * 2;
}
#endif
static bool music_read(uint32_t idx)
{
#ifndef HOST_BUILD
    uint32_t a, e;

    if (sf_state != SF_ON || idx + 1 >= hdr.frames || !sf_range(idx, &a, &e, 1)) return false;
    const uint8_t *p = sf_file(e - N_SMP * 2, sf_sec, N_SMP * 2);
    if (!p) return false;
    memcpy(audio_buf, p, N_SMP * 2);
    return true;
#else
    (void)idx; return false;
#endif
}

/* index plus dense, construit apres le demarrage des jeux Singe (l'index de depart, une image sur 16,
   est pris avant Lua) : quand le pic memoire du jeu laisse assez de place, la table complete du fichier
   est relue par le second acces, 1 Ko par image calme, en gardant une image sur 2/4/8 -> au plus 1/3/7
   images a relire par saut au lieu de 15 */
static uint32_t *dtab, dstride, dpos;   /* table en construction, pas, entrees du fichier deja lues */
static uint16_t dwait;
static bool dense_done;
static bool dense_step(void)
{
    if (dense_done || !otab || ostride <= 2 || !gwld_file || st.mode != ST_SINGE) return false;
    /* le pic du demarrage (compilation des scripts) ne compte pas : pic mesure de ~6 s a ~12 s, marge 48 Ko ;
       si plus tard Lua ou une image manque de place, dense_release rend l'index (singe_lowmem_hook) */
    if (dwait < 300) { if (++dwait == 150) gw_arena_wpeak_reset(); return false; }
    int p = spare_any();
    if (p < 0) return false;                              /* acces libre pas (encore) ouvert */
    for (int k = 0; k < 2; k++) if (park_h[k] == p) park_h[k] = -1;
    if (!dtab) {
        size_t tot = gw_arena_total(), pk = gw_arena_wpeak();
        size_t fr = tot > pk ? tot - pk : 0;
        /* pas 1 = index complet (aucune image a relire par saut : Time Gal Singe 1 saute a chaque action) */
        for (dstride = 1; dstride < ostride; dstride *= 2)
            if ((hdr.frames + dstride - 1) / dstride * 4 + 48 * 1024 <= fr) break;
        if (dstride >= ostride || !(dtab = gw_malloc((hdr.frames + dstride - 1) / dstride * 4))) {
            dense_done = true; dtab = NULL; return false;
        }
        dpos = 0;
    }
    static uint32_t chunk[256];
    FILE *f = vh[p];
    uint32_t want = table_pos + dpos * 4;
    if (vpos[p] != want) { fseek(f, want, SEEK_SET); vpos[p] = want; }
    uint32_t k = hdr.frames - dpos < 256 ? hdr.frames - dpos : 256;
    if (fread(chunk, 4, k, f) != k) { gw_free(dtab); dtab = NULL; dense_done = true; vpos[p] = (uint32_t)ftell(f); return true; }
    vpos[p] += k * 4;
    for (uint32_t j = 0; j < k; j++) if (((dpos + j) % dstride) == 0) dtab[(dpos + j) / dstride] = chunk[j];
    dpos += k;
    if (dpos >= hdr.frames) {
        gw_free(otab); otab = dtab; ostride = dstride; dtab = NULL; dense_done = true;
        park_off_ok[0] = park_off_ok[1] = false;          /* les acces gares repartent vers leur place */
    }
    return true;
}

/* Lua (ou une image) manque de memoire : index dense moitie moins fin (compacte sur place, bloc retreci) */
static bool dense_release(void)
{
    if (dtab) { gw_free(dtab); dtab = NULL; dense_done = true; return true; }
    if (!otab || ostride >= 16) return false;
    /* un cran a la fois (1/2 -> 1/4 -> 1/8 -> 1/16) : on ne rend que la moitie de la table par manque */
    uint32_t ns = ostride * 2, n = (hdr.frames + ns - 1) / ns;
    for (uint32_t i = 0; i < n; i++) otab[i] = otab[i * 2];
    uint32_t *t = gw_realloc(otab, n * 4);
    if (t) otab = t;
    ostride = ns;
    return true;
}

/* rend un acces gare (un autre fichier doit s'ouvrir) */
static bool ld_release_one(void)
{
    int p = spare_any();
    if (p < 0) return false;
    fclose(vh[p]); vh[p] = NULL;
    for (int k = 0; k < 2; k++) if (park_h[k] == p) park_h[k] = -1;
    spare_cooldown = 240;               /* ~10 s avant de le rouvrir */
    return true;
}
static void ld_release_spare(void) { while (ld_release_one()) { } }
FILE *gw_fopen_spare(const char *path, const char *mode)
{
    FILE *f = fopen(path, mode);
    while (!f && ld_release_one()) f = fopen(path, mode);
    return f;
}

/* ou garer : les deux images (parmi les sauts recents + l'indice du jeu) qui rendent les sauts les moins chers */
static uint64_t park_cost(const int32_t *cand, int nc, int32_t t1, int32_t t2)
{
    uint64_t c = 0;
    for (int j = 0; j < nc; j++) {
        int32_t x = cand[j];
        uint32_t a = (uint32_t)(x >= t1 ? x - t1 : x);
        if (t2 >= 0) { uint32_t b = (uint32_t)(x >= t2 ? x - t2 : x); if (b < a) a = b; }
        c += a;
    }
    return c;
}
static void park_choose(void)
{
    int32_t cand[17]; int nc = 0;
    for (int i = 0; i < park_n; i++) cand[nc++] = park_hist[i];
    if (park_seed >= 0) cand[nc++] = park_seed;
    if (!nc) return;
    int32_t b1 = -1, b2 = -1; uint64_t bc = ~0ull;
    for (int i = 0; i < nc; i++) { uint64_t c = park_cost(cand, nc, cand[i], -1); if (c < bc) { bc = c; b1 = cand[i]; } }
    bc = ~0ull;
    for (int i = 0; i < nc; i++) {
        if (cand[i] == b1) continue;
        uint64_t c = park_cost(cand, nc, b1, cand[i]);
        if (c < bc) { bc = c; b2 = cand[i]; }
    }
    if (b1 != park_idx[0]) { park_idx[0] = b1; park_off_ok[0] = false; }
    if (b2 != park_idx[1]) { park_idx[1] = b2; park_off_ok[1] = false; }
}
static void park_note_jump(int32_t idx)
{
    park_hist[park_w] = idx;
    park_w = (uint8_t)((park_w + 1) & 15);
    if (park_n < 16) park_n++;
    park_choose();
}

/* un petit pas (~3 ms) d'un acces gare vers sa place ; appele quand l'image n'a pas demande de recherche */
static uint32_t park_dist(int h, uint32_t off) { return vpos[h] <= off ? off - vpos[h] : off; }
static void park_step_once(void)
{
    if (park_idx[0] < 0 || !gwld_file) return;
    for (int h = 0; h < NV; h++) {
        if (h == vcur || vh[h]) continue;
        if (spare_cooldown) { spare_cooldown--; return; }
        if (!vpath[0] || !(vh[h] = vopen(vpath))) { spare_cooldown = 240; return; }
        vpos[h] = 0;
        return;                          /* un fopen par tour suffit */
    }
    for (int k = 0; k < 2; k++) {
        if (park_idx[k] < 0 || park_off_ok[k]) continue;
        uint32_t i = (uint32_t)park_idx[k] < hdr.frames ? (uint32_t)park_idx[k] : hdr.frames - 1;
        if (otab) park_off[k] = otab[i / ostride];
        else {   /* table en tete du fichier : recherche courte */
            int p = spare_any();
            if (p < 0) return;
            for (int q = 0; q < 2; q++) if (park_h[q] == p) park_h[q] = -1;
            fseek(vh[p], table_pos + i * 4, SEEK_SET);
            if (fread(&park_off[k], 4, 1, vh[p]) != 1) { park_idx[k] = -1; return; }
            vpos[p] = table_pos + i * 4 + 4;
        }
        park_off_ok[k] = true;
        return;
    }
    /* attribution : chaque place recoit l'acces libre le moins cher a y amener */
    int sp[NV], ns = 0;
    for (int h = 0; h < NV; h++) if (h != vcur && vh[h]) sp[ns++] = h;
    if (!ns || !park_off_ok[0]) return;
    if (!(park_idx[1] >= 0 && park_off_ok[1] && ns >= 2)) {
        int b = sp[0];
        for (int q = 1; q < ns; q++) if (park_dist(sp[q], park_off[0]) < park_dist(b, park_off[0])) b = sp[q];
        park_h[0] = (int8_t)b; park_h[1] = -1;
    } else {
        uint64_t c01 = (uint64_t)park_dist(sp[0], park_off[0]) + park_dist(sp[1], park_off[1]);
        uint64_t c10 = (uint64_t)park_dist(sp[1], park_off[0]) + park_dist(sp[0], park_off[1]);
        park_h[0] = (int8_t)(c01 <= c10 ? sp[0] : sp[1]);
        park_h[1] = (int8_t)(c01 <= c10 ? sp[1] : sp[0]);
    }
    static uint8_t turn;
    int k = -1;
    for (int t = 0; t < 2; t++) {
        int q = (turn + t) & 1;
        if (park_h[q] >= 0 && park_off_ok[q] && vpos[park_h[q]] != park_off[q]) { k = q; break; }
    }
    turn ^= 1;
    if (k < 0) return;                   /* tout en place */
    int p = park_h[k];
    FILE *f = vh[p];
    if (vpos[p] > park_off[k]) { fseek(f, 0, SEEK_SET); vpos[p] = 0; return; }   /* retour au debut : gratuit */
    uint32_t next = park_off[k] - vpos[p] > park_step ? vpos[p] + park_step : park_off[k];
    uint32_t c0 = common_emu_get_dwt_cycles();
    fseek(f, next, SEEK_SET);
    uint32_t dc = common_emu_get_dwt_cycles() - c0;
    uint32_t moved = next - vpos[p];
    vpos[p] = next;
    /* pas suivant : viser ~3 ms (340 MHz) */
    if (dc > 0 && moved == park_step) {
        uint64_t st2 = (uint64_t)park_step * 1020000u / dc;
        if (st2 < 128 * 1024) st2 = 128 * 1024;
        if (st2 > 32u << 20) st2 = 32u << 20;
        park_step = (uint32_t)st2;
    }
}

/* lcd_swap ne bascule qu'au prochain retour de trame : tant que la bascule est en attente,
   le tampon "actif" est encore celui affiche -> y ecrire donne des lignes parasites a l'ecran. */
static void fb_wait_swap(void)
{
#ifndef HOST_BUILD
    uint32_t t0 = common_emu_get_dwt_cycles();
    while (lcd_is_swap_pending() && common_emu_get_dwt_cycles() - t0 < 280000u * 25u) { }
#endif
}

volatile uint16_t ld_apk[64] __attribute__((used)); volatile uint32_t ld_apk_pos __attribute__((used));
static void read_frame(uint32_t idx, bool decode)
{
    if (!gwld_file || idx >= hdr.frames) { memset(audio_buf, 0, sizeof(audio_buf)); return; }
    load_otab(st.mode == ST_SINGE);      /* normalement deja fait au demarrage */
    if (!vh[vcur]) vh[vcur] = gwld_file;
    /* meme image que le tour precedent (disque arrete, image fixe) : rien a relire.
       Sans "fast seek", revenir en arriere dans le fichier refait tout le chainage FAT. */
    static int32_t cached_idx = -1;
    static bool    cached_jpg;
    static uint32_t cached_len;
    if ((int32_t)idx == cached_idx && (!decode || cached_jpg)) {
        if (decode) {
#ifndef HOST_BUILD
            SCB_CleanDCache_by_Addr((uint32_t *)jpg_in, (cached_len + 31) & ~31);
#endif
            fb_wait_swap(); JPEG_DecodeToFrame((uint32_t)jpg_in, (uint32_t)lcd_get_active_buffer(), 0, 0, 0xFF);
        }
        if (!dense_step() && !clmap_step()) park_step_once();   /* image fixe : temps libre */
        return;
    }
    cached_idx = -1;
#ifndef HOST_BUILD
    if (sf_state == SF_ON && idx + 1 < hdr.frames) {
        static uint32_t last;
        uint32_t a, e;
        const uint32_t kr = common_emu_get_dwt_cycles();
        if (sf_range(idx, &a, &e, 0)) {
            const uint32_t jl = e - a - 4 - N_SMP * 2;
            uint8_t *p = NULL;
            if (decode && e - a + 1024 <= JPG_MAX) {
                p = sf_file(a, jpg_in, e - a);
                if (p && rd32(p) != jl) { sf_fail(30); p = NULL; }
                if (p) { memcpy(audio_buf, p + 4 + jl, N_SMP * 2); memmove(jpg_in, p + 4, jl); }
            } else if (!decode && (p = sf_file(e - N_SMP * 2, jpg_in, N_SMP * 2)) != NULL) memcpy(audio_buf, p, N_SMP * 2);
            if (p) {
                if (idx != last + 1) { snd_declick = true; prof_seek = 1; }
                last = idx;
                stream_next_idx = -1;
                ld_prof.sk[ld_prof.sk_pos++ & 7].c_data = common_emu_get_dwt_cycles() - kr;
                if (decode) {
                    const bool good = jpeg_ok(jpg_in, jl);
                    if (!good) bad_jpeg = true;
                    cached_idx = (int32_t)idx; cached_jpg = good; cached_len = jl;
                    if (good) {
                        SCB_CleanDCache_by_Addr((uint32_t *)jpg_in, (jl + 31) & ~31);
                        fb_wait_swap(); JPEG_DecodeToFrame((uint32_t)jpg_in, (uint32_t)lcd_get_active_buffer(), 0, 0, 0xFF);
                    }
                }
                return;
            }
        }
    }
#endif
    bool seeked = false;
    if ((int32_t)idx != stream_next_idx) {
        seeked = true;
        snd_declick = true;
        prof_seek = 1; prof_hops = (uint8_t)(otab && ostride > 1 ? idx % ostride : 0);
        /* grand saut (> ~8 s de video) : on le retient pour savoir ou garer le second acces */
        if (stream_next_idx < 0 || idx > (uint32_t)stream_next_idx + 200 || idx + 200 < (uint32_t)stream_next_idx)
            park_note_jump((int32_t)idx);
        volatile __typeof__(ld_prof.sk[0]) *sk = &ld_prof.sk[ld_prof.sk_pos & 7];
        ld_prof.sk_pos++;
        sk->idx = idx; sk->vpos0 = vpos[0]; sk->vpos1 = vpos[1];
        sk->tell0 = vh[0] ? (uint32_t)ftell(vh[0]) : 0xFFFFFFFF;
        sk->tell1 = vh[1] ? (uint32_t)ftell(vh[1]) : 0xFFFFFFFF;
        uint32_t k0 = common_emu_get_dwt_cycles(), k1 = k0, k2 = k0;
        if (otab && ostride == 1) { sk->off = otab[idx]; vseek(otab[idx]); k1 = k2 = common_emu_get_dwt_cycles(); }
        else if (otab && idx % ostride) {
            int jk = -1;
            for (int k = 0; k < JC_N; k++) if (jcache[k].idx == (int32_t)idx) { jk = k; break; }
            if (jk >= 0) {
                sk->off = jcache[jk].off; vseek(jcache[jk].off); k1 = k2 = common_emu_get_dwt_cycles();
                goto seek_done;
            }
            /* carte des clusters complete : la table d'en-tete se relit en ~1 ms (debut du fichier),
               puis le saut exact (repere du Mo) : plus besoin de lire jusqu'a 15 images (~80 ms) */
            if (clmap && clmap_done + 1 >= clmap_n) {
                uint32_t off = 0;
                /* morceau de table garde (lecture acceleree de Cube Quest : un petit saut a chaque tour) */
                static uint32_t tc[32], tc0; static uint8_t tcn;
                if (!tcn || idx < tc0 || idx >= tc0 + tcn) {
                    tc0 = idx >= 8 ? idx - 8 : 0;
                    vseek(table_pos + tc0 * 4);
                    tcn = (uint8_t)vread(tc, 4, hdr.frames - tc0 < 32 ? hdr.frames - tc0 : 32);
                }
                if (idx >= tc0 && idx < tc0 + tcn) off = tc[idx - tc0];
                if (off > table_pos && off < hdr_file_size_guard()) {
                    sk->off = off; vseek(off); k1 = k2 = common_emu_get_dwt_cycles();
                    jcache[jcache_w].idx = (int32_t)idx; jcache[jcache_w].off = off;
                    jcache_w = (uint8_t)((jcache_w + 1) % JC_N);
                    goto seek_done;
                }
            }
            /* une seule grande recherche (vers l'image reperee), puis on saute en avant d'image en image */
            uint32_t a = idx / ostride;
            sk->off = otab[a];
            vseek(otab[a]);
            k1 = common_emu_get_dwt_cycles();
            /* images intermediaires lues et jetees : fseek(SEEK_CUR) passe par la position du firmware
               et coutait ~70 ms chacun vers 370 Mo (mesure) ; lecture continue = ~2 ms par image */
            for (uint32_t i = a * ostride; i < idx; i++) {
                uint32_t len = 0;
                if (vread(&len, 4, 1) != 1) goto err;
                uint32_t left = len + N_SMP * 2;
                while (left) {
                    uint32_t n = left < JPG_MAX ? left : JPG_MAX;
                    if (vread(jpg_in, 1, n) != n) goto err;
                    left -= n;
                }
            }
            k2 = common_emu_get_dwt_cycles();
            jcache[jcache_w].idx = (int32_t)idx; jcache[jcache_w].off = vpos[vcur];
            jcache_w = (uint8_t)((jcache_w + 1) % JC_N);
        } else if (otab) {
            sk->off = otab[idx / ostride]; vseek(otab[idx / ostride]); k1 = k2 = common_emu_get_dwt_cycles();
        } else {
            /* morceau de la table d'en-tete garde : les boucles et petits sauts (Cube Quest, Firefox) ne la relisent pas */
            static uint32_t tb[96], tb0; static uint8_t tbn;
            if (idx < tb0 || idx >= tb0 + tbn) {
                tb0 = idx >= 32 ? idx - 32 : 0; tbn = 0;
                vseek(table_pos + tb0 * 4);
                tbn = (uint8_t)vread(tb, 4, hdr.frames - tb0 < 96 ? hdr.frames - tb0 : 96);
                if (idx >= tb0 + tbn) { tbn = 0; goto err; }
            }
            const uint32_t off = sk->off = tb[idx - tb0];
            vseek(off);
            k1 = k2 = common_emu_get_dwt_cycles();
        }
    seek_done:
        sk->used = vcur; sk->c_fseek = k1 - k0; sk->c_hops = k2 - k1;
    }
    uint32_t kd = common_emu_get_dwt_cycles();
    uint32_t jlen = 0;
    /* la longueur de l'image suivante est lue avec l'image courante (un seul bloc) */
    static uint32_t nx_len, nx_idx = 0xFFFFFFFF, nx_pos;
    if (!seeked && nx_idx == idx && nx_pos == vpos[vcur]) jlen = nx_len;
    else if (vread(&jlen, 4, 1) != 1) goto err;
    nx_idx = 0xFFFFFFFF;

    bool ok = decode && jlen <= JPG_MAX;
    if (jlen + N_SMP * 2 + 4 <= JPG_MAX) {
        const uint32_t want = jlen + N_SMP * 2;
        size_t got = vread_big(jpg_in, want + (idx + 1 < hdr.frames ? 4 : 0));
        if (got < want) goto err;
        memcpy(audio_buf, jpg_in + jlen, N_SMP * 2);
        if (got == want + 4) { memcpy(&nx_len, jpg_in + want, 4); nx_idx = idx + 1; nx_pos = vpos[vcur]; }
        goto data_done;
    }
    if (ok) { if (vread(jpg_in, 1, jlen) != jlen) goto err; }
    else {   /* image non affichee : lue quand meme (pas de fseek SEEK_CUR, voir plus haut) */
        uint32_t left = jlen;
        while (left) {
            uint32_t n = left < JPG_MAX ? left : JPG_MAX;
            if (vread(jpg_in, 1, n) != n) goto err;
            left -= n;
        }
    }

    if (vread(audio_buf, 2, N_SMP) != N_SMP) goto err;
data_done:
    if (seeked) ld_prof.sk[(ld_prof.sk_pos - 1) & 7].c_data = common_emu_get_dwt_cycles() - kd;
    stream_next_idx = idx + 1;
    if (!seeked && !dense_step() && !clmap_step()) park_step_once();

    if (ok && !jpeg_ok(jpg_in, jlen)) { ok = false; bad_jpeg = true; }
    cached_idx = (int32_t)idx; cached_jpg = ok; cached_len = jlen;
    if (ok) {
#ifndef HOST_BUILD
        SCB_CleanDCache_by_Addr((uint32_t *)jpg_in, (jlen + 31) & ~31);
#endif
        fb_wait_swap(); JPEG_DecodeToFrame((uint32_t)jpg_in, (uint32_t)lcd_get_active_buffer(), 0, 0, 0xFF);
    }
    return;
err:
    stream_next_idx = -1;
    memset(audio_buf, 0, sizeof(audio_buf));
}

/* ------------------------------------------------------------------------ */
/* Lecture du .gwls                                                         */
/* ------------------------------------------------------------------------ */
static int find_scene(const char *name)
{
    uint32_t h = fnv(name);
    for (int i = 0; i < nscene; i++) if (scenes[i].hash == h) return i;
    return -1;
}

static int find_seq(int sc, const char *name)
{
    uint32_t h = fnv(name);
    const scene_t *s = &scenes[sc];
    for (int i = s->first_seq; i < s->first_seq + s->nseq; i++) if (seq_hash[i] == h) return i;
    return -1;
}

static int16_t parse_target(int sc, const char *t, int ln, int *errors)
{
    if (strcmp(t, "_end") == 0) return T_END;
    if (strcmp(t, "_start_game") == 0) return T_START_GAME;
    if (strcmp(t, "_game_over_complete") == 0) return T_GAMEOVER_DONE;
    int s = find_seq(sc, t);
    if (s < 0) { printf("gwls:%d sequence inconnue '%s'\n", ln, t); (*errors)++; return T_BAD; }
    return (int16_t)s;
}

/* fgets maison : l'entree fgets de l'ABI n'existe pas dans tous les firmwares */
static char *gw_fgets(char *s, int size, FILE *f)
{
    int i = 0, c = EOF;
    while (i < size - 1 && (c = fgetc(f)) != EOF) {
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    s[i] = 0;
    return (i == 0 && c == EOF) ? NULL : s;
}

static bool load_scenes(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return false;

    char line[LINE_LEN], a[NAME_LEN], b[NAME_LEN], c[NAME_LEN], d[NAME_LEN], fl[8];
    int  i1, ln, errors = 0, sc = -1;
    unsigned u1, u2, u3;

    nseq = nact = nscene = nrows = 0;
    if (!seqs) {
        seq_hash = gw_malloc(MAX_SEQ * sizeof(uint32_t));
        seqs = gw_malloc(MAX_SEQ * sizeof(seq_t));
        acts = gw_malloc(MAX_ACT * sizeof(act_t));
        if (!seq_hash || !seqs || !acts) { fclose(f); return false; }
    }

    /* Passe 1 : scenes et noms de sequences */
    while (gw_fgets(line, sizeof(line), f)) {
        if (sscanf(line, " scene %31s", a) == 1) {
            if (nscene >= MAX_SCENE) { errors++; break; }
            sc = nscene++;
            scenes[sc] = (scene_t){ fnv(a), (uint16_t)nseq, 0, -1, -1, -1 };
        } else if (sc >= 0 && sscanf(line, " seq %31s", a) == 1) {
            if (nseq >= MAX_SEQ) { errors++; break; }
            seq_hash[nseq] = fnv(a);
            seqs[nseq].scene = (uint8_t)sc;
            scenes[sc].nseq++;
            nseq++;
        }
    }

    const uint32_t h_alive = fnv("start_alive"), h_dead = fnv("start_dead"), h_over = fnv("game_over");
    for (int i = 0; i < nseq; i++) {
        scene_t *s = &scenes[seqs[i].scene];
        if (seq_hash[i] == h_alive) s->start_alive = (int16_t)i;
        if (seq_hash[i] == h_dead)  s->start_dead  = (int16_t)i;
        if (seq_hash[i] == h_over)  s->game_over   = (int16_t)i;
    }

    /* Passe 2 : contenu */
    fseek(f, 0, SEEK_SET);
    int cur = -1, qn = 0;
    sc = -1; ln = 0;
    while (gw_fgets(line, sizeof(line), f)) {
        ln++;
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\r' || *p == '\n' || *p == 0) continue;

        if (sscanf(p, "gwls %u", &u1) == 1) {
            if (u1 != 2) { printf("gwls: version %u non geree\n", u1); errors++; }
        } else if (sscanf(p, "lives %u", &u1) == 1) {
            start_lives = u1 ? (int)u1 : 5;
        } else if (sscanf(p, "offset %d", &i1) == 1) {
            time_offset = i1;
        } else if (sscanf(p, "attract %31s", a) == 1) {
            attract_scene = find_scene(a);
        } else if (sscanf(p, "intro %31s", a) == 1) {
            intro_scene = find_scene(a);
        } else if (sscanf(p, "final %31s", a) == 1) {
            final_scene = find_scene(a);
        } else if (sscanf(p, "scene %31s", a) == 1) {
            sc = find_scene(a);
            cur = -1;
            qn = sc >= 0 ? scenes[sc].first_seq : 0;
        } else if (sc >= 0 && sscanf(p, "seq %31s %d %7s %u %31s %u", a, &i1, fl, &u1, b, &u2) == 6) {
            cur = qn++;                                   /* meme ordre qu'en passe 1 */
            seq_t *q = &seqs[cur];
            q->start_ms  = i1;
            q->when      = u1;
            q->target    = parse_target(sc, b, ln, &errors);
            q->points    = (uint16_t)u2;
            q->first_act = (uint16_t)nact;
            q->nact      = 0;
            q->flags     = (strchr(fl, 'k') ? F_KILLS : 0) | (strchr(fl, 's') ? F_SINGLE : 0);
        } else if (cur >= 0 && sscanf(p, "act %31s %u %u %31s %u", a, &u1, &u2, b, &u3) == 5) {
            if (nact >= MAX_ACT || seqs[cur].nact == 255) { errors++; continue; }
            int in = -1;
            for (int k = 0; k < IN_COUNT; k++) if (strcmp(a, in_names[k]) == 0) in = k;
            if (in < 0) { printf("gwls:%d entree inconnue '%s'\n", ln, a); errors++; continue; }
            acts[nact] = (act_t){ (uint16_t)u1, (uint16_t)u2, parse_target(sc, b, ln, &errors),
                                  (uint16_t)u3, (uint8_t)in };
            nact++;
            seqs[cur].nact++;
        } else if (strncmp(p, "row ", 4) == 0) {
            int n = sscanf(p, "row %31s %31s %31s %31s", a, b, c, d);
            const char *names[4] = { a, b, c, d };
            if (n < 1 || nrows >= MAX_ROWS) { errors++; continue; }
            row_len[nrows] = 0;
            for (int k = 0; k < n; k++) {
                int s = find_scene(names[k]);
                if (s < 0) { printf("gwls:%d scene inconnue '%s'\n", ln, names[k]); errors++; continue; }
                rows[nrows][row_len[nrows]++] = (uint8_t)s;
            }
            if (row_len[nrows]) nrows++;
        } else {
            printf("gwls:%d ligne ignoree\n", ln);
        }
    }
    fclose(f);

    if (attract_scene < 0 || scenes[attract_scene].start_alive < 0) { printf("gwls: pas de scene attract\n"); errors++; }
    printf("gwls: %d scenes, %d seq, %d act, %d rangees, %d erreur(s)\n", nscene, nseq, nact, nrows, errors);
    return errors == 0;
}

/* ------------------------------------------------------------------------ */
/* Logique de jeu (portage de DirkSimple / lair game.lua)                   */
/* ------------------------------------------------------------------------ */
static void choose_next_scene(bool resurrect);

static void start_sequence(int s)
{
    st.cur_seq = (int16_t)s;
    st.accepted = -1;
    st.seq_elapsed = 0;
    transitioned = true;
    last_noseek = seqs[s].start_ms < 0;
    if (!last_noseek) st.cur_idx = video_ms_to_idx(seqs[s].start_ms);
}

static void start_scene(int sc, bool resurrect)
{
    const scene_t *s = &scenes[sc];
    int q = resurrect ? s->start_dead : s->start_alive;
    if (q < 0) q = resurrect ? s->start_alive : s->start_dead;
    if (q < 0) q = s->first_seq;
    st.cur_scene = (int16_t)sc;
    start_sequence(q);
}

static void start_attract(bool after_game_over) { start_scene(attract_scene, after_game_over); }

static void game_over(bool won)
{
    if (won) { start_attract(false); return; }
    if (st.cur_scene >= 0 && scenes[st.cur_scene].game_over >= 0) start_sequence(scenes[st.cur_scene].game_over);
    else start_attract(true);
}

static void choose_next_scene(bool resurrect)
{
    int cur = st.cur_scene;

    /* 1. bilan de la salle qui vient de se terminer */
    if (cur >= 0) {
        if (cur == final_scene) {
            /* rien */
        } else if (cur == intro_scene) {
            st.completed_intro = 1;
        } else if (st.rerunning) {
            if (!resurrect && st.total_failed > 0) {           /* salle ratee enfin reussie */
                memmove(st.failed, st.failed + 1, MAX_FAIL - 1);
                st.total_failed--;
            }
            if (st.total_failed == 0) st.rerunning = 0;
        } else if (nrows > 0) {
            if (resurrect && st.total_failed < MAX_FAIL) st.failed[st.total_failed++] = (uint8_t)cur;
            if (++st.cur_row >= nrows) {
                st.cur_row = 0;
                if (st.cur_cycle + 1 < row_len[0]) st.cur_cycle++;
            }
        }
    }

    /* 2. choix de la salle suivante */
    if (!st.completed_intro && intro_scene >= 0) {
        start_scene(intro_scene, resurrect);
    } else if (st.rerunning && st.total_failed > 0) {
        start_scene(st.failed[0], resurrect);
    } else if (cur >= 0 && cur == final_scene) {
        if (resurrect) start_scene(final_scene, true);    /* on rejoue le repaire jusqu'a la victoire */
        else game_over(true);                             /* victoire ! */
    } else if (nrows == 0) {
        game_over(true);
    } else {
        int r = st.cur_row;
        if (r == nrows - 1) {
            int col = st.cur_cycle < row_len[r] ? st.cur_cycle : row_len[r] - 1;
            if (st.cur_cycle >= row_len[r] - 1 && st.total_failed > 0) {
                st.rerunning = 1;                          /* d'abord refaire les salles ratees */
                start_scene(st.failed[0], resurrect);
            } else {
                start_scene(rows[r][col], resurrect);
            }
        } else {
            int elig[MAX_COLS], n = 0;
            for (int k = 0; k < row_len[r]; k++) if (!(st.chosen[r] & (1u << k))) elig[n++] = k;
            if (n == 0) {                                  /* securite : rangee epuisee */
                st.chosen[r] = 0;
                for (int k = 0; k < row_len[r]; k++) elig[n++] = k;
            }
            int col = elig[st.ticks % n];
            st.chosen[r] |= (uint8_t)(1u << col);
            start_scene(rows[r][col], resurrect);
        }
    }
}

static void start_game(void)
{
    st.lives = (int16_t)start_lives;
    st.score = 0;
    st.completed_intro = 0;
    st.rerunning = 0;
    st.total_failed = 0;
    st.cur_row = 0;
    st.cur_cycle = 0;
    memset(st.chosen, 0, sizeof(st.chosen));
    memset(st.failed, 0, sizeof(st.failed));
    st.inf_lives = (held_mask & (1u << IN_UP)) && (held_mask & (1u << IN_LEFT));
    st.cur_scene = -1;
    choose_next_scene(false);
}

static void kill_player(void)
{
    if (!st.inf_lives) st.lives--;
    if (st.lives <= 0) game_over(false);
    else choose_next_scene(true);
}

static void check_actions(uint16_t pressed)
{
    if (st.accepted >= 0 || st.cur_seq < 0 || !pressed) return;  /* une seule entree par sequence */
    const seq_t *q = &seqs[st.cur_seq];
    uint32_t t = frames_to_ms(st.seq_elapsed);
    for (int i = 0; i < q->nact; i++) {
        const act_t *a = &acts[q->first_act + i];
        if (t >= a->from && t <= a->to && (pressed & (1u << a->input))) {
            st.accepted = (int16_t)(q->first_act + i);
            return;
        }
    }
    /* entree hors fenetre : ignoree (DirkSimple joue juste un "buzz") */
}

static void check_timeout(void)
{
    for (int guard = 0; guard < 16 && st.cur_seq >= 0; guard++) {
        const seq_t *q = &seqs[st.cur_seq];
        const act_t *a = st.accepted >= 0 ? &acts[st.accepted] : NULL;
        uint32_t t = frames_to_ms(st.seq_elapsed);

        bool done = t >= q->when;
        if (!done && a) {
            if (a->target == T_START_GAME || a->target == T_GAMEOVER_DONE) done = true;     /* interruption */
            else if (a->target >= 0 && seqs[a->target].start_ms >= 0) done = true;          /* la suite fait un saut */
        }
        if (!done) return;

        int16_t tgt = a ? a->target : q->target;
        st.score += a ? a->points : q->points;
        bool kills = q->flags & F_KILLS;

        if (tgt == T_START_GAME) start_game();
        else if (tgt == T_GAMEOVER_DONE) start_attract(true);
        else if (tgt >= 0) start_sequence(tgt);
        else if (kills) kill_player();
        else choose_next_scene(false);

        if (st.cur_seq < 0 || seqs[st.cur_seq].when != 0) return;   /* duree 0 : on enchaine tout de suite */
    }
}

static void game_tick(uint16_t pressed)
{
    st.ticks++;
    transitioned = false;
    if (st.cur_seq < 0) start_attract(false);

    check_actions(pressed);     /* entrees avant la fin de sequence, comme DirkSimple */
    check_timeout();

    const seq_t *q = &seqs[st.cur_seq];
    if (transitioned) {
        if (last_noseek && !(q->flags & F_SINGLE)) {   /* la video continue sans saut */
            st.cur_idx++;
            st.seq_elapsed = 1;
        }
    } else {
        st.seq_elapsed++;
        if (!(q->flags & F_SINGLE)) st.cur_idx++;
    }
    if (st.cur_idx >= hdr.frames) st.cur_idx = hdr.frames - 1;
}

/* ------------------------------------------------------------------------ */
/* Mode libre (reperage)                                                    */
/* ------------------------------------------------------------------------ */
static void seek_rel_ms(int32_t ms)
{
    int32_t n = (int32_t)ms_to_frames(ms < 0 ? -ms : ms);
    int32_t i = (int32_t)st.cur_idx + (ms < 0 ? -n : n);
    if (i < 0) i = 0;
    if (i >= (int32_t)hdr.frames) i = hdr.frames - 1;
    st.cur_idx = (uint32_t)i;
}

static void free_tick(const uint8_t *now, const uint8_t *prev)
{
#define EDGE(k) (now[k] && !prev[k])
    if (EDGE(ODROID_INPUT_A)) st.paused = !st.paused;
    if (EDGE(ODROID_INPUT_LEFT))  seek_rel_ms(-10000);
    if (EDGE(ODROID_INPUT_RIGHT)) seek_rel_ms(10000);
    if (EDGE(ODROID_INPUT_UP))    seek_rel_ms(60000);
    if (EDGE(ODROID_INPUT_DOWN))  seek_rel_ms(-60000);
    if (st.paused && EDGE(ODROID_INPUT_B) && st.cur_idx + 1 < hdr.frames) st.cur_idx++;
    if (!st.paused && ++st.cur_idx >= hdr.frames) st.cur_idx = 0;
#undef EDGE
}

/* viseur a la croix (jeux de tir) : position en 1/16 de pixel, accelere
 * quand on garde la direction appuyee */
static void cursor_step(const uint8_t *now, int32_t *x, int32_t *y, int32_t *speed)
{
    int dx = (now[ODROID_INPUT_RIGHT] ? 1 : 0) - (now[ODROID_INPUT_LEFT] ? 1 : 0);
    int dy = (now[ODROID_INPUT_DOWN] ? 1 : 0) - (now[ODROID_INPUT_UP] ? 1 : 0);
    if (dx || dy) { if (*speed < 14 * 16) *speed += 16; } else *speed = 5 * 16;
    *x += dx * *speed; *y += dy * *speed;
    if (*x < 0) *x = 0;
    if (*x > 319 << 4) *x = 319 << 4;
    if (*y < 0) *y = 0;
    if (*y > 239 << 4) *y = 239 << 4;
}

static void draw_hud(void)
{
    char txt[48];
    if (st.mode == ST_FREE) {
        uint32_t ms = frames_to_ms(st.cur_idx);
        snprintf(txt, sizeof(txt), "%lu:%02lu.%03lu  disc %ld%s",
                 (unsigned long)(ms / 60000), (unsigned long)(ms / 1000 % 60), (unsigned long)(ms % 1000),
                 (long)idx_to_disc(st.cur_idx), st.paused ? "  PAUSE" : "");
        odroid_overlay_draw_text(0, 0, 320, txt, 0xFFFF, 0x0000);
        return;
    }
    if (st.cur_scene < 0) return;
    if (st.cur_scene == attract_scene) {
        if ((st.ticks / 12) & 1) odroid_overlay_draw_text(112, 224, 96, "PRESS GAME", 0xFFFF, 0x0000);
    } else if (st.cur_seq == scenes[st.cur_scene].start_dead) {
        /* tableau de score pendant la resurrection, comme l'arcade */
        if (st.inf_lives) snprintf(txt, sizeof(txt), "SCORE %lu   LIVES --", (unsigned long)st.score);
        else snprintf(txt, sizeof(txt), "SCORE %lu   LIVES %d", (unsigned long)st.score, st.lives);
        odroid_overlay_draw_text(0, 0, 320, txt, 0xFFFF, 0x0000);
    }
}

/* ------------------------------------------------------------------------ */
/* Sauvegardes                                                              */
/* ------------------------------------------------------------------------ */
static bool SaveState(const char *p)
{
    if (st.mode == ST_SINGE) return false;
    FILE *f = gw_fopen_spare(p, "wb");
    if (!f) return false;
    st.magic = STATE_MAGIC;
    bool ok = fwrite(&st, sizeof(st), 1, f) == 1;
    if (ok && st.mode == ST_ROM) {
        uint32_t n = rom_state_size();
        if (!n) { fclose(f); return false; }     /* cartes sans sauvegarde d'etat */
        uint8_t *b = gw_malloc(n);
        ok = b != NULL;
        if (ok) { rom_state_save(b); ok = fwrite(b, 1, n, f) == n; gw_free(b); }
    }
    fclose(f);
    return ok;
}

static bool LoadState(const char *p)
{
    if (st.mode == ST_SINGE) return false;
    FILE *f = gw_fopen_spare(p, "rb");
    if (!f) return false;
    ld_state_t t;
    bool ok = fread(&t, sizeof(t), 1, f) == 1 && t.magic == STATE_MAGIC
              && t.mode == st.mode && t.cur_idx < hdr.frames;
    if (ok && t.mode == ST_ROM) {
        uint32_t n = rom_state_size();
        uint8_t *b = gw_malloc(n);
        ok = b && fread(b, 1, n, f) == n && rom_state_load(b, n);
        if (b) gw_free(b);
    }
    if (ok && t.mode == ST_GAME)
        ok = t.cur_seq >= 0 && t.cur_seq < nseq && t.cur_scene >= 0 && t.cur_scene < nscene
             && (t.accepted < 0 || t.accepted < nact) && t.total_failed <= MAX_FAIL
             && (nrows == 0 || (t.cur_row < nrows && t.cur_cycle < MAX_COLS));
    fclose(f);
    if (ok) { st = t; stream_next_idx = -1; }
    return ok;
}

static void *Screenshot(void) { return lcd_get_active_buffer(); }

/* --- fonctions de plateforme demandees par le moteur Singe --- */
bool gw_mkdir(const char *path) { return rg_storage_mkdir(path); }
static char ld_diag[64];     /* ligne de diagnostic affichee au lancement (bas de l'ecran) */
static int  ld_diag_t;
void gw_draw_text(int x, int y, const char *s, uint16_t color)
{
    if (x < 0) x = 0;
    if (x > 300) x = 300;
    int w = (int)strlen(s) * 8;                 /* fond noir limite au texte (pas jusqu'au bord droit) */
    if (w > 320 - x) w = 320 - x;
    if (w <= 0) return;
    odroid_overlay_draw_text((uint16_t)x, (uint16_t)y, (uint16_t)w, s, color, 0x0000);
}
/* texte sans fond (Dragon's Lair II : texte incruste du LDP-1450 par-dessus la video) : fond dessine dans une
   couleur cle puis l'image d'origine remise sous les points de cette couleur */
static void gw_draw_text_tr(int x, int y, const char *s, uint16_t color)
{
    enum { KEY = 0x0821, H = 12, WMAX = 22 * 8 };   /* petit tampon : chaque Ko du BSS manque a l'arene (Firefox) */
    static uint16_t *save;                           /* alloue au 1er appel (DL2 seulement) */
    if (!save) save = (uint16_t *)gw_malloc(H * WMAX * 2);
    if (!save) { gw_draw_text(x, y, s, color); return; }
    if (x < 0) x = 0;
    if (x > 300) x = 300;
    if (y < 0 || y > 240 - H) return;
    int w = (int)strlen(s) * 8;
    if (w > 320 - x) w = 320 - x;
    if (w > WMAX) w = WMAX;
    if (w <= 0) return;
    uint16_t *fb = (uint16_t *)lcd_get_active_buffer();
    for (int r = 0; r < H; r++) memcpy(save + r * w, fb + (y + r) * 320 + x, (size_t)w * 2);
    odroid_overlay_draw_text((uint16_t)x, (uint16_t)y, (uint16_t)w, s, color, KEY);
    for (int r = 0; r < H; r++) {
        uint16_t *d = fb + (y + r) * 320 + x, *o = save + r * w;
        for (int i = 0; i < w; i++) if (d[i] == KEY) d[i] = o[i];
    }
}

/* Identifiant du jeu : paquet .gwlp, sinon Titre.txt (ecrit par gwld_tool), sinon nom du fichier */
static void game_id(const char *path, char *out, size_t n)
{
    out[0] = 0;
    const char *pid = gwlp_id();
    if (pid && pid[0]) { strncpy(out, pid, n - 1); out[n - 1] = 0; return; }
    char p[256];
    sibling_path(path, ".txt", p, sizeof(p));
    FILE *f = fopen(p, "r");
    if (f) {
        char line[64] = { 0 };
        /* pas de fgets : absent de certaines versions de l'ABI du firmware (plantage PC=0) */
        if (fread(line, 1, sizeof(line) - 1, f) > 0) {
            size_t i = 0, j = 0;
            while (line[i] == ' ' || line[i] == '\t') i++;
            while (line[i] && line[i] > ' ' && j < n - 1) out[j++] = line[i++];
            out[j] = 0;
        }
        fclose(f);
        if (out[0]) return;
    }
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    size_t j = 0;
    while (b[j] && b[j] != '.' && j < n - 1) { out[j] = (b[j] >= 'A' && b[j] <= 'Z') ? b[j] + 32 : b[j]; j++; }
    out[j] = 0;
}

static void rom_fail(const char *err)
{
    for (int k = 0; k < 2; k++) {
        lcd_clear_buffers();
        gw_draw_text(8, 100, err, 0xF800);
        gw_draw_text(8, 116, "Put the ROMs in /bios/laserdisc/<game>/", 0xFFFF);
        lcd_swap();
    }
    for (int i = 0; i < 400; i++) { wdog_refresh(); HAL_Delay(10); }
}

/* Long calcul (chargement Lua, "please wait") : la sortie son rejoue en boucle ses 2 derniers tampons
   tant que le tour n'est pas fini (Crime Patrol : "son en boucle", "son bugue" au chargement). Apres
   30 ms sans nouveau son, on met les tampons a zero (silence) une fois. */
static uint32_t snd_last_cyc;
static bool snd_cleared;
void wdog_busy(void)
{
    wdog_refresh();
#ifndef HOST_BUILD
    if (!snd_cleared && common_emu_get_dwt_cycles() - snd_last_cyc > 340000u * 30u) {
        audio_clear_buffers();
        snd_cleared = true;
    }
#endif
}
static void snd_submitted(void) { snd_last_cyc = common_emu_get_dwt_cycles(); snd_cleared = false; }

/* Toute la memoire libre du core devient l'arene du moteur (TLSF) */
/* __CORE_BSS_END__ est declare par gw_core_bridge.h (fin du BSS du core) */
static void arena_setup(void)
{
    ram_start = ((uint32_t)&__CORE_BSS_END__ + 31) & ~31u;
    ram_init();
    size_t r = ram_get_free_size();
    if (r > 8192) {
        size_t take = (r - 4096) & ~31u;
        gw_arena_init(ram_malloc(take), take);
    }
    size_t a = ahb_get_free_size();
    if (a > 48 * 1024) { size_t take = a - 32 * 1024; gw_arena_add(ahb_malloc(take), take); }
    size_t d = dtc_get_free_size();
    if (d > 24 * 1024) { size_t take = d - 16 * 1024; gw_arena_add(dtc_malloc(take), take); }
    printf("arene : %u Ko\n", (unsigned)(gw_arena_total() / 1024));
}
/* Jeux Singe : le code des processeurs emules (Z80, 6502, 8088, 6809, 68000...) ne servira pas -> sa place (~75 Ko)
   rejoint la memoire du moteur. Le core est recharge a chaque lancement de jeu. */
static void arena_reclaim(void)
{
    extern uint8_t __RECLAIM_ITCM_START__[], __RECLAIM_ITCM_END__[], __RECLAIM_RAM_START__[], __RECLAIM_RAM_END__[];
    gw_arena_add(__RECLAIM_RAM_START__, (size_t)(__RECLAIM_RAM_END__ - __RECLAIM_RAM_START__));
    gw_arena_add(__RECLAIM_ITCM_START__, (size_t)(__RECLAIM_ITCM_END__ - __RECLAIM_ITCM_START__));
}
static void blit_ld(void) { common_ingame_overlay(); }

static void show_video_errors(void)
{
    if (!gwld_file) {
        gw_draw_text(8, 100, "Cannot read the video:", 0xF800);
        gw_draw_text(8, 112, open_err[0] ? open_err : "?", 0xFFFF);
    } else if (bad_jpeg) {
        gw_draw_text(8, 100, "Wrong video format (4:2:2):", 0xF800);
        gw_draw_text(8, 112, "convert it again with gwld_tool.py", 0xFFFF);
    }
}

/* diagnostic de demarrage (temporaire) : une ligne par etape, visible ~0,4 s */
static void diag(const char *s) { (void)s; }   /* etapes de demarrage : coupe */

/* Le disque avance par trames (59,94/s) ou a 29,97 i/s : converti en images du .gwld
   (23,976/24 i/s) il donne 0, 1 ou 2 images par tour (repetitions + sauts = saccades, et
   retours en arriere dans le fichier, tres lents sans "fast seek"). On avance donc d'une
   image par tour tant que le disque joue, en restant a +-1 image de sa position ;
   disque arrete = image exacte ; vrai saut (recherche) = on suit tout de suite. */
/* Cube Quest, Firefox : image EXACTE. ffmpeg (30 -> 24 images/s) jette une image du disque sur cinq ; calage releve sur les
   numeros graves en haut des images (bande VBI) : image k du .gwld = derniere image n du disque telle que
   n*24/29,97 + 0,30 >= k. lane = pas de 2 (Cube Quest : images paires / impaires = deux suites entrelacees, l'une filmee a
   l'envers) : une image jetee est remplacee par la precedente de la MEME suite. jumped : debut d'une scene (Firefox). */
static int32_t exact_idx(int32_t disc, int lane, bool jumped)
{
    if (!nseg) return disc < 0 ? 0 : disc;
    int64_t r = (int64_t)disc - segs[0].disc_start;
    static int64_t pos;             /* image du disque montree (pas de 2) */
    static int p_lane;
    int64_t f = seg_fps(&segs[0]), o = out_fps_milli;
    if (f == 29970) { f = 30000; o = o * 1001 / 1000; }     /* 30000/1001 exact : 29,97 derive d'une image en fin de disque */
    if (r < 0) r = 0;
    #define EX_K(n) (((n) * o * 100 + 30 * f) / (f * 100))
    int64_t k = EX_K(r);
    /* pas de 2 : une image DISPONIBLE de la suite par tour (5 pas du jeu = 4 images gardees = 4 tours) ; viser l'image
       demandee en sautait une puis tombait sur une jetee -> arret un tour sur quatre */
    if (lane) {
        const int64_t late = p_lane == lane ? (r - pos) / lane : 99;
        if (late < 0 || late > 3 || ((r - pos) & 1)) pos = EX_K(r + 1) == k && r >= lane ? r - lane : r;
        else {
            int64_t nx = pos + lane;
            if (nx >= 0 && EX_K(nx + 1) == EX_K(nx)) nx += lane;
            if (nx >= 0 && (r - nx) * lane >= 0) pos = nx;
        }
        k = EX_K(pos);
    } else if (EX_K(r + 1) == k && !jumped && k > 0) k--;       /* image jetee a la conversion */
    p_lane = lane;
    #undef EX_K
    if (k >= (int64_t)hdr.frames) k = (int64_t)hdr.frames - 1;
    return (int32_t)k;
}
static int32_t smooth_idx(int32_t target)
{
    const int32_t ahead = rom_overlay_slow() ? 0 : 1;    /* scenes entrelacees : jamais en avance (image d'une autre scene) */
    static int32_t vcur = -1, last_t = -1, last_t2 = -1;
    static uint8_t still;
    /* image fixe tenue par un aller-retour d'une image (Firefox) : ne pas la faire trembler */
    const bool rock = target == last_t2 && (target == last_t + 1 || target == last_t - 1);
    last_t2 = last_t;
    if (rock && vcur >= target - 1 && vcur <= target + 1) { last_t = target; return vcur; }
    if (vcur < 0 || target > vcur + 3 || target + 3 < vcur) { vcur = target; still = 0; }
    else {
        if (target != last_t) still = 0; else if (still < 255) still++;
        if (still >= 2) { if (vcur > target + ahead || vcur < target) vcur = target; }
        else {
            vcur++;
            if (vcur > target + ahead) vcur = target + ahead;
            else if (vcur < target - 1) vcur = target - 1;
        }
    }
    last_t = target;
    if (vcur >= (int32_t)hdr.frames) vcur = (int32_t)hdr.frames - 1;
    if (vcur < 0) vcur = 0;
    return vcur;
}

/* Veille : le firmware demonte la carte SD avant de dormir et la remonte au reveil.
   Les fichiers restes ouverts deviennent invalides, et leur fclose echoue ensuite
   en gardant l'un des 3 emplacements de fichiers du firmware -> plus rien ne s'ouvre
   (image figee sur le menu, ecran bleu, police illisible, plantages).
   Le firmware appelle sram_save juste avant de demonter la carte : on ferme tout la,
   et on rouvre au reveil. */
static bool ld_files_closed;
static void ld_close_files(void)
{
    for (int i = 0; i < NV; i++) if (vh[i]) { fclose(vh[i]); vh[i] = NULL; }
    gwld_file = NULL;
#ifndef HOST_BUILD
    sf_state = SF_OFF;                   /* carte bientot demontee */
#endif
    gwlp_suspend();
    brd_suspend();
    ld_files_closed = true;
}
static void ld_reopen_files(void)
{
    if (!ld_files_closed) return;
    ld_files_closed = false;
    if (vpath[0]) {
        vh[vcur] = vopen(vpath);
        vpos[vcur] = 0;
        gwld_file = vh[vcur];
    }
    stream_next_idx = -1;                /* prochaine image : vraie recherche */
    spare_cooldown = 240;                /* acces gares rouverts plus tard */
    park_off_ok[0] = park_off_ok[1] = false; park_h[0] = park_h[1] = -1;
    gwlp_resume();
    brd_resume();
#ifndef HOST_BUILD
    if (gwld_file) sf_init(sf_sec);    /* pas jpg_in : l'image gardee resservirait */
#endif
}

/* au reveil, le firmware remet l'horloge des reglages : on remet la notre */
static void ld_wake_up(void)
{
    ld_reopen_files();
    if (odroid_settings_cpu_oc_level_get() == 0) {
        SystemClock_Config(2);
        odroid_audio_init(odroid_audio_sample_rate_get());
        audio_start_playing(N_SMP);
    }
}

/* ------------------------------------------------------------------------ */
/* Point d'entree                                                           */
/* ------------------------------------------------------------------------ */
void ld_app_main(uint8_t load_state, uint8_t start_paused, int8_t save_slot)
{
    gw_core_bridge_init();

    if (LD_DEBUG) start_paused = 0;
    if (start_paused) {
        common_emu_state.pause_after_frames = 2;
        odroid_audio_mute(true);
    } else {
        common_emu_state.pause_after_frames = 0;
    }
    common_emu_state.frame_time_10us = 4166;   /* 24 i/s, recalcule apres lecture du .gwld */

    /* emulation de processeurs + decodage JPEG : on pousse l'horloge (340 MHz) si
       l'utilisateur ne l'a pas deja reglee (meme chose que le core Mega Drive) */
    if (odroid_settings_cpu_oc_level_get() == 0) SystemClock_Config(2);
    odroid_system_init(APPID_CORE, 22050);
    odroid_system_emu_init(&LoadState, &SaveState, &Screenshot, NULL, &ld_wake_up, &ld_close_files, NULL);

    JPEG_DecodeToFrameInit((uint32_t)jpeg_work, JPEG_WORK_SIZE);
    lcd_clear_buffers();
    diag("1 core lance");
    arena_setup();
    diag("2 memoire ok");

    /* Disque puis scenes, AVANT de charger une sauvegarde */
    memset(&st, 0, sizeof(st));
    st.cur_scene = st.cur_seq = st.accepted = -1;
    st.mode = ST_FREE;
    bool want_singe = false;
    const char *gpath = ACTIVE_FILE->path;
#if LD_DEBUG
    /* version de test : /cores/laserdisc_debug.txt (ecrit par la sonde) choisit le jeu a ouvrir,
       ex. "/roms/laserdisc/Astron Belt.gwld" ; fichier vide = jeu choisi dans le menu */
    static char dbg_path[256];
    {
        FILE *df = fopen("/cores/laserdisc_debug.txt", "r");
        if (df) {
            size_t n = fread(dbg_path, 1, sizeof(dbg_path) - 1, df);
            fclose(df);
            dbg_path[n] = 0;
            while (n && (dbg_path[n - 1] == '\n' || dbg_path[n - 1] == '\r' || dbg_path[n - 1] == ' ')) dbg_path[--n] = 0;
            if (n > 6) gpath = dbg_path;
        }
    }
#endif
#if LD_DEBUG && !defined(HOST_BUILD)
    dbg_list_bios();
#endif
    bool opened = open_gwld(gpath);
    {
        char m[64];
        if (opened) snprintf(m, sizeof(m), "3 video ok v%lu %lu img", (unsigned long)hdr.ver,
                             (unsigned long)hdr.frames);
        else snprintf(m, sizeof(m), "3 ERR v%lu %.28s", (unsigned long)hdr.ver, open_err);
        diag(m);
    }
    if (opened) {
        char sp[256];
        /* paquet .gwlp : index des clips + jeu Singe eventuel */
        sibling_path(gpath, ".gwlp", sp, sizeof(sp));
        if (gwlp_open(sp)) {
            for (int i = 0; i < gwlp_count(); i++)
                if (gwlp_type(i) == GWLP_INDEX) {
                    char *t = (char *)gwlp_load(i, NULL);
                    if (t) { parse_gwli(t); gw_free(t); }
                }
            want_singe = gwlp_kind() == GWLP_KIND_SINGE;
        } else {
            /* paquet present mais refuse : le dire au lieu de lire la video en silence */
            FILE *pf = fopen(sp, "rb");
            if (!pf) {
                /* pas de paquet a cote de la video : un jeu Singe se jouerait comme un simple film */
                const char *bn = strrchr(sp, '/');
                bn = bn ? bn + 1 : sp;
                snprintf(ld_diag, sizeof(ld_diag), "NO PACK: %.40s", bn);
                ld_diag_t = 400;
            }
            if (pf) {
                fclose(pf);
                for (int k = 0; k < 2; k++) {
                    lcd_clear_buffers();
                    gw_draw_text(8, 100, "The .gwlp pack cannot be read", 0xF800);
                    gw_draw_text(8, 112, "(core or pack too old?)", 0xFFFF);
                    lcd_swap();
                }
                for (int t = 0; t < 300; t++) { wdog_refresh(); HAL_Delay(10); }
            }
        }
        diag("4 paquet gwlp teste");
        char gid[40];
        game_id(gpath, gid, sizeof(gid));
        {
            char m[64];
            snprintf(m, sizeof(m), "5 id = %s", gid);
            diag(m);
        }
        if (want_singe) { st.mode = ST_SINGE; arena_reclaim(); }
        else if (rom_supported(gid)) {
            char err[160];
            for (int k = 0; k < 2; k++) {
                lcd_clear_buffers();
                gw_draw_text(8, 100, "Starting the game board...", 0xFFFF);
                gw_draw_text(8, 112, gid, 0xFFE0);
                lcd_swap();
            }
            if (rom_start(gid, "/bios/laserdisc", err, sizeof(err))) {
                st.mode = ST_ROM;
                hp_strong = rom_is_ace() || !strcmp(gid, "ace91");
                /* la numerotation du disque est fixee par le jeu (23,976 pour Dragon's Lair) */
                for (uint32_t i = 0; i < nseg; i++) segs[i].fps_milli = rom_disc_fps();
            } else rom_fail(err);
        } else {
            sibling_path(gpath, ".gwls", sp, sizeof(sp));
            if (load_scenes(sp)) st.mode = ST_GAME;
        }
    }

    lcd_clear_buffers();
    load_otab(st.mode == ST_SINGE);      /* avant Lua, qui prend ensuite toute la memoire libre */
    if (st.mode == ST_SINGE || st.mode == ST_ROM) {
        gw_draw_text(60, 98, "Preparing the video...", 0xFFFF); lcd_swap();
        gw_draw_text(60, 98, "Preparing the video...", 0xFFFF);
        clmap_build_all();
#ifndef HOST_BUILD
        sf_init(jpg_in);
#endif
    }
    singe_lowmem_hook = dense_release;
    if (st.mode == ST_SINGE) {
        /* premiere fois : compilation des scripts (quelques secondes) */
        gw_draw_text(60, 110, "Loading the Singe game...", 0xFFFF);
        lcd_swap();
        gw_draw_text(60, 110, "Loading the Singe game...", 0xFFFF);
        singe_start();
        /* scripts du "Framework" Singe : les morts commencent a offsetDeath */
        double od = singe_global_number("offsetDeath", -1);
        if (od > 0) { park_seed = (int32_t)ldp_disc_to_idx((int32_t)od); park_choose(); }
        lcd_clear_buffers();
    } else if (load_state) odroid_system_emu_load_state(save_slot);

    odroid_dialog_choice_t opts[] = { ODROID_DIALOG_CHOICE_LAST };
    odroid_gamepad_state_t joy;
    uint8_t now[ODROID_INPUT_MAX], prev[ODROID_INPUT_MAX];
    memset(prev, 0, sizeof(prev));

    {
        char m[64];
        snprintf(m, sizeof(m), "6 mode %d, boucle", (int)st.mode);
        diag(m);
    }
    common_emu_state.frame_time_10us = (uint16_t)(100000000ULL / out_fps_milli); /* 24 i/s -> 4166 */
    audio_start_playing(N_SMP);
    common_emu_enable_dwt_cycles();
    ld_prof.magic = 0x4650444C;   /* "LDPF" */
    uint32_t prof_t0 = common_emu_get_dwt_cycles();

    while (true) {
        wdog_refresh();
#if LD_DEBUG && !defined(HOST_BUILD)
        dbg_fpull_poll();
        SCB_CleanDCache();          /* la sonde lit la RAM sans passer par le cache */
#endif
        bool draw = common_emu_frame_loop();
        odroid_input_read_gamepad(&joy);
        {
            if (LD_DEBUG) while (ld_remote & (1u << 30)) wdog_refresh();   /* sonde : image gelee */
            uint32_t rm = ld_remote & ~(1u << ODROID_INPUT_POWER);   /* jamais la veille a distance */
            for (int k = 0; k < ODROID_INPUT_MAX; k++) if (rm & (1u << k)) joy.values[k] = 1;
        }
        /* menu / veille du firmware : il peut ouvrir des fichiers (etats, captures, reglages) ;
           on lui rend la place de l'acces video gare (rouvert ~10 s apres) */
        if (joy.values[ODROID_INPUT_MENU] || joy.values[ODROID_INPUT_VOLUME] || joy.values[ODROID_INPUT_POWER])
            ld_release_spare();
        common_emu_input_loop(&joy, opts, &blit_ld);
        common_emu_input_loop_handle_turbo(&joy);
        for (int k = 0; k < ODROID_INPUT_MAX; k++) now[k] = joy.values[k] ? 1 : 0;

        if (st.mode == ST_SINGE) {
            /* --- jeu Singe --- */
            uint32_t idx = (uint32_t)smooth_idx((int32_t)ldp_disc_to_idx(singe_disc_frame()));
            prof_seek = 0; prof_hops = 0;
            uint32_t pc0 = common_emu_get_dwt_cycles();
            if (gwld_file && disc_beyond_video(singe_disc_frame())) {
                memset(audio_buf, 0, sizeof(audio_buf));
                if (draw) { fb_wait_swap(); memset(lcd_get_active_buffer(), 0, 320 * 240 * 2); }
            } else if (gwld_file) read_frame(idx, draw);
            uint32_t pc1 = common_emu_get_dwt_cycles();
#define EDGE(k) (now[k] && !prev[k])
#define FALL(k) (!now[k] && prev[k])
            static const struct { uint8_t key, sw; } map[] = {
                { ODROID_INPUT_UP, SW_UP }, { ODROID_INPUT_DOWN, SW_DOWN },
                { ODROID_INPUT_LEFT, SW_LEFT }, { ODROID_INPUT_RIGHT, SW_RIGHT },
                { ODROID_INPUT_A, SW_BUTTON1 }, { ODROID_INPUT_B, SW_BUTTON2 },
                { ODROID_INPUT_X, SW_START1 }, { ODROID_INPUT_Y, SW_COIN1 },
                { ODROID_INPUT_START, SW_START1 }, { ODROID_INPUT_SELECT, SW_COIN1 },
            };
            /* jeu de tir : la croix deplace le viseur au lieu d'envoyer des directions */
            static int8_t gun = -1;
            static int32_t gx = 160 << 4, gy = 120 << 4, gspd = 0;
            if (gun < 0) {
                /* viseur seulement pour les jeux de tir (le Framework definit aussi onMouseMoved) */
                static const char *const guns[] = { "maddog", "wsjr", "johnny", "cp_hd", "cp2dw", "crime", "space_pirates", "spacepirates",
                                                    "lbh", "bounty", "gallagher", "fastdraw", "marbvice", "tierras", "drugwars", "platoon", "freedomfighter", "captainpower", "cpower", "/cops", NULL };
                const char *sc = gwlp_script();
                gun = 0;
                for (int k = 0; guns[k] && sc; k++) if (strstr(sc, guns[k])) gun = singe_wants_mouse() ? (singe_gun_mp() || strstr(sc, "platoon") || strstr(sc, "captainpower") || strstr(sc, "cpower") ? 2 : strstr(sc, "freedomfighter") ? 3 : 1) : 0;   /* 2 : tir = BUTTON3 ; 3 : B + croix = directions */
                /* Space Battleship Yamato : choix du niveau 2 au viseur (4 cases) ; la croix sert aussi aux actions
                   -> elle envoie les directions ET deplace le viseur (au depart dans la case "COMPLETE GAME") */
                if (sc && strstr(sc, "starblazers")) { gun = 4; gx = 80 << 4; gy = 54 << 4; }
            }
            /* gun 3 (Freedom Fighter : tir dans une zone, rares actions direction + tir) :
               B maintenu = la croix envoie des directions, le viseur ne bouge pas */
            static uint8_t dir_on[4];
            bool bmod = gun == 3 && now[ODROID_INPUT_B];
            if (gun && !bmod) {
                cursor_step(now, &gx, &gy, &gspd);
                singe_mouse_move(gx >> 4, gy >> 4);
            }
            if (gun == 3)
                for (int k = 0; k < 4; k++) {
                    uint8_t on = bmod && now[map[k].key];
                    if (on != dir_on[k]) { singe_input(map[k].sw, on); dir_on[k] = on; }
                }
            /* Captain Power : le jeu leve le bouclier quand la gachette (BUTTON3) reste tiree ~0,3 s.
               A = un tir (gachette relachee seule apres 4 images, meme si A reste appuye), B maintenu = bouclier. */
            static int8_t cpw_pad = -1;
            if (cpw_pad < 0) { const char *sc2 = gwlp_script(); cpw_pad = sc2 && (strstr(sc2, "cpower") || strstr(sc2, "captainpower")) ? 1 : 0; }
            if (cpw_pad) {
                static uint8_t tap, held;
                bool want;
                if (EDGE(ODROID_INPUT_A)) tap = 4;
                else if (tap) tap--;
                want = tap > 0 || now[ODROID_INPUT_B];
                if (EDGE(ODROID_INPUT_A) && held) { singe_input(SW_BUTTON3, false); held = 0; }   /* nouveau tir */
                if (want != held) { singe_input(SW_BUTTON3, want); held = want; }
            }
            for (size_t k = 0; k < sizeof(map) / sizeof(map[0]); k++) {
                if (gun && gun != 4 && k < 4) continue;      /* UP/DOWN/LEFT/RIGHT */
                if (cpw_pad && (map[k].key == ODROID_INPUT_A || map[k].key == ODROID_INPUT_B)) continue;
                if (gun == 3 && map[k].key == ODROID_INPUT_B) continue;
                int sw = map[k].sw;
                if (gun == 2) sw = sw == SW_BUTTON1 ? SW_BUTTON3 : sw == SW_BUTTON2 ? SW_BUTTON1 : sw;   /* A = tir, B = rechargement */
                if (EDGE(map[k].key)) singe_input(sw, true);
                if (FALL(map[k].key)) singe_input(sw, false);
                /* ecran "CHOOSE WHICH PLAYER TO CONTROL" (paquets MP) : A choisit le joueur 1 comme START */
                static bool a_start;
                if (gun && gun != 4 && map[k].key == ODROID_INPUT_A) {
                    if (EDGE(map[k].key) && singe_choose_player()) { singe_input(SW_START1, true); a_start = true; }
                    if (FALL(map[k].key) && a_start) { singe_input(SW_START1, false); a_start = false; }
                }
            }
#undef EDGE
#undef FALL
            memcpy(prev, now, sizeof(prev));
            uint32_t fs0 = ld_prof_fs_cyc;
            uint32_t pc2 = common_emu_get_dwt_cycles();
            if (draw) fb_wait_swap();
            singe_frame((uint16_t *)lcd_get_active_buffer(), draw);
            if (ld_diag_t > 0) { ld_diag_t--; if (draw) gw_draw_text(0, 230, ld_diag, 0xFFE0); }
            uint32_t pc3 = common_emu_get_dwt_cycles();
            {
                uint32_t now_c = common_emu_get_dwt_cycles();
                volatile ld_prof_ent_t *pe = &ld_prof.e[ld_prof.pos & (LD_PROF_N - 1)];
                uint32_t fs = ld_prof_fs_cyc - fs0;
                pe->idx = (uint16_t)idx;
                int sp = spare_any();
                pe->flags = (uint8_t)((draw ? 1 : 0) | (prof_seek ? 2 : 0) | (fs ? 4 : 0) | (vcur ? 8 : 0)
                                      | (sp >= 0 ? 16 : 0) | (sp >= 0 && vparked(sp) ? 32 : 0));
                pe->hops = prof_hops;
                pe->c_read = pc1 - pc0;
                pe->c_lua = pc3 - pc2;
                pe->c_fs = fs;
                pe->c_loop = now_c - prof_t0;     /* du debut du tour precedent a ici */
                if (ld_prof.count > 2 && pe->c_loop > ld_prof.worst_loop) ld_prof.worst_loop = pe->c_loop;
                prof_t0 = now_c;
                ld_prof.park_idx = park_idx[0]; ld_prof.park_seed = park_seed; ld_prof.park_step = park_step;
                ld_prof.pos = (ld_prof.pos + 1) & (LD_PROF_N - 1);
                ld_prof.count++;
            }
            if (singe_quit_requested()) odroid_system_switch_app(0);

            static int16_t mix[N_SMP];
            bool vid = singe_video_audio_on();
            /* disque et bruitages a moitie : leur somme ne s'ecrete plus avant le niveleur (Space Pirates,
               bande son enregistree a ~30000 de crete : craquements) ; le niveleur remonte l'ensemble */
            for (int i = 0; i < N_SMP; i++) mix[i] = vid ? (int16_t)(audio_buf[i] / 2) : 0;
            {   /* sonde : pic du son disque par image (bit 15 = son disque actif) */
                int32_t pk = 0;
                for (int i = 0; i < N_SMP; i++) { int32_t a = audio_buf[i] < 0 ? -audio_buf[i] : audio_buf[i]; if (a > pk) pk = a; }
                ld_apk[ld_apk_pos++ & 63] = (uint16_t)((pk > 32767 ? 32767 : pk) | (vid ? 0x8000 : 0));
            }
            singe_mix(mix, N_SMP);
            singe_advance();
            ld_output(mix, audio_get_active_buffer(), N_SMP, false);
            if (draw) { blit_ld(); lcd_swap(); }   /* image sautee : ne pas montrer l'ancien tampon */
            common_emu_sound_sync(false); snd_submitted();
            continue;
        }

        if (st.mode == ST_ROM) {
            /* --- jeu a ROM (Z80) --- */
#define EDGE(k) (now[k] && !prev[k])
#define FALL(k) (!now[k] && prev[k])
            bool ace = rom_is_ace();
            static const struct { uint8_t key, ri; } rmap[] = {
                { ODROID_INPUT_UP, RI_UP }, { ODROID_INPUT_DOWN, RI_DOWN },
                { ODROID_INPUT_LEFT, RI_LEFT }, { ODROID_INPUT_RIGHT, RI_RIGHT },
                { ODROID_INPUT_A, RI_BUTTON1 }, { ODROID_INPUT_X, RI_START1 },
                { ODROID_INPUT_Y, RI_COIN1 },
                { ODROID_INPUT_START, RI_START1 }, { ODROID_INPUT_SELECT, RI_COIN1 },   /* boutons START / SELECT de la console */
            };
            for (size_t k = 0; k < sizeof(rmap) / sizeof(rmap[0]); k++) {
                if (EDGE(rmap[k].key)) rom_input(rmap[k].ri, true);
                if (FALL(rmap[k].key)) rom_input(rmap[k].ri, false);
            }
            if (ace) {   /* Space Ace : START (X) = cadet, B = space ace */
                if (EDGE(ODROID_INPUT_X)) rom_input(RI_SKILL1, true);
                if (FALL(ODROID_INPUT_X)) rom_input(RI_SKILL1, false);
                if (EDGE(ODROID_INPUT_B)) rom_input(RI_SKILL3, true);
                if (FALL(ODROID_INPUT_B)) rom_input(RI_SKILL3, false);
            } else if (rom_has_led_scores()) {
                if (EDGE(ODROID_INPUT_B)) rom_toggle_scores();
            } else {     /* autres cartes : B = bouton 2, START (X) sert aussi de bouton 3 en jeu */
                if (EDGE(ODROID_INPUT_B)) rom_input(RI_BUTTON2, true);
                if (FALL(ODROID_INPUT_B)) rom_input(RI_BUTTON2, false);
                if (EDGE(ODROID_INPUT_X)) rom_input(RI_SKILL3, true);
                if (FALL(ODROID_INPUT_X)) rom_input(RI_SKILL3, false);
            }
#undef EDGE
#undef FALL
            memcpy(prev, now, sizeof(prev));
            /* le firmware, une fois en retard, saute toutes les images tant que l'avance n'est pas rattrapee (ecran fige) ;
               ici c'est la duree du tour qui decide (plus bas) */
            if (rom_overlay_slow()) draw = true;
            uint32_t rc0 = common_emu_get_dwt_cycles();
            rom_run_tick(out_fps_milli);
            {   int32_t tgt;
                if (rom_overlay_slow()) {
                    static int32_t dl = -1000;
                    const int32_t d = rom_disc_frame();
                    tgt = exact_idx(d, rom_disc_lane(), d > dl + 6 || d < dl);
                    dl = d;
                } else tgt = (int32_t)ldp_disc_to_idx(rom_disc_frame());
                st.cur_idx = smooth_idx(tgt);
                /* lecture acceleree (GP World x2-x3) : le lissage gardait 1 image de retard = route en avance sur
                   les voitures adverses (dans les arbres dans les virages) */
                if (rom_disc_fast()) st.cur_idx = tgt; }
            prof_seek = 0;
            uint32_t rc1 = common_emu_get_dwt_cycles();
            if (rom_disc_blank()) {   /* lecteur pas encore lance (~15 s, comme la borne : tests sur les afficheurs) */
                if (draw) {
                    /* lecteur pas encore lance par le programme : ecran noir, comme la borne */
                    fb_wait_swap(); memset(lcd_get_active_buffer(), 0, 320 * 240 * 2);
                }
            }
            else if (gwld_file) {
#ifndef HOST_BUILD
                /* lecture rapide coupee par une erreur de la carte : remise en marche ~2 s plus tard */
                static uint8_t off_n;
                if (sf_state == SF_OFF && ld_sf_dbg[3] && ld_sf_dbg[2] < 100) { if (++off_n >= 48) { off_n = 0; sf_init(sf_sec); } }
#endif
                read_frame(st.cur_idx, draw);
            }
            uint32_t rc2 = common_emu_get_dwt_cycles();
            /* tour deja trop long : pas de dessin (l'image precedente reste), sinon le son arriverait en retard */
            /* musique : elle continue a partir de la ou le disque jouait */
            static uint32_t mus_idx;
            bool music = false;
            if (rom_overlay_slow()) {
                if (rom_music()) {
                    const uint32_t m0 = ldp_disc_to_idx(16100), m1 = ldp_disc_to_idx(27800);
                    if (mus_idx < m0 || mus_idx >= m1) mus_idx = m0;
                    music = music_read(mus_idx);
                    mus_idx++;
                } else if (rom_disc_audio_on()) mus_idx = st.cur_idx + 1;
                rc2 = common_emu_get_dwt_cycles();
                brd_load(rc2 - rc1, rc0);          /* calcul 3D de Cube Quest : tout le temps qui reste */
            }
            if (draw && rom_overlay_slow() && rc2 - rc0 > 340000u * rom_overlay_slow()) draw = false;
            if (draw) { fb_wait_swap(); rom_draw_overlay((uint16_t *)lcd_get_active_buffer()); }   /* graphismes de la carte */ uint32_t rc3 = common_emu_get_dwt_cycles();
            rom_draw_scores(brd_text_transparent() ? gw_draw_text_tr : gw_draw_text);
            show_video_errors();
            static int16_t rmix[N_SMP];
            static uint32_t last_idx = 0xFFFFFFFF;
            static int32_t gain = 0;              /* 0..256, fondu pour eviter les clics */
            bool vid = rom_disc_audio_on();
            /* image figee alors que le lecteur "joue" (fin de la video convertie atteinte, ex. Star
               Blazer apres la piece) : on rejouerait le meme bloc de son -> bourdonnement strident */
            static uint8_t same_n;
            /* vrai saut seulement (recherche) : l'image avance de 0 a 2 par tour en lecture normale */
            bool jump = st.cur_idx > last_idx + 30 || st.cur_idx + 30 < last_idx;   /* vraie recherche seulement */
            {   /* l'image n'avance plus (arret sur image, ou oscillation de +-1 autour d'elle) : ne pas rejouer les
                   memes blocs de son */
                static uint32_t hi_idx;
                if (jump || st.cur_idx > hi_idx || st.cur_idx + 4 < hi_idx) { hi_idx = st.cur_idx; same_n = 0; }
                else if (same_n < 255) same_n++;
                if (same_n >= 2) vid = false;
            }
            if (music) { vid = true; jump = false; snd_declick = false; }   /* musique suivie : l'image saute, pas le son */
            {   static bool mus0; if (music != mus0) snd_declick = true; mus0 = music; }
            last_idx = st.cur_idx;
            int32_t target = vid ? 256 : 0;
            for (int i = 0; i < N_SMP; i++) {
                if (gain < target) gain += 16; else if (gain > target) gain -= 16;
                if (gain > 256) gain = 256;
                if (gain < 0) gain = 0;
                rmix[i] = (int16_t)((audio_buf[i] * gain) >> 8);
            }
            {   /* saut : la nouvelle image part du dernier echantillon joue et rejoint le sien en ~6 ms (pas de "clac") */
                static int16_t rlast;
                if (jump || snd_declick) {
                    int32_t d = rlast - rmix[0];
                    for (int i = 0; i < 128; i++) {
                        int32_t y = rmix[i] + d * (128 - i) / 128;
                        rmix[i] = (int16_t)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
                    }
                    snd_declick = false;
                }
                rlast = rmix[N_SMP - 1];
            }
            int32_t pk_raw = 0, pk_lvl = 0;
            for (int i = 0; i < N_SMP; i++) { int32_t a = audio_buf[i] < 0 ? -audio_buf[i] : audio_buf[i]; if (a > pk_raw) pk_raw = a; }
            ld_level(rmix, N_SMP);                /* on nivelle le disque seul, puis on ajoute les puces son */
            for (int i = 0; i < N_SMP; i++) { int32_t a = rmix[i] < 0 ? -rmix[i] : rmix[i]; if (a > pk_lvl) pk_lvl = a; }
            rom_mix(rmix, N_SMP, 22050);
            {   /* journal (jeux a ROM) : c_lua = temps du processeur emule, c_fs = pic brut << 16 | pic apres niveleur */
                uint32_t now_c = common_emu_get_dwt_cycles();
                volatile ld_prof_ent_t *pe = &ld_prof.e[ld_prof.pos & (LD_PROF_N - 1)];
                pe->idx = (uint16_t)st.cur_idx;
                pe->flags = (uint8_t)((draw ? 1 : 0) | (prof_seek ? 2 : 0) | (vid ? 64 : 0) | (jump ? 128 : 0));
                pe->hops = (uint8_t)(gain >> 1);
                pe->c_read = rc2 - rc1; pe->c_lua = rc1 - rc0; pe->c_fs = LD_DEBUG ? rc3 - rc2 : ((uint32_t)pk_raw << 16) | (uint32_t)pk_lvl;
                pe->c_loop = now_c - prof_t0; prof_t0 = now_c;
                
                ld_prof.pos = (ld_prof.pos + 1) & (LD_PROF_N - 1); ld_prof.count++;
            }
            ld_volume(rmix, audio_get_active_buffer(), N_SMP, false);
            if (draw) { blit_ld(); lcd_swap(); }   /* image sautee : ne pas montrer l'ancien tampon */
            common_emu_sound_sync(false); snd_submitted();
            continue;
        }

        /* 1. image courante (+ son audio) */
        bool silent = (st.mode == ST_FREE && st.paused);
        if (gwld_file) read_frame(st.cur_idx, draw);
        if (draw && gwld_file) draw_hud();
        show_video_errors();

        /* 2. entrees */
#define EDGE(k) (now[k] && !prev[k])
        bool up = now[ODROID_INPUT_UP], dn = now[ODROID_INPUT_DOWN];
        bool lf = now[ODROID_INPUT_LEFT], rt = now[ODROID_INPUT_RIGHT];
        bool e_up = EDGE(ODROID_INPUT_UP), e_dn = EDGE(ODROID_INPUT_DOWN);
        bool e_lf = EDGE(ODROID_INPUT_LEFT), e_rt = EDGE(ODROID_INPUT_RIGHT);
        uint16_t pressed = 0;
        if (e_up) pressed |= 1u << IN_UP;
        if (e_dn) pressed |= 1u << IN_DOWN;
        if (e_lf) pressed |= 1u << IN_LEFT;
        if (e_rt) pressed |= 1u << IN_RIGHT;
        if (EDGE(ODROID_INPUT_A) || EDGE(ODROID_INPUT_B)) pressed |= 1u << IN_ACTION;
        if (EDGE(ODROID_INPUT_X)) pressed |= 1u << IN_START;
        if (up && lf && (e_up || e_lf)) pressed |= 1u << IN_UPLEFT;
        if (up && rt && (e_up || e_rt)) pressed |= 1u << IN_UPRIGHT;
        if (dn && lf && (e_dn || e_lf)) pressed |= 1u << IN_DOWNLEFT;
        if (dn && rt && (e_dn || e_rt)) pressed |= 1u << IN_DOWNRIGHT;
        held_mask = (up ? 1u << IN_UP : 0) | (dn ? 1u << IN_DOWN : 0) |
                    (lf ? 1u << IN_LEFT : 0) | (rt ? 1u << IN_RIGHT : 0);
#undef EDGE

        /* 3. avancer le disque / la logique */
        if (gwld_file) {
            if (st.mode == ST_FREE) free_tick(now, prev);
            else game_tick(pressed);
        }
        memcpy(prev, now, sizeof(prev));

        /* 4. audio (silence sur image fixe ou pause) */
        bool still = st.mode == ST_GAME && st.cur_seq >= 0 && (seqs[st.cur_seq].flags & F_SINGLE);
        ld_output(audio_buf, audio_get_active_buffer(), N_SMP, silent || still);

        if (draw) { blit_ld(); if (ld_diag_t > 0) gw_draw_text(0, 230, ld_diag, 0xF800); lcd_swap(); }
        if (ld_diag_t > 0) ld_diag_t--;
        common_emu_sound_sync(false); snd_submitted();
    }
}
