/* SPDX-License-Identifier: GPL-3.0-only
 * Mapper do modo controlador: evento físico -> mensagens MIDI do preset.
 * Puro (sem SDK, sem malloc): testável no PC. A saída é um callback que
 * recebe UMA mensagem MIDI completa por chamada. */
#ifndef CTL_MAP_H
#define CTL_MAP_H
#include <stddef.h>
#include <stdint.h>
#include "smk_contract.h"
#include "ctl.h"

typedef void (*ctl_out_fn)(const uint8_t *msg, size_t n, void *user);

enum { CTL_KEYS = 37, CTL_PADS = 16, CTL_KNOBS = 8, CTL_FADERS = 4 };
enum { CTL_BANK_KNOB, CTL_BANK_FADER, CTL_BANK_PAD };

enum { CTL_SUS_NONE, CTL_SUS_SMK, CTL_SUS_XPS };

struct ctl_held { uint8_t note, ch, ch2; };   /* note 0xFF = livre; ch2 = canal do dual (0xFF = nenhum) */

struct ctl_map {
    const uint8_t *preset;                /* SMK_PRESET_SIZE bytes, já validado */
    ctl_out_fn out;
    void *user;
    uint8_t bank[3];
    uint8_t value[SMK_N_SLOTS];           /* último valor enviado / estado ABS */
    uint8_t cycle[SMK_N_SLOTS];           /* próximo índice do CYCLE */
    uint8_t on[(SMK_N_SLOTS + 7) / 8];    /* TOGGLE ligado */
    uint8_t armed[(SMK_N_SLOTS + 7) / 8]; /* PICKUP: já "pegou" o valor */
    uint8_t fader_pos[CTL_FADERS];        /* posição física atual */
    uint8_t pedal_down;                   /* chave do pedal depois da histerese (só age na borda) */
    uint8_t pedal_raw, pedal_rest;        /* posição crua atual e a primeira lida; 0xFF = nenhuma ainda */
    uint8_t pedal_moved;                  /* mexeu desde que ligou: sem pedal no jack, o EXP não manda nada */
    uint8_t pedal_exp;                    /* último valor do EXP; 0xFF = nenhum */
    uint8_t sus_local, sus_xps;           /* sustain do pedal do SMK e do XPS */
    uint8_t sus_src;                      /* quem causou o último CC64: CTL_SUS_* */
    uint16_t sus_out;                     /* canais com CC64 = 127 enviado */
    int8_t oct_shift;                     /* OCTAVE -/+ do painel, -3..+3 (soma à oitava do preset) */
    struct ctl_held keys[CTL_KEYS];
    struct ctl_held pads[CTL_PADS];       /* nota segurada por pad (kind NOTE) */
};

void ctl_map_init(struct ctl_map *m, const uint8_t *preset, ctl_out_fn out, void *user);
/* Troca o preset mantendo bancos; solta notas presas antes. */
void ctl_map_load(struct ctl_map *m, const uint8_t *preset);

/* Eventos físicos. Retornam o índice do slot usado (para EVENT/Learn) ou -1. */
int ctl_map_key(struct ctl_map *m, unsigned id, unsigned velocity);   /* velocity 0 = solta */
int ctl_map_pad(struct ctl_map *m, unsigned id, unsigned velocity);   /* velocity 0 = solta */
int ctl_map_pressure(struct ctl_map *m, unsigned id, unsigned value);
int ctl_map_encoder(struct ctl_map *m, unsigned id, int delta);
int ctl_map_fader(struct ctl_map *m, unsigned id, unsigned value);
int ctl_map_wheel(struct ctl_map *m, unsigned wheel, unsigned value);  /* 0 pitch, 1 mod */
int ctl_map_pedal(struct ctl_map *m, unsigned value);

/* Pedal e sustain. O CC64 que sai é o OU do pedal, do sustain do XPS e dos botões/pads que travam o CC64 (TOGGLE). */
unsigned ctl_map_pedal_mode(const struct ctl_map *m);
unsigned ctl_map_pedal_inverted(const struct ctl_map *m);
void ctl_map_sus_xps(struct ctl_map *m, int down);      /* CC64 vindo do XPS: vai para o canal das teclas, seja qual for o modo e o canal do pedal (só com a flag SUS_XPS) */
/* Antes de mudar a config do pedal: solta o sustain do pedal (o do XPS continua) e devolve o EXP a 127 nos canais atuais. */
void ctl_map_pedal_release(struct ctl_map *m);
void ctl_map_pedal_apply(struct ctl_map *m);            /* depois de mudar: reenvia a posição do EXP */
/* O preset mandou All Notes Off (botão de pânico): solta também as travas. done = canais em que ele já mandou CC64 = 0. */
void ctl_map_sus_panic(struct ctl_map *m, unsigned done);
int ctl_map_button(struct ctl_map *m, unsigned n, int pressed);       /* n = 0..SMK_COUNT_BUTTON-1 */
/* Estado de um slot para LED: 1 = TOGGLE/CYCLE ligado. */
int ctl_map_slot_on(const struct ctl_map *m, unsigned idx);

int ctl_map_key_note(const struct ctl_map *m, unsigned id);
unsigned ctl_map_velocity(const struct ctl_map *m, unsigned velocity);
unsigned ctl_map_key_ch(const struct ctl_map *m);
/* Dual: canal que toca junto com as teclas (0..15), ou -1 se desligado ou igual ao canal das teclas. */
int ctl_map_dual_ch(const struct ctl_map *m);
/* Canais das teclas como máscara (bit n = canal n): o das teclas mais o do dual. */
unsigned ctl_map_keys_mask(const struct ctl_map *m);
/* Antes de mudar o dual ou o canal das teclas: Note Off das teclas seguradas nos canais de agora. */
void ctl_map_keys_off(struct ctl_map *m);
/* Depois: leva o sustain (pedal, travas e XPS) para os canais novos. */
void ctl_map_keys_sync(struct ctl_map *m);
/* OCTAVE -/+: soma delta e limita a -3..+3. Retorna o deslocamento atual. */
int ctl_map_octave(struct ctl_map *m, int delta);

/* Antes de trocar o canal das teclas: desliga o sustain do XPS e os CCs travados (TOGGLE, ex.: sustain) que o seguem, senão ficam presos no antigo. */
void ctl_map_release_toggles(struct ctl_map *m);

void ctl_map_set_bank(struct ctl_map *m, unsigned which, unsigned bank);
unsigned ctl_map_bank(const struct ctl_map *m, unsigned which);

/* Solta tudo que está segurado (notas, sustain) e manda All Notes Off no canal das teclas. */
void ctl_map_panic(struct ctl_map *m);

/* Cor do pad (0xRRGGBB) no banco atual. TOGGLE desligado sai em 1/4 do brilho. */
uint32_t ctl_map_pad_color(const struct ctl_map *m, unsigned id);

/* Divide um fluxo MIDI cru em mensagens e entrega uma a uma. Retorna nº de mensagens ou -1. */
int ctl_emit_stream(const uint8_t *bytes, size_t n, ctl_out_fn out, void *user);

#endif
