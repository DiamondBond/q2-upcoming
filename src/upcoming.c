/* Upcoming for the Shanling Q2, a Q2 Pod card app (README.md): the queue as Cover Flow, from the
 * song playing to the ones after it in the order they play. Its page is one Q2SPOT/1 level
 * (q2-pod's docs/librespot.md) whose reply says "covers", so Q2 Pod draws it as the theme's own
 * Cover Flow. The queue and the order come from Q2 Pod's player files (q2app's player=1):
 * /tmp/q2-player and /tmp/q2-player.queue. Each cover is the album's picture from Cover Flow's own
 * cache on the card, linked, never decoded here. Centre plays the song, through
 * /tmp/q2-upcoming.player. */
#include <dirent.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define SOCK "/tmp/q2-upcoming.browse.sock"
#define CAPS "/tmp/q2-addon.caps"
#define STATE "/tmp/q2-player"
#define QUEUE "/tmp/q2-player.queue"
#define ASK "/tmp/q2-upcoming.player"
#define DONE ASK ".done"
#define ART "/tmp/q2-upcoming.art"
#define CACHE "/mnt/mmc/.coverflow" /* Cover Flow's covers, <key>.jpg, 160 px */
#define REPLY_MAX (64 << 10)        /* Q2SPOT/1's limits */
#define REQ_MAX (8 << 10)
#define ROWS 50     /* a reply's rows, as Q2 Pod reads them */
#define COVERS 500  /* and the pages it fetches for covers: ten */
#define SHUFFLED 50 /* the order Q2 Pod gives under a shuffle (its upnext) */
#define FILE_MAX (4 << 20)
#define IDLE_S 300

/* A path, under UPCOMING_ROOT on a computer (the checks), as it is on the Q2 otherwise. */
static const char *R(const char *path) {
    static char buf[4][600];
    static unsigned k;
    const char *root = getenv("UPCOMING_ROOT");
    char *b = buf[k++ & 3];
    snprintf(b, sizeof *buf, "%s%s", root ? root : "", path);
    return b;
}

static void nap(int ms) {
    struct timespec t = { 0, ms * 1000000L };
    nanosleep(&t, 0);
}

/* A file's text, NUL-ended, malloc'd; 0 when it can't be read. */
static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    char *b = f ? malloc(FILE_MAX + 1) : 0;
    size_t n = b ? fread(b, 1, FILE_MAX, f) : 0;
    if (f) fclose(f);
    if (b) b[n] = 0;
    return b;
}

/* key's value in a key=value text, copied into out (room bytes); "" when it isn't there. */
static const char *value(const char *text, const char *key, char *out, size_t room) {
    size_t k = strlen(key);
    out[0] = 0;
    for (const char *l = text; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : 0)
        if (!strncmp(l, key, k) && l[k] == '=') {
            snprintf(out, room, "%.*s", (int)strcspn(l + k + 1, "\n"), l + k + 1);
            break;
        }
    return out;
}

/* FNV-1a 32, as Q2 Pod hashes a row's uri and context for its cover's name. */
static unsigned fnv1a(unsigned h, const char *s) {
    for (; *s; ++s) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}
/* Cover Flow's album key (q2-pod's tags_key): each string then one more step, as a separator. */
static unsigned album_key(const char *artist, const char *album) {
    return fnv1a(fnv1a(2166136261u, artist) * 16777619u, album) * 16777619u;
}

static int has_cap(const char *word) {
    char caps[1024] = " ", want[40];
    FILE *f = fopen(R(CAPS), "rb");
    size_t n = f ? fread(caps + 1, 1, sizeof caps - 3, f) : 0;
    if (f) fclose(f);
    caps[n + 1] = ' ', caps[n + 2] = 0;
    for (char *c = caps; *c; ++c)
        if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
    snprintf(want, sizeof want, " %s ", word);
    return !!strstr(caps, want);
}

/* ---- Replies ------------------------------------------------------------------------------ */

typedef struct {
    char rows[REPLY_MAX];
    int n, count;
    char status[16], msg[128], cursor[24];
} rep_t;

/* s escaped into o (room bytes), cut at max bytes on a character's boundary; its length, -1 when
 * it doesn't fit. */
static int esc(char *o, int room, const char *s, int max) {
    int k = 0, n = (int)strlen(s);
    if (n > max) {
        n = max;
        while (n && ((unsigned char)s[n] & 0xc0) == 0x80) --n;
    }
    for (int i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (k + 3 >= room) return -1;
        if (c == '%' || c == '\t' || c == '\n' || c == '\r')
            k += sprintf(o + k, "%%%02X", c);
        else
            o[k++] = (char)c;
    }
    return k;
}
/* A row; 0 when the reply has no room for it. */
static int row(rep_t *r, const char *kind, const char *uri, const char *title, const char *sub,
               const char *ctx, const char *position) {
    const char *f[] = { kind, uri, title, sub, ctx, position };
    char text[2048];
    int k = 0;
    for (int i = 0; i < 6; ++i) {
        int n = esc(text + k, (int)sizeof text - k - 2, f[i], i == 2 || i == 3 ? 255 : 1024);
        if (n < 0) return 1;
        k += n;
        text[k++] = i < 5 ? '\t' : '\n';
    }
    if (r->count == ROWS || r->n + k > REPLY_MAX - 512) return 0; /* the header's room */
    memcpy(r->rows + r->n, text, (size_t)k);
    r->n += k, r->count++;
    return 1;
}
static void say(rep_t *r, const char *msg) { snprintf(r->msg, sizeof r->msg, "%s", msg); }

/* ---- The queue ---------------------------------------------------------------------------- */

/* The queue's records, split in place: rec[i] is record i's line, its fields tab-separated. */
typedef struct {
    char *text;
    char *rec[5000];
    unsigned n, hash;
} queue_t;

static int queue_read(queue_t *q) {
    q->n = 0;
    if (!(q->text = slurp(R(QUEUE)))) return 0;
    char *l = q->text, *e;
    q->hash = (unsigned)strtoul(l, &e, 16);
    for (l = strchr(l, '\n'); l && *++l && q->n < 5000; l = strchr(l, '\n')) {
        if (!strncmp(l, "more\t", 5)) break;
        q->rec[q->n++] = l;
    }
    for (unsigned i = 0; i < q->n; ++i) *strchrnul(q->rec[i], '\n') = 0;
    return 1;
}
/* Field f (0 path, 1 title, 2 artist, 3 album) of record i, copied into out. */
static const char *field(const queue_t *q, unsigned i, int f, char *out, size_t room) {
    const char *s = q->rec[i];
    for (; f && s; --f) s = strchr(s, '\t') ? strchr(s, '\t') + 1 : 0;
    snprintf(out, room, "%.*s", s ? (int)strcspn(s, "\t") : 0, s ? s : "");
    return out;
}

/* The play order from the song playing, as queue indices into idx: the song, then upnext's under a
 * shuffle, or the queue's own after it. ponytail: Q2 Pod tells at most SHUFFLED of a shuffle's
 * order, and nothing of what played before. */
static unsigned order(const char *state, unsigned n, unsigned *idx) {
    char v[1024];
    unsigned pos = (unsigned)atoi(value(state, "pos", v, sizeof v)), k = 0;
    if (!*v || pos >= n) return 0;
    idx[k++] = pos;
    if (*value(state, "upnext", v, sizeof v)) {
        for (char *s = v, *e; *s && k < COVERS; s = e + (*e == ',')) {
            unsigned i = (unsigned)strtoul(s, &e, 10);
            if (e == s) break;
            if (i < n) idx[k++] = i; /* one past the file's records has no row */
        }
        return k;
    }
    char sh[8];
    unsigned last = atoi(value(state, "shuffle", sh, sizeof sh)) ? SHUFFLED : COVERS - 1;
    for (unsigned i = pos + 1; i < n && k <= last; ++i) idx[k++] = i;
    return k;
}

/* The art folder emptied: the last list's covers go. */
static void art_clear(void) {
    DIR *d = opendir(R(ART));
    char p[700];
    for (struct dirent *e; d && (e = readdir(d));)
        if (e->d_name[0] != '.') snprintf(p, sizeof p, "%s/%s", R(ART), e->d_name), unlink(p);
    if (d) closedir(d);
    mkdir(R(ART), 0755);
}
/* The row's cover: a link, named as Q2 Pod looks for it, to the album's in Cover Flow's cache. An
 * album Cover Flow hasn't drawn yet has none there, and shows the placeholder. */
static void art_link(const char *uri, const char *ctx, const char *artist, const char *album) {
    char to[600], at[600], tmp[620];
    snprintf(to, sizeof to, "%s/%08x.jpg", R(CACHE), album_key(artist, album));
    snprintf(at, sizeof at, "%s/%08x.jpg", R(ART),
             fnv1a(fnv1a(fnv1a(2166136261u, uri), "\t"), ctx));
    snprintf(tmp, sizeof tmp, "%s.tmp", at);
    unlink(tmp);
    if (symlink(to, tmp) || rename(tmp, at)) unlink(tmp);
}

static void page_menu(rep_t *r, const char *cursor) {
    static unsigned idx[COVERS];
    static queue_t q;
    char *state = 0;
    for (int i = 0; i < 20 && !(state = slurp(R(STATE))) && has_cap("player"); ++i)
        nap(50); /* the app just started: Q2 Pod writes it on its next look */
    unsigned k = state && queue_read(&q) ? order(state, q.n, idx) : 0;
    unsigned i = (unsigned)atoi(cursor);
    if (!k) {
        row(r, "info", "", has_cap("player") ? "Nothing playing" : "Update Q2 Pod", "", "", "");
        say(r, "refresh"); /* asked again every 2 s: covers once a song plays */
    }
    if (k && !i) art_clear();
    for (; i < k; ++i) {
        char ctx[32], title[1024], artist[1024], album[1024];
        snprintf(ctx, sizeof ctx, "%x %u", q.hash, idx[i]);
        field(&q, idx[i], 1, title, sizeof title);
        field(&q, idx[i], 2, artist, sizeof artist);
        field(&q, idx[i], 3, album, sizeof album);
        /* ponytail: no hold. One that changes the rows leaves the covers up as they were, as Q2
         * Pod reopens them only over its page; a hold's Remove needs that first. */
        if (!row(r, "action", "jump", title, artist, ctx, "")) break;
        art_link("jump", ctx, artist, album);
    }
    if (k) say(r, "covers");
    if (k && i < k) snprintf(r->cursor, sizeof r->cursor, "%u", i);
    free(state), free(q.text);
}

/* "jump <index>" to Q2 Pod's player, the row's queue still the one playing; its answer waited for,
 * then the state's pos, so the covers asked for next open on the song. */
static void jump(rep_t *r, const char *ctx) {
    char *state = slurp(R(STATE)), v[32], req[96], seq[24], *done = 0;
    unsigned hash, at;
    if (!state || sscanf(ctx, "%x %u", &hash, &at) != 2 ||
        strtoul(value(state, "queue", v, sizeof v), 0, 16) != hash) {
        say(r, "The queue has changed");
        free(state);
        return;
    }
    static unsigned n;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    snprintf(seq, sizeof seq, "%lx%x", (long)t.tv_nsec, ++n);
    int len = snprintf(req, sizeof req, "%s\njump %u\n", seq, at);
    char tmp[620];
    snprintf(tmp, sizeof tmp, "%s.tmp", R(ASK));
    FILE *f = fopen(tmp, "wb");
    int ok = f && fwrite(req, 1, (size_t)len, f) == (size_t)len;
    if (f && fclose(f)) ok = 0;
    if (!ok || rename(tmp, R(ASK))) {
        unlink(tmp);
        say(r, "Couldn't ask the player");
        free(state);
        return;
    }
    size_t sl = strlen(seq);
    for (int i = 0; i < 100; ++i, nap(20)) { /* Q2 Pod reads it within about 30 ms */
        done = slurp(R(DONE));
        if (done && !strncmp(done, seq, sl) && done[sl] == ' ') break;
        free(done), done = 0;
    }
    char *why = done ? strstr(done, ": ") : 0;
    if (!done)
        say(r, "The player didn't answer");
    else if (why)
        say(r, why + 2), r->msg[strcspn(r->msg, "\n")] = 0;
    for (int i = 0; done && !why && i < 50; ++i, nap(20)) { /* not any change: sec ticks */
        char *now = slurp(R(STATE));
        int there = now && *value(now, "pos", v, sizeof v) && (unsigned)atoi(v) == at;
        free(now);
        if (there) break;
    }
    free(done), free(state);
}

/* ---- The server --------------------------------------------------------------------------- */

static void handle(char **a, int n, rep_t *r) {
    const char *op = n > 1 ? a[1] : "", *x = n > 2 ? a[2] : "";
    snprintf(r->status, sizeof r->status, "ok");
    if (!strcmp(op, "menu"))
        page_menu(r, x);
    else if (!strcmp(op, "jump"))
        jump(r, x);
    else
        snprintf(r->status, sizeof r->status, "unsupported");
}

static int hexv(char c) {
    return c >= '0' && c <= '9'                 ? c - '0'
           : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10
                                                : -1;
}
/* s's escapes undone in place: 0 when one isn't a % and two hex digits, or is a NUL's. */
static int unescape(char *s) {
    char *o = s;
    for (; *s; ++o) {
        if (*s != '%') {
            *o = *s++;
            continue;
        }
        int hi = hexv(s[1]), lo = hi < 0 ? -1 : hexv(s[2]);
        if (lo < 0 || !(hi << 4 | lo)) return 0;
        *o = (char)(hi << 4 | lo), s += 3;
    }
    *o = 0;
    return 1;
}

static void serve_one(int fd) {
    static char req[REQ_MAX + 1];
    static rep_t r;
    struct timeval tv = { 5, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    int n = 0;
    for (int in; n < REQ_MAX && (in = (int)read(fd, req + n, (size_t)(REQ_MAX - n))) > 0;) n += in;
    req[n] = 0;
    r.n = r.count = 0, r.status[0] = r.msg[0] = r.cursor[0] = 0;
    char *a[16], *first = n < REQ_MAX && !strncmp(req, "Q2SPOT/1\n", 9) ? req + 9 : 0;
    int k = 0;
    if (first) {
        first[strcspn(first, "\n")] = 0;
        for (char *s = first; s && k < 16;) a[k++] = strsep(&s, "\t");
        for (int i = 0; i < k; ++i)
            if (!unescape(a[i])) k = 0;
    }
    if (k >= 2)
        handle(a, k, &r);
    else
        snprintf(r.status, sizeof r.status, "bad");
    char head[512], m[400], cu[64], id[32] = "0";
    if (k) snprintf(id, sizeof id, "%.20s", a[0]);
    int mn = esc(m, sizeof m, r.msg, 120), cn = esc(cu, sizeof cu, r.cursor, 24);
    m[mn < 0 ? 0 : mn] = 0, cu[cn < 0 ? 0 : cn] = 0;
    int h = snprintf(head, sizeof head, "Q2SPOT/1\n%s\t%s\t%s\t%s\n", id, r.status, m, cu);
    if (write(fd, head, (size_t)h) == h)
        for (int at = 0, w; at < r.n; at += w)
            if ((w = (int)write(fd, r.rows + at, (size_t)(r.n - at))) <= 0) break;
    close(fd);
}

static volatile sig_atomic_t quit;
static void on_term(int sig) { quit = sig; }

static int serve(void) {
    struct sigaction sa = { 0 };
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, 0);
    sigaction(SIGINT, &sa, 0);
    signal(SIGPIPE, SIG_IGN);
    struct sockaddr_un addr = { AF_UNIX, "" };
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", R(SOCK));
    unlink(addr.sun_path);
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0 || bind(s, (struct sockaddr *)&addr, sizeof addr) || listen(s, 4)) return 1;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    time_t last = t.tv_sec;
    while (!quit && t.tv_sec - last <= IDLE_S) { /* idle, it ends: Q2 Pod starts it again */
        struct pollfd p = { s, POLLIN, 0 };
        if (poll(&p, 1, 1000) > 0) {
            int fd = accept(s, 0, 0);
            if (fd >= 0) serve_one(fd), last = t.tv_sec;
        }
        clock_gettime(CLOCK_MONOTONIC, &t);
    }
    close(s);
    unlink(addr.sun_path);
    art_clear();
    rmdir(R(ART));
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--version")) return puts(VERSION) < 0;
    return serve();
}
