// What a terminal is made of, for tty.c and pty.c.
#pragma once
#include "dev.h"
#include "fs.h"

enum { ISTRIP = 040, INLCR = 0100, IGNCR = 0200, ICRNL = 0400, IXON = 02000, IUTF8 = 040000 };
enum { OPOST = 1, ONLCR = 4, OCRNL = 010, ONLRET = 040 };
enum { ISIG = 1, ICANON = 2, ECHO = 010, ECHOE = 020, ECHOK = 040, ECHONL = 0100, NOFLSH = 0200, TOSTOP = 0400, ECHOCTL = 01000, ECHOKE = 04000, IEXTEN = 0100000 };
enum { VINTR, VQUIT, VERASE, VKILL, VEOF, VTIME, VMIN, VSWTC, VSTART, VSTOP, VSUSP, VEOL, VREPRINT, VDISCARD, VWERASE, VLNEXT, VEOL2 };
#define EOF_MARK 0x100

struct termios { u32 iflag, oflag, cflag, lflag; u8 line, cc[19]; };
struct termios2 { struct termios t; u32 ispeed, ospeed; };
struct winsize { u16 rows, cols, x, y; };

struct tty {
	const char *name;
	u32 rdev;
	struct termios2 tio;
	struct winsize ws;
	u16 q[4096];                                      // finished input
	u32 head, used, lines;
	char line[4096];                                  // the line being typed
	u32 len, col;
	bool literal, stopped, graphics, kbd_off;
	int session, pgrp;
	struct waitq rd, wr;
	void (*out)(struct tty *t, const char *s, size_t n);
	// only for the inner end of a pseudo terminal (pty.c)
	bool pty, hung;                                   // hung: the outer end is closed
	size_t (*room)(struct tty *t);                    // how much out() can take
	void (*users)(struct tty *t, int d);              // one more or one less has it open
};

extern const struct file_ops tty_fops;
void tty_reset(struct tty *t);                            // settings and input as if it was new
struct tty *pty_open(u32 minor, int *err);                // the inner end
int tty_set_termios(struct tty *t, const void *user, bool two, bool flush);
void tty_flush_input(struct tty *t);
void pty_init(void);
