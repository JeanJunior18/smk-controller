/* SPDX-License-Identifier: GPL-3.0-only
 * Cola do modo controlador com o SDK: botões, flash, protocolo SysEx e saída USB.
 * Toda a lógica de mapeamento está em ctl_map.c. */
#include "ctl.h"
#include "ctl_map.h"
#include "ctl_arp.h"
#include "smk_proto.h"
#include "smk_default_packed.inc"
#include "fm1.h"
#include "smk37_controls.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>


/* Botões físicos (ids do scanner, 0..17), conferidos no SMK-37 Pro:
 * 0 KNOB BANK, 1 FADER BANK, 2 <, 3 >, 4 OCTAVE-, 5 OCTAVE+, 6 ARP, 7 NOTE REPEAT,
 * 8 SCALE, 9 CHORD, 10 GLOBAL, 11 BT, 12 PATCH, 13 PARAM, 14 FX, 15 SEQ, 16 SEQ PLAY, 17 SEQ REC.
 * BT: liga/desliga o Bluetooth (só MIDI por BLE, sem áudio); SHIFT + BT esquece os pareamentos MIDI.
 * KNOB BANK: toque = banco dos knobs; segurado junto com outro controle = SHIFT. */
enum { BTN_KNOB_BANK = 0, BTN_FADER_BANK = 1, BTN_PREV = 2, BTN_NEXT = 3, BTN_OCT_DOWN = 4,
       BTN_OCT_UP = 5, BTN_GLOBAL = 10, BTN_BT = 11, BTN_PATCH = 12, BTN_SEQ = 15, BTN_SEQ_PLAY = 16, BTN_SEQ_REC = 17, BTN_COUNT = 18,
       BTN_SHIFT = BTN_KNOB_BANK };

static uint8_t active[SMK_PRESET_SIZE];
static uint8_t scratch[SMK_PRESET_SIZE];      /* um só buffer temporário (task de controle) */
static uint8_t *staging;                    /* alocado só durante uma gravação */
static uint8_t staging_slot = 0xFF;
static uint64_t staging_mask;
static struct ctl_map map;
static uint8_t enabled = 1, learn, current = 0x7F, boot_pending = 1;
static uint32_t buttons;
static uint8_t shift_used, playing, learn_armed;
static uint8_t global_open, global_sel, global_dirty, global_save;   /* menu GLOBAL */
static uint8_t preset_dirty, preset_save;     /* menu GLOBAL, seção PRESET (dual): grava o preset aberto */
static uint8_t help_page;                     /* ajuda no PATCH: 1..CTL_HELP_PAGES, 0 = fechada */

/* Arpejador: segue o MIDI clock do XPS (F8, 24 por semínima). Sem clock há 500 ms, usa o último tempo medido. */
#define BTN_ARP 6
#define ARP_BUTTON_SLOT 0                     /* ARP é o 1º de SMK_BUTTON_IDS: se o slot estiver OFF, vira arpejador */
static struct ctl_arp arp;
static uint8_t arp_key_note[CTL_KEYS];        /* nota que cada tecla mandou ao arp (0xFF = nenhuma) */
/* A task de roteamento só anota a hora de cada F8; a de controle filtra (ctl_clock) e toca. */
#define CLK_RING 64u
static volatile uint32_t clk_at[CLK_RING], clk_w, clk_last_ms;
static volatile uint8_t clk_seen;
static struct ctl_clock clk;
static uint32_t clk_r, int_last_ms, int_acc_us;

/* Rodas: chegam cruas (0..639, ADC*5/8; patch em scan.c). Calibração salva no fim do setor do slot 0.
   Sem calibração: repouso = 1ª leitura e o curso vai sendo aprendido conforme a roda é movida. */
#define WCAL_MAGIC 0x4C414357u                 /* "WCAL" */
#define WCAL_OFFSET (FM1_FLASH_SECTOR_BYTES - 16u)
#define WHEEL_LEARN 60u                         /* curso inicial suposto antes de aprender */
struct wcal { uint32_t magic; uint16_t lo, mid, hi, rest, end, crc; };
static struct wcal wcal;                        /* magic = WCAL_MAGIC quando veio da calibração */
/* Ajustes do aparelho (não do preset), 8 bytes antes da calibração no mesmo setor. */
#define DEVCFG_MAGIC 0x47464344u
#define DEVCFG_OFFSET (WCAL_OFFSET - 8u)
struct devcfg { uint32_t magic; uint8_t bt_boot, reserved; uint16_t crc; };
/* Configurações do menu GLOBAL: valem para todos os presets. Ficam aplicadas por cima de active; o registro vai antes dos
 * ajustes do aparelho, no mesmo setor. Sem registro (até a 0.9.6 eram do preset), vale o que o preset do boot trouxer. */
#define GLOB_MAGIC 0x424F4C47u
struct globrec { uint32_t magic; uint8_t data[SMK_GLOBALS_SIZE], reserved; uint16_t crc; };
#define GLOB_OFFSET (DEVCFG_OFFSET - sizeof(struct globrec))
static struct globrec glob;                     /* magic = GLOB_MAGIC depois de lido ou criado */
static struct devcfg devcfg;                    /* magic = DEVCFG_MAGIC quando já foi gravado */
static uint8_t cfg_dirty, cfg_save;

/* Bluetooth: a task de controle aplica bt_on no ctl_poll (o SDK pode responder "ocupado"). */
static uint8_t bt_on, bt_pending, bt_link, bt_lost;
static uint32_t bt_checked;
static uint16_t wraw[2], wmin[2], wmax[2], wrest[2];
static uint8_t wseen, cal_state, cal_save;      /* cal_state: 0 nada, 1 solte as rodas, 2 mova até o fim, CTL_CAL_PEDAL */

/* Calibração do pedal: menor e maior valor cru desde que começou. Um giro de knob manda vários passos seguidos:
 * o que vier logo depois de começar ou terminar é ignorado. */
enum { PCAL_GUARD_MS = 600, SUS_ECHO_MS = 20 };
static uint8_t pcal_lo, pcal_hi, pcal_used;
static uint32_t pcal_since;

/* Sustain vindo do XPS: a task de roteamento anota, o ctl_poll aplica. Um CC64 igual ao que acabamos de mandar é eco. */
static volatile uint8_t xsus_val, xsus_seq, sus_tx_val = 0xFF;
static volatile uint32_t sus_tx_ms;
static uint8_t xsus_done;
static uint8_t panic_seen; static uint16_t panic_sus0;   /* neste evento: saiu All Notes Off; canais que já receberam CC64 = 0 */

/* Último timbre anunciado pelo XPS (Bank Select + Program Change). Escrito na task de
 * roteamento, lido na de controle: bytes isolados, sem necessidade de trava. */
static volatile uint8_t cap_ok, cap_msb = SMK_NO_BANK, cap_lsb = SMK_NO_BANK, cap_pc;
static uint8_t pend_msb = SMK_NO_BANK, pend_lsb = SMK_NO_BANK;

/* Learn por pedido ao XPS: RQ1 do bloco "Scene Part" da parte das teclas (01 00 0p 00, 0x50 bytes).
 * Resposta DT1: +0x02 MSB, +0x03 LSB, +0x04 PC do tone. */
enum { XPS_DEV = 0x10, PART_BLOCK = 0x50, LEARN_TIMEOUT_MS = 800, FLASH_MS = 1000 };
static uint8_t learn_pad_pending = 0xFF, learn_part, flash_pad = 0xFF;
/* Dual: pergunta ao XPS o tone da parte do dual (mesmo pedido do learn) para mostrar na tela. */
static uint8_t dual_q_part = 0xFF;
static volatile uint8_t dual_want;
static uint32_t dual_q_since;
static uint32_t learn_since, flash_until, flash_color;
static uint8_t rx_from_xps, rx_port = FM1_MIDI_USB, learn_port = FM1_MIDI_USB;

/* Frame recebido (task de roteamento -> task de controle) */
static struct { uint8_t bytes[SMK_MAX_TX]; volatile unsigned length; } rx;
/* Resposta pendente (porta cheia) */
static struct { uint8_t bytes[SMK_MAX_TX]; unsigned length, port; uint32_t since; } tx;

/* ---------- saída ---------- */
/* ---------- visão para a tela ---------- */
static struct ctl_view view;

static void touch(void) { ++view.version; }

SMK_SIZE static void put_str(char *dst, size_t cap, const char *src, size_t n)
{
    size_t i = 0;
    for (; i + 1 < cap && i < n && src[i]; ++i) dst[i] = src[i];
    dst[i] = 0;
}

SMK_SIZE static void put_num(char *dst, int v)
{
    char tmp[6]; unsigned u = (unsigned)(v < 0 ? -v : v), i = 0;
    do { tmp[i++] = (char)('0' + u % 10); u /= 10; } while (u && i < sizeof tmp);
    if (v < 0) *dst++ = '-';
    while (i) *dst++ = tmp[--i];
    *dst = 0;
}

static void action(const char *text, int value)
{
    put_str(view.action, sizeof view.action, text, sizeof view.action);
    view.value = (int16_t)value;
    view.vmax = 127;
    view.action_ms = fm1_millis();
    touch();
}

/* Nomes curtos dos CCs mais usados no XPS. */
static const struct { uint8_t cc; char name[11]; } cc_names[] = {
    {1, "MODULACAO"}, {5, "PORTA TIME"}, {7, "VOLUME"}, {10, "PAN"}, {11, "EXPRESSION"},
    {71, "RESONANCE"}, {72, "RELEASE"}, {73, "ATTACK"}, {74, "CUTOFF"},
    {91, "REVERB"}, {93, "DELAY"},
};

SMK_SIZE static void observe(const uint8_t *m, size_t n)
{
    if (n == 3 && (m[0] & 0xF0) == 0xB0) {
        unsigned cc = m[1], v = m[2], part = (m[0] & 0x0F) + 1u;
        if (cc == 0 || cc == 32) return;
        if (cc == 64) {
            char s[20] = "SUSTAIN OFF";
            if (v >= 64) s[9] = 'N', s[10] = 0; else panic_sus0 |= (uint16_t)(1u << (part - 1u));
            if (map.sus_src) strcat(s, map.sus_src == CTL_SUS_XPS ? " XPS" : " SMK");
            action(s, -1);
            return;
        }
        if (cc == 65) { view.porta = v >= 64; action(v >= 64 ? "PORTAMENTO ON" : "PORTAMENTO OFF", -1); return; }
        if (cc == 123) { panic_seen = 1; if (arp.n) ctl_arp_enable(&arp, arp.on); action("PANICO", -1); return; }
        char t[20] = "CC ";
        put_num(t + 3, (int)cc);
        for (unsigned i = 0; i < sizeof cc_names / sizeof *cc_names; ++i)
            if (cc_names[i].cc == cc) put_str(t, sizeof t, cc_names[i].name, sizeof t);
        size_t l = strlen(t);
        if (l + 4 < sizeof t) { t[l] = ' '; t[l + 1] = 'P'; put_num(t + l + 2, (int)part); }
        action(t, (int)v);
    } else if (n == 14 && m[0] == 0xF0 && m[1] == 0x41 && m[6] == 0x12 && m[7] == 0 && m[8] == 0 && m[10] == 2) {
        if (m[9] == 2) action("DELAY GERAL", m[11]);
        else if (m[9] == 3) action("REVERB GERAL", m[11]);
    } else if (n == 1 && (m[0] == 0xFA || m[0] == 0xFC)) {
        action(m[0] == 0xFA ? "XPS PLAY" : "XPS STOP", -1);
    }
}

/* Código do tone no XPS a partir de MSB/LSB/PC (ex.: 71/73/15 -> C0784). */
SMK_SIZE static void tone_code(uint8_t msb, uint8_t lsb, uint8_t pc, char *out)
{
    char g = 0; unsigned base = 0;
    if (msb == 71) {
        if (lsb == 64) { g = 'A'; base = 64; }                 /* só no XPS-60 */
        else if (lsb >= 65 && lsb <= 66) { g = 'B'; base = 65; }
        else if (lsb >= 67 && lsb <= 76) { g = 'C'; base = 67; }
        else if (lsb >= 77 && lsb <= 78) { g = 'D'; base = 77; }
    }
    if (!g) { put_str(out, 8, "-", 1); return; }
    unsigned num = (lsb - base) * 128u + pc + 1u;
    out[0] = g;
    for (int i = 4; i >= 1; --i) { out[i] = (char)('0' + num % 10); num /= 10; }
    out[5] = 0;
}

/* Tone atual na tela a partir de um slot PROGRAM (o nome fica no campo tmpl). */
SMK_SIZE static void view_tone(const uint8_t *s, unsigned pad)
{
    view.tone_pad = (uint8_t)(pad + 1);
    view.tone_bank = (uint8_t)(ctl_map_bank(&map, CTL_BANK_PAD) + 1);
    view.tone_msb = s[SMK_S_BANK_MSB]; view.tone_lsb = s[SMK_S_BANK_LSB]; view.tone_pc = s[SMK_S_PARAM];
    unsigned len = s[SMK_S_TMPL_LEN] < 16 ? s[SMK_S_TMPL_LEN] : 16;
    put_str(view.tone, sizeof view.tone, (const char *)s + SMK_S_TMPL, len);
    tone_code(s[SMK_S_BANK_MSB], s[SMK_S_BANK_LSB], s[SMK_S_PARAM], view.tone_id);
    if (!view.tone[0]) {
        /* sem nome (gravado pelo learn): código do XPS, ou "PAD n" se o banco não for A/B/C/D */
        if (view.tone_id[0] != '-') put_str(view.tone, sizeof view.tone, view.tone_id, 8);
        else { put_str(view.tone, sizeof view.tone, "PAD ", 4); put_num(view.tone + 4, (int)pad + 1); }
    }
    view.tone_part = (uint8_t)((s[SMK_S_CH] == SMK_CH_KEY ? ctl_map_key_ch(&map) : s[SMK_S_CH] & 0x0Fu) + 1);
    touch();
}

SMK_SIZE static void out_midi(const uint8_t *m, size_t n, void *user)
{
    (void)user;
    observe(m, n);
    if (n == 3 && (m[0] & 0xF0) == 0xB0 && m[1] == 64) { sus_tx_val = m[2]; sus_tx_ms = fm1_millis(); }
    /* Fila cheia (-2): a mensagem se perde. Notas e CCs seguintes corrigem o estado. */
    (void)fm1_midi_send_port(FM1_MIDI_USB, m, n);
    /* Bluetooth: a mesma saída. Se a fila encher, uma nota pode ficar presa lá: o ctl_poll manda All Notes Off. */
    if (bt_on && (fm1_midi_ready_ports() & (1u << FM1_MIDI_BLE)) && fm1_midi_send_port(FM1_MIDI_BLE, m, n) == -2) bt_lost = 1;
}

/* Arpejador: no dual, cada nota sai também na outra parte. */
SMK_SIZE static void arp_out(const uint8_t *m, size_t n, void *user)
{
    out_midi(m, n, user);
    int d = ctl_map_dual_ch(&map);
    if (d < 0 || n != 3 || (m[0] & 0xE0) != 0x80 || (m[0] & 0x0F) != ctl_map_key_ch(&map)) return;
    uint8_t c[3] = { (uint8_t)((m[0] & 0xF0) | d), m[1], m[2] };
    out_midi(c, 3, user);
}

SMK_SIZE static void reply(const uint8_t *f, int n)
{
    if (n <= 0 || (size_t)n > sizeof tx.bytes) return;
    if (fm1_midi_send_port(rx_port, f, (size_t)n) == -2) {          /* responde por onde o pedido veio */
        tx.port = rx_port;
        memcpy(tx.bytes, f, (size_t)n);
        tx.length = (unsigned)n;
        tx.since = fm1_millis();
    }
}

SMK_SIZE static void ack(uint8_t cmd, uint8_t err)
{
    uint8_t f[8];
    reply(f, smk_frame_ack(cmd, err, f, sizeof f));
}

SMK_SIZE static void event(unsigned index, unsigned value)
{
    if (!learn) return;
    uint8_t pl[2] = { (uint8_t)(index & 0x7F), (uint8_t)(value & 0x7F) }, f[8];
    int n = smk_frame(SMK_CMD_EVENT, pl, 2, f, sizeof f);
    if (n > 0) (void)fm1_midi_send_port(learn_port, f, (size_t)n);
}

/* ---------- flash ---------- */
static uint32_t slot_offset(unsigned slot) { return (CTL_FIRST_SECTOR + slot) * FM1_FLASH_SECTOR_BYTES; }

SMK_SIZE static int flash_load(unsigned slot, uint8_t *dst)
{
    if (slot >= SMK_PRESET_SLOTS) return SMK_ERR_BAD_SLOT;
    if (fm1_flash_read(slot_offset(slot), dst, SMK_PRESET_SIZE)) return SMK_ERR_FLASH;
    return smk_preset_check(dst, SMK_PRESET_SIZE);
}

/* Grava o registro das configurações. O lugar precisa estar apagado. */
SMK_SIZE static int glob_write(void)
{
    struct globrec back;
    return fm1_flash_write(slot_offset(0) + GLOB_OFFSET, &glob, sizeof glob) ||
           fm1_flash_read(slot_offset(0) + GLOB_OFFSET, &back, sizeof back) || memcmp(&back, &glob, sizeof back) ? SMK_ERR_FLASH : SMK_ERR_OK;
}

/* Calibração e ajustes do aparelho, no fim do setor do slot 0 (já apagado). Só grava o que existe. */
SMK_SIZE static int device_write(void)
{
    if (glob.magic == GLOB_MAGIC && glob_write()) return SMK_ERR_FLASH;
    if (wcal.magic == WCAL_MAGIC) {
        struct wcal back;
        if (fm1_flash_write(slot_offset(0) + WCAL_OFFSET, &wcal, sizeof wcal) ||
            fm1_flash_read(slot_offset(0) + WCAL_OFFSET, &back, sizeof back) || memcmp(&back, &wcal, sizeof back)) return SMK_ERR_FLASH;
    }
    if (devcfg.magic == DEVCFG_MAGIC) {
        struct devcfg back;
        if (fm1_flash_write(slot_offset(0) + DEVCFG_OFFSET, &devcfg, sizeof devcfg) ||
            fm1_flash_read(slot_offset(0) + DEVCFG_OFFSET, &back, sizeof back) || memcmp(&back, &devcfg, sizeof back)) return SMK_ERR_FLASH;
    }
    return SMK_ERR_OK;
}

SMK_SIZE static int flash_store(unsigned slot, const uint8_t *src)
{
    static uint8_t verify[96];
    if (fm1_flash_erase(slot_offset(slot))) return SMK_ERR_FLASH;
    if (fm1_flash_write(slot_offset(slot), src, SMK_PRESET_SIZE)) return SMK_ERR_FLASH;
    if (slot == 0 && device_write()) return SMK_ERR_FLASH;       /* o apagar levou os ajustes do aparelho junto */
    for (size_t off = 0; off < SMK_PRESET_SIZE; off += sizeof verify) {
        size_t n = SMK_PRESET_SIZE - off < sizeof verify ? SMK_PRESET_SIZE - off : sizeof verify;
        if (fm1_flash_read(slot_offset(slot) + (uint32_t)off, verify, n) || memcmp(verify, src + off, n))
            return SMK_ERR_FLASH;
    }
    return SMK_ERR_OK;
}

static uint16_t wcal_crc(const struct wcal *c) { return smk_crc16((const uint8_t *)c, offsetof(struct wcal, crc), 0xFFFF); }

static uint16_t devcfg_crc(const struct devcfg *c) { return smk_crc16((const uint8_t *)c, offsetof(struct devcfg, crc), 0xFFFF); }
_Static_assert(SMK_PRESET_SIZE <= GLOB_OFFSET && sizeof(struct devcfg) == 8, "ajustes do aparelho cabem depois do preset");

static uint16_t glob_crc(void) { return smk_crc16((const uint8_t *)&glob, offsetof(struct globrec, crc), 0xFFFF); }

/* Copia as configurações de active para o registro (só na RAM). */
SMK_SIZE static void glob_sync(void)
{
    glob.magic = GLOB_MAGIC;
    glob.reserved = 0;
    smk_globals_get(active, glob.data);
    glob.crc = glob_crc();
}

/* Primeira vez: grava o registro sem apagar nada, se o espaço dele estiver livre num setor nosso ou vazio.
 * Senão, fica para a próxima vez que o menu GLOBAL salvar. */
SMK_SIZE static void glob_first(void)
{
    uint8_t b[sizeof(struct globrec)], m[4];
    if (fm1_flash_read(slot_offset(0), m, sizeof m) || (memcmp(m, "SMKC", 4) && (m[0] & m[1] & m[2] & m[3]) != 0xFF)) return;
    if (fm1_flash_read(slot_offset(0) + GLOB_OFFSET, b, sizeof b)) return;
    for (unsigned i = 0; i < sizeof b; ++i) if (b[i] != 0xFF) return;
    (void)glob_write();
}

SMK_SIZE static void device_load(void)
{
    if (fm1_flash_read(slot_offset(0) + GLOB_OFFSET, &glob, sizeof glob) || glob.magic != GLOB_MAGIC || glob.crc != glob_crc()) glob.magic = 0;
    struct wcal c;
    if (!fm1_flash_read(slot_offset(0) + WCAL_OFFSET, &c, sizeof c) && c.magic == WCAL_MAGIC && c.crc == wcal_crc(&c) &&
        c.lo < c.mid && c.mid < c.hi && c.rest != c.end)
        wcal = c;
    struct devcfg d;
    if (!fm1_flash_read(slot_offset(0) + DEVCFG_OFFSET, &d, sizeof d) && d.magic == DEVCFG_MAGIC && d.crc == devcfg_crc(&d))
        devcfg = d;
}

/* Grava a calibração e os ajustes do aparelho: o setor é apagado inteiro, então o preset do slot 0 é regravado junto. */
SMK_SIZE static int device_store(void)
{
    uint8_t *p = scratch;
    if (fm1_flash_read(slot_offset(0), p, SMK_PRESET_SIZE)) return SMK_ERR_FLASH;
    int has_preset = smk_preset_check(p, SMK_PRESET_SIZE) == SMK_ERR_OK;
    if (has_preset) return flash_store(0, p);                /* confere o preset e grava os ajustes junto */
    return fm1_flash_erase(slot_offset(0)) ? SMK_ERR_FLASH : device_write();
}

static unsigned scale(unsigned num, unsigned den, unsigned top)
{
    return den ? (num >= den ? top : (num * top + den / 2u) / den) : 0;
}

/* Leitura crua -> 0..127. Pitch: centro = 64 com zona morta; mod: repouso = 0 (funciona invertida). */
SMK_SIZE static unsigned wheel_value(unsigned w, unsigned raw)
{
    int cal = wcal.magic == WCAL_MAGIC;
    if (!(wseen & (1u << w))) {                                /* 1ª leitura = repouso */
        wseen |= (uint8_t)(1u << w);
        if (!cal) {
            if (!w) { wcal.mid = (uint16_t)raw; wcal.lo = (uint16_t)(raw > WHEEL_LEARN ? raw - WHEEL_LEARN : 0); wcal.hi = (uint16_t)(raw + WHEEL_LEARN); }
            else { wcal.rest = (uint16_t)raw; wcal.end = (uint16_t)(raw + WHEEL_LEARN); }
        }
    }
    if (!w) {
        if (!cal) { if (raw < wcal.lo) wcal.lo = (uint16_t)raw; if (raw > wcal.hi) wcal.hi = (uint16_t)raw; }
        unsigned dz = (wcal.hi - wcal.lo) / 40u + 3u;
        if (raw + dz >= wcal.mid && raw <= wcal.mid + dz) return 64;
        if (raw < wcal.mid) return 64u - scale(wcal.mid - dz - raw, wcal.mid - dz - wcal.lo, 64);
        return 64u + scale(raw - wcal.mid - dz, wcal.hi - wcal.mid - dz, 63);
    }
    if (!cal) {                                               /* aprende o sentido e o fim do curso */
        int up = wcal.end > wcal.rest;
        if (up && raw > wcal.end) wcal.end = (uint16_t)raw;
        else if (!up && raw < wcal.end) wcal.end = (uint16_t)raw;
        else if (up && raw + 2u * WHEEL_LEARN / 3u < wcal.rest) wcal.end = (uint16_t)raw;   /* era invertida */
    }
    unsigned dz = 4;
    unsigned d = wcal.end > wcal.rest ? (raw > wcal.rest ? raw - wcal.rest : 0) : (raw < wcal.rest ? wcal.rest - raw : 0);
    unsigned span = wcal.end > wcal.rest ? wcal.end - wcal.rest : wcal.rest - wcal.end;
    return d <= dz ? 0 : scale(d - dz, span - dz, 127);
}

/* Calibração pelo menu GLOBAL: knob avança as etapas. */
SMK_SIZE static void cal_step(void)
{
    if (cal_state == 0) { cal_state = 1; }
    else if (cal_state == 1) {                                /* rodas soltas: repouso */
        for (unsigned w = 0; w < 2; ++w) wmin[w] = wmax[w] = wrest[w] = wraw[w];
        cal_state = 2;
    } else {
        /* pitch: centro = repouso da etapa 1; mod: fim = o extremo mais longe do repouso (vale invertida) */
        unsigned rest = wrest[1], end = (unsigned)(wmax[1] - rest) > (unsigned)(rest - wmin[1]) ? wmax[1] : wmin[1];
        struct wcal c = { WCAL_MAGIC, wmin[0], wrest[0], wmax[0], (uint16_t)rest, (uint16_t)end, 0 };
        cal_state = 0;
        if ((unsigned)(c.mid - c.lo) < 30u || (unsigned)(c.hi - c.mid) < 30u || (end > rest ? end - rest : rest - end) < 30u) { action("CALIBRACAO FALHOU", -1); touch(); return; }
        c.crc = wcal_crc(&c);
        wcal = c;
        cal_save = 1;
    }
    touch();
}

/* Configuração do arp no cabeçalho do preset (0 = padrão: UP, 1/16, 1 oitava, gate 75%). */
SMK_SIZE static void arp_load(void)
{
    uint8_t m = active[SMK_P_ARP_MODE], d = active[SMK_P_ARP_DIV], o = active[SMK_P_ARP_OCT], g = active[SMK_P_ARP_GATE];
    arp.mode = m < CTL_ARP_MODES ? m : CTL_ARP_UP;
    arp.div = (uint8_t)(d < CTL_ARP_DIVS ? (d + 3) % CTL_ARP_DIVS : 3);
    arp.octaves = (uint8_t)(o < 4 ? o + 1 : 1);
    arp.gate = (uint8_t)(g >= 10 && g <= 100 ? g : 75);
}

/* Presets até a 0.9.2 fixavam o canal 7 nos pads, knobs e botões: passam a seguir as teclas (uma vez; a flag marca).
 * O banco 2 dos knobs é por parte e fica como está. Só na RAM: vai para a flash quando o preset for salvo. */
SMK_SIZE static void follow_keys(void)
{
    if (active[SMK_P_FLAGS] & SMK_PFLAG_CH_FOLLOW) return;
    unsigned key = active[SMK_P_KEY_CH] & 0x0F;
    for (unsigned i = 0; i < SMK_N_SLOTS; ++i) {
        uint8_t *ch = active + SMK_SLOTS_OFFSET + i * SMK_SLOT_SIZE + SMK_S_CH;
        int pad = i >= SMK_IDX_PAD && i < SMK_IDX_PAD + SMK_COUNT_PAD;
        int knob = i >= SMK_IDX_KNOB && i < SMK_IDX_KNOB + CTL_KNOBS;
        int button = i >= SMK_IDX_BUTTON && i < SMK_IDX_BUTTON + SMK_COUNT_BUTTON;
        if ((pad || knob || button) && (*ch == key || *ch == SMK_CH_LEGACY)) *ch = SMK_CH_KEY;
    }
    active[SMK_P_FLAGS] |= SMK_PFLAG_CH_FOLLOW;
    smk_preset_seal(active);
}

/* O dual mudou (preset aberto, menu): esquece o tone da parte antiga e pergunta o da nova. */
SMK_SIZE static void dual_changed(void)
{
    int d = ctl_map_dual_ch(&map);
    view.dual_part = (uint8_t)(d >= 0 ? d + 1 : 0);
    view.dual_tone[0] = view.dual_id[0] = 0;
    dual_q_part = 0xFF;
    dual_want = d >= 0;
    touch();
}

SMK_SIZE static void activate(const uint8_t *preset, unsigned slot)
{
    view.tone_pad = 0; view.tone_part = 0;
    ctl_map_panic(&map);                 /* antes da cópia: solta notas e sustain nos canais do preset antigo */
    if (preset != active) memcpy(active, preset, SMK_PRESET_SIZE);
    follow_keys();                       /* antes: a migração olha o canal que era deste preset */
    if (glob.magic == GLOB_MAGIC) smk_globals_put(active, glob.data);
    else glob_sync();
    smk_preset_seal(active);
    current = (uint8_t)slot;
    ctl_map_load(&map, active);
    arp_load();
    put_str(view.preset, sizeof view.preset, (const char *)active + SMK_P_NAME, SMK_NAME_MAX);
    view.slot = (uint8_t)slot;
    view.porta = 0;
    dual_changed();
}

/* Nenhum preset na flash: o padrão embutido vira o preset 1. Se o slot 0 não puder ser lido ou tiver um preset nosso
 * que esta versão não abre, não apaga: fica só na RAM (0x7F) até o usuário salvar. */
SMK_SIZE static unsigned install_default(void)
{
    uint8_t m[4];
    if (fm1_flash_read(slot_offset(0), m, sizeof m) || !memcmp(m, "SMKC", 4)) return 0x7F;
    return flash_store(0, active) == SMK_ERR_OK ? 0 : 0x7F;
}

/* Boot: primeiro preset marcado BOOT; senão o primeiro válido; senão instala o padrão embutido. */
SMK_SIZE static void boot_preset(void)
{
    uint8_t *tmp = scratch;
    int first_valid = -1;
    for (unsigned s = 0; s < SMK_PRESET_SLOTS; ++s) {
        if (flash_load(s, tmp) != SMK_ERR_OK) continue;
        if (tmp[SMK_P_FLAGS] & SMK_PFLAG_BOOT) { activate(tmp, s); return; }
        if (first_valid < 0) first_valid = (int)s;
    }
    if (first_valid >= 0 && flash_load((unsigned)first_valid, tmp) == SMK_ERR_OK) activate(tmp, (unsigned)first_valid);
    else activate(active, install_default());
}

SMK_SIZE static void boot_load(void)
{
    device_load();
    int first = glob.magic != GLOB_MAGIC;
    boot_preset();
    if (first) glob_first();
}

/* Grava as configurações; com o padrão só na RAM, ele vira o preset 1. */
SMK_SIZE static int glob_store(void)
{
    if (current < SMK_PRESET_SLOTS) return device_store();
    smk_preset_seal(active);
    int err = flash_store(0, active);
    if (!err) current = view.slot = 0;
    return err;
}

/* Configurações vindas do site. */
SMK_SIZE static void glob_apply(const uint8_t *g)
{
    ctl_map_pedal_release(&map);
    ctl_map_sus_xps(&map, 0);                                 /* a flag pode estar saindo */
    if (g[0] != active[SMK_P_KEY_CH]) ctl_map_release_toggles(&map);
    if (cal_state == CTL_CAL_PEDAL) cal_state = 0;
    smk_globals_put(active, g);
    glob_sync();
    arp_load();
    ctl_map_pedal_apply(&map);
    touch();
}

/* ---------- protocolo ---------- */
SMK_SIZE static void staging_drop(void)
{
    free(staging);
    staging = NULL;
    staging_slot = 0xFF;
    staging_mask = 0;
}

SMK_SIZE static int staging_complete(unsigned slot)
{
    uint64_t all = SMK_N_CHUNKS >= 64 ? ~0ULL : ((1ULL << SMK_N_CHUNKS) - 1);
    if (!staging || staging_slot != slot || staging_mask != all) return SMK_ERR_INCOMPLETE;
    return smk_preset_check(staging, SMK_PRESET_SIZE);
}

SMK_SIZE static void handle(uint8_t cmd, const uint8_t *pl, size_t n)
{
    switch (cmd) {
    case SMK_CMD_IDENTIFY: {
#ifdef SMK37_MODEL_ELITE
        const uint8_t model = SMK_MODEL_ELITE;
#else
        const uint8_t model = SMK_MODEL_PRO;
#endif
        uint8_t d[7] = { CTL_FW_MAJOR, CTL_FW_MINOR, CTL_FW_PATCH, SMK_SCHEMA_VERSION,
                         SMK_PRESET_SLOTS, current & 0x7F, model }, f[16];
        reply(f, smk_frame(SMK_CMD_IDENTIFY, d, sizeof d, f, sizeof f));
        return;
    }
    case SMK_CMD_READ: {
        /* slot 0x7F = preset ativo na RAM */
        uint8_t *buf = scratch;
        uint8_t f[SMK_MAX_TX];
        if (n < 2 || pl[1] >= SMK_N_CHUNKS) { ack(cmd, SMK_ERR_BAD_LEN); return; }
        const uint8_t *src = active;
        if (pl[0] == 0x7F && !pl[1]) smk_preset_seal(active);      /* o menu GLOBAL muda active sem refazer o CRC */
        if (pl[0] != 0x7F) {
            if (pl[0] >= SMK_PRESET_SLOTS) { ack(cmd, SMK_ERR_BAD_SLOT); return; }
            uint32_t off = (uint32_t)pl[1] * SMK_CHUNK_SIZE;
            size_t len = SMK_PRESET_SIZE - off < SMK_CHUNK_SIZE ? SMK_PRESET_SIZE - off : SMK_CHUNK_SIZE;
            if (fm1_flash_read(slot_offset(pl[0]) + off, buf + off, len)) { ack(cmd, SMK_ERR_FLASH); return; }
            src = buf;
        }
        reply(f, smk_frame_chunk(SMK_CMD_READ, pl[0], pl[1], src, f, sizeof f));
        return;
    }
    case SMK_CMD_WRITE: {
        if (n < 3) { ack(cmd, SMK_ERR_BAD_LEN); return; }
        if (pl[0] >= SMK_PRESET_SLOTS) { ack(cmd, SMK_ERR_BAD_SLOT); return; }
        if (!staging || staging_slot != pl[0]) {
            staging_drop();
            staging = malloc(SMK_PRESET_SIZE);
            if (!staging) { ack(cmd, SMK_ERR_BUSY); return; }
            staging_slot = pl[0];
        }
        uint8_t chunk = 0;
        int err = smk_chunk_apply(pl, n, staging, 0, &chunk);
        if (!err) staging_mask |= 1ULL << chunk;
        ack(cmd, (uint8_t)err);
        return;
    }
    case SMK_CMD_STORE:
    case SMK_CMD_LIVE: {
        if (n < 1) { ack(cmd, SMK_ERR_BAD_LEN); return; }
        int err = staging_complete(pl[0]);
        if (!err && cmd == SMK_CMD_STORE) err = flash_store(pl[0], staging);
        if (!err && (cmd == SMK_CMD_LIVE || pl[0] == current)) activate(staging, pl[0]);
        if (cmd == SMK_CMD_STORE || err) staging_drop();
        ack(cmd, (uint8_t)err);
        return;
    }
    case SMK_CMD_SELECT: {
        if (n < 1) { ack(cmd, SMK_ERR_BAD_LEN); return; }
        int err = flash_load(pl[0], scratch);
        if (!err) activate(scratch, pl[0]);
        ack(cmd, (uint8_t)err);
        return;
    }
    case SMK_CMD_GLOBALS: {
        uint8_t g[SMK_GLOBALS_SIZE], f[SMK_MAX_TX];
        if (!n) {
            smk_globals_get(active, g);
            reply(f, smk_frame_globals(0, g, f, sizeof f));
            return;
        }
        int err = smk_globals_parse(pl, n, g);
        if (!err) {
            glob_apply(g);
            global_dirty = 1;
            if (pl[0] && !(err = glob_store())) global_dirty = 0;
        }
        ack(cmd, (uint8_t)err);
        return;
    }
    case SMK_CMD_LEARN:
        learn = n && pl[0];
        learn_port = rx_port;
        ack(cmd, SMK_ERR_OK);
        return;
    default:
        ack(cmd, SMK_ERR_BAD_CMD);
    }
}

/* ---------- modo ---------- */
/* Configuração padrão (contract/xps_v3.py), gravada no preset 1 quando a flash não tem nenhum. */
SMK_SIZE static void default_preset(uint8_t *p)
{
    memset(p, 0, SMK_PRESET_SIZE);
    for (unsigned i = 0; i < SMK_N_SLOTS; ++i) {
        uint8_t *s = p + SMK_SLOTS_OFFSET + i * SMK_SLOT_SIZE;
        s[SMK_S_CH] = SMK_CH_KEY; s[SMK_S_MAX] = 127;
        s[SMK_S_BANK_MSB] = s[SMK_S_BANK_LSB] = SMK_NO_BANK;
    }
    for (size_t i = 0; i + 1 < sizeof smk_default_packed; ) {
        unsigned n = smk_default_packed[i + 1];
        p += smk_default_packed[i];
        memcpy(p, smk_default_packed + i + 2, n);
        p += n; i += 2u + n;
    }
}

SMK_SIZE static void preset_action(void)
{
    char t[20] = "PRESET ";
    put_num(t + 7, (int)current + 1);
    action(t, -1);
}

SMK_SIZE static void toggle_bank(unsigned which)
{
    unsigned b = !ctl_map_bank(&map, which);
    ctl_map_set_bank(&map, which, b);
    static const char names[3][8] = { "KNOBS", "FADERS", "PADS" };
    char t[20];
    put_str(t, sizeof t, names[which], 8);
    size_t l = strlen(t);
    put_str(t + l, sizeof t - l, b ? " BANCO 2" : " BANCO 1", 9);
    action(t, -1);
}

/* < / >: próximo slot válido na flash, dando a volta */
SMK_SIZE static void step_preset(int dir)
{
    int s = current < SMK_PRESET_SLOTS ? current : (dir > 0 ? -1 : 0);
    for (unsigned tries = 0; tries < SMK_PRESET_SLOTS; ++tries) {
        s = (s + dir + SMK_PRESET_SLOTS) % SMK_PRESET_SLOTS;
        if (flash_load((unsigned)s, scratch) == SMK_ERR_OK) { activate(scratch, (unsigned)s); preset_action(); return; }
    }
}

SMK_SIZE static void pad_flash(unsigned id, uint32_t color)
{
    flash_pad = (uint8_t)id;
    flash_color = color;
    flash_until = fm1_millis() + FLASH_MS;
}

/* Grava o tone no pad (banco atual), salva o preset e confirma piscando em branco. */
SMK_SIZE static void learn_assign(unsigned id, uint8_t msb, uint8_t lsb, uint8_t pc)
{
    unsigned idx = SMK_IDX_PAD + ctl_map_bank(&map, CTL_BANK_PAD) * CTL_PADS + id;
    uint8_t *s = active + SMK_SLOTS_OFFSET + idx * SMK_SLOT_SIZE;
    int had_color = s[SMK_S_R] | s[SMK_S_G] | s[SMK_S_B];
    if (s[SMK_S_KIND] != SMK_KIND_PROGRAM) {
        memset(s, 0, SMK_SLOT_SIZE);
        s[SMK_S_MAX] = 127;
    }
    s[SMK_S_KIND] = SMK_KIND_PROGRAM;
    s[SMK_S_MODE] = SMK_MODE_TRIGGER;
    s[SMK_S_CH] = SMK_CH_KEY;
    s[SMK_S_PARAM] = pc & 0x7F;
    s[SMK_S_BANK_MSB] = msb;
    s[SMK_S_BANK_LSB] = lsb;
    s[SMK_S_TMPL_LEN] = 0;                       /* nome desconhecido: a tela mostra o código (ex.: C0784) */
    if (!had_color) { s[SMK_S_G] = 120; s[SMK_S_B] = 255; }
    smk_preset_seal(active);
    unsigned slot = current < SMK_PRESET_SLOTS ? current : 0;
    view_tone(s, id);
    if (flash_store(slot, active) == SMK_ERR_OK) {
        current = (uint8_t)slot; view.slot = (uint8_t)slot;
        pad_flash(id, 0xFFFFFF);
        view.learn_ok_ms = fm1_millis(); view.learn_ok_pad = (uint8_t)(id + 1);
        char t[20] = "TONE SALVO PAD ";
        put_num(t + 15, (int)id + 1);
        action(t, -1);
    } else {
        pad_flash(id, 0xFF0000);
        action("ERRO AO SALVAR", -1);
    }
}

/* RQ1 do bloco "Scene Part" da parte (índice 0..15). */
SMK_SIZE static void part_request(unsigned part)
{
    uint8_t rq[17] = { 0xF0, 0x41, XPS_DEV, 0x01, 0x06, 0x09, 0x11,
                       0x01, 0x00, (uint8_t)(1 + part), 0x00, 0x00, 0x00, 0x00, PART_BLOCK, 0, 0xF7 };
    unsigned sum = 0;
    for (unsigned i = 7; i < 15; ++i) sum += rq[i];
    rq[15] = (uint8_t)((128 - sum % 128) % 128);
    (void)fm1_midi_send_port(FM1_MIDI_USB, rq, sizeof rq);      /* só interessa ao XPS */
}

/* SEQ REC armado + pad: pergunta ao XPS qual tone está na parte das teclas. */
SMK_SIZE static void learn_request(unsigned id)
{
    unsigned key = active[SMK_P_KEY_CH] & 0x0F;
    learn_part = (uint8_t)(key < 7 ? key : 6);          /* ch7 -> parte 7 (índice 6) */
    if (dual_q_part != 0xFF) dual_want = 1;             /* o learn tem a vez; o dual pergunta de novo depois */
    dual_q_part = 0xFF;
    learn_pad_pending = (uint8_t)id;
    learn_since = fm1_millis();
    part_request(learn_part);
}

/* Parte cuja resposta estamos esperando: a do learn ou a do dual. */
static unsigned asked_part(void) { return learn_pad_pending != 0xFF ? learn_part : dual_q_part; }

SMK_SIZE static int is_part_reply(const uint8_t *f, size_t n)
{
    unsigned part = asked_part();
    return part != 0xFF && n == 13 + PART_BLOCK && f[0] == 0xF0 && f[1] == 0x41 &&
           f[3] == 0x01 && f[4] == 0x06 && f[5] == 0x09 && f[6] == 0x12 &&
           f[7] == 0x01 && f[8] == 0x00 && f[9] == 1 + part && f[10] == 0x00;
}

/* Dual: nome do tone que o XPS respondeu. Usa o nome de um pad do preset com o mesmo tone; senão só o código. */
SMK_SIZE static void dual_tone_set(uint8_t msb, uint8_t lsb, uint8_t pc)
{
    tone_code(msb, lsb, pc, view.dual_id);
    view.dual_tone[0] = 0;
    for (unsigned i = 0; i < SMK_COUNT_PAD; ++i) {
        const uint8_t *s = active + SMK_SLOTS_OFFSET + (SMK_IDX_PAD + i) * SMK_SLOT_SIZE;
        if (s[SMK_S_KIND] != SMK_KIND_PROGRAM || s[SMK_S_PARAM] != pc || s[SMK_S_BANK_MSB] != msb || s[SMK_S_BANK_LSB] != lsb || !s[SMK_S_TMPL_LEN]) continue;
        put_str(view.dual_tone, sizeof view.dual_tone, (const char *)s + SMK_S_TMPL, s[SMK_S_TMPL_LEN] < 16 ? s[SMK_S_TMPL_LEN] : 16);
        break;
    }
    if (!view.dual_tone[0] && view.dual_id[0] != '-') put_str(view.dual_tone, sizeof view.dual_tone, view.dual_id, 8);
    touch();
}

SMK_SIZE static void dual_request(void)
{
    int d = ctl_map_dual_ch(&map);
    if (d < 0 || learn_pad_pending != 0xFF) return;
    dual_q_part = (uint8_t)d;
    dual_q_since = fm1_millis();
    part_request((unsigned)d);
}

SMK_SIZE static void learn_finish(const uint8_t *f)
{
    unsigned id = learn_pad_pending;
    learn_pad_pending = 0xFF;
    learn_armed = 0;
    if (f) {
        const uint8_t *d = f + 11;
        learn_assign(id, d[0x02], d[0x03], d[0x04]);
    } else if (cap_ok) {
        learn_assign(id, cap_msb, cap_lsb, cap_pc);   /* XPS não respondeu: último PC visto */
    } else {
        pad_flash(id, 0xFF0000);                              /* nada para gravar */
        action("XPS NAO RESPONDEU", -1);
    }
}

/* ---------- API ---------- */
/* ---------- menu GLOBAL: edita active (cabeçalho e slot PEDAL) e copia para o registro do aparelho ---------- */
_Static_assert(CTL_G_CURVE_FIXED == SMK_VEL_FIXED, "curva FIXA");
static const uint8_t g_off[CTL_GLOBAL_ITEMS] = { [CTL_G_DUAL] = SMK_P_DUAL, [CTL_G_DUALCH] = SMK_P_DUAL,
    [CTL_G_KEYCH] = SMK_P_KEY_CH, [CTL_G_CURVE] = SMK_P_VEL_CURVE, [CTL_G_VFIX] = SMK_P_VEL_FIXED, [CTL_G_OCT] = SMK_P_OCTAVE,
    [CTL_G_TRANSP] = SMK_P_TRANSPOSE, [CTL_G_ARP_MODE] = SMK_P_ARP_MODE, [CTL_G_ARP_DIV] = SMK_P_ARP_DIV,
    [CTL_G_ARP_OCT] = SMK_P_ARP_OCT, [CTL_G_ARP_GATE] = SMK_P_ARP_GATE };
static const int8_t g_min[CTL_GLOBAL_ITEMS] = { [CTL_G_CURVE] = SMK_VEL_LINEAR, [CTL_G_VFIX] = 1, [CTL_G_OCT] = -3, [CTL_G_TRANSP] = -12,
    [CTL_G_ARP_OCT] = 1, [CTL_G_ARP_GATE] = 10, [CTL_G_PED_CC] = 1 };
static const int8_t g_max[CTL_GLOBAL_ITEMS] = { [CTL_G_DUAL] = 1, [CTL_G_DUALCH] = 15, [CTL_G_KEYCH] = 15, [CTL_G_CURVE] = SMK_VEL_FIXED,
    [CTL_G_VFIX] = 127, [CTL_G_OCT] = 3, [CTL_G_TRANSP] = 12, [CTL_G_ARP_MODE] = CTL_ARP_MODES - 1, [CTL_G_ARP_DIV] = CTL_ARP_DIVS - 1,
    [CTL_G_ARP_OCT] = 4, [CTL_G_ARP_GATE] = 100, [CTL_G_PED_MODE] = CTL_PEDAL_EXP, [CTL_G_PED_CH] = CTL_PCH_10, [CTL_G_PED_CC] = 95,
    [CTL_G_PED_POL] = 1, [CTL_G_PED_CAL] = 1, [CTL_G_PED_XPS] = 1, [CTL_G_BT] = 1, [CTL_G_CAL] = 1 };
static const uint8_t ch_allowed[SMK_CH_ALLOWED_N] = SMK_CH_ALLOWED;

/* Próximo canal da lista (1-7 e 10) na direção de delta. Fora da lista: entra pela ponta mais próxima. skip = canal a pular (-1 = nenhum). */
SMK_SIZE static int ch_step(int ch, int delta, int skip)
{
    int i = -1;
    for (unsigned k = 0; k < SMK_CH_ALLOWED_N; ++k) if (ch_allowed[k] == ch) i = (int)k;
    if (i < 0) {                                      /* fora da lista: o primeiro permitido acima (ou abaixo) dele */
        i = delta > 0 ? (int)SMK_CH_ALLOWED_N : -1;
        for (unsigned k = 0; k < SMK_CH_ALLOWED_N; ++k)
            if (delta > 0 ? ch_allowed[k] > ch && (int)k < i : ch_allowed[k] < ch) i = (int)k;
        if (i < 0 || i >= (int)SMK_CH_ALLOWED_N) i = delta > 0 ? (int)SMK_CH_ALLOWED_N - 1 : 0;
        if (ch_allowed[i] != skip) return ch_allowed[i];
    }
    for (int step = delta > 0 ? 1 : -1, n = delta > 0 ? delta : -delta; n > 0; --n) {
        int j = i + step;
        if (j >= 0 && j < (int)SMK_CH_ALLOWED_N && ch_allowed[j] == skip) j += step;
        if (j < 0 || j >= (int)SMK_CH_ALLOWED_N) break;
        i = j;
    }
    return ch_allowed[i];
}

static uint8_t *pedal_cfg(void) { return active + SMK_SLOTS_OFFSET + SMK_IDX_PEDAL * SMK_SLOT_SIZE; }

/* Itens do pedal no menu: ficam no slot PEDAL, não no cabeçalho. */
SMK_SIZE static int pedal_get(unsigned i)
{
    const uint8_t *s = pedal_cfg();
    switch (i) {
    case CTL_G_PED_MODE: return (int)ctl_map_pedal_mode(&map);
    case CTL_G_PED_CC: return s[SMK_S_PARAM] & 0x7F;
    case CTL_G_PED_POL: return (int)ctl_map_pedal_inverted(&map);
    case CTL_G_PED_CAL: return s[SMK_S_MIN] < s[SMK_S_MAX] && (s[SMK_S_MIN] || s[SMK_S_MAX] < 127);
    case CTL_G_PED_XPS: return !!(s[SMK_S_FLAGS] & SMK_FLAG_SUS_XPS);
    }
    unsigned a = smk_slot_mask(s, 0), b = smk_slot_mask(s, 1), ch = 0;
    if (a != b) return CTL_PCH_KEYS;
    if (a == SMK_PEDAL_ALL) return CTL_PCH_ALL;
    if (a & (a - 1u)) return CTL_PCH_VARIOS;
    while (a >>= 1) ++ch;
    return ch < 7 ? (int)ch + CTL_PCH_1 : ch == 9 ? CTL_PCH_10 : (int)ch + CTL_PCH_RAW;
}

/* Valor mostrado no menu a partir do byte do preset (e o contrário em global_edit). */
static int global_get(unsigned i)
{
    if (i >= CTL_G_PED_MODE && i <= CTL_G_PED_XPS) return pedal_get(i);
    uint8_t b = active[g_off[i]];
    switch (i) {
    case CTL_G_DUAL: return !!(b & SMK_DUAL_ON);
    case CTL_G_DUALCH: return b & SMK_DUAL_SET ? b & 0x0F : SMK_DUAL_DEFAULT_CH;
    case CTL_G_KEYCH: return b & 0x0F;
    case CTL_G_VFIX: return b ? b & 0x7F : 100;
    case CTL_G_OCT: case CTL_G_TRANSP: return (int8_t)b;
    case CTL_G_CURVE: return b <= SMK_VEL_FIXED ? b : SMK_VEL_LINEAR;
    case CTL_G_ARP_MODE: return arp.mode;
    case CTL_G_ARP_DIV: return arp.div;
    case CTL_G_ARP_OCT: return arp.octaves;
    case CTL_G_BT: return devcfg.magic == DEVCFG_MAGIC && devcfg.bt_boot;
    case CTL_G_CAL: return wcal.magic == WCAL_MAGIC;            /* 1 = rodas calibradas */
    default: return arp.gate;
    }
}

static void glob_edited(void) { glob_sync(); global_dirty = 1; }

SMK_SIZE static void pedal_cal(void)
{
    uint32_t now = fm1_millis();
    if (pcal_used && now - pcal_since < PCAL_GUARD_MS) return;
    pcal_used = 1; pcal_since = now;
    if (!cal_state) {
        cal_state = CTL_CAL_PEDAL;
        pcal_lo = pcal_hi = map.pedal_raw;                    /* 0xFF = ainda não leu */
    } else {
        cal_state = 0;
        int ok = pcal_hi != 0xFF && pcal_hi - pcal_lo >= SMK_PEDAL_CAL_MIN;
        if (ok) {
            uint8_t *s = pedal_cfg();
            int inv = s[SMK_S_FLAGS] & SMK_FLAG_INVERT;       /* min/max valem depois da polaridade */
            ctl_map_pedal_release(&map);
            s[SMK_S_MIN] = (uint8_t)(inv ? 127 - pcal_hi : pcal_lo);
            s[SMK_S_MAX] = (uint8_t)(inv ? 127 - pcal_lo : pcal_hi);
            map.pedal_moved = 1;
            glob_edited();
        }
        ctl_map_pedal_apply(&map);                            /* recusada: volta com os limites de antes */
        action(ok ? "PEDAL CALIBRADO" : "CALIB RECUSADA", -1);
    }
    touch();
}

/* Solta o pedal com a config antiga, muda o slot e reenvia a posição com a nova. */
SMK_SIZE static void pedal_edit(int delta)
{
    uint8_t *s = pedal_cfg();
    unsigned mode = ctl_map_pedal_mode(&map);
    if (global_sel == CTL_G_PED_XPS) {                        /* liga/desliga à parte: não mexe no pedal do SMK */
        if ((delta > 0) == pedal_get(CTL_G_PED_XPS)) return;
        ctl_map_sus_xps(&map, 0);
        s[SMK_S_FLAGS] ^= SMK_FLAG_SUS_XPS;
        glob_edited();
        touch();
        return;
    }
    if (global_sel != CTL_G_PED_MODE && mode == CTL_PEDAL_OTHER) return;
    if (mode != CTL_PEDAL_EXP && (global_sel == CTL_G_PED_CC || global_sel == CTL_G_PED_CAL)) return;
    if (global_sel == CTL_G_PED_CAL) { pedal_cal(); return; }
    int old = pedal_get(global_sel), v = old + delta;
    if (old > g_max[global_sel]) v = delta > 0 ? g_min[global_sel] : g_max[global_sel];   /* fora da lista: entra por uma ponta */
    if (v < g_min[global_sel]) v = g_min[global_sel];
    if (v > g_max[global_sel]) v = g_max[global_sel];
    if (global_sel == CTL_G_PED_CC && (v == 32 || v == 64)) v += delta > 0 ? 1 : -1;
    if (v == old) return;
    ctl_map_pedal_release(&map);
    switch (global_sel) {
    case CTL_G_PED_MODE:
        if (mode == CTL_PEDAL_OTHER) {                        /* estava desligado ou com outra função: começa do padrão */
            uint8_t xps = s[SMK_S_FLAGS] & SMK_FLAG_SUS_XPS;
            memset(s, 0, SMK_SLOT_SIZE);
            s[SMK_S_FLAGS] = xps;
            s[SMK_S_KIND] = SMK_KIND_CC; s[SMK_S_CH] = SMK_CH_KEY; s[SMK_S_MAX] = 127;
            s[SMK_S_BANK_MSB] = s[SMK_S_BANK_LSB] = SMK_NO_BANK;
        }
        if (s[SMK_S_MIN] > s[SMK_S_MAX]) s[SMK_S_FLAGS] ^= SMK_FLAG_INVERT;      /* invertido do jeito antigo */
        if (s[SMK_S_MIN] >= s[SMK_S_MAX]) { s[SMK_S_MIN] = 0; s[SMK_S_MAX] = 127; }
        s[SMK_S_MODE] = v == CTL_PEDAL_EXP ? SMK_MODE_ABS : SMK_MODE_MOMENTARY;
        s[SMK_S_PARAM] = v == CTL_PEDAL_EXP ? SMK_PEDAL_EXP_CC : 64;
        break;
    case CTL_G_PED_CH:
        s[SMK_S_NSTEPS] = v == CTL_PCH_ALL ? SMK_MASK_NSTEPS : 0;
        s[SMK_S_STEPS] = v == CTL_PCH_ALL ? SMK_PEDAL_ALL & 0xFF : 0;
        s[SMK_S_STEPS + 1] = v == CTL_PCH_ALL ? SMK_PEDAL_ALL >> 8 : 0;
        s[SMK_S_CH] = (uint8_t)(v <= CTL_PCH_ALL ? SMK_CH_KEY : v == CTL_PCH_10 ? 9 : v - CTL_PCH_1);
        break;
    case CTL_G_PED_CC: s[SMK_S_PARAM] = (uint8_t)v; break;
    case CTL_G_PED_POL: {                                     /* espelha a calibração junto */
        uint8_t lo = s[SMK_S_MIN];
        s[SMK_S_FLAGS] ^= SMK_FLAG_INVERT;
        s[SMK_S_MIN] = (uint8_t)(127 - s[SMK_S_MAX]); s[SMK_S_MAX] = (uint8_t)(127 - lo);
        break;
    }
    }
    ctl_map_pedal_apply(&map);
    glob_edited();
    touch();
}

/* Knob no menu: muda o item escolhido. Vale na hora (o mapper e o arp leem o preset ativo). */
/* Muda as teclas (canal ou dual) sem deixar nota nem sustain preso no canal antigo. */
SMK_SIZE static void keys_edit(unsigned off, uint8_t raw)
{
    int moves = pedal_get(CTL_G_PED_CH) == CTL_PCH_KEYS;        /* o pedal muda de canal junto */
    ctl_arp_silence(&arp);
    ctl_map_keys_off(&map);
    if (moves) ctl_map_pedal_release(&map);
    if (off == SMK_P_KEY_CH) ctl_map_release_toggles(&map);
    active[off] = raw;
    ctl_map_keys_sync(&map);
    if (moves) ctl_map_pedal_apply(&map);
}

/* Itens da seção PRESET (dual): mudam o preset aberto, que é gravado ao fechar o menu. */
SMK_SIZE static void dual_edit(int delta)
{
    uint8_t b = active[SMK_P_DUAL], ch = (uint8_t)global_get(CTL_G_DUALCH);
    if (global_sel == CTL_G_DUAL) {
        if ((delta > 0) == !!(b & SMK_DUAL_ON)) return;
        b = (uint8_t)((b ^ SMK_DUAL_ON) & SMK_DUAL_ON);
    } else {
        int v = ch_step(ch, delta, (int)(active[SMK_P_KEY_CH] & 0x0F));   /* o canal das teclas não serve para o dual */
        if (v == ch) return;
        b &= SMK_DUAL_ON;
        ch = (uint8_t)v;
    }
    keys_edit(SMK_P_DUAL, (uint8_t)(b | SMK_DUAL_SET | ch));
    smk_preset_seal(active);
    preset_dirty = 1;
    dual_changed();
}

SMK_SIZE static void global_edit(int delta)
{
    if (global_sel >= CTL_G_DUAL) { dual_edit(delta); return; }
    if (global_sel >= CTL_G_PED_MODE && global_sel <= CTL_G_PED_XPS) { pedal_edit(delta); return; }
    if (global_sel == CTL_G_CAL || cal_state) { cal_step(); return; }   /* calibração: o knob avança as etapas */
    if (global_sel == CTL_G_ARP_GATE) delta *= 5;
    int v = global_sel == CTL_G_KEYCH ? ch_step(global_get(CTL_G_KEYCH), delta, -1) : global_get(global_sel) + delta;
    if (v < g_min[global_sel]) v = g_min[global_sel];
    if (v > g_max[global_sel]) v = g_max[global_sel];
    if (v == global_get(global_sel)) return;
    if (global_sel == CTL_G_BT) {                             /* só muda o que acontece ao ligar; o botão BT muda o agora */
        devcfg = (struct devcfg){ DEVCFG_MAGIC, (uint8_t)v, 0, 0 };
        devcfg.crc = devcfg_crc(&devcfg);
        cfg_dirty = 1;
        touch();
        return;
    }
    int raw = v;
    if (global_sel == CTL_G_ARP_DIV) raw = (v + 3) % CTL_ARP_DIVS;   /* byte 0 = 1/16 */
    else if (global_sel == CTL_G_ARP_OCT) raw = v - 1;
    if (global_sel == CTL_G_KEYCH) { keys_edit(SMK_P_KEY_CH, (uint8_t)raw); dual_changed(); }
    else active[g_off[global_sel]] = (uint8_t)raw;
    arp_load();
    glob_edited();
    touch();
}

/* GLOBAL: abre o menu; ao fechar, salva no aparelho, para todos os presets (na task de controle, via ctl_poll). */
SMK_SIZE static void global_toggle(void)
{
    if (cal_state) { cal_state = 0; ctl_map_pedal_apply(&map); action("CALIB CANCELADA", -1); touch(); return; }   /* fica no menu */
    global_open = !global_open;
    if (global_open) help_page = 0;
    if (!global_open && cfg_dirty) { cfg_dirty = 0; cfg_save = 1; }
    if (!global_open && preset_dirty) { preset_dirty = 0; preset_save = 1; }
    if (global_open) { global_sel = 0; action("CONFIGURACOES", -1); }
    else if (!global_dirty && !preset_save && cfg_save) action("SALVANDO", -1);
    else if (!global_dirty && !preset_save) action("CONFIG SEM MUDANCA", -1);
    else global_save = global_dirty;
    touch();
}

SMK_SIZE void ctl_init(void)
{
    default_preset(active);
    smk_preset_seal(active);
    glob.magic = 0;
    global_open = global_dirty = global_save = 0;
    ctl_map_init(&map, active, out_midi, 0);
    ctl_arp_init(&arp, arp_out, 0);
    ctl_clock_init(&clk);
    clk_r = clk_w;
    arp_load();
    memset(arp_key_note, 0xFF, sizeof arp_key_note);
    current = 0x7F;
    boot_pending = 1;
    rx.length = 0;
    tx.length = 0;
    staging_drop();
}

int ctl_active(void) { return enabled; }

/* Pulsos do arp: os do XPS quando ele manda clock, senão gerados no tempo do último BPM medido. */
SMK_SIZE static void arp_run(uint32_t now)
{
    uint32_t w = clk_w;
    if (w - clk_r > CLK_RING) clk_r = w - CLK_RING;
    while (clk_r != w) { ctl_clock_pulse(&clk, clk_at[clk_r % CLK_RING]); ++clk_r; }
    uint32_t tick_us = clk.tick_us, tick_ms = (tick_us + 500u) / 1000u;
    int ext = clk_seen && now - clk_last_ms < 500u;
    if (ext) {
        while (ctl_clock_due(&clk, now)) ctl_arp_tick(&arp, now, tick_ms);
        int_acc_us = 0;
    } else if (arp.on) {
        clk.done = clk.count;
        uint32_t dt = now - int_last_ms;
        int_acc_us += (dt > 1000u ? 1000u : dt) * 1000u;
        while (int_acc_us >= tick_us) { int_acc_us -= tick_us; ctl_arp_tick(&arp, now, tick_ms); }
    }
    int_last_ms = now;
    ctl_arp_service(&arp, now, tick_ms);
}

void ctl_arp_poll(void) { arp_run(fm1_millis()); }

unsigned ctl_bt_features(void) { return bt_on ? FM1_BT_MIDI : 0; }

/* Aplica liga/desliga, acompanha a conexão e solta notas presas do lado Bluetooth. */
SMK_SIZE static void bt_run(uint32_t now)
{
    if (bt_pending && fm1_bluetooth_configure(ctl_bt_features()) != -2) bt_pending = 0;
    if (bt_lost) {
        uint8_t off[3] = { (uint8_t)(0xB0 | ctl_map_key_ch(&map)), 123, 0 };
        int d = ctl_map_dual_ch(&map);
        if (!bt_on || fm1_midi_send_port(FM1_MIDI_BLE, off, 3) != -2) bt_lost = 0;
        if (!bt_lost && bt_on && d >= 0) { off[0] = (uint8_t)(0xB0 | d); (void)fm1_midi_send_port(FM1_MIDI_BLE, off, 3); }
    }
    if (now - bt_checked < 250u) return;
    bt_checked = now;
    uint8_t link = 0;
    if (bt_on) {
        struct fm1_ble_status ble = { 0 };
        fm1_ble_get_status(&ble);
        link = ble.state == FM1_BLE_READY ? CTL_BT_LINK | CTL_BT_MIDI : ble.state == FM1_BLE_CONNECTED ? CTL_BT_LINK : 0;
    }
    if (link == bt_link) return;
    bt_link = link;
    if (bt_on) action(link & CTL_BT_MIDI ? "BT MIDI PRONTO" : link ? "BT CONECTADO" : "BT DESCONECTADO", -1);
    touch();
}

SMK_SIZE static void bt_button(void)
{
    if (buttons & (1u << BTN_SHIFT)) {
        if (!bt_on) action("LIGUE O BT ANTES", -1);
        else action(fm1_ble_forget_bonds() ? "BT OCUPADO" : "PAREAMENTO APAGADO", -1);
        return;
    }
    bt_on = !bt_on;
    bt_pending = 1;
    action(bt_on ? "BLUETOOTH ON" : "BLUETOOTH OFF", -1);
}

SMK_SIZE void ctl_poll(void)
{
    uint32_t now = fm1_millis();
    if (boot_pending) {
        boot_pending = 0;
        boot_load();
        bt_on = devcfg.magic == DEVCFG_MAGIC && devcfg.bt_boot;
        bt_pending = 1;
    }
    bt_run(now);
    if (xsus_done != xsus_seq) { xsus_done = xsus_seq; ctl_map_sus_xps(&map, xsus_val); }
    arp_run(now);
    if (cal_save) {
        cal_save = 0;
        action(device_store() == SMK_ERR_OK ? "RODAS CALIBRADAS" : "ERRO AO SALVAR", -1);
    }
    if (cfg_save) {
        cfg_save = 0;
        if (!global_save) action(device_store() ? "ERRO AO SALVAR" : "CONFIG SALVA", -1);   /* senão vai junto, logo abaixo */
    }
    if (global_save || preset_save) {
        int err;
        smk_preset_seal(active);
        if (preset_save && current < SMK_PRESET_SLOTS) {          /* o slot 0 leva os ajustes do aparelho junto */
            err = flash_store(current, active);
            if (!err && global_save && current) err = device_store();
        } else err = glob_store();                                /* padrão só na RAM: vira o preset 1, com o dual */
        if (!err) global_dirty = 0;
        global_save = preset_save = 0;
        action(err ? "ERRO AO SALVAR" : "CONFIG SALVA", -1);
    }
    if (dual_q_part != 0xFF && learn_pad_pending == 0xFF && now - dual_q_since > LEARN_TIMEOUT_MS) dual_q_part = 0xFF;   /* XPS não respondeu */
    if (dual_want && dual_q_part == 0xFF && learn_pad_pending == 0xFF && !rx.length) { dual_want = 0; dual_request(); }
    if (learn_pad_pending != 0xFF && !rx.length && now - learn_since > LEARN_TIMEOUT_MS) learn_finish(0);
    if (tx.length) {
        int r = fm1_midi_send_port(tx.port, tx.bytes, tx.length);
        if (r != -2 || now - tx.since > 2000u) tx.length = 0;
        else return;
    }
    unsigned n = rx.length;
    if (!n) return;
    uint8_t cmd;
    const uint8_t *pl;
    size_t plen;
    if (rx_from_xps) {
        if (is_part_reply(rx.bytes, n)) {
            if (learn_pad_pending != 0xFF) learn_finish(rx.bytes);
            else { dual_q_part = 0xFF; dual_tone_set(rx.bytes[11 + 2], rx.bytes[11 + 3], rx.bytes[11 + 4]); }
        }
        rx_from_xps = 0;
    } else if (!smk_frame_parse(rx.bytes, n, &cmd, &pl, &plen)) {
        handle(cmd, pl, plen);
    }
    rx.length = 0;
}

/* Depois de um botão ou pad do preset: se ele mandou All Notes Off (pânico), solta também pedal, sustain travado e EXP. */
SMK_SIZE static void panic_check(void)
{
    if (!panic_seen) return;
    panic_seen = 0;
    ctl_map_sus_panic(&map, panic_sus0);
    action("PANICO", -1);
}

SMK_SIZE int ctl_control_event(unsigned kind, unsigned id, int value)
{
    panic_seen = 0; panic_sus0 = 0;
    if (kind == SMK37_BUTTON && id < BTN_COUNT) {
        uint32_t bit = 1u << id;
        if (value) buttons |= bit; else buttons &= ~bit;
    }
    if (!enabled) return 0;
    /* Qualquer outro controle com KNOB BANK segurado faz dele um SHIFT */
    if ((buttons & (1u << BTN_SHIFT)) && !(kind == SMK37_BUTTON && id == BTN_SHIFT)) shift_used = 1;

    int idx = -1;
    switch (kind) {
    case SMK37_KEY:
        if (id < CTL_KEYS && (arp.on || arp_key_note[id] != 0xFF)) {
            if (value > 0) {
                int nt = ctl_map_key_note(&map, id);
                if (nt >= 0) {
                    arp_key_note[id] = (uint8_t)nt;
                    ctl_arp_key(&arp, (uint8_t)nt, (uint8_t)ctl_map_velocity(&map, (unsigned)value), (uint8_t)ctl_map_key_ch(&map), 1);
                }
            } else {
                if (arp_key_note[id] != 0xFF) ctl_arp_key(&arp, arp_key_note[id], 0, 0, 0);
                arp_key_note[id] = 0xFF;
                ctl_map_key(&map, id, 0);          /* solta nota que estava presa de antes do arp */
            }
        } else ctl_map_key(&map, id, value > 0 ? (unsigned)value : 0);
        if (value > 0) event(SMK_EVENT_KEY, id);
        return 1;
    case SMK37_PAD:
        if (learn_armed && value > 0) { if (learn_pad_pending == 0xFF && id < CTL_PADS) learn_request(id); return 1; }
        if (id < CTL_PADS && value && (buttons & (1u << BTN_SHIFT))) {
            /* SHIFT + pad 1..8: troca de preset */
            if (id < SMK_PRESET_SLOTS && flash_load(id, scratch) == SMK_ERR_OK) { activate(scratch, id); preset_action(); }
            return 1;
        }
        idx = ctl_map_pad(&map, id, value > 0 ? (unsigned)value : 0);
        panic_check();
        if (idx >= 0 && value > 0) {
            const uint8_t *ps = active + SMK_SLOTS_OFFSET + (unsigned)idx * SMK_SLOT_SIZE;
            if (ps[SMK_S_KIND] == SMK_KIND_PROGRAM) view_tone(ps, id);
        }
        break;
    case SMK37_PRESSURE: idx = ctl_map_pressure(&map, id, value > 0 ? (unsigned)value : 0); break;
    case SMK37_ENCODER:
        if (global_open) { if (value) global_edit(value); return 1; }
        idx = ctl_map_encoder(&map, id, value);
        break;
    case SMK37_FADER:
        if (id < 4) idx = ctl_map_fader(&map, id, value > 0 ? (unsigned)value : 0);
        else if (id < 6) {
            unsigned w = id - 4, raw = value > 0 ? (unsigned)value : 0;
            wraw[w] = (uint16_t)raw;
            if (cal_state && cal_state != CTL_CAL_PEDAL) {     /* calibrando: só mede, não manda MIDI */
                if (raw < wmin[w]) wmin[w] = (uint16_t)raw;
                if (raw > wmax[w]) wmax[w] = (uint16_t)raw;
                touch();
                return 1;
            }
            idx = ctl_map_wheel(&map, w, wheel_value(w, raw));
        }
        break;
    case SMK37_PEDAL: {
        unsigned raw = value > 0 ? (unsigned)value : 0;
        if (cal_state == CTL_CAL_PEDAL) {                      /* calibrando: só mede */
            if (raw > 127) raw = 127;
            if (pcal_hi == 0xFF) pcal_lo = pcal_hi = (uint8_t)raw;
            if (raw < pcal_lo) pcal_lo = (uint8_t)raw;
            if (raw > pcal_hi) pcal_hi = (uint8_t)raw;
            map.pedal_raw = (uint8_t)raw;
            touch();
            return 1;
        }
        idx = ctl_map_pedal(&map, raw);
        if (idx >= 0 && ctl_map_pedal_mode(&map) == CTL_PEDAL_EXP) action("EXPR", map.value[idx]);
        break;
    }
    case SMK37_BUTTON:
        if (id < BTN_COUNT) event(SMK_EVENT_BUTTON_BASE + id, value ? 127 : 0);
        if (id == BTN_KNOB_BANK) {
            if (value) shift_used = 0;
            else if (!shift_used) toggle_bank(CTL_BANK_KNOB);   /* toque simples */
            return 1;
        }
        if (id == BTN_ARP && active[SMK_SLOTS_OFFSET + (SMK_IDX_BUTTON + ARP_BUTTON_SLOT) * SMK_SLOT_SIZE + SMK_S_KIND] == SMK_KIND_OFF) {
            if (!value) return 1;
            if (buttons & (1u << BTN_SHIFT)) {          /* SHIFT + ARP: hold */
                ctl_arp_set_hold(&arp, !arp.hold);
                action(arp.hold ? "ARP HOLD ON" : "ARP HOLD OFF", -1);
            } else {
                ctl_arp_enable(&arp, !arp.on);
                memset(arp_key_note, 0xFF, sizeof arp_key_note);
                action(arp.on ? "ARP ON" : "ARP OFF", -1);
            }
            return 1;
        }
        {   /* botões livres configuráveis pelo preset */
            static const uint8_t ids[SMK_COUNT_BUTTON] = SMK_BUTTON_IDS;
            for (unsigned n = 0; n < SMK_COUNT_BUTTON; ++n)
                if (ids[n] == id) {
                    int bi = ctl_map_button(&map, n, value != 0);
                    panic_check();
                    if (bi >= 0 && value) event((unsigned)bi, map.value[bi]);
                    return 1;
                }
        }
        if (!value) return 1;
        if (id == BTN_PATCH && !global_open) {                /* ajuda: abre na 1ª página, fecha */
            help_page = help_page ? 0 : 1;
            touch();
            return 1;
        }
        if (help_page && (id == BTN_PREV || id == BTN_NEXT)) {
            help_page = (uint8_t)((help_page - 1u + (id == BTN_NEXT ? 1u : CTL_HELP_PAGES - 1u)) % CTL_HELP_PAGES + 1u);
            touch();
            return 1;
        }
        if (global_open && cal_state && (id == BTN_PREV || id == BTN_NEXT)) return 1;
        if (global_open && (id == BTN_PREV || id == BTN_NEXT)) {
            global_sel = (uint8_t)((global_sel + (id == BTN_NEXT ? 1 : CTL_GLOBAL_ITEMS - 1)) % CTL_GLOBAL_ITEMS);
            touch();
            return 1;
        }
        switch (id) {
        case BTN_GLOBAL:     global_toggle(); break;
        case BTN_BT:         bt_button(); break;
        case BTN_FADER_BANK: toggle_bank(CTL_BANK_FADER); break;
        case BTN_SEQ:        toggle_bank(CTL_BANK_PAD); break;
        case BTN_PREV:       step_preset(-1); break;
        case BTN_NEXT:       step_preset(+1); break;
        case BTN_OCT_DOWN:
        case BTN_OCT_UP: {
            char t[20] = "OITAVA ";
            int o = ctl_map_octave(&map, id == BTN_OCT_UP ? +1 : -1);
            if (o > 0) t[7] = '+', put_num(t + 8, o); else put_num(t + 7, o);
            action(t, -1);
            break;
        }
        case BTN_SEQ_REC:
            learn_armed = !learn_armed;
            action(learn_armed ? "TOQUE UM PAD" : "LEARN CANCELADO", -1);
            break;
        case BTN_SEQ_PLAY: {
            uint8_t rt = playing ? 0xFC : 0xFA;                  /* Stop / Start */
            out_midi(&rt, 1, 0);
            playing = !playing;
            break;
        }
        }
        return 1;
    default:
        return 1;   /* COMBINATION e afins: consumidos no modo controlador */
    }
    if (idx >= 0 && !(kind == SMK37_PAD && value <= 0)) event((unsigned)idx, map.value[idx]);
    return 1;
}

SMK_SIZE int ctl_sysex(const uint8_t *m, size_t n)
{
    int xps = is_part_reply(m, n);
    if (!xps && (n < 6 || m[0] != 0xF0 || m[1] != SMK_SYSEX_ID0 || m[2] != SMK_SYSEX_ID1 || m[3] != SMK_SYSEX_ID2))
        return 0;
    if (rx.length || n > sizeof rx.bytes) return 1;   /* ocupado: o site reenvia no timeout */
    rx_from_xps = (uint8_t)xps;
    rx_port = (uint8_t)fm1_midi_input_source();
    memcpy(rx.bytes, m, n);
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
    rx.length = (unsigned)n;
    fm1_control_request();
    return 1;
}

/* Brilho máximo dos pads (de 255). A M-VAVE usa ~48; 255 sobrecarrega a corrente pela USB. */
enum { PAD_LEVEL = 100 };

static uint32_t dim(uint32_t c)
{
    uint32_t r = (c >> 16) & 255u, g = (c >> 8) & 255u, b = c & 255u;
    return ((r * PAD_LEVEL / 255u) << 16) | ((g * PAD_LEVEL / 255u) << 8) | (b * PAD_LEVEL / 255u);
}

SMK_SIZE uint32_t ctl_pad_color(unsigned pad)
{
    if (pad == flash_pad) {
        uint32_t now = fm1_millis();
        if ((int32_t)(flash_until - now) > 0) return ((now / 125u) & 1u) ? dim(flash_color) : 0;
        flash_pad = 0xFF;
    }
    uint32_t c = dim(ctl_map_pad_color(&map, pad));
    /* Pad do tone ativo (neste banco) no brilho normal; os outros tones a 1/3, para ver qual está selecionado. */
    int chosen = view.tone_pad == pad + 1 && view.tone_bank == ctl_map_bank(&map, CTL_BANK_PAD) + 1;
    const uint8_t *s = active + SMK_SLOTS_OFFSET + (SMK_IDX_PAD + ctl_map_bank(&map, CTL_BANK_PAD) * CTL_PADS + pad) * SMK_SLOT_SIZE;
    if (!chosen && s[SMK_S_KIND] == SMK_KIND_PROGRAM) c = (c >> 2 & 0x3F3F3F) + (c >> 4 & 0x0F0F0F);   /* ~0,31 */
    return c;
}
/* LED de botão-slot: TOGGLE/CYCLE mostra o estado; os outros acendem enquanto apertados. */
SMK_SIZE static uint32_t button_leds(void)
{
    static const uint8_t ids[SMK_COUNT_BUTTON] = SMK_BUTTON_IDS;
    uint32_t m = 0;
    for (unsigned n = 0; n < SMK_COUNT_BUTTON; ++n) {
        unsigned idx = SMK_IDX_BUTTON + n;
        const uint8_t *s = active + SMK_SLOTS_OFFSET + idx * SMK_SLOT_SIZE;
        if (ids[n] == SMK_BUTTON_NONE || s[SMK_S_KIND] == SMK_KIND_OFF) continue;
        unsigned mode = s[SMK_S_MODE];
        int lit = (mode == SMK_MODE_TOGGLE || mode == SMK_MODE_CYCLE) ? ctl_map_slot_on(&map, idx)
                                                                      : (int)((buttons >> ids[n]) & 1u);
        if (lit) m |= 1u << ids[n];
    }
    return m;
}

SMK_SIZE uint32_t ctl_led_mask(void)
{
    int o = map.oct_shift;
    return (ctl_map_bank(&map, CTL_BANK_KNOB) ? 1u << BTN_KNOB_BANK : 0) |
           (ctl_map_bank(&map, CTL_BANK_FADER) ? 1u << BTN_FADER_BANK : 0) |
           (ctl_map_bank(&map, CTL_BANK_PAD) ? 1u << BTN_SEQ : 0) |
           (o < 0 ? 1u << BTN_OCT_DOWN : 0) | (o > 0 ? 1u << BTN_OCT_UP : 0) |
           (playing ? 1u << BTN_SEQ_PLAY : 0) | (learn_armed ? 1u << BTN_SEQ_REC : 0) |
           (global_open ? 1u << BTN_GLOBAL : 0) | (arp.on ? 1u << BTN_ARP : 0) | button_leds() |
           (bt_on && (bt_link || (fm1_millis() / 400u & 1u)) ? 1u << BTN_BT : 0);   /* pisca esperando conexão */
}
int ctl_slot_reserved(unsigned s) { return s >= CTL_FIRST_SECTOR && s < CTL_FIRST_SECTOR + SMK_PRESET_SLOTS; }

SMK_SIZE void ctl_midi_in(unsigned source, const uint8_t *m, size_t n)
{
    static uint32_t usb_clock;                   /* o clock do XPS (USB) tem prioridade sobre o do Bluetooth */
    static uint8_t usb_clock_seen;
    if (m && n && m[0] == 0xF8) {               /* task de roteamento: só anota a hora; o arp roda no ctl_poll */
        uint32_t now = fm1_millis();
        if (source == FM1_MIDI_USB) { usb_clock = now; usb_clock_seen = 1; }
        else if (usb_clock_seen && now - usb_clock < 2000u) return;
        clk_at[clk_w % CLK_RING] = now;
        clk_last_ms = now; clk_seen = 1;
        __atomic_signal_fence(__ATOMIC_SEQ_CST);
        clk_w++;
        fm1_control_request();
        return;
    }
    if (!m || n < 2 || source != FM1_MIDI_USB) return;
    uint8_t st = m[0] & 0xF0;
    if (st == 0xB0 && n >= 3) {
        if (m[1] == 64) {
            if (m[2] == sus_tx_val && fm1_millis() - sus_tx_ms <= SUS_ECHO_MS) return;
            xsus_val = m[2] >= 64;
            __atomic_signal_fence(__ATOMIC_SEQ_CST);
            ++xsus_seq;
            fm1_control_request();
        }
        else if (m[1] == 0) pend_msb = m[2];
        else if (m[1] == 32) pend_lsb = m[2];
    } else if (st == 0xC0) {
        cap_msb = pend_msb; cap_lsb = pend_lsb; cap_pc = m[1];
        cap_ok = 1;
        if (view.dual_part && (m[0] & 0x0F) == view.dual_part - 1u) { dual_want = 1; fm1_control_request(); }   /* trocaram o tone do dual no XPS */
    }
}

SMK_SIZE int ctl_help_button(unsigned n, char name[12], char desc[26])
{
    static const uint8_t ids[SMK_COUNT_BUTTON] = SMK_BUTTON_IDS;
    static const char names[SMK_COUNT_BUTTON][12] = { "ARP", "NOTE REPEAT", "SCALE", "CHORD", "", "PARAM", "FX" };
    if (n >= SMK_COUNT_BUTTON || ids[n] == SMK_BUTTON_NONE) return 0;
    const uint8_t *s = active + SMK_SLOTS_OFFSET + (SMK_IDX_BUTTON + n) * SMK_SLOT_SIZE;
    put_str(name, 12, names[n], 12);
    const char *t = "-";
    char num[24];
    switch (s[SMK_S_KIND]) {
    case SMK_KIND_OFF: t = n == ARP_BUTTON_SLOT ? "ARPEJADOR" : "-"; break;
    case SMK_KIND_CC: {
        unsigned cc = s[SMK_S_PARAM];
        put_str(num, sizeof num, "CC ", 3); put_num(num + 3, (int)cc);
        for (unsigned i = 0; i < sizeof cc_names / sizeof *cc_names; ++i) if (cc_names[i].cc == cc) put_str(num, sizeof num, cc_names[i].name, 11);
        if (cc == 64) put_str(num, sizeof num, "SUSTAIN", 8);
        else if (cc == 65) put_str(num, sizeof num, "PORTAMENTO", 11);
        else if (cc == 123) put_str(num, sizeof num, "PANICO", 7);
        if (s[SMK_S_MODE] == SMK_MODE_TOGGLE) { size_t l = strlen(num); put_str(num + l, sizeof num - l, " LIGA/DESL", 11); }
        t = num;
        break;
    }
    case SMK_KIND_NOTE: put_str(num, sizeof num, "NOTA ", 5); put_num(num + 5, s[SMK_S_PARAM]); t = num; break;
    case SMK_KIND_PROGRAM: t = "TROCA DE TONE"; break;
    case SMK_KIND_PITCHBEND: t = "PITCH BEND"; break;
    case SMK_KIND_CHAN_PRESSURE: t = "PRESSAO"; break;
    default: t = "SYSEX"; break;
    }
    put_str(desc, 26, t, 26);
    return 1;
}

SMK_SIZE void ctl_view_get(struct ctl_view *v)
{
    *v = view;
    v->knob_bank = (uint8_t)ctl_map_bank(&map, CTL_BANK_KNOB);
    v->fader_bank = (uint8_t)ctl_map_bank(&map, CTL_BANK_FADER);
    v->pad_bank = (uint8_t)ctl_map_bank(&map, CTL_BANK_PAD);
    v->octave = map.oct_shift;
    v->sustain = map.sus_out != 0;
    v->learn = learn_armed;
    v->bt = (uint8_t)(bt_on ? CTL_BT_ON | bt_link : 0);
    v->global = global_open;
    v->cal_state = cal_state; v->wraw[0] = wraw[0]; v->wraw[1] = wraw[1];
    if (cal_state == CTL_CAL_PEDAL) { v->wraw[0] = map.pedal_raw == 0xFF ? 0 : map.pedal_raw; v->wraw[1] = (uint16_t)(pcal_hi - pcal_lo); }
    v->arp_on = arp.on; v->arp_hold = arp.hold; v->arp_mode = arp.mode; v->arp_div = arp.div;
    v->clock_ext = clk_seen && fm1_millis() - clk_last_ms < 500u;
    v->bpm = clk.bpm;
    v->gsel = global_sel;
    v->help = help_page;
    for (unsigned i = 0; i < CTL_GLOBAL_ITEMS; ++i) v->gval[i] = (int8_t)global_get(i);
    v->version = view.version * 64u + (v->knob_bank | v->fader_bank << 1 | v->pad_bank << 2 |
                 (unsigned)(v->octave + 3) << 3);
}
