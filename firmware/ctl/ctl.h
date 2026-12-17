/* SPDX-License-Identifier: GPL-3.0-only
 * Modo controlador: os ÚNICOS pontos chamados pelo app da M-VAVE (via patch). */
#ifndef CTL_H
#define CTL_H
#include <stddef.h>
#include <stdint.h>

#define CTL_FW_MAJOR 0
#define CTL_FW_MINOR 10
#define CTL_FW_PATCH 0

/* Setores da flash de usuário usados pelos presets (slots de projeto 7..14). */
#define CTL_FIRST_SECTOR 7u

void ctl_init(void);                     /* groove_transfer_init */
void ctl_poll(void);                     /* início de groove_transfer_poll (task de controle) */
int ctl_active(void);                    /* 1 = modo controlador */
/* Início de smk37_control_event. Retorna 1 quando o evento foi consumido. */
int ctl_control_event(unsigned kind, unsigned id, int value);
/* fm1_app_sysex (task de roteamento): 1 = frame nosso, enfileirado. */
int ctl_sysex(const uint8_t *m, size_t n);
/* fm1_app_midi_received (task de roteamento): observa Bank Select/Program Change e clock. source = FM1_MIDI_*. */
void ctl_midi_in(unsigned source, const uint8_t *m, size_t n);
unsigned ctl_bt_features(void);          /* máscara FM1_BT_* desejada (0 = Bluetooth desligado) */
uint32_t ctl_pad_color(unsigned pad);    /* smk37_pad_color quando ativo */
uint32_t ctl_led_mask(void);             /* LEDs dos botões físicos 0..17 (bit = id) */
int ctl_slot_reserved(unsigned project_slot); /* slots de projeto 7..14 */

/* Estado mostrado na tela. version muda a cada alteração; a tela só lê. */
#define CTL_GLOBAL_ITEMS 17
enum { CTL_G_KEYCH, CTL_G_CURVE, CTL_G_VFIX, CTL_G_OCT, CTL_G_TRANSP,
       CTL_G_ARP_MODE, CTL_G_ARP_DIV, CTL_G_ARP_OCT, CTL_G_ARP_GATE,
       CTL_G_PED_MODE, CTL_G_PED_CH, CTL_G_PED_CC, CTL_G_PED_POL, CTL_G_PED_CAL, CTL_G_PED_XPS, CTL_G_BT, CTL_G_CAL };   /* todos do aparelho: valem para qualquer preset */
/* Função do pedal (CTL_G_PED_MODE). */
enum { CTL_PEDAL_SUS, CTL_PEDAL_EXP, CTL_PEDAL_OTHER };   /* OTHER: desligado ou outra função do editor */
/* Valor de CTL_G_PED_CH: posição na lista do menu; VARIOS = combinação feita no site; CTL_PCH_RAW + n = canal n fora da lista. */
enum { CTL_PCH_KEYS, CTL_PCH_ALL, CTL_PCH_1, CTL_PCH_10 = 9, CTL_PCH_VARIOS = 10, CTL_PCH_RAW = 16 };
#define CTL_CAL_PEDAL 3                  /* cal_state: calibração do pedal (1 e 2 são das rodas) */
#define CTL_G_CURVE_FIXED 3              /* = SMK_VEL_FIXED */

enum { CTL_BT_ON = 1, CTL_BT_LINK = 2, CTL_BT_MIDI = 4 };   /* LINK: aparelho conectado; MIDI: um programa abriu a porta */

struct ctl_view {
    uint32_t version;
    char preset[17];      uint8_t slot;          /* slot 0x7F = padrão embutido, só na RAM */
    char tone[17];        char tone_id[8];       uint8_t tone_part;   /* parte 1..16, 0 = nenhum */
    uint8_t tone_pad, tone_bank, tone_msb, tone_lsb, tone_pc;          /* pad 1..16 (0 = ?), banco 1..3 */
    char action[20];      int16_t value;         uint8_t vmax;        /* value < 0: sem barra */
    uint8_t knob_bank, fader_bank, pad_bank;     int8_t octave;
    uint8_t sustain, porta, learn;
    uint8_t global, gsel;                        /* menu GLOBAL aberto, item escolhido */
    int8_t gval[CTL_GLOBAL_ITEMS];               /* canal (0..15), curva (0..3), vel fixa, oitava, transpose, arp... */
    uint8_t arp_on, arp_hold, arp_mode, arp_div, clock_ext;
    uint16_t bpm;                                /* do clock do XPS (ou o último medido) */
    uint8_t bt;                                  /* CTL_BT_*: estado do Bluetooth */
    uint8_t cal_state; uint16_t wraw[2];        /* calibração: etapa e leitura crua ao vivo (pedal: posição e curso) */
};
void ctl_view_get(struct ctl_view *v);

/* Tela (definidas em ctl_screen.inc, dentro de app/screen.c) */
void ctl_screen_run(void);    /* substitui groove_screen_control */
void ctl_screen_page(void);   /* substitui draw_page_body */

#endif
