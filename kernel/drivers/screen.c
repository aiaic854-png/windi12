// The screen: a picture in memory that the graphics card shows, a text console drawn into
// it, and /dev/fb0 for programs that want to draw themselves.
#include "dev.h"
#include "fs.h"

static struct boot_fb fb;
static u32 *vram;                                         // mapped "write combining"
static bool blanked;

struct cell { u32 ch; u32 fg, bg; };
#define A_REVERSE (1u << 31)
#define A_UNDER (1u << 30)
#define A_BOLD (1u << 29)

static struct cell *cells, *shown, *other_screen, *history;
static int cols = 80, rows = 25, cw = 8, ch = 16, hist_rows = 1000, hist_at, hist_used, view;
static int cx, cy, sx, sy, top, bot;
static u32 fg = 0xd8dee9, bg = 0x0b1020, attr;
static bool wrap_next, autowrap = true, cursor_on = true, app_cursor, graphics_set, dirty, in_alt;
static u32 saved_fg, saved_bg, saved_attr;
static int px, py;                                        // where the cursor was drawn last

extern const u8 font_data[];
static u32 glyphs;
static const u32 *codes;
static const u8 *glyph_bits;
static u16 fast[0x600];

static const u32 palette[16] = { 0x1b2333, 0xe05561, 0x8cc265, 0xd18f52, 0x4aa5f0, 0xc162de, 0x42b3c2, 0xd8dee9,
                                 0x5c6b8a, 0xff616e, 0xa5e075, 0xf0a45d, 0x4dc4ff, 0xde73ff, 0x4cd1e0, 0xffffff };

// ---- drawing ----------------------------------------------------------------------------

static void pick_font(void)
{
	u32 n, sizes;
	memcpy(&n, font_data + 4, 4);
	memcpy(&sizes, font_data + 8, 4);
	glyphs = n;
	codes = (const u32 *)(font_data + 12);
	const u8 *p = font_data + 12 + n * 4;
	int want = fb.width >= 3000 ? 2 : fb.width >= 1900 ? 1 : 0;
	for (int i = 0;; i++) {
		u32 w, h;
		memcpy(&w, p, 4);
		memcpy(&h, p + 4, 4);
		p += 8;
		if (i == want) {
			cw = w;
			ch = h;
			glyph_bits = p;
			break;
		}
		p += n * w * h / 2;
	}
	for (u32 i = 0; i < n; i++)
		if (codes[i] < ARRAY_LEN(fast))
			fast[codes[i]] = i;
}

static const u8 *glyph(u32 c)
{
	u32 i = 0;
	if (c < ARRAY_LEN(fast)) {
		i = fast[c];
		if (!i && c != ' ')
			i = glyphs - 1;
	} else {
		u32 lo = 0, hi = glyphs;
		while (hi - lo > 1) {
			u32 m = (lo + hi) / 2;
			if (codes[m] <= c)
				lo = m;
			else
				hi = m;
		}
		i = codes[lo] == c ? lo : glyphs - 1;
	}
	return glyph_bits + i * (cw * ch / 2);
}

static u32 to_pixel(u32 rgb)
{
	return (rgb >> 16 & 255) << fb.red_pos | (rgb >> 8 & 255) << fb.green_pos | (rgb & 255) << fb.blue_pos;
}

static u32 mix(u32 a, u32 b, u32 t)                       // t of 15 parts b
{
	u32 rb = ((a & 0xff00ff) * (15 - t) + (b & 0xff00ff) * t) / 15, r = 0;
	for (int s = 0; s < 24; s += 8)
		r |= ((a >> s & 255) * (15 - t) + (b >> s & 255) * t) / 15 << s;
	(void)rb;
	return r;
}

static void draw_cell(int x, int y, const struct cell *c, bool cursor)
{
	u32 f = c->fg & 0xffffff, b = c->bg & 0xffffff;
	if (!!(c->fg & A_REVERSE) != cursor) {
		u32 t = f;
		f = b;
		b = t;
	}
	static u32 lf = 1, lb = 1, shade[16];
	if (f != lf || b != lb) {
		for (u32 i = 0; i < 16; i++)
			shade[i] = to_pixel(mix(b, f, i));
		lf = f;
		lb = b;
	}
	const u8 *g = glyph(c->ch ? c->ch : ' ');
	for (int j = 0; j < ch; j++) {
		u32 *p = (u32 *)((u8 *)vram + (y * ch + j) * fb.pitch) + x * cw;
		if (c->fg & A_UNDER && j == ch - 2) {
			for (int i = 0; i < cw; i++)
				p[i] = shade[15];
			g += cw / 2;
			continue;
		}
		for (int i = 0; i < cw; i += 2, g++) {
			p[i] = shade[*g & 15];
			p[i + 1] = shade[*g >> 4];
		}
	}
}

static const struct cell *visible(int y)
{
	if (y < view) {                                   // looking back
		int r = hist_at - view + y;
		return history + ((r % hist_rows + hist_rows) % hist_rows) * cols;
	}
	return cells + (y - view) * cols;
}

static void refresh(void)
{
	if (!vram || blanked || !cells)
		return;
	dirty = false;
	bool on = cursor_on && !view;
	if (px < cols && py < rows)
		shown[py * cols + px].ch = ~0u;           // draw over the old cursor
	for (int y = 0; y < rows; y++) {
		const struct cell *c = visible(y);
		struct cell *s = shown + y * cols;
		for (int x = 0; x < cols; x++) {
			bool cur = on && x == MIN(cx, cols - 1) && y == cy;
			if (!cur && !memcmp(&c[x], &s[x], sizeof *c))
				continue;
			draw_cell(x, y, &c[x], cur);
			s[x] = c[x];
		}
	}
	px = MIN(cx, cols - 1);
	py = cy;
}

// ---- text -------------------------------------------------------------------------------

static struct cell blank(void) { return (struct cell){ ' ', fg & 0xffffff, bg }; }

static void clear(int from, int to)
{
	struct cell b = blank();
	for (int i = from; i < to; i++)
		cells[i] = b;
}

static void scroll_up(int a, int b, int n)
{
	n = MIN(n, b - a);
	if (!a && !in_alt && history)
		for (int i = 0; i < n; i++) {
			memcpy(history + hist_at * cols, cells + i * cols, cols * sizeof *cells);
			hist_at = (hist_at + 1) % hist_rows;
			hist_used = MIN(hist_used + 1, hist_rows);
			if (view)
				view = MIN(view + 1, hist_used);
		}
	memmove(cells + a * cols, cells + (a + n) * cols, (b - a - n) * cols * sizeof *cells);
	clear((b - n) * cols, b * cols);
}

static void scroll_down(int a, int b, int n)
{
	n = MIN(n, b - a);
	memmove(cells + (a + n) * cols, cells + a * cols, (b - a - n) * cols * sizeof *cells);
	clear(a * cols, (a + n) * cols);
}

static void newline(void)
{
	if (cy == bot - 1)
		scroll_up(top, bot, 1);
	else if (cy < rows - 1)
		cy++;
}

static void put_char(u32 c)
{
	static const u16 lines[] = { 0x25c6, 0x2592, 0x2409, 0x240c, 0x240d, 0x240a, 0xb0, 0xb1, 0x2424, 0x240b, 0x2518, 0x2510, 0x250c, 0x2514, 0x253c,
	                             0x23ba, 0x23bb, 0x2500, 0x23bc, 0x23bd, 0x251c, 0x2524, 0x2534, 0x252c, 0x2502, 0x2264, 0x2265, 0x3c0, 0x2260, 0xa3, 0xb7 };
	if (graphics_set && c >= '`' && c <= '~')
		c = lines[c - '`'];
	if (wrap_next && autowrap) {
		cx = 0;
		newline();
	}
	wrap_next = false;
	u32 f = attr & A_BOLD && fg == palette[0] ? palette[8] : fg;
	cells[cy * cols + cx] = (struct cell){ c, f | (attr & (A_REVERSE | A_UNDER)), bg };
	if (cx == cols - 1)
		wrap_next = true;
	else
		cx++;
}

static int par[16], npar;
static bool question, colon;
static enum { S_TEXT, S_ESC, S_CSI, S_OSC, S_CHARSET, S_SKIP } state;

static u32 color256(int n)
{
	if (n < 16)
		return palette[n & 15];
	if (n >= 232)
		return (8 + (n - 232) * 10) * 0x10101;
	static const u8 l[6] = { 0, 95, 135, 175, 215, 255 };
	n -= 16;
	return l[n / 36 % 6] << 16 | l[n / 6 % 6] << 8 | l[n % 6];
}

static void sgr(void)
{
	for (int i = 0; i <= npar; i++) {
		int p = par[i];
		if (!p) {
			fg = palette[7];
			bg = 0x0b1020;
			attr = 0;
		} else if (p == 1) attr |= A_BOLD;
		else if (p == 4) attr |= A_UNDER;
		else if (p == 7) attr |= A_REVERSE;
		else if (p == 22) attr &= ~A_BOLD;
		else if (p == 24) attr &= ~A_UNDER;
		else if (p == 27) attr &= ~A_REVERSE;
		else if (p >= 30 && p <= 37) fg = palette[p - 30 + (attr & A_BOLD ? 8 : 0)];
		else if (p >= 90 && p <= 97) fg = palette[p - 82];
		else if (p >= 40 && p <= 47) bg = palette[p - 40];
		else if (p >= 100 && p <= 107) bg = palette[p - 92];
		else if (p == 39) fg = palette[7];
		else if (p == 49) bg = 0x0b1020;
		else if (p == 38 || p == 48) {
			u32 c = 0;
			if (i + 2 <= npar && par[i + 1] == 5) {
				c = color256(par[i + 2]);
				i += 2;
			} else if (i + 4 <= npar && par[i + 1] == 2) {
				c = (par[i + 2] & 255) << 16 | (par[i + 3] & 255) << 8 | (par[i + 4] & 255);
				i += 4;
			}
			if (p == 38)
				fg = c;
			else
				bg = c;
		}
	}
}

static void csi(char c)
{
	int n = MAX(par[0], 1), x;
	char reply[32];
	int line = cy * cols;
	wrap_next = false;
	switch (c) {
	case 'A': cy = MAX(cy - n, cy >= top ? top : 0); break;
	case 'B': case 'e': cy = MIN(cy + n, cy < bot ? bot - 1 : rows - 1); break;
	case 'C': case 'a': cx = MIN(cx + n, cols - 1); break;
	case 'D': cx = MAX(cx - n, 0); break;
	case 'E': cx = 0; cy = MIN(cy + n, rows - 1); break;
	case 'F': cx = 0; cy = MAX(cy - n, 0); break;
	case 'G': case '`': cx = MIN(n, cols) - 1; break;
	case 'd': cy = MIN(n, rows) - 1; break;
	case 'H': case 'f':
		cy = MIN(n, rows) - 1;
		cx = MIN(MAX(npar ? par[1] : 1, 1), cols) - 1;
		break;
	case 'J':
		if (par[0] == 0) clear(line + cx, rows * cols);
		else if (par[0] == 1) clear(0, line + cx + 1);
		else clear(0, rows * cols);
		break;
	case 'K':
		clear(par[0] == 0 ? line + cx : line, par[0] == 1 ? line + cx + 1 : line + cols);
		break;
	case 'L': if (cy >= top && cy < bot) scroll_down(cy, bot, n); break;
	case 'M':
		if (cy >= top && cy < bot) {
			n = MIN(n, bot - cy);
			memmove(cells + line, cells + line + n * cols, (bot - cy - n) * cols * sizeof *cells);
			clear((bot - n) * cols, bot * cols);
		}
		break;
	case 'P':
		n = MIN(n, cols - cx);
		memmove(cells + line + cx, cells + line + cx + n, (cols - cx - n) * sizeof *cells);
		clear(line + cols - n, line + cols);
		break;
	case '@':
		n = MIN(n, cols - cx);
		memmove(cells + line + cx + n, cells + line + cx, (cols - cx - n) * sizeof *cells);
		clear(line + cx, line + cx + n);
		break;
	case 'X': clear(line + cx, line + MIN(cx + n, cols)); break;
	case 'S': scroll_up(top, bot, n); break;
	case 'T': scroll_down(top, bot, n); break;
	case 'm': if (!question) sgr(); break;
	case 'r':
		top = MAX(par[0], 1) - 1;
		bot = npar && par[1] ? MIN(par[1], rows) : rows;
		if (top >= bot - 1)
			top = 0, bot = rows;
		cx = cy = 0;
		break;
	case 's': sx = cx, sy = cy; break;
	case 'u': cx = sx, cy = sy; break;
	case 'n':
		if (par[0] == 6 && console_tty)
			tty_input(console_tty, reply, snprintf(reply, sizeof reply, "\033[%d;%dR", cy + 1, cx + 1));
		else if (par[0] == 5 && console_tty)
			tty_input(console_tty, "\033[0n", 4);
		break;
	case 'c': if (!par[0] && !question && console_tty) tty_input(console_tty, "\033[?6c", 5); break;
	case 'h': case 'l':
		for (int i = 0; question && i <= npar; i++) {
			bool on = c == 'h';
			if (par[i] == 1) app_cursor = on;
			else if (par[i] == 7) autowrap = on;
			else if (par[i] == 25) cursor_on = on;
			else if ((par[i] == 1049 || par[i] == 47 || par[i] == 1047) && on != in_alt && other_screen) {
				if (on)
					sx = cx, sy = cy;
				for (x = 0; x < cols * rows; x++) {
					struct cell t = cells[x];
					cells[x] = other_screen[x];
					other_screen[x] = t;
				}
				in_alt = on;
				if (on)
					clear(0, cols * rows);
				else
					cx = sx, cy = sy;
			}
		}
		break;
	}
}

static void one(u32 c)
{
	switch (state) {
	case S_TEXT:
		if (c == 27) state = S_ESC;
		else if (c == '\n' || c == 11 || c == 12) newline(), wrap_next = false;
		else if (c == '\r') cx = 0, wrap_next = false;
		else if (c == '\b') cx = MAX(cx - 1, 0), wrap_next = false;
		else if (c == '\t') cx = MIN((cx | 7) + 1, cols - 1);
		else if (c == 14) graphics_set = true;
		else if (c == 15) graphics_set = false;
		else if (c >= 32 && c != 127) put_char(c);
		break;
	case S_ESC:
		state = S_TEXT;
		switch (c) {
		case '[':
			state = S_CSI;
			memset(par, 0, sizeof par);
			npar = 0;
			question = colon = false;
			break;
		case ']': case 'P': case '_': case '^': state = S_OSC; break;
		case '(': case ')': state = S_CHARSET; break;
		case '#': case '%': state = S_SKIP; break;
		case 'D': newline(); break;
		case 'E': cx = 0; newline(); break;
		case 'M':
			if (cy == top)
				scroll_down(top, bot, 1);
			else if (cy)
				cy--;
			break;
		case '7': sx = cx, sy = cy, saved_fg = fg, saved_bg = bg, saved_attr = attr; break;
		case '8': cx = sx, cy = sy, fg = saved_fg, bg = saved_bg, attr = saved_attr; break;
		case 'c':
			fg = palette[7], bg = 0x0b1020, attr = 0;
			top = 0, bot = rows, cx = cy = 0;
			cursor_on = autowrap = true;
			app_cursor = graphics_set = false;
			clear(0, rows * cols);
			break;
		}
		break;
	case S_CSI:
		if (c >= '0' && c <= '9') par[npar] = MIN(par[npar] * 10 + (int)c - '0', 9999);
		else if (c == ';' || c == ':') npar = MIN(npar + 1, 15);
		else if (c == '?' || c == '>' || c == '=' || c == '<') question = true;
		else if (c == '[') state = S_SKIP;        // a function key echoed back
		else if (c >= 0x40 && c <= 0x7e) {
			state = S_TEXT;
			csi(c);
		}
		break;
	case S_OSC:
		if (c == 7) state = S_TEXT;
		else if (c == 27) state = S_SKIP;         // ESC \ ends it
		break;
	case S_CHARSET: graphics_set = c == '0'; state = S_TEXT; break;
	case S_SKIP: state = S_TEXT; break;
	}
}

void console_write(const char *s, size_t n)
{
	static u32 uc;
	static int left;
	if (!cells)
		return;
	if (view) {
		view = 0;
		dirty = true;
	}
	for (size_t i = 0; i < n; i++) {
		u8 c = s[i];
		if (left && (c & 0xc0) == 0x80) {
			uc = uc << 6 | (c & 63);
			if (!--left)
				one(uc);
			continue;
		}
		left = 0;
		if (c < 0x80) one(c);
		else if (c >= 0xf0) uc = c & 7, left = 3;
		else if (c >= 0xe0) uc = c & 15, left = 2;
		else if (c >= 0xc0) uc = c & 31, left = 1;
	}
	dirty = true;
	if (in_panic || !current_thread())
		refresh();
}

bool tty_app_cursor(void) { return app_cursor; }

void console_scroll(int dir)
{
	view = MAX(0, MIN(view + dir * (rows / 2), MIN(hist_used, hist_rows - rows)));
	dirty = true;
}

void console_size(int *c, int *r)
{
	*c = cols;
	*r = rows;
}

void console_blank(bool b)
{
	blanked = b;
	if (!b && shown)
		memset(shown, 0xff, cols * rows * sizeof *shown);
	if (vram && !b)
		for (u32 y = 0; y < fb.height; y++)
			for (u32 x = 0; x < fb.width; x++)
				((u32 *)((u8 *)vram + y * fb.pitch))[x] = to_pixel(0x0b1020);
	dirty = true;
}

// Text is drawn at most 50 times a second, however fast it arrives.
static void painter(void *arg)
{
	(void)arg;
	for (;;) {
		if (dirty)
			refresh();
		sleep_ms(20);
	}
}

void fb_early(struct boot_fb *b)
{
	fb = *b;
	if (!fb.addr || fb.bpp != 32)
		return;
	vram = ioremap(fb.addr, (u64)fb.pitch * fb.height, PTE_WC);
	pick_font();
	cols = fb.width / cw;
	rows = fb.height / ch;
	bot = rows;
	size_t n = cols * rows * sizeof(struct cell);
	cells = kmalloc(n);
	shown = kmalloc(n);
	other_screen = kzalloc(n);
	history = kzalloc((size_t)hist_rows * cols * sizeof(struct cell));
	if (!cells || !shown) {
		cells = NULL;
		return;
	}
	clear(0, cols * rows);
	console_blank(false);
	refresh();
}

// ---- /dev/fb0 ---------------------------------------------------------------------------

static i64 fb_ioctl(struct file *f, u32 cmd, u64 arg)
{
	(void)f;
	if (cmd == 0x4600) {                              // FBIOGET_VSCREENINFO
		u32 v[40] = { fb.width, fb.height, fb.width, fb.height, 0, 0, 32, 0 };
		v[8] = fb.red_pos, v[9] = fb.red_size;
		v[11] = fb.green_pos, v[12] = fb.green_size;
		v[14] = fb.blue_pos, v[15] = fb.blue_size;
		v[22] = fb.width * 264 / 1000, v[21] = fb.height * 264 / 1000;
		return copy_to_user((void *)arg, v, sizeof v);
	}
	if (cmd == 0x4602) {                              // FBIOGET_FSCREENINFO
		struct { char id[16]; u64 start; u32 len, type, type_aux, visual; u16 xpan, ypan, ywrap; u32 line; u64 mmio; u32 mmio_len, accel; u16 cap, res[2]; } v = {
			.id = "windi", .start = fb.addr, .len = fb.pitch * fb.height, .visual = 2, .line = fb.pitch };
		return copy_to_user((void *)arg, &v, sizeof v);
	}
	if (cmd == 0x4601) {                              // FBIOPUT_VSCREENINFO: only what is set already
		u32 v[8];
		if (copy_from_user(v, (void *)arg, sizeof v))
			return -EFAULT;
		return v[0] == fb.width && v[1] == fb.height && v[6] == 32 ? 0 : -EINVAL;
	}
	return cmd == 0x4606 || cmd == 0x4611 ? 0 : -EINVAL;
}

static i64 fb_mmap(struct file *f, struct mm *mm, u64 addr, u64 len, u32 fl, u64 off, bool fixed)
{
	if (off + len > ALIGN_UP((u64)fb.pitch * fb.height, PAGE_SIZE))
		return -EINVAL;
	return vm_map(mm, addr, len, fl | VM_DEVICE | VM_WC, f, NULL, fb.addr + off, fixed);
}

static ssize_t fb_rw(void *user, size_t n, u64 *pos, bool write)
{
	u64 size = (u64)fb.pitch * fb.height;
	if (*pos >= size)
		return write ? -ENOSPC : 0;
	n = MIN(n, size - *pos);
	int e = write ? copy_from_user((u8 *)vram + *pos, user, n) : copy_to_user(user, (u8 *)vram + *pos, n);
	if (e)
		return e;
	*pos += n;
	return n;
}
static ssize_t fb_read(struct file *f, void *u, size_t n, u64 *pos) { (void)f; return fb_rw(u, n, pos, false); }
static ssize_t fb_write(struct file *f, const void *u, size_t n, u64 *pos) { (void)f; return fb_rw((void *)u, n, pos, true); }
static i64 fb_seek(struct file *f, i64 o, int w)
{
	i64 to = w == 0 ? o : w == 1 ? (i64)f->pos + o : (i64)((u64)fb.pitch * fb.height) + o;
	return to < 0 ? -EINVAL : (i64)(f->pos = to);
}
static const struct file_ops fb_fops = { .read = fb_read, .write = fb_write, .ioctl = fb_ioctl, .mmap = fb_mmap, .seek = fb_seek };

void fb_init(void)
{
	if (!vram)
		return;
	kthread("screen", painter, NULL);
	dev_register_char(MKDEV(29, 0), "fb0", 0660, &fb_fops);
	kdebug("screen: %ux%u, %d columns, %d lines\n", fb.width, fb.height, cols, rows);
}

void display_register(void) {}
