/* SPDX-License-Identifier: MPL-2.0 */
/* STROM: an electronic drone synth for the M-VAVE FM-1, on fm1-base. This header is the app's half of the contract with
 * the platform (fm1-base's device/unity.c and host/plat_host.c). */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "STROM"
#define APP_SPLASH_RGB RGB(80, 210, 255)
#define APP_SPLASH                       /* the first screen (app.c) */
void app_splash(void);
#define APP_BLOCK 256u                   /* frames an audio block: 5.8 ms at 44.1 kHz */
#define APP_TOUCH                        /* pressure from the keys (lib/touch.h) */
#define APP_CANVAS_PX (240u * 90u)       /* the tallest band drawn at once */

/* the store: the panel calibration only (the platform's, where the other fm1-base firmwares keep it too). The scenes are
 * in one sector, 0xFE000, which app.c writes itself (fm1.toml xdata2): KOERPER's patterns are at 0x93000..0x96FFF,
 * COLLEEN's and BREADBIN's things from 0x97000 to 0xDFFFF, at 0xE5000 and at 0xFC000..0xFDFFF. */
enum { OBJ_PANEL, OBJ_NOBJ };
#define APP_STORE_MAP {0xDC000u}

void app_init(void);
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);
void app_panic(void);
void app_ui_init(void);
void app_frame(void);
void app_input_only(void);
void app_say(const char *a, const char *b);
#define APP_OVERLOAD                     /* the render over 90 % of its time: the load in the header goes red */
void app_overload(void);

#ifdef PLAT_HOST
#define APP_HOST_EXPECT
int app_expect(const char *what, int *got);
#endif
