/* GERADO por contract/gen.py — não editar. Schema 2 */

#ifndef SMK_CONTRACT_H
#define SMK_CONTRACT_H

#define SMK_SCHEMA_VERSION           2
#define SMK_SYSEX_ID0                0x7D
#define SMK_SYSEX_ID1                0x53
#define SMK_SYSEX_ID2                0x4B
#define SMK_PRESET_SLOTS             8
#define SMK_CHUNK_SIZE               96
#define SMK_MAX_FRAME                1024
#define SMK_MAX_TX                   128
#define SMK_N_SLOTS                  67
#define SMK_SLOT_SIZE                56
#define SMK_SLOTS_OFFSET             32
#define SMK_CRC_OFFSET               3784
#define SMK_PRESET_SIZE              3786
#define SMK_N_CHUNKS                 40
#define SMK_STEPS_MAX                8
#define SMK_TMPL_MAX                 32
#define SMK_NAME_MAX                 16
#define SMK_CH_KEY                   0x10
#define SMK_CH_LEGACY                6
#define SMK_NO_BANK                  0x80
#define SMK_BUTTON_NONE              0xFF
#define SMK_DUAL_ON                  0x80
#define SMK_DUAL_SET                 0x40
#define SMK_DUAL_DEFAULT_CH          4
#define SMK_MASK_NSTEPS              2
#define SMK_PEDAL_ALL                0x027F
#define SMK_PEDAL_EXP_CC             11
#define SMK_PEDAL_CAL_MIN            20
#define SMK_GLOBALS_HDR              22
#define SMK_GLOBALS_HDR_LEN          9
#define SMK_GLOBALS_SIZE             65
#define SMK_EVENT_BUTTON_BASE        0x48
#define SMK_EVENT_KEY                0x60

enum {
    SMK_CMD_IDENTIFY = 0x01,
    SMK_CMD_READ = 0x10,
    SMK_CMD_WRITE = 0x11,
    SMK_CMD_STORE = 0x12,
    SMK_CMD_SELECT = 0x13,
    SMK_CMD_LIVE = 0x14,
    SMK_CMD_LEARN = 0x15,
    SMK_CMD_GLOBALS = 0x16,
    SMK_CMD_EVENT = 0x20,
    SMK_CMD_ACK = 0x7F,
};

enum {
    SMK_ERR_OK = 0x00,
    SMK_ERR_BAD_CRC = 0x01,
    SMK_ERR_BAD_SLOT = 0x02,
    SMK_ERR_BAD_SCHEMA = 0x03,
    SMK_ERR_BUSY = 0x04,
    SMK_ERR_BAD_LEN = 0x05,
    SMK_ERR_FLASH = 0x06,
    SMK_ERR_BAD_CMD = 0x07,
    SMK_ERR_INCOMPLETE = 0x08,
};

enum {
    SMK_KIND_OFF = 0x00,
    SMK_KIND_CC = 0x01,
    SMK_KIND_NOTE = 0x02,
    SMK_KIND_PROGRAM = 0x03,
    SMK_KIND_PITCHBEND = 0x04,
    SMK_KIND_CHAN_PRESSURE = 0x05,
    SMK_KIND_TEMPLATE = 0x06,
};

enum {
    SMK_MODE_ABS = 0x00,
    SMK_MODE_MOMENTARY = 0x01,
    SMK_MODE_TOGGLE = 0x02,
    SMK_MODE_CYCLE = 0x03,
    SMK_MODE_TRIGGER = 0x04,
};

enum {
    SMK_FLAG_INVERT = 0x01,
    SMK_FLAG_PICKUP = 0x02,
    SMK_FLAG_SUS_XPS = 0x04,
};

enum {
    SMK_PFLAG_BOOT = 0x01,
    SMK_PFLAG_CH_FOLLOW = 0x04,
};

enum {
    SMK_VEL_LINEAR = 0x00,
    SMK_VEL_SOFT = 0x01,
    SMK_VEL_HARD = 0x02,
    SMK_VEL_FIXED = 0x03,
};

enum {
    SMK_TOK_VAL = 0x80,
    SMK_TOK_VAL_HI4 = 0x81,
    SMK_TOK_VAL_LO4 = 0x82,
    SMK_TOK_STATUS_CH = 0x83,
    SMK_TOK_CHK_BEGIN = 0x84,
    SMK_TOK_CHK_ROLAND = 0x85,
    SMK_TOK_RAW = 0x86,
};

enum {
    SMK_MODEL_PRO = 0x00,
    SMK_MODEL_ELITE = 0x01,
};

/* Índice do primeiro slot de cada controle */
#define SMK_IDX_KNOB                 0
#define SMK_COUNT_KNOB               16
#define SMK_IDX_FADER                16
#define SMK_COUNT_FADER              8
#define SMK_IDX_PAD                  24
#define SMK_COUNT_PAD                32
#define SMK_IDX_PITCH                56
#define SMK_COUNT_PITCH              1
#define SMK_IDX_MOD                  57
#define SMK_COUNT_MOD                1
#define SMK_IDX_PEDAL                58
#define SMK_COUNT_PEDAL              1
#define SMK_IDX_PAD_PRESSURE         59
#define SMK_COUNT_PAD_PRESSURE       1
#define SMK_IDX_BUTTON               60
#define SMK_COUNT_BUTTON             7
/* Canais oferecidos no menu (0-based) */
#define SMK_CH_ALLOWED { 0, 1, 2, 3, 4, 5, 6, 9 }
#define SMK_CH_ALLOWED_N             8
/* Botões físicos que são slots BUTTON (na ordem dos slots) */
#define SMK_BUTTON_IDS { 6, 7, 8, 9, 255, 13, 14 }

/* Offsets dentro do slot */
#define SMK_S_KIND                   0
#define SMK_S_MODE                   1
#define SMK_S_CH                     2
#define SMK_S_PARAM                  3
#define SMK_S_MIN                    4
#define SMK_S_MAX                    5
#define SMK_S_FLAGS                  6
#define SMK_S_BANK_MSB               7
#define SMK_S_BANK_LSB               8
#define SMK_S_R                      9
#define SMK_S_G                      10
#define SMK_S_B                      11
#define SMK_S_NSTEPS                 12
#define SMK_S_TMPL_LEN               13
#define SMK_S_STEPS                  16
#define SMK_S_TMPL                   24

/* Offsets dentro do preset */
#define SMK_P_MAGIC                  0
#define SMK_P_SCHEMA                 4
#define SMK_P_FLAGS                  5
#define SMK_P_NAME                   6
#define SMK_P_KEY_CH                 22
#define SMK_P_VEL_CURVE              23
#define SMK_P_VEL_FIXED              24
#define SMK_P_OCTAVE                 25
#define SMK_P_TRANSPOSE              26
#define SMK_P_ARP_MODE               27
#define SMK_P_ARP_DIV                28
#define SMK_P_ARP_OCT                29
#define SMK_P_ARP_GATE               30
#define SMK_P_DUAL                   31

#endif
