/* SPDX-License-Identifier: GPL-3.0-only */
#include "smk_proto.h"
#include <string.h>

SMK_SIZE uint16_t smk_crc16(const uint8_t *d, size_t n, uint16_t crc)
{
    while (n--) {
        crc ^= (uint16_t)(*d++) << 8;
        for (int i = 0; i < 8; ++i)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

SMK_SIZE int smk_pack7(const uint8_t *raw, size_t n, uint8_t *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 7) {
        size_t g = n - i < 7 ? n - i : 7;
        if (o + 1 + g > cap) return -1;
        uint8_t msb = 0;
        for (size_t j = 0; j < g; ++j) msb |= (uint8_t)(((raw[i + j] >> 7) & 1) << j);
        out[o++] = msb;
        for (size_t j = 0; j < g; ++j) out[o++] = raw[i + j] & 0x7F;
    }
    return (int)o;
}

SMK_SIZE int smk_unpack7(const uint8_t *p, size_t n, uint8_t *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 8) {
        uint8_t msb = p[i];
        size_t g = n - i - 1 < 7 ? n - i - 1 : 7;
        if (o + g > cap) return -1;
        for (size_t j = 0; j < g; ++j)
            out[o++] = (uint8_t)(p[i + 1 + j] | (((msb >> j) & 1) << 7));
    }
    return (int)o;
}

int smk_template_render(const uint8_t *t, size_t n, uint8_t value, uint8_t ch,
                        uint8_t *out, size_t cap)
{
    size_t o = 0;
    int chk = -1;
    value &= 0x7F;
#define EMIT(b) do { if (o >= cap) return -1; out[o++] = (uint8_t)(b); } while (0)
#define EMIT_D(b) do { uint8_t _b = (uint8_t)(b); EMIT(_b); if (chk >= 0) chk += _b; } while (0)
    for (size_t i = 0; i < n; ++i) {
        uint8_t b = t[i];
        if (b < 0x80) { EMIT_D(b); continue; }
        switch (b) {
        case 0xF0: case 0xF7: EMIT(b); break;
        case SMK_TOK_VAL:     EMIT_D(value); break;
        case SMK_TOK_VAL_HI4: EMIT_D((value >> 4) & 0x0F); break;
        case SMK_TOK_VAL_LO4: EMIT_D(value & 0x0F); break;
        case SMK_TOK_STATUS_CH:
            if (++i >= n) return -1;
            EMIT((t[i] & 0xF0) | (ch & 0x0F)); break;
        case SMK_TOK_CHK_BEGIN: chk = 0; break;
        case SMK_TOK_CHK_ROLAND:
            if (chk < 0) return -1;
            EMIT((128 - chk % 128) % 128); chk = -1; break;
        case SMK_TOK_RAW:
            if (++i >= n) return -1;
            EMIT(t[i]); break;
        default: return -1;
        }
    }
#undef EMIT_D
#undef EMIT
    return (int)o;
}

SMK_SIZE int smk_slot_render(const uint8_t *s, uint8_t v, uint8_t key_ch, uint8_t *out, size_t cap)
{
    uint8_t ch = s[SMK_S_CH] == SMK_CH_KEY ? (key_ch & 0x0F) : (s[SMK_S_CH] & 0x0F);
    uint8_t p = s[SMK_S_PARAM];
    size_t o = 0;
    v &= 0x7F;
#define PUT3(a, b, c) do { if (o + 3 > cap) return -1; out[o++] = (a); out[o++] = (b); out[o++] = (c); } while (0)
    switch (s[SMK_S_KIND]) {
    case SMK_KIND_OFF: return 0;
    case SMK_KIND_CC: PUT3(0xB0 | ch, p, v); return (int)o;
    case SMK_KIND_NOTE:
        if (v) PUT3(0x90 | ch, p, v); else PUT3(0x80 | ch, p, 0);
        return (int)o;
    case SMK_KIND_PROGRAM:
        if (s[SMK_S_BANK_MSB] != SMK_NO_BANK) PUT3(0xB0 | ch, 0x00, s[SMK_S_BANK_MSB]);
        if (s[SMK_S_BANK_LSB] != SMK_NO_BANK) PUT3(0xB0 | ch, 0x20, s[SMK_S_BANK_LSB]);
        if (o + 2 > cap) return -1;
        out[o++] = 0xC0 | ch; out[o++] = p;
        return (int)o;
    case SMK_KIND_PITCHBEND: {
        unsigned v14 = v <= 64 ? (unsigned)v << 7 : 8192u + ((unsigned)(v - 64) * 8191u) / 63u;
        PUT3(0xE0 | ch, v14 & 0x7F, (v14 >> 7) & 0x7F);
        return (int)o;
    }
    case SMK_KIND_CHAN_PRESSURE:
        if (cap < 2) return -1;
        out[0] = 0xD0 | ch; out[1] = v;
        return 2;
    case SMK_KIND_TEMPLATE: {
        size_t n = s[SMK_S_TMPL_LEN];
        if (n > SMK_TMPL_MAX) return -1;
        return smk_template_render(s + SMK_S_TMPL, n, v, ch, out, cap);
    }
    }
#undef PUT3
    return -1;
}

SMK_SIZE unsigned smk_slot_mask(const uint8_t *s, uint8_t key_ch)
{
    if (s[SMK_S_NSTEPS] == SMK_MASK_NSTEPS) {
        unsigned m = s[SMK_S_STEPS] | (unsigned)s[SMK_S_STEPS + 1] << 8;
        if (m) return m;
    }
    return 1u << ((s[SMK_S_CH] == SMK_CH_KEY ? key_ch : s[SMK_S_CH]) & 0x0F);
}

SMK_SIZE unsigned smk_pedal_exp(const uint8_t *s, unsigned raw)
{
    unsigned lo = s[SMK_S_MIN], hi = s[SMK_S_MAX], v = raw > 127 ? 127 : raw;
    if (s[SMK_S_FLAGS] & SMK_FLAG_INVERT) v = 127 - v;
    if (lo >= hi) { lo = 0; hi = 127; }
    v = v < lo ? 0 : (v > hi ? hi : v) - lo;
    return (v * 127u + (hi - lo) / 2u) / (hi - lo);
}

SMK_SIZE int smk_preset_check(const uint8_t *p, size_t n)
{
    if (n < SMK_PRESET_SIZE) return SMK_ERR_BAD_LEN;
    if (memcmp(p, "SMKC", 4) != 0 || p[SMK_P_SCHEMA] != SMK_SCHEMA_VERSION) return SMK_ERR_BAD_SCHEMA;
    uint16_t c = (uint16_t)(p[SMK_CRC_OFFSET] | (p[SMK_CRC_OFFSET + 1] << 8));
    return smk_crc16(p, SMK_CRC_OFFSET, 0xFFFF) == c ? SMK_ERR_OK : SMK_ERR_BAD_CRC;
}

SMK_SIZE void smk_preset_seal(uint8_t *p)
{
    uint16_t c = smk_crc16(p, SMK_CRC_OFFSET, 0xFFFF);
    p[SMK_CRC_OFFSET] = (uint8_t)(c & 0xFF);
    p[SMK_CRC_OFFSET + 1] = (uint8_t)(c >> 8);
}

SMK_SIZE int smk_frame(uint8_t cmd, const uint8_t *pl, size_t n, uint8_t *out, size_t cap)
{
    if (n + 6 > cap) return -1;
    out[0] = 0xF0; out[1] = SMK_SYSEX_ID0; out[2] = SMK_SYSEX_ID1; out[3] = SMK_SYSEX_ID2;
    out[4] = cmd;
    if (n) memcpy(out + 5, pl, n);
    out[5 + n] = 0xF7;
    return (int)(n + 6);
}

int smk_frame_chunk(uint8_t cmd, uint8_t slot, uint8_t chunk, const uint8_t *preset,
                    uint8_t *out, size_t cap)
{
    if (chunk >= SMK_N_CHUNKS || cap < 9) return -1;
    size_t off = (size_t)chunk * SMK_CHUNK_SIZE;
    size_t n = SMK_PRESET_SIZE - off < SMK_CHUNK_SIZE ? SMK_PRESET_SIZE - off : SMK_CHUNK_SIZE;
    size_t o = 0;
    out[o++] = 0xF0; out[o++] = SMK_SYSEX_ID0; out[o++] = SMK_SYSEX_ID1; out[o++] = SMK_SYSEX_ID2;
    out[o++] = cmd; out[o++] = slot; out[o++] = chunk; out[o++] = SMK_N_CHUNKS;
    int k = smk_pack7(preset + off, n, out + o, cap - o);
    if (k < 0 || o + (size_t)k + 4 > cap) return -1;
    o += (size_t)k;
    uint16_t c = smk_crc16(preset + off, n, 0xFFFF);
    out[o++] = (c >> 14) & 0x03; out[o++] = (c >> 7) & 0x7F; out[o++] = c & 0x7F;
    out[o++] = 0xF7;
    return (int)o;
}

#define PEDAL_OFFSET (SMK_SLOTS_OFFSET + SMK_IDX_PEDAL * SMK_SLOT_SIZE)
SMK_SIZE void smk_globals_get(const uint8_t *p, uint8_t *g)
{
    memcpy(g, p + SMK_GLOBALS_HDR, SMK_GLOBALS_HDR_LEN);
    memcpy(g + SMK_GLOBALS_HDR_LEN, p + PEDAL_OFFSET, SMK_SLOT_SIZE);
}

SMK_SIZE void smk_globals_put(uint8_t *p, const uint8_t *g)
{
    memcpy(p + SMK_GLOBALS_HDR, g, SMK_GLOBALS_HDR_LEN);
    memcpy(p + PEDAL_OFFSET, g + SMK_GLOBALS_HDR_LEN, SMK_SLOT_SIZE);
}

SMK_SIZE int smk_frame_globals(uint8_t store, const uint8_t *g, uint8_t *out, size_t cap)
{
    uint8_t pl[SMK_MAX_TX];
    pl[0] = store;
    int k = smk_pack7(g, SMK_GLOBALS_SIZE, pl + 1, sizeof pl - 4);
    if (k < 0) return -1;
    uint16_t c = smk_crc16(g, SMK_GLOBALS_SIZE, 0xFFFF);
    uint8_t *e = pl + 1 + k;
    e[0] = (c >> 14) & 0x03; e[1] = (c >> 7) & 0x7F; e[2] = c & 0x7F;
    return smk_frame(SMK_CMD_GLOBALS, pl, (size_t)k + 4, out, cap);
}

SMK_SIZE int smk_globals_parse(const uint8_t *pl, size_t n, uint8_t *g)
{
    if (n < 5 || smk_unpack7(pl + 1, n - 4, g, SMK_GLOBALS_SIZE) != SMK_GLOBALS_SIZE) return SMK_ERR_BAD_LEN;
    unsigned c = (unsigned)pl[n - 3] << 14 | (unsigned)pl[n - 2] << 7 | pl[n - 1];
    return smk_crc16(g, SMK_GLOBALS_SIZE, 0xFFFF) == c ? SMK_ERR_OK : SMK_ERR_BAD_CRC;
}

SMK_SIZE int smk_frame_ack(uint8_t cmd, uint8_t err, uint8_t *out, size_t cap)
{
    uint8_t pl[2] = { cmd & 0x7F, err & 0x7F };
    return smk_frame(SMK_CMD_ACK, pl, 2, out, cap);
}

SMK_SIZE int smk_frame_parse(const uint8_t *f, size_t n, uint8_t *cmd, const uint8_t **pl, size_t *plen)
{
    if (n < 6 || f[0] != 0xF0 || f[n - 1] != 0xF7) return -1;
    if (f[1] != SMK_SYSEX_ID0 || f[2] != SMK_SYSEX_ID1 || f[3] != SMK_SYSEX_ID2) return -1;
    for (size_t i = 1; i + 1 < n; ++i) if (f[i] & 0x80) return -1;
    *cmd = f[4]; *pl = f + 5; *plen = n - 6;
    return 0;
}

SMK_SIZE int smk_chunk_apply(const uint8_t *pl, size_t plen, uint8_t *preset, uint8_t *slot_out, uint8_t *chunk_out)
{
    uint8_t raw[SMK_CHUNK_SIZE];
    if (plen < 3 + 3 + 2) return SMK_ERR_BAD_LEN;
    uint8_t slot = pl[0], chunk = pl[1];
    if (slot >= SMK_PRESET_SLOTS) return SMK_ERR_BAD_SLOT;
    if (chunk >= SMK_N_CHUNKS || pl[2] != SMK_N_CHUNKS) return SMK_ERR_BAD_LEN;
    int n = smk_unpack7(pl + 3, plen - 6, raw, sizeof raw);
    size_t off = (size_t)chunk * SMK_CHUNK_SIZE;
    size_t want = SMK_PRESET_SIZE - off < SMK_CHUNK_SIZE ? SMK_PRESET_SIZE - off : SMK_CHUNK_SIZE;
    if (n < 0 || (size_t)n != want) return SMK_ERR_BAD_LEN;
    uint16_t c = (uint16_t)((pl[plen - 3] << 14) | (pl[plen - 2] << 7) | pl[plen - 1]);
    if (smk_crc16(raw, (size_t)n, 0xFFFF) != c) return SMK_ERR_BAD_CRC;
    memcpy(preset + off, raw, (size_t)n);
    if (slot_out) *slot_out = slot;
    if (chunk_out) *chunk_out = chunk;
    return SMK_ERR_OK;
}
