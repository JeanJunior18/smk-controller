"""
Monitor do SMK Controller: liga o LEARN e mostra qual controle físico é qual,
e o MIDI que sai dele. Ctrl+C para sair.
    python tools/monitor.py --port "USB-Midi"
"""
import argparse, os, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'contract'))
import mido
from contract import CMD, CONTROLS, BUTTON_NAMES, EVENT_BUTTON_BASE, EVENT_KEY, N_SLOTS
import reference as R


def slot_name(i):
    base = 0
    for name, count in CONTROLS:
        if i < base + count:
            k = i - base
            if name == 'KNOB': return f'KNOB banco {k // 8 + 1} K{k % 8 + 1}'
            if name == 'FADER': return f'FADER banco {k // 4 + 1} F{k % 4 + 1}'
            if name == 'PAD': return f'PAD banco {k // 16 + 1} P{k % 16 + 1}'
            if name == 'BUTTON': return f'BOTÃO {BUTTON_NAMES[k]}'
            return name
        base += count
    return f'slot {i}'


def find(names, match):
    hits = [n for n in names if match.lower() in n.lower()]
    if not hits: sys.exit(f'Porta "{match}" não encontrada: {names}')
    return hits[0]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port', default='USB-Midi')
    a = ap.parse_args()
    with mido.open_input(find(mido.get_input_names(), a.port)) as inp, \
         mido.open_output(find(mido.get_output_names(), a.port)) as out:
        out.send(mido.Message('sysex', data=R.frame(CMD['LEARN'], [1])[1:-1]))
        print('LEARN ligado. Mexa nos controles (Ctrl+C para sair).')
        try:
            while True:
                for msg in inp.iter_pending():
                    if msg.type == 'sysex':
                        try:
                            cmd, pl = R.parse_frame([0xF0, *msg.data, 0xF7])
                        except ValueError:
                            print('sysex', msg.hex()); continue
                        if cmd == CMD['EVENT']:
                            idx, val = pl
                            if idx == EVENT_KEY: print(f'  >> TECLA id {val}')
                            elif idx >= EVENT_BUTTON_BASE: print(f'  >> BOTÃO id {idx - EVENT_BUTTON_BASE} {"apertou" if val else "soltou"}')
                            elif idx < N_SLOTS: print(f'  >> {slot_name(idx)} = {val}')
                        continue
                    print('MIDI', msg)
                time.sleep(0.002)
        except KeyboardInterrupt:
            pass
        finally:
            out.send(mido.Message('sysex', data=R.frame(CMD['LEARN'], [0])[1:-1]))


if __name__ == '__main__':
    main()
