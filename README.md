# Lispy

A small C17 Lisp interpreter inspired by *Build Your Own Lisp*. It is self-contained: the parser is handwritten and no `mpc`, readline, or third-party library is required.

## Build

```bash
make
make test
```

On Arch Linux, the only required package is a C toolchain:

```bash
sudo pacman -S --needed base-devel
```

## Run

Interactive mode:

```bash
./lispy
```

Run a file:

```bash
./lispy examples/demo.lspy
```

Disable the automatically loaded standard library:

```bash
./lispy --no-prelude
```

## Syntax

```lisp
+ 1 2 3

(def {x y} 10 20)
(+ x y)

; Q-expressions are quoted lists/code.
(head {1 2 3})
(eval {+ 40 2})

; Lambda.
((\ {x y} {+ x y}) 10 32)

; Named function from prelude.lspy.
(fun {square x} {* x x})
(map square {1 2 3 4})
```

In source files, put each top-level form in parentheses. The REPL also accepts the book's unwrapped prefix form, such as `+ 1 2`.

## Core language

- Numbers, strings, symbols, errors
- S-expressions `(...)` and Q-expressions `{...}`
- Arithmetic: `+ - * / % ^`
- Lists: `list head tail join eval`
- Variables: `def` for global binding and `=` for local binding
- Lambdas: `\`, partial application, and variadic `&`
- Comparison: `== != > < >= <=`
- Control flow: `if`
- I/O: `load print error type`
- Standard library: `fun`, `map`, `filter`, folds, ranges, list helpers, and Fibonacci

## Scoping

This implementation intentionally follows the tutorial's function model: function bodies use the calling environment as their parent. In other words, it behaves like the book's dynamically scoped Lispy rather than a full Scheme-style lexical closure system.
