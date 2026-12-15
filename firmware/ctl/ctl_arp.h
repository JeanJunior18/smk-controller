/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * SMK Controller: arpejador. Lógica pura (sem SDK): recebe teclas e pulsos de clock (24 por semínima),
 * devolve Note On/Off pelo callback. Quem chama decide a origem do clock (MIDI clock do XPS ou interno). */
#ifndef CTL_ARP_H
#define CTL_ARP_H
#include <stddef.h>
#include <stdint.h>

#define CTL_ARP_NOTES 16
enum { CTL_ARP_UP, CTL_ARP_DOWN, CTL_ARP_UPDOWN, CTL_ARP_RANDOM, CTL_ARP_ORDER, CTL_ARP_MODES };
#define CTL_ARP_DIVS 6   /* 1/4 1/8 1/8T 1/16 1/16T 1/32 */

typedef void (*ctl_arp_send)(const uint8_t *m, size_t n, void *user);

struct ctl_arp {
    ctl_arp_send send; void *user;
    uint8_t on, hold, mode, div, octaves, gate;   /* div: índice 0..5; octaves 1..4; gate 10..100 % */
    uint8_t notes[CTL_ARP_NOTES], n;              /* na ordem em que foram apertadas */
    uint8_t down;                                 /* teclas fisicamente seguradas */
    uint8_t vel, ch, kick;
    uint8_t sounding;                             /* nota tocando (0xFF = nenhuma) */
    uint8_t sounding_ch;
    uint16_t pos;
    uint32_t tick, off_at, rnd;
    uint8_t gate_open;
};

void ctl_arp_init(struct ctl_arp *a, ctl_arp_send send, void *user);
unsigned ctl_arp_div_ticks(unsigned div);
/* Tecla (nota já com oitava/transpose e velocity já com a curva). */
void ctl_arp_key(struct ctl_arp *a, uint8_t note, uint8_t vel, uint8_t ch, int pressed);
/* Um pulso de clock (1/24 de semínima). tick_ms = duração de um pulso, para o gate. */
void ctl_arp_tick(struct ctl_arp *a, uint32_t now, uint32_t tick_ms);
/* Chamar sempre: fecha o gate na hora e toca a primeira nota logo que a tecla é apertada. */
void ctl_arp_service(struct ctl_arp *a, uint32_t now, uint32_t tick_ms);
void ctl_arp_enable(struct ctl_arp *a, int on);
void ctl_arp_set_hold(struct ctl_arp *a, int hold);
void ctl_arp_silence(struct ctl_arp *a);       /* Note Off da nota atual */

#endif
