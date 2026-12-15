/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * SMK Controller: arpejador (ver ctl_arp.h). */
#include <string.h>
#include "ctl_arp.h"
#include "smk_proto.h"   /* SMK_SIZE */

static const uint8_t div_ticks[CTL_ARP_DIVS] = { 24, 12, 8, 6, 4, 3 };

unsigned ctl_arp_div_ticks(unsigned div) { return div_ticks[div < CTL_ARP_DIVS ? div : 3]; }

SMK_SIZE void ctl_arp_init(struct ctl_arp *a, ctl_arp_send send, void *user)
{
    memset(a, 0, sizeof *a);
    a->send = send; a->user = user;
    a->div = 3; a->octaves = 1; a->gate = 75;
    a->sounding = 0xFF;
    a->rnd = 0x2545F491u;
}

static void note(struct ctl_arp *a, uint8_t st, uint8_t n, uint8_t v)
{
    uint8_t m[3] = { st, n, v };
    a->send(m, 3, a->user);
}

SMK_SIZE void ctl_arp_silence(struct ctl_arp *a)
{
    if (a->sounding != 0xFF) note(a, (uint8_t)(0x80 | a->sounding_ch), a->sounding, 0);
    a->sounding = 0xFF;
    a->gate_open = 0;
}

static void clear(struct ctl_arp *a)
{
    a->n = 0; a->pos = 0;
    ctl_arp_silence(a);
}

/* Próxima nota do padrão: notas (ordenadas ou na ordem tocada) repetidas nas oitavas. */
SMK_SIZE static int pick(struct ctl_arp *a)
{
    uint8_t seq[CTL_ARP_NOTES];
    unsigned n = a->n;
    if (!n) return -1;
    memcpy(seq, a->notes, n);
    if (a->mode != CTL_ARP_ORDER)
        for (unsigned i = 1; i < n; ++i)
            for (unsigned j = i; j && seq[j - 1] > seq[j]; --j) { uint8_t t = seq[j]; seq[j] = seq[j - 1]; seq[j - 1] = t; }
    unsigned oct = a->octaves ? a->octaves : 1, len = n * oct, i;
    switch (a->mode) {
    case CTL_ARP_DOWN: i = len - 1 - a->pos % len; break;
    case CTL_ARP_UPDOWN:
        if (len == 1) i = 0;
        else { unsigned p = a->pos % (2 * len - 2); i = p < len ? p : 2 * len - 2 - p; }
        break;
    case CTL_ARP_RANDOM:
        a->rnd ^= a->rnd << 13; a->rnd ^= a->rnd >> 17; a->rnd ^= a->rnd << 5;
        i = a->rnd % len;
        break;
    default: i = a->pos % len; break;
    }
    a->pos++;
    int v = seq[i % n] + 12 * (int)(i / n);
    return v > 127 ? -1 : v;
}

SMK_SIZE static void step(struct ctl_arp *a, uint32_t now, uint32_t tick_ms)
{
    ctl_arp_silence(a);
    int v = pick(a);
    if (v < 0) return;
    a->sounding = (uint8_t)v;
    a->sounding_ch = a->ch;
    note(a, (uint8_t)(0x90 | a->ch), (uint8_t)v, a->vel ? a->vel : 100);
    uint32_t step_ms = ctl_arp_div_ticks(a->div) * (tick_ms ? tick_ms : 21u);   /* 21 ms = 120 BPM */
    a->off_at = now + step_ms * (a->gate ? a->gate : 75) / 100u;
    a->gate_open = a->gate < 100;
}

SMK_SIZE void ctl_arp_key(struct ctl_arp *a, uint8_t n, uint8_t vel, uint8_t ch, int pressed)
{
    if (pressed) {
        if (!a->down && a->hold) clear(a);        /* hold: um acorde novo troca o anterior */
        a->down++;
        a->vel = vel; a->ch = ch & 0x0F;
        for (unsigned i = 0; i < a->n; ++i) if (a->notes[i] == n) return;
        if (a->n >= CTL_ARP_NOTES) return;
        if (!a->n) { a->kick = 1; a->pos = 0; }    /* primeira nota: toca já, sem esperar o passo */
        a->notes[a->n++] = n;
        return;
    }
    if (a->down) a->down--;
    if (a->hold) return;
    for (unsigned i = 0; i < a->n; ++i)
        if (a->notes[i] == n) { memmove(a->notes + i, a->notes + i + 1, a->n - i - 1); a->n--; break; }
    if (!a->n) clear(a);
}

SMK_SIZE void ctl_arp_tick(struct ctl_arp *a, uint32_t now, uint32_t tick_ms)
{
    if (!a->on || !a->n) return;
    if (++a->tick >= ctl_arp_div_ticks(a->div)) { a->tick = 0; step(a, now, tick_ms); }
}

SMK_SIZE void ctl_arp_service(struct ctl_arp *a, uint32_t now, uint32_t tick_ms)
{
    if (!a->on) return;
    if (a->kick) { a->kick = 0; a->tick = 0; if (a->n) step(a, now, tick_ms); }
    if (a->gate_open && a->sounding != 0xFF && (int32_t)(now - a->off_at) >= 0) ctl_arp_silence(a);
}

SMK_SIZE void ctl_arp_enable(struct ctl_arp *a, int on)
{
    a->on = (uint8_t)!!on;
    clear(a);
    a->down = 0;
}

SMK_SIZE void ctl_arp_set_hold(struct ctl_arp *a, int hold)
{
    a->hold = (uint8_t)!!hold;
    if (!hold && !a->down) clear(a);
}
