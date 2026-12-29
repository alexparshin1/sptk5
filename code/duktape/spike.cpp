#include "duktape.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

struct AllocState {
    size_t used = 0;
    size_t limit = 0;
    std::chrono::steady_clock::time_point deadline{};
    bool timedOut = false;
};

static constexpr size_t HDR = sizeof(size_t);

static void* my_alloc(void* udata, duk_size_t size) {
    auto* a = static_cast<AllocState*>(udata);
    if (size == 0) return nullptr;
    if (a->used + size > a->limit) return nullptr;
    void* p = std::malloc(size + HDR);
    if (!p) return nullptr;
    std::memcpy(p, &size, sizeof(size));
    a->used += size;
    return static_cast<char*>(p) + HDR;
}
static void my_free(void* udata, void* ptr) {
    if (!ptr) return;
    auto* a = static_cast<AllocState*>(udata);
    void* p = static_cast<char*>(ptr) - HDR;
    size_t size = 0;
    std::memcpy(&size, p, sizeof(size));
    if (a->used >= size) a->used -= size;
    std::free(p);
}
static void* my_realloc(void* udata, void* ptr, duk_size_t size) {
    if (!ptr) return my_alloc(udata, size);
    if (size == 0) { my_free(udata, ptr); return nullptr; }
    auto* a = static_cast<AllocState*>(udata);
    void* p = static_cast<char*>(ptr) - HDR;
    size_t oldSize = 0;
    std::memcpy(&oldSize, p, sizeof(oldSize));
    if (a->used - oldSize + size > a->limit) return nullptr;
    void* np = std::realloc(p, size + HDR);
    if (!np) return nullptr;
    std::memcpy(np, &size, sizeof(size));
    a->used = a->used - oldSize + size;
    return static_cast<char*>(np) + HDR;
}
extern "C" int sptk_js_timeout_check(void* udata) {
    auto* a = static_cast<AllocState*>(udata);
    if (a->deadline.time_since_epoch().count() != 0 && std::chrono::steady_clock::now() >= a->deadline) {
        a->timedOut = true;
        return 1;
    }
    return 0;
}
static void fatal_handler(void*, const char* msg) {
    std::fprintf(stderr, "FATAL: %s\n", msg ? msg : "?");
    std::abort();
}

int main() {
    AllocState alloc;
    alloc.limit = 2 * 1024 * 1024;
    duk_context* ctx = duk_create_heap(my_alloc, my_realloc, my_free, &alloc, fatal_handler);
    if (!ctx) { std::fprintf(stderr, "duk_create_heap failed\n"); return 1; }

    auto eval = [&](const char* label, const char* src, int timeoutMs) {
        alloc.timedOut = false;
        alloc.deadline = timeoutMs > 0
            ? std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs)
            : std::chrono::steady_clock::time_point{};
        const auto start = std::chrono::steady_clock::now();
        int rc = duk_peval_lstring(ctx, src, std::strlen(src));
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();
        std::string result;
        if (rc == 0) {
            result = duk_safe_to_string(ctx, -1);
        } else {
            result = std::string("ERROR: ") + duk_safe_to_string(ctx, -1);
        }
        duk_pop(ctx);
        alloc.deadline = {};
        std::printf("%-22s rc=%d elapsed=%lldms used=%zu result=%s\n",
                    label, rc, (long long)elapsed, alloc.used, result.substr(0, 160).c_str());
        return rc;
    };

    eval("json transform", "var d = JSON.parse('{\"a\":2,\"b\":3}'); d.sum = d.a + d.b; JSON.stringify(d);", 0);
    eval("syntax error", "var = ;", 0);
    eval("runtime exception", "null.x;", 0);
    eval("stack overflow", "function f(){ f(); } f();", 1000);
    eval("infinite loop 150ms", "while (true) {}", 150);
    eval("nested catch loop", "while (true) { try { while (true) {} } catch (e) {} }", 150);
    eval("memory bomb", "var a=[]; while(true){ a.push('xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx'); }", 5000);
    eval("memory bomb recovered", "JSON.stringify({ok:true, n:[1,2,3].map(function(x){return x*2;})})", 0);
    eval("recursion memory", "var s='xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx'; for(var i=0;i<20;i++) s=s+s; s.length;", 5000);
    eval("after all", "1+1;", 0);
    eval("sandbox globals", "JSON.stringify([typeof require, typeof process, typeof Duktape, typeof eval, typeof Function])", 0);
    duk_destroy_heap(ctx);
    std::printf("leftover used=%zu\n", alloc.used);
    return 0;
}
