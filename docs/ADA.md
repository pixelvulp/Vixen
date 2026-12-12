# Ada — The Archivist of Better Yesterdays

Ada is a new programming language that compiles to standalone Linux x86-64
binaries. Its compiler — `ada.vix` — is written in pure Vixen and emits
machine code through `elf.vix`, the same emitter `compile.vix` uses. No
assembler, no linker, no other language anywhere in the pipeline:

    vixen ada.vix program.ada program
    ./program

## The Archivist's charter

The theme is the semantics, not decoration:

1. **Yesterday is not rewritten.** Bindings are immutable by default.
   `let x = 1` fixes `x` forever; reassigning it is a compile error, not a
   warning. To keep a living record, say so up front: `mut x = 1`, and amend
   it explicitly with `set x = 2` — every amendment names itself.

2. **The contents of yesterday's boxes may be amended.** `x[i] = 9` and
   `x.f = 9` mutate what a name points *at*, never the binding itself. The
   ledger tracks bindings; objects are alive.

3. **The Archivist keeps records.** Compile with `--manifest` and you get a
   sidecar recording the source, its hash, and the output size — enough to
   tell builds apart. Deterministic archives and archive formats (tar,
   checksums, manifests as data) are first on the roadmap.

4. **The Archivist speaks.** Errors are sentences that tell you what to do:

   ```
   ada: line 3: the Archivist does not rewrite yesterday: 'x' is a fixed
   record. Declare it mutable with 'mut x = ...' and amend it with
   'set x = ...'
   ```

## Syntax, v0 core

```
# comment (also // to end of line)

fn fib(n) {
    if n < 2 {
        return n
    }
    return fib(n - 1) + fib(n - 2)
}

fn main() {
    let yesterday = fib(15)      // immutable — the past, recorded
    mut running = 0              // mutable — a living record

    for entry, i in ["boot", "census", "seals"] {
        set running += i + 1     // amendments are explicit
        print("recorded: " + entry)
    }

    if running > 10 {
        print("many records")
    } elif running > 3 {
        print("some records")
    } else {
        print("few records")
    }

    let box = [1, 2]
    box[0] = 99                  // amend the contents, not the binding
}
```

Covered by the v0 core: ints, strings, bools, nil, list literals; arithmetic
and comparison; `and`/`or`/`not`; string `+` and indexing/slicing;
`len`/`str`/`int`/`byte`/`floor`; `if`/`elif`/`else`, `while` with
`break`/`continue`, `for x, i in list`; functions with parameters, `return`,
and full recursion; `print`/`eprint`, `exit(n)`; `read`, `write_file`,
`chmod`; the program's arguments as `args`. Programs start at `fn main()`.

Values use the same tagged ABI as compile.vix: nil = 0, an integer n is the
odd value 2n+1, strings/lists are even pointers into one arena.

## Vixen compatibility

Ada is built *by* Vixen and *alongside* it:

- the compiler is a Vixen program, run by the Vixen interpreter (use
  `--native` for speed on big sources);
- it shares `elf.vix` with `compile.vix` and `forge.vix`;
- compiled Ada binaries use the same tagged-value runtime as compiled Vixen,
  so the two languages can grow toward a common native ABI (shared runtime
  helpers, and eventually importing Vixen modules from Ada).

## The Archivist's roadmap

1. maps and dot access in Ada source (the runtime helpers already exist)
2. string interpolation
3. imports — Ada importing Ada, and Ada importing Vixen modules
4. archive formats as first-class values: tar, manifests, checksums
5. compiling ada.vix with itself — the fixed point

## Testing

`tests/ada.vix` runs as part of `tests/run.sh` (`== ada ==`): lexer and
parser units, the seal (hash/manifest), in-process compilation to an ELF
image, and end-to-end compile-and-run checks including the Archivist's
refusals. Examples live in `examples/ada/`.
