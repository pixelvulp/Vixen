# Vulpix

Vixen the language needs no package manager — the interpreter, the standard
library and the compiler are one dependency-free whole that builds with a
single `cc`. **`vulpix.vix` is for everything beyond the core**: third-party
`.vix` libraries and standalone compiled tools you want to fetch, pin and
build. It is an optional, separate tool; nothing in the kernel or `make`
depends on it, and it adds no dependency to the language itself.

It is a module fetcher, a lockfile and a build cache — nothing more.

## Quick start

```sh
vixen vulpix.vix init                      # writes vulpix.json
vixen vulpix.vix add pixelvulp/fox-args    # clones into vulpix_modules/, pins the commit
vixen vulpix.vix list
vixen vulpix.vix build main.vix            # compiles with compile.vix, cached by content
./main
```

A package is a **git repository** (or a local folder — handy while developing
one). `vulpix` fetches it with the `git` already on your machine, because Vixen
itself has no network and `vulpix` does not add one. `owner/repo` is shorthand
for `https://github.com/owner/repo`; a full URL or a local path works too,
and `owner/repo@v1.2` checks out a tag or branch:

```sh
vixen vulpix.vix add github.com/someone/fox-strings.git as strings
vixen vulpix.vix add ../fox-args           # a sibling checkout
```

## Files

Everything lives in your project folder:

| file           | what it is                                              |
|----------------|---------------------------------------------------------|
| `vulpix.json`     | the manifest: your project's name and direct dependencies |
| `vulpix.lock`     | the lockfile: every package pinned to an exact commit   |
| `vulpix_modules/` | the fetched packages, one folder each                   |
| `vulpix_cache/`   | compiled binaries, keyed by a hash of their sources     |

`vulpix init` adds `vulpix_modules/` and `vulpix_cache/` to `.gitignore`. Commit
`vulpix.json` always, and `vulpix.lock` when you want reproducible builds — with
the lock, `vulpix install` fetches the exact commits the project was last
tested with.

## Commands

```
init [name]       start a project (writes vulpix.json)
add <src> [as n]  fetch a git package into vulpix_modules/ (owner/repo[@ref], url, or folder)
install           fetch everything vulpix.json and its packages ask for
lock              pin every package to its current commit (vulpix.lock)
update [name]     move pins forward to the latest commit matching each ref
list              show packages, pins, and what is installed
remove <name>     drop a package and its folder
build <s> [-o o]  compile a script with compile.vix, cached by content
cache             clear the build cache (vulpix_cache/)
```

Dependencies are transitive: a package may carry its own `vulpix.json`, and its
own dependencies are fetched and pinned too. Pinning is per-ref — a tag
never moves, a branch does; `update` follows the ref, `install` follows the
lock.

While a package downloads, a small vulpix trots across the progress bar:

```text
   /\_/\
  ( -.-)~\
   /  /
  [=====             ] fetching fox-args
```

The fetch runs in the background and vulpix redraws the fox until git is
done, then clears the block and prints the result. It animates only on a
terminal — piped output (logs, CI) gets the plain messages — and you can
force it off with `VULPIX_NOANIM=1`.

## Importing a package

Inside `vulpix_modules/<name>/` sits an ordinary Vixen module — import it by
path. In package code, write imports **relative to the project root**:

```vix
import "vulpix_modules/fox-args/args.vix" as args
```

That form resolves the same way on the interpreter and inside `compile.vix`
(which reads import paths from the working directory), so run `vulpix` commands
from the project root. Imports inside a package that name only a sibling
file (`import "util.vix"`) work on the interpreter but not in compiled
builds — prefer root-relative paths everywhere.

If a package declares `main` in its own `vulpix.json`, `vulpix add` prints the
exact import line for it.

## Building and the cache

`vulpix build` walks the import graph of your script — your code plus every
`vulpix_modules/` module it reaches, transitively — then compiles it with
`compile.vix` (or a `cc1` binary if you have one: `vulpix` prefers the
bootstrapped compiler). A compiled program is one static binary, so the
cache is per-program: the key is a hash of the graph's file list and each
file's content, kept in `vulpix_cache/`. Change any file in the graph and the
next build recompiles; change nothing and the next build is a copy.

Compiled programs support the tagged-value core of the language — see
[REFERENCE.md](REFERENCE.md) for the exact subset (fixed arena, no floats,
`fn`/`let`-constant modules). Scripts that need the full interpreted
language keep running with `vixen main.vix`; `vulpix build` is for producing
standalone binaries.

## What vulpix is not

- Not part of the core: `make` never calls it, `vixen.c` never sees it.
- Not a registry or a server: sources are git URLs you name yourself.
- Not a C build system: bootstrapping `vixen.c` stays a single `cc`.
- Not a runtime: it fetches, pins and builds; running the result is up to you.
