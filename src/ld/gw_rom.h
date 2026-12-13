/* Jeux a ROM (processeur emule) :
 *   rom_lair.c   : Dragon's Lair / Space Ace / DLE / SAE (Z80, AY-3-8910, LD-V1000, scores a LED)
 *   rom_boards.c : Super Don Quix-ote, Sega (Astron Belt, Star Blazer, Galaxy Ranger, Cobra Command),
 *                  Esh's Aurunmilla, Interstellar, Data East (Bega's Battle, Road Blaster) */
#ifndef GW_ROM_H
#define GW_ROM_H
#include <stdint.h>
#include <stdbool.h>

enum {
    RI_UP, RI_DOWN, RI_LEFT, RI_RIGHT, RI_START1, RI_START2,
    RI_BUTTON1, RI_COIN1, RI_SKILL1, RI_SKILL2, RI_SKILL3, RI_BUTTON2, RI_COUNT
};

/* id : "lair", "ace", "sae", "dle11", "dle20", "dle21", "lair_f", "lair_e", "ace_a2", "ace_a"
 * roms lues dans <bios_dir>/<dossier>/ ; renvoie false et remplit err si echec */
bool        rom_supported(const char *id);
bool        rom_start(const char *id, const char *bios_dir, char *err, int errlen);
bool        rom_is_ace(void);
void        rom_input(int ri, bool down);
void        rom_run_tick(uint32_t out_fps_milli);  /* emule 1 image d'affichage */
int32_t     rom_disc_frame(void);
bool        rom_disc_audio_on(void);               /* disque en lecture et son actif */
bool        rom_disc_blank(void);                  /* lecteur pas encore lance (mise sous tension) : ecran noir */
void        rom_mix(int16_t *buf, int n, int rate);  /* ajoute le son AY-3-8910 */
void        rom_draw_scores(void (*text)(int x, int y, const char *s, uint16_t c));
void        rom_toggle_scores(void);
uint16_t    rom_debug_pc(void);
uint32_t    rom_disc_fps(void);       /* cadence de numerotation du disque (i/s x 1000) */
uint32_t    rom_debug_fields(void);
void        rom_draw_overlay(uint16_t *fb);         /* graphismes de la carte par-dessus la video */
bool        rom_has_led_scores(void);              /* Dragon's Lair / Space Ace : B affiche les scores */

/* etat pour sauvegarde */
uint32_t    rom_state_size(void);
void        rom_state_save(uint8_t *dst);
bool        rom_state_load(const uint8_t *src, uint32_t n);

/* cartes de rom_boards.c (appelees par rom_lair.c) */
bool        brd_supported(const char *id);
bool        brd_start(const char *id, const char *bios_dir, char *err, int errlen);
void        brd_input(int ri, bool down);
void        brd_run_tick(uint32_t out_fps_milli);
int32_t     brd_disc_frame(void);
uint32_t    brd_disc_fps(void);
bool        brd_disc_fast(void);
uint8_t     brd_overlay_slow(void);
int         rom_disc_lane(void);       /* Cube Quest : video lue une image sur deux (+2 / -2), sinon 0 */
bool        rom_music(void);           /* Cube Quest en partie, disque muet : musique */
void        brd_load(uint32_t cyc, uint32_t t0);       /* temps de lecture de la video (Cube Quest : le calcul 3D prend le reste) */
bool        rom_disc_fast(void);
uint8_t     rom_overlay_slow(void);   /* superposition longue : duree du tour (ms) au-dela de laquelle on ne dessine plus ; 0 = sans */
bool        brd_disc_audio_on(void);
uint16_t    brd_debug_pc(void);
void        brd_mix(int16_t *buf, int n, int rate);
void        brd_draw_overlay(uint16_t *fb);
void        brd_suspend(void);
void        brd_resume(void);
void        brd_draw_text(void (*text)(int x, int y, const char *s, uint16_t c));   /* textes (Thayer's Quest) */
bool        brd_text_transparent(void);   /* textes sans fond (Dragon's Lair II) */
#endif
