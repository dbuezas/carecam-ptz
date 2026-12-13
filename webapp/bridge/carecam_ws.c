/* carecam_ws: WebSocket <-> TCP bridge and page server for my CareCam (Fullhan FH8626V100).
 *
 * Adapted from wsdvrip.c (my WebSocket<->DVRIP bridge for Xiongmai/Sofia cameras). Browsers cannot open raw TCP,
 * so this accepts WebSocket connections and forwards the binary frames 1:1 to a port on the camera itself and back.
 * The target comes from the WebSocket request path, from a fixed table; a client can never pick another one:
 *   /zj   -> 127.0.0.1:16668  the ZJ command channel (the `apollo` process)
 *   /rtsp -> 127.0.0.1:8554   the camera's own RTSP server (the page speaks RTSP over TCP interleaved)
 *   /onvif -> 127.0.0.1:6688  the camera's ONVIF server (the page speaks HTTP/SOAP; the only place the sub and
 *                             low streams' real frame rate etc. can be read)
 * A plain GET (no Upgrade) gets the page file, if one was given.
 *   GET /ports           every port open to the network (not loopback), from the kernel's socket tables, with the
 *                        program that holds it: "tcp 554 apollo" lines, TCP first, then by port
 *   GET /addons          the installed add-ons (../../addons), one name per line: the files in /app/userdata/boot.d
 *   GET/PUT /addon/NAME  the config of add-on NAME (wifi-repeater, lights-only-when-watched, local-only; light-pins,
 *                        the light pins panel of lightsd), key=value lines; PUT merges the keys it sends
 *
 *   carecam_ws [port [page.htm]]        default port 80
 *
 * FULLY FREESTANDING: no libc, no CRT startup (-nostartfiles), own `_start` (see start.s) that jumps straight to
 * cmain(). This camera's CPU is a real ARMv6 (ARM1176-class: VFP, but no NEON and no ARMv7-only DMB instruction),
 * while its vendor kernel's auxv has no AT_PLATFORM. musl's runtime atomics dispatch assumes ARMv7 whenever
 * HWCAP_TLS is set and only downgrades by reading "v6l" off AT_PLATFORM, so the very first libc-internal lock
 * (taken inside __libc_start_main, before main) executes a `dmb` and dies with SIGILL: even a static
 * `printf("hi\n")` built with Homebrew's arm-linux-musleabihf-gcc crashes like that. So this file talks to the
 * kernel directly: every syscall is an ARM EABI `svc #0`, and the few string/memory helpers are local.
 * Second trap: that toolchain defaults to -mfpu=neon-vfpv4, so even freestanding code may get NEON instructions
 * (a struct-array compound literal at -Os became NEON stores and died with SIGILL). build.sh passes
 * -march=armv6 -mfpu=vfp; wsframe() also fills its iovecs field by field.
 *
 * One process, no threads, poll(). Up to MAXC connections (a page uses two: /zj and /rtsp; /onvif ones are short). Minimal RFC 6455:
 * handshake, binary/text/continuation frames, masking, ping/pong, close.
 */
#include <stddef.h> /* size_t, NULL - a compiler-provided freestanding header, no libc needed */

typedef long word;
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

/* ---- raw syscalls (ARM EABI: r7 = number, r0..r5 = args, svc #0, result in r0) */
static word sys6(word nr, word a, word b, word c, word d, word e, word f)
{
	register word r7 __asm__("r7") = nr;
	register word r0 __asm__("r0") = a;
	register word r1 __asm__("r1") = b;
	register word r2 __asm__("r2") = c;
	register word r3 __asm__("r3") = d;
	register word r4 __asm__("r4") = e;
	register word r5 __asm__("r5") = f;
	__asm__ volatile("svc #0"
	                 : "+r"(r0)
	                 : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7)
	                 : "memory");
	return r0;
}
#define S0(nr) sys6(nr, 0, 0, 0, 0, 0, 0)
#define S1(nr, a) sys6(nr, (word)(a), 0, 0, 0, 0, 0)
#define S2(nr, a, b) sys6(nr, (word)(a), (word)(b), 0, 0, 0, 0)
#define S3(nr, a, b, c) sys6(nr, (word)(a), (word)(b), (word)(c), 0, 0, 0)
#define S4(nr, a, b, c, d) sys6(nr, (word)(a), (word)(b), (word)(c), (word)(d), 0, 0)
#define S5(nr, a, b, c, d, e) sys6(nr, (word)(a), (word)(b), (word)(c), (word)(d), (word)(e), 0)

#define SYS_exit 1
#define SYS_getdents64 217
#define SYS_read 3
#define SYS_write 4
#define SYS_open 5
#define SYS_close 6
#define SYS_poll 168
#define SYS_exit_group 248
#define SYS_socket 281
#define SYS_bind 282
#define SYS_connect 283
#define SYS_listen 284
#define SYS_accept 285
#define SYS_send 289
#define SYS_recv 291
#define SYS_setsockopt 294
#define SYS_sendmsg 296
#define SYS_rename 38
#define SYS_fsync 118
#define SYS_readlink 85

static int xopen(const char *p, int flags) { return (int)S2(SYS_open, p, flags); }
static word xwrite(int fd, const void *b, size_t n) { return S3(SYS_write, fd, b, n); }
static word xread(int fd, void *b, size_t n) { return S3(SYS_read, fd, b, n); }
static int xclose(int fd) { return (int)S1(SYS_close, fd); }
static int xsocket(int d, int t, int p) { return (int)S3(SYS_socket, d, t, p); }
static int xbind(int fd, const void *a, unsigned l) { return (int)S3(SYS_bind, fd, a, l); }
static int xlisten(int fd, int backlog) { return (int)S2(SYS_listen, fd, backlog); }
static int xaccept(int fd, void *a, void *l) { return (int)S3(SYS_accept, fd, a, l); }
static int xconnect(int fd, const void *a, unsigned l) { return (int)S3(SYS_connect, fd, a, l); }
static word xsend(int fd, const void *b, size_t n, int fl) { return S4(SYS_send, fd, b, n, fl); }
static word xrecv(int fd, void *b, size_t n, int fl) { return S4(SYS_recv, fd, b, n, fl); }
static int xsetsockopt(int fd, int lvl, int opt, const void *v, unsigned l)
{
	return (int)S5(SYS_setsockopt, fd, lvl, opt, v, l);
}
static word xsendmsg(int fd, const void *m, int fl) { return S3(SYS_sendmsg, fd, m, fl); }
static int xpoll(void *fds, unsigned long n, int timeout_ms) { return (int)S3(SYS_poll, fds, n, timeout_ms); }

/* ---- sockets / poll ABI structs (standard Linux layout; redefined so this file
 * needs no system headers beyond the freestanding <stddef.h>) */
struct sockaddr_in { u16 sin_family, sin_port; u32 sin_addr; u8 sin_zero[8]; };
struct iovec { void *iov_base; size_t iov_len; };
struct msghdr {
	void *msg_name; u32 msg_namelen;
	struct iovec *msg_iov; size_t msg_iovlen;
	void *msg_control; size_t msg_controllen;
	int msg_flags;
};
struct pollfd { int fd; short events, revents; };
struct timeval32 { long tv_sec, tv_usec; };

#define AF_INET 2
#define SOCK_STREAM 1
#define SOL_SOCKET 1
#define SO_REUSEADDR 2
#define SO_SNDTIMEO 21
#define IPPROTO_TCP 6
#define TCP_NODELAY 1
#define MSG_NOSIGNAL 0x4000
#define POLLIN 0x0001
#define O_RDONLY 0
#define O_WRONLY 1
#define O_CREAT 0100
#define O_TRUNC 01000
#define INADDR_LOOPBACK 0x7f000001u
#define INADDR_ANY 0u

static u16 htons16(u16 x) { return (u16)((x << 8) | (x >> 8)); }
static u32 htonl32(u32 x) { return (x << 24) | ((x & 0xff00) << 8) | ((x >> 8) & 0xff00) | (x >> 24); }

/* ---- a handful of pure string/memory helpers (no syscalls, no locks, no state) */
static void *xmemcpy(void *d, const void *s, size_t n)
{
	u8 *dd = d; const u8 *ss = s;
	while (n--) *dd++ = *ss++;
	return d;
}
static void *xmemmove(void *d, const void *s, size_t n)
{
	u8 *dd = d; const u8 *ss = s;
	if (dd < ss) { while (n--) *dd++ = *ss++; }
	else { dd += n; ss += n; while (n--) *--dd = *--ss; }
	return d;
}
static char *xstpcpy(char *d, const char *s)
{
	while ((*d = *s)) { d++; s++; }
	return d;
}
static size_t xstrcspn(const char *s, const char *rej)
{
	size_t n = 0;
	for (; s[n]; n++)
		for (const char *r = rej; *r; r++)
			if (s[n] == *r) return n;
	return n;
}
static char *xstrstr(const char *hay, const char *needle)
{
	if (!*needle) return (char *)hay;
	for (; *hay; hay++) {
		const char *h = hay, *n = needle;
		while (*h && *n && *h == *n) { h++; n++; }
		if (!*n) return (char *)hay;
	}
	return NULL;
}
static int xstrncmp(const char *a, const char *b, size_t n)
{
	while (n--) {
		if (*a != *b) return (unsigned char)*a - (unsigned char)*b;
		if (!*a) return 0;
		a++; b++;
	}
	return 0;
}
static int xatoi(const char *s)
{
	int n = 0, neg = 0;
	if (*s == '-') { neg = 1; s++; }
	while (*s >= '0' && *s <= '9') { n = n * 10 + (*s - '0'); s++; }
	return neg ? -n : n;
}

#define MAXC 8
#define BUF 16384

struct conn {
	int c, u;  /* client socket, upstream (ZJ) socket; -1 = free */
	int ws;    /* 0 = reading the HTTP request, 1 = WebSocket */
	int n;     /* bytes in in[] */
	unsigned char in[BUF];
};
static struct conn C[MAXC];
static const char *page;


/* ---- SHA-1 and base64, just enough for Sec-WebSocket-Accept */
#define ROL(x, n) ((x) << (n) | (x) >> (32 - (n)))
static void sha1(const unsigned char *m, size_t len, unsigned char out[20])
{
	u32 h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0}, w[80];
	unsigned char blk[64];
	size_t total = (len + 9 + 63) / 64 * 64;
	for (size_t off = 0; off < total; off += 64) {
		for (int i = 0; i < 64; i++) {
			size_t k = off + i;
			blk[i] = k < len ? m[k] : k == len ? 0x80 : 0;
			if (k >= total - 8) blk[i] = (unsigned long long)len * 8 >> (8 * (total - 1 - k));
		}
		for (int i = 0; i < 16; i++) w[i] = blk[4 * i] << 24 | blk[4 * i + 1] << 16 | blk[4 * i + 2] << 8 | blk[4 * i + 3];
		for (int i = 16; i < 80; i++) w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
		u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
		for (int i = 0; i < 80; i++) {
			u32 f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
			u32 k = i < 20 ? 0x5A827999 : i < 40 ? 0x6ED9EBA1 : i < 60 ? 0x8F1BBCDC : 0xCA62C1D6;
			u32 t = ROL(a, 5) + f + e + k + w[i];
			e = d; d = c; c = ROL(b, 30); b = a; a = t;
		}
		h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
	}
	for (int i = 0; i < 20; i++) out[i] = h[i / 4] >> (24 - 8 * (i % 4));
}
static void b64(const unsigned char *s, int n, char *o)
{
	static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	for (int i = 0; i < n; i += 3) {
		u32 v = s[i] << 16 | (i + 1 < n ? s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);
		*o++ = T[v >> 18]; *o++ = T[v >> 12 & 63];
		*o++ = i + 1 < n ? T[v >> 6 & 63] : '=';
		*o++ = i + 2 < n ? T[v & 63] : '=';
	}
	*o = 0;
}

static int sendall(int fd, const void *p, size_t n)
{
	while (n) {
		word k = xsend(fd, p, n, MSG_NOSIGNAL);
		if (k <= 0) return -1;
		p = (const char *)p + k; n -= k;
	}
	return 0;
}

static void drop(struct conn *k)
{
	if (k->c >= 0) xclose(k->c);
	if (k->u >= 0) xclose(k->u);
	k->c = k->u = -1; k->n = k->ws = 0;
}

/* one WebSocket frame from us: never masked */
static int wsframe(int fd, int op, const unsigned char *p, size_t n)
{
	unsigned char h[4] = {0x80 | op, 0, 0, 0};
	int hl = 2;
	if (n < 126) h[1] = n;
	else { h[1] = 126; h[2] = n >> 8; h[3] = n; hl = 4; } /* n <= BUF < 65536 */
	/* Field by field, NOT a brace initializer: built with the toolchain's default -mfpu=neon-vfpv4, the compound
	 * literal ({{h,hl},{(void*)p,n}}) became NEON stores here and raised SIGILL on the first >=126-byte frame
	 * (found live by bisecting). build.sh now passes -mfpu=vfp too; this form stays as the known-good one. */
	struct iovec v[2];
	v[0].iov_base = h; v[0].iov_len = hl;
	v[1].iov_base = (void *)p; v[1].iov_len = n;
	struct msghdr m;
	m.msg_name = NULL; m.msg_namelen = 0;
	m.msg_iov = v; m.msg_iovlen = 2;
	m.msg_control = NULL; m.msg_controllen = 0; m.msg_flags = 0;
	size_t left = hl + n;
	while (left) { /* rarely partial: finish with sendall */
		word k = xsendmsg(fd, &m, MSG_NOSIGNAL);
		if (k <= 0) return -1;
		left -= k;
		if (!left) break;
		if ((size_t)k < (size_t)hl) return -1;
		return sendall(fd, p + (k - hl), n - (k - hl));
	}
	return 0;
}

/* GET /addons: the names of /app/userdata/boot.d/<name>.sh (each add-on's boot step), one per line */
static char *addons_list(char *e, char *end)
{
	int d = xopen("/app/userdata/boot.d", O_RDONLY | 0x4000 /* O_DIRECTORY (ARM) */);
	if (d < 0) return e;
	static unsigned char b[1024];
	word n;
	while ((n = S3(SYS_getdents64, d, b, sizeof b)) > 0)
		for (word o = 0; o < n; ) {
			unsigned short rl = b[o + 16] | b[o + 17] << 8; /* struct linux_dirent64: ino 8, off 8, reclen 2, type 1, name */
			const char *nm = (const char *)b + o + 19;
			size_t l = 0;
			while (nm[l]) l++;
			if (l > 3 && !xstrncmp(nm + l - 3, ".sh", 3) && e + l < end) { xmemcpy(e, nm, l - 3); e += l - 3; *e++ = '\n'; }
			o += rl;
		}
	xclose(d);
	return e;
}

/* GET /ports: the listening TCP sockets and the unconnected UDP ones in /proc/net/{tcp,tcp6,udp,udp6}, without
 * loopback ones; each socket's inode is found among the links /proc/PID/fd/N -> "socket:[INODE]", and its program
 * is /proc/PID/cmdline's first word. "?" when no process shows it (a kernel socket). */
#define MAXP 64
struct port { unsigned long inode; unsigned port; int udp; char name[16]; };
static unsigned long hexnum(const char *s, const char **end)
{
	unsigned long v = 0;
	for (;; s++) {
		int d = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'A' && *s <= 'F' ? *s - 'A' + 10 : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 : -1;
		if (d < 0) break;
		v = v * 16 + d;
	}
	if (end) *end = s;
	return v;
}
static unsigned long decnum(const char *s)
{
	unsigned long v = 0;
	while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
	return v;
}
static int ports_in(const char *path, int udp, struct port *p, int n)
{
	static char buf[32768]; /* about 200 sockets: a longer table is cut */
	int f = xopen(path, O_RDONLY), len = 0;
	word r;
	if (f < 0) return n;
	while (len < (int)sizeof buf - 1 && (r = xread(f, buf + len, sizeof buf - 1 - len)) > 0) len += r;
	xclose(f);
	buf[len] = 0;
	char *l = buf + xstrcspn(buf, "\n");
	for (; *l && *++l && n < MAXP; l += xstrcspn(l, "\n")) {
		const char *a = l + xstrcspn(l, ":\n"), *e; /* "  sl: LOCAL:PORT REMOTE:PORT ST ..." */
		if (*a != ':') break;
		a++;
		while (*a == ' ') a++;
		const char *addr = a;
		hexnum(a, &e);
		int alen = e - addr;
		unsigned port = hexnum(e + 1, &e), rport, st;
		hexnum(e + 1, &e); /* remote address */
		rport = hexnum(e + 1, &e);
		st = hexnum(e + 1, &e);
		if (udp ? st != 7 || rport : st != 0x0a) continue;
		/* loopback: 127.x.x.x (the first byte is the last pair in the kernel's order) or ::1 */
		if ((alen == 8 && addr[6] == '7' && addr[7] == 'F') || (alen == 32 && !xstrncmp(addr, "0000000000000000000000000100000", 31))) continue;
		for (int i = 0; i < 5 && *e; i++) { /* tx:rx tr:when retr uid timeout, then the inode */
			while (*e == ' ') e++;
			while (*e && *e != ' ') e++;
		}
		while (*e == ' ') e++;
		unsigned long inode = decnum(e);
		int dup = 0;
		for (int i = 0; i < n; i++) dup |= p[i].port == port && p[i].udp == udp;
		if (dup) continue; /* the same port on IPv4 and IPv6 */
		p[n].inode = inode; p[n].port = port; p[n].udp = udp; p[n].name[0] = '?'; p[n].name[1] = 0;
		n++;
	}
	return n;
}
/* each entry name of a directory, through getdents64; fn(name, arg) */
static void each_entry(const char *dir, void (*fn)(const char *, void *), void *arg)
{
	int d = xopen(dir, O_RDONLY | 0x4000 /* O_DIRECTORY (ARM) */);
	if (d < 0) return;
	unsigned char b[1024];
	word n;
	while ((n = S3(SYS_getdents64, d, b, sizeof b)) > 0)
		for (word o = 0; o < n; o += (b[o + 16] | b[o + 17] << 8)) /* ino 8, off 8, reclen 2, type 1, name */
			if (b[o + 19] != '.') fn((const char *)b + o + 19, arg);
	xclose(d);
}
struct pscan { struct port *p; int n; const char *pid; char dir[40]; };
static void scan_fd(const char *fd, void *arg)
{
	struct pscan *s = arg;
	char path[64], link[64];
	xstpcpy(xstpcpy(xstpcpy(path, s->dir), "/"), fd);
	word m = S3(SYS_readlink, path, link, sizeof link - 1);
	if (m < 9 || xstrncmp(link, "socket:[", 8)) return;
	link[m] = 0;
	unsigned long inode = decnum(link + 8);
	for (int i = 0; i < s->n; i++) {
		struct port *q = &s->p[i];
		if (q->inode != inode || q->name[0] != '?') continue;
		/* the program file's name (argv[0] without its folder), as netstat shows it: /proc/PID/comm is the thread's
		 * name, and apollo names its thread "main" */
		char cl[128];
		xstpcpy(xstpcpy(xstpcpy(path, "/proc/"), s->pid), "/cmdline");
		int f = xopen(path, O_RDONLY);
		word c = f >= 0 ? xread(f, cl, sizeof cl - 1) : -1;
		if (f >= 0) xclose(f);
		cl[c > 0 ? c : 0] = 0;
		const char *b = cl;
		for (const char *x = cl; *x; x++) if (*x == '/') b = x + 1;
		size_t l = 0;
		while (b[l] && b[l] != ' ' && l < sizeof q->name - 1) { q->name[l] = b[l]; l++; }
		q->name[l] = 0;
		if (!l) { q->name[0] = '?'; q->name[1] = 0; }
	}
}
static void scan_pid(const char *pid, void *arg)
{
	struct pscan *s = arg;
	if (*pid < '1' || *pid > '9') return;
	size_t l = 0;
	while (pid[l]) l++;
	if (l > 20) return;
	s->pid = pid;
	xstpcpy(xstpcpy(xstpcpy(s->dir, "/proc/"), pid), "/fd");
	each_entry(s->dir, scan_fd, s);
}
static char *utoa10(unsigned v, char *o) /* no division: libgcc's would need raise() */
{
	static const unsigned pw[] = {10000, 1000, 100, 10, 1}; /* a port is < 65536 */
	int started = 0;
	for (int i = 0; i < 5; i++) {
		char d = '0';
		while (v >= pw[i]) { v -= pw[i]; d++; }
		if (d != '0' || started || i == 4) { *o++ = d; started = 1; }
	}
	return o;
}
static char *ports_list(char *e, char *end)
{
	struct port p[MAXP];
	int n = ports_in("/proc/net/tcp", 0, p, 0);
	n = ports_in("/proc/net/tcp6", 0, p, n);
	n = ports_in("/proc/net/udp", 1, p, n);
	n = ports_in("/proc/net/udp6", 1, p, n);
	struct pscan s;
	s.p = p; s.n = n; s.pid = "";
	each_entry("/proc", scan_pid, &s);
	for (int i = 1; i < n; i++) /* sort: TCP first, then by port */
		for (int j = i; j > 0 && (p[j - 1].udp > p[j].udp || (p[j - 1].udp == p[j].udp && p[j - 1].port > p[j].port)); j--) {
			struct port t = p[j]; p[j] = p[j - 1]; p[j - 1] = t;
		}
	for (int i = 0; i < n && e + 32 < end; i++) {
		e = xstpcpy(e, p[i].udp ? "udp " : "tcp ");
		e = utoa10(p[i].port, e);
		*e++ = ' ';
		e = xstpcpy(e, p[i].name);
		*e++ = '\n';
	}
	return e;
}

/* GET / PUT /addon/NAME: the config of the add-on ../../addons/NAME (key=value lines, which the add-on rereads by
 * itself). PUT sends some keys and gets the whole file back; the other keys stay. The file is written to a new file,
 * then renamed over the old one, so the add-on never reads half of it. No login: port 1300 already gives anyone on
 * the network a root shell (../../firmware/README.md). 404 while the add-on is not installed. */
static const struct {
	const char *name, *boot, *conf; /* the add-on, its boot step, its config file */
} addon_confs[] = {
	{"wifi-repeater", "/app/userdata/boot.d/wifi-repeater.sh", "/app/userdata/repeater.conf"},
	{"lights-only-when-watched", "/app/userdata/boot.d/lights-only-when-watched.sh",
	 "/app/userdata/lights-only-when-watched.conf"},
	{"local-only", "/app/userdata/boot.d/local-only.sh", "/app/userdata/local-only.conf"},
	/* the light pins panel: a file in RAM that lightsd answers (../../addons/lights-only-when-watched/lightsd.c) */
	{"light-pins", "/app/userdata/boot.d/lights-only-when-watched.sh", "/var/run/light-pins"},
};
static size_t keylen(const char *l) /* "key=..." -> length of key; 0 if the line has no key */
{
	size_t i = 0;
	while ((l[i] >= 'a' && l[i] <= 'z') || l[i] == '_') i++;
	return l[i] == '=' ? i : 0;
}
static char *nextl(char *l) /* the start of the next line */
{
	l += xstrcspn(l, "\n");
	return *l ? l + 1 : l;
}
static int body_has_key(char *b, const char *l, size_t kl)
{
	for (; *b; b = nextl(b))
		if (keylen(b) == kl && !xstrncmp(b, l, kl)) return 1;
	return 0;
}
static int read_conf(const char *path, char *buf, size_t size) /* the file, NUL-terminated; empty if there is none */
{
	int f = xopen(path, O_RDONLY);
	word n = f < 0 ? 0 : xread(f, buf, size - 1);
	if (f >= 0) xclose(f);
	buf[n > 0 ? n : 0] = 0;
	return n > 0 ? (int)n : 0;
}
/* A PUT whose body has not all arrived yet returns without an answer: http() runs again when more arrives. */
static void addon_conf(struct conn *k, char *req, int put)
{
	static char cur[1100], out[2200], tmp[80];
	char *e, *name = req + 11; /* after "GET /addon/" or "PUT /addon/" */
	int a = sizeof addon_confs / sizeof *addon_confs, f = -1;
	while (a-- > 0) {
		size_t n = xstrcspn(addon_confs[a].name, "");
		if (!xstrncmp(name, addon_confs[a].name, n) && name[n] == ' ') break;
	}
	const char *conf = a >= 0 ? addon_confs[a].conf : 0;
	if (a >= 0) f = xopen(addon_confs[a].boot, O_RDONLY);
	if (f < 0) {
		sendall(k->c, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", 64);
		return drop(k);
	}
	xclose(f);
	if (put) {
		char *cl = xstrstr(req, "Content-Length:"), *body = xstrstr(req, "\r\n\r\n") + 4;
		if (!cl) cl = xstrstr(req, "content-length:");
		int len = cl ? xatoi(cl + 15 + (cl[15] == ' ')) : -1, ok = len >= 0 && len <= 1024;
		if (ok && (char *)k->in + k->n - body < len) return;
		body[ok ? len : 0] = 0;
		for (char *l = body; ok && *l; l = nextl(l)) {
			size_t n = xstrcspn(l, "\n");
			ok = keylen(l) > 0;
			for (size_t i = 0; ok && i < n; i++) ok = (unsigned char)l[i] >= 0x20 && l[i] != 0x7f;
		}
		if (!ok) {
			sendall(k->c, "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", 66);
			return drop(k);
		}
		read_conf(conf, cur, sizeof cur);
		e = out;
		for (char *l = cur; *l; l = nextl(l)) {
			size_t n = xstrcspn(l, "\n"), kl = keylen(l);
			if (kl && !body_has_key(body, l, kl)) { xmemcpy(e, l, n); e += n; *e++ = '\n'; }
		}
		e = xstpcpy(e, body);
		if (e > out && e[-1] != '\n') *e++ = '\n';
		if ((size_t)(e - out) > sizeof cur - 1) { /* it could not be read back whole */
			sendall(k->c, "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", 66);
			return drop(k);
		}
		xstpcpy(xstpcpy(tmp, conf), ".new");
		f = (int)S3(SYS_open, tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
		ok = f >= 0 && xwrite(f, out, e - out) == e - out && !S1(SYS_fsync, f);
		if (f >= 0) xclose(f);
		if (!ok || S2(SYS_rename, tmp, conf)) {
			sendall(k->c, "HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", 76);
			return drop(k);
		}
	}
	int n = read_conf(conf, cur, sizeof cur);
	e = xstpcpy(out, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n");
	xmemcpy(e, cur, n);
	sendall(k->c, out, e + n - out);
	drop(k);
}

static void http(struct conn *k)
{
	char *req = (char *)k->in, *key = xstrstr(req, "Sec-WebSocket-Key:");
	if (!xstrncmp(req, "GET /addon/", 11)) return addon_conf(k, req, 0);
	if (!xstrncmp(req, "PUT /addon/", 11)) return addon_conf(k, req, 1);
	if (!xstrncmp(req, "GET /ports ", 11)) {
		static char r[MAXP * 32 + 128];
		char *e = xstpcpy(r, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n");
		e = ports_list(e, r + sizeof r);
		sendall(k->c, r, e - r);
		return drop(k);
	}
	if (!xstrncmp(req, "GET /addons ", 12)) {
		static char r[1200];
		char *e = xstpcpy(r, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n");
		e = addons_list(e, r + sizeof r);
		sendall(k->c, r, e - r);
		return drop(k);
	}
	if (!key) { /* plain GET: the page, or 404. No Content-Length: body ends when
	             * the connection closes (this binary has no fstat either). */
		int f = page ? xopen(page, O_RDONLY) : -1;
		if (f < 0) {
			sendall(k->c, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", 64);
		} else {
			sendall(k->c, "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n", 88);
			unsigned char *b = k->in; /* request no longer needed */
			word r;
			while ((r = xread(f, b, BUF)) > 0 && !sendall(k->c, b, r)) {}
			xclose(f);
		}
		return drop(k);
	}
	key += 18;
	while (*key == ' ') key++;
	char cat[96], acc[32];
	int kl = (int)xstrcspn(key, "\r\n");
	if (kl > 40) return drop(k);
	xmemcpy(cat, key, kl);
	xmemcpy(cat + kl, "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", 36);
	unsigned char dg[20];
	sha1((unsigned char *)cat, kl + 36, dg);
	b64(dg, 20, acc);

	/* the target, by path; anything else is refused */
	int port = 0;
	if (!xstrncmp(req, "GET /zj ", 8) || !xstrncmp(req, "GET /zj?", 8)) port = 16668;
	else if (!xstrncmp(req, "GET /rtsp ", 10) || !xstrncmp(req, "GET /rtsp?", 10)) port = 8554;
	else if (!xstrncmp(req, "GET /onvif ", 11) || !xstrncmp(req, "GET /onvif?", 11)) port = 6688;
	if (!port) {
		sendall(k->c, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n", 45);
		return drop(k);
	}
	struct sockaddr_in a = {0};
	a.sin_family = AF_INET; a.sin_port = htons16(port); a.sin_addr = htonl32(INADDR_LOOPBACK);
	k->u = xsocket(AF_INET, SOCK_STREAM, 0);
	struct timeval32 tv = {10, 0}; /* the camera's own server stops reading: give up, do not hang the bridge */
	if (k->u >= 0) xsetsockopt(k->u, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	if (k->u < 0 || xconnect(k->u, &a, sizeof a)) {
		sendall(k->c, "HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\n\r\n", 47);
		return drop(k);
	}
	char r[160], *e = xstpcpy(r, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
	                          "Sec-WebSocket-Accept: ");
	e = xstpcpy(xstpcpy(e, acc), "\r\n\r\n");
	if (sendall(k->c, r, e - r)) return drop(k);
	k->ws = 1; k->n = 0;
}

/* parse whole frames in k->in; payloads go to the camera */
static int wsin(struct conn *k)
{
	unsigned char *p = k->in;
	for (;;) {
		if (k->n < 2) return 0;
		int op = p[0] & 15, masked = p[1] & 0x80;
		size_t len = p[1] & 127, hl = 2;
		if (len == 126) { if (k->n < 4) return 0; len = p[2] << 8 | p[3]; hl = 4; }
		else if (len == 127) return -1; /* > 64 KB: never needed */
		if (!masked) return -1;      /* RFC 6455: clients must mask */
		if (hl + 4 + len >= BUF) return -1; /* recv fills at most BUF - 1 */
		if ((size_t)k->n < hl + 4 + len) return 0;
		unsigned char *m = p + hl, *d = p + hl + 4;
		for (size_t i = 0; i < len; i++) d[i] ^= m[i & 3];
		if (op == 8) { wsframe(k->c, 8, d, len < 2 ? len : 2); return -1; }
		if (op == 9 && wsframe(k->c, 10, d, len)) return -1;
		if ((op == 0 || op == 2 || op == 1) && sendall(k->u, d, len)) return -1;
		size_t used = hl + 4 + len;
		xmemmove(p, p + used, k->n - used);
		k->n -= used;
	}
}

int cmain(int argc, char **argv)
{
	int port = argc > 1 ? xatoi(argv[1]) : 80, one = 1;
	page = argc > 2 ? argv[2] : NULL;
	int ls = xsocket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a = {0};
	a.sin_family = AF_INET; a.sin_port = htons16(port);
	xsetsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	if (ls < 0 || xbind(ls, &a, sizeof a) || xlisten(ls, 4)) {
		xwrite(2, "carecam_ws: cannot listen\n", 26);
		return 1;
	}
	for (int i = 0; i < MAXC; i++) C[i].c = C[i].u = -1;
	static unsigned char out[BUF];
	for (;;) {
		struct pollfd pf[1 + 2 * MAXC];
		int np = 1;
		pf[0].fd = ls; pf[0].events = POLLIN; pf[0].revents = 0;
		for (int i = 0; i < MAXC; i++) {
			pf[np].fd = C[i].c; pf[np].events = POLLIN; pf[np].revents = 0; np++;
			pf[np].fd = C[i].u; pf[np].events = POLLIN; pf[np].revents = 0; np++; /* fd -1 is ignored by poll */
		}
		if (xpoll(pf, np, -1) < 0) continue;
		if (pf[0].revents & POLLIN) {
			int s = xaccept(ls, NULL, NULL), i;
			for (i = 0; i < MAXC && C[i].c >= 0; i++) {}
			if (s >= 0 && i == MAXC) {
				sendall(s, "HTTP/1.1 503 Busy\r\nContent-Length: 0\r\n\r\n", 40);
				xclose(s);
			} else if (s >= 0) {
				struct timeval32 tv = {10, 0}; /* a viewer that stops reading for 10 s is dropped */
				xsetsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
				xsetsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
				C[i].c = s;
			}
		}
		for (int i = 0; i < MAXC; i++) {
			struct conn *k = &C[i];
			short rc = pf[1 + 2 * i].revents, ru = pf[2 + 2 * i].revents;
			if (k->c >= 0 && rc) {
				word r = xrecv(k->c, k->in + k->n, BUF - 1 - k->n, 0);
				if (r <= 0) { drop(k); continue; }
				k->n += (int)r;
				if (!k->ws) {
					k->in[k->n] = 0;
					if (xstrstr((char *)k->in, "\r\n\r\n")) http(k);
					else if (k->n >= BUF - 1) drop(k);
				} else if (wsin(k)) drop(k);
			}
			if (k->u >= 0 && ru) {
				word r = xrecv(k->u, out, BUF, 0);
				if (r <= 0 || wsframe(k->c, 2, out, r)) drop(k);
			}
		}
	}
}
