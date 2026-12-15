"""
Ponte de desenvolvimento: SMK e XPS ligados no notebook.
Repassa todo o MIDI do SMK para o XPS e mostra qual controle físico gerou o quê.
    python tools/bridge.py                      # SMK "USB-Midi" -> XPS "JUNO-D"
    python tools/bridge.py --quiet              # só repassa, sem imprimir
Ctrl+C para sair (manda All Notes Off antes de fechar).
Feche o editor do XPS e outros programas que usem essas portas.
"""
import argparse, os, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'contract'))
import mido
from contract import CMD, CONTROLS, BUTTON_NAMES, EVENT_BUTTON_BASE, EVENT_KEY, N_SLOTS, SYSEX_ID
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


def find(names, match, exclude=()):
    hits = [n for n in names if match.lower() in n.lower() and not any(e.lower() in n.lower() for e in exclude)]
    if not hits: sys.exit(f'Porta "{match}" não encontrada: {names}')
    return hits[0]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--smk', default='USB-Midi')
    ap.add_argument('--xps', default='JUNO-D')
    ap.add_argument('--quiet', action='store_true')
    a = ap.parse_args()
    smk_in = mido.open_input(find(mido.get_input_names(), a.smk))
    smk_out = mido.open_output(find(mido.get_output_names(), a.smk))
    xps = mido.open_output(find(mido.get_output_names(), a.xps, exclude=('DAW',)))
    xps_in = mido.open_input(find(mido.get_input_names(), a.xps, exclude=('DAW',)))
    smk_out.send(mido.Message('sysex', data=R.frame(CMD['LEARN'], [0 if a.quiet else 1])[1:-1]))
    print(f'Ponte: {smk_in.name} -> {xps.name}. Mexa nos controles (Ctrl+C para sair).')
    try:
        while True:
            for msg in smk_in.iter_pending():
                if msg.type == 'sysex' and list(msg.data[:3]) == SYSEX_ID:
                    cmd, pl = R.parse_frame([0xF0, *msg.data, 0xF7])
                    if cmd == CMD['EVENT'] and not a.quiet:
                        idx, val = pl
                        if idx == EVENT_KEY: print(f'  >> TECLA id {val}')
                        elif idx >= EVENT_BUTTON_BASE: print(f'  >> BOTÃO id {idx - EVENT_BUTTON_BASE} {"apertou" if val else "soltou"}')
                        elif idx < N_SLOTS: print(f'  >> {slot_name(idx)} = {val}')
                    continue                       # protocolo do SMK não vai para o XPS
                if msg.type in ('clock', 'active_sensing'):
                    xps.send(msg); continue
                xps.send(msg)
                if not a.quiet: print('     MIDI', msg)
            for msg in xps_in.iter_pending():   # respostas do XPS (learn de tone) voltam para o SMK
                if msg.type == 'sysex' and msg.data[:1] == (0x41,):
                    smk_out.send(msg)
                    if not a.quiet: print('  << XPS', msg.hex()[:60], '...')
            time.sleep(0.001)
    except KeyboardInterrupt:
        pass
    finally:
        smk_out.send(mido.Message('sysex', data=R.frame(CMD['LEARN'], [0])[1:-1]))
        for ch in range(16):
            xps.send(mido.Message('control_change', channel=ch, control=123, value=0))
        for p in (smk_in, smk_out, xps, xps_in): p.close()


if __name__ == '__main__':
    main()
