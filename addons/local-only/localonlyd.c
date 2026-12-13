/* localonlyd: the local-only add-on (README.md). While the switch in the config file is on, the camera's own programs
 * cannot reach the internet; everything on the local network keeps working.
 *
 *   localonlyd [conf [s]] runs for good (or for s seconds: then the stock tables, and exit; for a first test);
 *                         default conf: /app/userdata/local-only.conf
 *   localonlyd status     prints whether the filter is on, and how many packets it has rejected
 *   localonlyd off        puts the stock (empty) filter back once, and exits
 *
 * How: the kernel's packet filter (netfilter, "filter" table, IPv4 and IPv6). Its OUTPUT chain sees only the packets
 * the camera itself sends, so traffic the camera forwards for others (the wifi-repeater add-on) is not affected.
 * The camera has no iptables program, so this writes the tables itself, with the same setsockopt() calls iptables
 * uses (IPT_SO_SET_REPLACE). When on, OUTPUT is:
 *   to the loopback interface: accept (the camera talking to itself, also on its own public IPv6 address)
 *   to a local address: accept. IPv4: 0/8, 10/8, 127/8, 169.254/16, 172.16/12, 192.168/16, 224/4 (multicast),
 *     255.255.255.255. IPv6: ::1, fe80::/10, fc00::/7, ff00::/8, and the camera's own global prefixes (its
 *     addresses in /proc/net/if_inet6, with their prefix length), so LAN hosts on a public IPv6 address get replies
 *   TCP to anything else: reject with a TCP reset (connect() fails at once)
 *   anything else: reject with ICMP "administratively prohibited" (a send fails at once, also on UDP)
 * When off, the tables are the stock ones: no rules, every chain accepts.
 *
 * The config file is the single source of truth. It is read exactly as Home Assistant and the web app read it:
 * key=value lines, the last "enabled" line wins, and the switch is on unless that value is exactly "0" (a missing
 * key, an empty file or a missing file mean on; the boot step writes enabled=0 when the file is missing, so the
 * default is off). Every 2 s one reconcile() reads the file and the camera's IPv6 prefixes, reads the kernel's two
 * tables and, where a table is not the one wanted, replaces it. Nothing is remembered between rounds. On SIGTERM it
 * puts the stock tables back, then exits. Log of the changes: /var/run/local-only.log
 *
 * It only ever writes one of two tables: the stock one, or the one above, which rejects nothing local. So whatever
 * happens to it (killed, crashed, a failed write), the local network stays reachable; a reboot clears the tables.
 *
 * Freestanding like the other add-ons (../shared/minilibc.c says why): musl's headers, no C library.
 */
#include <fcntl.h>
#include <stddef.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <linux/netfilter.h>
#include <linux/netfilter_ipv4/ip_tables.h>
#include <linux/netfilter_ipv4/ipt_REJECT.h>
#include <linux/netfilter_ipv6/ip6_tables.h>
#include <linux/netfilter_ipv6/ip6t_REJECT.h>

#ifndef CONF
#define CONF "/app/userdata/local-only.conf"
#endif
#define LOG "/var/run/local-only.log"
#define TCP 6

typedef unsigned char u8;
typedef unsigned int u32;

/* ---- the two families: the same table code, with each one's entry header and socket options ----------------- */
struct fam {
	const char *name;
	int af, level, set, info, entries;
	size_t esize;                            /* sizeof(struct ipt_entry) or sizeof(struct ip6t_entry) */
	size_t o_target, o_next, o_comefrom, o_counters; /* where the common fields are in that entry */
	int tcp_reset, reject_other;             /* REJECT's "with" values */
};
#define FAM(n, af, lvl, P, E, rst, oth)                                                                                \
	{n, af, lvl, P##_SO_SET_REPLACE, P##_SO_GET_INFO, P##_SO_GET_ENTRIES, sizeof(struct E),                        \
	 offsetof(struct E, target_offset), offsetof(struct E, next_offset), offsetof(struct E, comefrom),             \
	 offsetof(struct E, counters), rst, oth}
static const struct fam V4 = FAM("ipv4", AF_INET, 0 /* SOL_IP */, IPT, ipt_entry, IPT_TCP_RESET,
				 IPT_ICMP_ADMIN_PROHIBITED);
static const struct fam V6 = FAM("ipv6", AF_INET6, 41 /* SOL_IPV6 */, IP6T, ip6t_entry, IP6T_TCP_RESET,
				 IP6T_ICMP6_ADM_PROHIBITED);

/* ipt_replace and ip6t_replace, ipt_getinfo and ip6t_getinfo, ipt_get_entries and ip6t_get_entries have the same
 * layout (they differ only in the entry type of their last field) */
_Static_assert(sizeof(struct ipt_replace) == sizeof(struct ip6t_replace), "replace");
_Static_assert(sizeof(struct ipt_getinfo) == sizeof(struct ip6t_getinfo), "getinfo");
_Static_assert(sizeof(struct ipt_get_entries) == sizeof(struct ip6t_get_entries), "get_entries");

#define HOOKS (1 << NF_INET_LOCAL_IN | 1 << NF_INET_FORWARD | 1 << NF_INET_LOCAL_OUT) /* the filter table's chains */
#define MAXSIZE 8192    /* bytes of entries: the local-only table is about 2.5 KB (IPv4) and 3.5 KB (IPv6) */
#define MAXENTRIES 256  /* entries of the table being replaced (counters are copied out for each) */

struct table {
	u8 e[MAXSIZE];
	size_t size;
	unsigned n, hook[NF_INET_NUMHOOKS], under[NF_INET_NUMHOOKS];
};

static void scpy(char *d, const char *s) { memcpy(d, s, strlen(s) + 1); } /* minilibc has no strcpy */

/* ---- building a table ---------------------------------------------------------------------------------------- */
struct rule {
	const u8 *addr; /* network address (4 or 16 bytes), NULL = any */
	int bits;       /* prefix length */
	const char *oif; /* output interface, or NULL */
	int proto;      /* 0 = any */
	int target;     /* ACCEPT, REJECT or ERROR */
	int with;       /* REJECT's type */
};
enum { ACCEPT, REJECT, ERROR };

static void mask(u8 *m, int bits, int len)
{
	for (int i = 0; i < len; i++, bits -= 8)
		m[i] = bits >= 8 ? 0xff : bits > 0 ? (u8)(0xff << (8 - bits)) : 0;
}

static void add(const struct fam *f, struct table *t, const struct rule *r)
{
	u8 *e = t->e + t->size;
	memset(e, 0, f->esize);
	if (f == &V4) {
		struct ipt_ip *ip = &((struct ipt_entry *)e)->ip;
		if (r->addr) memcpy(&ip->dst, r->addr, 4), mask((u8 *)&ip->dmsk, r->bits, 4);
		if (r->oif) scpy(ip->outiface, r->oif), memset(ip->outiface_mask, 0xff, strlen(r->oif) + 1);
		ip->proto = (unsigned short)r->proto;
	} else {
		struct ip6t_ip6 *ip = &((struct ip6t_entry *)e)->ipv6;
		if (r->addr) memcpy(&ip->dst, r->addr, 16), mask((u8 *)&ip->dmsk, r->bits, 16);
		if (r->oif) scpy(ip->outiface, r->oif), memset(ip->outiface_mask, 0xff, strlen(r->oif) + 1);
		ip->proto = (unsigned short)r->proto;
		if (r->proto) ip->flags = IP6T_F_PROTO;
	}
	struct xt_entry_target *tg = (struct xt_entry_target *)(e + f->esize);
	size_t ts;
	if (r->target == ACCEPT) {
		ts = XT_ALIGN(sizeof(struct xt_standard_target));
		memset(tg, 0, ts);
		((struct xt_standard_target *)tg)->verdict = -NF_ACCEPT - 1; /* name "": the standard target */
	} else if (r->target == REJECT) {
		ts = XT_ALIGN(sizeof(struct xt_entry_target) + sizeof(u32));
		memset(tg, 0, ts);
		scpy(tg->u.user.name, "REJECT");
		*(u32 *)tg->data = (u32)r->with; /* ipt_reject_info and ip6t_reject_info: one 32-bit "with" */
	} else {
		ts = XT_ALIGN(sizeof(struct xt_error_target));
		memset(tg, 0, ts);
		scpy(tg->u.user.name, XT_ERROR_TARGET);
		scpy(((struct xt_error_target *)tg)->errorname, XT_ERROR_TARGET);
	}
	tg->u.user.target_size = (unsigned short)ts;
	*(unsigned short *)(e + f->o_target) = (unsigned short)f->esize;
	*(unsigned short *)(e + f->o_next) = (unsigned short)(f->esize + ts);
	t->size += f->esize + ts;
	t->n++;
}

static const u8 a0[16], a10[] = {10, 0, 0, 0}, a127[] = {127, 0, 0, 0}, a169[] = {169, 254, 0, 0},
		  a172[] = {172, 16, 0, 0}, a192[] = {192, 168, 0, 0}, a224[] = {224, 0, 0, 0},
		  abc[] = {255, 255, 255, 255}, l6[16] = {[15] = 1}, fe80[16] = {0xfe, 0x80}, fc00[16] = {0xfc},
		  ff00[16] = {0xff};
static const struct rule local4[] = {{a0, 8}, {a10, 8}, {a127, 8}, {a169, 16}, {a172, 12}, {a192, 16}, {a224, 4},
				     {abc, 32}, {0}};
static const struct rule local6[] = {{l6, 128}, {fe80, 10}, {fc00, 7}, {ff00, 8}, {0}};

/* the camera's own global IPv6 prefixes (scope 0 in /proc/net/if_inet6, not on lo), as rules; read again on every
 * build, so a new prefix is allowed within 2 s */
#define MAXPREFIX 8
static u8 prefix[MAXPREFIX][16];
static struct rule own6[MAXPREFIX + 1];

static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

static void own_prefixes(void)
{
	static char b[2048];
	int n = 0, fd = open("/proc/net/if_inet6", O_RDONLY), r;
	memset(own6, 0, sizeof own6);
	if (fd < 0) return;
	while (n < (int)sizeof b - 1 && (r = (int)read(fd, b + n, sizeof b - 1 - n)) > 0) n += r;
	close(fd);
	b[n] = 0;
	int k = 0;
	/* a line: 32 hex digits of address, ifindex, prefix length, scope, flags (hex), interface name */
	for (char *l = b; *l && k < MAXPREFIX; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : l + strlen(l)) {
		u8 a[16];
		int ok = 1;
		for (int i = 0; i < 16 && ok; i++) {
			int h = hexval(l[2 * i]), lo = hexval(l[2 * i + 1]);
			if (h < 0 || lo < 0) ok = 0;
			else a[i] = (u8)(h << 4 | lo);
		}
		unsigned v[4] = {0}; /* ifindex, prefix length, scope, flags */
		char *p = l + 32, name[16] = "";
		for (int f = 0; f < 4 && ok; f++) {
			while (*p == ' ') p++;
			if (hexval(*p) < 0) ok = 0;
			while (hexval(*p) >= 0) v[f] = v[f] * 16 + (unsigned)hexval(*p++);
		}
		while (*p == ' ') p++;
		for (int i = 0; i < 15 && p[i] && p[i] != '\n' && p[i] != ' '; i++) name[i] = p[i], name[i + 1] = 0;
		if (!ok || v[2] != 0 || v[1] < 1 || v[1] > 128 || !strcmp(name, "lo")) continue;
		u8 m[16];
		mask(m, (int)v[1], 16);
		for (int i = 0; i < 16; i++) a[i] &= m[i];
		int dup = 0;
		for (int j = 0; j < k; j++)
			if (own6[j].bits == (int)v[1] && !memcmp(prefix[j], a, 16)) dup = 1;
		if (dup) continue;
		memcpy(prefix[k], a, 16);
		own6[k].addr = prefix[k], own6[k].bits = (int)v[1];
		k++;
	}
}

/* the filter table: stock (on = 0) or local-only (on = 1) */
static void build(const struct fam *f, int on, struct table *t)
{
	const struct rule policy = {0}; /* any packet: accept */
	memset(t, 0, sizeof *t);
	t->hook[NF_INET_LOCAL_IN] = t->under[NF_INET_LOCAL_IN] = (unsigned)t->size;
	add(f, t, &policy);
	t->hook[NF_INET_FORWARD] = t->under[NF_INET_FORWARD] = (unsigned)t->size;
	add(f, t, &policy);
	t->hook[NF_INET_LOCAL_OUT] = (unsigned)t->size;
	if (on) {
		struct rule lo = {.oif = "lo"};
		add(f, t, &lo);
		for (const struct rule *l = f == &V4 ? local4 : local6; l->addr; l++)
			add(f, t, l);
		if (f == &V6) {
			own_prefixes();
			for (const struct rule *l = own6; l->addr; l++)
				add(f, t, l);
		}
		struct rule tcp = {.proto = TCP, .target = REJECT, .with = f->tcp_reset};
		struct rule other = {.target = REJECT, .with = f->reject_other};
		add(f, t, &tcp);
		add(f, t, &other);
	}
	t->under[NF_INET_LOCAL_OUT] = (unsigned)t->size;
	add(f, t, &policy);
	struct rule end = {.target = ERROR};
	add(f, t, &end);
}

/* ---- the kernel's table --------------------------------------------------------------------------------------- */
static int sock(const struct fam *f)
{
	return socket(f->af, SOCK_RAW, 255 /* IPPROTO_RAW */);
}

/* reads the kernel's table; 0 = ok */
static int fetch(const struct fam *f, int s, struct table *t)
{
	struct ipt_getinfo gi;
	socklen_t l = sizeof gi;
	memset(&gi, 0, sizeof gi);
	scpy(gi.name, "filter");
	if (getsockopt(s, f->level, f->info, &gi, &l) < 0) return -1;
	memset(t, 0, sizeof *t);
	t->n = gi.num_entries;
	t->size = gi.size;
	memcpy(t->hook, gi.hook_entry, sizeof t->hook);
	memcpy(t->under, gi.underflow, sizeof t->under);
	if (gi.size > MAXSIZE) return 0; /* bigger than anything this writes: not ours; t->size tells */
	static u8 buf[sizeof(struct ipt_get_entries) + MAXSIZE];
	struct ipt_get_entries *ge = (struct ipt_get_entries *)buf;
	memset(ge, 0, sizeof *ge);
	scpy(ge->name, "filter");
	ge->size = gi.size;
	l = sizeof *ge + gi.size;
	if (getsockopt(s, f->level, f->entries, ge, &l) < 0) return -1;
	memcpy(t->e, buf + sizeof *ge, gi.size);
	return 0;
}

/* what the kernel adds to a table it hands back: counters, the chains each entry is reached from, and leftover bytes
 * after the target's name. Cleared, so a table can be compared with one built here. With packets: the packets of the
 * REJECT entries. */
static unsigned long long normalize(const struct fam *f, struct table *t)
{
	unsigned long long rejected = 0;
	for (size_t o = 0; o + f->esize <= t->size;) {
		u8 *e = t->e + o;
		unsigned short to = *(unsigned short *)(e + f->o_target), next = *(unsigned short *)(e + f->o_next);
		if (next < f->esize || to < f->esize || o + next > t->size) break;
		struct xt_counters *c = (struct xt_counters *)(e + f->o_counters);
		struct xt_entry_target *tg = (struct xt_entry_target *)(e + to);
		if (!strcmp(tg->u.user.name, "REJECT")) rejected += c->pcnt;
		memset(c, 0, sizeof *c);
		*(unsigned *)(e + f->o_comefrom) = 0;
		size_t nl = strlen(tg->u.user.name);
		memset(tg->u.user.name + nl, 0, sizeof tg->u.user.name - nl);
		o += next;
	}
	return rejected;
}

static int same(const struct table *a, const struct table *b)
{
	if (a->n != b->n || a->size != b->size) return 0;
	for (int h = 0; h < NF_INET_NUMHOOKS; h++)
		if ((HOOKS >> h & 1) && (a->hook[h] != b->hook[h] || a->under[h] != b->under[h])) return 0;
	return !memcmp(a->e, b->e, a->size);
}

/* replaces the kernel's table (which has `old` entries) with t; 0 = ok */
static int replace(const struct fam *f, int s, const struct table *t, unsigned old)
{
	static struct xt_counters counters[MAXENTRIES];
	static u8 buf[sizeof(struct ipt_replace) + MAXSIZE];
	if (old > MAXENTRIES) return -1;
	struct ipt_replace *r = (struct ipt_replace *)buf;
	memset(r, 0, sizeof *r);
	scpy(r->name, "filter");
	r->valid_hooks = HOOKS;
	r->num_entries = t->n;
	r->size = (unsigned)t->size;
	memcpy(r->hook_entry, t->hook, sizeof r->hook_entry);
	memcpy(r->underflow, t->under, sizeof r->underflow);
	r->num_counters = old;
	r->counters = counters;
	memcpy(buf + sizeof *r, t->e, t->size);
	return setsockopt(s, f->level, f->set, buf, (socklen_t)(sizeof *r + t->size));
}

/* ---- the log: one line per change, in RAM ---------------------------------------------------------------------- */
static void note(const char *what, const char *fam, const char *how)
{
	static char last[2][64];
	char line[64];
	snprintf(line, sizeof line, "%s %s %s", fam, what, how);
	int i = fam[3] == '6';
	if (!strcmp(last[i], line)) return; /* the same as last time (a failure that repeats every 2 s): once */
	scpy(last[i], line);
	int fd = open(LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
	if (fd < 0) return;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	char b[96];
	int n = snprintf(b, sizeof b, "%lu s: %s\n", (unsigned long)ts.tv_sec, line);
	write(fd, b, (size_t)n);
	close(fd);
}

/* makes the kernel's table of family f the one wanted (on or stock) */
static void apply(const struct fam *f, int on)
{
	static struct table want, have;
	int s = sock(f);
	if (s < 0) { note("error", f->name, "no socket"); return; }
	build(f, on, &want);
	if (fetch(f, s, &have) < 0) note("error", f->name, "cannot read the filter table");
	else {
		normalize(f, &have);
		if (same(&want, &have)) note("is", f->name, on ? "on" : "off");
		else if (replace(f, s, &want, have.n) < 0) note("error", f->name, "the kernel refused the table");
		else note("is", f->name, on ? "on" : "off");
	}
	close(s);
}

/* the switch, read as Home Assistant's is_enabled() and the web app read it: key=value lines, the last "enabled"
 * line wins, on unless its value is exactly "0". A missing key, an empty file or a missing file: on. */
static int wanted(const char *conf)
{
	static char b[2048];
	int fd = open(conf, O_RDONLY), n = 0, r;
	if (fd < 0) return 1;
	while (n < (int)sizeof b - 1 && (r = (int)read(fd, b + n, sizeof b - 1 - n)) > 0) n += r;
	close(fd);
	b[n] = 0;
	int on = 1;
	for (char *l = b; *l;) {
		size_t len = strcspn(l, "\r\n"); /* Python's splitlines() also ends a line at \r */
		if (len >= 8 && !strncmp(l, "enabled=", 8)) on = !(len == 9 && l[8] == '0');
		l += len;
		while (*l == '\r' || *l == '\n') l++;
	}
	return on;
}

static void status(const struct fam *f)
{
	static struct table want, have;
	int s = sock(f);
	if (s < 0 || fetch(f, s, &have) < 0) {
		printf("%s: cannot read the filter table\n", f->name);
		if (s >= 0) close(s);
		return;
	}
	close(s);
	unsigned long long rej = normalize(f, &have);
	build(f, 1, &want);
	if (same(&want, &have)) {
		printf("%s: on, %u packets rejected\n", f->name, (unsigned)rej);
		return;
	}
	build(f, 0, &want);
	printf("%s: %s (%u entries)\n", f->name, same(&want, &have) ? "off" : "other rules", have.n);
}

static volatile sig_atomic_t stop;
static void on_term(int sig)
{
	(void)sig;
	stop = 1;
}

int main(int argc, char **argv)
{
	const char *arg = argc > 1 ? argv[1] : CONF;
	if (!strcmp(arg, "status")) {
		status(&V4);
		status(&V6);
		return 0;
	}
	if (!strcmp(arg, "off")) {
		apply(&V4, 0);
		apply(&V6, 0);
		return 0;
	}
	long limit = argc > 2 ? (long)strtoul(argv[2], 0, 10) : 0; /* seconds; 0 = for good */
	struct timespec t0, t;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	signal(SIGTERM, on_term);
	signal(SIGINT, on_term);
	while (!stop) { /* the first round at once: at boot this runs before the Wi-Fi is up */
		int on = wanted(arg);
		apply(&V4, on);
		apply(&V6, on);
		for (int i = 0; i < 20 && !stop; i++)
			usleep(100000);
		clock_gettime(CLOCK_MONOTONIC, &t);
		if (limit && t.tv_sec - t0.tv_sec >= limit) {
			note("time limit", "ipv4", "reached");
			stop = 1;
		}
	}
	apply(&V4, 0);
	apply(&V6, 0);
	return 0;
}
