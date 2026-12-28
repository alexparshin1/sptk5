# Vendored jsoncons

jsoncons 1.5.0 (upstream: https://github.com/danielaparker/jsoncons), copied from the Debian
package `libjsoncons-dev` 1.5.0-2 into `include/` so that the SPTK tree is self-contained:
no system package is required.

Layout mirrors the upstream release:

- `include/jsoncons/` - core library
- `include/jsoncons_ext/` - extensions (incl. `jsonschema`, used by SPTK's `sptk::xdoc::JsonSchema`)

License: Boost Software License 1.0 (see `LICENSE.jsoncons.txt`, the Debian copyright file from
the package, which also records the Expat (grisu3.hpp) and Apache-2.0 (bson_decimal128.hpp,
bson_oid.hpp) third-party exceptions).
