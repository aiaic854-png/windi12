// Files: names (dentries), things (inodes), open files, and what a file system provides.
#pragma once
#include "mm.h"
#include "sched.h"

enum { S_IFMT = 0170000, S_IFSOCK = 0140000, S_IFLNK = 0120000, S_IFREG = 0100000, S_IFBLK = 0060000,
       S_IFDIR = 0040000, S_IFCHR = 0020000, S_IFIFO = 0010000, S_ISUID = 04000, S_ISGID = 02000, S_ISVTX = 01000 };
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#define S_ISLNK(m) (((m) & S_IFMT) == S_IFLNK)
#define S_ISCHR(m) (((m) & S_IFMT) == S_IFCHR)
#define S_ISBLK(m) (((m) & S_IFMT) == S_IFBLK)
#define S_ISFIFO(m) (((m) & S_IFMT) == S_IFIFO)
#define MKDEV(ma, mi) ((u32)(ma) << 20 | (u32)(mi))
#define MAJOR(d) ((u32)(d) >> 20)
#define MINOR(d) ((d) & 0xfffff)

enum { O_WRONLY = 1, O_RDWR = 2, O_ACCMODE = 3, O_CREAT = 0100, O_EXCL = 0200, O_NOCTTY = 0400, O_TRUNC = 01000,
       O_APPEND = 02000, O_NONBLOCK = 04000, O_DSYNC = 010000, O_DIRECT = 040000, O_LARGEFILE = 0100000, O_DIRECTORY = 0200000,
       O_NOFOLLOW = 0400000, O_NOATIME = 01000000, O_CLOEXEC = 02000000, O_SYNC = 04010000, O_PATH = 010000000, O_TMPFILE = 020200000 };
enum { POLLIN = 1, POLLPRI = 2, POLLOUT = 4, POLLERR = 8, POLLHUP = 16, POLLNVAL = 32, POLLRDNORM = 64, POLLRDBAND = 128, POLLWRNORM = 256, POLLRDHUP = 0x2000 };
#define PATH_MAX 4096
#define NAME_MAX 255

struct super;
struct dentry;
struct polltable;

struct time { u64 sec; u32 nsec; };

struct inode {
	u64 ino;
	u32 mode, uid, gid, nlink, rdev, refs;
	u64 size, blocks;                     // blocks of 512 bytes
	struct time atime, mtime, ctime, btime;
	struct super *sb;
	const struct inode_ops *ops;
	const struct file_ops *fops;
	struct mapping map;
	struct mutex lock;                    // contents of a directory, or the size of a file
	struct list hash, lru;
	bool dirty, dead;
	bool in_journal;                      // the journal holds a reference
	bool fleeting;                        // don't remember its name when nobody uses it
	u32 writers, deny_write;              // running programs can't be written to
	void *priv;
	struct pipe *pipe;
	struct list locks;                    // advisory locks
	struct waitq lock_wait;
	u32 fs_flags;
	struct list orphan;                   // no name any more, but still open
	union { u32 block[15]; char *link; u64 data; };
};

typedef int (*dir_emit)(void *arg, const char *name, int len, u64 ino, int type, u64 next);

struct inode_ops {
	struct inode *(*lookup)(struct inode *dir, const char *name, int len);          // +1 reference, ERR_PTR(-ENOENT)
	struct inode *(*create)(struct inode *dir, const char *name, int len, u32 mode, u32 rdev);   // file, directory or device
	int (*symlink)(struct inode *dir, const char *name, int len, const char *target, struct inode **out);
	int (*link)(struct inode *dir, const char *name, int len, struct inode *ino);
	int (*unlink)(struct inode *dir, const char *name, int len, struct inode *ino);
	int (*rmdir)(struct inode *dir, const char *name, int len, struct inode *ino);
	int (*rename)(struct inode *od, const char *on, int ol, struct inode *nd, const char *nn, int nl, struct inode *ino, struct inode *old);
	int (*readdir)(struct inode *dir, u64 *pos, dir_emit fn, void *arg);
	ssize_t (*readlink)(struct inode *ino, char *buf, size_t n);
	int (*truncate)(struct inode *ino, u64 size);
	int (*permission)(struct inode *ino, int want);
	struct dentry *(*follow)(struct inode *ino);                                    // links in /proc that lead straight to a file
	int (*getattr)(struct inode *ino);                                              // bring size etc. up to date
};

struct file {
	int refs;
	u32 flags;
	u64 pos;
	struct dentry *dentry;                // NULL for things without a name (then inode is set directly)
	struct inode *inode;
	const struct file_ops *ops;
	void *priv;
	u64 ra_next, ra_size;                 // reading ahead
	struct mutex pos_lock;
	struct list epolls;
	int owner;
};

struct file_ops {
	ssize_t (*read)(struct file *f, void *user, size_t n, u64 *pos);
	ssize_t (*write)(struct file *f, const void *user, size_t n, u64 *pos);
	i64 (*seek)(struct file *f, i64 off, int whence);
	int (*open)(struct inode *ino, struct file *f);
	void (*release)(struct file *f);
	i64 (*ioctl)(struct file *f, u32 cmd, u64 arg);
	u32 (*poll)(struct file *f, struct polltable *pt);
	i64 (*mmap)(struct file *f, struct mm *mm, u64 addr, u64 len, u32 vmflags, u64 off, bool fixed);
	int (*fsync)(struct file *f, bool data_only);
	int (*readdir)(struct file *f, dir_emit fn, void *arg);
};

struct dentry {
	struct dentry *parent;
	struct inode *inode;
	struct list siblings, children, hash, lru;
	int refs;
	struct super *mounted;                // something is mounted here
	bool unhashed;                        // deleted while in use
	u8 len;
	char *name;
};

struct fs_type {
	const char *name;
	bool needs_disk;
	int (*mount)(struct super *sb, const char *opts);
	struct fs_type *next;
};
struct super_ops {
	int (*sync)(struct super *sb);                       // super block and other bookkeeping
	int (*commit)(struct super *sb);                     // has a journal: everything up to now; -EOPNOTSUPP: has none
	int (*remount)(struct super *sb, bool writable);
	int (*write_inode)(struct inode *ino);
	void (*delete_inode)(struct inode *ino);             // last link and last user are gone
	void (*drop_inode)(struct inode *ino);               // leaves memory
	void (*unmount)(struct super *sb);
	int (*statfs)(struct super *sb, u64 out[8]);         // type bsize blocks bfree bavail files ffree namelen
};
enum { MS_RDONLY = 1, MS_NOSUID = 2, MS_NODEV = 4, MS_NOEXEC = 8, MS_SYNCHRONOUS = 16, MS_REMOUNT = 32, MS_NOATIME = 1024,
       MS_BIND = 4096, MS_MOVE = 8192, MS_REC = 16384, MS_RELATIME = 1 << 21 };
struct super {
	struct list all, inodes;
	const struct fs_type *type;
	const struct super_ops *ops;
	struct blockdev *bdev;
	struct dentry *root, *point;          // point: the directory it covers
	u32 flags, dev;
	bool journaled;
	int inode_count, users, inodes_dirty;
	char source[64];
	void *priv;
	struct list hash[64];
};

// ---- names ------------------------------------------------------------------------------
enum { RESOLVE_NO_XDEV = 1, RESOLVE_NO_MAGICLINKS = 2, RESOLVE_NO_SYMLINKS = 4, RESOLVE_BENEATH = 8, RESOLVE_IN_ROOT = 16, RESOLVE_CACHED = 32 };
enum { LOOKUP_NOFOLLOW = 1, LOOKUP_PARENT = 2, LOOKUP_DIRECTORY = 4, LOOKUP_EMPTY = 8 };
struct path_end { struct dentry *dir; char name[NAME_MAX + 1]; int len; bool slash; };       // for creating things
int path_lookup(struct dentry *start, const char *path, int flags, struct dentry **out);
int path_parent(struct dentry *start, const char *path, struct path_end *out);
int path_from_user(char **out, const char *user);         // kfree it afterwards
struct dentry *dentry_child(struct dentry *dir, const char *name, int len);        // ERR_PTR(-ENOENT)
void dentry_drop(struct dentry *d);                       // no longer findable
struct dentry *dentry_alone(struct inode *ino, const char *name);
static inline struct dentry *dget(struct dentry *d) { d->refs++; return d; }
void dput(struct dentry *d);
char *dentry_path(struct dentry *d, char *buf, size_t n); // result somewhere inside buf
struct dentry *start_dir(int dirfd, const char *path, int *err);                    // +1 reference
int vfs_mknod(struct dentry *start, const char *path, u32 mode, u32 rdev, struct dentry **out);

// ---- inodes -----------------------------------------------------------------------------
struct inode *inode_new(struct super *sb, u64 ino);       // refs 1, in the table
struct inode *inode_find(struct super *sb, u64 ino);      // +1 or NULL
static inline void inode_get(struct inode *i) { i->refs++; }
void inode_put(struct inode *i);
void inode_dirty(struct inode *i);
u64 inode_shrink(int n);
int inode_permission(struct inode *i, int want);          // 4 read, 2 write, 1 execute
struct time time_now(void);
int inode_sync(struct inode *i);

// ---- open files -------------------------------------------------------------------------
struct files { int refs, max; struct file **fd; u8 *cloexec; int next; };
struct file *file_new(struct dentry *d, struct inode *ino, u32 flags, const struct file_ops *ops);
int file_open(struct dentry *d, u32 flags, struct file **out);
static inline void file_get(struct file *f) { f->refs++; }
void file_put(struct file *f);
struct file *fd_get(int fd);                              // +1 reference, NULL if not open
int fd_install(struct file *f, bool cloexec);             // takes over the reference
int fd_close(int fd);
struct files *files_new(void);
struct files *files_fork(struct files *f);
void files_put(struct files *f);
void files_exec(struct files *f);                         // close-on-exec
ssize_t kernel_read(struct inode *ino, u64 off, void *buf, size_t n);
i64 do_openat(int dirfd, const char *upath, u32 flags, u32 mode, u32 resolve);

ssize_t generic_read(struct file *f, void *user, size_t n, u64 *pos);
ssize_t generic_write(struct file *f, const void *user, size_t n, u64 *pos);
i64 generic_seek(struct file *f, i64 off, int whence);
i64 generic_mmap(struct file *f, struct mm *mm, u64 addr, u64 len, u32 vmflags, u64 off, bool fixed);
int generic_fsync(struct file *f, bool data_only);
extern const struct file_ops dir_fops;

// ---- waiting for several files ----------------------------------------------------------
struct polltable { void (*add)(struct polltable *pt, struct waitq *q); };
static inline void poll_wait(struct polltable *pt, struct waitq *q) { if (pt) pt->add(pt, q); }
u32 file_poll(struct file *f, struct polltable *pt);

// ---- mounts and file systems ------------------------------------------------------------
void fs_register(struct fs_type *t);
int do_mount(const char *source, struct dentry *at, const char *type, u32 flags, const char *opts);
int do_umount(struct dentry *d, int flags);
void super_writeback(bool all);
extern struct list all_supers;
extern struct dentry *root_dentry;
void vfs_init(void);
int mounts_text(char *buf, size_t n);
void locks_release(struct file *f, struct proc *p);
int do_flock(struct file *f, int op);
i64 fcntl_lock(struct file *f, int cmd, u64 arg);

// ---- things without a disk --------------------------------------------------------------
struct inode *tmpfs_anon(u64 size);                       // a file nobody can see, for shared memory
struct file *anon_file(const char *name, const struct file_ops *ops, void *priv, u32 flags);
extern const struct file_ops pipe_fops;
int pipe_pair(int fds[2], u32 flags);
struct iovec { void *base; u64 len; };
i64 sock_rwv(struct file *f, struct iovec *v, int cnt, u32 flags, bool write);
int pipe_wait_room(struct file *f, size_t n);          // until n bytes fit in one piece
int fifo_open(struct inode *ino, struct file *f);
void pipe_free(struct inode *ino);
int dev_node(const char *name, u32 mode, u32 rdev, u32 uid, u32 gid);
void dev_driver(u32 rdev, const struct file_ops *ops);
void dev_unregister(const char *name);
void dev_register_char(u32 rdev, const char *name, u32 mode, const struct file_ops *ops);
void dev_register_block(struct blockdev *b);
void devfs_link(const char *name, const char *target);
void devfs_init(void);
void tmpfs_init(void);
void procfs_init(void);
void ext2_init(void);
struct blockdev *ext2_find_uuid(const u8 *uuid);
int unpack_initrd(const u8 *img, size_t n);
