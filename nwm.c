#include <u.h>
#include <libc.h>
#include <draw.h>
#include <keyboard.h>
#include <mouse.h>
#include <thread.h>

enum {
	MShift   = 1<<0,
	MControl = 1<<1,
	MMeta    = 1<<2,
	MSuper   = 1<<5,  // Mod4 в Plan 9
	Mmod4    = 1<<0,
	Mctl     = 1<<1,
	Mshift   = 1<<2,
	CTRL_1   = 0x11,
	CTRL_2   = 0x12,
};

enum {
	/*KF      = 0xF000,*/
	/*Spec    = 0xF800,*/
	Kmeta   = KF|0x15,  // Код Alt
	/*Kshift  = KF|0x16,  // Код клавиши Shift*/
	/*Kctl    = KF|0x17,  // Код Control*/
	Ksuper  = Spec|0x68, // Код Super/Win
	/*Kmod4=	Spec|0x68,*/
};

enum {
	MAXDESKTOPS = 9,
	STATUSHEIGHT = 20,
	ICONSIZE = 16,
	Maxtoken = 16,
	PADDING = 4,
};

typedef struct {
	Rune r;
	int mod;
} Key;

static struct {
	Channel *kbdc;
	Channel *keyc;
	int mods;
} keyboard;

typedef struct Window Window;
struct Window {
	int fd;
	Rectangle rect;
	int desktop;
	Window* next;
};

typedef struct {
	Window* windows;
	int num;
} Desktop;

typedef struct NotifyMsg NotifyMsg;
struct NotifyMsg {
	char text[256];
	uvlong timeout;
};

typedef struct KeyEvent KeyEvent;
struct KeyEvent {
	Rune r;
	int mod;
};

/* function declarations */
static void drawstatus(void);
static char* execstatus(void);
static void loadwallpaper(void);
static void switchdesk(int);
/*static void tilewindows(int);*/

/* variables */
/*static Channel *kbdchan;*/
static Keyboardctl *kbdctl;
/*static int mod = 0;*/
static Mousectl *mousectl;
static Channel *notifychan;
static Desktop desks[MAXDESKTOPS];
static int currentdesk = 0;
static Image *statusbg = nil;
static Image *accentcol = nil;
static Image *greenbg = nil;
static Image *wallpaper = nil;
static char *wallpaperpath = nil;
static char *statuscmd = nil;
static Rectangle iconrects[MAXDESKTOPS];
static char notification[256];
static uvlong notification_ts;
static char *notifypath = "/dev/dwm_notify";

void
drawnotification(void)
{
	if(notification[0] == 0 || nsec() > notification_ts){
		notification[0] = 0;
		return;
	}

	Image* bg = allocimage(display, Rect(0,0,1,1), RGBA32, 1, 0x88888888);
	Rectangle r = Rect(10, STATUSHEIGHT + 10,
			   stringwidth(font, notification) + 20,
			   STATUSHEIGHT + 10 + font->height + 10);

	draw(screen, r, bg, nil, ZP);
	border(screen, r, 1, display->black, ZP);
	string(screen, addpt(r.min, Pt(10, 5)),
	       display->black, ZP, font, notification);
	freeimage(bg);
}

void
drawworkspacebg(void)
{
	if(desks[currentdesk].num > 0)
		return;

	Rectangle ws = Rect(0, STATUSHEIGHT,
			    screen->r.max.x, screen->r.max.y);

	if(wallpaper != nil){
		Image *scaled = allocimage(display, ws, RGB24, 0, DNofill);
		draw(scaled, scaled->r, wallpaper, nil, wallpaper->r.min);
		draw(screen, ws, scaled, nil, scaled->r.min);
		freeimage(scaled);
	} else {
		draw(screen, ws, greenbg, nil, ZP);
	}
}

void
drawstatus(void)
{
	char *rightstatus = execstatus();
	Point p = Pt(PADDING, 2);
	Font *f = font;

	// Создаём кастомные цвета
	Image *activefg = allocimage(display, Rect(0,0,1,1), RGB24, 1, 0xFFFFFFFF); // Белый
	Image *inactivefg = allocimage(display, Rect(0,0,1,1), RGB24, 1, 0x888888FF); // Серый
	Image *activebg = accentcol; // Оранжевый (уже инициализирован)
	Image *inactivebg = statusbg; // Чёрный (уже инициализирован)

	// Очищаем весь статусбар чёрным
	draw(screen, screen->r, inactivebg, nil, ZP);

	// Рисуем иконки рабочих столов
	for(int i = 0; i < MAXDESKTOPS; i++){
		Rectangle r = Rect(p.x, p.y, p.x+ICONSIZE, p.y+ICONSIZE);
		iconrects[i] = r;

		if(i == currentdesk){
			// Активный стол - оранжевый фон + белый текст
			draw(screen, r, activebg, nil, ZP);
			char num[2] = { '1'+i, 0 };
			Point tp = addpt(r.min, Pt(ICONSIZE/2-4, ICONSIZE/2-6));
			string(screen, tp, activefg, ZP, f, num);
		} else {
			// Неактивный стол - чёрный фон + серый текст
			draw(screen, r, inactivebg, nil, ZP);
			char num[2] = { '1'+i, 0 };
			Point tp = addpt(r.min, Pt(ICONSIZE/2-4, ICONSIZE/2-6));
			string(screen, tp, inactivefg, ZP, f, num);
		}

		p.x += ICONSIZE + PADDING;
	}

	// Правая часть статусбара (оранжевый фон + белый текст)
	int statuswidth = stringwidth(f, rightstatus) + 20;
	Rectangle statusr = Rect(
		screen->r.max.x - statuswidth,
		p.y,
		screen->r.max.x,
		p.y + ICONSIZE
		);

	draw(screen, statusr, activebg, nil, ZP);
	Point rp = Pt(statusr.min.x + 10, p.y + 2);
	string(screen, rp, activefg, ZP, f, rightstatus);

	// Фон рабочей области
	drawworkspacebg();

	// Уведомления
	drawnotification();

	flushimage(display, 1);

	// Освобождаем временные изображения
	freeimage(activefg);
	freeimage(inactivefg);
}

char*
execstatus(void)
{
	static char buf[512];
	int fd[2];

	if(!statuscmd) return "nwm";

	pipe(fd);
	/*if(rfork(RFPROC|RFNOWAIT|RFNAMEG|RFENVG|RFCFDG|RFREND) == 0){*/
	if(rfork(RFPROC|RFNOWAIT|RFNAMEG|RFENVG|RFCFDG) == 0){
		close(fd[0]);
		dup(fd[1], 1);
		execl("/bin/rc", "rc", "-c", statuscmd, nil);
	}
	close(fd[1]);
	read(fd[0], buf, sizeof(buf)-1);
	buf[sizeof(buf)-1] = 0;
	return buf;
}

static void
keyboardthread(void *arg)
{
	Keyboardctl *kbd = arg;
	Rune r;
	Key k;
	char ch[128];

	while(1){
		/* Получаем Rune из канала клавиатуры */
		if(recv(kbd->c, &r) < 0){
			fprint(2, "keyboard recv error: %r\n");
			break;
			/*if (buf[0] == Kmod4 && buf[1] == 'j') {
			// switch focus*/
		}

		runetochar(ch, &r);

		keyboard.mods = 0;
		if(utfrune(ch, Kmod4) != nil)
			fprint(2, "keyboard super\n");
		if(utfrune(ch, Kctl) != nil)
			fprint(2, "keyboard ctrl\n");
		if(utfrune(ch, Kshift) != nil)
			fprint(2, "keyboard shift\n");

		k.r = r;
		k.mod = keyboard.mods;

		fprint(2, "key: %p\n", r);

		switch(r){
		case Kshift:
			fprint(2, "key: shift\n");
			keyboard.mods ^= MShift;
			break;
		case Kctl:
			fprint(2, "key: ctrl\n");
			keyboard.mods ^= MControl;
			break;
		case Kalt:
			fprint(2, "key: meta\n");
			keyboard.mods ^= MMeta;
			break;
		case Ksuper:
			fprint(2, "key: suoer\n");
			keyboard.mods ^= MSuper;
			break;
		default:
			fprint(2, "key: other\n");
			sendp(keyboard.keyc, &k);
		}
	}
}

static void
keyboardhandler(void*)
{
	Key k;

	while(recv(keyboard.keyc, &k) == 1){
		fprint(2, "keyh: key: %d\n", k.r);
		if(k.mod & MControl){
			switch(k.r){
			case '1': case '2': case '3': case '4': case '5':
			case '6': case '7': case '8': case '9':
				switchdesk(k.r - '1');
				break;
			}
		}
	}
}

void
loadwallpaper(void)
{
	if(wallpaperpath == nil)
		return;

	int fd = open(wallpaperpath, OREAD);
	if(fd < 0){
		fprint(2, "failed to open wallpaper: %r\n");
		return;
	}

	wallpaper = readimage(display, fd, 0);
	close(fd);
}

void
mousehandler(void* arg)
{
	Mouse m;
	while(recv(mousectl->c, &m)){
		if(m.buttons & 1){
			// Left button
			for(int i = 0; i < MAXDESKTOPS; i++){
				if(ptinrect(m.xy, iconrects[i])){
					switchdesk(i);
					break;
				}
			}
		}
	}
}

/*Window*
newwindow(void)
{
	Window *w = malloc(sizeof(Window));
	w->fd = open("/dev/window", OWRITE);
	// todo: setup rect (split screen)
	w->rect = Rect(0, 0, 400, 300);
	w->title = "nwm";
	w->next = windows;
	windows = w;
	return w;
	}*/

void
notifyhandler(void* arg)
{
	NotifyMsg msg;
	uvlong now;

	while(1){
		now = nsec();
		if(recv(notifychan, &msg) == -1)
			continue;

		strncpy(notification, msg.text, sizeof(notification));
		notification_ts = msg.timeout;
		drawstatus();
	}
}

void
notifyfs(void* arg)
{
	int fd, cfd;
	char path[128];

	snprint(path, sizeof(path), "%sctl", notifypath);
	fd = create(path, OREAD|OCEXEC, 0666);
	if(fd < 0) {
		fprint(2, "notifyfs: can't create ctl: %r\n");
		/*threadexitsall("notifyfs");*/
		close(fd);
	}

	while(1){
		cfd = await(notifypath, OREAD);
		if(cfd < 0) continue;

		NotifyMsg msg;
		int n = read(cfd, msg.text, sizeof(msg.text)-1);
		if(n > 0){
			msg.text[n] = 0;
			msg.timeout = nsec() + 10*1000000000LL;
			send(notifychan, &msg);
		}
		close(cfd);
	}
}

void
switchdesk(int newdesk)
{
	if(newdesk < 0 || newdesk >= MAXDESKTOPS)
		return;

	for(Window *w = desks[currentdesk].windows; w; w = w->next)
		write(w->fd, "hide", 4);

	currentdesk = newdesk;

	for(Window *w = desks[currentdesk].windows; w; w = w->next)
		write(w->fd, "show", 4);

	drawstatus();
	fprint(2, "switchdesk %d\n", newdesk);
}

/*void
notifyfs(void* arg)
{
	int fd, cfd;
	char data[256];

	if(access(notifypath, AEXIST) == 0)
		remove(notifypath);
	if(syspipe() < 0)
		sysfatal("pipe: %r");
	bind("/pipe", notifypath, MREPL);

	for(;;){
		cfd = open(notifypath, OREAD);
		if(cfd < 0) continue;

		int n = read(cfd, data, sizeof(data)-1);
		if(n > 0){
			data[n] = 0;
			strncpy(notification, data, sizeof(notification));
			notification_ts = nsec() + 10*1000000000LL;
		}
		close(cfd);
	}
}

void
notifyfs(void* arg)
{
	int fd, cfd;
	char data[256];

	if(access(notifypath, AEXIST) == 0)
		remove(notifypath);

	fd = create(notifypath, OREAD, 0666);
	if(fd < 0)
		sysfatal("create: %r");

	if(mount(fd, -1, "/dev", MBEFORE, "dwm", 'M') < 0)
		sysfatal("mount: %r");


	for(;;){
		cfd = open(notifypath, OREAD);
		if(cfd < 0) continue;

		int n = read(cfd, data, sizeof(data)-1);
		if(n > 0){
			data[n] = 0;
			strncpy(notification, data, sizeof(notification));
			notification_ts = nsec() + 10*1000000000LL;
		}
		close(cfd);
	}
	}*/

/*void
nnotifyfs(void* arg)
{
	int fd, cfd;
	char data[256];

	if(access(notifypath, AEXIST) == 0)
		remove(notifypath);
	if(syspipe() < 0)
		sysfatal("pipe: %r");
	bind("/pipe", notifypath, MREPL);

	for(;;){
		cfd = open(notifypath, OREAD);
		if(cfd < 0) continue;

		int n = read(cfd, data, sizeof(data)-1);
		if(n > 0){
			data[n] = 0;
			strncpy(notification, data, sizeof(notification));
			notification_ts = nsec() + 10*1000000000LL;
		}
		close(cfd);
	}
	}*/

/*void
tilewindows(int desk)
{
	int n = desks[desk].num;
	if(n == 0) return;

	int masterwidth = screen->r.max.x * 2/3;
	int x = 0;

	Window* w = desks[desk].windows;
	w->rect = Rect(0, STATUSHEIGHT, masterwidth, screen->r.max.y);
	fprint(w->fd, "rect %d %d %d %d",
	       w->rect.min.x, w->rect.min.y,
	       w->rect.max.x, w->rect.max.y);

	x = masterwidth;
	int slavewidth = (screen->r.max.x - masterwidth) / (n-1);
	for(w = w->next; w; w = w->next) {
		w->rect = Rect(x, STATUSHEIGHT, x + slavewidth, screen->r.max.y);
		fprint(w->fd, "rect %d %d %d %d",
		       w->rect.min.x, w->rect.min.y,
		       w->rect.max.x, w->rect.max.y);
		x += slavewidth;
	}
}*/

static void
usage(void)
{
	fprint(2, "usage: %s\n", argv0);
	threadexitsall("usage");
}

void
threadmain(int argc, char* argv[])
{
	ARGBEGIN{
		case 'c':
			statuscmd = EARGF(usage());
			break;
			case 'w':
				wallpaperpath = EARGF(usage());
				break;
	}ARGEND

	if(initdraw(nil, nil, "dwm") < 0){
		fprint(2, "dwm: can't open display: %r\n");
		threadexitsall("initdraw");
	}

	/*statusbg = allocimage(display, Rect(0,0,1,1), RGB24, 1, 0xCCCCCCFF);
	accentcol = allocimage(display, Rect(0,0,1,1), RGB24, 1, 0x0055FFFF);
	greenbg = allocimage(display, Rect(0,0,1,1), RGB24, 1, 0x00FF00FF);*/
	statusbg = allocimage(display, Rect(0,0,1,1), RGB24, 1, 0x000000FF);
	accentcol = allocimage(display, Rect(0,0,1,1), RGB24, 1, 0xFFA500FF);
	greenbg = allocimage(display, Rect(0,0,1,1), RGB24, 1, 0x000000FF);

	loadwallpaper();
	drawstatus();

	keyboard.mods = 0;
	kbdctl = initkeyboard(nil);
	if(kbdctl == nil)
		sysfatal("initkeyboard failed");
	keyboard.keyc = chancreate(sizeof(Key), 0);
	keyboard.mods = 0;
	proccreate(keyboardthread, kbdctl, 8*1024);
	proccreate(keyboardhandler, nil, 4096);

	mousectl = initmouse(nil, screen);
	if(mousectl == nil)
		sysfatal("initmouse failed");
	proccreate(mousehandler, nil, 4096);

	notifychan = chancreate(sizeof(NotifyMsg), 0);

	proccreate(notifyfs, nil, 4096);
	proccreate(notifyhandler, nil, 4096);

	for(;;){
		/*if(access(wallpaperpath, AREAD) == 0)
			loadwallpaper();
			drawstatus();*/
		sleep(5000);
	}
}
