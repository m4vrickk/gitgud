#include "gitgud.h"
#include <fcntl.h>
#include <dirent.h>

/* ---------------------------------------------------------------- oid */
int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int oid_is_null(const oid_t *o)
{
    for (int i = 0; i < 20; i++) if (o->b[i]) return 0;
    return 1;
}

const char *oid_hex(const oid_t *o)
{
    static char bufs[8][41];
    static int n;
    char *b = bufs[n++ & 7];
    for (int i = 0; i < 20; i++) sprintf(b + i * 2, "%02x", o->b[i]);
    return b;
}

int oid_from_hex(const char *hex, oid_t *out)
{
    for (int i = 0; i < 20; i++) {
        int h = hexval(hex[i*2]);
        if (h < 0) return -1;
        int l = hexval(hex[i*2+1]);
        if (l < 0) return -1;
        out->b[i] = (unsigned char)(h << 4 | l);
    }
    return 0;
}

/* -------------------------------------------------------------- errors */
void die(const char *fmt, ...)
{
    va_list ap;
    fflush(stdout);
    fputs("fatal: ", stderr);
    va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    fputc('\n', stderr);
    exit(128);
}

void warn(const char *fmt, ...)
{
    va_list ap;
    fflush(stdout);
    fputs("warning: ", stderr);
    va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    fputc('\n', stderr);
}

void *xmalloc(size_t n) { void *p = malloc(n ? n : 1); if (!p) die("out of memory"); return p; }
void *xcalloc(size_t n, size_t m) { void *p = calloc(n ? n : 1, m ? m : 1); if (!p) die("out of memory"); return p; }
void *xrealloc(void *p, size_t n) { p = realloc(p, n ? n : 1); if (!p) die("out of memory"); return p; }
char *xstrdup(const char *s) { return strcpy(xmalloc(strlen(s) + 1), s); }
char *xstrndup(const char *s, size_t n)
{
    char *r = xmalloc(n + 1);
    memcpy(r, s, n); r[n] = 0;
    return r;
}

char *xasprintf(const char *fmt, ...)
{
    va_list ap, ap2;
    va_start(ap, fmt); va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *r = xmalloc((size_t)n + 1);
    vsnprintf(r, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    return r;
}

/* --------------------------------------------------------------- sbuf */
void sb_grow(sbuf *s, size_t extra)
{
    if (s->buf && s->len + extra + 1 <= s->cap) return;
    size_t nc = s->cap ? s->cap : 64;
    while (nc < s->len + extra + 1) nc *= 2;
    s->buf = xrealloc(s->buf, nc);
    s->cap = nc;
    s->buf[s->len] = 0;
}
void sb_add(sbuf *s, const void *d, size_t n)
{
    sb_grow(s, n);
    if (n) memcpy(s->buf + s->len, d, n);
    s->len += n;
    s->buf[s->len] = 0;
}
void sb_adds(sbuf *s, const char *str) { sb_add(s, str, strlen(str)); }
void sb_addc(sbuf *s, char c) { sb_add(s, &c, 1); }
void sb_addf(sbuf *s, const char *fmt, ...)
{
    va_list ap, ap2;
    va_start(ap, fmt); va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    sb_grow(s, (size_t)n);
    vsnprintf(s->buf + s->len, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    s->len += (size_t)n;
}
void sb_free(sbuf *s) { free(s->buf); s->buf = NULL; s->len = s->cap = 0; }

/* ------------------------------------------------------------- strvec */
void strvec_push(strvec *v, const char *s)
{
    if (v->n == v->cap) { v->cap = v->cap ? v->cap * 2 : 8; v->v = xrealloc(v->v, v->cap * sizeof(char *)); }
    v->v[v->n++] = xstrdup(s);
}
void strvec_free(strvec *v)
{
    for (size_t i = 0; i < v->n; i++) free(v->v[i]);
    free(v->v);
    v->v = NULL; v->n = v->cap = 0;
}
static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
void strvec_sort(strvec *v) { if (v->n > 1) qsort(v->v, v->n, sizeof(char *), cmp_str); }

int starts_with(const char *s, const char *prefix) { return strncmp(s, prefix, strlen(prefix)) == 0; }

/* -------------------------------------------------------------- files */
int read_fd_all(int fd, void **data, size_t *len)
{
    size_t cap = 4096, n = 0;
    char *buf = xmalloc(cap + 1);
    for (;;) {
        if (n == cap) { cap *= 2; buf = xrealloc(buf, cap + 1); }
        ssize_t r = read(fd, buf + n, cap - n);
        if (r < 0) { if (errno == EINTR) continue; free(buf); return -1; }
        if (r == 0) break;
        n += (size_t)r;
    }
    buf[n] = 0;
    *data = buf; *len = n;
    return 0;
}

int read_file(const char *path, void **data, size_t *len)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int r = read_fd_all(fd, data, len);
    int saved = errno;
    close(fd);
    errno = saved;
    return r;
}

static int write_all(int fd, const void *data, size_t len)
{
    const char *p = data;
    while (len) {
        ssize_t w = write(fd, p, len);
        if (w < 0) { if (errno == EINTR) continue; return -1; }
        p += w; len -= (size_t)w;
    }
    return 0;
}

int write_file_atomic(const char *path, const void *data, size_t len, mode_t mode)
{
    char *tmp = xasprintf("%s.tmpXXXXXX", path);
    int fd = mkstemp(tmp);
    if (fd < 0) { free(tmp); return -1; }
    mode_t um = umask(0); umask(um);
    if (write_all(fd, data, len) < 0 || fchmod(fd, mode & ~um) < 0) {
        close(fd); unlink(tmp); free(tmp); return -1;
    }
    if (close(fd) < 0 || rename(tmp, path) < 0) { unlink(tmp); free(tmp); return -1; }
    free(tmp);
    return 0;
}

int write_file_plain(const char *path, const void *data, size_t len, mode_t mode)
{
    unlink(path);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, mode);
    if (fd < 0) return -1;
    if (write_all(fd, data, len) < 0) { close(fd); return -1; }
    return close(fd);
}

int mkdir_p(const char *path)
{
    char *p = xstrdup(path);
    for (char *s = p + 1; *s; s++) {
        if (*s == '/') {
            *s = 0;
            if (mkdir(p, 0777) < 0 && errno != EEXIST) { free(p); return -1; }
            *s = '/';
        }
    }
    if (mkdir(p, 0777) < 0 && errno != EEXIST) { free(p); return -1; }
    free(p);
    struct stat st;
    return (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) ? 0 : -1;
}

int mkdir_parents(const char *filepath)
{
    const char *s = strrchr(filepath, '/');
    if (!s || s == filepath) return 0;
    char *d = xstrndup(filepath, (size_t)(s - filepath));
    int r = mkdir_p(d);
    free(d);
    return r;
}

int path_exists(const char *p) { struct stat st; return lstat(p, &st) == 0; }

void prune_empty_dirs(const char *filepath)
{
    char *p = xstrdup(filepath);
    char *s;
    while ((s = strrchr(p, '/')) != NULL) {
        *s = 0;
        if (rmdir(p) < 0) break;
    }
    free(p);
}
