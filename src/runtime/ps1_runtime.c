#include "ps1_runtime.h"
#include "ps1_hw.h"
#include "mips_interp.h"
#include "engine/core/platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================
 * Global State
 * ============================================================ */
static ps1_memory_t *g_memory = NULL;
recomp_context_t g_ctx;
static uint8_t *g_rdram = NULL;
static uint8_t *g_extra_ram = NULL;                     /* PS1_EXTRA_RAM */
static bool g_runtime_initialized = false;
static uint32_t g_exe_entry_point = 0x80055118;  // Default, overridden by PS-EXE header

/* Exported for C++ wrapper */
uint8_t* g_ps1_rdram = NULL;

extern void recomp_dispatch_c(uint8_t* rdram, recomp_context_t* ctx, uint32_t addr);

/* ============================================================
 * Guest clock and event scheduler
 *
 * Every hardware event has a due time in guest cycles. Advancing the clock
 * only updates hardware state; guest interrupt handlers run exclusively from
 * ps1_guest_tick(), i.e. at loop back-edges of recompiled code and at taken
 * branches in the interpreter.
 * ============================================================ */

/* Cost of one recompiled loop iteration. libetc's VSync() gives up after
 * 32768 polls per frame, so an iteration must be worth more than
 * 566239/32768 = 17.3 cycles, as it is on hardware (11 instructions plus
 * main RAM stalls). */
#define CYCLES_PER_BACK_EDGE 24u
#define CYCLES_PER_MMIO      4u

static uint64_t g_now = 0;
static uint64_t g_next_event = 0;
static uint64_t g_next_vblank = 0;

static uint32_t g_irq_stat = 0;          /* I_STAT */
static uint32_t g_irq_mask = 0;          /* I_MASK */
static bool g_irq_enabled = true;        /* COP0 IEc as driven by Enter/ExitCriticalSection */
static bool g_in_irq = false;
static uint64_t g_irq_since;             /* when the running handler was called */
static bool g_steady_music = false;
static bool g_rfe_pending = false;
static uint32_t g_hook_entry_int = 0;    /* jmp_buf registered with HookEntryInt */

uint64_t ps1_hw_now(void) { return g_now; }
void ps1_raise_interrupt(uint32_t irq_bit) { g_irq_stat |= irq_bit; }
bool ps1_return_from_exception_pending(void) { return g_rfe_pending; }

/* ---------------------------------------------------------- root counters -- */

typedef struct {
    uint16_t mode, target;
    uint32_t count;
    uint64_t last;                       /* absolute tick of the clock source */
    bool     irq_done;                   /* one-shot mode already fired */
} ps1_timer_t;

static ps1_timer_t g_timer[3];

static uint32_t timer_divider(int n) {
    const uint32_t src = (g_timer[n].mode >> 8) & 3u;
    if (n == 2) return (src & 2u) ? 8u : 1u;
    if (!(src & 1u)) return 1u;
    return n == 1 ? PS1_CYCLES_PER_LINE : 5u;   /* HBlank / dot clock (320 px) */
}

static bool timer_stopped(int n) {
    const uint32_t sync = (g_timer[n].mode >> 1) & 3u;
    return n == 2 && (g_timer[n].mode & 1u) && (sync == 0 || sync == 3);
}

static void timer_flag(int n, uint16_t reached, uint16_t irq_enable) {
    ps1_timer_t *t = &g_timer[n];
    t->mode |= reached;
    if ((t->mode & irq_enable) && !t->irq_done) {
        if (!(t->mode & 0x40u)) t->irq_done = true;
        ps1_raise_interrupt(PS1_IRQ_TMR0 << n);
    }
}

static void timer_sync(int n) {
    ps1_timer_t *t = &g_timer[n];
    const uint64_t abs = g_now / timer_divider(n);
    uint64_t left = abs - t->last;
    t->last = abs;
    if (timer_stopped(n)) return;
    if ((t->mode & 8u) && t->target == 0) { t->count = 0; return; }
    while (left) {
        const bool below = t->count < t->target;
        if (!below && ((t->count == t->target && (t->mode & 8u)) || t->count == 0xFFFFu)) {
            t->count = 0;
            left--;
            continue;
        }
        const uint32_t dist = (below ? t->target : 0xFFFFu) - t->count;
        if (left < dist) { t->count += (uint32_t)left; return; }
        t->count += dist;
        left -= dist;
        if (t->count == t->target) timer_flag(n, 0x0800u, 0x10u);
        if (t->count == 0xFFFFu) timer_flag(n, 0x1000u, 0x20u);
    }
}

static uint64_t timer_next_event(int n) {
    const ps1_timer_t *t = &g_timer[n];
    if (!(t->mode & 0x30u) || t->irq_done || timer_stopped(n)) return PS1_NO_EVENT;
    if ((t->mode & 8u) && t->target == 0) return PS1_NO_EVENT;
    uint32_t ticks = t->count < t->target ? (uint32_t)t->target - t->count : 0xFFFFu - t->count;
    if (t->count == t->target && (t->mode & 8u)) ticks = 1u + t->target;    /* back to 0, then the next period */
    if (ticks == 0) ticks = 1u;
    return (t->last + ticks) * timer_divider(n);
}

static uint32_t timer_read(uint32_t reg) {
    const int n = (int)((reg >> 4) & 3u);
    if (n > 2) return 0;
    timer_sync(n);
    ps1_timer_t *t = &g_timer[n];
    switch (reg & 0xCu) {
    case 0x0: return t->count;
    case 0x4: { const uint16_t v = t->mode; t->mode &= (uint16_t)~0x1800u; return v; }
    case 0x8: return t->target;
    default:  return 0;
    }
}

static void timer_write(uint32_t reg, uint32_t val) {
    const int n = (int)((reg >> 4) & 3u);
    if (n > 2) return;
    timer_sync(n);
    ps1_timer_t *t = &g_timer[n];
    switch (reg & 0xCu) {
    case 0x0: t->count = val & 0xFFFFu; break;
    case 0x4:
        t->mode = (uint16_t)((val & 0x3FFu) | 0x400u);
        t->count = 0;
        t->irq_done = false;
        t->last = g_now / timer_divider(n);
        break;
    case 0x8: t->target = (uint16_t)val; break;
    default: break;
    }
}

/* ------------------------------------------------------------------- DMA -- */

enum { DMA_MDEC_IN, DMA_MDEC_OUT, DMA_GPU, DMA_CDROM, DMA_SPU, DMA_PIO, DMA_OTC };

typedef struct {
    uint32_t madr, bcr, chcr;
    bool     active;                     /* transfer accepted, CHCR.24 still set */
    uint32_t remaining;                  /* words left (MDEC channels) */
    uint32_t addr;
    uint64_t done_at;                    /* PS1_NO_EVENT while stalled */
} ps1_dma_channel_t;

static ps1_dma_channel_t g_dma[7];
static uint32_t g_dpcr = 0x07654321u;
static uint32_t g_dicr = 0;

/* Decode time of a 16x16 colour macroblock; about 9000 per second. */
#define CYCLES_PER_MACROBLOCK 3700u

static inline uint8_t *ram_at(uint32_t addr) {
    const uint32_t p = addr & 0x007FFFFCu;
    return p >= PS1_EXTRA_RAM ? g_extra_ram + (p - PS1_EXTRA_RAM) : g_rdram + (p & 0x001FFFFCu);
}
static inline uint32_t ram_read32(uint32_t addr) {
    uint32_t v;
    memcpy(&v, ram_at(addr), 4);
    return v;
}
static inline void ram_write32(uint32_t addr, uint32_t v) {
    memcpy(ram_at(addr), &v, 4);
}

/* DICR.31 is derived; the CPU interrupt fires on its rising edge. */
static void dicr_update(void) {
    const bool old = (g_dicr >> 31) & 1u;
    const bool now = (g_dicr & 0x8000u) ||
                     ((g_dicr & 0x00800000u) && ((g_dicr >> 24) & (g_dicr >> 16) & 0x7Fu));
    g_dicr = (g_dicr & 0x7FFFFFFFu) | (now ? 0x80000000u : 0u);
    if (now && !old) ps1_raise_interrupt(PS1_IRQ_DMA);
}

static void dma_finish(int ch) {
    g_dma[ch].active = false;
    g_dma[ch].done_at = PS1_NO_EVENT;
    g_dma[ch].chcr &= ~0x11000000u;
    if (g_dicr & (1u << (16 + ch))) g_dicr |= 1u << (24 + ch);
    dicr_update();
}

static uint32_t dma_word_count(const ps1_dma_channel_t *d) {
    uint32_t size = d->bcr & 0xFFFFu, blocks = d->bcr >> 16;
    if (size == 0) size = 0x10000u;
    if (((d->chcr >> 9) & 3u) == 0) return size;
    return size * (blocks ? blocks : 0x10000u);
}

/* DMA0 and DMA1 advance together: the decoder takes no input while a finished
 * macroblock is waiting, and DMA1 can only drain what has been decoded. */
static void dma_run_mdec(void) {
    ps1_dma_channel_t *in = &g_dma[DMA_MDEC_IN], *out = &g_dma[DMA_MDEC_OUT];
    const uint32_t first = ps1_mdec_macroblocks();
    bool progress = true;
    while (progress) {
        progress = false;
        while (out->active && out->remaining && ps1_mdec_output_words()) {
            ram_write32(out->addr, ps1_mdec_read_data());
            out->addr += 4;
            out->remaining--;
            progress = true;
        }
        while (in->active && in->remaining && ps1_mdec_input_ready()) {
            ps1_mdec_write_data(ram_read32(in->addr));
            in->addr += 4;
            in->remaining--;
            progress = true;
        }
    }
    /* DMA0 ends with the last word accepted. libpress sends the quantiser and
     * IDCT tables back to back checking only the MDEC busy bit, so CHCR.24 must
     * not outlive the command. Decode time is charged to the output channel. */
    if (in->active && !in->remaining) dma_finish(DMA_MDEC_IN);
    if (out->active && !out->remaining && out->done_at == PS1_NO_EVENT)
        out->done_at = g_now + 64u +
                       (uint64_t)(ps1_mdec_macroblocks() - first) * CYCLES_PER_MACROBLOCK;
}

static uint32_t dma_gpu_list(ps1_dma_channel_t *d) {
    uint32_t addr = d->madr, cost = 0;
    /* A list cannot have more nodes than RAM has words: more means a loop. */
    for (uint32_t nodes = 0; nodes < 0x80000u; nodes++) {
        const uint32_t tag = ps1_mem_read32(NULL, addr & 0x007FFFFCu);
        for (uint32_t i = 1; i <= (tag >> 24); i++)
            ps1_gpu_gp0_write_from(addr + i * 4u, ps1_mem_read32(NULL, (addr + i * 4u) & 0x007FFFFCu));
        cost += 1u + (tag >> 24);
        if (tag & 0x00800000u) { d->madr = tag & 0x00FFFFFFu; return cost; }
        addr = tag & 0x00FFFFFFu;
    }
    printf("[DMA2] cyclic display list at 0x%06X, aborted\n", d->madr);
    return cost;
}

static void dma_start(int ch) {
    ps1_dma_channel_t *d = &g_dma[ch];
    const uint32_t sync = (d->chcr >> 9) & 3u;
    const uint32_t step = (d->chcr & 2u) ? (uint32_t)-4 : 4u;
    uint32_t words = dma_word_count(d), addr = d->madr, cost = words;

    d->active = true;
    d->done_at = PS1_NO_EVENT;
    switch (ch) {
    case DMA_MDEC_IN:
    case DMA_MDEC_OUT:
        d->addr = addr;
        d->remaining = words;
        dma_run_mdec();
        return;
    case DMA_GPU:
        if (sync == 2u) {
            cost = dma_gpu_list(d);
        } else {
            for (; words; words--, addr += step) {
                if (d->chcr & 1u) ps1_gpu_gp0_write(ram_read32(addr));
                else ram_write32(addr, ps1_gpu_gpuread());
            }
        }
        break;
    case DMA_CDROM:
        cost = words * 24u;
        for (; words; words--, addr += step) ram_write32(addr, ps1_cdrom_dma_read());
        break;
    case DMA_OTC:
        for (; words; words--, addr -= 4u)
            ram_write32(addr, words == 1u ? 0x00FFFFFFu : ((addr - 4u) & 0x001FFFFCu));
        break;
    case DMA_SPU:
        cost = words * 4u;
        for (; words; words--, addr += step) {
            if (d->chcr & 1u) ps1_spu_dma_write(ram_read32(addr));
            else ram_write32(addr, ps1_spu_dma_read());
        }
        break;
    default:                             /* PIO: nothing on the expansion port */
        break;
    }
    if (sync == 1u) { d->madr = addr & 0x00FFFFFCu; d->bcr &= 0xFFFFu; }
    d->done_at = g_now + 16u + cost;
}

static void dma_poll_start(int ch) {
    const ps1_dma_channel_t *d = &g_dma[ch];
    if (d->active || !(d->chcr & 0x01000000u)) return;
    if (!(g_dpcr & (8u << (ch * 4)))) return;
    if (((d->chcr >> 9) & 3u) == 0 && !(d->chcr & 0x10000000u)) return;
    dma_start(ch);
}

static uint32_t dma_read(uint32_t reg) {
    if (reg == 0x70u) return g_dpcr;
    if (reg == 0x74u) return g_dicr;
    const int ch = (int)((reg >> 4) & 7u);
    if (ch > 6) return 0;
    switch (reg & 0xCu) {
    case 0x0: return g_dma[ch].madr;
    case 0x4: return g_dma[ch].bcr;
    default:  return g_dma[ch].chcr;
    }
}

static void dma_write(uint32_t reg, uint32_t val, uint32_t written) {
    if (reg == 0x70u) {
        g_dpcr = val;
        for (int ch = 0; ch < 7; ch++) dma_poll_start(ch);
        return;
    }
    if (reg == 0x74u) {
        /* Flags 24-30 are write-one-to-clear, and only in the bytes written:
         * libstr enables a channel with a byte store at 0x1F8010F6. */
        const uint32_t flags = g_dicr & 0x7F000000u & ~(val & written);
        g_dicr = (val & 0x00FF803Fu) | flags | (g_dicr & 0x80000000u);
        dicr_update();
        return;
    }
    const int ch = (int)((reg >> 4) & 7u);
    if (ch > 6) return;
    ps1_dma_channel_t *d = &g_dma[ch];
    switch (reg & 0xCu) {
    case 0x0: d->madr = val & 0x00FFFFFCu; break;
    case 0x4: d->bcr = val; break;
    default:
        d->chcr = ch == DMA_OTC ? (val & 0x51000000u) | 2u : val & 0x71770703u;
        if (!(val & 0x01000000u)) {
            d->active = false;                          /* transfer aborted */
            d->done_at = PS1_NO_EVENT;
        } else {
            /* Restarted during the residual delay of a transfer whose data has
             * already moved: account for its completion, then start again. */
            if (d->active && d->done_at != PS1_NO_EVENT) {
                dma_finish(ch);
                d->chcr |= val & 0x11000000u;
            }
            dma_poll_start(ch);
        }
        break;
    }
}

/* ------------------------------------------------------------- scheduler -- */

static void vblank_event(void) {
    const uint32_t lines = ps1_gpu_is_pal() ? 314u : 263u;
    const uint64_t frame = (uint64_t)lines * PS1_CYCLES_PER_LINE;
    g_next_vblank += frame;
    ps1_raise_interrupt(PS1_IRQ_VBLANK);
    if (!platform_pump_events()) exit(0);
    ps1_spu_vblank();
    ps1_gpu_vblank((double)PS1_CPU_HZ / (double)frame);     /* paces the guest too */
}

static void reschedule(void) {
    uint64_t t = g_next_vblank;
    const uint64_t c = ps1_cdrom_next_event();
    const uint64_t s = ps1_sio_next_event(), a = ps1_spu_next_event();
    if (c < t) t = c;
    if (s < t) t = s;
    if (a < t) t = a;
    for (int i = 0; i < 7; i++) if (g_dma[i].active && g_dma[i].done_at < t) t = g_dma[i].done_at;
    for (int i = 0; i < 3; i++) { const uint64_t e = timer_next_event(i); if (e < t) t = e; }
    g_next_event = t;
}

static bool g_frozen = false;
bool ps1_hw_freeze(bool on) {
    const bool was = g_frozen;
    g_frozen = on;
    return was;
}

void ps1_hw_advance(uint32_t cycles) {
    if (g_frozen) return;
    g_now += cycles;
    if (g_now < g_next_event) return;
    if (g_now >= g_next_vblank) vblank_event();
    ps1_cdrom_run(g_now);
    ps1_sio_run(g_now);
    if (g_now >= ps1_spu_next_event()) ps1_spu_run(g_now);
    for (int i = 0; i < 7; i++) if (g_dma[i].active && g_now >= g_dma[i].done_at) dma_finish(i);
    for (int i = 0; i < 3; i++) if (g_timer[i].mode & 0x30u) timer_sync(i);
    reschedule();
}

/* ============================================================
 * Kernel events and exception delivery
 * ============================================================ */

typedef struct { bool used, enabled, ready; uint32_t cls, spec, mode, func; } ps1_event_t;
static ps1_event_t g_events[16];
static bool g_rcnt_clear[4] = { true, true, true, true };   /* ChangeClearRCnt */

static ps1_event_t *event_from_handle(uint32_t h) {
    const uint32_t i = h & 0xFFFFu;
    return ((h >> 16) == 0xF100u && i < 16u && g_events[i].used) ? &g_events[i] : NULL;
}

static bool deliver_event(uint32_t cls, uint32_t spec) {
    bool hit = false;
    for (int i = 0; i < 16; i++) {
        ps1_event_t *e = &g_events[i];
        if (!e->used || !e->enabled || e->cls != cls || e->spec != spec) continue;
        hit = true;
        if (e->mode == 0x1000u && e->func) recomp_dispatch_c(g_rdram, &g_ctx, e->func);
        else e->ready = true;
    }
    return hit;
}

/* Kernel interrupt chains (SysEnqIntRP): four priorities, each a guest linked
 * list of { next, handler, verifier, unused }. */
static uint32_t g_int_chain[4];

static void sys_enq_int_rp(uint32_t prio, uint32_t elem) {
    ps1_mem_write32(NULL, elem, g_int_chain[prio & 3u]);
    g_int_chain[prio & 3u] = elem;
}

static void sys_deq_int_rp(uint32_t prio, uint32_t elem) {
    uint32_t e = g_int_chain[prio & 3u], prev = 0;
    while (e && e != elem) { prev = e; e = ram_read32(e); }
    if (!e) return;
    if (prev) ps1_mem_write32(NULL, prev, ram_read32(e));
    else g_int_chain[prio & 3u] = ram_read32(e);
}

static uint32_t call_guest(uint32_t func, uint32_t a0) {
    g_ctx.r[4] = a0;
    recomp_dispatch_c(g_rdram, &g_ctx, func);
    return g_ctx.r[2];
}

/* The verifier decides whether the interrupt belongs to the element. */
static void run_int_chains(void) {
    for (int prio = 0; prio < 4; prio++) {
        for (uint32_t e = g_int_chain[prio]; e; e = ram_read32(e)) {
            const uint32_t handler = ram_read32(e + 4u), verifier = ram_read32(e + 8u);
            const uint32_t v = verifier ? call_guest(verifier, 0) : 0;
            if (v && handler) call_guest(handler, v);
        }
    }
}

/* Emulates the kernel exception path: the interrupt chains, root counter
 * events, then the handler hooked by libetc (longjmp to the HookEntryInt
 * buffer), which walks I_STAT & I_MASK itself and ends with ReturnFromException. */
static void take_interrupt(void) {
    const recomp_context_t saved = g_ctx;
    g_in_irq = true;
    g_irq_since = g_now;
    if (g_hook_entry_int) g_ctx.r[29] = ram_read32(g_hook_entry_int + 4u);

    run_int_chains();
    for (uint32_t n = 0; n < 3; n++) {
        const uint32_t bit = PS1_IRQ_TMR0 << n;
        if (!(g_irq_stat & g_irq_mask & bit)) continue;
        if (g_rcnt_clear[n]) g_irq_stat &= ~bit;
        deliver_event(0xF2000000u | n, 2u);
    }
    if (g_irq_stat & g_irq_mask & PS1_IRQ_VBLANK) deliver_event(0xF2000003u, 2u);

    if (g_hook_entry_int && (g_irq_stat & g_irq_mask)) {
        const uint32_t jb = g_hook_entry_int;
        g_ctx.r[29] = ram_read32(jb + 4u);
        g_ctx.r[30] = ram_read32(jb + 8u);
        for (uint32_t i = 0; i < 8; i++) g_ctx.r[16 + i] = ram_read32(jb + 12u + i * 4u);
        g_ctx.r[28] = ram_read32(jb + 44u);
        g_ctx.r[2] = 1;
        g_rfe_pending = false;
        ps1_interp_call(g_rdram, &g_ctx, ram_read32(jb));
        g_rfe_pending = false;
    }
    g_ctx = saved;
    g_in_irq = false;
    g_irq_enabled = true;
}

/* The sequencer of the music runs on root counter 2, 240 times a second. The CD handler
 * of the game waits, without letting other interrupts in, for the answer to each command:
 * up to 37 ms when a preload ends, 9 ticks of which the console loses 8. Here the counter
 * gets through to the handlers that last longer than LONG_HANDLER. They only talk to the
 * drive, the sequencer only to the SPU. */
#define LONG_HANDLER (PS1_CPU_HZ / 1000u)
#define PS1_IRQ_TMR2 (PS1_IRQ_TMR0 << 2)

void ps1_hw_steady_music(bool on) { g_steady_music = on; }

static void music_tick(void) {
    static bool running = false;
    if (running || g_now - g_irq_since < LONG_HANDLER) return;
    const recomp_context_t saved = g_ctx;
    running = true;
    if (g_rcnt_clear[2]) g_irq_stat &= ~PS1_IRQ_TMR2;
    deliver_event(0xF2000002u, 2u);
    running = false;
    g_ctx = saved;
}

void ps1_guest_tick(uint32_t cycles) {
    if (g_frozen) return;
    ps1_hw_advance(cycles);
    if (g_in_irq && g_steady_music && (g_irq_stat & g_irq_mask & PS1_IRQ_TMR2)) music_tick();
    if ((g_irq_stat & g_irq_mask) && !g_in_irq && g_irq_enabled) take_interrupt();
}

/* Called by recompiled code at every loop back-edge (drainPendingCallbacks). */
void ps1_vblank_tick_if_due(void) { ps1_guest_tick(CYCLES_PER_BACK_EDGE); }

/* Kept for the C++ wrapper: BREAK is not a yield point any more. */
void ps1_runtime_signal_yield(void) {}

/* ============================================================
 * Memory System Implementation
 * ============================================================ */

struct ps1_memory {
    uint8_t rdram[2 * 1024 * 1024];      // 2 MB PS1 RAM (KSEG0: 0x00000000-0x001FFFFF)
    uint8_t scratchpad[1024];             // Scratchpad (0x1F800000-0x1F8003FF)
    uint8_t expansion[PS1_EXPANSION_SIZE];
    uint8_t extra[PS1_EXTRA_RAM_SIZE];
    uint32_t exe_base;                    // Load address of executable (t_addr)
    uint32_t exe_size;                    // Size of code section (t_size)
};

/* Use global memory for C API compatibility */
static ps1_memory_t *g_mem_global = NULL;

/* Address translation: mask KUSEG/KSEG0/KSEG1 to physical */
static inline uint32_t ps1_addr_mask(uint32_t addr) {
    return addr & 0x1FFFFFFF;
}


/* The program comes from the disc: a header of 2048 bytes (0x10 entry point, 0x18 load
 * address, 0x1C size), then code and data. */
ps1_memory_t *ps1_memory_init(void) {
    uint32_t file_size;
    uint8_t *file = ps1_cdrom_load_file("SLUS_008.44", &file_size);
    if (!file) {
        printf("[PS1 MEM] SLUS_008.44 not found: this is not the USA disc of Chocobo Racing\n");
        return NULL;
    }
    ps1_memory_t *mem = calloc(1, sizeof(ps1_memory_t));
    if (mem && file_size > 2048) {
        memcpy(&g_exe_entry_point, file + 0x10, 4);
        memcpy(&mem->exe_base, file + 0x18, 4);
        memcpy(&mem->exe_size, file + 0x1C, 4);
        const uint32_t at = mem->exe_base & 0x1FFFFF;
        uint32_t n = mem->exe_size < file_size - 2048 ? mem->exe_size : file_size - 2048;
        if (n > sizeof(mem->rdram) - at) n = sizeof(mem->rdram) - at;
        memcpy(&mem->rdram[at], file + 2048, n);
        printf("[PS1 MEM] SLUS_008.44: %u bytes at 0x%08X, entry 0x%08X\n", n, mem->exe_base, g_exe_entry_point);
    }
    free(file);
    g_mem_global = mem;
    return mem;
}

void ps1_memory_shutdown(ps1_memory_t *mem) {
    if (mem) {
        if (g_mem_global == mem) g_mem_global = NULL;
        free(mem);
    }
}

ps1_memory_t* ps1_get_global_memory(void) {
    return g_mem_global;
}

/* ============================================================
 * Memory-mapped I/O
 * ============================================================ */

static uint32_t g_com_delay = 0;

static void log_unknown_io(const char *what, uint32_t addr, uint32_t val) {
    static uint32_t seen[32];
    static uint32_t count = 0;
    for (uint32_t i = 0; i < count; i++) if (seen[i] == addr) return;
    if (count == 32) return;
    seen[count++] = addr;
    printf("[PS1 MEM] unhandled %s 0x%08X (0x%X)\n", what, addr, val);
}

/* Reads the naturally aligned word that contains `a`; narrower loads extract
 * their lane. Registers with read side effects are handled by the callers. */
static uint32_t io_read32(uint32_t a) {
    if (a >= 0x1F801080u && a < 0x1F801100u) return dma_read(a - 0x1F801080u);
    if (a >= 0x1F801100u && a < 0x1F801130u) return timer_read(a - 0x1F801100u);
    switch (a) {
    case 0x1F801020u: return g_com_delay;
    case 0x1F801070u: return g_irq_stat;
    case 0x1F801074u: return g_irq_mask;
    case 0x1F801810u: return ps1_gpu_gpuread();
    case 0x1F801814u: return ps1_gpu_gpustat_read();
    case 0x1F801820u: { const uint32_t v = ps1_mdec_read_data(); dma_run_mdec(); return v; }
    case 0x1F801824u: return ps1_mdec_read_status();
    default: break;
    }
    if (a >= 0x1F801050u && a < 0x1F801060u) return 0;      /* SIO1: link cable, nothing attached */
    log_unknown_io("read", a, 0);
    return 0;
}

static void io_write32(uint32_t a, uint32_t val, uint32_t written) {
    if (a >= 0x1F801080u && a < 0x1F801100u) { dma_write(a - 0x1F801080u, val, written); reschedule(); return; }
    if (a >= 0x1F801100u && a < 0x1F801130u) { timer_write(a - 0x1F801100u, val); reschedule(); return; }
    switch (a) {
    case 0x1F801020u: g_com_delay = val; return;
    case 0x1F801070u: g_irq_stat &= val | ~written; return;                 /* write 0 to acknowledge */
    case 0x1F801074u: g_irq_mask = val & 0x7FFu; return;
    case 0x1F801810u: ps1_gpu_gp0_write(val); return;
    case 0x1F801814u: ps1_gpu_gp1_write(val); return;
    case 0x1F801820u: ps1_mdec_write_data(val); dma_run_mdec(); reschedule(); return;
    case 0x1F801824u: ps1_mdec_write_control(val); return;
    default: break;
    }
    if (a >= 0x1F801000u && a < 0x1F801020u) return;        /* bus timing */
    if (a >= 0x1F801050u && a < 0x1F801060u) return;        /* SIO1 */
    log_unknown_io("write", a, val);
}

static uint32_t io_read(uint32_t a, uint32_t size) {
    ps1_hw_advance(CYCLES_PER_MMIO);
    if (a >= 0x1F801800u && a < 0x1F801804u) {
        uint32_t v = ps1_cdrom_read_register(a);
        if (size == 2 && (a & 3u) == 2u) v |= (uint32_t)ps1_cdrom_read_register(a) << 8;  /* data FIFO */
        return v;
    }
    if (a >= 0x1F801C00u && a < 0x1F802000u) {
        const uint32_t v = ps1_spu_read(a);
        if (size == 4) return v | (uint32_t)ps1_spu_read(a + 2u) << 16;
        return v >> ((a & 1u) * 8u);
    }
    if (a >= 0x1F801040u && a < 0x1F801050u) return ps1_sio_read(a) >> ((a & 1u) * 8u);
    return io_read32(a & ~3u) >> ((a & 3u) * 8u);
}

static void io_write(uint32_t a, uint32_t val, uint32_t size) {
    ps1_hw_advance(CYCLES_PER_MMIO);
    if (a >= 0x1F801800u && a < 0x1F801804u) {
        ps1_cdrom_write_register(a, (uint8_t)val);
        reschedule();
        return;
    }
    if (a >= 0x1F801C00u && a < 0x1F802000u) {
        ps1_spu_write(a, (uint16_t)val);
        if (size == 4) ps1_spu_write(a + 2u, (uint16_t)(val >> 16));
        reschedule();
        return;
    }
    if (a >= 0x1F801040u && a < 0x1F801050u) {
        ps1_sio_write(a, val);
        reschedule();
        return;
    }
    if (size == 4) { io_write32(a, val, 0xFFFFFFFFu); return; }

    /* Narrow store: merge with the register so that the other lanes keep
     * their value, and tell the register which bits were really written. */
    const uint32_t shift = (a & 3u) * 8u;
    const uint32_t written = (size == 1 ? 0xFFu : 0xFFFFu) << shift;
    const uint32_t word = a & ~3u;
    uint32_t old = 0;
    if (word == 0x1F801074u) old = g_irq_mask;
    else if (word >= 0x1F801080u && word < 0x1F801100u) old = dma_read(word - 0x1F801080u);
    io_write32(word, (old & ~written) | ((val << shift) & written), written);
}

/* Main RAM is mirrored four times in the first 8 MB of each segment, except where
 * PS1_EXPANSION and PS1_EXTRA_RAM are. */
#define MEM_ACCESS(m, addr) \
    const uint32_t p = ps1_addr_mask(addr); \
    uint8_t *host = NULL; \
    if (p < PS1_EXPANSION) host = (m)->rdram + (p & 0x001FFFFFu); \
    else if (p < PS1_EXPANSION + PS1_EXPANSION_SIZE) host = (m)->expansion + (p - PS1_EXPANSION); \
    else if (p < PS1_EXTRA_RAM) host = (m)->rdram + (p & 0x001FFFFFu); \
    else if (p < PS1_EXTRA_RAM + PS1_EXTRA_RAM_SIZE) host = (m)->extra + (p - PS1_EXTRA_RAM); \
    else if ((p & ~0x3FFu) == 0x1F800000u) host = (m)->scratchpad + (p & 0x3FFu);

uint8_t ps1_mem_read8(ps1_memory_t *mem, uint32_t addr) {
    (void)mem;
    MEM_ACCESS(g_mem_global, addr)
    return host ? *host : (uint8_t)io_read(p, 1);
}

uint16_t ps1_mem_read16(ps1_memory_t *mem, uint32_t addr) {
    (void)mem;
    MEM_ACCESS(g_mem_global, addr)
    return host ? *(uint16_t *)host : (uint16_t)io_read(p, 2);
}

uint32_t ps1_mem_read32(ps1_memory_t *mem, uint32_t addr) {
    (void)mem;
    MEM_ACCESS(g_mem_global, addr)
    return host ? *(uint32_t *)host : io_read(p, 4);
}

void ps1_mem_write8(ps1_memory_t *mem, uint32_t addr, uint8_t val) {
    (void)mem;
    MEM_ACCESS(g_mem_global, addr)
    if (host) *host = val; else io_write(p, val, 1);
}

void ps1_mem_write16(ps1_memory_t *mem, uint32_t addr, uint16_t val) {
    (void)mem;
    MEM_ACCESS(g_mem_global, addr)
    if (host) *(uint16_t *)host = val; else io_write(p, val, 2);
}

void ps1_mem_write32(ps1_memory_t *mem, uint32_t addr, uint32_t val) {
    (void)mem;
    MEM_ACCESS(g_mem_global, addr)
    if (host) *(uint32_t *)host = val; else io_write(p, val, 4);
}

/* ============================================================
 * PsyQ / BIOS dispatch
 *
 * The recompiler replaced a set of library functions with calls to
 * psyq_dispatch(name). Two kinds exist:
 *  - library code that only drives hardware registers (libcd, libgpu, libetc):
 *    its original MIPS code is still in RAM and runs unmodified through the
 *    interpreter on top of the emulated hardware;
 *  - BIOS services, implemented here because there is no BIOS image.
 * ============================================================ */

static const struct { const char *name; uint32_t addr; } k_native[] = {
    { "libcd_CdControl",        0x800480D4u },
    { "libcd_CdControlF",       0x80048210u },
    { "libcd_CdMix",            0x80048490u },
    { "libcd_CdRead",           0x8004A578u },
    { "libcd_CdReadSync",       0x8004A714u },
    { "libcd_CdReadBreak",      0x8004A3D8u },
    { "libcd_CD_datasync",      0x800499E0u },
    { "libcd_StSetMask",        0x8004AD08u },
    { "libcd_CdDataCallback",   0x8005B788u },
    { "libetc_VSyncCallback",   0x8004BB28u },
    { "libetc_GetVideoMode",    0x8004FFBCu },
    { "dma4_callback_set",      0x80055F68u },
    { "libgpu_ResetGraph",      0x8004D068u },
    { "libgpu_DrawSyncCallback",0x8004D2ECu },
    { "libgpu_SetDispMask",     0x8004D34Cu },
    { "libgpu_ClearImage",      0x8004D568u },
    { "libgpu_MoveImage",       0x8004D750u },
    { "libgpu_DrawPrim",        0x8004D97Cu },
    { "libgpu_DrawOTag",        0x8004D9D8u },
    { "libgpu_PutDrawEnv",      0x8004DA48u },
    { "libgpu_PutDispEnv",      0x8004DC14u },
    { "libgpu__addque",         0x8004F158u },
    { "libgpu_SetDumpFnt",      0x8004C5E8u },
    { "libgpu_FntLoad",         0x8004C628u },
    { "libgpu_FntOpen",         0x8004C6C8u },
    { "libgpu_FntFlush",        0x8004C980u },
    { "libgpu_FntPrint",        0x8004CC9Cu },
    { "libapi_SetRCnt",         0x8005B1D8u },
    { "libapi_StartRCnt",       0x8005B2ACu },
    { "libapi_StopRCnt",        0x8005B2DCu },
};

static void log_first_call(const char *name) {
    static const char *seen[128];
    static int count = 0;
    for (int i = 0; i < count; i++) if (strcmp(seen[i], name) == 0) return;
    if (count == 128) return;
    seen[count++] = name;               /* names are string literals */
    printf("[HLE] %s first call\n", name);
}

/* Kernel services for the memory card. Commands complete at once; the events
 * tell the outcome: 4 done, 0x100 no card, 0x2000 new or unformatted card,
 * 0x8000 error. File handles start at 3, after the console's. */
#define CARD_HANDLE 3
#define KERNEL_DEVICES 0x0000E100u          /* device table, in the kernel's own RAM */

static bool memcard_service(const char *name, uint32_t *r) {
    static const uint32_t hw_card = 0xF0000011u, sw_card = 0xF4000001u;
    const uint32_t a0 = r[4], a1 = r[5], a2 = r[6];
    const char *path = (const char *)g_rdram + (a0 & 0x1FFFFFu);
    const uint32_t buf = a1 & 0x1FFFFFu;
    const bool ready = (a0 >> 4) == 0 && ps1_memcard_present();     /* a0: slot * 16 */

    if (strcmp(name, "_bu_init") == 0) {
        /* libapi looks the "bu" device up in the kernel table before a search. */
        memset(g_rdram + KERNEL_DEVICES, 0, 0x60);
        memcpy(g_rdram + KERNEL_DEVICES + 0x50, "bu", 3);
        ram_write32(KERNEL_DEVICES, 0x80000000u | (KERNEL_DEVICES + 0x50u));
        ram_write32(0x150u, 0x80000000u | KERNEL_DEVICES);
        ram_write32(0x154u, 0x50u);
        r[2] = 0;
    } else if (strcmp(name, "_card_info") == 0) {
        deliver_event(sw_card, !ready ? 0x0100u : ps1_memcard_fresh() ? 0x2000u : 0x0004u);
        r[2] = 1;
    } else if (strcmp(name, "_card_load") == 0) {
        deliver_event(sw_card, !ready ? 0x0100u : ps1_memcard_formatted() ? 0x0004u : 0x2000u);
        r[2] = 1;
    } else if (strcmp(name, "_card_write") == 0 || strcmp(name, "_card_read") == 0) {
        const uint32_t mem = a2 & 0x1FFFFFu;
        bool ok = ready && a1 < PS1_CARD_FRAMES && mem + 128u <= 0x200000u;
        if (ok && a2 && name[6] == 'w') ok = ps1_memcard_write_frame(a1, g_rdram + mem);
        else if (ok && a2) memcpy(g_rdram + mem, ps1_memcard_frame(a1), 128);
        else if (ok) ps1_memcard_touch();           /* _card_clear: a write without data */
        deliver_event(hw_card, ok ? 0x0004u : ready ? 0x8000u : 0x0100u);
        r[2] = 1;
    } else if (strcmp(name, "_card_status") == 0) {
        r[2] = 1;                                   /* idle */
    } else if (strcmp(name, "open") == 0) {
        const int32_t h = ps1_card_open(path, a1);
        r[2] = h < 0 ? 0xFFFFFFFFu : (uint32_t)(h + CARD_HANDLE);
    } else if (strcmp(name, "close") == 0) {
        r[2] = ps1_card_close((int32_t)a0 - CARD_HANDLE) ? a0 : 0xFFFFFFFFu;
    } else if (strcmp(name, "read") == 0 || (strcmp(name, "write") == 0 && a0 >= CARD_HANDLE)) {
        r[2] = buf + a2 > 0x200000u ? 0xFFFFFFFFu
             : (uint32_t)ps1_card_transfer((int32_t)a0 - CARD_HANDLE, g_rdram + buf, a2, name[0] == 'w');
    } else if (strcmp(name, "erase") == 0) {
        r[2] = ps1_card_erase(path);
    } else if (strcmp(name, "firstfile") == 0) {
        r[2] = ps1_card_first_file(path, g_rdram + buf) ? a1 : 0;
    } else if (strcmp(name, "nextfile") == 0) {
        r[2] = ps1_card_next_file(g_rdram + (a0 & 0x1FFFFFu)) ? a0 : 0;
    } else {
        return false;
    }
    return true;
}

void psyq_dispatch_c(const char* name, recomp_context_t* ctx) {
    for (size_t i = 0; i < sizeof(k_native) / sizeof(k_native[0]); i++) {
        if (strcmp(name, k_native[i].name) == 0) {
            ps1_interp_call(g_rdram, ctx, k_native[i].addr);
            return;
        }
    }

    log_first_call(name);
    if (strncmp(name, "libapi_", 7) == 0) name += 7;
    uint32_t *const r = ctx->r;         /* a0-a3 = r4-r7, v0 = r2 */

    /* Exceptions and critical sections */
    if (strcmp(name, "ReturnFromException") == 0) { g_rfe_pending = true; return; }
    if (strcmp(name, "HookEntryInt") == 0) { g_hook_entry_int = r[4]; r[2] = 0; return; }
    if (strcmp(name, "EnterCriticalSection") == 0) {
        r[2] = g_irq_enabled;
        g_irq_enabled = false;
        return;
    }
    if (strcmp(name, "ExitCriticalSection") == 0) { g_irq_enabled = true; return; }
    if (strcmp(name, "ChangeClearRCnt") == 0) {
        const uint32_t t = r[4] & 3u;
        r[2] = g_rcnt_clear[t];
        g_rcnt_clear[t] = r[5] != 0;
        return;
    }

    /* Events */
    if (strcmp(name, "OpenEvent") == 0) {
        r[2] = 0xFFFFFFFFu;
        for (uint32_t i = 0; i < 16u; i++) {
            if (g_events[i].used) continue;
            g_events[i] = (ps1_event_t){ .used = true, .cls = r[4], .spec = r[5], .mode = r[6], .func = r[7] };
            r[2] = 0xF1000000u | i;
            break;
        }
        return;
    }
    if (strcmp(name, "CloseEvent") == 0 || strcmp(name, "EnableEvent") == 0 ||
        strcmp(name, "DisableEvent") == 0 || strcmp(name, "TestEvent") == 0) {
        ps1_event_t *e = event_from_handle(r[4]);
        r[2] = e != NULL;
        if (!e) return;
        switch (name[0]) {
        case 'C': e->used = false; break;
        case 'E': e->enabled = true; e->ready = false; break;
        case 'D': e->enabled = false; break;
        default:  r[2] = e->ready; e->ready = false; break;
        }
        return;
    }
    if (memcard_service(name, r)) return;
    if (strcmp(name, "DeliverEvent") == 0) { deliver_event(r[4], r[5]); return; }

    /* GPU_cw: one word to GP0 */
    if (strcmp(name, "GPU_cw") == 0) { ps1_gpu_gp0_write(r[4]); r[2] = 0; return; }

    /* The console */
    if (strcmp(name, "write") == 0) {
        const uint32_t buf = r[5] & 0x1FFFFFu, len = r[6];
        if (r[4] <= 2u && buf + len <= 0x200000u) fwrite(g_rdram + buf, 1, len, stdout);
        r[2] = len;
        return;
    }


    if (strcmp(name, "SysEnqIntRP") == 0) { sys_enq_int_rp(r[4], r[5]); r[2] = 0; return; }
    if (strcmp(name, "SysDeqIntRP") == 0) { sys_deq_int_rp(r[4], r[5]); r[2] = 0; return; }
    if (strcmp(name, "ChangeClearPAD") == 0) { r[2] = 1; return; }

    /* InitHeap, _96_remove: nothing to do */
    r[2] = 0;
}

/* ============================================================
 * Runtime Initialization
 * ============================================================ */

bool ps1_runtime_init(void) {
    if (g_runtime_initialized) return true;

    printf("[PS1 RT] Initializing runtime...\n");
    if (!ps1_cdrom_init()) return false;
    ps1_gpu_reset();
    ps1_sio_reset();
    ps1_spu_reset();
    ps1_memcard_init();
    for (int i = 0; i < 7; i++) g_dma[i].done_at = PS1_NO_EVENT;
    g_next_vblank = (uint64_t)240 * PS1_CYCLES_PER_LINE;
    reschedule();

    /* Initialize memory system */
    g_memory = ps1_memory_init();
    if (!g_memory) {
        printf("[PS1 RT] Failed to initialize memory\n");
        return false;
    }

    g_rdram = g_memory->rdram;
    g_extra_ram = g_memory->extra;
    g_ps1_rdram = g_rdram;

    /* Initial register state per PS-EXE header:
     * pc = entry point, sp = top of RAM - 16, gp = load address */
    memset(&g_ctx, 0, sizeof(g_ctx));
    g_ctx.pc = g_exe_entry_point;
    g_ctx.r[29] = 0x801FFFF0;
    g_ctx.r[28] = g_memory->exe_base;

    /* Initialize global context bios and mem pointers for HLE dispatch */
    g_ctx.bios = ps1_get_bios_instance();
    g_ctx.mem = ps1_get_global_memory();

    g_runtime_initialized = true;
    printf("[PS1 RT] Runtime initialized successfully\n");
    return true;
}

void ps1_runtime_shutdown(void) {
    if (g_memory) {
        ps1_memory_shutdown(g_memory);
        g_memory = NULL;
    }
    g_rdram = NULL;
    g_runtime_initialized = false;
}

/* Runs the guest from its entry point. The recompiled main loop never returns:
 * frames are presented and paced by the VBlank event. */
void ps1_runtime_run(void) {
    if (g_runtime_initialized) recomp_dispatch_c(g_rdram, &g_ctx, g_exe_entry_point);
}

/* ============================================================
 * Macro Implementations (matching ps1_runtime_macros.h)
 * ============================================================ */

/* These are provided as inline functions in ps1_runtime_macros.h (C++).
 * C runtime provides the underlying ps1_mem_read8/ps1_mem_write8 etc. functions.
 */

/* GTE functions - simple stubs that delegate to runtime */
uint32_t gte_read_data(ps1_cpu_context_t *ctx, uint8_t reg) {
    return ps1_gte_read_data(ctx, reg);
}

void gte_write_data(ps1_cpu_context_t *ctx, uint8_t reg, uint32_t val) {
    ps1_gte_write_data(ctx, reg, val);
}

uint32_t gte_read_control(ps1_cpu_context_t *ctx, uint8_t reg) {
    return ps1_gte_read_control(ctx, reg);
}

void gte_write_control(ps1_cpu_context_t *ctx, uint8_t reg, uint32_t val) {
    ps1_gte_write_control(ctx, reg, val);
}

/* GTE C++ class methods (for ps1::GTE namespace) */
uint32_t ps1_GTE_readData(ps1_cpu_context_t *ctx, uint8_t reg) {
    return ps1_gte_read_data(ctx, reg);
}

void ps1_GTE_writeData(ps1_cpu_context_t *ctx, uint8_t reg, uint32_t val) {
    ps1_gte_write_data(ctx, reg, val);
}

uint32_t ps1_GTE_readControl(ps1_cpu_context_t *ctx, uint8_t reg) {
    return ps1_gte_read_control(ctx, reg);
}

void ps1_GTE_writeControl(ps1_cpu_context_t *ctx, uint8_t reg, uint32_t val) {
    ps1_gte_write_control(ctx, reg, val);
}

/* SYSCALL macro - simplified */
void SYSCALL(recomp_context_t *ctx) {
    if (ctx->r[4] == 1) {  // EnterCritical
        ctx->r[2] = ctx->cop0[12] & 0x404;  // COP0_SR
        ctx->cop0[12] &= ~0x404u;
    } else if (ctx->r[4] == 2) {  // ExitCritical
        ctx->cop0[12] |= 0x404u;
    }
}
