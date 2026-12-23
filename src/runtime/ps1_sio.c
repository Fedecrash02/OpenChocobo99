/* SIO0: controller / memory card serial port, with up to two pads, digital
 * (SCPH-1010) or analog, and a memory card in port 1. Where nothing is plugged in nobody
 * answers: the data line floats high and /ACK is never pulsed. */

#include "ps1_hw.h"
#include "../engine/core/platform.h"
#include <string.h>

#define STAT_TX_READY 0x0001u
#define STAT_RX_READY 0x0002u
#define STAT_TX_IDLE  0x0004u
#define STAT_ACK      0x0080u           /* /ACK input is low */
#define STAT_IRQ      0x0200u

#define CTRL_TXEN     0x0001u
#define CTRL_SELECT   0x0002u           /* /JOYn output is low */
#define CTRL_ACK_IRQ  0x0010u
#define CTRL_RESET    0x0040u
#define CTRL_ACKINTEN 0x1000u
#define CTRL_PORT2    0x2000u

/* A digital pad pulls /ACK low about 14 us after the last bit, a card after 5,
 * for about 3 us. */
#define PAD_ACK_DELAY 450u
#define CARD_ACK_DELAY 170u
#define ACK_WIDTH 100u

enum { PAD_COMMAND, PAD_ID_HIGH, PAD_KEYS_LOW, PAD_KEYS_HIGH, PAD_STICKS, PAD_IGNORE = PAD_STICKS + 4 };
enum { DEV_NONE, DEV_PAD, DEV_CARD, DEV_IGNORE };       /* addressed by the first byte */

static struct {
    uint16_t mode, ctrl, baud;
    uint8_t  tx, rx;
    bool     tx_busy, rx_full, ack, irq;
    uint64_t byte_done, ack_start, ack_end;
    int      device, pad_state;
    uint16_t keys;                      /* active low, latched once per packet */
    uint8_t  sticks[4];
    bool     analog;
    struct {
        uint32_t step, frame;
        uint8_t  command, last, checksum, status;
        uint8_t  data[128];
    } card;
} sio;

void ps1_sio_reset(void) {
    memset(&sio, 0, sizeof(sio));
    sio.byte_done = sio.ack_start = sio.ack_end = PS1_NO_EVENT;
}

static uint32_t port(void) { return (sio.ctrl & CTRL_PORT2) ? 1u : 0u; }

/* One full-duplex byte with the pad. Returns true if the pad acknowledges. */
static bool pad_exchange(uint8_t out, uint8_t *in) {
    *in = 0xFF;
    switch (sio.pad_state) {
    case PAD_COMMAND:                   /* ID low byte goes out during the command */
        sio.analog = platform_pad_sticks(port(), sio.sticks);
        *in = sio.analog ? 0x73 : 0x41;
        sio.pad_state = out == 0x42 ? PAD_ID_HIGH : PAD_IGNORE;
        return out == 0x42;
    case PAD_ID_HIGH:
        *in = 0x5A;
        sio.keys = (uint16_t)~platform_pad_buttons(port());
        sio.pad_state = PAD_KEYS_LOW;
        return true;
    case PAD_KEYS_LOW:
        *in = (uint8_t)sio.keys;
        sio.pad_state = PAD_KEYS_HIGH;
        return true;
    case PAD_KEYS_HIGH:                 /* the last byte is not acknowledged */
        *in = (uint8_t)(sio.keys >> 8);
        sio.pad_state = sio.analog ? PAD_STICKS : PAD_IGNORE;
        return sio.analog;
    case PAD_STICKS: case PAD_STICKS + 1: case PAD_STICKS + 2: case PAD_STICKS + 3:
        *in = sio.sticks[sio.pad_state - PAD_STICKS];
        return ++sio.pad_state != PAD_IGNORE;
    default:
        return false;
    }
}

/* One byte with the card. `step` counts the bytes after the address (81h). */
static bool card_exchange(uint8_t out, uint8_t *in) {
    static const uint8_t id[] = { 0x5A, 0x5D, 0x5C, 0x5D, 0x04, 0x00, 0x00, 0x80 };
    const uint32_t s = sio.card.step++;
    const uint8_t prev = sio.card.last;
    sio.card.last = out;
    *in = 0xFF;
    if (s == 0) {                       /* the flag byte goes out with the command */
        *in = ps1_memcard_fresh() ? 0x08 : 0x00;
        sio.card.command = out;
        return out == 'R' || out == 'W' || out == 'S';
    }
    if (sio.card.command == 'S') {      /* get ID */
        *in = id[s - 1u];
        return s < sizeof(id);
    }
    switch (s) {
    case 1: *in = 0x5A; return true;
    case 2: *in = 0x5D; return true;
    case 3: *in = 0x00; sio.card.frame = (uint32_t)out << 8; return true;
    case 4:
        *in = prev;
        sio.card.frame |= out;
        sio.card.checksum = prev ^ out;
        return true;
    default: break;
    }
    const bool valid = sio.card.frame < PS1_CARD_FRAMES;
    if (sio.card.command == 'R') {
        switch (s) {
        case 5: *in = 0x5C; return true;
        case 6: *in = 0x5D; return true;
        case 7: *in = valid ? (uint8_t)(sio.card.frame >> 8) : 0xFF; return true;
        case 8: *in = valid ? (uint8_t)sio.card.frame : 0xFF; return valid;
        case 137: *in = sio.card.checksum; return true;
        case 138: *in = 'G'; return false;
        default:
            if (s > 138u) return false;
            *in = ps1_memcard_frame(sio.card.frame)[s - 9u];
            sio.card.checksum ^= *in;
            return true;
        }
    }
    *in = prev;                         /* write: the card echoes the previous byte */
    if (s < 133u) {
        sio.card.data[s - 5u] = out;
        sio.card.checksum ^= out;
        return true;
    }
    switch (s) {
    case 133: sio.card.status = !valid ? 0xFF : out != sio.card.checksum ? 'N' : 'G'; return true;
    case 134: *in = 0x5C; return true;
    case 135: *in = 0x5D; return true;
    case 136:
        if (sio.card.status == 'G' && !ps1_memcard_write_frame(sio.card.frame, sio.card.data)) sio.card.status = 'N';
        *in = sio.card.status;
        return false;
    default: *in = 0xFF; return false;
    }
}

/* Returns the delay of /ACK, or 0 if nobody acknowledges. */
static uint32_t exchange(uint8_t out, uint8_t *in) {
    *in = 0xFF;
    switch (sio.device) {
    case DEV_NONE:
        if (out == 0x01 && platform_pad_connected(port())) { sio.device = DEV_PAD; sio.pad_state = PAD_COMMAND; return PAD_ACK_DELAY; }
        if (out == 0x81 && port() == 0 && ps1_memcard_present()) {
            sio.device = DEV_CARD;
            sio.card.step = 0;
            return CARD_ACK_DELAY;
        }
        sio.device = DEV_IGNORE;
        return 0;
    case DEV_PAD:  return pad_exchange(out, in) ? PAD_ACK_DELAY : 0;
    case DEV_CARD: return card_exchange(out, in) ? CARD_ACK_DELAY : 0;
    default:       return 0;
    }
}

static void start_byte(void) {
    static const uint8_t factor[4] = { 1, 1, 16, 64 };
    sio.tx_busy = true;
    sio.byte_done = ps1_hw_now() + 8u * (uint64_t)(sio.baud ? sio.baud : 1u) * factor[sio.mode & 3u];
}

void ps1_sio_run(uint64_t now) {
    if (now >= sio.byte_done) {
        const uint64_t end = sio.byte_done;
        uint32_t ack = 0;
        sio.byte_done = PS1_NO_EVENT;
        sio.tx_busy = false;
        sio.rx = 0xFF;
        if (sio.ctrl & CTRL_SELECT) ack = exchange(sio.tx, &sio.rx);
        sio.rx_full = true;
        if (ack) sio.ack_start = end + ack;
    }
    if (now >= sio.ack_start) {
        sio.ack_end = sio.ack_start + ACK_WIDTH;
        sio.ack_start = PS1_NO_EVENT;
        sio.ack = true;
        if ((sio.ctrl & CTRL_ACKINTEN) && !sio.irq) {
            sio.irq = true;
            ps1_raise_interrupt(PS1_IRQ_SIO0);
        }
    }
    if (now >= sio.ack_end) {
        sio.ack_end = PS1_NO_EVENT;
        sio.ack = false;
    }
}

uint64_t ps1_sio_next_event(void) {
    uint64_t t = sio.byte_done;
    if (sio.ack_start < t) t = sio.ack_start;
    if (sio.ack_end < t) t = sio.ack_end;
    return t;
}

uint32_t ps1_sio_read(uint32_t reg) {
    switch (reg & 0xEu) {
    case 0x0: {
        const uint8_t v = sio.rx_full ? sio.rx : 0xFF;
        sio.rx_full = false;
        return v;
    }
    case 0x4:
        return (sio.tx_busy ? 0u : STAT_TX_READY | STAT_TX_IDLE) | (sio.rx_full ? STAT_RX_READY : 0u) |
               (sio.ack ? STAT_ACK : 0u) | (sio.irq ? STAT_IRQ : 0u);
    case 0x8: return sio.mode;
    case 0xA: return sio.ctrl;
    case 0xE: return sio.baud;
    default:  return 0;
    }
}

void ps1_sio_write(uint32_t reg, uint32_t value) {
    switch (reg & 0xEu) {
    case 0x0:
        sio.tx = (uint8_t)value;
        if (sio.ctrl & CTRL_TXEN) start_byte();
        break;
    case 0x8: sio.mode = (uint16_t)value; break;
    case 0xA:
        if (value & CTRL_RESET) { ps1_sio_reset(); break; }
        if (value & CTRL_ACK_IRQ) sio.irq = false;
        /* Releasing /JOYn or addressing the other port ends the packet. */
        if (!(value & CTRL_SELECT) || ((value ^ sio.ctrl) & CTRL_PORT2)) {
            sio.device = DEV_NONE;
            sio.ack = false;
            sio.ack_start = sio.ack_end = PS1_NO_EVENT;
        }
        sio.ctrl = (uint16_t)(value & ~(CTRL_ACK_IRQ | CTRL_RESET));
        break;
    case 0xE: sio.baud = (uint16_t)value; break;
    default: break;
    }
}
