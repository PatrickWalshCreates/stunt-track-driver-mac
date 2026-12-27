#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# End-to-end test of work/release: ./test.sh <STD.iso> <STD2.iso>. Uses a throwaway home folder, opens windows briefly.
set -u
full() { echo "$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"; }
one=$(full "$1"); two=$(full "$2"); cd "$(dirname "$0")/../.."
T=$(cd "$(mktemp -d "${TMPDIR:-/tmp}/hwstd.XXXXXX")" && pwd); mkdir "$T/home" "$T/volume" "$T/bad"
fail=0; check() { if eval "$2"; then echo "PASS: $1"; else echo "FAIL: $1"; fail=1; fi; }
cp work/release/Stunt-Track-Driver-Mac.dmg "$T/d.dmg"
hdiutil attach -quiet -nobrowse -readonly -mountpoint "$T/volume" "$T/d.dmg" || { echo 'cannot mount'; exit 1; }
A="$T/volume/Stunt Track Driver.app"; R="$A/Contents/Resources"; L="$A/Contents/MacOS/StuntTrackDriver"
home="$T/home/Library/Application Support"; games="$home/Stunt Track Driver/Games"
G1="$games/Hot Wheels Stunt Track Driver.app"; G2="$games/Hot Wheels Stunt Track Driver 2.app"
run() { env HOME="$T/home" CFFIXED_USER_HOME="$T/home" HWSTD_TRACE=1 NFSPC_MUTE=1 "$@" 2>>"$T/trace" & pid=$!; }
until_in() { for ((i = 0; i < $3 * 4; i++)); do grep -q "$2" "$1" 2>/dev/null && return 0; sleep .25; done; return 1; }
gone() { for ((i = 0; i < $2 * 4; i++)); do kill -0 "$1" 2>/dev/null || return 0; sleep .25; done; return 1; }
playing() { pgrep -f "$T/home/.*/MacOS/$1" >/dev/null; }
builder() { /usr/bin/python3 -E -s -B "$R/build_game.py" "$R" "$1" "$T/bad/$2" "$T/bad/$2.games" >"$T/bad/$2.log" 2>&1; }

# Bad images, while the first real build runs.
head -c 3000000 /dev/urandom >"$T/bad/noise.iso"; head -c 150000000 "$one" >"$T/bad/short.iso"; cp "$two" "$T/bad/scratched.iso"
printf 'scratch' | dd of="$T/bad/scratched.iso" bs=1 seek=400000000 conv=notrunc 2>/dev/null
(builder "$T/bad/noise.iso" noise; builder "$T/bad/short.iso" short; builder "$T/bad/scratched.iso" scratched) & bad=$!
for n in 1 2; do
  [ $n = 1 ] && iso=$one || iso=$two; g=G$n; : >"$T/trace"; SECONDS=0
  run "$L" --build "$iso"; until_in "$T/trace" 'launcher\] ready' 240; took=$SECONDS
  check "game $n built from the disk image in ${took}s" '[[ -x "${!g}/Contents/MacOS/std$n" ]] && codesign --verify "${!g}"'
  kill $pid; wait $pid 2>/dev/null
done
wait $bad
check 'the build folder is gone' '[[ ! -e "$home/Stunt Track Driver/Build" ]]'
check 'noise is refused with an explanation' 'grep -q "^E This isn" "$T/bad/noise.log"'
check 'a cut-off image is refused with an explanation' 'grep -q "^E This" "$T/bad/short.log"'
check 'a scratched image is refused with an explanation' 'grep -q "^E 1 of the game" "$T/bad/scratched.log"'

# Each game starts, the launcher closes, and the game ends by itself.
for n in 1 2; do
  title="Hot Wheels Stunt Track Driver"; [ $n = 2 ] && title="$title 2"; log="$home/$title/logs/game.log"
  : >"$T/trace"; run env NFSPC_SECONDS=14 "$L" --play std$n
  until_in "$T/trace" 'launcher\] closed' 20; gone $pid 5
  check "game $n: the launcher closes and the game goes on" 'playing std$n && [[ -s "$log" ]]'
  for ((i = 0; i < 100; i++)); do playing std$n || break; sleep .25; done
  check "game $n ends on its own, and nothing comes back" '! playing std$n && ! pgrep -f "$A/Contents/MacOS" >/dev/null && ! grep -q fatal "$log" && grep -q "frames presented" "$log"'
done

# A crash, at once and after the launcher has closed. The game turns into the launcher, whose trace is then in the game's log.
log="$home/Hot Wheels Stunt Track Driver/logs/game.log"
: >"$T/trace"; run "$L" --play std1; until_in "$T/trace" closed 20; gone $pid 5; pkill -SEGV -f "$T/home/.*/MacOS/std1"
until_in "$log" 'launcher\] problem' 20
check 'a crash reopens the launcher' 'pgrep -f "$A/Contents/MacOS/.*--crashed" >/dev/null && grep -q "stopped unexpectedly" "$log" && [[ -s "${log%/*}/last-crash.log" ]]'
pkill -f "$A/Contents/MacOS/.*--crashed"

# Cancelling a rebuild keeps the working game.
before=$(stat -f %i "$G2"); : >"$T/trace"; run "$L" --build "$two"; until_in "$T/trace" building 20; sleep 5; kill $pid; wait $pid 2>/dev/null
check 'an interrupted rebuild keeps the game' '[[ $(stat -f %i "$G2") == "$before" ]] && codesign --verify "$G2"'
sleep 2; hdiutil detach -quiet "$T/volume" || hdiutil detach -quiet -force "$T/volume"
echo "files kept in $T"; exit $fail
