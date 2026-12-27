# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds one game on the player's Mac from their own disc image.

  build_game.py <resources> <disc image> <build folder> <folder for the games> [std1|std2]

<resources> holds kit/ (the recompiler and its runtime) and port/ (this project's code). The disc says which game it
is; the last argument only insists on one. Progress goes to stdout as lines "P <percent> <text>", a failure as
"E <text>", "G <id>" once the game is known and "T <id>" once its title picture is in <folder>/<id>.bmp. The finished
app replaces an older one only at the very end, so a failed build never harms a working one.
"""
import hashlib, json, os, plistlib, shutil, struct, subprocess, sys
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path


class Problem(Exception):
    """Something the player can act on; shown as it is."""


def say(percent, text):
    print('P', percent, text, flush=True)


def run(args, what, **options):
    p = subprocess.run([str(a) for a in args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **options)
    if p.returncode:
        print(p.stdout.decode(errors='replace')[-4000:], flush=True)
        raise Problem(what)
    return p.stdout.decode(errors='replace')


def open_disc(path, games):
    from iso9660 import Disc, NotADisc
    try:
        disc = Disc(path)
    except (NotADisc, EOFError, struct.error, IndexError, UnicodeError):
        raise Problem('This isn’t a CD image this launcher can read, or the file is damaged.')
    for game in games:
        if game['mark'] in disc.files:
            return disc, game
    raise Problem('This isn’t a Hot Wheels Stunt Track Driver disc.')


def unpack(disc, game, target):
    """The files the original installer would have left, each checked."""
    say(2, 'Reading the disc image')
    import iscab
    cab, inside, wrong, missing = b'', {}, [], []
    try:
        if 'cab' in game:
            cab = disc.read(game['cab'])
            if hashlib.sha256(cab).hexdigest() == game['cab_sha256']:
                inside = {(e[0] + '/' + e[1]).lstrip('/'): e for e in iscab.entries(cab) if e[5]}
        total, done = sum(f[3] for f in game['files']), 0
        for where, name, to, size, digest in game['files']:
            out = target / to
            out.parent.mkdir(parents=True, exist_ok=True)
            if where == 'cab':
                if name not in inside:
                    wrong.append(name)
                    continue
                data = iscab.content(cab, *inside[name][2:])
                out.write_bytes(data)
                found = hashlib.sha256(data).hexdigest()
            else:
                if name not in disc.files:                  # an image made elsewhere may keep the long name
                    name = str(Path(name).parent / Path(to).name)
                if name not in disc.files:
                    missing.append(name)
                    continue
                h = hashlib.sha256()
                with out.open('wb') as f:
                    for piece in disc.pieces(*disc.files[name]):
                        f.write(piece)
                        h.update(piece)
                found = h.hexdigest()
            if found != digest:
                wrong.append(name)
            done += size
            say(2 + 13 * done // total, 'Reading the disc image')
    except (EOFError, KeyError, ValueError):
        raise Problem('This disc image is incomplete or damaged. Try making it again.')
    if wrong or missing:
        print('unexpected files:', wrong, 'missing files:', missing, flush=True)
        if game['exe'] in ' '.join(wrong) or 'cab' in game and not inside:
            raise Problem('This is a different release of ' + game['title'] + '. Only the original English disc is supported.')
        raise Problem('%d of the game’s files are damaged or missing in this disc image. Try making it again.' % len(wrong + missing))


def pcx_to_bmp(b):
    """An 8-bit PCX picture as a BMP."""
    x0, y0, x1, y1 = struct.unpack_from('<4H', b, 4)
    w, h, row = x1 - x0 + 1, y1 - y0 + 1, struct.unpack_from('<H', b, 66)[0]
    out, at = bytearray(), 128
    while len(out) < row * h:
        v = b[at]; at += 1
        if v >= 0xc0:
            out += bytes([b[at]]) * (v & 63); at += 1
        else:
            out.append(v)
    colours = b''.join(bytes((b[i + 2], b[i + 1], b[i], 0)) for i in range(len(b) - 768, len(b), 3))
    wide = (w + 3) & ~3
    pixels = b''.join(bytes(out[y * row:y * row + w]).ljust(wide, b'\0') for y in reversed(range(h)))
    return (b'BM' + struct.pack('<III', 54 + 1024 + len(pixels), 0, 54 + 1024)
            + struct.pack('<IiiHHIIiiII', 40, w, h, 1, 8, 0, len(pixels), 2835, 2835, 256, 0) + colours + pixels)


def make_icon(resources, build, game, picture):
    """From the title picture; the launcher's own icon if that fails."""
    folder, large = build / 'AppIcon.iconset', build / 'icon.png'
    folder.mkdir()
    try:
        run([resources.parent / 'MacOS/StuntTrackDriver', '--game-icon', game, picture, large], 'No icon.', timeout=30)
        for n in (16, 32, 128, 256, 512):
            run(['sips', '-z', n, n, large, '--out', folder / f'icon_{n}x{n}.png'], 'No icon.')
            run(['sips', '-z', 2 * n, 2 * n, large, '--out', folder / f'icon_{n}x{n}@2x.png'], 'No icon.')
        run(['iconutil', '-c', 'icns', folder, '-o', build / 'AppIcon.icns'], 'No icon.')
        return build / 'AppIcon.icns'
    except (Problem, OSError, subprocess.TimeoutExpired) as error:
        print('icon:', error, flush=True)
        return resources / 'AppIcon.icns'


def main(resources, image, build, games, only=None):
    kit, port = resources / 'kit', resources / 'port'
    sys.path.insert(0, str(port / 'tools'))
    manifest = json.loads((port / 'discs.json').read_text())
    disc, game = open_disc(image, manifest['games'])
    id_, title = game['id'], game['title']
    if only and only != id_:
        raise Problem('That is the disc of ' + title + '.')
    print('G', id_, flush=True)
    build.parent.mkdir(parents=True, exist_ok=True)
    if shutil.disk_usage(build.parent).free < 1500 * 1000 * 1000:
        raise Problem('Building needs 1.5 GB of free disk space.')
    if build.exists():
        shutil.rmtree(build)
    gen, objects, new = build / 'gen', build / 'objects', build / 'Game.app'
    contents = new / 'Contents'
    files = contents / 'Resources/game'
    for folder in (gen, objects, files, contents / 'MacOS', contents / 'Frameworks'):
        folder.mkdir(parents=True)
    # Work from a plain copy: a downloaded app may run from a read-only place, and Python could not
    # load the decoder library from there without a second Gatekeeper question.
    shutil.copytree(kit / 'recomp', build / 'recomp')
    for f in (port / 'recomp').glob('*.py'):
        shutil.copy(f, build / 'recomp')
    unpack(disc, game, files)
    games.mkdir(parents=True, exist_ok=True)
    picture = games / (id_ + '.bmp')
    picture.write_bytes(pcx_to_bmp((files / 'menudata/hwtitle.pcx').read_bytes()) if id_ == 'std1' else disc.read('setup/setup.bmp'))
    print('T', id_, flush=True)

    jobs = max(2, int(subprocess.run(['sysctl', '-n', 'hw.perflevel0.physicalcpu'], capture_output=True).stdout or 4))
    sdk = run(['xcrun', '--show-sdk-path'], 'Apple’s Command Line Tools are not working.').strip()
    say(16, 'Translating the game for Apple Silicon')
    args = ['/usr/bin/python3', '-E', '-s', '-B', build / 'recomp/x86lift.py', files / game['exe'], gen / 'rec.c',
            '--hooks', port / 'games' / id_ / 'hooks.txt']
    print(run(args, 'Translating the game failed.'), flush=True)

    clang = ['xcrun', 'clang', '-isysroot', sdk, '-arch', 'arm64', '-mmacosx-version-min=15.0', '-std=gnu11', '-w', '-fwrapv',
             '-fno-strict-aliasing', '-DNDEBUG', '-I', gen, '-I', kit / 'runtime', '-I', kit / 'runtime/x86',
             '-I', kit / 'runtime/glide', '-I', kit / 'overlay', '-I', port / 'runtime']
    ours = [kit / 'runtime/win32/main.c', *(port / 'games' / id_).glob('*.c'), *(port / 'runtime').glob('*.c')]
    sources = sorted([(f, '-O1') for f in gen.glob('*.c') if f.name.startswith('rec_')] + [(f, '-O2') for f in ours],
                     key=lambda s: -s[0].stat().st_size)

    def compile_(source):
        file, level = source
        run(clang + [level, '-c', file, '-o', objects / (file.stem + '.o')], 'Compiling ' + file.name + ' failed.')
    say(30, 'Compiling the game')
    with ThreadPoolExecutor(jobs) as pool:
        tasks = [pool.submit(compile_, s) for s in sources]
        for i, task in enumerate(as_completed(tasks), 1):
            task.result()
            say(30 + 60 * i // len(tasks), 'Compiling the game')

    say(91, 'Putting the game together')
    libraries = sorted((kit / 'Frameworks').glob('*.dylib'))
    sdl = [l for l in libraries if 'SDL3' in l.name]
    run(['xcrun', 'clang++', '-isysroot', sdk, '-arch', 'arm64', '-mmacosx-version-min=15.0', *sorted(objects.glob('*.o')),
         kit / 'lib/libpc_runtime.a', *sdl, '-Wl,-rpath,@executable_path/../Frameworks', '-lobjc', '-framework', 'Foundation',
         '-o', contents / 'MacOS' / id_], 'Linking the game failed.')
    for library in libraries:
        shutil.copy(library, contents / 'Frameworks')
    (contents / 'Info.plist').write_bytes(plistlib.dumps({
        'CFBundleExecutable': id_, 'CFBundleName': title, 'CFBundleIdentifier': 'stunttrackdrivermac.' + id_,
        'CFBundlePackageType': 'APPL', 'CFBundleShortVersionString': '1.0', 'CFBundleVersion': '1', 'CFBundleIconFile': 'AppIcon',
        'LSMinimumSystemVersion': '15.0', 'NSHighResolutionCapable': True, 'LSApplicationCategoryType': 'public.app-category.racing-games'}))
    shutil.copy(make_icon(resources, build, id_, picture), contents / 'Resources/AppIcon.icns')
    shutil.copytree(kit / 'licenses', contents / 'Resources/licenses')
    (contents / 'Resources/build.txt').write_text(manifest['build'] + '\n')
    run(['chmod', '-R', 'u+w', new], 'Preparing the app failed.')
    say(96, 'Signing the app')
    for item in [*(contents / 'Frameworks').glob('*.dylib'), new]:
        run(['codesign', '--force', '--sign', '-', item], 'Signing the app failed.')
    app, old = games / (title + '.app'), build / 'Old.app'
    if app.exists():
        app.rename(old)
    try:
        new.rename(app)
    except OSError:
        if old.exists():
            old.rename(app)
        raise
    shutil.rmtree(build, ignore_errors=True)
    say(100, 'Ready to play')


if __name__ == '__main__':
    try:
        main(*(Path(a).resolve() for a in sys.argv[1:5]), *sys.argv[5:6])
    except Problem as problem:
        print('E', problem, flush=True)
        sys.exit(1)
    except Exception as error:
        import traceback
        traceback.print_exc(file=sys.stdout)
        print('E The build stopped unexpectedly:', error, flush=True)
        sys.exit(1)
