/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * AsherOS: tela própria. Incluída NO FIM de app/screen.c (build.ps1) para reaproveitar
 * o pipeline de desenho da M-VAVE (text, paint_fill, paint_flush em faixas de 16 linhas).
 * Com groove_screen_control/draw_page_body desviados para cá, as páginas do groovebox viram
 * código morto e saem do binário.
 *
 * Tela ao vivo (bits de ctl_mask): 1 topo (preset e BPM, y 0-26), 2 timbre (y 26-134),
 * 4 última ação (y 134-186), 8 rodapé (chips e bancos, y 186-240).
 * Menu GLOBAL: ocupa 2|4|8, com o topo. Ajuda (PATCH): a tela inteira. */
#include "ctl.h"
#include "ctl_logo.inc"

#define CTL_STR2(x) #x
#define CTL_STR(x) CTL_STR2(x)
#define CTL_VERSION CTL_STR(CTL_FW_MAJOR) "." CTL_STR(CTL_FW_MINOR) "." CTL_STR(CTL_FW_PATCH)

enum { CTL_FRESH_MS = 2000, CTL_LEARN_OK_MS = 1500 };

static struct ctl_view ctl_cur;
static unsigned ctl_mask = 0x0F;   /* o primeiro desenho (groove_screen_init) marca tudo */
static uint8_t ctl_fresh;          /* a última ação ainda está acesa (senão fica cinza) */
static uint8_t ctl_okshow;         /* learn salvo: moldura verde na área do timbre */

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

/* Centraliza entre x0 e x1. */
static void ctl_text_mid(unsigned x0, unsigned x1, unsigned y, const char *s, unsigned scale, uint16_t color, uint16_t bg)
{
    unsigned w = (unsigned)strlen(s) * 6u * scale;
    text(w < x1 - x0 ? x0 + (x1 - x0 - w) / 2 : x0, y, s, scale, color, bg);
}

static void ctl_text_center(unsigned y, const char *s, unsigned scale, uint16_t color, uint16_t bg)
{
    ctl_text_mid(0, FM1_SCREEN_WIDTH, y, s, scale, color, bg);
}

static void ctl_text_right(unsigned right, unsigned y, const char *s, unsigned scale, uint16_t color, uint16_t bg)
{
    unsigned w = (unsigned)strlen(s) * 6u * scale;
    text(w < right ? right - w : 0, y, s, scale, color, bg);
}

/* Até n caracteres de s (a fonte da M-VAVE não corta sozinha antes da borda da tela). */
static void ctl_text_n(unsigned x, unsigned y, const char *s, size_t n, unsigned scale, uint16_t color, uint16_t bg)
{
    char t[24];
    size_t l = strlen(s);
    if (n > sizeof t - 1) n = sizeof t - 1;
    if (l > n) l = n;
    memcpy(t, s, l); t[l] = 0;
    text(x, y, t, scale, color, bg);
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
static const uint8_t ctl_ch_list[8] = { 0, 1, 2, 3, 4, 5, 6, 9 };   /* canais do menu: 1-7 e 10 */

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
    if (i == CTL_G_KEYCH || i == CTL_G_DUALCH) { memcpy(t, "CH ", 3); ctl_itoa(t + 3, v + 1, 0); }
    else if (i == CTL_G_CURVE) memcpy(t, curves[v & 3], 7);
    else if (i == CTL_G_ARP_MODE) memcpy(t, modes[v < 5 ? v : 0], 8);
    else if (i == CTL_G_ARP_DIV) memcpy(t, ctl_arp_divs[v < 6 ? v : 3], 6);
    else if (i == CTL_G_ARP_GATE) { ctl_itoa(t, (uint8_t)v, 0); strcat(t, "%"); }
    else if (i == CTL_G_BT || i == CTL_G_PED_XPS || i == CTL_G_DUAL) strcpy(t, v ? "ON" : "OFF");
    else if (i == CTL_G_PED_MODE) strcpy(t, v == CTL_PEDAL_SUS ? "SUS" : v == CTL_PEDAL_EXP ? "EXP" : "OUTRO");
    else if (i == CTL_G_PED_CH) { if (v == CTL_PCH_KEYS) strcpy(t, "TECLAS"); else ctl_pedal_ch(t, v, 0); }
    else if (i == CTL_G_PED_POL) strcpy(t, v ? "INV" : "NORM");
    else if (i == CTL_G_PED_CAL) strcpy(t, v ? "OK" : "PADRAO");
    else if (i == CTL_G_CAL) strcpy(t, v ? "OK" : "AUTO");
    else ctl_itoa(t, v, i == CTL_G_OCT || i == CTL_G_TRANSP);
}

/* ---------- tela ao vivo ---------- */

static void ctl_top(const struct ctl_view *v)
{
    char t[8];
    paint_fill(0, 0, 240, 26, PANEL);
    paint_fill(4, 4, 30, 18, ACCENT);
    t[0] = 'P';
    if (v->slot < 8) ctl_itoa(t + 1, v->slot + 1, 0); else t[1] = '*', t[2] = 0;
    ctl_text_mid(4, 34, 6, t, 2, BACK, ACCENT);
    ctl_text_n(40, 6, v->preset, 11, 2, TEXT, PANEL);
    ctl_itoa(t, v->bpm, 0);
    ctl_text_right(234, 6, t, 2, v->clock_ext ? GREEN : DIM, PANEL);
    ctl_text_right(232 - (unsigned)strlen(t) * 12u, 13, "BPM", 1, DIM, PANEL);
}

/* Nome do tone: escala 4 até 9 letras, 3 até 13, duas linhas acima disso. */
static void ctl_tone_name(const char *name)
{
    size_t l = strlen(name);
    if (l <= 9) { text(6, 62, name, 4, TEXT, BACK); return; }
    if (l <= 13) { text(6, 66, name, 3, TEXT, BACK); return; }
    size_t cut = 13;
    while (cut > 0 && name[cut] != ' ') --cut;
    if (!cut) cut = 13;
    ctl_text_n(6, 52, name, cut, 3, TEXT, BACK);
    while (name[cut] == ' ') ++cut;
    ctl_text_n(6, 80, name + cut, 13, 3, TEXT, BACK);
}

static void ctl_frame(uint16_t color)
{
    paint_fill(0, 26, 240, 108, color);
    paint_fill(3, 29, 234, 102, BACK);
}

static void ctl_hero(const struct ctl_view *v)
{
    char t[24];
    int key = v->gval[CTL_G_KEYCH] + 1;
    int known = v->tone_part && v->tone_part == key;      /* tone de um pad da parte das teclas */
    if (v->learn) {
        ctl_frame(AMBER);
        ctl_text_center(40, "LEARN DE TIMBRE", 2, AMBER, BACK);
        ctl_text_center(70, "TOQUE UM PAD", 3, TEXT, BACK);
        ctl_text_center(108, "SEQ REC CANCELA", 1, DIM, BACK);
        return;
    }
    if (ctl_okshow) {
        ctl_frame(GREEN);
        strcpy(t, "SALVO NO PAD "); ctl_itoa(t + 13, v->learn_ok_pad, 0);
        ctl_text_center(40, t, 2, GREEN, BACK);
        size_t l = strlen(v->tone) < 13 ? strlen(v->tone) : 13;
        memcpy(t, v->tone, l); t[l] = 0;
        ctl_text_center(70, t, 3, TEXT, BACK);
        if (v->tone_id[0] != '-' && strcmp(v->tone, v->tone_id)) ctl_text_center(106, v->tone_id, 2, ACCENT, BACK);
        return;
    }
    paint_fill(0, 26, 240, 108, BACK);
    if (v->dual_part) {                                   /* dual: uma linha por parte */
        for (unsigned r = 0; r < 2; ++r) {
            unsigned y = 29 + r * 53;
            uint16_t c = r ? AMBER : ACCENT;
            const char *name = r ? v->dual_tone : known ? v->tone : "", *id = r ? v->dual_id : v->tone_id;
            paint_fill(4, y + 3, 40, 44, PANEL);
            ctl_itoa(t, r ? v->dual_part : key, 0);
            ctl_text_mid(4, 44, y + 15, t, 3, c, PANEL);
            if (name[0]) ctl_text_n(52, y + 8, name, 15, 2, TEXT, BACK);
            else ctl_text_n(52, y + 8, r ? "TIMBRE ?" : "TOQUE UM PAD", 15, 2, DIM, BACK);
            if (name[0] && id[0] && id[0] != '-' && strcmp(name, id)) text(52, y + 30, id, 1, c, BACK);
            if (!r && known) {
                strcpy(t, "B"); ctl_itoa(t + 1, v->tone_bank, 0); strcat(t, " PAD "); ctl_itoa(t + strlen(t), v->tone_pad, 0);
                ctl_text_right(234, y + 30, t, 1, DIM, BACK);
            }
        }
        paint_fill(4, 82, 232, 1, PANEL);
        return;
    }
    strcpy(t, "PARTE "); ctl_itoa(t + 6, key, 0);
    text(6, 34, t, 1, DIM, BACK);
    if (!known) { text(6, 66, "TOQUE UM PAD", 2, DIM, BACK); return; }
    strcpy(t, "B"); ctl_itoa(t + 1, v->tone_bank, 0); strcat(t, " PAD "); ctl_itoa(t + strlen(t), v->tone_pad, 0);
    ctl_text_right(234, 34, t, 1, DIM, BACK);
    ctl_tone_name(v->tone);
    if (v->tone_id[0] != '-' && strcmp(v->tone, v->tone_id)) text(6, 112, v->tone_id, 2, ACCENT, BACK);
}

static void ctl_action(const struct ctl_view *v)
{
    char t[8];
    paint_fill(0, 134, 240, 52, PANEL);
    if (!v->action[0]) { text(6, 152, "PRONTO", 2, DIM, PANEL); return; }
    if (v->value < 0) { ctl_text_n(6, 152, v->action, 19, 2, ctl_fresh ? TEXT : DIM, PANEL); return; }
    ctl_itoa(t, v->value, 0);
    size_t room = (228u - 6u - (unsigned)strlen(t) * 18u) / 12u;
    ctl_text_n(6, 142, v->action, room, 2, ctl_fresh ? TEXT : DIM, PANEL);
    ctl_text_right(234, 140, t, 3, ctl_fresh ? ACCENT : DIM, PANEL);
    paint_fill(6, 172, 228, 6, BACK);
    unsigned w = v->vmax ? (unsigned)v->value * 228u / v->vmax : 0;
    if (w > 228) w = 228;
    if (w) paint_fill(6, 172, w, 6, ctl_fresh ? ACCENT : DIM);
}

/* Chip de estado: cor sólida = ligado; cinza = desligado. */
static void ctl_chip(unsigned i, const char *label, int on, uint16_t color)
{
    unsigned x = 4 + i * 59;
    paint_fill(x, 192, 55, 22, on ? color : PANEL);
    ctl_text_mid(x, x + 55, 196, label, 2, on ? BACK : DIM, on ? color : PANEL);
}

static void ctl_footer(const struct ctl_view *v)
{
    static const char divs[6][5] = { "1/4", "1/8", "8T", "1/16", "16T", "1/32" };
    char t[6];
    paint_fill(0, 186, 240, 32, BACK);
    ctl_chip(0, "SUS", v->sustain, GREEN);
    ctl_chip(1, "PORT", v->porta, GREEN);
    ctl_chip(2, v->arp_on ? divs[v->arp_div < 6 ? v->arp_div : 3] : "ARP", v->arp_on, AMBER);
    if (v->octave) ctl_itoa(t, v->octave, 1); else strcpy(t, "OCT");
    ctl_chip(3, t, v->octave != 0, AMBER);
    /* Faixa dos bancos: outro estilo, para não parecer ligada aos chips de cima */
    paint_fill(0, 218, 240, 22, PANEL);
    paint_fill(0, 218, 240, 1, DIM);
    text(6, 226, "BANCO", 1, DIM, PANEL);
    const uint8_t banks[3] = { v->knob_bank, v->fader_bank, v->pad_bank };
    for (unsigned i = 0; i < 3; ++i) {
        t[0] = "KFP"[i]; t[1] = (char)('1' + banks[i]); t[2] = 0;
        text(48 + i * 42, 222, t, 2, banks[i] ? ACCENT : TEXT, PANEL);
    }
    if (v->bt) ctl_text_right(234, 222, "BT", 2, v->bt & CTL_BT_MIDI ? GREEN : AMBER, PANEL);
}

/* ---------- menu GLOBAL ---------- */

static void ctl_hints(const char *a, const char *b)
{
    text(6, 216, a, 1, AMBER, BACK);
    text(6, 228, b, 1, AMBER, BACK);
}

static void ctl_calib(const struct ctl_view *v)
{
    char t[24];
    if (v->cal_state == CTL_CAL_PEDAL) {
        text(6, 62, "CALIBRAR PEDAL", 1, ACCENT, BACK);
        text(6, 80, "PISE ATE O FIM,", 2, TEXT, BACK);
        text(6, 104, "SOLTE E GIRE", 2, TEXT, BACK);
        text(6, 128, "UM KNOB", 2, TEXT, BACK);
        memcpy(t, "VALOR ", 6); ctl_itoa(t + 6, v->wraw[0], 0); strcat(t, "   CURSO "); ctl_itoa(t + strlen(t), v->wraw[1], 0);
    } else {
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
    }
    text(6, 160, t, 1, AMBER, BACK);
    ctl_hints("KNOB AVANCA", "GLOBAL CANCELA");
}

/* Ordem na tela: a seção PRESET (dual) em cima, depois a do aparelho. -1/-2 = títulos das seções. */
static const int8_t ctl_menu_lines[CTL_GLOBAL_ITEMS + 2] = {
    -1, CTL_G_DUAL, CTL_G_DUALCH, -2, CTL_G_KEYCH, CTL_G_CURVE, CTL_G_VFIX, CTL_G_OCT, CTL_G_TRANSP,
    CTL_G_ARP_MODE, CTL_G_ARP_DIV, CTL_G_ARP_OCT, CTL_G_ARP_GATE, CTL_G_PED_MODE, CTL_G_PED_CH, CTL_G_PED_CC,
    CTL_G_PED_POL, CTL_G_PED_CAL, CTL_G_PED_XPS, CTL_G_BT, CTL_G_CAL };

static int ctl_item_off(const struct ctl_view *v, unsigned i)
{
    int pm = v->gval[CTL_G_PED_MODE];
    return (i == CTL_G_VFIX && v->gval[CTL_G_CURVE] != CTL_G_CURVE_FIXED) ||          /* só vale na curva FIXA */
           ((i == CTL_G_PED_CC || i == CTL_G_PED_CAL) && pm != CTL_PEDAL_EXP) ||       /* só no EXP */
           (i > CTL_G_PED_MODE && i < CTL_G_PED_XPS && pm == CTL_PEDAL_OTHER) ||
           (i == CTL_G_DUALCH && !v->gval[CTL_G_DUAL]);                                /* dual desligado */
}

static void ctl_menu(const struct ctl_view *v)
{
    static const char labels[CTL_GLOBAL_ITEMS][13] = { "CANAL TECLAS", "VELOCITY", "VEL FIXA", "OITAVA BASE", "TRANSPOSE",
                                                        "ARP MODO", "ARP NOTA", "ARP OITAVAS", "ARP GATE",
                                                        "PEDAL MODO", "PEDAL CANAL", "PEDAL CC", "PEDAL POLAR", "PEDAL CALIB", "SUS DO XPS",
                                                        "BT AO LIGAR", "CALIB RODAS", "DUAL", "CANAL DUAL" };
    char t[24];
    paint_fill(0, 26, 240, 214, BACK);
    if (v->cal_state) { ctl_calib(v); return; }
    text(6, 32, "CONFIGURACOES", 1, ACCENT, BACK);
    ctl_text_right(234, 32, "SALVA AO SAIR", 1, DIM, BACK);
    int picker = v->gsel == CTL_G_KEYCH || v->gsel == CTL_G_DUALCH;
    unsigned bottom = picker ? 182 : 212, n = sizeof ctl_menu_lines, pos = 0, start = 0;
    for (unsigned k = 0; k < n; ++k) if (ctl_menu_lines[k] == v->gsel) pos = k;
    for (;;) {                                            /* primeira linha visível: a escolhida tem que caber */
        unsigned h = 0;
        for (unsigned k = start; k <= pos; ++k) h += ctl_menu_lines[k] < 0 ? 18 : 20;
        if (46 + h <= bottom || start == pos) break;
        ++start;
    }
    unsigned y = 46;
    for (unsigned k = start; k < n; ++k) {
        int i = ctl_menu_lines[k];
        unsigned h = i < 0 ? 18 : 20;
        if (y + h > bottom) break;
        if (i < 0) {
            if (i == -1) { strcpy(t, "PRESET"); if (v->slot < 8) { strcat(t, " "); ctl_itoa(t + 7, v->slot + 1, 0); } }
            else strcpy(t, "APARELHO");
            text(6, y + 6, t, 1, AMBER, BACK);
            unsigned x = 12 + (unsigned)strlen(t) * 6;
            paint_fill(x, y + 9, 234 - x, 1, PANEL);
        } else {
            int sel = i == v->gsel, off = ctl_item_off(v, (unsigned)i);
            uint16_t bg = sel ? PANEL : BACK;
            if (sel) { paint_fill(0, y, 240, 20, PANEL); paint_fill(0, y, 3, 20, ACCENT); }
            text(10, y + 6, labels[i], 1, off ? DIM : (sel ? TEXT : DIM), bg);
            ctl_global_value(t, (unsigned)i, v->gval[i]);
            ctl_text_right(234, y + 3, t, 2, off ? DIM : (sel ? ACCENT : TEXT), bg);
        }
        y += h;
    }
    if (picker) {                                         /* só os canais que o knob oferece */
        paint_fill(0, 184, 240, 28, PANEL);
        for (unsigned k = 0; k < 8; ++k) {
            unsigned x = 6 + k * 29, ch = ctl_ch_list[k];
            int cur = (int)ch == v->gval[v->gsel];
            int skip = v->gsel == CTL_G_DUALCH && (int)ch == v->gval[CTL_G_KEYCH];
            if (cur) paint_fill(x, 187, 26, 22, ACCENT);
            ctl_itoa(t, (int)ch + 1, 0);
            ctl_text_mid(x, x + 26, 191, t, 2, cur ? BACK : skip ? DIM : TEXT, cur ? ACCENT : PANEL);
        }
    }
    ctl_hints("< > ESCOLHE   KNOB MUDA", "GLOBAL SALVA E SAI");
}

/* ---------- ajuda (PATCH) ---------- */

static unsigned ctl_help_y;
static void ctl_help_row(const char *k, const char *d)
{
    if (k) { text(6, ctl_help_y, k, 1, ACCENT, BACK); text(90, ctl_help_y, d, 1, TEXT, BACK); }
    else text(6, ctl_help_y, d, 1, TEXT, BACK);
    ctl_help_y += 15;
}

static void ctl_help(const struct ctl_view *v)
{
    static const char titles[CTL_HELP_PAGES][17] = { "BOTOES", "SEGURE KNOB BANK", "LEARN DE TIMBRE", "BOTOES DO PRESET" };
    char t[26], n[12];
    const char *note = 0;
    unsigned p = v->help - 1u;
    paint_fill(0, 0, 240, 240, BACK);
    paint_fill(0, 0, 240, 26, PANEL);
    text(6, 6, "AJUDA", 2, ACCENT, PANEL); text(90, 10, "ASHEROS " CTL_VERSION, 1, TEXT, PANEL);
    t[0] = (char)('0' + v->help); t[1] = '/'; t[2] = (char)('0' + CTL_HELP_PAGES); t[3] = 0;
    ctl_text_right(234, 6, t, 2, DIM, PANEL);
    text(6, 34, titles[p], 2, TEXT, BACK);
    ctl_help_y = 60;
    if (p == 0) {
        ctl_help_row("KNOB BANK", "BANCO DOS KNOBS");
        ctl_help_row("  SEGURADO", "ATALHOS (PAGINA 2)");
        ctl_help_row("FADER BANK", "BANCO DOS FADERS");
        ctl_help_row("SEQ", "BANCO DOS PADS");
        ctl_help_row("< >", "PRESET ANTERIOR/PROXIMO");
        ctl_help_row("OCT - +", "OITAVA -3 A +3");
        ctl_help_row("SEQ PLAY", "START/STOP NO XPS");
        ctl_help_row("ARP", "LIGA O ARPEJADOR");
        ctl_help_row("BT", "BLUETOOTH MIDI");
        ctl_help_row("GLOBAL", "CONFIGURACOES");
    } else if (p == 1) {
        ctl_help_row("+ PAD 1-8", "VAI DIRETO AO PRESET");
        ctl_help_row("+ ARP", "ARP HOLD");
        ctl_help_row("+ BT", "APAGA PAREAMENTOS");
    } else if (p == 2) {
        ctl_help_row(0, "1  ESCOLHA O TIMBRE NO XPS");
        ctl_help_row(0, "2  APERTE SEQ REC (LED ACESO)");
        ctl_help_row(0, "3  TOQUE O PAD DE DESTINO");
        ctl_help_y += 15;
        ctl_help_row(0, "O PAD PISCA:");
        ctl_help_row("BRANCO", "SALVO NA FLASH");
        ctl_help_row("VERMELHO", "XPS NAO RESPONDEU");
        ctl_help_y += 15;
        ctl_help_row("SEQ REC", "DE NOVO CANCELA");
        note = "XPS: RX EXCLUSIVE ON, DEV ID 17";
    } else {
        strcpy(t, "PRESET ");
        if (v->slot < 8) ctl_itoa(t + 7, v->slot + 1, 0); else strcpy(t + 7, "*");
        strcat(t, "  ");
        text(6, ctl_help_y, t, 1, TEXT, BACK);
        ctl_text_n(6 + (unsigned)strlen(t) * 6, ctl_help_y, v->preset, 16, 1, TEXT, BACK);
        ctl_help_y += 30;
        for (unsigned b = 0; b < 7; ++b) if (ctl_help_button(b, n, t)) ctl_help_row(n, t);
        note = "MUDA PELO SITE";
    }
    if (note) { paint_fill(0, 196, 240, 20, PANEL); text(6, 203, note, 1, AMBER, PANEL); }
    text(6, 226, "< > PAGINA", 1, DIM, BACK);
    ctl_text_right(234, 226, "PATCH SAI", 1, DIM, BACK);
}

/* ---------- página ---------- */

void ctl_screen_page(void)
{
    const struct ctl_view *v = &ctl_cur;
    unsigned m = paint_rendering ? 0x0Fu : ctl_mask;
    if (!m) return;
    if (boot_active) {
        paint_fill(0, 0, 240, 240, BACK);
        ctl_logo(72, 22, ctl_logo32, 32, 3);
        ctl_text_center(138, "ASHER LABS", 3, TEXT, BACK);
        ctl_text_center(172, "ASHEROS " CTL_VERSION, 2, ACCENT, BACK);
        ctl_text_center(200, "SMK > XPS-10X/60", 1, DIM, BACK);
        ctl_text_center(222, "PATCH = AJUDA", 1, AMBER, BACK);
        return;
    }
    if (v->help) { ctl_help(v); return; }
    if (m & 1) ctl_top(v);
    if (v->global) { if (m & 14) ctl_menu(v); return; }
    if (m & 2) ctl_hero(v);
    if (m & 4) ctl_action(v);
    if (m & 8) ctl_footer(v);
}

#ifndef CTL_SCREEN_HOST
/* O SDK exige que a API BLE continue no binario (Build.ps1 confere os simbolos).
   Sem a tela do groovebox ninguem mais a chama; esta referencia volatil mantem
   os tres no link sem executa-los. */
static void *volatile ctl_keep_ble;

/* Substitui groove_screen_control: lê o painel (gera os eventos), redesenha só o que mudou. */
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
    const struct ctl_view *c = &ctl_cur;
    unsigned m = 0;
    if (boot_active && now - boot_started >= 1500U) { boot_active = 0; m = 0x0F; }
    if (saved_cache.shown_page == ~0U) { saved_cache.shown_page = 0; m = 0x0F; }
    /* Relógios da tela: a ação apaga depois de um tempo; a moldura do learn salvo some sozinha. */
    uint8_t fresh = v.action[0] && now - v.action_ms < CTL_FRESH_MS;
    uint8_t ok = v.learn_ok_pad && now - v.learn_ok_ms < CTL_LEARN_OK_MS;
    int live = !v.global && !v.help;                      /* menu e ajuda não mostram essas áreas */
    if (fresh != ctl_fresh) { ctl_fresh = fresh; if (live) m |= 4; }
    if (ok != ctl_okshow) { ctl_okshow = ok; if (live) m |= 2; }
    if (v.version != c->version || v.bpm != c->bpm || v.clock_ext != c->clock_ext || v.bt != c->bt ||
        v.arp_on != c->arp_on || v.arp_hold != c->arp_hold || v.arp_div != c->arp_div || v.arp_mode != c->arp_mode) {
        if (v.help != c->help || v.global != c->global) m = 0x0F;
        else if (v.help) m = 0x0F;                        /* ajuda: página estática, redesenha inteira */
        else {
            if (strcmp(v.preset, c->preset) || v.slot != c->slot || v.bpm != c->bpm || v.clock_ext != c->clock_ext) m |= 1;
            if (v.global) m |= 14;                        /* menu: redesenha a área toda */
            else {
                if (strcmp(v.tone, c->tone) || strcmp(v.tone_id, c->tone_id) || v.tone_part != c->tone_part ||
                    v.tone_pad != c->tone_pad || v.tone_bank != c->tone_bank || v.learn != c->learn ||
                    v.dual_part != c->dual_part || strcmp(v.dual_tone, c->dual_tone) || strcmp(v.dual_id, c->dual_id) ||
                    v.gval[CTL_G_KEYCH] != c->gval[CTL_G_KEYCH] || v.learn_ok_ms != c->learn_ok_ms) m |= 2;
                if (strcmp(v.action, c->action) || v.value != c->value || v.action_ms != c->action_ms) m |= 4;
                if (v.knob_bank != c->knob_bank || v.fader_bank != c->fader_bank || v.pad_bank != c->pad_bank ||
                    v.octave != c->octave || v.sustain != c->sustain || v.porta != c->porta || v.bt != c->bt ||
                    v.arp_on != c->arp_on || v.arp_div != c->arp_div) m |= 8;
            }
        }
        ctl_cur = v;
    }
    if (m && !boot_active) {
        ctl_mask = m;
        frame_time = now;
        paint_priority = 0;
        cache = &saved_cache;
        draw_page(&frame_ble);
        ctl_arp_poll();
    }
    ctl_mask = 0;
    paint_flush();
    ctl_arp_poll();
}
#endif
