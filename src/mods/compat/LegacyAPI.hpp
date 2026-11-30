#ifndef BLACK_MOD_H
#define BLACK_MOD_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
#define BLACK_MOD_ABI 1u
typedef struct X86Context X86Context;
typedef void (*BlackGuestFn)(X86Context *cpu, uint8_t *guest_base);
typedef struct BlackSymbol {
    const char *name;
    uint32_t guest_address;
    uint32_t is_function;
} BlackSymbol;

typedef struct BlackModApi {
    uint32_t abi, size;
    const char *image_sha1;
    const BlackSymbol *symbols;
    size_t symbol_count;
    const BlackSymbol *(*find_symbol)(const char *name);
    const char *(*loaded_version)(const char *uuid);
    BlackGuestFn (*resolve_function)(uint32_t address);
    int (*read_guest)(uint32_t address, void *out, size_t size);
    /* Init only. expected may be NULL for an unconditional data patch. */
    int (*patch_guest)(uint32_t address, const void *expected, const void *bytes, size_t size);
    /* Init only. Call *original with the same arguments to continue the game function. */
    int (*hook)(uint32_t function_address, BlackGuestFn replacement, BlackGuestFn *original);
} BlackModApi;

/* UTF-8 absolute mod directory. Return nonzero to accept initialization.
   API, directory and symbol pointers remain valid for the loaded mod's lifetime. */
#ifdef BLACK_MOD_HOST
#define BLACK_MOD_EXPORT
#else
#define BLACK_MOD_EXPORT __declspec(dllexport)
#endif
BLACK_MOD_EXPORT int BlackModInit(const BlackModApi *api, const char *mod_directory);

#ifdef __cplusplus
}
#endif
#endif
