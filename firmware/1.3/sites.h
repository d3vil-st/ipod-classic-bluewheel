/* SPDX-License-Identifier: GPL-3.0-or-later */
/* OSOS 1.3 patch sites, with the stock word each one holds (iPodFirm
 * patches/something-comforting, checked against the image). */

#pragma once

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-macros"

/* push {r3, r4, r5, r6, r7, lr}: the resource lookup's first instruction. */
#define OSOS_RESOURCE_LOOKUP_ENTRY 0xe92d40f8

/* The settings object's vtable slots holding OSOS_SETTINGS_GET / _SET. */
#define OSOS_SETTINGS_GET_SLOT 0x0066c94c
#define OSOS_SETTINGS_SET_SLOT 0x0066c950

/* Settings menu (Menu 24598) item keys: Sound Check, the On/Off item our
 * rows copy, and Clicker, which they follow. */
#define OSOS_SETTINGS_KEY_SOUND_CHECK 0x600060b7
#define OSOS_SETTINGS_KEY_CLICKER     0x60006088
/* Main Menu: its action (0x3ee6, handled in the UI script) opens the
 * Settings > Main Menu screen, Menu 24600; our page rows copy it
 * (src/pp/pages.c). The key's top half is the settings handler (0x6000). */
#define OSOS_SETTINGS_KEY_DATE_TIME 0x600060ad
#define OSOS_SETTINGS_KEY_CONTACTS  0x600060af
#define OSOS_SETTINGS_KEY_MAIN_MENU   0x60006018
#define OSOS_SETTINGS_MENU            24598 /* Menu resource ID of Settings */
#define OSOS_MENU_MAIN_MENU_SETTINGS  24600 /* ... and of Settings > Main Menu */
/* That screen's title, 'Str ' -7 ("Main Menu"), looked up at each open. */
#define OSOS_STR_MAIN_MENU_TITLE      0xfff9

/* Settings > Legal: its row's label (-155; About shares its key 0x00085ecc,
 * so rows are told apart by label) and its screen's title (-5, looked up at
 * each open). */
#define OSOS_SETTINGS_LABEL_LEGAL 0xff65
#define OSOS_STR_LEGAL_TITLE      0xfffb
/* ... and About's row label (-133). About and Legal's key (pid 8). */
#define OSOS_SETTINGS_LABEL_ABOUT 0xff7b
#define OSOS_SETTINGS_KEY_LEGAL   0x00085ecc

/* Screens: the deck View, with one
 * container element per screen whose ID is the screen's View ID, and Legal's
 * tree: its screen, the body, the scroller (-347) and in it the Apple logo
 * (focused at each open) and the first paragraph. */
#define OSOS_VIEW_DECK         24085
#define OSOS_VIEW_LEGAL        24530
#define OSOS_VIEW_LEGAL_BODY   24531
#define OSOS_VIEW_LEGAL_SCROLL (-347)
#define OSOS_VIEW_LEGAL_TOP    24532
#define OSOS_VIEW_LEGAL_TEXT   24533
/* Settings > Main Menu's tree, the model of a list page: its screen (pushed
 * by the Main Menu row's action), the body, and the list, whose ID is the
 * Menu it shows; View 24600 holds its row template (-391). Its title is
 * OSOS_STR_MAIN_MENU_TITLE. */
#define OSOS_VIEW_MAIN_MENU      24601
#define OSOS_VIEW_MAIN_MENU_BODY (-381)
#define OSOS_VIEW_MAIN_MENU_LIST 24600
/* Settings > Date & Time and > Contacts, made the same way (pushed by their
 * rows' actions, 0x10d6 and 0x10d8), with titles -34 and -35: the list pages
 * a level and two levels further down, so that each level of ours stands
 * for its own stock screen in OSOS's history. */
#define OSOS_VIEW_DATE_TIME       24605
#define OSOS_VIEW_DATE_TIME_BODY  (-388)
#define OSOS_VIEW_DATE_TIME_LIST  24604
#define OSOS_STR_DATE_TIME_TITLE  0xffde
#define OSOS_VIEW_CONTACTS        24609
#define OSOS_VIEW_CONTACTS_BODY   (-390)
#define OSOS_VIEW_CONTACTS_LIST   24608
#define OSOS_STR_CONTACTS_TITLE   0xffdd

/* The menu lists' activate method slot (iPodFirm album-artists), their
 * vtable (0x6775b8) + 0x140, and select's, + 0x138. */
#define OSOS_MENU_ACTIVATE_SLOT 0x006776f8
#define OSOS_MENU_SELECT_SLOT   0x006776f0
/* The UI task's handler slot (OSOS_UI_HANDLER), vtable 0x6701f0. */
#define OSOS_UI_HANDLER_SLOT    0x006701f0
/* The menu lists' reload method slot (OSOS_MENU_RELOAD). */
#define OSOS_MENU_RELOAD_SLOT   0x00677680
/* The display service's find slot (OSOS_VIEW_FIND), in both its classes'
 * vtables (0x66cedc and 0x66fa6c, + 0xc0). */
#define OSOS_VIEW_FIND_SLOT   0x0066cf9c
#define OSOS_VIEW_FIND_SLOT_2 0x0066fb2c

/* DispatchIrqSources 0x277128: `bl HandleSer0Interrupt` for CPU_HI_INT_STAT
 * bit 0x10 (SER0, the dock UART). */
#define OSOS_SER0_IRQ_CALL 0x002771b4

/* 0xa25b4 (the app's construction): `bl OSOS_SETTINGS_LOAD`, its only call. */
#define OSOS_SETTINGS_LOAD_CALL 0x000a26ac

/* The music database's loads (OSOS_DATABASE_LOAD): the first, `bl` in 0xa2310,
 * and the reload after a USB session, `blne` in 0x1edb9c. */
#define OSOS_DATABASE_LOAD_CALL   0x000a23fc
#define OSOS_DATABASE_RELOAD_CALL 0x001ed2d0
/* ... and its close for a USB session (OSOS_DATABASE_CLOSE), `blne` in
 * 0x1ec2c8, its only call. */
#define OSOS_DATABASE_CLOSE_CALL  0x001ec30c

/* The power controller's vtable (0x670720) + 0x70: OSOS_SLEEP_METHOD, its
 * only holder; 0x1ee8d0 calls it. */
#define OSOS_SLEEP_SLOT 0x00670790

/* The status bars: Views with the
 * battery (a switch View, 25598 or 25599) and the padlock, a picture bound
 * to the main provider (24515 on the white bars, 24516 on Now Playing's),
 * whose element the Bluetooth slot copies. */
#define OSOS_VIEW_STATUSBAR          24506
#define OSOS_VIEW_STATUSBAR_TITLE    28043
#define OSOS_VIEW_STATUSBAR_CLOCK    10371
#define OSOS_VIEW_STATUSBAR_CLOCK_2  17538
#define OSOS_VIEW_NOW_PLAYING        22157
#define OSOS_VIEW_NOW_PLAYING_BAR    22401
#define OSOS_VIEW_NOW_PLAYING_BAR_2  22533
#define OSOS_STATUSBAR_LOCK          24515
#define OSOS_STATUSBAR_LOCK_DARK     24516
#define OSOS_STATUSBAR_BATTERY       25599
#define OSOS_STATUSBAR_BATTERY_2     25598

/* SysInfoExtended's builder 0x175c74 ends `mov r1, #0; add r0, r4, #0xc;
 * bl OSOS_PLIST_CLOSE_DICT` (the top dict, its only close at depth 0 and
 * its only return path), then the writer's end (0x1487c4, "</plist>"):
 * src/features/sysinfo.c's keys go in before it, as on the Classic. */
#define OSOS_SYSINFO_CLOSE_CALL 0x00177440

/* Audio playback: the four
 * `bl OSOS_AUDIO_TYPE_FROM_PATH` (the track info's filler, 0x0fb144, the
 * type-list filter 0x165288, the play queue's add), the filler's
 * `bl OSOS_TRACK_INFO_FILL_WAV` for types 1-3, and the FSbuf task's
 * `bl OSOS_MEDIAFS_OPEN`. src/pp/flac_hooks.c. */
#define OSOS_AUDIO_TYPE_CALL_INFO   0x000d0678
#define OSOS_AUDIO_TYPE_CALL_FB144  0x000fb15c
#define OSOS_AUDIO_TYPE_CALL_FILTER 0x001652c0
#define OSOS_AUDIO_TYPE_CALL_QUEUE  0x001f7dd4
#define OSOS_TRACK_INFO_FILL_WAV_CALL 0x000d06e0
#define OSOS_MEDIAFS_OPEN_FSBUF_CALL  0x00216608

/* The main provider's notify, its vtable +0x54 (vtable 0x670f54):
 * notify(provider, type, ID), stock OSOS_NOTIFY. MainProvider_NotifySongChanged
 * 0x1e9818 sends the song lines and ('Cntl', OSOS_PROPERTY_RATING) through
 * it. src/pp/rating.c. */
#define OSOS_PROVIDER_NOTIFY_SLOT 0x00670fa8

/* Album year: the album list's row
 * label (MainProvider_GetListItemProperty 0x1ec614, label 0x6421, 'Str ')
 * calls Browser_GetAlbumName here (the quick-nav letter, 0x1eca08, is its
 * own call); Browser_BuildFieldList 0xd080c takes each track of a list
 * build here; Now Playing's album line (MainProvider_GetProperty 0x63bf)
 * makes its string here. */
#define OSOS_ALBUM_ROW_NAME_CALL   0x001eca00
#define OSOS_FIELD_TRACK_CALL      0x000d0b30
#define OSOS_NOW_PLAYING_ALBUM_CALL 0x001e87c4

/* Now Playing's Select cycle: the UI script (TCmd 9088 at 0x4b441c) runs it. Seek mode's
 * handler (function 0x10a8) opens the album art page (0x10af) when 0x10b7
 * says so; at script 0x7852 `name 0x10b7` becomes `goto +0x15`, past that
 * test, to the next pages. The rating's handlers (0x10c9, 0x10cb) open the
 * lyrics (0x1024) when 0x13a4.0x17f says so; at script 0x8308 / 0x8396
 * `name 0x13a4` becomes `goto +0x1b`, to the way back to the scrubber. Each
 * goto replaces 3 bytes; the words around them, before and after. */
#define OSOS_NP_ART_TEST_A        0x004bbc6c
#define OSOS_NP_ART_TEST_A_STOCK  0x103b5000
#define OSOS_NP_ART_TEST_A_SKIP   0x00065000
#define OSOS_NP_ART_TEST_B        0x004bbc70
#define OSOS_NP_ART_TEST_B_STOCK  0x003a39b7
#define OSOS_NP_ART_TEST_B_SKIP   0x003a3915
#define OSOS_NP_LYRICS_TEST_1     0x004bc724
#define OSOS_NP_LYRICS_TEST_1_STOCK 0x35a4133b
#define OSOS_NP_LYRICS_TEST_1_SKIP  0x351b0006
#define OSOS_NP_LYRICS_TEST_2A    0x004bc7b0
#define OSOS_NP_LYRICS_TEST_2A_STOCK 0x133b0201
#define OSOS_NP_LYRICS_TEST_2A_SKIP  0x00060201
#define OSOS_NP_LYRICS_TEST_2B    0x004bc7b4
#define OSOS_NP_LYRICS_TEST_2B_STOCK 0x4b0135a4
#define OSOS_NP_LYRICS_TEST_2B_SKIP  0x4b01351b

/* The output rate: AudioEngine_RunDecoder
 * 0x24a024 (COP) calls OSOS_MIXER_SET_OUTPUT_RATE on a new rate at 0x24a3ec
 * (its result is the resampler's output) and on the same rate at 0x24a468.
 * 0x24a324 `ldr r1, [fp, #8]` loads the last bind's source rate (0x149371ac),
 * which the new one is compared with; fp is the table, lr free. */
#define OSOS_RATE_NEW_CALL        0x0024a3ec
#define OSOS_RATE_SAME_CALL       0x0024a468
#define OSOS_RATE_LAST_LOAD       0x0024a324
#define OSOS_RATE_LAST_LOAD_STOCK 0xe59b1008u

/* The resampler's Process slot (vtable 0x67709c + 0x1c, OSOS_SRC_PROCESS). */
#define OSOS_SRC_PROCESS_SLOT     0x006770b8

#pragma GCC diagnostic pop
