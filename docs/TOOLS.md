# Vixen Tools

Six small tools, each a single pure-Vixen file. No dependencies beyond the
language and the shell. Run them with `vixen <tool>.vix ...`.

All six are *hopping* tools: started on the default (ROM) interpreter, they
re-exec themselves on the built-in fast interpreter (`vixen --native`) so
large inputs stay fast. You never need to pass `--native` yourself.

- [preflight](#preflight) — check a script's external command requirements
- [vixdoc](#vixdoc) — Markdown API docs from `fn` + comments
- [vixfmt](#vixfmt) — whitespace-only formatter
- [vixrun](#vixrun) — a tiny task runner
- [logfox](#logfox) — tail + filter + colorize a log file
- [vixenv](#vixenv) — .env loader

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
