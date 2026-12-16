/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The sysinfo feature: the iPod tells a connected computer which build it
 * runs. SysInfoExtended, the device-info plist a host reads with INQUIRY VPD
 * 0xC0 and then 0xC2.., gets one more key:
 *
 *     <key>Bluewheel</key><string>v0.2.0+318</string>               a release
 *     <key>Bluewheel</key><string>v0.1.2+318+dev-1b4e264</string>   a development build
 *
 * Its fields, split on "+": the version (vMAJOR.MINOR.PATCH; for a
 * development build the patch after the newest release its commit contains,
 * toolkit/version.py); the build's name (the features joined by "+", then
 * +debug / +demo ...) as a bitmask in decimal, one bit per part (build.py
 * PROFILE_BITS; 272 = clicker+sysinfo, 318 =
 * albumyear+ble+clicker+clock24+formats+sysinfo), which installers decode with
 * the bits in firmware/features.json; and only on a development build
 * "dev-<commit>", "dev-<commit>-dirty" with uncommitted build inputs. The
 * whole value is a build-time constant, CFW_SYSINFO_VALUE
 * (toolkit/version.py sysinfo_value). An installer orders releases to tell
 * an update. DeviceInfo_BuildPlist writes the plist key by key and ends by
 * closing the top dict (depth 0) at OSOS_SYSINFO_CLOSE_CALL, its only close
 * at that depth; ours goes in just before. 1.1.2's add_string does not
 * XML-escape, so build.py keeps the version to plain characters.
 *
 * The iPod Video (1.3) builds this same file into its payload: its OSOS
 * answers VPD 0xC0 / 0xC2.. from a builder of the same shape (0x175c74,
 * firmware/1.3/sites.h), with the same add_string and close_dict calls
 * (firmware/1.3/bindings.h; no escaping either), so the key is the
 * Classic's. */
#include <stdint.h>
#include "bindings.h"
#include "patch.h"
#include "sites.h"

typedef void (*add_string_fn)(void *writer, const char *key, const char *value, int depth);
typedef void (*close_dict_fn)(void *writer, int depth);

#if defined(CFW_PLUGIN)
/* As a plugin (src/core/plugin.h) the features are the plugins the core
 * loaded, known only once it has: cfw_plugin_ready writes the value, the
 * version (CFW_SYSINFO_HEAD), the bits of the loaded plugins and of what the
 * base has built in, and a development build's CFW_SYSINFO_TAIL. A second
 * key, BluewheelInstalled, has the bits of the plugins with a file on the
 * iPod, loaded or not. */
#include "plugin.h"
#if !defined(CFW_SYSINFO_HEAD) || !defined(CFW_SYSINFO_TAIL)
#error "build.py defines CFW_SYSINFO_HEAD and CFW_SYSINFO_TAIL, the Bluewheel key's version"
#endif

static char value[96], installed[12];

static char *put(char *out, const char *text)
{
    while (*text)
        *out++ = *text++;
    return out;
}

static char *put_decimal(char *out, uint32_t number)
{
    char digits[10];
    int count = 0;
    do {
        digits[count++] = (char)('0' + number % 10);
        number /= 10;
    } while (number);
    while (count)
        *out++ = digits[--count];
    return out;
}

void cfw_plugin_ready(const struct cfw_core_api *api)
{
    _Static_assert(sizeof CFW_SYSINFO_HEAD + sizeof CFW_SYSINFO_TAIL + 12 <= sizeof value,
                   "the Bluewheel key's value");
    char *out = put(value, CFW_SYSINFO_HEAD "+");
    out = put_decimal(out, api->loaded | api->builtin);
    if (sizeof CFW_SYSINFO_TAIL > 1)
        out = put(out, "+" CFW_SYSINFO_TAIL);
    *out = 0;
    *put_decimal(installed, api->installed) = 0;
}

PATCH_ARM void cfw_sysinfo_close(void *writer, int depth)
{
    if (value[0]) {
        ((add_string_fn)OSOS_PLIST_ADD_STRING)(writer, "Bluewheel", value, 1);
        ((add_string_fn)OSOS_PLIST_ADD_STRING)(writer, "BluewheelInstalled", installed, 1);
    }
    ((close_dict_fn)OSOS_PLIST_CLOSE_DICT)(writer, depth);
}
#else
#ifndef CFW_SYSINFO_VALUE
#error "build.py defines CFW_SYSINFO_VALUE, the Bluewheel key's value"
#endif

PATCH_ARM void cfw_sysinfo_close(void *writer, int depth)
{
    ((add_string_fn)OSOS_PLIST_ADD_STRING)(writer, "Bluewheel", CFW_SYSINFO_VALUE, 1);
    ((close_dict_fn)OSOS_PLIST_CLOSE_DICT)(writer, depth);
}
#endif

PATCH_CALL(OSOS_SYSINFO_CLOSE_CALL, OSOS_PLIST_CLOSE_DICT, cfw_sysinfo_close);
