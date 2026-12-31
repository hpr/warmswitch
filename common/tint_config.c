#include "tint_config.h"
#include "tint_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

void tint_config_defaults(TintConfig* c) {
    memset(c, 0, sizeof(*c));
    c->enabled  = 1;
    c->a_pct    = 18;   // 2850 K Night Light default preset
    c->f        = 11;
    c->ui_owner = 0;
    c->heartbeat_ms = 0;
    c->autostop_sec = 0;    // persistent by default (user opted in; >0 = optional safety timer)
}

static void trim(char* s) {
    size_t n = strlen(s);
    while (n && (s[n-1] == ' ' || s[n-1] == '\t' || s[n-1] == '\r' || s[n-1] == '\n'))
        s[--n] = 0;
    size_t i = 0;
    while (s[i] == ' ' || s[i] == '\t') i++;
    if (i) memmove(s, s + i, n - i + 1);
}

void tint_config_parse(const char* text, TintConfig* c) {
    char line[256];
    const char* p = text;
    while (*p) {
        size_t n = 0;
        while (p[n] && p[n] != '\n' && n < sizeof(line) - 1) n++;
        memcpy(line, p, n);
        line[n] = 0;
        p += n;
        if (*p == '\n') p++;

        trim(line);
        if (!line[0] || line[0] == '#' || line[0] == ';') continue;
        if (line[0] == '[') continue;

        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char* key = line;
        char* val = eq + 1;
        trim(key); trim(val);
        for (char* q = key; *q; q++)
            if (*q >= 'A' && *q <= 'Z') *q = (char)(*q - 'A' + 'a');

        if      (!strcmp(key, "enabled"))     c->enabled  = atoi(val) ? 1 : 0;
        else if (!strcmp(key, "a"))           c->a_pct    = atoi(val);
        else if (!strcmp(key, "f"))           c->f        = atoi(val);
        // schedule/sched_start/sched_end were removed (vestigial, no UI):
        // old config files that still contain them are silently ignored.
        else if (!strcmp(key, "ui_owner"))    c->ui_owner = atoi(val) ? 1 : 0;
        else if (!strcmp(key, "heartbeat"))   c->heartbeat_ms = strtoull(val, NULL, 10);
        else if (!strcmp(key, "autostop_sec")) c->autostop_sec = atoi(val);
    }

    if (c->a_pct < 0)        c->a_pct = 0;
    if (c->a_pct > TINT_A_MAX) c->a_pct = TINT_A_MAX;
    if (c->f < 0)            c->f = 0;
    if (c->f > TINT_F_MAX)   c->f = TINT_F_MAX;
    if (c->autostop_sec < 0) c->autostop_sec = 0;
}

int tint_config_format(const TintConfig* c, char* buf, int cap) {
    int n = snprintf(buf, (size_t)cap,
        "# warmswitch config (warm-tint overlay). Written by warmswitch-ctl.nro,\n"
        "# read live by warmswitch-daemon.nso. Do not edit while the config UI runs.\n"
        "[warmswitch]\n"
        "enabled=%d\n"
        "a=%d\n"
        "f=%d\n"
        "ui_owner=%d\n"
        "heartbeat=%llu\n"
        "autostop_sec=%d\n",
        c->enabled ? 1 : 0, c->a_pct, c->f,
        c->ui_owner ? 1 : 0, (unsigned long long)c->heartbeat_ms,
        c->autostop_sec);
    return n < 0 ? 0 : (n >= cap ? cap - 1 : n);
}

static int load_path(const char* path, TintConfig* c) {
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    char buf[1024];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    tint_config_parse(buf, c);
    return 1;
}

int tint_config_load(TintConfig* c) {
    tint_config_defaults(c);
    // Canonical location first, then the two legacy daemon paths (migration).
    if (load_path(TINT_CFG_PATH_PRIMARY, c))       return 1;
    if (load_path(PATH_CFG_LEGACY_KAIHEN, c))      return 1;
    if (load_path(TINT_CFG_PATH_FALLBACK, c))      return 1;
    return 0;
}

static int save_path(const char* path, const TintConfig* c) {
    FILE* f = fopen(path, "w");
    if (!f) return 0;
    char buf[1024];
    int n = tint_config_format(c, buf, sizeof(buf));
    int ok = ((int)fwrite(buf, 1, (size_t)n, f) == n);
    ok = (fclose(f) == 0) && ok;
    return ok;
}

int tint_config_save(const TintConfig* c) {
    // Write ONLY the canonical /config/warmswitch location. The legacy daemon paths are no
    // longer written; existing settings are migrated here on the first save after an upgrade.
    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/warmswitch", 0777);
    return save_path(TINT_CFG_PATH_PRIMARY, c);
}

int tint_config_ui_active(const TintConfig* c, u64 now_ms) {
    if (!c->ui_owner) return 0;
    if (now_ms < c->heartbeat_ms) return 0;              // clock went backwards
    return (now_ms - c->heartbeat_ms) <= TINT_UI_TIMEOUT_MS;
}
