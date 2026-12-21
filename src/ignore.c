/* .gitignore support: root .gitignore and .git/info/exclude.
 * Supports *, ?, [...], **, leading '/', trailing '/', and '!' negation.
 * Nested .gitignore files are not read. */
#include "gitgud.h"
#include <ctype.h>

typedef struct { char *pat; int neg, dironly, anchored; } rule;
static rule *rules;
static size_t nrules, cap_rules;
static int loaded;

static int bracket(const char **pp, char c, int *ok)
{
    const char *p = *pp + 1;
    int neg = 0, matched = 0, first = 1;
    if (*p == '!' || *p == '^') { neg = 1; p++; }
    for (; *p && (*p != ']' || first); p++, first = 0) {
        if (p[1] == '-' && p[2] && p[2] != ']') { if (c >= p[0] && c <= p[2]) matched = 1; p += 2; }
        else if (*p == c) matched = 1;
    }
    if (*p != ']') return 0;          /* unterminated: treat '[' literally */
    *pp = p;
    *ok = neg ? !matched : matched;
    return 1;
}

static int gmatch(const char *start, const char *p, const char *s)
{
    while (*p) {
        if (p[0] == '*' && p[1] == '*') {
            int slash = p[2] == '/';
            p += slash ? 3 : 2;
            for (;; s++) {
                if ((!slash || s == start || s[-1] == '/') && gmatch(start, p, s)) return 1;
                if (!*s) return 0;
            }
        } else if (*p == '*') {
            p++;
            for (;; s++) {
                if (gmatch(start, p, s)) return 1;
                if (!*s || *s == '/') return 0;
            }
        } else if (*p == '?') {
            if (!*s || *s == '/') return 0;
            p++; s++;
        } else if (*p == '[') {
            int ok = 0;
            const char *q = p;
            if (bracket(&q, *s, &ok)) {
                if (!*s || *s == '/' || !ok) return 0;
                p = q + 1; s++;
            } else { if (*s != '[') return 0; p++; s++; }
        } else if (*p == '\\' && p[1]) {
            p++;
            if (*p != *s) return 0;
            p++; s++;
        } else {
            if (*p != *s) return 0;
            p++; s++;
        }
    }
    return *s == 0;
}

static void add_rule(char *line)
{
    size_t n = strlen(line);
    while (n && (line[n-1] == '\r' || line[n-1] == ' ' || line[n-1] == '\t')) line[--n] = 0;
    if (!n || line[0] == '#') return;
    rule r = { 0 };
    char *p = line;
    if (*p == '!') { r.neg = 1; p++; }
    n = strlen(p);
    if (n && p[n-1] == '/') { r.dironly = 1; p[--n] = 0; }
    if (!n) return;
    if (*p == '/') { r.anchored = 1; p++; }
    else if (strchr(p, '/')) r.anchored = 1;
    r.pat = xstrdup(p);
    if (nrules == cap_rules) { cap_rules = cap_rules ? cap_rules * 2 : 16; rules = xrealloc(rules, cap_rules * sizeof(rule)); }
    rules[nrules++] = r;
}

static void load_file(const char *path)
{
    char *d; size_t l;
    if (read_file(path, (void **)&d, &l) < 0) return;
    char *save = NULL;
    for (char *line = strtok_r(d, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) add_rule(line);
    free(d);
}

static void load_rules(void)
{
    if (loaded) return;
    loaded = 1;
    char *p = git_path("info/exclude");
    load_file(p);
    free(p);
    load_file(".gitignore");
}

static int match_path(const char *path, int is_dir)   /* -1 no rule, 0 negated, 1 ignored */
{
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    int result = -1;
    for (size_t i = 0; i < nrules; i++) {
        const rule *r = &rules[i];
        if (r->dironly && !is_dir) continue;
        int m = r->anchored ? gmatch(path, r->pat, path) : gmatch(base, r->pat, base);
        if (m) result = r->neg ? 0 : 1;
    }
    return result;
}

int ignore_check(const char *path, int is_dir)
{
    load_rules();
    if (!nrules) return 0;
    for (const char *s = strchr(path, '/'); s; s = strchr(s + 1, '/')) {
        char *pre = xstrndup(path, (size_t)(s - path));
        int m = match_path(pre, 1);
        free(pre);
        if (m == 1) return 1;
    }
    return match_path(path, is_dir) == 1;
}
