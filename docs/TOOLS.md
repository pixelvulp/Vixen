# Vixen Tools

Fifteen tools, each a single pure-Vixen file. No dependencies beyond the
language and the shell. Run them with `vixen <tool>.vix ...`.

All of them are *hopping* tools: started on the default (ROM) interpreter,
they re-exec themselves on the built-in fast interpreter (`vixen --native`)
so large inputs stay fast. You never need to pass `--native` yourself.

Small:

- [preflight](#preflight) — check a script's external command requirements
- [vixdoc](#vixdoc) — Markdown API docs from `fn` + comments
- [vixfmt](#vixfmt) — whitespace-only formatter
- [vixrun](#vixrun) — a tiny task runner
- [logfox](#logfox) — tail + filter + colorize a log file
- [vixenv](#vixenv) — .env loader

Medium:

- [vixwatch](#vixwatch) — re-run a command when a script or its imports change
- [vixbench](#vixbench) — time a command N times, with a histogram
- [vixdiff](#vixdiff) — structural JSON diff, by path
- [vixinit](#vixinit) — scaffold a new project
- [vixpublish](#vixpublish) — verify the import closure and pack a tarball

Large:

- [vixtest](#vixtest) — reusable test runner: module + CLI
- [vixtoml](#vixtoml) — JSON → TOML converter
- [vixtmpl](#vixtmpl) — tiny `{key}` template engine
- [vixindex](#vixindex) — package index generator (the registry without a registry)

## preflight

Statically answers "what does this script need installed?" It walks the
import closure of a script, scans every string literal passed to `run(` or
`exec(`, takes the first word of each shell segment (`a && b`, `x | y`,
`FOO=1 bar`, `sudo make` are all handled), and checks the names with
`command -v`.

```
$ vixen preflight.vix examples/backup.vix
preflight: examples/backup.vix needs: tar — all 1 present

$ vixen preflight.vix myscript.vix
preflight: myscript.vix needs: git, lscpu — 1 missing (lscpu)
```

Exit 0 when everything is present, 1 when something is missing. Comments and
non-command strings are ignored; shell builtins (`cd`, `echo`, `sh`, ...) are
never reported.

## vixdoc

Turns leading `#` comments above `fn name(args) {` into a Markdown API
reference. Blank lines reset the pending doc; a function with no comment gets
`_undocumented_`.

```
$ vixen vixdoc.vix vulpix.vix          # one file
$ vixen vixdoc.vix vulpix_modules/     # a whole tree, recursively
```

Prints to stdout, so `vixen vixdoc.vix vulpix.vix > API.md` is the intended use.

## vixfmt

Normalizes whitespace and never touches tokens: strips leading and trailing
whitespace, converts CRLF to LF, indents by brace depth (4 spaces per level,
closing braces dedented), puts one space before `{`, and ensures a final
newline. String contents — including multi-line strings — are left alone.

```
$ vixen vixfmt.vix main.vix              # format in place
$ vixen vixfmt.vix src/ tests/           # every .vix in a tree
$ vixen vixfmt.vix --check main.vix      # exit 1 if it would change
vixfmt: would reformat main.vix
```

## vixrun

A Makefile-shaped task runner: a `vix.tasks` file in the working directory
maps names to shell commands.

```
# vix.tasks
build = "vixen compile.vix main.vix app"
test  = "vixen tests/all.vix"

$ vixen vixrun.vix            # list tasks
$ vixen vixrun.vix build      # run one
$ vixen vixrun.vix build test # several, stop on the first failure
$ vixen vixrun.vix -          # the task named `default`
```

Output passes through; a failing task exits 1.

## logfox

Tail, filter, and colorize a log file. Lines containing ERROR/FATAL/FAIL,
WARN, INFO, or DEBUG are painted red, yellow, green, or cyan; `--grep`
substring-filters; `--stamp` prefixes each line with the current time;
`--follow` polls for appended data and resumes exactly where it stopped
(truncation-aware). Color is automatic when stdout is a terminal with a sane
`TERM`; force it with `--color` / `--no-color`.

```
$ vixen logfox.vix app.log --follow --grep ERROR
$ journalctl -xe | vixen logfox.vix /dev/stdin --stamp   # any stream via a file
```

## vixenv

Reads `KEY=VALUE` lines (optional `export ` prefix, matching quotes stripped,
unquoted ` #` comments trimmed, invalid keys reported and skipped) and either
runs a command with them, lists them, or emits shell `export` lines for
`eval`.

```
$ vixen vixenv.vix run .env -- ./deploy.sh --dry-run
$ vixen vixenv.vix list
$ eval "$(vixen vixenv.vix export)" && ./build.sh
```

`run` execs the command with the variables set, so its exit code is yours.

## vixwatch

A dev loop without inotify: watches a script and its transitive imports
(resolved the way the language resolves them), polls their mtimes twice a
second with one `stat` call, and re-runs your command on any change —
including the first run, immediately.

```
$ vixen vixwatch.vix main.vix                        # runs `vixen main.vix`
$ vixen vixwatch.vix main.vix -- ./vixen main.vix    # your own command
```

Editing a dependency re-runs too. Ctrl-c stops.

## vixbench

Times a command N times (default 10) with `time()` around a fresh `run()`,
so shell startup is included, and reports min / median / mean / max plus a
20-bucket ASCII histogram. Any failed run is fatal (exit 1).

```
$ vixen vixbench.vix -n 20 -- vixen main.vix
$ vixen vixbench.vix -n 50 -- vixen --native vulpix.vix list
```

Handy for interpreter-vs-`--native` comparisons.

## vixdiff

Structural diff of two JSON files: leaves are compared by path, so added
(`+`), removed (`-`) and changed (`~`) values print as a changelog instead
of line noise. Arrays compare by index. `--quiet` prints nothing and only
sets the exit code.

```
$ vixen vixdiff.vix vulpix.lock vulpix.lock.new
~ revs."fox-utils": "a1b2c3" -> "d4e5f6"
+ deps."new-fox" = "9i8k7l"
```

Exit 0 when identical, 1 when different — scriptable.

## vixinit

Scaffolds a new project: `main.vix` (a runnable hello), `tests/all.vix`
(assert-based, passes out of the box), `vulpix.json`, `vix.tasks` for
vixrun, `.gitignore`, and a README. Refuses to touch an existing directory.

```
$ vixen vixinit.vix myfox
vixinit: created myfox/
  myfox/main.vix
  ...
next: cd myfox && vixen main.vix
```

## vixpublish

"What would I ship?" Verifies the entry point's whole import graph resolves
(unresolvable imports and cycles are fatal), lists the closure with sizes,
and packs exactly those files into a tarball. Nothing is executed, nothing
is uploaded — a tar you can git and curl, matching Vixen's trust model.

```
$ vixen vixpublish.vix main.vix -o myfox.tar.gz
vixpublish: 3 file(s) in the import closure of main.vix
  ...
vixpublish: wrote myfox.tar.gz (5120 bytes source, 1801 bytes packed)
```

The default output name comes from `vulpix.json`'s `name`, or the entry's
file stem.

## vixtest

A test runner in two shapes.

As a **module** — per-assert counting inside one process:

```
import "vixtest.vix" as test

test.check("addition", 1 + 1 == 2)
test.check("greeting", greet() == "hello")
test.report()          # prints "vixtest: 2 passed, 0 failed", exits 1 on failure
```

As a **CLI** — runs every `.vix` file in a directory (or one file) as its own
interpreter process; a file passes when it exits 0:

```
$ vixen vixtest.vix tests/
$ vixen vixtest.vix tests/ --filter vulpix   # only files matching "vulpix"
PASS tests/vulpix.vix
vixtest: 1 file(s) passed, 0 failed
```

One FAIL line per failing file (with its output), a total, and exit 1 when
anything failed — wire it into CI as-is.

## vixtoml

JSON → TOML, on stdout. Objects become `[dotted.tables]`, arrays of scalars
stay inline, arrays of objects become `[[array.of.tables]]` blocks, and JSON
null — which TOML has no room for — is dropped with a note on stderr.

```
$ vixen vixtoml.vix vulpix.json > vulpix.toml
```

Round-trips through any TOML reader for the subset it emits.

## vixtmpl

`{key}` placeholders filled from a map, with dotted paths (`{user.name}`),
list values comma-joined, `{{escaped}}` literals, and unknown keys left
untouched.

```
$ vixen vixtmpl.vix config.tmpl vars.json > config.txt
```

As a module: `vixtmpl.render(t, vars)`. One quirk to know: Vixen string
literals already interpolate `{x}` themselves, so pass templates read from
files (the CLI's job) or built at runtime — not as literal source text.

## vixindex

Walks a directory of packages (each a folder with a `vulpix.json`), reads
every manifest, and writes one `index.json` — name, version, entry, deps,
and the ready-to-paste `import` line for each package, sorted by name.
Folders without a valid manifest are skipped with a note.

```
$ vixen vixindex.vix ~/vixpkgs -o index.json
vixindex: wrote index.json (12 package(s))
```

Git the file, curl it, ship it with `vixpublish` tarballs — the registry is
just a file, matching Vixen's trust model.
