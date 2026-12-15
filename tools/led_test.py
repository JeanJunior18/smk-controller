"""
Teste de posição dos LEDs dos pads: aplica (LIVE, sem gravar na flash) um preset em que
cada pad tem uma cor diferente. Tire uma foto dos pads e compare com a tabela impressa.
    python tools/led_test.py            # aplica as cores
    python tools/led_test.py --restore  # volta para o preset do slot 0
"""
import argparse, os, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'contract'))
import mido
from contract import CMD, ERR, N_CHUNKS, KIND, MODE, control_index
import reference as R
import xps_v3

COLORS = [  # (nome, rgb) — pad 1..16
    ('vermelho', (255, 0, 0)), ('laranja', (255, 100, 0)), ('amarelo', (255, 220, 0)), ('verde-limão', (120, 255, 0)),
    ('verde', (0, 255, 0)), ('verde-água', (0, 255, 120)), ('ciano', (0, 255, 255)), ('azul-claro', (0, 120, 255)),
    ('azul', (0, 0, 255)), ('roxo', (120, 0, 255)), ('magenta', (255, 0, 255)), ('rosa', (255, 0, 120)),
    ('branco', (255, 255, 255)), ('branco fraco', (40, 40, 40)), ('apagado', (0, 0, 0)), ('vermelho fraco', (60, 0, 0)),
]


def find(names, match):
    hits = [n for n in names if match.lower() in n.lower()]
    if not hits: sys.exit(f'Porta "{match}" não encontrada: {names}')
    return hits[0]


def wait_ack(inp, cmd, timeout=2.0):
    end = time.time() + timeout
    while time.time() < end:
        for m in inp.iter_pending():
            if m.type == 'sysex':
                try:
                    c, pl = R.parse_frame([0xF0, *m.data, 0xF7])
                except ValueError:
                    continue
                if c == CMD['ACK'] and pl[0] == cmd: return pl[1]
        time.sleep(0.002)
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port', default='USB-Midi')
    ap.add_argument('--restore', action='store_true')
    a = ap.parse_args()
    with mido.open_input(find(mido.get_input_names(), a.port)) as inp, \
         mido.open_output(find(mido.get_output_names(), a.port)) as out:
        send = lambda f: out.send(mido.Message('sysex', data=f[1:-1]))
        if a.restore:
            send(R.frame(CMD['SELECT'], [0])); print('SELECT 0:', wait_ack(inp, CMD['SELECT'])); return
        p = xps_v3.build()
        for bank in (0, 1):
            for i, (_, rgb) in enumerate(COLORS):
                s = p['slots'][control_index('PAD', bank * 16 + i)]
                s.update(kind=KIND['CC'], mode=MODE['TRIGGER'], ch=15, param=102, max=0,
                         r=rgb[0], g=rgb[1], b=rgb[2])
        p['flags'] = 0
        b = R.encode_preset(p)
        for c in range(N_CHUNKS):
            send(R.chunk_frame(CMD['WRITE'], 7, c, b))
            if wait_ack(inp, CMD['WRITE']) != ERR['OK']: sys.exit(f'bloco {c} falhou')
        send(R.frame(CMD['LIVE'], [7]))
        print('LIVE:', 'ok' if wait_ack(inp, CMD['LIVE']) == ERR['OK'] else 'falhou')
        print('\nEsperado (fileira de cima = pads 1-8, de baixo = 9-16):')
        for row in (0, 8):
            print('  ' + ' | '.join(f'{row + i + 1}:{COLORS[row + i][0]}' for i in range(8)))
        print('\nTire uma foto dos pads. Depois: python tools/led_test.py --restore')


if __name__ == '__main__':
    main()
