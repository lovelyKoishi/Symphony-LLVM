/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_TEXT_CONSOLE_H
#define _ASM_SYMPHONY_TEXT_CONSOLE_H

#define SYMPHONY_TEXT_WIDTH	96
#define SYMPHONY_TEXT_HEIGHT	40
#define SYMPHONY_TEXT_CELLS	(SYMPHONY_TEXT_WIDTH * SYMPHONY_TEXT_HEIGHT)

#ifdef CONFIG_SYMPHONY_CONSOLE_ASCII32
typedef unsigned int symphony_text_cell;
#define SYMPHONY_TEXT_MODE	1
#else
typedef unsigned char symphony_text_cell;
#define SYMPHONY_TEXT_MODE	0
#endif

#define SYMPHONY_TEXT_BYTES	(SYMPHONY_TEXT_CELLS * sizeof(symphony_text_cell))

struct symphony_text_console {
	volatile symphony_text_cell *cells;
	unsigned int row;
	unsigned int column;
#ifdef CONFIG_SYMPHONY_CONSOLE_ASCII32
	unsigned char foreground, background;
	unsigned char bold, reverse;
	enum { TEXT_PLAIN, TEXT_ESCAPE, TEXT_CSI, TEXT_DISCARD } parser;
	unsigned int parameter;
	unsigned int parameters;
	unsigned char sgr[8];
	unsigned int cursor_cell;
	symphony_text_cell cursor_saved;
	unsigned char cursor_drawn;
#endif
};

#ifdef CONFIG_SYMPHONY_CONSOLE_ASCII32
static inline symphony_text_cell symphony_text_encode(struct symphony_text_console *text,
						      unsigned char byte);

static inline void symphony_text_hide_cursor(struct symphony_text_console *text)
{
	if (text->cursor_drawn) {
		text->cells[text->cursor_cell] = text->cursor_saved;
		text->cursor_drawn = 0;
	}
}

static inline void symphony_text_show_cursor(struct symphony_text_console *text)
{
	unsigned int column = text->column;
	unsigned int foreground, background;
	symphony_text_cell cell;

	/* A pending wrap leaves the cursor at the last column. */
	if (column == SYMPHONY_TEXT_WIDTH)
		--column;
	text->cursor_cell = text->row * SYMPHONY_TEXT_WIDTH + column;
	cell = text->cells[text->cursor_cell];
	text->cursor_saved = cell;
	foreground = (cell >> 16) & 255;
	background = (cell >> 8) & 255;
	if (foreground == background)
		foreground ^= 255;
	text->cells[text->cursor_cell] = (cell & 0xff0000ffu) |
					(background << 16) | (foreground << 8);
	text->cursor_drawn = 1;
}

static inline void symphony_text_csi(struct symphony_text_console *text,
				    unsigned char command)
{
	unsigned int n = text->parameter ? text->parameter : 1;
	unsigned int row = text->row;
	unsigned int column = text->column;
	unsigned int first, end;
	symphony_text_cell blank;

	if (column == SYMPHONY_TEXT_WIDTH)
		--column;

	switch (command) {
	case 'A':
		row = row >= n ? row - n : 0;
		break;
	case 'B':
		row += n;
		break;
	case 'C':
		column += n;
		break;
	case 'D':
		column = column >= n ? column - n : 0;
		break;
	case 'H':
	case 'f':
		row = text->parameters ? text->sgr[0] : text->parameter;
		column = text->parameters ? text->parameter : 0;
		row = row ? row - 1 : 0;
		column = column ? column - 1 : 0;
		break;
	case 'J':
	case 'K':
		if (text->parameter != 0 && text->parameter != 2)
			return;
		first = row * SYMPHONY_TEXT_WIDTH;
		end = command == 'J' ? SYMPHONY_TEXT_CELLS : first + SYMPHONY_TEXT_WIDTH;
		if (text->parameter == 0)
			first += column;
		else if (command == 'J')
			first = 0;
		blank = symphony_text_encode(text, ' ');
		for (; first < end; ++first)
			text->cells[first] = blank;
		return;
	default:
		return;
	}
	text->row = row < SYMPHONY_TEXT_HEIGHT ? row : SYMPHONY_TEXT_HEIGHT - 1;
	text->column = column < SYMPHONY_TEXT_WIDTH ? column : SYMPHONY_TEXT_WIDTH - 1;
}

static inline void symphony_text_sgr(struct symphony_text_console *text,
				    unsigned int code)
{
	if (code == 0) {
		text->foreground = 15;
		text->background = 0;
		text->bold = 0;
		text->reverse = 0;
	} else if (code == 1) {
		text->bold = 1;
	} else if (code == 22) {
		text->bold = 0;
	} else if (code == 7 || code == 27) {
		text->reverse = code == 7;
	} else if (code >= 30 && code <= 37) {
		text->foreground = code - 30;
	} else if (code == 39) {
		text->foreground = 15;
	} else if (code >= 40 && code <= 47) {
		text->background = code - 40;
	} else if (code == 49) {
		text->background = 0;
	} else if (code >= 90 && code <= 97) {
		text->foreground = code - 90 + 8;
	} else if (code >= 100 && code <= 107) {
		text->background = code - 100 + 8;
	}
}

/* Preserve incomplete sequences across writes. Apply attributes only at 'm'. */
static inline int symphony_text_escape(struct symphony_text_console *text,
				       unsigned char byte)
{
	unsigned int i;

	if (byte == '\033') {
		text->parser = TEXT_ESCAPE;
		return 1;
	}
	if (text->parser == TEXT_ESCAPE) {
		text->parser = byte == '[' ? TEXT_CSI : TEXT_PLAIN;
		text->parameter = text->parameters = 0;
		return byte == '[';
	}
	if (text->parser == TEXT_PLAIN)
		return 0;
	if (byte >= '@' && byte <= '~') {
		if (text->parser == TEXT_CSI && byte == 'm') {
			/* Ignore extended color sequences as a unit. */
			for (i = 0; i < text->parameters; ++i)
				if (text->sgr[i] == 38 || text->sgr[i] == 48)
					break;
			if (i != text->parameters || text->parameter == 38 ||
			    text->parameter == 48) {
				text->parser = TEXT_PLAIN;
				return 1;
			}
			for (i = 0; i < text->parameters; ++i)
				symphony_text_sgr(text, text->sgr[i]);
			symphony_text_sgr(text, text->parameter);
		} else if (text->parser == TEXT_CSI) {
			symphony_text_csi(text, byte);
		}
		text->parser = TEXT_PLAIN;
	} else if (text->parser == TEXT_CSI) {
		if (byte >= '0' && byte <= '9' && text->parameter <= 25)
			text->parameter = text->parameter * 10 + byte - '0';
		else if (byte == ';' && text->parameter <= 255 &&
			 text->parameters < sizeof(text->sgr)) {
			text->sgr[text->parameters++] = text->parameter;
			text->parameter = 0;
		} else {
			text->parser = TEXT_DISCARD;
		}
	}
	return 1;
}
#endif

static inline symphony_text_cell symphony_text_encode(struct symphony_text_console *text,
						      unsigned char byte)
{
#ifdef CONFIG_SYMPHONY_CONSOLE_ASCII32
	/* ANSI palette represented as RGB332. */
	static const unsigned char palette[] = {
		0x00, 0xa0, 0x14, 0xb4, 0x02, 0xa2, 0x16, 0xb6,
		0x49, 0xe0, 0x1c, 0xfc, 0x4b, 0xe3, 0x1f, 0xff,
	};
	unsigned int foreground = text->foreground;
	unsigned int background = text->background;

	if (text->bold)
		foreground |= 8;
	if (text->reverse) {
		unsigned int saved = foreground;

		foreground = background;
		background = saved;
	}
	return ((unsigned int)byte << 24) |
	       ((unsigned int)palette[foreground] << 16) |
	       ((unsigned int)palette[background] << 8);
#else
	return byte;
#endif
}

static inline void symphony_text_init(struct symphony_text_console *text,
				      volatile symphony_text_cell *cells)
{
	unsigned int i;
	symphony_text_cell blank;

	text->cells = cells;
	text->row = text->column = 0;
#ifdef CONFIG_SYMPHONY_CONSOLE_ASCII32
	text->parser = TEXT_PLAIN;
	text->cursor_drawn = 0;
	symphony_text_sgr(text, 0);
#endif
	blank = symphony_text_encode(text, ' ');
	for (i = 0; i < SYMPHONY_TEXT_CELLS; ++i)
		cells[i] = blank;
#ifdef CONFIG_SYMPHONY_CONSOLE_ASCII32
	symphony_text_show_cursor(text);
#endif
}

static inline void symphony_text_newline(struct symphony_text_console *text)
{
	unsigned int i;
	unsigned int last_row = SYMPHONY_TEXT_CELLS - SYMPHONY_TEXT_WIDTH;
	symphony_text_cell blank;

	text->column = 0;
	if (++text->row < SYMPHONY_TEXT_HEIGHT)
		return;
	for (i = 0; i < last_row; ++i)
		text->cells[i] = text->cells[i + SYMPHONY_TEXT_WIDTH];
	blank = symphony_text_encode(text, ' ');
	for (; i < SYMPHONY_TEXT_CELLS; ++i)
		text->cells[i] = blank;
	text->row = SYMPHONY_TEXT_HEIGHT - 1;
}

static inline void symphony_text_write(struct symphony_text_console *text,
				       const char *buffer, unsigned int count)
{
#ifdef CONFIG_SYMPHONY_CONSOLE_ASCII32
	symphony_text_hide_cursor(text);
#endif
	while (count--) {
		unsigned char byte = *buffer++;

#ifdef CONFIG_SYMPHONY_CONSOLE_ASCII32
		if (symphony_text_escape(text, byte) || byte == '\a')
			continue;
#endif
		if (byte == '\n') {
			symphony_text_newline(text);
		} else if (byte == '\r') {
			text->column = 0;
		} else if (byte == '\b') {
			if (text->column)
				--text->column;
		} else {
			if (text->column == SYMPHONY_TEXT_WIDTH)
				symphony_text_newline(text);
			text->cells[text->row * SYMPHONY_TEXT_WIDTH +
				    text->column++] = symphony_text_encode(text, byte);
		}
	}
#ifdef CONFIG_SYMPHONY_CONSOLE_ASCII32
	symphony_text_show_cursor(text);
#endif
}

#endif
