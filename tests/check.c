/* The host checks (make check), under ASan and UBSan: the app's own source with a card and a /tmp
 * of its own under UPCOMING_ROOT, and a child answering for Q2 Pod's player. The two hashes'
 * expected values come from q2-pod's own hash_bytes and tags_key (patch/coverflow.c). */
#define IDLE_S 0 /* one poll before the idle exit */
#define main app_main
#include "../src/upcoming.c"
#undef main
#include <assert.h>
#include <sys/wait.h>

static char root[64] = "/tmp/q2-upcoming-check-XXXXXX";

/* path written whole, as Q2 Pod writes its files: a temp, renamed */
static void put(const char *path, const char *text) {
    char tmp[620];
    snprintf(tmp, sizeof tmp, "%s.put", R(path));
    FILE *f = fopen(tmp, "wb");
    assert(f && fwrite(text, 1, strlen(text), f) == strlen(text));
    fclose(f);
    assert(!rename(tmp, R(path)));
}

/* A request as Q2 Pod sends it, through serve_one: the reply's text. */
static const char *ask(const char *line) {
    static char out[REPLY_MAX + 1024];
    int sv[2], n = 0;
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    assert(write(sv[0], "Q2SPOT/1\n", 9) == 9 && write(sv[0], line, strlen(line)) > 0);
    shutdown(sv[0], SHUT_WR);
    serve_one(sv[1]);
    for (int in; (in = (int)read(sv[0], out + n, sizeof out - 1 - (size_t)n)) > 0;) n += in;
    out[n] = 0;
    close(sv[0]);
    return out;
}
static int rows(const char *reply) {
    int n = -2; /* the version line and the header */
    for (const char *c = reply; *c; ++c) n += *c == '\n';
    return n;
}

/* Q2 Pod's player, in a child: a request whose lines are want answered with answer after a tick of
 * sec, and its state then moved to after 100 ms, so a wait for any change would end too soon. */
static pid_t player(const char *want, const char *answer, const char *after) {
    unlink(R(ASK));
    pid_t pid = fork();
    if (pid) return pid;
    char req[1024] = "", done[128], *nl;
    for (int i = 0; i < 200 && !req[0]; ++i, nap(10)) {
        FILE *f = fopen(R(ASK), "rb");
        if (f) req[fread(req, 1, sizeof req - 1, f)] = 0, fclose(f);
    }
    if (!(nl = strchr(req, '\n')) || strcmp(nl + 1, want)) _exit(1);
    snprintf(done, sizeof done, "%.*s%s", (int)(nl - req), req, answer);
    put(STATE, "status=playing\npos=1\nsec=1\nqueue=abc\n");
    put(DONE, done);
    nap(100);
    put(STATE, after);
    _exit(0);
}
static void ended(pid_t pid) {
    int st;
    assert(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && !WEXITSTATUS(st));
}
static const char *link_of(const char *ctx) {
    static char link[600];
    char at[600];
    snprintf(at, sizeof at, "%s/%08x.jpg", R(ART),
             fnv1a(fnv1a(fnv1a(2166136261u, "jump"), "\t"), ctx));
    ssize_t n = readlink(at, link, sizeof link - 1);
    link[n > 0 ? n : 0] = 0;
    return link;
}
static const char *cover(const char *artist, const char *album) {
    static char want[600];
    snprintf(want, sizeof want, "%s/%08x.jpg", R(CACHE), album_key(artist, album));
    return want;
}

static const char QUEUE_TEXT[] = "abc\n"
                                 "/mnt/mmc/DP/a.flac\tOne\tDaft Punk\tDiscovery\t\t1\t0\t0\n"
                                 "/mnt/mmc/DP/b.flac\tTwo\tDaft Punk\tDiscovery\t\t2\t0\t0\n"
                                 "/mnt/mmc/Air/c.flac\tThree\tAir\tMoon Safari\t\t1\t0\t0\n";
#define PLAYING "status=playing\npos=1\ncount=3\nqueue=abc\n"

/* Shuffle a playlist whose queue has only file names. The player's tags are live for the
 * current song, and only the library knows what comes next. */
static void playlist_covers(void) {
    const char *next = "/mnt/mmc/A/It's.flac\tIt's.flac\t\t\t\t0\t0\t0";
    const char *now = "/mnt/mmc/B/2.m4a\t2.m4a\t\t\t\t0\t0\t0";
    char queue[512], ctx[40], line[80];
    snprintf(queue, sizeof queue,
             "abc\n%s\n%s\n/mnt/mmc/B/show.flac\tshow.flac\t\t\t\t0\t30000\t60000\n", next, now);
    put(QUEUE, queue);
    put(STATE,
        PLAYING "shuffle=1\nupnext=0,2\npath=/mnt/mmc/B/2.m4a\ntitle=Two\nartist=Gus\nalbum=Mix\n");
    assert(!mkdir(R("/mnt/data"), 0755));
    const char *r = ask("7\tmenu\n");
    assert(strstr(r, "\tTwo\tGus\t") && strstr(r, "\tIt's.flac\t\t") && access(R(LIBRARY), F_OK));
    snprintf(ctx, sizeof ctx, "s 1 %08x", fnv1a(2166136261u, now));
    assert(!strcmp(link_of(ctx), cover("Gus", "Mix")));

    sqlite3 *db;
    assert(!sqlite3_open(R(LIBRARY), &db));
    assert(!sqlite3_exec(
        db,
        "create table songtable(filename,fileurl,name,songer,album,albumsonger,time,time_end);"
        "create index songtable_filename on songtable(filename);"
        "insert into songtable values"
        "('It''s.flac','/mnt/mmc/a/It''s.flac','Wrong','Bob','Comp','',0,0),"
        "('It''s.flac','/mnt/mmc/A/It''s.flac','One','Eve feat. Al','Solo','Eve',0,0),"
        "('show.flac','/mnt/mmc/B/show.flac','Wrong','Bob','Comp','',0,30),"
        "('show.flac','/mnt/mmc/B/show.flac','Three','Ann','Comp',NULL,30,60)",
        0, 0, 0));
    assert(!sqlite3_close(db));
    r = ask("7\tmenu\n");
    assert(rows(r) == 3 && strstr(r, "\tok\tcovers 0\t") && !strstr(r, "Wrong"));
    assert(strstr(r, "\tTwo\tGus\t") && strstr(r, "\tOne\tEve feat. Al\t") &&
           strstr(r, "\tThree\tAnn\t"));
    snprintf(ctx, sizeof ctx, "s 0 %08x", fnv1a(2166136261u, next));
    assert(strstr(r, ctx) && !strcmp(link_of(ctx), cover("Eve", "Solo")));
    snprintf(line, sizeof line, "7\thold\t%s\n", ctx);
    assert(strstr(ask(line), "Remove from Queue")); /* the original queue record still matches */
    assert(!unlink(R(LIBRARY)));
    r = ask("7\tmenu\n");
    assert(strstr(r, "\tIt's.flac\t\t") && !strstr(r, "\tOne\t"));
}

/* No library match for the next song. Its file has tags, including the album artist under
 * which Cover Flow has the picture. Keep the playlist's own title and CUE tracks apart. */
static void file_covers(void) {
    const char *path = "/mnt/mmc/47. Song.m4a";
    const char *next = "/mnt/mmc/47. Song.m4a\t47. Song.m4a\t\t\t\t0\t0\t0";
    char cmd[512], queue[512], ctx[40], line[80];
    snprintf(cmd, sizeof cmd,
             "ffmpeg -nostdin -v error -f lavfi -i anullsrc -t 0.1 -c:a aac "
             "-metadata title='Song' -metadata artist='Eve feat. Al' -metadata album='Solo' "
             "-metadata album_artist='Eve' '%s'",
             R(path));
    assert(!system(cmd));
    snprintf(queue, sizeof queue,
             "abc\n%s\n/mnt/mmc/2.m4a\t2.m4a\t\t\t\t0\t0\t0\n"
             "%s\tMy title\t\t\t\t0\t0\t0\n%s\tTrack 2\t\t\t\t0\t30000\t60000\n",
             next, path, path);
    put(QUEUE, queue);
    put(STATE, "status=playing\npos=1\ncount=4\nqueue=abc\nshuffle=1\nupnext=0,2,3\n"
               "path=/mnt/mmc/2.m4a\ntitle=Two\nartist=Gus\nalbum=Mix\n");
    const char *r = ask("7\tmenu\n");
    assert(rows(r) == 4 && strstr(r, "\tTwo\tGus\t") && strstr(r, "\tSong\tEve feat. Al\t"));
    assert(strstr(r, "\tMy title\tEve feat. Al\t") && strstr(r, "\tTrack 2\t\t"));
    snprintf(ctx, sizeof ctx, "s 0 %08x", fnv1a(2166136261u, next));
    assert(strstr(r, ctx) && !strcmp(link_of(ctx), cover("Eve", "Solo")));
    snprintf(line, sizeof line, "7\thold\t%s\n", ctx);
    assert(strstr(ask(line), "Remove from Queue"));
    assert(!unlink(R(path)));
    assert(strstr(ask("7\tmenu\n"), "\t47. Song.m4a\t\t"));
}

/* One album whose songs have pictures of their own: each cover is its song's, the same picture
 * drawn once, and a song without one has the album's. A far row's is made between requests. */
static void own_covers(void) {
    static const char *const pic[] = { "red -c:v mjpeg", "blue -c:v png", "red -c:v mjpeg", 0,
                                       "lime -c:v png" };
    char cmd[1024], queue[1024] = "abc\n", ctx[5][40], own[5][600];
    struct stat st[5];
    for (int i = 0; i < 5; ++i) {
        char rec[80], *to = queue + strlen(queue);
        snprintf(rec, sizeof rec, "/mnt/mmc/own%d.flac\t%d\tEve\tSolo\t\t%d\t0\t0", i, i, i);
        sprintf(to, "%s\n", rec);
        snprintf(ctx[i], sizeof ctx[i], "s %d %08x", i, fnv1a(2166136261u, rec));
        snprintf(own[i], sizeof own[i], "%s/mnt/mmc/own%d.flac", root, i);
        snprintf(cmd, sizeof cmd,
                 "ffmpeg -nostdin -v error -f lavfi -i anullsrc %s%s -t 0.1 -c:a flac %s '%s'",
                 pic[i] ? "-f lavfi -i color=s=400x300:c=" : "", pic[i] ? pic[i] : "",
                 pic[i] ? "-frames:v 1 -disposition:v attached_pic" : "", own[i]);
        assert(!system(cmd));
        snprintf(own[i], sizeof own[i], "%s/%08x.jpg", R(OWN),
                 fnv1a(2166136261u, strrchr(own[i], '/') - 8));
    }
    put(QUEUE, queue);
    put(STATE, "status=playing\npos=0\ncount=5\nqueue=abc\nshuffle=0\nupnext=\n");
    assert(rows(ask("8\tmenu\n")) == 5);
    while (own_next(3)) {} /* a slow computer's 2 s ran out */
    assert(!strcmp(link_of(ctx[4]), cover("Eve", "Solo")));
    while (own_next(COVERS)) {}
    for (int again = 0; again < 2; ++again) { /* and at once in the next list */
        for (int i = 0; i < 5; ++i) {
            assert(!strcmp(link_of(ctx[i]), pic[i] ? own[i] : cover("Eve", "Solo")));
            assert(!stat(own[i], &st[i]) && !st[i].st_size == !pic[i]);
        }
        assert(rows(ask("8\tmenu\n")) == 5);
        assert(!own_next(COVERS));
    }
    assert(st[0].st_ino == st[2].st_ino && st[0].st_ino != st[1].st_ino);
    snprintf(cmd, sizeof cmd,
             "ffprobe -v error -show_entries stream=width,height -of csv '%s' | "
             "grep -q '160,120'",
             own[1]);
    assert(!system(cmd));
}

/* The state and queue arrive separately on launch and when changing lists. */
static void queue_change(void) {
    put(CAPS, "player covers coverat options playernow\n");
    put(STATE, PLAYING "title=Live song\nartist=Sam\n");
    assert(!unlink(R(QUEUE)));
    const char *r = ask("23\tmenu\n");
    assert(strstr(r, "\trefresh\t") && strstr(r, "\tLive song\tSam\t") &&
           strstr(r, "Waiting for queue") && !strstr(r, "Nothing playing"));

    put(QUEUE, "def\n/old/a\tOld A\n/old/b\tOld B\n/old/c\tOld C\n");
    pid_t pid = fork();
    if (!pid) {
        nap(120);
        put(QUEUE, QUEUE_TEXT);
        _exit(0);
    }
    r = ask("23\tmenu\n");
    ended(pid);
    assert(rows(r) == 3 && strstr(r, "\tok\tcovers 1\t") && strstr(r, "\tTwo\tDaft Punk\t") &&
           !strstr(r, "Old B"));
}

/* A library shuffle beyond the 5,000 exported records. Only the player knows this song.
 * Keep the real indices of the available history and next songs, even across the gap. */
static void large_queue(void) {
    static char text[1 << 20];
    int k = sprintf(text, "abc\n");
    for (int i = 0; i < QUEUE_MAX; ++i)
        k += sprintf(text + k, "/mnt/mmc/%d.flac\tSong %d\tAnn\tComp\t\t0\t0\t0\n", i, i);
    strcpy(text + k, "more\t8000\n");
    put(QUEUE, text);
    put(STATE, "status=paused\npos=6123\ncount=8000\nqueue=abc\nshuffle=1\n"
               "path=/mnt/mmc/now.flac\ntitle=Now\nartist=Gus\nalbum=Mix\n"
               "played=6121,8\nupnext=6300,13,7\n");
    const char *r = ask("24\tmenu\n");
    assert(rows(r) == 4 && strstr(r, "\tok\tcovers 1\t"));
    const char *a = strstr(r, "\tSong 8\tAnn\ts 8 "),
               *b = strstr(r, "\tNow\tGus\ts 6123 00000abc\t\n");
    const char *c = strstr(r, "\tSong 13\tAnn\ts 13 "), *d = strstr(r, "\tSong 7\tAnn\ts 7 ");
    assert(a && b && c && d && a < b && b < c && c < d);
    assert(!strcmp(link_of("s 6123 00000abc"), cover("Gus", "Mix")));
    unlink(R(ASK));
    assert(strstr(ask("24\tjump\ts 6123 00000abc\n"), "\tok\tplayernow\t") && access(R(ASK), F_OK));
    char line[64];
    snprintf(line, sizeof line, "24\thold\ts 13 %08x\n",
             fnv1a(2166136261u, "/mnt/mmc/13.flac\tSong 13\tAnn\tComp\t\t0\t0\t0"));
    assert(strstr(ask(line), "Play Next")); /* 6300 plays next, though 13 is the next cover */

    put(STATE,
        "status=playing\npos=5000\ncount=8000\nqueue=abc\ntitle=New\nartist=Gus\nalbum=Mix\n");
    assert(strstr(ask("25\tjump\ts 6123 00000abc\n"), "queue has changed") && access(R(ASK), F_OK));
    assert(strstr(ask("25\tmenu\n"), "\tok\tcovers 50\t50\n"));
    assert(strstr(ask("25\tmenu\t50\n"), "\tNew\tGus\ts 5000 00000abc\t\n"));
}

int main(void) {
    assert(mkdtemp(root));
    setenv("UPCOMING_ROOT", root, 1);
    char d[128], ctx[40];
    snprintf(d, sizeof d, "%s/tmp", root), mkdir(d, 0755);
    snprintf(d, sizeof d, "%s/mnt", root), mkdir(d, 0755);

    /* the hashes, as Q2 Pod's */
    assert(album_key("Daft Punk", "Discovery") == 0xf5165c8a);
    assert(fnv1a(fnv1a(fnv1a(2166136261u, "jump"), "\t"), "abc 2") == 0x3613f69a);

    /* The menu opens the queue directly, even when waiting for the player. */
    const char *r = ask("1\tmenu\n");
    assert(rows(r) == 1 && strstr(r, "Update Q2 Pod") && strstr(r, "\trefresh\t"));

    /* nothing playing */
    put(CAPS, "art covers player pages\n");
    put(QUEUE, "0\n");
    put(STATE, "status=stopped\npos=0\ncount=0\nqueue=0\nupnext=\n");
    assert(strstr(ask("2\tmenu\n"), "Nothing playing"));

    /* Q2 Pod without coverat: from the song playing, plain covers, no hold */
    put(QUEUE, QUEUE_TEXT);
    put(STATE, PLAYING "shuffle=0\nupnext=\n");
    r = ask("3\tmenu\n");
    assert(!strncmp(r, "Q2SPOT/1\n3\tok\tcovers\t\n", 22) && rows(r) == 2 && !strstr(r, "hold"));

    /* with it: what played first, the covers on the song playing, the others with a hold */
    put(CAPS, "art covers player pages coverat options\n");
    r = ask("4\tmenu\n");
    assert(!strncmp(r, "Q2SPOT/1\n4\tok\tcovers 1\t\n", 24) && rows(r) == 3);
    snprintf(ctx, sizeof ctx, "s 1 %08x",
             fnv1a(2166136261u, "/mnt/mmc/DP/b.flac\tTwo\tDaft Punk\tDiscovery\t\t2\t0\t0"));
    assert(strstr(r, "action\tjump\tOne\tDaft Punk\ts 0 ") && strstr(r, "\thold\n"));
    char want[96];
    snprintf(want, sizeof want, "action\tjump\tTwo\tDaft Punk\t%s\t\n", ctx);
    assert(strstr(r, want) && !strcmp(link_of(ctx), cover("Daft Punk", "Discovery")));

    /* a shuffle: played's order, then upnext's, each song once, one past the queue left out */
    put(STATE, PLAYING "shuffle=1\nupnext=0,9\nplayed=2,1\n");
    r = ask("5\tmenu\n");
    assert(rows(r) == 3 && strstr(r, "\tok\tcovers 1\t"));
    assert(strstr(r, "\tThree\t") < strstr(r, "\tTwo\t") &&
           strstr(r, "\tTwo\t") < strstr(r, "\tOne\t"));

    /* a cover filed under another artist: the album artist's, the song's, then those of its album
     * in the queue, by album artist or else folder; an empty file is none */
    snprintf(d, sizeof d, "%s/mnt/mmc", root), mkdir(d, 0755);
    snprintf(d, sizeof d, "%s", R(CACHE)), mkdir(d, 0755);
    static const struct {
        const char *artist, *album, *text;
    } files[] = { { "Ann", "Comp", "x" },
                  { "Bob", "Comp", "" },
                  { "Eve", "Solo", "x" },
                  { "Gus", "Mix", "x" },
                  { "Daft Punk", "Discovery", "x" },
                  { "Air", "Moon Safari", "x" } };
    for (unsigned i = 0; i < sizeof files / sizeof *files; ++i) {
        FILE *f = fopen(cover(files[i].artist, files[i].album), "wb");
        assert(f && fputs(files[i].text, f) >= 0 && !fclose(f));
    }
    static const struct {
        const char *rec, *artist, *album;
    } songs[] = { { "/mnt/mmc/C/1.flac\t1\tBob\tComp\tVarious\t1\t0\t0", "Ann", "Comp" },
                  { "/mnt/mmc/C/2.flac\t2\tAnn\tComp\tvarious\t2\t0\t0", "Ann", "Comp" },
                  { "/mnt/mmc/S/1.flac\t3\tEve feat. Al\tSolo\tEve\t1\t0\t0", "Eve", "Solo" },
                  { "/mnt/mmc/M/1.flac\t4\tHal\tMix\t\t1\t0\t0", "Gus", "Mix" },
                  { "/mnt/mmc/M/2.flac\t5\tGus\tMix\t\t2\t0\t0", "Gus", "Mix" },
                  { "/mnt/mmc/N/1.flac\t6\tHal\tMix\t\t1\t0\t0", "Hal", "Mix" },
                  { "/mnt/mmc/C/3.flac\t7\tCat\tComp\tVarious\t3\t0\t0", "Ann", "Comp" },
                  { "/mnt/mmc/U/1.flac\t8\t\t\t\t0\t0\t0", "", "" } };
    char text[1024] = "abc\n";
    for (unsigned i = 0; i < 8; ++i) strcat(strcat(text, songs[i].rec), "\n");
    put(QUEUE, text);
    put(STATE, "pos=0\nqueue=abc\nshuffle=0\nupnext=\n");
    assert(rows(ask("7\tmenu\n")) == 8);
    for (unsigned i = 0; i < 8; ++i) {
        snprintf(ctx, sizeof ctx, "s %u %08x", i, fnv1a(2166136261u, songs[i].rec));
        assert(!strcmp(link_of(ctx), cover(songs[i].artist, songs[i].album)));
    }

    /* Album tags ignore case, folder paths keep it. */
    put(QUEUE, "abc\n/mnt/mmc/K/1.flac\t1\tHal\tMIX\t\t1\t0\t0\n"
               "/mnt/mmc/K/2.flac\t2\tGus\tMix\t\t2\t0\t0\n"
               "/mnt/mmc/k/3.flac\t3\tHal\tMix\t\t1\t0\t0\n");
    assert(rows(ask("7\tmenu\n")) == 3);
    snprintf(ctx, sizeof ctx, "s 0 %08x",
             fnv1a(2166136261u, "/mnt/mmc/K/1.flac\t1\tHal\tMIX\t\t1\t0\t0"));
    assert(!strcmp(link_of(ctx), cover("Gus", "Mix")));
    snprintf(ctx, sizeof ctx, "s 2 %08x",
             fnv1a(2166136261u, "/mnt/mmc/k/3.flac\t3\tHal\tMix\t\t1\t0\t0"));
    assert(!strcmp(link_of(ctx), cover("Hal", "Mix")));

    playlist_covers();
    file_covers();
    own_covers();

    /* past a page: the cursor, and the next page from it */
    static char big[1 << 20];
    int k = sprintf(big, "abc\n");
    for (int i = 0; i < 120; ++i)
        k += sprintf(big + k, "/mnt/mmc/%d.flac\tSong %d\tA\tB\t\t1\t0\t0\n", i, i);
    put(QUEUE, big);
    put(STATE, "pos=0\nqueue=abc\nshuffle=0\nupnext=\n");
    r = ask("8\tmenu\n");
    assert(rows(r) == ROWS && strstr(r, "\tok\tcovers 0\t50\n"));
    r = ask("9\tmenu\t100\n");
    assert(rows(r) == 20 && strstr(r, "\tSong 100\t") && strstr(r, "\tok\tcovers 0\t\n"));

    /* Only the last 50 before the playing song, and 500 covers including it. */
    for (int i = 120; i < 620; ++i)
        k += sprintf(big + k, "/mnt/mmc/%d.flac\tSong %d\tA\tB\t\t1\t0\t0\n", i, i);
    put(QUEUE, big);
    put(STATE, "pos=62\nqueue=abc\nshuffle=0\nupnext=\n");
    r = ask("9\tmenu\n");
    assert(rows(r) == ROWS && strstr(r, "\tok\tcovers 50\t50\n") && strstr(r, "\tSong 12\t") &&
           !strstr(r, "\tSong 11\t"));
    r = ask("9\tmenu\t50\n");
    assert(rows(r) == ROWS && strstr(r, "\tSong 62\t") && strstr(r, "\tok\tcovers 50\t100\n"));
    r = ask("9\tmenu\t450\n");
    assert(rows(r) == ROWS && strstr(r, "\tSong 511\t") && strstr(r, "\tok\tcovers 50\t\n"));

    /* a row the queue no longer has: refused, nothing asked */
    put(QUEUE, QUEUE_TEXT);
    put(STATE, PLAYING "shuffle=0\nupnext=\n");
    unlink(R(ASK));
    r = ask("10\tjump\ts 1 00000000\n");
    assert(strstr(r, "\tok\tThe queue has changed\t") && access(R(ASK), F_OK));

    /* The current song opens Now Playing without a player command, even when shuffle puts
     * queue index 1 on cover 0 or the song has been paused since the covers opened. */
    put(CAPS, "art covers player pages coverat options source nowplaying playernow\n");
    put(STATE, PLAYING "sec=73\nshuffle=1\nupnext=2,0\nplayed=\n");
    assert(strstr(ask("11\tmenu\n"), "\tok\tcovers 0\t"));
    unsigned one = fnv1a(2166136261u, "/mnt/mmc/DP/a.flac\tOne\tDaft Punk\tDiscovery\t\t1\t0\t0");
    unsigned two = fnv1a(2166136261u, "/mnt/mmc/DP/b.flac\tTwo\tDaft Punk\tDiscovery\t\t2\t0\t0");
    unsigned three = fnv1a(2166136261u, "/mnt/mmc/Air/c.flac\tThree\tAir\tMoon Safari\t\t1\t0\t0");
    char line[64];
    snprintf(line, sizeof line, "11\tjump\ts 1 %08x\n", two);
    r = ask(line);
    assert(!strcmp(r, "Q2SPOT/1\n11\tok\tplayernow\t\n") && access(R(ASK), F_OK));

    /* Q2 Pod reloads the covers under Now Playing. Return can come after the idle exit,
     * with no new menu request to restore either the centre cover or its neighbour. */
    assert(rows(ask("11\tmenu\n")) == 3);
    assert(!serve() && access(R(SOCK), F_OK));
    snprintf(ctx, sizeof ctx, "s 1 %08x", two);
    assert(!strcmp(link_of(ctx), cover("Daft Punk", "Discovery")) && !access(link_of(ctx), R_OK));
    snprintf(ctx, sizeof ctx, "s 2 %08x", three);
    assert(!strcmp(link_of(ctx), cover("Air", "Moon Safari")) && !access(link_of(ctx), R_OK));
    put(STATE, PLAYING "shuffle=1\nupnext=0\n");
    assert(rows(ask("11\tmenu\n")) == 2 && !*link_of(ctx));

    put(STATE, "status=paused\npos=1\nsec=73\nqueue=abc\n");
    r = ask(line);
    assert(!strcmp(r, "Q2SPOT/1\n11\tok\tplayernow\t\n") && access(R(ASK), F_OK));

    /* A source's nowplaying word alone leaves the covers in front without restarting. */
    put(CAPS, "art covers player pages coverat options source nowplaying\n");
    put(STATE, PLAYING);
    r = ask(line);
    assert(!strcmp(r, "Q2SPOT/1\n11\tok\t\t\n") && access(R(ASK), F_OK));

    /* A stopped song still needs starting, even at the current queue position. */
    put(CAPS, "art covers player pages coverat options source nowplaying playernow\n");
    put(STATE, "status=stopped\npos=1\nqueue=abc\n");
    pid_t pid = player("jump 1\n", " ok\n", PLAYING);
    r = ask(line);
    ended(pid);
    assert(!strcmp(r, "Q2SPOT/1\n11\tok\tplayernow\t\n"));

    /* A different song opens Now Playing only once the new position is visible. */
    pid = player("jump 2\n", " ok\n", "status=playing\npos=2\nqueue=abc\n");
    snprintf(line, sizeof line, "12\tjump\ts 2 %08x\n", three);
    r = ask(line);
    char *now = slurp(R(STATE)); /* before the child ends: the answer waited for pos */
    assert(strstr(now, "pos=2\n")), free(now);
    ended(pid);
    assert(!strcmp(r, "Q2SPOT/1\n12\tok\tplayernow\t\n"));
    assert(strstr(ask("12\tmenu\n"), "\tok\tcovers 2\t"));

    /* A refusal stays on the covers with the player's reason. */
    put(STATE, PLAYING);
    pid = player("jump 2\n", " error 1: No output connected\n", PLAYING);
    r = ask(line);
    ended(pid);
    assert(!strcmp(r, "Q2SPOT/1\n12\tok\tNo output connected\t\n"));

    /* An acknowledgement without a position change keeps the covers in front, too. */
    pid = player("jump 2\n", " ok\n", PLAYING);
    r = ask(line);
    ended(pid);
    assert(!strcmp(r, "Q2SPOT/1\n12\tok\tThe player didn't switch songs\t\n"));

    /* A hold's actions leave the covers in front. */
    pid = player("remove 2\n", " ok\n", "status=playing\npos=1\nqueue=def\n");
    snprintf(line, sizeof line, "13\tdrop\ts 2 %08x\n", three);
    r = ask(line);
    now = slurp(R(STATE));
    assert(strstr(now, "queue=def\n")), free(now);
    ended(pid);
    assert(!strncmp(r, "Q2SPOT/1\n13\tok\t\t\n", 17));
    put(STATE, PLAYING "shuffle=0\nupnext=\n");
    pid = player("remove 2\n", " error 1: Not a local queue\n", PLAYING);
    r = ask(line);
    ended(pid);
    assert(strstr(r, "\tok\tNot a local queue\t"));

    /* a hold's options: only what applies, the one that takes away last; none to play next what
     * is next already */
    snprintf(line, sizeof line, "15\thold\ts 0 %08x\n", one);
    r = ask(line);
    assert(strstr(r, "\tok\toptions\t") && rows(r) == 2);
    assert(strstr(r, "action\tnext\tPlay Next\t\ts 0 ") <
           strstr(r, "action\tdrop\tRemove from Queue\t"));
    snprintf(line, sizeof line, "16\thold\ts 2 %08x\n", three);
    r = ask(line);
    assert(rows(r) == 1 && strstr(r, "Remove from Queue") && !strstr(r, "Play Next"));

    /* Play Next on an earlier song moves it ahead of the next one. */
    pid = player("playnext 0\n", " ok\n", PLAYING "upnext=0,2\n");
    snprintf(line, sizeof line, "17\tnext\ts 0 %08x\n", one);
    r = ask(line);
    now = slurp(R(STATE));
    assert(strstr(now, "upnext=0,2\n")), free(now);
    ended(pid);
    assert(!strcmp(r, "Q2SPOT/1\n17\tok\t\t\n"));
    /* and a song to play next is no longer one that played */
    put(STATE, PLAYING "shuffle=0\nupnext=0,2\n");
    r = ask("18\tmenu\n");
    assert(rows(r) == 3 && strstr(r, "\tok\tcovers 0\t"));
    assert(strstr(r, "\tTwo\t") < strstr(r, "\tOne\t") &&
           strstr(r, "\tOne\t") < strstr(r, "\tThree\t"));

    /* Now Playing's Shuffle button: no shuffle said, one song next and what it counted before; and
     * with nothing counted yet, nothing before, not the queue's own */
    put(STATE, PLAYING "shuffle=0\nupnext=0\nplayed=2\n");
    r = ask("19\tmenu\n");
    assert(rows(r) == 3 && strstr(r, "\tok\tcovers 1\t") &&
           strstr(r, "\tThree\t") < strstr(r, "\tTwo\t"));
    put(STATE, "status=playing\npos=2\nqueue=abc\nshuffle=0\nupnext=0\nplayed=\n");
    r = ask("20\tmenu\n");
    assert(rows(r) == 2 && strstr(r, "\tok\tcovers 0\t") && !strstr(r, "\tTwo\t"));

    /* The playing song has no hold menu, even when it only just started. */
    snprintf(line, sizeof line, "22\thold\ts 2 %08x\n", three);
    r = ask(line);
    assert(rows(r) == 0 && strstr(r, "\tok\tIt's playing\t"));

    queue_change();
    large_queue();

    char cmd[128];
    snprintf(cmd, sizeof cmd, "rm -rf %s", root);
    assert(!system(cmd));
    puts("ok");
    return 0;
}
