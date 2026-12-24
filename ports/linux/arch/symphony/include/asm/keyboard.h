/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_KEYBOARD_H
#define _ASM_SYMPHONY_KEYBOARD_H

static inline unsigned char symphony_tty_arrow(unsigned int event)
{
	if (!(event & 256))
		return 0;
	switch (event & 255) {
	case 1:
		return 'A';
	case 2:
		return 'C';
	case 3:
		return 'B';
	case 4:
		return 'D';
	default:
		return 0;
	}
}

static inline unsigned char symphony_tty_key_mods(unsigned int event,
						  unsigned int *shift,
						  unsigned int *ctrl)
{
	static const char plain[] = "`1234567890-=[]\\;',./";
	static const char upper[] = "~!@#$%^&*()_+{}|:\"<>?";
	unsigned int key = event & 255;
	unsigned int i;

	if (key == 16) {
		*shift = !!(event & 256);
		return 0;
	}
	if (ctrl && key == 15) {
		*ctrl = !!(event & 256);
		return 0;
	}
	if (!(event & 256))
		return 0;
	if (ctrl && *ctrl) {
		if (key >= 'a' && key <= 'z')
			return (unsigned char)(key - 'a' + 1);
		if (key >= 'A' && key <= 'Z')
			return (unsigned char)(key - 'A' + 1);
		if (key == '[')
			return 27;
		if (key == '\\')
			return 28;
		if (key == ']')
			return 29;
	}
	if (key == 13)
		return 127;
	if (key == '\n' || key == '\t')
		return key;
	if (key < 32 || key > 126)
		return 0;
	if (!*shift)
		return key;
	if (key >= 'a' && key <= 'z')
		return key - 'a' + 'A';
	for (i = 0; plain[i]; ++i)
		if (key == plain[i])
			return upper[i];
	return key;
}

static inline unsigned char symphony_tty_key(unsigned int event,
					     unsigned int *shift)
{
	return symphony_tty_key_mods(event, shift, (unsigned int *)0);
}

#endif
