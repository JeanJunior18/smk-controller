"""Gera firmware/ctl/ctl_logo.inc (bitmaps 1-bit do frasco Asher Labs) a partir de um SVG.
    pip install cairosvg pillow
    python tools/make_logo.py caminho/para/favicon.svg
A firmware pinta os bits com o degradê #00DFD8 -> #007CF0."""
import io, os, re, sys
import cairosvg
from PIL import Image

svg = re.sub(r'<rect[^>]*/>', '', open(sys.argv[1], encoding='utf-8').read())   # sem o fundo
out = ['/* GERADO por tools/make_logo.py — não editar. Logo Asher Labs (frasco), 1 bit, MSB à esquerda. */']
for size in (32, 64):
    im = Image.open(io.BytesIO(cairosvg.svg2png(bytestring=svg.encode(), output_width=size,
                                                 output_height=size))).convert('RGBA')
    data = []
    for y in range(size):
        for x0 in range(0, size, 8):
            byte = 0
            for i in range(8):
                r, g, b, a = im.getpixel((x0 + i, y))
                if a > 110 and r + g + b > 120: byte |= 0x80 >> i
            data.append(byte)
    rows = [', '.join('0x%02X' % v for v in data[i:i + size // 8]) for i in range(0, len(data), size // 8)]
    out.append('static const uint8_t ctl_logo%d[%d] = {\n    %s\n};' % (size, len(data), ',\n    '.join(rows)))
path = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'firmware', 'ctl', 'ctl_logo.inc')
open(path, 'w', newline='\n').write('\n'.join(out) + '\n')
print('escrito', path)
