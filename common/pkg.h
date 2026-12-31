// pkg.h - the ONE place the package names and on-SD paths are defined.
//
// The package is "warmswitch" (override with -DPKG_NAME=... from the Makefile,
// which defaults PKG ?= warmswitch).  Two halves:
//   PKG-ctl.nro      config UI (a normal homebrew app on screen0)
//   PKG-daemon.nso   persistent kaiHEN plugin (holds the vi2 overlay)
//
// The plugin's folder name under /kaihen/plugins/ MUST equal the plugin name
// HEN registers (DAEMON_NAME): the ctl NRO starts/stops it by that name, and
// HEN's flags/manual.flag lives in that folder.
#pragma once

#ifndef PKG_NAME
#define PKG_NAME "warmswitch"
#endif

// Display title (override with -DPKG_TITLE=... from Makefile PKG_TITLE).
#ifndef PKG_TITLE
#define PKG_TITLE       "WarmSwitch"
#endif
#define PKG_CTL_TITLE    PKG_TITLE             // NACP + UI header title
#define PKG_CTL_NAME     PKG_NAME "-ctl"       // NRO file stem
#define DAEMON_NAME      PKG_NAME "-daemon"    // HEN plugin name AND folder name

// On-SD locations. Config is a single canonical file at /config/warmswitch/config.ini.
// Older builds stored it under /kaihen/plugins/warmswitch-daemon/ and /switch/warmswitch-daemon/;
// those paths are still read once (and migrated from) so existing settings are preserved.
#define PATH_DAEMON_DIR  "sdmc:/kaihen/plugins/" DAEMON_NAME "/"   // legacy, unused by the overlay
#define PATH_CFG_PRIMARY "sdmc:/config/warmswitch/config.ini"      // canonical config location
#define PATH_DIR_SWITCH  "sdmc:/switch/" DAEMON_NAME "/"           // legacy, unused by the overlay
#define PATH_CFG_FALLBACK PATH_DIR_SWITCH "config.ini"             // legacy fallback (read on migration)

// Legacy primary config path (kaiHEN plugin folder), read on migration.
#define PATH_CFG_LEGACY_KAIHEN PATH_DAEMON_DIR "config.ini"

#define PATH_STOP_SWITCH PATH_DIR_SWITCH "STOP"
#define PATH_STOP_KAIHEN PATH_DAEMON_DIR "STOP"

#define PATH_CTL_LOG     PATH_DIR_SWITCH "ctl.log"
#define PATH_DAEMON_LOG  PATH_DIR_SWITCH "daemon.log"
