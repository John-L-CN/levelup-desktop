/*
 * Static Gizlet OS entry point for LevelUP (R36S / RK3326).
 *
 * Gizlet's store requires the package entry to be an ELF executable. A dynamic
 * ELF entry is started through gizlet-run, whose `--library-path "$runtime/lib"`
 * overrides LD_LIBRARY_PATH and hides the app's own libraries. This tiny static
 * launcher is therefore the ELF entry: it builds the full library search path
 * (app lib + ffmpeg-fallback + active Gizlet Runtime 1), sets up the same
 * graphics/audio/GStreamer environment as gizlet-run, and execs the runtime
 * loader directly.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static bool is_dir(const char *path)
{
    struct stat st;
    return path && path[0] && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool is_file(const char *path)
{
    struct stat st;
    return path && path[0] && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool is_writable_dir(const char *path)
{
    return is_dir(path) && access(path, W_OK) == 0;
}

static void mkdir_p(const char *path)
{
    char buf[PATH_MAX];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(buf)) {
        return;
    }
    memcpy(buf, path, len + 1);
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(buf, 0755);
            *p = '/';
        }
    }
    (void)mkdir(buf, 0755);
}

static void set_joined(const char *var, const char *a, const char *b)
{
    char buf[PATH_MAX * 2 + 64];
    int n = snprintf(buf, sizeof(buf), "%s%s", a, b);
    if (n >= 0 && (size_t)n < sizeof(buf)) {
        setenv(var, buf, 1);
    }
}

static void set_if_empty(const char *var, const char *value)
{
    const char *current = getenv(var);
    if (current == NULL || current[0] == '\0') {
        setenv(var, value, 1);
    }
}

static bool valid_id_char(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
}

static void compute_runtime_id(const char *runtime, char out[256])
{
    static const char *const id_files[] = {"runtime-id", "release-tag"};
    for (size_t i = 0; i < sizeof(id_files) / sizeof(id_files[0]); i++) {
        char path[PATH_MAX + 32];
        int n = snprintf(path, sizeof(path), "%s/%s", runtime, id_files[i]);
        if (n > 0 && (size_t)n < sizeof(path)) {
            FILE *f = fopen(path, "r");
            if (f) {
                char line[256];
                if (fgets(line, sizeof(line), f)) {
                    size_t len = strlen(line);
                    bool complete = len < sizeof(line) - 1 || line[len - 1] == '\n';
                    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
                        line[--len] = '\0';
                    }
                    bool valid = complete && len > 0 && line[0] != '.';
                    for (size_t j = 0; valid && j < len; j++) {
                        if (!valid_id_char((unsigned char)line[j])) {
                            valid = false;
                        }
                    }
                    fclose(f);
                    if (valid) {
                        snprintf(out, 256, "%s", line);
                        return;
                    }
                } else {
                    fclose(f);
                }
            }
        }
    }
    const char *base = strrchr(runtime, '/');
    base = base ? base + 1 : runtime;
    while (*base == '.') {
        base++;
    }
    bool valid = *base != '\0';
    for (const char *p = base; valid && *p; p++) {
        if (!valid_id_char((unsigned char)*p)) {
            valid = false;
        }
    }
    snprintf(out, 256, "%s", valid ? base : "default");
}

static const char *find_runtime(void)
{
    static const char *candidates[] = {
        "/run/gizlet-ota-runtime",
        "/data/device/runtime/1-current",
        "/data/device/runtime/1",
        NULL,
    };
    const char *env_names[] = {"GIZLET_RUNNING_RUNTIME", "GIZLET_RUNTIME_1", NULL};
    for (int i = 0; env_names[i] != NULL; ++i) {
        const char *env = getenv(env_names[i]);
        if (env && env[0]) {
            char loader[PATH_MAX];
            snprintf(loader, sizeof(loader), "%s/lib/ld-linux-aarch64.so.1", env);
            if (is_file(loader)) {
                return env;
            }
        }
    }
    for (int i = 0; candidates[i] != NULL; ++i) {
        char loader[PATH_MAX];
        snprintf(loader, sizeof(loader), "%s/lib/ld-linux-aarch64.so.1", candidates[i]);
        if (is_file(loader)) {
            return candidates[i];
        }
    }
    return NULL;
}

static bool runtime_dir_ok(const char *path)
{
    struct stat st;
    return path && path[0] && stat(path, &st) == 0 && S_ISDIR(st.st_mode) &&
           st.st_uid == getuid();
}

static void setup_runtime_environment(const char *runtime)
{
    char path[PATH_MAX * 2 + 128];

    /* Keep the selected runtime visible to child processes and to the app's
     * own GStreamer helper (it only falls back to /data/device/runtime/1). */
    setenv("GIZLET_RUNNING_RUNTIME", runtime, 1);
    setenv("GIZLET_RUNTIME_1", runtime, 1);

    snprintf(path, sizeof(path), "%s/share/fonts", runtime);
    if (is_dir(path)) {
        setenv("GIZLET_FONT_DIR", path, 1);
    }

    set_joined("__EGL_VENDOR_LIBRARY_DIRS", runtime, "/share/glvnd/egl_vendor.d");
    set_joined("LIBGL_DRIVERS_PATH", runtime, "/lib/dri");
    set_joined("GBM_BACKENDS_PATH", runtime, "/lib/gbm");
    snprintf(path, sizeof(path), "%s/share/drirc.d", runtime);
    if (is_dir(path)) {
        setenv("DRIRC_CONFIGDIR", path, 1);
    }

    const char *vk = getenv("VK_DRIVER_FILES");
    if (vk == NULL || vk[0] == '\0') {
        snprintf(path, sizeof(path),
                 "%s/share/vulkan/icd.d/panfrost_icd.json:%s/share/vulkan/icd.d/lvp_icd.json",
                 runtime, runtime);
        setenv("VK_DRIVER_FILES", path, 1);
    }

    snprintf(path, sizeof(path), "%s/lib/ossl-modules", runtime);
    if (is_dir(path)) {
        setenv("OPENSSL_MODULES", path, 1);
    }

    set_joined("ALSA_CONFIG_DIR", runtime, "/share/alsa");
    set_joined("ALSA_CONFIG_PATH", runtime, "/share/alsa/alsa.conf");

    /* HOME is normally /home (the profile home set by the Gizlet launcher), so
     * only fill in missing XDG roots here instead of moving the app's config. */
    set_if_empty("HOME", "/home");
    const char *home = getenv("HOME");
    char xdg[PATH_MAX];
    snprintf(xdg, sizeof(xdg), "%s/.config", home);
    set_if_empty("XDG_CONFIG_HOME", xdg);
    snprintf(xdg, sizeof(xdg), "%s/.local/share", home);
    set_if_empty("XDG_DATA_HOME", xdg);

    char cache_home[PATH_MAX];
    const char *xdg_cache = getenv("XDG_CACHE_HOME");
    if (xdg_cache && xdg_cache[0]) {
        snprintf(cache_home, sizeof(cache_home), "%s", xdg_cache);
    } else if (is_writable_dir("/data/device/cache") || is_writable_dir("/data/device")) {
        snprintf(cache_home, sizeof(cache_home), "/data/device/cache");
    } else if (is_writable_dir("/data/cache") || is_writable_dir("/data")) {
        snprintf(cache_home, sizeof(cache_home), "/data/cache");
    } else {
        const char *tmpdir = getenv("TMPDIR");
        if (!tmpdir || !tmpdir[0]) {
            tmpdir = "/tmp";
        }
        snprintf(cache_home, sizeof(cache_home), "%s/gizlet-cache", tmpdir);
    }
    mkdir_p(cache_home);
    setenv("XDG_CACHE_HOME", cache_home, 1);

    snprintf(path, sizeof(path), "%s/mesa", cache_home);
    set_if_empty("MESA_SHADER_CACHE_DIR", path);
    mkdir_p(getenv("MESA_SHADER_CACHE_DIR"));

    /* SDL/EGL need a per-user runtime dir. The app runs as its own UID, while
     * an inherited /run/user/<root> or unset value makes Mesa complain and
     * fall back to a path that does not exist. */
    const char *runtime_dir = getenv("XDG_RUNTIME_DIR");
    if (!runtime_dir_ok(runtime_dir)) {
        const char *save = getenv("GIZLET_SAVE_DIR");
        if (save && save[0]) {
            snprintf(path, sizeof(path), "%s/.runtime", save);
        } else {
            snprintf(path, sizeof(path), "/tmp/levelup-runtime-%u", (unsigned)getuid());
        }
        if (!runtime_dir_ok(path)) {
            mkdir_p(path);
            (void)chmod(path, 0700);
        }
        if (runtime_dir_ok(path)) {
            setenv("XDG_RUNTIME_DIR", path, 1);
        }
    }

    char runtime_id[256];
    compute_runtime_id(runtime, runtime_id);
    char gst_dir[PATH_MAX];
    snprintf(gst_dir, sizeof(gst_dir), "%s/gstreamer-1.0", cache_home);
    mkdir_p(gst_dir);
    snprintf(path, sizeof(path), "%s/registry-%s.bin", gst_dir, runtime_id);
    setenv("GST_REGISTRY_1_0", path, 1);
    setenv("GST_REGISTRY", path, 1);
    set_joined("GST_PLUGIN_SYSTEM_PATH_1_0", runtime, "/lib/gstreamer-1.0");
    setenv("GST_REGISTRY_FORK", "no", 1);
    set_joined("GIO_MODULE_DIR", runtime, "/lib/gio/modules");

    snprintf(path, sizeof(path), "%s/libexec/gstreamer-1.0/gst-plugin-scanner", runtime);
    if (is_file(path)) {
        setenv("GST_PLUGIN_SCANNER", path, 1);
    }

    /* Runtime 1 can ship a newer PipeWire than the base system. The client
     * library loads its context modules, SPA plugins and configuration from
     * compiled-in system paths, so without these the app mixes the runtime's
     * libpipewire with the base's modules and its SDL/ALSA audio path dies
     * with SIGBUS (Gizlet OS 0.29.1, Runtime 1.6.12 vs base 1.4.2). */
    snprintf(path, sizeof(path), "%s/lib/pipewire-0.3", runtime);
    if (is_dir(path)) {
        setenv("PIPEWIRE_MODULE_DIR", path, 1);
    }
    snprintf(path, sizeof(path), "%s/lib/spa-0.2", runtime);
    if (is_dir(path)) {
        setenv("SPA_PLUGIN_DIR", path, 1);
    }
    snprintf(path, sizeof(path), "%s/share/pipewire", runtime);
    if (is_dir(path)) {
        setenv("PIPEWIRE_CONFIG_DIR", path, 1);
    }
    if (is_file("/run/pipewire/pipewire-0")) {
        setenv("PIPEWIRE_RUNTIME_DIR", "/run/pipewire", 1);
    }
}

int main(int argc, char **argv)
{
    char self[PATH_MAX];
    const ssize_t self_len = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (self_len <= 0) {
        fprintf(stderr, "LevelUP launcher: cannot resolve /proc/self/exe: %s\n", strerror(errno));
        return 127;
    }
    self[self_len] = '\0';

    /* self = <app>/bin/launcher; root = <app> */
    char *slash = strrchr(self, '/');
    if (!slash) {
        fprintf(stderr, "LevelUP launcher: invalid executable path\n");
        return 127;
    }
    *slash = '\0';
    slash = strrchr(self, '/');
    if (!slash) {
        fprintf(stderr, "LevelUP launcher: invalid package layout\n");
        return 127;
    }
    *slash = '\0';
    const char *app_root = self;

    char target[PATH_MAX];
    snprintf(target, sizeof(target), "%s/bin/levelup", app_root);
    if (!is_file(target)) {
        fprintf(stderr, "LevelUP launcher: missing %s\n", target);
        return 127;
    }

    const char *runtime = find_runtime();
    if (!runtime) {
        fprintf(stderr, "LevelUP launcher: Gizlet Runtime 1 loader not found\n");
        return 127;
    }

    char loader[PATH_MAX];
    snprintf(loader, sizeof(loader), "%s/lib/ld-linux-aarch64.so.1", runtime);

    char library_path[3 * PATH_MAX];
    snprintf(library_path, sizeof(library_path), "%s/lib:%s/lib/ffmpeg-fallback:%s/lib",
             app_root, app_root, runtime);

    setenv("LD_LIBRARY_PATH", library_path, 1);
    set_if_empty("GIZLET_APP_DIR", app_root);
    setup_runtime_environment(runtime);

    /* loader --library-path <path> <levelup> [original args...] */
    const int extra = 4;
    char **exec_argv = calloc((size_t)argc + extra + 1, sizeof(char *));
    if (!exec_argv) {
        fprintf(stderr, "LevelUP launcher: out of memory\n");
        return 127;
    }
    int out = 0;
    exec_argv[out++] = loader;
    exec_argv[out++] = "--library-path";
    exec_argv[out++] = library_path;
    exec_argv[out++] = target;
    for (int i = 1; i < argc; ++i) {
        exec_argv[out++] = argv[i];
    }
    exec_argv[out] = NULL;

    execv(loader, exec_argv);
    fprintf(stderr, "LevelUP launcher: exec %s failed: %s\n", loader, strerror(errno));
    return 127;
}
