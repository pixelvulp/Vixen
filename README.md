# Vixen 🦊

```
  /\_/\
 ( o.o )
  >   <
```

**Vixen** is a small, friendly scripting language — named after the Latin word
for a female fox. It is designed to be **easy to learn** and **easy to use**,
with first-class support for **shell scripting**, so it can replace Bash for
your automation scripts.

```vix
#!/usr/bin/env vixen
# a complete backup script
let src = args[0]
let out = src.trim("/") + "-" + date("%Y%m%d") + ".tar.gz"

let r = run("tar -czf " + out + " " + src)
if r.code != 0 {
    eprint("backup failed: " + r.err)
    exit(r.code)
}
print("created " + out)
```

## Why Vixen

- **Easy to learn** — a handful of concepts: variables, functions, lists, maps,
  loops. If you know any language, you know Vixen in ten minutes.
- **Built for the shell** — `run("cmd")` captures output and exit codes,
  `exec("cmd")` streams them, and shell pipelines are one `|` away:
  `run("ps") | run("grep fox")`. A `#!/usr/bin/env vixen` shebang makes any
  script executable.
- **Helpful when you slip** — errors come with a fox and a hint:
  `~^._.^~  did you mean 'name'?`
- **Truly independent** — the whole interpreter is **one dependency-free C
  file** (`vixen.c`). No Python, no Node, no libraries, no package manager.
  A single `cc` command builds it anywhere.

## Quick start

Build it (any C compiler, nothing else needed). The build embeds `vixen.vix`
— the interpreter written in Vixen — into the binary as its boot ROM:

```sh
make
```

Run it:

```sh
./vixen examples/hello.vix          # run a script (on vixen.vix, the Vixen-written interpreter)
./vixen examples/hello.vix Foxy     # script arguments land in `args`
./vixen --native examples/hello.vix # same script on the built-in fast interpreter
./vixen -e 'print(1 + 2)'           # one-liners
./vixen                             # interactive shell: code in, commands too
make test                           # run the test suite on both interpreters
```

Install it on your `PATH` and every `.vix` script with a shebang becomes a
command:

```sh
chmod +x backup.vix
./backup.vix my-folder
```

## A two-minute tour

Variables and printing — no semicolons needed:

```vix
let name = "fox"
let n = 42
print("the " + name + " counts to " + str(n))
```

Lists and maps, with negative indexing and handy methods:

```vix
let kits = ["ate", "two"]
kits.push("kits")
kits[0]              # "ate"
kits[-1]             # "kits"

let fox = {name: "Vixen", legs: 4, tail: "fluffy"}
fox.legs             # 4
fox.cries = "yips!"
```

Loops over ranges, lists, strings and maps:

```vix
for i in 1..4 { print(i) }          # 1, 2, 3
for k, v in fox { print(k, v) }     # key, value pairs
for c in "fox" { print(c) }         # characters
```

Functions, including closures:

```vix
fn add(a, b) { return a + b }
fn multiplier(n) { return fn (x) { return x * n } }
let triple = multiplier(3)
triple(14)                           # 42
```

Shell superpowers:

```vix
let r = run("ls -la")        # {code: 0, out: "...", err: "...", ok: true}
if not r.ok { eprint(r.err) }

exec("make build")           # streams output, returns the exit code
run("ps") | run("grep fox")  # real pipelines — stdin is wired up for you
cd("/tmp")
env("HOME")                  # read the environment
setenv("EDITOR", "vixen")
```

And `./vixen` with no script is a shell itself: type Vixen code, or just
type a command — `ls -la`, `cd /tmp`, `export FOO=1`, `git status`. See
"The interactive shell" in `docs/REFERENCE.md`.

And when something goes wrong, Vixen doesn't just complain — it helps:

```text
vixen: backup.vix:5: undefined variable 'nmae' (declare it with: let nmae = ...)
~^._.^~  did you mean 'name'?
```

## Documentation

- [docs/REFERENCE.md](docs/REFERENCE.md) — the full language reference
- [docs/VULPIX.md](docs/VULPIX.md) — the optional package manager (`vulpix.vix`)
- [docs/TOOLS.md](docs/TOOLS.md) — the tool suite: `preflight`, `vixdoc`, `vixfmt`, `vixrun`, `logfox`, `vixenv`, `vixwatch`, `vixbench`, `vixdiff`, `vixinit`, `vixpublish`, `vixtest`, `vixtoml`, `vixtmpl`, `vixindex`
- [examples/](examples/) — runnable scripts, from FizzBuzz to a backup tool
- [tests/all.vix](tests/all.vix) — the executable test suite

## Vixen is written in Vixen

Since 0.3, the language itself lives in **`vixen.vix`** — a complete Vixen
interpreter (lexer, parser, evaluator) written in pure Vixen. Scripts run on
it **by default**: the compiled binary is the boot ROM that gets it running,
and the fox hints ("did you mean...") live in `vixen.vix` too.

```sh
vixen script.vix                 # default: the self-hosted interpreter
vixen vixen.vix script.vix       # explicit — and it can run itself, one layer deeper
vixen --native script.vix        # the built-in fast interpreter, when you want speed
```

The full test suite passes on the self-hosted interpreter and on two stacked
copies of it. Every piece of the language — syntax, semantics, modules, pipes,
interpolation — is defined in `vixen.vix`; and since 0.4 the standard library
is `stdlib.vix`, also in Vixen. `vixen.c` is only the microkernel that boots
them (and the fast path behind `--native`).

## Independence roadmap

Vixen's goal is to need no other language — not even C, forever. The path:

1. **Interpreter in Vixen** ✅ — `vixen.vix` defines the whole language; C is
   only the boot ROM that runs it.
2. **Executables from pure Vixen** ✅ — `forge.vix` writes ELF64 headers and
   x86-64 machine code byte by byte and produces a standalone Linux binary.
   No assembler, no linker, no compiler toolchain:

   ```sh
   vixen forge.vix hello "forged by vixen"
   ./hello
   ```

3. **Microkernel runtime** ✅ — `vixen.c` is now a microkernel: the VM plus
   `$`-primitives at the syscall boundary (files, processes, time, bytes).
   The whole standard library is **`stdlib.vix`** — the string functions, the
   sorting, the searching, all written in Vixen — and it runs as a prelude on
   the kernel, so scripts, the REPL and the interpreter all inherit it. The
   `$`-primitives are unreachable from scripts: the interpreter filters them
   out of every script's globals, and its lexer refuses `$` outright.
4. **Self-compilation** ✅ — the compiler exists: **`compile.vix`**, written in
   pure Vixen, turns Vixen source into a standalone Linux x86-64 executable —
   ELF headers and machine code bytes emitted directly, through the same
   emitter `forge.vix` uses. No assembler, no linker, no other language:

   ```sh
   vixen compile.vix program.vix program
   ./program
   ```

   It compiles the tagged-value core of the language: integers, strings,
   bools and nil, list literals with `push`/index/`in`, maps with dot
   access and `for k in map`, full arithmetic and comparisons,
   `and`/`or`/`not`, `if`/`else`, `while` and `for x, i in list` with
   `break`/`continue`, functions with recursion, `print`/`eprint`, `exit`,
   file I/O (`read`, `write_file`, `chmod`), `import` of other Vixen
   modules, and the program's own `args` — its own test suite runs the
   compiled results. And the fox closes the loop: **the compiler compiles
   itself**.

   ```sh
   vixen --native compile.vix compile.vix cc1   # build cc1, a compiler built by the compiler
   ./cc1 program.vix program                    # cc1 compiles programs — no vixen in sight
   ```

5. **Vixen builds Vixen** ✅ — the loop is closed: the compiler compiles the
   interpreter, and the compiled interpreter runs scripts and even the
   compiler itself. Every step past the first is pure Vixen on pure Vixen:

   ```sh
   vixen --native compile.vix compile.vix cc1   # the C kernel bootstraps cc1
   ./cc1 compile.vix cc2                        # cc1 rebuilds itself — byte-identical
   ./cc1 vixen.vix vixen-native                 # cc1 compiles the interpreter
   ./vixen-native script.vix                    # scripts run with no vixen.c in sight
   ./vixen-native compile.vix prog.vix prog     # it even runs the compiler
   ```

   Compiled binaries carry a fixed memory arena and no float support, and
   booleans print as `1` / `0` — see docs/REFERENCE.md for the exact
   differences from the interpreted kernel.

## Project layout

```
vixen.c            the microkernel: VM + $-primitives at the syscall boundary
vixen.vix          the Vixen interpreter, written in Vixen
stdlib.vix         the standard library, written in Vixen (runs on the kernel)
compile.vix        the Vixen compiler: source -> native x86-64, in pure Vixen
elf.vix            the shared emitter: byte builders + ELF64 layout
forge.vix          forges standalone ELF64 executables from pure Vixen
vulpix.vix         the optional package manager: fetch, pin, build (docs/VULPIX.md)
examples/          runnable example scripts
tests/             test suite (tests/compiled/ exercises the compiler)
docs/REFERENCE.md  language reference
```

## Status

Vixen is a v0.5 language: small, solid, and complete for scripting work.
It has string interpolation (`"hi {name}"`), pipes
(`run("ps") | run("grep fox")`), modules (`import "tools.vix" as tools`),
and it is self-hosted: the interpreter and the standard library are written
in Vixen itself — and there is a compiler, `compile.vix`, also in Vixen,
that turns the tagged-value core of the language (numbers, strings, lists,
maps, dot access, `import`, loops, functions, file I/O) into native machine
code. It compiles itself, and it compiles **the interpreter**: `./cc1
vixen.vix vixen-native` produces a working Vixen interpreter built by a
compiler built by the compiler — pure Vixen all the way down, with `vixen.c`
reduced to the boot ROM.

## License

MIT — see [LICENSE](LICENSE).
