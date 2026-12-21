/* Loose object store: zlib-compressed "<type> <size>\0<data>" files. */
#include "gitgud.h"
#include <zlib.h>
#include <dirent.h>

int hash_object_buf(const char *type, const void *data, size_t len, int write, oid_t *out)
{
    char hdr[64];
    int hl = snprintf(hdr, sizeof hdr, "%s %zu", type, len) + 1;   /* includes the NUL */
    sha1_ctx c;
    sha1_init(&c);
    sha1_update(&c, hdr, (size_t)hl);
    sha1_update(&c, data, len);
    sha1_final(&c, out->b);
    if (!write) return 0;
    if (object_exists(out)) return 0;

    size_t rawlen = (size_t)hl + len;
    unsigned char *raw = xmalloc(rawlen);
    memcpy(raw, hdr, (size_t)hl);
    if (len) memcpy(raw + hl, data, len);
    uLongf zl = compressBound((uLong)rawlen);
    unsigned char *z = xmalloc(zl);
    if (compress2(z, &zl, raw, (uLong)rawlen, Z_DEFAULT_COMPRESSION) != Z_OK) die("zlib compression failed");
    free(raw);

    const char *hex = oid_hex(out);
    char *path = git_path("objects/%.2s/%s", hex, hex + 2);
    if (mkdir_parents(path) < 0) die("cannot create object directory for %s", hex);
    if (write_file_atomic(path, z, zl, 0444) < 0) die("cannot write object %s: %s", hex, strerror(errno));
    free(path); free(z);
    return 0;
}

int object_exists(const oid_t *oid)
{
    const char *hex = oid_hex(oid);
    char *path = git_path("objects/%.2s/%s", hex, hex + 2);
    int r = path_exists(path);
    free(path);
    return r || pack_has(oid);
}

void *read_object(const oid_t *oid, char *type, size_t *len)
{
    const char *hex = oid_hex(oid);
    char *path = git_path("objects/%.2s/%s", hex, hex + 2);
    void *zdata; size_t zlen;
    int rc = read_file(path, &zdata, &zlen);
    free(path);
    if (rc < 0) return pack_read_object(oid, type, len);   /* not loose: try the packfiles */

    z_stream zs;
    memset(&zs, 0, sizeof zs);
    if (inflateInit(&zs) != Z_OK) die("zlib init failed");
    size_t cap = zlen * 4 + 256, n = 0;
    unsigned char *out = xmalloc(cap + 1);
    zs.next_in = zdata; zs.avail_in = (uInt)zlen;
    int zr;
    do {
        if (n == cap) { cap *= 2; out = xrealloc(out, cap + 1); }
        zs.next_out = out + n; zs.avail_out = (uInt)(cap - n);
        zr = inflate(&zs, Z_NO_FLUSH);
        n = cap - zs.avail_out;
        if (zr != Z_OK && zr != Z_STREAM_END) die("corrupt object %s (zlib error %d)", hex, zr);
    } while (zr != Z_STREAM_END);
    inflateEnd(&zs);
    free(zdata);

    out[n] = 0;
    unsigned char *nul = memchr(out, 0, n);
    char t[16]; unsigned long sz;
    if (!nul || sscanf((char *)out, "%15s %lu", t, &sz) != 2) die("corrupt object header in %s", hex);
    size_t hl = (size_t)(nul - out) + 1;
    if (n - hl != sz) die("object %s has wrong size (header %lu, actual %zu)", hex, sz, n - hl);
    memmove(out, out + hl, sz);
    out[sz] = 0;
    strcpy(type, t);
    *len = sz;
    return out;
}

int resolve_prefix(const char *hex, size_t n, oid_t *out)
{
    if (n < 4 || n > 40) return -1;
    oid_t cand[2];
    size_t nc = 0;
    char dirname[3] = { hex[0], hex[1], 0 };
    char *dp = git_path("objects/%s", dirname);
    DIR *d = opendir(dp);
    free(dp);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d))) {
            if (strlen(de->d_name) != 38 || strncasecmp(de->d_name, hex + 2, n - 2) != 0) continue;
            char full[41];
            snprintf(full, sizeof full, "%s%s", dirname, de->d_name);
            oid_t o;
            if (oid_from_hex(full, &o) < 0) continue;
            if (nc == 0 || !oid_eq(&cand[0], &o)) { if (nc < 2) cand[nc] = o; nc++; }
        }
        closedir(d);
    }
    oid_t pk[2];
    size_t np = pack_prefix_matches(hex, n, pk, 2);
    for (size_t i = 0; i < np; i++) {
        int dup = 0;
        for (size_t k = 0; k < nc && k < 2; k++) if (oid_eq(&cand[k], &pk[i])) dup = 1;
        if (!dup) { if (nc < 2) cand[nc] = pk[i]; nc++; }
    }
    if (nc == 0) return -1;
    if (nc > 1) return -2;
    *out = cand[0];
    return 0;
}
