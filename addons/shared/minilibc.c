/* minilibc.c: the few C library functions that the add-ons' C programs use (wifi-repeater's mdnsrelay, dhcpfwd and
 * wifictl; lights-only-when-watched's lightsd; local-only's localonlyd), made straight from Linux system calls. Linked instead of a C
 * library, with ../../webapp/bridge/start.s as the entry.
 *
 * Why: this camera's CPU is an ARMv6, and every C library built by the usual ARM toolchains dies with SIGILL on its
 * first internal lock, before main() (the big comment at the top of ../../webapp/bridge/carecam_ws.c). So the
 * helpers are built with musl's headers (types, constants, macros) but without its code: -nostdlib -nostartfiles.
 * The sources are the same as in my XM camera repo (icsee-ptz, fw-addons/shared/).
 *
 * Only what those programs call is here, and only as far as they use it: the printf family knows %d %i %u
 * %x %s %c %% with a width, a 0 flag, a precision for %s and an l length; sscanf knows %s %x %d with a width and
 * the * flag; stdio files are unbuffered for writing and read line by line. */
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>

/* ---- system calls (ARM EABI: r7 = number, r0..r5 = arguments, svc #0, result or -errno in r0) */
static long sys6(long nr, long a, long b, long c, long d, long e, long f)
{
	register long r7 __asm__("r7") = nr;
	register long r0 __asm__("r0") = a;
	register long r1 __asm__("r1") = b;
	register long r2 __asm__("r2") = c;
	register long r3 __asm__("r3") = d;
	register long r4 __asm__("r4") = e;
	register long r5 __asm__("r5") = f;
	__asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
	return r0;
}

static int err; /* errno, for perror() */

static long ret(long r) /* -errno -> errno and -1, as libc does */
{
	if (r < 0 && r > -4096) {
		err = (int)-r;
		return -1;
	}
	return r;
}
#define SC(nr, a, b, c, d, e, f) ret(sys6(nr, (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f)))

ssize_t read(int fd, void *b, size_t n) { return SC(3, fd, b, n, 0, 0, 0); }
ssize_t write(int fd, const void *b, size_t n) { return SC(4, fd, b, n, 0, 0, 0); }
int open(const char *p, int fl, ...)
{
	va_list ap;
	va_start(ap, fl);
	int mode = va_arg(ap, int); /* read even without O_CREAT: harmless, the kernel ignores it then */
	va_end(ap);
	return (int)SC(5, p, fl, mode, 0, 0, 0);
}
int close(int fd) { return (int)SC(6, fd, 0, 0, 0, 0, 0); }
int unlink(const char *p) { return (int)SC(10, p, 0, 0, 0, 0, 0); }
pid_t getpid(void) { return (pid_t)SC(20, 0, 0, 0, 0, 0, 0); }
int access(const char *p, int m) { return (int)SC(33, p, m, 0, 0, 0, 0); }
int rename(const char *a, const char *b) { return (int)SC(38, a, b, 0, 0, 0, 0); }
int ioctl(int fd, int req, ...)
{
	va_list ap;
	va_start(ap, req);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	return (int)SC(54, fd, req, arg, 0, 0, 0);
}
/* The kernel's old calls take a 32-bit time ({long, long}); musl's headers have a 64-bit time_t. Convert. */
struct tv32 {
	long sec, usec;
};
int gettimeofday(struct timeval *restrict tv, void *restrict tz)
{
	struct tv32 k;
	int r = (int)SC(78, &k, tz, 0, 0, 0, 0);
	if (!r && tv) tv->tv_sec = k.sec, tv->tv_usec = k.usec;
	return r;
}
int clock_gettime(clockid_t clk, struct timespec *ts)
{
	struct tv32 k; /* {sec, nsec} here */
	int r = (int)SC(263, clk, &k, 0, 0, 0, 0);
	if (!r) ts->tv_sec = k.sec, ts->tv_nsec = k.usec;
	return r;
}
int usleep(unsigned us)
{
	struct tv32 k = {(long)(us / 1000000), (long)(us % 1000000) * 1000}; /* {sec, nsec} */
	return (int)SC(162, &k, 0, 0, 0, 0, 0); /* nanosleep */
}
void *mmap(void *a, size_t n, int prot, int fl, int fd, off_t off)
{
	long r = sys6(192, (long)a, (long)n, prot, fl, fd, (long)(off >> 12)); /* mmap2: the offset in 4 KB pages */
	if (r < 0 && r > -4096) {
		err = (int)-r;
		return MAP_FAILED;
	}
	return (void *)r;
}
/* rt_sigaction with the kernel's own struct; without SA_RESTORER the ARM kernel returns through its own sigreturn */
void (*signal(int sig, void (*h)(int)))(int)
{
	struct {
		void (*h)(int);
		unsigned long flags;
		void (*restorer)(void);
		unsigned long mask[2];
	} a = {h, 0x10000000 /* SA_RESTART */, 0, {0, 0}}, o;
	return sys6(174, sig, (long)&a, (long)&o, 8, 0, 0) < 0 ? SIG_ERR : o.h;
}
int select(int n, fd_set *restrict r, fd_set *restrict w, fd_set *restrict e, struct timeval *restrict tv)
{
	struct tv32 k = {tv ? (long)tv->tv_sec : 0, tv ? (long)tv->tv_usec : 0};
	return (int)SC(142, n, r, w, e, tv ? &k : 0, 0); /* _newselect */
}
_Noreturn void exit(int code)
{
	for (;;) sys6(248, code, 0, 0, 0, 0, 0); /* exit_group */
}
int raise(int sig) { return (int)SC(37, getpid(), sig, 0, 0, 0, 0); } /* kill(): libgcc calls it on a division by 0 */
int socket(int d, int t, int p) { return (int)SC(281, d, t, p, 0, 0, 0); }
int bind(int fd, const struct sockaddr *a, socklen_t l) { return (int)SC(282, fd, a, l, 0, 0, 0); }
int connect(int fd, const struct sockaddr *a, socklen_t l) { return (int)SC(283, fd, a, l, 0, 0, 0); }
ssize_t sendto(int fd, const void *b, size_t n, int fl, const struct sockaddr *a, socklen_t l)
{
	return SC(290, fd, b, n, fl, a, l);
}
ssize_t recvfrom(int fd, void *restrict b, size_t n, int fl, struct sockaddr *restrict a, socklen_t *restrict l)
{
	return SC(292, fd, b, n, fl, a, l);
}
ssize_t recv(int fd, void *b, size_t n, int fl) { return recvfrom(fd, b, n, fl, 0, 0); }
ssize_t send(int fd, const void *b, size_t n, int fl) { return sendto(fd, b, n, fl, 0, 0); }
int setsockopt(int fd, int lvl, int opt, const void *v, socklen_t l)
{
	/* musl's SO_RCVTIMEO / SO_SNDTIMEO are the 64-bit-time options (66, 67), which this 4.9 kernel does not know:
	 * send the old ones (20, 21) with a 32-bit time, as musl's own setsockopt does */
	if (lvl == SOL_SOCKET && (opt == 66 || opt == 67)) {
		const struct timeval *tv = v;
		struct tv32 k = {(long)tv->tv_sec, (long)tv->tv_usec};
		return (int)SC(294, fd, lvl, opt == 66 ? 20 : 21, &k, sizeof k, 0);
	}
	return (int)SC(294, fd, lvl, opt, v, l, 0);
}
int getsockopt(int fd, int lvl, int opt, void *restrict v, socklen_t *restrict l)
{
	return (int)SC(295, fd, lvl, opt, v, l, 0);
}
ssize_t recvmsg(int fd, struct msghdr *m, int fl) { return SC(297, fd, m, fl, 0, 0, 0); }

time_t time(time_t *t)
{
	struct timeval tv;
	gettimeofday(&tv, 0);
	if (t) *t = tv.tv_sec;
	return tv.tv_sec;
}

/* ---- memory and strings (the compiler also calls memcpy and memset for struct copies and zeroing) */
void *memcpy(void *restrict d, const void *restrict s, size_t n)
{
	unsigned char *a = d;
	const unsigned char *b = s;
	while (n--) *a++ = *b++;
	return d;
}
void *memset(void *d, int c, size_t n)
{
	unsigned char *a = d;
	while (n--) *a++ = (unsigned char)c;
	return d;
}
int memcmp(const void *x, const void *y, size_t n)
{
	const unsigned char *a = x, *b = y;
	for (; n; n--, a++, b++)
		if (*a != *b) return *a - *b;
	return 0;
}
size_t strlen(const char *s)
{
	const char *p = s;
	while (*p) p++;
	return (size_t)(p - s);
}
int strcmp(const char *a, const char *b)
{
	while (*a && *a == *b) a++, b++;
	return (unsigned char)*a - (unsigned char)*b;
}
char *strncpy(char *restrict d, const char *restrict s, size_t n)
{
	size_t i = 0;
	for (; i < n && s[i]; i++) d[i] = s[i];
	for (; i < n; i++) d[i] = 0;
	return d;
}
int strncmp(const char *a, const char *b, size_t n)
{
	for (; n && *a && *a == *b; n--) a++, b++;
	return n ? (unsigned char)*a - (unsigned char)*b : 0;
}
char *strchr(const char *s, int c)
{
	for (; *s != (char)c; s++)
		if (!*s) return 0;
	return (char *)s;
}
char *strstr(const char *h, const char *n)
{
	size_t l = strlen(n);
	for (; *h; h++)
		if (!strncmp(h, n, l)) return (char *)h;
	return l ? 0 : (char *)h;
}
size_t strcspn(const char *s, const char *rej)
{
	size_t i = 0;
	while (s[i] && !strchr(rej, s[i])) i++;
	return i;
}
/* decimal only (lightsd reads /proc numbers and config values with it) */
unsigned long strtoul(const char *restrict s, char **restrict end, int base)
{
	(void)base;
	unsigned long v = 0;
	while (*s == ' ' || *s == '\t') s++;
	while (*s >= '0' && *s <= '9') v = v * 10 + (unsigned long)(*s++ - '0');
	if (end) *end = (char *)s;
	return v;
}
int atoi(const char *s)
{
	int neg = *s == '-';
	return neg ? -(int)strtoul(s + 1, 0, 10) : (int)strtoul(s, 0, 10);
}

/* ---- network helpers */
uint16_t htons(uint16_t x) { return (uint16_t)(x << 8 | x >> 8); }
uint16_t ntohs(uint16_t x) { return htons(x); }
uint32_t htonl(uint32_t x) { return x << 24 | (x & 0xff00) << 8 | (x >> 8 & 0xff00) | x >> 24; }

int inet_aton(const char *s, struct in_addr *a)
{
	unsigned char b[4];
	for (int i = 0; i < 4; i++) {
		unsigned v = 0;
		int digits = 0;
		while (*s >= '0' && *s <= '9' && digits < 4) v = v * 10 + (unsigned)(*s++ - '0'), digits++;
		if (!digits || v > 255 || *s != (i < 3 ? '.' : 0)) return 0;
		b[i] = (unsigned char)v;
		if (i < 3) s++;
	}
	memcpy(&a->s_addr, b, 4);
	return 1;
}

char *inet_ntoa(struct in_addr a)
{
	static char buf[16];
	const unsigned char *b = (const unsigned char *)&a.s_addr;
	snprintf(buf, sizeof buf, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
	return buf;
}

unsigned if_nametoindex(const char *name)
{
	struct ifreq r;
	int s = socket(AF_INET, SOCK_DGRAM, 0), ix = 0;
	if (s < 0) return 0;
	memset(&r, 0, sizeof r);
	strncpy(r.ifr_name, name, IFNAMSIZ - 1);
	if (ioctl(s, SIOCGIFINDEX, &r) == 0) ix = r.ifr_ifindex;
	close(s);
	return (unsigned)ix;
}

/* getifaddrs: the IPv4 addresses only (SIOCGIFCONF), in static storage; enough for mdnsrelay's "is this one of
 * my addresses?" */
#define NIF 8
static struct ifaddrs ifa[NIF];
static struct sockaddr_in ifaddr[NIF];
static char ifname[NIF][IFNAMSIZ];
int getifaddrs(struct ifaddrs **out)
{
	struct ifreq rq[NIF];
	struct ifconf c = {.ifc_len = sizeof rq, .ifc_req = rq};
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0) return -1;
	int ok = ioctl(s, SIOCGIFCONF, &c);
	close(s);
	if (ok < 0) return -1;
	int n = c.ifc_len / (int)sizeof rq[0];
	*out = 0;
	for (int i = n - 1; i >= 0; i--) {
		memcpy(&ifaddr[i], &rq[i].ifr_addr, sizeof ifaddr[i]);
		strncpy(ifname[i], rq[i].ifr_name, IFNAMSIZ - 1);
		memset(&ifa[i], 0, sizeof ifa[i]);
		ifa[i].ifa_name = ifname[i];
		ifa[i].ifa_addr = (struct sockaddr *)&ifaddr[i];
		ifa[i].ifa_next = *out;
		*out = &ifa[i];
	}
	return 0;
}
void freeifaddrs(struct ifaddrs *i) { (void)i; }

/* ---- formatted output */
static size_t fmt(char *out, size_t size, const char *f, va_list ap)
{
	size_t n = 0;
#define PUT(ch) do { if (n + 1 < size) out[n] = (ch); n++; } while (0)
	for (; *f; f++) {
		if (*f != '%') {
			PUT(*f);
			continue;
		}
		f++;
		char pad = ' ';
		int width = 0, prec = -1;
		if (*f == '0') pad = '0', f++;
		while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
		if (*f == '.') {
			prec = 0;
			for (f++; *f >= '0' && *f <= '9'; f++) prec = prec * 10 + (*f - '0');
		}
		if (*f == 'l') f++;
		char tmp[12], *s = tmp;
		int len = 0;
		if (*f == 's') {
			s = va_arg(ap, char *);
			if (!s) s = "(null)";
			while (s[len] && (prec < 0 || len < prec)) len++;
		} else if (*f == 'c') {
			tmp[0] = (char)va_arg(ap, int);
			len = 1;
		} else if (*f == 'd' || *f == 'i' || *f == 'u' || *f == 'x') {
			unsigned long v;
			int neg = 0, base = *f == 'x' ? 16 : 10;
			if (*f == 'd' || *f == 'i') {
				long sv = va_arg(ap, long);
				neg = sv < 0;
				v = neg ? 0UL - (unsigned long)sv : (unsigned long)sv;
			} else {
				v = va_arg(ap, unsigned long);
			}
			char *e = tmp + sizeof tmp;
			do *--e = "0123456789abcdef"[v % (unsigned)base]; while (v /= (unsigned)base);
			if (neg) *--e = '-';
			s = e, len = (int)(tmp + sizeof tmp - e);
		} else { /* %% and anything unknown: print it as is */
			PUT(*f ? *f : '%');
			if (!*f) break;
			continue;
		}
		for (int k = len; k < width; k++) PUT(pad);
		for (int k = 0; k < len; k++) PUT(s[k]);
	}
	if (size) out[n < size ? n : size - 1] = 0;
	return n;
#undef PUT
}

int snprintf(char *restrict out, size_t size, const char *restrict f, ...)
{
	va_list ap;
	va_start(ap, f);
	int n = (int)fmt(out, size, f, ap);
	va_end(ap);
	return n;
}

/* ---- stdio files: writes go straight out; reads come line by line through a small buffer */
struct _IO_FILE {
	int fd, len, pos;
	char buf[512];
};
static FILE files[2] = {{.fd = 1}, {.fd = 2}};
static FILE opened[2]; /* fd 0 = free: stdin stays open, so open() never returns 0 */
FILE *const stdout = &files[0];
FILE *const stderr = &files[1];

FILE *fopen(const char *restrict p, const char *restrict mode)
{
	int fl = mode[0] == 'r' ? O_RDONLY : O_WRONLY | O_CREAT | (mode[0] == 'a' ? O_APPEND : O_TRUNC);
	for (int i = 0; i < 2; i++)
		if (!opened[i].fd) {
			int fd = open(p, fl, 0644);
			if (fd < 0) return 0;
			opened[i] = (FILE){.fd = fd};
			return &opened[i];
		}
	return 0;
}
int fclose(FILE *f)
{
	int r = close(f->fd);
	f->fd = 0;
	return r;
}
char *fgets(char *restrict s, int size, FILE *restrict f)
{
	int n = 0;
	while (n + 1 < size) {
		if (f->pos == f->len) {
			f->len = (int)read(f->fd, f->buf, sizeof f->buf), f->pos = 0;
			if (f->len <= 0) {
				f->len = 0;
				break;
			}
		}
		char c = f->buf[f->pos++];
		s[n++] = c;
		if (c == '\n') break;
	}
	if (!n) return 0;
	s[n] = 0;
	return s;
}
int vfprintf(FILE *restrict f, const char *restrict fm, va_list ap)
{
	char buf[512];
	size_t n = fmt(buf, sizeof buf, fm, ap);
	return (int)write(f->fd, buf, n < sizeof buf ? n : sizeof buf - 1);
}
int fprintf(FILE *restrict f, const char *restrict fm, ...)
{
	va_list ap;
	va_start(ap, fm);
	int n = vfprintf(f, fm, ap);
	va_end(ap);
	return n;
}
int printf(const char *restrict fm, ...)
{
	va_list ap;
	va_start(ap, fm);
	int n = vfprintf(stdout, fm, ap);
	va_end(ap);
	return n;
}
void perror(const char *s) { fprintf(stderr, "%s: error %d\n", s, err); }

/* sscanf: %s %x %d, with an optional width and * (skip) */
int sscanf(const char *restrict s, const char *restrict f, ...)
{
	va_list ap;
	va_start(ap, f);
	int got = 0;
	for (; *f; f++) {
		if (*f == ' ') {
			while (*s == ' ' || *s == '\t' || *s == '\n') s++;
			continue;
		}
		if (*f != '%') {
			if (*s++ != *f) break;
			continue;
		}
		f++;
		int skip = *f == '*', width = 0;
		if (skip) f++;
		while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
		while (*s == ' ' || *s == '\t') s++;
		if (!*s) break;
		if (*f == 's') {
			char *d = skip ? 0 : va_arg(ap, char *);
			int k = 0;
			while (*s && *s != ' ' && *s != '\t' && *s != '\n' && (!width || k < width)) {
				if (d) d[k] = *s;
				k++, s++;
			}
			if (d) d[k] = 0;
		} else if (*f == 'x' || *f == 'd') {
			int base = *f == 'x' ? 16 : 10, neg = 0, digits = 0;
			unsigned long v = 0;
			if (base == 10 && *s == '-') neg = 1, s++;
			for (;; s++, digits++) {
				int c = *s >= '0' && *s <= '9' ? *s - '0' : base == 16 && (*s | 32) >= 'a' && (*s | 32) <= 'f' ? (*s | 32) - 'a' + 10 : -1;
				if (c < 0) break;
				v = v * (unsigned)base + (unsigned)c;
			}
			if (!digits) break;
			if (!skip) {
				if (*f == 'x') *va_arg(ap, unsigned *) = (unsigned)v;
				else *va_arg(ap, int *) = neg ? -(int)v : (int)v;
			}
		} else {
			break;
		}
		if (!skip) got++;
	}
	va_end(ap);
	return got;
}

/* ---- entry: start.s calls cmain(argc, argv) */
int main(int argc, char **argv);
int cmain(int argc, char **argv) { return main(argc, argv); }
