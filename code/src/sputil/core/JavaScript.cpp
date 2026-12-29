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

#include "sptk5/JavaScript.h"

#include "duktape.h"

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <utility>

using namespace std;

namespace {

constexpr size_t AllocationHeader = alignof(max_align_t);

struct RuntimeState
{
    const sptk::JavaScriptEngine::Limits* limits { nullptr };
    size_t                                 used { 0 };
    chrono::steady_clock::time_point       deadline {};
};

void* duk_alloc(void* udata, duk_size_t size)
{
    auto* state = static_cast<RuntimeState*>(udata);
    if (size == 0)
    {
        return nullptr;
    }
    if (state->used + size > state->limits->maxMemoryBytes ||
        state->used + size < state->used)
    {
        return nullptr;
    }
    void* allocation = std::malloc(size + AllocationHeader);
    if (allocation == nullptr)
    {
        return nullptr;
    }
    std::memcpy(allocation, &size, sizeof(size));
    state->used += size;
    return static_cast<char*>(allocation) + AllocationHeader;
}

void duk_free(void* udata, void* pointer)
{
    if (pointer == nullptr)
    {
        return;
    }
    auto* state = static_cast<RuntimeState*>(udata);
    void* allocation = static_cast<char*>(pointer) - AllocationHeader;
    size_t size = 0;
    std::memcpy(&size, allocation, sizeof(size));
    if (state->used >= size)
    {
        state->used -= size;
    }
    std::free(allocation);
}

void* duk_realloc(void* udata, void* pointer, duk_size_t size)
{
    if (pointer == nullptr)
    {
        return duk_alloc(udata, size);
    }
    if (size == 0)
    {
        duk_free(udata, pointer);
        return nullptr;
    }
    auto* state = static_cast<RuntimeState*>(udata);
    void* allocation = static_cast<char*>(pointer) - AllocationHeader;
    size_t oldSize = 0;
    std::memcpy(&oldSize, allocation, sizeof(oldSize));
    if (state->used - oldSize + size > state->limits->maxMemoryBytes ||
        state->used - oldSize + size < size)
    {
        return nullptr;
    }
    void* resized = std::realloc(allocation, size + AllocationHeader);
    if (resized == nullptr)
    {
        return nullptr;
    }
    std::memcpy(resized, &size, sizeof(size));
    state->used = state->used - oldSize + size;
    return static_cast<char*>(resized) + AllocationHeader;
}

void fatalHandler(void*, const char* message)
{
    // Fatal Duktape errors (internal inconsistencies, not script errors) cannot be recovered
    // in-process. The default handler aborts; keeping that explicit avoids silently continuing
    // with a corrupted heap.
    std::fprintf(stderr, "SPTK JavaScript: fatal error: %s\n", message != nullptr ? message : "unknown");
    std::abort();
}

} // namespace

namespace {

constexpr const char* functionStashKey = "\xff" "sptk_function";

/// Deadline guard: clears the runtime deadline on every return path.
class DeadlineGuard
{
public:
    DeadlineGuard(RuntimeState& state, const std::chrono::milliseconds timeout)
        : m_state(state)
    {
        m_state.deadline = chrono::steady_clock::now() + timeout;
    }
    ~DeadlineGuard()
    {
        m_state.deadline = chrono::steady_clock::time_point {};
    }
    DeadlineGuard(const DeadlineGuard&) = delete;
    DeadlineGuard& operator=(const DeadlineGuard&) = delete;

private:
    RuntimeState& m_state;
};

} // namespace

extern "C" int sptk_js_timeout_check(void* udata)
{
    const auto* state = static_cast<const RuntimeState*>(udata);
    if (state == nullptr || state->deadline == chrono::steady_clock::time_point {})
    {
        return 0;
    }
    return chrono::steady_clock::now() >= state->deadline ? 1 : 0;
}

namespace sptk {

struct JavaScriptEngine::Impl
{
    Limits       limits;
    RuntimeState state;
    duk_context* context { nullptr };

    ~Impl()
    {
        if (context != nullptr)
        {
            duk_destroy_heap(context);
            context = nullptr;
        }
    }
};

JavaScriptEngine::JavaScriptEngine()
    : JavaScriptEngine(Limits {})
{
}

JavaScriptEngine::JavaScriptEngine(const Limits& limits)
    : m_impl(std::make_unique<Impl>())
{
    if (limits.maxMemoryBytes == 0)
    {
        throw std::invalid_argument("JavaScript memory limit must be greater than zero");
    }
    if (limits.timeout.count() <= 0)
    {
        throw std::invalid_argument("JavaScript timeout must be greater than zero milliseconds");
    }
    if (limits.maxScriptBytes == 0)
    {
        throw std::invalid_argument("JavaScript script size limit must be greater than zero bytes");
    }
    m_impl->limits = limits;
    m_impl->state.limits = &m_impl->limits;
    m_impl->context = duk_create_heap(duk_alloc, duk_realloc, duk_free, &m_impl->state, fatalHandler);
    if (m_impl->context == nullptr)
    {
        throw std::runtime_error("Failed to create the JavaScript runtime (memory limit " +
                                 std::to_string(limits.maxMemoryBytes) + " bytes)");
    }
    // The Duktape object exposes runtime internals (finalizer hooks, compile/eval helpers).
    // Scripts get the standard ECMAScript built-ins only.
    duk_push_global_object(m_impl->context);
    duk_del_prop_string(m_impl->context, -1, "Duktape");
    duk_pop(m_impl->context);
}

JavaScriptEngine::~JavaScriptEngine() = default;

bool JavaScriptEngine::evaluate(std::string_view script, std::string& result, std::string& error)
{
    result.clear();
    error.clear();
    if (!m_impl || m_impl->context == nullptr)
    {
        error = "JavaScript runtime is not available";
        return false;
    }
    if (script.size() > m_impl->limits.maxScriptBytes)
    {
        error = "Script is too large (" + std::to_string(script.size()) + " bytes, limit " +
                std::to_string(m_impl->limits.maxScriptBytes) + " bytes)";
        return false;
    }
    int rc = 0;
    {
        DeadlineGuard deadline(m_impl->state, m_impl->limits.timeout);
        rc = duk_peval_lstring(m_impl->context, script.data(), script.size());
    }
    // Converting the error after clearing the deadline keeps the error text from being cut short
    // when the script failed exactly on the timeout; the per-evaluation deadline is already spent.
    duk_size_t length = 0;
    const char* text = duk_safe_to_lstring(m_impl->context, -1, &length);
    std::string value(text != nullptr ? std::string(text, length) : std::string());
    duk_pop(m_impl->context);
    if (rc == 0)
    {
        result = std::move(value);
        return true;
    }
    error = value.empty() ? "JavaScript evaluation failed" : std::move(value);
    return false;
}

bool JavaScriptEngine::defineFunction(std::string_view parameterList, std::string_view body, std::string& error)
{
    error.clear();
    if (!m_impl || m_impl->context == nullptr)
    {
        error = "JavaScript runtime is not available";
        return false;
    }
    std::string source("(function(");
    source.append(parameterList);
    source.append("){\n");
    source.append(body);
    source.append("\n})");
    if (source.size() > m_impl->limits.maxScriptBytes)
    {
        error = "Script is too large (" + std::to_string(source.size()) + " bytes, limit " +
                std::to_string(m_impl->limits.maxScriptBytes) + " bytes)";
        return false;
    }

    duk_context* ctx = m_impl->context;
    duk_push_heap_stash(ctx);
    const duk_idx_t stashIndex = duk_get_top_index(ctx);
    int rc = 0;
    {
        DeadlineGuard deadline(m_impl->state, m_impl->limits.timeout);
        rc = duk_peval_lstring(ctx, source.data(), source.size());
    }
    if (rc != 0)
    {
        duk_size_t length = 0;
        const char* text = duk_safe_to_lstring(ctx, -1, &length);
        error = text != nullptr ? std::string(text, length) : "JavaScript compile failed";
        duk_pop(ctx);   // error
        duk_pop(ctx);   // stash
        return false;
    }
    // Stack: [stash, function]
    duk_put_prop_string(ctx, stashIndex, functionStashKey);
    duk_pop(ctx);
    return true;
}

bool JavaScriptEngine::callFunction(const std::vector<std::string_view>& arguments, std::string& result, std::string& error)
{
    result.clear();
    error.clear();
    if (!m_impl || m_impl->context == nullptr)
    {
        error = "JavaScript runtime is not available";
        return false;
    }
    duk_context* ctx = m_impl->context;
    duk_push_heap_stash(ctx);
    if (!duk_get_prop_string(ctx, -1, functionStashKey) || !duk_is_function(ctx, -1))
    {
        duk_pop_2(ctx);
        error = "No JavaScript function has been defined";
        return false;
    }
    duk_remove(ctx, -2); // remove stash, keep [function]
    for (const auto argument: arguments)
    {
        duk_push_lstring(ctx, argument.data(), argument.size());
    }
    int rc = 0;
    {
        DeadlineGuard deadline(m_impl->state, m_impl->limits.timeout);
        rc = duk_pcall(ctx, static_cast<duk_idx_t>(arguments.size()));
    }
    duk_size_t length = 0;
    const char* text = duk_safe_to_lstring(ctx, -1, &length);
    std::string value(text != nullptr ? std::string(text, length) : std::string());
    duk_pop(ctx);
    if (rc == 0)
    {
        result = std::move(value);
        return true;
    }
    error = value.empty() ? "JavaScript call failed" : std::move(value);
    return false;
}

const JavaScriptEngine::Limits& JavaScriptEngine::limits() const
{
    return m_impl->limits;
}

} // namespace sptk
