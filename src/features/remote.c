/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The remote plugin: the iPod's screen and its buttons for a computer, over
 * a USB interface of its own (remote.py is the computer's side). In Screen
 * Sharing the iPod is that interface alone: no disk, so its menus stay on the
 * screen and in use, and it is a device of its own for a computer, 05ac:1362
 * (provisional, next to the USB DAC's 05ac:1361; both absent from the USB ID
 * lists, unlike 05ac:1461, a VGA adapter): Apple's iPod driver on Windows
 * (iTunes' "iPod Support") takes 05ac:1261 and won't start with an interface
 * it doesn't know.
 *
 * The interface. OSOS's USB device has four endpoints (0x02 and 0x04 out,
 * 0x81 and 0x83 in) and the disk's configuration uses two of them; the other
 * two, bulk, are this interface's (vendor class, 0xFF / 'B' / 'W'):
 *
 *   - its descriptor takes the disk interface's place in the disk
 *     configuration's, after OSOS has built that (a configuration is its
 *     handlers' blocks, and all four handler slots are taken);
 *   - when the disk's handler is told the configuration is set, the two
 *     endpoints are set up in place of its own, through the calls it uses,
 *     and it is not told, so there is no disk mode; a bus reset stops them;
 *   - a task of the plugin's reads a request from 0x04 and answers on 0x81;
 *   - for Windows, the device says USB 2.01 and answers the BOS descriptor
 *     and the Microsoft OS 2.0 vendor request (remote_msos.c), so Windows
 *     binds its own WinUSB driver to the device with nothing installed.
 *
 * The status bar shows a small monitor while a computer has the iPod in
 * Screen Sharing, grey, and blue while a client asks for the picture or
 * presses buttons (the statusbar plugin's slot for it).
 *
 * All of that only in the Screen Sharing mode of Settings > USB Mode (the usbmode
 * plugin's row, where this plugin offers the mode): in any other, and without
 * that plugin, the iPod tells a computer what Apple's firmware does. The mode
 * is taken when the computer starts to enumerate the iPod, and holds until
 * it does so again.
 *
 * The protocol. A request is 16 bytes (struct remote_request), an answer 16
 * bytes (struct remote_reply) and then, in a transfer of its own, the
 * `length` bytes it announces:
 *
 *   INFO   the version, the screen's size, the clock, and `state`: a number
 *          that changes whenever the iPod shows a new frame
 *   FRAME  what is on the screen: struct remote_frame, then a struct
 *          remote_layer for each layer, the lowest first
 *   LAYER  a layer's bytes: a = its place in FRAME's list (and, for the
 *          video layer, which plane, << 8), b = that FRAME's state; if the
 *          iPod has shown another frame since, the answer is STALE
 *   INPUT  a = 0 a key pressed and released, 1 down, 2 up (b its code), 3 the
 *          click wheel turned by b of its steps (signed, 96 a turn)
 *
 * The picture. The screen is not one buffer: the display engine (0x38900000)
 * blends layers in hardware (the UI's, the album art's or Cover Flow's, the
 * video's). The plugin reads the engine's registers and says where each
 * layer is on the screen, its format and how it blends; the computer reads
 * the layers and blends them. OSOS draws a frame into buffers that are not
 * shown and then points the layers at them, so `state` (a hash of those
 * registers) tells a new frame, and a picture read between two equal states
 * is whole. Only the buffers the engine shows can be read. */
#include <stdint.h>
#include "bindings.h"
#include "osos.h"
#include "patch.h"
#include "plugin.h"
#include "plugin_interfaces.h"
#include "remote_msos.h"
#include "sites.h"
#include "statusbar_ui.h"

#define REMOTE_VERSION 1u
#define ENDPOINT_IN    0x81u
#define ENDPOINT_OUT   0x04u
#define BULK           2u
#define CACHE_LINE     32u

/* --- the protocol -------------------------------------------------------------- */

#define REQUEST_MAGIC 0x51525742u /* "BWRQ" */
#define REPLY_MAGIC   0x50525742u /* "BWRP" */

enum { REMOTE_INFO = 1, REMOTE_FRAME, REMOTE_LAYER, REMOTE_INPUT };
enum { REMOTE_OK = 0, REMOTE_UNKNOWN, REMOTE_BAD, REMOTE_STALE };
enum { INPUT_PRESS = 0, INPUT_DOWN, INPUT_UP, INPUT_WHEEL };
enum { LAYER_PIXELS = 1, LAYER_VIDEO };

struct remote_request {
    uint32_t magic;
    uint16_t what, tag; /* the tag comes back in the answer */
    uint32_t a, b;
};
struct remote_reply {
    uint32_t magic;
    uint16_t what, tag;
    uint32_t status, length;
};
struct remote_info {
    uint32_t version, columns, rows, state, usec, reserved[3];
};
struct remote_frame {
    uint32_t state;
    uint32_t background; /* 0x00RRGGBB under every layer */
    uint32_t layers, reserved;
};
/* A layer as the computer needs it. Pixels: `bytes` hold `rows` rows of
 * `stride` bytes, the first pixel `skip` bytes in, `columns` pixels of the
 * engine's `format` (3: 16 bits, 5-6-5; 6: 32 bits; 7: 32 bits with alpha).
 * Video: plane 0 is luma (rows of `stride`), planes 1 and 2 the two chroma
 * (blue, red; half the size each way, rows of `chroma_stride`); the part
 * `source` of them is scaled to `columns` x `rows`. */
struct remote_layer {
    uint8_t kind, format;
    uint8_t blend; /* 1: as it is; 5: by each pixel's alpha; 9: by `alpha` */
    uint8_t alpha;
    int16_t x, y; /* where on the screen */
    uint16_t columns, rows;
    uint16_t stride, skip;
    uint32_t bytes;
    uint16_t source[4]; /* left, top, right, bottom */
    uint16_t chroma_stride, reserved;
    uint32_t chroma_bytes;
};
_Static_assert(sizeof(struct remote_request) == 16 && sizeof(struct remote_reply) == 16 &&
               sizeof(struct remote_info) == 32 && sizeof(struct remote_frame) == 16 &&
               sizeof(struct remote_layer) == 36, "remote.py's structs");

/* --- the display engine ---------------------------------------------------------- */

#define ENGINE(at)    (*(volatile uint32_t *)(0x38900000u + (at)))
#define ENGINE_ON     0x08u  /* layer 0: 0x40 .. layer 4: 0x04, the video's: 0x80 */
#define ENGINE_BACK   0x24u
#define ENGINE_VIDEO  0x28u  /* format, strides, +0x08 / +0x0c the source, +0x10.. planes,
                              * +0x28 the place, +0x2c the size */
#define ENGINE_LAYER  0x58u  /* 0x18 each: stride, format << 8, address, size, -, place */
#define ENGINE_ORDER  0xd4u
#define ENGINE_BLEND  0xd8u  /* three stages, 8 bytes apart */
#define ENGINE_TURNED 0x3acu
#define PIXEL_LAYERS  5u
#define SCREEN_COLUMNS 320u
#define SCREEN_ROWS    240u
#define MOST_BYTES    0x100000u

/* The order register's low byte -> the blend stage of layer 0, of layers
 * 1..3 and of the video layer; a higher stage is drawn later. */
static const uint8_t stage_of[6][3] = {{1, 2, 0}, {2, 1, 0}, {0, 2, 1},
                                       {2, 0, 1}, {0, 1, 2}, {1, 0, 2}};
/* A pixel's bytes by the engine's format, 0 where it is under a byte. */
static const uint8_t pixel_bytes[8] = {0, 1, 2, 2, 2, 2, 4, 4};

/* What the last FRAME told: for LAYER, each layer's planes. */
#define MOST_LAYERS 6u
static struct {
    uint32_t state, layers;
    struct {
        uint8_t *plane[3];
        uint32_t bytes[3];
    } layer[MOST_LAYERS];
} told;

static uint32_t mix(uint32_t hash, uint32_t word)
{
    for (uint32_t i = 0; i < 4; i++, word >>= 8)
        hash = (hash ^ (word & 0xff)) * 16777619u;
    return hash;
}

/* The registers that say which picture is shown, as one number. */
static uint32_t engine_state(void)
{
    uint32_t on = ENGINE(ENGINE_ON) & 0xfc, hash = 2166136261u;
    hash = mix(mix(mix(hash, on), ENGINE(ENGINE_BACK)), ENGINE(ENGINE_ORDER));
    for (uint32_t i = 0; i < 3; i++)
        hash = mix(hash, ENGINE(ENGINE_BLEND + 8 * i));
    for (uint32_t i = 0; i < PIXEL_LAYERS; i++)
        if (on & 0x40u >> i)
            for (uint32_t word = 0; word < 6; word++)
                hash = mix(hash, ENGINE(ENGINE_LAYER + 0x18 * i + 4 * word));
    if (on & 0x80)
        for (uint32_t at = ENGINE_VIDEO; at <= ENGINE_VIDEO + 0x2c; at += 4)
            hash = mix(hash, ENGINE(at));
    return hash ? hash : 1;
}

static int readable(uint32_t address, uint32_t bytes)
{
    return address && !(address & 3) && bytes && bytes <= MOST_BYTES;
}

/* Pixel layer `index` into `out`: 1 when it is one the computer can draw. */
static int describe_pixels(uint32_t index, uint32_t blend, struct remote_layer *out)
{
    uint32_t base = ENGINE_LAYER + 0x18 * index;
    uint32_t stride = ENGINE(base), control = ENGINE(base + 4), address = ENGINE(base + 8);
    uint32_t size = ENGINE(base + 0xc), place = ENGINE(base + 0x14);
    uint32_t format = control >> 8 & 0xff, columns = size >> 16, rows = size & 0xffff;
    uint32_t skip = (control & 7) / 2; /* the first pixel's place in the first word */
    uint32_t pixel = format < 8 ? pixel_bytes[format] : 0;
    if (!pixel || !columns || !rows || columns > SCREEN_COLUMNS || rows > SCREEN_ROWS ||
        stride < columns * pixel || stride > 0xffff)
        return 0; /* as between two pages: a layer mid-change */
    uint32_t bytes = (stride * (rows - 1) + columns * pixel + skip + 3) & ~3u;
    if (!readable(address, bytes))
        return 0;
    out->kind = LAYER_PIXELS;
    out->format = (uint8_t)format;
    out->blend = (uint8_t)(blend >> 28);
    out->alpha = (uint8_t)blend;
    out->x = (int16_t)(place >> 16);
    out->y = (int16_t)(place & 0xffff);
    out->columns = (uint16_t)columns;
    out->rows = (uint16_t)rows;
    out->stride = (uint16_t)stride;
    out->skip = (uint16_t)skip;
    out->bytes = bytes;
    told.layer[told.layers].plane[0] = (uint8_t *)address;
    told.layer[told.layers].bytes[0] = bytes;
    return 1;
}

/* The video layer: planes of luma and of two chroma. */
static int describe_video(uint32_t blend, struct remote_layer *out)
{
    uint32_t strides = ENGINE(ENGINE_VIDEO + 4), first = ENGINE(ENGINE_VIDEO + 8);
    uint32_t last = ENGINE(ENGINE_VIDEO + 0xc), place = ENGINE(ENGINE_VIDEO + 0x28);
    uint32_t size = ENGINE(ENGINE_VIDEO + 0x2c);
    uint32_t luma = strides & 0xffff, chroma = strides >> 16;
    uint32_t columns = size >> 16 & 0x3ff, rows = size & 0x3ff, bottom = last & 0xffff;
    /* Planar only, upright, and with a part of it on the screen (between
     * two pages it is on with no width). */
    if (!(ENGINE(ENGINE_VIDEO) & 0x100) || ENGINE(ENGINE_TURNED) & 1 || !columns || !rows ||
        place >> 16 >= SCREEN_COLUMNS || !luma || !chroma || !bottom || bottom > 1024 ||
        (last >> 16) > luma)
        return 0;
    /* Luma, then the blue and the red chroma (seen on the grey gradient the
     * menus' preview pane fades in over: the other way round it is brown). */
    uint8_t *planes[3] = {(uint8_t *)ENGINE(ENGINE_VIDEO + 0x10),
                          (uint8_t *)ENGINE(ENGINE_VIDEO + 0x14),
                          (uint8_t *)ENGINE(ENGINE_VIDEO + 0x1c)};
    uint32_t bytes[3] = {(luma * bottom + 3) & ~3u, (chroma * ((bottom + 1) / 2) + 3) & ~3u, 0};
    bytes[2] = bytes[1];
    for (uint32_t i = 0; i < 3; i++)
        if (!readable((uint32_t)planes[i], bytes[i]))
            return 0;
    out->kind = LAYER_VIDEO;
    out->blend = (uint8_t)(blend >> 28);
    out->alpha = (uint8_t)blend;
    out->x = (int16_t)(place >> 16);
    out->y = (int16_t)(place & 0xffff);
    out->columns = (uint16_t)columns;
    out->rows = (uint16_t)rows;
    out->stride = (uint16_t)luma;
    out->bytes = bytes[0];
    out->source[0] = (uint16_t)(first >> 16);
    out->source[1] = (uint16_t)first;
    out->source[2] = (uint16_t)(last >> 16);
    out->source[3] = (uint16_t)last;
    out->chroma_stride = (uint16_t)chroma;
    out->chroma_bytes = bytes[1];
    for (uint32_t i = 0; i < 3; i++) {
        told.layer[told.layers].plane[i] = planes[i];
        told.layer[told.layers].bytes[i] = bytes[i];
    }
    return 1;
}

/* The frame's description into `out` (room for the frame and MOST_LAYERS
 * layers): its bytes. The layers go lowest first: by blend stage, layers
 * 1..3 in their stage in that order, layer 4 on top of all. */
static uint32_t describe(uint8_t *out)
{
    struct remote_frame *frame = (struct remote_frame *)out;
    struct remote_layer *layers = (struct remote_layer *)(frame + 1);
    uint32_t state = engine_state(), on = ENGINE(ENGINE_ON), order = ENGINE(ENGINE_ORDER) & 0xff;
    const uint8_t *stages = stage_of[order < 6 ? order : 1];
    told.layers = 0;
    for (uint32_t i = 0; i < MOST_LAYERS; i++)
        for (uint32_t plane = 0; plane < 3; plane++)
            told.layer[i].bytes[plane] = 0;
    for (uint32_t stage = 0; stage <= 3; stage++) {
        /* A stage that takes nothing from its layer (factor 0) draws nothing. */
        uint32_t blend = stage < 3 ? ENGINE(ENGINE_BLEND + 8 * stage) : 0x50000000u;
        if (!(blend >> 28))
            continue;
        for (uint32_t member = 0; member <= PIXEL_LAYERS; member++) {
            /* member 0..4: that pixel layer; 5: the video layer */
            uint32_t at = member == 0 ? stages[0] : member <= 3 ? stages[1] :
                          member == 4 ? 3u : stages[2];
            uint32_t enabled = member == PIXEL_LAYERS ? on & 0x80 : on & 0x40u >> member;
            if (at != stage || !enabled || told.layers == MOST_LAYERS)
                continue;
            struct remote_layer *layer = &layers[told.layers];
            for (uint32_t i = 0; i < sizeof *layer; i++)
                ((uint8_t *)layer)[i] = 0;
            if (member == PIXEL_LAYERS ? describe_video(blend, layer)
                                       : describe_pixels(member, blend, layer))
                told.layers++;
        }
    }
    told.state = state;
    frame->state = state;
    frame->background = ENGINE(ENGINE_BACK) & 0xffffff;
    frame->layers = told.layers;
    frame->reserved = 0;
    return sizeof *frame + told.layers * sizeof *layers;
}

/* --- the buttons ------------------------------------------------------------------- */

/* The wheel turned by `steps`, as its driver reports a move: the position,
 * the move's time, and a word to the UI unless it has one it has not read. */
static void wheel_turn(int32_t steps)
{
    *(volatile int32_t *)(OSOS_WHEEL_STATE + 0xc) += steps;
    OSOS_CALL(OSOS_WHEEL_STAMP, void (*)(void))();
    if (!*(volatile uint8_t *)OSOS_WHEEL_STATE)
        OSOS_CALL(OSOS_WHEEL_NOTIFY, void (*)(void))();
}

static uint32_t input(uint32_t kind, uint32_t value)
{
    void (*event)(uint32_t, int, int) =
        OSOS_CALL(OSOS_INPUT_KEY_EVENT, void (*)(uint32_t, int, int));
    if (kind == INPUT_WHEEL) {
        int32_t steps = (int32_t)value;
        if (steps < -48 || steps > 48)
            return REMOTE_BAD;
        wheel_turn(steps);
    } else if (kind <= INPUT_UP && value && value < 0x80) {
        if (kind != INPUT_UP)
            event(value, 1, 0);
        if (kind != INPUT_DOWN)
            event(value, 0, 0);
    } else {
        return REMOTE_BAD;
    }
    return REMOTE_OK;
}

/* --- USB ---------------------------------------------------------------------------- */

typedef uint8_t *(*get_descriptor_fn)(uint8_t *device, uint32_t *length);
typedef int (*configured_fn)(void *handler, uint32_t high_speed);
typedef void (*reset_fn)(void *handler);
typedef int (*transfer_fn)(void *device, uint32_t endpoint, void *data, uint32_t bytes,
                           uint32_t *done, uint32_t async);

static void *volatile usb_device;        /* OSOS's USB device, from the disk's handler */
static volatile uint8_t usb_configured;  /* our endpoints are set up */
static const struct cfw_usbmode_interface *usb_mode; /* Settings > USB Mode, when loaded */
static volatile uint8_t mode_taken;      /* the mode is known for this enumeration */
static volatile uint8_t sharing;         /* and it is Screen Sharing: the interface is offered */

/* Whether this enumeration has our interface: asked of USB Mode when the
 * computer starts it (its device descriptor). */
static int offered(void)
{
    if (!mode_taken) {
        sharing = usb_mode && usb_mode->chosen() == CFW_USB_SCREEN_SHARING;
        mode_taken = 1;
    }
    return sharing;
}

/* The disk's handler: +8 the device it is attached to. */
#define HANDLER_DEVICE 8u
/* The device: +0x70 the buffer a descriptor is answered from; the setup
 * packet at +0x90: bRequest +0x91, wValue +0x92 (a descriptor's type << 8 |
 * index), wIndex +0x94. */
#define DEVICE_REPLY   0x70u
#define DEVICE_REQUEST 0x91u
#define DEVICE_VALUE   0x92u
#define DEVICE_INDEX   0x94u
#define DESCRIPTOR_DEVICE 1u
#define DESCRIPTOR_BOS    0x0fu
#define DISK_CONFIGURATION_BYTES 32u /* its header and the disk's interface */

/* A descriptor is asked for, and OSOS has answered it in the device's
 * buffer. In Screen Sharing: the device descriptor says USB 2.01 and
 * 05ac:1362; the BOS descriptor, which OSOS answers with nothing, is ours;
 * and when the configuration is the disk's (one interface, mass storage),
 * ours takes the disk interface's place, with the packet size of the disk's
 * endpoints (512 at high speed, 64 at full). */
PATCH_ARM uint8_t *cfw_remote_get_descriptor(uint8_t *device, uint32_t *length)
{
    uint32_t wanted = *length, type = *(uint16_t *)(device + DEVICE_VALUE) >> 8;
    uint8_t *reply = OSOS_CALL(OSOS_USB_GET_DESCRIPTOR, get_descriptor_fn)(device, length);
    if (type == DESCRIPTOR_DEVICE) /* a computer begins to enumerate the iPod */
        mode_taken = 0;
    if (!reply || reply != *(uint8_t **)(device + DEVICE_REPLY) || !offered())
        return reply;
    if (type == DESCRIPTOR_DEVICE) {
        if (*length >= 4) {
            reply[2] = (uint8_t)REMOTE_BCD_USB;
            reply[3] = (uint8_t)(REMOTE_BCD_USB >> 8);
        }
        if (*length >= 12) {
            reply[10] = (uint8_t)REMOTE_PRODUCT;
            reply[11] = (uint8_t)(REMOTE_PRODUCT >> 8);
        }
        return reply;
    }
    if (type == DESCRIPTOR_BOS) {
        uint32_t total = cfw_remote_bos(reply);
        *length = wanted < total ? wanted : total;
        return reply;
    }
    if (type != 2 && type != 7)
        return reply;
    uint32_t total = reply[2] | (uint32_t)reply[3] << 8;
    if (total != DISK_CONFIGURATION_BYTES || reply[4] != 1 || reply[9 + 1] != 4 ||
        reply[9 + 5] != 8 || reply[18 + 1] != 5)
        return reply;
    const uint8_t ours[23] = {
        9, 4, 0, 0, 2, 0xff, 'B', 'W', 0,                 /* interface 0: two endpoints */
        7, 5, ENDPOINT_IN, BULK, reply[18 + 4], reply[18 + 5], 0,
        7, 5, ENDPOINT_OUT, BULK, reply[18 + 4], reply[18 + 5], 0,
    };
    for (uint32_t i = 0; i < sizeof ours; i++)   /* in the disk interface's place: the same size */
        reply[9 + i] = ours[i];
    *length = wanted < total ? wanted : total;
    return reply;
}
PATCH_CALL(OSOS_REMOTE_GET_DESCRIPTOR_CALL, OSOS_USB_GET_DESCRIPTOR, cfw_remote_get_descriptor);

typedef uint8_t *(*vendor_request_fn)(uint8_t *device, uint32_t *length);

/* A vendor request to the device that wants data (bmRequestType 0xC0): OSOS
 * answers its own (bRequest 0x40) and refuses the rest. In Screen Sharing ours
 * is Windows's for the Microsoft OS 2.0 descriptor set: our vendor code,
 * wIndex 7. The set goes out of the device's descriptor buffer, as a
 * descriptor does; *length is the request's wLength on the way in. */
PATCH_ARM uint8_t *cfw_remote_vendor_request(uint8_t *device, uint32_t *length)
{
    if (device[DEVICE_REQUEST] == REMOTE_MS_VENDOR_CODE &&
        *(uint16_t *)(device + DEVICE_INDEX) == REMOTE_MS_OS_20_INDEX && offered()) {
        uint8_t *reply = *(uint8_t **)(device + DEVICE_REPLY);
        if (!reply)
            return 0;
        uint32_t total = cfw_remote_msos_set(reply);
        *length = *length < total ? *length : total;
        return reply;
    }
    return OSOS_CALL(OSOS_USB_VENDOR_REQUEST, vendor_request_fn)(device, length);
}
PATCH_CALL(OSOS_REMOTE_VENDOR_REQUEST_CALL, OSOS_USB_VENDOR_REQUEST, cfw_remote_vendor_request);

/* The disk's configuration is set: in Screen Sharing ours alone, without the
 * disk handler's own step (which starts disk mode: its screen holds the iPod
 * although the computer sees no disk); otherwise the disk's, as stock. */
PATCH_ARM int cfw_remote_on_configured(void *handler, uint32_t high_speed)
{
    void *device = *(void **)((uint8_t *)handler + HANDLER_DEVICE);
    if (!device || !offered())
        return OSOS_CALL(OSOS_REMOTE_MSC_ON_CONFIGURED, configured_fn)(handler, high_speed);
    int (*configure)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) =
        OSOS_CALL(OSOS_USB_CONFIGURE_ENDPOINT,
                  int (*)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t));
    void (*start)(void *, uint32_t) = OSOS_CALL(OSOS_USB_START_ENDPOINT, void (*)(void *, uint32_t));
    if (configure(device, ENDPOINT_OUT, BULK, 0, 1, 0) != -1 &&
        configure(device, ENDPOINT_IN, BULK, 0, 1, 0) != -1) {
        start(device, ENDPOINT_OUT);
        start(device, ENDPOINT_IN);
        usb_device = device;
        usb_configured = 1;
    }
    return 1;
}
PATCH_POINTER(OSOS_REMOTE_MSC_ON_CONFIGURED_SLOT, OSOS_REMOTE_MSC_ON_CONFIGURED,
              cfw_remote_on_configured);

/* A bus reset, or the cable out: ours stop with the disk's. */
PATCH_ARM void cfw_remote_reset(void *handler)
{
    void *device = *(void **)((uint8_t *)handler + HANDLER_DEVICE);
    if (usb_configured && device) {
        void (*stop)(void *, uint32_t) =
            OSOS_CALL(OSOS_USB_STOP_ENDPOINT, void (*)(void *, uint32_t));
        usb_configured = 0;
        stop(device, ENDPOINT_IN);
        stop(device, ENDPOINT_OUT);
    }
    mode_taken = 0;
    OSOS_CALL(OSOS_REMOTE_MSC_RESET, reset_fn)(handler);
}
PATCH_POINTER(OSOS_REMOTE_MSC_RESET_SLOT, OSOS_REMOTE_MSC_RESET, cfw_remote_reset);

/* The USB controller reads and writes memory itself: what the CPU wrote goes
 * out of its data cache first, and what the controller wrote is read past it. */
__attribute__((target("arm"), noinline)) static void cache_clean(const void *from, uint32_t bytes)
{
    for (uintptr_t a = (uintptr_t)from & ~(CACHE_LINE - 1); a < (uintptr_t)from + bytes;
         a += CACHE_LINE)
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" ::"r"(a) : "memory");
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" ::"r"(0) : "memory");
}

__attribute__((target("arm"), noinline)) static void cache_forget(const void *from, uint32_t bytes)
{
    for (uintptr_t a = (uintptr_t)from & ~(CACHE_LINE - 1); a < (uintptr_t)from + bytes;
         a += CACHE_LINE)
        __asm__ volatile("mcr p15, 0, %0, c7, c6, 1" ::"r"(a) : "memory");
}

/* Whole cache lines each, so nothing else shares a line the controller writes. */
static uint8_t request_room[64] __attribute__((aligned(CACHE_LINE)));
static uint8_t reply_room[32] __attribute__((aligned(CACHE_LINE)));
static uint8_t payload_room[256] __attribute__((aligned(CACHE_LINE)));
_Static_assert(sizeof(struct remote_frame) + MOST_LAYERS * sizeof(struct remote_layer) <=
               sizeof payload_room, "a frame's description");

static int send(const void *data, uint32_t bytes)
{
    uint32_t done = 0;
    cache_clean(data, bytes);
    return OSOS_CALL(OSOS_USB_WRITE, transfer_fn)(usb_device, ENDPOINT_IN, (void *)data, bytes,
                                                  &done, 0) == 0 && done == bytes;
}

/* One request answered: 0 when the link is gone. */
static int serve(const struct remote_request *request)
{
    struct remote_reply *reply = (struct remote_reply *)reply_room;
    const void *payload = payload_room;
    reply->magic = REPLY_MAGIC;
    reply->what = request->what;
    reply->tag = request->tag;
    reply->status = REMOTE_OK;
    reply->length = 0;
    if (request->what == REMOTE_INFO) {
        struct remote_info *info = (struct remote_info *)payload_room;
        info->version = REMOTE_VERSION;
        info->columns = SCREEN_COLUMNS;
        info->rows = SCREEN_ROWS;
        info->state = engine_state();
        info->usec = osos_usec();
        info->reserved[0] = info->reserved[1] = info->reserved[2] = 0;
        reply->length = sizeof *info;
    } else if (request->what == REMOTE_FRAME) {
        reply->length = describe(payload_room);
    } else if (request->what == REMOTE_LAYER) {
        uint32_t index = request->a & 0xff, plane = request->a >> 8;
        if (index >= told.layers || plane >= 3 || !told.layer[index].bytes[plane]) {
            reply->status = REMOTE_BAD;
        } else if (request->b != told.state || engine_state() != told.state) {
            reply->status = REMOTE_STALE; /* another frame is shown: ask for FRAME again */
        } else {
            payload = told.layer[index].plane[plane];
            reply->length = told.layer[index].bytes[plane];
        }
    } else if (request->what == REMOTE_INPUT) {
        reply->status = input(request->a, request->b);
    } else {
        reply->status = REMOTE_UNKNOWN;
    }
    uint32_t length = reply->length;
    return send(reply, sizeof *reply) && (!length || send(payload, length));
}

/* --- the status-bar icon ----------------------------------------------------------- */

enum { ICON_NONE = 0, ICON_READY, ICON_SHARING };
#define ICON_LOOK 200u     /* ticks between looks at the link, about 1 ms each */
#define ICON_HOLD 2500000u /* us without a request before the icon is grey again */

static const struct cfw_statusbar_interface *status_bar;
static volatile uint32_t requests; /* answered so far */
static volatile uint8_t icon_shown;

static uint32_t status_icon(uint32_t dark)
{
    switch (icon_shown) {
    case ICON_READY:   return dark ? CFW_STATUSBAR_DARK_READY_BMAP : CFW_STATUSBAR_READY_BMAP;
    case ICON_SHARING: return dark ? CFW_STATUSBAR_DARK_SHARING_BMAP : CFW_STATUSBAR_SHARING_BMAP;
    default:           return 0;
    }
}

/* A task of its own: remote_task waits in its read while a client is quiet. */
static void icon_task(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    uint32_t seen = 0, since = 0, watched = 0;
    for (;;) {
        osos_task_sleep(ICON_LOOK);
        uint32_t answered = requests, now = osos_usec();
        if (answered != seen) {
            seen = answered;
            since = now;
            watched = 1;
        } else if (now - since >= ICON_HOLD) {
            watched = 0;
        }
        uint8_t icon = !usb_configured ? ICON_NONE : watched ? ICON_SHARING : ICON_READY;
        if (icon != icon_shown) {
            icon_shown = icon;
            status_bar->changed();
        }
    }
}

static void remote_task(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    for (;;) {
        if (!usb_configured) {
            osos_task_sleep(100);
            continue;
        }
        uint32_t got = 0;
        int failed = OSOS_CALL(OSOS_USB_READ, transfer_fn)(usb_device, ENDPOINT_OUT, request_room,
                                                           sizeof request_room, &got, 0);
        cache_forget(request_room, sizeof request_room);
        const struct remote_request *request = (const struct remote_request *)request_room;
        if (failed || got != sizeof *request || request->magic != REQUEST_MAGIC) {
            if (failed)
                osos_task_sleep(20); /* reset or unplugged: wait for the next configuration */
            continue;
        }
        requests++;
        serve(request);
    }
}

/* Without Settings > USB Mode there is no Screen Sharing to be in: the
 * descriptors stay Apple's, and the task would only wait. */
void cfw_plugin_ready(const struct cfw_core_api *api)
{
    usb_mode = api->lookup(CFW_ID_USBMODE);
    if (!usb_mode)
        return;
    usb_mode->offer(CFW_USB_SCREEN_SHARING);
    osos_task_spawn("CFWR", remote_task, 0x20, 0x1000);
    status_bar = api->lookup(CFW_ID_STATUSBAR);
    if (status_bar) {
        status_bar->claim(CFW_STATUS_SCREEN, status_icon);
        osos_task_spawn("CFWI", icon_task, 0x20, 0x800);
    }
}
