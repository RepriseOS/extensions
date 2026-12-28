/* SPDX-License-Identifier: GPL-3.0-only */
/* OSOS 2.0.5 strings, and the file calls that import the settings file of earlier
 * versions. It is in /Reprise, which rv_file_open does not open by a disk name. */
#pragma once
#include <stdint.h>
#include "osos-2.0.5.h"

struct osos_native_string {
    uintptr_t *vtable;
    char *data;
};

struct osos_path {
    uint16_t volume;
    char text[258];
};

static inline void osos_native_string_init(struct osos_native_string *string)
{
    NativeString_InitEmpty((struct NativeString *)string);
}

static inline void osos_native_string_destroy(struct osos_native_string *string)
{
    NativeString_Destroy((struct NativeString *)string);
}

static inline const char *osos_native_string_data(struct osos_native_string *string)
{
    return NativeString_GetUtf8((struct NativeString *)string);
}

static inline void osos_native_string_assign_utf16(struct osos_native_string *string,
                                                   const uint16_t *text, int32_t units)
{
    NativeString_AssignUtf16((struct NativeString *)string, text, units);
}

static inline int osos_file_open(const struct osos_path *path, uint32_t mode,
                                 void **handle)
{
    return File_OpenLegacyPath((void *)path, FileFork_Data, mode, handle);
}

static inline int osos_file_read(void *handle, void *data, uint32_t bytes,
                                 uint32_t *read)
{
    return File_ReadLegacyHandle(handle, data, bytes, 0, read);
}

static inline void osos_file_close(void *handle)
{
    File_CloseLegacyHandle(handle);
}

static inline int osos_file_delete(const struct osos_path *path)
{
    return File_DeleteLegacyPath((void *)path);
}

static inline void osos_path_init(struct osos_path *path, const char *name)
{
    unsigned i = 0;
    path->volume = 0;
    for (; i < sizeof(path->text) - 1 && name[i]; i++)
        path->text[i] = name[i];
    path->text[i] = 0;
}
