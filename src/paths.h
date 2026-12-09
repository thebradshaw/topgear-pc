// Where the launcher and the game keep their files (portable).
//
// Everything they write (settings.txt, launcher.txt, progress.txt, password2.txt, ghosts*.bin,
// controls.txt, wheel.txt, recordings/) lives next to the executables, so the whole folder can be
// copied to another PC or a USB stick and keeps working. Only when that folder can't be written
// (say, under Program Files) do they fall back to the per-user folder older versions used
// (%APPDATA%\topgear-pc\Top Gear on Windows).
//
// Files left in that old per-user folder by earlier versions are moved over once.
#ifndef TG_PATHS_H
#define TG_PATHS_H

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <SDL3/SDL.h>

#define TG_PREF_ORG "topgear-pc"
#define TG_PREF_APP "Top Gear"

// Files earlier versions wrote to the per-user folder.
static const char* const kTgMigratedFiles[] = {
  "settings.txt", "launcher.txt", "progress.txt", "password2.txt", "ghosts.bin", "ghosts2.bin", "ghosts3.bin",
};

static bool tg_path_is_file(const char* path) {
  SDL_PathInfo info;
  return SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE;
}

// The per-user folder SDL_GetPrefPath would give, worked out without creating it.
static bool tg_old_pref_dir(char* out, size_t size) {
#ifdef _WIN32
  const char* appdata = SDL_getenv("APPDATA");
  if(appdata == NULL || !appdata[0]) return false;
  snprintf(out, size, "%s\\%s\\%s\\", appdata, TG_PREF_ORG, TG_PREF_APP);
#else
  const char* xdg = SDL_getenv("XDG_DATA_HOME");
  const char* home = SDL_getenv("HOME");
  if(xdg && xdg[0]) snprintf(out, size, "%s/%s/%s/", xdg, TG_PREF_ORG, TG_PREF_APP);
  else if(home && home[0]) snprintf(out, size, "%s/.local/share/%s/%s/", home, TG_PREF_ORG, TG_PREF_APP);
  else return false;
#endif
  return true;
}

// Can files be created in this folder? (Writes and removes a small probe file.)
static bool tg_dir_writable(const char* dir) {
  char probe[2400];
  snprintf(probe, sizeof(probe), "%s.tg-write-test", dir);
  FILE* f = fopen(probe, "wb");
  if(f == NULL) return false;
  bool ok = fputc('x', f) != EOF;
  ok = fclose(f) == 0 && ok;
  SDL_RemovePath(probe);
  return ok;
}

// Moves the old per-user files into dir (copy, check, then delete the original). A file that
// already exists in dir wins and the old one is left alone.
static void tg_migrate_old_files(const char* dir) {
  char old[2048];
  if(!tg_old_pref_dir(old, sizeof(old))) return;
  if(strcmp(old, dir) == 0) return;
  SDL_PathInfo info;
  if(!SDL_GetPathInfo(old, &info) || info.type != SDL_PATHTYPE_DIRECTORY) return;
  bool allMoved = true;
  for(size_t i = 0; i < sizeof(kTgMigratedFiles) / sizeof(kTgMigratedFiles[0]); i++) {
    char from[2400], to[2400];
    snprintf(from, sizeof(from), "%s%s", old, kTgMigratedFiles[i]);
    snprintf(to, sizeof(to), "%s%s", dir, kTgMigratedFiles[i]);
    if(!tg_path_is_file(from)) continue;
    if(tg_path_is_file(to)) { allMoved = false; continue; }
    size_t size = 0;
    void* data = SDL_LoadFile(from, &size);
    if(data == NULL) { allMoved = false; continue; }
    bool saved = SDL_SaveFile(to, data, size);
    SDL_free(data);
    SDL_PathInfo check;
    if(saved && SDL_GetPathInfo(to, &check) && (size_t) check.size == size) SDL_RemovePath(from);
    else allMoved = false;
  }
  if(allMoved) {
    // Tidy up: the folders go only if nothing else is in them (SDL_RemovePath refuses otherwise).
    SDL_RemovePath(old);
    size_t n = strlen(old);
    if(n > 1) {
      old[n - 1] = 0;  // drop the trailing separator
      char* sep = strrchr(old, '/');
#ifdef _WIN32
      char* bsep = strrchr(old, '\\');
      if(bsep > sep) sep = bsep;
#endif
      if(sep) { sep[1] = 0; SDL_RemovePath(old); }
    }
  }
}

// The folder (with a trailing separator) for every file the launcher and game write.
// Decided once per run; "" if there is nowhere at all.
static const char* tg_data_dir(void) {
  static char dir[2048];
  static bool decided = false;
  if(decided) return dir;
  decided = true;
  dir[0] = 0;
  const char* base = SDL_GetBasePath();
  if(base && tg_dir_writable(base)) {
    snprintf(dir, sizeof(dir), "%s", base);
    tg_migrate_old_files(dir);
  } else {
    char* pref = SDL_GetPrefPath(TG_PREF_ORG, TG_PREF_APP);
    if(pref) {
      snprintf(dir, sizeof(dir), "%s", pref);
      SDL_free(pref);
    }
  }
  return dir;
}

// out = data folder + name. False (out empty) when there is nowhere to keep it.
static bool tg_data_path(char* out, size_t size, const char* name) {
  const char* dir = tg_data_dir();
  if(!dir[0]) { if(size) out[0] = 0; return false; }
  snprintf(out, size, "%s%s", dir, name);
  return true;
}

#endif
