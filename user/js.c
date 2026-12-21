#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flint.h"
#include "jsengine.h"

static void print_line(void *context, const char *text)
{
    (void)context;
    printf("%s\n", text);
}

static char *read_whole(const char *path, size_t *length)
{
    FILE *file = fopen(path, "r");
    if (!file)
        return 0;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    char *data = malloc((size_t)size + 1);
    if (data) {
        fread(data, 1, (size_t)size, file);
        data[size] = 0;
        *length = (size_t)size;
    }
    fclose(file);
    return data;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        puts("usage: js <code>   or   js file.js");
        puts("example: js \"[1,2,3].map(x => x * 2)\"");
        return 1;
    }
    size_t length = 0;
    char *code = 0;
    const char *name = "<terminal>";
    size_t arg_length = strlen(argv[1]);
    if (argc == 2 && arg_length > 3 && !strcmp(argv[1] + arg_length - 3, ".js")) {
        code = read_whole(argv[1], &length);
        name = argv[1];
        if (!code) {
            printf("js: cannot open %s\n", argv[1]);
            return 1;
        }
    } else {
        for (int i = 1; i < argc; i++)
            length += strlen(argv[i]) + 1;
        code = calloc(length + 1, 1);
        for (int i = 1; i < argc; i++) {
            if (i > 1)
                strcat(code, " ");
            strcat(code, argv[i]);
        }
        length = strlen(code);
    }
    JSContext *ctx = js_engine_new(print_line, 0);
    if (!ctx) {
        puts("js: cannot start the engine");
        return 1;
    }
    bool failed;
    char *result = js_engine_eval(ctx, code, length, name, &failed);
    if (failed)
        printf("\x1b[91m%s\x1b[0m\n", result ? result : "error");
    else if (result && strcmp(result, "undefined"))
        printf("\x1b[93m%s\x1b[0m\n", result);
    free(result);
    free(code);
    js_engine_free(ctx);
    return failed ? 1 : 0;
}
