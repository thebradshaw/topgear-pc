// Best times (an enhancement, off by default): the course preview's "LAP RECORD" shows the
// players' own best race time on the course instead of the game's record, which starts
// from a fixed table at every power on and can be set by a computer car. A course not raced
// yet shows "NONE" (the sprite font has no dash).
//
// Times are noted after every race (with the setting on or off, so turning it on shows
// races already run) when the results are drawn: player 1's finishing time, and player 2's
// in a 2-player race. A best ghost race (ghost.c) counts too. They are the game's own race
// clock in frames, kept with the settings by the frontend.

#include "port.h"
#include "variables.h"

bool tg_port_best_times;
uint16_t tg_port_best[TG_BEST_COURSES];
bool tg_port_best_changed;

void tg_port_best_note(uint16_t course, uint16_t time) {
  if(course >= TG_BEST_COURSES || time == 0 || (time & 0x8000)) return;  // not finished
  uint16_t* b = &tg_port_best[course];
  if(*b == 0 || time < *b) {
    *b = time;
    tg_port_best_changed = true;
  }
}

uint16_t tg_port_best_time(uint16_t course) {
  if(course >= TG_BEST_COURSES) return 0;
  uint16_t t = tg_port_best[course];
  const TgGhostLap* g = &tg_port_ghosts[course];
  if(g->count > 0 && g->time != 0 && !(g->time & 0x8000) && (t == 0 || g->time < t)) t = g->time;
  return t;
}
