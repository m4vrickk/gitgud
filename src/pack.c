/* Read-only packfile support: .idx v2 lookup, zlib entries, OFS_DELTA and REF_DELTA chains. */
#include "gitgud.h"
#include <zlib.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/mman.h>

typedef struct {
    const unsigned char *idx, *pack;
    size_t idxlen, packlen;
    uint32_t n;
    const unsigned char *fan, *sha, *off, *off64;
} pack_t;

static pack_t *packs;
static size_t npacks;
static int packs_loaded;

static uint32_t be32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static const unsigned char *map_file(const char *path, size_t *len)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) < 0 || st.st_size == 0) { close(fd); return NULL; }
    void *p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (p == MAP_FAILED) return NULL;
    *len = (size_t)st.st_size;
    return p;
}

static void load_packs(void)
{
    if (packs_loaded) return;
    packs_loaded = 1;
    char *dp = git_path("objects/pack");
    DIR *d = opendir(dp);
    if (!d) { free(dp); return; }
    struct dirent *de;
    while ((de = readdir(d))) {
        size_t nl = strlen(de->d_name);
        if (nl < 5 || strcmp(de->d_name + nl - 4, ".idx") != 0) continue;
        char *ip = xasprintf("%s/%s", dp, de->d_name);
        char *pp = xasprintf("%s/%.*s.pack", dp, (int)(nl - 4), de->d_name);
        pack_t p;
        memset(&p, 0, sizeof p);
        p.idx = map_file(ip, &p.idxlen);
        p.pack = map_file(pp, &p.packlen);
        int ok = p.idx && p.pack && p.idxlen >= 8 + 1024 + 40 && p.packlen >= 32 &&
                 memcmp(p.idx, "\377tOc", 4) == 0 && be32(p.idx + 4) == 2 &&
                 memcmp(p.pack, "PACK", 4) == 0 && (be32(p.pack + 4) == 2 || be32(p.pack + 4) == 3);
        if (ok) {
            p.n = be32(p.idx + 8 + 255 * 4);
            p.fan = p.idx + 8;
            p.sha = p.idx + 8 + 1024;
            p.off = p.sha + (size_t)p.n * 24;                 /* skip sha (20) + crc (4) per entry */
            p.off64 = p.off + (size_t)p.n * 4;
            ok = p.idxlen >= 8 + 1024 + (size_t)p.n * 28 + 40;
        }
        if (ok) {
            packs = xrealloc(packs, (npacks + 1) * sizeof *packs);
            packs[npacks++] = p;
        } else {
            warn("ignoring unusable pack '%s'", pp);
        }
        free(ip); free(pp);
    }
    closedir(d);
    free(dp);
}

static int pack_find(const pack_t *p, const oid_t *o, uint64_t *offset)
{
    unsigned first = o->b[0];
    uint32_t lo = first ? be32(p->fan + (first - 1) * 4) : 0, hi = be32(p->fan + first * 4);
    if (hi > p->n) hi = p->n;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        int c = memcmp(p->sha + (size_t)mid * 20, o->b, 20);
        if (c == 0) {
            uint32_t v = be32(p->off + (size_t)mid * 4);
            if (v & 0x80000000u) {
                size_t i = v & 0x7fffffffu;
                const unsigned char *q = p->off64 + i * 8;
                if ((size_t)(q + 8 - p->idx) > p->idxlen - 40) die("corrupt pack index");
                *offset = ((uint64_t)be32(q) << 32) | be32(q + 4);
            } else *offset = v;
            return 1;
        }
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    return 0;
}

/* ------------------------------------------------------------ delta cache */
#define CACHE_N 32
#define CACHE_MAX_OBJ (2u << 20)
static struct { const pack_t *p; uint64_t off; int type; size_t len; unsigned char *data; } cache[CACHE_N];
static unsigned cache_next;

static unsigned char *cache_get(const pack_t *p, uint64_t off, int *type, size_t *len)
{
    for (int i = 0; i < CACHE_N; i++)
        if (cache[i].data && cache[i].p == p && cache[i].off == off) {
            unsigned char *r = xmalloc(cache[i].len + 1);
            memcpy(r, cache[i].data, cache[i].len + 1);
            *type = cache[i].type; *len = cache[i].len;
            return r;
        }
    return NULL;
}

static void cache_put(const pack_t *p, uint64_t off, int type, const unsigned char *d, size_t len)
{
    if (len > CACHE_MAX_OBJ) return;
    unsigned i = cache_next++ % CACHE_N;
    free(cache[i].data);
    cache[i].data = xmalloc(len + 1);
    memcpy(cache[i].data, d, len + 1);
    cache[i].p = p; cache[i].off = off; cache[i].type = type; cache[i].len = len;
}

/* ------------------------------------------------------------- unpacking */
static unsigned char *inflate_at(const pack_t *p, size_t pos, size_t size)
{
    if (pos >= p->packlen - 20) die("corrupt pack: entry past end of file");
    unsigned char *out = xmalloc(size + 1);
    z_stream zs;
    memset(&zs, 0, sizeof zs);
    if (inflateInit(&zs) != Z_OK) die("zlib init failed");
    size_t avail = p->packlen - 20 - pos;
    zs.next_in = (unsigned char *)(uintptr_t)(p->pack + pos);
    zs.avail_in = avail > UINT_MAX ? UINT_MAX : (uInt)avail;
    zs.next_out = out;
    zs.avail_out = (uInt)(size + 1);
    int r = inflate(&zs, Z_FINISH);
    if (r != Z_STREAM_END || zs.total_out != size) die("corrupt pack: bad compressed entry (zlib %d)", r);
    inflateEnd(&zs);
    out[size] = 0;
    return out;
}

static size_t delta_varint(const unsigned char **pp, const unsigned char *end)
{
    size_t v = 0;
    int shift = 0;
    unsigned char c;
    do {
        if (*pp >= end) die("corrupt delta");
        c = *(*pp)++;
        v |= (size_t)(c & 0x7f) << shift;
        shift += 7;
    } while (c & 0x80);
    return v;
}

static unsigned char *apply_delta(const unsigned char *base, size_t bl, const unsigned char *d, size_t dl, size_t *outlen)
{
    const unsigned char *p = d, *end = d + dl;
    if (delta_varint(&p, end) != bl) die("corrupt delta: base size mismatch");
    size_t dst = delta_varint(&p, end), o = 0;
    unsigned char *out = xmalloc(dst + 1);
#define NEED(n) do { if ((size_t)(end - p) < (size_t)(n)) die("corrupt delta: truncated"); } while (0)
    while (p < end) {
        unsigned c = *p++;
        if (c & 0x80) {
            size_t off = 0, sz = 0;
            if (c & 0x01) { NEED(1); off = *p++; }
            if (c & 0x02) { NEED(1); off |= (size_t)*p++ << 8; }
            if (c & 0x04) { NEED(1); off |= (size_t)*p++ << 16; }
            if (c & 0x08) { NEED(1); off |= (size_t)*p++ << 24; }
            if (c & 0x10) { NEED(1); sz = *p++; }
            if (c & 0x20) { NEED(1); sz |= (size_t)*p++ << 8; }
            if (c & 0x40) { NEED(1); sz |= (size_t)*p++ << 16; }
            if (!sz) sz = 0x10000;
            if (off > bl || sz > bl - off || sz > dst - o) die("corrupt delta: bad copy");
            memcpy(out + o, base + off, sz);
            o += sz;
        } else if (c) {
            NEED(c);
            if (c > dst - o) die("corrupt delta: bad insert");
            memcpy(out + o, p, c);
            p += c; o += c;
        } else die("corrupt delta: reserved opcode");
    }
#undef NEED
    if (o != dst) die("corrupt delta: result size mismatch");
    out[dst] = 0;
    *outlen = dst;
    return out;
}

static const char *const type_names[] = { NULL, "commit", "tree", "blob", "tag" };

static int type_from_name(const char *n)
{
    for (int i = 1; i <= 4; i++) if (strcmp(n, type_names[i]) == 0) return i;
    return 0;
}

static unsigned char *unpack_entry(const pack_t *p, uint64_t off, int *type, size_t *len, int depth)
{
    if (depth > 10000) die("corrupt pack: delta chain too long");
    unsigned char *hit = cache_get(p, off, type, len);
    if (hit) return hit;
    if (off < 12 || off >= p->packlen - 20) die("corrupt pack: bad object offset");
    size_t pos = (size_t)off;
    const unsigned char *end = p->pack + p->packlen - 20;
    unsigned c = p->pack[pos++];
    int t = (c >> 4) & 7;
    size_t size = c & 15;
    int shift = 4;
    while (c & 0x80) {
        if (p->pack + pos >= end) die("corrupt pack: truncated header");
        c = p->pack[pos++];
        size |= (size_t)(c & 0x7f) << shift;
        shift += 7;
    }
    unsigned char *result;
    if (t >= 1 && t <= 4) {
        result = inflate_at(p, pos, size);
        *type = t; *len = size;
    } else if (t == 6 || t == 7) {
        unsigned char *base;
        int bt;
        size_t bl;
        if (t == 6) {
            if (p->pack + pos >= end) die("corrupt pack: truncated header");
            c = p->pack[pos++];
            uint64_t back = c & 0x7f;
            while (c & 0x80) {
                if (p->pack + pos >= end) die("corrupt pack: truncated header");
                c = p->pack[pos++];
                back = ((back + 1) << 7) | (c & 0x7f);
            }
            if (back == 0 || back > off) die("corrupt pack: bad delta base offset");
            base = unpack_entry(p, off - back, &bt, &bl, depth + 1);
        } else {
            if (p->pack + pos + 20 > end) die("corrupt pack: truncated header");
            oid_t bo;
            memcpy(bo.b, p->pack + pos, 20);
            pos += 20;
            char tn[16];
            base = read_object(&bo, tn, &bl);
            if (!base) die("corrupt pack: missing delta base %s", oid_hex(&bo));
            bt = type_from_name(tn);
        }
        unsigned char *delta = inflate_at(p, pos, size);
        result = apply_delta(base, bl, delta, size, len);
        *type = bt;
        free(base); free(delta);
    } else die("corrupt pack: unknown object type %d", t);
    cache_put(p, off, *type, result, *len);
    return result;
}

/* ------------------------------------------------------------- interface */
void *pack_read_object(const oid_t *oid, char *type, size_t *len)
{
    load_packs();
    for (size_t i = 0; i < npacks; i++) {
        uint64_t off;
        if (!pack_find(&packs[i], oid, &off)) continue;
        int t;
        unsigned char *d = unpack_entry(&packs[i], off, &t, len, 0);
        strcpy(type, type_names[t]);
        return d;
    }
    return NULL;
}

int pack_has(const oid_t *oid)
{
    load_packs();
    uint64_t off;
    for (size_t i = 0; i < npacks; i++) if (pack_find(&packs[i], oid, &off)) return 1;
    return 0;
}

size_t pack_prefix_matches(const char *hex, size_t n, oid_t *out, size_t max)
{
    load_packs();
    size_t found = 0;
    unsigned first = (unsigned)(hexval(hex[0]) << 4 | hexval(hex[1]));
    for (size_t i = 0; i < npacks && found < max; i++) {
        const pack_t *p = &packs[i];
        uint32_t lo = first ? be32(p->fan + (first - 1) * 4) : 0, hi = be32(p->fan + first * 4);
        if (hi > p->n) hi = p->n;
        for (uint32_t k = lo; k < hi && found < max; k++) {
            oid_t o;
            memcpy(o.b, p->sha + (size_t)k * 20, 20);
            if (strncasecmp(oid_hex(&o), hex, n) == 0) out[found++] = o;
        }
    }
    return found;
}
