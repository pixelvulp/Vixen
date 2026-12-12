# Provenance

Everything in `vendor/vixen/` is vendored verbatim from
[pixelvulp/Vixen](https://github.com/pixelvulp/Vixen) at commit
`a543391017136aa2ed0a94c0d5f3ea22a1bb59c8` (main).

It exists for exactly one reason: **bootstrap**. Ada's compiler (`ada.vix`)
is written in Vixen, so building her native compiler (`./ada`) needs a Vixen
interpreter once. `vendor/vixen/` carries the minimal toolchain for that
single step:

- `vixen.c`, `vixen.vix`, `stdlib.vix`, `tools/mkrom.sh` — the interpreter
  (one `cc` command, zero dependencies)
- `compile.vix`, `elf.vix` — the Vixen-to-x86-64 compiler that turns
  `ada.vix` into the standalone `./ada` binary
- `LICENSE` — Vixen's MIT license, kept with her code

A copy of `elf.vix` also sits at the repository root because `ada.vix`
imports it directly — Ada emits her own ELF, and always has.

Once Ada compiles `ada.vix` herself (`./ada ada.vix ada2` producing a
byte-identical compiler — the self-hosting milestone on the roadmap),
`vendor/` retires and Ada stands alone.
