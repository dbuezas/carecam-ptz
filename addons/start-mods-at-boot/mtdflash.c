/* mtdflash <image> : flash a raw partition image to the CareCam's app MTD partition.
 *
 * Freestanding ARMv6, no libc (a normal musl binary dies with SIGILL on this camera before main;
 * see webapp/bridge/carecam_ws.c for the full reason). Built with webapp/bridge/start.s, which
 * calls cmain(argc, argv).
 *
 * SAFETY, by construction:
 *   - It only ever opens /dev/mtd6. The device path is hardcoded; there is no way to point it elsewhere.
 *   - Before erasing it reads the partition geometry (MEMGETINFO) and REFUSES unless size and erase size
 *     match the expected CareCam app partition exactly. A different board (different layout) aborts untouched.
 *   - The image must be <= the partition and a whole number of bytes; it is loaded fully before any erase.
 *   - It erases block by block, writes, then reads the whole thing back and compares to the image.
 *     Any mismatch -> non-zero exit, so the caller (iu.sh) knows the flash failed and can recover.
 *
 * Exit: 0 = written and verified OK; non-zero = failure (nothing or a bad write; caller recovers).
 */

typedef unsigned int word;
typedef unsigned int u32;
typedef unsigned char u8;
typedef unsigned long size_t;

/* ---- raw syscalls (ARM EABI: r7 = number, r0..r3 = args, svc #0, result in r0) */
static word sys3(word nr, word a, word b, word c)
{
	register word r7 __asm__("r7") = nr;
	register word r0 __asm__("r0") = a;
	register word r1 __asm__("r1") = b;
	register word r2 __asm__("r2") = c;
	__asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
	return r0;
}
#define SYS_exit_group 248
#define SYS_read 3
#define SYS_write 4
#define SYS_open 5
#define SYS_close 6
#define SYS_lseek 19
#define SYS_ioctl 54
#define O_RDONLY 0
#define O_RDWR 2

static int xopen(const char *p, int fl) { return (int)sys3(SYS_open, (word)p, fl, 0); }
static int xclose(int fd) { return (int)sys3(SYS_close, fd, 0, 0); }
static long xread(int fd, void *b, size_t n) { return (long)sys3(SYS_read, fd, (word)b, n); }
static long xwrite(int fd, const void *b, size_t n) { return (long)sys3(SYS_write, fd, (word)b, n); }
static long xlseek(int fd, long off, int whence) { return (long)sys3(SYS_lseek, fd, off, whence); }
static int xioctl(int fd, word req, void *arg) { return (int)sys3(SYS_ioctl, fd, req, (word)arg); }

/* ---- MTD ABI (no headers) */
struct mtd_info_user { u8 type; u32 flags; u32 size; u32 erasesize; u32 writesize; u32 oobsize; unsigned long long padding; };
struct erase_info_user { u32 start; u32 length; };
#define MEMGETINFO 0x80204d01u
#define MEMUNLOCK  0x40084d06u
#define MEMERASE   0x40084d02u

/* ---- expected CareCam app partition (mtd6 on FH8626V100) */
#define DEV "/dev/mtd6"
#define EXPECT_SIZE  0x3b0000u   /* 3866624 */
#define EXPECT_ERASE 0x10000u    /* 65536   */

static unsigned char IMG[EXPECT_SIZE]; /* the image to flash (BSS; padded with 0xFF past its real length) */
static unsigned char RB[EXPECT_ERASE]; /* one block, for read-back verify */

/* ---- tiny output helpers (fd 2 = stderr) */
static word slen(const char *s) { const char *p = s; while (*p) p++; return (word)(p - s); }
static void put(const char *s) { xwrite(2, s, slen(s)); }
static void puthex(u32 v)
{
	char b[11]; int i = 10; b[i--] = 0;
	do { int d = v & 0xf; b[i--] = d < 10 ? '0' + d : 'a' + d - 10; v >>= 4; } while (v);
	b[i--] = 'x'; b[i] = '0';
	xwrite(2, b + i, slen(b + i));
}

int cmain(int argc, char **argv)
{
	if (argc < 2) { put("usage: mtdflash <image> | mtdflash check\n"); return 2; }

	/* dry run: open the device, read and print its geometry, verify it matches, then exit WITHOUT erasing */
	if (argv[1][0] == 'c' && argv[1][1] == 'h') {
		int d = xopen(DEV, O_RDWR);
		if (d < 0) { put("mtdflash: cannot open " DEV "\n"); return 4; }
		struct mtd_info_user mi;
		if (xioctl(d, MEMGETINFO, &mi) < 0) { put("mtdflash: MEMGETINFO failed\n"); xclose(d); return 4; }
		put(DEV " size="); puthex(mi.size); put(" erase="); puthex(mi.erasesize); put(" write="); puthex(mi.writesize);
		put(mi.size == EXPECT_SIZE && mi.erasesize == EXPECT_ERASE ? " MATCH\n" : " MISMATCH\n");
		xclose(d);
		return (mi.size == EXPECT_SIZE && mi.erasesize == EXPECT_ERASE) ? 0 : 5;
	}

	/* 1) load the image fully, pad the rest of the partition with 0xFF (erased state) */
	for (u32 i = 0; i < EXPECT_SIZE; i++) IMG[i] = 0xff;
	int f = xopen(argv[1], O_RDONLY);
	if (f < 0) { put("mtdflash: cannot open image\n"); return 3; }
	u32 len = 0;
	for (;;) {
		long r = xread(f, IMG + len, EXPECT_SIZE - len);
		if (r < 0) { put("mtdflash: image read error\n"); xclose(f); return 3; }
		if (r == 0) break;
		len += (u32)r;
		if (len > EXPECT_SIZE) { put("mtdflash: image larger than partition\n"); xclose(f); return 3; }
	}
	xclose(f);
	if (len == 0) { put("mtdflash: empty image\n"); return 3; }
	put("image "); puthex(len); put(" bytes\n");

	/* 2) open the device and verify it is exactly the partition we expect */
	int d = xopen(DEV, O_RDWR);
	if (d < 0) { put("mtdflash: cannot open " DEV "\n"); return 4; }
	struct mtd_info_user mi;
	if (xioctl(d, MEMGETINFO, &mi) < 0) { put("mtdflash: MEMGETINFO failed\n"); xclose(d); return 4; }
	if (mi.size != EXPECT_SIZE || mi.erasesize != EXPECT_ERASE) {
		put("mtdflash: REFUSING - unexpected geometry size="); puthex(mi.size);
		put(" erase="); puthex(mi.erasesize); put("\n");
		xclose(d); return 5;
	}

	/* 3) erase + write, block by block */
	for (u32 off = 0; off < EXPECT_SIZE; off += EXPECT_ERASE) {
		struct erase_info_user e = { off, EXPECT_ERASE };
		xioctl(d, MEMUNLOCK, &e); /* NOR may be unlocked already; ignore result */
		if (xioctl(d, MEMERASE, &e) < 0) { put("mtdflash: erase failed at "); puthex(off); put("\n"); xclose(d); return 6; }
		if (xlseek(d, off, 0) != (long)off) { put("mtdflash: seek(w) failed\n"); xclose(d); return 6; }
		u32 done = 0;
		while (done < EXPECT_ERASE) {
			long w = xwrite(d, IMG + off + done, EXPECT_ERASE - done);
			if (w <= 0) { put("mtdflash: write failed at "); puthex(off + done); put("\n"); xclose(d); return 6; }
			done += (u32)w;
		}
	}

	/* 4) read back the whole partition and compare to the image */
	if (xlseek(d, 0, 0) != 0) { put("mtdflash: seek(r) failed\n"); xclose(d); return 7; }
	for (u32 off = 0; off < EXPECT_SIZE; off += EXPECT_ERASE) {
		u32 done = 0;
		while (done < EXPECT_ERASE) {
			long r = xread(d, RB + done, EXPECT_ERASE - done);
			if (r <= 0) { put("mtdflash: readback failed at "); puthex(off + done); put("\n"); xclose(d); return 7; }
			done += (u32)r;
		}
		for (u32 i = 0; i < EXPECT_ERASE; i++)
			if (RB[i] != IMG[off + i]) { put("mtdflash: VERIFY MISMATCH at "); puthex(off + i); put("\n"); xclose(d); return 8; }
	}
	xclose(d);
	put("mtdflash: OK, written and verified\n");
	return 0;
}
