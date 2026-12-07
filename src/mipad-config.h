#ifndef MIPAD_CONFIG_H
#define MIPAD_CONFIG_H

/* EnvironmentFile values are data: this module never evaluates shell syntax. */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define MIPAD_CONFIG_PATH_MAX 241
#define MIPAD_DEFAULT_FONT "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc"

typedef struct {
  char drm_device[MIPAD_CONFIG_PATH_MAX];
  char touch_device[MIPAD_CONFIG_PATH_MAX];
  char font[MIPAD_CONFIG_PATH_MAX];
  char state_dir[MIPAD_CONFIG_PATH_MAX];
  char runtime_dir[MIPAD_CONFIG_PATH_MAX];
  int enable_microphone;
  int enable_hardware_control;
  int enable_weather;
  int enable_control_fifo;
  double weather_latitude;
  double weather_longitude;
  int have_weather_coordinates;
} mipad_config_t;

typedef const char *(*mipad_env_lookup_fn)(const char *name, void *context);

static const char *mipad_config_getenv(const char *name, void *context) {
  (void)context;
  return getenv(name);
}

static int mipad_config_error(char *error, size_t size, const char *name,
                              const char *reason) {
  if (error && size) snprintf(error, size, "%s %s", name, reason);
  return -1;
}

/* No relative paths, empty components, dot segments, or shell metacharacters.
 * Restricting the spelling also makes diagnostics safe to copy into a terminal.
 * Symlinks and ownership of state/runtime directories are checked separately. */
static int mipad_config_path(char *out, size_t size, const char *value,
                             const char *name, int optional,
                             char *error, size_t error_size) {
  if (optional && !value[0]) { out[0] = '\0'; return 0; }
  size_t length = strlen(value);
  if (length < 2 || length >= size || value[0] != '/' || value[length - 1] == '/')
    return mipad_config_error(error, error_size, name, "must be an absolute non-root path without a trailing slash");
  const char *segment = value + 1;
  for (const char *p = segment; ; ++p) {
    unsigned char c = (unsigned char)*p;
    if (c && c != '/' && !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                           (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '+' || c == '.' || c == ':'))
      return mipad_config_error(error, error_size, name, "contains unsupported path characters");
    if (c == '/' || !c) {
      size_t n = (size_t)(p - segment);
      if (!n || (n == 1 && segment[0] == '.') ||
          (n == 2 && segment[0] == '.' && segment[1] == '.'))
        return mipad_config_error(error, error_size, name, "contains an empty or dot path segment");
      if (!c) break;
      segment = p + 1;
    }
  }
  memcpy(out, value, length + 1);
  return 0;
}

static int mipad_config_bool(int *out, const char *value, const char *name,
                             char *error, size_t size) {
  if (!strcmp(value, "0")) { *out = 0; return 0; }
  if (!strcmp(value, "1")) { *out = 1; return 0; }
  return mipad_config_error(error, size, name, "must be exactly 0 or 1");
}

static int mipad_config_coordinate(double *out, const char *value,
                                   double limit, const char *name,
                                   char *error, size_t size) {
  if (!value[0] || isspace((unsigned char)value[0]))
    return mipad_config_error(error, size, name, "must be a finite decimal coordinate");
  for (const char *p = value; *p; ++p)
    if (!((*p >= '0' && *p <= '9') || *p == '+' || *p == '-' || *p == '.' || *p == 'e' || *p == 'E'))
      return mipad_config_error(error, size, name, "must use decimal coordinate notation");
  char *end = NULL;
  errno = 0;
  double number = strtod(value, &end);
  if (errno || !end || *end || !isfinite(number) || number < -limit || number > limit)
    return mipad_config_error(error, size, name, "is outside the valid coordinate range");
  *out = number;
  return 0;
}

static int mipad_config_load(mipad_config_t *out, mipad_env_lookup_fn lookup,
                             void *context, char *error, size_t error_size) {
  mipad_config_t cfg = {0};
  if (!out || !lookup) return mipad_config_error(error, error_size, "config", "requires an output and environment lookup");
#define MP_PATH(field, key, fallback, optional) do { \
    const char *v = lookup(key, context); \
    if (mipad_config_path(cfg.field, sizeof cfg.field, v ? v : fallback, key, optional, error, error_size) < 0) return -1; \
  } while (0)
#define MP_BOOL(field, key) do { \
    const char *v = lookup(key, context); \
    if (mipad_config_bool(&cfg.field, v ? v : "0", key, error, error_size) < 0) return -1; \
  } while (0)
  MP_PATH(drm_device, "MIPAD_DRM_DEVICE", "/dev/dri/card0", 0);
  MP_PATH(touch_device, "MIPAD_TOUCH_DEVICE", "", 1);
  MP_PATH(font, "MIPAD_FONT", MIPAD_DEFAULT_FONT, 0);
  MP_PATH(state_dir, "MIPAD_STATE_DIR", "/var/lib/mipad2-dash", 0);
  MP_PATH(runtime_dir, "MIPAD_RUNTIME_DIR", "/run/mipad2-dash", 0);
  if (strncmp(cfg.drm_device, "/dev/dri/", 9))
    return mipad_config_error(error, error_size, "MIPAD_DRM_DEVICE", "must be under /dev/dri");
  if (cfg.touch_device[0] && strncmp(cfg.touch_device, "/dev/input/", 11))
    return mipad_config_error(error, error_size, "MIPAD_TOUCH_DEVICE", "must be under /dev/input");
  const char *reserved[] = {"/", "/tmp", "/var", "/run", "/var/lib", "/home", "/root", "/etc", "/usr"};
  for (size_t i = 0; i < sizeof reserved / sizeof reserved[0]; ++i) {
    if (!strcmp(cfg.state_dir, reserved[i]) || !strcmp(cfg.runtime_dir, reserved[i]))
      return mipad_config_error(error, error_size, "state/runtime directory", "must be a dedicated private application directory");
  }
  if (!strcmp(cfg.state_dir, cfg.runtime_dir))
    return mipad_config_error(error, error_size, "MIPAD_RUNTIME_DIR", "must differ from MIPAD_STATE_DIR");
  MP_BOOL(enable_microphone, "MIPAD_ENABLE_MICROPHONE");
  MP_BOOL(enable_hardware_control, "MIPAD_ENABLE_HARDWARE_CONTROL");
  MP_BOOL(enable_weather, "MIPAD_ENABLE_WEATHER");
  MP_BOOL(enable_control_fifo, "MIPAD_ENABLE_CONTROL_FIFO");
#undef MP_PATH
#undef MP_BOOL
  const char *lat = lookup("MIPAD_WEATHER_LATITUDE", context);
  const char *lon = lookup("MIPAD_WEATHER_LONGITUDE", context);
  int have_lat = lat && lat[0];
  int have_lon = lon && lon[0];
  if (have_lat != have_lon || (cfg.enable_weather && !have_lat))
    return mipad_config_error(error, error_size, "weather", "requires both MIPAD_WEATHER_LATITUDE and MIPAD_WEATHER_LONGITUDE");
  if (have_lat) {
    if (mipad_config_coordinate(&cfg.weather_latitude, lat, 90.0, "MIPAD_WEATHER_LATITUDE", error, error_size) < 0 ||
        mipad_config_coordinate(&cfg.weather_longitude, lon, 180.0, "MIPAD_WEATHER_LONGITUDE", error, error_size) < 0) return -1;
    cfg.have_weather_coordinates = 1;
  }
  *out = cfg; /* Failed validation never partially changes the caller's config. */
  if (error && error_size) error[0] = '\0';
  return 0;
}

/* Open every directory component without following symlinks. Ancestors may be
 * owned by root or this process's effective user, and must not be writable by
 * other users except for a root-owned sticky temporary-directory ancestor.
 * The final directory must be private (0700) and owned by the effective user.
 * This function never creates, chmods, chowns, or deletes a directory. */
static int mipad_open_private_dir(const char *path) {
  char checked[MIPAD_CONFIG_PATH_MAX];
  if (mipad_config_path(checked, sizeof checked, path, "directory", 0, NULL, 0) < 0) {
    errno = EINVAL;
    return -1;
  }
  int fd = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) return -1;
  char *part = checked + 1;
  while (*part) {
    char *slash = strchr(part, '/');
    if (slash) *slash = '\0';
    int next = openat(fd, part, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    close(fd);
    if (next < 0) return -1;
    struct stat st;
    if (fstat(next, &st) < 0) { int saved = errno; close(next); errno = saved; return -1; }
    int final = !slash;
    int unsafe = st.st_uid != geteuid() && st.st_uid != 0;
    if (final) unsafe = st.st_uid != geteuid() || (st.st_mode & 07777) != 0700;
    else if ((st.st_mode & 0022) && !(st.st_uid == 0 && (st.st_mode & 01000))) unsafe = 1;
    if (unsafe) { close(next); errno = EPERM; return -1; }
    fd = next;
    if (final) break;
    part = slash + 1;
  }
  return fd;
}

/* The caller must pass a descriptor returned by mipad_open_private_dir().
 * Reuse a private FIFO after a restart; never unlink an unexpected path. */
static int mipad_open_control_fifo(int directory_fd) {
  struct stat st;
  if (mkfifoat(directory_fd, "control", 0600) < 0 && errno != EEXIST) return -1;
  if (fstatat(directory_fd, "control", &st, AT_SYMLINK_NOFOLLOW) < 0) return -1;
  if (!S_ISFIFO(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 07777) != 0600) {
    errno = EPERM;
    return -1;
  }
  int fd = openat(directory_fd, "control", O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0) return -1;
  struct stat opened;
  if (fstat(fd, &opened) < 0 || opened.st_dev != st.st_dev || opened.st_ino != st.st_ino ||
      !S_ISFIFO(opened.st_mode) || opened.st_uid != geteuid() || (opened.st_mode & 07777) != 0600) {
    close(fd);
    errno = EPERM;
    return -1;
  }
  return fd;
}

#endif /* MIPAD_CONFIG_H */
