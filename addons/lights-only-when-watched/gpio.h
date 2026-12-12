/* The GPIO access of lightsd.c (the same file as in my XM camera repo, icsee-ptz) for the CareCam's Fullhan FH8626.
 * It gives NGPIO, gpio_map(), is_out(), level(), lit(), taken(), take(), give_back() and board_pins().
 *
 * Two DesignWare GPIO blocks of 32 pins: GPIO 0-31 at 0xF0300000, 32-63 at 0xF4000000 (/proc/iomem). In each, +0x00
 * is the output value, +0x04 the direction (1 = output), +0x50 the level of the input pins. The output value is kept
 * while the pin is an input, so taking a pin = clearing its direction bit, and giving it back = setting it again:
 * the pin then drives the value apollo last wrote. lightsd remembers which pins it took.
 *
 * The light pins come from apollo's own board file, /app/abin/board.cfg: gpio_infrared=25 is the infrared LEDs, and
 * gpio_infrared_val=0 the value that turns them off (the value at boot, in daylight).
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

/* gpio_infrared from board.cfg ("" if missing); sets on_value from gpio_infrared_val */
static const char *board_pins(void)
{
	static char buf[4096], pin[8];
	char *v;
	if (slurp(BOARD_CFG, buf, sizeof buf) <= 0 || !(v = strstr(buf, "\ngpio_infrared=")))
		return "";
	v += 15;
	int n = (int)strcspn(v, "\r\n");
	memcpy(pin, v, n < 7 ? n : 7);
	pin[n < 7 ? n : 7] = 0;
	if ((v = strstr(buf, "\ngpio_infrared_val=")))
		on_value = v[19] == '0';
	return pin;
}
