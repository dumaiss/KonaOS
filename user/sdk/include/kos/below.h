/** Running below the desktop's menu bar, for the SDK's own libraries. A
 * program doesn't need to know, see tui_bar_open in tui.h. */
#ifndef KOS_SDK_BELOW_H
#define KOS_SDK_BELOW_H

#include "kos/types.h"
#include "kos/screen.h"

/** Rows of the terminal, zero until con_grid has found out where the program
 * runs. It has fewer of them below the desktop's menu bar. */
extern uint8_t con_rows;
#define CON_ROWS_BELOW 25u
#define con_below (con_rows == CON_ROWS_BELOW)

/** Below the bar: this program uses KOS_APP_* of the desktop. news is 2 if its
 * menus have changed, else 1. Events not read yet are dropped. */
void con_app(uint8_t use, uint8_t news);

#endif /* KOS_SDK_BELOW_H */
