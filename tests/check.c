/* The host checks (make check), under ASan and UBSan: the app's own source with a card and a /tmp
 * of its own under UPCOMING_ROOT, and a child answering for Q2 Pod's player. The two hashes'
 * expected values come from q2-pod's own hash_bytes and tags_key (patch/coverflow.c). */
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

int main(void) {
    assert(mkdtemp(root));
    setenv("UPCOMING_ROOT", root, 1);
    char d[128], ctx[40];
    snprintf(d, sizeof d, "%s/tmp", root), mkdir(d, 0755);
    snprintf(d, sizeof d, "%s/mnt", root), mkdir(d, 0755);

    /* the hashes, as Q2 Pod's */
    assert(album_key("Daft Punk", "Discovery") == 0xf5165c8a);
    assert(fnv1a(fnv1a(fnv1a(2166136261u, "jump"), "\t"), "abc 2") == 0x3613f69a);

    /* the views, then older firmware's word */
    const char *r = ask("1\tmenu\n");
    assert(rows(r) == 3 && strstr(r, "list\tsongs\tSongs\t") &&
           strstr(r, "list\tfolders\tFolders\t"));
    assert(strstr(ask("1\tsongs\n"), "Update Q2 Pod") && strstr(ask("1\tsongs\n"), "\trefresh\t"));

    /* nothing playing */
    put(CAPS, "art covers player pages\n");
    put(QUEUE, "0\n");
    put(STATE, "status=stopped\npos=0\ncount=0\nqueue=0\nupnext=\n");
    assert(strstr(ask("2\tsongs\n"), "Nothing playing"));

    /* Q2 Pod without coverat: from the song playing, plain covers, no hold */
    put(QUEUE, QUEUE_TEXT);
    put(STATE, PLAYING "shuffle=0\nupnext=\n");
    r = ask("3\tsongs\n");
    assert(!strncmp(r, "Q2SPOT/1\n3\tok\tcovers\t\n", 22) && rows(r) == 2 && !strstr(r, "drop"));

    /* with it: what played first, the covers on the song playing, the others with a hold */
    put(CAPS, "art covers player pages coverat options\n");
    r = ask("4\tsongs\n");
    assert(!strncmp(r, "Q2SPOT/1\n4\tok\tcovers 1\t\n", 24) && rows(r) == 3);
    snprintf(ctx, sizeof ctx, "s 1 %08x",
             fnv1a(2166136261u, "/mnt/mmc/DP/b.flac\tTwo\tDaft Punk\tDiscovery\t\t2\t0\t0"));
    assert(strstr(r, "action\tjump\tOne\tDaft Punk\ts 0 ") && strstr(r, "\thold\n"));
    char want[96];
    snprintf(want, sizeof want, "action\tjump\tTwo\tDaft Punk\t%s\t\n", ctx);
    assert(strstr(r, want) && !strcmp(link_of(ctx), cover("Daft Punk", "Discovery")));

    /* a shuffle: played's order, then upnext's, each song once, one past the queue left out */
    put(STATE, PLAYING "shuffle=1\nupnext=0,9\nplayed=2,1\n");
    r = ask("5\tsongs\n");
    assert(rows(r) == 3 && strstr(r, "\tok\tcovers 1\t"));
    assert(strstr(r, "\tThree\t") < strstr(r, "\tTwo\t") &&
           strstr(r, "\tTwo\t") < strstr(r, "\tOne\t"));

    /* Albums and Folders: a cover a group where it first plays, on the playing song's */
    put(STATE, PLAYING "shuffle=0\nupnext=\n");
    r = ask("6\talbums\n");
    snprintf(ctx, sizeof ctx, "a %08x", album_key("/mnt/mmc/Air", "moon safari"));
    assert(rows(r) == 2 && strstr(r, "\tok\tcovers 0\t") &&
           strstr(r, "jump\tDiscovery\tDaft Punk\ta "));
    assert(strstr(r, ctx) && !strcmp(link_of(ctx), cover("Air", "Moon Safari")));
    r = ask("7\tfolders\n");
    assert(rows(r) == 2 && strstr(r, "jump\tDP\tDaft Punk\tf ") && strstr(r, "jump\tAir\tAir\tf "));

    /* a cover filed under another artist: the album artist's, the song's, then those of its album
     * in the queue, by album artist or else folder; an empty file is none; Albums has it once */
    snprintf(d, sizeof d, "%s/mnt/mmc", root), mkdir(d, 0755);
    snprintf(d, sizeof d, "%s", R(CACHE)), mkdir(d, 0755);
    static const struct {
        const char *artist, *album, *text;
    } files[] = { { "Ann", "Comp", "x" }, { "Bob", "Comp", "" }, { "Eve", "Solo", "x" },
                  { "Gus", "Mix", "x" } };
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
    assert(rows(ask("7\tsongs\n")) == 8);
    for (unsigned i = 0; i < 8; ++i) {
        snprintf(ctx, sizeof ctx, "s %u %08x", i, fnv1a(2166136261u, songs[i].rec));
        assert(!strcmp(link_of(ctx), cover(songs[i].artist, songs[i].album)));
    }
    put(QUEUE, "abc\n/mnt/mmc/C/1.flac\t1\tBob\tComp\tVarious\t1\t0\t0\n"
               "/mnt/mmc/C/3.flac\t7\tAnn\tComp\tVarious\t3\t0\t0\n");
    r = ask("7\talbums\n");
    snprintf(ctx, sizeof ctx, "a %08x", album_key("various", "comp"));
    assert(rows(r) == 1 && strstr(r, "\tComp\tVarious\t") && strstr(r, ctx) &&
           !strcmp(link_of(ctx), cover("Ann", "Comp")));

    /* guests on an album are the album's, by its album artist or, with none, its folder; an
     * album of the same name elsewhere is another */
    put(QUEUE, "abc\n/mnt/mmc/K/1.flac\t1\tAlex & Jelly\tKid\tAlex\t1\t0\t0\n"
               "/mnt/mmc/K/2.flac\t2\tAlex\tKid\tAlex\t2\t0\t0\n");
    r = ask("7\talbums\n");
    assert(rows(r) == 1 && strstr(r, "\tKid\tAlex\ta "));
    put(QUEUE, "abc\n/mnt/mmc/K/1.flac\t1\tAlex\tKid\t\t1\t0\t0\n"
               "/mnt/mmc/K/2.flac\t2\tAlex & Jelly\tKid\t\t1\t0\t0\n"
               "/mnt/mmc/K/3.flac\t3\tAlex & Rose\tKid\t\t3\t0\t0\n"
               "/mnt/mmc/X/1.flac\t4\tOther\tKid\t\t1\t0\t0\n");
    r = ask("7\talbums\n");
    assert(rows(r) == 2 && strstr(r, "\tKid\tAlex\ta ") && strstr(r, "\tKid\tOther\ta "));

    /* Album tags ignore case, folder paths keep it. A guest stays in the first folder's menu. */
    put(QUEUE, "abc\n/mnt/mmc/K/1.flac\t1\tAlex\tKid\t\t1\t0\t0\n"
               "/mnt/mmc/K/2.flac\t2\tAlex & Jelly\tKID\t\t2\t0\t0\n"
               "/mnt/mmc/k/3.flac\t3\tOther\tKid\t\t1\t0\t0\n");
    put(STATE, "pos=2\nqueue=abc\nshuffle=0\nupnext=\n");
    assert(rows(ask("7\talbums\n")) == 2);
    snprintf(ctx, sizeof ctx, "7\thold\ta %08x\n", album_key("/mnt/mmc/K", "kid"));
    r = ask(ctx);
    assert(strstr(r, "\tPlay 2 Songs Next\t") && strstr(r, "\tRemove 2 Songs\t"));

    /* past a page: the cursor, and the next page from it */
    static char big[1 << 20];
    int k = sprintf(big, "abc\n");
    for (int i = 0; i < 120; ++i)
        k += sprintf(big + k, "/mnt/mmc/%d.flac\tSong %d\tA\tB\t\t1\t0\t0\n", i, i);
    put(QUEUE, big);
    put(STATE, "pos=0\nqueue=abc\nshuffle=0\nupnext=\n");
    r = ask("8\tsongs\n");
    assert(rows(r) == ROWS && strstr(r, "\tok\tcovers 0\t50\n"));
    r = ask("9\tsongs\t100\n");
    assert(rows(r) == 20 && strstr(r, "\tSong 100\t") && strstr(r, "\tok\tcovers 0\t\n"));

    /* a row the queue no longer has: refused, nothing asked */
    put(QUEUE, QUEUE_TEXT);
    put(STATE, PLAYING "shuffle=0\nupnext=\n");
    unlink(R(ASK));
    r = ask("10\tjump\ts 2 00000000\n");
    assert(strstr(r, "\tok\tThe queue has changed\t") && access(R(ASK), F_OK));

    /* Centre on an album: its first song, the answer waited for until it plays */
    pid_t pid = player("jump 1\n", " ok\n", PLAYING);
    r = ask("11\tjump\ta 02ad93f6\n"); /* Discovery, the playing one's: that song */
    ended(pid);
    pid = player("jump 2\n", " ok\n", "status=playing\npos=2\nqueue=abc\n");
    char line[64];
    snprintf(line, sizeof line, "12\tjump\ta %08x\n", album_key("/mnt/mmc/Air", "moon safari"));
    r = ask(line);
    char *now = slurp(R(STATE)); /* before the child ends: the answer waited for pos */
    assert(strstr(now, "pos=2\n")), free(now);
    ended(pid);
    assert(!strncmp(r, "Q2SPOT/1\n12\tok\t\t\n", 17)); /* no toast */

    /* a held album: every song of it but the playing one, from the end; a refusal's reason toasts
     */
    put(STATE, "status=playing\npos=2\nqueue=abc\nshuffle=0\nupnext=\n");
    pid = player("remove 1\nremove 0\n", " ok\n", "status=playing\npos=0\nqueue=def\n");
    r = ask("13\tdrop\ta 02ad93f6\n");
    now = slurp(R(STATE));
    assert(strstr(now, "queue=def\n")), free(now);
    ended(pid);
    assert(!strncmp(r, "Q2SPOT/1\n13\tok\t\t\n", 17));
    put(STATE, PLAYING "shuffle=0\nupnext=\n");
    pid = player("remove 2\n", " error 1: Not a local queue\n", PLAYING);
    snprintf(line, sizeof line, "14\tdrop\ts 2 %08x\n",
             fnv1a(2166136261u, "/mnt/mmc/Air/c.flac\tThree\tAir\tMoon Safari\t\t1\t0\t0"));
    r = ask(line);
    ended(pid);
    assert(strstr(r, "\tok\tNot a local queue\t"));

    /* a hold's options: only what applies, the one that takes away last; none to play next what
     * is next already */
    snprintf(line, sizeof line, "15\thold\ts 0 %08x\n",
             fnv1a(2166136261u, "/mnt/mmc/DP/a.flac\tOne\tDaft Punk\tDiscovery\t\t1\t0\t0"));
    r = ask(line);
    assert(strstr(r, "\tok\toptions\t") && rows(r) == 2);
    assert(strstr(r, "action\tnext\tPlay Next\t\ts 0 ") <
           strstr(r, "action\tdrop\tRemove from Queue\t"));
    snprintf(line, sizeof line, "16\thold\ts 2 %08x\n",
             fnv1a(2166136261u, "/mnt/mmc/Air/c.flac\tThree\tAir\tMoon Safari\t\t1\t0\t0"));
    r = ask(line);
    assert(rows(r) == 1 && strstr(r, "Remove from Queue") && !strstr(r, "Play Next"));

    /* Play Next on an album: its songs but the playing one, last first, so they play in order */
    put(STATE, "status=playing\npos=2\nqueue=abc\nshuffle=0\nupnext=\n");
    pid = player("playnext 1\nplaynext 0\n", " ok\n",
                 "status=playing\npos=2\nqueue=abc\nupnext=0,1\n");
    r = ask("17\tnext\ta 02ad93f6\n");
    now = slurp(R(STATE));
    assert(strstr(now, "upnext=0,1\n")), free(now);
    ended(pid);
    /* and a song to play next is no longer one that played */
    put(STATE, PLAYING "shuffle=0\nupnext=0,2\n");
    r = ask("18\tsongs\n");
    assert(rows(r) == 3 && strstr(r, "\tok\tcovers 0\t"));
    assert(strstr(r, "\tTwo\t") < strstr(r, "\tOne\t") &&
           strstr(r, "\tOne\t") < strstr(r, "\tThree\t"));

    /* Now Playing's Shuffle button: no shuffle said, one song next and what it counted before; and
     * with nothing counted yet, nothing before, not the queue's own */
    put(STATE, PLAYING "shuffle=0\nupnext=0\nplayed=2\n");
    r = ask("19\tsongs\n");
    assert(rows(r) == 3 && strstr(r, "\tok\tcovers 1\t") &&
           strstr(r, "\tThree\t") < strstr(r, "\tTwo\t"));
    put(STATE, "status=playing\npos=2\nqueue=abc\nshuffle=0\nupnext=0\nplayed=\n");
    r = ask("20\tsongs\n");
    assert(rows(r) == 2 && strstr(r, "\tok\tcovers 0\t") && !strstr(r, "\tTwo\t"));

    /* a group's menu says how many songs; the playing song's alone has nothing to offer */
    r = ask("21\thold\ta 02ad93f6\n");
    assert(strstr(r, "\tPlay 2 Songs Next\t") && strstr(r, "\tRemove 2 Songs\t"));
    snprintf(line, sizeof line, "22\thold\ta %08x\n", album_key("/mnt/mmc/Air", "moon safari"));
    r = ask(line);
    assert(rows(r) == 0 && strstr(r, "\tok\tIt's playing\t"));

    char cmd[128];
    snprintf(cmd, sizeof cmd, "rm -rf %s", root);
    assert(!system(cmd));
    puts("ok");
    return 0;
}
