"""Menus des deux lanceurs Windows : « lanceur.py modele [FICHIER.gguf] » et « lanceur.py jeux »."""
import importlib.machinery, importlib.util, os, subprocess, sys
from pathlib import Path

ICI = Path(__file__).resolve().parent
os.environ.setdefault('BAOBAB_LLAMA', str(ICI.parent/'programmes'))
sys.dont_write_bytecode = True
for flux in (sys.stdout, sys.stderr):
    flux.reconfigure(errors='replace')  # un nom de fichier que la console ne sait pas afficher ne doit pas tout arrêter


def charge(chemin):
    m = importlib.util.module_from_spec(importlib.util.spec_from_loader(chemin, importlib.machinery.SourceFileLoader(chemin, str(ICI/chemin))))
    m.__loader__.exec_module(m)
    return m


def demande(question, valide):
    while True:
        r = valide(input(question).strip())
        if r is not None:
            return r


def modele(fichier):
    def valide(x):
        f = Path(x.strip('" '))
        if f.is_file() and f.suffix.lower() == '.gguf':
            return f
        print('Ce n\'est pas un fichier .gguf :', f)
    f = valide(fichier) if fichier else None
    f = f or demande('Glissez ici le fichier .gguf du modèle, puis appuyez sur Entrée : ', valide)
    outil = [sys.executable, str(ICI/'vram/baobab-vram')]
    if not f.with_suffix('.bkv').exists():
        print('\nPremière fois avec ce modèle : Baobab l\'étudie, quelques minutes. Ce ne sera plus à refaire.\n', flush=True)
        if subprocess.run([*outil, 'calibrer', str(f), '--sans-mesure']).returncode:
            print('\nÉtude impossible : le modèle sera lancé avec les réglages ordinaires.', flush=True)
    subprocess.run([*outil, 'lancer', str(f)])


def choisit(question, liste):
    return liste[demande(question, lambda x: int(x) - 1 if x.isdigit() and 0 < int(x) <= len(liste) else None)]


def nombre(x):
    try:
        return max(1.0, float(x.replace(',', '.')))
    except ValueError:
        return None


def jeux():
    outil, vram = charge('jeux/baobab-unreal'), charge('vram/baobab-vram')
    trouves = {}
    for nom, dossier in outil.jeux():
        trouves[nom] = trouves.get(nom, False) or (dossier/('Engine.ini' + outil.SUFFIXE)).exists()
    noms = list(trouves)
    if not noms:
        print('Aucun jeu Unreal trouvé. Lancez votre jeu une fois, quittez-le, puis revenez ici.')
        return
    print('Jeux en solo seulement : certains anti-triche refusent les réglages modifiés.\n')
    for i, nom in enumerate(noms, 1):
        print(f'  {i}. {nom}{"   (déjà allégé par Baobab)" if trouves[nom] else ""}')
    nom = choisit('\nNuméro du jeu : ', noms)
    if trouves[nom] and demande('Tapez R pour remettre les réglages d\'origine, ou M pour les modifier : ', lambda x: x.upper() if x.upper() in ('R', 'M') else None) == 'R':
        a, fini = ['retirer', nom], f'C\'est fait : {nom} a retrouvé ses réglages d\'origine.'
    else:
        try:
            cartes = vram.appareils()
        except SystemExit:
            cartes = []
        for i, (_, carte, taille, _) in enumerate(cartes, 1):
            print(f'  Carte graphique {i} : {carte}, {taille/1024:.0f} Gio')
        if cartes:  # sur un portable, la carte intégrée annonce parfois plus de mémoire que celle qui sert aux jeux
            v = (cartes[0] if len(cartes) == 1 else choisit('Numéro de la carte qui sert aux jeux : ', cartes))[2]/1024
        else:
            v = demande('Mémoire de votre carte graphique, en Gio (par exemple 8) : ', nombre)
        t = int(v*1024/4)
        fort = demande(f'Mémoire laissée aux textures : 1 = conseillé ({t} Mio), 2 = fort, image un peu plus floue ({t//2} Mio) : ', lambda x: {'1': False, '2': True}.get(x))
        a = ['regler', nom, '--vram', f'{v:.1f}', '--textures', str(t//2 if fort else t)]
        fini = f'C\'est fait. Relancez {nom}.\nImage trop floue, ou aucun effet ? Revenez ici pour modifier ou enlever les réglages.'
    r = subprocess.run([sys.executable, str(ICI/'jeux/baobab-unreal'), *a], capture_output=True, text=True, encoding='utf-8', errors='replace')
    print('\n' + (fini if r.returncode == 0 else r.stdout + r.stderr))


if __name__ == '__main__':
    try:
        modele(sys.argv[2] if len(sys.argv) > 2 else '') if sys.argv[1] == 'modele' else jeux()
    except (KeyboardInterrupt, EOFError):
        pass
