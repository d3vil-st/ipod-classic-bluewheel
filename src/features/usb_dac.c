/* SPDX-License-Identifier: GPL-3.0-or-later */
/* USB DAC, proof of concept.
 *
 * Plugged into a computer, OSOS offers two USB configurations: 1 = mass
 * storage, 2 = "iPod USB Interface" (UAC1 Audio Control + Audio Streaming +
 * iAP HID). Stock, the audio function is a microphone: iso IN on EP 0x81.
 * With Settings > USB Mode at Audio, the iPod offers only that configuration (the
 * one a dock accessory sees), so any host finds a DAC when it is plugged in,
 * and its audio function becomes a headphone output:
 *
 *   - the descriptors are rewritten after each stock getter (input terminal
 *     USB streaming -> output terminal headphones; EP 0x01 OUT, iso
 *     adaptive, bInterval 1: every microframe at high speed, so "the
 *     opposite of the current frame's parity" is always the next packet's);
 *   - EP1 OUT is run here, not by OSOS's iso slot (whose interrupt path
 *     re-arms IN only): the DWC interrupt handler is wrapped, an EP1 OUT
 *     transfer-complete arms the other buffer and takes the packet;
 *   - SET_INTERFACE alt 1/0 starts/stops it; SET_CUR sampling frequency is
 *     answered without OSOS's endpoint resync (it would look up EP 0x81).
 *
 * Sink (probe 2): the interrupt pushes each packet into a ring; the I2S
 * device's fill callback (MeCCAIOTask, 0x400 frames = 4 KiB per call) goes
 * through cfw_usbdac_fill, which serves the ring while the DAC streams and
 * the mixer's own fill otherwise. A stream start sets the codec to the
 * host's rate and starts the device (Stop/Start paired as the engine does:
 * an unpaired Stop parks the I/O task); the player's idle / wake skip the
 * device while the DAC has it. Clock drift: a frame is dropped or repeated
 * per block when the ring leaves its window.
 *
 * String descriptor 4 (the configuration's name) carries the counters, so
 * the host can read them at any time.
 *
 * The setting is latched on each connect (UsbDevice_SetupConfigurations),
 * so a change takes effect the next time the iPod is plugged in. Off, every
 * hook is stock: two configurations, disk mode first. */
#include <stdint.h>
#if defined(CFW_FEATURE_WAVEFORM)
#include "waveform.h"
#endif
#include "bindings.h"
#include "irq.h"
#include "osos.h"
#include "patch.h"
#include "sites.h"
#include "usb_dac_host.h"
#if !defined(CFW_PLUGIN) /* as a plugin the Settings row is the usbmode plugin's */
#include "usb_dac_ui.h"
#endif
#include "usb_dac_screen_ui.h"
#if defined(CFW_PLUGIN)
/* As a plugin (src/core/plugin.h): cfw_plugin_init, at the end, in place of
 * the payload's calls; the fill is the core's audio source, and the actions
 * of the Backlight screen class come through the core. */
#include "plugin.h"
#include "plugin_interfaces.h"
#include "usb_dac_debug.h"
static const struct cfw_core_api *core;
#elif defined(CFW_LOAD_EXTRA)
#include "extra_abi.h"
#endif

#define ARM_CODE __attribute__((target("arm")))

/* --- Synopsys DWC OTG (0x38400000), the DAC's OUT endpoint --------------
 *
 * The core's endpoints may be fixed in one direction (GHWCFG1, two bits per
 * endpoint: 0 both, 1 IN, 2 OUT); OSOS's own table (0x02, 0x04 OUT; 0x81,
 * 0x83 IN) suggests they are. Probe 1 used EP1 OUT, got no packets, and EP0
 * replies came back corrupt while the host streamed to it. So the endpoint
 * is chosen from GHWCFG1/2 on each connect: the first one that can do OUT
 * and is not 3 (the HID's IN). None: the DAC stays off. */
#define DWC(off) (*(volatile uint32_t *)(0x38400000u + (off)))
#define GHWCFG1   DWC(0x44)
#define GHWCFG2   DWC(0x48)
#define GINTSTS   DWC(0x014)
#define DCFG      DWC(0x800)
#define DCTL      DWC(0x804)
#define DSTS      DWC(0x808)
#define DOEPMSK   DWC(0x814)
#define DAINT     DWC(0x818)
#define DAINTMSK  DWC(0x81c)
#define DOEPCTL   DWC(0xb00 + 0x20 * dac.ep)
#define DOEPINT   DWC(0xb08 + 0x20 * dac.ep)
#define DOEPTSIZ  DWC(0xb10 + 0x20 * dac.ep)
#define DOEPDMA   DWC(0xb14 + 0x20 * dac.ep)
#define DAINT_EP_OUT (1u << (16 + dac.ep))

enum {
    EP_STOCK = 0x81,
    EP_HID = 3,
    CTL_EPENA = 1u << 31,
    CTL_EPDIS = 1u << 30,
    CTL_SETODD = 1u << 29,
    CTL_SETEVEN = 1u << 28,
    CTL_SNAK = 1u << 27,
    CTL_CNAK = 1u << 26,
    CTL_ISO = 1u << 18,
    CTL_ACTIVE = 1u << 15,
    INT_XFERCOMPL = 1u << 0,
    INT_EPDISABLED = 1u << 1,
    DCTL_SGOUTNAK = 1u << 9,
    DCTL_CGOUTNAK = 1u << 10,
    GINT_GOUTNAKEFF = 1u << 7,
    SPIN = 20000, /* bounded register polls (a few ms at most) */
    /* 7 frames x 4 bytes per microframe at high speed (48 kHz: 6, adaptive
     * may add one); 49 frames per 1 ms frame at full speed. */
    MPS_HS = 32,
    MPS_FS = 196,
    BUF_BYTES = 224, /* MPS_FS rounded up to whole 32-byte cache lines */
};

/* Offsets in the stock descriptor tables. The
 * Audio Control table is 9 (interface) + 0x1e (class): header at 9, input
 * terminal at 0x12, output terminal at 0x1e. */
enum {
    CTL_IT_TYPE = 0x16,   /* input terminal wTerminalType: 0x0201 mic */
    CTL_IT_ASSOC = 0x18,  /* input terminal bAssocTerminal: 2 */
    CTL_OT_TYPE = 0x22,   /* output terminal wTerminalType: 0x0101 USB */
    CTL_OT_ASSOC = 0x24,  /* output terminal bAssocTerminal: 1 */
    CTL_STOCK_BYTES = 0x27,
    CTL_HEADER_TOTAL = 0x0e, /* AC header wTotalLength: 0x1e */
    CTL_OT = 0x1e,        /* the output terminal descriptor */
    CTL_OT_SOURCE = 0x25, /* output terminal bSourceID: 1 */
    FU_ID = 3,            /* our Feature Unit: IT 1 -> FU 3 -> OT 2 */
    FU_BYTES = 10,
    STATUS_EP = 0x81,     /* AC status interrupt IN (EP1 is IN-only, now free) */
    STATUS_EP_BYTES = 9,
    CTL_DAC_BYTES = CTL_STOCK_BYTES + FU_BYTES + STATUS_EP_BYTES,
    AS_LINK = 0x15,       /* AS_GENERAL bTerminalLink: 2, the USB OT */
    AS_FORMAT = 0x19,     /* Type I format: 8 bytes, then 9 rates x 3 */
    AS_FORMAT_BYTES = 0x23,
    AS_EP = 0x3c,         /* endpoint descriptor */
    AS_STOCK_BYTES = 0x4c,
    /* The 44.1 kHz table (Bluetooth): the format with one rate. */
    AS_ONE_RATE_FORMAT_BYTES = 8 + 3,
    AS_ONE_RATE_BYTES = AS_STOCK_BYTES - AS_FORMAT_BYTES + AS_ONE_RATE_FORMAT_BYTES,
    BT_RATE = 44100,
};

static uint8_t dac_buffers[2][BUF_BYTES] __attribute__((aligned(32)));

/* Media keys (the HID interface as a Consumer Control): the endpoint, the
 * report's key bits, the largest stock interface block we copy. */
enum {
    HID_EP = 0x83, HID_BLOCK_MAX = 64,
    HID_PLAYPAUSE = 1, HID_NEXT = 2, HID_PREV = 4, HID_LOUDER = 8, HID_QUIETER = 16, HID_MUTE = 32,
};
static void hid_key(uint8_t key);
static void hid_task(int argc, char **argv);

enum {
    RING_BYTES = 32768,          /* power of two: ~170 ms at 48 kHz */
    BLOCK_BYTES = 4096,          /* one fill: 0x400 frames */
    BLOCKS = 3,                  /* the DMA reads a block for ~2 fills */
    PRIME_BYTES = 3 * BLOCK_BYTES,
    LOW_BYTES = 2 * BLOCK_BYTES, /* below: repeat a frame */
    HIGH_BYTES = 5 * BLOCK_BYTES,/* above: drop a frame */
};
static uint8_t dac_ring[RING_BYTES];
static uint8_t dac_blocks[BLOCKS][BLOCK_BYTES] __attribute__((aligned(32)));
#if !defined(CFW_PLUGIN)
/* The mixer's fill, as last handed to the I2S device. Outside `dac`: the
 * first SetFill can come before cfw_usbdac_boot clears that. */
static void *volatile usbdac_stock_fill;
#endif
/* The DAC's Audio Control descriptors: the stock ones plus the Feature Unit. */
static uint8_t dac_ctl_table[CTL_DAC_BYTES];
/* The Audio Streaming descriptors with 44.1 kHz alone (dac.bt_rate). */
static uint8_t dac_stream_table[AS_ONE_RATE_BYTES];

/* All state is in .high.bss, which nothing zeroes (payload.lds.S):
 * cfw_usbdac_boot clears it from the Preferences hook and sets `magic`;
 * every hook does nothing until then. */
enum { DAC_MAGIC = 0x55444143 /* 'UDAC' */ };

static struct {
    volatile uint32_t magic;
    volatile uint8_t *record;    /* the Preferences record */
    volatile uint8_t rendered;   /* the toggle's value was written once */
    volatile uint8_t active;     /* latched on connect */
    volatile uint8_t bt_rate;    /* latched on connect: Bluetooth on, 44.1 kHz only */
    volatile uint8_t configured; /* EP1 OUT set up (SET_CONFIGURATION) */
    volatile uint8_t streaming;  /* alt 1 */
    volatile uint8_t hs;
    volatile uint8_t current;    /* buffer the endpoint fills */
    volatile uint8_t ep;         /* the OUT endpoint, 0 = none */
    uint16_t mps;
    volatile uint32_t rate;
    /* counters, read by the string descriptor */
    volatile uint32_t irqs, packets, bytes, empty, short_min, long_max, gaps,
        int_bits, starts, peak, last_frame, calls, daint_seen, setups, setup_arg,
        stuck, /* disables that did not complete */
        reclaimed; /* completions only the stock handler saw (cfw_usbdac_irq) */
    volatile uint8_t armed; /* a transfer is programmed on the endpoint */
    volatile uint32_t debug_shown; /* osos_usec of the last debug-line refresh */
    volatile uint32_t ring_write, ring_read; /* free-running byte counts */
    void *volatile ui_port;          /* the UI task's message port */
    volatile uint8_t muted;
    volatile int32_t unmute_level;   /* the level to restore, -1 none */
    volatile uint32_t volume_sets, volume_gets;
    /* A host SET_CUR not yet applied on the UI task: GET_CUR answers it, so a
     * host that reads straight back (Linux checks the resolution that way and
     * otherwise marks GET_CUR broken and serves its cache) sees its value. */
    volatile int32_t pending_level;  /* -1: none */
    volatile uint8_t volume_queued;  /* a volume message is on the UI queue */
    volatile uint32_t volume_applied;
    volatile int32_t pending_db;     /* the SET_CUR value behind pending_level */
    volatile int32_t host_db;        /* the host's last SET_CUR value */
    volatile uint8_t host_db_valid;
    void *volatile settings_model;   /* notified when the screen's values change */
    void *volatile screen;           /* our screen controller while it is shown */
    volatile uint8_t screen_wanted;  /* connected as a DAC: show it */
    volatile uint32_t wheel_last, wheels, bar_reads, bar_asks, bar_type;
    volatile uint8_t awake_task;     /* the keep-awake task was started */
    volatile uint8_t notify_task;    /* the status-interrupt task was started */
    volatile uint8_t hid_task;       /* the media-key task was started */
    volatile uint8_t hid_ready;      /* EP 0x83 configured as our Consumer Control */
    volatile uint8_t hid_keys;       /* keys waiting to go to the host (HID_* bits) */
    volatile int32_t hid_volume;     /* volume keys waiting: louder ones, or quieter (< 0) */
    volatile uint32_t hid_sent;      /* key reports the host took */
    struct cfw_dac_host host;        /* how a volume change here reaches the host */
    int32_t wheel_rest;              /* wheel levels short of a volume key */
    volatile uint8_t asked;          /* this stream has told the host once, to see */
    volatile uint32_t stream_since;  /* osos_usec at its start */
    volatile uint8_t status_ready;   /* EP 0x81 configured for this connection */
    volatile uint8_t status_pending; /* the FU changed on the iPod: tell the host */
    volatile uint32_t status_sent;
    uint8_t status_word[4];
    uint8_t request_data[4];         /* SET_CUR data stage */
    volatile uint8_t sink, primed, own_device, block;
    volatile uint32_t blocks, underruns, overruns, drops, repeats, silent;
    /* The stock idVendor/idProduct, saved before the DAC changes them. */
    volatile uint8_t stock_ids[4];
    volatile uint8_t ids_saved;
} dac;

/* --- the setting ------------------------------------------------------- */

static int ready(void)
{
    return dac.magic == DAC_MAGIC;
}

/* cfw_preferences_hook (settings.S), before Preferences_Load(record). */
void cfw_usbdac_boot(volatile uint8_t *record)
{
    volatile uint8_t *bytes = (volatile uint8_t *)&dac;
    for (uint32_t i = 0; i < sizeof(dac); i++)
        bytes[i] = 0;
    dac.record = record;
    dac.unmute_level = -1;
    dac.pending_level = -1;
    dac.magic = DAC_MAGIC;
}

#if defined(CFW_PLUGIN)
/* As a plugin: Audio is one mode of Settings > USB Mode, the usbmode
 * plugin's row and setting (the same Preferences byte); without that plugin
 * the iPod is a disk. */
int cfw_usbdac_enabled(void)
{
    const struct cfw_usbmode_interface *mode = core && ready() ? core->lookup(CFW_ID_USBMODE) : 0;
    return mode && mode->chosen() == CFW_USB_AUDIO;
}
#else
/* 0xc0: probe 1's 0xa0 "On" reads as Off, so a probe-1 iPod comes back in
 * disk mode after this build is flashed. */
enum { PREFS_MAGIC = 0xc0, PREFS_MAGIC_MASK = 0xe0, PREFS_ON = 1 };

static volatile uint8_t *prefs_record(void)
{
    if (!ready())
        return 0;
    volatile uint8_t *record = dac.record;
    if (!record || ((uintptr_t)record & 3) ||
        *(volatile uint32_t *)record != OSOS_PREFS_VERSION)
        return 0;
    return record;
}

int cfw_usbdac_enabled(void)
{
    volatile uint8_t *record = prefs_record();
    uint8_t value = record ? record[OSOS_PREFS_USBDAC_BYTE] : 0;
    return (value & PREFS_MAGIC_MASK) == PREFS_MAGIC && (value & PREFS_ON);
}

static void set_enabled(int on)
{
    volatile uint8_t *record = prefs_record();
    if (!record)
        return;
    uint8_t value = PREFS_MAGIC | (on ? PREFS_ON : 0);
    if (record[OSOS_PREFS_USBDAC_BYTE] != value) {
        record[OSOS_PREFS_USBDAC_BYTE] = value;
        record[OSOS_PREFS_DIRTY] = 1;
    }
}
#endif

/* Bluetooth on (CFW_EXTRA's worker): the I2S output feeds the module, a
 * 44.1 kHz slave (as the resampler lock holds the player there), so the DAC
 * offers that rate alone. Asked once per connect: the descriptors cannot
 * change without the host enumerating the iPod again. */
static int bluetooth_on(void)
{
#if defined(CFW_PLUGIN)
    const struct cfw_bt_interface *bt = core ? core->lookup(CFW_ID_BT) : 0;
    return bt && ((bt->radio_on && bt->radio_on()) || (bt->output_active && bt->output_active()));
#elif defined(CFW_LOAD_EXTRA)
    const volatile struct cfw_extra_abi *abi =
        (const volatile struct cfw_extra_abi *)CFW_EXTRA_ABI_RAM_ADDR;
    if (abi->magic != CFW_EXTRA_ABI_MAGIC)
        return 0;
    return (abi->bt_radio_on && abi->bt_radio_on()) ||
           (abi->bt_output_active && abi->bt_output_active());
#else
    return 0;
#endif
}

/* The stream's rate: the host's SET_CUR, else the default it starts at. */
static uint32_t stream_rate(void)
{
    if (dac.rate)
        return dac.rate;
    return dac.bt_rate ? BT_RATE : 48000;
}

static uint32_t text_length(const char *text)
{
    uint32_t n = 0;
    while (text[n])
        n++;
    return n;
}

static void notify_value(uint32_t property);

#if !defined(CFW_PLUGIN)
/* UI task: the toggle's blue value. */
static void render(void)
{
    /* "Audio" / "Disk" in the current language (usb_dac.ui phrases). */
    const char *text = osos_localized_string(cfw_usbdac_enabled() ? CFW_DAC_T_Audio
                                                                  : CFW_DAC_T_Disk);
    if (!text)
        text = cfw_usbdac_enabled() ? "Audio" : "Disk";
    osos_resource_set(osos_resource_bank(), 0x53747220u /* 'Str ' */, CFW_DAC_Enabled_Value,
                      text, text_length(text) + 1);
    osos_menu_item_changed(CFW_DAC_Enabled_Item);   /* the row */
    /* The right panel reads the same Str through the Settings model (a
     * 0x8900 source): repaint it in place, as bt_menu.c's settings_notify. */
    notify_value(CFW_DAC_Enabled_Value);
}
#endif

/* --- the iPod volume (the UI task's Volume_Set) ------------------------ */

#define CFW_MESSAGE_DAC_VOLUME 0x43464456u /* 'CFDV' */
#define CFW_MESSAGE_DAC_SCREEN 0x43464453u /* 'CFDS' */

enum { SCREEN_REFRESH = 0, SCREEN_SHOW = 1, SCREEN_HIDE = 2 };

static void screen_message(uint32_t what);

/* UI task: tell the Settings model a screen value changed (the screen's
 * SORCs read it), as Settings' own toggles do. */
static void notify_value(uint32_t property)
{
    void *model = dac.settings_model;
    if (model)
        osos_model_notify(model, OSOS_NOTIFY_ANY, property);
}

/* UI task: apply the host's latest level (dac.pending_level). */
static int volume_handler(uint32_t *message, void *arg)
{
    (void)message;
    (void)arg;
    dac.volume_queued = 0;
    int32_t level = dac.pending_level;
    if (level < 0)
        return 1;
    void *volume = osos_volume_peek();
    if (volume)
        osos_volume_set(volume, (uint32_t)level, dac.screen ? 0 : 1);
    dac.volume_applied++;
    if (dac.pending_level == level)   /* no newer SET_CUR meanwhile */
        dac.pending_level = -1;
    notify_value(CFW_DAC_Volume_Value);
    return 1;
}

/* --- the DAC screen (UI task) ------------------------------------------ */

typedef void *(*object_fn)(void *);
typedef void *(*object_arg_fn)(void *, uint32_t);

static void set_text(uint32_t string, const char *text)
{
    osos_resource_set(osos_resource_bank(), 0x53747220u /* 'Str ' */, string, text,
                      text_length(text) + 1);
    notify_value(string);   /* the line re-reads its property (cfw_usbdac_property) */
}

static char *put_text(char *at, const char *text);
static char *put_number(char *at, uint32_t value);
#if defined(CFW_DEBUG_UI)
static char *put_hex(char *at, uint32_t value);
#endif

static void screen_refresh(void)
{
    set_text(CFW_DAC_Status_Value,
             dac.muted ? "Muted" : dac.streaming ? "Playing" : "Connected");
    char format[32], *at = format;
    uint32_t rate = stream_rate();
    at = put_text(at, "16-bit / ");
    at = put_number(at, rate / 1000);
    if (rate % 1000) {
        at = put_text(at, ".");
        at = put_number(at, (rate % 1000) / 100);
    }
    at = put_text(at, " kHz");
    *at = 0;
    set_text(CFW_DAC_Format_Value, format);
#if defined(CFW_DEBUG_UI)
    /* The counters (as the configuration string has them), on the screen:
     * packets, completions reclaimed from the stock handler, underruns,
     * silent blocks, ring level, drift drops / repeats. */
    char debug[64];
    at = debug;
    at = put_text(at, "p");
    at = put_number(at, dac.packets);
    at = put_text(at, " R");
    at = put_number(at, dac.reclaimed);
    at = put_text(at, " U");
    at = put_number(at, dac.underruns);
    at = put_text(at, " z");
    at = put_number(at, dac.silent);
    at = put_text(at, " L");
    at = put_number(at, dac.ring_write - dac.ring_read);
    at = put_text(at, " d");
    at = put_number(at, dac.drops);
    at = put_text(at, "/");
    at = put_number(at, dac.repeats);
    *at = 0;
    set_text(CFW_DAC_Debug_Value, debug);
#endif
    notify_value(CFW_DAC_Volume_Value);
}

/* The volume or the mute changed on the iPod: the host may read it. */
static void tell_host(void)
{
    cfw_dac_host_told(&dac.host, osos_usec(), dac.volume_gets);
    dac.status_pending = 1;
}

/* What the host does with that (usb_dac_host.h), awake_task's round. Asked
 * once a second into a stream, so it is known before the wheel turns. */
static void host_look(void)
{
    uint32_t now = osos_usec();
    if (!dac.streaming) {
        dac.stream_since = now;
    } else if (!dac.asked && dac.status_ready && now - dac.stream_since >= 1000000u) {
        dac.asked = 1;
        tell_host();
    }
    cfw_dac_host_look(&dac.host, now, dac.volume_gets, dac.volume_sets, dac.hid_ready);
}

/* While connected as a DAC: post user activity every 10 s, so the iPod
 * neither sleeps nor shows its charging screen (disk mode stays awake the
 * same way, busy). The backlight stays on meanwhile. */
static void awake_task(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    uint32_t last = osos_usec();
    for (;;) {
        osos_task_sleep(50);
        if (ready() && dac.active)
            host_look();
        /* A wanted screen not shown yet (connected before the UI was up). */
        if (ready() && dac.screen_wanted && !dac.screen && osos_media_browser_ready())
            screen_message(SCREEN_SHOW);
        uint32_t now = osos_usec();
#if defined(CFW_DEBUG_UI)
        if (ready() && dac.screen && now - dac.debug_shown >= 1000000u) {
            dac.debug_shown = now;
            screen_message(SCREEN_REFRESH);   /* the debug line */
        }
#endif
        if (now - last < 10000000u)
            continue;
        last = now;
        if (ready() && dac.screen_wanted) {
            void *power = ((void *(*)(void))OSOS_POWER_CTX)();
            if (power)
                ((void (*)(void *, uint32_t))OSOS_POWER_POST_EVENT)(power, OSOS_POWER_EVENT_USER_ACTIVITY);
        }
    }
}

/* UAC1 status interrupt: {pending, from the AC interface; unit 3} makes the
 * host re-read the Feature Unit (Linux: snd_usb_mixer_notify_id). Sent from
 * its own task: the write waits until the host polls. */
static void notify_task(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    for (;;) {
        osos_task_sleep(2);
        if (!ready() || !dac.status_ready || !dac.status_pending)
            continue;
        dac.status_pending = 0;
        void *device = *(void *volatile *)(OSOS_USBDAC_STREAM_STATE + 4);
        if (!device)
            continue;
        dac.status_word[0] = 0x80;
        dac.status_word[1] = FU_ID;
        uint32_t done = 0;
        ((int (*)(void *, uint32_t, void *, uint32_t, uint32_t *, uint32_t))OSOS_USB_WRITE)(
            device, STATUS_EP, dac.status_word, 2, &done, 0);
        dac.status_sent++;
    }
}

/* Shown and dismissed at the app level, as the power code shows its charging
 * screen (PowerCtx +0xc8): app->vt[4](app, controller) presents it above the
 * navigator, app->vt[8](app) takes the top one away, no slide either way (a
 * navigator push / pop slid). Not before the UI is up: with the cable in at
 * boot the DAC connects while the UI is still being built (the awake task
 * retries until it is). */
static void screen_show(void)
{
    if (dac.screen || !osos_media_browser_ready())
        return;
    void *app = ((void *(*)(void))OSOS_UI_APP)();
    if (!app)
        return;
    screen_refresh();
    void *registry = ((void *(*)(void))OSOS_CONTROLLER_REGISTRY)();
    void *screen = ((void *(*)(void *, uint32_t, uint32_t, uint32_t))
                        OSOS_SCREEN_CONTROLLER_CREATE)(registry, CFW_DAC_Screen,
                                                       CFW_DAC_Layout, 0);
    ((void (*)(void *, void *))osos_method(app, 0x04))(app, screen);
    dac.screen = screen;
}

static void screen_hide(void)
{
    void *screen = dac.screen;
    dac.screen = 0;
    void *app = ((void *(*)(void))OSOS_UI_APP)();
    /* Only ours: app +4 is the app's top controller. */
    if (screen && app && *(void *volatile *)((uint8_t *)app + 4) == screen)
        ((void (*)(void *))osos_method(app, 0x08))(app);
}

/* UI task, on connecting as a DAC: pause the iPod's own playback, as disk
 * mode stops it (the host's stream takes the output). HandleAudioPlayPause
 * toggles loaded audio only (stopped or video, it opens Now Playing), so
 * only while audio plays: the same test as bt.c's audio_key. */
static void pause_playback(void)
{
#if defined(OSOS_HANDLE_AUDIO_PLAYPAUSE) && defined(OSOS_PLAYER_INSTANCE)
    void *player = osos_player_peek();
    if (!player || osos_player_state(player) != 1)
        return;
    if (((uint32_t (*)(void *))osos_method(player, OSOS_PLAYER_VT_MEDIA_KIND))(player) != 0)
        return;
    ((void (*)(void *))OSOS_HANDLE_AUDIO_PLAYPAUSE)(0);
#endif
}

static int screen_handler(uint32_t *message, void *arg)
{
    (void)arg;
    if (message[1] == SCREEN_SHOW) {
        if (dac.screen_wanted)
            pause_playback();
        screen_show();
    }
    else if (message[1] == SCREEN_HIDE)
        screen_hide();
    else if (dac.screen)
        screen_refresh();
    return 1;
}

/* UI task: `levels` (of the iPod's volume) as the host's volume keys, 2 % of
 * its range each on Windows; the host then sets the iPod's volume. */
static void wheel_keys(void *volume, int32_t levels)
{
    int32_t level = (int32_t)osos_volume_level(volume), top = (int32_t)osos_volume_max(volume);
    int32_t key = top >= 100 ? top / 50 : 2;
    if ((dac.wheel_rest < 0) != (levels < 0))
        dac.wheel_rest = 0;
    dac.wheel_rest += levels;
    int32_t keys = dac.wheel_rest / key;
    if (!keys)
        return;
    dac.wheel_rest -= keys * key;
    uint32_t flags = cfw_irq_save();
    int32_t waiting = dac.hid_volume + keys;
    dac.hid_volume = waiting > 50 ? 50 : waiting < -50 ? -50 : waiting;
    cfw_irq_restore(flags);
    if (keys > 0 ? level < top : level > 0) /* else there is nothing to set */
        cfw_dac_host_keyed(&dac.host, osos_usec(), dac.volume_sets);
}

/* The wheel on the DAC screen (UI task): the iPod volume, 8 of 256 a step,
 * without the stock volume overlay; the host reads it back (GET_CUR), or
 * gets volume keys when it is one that doesn't (usb_dac_host.h). */
static void screen_wheel(uint32_t argument)
{
    dac.wheels++;
    void *event = (void *)(uintptr_t)argument;
    if (!event || !((int (*)(void *))OSOS_WHEEL_EVENT_IS_MOVE)(event))
        return;
    int32_t delta = *(volatile int32_t *)((uint8_t *)event + 0xc);
    dac.wheel_last = (uint32_t)delta;
    if (!delta)
        return;
    void *volume = osos_volume_peek();
    if (!volume)
        return;
    if (dac.host.way == CFW_DAC_HOST_KEYS && dac.hid_ready) {
        wheel_keys(volume, delta * 2);
        return;
    }
    int32_t level = (int32_t)osos_volume_level(volume) + delta * 2;
    int32_t top = (int32_t)osos_volume_max(volume);
    level = level < 0 ? 0 : level > top ? top : level;
    osos_volume_set(volume, (uint32_t)level, 0);
    notify_value(CFW_DAC_Volume_Value);
    tell_host();
}

/* UI task, once: the port the USB task posts volume changes to. */
static void link_ui_task(void)
{
    void *port = osos_task_port();
    if (!port || port == dac.ui_port)
        return;
    osos_message_add_handler(CFW_MESSAGE_DAC_VOLUME, volume_handler, 0);
    osos_message_add_handler(CFW_MESSAGE_DAC_SCREEN, screen_handler, 0);
    dac.ui_port = port;
    if (!dac.awake_task)
        dac.awake_task = osos_task_spawn("CFWD", awake_task, 0x20, 0x400) != 0;
    if (!dac.notify_task)
        dac.notify_task = osos_task_spawn("CFWN", notify_task, 0x20, 0x400) != 0;
    if (!dac.hid_task)
        dac.hid_task = osos_task_spawn("CFWH", hid_task, 0x20, 0x400) != 0;
    if (dac.screen_wanted)
        screen_message(SCREEN_SHOW);   /* connected before the UI task was linked */
}

/* Any task: queue a screen step on the UI task (dropped before the link;
 * the link shows a wanted screen itself). */
static void screen_message(uint32_t what)
{
    void *port = dac.ui_port;
    if (!port)
        return;
    uint32_t message[7] = {CFW_MESSAGE_DAC_SCREEN, what, 0, 0, 0, 0, 0};
    osos_message_post(port, port, message);
}

/* USB task: the host's level for Volume_Set on the UI task. Volume_Set
 * (0x08155568) writes the codec over I2C twice and marks Preferences dirty;
 * a slider drag sends hundreds of SET_CURs (1506 in one test), so at most one
 * message is queued and it applies the latest level (dac.pending_level). */
static void post_volume(uint32_t level)
{
    (void)level;
    void *port = dac.ui_port;
    if (!port || dac.volume_queued)
        return;
    dac.volume_queued = 1;
    uint32_t message[7] = {CFW_MESSAGE_DAC_VOLUME, 0, 0, 0, 0, 0, 0};
    if (!osos_message_post(port, port, message))
        dac.volume_queued = 0;
}

/* cfw_settings_property: the resource bank is live (UI task). Idempotent. */
void cfw_usbdac_settings_init(void *model)
{
    if (!ready())
        return;
    if (model)
        dac.settings_model = model;
    link_ui_task();
#if !defined(CFW_PLUGIN)
    if (dac.rendered)
        return;
    dac.rendered = 1;
    render();
#endif
}

static int action_is(const char *action, const char *name)
{
    for (uint32_t i = 0;; i++) {
        if (action[i] != name[i])
            return 0;
        if (!name[i])
            return 1;
    }
}

static void screen_wheel(uint32_t argument);

/* cfw_settings_action and Backlight's screen class: CFW_DAC_* actions.
 * Returns 1 when handled (always: they are ours). */
int cfw_usbdac_action(const char *action, uint32_t argument)
{
    if (argument == OSOS_ACTION_SUPPORT_QUERY || !ready())
        return 1;
#if !defined(CFW_PLUGIN)
    if (action_is(action, "CFW_DAC_Enabled_Toggle")) {
        set_enabled(!cfw_usbdac_enabled());
        render();
    } else
#endif
    if (action_is(action, "CFW_DAC_Wheel")) {
        screen_wheel(argument);
    } else if (action_is(action, "CFW_DAC_PlayPause")) {
        hid_key(HID_PLAYPAUSE);
    } else if (action_is(action, "CFW_DAC_Next")) {
        hid_key(HID_NEXT);
    } else if (action_is(action, "CFW_DAC_Prev")) {
        hid_key(HID_PREV);
    } else if (action_is(action, "CFW_DAC_Select")) {
        /* Mute on the iPod: the same digital mute as the host's (the iPod
         * volume stays); the host re-reads the Feature Unit's mute, or mutes
         * itself by its key and sets ours. */
        if (dac.host.way == CFW_DAC_HOST_KEYS && dac.hid_ready) {
            hid_key(HID_MUTE);
            cfw_dac_host_keyed(&dac.host, osos_usec(), dac.volume_sets);
            return 1;
        }
        dac.muted = !dac.muted;
        tell_host();
        if (dac.screen)
            screen_refresh();
    }
    /* CFW_DAC_Menu: nothing, the screen holds the iPod like disk mode. */
    return 1;
}

/* The bar's source. A 'Cntl' property is answered with a pointer to
 * {value, minimum, maximum}: the bar's update (vtable +0xd4, 0x082042d8)
 * reads all three and sets them (+0x118 value, +0x11c min, +0x120 max);
 * DiskModeModel_GetProperty answers model + 0x24 (+0x24 progress, +0x2c the
 * total of its stages). A lone int left min and max to whatever followed it
 * in memory: the bar jumped. Here: the iPod level, 0, the iPod's ceiling. */
static volatile int32_t bar_control[3];

/* cfw_settings_property: the DAC screen's volume bar ('Cntl'). */
int cfw_usbdac_property(uint32_t type, uint32_t property, uintptr_t *out)
{
    if (!ready())
        return 0;
    /* The screen's lines: their Str (set_text rewrites it), as
     * DiskModeModel_GetProperty answers its texts. */
    if (property == CFW_DAC_Status_Value || property == CFW_DAC_Format_Value
#if defined(CFW_DEBUG_UI)
        || property == CFW_DAC_Debug_Value
#endif
    ) {
        if (type != 0x53747220u /* 'Str ' */)
            return 0;
        const char *text = osos_localized_string(property);
        if (!text)
            return 0;
        *out = (uintptr_t)text;
        return 1;
    }
    if (property != CFW_DAC_Volume_Value)
        return 0;
    dac.bar_asks++;
    dac.bar_type = type;
    if (type != 0x436e746cu /* 'Cntl' */)
        return 0;
    void *volume = osos_volume_peek();
    /* Muted: empty (the level itself stays, and comes back on unmute). */
    bar_control[0] = volume && !dac.muted ? (int32_t)osos_volume_level(volume) : 0;
    bar_control[1] = 0;
    bar_control[2] = volume ? (int32_t)osos_volume_max(volume) : 0x100;
    *out = (uintptr_t)bar_control;
    dac.bar_reads++;
    return 1;
}

#if !defined(CFW_PLUGIN) /* a plugin's actions of that class come through the core */
typedef int (*backlight_action_fn)(void *controller, const char *action, uint32_t argument);

/* Backlight's screen class drops actions it does not know; ours go to
 * cfw_usbdac_action, the rest to the class. */
PATCH_ARM int cfw_usbdac_backlight_action(void *controller, const char *action, uint32_t argument)
{
    if (action && action[0] == 'C' && action[1] == 'F' && action[2] == 'W' && action[3] == '_' &&
        action[4] == 'D' && action[5] == 'A' && action[6] == 'C' && action[7] == '_')
        return cfw_usbdac_action(action, argument);
    return ((backlight_action_fn)OSOS_USBDAC_BACKLIGHT_ACTION)(controller, action, argument);
}
#endif

/* --- the endpoint ------------------------------------------------------ */

ARM_CODE static void dcache_invalidate(const void *data, uint32_t bytes)
{
    uintptr_t line = (uintptr_t)data & ~31u, end = (uintptr_t)data + bytes;
    for (; line < end; line += 32)
        __asm__ volatile("mcr p15, 0, %0, c7, c6, 1" : : "r"(line) : "memory");
}

/* Arm EP1 OUT for one packet into `buffer`, for the next (micro)frame. */
static void arm(uint8_t *buffer)
{
    DOEPTSIZ = (1u << 19) | dac.mps;
    DOEPDMA = (uint32_t)(uintptr_t)buffer;
    uint32_t parity = (DSTS & 0x100) ? CTL_SETEVEN : CTL_SETODD;
    DOEPCTL = CTL_EPENA | CTL_CNAK | parity | CTL_ISO | CTL_ACTIVE | dac.mps;
    dac.armed = 1;
}

static void take(const uint8_t *data, uint32_t length)
{
    uint32_t frame = (DSTS >> 8) & 0x3fff;
    if (dac.packets && ((frame - dac.last_frame) & 0x3fff) != 1)
        dac.gaps++;
    dac.last_frame = frame;
    dac.packets++;
    dac.bytes += length;
    if (!length)
        dac.empty++;
    if (length && (!dac.short_min || length < dac.short_min))
        dac.short_min = length;
    if (length > dac.long_max)
        dac.long_max = length;
    uint32_t peak = dac.peak;
    for (uint32_t i = 0; i + 1 < length; i += 2) {
        int32_t sample = (int16_t)(data[i] | (data[i + 1] << 8));
        uint32_t level = sample < 0 ? (uint32_t)-sample : (uint32_t)sample;
        if (level > peak)
            peak = level;
    }
    dac.peak = peak;
    if (!dac.sink || !length)
        return;
    uint32_t used = dac.ring_write - dac.ring_read;
    if (length > RING_BYTES - used) {
        dac.overruns++;
        return;
    }
    uint32_t at = dac.ring_write;
    for (uint32_t i = 0; i < length; i++)
        dac_ring[(at + i) & (RING_BYTES - 1)] = data[i];
    dac.ring_write = at + length;
}

/* The first endpoint that can do OUT (GHWCFG1) and exists (GHWCFG2
 * NumDevEps), except the HID's; 0 if none. The registers read 0 while the
 * core is not clocked (at connect, when OSOS sets the configurations up):
 * then EP_DEFAULT, the one this S5L8702 reports (GHWCFG1 0x264: EP2 OUT). */
enum { EP_DEFAULT = 2 };

static uint8_t pick_endpoint(void)
{
    uint32_t directions = GHWCFG1, count = (GHWCFG2 >> 10) & 15;
    if (!GHWCFG2)
        return EP_DEFAULT;
    for (uint32_t n = 1; n <= count; n++) {
        uint32_t direction = (directions >> (2 * n)) & 3;
        if (n != EP_HID && (direction == 0 || direction == 2))
            return (uint8_t)n;
    }
    return 0;
}

ARM_CODE static void complete(void);

/* Interrupt context, before OSOS's own handler. */
static void service(void)
{
    if (!ready())
        return;
    dac.calls++;
    dac.daint_seen |= DAINT;
    if (!dac.configured || !dac.ep || !(DAINT & DAINT_EP_OUT))
        return;
    uint32_t status = DOEPINT;
    DOEPINT = status;
    dac.irqs++;
    dac.int_bits |= status;
    if (status & INT_XFERCOMPL)
        complete();
}

/* Interrupt context, after OSOS's own handler. Dwc_HandleInterrupt
 * (0x080767b8) runs EP0's requests (0x080e4cbc) and its IN loop first,
 * then reads DAINT again and acks DOEPINT on every OUT endpoint from 1 up:
 * a packet that lands on ours after service() looked is acked there and its
 * XferCompl never reaches us. The core clears EPENA when the transfer
 * completes, so an armed transfer with EPENA clear has completed, whoever
 * acked it. Probe (2bf959af, silent after 27 min of volume changes):
 * DOEPCTL 0x68020 (EPENA 0), DOEPINT 0, DOEPTSIZ pktcnt 0 with 24 bytes in. */
static void reclaim(void)
{
    if (!ready() || !dac.configured || !dac.ep || !dac.armed)
        return;
    if ((DOEPCTL & CTL_EPENA) || (DOEPINT & INT_XFERCOMPL))
        return;                 /* still waiting, or service() gets it next */
    dac.reclaimed++;
    complete();
}

ARM_CODE static void complete(void)
{
    dac.armed = 0;
    uint32_t length = dac.mps - (DOEPTSIZ & 0x7ffffu);
    uint8_t *done = dac_buffers[dac.current];
    if (dac.streaming) {
        dac.current ^= 1;
        arm(dac_buffers[dac.current]);
    }
    dcache_invalidate(done, BUF_BYTES);
    take(done, length > dac.mps ? 0 : length);
}

typedef void (*irq_fn)(uint32_t, uint32_t, uint32_t, uint32_t);

PATCH_ARM void cfw_usbdac_irq(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    service();
    ((irq_fn)OSOS_USBDAC_IRQ_HANDLER)(a0, a1, a2, a3);
    reclaim();
}

/* Disable the OUT endpoint the way the DWC databook says: global OUT NAK,
 * wait for it, EPDIS + SNAK, wait for "disabled", end the global NAK.
 * Probe 1b set EPDIS alone: it never completed and EPENA stayed set, so no
 * later start armed the endpoint. Interrupts off; every wait is bounded. */
static void disable_endpoint(void)
{
    dac.armed = 0;
    if (!(DOEPCTL & CTL_EPENA))
        return;
    DCTL |= DCTL_SGOUTNAK;
    for (uint32_t i = 0; i < SPIN && !(GINTSTS & GINT_GOUTNAKEFF); i++)
        ;
    DOEPCTL |= CTL_EPDIS | CTL_SNAK;
    for (uint32_t i = 0; i < SPIN && !(DOEPINT & INT_EPDISABLED); i++)
        ;
    DOEPINT = INT_EPDISABLED | INT_XFERCOMPL;
    DCTL |= DCTL_CGOUTNAK;
    if (DOEPCTL & CTL_EPENA)
        dac.stuck++;
}

/* --- the sink: the I2S output device ---------------------------------- */

typedef void (*fill_fn)(uint32_t frames, void **out);
typedef int (*device_fn)(void *device);
typedef int (*format_fn)(void *device, const uint32_t *format);

static void *i2s_device(void)
{
    return ((void *(*)(void))OSOS_USBDAC_I2S_GET_INSTANCE)();
}

static uintptr_t device_slot(void *device, uint32_t offset)
{
    return (*(uintptr_t **)device)[offset / 4];
}

static void device_restart(void *device, uint32_t rate, int was_running)
{
    const uint32_t format[3] = {rate, 16, 2};
    if (was_running)
        ((device_fn)device_slot(device, 0x10))(device);           /* Stop */
    ((format_fn)device_slot(device, 0x30))(device, format);       /* SetFormat */
    ((device_fn)device_slot(device, 0x0c))(device);               /* Start */
}

static int engine_idle(void)
{
    return ((volatile uint8_t *)OSOS_USBDAC_AUDIO_POWER_STATE)[1] != 0;
}

/* USB task. The device is stopped while the engine is idle, running
 * otherwise; either way Stop and Start stay paired. */
static void sink_start(void)
{
    if (dac.sink)
        return;
    dac.ring_read = dac.ring_write = 0;
    dac.primed = 0;
    dac.own_device = (uint8_t)engine_idle();
    dac.sink = 1;
    device_restart(i2s_device(), stream_rate(), !dac.own_device);
}

static void sink_stop(void)
{
    if (!dac.sink)
        return;
    dac.sink = 0;
    void *device = i2s_device();
    if (dac.own_device && engine_idle())
        ((device_fn)device_slot(device, 0x10))(device);           /* back to idle */
    else
        device_restart(device, 44100, 1);   /* the mixer's rate (PoC: assumed) */
}

ARM_CODE static void dcache_clean(const void *data, uint32_t bytes)
{
    uintptr_t line = (uintptr_t)data & ~31u, end = (uintptr_t)data + bytes;
    for (; line < end; line += 32)
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" : : "r"(line) : "memory");
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0) : "memory");
}

static void ring_copy(uint8_t *to, uint32_t bytes)
{
    uint32_t at = dac.ring_read;
    for (uint32_t i = 0; i < bytes; i++)
        to[i] = dac_ring[(at + i) & (RING_BYTES - 1)];
    dac.ring_read = at + bytes;
}

/* I/O task: one block of 16-bit stereo for the I2S DMA. */
#if defined(CFW_PLUGIN)
/* The core's audio source (plugin.h): 0, the mixer's block, while the DAC
 * has no sink. */
PATCH_ARM static int dac_source(uint32_t frames, void **out)
{
    if (!ready() || !dac.sink)
        return 0;
#else
PATCH_ARM void cfw_usbdac_fill(uint32_t frames, void **out)
{
    if (!ready() || !dac.sink) {
        fill_fn stock = (fill_fn)usbdac_stock_fill;
        if (stock) {
            stock(frames, out);
#if defined(CFW_FEATURE_WAVEFORM)
            cfw_waveform_audio_block(*out, frames);   /* a track without a waveform learns one from what plays */
#endif
        }
        return;
    }
#endif
    uint8_t *block = dac_blocks[dac.block];
    dac.block = (uint8_t)((dac.block + 1) % BLOCKS);
    uint32_t want = frames * 4 > BLOCK_BYTES ? BLOCK_BYTES : frames * 4;
    uint32_t level = dac.ring_write - dac.ring_read;
    if (!dac.primed && level >= PRIME_BYTES)
        dac.primed = 1;
    if (!dac.primed || level < want) {
        if (dac.primed) {
            dac.underruns++;
            dac.primed = 0;
        }
        dac.silent++;
        for (uint32_t i = 0; i < want; i++)
            block[i] = 0;
    } else if (level > HIGH_BYTES) {
        ring_copy(block, want);
        dac.ring_read += 4;                       /* drop a frame */
        dac.drops++;
    } else if (level < LOW_BYTES && want >= 8) {
        ring_copy(block, want - 4);
        for (int i = 0; i < 4; i++)               /* repeat the last frame */
            block[want - 4 + i] = block[want - 8 + i];
        dac.repeats++;
    } else {
        ring_copy(block, want);
    }
    if (dac.muted)                  /* host mute: silence, the iPod volume stays */
        for (uint32_t i = 0; i < want; i++)
            block[i] = 0;
    dcache_clean(block, want);
    dac.blocks++;
    *out = block;
#if defined(CFW_PLUGIN)
    return 1;
}
#else
}

typedef int (*set_fill_fn)(void *device, void *fill);

/* I2S device +8: keep the caller's fill, hand the device ours (0 stays 0). */
PATCH_ARM int cfw_usbdac_set_fill(void *device, void *fill)
{
    usbdac_stock_fill = fill;
    return ((set_fill_fn)OSOS_I2S_SET_FILL)(device, fill ? (void *)cfw_usbdac_fill : 0);
}
#endif

typedef void (*idle_fn)(uint32_t);

/* The player's idle / wake: not while the DAC has the device. */
PATCH_ARM void cfw_usbdac_enter_idle(uint32_t on)
{
    if (ready() && dac.sink)
        return;
    ((idle_fn)OSOS_USBDAC_ENTER_IDLE)(on);
}

PATCH_ARM void cfw_usbdac_exit_idle(uint32_t on)
{
    if (ready() && dac.sink)
        return;
    ((idle_fn)OSOS_USBDAC_EXIT_IDLE)(on);
}

/* --- media keys: the HID interface as a Consumer Control ---------------- */

/* While the DAC is on, the accessory configuration's HID interface (iAP over
 * HID in stock) is a Consumer Control
 * instead: its interface block with our report descriptor's length, our
 * report descriptor, EP 0x83 set up as the stock on_configured does (without
 * starting the iAP transport). Report: one byte, HID_* bits: Play/Pause
 * (0xCD), Next (0xB5), Previous (0xB6), Volume Up (0xE9), Volume Down (0xEA),
 * Mute (0xE2); a key is a press then a release. */
static const uint8_t hid_report_descriptor[] = {
    0x05, 0x0C,       /* Usage Page (Consumer) */
    0x09, 0x01,       /* Usage (Consumer Control) */
    0xA1, 0x01,       /* Collection (Application) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x01,       /*   Logical Maximum (1) */
    0x75, 0x01,       /*   Report Size (1) */
    0x95, 0x06,       /*   Report Count (6) */
    0x09, 0xCD,       /*   Usage (Play/Pause) */
    0x09, 0xB5,       /*   Usage (Scan Next Track) */
    0x09, 0xB6,       /*   Usage (Scan Previous Track) */
    0x09, 0xE9,       /*   Usage (Volume Increment) */
    0x09, 0xEA,       /*   Usage (Volume Decrement) */
    0x09, 0xE2,       /*   Usage (Mute) */
    0x81, 0x02,       /*   Input (Data, Variable, Absolute) */
    0x95, 0x02,       /*   Report Count (2) */
    0x81, 0x03,       /*   Input (Constant): padding to a byte */
    0xC0,             /* End Collection */
};

static uint8_t hid_block[HID_BLOCK_MAX];
static uint32_t hid_block_length;
static uint8_t hid_report[4] __attribute__((aligned(4)));

typedef uint8_t *(*hid_descriptor_fn)(void *, uint32_t *, uint32_t, uint32_t);
typedef uint8_t *(*hid_class_fn)(void *, uint32_t, uint32_t *, uint32_t);
typedef int (*hid_configured_fn)(void *, uint32_t);
typedef void (*hid_reset_fn)(void *);
typedef int (*hid_request_fn)(void *, const uint8_t *);
typedef void *(*hid_buffer_fn)(void *, const uint8_t *, uint32_t);
typedef int (*hid_out_fn)(void *, const uint8_t *, uint32_t);

/* The HID descriptor inside the block: after the interface descriptor
 * (0x08208d28 finds it the same way), 0 when the block is not as expected. */
static uint8_t *hid_class_descriptor(void)
{
    if (hid_block_length < 18)
        return 0;
    uint32_t at = hid_block[0];
    if (at + 9 > hid_block_length || hid_block[at + 1] != 0x21)
        return 0;
    return hid_block + at;
}

PATCH_ARM uint8_t *cfw_usbdac_hid_descriptor(void *self, uint32_t *length, uint32_t hs,
                                             uint32_t interface)
{
    uint8_t *block = ((hid_descriptor_fn)OSOS_USBDAC_HID_GET_DESCRIPTOR)(self, length, hs,
                                                                         interface);
    if (!block || !ready() || !dac.active || *length > HID_BLOCK_MAX)
        return block;
    for (uint32_t i = 0; i < *length; i++)
        hid_block[i] = block[i];
    hid_block_length = *length;
    uint8_t *hid = hid_class_descriptor();
    if (!hid)
        return block;
    hid_block[6] = 0;   /* bInterfaceSubClass, bInterfaceProtocol: none */
    hid_block[7] = 0;
    hid[7] = sizeof(hid_report_descriptor);   /* wDescriptorLength */
    hid[8] = 0;
    return hid_block;
}

PATCH_ARM uint8_t *cfw_usbdac_hid_class_descriptor(void *self, uint32_t type,
                                                   uint32_t *length, uint32_t hs)
{
    if (ready() && dac.active) {
        uint8_t *hid = hid_class_descriptor();
        if (type == 0x22 && hid) {
            *length = sizeof(hid_report_descriptor);
            return (uint8_t *)hid_report_descriptor;
        }
        if (type == 0x21 && hid) {
            *length = hid[0];
            return hid;
        }
    }
    return ((hid_class_fn)OSOS_USBDAC_HID_CLASS_DESCRIPTOR)(self, type, length, hs);
}

PATCH_ARM int cfw_usbdac_hid_on_configured(void *self, uint32_t hs)
{
    uint8_t *hid = hid_class_descriptor();
    if (!ready() || !dac.active || !hid)
        return ((hid_configured_fn)OSOS_USBDAC_HID_ON_CONFIGURED)(self, hs);
    /* As the stock one: interrupt, the endpoint descriptor's packet size. */
    const uint8_t *endpoint = hid + hid[0];
    uint32_t mps = (endpoint[4] | (endpoint[5] << 8)) & 0x3ff;
    void *device = *(void *volatile *)((uint8_t *)self + 0xc);
    dac.hid_ready = 0;
    dac.hid_keys = 0;
    if (!device ||
        ((int (*)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t))
             OSOS_USB_CONFIGURE_ENDPOINT)(device, HID_EP, 3, mps ? mps : 8, 1, 0) == -1)
        return 0;
    ((void (*)(void *, uint32_t))OSOS_USB_START_ENDPOINT)(device, HID_EP);
    dac.hid_ready = 1;
    return 1;
}

PATCH_ARM void cfw_usbdac_hid_reset(void *self)
{
    if (ready() && dac.hid_ready) {
        dac.hid_ready = 0;
        void *device = *(void *volatile *)((uint8_t *)self + 0xc);
        if (device)
            ((void (*)(void *, uint32_t))OSOS_USB_STOP_ENDPOINT)(device, HID_EP);
        return;   /* the iAP transport never started */
    }
    ((hid_reset_fn)OSOS_USBDAC_HID_RESET)(self);
}

/* No-data class requests: SET_IDLE (0x0a) and SET_PROTOCOL (0x0b), both
 * fine for a report-protocol device that sends only on a change. */
PATCH_ARM int cfw_usbdac_hid_request(void *self, const uint8_t *setup)
{
    if (ready() && dac.active)
        return setup[1] == 0x0a || setup[1] == 0x0b;
    return ((hid_request_fn)OSOS_USBDAC_HID_REQUEST)(self, setup);
}

/* SET_REPORT carries the host's iAP in stock: refused while the DAC is on. */
PATCH_ARM void *cfw_usbdac_hid_out_buffer(void *self, const uint8_t *setup, uint32_t length)
{
    if (ready() && dac.active)
        return 0;
    return ((hid_buffer_fn)OSOS_USBDAC_HID_OUT_BUFFER)(self, setup, length);
}

PATCH_ARM int cfw_usbdac_hid_out_request(void *self, const uint8_t *setup, uint32_t received)
{
    if (ready() && dac.active)
        return -2;
    return ((hid_out_fn)OSOS_USBDAC_HID_OUT_REQUEST)(self, setup, received);
}

/* UI task: a key for the host. */
static void hid_key(uint8_t key)
{
    if (dac.hid_ready)
        dac.hid_keys |= key;
}

/* Its own task: a write waits until the host polls EP 0x83 (Linux polls a
 * HID interrupt endpoint only while something has the device open), and it
 * must not hold up the volume notifications. */
static void hid_task(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    for (;;) {
        osos_task_sleep(2);
        if (!ready() || !dac.hid_ready || !(dac.hid_keys || dac.hid_volume))
            continue;
        uint32_t flags = cfw_irq_save();
        uint8_t keys = dac.hid_keys;
        dac.hid_keys = 0;
        if (dac.hid_volume > 0) { /* one press each */
            keys |= HID_LOUDER;
            dac.hid_volume--;
        } else if (dac.hid_volume < 0) {
            keys |= HID_QUIETER;
            dac.hid_volume++;
        }
        cfw_irq_restore(flags);
        void *device = *(void *volatile *)(OSOS_USBDAC_STREAM_STATE + 4);
        if (!device)
            continue;
        for (int release = 0; release < 2; release++) {
            hid_report[0] = release ? 0 : keys;
            uint32_t done = 0;
            ((int (*)(void *, uint32_t, void *, uint32_t, uint32_t *, uint32_t))OSOS_USB_WRITE)(
                device, HID_EP, hid_report, 1, &done, 0);
        }
        dac.hid_sent++;
    }
}

/* --- stream start / stop (USB task) ------------------------------------ */

static void start(void)
{
    uint32_t flags = cfw_irq_save();
    int started = 0;
    if (!dac.streaming) {
        dac.starts++;
        disable_endpoint();
        dac.current = 0;
        dcache_invalidate(dac_buffers, sizeof(dac_buffers));
        dac.streaming = 1;
        arm(dac_buffers[0]);
        started = 1;
    }
    cfw_irq_restore(flags);
    if (started) {
        sink_start();
        screen_message(SCREEN_REFRESH);
    }
}

static void stop(void)
{
    uint32_t flags = cfw_irq_save();
    dac.streaming = 0;
    disable_endpoint();
    cfw_irq_restore(flags);
    sink_stop();
    screen_message(SCREEN_REFRESH);
}

/* --- Audio Control / Audio Streaming handler slots ---------------------- */

typedef uint8_t *(*descriptor_fn)(void *, uint32_t *, uint32_t, uint32_t);

static void put16(uint8_t *at, uint32_t value)
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
}

/* As a DAC the iPod enumerates as 05ac:1361: Apple's vendor, the iPod
 * Classic's product (0x1261) + 0x100, an ID usb.ids lists for no Apple
 * product (provisional; the release ID is not decided). Not 0x12xx: Linux's
 * apple-mfi-fastcharge binds 05ac:1200..12ff devices and keeps its state in
 * the usb_device's drvdata, which snd-usb-audio overwrites with its card
 * (sound/usb/card.c), so every unplug of an audio session oopsed in
 * mfi_fc_disconnect (2026-11-16). Disk
 * mode keeps the stock IDs. */
static void set_device_ids(int dac_ids)
{
    volatile uint8_t *ids = (volatile uint8_t *)OSOS_USBDAC_DEVICE_DESCRIPTOR + 8;
    if (!dac.ids_saved) {
        for (int i = 0; i < 4; i++)
            dac.stock_ids[i] = ids[i];
        dac.ids_saved = 1;
    }
    /* idVendor 0x05ac, idProduct 0x1361, little-endian. */
    static const uint8_t dac_device_ids[4] = {0xac, 0x05, 0x61, 0x13};
    for (int i = 0; i < 4; i++)
        ids[i] = dac_ids ? dac_device_ids[i] : dac.stock_ids[i];
}

typedef void (*device_void_fn)(void *);

/* The core init's DCFG write (OSOS_USBDAC_DCFG_INIT: DCFG = 0x40804, device
 * speed 00 = high speed), then, in DAC mode, device speed 01: full speed on
 * the high-speed PHY. It runs inside UsbDevice_SetupConfigurations after our
 * wrapper latched dac.active and before the soft connect, so the host
 * enumerates a full-speed device: Audio Class 1 as the class defines it, one
 * packet per 1 ms frame (MPS_FS), which macOS's usbaudiod requires (at high
 * speed, 32 bytes a microframe: "noAvailableFormat"). Disk mode: unchanged. */
#if defined(OSOS_USBDAC_DCFG_INIT)
PATCH_ARM void cfw_usbdac_dcfg_init(void *dwc)
{
    ((device_void_fn)OSOS_USBDAC_DCFG_INIT)(dwc);
    if (ready() && dac.active)
        DCFG = (DCFG & ~3u) | 1u;
}
#endif


/* UsbDeviceTask_Main: the cable came out. Hide the DAC screen. */
PATCH_ARM void cfw_usbdac_disconnect(void *device)
{
    if (ready() && dac.screen_wanted) {
        dac.screen_wanted = 0;
        screen_message(SCREEN_HIDE);
    }
    ((device_void_fn)OSOS_USBDAC_DISCONNECT)(device);
}

typedef int (*setup_fn)(void *, uint32_t);

/* Each connect: latch the setting; On, offer only the accessory
 * configuration (the stock path for an accessory-only host). */
PATCH_ARM int cfw_usbdac_setup_configurations(void *device, uint32_t accessory_only)
{
    if (ready()) {
        dac.setups++;
        dac.ep = pick_endpoint();
        dac.active = (uint8_t)(cfw_usbdac_enabled() && dac.ep);
        dac.bt_rate = (uint8_t)(dac.active && bluetooth_on());
        dac.rate = 0;   /* the host sets it again; until then, the default */
        cfw_dac_host_reset(&dac.host); /* maybe another host */
        dac.asked = 0;
        dac.hid_volume = 0;
        set_device_ids(dac.active);
        dac.screen_wanted = dac.active;
        if (dac.active)
            screen_message(SCREEN_SHOW);
        if (dac.active)
            accessory_only = *(volatile uint8_t *)OSOS_USBDAC_CONFIG_INVERT ? 0 : 1;
    }
    if (ready())
        dac.setup_arg = accessory_only;
    return ((setup_fn)OSOS_USBDAC_SETUP_CONFIGURATIONS)(device, accessory_only);
}

PATCH_ARM uint8_t *cfw_usbdac_ctl_descriptor(void *self, uint32_t *length, uint32_t hs,
                                             uint32_t interface)
{
    uint8_t *table = ((descriptor_fn)OSOS_USBDAC_CTL_GET_DESCRIPTOR)(self, length, hs, interface);
    if (!table || !ready() || !dac.active)
        return table;
    /* The core is clocked now: the registers' answer. */
    uint8_t ep = pick_endpoint();
    if (ep)
        dac.ep = ep;
    /* Our copy (the stock table stays the stock microphone): USB streaming
     * IT 1 -> Feature Unit 3 (master mute + volume) -> headphones OT 2, no
     * associated terminals (as Linux's f_uac1). */
    uint8_t *ctl = dac_ctl_table;
    for (uint32_t i = 0; i < CTL_OT; i++)
        ctl[i] = table[i];
    static const uint8_t feature_unit[FU_BYTES] = {
        FU_BYTES, 0x24, 0x06, FU_ID, 1 /* source: IT */, 1 /* bControlSize */,
        0x03 /* master: mute, volume */, 0x00, 0x00 /* channels */, 0};
    for (uint32_t i = 0; i < FU_BYTES; i++)
        ctl[CTL_OT + i] = feature_unit[i];
    for (uint32_t i = CTL_OT; i < CTL_STOCK_BYTES; i++)
        ctl[FU_BYTES + i] = table[i];
    put16(ctl + CTL_HEADER_TOTAL, 0x1e + FU_BYTES);
    /* One endpoint: the status interrupt (UAC1 9-byte endpoint descriptor),
     * polled every 16 ms (full speed: 16 frames; high speed: 2^(8-1) x 125 us). */
    ctl[4] = 1;
    static const uint8_t status_ep[STATUS_EP_BYTES] = {9, 5, STATUS_EP, 3, 2, 0, 0, 0, 0};
    for (uint32_t i = 0; i < STATUS_EP_BYTES; i++)
        ctl[CTL_STOCK_BYTES + FU_BYTES + i] = status_ep[i];
    ctl[CTL_STOCK_BYTES + FU_BYTES + 6] = hs ? 8 : 16;
    put16(ctl + CTL_IT_TYPE, 0x0101);
    ctl[CTL_IT_ASSOC] = 0;
    put16(ctl + FU_BYTES + CTL_OT_TYPE, 0x0302);
    ctl[FU_BYTES + CTL_OT_ASSOC] = 0;
    ctl[FU_BYTES + CTL_OT_SOURCE] = FU_ID;
    *length = CTL_DAC_BYTES;
    return ctl;
}

PATCH_ARM uint8_t *cfw_usbdac_stream_descriptor(void *self, uint32_t *length, uint32_t hs,
                                                uint32_t interface)
{
    uint8_t *table =
        ((descriptor_fn)OSOS_USBDAC_STREAM_GET_DESCRIPTOR)(self, length, hs, interface);
    if (table && ready()) {
        uint8_t *ep = table + AS_EP;
        /* The stream links to its USB streaming terminal: the input
         * terminal (1) for playback, the stock output terminal (2). */
        table[AS_LINK] = dac.active ? 1 : 2;
        if (dac.active && dac.bt_rate && *length == AS_STOCK_BYTES &&
            table[AS_FORMAT] == AS_FORMAT_BYTES && table[AS_FORMAT + 7] == 9) {
            /* Bluetooth on: our copy, the format with 44.1 kHz alone (the
             * stock table stays as it is for disk mode's microphone). */
            uint8_t *copy = dac_stream_table;
            for (uint32_t i = 0; i < AS_FORMAT + 7; i++)
                copy[i] = table[i];
            copy[AS_FORMAT] = AS_ONE_RATE_FORMAT_BYTES;
            copy[AS_FORMAT + 7] = 1;   /* bSamFreqType: one rate */
            copy[AS_FORMAT + 8] = (uint8_t)BT_RATE;
            copy[AS_FORMAT + 9] = (uint8_t)(BT_RATE >> 8);
            copy[AS_FORMAT + 10] = (uint8_t)(BT_RATE >> 16);
            uint32_t at = AS_FORMAT + AS_ONE_RATE_FORMAT_BYTES;
            for (uint32_t i = AS_EP; i < AS_STOCK_BYTES; i++)
                copy[at + i - AS_EP] = table[i];
            table = copy;
            ep = table + at;
            *length = AS_ONE_RATE_BYTES;
        }
        if (dac.active) {
            ep[2] = dac.ep;
            ep[3] = 0x09; /* isochronous, adaptive */
            put16(ep + 4, hs ? MPS_HS : MPS_FS);
            ep[6] = 1;
        } else {
            ep[2] = EP_STOCK;
            ep[3] = 0x01; /* isochronous, no sync */
        }
    }
    return table;
}

PATCH_ARM int cfw_usbdac_owns_endpoint(void *self, uint32_t endpoint)
{
    (void)self;
    return endpoint == (ready() && dac.active ? dac.ep : EP_STOCK);
}

typedef int (*configured_fn)(void *, uint32_t);

/* SET_CONFIGURATION (2): set EP1 OUT up, inactive until alt 1. */
PATCH_ARM int cfw_usbdac_on_configured(void *self, uint32_t hs)
{
    if (!ready() || !dac.active)
        return ((configured_fn)OSOS_USBDAC_STREAM_ON_CONFIGURED)(self, hs);
    ((void (*)(uint32_t))OSOS_USBDAC_SET_PERF_BOOST)(1);
    uint32_t flags = cfw_irq_save();
    dac.hs = (uint8_t)(hs != 0);
    dac.mps = hs ? MPS_HS : MPS_FS;
    dac.streaming = 0;
    DOEPCTL = CTL_ISO | CTL_ACTIVE | CTL_SNAK | dac.mps;
    DOEPMSK |= INT_XFERCOMPL;
    DAINTMSK |= DAINT_EP_OUT;
    dac.configured = 1;
    cfw_irq_restore(flags);
    /* The status interrupt, set up as the HID sets up its EP 0x83. */
    void *device = *(void *volatile *)(OSOS_USBDAC_STREAM_STATE + 4);
    dac.status_ready = 0;
    if (device &&
        ((int (*)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t))
             OSOS_USB_CONFIGURE_ENDPOINT)(device, STATUS_EP, 3, 2, 1, 0) != -1) {
        ((void (*)(void *, uint32_t))OSOS_USB_START_ENDPOINT)(device, STATUS_EP);
        dac.status_ready = 1;
    }
    return 1;
}

typedef int (*reset_fn)(void *);

/* Unconfigure / reset: stop, then the stock path (perf boost off). */
PATCH_ARM int cfw_usbdac_reset(void *self)
{
    if (ready() && dac.configured) {
        stop();
        dac.configured = 0;
        if (dac.status_ready) {
            dac.status_ready = 0;
            void *device = *(void *volatile *)(OSOS_USBDAC_STREAM_STATE + 4);
            if (device)
                ((void (*)(void *, uint32_t))OSOS_USB_STOP_ENDPOINT)(device, STATUS_EP);
        }
    }
    return ((reset_fn)OSOS_USBDAC_STREAM_RESET)(self);
}

typedef int (*request_fn)(void *, const uint8_t *, uint32_t);

PATCH_ARM int cfw_usbdac_set_interface(void *self, const uint8_t *setup)
{
    if (!ready() || !dac.active)
        return ((request_fn)OSOS_USBDAC_STREAM_SET_INTERFACE)(self, setup, 0);
    if (setup[1] != 0x0b) /* SET_INTERFACE */
        return 0;
    uint32_t alt = setup[2] | (setup[3] << 8);
    if (alt == 1)
        start();
    else if (alt == 0)
        stop();
    else
        return 0;
    ((uint8_t *)self)[4] = (uint8_t)alt;
    return 1;
}

static int rate_supported(uint32_t rate)
{
    static const uint32_t rates[] = {8000, 11025, 12000, 16000, 22050,
                                     24000, 32000, 44100, 48000};
    for (uint32_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
        if (rates[i] == rate)
            return 1;
    return 0;
}

/* Endpoint class request: SET_CUR sampling frequency, data stage (3). */
PATCH_ARM int cfw_usbdac_endpoint_request(void *self, const uint8_t *setup, uint32_t stage)
{
    if (!ready() || !dac.active)
        return ((request_fn)OSOS_USBDAC_STREAM_ENDPOINT_REQUEST)(self, setup, stage);
    if (setup[3] != 1 || setup[1] != 1 || stage != 3)
        return -1;
    const uint8_t *data = *(const uint8_t *const *)((const uint8_t *)self + 0x18);
    uint32_t rate = data[0] | (data[1] << 8) | ((uint32_t)data[2] << 16);
    if (!rate_supported(rate) || (dac.bt_rate && rate != BT_RATE))
        return -1;
    volatile uint32_t *state = (volatile uint32_t *)OSOS_USBDAC_STREAM_STATE;
    state[0x10 / 4] = rate;
    state[0x14 / 4] = 0;
    dac.rate = rate;
    return 0;
}

/* --- volume, mute, sampling frequency (class requests) ----------------- */

enum {
    REQ_SET_CUR = 0x01, REQ_GET_CUR = 0x81, REQ_GET_MIN = 0x82,
    REQ_GET_MAX = 0x83, REQ_GET_RES = 0x84,
    CS_MUTE = 1, CS_VOLUME = 2,
    /* iPod level 0..0x100 <-> -64..0 dB, 0.25 dB a level (1/256 dB units) */
    DB_PER_LEVEL = 64,
    LEVEL_MAX = 0x100,
};

/* The iPod's own ceiling: Volume_GetMax, 0x100, or less with the volume
 * limit (and 0xd8 on this one): it is 0 dB, so the host's 100% is the iPod's
 * 100% (a 0x100 top capped the host's slider where the iPod clamped). */
static uint32_t level_top(void)
{
    void *volume = osos_volume_peek();
    uint32_t top = volume ? osos_volume_max(volume) : LEVEL_MAX;
    return top && top <= LEVEL_MAX ? top : LEVEL_MAX;
}

/* The curve hosts' sliders use: PipeWire / PulseAudio map position p to
 * amplitude p^3, i.e. 60 log10(p) dB. Level L of the iPod's top is position
 * L/top: dB = 60 log10(L / top), so slider and iPod move together over the
 * whole range (a linear 0.25 dB a level jumped from ~10% to 0 at the bottom).
 * Floor -127 dB (level 0, and what a level's dB would undershoot). */
enum { DB_FLOOR = -127 * 256 };

/* log2(x) in Q16, x >= 1. */
static int32_t log2_q16(uint32_t x)
{
    int32_t whole = 31;
    while (!(x & 0x80000000u)) {
        x <<= 1;
        whole--;
    }
    uint64_t m = x;            /* mantissa, Q31: 1.0 .. 2.0 */
    int32_t frac = 0;
    for (int bit = 15; bit >= 0; bit--) {
        m = (m * m) >> 31;
        if (m >= (1ull << 32)) {
            m >>= 1;
            frac |= 1 << bit;
        }
    }
    return (whole << 16) | frac;
}

static int32_t level_to_db(uint32_t level)
{
    uint32_t top = level_top();
    if (!level)
        return DB_FLOOR;
    if (level >= top)
        return 0;
    /* 60 log10(L/top) x 256 = 60 x 256 x log10(2) x log2(L/top) = 4624 log2 */
    int32_t diff = log2_q16(level) - log2_q16(top);          /* Q16, < 0 */
    int32_t db = (int32_t)(((int64_t)diff * 4624 - 32768) / 65536);
    return db < DB_FLOOR ? DB_FLOOR : db;
}

static uint32_t db_to_level(int32_t db)
{
    /* The level whose dB is nearest (the curve is monotonic, top <= 0x100). */
    uint32_t top = level_top(), best = 0;
    int32_t best_gap = 0x7fffffff;
    for (uint32_t level = 0; level <= top; level++) {
        int32_t gap = level_to_db(level) - db;
        gap = gap < 0 ? -gap : gap;
        if (gap < best_gap) {
            best_gap = gap;
            best = level;
        }
    }
    return best;
}

static uint32_t ipod_level(void)
{
    void *volume = osos_volume_peek();
    return volume ? osos_volume_level(volume) : 0;
}

/* GET_CUR volume: a SET_CUR still on its way to the UI task answers itself;
 * then the host's own value while the iPod is at the level it maps to (an
 * exact read-back); else the iPod's level (the wheel moved it). */
static int32_t current_db(void)
{
    if (dac.pending_level >= 0)
        return dac.pending_db;
    uint32_t level = ipod_level();
    if (dac.host_db_valid && db_to_level(dac.host_db) == level)
        return dac.host_db;
    return level_to_db(level);
}

/* A Feature Unit request (wIndex: unit 3, interface): its control and
 * channel, or 0 when it is not one we have (master mute / volume). */
static uint32_t fu_control(const uint8_t *setup)
{
    if (setup[5] != FU_ID || setup[2] != 0)
        return 0;
    return setup[3] == CS_MUTE || setup[3] == CS_VOLUME ? setup[3] : 0;
}

typedef uint8_t *(*in_request_fn)(void *, const uint8_t *, uint32_t *, uint8_t *);
typedef uint8_t *(*out_buffer_fn)(void *, const uint8_t *, uint32_t);

/* Audio Control +0x20: GET_CUR / MIN / MAX / RES. */
PATCH_ARM uint8_t *cfw_usbdac_ctl_in_request(void *self, const uint8_t *setup, uint32_t *length,
                                             uint8_t *reply)
{
    uint32_t control = ready() && dac.active ? fu_control(setup) : 0;
    if (!control)
        return ((in_request_fn)OSOS_USBDAC_CTL_IN_REQUEST)(self, setup, length, reply);
    uint32_t bytes;
    dac.volume_gets++;
    if (control == CS_MUTE) {
        if (setup[1] != REQ_GET_CUR)
            return 0;
        reply[0] = dac.muted;
        bytes = 1;
    } else {
        int32_t value;
        switch (setup[1]) {
        case REQ_GET_CUR: value = current_db(); break;
        case REQ_GET_MIN: value = level_to_db(0); break;
        case REQ_GET_MAX: value = level_to_db(level_top()); break;
        case REQ_GET_RES: value = DB_PER_LEVEL; break;
        default: return 0;
        }
        put16(reply, (uint32_t)value);
        bytes = 2;
    }
    if (*length > bytes)
        *length = bytes;
    return reply;
}

/* Audio Control +0x28: where SET_CUR's data stage goes. */
PATCH_ARM uint8_t *cfw_usbdac_ctl_out_buffer(void *self, const uint8_t *setup, uint32_t bytes)
{
    if (!ready() || !dac.active || !fu_control(setup) || setup[1] != REQ_SET_CUR ||
        bytes > sizeof(dac.request_data))
        return ((out_buffer_fn)OSOS_USBDAC_CTL_OUT_BUFFER)(self, setup, bytes);
    return dac.request_data;
}

/* Audio Control +0x2c: apply SET_CUR (USB task; Volume_Set runs on the UI
 * task through a message). */
PATCH_ARM int cfw_usbdac_ctl_out_request(void *self, const uint8_t *setup, uint32_t received)
{
    uint32_t control = ready() && dac.active ? fu_control(setup) : 0;
    if (!control || setup[1] != REQ_SET_CUR)
        return ((request_fn)OSOS_USBDAC_CTL_OUT_REQUEST)(self, setup, received);
    const uint8_t *data = dac.request_data;
    dac.volume_sets++;
    if (control == CS_MUTE) {
        /* Mute silences the DAC's output (cfw_usbdac_fill); the iPod volume
         * stays. Muting through the volume lost the level (2026-11-16). */
        if (received < 1)
            return -1;
        dac.muted = data[0] ? 1 : 0;
        screen_message(SCREEN_REFRESH);   /* "Muted" on the screen */
        return 0;
    }
    if (received < 2)
        return -1;
    int32_t db = (int16_t)(data[0] | (data[1] << 8));
    uint32_t level = db_to_level(db);
    dac.host_db = db;
    dac.host_db_valid = 1;
    dac.pending_db = db;
    dac.pending_level = (int32_t)level;
    post_volume(level);
    return 0;
}

/* Audio Streaming +0x20: GET_CUR sampling frequency on the endpoint, then
 * the stock GET_INTERFACE. */
PATCH_ARM uint8_t *cfw_usbdac_stream_in_request(void *self, const uint8_t *setup,
                                                uint32_t *length, uint8_t *reply)
{
    if (ready() && dac.active && setup[0] == 0xa2 && setup[1] == REQ_GET_CUR &&
        setup[3] == 1 && setup[4] == dac.ep) {
        uint32_t rate = stream_rate();
        reply[0] = (uint8_t)rate;
        reply[1] = (uint8_t)(rate >> 8);
        reply[2] = (uint8_t)(rate >> 16);
        if (*length > 3)
            *length = 3;
        return reply;
    }
    return ((in_request_fn)OSOS_USBDAC_STREAM_IN_REQUEST)(self, setup, length, reply);
}

/* --- the counters on string descriptor 4 -------------------------------- */

static char *put_text(char *at, const char *text)
{
    while (*text)
        *at++ = *text++;
    return at;
}

static char *put_number(char *at, uint32_t value)
{
    char digits[10];
    int n = 0;
    do {
        digits[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (n)
        *at++ = digits[--n];
    return at;
}

#if defined(CFW_DEBUG_UI)
static char *put_hex(char *at, uint32_t value)
{
    int shift = 28;
    while (shift > 0 && !(value >> shift))
        shift -= 4;
    for (; shift >= 0; shift -= 4)
        *at++ = "0123456789abcdef"[(value >> shift) & 15];
    return at;
}

typedef uint32_t (*string_fn)(void *, const char *, uint8_t *);

PATCH_ARM uint32_t cfw_usbdac_string(void *device, const char *text, uint8_t *out)
{
    /* Room for every field at full width; a string descriptor holds 125
     * UTF-16 characters (2 + 2n <= 255), so the text is cut there. */
    static char stats[160];
    if (text == (const char *)OSOS_USBDAC_CONFIG_STRING && ready()) {
        char *at = stats;
        /* Probe: the endpoint's live registers and the stock handler's
         * iso globals (Dwc_HandleInterrupt; 2.0.4 0x08a09f78 deferred,
         * 0x08a09f7e iso active, 0x08a09f81 iso endpoint), read when the
         * host asks for this string. */
        at = put_text(at, "s");
        at = put_number(at, dac.streaming);
        at = put_text(at, " p");
        at = put_number(at, dac.packets);
        at = put_text(at, " k");
        at = put_number(at, dac.sink);
        at = put_number(at, dac.primed);
        at = put_text(at, " z");
        at = put_number(at, dac.silent);
        if (dac.ep) {
            at = put_text(at, " C");
            at = put_hex(at, DOEPCTL);
            at = put_text(at, " I");
            at = put_hex(at, DOEPINT);
            at = put_text(at, " T");
            at = put_hex(at, DOEPTSIZ);
            at = put_text(at, " D");
            at = put_hex(at, DOEPDMA - (uint32_t)(uintptr_t)dac_buffers[0]);
        }
        at = put_text(at, " G");
        at = put_hex(at, GINTSTS);
        at = put_text(at, " M");
        at = put_hex(at, DWC(0x018));
        at = put_text(at, " X");
        for (uint32_t i = 0; i < 10; i++) {
            uint8_t byte = ((volatile uint8_t *)OSOS_USBDAC_DWC_ISO_STATE)[i];
            *at++ = "0123456789abcdef"[byte >> 4];
            *at++ = "0123456789abcdef"[byte & 15];
        }
        at = put_text(at, " b");
        at = put_hex(at, dac.int_bits);
        at = put_text(at, " q");
        at = put_number(at, dac.stuck);
        at = put_text(at, " R");
        at = put_number(at, dac.reclaimed);
        *at = 0;
        stats[125] = 0;
        text = stats;
    }
    return ((string_fn)OSOS_USBDAC_STRING_TO_DESCRIPTOR)(device, text, out);
}
#endif /* CFW_DEBUG_UI */

#if defined(CFW_PLUGIN)
static int plugin_action(void *controller, const char *action, uint32_t argument)
{
    (void)controller;
    return cfw_usbdac_action(action, argument);
}

/* Every property read of the Settings model comes by (UI task): the first
 * links the UI task and writes the row's value, as the payload's did. */
static int plugin_property(uint32_t type, uint32_t property, uintptr_t *out)
{
    cfw_usbdac_settings_init(core->settings_model);
    return cfw_usbdac_property(type, property, out);
}

/* The plugin is loaded after the Preferences are (the payload's boot ran
 * before): the record is the one OSOS filled. */
/* For the debug sidecar (usb_dac_debug.c): the counters a debug build of the
 * old profile shows on the screen. */
static const struct cfw_usbdac_debug debug_interface = {
    .packets = &dac.packets,
    .reclaimed = &dac.reclaimed,
    .underruns = &dac.underruns,
    .silent = &dac.silent,
    .ring_write = &dac.ring_write,
    .ring_read = &dac.ring_read,
    .drops = &dac.drops,
    .repeats = &dac.repeats,
    .irqs = &dac.irqs,
    .stuck = &dac.stuck,
    .host_way = &dac.host.way,
    .volume_reads = &dac.volume_gets,
    .volume_sets = &dac.volume_sets,
    .key_reports = &dac.hid_sent,
};

int cfw_plugin_init(const struct cfw_core_api *api)
{
    core = api;
    cfw_usbdac_boot(api->preferences);
    api->publish(CFW_PLUGIN_ID, &debug_interface);
    api->actions("CFW_DAC_", plugin_action);
    api->properties(plugin_property);
    api->audio_source(dac_source);
    return 0;
}

/* Every plugin is loaded: Audio joins Settings > USB Mode. */
void cfw_plugin_ready(const struct cfw_core_api *api)
{
    const struct cfw_usbmode_interface *mode = api->lookup(CFW_ID_USBMODE);
    if (mode)
        mode->offer(CFW_USB_AUDIO);
}
#endif
