// Pipes and named pipes.
#include "fs.h"

#define PIPE_SIZE (64 * KB)

struct pipe {
	u8 *buf;
	size_t at, used;
	int readers, writers;
	u64 opened_r, opened_w;
	struct waitq rd, wr;
};

static struct pipe *pipe_new(void)
{
	struct pipe *p = kzalloc(sizeof *p);
	if (!p)
		return NULL;
	p->buf = kmalloc(PIPE_SIZE);
	if (!p->buf) {
		kfree(p);
		return NULL;
	}
	waitq_init(&p->rd);
	waitq_init(&p->wr);
	return p;
}

void pipe_free(struct inode *i)
{
	kfree(i->pipe->buf);
	kfree(i->pipe);
	i->pipe = NULL;
}

static ssize_t pipe_read(struct file *f, void *user, size_t n, u64 *pos)
{
	struct pipe *p = f->inode->pipe;
	(void)pos;
	if (!n)
		return 0;
	for (;;) {
		if (!p->used) {
			if (!p->writers)
				return 0;
			if (f->flags & O_NONBLOCK)
				return -EAGAIN;
			int e = wait_event_intr(&p->rd, p->used || !p->writers);
			if (e)
				return e;
			continue;
		}
		size_t done = 0;
		while (done < n && p->used) {
			size_t part = MIN(MIN(n - done, p->used), PIPE_SIZE - p->at);
			size_t at = p->at;
			// copying may sleep: take the bytes out first, so nobody else gets them
			p->at = (p->at + part) % PIPE_SIZE;
			p->used -= part;
			if (copy_to_user((u8 *)user + done, p->buf + at, part))
				return done ? (ssize_t)done : -EFAULT;
			done += part;
		}
		wake_all(&p->wr);
		if (p->used)
			wake_all(&p->rd);
		return done;
	}
}

int pipe_wait_room(struct file *f, size_t n)
{
	struct pipe *p = f->inode->pipe;
	if (!(f->flags & O_ACCMODE) || !p->readers || PIPE_SIZE - p->used >= n)
		return 0;
	return f->flags & O_NONBLOCK ? -EAGAIN : wait_event_intr(&p->wr, PIPE_SIZE - p->used >= n || !p->readers);
}

static ssize_t pipe_write(struct file *f, const void *user, size_t n, u64 *pos)
{
	struct pipe *p = f->inode->pipe;
	size_t done = 0;
	int e = 0;
	(void)pos;
	u8 *tmp = n ? kmalloc(PAGE_SIZE) : NULL;
	if (n && !tmp)
		return -ENOMEM;
	while (done < n) {
		size_t part = MIN(n - done, PAGE_SIZE);
		if (copy_from_user(tmp, (const u8 *)user + done, part)) {
			e = -EFAULT;
			break;
		}
		size_t need = n <= PAGE_SIZE ? n : 1;             // up to 4096 bytes go in one piece or not at all
		if (!p->readers) {
			send_signal_thread(current_thread(), SIGPIPE, NULL);
			e = -EPIPE;
			break;
		}
		if (PIPE_SIZE - p->used < need) {
			if (f->flags & O_NONBLOCK) {
				e = -EAGAIN;
				break;
			}
			e = wait_event_intr(&p->wr, PIPE_SIZE - p->used >= need || !p->readers);
			if (e)
				break;
			continue;
		}
		part = MIN(part, PIPE_SIZE - p->used);
		size_t at = (p->at + p->used) % PIPE_SIZE, first = MIN(part, PIPE_SIZE - at);
		memcpy(p->buf + at, tmp, first);
		memcpy(p->buf, tmp + first, part - first);
		p->used += part;
		done += part;
		wake_all(&p->rd);
	}
	kfree(tmp);
	return done ? (ssize_t)done : e;
}

static u32 pipe_poll(struct file *f, struct polltable *pt)
{
	struct pipe *p = f->inode->pipe;
	u32 r = 0;
	poll_wait(pt, &p->rd);
	poll_wait(pt, &p->wr);
	int acc = f->flags & O_ACCMODE;
	if (acc != O_WRONLY) {
		if (p->used)
			r |= POLLIN | POLLRDNORM;
		if (!p->writers && p->opened_w)
			r |= POLLHUP;
	}
	if (acc != 0) {
		if (PIPE_SIZE - p->used >= PAGE_SIZE)
			r |= POLLOUT | POLLWRNORM;
		if (!p->readers)
			r |= POLLERR;
	}
	return r;
}

static void pipe_release(struct file *f)
{
	struct pipe *p = f->inode->pipe;
	int acc = f->flags & O_ACCMODE;
	if (acc != O_WRONLY)
		p->readers--;
	if (acc != 0)
		p->writers--;
	if (!p->readers && !p->writers)
		p->used = 0;
	wake_all(&p->rd);
	wake_all(&p->wr);
}

static i64 pipe_ioctl(struct file *f, u32 cmd, u64 arg)
{
	if (cmd == 0x541b)
		return put_user((int)f->inode->pipe->used, (int *)arg);
	return -ENOTTY;
}

static i64 no_seek(struct file *f, i64 off, int whence)
{
	(void)f, (void)off, (void)whence;
	return -ESPIPE;
}

const struct file_ops pipe_fops = { .read = pipe_read, .write = pipe_write, .poll = pipe_poll, .release = pipe_release, .ioctl = pipe_ioctl, .seek = no_seek };

int fifo_open(struct inode *i, struct file *f)
{
	int acc = f->flags & O_ACCMODE, e = 0;
	if (!i->pipe && !(i->pipe = pipe_new()))
		return -ENOMEM;
	struct pipe *p = i->pipe;
	if (acc == O_WRONLY && f->flags & O_NONBLOCK && !p->readers)
		return -ENXIO;
	f->ops = &pipe_fops;
	if (acc != O_WRONLY) {
		p->readers++;
		p->opened_r++;
		wake_all(&p->wr);
	}
	if (acc != 0) {
		p->writers++;
		p->opened_w++;
		wake_all(&p->rd);
	}
	u64 w = p->opened_w, r = p->opened_r;
	if (!(f->flags & O_NONBLOCK)) {                   // wait for the other side
		if (acc == 0 && !p->writers)
			e = wait_event_intr(&p->rd, p->writers || p->opened_w != w);
		else if (acc == O_WRONLY && !p->readers)
			e = wait_event_intr(&p->wr, p->readers || p->opened_r != r);
	}
	if (e)
		pipe_release(f);
	return e;
}

int pipe_pair(int fds[2], u32 flags)
{
	static u64 ino = 1;
	struct inode *i = inode_new(NULL, ino++);
	if (!i || !(i->pipe = pipe_new())) {
		if (i)
			inode_put(i);
		return -ENOMEM;
	}
	i->mode = S_IFIFO | 0600;
	i->uid = cur_proc()->cred.euid;
	i->gid = cur_proc()->cred.egid;
	char name[32];
	snprintf(name, sizeof name, "pipe:[%lu]", i->ino);
	struct dentry *d = dentry_alone(i, name);
	if (!d) {
		inode_put(i);
		return -ENOMEM;
	}
	u32 keep = flags & O_NONBLOCK;
	i->pipe->readers = i->pipe->writers = 1;
	i->pipe->opened_r = i->pipe->opened_w = 1;
	struct file *a = file_new(d, i, keep, &pipe_fops), *b = file_new(d, i, keep | O_WRONLY, &pipe_fops);
	dput(d);
	if (!a || !b) {
		if (a)
			file_put(a);
		if (b)
			file_put(b);
		return -ENOMEM;
	}
	fds[0] = fd_install(a, flags & O_CLOEXEC);
	if (fds[0] < 0) {
		file_put(b);
		return fds[0];
	}
	fds[1] = fd_install(b, flags & O_CLOEXEC);
	if (fds[1] < 0) {
		fd_close(fds[0]);
		return fds[1];
	}
	return 0;
}
