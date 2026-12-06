/*
 * Action Max core for Game & Watch retro-go SD : entry point.
 *
 *   - <game>.gwld alone           -> Action Max tape (actionmax.c : light gun on the D-pad)
 *   - <game>.gwld + <game>.gwlp   -> Singe game (Captain Power, Video Driver) played by the
 *                                    Singe engine of the laserdisc core (src/ld/, copied by
 *                                    scripts/sync_laserdisc.py)
 */
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

#include "common.h"
#include "rom_manager.h"

#ifndef HOST_BUILD
#include "gw_core_bridge.h"
#else
#include "host_compat.h"
#endif

void am_main(uint8_t load_state, uint8_t start_paused, int8_t save_slot);
void ld_app_main(uint8_t load_state, uint8_t start_paused, int8_t save_slot);

static bool has_pack(const char *path)
{
    char p[300];
    size_t n = strlen(path);
    if (n + 6 > sizeof(p)) return false;
    memcpy(p, path, n + 1);
    char *dot = strrchr(p, '.'), *sl = strrchr(p, '/');
    if (!dot || (sl && dot < sl)) dot = p + n;
    strcpy(dot, ".gwlp");
    FILE *f = fopen(p, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

void app_main(uint8_t load_state, uint8_t start_paused, int8_t save_slot)
{
    if (has_pack(ACTIVE_FILE->path)) ld_app_main(load_state, start_paused, save_slot);
    else am_main(load_state, start_paused, save_slot);
}
