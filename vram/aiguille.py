#!/usr/bin/env python3
"""Cache des codes secrets dans un long texte, demande au modèle de les retrouver, et compare les formats de cache.

  python3 vram/aiguille.py MODELE.gguf LIVRE.txt --ctx 16384

Le livre est n'importe quel long texte. « sans » : sans la calibration de Baobab, comme llama.cpp seul.
"""
import argparse, importlib.machinery, importlib.util, json, os, random, subprocess, time, urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
charge = importlib.machinery.SourceFileLoader('outil', str(ICI/'baobab-vram'))
outil = importlib.util.module_from_spec(importlib.util.spec_from_loader('outil', charge))
charge.exec_module(outil)
VILLES = '''Paris London Madrid Rome Berlin Vienna Lisbon Dublin Oslo Helsinki Warsaw Prague Athens Cairo Tunis Dakar Nairobi Lagos Lima Bogota Quito Havana
Boston Chicago Denver Seattle Toronto Montreal Tokyo Seoul Beijing Bangkok Hanoi Manila Jakarta Delhi Mumbai Sydney Perth Auckland'''.split()


def appelle(port, chemin, corps=None):
    r = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', json.dumps(corps).encode() if corps else None, {'Content-Type': 'application/json'})
    with urllib.request.urlopen(r, timeout=3600) as f:
        return json.load(f)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('modele', type=Path)
    p.add_argument('livre', type=Path)
    p.add_argument('--ctx', type=int, default=16384)
    p.add_argument('--port', type=int, default=8099)
    p.add_argument('--formats', default='f16/f16 q8_0/q8_0 sans:q4_0/q4_0 q4_0/q4_0 q4_0/q3_0 q3_0/q3_0')
    p.add_argument('--journal', type=Path, help='écrire ici chaque réponse')
    a, options = p.parse_known_args()
    hasard = random.Random(1)
    codes = {v: hasard.randrange(10000, 100000) for v in VILLES}
    livre, texte = a.livre.read_text(encoding='utf-8', errors='replace'), None
    print(f'{len(codes)} codes à retrouver, contexte de {a.ctx} jetons\n\n{"cache":14}{"calibration":>12}{"retrouvés":>12}{"jetons lus":>12}{"secondes":>10}', flush=True)
    for f in a.formats.split():
        sans, (k, v) = f.startswith('sans:'), f.removeprefix('sans:').split('/')
        cal = {} if sans or k == 'f16' else outil.calibration(a.modele)
        cmd = [outil.programme('llama-server'), '-m', a.modele, '-c', a.ctx, '-fa', 'on', '-ctk', k, '-ctv', v, '-np', 1, '-cram', 0, '-ngl', 999, '-fit', 'off',
               '--host', '127.0.0.1', '--port', a.port] + options
        t0, serveur = time.time(), subprocess.Popen([str(c) for c in cmd], env={**os.environ, **cal}, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            while True:
                try:
                    appelle(a.port, '/health')
                    break
                except OSError:
                    if serveur.poll() is not None:
                        raise SystemExit('le serveur n\'a pas démarré')
                    time.sleep(1)
            if not texte:  # le livre est coupé pour remplir le contexte, puis les codes y sont glissés à intervalles réguliers
                jetons = appelle(a.port, '/tokenize', {'content': livre[:a.ctx*8]})['tokens'][:a.ctx - 25*len(codes) - 300]
                lignes = appelle(a.port, '/detokenize', {'tokens': jetons})['content'].split('\n\n')
                for i, (ville, code) in reversed(list(enumerate(hasard.sample(list(codes.items()), len(codes))))):
                    lignes.insert(int((i + .5)/len(codes)*len(lignes)), f'The secret code of {ville} is {code}.')
                texte = '\n\n'.join(lignes)
            bons, lus = 0, 0
            for ville, code in codes.items():
                q = f'Here is a text.\n\n{texte}\n\nWhat is the secret code of {ville}? Answer with the number only.'
                r = appelle(a.port, '/v1/chat/completions', {'messages': [{'role': 'user', 'content': q}], 'max_tokens': 16, 'temperature': 0,
                                                             'cache_prompt': True, 'chat_template_kwargs': {'enable_thinking': False}})
                reponse, lus = r['choices'][0]['message']['content'] or '', max(lus, r['usage']['prompt_tokens'])
                bons += str(code) in reponse
                if a.journal:
                    with a.journal.open('a', encoding='utf-8') as j:
                        j.write(f'{a.modele.name}\t{f}\t{ville}\t{code}\t{reponse!r}\n')
            print(f'{k + "/" + v:14}{"oui" if cal else "non":>12}{bons:>8}/{len(codes)}{lus:>12}{time.time() - t0:>10.0f}', flush=True)
        finally:
            serveur.terminate()
            serveur.wait()


if __name__ == '__main__':
    main()
