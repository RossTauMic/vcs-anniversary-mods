#pragma once
#include <stdint.h>
#include <stddef.h>
#include <windows.h>
#include "vcsmemory.h"
#include "vcsplugin_util.h"
#include "vcsscripting.h"

#define VCSPLUGIN_API_VERSION 3

typedef struct VCSPLUGIN_Context {
    uint32_t api_version;
    uint32_t struct_size;
    uintptr_t base;          /* image base of gta_vcs.exe */
    size_t image_size;       /* PE SizeOfImage */
    HMODULE module;          /* HMODULE of gta_vcs.exe */
    uint32_t file_version_ms;/* VS_FIXEDFILEINFO dwFileVersionMS, 0 if absent */
    uint32_t file_version_ls;/* VS_FIXEDFILEINFO dwFileVersionLS, 0 if absent */
    uint64_t binary_hash;    /* FNV-1a 64 of gta_vcs.exe on disk */
    uint32_t mods_loaded;    /* plugins loaded successfully */
    uint32_t mods_total;     /* valid plugin DLLs found in plugins/ */
} VCSPLUGIN_Context;
