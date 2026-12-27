# SPDX-License-Identifier: GPL-3.0-or-later
"""make_manifest.py <STD.iso> <STD2.iso>: writes Launcher/discs.json, the checksums of the supported discs' files and
where each belongs in the installed game. Developers only. It records no game content."""
import hashlib, json, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
from iso9660 import Disc
import iscab

sha = lambda b: hashlib.sha256(b).hexdigest()
one, two = Disc(sys.argv[1]), Disc(sys.argv[2])
LONG = {'ugroundh.plz': 'ugroundhi.plz'}        # a name the disc's own table shortens
files1 = [['disc', n, n[len('setup/hot98/'):], one.files[n][1], sha(one.read(n))]
          for n in sorted(one.files) if n.startswith('setup/hot98/')]
files2 = []
for n in sorted(two.files):
    if n.startswith('setup/hot2000/'):
        folder, _, name = n[len('setup/hot2000/'):].rpartition('/')
        files2.append(['disc', n, folder + '/' + LONG.get(name, name), two.files[n][1], sha(two.read(n))])
cab = two.read('setup/data1.cab')
for d, name, flags, size, packed, data in iscab.entries(cab):
    low = name.lower()
    if d:
        to = 'data/%s/%s' % (d.lower(), low)
    elif low in ('stunt2.exe', 'conf.str'):
        to = low
    elif low in ('track.bin', 'carwheel.bin'):
        to = 'data/game/' + low
    elif low.endswith(('.cag', '.wok')):
        to = 'data/' + low
    else:                                       # the registration program, the settings tool
        continue
    files2.append(['cab', (d + '/' + name).lstrip('/'), to, size, sha(iscab.content(cab, flags, size, packed, data))])
games = [
    dict(id='std1', title='Hot Wheels Stunt Track Driver', exe='stunt.exe', mark='setup/hot98/stunt.exe', files=files1),
    dict(id='std2', title='Hot Wheels Stunt Track Driver 2', exe='stunt2.exe', mark='setup/hot2000/data/intro/intro.plz',
         cab='setup/data1.cab', cab_sha256=sha(cab), files=files2)]
out = Path(__file__).parent.parent / 'Launcher/discs.json'
out.write_text('{"build": "dev", "games": [\n' + ',\n'.join(
    json.dumps({k: v for k, v in g.items() if k != 'files'})[:-1] + ', "files": [\n' + ',\n'.join(map(json.dumps, g['files'])) + ']}'
    for g in games) + ']}\n')
print(out, len(files1), len(files2))
