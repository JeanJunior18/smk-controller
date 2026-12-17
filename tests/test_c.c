/* gcc -std=c99 -Wall -Wextra -Werror -I firmware/contract tests/test_c.c firmware/contract/smk_proto.c */
#include <stdio.h>
#include <string.h>
#include "smk_proto.h"
#include "vectors.h"
#include "smk_default_preset.inc"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { ++fails; printf("FALHA %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
    uint8_t buf[2048], back[2048];
    CHECK(smk_crc16((const uint8_t *)"123456789", 9, 0xFFFF) == V_CRC_EXPECT, "crc");

    for (size_t i = 0; i < sizeof V_PACK / sizeof *V_PACK; ++i) {
        int n = smk_pack7(V_PACK[i].raw, V_PACK[i].nraw, buf, sizeof buf);
        CHECK(n == (int)V_PACK[i].npacked && !memcmp(buf, V_PACK[i].packed, (size_t)n), "pack %zu", i);
        int m = smk_unpack7(buf, (size_t)n, back, sizeof back);
        CHECK(m == (int)V_PACK[i].nraw && !memcmp(back, V_PACK[i].raw, (size_t)m), "unpack %zu", i);
    }

    for (size_t i = 0; i < sizeof V_TMPL / sizeof *V_TMPL; ++i) {
        int n = smk_template_render(V_TMPL[i].t, V_TMPL[i].nt, V_TMPL[i].v, V_TMPL[i].ch, buf, sizeof buf);
        CHECK(n == (int)V_TMPL[i].nout && !memcmp(buf, V_TMPL[i].out, (size_t)n), "template %zu", i);
    }

    CHECK(smk_preset_check(V_PRESET, sizeof V_PRESET) == SMK_ERR_OK, "preset check");
    CHECK(!memcmp(V_PRESET, smk_default_preset, sizeof V_PRESET), "default preset");

    for (size_t i = 0; i < sizeof V_SLOT / sizeof *V_SLOT; ++i) {
        const uint8_t *s = V_SLOT[i].slot ? V_SLOT[i].slot
                         : V_PRESET + SMK_SLOTS_OFFSET + (size_t)V_SLOT[i].index * SMK_SLOT_SIZE;
        uint8_t key = V_SLOT[i].slot ? 6 : V_PRESET[SMK_P_KEY_CH];
        int n = smk_slot_render(s, V_SLOT[i].v, key, buf, sizeof buf);
        CHECK(n == (int)V_SLOT[i].nout && !memcmp(buf, V_SLOT[i].out, (size_t)n), "slot vetor %zu (idx %d v %d)", i, V_SLOT[i].index, V_SLOT[i].v);
    }

    for (size_t i = 0; i < sizeof V_PEDAL / sizeof *V_PEDAL; ++i) {
        CHECK(smk_slot_mask(V_PEDAL[i].slot, 6) == V_PEDAL[i].mask, "pedal canais %zu", i);
        for (unsigned r = 0; r < 128; ++r) CHECK(smk_pedal_exp(V_PEDAL[i].slot, r) == V_PEDAL[i].exp[r], "pedal exp %zu cru %u", i, r);
    }

    /* Configurações do aparelho */
    { uint8_t g[SMK_GLOBALS_SIZE], back[SMK_GLOBALS_SIZE], gcmd; const uint8_t *gp; size_t gn;
      static uint8_t pr[SMK_PRESET_SIZE];
      smk_globals_get(V_PRESET, g);
      int k = smk_frame_globals(1, g, buf, sizeof buf);
      CHECK(k == (int)sizeof V_GLOBALS && !memcmp(buf, V_GLOBALS, sizeof V_GLOBALS), "frame GLOBALS");
      CHECK(!smk_frame_parse(buf, (size_t)k, &gcmd, &gp, &gn) && smk_globals_parse(gp, gn, back) == SMK_ERR_OK && !memcmp(g, back, sizeof g), "parse GLOBALS");
      smk_globals_put(pr, back); smk_globals_get(pr, back); CHECK(!memcmp(g, back, sizeof g), "globals put/get");
      buf[12] ^= 1; smk_frame_parse(buf, (size_t)k, &gcmd, &gp, &gn);
      CHECK(smk_globals_parse(gp, gn, back) == SMK_ERR_BAD_CRC && smk_globals_parse(gp, gn - 3, back) == SMK_ERR_BAD_LEN, "GLOBALS corrompido"); }

    /* Frames: gerar idênticos e reconstruir o preset */
    static uint8_t rebuilt[SMK_PRESET_SIZE];
    for (unsigned c = 0; c < SMK_N_CHUNKS; ++c) {
        int n = smk_frame_chunk(SMK_CMD_WRITE, 2, (uint8_t)c, V_PRESET, buf, sizeof buf);
        CHECK(n == (int)V_FRAMES[c].n && !memcmp(buf, V_FRAMES[c].f, (size_t)n), "frame %u", c);
        uint8_t cmd, slot, chunk; const uint8_t *pl; size_t plen;
        CHECK(smk_frame_parse(buf, (size_t)n, &cmd, &pl, &plen) == 0 && cmd == SMK_CMD_WRITE, "parse %u", c);
        CHECK(smk_chunk_apply(pl, plen, rebuilt, &slot, &chunk) == SMK_ERR_OK && slot == 2 && chunk == c, "apply %u", c);
    }
    CHECK(!memcmp(rebuilt, V_PRESET, SMK_PRESET_SIZE), "rebuild");

    /* Corrupção é detectada */
    int n = smk_frame_chunk(SMK_CMD_WRITE, 0, 0, V_PRESET, buf, sizeof buf);
    buf[20] ^= 0x01;
    { uint8_t cmd; const uint8_t *pl; size_t plen;
      smk_frame_parse(buf, (size_t)n, &cmd, &pl, &plen);
      CHECK(smk_chunk_apply(pl, plen, rebuilt, 0, 0) == SMK_ERR_BAD_CRC, "crc corrompido"); }
    uint8_t bad[] = { 0x83 };
    CHECK(smk_template_render(bad, 1, 0, 0, buf, sizeof buf) == -1, "template truncado");
    uint8_t bad2[] = { 0x85 };
    CHECK(smk_template_render(bad2, 1, 0, 0, buf, sizeof buf) == -1, "chk sem begin");

    printf(fails ? "C: %d falha(s)\n" : "C: tudo ok\n", fails);
    return fails != 0;
}
