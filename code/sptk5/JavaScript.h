/*
╔══════════════════════════════════════════════════════════════════════════════╗
║                       SIMPLY POWERFUL TOOLKIT (SPTK)                         ║
╟──────────────────────────────────────────────────────────────────────────────╢
║  copyright            © 1999-2026 by Alexey Parshin                          ║
║  email                alexeyp@gmail.com                                      ║
╚══════════════════════════════════════════════════════════════════════════════╝
┌──────────────────────────────────────────────────────────────────────────────┐
│   This library is free software; you can redistribute it and/or modify it    │
│   under the terms of the GNU Library General Public License as published by  │
│   the Free Software Foundation; either version 2 of the License, or (at your │
│   option) any later version.                                                 │
│                                                                              │
│   This library is distributed in the hope that it will be useful, but        │
│   WITHOUT ANY WARRANTY; without even the implied warranty of                 │
│   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU Library   │
│   General Public License for more details.                                   │
│                                                                              │
│   You should have received a copy of the GNU Library General Public License  │
│   along with this library; if not, write to the Free Software Foundation,    │
│   Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA.               │
│                                                                              │
│   As a special exception, the copyright holder gives permission to link      │
│   this library with independent modules, whether statically or               │
│   dynamically, and to distribute the resulting work under terms of your      │
│   choice, without any of the additional requirements of section 6 of the     │
│   GNU Library General Public License. An independent module is a module      │
│   which is not derived from or based on this library. If you modify this     │
│   library, you must extend this exception to your version of the library,    │
│   but you are not obliged to do so; if you do not wish to, delete this       │
│   exception statement from your version.                                     │
│                                                                              │
│   Please report all bugs and problems to alexeyp@gmail.com.                  │
└──────────────────────────────────────────────────────────────────────────────┘
*/

#pragma once

#include <sptk5/sptk.h>

#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sptk {

/**
 * @brief A sandboxed ECMAScript evaluator backed by the vendored Duktape 2.7 runtime.
 *
 * Duktape is ES5.1 with some ES2015+ extensions (no classes, arrow functions, let/const
 * semantics, template literals, Promise/async or Map/Set). The evaluator exposes only the
 * ECMAScript built-ins: no filesystem, network, process, timers or host functions are
 * provided, and the `Duktape` global is removed before the first evaluation. `eval` and
 * `Function` remain available, bounded by the same memory and time limits.
 *
 * One evaluator owns one isolated heap and is not thread-safe; use one per thread or
 * synchronise externally. Different evaluator instances are independent and may be used
 * from different threads at the same time.
 *
 * Every evaluation is bounded by both a heap size limit (custom allocator) and a wall-clock
 * deadline (checked by the interpreter's interrupt hook). A script that exceeds either
 * fails with an error string; the evaluator remains usable for later evaluations.
 *
 * Fatal Duktape errors (internal inconsistencies rather than script errors) cannot be
 * recovered from in-process and abort the process; script errors, syntax errors, stack
 * overflow, timeouts and out-of-memory conditions are reported as normal failures.
 */
class SP_EXPORT JavaScriptEngine
{
public:
    struct Limits
    {
        /// Heap limit in bytes for this evaluator's context (code, objects, strings).
        size_t                    maxMemoryBytes { 2 * 1024 * 1024 };
        /// Wall-clock deadline for one evaluate() call, in milliseconds.
        std::chrono::milliseconds timeout { 100 };
        /// Maximum size of the script source accepted by evaluate(), in bytes.
        size_t                    maxScriptBytes { 256 * 1024 };
    };

    /**
     * @brief Creates an isolated JavaScript evaluator with the default limits.
     * @throws std::runtime_error when the runtime heap cannot be created.
     */
    JavaScriptEngine();

    /**
     * @brief Creates an isolated JavaScript evaluator.
     * @param limits            Memory, time and script-size limits.
     * @throws std::runtime_error when the runtime heap cannot be created or a limit is zero.
     */
    explicit JavaScriptEngine(const Limits& limits);

    ~JavaScriptEngine();

    JavaScriptEngine(const JavaScriptEngine&) = delete;
    JavaScriptEngine& operator=(const JavaScriptEngine&) = delete;

    /**
     * @brief Evaluates ECMAScript source in this evaluator's sandbox.
     * @param script            Script source.
     * @param result            Receives the completion value coerced to a string on success.
     * @param error             Receives the error message (syntax, runtime, timeout, memory or
     *                          script-too-large) on failure; cleared on success.
     * @return True on success, false on any script or limit failure.
     */
    bool evaluate(std::string_view script, std::string& result, std::string& error);

    /**
     * @brief Compiles a function in this evaluator's sandbox without executing its body.
     *
     * The function is kept in the runtime's heap stash (not reachable from script globals) and
     * replaces any function previously defined by this evaluator. It can then be invoked with
     * callFunction() any number of times, each call bounded by the same time and memory limits.
     *
     * @param parameterList     Comma-separated ECMAScript parameter names, e.g. "payload, topic".
     * @param body              Function body source, without the enclosing braces.
     * @param error             Receives the compile error on failure.
     * @return True when the function compiled, false on a syntax or limit error.
     */
    bool defineFunction(std::string_view parameterList, std::string_view body, std::string& error);

    /**
     * @brief Calls the function defined by defineFunction() with string arguments.
     *
     * Arguments are passed as ECMAScript strings built from the raw bytes (length preserved);
     * the return value is coerced to a string. Each call gets the evaluator's timeout deadline
     * and is bounded by its heap limit.
     *
     * @param arguments         Arguments in parameter order.
     * @param result            Receives the return value on success.
     * @param error             Receives the runtime/timeout/limit error on failure.
     * @return True on success, false on failure.
     */
    bool callFunction(const std::vector<std::string_view>& arguments, std::string& result, std::string& error);

    /**
     * @return The effective limits this evaluator was created with.
     */
    [[nodiscard]] const Limits& limits() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace sptk
