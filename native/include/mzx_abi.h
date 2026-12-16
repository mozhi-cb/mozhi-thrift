#ifndef MOZHI_THRIFT_MZX_ABI_H
#define MOZHI_THRIFT_MZX_ABI_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MZX_ABI_VERSION 1

typedef enum {
    MZ_VALUE_NULL = 0,
    MZ_VALUE_INT,
    MZ_VALUE_FLOAT,
    MZ_VALUE_STRING,
    MZ_VALUE_BOOL,
    MZ_VALUE_ARRAY,
    MZ_VALUE_MAP,
    MZ_VALUE_ERROR,
    MZ_VALUE_CALLBACK = 8
} mz_type;

typedef struct mz_value mz_value;

struct mz_value {
    mz_type type;
    union {
        long long i;
        double f;
        int b;
        struct { const char* ptr; size_t len; } s;
        struct { mz_value** items; size_t count; } a;
        struct { const char** keys; mz_value** values; size_t count; } m;
        struct { const char* message; } e;
    } as;
};

typedef struct {
    const char* name;
    int arity;
    mz_value* (*fn)(const mz_value* args, size_t argc);
} mz_export;

typedef struct {
    const char* name;
    const char* version;
    int abi;
    size_t export_count;
    const mz_export* exports;
} mz_module_desc;

const mz_module_desc* mz_module_init(void);
void mz_value_free(mz_value* value);
void mz_module_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
