"""
Grava um preset no SMK-37 (firmware SMK Controller) pela USB.
Uso:
    pip install mido python-rtmidi
    python tools/upload_preset.py              # XPS-10X v3 no slot 0 (marcado BOOT)
    python tools/upload_preset.py --slot 2
    python tools/upload_preset.py --list       # lista as portas MIDI
O SMK precisa estar ligado no PC. Feche o MidiSuite/editor que estiver usando a porta.
"""
import argparse, os, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'contract'))
import mido
from contract import CMD, ERR, N_CHUNKS, PRESET_SLOTS
import reference as R
import xps_v3

ERR_NAME = {v: k for k, v in ERR.items()}


def find(names, match):
    hits = [n for n in names if match.lower() in n.lower()]
    if not hits:
        sys.exit(f'Porta com "{match}" não encontrada. Use --list.')
    return hits[0]


def wait_reply(inp, want_cmd, timeout=2.0):
    end = time.time() + timeout
    while time.time() < end:
        for msg in inp.iter_pending():
            if msg.type != 'sysex':
                continue
            f = [0xF0, *msg.data, 0xF7]
            try:
                cmd, pl = R.parse_frame(f)
            except ValueError:
                continue
            if cmd == CMD['ACK'] and pl[0] == want_cmd:
                return pl[1]
            if cmd == want_cmd == CMD['IDENTIFY']:
                return pl
        time.sleep(0.002)
    return None


def send(out, frame):
    out.send(mido.Message('sysex', data=frame[1:-1]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--slot', type=int, default=0)
    ap.add_argument('--port', default='USB-Midi')
    ap.add_argument('--list', action='store_true')
    a = ap.parse_args()
    if a.list:
        print('Entradas:', mido.get_input_names()); print('Saídas:', mido.get_output_names()); return
    if not 0 <= a.slot < PRESET_SLOTS:
        sys.exit('slot 0..%d' % (PRESET_SLOTS - 1))

    preset = R.encode_preset(xps_v3.build())
    with mido.open_input(find(mido.get_input_names(), a.port)) as inp, \
         mido.open_output(find(mido.get_output_names(), a.port)) as out:
        send(out, R.frame(CMD['IDENTIFY'], []))
        ident = wait_reply(inp, CMD['IDENTIFY'])
        if ident is None:
            sys.exit('O SMK não respondeu. Ele está com a firmware SMK Controller e no modo controlador?')
        print('SMK firmware %d.%d.%d, schema %d' % tuple(ident[:4]))
        for c in range(N_CHUNKS):
            for attempt in range(3):
                send(out, R.chunk_frame(CMD['WRITE'], a.slot, c, preset))
                err = wait_reply(inp, CMD['WRITE'])
                if err == ERR['OK']:
                    break
            else:
                sys.exit(f'Bloco {c} falhou: {ERR_NAME.get(err, "sem resposta")}')
            print(f'\rEnviando {c + 1}/{N_CHUNKS}', end='', flush=True)
        print()
        send(out, R.frame(CMD['STORE'], [a.slot]))
        err = wait_reply(inp, CMD['STORE'], timeout=5)
        if err != ERR['OK']:
            sys.exit(f'STORE falhou: {ERR_NAME.get(err, "sem resposta")}')
        send(out, R.frame(CMD['SELECT'], [a.slot]))
        err = wait_reply(inp, CMD['SELECT'])
        print('Gravado no slot %d e selecionado.' % a.slot if err == ERR['OK'] else f'SELECT: {ERR_NAME.get(err)}')


if __name__ == '__main__':
    main()
