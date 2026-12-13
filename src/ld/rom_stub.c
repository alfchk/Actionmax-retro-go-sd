/* rom_stub.c : this core has no arcade boards.
   These answers keep ld_main.c (Singe player) linking without them. */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include "gw_rom.h"

bool     rom_supported(const char *id) { (void)id; return false; }
bool     rom_start(const char *id, const char *bios_dir, char *err, int errlen)
{ (void)id; (void)bios_dir; if (err && errlen > 0) snprintf(err, (size_t)errlen, "no arcade boards in this core"); return false; }
bool     rom_is_ace(void) { return false; }
void     rom_input(int ri, bool down) { (void)ri; (void)down; }
void     rom_run_tick(uint32_t f) { (void)f; }
int32_t  rom_disc_frame(void) { return 0; }
bool     rom_disc_audio_on(void) { return false; }
bool     rom_disc_blank(void) { return false; }
void     rom_mix(int16_t *b, int n, int r) { (void)b; (void)n; (void)r; }
void     rom_draw_scores(void (*t)(int, int, const char *, uint16_t)) { (void)t; }
void     rom_toggle_scores(void) { }
uint16_t rom_debug_pc(void) { return 0; }
uint32_t rom_disc_fps(void) { return 29970; }
uint32_t rom_debug_fields(void) { return 0; }
void     rom_draw_overlay(uint16_t *fb) { (void)fb; }
bool     rom_has_led_scores(void) { return false; }
uint32_t rom_state_size(void) { return 0; }
void     rom_state_save(uint8_t *d) { (void)d; }
bool     rom_state_load(const uint8_t *s, uint32_t n) { (void)s; (void)n; return false; }
bool     rom_disc_fast(void) { return false; }
void     brd_suspend(void) { }
void     brd_resume(void) { }
void     brd_draw_text(void (*t)(int, int, const char *, uint16_t)) { (void)t; }
bool     brd_text_transparent(void) { return false; }
uint8_t  rom_overlay_slow(void) { return 0; }
void     brd_load(uint32_t c, uint32_t t0) { (void)c; (void)t0; }
int      rom_disc_lane(void) { return 0; }
bool     rom_music(void) { return false; }
