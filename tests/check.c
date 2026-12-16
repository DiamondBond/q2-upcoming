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

/* Q2 Pod's player, in a child: the jump answered with answer after a tick of sec, and pos moved
 * 100 ms later, so a wait for any change of the state would end too soon. */
static pid_t player(const char *answer) {
    unlink(R(ASK));
    pid_t pid = fork();
    if (pid) return pid;
    char req[96] = "", done[128], *nl;
    for (int i = 0; i < 200 && !req[0]; ++i, nap(10)) {
        FILE *f = fopen(R(ASK), "rb");
        if (f) req[fread(req, 1, sizeof req - 1, f)] = 0, fclose(f);
    }
    if (!(nl = strchr(req, '\n')) || strcmp(nl, "\njump 2\n")) _exit(1);
    snprintf(done, sizeof done, "%.*s%s", (int)(nl - req), req, answer);
    put(STATE, "status=playing\npos=0\nsec=1\nqueue=abc\n");
    put(DONE, done);
    nap(100);
    put(STATE, "status=playing\npos=2\nsec=1\nqueue=abc\n");
    _exit(0);
}

static const char QUEUE_TEXT[] = "abc\n"
                                 "/mnt/mmc/a.flac\tOne\tDaft Punk\tDiscovery\t\t1\t0\t0\n"
                                 "/mnt/mmc/b.flac\tTwo\tDaft Punk\tDiscovery\t\t2\t0\t0\n"
                                 "/mnt/mmc/c.flac\tThree\tAir\tMoon Safari\t\t1\t0\t0\n";

int main(void) {
    assert(mkdtemp(root));
    setenv("UPCOMING_ROOT", root, 1);
    char d[128];
    snprintf(d, sizeof d, "%s/tmp", root), mkdir(d, 0755);
    snprintf(d, sizeof d, "%s/mnt", root), mkdir(d, 0755);

    /* the hashes, as Q2 Pod's */
    assert(album_key("Daft Punk", "Discovery") == 0xf5165c8a);
    assert(fnv1a(fnv1a(fnv1a(2166136261u, "jump"), "\t"), "abc 2") == 0x3613f69a);

    /* no player word: older firmware */
    assert(strstr(ask("1\tmenu\n"), "Update Q2 Pod") && strstr(ask("1\tmenu\n"), "\trefresh\t"));

    /* nothing playing */
    put(CAPS, "art covers player pages\n");
    put(QUEUE, "0\n");
    put(STATE, "status=stopped\npos=0\ncount=0\nqueue=0\nupnext=\n");
    assert(strstr(ask("2\tmenu\n"), "Nothing playing"));

    /* in order: the song playing, then the queue after it */
    put(QUEUE, QUEUE_TEXT);
    put(STATE, "status=playing\npos=1\ncount=3\nqueue=abc\nshuffle=0\nupnext=\n");
    const char *r = ask("3\tmenu\n");
    assert(!strncmp(r, "Q2SPOT/1\n3\tok\tcovers\t\n", 22) && rows(r) == 2);
    assert(strstr(r, "action\tjump\tTwo\tDaft Punk\tabc 1\t\n"));
    assert(strstr(r, "action\tjump\tThree\tAir\tabc 2\t\n"));
    /* each cover a link to Cover Flow's file for its album */
    char link[600], at[600], want[600];
    snprintf(at, sizeof at, "%s/%08x.jpg", R(ART),
             fnv1a(fnv1a(fnv1a(2166136261u, "jump"), "\t"), "abc 1"));
    ssize_t n = readlink(at, link, sizeof link - 1);
    assert(n > 0), link[n] = 0;
    snprintf(want, sizeof want, "%s/f5165c8a.jpg", R(CACHE));
    assert(!strcmp(link, want));

    /* a shuffle: upnext's order, an index past the queue left out */
    put(STATE, "status=playing\npos=1\ncount=3\nqueue=abc\nshuffle=1\nupnext=2,0,9\n");
    r = ask("4\tmenu\n");
    assert(rows(r) == 3);
    assert(strstr(r, "\tTwo\t") < strstr(r, "\tThree\t") &&
           strstr(r, "\tThree\t") < strstr(r, "\tOne\t"));
    n = readlink(R(ART "/3613f69a.jpg"), link, sizeof link - 1); /* still row "abc 2", Air's */
    assert(n > 0), link[n] = 0;
    snprintf(want, sizeof want, "%s/%08x.jpg", R(CACHE), album_key("Air", "Moon Safari"));
    assert(!strcmp(link, want));

    /* past a page: the cursor, and the next page from it */
    static char big[1 << 20];
    int k = sprintf(big, "abc\n");
    for (int i = 0; i < 120; ++i)
        k += sprintf(big + k, "/mnt/mmc/%d.flac\tSong %d\tA\tB\t\t1\t0\t0\n", i, i);
    put(QUEUE, big);
    put(STATE, "pos=0\nqueue=abc\nshuffle=0\nupnext=\n");
    r = ask("5\tmenu\n");
    assert(rows(r) == ROWS && strstr(r, "\tok\tcovers\t50\n"));
    r = ask("6\tmenu\t100\n");
    assert(rows(r) == 20 && strstr(r, "\tSong 100\t") && strstr(r, "\tok\tcovers\t\n"));

    /* a stale row: refused, nothing asked */
    put(QUEUE, QUEUE_TEXT);
    r = ask("7\tjump\tdef 2\n");
    assert(strstr(r, "\tok\tThe queue has changed\t") && access(R(ASK), F_OK));

    /* a press: the request, the player's answer, then its pos; and a refusal's reason, the toast */
    put(STATE, "status=playing\npos=0\nqueue=abc\n");
    pid_t pid = player(" ok\n");
    int st;
    r = ask("8\tjump\tabc 2\n");
    char *now = slurp(R(STATE)); /* before the child ends: the answer waited for pos */
    assert(strstr(now, "pos=2\n")), free(now);
    assert(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && !WEXITSTATUS(st));
    assert(!strncmp(r, "Q2SPOT/1\n8\tok\t\t\n", 16)); /* no toast */
    put(STATE, "status=playing\npos=0\nqueue=abc\n");
    pid = player(" error 1: No song\n");
    r = ask("9\tjump\tabc 2\n");
    assert(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && !WEXITSTATUS(st));
    assert(strstr(r, "\tok\tNo song\t"));

    char cmd[128];
    snprintf(cmd, sizeof cmd, "rm -rf %s", root);
    assert(!system(cmd));
    puts("ok");
    return 0;
}
