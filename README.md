# gitgud

A small, Git-compatible version control system written from scratch in C.
It uses Git's real on-disk formats (loose objects, index v2, refs), so repositories
created by `gitgud` pass `git fsck --strict`, and repositories created by `git` can be
read and modified by `gitgud`.

```
make          # builds ./gitgud (needs a C compiler and zlib)
make test     # runs tests/run.sh; uses real git, if installed, as an oracle
make install  # PREFIX=/usr/local by default
```

## Commands

| porcelain | plumbing |
|---|---|
| `init [-b branch]`, `add [-A] [-f]`, `rm [--cached] [-r] [-f]` | `hash-object [-w] [-t] [--stdin]` |
| `commit [-m] [-a] [--amend] [--allow-empty]` | `cat-file (-t\|-s\|-p\|-e\|<type>)` |
| `status [-s]`, `diff [--cached] [<rev> [<rev>]] [-- paths]` | `ls-files [-s]`, `ls-tree [-r]` |
| `log [--oneline] [-p] [-n N]`, `show` | `write-tree`, `rev-parse` |
| `branch [-d\|-D\|-m\|-v]`, `tag [-a -m] [-d]` | `config <key> [<value>]` |
| `checkout [-b] <branch\|rev>`, `checkout [<rev>] -- <paths>` | |
| `reset [--soft\|--mixed\|--hard] [<rev>]`, `reset -- <paths>` | |
| `merge [--no-ff] [-m] <rev>` | |

Revision syntax: `HEAD`, branch/tag names, full or abbreviated hashes, `rev~N`, `rev^N`,
`rev^{tree}`, `rev^{commit}`, `rev:path`, `:path` (index).

## Design

| file | role |
|---|---|
| `sha1.c` | self-contained SHA-1 |
| `object.c` | loose object store (zlib), abbreviated-hash lookup across loose objects and packs |
| `pack.c` | read-only packfiles: idx v2 lookup, OFS_DELTA / REF_DELTA chains, small delta-base cache |
| `index.c` | staging area in Git index v2 format; stat cache with racy-timestamp guard |
| `tree.c` | tree parsing, writing trees from the index, flattening trees |
| `commit.c` | commits, identities, newest-first history walk, merge-base |
| `refs.c` | HEAD, branches, tags, packed-refs (read), revision parser |
| `diff.c` | Myers O(ND) unified diff with Git-style headers and hunks |
| `worktree.c` | safe two-way tree switch (refuses to clobber local changes), hard reset |
| `ignore.c`, `config.c` | `.gitignore` matching, config file reader/writer |
| `cmd_*.c`, `main.c` | commands and dispatcher |

## Limitations (deliberate, for now)

- Packfiles are **read-only**: repos that were packed (`git gc`) or cloned with git can be
  read and committed to, but gitgud writes loose objects only and cannot pack, `gc`, or
  read multi-pack-index / alternates. There is no clone, fetch or push yet.
- `merge` is path-level: if both sides change the same path it reports a conflict and
  changes nothing; there is no line-level merge and no conflict markers.
- `.gitignore`: root file and `.git/info/exclude` only (no nested ignore files).
- `diff <rev>` against the work tree is not supported (use `--cached <rev>` or `<rev> <rev>`).
- No rename detection, stash, rebase, reflog or submodules.

## License

AGPL-3.0, see `LICENSE`.

Hell yeah son get good, skill issue.
