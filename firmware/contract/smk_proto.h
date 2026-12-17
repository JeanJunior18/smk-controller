/* SPDX-License-Identifier: GPL-3.0-only
 * Contrato SMK-37 Controller — funções puras (sem I/O, sem malloc).
 * Mesmo comportamento de contract/reference.py; validado por tests/vectors.h. */
#ifndef SMK_PROTO_H
#define SMK_PROTO_H
#include <stddef.h>
#include <stdint.h>
#include "smk_contract.h"

/* Otimiza por tamanho no firmware (clang da JieLi); a flash do app está no limite. */
#if defined(__clang__)
#define SMK_SIZE __attribute__((minsize))
#else
#define SMK_SIZE
#endif

uint16_t smk_crc16(const uint8_t *data, size_t n, uint16_t crc); /* init 0xFFFF */

/* 8->7. Retornam bytes escritos ou -1 se não couber. */
int smk_pack7(const uint8_t *raw, size_t n, uint8_t *out, size_t cap);
int smk_unpack7(const uint8_t *packed, size_t n, uint8_t *out, size_t cap);

/* Template -> MIDI cru. Retorna bytes escritos ou -1 (token inválido/sem espaço). */
int smk_template_render(const uint8_t *tmpl, size_t n, uint8_t value, uint8_t ch,
                        uint8_t *out, size_t cap);

/* Mensagem de um slot (SMK_SLOT_SIZE bytes) para o valor final 0..127. */
int smk_slot_render(const uint8_t *slot, uint8_t value, uint8_t key_ch,
                    uint8_t *out, size_t cap);

/* Pedal: canais do slot (bit n = canal n+1) e valor do EXP para a posição crua 0..127. */
unsigned smk_slot_mask(const uint8_t *slot, uint8_t key_ch);
unsigned smk_pedal_exp(const uint8_t *slot, unsigned raw);

/* Preset: valida magic, schema e CRC. 0 = ok, senão SMK_ERR_*. */
int smk_preset_check(const uint8_t *preset, size_t n);
void smk_preset_seal(uint8_t *preset); /* recalcula o CRC */

/* Frames SysEx. Os builders retornam o tamanho do frame ou -1. */
int smk_frame(uint8_t cmd, const uint8_t *payload, size_t n, uint8_t *out, size_t cap);
int smk_frame_chunk(uint8_t cmd, uint8_t slot, uint8_t chunk, const uint8_t *preset,
                    uint8_t *out, size_t cap);
int smk_frame_ack(uint8_t cmd, uint8_t err, uint8_t *out, size_t cap);

/* Configurações do aparelho (SMK_GLOBALS_SIZE bytes): tira do preset, põe por cima dele, e o frame GLOBALS. */
void smk_globals_get(const uint8_t *preset, uint8_t *g);
void smk_globals_put(uint8_t *preset, const uint8_t *g);
int smk_frame_globals(uint8_t store, const uint8_t *g, uint8_t *out, size_t cap);
int smk_globals_parse(const uint8_t *payload, size_t plen, uint8_t *g);   /* 0 ou SMK_ERR_* */

/* Parser: se for frame SMK, devolve cmd e o payload (aponta dentro de f). */
int smk_frame_parse(const uint8_t *f, size_t n, uint8_t *cmd,
                    const uint8_t **payload, size_t *plen);

/* Payload de READ/WRITE -> grava o bloco em preset[chunk*CHUNK..]. 0 ou SMK_ERR_*. */
int smk_chunk_apply(const uint8_t *payload, size_t plen, uint8_t *preset,
                    uint8_t *slot_out, uint8_t *chunk_out);

#endif
