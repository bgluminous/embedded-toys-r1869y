// SPDX-License-Identifier: GPL-2.0+
/* P1 minimal environment stubs for the R1869Y recovery platform. */
#include <env.h>
#include <linux/types.h>

char *env_get(const char *name) { return NULL; }
char *env_get_default(const char *name) { return NULL; }
int env_get_default_into(const char *name, char *buf, unsigned int len) { return -1; }
int env_get_f(const char *name, char *buf, unsigned int len) { return -1; }
int env_get_yesno(const char *var) { return -1; }
bool env_get_autostart(void) { return false; }
int env_set(const char *varname, const char *value) { return 0; }
ulong env_get_ulong(const char *name, int base, ulong default_val) { return default_val; }
int env_set_ulong(const char *varname, ulong value) { return 0; }
ulong env_get_hex(const char *varname, ulong default_val) { return default_val; }
int env_set_hex(const char *varname, ulong value) { return 0; }
int env_get_id(void) { return 0; }
void env_inc_id(void) {}
int env_init(void) { return 0; }
void env_relocate(void) {}
void env_set_default(const char *s, int flags) {}
int env_set_default_vars(int nvars, char *const vars[], int flags) { return 0; }
int eth_env_get_enetaddr(const char *name, uint8_t *enetaddr) { return 0; }
int eth_env_set_enetaddr(const char *name, const uint8_t *enetaddr) { return 0; }
