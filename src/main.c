#include "gitgud.h"

static const struct { const char *name; int (*fn)(int, char **); const char *help; } cmds[] = {
    { "init",        cmd_init,        "create an empty repository" },
    { "add",         cmd_add,         "stage files" },
    { "rm",          cmd_rm,          "remove files from the index and work tree" },
    { "commit",      cmd_commit,      "record staged changes" },
    { "status",      cmd_status,      "show work tree status" },
    { "diff",        cmd_diff,        "show changes" },
    { "log",         cmd_log,         "show commit history" },
    { "show",        cmd_show,        "show a commit, blob or tree" },
    { "branch",      cmd_branch,      "list, create, rename, delete branches" },
    { "tag",         cmd_tag,         "list, create, delete tags" },
    { "checkout",    cmd_checkout,    "switch branches or restore files" },
    { "reset",       cmd_reset,       "move HEAD / reset index and work tree" },
    { "merge",       cmd_merge,       "fast-forward or path-level three-way merge" },
    { "config",      cmd_config,      "get or set configuration" },
    { "hash-object", cmd_hash_object, "compute (and store) an object id" },
    { "cat-file",    cmd_cat_file,    "inspect objects" },
    { "ls-files",    cmd_ls_files,    "list files in the index" },
    { "ls-tree",     cmd_ls_tree,     "list a tree object" },
    { "write-tree",  cmd_write_tree,  "write the index as a tree object" },
    { "rev-parse",   cmd_rev_parse,   "resolve revisions" },
};

static void usage(FILE *f)
{
    fprintf(f, "gitgud %s - a small Git-compatible version control system\n\n"
               "usage: gitgud <command> [<args>]\n\ncommands:\n", GG_VERSION);
    for (size_t i = 0; i < sizeof cmds / sizeof *cmds; i++) fprintf(f, "  %-12s %s\n", cmds[i].name, cmds[i].help);
}

int main(int argc, char **argv)
{
    if (argc < 2 || !strcmp(argv[1], "help") || !strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) {
        usage(argc < 2 ? stderr : stdout);
        return argc < 2 ? 1 : 0;
    }
    if (!strcmp(argv[1], "--version") || !strcmp(argv[1], "version")) { printf("gitgud version %s\n", GG_VERSION); return 0; }
    for (size_t i = 0; i < sizeof cmds / sizeof *cmds; i++) {
        if (!strcmp(argv[1], cmds[i].name)) {
            int rc = cmds[i].fn(argc - 1, argv + 1);
            if (fflush(stdout) != 0) return 1;
            return rc;
        }
    }
    fprintf(stderr, "gitgud: '%s' is not a gitgud command. See 'gitgud help'.\n", argv[1]);
    return 1;
}
