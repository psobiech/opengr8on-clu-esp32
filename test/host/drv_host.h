// Force-included (-include) into the test_drivers build: Kconfig values the drivers read become
// variables of test_drivers.c, so one binary covers every configuration.
#pragma once
#include <stdbool.h>

extern int s_palm_min_buttons;  // SMART_PANEL palm: buttons of a page held at once, -1 = off
extern bool s_palm_to_button1;  // SMART_PANEL palm: report button 1 instead of the page's first
#define CONFIG_CLU_TFBUS_SMART_PANEL_MULTI_PRESS s_palm_min_buttons
#define CONFIG_CLU_TFBUS_SMART_PANEL_PALM_BUTTON1 s_palm_to_button1
