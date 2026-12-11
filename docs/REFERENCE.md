# The Vixen Language Reference

Vixen is a small scripting language for people and foxes. This is the complete
reference. Everything here is implemented by `vixen.c` with no dependencies.

## Running Vixen

```sh
cc -O2 -o vixen vixen.c -lm     # build
vixen script.vix [args...]      # run a script
vixen -e 'print("hi")'          # run a line of code
vixen                           # interactive shell: code in, commands too
vixen --version | --help
```

Inside a script:

- `args` — a list of the arguments passed after the script (`args[0]` is the first one)
- `program` — the path of the running script

A script with a shebang can be made executable:

```vix
#!/usr/bin/env vixen
print("run me directly")
```

## The interactive shell

Run `vixen` with no script and every line is Vixen code — unless it plainly
wants to be a command:

```vix
vix> 1 + 2
= 3
vix> let r = run("ls")          # full language when you want it
vix> ls -la /tmp                # a command: runs it, streams its output
vix> cd /tmp                    # changes this shell's folder (also `cd ~`)
vix> export NAME=value          # sets it for this shell and its children
vix> NAME=value                 # the same, bash style
vix> exit                       # or Ctrl-D; Ctrl-C cancels the line
```

The line stays Vixen when its first word is code: a keyword, a variable, or
a call with parentheses — so `print x` is Vixen (and gets the fox hints),
while `ls -la` is a command. A bare function word runs the command with that
name (`pwd`, `ls`, `date`), except the core Vixen words (`print`, `len`,
`globals`, ...), which stay Vixen so typos get hints. Lines with an `=`
outside a command position are read as Vixen too, and `NAME=value` in the
bash style sets an environment variable instead.

## Running on Vixen itself

Vixen is self-hosted: `vixen.vix` is a complete interpreter for the language,
written in the language, and `stdlib.vix` is the standard library, also
written in Vixen. **Scripts run on it by default** — the compiled binary boots
it (from next to the executable, the working directory, or the copy embedded
at build time), and it behaves like the binary does: same syntax, same stdlib,
same semantics, same fox hints.

The compiled binary is a microkernel: a VM plus `$`-primitives at the syscall
boundary (`$read`, `$run`, `$time`, ...). `stdlib.vix` builds the public
library on top of them, and scripts never see the `$`-names — the interpreter
filters them out of every script's globals, and its lexer refuses `$`
outright. They are the kernel's, not yours.

```sh
vixen script.vix [args...]         # default: runs on vixen.vix
vixen vixen.vix script.vix         # explicit, and one layer deeper
vixen --native script.vix          # the built-in fast interpreter
vixen --lex script.vix             # dev: dump tokens
vixen --ast script.vix             # dev: dump the parse tree
```

## Compiling Vixen

`compile.vix` — the compiler, written in pure Vixen — turns the tagged-value
core of the language into a standalone Linux x86-64 executable, bytes and
all, through the same emitter `forge.vix` uses:

```sh
vixen compile.vix program.vix program
./program
```

Compiled programs start at `fn main()` and support: integers (64-bit
signed), strings and `nil` and `true`/`false`, list literals with `push`,
indexing (nested too) and `in`, full arithmetic (`+ - * / %`, truncating
division; `+` also concatenates strings and lists), string indexing and
3-argument `slice`, `len` / `str` / `int` / `byte` / `floor`, comparisons
(`== != < <= > >=`), `and` / `or` / `not` (short-circuit), `if` / `else
if` / `else`, `while` and `for x, i in list` with `break` / `continue`,
compound assignment (`+= -= *= /= %=`), functions with up to six parameters
and full recursion, `print(...)` / `eprint(...)`, `exit(n)`, file I/O
(`read`, `write_file`, `chmod`), the program's own arguments as the `args`
list, and `#` / `//` comments. Maps are first-class in compiled code too:
literals, dot access, `m[k]` / `m[k] = v`, `in`, compound assignment on
fields, `for k in map` (iterating keys, like the interpreter) and nested
maps in `print` repr. `import "path.vix" as name` works as well: the
imported module's functions are compiled in under mangled names and its
top-level `let` constants are folded at compile time, so
`import "elf.vix" as elf` + `elf.elf_headers(...)` produces the same bytes
as the interpreter.

Small differences from the interpreter, on purpose: `/` always truncates
(the interpreter promotes to float), booleans print as `1` / `0`, lists
compare with `==` by identity, and string interpolation `{...}` is not
compiled yet. Float literals are refused with a hint instead of silently
misbehaving. What remains on the roadmap is `del(m, k)`.

### The compiler compiling itself

`compile.vix` is written in the subset it compiles, so it can build its own
binary — the bootstrap:

```sh
vixen --native compile.vix compile.vix cc1   # the fast path
./cc1 program.vix program                    # a compiler built by itself
```

`vixen compile.vix compile.vix cc1` (the ROM engine) works too — it is the
same compiler on the same semantics, just slower: a fox interpreting a fox
interpreting a fox.

And the loop closes: `cc1` compiles `vixen.vix` itself, producing
`vixen-native` — a working Vixen interpreter with no `vixen.c` in sight. It
runs scripts (top-level code, `fn` definitions, maps, closures, file I/O)
and can even run `compile.vix` to compile more programs:

```sh
./cc1 compile.vix cc2                        # byte-identical to cc1
./cc1 vixen.vix vixen-native                 # the interpreter, compiled
./vixen-native script.vix                    # scripts run on pure Vixen
./vixen-native compile.vix prog.vix prog     # it runs the compiler too
```

The compiled interpreter's kernel has no float support and no `bool` type
(comparisons yield `1` / `0`), and it carries a 1 GiB memory arena; scripts
that need floats stay on the interpreted kernel, which dies with a hint
instead of misbehaving. Compiled binaries reach numbers up to
±2305843009213693951; larger literals are refused with a hint.

## Values

| Type    | Examples                | Notes                                   |
|---------|-------------------------|-----------------------------------------|
| `nil`   | `nil`                   | "nothing yet"                           |
| `bool`  | `true`, `false`         |                                         |
| `int`   | `42`, `-7`              | 64-bit integers                         |
| `float` | `3.14`, `1e6`           | 64-bit floats                           |
| `str`   | `"hello"`               | immutable, UTF-8 bytes                  |
| `list`  | `[1, "two", [3]]`       | mutable, mixed types, negative indexing |
| `map`   | `{name: "fox", n: 3}`   | mutable, insertion-ordered              |
| `fn`    | `fn (x) { return x }`   | first-class, closures included          |

Comments start with `#` (or `//`) and run to the end of the line.

Truthiness: only `nil` and `false` are false. Everything else — `0`, `""`,
`[]` — is true.

## Variables

```vix
let x = 1          # declare
x = 2              # assign
x += 3             # compound assign: += -= *= /= %=
```

Assignment to an undeclared name is an error — declare it with `let` first.
Variables declared inside `{ ... }` blocks are local to that block.

## Control flow

```vix
if x > 10 {
    print("big")
} else if x > 5 {
    print("medium")
} else {
    print("small")
}

while n > 0 { n -= 1 }

for i in 1..4 { print(i) }        # ranges: 1, 2, 3 (end is exclusive)
for v in [10, 20] { print(v) }    # list values
for v, i in [10, 20] { }          # value and index
for k, v in {a: 1} { }            # key and value
for c in "fox" { }                # characters
```

`break` and `continue` work in both loops. A range with a step:
`1..10..2` is not valid syntax — use `range(1, 10, 2)`.

## Functions

```vix
fn add(a, b) {
    return a + b
}

let anon = fn (x) { return x * 2 }

fn counter() {
    let n = 0
    return fn () {    # closures capture their environment
        n += 1
        return n
    }
}
```

Arity is exact: calling with the wrong number of arguments is a runtime error.
Functions without an explicit `return` return `nil`.

## Operators

Arithmetic: `+  -  *  /  %`  — `/` always produces a float; use `floor()`,
`ceil()` or `round()` when you need an integer.

Comparison: `==  !=  <  <=  >  >=` — equality is deep (lists and maps compare
by contents). Order comparison works on numbers and strings.

Logic: `and  or  not` (also spelled `&&  ||  !`).

Membership: `x in list`, `sub in string`, `key in map`.

Ranges: `a..b` builds `a, a+1, ..., b-1`. In a `for` loop a range is iterated
lazily, so `for i in 0..1000000` never builds a list.

Strings concatenate with `+`. Lists concatenate with `+`.

## Collections

### Lists

```vix
let l = [3, 1, 2]
l[0]            # first
l[-1]           # last
l.push(4)       # append (also: push(l, 4))
l.pop()         # remove and return the last item; pop(l, 0) removes by index
l.insert(0, 9)  # insert at a position
l.sort()        # in place, returns the list
l.reverse()     # in place, returns the list
l.contains(2)   # membership
l.find(2)       # index or -1
slice(l, 1, 3)  # sublist [start, end)
len(l)
```

### Maps

```vix
let m = {name: "vixen", legs: 4}
m.name          # dot access
m["name"]       # index access (any value can be a key)
m.tail = "long" # add or overwrite
has(m, "legs")  # true
del(m, "legs")  # remove a key
keys(m)         # list of keys, in insertion order
values(m)
len(m)
```

### Strings

Strings are immutable UTF-8 text. Escapes: `\n \t \r \0 \e \\ \"` and `\{`
for a literal brace. A trailing `\` before a line break continues the string
on the next line.

Strings iterate and index by byte (`s[i]` is one byte, `len(s)` counts bytes),
so multi-byte UTF-8 characters span several indices.

```vix
let s = "Hello, Fox"
s.upper()  s.lower()  s.trim()          # trim() also takes a charset: s.trim("\n\t")
s.split(",")                            # list of parts; split("") splits into characters
s.contains("Fox")  s.find("Fox")        # index or -1
s.starts("Hello")  s.ends("Fox")
replace(s, "Fox", "World")
slice(s, 0, 5)                          # "Hello"
s[0]  s[-1]                             # single characters
join(["a", "b"], "-")                   # "a-b"
str(42)  int("42")  float("2.5")
ord("A")  chr(65)
```

`int()` on a float that does not fit a 64-bit integer (or NaN/inf) is an error,
not a silent wrap; `floor`/`ceil`/`round` report the same out-of-range values
by name. Floats print in the shortest form that round-trips (`str(0.1 + 0.2)`
is `0.30000000000000004`), and `repr()` escapes control bytes (`\0`, `\e`,
`\u00xx`) so its output is safe to embed and read back.

### Interpolation

`{expression}` inside a string is evaluated and inserted as text:

```vix
let name = "Fox"
let n = 3
"hello {name}, you have {n} tails"      # "hello Fox, you have 3 tails"
"{n * 2}"                               # "6"
```

Braces that do not contain a valid Vixen expression stay as written, so shell
fragments survive: `"awk '{print $1}'"`. Force a literal brace with `\{`.

## Pipes

`x | f(...)` feeds `x` into a function or command — read it as "then":

```vix
"42" | int()                            # int("42")
[3, 1, 2] | sort() | reverse()          # [3, 2, 1]
40 | addn(2)                            # addn(40, 2)

run("ps aux") | run("grep fox")         # shell pipelines, with stdin wired up
run("seq 1 100") | run("tail -3") | int()
```

Piping a `run()` result carries its `out` text. Piping into `run`/`exec` feeds
that text to the command's stdin; piping into anything else calls it with the
text as the first argument.

Pipes bind loosest of all operators — the whole pipe expression is one operand.
Wrap arithmetic in parentheses: `("12" | int()) + 1` is 13, while
`"12" | int() + 1` pipes into `int() + 1`.

## Modules

`import` runs another `.vix` file and binds its top-level names as a map:

```vix
import "tools.vix"              # becomes: tools.fish(), tools.count, ...
import "lib/math.vix" as m      # choose the name with `as`
let d = tools.distance(1, 2)
```

Paths are relative to the importing script's folder. Modules are cached, so
importing the same file twice runs it once, and circular imports are an error.

## Shell scripting

```vix
let r = run("ls -la")   # capture: r.code, r.out, r.err, r.ok
exec("make build")      # stream to the terminal, return the exit code
run("sort", text)       # feed `text` to the command's stdin
exec("grep vix", text)  # same for exec
cd("/tmp")   pwd()
env("PATH")             # read a variable (nil if unset)
env("PATH", "default")  # with a fallback
setenv("NAME", "value")
sleep(0.5)              # seconds
exit(3)                 # stop the script with an exit code
```

`run()` executes through `/bin/sh`, captures both output streams without
deadlocking, and returns a map:

```vix
let r = run("git status")
if r.ok {
    print(r.out)
} else {
    eprint("git failed: " + r.err)
    exit(r.code)
}
```

`run()` captures the command's stdout and waits until **every** process
holding that pipe exits. A command that backgrounds children (`cmd &`) keeps
`run()` waiting until those children exit — and a backgrounded job blocked on
opening a fifo (`zenity ... < fifo &`) blocks forever, because the blocked
open still holds the pipe. The fox tells you when this happens:

```
~^._.^~  the command exited, but a process it backgrounded still holds its output pipe
```

Send background jobs elsewhere (`cmd > /dev/null &`), or open fifos
read-write first so their opens never block: `exec 3<>fifo`.

## Files

```vix
read("file.txt")               # whole file as a string
write_file("out.txt", data)    # create or truncate
append_file("log.txt", line)
exists(path)  is_file(path)  is_dir(path)
ls(dir)                        # sorted list of names
mkdir(path)
rm(path)                       # files and empty directories
move(a, b)  copy(a, b)
```

## Misc

```vix
time()                # seconds since the epoch, as a float
date("%Y-%m-%d")      # formatted local time (strftime format)
rand(10)              # random int in 0..9
input("name? ")       # read a line from stdin (nil on EOF)
type(x)  str(x)  repr(x)  int(x)  float(x)  bool(x)
byte(n)               # one raw byte 0..255 (chr() is UTF-8 text; byte() is binary)
assert(cond, "message")   # runtime error when cond is falsy
abs(n) floor(n) ceil(n) round(n) sqrt(n) pow(a, b) min(...) max(...)
range(a) range(a, b) range(a, b, step)
apply(f, args_list)   # call any function with a runtime-built argument list
globals()             # snapshot of all global names as a map
```

## Errors

Runtime and syntax errors print one line and stop the script with exit code 1:

```
vixen: script.vix:12: list index 5 out of range (length 3)
```

When Vixen has an idea what went wrong, a fox chimes in underneath with a
helpful hint:

```
vixen: script.vix:3: undefined variable 'nmae' (declare it with: let nmae = ...)
~^._.^~  did you mean 'name'?
```

Hints cover misspelled variables, functions and keywords (typo-tolerant, even
swapped letters), wrong map fields, out-of-range indexes, division by zero,
joining text and numbers, calling the wrong thing, and more.

## Grammar sketch

```
program    := stmt*
stmt       := let | fndecl | if | while | for | return | break | continue | import
            | block | exprOrAssign
let        := 'let' IDENT ('=' expr)?
if         := 'if' expr block ('else' (block | if))?
for        := 'for' IDENT (',' IDENT)? 'in' expr block
import     := 'import' expr ('as' IDENT)?
block      := '{' stmt* '}'
exprOrAssign := expr ('=' | '+=' | '-=' | '*=' | '/=' | '%=') expr
expr       := or
or         := and (('or' | '||') and)*
and        := not (('and' | '&&') not)*
not        := 'not' not | cmp
cmp        := pipe (('==' | '!=' | '<' | '<=' | '>' | '>=' | 'in') pipe)*
pipe       := range ('|' range)*
range      := add ('..' add)*
add        := mul (('+' | '-') mul)*
mul        := unary (('*' | '/' | '%') unary)*
unary      := '-' unary | postfix
postfix    := primary (call | index | '.' IDENT)*
primary    := INT | FLOAT | STRING | ISTRING | IDENT | '(' expr ')' | '[' ... ']'
            | '{' key ':' expr, ... '}' | 'fn' '(' params ')' block
            | true | false | nil
```

Statements are separated by newlines (semicolons also work). Lines that end
with an operator or a comma continue onto the next line.
