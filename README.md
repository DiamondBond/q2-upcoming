# Upcoming

The play queue as Cover Flow, for [Q2 Pod](https://github.com/DiamondBond/q2-pod): what played, what plays and what plays next, by song, album or folder, shuffled or not.

A card app for the Shanling Q2. Unzip `upcoming.zip` at the card's root (it holds one folder, `.upcoming`). It then appears in **Library → Apps** as **Upcoming**. It needs Q2 Pod 2.0.0 or later, and 2.0.4 for the songs that played and the hold menu.

## Using it

Open **Upcoming** and choose how to see the queue:

- **Songs**: a cover for each song.
- **Albums**: a cover for each album in the queue.
- **Folders**: a cover for each folder.

The covers open on the song that plays. The songs that played before it are to its left, and the songs that play after it are to its right, in the order they play.

- **Centre** plays the song in front, or the first song of the album or folder. The covers stay open.
- Hold **Play/Pause** on a cover for its menu:
  - **Play Next** puts the song, or all the songs of the album or folder, after the song that plays. For an album or a folder the menu says how many songs.
  - **Remove from Queue** takes them out of the queue. The files stay on the card.
- **Return** goes back.

The covers are the theme's own Cover Flow. Each cover is the album's picture from Cover Flow's files on the card, so an album that Cover Flow has not shown yet has the placeholder.

With a shuffle from the Library or the hold menu, Upcoming shows up to 50 songs each way, as many as Q2 Pod tells an app. With the Shuffle button on Now Playing, Q2 Pod picks each song as it goes, so there is one song after the one that plays. With no shuffle, Upcoming shows the 50 songs before and up to 450 after.

On Q2 Pod 2.0.0 to 2.0.3 the covers start at the song that plays, and there is no menu.

## Building

`make` builds `dist/upcoming.zip` with the Q2 sysroot at `~/.cache/q2/sysroot` (`make SYSROOT=...` for another place), the same as Q2 Pod's own card apps. `make check` runs the checks on this computer under ASan and UBSan.

The app reads `/tmp/q2-player` and `/tmp/q2-player.queue` and asks through `/tmp/q2-upcoming.player` (`player=1` in `q2app`), and answers its page over Q2SPOT/1 with the `covers` and `options` messages. Both are in Q2 Pod's [docs/librespot.md](https://github.com/DiamondBond/q2-pod/blob/main/docs/librespot.md).
