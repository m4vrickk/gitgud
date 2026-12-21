/* Minimal git-config reader/writer ([section] / [section "sub"] / key = value). */
#include "gitgud.h"
#include <ctype.h>

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n-1])) s[--n] = 0;
    return s;
}

/* "[Section \"sub\"]" -> "section.sub"; NULL when the line is not a header */
static char *parse_header(const char *line)
{
    while (isspace((unsigned char)*line)) line++;
    if (*line != '[') return NULL;
    line++;
    const char *e = line;
    while (*e && *e != ']' && !isspace((unsigned char)*e)) e++;
    char *sec = xstrndup(line, (size_t)(e - line));
    for (char *p = sec; *p; p++) *p = (char)tolower((unsigned char)*p);
    while (isspace((unsigned char)*e)) e++;
    if (*e == '"') {
        e++;
        const char *q = strchr(e, '"');
        if (q) {
            char *r = xasprintf("%s.%.*s", sec, (int)(q - e), e);
            free(sec);
            return r;
        }
    }
    return sec;
}

static void split_key(const char *key, char **want_sec, char **name)
{
    const char *first = strchr(key, '.'), *last = strrchr(key, '.');
    if (!first) die("key does not contain a section: %s", key);
    char *sec = xstrndup(key, (size_t)(last - key));
    size_t fl = (size_t)(first - key);
    for (size_t i = 0; i < fl; i++) sec[i] = (char)tolower((unsigned char)sec[i]);
    *want_sec = sec;
    *name = xstrdup(last + 1);
    for (char *p = *name; *p; p++) *p = (char)tolower((unsigned char)*p);
}

static char *file_get(const char *path, const char *want_sec, const char *name)
{
    char *d; size_t l;
    if (read_file(path, (void **)&d, &l) < 0) return NULL;
    char *result = NULL, *cursec = NULL;
    char *save = NULL;
    for (char *line = strtok_r(d, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *h = parse_header(line);
        if (h) { free(cursec); cursec = h; continue; }
        if (!cursec || strcmp(cursec, want_sec) != 0) continue;
        char *t = trim(line);
        if (*t == '#' || *t == ';' || !*t) continue;
        char *eq = strchr(t, '=');
        char *k = eq ? xstrndup(t, (size_t)(eq - t)) : xstrdup(t);
        char *kt = trim(k);
        for (char *p = kt; *p; p++) *p = (char)tolower((unsigned char)*p);
        if (strcmp(kt, name) == 0) {
            free(result);
            if (eq) {
                char *v = trim(eq + 1);
                size_t n = strlen(v);
                if (n >= 2 && v[0] == '"' && v[n-1] == '"') { v[n-1] = 0; v++; }
                result = xstrdup(v);
            } else result = xstrdup("true");
        }
        free(k);
    }
    free(cursec); free(d);
    return result;
}

char *config_get(const char *key)
{
    char *sec, *name;
    split_key(key, &sec, &name);
    char *r = NULL;
    if (git_dir) { char *p = git_path("config"); r = file_get(p, sec, name); free(p); }
    if (!r) {
        const char *home = getenv("HOME");
        if (home) { char *p = xasprintf("%s/.gitconfig", home); r = file_get(p, sec, name); free(p); }
    }
    free(sec); free(name);
    return r;
}

void config_set(const char *key, const char *value)
{
    char *sec, *name;
    split_key(key, &sec, &name);
    char *path = git_path("config");
    char *d = NULL; size_t l = 0;
    if (read_file(path, (void **)&d, &l) < 0) d = xstrdup("");

    const char *dot = strchr(sec, '.');
    char *header = dot ? xasprintf("[%.*s \"%s\"]", (int)(dot - sec), sec, dot + 1) : xasprintf("[%s]", sec);
    char *newline = xasprintf("\t%s = %s", name, value);

    sbuf out = SBUF_INIT;
    int in_sec = 0, done = 0, seen_sec = 0;
    char *save = NULL;
    /* we need empty lines preserved only loosely; split on \n */
    for (char *line = strtok_r(d, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *h = parse_header(line);
        if (h) {
            if (in_sec && !done) { sb_addf(&out, "%s\n", newline); done = 1; }
            in_sec = strcmp(h, sec) == 0;
            if (in_sec) seen_sec = 1;
            free(h);
            sb_addf(&out, "%s\n", line);
            continue;
        }
        if (in_sec && !done) {
            char *copy = xstrdup(line);
            char *t = trim(copy);
            char *eq = strchr(t, '=');
            char *k = eq ? xstrndup(t, (size_t)(eq - t)) : xstrdup(t);
            char *kt = trim(k);
            for (char *p = kt; *p; p++) *p = (char)tolower((unsigned char)*p);
            int match = strcmp(kt, name) == 0;
            free(k); free(copy);
            if (match) { sb_addf(&out, "%s\n", newline); done = 1; continue; }
        }
        sb_addf(&out, "%s\n", line);
    }
    if (in_sec && !done) { sb_addf(&out, "%s\n", newline); done = 1; }
    if (!seen_sec) sb_addf(&out, "%s\n%s\n", header, newline);
    if (write_file_atomic(path, out.buf, out.len, 0644) < 0) die("cannot write config: %s", strerror(errno));
    sb_free(&out); free(d); free(path); free(header); free(newline); free(sec); free(name);
}
