/* ctl.c inteiro contra um SDK falso: flash, USB e relógio simulados. */
#include <stdio.h>
#include <string.h>
#include "ctl.h"
#include "smk_proto.h"
#include "smk37_controls.h"
#include "smk_default_preset.inc"

static uint8_t flash[536576];
static uint8_t usb[65536];
static size_t usb_n, usb_msgs;
static uint32_t now_ms;
static int bt_calls, bt_last = -1, panics, usb_full;
static int fails;
#define CHECK(c, msg) do { if (!(c)) { ++fails; printf("FALHA %s (linha %d)\n", msg, __LINE__); } } while (0)

static uint8_t ble[4096];
static size_t ble_n;
static int ble_full, bt_busy, forgets;
static unsigned ble_link, in_port = FM1_MIDI_USB;
unsigned fm1_midi_ready_ports(void) { return 1u << FM1_MIDI_USB | (ble_link == 1 ? 1u << FM1_MIDI_BLE : 0); }
unsigned fm1_midi_input_source(void) { return in_port; }
void fm1_ble_get_status(struct fm1_ble_status *s) { s->state = ble_link == 2 ? FM1_BLE_CONNECTED : ble_link ? FM1_BLE_READY : FM1_BLE_ADVERTISING; }
int fm1_ble_forget_bonds(void) { ++forgets; return 0; }
int fm1_midi_send_port(unsigned port, const uint8_t *m, size_t n)
{
    if (port == FM1_MIDI_BLE) {
        if (ble_full) { --ble_full; return -2; }
        memcpy(ble + ble_n, m, n); ble_n += n;
        return 0;
    }
    if (port != FM1_MIDI_USB) { ++fails; printf("FALHA porta %u\n", port); }
    if (n > SMK_MAX_TX) { ++fails; printf("FALHA mensagem de %zu bytes\n", n); }
    if (usb_full) { --usb_full; return -2; }
    memcpy(usb + usb_n, m, n); usb_n += n; ++usb_msgs;
    return 0;
}
uint32_t fm1_millis(void) { return now_ms; }
void fm1_control_request(void) {}
int fm1_bluetooth_configure(unsigned f) { if (bt_busy) { --bt_busy; return -2; } ++bt_calls; bt_last = (int)f; return 0; }
int fm1_flash_read(uint32_t o, void *d, size_t n) { memcpy(d, flash + o, n); return 0; }
int fm1_flash_write(uint32_t o, const void *d, size_t n)
{
    const uint8_t *s = d;
    for (size_t i = 0; i < n; ++i) {
        if ((flash[o + i] & s[i]) != s[i]) return -4;   /* precisa apagar */
        flash[o + i] &= s[i];
    }
    return 0;
}
int fm1_flash_erase(uint32_t o) { if (o % 4096) return -1; memset(flash + o, 0xFF, 4096); return 0; }
void smk37_controls_panic(void) { ++panics; }
static int leds_lit = 0x3FFF;
void fm1_led_set(unsigned k, int on) { if (on) leds_lit |= 1 << k; else leds_lit &= ~(1 << k); }

static void clear(void) { usb_n = usb_msgs = ble_n = 0; }
static void send_frame(const uint8_t *f, size_t n) { CHECK(ctl_sysex(f, n) == 1, "sysex aceito"); ctl_poll(); }
static void cmd(uint8_t c, const uint8_t *pl, size_t n)
{
    uint8_t f[64];
    int k = smk_frame(c, pl, n, f, sizeof f);
    send_frame(f, (size_t)k);
}
/* último ACK recebido: retorna erro ou -1 */
static int last_ack(uint8_t want_cmd)
{
    for (size_t i = usb_n; i >= 8; --i) {
        const uint8_t *f = usb + i - 8;
        if (f[0] == 0xF0 && f[4] == SMK_CMD_ACK && f[7] == 0xF7)
            return f[5] == want_cmd ? f[6] : -2;
    }
    return -1;
}

/* registro das configurações do aparelho na flash: key_ch..arp_gate (9 bytes) + slot PEDAL */
static const uint8_t *gcfg(void) { return flash + CTL_FIRST_SECTOR * 4096 + 4000 + 4; }
static void set_globals(const uint8_t *preset, int store)
{
    uint8_t g[SMK_GLOBALS_SIZE], f[SMK_MAX_TX];
    smk_globals_get(preset, g);
    send_frame(f, (size_t)smk_frame_globals((uint8_t)store, g, f, sizeof f));
}

static void write_preset(uint8_t slot, const uint8_t *p, int store)
{
    uint8_t f[SMK_MAX_TX];
    for (unsigned c = 0; c < SMK_N_CHUNKS; ++c) {
        int n = smk_frame_chunk(SMK_CMD_WRITE, slot, (uint8_t)c, p, f, sizeof f);
        clear(); send_frame(f, (size_t)n);
        CHECK(last_ack(SMK_CMD_WRITE) == SMK_ERR_OK, "ack WRITE");
    }
    clear();
    cmd(store ? SMK_CMD_STORE : SMK_CMD_LIVE, &slot, 1);
}

int main(void)
{
    memset(flash, 0xFF, sizeof flash);
    ctl_init();
    ctl_poll();                                    /* boot: flash vazia */
    CHECK(ctl_active(), "começa no modo controlador");
    CHECK(bt_last == 0, "bluetooth desligado no boot");
    CHECK(ctl_led_mask() == 0, "LEDs de botão apagados no boot");

    /* Sem preset na flash: padrão embutido, igual byte a byte ao gerado pelo contrato */
    { static uint8_t ram[SMK_PRESET_SIZE]; struct ctl_view dv;
      for (unsigned c = 0; c < SMK_N_CHUNKS; ++c) {
          uint8_t pl[2] = { 0x7F, (uint8_t)c }, rc, sl, ch; const uint8_t *rp; size_t rn;
          clear(); cmd(SMK_CMD_READ, pl, 2);
          usb[5] = 0;   /* 0x7F (ativo) só existe para ler; smk_chunk_apply quer um slot da flash */
          CHECK(smk_frame_parse(usb, usb_n, &rc, &rp, &rn) == 0 && smk_chunk_apply(rp, rn, ram, &sl, &ch) == SMK_ERR_OK, "READ do padrão");
      }
      CHECK(!memcmp(ram, smk_default_preset, sizeof ram), "padrão embutido = contrato");
      ctl_view_get(&dv);
      CHECK(dv.slot == 0 && !strcmp(dv.preset, "Roland XPS"), "flash vazia: padrão é o preset 1");
      CHECK(!memcmp(flash + CTL_FIRST_SECTOR * 4096, smk_default_preset, SMK_PRESET_SIZE), "flash vazia: padrão gravado no slot 0");

      /* Canal mudado no GLOBAL sobrevive a desligar e ligar */
      static uint8_t s0[4096]; uint8_t *sec = flash + CTL_FIRST_SECTOR * 4096;
#define TAP(id) do { ctl_control_event(SMK37_BUTTON, id, 1); ctl_control_event(SMK37_BUTTON, id, 0); } while (0)
      TAP(10); ctl_control_event(SMK37_ENCODER, 0, -2); TAP(10); ctl_poll();
      ctl_view_get(&dv);
      CHECK(!strcmp(dv.action, "CONFIG SALVA"), "padrão: GLOBAL salva");
      memcpy(s0, sec, sizeof s0);
      ctl_init(); ctl_poll(); ctl_view_get(&dv);
      CHECK(dv.slot == 0 && dv.gval[CTL_G_KEYCH] == 4 && !memcmp(s0, sec, sizeof s0), "padrão: canal 5 depois de religar, sem regravar");

      /* Preset nosso que não abre (CRC ruim): o boot não apaga; salvar pelo GLOBAL grava no preset 1 */
      sec[SMK_P_KEY_CH] = 0; memcpy(s0, sec, sizeof s0);
      ctl_init(); ctl_poll(); ctl_view_get(&dv);
      CHECK(dv.slot == 0x7F && !memcmp(s0, sec, sizeof s0), "preset ilegível não é apagado no boot");
      TAP(10); ctl_control_event(SMK37_ENCODER, 0, 1); TAP(10); ctl_poll(); ctl_view_get(&dv);
      CHECK(dv.slot == 0 && smk_preset_check(sec, SMK_PRESET_SIZE) == SMK_ERR_OK && gcfg()[0] == 5, "padrão só na RAM: GLOBAL grava no preset 1; o canal 5 escolhido antes não se perde");

      /* Outro preset na flash: não instala nada no slot 0 */
      fm1_flash_erase(CTL_FIRST_SECTOR * 4096); memcpy(sec + 2 * 4096, smk_default_preset, SMK_PRESET_SIZE);
      ctl_init(); ctl_poll(); ctl_view_get(&dv);
      CHECK(dv.slot == 2 && sec[0] == 0xFF, "com preset em outro slot, o 1 continua vazio");
      fm1_flash_erase((CTL_FIRST_SECTOR + 2) * 4096);

      ctl_init(); ctl_poll();
      fm1_flash_erase(CTL_FIRST_SECTOR * 4096); }      /* os testes seguintes contam com o slot 0 vazio */
    clear();
    ctl_control_event(SMK37_ENCODER, 0, 5);
    CHECK(usb_n == 3 && usb[0] == 0xB6 && usb[1] == 74 && usb[2] == 69, "K1 = cutoff da parte 7 no padrão");
    clear(); ctl_control_event(SMK37_KEY, 0, 100);
    CHECK(usb_n == 3 && usb[0] == 0x96 && usb[1] == 48, "tecla no canal 7");
    ctl_control_event(SMK37_KEY, 0, 0);
    ctl_control_event(SMK37_PEDAL, 0, 0);
    CHECK(usb_n == 6, "pedal solto repetido não manda nada");
    ctl_control_event(SMK37_PEDAL, 0, 127);
    CHECK(usb_n == 9 && usb[6] == 0xB6 && usb[7] == 64 && usb[8] == 127, "pedal no padrão");
    ctl_control_event(SMK37_PEDAL, 0, 0);

    /* IDENTIFY */
    clear(); cmd(SMK_CMD_IDENTIFY, 0, 0);
    CHECK(usb_n == 13 && usb[4] == SMK_CMD_IDENTIFY && usb[5] == CTL_FW_MAJOR && usb[8] == SMK_SCHEMA_VERSION && usb[10] == 0, "identify");

    /* Grava um preset modificado no slot 3 (knob 1 = CC20) */
    static uint8_t p[SMK_PRESET_SIZE];
    memcpy(p, smk_default_preset, sizeof p);
    p[SMK_SLOTS_OFFSET + SMK_IDX_KNOB * SMK_SLOT_SIZE + SMK_S_PARAM] = 20;
    memcpy(p + SMK_P_NAME, "Teste 3\0\0", 9);
    smk_preset_seal(p);
    write_preset(3, p, 1);
    CHECK(last_ack(SMK_CMD_STORE) == SMK_ERR_OK, "STORE ok");
    CHECK(!memcmp(flash + (CTL_FIRST_SECTOR + 3) * 4096, p, SMK_PRESET_SIZE), "preset na flash, setor 10");
    CHECK(flash[(CTL_FIRST_SECTOR + 3) * 4096 + SMK_PRESET_SIZE] == 0xFF, "resto do setor intacto");

    /* STORE sem todos os blocos -> INCOMPLETE */
    uint8_t f[SMK_MAX_TX];
    int k = smk_frame_chunk(SMK_CMD_WRITE, 4, 0, p, f, sizeof f);
    send_frame(f, (size_t)k);
    clear(); { uint8_t s = 4; cmd(SMK_CMD_STORE, &s, 1); }
    CHECK(last_ack(SMK_CMD_STORE) == SMK_ERR_INCOMPLETE, "STORE incompleto recusado");

    /* Bloco corrompido -> BAD_CRC */
    k = smk_frame_chunk(SMK_CMD_WRITE, 4, 1, p, f, sizeof f);
    f[20] ^= 1;
    clear(); send_frame(f, (size_t)k);
    CHECK(last_ack(SMK_CMD_WRITE) == SMK_ERR_BAD_CRC, "bloco corrompido");

    /* SELECT 3 -> knob manda CC20 */
    clear(); { uint8_t s = 3; cmd(SMK_CMD_SELECT, &s, 1); }
    CHECK(last_ack(SMK_CMD_SELECT) == SMK_ERR_OK, "SELECT ok");
    clear(); ctl_control_event(SMK37_ENCODER, 0, 7);
    CHECK(usb_n == 3 && usb[1] == 20 && usb[2] == 64 + 7, "knob com preset 3 (começa em 64)");

    /* SELECT de slot vazio -> erro, mantém o atual */
    clear(); { uint8_t s = 5; cmd(SMK_CMD_SELECT, &s, 1); }
    CHECK(last_ack(SMK_CMD_SELECT) == SMK_ERR_BAD_SCHEMA, "SELECT vazio recusado");

    /* READ do slot 3, bloco a bloco, reconstrói o preset */
    static uint8_t back[SMK_PRESET_SIZE];
    for (unsigned c = 0; c < SMK_N_CHUNKS; ++c) {
        uint8_t pl[2] = { 3, (uint8_t)c }, rc, sl, ch;
        const uint8_t *rp; size_t rn;
        clear(); cmd(SMK_CMD_READ, pl, 2);
        CHECK(smk_frame_parse(usb, usb_n, &rc, &rp, &rn) == 0 && rc == SMK_CMD_READ, "frame READ");
        CHECK(smk_chunk_apply(rp, rn, back, &sl, &ch) == SMK_ERR_OK && ch == c, "bloco READ");
    }
    CHECK(!memcmp(back, p, SMK_PRESET_SIZE), "READ reconstrói");

    /* LIVE no slot 6: aplica sem gravar */
    p[SMK_SLOTS_OFFSET + SMK_IDX_KNOB * SMK_SLOT_SIZE + SMK_S_PARAM] = 21;
    smk_preset_seal(p);
    write_preset(6, p, 0);
    CHECK(last_ack(SMK_CMD_LIVE) == SMK_ERR_OK, "LIVE ok");
    CHECK(flash[(CTL_FIRST_SECTOR + 6) * 4096] == 0xFF, "LIVE não grava flash");
    clear(); ctl_control_event(SMK37_ENCODER, 0, 1);
    CHECK(usb_n == 3 && usb[1] == 21, "LIVE ativo");

    /* SHIFT + pad 4 -> preset 3 */
    ctl_control_event(SMK37_BUTTON, 0, 1);
    clear(); ctl_control_event(SMK37_PAD, 3, 100); ctl_control_event(SMK37_PAD, 3, 0);
    ctl_control_event(SMK37_BUTTON, 0, 0);
    clear(); ctl_control_event(SMK37_ENCODER, 0, 1);
    CHECK(usb_n == 3 && usb[1] == 20, "SHIFT+pad troca preset");

    /* Bancos: FADER BANK (1) faders; toque em KNOB BANK (0) knobs; SEQ (15) pads */
#define PRESS(id) do { ctl_control_event(SMK37_BUTTON, id, 1); ctl_control_event(SMK37_BUTTON, id, 0); } while (0)
    PRESS(1);
    CHECK(ctl_led_mask() == (1u << 1), "LED FADER BANK");
    clear(); ctl_control_event(SMK37_FADER, 0, 90);
    CHECK(usb_n == 3 && usb[0] == 0xB4 && usb[1] == 11, "fader banco 2");
    PRESS(0);
    clear(); ctl_control_event(SMK37_ENCODER, 4, 2);
    CHECK(usb_n == 3 && usb[0] == 0xB4 && usb[1] == 91, "knob banco 2 (K5 reverb ch5)");
    CHECK(ctl_led_mask() == ((1u << 0) | (1u << 1)), "LED KNOB BANK");
    PRESS(15);
    CHECK(ctl_led_mask() & (1u << 15), "LED SEQ = banco dos pads");
    PRESS(15); PRESS(0); PRESS(1);
    CHECK(ctl_led_mask() == 0, "bancos de volta ao 1");

    /* KNOB BANK segurado + pad = SHIFT: troca preset e NÃO troca banco dos knobs */
    ctl_control_event(SMK37_BUTTON, 0, 1);
    ctl_control_event(SMK37_PAD, 6, 100); ctl_control_event(SMK37_PAD, 6, 0);
    ctl_control_event(SMK37_BUTTON, 0, 0);
    CHECK(!(ctl_led_mask() & 1u), "SHIFT não trocou banco dos knobs");

    /* < e >: percorre só os slots válidos (3 e 6 não existem na flash; 6 foi LIVE) */
    clear(); { uint8_t s = 3; cmd(SMK_CMD_SELECT, &s, 1); }
    PRESS(3);   /* > : só existe o 3 na flash -> continua no 3 */
    clear(); ctl_control_event(SMK37_ENCODER, 0, 1);
    CHECK(usb_n == 3 && usb[1] == 20, "> sem outro slot fica no 3");
    p[SMK_SLOTS_OFFSET + SMK_IDX_KNOB * SMK_SLOT_SIZE + SMK_S_PARAM] = 30;
    smk_preset_seal(p);
    write_preset(5, p, 1);
    PRESS(3);
    clear(); ctl_control_event(SMK37_ENCODER, 0, 1);
    CHECK(usb_n == 3 && usb[1] == 30, "> foi para o 5");
    PRESS(3);
    clear(); ctl_control_event(SMK37_ENCODER, 0, 1);
    CHECK(usb_n == 3 && usb[1] == 20, "> deu a volta para o 3");
    PRESS(2);
    clear(); ctl_control_event(SMK37_ENCODER, 0, 1);
    CHECK(usb_n == 3 && usb[1] == 30, "< voltou para o 5");

    /* OCTAVE -/+ (limite +-3) com LEDs */
    PRESS(5);
    clear(); ctl_control_event(SMK37_KEY, 0, 100);
    CHECK(usb[1] == 60, "oitava +1");
    ctl_control_event(SMK37_KEY, 0, 0);
    CHECK(ctl_led_mask() == (1u << 5), "LED OCTAVE+");
    PRESS(4); PRESS(4); PRESS(4); PRESS(4); PRESS(4);
    clear(); ctl_control_event(SMK37_KEY, 0, 100);
    CHECK(usb[1] == 48 - 36, "oitava -3 (limite)");
    ctl_control_event(SMK37_KEY, 0, 0);
    CHECK(ctl_led_mask() == (1u << 4), "LED OCTAVE-");
    PRESS(5); PRESS(5); PRESS(5);

    /* SEQ PLAY: Start / Stop */
    clear(); PRESS(16);
    CHECK(usb_n == 1 && usb[0] == 0xFA && (ctl_led_mask() & (1u << 16)), "Start + LED");
    clear(); PRESS(16);
    CHECK(usb_n == 1 && usb[0] == 0xFC && !(ctl_led_mask() & (1u << 16)), "Stop");

    /* Botões-slot com LED: só valem com o preset XPS v4 no slot ativo */
    { static uint8_t v4[SMK_PRESET_SIZE];
      memcpy(v4, smk_default_preset, sizeof v4); v4[SMK_P_FLAGS] = 0;   /* sem BOOT */
      /* preset da 0.7: pânico ainda no slot que era do BT */
      memcpy(v4 + SMK_SLOTS_OFFSET + (SMK_IDX_BUTTON + 4) * SMK_SLOT_SIZE, v4 + SMK_SLOTS_OFFSET + (SMK_IDX_BUTTON + 3) * SMK_SLOT_SIZE, SMK_SLOT_SIZE);
      smk_preset_seal(v4);
      write_preset(2, v4, 1); }
    { uint8_t sl = 2; cmd(SMK_CMD_SELECT, &sl, 1); }
    clear(); PRESS(13);
    CHECK(usb_n == 3 && usb[0] == 0xB6 && usb[1] == 64 && usb[2] == 127, "PARAM = sustain on");
    CHECK(ctl_led_mask() & (1u << 13), "LED PARAM aceso com sustain");
    clear(); PRESS(13);
    CHECK(usb[2] == 0 && !(ctl_led_mask() & (1u << 13)), "PARAM desliga e apaga");
    clear(); ctl_control_event(SMK37_BUTTON, 11, 1);
    ctl_control_event(SMK37_BUTTON, 11, 0);
    CHECK(usb_n == 0, "BT é fixo: não manda MIDI, mesmo com o slot antigo preenchido");
    PRESS(11); ctl_poll();   /* desliga de novo */
    ctl_control_event(SMK37_BUTTON, 9, 1);
    CHECK(usb_n == 6 && usb[1] == 64 && usb[4] == 123 && (ctl_led_mask() & (1u << 9)), "CHORD = pânico, LED aceso enquanto apertado");
    ctl_control_event(SMK37_BUTTON, 9, 0);
    CHECK(!(ctl_led_mask() & (1u << 9)), "LED CHORD apaga ao soltar");
    clear(); PRESS(10);
    CHECK(usb_n == 0 && (ctl_led_mask() & (1u << 10)), "GLOBAL abre o menu sem mandar MIDI");
    PRESS(10);
    CHECK(!(ctl_led_mask() & (1u << 10)), "GLOBAL fecha o menu");
    { uint8_t sl = 5; cmd(SMK_CMD_SELECT, &sl, 1); }   /* volta ao slot 5 para os testes de learn */

    /* Learn de tone: SEQ REC + pad 8 -> RQ1 da parte 7 -> resposta DT1 do XPS */
    PRESS(17);
    CHECK(ctl_led_mask() & (1u << 17), "LED SEQ REC armado");
    clear(); ctl_control_event(SMK37_PAD, 7, 100); ctl_control_event(SMK37_PAD, 7, 0);
    { const uint8_t rq[] = { 0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x11, 0x01, 0x00, 0x07, 0x00, 0x00, 0x00, 0x00, 0x50, 0x28, 0xF7 };
      CHECK(usb_n == sizeof rq && !memcmp(usb, rq, sizeof rq), "RQ1 da parte 7 (checksum 0x28)"); }
    { uint8_t dt[13 + 0x50] = { 0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x12, 0x01, 0x00, 0x07, 0x00 };
      dt[11 + 2] = 71; dt[11 + 3] = 72; dt[11 + 4] = 30; dt[11 + 0x4D] = 6; dt[sizeof dt - 1] = 0xF7;
      CHECK(ctl_sysex(dt, sizeof dt) == 1, "resposta do XPS aceita");
      ctl_poll(); }
    CHECK(!(ctl_led_mask() & (1u << 17)), "learn desarma depois de gravar");
    { const uint8_t *fs = flash + (CTL_FIRST_SECTOR + 5) * 4096 + SMK_SLOTS_OFFSET + (SMK_IDX_PAD + 7) * SMK_SLOT_SIZE;
      CHECK(smk_preset_check(flash + (CTL_FIRST_SECTOR + 5) * 4096, SMK_PRESET_SIZE) == SMK_ERR_OK, "preset salvo íntegro");
      CHECK(fs[SMK_S_KIND] == SMK_KIND_PROGRAM && fs[SMK_S_CH] == SMK_CH_KEY && fs[SMK_S_PARAM] == 30 &&
            fs[SMK_S_BANK_MSB] == 71 && fs[SMK_S_BANK_LSB] == 72, "tone da parte 7 gravado no pad 8 do slot 5"); }
    { int lit = 0, white = 0;
      for (unsigned t = 0; t < 8; ++t) { now_ms += 125; uint32_t c = ctl_pad_color(7); lit |= c != 0; white |= c == 0x646464; }
      CHECK(lit && white, "pad pisca em branco");
      now_ms += 2000;
      CHECK(ctl_pad_color(7) == 0x640C0C, "depois volta à cor do pad (Saw Lead 5, vermelho, brilho limitado)"); }
    clear(); ctl_control_event(SMK37_PAD, 7, 100); ctl_control_event(SMK37_PAD, 7, 0);
    CHECK(usb_n == 8 && usb[2] == 71 && usb[5] == 72 && usb[6] == 0xC6 && usb[7] == 30, "pad 8 agora troca o tone");
    { struct ctl_view lv; ctl_view_get(&lv);
      CHECK(!strcmp(lv.tone, "C0671") && lv.tone_pad == 8 && lv.tone_msb == 71 && lv.tone_lsb == 72 && lv.tone_pc == 30,
            "tela: tone do learn sem nome mostra código, pad e msb/lsb/pc"); }

    /* Tone do banco A (só no XPS-60): MSB 71, LSB 64 */
    PRESS(17);
    ctl_control_event(SMK37_PAD, 7, 100); ctl_control_event(SMK37_PAD, 7, 0);
    { uint8_t dt[13 + 0x50] = { 0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x12, 0x01, 0x00, 0x07, 0x00 }; struct ctl_view lv;
      dt[11 + 2] = 71; dt[11 + 3] = 64; dt[11 + 4] = 25; dt[sizeof dt - 1] = 0xF7;
      CHECK(ctl_sysex(dt, sizeof dt) == 1, "XPS-60: resposta aceita");
      ctl_poll(); ctl_view_get(&lv);
      CHECK(!strcmp(lv.tone, "A0026"), "XPS-60: código do banco A na tela"); now_ms += 2000; }

    /* XPS não responde e nada foi visto: pisca vermelho, nada é gravado */
    PRESS(17);
    clear(); ctl_control_event(SMK37_PAD, 8, 100); ctl_control_event(SMK37_PAD, 8, 0);
    now_ms += 900; ctl_poll();
    { int red = 0; for (unsigned t = 0; t < 8; ++t) { now_ms += 125; red |= ctl_pad_color(8) == 0x640000; }
      CHECK(red, "sem resposta: pisca vermelho"); }
    CHECK(!(ctl_led_mask() & (1u << 17)), "desarmou no timeout");

    /* Sem resposta, mas o XPS tinha anunciado um PC: usa o anunciado */
    { uint8_t b0[] = { 0xB6, 0, 87 }, b1[] = { 0xB6, 32, 64 }, pc[] = { 0xC6, 5 };
      ctl_midi_in(FM1_MIDI_USB, b0, 3); ctl_midi_in(FM1_MIDI_USB, b1, 3); ctl_midi_in(FM1_MIDI_USB, pc, 2); }
    PRESS(17);
    ctl_control_event(SMK37_PAD, 8, 100); ctl_control_event(SMK37_PAD, 8, 0);
    now_ms += 900; ctl_poll();
    { const uint8_t *fs = flash + (CTL_FIRST_SECTOR + 5) * 4096 + SMK_SLOTS_OFFSET + (SMK_IDX_PAD + 8) * SMK_SLOT_SIZE;
      CHECK(fs[SMK_S_KIND] == SMK_KIND_PROGRAM && fs[SMK_S_PARAM] == 5 && fs[SMK_S_BANK_MSB] == 87, "fallback pelo PC anunciado"); }
    now_ms += 2000;

    /* LEARN: eventos de knob, tecla e botão */
    { uint8_t on = 1; clear(); cmd(SMK_CMD_LEARN, &on, 1); }
    clear(); ctl_control_event(SMK37_ENCODER, 4, 3);
    CHECK(usb_n == 3 + 8 && usb[3] == 0xF0 && usb[7] == SMK_CMD_EVENT && usb[8] == SMK_IDX_KNOB + 4 && usb[9] == usb[2], "EVENT knob (banco 1, K5)");
    clear(); ctl_control_event(SMK37_KEY, 2, 90);
    CHECK(usb[3 + 4] == SMK_CMD_EVENT && usb[3 + 5] == SMK_EVENT_KEY && usb[3 + 6] == 2, "EVENT tecla");
    clear(); ctl_control_event(SMK37_BUTTON, 9, 1);
    CHECK(usb[4] == SMK_CMD_EVENT && usb[5] == SMK_EVENT_BUTTON_BASE + 9 && usb[6] == 127, "EVENT botão");
    ctl_control_event(SMK37_BUTTON, 9, 0);
    { uint8_t off = 0; cmd(SMK_CMD_LEARN, &off, 1); }
    ctl_control_event(SMK37_KEY, 2, 0);

    /* Resposta com porta cheia é reenviada no próximo poll */
    usb_full = 1;
    clear(); cmd(SMK_CMD_IDENTIFY, 0, 0);
    CHECK(usb_n == 0, "porta cheia");
    ctl_poll();
    CHECK(usb_n == 13, "reenvio");

    /* Sem groovebox: PATCH segurado não muda nada */
    ctl_control_event(SMK37_BUTTON, 12, 1);
    now_ms += 3000; ctl_poll();
    ctl_control_event(SMK37_BUTTON, 12, 0);
    CHECK(ctl_active() && ctl_control_event(SMK37_KEY, 0, 100) == 1, "sempre controlador");
    ctl_control_event(SMK37_KEY, 0, 0);

    /* Tela: nome do tone, código, ação e bancos */
    { static uint8_t v6[SMK_PRESET_SIZE];
      memcpy(v6, smk_default_preset, sizeof v6); v6[SMK_P_FLAGS] = 0; smk_preset_seal(v6);
      write_preset(1, v6, 1); uint8_t sl = 1; cmd(SMK_CMD_SELECT, &sl, 1); }
    struct ctl_view v;
    ctl_view_get(&v);
    CHECK(!strcmp(v.preset, "Roland XPS") && v.slot == 1, "tela: preset");
    ctl_control_event(SMK37_PAD, 2, 100); ctl_control_event(SMK37_PAD, 2, 0);
    ctl_view_get(&v);
    CHECK(!strcmp(v.tone, "S-Saw Pluck Comp") && !strcmp(v.tone_id, "B0183") && v.tone_part == 7, "tela: tone do pad 3");
    CHECK(v.tone_pad == 3 && v.tone_bank == 1 && v.tone_msb == 71 && v.tone_lsb == 66 && v.tone_pc == 54, "tela: pad e msb/lsb/pc");
    { uint32_t sel = ctl_pad_color(2), other = ctl_pad_color(0);
      CHECK(sel == 0x00643E && other == 0x00071F && ctl_pad_color(15) == 0, "LED: pad do tone ativo forte, outros fracos, vazio apagado"); }
    ctl_control_event(SMK37_ENCODER, 0, 3);
    ctl_view_get(&v);
    CHECK(!strcmp(v.action, "CUTOFF P7") && v.value == 67, "tela: knob cutoff");
    ctl_control_event(SMK37_BUTTON, 1, 1); ctl_control_event(SMK37_BUTTON, 1, 0);
    ctl_control_event(SMK37_FADER, 2, 100);
    ctl_view_get(&v);
    CHECK(!strcmp(v.action, "DELAY GERAL") && v.value == 100 && v.fader_bank == 1, "tela: delay geral no F3 b2");
    PRESS(13);
    ctl_view_get(&v);
    CHECK(v.sustain && !strcmp(v.action, "SUSTAIN ON"), "tela: sustain");
    PRESS(13); PRESS(1);
    { uint32_t before = v.version; PRESS(5); ctl_view_get(&v);
      CHECK(v.octave == 1 && v.version != before && !strcmp(v.action, "OITAVA +1"), "tela: oitava"); PRESS(4); }

    /* Menu GLOBAL (preset no slot 1): canal das teclas, velocity fixa, salva ao fechar */
    PRESS(10);
    ctl_view_get(&v);
    CHECK(v.global && v.gsel == 0 && v.gval[CTL_G_KEYCH] == 6 && (ctl_led_mask() & (1u << 10)), "global: abre no canal 7");
    clear(); ctl_control_event(SMK37_ENCODER, 3, -2);
    CHECK(usb_n == 3 && usb[0] == 0xB6 && usb[1] == 64 && usb[2] == 0, "global: trocar o canal das teclas só solta o sustain do antigo");
    clear(); ctl_control_event(SMK37_KEY, 0, 90); ctl_control_event(SMK37_KEY, 0, 0);
    CHECK(usb_n >= 3 && usb[0] == 0x94, "global: teclas já tocam no canal 5");
    PRESS(3); ctl_control_event(SMK37_ENCODER, 0, 5);           /* curva: satura em FIXA */
    PRESS(3); ctl_control_event(SMK37_ENCODER, 0, -40);         /* vel fixa 100 -> 60 */
    PRESS(2); PRESS(2); PRESS(2); PRESS(3);                     /* 2 -> 1 -> 0 -> 4 (dá a volta) -> 0 */
    ctl_view_get(&v);
    CHECK(v.gsel == 0 && v.gval[CTL_G_CURVE] == SMK_VEL_FIXED && v.gval[CTL_G_VFIX] == 60, "global: navegação e valores");
    clear(); ctl_control_event(SMK37_KEY, 0, 127);
    CHECK(usb_n >= 3 && usb[2] == 60, "global: velocity fixa 60");
    ctl_control_event(SMK37_KEY, 0, 0);
    PRESS(10); ctl_poll();
    ctl_view_get(&v);
    { const uint8_t *fp = flash + (CTL_FIRST_SECTOR + 1) * 4096;
      CHECK(!v.global && !strcmp(v.action, "CONFIG SALVA") && smk_preset_check(fp, SMK_PRESET_SIZE) == SMK_ERR_OK &&
            gcfg()[0] == 4 && gcfg()[1] == SMK_VEL_FIXED && gcfg()[2] == 60, "global: salvo no aparelho"); }
    /* Pads e knobs seguem o canal escolhido no GLOBAL; o banco 2 dos knobs é por parte e não muda */
    clear(); ctl_control_event(SMK37_PAD, 2, 100); ctl_control_event(SMK37_PAD, 2, 0);
    ctl_view_get(&v);
    CHECK(usb_n == 8 && usb[0] == 0xB4 && usb[3] == 0xB4 && usb[6] == 0xC4 && v.tone_part == 5, "canal: pad segue as teclas (tela: parte 5)");
    clear(); ctl_control_event(SMK37_ENCODER, 1, 1);
    CHECK(usb_n == 3 && usb[0] == 0xB4 && usb[1] == 71, "canal: knob segue as teclas");
    PRESS(0); clear(); ctl_control_event(SMK37_ENCODER, 2, 1);
    CHECK(usb_n == 3 && usb[0] == 0xB6 && usb[1] == 93, "canal: knob 3 do banco 2 continua na parte 7");
    PRESS(0);
    clear(); ctl_control_event(SMK37_BUTTON, 9, 1); ctl_control_event(SMK37_BUTTON, 9, 0);
    CHECK(usb_n == 6 && usb[0] == 0xB4 && usb[3] == 0xB4 && usb[4] == 123, "canal: pânico segue as teclas");
    /* sustain travado no canal 5: trocar de canal solta no 5 antes de ir para o 6 */
    clear(); PRESS(13);
    CHECK(usb_n == 3 && usb[0] == 0xB4 && usb[1] == 64 && usb[2] == 127, "canal: sustain segue as teclas");
    PRESS(10); clear(); ctl_control_event(SMK37_ENCODER, 0, 1);
    CHECK(usb_n == 3 && usb[0] == 0xB4 && usb[1] == 64 && usb[2] == 0 && !(ctl_led_mask() & (1u << 13)), "canal: trocar solta o sustain do canal antigo");
    ctl_control_event(SMK37_ENCODER, 0, -1); PRESS(10); ctl_poll();
    clear(); PRESS(14);
    CHECK(usb_n == 3 && usb[0] == 0xB4 && usb[1] == 65, "canal: portamento segue as teclas");
    PRESS(14);
    /* Preset da 0.9.2 (sem a flag) com as teclas já no canal 5 e os pads/knobs presos no 7 */
    { static uint8_t o[SMK_PRESET_SIZE]; const uint8_t live = 6, back = 1;
      uint8_t *pad = o + SMK_SLOTS_OFFSET + SMK_IDX_PAD * SMK_SLOT_SIZE + SMK_S_CH, *knob = o + SMK_SLOTS_OFFSET + SMK_S_CH;
      memcpy(o, smk_default_preset, sizeof o);
      o[SMK_P_FLAGS] = 0; o[SMK_P_KEY_CH] = 4;
      for (unsigned i = 0; i < 32; ++i) pad[i * SMK_SLOT_SIZE] = 6;
      for (unsigned i = 0; i < 8; ++i) knob[i * SMK_SLOT_SIZE] = 6;
      for (unsigned i = 0; i < SMK_COUNT_BUTTON; ++i) o[SMK_SLOTS_OFFSET + (SMK_IDX_BUTTON + i) * SMK_SLOT_SIZE + SMK_S_CH] = 6;
      pad[3 * SMK_SLOT_SIZE] = 9;                                       /* bateria, de propósito em outro canal */
      smk_preset_seal(o); write_preset(live, o, 0);
      clear(); ctl_control_event(SMK37_PAD, 2, 100); ctl_control_event(SMK37_PAD, 2, 0);
      CHECK(usb_n == 8 && usb[6] == 0xC4, "migração: pad do canal 7 segue as teclas");
      clear(); ctl_control_event(SMK37_PAD, 3, 100); ctl_control_event(SMK37_PAD, 3, 0);
      CHECK(usb_n && (usb[0] & 0x0F) == 9, "migração: pad em outro canal não muda");
      clear(); ctl_control_event(SMK37_ENCODER, 0, 1);
      CHECK(usb_n == 3 && usb[0] == 0xB4, "migração: knob segue as teclas");
      clear(); PRESS(13);
      CHECK(usb_n == 3 && usb[0] == 0xB4, "migração: botão segue as teclas");
      o[SMK_P_FLAGS] = SMK_PFLAG_CH_FOLLOW; smk_preset_seal(o); write_preset(live, o, 0);
      clear(); ctl_control_event(SMK37_ENCODER, 0, 1);
      CHECK(usb_n == 3 && usb[0] == 0xB6, "canal fixo escolhido no editor é respeitado");
      clear(); cmd(SMK_CMD_SELECT, &back, 1); }
    PRESS(10); PRESS(10);
    ctl_view_get(&v);
    CHECK(!strcmp(v.action, "CONFIG SEM MUDANCA"), "global: fechar sem mudar não grava");

    /* Arpejador (slot 1: canal das teclas 5, velocity fixa 60, oitava 0). Clock do XPS: 6 pulsos = 1/16 */
    { static const uint8_t f8 = 0xF8;
#define CLOCK(k) do { for (int c_ = 0; c_ < (k); ++c_) { now_ms += 21; ctl_midi_in(FM1_MIDI_USB, &f8, 1); } ctl_poll(); } while (0)
      CLOCK(4);
      PRESS(6);
      CHECK((ctl_led_mask() & (1u << 6)) && !strcmp((ctl_view_get(&v), v.action), "ARP ON") && v.arp_on, "arp: liga no ARP");
      clear();
      ctl_control_event(SMK37_KEY, 4, 100); ctl_control_event(SMK37_KEY, 0, 100);
      CHECK(usb_n == 0, "arp: teclas não tocam direto");
      ctl_poll();
      CHECK(usb_n == 3 && usb[0] == 0x94 && usb[1] == 48 && usb[2] == 60, "arp: primeira nota na hora (UP: a mais grave)");
      clear(); CLOCK(6);
      CHECK(usb_n == 6 && usb[0] == 0x84 && usb[1] == 48 && usb[3] == 0x94 && usb[4] == 52, "arp: UP, depois a mais aguda");
      ctl_view_get(&v);
      CHECK(v.clock_ext && v.bpm >= 117 && v.bpm <= 121, "arp: BPM do clock do XPS (~119)");
      clear(); now_ms += 100; ctl_poll();
      CHECK(usb_n == 3 && usb[0] == 0x84 && usb[1] == 52, "arp: gate fecha a nota antes do próximo passo");
      clear(); CLOCK(6);
      CHECK(usb_n == 3 && usb[1] == 48, "arp: volta para a primeira (C)");
      clear(); ctl_control_event(SMK37_KEY, 4, 0); ctl_control_event(SMK37_KEY, 0, 0); ctl_poll();
      CHECK(usb_n == 3 && usb[0] == 0x84 && usb[1] == 48, "arp: soltar tudo para");
      clear(); CLOCK(12);
      CHECK(usb_n == 0, "arp: parado sem teclas");
      /* hold: SHIFT + ARP; acorde continua depois de soltar; acorde novo troca */
      ctl_control_event(SMK37_BUTTON, 0, 1); PRESS(6); ctl_control_event(SMK37_BUTTON, 0, 0);
      ctl_view_get(&v);
      CHECK(v.arp_hold && v.arp_on && v.knob_bank == 0, "arp: SHIFT+ARP liga hold sem trocar banco");
      ctl_control_event(SMK37_KEY, 7, 100); ctl_control_event(SMK37_KEY, 7, 0); ctl_poll();
      clear(); CLOCK(6);
      CHECK(usb_n >= 3 && usb[usb_n - 2] == 55, "arp: hold segura a nota");
      ctl_control_event(SMK37_KEY, 2, 100); ctl_control_event(SMK37_KEY, 2, 0); ctl_poll();
      clear(); CLOCK(6);
      CHECK(usb_n >= 3 && usb[usb_n - 2] == 50, "arp: acorde novo troca o do hold");
      /* sem clock: segue no último tempo medido */
      clear(); now_ms += 600; ctl_poll(); clear();
      for (int i = 0; i < 30; ++i) { now_ms += 5; ctl_poll(); }
      CHECK(usb_n >= 3 && usb[usb_n - 2] == 50, "arp: sem clock continua no tempo interno");
      ctl_view_get(&v);
      CHECK(!v.clock_ext, "arp: tela mostra clock interno");
      /* menu: modo DOWN e 1/8 (12 pulsos) */
      PRESS(10);
      for (int i = 0; i < 5; ++i) PRESS(3);
      ctl_control_event(SMK37_ENCODER, 0, 1);                       /* ARP MODO: UP -> DOWN */
      PRESS(3); ctl_control_event(SMK37_ENCODER, 0, -2);            /* ARP NOTA: 1/16 -> 1/8 */
      ctl_view_get(&v);
      CHECK(v.gsel == CTL_G_ARP_DIV && v.arp_mode == 1 && v.arp_div == 1, "arp: menu muda modo e nota");
      PRESS(10); ctl_poll();
      CHECK(gcfg()[SMK_P_ARP_MODE - SMK_GLOBALS_HDR] == 1 && gcfg()[SMK_P_ARP_DIV - SMK_GLOBALS_HDR] == 4, "arp: config salva no aparelho (1/8 = byte 4)");
      ctl_control_event(SMK37_KEY, 0, 100); ctl_control_event(SMK37_KEY, 4, 100); ctl_poll();
      clear(); CLOCK(6);
      CHECK(usb_n == 0 || usb[0] == 0x84, "arp: 1/8 não toca em 6 pulsos");
      clear(); CLOCK(6);
      CHECK(usb_n >= 3 && usb[usb_n - 2] == 48, "arp: DOWN, segunda nota é a mais grave");
      clear(); PRESS(6);
      CHECK(!(ctl_led_mask() & (1u << 6)) && usb_n == 3 && usb[0] == 0x84, "arp: desliga e solta a nota");
      clear(); ctl_control_event(SMK37_KEY, 0, 0); ctl_control_event(SMK37_KEY, 4, 0);
      CHECK(usb_n == 0, "arp: soltar teclas do arp não manda nota solta");
      ctl_control_event(SMK37_BUTTON, 0, 1); PRESS(6); ctl_control_event(SMK37_BUTTON, 0, 0);   /* hold off */
      clear(); ctl_control_event(SMK37_KEY, 0, 100);
      CHECK(usb_n == 3 && usb[0] == 0x94 && usb[1] == 48, "arp: desligado, teclas voltam a tocar direto");
      ctl_control_event(SMK37_KEY, 0, 0);
#undef CLOCK
    }
    /* Clock com tremor, poll a cada 1 ms. 0: atraso até 6 ms e buraco de 30 ms a cada 50 pulsos (chegam colados).
     * 1 (XPS ocupado): também some 1 pulso a cada 37 e o buraco é de 60 ms. */
    { static const uint8_t f8 = 0xF8;
      static const uint16_t bpms[] = { 60, 97, 120, 121, 174, 240 };
      now_ms += 3000; ctl_poll();
      if (!(ctl_view_get(&v), v.arp_on)) PRESS(6);
      ctl_control_event(SMK37_KEY, 0, 100); ctl_poll();
      for (unsigned sc = 0; sc < 2; ++sc) for (unsigned b = 0; b < sizeof bpms / sizeof *bpms; ++b) {
          uint32_t rnd = 12345, t0 = now_ms, k = 0, last = 0, changes = 0, gmin = ~0u, gmax = 0, ons = 0, hold = 0;
          double tick = 2500.0 / bpms[b], next = 0; uint16_t shown = 0;
          double start = 6000;                                     /* 6 s para prender no andamento novo */
          while (now_ms - t0 < 40000) {
              ++now_ms;
              while (now_ms >= t0 + next && now_ms >= hold) {
                  if (!sc || k % 37) ctl_midi_in(FM1_MIDI_USB, &f8, 1);
                  ++k;
                  rnd = rnd * 1103515245u + 12345u;
                  next = k * tick + (rnd >> 16) % 7;
                  if (k % 50 == 0) hold = now_ms + (sc ? 60 : 30);
              }
              clear(); ctl_poll(); ctl_view_get(&v);
              if (now_ms - t0 < start) { shown = v.bpm; last = 0; continue; }
              if (v.bpm != shown) { ++changes; shown = v.bpm; }
              for (size_t i = 0; i + 2 < usb_n; i += 3) if ((usb[i] & 0xF0) == 0x90) {
                  if (last) { uint32_t g = now_ms - last; if (g < gmin) gmin = g; if (g > gmax) gmax = g; ++ons; }
                  last = now_ms;
              }
          }
          double step = tick * 12;                                 /* 1/8, do menu acima */
          printf("clock %s %u BPM: tela %u, %u mudancas, passo %.1f ms, medido %u..%u\n", sc ? "com perdas" : "com tremor", bpms[b], shown, changes, step, gmin, gmax);
          /* Limite conhecido: a 240 BPM o buraco de 60 ms são 6 pulsos; com perdas junto, só se exige não perder a conta. */
          if (!sc || bpms[b] < 240) {
          /* Acima de 200 BPM o número pode oscilar 1 de vez em quando; os passos continuam regulares. */
          CHECK(bpms[b] > 200 ? shown + 1 >= bpms[b] && shown <= bpms[b] + 1 && changes <= 6 : shown == bpms[b] && !changes, "clock: BPM parado na tela apesar do tremor");
          CHECK(gmin + 4 >= step && gmax <= step + 4, "clock: passos do arp regulares apesar do tremor");
          }
          CHECK(ons + 2 >= 34000 / step && ons <= 34000 / step + 2, "clock: arp não ganha nem perde passos");
      }
      /* Andamento mudado no XPS no meio do arpejo: a tela acompanha em até 4 s */
      { static const uint16_t to[] = { 120, 122, 128, 140, 100, 180, 60, 120 };
        uint32_t pulses = 0, ons = 0;
        for (unsigned b = 0; b < sizeof to / sizeof *to; ++b) {
            uint32_t t0 = now_ms, ok = 0; double next = 0;
            while (now_ms - t0 < 6000) {
                ++now_ms;
                while (now_ms >= t0 + next) { ctl_midi_in(FM1_MIDI_USB, &f8, 1); ++pulses; next += 2500.0 / to[b]; }
                clear(); ctl_poll(); ctl_view_get(&v);
                for (size_t i = 0; i + 2 < usb_n; i += 3) ons += (usb[i] & 0xF0) == 0x90;
                if (v.bpm != to[b]) ok = now_ms - t0;
            }
            printf("andamento novo %u: tela certa em %u ms\n", to[b], ok);
            CHECK(ok < 4000, "clock: acompanha mudança de andamento");
        }
        printf("andamentos: %u pulsos, %u passos\n", pulses, ons);
        CHECK(ons + 1 >= pulses / 12 && ons <= pulses / 12 + 1, "clock: continua junto com o XPS depois das mudanças"); }
      ctl_control_event(SMK37_KEY, 0, 0); PRESS(6); ctl_poll(); clear();
    }

    /* Rodas: chegam cruas (0..639). Sem calibração: repouso = 1ª leitura, curso aprendido. */
#define WHEEL(w, raw) do { clear(); ctl_control_event(SMK37_FADER, 4 + (w), (raw)); } while (0)
    WHEEL(0, 300);
    CHECK(usb_n == 0 || (usb[0] & 0xF0) == 0xE0, "rodas: pitch no repouso");
    WHEEL(0, 360);
    CHECK(usb_n == 3 && (usb[0] & 0xF0) == 0xE0 && usb[2] == 127, "rodas: pitch no fim do curso suposto = máximo");
    WHEEL(0, 420); WHEEL(0, 360);
    CHECK(usb_n == 3 && usb[2] > 64 && usb[2] < 127, "rodas: curso aprendido (420 vira o fim)");
    WHEEL(0, 302);
    CHECK(usb_n == 3 && usb[2] == 64 && usb[1] == 0, "rodas: zona morta no centro");
    WHEEL(1, 500); WHEEL(1, 400);
    CHECK(usb_n == 3 && (usb[0] & 0xF0) == 0xB0 && usb[1] == 1 && usb[2] == 127, "rodas: mod invertida é detectada");
    WHEEL(1, 450);
    CHECK(usb_n == 3 && usb[2] > 50 && usb[2] < 75, "rodas: mod no meio");
    WHEEL(1, 500);
    CHECK(usb_n == 3 && usb[2] == 0, "rodas: mod volta a 0 no repouso");
    /* Calibração pelo menu: CALIB RODAS é o último item (< a partir do 1º dá a volta) */
    { static uint8_t before[SMK_PRESET_SIZE];
      const uint8_t *s0 = flash + CTL_FIRST_SECTOR * 4096;
      memcpy(before, s0, sizeof before);
      PRESS(10); PRESS(2); PRESS(2); PRESS(2);                       /* < dá a volta: DUAL CANAL, DUAL, CALIB RODAS */
      ctl_view_get(&v);
      CHECK(v.gsel == CTL_G_CAL && v.gval[CTL_G_CAL] == 0, "calib: item no menu (AUTO)");
      ctl_control_event(SMK37_ENCODER, 0, 1);
      WHEEL(0, 320); WHEEL(1, 40);
      ctl_view_get(&v);
      CHECK(v.cal_state == 1 && v.wraw[0] == 320 && v.wraw[1] == 40 && usb_n == 0, "calib: etapa 1 mostra leitura e não manda MIDI");
      ctl_control_event(SMK37_ENCODER, 0, 1);
      WHEEL(0, 100); WHEEL(0, 560); WHEEL(0, 330); WHEEL(1, 600); WHEEL(1, 45);
      ctl_control_event(SMK37_ENCODER, 0, 1); ctl_poll();
      ctl_view_get(&v);
      CHECK(v.cal_state == 0 && !strcmp(v.action, "RODAS CALIBRADAS") && v.gval[CTL_G_CAL] == 1, "calib: salva");
      CHECK(!memcmp(s0, before, sizeof before), "calib: preset do slot 0 continua igual");
      { const uint32_t *mg = (const uint32_t *)(s0 + 4096 - 16); CHECK(*mg == 0x4C414357u, "calib: registro no fim do setor"); }
      PRESS(10);
      WHEEL(0, 560); CHECK(usb_n == 3 && usb[2] == 127, "calib: pitch máximo no fim calibrado");
      WHEEL(0, 100); CHECK(usb_n == 3 && usb[2] == 0, "calib: pitch mínimo");
      WHEEL(1, 600); CHECK(usb_n == 3 && usb[2] == 127, "calib: mod máxima");
      WHEEL(1, 40);  CHECK(usb_n == 3 && usb[2] == 0, "calib: mod repouso");
      /* sobrevive a gravar o slot 0 e a reiniciar */
      { uint8_t sl = 0; cmd(SMK_CMD_SELECT, &sl, 1); }
      ctl_init(); ctl_poll();
      WHEEL(0, 330); WHEEL(0, 560); CHECK(usb_n == 3 && usb[2] == 127, "calib: carregada no boot");
      /* calibração inválida (curso curto) é recusada */
      PRESS(10); PRESS(2); PRESS(2); PRESS(2); ctl_control_event(SMK37_ENCODER, 0, 1); ctl_control_event(SMK37_ENCODER, 0, 1);
      WHEEL(0, 335); ctl_control_event(SMK37_ENCODER, 0, 1);
      ctl_view_get(&v);
      CHECK(!strcmp(v.action, "CALIBRACAO FALHOU") && v.gval[CTL_G_CAL] == 1, "calib: curso curto recusado, mantém a anterior");
      ctl_control_event(SMK37_ENCODER, 0, 1); PRESS(10);
      ctl_view_get(&v);
      CHECK(v.cal_state == 0 && !strcmp(v.action, "CALIB CANCELADA") && v.global, "calib: GLOBAL cancela e fica no menu");
      PRESS(10); }
#undef WHEEL

    /* ---- Bluetooth ---- */
    { struct ctl_view b;
      uint8_t s0[SMK_PRESET_SIZE]; memcpy(s0, flash + CTL_FIRST_SECTOR * 4096, sizeof s0);
      ctl_view_get(&b);
      CHECK(b.bt == 0 && bt_last == 0 && ctl_bt_features() == 0, "bt: desligado por padrão");
      bt_busy = 2; PRESS(11); ctl_poll();
      CHECK(bt_last == 0, "bt: rádio ocupado, ainda não aplicou");
      ctl_poll(); ctl_poll();
      CHECK(bt_last == FM1_BT_MIDI && ctl_bt_features() == FM1_BT_MIDI, "bt: tenta de novo e liga só o MIDI");
      { int on = 0, off = 0; for (int i = 0; i < 10; ++i) { now_ms += 200; if (ctl_led_mask() & (1u << 11)) ++on; else ++off; }
        CHECK(on && off, "bt: LED pisca esperando"); }
      clear(); ctl_control_event(SMK37_KEY, 0, 100); ctl_control_event(SMK37_KEY, 0, 0);
      CHECK(usb_n == 6 && ble_n == 0, "bt: sem conexão só sai na USB");
      ble_link = 2; now_ms += 300; ctl_poll(); ctl_view_get(&b);
      CHECK(b.bt == (CTL_BT_ON | CTL_BT_LINK) && !strcmp(b.action, "BT CONECTADO"), "bt: conectado, porta MIDI ainda fechada");
      { int off = 0; for (int i = 0; i < 10; ++i) { now_ms += 200; off += !(ctl_led_mask() & (1u << 11)); } CHECK(!off, "bt: LED fixo assim que conecta"); }
      ble_link = 1; now_ms += 300; ctl_poll(); ctl_view_get(&b);
      CHECK(b.bt == (CTL_BT_ON | CTL_BT_LINK | CTL_BT_MIDI) && !strcmp(b.action, "BT MIDI PRONTO"), "bt: conexão na tela");
      { int off = 0; for (int i = 0; i < 10; ++i) { now_ms += 200; off += !(ctl_led_mask() & (1u << 11)); } CHECK(!off, "bt: LED fixo conectado"); }
      clear(); ctl_control_event(SMK37_KEY, 0, 100); ctl_control_event(SMK37_KEY, 0, 0);
      CHECK(usb_n == 6 && ble_n == 6 && !memcmp(usb, ble, 6), "bt: mesma saída na USB e no Bluetooth");
      clear(); ctl_control_event(SMK37_KEY, 0, 100); ble_full = 1; ctl_control_event(SMK37_KEY, 0, 0); ctl_poll();
      CHECK(usb_n == 6 && ble_n == 6 && (ble[3] & 0xF0) == 0xB0 && ble[4] == 123, "bt: note off perdido vira All Notes Off");
      clear(); in_port = FM1_MIDI_BLE; cmd(SMK_CMD_IDENTIFY, 0, 0); in_port = FM1_MIDI_USB;
      CHECK(usb_n == 0 && ble_n == 13, "bt: responde por onde o pedido veio");
      { static const uint8_t f8 = 0xF8; uint16_t bpm;
        for (int i = 0; i < 60; ++i) { now_ms += 20; ctl_midi_in(FM1_MIDI_USB, &f8, 1); ctl_poll(); }
        ctl_view_get(&b); bpm = b.bpm; CHECK(bpm == 125, "bt: BPM do XPS medido");
        for (int i = 0; i < 20; ++i) { now_ms += 8; ctl_midi_in(FM1_MIDI_BLE, &f8, 1); ctl_poll(); }
        ctl_view_get(&b); CHECK(b.bpm == bpm, "bt: clock do XPS tem prioridade"); }
      ctl_control_event(SMK37_BUTTON, 0, 1); PRESS(11); ctl_control_event(SMK37_BUTTON, 0, 0); ctl_poll();
      CHECK(forgets == 1 && ctl_bt_features() == FM1_BT_MIDI, "bt: SHIFT+BT apaga pareamentos sem desligar");
      ble_link = 0; now_ms += 300; ctl_poll(); ctl_view_get(&b);
      CHECK(b.bt == CTL_BT_ON && !strcmp(b.action, "BT DESCONECTADO"), "bt: desconexão na tela");
      PRESS(11); ctl_poll(); now_ms += 300; ctl_poll(); ctl_view_get(&b);
      CHECK(bt_last == 0 && b.bt == 0 && !(ctl_led_mask() & (1u << 11)) && !strcmp(b.action, "BLUETOOTH OFF"), "bt: desliga");
      /* menu: BT AO LIGAR vem antes da calibração e dos 2 itens do dual */
      PRESS(10); PRESS(2); PRESS(2); PRESS(2); PRESS(2); ctl_view_get(&b);
      CHECK(b.gsel == CTL_G_BT && b.gval[CTL_G_BT] == 0, "bt: item no menu, OFF");
      ctl_control_event(SMK37_ENCODER, 0, 1); PRESS(10); ctl_poll(); ctl_view_get(&b);
      CHECK(!strcmp(b.action, "CONFIG SALVA") && b.gval[CTL_G_BT] == 1 && bt_last == 0, "bt: salva sem ligar agora");
      CHECK(!memcmp(s0, flash + CTL_FIRST_SECTOR * 4096, sizeof s0), "bt: preset do slot 0 intacto");
      ctl_init(); ctl_poll(); ctl_view_get(&b);
      CHECK(bt_last == FM1_BT_MIDI && b.gval[CTL_G_BT] == 1 && b.gval[CTL_G_CAL] == 1, "bt: liga no boot; calibração preservada");
      memcpy(p, smk_default_preset, sizeof p); p[SMK_P_FLAGS] = 0; smk_preset_seal(p);
      write_preset(0, p, 1); ctl_init(); ctl_poll(); ctl_view_get(&b);
      CHECK(bt_last == FM1_BT_MIDI && b.gval[CTL_G_CAL] == 1, "bt: ajuste sobrevive a gravar o slot 0");
      PRESS(10); PRESS(2); PRESS(2); PRESS(2); PRESS(2); ctl_control_event(SMK37_ENCODER, 0, -1); PRESS(10); ctl_poll();
      ctl_init(); ctl_poll();
      CHECK(bt_last == 0, "bt: OFF no menu, boot desligado");
    }

    /* Pedal: menu, calibração, sustain do XPS, antieco, pânico, troca de preset e tela */
    { struct ctl_view b; const uint8_t s1 = 1, s0n = 0;
      static uint8_t q[SMK_PRESET_SIZE];
      const uint8_t *fs = gcfg() + SMK_GLOBALS_HDR_LEN;
      memcpy(q, smk_default_preset, sizeof q);
      write_preset(0, q, 1); write_preset(1, q, 1); set_globals(q, 1); cmd(SMK_CMD_SELECT, &s1, 1);
#define PEDAL(x) ctl_control_event(SMK37_PEDAL, 0, x)
#define KNOB(d) ctl_control_event(SMK37_ENCODER, 0, d)
#define XSUS(ch, val) do { const uint8_t x_[3] = { 0xB0 | (ch), 64, val }; ctl_midi_in(FM1_MIDI_USB, x_, 3); ctl_poll(); } while (0)
      PEDAL(0); now_ms += 100;
      clear(); XSUS(4, 127);
      CHECK(usb_n == 0, "pedal: SUS DO XPS desligado ignora o CC64");
      PRESS(10); for (int i = 0; i < CTL_G_PED_MODE; ++i) PRESS(3);
      ctl_view_get(&b); CHECK(b.gsel == CTL_G_PED_MODE && b.gval[CTL_G_PED_MODE] == CTL_PEDAL_SUS && b.gval[CTL_G_PED_CH] == CTL_PCH_KEYS, "pedal: começa em SUS/TECLAS");
      PRESS(3); PEDAL(127); clear(); KNOB(1);                             /* canal ALL com o pedal pisado */
      CHECK(usb_n == 3 && usb[0] == 0xB6 && usb[1] == 64 && usb[2] == 0, "pedal: trocar canal solta no antigo");
      PEDAL(0); clear(); PEDAL(127);
      CHECK(usb_msgs == 8 && usb[0] == 0xB0 && usb[18] == 0xB6 && usb[21] == 0xB9 && usb[23] == 127, "pedal: ALL manda 8 mensagens");
      ctl_view_get(&b); CHECK(b.sustain && !strcmp(b.action, "SUSTAIN ON SMK") && b.gval[CTL_G_PED_CH] == CTL_PCH_ALL, "pedal: tela SUS SMK");
      PEDAL(0); PRESS(3); clear(); KNOB(5); ctl_view_get(&b);
      CHECK(usb_n == 0 && b.gval[CTL_G_PED_CC] == 64, "pedal: CC não muda em SUS");
      PRESS(2); PRESS(2); KNOB(1); PRESS(3); PRESS(3); ctl_view_get(&b);
      CHECK(b.gval[CTL_G_PED_MODE] == CTL_PEDAL_EXP && b.gval[CTL_G_PED_CC] == 11, "pedal: EXP começa no CC11");
      KNOB(21); ctl_view_get(&b); CHECK(b.gval[CTL_G_PED_CC] == 33, "pedal: pula o CC32");
      KNOB(-1); ctl_view_get(&b); CHECK(b.gval[CTL_G_PED_CC] == 31, "pedal: pula o CC32 para trás");
      KNOB(32); ctl_view_get(&b); CHECK(b.gval[CTL_G_PED_CC] == 63, "pedal: CC63");
      KNOB(1); ctl_view_get(&b); CHECK(b.gval[CTL_G_PED_CC] == 65, "pedal: pula o CC64");
      KNOB(-100); ctl_view_get(&b); CHECK(b.gval[CTL_G_PED_CC] == 1, "pedal: CC mínimo 1");
      KNOB(10);
      /* calibração: curso 20..100 */
      PRESS(3); PRESS(3); now_ms += 1000; PEDAL(20); KNOB(1); KNOB(1); ctl_view_get(&b);
      CHECK(b.cal_state == CTL_CAL_PEDAL, "calib: o mesmo giro não termina");
      clear(); PEDAL(100); PEDAL(20); ctl_view_get(&b);
      CHECK(usb_n == 0 && b.wraw[0] == 20 && b.wraw[1] == 80, "calib: só mede");
      now_ms += 1000; KNOB(1); KNOB(1); ctl_view_get(&b);
      CHECK(!b.cal_state && b.gval[CTL_G_PED_CAL] == 1 && !strcmp(b.action, "PEDAL CALIBRADO"), "calib: salva e não recomeça no mesmo giro");
      clear(); PEDAL(60); CHECK(usb_msgs == 8 && usb[1] == 11 && usb[2] == 64, "calib: meio do curso = 64");
      ctl_view_get(&b); CHECK(!strcmp(b.action, "EXPR") && b.value == 64, "pedal: tela EXPR");
      now_ms += 1000; KNOB(1); PEDAL(70); now_ms += 1000; KNOB(1); ctl_view_get(&b);
      CHECK(!strcmp(b.action, "CALIB RECUSADA") && b.gval[CTL_G_PED_CAL] == 1, "calib: curso curto é recusado");
      now_ms += 1000; KNOB(1); PRESS(10); ctl_view_get(&b); CHECK(b.global && !b.cal_state, "calib: GLOBAL cancela sem sair");
      clear(); PEDAL(100); CHECK(usb[2] == 127, "calib: recusada mantém os limites");
      /* polaridade espelha a calibração */
      PRESS(2); KNOB(1); clear(); PEDAL(20); CHECK(usb_msgs == 8 && usb[2] == 127, "polaridade: repouso = 127");
      clear(); PEDAL(60); CHECK(usb[2] == 64, "polaridade: meio continua no meio"); KNOB(-1);
      PRESS(3); PRESS(3); KNOB(1); PRESS(10); ctl_poll(); ctl_view_get(&b);
      CHECK(!strcmp(b.action, "CONFIG SALVA") && fs[SMK_S_MODE] == SMK_MODE_ABS && fs[SMK_S_PARAM] == 11 && fs[SMK_S_MIN] == 20 && fs[SMK_S_MAX] == 100 &&
            fs[SMK_S_FLAGS] == SMK_FLAG_SUS_XPS && fs[SMK_S_NSTEPS] == 2 && fs[SMK_S_STEPS] == 0x7F && fs[SMK_S_STEPS + 1] == 2, "pedal: salvo no aparelho");
      /* caso principal: EXP no SMK + sustain do XPS */
      now_ms += 100; clear(); XSUS(6, 127); ctl_view_get(&b);
      CHECK(usb_msgs == 1 && usb[0] == 0xB6 && usb[1] == 64 && usb[2] == 127 && !strcmp(b.action, "SUSTAIN ON XPS") && b.sustain, "xps: sustain só no canal das teclas");
      clear(); XSUS(4, 127); CHECK(usb_n == 0, "xps: repetido não reenvia");
      clear(); PEDAL(90); CHECK(usb_msgs == 8 && usb[1] == 11, "xps: EXP e sustain juntos");
      now_ms += 100; clear(); XSUS(2, 0); CHECK(usb_msgs == 1 && usb[0] == 0xB6 && usb[2] == 0, "xps: solta");
      clear(); XSUS(2, 0); now_ms += 5; XSUS(3, 127);
      CHECK(usb_msgs == 1 && usb[2] == 127, "antieco: valor diferente passa");
      now_ms += 100; XSUS(6, 0); now_ms += 100;
      /* pânico (CHORD) com tudo ligado */
      PRESS(13); XSUS(6, 127); clear(); PRESS(9); ctl_view_get(&b);
      CHECK(!b.sustain && !strcmp(b.action, "PANICO") && !(ctl_led_mask() & (1u << 13)), "pânico: solta pedal, XPS e PARAM");
      { unsigned z = 0, e = 0; for (size_t i = 0; i + 2 < usb_n; i += 3) { if (usb[i + 1] == 64 && !usb[i + 2]) z |= 1u << (usb[i] & 15); if (usb[i + 1] == 11 && usb[i + 2] == 127) e |= 1u << (usb[i] & 15); }
        CHECK(z == SMK_PEDAL_ALL && e == SMK_PEDAL_ALL, "pânico: CC64 = 0 e EXP = 127 nos canais"); }
      now_ms += 100; clear(); XSUS(6, 0); XSUS(6, 127); CHECK(usb_msgs == 1 && usb[2] == 127, "pânico: sustain volta a funcionar");
      /* troca de preset com tudo pisado: solta nos canais do preset antigo */
      PEDAL(50); clear(); cmd(SMK_CMD_SELECT, &s0n, 1);
      { unsigned z = 0, e = 0; for (size_t i = 0; i + 2 < usb_n && usb[i] != 0xF0; i += 3) { if (usb[i + 1] == 64 && !usb[i + 2]) z |= 1u << (usb[i] & 15); if (usb[i + 1] == 11 && usb[i + 2] == 127) e |= 1u << (usb[i] & 15); }
        CHECK(z == SMK_PEDAL_ALL && !e, "troca de preset: solta o sustain sem mandar EXP 127"); }
      clear(); cmd(SMK_CMD_SELECT, &s1, 1);
      { unsigned e = 0; for (size_t i = 0; i + 2 < usb_n && usb[i] != 0xF0; i += 3) if (usb[i + 1] == 11) e |= 1u << (usb[i] & 15);
        CHECK(!e, "troca de preset: EXP não manda nada"); }
      clear(); PEDAL(60); CHECK(usb_msgs == 8 && usb[1] == 11 && usb[2] == 64, "troca de preset: EXP continua funcionando");
      /* antieco: o mesmo CC64 que saiu há até 20 ms é ignorado; depois vale */
      now_ms += 100; PRESS(13); now_ms += 20; XSUS(6, 127); clear(); PRESS(13); CHECK(usb_msgs == 1 && usb[2] == 0, "antieco: eco em 20 ms ignorado");
      now_ms += 100; PRESS(13); now_ms += 21; clear(); XSUS(6, 127); CHECK(usb_n == 0, "sustain do XPS depois de 21 ms vale (parte 7 já estava ligada)");
      clear(); PRESS(13); CHECK(usb_n == 0, "PARAM solto com o XPS segurando: continua");
      now_ms += 100; XSUS(6, 0);
      /* SUS DO XPS liga e desliga no menu mesmo com o pedal do SMK desligado */
      q[SMK_SLOTS_OFFSET + SMK_IDX_PEDAL * SMK_SLOT_SIZE + SMK_S_KIND] = SMK_KIND_OFF; set_globals(q, 0);
      PRESS(10); for (int i = 0; i < CTL_G_PED_XPS; ++i) PRESS(3);
      ctl_view_get(&b); CHECK(b.gsel == CTL_G_PED_XPS && b.gval[CTL_G_PED_MODE] == CTL_PEDAL_OTHER && !b.gval[CTL_G_PED_XPS], "xps: menu com o pedal desligado");
      KNOB(1); ctl_view_get(&b); CHECK(b.gval[CTL_G_PED_XPS] == 1 && b.gval[CTL_G_PED_MODE] == CTL_PEDAL_OTHER, "xps: liga sem mexer no pedal");
      now_ms += 100; clear(); XSUS(2, 127); CHECK(usb_msgs == 1 && usb[0] == 0xB6 && usb[2] == 127, "xps: sustenta as teclas");
      clear(); KNOB(-1); CHECK(usb_msgs == 1 && usb[0] == 0xB6 && usb[2] == 0, "xps: desligar solta");
      now_ms += 100; clear(); XSUS(2, 127); CHECK(usb_n == 0, "xps: desligado ignora");
      PRESS(10); ctl_poll();
      fm1_flash_erase(CTL_FIRST_SECTOR * 4096); write_preset(1, p, 1); }

    /* Configurações do aparelho: valem para todos os presets; learn fica só no preset aberto */
    { static uint8_t a[SMK_PRESET_SIZE], s0[SMK_PRESET_SIZE], s2[SMK_PRESET_SIZE]; struct ctl_view b;
      const uint8_t s_0 = 0, s_2 = 2; uint8_t *sec = flash + CTL_FIRST_SECTOR * 4096;
      const unsigned pad9 = SMK_SLOTS_OFFSET + (SMK_IDX_PAD + 8) * SMK_SLOT_SIZE;
      memcpy(a, smk_default_preset, sizeof a); a[SMK_P_FLAGS] &= (uint8_t)~SMK_PFLAG_BOOT;
      a[SMK_P_KEY_CH] = 2; a[SMK_P_TRANSPOSE] = 5; smk_preset_seal(a); write_preset(2, a, 1);
      a[SMK_P_FLAGS] |= SMK_PFLAG_BOOT; a[SMK_P_KEY_CH] = 6; a[SMK_P_TRANSPOSE] = 0; smk_preset_seal(a); write_preset(0, a, 1);
      for (unsigned i = 1; i < SMK_PRESET_SLOTS; ++i) if (i != 2) fm1_flash_erase((CTL_FIRST_SECTOR + i) * 4096);
      /* vindo da 0.9.6: sem registro. O boot cria a partir do preset que abre, sem apagar nada */
      fm1_flash_erase(CTL_FIRST_SECTOR * 4096); memcpy(sec, a, sizeof a);
      ctl_init(); ctl_poll();
      CHECK(!memcmp(sec, a, sizeof a) && gcfg()[0] == 6 && !memcmp(gcfg() - 4, "GLOB", 4), "globais: 1º boot copia do preset que abre");
      cmd(SMK_CMD_SELECT, &s_2, 1); ctl_view_get(&b);
      CHECK(b.slot == 2 && b.gval[CTL_G_KEYCH] == 6 && b.gval[CTL_G_TRANSP] == 0, "globais: preset 3 não traz os dele");
      memcpy(s0, sec, sizeof s0); memcpy(s2, sec + 2 * 4096, sizeof s2);
      PRESS(10); KNOB(-2); PRESS(3); PRESS(3); PRESS(3); PRESS(3); KNOB(3); PRESS(10); ctl_poll(); ctl_view_get(&b);
      CHECK(!strcmp(b.action, "CONFIG SALVA") && !memcmp(s0, sec, sizeof s0) && !memcmp(s2, sec + 2 * 4096, sizeof s2), "globais: salvar não mexe em nenhum preset");
      cmd(SMK_CMD_SELECT, &s_0, 1); ctl_view_get(&b);
      CHECK(b.gval[CTL_G_KEYCH] == 4 && b.gval[CTL_G_TRANSP] == 3, "globais: valem no outro preset");
      ctl_init(); ctl_poll(); ctl_view_get(&b);
      CHECK(b.gval[CTL_G_KEYCH] == 4 && b.gval[CTL_G_TRANSP] == 3 && b.slot == 0, "globais: valem depois de religar");
      /* troca de preset com o menu aberto não perde a mudança */
      PRESS(10); KNOB(1); cmd(SMK_CMD_SELECT, &s_2, 1); PRESS(10); ctl_poll(); ctl_view_get(&b);
      CHECK(gcfg()[0] == 5 && b.gval[CTL_G_KEYCH] == 5, "globais: trocar de preset com o menu aberto mantém");
      /* learn sem resposta do XPS: usa o último Program Change. Grava no preset 3, não no 1 */
      { const uint8_t m1[3] = { 0xB0, 0, 71 }, m2[3] = { 0xB0, 32, 73 }, m3[2] = { 0xC0, 15 };
        ctl_midi_in(FM1_MIDI_USB, m1, 3); ctl_midi_in(FM1_MIDI_USB, m2, 3); ctl_midi_in(FM1_MIDI_USB, m3, 2); }
      PRESS(17); ctl_control_event(SMK37_PAD, 8, 100); ctl_control_event(SMK37_PAD, 8, 0); now_ms += 900; ctl_poll(); ctl_view_get(&b);
      CHECK(!strcmp(b.action, "TONE SALVO PAD 9") && sec[2 * 4096 + pad9 + SMK_S_BANK_LSB] == 73 && sec[2 * 4096 + pad9 + SMK_S_PARAM] == 15 &&
            !memcmp(s0, sec, sizeof s0), "learn: salvo só no preset aberto");
      cmd(SMK_CMD_SELECT, &s_0, 1); cmd(SMK_CMD_SELECT, &s_2, 1);
      clear(); ctl_control_event(SMK37_PAD, 8, 100); ctl_control_event(SMK37_PAD, 8, 0);
      CHECK(usb_n == 8 && usb[5] == 73 && usb[7] == 15, "learn: continua depois de trocar de preset");
      PRESS(10); KNOB(-1); PRESS(10); ctl_poll(); ctl_init(); ctl_poll(); cmd(SMK_CMD_SELECT, &s_2, 1);
      clear(); ctl_control_event(SMK37_PAD, 8, 100); ctl_control_event(SMK37_PAD, 8, 0);
      CHECK(usb_n == 8 && usb[0] == 0xB4 && usb[5] == 73 && usb[7] == 15, "learn: continua depois do GLOBAL e de religar");
      /* comando GLOBALS: ler, só aplicar, gravar, CRC ruim */
      { uint8_t g[SMK_GLOBALS_SIZE], c; const uint8_t *pl; size_t n;
        clear(); cmd(SMK_CMD_GLOBALS, 0, 0);
        CHECK(!smk_frame_parse(usb, usb_n, &c, &pl, &n) && c == SMK_CMD_GLOBALS && smk_globals_parse(pl, n, g) == SMK_ERR_OK && g[0] == 4 && g[4] == 3, "GLOBALS: lê");
        a[SMK_P_KEY_CH] = 1; clear(); set_globals(a, 0); ctl_view_get(&b);
        CHECK(last_ack(SMK_CMD_GLOBALS) == SMK_ERR_OK && b.gval[CTL_G_KEYCH] == 1 && gcfg()[0] == 4, "GLOBALS: só aplica");
        clear(); set_globals(a, 1);
        CHECK(last_ack(SMK_CMD_GLOBALS) == SMK_ERR_OK && gcfg()[0] == 1 && !memcmp(s0, sec, sizeof s0), "GLOBALS: grava");
        uint8_t bad[6] = { 1, 2, 3, 4, 5, 6 }; clear(); cmd(SMK_CMD_GLOBALS, bad, 6);
        CHECK(last_ack(SMK_CMD_GLOBALS) == SMK_ERR_BAD_LEN && gcfg()[0] == 1, "GLOBALS: recusa dados ruins"); }
      fm1_flash_erase(CTL_FIRST_SECTOR * 4096); fm1_flash_erase((CTL_FIRST_SECTOR + 2) * 4096); }

    /* Boot com preset marcado BOOT no slot 3 */
    flash[(CTL_FIRST_SECTOR + 3) * 4096 + SMK_P_FLAGS] = 0xFF;   /* não dá para setar bit sem apagar: regrava */
    p[SMK_SLOTS_OFFSET + SMK_IDX_KNOB * SMK_SLOT_SIZE + SMK_S_PARAM] = 22;
    p[SMK_P_FLAGS] = 1;
    smk_preset_seal(p);
    write_preset(3, p, 1);
    ctl_init(); ctl_poll();
    clear(); ctl_control_event(SMK37_ENCODER, 0, 1);
    CHECK(usb_n == 3 && usb[1] == 22, "boot carrega preset BOOT");

    /* Dual (0.11.0): menu com os canais 1-7 e 10, teclas em duas partes, gravado no preset, ajuda no PATCH */
    { uint8_t d[SMK_PRESET_SIZE]; struct ctl_view b;
      for (unsigned k = 0; k < SMK_PRESET_SLOTS; ++k) fm1_flash_erase((CTL_FIRST_SECTOR + k) * 4096);
      memcpy(d, smk_default_preset, sizeof d); d[SMK_P_FLAGS] = 0; smk_preset_seal(d);
      write_preset(0, d, 1); write_preset(1, d, 1);
      ctl_init(); ctl_poll(); now_ms += 1000; ctl_poll();
      /* canal das teclas: só 1-7 e 10 */
      PRESS(10); ctl_view_get(&b);
      CHECK(b.gsel == CTL_G_KEYCH && b.gval[CTL_G_KEYCH] == 6, "canais: menu abre no canal das teclas (7)");
      KNOB(1); ctl_view_get(&b); CHECK(b.gval[CTL_G_KEYCH] == 9, "canais: depois do 7 vem o 10");
      KNOB(1); ctl_view_get(&b); CHECK(b.gval[CTL_G_KEYCH] == 9, "canais: 10 é o último");
      KNOB(-1); ctl_view_get(&b); CHECK(b.gval[CTL_G_KEYCH] == 6, "canais: do 10 volta ao 7");
      /* seção PRESET: < a partir do canal das teclas */
      PRESS(2); ctl_view_get(&b); CHECK(b.gsel == CTL_G_DUALCH && b.gval[CTL_G_DUALCH] == SMK_DUAL_DEFAULT_CH, "dual: canal padrão 5");
      PRESS(2); ctl_view_get(&b); CHECK(b.gsel == CTL_G_DUAL && b.gval[CTL_G_DUAL] == 0 && b.dual_part == 0, "dual: começa desligado");
      KNOB(1); ctl_view_get(&b); CHECK(b.gval[CTL_G_DUAL] == 1 && b.dual_part == 5, "dual: liga na parte 5");
      PRESS(3); KNOB(1); KNOB(1); ctl_view_get(&b); CHECK(b.gval[CTL_G_DUALCH] == 9 && b.dual_part == 10, "dual: pula o canal das teclas (6 -> 10)");
      KNOB(-2); ctl_view_get(&b); CHECK(b.gval[CTL_G_DUALCH] == 4, "dual: volta ao 5 pulando o 7");
      clear(); PRESS(10); ctl_poll(); ctl_view_get(&b);
      { const uint8_t *f0 = flash + CTL_FIRST_SECTOR * 4096;
        CHECK(!strcmp(b.action, "CONFIG SALVA") && f0[SMK_P_DUAL] == (SMK_DUAL_ON | SMK_DUAL_SET | 4) && smk_preset_check(f0, SMK_PRESET_SIZE) == SMK_ERR_OK,
              "dual: gravado no preset ao fechar o menu");
        CHECK(flash[(CTL_FIRST_SECTOR + 1) * 4096 + SMK_P_DUAL] == 0, "dual: o outro preset não muda"); }
      { const uint8_t rq[] = { 0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x11, 0x01, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x50 };
        int found = 0;
        for (size_t i = 0; i + sizeof rq <= usb_n; ++i) if (!memcmp(usb + i, rq, sizeof rq)) found = 1;
        CHECK(found, "dual: pergunta ao XPS o tone da parte 5"); }
      { uint8_t dt[13 + 0x50] = { 0xF0, 0x41, 0x10, 0x01, 0x06, 0x09, 0x12, 0x01, 0x00, 0x05, 0x00 };
        dt[11 + 2] = 71; dt[11 + 3] = 67; dt[11 + 4] = 0; dt[sizeof dt - 1] = 0xF7;
        CHECK(ctl_sysex(dt, sizeof dt) == 1, "dual: resposta do XPS aceita");
        ctl_poll(); ctl_view_get(&b);
        CHECK(!strcmp(b.dual_id, "C0001") && !strcmp(b.dual_tone, "C0001"), "dual: tone da parte 5 na tela"); }
      /* teclas nas duas partes; soltar solta as duas */
      clear(); ctl_control_event(SMK37_KEY, 0, 100);
      CHECK(usb_msgs == 2 && usb[0] == 0x96 && usb[3] == 0x94 && usb[1] == usb[4], "dual: tecla toca nas partes 7 e 5");
      clear(); ctl_control_event(SMK37_KEY, 0, 0);
      CHECK(usb_msgs == 2 && usb[0] == 0x86 && usb[3] == 0x84, "dual: soltar solta nas duas");
      /* sustain (PARAM) e modulação seguem as duas; pad de tone só na parte das teclas */
      clear(); PRESS(13); CHECK(usb_msgs == 2 && usb[0] == 0xB4 && usb[3] == 0xB6 && usb[2] == 127 && usb[5] == 127, "dual: sustain nas duas partes");
      clear(); PRESS(13); CHECK(usb_msgs == 2 && usb[2] == 0 && usb[5] == 0, "dual: sustain solta nas duas");
      clear(); ctl_control_event(SMK37_FADER, 5, 200); CHECK(usb_msgs == 2 && usb[0] == 0xB6 && usb[1] == 1 && usb[3] == 0xB4, "dual: modulação nas duas");
      clear(); ctl_control_event(SMK37_PAD, 0, 100); ctl_control_event(SMK37_PAD, 0, 0);
      { int other = 0; for (size_t i = 0; i < usb_n; ++i) if ((usb[i] & 0x80) && (usb[i] & 0x0F) != 6) other = 1;
        CHECK(usb_n && !other, "dual: pad de tone só muda a parte das teclas"); }
      /* trocar de preset: o outro não tem dual; voltar traz de novo */
      { const uint8_t s1 = 1, s0_ = 0;
        cmd(SMK_CMD_SELECT, &s1, 1); ctl_view_get(&b); CHECK(b.dual_part == 0, "dual: preset sem dual");
        clear(); ctl_control_event(SMK37_KEY, 2, 100); ctl_control_event(SMK37_KEY, 2, 0); CHECK(usb_msgs == 2 && usb[0] == 0x96, "dual: sem dual toca só na parte 7");
        cmd(SMK_CMD_SELECT, &s0_, 1); ctl_view_get(&b); CHECK(b.dual_part == 5, "dual: volta com o preset"); }
      /* arpejador: cada nota sai nas duas partes */
      PRESS(6); clear(); ctl_control_event(SMK37_KEY, 3, 100); ctl_poll();
      CHECK(usb_msgs >= 2 && usb[0] == 0x96 && usb[3] == 0x94 && usb[1] == usb[4], "dual: arp toca nas duas partes");   /* depois vem o RQ1 do tone do dual */
      ctl_control_event(SMK37_KEY, 3, 0); PRESS(6); ctl_poll();
      /* desligar com nota segurada: solta a nota no canal do dual */
      ctl_control_event(SMK37_KEY, 1, 100);
      PRESS(10); PRESS(2); PRESS(2); clear(); KNOB(-1); ctl_view_get(&b);
      CHECK(b.dual_part == 0 && usb_msgs >= 2 && usb[0] == 0x86 && usb[3] == 0x84, "dual: desligar solta as notas nas duas partes");
      ctl_control_event(SMK37_KEY, 1, 0); PRESS(10); ctl_poll();
      CHECK(flash[CTL_FIRST_SECTOR * 4096 + SMK_P_DUAL] == (SMK_DUAL_SET | 4), "dual: desligado fica gravado, com o canal");
      /* ajuda: PATCH abre, < > trocam a página sem trocar o preset, PATCH fecha */
      PRESS(12); ctl_view_get(&b); CHECK(b.help == 1, "ajuda: PATCH abre");
      PRESS(3); ctl_view_get(&b); CHECK(b.help == 2 && b.slot == 0, "ajuda: > próxima página, sem trocar preset");
      PRESS(2); PRESS(2); ctl_view_get(&b); CHECK(b.help == CTL_HELP_PAGES, "ajuda: < dá a volta");
      PRESS(12); ctl_view_get(&b); CHECK(b.help == 0, "ajuda: PATCH fecha");
      PRESS(12); PRESS(10); ctl_view_get(&b); CHECK(b.help == 0 && b.global, "ajuda: GLOBAL fecha a ajuda"); PRESS(10); ctl_poll();
      { char n[12], t[26];
        CHECK(ctl_help_button(5, n, t) && !strcmp(n, "PARAM") && !strncmp(t, "SUSTAIN", 7), "ajuda: PARAM = sustain");
        CHECK(ctl_help_button(0, n, t) && !strcmp(t, "ARPEJADOR"), "ajuda: ARP sem slot = arpejador");
        CHECK(!ctl_help_button(4, n, t), "ajuda: slot reservado fica de fora"); }
      fm1_flash_erase(CTL_FIRST_SECTOR * 4096); fm1_flash_erase((CTL_FIRST_SECTOR + 1) * 4096); }

    /* Frames que não são nossos passam para o app da M-VAVE */
    uint8_t other[] = { 0xF0, 0x7D, 'F', 'M', 2, 0, 0xF7 };
    CHECK(ctl_sysex(other, sizeof other) == 0, "frame do workbench não é nosso");
    CHECK(ctl_slot_reserved(7) && ctl_slot_reserved(14) && !ctl_slot_reserved(6) && !ctl_slot_reserved(15), "slots reservados");

    printf(fails ? "DEVICE: %d falha(s)\n" : "DEVICE: tudo ok\n", fails);
    return fails != 0;
}
