"""
Calibração dos LEDs dos pads: acende UM LED por vez em branco; você aperta o pad que acendeu.
No fim grava firmware/patches/pad_led_map.json (LED k -> pad físico) e mostra o resultado.
Nada é gravado na flash do SMK (usa preset temporário/LIVE). Ao final volta para o slot 0.
    python tools/led_calibrate.py
Use o banco de pads 1 (LED do SEQ apagado).
"""
import argparse, json, os, sys, time
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
sys.path.insert(0, os.path.join(ROOT, 'contract'))
import mido
from contract import CMD, ERR, N_CHUNKS, KIND, MODE, control_index, SYSEX_ID
import reference as R
import xps_v3

PAD0 = control_index('PAD', 0)


def find(names, match):
    hits = [n for n in names if match.lower() in n.lower()]
    if not hits: sys.exit(f'Porta "{match}" não encontrada: {names}')
    return hits[0]


def frames(inp):
    for m in inp.iter_pending():
        if m.type == 'sysex' and list(m.data[:3]) == SYSEX_ID:
            try:
                yield R.parse_frame([0xF0, *m.data, 0xF7])
            except ValueError:
                pass


def wait_ack(inp, cmd, timeout=2.0):
    end = time.time() + timeout
    while time.time() < end:
        for c, pl in frames(inp):
            if c == CMD['ACK'] and pl[0] == cmd: return pl[1]
        time.sleep(0.002)
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port', default='USB-Midi')
    ap.add_argument('--level', type=int, default=255, help='brilho do branco (0-255)')
    a = ap.parse_args()
    with mido.open_input(find(mido.get_input_names(), a.port)) as inp, \
         mido.open_output(find(mido.get_output_names(), a.port)) as out:
        send = lambda f: out.send(mido.Message('sysex', data=f[1:-1]))
        base = xps_v3.build()
        base['flags'] = 0
        send(R.frame(CMD['LEARN'], [1])); wait_ack(inp, CMD['LEARN'])
        led_to_pad = {}
        try:
            for k in range(16):
                p = json.loads(json.dumps(base))
                for i in range(32):
                    s = p['slots'][PAD0 + i]
                    s.update(kind=KIND['CC'], mode=MODE['TRIGGER'], ch=15, param=102, max=0, r=0, g=0, b=0)
                p['slots'][PAD0 + k].update(r=a.level, g=a.level, b=a.level)
                b = R.encode_preset(p)
                for c in range(N_CHUNKS):
                    send(R.chunk_frame(CMD['WRITE'], 7, c, b))
                    if wait_ack(inp, CMD['WRITE']) != ERR['OK']: sys.exit(f'bloco {c} falhou')
                send(R.frame(CMD['LIVE'], [7])); wait_ack(inp, CMD['LIVE'])
                list(frames(inp))   # descarta eventos antigos
                print(f'[{k + 1:2}/16] Aperte o pad que está BRANCO agora (Ctrl+C cancela)...', end=' ', flush=True)
                pad = None
                while pad is None:
                    for c, pl in frames(inp):
                        if c == CMD['EVENT'] and PAD0 <= pl[0] < PAD0 + 32:
                            pad = (pl[0] - PAD0) % 16    # evento só sai no aperto
                    time.sleep(0.002)
                led_to_pad[k] = pad
                print(f'pad {pad + 1}')
        except KeyboardInterrupt:
            print('\ncancelado')
        finally:
            send(R.frame(CMD['LEARN'], [0]))
            send(R.frame(CMD['SELECT'], [0]))
        if len(led_to_pad) == 16:
            path = os.path.join(ROOT, 'firmware', 'patches', 'pad_led_map.json')
            json.dump({'led_to_pad': [led_to_pad[k] for k in range(16)]}, open(path, 'w'), indent=1)
            print('\nLED -> pad:', ' '.join(f'{k}->{led_to_pad[k] + 1}' for k in range(16)))
            dup = len(set(led_to_pad.values())) != 16
            print('ATENÇÃO: pads repetidos, refaça a calibração' if dup else f'Salvo em {path}')


if __name__ == '__main__':
    main()
