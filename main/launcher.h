#pragma once

#include <stdint.h>
#include "app.h"
#include "board.h"

void launcher_init(const AppDesc *const *apps, int count);
void launcher_set_selected(int idx, bool snap);
int  launcher_get_selected(void);

/**
 * Render and step the launcher carousel.
 * Returns >= 0 when an app index has finished launching, or -1 to stay in launcher.
 */
int launcher_tick(uint16_t *fb, const BtnState *btn, uint32_t now_ms, uint32_t dt_ms);
