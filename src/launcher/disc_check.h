#ifndef DISC_CHECK_H
#define DISC_CHECK_H
/* Recognises the disc image that the port needs: Chocobo Racing, USA, SLUS-008.44.
 *
 * What must match is the program of the game, because the port is that program
 * translated: the hash is the MD5 of its file name followed by its contents, the same
 * that RetroAchievements uses for PlayStation discs. It is not the MD5 of the .bin,
 * which changes from one dump of the same disc to another. */
#include <stdbool.h>
#include <windows.h>

#define DISC_EXPECTED_MD5 "dbddd86cda9d33ad59ac62955d1b7871"

typedef enum {
    DISC_NONE,              /* no file chosen */
    DISC_CHECKING,
    DISC_OK,
    DISC_WRONG,             /* a PlayStation disc, but not this one: see program and md5 */
    DISC_INCOMPLETE,        /* shorter than the disc says */
    DISC_NOT_A_DISC,
    DISC_CANNOT_OPEN
} DiscState;

typedef struct {
    DiscState state;
    char program[32];       /* name of the program the disc starts, "SLUS_008.44" */
    char md5[33];
} DiscResult;

/* Sent to the window; wParam is the number that disc_check_start() returned. */
#define WM_DISC_PROGRESS (WM_APP + 1)       /* lParam: 0 to 1000 */
#define WM_DISC_DONE     (WM_APP + 2)       /* lParam: DiscResult*, to free() */

/* Checks the file in a thread of its own. A later call makes the earlier one stale: its
 * messages carry an old number. */
WPARAM disc_check_start(HWND window, const wchar_t *path);

/* launcher.ini remembers the last file with its size and time: while they stay the same
 * there is nothing to read again. */
void disc_cache_open(const wchar_t *ini);
void disc_cache_path(wchar_t *path, DWORD size);                    /* "" the first time */
bool disc_cache_find(const wchar_t *path, DiscResult *result);
void disc_cache_store(const wchar_t *path, const DiscResult *result);

#endif
