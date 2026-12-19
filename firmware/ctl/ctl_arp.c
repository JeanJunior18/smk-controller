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

/* ---------- relógio ---------- */
SMK_SIZE void ctl_clock_init(struct ctl_clock *c)
{
    memset(c, 0, sizeof *c);
    c->tick_us = 20833u;                          /* 120 BPM */
    c->bpm = 120;
}

/* Duração típica de um pulso, dos últimos n intervalos de 8 pulsos. Um pulso perdido soma um pulso inteiro a 8
 * intervalos seguidos: eles são trazidos de volta para perto da referência, e a média usa só a metade do meio.
 * ref = duração conhecida, ou 0 para tirar a referência dos intervalos mais curtos (os que não têm perda). */
SMK_SIZE static uint32_t typical(const struct ctl_clock *c, unsigned n, uint32_t ref)
{
    int32_t v[CTL_CLOCK_SPANS];
    for (unsigned pass = ref ? 1 : 0; ; ++pass) {
        for (unsigned i = 0; i < n; ++i) {
            int32_t x = c->span[(c->span_w - 1u - i) % CTL_CLOCK_SPANS] * 1000;
            if (pass) {
                int32_t r = (int32_t)ref, d = x - 8 * r;
                x -= (d + (d > 0 ? r / 2 : -r / 2)) / r * r;
            }
            unsigned j = i;
            for (; j && v[j - 1] > x; --j) v[j] = v[j - 1];
            v[j] = x;
        }
        unsigned a = pass ? n / 4 : n / 8, b = pass ? n - n / 4 : n / 2;
        if (b <= a) b = a + 1;
        int32_t sum = 0;
        for (unsigned i = a; i < b; ++i) sum += v[i];
        ref = (uint32_t)sum / ((b - a) * 8u);
        ref = ref < 5000u ? 5000u : ref > 125000u ? 125000u : ref;   /* 20..500 BPM */
        if (pass) return ref;
    }
}

SMK_SIZE void ctl_clock_pulse(struct ctl_clock *c, uint32_t at_ms)
{
    uint32_t at = at_ms * 1000u;
    c->count++;
    if (!c->seen || at_ms - c->last_ms > 250u) {  /* começou ou voltou depois de uma pausa */
        c->seen = 1; c->acq = c->late = 0;
        c->nspan = 0;
        c->phase_us = at;
        c->last_ms = c->at[0] = at_ms;
        if ((int32_t)(c->done - c->count) >= 0) c->done = c->count - 1u;
        return;
    }
    c->last_ms = at_ms;
    if (c->acq < CTL_CLOCK_LOCK) {                /* aquisição: toca com os pulsos até ter intervalos bastantes */
        c->acq++;
        if (c->acq >= 8) {
            uint32_t d = at_ms - c->at[c->acq % 8u];
            c->span[c->span_w++ % CTL_CLOCK_SPANS] = (uint16_t)d;
            c->tick_us = typical(c, ++c->nspan, 0);
        }
        c->at[c->acq % 8u] = at_ms;
        c->phase_us = at;
        c->at_i = c->acq;
        if (c->acq < CTL_CLOCK_LOCK) return;
        c->avg64 = c->tick_us * 64u;
    } else {
        c->at_i = (uint8_t)((c->at_i + 1u) % 8u);
        c->span[c->span_w++ % CTL_CLOCK_SPANS] = (uint16_t)(at_ms - c->at[c->at_i]);
        if (c->nspan < CTL_CLOCK_SPANS) c->nspan++;
        c->at[c->at_i] = at_ms;
        int32_t tick = (int32_t)c->tick_us, err = (int32_t)(at - c->phase_us) - tick;
        c->phase_us += c->tick_us;
        if (err > tick / 2 || err < -tick / 2) {
            /* Muito fora: segue no próprio ritmo. Se não voltar em 24 pulsos, ou o andamento mudou (passa para o novo e
             * mantém a conta de pulsos, para continuar junto com o XPS) ou pulsos se perderam (acerta a conta). */
            c->late++;
            if (c->late == 5 || c->late == 21 || err < c->err_lo) c->err_lo = err;   /* menor desvio: ignora atrasos soltos */
            if (c->late == 8) c->err_mid = c->err_lo;
            if (c->late < 24) return;
            c->late = 0;
            /* Andamento novo: o desvio cresce a cada pulso, ou os intervalos saem do tempo atual mesmo descontadas as perdas. */
            int32_t off = (int32_t)typical(c, 16, c->tick_us) - tick, grow = c->err_lo - c->err_mid;
            int32_t k = (c->err_lo + (c->err_lo > 0 ? tick / 2 : -tick / 2)) / tick;
            if (off > tick / 25 || off < -tick / 25 || grow > tick * 13 / 10 || grow < -tick * 13 / 10) {
                c->tick_us = typical(c, 16, 0);
                c->avg64 = c->tick_us * 64u;
                c->phase_us = at;
                c->nspan = 16;                    /* os mais antigos são do andamento anterior */
            } else {
                c->count += (uint32_t)k;
                c->phase_us += (uint32_t)(k * tick);
            }
        } else {
            c->late = 0;
            c->phase_us += (uint32_t)(err / 8);
            int32_t off = (int32_t)typical(c, c->nspan, c->tick_us) - tick;
            c->tick_us += (uint32_t)(off / 16);   /* o desvio só corrige a posição: a média dele cai junto com as perdas */
            c->avg64 += (uint32_t)((int32_t)(c->tick_us * 64u - c->avg64) / (c->tick_us < 12000u ? 128 : c->tick_us < 15000u ? 64 : 32));
        }
    }
    /* A tela só muda quando o andamento sai de verdade do número mostrado (cada mudança redesenha o topo). */
    uint32_t t = c->avg64 / 64u, b10 = (25000000u + t / 2u) / t, shown = c->bpm * 10u, gap = shown > 2000u ? 13u : 7u;
    if (b10 > shown + gap || b10 + gap < shown) c->bpm = (uint16_t)((b10 + 5u) / 10u);
}

SMK_SIZE int ctl_clock_due(struct ctl_clock *c, uint32_t now_ms)
{
    int32_t ahead = (int32_t)(c->done - c->count);                /* < 0: pulsos recebidos e ainda não tocados */
    if (ahead >= 0 && (uint32_t)ahead * c->tick_us >= CTL_CLOCK_AHEAD_US) return 0;
    if (ahead >= -1 && c->acq >= CTL_CLOCK_LOCK) {
        uint32_t at = c->phase_us + (uint32_t)(ahead + 1) * c->tick_us;
        if ((int32_t)(now_ms * 1000u + 500u - at) < 0) return 0;
    } else if (ahead >= 0) return 0;
    c->done++;
    return 1;
}
