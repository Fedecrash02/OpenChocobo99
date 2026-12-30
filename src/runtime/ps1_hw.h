#ifndef PS1_HW_H
#define PS1_HW_H

/* Internal interface between the hardware modules of the PS1 runtime.
 *
 * All timing is expressed in guest CPU cycles. The clock is advanced by the
 * recompiled code (loop back-edges), by the interpreter (instructions) and by
 * MMIO accesses; the host clock is only used to pace VBlanks. */

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS1_CPU_HZ          33868800u
#define PS1_CYCLES_PER_LINE 2153u           /* 3413 video clocks * 7/11 */
#define PS1_NO_EVENT        UINT64_MAX

#define PS1_IRQ_VBLANK (1u << 0)
#define PS1_IRQ_GPU    (1u << 1)
#define PS1_IRQ_CDROM  (1u << 2)
#define PS1_IRQ_DMA    (1u << 3)
#define PS1_IRQ_TMR0   (1u << 4)
#define PS1_IRQ_SIO0   (1u << 7)
#define PS1_IRQ_SPU    (1u << 9)

/* ps1_runtime.c */
uint64_t ps1_hw_now(void);
void     ps1_hw_advance(uint32_t cycles);   /* runs due hardware events, never guest code */
void     ps1_guest_tick(uint32_t cycles);   /* advance + deliver pending IRQs to the guest */
void     ps1_hw_steady_music(bool on);      /* the tick of the music also gets through long interrupt handlers */
bool     ps1_hw_freeze(bool on);            /* while on, guest code runs in no time and undisturbed;
                                             * returns the previous state */
#define PS1_GUEST_MEMORY_SIZE (0x200000u + 0x400u)      /* main RAM, then the scratchpad */

/* Memory that the console does not have, in a mirror of the RAM that the game never
 * uses. It holds primitives that only an option of the port draws, and it is not part
 * of the state of the game. */
#define PS1_EXPANSION      0x00400000u
#define PS1_EXPANSION_SIZE 0x00180000u

/* And 2 MB more in the last mirror, for the files of the racers that main RAM has no room
 * for (ps1_racers.h). The CPU and the DMA reach them; they are not part of that state. */
#define PS1_EXTRA_RAM      0x00600000u
#define PS1_EXTRA_RAM_SIZE 0x00200000u
void     ps1_raise_interrupt(uint32_t irq_bit);
bool     ps1_return_from_exception_pending(void);

/* ps1_cdrom.c */
bool     ps1_cdrom_init(void);            /* false if no disc image was found */
void     ps1_cdrom_set_image(const char *path);
uint8_t *ps1_cdrom_load_file(const char *name, uint32_t *size);   /* from the root folder; to free(); NULL: not there */
uint8_t  ps1_cdrom_read_register(uint32_t reg);
void     ps1_cdrom_write_register(uint32_t reg, uint8_t value);
uint32_t ps1_cdrom_dma_read(void);
uint64_t ps1_cdrom_next_event(void);
void     ps1_cdrom_run(uint64_t now);
void     ps1_cdrom_fast_loading(bool on);   /* data is ready at once; movies and speech keep their pace */
bool     ps1_cdrom_is_fast(void);
void     ps1_gpu_remove_loading(bool on);   /* the screen "Now Loading" is not shown, nor waited for */
bool     ps1_gpu_loading_removed(void);     /* it would be there now */

/* ps1_mdec.c */
void     ps1_mdec_write_data(uint32_t value);
void     ps1_mdec_write_control(uint32_t value);
uint32_t ps1_mdec_read_status(void);
uint32_t ps1_mdec_read_data(void);
bool     ps1_mdec_input_ready(void);        /* can take another DMA0/CPU word */
uint32_t ps1_mdec_output_words(void);       /* words available for DMA1/CPU */
uint32_t ps1_mdec_macroblocks(void);        /* total decoded so far */

/* ps1_sio.c */
void     ps1_sio_reset(void);
uint32_t ps1_sio_read(uint32_t reg);        /* reg: 0x1F80104x */
void     ps1_sio_write(uint32_t reg, uint32_t value);
uint64_t ps1_sio_next_event(void);
void     ps1_sio_run(uint64_t now);

/* ps1_memcard.c: slot 1. Frames are 128 bytes. */
#define PS1_CARD_FRAMES 1024u
void     ps1_memcard_set_path(const char *path);
bool     ps1_memcard_init(void);            /* false if slot 1 stays empty */
bool     ps1_memcard_present(void);
bool     ps1_memcard_fresh(void);           /* not written since it was inserted */
void     ps1_memcard_touch(void);
bool     ps1_memcard_formatted(void);
const uint8_t *ps1_memcard_frame(uint32_t frame);
bool     ps1_memcard_write_frame(uint32_t frame, const uint8_t *src);
int32_t  ps1_card_open(const char *path, uint32_t mode);
bool     ps1_card_close(int32_t h);
int32_t  ps1_card_transfer(int32_t h, uint8_t *buf, uint32_t len, bool write);
bool     ps1_card_erase(const char *path);
bool     ps1_card_first_file(const char *path, uint8_t out[40]);
bool     ps1_card_next_file(uint8_t out[40]);

/* ps1_spu.c */
void     ps1_spu_reset(void);
uint16_t ps1_spu_read(uint32_t addr);       /* halfword registers from 0x1F801C00 */
void     ps1_spu_write(uint32_t addr, uint16_t value);
void     ps1_spu_dma_write(uint32_t word);
uint32_t ps1_spu_dma_read(void);
void     ps1_spu_push_cd(int16_t left, int16_t right);
uint64_t ps1_spu_next_event(void);
void     ps1_spu_run(uint64_t now);
void     ps1_spu_vblank(void);              /* sends the finished samples to the host */

/* ps1_xa.c */
void     ps1_xa_reset(void);
void     ps1_xa_set_volume(const uint8_t vol[4]);
void     ps1_xa_sector(const uint8_t *raw); /* a 2352-byte audio sector */

/* ps1_gpu.c */
void     ps1_gpu_reset(void);
void     ps1_gpu_gp0_write(uint32_t value);
/* The same, for a word that holds the coordinates of a vertex known with more
 * precision: x, y before the drawing offset, z the depth or 0. p can be NULL. */
typedef struct { float x, y, z; } ps1_precise_t;
void     ps1_gpu_gp0_write_vertex(uint32_t value, const ps1_precise_t *p);
void     ps1_gpu_gp0_write_from(uint32_t addr, uint32_t value);     /* a word that was at addr in RAM */
void     ps1_gpu_gp1_write(uint32_t value);
uint32_t ps1_gpu_gpuread(void);
uint32_t ps1_gpu_gpustat_read(void);
void     ps1_gpu_vblank(double fps);        /* field toggle + present, paced at fps */
void     ps1_gpu_present_in_time(void);     /* in the middle of a long step: see ps1_gpu.c */
bool     ps1_gpu_is_pal(void);
const uint16_t *ps1_gpu_vram(void);         /* 1024x512 halfwords, then those of the second bank */

/* 512 more rows of VRAM for textures and palettes, as arcade boards with the same GPU have:
 * y goes up to 1023 in images and in palettes (bit 15), and a bit of the texture page adds
 * 512: one for GP0 E1h and another for polygons, where the game leaves its own flags in the
 * first. Off, as on the console, y wraps around at 512 and those bits mean nothing: some
 * pictures of the menus have them set. */
#define PS1_SECOND_BANK_MODE    0x800u
#define PS1_SECOND_BANK_POLYGON 0x200u
void     ps1_gpu_second_bank(bool on);
/* Between these two calls GP0 packets draw an image of its own. VRAM and the
 * drawing state are the previous ones again afterwards. The next frame that the game displays gives way to it
 * at its second VBlank. */
/* Around the drawing of a sprite of the scene (func_800291E4): racers, items, smoke. Its
 * polygons, turned or not, are never filtered. Clear before the scene is drawn; between:
 * for the image between two steps, until ps1_gpu_sprites_main(). */
void     ps1_gpu_sprites_clear(bool between);
void     ps1_gpu_sprites_main(void);
void     ps1_gpu_sprite_begin(void);
void     ps1_gpu_sprite_end(void);
void     ps1_gpu_extra_begin(void);
void     ps1_gpu_extra_end(void);
void     ps1_gpu_surfaces_changed(void);    /* after hires_enable() or hires_disable() */

#ifdef __cplusplus
}
#endif
#endif
