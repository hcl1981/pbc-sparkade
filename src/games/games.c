/* games.c -- the games, in the order of the launcher (as on sparkade.de). */
#include "../sp.h"

extern const sp_game_t game_zyklo;
extern const sp_game_t game_plasmacut;
extern const sp_game_t game_orbitax;
extern const sp_game_t game_volthop;
extern const sp_game_t game_slingz;
extern const sp_game_t game_warprush;
extern const sp_game_t game_zapbrick;
extern const sp_game_t game_bastionz;
extern const sp_game_t game_neonbite;
extern const sp_game_t game_serpex;
extern const sp_game_t game_synapse;
extern const sp_game_t game_fluxpair;
extern const sp_game_t game_neondrift;
extern const sp_game_t game_vectorjet;
extern const sp_game_t game_drainline;
extern const sp_game_t game_conquerx;
extern const sp_game_t game_apexwire;
extern const sp_game_t game_cavex;
extern const sp_game_t game_skyhop;

const sp_game_t *const sp_games[] = {
    &game_zyklo,
    &game_plasmacut,
    &game_orbitax,
    &game_volthop,
    &game_slingz,
    &game_warprush,
    &game_zapbrick,
    &game_bastionz,
    &game_neonbite,
    &game_serpex,
    &game_synapse,
    &game_fluxpair,
    &game_neondrift,
    &game_vectorjet,
    &game_drainline,
    &game_conquerx,
    &game_apexwire,
    &game_cavex,
    &game_skyhop,
};
const int sp_game_count = (int)(sizeof sp_games / sizeof sp_games[0]);
