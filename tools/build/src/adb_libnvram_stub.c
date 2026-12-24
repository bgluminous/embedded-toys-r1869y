/* Minimal in-memory libnvram replacement for R1869Y ADB plugin.
 * The vendor adbd only needs cfg_get_item/cfg_set/cfg_save for Android
 * properties.  The vendor libnvram blocks on a SysV message queue served by
 * an absent stock NV daemon, which kept adbd from opening /dev/android_adb.
 * No libc dependency: safe to load in the uClibc adbd process. */
typedef unsigned int u32;
#define EXPORT __attribute__((visibility("default")))
EXPORT int cfg_get_item(const char *key, char *buf, int len);
EXPORT int cfg_set(const char *key, const char *val);
EXPORT int cfg_save(void);

struct kv { char key[48]; char val[96]; };
static struct kv g_kv[8];
static int g_n;

static int kstreq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static int strlen_s(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    return n;
}

static void kcopy(char *d, const char *s, int max)
{
    int i = 0;
    if (!d || max <= 0) return;
    if (s) {
        while (s[i] && i < max - 1) { d[i] = s[i]; i++; }
    }
    d[i] = 0;
}

EXPORT int cfg_get_item(const char *key, char *buf, int len)
{
    int i;
    if (!buf || len <= 0) return -1;
    buf[0] = 0;
    if (!key) return 0;
    for (i = 0; i < g_n; i++) {
        if (kstreq(g_kv[i].key, key)) {
            kcopy(buf, g_kv[i].val, len);
            return (int)strlen_s(buf);
        }
    }
    return 0;
}

EXPORT int cfg_set(const char *key, const char *val)
{
    int i;
    if (!key || !key[0]) return -1;
    for (i = 0; i < g_n; i++) {
        if (kstreq(g_kv[i].key, key)) {
            kcopy(g_kv[i].val, val, (int)sizeof(g_kv[i].val));
            return 0;
        }
    }
    if (g_n >= 8) return -1;
    kcopy(g_kv[g_n].key, key, (int)sizeof(g_kv[g_n].key));
    kcopy(g_kv[g_n].val, val, (int)sizeof(g_kv[g_n].val));
    g_n++;
    return 0;
}

EXPORT int cfg_save(void)
{
    return 0;
}
