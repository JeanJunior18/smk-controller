"""
Organiza os presets gravados no SMK-37 (firmware SMK Controller) pela USB.

    pip install mido python-rtmidi
    python tools/presets.py ls                     # lista os 8 slots
    python tools/presets.py show 2                 # detalhes do slot 2 (pads, canal, velocity)
    python tools/presets.py backup meus.json       # salva todos os slots num arquivo
    python tools/presets.py restore meus.json      # grava de volta o que está no arquivo
    python tools/presets.py restore meus.json --only 0 3
    python tools/presets.py copy 2 5               # copia o slot 2 para o 5
    python tools/presets.py move 2 5               # copia 2 -> 5 e esvazia o 2 (vira o preset MINIMO)
    python tools/presets.py swap 0 3               # troca dois slots
    python tools/presets.py name 3 "IGREJA"        # renomeia (até 16 letras)
    python tools/presets.py boot 3                 # o slot 3 passa a abrir ao ligar (tira BOOT dos outros)
    python tools/presets.py factory 1              # grava o preset de fábrica Roland XPS no slot 1
    python tools/presets.py clear 4                # esvazia o slot 4 (vira o preset MINIMO, não abre ao ligar)
    python tools/presets.py select 2               # ativa o slot 2 agora

Slots no comando = número do preset na tela menos 1 (PRESET 1 = slot 0).
Feche o MidiSuite/workbench e o bridge.py antes: eles prendem a porta.
"""
import argparse, json, os, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'contract'))
import mido
from contract import (CMD, ERR, N_CHUNKS, CHUNK_SIZE, PRESET_SLOTS, PRESET_SIZE, CRC_OFFSET,
                      SLOTS_OFFSET, SLOT_SIZE, MAGIC, SCHEMA_VERSION, KIND, BUTTON_IDS, BUTTON_NAMES, BUTTON_NONE)
import reference as R

ERR_NAME = {v: k for k, v in ERR.items()}
CURVES = ['NORMAL', 'LEVE', 'PESADO', 'FIXA']
IDX_KNOB, IDX_FADER, IDX_PAD, IDX_BUTTON = 0, 16, 24, 60
OFF_NAME, OFF_FLAGS, NAME_MAX = 6, 5, 16


# ---------- porta / protocolo ----------
class Smk:
    def __init__(self, port):
        def find(names):
            hits = [n for n in names if port.lower() in n.lower()]
            if not hits:
                sys.exit(f'Porta com "{port}" não encontrada. Portas: {names}')
            return hits[0]
        self.inp = mido.open_input(find(mido.get_input_names()))
        self.out = mido.open_output(find(mido.get_output_names()))
        ident = self.request(R.frame(CMD['IDENTIFY'], []), CMD['IDENTIFY'])
        if ident is None:
            sys.exit('O SMK não respondeu. Ele está com a firmware SMK Controller?')
        self.version = '%d.%d.%d' % tuple(ident[:3])
        self.current = ident[5]

    def close(self):
        self.inp.close(); self.out.close()

    def request(self, frame, cmd, timeout=2.0):
        for _ in self.inp.iter_pending():
            pass
        self.out.send(mido.Message('sysex', data=frame[1:-1]))
        end = time.time() + timeout
        while time.time() < end:
            for msg in self.inp.iter_pending():
                if msg.type != 'sysex':
                    continue
                try:
                    c, pl = R.parse_frame([0xF0, *msg.data, 0xF7])
                except ValueError:
                    continue
                if c == CMD['ACK'] and pl[0] == cmd:
                    return ('ack', pl[1])
                if c == cmd:
                    return pl
            time.sleep(0.002)
        return None

    def read(self, slot):
        """Bytes do slot, ou None se estiver vazio/inválido."""
        b = bytearray(PRESET_SIZE)
        for c in range(N_CHUNKS):
            for _ in range(3):
                r = self.request(R.frame(CMD['READ'], [slot, c]), CMD['READ'])
                if r and r[0] != 'ack':
                    try:
                        s, ch, n, raw = R.parse_chunk(r)
                        b[c * CHUNK_SIZE:c * CHUNK_SIZE + len(raw)] = bytes(raw)
                        break
                    except ValueError:
                        pass
            else:
                sys.exit(f'Falha lendo o slot {slot}, bloco {c}.')
        return b if valid(b) else None

    def write(self, slot, b):
        for c in range(N_CHUNKS):
            for _ in range(3):
                r = self.request(R.chunk_frame(CMD['WRITE'], slot, c, b), CMD['WRITE'])
                if r == ('ack', ERR['OK']):
                    break
            else:
                sys.exit(f'Bloco {c} do slot {slot} falhou: {ERR_NAME.get(r and r[1], "sem resposta")}')
            print(f'\r  slot {slot}: {c + 1}/{N_CHUNKS}', end='', flush=True)
        r = self.request(R.frame(CMD['STORE'], [slot]), CMD['STORE'], timeout=5)
        print()
        if r != ('ack', ERR['OK']):
            sys.exit(f'Gravação do slot {slot} falhou: {ERR_NAME.get(r and r[1], "sem resposta")}')

    def globals(self):
        """Configurações do aparelho (bytes), ou None em firmware anterior à 0.10.0."""
        r = self.request(R.frame(CMD['GLOBALS'], []), CMD['GLOBALS'])
        return R.parse_globals(r) if r and r[0] != 'ack' else None

    def write_globals(self, raw):
        return self.request(R.globals_frame(1, list(raw)), CMD['GLOBALS'], timeout=5) == ('ack', ERR['OK'])

    def select(self, slot):
        return self.request(R.frame(CMD['SELECT'], [slot]), CMD['SELECT']) == ('ack', ERR['OK'])


# ---------- preset em bytes ----------
def valid(b):
    return (bytes(b[0:4]) == MAGIC and b[4] == SCHEMA_VERSION and
            R.crc16(b[:CRC_OFFSET]) == b[CRC_OFFSET] | (b[CRC_OFFSET + 1] << 8))


def seal(b):
    c = R.crc16(b[:CRC_OFFSET])
    b[CRC_OFFSET], b[CRC_OFFSET + 1] = c & 0xFF, c >> 8
    return b


def name_of(b):
    return bytes(b[OFF_NAME:OFF_NAME + NAME_MAX]).rstrip(b'\0').decode('ascii', 'replace')


def set_name(b, name):
    raw = name.upper().encode('ascii', 'replace')[:NAME_MAX]
    b[OFF_NAME:OFF_NAME + NAME_MAX] = raw + b'\0' * (NAME_MAX - len(raw))


def slot(b, i):
    return R.decode_slot(b[SLOTS_OFFSET + i * SLOT_SIZE:SLOTS_OFFSET + (i + 1) * SLOT_SIZE])


def tone_code(msb, lsb, pc):
    for g, lo, hi in (('A', 64, 64), ('B', 65, 66), ('C', 67, 76), ('D', 77, 78)):
        if msb == 71 and lo <= lsb <= hi:
            return '%s%04d' % (g, (lsb - lo) * 128 + pc + 1)
    return '-'


def pad_text(s):
    if s['kind'] == KIND['OFF']:
        return None
    if s['kind'] == KIND['PROGRAM']:
        nm = bytes(s['tmpl'][:min(s['tmpl_len'], 16)]).decode('ascii', 'replace')
        code = tone_code(s['bank_msb'], s['bank_lsb'], s['param'])
        return f"{nm or code:<14} {code:<6} {s['bank_msb']}/{s['bank_lsb']}/{s['param']}  {'teclas' if s['ch'] == 0x10 else 'P%d' % ((s['ch'] & 15) + 1)}"
    k = {v: n for n, v in KIND.items()}[s['kind']]
    return k if s['kind'] == KIND['TEMPLATE'] else f"{k} {s['param']}"


def summary(b):
    nb = [sum(1 for i in range(16) if slot(b, IDX_PAD + bank * 16 + i)['kind'] != 0) for bank in (0, 1)]
    return (f"{name_of(b):<16} {'BOOT' if b[OFF_FLAGS] & 1 else '    '}  "
            f"pads {nb[0]}+{nb[1]}")


def globals_text(g):
    s8 = lambda v: v - 256 if v > 127 else v
    return (f"canal das teclas {(g[0] & 15) + 1}, velocity {CURVES[g[1]] if g[1] < 4 else '?'} (fixa {g[2]}), "
            f"oitava {s8(g[3]):+d}, transpose {s8(g[4]):+d}")


def minimal():
    """Preset MINIMO, usado para esvaziar um slot: teclas, pitch, mod e pedal."""
    p = dict(flags=4, name='MINIMO', key_ch=0, vel_curve=0, vel_fixed=100, octave=0, transpose=0,
             slots=[R.empty_slot() for _ in range(67)])
    p['slots'][56].update(kind=KIND['PITCHBEND'])
    p['slots'][57].update(kind=KIND['CC'], param=1)
    p['slots'][58].update(kind=KIND['CC'], param=64, mode=1)
    return bytearray(R.encode_preset(p))


# ---------- comandos ----------
def cmd_ls(smk, a):
    print(f'SMK firmware {smk.version}, ativo: ' +
          (f'PRESET {smk.current + 1}' if smk.current < PRESET_SLOTS else 'padrão embutido'))
    g = smk.globals()
    if g:
        print('Configurações (todos os presets): ' + globals_text(g))
    for s in range(PRESET_SLOTS):
        b = smk.read(s)
        mark = '>' if s == smk.current else ' '
        print(f'{mark} PRESET {s + 1} (slot {s}): ' + (summary(b) if b else '(vazio)'))


def cmd_show(smk, a):
    b = smk.read(a.slot) or sys.exit(f'Slot {a.slot} vazio.')
    print(f'PRESET {a.slot + 1} (slot {a.slot}): {summary(b)}')
    for bank in (0, 1):
        print(f'  Pads banco {bank + 1}:')
        for i in range(16):
            t = pad_text(slot(b, IDX_PAD + bank * 16 + i))
            if t:
                print(f'    pad {i + 1:>2}: {t}')
    print('  Botões:')
    for n, nm in enumerate(BUTTON_NAMES):
        t = pad_text(slot(b, IDX_BUTTON + n))
        if t and BUTTON_IDS[n] != BUTTON_NONE:
            print(f'    {nm:<12} {t}')


def cmd_backup(smk, a):
    data = {'firmware': smk.version, 'schema': SCHEMA_VERSION, 'slots': {}}
    for s in range(PRESET_SLOTS):
        b = smk.read(s)
        if b:
            data['slots'][str(s)] = {'name': name_of(b), 'hex': bytes(b).hex()}
            print(f'  slot {s}: {name_of(b)}')
    g = smk.globals()
    if g:
        data['globals'] = bytes(g).hex()
    with open(a.file, 'w') as f:
        json.dump(data, f, indent=1)
    print(f'{len(data["slots"])} presets salvos em {a.file}')


def cmd_restore(smk, a):
    data = json.load(open(a.file))
    for s, item in sorted(data['slots'].items(), key=lambda kv: int(kv[0])):
        s = int(s)
        if a.only and s not in a.only:
            continue
        b = bytearray(bytes.fromhex(item['hex']))
        if not valid(b):
            print(f'  slot {s}: arquivo inválido, pulei')
            continue
        smk.write(s, b)
    if data.get('globals') and not a.only and smk.globals():
        print('Configurações restauradas.' if smk.write_globals(bytes.fromhex(data['globals'])) else 'Falhou ao restaurar as configurações.')


def cmd_copy(smk, a, move=False):
    b = smk.read(a.src) or sys.exit(f'Slot {a.src} vazio.')
    if not move and b[OFF_FLAGS] & 1:
        b[OFF_FLAGS] &= ~1                      # a cópia não abre ao ligar: o BOOT fica só no original
        seal(b)
    smk.write(a.dst, b)
    if move:
        smk.write(a.src, minimal())
    print(f'Slot {a.src} {"movido" if move else "copiado"} para o {a.dst}.')


def cmd_swap(smk, a):
    x, y = smk.read(a.a), smk.read(a.b)
    smk.write(a.a, y or minimal())
    smk.write(a.b, x or minimal())
    print(f'Slots {a.a} e {a.b} trocados.')


def cmd_name(smk, a):
    b = smk.read(a.slot) or sys.exit(f'Slot {a.slot} vazio.')
    set_name(b, a.name)
    smk.write(a.slot, seal(b))
    print(f'Slot {a.slot} agora se chama {name_of(b)}.')


def cmd_boot(smk, a):
    for s in range(PRESET_SLOTS):
        b = smk.read(s)
        if not b:
            continue
        want = 1 if s == a.slot else 0
        if (b[OFF_FLAGS] & 1) != want:
            b[OFF_FLAGS] = (b[OFF_FLAGS] & ~1) | want
            smk.write(s, seal(b))
    print(f'O slot {a.slot} abre ao ligar.')


def cmd_factory(smk, a):
    import xps_v3
    b = bytearray(R.encode_preset(xps_v3.build()))
    if not a.boot:
        b[OFF_FLAGS] &= ~1
        seal(b)
    smk.write(a.slot, b)
    print(f'Preset de fábrica Roland XPS no slot {a.slot}.')


def cmd_clear(smk, a):
    smk.write(a.slot, minimal())
    print(f'Slot {a.slot} esvaziado (preset MINIMO).')


def cmd_select(smk, a):
    print('Ativo.' if smk.select(a.slot) else 'Falhou (slot vazio?).')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--port', default='USB-Midi')
    sub = ap.add_subparsers(dest='cmd', required=True)
    S = lambda s: (int(s) if 0 <= int(s) < PRESET_SLOTS else ap.error(f'slot 0..{PRESET_SLOTS - 1}'))
    sub.add_parser('ls')
    p = sub.add_parser('show'); p.add_argument('slot', type=S)
    p = sub.add_parser('backup'); p.add_argument('file')
    p = sub.add_parser('restore'); p.add_argument('file'); p.add_argument('--only', type=S, nargs='*')
    for c in ('copy', 'move'):
        p = sub.add_parser(c); p.add_argument('src', type=S); p.add_argument('dst', type=S)
    p = sub.add_parser('swap'); p.add_argument('a', type=S); p.add_argument('b', type=S)
    p = sub.add_parser('name'); p.add_argument('slot', type=S); p.add_argument('name')
    p = sub.add_parser('boot'); p.add_argument('slot', type=S)
    p = sub.add_parser('factory'); p.add_argument('slot', type=S); p.add_argument('--boot', action='store_true')
    p = sub.add_parser('clear'); p.add_argument('slot', type=S)
    p = sub.add_parser('select'); p.add_argument('slot', type=S)
    a = ap.parse_args()

    smk = Smk(a.port)
    try:
        {'ls': cmd_ls, 'show': cmd_show, 'backup': cmd_backup, 'restore': cmd_restore,
         'copy': cmd_copy, 'move': lambda s, a: cmd_copy(s, a, move=True), 'swap': cmd_swap,
         'name': cmd_name, 'boot': cmd_boot, 'factory': cmd_factory, 'clear': cmd_clear,
         'select': cmd_select}[a.cmd](smk, a)
    finally:
        smk.close()


if __name__ == '__main__':
    main()
