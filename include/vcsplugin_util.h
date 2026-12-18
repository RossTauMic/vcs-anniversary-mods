#pragma once
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef VCS_PLUGIN_PATH_MAX
#define VCS_PLUGIN_PATH_MAX MAX_PATH
#endif

#ifndef VCS_PLUGIN_LOG_MAX
#define VCS_PLUGIN_LOG_MAX 1024
#endif

typedef struct VCSPluginFiles {
    char dir[VCS_PLUGIN_PATH_MAX];
    char log_path[VCS_PLUGIN_PATH_MAX];
    char cfg_path[VCS_PLUGIN_PATH_MAX];
} VCSPluginFiles;

static inline int vcs_plugin_dir_from_address(const void *anchor, char *out, size_t out_size)
{
    if (!anchor || !out || out_size == 0) return 0;
    HMODULE hm = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)anchor, &hm) || !hm)
        return 0;
    DWORD n = GetModuleFileNameA(hm, out, (DWORD)out_size);
    if (n == 0 || (size_t)n >= out_size) return 0;
    char *slash = strrchr(out, '\\');
    char *fslash = strrchr(out, '/');
    if (fslash && (!slash || fslash > slash)) slash = fslash;
    if (slash) *slash = '\0';
    return 1;
}

static inline int vcs_plugin_path_join(char *out, size_t out_size, const char *dir, const char *name)
{
    if (!out || !out_size || !dir || !name) return 0;
    int n = snprintf(out, out_size, "%s\\%s", dir, name);
    return n > 0 && (size_t)n < out_size;
}

static inline int vcs_plugin_files_init(VCSPluginFiles *files, const void *anchor, const char *base_name)
{
    if (!files || !base_name || !base_name[0]) return 0;
    if (!vcs_plugin_dir_from_address(anchor, files->dir, sizeof(files->dir))) return 0;
    char name[VCS_PLUGIN_PATH_MAX];
    int n = snprintf(name, sizeof(name), "%s.log", base_name);
    if (n <= 0 || (size_t)n >= sizeof(name)) return 0;
    if (!vcs_plugin_path_join(files->log_path, sizeof(files->log_path), files->dir, name)) return 0;
    n = snprintf(name, sizeof(name), "%s.cfg", base_name);
    if (n <= 0 || (size_t)n >= sizeof(name)) return 0;
    if (!vcs_plugin_path_join(files->cfg_path, sizeof(files->cfg_path), files->dir, name)) return 0;
    return 1;
}

static inline void vcs_plugin_log(const char *log_path, const char *fmt, ...)
{
    if (!log_path || !log_path[0] || !fmt) return;
    char buf[VCS_PLUGIN_LOG_MAX];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof(buf) - 2) n = (int)sizeof(buf) - 2;
    buf[n++] = '\n';
    HANDLE h = CreateFileA(log_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    SetFilePointer(h, 0, NULL, FILE_END);
    DWORD written = 0;
    WriteFile(h, buf, (DWORD)n, &written, NULL);
    CloseHandle(h);
}

static inline char *vcs_cfg_get_string(const char *cfg_path, const char *section, const char *key,
                                       const char *default_value, char *out, size_t out_size)
{
    if (!out || out_size == 0) return out;
    out[0] = '\0';
    const char *def = default_value ? default_value : "";
    if (!cfg_path || !section || !key) {
        if (def[0]) {
            strncpy(out, def, out_size - 1);
            out[out_size - 1] = '\0';
        }
        return out;
    }
    DWORD n = GetPrivateProfileStringA(section, key, def, out, (DWORD)out_size, cfg_path);
    if ((size_t)n < out_size) out[n] = '\0';
    else out[out_size - 1] = '\0';
    return out;
}

static inline int vcs_cfg_get_int(const char *cfg_path, const char *section, const char *key,
                                  int default_value, int min_value, int max_value)
{
    char buf[64];
    vcs_cfg_get_string(cfg_path, section, key, "", buf, sizeof(buf));
    if (!buf[0]) return default_value;
    char *end = NULL;
    long v = strtol(buf, &end, 10);
    if (end == buf || v < min_value || v > max_value) return default_value;
    return (int)v;
}

static inline float vcs_cfg_get_float(const char *cfg_path, const char *section, const char *key,
                                      float default_value, float min_value, float max_value)
{
    char buf[64];
    vcs_cfg_get_string(cfg_path, section, key, "", buf, sizeof(buf));
    if (!buf[0]) return default_value;
    char *end = NULL;
    double v = strtod(buf, &end);
    if (end == buf || v < (double)min_value || v > (double)max_value) return default_value;
    return (float)v;
}

static inline int vcs_cfg_read_file(const char *path, char *out, size_t out_size)
{
    if (!path || !out || out_size == 0) return -1;
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return -1;
    DWORD n = 0;
    BOOL ok = ReadFile(h, out, (DWORD)(out_size - 1), &n, NULL);
    CloseHandle(h);
    if (!ok) return -1;
    if ((size_t)n >= out_size) n = (DWORD)(out_size - 1);
    out[n] = '\0';
    return (int)n;
}

static inline int vcs_cfg_write_file(const char *path, const char *data, size_t len)
{
    if (!path || (!data && len)) return 0;
    HANDLE h = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ,
                           NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD written = 0;
    BOOL ok = (len == 0) || WriteFile(h, data, (DWORD)len, &written, NULL);
    CloseHandle(h);
    return ok && written == (DWORD)len;
}
