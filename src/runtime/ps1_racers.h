#ifndef PS1_RACERS_H
#define PS1_RACERS_H
/* "10 Racers": a Grand Prix, watched or played, with ten racers instead of six.
 *
 * The game keeps what it knows about each racer in arrays of six, one after the other, so
 * four more need arrays elsewhere: with the option on they are in kernel RAM that nobody
 * uses, and the hooks add ps1_racers_shift() where the code of the game forms the address
 * of one. The files of the characters and their copies go in PS1_EXTRA_RAM, the textures
 * that do not fit in the second bank of VRAM (ps1_gpu.c).
 *
 * The other modes keep their number of racers, and the arrays work for them too. With the
 * option off every function here gives back what it is given: nothing moves. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RACERS_ENTRANTS,                    /* who takes part: 48 bytes each */
    RACERS_BY_RANK,                     /* pointers to the racers, best first */
    RACERS_BY_RANK_SHOWN,               /* same, as the picture shows them */
    RACERS_RECORDS,                     /* custom characters: 28 bytes each */
    RACERS_TEXTURES,                    /* where textures and palettes go: x, y, x, y */
    RACERS_RESULTS,                     /* the table after a race: 4 bytes, then 20 each */
    RACERS_BONUS,                       /* speed that each rank adds, for who is behind */
    RACERS_SOUNDS,                      /* what each engine is doing: 48 bytes each */
    RACERS_PALETTES,                    /* palettes being faded, after a header of 20 bytes */
    RACERS_TABLES
} racers_table_t;

extern bool ps1_racers_on;              /* the option */
void ps1_racers_enable(bool on);        /* not during a race */

/* From the address in the game to the one in use. The interpreter, which also runs the
 * code loaded from the disc, uses the second: any address of a table. */
uint32_t ps1_racers_shift(racers_table_t table);
uint32_t ps1_racers_moved(uint32_t address);
/* Quick answer for the interpreter: all those tables are between these two addresses. */
static inline bool ps1_racers_maybe_moved(uint32_t address) { return address - 0x8006F774u < 0x800B2E38u - 0x8006F774u; }

/* ----------------------------------------------------------------- numbers */
uint32_t ps1_racers_in_grand_prix(void);        /* 6 or 10 */
uint32_t ps1_racers_max(void);                  /* entries of the tables: 6 or 10 */
uint32_t ps1_racers_more(uint32_t each);        /* for the racers after the sixth of this race */
#define PS1_RACER_WIDGETS 11                    /* most pieces of the HUD that each needs: a row of the results */
void     ps1_racers_rivals(uint32_t *count, uint32_t *list);     /* who can be a rival: the list of the game, or ours */
void     ps1_racers_spectator(uint8_t *rdram, void *ctx, uint32_t fn);  /* Spectator Mode: fn draws the last four */

uint32_t ps1_racers_list(uint32_t stack);       /* an array of pointers to the racers */
uint32_t ps1_racers_points(uint32_t rank, uint32_t points);     /* that a race gives */
uint32_t ps1_racers_standing(uint32_t row, uint32_t rank, uint32_t points);     /* "5th" in the standings */

/* ----------------------------------------------------------------- loading */
uint32_t ps1_racers_files(uint32_t address);    /* where the files of the characters go */
void     ps1_racers_prepare(void);              /* a race, or a whole Grand Prix, is about to load */
void     ps1_racers_begin(void);                /* each course */
void     ps1_racers_finish(void);               /* and its memory is about to be freed: what is in VRAM stays */
bool     ps1_racers_copy(uint32_t size, uint32_t *pointer);     /* memory for a copy; false: the heap of the game will do */
bool     ps1_racers_owns(uint32_t pointer);     /* it comes from the function above */
uint32_t ps1_racers_wide_textures(void);        /* the first places have room for the largest textures: how many */
/* A texture page plus that of a sprite, second bank included: for GP0 E1h, for a polygon, for
 * a polygon with an image of the HUD whose own page is given too. */
uint32_t ps1_racers_page(uint32_t page, uint32_t base);
uint32_t ps1_racers_polygon_page(uint32_t page, uint32_t base);
uint32_t ps1_racers_image_page(uint32_t page, uint32_t base, uint32_t image);
uint32_t ps1_racers_start(uint32_t positions);  /* starting grid */

/* ----------------------------------------------------------------- picture */
uint32_t ps1_racers_frames(uint32_t table);     /* the images of the HUD, ours included */
uint32_t ps1_racers_icon(uint32_t character, uint32_t frame);
uint32_t ps1_racers_position(uint32_t rank, uint32_t frame);    /* "7th", large */
uint32_t ps1_racers_position_small(uint32_t rank, uint32_t frame);
uint32_t ps1_racers_name(uint32_t racer, uint32_t frame);
uint32_t ps1_racers_name_y(uint32_t y);         /* where the letters of that name go in VRAM */
void     ps1_racers_names(uint8_t *rdram, void *ctx, uint32_t fn);      /* writes them, six at a time */
uint32_t ps1_racers_name_first(void);
void     ps1_racers_place_icon(uint32_t widget, uint32_t rank);         /* in the order of the racers */
void     ps1_racers_place_mark(uint32_t widget, uint32_t rank);         /* "P1", under the icon of the player */
uint32_t ps1_racers_result_rows(uint32_t layout);
uint32_t ps1_racers_result_height(uint32_t height);
uint32_t ps1_racers_kept(uint32_t frame);       /* an image of the HUD that can also be used after the race: its 12 bytes */

/* The last screen of a Grand Prix (ps1_racers_results.c): called instead of the function of
 * the current screen. Returns false if the game has to run it as usual. */
bool     ps1_racers_results(uint8_t *rdram, void *ctx, uint32_t screen);

#ifdef __cplusplus
}
#endif
#endif
