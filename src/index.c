/* The staging area, stored in git's index v2 binary format so the real git can read it. */
#include "gitgud.h"

static uint32_t rd32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static void wr32(sbuf *b, uint32_t v)
{
    unsigned char t[4] = { (unsigned char)(v >> 24), (unsigned char)(v >> 16),
                           (unsigned char)(v >> 8), (unsigned char)v };
    sb_add(b, t, 4);
}

uint32_t mode_from_stat(mode_t m)
{
    if (S_ISLNK(m)) return MODE_LINK;
    return (m & 0100) ? MODE_EXEC : MODE_FILE;
}

void fill_stat(ientry *e, const struct stat *st)
{
    e->ctime_s = (uint32_t)st->st_ctim.tv_sec; e->ctime_ns = (uint32_t)st->st_ctim.tv_nsec;
    e->mtime_s = (uint32_t)st->st_mtim.tv_sec; e->mtime_ns = (uint32_t)st->st_mtim.tv_nsec;
    e->dev = (uint32_t)st->st_dev; e->ino = (uint32_t)st->st_ino;
    e->mode = mode_from_stat(st->st_mode);
    e->uid = st->st_uid; e->gid = st->st_gid;
    e->size = (uint32_t)st->st_size;
}

void index_load(index_t *ix)
{
    memset(ix, 0, sizeof *ix);
    char *path = git_path("index");
    void *data; size_t len;
    if (read_file(path, &data, &len) < 0) {
        if (errno != ENOENT) die("cannot read index: %s", strerror(errno));
        free(path);
        return;
    }
    struct stat st;
    if (stat(path, &st) == 0) ix->mtime_s = st.st_mtim.tv_sec;
    free(path);

    const unsigned char *p = data;
    if (len < 32 || memcmp(p, "DIRC", 4) != 0) die("index file is corrupt (bad signature)");
    uint32_t ver = rd32(p + 4);
    if (ver != 2) die("unsupported index version %u (gitgud reads version 2)", ver);
    oid_t sum;
    sha1_buf(p, len - 20, &sum);
    if (memcmp(sum.b, p + len - 20, 20) != 0) die("index file is corrupt (checksum mismatch)");

    uint32_t n = rd32(p + 8);
    size_t off = 12;
    for (uint32_t i = 0; i < n; i++) {
        if (off + 62 > len - 20) die("index file is truncated");
        const unsigned char *q = p + off;
        ientry e;
        memset(&e, 0, sizeof e);
        e.ctime_s = rd32(q);      e.ctime_ns = rd32(q + 4);
        e.mtime_s = rd32(q + 8);  e.mtime_ns = rd32(q + 12);
        e.dev = rd32(q + 16);     e.ino = rd32(q + 20);
        e.mode = rd32(q + 24);    e.uid = rd32(q + 28);
        e.gid = rd32(q + 32);     e.size = rd32(q + 36);
        memcpy(e.oid.b, q + 40, 20);
        unsigned flags = (unsigned)(q[60] << 8 | q[61]);
        if (flags & 0x3000) die("index contains unmerged entries (not supported)");
        if (flags & 0x4000) die("index uses extended flags (not supported)");
        size_t nl = flags & 0xfff;
        if (nl == 0xfff) nl = strnlen((const char *)q + 62, len - off - 62);
        if (off + 62 + nl >= len - 20) die("index file is truncated");
        e.path = xstrndup((const char *)q + 62, nl);
        index_append(ix, &e);
        off += (62 + nl + 8) & ~(size_t)7;
    }
    free(data);
}

void index_save(index_t *ix)
{
    sbuf b = SBUF_INIT;
    sb_add(&b, "DIRC", 4);
    wr32(&b, 2);
    wr32(&b, (uint32_t)ix->n);
    for (size_t i = 0; i < ix->n; i++) {
        const ientry *e = &ix->e[i];
        size_t nl = strlen(e->path);
        wr32(&b, e->ctime_s); wr32(&b, e->ctime_ns);
        wr32(&b, e->mtime_s); wr32(&b, e->mtime_ns);
        wr32(&b, e->dev); wr32(&b, e->ino);
        wr32(&b, e->mode); wr32(&b, e->uid);
        wr32(&b, e->gid); wr32(&b, e->size);
        sb_add(&b, e->oid.b, 20);
        uint16_t flags = (uint16_t)(nl < 0xfff ? nl : 0xfff);
        char fb[2] = { (char)(flags >> 8), (char)(flags & 0xff) };
        sb_add(&b, fb, 2);
        sb_add(&b, e->path, nl);
        size_t total = (62 + nl + 8) & ~(size_t)7;
        for (size_t k = 62 + nl; k < total; k++) sb_addc(&b, 0);
    }
    oid_t sum;
    sha1_buf(b.buf, b.len, &sum);
    sb_add(&b, sum.b, 20);
    char *path = git_path("index");
    if (write_file_atomic(path, b.buf, b.len, 0644) < 0) die("cannot write index: %s", strerror(errno));
    free(path);
    sb_free(&b);
}

void index_free(index_t *ix)
{
    for (size_t i = 0; i < ix->n; i++) free(ix->e[i].path);
    free(ix->e);
    memset(ix, 0, sizeof *ix);
}

int index_pos(const index_t *ix, const char *path, size_t *pos)
{
    size_t lo = 0, hi = ix->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(ix->e[mid].path, path);
        if (c == 0) { if (pos) *pos = mid; return 1; }
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    if (pos) *pos = lo;
    return 0;
}

ientry *index_find(const index_t *ix, const char *path)
{
    size_t p;
    return index_pos(ix, path, &p) ? &ix->e[p] : NULL;
}

static void grow(index_t *ix)
{
    if (ix->n == ix->cap) {
        ix->cap = ix->cap ? ix->cap * 2 : 64;
        ix->e = xrealloc(ix->e, ix->cap * sizeof(ientry));
    }
}

void index_append(index_t *ix, ientry *e)
{
    grow(ix);
    ix->e[ix->n++] = *e;
}

void index_remove(index_t *ix, const char *path)
{
    size_t p;
    if (!index_pos(ix, path, &p)) return;
    free(ix->e[p].path);
    memmove(&ix->e[p], &ix->e[p + 1], (ix->n - p - 1) * sizeof(ientry));
    ix->n--;
}

void index_put(index_t *ix, ientry *e)
{
    size_t pos;
    if (index_pos(ix, e->path, &pos)) {
        free(ix->e[pos].path);
        ix->e[pos] = *e;
        return;
    }
    /* directory/file conflicts: a file replaces a directory of the same name and vice versa */
    for (char *s = strchr(e->path, '/'); s; s = strchr(s + 1, '/')) {
        char *pre = xstrndup(e->path, (size_t)(s - e->path));
        index_remove(ix, pre);
        free(pre);
    }
    char *dp = xasprintf("%s/", e->path);
    size_t dl = strlen(dp), p2, q;
    index_pos(ix, dp, &p2);
    for (q = p2; q < ix->n && strncmp(ix->e[q].path, dp, dl) == 0; q++) free(ix->e[q].path);
    if (q > p2) {
        memmove(&ix->e[p2], &ix->e[q], (ix->n - q) * sizeof(ientry));
        ix->n -= q - p2;
    }
    free(dp);
    index_pos(ix, e->path, &pos);
    grow(ix);
    memmove(&ix->e[pos + 1], &ix->e[pos], (ix->n - pos) * sizeof(ientry));
    ix->e[pos] = *e;
    ix->n++;
}

/* Read a work-tree file (or symlink target) the way it would be stored as a blob. */
int wt_read(const char *path, const struct stat *st, void **data, size_t *len)
{
    if (S_ISLNK(st->st_mode)) {
        char *buf = xmalloc((size_t)st->st_size + 2);
        ssize_t n = readlink(path, buf, (size_t)st->st_size + 1);
        if (n < 0) { free(buf); return -1; }
        buf[n] = 0;
        *data = buf; *len = (size_t)n;
        return 0;
    }
    if (S_ISREG(st->st_mode)) return read_file(path, data, len);
    errno = EINVAL;
    return -1;
}

int entry_wt_clean(const index_t *ix, const ientry *e)
{
    struct stat st;
    if (lstat(e->path, &st) < 0) return -1;
    if (!S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode)) return 0;
    if (mode_from_stat(st.st_mode) != e->mode) return 0;
    /* stat shortcut, guarded against "racily clean" entries written in the same second as the index */
    if ((uint32_t)st.st_size == e->size && (uint32_t)st.st_mtim.tv_sec == e->mtime_s &&
        (uint32_t)st.st_mtim.tv_nsec == e->mtime_ns && (uint32_t)st.st_ino == e->ino &&
        e->mtime_s != 0 && (time_t)e->mtime_s < ix->mtime_s)
        return 1;
    void *data; size_t len;
    if (wt_read(e->path, &st, &data, &len) < 0) return 0;
    oid_t o;
    hash_object_buf("blob", data, len, 0, &o);
    free(data);
    return oid_eq(&o, &e->oid);
}
