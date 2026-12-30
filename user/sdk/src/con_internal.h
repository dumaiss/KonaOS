/** Permanent process-local routing and borrowed-range helpers. */
#ifndef KOS_CON_INTERNAL_H
#define KOS_CON_INTERNAL_H
#include "kos.h"
#include "kos/protocol.h"
#include "kos_internal.h"
#define CON_RANGE(p, n) ((uint16_t)(p) >= KOS_USER_BUFFER_BASE && \
                         (uint16_t)(p) <= KOS_USER_BUFFER_END - (n))
int con_call(uint8_t tag, uint8_t op, uint16_t de, void *buf, uint16_t word);
int con_rescue(void);
int con_scan(uint8_t reset);
int con_type(uint8_t tag);
extern uint8_t con_serial, con_lost;
/** Rows of the terminal, zero until con_grid has found out where the program
 * runs. It has fewer of them below the desktop's menu bar. */
extern uint8_t con_rows;
#define CON_ROWS_BELOW 25u
#define con_below (con_rows == CON_ROWS_BELOW)
uint8_t con_grid(void);
extern const struct kos_invitation kos_pause_tag;
extern uint8_t con_pause;
extern uint8_t con_stage[128];
const uint8_t *con_visible(const uint8_t *p, uint16_t n);
int con_render(const uint8_t *p, uint16_t n);
#endif
