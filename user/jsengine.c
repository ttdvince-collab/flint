#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flint.h"
#include "jsengine.h"

#define HEADER 16
#define CLASS_COUNT 16
#define ARENA_BYTES (256 * 1024)
#define LARGE_CLASS 0xff

static const uint32_t class_sizes[CLASS_COUNT] = { 16,  32,  48,   64,   96,   128,  192,  256,
                                                   384, 512, 768, 1024, 1536, 2048, 3072, 4096 };

struct free_chunk {
    struct free_chunk *next;
};

static struct free_chunk *free_lists[CLASS_COUNT];
static uint8_t *arena;
static size_t arena_left;
static uint64_t deadline;
static unsigned budget_ms = 4000;

struct engine {
    js_log_function log;
    void *log_context;
};

static int class_for(size_t size)
{
    for (int i = 0; i < CLASS_COUNT; i++)
        if (size <= class_sizes[i])
            return i;
    return -1;
}

static void *chunk_alloc(size_t size)
{
    int index = class_for(size);
    if (index < 0) {
        uint8_t *block = malloc(size + HEADER);
        if (!block)
            return 0;
        *(uint64_t *)block = size;
        block[8] = LARGE_CLASS;
        return block + HEADER;
    }
    struct free_chunk *chunk = free_lists[index];
    uint8_t *block;
    if (chunk) {
        free_lists[index] = chunk->next;
        block = (uint8_t *)chunk - HEADER;
    } else {
        size_t need = class_sizes[index] + HEADER;
        if (arena_left < need) {
            arena = malloc(ARENA_BYTES);
            if (!arena)
                return 0;
            arena_left = ARENA_BYTES;
        }
        block = arena;
        arena += need;
        arena_left -= need;
    }
    *(uint64_t *)block = class_sizes[index];
    block[8] = (uint8_t)index;
    return block + HEADER;
}

static size_t chunk_size(const void *pointer)
{
    return pointer ? (size_t) * (const uint64_t *)((const uint8_t *)pointer - HEADER) : 0;
}

static void chunk_free(void *pointer)
{
    if (!pointer)
        return;
    uint8_t *block = (uint8_t *)pointer - HEADER;
    if (block[8] == LARGE_CLASS) {
        free(block);
        return;
    }
    struct free_chunk *chunk = pointer;
    chunk->next = free_lists[block[8]];
    free_lists[block[8]] = chunk;
}

static void *engine_malloc(JSMallocState *s, size_t size)
{
    if (s->malloc_size + size > s->malloc_limit)
        return 0;
    void *pointer = chunk_alloc(size);
    if (!pointer)
        return 0;
    s->malloc_count++;
    s->malloc_size += chunk_size(pointer) + HEADER;
    return pointer;
}

static void engine_free(JSMallocState *s, void *pointer)
{
    if (!pointer)
        return;
    s->malloc_count--;
    s->malloc_size -= chunk_size(pointer) + HEADER;
    chunk_free(pointer);
}

static void *engine_realloc(JSMallocState *s, void *pointer, size_t size)
{
    if (!pointer)
        return size ? engine_malloc(s, size) : 0;
    size_t old = chunk_size(pointer);
    if (!size) {
        engine_free(s, pointer);
        return 0;
    }
    if (size <= old)
        return pointer;
    void *bigger = engine_malloc(s, size);
    if (!bigger)
        return 0;
    memcpy(bigger, pointer, old);
    engine_free(s, pointer);
    return bigger;
}

static const JSMallocFunctions engine_allocator = {
    engine_malloc,
    engine_free,
    engine_realloc,
    chunk_size,
};

static int interrupt(JSRuntime *rt, void *opaque)
{
    (void)rt;
    (void)opaque;
    return deadline && uptime_ms() > deadline;
}

void js_engine_set_budget(unsigned ms)
{
    budget_ms = ms;
}

static void log_text(JSContext *ctx, const char *text)
{
    struct engine *engine = JS_GetContextOpaque(ctx);
    if (engine && engine->log)
        engine->log(engine->log_context, text);
}

char *js_engine_describe(JSContext *ctx, JSValueConst value)
{
    JSValue shown = JS_DupValue(ctx, value);
    if (JS_IsObject(value) && !JS_IsFunction(ctx, value) && !JS_IsError(ctx, value)) {
        JSValue global = JS_GetGlobalObject(ctx);
        JSValue json = JS_GetPropertyStr(ctx, global, "JSON");
        JSValue stringify = JS_GetPropertyStr(ctx, json, "stringify");
        JSValue text = JS_Call(ctx, stringify, json, 1, &value);
        if (JS_IsString(text)) {
            JS_FreeValue(ctx, shown);
            shown = text;
        } else {
            JS_FreeValue(ctx, text);
            JSValue error = JS_GetException(ctx);
            JS_FreeValue(ctx, error);
        }
        JS_FreeValue(ctx, stringify);
        JS_FreeValue(ctx, json);
        JS_FreeValue(ctx, global);
    }
    size_t length;
    const char *text = JS_ToCStringLen(ctx, &length, shown);
    JS_FreeValue(ctx, shown);
    if (!text) {
        JSValue error = JS_GetException(ctx);
        JS_FreeValue(ctx, error);
        return strdup("[value]");
    }
    char *copy = malloc(length + 1);
    if (copy) {
        memcpy(copy, text, length);
        copy[length] = 0;
    }
    JS_FreeCString(ctx, text);
    return copy;
}

char *js_engine_exception(JSContext *ctx)
{
    JSValue error = JS_GetException(ctx);
    char *message = js_engine_describe(ctx, error);
    if (JS_IsError(ctx, error)) {
        JSValue stack = JS_GetPropertyStr(ctx, error, "stack");
        if (JS_IsString(stack)) {
            char *trace = js_engine_describe(ctx, stack);
            if (trace && message) {
                size_t total = strlen(message) + strlen(trace) + 2;
                char *joined = malloc(total);
                if (joined) {
                    snprintf(joined, total, "%s\n%s", message, trace);
                    free(message);
                    message = joined;
                }
            }
            free(trace);
        }
        JS_FreeValue(ctx, stack);
    }
    JS_FreeValue(ctx, error);
    return message;
}

static JSValue console_log(JSContext *ctx, JSValueConst this_value, int argc, JSValueConst *argv)
{
    (void)this_value;
    size_t total = 1;
    char *line = calloc(1, 1);
    for (int i = 0; i < argc && line; i++) {
        char *part = JS_IsString(argv[i]) ? 0 : js_engine_describe(ctx, argv[i]);
        const char *text = part;
        const char *plain = 0;
        if (!part) {
            plain = JS_ToCString(ctx, argv[i]);
            text = plain ? plain : "";
        }
        size_t length = strlen(text);
        char *grown = realloc(line, total + length + 1);
        if (grown) {
            line = grown;
            if (i)
                strcat(line, " ");
            strcat(line, text);
            total += length + 1;
        }
        free(part);
        if (plain)
            JS_FreeCString(ctx, plain);
    }
    if (line) {
        log_text(ctx, line);
        free(line);
    }
    return JS_UNDEFINED;
}

JSContext *js_engine_new(js_log_function log, void *log_context)
{
    JSRuntime *rt = JS_NewRuntime2(&engine_allocator, 0);
    if (!rt)
        return 0;
    JS_SetMemoryLimit(rt, 96u * 1024 * 1024);
    JS_SetMaxStackSize(rt, 160 * 1024);
    JS_SetInterruptHandler(rt, interrupt, 0);
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 0;
    }
    struct engine *engine = malloc(sizeof(*engine));
    if (engine) {
        engine->log = log;
        engine->log_context = log_context;
    }
    JS_SetContextOpaque(ctx, engine);
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue console = JS_NewObject(ctx);
    const char *names[] = { "log", "info", "warn", "error", "debug" };
    for (int i = 0; i < 5; i++)
        JS_SetPropertyStr(ctx, console, names[i], JS_NewCFunction(ctx, console_log, names[i], 1));
    JS_SetPropertyStr(ctx, global, "console", console);
    JS_SetPropertyStr(ctx, global, "globalThis", JS_DupValue(ctx, global));
    JS_FreeValue(ctx, global);
    return ctx;
}

void js_engine_free(JSContext *ctx)
{
    if (!ctx)
        return;
    JSRuntime *rt = JS_GetRuntime(ctx);
    free(JS_GetContextOpaque(ctx));
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

void js_engine_run_jobs(JSContext *ctx)
{
    JSContext *job_context;
    deadline = uptime_ms() + budget_ms;
    for (int i = 0; i < 10000 && JS_IsJobPending(JS_GetRuntime(ctx)); i++) {
        if (JS_ExecutePendingJob(JS_GetRuntime(ctx), &job_context) < 0) {
            char *message = js_engine_exception(job_context);
            if (message) {
                log_text(ctx, message);
                free(message);
            }
        }
    }
    deadline = 0;
}

char *js_engine_eval(JSContext *ctx, const char *code, size_t length, const char *name, bool *failed)
{
    char *terminated = malloc(length + 1);
    if (!terminated) {
        *failed = true;
        return strdup("out of memory");
    }
    memcpy(terminated, code, length);
    terminated[length] = 0;
    deadline = uptime_ms() + budget_ms;
    JSValue result = JS_Eval(ctx, terminated, length, name, JS_EVAL_TYPE_GLOBAL);
    deadline = 0;
    free(terminated);
    char *text;
    if (JS_IsException(result)) {
        *failed = true;
        text = js_engine_exception(ctx);
    } else {
        *failed = false;
        text = js_engine_describe(ctx, result);
    }
    JS_FreeValue(ctx, result);
    js_engine_run_jobs(ctx);
    return text;
}
