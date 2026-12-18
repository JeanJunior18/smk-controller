/* SPDX-License-Identifier: GPL-3.0-only */
#include "ctl_map.h"
#include "smk_proto.h"
#include <string.h>

#define BIT_GET(a, i) (((a)[(i) >> 3] >> ((i) & 7)) & 1U)
#define BIT_SET(a, i, v) ((v) ? ((a)[(i) >> 3] |= (uint8_t)(1U << ((i) & 7))) \
                              : ((a)[(i) >> 3] &= (uint8_t)~(1U << ((i) & 7))))

SMK_SIZE static const uint8_t *slot_ptr(const struct ctl_map *m, unsigned idx)
{
    return m->preset + SMK_SLOTS_OFFSET + (size_t)idx * SMK_SLOT_SIZE;
}

static unsigned key_ch(const struct ctl_map *m) { return m->preset[SMK_P_KEY_CH] & 0x0F; }
unsigned ctl_map_key_ch(const struct ctl_map *m) { return key_ch(m); }

/* Dual: byte do preset (bit 7 ligado, bit 6 canal escolhido, bits 0-3 canal). Igual ao das teclas = desligado. */
SMK_SIZE int ctl_map_dual_ch(const struct ctl_map *m)
{
    unsigned b = m->preset[SMK_P_DUAL];
    unsigned ch = b & SMK_DUAL_SET ? b & 0x0Fu : SMK_DUAL_DEFAULT_CH;
    return (b & SMK_DUAL_ON) && ch != key_ch(m) ? (int)ch : -1;
}

SMK_SIZE unsigned ctl_map_keys_mask(const struct ctl_map *m)
{
    int d = ctl_map_dual_ch(m);
    return 1u << key_ch(m) | (d >= 0 ? 1u << d : 0);
}

/* Canal do slot como máscara: os que seguem as teclas (CH_KEY) tocam também no dual. */
static unsigned ch_mask(const struct ctl_map *m, const uint8_t *s)
{
    return s[SMK_S_CH] == SMK_CH_KEY ? ctl_map_keys_mask(m) : 1u << (s[SMK_S_CH] & 0x0F);
}

/* ---------- saída ---------- */
SMK_SIZE static unsigned msg_len(uint8_t status)
{
    switch (status & 0xF0) {
    case 0xC0: case 0xD0: return 2;
    case 0x80: case 0x90: case 0xA0: case 0xB0: case 0xE0: return 3;
    }
    switch (status) {
    case 0xF1: case 0xF3: return 2;
    case 0xF2: return 3;
    default: return 1;   /* F6, F8-FF */
    }
}

SMK_SIZE int ctl_emit_stream(const uint8_t *b, size_t n, ctl_out_fn out, void *user)
{
    size_t i = 0;
    int count = 0;
    while (i < n) {
        uint8_t s = b[i];
        size_t len;
        if (s == 0xF0) {
            size_t j = i + 1;
            while (j < n && b[j] != 0xF7) {
                if (b[j] & 0x80) return -1;
                ++j;
            }
            if (j >= n) return -1;
            len = j - i + 1;
        } else if (s & 0x80) {
            len = msg_len(s);
            if (i + len > n) return -1;
            for (size_t k = 1; k < len; ++k) if (b[i + k] & 0x80) return -1;
        } else {
            return -1;   /* sem running status */
        }
        out(b + i, len, user);
        i += len;
        ++count;
    }
    return count;
}

SMK_SIZE static void send_slot(struct ctl_map *m, unsigned idx, uint8_t value)
{
    uint8_t buf[96];
    const uint8_t *s = slot_ptr(m, idx);
    int n = smk_slot_render(s, value, (uint8_t)key_ch(m), buf, sizeof buf);
    if (n > 0) ctl_emit_stream(buf, (size_t)n, m->out, m->user);
    /* Dual: pitch e modulação que seguem as teclas vão também para a outra parte (pads, knobs e botões não). */
    int d = ctl_map_dual_ch(m);
    if (d >= 0 && (idx == SMK_IDX_PITCH || idx == SMK_IDX_MOD) && s[SMK_S_CH] == SMK_CH_KEY) {
        n = smk_slot_render(s, value, (uint8_t)d, buf, sizeof buf);
        if (n > 0) ctl_emit_stream(buf, (size_t)n, m->out, m->user);
    }
    m->value[idx] = value;
    if (s[SMK_S_KIND] == SMK_KIND_CC && s[SMK_S_PARAM] == 64) {      /* CC64 direto (ex.: pad MOMENTARY): mantém sus_out em dia */
        unsigned ch = 1u << ((s[SMK_S_CH] == SMK_CH_KEY ? key_ch(m) : s[SMK_S_CH]) & 0x0F);
        m->sus_out = (uint16_t)(value >= 64 ? m->sus_out | ch : m->sus_out & ~ch);
    }
}

SMK_SIZE static void send3(struct ctl_map *m, uint8_t a, uint8_t b, uint8_t c)
{
    uint8_t msg[3] = { a, b, c };
    m->out(msg, 3, m->user);
}

/* ---------- pedal e sustain ---------- */
static const uint8_t *pedal_slot(const struct ctl_map *m) { return slot_ptr(m, SMK_IDX_PEDAL); }
/* Pedal que pega o canal das teclas pega também o do dual. */
static unsigned pedal_mask(const struct ctl_map *m)
{
    unsigned mask = smk_slot_mask(pedal_slot(m), (uint8_t)key_ch(m));
    return mask >> key_ch(m) & 1u ? mask | ctl_map_keys_mask(m) : mask;
}

SMK_SIZE static void send_cc(struct ctl_map *m, unsigned mask, unsigned cc, unsigned val)
{
    for (unsigned ch = 0; ch < 16; ++ch)
        if (mask >> ch & 1u) send3(m, (uint8_t)(0xB0 | ch), (uint8_t)cc, (uint8_t)val);
}

/* Botão ou pad que trava o sustain (CC64 TOGGLE, ex.: PARAM no preset padrão). */
static int is_latch(const uint8_t *s)
{
    return s[SMK_S_KIND] == SMK_KIND_CC && s[SMK_S_PARAM] == 64 && s[SMK_S_MODE] == SMK_MODE_TOGGLE &&
           s[SMK_S_MIN] < 64 && s[SMK_S_MAX] >= 64;
}

SMK_SIZE static unsigned latch_mask(const struct ctl_map *m)
{
    unsigned mask = 0;
    for (unsigned i = 0; i < SMK_N_SLOTS; ++i) {
        const uint8_t *s = slot_ptr(m, i);
        if (i != SMK_IDX_PEDAL && BIT_GET(m->on, i) && is_latch(s))
            mask |= ch_mask(m, s);
    }
    return mask;
}

/* O sustain do XPS não depende do pedal do SMK: vai sempre para o canal das teclas. */
static unsigned xps_mask(const struct ctl_map *m) { return m->sus_xps ? ctl_map_keys_mask(m) : 0; }

/* Leva o CC64 de cada canal para o OU das fontes; só manda onde mudou. */
SMK_SIZE static void sus_update(struct ctl_map *m, unsigned src)
{
    unsigned want = latch_mask(m) | xps_mask(m) | (m->sus_local ? pedal_mask(m) : 0), old = m->sus_out;
    m->sus_out = (uint16_t)want;
    m->sus_src = (uint8_t)src;
    send_cc(m, want & ~old, 64, 127);
    send_cc(m, old & ~want, 64, 0);
    m->sus_src = CTL_SUS_NONE;
}

SMK_SIZE unsigned ctl_map_pedal_mode(const struct ctl_map *m)
{
    const uint8_t *s = pedal_slot(m);
    unsigned mode = s[SMK_S_MODE], cc = s[SMK_S_PARAM];
    if (s[SMK_S_KIND] != SMK_KIND_CC || (mode != SMK_MODE_ABS && mode != SMK_MODE_MOMENTARY)) return CTL_PEDAL_OTHER;
    if (cc == 64) return CTL_PEDAL_SUS;
    return mode == SMK_MODE_ABS && cc && cc != 32 ? CTL_PEDAL_EXP : CTL_PEDAL_OTHER;
}

/* Até a 0.9.6 a chave se invertia trocando os valores ligado/desligado (min > max): continua valendo. */
unsigned ctl_map_pedal_inverted(const struct ctl_map *m)
{
    const uint8_t *s = pedal_slot(m);
    return (unsigned)(s[SMK_S_FLAGS] & SMK_FLAG_INVERT) ^ (unsigned)(ctl_map_pedal_mode(m) == CTL_PEDAL_SUS && s[SMK_S_MIN] > s[SMK_S_MAX]);
}

SMK_SIZE void ctl_map_sus_xps(struct ctl_map *m, int down)
{
    if (!(pedal_slot(m)[SMK_S_FLAGS] & SMK_FLAG_SUS_XPS)) return;
    m->sus_xps = (uint8_t)!!down;
    sus_update(m, CTL_SUS_XPS);
}

/* Solta o pedal do SMK e manda CC64 = 0 em mask (além do que estiver ligado), menos onde uma trava ou o XPS segura. */
SMK_SIZE static void sus_drop(struct ctl_map *m, unsigned mask)
{
    unsigned keep = latch_mask(m) | xps_mask(m);
    m->sus_local = 0;
    mask |= m->sus_out;
    m->sus_out = (uint16_t)keep;
    send_cc(m, mask & ~keep, 64, 0);
}

SMK_SIZE static void exp_release(struct ctl_map *m)
{
    if (m->pedal_exp == 0xFF) return;                 /* o EXP não mandou nada: não há volume preso */
    m->pedal_exp = 0xFF;
    send_cc(m, pedal_mask(m), pedal_slot(m)[SMK_S_PARAM], 127);
}

SMK_SIZE void ctl_map_pedal_release(struct ctl_map *m)
{
    sus_drop(m, ctl_map_pedal_mode(m) == CTL_PEDAL_OTHER ? 0 : pedal_mask(m));
    exp_release(m);
}

SMK_SIZE void ctl_map_pedal_apply(struct ctl_map *m)
{
    if (ctl_map_pedal_mode(m) != CTL_PEDAL_EXP || !m->pedal_moved) return;
    unsigned v = smk_pedal_exp(pedal_slot(m), m->pedal_raw);
    if (v == m->pedal_exp) return;
    m->pedal_exp = m->value[SMK_IDX_PEDAL] = (uint8_t)v;
    send_cc(m, pedal_mask(m), pedal_slot(m)[SMK_S_PARAM], v);
}

SMK_SIZE void ctl_map_sus_panic(struct ctl_map *m, unsigned done)
{
    for (unsigned i = 0; i < SMK_N_SLOTS; ++i) if (is_latch(slot_ptr(m, i))) BIT_SET(m->on, i, 0);
    m->sus_xps = 0;
    m->sus_out &= (uint16_t)~done;
    sus_drop(m, (ctl_map_pedal_mode(m) == CTL_PEDAL_OTHER ? 0 : pedal_mask(m)) & ~done);
    exp_release(m);
}

/* ---------- valores ---------- */
SMK_SIZE static uint8_t scale(const uint8_t *s, unsigned raw)
{
    unsigned lo = s[SMK_S_MIN], hi = s[SMK_S_MAX];
    unsigned v;
    if (raw > 127) raw = 127;
    if (hi >= lo) v = lo + (raw * (hi - lo) + 63) / 127;
    else v = lo - (raw * (lo - hi) + 63) / 127;     /* faixa invertida também vale */
    if (s[SMK_S_FLAGS] & SMK_FLAG_INVERT) v = lo + hi - v;
    return (uint8_t)(v & 0x7F);
}

SMK_SIZE static int abs_slot(struct ctl_map *m, unsigned idx, unsigned raw)
{
    const uint8_t *s = slot_ptr(m, idx);
    if (s[SMK_S_KIND] == SMK_KIND_OFF) return -1;
    uint8_t v = scale(s, raw);
    if (v == m->value[idx] && BIT_GET(m->armed, idx)) return (int)idx;  /* sem repetição */
    BIT_SET(m->armed, idx, 1);
    send_slot(m, idx, v);
    return (int)idx;
}

/* Botões/pads: aplica o modo. pressed = 1 aperta, 0 solta. velocity para NOTE. */
static int button_slot(struct ctl_map *m, unsigned idx, int pressed, unsigned velocity,
                       struct ctl_held *held)
{
    const uint8_t *s = slot_ptr(m, idx);
    unsigned kind = s[SMK_S_KIND], mode = s[SMK_S_MODE];
    if (kind == SMK_KIND_OFF) return -1;

    if (kind == SMK_KIND_NOTE && held) {
        unsigned ch = s[SMK_S_CH] == SMK_CH_KEY ? key_ch(m) : (s[SMK_S_CH] & 0x0F);
        if (mode == SMK_MODE_TOGGLE) {
            if (!pressed) return (int)idx;
            int on = !BIT_GET(m->on, idx);
            BIT_SET(m->on, idx, on);
            if (on) { held->note = s[SMK_S_PARAM]; held->ch = (uint8_t)ch; held->ch2 = 0xFF; send3(m, (uint8_t)(0x90 | ch), s[SMK_S_PARAM], scale(s, velocity) ? scale(s, velocity) : 1); }
            else if (held->note != 0xFF) { send3(m, (uint8_t)(0x80 | held->ch), held->note, 0); held->note = 0xFF; }
            return (int)idx;
        }
        if (pressed) {
            uint8_t v = scale(s, velocity);
            held->note = s[SMK_S_PARAM]; held->ch = (uint8_t)ch; held->ch2 = 0xFF;
            send3(m, (uint8_t)(0x90 | ch), held->note, v ? v : 1);
        } else if (held->note != 0xFF) {
            send3(m, (uint8_t)(0x80 | held->ch), held->note, 0);
            held->note = 0xFF;
        }
        return (int)idx;
    }

    switch (mode) {
    case SMK_MODE_MOMENTARY:
        send_slot(m, idx, pressed ? s[SMK_S_MAX] : s[SMK_S_MIN]);
        break;
    case SMK_MODE_TOGGLE:
        if (pressed) {
            int on = !BIT_GET(m->on, idx);
            BIT_SET(m->on, idx, on);
            if (is_latch(s) && idx != SMK_IDX_PEDAL) {             /* sustain travado: entra no OU com o pedal */
                m->value[idx] = on ? s[SMK_S_MAX] : s[SMK_S_MIN];
                sus_update(m, CTL_SUS_NONE);
            } else send_slot(m, idx, on ? s[SMK_S_MAX] : s[SMK_S_MIN]);
        }
        break;
    case SMK_MODE_CYCLE: {
        unsigned n = s[SMK_S_NSTEPS];
        if (pressed && n && n <= SMK_STEPS_MAX) {
            unsigned i = m->cycle[idx] % n;
            send_slot(m, idx, s[SMK_S_STEPS + i] & 0x7F);
            m->cycle[idx] = (uint8_t)((i + 1) % n);
            BIT_SET(m->on, idx, (s[SMK_S_STEPS + i] & 0x7F) != s[SMK_S_MIN]);
        }
        break;
    }
    case SMK_MODE_TRIGGER:
    case SMK_MODE_ABS:      /* ABS num botão age como TRIGGER */
    default:
        if (pressed) send_slot(m, idx, s[SMK_S_MAX]);
        break;
    }
    return (int)idx;
}

/* ---------- API ---------- */
SMK_SIZE void ctl_map_init(struct ctl_map *m, const uint8_t *preset, ctl_out_fn out, void *user)
{
    memset(m, 0, sizeof *m);
    m->out = out;
    m->user = user;
    memset(m->keys, 0xFF, sizeof m->keys);
    memset(m->pads, 0xFF, sizeof m->pads);
    memset(m->fader_pos, 0xFF, sizeof m->fader_pos);
    m->pedal_raw = m->pedal_rest = m->pedal_exp = 0xFF;
    ctl_map_load(m, preset);
}

SMK_SIZE void ctl_map_load(struct ctl_map *m, const uint8_t *preset)
{
    if (m->preset) ctl_map_panic(m);
    m->preset = preset;
    memset(m->cycle, 0, sizeof m->cycle);
    memset(m->on, 0, sizeof m->on);
    memset(m->armed, 0, sizeof m->armed);
    for (unsigned i = 0; i < SMK_N_SLOTS; ++i) {
        const uint8_t *s = slot_ptr(m, i);
        m->value[i] = s[SMK_S_MIN];
    }
    /* Encoders infinitos começam no meio da faixa: o primeiro giro não "fecha" o som. */
    for (unsigned i = 0; i < SMK_COUNT_KNOB; ++i) {
        const uint8_t *s = slot_ptr(m, SMK_IDX_KNOB + i);
        m->value[SMK_IDX_KNOB + i] = (uint8_t)((s[SMK_S_MIN] + s[SMK_S_MAX] + 1) / 2);
    }
    m->value[SMK_IDX_PITCH] = 64;
    ctl_map_pedal_apply(m);
}

SMK_SIZE static int pickup_blocked(struct ctl_map *m, unsigned idx, unsigned raw, unsigned prev_raw)
{
    const uint8_t *s = slot_ptr(m, idx);
    if (!(s[SMK_S_FLAGS] & SMK_FLAG_PICKUP) || BIT_GET(m->armed, idx)) return 0;
    /* "Pega" quando a posição física cruza ou encosta no valor guardado. */
    uint8_t target = m->value[idx], now = scale(s, raw);
    uint8_t before = prev_raw > 127 ? now : scale(s, prev_raw);
    int crossed = (before <= target && now >= target) || (before >= target && now <= target);
    if (!crossed) return 1;
    BIT_SET(m->armed, idx, 1);
    return 0;
}

/* Nota da tecla id com oitava do preset, OCTAVE -/+ e transpose; -1 se cair fora de 0..127. */
SMK_SIZE int ctl_map_key_note(const struct ctl_map *m, unsigned id)
{
    int note = 48 + (int)id + 12 * ((int8_t)m->preset[SMK_P_OCTAVE] + m->oct_shift) + (int8_t)m->preset[SMK_P_TRANSPOSE];
    return note < 0 || note > 127 ? -1 : note;
}

/* Velocity com a curva do preset (1..127). */
SMK_SIZE unsigned ctl_map_velocity(const struct ctl_map *m, unsigned velocity)
{
    unsigned v = velocity > 127 ? 127 : velocity;
    switch (m->preset[SMK_P_VEL_CURVE]) {
    case SMK_VEL_SOFT: v = 127 - ((127 - v) * (127 - v)) / 127; break;   /* realça leve */
    case SMK_VEL_HARD: v = (v * v) / 127; break;                         /* exige força */
    case SMK_VEL_FIXED: v = m->preset[SMK_P_VEL_FIXED] & 0x7F; break;
    }
    return v ? v : 1;
}

/* Note Off de uma nota segurada, nos dois canais se ela saiu em dual. */
SMK_SIZE static void held_off(struct ctl_map *m, struct ctl_held *h)
{
    if (h->note == 0xFF) return;
    send3(m, (uint8_t)(0x80 | h->ch), h->note, 0);
    if (h->ch2 != 0xFF) send3(m, (uint8_t)(0x80 | h->ch2), h->note, 0);
    h->note = 0xFF;
}

SMK_SIZE int ctl_map_key(struct ctl_map *m, unsigned id, unsigned velocity)
{
    if (id >= CTL_KEYS) return -1;
    struct ctl_held *h = &m->keys[id];
    held_off(m, h);
    if (!velocity) return -1;
    int note = ctl_map_key_note(m, id);
    if (note < 0) return -1;
    unsigned v = ctl_map_velocity(m, velocity);
    int d = ctl_map_dual_ch(m);
    h->note = (uint8_t)note;
    h->ch = (uint8_t)key_ch(m);
    h->ch2 = (uint8_t)(d >= 0 ? d : 0xFF);
    send3(m, (uint8_t)(0x90 | h->ch), h->note, (uint8_t)v);
    if (d >= 0) send3(m, (uint8_t)(0x90 | d), h->note, (uint8_t)v);
    return -1;
}

SMK_SIZE void ctl_map_keys_off(struct ctl_map *m)
{
    for (unsigned i = 0; i < CTL_KEYS; ++i) held_off(m, &m->keys[i]);
}

SMK_SIZE void ctl_map_keys_sync(struct ctl_map *m) { sus_update(m, CTL_SUS_NONE); }

SMK_SIZE int ctl_map_pad(struct ctl_map *m, unsigned id, unsigned velocity)
{
    if (id >= CTL_PADS) return -1;
    unsigned idx = SMK_IDX_PAD + m->bank[CTL_BANK_PAD] * CTL_PADS + id;
    return button_slot(m, idx, velocity != 0, velocity, &m->pads[id]);
}

SMK_SIZE int ctl_map_pressure(struct ctl_map *m, unsigned id, unsigned value)
{
    (void)id;
    return abs_slot(m, SMK_IDX_PAD_PRESSURE, value);
}

SMK_SIZE int ctl_map_encoder(struct ctl_map *m, unsigned id, int delta)
{
    if (id >= CTL_KNOBS || !delta) return -1;
    unsigned idx = SMK_IDX_KNOB + m->bank[CTL_BANK_KNOB] * CTL_KNOBS + id;
    const uint8_t *s = slot_ptr(m, idx);
    if (s[SMK_S_KIND] == SMK_KIND_OFF) return -1;
    /* O encoder é infinito: o estado é o valor no domínio do slot. */
    int lo = s[SMK_S_MIN] < s[SMK_S_MAX] ? s[SMK_S_MIN] : s[SMK_S_MAX];
    int hi = s[SMK_S_MIN] < s[SMK_S_MAX] ? s[SMK_S_MAX] : s[SMK_S_MIN];
    int v = (int)m->value[idx] + delta;
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    if (v == m->value[idx] && BIT_GET(m->armed, idx)) return (int)idx;
    BIT_SET(m->armed, idx, 1);
    send_slot(m, idx, (uint8_t)v);
    return (int)idx;
}

SMK_SIZE int ctl_map_fader(struct ctl_map *m, unsigned id, unsigned value)
{
    if (id >= CTL_FADERS) return -1;
    unsigned idx = SMK_IDX_FADER + m->bank[CTL_BANK_FADER] * CTL_FADERS + id;
    unsigned prev = m->fader_pos[id];
    m->fader_pos[id] = (uint8_t)(value > 127 ? 127 : value);
    if (slot_ptr(m, idx)[SMK_S_KIND] == SMK_KIND_OFF) return -1;
    if (pickup_blocked(m, idx, value, prev)) return (int)idx;
    return abs_slot(m, idx, value);
}

SMK_SIZE int ctl_map_wheel(struct ctl_map *m, unsigned wheel, unsigned value)
{
    if (wheel > 1) return -1;
    return abs_slot(m, wheel ? SMK_IDX_MOD : SMK_IDX_PITCH, value);
}

SMK_SIZE int ctl_map_pedal(struct ctl_map *m, unsigned value)
{
    unsigned mode = ctl_map_pedal_mode(m);
    if (value > 127) value = 127;
    m->pedal_raw = (uint8_t)value;
    if (m->pedal_rest == 0xFF) m->pedal_rest = (uint8_t)value;
    if (value > m->pedal_rest + 3u || value + 3u < m->pedal_rest) m->pedal_moved = 1;
    /* Sem pedal plugado a entrada flutua e repete "solto": só age quando o estado muda. */
    unsigned down = m->pedal_down ? value > 57 : value >= 70;
    int edge = down != m->pedal_down;
    m->pedal_down = (uint8_t)down;
    if (mode == CTL_PEDAL_EXP) {
        uint8_t before = m->pedal_exp;
        ctl_map_pedal_apply(m);
        return before == m->pedal_exp ? -1 : SMK_IDX_PEDAL;
    }
    if (!edge) return -1;
    if (mode == CTL_PEDAL_OTHER) return button_slot(m, SMK_IDX_PEDAL, (int)down, value, 0);
    m->sus_local = (uint8_t)(down ^ ctl_map_pedal_inverted(m));
    m->value[SMK_IDX_PEDAL] = m->sus_local ? 127 : 0;
    sus_update(m, CTL_SUS_SMK);
    return SMK_IDX_PEDAL;
}

SMK_SIZE int ctl_map_octave(struct ctl_map *m, int delta)
{
    int o = m->oct_shift + delta;
    m->oct_shift = (int8_t)(o < -3 ? -3 : o > 3 ? 3 : o);
    return m->oct_shift;
}

SMK_SIZE int ctl_map_button(struct ctl_map *m, unsigned n, int pressed)
{
    if (n >= SMK_COUNT_BUTTON) return -1;
    return button_slot(m, SMK_IDX_BUTTON + n, pressed, 127, 0);
}

int ctl_map_slot_on(const struct ctl_map *m, unsigned idx)
{
    return idx < SMK_N_SLOTS ? (int)BIT_GET(m->on, idx) : 0;
}

SMK_SIZE void ctl_map_release_toggles(struct ctl_map *m)
{
    if (m->sus_xps) { m->sus_xps = 0; sus_update(m, CTL_SUS_XPS); }
    for (unsigned i = 0; i < SMK_N_SLOTS; ++i) {
        const uint8_t *s = slot_ptr(m, i);
        if (!BIT_GET(m->on, i) || s[SMK_S_KIND] != SMK_KIND_CC || s[SMK_S_MODE] != SMK_MODE_TOGGLE || s[SMK_S_CH] != SMK_CH_KEY) continue;
        BIT_SET(m->on, i, 0);
        if (is_latch(s) && i != SMK_IDX_PEDAL) { m->value[i] = s[SMK_S_MIN]; sus_update(m, CTL_SUS_NONE); }
        else send_slot(m, i, s[SMK_S_MIN]);
    }
}

SMK_SIZE void ctl_map_set_bank(struct ctl_map *m, unsigned which, unsigned bank)
{
    if (which > CTL_BANK_PAD || bank > 1 || m->bank[which] == bank) return;
    m->bank[which] = (uint8_t)bank;
    if (which == CTL_BANK_FADER) {
        /* Faders do novo banco só assumem depois de "pegar" o valor (se PICKUP). */
        for (unsigned i = 0; i < CTL_FADERS; ++i)
            BIT_SET(m->armed, SMK_IDX_FADER + bank * CTL_FADERS + i, 0);
    }
}

SMK_SIZE unsigned ctl_map_bank(const struct ctl_map *m, unsigned which)
{
    return which <= CTL_BANK_PAD ? m->bank[which] : 0;
}

SMK_SIZE void ctl_map_panic(struct ctl_map *m)
{
    ctl_map_keys_off(m);
    for (unsigned i = 0; i < CTL_PADS; ++i) held_off(m, &m->pads[i]);
    unsigned keys = ctl_map_keys_mask(m);
    m->sus_xps = 0;
    for (unsigned i = 0; i < SMK_N_SLOTS; ++i) if (is_latch(slot_ptr(m, i))) BIT_SET(m->on, i, 0);
    sus_drop(m, (ctl_map_pedal_mode(m) == CTL_PEDAL_OTHER ? 0 : pedal_mask(m)) | keys);    /* solta sustain */
    /* O EXP fica como está: o pedal é igual em todos os presets, e mandar 127 daria um salto de volume na troca. */
    send_cc(m, keys, 123, 0);   /* All Notes Off */
}

SMK_SIZE uint32_t ctl_map_pad_color(const struct ctl_map *m, unsigned id)
{
    if (id >= CTL_PADS) return 0;
    unsigned idx = SMK_IDX_PAD + m->bank[CTL_BANK_PAD] * CTL_PADS + id;
    const uint8_t *s = slot_ptr(m, idx);
    if (s[SMK_S_KIND] == SMK_KIND_OFF) return 0;
    uint32_t r = s[SMK_S_R], g = s[SMK_S_G], b = s[SMK_S_B];
    unsigned mode = s[SMK_S_MODE];
    if ((mode == SMK_MODE_TOGGLE || mode == SMK_MODE_CYCLE) && !BIT_GET(m->on, idx)) {
        r >>= 2; g >>= 2; b >>= 2;
    }
    return (r << 16) | (g << 8) | b;
}
