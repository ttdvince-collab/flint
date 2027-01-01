#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "quickjs.h"

typedef void (*js_log_function)(void *context, const char *text);

JSContext *js_engine_new(js_log_function log, void *log_context);
void js_engine_free(JSContext *ctx);
char *js_engine_eval(JSContext *ctx, const char *code, size_t length, const char *name, bool *failed);
void js_engine_run_jobs(JSContext *ctx);
JSValue js_engine_call(JSContext *ctx, JSValueConst function, int argc, JSValueConst *argv);
char *js_engine_describe(JSContext *ctx, JSValueConst value);
char *js_engine_exception(JSContext *ctx);
void js_engine_set_budget(unsigned ms);
void js_engine_refresh_budget(void);
char *js_engine_eval_module(JSContext *ctx, const char *code, size_t length, const char *name, const char *url,
                            bool *failed);
