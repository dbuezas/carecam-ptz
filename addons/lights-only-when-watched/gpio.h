/* The GPIO access of lightsd.c (the same file as in my XM camera repo, icsee-ptz) for the CareCam's Fullhan FH8626.
 * It gives NGPIO, gpio_map(), is_out(), level(), lit(), taken(), take(), give_back(), set_out() and board().
 *
 * Two DesignWare GPIO blocks of 32 pins: GPIO 0-31 at 0xF0300000, 32-63 at 0xF4000000 (/proc/iomem). In each, +0x00
 * is the output value, +0x04 the direction (1 = output), +0x50 the level of the input pins. The output value is kept
 * while the pin is an input, so taking a pin = clearing its direction bit, and giving it back = setting it again:
 * the pin then drives the value apollo last wrote. lightsd remembers which pins it took.
 * apollo writes the pins through /dev/gpiowave8 (gpio_wave.ko -> gpiolib -> these registers), only at a day/night
 * change, so lightsd's writes here do not fight it.
 *
 * The pins come from apollo's own board file, /app/abin/board.cfg: gpio_infrared=25 is the infrared LEDs and
 * gpio_infrared_val=0 the value that turns them off (the value at boot, in daylight); gpio_ircon=18 and
 * gpio_ircoff=60 are the two ends of the IR-cut filter's coil: a 190 ms high pulse on gpio_ircon puts the filter in
 * (day), one on gpio_ircoff takes it out (night). Both idle low.
 */
#define NGPIO 64
#define BOARD_CFG "/app/abin/board.cfg"

static volatile unsigned *blk[2];
static unsigned took[2];
static int on_value = 1; /* the output value that turns the light on: 1 - gpio_infrared_val */

static int gpio_map(int fd)
{
	blk[0] = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0xF0300000);
	blk[1] = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0xF4000000);
	return blk[0] == MAP_FAILED || blk[1] == MAP_FAILED ? -1 : 0;
}
#define B(n) blk[(n) / 32]
#define BIT(n) (1u << (n) % 32)
static int is_out(int n) { return B(n)[1] & BIT(n); }
static int level(int n) { return ((is_out(n) ? B(n)[0] : B(n)[0x50 / 4]) & BIT(n)) != 0; }
static int lit(int n) { return is_out(n) && level(n) == on_value; }
static int taken(int n) { return (took[n / 32] & BIT(n)) != 0; }
static void take(int n) { B(n)[1] &= ~BIT(n); took[n / 32] |= BIT(n); }
static void give_back(int n) { B(n)[1] |= BIT(n); took[n / 32] &= ~BIT(n); }
/* the light pins panel: drive pin n to v (an output, no longer held by lightsd) */
static void set_out(int n, int v)
{
	if (v)
		B(n)[0] |= BIT(n);
	else
		B(n)[0] &= ~BIT(n);
	give_back(n);
}

struct board {
	char pins[8];           /* the lights lightsd keeps off: gpio_infrared ("" if none) */
	int ir, ir_on;          /* the infrared LEDs' pin and the value that turns them on; -1: none */
	int cut_night, cut_day; /* the IR-cut coil's pins (gpio_ircoff, gpio_ircon); -1: none */
};

/* the value of "key=" at the start of a line of board.cfg (the first line too), or NULL */
static const char *cfg_val(const char *buf, const char *key)
{
	size_t l = strlen(key);
	for (const char *p = buf; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : p)
		if (!strncmp(p, key, l))
			return p + l;
	return 0;
}

/* key's number in board.cfg, -1 if it is missing or not a pin */
static int cfg_pin(const char *buf, const char *key)
{
	const char *v = cfg_val(buf, key);
	int n = v ? atoi(v) : -1;
	return n >= 0 && n < NGPIO ? n : -1;
}

/* this board's pins from board.cfg, read again at every call (all -1 if there is no file); sets on_value */
static const struct board *board(void)
{
	static char buf[4096];
	static struct board b;
	b.ir = b.ir_on = b.cut_night = b.cut_day = -1;
	b.pins[0] = 0;
	if (slurp(BOARD_CFG, buf, sizeof buf) <= 0)
		return &b;
	if ((b.ir = cfg_pin(buf, "gpio_infrared=")) >= 0) {
		const char *v = cfg_val(buf, "gpio_infrared_val=");
		on_value = b.ir_on = !v || *v == '0';
		snprintf(b.pins, sizeof b.pins, "%d", b.ir);
	}
	b.cut_night = cfg_pin(buf, "gpio_ircoff=");
	b.cut_day = cfg_pin(buf, "gpio_ircon=");
	if (b.cut_night < 0 || b.cut_day < 0 || b.cut_night == b.cut_day) /* a one-pin IR-cut: not handled */
		b.cut_night = b.cut_day = -1;
	return &b;
}
