# Duktape 2.7.0 (vendored for the item 8c spike)

Source: https://duktape.org/duktape-2.7.0.tar.xz
SHA-256 of the release tarball: `90f8d2fa8b5567c6899830ddef2c03f3c27960b11aca222fa17aa7ac613c2890`
License: MIT (see `LICENSE.txt`).

Files vendored from the release's `src/` (`duktape.c`, `duktape.h`, `duk_config.h`) plus the
license. No system package, `find_package` or runtime shared library is needed: the sources are
compiled into the SPTK/XMQ binary at build time, so no C compiler is present on the broker host.

## Local changes to `duk_config.h`

- `DUK_USE_INTERRUPT_COUNTER` is enabled and `DUK_USE_EXEC_TIMEOUT_CHECK(udata)` calls an
  `extern "C"` function `sptk_js_timeout_check(void *udata)`. The embedder passes its own state as
  the heap udata to `duk_create_heap()` and returns non-zero from the hook after its wall-clock
  deadline; Duktape then throws `RangeError: execution timeout` out of the interpreter, including
  through nested `try/catch` blocks (the deadline stays exceeded until the evaluation ends).
- C99 is required (a strict `-std=c89` build fails on Duktape's 64-bit constants); GCC, Clang,
  MinGW-w64 and MSVC are supported by the upstream config.

## Wrapper and build integration

`sptk5/JavaScript.h` (`sptk::JavaScriptEngine`) and `src/sputil/core/JavaScript.cpp` wrap the
runtime: a per-engine heap with the custom memory allocator (`Limits::maxMemoryBytes`), a
wall-clock deadline enforced by `sptk_js_timeout_check` (`Limits::timeout`), a source-size cap
(`Limits::maxScriptBytes`), the `Duktape` global removed before the first evaluation, and
`bool evaluate(script, result, error)`. `src/sputil/CMakeLists.txt` compiles `duktape.c` and
`JavaScript.cpp` into `sputil5` and adds this directory to its private include path. The header
is installed with the other `sptk5/*.h` headers.

The wrapper was checked against the built `libsputil5.so` on thinker10 (gcc 16.2 / clang 21):
JSON transform, syntax/runtime errors, stack overflow, 150 ms timeout (also through nested
`try/catch`), 2 MiB memory bomb followed by a working evaluation, oversized script refused, and
`typeof Duktape/require/process` all `undefined`.

## Spike program

`spike.cpp` drives a 2 MiB custom-allocator heap (`duk_create_heap` with alloc/realloc/free)
through JSON transformation, syntax/runtime errors, stack overflow, infinite loops, nested
catch loops, memory bombs and sandbox-globals checks. Build from this directory:

```bash
gcc -std=c99 -O2 -c duktape.c -o duktape.o
g++ -std=c++17 -O2 spike.cpp duktape.o -lm -o spike
./spike
```

Measured on thinker10 (2026-12-29):

- gcc 16.2.0 / g++ (Linux x86-64): build and run pass; clang 21.1.8 likewise.
- MinGW-w64 x86-64 (`x86_64-w64-mingw32-gcc -std=c99 -O2 -c duktape.c`): compiles.
- `json transform` succeeds; syntax and runtime errors return an error string without crashing.
- stack overflow returns `RangeError: callstack limit` in ~1 ms.
- `while(true){}` and `while(true){try{while(true){}}catch(e){}}` return
  `RangeError: execution timeout` after the 150 ms deadline.
- a string/array allocation loop hits the 2 MiB allocator cap with `Error: alloc failed`, and a
  normal script runs after it in the same context; destroying the heap returns `used=0`.
- `require` and `process` are undefined; `Duktape`, `eval` and `Function` exist as globals and
  must be hidden/bounded by the embedder (`delete globalThis.Duktape`, eval/Function are still
  covered by the memory/time limits).
