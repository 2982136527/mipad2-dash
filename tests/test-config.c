#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#include "../src/mipad-config.h"
#include <assert.h>
#include <stdio.h>

typedef struct { const char *key; const char *value; } entry_t;
static const char *lookup(const char *key, void *context) {
  const entry_t *entries = context;
  if (!entries) return NULL;
  for (size_t i = 0; entries[i].key; ++i)
    if (!strcmp(entries[i].key, key)) return entries[i].value;
  return NULL;
}

static void good(const entry_t *entries, mipad_config_t *cfg) {
  char error[192];
  assert(mipad_config_load(cfg, lookup, (void *)entries, error, sizeof error) == 0);
  assert(error[0] == '\0');
}
static void bad(const entry_t *entries) {
  char error[192];
  mipad_config_t cfg, before;
  memset(&cfg, 0x5a, sizeof cfg);
  before = cfg;
  assert(mipad_config_load(&cfg, lookup, (void *)entries, error, sizeof error) < 0);
  assert(error[0]);
  assert(!memcmp(&before, &cfg, sizeof cfg));
}
static void test_defaults(void) {
  mipad_config_t cfg;
  good(NULL, &cfg);
  assert(!strcmp(cfg.drm_device, "/dev/dri/card0"));
  assert(!cfg.touch_device[0]);
  assert(!strcmp(cfg.font, MIPAD_DEFAULT_FONT));
  assert(!strcmp(cfg.state_dir, "/var/lib/mipad2-dash"));
  assert(!strcmp(cfg.runtime_dir, "/run/mipad2-dash"));
  assert(!cfg.enable_microphone && !cfg.enable_hardware_control &&
         !cfg.enable_weather && !cfg.enable_control_fifo && !cfg.have_weather_coordinates);
  assert(cfg.weather_latitude == 0 && cfg.weather_longitude == 0);
  /* No undocumented environment switch re-enables unsupported integrations. */
  const entry_t unsupported[] = {
    {"MIPAD_ENABLE_REMOTE", "1"}, {"MIPAD_ENABLE_WIFI", "1"},
    {"MIPAD_ENABLE_MUSIC", "1"}, {"MIPAD_ENABLE_VIDEO", "1"}, {NULL, NULL}
  };
  good(unsupported, &cfg);
  assert(!cfg.enable_microphone && !cfg.enable_hardware_control && !cfg.enable_weather);
  assert(mipad_config_getenv("MIPAD_TEST_ENV_DOES_NOT_EXIST", NULL) == NULL);
}
static void test_booleans(void) {
  const char *keys[] = {"MIPAD_ENABLE_MICROPHONE", "MIPAD_ENABLE_HARDWARE_CONTROL",
                        "MIPAD_ENABLE_WEATHER", "MIPAD_ENABLE_CONTROL_FIFO"};
  const char *invalid[] = {"", "true", "yes", "2", "-1", " 1", "1 ", "1;touch /tmp/no"};
  for (size_t k = 0; k < sizeof keys / sizeof keys[0]; ++k) {
    for (size_t v = 0; v < sizeof invalid / sizeof invalid[0]; ++v) {
      const entry_t e[] = {{keys[k], invalid[v]}, {NULL, NULL}};
      bad(e);
    }
    const entry_t e[] = {{keys[k], "0"}, {NULL, NULL}};
    mipad_config_t cfg;
    good(e, &cfg);
  }
  const entry_t enabled[] = {{"MIPAD_ENABLE_MICROPHONE", "1"},
    {"MIPAD_ENABLE_HARDWARE_CONTROL", "1"}, {"MIPAD_ENABLE_CONTROL_FIFO", "1"}, {NULL, NULL}};
  mipad_config_t cfg;
  good(enabled, &cfg);
  assert(cfg.enable_microphone && cfg.enable_hardware_control && cfg.enable_control_fifo);
}
static void test_paths(void) {
  const char *keys[] = {"MIPAD_DRM_DEVICE", "MIPAD_FONT", "MIPAD_STATE_DIR", "MIPAD_RUNTIME_DIR"};
  const char *invalid[] = {"", "relative", "/", "/tmp/", "/tmp//bad", "/tmp/./bad",
                           "/tmp/../bad", "/tmp/a\nb", "/tmp/a b", "/tmp/a'", "/tmp/$(bad)"};
  for (size_t k = 0; k < sizeof keys / sizeof keys[0]; ++k)
    for (size_t v = 0; v < sizeof invalid / sizeof invalid[0]; ++v) {
      const entry_t e[] = {{keys[k], invalid[v]}, {NULL, NULL}};
      bad(e);
    }
  char too_long[MIPAD_CONFIG_PATH_MAX + 1];
  memset(too_long, 'a', sizeof too_long - 1); too_long[0] = '/'; too_long[sizeof too_long - 1] = '\0';
  const entry_t length[] = {{"MIPAD_STATE_DIR", too_long}, {NULL, NULL}};
  bad(length);
  const entry_t wrong_drm[] = {{"MIPAD_DRM_DEVICE", "/dev/zero"}, {NULL, NULL}};
  const entry_t wrong_touch[] = {{"MIPAD_TOUCH_DEVICE", "/etc/passwd"}, {NULL, NULL}};
  const entry_t same[] = {{"MIPAD_RUNTIME_DIR", "/var/lib/mipad2-dash"}, {NULL, NULL}};
  bad(wrong_drm); bad(wrong_touch); bad(same);
  const entry_t valid[] = {{"MIPAD_DRM_DEVICE", "/dev/dri/card1"},
    {"MIPAD_TOUCH_DEVICE", "/dev/input/by-path/platform-test-event"},
    {"MIPAD_FONT", "/usr/share/fonts/test.ttf"}, {"MIPAD_STATE_DIR", "/var/lib/test-dash"},
    {"MIPAD_RUNTIME_DIR", "/run/test-dash"}, {NULL, NULL}};
  mipad_config_t cfg;
  good(valid, &cfg);
  assert(!strcmp(cfg.drm_device, "/dev/dri/card1"));
  assert(cfg.touch_device[0]);
}
static void test_coordinates(void) {
  const entry_t missing[] = {{"MIPAD_ENABLE_WEATHER", "1"}, {NULL, NULL}};
  const entry_t one[] = {{"MIPAD_WEATHER_LATITUDE", "0"}, {NULL, NULL}};
  bad(missing); bad(one);
  const char *invalid[] = {"NaN", "inf", "-inf", "1e9999", "90.1", "-90.1", "1;bad", " 1", "1 ", "x"};
  for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
    const entry_t e[] = {{"MIPAD_ENABLE_WEATHER", "1"}, {"MIPAD_WEATHER_LATITUDE", invalid[i]},
      {"MIPAD_WEATHER_LONGITUDE", "0"}, {NULL, NULL}};
    bad(e);
  }
  const entry_t invalid_lon[] = {{"MIPAD_WEATHER_LATITUDE", "0"}, {"MIPAD_WEATHER_LONGITUDE", "180.1"}, {NULL, NULL}};
  bad(invalid_lon);
  const entry_t zero[] = {{"MIPAD_ENABLE_WEATHER", "1"}, {"MIPAD_WEATHER_LATITUDE", "0"},
    {"MIPAD_WEATHER_LONGITUDE", "0"}, {NULL, NULL}};
  mipad_config_t cfg;
  good(zero, &cfg);
  assert(cfg.enable_weather && cfg.have_weather_coordinates && cfg.weather_latitude == 0 && cfg.weather_longitude == 0);
  const entry_t edge[] = {{"MIPAD_WEATHER_LATITUDE", "-90"}, {"MIPAD_WEATHER_LONGITUDE", "180"}, {NULL, NULL}};
  good(edge, &cfg);
  assert(!cfg.enable_weather && cfg.have_weather_coordinates);
}
static void test_private_directories_and_fifo(void) {
#ifdef __APPLE__
  char path[] = "/private/tmp/mipad-config.XXXXXX";
#else
  char path[] = "/tmp/mipad-config.XXXXXX";
#endif
  assert(mkdtemp(path));
  assert(chmod(path, 0700) == 0);
  int dir = mipad_open_private_dir(path);
  assert(dir >= 0);
  int fifo = mipad_open_control_fifo(dir);
  assert(fifo >= 0);
  struct stat st;
  assert(fstat(fifo, &st) == 0 && S_ISFIFO(st.st_mode) && (st.st_mode & 0777) == 0600);
  close(fifo);
  fifo = mipad_open_control_fifo(dir); /* Safe service restart does not unlink. */
  assert(fifo >= 0); close(fifo);
  assert(fchmodat(dir, "control", 0644, 0) == 0);
  assert(mipad_open_control_fifo(dir) < 0);
  assert(unlinkat(dir, "control", 0) == 0);
  int plain = openat(dir, "control", O_WRONLY | O_CREAT | O_EXCL, 0600);
  assert(plain >= 0); close(plain);
  assert(mipad_open_control_fifo(dir) < 0);
  assert(fstatat(dir, "control", &st, 0) == 0 && S_ISREG(st.st_mode));
  assert(unlinkat(dir, "control", 0) == 0);
  assert(symlinkat("missing-target", dir, "control") == 0);
  assert(mipad_open_control_fifo(dir) < 0);
  assert(fstatat(dir, "control", &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode));
  assert(unlinkat(dir, "control", 0) == 0);
  assert(mkdirat(dir, "private", 0700) == 0);
  assert(symlinkat("private", dir, "link") == 0);
  char child[MIPAD_CONFIG_PATH_MAX];
  snprintf(child, sizeof child, "%s/link", path);
  assert(mipad_open_private_dir(child) < 0);
  assert(unlinkat(dir, "link", 0) == 0);
  assert(unlinkat(dir, "private", AT_REMOVEDIR) == 0);
  close(dir);
  assert(chmod(path, 0755) == 0);
  assert(mipad_open_private_dir(path) < 0);
  assert(chmod(path, 0700) == 0);
  assert(rmdir(path) == 0);
}
int main(void) {
  test_defaults();
  test_booleans();
  test_paths();
  test_coordinates();
  test_private_directories_and_fifo();
  puts("config tests passed");
  return 0;
}
