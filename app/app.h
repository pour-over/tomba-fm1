/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 pourover */
/* TOMBA-1: Tomba, the re-dreamer, as M-VAVE FM-1 firmware on fm1-base.
 * This header is the app's half of the contract with the platform (fm1-base device/unity.c, host/plat_host.c). */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "TOMBA"
#define APP_SPLASH_RGB RGB(156, 67, 52)      /* oxblood */
#define APP_BLOCK 256u                       /* frames per audio block: 5.8 ms at 44.1 kHz */
#if !(defined(FM1B_SMK) && FM1B_SMK)
#define APP_TOUCH                            /* velocity from the keys (lib/touch.h; the MKE-P37's: its scan's) */
#endif
#define APP_CANVAS_PX (240u * 64u)           /* draw in strips 64 rows high: the pool goes to the memory loop */

#define APP_BTDEV                            /* Bluetooth MIDI devices (lib/btdev.h): GLO's page */
#define APP_BLE_AT_BOOT (!tomba_ble_off())   /* Bluetooth at power-on, unless GLO held switched it off (saved) */
int tomba_ble_off(void);
/* Bluetooth audio's SBC encoder (AOSP's, bt/br/sbc, in the unity build after this header): its 32-bit path, not the
 * IPAQ one, whose IDCT inlines 64-bit multiplies beside 16-bit loads (felucca-bsp docs/CPU.md: a register a bit off,
 * now and then, a crash). Decoded by ffmpeg at bitpool 53 the two measure the same, 51.8 and 51.7 dB SNR. */
#define SBC_IPAQ_OPT 0

/* the store: the settings, the panel calibration (the platform's) and Bluetooth's address and bonds, at their flash
 * offsets */
enum { OBJ_SETTINGS, OBJ_PANEL, OBJ_BLE, OBJ_NOBJ };
#if defined(FM1B_SMK) && FM1B_SMK
#define APP_STORE_MAP {0xC2000u, 0xC4000u, 0xC6000u}   /* the MKE-P37's store (fm1-base boards/smk37/smk_flash_map.h) */
#else
#define APP_STORE_MAP {0xFC000u, 0xDC000u, 0xDE000u}
#endif

/* the contract: the platform calls these */
void app_init(void);
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);   /* audio interrupt: n stereo frames, 24-bit */
void app_panic(void);
void app_ui_init(void);
void app_frame(void);
void app_input_only(void);
void app_say(const char *a, const char *b);

/* the host simulator's checks (host/plat_host.c "expect") */
#define APP_HOST_EXPECT
int app_expect(const char *what, int *got);
