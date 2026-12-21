#include "gitgud.h"

char *repo_root, *git_dir, *cwd_prefix;

void repo_discover(void)
{
    char *cwd = getcwd(NULL, 0);
    if (!cwd) die("cannot determine current directory");
    char *dir = xstrdup(cwd);
    for (;;) {
        char *h = xasprintf("%s/.git/HEAD", dir);
        char *g = xasprintf("%s/.git", dir);
        struct stat st;
        int ok = stat(g, &st) == 0 && S_ISDIR(st.st_mode) && stat(h, &st) == 0;
        free(h);
        if (ok) { repo_root = dir; git_dir = g; break; }
        free(g);
        if (strcmp(dir, "/") == 0) die("not a gitgud repository (or any of the parent directories)");
        char *s = strrchr(dir, '/');
        if (s == dir) dir[1] = 0; else *s = 0;
    }
    size_t rl = strlen(repo_root);
    if (strlen(cwd) > rl) cwd_prefix = xasprintf("%s/", cwd + rl + 1);
    else cwd_prefix = xstrdup("");
    if (chdir(repo_root) < 0) die("cannot chdir to %s", repo_root);
    free(cwd);
}

char *git_path(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    size_t gl = strlen(git_dir);
    char *r = xmalloc(gl + 1 + (size_t)n + 1);
    memcpy(r, git_dir, gl);
    r[gl] = '/';
    va_start(ap, fmt);
    vsnprintf(r + gl + 1, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return r;
}

char *normalize_user_path(const char *arg)
{
    sbuf full = SBUF_INIT;
    if (arg[0] == '/') {
        size_t rl = strlen(repo_root);
        if (strncmp(arg, repo_root, rl) != 0 || (arg[rl] != '/' && arg[rl] != 0))
            die("'%s' is outside the repository", arg);
        sb_adds(&full, arg + rl);
    } else {
        sb_adds(&full, cwd_prefix);
        sb_adds(&full, arg);
    }
    char **parts = xcalloc(full.len + 2, sizeof(char *));
    size_t np = 0;
    char *copy = xstrdup(full.buf ? full.buf : "");
    for (char *tok = copy, *next; tok; tok = next) {
        next = strchr(tok, '/');
        if (next) *next++ = 0;
        if (!*tok || strcmp(tok, ".") == 0) continue;
        if (strcmp(tok, "..") == 0) {
            if (!np) die("'%s' is outside the repository", arg);
            np--;
            continue;
        }
        parts[np++] = tok;
    }
    sbuf out = SBUF_INIT;
    for (size_t i = 0; i < np; i++) {
        if (i) sb_addc(&out, '/');
        sb_adds(&out, parts[i]);
    }
    char *r = xstrdup(out.buf ? out.buf : "");
    sb_free(&out); sb_free(&full); free(parts); free(copy);
    return r;
}

int path_matches_spec(const char *path, const char *spec)
{
    size_t n = strlen(spec);
    if (n == 0) return 1;
    if (strncmp(path, spec, n) != 0) return 0;
    return path[n] == 0 || path[n] == '/';
}
