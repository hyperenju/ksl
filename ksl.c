#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/string.h>
#include <linux/tty.h>
#include <linux/uaccess.h>

#include "ksl.h"

#define DEV_NAME "sl"
#define OK 0
#define ERR (-1)
#define SMOKEPTNS 16

struct smoke_state {
	int y, x;
	int ptrn, kind;
};

struct sl_runtime {
	struct smoke_state s[1000];
	int smoke_sum;
};

struct sl_opts {
	bool accident;
	bool logo;
	bool fly;
	bool c51;
};

struct ctx {
	struct tty_struct *tty;
	struct sl_runtime rt;
	struct sl_opts opts;
};

/* open coded version of tty_write_message() */
static void tty_write_message_open(struct tty_struct *tty, const char *msg)
{
	if (tty) {
		mutex_lock(&tty->atomic_write_lock);
		tty_lock(tty);
		if (tty->ops->write && tty->count > 0)
			tty->ops->write(tty, msg, strlen(msg));
		tty_unlock(tty);
		mutex_unlock(&tty->atomic_write_lock);
	}
}

static int my_mvaddstr(struct ctx *ctx, int y, int x, const char *str)
{
	int cols = ctx->tty->winsize.ws_col;
	int rows = ctx->tty->winsize.ws_row;
	char buf[512];
	int start = 0;
	int pos = x;
	int len, visible_len;

	if (cols <= 0)
		cols = 80;
	if (rows <= 0)
		rows = 24;

	if (y < 0 || y >= rows)
		return ERR;

	len = strlen(str);

	if (pos < 0) {
		start = -pos;
		pos = 0;
	}

	if (start >= len)
		return ERR;

	visible_len = len - start;
	if (pos + visible_len > cols)
		visible_len = cols - pos;

	if (visible_len <= 0)
		return ERR;

	snprintf(buf, sizeof(buf), "\033[%d;%dH%.*s", y + 1, pos + 1,
		 visible_len, str + start);
	tty_write_message_open(ctx->tty, buf);
	return OK;
}

static void clear_line_at(struct ctx *ctx, int y)
{
	char buf[64];
	int rows = ctx->tty->winsize.ws_row;

	if (rows <= 0)
		rows = 24;
	if (y < 0 || y >= rows)
		return;

	snprintf(buf, sizeof(buf), "\033[%d;1H\033[K", y + 1);
	tty_write_message_open(ctx->tty, buf);
}

static void add_man(struct ctx *ctx, int y, int x)
{
	static const char *man[2][2] = {
		{ "", "(O)" },
		{ "Help!", "\\O/" },
	};
	int i;

	for (i = 0; i < 2; ++i)
		my_mvaddstr(ctx, y + i, x, man[(LOGOLENGTH + x) / 12 % 2][i]);
}

static void add_smoke(struct ctx *ctx, struct sl_runtime *rt, int y, int x)
{
	static const char *Smoke[2][SMOKEPTNS] = {
		{ "(   )", "(    )", "(    )", "(   )", "(  )", "(  )", "( )",
		  "( )", "()", "()", "O", "O", "O", "O", "O", " " },
		{ "(@@@)", "(@@@@)", "(@@@@)", "(@@@)", "(@@)", "(@@)", "(@)",
		  "(@)", "@@", "@@", "@", "@", "@", "@", "@", " " }
	};

	static const char *Eraser[SMOKEPTNS] = {
		"     ", "      ", "      ", "     ", "    ", "    ",
		"   ",	 "   ",	   "  ",     "  ",    " ",    " ",
		" ",	 " ",	   " ",	     " "
	};

	static const int dy[SMOKEPTNS] = { 2, 1, 1, 1, 0, 0, 0, 0,
					   0, 0, 0, 0, 0, 0, 0, 0 };

	static const int dx[SMOKEPTNS] = { -2, -1, 0, 1, 1, 1, 1, 1,
					   2,  2,  2, 2, 2, 3, 3, 3 };

	int i;

	if (x % 4 != 0)
		return;

	for (i = 0; i < rt->smoke_sum; ++i) {
		my_mvaddstr(ctx, rt->s[i].y, rt->s[i].x, Eraser[rt->s[i].ptrn]);
		rt->s[i].y -= dy[rt->s[i].ptrn];
		rt->s[i].x += dx[rt->s[i].ptrn];
		if (rt->s[i].ptrn < SMOKEPTNS - 1)
			rt->s[i].ptrn++;
		my_mvaddstr(ctx, rt->s[i].y, rt->s[i].x,
			    Smoke[rt->s[i].kind][rt->s[i].ptrn]);
	}

	if (rt->smoke_sum < ARRAY_SIZE(rt->s)) {
		my_mvaddstr(ctx, y, x, Smoke[rt->smoke_sum % 2][0]);
		rt->s[rt->smoke_sum].y = y;
		rt->s[rt->smoke_sum].x = x;
		rt->s[rt->smoke_sum].ptrn = 0;
		rt->s[rt->smoke_sum].kind = rt->smoke_sum % 2;
		rt->smoke_sum++;
	}
}

static int add_sl(struct ctx *ctx, struct sl_runtime *rt, int x)
{
	static const char *sl[LOGOPATTERNS][LOGOHEIGHT + 1] = {
		{ LOGO1, LOGO2, LOGO3, LOGO4, LWHL11, LWHL12, DELLN },
		{ LOGO1, LOGO2, LOGO3, LOGO4, LWHL21, LWHL22, DELLN },
		{ LOGO1, LOGO2, LOGO3, LOGO4, LWHL31, LWHL32, DELLN },
		{ LOGO1, LOGO2, LOGO3, LOGO4, LWHL41, LWHL42, DELLN },
		{ LOGO1, LOGO2, LOGO3, LOGO4, LWHL51, LWHL52, DELLN },
		{ LOGO1, LOGO2, LOGO3, LOGO4, LWHL61, LWHL62, DELLN },
	};

	static const char *coal[LOGOHEIGHT + 1] = { LCOAL1, LCOAL2, LCOAL3,
						    LCOAL4, LCOAL5, LCOAL6,
						    DELLN };

	static const char *car[LOGOHEIGHT + 1] = { LCAR1, LCAR2, LCAR3, LCAR4,
						   LCAR5, LCAR6, DELLN };

	int i, y, py1 = 0, py2 = 0, py3 = 0;
	int cols = ctx->tty->winsize.ws_col;
	int rows = ctx->tty->winsize.ws_row;

	if (cols <= 0)
		cols = 80;
	if (rows <= 0)
		rows = 24;

	if (x < -LOGOLENGTH)
		return ERR;

	y = rows / 2 - 3;

	if (ctx->opts.fly) {
		y = (x / 6) + rows - (cols / 6) - LOGOHEIGHT;
		py1 = 2;
		py2 = 4;
		py3 = 6;
	}

	for (i = 0; i <= LOGOHEIGHT; ++i) {
		clear_line_at(ctx, y + i);
		my_mvaddstr(ctx, y + i, x,
			    sl[(LOGOLENGTH + x) / 3 % LOGOPATTERNS][i]);
		my_mvaddstr(ctx, y + i + py1, x + 21, coal[i]);
		my_mvaddstr(ctx, y + i + py2, x + 42, car[i]);
		my_mvaddstr(ctx, y + i + py3, x + 63, car[i]);
	}

	if (ctx->opts.accident) {
		add_man(ctx, y + 1, x + 14);
		add_man(ctx, y + 1 + py2, x + 45);
		add_man(ctx, y + 1 + py2, x + 53);
		add_man(ctx, y + 1 + py3, x + 66);
		add_man(ctx, y + 1 + py3, x + 74);
	}

	add_smoke(ctx, rt, y - 1, x + LOGOFUNNEL);
	return OK;
}

static int add_D51(struct ctx *ctx, struct sl_runtime *rt, int x)
{
	static const char *d51[D51PATTERNS][D51HEIGHT + 1] = {
		{ D51STR1, D51STR2, D51STR3, D51STR4, D51STR5, D51STR6, D51STR7,
		  D51WHL11, D51WHL12, D51WHL13, D51DEL },
		{ D51STR1, D51STR2, D51STR3, D51STR4, D51STR5, D51STR6, D51STR7,
		  D51WHL21, D51WHL22, D51WHL23, D51DEL },
		{ D51STR1, D51STR2, D51STR3, D51STR4, D51STR5, D51STR6, D51STR7,
		  D51WHL31, D51WHL32, D51WHL33, D51DEL },
		{ D51STR1, D51STR2, D51STR3, D51STR4, D51STR5, D51STR6, D51STR7,
		  D51WHL41, D51WHL42, D51WHL43, D51DEL },
		{ D51STR1, D51STR2, D51STR3, D51STR4, D51STR5, D51STR6, D51STR7,
		  D51WHL51, D51WHL52, D51WHL53, D51DEL },
		{ D51STR1, D51STR2, D51STR3, D51STR4, D51STR5, D51STR6, D51STR7,
		  D51WHL61, D51WHL62, D51WHL63, D51DEL },
	};

	static const char *coal[D51HEIGHT + 1] = { COAL01, COAL02, COAL03,
						   COAL04, COAL05, COAL06,
						   COAL07, COAL08, COAL09,
						   COAL10, COALDEL };

	int y, i, dy = 0;
	int cols = ctx->tty->winsize.ws_col;
	int rows = ctx->tty->winsize.ws_row;

	if (cols <= 0)
		cols = 80;
	if (rows <= 0)
		rows = 24;

	if (x < -D51LENGTH)
		return ERR;

	y = rows / 2 - 5;

	if (ctx->opts.fly) {
		y = (x / 7) + rows - (cols / 7) - D51HEIGHT;
		dy = 1;
	}

	for (i = 0; i <= D51HEIGHT; ++i) {
		clear_line_at(ctx, y + i);
		my_mvaddstr(ctx, y + i, x,
			    d51[(D51LENGTH + x) % D51PATTERNS][i]);
		my_mvaddstr(ctx, y + i + dy, x + 53, coal[i]);
	}

	if (ctx->opts.accident) {
		add_man(ctx, y + 2, x + 43);
		add_man(ctx, y + 2, x + 47);
	}

	add_smoke(ctx, rt, y - 1, x + D51FUNNEL);
	return OK;
}

static int add_C51(struct ctx *ctx, struct sl_runtime *rt, int x)
{
	static const char *c51[C51PATTERNS][C51HEIGHT + 1] = {
		{ C51STR1, C51STR2, C51STR3, C51STR4, C51STR5, C51STR6, C51STR7,
		  C51WH11, C51WH12, C51WH13, C51WH14, C51DEL },
		{ C51STR1, C51STR2, C51STR3, C51STR4, C51STR5, C51STR6, C51STR7,
		  C51WH21, C51WH22, C51WH23, C51WH24, C51DEL },
		{ C51STR1, C51STR2, C51STR3, C51STR4, C51STR5, C51STR6, C51STR7,
		  C51WH31, C51WH32, C51WH33, C51WH34, C51DEL },
		{ C51STR1, C51STR2, C51STR3, C51STR4, C51STR5, C51STR6, C51STR7,
		  C51WH41, C51WH42, C51WH43, C51WH44, C51DEL },
		{ C51STR1, C51STR2, C51STR3, C51STR4, C51STR5, C51STR6, C51STR7,
		  C51WH51, C51WH52, C51WH53, C51WH54, C51DEL },
		{ C51STR1, C51STR2, C51STR3, C51STR4, C51STR5, C51STR6, C51STR7,
		  C51WH61, C51WH62, C51WH63, C51WH64, C51DEL },
	};

	static const char *coal[C51HEIGHT + 1] = { COALDEL, COAL01, COAL02,
						   COAL03,  COAL04, COAL05,
						   COAL06,  COAL07, COAL08,
						   COAL09,  COAL10, COALDEL };

	int y, i, dy = 0;
	int cols = ctx->tty->winsize.ws_col;
	int rows = ctx->tty->winsize.ws_row;

	if (cols <= 0)
		cols = 80;
	if (rows <= 0)
		rows = 24;

	if (x < -C51LENGTH)
		return ERR;

	y = rows / 2 - 5;

	if (ctx->opts.fly) {
		y = (x / 7) + rows - (cols / 7) - C51HEIGHT;
		dy = 1;
	}

	for (i = 0; i <= C51HEIGHT; ++i) {
		clear_line_at(ctx, y + i);
		my_mvaddstr(ctx, y + i, x,
			    c51[(C51LENGTH + x) % C51PATTERNS][i]);
		my_mvaddstr(ctx, y + i + dy, x + 55, coal[i]);
	}

	if (ctx->opts.accident) {
		add_man(ctx, y + 3, x + 45);
		add_man(ctx, y + 3, x + 49);
	}

	add_smoke(ctx, rt, y - 1, x + C51FUNNEL);
	return OK;
}

static void print_sl(struct ctx *ctx)
{
	struct sl_runtime *rt = &ctx->rt;
	int x, cols, rows;
	char buf[64];

	cols = ctx->tty->winsize.ws_col;
	rows = ctx->tty->winsize.ws_row;
	if (cols <= 0)
		cols = 80;
	if (rows <= 0)
		rows = 24;

	tty_write_message_open(ctx->tty, "\033[?25l");

	for (x = cols - 1;; --x) {
		int ret;

		if (ctx->opts.logo)
			ret = add_sl(ctx, rt, x);
		else if (ctx->opts.c51)
			ret = add_C51(ctx, rt, x);
		else
			ret = add_D51(ctx, rt, x);

		if (ret == ERR)
			break;

		msleep(40);
	}

	snprintf(buf, sizeof(buf), "\033[%d;1H\033[?25h", rows);
	tty_write_message_open(ctx->tty, buf);
}

static void parse_opts(struct sl_opts *opts, const char *str)
{
	memset(opts, 0, sizeof(*opts));

	while (*str) {
		switch (*str++) {
		case '-':
		case ' ':
		case '\t':
		case '\n':
			break;
		case 'a':
			opts->accident = true;
			break;
		case 'l':
			opts->logo = true;
			break;
		case 'F':
			opts->fly = true;
			break;
		case 'c':
			opts->c51 = true;
			break;
		default:
			break;
		}
	}
}

#define OPTBUF_LEN 64

static ssize_t sl_write(struct file *f, const char __user *buf, size_t len,
			loff_t *off)
{
	struct tty_struct *tty = get_current_tty();
	char kbuf[OPTBUF_LEN];
	ssize_t ret = len;
	struct ctx *ctx;
	size_t size;

	if (!tty)
		return -ENOTTY;

	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (!ctx) {
		ret = -ENOMEM;
		goto put_tty;
	}

	size = min_t(size_t, len, OPTBUF_LEN - 1);
	if (copy_from_user(kbuf, buf, size)) {
		ret = -EFAULT;
		goto free_ctx;
	}

	kbuf[size] = '\0';
	parse_opts(&ctx->opts, kbuf);

	ctx->tty = tty;

	print_sl(ctx);

free_ctx:
	kfree(ctx);
put_tty:
	tty_kref_put(tty);
	return ret;
}

static const struct file_operations sl_fops = {
	.owner = THIS_MODULE,
	.write = sl_write,
};

static struct miscdevice sl_miscdev = {
	.minor = MISC_DYNAMIC_MINOR,
	.mode = 0666,
	.name = DEV_NAME,
	.fops = &sl_fops,
};

static int __init mod_init(void)
{
	int ret;

	ret = misc_register(&sl_miscdev);
	if (ret) {
		pr_err("unable to register misc device\n");
		return ret;
	}

	return 0;
}

static void __exit mod_exit(void)
{
	misc_deregister(&sl_miscdev);
}

module_init(mod_init);
module_exit(mod_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("SL command, never killed by SIGKILL");
