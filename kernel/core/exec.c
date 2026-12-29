// Starting programs: ELF files (static, position independent, with a dynamic loader) and
// scripts that name their interpreter in the first line.
#include "fs.h"
#include "mm.h"
#include "sched.h"

struct elf64 {
	u8 ident[16];
	u16 type, machine;
	u32 version;
	u64 entry, phoff, shoff;
	u32 flags;
	u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct phdr {
	u32 type, flags;
	u64 offset, vaddr, paddr, filesz, memsz, align;
};
enum { PT_LOAD = 1, PT_INTERP = 3, PT_PHDR = 6, PT_GNU_STACK = 0x6474e551 };

struct image { u64 base, entry, phdr, top; u16 phnum; bool exec_stack; };

static int open_program(const char *path, struct file **out)
{
	struct dentry *d;
	int e = path_lookup(cur_proc()->fs->cwd, path, 0, &d);
	if (e)
		return e;
	if (!S_ISREG(d->inode->mode))
		e = -EACCES;
	else if (d->inode->sb && d->inode->sb->flags & MS_NOEXEC)
		e = -EACCES;
	else
		e = inode_permission(d->inode, 1);
	if (!e && !(d->inode->mode & 0111))
		e = -EACCES;
	if (!e && d->inode->writers)
		e = -ETXTBSY;
	if (!e)
		e = file_open(d, 0, out);
	dput(d);
	return e;
}

static int read_headers(struct file *f, struct elf64 *eh, struct phdr **ph)
{
	if (kernel_read(f->inode, 0, eh, sizeof *eh) != sizeof *eh || memcmp(eh->ident, "\177ELF\2\1\1", 7) ||
	    eh->machine != 62 || (eh->type != 2 && eh->type != 3) || eh->phentsize != sizeof(struct phdr) || !eh->phnum || eh->phnum > 128)
		return -ENOEXEC;
	size_t n = eh->phnum * sizeof(struct phdr);
	*ph = kmalloc(n);
	if (!*ph)
		return -ENOMEM;
	if (kernel_read(f->inode, eh->phoff, *ph, n) != (ssize_t)n) {
		kfree(*ph);
		return -ENOEXEC;
	}
	return 0;
}

static int load_elf(struct mm *mm, struct file *f, struct elf64 *eh, struct phdr *ph, u64 bias, struct image *img)
{
	u64 lo = ~0ull, hi = 0;
	*img = (struct image){ .phnum = eh->phnum, .exec_stack = true };
	for (int i = 0; i < eh->phnum; i++) {
		if (ph[i].type == PT_GNU_STACK)
			img->exec_stack = ph[i].flags & 1;
		if (ph[i].type != PT_LOAD || !ph[i].memsz)
			continue;
		if (ph[i].vaddr + ph[i].memsz < ph[i].vaddr || ph[i].vaddr + ph[i].memsz > USER_TOP || ph[i].filesz > ph[i].memsz ||
		    ((ph[i].vaddr - ph[i].offset) & (PAGE_SIZE - 1)))
			return -ENOEXEC;
		lo = MIN(lo, ALIGN_DOWN(ph[i].vaddr, PAGE_SIZE));
		hi = MAX(hi, ALIGN_UP(ph[i].vaddr + ph[i].memsz, PAGE_SIZE));
	}
	if (lo >= hi)
		return -ENOEXEC;
	if (eh->type == 3) {                              // may go anywhere
		if (!bias) {                              // the dynamic loader: wherever there is room
			i64 a = vm_map(mm, 0, hi - lo, 0, NULL, NULL, 0, false);
			if (a < 0)
				return a;
			vm_unmap(mm, a, hi - lo);
			bias = a;
		}
		bias -= lo;
	} else {
		bias = 0;
	}
	for (int i = 0; i < eh->phnum; i++) {
		struct phdr *p = &ph[i];
		if (p->type != PT_LOAD || !p->memsz)
			continue;
		u32 fl = (p->flags & 4 ? VM_READ : 0) | (p->flags & 2 ? VM_WRITE : 0) | (p->flags & 1 ? VM_EXEC : 0);
		u64 at = bias + p->vaddr, start = ALIGN_DOWN(at, PAGE_SIZE), file_end = at + p->filesz, end = ALIGN_UP(at + p->memsz, PAGE_SIZE);
		if (start < PAGE_SIZE || end > USER_TOP)
			return -ENOEXEC;
		if (p->filesz) {
			i64 a = vm_map(mm, start, file_end - start, fl, f, &f->inode->map, p->offset - (at - start), true);
			if (a < 0)
				return a;
			u64 zero = ALIGN_UP(file_end, PAGE_SIZE) - file_end;
			if (p->memsz > p->filesz && zero && fl & VM_WRITE) {
				static const u8 zeros[PAGE_SIZE];
				int e = mm_write(mm, file_end, zeros, zero);
				if (e)
					return e;
			}
		}
		u64 anon = p->filesz ? ALIGN_UP(file_end, PAGE_SIZE) : start;
		if (end > anon) {
			i64 a = vm_map(mm, anon, end - anon, fl, NULL, NULL, 0, true);
			if (a < 0)
				return a;
		}
		if (eh->phoff >= p->offset && eh->phoff < p->offset + p->filesz)
			img->phdr = at + eh->phoff - p->offset;
	}
	img->base = bias;
	img->entry = bias + eh->entry;
	img->top = bias + hi;
	return 0;
}

// ---- arguments --------------------------------------------------------------------------

struct args { char **v; int n; size_t bytes; };

static u64 push_strings(struct mm *mm, u64 sp, char **v, int n, u64 *addrs)
{
	for (int i = n - 1; i >= 0; i--) {
		size_t l = strlen(v[i]) + 1;
		sp -= l;
		if (mm_write(mm, sp, v[i], l))
			return 0;
		addrs[i] = sp;
	}
	return sp;
}

static int count(char **v)
{
	int n = 0;
	while (v && v[n])
		n++;
	return n;
}

static int build_stack(struct mm *mm, const char *path, char **argv, char **envp, struct image *prog, u64 interp_base, u64 *rsp)
{
	struct proc *p = cur_proc();
	int argc = count(argv), envc = count(envp), e = -ENOMEM;
	u64 *a = kmalloc((argc + envc + 64) * 8), *addr = kmalloc((argc + envc + 1) * 8);
	if (!a || !addr)
		goto out;
	u64 sp = mm->stack_top - 16;
	u8 rnd[16];
	char *one[1] = { (char *)path };
	u64 fname, plat;
	random_bytes(rnd, sizeof rnd);
	e = -EFAULT;
	if (!(sp = push_strings(mm, sp, one, 1, &fname)))
		goto out;
	mm->env_end = sp;
	if (!(sp = push_strings(mm, sp, envp, envc, addr + argc)))
		goto out;
	mm->env_start = mm->arg_end = sp;
	if (!(sp = push_strings(mm, sp, argv, argc, addr)))
		goto out;
	mm->arg_start = sp;
	one[0] = "x86_64";
	if (!(sp = push_strings(mm, sp, one, 1, &plat)))
		goto out;
	sp = ALIGN_DOWN(sp - 16, 16);
	u64 at_random = sp;
	if (mm_write(mm, sp, rnd, 16))
		goto out;

	int n = 0;
	a[n++] = argc;
	for (int i = 0; i < argc; i++)
		a[n++] = addr[i];
	a[n++] = 0;
	for (int i = 0; i < envc; i++)
		a[n++] = addr[argc + i];
	a[n++] = 0;
	bool secure = p->cred.uid != p->cred.euid || p->cred.gid != p->cred.egid;
	u64 aux[][2] = {
		{ 3, prog->phdr }, { 4, sizeof(struct phdr) }, { 5, prog->phnum }, { 6, PAGE_SIZE }, { 7, interp_base }, { 8, 0 },
		{ 9, prog->entry }, { 11, p->cred.uid }, { 12, p->cred.euid }, { 13, p->cred.gid }, { 14, p->cred.egid },
		{ 15, plat }, { 16, cpu_features.hwcap }, { 17, 100 }, { 23, secure }, { 25, at_random }, { 26, 0 }, { 31, fname },
		{ 51, cpu_features.xsave_size + 1024 }, { 0, 0 },
	};
	memcpy(a + n, aux, sizeof aux);
	n += ARRAY_LEN(aux) * 2;
	sp = ALIGN_DOWN(sp - n * 8, 16);
	e = mm_write(mm, sp, a, n * 8);
	*rsp = sp;
out:
	kfree(a);
	kfree(addr);
	return e;
}

static void set_name(struct proc *p, struct thread *t, const char *path)
{
	const char *b = strrchr(path, '/');
	strlcpy(t->name, b ? b + 1 : path, sizeof t->name);
	memcpy(p->comm, t->name, sizeof p->comm);
}

static int do_exec_depth(const char *path, const char *name, char **argv, char **envp, int depth)
{
	struct proc *p = cur_proc();
	struct thread *t = current_thread();
	struct file *f, *lf = NULL;
	struct elf64 eh, leh;
	struct phdr *ph = NULL, *lph = NULL;
	struct mm *mm = NULL;
	struct image prog, loader = { 0 };
	char interp[256] = "";
	u64 rsp;

	int e = open_program(path, &f);
	if (e)
		return e;
	char head[256] = { 0 };
	ssize_t got = kernel_read(f->inode, 0, head, sizeof head - 1);
	if (got >= 2 && head[0] == '#' && head[1] == '!') {
		file_put(f);
		if (depth > 4)
			return -ELOOP;
		char *nl = strchr(head, '\n');
		if (nl)
			*nl = 0;
		char *s = head + 2;
		while (*s == ' ' || *s == '\t')
			s++;
		char *arg = s;
		while (*arg && *arg != ' ' && *arg != '\t')
			arg++;
		if (*arg)
			*arg++ = 0;
		while (*arg == ' ' || *arg == '\t')
			arg++;
		for (char *x = arg + strlen(arg); x > arg && (x[-1] == ' ' || x[-1] == '\t'); )
			*--x = 0;
		if (!*s)
			return -ENOEXEC;
		int n = count(argv), k = 0;
		char **nv = kmalloc((n + 4) * sizeof *nv);
		if (!nv)
			return -ENOMEM;
		nv[k++] = s;
		if (*arg)
			nv[k++] = arg;
		nv[k++] = (char *)path;
		for (int i = 1; i < n; i++)
			nv[k++] = argv[i];
		nv[k] = NULL;
		e = do_exec_depth(s, name, nv, envp, depth + 1);
		kfree(nv);
		return e;
	}

	e = read_headers(f, &eh, &ph);
	if (e)
		goto out;
	for (int i = 0; i < eh.phnum; i++) {
		if (ph[i].type != PT_INTERP)
			continue;
		e = -ENOEXEC;
		if (ph[i].filesz >= sizeof interp || kernel_read(f->inode, ph[i].offset, interp, ph[i].filesz) != (ssize_t)ph[i].filesz)
			goto out;
		e = open_program(interp, &lf);
		if (!e)
			e = read_headers(lf, &leh, &lph);
		if (e)
			goto out;
	}

	e = -ENOMEM;
	mm = mm_new();
	if (!mm)
		goto out;
	mm->stack_top = USER_TOP - (random_u64() % 0x3fffff) * PAGE_SIZE;
	mm->mmap_top = mm->stack_top - MAX(MIN(p->limits[RLIMIT_STACK].cur, 1 * GB), 128 * MB) - (random_u64() & 0xfffff) * PAGE_SIZE;
	u64 bias = eh.type == 3 ? 0x555555554000ull + (random_u64() & 0xfffffff) * PAGE_SIZE : 0;
	if (eh.type == 3 && !lf)                          // a loader started by hand: leave the usual place free
		bias = 0;
	e = load_elf(mm, f, &eh, ph, bias, &prog);
	if (!e && lf)
		e = load_elf(mm, lf, &leh, lph, 0, &loader);
	if (e)
		goto out;
	mm->brk_start = mm->brk = ALIGN_UP(prog.top, PAGE_SIZE) + (random_u64() & 0x1fff) * PAGE_SIZE;
	if (eh.type == 3 && !lf)
		mm->brk_start = mm->brk = 0x555555554000ull + (random_u64() & 0xffffff) * PAGE_SIZE;
	i64 a = vm_map(mm, mm->stack_top - 128 * KB, 128 * KB, VM_READ | VM_WRITE | VM_GROWSDOWN | VM_STACK | (prog.exec_stack ? VM_EXEC : 0), NULL, NULL, 0, true);
	if (a < 0) {
		e = a;
		goto out;
	}
	// set-user-id: rights change with the program, unless they were given up for good
	struct cred cred = p->cred;
	u32 mode = f->inode->mode;
	if (!p->no_new_privs && !(f->inode->sb && f->inode->sb->flags & MS_NOSUID)) {
		if (mode & S_ISUID)
			p->cred.euid = f->inode->uid;
		if ((mode & (S_ISGID | 010)) == (S_ISGID | 010))
			p->cred.egid = f->inode->gid;
	}
	e = build_stack(mm, path, argv, envp, &prog, loader.base, &rsp);
	if (e) {
		p->cred = cred;
		goto out;
	}

	// from here on there is no way back to the old program
	if (p->nthreads > 1) {
		kill_other_threads(p);
		wait_event(&p->child_wait, p->nthreads == 1);
	}
	if (t->tid != p->pid) {
		list_del(&t->in_hash);
		extern void thread_become(struct thread *t, int tid);
		thread_become(t, p->pid);
	}
	p->leader = t;
	struct mm *old = p->mm;
	p->mm = mm;
	mm = NULL;
	this_cpu()->mm = p->mm;
	write_cr3(p->mm->cr3);
	if (old) {
		futex_exit(t);
		mm_put(old);
	}
	if (t->vfork_done) {
		t->vfork_done->done = true;
		wake_all(&t->vfork_done->wait);
		t->vfork_done = NULL;
	}
	if (p->files->refs > 1) {
		struct files *n = files_fork(p->files);
		if (n) {
			files_put(p->files);
			p->files = n;
		}
	}
	files_exec(p->files);
	if (p->sighand->refs > 1) {
		struct sighand *n = kmalloc(sizeof *n);
		if (n) {
			*n = *p->sighand;
			n->refs = 1;
			p->sighand->refs--;
			p->sighand = n;
		}
	}
	for (int i = 0; i < NSIG; i++)
		if (p->sighand->act[i].handler > 1)
			p->sighand->act[i] = (struct sigaction){ 0 };
	p->cred.suid = p->cred.fsuid = p->cred.euid;
	p->cred.sgid = p->cred.fsgid = p->cred.egid;
	p->dumpable = cred.euid == p->cred.euid && cred.egid == p->cred.egid;
	if (p->exe)
		dput(p->exe);
	p->exe = dget(f->dentry);
	p->did_exec = true;
	set_name(p, t, name);
	t->clear_tid = NULL;
	t->robust_list = 0;
	t->alt_sp = t->alt_size = 0;
	t->alt_flags = 2;
	t->fsbase = t->gsbase = 0;
	load_user_segments(0, 0);
	fpu_init_state(t->fpu);
	fpu_restore(t->fpu);
	struct regs *r = t->regs;
	memset(r, 0, sizeof *r);
	r->rip = lf ? loader.entry : prog.entry;
	r->rsp = rsp;
	r->cs = SEL_UCODE;
	r->ss = SEL_UDATA;
	r->rflags = FLAG_IF | 2;
	e = 0;
out:
	if (mm)
		mm_put(mm);
	kfree(ph);
	kfree(lph);
	if (lf)
		file_put(lf);
	file_put(f);
	return e;
}

int do_exec(const char *path, char **argv, char **envp)
{
	return do_exec_depth(path, path, argv, envp, 0);
}

// ---- system call ------------------------------------------------------------------------

static void free_strings(char **v)
{
	for (int i = 0; v && v[i]; i++)
		kfree(v[i]);
	kfree(v);
}

static int copy_strings(u64 *user, char ***out, size_t *total)
{
	int n = 0;
	u64 p;
	if (user)
		for (;; n++) {
			if (get_user(p, user + n))
				return -EFAULT;
			if (!p)
				break;
			if (n > 100000)
				return -E2BIG;
		}
	char **v = kzalloc((n + 1) * sizeof *v), *tmp = kmalloc(128 * KB);
	int e = v && tmp ? 0 : -ENOMEM;
	for (int i = 0; !e && i < n; i++) {
		if (get_user(p, user + i)) {
			e = -EFAULT;
			break;
		}
		ssize_t l = strncpy_from_user(tmp, (char *)p, 128 * KB);
		if (l < 0) {
			e = l == -ENAMETOOLONG ? -E2BIG : l;
			break;
		}
		*total += l + 9;
		if (*total > 2 * MB) {
			e = -E2BIG;
			break;
		}
		v[i] = kmalloc(l + 1);
		if (!v[i]) {
			e = -ENOMEM;
			break;
		}
		memcpy(v[i], tmp, l + 1);
	}
	kfree(tmp);
	if (e) {
		free_strings(v);
		return e;
	}
	*out = v;
	return 0;
}

i64 sys_execveat(int dirfd, const char *upath, u64 *uargv, u64 *uenvp, int flags)
{
	char *path, **argv = NULL, **envp = NULL, *full = NULL;
	size_t total = 0;
	int e = path_from_user(&path, upath);
	if (e == -ENOENT && flags & 0x1000)
		e = (path = kstrdup("")) ? 0 : -ENOMEM;
	if (e)
		return e;
	const char *use = path;
	if (path[0] != '/' && (dirfd != -100 || !*path)) {
		struct file *f = fd_get(dirfd);
		if (!f || !f->dentry) {
			e = -EBADF;
			if (f)
				file_put(f);
			goto out;
		}
		full = kmalloc(PATH_MAX * 2);
		if (full) {
			char *s = dentry_path(f->dentry, full, PATH_MAX);
			memmove(full, s, strlen(s) + 1);
			size_t n = strlen(full);
			if (*path)
				snprintf(full + n, PATH_MAX, "/%s", path);
			use = full;
		}
		file_put(f);
	}
	e = copy_strings(uargv, &argv, &total);
	if (!e)
		e = copy_strings(uenvp, &envp, &total);
	if (!e && !argv[0]) {                             // programs rely on having a name
		kfree(argv);
		argv = kzalloc(2 * sizeof *argv);
		if (argv)
			argv[0] = kstrdup("");
	}
	if (!e)
		e = do_exec(use, argv, envp);
out:
	free_strings(argv);
	free_strings(envp);
	kfree(path);
	kfree(full);
	return e;
}
