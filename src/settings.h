#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <psp2/ctrl.h>

#include "config.h"

/** Opens the settings screen on its first page. `config` is edited in place. */
void SettingsOpen(AppConfig *config);

/**
 * Handles one frame of input.
 * @param pressed Buttons that went down this frame
 * @return false once the user has left the settings; the config has been saved by then
 */
bool SettingsUpdate(const SceCtrlData *pad, uint32_t pressed);

void SettingsDraw(void);
