/*
 * Static Gizlet OS entry point for LevelUP (R36S / RK3326).
 *
 * Gizlet's store requires the package entry to be an ELF executable. A dynamic
 * ELF entry is started through gizlet-run, whose `--library-path "$runtime/lib"`
 * overrides LD_LIBRARY_PATH and hides the app's own libraries. This tiny static
 * launcher is therefore the ELF entry: it builds the full library search path
 * (app lib + ffmpeg-fallback + active Gizlet Runtime 1), sets up GStreamer's
 * plugin/registry environment, and execs the runtime loader directly.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int path_exists(const char *path)
{
    struct stat st;
    return path && path[0] && stat(path, &st) == 0;
}

static int file_exists(const char *path)
{
    struct stat st;
    return path && path[0] && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static const char *find_runtime(void)
{
    static const char *candidates[] = {
        "/run/gizlet-ota-runtime",
        "/data/device/runtime/1-current",
        "/data/device/runtime/1",
        NULL,
    };
    const char *env = getenv("GIZLET_RUNTIME_1");
    if (env && env[0]) {
        char loader[PATH_MAX];
        snprintf(loader, sizeof(loader), "%s/lib/ld-linux-aarch64.so.1", env);
        if (file_exists(loader)) {
            return env;
        }
    }
    for (int i = 0; candidates[i] != NULL; ++i) {
        char loader[PATH_MAX];
        snprintf(loader, sizeof(loader), "%s/lib/ld-linux-aarch64.so.1", candidates[i]);
        if (file_exists(loader)) {
            return candidates[i];
        }
    }
    return NULL;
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

    /* self = <app>/bin/levelup-launcher; root = <app> */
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
    if (!file_exists(target)) {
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
    if (!getenv("GIZLET_APP_DIR") || !getenv("GIZLET_APP_DIR")[0]) {
        setenv("GIZLET_APP_DIR", app_root, 1);
    }

    char plugins[PATH_MAX];
    snprintf(plugins, sizeof(plugins), "%s/lib/gstreamer-1.0", runtime);
    if (path_exists(plugins) && (!getenv("GST_PLUGIN_PATH") || !getenv("GST_PLUGIN_PATH")[0])) {
        setenv("GST_PLUGIN_PATH", plugins, 1);
    }

    char scanner[PATH_MAX];
    snprintf(scanner, sizeof(scanner), "%s/libexec/gstreamer-1.0/gst-plugin-scanner", runtime);
    if (file_exists(scanner) && (!getenv("GST_PLUGIN_SCANNER") || !getenv("GST_PLUGIN_SCANNER")[0])) {
        setenv("GST_PLUGIN_SCANNER", scanner, 1);
    }

    if (!getenv("GST_REGISTRY") || !getenv("GST_REGISTRY")[0]) {
        const char *save = getenv("GIZLET_SAVE_DIR");
        const char *cache = getenv("XDG_CACHE_HOME");
        char registry[PATH_MAX];
        if (cache && cache[0]) {
            snprintf(registry, sizeof(registry), "%s/levelup-gstreamer", cache);
        } else if (save && save[0]) {
            snprintf(registry, sizeof(registry), "%s/gstreamer-cache", save);
        } else {
            snprintf(registry, sizeof(registry), "/tmp/levelup-gstreamer-cache");
        }
        mkdir(registry, 0775);
        char registry_file[PATH_MAX];
        snprintf(registry_file, sizeof(registry_file), "%s/registry-1.0.bin", registry);
        setenv("GST_REGISTRY", registry_file, 1);
        setenv("GST_REGISTRY_1_0", registry_file, 1);
    }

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
