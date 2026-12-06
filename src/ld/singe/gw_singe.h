/* gw_singe.h : interface du moteur Singe du core laserdisc */
#ifndef GW_SINGE_H
#define GW_SINGE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

/* ---- memoire (TLSF) ---- */
void   gw_arena_init(void *mem, size_t bytes);
void   gw_arena_add(void *mem, size_t bytes);
size_t gw_arena_total(void);
size_t gw_arena_used(void);
size_t gw_arena_peak(void);
size_t gw_arena_wpeak(void);
void   gw_arena_wpeak_reset(void);
void  *gw_malloc(size_t n);
void   gw_free(void *p);
void  *gw_realloc(void *p, size_t n);

/* ---- paquet .gwlp ---- */
enum { GWLP_KIND_INDEX = 0, GWLP_KIND_SINGE = 1, GWLP_KIND_ROM = 2 };
enum { GWLP_SCRIPT = 1, GWLP_IMAGE = 2, GWLP_FONT = 3, GWLP_SOUND = 4, GWLP_DATA = 5, GWLP_INDEX = 6 };
typedef struct {
    uint32_t raw, extra, off, stored;
    uint16_t w, h, sw, sh;
    uint8_t  type, comp;
} gwlp_info_t;

bool        gwlp_open(const char *path);
void        gwlp_suspend(void);                      /* veille : fermer le paquet (SD demontee) */
void        gwlp_resume(void);
uint32_t    gwlp_kind(void);
const char *gwlp_id(void);
const char *gwlp_script(void);
FILE       *gwlp_file(void);
int         gwlp_count(void);
const char *gwlp_name(int i);
int         gwlp_type(int i);
int         gwlp_find(const char *path);
void        gwlp_info(int i, gwlp_info_t *o);
uint8_t    *gwlp_load(int i, uint32_t *out_size);
void        gw_norm_path(const char *in, char *out, size_t outsz);
uint32_t    gw_hash(const char *s);
FILE       *gw_game_fopen(const char *vpath, const char *mode);

/* ---- moteur ---- */
/* Codes d'entree Singe (SWITCH_*) */
enum { SW_UP = 0, SW_LEFT = 1, SW_DOWN = 2, SW_RIGHT = 3, SW_START1 = 4, SW_START2 = 5,
       SW_BUTTON1 = 6, SW_BUTTON2 = 7, SW_BUTTON3 = 8, SW_COIN1 = 9, SW_COIN2 = 10 };

bool        singe_start(void);                 /* le paquet doit etre ouvert */
bool        singe_wants_mouse(void);
extern bool (*singe_lowmem_hook)(void);   /* Lua manque de memoire : le core rend de la place (vrai si rendu) */
bool        singe_choose_player(void);  /* ecran MP "CHOOSE WHICH PLAYER" affiche */
bool        singe_gun_mp(void);        /* jeu au pistolet "MP" : detente = BUTTON3 */
double      singe_global_number(const char *name, double def);
FILE       *gw_fopen_spare(const char *path, const char *mode);   /* fopen qui rend l'acces video gare si besoin (main.c) */
void        singe_mouse_move(int x, int y);   /* pixels ecran 320x240 */
void        singe_input(int sw, bool pressed);
void        singe_frame(uint16_t *fb, bool draw); /* onOverlayUpdate + dessin */
void        singe_advance(void);               /* une image de 1/24 s */
int32_t     singe_disc_frame(void);
bool        singe_video_audio_on(void);
void        singe_mix(int16_t *out, int n);    /* ajoute les sons du jeu */
bool        singe_running(void);
bool        singe_quit_requested(void);
const char *singe_error(void);

/* fournis par la plateforme (core ou banc d'essai PC) */
bool gw_mkdir(const char *path);
void gw_draw_text(int x, int y, const char *s, uint16_t color);   /* police du firmware */

#endif
