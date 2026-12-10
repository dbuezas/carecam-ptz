/* apatch PID apply|revert|check [NAME] : patch the RUNNING apollo in RAM, through /proc/PID/mem.
 *
 * Nothing on flash changes: a reboot (or an apollo restart) runs the stock code again, and the next
 * apatch run patches it again. Freestanding ARMv6, no libc, built with ../../../webapp/bridge/start.s
 * (same reason as carecam_ws: a normal musl binary dies with SIGILL on this camera).
 *
 * SAFETY: every patch lists the exact bytes it expects to find, plus "guard" bytes elsewhere it relies
 * on (e.g. the function it calls). If ANY of them differ (another apollo version, not unpacked yet),
 * nothing is written. A patch already applied is left alone.
 *
 * Patches (addresses are apollo's virtual addresses; the UPX stub unpacks the code to 0x10000):
 *   savedvolume  apollo's audio setup uses the saved speaker volume instead of a fixed config value (see P[]).
 *   zoomlens  ONVIF PTZ ContinuousMove zoom switches the lens. Stock: the zoom hook (0x8a914) clamps the
 *             speed and calls an empty function that returns -1. New: zoom 0 -> nothing, zoom > 0 ->
 *             zj_switch_lense(1) (tele), zoom < 0 -> zj_switch_lense(0) (wide). zj_switch_lense
 *             (0x1197e0) is what the app's lens command (ZJ 3450) runs, so app, page and camera all agree.
 *
 * apatch PID volume : stays running and makes the speaker follow the stored volume. The page, Home Assistant
 *             and the app set the volume (ZJ 34B0) and apollo stores it (0-100, at 0x33951c: found by setting
 *             37, 59, 23 and searching apollo's memory), but never applies it to the speaker (at start it applies
 *             another config value, normally 100). Every 0.2 s for the first 2 minutes after boot (so the
 *             power-on prompt already plays at the stored volume), then every 2 s, this compares the stored volume with the speaker's
 *             level (0-31, set by apollo's dc2a0) and, when they differ, runs `/app/bin/cmd audio_vol_out N`
 *             (which calls dc2a0). N = volume * 31 / 100, the same as apollo's own mapping. Exits when apollo
 *             goes away (or on another apollo version: refused like a patch).
 *
 * apatch PID peek ADDR [WORDS] prints apollo's memory as hex words (read only; ADDR in hex).
 *
 * Exit: 0 = done (or already in that state; "check": patched), 1 = not patched ("check"),
 *       2 = refused (bytes do not match: wrong apollo version or not ready yet), 3 = error.
 */
typedef unsigned int word;
typedef unsigned char u8;
typedef unsigned long size_t;

static word sys4(word nr, word a, word b, word c, word d)
{
	register word r7 __asm__("r7") = nr;
	register word r0 __asm__("r0") = a;
	register word r1 __asm__("r1") = b;
	register word r2 __asm__("r2") = c;
	register word r3 __asm__("r3") = d;
	__asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r7) : "memory");
	return r0;
}
#define sys3(nr, a, b, c) sys4(nr, a, b, c, 0)
#define SYS_exit 1
#define SYS_fork 2
#define SYS_read 3
#define SYS_execve 11
#define SYS_wait4 114
#define SYS_nanosleep 162
#define SYS_clock_gettime 263
#define SYS_unlink 10
#define SYS_sync 36
#define SYS_rename 38
#define SYS_symlink 83
#define SYS_readlink 85
#define SYS_write 4
#define SYS_open 5
#define SYS_close 6
#define SYS_lseek 19
#define O_RDWR 2

static void say(const char *s) { size_t n = 0; while (s[n]) n++; sys3(SYS_write, 1, (word)s, n); }
static int streq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static int same(const u8 *a, const u8 *b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0; return 1; }

struct span { word addr; int n; const u8 *bytes; };
struct patch { const char *name; struct span guard; struct span orig; const u8 *repl; int tail; };
/* tail: the last bytes of repl are a value given on the command line (apply NAME VALUE), not code: they do not
 * count when telling "patched" from "stock" */

static const u8 g_switch_lense[] = {0x30, 0x40, 0x2d, 0xe9, 0x00, 0x40, 0xa0, 0xe1}; /* push {r4,r5,lr}; mov r4,r0 */
static const u8 o_zoom[] = {
	0x70, 0x40, 0x2d, 0xe9, /* push {r4, r5, r6, lr}   */
	0x30, 0x30, 0x9f, 0xe5, /* ldr  r3, [pc, #48]      */
	0x02, 0x60, 0xa0, 0xe1, /* mov  r6, r2             */
	0x00, 0x20, 0xa0, 0xe3, /* mov  r2, #0             */
	0x00, 0x40, 0xa0, 0xe1, /* mov  r4, r0             */
	0x01, 0x50, 0xa0, 0xe1, /* mov  r5, r1             */
};
static const u8 n_zoom[] = {
	0x81, 0x20, 0xb0, 0xe1, /* lsls   r2, r1, #1  ; C = sign of the zoom speed (a double, high word r1) */
	0x00, 0x20, 0x92, 0xe1, /* orrs   r2, r2, r0  ; Z = speed is 0 (C kept) */
	0x1e, 0xff, 0x2f, 0x01, /* bxeq   lr          ; 0: nothing to do */
	0x01, 0x00, 0xa0, 0x33, /* movcc  r0, #1      ; zoom in: tele */
	0x00, 0x00, 0xa0, 0x23, /* movcs  r0, #0      ; zoom out: wide */
	0xac, 0x3b, 0x02, 0xea, /* b      0x1197e0    ; zj_switch_lense(r0), it returns to our caller */
};
/* savedvolume: apollo sets the speaker level (dc2a0) from the camera config's volume (getter 0x49750, config
 * +200, normally 100) every time it sets up audio output, so each prompt started at full level. The getter's
 * only caller is that setup (0x53fa0); it now returns the volume the page/HA/app saved (0x33951c). That one is
 * loaded only at about 16.5 s, after the power-on prompt's audio setup: until then (0) it returns the volume
 * of the last run (apply savedvolume N; the volume watcher keeps it in /app/userdata/volume). */
static const u8 g_cfg_vol[] = {0xc8, 0x40, 0x90, 0x15}; /* 0x4976c ldrne r4, [r0, #200] (the rest of the getter) */
static const u8 o_getvol[] = {
	0x10, 0x40, 0x2d, 0xe9, /* push {r4, lr}     */
	0x5c, 0x5f, 0x00, 0xeb, /* bl   0x614cc      */
	0x00, 0x10, 0xa0, 0xe3, /* mov  r1, #0       */
	0x01, 0x00, 0xa0, 0xe1, /* mov  r0, r1       */
	0xd7, 0xff, 0xff, 0xeb, /* bl   0x496c4      */
	0x00, 0x00, 0x50, 0xe3, /* cmp  r0, #0       */
	0x32, 0x40, 0xa0, 0x03, /* moveq r4, #50     */
};
static u8 n_getvol[] = {
	0x0c, 0x00, 0x9f, 0xe5, /* ldr   r0, [pc, #12] ; =0x33951c */
	0x00, 0x00, 0x90, 0xe5, /* ldr   r0, [r0]      ; the saved volume, 0-100 */
	0x00, 0x00, 0x50, 0xe3, /* cmp   r0, #0        ; not loaded yet (or really 0: then silent anyway) */
	0x04, 0x00, 0x9f, 0x05, /* ldreq r0, [pc, #4]  ; the last run's volume */
	0x1e, 0xff, 0x2f, 0xe1, /* bx    lr            */
	0x1c, 0x95, 0x33, 0x00, /* .word 0x33951c      */
	0x00, 0x00, 0x00, 0x00, /* .word N (apply savedvolume N) */
};
static const struct patch P[] = {
	{"zoomlens", {0x1197e0, 8, g_switch_lense}, {0x8a914, 24, o_zoom}, n_zoom, 0},
	{"savedvolume", {0x4976c, 4, g_cfg_vol}, {0x49750, 28, o_getvol}, n_getvol, 4},
};

static int rd(int fd, word addr, u8 *b, int n)
{
	return sys3(SYS_lseek, fd, addr, 0) == addr && (int)sys3(SYS_read, fd, (word)b, n) == n;
}

/* ---- volume */
static char *cpy(char *q, const char *s) { while (*s) *q++ = *s++; return q; }
static char *num(char *q, word v) /* decimal, no divide */
{
	static const word p10[] = {1000000, 100000, 10000, 1000, 100, 10, 1};
	int started = 0;
	for (int i = 0; i < 7; i++) {
		int d = 0;
		while (v >= p10[i]) { v -= p10[i]; d++; }
		if (d || started || i == 6) { *q++ = (char)('0' + d); started = 1; }
	}
	return q;
}
static int rdw(int fd, word addr, word *v) { return rd(fd, addr, (u8 *)v, 4); }
static const u8 g_vol_get[] = {0xc8, 0x40, 0x90, 0x15}; /* 0x4976c ldrne r4, [r0, #200]: same build as tested */
static const u8 g_vol_set[] = {0x18, 0x00, 0x83, 0xe5}; /* 0xeb444 str r0, [r3, #24]: dc2a0 keeps the level at 0x32c624 */
#define VOLUME  0x33951cu   /* the stored speaker volume, 0-100 (bss) */
#define LEVEL   0x32c624u
static void run_cmd(word level)
{
	char num[4], *q = num;
	if (level >= 10) { word t = 0; while (level >= 10) { level -= 10; t++; } *q++ = (char)('0' + t); }
	*q++ = (char)('0' + level); *q = 0;
	word pid = sys3(SYS_fork, 0, 0, 0);
	if (pid == 0) {
		static const char *ev[] = {"PATH=/bin:/sbin:/app/bin", 0};
		const char *av[] = {"/app/bin/cmd", "audio_vol_out", num, 0};
		int nul = (int)sys3(SYS_open, (word)"/dev/null", O_RDWR, 0);
		if (nul >= 0) { sys3(63 /* dup2 */, nul, 1, 0); sys3(63, nul, 2, 0); }
		sys3(SYS_execve, (word)av[0], (word)av, (word)ev);
		sys3(SYS_exit, 127, 0, 0);
	}
	if ((int)pid > 0) sys4(SYS_wait4, pid, 0, 0, 0);
}
/* Volume 0 silences the prompts, the siren and every clip (the lowest speaker level is still audible): the
 * prompts folder /app/res/wav is a link (set up by better-voice-prompts) to voice_on, or to voice_off where
 * every file is silence. The link is on flash, so the next power-on is already silent. Not touched in the
 * first 25 s after boot (until about 16 s apollo has not loaded the saved volume yet and it reads 0).
 * A factory reset deletes /app/userdata (boot.sh with it): then the link goes back to voice_on, so the
 * set-up prompts are heard. */
#define WAV "/app/res/wav"
static void voice_link(int on)
{
	char b[16];
	word n = sys3(SYS_readlink, (word)WAV, (word)b, sizeof b - 1);
	if ((int)n <= 0) return; /* not a link: better-voice-prompts is not installed */
	b[n] = 0;
	const char *want = on ? "voice_on" : "voice_off";
	if (streq(b, want) || !(streq(b, "voice_on") || streq(b, "voice_off"))) return;
	sys3(SYS_unlink, (word)WAV ".new", 0, 0);
	if ((int)sys3(SYS_symlink, (word)want, (word)WAV ".new", 0) < 0) return;
	sys3(SYS_rename, (word)WAV ".new", (word)WAV, 0); /* one atomic step: the folder is never missing */
	sys3(SYS_sync, 0, 0, 0);
	say(on ? "prompts on\n" : "prompts off (volume 0)\n");
}
static int exists(const char *p)
{
	int f = (int)sys3(SYS_open, (word)p, 0, 0);
	if (f < 0) return 0;
	sys3(SYS_close, f, 0, 0);
	return 1;
}
/* /app/userdata/volume: the saved volume, for the next boot's savedvolume patch. Written only when it changes. */
#define VOLFILE "/app/userdata/volume"
static word vol_file_read(void)
{
	char b[8];
	int f = (int)sys3(SYS_open, (word)VOLFILE, 0, 0);
	if (f < 0) return 1000;
	int n = (int)sys3(SYS_read, f, (word)b, sizeof b);
	sys3(SYS_close, f, 0, 0);
	word v = 0;
	for (int i = 0; i < n && b[i] >= '0' && b[i] <= '9'; i++) v = v * 10 + (word)(b[i] - '0');
	return v;
}
static void vol_file_write(word v)
{
	char b[8], *q = num(b, v);
	*q++ = '\n';
	int f = (int)sys3(SYS_open, (word)VOLFILE ".new", 0x241 /* O_WRONLY|O_CREAT|O_TRUNC */, 0644);
	if (f < 0) return;
	sys3(SYS_write, f, (word)b, (word)(q - b));
	sys3(SYS_close, f, 0, 0);
	sys3(SYS_rename, (word)VOLFILE ".new", (word)VOLFILE, 0);
	sys3(SYS_sync, 0, 0, 0);
}
static const char *proc_dir; /* "/proc/PID", to tell "apollo is gone" from "apollo is still starting" */
static int volume_loop(int fd)
{
	u8 g[4];
	if (!rd(fd, 0x4976c, g, 4) || !same(g, g_vol_get, 4) || !rd(fd, 0xeb444, g, 4) || !same(g, g_vol_set, 4)) {
		say("volume: refused (other apollo version, or not unpacked yet)\n");
		return 2;
	}
	say("volume: following the stored volume\n");
	word saved = vol_file_read();
	int loaded = 0; /* apollo has loaded its saved volume (at about 16 s; it reads 0 before) */
	for (;;) {
		word vol, level;
		struct { long s, ns; } now = {0, 0}, ts = {2, 0};
		sys3(SYS_clock_gettime, 1 /* CLOCK_MONOTONIC: time since boot */, (word)&now, 0);
		int ok = rdw(fd, VOLUME, &vol) && rdw(fd, LEVEL, &level);
		if (!ok) { /* still unpacking (memory not mapped yet), or gone */
			int d = (int)sys3(SYS_open, (word)proc_dir, 0x4000 /* O_DIRECTORY */, 0);
			if (d < 0) return 0;
			sys3(SYS_close, d, 0, 0);
		}
		/* loaded: a volume above 0 was seen, the last run's was 0 too, or a minute has passed (a slow boot must not
		 * take the 0 of "not loaded yet" for a real 0, and save it) */
		if (ok && (vol != 0 || saved == 0 || now.s >= 60)) loaded = 1;
		if (ok && !loaded && saved <= 100) vol = saved; /* not loaded yet: the last run's volume, like savedvolume */
		if (ok && vol <= 100) {
			word want = 0, x = vol * 31; /* / 100 without a divide (libgcc's needs libc) */
			while (x >= 100) { x -= 100; want++; }
			if (want != level) {
				run_cmd(want);
				struct { long s, ns; } t = {0, 0};
				sys3(SYS_clock_gettime, 1, (word)&t, 0);
				char o[48], *q = o;
				q = num(q, (word)t.s); *q++ = '.'; *q++ = (char)('0' + (t.ns >= 500000000 ? 5 : 0));
				q = cpy(q, "s volume "); q = num(q, vol); q = cpy(q, " level "); q = num(q, level);
				q = cpy(q, " -> "); q = num(q, want); *q++ = '\n'; *q = 0;
				say(o);
			}
		}
		if (!exists("/app/userdata/boot.sh")) { voice_link(1); return 0; } /* factory reset */
		if (ok && loaded && vol <= 100) {
			voice_link(vol != 0);
			if (vol != saved) vol_file_write(saved = vol);
		}
		if (now.s < 120) ts.s = 0, ts.ns = 200000000;
		sys3(SYS_nanosleep, (word)&ts, 0, 0);
	}
}

int cmain(int argc, char **argv)
{
	if (argc < 2) { say("usage: apatch PID apply|revert|check [NAME] | apatch PID volume | apatch PID peek ADDR [WORDS] | apatch PID find LO HI VALUE\n"); return 3; }
	char mode = argc > 2 ? argv[2][0] : 'a';
	char path[32], *p = path;
	for (const char *s = "/proc/"; *s; ) *p++ = *s++; /* no initializer: it would need libc's memset */
	for (const char *s = argv[1]; *s && p < path + 20; ) *p++ = *s++;
	const char *t = "/mem";
	while (*t) *p++ = *t++;
	*p = 0;
	int fd = (int)sys3(SYS_open, (word)path, O_RDWR, 0);
	if (fd < 0) { say("apatch: cannot open "); say(path); say("\n"); return 3; }
	if (mode == 'v') { path[p - path - 4] = 0; proc_dir = path; return volume_loop(fd); } /* "/proc/PID/mem" -> "/proc/PID" */
	if (mode == 'f') { /* find LO HI VALUE (hex): every aligned word in [LO,HI) equal to VALUE (debug, read only) */
		word w[3] = {0, 0, 0};
		for (int k = 0; k < 3 && k + 3 < argc; k++)
			for (const char *s = argv[k + 3]; *s; s++) w[k] = w[k] * 16 + (word)(*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10);
		static u8 buf[4096];
		static const char hx[] = "0123456789abcdef";
		for (word a = w[0]; a < w[1]; a += sizeof buf) {
			if (!rd(fd, a, buf, sizeof buf)) continue;
			for (word i = 0; i < sizeof buf; i += 4) {
				word v = buf[i] | buf[i + 1] << 8 | buf[i + 2] << 16 | (word)buf[i + 3] << 24;
				if (v != w[2]) continue;
				char o[10], *q = o;
				for (int k = 28; k >= 0; k -= 4) *q++ = hx[((a + i) >> k) & 15];
				*q++ = '\n'; *q = 0;
				say(o);
			}
		}
		return 0;
	}
	if (mode == 'p') { /* peek ADDR [WORDS] */
		word a = 0, n = 1;
		for (const char *s = argc > 3 ? argv[3] : "0"; *s; s++)
			a = a * 16 + (word)(*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10);
		if (argc > 4) { n = 0; for (const char *s = argv[4]; *s; s++) n = n * 10 + (word)(*s - '0'); }
		if (n > 64) n = 64;
		u8 b[256];
		if (!rd(fd, a, b, (int)n * 4)) { say("peek: cannot read\n"); return 3; }
		static const char hx[] = "0123456789abcdef";
		for (word i = 0; i < n; i++) {
			char o[20], *q = o;
			word v = b[4 * i] | b[4 * i + 1] << 8 | b[4 * i + 2] << 16 | (word)b[4 * i + 3] << 24, x = a + 4 * i;
			for (int k = 28; k >= 0; k -= 4) *q++ = hx[(x >> k) & 15];
			*q++ = ' ';
			for (int k = 28; k >= 0; k -= 4) *q++ = hx[(v >> k) & 15];
			*q++ = '\n'; *q = 0;
			say(o);
		}
		return 0;
	}
	if (mode == 'a' && argc > 4) { /* apply savedvolume N */
		word v = 0;
		for (const char *s = argv[4]; *s >= '0' && *s <= '9'; s++) v = v * 10 + (word)(*s - '0');
		if (v > 100) v = 100;
		n_getvol[24] = (u8)v;
	}
	int rc = 0;
	for (unsigned i = 0; i < sizeof P / sizeof P[0]; i++) {
		const struct patch *q = &P[i];
		if (argc > 3 && !streq(q->name, argv[3])) continue; /* apply|revert|check NAME: only that patch */
		u8 g[64], c[64];
		say(q->name); say(": ");
		if (!rd(fd, q->guard.addr, g, q->guard.n) || !same(g, q->guard.bytes, q->guard.n) ||
		    !rd(fd, q->orig.addr, c, q->orig.n)) { say("refused (other apollo version, or not unpacked yet)\n"); rc = 2; continue; }
		int is_new = same(c, q->repl, q->orig.n - q->tail), is_old = same(c, q->orig.bytes, q->orig.n);
		if (!is_new && !is_old) { say("refused (unexpected bytes)\n"); rc = 2; continue; }
		if (mode == 'c') { say(is_new ? "patched\n" : "stock\n"); if (!is_new && rc == 0) rc = 1; continue; }
		const u8 *want = mode == 'r' ? q->orig.bytes : q->repl;
		if (same(c, want, q->orig.n)) { say("already\n"); continue; }
		if (sys3(SYS_lseek, fd, q->orig.addr, 0) != q->orig.addr ||
		    (int)sys3(SYS_write, fd, (word)want, q->orig.n) != q->orig.n ||
		    !rd(fd, q->orig.addr, c, q->orig.n) || !same(c, want, q->orig.n)) { say("WRITE FAILED\n"); rc = 3; continue; }
		say(mode == 'r' ? "reverted\n" : "applied\n");
	}
	sys3(SYS_close, fd, 0, 0);
	return rc;
}
