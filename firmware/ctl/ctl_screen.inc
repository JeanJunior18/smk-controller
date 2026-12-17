/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * SMK Controller: tela própria. Incluída NO FIM de app/screen.c (build.ps1) para reaproveitar
 * o pipeline de desenho da M-VAVE (text, paint_fill, paint_flush em faixas de 16 linhas).
 * Com groove_screen_control/draw_page_body desviados para cá, as páginas do groovebox viram
 * código morto e saem do binário.
 *
 * Seções (bits de ctl_mask): 1 cabeçalho, 2 preset, 4 tone, 8 ação, 16 status.
 * Com o menu GLOBAL aberto, as seções 4 e 8 (y 58..176) mostram as configurações. */
#include "ctl.h"
#include "ctl_logo.inc"

#define CTL_STR2(x) #x
#define CTL_STR(x) CTL_STR2(x)
#define CTL_VERSION "FW " CTL_STR(CTL_FW_MAJOR) "." CTL_STR(CTL_FW_MINOR) "." CTL_STR(CTL_FW_PATCH)

static struct ctl_view ctl_cur;
static unsigned ctl_mask = 0x1F;   /* o primeiro desenho (groove_screen_init) marca tudo */

/* Degradê do logo: #00DFD8 (topo) -> #007CF0 (base), em RGB565. */
static uint16_t ctl_grad(unsigned y, unsigned h)
{
    unsigned g = 0xDF - (0xDF - 0x7C) * y / h, b = 0xD8 + (0xF0 - 0xD8) * y / h;
    return (uint16_t)(((g >> 2) << 5) | (b >> 3));
}

static void ctl_logo(unsigned x, unsigned y, const uint8_t *bits, unsigned size, unsigned scale)
{
    unsigned bpr = size / 8;
    for (unsigned r = 0; r < size; ++r) {
        unsigned top = y + r * scale;
        if (paint_rendering && (top + scale <= paint_top || top >= paint_top + PAINT_ROWS)) continue;
        uint16_t color = ctl_grad(r, size);
        for (unsigned c = 0; c < size;) {
            while (c < size && !(bits[r * bpr + c / 8] & (0x80u >> (c % 8)))) ++c;
            unsigned start = c;
            while (c < size && (bits[r * bpr + c / 8] & (0x80u >> (c % 8)))) ++c;
            if (c > start) paint_fill(x + start * scale, top, (c - start) * scale, scale, color);
        }
    }
}

static void ctl_text_center(unsigned y, const char *s, unsigned scale, uint16_t color, uint16_t bg)
{
    unsigned w = (unsigned)strlen(s) * 6u * scale;
    text(w < FM1_SCREEN_WIDTH ? (FM1_SCREEN_WIDTH - w) / 2 : 0, y, s, scale, color, bg);
}

static void ctl_text_right(unsigned right, unsigned y, const char *s, unsigned scale, uint16_t color, uint16_t bg)
{
    unsigned w = (unsigned)strlen(s) * 6u * scale;
    text(w < right ? right - w : 0, y, s, scale, color, bg);
}

static void ctl_itoa(char *out, int v, int sign)
{
    char tmp[6]; unsigned u = (unsigned)(v < 0 ? -v : v), i = 0;
    do { tmp[i++] = (char)('0' + u % 10); u /= 10; } while (u && i < sizeof tmp);
    if (v < 0) *out++ = '-'; else if (sign) *out++ = '+';
    while (i) *out++ = tmp[--i];
    *out = 0;
}

static const char ctl_arp_divs[6][6] = { "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32" };

/* Canal do pedal: "7" (um só, ou o das teclas), "ALL" ou "VARIOS". */
static void ctl_pedal_ch(char *t, int v, int key)
{
    if (v == CTL_PCH_ALL) strcpy(t, "ALL");
    else if (v == CTL_PCH_VARIOS) strcpy(t, "VARIOS");
    else ctl_itoa(t, (v == CTL_PCH_KEYS ? key : v >= CTL_PCH_RAW ? v - CTL_PCH_RAW : v == CTL_PCH_10 ? 9 : v - CTL_PCH_1) + 1, 0);
}

static void ctl_global_value(char *t, unsigned i, int v)
{
    static const char curves[4][7] = { "NORMAL", "LEVE", "PESADO", "FIXA" };
    static const char modes[5][8] = { "UP", "DOWN", "UP&DOWN", "RANDOM", "ORDEM" };
    if (i == CTL_G_KEYCH) { memcpy(t, "CH ", 3); ctl_itoa(t + 3, v + 1, 0); }
    else if (i == CTL_G_CURVE) memcpy(t, curves[v & 3], 7);
    else if (i == CTL_G_ARP_MODE) memcpy(t, modes[v < 5 ? v : 0], 8);
    else if (i == CTL_G_ARP_DIV) memcpy(t, ctl_arp_divs[v < 6 ? v : 3], 6);
    else if (i == CTL_G_ARP_GATE) { ctl_itoa(t, (uint8_t)v, 0); strcat(t, "%"); }
    else if (i == CTL_G_BT || i == CTL_G_PED_XPS) strcpy(t, v ? "ON" : "OFF");
    else if (i == CTL_G_PED_MODE) strcpy(t, v == CTL_PEDAL_SUS ? "SUS" : v == CTL_PEDAL_EXP ? "EXP" : "OUTRO");
    else if (i == CTL_G_PED_CH) { if (v == CTL_PCH_KEYS) strcpy(t, "TECLAS"); else ctl_pedal_ch(t, v, 0); }
    else if (i == CTL_G_PED_POL) strcpy(t, v ? "INV" : "NORM");
    else if (i == CTL_G_PED_CAL) strcpy(t, v ? "OK" : "PADRAO");
    else if (i == CTL_G_CAL) strcpy(t, v ? "OK" : "AUTO");
    else ctl_itoa(t, v, i == CTL_G_OCT || i == CTL_G_TRANSP);
}

/* Menu GLOBAL: 5 linhas de 23 px entre y 58 e 176; a escolhida tem fundo e cor de destaque. */
static void ctl_global_menu(const struct ctl_view *v)
{
    static const char labels[CTL_GLOBAL_ITEMS][13] = { "CANAL TECLAS", "VELOCITY", "VEL FIXA", "OITAVA BASE", "TRANSPOSE",
                                                        "ARP MODO", "ARP NOTA", "ARP OITAVAS", "ARP GATE",
                                                        "PEDAL MODO", "PEDAL CANAL", "PEDAL CC", "PEDAL POLAR", "PEDAL CALIB", "SUS DO XPS", "BT AO LIGAR", "CALIB RODAS" };
    char t[24];
    paint_fill(0, 58, 240, 118, BACK);
    if (v->cal_state == CTL_CAL_PEDAL) {
        text(6, 62, "CALIBRAR PEDAL", 1, ACCENT, BACK);
        text(6, 80, "PISE ATE O FIM,", 2, TEXT, BACK);
        text(6, 104, "SOLTE E GIRE", 2, TEXT, BACK);
        text(6, 128, "UM KNOB", 2, TEXT, BACK);
        memcpy(t, "VALOR ", 6); ctl_itoa(t + 6, v->wraw[0], 0); strcat(t, "   CURSO "); ctl_itoa(t + strlen(t), v->wraw[1], 0);
        text(6, 160, t, 1, AMBER, BACK);
        return;
    }
    if (v->cal_state) {                     /* calibração das rodas: instruções e leitura ao vivo */
        text(6, 62, "CALIBRAR RODAS", 1, ACCENT, BACK);
        ctl_text_right(234, 62, v->cal_state == 1 ? "ETAPA 1/2" : "ETAPA 2/2", 1, DIM, BACK);
        if (v->cal_state == 1) {
            text(6, 80, "SOLTE PITCH E MOD", 2, TEXT, BACK);
            text(6, 104, "E GIRE UM KNOB", 2, TEXT, BACK);
        } else {
            text(6, 80, "MOVA PITCH E MOD", 2, TEXT, BACK);
            text(6, 104, "ATE OS FINS, SOLTE", 2, TEXT, BACK);
            text(6, 128, "E GIRE UM KNOB", 2, TEXT, BACK);
        }
        memcpy(t, "PITCH ", 6); ctl_itoa(t + 6, v->wraw[0], 0); strcat(t, "   MOD "); ctl_itoa(t + strlen(t), v->wraw[1], 0);
        text(6, 160, t, 1, AMBER, BACK);
        return;
    }
    text(6, 62, "CONFIGURACOES", 1, ACCENT, BACK);
    ctl_text_right(234, 62, "SALVA AO SAIR", 1, DIM, BACK);
    /* 5 linhas visíveis; a lista rola com a seleção */
    unsigned first = v->gsel < 5 ? 0 : v->gsel - 4u;
    for (unsigned i = first; i < CTL_GLOBAL_ITEMS && i < first + 5; ++i) {
        unsigned y = 74 + (i - first) * 20;
        int sel = i == v->gsel;
        int pm = v->gval[CTL_G_PED_MODE];
        int off = (i == CTL_G_VFIX && v->gval[CTL_G_CURVE] != CTL_G_CURVE_FIXED) ||    /* só vale na curva FIXA */
                  ((i == CTL_G_PED_CC || i == CTL_G_PED_CAL) && pm != CTL_PEDAL_EXP) ||   /* só no EXP */
                  (i > CTL_G_PED_MODE && i < CTL_G_PED_XPS && pm == CTL_PEDAL_OTHER);
        uint16_t bg = sel ? PANEL : BACK;
        if (sel) paint_fill(0, y, 240, 20, PANEL);
        if (sel) paint_fill(0, y, 3, 20, ACCENT);
        text(10, y + 6, labels[i], 1, off ? DIM : (sel ? TEXT : DIM), bg);
        ctl_global_value(t, i, v->gval[i]);
        ctl_text_right(234, y + 3, t, 2, off ? DIM : (sel ? ACCENT : TEXT), bg);
    }
}

void ctl_screen_page(void)
{
    const struct ctl_view *v = &ctl_cur;
    unsigned m = paint_rendering ? 0x1Fu : ctl_mask;
    char t[24];

    if (boot_active) {
        if (!m) return;
        paint_fill(0, 0, 240, 240, BACK);
        ctl_logo(56, 18, ctl_logo64, 64, 2);
        ctl_text_center(158, "ASHER LABS", 3, TEXT, BACK);
        ctl_text_center(190, "SMK  >  XPS-10X/60", 1, ACCENT, BACK);
        ctl_text_center(208, CTL_VERSION, 1, DIM, BACK);
        return;
    }
    if (m & 1) {
        paint_fill(0, 0, 240, 40, BACK);
        ctl_logo(4, 4, ctl_logo32, 32, 1);
        text(42, 7, "ASHER LABS", 2, TEXT, BACK);
        text(42, 26, "SMK > XPS-10X/60", 1, ACCENT, BACK);
        ctl_text_right(234, 26, CTL_VERSION, 1, DIM, BACK);
    }
    if (m & 2) {
        paint_fill(0, 40, 240, 18, PANEL);
        if (v->slot < 8) {
            memcpy(t, "PRESET ", 7); ctl_itoa(t + 7, v->slot + 1, 0);
            text(6, 45, t, 1, ACCENT, PANEL);
            text(66, 45, v->preset, 1, TEXT, PANEL);
        } else {
            text(6, 45, "PADRAO", 1, ACCENT, PANEL);
            text(66, 45, v->preset, 1, TEXT, PANEL);
        }
    }
    if (v->global && (m & 12)) { ctl_global_menu(v); m &= ~12u; }
    if (m & 4) {
        paint_fill(0, 58, 240, 56, BACK);
        if (v->tone_part) {
            char *p = t;
            memcpy(p, "PAD ", 4); p += 4; ctl_itoa(p, v->tone_pad, 0); p += strlen(p);
            memcpy(p, " B", 2); p += 2; ctl_itoa(p, v->tone_bank, 0); p += strlen(p);
            memcpy(p, "  PARTE ", 8); p += 8; ctl_itoa(p, v->tone_part, 0);
            text(6, 63, t, 1, DIM, BACK);
            if (v->tone_id[0] != '-') ctl_text_right(234, 63, v->tone_id, 1, ACCENT, BACK);
            text(6, 78, v->tone, 2, TEXT, BACK);
            p = t;
            memcpy(p, "MSB ", 4); p += 4; ctl_itoa(p, v->tone_msb, 0); p += strlen(p);
            memcpy(p, "  LSB ", 6); p += 6; ctl_itoa(p, v->tone_lsb, 0); p += strlen(p);
            memcpy(p, "  PC ", 5); p += 5; ctl_itoa(p, v->tone_pc, 0);
            text(6, 100, t, 1, DIM, BACK);
        } else {
            text(6, 63, "TONE", 1, DIM, BACK);
            text(6, 80, "TOQUE UM PAD", 2, DIM, BACK);
        }
    }
    if (m & 8) {
        paint_fill(0, 114, 240, 62, PANEL);
        text(6, 120, v->action[0] ? v->action : "PRONTO", 2, v->action[0] ? TEXT : DIM, PANEL);
        if (v->value >= 0) {
            ctl_itoa(t, v->value, 0);
            ctl_text_right(234, 140, t, 3, ACCENT, PANEL);
            unsigned w = v->vmax ? (unsigned)v->value * 228u / v->vmax : 0;
            paint_fill(6, 166, 228, 5, BACK);
            if (w) paint_fill(6, 166, w, 5, ACCENT);
        }
    }
    if (m & 16) {
        paint_fill(0, 176, 240, 64, BACK);
        memcpy(t, "KNOB 1  FADER 1  PAD 1", 23);
        t[5] = (char)('1' + v->knob_bank); t[14] = (char)('1' + v->fader_bank); t[21] = (char)('1' + v->pad_bank);
        text(6, 184, t, 1, TEXT, BACK);
        memcpy(t, "OITAVA ", 7); ctl_itoa(t + 7, v->octave, 1);
        text(6, 198, t, 1, v->octave ? AMBER : DIM, BACK);
        if (v->arp_on) {
            static const char sm[5][4] = { "UP", "DN", "UD", "RND", "ORD" };
            char *p = t;
            memcpy(p, "ARP ", 4); p += 4;
            strcpy(p, ctl_arp_divs[v->arp_div < 6 ? v->arp_div : 3]); p += strlen(p);
            *p++ = ' '; strcpy(p, sm[v->arp_mode < 5 ? v->arp_mode : 0]); p += strlen(p);
            if (v->arp_hold) { memcpy(p, " H", 3); }
            text(78, 198, t, 1, AMBER, BACK);
        } else text(78, 198, "ARP OFF", 1, DIM, BACK);
        ctl_itoa(t, v->bpm, 0); strcat(t, " BPM");
        ctl_text_right(234, 198, t, 1, v->clock_ext ? GREEN : DIM, BACK);
        if (v->global && v->cal_state) {
            text(6, 212, "KNOB AVANCA", 1, AMBER, BACK);
            text(6, 226, "GLOBAL CANCELA", 1, AMBER, BACK);
        } else if (v->global) {
            text(6, 212, "< > ESCOLHE   KNOB MUDA", 1, AMBER, BACK);
            text(6, 226, "GLOBAL SALVA E SAI", 1, AMBER, BACK);
        } else {
            text(6, 212, v->sustain ? "SUSTAIN ON" : "SUSTAIN OFF", 1, v->sustain ? GREEN : DIM, BACK);
            text(84, 212, v->porta ? "PORTA ON" : "PORTA OFF", 1, v->porta ? GREEN : DIM, BACK);
            if (v->gval[CTL_G_PED_MODE] != CTL_PEDAL_OTHER) {
                strcpy(t, v->gval[CTL_G_PED_MODE] == CTL_PEDAL_EXP ? "EXP " : "SUS ");
                ctl_pedal_ch(t + 4, v->gval[CTL_G_PED_CH], v->gval[CTL_G_KEYCH]);
                if (v->gval[CTL_G_PED_XPS]) strcat(t, "+XPS");
                ctl_text_right(234, 212, t, 1, TEXT, BACK);
            } else if (v->gval[CTL_G_PED_XPS]) ctl_text_right(234, 212, "SUS XPS", 1, TEXT, BACK);
            if (v->learn) text(6, 226, "SEQ REC: TOQUE UM PAD", 1, AMBER, BACK);
            else text(6, 226, !v->bt ? "BT MIDI OFF" : v->bt & CTL_BT_MIDI ? "BT MIDI PRONTO" : v->bt & CTL_BT_LINK ? "BT CONECTADO - ABRA A PORTA MIDI" : "BT MIDI AGUARDANDO", 1,
                      !v->bt ? DIM : v->bt & CTL_BT_MIDI ? GREEN : AMBER, BACK);
        }
    }
}

/* Substitui groove_screen_control: lê o painel (gera os eventos), redesenha só o que mudou. */
/* O SDK exige que a API BLE continue no binario (Build.ps1 confere os simbolos).
   Sem a tela do groovebox ninguem mais a chama; esta referencia volatil mantem
   os tres no link sem executa-los. */
static void *volatile ctl_keep_ble;

void ctl_screen_run(void)
{
    if (ctl_keep_ble == (void *)1) {
        ctl_keep_ble = (void *)fm1_ble_scan;
        ctl_keep_ble = (void *)fm1_ble_connect;
        ctl_keep_ble = (void *)fm1_ble_disconnect;
    }
    struct fm1_controls controls;
    fm1_controls_read(&controls);
    uint32_t now = fm1_millis();
    struct ctl_view v;
    ctl_view_get(&v);
    unsigned m = 0;
    if (boot_active && now - boot_started >= 1500U) { boot_active = 0; m = 0x1F; }
    if (saved_cache.shown_page == ~0U) { saved_cache.shown_page = 0; m = 0x1F; }
    if (v.version != ctl_cur.version || v.bpm != ctl_cur.bpm || v.clock_ext != ctl_cur.clock_ext ||
        v.arp_on != ctl_cur.arp_on || v.arp_hold != ctl_cur.arp_hold || v.arp_div != ctl_cur.arp_div ||
        v.arp_mode != ctl_cur.arp_mode) {
        if (strcmp(v.preset, ctl_cur.preset) || v.slot != ctl_cur.slot) m |= 2;
        if (strcmp(v.tone, ctl_cur.tone) || strcmp(v.tone_id, ctl_cur.tone_id) || v.tone_part != ctl_cur.tone_part ||
            v.tone_pad != ctl_cur.tone_pad || v.tone_bank != ctl_cur.tone_bank || v.tone_pc != ctl_cur.tone_pc ||
            v.tone_msb != ctl_cur.tone_msb || v.tone_lsb != ctl_cur.tone_lsb) m |= 4;
        if (strcmp(v.action, ctl_cur.action) || v.value != ctl_cur.value) m |= 8;
        if (v.knob_bank != ctl_cur.knob_bank || v.fader_bank != ctl_cur.fader_bank || v.pad_bank != ctl_cur.pad_bank ||
            v.octave != ctl_cur.octave || v.sustain != ctl_cur.sustain || v.porta != ctl_cur.porta ||
            v.learn != ctl_cur.learn || v.bt != ctl_cur.bt || v.bpm != ctl_cur.bpm || v.clock_ext != ctl_cur.clock_ext ||
            v.arp_on != ctl_cur.arp_on || v.arp_hold != ctl_cur.arp_hold || v.arp_div != ctl_cur.arp_div ||
            v.arp_mode != ctl_cur.arp_mode) m |= 16;
        if (memcmp(v.gval + CTL_G_PED_MODE, ctl_cur.gval + CTL_G_PED_MODE, CTL_G_PED_XPS - CTL_G_PED_MODE + 1) ||
            v.gval[CTL_G_KEYCH] != ctl_cur.gval[CTL_G_KEYCH]) m |= 16;      /* linha do pedal */
        if (v.global != ctl_cur.global) m |= 4 | 8 | 16;
        else if (v.global && (v.gsel != ctl_cur.gsel || memcmp(v.gval, ctl_cur.gval, sizeof v.gval) ||
                              v.cal_state != ctl_cur.cal_state || v.wraw[0] != ctl_cur.wraw[0] || v.wraw[1] != ctl_cur.wraw[1])) m |= 4 | 8;
        if (v.cal_state != ctl_cur.cal_state) m |= 16;
        ctl_cur = v;
    }
    if (m && !boot_active) {
        ctl_mask = m;
        frame_time = now;
        paint_priority = 0;
        cache = &saved_cache;
        draw_page(&frame_ble);
    }
    ctl_mask = 0;
    paint_flush();
}
