# Upcoming

Browse the play queue in Cover Flow on a Shanling Q2 running [Q2 Pod](https://github.com/DiamondBond/q2-pod).

Install Upcoming from the App Store or unzip `upcoming.zip` at the card’s root. Open **Library → Apps → Upcoming** to go straight to the current song. Each cover is one song. Turn the wheel left for earlier songs or right to see what plays next.

## Using it

- Press **Centre** or tap the centre cover to open **Now Playing**. The current song keeps playing from where it is or stays paused. Choosing a different song starts it.
- Press **Return** once to get back to the covers. Press it again to leave Upcoming.
- Hold **Play/Pause** on another song to choose **Play Next** or **Remove from Queue**. Removing a song leaves its file on the card.

Upcoming uses the theme’s Cover Flow. Each cover is the JPEG or PNG picture embedded in the song’s file. A song without one shows its album’s cached picture. The first time a queue opens, covers farther from the current song can show the album’s picture until their own is ready. When a playlist or folder gives Upcoming only file names, it checks Now Playing and the Q2 library for song details. If the artist or album is still missing, Upcoming reads tags from the music file on the card. With neither picture, the cover is the placeholder. With an empty queue, Upcoming waits for a song to start.

Upcoming shows up to 500 covers, including up to 50 earlier songs. With a shuffle from the Library or the hold menu, Q2 Pod supplies up to 50 songs each way. With the Shuffle button on Now Playing, the player draws one song ahead.

Q2 Pod shares details for the first 5,000 queue entries and the current song. In a longer queue, Upcoming still opens on the current song and skips other entries whose details are unavailable. If the queue is still loading or changing, Upcoming shows the current title and artist when available and retries automatically.

Upcoming needs Q2 Pod 2.0.0 or later. Earlier songs and the hold menu need 2.0.4. Opening Now Playing from a cover needs 2.0.7. On older versions, the covers stay on screen.

## Building

`make` builds `dist/upcoming.zip` with the Q2 sysroot at `~/.cache/q2/sysroot` and the player’s SQLite and TagLib libraries. It uses `unsquashfs` to extract them from a Q2 Pod build under `~/git/q2/q2-pod/dist/release-*/build/`. For other locations, use `make SYSROOT=... ROOTFS=path/to/rootfs.squashfs`.

Install the SQLite and TagLib 2 C development files for both builds. `make check` uses FFmpeg to create a tagged M4A file and runs the host checks under ASan and UBSan without a Q2 sysroot or firmware image.

The app reads `/tmp/q2-player` and `/tmp/q2-player.queue` and asks through `/tmp/q2-upcoming.player` (`player=1` in `q2app`), and answers its page over Q2SPOT/1 with `covers`, `options` and, when supported, `playernow`. See Q2 Pod's [docs/librespot.md](https://github.com/DiamondBond/q2-pod/blob/main/docs/librespot.md).
