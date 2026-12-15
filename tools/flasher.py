"""
Monta web/gravar/index.html: nossa página em português com o painel de gravação do workbench da M-VAVE.
A lógica de gravação não muda: só o visual, os textos e o que aparece na tela.
    python tools/flasher.py build/src/build/official-web/pro/SMK37-Open-Source.html 0.7.1 "O que mudou." fonte.zip
"""
import html, json, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
read = lambda *p: open(os.path.join(ROOT, *p), encoding='utf-8').read()

HEAD = '''<title>Gravar a firmware SMK Controller | Asher Labs</title>
<meta name="description" content="Instale ou atualize a firmware SMK Controller no M-VAVE SMK-37 Pro pelo navegador.">
<link rel="icon" href="../img/flask.svg" type="image/svg+xml">
<link rel="preconnect" href="https://fonts.googleapis.com">
<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
<link href="https://fonts.googleapis.com/css2?family=Inter:wght@400;500;600;700&family=JetBrains+Mono:wght@400;500&display=swap" rel="stylesheet">
<link rel="stylesheet" href="../css/site.css">
'''


def replace_once(text, old, new):
    """Troca um trecho que tem de existir exatamente uma vez (se a M-VAVE mudar a página, o build para aqui)."""
    if text.count(old) != 1:
        raise SystemExit('Trecho encontrado %d vezes no workbench: %r' % (text.count(old), old[:80]))
    return text.replace(old, new)


def build(workbench, version, notes, source):
    body_at = workbench.index('<main>')
    head, body = workbench[:body_at], workbench[body_at:]
    head = re.sub(r'<style>.*?</style>\s*', '', head, flags=re.S)
    head = re.sub(r'<link rel="icon"[^>]*>\s*', '', head)
    head, n = re.subn(r'<title>.*?</title>\s*', lambda _: HEAD, head, flags=re.S)
    if n != 1: raise SystemExit('Título do workbench não encontrado.')
    head = replace_once(head, '<html lang="zh-CN">', '<html lang="pt-BR">')

    page = read('tools', 'flasher', 'page.html')
    for k, v in (('__VERSION__', version), ('__NOTES__', notes), ('__SOURCE__', source)):
        page = page.replace(k, html.escape(v))
    body = replace_once(body, '<main>', page + '<div id="workbench" hidden>')
    # o último </main> é o do workbench; os de page.html vêm antes
    end = body.rindex('</main>')
    body = body[:end] + '</div>' + body[end + len('</main>'):]

    pt = json.loads(read('tools', 'flasher', 'pt.json'))
    for key in pt:
        if key not in workbench: raise SystemExit('Tradução sem uso no workbench: ' + key)
    js = json.dumps(pt, ensure_ascii=False).replace('</', '<\\/')
    body = replace_once(body, 'globalThis.FM1I18n={',
        'Object.assign(messages,' + js + ');\n'
        '  patterns.unshift([/^固件内容校验失败：(.+)$/,m=>`Arquivo de firmware inválido: ${m[1]}. Recarregue a página.`],\n'
        '    [/^设备不属于此固件包：(.+)$/,m=>`Esta firmware não serve para o aparelho conectado: ${m[1]}`]);\n'
        '  globalThis.FM1I18n={')
    close = body.rindex('</html>')
    return head + body[:close] + '<script>\n' + read('tools', 'flasher', 'boot.js') + '</script>\n' + body[close:]


if __name__ == '__main__':
    src, version, notes, source = sys.argv[1:]
    out = os.path.join(ROOT, 'web', 'gravar', 'index.html')
    text = build(open(src, encoding='utf-8').read(), version, notes, source)
    with open(out, 'w', encoding='utf-8', newline='\n') as f: f.write(text)
    print('web/gravar/index.html: %d bytes' % len(text.encode('utf-8')))
