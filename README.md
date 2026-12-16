# Upcoming

The play queue as Cover Flow, for [Q2 Pod](https://github.com/DiamondBond/q2-pod): the song playing, then the songs after it in the order they play, shuffled or not.

A card app for the Shanling Q2. Unzip `upcoming.zip` at the card's root (it holds one folder, `.upcoming`). It then appears in **Library → Apps** as **Upcoming**. It needs Q2 Pod 2.0.0 or later.

## Using it

- Open **Upcoming**. The covers open on the song playing; turn the wheel to see the songs after it.
- **Centre** plays the song in front. The covers open again on it.
- **Return** closes Upcoming.

The covers are the theme's own Cover Flow. Each song shows its album's picture from Cover Flow's files on the card, so an album that Cover Flow has not shown yet has the placeholder.

With a shuffle on, Upcoming shows the next 50 songs, as many as Q2 Pod tells an app. Without one, it shows up to 500. Songs that already played are not shown.

## Building

`make` builds `dist/upcoming.zip` with the Q2 sysroot at `~/.cache/q2/sysroot` (`make SYSROOT=...` for another place), the same as Q2 Pod's own card apps. `make check` runs the checks on this computer under ASan and UBSan.

The app reads `/tmp/q2-player` and `/tmp/q2-player.queue` and asks through `/tmp/q2-upcoming.player` (`player=1` in `q2app`), and answers its page over Q2SPOT/1 with the `covers` message. Both are in Q2 Pod's [docs/librespot.md](https://github.com/DiamondBond/q2-pod/blob/main/docs/librespot.md).
