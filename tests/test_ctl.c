/* Testes do mapper com o preset XPS v3. */
#include <stdio.h>
#include <string.h>
#include "ctl_map.h"
#include "smk_proto.h"
#include "smk_default_preset.inc"

static uint8_t log_buf[4096];
static size_t log_n, log_msgs;
static int fails;

static void out(const uint8_t *m, size_t n, void *u)
{
    (void)u;
    memcpy(log_buf + log_n, m, n);
    log_n += n;
    ++log_msgs;
}
static void clear(void) { log_n = log_msgs = 0; }

static void expect(const char *what, const uint8_t *want, size_t n)
{
    if (n != log_n || (n && memcmp(want, log_buf, n))) {
        ++fails;
        printf("FALHA %s\n  esperado:", what);
        for (size_t i = 0; i < n; ++i) printf(" %02X", want[i]);
        printf("\n  obtido:  ");
        for (size_t i = 0; i < log_n; ++i) printf(" %02X", log_buf[i]);
        printf("\n");
    }
    clear();
}
#define EXPECT(what, ...) do { const uint8_t w_[] = { __VA_ARGS__ }; expect(what, w_, sizeof w_); } while (0)
#define EXPECT_NONE(what) expect(what, 0, 0)
#define CHECK(c, msg) do { if (!(c)) { ++fails; printf("FALHA %s\n", msg); } } while (0)

int main(void)
{
    static uint8_t preset[SMK_PRESET_SIZE];
    memcpy(preset, smk_default_preset, sizeof preset);
    CHECK(smk_preset_check(preset, sizeof preset) == SMK_ERR_OK, "preset válido");

    struct ctl_map m;
    ctl_map_init(&m, preset, out, 0);
    clear();

    /* Teclas: canal 7 (0x96), C3 = 48, oitava 0 */
    ctl_map_key(&m, 0, 100);
    EXPECT("nota on", 0x96, 48, 100);
    ctl_map_key(&m, 0, 0);
    EXPECT("nota off", 0x86, 48, 0);
    ctl_map_key(&m, 36, 0);
    EXPECT_NONE("off sem on");

    /* Knob 1 banco 1: CC74 ch7 (encoder relativo a partir de 0) */
    CHECK(ctl_map_encoder(&m, 0, 10) == SMK_IDX_KNOB, "índice knob");
    EXPECT("knob começa em 64: +10", 0xB6, 74, 74);
    ctl_map_encoder(&m, 0, -100);
    EXPECT("knob trava em 0", 0xB6, 74, 0);
    ctl_map_encoder(&m, 0, -5);
    EXPECT_NONE("knob já no mínimo");

    /* Knob banco 2: K1 = CC93 ch5 */
    ctl_map_set_bank(&m, CTL_BANK_KNOB, 1);
    ctl_map_encoder(&m, 0, 3);
    EXPECT("knob b2", 0xB4, 93, 67);
    ctl_map_set_bank(&m, CTL_BANK_KNOB, 0);

    /* Fader 4 banco 1: CC7 ch10 */
    ctl_map_fader(&m, 3, 127);
    EXPECT("fader", 0xB9, 7, 127);
    ctl_map_fader(&m, 3, 127);
    EXPECT_NONE("fader repetido");
    ctl_map_set_bank(&m, CTL_BANK_FADER, 1);
    ctl_map_fader(&m, 0, 64);
    EXPECT("fader b2 expression", 0xB4, 11, 64);

    /* Banco 2: F3 = delay geral, F4 = reverb geral (SysEx contínuo) */
    ctl_map_fader(&m, 2, 127);
    EXPECT("F3 b2 delay geral", 0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x12, 0x00, 0x00, 0x02, 0x02, 0x7F, 0x7D, 0xF7);
    ctl_map_fader(&m, 3, 60);
    EXPECT("F4 b2 reverb geral", 0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x12, 0x00, 0x00, 0x03, 0x02, 0x3C, 0x3F, 0xF7);

    /* Pad 1: Program com bank */
    ctl_map_pad(&m, 0, 90);
    EXPECT("pad program", 0xB6, 0, 71, 0xB6, 0x20, 72, 0xC6, 125);
    ctl_map_pad(&m, 0, 0);
    EXPECT_NONE("pad program solto");

    /* Pads 1..8 do banco 1 são tones da lista; 9..16 vazios: não mandam nada e ficam apagados */
    ctl_map_pad(&m, 5, 100); ctl_map_pad(&m, 5, 0);
    EXPECT("pad 6 = GM2 Alto Sax", 0xB6, 0, 71, 0xB6, 0x20, 78, 0xC6, 12);
    ctl_map_pad(&m, 7, 100); ctl_map_pad(&m, 7, 0);
    EXPECT("pad 8 = Saw Lead 5", 0xB6, 0, 71, 0xB6, 0x20, 72, 0xC6, 65);
    for (unsigned i = 8; i < 16; ++i) { ctl_map_pad(&m, i, 100); ctl_map_pad(&m, i, 0); }
    EXPECT_NONE("pads vazios");
    CHECK(ctl_map_pad_color(&m, 9) == 0, "pad vazio apagado");

    /* Botões (ordem: ARP, NOTE REPEAT, SCALE, CHORD, reservado, PARAM, FX) */
    ctl_map_button(&m, 5, 1); ctl_map_button(&m, 5, 0);
    EXPECT("PARAM sustain on", 0xB6, 64, 127);
    CHECK(ctl_map_slot_on(&m, SMK_IDX_BUTTON + 5), "estado sustain ligado");
    ctl_map_button(&m, 5, 1); ctl_map_button(&m, 5, 0);
    EXPECT("PARAM sustain off", 0xB6, 64, 0);
    ctl_map_button(&m, 6, 1); ctl_map_button(&m, 6, 0);
    EXPECT("FX portamento on", 0xB6, 65, 127);
    ctl_map_button(&m, 4, 1); ctl_map_button(&m, 4, 0);
    EXPECT_NONE("slot reservado vazio");
    ctl_map_button(&m, 3, 1); ctl_map_button(&m, 3, 0);
    EXPECT("CHORD pânico", 0xB6, 64, 0, 0xB6, 123, 0);
    ctl_map_button(&m, 0, 1); ctl_map_button(&m, 0, 0);
    EXPECT_NONE("ARP livre");

    /* Rodas e pedal (segue canal das teclas) */
    ctl_map_wheel(&m, 0, 127);
    EXPECT("pitch max", 0xE6, 0x7F, 0x7F);
    ctl_map_wheel(&m, 0, 64);
    EXPECT("pitch centro", 0xE6, 0x00, 0x40);
    ctl_map_wheel(&m, 1, 30);
    EXPECT("mod", 0xB6, 1, 30);
    ctl_map_pedal(&m, 0);
    EXPECT_NONE("pedal solto sem mudança (ruído)");
    ctl_map_pedal(&m, 127);
    EXPECT("pedal down", 0xB6, 64, 127);
    ctl_map_pedal(&m, 127);
    EXPECT_NONE("pedal down repetido");
    ctl_map_pedal(&m, 0);
    EXPECT("pedal up", 0xB6, 64, 0);
    {   /* Pedal SUS/EXP */
        uint8_t *s = preset + SMK_SLOTS_OFFSET + SMK_IDX_PEDAL * SMK_SLOT_SIZE, keep[SMK_SLOT_SIZE];
        memcpy(keep, s, sizeof keep);
        ctl_map_pedal(&m, 69); EXPECT_NONE("histerese: 69 não liga");
        ctl_map_pedal(&m, 70); EXPECT("histerese: 70 liga", 0xB6, 64, 127);
        ctl_map_pedal(&m, 58); EXPECT_NONE("histerese: 58 segura");
        ctl_map_pedal(&m, 57); EXPECT("histerese: 57 solta", 0xB6, 64, 0);
        /* OU com o botão PARAM (trava): a ordem de soltar não importa */
        ctl_map_button(&m, 5, 1); EXPECT("trava liga", 0xB6, 64, 127);
        ctl_map_pedal(&m, 127); EXPECT_NONE("pedal com a trava ligada");
        ctl_map_pedal(&m, 0); EXPECT_NONE("soltar o pedal não desliga a trava");
        ctl_map_pedal(&m, 127); ctl_map_button(&m, 5, 1); EXPECT_NONE("desligar a trava não solta o pedal");
        ctl_map_pedal(&m, 0); EXPECT("último solta", 0xB6, 64, 0);
        /* OU com o XPS, nas duas ordens */
        ctl_map_sus_xps(&m, 1); EXPECT_NONE("xps desligado");
        s[SMK_S_FLAGS] |= SMK_FLAG_SUS_XPS;
        ctl_map_sus_xps(&m, 1); EXPECT("xps liga", 0xB6, 64, 127);
        ctl_map_pedal(&m, 127); ctl_map_sus_xps(&m, 0); EXPECT_NONE("xps solta, pedal segura");
        ctl_map_sus_xps(&m, 1); ctl_map_pedal(&m, 0); EXPECT_NONE("pedal solta, xps segura");
        ctl_map_sus_xps(&m, 0); EXPECT("os dois soltos", 0xB6, 64, 0);
        /* O sustain do XPS vai só para o canal das teclas, com qualquer canal e modo do pedal */
        ctl_map_release_toggles(&m); clear();          /* portamento ligado lá em cima */
        s[SMK_S_CH] = 4;
        ctl_map_sus_xps(&m, 1); EXPECT("xps: canal das teclas, não o do pedal", 0xB6, 64, 127);
        ctl_map_pedal(&m, 127); EXPECT("xps: pedal no canal dele", 0xB4, 64, 127);
        ctl_map_pedal_release(&m); EXPECT("xps: release do pedal não solta o do XPS", 0xB4, 64, 0);
        ctl_map_pedal(&m, 0); clear();
        ctl_map_release_toggles(&m); EXPECT("xps: trocar o canal das teclas solta", 0xB6, 64, 0);
        s[SMK_S_KIND] = SMK_KIND_OFF;
        ctl_map_sus_xps(&m, 1); EXPECT("xps: vale com o pedal desligado", 0xB6, 64, 127);
        ctl_map_sus_xps(&m, 0); EXPECT("xps: solta com o pedal desligado", 0xB6, 64, 0);
        memcpy(s, keep, sizeof keep);
        /* Release com a config antiga: pisado em 5+6+7 */
        s[SMK_S_NSTEPS] = SMK_MASK_NSTEPS; s[SMK_S_STEPS] = 0x70; s[SMK_S_STEPS + 1] = 0;
        ctl_map_pedal(&m, 127); EXPECT("combinação 5+6+7", 0xB4, 64, 127, 0xB5, 64, 127, 0xB6, 64, 127);
        ctl_map_pedal_release(&m); EXPECT("release", 0xB4, 64, 0, 0xB5, 64, 0, 0xB6, 64, 0);
        ctl_map_pedal(&m, 120); EXPECT_NONE("depois do release, só vale pisar de novo");
        ctl_map_pedal(&m, 0); EXPECT_NONE("soltar depois do release");
        /* Polaridade: chave invertida em repouso alto */
        s[SMK_S_NSTEPS] = 0; s[SMK_S_FLAGS] = SMK_FLAG_INVERT;
        ctl_map_pedal(&m, 127); EXPECT_NONE("invertido: alto = solto");
        ctl_map_pedal(&m, 0); EXPECT("invertido: baixo = pisado", 0xB6, 64, 127);
        ctl_map_pedal(&m, 127); EXPECT("invertido: solta", 0xB6, 64, 0);
        s[SMK_S_FLAGS] = 0; s[SMK_S_MIN] = 127; s[SMK_S_MAX] = 0;
        ctl_map_pedal(&m, 0); EXPECT("invertido do jeito antigo (valores trocados)", 0xB6, 64, 127);
        ctl_map_pedal(&m, 127); EXPECT("invertido do jeito antigo: solta", 0xB6, 64, 0);
        ctl_map_pedal_release(&m); ctl_map_pedal(&m, 0); ctl_map_pedal_release(&m); clear();
        /* EXP sem pedal no jack: só o repouso, nada sai, nem ao recarregar */
        memcpy(s, keep, sizeof keep); s[SMK_S_MODE] = SMK_MODE_ABS; s[SMK_S_PARAM] = 11; s[SMK_S_MIN] = 10; s[SMK_S_MAX] = 110; s[SMK_S_CH] = 4;
        struct ctl_map e; ctl_map_init(&e, preset, out, 0); clear();
        ctl_map_pedal(&e, 0); ctl_map_pedal(&e, 2); ctl_map_pedal_apply(&e); EXPECT_NONE("exp: sem pedal não zera o volume");
        ctl_map_pedal(&e, 60); EXPECT("exp: meio", 0xB4, 11, 64);
        ctl_map_pedal(&e, 60); EXPECT_NONE("exp: repetido");
        ctl_map_pedal(&e, 5); EXPECT("exp: clamp embaixo", 0xB4, 11, 0);
        ctl_map_pedal(&e, 127); EXPECT("exp: clamp em cima", 0xB4, 11, 127);
        ctl_map_pedal(&e, 60); clear(); ctl_map_pedal_release(&e); EXPECT("exp: release", 0xB4, 64, 0, 0xB4, 11, 127);
        ctl_map_pedal_apply(&e); EXPECT("exp: reenvia a posição", 0xB4, 11, 64);
        memcpy(s, keep, sizeof keep); clear();
    }

    /* Pânico solta notas presas */
    ctl_map_key(&m, 5, 80); clear();
    ctl_map_panic(&m);
    EXPECT("panic", 0x86, 53, 0, 0xB6, 64, 0, 0xB6, 123, 0);

    /* ---- Recursos novos: CYCLE, knob com SysEx, PICKUP, oitava, NOTE ---- */
    uint8_t *s;
    /* Pad 9 vira "delay geral" em CYCLE 0/60/100 (copia o template do fader F3 do banco 2) */
    s = preset + SMK_SLOTS_OFFSET + (SMK_IDX_PAD + 8) * SMK_SLOT_SIZE;
    memcpy(s, preset + SMK_SLOTS_OFFSET + (SMK_IDX_FADER + 6) * SMK_SLOT_SIZE, SMK_SLOT_SIZE);
    s[SMK_S_MODE] = SMK_MODE_CYCLE; s[SMK_S_NSTEPS] = 3;
    s[SMK_S_STEPS] = 60; s[SMK_S_STEPS + 1] = 100; s[SMK_S_STEPS + 2] = 0;
    ctl_map_load(&m, preset); clear();
    ctl_map_pad(&m, 8, 1);
    EXPECT("cycle 1", 0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x12, 0x00, 0x00, 0x02, 0x02, 0x3C, 0x40, 0xF7);
    ctl_map_pad(&m, 8, 1);
    EXPECT("cycle 2", 0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x12, 0x00, 0x00, 0x02, 0x02, 0x64, 0x18, 0xF7);
    ctl_map_pad(&m, 8, 1);
    EXPECT("cycle 3", 0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x12, 0x00, 0x00, 0x02, 0x02, 0x00, 0x7C, 0xF7);

    /* Knob 8 banco 1 vira reverb geral contínuo (template com VAL) */
    uint8_t *k = preset + SMK_SLOTS_OFFSET + (SMK_IDX_KNOB + 7) * SMK_SLOT_SIZE;
    memcpy(k, s, SMK_SLOT_SIZE);
    k[SMK_S_MODE] = SMK_MODE_ABS; k[SMK_S_MIN] = 0; k[SMK_S_MAX] = 127;
    k[SMK_S_TMPL + 10] = 0x03;   /* endereço 00 00 03 02 */
    ctl_map_load(&m, preset); clear();
    ctl_map_encoder(&m, 7, -19);
    EXPECT("knob sysex", 0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x12, 0x00, 0x00, 0x03, 0x02, 45, (128 - (3 + 2 + 45)) % 128, 0xF7);

    /* PICKUP no fader 1 do banco 1 (valor guardado 100) */
    uint8_t *f = preset + SMK_SLOTS_OFFSET + SMK_IDX_FADER * SMK_SLOT_SIZE;
    f[SMK_S_FLAGS] |= SMK_FLAG_PICKUP;
    ctl_map_load(&m, preset);
    ctl_map_set_bank(&m, CTL_BANK_FADER, 0);
    m.value[SMK_IDX_FADER] = 100; clear();
    ctl_map_fader(&m, 0, 10);
    ctl_map_fader(&m, 0, 50);
    EXPECT_NONE("pickup segura");
    ctl_map_fader(&m, 0, 110);
    EXPECT("pickup pegou", 0xB4, 7, 110);
    ctl_map_fader(&m, 0, 20);
    EXPECT("pickup livre", 0xB4, 7, 20);

    /* Oitava -1 e transpose +2 */
    preset[SMK_P_OCTAVE] = (uint8_t)-1; preset[SMK_P_TRANSPOSE] = 2;
    ctl_map_load(&m, preset); clear();
    ctl_map_key(&m, 0, 64);
    EXPECT("oitava", 0x96, 38, 64);
    preset[SMK_P_OCTAVE] = 0; preset[SMK_P_TRANSPOSE] = 0;
    ctl_map_key(&m, 0, 0);
    EXPECT("off na nota original", 0x86, 38, 0);

    /* Pad como nota (bateria ch10) */
    uint8_t *p = preset + SMK_SLOTS_OFFSET + (SMK_IDX_PAD + 3) * SMK_SLOT_SIZE;
    memset(p, 0, SMK_SLOT_SIZE);
    p[SMK_S_KIND] = SMK_KIND_NOTE; p[SMK_S_CH] = 9; p[SMK_S_PARAM] = 36; p[SMK_S_MAX] = 127;
    p[SMK_S_BANK_MSB] = p[SMK_S_BANK_LSB] = SMK_NO_BANK;
    ctl_map_load(&m, preset); clear();
    ctl_map_pad(&m, 3, 99);
    ctl_map_pad(&m, 3, 0);
    EXPECT("pad nota", 0x99, 36, 99, 0x89, 36, 0);

    /* Split de fluxo inválido */
    uint8_t bad[] = { 0xF0, 0x01, 0x02 };
    CHECK(ctl_emit_stream(bad, sizeof bad, out, 0) == -1, "sysex sem F7");
    clear();

    printf(fails ? "CTL: %d falha(s)\n" : "CTL: tudo ok\n", fails);
    return fails != 0;
}
