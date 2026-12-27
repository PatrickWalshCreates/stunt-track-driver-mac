# Hot Wheels Stunt Track Driver 1 and 2 for Apple Silicon

Play your own copies of *Hot Wheels Stunt Track Driver* (1998) and *Stunt Track Driver 2: Get'n Dirty* (2000) as native programs on an Apple Silicon Mac, rebuilt in C from your discs. No emulator, Wine or Rosetta.

**[Website](https://patrickwalshcreates.github.io/stunt-track-driver-mac/) · [Download for Mac](https://github.com/PatrickWalshCreates/stunt-track-driver-mac/releases/latest/download/Stunt-Track-Driver-Mac.dmg)** (version 0.1.0). A version for modern Windows is planned.

![The launcher, asking for a disc image of each game](docs/launcher.png)

This is an unofficial fan project, not affiliated with Mattel or the makers of the games. **It contains no game files.** You need an ISO image of your own English CDs; either game works without the other.

## Install

1. Open **Stunt-Track-Driver-Mac.dmg** and drag the app to Applications.
2. Open it. The app isn't notarized by Apple, so macOS blocks it the first time: open **System Settings → Privacy & Security**, scroll down and click **Open Anyway**.
3. Drop a disc image on the window, or click **Choose Disc**. If Apple's free Command Line Tools are missing, the launcher offers to install them first.
4. After about half a minute, click **Play**.

You need macOS 15 or later and 1.5 GB of free space while building. The finished games take about 520 and 620 MB. Tested on one Mac (M1 Pro) so far.

## Controls

| | Input | Action |
| --- | --- | --- |
| Driving | Up, Down | Go, brake |
| Driving | Left, Right | Steer |
| Driving | Mouse | Steer; left button goes, right button brakes |
| In the air | Arrow keys | Flip and spin |
| In the air | Shift, Ctrl | Roll |
| Anywhere | Esc | Skip a film, or go back |
| Anywhere | F1 | Picture, sound, controls, and **Extras → Open All Tracks**. The game waits while it is open |
| Anywhere | Cmd+F | Full screen or a window |

## What to expect

- The first game draws at its original 640 × 480; its rooms are films made at half that width. The second game's cars, tracks and menus are drawn by your graphics chip at up to 1920 × 1440, over its original films.
- Races in the second game run at 12 to 24 pictures a second, by the speed of your car. That is the original design: a faster car plays the track's film faster.
- Saves are in `~/Library/Application Support/Hot Wheels Stunt Track Driver` (and `… 2`). Updating or removing a game keeps them.

## Building the launcher

You need Apple's Command Line Tools and the app [Need for Speed Classics](https://github.com/PatrickWalshCreates/nfs-classics-pc-recompile) 0.2.1 in Applications, whose kit (the recompiler and its runtime) goes into this one. The scripts expect this repository in a folder called `Shared`, and write to `work` beside it:

```sh
mkdir stunt-track-driver && cd stunt-track-driver
git clone https://github.com/PatrickWalshCreates/stunt-track-driver-mac Shared
Shared/Launcher/package.sh                       # the app and its disk image, in work/release
Shared/Launcher/test.sh STD.iso STD2.iso         # tests them, from disc image to a running game
```

`KIT=<folder>` names another place for the kit.

## Thanks and license

By PatrickWalshCreates. Built with the original [NFS Classics for Apple Silicon](https://github.com/sanyokkua/nfs-classics-pc-recompile) project by Oleksandr Kostenko (sanyokkua), with guidance from a very helpful AI. GPL-3.0-or-later; see [LICENSE](LICENSE) and [NOTICE](NOTICE).

Hot Wheels is a trademark of Mattel, Inc.
