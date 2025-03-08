#include <u.h>
#include <libc.h>
#include <thread.h>
#include <draw.h>
#include <keyboard.h>
#include <mouse.h>

enum {
	MAXDESKTOPS = 9,
	STATUSHEIGHT = 20,
	ICONSIZE = 16,
	PADDING = 4
};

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

/* Global variables */
static Channel *kbdchan;
Keyboardctl *kbdctl;

static Channel* notifychan;
Desktop desks[MAXDESKTOPS];
int currentdesk = 0;
Image *statusbg, *accentcol, *greenbg;
char *statuscmd = nil;
Rectangle iconrects[MAXDESKTOPS];
char notification[256];
uvlong notification_ts;
char* notifypath = "/dev/dwm_notify";
Image *wallpaper = nil;
char *wallpaperpath = nil;

/* Function prototypes */
void drawstatus(void);
void switchdesk(int);
void loadwallpaper(void);
void tilewindows(int);

char*
execstatus(void)
{
	static char buf[512];
	int fd[2];

	if(!statuscmd) return "dwm";

	pipe(fd);
	if(fork() == 0){
		close(fd[0]);
		dup(fd[1], 1);
		execl("/bin/rc", "rc", "-c", statuscmd, nil);
	}
	close(fd[1]);
	read(fd[0], buf, sizeof(buf)-1);
	buf[sizeof(buf)-1] = 0;
	return buf;
}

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

	draw(screen, screen->r, statusbg, nil, ZP);

	for(int i = 0; i < MAXDESKTOPS; i++){
		Rectangle r = Rect(p.x, p.y, p.x+ICONSIZE, p.y+ICONSIZE);
		iconrects[i] = r;

		if(i == currentdesk){
			border(screen, r, 1, accentcol, ZP);
			draw(screen, insetrect(r, 1), statusbg, nil, ZP);
		} else {
			draw(screen, r, statusbg, nil, ZP);
			border(screen, r, 1, display->black, ZP);
		}

		char num[2] = { '1'+i, 0 };
		Point tp = addpt(r.min, Pt(ICONSIZE/2-4, ICONSIZE/2-6));
		string(screen, tp, display->black, ZP, f, num);

		p.x += ICONSIZE + PADDING;
	}

	Point rp = Pt(screen->r.max.x - 50, p.y+2);
	string(screen, rp, display->black, ZP, f, rightstatus);

	drawworkspacebg();
	drawnotification();
	flushimage(display, 1);
}

void
mousehandler(void* arg)
{
	Mouse m;
	int fd = open("/dev/mouse", OREAD);
	while(read(fd, &m, sizeof(m)) == sizeof(m)){
		if(m.buttons == 4){
			for(int i = 0; i < MAXDESKTOPS; i++){
				if(ptinrect(m.xy, iconrects[i])){
					switchdesk(i);
					break;
				}
			}
		}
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
}

void keyboardthread(void* arg) {
	Keyboardctl *kbd = arg;
	Rune r;

	for(;;) {
		if(recv(kbd->c, &r) == 1) {
			fprint(2, "Key pressed: %C\n", r);
			send(kbdchan, &r);
		}
	}
}


void
keyboardhandler(void* arg)
{
	char* buf;

	while((buf = recvp(kbdchan)) != nil){
		if(buf[0] >= '1' && buf[0] <= '9'){
			int desk = buf[0] - '1';
			switchdesk(desk);
		}
		free(buf);
	}
}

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

/* Tile window management (example implementation) */
void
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
}

static void
usage(void)
{
	fprint(2, "usage: %s [-s label]\n", argv0);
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

	statusbg = allocimage(display, Rect(0,0,1,1), RGB24, 1, 0xCCCCCCFF);
	accentcol = allocimage(display, Rect(0,0,1,1), RGB24, 1, 0x0055FFFF);
	greenbg = allocimage(display, Rect(0,0,1,1), RGB24, 1, 0x00FF00FF);

	loadwallpaper();
	drawstatus();

	kbdctl = initkeyboard(nil);
	if(kbdctl == nil)
		sysfatal("initkeyboard failed");
	kbdchan = chancreate(sizeof(Rune), 32);
	proccreate(keyboardthread, kbdctl, 8*1024);

	notifychan = chancreate(sizeof(NotifyMsg), 0);

	/*proccreate(keyboardhandler, nil, 4096);*/
	proccreate(mousehandler, nil, 4096);
	proccreate(notifyfs, nil, 4096);
	proccreate(notifyhandler, nil, 4096);

	for(;;){
		sleep(5000);
		if(access(wallpaperpath, AREAD) == 0)
			loadwallpaper();
		drawstatus();
	}
}
