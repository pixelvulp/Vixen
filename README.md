# Ada

*the archivist of better yesterdays*

Ada is a programming language with one conviction: **yesterday is not rewritten.**

She is a full stand-alone language — own syntax, own compiler, own repo — built
to replace C for the kind of programs you actually write: tools, scripts,
compilers, everything Vixen can do and more. Her compiler is written in Vixen
and compiles Ada source straight to **native x86-64 Linux ELF**. No C in the
loop, no runtime, no dependencies.

```
$ make
cc -O2 ... -o vixen vendor/vixen/vixen.c -lm     # bootstrap: one cc, once
./vixen vendor/vixen/compile.vix ada.vix ada     # Vixen compiles Ada
$ ./ada examples/hello.ada hello
ada: archived examples/hello.ada -> hello (9104 bytes)
$ ./hello
hello from ada — the Archivist remembers
```

## The charter

1. **Yesterday is not rewritten.** A `let` binding is a fixed record. Once the
   Archivist has filed it, it does not change — not by you, not by accident,
   not for convenience. Reassigning a binding is not a runtime warning; it is
   a *parse error*:

   ```
   ada: line 3: the Archivist does not rewrite yesterday: 'x' is a fixed record (declare it with: let x = ...)
   ```

2. **What the boxes hold may change.** Immutability is about *bindings*, not
   about freezing the world. Contents of boxes are amendable: `list[0] = 99`
   and `box.field = v` are legal on any binding. If a *binding itself* must be
   able to point somewhere new, you declare it mutable up front:

   ```ada
   let box = [1, 2, 3]      # the record is fixed
   box[0] = 99              # the contents may be amended
   mut total = 0            # a ledger, kept open on purpose
   set total += 7           # ...and amended only with `set`
   ```

3. **The Archivist keeps records.** Compile with `--manifest` and every
   artifact gets a sidecar: source path, a seal (hash) of the exact source
   that produced it, the output size, and the keeper's motto. Build
   reproducibly, know what you ran.

   ```
   $ ./ada ledger.ada ledger --manifest
   ada: archived ledger.ada -> ledger (9341 bytes)
   ada: manifest ledger.manifest — the Archivist remembers
   ```

4. **The Archivist speaks.** Errors are sentences, not codes: they tell you
   what was refused, why, and what to do instead. `elif` is a keyword. `#`
   and `//` are both comments.

## The language, briefly

```ada
# ledger.ada — the Archivist's ledger
let rates = [2, 3, 5]

fn rate(n) {
    if n < 10 {
        return rates[0]
    } elif n < 100 {
        return rates[1]
    } else {
        return rates[2]
    }
}

fn main() {
    mut total = 0
    for r in rates {
        set total += rate(r * 10)
    }
    print("ledger balances:", total)
}
```

The syntax is Vixen's shape with the Archivist's law:

| Vixen                        | Ada                              |
| ---------------------------- | -------------------------------- |
| `let x = 1` then `x = 2`     | `let x = 1` then `set x = 2` is a parse error; use `mut` + `set` |
| `else if`                    | `elif` (both accepted)           |
| `x[0] = v`, `x.f = v`        | same — contents stay amendable   |
| `#` comments                 | `#` and `//` both work           |
| errors from the interpreter  | errors from the Archivist (`ada: line N: ...`) |

Everything else — functions, lists, maps, strings, `for`/`in`, `while`,
`and`/`or`/`not`, `print`, file I/O — is there, compiled to the same
tagged-value ABI Vixen's compiler emits. Ada and Vixen are sibling compilers
over one runtime shape; a value is a value.

## Building

```sh
make            # builds ./ada — the native compiler
make test       # full suite: lexer, parser, seals, refusals, end-to-end
make examples   # compile and run every example
make clean
```

Bootstrap is one `cc` command. `vendor/vixen/` carries a pinned, verbatim
copy of the Vixen interpreter and compiler used for that single step — see
[vendor/vixen/PROVENANCE.md](vendor/vixen/PROVENANCE.md). Everything after
bootstrap is Ada compiling Ada's world. When `./ada ada.vix ada2` produces a
working compiler, `vendor/` retires and Ada stands fully on her own feet.

## Roadmap

- **Self-hosting** — `./ada ada.vix ada2` byte-identical: the moment Ada
  compiles herself, C is out of the story entirely.
- **Maps & dot access** — maps as first-class records with `box.field` reads.
- **String interpolation** — `"total: {total}"` at compile time.
- **Imports & archives** — `import` in Ada source; archives (snapshots of
  past states) as first-class values, per the charter.
- **Manifest v1** — dependency seals: a manifest that remembers not just the
  source but every record that went into the build.

## Testing

`make test` runs the suite on the vendored interpreter and drives every
end-to-end check through `./ada` — the same binary you will use. The suite
covers the lexer, the parser (including the three refusal cases), the seal
hash, manifest writing, and native compile-and-run of real programs.

## License

MIT — see [LICENSE](LICENSE). Vendored Vixen code keeps its own MIT license
in [vendor/vixen/LICENSE](vendor/vixen/LICENSE).
