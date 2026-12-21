/** Terminal grammar, rendition and editing. The caller keeps the input
 * visible until return. Runs are borrowed directly and always finish before
 * a control, wrap or end of input. No partial escape retains a pointer. */
#include "terminal.h"

struct terminal term;

/** Reset parser and saved state. Display setup is a separate operation. */
void term_set_defaults(void)
{
    memset(&term, 0, sizeof term);
    term.cursor_visible = term.auto_wrap = 1u;
}

/**
 * Advance one column; right margin wraps/advances row or scrolls when
 * auto_wrap enabled, otherwise clamps last column. Caller serializes valid
 * terminal coordinates/run ordering; no error result.
 */
static void term_advance_cursor(void)
{
	if ((uint8_t)(term.text_col + 1u) < TERM_COLUMNS) {
		term.text_col =
			(uint8_t)(term.text_col + 1u);
		return;
	}
	if (term.auto_wrap != 0u) {
		term.text_col = 0u;
		if ((uint8_t)(term.text_row + 1u) < TERM_ROWS) {
			term.text_row =
				(uint8_t)(term.text_row + 1u);
		} else {
			screen_scroll(0u, TERM_ROWS, KCONSOLE_SCROLL_UP, term.current_attr);
		}
	} else {
		term.text_col = TERM_COLUMNS - 1u;
	}
}

/**
 * Advance to column 0 of the next row; bottom scrolls. Caller
 * serializes renderer; no error result, parser state not changed.
 */
static void term_newline(void)
{

	term.text_col = 0u;
	if ((uint8_t)(term.text_row + 1u) < TERM_ROWS) {
		term.text_row =
			(uint8_t)(term.text_row + 1u);
	} else {
		screen_scroll(0u, TERM_ROWS, KCONSOLE_SCROLL_UP, term.current_attr);
	}
}

/**
 * Set terminal column 0 and synchronize the cursor; row unchanged.
 * Serialized terminal state, no error result.
 */
static void term_cr(void)
{
	term.text_col = 0u;
	screen_sync();
}

/**
 * Advance/scroll one row while retaining current column, then synchronize
 * cursor. Pending output/screen side effects are immediate.
 */
static void term_lf(void)
{
	uint8_t col = term.text_col;

	term_newline();
	term.text_col = col;
	screen_sync();
}

/**
 * Move column 0, newline/scroll and synchronize cursor. Serialized terminal
 * renderer state only.
 */
static void term_nel(void)
{
	term.text_col = 0u;
	term_newline();
	screen_sync();
}

/**
 * Move up one row if not at top and synchronize; top is a no-op with no
 * reverse scrolling. No column change.
 */
static void term_ri(void)
{
	if (term.text_row == 0u) {
		return;
	}
	term.text_row = (uint8_t)(term.text_row - 1u);
	screen_sync();
}

/**
 * If column>0, move left one and synchronize; at column 0 no-op. Does not
 * erase glyphs or cross rows.
 */
static void term_bs(void)
{
	if (term.text_col == 0u) {
		return;
	}
	term.text_col = (uint8_t)(term.text_col - 1u);
	screen_sync();
}

/**
 * Advance at least one cell to next 8-column tab stop via wrapping cursor
 * helper, then sync. Can scroll at margin/bottom; no spaces are written and no
 * result.
 */
static void term_tab(void)
{
	do {
		term_advance_cursor();
	} while ((term.text_col & 0x07u) != 0u &&
	         (term.auto_wrap || term.text_col != TERM_COLUMNS - 1u));
	screen_sync();
}

/**
 * Move up one row if not at top and synchronize; top is a no-op with no
 * reverse scrolling. No column change.
 */
static void term_cursor_up(void)
{
	if (term.text_row == 0u) {
		return;
	}
	term.text_row = (uint8_t)(term.text_row - 1u);
	screen_sync();
}

/**
 * Move down one row clamped to bottom and synchronize; does not scroll beyond
 * bottom.
 */
static void term_cursor_down(void)
{
	if (term.text_row >= (TERM_ROWS - 1u)) {
		return;
	}
	term.text_row = (uint8_t)(term.text_row + 1u);
	screen_sync();
}

/**
 * Move left one column clamped at 0 and synchronize; no cross-row motion.
 */
static void term_cursor_left(void)
{
	if (term.text_col == 0u) {
		return;
	}
	term.text_col = (uint8_t)(term.text_col - 1u);
	screen_sync();
}

/**
 * Move right one column clamped at last and synchronize; no wrapping.
 */
static void term_cursor_right(void)
{
	if (term.text_col >= (TERM_COLUMNS - 1u)) {
		return;
	}
	term.text_col = (uint8_t)(term.text_col + 1u);
	screen_sync();
}

/**
 * Fill from current column through end of row using
 * current background. Position unchanged; caller owns valid singleton
 * geometry, no result.
 */
static void term_clear_to_eol(void)
{

	screen_fill_cells(term.text_col, term.text_row,
			 (uint8_t)(TERM_COLUMNS - term.text_col), 1u);
}

/**
 * Save column, clear current row from column 0, restore column. Cursor sync is
 * caller-owned; screen clear uses current background attribute.
 */
static void term_clear_line(void)
{
	uint8_t col = term.text_col;

	term.text_col = 0u;
	term_clear_to_eol();
	term.text_col = col;
}

/**
 * Fill current row columns 0..cursor inclusive using
 * current background; position unchanged.
 */
static void term_clear_from_sol_to_cursor(void)
{

	screen_fill_cells(0u, term.text_row,
			 (uint8_t)(term.text_col + 1u), 1u);
}

/**
 * Clear cursor through remaining rows, using temporary cursor coordinates then
 * restore original and sync. No
 * result/rollback, shared terminal state serialized.
 */
static void term_ed_to_eos(void)
{
	uint8_t col = term.text_col;
	uint8_t row = term.text_row;
	uint8_t scan = (uint8_t)(row + 1u);

	term_clear_to_eol();
	while (scan < TERM_ROWS) {
		term.text_row = scan;
		term.text_col = 0u;
		term_clear_to_eol();
		++scan;
	}
	term.text_col = col;
	term.text_row = row;
	screen_sync();
}

/**
 * Clear earlier rows plus current row through cursor inclusive, restore
 * row/column then sync. Current background applies; no result/rollback and
 * renderer serialized.
 */
static void term_ed_from_start(void)
{
	uint8_t col = term.text_col;
	uint8_t row = term.text_row;
	uint8_t scan;

	for (scan = 0u; scan < row; ++scan) {
		term.text_row = scan;
		term.text_col = 0u;
		term_clear_line();
	}
	term.text_row = row;
	term.text_col = col;
	term_clear_from_sol_to_cursor();
	screen_sync();
}

/**
 * Flush text, clear bitmap/origin then home cursor and sync. Current rendition
 * preserved, no parser defaults reset or status.
 */
static void screen_clear_runtime(void)
{

	screen_clear();
	term.text_col = 0u;
	term.text_row = 0u;
	screen_sync();
}

/**
 * With n bounded to remaining rows, copy lower rows bottom-up then clear
 * inserted rows. Caller serializes the engine; cursor unchanged, no
 * validation/result/rollback.
 */
static void term_insert_lines(uint8_t n)
{
	uint8_t row = term.text_row;
	uint8_t shift = (uint8_t)(TERM_ROWS - row - n);

	if (shift != 0u) {
		screen_copy_rows(row, (uint8_t)(row + n), shift, 1u);
	}
	screen_fill_cells(0u, row, TERM_COLUMNS, n);
}

/**
 * Delete n rows at current cursor by upward screen copy then clear bottom n.
 * Caller bounds n to remaining rows; position
 * unchanged, no rollback.
 */
static void term_delete_lines(uint8_t n)
{
	uint8_t row = term.text_row;
	uint8_t shift = (uint8_t)(TERM_ROWS - row - n);

	if (shift != 0u) {
		screen_copy_rows((uint8_t)(row + n), row, shift, 0u);
	}
	screen_fill_cells(0u, (uint8_t)(TERM_ROWS - n), TERM_COLUMNS, n);
}

/**
 * Return first CSI parameter or 1 when absent/zero; second/parser state
 * unchanged.
 */
static uint8_t term_param0_default1(void)
{
	if (term.csi_param_count == 0u ||
	    term.csi_param0 == 0u) {
		return 1u;
	}
	return term.csi_param0;
}

/**
 * Return second CSI parameter or 1 when absent/zero; parser state unchanged.
 */
static uint8_t term_param1_default1(void)
{
	if (term.csi_param_count < 2u ||
	    term.csi_param1 == 0u) {
		return 1u;
	}
	return term.csi_param1;
}

/**
 * Store accumulated 8-bit CSI value into first/second slot, increment count up
 * to 2 and clear accumulator. Extra values are discarded; no syntax error is
 * returned.
 */
static void term_store_param(void)
{
	if (term.csi_param_count >= 2u) {
		term.csi_accum = 0u; /* extra params are dropped */
		return;
	}
	if (term.csi_param_count == 0u) {
		term.csi_param0 = term.csi_accum;
	} else {
		term.csi_param1 = term.csi_accum;
	}
	term.csi_param_count =
		(uint8_t)(term.csi_param_count + 1u);
	term.csi_accum = 0u;
}

/**
 * Apply n clamped one-cell up moves through terminal cursor helper. n0 does
 * nothing; each move synchronizes and no ownership changes.
 */
static void term_ansi_cursor_up_n(uint8_t n)
{
	while (n != 0u) {
		term_cursor_up();
		--n;
	}
}

/**
 * Apply n clamped one-cell down moves through terminal cursor helper. n0 does
 * nothing; each move synchronizes and no ownership changes.
 */
static void term_ansi_cursor_down_n(uint8_t n)
{
	while (n != 0u) {
		term_cursor_down();
		--n;
	}
}

/**
 * Apply n clamped one-cell left moves through terminal cursor helper. n0 does
 * nothing; each move synchronizes and no ownership changes.
 */
static void term_ansi_cursor_left_n(uint8_t n)
{
	while (n != 0u) {
		term_cursor_left();
		--n;
	}
}

/**
 * Apply n clamped one-cell right moves through terminal cursor helper. n0 does
 * nothing; each move synchronizes and no ownership changes.
 */
static void term_ansi_cursor_right_n(uint8_t n)
{
	while (n != 0u) {
		term_cursor_right();
		--n;
	}
}

/**
 * Set column from first CSI parameter (1-based default 1), clamp last column
 * and sync. No row change or error result.
 */
static void term_ansi_cha(void)
{
	uint8_t col = (uint8_t)(term_param0_default1() - 1u);

	if (col >= TERM_COLUMNS) {
		col = TERM_COLUMNS - 1u;
	}
	term.text_col = col;
	screen_sync();
}

/**
 * Set row from first CSI parameter (1-based default 1), clamp bottom and sync.
 * No column change or error result.
 */
static void term_ansi_vpa(void)
{
	uint8_t row = (uint8_t)(term_param0_default1() - 1u);

	if (row >= TERM_ROWS) {
		row = TERM_ROWS - 1u;
	}
	term.text_row = row;
	screen_sync();
}

/**
 * Set row/column from first/second CSI parameters (1-based defaults 1), clamp
 * each to grid then sync. No validation error or allocation.
 */
static void term_ansi_cup(void)
{
	uint8_t row = (uint8_t)(term_param0_default1() - 1u);
	uint8_t col;

	if (row >= TERM_ROWS) {
		row = TERM_ROWS - 1u;
	}
	term.text_row = row;

	col = (uint8_t)(term_param1_default1() - 1u);
	if (col >= TERM_COLUMNS) {
		col = TERM_COLUMNS - 1u;
	}
	term.text_col = col;
	screen_sync();
}

/**
 * Decode CSI J0/1/2 into cursor-to-end/start-to-cursor/full-screen erase;
 * unsupported other values no-op. Current attribute background used, no error
 * channel.
 */
static void term_ansi_ed(void)
{
	if (term.csi_param_count == 0u ||
	    term.csi_param0 == 0u) {
		term_ed_to_eos();
		return;
	}
	if (term.csi_param0 == 1u) {
		term_ed_from_start();
		return;
	}
	if (term.csi_param0 == 2u) {
		screen_clear_runtime();
	}
}

/**
 * Decode CSI K0 to cursor-to-end,1 to start-through-cursor; every other value
 * clears whole row. Caller owns parser parameters; no error result.
 */
static void term_ansi_el(void)
{
	if (term.csi_param_count == 0u ||
	    term.csi_param0 == 0u) {
		term_clear_to_eol();
		return;
	}
	if (term.csi_param0 == 1u) {
		term_clear_from_sol_to_cursor();
		return;
	}
	term_clear_line();
}

/**
 * Default CSI count 1, clamp to row remainder, fill cells at cursor
 * using current background. Position unchanged; no error result.
 */
static void term_ansi_ech(void)
{
	uint8_t n = term_param0_default1();
	uint8_t avail =
		(uint8_t)(TERM_COLUMNS - term.text_col);

	if (avail == 0u) {
		return;
	}
	if (n > avail) {
		n = avail;
	}

	screen_fill_cells(term.text_col, term.text_row, n, 1u);
}

/**
 * Apply SGR 0/7/27 to current reverse-video bit; ignore every other param.
 * Preceding text has already been drawn.
 */
static void term_sgr_apply(uint8_t param)
{
	if (param == 0u) {
		term.current_attr = 0u;
	} else if (param == 7u) {
		term.current_attr = 1u;
	} else if (param == 27u) {
		term.current_attr = 0u;
	}
}

/**
 * Apply up to two stored SGR parameters. No
 * parameters resets attribute; unsupported values ignored, no error result.
 */
static void term_ansi_sgr(void)
{

	if (term.csi_param_count == 0u) {
		term.current_attr = 0u;
		return;
	}
	term_sgr_apply(term.csi_param0);
	if (term.csi_param_count >= 2u) {
		term_sgr_apply(term.csi_param1);
	}
}

/**
 * Copy current row/column/attribute into single saved terminal slot. No
 * nesting, allocation or screen update.
 */
static void term_ansi_save_cursor(void)
{
	term.saved_col = term.text_col;
	term.saved_row = term.text_row;
	term.saved_attr = term.current_attr;
}

/**
 * Restore saved row/column/attribute then synchronize output/cursor. Saved
 * values come from defaults or save helper, no bounds revalidation.
 */
static void term_ansi_restore_cursor(void)
{
	term.text_col = term.saved_col;
	term.text_row = term.saved_row;
	term.current_attr = term.saved_attr;
	screen_sync();
}

/**
 * For private CSI, mode 7 enables autowrap;25 shows cursor/SAT;
 * other/absent mode ignored. Serialized parser/screen state, no error result.
 */
static void term_ansi_decset(void)
{
	if (term.csi_param_count == 0u) {
		return;
	}
	if (term.csi_param0 == 7u) {
		term.auto_wrap = 1u;
		return;
	}
	if (term.csi_param0 == 25u) {

		term.cursor_visible = 1u;
		screen_sync();
	}
}

/**
 * For private CSI, mode 7 disables autowrap;25 hides cursor/SAT;
 * other/absent mode ignored. Serialized parser/screen state, no error result.
 */
static void term_ansi_decrst(void)
{
	if (term.csi_param_count == 0u) {
		return;
	}
	if (term.csi_param0 == 7u) {
		term.auto_wrap = 0u;
		return;
	}
	if (term.csi_param0 == 25u) {

		term.cursor_visible = 0u;
		screen_sync();
	}
}

/**
 * Default CSI count 1 and clamp to remaining rows, insert rows.
 * Caller owns validated current cursor/terminal state; no result or rollback.
 */
static void term_ansi_insert_lines(void)
{
	uint8_t n = term_param0_default1();
	uint8_t avail = (uint8_t)(TERM_ROWS - term.text_row);

	if (n > avail) {
		n = avail;
	}

	term_insert_lines(n);
}

/**
 * Default CSI count to 1, clamp to remaining rows, then
 * delete lines. Cursor position remains; no error result.
 */
static void term_ansi_delete_lines(void)
{
	uint8_t n = term_param0_default1();
	uint8_t avail = (uint8_t)(TERM_ROWS - term.text_row);

	if (n > avail) {
		n = avail;
	}

	term_delete_lines(n);
}

/**
 * Execute final CSI command using at-most-two stored 8-bit parameters. Private
 * h/l handled separately; other private/unknown finals consumed. Operations
 * may move the cursor or erase the screen or mutate parser state; no reply/error channel,
 * singleton renderer serialized.
 *
 * Implementation walkthrough:
 * 1. Decode private DEC modes first; unsupported private finals are consumed.
 * 2. Apply supported terminal state/screen command with bounded stored
 * parameters.
 * 3. Consume unsupported final without inventing a reply or error channel.
 */
static void term_dispatch_csi(uint8_t command)
{
	/*
	 * Phase 1 — Decode private DEC modes first; unsupported private finals are
	 * consumed.
	 */
	if (term.csi_private != 0u) {
		if (command == 'h') {
			term_ansi_decset();
		} else if (command == 'l') {
			term_ansi_decrst();
		}
		return; /* unsupported DEC private: consumed */
	}

	/*
	 * Phase 2 — Apply supported terminal state/screen command with bounded stored
	 * parameters.
	 */
	switch (command) {
	case 'G':
		term_ansi_cha();
		break;
	case 'A':
		term_ansi_cursor_up_n(term_param0_default1());
		break;
	case 'B':
		term_ansi_cursor_down_n(term_param0_default1());
		break;
	case 'C':
		term_ansi_cursor_right_n(term_param0_default1());
		break;
	case 'D':
		term_ansi_cursor_left_n(term_param0_default1());
		break;
	case 'H':
	case 'f':
		term_ansi_cup();
		break;
	case 'd':
		term_ansi_vpa();
		break;
	case 'J':
		term_ansi_ed();
		break;
	case 'K':
		term_ansi_el();
		break;
	case 'X':
		term_ansi_ech();
		break;
	case 'm':
		term_ansi_sgr();
		break;
	case 's':
		term_ansi_save_cursor();
		break;
	case 'u':
		term_ansi_restore_cursor();
		break;
	case 'L':
		term_ansi_insert_lines();
		break;
	case 'M':
		term_ansi_delete_lines();
		break;
	/*
	 * Phase 3 — Consume unsupported final without inventing a reply or error
	 * channel.
	 */
	default:
		/*
		 * 'c', 'n' (device attributes/status) and every unknown final byte: consumed
		 * safely.
		 */
		break;
	}
}

/**
 * Accumulate decimal bytes modulo 256, accept initial private marker and up to
 * two semicolon-separated values. On final byte store parameter, reset
 * parser/ESC state before dispatch. Extra parameters discarded; no
 * syntax-error result or retained buffer.
 *
 * Implementation walkthrough:
 * 1. Accumulate 8-bit decimal value while parser stays CSI.
 * 2. Handle private marker/separator without dispatching partial sequence.
 * 3. Finalize parameter and reset parser/ESC before executing final byte.
 */
static void term_csi(uint8_t byte)
{
	/*
	 * Phase 1 — Accumulate 8-bit decimal value while parser stays CSI.
	 */
	if (byte >= '0' && byte <= '9') {
		term.csi_accum = (uint8_t)(
			(uint8_t)(term.csi_accum * 10u) +
			(uint8_t)(byte - '0'));
		return;
	}
	/*
	 * Phase 2 — Handle private marker/separator without dispatching partial
	 * sequence.
	 */
	if (byte == '?') {
		if (term.csi_param_count == 0u) {
			term.csi_private = 1u;
		}
		return;
	}
	if (byte == ';') {
		term_store_param();
		return;
	}
	/*
	 * Phase 3 — Finalize parameter and reset parser/ESC before executing final
	 * byte.
	 */
	term_store_param();
	term.term_state = TERM_NORMAL;
	term.esc_count = 0u;
	term_dispatch_csi(byte);
}

/**
 * Consume byte in ESC state: reset default state first, track consecutive
 * ESC/reset, select CSI/charset substate or execute supported control. Unknown
 * finals consumed; full-reset status ignored. Singleton parser state survives
 * across writes; no buffer retained.
 *
 * Implementation walkthrough:
 * 1. Default back to normal before interpreting final byte.
 * 2. Track consecutive ESC and perform full reset on third.
 * 3. Enter bounded parser substate or execute terminal control; unknown finals
 * consumed.
 */
static void term_esc(uint8_t byte)
{
	/*
	 * Phase 1 — Default back to normal before interpreting final byte.
	 */
	term.term_state = TERM_NORMAL;

	/*
	 * Phase 2 — Track consecutive ESC and perform full reset on third.
	 */
	if (byte == 0x1Bu) {

		if (term.esc_count == 2u) {
			/*
			 * Third ESC: full display reset (RIS).
			 */
			term_set_defaults();
			(void)screen_init();
			return;
		}
		term.esc_count =
			(uint8_t)(term.esc_count + 1u);
		term.term_state = TERM_ESC;
		return;
	}
	term.esc_count = 0u;

	/*
	 * Phase 3 — Enter bounded parser substate or execute terminal control;
	 * unknown finals consumed.
	 */
	switch (byte) {
	case '[':
		term.term_state = TERM_CSI;
		term.csi_param_count = 0u;
		term.csi_accum = 0u;
		term.csi_private = 0u;
		term.csi_param0 = 0u;
		term.csi_param1 = 0u;
		break;
	case '#':
		term.term_state = TERM_ESC_HASH;
		break;
	case '(':
	case ')':
	case 'O':
		term.term_state = TERM_CHARSET;
		break;
	case 'D':
		term_lf(); /* IND */
		break;
	case 'E':
		term_nel();
		break;
	case 'M':
		term_ri(); /* RI; scroll-down at top deferred */
		break;
	case '7':
		term_ansi_save_cursor();
		break;
	case '8':
		term_ansi_restore_cursor();
		break;
	case 'c':
		term_set_defaults();
		(void)screen_init();
		break;
	default:
		/*
		 * ESC H/Z/=/ > and unknown ESC finals: consumed.
		 */
		break;
	}
}

/**
 * Consume one terminal byte using singleton NORMAL/ESC/CSI/charset state,
 * dispatch controls after completed printable spans. Parser state
 * persists across writes; reset/helper errors have no return channel. Caller
 * initializes/serializes renderer and keeps domain mapped.
 *
 * Implementation walkthrough:
 * 1. Continue existing escape/parser substate before ordinary byte
 * interpretation.
 * 2. Enter escape state or reset after the preceding span.
 * 3. Dispatch controls. Ignore unhandled controls.
 */
static void term_feed(uint8_t byte)
{
	/*
	 * Phase 1 — Continue existing escape/parser substate before ordinary byte
	 * interpretation.
	 */
	if (term.term_state == TERM_ESC) {
		term_esc(byte);
		return;
	}
	if (term.term_state == TERM_CSI) {
		term_csi(byte);
		return;
	}
	if (term.term_state == TERM_ESC_HASH ||
	    term.term_state == TERM_CHARSET) {
		/*
		 * ESC # x / ESC ( ) O x: consume the one final byte.
		 */
		term.term_state = TERM_NORMAL;
		term.esc_count = 0u;
		return;
	}

	/*
	 * Phase 2 — Enter escape state or reset after the preceding span.
	 */
	if (byte == 0x1Bu) {

		if (term.esc_count == 2u) {
			/*
			 * Third ESC: full display reset (RIS).
			 */
			term_set_defaults();
			(void)screen_init();
			return;
		}
		term.esc_count =
			(uint8_t)(term.esc_count + 1u);
		term.term_state = TERM_ESC;
		return;
	}
	term.esc_count = 0u;

	/*
	 * Phase 3 — Dispatch controls. Ignore unhandled controls.
	 */
	if (byte == 0x08u) {
		term_bs();
		return;
	}
	if (byte == 0x09u) {
		term_tab();
		return;
	}
	if (byte == 0x0Du) {
		term_cr();
		return;
	}
	if (byte == 0x0Au || byte == 0x0Bu) {
		term_lf(); /* LF and VT */
		return;
	}
	if (byte == 0x0Cu) {
		screen_clear_runtime(); /* FF */
		return;
	}
	/* term_write already consumed any ordinary printable bytes. */
}


/**
 * Consume one visible span. Run detection never reads beyond the current row
 * or into a following control. Apply the margin exactly once at run end.
 */
void term_write(const uint8_t *bytes, uint16_t length)
{
    while (length) {
        if (term.term_state == TERM_NORMAL && *bytes >= 32u) {
            uint8_t room = TERM_COLUMNS - term.text_col;
            uint8_t n = 1u;
            if (length < room) room = (uint8_t)length;
            while (n < room && bytes[n] >= 32u) ++n;
            term.esc_count = 0u;
            screen_text(bytes, n);
            term.text_col += n - 1u;
            term_advance_cursor();
            bytes += n;
            length -= n;
        } else {
            term_feed(*bytes++);
            --length;
        }
    }
    screen_sync();
}

/** Apply whole prevalidated records. TEXT is literal, including controls.
 * A right-edge TEXT clamps the cursor. STATE can subsequently override it. */
void term_records(const uint8_t *p, uint16_t length)
{
    while (length) {
        uint8_t n = p[1];
        if (*p == KCONSOLE_RENDER_SCROLL) {
            screen_scroll(p[2], p[3], p[4], p[5]);
        } else if (*p == KCONSOLE_RENDER_INVERT) {
            screen_invert(p[2], p[3], p[5]);
        } else {
            term.text_col = p[2];
            term.text_row = p[3];
            term.current_attr = p[4];
            if (*p == KCONSOLE_RENDER_TEXT) {
                screen_text(p + 6, p[5]);
                term.text_col += p[5];
                if (term.text_col == TERM_COLUMNS) --term.text_col;
            } else term.cursor_visible = p[5];
        }
        p += n;
        length -= n;
    }
    screen_sync();
}
