/* See LICENSE file for copyright and license details.
 *
 * dynamic window manager is designed like any other X client as well. It is
 * driven through handling X events. In contrast to other X clients, a window
 * manager selects for SubstructureRedirectMask on the root window, to receive
 * events about window (dis-)appearance. Only one X connection at a time is
 * allowed to select for this event mask.
 *
 * The event handlers of dwm are organized in an array which is accessed
 * whenever a new event has been fetched. This allows event dispatching
 * in O(1) time.
 *
 * Each child of the root window is called a client, except windows which have
 * set the override_redirect flag. Clients are organized in a linked client
 * list on each monitor, the focus history is remembered through a stack list
 * on each monitor. Each client contains a bit array to indicate the tags of a
 * client.
 *
 * Keys and tagging rules are organized as arrays and defined in config.h.
 *
 * To understand everything else, start reading main().
 */
#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xproto.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#ifdef XINERAMA
#include <X11/extensions/Xinerama.h>
#endif /* XINERAMA - multihead */
#include <X11/Xft/Xft.h>
#include <X11/Xlib-xcb.h>
#include <xcb/res.h>
#ifdef __OpenBSD__
#include <sys/sysctl.h>
#include <kvm.h>
#endif /* __OpenBSD */

#include "drw.h"
#include "util.h"

/* macros */
#define BUTTONMASK              (ButtonPressMask|ButtonReleaseMask)
#define CLEANMASK(mask)         (mask & ~(numlockmask|LockMask) & (ShiftMask|ControlMask|Mod1Mask|Mod2Mask|Mod3Mask|Mod4Mask|Mod5Mask))
#define GETINC(X)               ((X) - 2000)
#define INC(X)                  ((X) + 2000)
#define INTERSECT(x,y,w,h,m)    (MAX(0, MIN((x)+(w),(m)->wx+(m)->ww) - MAX((x),(m)->wx)) \
                               * MAX(0, MIN((y)+(h),(m)->wy+(m)->wh) - MAX((y),(m)->wy)))
#define ISINC(X)                ((X) > 1000 && (X) < 3000)
#define ISVISIBLE(C)            ((C->tags & C->mon->tagset[C->mon->seltags]) || C->issticky)
#define ISFOCUSABLE(C)          (ISVISIBLE(C) && !C->nofocus && !isqmmp(C)) /* like ISVISIBLE, but excludes nofocus clients (dockapps) and qmmp windows from stack cycling */
#define PREVSEL                 3000
#define MOD(N,M)                ((N)%(M) < 0 ? (N)%(M) + (M) : (N)%(M))
#define MOUSEMASK               (BUTTONMASK|PointerMotionMask)
#define WIDTH(X)                ((X)->w + 2 * (X)->bw)
#define HEIGHT(X)               ((X)->h + 2 * (X)->bw)
#define TAGMASK                 ((1 << LENGTH(tags)) - 1)
#define TEXTW(X)                (drw_fontset_getwidth(drw, (X)) + lrpad)
#define XRDB_LOAD_COLOR(R,V)    if (XrmGetResource(xrdb, R, NULL, &type, &value) == True) { \
                                  if (value.addr != NULL && strnlen(value.addr, 8) == 7 && value.addr[0] == '#') { \
                                    int i = 1; \
                                    for (; i <= 6; i++) { \
                                      if (value.addr[i] < 48) break; \
                                      if (value.addr[i] > 57 && value.addr[i] < 65) break; \
                                      if (value.addr[i] > 70 && value.addr[i] < 97) break; \
                                      if (value.addr[i] > 102) break; \
                                    } \
                                    if (i == 7) { \
                                      strncpy(V, value.addr, 7); \
                                      V[7] = '\0'; \
                                    } \
                                  } \
                                }
#define TRUNC(X,A,B)            (MAX((A), MIN((X), (B))))


/* enums */
enum { CurNormal, CurResize, CurMove, CurLast }; /* cursor */
enum { SchemeNorm, SchemeSel, SchemeStatus, SchemeTagsSel, SchemeTagsNorm, SchemeInfoSel, SchemeInfoNorm, SchemeNotchSel, SchemeNotchNorm }; /* color schemes */
enum { NetSupported, NetWMName, NetWMState, NetWMCheck,
       NetWMFullscreen, NetWMSticky, NetActiveWindow, NetWMWindowType,
       NetWMWindowTypeDialog, NetClientList, NetLast }; /* EWMH atoms (extended window manager hints) */
enum { WMProtocols, WMDelete, WMState, WMTakeFocus, WMLast }; /* default atoms */
enum { ClkTagBar, ClkLtSymbol, ClkStatusText, ClkWinTitle,
       ClkClientWin, ClkRootWin, ClkLast }; /* clicks */

typedef union {
	int i; /* integer argument */
	unsigned int ui; /* unsigned integer */
	float f; /* float */
	const void *v; /* generic pointer */
} Arg;

typedef struct { /* mouse button interactions */
	unsigned int click; /* where the click happened */
	unsigned int mask; /* modifier keys */
	unsigned int button; /* the mouse button used */
	void (*func)(const Arg *arg); /* a pointer to the function that should be executed */
	const Arg arg; /* argument to pass into the function */
} Button;

typedef struct Monitor Monitor;
typedef struct Client Client;
struct Client { /* a window that dwm is managing */
	char name[256]; /* window's title as shown in bar */
	char notchlabel[256]; /* text shown on the maximalist-mode notch */
	int staticlabel; /* if 1, notchlabel is fixed and not overwritten by updatetitle() */
	float mina, maxa; /* min and max aspect ratios when resizing windows */
	int x, y, w, h; /* current pos of window */
	int oldx, oldy, oldw, oldh; /* prev pos of window */
	int basew, baseh, incw, inch, maxw, maxh, minw, minh, hintsvalid; /* size hints */
	int bw, oldbw; /* current and prev border widths */
	unsigned int tags; /* bitmasks for which tags window is visible on */
	int isfixed, isfloating, isurgent, neverfocus, oldstate, isfullscreen, issticky, isterminal, noswallow; /* window states */
	int wasfloating; /* floating state before maximalist mode forced it, restored on toggle-off */
	int premaxbw; /* border width before maximalist mode forced it to 0 (kept separate from oldbw, which fullscreen already uses) */
	int nomaximalist; /* if 1, this client is fully excluded from maximalist mode (no floating force, no notch) */
	int nonotch; /* if 1, this client still gets maximalist floating/border, but never a notch */
	int nokill; /* if 1, killclient()/the notch close button won't close this client */
	int isshaded; /* rolled up to just the notch; client window stays mapped but parked off-screen */
	int alwaysbelow; /* if 1, never raised — always stacked behind other windows */
	int istop; /* if 1, always raised above other windows; among istop windows the one spawned earliest is stacked lowest, so each new one lands on top */
	unsigned long order; /* spawn order (global, monotonic) — used to break ties between istop windows: lower = spawned earlier */
	int nofocus; /* if 1, clicking still reaches the app but dwm never treats it as focused */
	int nofullscreen; /* if 1, this client can never be fullscreened */
	int isdockapp; /* if 1, c->win is our own synthetic bezeled background tile, not the app's real window */
	Window dockicon; /* the app's real content window (its icon_window if it set one, else its own window), reparented as a child of c->win; None if not a dockapp */
	int cornerpos; /* which position movecorner() last snapped this client to: 0=TL 1=TR 2=right-center 3=BR 4=BL 5=left-center 6=center */
	int ismaximalistzoomed; /* if 1, togglefloating() has maximized this client in Maximalist Mode; zoomx/y/w/h hold the geometry to restore on the next press */
	int zoomx, zoomy, zoomw, zoomh; /* geometry before the maximalist maximize toggle, kept separate from oldx/oldy/oldw/oldh which fullscreen already uses */
	int initx, inity, initw, inith; /* geometry as originally requested at manage()-time, before dwm's own layout touches it — used to restore proper position/size for windows floated late via maybefloat() */
	pid_t pid; /* pid of application in window - useful for swallowing */
	Client *next; /* next client, in the linked list of all clients */
	Client *snext; /* next in the STACK */
	Client *swallowing; /* points to the client this one is swallowing (swallow patch) */
	Monitor *mon; /* the monitor this client is on */
	Window win; /* X11 win id */
	Window twin; /* notch/title decoration window (maximalist mode) */
};

typedef struct { /* key press interactions */
	unsigned int mod;
	KeySym keysym;
	void (*func)(const Arg *);
	const Arg arg;
} Key;

typedef struct { /* layouts */
	const char *symbol;
	void (*arrange)(Monitor *);
} Layout;

struct Monitor {
	char ltsymbol[16];
	float mfact;
	int nmaster;
	int num;
	int by;               /* bar geometry */
	int mx, my, mw, mh;   /* screen size */
	int wx, wy, ww, wh;   /* window area  */
	int gappih;           /* horizontal gap between windows */
	int gappiv;           /* vertical gap between windows */
	int gappoh;           /* horizontal outer gaps */
	int gappov;           /* vertical outer gaps */
	unsigned int seltags;
	unsigned int sellt;
	unsigned int tagset[2];
	int showbar;
	int premaxshowbar; /* bar visibility before Maximalist Mode forced it hidden, restored on toggle-off */
	int showtitle;
	int showtags;
	int showlayout;
	int showstatus;
	int showfloating;
	int topbar;
	Client *clients;
	Client *sel;
	Client *stack;
	Client *tagmarked[32];
	Monitor *next;
	Window barwin;
	const Layout *lt[2];
};

typedef struct {
	const char *class;
	const char *instance;
	const char *title;
	unsigned int tags;
	int isfloating;
	int isterminal;
	int noswallow;
	int monitor;
	const char *staticlabel; /* NULL = use window title; otherwise fixed notch text */
	int nomaximalist; /* 1 = this app is never floated/decorated by maximalist mode */
	int nonotch; /* 1 = still gets maximalist floating/border, but never a notch */
	int nokill; /* 1 = killclient()/the notch close button can never close this app */
	int alwayssticky; /* 1 = automatically made sticky (follows across tags) as soon as it opens */
	int alwaysbelow; /* 1 = never raised — always stacked behind other windows */
	int istop; /* 1 = always raised above other windows; among istop windows the newest spawn wins */
	int nofocus; /* 1 = clicking still reaches the app but dwm never treats it as focused */
	int nofullscreen; /* 1 = this app can never be fullscreened */
	int isdockapp; /* 1 = wrap this window in our own bezeled background tile (see manage()) */
} Rule;


/* function declarations */
static void applyrules(Client *c);
static int applysizehints(Client *c, int *x, int *y, int *w, int *h, int interact);
static void arrange(Monitor *m);
static void arrangemon(Monitor *m);
static void attach(Client *c);
static void attachstack(Client *c);
static void buttonpress(XEvent *e);
static void checkotherwm(void);
static void cleanup(void);
static void cleanupmon(Monitor *mon);
static void clientmessage(XEvent *e);
static void configure(Client *c);
static void configurenotify(XEvent *e);
static void configurerequest(XEvent *e);
static Monitor *createmon(void);
static void createnotch(Client *c);
static void updatebezelcolors(void);
static void drawdocktile(Client *c);
static void drawdocktiles(void);
static int matchdockapprule(Window w);
static int isqmmp(Client *c);
static void maybefloat(Client *c);
static void applyopacity(Client *c);
static void destroynotify(XEvent *e);
static void destroynotch(Client *c);
static void detach(Client *c);
static void detachstack(Client *c);
static int dockclear(Monitor *m);
static Monitor *dirtomon(int dir);
static void drawbar(Monitor *m);
static void drawbars(void);
static void drawnotch(Client *c);
static void drawnotches(void);
static void enternotify(XEvent *e);
static void expose(XEvent *e);
static void focus(Client *c);
static void focusin(XEvent *e);
static void focusmaster(const Arg *arg);
static void focusmon(const Arg *arg);
static void focusstack(const Arg *arg);
static Atom getatomprop(Client *c, Atom prop);
static int getrootptr(int *x, int *y);
static long getstate(Window w);
static pid_t getstatusbarpid(void);
static void sigstatusbar(const Arg *arg);
static int gettextprop(Window w, Atom atom, char *text, unsigned int size);
static void grabbuttons(Client *c, int focused);
static void grabkeys(void);
static void incnmaster(const Arg *arg);
static void keypress(XEvent *e);
static void killthis(Client *c);
static void killclient(const Arg *arg);
static void loadxrdb(void);
static void manage(Window w, XWindowAttributes *wa);
static void mappingnotify(XEvent *e);
static void maprequest(XEvent *e);
static void monocle(Monitor *m);
static Monitor *monofocus(void);
static void motionnotify(XEvent *e);
static void movemouse(const Arg *arg);
static Client *nexttiled(Client *c);
static void pop(Client *c);
static void propertynotify(XEvent *e);
static void pushstack(const Arg *arg);
static void quit(const Arg *arg);
static Monitor *recttomon(int x, int y, int w, int h);
static void resize(Client *c, int x, int y, int w, int h, int interact);
static void resizeclient(Client *c, int x, int y, int w, int h);
static void resizemouse(const Arg *arg);
static void resizeedge(const Arg *arg);
static void restack(Monitor *m);
static void run(void);
static void scan(void);
static int sendevent(Client *c, Atom proto);
static void sendmon(Client *c, Monitor *m);
static void setclientstate(Client *c, long state);
static void setfocus(Client *c);
static void setfullscreen(Client *c, int fullscreen);
static void setsticky(Client *c, int sticky);
static void setlayout(const Arg *arg);
static void setmfact(const Arg *arg);
static void movecorner(const Arg *arg);
static void resizemaximalist(const Arg *arg);
static void setup(void);
static void seturgent(Client *c, int urg);
static void showhide(Client *c);
static void spawn(const Arg *arg);
static void sighup(int unused);
static void sigterm(int unused);
static int stackpos(const Arg *arg);
static void tag(const Arg *arg);
static void tagmon(const Arg *arg);
static void togglebar(const Arg *arg);
static void togglebarcolor(const Arg *arg);
static void togglebartags(const Arg *arg);
static void togglebartitle(const Arg *arg);
static void togglebarlt(const Arg *arg);
static void togglebarstatus(const Arg *arg);
static void togglebarfloat(const Arg *arg);
static void togglefloating(const Arg *arg);
static void togglefullscreen(const Arg *arg);
static void togglemaximalist(const Arg *arg);
static void spawnmaximalist(void);
static void killmaximalist(void);
static void restoremaximalist(void);
static void savemaximaliststate(void);
static void togglefocusonhover(const Arg *arg);
static void savefocushoverstate(void);
static void restorefocushover(void);
static void togglespawnmax(const Arg *arg);
static void savespawnmaxstate(void);
static void restorespawnmax(void);
static void mkdirp(char *path);
static void restoreviewtags(void);
static void restoreorder(void);
static void togglesticky(const Arg *arg);
static void toggleshade(Client *c);
static void keyshade(const Arg *arg);
static void toggletag(const Arg *arg);
static void toggleview(const Arg *arg);
static void unfocus(Client *c, int setfocus);
static void unmanage(Client *c, int destroyed);
static void unmapnotify(XEvent *e);
static void updatebarpos(Monitor *m);
static void updatebars(void);
static void updateclientlist(void);
static int updategeom(void);
static void updatenumlockmask(void);
static void updatenotchpos(Client *c);
static unsigned int notchwidth(Client *c);
static void ensurenotchroom(Client *c);
static void updatesizehints(Client *c);
static void updatestatus(void);
static void updatetitle(Client *c);
static void updatewindowtype(Client *c);
static void updatewmhints(Client *c);
static void view(const Arg *arg);
static Client *wintoclient(Window w);
static Client *wintonotch(Window w);
static Monitor *wintomon(Window w);
static int xerror(Display *dpy, XErrorEvent *ee);
static int xerrordummy(Display *dpy, XErrorEvent *ee);
static int xerrorstart(Display *dpy, XErrorEvent *ee);
static void autostart_exec(void);
static void xrdb(const Arg *arg);
static void zoom(const Arg *arg);

static pid_t getparentprocess(pid_t p);
static int isdescprocess(pid_t p, pid_t c);
static Client *swallowingclient(Window w);
static Client *termforwin(const Client *c);
static pid_t winpid(Window w);

/* variables */
static const char broken[] = "broken";
static char stext[256];
static int statusw;
static int statussig;
static pid_t statuspid = -1;
static int screen;
static int sw, sh;           /* X display screen geometry width, height */
static int bh;               /* bar height */
static int lrpad;            /* sum of left and right padding for text */
static int (*xerrorxlib)(Display *, XErrorEvent *);
static unsigned int numlockmask = 0;
static void (*handler[LASTEvent]) (XEvent *) = { /* maps X event type to matching function */
	[ButtonPress] = buttonpress, /* mouse button */
	[ClientMessage] = clientmessage, /* messages sent from windows, like fullscreen toggle */
	[ConfigureRequest] = configurerequest, /* window (client) asks to change geometry */
	[ConfigureNotify] = configurenotify, /* root window geom changes */
	[DestroyNotify] = destroynotify, /* window closed - removes client from dwm */
	[EnterNotify] = enternotify, /* mouse enters a window */
	[Expose] = expose, /* a part of the window needs to be redrawn */
	[FocusIn] = focusin,
	[KeyPress] = keypress, /* keyboard */
	[MappingNotify] = mappingnotify, /* keyboard mapping change */
	[MapRequest] = maprequest, /* a new window needs to be mapped */
	[MotionNotify] = motionnotify, /* mouse movement */
	[PropertyNotify] = propertynotify, /* window property changes */
	[UnmapNotify] = unmapnotify /* window needs to be unmapped */
};
static Atom wmatom[WMLast], netatom[NetLast];
static int restart = 0;
static int running = 1;
static Cur *cursor[CurLast];
static Clr **scheme;
static Clr bezelhi[2]; /* [0] = SchemeNotchNorm, [1] = SchemeNotchSel — computed highlight shade of that scheme's ColBg */
static Clr bezello[2]; /* same, but the darker shadow shade */
static Clr dockbg, dockhi, docklo; /* flat classic-WindowMaker light gray + its hi/lo bevel shades — deliberately NOT pywal-derived yet, see drawdocktile() */
static Display *dpy;
static Drw *drw;
static Monitor *mons, *selmon;
static Window root, wmcheckwin;
static Atom tagsatom;
static Atom viewtagatom;
static Atom stateatom; /* stashes isfloating + geometry on each client so a restart doesn't drop it back into the tiling grid */
static Atom monatom; /* stashes which monitor each client was on so a restart puts it back on the same screen */
static Atom orderatom; /* stashes each client's position in its monitor's tiling order so a restart doesn't reshuffle master/stack */
static int maximalistmode = 0;
static int spawnmax = 0; /* 1 = newly managed windows open at max size while Maximalist Mode is on */
static int focusonhover = 1; /* if 0, enternotify() tracks which monitor the pointer is on but never steals focus by hovering a window */
static Client *focusclient = NULL; /* the window holding X input focus, regardless of which monitor the pointer is on */
static unsigned long spawnseq = 0; /* monotonically increasing counter stamped on each new client (c->order) to rank istop windows by spawn time */
static pid_t maximalistpid = -1;

static xcb_connection_t *xcon;

/* configuration, allows nested code to access above variables */
#include "config.h"

/* the dockapp column is now spawned on every monitor, so each one reserves
 * the same right-edge clearance for its dockapps as the primary. */
int
dockclear(Monitor *m)
{
	(void)m; /* reserved on all monitors now */
	return dockclearance;
}

/* compile-time check if all tags fit into an unsigned int bit array. */
struct NumTags { char limitexceeded[LENGTH(tags) > 31 ? -1 : 1]; }; 

/* dwm will keep pid's of processes from autostart array and kill them at quit */
static pid_t *autostart_pids;
static size_t autostart_len;

/* execute command from autostart array */
static void
autostart_exec() {
	const char *const *p;
	size_t i = 0;

	/* count entries */
	for (p = autostart; *p; autostart_len++, p++)
		while (*++p);

	autostart_pids = malloc(autostart_len * sizeof(pid_t));
	for (p = autostart; *p; i++, p++) {
		if ((autostart_pids[i] = fork()) == 0) {
			setsid();
			execvp(*p, (char *const *)p);
			fprintf(stderr, "dwm: execvp %s\n", *p);
			perror(" failed");
			_exit(EXIT_FAILURE);
		}
		/* skip arguments */
		while (*++p);
	}
}

/* function implementations */
int
matchdockapprule(Window w)
{
	/* Any window whose class/instance matches a rule with .isdockapp gets
	 * wrapped in a bezeled background tile — real WindowMaker binaries
	 * (via their XWMHints icon_window) and our own PywalDock-toolkit
	 * apps (which have no icon_window, so we wrap the window itself)
	 * alike. This runs before updatetitle()/Client alloc, so — unlike
	 * applyrules() — it only has class/instance to go on (title-only
	 * rule variants are deliberately skipped here, they still apply
	 * normally later via applyrules()). */
	XClassHint ch = { NULL, NULL };
	const Rule *r;
	unsigned int i;
	int match = 0;

	if (!XGetClassHint(dpy, w, &ch))
		return 0;
	for (i = 0; i < LENGTH(rules); i++) {
		r = &rules[i];
		if (!r->isdockapp || (!r->class && !r->instance))
			continue;
		if ((!r->class || (ch.res_class && strstr(ch.res_class, r->class)))
		&& (!r->instance || (ch.res_name && strstr(ch.res_name, r->instance)))) {
			match = 1;
			break;
		}
	}
	if (ch.res_class)
		XFree(ch.res_class);
	if (ch.res_name)
		XFree(ch.res_name);
	return match;
}

/* hardcoded qmmp detection (not driven by config.h rules): qmmp sets its
 * WM_CLASS late, after the window is already mapped, so this is consulted
 * both at manage()-time and whenever a WM_CLASS PropertyNotify fires.
 * Every qmmp window (main player, playlist, equalizer, dialogs) carries
 * the same class, so this covers all of them. */
int
isqmmp(Client *c)
{
	const char *class = NULL, *instance = NULL;
	XClassHint ch = { NULL, NULL };
	int is = 0;

	if (!c)
		return 0;
	XGetClassHint(dpy, c->win, &ch);
	class    = ch.res_class ? ch.res_class : broken;
	instance = ch.res_name  ? ch.res_name  : broken;
	is = strstr(class, "Qmmp") || strstr(class, "qmmp") ||
	     strstr(instance, "Qmmp") || strstr(instance, "qmmp");
	if (ch.res_class)
		XFree(ch.res_class);
	if (ch.res_name)
		XFree(ch.res_name);
	return is;
}

void
applyrules(Client *c)
{
	const char *class, *instance;
	unsigned int i;
	const Rule *r;
	Monitor *m;
	XClassHint ch = { NULL, NULL };

	/* rule matching */
	c->isfloating = 0;
	c->tags = 0;
	XGetClassHint(dpy, c->win, &ch);
	class    = ch.res_class ? ch.res_class : broken;
	instance = ch.res_name  ? ch.res_name  : broken;

	for (i = 0; i < LENGTH(rules); i++) {
		r = &rules[i];
		if ((!r->title || strstr(c->name, r->title))
		&& (!r->class || strstr(class, r->class))
		&& (!r->instance || strstr(instance, r->instance)))
		{
			c->isterminal = r->isterminal;
			c->noswallow  = r->noswallow;
			c->isfloating = r->isfloating;
			c->tags |= r->tags;
			c->nomaximalist = r->nomaximalist;
			c->nonotch = r->nonotch;
			c->nokill = r->nokill;
			c->alwaysbelow = r->alwaysbelow;
			c->istop = r->istop;
			c->nofullscreen = r->nofullscreen;
			c->isdockapp = r->isdockapp;
			if (r->nofocus) {
				c->nofocus = 1;
				c->neverfocus = 1;
			}
			if (r->alwayssticky)
				setsticky(c, 1);
			if (r->staticlabel) {
				c->staticlabel = 1;
				strncpy(c->notchlabel, r->staticlabel, sizeof c->notchlabel - 1);
				c->notchlabel[sizeof c->notchlabel - 1] = '\0';
			}
			for (m = mons; m && m->num != r->monitor; m = m->next);
			if (m)
				c->mon = m;
		}
	}
	if (ch.res_class)
		XFree(ch.res_class);
	if (ch.res_name)
		XFree(ch.res_name);
	c->tags = c->tags & TAGMASK ? c->tags & TAGMASK : c->mon->tagset[c->mon->seltags];
}

/* Some apps (Qmmp among them) set WM_CLASS or WM_NAME after the window is
 * already mapped, so applyrules() at manage()-time sees "broken" and never
 * matches. Called again whenever those properties change, to catch it late. */
void
maybefloat(Client *c)
{
	const char *class, *instance;
	unsigned int i;
	const Rule *r;
	XClassHint ch = { NULL, NULL };

	if (c->isfloating)
		return; /* rule already took effect, or the user floated it manually */

	XGetClassHint(dpy, c->win, &ch);
	class    = ch.res_class ? ch.res_class : broken;
	instance = ch.res_name  ? ch.res_name  : broken;

	for (i = 0; i < LENGTH(rules); i++) {
		r = &rules[i];
		if (r->isfloating
		&& (!r->title || strstr(c->name, r->title))
		&& (!r->class || strstr(class, r->class))
		&& (!r->instance || strstr(instance, r->instance)))
		{
			c->isfloating = 1;
			c->wasfloating = 1;
			c->nomaximalist = r->nomaximalist;
			c->nonotch = r->nonotch;
			c->nokill = r->nokill;
			c->alwaysbelow = r->alwaysbelow;
			c->istop = r->istop;
			c->nofullscreen = r->nofullscreen;
			c->isdockapp = r->isdockapp;
			if (r->nofocus) {
				c->nofocus = 1;
				c->neverfocus = 1;
			}
			if (r->alwayssticky)
				setsticky(c, 1);
			if (r->staticlabel && !c->staticlabel) {
				c->staticlabel = 1;
				strncpy(c->notchlabel, r->staticlabel, sizeof c->notchlabel - 1);
				c->notchlabel[sizeof c->notchlabel - 1] = '\0';
			}
			/* dockapps are placed by the external script — never let the
			 * late-arriving class hint recentre them onto selmon */
			if (!c->isdockapp) {
				if (c->initx == 0 && c->inity == 0) {
					resize(c, c->mon->wx + (c->mon->ww - WIDTH(c)) / 2,
						c->mon->wy + (c->mon->wh - HEIGHT(c)) / 2,
						c->initw, c->inith, 0);
				} else {
					resize(c, c->initx, c->inity, c->initw, c->inith, 0);
				}
			}
			if (!c->twin && !c->nomaximalist && !c->nonotch && !isqmmp(c))
				createnotch(c);
			else if (c->twin && (c->nomaximalist || c->nonotch || isqmmp(c)))
				destroynotch(c);
			arrange(c->mon);
			break;
		}
	}
	if (ch.res_class)
		XFree(ch.res_class);
	if (ch.res_name)
		XFree(ch.res_name);
}

int
applysizehints(Client *c, int *x, int *y, int *w, int *h, int interact)
{
	int baseismin;
	Monitor *m = c->mon;

	/* set minimum possible */
	*w = MAX(1, *w);
	*h = MAX(1, *h);
	if (interact) {
		if (*x > sw)
			*x = sw - WIDTH(c);
		if (*y > sh)
			*y = sh - HEIGHT(c);
		if (*x + *w + 2 * c->bw < 0)
			*x = 0;
		if (*y + *h + 2 * c->bw < 0)
			*y = 0;
	} else {
		if (*x >= m->wx + m->ww)
			*x = m->wx + m->ww - WIDTH(c);
		if (*y >= m->wy + m->wh)
			*y = m->wy + m->wh - HEIGHT(c);
		if (*x + *w + 2 * c->bw <= m->wx)
			*x = m->wx;
		if (*y + *h + 2 * c->bw <= m->wy)
			*y = m->wy;
	}
	if (*h < bh)
		*h = bh;
	if (*w < bh)
		*w = bh;
	if (resizehints || c->isfloating || !c->mon->lt[c->mon->sellt]->arrange) {
		if (!c->hintsvalid)
			updatesizehints(c);
		/* see last two sentences in ICCCM 4.1.2.3 */
		baseismin = c->basew == c->minw && c->baseh == c->minh;
		if (!baseismin) { /* temporarily remove base dimensions */
			*w -= c->basew;
			*h -= c->baseh;
		}
		/* adjust for aspect limits */
		if (c->mina > 0 && c->maxa > 0) {
			if (c->maxa < (float)*w / *h)
				*w = *h * c->maxa + 0.5;
			else if (c->mina < (float)*h / *w)
				*h = *w * c->mina + 0.5;
		}
		if (baseismin) { /* increment calculation requires this */
			*w -= c->basew;
			*h -= c->baseh;
		}
		/* adjust for increment value */
		if (c->incw)
			*w -= *w % c->incw;
		if (c->inch)
			*h -= *h % c->inch;
		/* restore base dimensions */
		*w = MAX(*w + c->basew, c->minw);
		*h = MAX(*h + c->baseh, c->minh);
		if (c->maxw)
			*w = MIN(*w, c->maxw);
		if (c->maxh)
			*h = MIN(*h, c->maxh);
	}
	return *x != c->x || *y != c->y || *w != c->w || *h != c->h;
}

void
arrange(Monitor *m) /* if a specific monitor *m is given, it arranges that one. if NULL, it loops thru all */
{
	XEvent ev; /* declares a generic X event */
	if (m)
		showhide(m->stack); /* show visible windows and hide others */
	else for (m = mons; m; m = m->next)
		showhide(m->stack);
	if (m) { /* if *m is a single monitor */
		arrangemon(m); /* applies the current layout to windows (tile, spiral, etc)*/
		restack(m); /* proper stacking order --> focused window on top */
	} else { /* else if *m was NULL */
		for (m = mons; m; m = m->next) /* loop through all monitors */
			arrangemon(m); /* apply layout to each monitor */
		XSync(dpy, False); /* ensure X server processed all commands (cleaning up) */
		while (XCheckMaskEvent(dpy, EnterWindowMask, &ev));
	}
}

void
arrangemon(Monitor *m)
{ /* applies current layout to window on monitor *m */
	strncpy(m->ltsymbol, m->lt[m->sellt]->symbol, sizeof m->ltsymbol); /* copies layout symbol string to show in bar */
	if (m->lt[m->sellt]->arrange) /* if the layout has an associated arrange func, call it (ex. tile() )*/
		m->lt[m->sellt]->arrange(m);
}

void
attach(Client *c)
{
	c->next = c->mon->clients;
	c->mon->clients = c;
}

void
attachstack(Client *c)
{
	c->snext = c->mon->stack;
	c->mon->stack = c;
}

void
swallow(Client *p, Client *c)
{

	if (c->noswallow || c->isterminal)
		return;
	if (c->noswallow && !swallowfloating && c->isfloating)
		return;

	detach(c);
	detachstack(c);

	setclientstate(c, WithdrawnState);
	XUnmapWindow(dpy, p->win);

	p->swallowing = c;
	c->mon = p->mon;

	Window w = p->win;
	p->win = c->win;
	c->win = w;
	updatetitle(p);
	XMoveResizeWindow(dpy, p->win, p->x, p->y, p->w, p->h);
	arrange(p->mon);
	configure(p);
	updateclientlist();
}

void
unswallow(Client *c)
{
	c->win = c->swallowing->win;

	free(c->swallowing);
	c->swallowing = NULL;

	/* unfullscreen the client */
	setfullscreen(c, 0);
	updatetitle(c);
	arrange(c->mon);
	XMapWindow(dpy, c->win);
	XMoveResizeWindow(dpy, c->win, c->x, c->y, c->w, c->h);
	setclientstate(c, NormalState);
	focus(NULL);
	arrange(c->mon);
}

void
buttonpress(XEvent *e)
{ /* handles clickable areas on the bar */
	unsigned int i, x, click;
	Arg arg = {0};
	Client *c;
	Monitor *m;
	XButtonPressedEvent *ev = &e->xbutton;
	char *text, *s, ch;

	click = ClkRootWin;
	/* focus monitor if necessary */
	if ((m = wintomon(ev->window)) && m != selmon) {
		unfocus(selmon->sel, 1);
		selmon = m;
		focus(NULL);
	}
	if ((c = wintonotch(ev->window))) {
		focus(c); /* also switches selmon if c is on another monitor */
		restack(c->mon);
		if (ev->button == Button1) {
			if (ev->x >= (int)notchwidth(c) - bh)
				killthis(c); /* close button */
			else
				movemouse(&arg); /* icon slot and title area both drag the window */
		}
		return;
	}
	if (ev->window == selmon->barwin) {
		i = x = 0;
		unsigned int occ = 0;
		for(c = m->clients; c; c=c->next)
			occ |= c->tags == TAGMASK ? 0 : c->tags;
		do {
			/* do not reserve space for vacant tags */
			if (!(occ & 1 << i || m->tagset[m->seltags] & 1 << i))
				continue;
		    if (selmon->showtags)
				x += TEXTW(tags[i]);
		} while (ev->x >= x && ++i < LENGTH(tags));
		if (i < LENGTH(tags) && selmon->showtags) {
			click = ClkTagBar;
			arg.ui = 1 << i;
		} else if (ev->x < x + TEXTW(selmon->ltsymbol) && selmon->showlayout)
			click = ClkLtSymbol;
		else if (ev->x > selmon->ww - statusw && selmon->showstatus) {
			x = selmon->ww - statusw;
			click = ClkStatusText;
			statussig = 0; /* statuscmd stuff */
			for (text = s = stext; *s && x <= ev->x; s++) { /* loop through to determine which block was clicked */
				if ((unsigned char)(*s) < ' ') { /* sig delim, if block boundaries are off check this */
					ch = *s; /* measure width */
					*s = '\0';
					x += TEXTW(text) - lrpad; /* debug test try (lrpad / 2) */
					*s = ch;
					text = s + 1; /* move text to next char after delim */
					if (x >= ev->x) /* check click pos */
						break;
					statussig = ch; /* save control char as sig # */
						}
				}
		} else if (selmon->showtitle) {
			statussig = 0;
			for (text = s = stext; *s && x <= ev->x; s++) {
				if ((unsigned char)(*s) < ' ') {
					ch = *s;
					*s = '\0';
					x += TEXTW(text) - lrpad;
					*s = ch;
					text = s + 1;
					if (x >= ev->x)
						break;
					statussig = ch;
								}
						}
			}
		} else
			click = ClkWinTitle; 
		if ((c = wintoclient(ev->window))) {
		if (!c->nofocus) {
			focus(c);
			restack(selmon);
		}
		XAllowEvents(dpy, ReplayPointer, CurrentTime);
		click = ClkClientWin;
	}
	focusclient = selmon->sel; /* bar/client clicks pin tag actions to the clicked monitor, not whatever holds keyboard focus */
	for (i = 0; i < LENGTH(buttons); i++)
		if (click == buttons[i].click && buttons[i].func && buttons[i].button == ev->button
		&& CLEANMASK(buttons[i].mask) == CLEANMASK(ev->state))
			buttons[i].func(click == ClkTagBar && buttons[i].arg.i == 0 ? &arg : &buttons[i].arg);
}

void
checkotherwm(void)
{
	xerrorxlib = XSetErrorHandler(xerrorstart);
	/* this causes an error if some other window manager is running */
	XSelectInput(dpy, DefaultRootWindow(dpy), SubstructureRedirectMask);
	XSync(dpy, False);
	XSetErrorHandler(xerror);
	XSync(dpy, False);
}

void
cleanup(void)
{ /* called when dwm exits normally or thru restart */
	Arg a = {.ui = ~0}; /* switches to viewing all windows before shutdown */
	Layout foo = { "", NULL }; /* switches layout to NULL so no more layout logic is ran */
	Monitor *m;
	size_t i;

	view(&a);
	selmon->lt[selmon->sellt] = &foo;
	for (m = mons; m; m = m->next) /* loop through every monitor */
		while (m->stack) /* call unmanage on every client window in the stack */
			unmanage(m->stack, 0);
	XUngrabKey(dpy, AnyKey, AnyModifier, root); /* releases all X keybindings */
	while (mons)
		cleanupmon(mons);
	for (i = 0; i < CurLast; i++)
		drw_cur_free(drw, cursor[i]);
	for (i = 0; i < LENGTH(colors); i++)
		free(scheme[i]);
	free(scheme);
	XDestroyWindow(dpy, wmcheckwin);
	drw_free(drw);
	XSync(dpy, False); /* flushes all X requests */
	XSetInputFocus(dpy, PointerRoot, RevertToPointerRoot, CurrentTime); /* reverts keyboard focus to root win */
	XDeleteProperty(dpy, root, netatom[NetActiveWindow]);
}

void
cleanupmon(Monitor *mon)
{
	Monitor *m;

	if (mon == mons)
		mons = mons->next;
	else {
		for (m = mons; m && m->next != mon; m = m->next);
		m->next = mon->next;
	}
	XUnmapWindow(dpy, mon->barwin); /* hides statusbar associated w/ monitor */
	XDestroyWindow(dpy, mon->barwin); /* deletes bar window from X server entirely */
	free(mon); /* free memory */
}

void
clientmessage(XEvent *e)
{
	XClientMessageEvent *cme = &e->xclient;
	Client *c = wintoclient(cme->window);

	if (!c)
		return;
	if (cme->message_type == netatom[NetWMState]) {
		if (cme->data.l[1] == netatom[NetWMFullscreen]
		|| cme->data.l[2] == netatom[NetWMFullscreen])
			setfullscreen(c, (cme->data.l[0] == 1 /* _NET_WM_STATE_ADD    */
				|| (cme->data.l[0] == 2 /* _NET_WM_STATE_TOGGLE */ && !c->isfullscreen)));

        if (cme->data.l[1] == netatom[NetWMSticky]
                || cme->data.l[2] == netatom[NetWMSticky])
            setsticky(c, (cme->data.l[0] == 1 || (cme->data.l[0] == 2 && !c->issticky)));
	} else if (cme->message_type == netatom[NetActiveWindow]) {
		if (c != selmon->sel && !c->isurgent)
			seturgent(c, 1);
	}
}

void
configure(Client *c)
{
	XConfigureEvent ce;

	ce.type = ConfigureNotify;
	ce.display = dpy;
	ce.event = c->win;
	ce.window = c->win;
	ce.x = c->x;
	ce.y = c->y;
	ce.width = c->w;
	ce.height = c->h;
	ce.border_width = c->bw;
	ce.above = None;
	ce.override_redirect = False;
	XSendEvent(dpy, c->win, False, StructureNotifyMask, (XEvent *)&ce);
}

void
configurenotify(XEvent *e)
{
	Monitor *m;
	Client *c;
	XConfigureEvent *ev = &e->xconfigure;
	int dirty;

	/* TODO: updategeom handling sucks, needs to be simplified */
	if (ev->window == root) {
		dirty = (sw != ev->width || sh != ev->height);
		sw = ev->width;
		sh = ev->height;
		if (updategeom() || dirty) {
			drw_resize(drw, sw, bh);
			updatebars();
			for (m = mons; m; m = m->next) {
				for (c = m->clients; c; c = c->next)
					if (c->isfullscreen)
						resizeclient(c, m->mx, m->my, m->mw, m->mh);
				XMoveResizeWindow(dpy, m->barwin, m->wx, m->by, m->ww, bh);
			}
			focus(NULL);
			arrange(NULL);
		}
	}
}

void
configurerequest(XEvent *e)
{
	Client *c;
	Monitor *m;
	XConfigureRequestEvent *ev = &e->xconfigurerequest;
	XWindowChanges wc;

	if ((c = wintoclient(ev->window))) {
		if (ev->value_mask & CWBorderWidth)
			c->bw = ev->border_width;
		else if (c->isfloating || !selmon->lt[selmon->sellt]->arrange) {
			m = c->mon;
			if (ev->value_mask & CWX) {
				c->oldx = c->x;
				c->x = c->isdockapp ? ev->x : m->mx + ev->x;
			}
			if (ev->value_mask & CWY) {
				c->oldy = c->y;
				c->y = c->isdockapp ? ev->y : m->my + ev->y;
			}
			if (ev->value_mask & CWWidth) {
				c->oldw = c->w;
				c->w = ev->width;
			}
			if (ev->value_mask & CWHeight) {
				c->oldh = c->h;
				c->h = ev->height;
			}
			if (c->isdockapp) {
				/* dockapps are placed by an external script in absolute
				 * screen coordinates; clamp to the whole desktop and let
				 * them live on whichever monitor they land on. */
				if (c->x < 0)
					c->x = 0;
				if (c->y < 0)
					c->y = 0;
				if ((c->x + (int)WIDTH(c)) > sw)
					c->x = MAX(sw - (int)WIDTH(c), 0);
				if ((c->y + (int)HEIGHT(c)) > sh)
					c->y = MAX(sh - (int)HEIGHT(c), 0);
				m = recttomon(c->x, c->y, c->w, c->h);
				if (m && m != c->mon)
					sendmon(c, m); /* reassign so tags/bars behave for the monitor it now sits on */
			} else {
				if ((c->x + c->w) > m->mx + m->mw && c->isfloating)
					c->x = m->mx + (m->mw / 2 - WIDTH(c) / 2); /* center in x direction */
				if ((c->y + c->h) > m->my + m->mh && c->isfloating)
					c->y = m->my + (m->mh / 2 - HEIGHT(c) / 2); /* center in y direction */
			}
			if ((ev->value_mask & (CWX|CWY)) && !(ev->value_mask & (CWWidth|CWHeight)))
				configure(c);
			if (ISVISIBLE(c))
				XMoveResizeWindow(dpy, c->win, c->x, c->y, c->w, c->h);
			if (c->isdockapp && (ev->value_mask & (CWWidth|CWHeight)))
				drawdocktile(c); /* repaint bezel to match new size — e.g. an external script wmctl-resizing the tile */
			ensurenotchroom(c); /* clamps clear of the notch's space and syncs its position; a late ConfigureRequest (common right after a window spawns) bypasses resizeclient() entirely, so this path needs its own explicit call */
		} else
			configure(c);
	} else {
		wc.x = ev->x;
		wc.y = ev->y;
		wc.width = ev->width;
		wc.height = ev->height;
		wc.border_width = ev->border_width;
		wc.sibling = ev->above;
		wc.stack_mode = ev->detail;
		XConfigureWindow(dpy, ev->window, ev->value_mask, &wc);
	}
}

Monitor *
createmon(void)
{
	Monitor *m;

	m = ecalloc(1, sizeof(Monitor));
	m->tagset[0] = m->tagset[1] = 1;
	m->mfact = mfact;
	m->nmaster = nmaster;
	m->showbar = showbar;
	m->showtitle = showtitle;
	m->showtags = showtags;
	m->showlayout = showlayout;
	m->showstatus = showstatus;
	m->showfloating = showfloating;
	m->topbar = topbar;
	m->gappih = gappih;
	m->gappiv = gappiv;
	m->gappoh = gappoh;
	m->gappov = gappov;
	m->lt[0] = &layouts[0];
	m->lt[1] = &layouts[1 % LENGTH(layouts)];
	strncpy(m->ltsymbol, layouts[0].symbol, sizeof m->ltsymbol);
	return m;
}

void
createnotch(Client *c)
{
	XSetWindowAttributes wa = {
		.override_redirect = True,
		.background_pixmap = ParentRelative,
		.event_mask = ButtonPressMask|ExposureMask
	};

	if (c->nomaximalist || c->nonotch || isqmmp(c))
		return; /* excluded via Rule.nomaximalist / Rule.nonotch, or hardcoded qmmp: no notch, ever */

	c->twin = XCreateWindow(dpy, root, c->x, c->y - bh, MAX((int)c->w, 1), bh, 0,
		DefaultDepth(dpy, screen), CopyFromParent, DefaultVisual(dpy, screen),
		CWOverrideRedirect|CWBackPixmap|CWEventMask, &wa);
	XDefineCursor(dpy, c->twin, cursor[CurNormal]->cursor);
	XSetWindowBorder(dpy, c->twin, scheme[SchemeNotchNorm][ColBorder].pixel);
	if (!c->staticlabel) {
		strncpy(c->notchlabel, c->name, sizeof c->notchlabel - 1);
		c->notchlabel[sizeof c->notchlabel - 1] = '\0';
	}
	updatenotchpos(c); /* applies correct border-aware geometry immediately */
	if (maximalistmode) {
		ensurenotchroom(c);
		XMapRaised(dpy, c->twin);
		drawnotch(c);
	}
}

void
destroynotch(Client *c)
{
	if (!c->twin)
		return;
	XUnmapWindow(dpy, c->twin);
	XDestroyWindow(dpy, c->twin);
	c->twin = 0;
}

unsigned int
notchwidth(Client *c)
{
	return MAX((int)c->w - 2 * (int)maximalistborderpx, 1);
}

void
updatenotchpos(Client *c)
{
	XWindowChanges wc;
	unsigned int nbw = maximalistborderpx; /* the notch keeps its own frame even though the client itself is now always borderless */

	if (!c->twin)
		return;
	wc.x = c->x;
	wc.y = c->y - bh - 2 * nbw;
	wc.width = notchwidth(c);
	wc.height = bh;
	wc.border_width = nbw;
	XConfigureWindow(dpy, c->twin, CWX|CWY|CWWidth|CWHeight|CWBorderWidth, &wc);
}

void
ensurenotchroom(Client *c)
{
	int miny;

	if (!maximalistmode || !c->twin || c->isfullscreen)
		return;

	miny = c->mon->my + (int)gappov + bh + 2 * maximalistborderpx; /* leave room for the notch (plus its own border) above the window — same topmargin formula movecorner()/resizemaximalist() use, was missing gappov here */
	if (c->y < miny)
		resize(c, c->x, miny, c->w, c->h, 0); /* triggers resizeclient() -> updatenotchpos() */
	else
		updatenotchpos(c);
}

void
destroynotify(XEvent *e)
{
	Client *c;
	XDestroyWindowEvent *ev = &e->xdestroywindow;

	if ((c = wintoclient(ev->window)))
		unmanage(c, 1);

	else if ((c = swallowingclient(ev->window)))
		unmanage(c->swallowing, 1);
}

void
detach(Client *c)
{
	Client **tc;

	for (int i = 1; i < LENGTH(tags); i++)
		if (c == c->mon->tagmarked[i])
			c->mon->tagmarked[i] = NULL;

	for (tc = &c->mon->clients; *tc && *tc != c; tc = &(*tc)->next);
	*tc = c->next;
}

void
detachstack(Client *c)
{
	Client **tc, *t;

	for (tc = &c->mon->stack; *tc && *tc != c; tc = &(*tc)->snext);
	*tc = c->snext;

	if (c == c->mon->sel) {
		for (t = c->mon->stack; t && !ISVISIBLE(t); t = t->snext);
		c->mon->sel = t;
	}
}

Monitor *
dirtomon(int dir)
{
	Monitor *m = NULL;

	if (dir > 0) {
		if (!(m = selmon->next))
			m = mons;
	} else if (selmon == mons)
		for (m = mons; m->next; m = m->next);
	else
		for (m = mons; m->next != selmon; m = m->next);
	return m;
}

void
drawbar(Monitor *m) /* take a pointer to the monitor we want to draw the bar on */
{
	int x, w, tw = 0; /* x pos, width, and text width */ 
  int tlpad;
	int boxs = drw->fonts->h / 9; /* the little square box for indicators */
	int boxw = drw->fonts->h / 6 + 2;
	unsigned int i, occ = 0, urg = 0; /* track which tags are in use and which are urgent */
	Client *c; /* pointer to iterate over list of windows on this monitor */

	if (!m->showbar) /* if the bar is hidden, do not draw it */
		return;

	/* draw status first so it can be overdrawn by tags later */
	if (m->showstatus) { /* status is drawn on all monitors */
		char *text, *s, ch;
		drw_setscheme(drw, scheme[SchemeStatus]); /* set the colorscheme used by the drawing context */
		x = 0; /* keep track of horiz pos whil drawing */
		for (text = s = stext; *s; s++) { /* this loop handles the dwmblocks clickable blocks */
			if ((unsigned char)(*s) < ' ') { /* ctrl chars (ASCII < 32) are used to separate click events */
				ch = *s;
				*s = '\0';
				tw = TEXTW(text) - lrpad;
				drw_text(drw, m->ww - statusw + x, 0, tw, bh, 0, text, 0);
				x += tw;
				*s = ch;
				text = s + 1;
			}
		}
		tw = TEXTW(text) - lrpad + 2; /* draw the last remaining segment after the last ctrl char */
		drw_text(drw, m->ww - statusw + x, 0, tw, bh, 0, text, 0);
		tw = statusw; 
	}

	for (c = m->clients; c; c = c->next) { /* drawing tag indicators */
		occ |= c->tags == TAGMASK ? 0 : c->tags; /* if a client has all tags, skip it */
		if (c->isurgent && selmon->showtags)
			urg |= c->tags;
	}
	x = 0;
	for (i = 0; i < LENGTH(tags); i++) { /* loop over each tag */
		if(!(occ & 1 << i || m->tagset[m->seltags] & 1 << i)) /* do not draw vacant tags */
			continue;
		if (selmon->showtags) {
				w = TEXTW(tags[i]);
				drw_setscheme(drw, scheme[m->tagset[m->seltags] & 1 << i ? SchemeTagsSel : SchemeTagsNorm]);
				drw_text(drw, x, 0, w, bh, lrpad / 2, tags[i], urg & 1 << i);
				if (occ & 1 << i && selmon->showfloating) /* if tag has a win and showfloating is enabled, draw the floating indicator */
				drw_rect(drw, x + boxs, boxs, boxw, boxw,
						m == selmon && selmon->sel && selmon->sel->tags & 1 << i,
						urg & 1 << i);
				x += w; /* move cursor to the right to prepare for drawing next tag */
		}
    }
	
	/* draw layout indicator if selmon->showlayout */
	if (selmon->showlayout) {
		w = TEXTW(m->ltsymbol);
		drw_setscheme(drw, scheme[SchemeTagsNorm]);
		x = drw_text(drw, x, 0, w, bh, lrpad / 2, m->ltsymbol, 0);
	}


	if ((w = m->ww - tw - x) > bh) {
		if (m->sel && selmon->showtitle) {
			drw_setscheme(drw, scheme[m == selmon ? SchemeInfoSel : SchemeInfoNorm]);
			tlpad = MAX((m->ww - ((int)TEXTW(m->sel->name) - lrpad)) / 2 - x, lrpad / 2);
      drw_text(drw, x, 0, w, bh, tlpad, m->sel->name, 0);
			if (m->sel->isfloating && selmon->showfloating)
				drw_rect(drw, x + boxs + tlpad - lrpad / 2, boxs,
             boxw, boxw, m->sel->isfixed, 0);
		} else {
			drw_setscheme(drw, scheme[SchemeInfoNorm]);
			drw_rect(drw, x, 0, w, bh, 1, 1);
		}
	}
	drw_map(drw, m->barwin, 0, 0, m->ww, bh);
}

void
drawbars(void)
{ /* loop through every monitor to redraw statusbar */
	Monitor *m;

	for (m = mons; m; m = m->next)
		drawbar(m);
}

void
drawnotch(Client *c)
{
	unsigned int w, isz;
	int sel = (c == c->mon->sel);
	int ip;
	Clr *hi = &bezelhi[sel];
	Clr *border = &scheme[sel ? SchemeNotchSel : SchemeNotchNorm][ColBorder];

	if (!c->twin)
		return;

	w = notchwidth(c);
	drw_setscheme(drw, scheme[sel ? SchemeNotchSel : SchemeNotchNorm]);

	/* flat background fill across the whole bar */
	drw_rect(drw, 0, 0, w, bh, 1, 1);

	if (w > 2 * (unsigned int)bh) {
		/* icon slot: small unfilled outline square, not a solid block —
		 * matches wmaker's actual icon tile rather than the old chunky fill */
		isz = (bh * 42) / 100;
		ip = ((int)bh - (int)isz) / 2;
		drw_rect(drw, ip, ip, isz, isz, 0, 0);

		/* close button, plain glyph, no separate box */
		drw_text(drw, w - bh, 0, bh, bh, bh / 2 - lrpad / 4, "x", 0);
		/* title, centered (middle cell is symmetric, so this is also centered on the whole bar) */
		drw_text(drw, bh, 0, w - 2 * bh, bh, lrpad / 2, c->notchlabel, 0);

		/* cell dividers between icon/title/close: a dark border line
		 * followed by a light highlight line, matching wmaker's two-tone
		 * seam between titlebar buttons */
		XSetForeground(drw->dpy, drw->gc, border->pixel);
		XDrawLine(drw->dpy, drw->drawable, drw->gc, bh, 0, bh, (int)bh - 1);
		XDrawLine(drw->dpy, drw->drawable, drw->gc, (int)w - bh, 0, (int)w - bh, (int)bh - 1);
		XSetForeground(drw->dpy, drw->gc, hi->pixel);
		XDrawLine(drw->dpy, drw->drawable, drw->gc, bh + 1, 0, bh + 1, (int)bh - 1);
		XDrawLine(drw->dpy, drw->drawable, drw->gc, (int)w - bh + 1, 0, (int)w - bh + 1, (int)bh - 1);
	} else {
		drw_text(drw, 0, 0, w, bh, lrpad / 2, c->notchlabel, 0);
	}

	/* subtle raised-bezel highlight just inside the real window border —
	 * top + left only; the border itself (already dark) reads as the
	 * bottom/right shadow, same as wmaker's actual titlebar */
	XSetForeground(drw->dpy, drw->gc, hi->pixel);
	XDrawLine(drw->dpy, drw->drawable, drw->gc, 0, 0, (int)w - 1, 0);
	XDrawLine(drw->dpy, drw->drawable, drw->gc, 0, 0, 0, (int)bh - 1);

	drw_map(drw, c->twin, 0, 0, w, bh);
}

void
updatebezelcolors(void)
{
	drw_clr_shade(drw, &bezelhi[0], &scheme[SchemeNotchNorm][ColBg], notchbezelhi);
	drw_clr_shade(drw, &bezello[0], &scheme[SchemeNotchNorm][ColBg], notchbezello);
	drw_clr_shade(drw, &bezelhi[1], &scheme[SchemeNotchSel][ColBg], notchbezelhi);
	drw_clr_shade(drw, &bezello[1], &scheme[SchemeNotchSel][ColBg], notchbezello);
	/* classic Motif/WindowMaker dock gray — flat #AEAAAE base with a
	 * white highlight and a dark gray shadow, independent of the pywal
	 * scheme colors above (dockapp tiles get their own palette hook later) */
	drw_clr_create(drw, &dockbg, "#AEAAAE");
	drw_clr_create(drw, &dockhi, "#FFFFFF");
	drw_clr_create(drw, &docklo, "#555555");
}

/* Paints the tile behind a wrapped dockapp's content window — plain Xlib
 * calls straight onto c->win, not the shared bar `drw` pixmap (which is
 * only bh tall and too small for a ~64px dockapp tile). Flat classic
 * Motif/WindowMaker light gray, not pywal-derived yet (see updatebezelcolors()
 * — a pywal hook for this is planned separately). Single outset bevel —
 * highlight top/left, shadow bottom/right — the classic "raised tile"
 * look real WindowMaker dock tiles have. (Tried a second inverted ring
 * around the icon for extra depth; dropped it — highlight ended up on
 * all four sides at once between the two rings, reading as a solid
 * white outline instead of a 3D edge.) Dock tiles are always drawn in
 * the unfocused palette: dockapp rules carry .nofocus, so they're never
 * "selected" in the focus sense. Called both right after the tile is
 * first mapped and again any time it gets resized (e.g. an external
 * script wmctl-resizing it), so the bevel always matches the tile's
 * current size. */
void
drawdocktile(Client *c)
{
	GC gc;
	int W = (int)c->w, H = (int)c->h;

	if (!c->isdockapp)
		return;

	gc = XCreateGC(dpy, c->win, 0, NULL);

	XSetForeground(dpy, gc, dockbg.pixel);
	XFillRectangle(dpy, c->win, gc, 0, 0, W, H);

	XSetForeground(dpy, gc, dockhi.pixel);
	XFillRectangle(dpy, c->win, gc, 0, 0, W, 1);
	XFillRectangle(dpy, c->win, gc, 0, 0, 1, H);

	XSetForeground(dpy, gc, docklo.pixel);
	XFillRectangle(dpy, c->win, gc, 0, H - 1, W, 1);
	XFillRectangle(dpy, c->win, gc, W - 1, 0, 1, H);

	XFreeGC(dpy, gc);
}

void
drawdocktiles(void)
{
	Client *c;
	Monitor *m;

	for (m = mons; m; m = m->next)
		for (c = m->clients; c; c = c->next)
			drawdocktile(c);
}

void
drawnotches(void)
{
	Client *c;
	Monitor *m;

	if (!maximalistmode)
		return;
	for (m = mons; m; m = m->next)
		for (c = m->clients; c; c = c->next)
			drawnotch(c);
}

void
enternotify(XEvent *e)
{
	Client *c;
	Monitor *m;
	XCrossingEvent *ev = &e->xcrossing;

	if ((ev->mode != NotifyNormal || ev->detail == NotifyInferior) && ev->window != root)
		return;
	c = wintoclient(ev->window);
	m = c ? c->mon : wintomon(ev->window);
	if (!focusonhover) {
		selmon = m; /* still track which monitor the pointer is on, but never focus a window just by hovering it */
		return;
	}
	if (m != selmon) {
		unfocus(selmon->sel, 1);
		selmon = m;
	} else if (!c || c == selmon->sel)
		return;
	if (c && c->nofocus) /* hovering a nofocus client (e.g. a dockapp) should never steal focus */
		return;
	focus(c);
}

void
expose(XEvent *e)
{
	Monitor *m;
	XExposeEvent *ev = &e->xexpose;

	if (ev->count == 0 && (m = wintomon(ev->window)))
		drawbar(m);
}

void
focus(Client *c)
{ /* handling when focus shifts to a different client */
	if (!c || !ISVISIBLE(c)) /* if the target client c isn't visible, */
		for (c = selmon->stack; c && (!ISVISIBLE(c) || c->nofocus); c = c->snext); /* search the stack for the next visible, focusable one */
	if (selmon->sel && selmon->sel != c) /* if there's a selected window that is not c, */
		unfocus(selmon->sel, 0); /* unfocus it */
	if (c) {
		if (c->mon != selmon) /* if the new client c is on a different monitor, */
			selmon = c->mon; /* switch selmon (selected monitor) to that monitor */
		if (c->isurgent) /* if urgent state was marked, */
			seturgent(c, 0); /* clear urgent state */
		maybefloat(c); /* last-resort catch for a float rule that never matched at manage()-time */
		detachstack(c);
		attachstack(c); /* move c to top of the stack */
		grabbuttons(c, 1);
		XSetWindowBorder(dpy, c->win, scheme[SchemeSel][ColBorder].pixel);
		if (c->twin)
			XSetWindowBorder(dpy, c->twin, scheme[SchemeNotchSel][ColBorder].pixel);
		setfocus(c); /* inform X11 that c now has input focus */
	} else {
		XSetInputFocus(dpy, selmon->barwin, RevertToPointerRoot, CurrentTime);
		XDeleteProperty(dpy, root, netatom[NetActiveWindow]);
	}
	focusclient = c; /* keep an authoritative pointer to the window that really has input focus */
	selmon->sel = c; /* fullscreen is per-window/per-tag: focus changes (including tag switches) no longer drag a fullscreen state onto the newly focused client */
	drawbars(); /* redraw statusbar */
	drawnotches();
}

/* there are some broken focus acquiring clients needing extra handling */
void
focusin(XEvent *e)
{ /* when a window receives focus */
	XFocusChangeEvent *ev = &e->xfocus;

	if (selmon->sel && ev->window != selmon->sel->win)
		setfocus(selmon->sel);
}

void
focusmaster(const Arg *arg)
{
	Client *master;

	if (selmon->nmaster > 1)
		return;
	if (!selmon->sel || (selmon->sel->isfullscreen && lockfullscreen))
		return;

	master = nexttiled(selmon->clients);

	if (!master)
		return;

	int i;
	for (i = 0; !(selmon->tagset[selmon->seltags] & 1 << i); i++);
	i++;

	if (selmon->sel == master) {
		if (selmon->tagmarked[i] && ISVISIBLE(selmon->tagmarked[i]))
			focus(selmon->tagmarked[i]);
	} else {
		selmon->tagmarked[i] = selmon->sel;
		focus(master);
	}
}

void
focusmon(const Arg *arg)
{
	Monitor *m;

	if (!mons->next)
		return;
	if ((m = dirtomon(arg->i)) == selmon)
		return;
	unfocus(selmon->sel, 0);
	XWarpPointer(dpy, None, m->barwin, 0, 0, 0, 0, m->mw / 2, m->mh / 2);
	selmon = m;
	focus(NULL);
}

void
focusstack(const Arg *arg)
{
	int i = stackpos(arg);
	Client *c, *p;
 
	if(i < 0)
		return;
	for(p = NULL, c = selmon->clients; c && (i || !ISFOCUSABLE(c));
	    i -= ISFOCUSABLE(c) ? 1 : 0, p = c, c = c->next);
	focus(c ? c : p);
	restack(selmon);
}

Atom
getatomprop(Client *c, Atom prop)
{
	int di;
	unsigned long dl;
	unsigned char *p = NULL;
	Atom da, atom = None;

	if (XGetWindowProperty(dpy, c->win, prop, 0L, sizeof atom, False, XA_ATOM,
		&da, &di, &dl, &dl, &p) == Success && p) {
		atom = *(Atom *)p;
		XFree(p);
	}
	return atom;
}


pid_t
getstatusbarpid(void)
{
	char buf[32], *str = buf, *c;
	FILE *fp;

	if (statuspid > 0) {
		snprintf(buf, sizeof(buf), "/proc/%u/cmdline", statuspid);
		if ((fp = fopen(buf, "r"))) {
			fgets(buf, sizeof(buf), fp);
			while ((c = strchr(str, '/')))
				str = c + 1;
			fclose(fp);
			if (!strcmp(str, STATUSBAR))
				return statuspid;
		}
	}

#ifdef __FreeBSD__
	if (!(fp = popen("pgrep "STATUSBAR, "r")))
#else
	if (!(fp = popen("pidof -s "STATUSBAR, "r")))
#endif
		return -1;


	fgets(buf, sizeof(buf), fp);
	pclose(fp);
	return strtol(buf, NULL, 10);
}


int
getrootptr(int *x, int *y)
{
	int di;
	unsigned int dui;
	Window dummy;

	return XQueryPointer(dpy, root, &dummy, &dummy, x, y, &di, &di, &dui);
}

long
getstate(Window w)
{
	int format;
	long result = -1;
	unsigned char *p = NULL;
	unsigned long n, extra;
	Atom real;

	if (XGetWindowProperty(dpy, w, wmatom[WMState], 0L, 2L, False, wmatom[WMState],
		&real, &format, &n, &extra, (unsigned char **)&p) != Success)
		return -1;
	if (n != 0)
		result = *p;
	XFree(p);
	return result;
}

int
gettextprop(Window w, Atom atom, char *text, unsigned int size)
{
	char **list = NULL;
	int n;
	XTextProperty name;

	if (!text || size == 0)
		return 0;
	text[0] = '\0';
	if (!XGetTextProperty(dpy, w, &name, atom) || !name.nitems)
		return 0;
	if (name.encoding == XA_STRING) {
		strncpy(text, (char *)name.value, size - 1);
	} else if (XmbTextPropertyToTextList(dpy, &name, &list, &n) >= Success && n > 0 && *list) {
		strncpy(text, *list, size - 1);
		XFreeStringList(list);
	}
	text[size - 1] = '\0';
	XFree(name.value);
	return 1;
}

void
grabbuttons(Client *c, int focused)
{
	updatenumlockmask();
	{
		unsigned int i, j;
		unsigned int modifiers[] = { 0, LockMask, numlockmask, numlockmask|LockMask };
		XUngrabButton(dpy, AnyButton, AnyModifier, c->win);
		if (!focused)
			XGrabButton(dpy, AnyButton, AnyModifier, c->win, False,
				BUTTONMASK, GrabModeSync, GrabModeSync, None, None);
		for (i = 0; i < LENGTH(buttons); i++)
			if (buttons[i].click == ClkClientWin)
				for (j = 0; j < LENGTH(modifiers); j++)
					XGrabButton(dpy, buttons[i].button,
						buttons[i].mask | modifiers[j],
						c->win, False, BUTTONMASK,
						GrabModeAsync, GrabModeSync, None, None);
	}
}

void
grabkeys(void)
{
	updatenumlockmask();
	{
		unsigned int i, j, k;
		unsigned int modifiers[] = { 0, LockMask, numlockmask, numlockmask|LockMask };
		int start, end, skip;
		KeySym *syms;

		XUngrabKey(dpy, AnyKey, AnyModifier, root);
		XDisplayKeycodes(dpy, &start, &end);
		syms = XGetKeyboardMapping(dpy, start, end - start + 1, &skip);
		if (!syms)
			return;
		for (k = start; k <= end; k++)
			for (i = 0; i < LENGTH(keys); i++)
				/* skip modifier codes, we do that ourselves */
				if (keys[i].keysym == syms[(k - start) * skip])
					for (j = 0; j < LENGTH(modifiers); j++)
						XGrabKey(dpy, k,
							 keys[i].mod | modifiers[j],
							 root, True,
							 GrabModeAsync, GrabModeAsync);
		XFree(syms);
	}
}

void
incnmaster(const Arg *arg)
{
	selmon->nmaster = MAX(selmon->nmaster + arg->i, 0);
	arrange(selmon);
}

#ifdef XINERAMA
static int
isuniquegeom(XineramaScreenInfo *unique, size_t n, XineramaScreenInfo *info)
{
	while (n--)
		if (unique[n].x_org == info->x_org && unique[n].y_org == info->y_org
		&& unique[n].width == info->width && unique[n].height == info->height)
			return 0;
	return 1;
}
#endif /* XINERAMA */

void
keypress(XEvent *e) /* receives a keyboard press XEvent from X11 */
{
	unsigned int i; /* will loop over keybinds */
	KeySym keysym; /* symbolic name, like XK_b or XK_space */
	XKeyEvent *ev; /* pointer to the key event data */

	ev = &e->xkey; /* grabs the XKeyEvent from XEvent */
	keysym = XKeycodeToKeysym(dpy, (KeyCode)ev->keycode, 0); /* translates raw keycode into symbolic keysym */
	for (i = 0; i < LENGTH(keys); i++) /* loop thru all binds in keys[] (config.h) */
		if (keysym == keys[i].keysym
		&& CLEANMASK(keys[i].mod) == CLEANMASK(ev->state)
		&& keys[i].func) /* check that a pointer function exists */
			keys[i].func(&(keys[i].arg)); /* if the pressed key matches a bind, call the function associated w/ that bind */
}

void
killthis(Client *c) {
	if (c->nokill)
		return;
	if (!sendevent(c, wmatom[WMDelete])) {
		XGrabServer(dpy);
		XSetErrorHandler(xerrordummy);
		XSetCloseDownMode(dpy, DestroyAll);
		XKillClient(dpy, c->win);
		XSync(dpy, False);
		XSetErrorHandler(xerror);
		XUngrabServer(dpy);
	}
}

void
killclient(const Arg *arg)
{
    Client *c;

	if (!selmon->sel)
		return;

    if (!arg->ui || arg->ui == 0) {
        killthis(selmon->sel);
        return;
    }

    for (c = selmon->clients; c; c = c->next) {
        if (!ISVISIBLE(c) || (arg->ui == 1 && c == selmon->sel))
            continue;
        killthis(c);
    }
}

void
loadxrdb(void)
{
  Display *display;
  char * resm;
  XrmDatabase xrdb;
  char *type;
  XrmValue value;

  display = XOpenDisplay(NULL);

  if (display != NULL) {
    resm = XResourceManagerString(display);

    if (resm != NULL) {
      xrdb = XrmGetStringDatabase(resm);

      if (xrdb != NULL) {
        XRDB_LOAD_COLOR("dwm.normbordercolor", normbordercolor);
        XRDB_LOAD_COLOR("dwm.normbgcolor", normbgcolor);
        XRDB_LOAD_COLOR("dwm.normfgcolor", normfgcolor);
        XRDB_LOAD_COLOR("dwm.selbordercolor", selbordercolor);
        XRDB_LOAD_COLOR("dwm.selbgcolor", selbgcolor);
        XRDB_LOAD_COLOR("dwm.selfgcolor", selfgcolor);
        XRDB_LOAD_COLOR("*.background", termbgcolor); /* same resource terminals read, so the unfocused notch matches terminal bg exactly */
      }
    }
  }

  XCloseDisplay(display);
}

/* Apply the saved transparency state (85% when transparent, 100% when
 * opaque) to newly managed kitty/st windows, mirroring what the
 * toggle-kitty-opacity script does. State comes from the same files
 * emacs reads. */
void
applyopacity(Client *c)
{
	FILE *f;
	unsigned long opacity;
	const char *class, *instance;
	XClassHint ch = { NULL, NULL };

	if (!c)
		return;
	XGetClassHint(dpy, c->win, &ch);
	class    = ch.res_class ? ch.res_class : broken;
	instance = ch.res_name  ? ch.res_name  : broken;
	if (!strstr(class, "kitty") && !strstr(instance, "kitty")) {
		if (ch.res_class)
			XFree(ch.res_class);
		if (ch.res_name)
			XFree(ch.res_name);
		return;
	}
	if (ch.res_class)
		XFree(ch.res_class);
	if (ch.res_name)
		XFree(ch.res_name);

	opacity = 85UL * 42949672; /* default: transparent */
	f = fopen("/tmp/transparency-state", "r");
	if (f) {
		char buf[32];
		if (fgets(buf, sizeof buf, f) && strstr(buf, "opaque"))
			opacity = 100UL * 42949672;
		fclose(f);
	}
	XChangeProperty(dpy, c->win, XInternAtom(dpy, "_NET_WM_WINDOW_OPACITY", False),
	                XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&opacity, 1);
}

void
manage(Window w, XWindowAttributes *wa)
{ /* after a window is passed from maprequest, manage determines how to treat it and add it to the stack */
	Client *c, *t = NULL, *term = NULL;
	Window trans = None;
	XWindowChanges wc;
	XWindowAttributes contentwa;
	Window content = None;

	/* DockApp tiles: any window caught by a .isdockapp rule gets wrapped
	 * in our own bezeled background tile (drawdocktile() paints it once
	 * mapped below). Content is the app's XWMHints icon_window if it set
	 * one (real WindowMaker dockapp binaries), otherwise the window
	 * itself (our own PywalDock-toolkit apps, which have no icon_window
	 * and draw straight to their own top-level window). The tile is
	 * auto-sized to content + 2*dockapppad on each side, so non-square
	 * apps still get a snug frame. We copy the original window's
	 * WM_CLASS onto the tile so external tools (wmctl, our own
	 * positioning script) can still find it by class/instance after the
	 * reparent — without this the tile is anonymous and un-findable.
	 * We never touch position/size ourselves beyond this initial wrap;
	 * an external script owns all dock layout. */
	if (matchdockapprule(w)) {
		XWMHints *dwmh = XGetWMHints(dpy, w);
		if (dwmh) {
			if ((dwmh->flags & IconWindowHint) && dwmh->icon_window != None
			&& XGetWindowAttributes(dpy, dwmh->icon_window, &contentwa))
				content = dwmh->icon_window;
			XFree(dwmh);
		}
		if (content == None) {
			content = w;    /* no icon_window: the app's own window is the content */
			contentwa = *wa;
		}
	}

	if (content != None) {
		XClassHint ch = { NULL, NULL };
		Window tile = XCreateSimpleWindow(dpy, root, contentwa.x, contentwa.y,
			contentwa.width + 2 * dockapppad, contentwa.height + 2 * dockapppad, 0, 0, 0);
		if (XGetClassHint(dpy, w, &ch)) {
			XSetClassHint(dpy, tile, &ch);
			if (ch.res_class)
				XFree(ch.res_class);
			if (ch.res_name)
				XFree(ch.res_name);
		}
		XSelectInput(dpy, content, StructureNotifyMask); /* so we hear about it when the app closes */
		XReparentWindow(dpy, content, tile, dockapppad, dockapppad);
		XMapWindow(dpy, content);
		contentwa.width  += 2 * dockapppad;
		contentwa.height += 2 * dockapppad;
		contentwa.border_width = 0;
		w = tile;
		wa = &contentwa;
	}

	c = ecalloc(1, sizeof(Client)); /* allocate and initialize a new Client struct to represent the window */
	c->win = w;
	c->order = spawnseq++; /* stamp spawn order so istop windows can rank oldest-vs-newest */
	c->isdockapp = content != None;
	c->dockicon = content;
	c->pid = winpid(w); /* pid used for things like swallowing */
	/* geometry using XWindowAttributes */
	c->x = c->oldx = wa->x;
	c->y = c->oldy = wa->y;
	c->w = c->oldw = wa->width;
	c->h = c->oldh = wa->height;
	c->oldbw = wa->border_width;
	c->initx = wa->x;
	c->inity = wa->y;
	c->initw = wa->width;
	c->inith = wa->height;

	updatetitle(c); /* grabs title */
	if (XGetTransientForHint(dpy, w, &trans) && (t = wintoclient(trans))) { /* if transient, it inherits tags+mon of parent */
		c->mon = t->mon;
		c->tags = t->tags;
	} else {
		c->mon = selmon; /* assigns to selected monitor */
		term = termforwin(c); /* tries to find a terminal for swallowing */
		applyrules(c); /* apply any matching tag rules from config.h */
	}
	{ /* if this window survived a dwm restart, restore which monitor it was on */
		Atom type;
		int format;
		unsigned long nitems, extra;
		unsigned char *data = NULL;
		if (XGetWindowProperty(dpy, w, monatom, 0, 1, False, XA_CARDINAL,
			&type, &format, &nitems, &extra, &data) == Success && data) {
			if (nitems) {
				Monitor *m;
				for (m = mons; m && m->num != *(long *)data; m = m->next);
				if (m) /* only if that monitor still exists, else keep the fallback (selmon) */
					c->mon = m;
			}
			XFree(data);
		}
	}
	{ /* if this window survived a dwm restart, restore whatever tag it was on before */
		Atom type;
		int format;
		unsigned long nitems, extra;
		unsigned char *data = NULL;
		if (XGetWindowProperty(dpy, w, tagsatom, 0, 1, False, XA_CARDINAL,
			&type, &format, &nitems, &extra, &data) == Success && data) {
			if (nitems && (*(long *)data & TAGMASK))
				c->tags = *(long *)data & TAGMASK;
			XFree(data);
		}
	}
	{ /* same for floating state + geometry, so this window lands right back where it was instead of snapping into the tile grid */
		Atom type;
		int format;
		unsigned long nitems, extra;
		unsigned char *data = NULL;
		if (XGetWindowProperty(dpy, w, stateatom, 0, 5, False, XA_CARDINAL,
			&type, &format, &nitems, &extra, &data) == Success && data) {
			if (nitems == 5) {
				long *sd = (long *)data;
				c->isfloating = sd[0];
				c->x = sd[1];
				c->y = sd[2];
				c->w = sd[3];
				c->h = sd[4];
			}
			XFree(data);
		}
	}
	if (!c->isfloating)
		c->isfloating = c->oldstate = trans != None || c->isfixed;
	c->wasfloating = c->isfloating;
	if (maximalistmode && !c->isfullscreen && !c->nomaximalist)
		c->isfloating = 1;
		/* ensure window fits to visible bounds of monitor — reserve the
		 * dock column on the right while Maximalist Mode is active, same
		 * as movecorner()/resizemaximalist() do, so new windows don't
		 * spawn under/behind it. Dockapp tiles themselves are exempt —
		 * their position is externally managed (see manage() above). */
	{
	int rightclear = (maximalistmode && !c->isdockapp) ? dockclear(c->mon) : 0;
	if (c->x + WIDTH(c) > c->mon->wx + c->mon->ww - rightclear)
		c->x = c->mon->wx + c->mon->ww - rightclear - WIDTH(c);
	if (c->y + HEIGHT(c) > c->mon->wy + c->mon->wh)
		c->y = c->mon->wy + c->mon->wh - HEIGHT(c);
	c->x = MAX(c->x, c->mon->wx);
	c->y = MAX(c->y, c->mon->wy);

	/* center floating windows (never dockapps — those are placed externally) */
	if (c->isfloating && !c->isdockapp && wa->x == 0 && wa->y == 0) {
		c->x = c->mon->wx + (c->mon->ww - rightclear - WIDTH(c)) / 2;
		c->y = c->mon->wy + (c->mon->wh - HEIGHT(c)) / 2;
	}
	}

	/* spawn-at-max-size (toggled with Win+Alt+M): when Maximalist Mode is on and
	 * the toggle is enabled, override the requested geometry with the maximum
	 * usable size — the same bounds resizemaximalist() caps out at when you
	 * grow a window with mod+shift+m, including gaps and dock clearance. This is
	 * computed directly, no fake keypresses involved. */
	if (spawnmax && maximalistmode && !c->isfullscreen && !c->nomaximalist && !c->isdockapp) {
		int maxw, maxh, topmargin;
		topmargin = gappov + bh + 2 * (int)maximalistborderpx;
		maxw = MAX(c->mon->ww - 2 * gappoh - dockclear(c->mon), 1);
		maxh = MAX(c->mon->wh - topmargin - gappov, 1);
		c->w = maxw;
		c->h = maxh;
		c->x = c->mon->wx + (c->mon->ww - dockclear(c->mon) - maxw) / 2;
		c->y = c->mon->wy + topmargin + (MAX(c->mon->wh - topmargin - gappov, 1) - maxh) / 2;
	}

	c->bw = borderpx;
	if (c->isdockapp)
		c->bw = 0; /* our own drawn tile bezel is the frame — an extra WM border would double it up */
	if (maximalistmode && !c->isfullscreen && !c->nomaximalist) {
		c->premaxbw = c->bw;
		c->bw = 0;
	}

	wc.border_width = c->bw;
	XConfigureWindow(dpy, w, CWBorderWidth, &wc);
	XSetWindowBorder(dpy, w, scheme[SchemeNorm][ColBorder].pixel);
	configure(c); /* propagates border_width, if size doesn't change */
	maybefloat(c); /* last chance to catch a late-arriving class hint before the notch would otherwise get created */
	createnotch(c);
	ensurenotchroom(c); /* spawn/center math above doesn't reserve bar/notch space, so push down if it landed too high */
	updatewindowtype(c);
	updatesizehints(c);
	updatewmhints(c);
	XSelectInput(dpy, w, EnterWindowMask|FocusChangeMask|PropertyChangeMask|StructureNotifyMask);
	grabbuttons(c, 0);
	if (c->isfloating) {
		if (c->alwaysbelow)
			XLowerWindow(dpy, c->win);
		else
			XRaiseWindow(dpy, c->win);
	}
	attach(c); /* add to the monitor's client list */
	attachstack(c); /* add it to the stack */
	XChangeProperty(dpy, root, netatom[NetClientList], XA_WINDOW, 32, PropModeAppend, /* add to X11 client list */
		(unsigned char *) &(c->win), 1);
	XMoveResizeWindow(dpy, c->win, c->x + 2 * sw, c->y, c->w, c->h); /* some windows require this */
	setclientstate(c, NormalState);
	if(selmon->sel && selmon->sel->isfullscreen && !c->isfloating) /* if a fullscreen window was focused, toggle fullscreen */
		setfullscreen(selmon->sel, 0);
	if (!isqmmp(c)) { /* qmmp windows never steal focus on startup */
		if (c->mon == selmon)
			unfocus(selmon->sel, 0); /* unfocus other monitor if new window is on current monitor */
		c->mon->sel = c;
	}
	arrange(c->mon); /* recalc based on layout */
	applyopacity(c); /* set saved transparency on new kitty/st windows */
	XMapWindow(dpy, c->win);
	drawdocktile(c); /* must run after the map — an unmapped window won't retain the drawing */
	if (term)
		swallow(term, c); /* if new window is child of a terminal, replace terminal (swallow) */
	if (isqmmp(c))
		focus(selmon->sel); /* keep focus on whatever was focused before qmmp appeared */
	else
		focus(NULL); /* focus the client */
}

void
mappingnotify(XEvent *e)
{ /* keyboard mapping change */
	XMappingEvent *ev = &e->xmapping;

	XRefreshKeyboardMapping(ev);
	if (ev->request == MappingKeyboard)
		grabkeys();
}

void
maprequest(XEvent *e)
{ /* window requests map */
	static XWindowAttributes wa; /* wa will now hold window attributes */
	XMapRequestEvent *ev = &e->xmaprequest;

	if (!XGetWindowAttributes(dpy, ev->window, &wa) || wa.override_redirect)
		return; /* gets window geom and data */
	if (!wintoclient(ev->window)) /* if window is not already managed by dwm */
		manage(ev->window, &wa); /* call manage to start managing it */
}

Monitor *
monofocus(void)
{ /* monitor of the window that actually has input focus; falls back to the
   * pointer-selected monitor so tag keys still work on an empty desktop */
	return focusclient ? focusclient->mon : selmon;
}

void
monocle(Monitor *m)
{
	unsigned int n = 0;
	Client *c;

	for (c = m->clients; c; c = c->next)
		if (ISVISIBLE(c))
			n++;
	if (n > 0) /* override layout symbol */
		snprintf(m->ltsymbol, sizeof m->ltsymbol, "[%d]", n);
	for (c = nexttiled(m->clients); c; c = nexttiled(c->next))
		resize(c, m->wx, m->wy, m->ww - 2 * c->bw, m->wh - 2 * c->bw, 0);
}

void
motionnotify(XEvent *e)
{
	static Monitor *mon = NULL;
	Monitor *m;
	XMotionEvent *ev = &e->xmotion;

	if (ev->window != root)
		return;
	if ((m = recttomon(ev->x_root, ev->y_root, 1, 1)) != mon && mon) {
		unfocus(selmon->sel, 1);
		selmon = m;
		focus(NULL);
	}
	mon = m;
}

void
movemouse(const Arg *arg)
{
	int x, y, ocx, ocy, nx, ny;
	Client *c;
	Monitor *m;
	XEvent ev;
	Time lasttime = 0;

	if (!(c = selmon->sel))
		return;
	if (c->isfullscreen) /* no support moving fullscreen windows by mouse */
		return;
	restack(selmon);
	ocx = c->x;
	ocy = c->y;
	if (XGrabPointer(dpy, root, False, MOUSEMASK, GrabModeAsync, GrabModeAsync,
		None, cursor[CurMove]->cursor, CurrentTime) != GrabSuccess)
		return;
	if (!getrootptr(&x, &y))
		return;
	do {
		XMaskEvent(dpy, MOUSEMASK|ExposureMask|SubstructureRedirectMask, &ev);
		switch(ev.type) {
		case ConfigureRequest:
		case Expose:
		case MapRequest:
			handler[ev.type](&ev);
			break;
		case MotionNotify:
			if ((ev.xmotion.time - lasttime) <= (1000 / 60))
				continue;
			lasttime = ev.xmotion.time;

			nx = ocx + (ev.xmotion.x - x);
			ny = ocy + (ev.xmotion.y - y);
			if (abs(selmon->wx - nx) < snap)
				nx = selmon->wx;
			else if (abs((selmon->wx + selmon->ww) - (nx + WIDTH(c))) < snap)
				nx = selmon->wx + selmon->ww - WIDTH(c);
			if (abs(selmon->wy - ny) < snap)
				ny = selmon->wy;
			else if (abs((selmon->wy + selmon->wh) - (ny + HEIGHT(c))) < snap)
				ny = selmon->wy + selmon->wh - HEIGHT(c);
			if (maximalistmode && c->twin && !c->isfullscreen) {
				int notchminy = c->mon->my + bh + 2 * (int)maximalistborderpx;
				if (ny < notchminy) /* keep the notch itself from being dragged off the top of the screen */
					ny = notchminy;
			}
			if (!c->isfloating && selmon->lt[selmon->sellt]->arrange
			&& (abs(nx - c->x) > snap || abs(ny - c->y) > snap))
				togglefloating(NULL);
			if (!selmon->lt[selmon->sellt]->arrange || c->isfloating)
				resize(c, nx, ny, c->w, c->h, 1);
			break;
		}
	} while (ev.type != ButtonRelease);
	XUngrabPointer(dpy, CurrentTime);
	if ((m = recttomon(c->x, c->y, c->w, c->h)) != selmon) {
		sendmon(c, m);
		selmon = m;
		focus(NULL);
	}
}

Client *
nexttiled(Client *c)
{
	for (; c && (c->isfloating || !ISVISIBLE(c)); c = c->next);
	return c;
}

void
pop(Client *c)
{
	int i;
	for (i = 0; !(selmon->tagset[selmon->seltags] & 1 << i); i++);
	i++;

	c->mon->tagmarked[i] = nexttiled(c->mon->clients);
	detach(c);
	attach(c);
	focus(c);
	arrange(c->mon);
}

void
propertynotify(XEvent *e)
{
	Client *c;
	Window trans;
	XPropertyEvent *ev = &e->xproperty;

	if ((ev->window == root) && (ev->atom == XA_WM_NAME))
		updatestatus();
	else if (ev->state == PropertyDelete)
		return; /* ignore */
	else if ((c = wintoclient(ev->window))) {
		switch(ev->atom) {
		default: break;
		case XA_WM_TRANSIENT_FOR:
			if (!c->isfloating && (XGetTransientForHint(dpy, c->win, &trans)) &&
				(c->isfloating = (wintoclient(trans)) != NULL))
				arrange(c->mon);
			break;
		case XA_WM_NORMAL_HINTS:
			c->hintsvalid = 0;
			break;
		case XA_WM_HINTS:
			updatewmhints(c);
			drawbars();
			break;
		case XA_WM_CLASS:
			maybefloat(c); /* catches apps that set WM_CLASS after mapping */
			break;
		}
		if (ev->atom == XA_WM_NAME || ev->atom == netatom[NetWMName]) {
			updatetitle(c);
			if (c == c->mon->sel && selmon->showtitle)
				drawbar(c->mon);
			if (!c->staticlabel) {
				strncpy(c->notchlabel, c->name, sizeof c->notchlabel - 1);
				c->notchlabel[sizeof c->notchlabel - 1] = '\0';
			}
			maybefloat(c); /* catches title-based rules that also arrive late */
			if (maximalistmode)
				drawnotch(c);
		}
		if (ev->atom == netatom[NetWMWindowType])
			updatewindowtype(c);
	}
}

void
pushstack(const Arg *arg) {
	int i = stackpos(arg);
	Client *sel = selmon->sel, *c, *p;

	if(i < 0)
		return;
	else if(i == 0) {
		detach(sel);
		attach(sel);
	}
	else {
		for(p = NULL, c = selmon->clients; c; p = c, c = c->next)
			if(!(i -= (ISVISIBLE(c) && c != sel)))
				break;
		c = c ? c : p;
		detach(sel);
		sel->next = c->next;
		c->next = sel;
	}
	arrange(selmon);
}

void
quit(const Arg *arg)
{
	size_t i;
	Client *c;
	Monitor *m;

	/* kill child processes (negative pid = whole process group,
	 * since autostart_exec() setsid()'s each child) */
	for (i = 0; i < autostart_len; i++) {
		if (0 < autostart_pids[i]) {
			kill(-autostart_pids[i], SIGTERM);
			waitpid(autostart_pids[i], NULL, 0);
		}
	}
	killmaximalist();

	if (arg->i) { /* restarting, not exiting: stash each client's tag on its own window to survive the re-exec */
		long data;
		long viewdata[32];
		long statedata[5];
		long orderdata, order = 0;
		int n = 0;
		for (m = mons; m; m = m->next) {
			for (c = m->clients; c; c = c->next) {
				data = c->tags;
				XChangeProperty(dpy, c->win, tagsatom, XA_CARDINAL, 32,
					PropModeReplace, (unsigned char *)&data, 1);

				/* also stash which monitor this window is on, so a restart
				 * puts it back on the same screen instead of wherever the
				 * mouse happens to be */
				data = c->mon->num;
				XChangeProperty(dpy, c->win, monatom, XA_CARDINAL, 32,
					PropModeReplace, (unsigned char *)&data, 1);

				/* also stash floating state + geometry, so a manually-floated
				 * window doesn't fall back into the tiling grid on restart */
				statedata[0] = c->isfloating;
				statedata[1] = c->x;
				statedata[2] = c->y;
				statedata[3] = c->w;
				statedata[4] = c->h;
				XChangeProperty(dpy, c->win, stateatom, XA_CARDINAL, 32,
					PropModeReplace, (unsigned char *)statedata, 5);

				/* and its position in the tiling order, so master/stack
				 * roles come back the way they were instead of being
				 * rebuilt from whatever order X hands windows back in */
				orderdata = order++;
				XChangeProperty(dpy, c->win, orderatom, XA_CARDINAL, 32,
					PropModeReplace, (unsigned char *)&orderdata, 1);
			}
			if (n < 32)
				viewdata[n++] = m->tagset[m->seltags];
		}
		XChangeProperty(dpy, root, viewtagatom, XA_CARDINAL, 32,
			PropModeReplace, (unsigned char *)viewdata, n);
		XSync(dpy, False); /* force these requests out to the X server now — execvp() would otherwise wipe them unsent */
		restart = 1;
	}
	running = 0;
}

Monitor *
recttomon(int x, int y, int w, int h)
{
	Monitor *m, *r = selmon;
	int a, area = 0;

	for (m = mons; m; m = m->next)
		if ((a = INTERSECT(x, y, w, h, m)) > area) {
			area = a;
			r = m;
		}
	return r;
}

void
resize(Client *c, int x, int y, int w, int h, int interact)
{
	if (applysizehints(c, &x, &y, &w, &h, interact))
		resizeclient(c, x, y, w, h);
}

void
resizeclient(Client *c, int x, int y, int w, int h)
{
	XWindowChanges wc;

	c->oldx = c->x; c->x = wc.x = x;
	c->oldy = c->y; c->y = wc.y = y;
	c->oldw = c->w; c->w = wc.width = w;
	c->oldh = c->h; c->h = wc.height = h;
	wc.border_width = c->bw;
	if (c->isshaded)
		wc.x = WIDTH(c) * -2; /* c->x still tracks the real/logical position (so the notch follows correctly), but the actual window stays parked off-screen until unshaded */
	XConfigureWindow(dpy, c->win, CWX|CWY|CWWidth|CWHeight|CWBorderWidth, &wc);
	configure(c);
	updatenotchpos(c);
	if (maximalistmode && c->twin)
		drawnotch(c); /* redraw unconditionally — gating on width-only missed real content changes (focus/sel-state, tag moves, re-shows) that leave stale notch content behind when geometry happens to be unchanged */
}

void
resizemouse(const Arg *arg)
{
	int ocx, ocy, nw, nh;
	Client *c;
	Monitor *m;
	XEvent ev;
	Time lasttime = 0;

	if (!(c = selmon->sel))
		return;
	if (c->isfullscreen) /* no support resizing fullscreen windows by mouse */
		return;
	restack(selmon);
	ocx = c->x;
	ocy = c->y;
	if (XGrabPointer(dpy, root, False, MOUSEMASK, GrabModeAsync, GrabModeAsync,
		None, cursor[CurResize]->cursor, CurrentTime) != GrabSuccess)
		return;
	XWarpPointer(dpy, None, c->win, 0, 0, 0, 0, c->w + c->bw - 1, c->h + c->bw - 1);
	do {
		XMaskEvent(dpy, MOUSEMASK|ExposureMask|SubstructureRedirectMask, &ev);
		switch(ev.type) {
		case ConfigureRequest:
		case Expose:
		case MapRequest:
			handler[ev.type](&ev);
			break;
		case MotionNotify:
			if ((ev.xmotion.time - lasttime) <= (1000 / 60))
				continue;
			lasttime = ev.xmotion.time;

			nw = MAX(ev.xmotion.x - ocx - 2 * c->bw + 1, 1);
			nh = MAX(ev.xmotion.y - ocy - 2 * c->bw + 1, 1);
			if (c->mon->wx + nw >= selmon->wx && c->mon->wx + nw <= selmon->wx + selmon->ww
			&& c->mon->wy + nh >= selmon->wy && c->mon->wy + nh <= selmon->wy + selmon->wh)
			{
				if (!c->isfloating && selmon->lt[selmon->sellt]->arrange
				&& (abs(nw - c->w) > snap || abs(nh - c->h) > snap))
					togglefloating(NULL);
			}
			if (!selmon->lt[selmon->sellt]->arrange || c->isfloating)
				resize(c, c->x, c->y, nw, nh, 1);
			break;
		}
	} while (ev.type != ButtonRelease);
	XWarpPointer(dpy, None, c->win, 0, 0, 0, 0, c->w + c->bw - 1, c->h + c->bw - 1);
	XUngrabPointer(dpy, CurrentTime);
	while (XCheckMaskEvent(dpy, EnterWindowMask, &ev));
	if ((m = recttomon(c->x, c->y, c->w, c->h)) != selmon) {
		sendmon(c, m);
		selmon = m;
		focus(NULL);
	}
}

void
resizeedge(const Arg *arg)
{ /* keyboard edge-resize: arg->i is +/-{1,2,3,4} for the left/right/top/bottom
   * edge, positive to grow that edge outward, negative to shrink it inward */
	Client *c = selmon->sel;
	int dir, edge, grow, nx, ny, nw, nh, d;

	if (!c || c->isfullscreen)
		return;
	if (!c->isfloating && selmon->lt[selmon->sellt]->arrange)
		togglefloating(NULL); /* same auto-float dwm already does when you drag-resize a tiled window with the mouse */
	if (!c->isfloating)
		return; /* still tiled (no arrange fn to float out of) - nothing sensible to resize */

	dir = arg->i;
	grow = dir > 0;
	edge = grow ? dir : -dir;
	nx = c->x; ny = c->y; nw = c->w; nh = c->h;

	switch (edge) {
	case 1: /* left edge */
		if (grow) {
			nx -= resizestep;
			nw += resizestep;
		} else {
			d = MIN(resizestep, nw - 1);
			nx += d;
			nw -= d;
		}
		break;
	case 2: /* right edge */
		nw = grow ? nw + resizestep : MAX(nw - resizestep, 1);
		break;
	case 3: /* top edge */
		if (grow) {
			ny -= resizestep;
			nh += resizestep;
		} else {
			d = MIN(resizestep, nh - 1);
			ny += d;
			nh -= d;
		}
		break;
	case 4: /* bottom edge */
		nh = grow ? nh + resizestep : MAX(nh - resizestep, 1);
		break;
	default:
		return;
	}
	resize(c, nx, ny, nw, nh, 1);
}

void
restack(Monitor *m)
{
	Client *c;
	XEvent ev;
	XWindowChanges wc;

	drawbar(m);
	if (!m->sel)
		return;
	if (m->sel->isfloating || !m->lt[m->sellt]->arrange) {
		if (m->sel->alwaysbelow)
			XLowerWindow(dpy, m->sel->win);
		else {
			XRaiseWindow(dpy, m->sel->win);
			if (m->sel->twin)
				XRaiseWindow(dpy, m->sel->twin); /* keep the focused window's notch on top too, not just the window itself */
		}
	}
	if (m->lt[m->sellt]->arrange) {
		wc.stack_mode = Below;
		wc.sibling = m->barwin;
		for (c = m->stack; c; c = c->snext)
			if (!c->isfloating && ISVISIBLE(c)) {
				XConfigureWindow(dpy, c->win, CWSibling|CWStackMode, &wc);
				wc.sibling = c->win;
			}
	}
	/* .istop windows are always drawn above everything else. When several of
	 * them exist, the one spawned earliest is stacked lowest and each newer
	 * one lands on top of it, so a new istop window always wins. Raised last
	 * here so they sit above the focused window too. */
	{
		Client *top[64], *tmp;
		int n = 0, i, j;
		for (c = m->clients; c; c = c->next)
			if (c->istop && ISVISIBLE(c) && n < (int)LENGTH(top))
				top[n++] = c;
		for (i = 1; i < n; i++) { /* insertion sort ascending by spawn order */
			tmp = top[i];
			for (j = i; j > 0 && top[j - 1]->order > tmp->order; j--)
				top[j] = top[j - 1];
			top[j] = tmp;
		}
		for (i = 0; i < n; i++) {
			XRaiseWindow(dpy, top[i]->win);
			if (top[i]->twin)
				XRaiseWindow(dpy, top[i]->twin);
		}
	}
	XSync(dpy, False);
	while (XCheckMaskEvent(dpy, EnterWindowMask, &ev));
}

void
run(void)
{
	XEvent ev; /* store any type of X11 event received - keypress, mouse, etc. */
	/* main event loop */
	XSync(dpy, False); /* all pending X11 requests sent to X server */
	while (running && !XNextEvent(dpy, &ev)) /* keep running while dwm is supposed to be running, and keep handling events from X */
		if (handler[ev.type]) /* check if there's a handler for the event type */
			handler[ev.type](&ev); /* call that handler and pass it the event data */
}

void
scan(void)
{
	unsigned int i, num;
	Window d1, d2, *wins = NULL;
	XWindowAttributes wa;

	if (XQueryTree(dpy, root, &d1, &d2, &wins, &num)) {
		for (i = 0; i < num; i++) {
			if (!XGetWindowAttributes(dpy, wins[i], &wa)
			|| wa.override_redirect || XGetTransientForHint(dpy, wins[i], &d1))
				continue;
			if (wa.map_state == IsViewable || getstate(wins[i]) == IconicState)
				manage(wins[i], &wa);
		}
		for (i = 0; i < num; i++) { /* now the transients */
			if (!XGetWindowAttributes(dpy, wins[i], &wa))
				continue;
			if (XGetTransientForHint(dpy, wins[i], &d1)
			&& (wa.map_state == IsViewable || getstate(wins[i]) == IconicState))
				manage(wins[i], &wa);
		}
		if (wins)
			XFree(wins);
	}
}

void
sendmon(Client *c, Monitor *m)
{
	if (c->mon == m)
		return;
	unfocus(c, 1);
	detach(c);
	detachstack(c);
	c->mon = m;
	c->tags = m->tagset[m->seltags]; /* assign tags of target monitor */
	if (c->issticky)
		c->tags = TAGMASK; /* keep sticky windows (e.g. dockapps) sticky across the move */
	attach(c);
	attachstack(c);
	if (c->isfloating && !c->isfullscreen) {
		/* the window kept its old absolute position, which can land it on the
		 * edge (or off) the new monitor — recenter it the same way manage()
		 * does on spawn, reserving the dock column only where it exists */
		resize(c, m->wx + (m->ww - dockclear(m) - WIDTH(c)) / 2,
			m->wy + (m->wh - HEIGHT(c)) / 2, c->w, c->h, 0);
		ensurenotchroom(c);
	}
	focus(NULL);
	arrange(NULL);
}

void
setclientstate(Client *c, long state)
{
	long data[] = { state, None };

	XChangeProperty(dpy, c->win, wmatom[WMState], wmatom[WMState], 32,
		PropModeReplace, (unsigned char *)data, 2);
}

int
sendevent(Client *c, Atom proto)
{
	int n;
	Atom *protocols;
	int exists = 0;
	XEvent ev;

	if (XGetWMProtocols(dpy, c->win, &protocols, &n)) {
		while (!exists && n--)
			exists = protocols[n] == proto;
		XFree(protocols);
	}
	if (exists) {
		ev.type = ClientMessage;
		ev.xclient.window = c->win;
		ev.xclient.message_type = wmatom[WMProtocols];
		ev.xclient.format = 32;
		ev.xclient.data.l[0] = proto;
		ev.xclient.data.l[1] = CurrentTime;
		XSendEvent(dpy, c->win, False, NoEventMask, &ev);
	}
	return exists;
}

void
setfocus(Client *c)
{
	if (!c->neverfocus) {
		XSetInputFocus(dpy, c->win, RevertToPointerRoot, CurrentTime);
		XChangeProperty(dpy, root, netatom[NetActiveWindow],
			XA_WINDOW, 32, PropModeReplace,
			(unsigned char *) &(c->win), 1);
	}
	sendevent(c, wmatom[WMTakeFocus]);
}

void
setfullscreen(Client *c, int fullscreen)
{
	if (c->nofullscreen)
		return;
	if (fullscreen && !c->isfullscreen) {
		XChangeProperty(dpy, c->win, netatom[NetWMState], XA_ATOM, 32,
			PropModeReplace, (unsigned char*)&netatom[NetWMFullscreen], 1);
		c->isfullscreen = 1;
		if (maximalistmode && c->twin) /* hide the notch while fullscreen in Maximalist Mode */
			XUnmapWindow(dpy, c->twin);
		c->oldstate = c->isfloating;
		c->oldbw = c->bw;
		c->bw = 0;
		c->isfloating = 1;
		resizeclient(c, c->mon->mx, c->mon->my, c->mon->mw, c->mon->mh);
		XRaiseWindow(dpy, c->win);
	} else if (!fullscreen && c->isfullscreen){
		XChangeProperty(dpy, c->win, netatom[NetWMState], XA_ATOM, 32,
			PropModeReplace, (unsigned char*)0, 0);
		c->isfullscreen = 0;
		if (maximalistmode && c->twin) /* restore the notch when leaving fullscreen in Maximalist Mode */
			XMapRaised(dpy, c->twin);
		c->isfloating = c->oldstate;
		c->bw = c->oldbw;
		c->x = c->oldx;
		c->y = c->oldy;
		c->w = c->oldw;
		c->h = c->oldh;
		resizeclient(c, c->x, c->y, c->w, c->h);
		if (c->twin) /* notch content is stale from being hidden behind the fullscreen window; resizeclient()'s redraw only fires when width changed, which it usually hasn't here */
			drawnotch(c);
		arrange(c->mon);
	}
}



void
	 setsticky(Client *c, int sticky)
	 {

		 if(sticky && !c->issticky) {
			 XChangeProperty(dpy, c->win, netatom[NetWMState], XA_ATOM, 32,
					 PropModeReplace, (unsigned char *) &netatom[NetWMSticky], 1);
			 c->issticky = 1;
		 } else if(!sticky && c->issticky){
			 XChangeProperty(dpy, c->win, netatom[NetWMState], XA_ATOM, 32,
					 PropModeReplace, (unsigned char *)0, 0);
			 c->issticky = 0;
			 arrange(c->mon);
		 }
	 }


void
setlayout(const Arg *arg)
{
	if (!arg || !arg->v || arg->v != selmon->lt[selmon->sellt])
		selmon->sellt ^= 1;
	if (arg && arg->v)
		selmon->lt[selmon->sellt] = (Layout *)arg->v;
	strncpy(selmon->ltsymbol, selmon->lt[selmon->sellt]->symbol, sizeof selmon->ltsymbol);
	if (selmon->sel)
		arrange(selmon);
	else
		drawbar(selmon);
}

/* arg > 1.0 will set mfact absolutely */
void
setmfact(const Arg *arg)
{
	float f;

	if (!arg || !selmon->lt[selmon->sellt]->arrange)
		return;
	f = arg->f < 1.0 ? arg->f + selmon->mfact : arg->f - 1.0;
	if (f < 0.05 || f > 0.95)
		return;
	selmon->mfact = f;
	arrange(selmon);
}

void
movecorner(const Arg *arg)
{
	Client *c = selmon->sel;
	Monitor *m;
	int x, y, topmargin;

	if (!maximalistmode || !c || c->isfullscreen) {
		setmfact(arg); /* outside Maximalist Mode this key still resizes the master area as normal */
		return;
	}

	m = c->mon;
	/* top positions need the usual gap ABOVE the notch, plus the notch's own
	 * height+border on top of that — these stack, they aren't alternatives */
	topmargin = (int)gappov + bh + 2 * (int)maximalistborderpx;
	c->cornerpos = MOD(c->cornerpos + (arg->f > 0 ? 1 : -1), 7);

	switch (c->cornerpos) {
	case 0: /* top-left */
		x = m->wx + gappoh;
		y = m->wy + topmargin;
		break;
	case 1: /* top-right */
		x = m->wx + m->ww - (int)WIDTH(c) - gappoh - dockclear(m);
		y = m->wy + topmargin;
		break;
	case 2: /* right-center */
		x = m->wx + m->ww - (int)WIDTH(c) - gappoh - dockclear(m);
		y = m->wy + (m->wh - (int)HEIGHT(c)) / 2;
		break;
	case 3: /* bottom-right */
		x = m->wx + m->ww - (int)WIDTH(c) - gappoh - dockclear(m);
		y = m->wy + m->wh - (int)HEIGHT(c) - gappov;
		break;
	case 4: /* bottom-left */
		x = m->wx + gappoh;
		y = m->wy + m->wh - (int)HEIGHT(c) - gappov;
		break;
	case 5: /* left-center */
		x = m->wx + gappoh;
		y = m->wy + (m->wh - (int)HEIGHT(c)) / 2;
		break;
	default: /* 6: center */
		x = m->wx + (m->ww - dockclear(m) - (int)WIDTH(c)) / 2;
		y = m->wy + topmargin + (m->wh - topmargin - gappov - (int)HEIGHT(c)) / 2;
		break;
	}

	resize(c, x, y, c->w, c->h, 0);
	ensurenotchroom(c); /* safety net, in case topmargin still isn't enough for an unusually tall window */
}

void
resizemaximalist(const Arg *arg)
{
	Client *c = selmon->sel;
	Monitor *m;
	int neww, newh, newx, newy, maxw, maxh, topmargin;
	double factor;

	if (!maximalistmode || !c || c->isfullscreen)
		return;

	m = c->mon;
	topmargin = gappov + bh + 2 * (int)maximalistborderpx;
	factor = 1.0 + (arg->f > 0 ? maximalistresizestep : -maximalistresizestep);

	maxw = m->ww - 2 * gappoh - dockclear(m);
	maxh = m->wh - topmargin - gappov;

	neww = MAX((int)(c->w * factor), 1);
	newh = MAX((int)(c->h * factor), 1);
	neww = MIN(neww, MAX(maxw, 1));
	newh = MIN(newh, MAX(maxh, 1));

	/* re-center within the usable area (monitor minus dock column/notch margin) */
	newx = m->wx + (m->ww - dockclear(m) - neww) / 2;
	newy = m->wy + topmargin + (maxh - newh) / 2;

	resize(c, newx, newy, neww, newh, 0);
	ensurenotchroom(c); /* safety net, same as movecorner() */
}

void
setup(void)
{
	int i;
	XSetWindowAttributes wa;
	Atom utf8string;
	struct sigaction sa;

	/* do not transform children into zombies when they terminate */
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = SA_NOCLDSTOP | SA_NOCLDWAIT | SA_RESTART;
	sa.sa_handler = SIG_IGN;
	sigaction(SIGCHLD, &sa, NULL);

	/* clean up any zombies (inherited from .xinitrc etc) immediately */
	while (waitpid(-1, NULL, WNOHANG) > 0);

	signal(SIGHUP, sighup);
	signal(SIGTERM, sigterm);

	/* init screen */
	screen = DefaultScreen(dpy); /* gets the default screen number from the display (dpy) */
	sw = DisplayWidth(dpy, screen);
	sh = DisplayHeight(dpy, screen);
	root = RootWindow(dpy, screen); /* dwm attaches to the root window so it can recieve global events */
	drw = drw_create(dpy, screen, root, sw, sh); /* a drawing context for rendering the UI (like the bar) */
	if (!drw_fontset_create(drw, fonts, LENGTH(fonts)))
		die("no fonts could be loaded.");
	lrpad = drw->fonts->h; /* sets lrpad to the height of the font, for correct spacing in bar */
	bh = drw->fonts->h + 2;
	updategeom(); /* setting up monitor geometry, if using multiple monitors, creates a linked list of monitor structs */
	/* init X11 atoms */
	/* this is asking the X server for an atom (a unique integer) corresponding to each string */
	/* if it exists already, the atom ID is returned */
	utf8string = XInternAtom(dpy, "UTF8_STRING", False);
	wmatom[WMProtocols] = XInternAtom(dpy, "WM_PROTOCOLS", False);
	wmatom[WMDelete] = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
	wmatom[WMState] = XInternAtom(dpy, "WM_STATE", False);
	wmatom[WMTakeFocus] = XInternAtom(dpy, "WM_TAKE_FOCUS", False);
	tagsatom = XInternAtom(dpy, "_DWM_TAGS", False);
	viewtagatom = XInternAtom(dpy, "_DWM_VIEWTAG", False);
	stateatom = XInternAtom(dpy, "_DWM_STATE", False);
	monatom = XInternAtom(dpy, "_DWM_MONITOR", False);
	orderatom = XInternAtom(dpy, "_DWM_ORDER", False);
	netatom[NetActiveWindow] = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
	netatom[NetSupported] = XInternAtom(dpy, "_NET_SUPPORTED", False);
	netatom[NetWMName] = XInternAtom(dpy, "_NET_WM_NAME", False);
	netatom[NetWMState] = XInternAtom(dpy, "_NET_WM_STATE", False);
	netatom[NetWMCheck] = XInternAtom(dpy, "_NET_SUPPORTING_WM_CHECK", False);
	netatom[NetWMFullscreen] = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
	netatom[NetWMSticky] = XInternAtom(dpy, "_NET_WM_STATE_STICKY", False);
	netatom[NetWMWindowType] = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
	netatom[NetWMWindowTypeDialog] = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
	netatom[NetClientList] = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
	/* init cursors */
	cursor[CurNormal] = drw_cur_create(drw, XC_left_ptr);
	cursor[CurResize] = drw_cur_create(drw, XC_sizing);
	cursor[CurMove] = drw_cur_create(drw, XC_fleur);
	/* init appearance */
	scheme = ecalloc(LENGTH(colors), sizeof(Clr *)); /* allocates memory to set up colorschemes */
	for (i = 0; i < LENGTH(colors); i++)
		scheme[i] = drw_scm_create(drw, colors[i], 3); /* each scheme[i] corresponds to a SchemeNorm, SchemeSel, etc */
	updatebezelcolors(); /* derive the notch's highlight/shadow relief colors from the live pywal scheme */
	/* init bars */
	updatebars(); /* creates a bar window for each monitor */
	updatestatus(); /* renders the status text */
	/* supporting window for NetWMCheck */
	wmcheckwin = XCreateSimpleWindow(dpy, root, 0, 0, 1, 1, 0, 0, 0); /* a dummy window created so applications can detect the WM */
	/* setting X11 properties so applications know that dwm is the window manager, and supports EWMH hints */
	XChangeProperty(dpy, wmcheckwin, netatom[NetWMCheck], XA_WINDOW, 32,
		PropModeReplace, (unsigned char *) &wmcheckwin, 1);
	XChangeProperty(dpy, wmcheckwin, netatom[NetWMName], utf8string, 8,
		PropModeReplace, (unsigned char *) "dwm", 3);
	XChangeProperty(dpy, root, netatom[NetWMCheck], XA_WINDOW, 32,
		PropModeReplace, (unsigned char *) &wmcheckwin, 1);
	/* EWMH support per view */
	XChangeProperty(dpy, root, netatom[NetSupported], XA_ATOM, 32,
		PropModeReplace, (unsigned char *) netatom, NetLast);
	XDeleteProperty(dpy, root, netatom[NetClientList]);
	/* select events */
	wa.cursor = cursor[CurNormal]->cursor;
	wa.event_mask = SubstructureRedirectMask|SubstructureNotifyMask
		|ButtonPressMask|PointerMotionMask|EnterWindowMask
		|LeaveWindowMask|StructureNotifyMask|PropertyChangeMask|KeyPressMask; /* X11 events that dwm will listen for */
	XChangeWindowAttributes(dpy, root, CWEventMask|CWCursor, &wa); /* applies the event mask and cursor to the root window */
	XSelectInput(dpy, root, wa.event_mask);
	grabkeys(); /* register the keybinds in config.h */
	focus(NULL); /* focus needs to start cleanly */
	/* set keyboard repeat rate: 200ms delay, 50 Hz rate */
	system("xset r rate 200 50");
}

void
seturgent(Client *c, int urg)
{
	XWMHints *wmh;

	c->isurgent = urg;
	if (!(wmh = XGetWMHints(dpy, c->win)))
		return;
	wmh->flags = urg ? (wmh->flags | XUrgencyHint) : (wmh->flags & ~XUrgencyHint);
	XSetWMHints(dpy, c->win, wmh);
	XFree(wmh);
}

void
showhide(Client *c)
{
	if (!c)
		return;
	if (ISVISIBLE(c)) {
		/* show clients top down */
		XMoveWindow(dpy, c->win, c->isshaded ? WIDTH(c) * -2 : c->x, c->y);
		if (c->twin)
			XMoveWindow(dpy, c->twin, c->x, c->y - bh);
		if (!c->isshaded && (!c->mon->lt[c->mon->sellt]->arrange || c->isfloating) && !c->isfullscreen)
			resize(c, c->x, c->y, c->w, c->h, 0);
		showhide(c->snext);
	} else {
		/* hide clients bottom up */
		showhide(c->snext);
		XMoveWindow(dpy, c->win, WIDTH(c) * -2, c->y);
		if (c->twin)
			XMoveWindow(dpy, c->twin, WIDTH(c) * -2, c->y - bh);
	}
}


void
sigstatusbar(const Arg *arg)
{
	union sigval sv;

	if (!statussig)
		return;
	sv.sival_int = arg->i;
	if ((statuspid = getstatusbarpid()) <= 0)
		return;

	sigqueue(statuspid, SIGRTMIN+statussig, sv);
}


void
sighup(int unused)
{
	Arg a = {.i = 1};
	quit(&a);
}

void
sigterm(int unused)
{
	Arg a = {.i = 0};
	quit(&a);
}

void
spawn(const Arg *arg)
{ /* runs shell commands, ie. launching programs from keybinds */
	struct sigaction sa;

	if (arg->v == dmenucmd)
		dmenumon[0] = '0' + selmon->num;
	if (fork() == 0) {
		if (dpy)
			close(ConnectionNumber(dpy));
		setsid();

		sigemptyset(&sa.sa_mask);
		sa.sa_flags = 0;
		sa.sa_handler = SIG_DFL;
		sigaction(SIGCHLD, &sa, NULL);

		execvp(((char **)arg->v)[0], (char **)arg->v);
		die("dwm: execvp '%s' failed:", ((char **)arg->v)[0]);
	}
}

int
stackpos(const Arg *arg) {
	int n, i;
	Client *c, *l;

	if(!selmon->clients)
		return -1;

	if(arg->i == PREVSEL) {
		for(l = selmon->stack; l && (!ISFOCUSABLE(l) || l == selmon->sel); l = l->snext);
		if(!l)
			return -1;
		for(i = 0, c = selmon->clients; c != l; i += ISFOCUSABLE(c) ? 1 : 0, c = c->next);
		return i;
	}
	else if(ISINC(arg->i)) {
		if(!selmon->sel)
			return -1;
		for(i = 0, c = selmon->clients; c != selmon->sel; i += ISFOCUSABLE(c) ? 1 : 0, c = c->next);
		for(n = i; c; n += ISFOCUSABLE(c) ? 1 : 0, c = c->next);
		return MOD(i + GETINC(arg->i), n);
	}
	else if(arg->i < 0) {
		for(i = 0, c = selmon->clients; c; i += ISFOCUSABLE(c) ? 1 : 0, c = c->next);
		return MAX(i + arg->i, 0);
	}
	else
		return arg->i;
}

void
tag(const Arg *arg)
{
	Client *c = focusclient ? focusclient : selmon->sel;
	if (c && arg->ui & TAGMASK) {
		c->tags = arg->ui & TAGMASK;
		selmon = c->mon;
		focus(NULL);
		arrange(c->mon);
	}
}

void
spawntag(const Arg *arg)
{
	if (arg->ui & TAGMASK) {
		for (int i = LENGTH(tags); i >= 0; i--) {
			if (arg->ui & 1<<i) {
				spawn(&tagexec[i]);
				return;
			}
		}
	}
}

void
tagmon(const Arg *arg)
{
	if (!selmon->sel || !mons->next)
		return;
	sendmon(selmon->sel, dirtomon(arg->i));
}


/* layouts no longer needed here because of vanitygaps.c */

/*
void
tile(Monitor *m)
{
	unsigned int i, n, h, mw, my, ty;
	Client *c;

	for (n = 0, c = nexttiled(m->clients); c; c = nexttiled(c->next), n++);
	if (n == 0)
		return;

	if (n > m->nmaster)
		mw = m->nmaster ? m->ww * m->mfact : 0;
	else
		mw = m->ww;
	for (i = my = ty = 0, c = nexttiled(m->clients); c; c = nexttiled(c->next), i++)
		if (i < m->nmaster) {
			h = (m->wh - my) / (MIN(n, m->nmaster) - i);
			resize(c, m->wx, m->wy + my, mw - (2*c->bw), h - (2*c->bw), 0);
			if (my + HEIGHT(c) < m->wh)
				my += HEIGHT(c);
		} else {
			h = (m->wh - ty) / (n - i);
			resize(c, m->wx + mw, m->wy + ty, m->ww - mw - (2*c->bw), h - (2*c->bw), 0);
			if (ty + HEIGHT(c) < m->wh)
				ty += HEIGHT(c);
		}
}
*/

/*
void
spiral(Monitor *m)
// spiral layout for use with fullgaps, mostly works
// every iteration splits remaining space in half, altering direction
// even splits horiz, odd splits vert
// final window takes remaining area
{
	unsigned int i, n;
	int nx, ny, nw, nh;
	Client *c;

	for (n = 0, c = nexttiled(m->clients); c; c = nexttiled(c->next), n++); // loop all tiled windows
	if (n == 0) // if no tiles then exit
		return;

	nx = m->wx + m->gap->gappx; // set geometry while respecting gaps
	ny = m->wy + m->gap->gappx;
	nw = m->ww - 2 * m->gap->gappx; // double for inner gaps
	nh = m->wh - 2 * m->gap->gappx;

	for (i = 0, c = nexttiled(m->clients); c; c = nexttiled(c->next), i++) {
		if (i == n - 1) { // give the final window all remaining space
			resize(c, nx, ny, nw - 2 * c->bw, nh - 2 * c->bw, 0); // adjust size for client's border
		} else if (i % 2) { // odd indexed windows get top half (vertically)
			resize(c, nx, ny, nw - 2 * c->bw, nh / 2 - m->gap->gappx - 2 * c->bw, 0); // resize to half height minus inner gap
			ny += nh / 2 + m->gap->gappx; // move ny to next available vert space
			nh -= nh / 2 + m->gap->gappx; // reduce nh accordingly
		} else { // now deal with even index --> left half horizontally
			resize(c, nx, ny, nw / 2 - m->gap->gappx - 2 * c->bw, nh - 2 * c->bw, 0); // same logic as w/ the odds
			nx += nw / 2 + m->gap->gappx;
			nw -= nw / 2 + m->gap->gappx;
		}
	}
}
*/

void
togglebar(const Arg *arg)
{
	selmon->showbar = !selmon->showbar;
	updatebarpos(selmon);
	XMoveResizeWindow(dpy, selmon->barwin, selmon->wx, selmon->by, selmon->ww, bh);
	arrange(selmon);
}

void
togglebarcolor(const Arg *arg)
{ /* this really needs to be integrated with the other toggle bar stuff */
	Clr tmp;
	tmp = scheme[SchemeTagsNorm][ColBorder];
	scheme[SchemeTagsNorm][ColBorder] = scheme[SchemeTagsNorm][ColBg];
	scheme[SchemeTagsNorm][ColBg] = tmp;
	tmp = scheme[SchemeTagsSel][ColFg];
	scheme[SchemeTagsSel][ColFg] = scheme[SchemeTagsSel][ColBg];
	scheme[SchemeTagsSel][ColBg] = tmp;
	tmp = scheme[SchemeSel][ColFg];
	scheme[SchemeSel][ColFg] = scheme[SchemeSel][ColBg];
	scheme[SchemeSel][ColBg] = tmp;
	arrange(selmon);
}

void
togglebartags(const Arg *arg)
{
    selmon->showtags = !selmon->showtags;
	arrange(selmon);
}

void
togglebartitle(const Arg *arg)
{
    selmon->showtitle = !selmon->showtitle;
	arrange(selmon);
}

void
togglebarlt(const Arg *arg)
{
    selmon->showlayout = !selmon->showlayout;
	arrange(selmon);
}

void
togglebarstatus(const Arg *arg)
{
    selmon->showstatus = !selmon->showstatus;
	arrange(selmon);
}

void
togglebarfloat(const Arg *arg)
{
    selmon->showfloating = !selmon->showfloating;
	arrange(selmon);
}

void
togglefloating(const Arg *arg)
{
	Client *c = selmon->sel;
	Monitor *m;
	int topmargin, maxw, maxh, newx, newy;

	if (!c)
		return;
	if (c->isfullscreen) /* no support for fullscreen windows */
		return;

	if (maximalistmode && c->isfloating) { /* everything is float-forced in Maximalist Mode, so a plain float/unfloat toggle makes no sense here — use this bind as maximize/restore instead */
		m = c->mon;
		topmargin = (int)gappov + bh + 2 * (int)maximalistborderpx;
		maxw = m->ww - 2 * (int)gappoh - dockclear(m); /* leave the dock column clear on the right */
		maxh = m->wh - topmargin - (int)gappov;
		newx = m->wx + (int)gappoh;
		newy = m->wy + topmargin;

		if (c->ismaximalistzoomed) { /* already maximized: restore prior geometry */
			resize(c, c->zoomx, c->zoomy, c->zoomw, c->zoomh, 0);
			c->ismaximalistzoomed = 0;
		} else { /* not maximized: save current geometry, then fill the usable area */
			c->zoomx = c->x;
			c->zoomy = c->y;
			c->zoomw = c->w;
			c->zoomh = c->h;
			resize(c, newx, newy, MAX(maxw, 1), MAX(maxh, 1), 0);
			c->ismaximalistzoomed = 1;
		}
		ensurenotchroom(c);
		return;
	}

	c->isfloating = !c->isfloating || c->isfixed;
	if (c->isfloating)
		resize(c, c->x, c->y, c->w, c->h, 0);
	arrange(selmon);
}

void
togglesticky(const Arg *arg)
{
	if (!selmon->sel)
		return;
	setsticky(selmon->sel, !selmon->sel->issticky);
	arrange(selmon);
}

void
toggleshade(Client *c)
{
	if (!c->twin || c->isfullscreen)
		return;
	c->isshaded = !c->isshaded;
	XMoveWindow(dpy, c->win, c->isshaded ? WIDTH(c) * -2 : c->x, c->y); /* parked off-screen, never unmapped */
	XRaiseWindow(dpy, c->twin); /* stay reachable even if another window would otherwise stack over it */
}

void
keyshade(const Arg *arg)
{
	if (maximalistmode && selmon->sel)
		toggleshade(selmon->sel); /* keybind equivalent of double-clicking the notch; only works in Maximalist Mode */
}

void
togglefullscreen(const Arg *arg)
{
	if (selmon->sel){
		setfullscreen(selmon->sel, !selmon->sel->isfullscreen);
	}
}

void
togglemaximalist(const Arg *arg)
{
	Client *c;
	Monitor *m;
	XWindowChanges wc;

	maximalistmode = !maximalistmode;
	savemaximaliststate();
	if (maximalistmode)
		spawnmaximalist();
	else
		killmaximalist();

	for (m = mons; m; m = m->next) {
		for (c = m->clients; c; c = c->next) {
			if (c->nomaximalist) /* fully excluded via Rule.nomaximalist */
				continue;
			if (c->isfullscreen) /* leave fullscreen clients' bw/floating alone, just handle the notch below */
				goto notch;

			if (maximalistmode) {
				c->wasfloating = c->isfloating;
				c->isfloating = 1;
				c->premaxbw = c->bw;
				c->bw = 0;
				if (!c->wasfloating) {
					/* was tiled: keeps its tiled geometry now that it's floating,
					 * which can run under the dockapp column on the right edge.
					 * clamp it clear of that column, shrinking/re-anchoring if needed. */
					int maxx = m->wx + m->ww - dockclear(m) - gappoh;
					if (c->x + (int)WIDTH(c) > maxx) {
						int neww = maxx - c->x;
						int newx = c->x;
						if (neww < 1) {
							neww = MAX(maxx - (m->wx + gappoh), 1);
							newx = m->wx + gappoh;
						}
						resize(c, newx, c->y, neww, c->h, 0);
					}
				}
			} else {
				/* stays floating on the way back to normal mode instead of
				 * reverting to tiled, even if it was tiled before maximalist mode */
				c->isfloating = 1;
				c->bw = c->premaxbw;
			}
			wc.border_width = c->bw;
			XConfigureWindow(dpy, c->win, CWBorderWidth, &wc);

notch:
			if (!c->twin)
				continue;
			XSetWindowBorder(dpy, c->twin, scheme[c == c->mon->sel ? SchemeNotchSel : SchemeNotchNorm][ColBorder].pixel);
			if (maximalistmode && !c->isfullscreen) {
				ensurenotchroom(c);
				XMapRaised(dpy, c->twin);
			} else {
				XUnmapWindow(dpy, c->twin);
			}
		}
		if (maximalistmode) {
			m->premaxshowbar = m->showbar;
			m->showbar = 0;
		} else {
			m->showbar = m->premaxshowbar;
		}
		updatebarpos(m);
		XMoveResizeWindow(dpy, m->barwin, m->wx, m->by, m->ww, bh);
		arrange(m);
	}
	focus(selmon->sel);
	drawnotches();
}

void
spawnmaximalist(void)
{
	struct sigaction sa;

	if (maximalistpid > 0)
		return; /* already running */
	if ((maximalistpid = fork()) == 0) {
		if (dpy)
			close(ConnectionNumber(dpy));
		setsid();

		sigemptyset(&sa.sa_mask);
		sa.sa_flags = 0;
		sa.sa_handler = SIG_DFL;
		sigaction(SIGCHLD, &sa, NULL);

		execvp(((char **)maximalistcmd)[0], (char **)maximalistcmd);
		fprintf(stderr, "dwm: execvp %s\n", ((char **)maximalistcmd)[0]);
		perror(" failed");
		_exit(EXIT_FAILURE);
	}
}

void
killmaximalist(void)
{
	if (maximalistpid <= 0)
		return;
	kill(-maximalistpid, SIGTERM); /* setsid()'d, so this reaches its whole process group */
	waitpid(maximalistpid, NULL, 0);
	maximalistpid = -1;
}

void
mkdirp(char *path)
{
	char *p;

	for (p = path + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = '\0';
		mkdir(path, 0755); /* best-effort: ignore EEXIST/errors at each level */
		*p = '/';
	}
	mkdir(path, 0755);
}

void
savemaximaliststate(void)
{
	char dir[512];
	char *slash;
	FILE *f;

	strncpy(dir, maximaliststatefile, sizeof dir - 1);
	dir[sizeof dir - 1] = '\0';
	if ((slash = strrchr(dir, '/')))
		*slash = '\0';
	mkdirp(dir); /* best-effort, walks and creates every missing path component; fopen below is the real check */

	if ((f = fopen(maximaliststatefile, "w"))) {
		fprintf(f, "%d\n", maximalistmode);
		fclose(f);
	}
}

void
restoremaximalist(void)
{
	FILE *f;
	int state = 0;

	if ((f = fopen(maximaliststatefile, "r"))) {
		fscanf(f, "%d", &state);
		fclose(f);
	}
	if (state)
		togglemaximalist(NULL); /* was on before the last restart/reboot: flip back on, same as a manual toggle */
}

void
togglefocusonhover(const Arg *arg)
{
	focusonhover = !focusonhover;
	savefocushoverstate();
}

void
savefocushoverstate(void)
{
	char dir[512];
	char *slash;
	FILE *f;

	strncpy(dir, focushoverstatefile, sizeof dir - 1);
	dir[sizeof dir - 1] = '\0';
	if ((slash = strrchr(dir, '/')))
		*slash = '\0';
	mkdirp(dir); /* best-effort, walks and creates every missing path component; fopen below is the real check */

	if ((f = fopen(focushoverstatefile, "w"))) {
		fprintf(f, "%d\n", focusonhover);
		fclose(f);
	}
}

void
restorefocushover(void)
{
	FILE *f;
	int state = 1;

	if ((f = fopen(focushoverstatefile, "r"))) {
		fscanf(f, "%d", &state);
		fclose(f);
	}
	focusonhover = state; /* defaults to on (1) if the state file doesn't exist yet */
}

void
togglespawnmax(const Arg *arg)
{
	spawnmax = !spawnmax;
	savespawnmaxstate();
}

void
savespawnmaxstate(void)
{
	char dir[512];
	char *slash;
	FILE *f;

	strncpy(dir, spawnmaxstatefile, sizeof dir - 1);
	dir[sizeof dir - 1] = '\0';
	if ((slash = strrchr(dir, '/')))
		*slash = '\0';
	mkdirp(dir);

	if ((f = fopen(spawnmaxstatefile, "w"))) {
		fprintf(f, "%d\n", spawnmax);
		fclose(f);
	}
}

void
restorespawnmax(void)
{
	FILE *f;
	int state = 0;

	if ((f = fopen(spawnmaxstatefile, "r"))) {
		fscanf(f, "%d", &state);
		fclose(f);
	}
	spawnmax = state; /* defaults to off (0) if the state file doesn't exist yet */
}

void
restoreviewtags(void)
{
	Atom type;
	int format;
	unsigned long nitems, extra;
	unsigned char *data = NULL;
	Monitor *m;
	unsigned long n = 0;

	if (XGetWindowProperty(dpy, root, viewtagatom, 0, 32, False, XA_CARDINAL,
		&type, &format, &nitems, &extra, &data) == Success && data) {
		for (m = mons; m && n < nitems; m = m->next, n++) {
			long v = ((long *)data)[n];
			if (v & TAGMASK)
				m->tagset[m->seltags] = v & TAGMASK;
		}
		XFree(data);
	}
	focus(NULL);
	arrange(NULL);
}

void
restoreorder(void)
{ /* called once after scan(), before anything arranges: puts each monitor's
   * client list back in its pre-restart master/stack order instead of
   * leaving it in whatever order XQueryTree happened to hand windows back in */
	Monitor *m;
	Client *c, **arr;
	long *keys;
	Atom type;
	int format, i, n;
	unsigned long nitems, extra;
	unsigned char *data;

	for (m = mons; m; m = m->next) {
		for (n = 0, c = m->clients; c; c = c->next, n++);
		if (n < 2)
			continue; /* nothing to reorder */
		arr = ecalloc(n, sizeof(Client *));
		keys = ecalloc(n, sizeof(long));
		for (i = 0, c = m->clients; c; c = c->next, i++) {
			arr[i] = c;
			keys[i] = LONG_MAX; /* no stashed order (newly opened since the restart): sorts after every restored client */
			data = NULL;
			if (XGetWindowProperty(dpy, c->win, orderatom, 0, 1, False, XA_CARDINAL,
				&type, &format, &nitems, &extra, &data) == Success && data) {
				if (nitems)
					keys[i] = *(long *)data;
				XFree(data);
			}
		}
		/* stable insertion sort by stashed order; n is just the open window count on this monitor */
		for (i = 1; i < n; i++) {
			Client *cc = arr[i];
			long kk = keys[i];
			int j = i - 1;
			while (j >= 0 && keys[j] > kk) {
				arr[j + 1] = arr[j];
				keys[j + 1] = keys[j];
				j--;
			}
			arr[j + 1] = cc;
			keys[j + 1] = kk;
		}
		m->clients = arr[0];
		for (i = 0; i < n - 1; i++)
			arr[i]->next = arr[i + 1];
		arr[n - 1]->next = NULL;
		free(arr);
		free(keys);
	}
}

void
toggletag(const Arg *arg)
{
	unsigned int newtags;
	Client *c = focusclient ? focusclient : selmon->sel;

	if (!c)
		return;
	newtags = c->tags ^ (arg->ui & TAGMASK);
	if (newtags) {
		c->tags = newtags;
		selmon = c->mon;
		focus(NULL);
		arrange(c->mon);
	}
}

void
toggleview(const Arg *arg)
{
	Monitor *m = monofocus();
	unsigned int newtagset = m->tagset[m->seltags] ^ (arg->ui & TAGMASK);

	if (newtagset) {
		m->tagset[m->seltags] = newtagset;
		selmon = m;
		focus(NULL);
		arrange(m);
	}
}

void
unfocus(Client *c, int setfocus)
{
	if (!c)
		return;
	grabbuttons(c, 0);
	XSetWindowBorder(dpy, c->win, scheme[SchemeNorm][ColBorder].pixel);
	if (c->twin)
		XSetWindowBorder(dpy, c->twin, scheme[SchemeNotchNorm][ColBorder].pixel);
	if (setfocus) {
		XSetInputFocus(dpy, root, RevertToPointerRoot, CurrentTime);
		XDeleteProperty(dpy, root, netatom[NetActiveWindow]);
	}
}

void
unmanage(Client *c, int destroyed)
{ /* removing a window from dwm's control */
	Monitor *m = c->mon;
	XWindowChanges wc;
	int fullscreen = (selmon->sel == c && selmon->sel->isfullscreen)?1:0;

	if (c->swallowing) { /* handle swallowing first */
		unswallow(c);
		return;
	}

	Client *s = swallowingclient(c->win);
	if (s) { /* if a window c is being swallowed, it's reversed */
		free(s->swallowing);
		s->swallowing = NULL;
		arrange(m);
		focus(NULL);
		return;
	}

	detach(c); /* remove c from the monitor's client list */
	detachstack(c); /* remove c from the stacking order */
	if (!destroyed) { /* restore X11 properties if not destroyed */
		wc.border_width = c->oldbw;
		XGrabServer(dpy); /* avoid race conditions */
		XSetErrorHandler(xerrordummy);
		XSelectInput(dpy, c->win, NoEventMask);
		XConfigureWindow(dpy, c->win, CWBorderWidth, &wc); /* restore border */
		XUngrabButton(dpy, AnyButton, AnyModifier, c->win);
		setclientstate(c, WithdrawnState);
		XSync(dpy, False);
		XSetErrorHandler(xerror);
		XUngrabServer(dpy);
	}
	if (c->isdockapp) {
		/* c->win here is our own synthetic tile window, not something the
		 * app owns — nothing to "withdraw", we just built it as a
		 * backdrop. If the app's real window is still alive (dwm
		 * restart/quit, not the app exiting), hand it back to root before
		 * we tear our tile down, so the running dockapp survives with a
		 * valid (if now unpositioned) window instead of dying with us. */
		if (!destroyed)
			XReparentWindow(dpy, c->dockicon, root, c->x, c->y);
		XDestroyWindow(dpy, c->win); /* we created this tile, so we clean it up (apps clean up their own windows; the X server won't touch ours) */
	}
	destroynotch(c);
	free(c); /* free memory */

	if (!s) { /* recalcs layout now that c is gone */
		arrange(m);
		focus(NULL);
	if(fullscreen){ /* if fullscreen, toggle it off */
		togglefullscreen(NULL);
	}
		updateclientlist(); /* update EWMH property */
	}
}

void
unmapnotify(XEvent *e)
{
	Client *c;
	XUnmapEvent *ev = &e->xunmap;

	if ((c = wintoclient(ev->window))) {
		if (ev->send_event)
			setclientstate(c, WithdrawnState);
		else
			unmanage(c, 0);
	}
}

void
updatebars(void)
{
	Monitor *m;
	XSetWindowAttributes wa = {
		.override_redirect = True,
		.background_pixmap = ParentRelative,
		.event_mask = ButtonPressMask|ExposureMask
	};
	XClassHint ch = {"dwm", "dwm"};
	for (m = mons; m; m = m->next) {
		if (m->barwin)
			continue;
		m->barwin = XCreateWindow(dpy, root, m->wx, m->by, m->ww, bh, 0, DefaultDepth(dpy, screen),
				CopyFromParent, DefaultVisual(dpy, screen),
				CWOverrideRedirect|CWBackPixmap|CWEventMask, &wa);
		XDefineCursor(dpy, m->barwin, cursor[CurNormal]->cursor);
		XMapRaised(dpy, m->barwin);
		XSetClassHint(dpy, m->barwin, &ch);
	}
}

void
updatebarpos(Monitor *m)
{
	m->wy = m->my;
	m->wh = m->mh;
	if (m->showbar) {
		m->wh -= bh;
		m->by = m->topbar ? m->wy : m->wy + m->wh;
		m->wy = m->topbar ? m->wy + bh : m->wy;
	} else
		m->by = -bh;
}

void
updateclientlist(void)
{
	Client *c;
	Monitor *m;

	XDeleteProperty(dpy, root, netatom[NetClientList]);
	for (m = mons; m; m = m->next)
		for (c = m->clients; c; c = c->next)
			XChangeProperty(dpy, root, netatom[NetClientList],
				XA_WINDOW, 32, PropModeAppend,
				(unsigned char *) &(c->win), 1);
}

int
updategeom(void)
{
	int dirty = 0;

#ifdef XINERAMA
	if (XineramaIsActive(dpy)) {
		int i, j, n, nn;
		Client *c;
		Monitor *m;
		XineramaScreenInfo *info = XineramaQueryScreens(dpy, &nn);
		XineramaScreenInfo *unique = NULL;

		for (n = 0, m = mons; m; m = m->next, n++);
		/* only consider unique geometries as separate screens */
		unique = ecalloc(nn, sizeof(XineramaScreenInfo));
		for (i = 0, j = 0; i < nn; i++)
			if (isuniquegeom(unique, j, &info[i]))
				memcpy(&unique[j++], &info[i], sizeof(XineramaScreenInfo));
		XFree(info);
		nn = j;

		/* new monitors if nn > n */
		for (i = n; i < nn; i++) {
			for (m = mons; m && m->next; m = m->next);
			if (m)
				m->next = createmon();
			else
				mons = createmon();
		}
		for (i = 0, m = mons; i < nn && m; m = m->next, i++)
			if (i >= n
			|| unique[i].x_org != m->mx || unique[i].y_org != m->my
			|| unique[i].width != m->mw || unique[i].height != m->mh)
			{
				dirty = 1;
				m->num = i;
				m->mx = m->wx = unique[i].x_org;
				m->my = m->wy = unique[i].y_org;
				m->mw = m->ww = unique[i].width;
				m->mh = m->wh = unique[i].height;
				updatebarpos(m);
			}
		/* removed monitors if n > nn */
		for (i = nn; i < n; i++) {
			for (m = mons; m && m->next; m = m->next);
			while ((c = m->clients)) {
				dirty = 1;
				m->clients = c->next;
				detachstack(c);
				c->mon = mons;
				attach(c);
				attachstack(c);
			}
			if (m == selmon)
				selmon = mons;
			cleanupmon(m);
		}
		free(unique);
	} else
#endif /* XINERAMA */
	{ /* default monitor setup */
		if (!mons)
			mons = createmon();
		if (mons->mw != sw || mons->mh != sh) {
			dirty = 1;
			mons->mw = mons->ww = sw;
			mons->mh = mons->wh = sh;
			updatebarpos(mons);
		}
	}
	if (dirty) {
		selmon = mons;
		selmon = wintomon(root);
	}
	return dirty;
}

void
updatenumlockmask(void)
{
	unsigned int i, j;
	XModifierKeymap *modmap;

	numlockmask = 0;
	modmap = XGetModifierMapping(dpy);
	for (i = 0; i < 8; i++)
		for (j = 0; j < modmap->max_keypermod; j++)
			if (modmap->modifiermap[i * modmap->max_keypermod + j]
				== XKeysymToKeycode(dpy, XK_Num_Lock))
				numlockmask = (1 << i);
	XFreeModifiermap(modmap);
}

void
updatesizehints(Client *c)
{
	long msize;
	XSizeHints size;

	if (!XGetWMNormalHints(dpy, c->win, &size, &msize))
		/* size is uninitialized, ensure that size.flags aren't used */
		size.flags = PSize;
	if (size.flags & PBaseSize) {
		c->basew = size.base_width;
		c->baseh = size.base_height;
	} else if (size.flags & PMinSize) {
		c->basew = size.min_width;
		c->baseh = size.min_height;
	} else
		c->basew = c->baseh = 0;
	if (size.flags & PResizeInc) {
		c->incw = size.width_inc;
		c->inch = size.height_inc;
	} else
		c->incw = c->inch = 0;
	if (size.flags & PMaxSize) {
		c->maxw = size.max_width;
		c->maxh = size.max_height;
	} else
		c->maxw = c->maxh = 0;
	if (size.flags & PMinSize) {
		c->minw = size.min_width;
		c->minh = size.min_height;
	} else if (size.flags & PBaseSize) {
		c->minw = size.base_width;
		c->minh = size.base_height;
	} else
		c->minw = c->minh = 0;
	if (size.flags & PAspect) {
		c->mina = (float)size.min_aspect.y / size.min_aspect.x;
		c->maxa = (float)size.max_aspect.x / size.max_aspect.y;
	} else
		c->maxa = c->mina = 0.0;
	c->isfixed = (c->maxw && c->maxh && c->maxw == c->minw && c->maxh == c->minh);
	c->hintsvalid = 1;
}

void
updatestatus(void)
{
	if (!gettextprop(root, XA_WM_NAME, stext, sizeof(stext)) && selmon->showstatus) {
		strcpy(stext, "dwm-"VERSION);
		statusw = TEXTW(stext) - lrpad + 2;
	} else {
		char *text, *s, ch;

		statusw  = 0;
		for (text = s = stext; *s; s++) {
			if ((unsigned char)(*s) < ' ') {
				ch = *s;
				*s = '\0';
				statusw += TEXTW(text) - lrpad;
				*s = ch;
				text = s + 1;
			}
		}
		statusw += TEXTW(text) - lrpad + 2;

	}
	drawbar(selmon);
}

void
updatetitle(Client *c)
{
	if (!gettextprop(c->win, netatom[NetWMName], c->name, sizeof c->name))
		gettextprop(c->win, XA_WM_NAME, c->name, sizeof c->name);
	if (c->name[0] == '\0') /* hack to mark broken clients */
		strcpy(c->name, broken);
}

void
updatewindowtype(Client *c)
{
	Atom state = getatomprop(c, netatom[NetWMState]);
	Atom wtype = getatomprop(c, netatom[NetWMWindowType]);

	if (state == netatom[NetWMFullscreen])
		setfullscreen(c, 1);
	if (state == netatom[NetWMSticky]) {
		setsticky(c, 1);
	}
	if (wtype == netatom[NetWMWindowTypeDialog])
		c->isfloating = 1;
}

void
updatewmhints(Client *c)
{
	XWMHints *wmh;

	if ((wmh = XGetWMHints(dpy, c->win))) {
		if (c == selmon->sel && wmh->flags & XUrgencyHint) {
			wmh->flags &= ~XUrgencyHint;
			XSetWMHints(dpy, c->win, wmh);
		} else
			c->isurgent = (wmh->flags & XUrgencyHint) ? 1 : 0;
		if (wmh->flags & InputHint)
			c->neverfocus = !wmh->input;
		else
			c->neverfocus = 0;
		XFree(wmh);
	}
}

void
view(const Arg *arg)
{
	Monitor *m = monofocus();

	if ((arg->ui & TAGMASK) == m->tagset[m->seltags])
		return;
	m->seltags ^= 1; /* toggle sel tagset */
	if (arg->ui & TAGMASK)
		m->tagset[m->seltags] = arg->ui & TAGMASK;
	selmon = m;
	focus(NULL);
	arrange(m);
}

pid_t
winpid(Window w)
{

	pid_t result = 0;

#ifdef __linux__
	xcb_res_client_id_spec_t spec = {0};
	spec.client = w;
	spec.mask = XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID;

	xcb_generic_error_t *e = NULL;
	xcb_res_query_client_ids_cookie_t c = xcb_res_query_client_ids(xcon, 1, &spec);
	xcb_res_query_client_ids_reply_t *r = xcb_res_query_client_ids_reply(xcon, c, &e);

	if (!r)
		return (pid_t)0;

	xcb_res_client_id_value_iterator_t i = xcb_res_query_client_ids_ids_iterator(r);
	for (; i.rem; xcb_res_client_id_value_next(&i)) {
		spec = i.data->spec;
		if (spec.mask & XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID) {
			uint32_t *t = xcb_res_client_id_value_value(i.data);
			result = *t;
			break;
		}
	}

	free(r);

	if (result == (pid_t)-1)
		result = 0;

#endif /* __linux__ */

#if defined(__OpenBSD__) || defined(__FreeBSD__)
        Atom type;
        int format;
        unsigned long len, bytes;
        unsigned char *prop;
        pid_t ret;

        if (XGetWindowProperty(dpy, w, XInternAtom(dpy, "_NET_WM_PID", 0), 0, 1, False, AnyPropertyType, &type, &format, &len, &bytes, &prop) != Success || !prop)
               return 0;

        ret = *(pid_t*)prop;
        XFree(prop);
        result = ret;

#endif /* __OpenBSD__ */
	return result;
}

pid_t
getparentprocess(pid_t p)
{
	unsigned int v = 0;

#ifdef __linux__
	FILE *f;
	char buf[256];
	snprintf(buf, sizeof(buf) - 1, "/proc/%u/stat", (unsigned)p);

	if (!(f = fopen(buf, "r")))
		return 0;

	fscanf(f, "%*u %*s %*c %u", &v);
	fclose(f);
#endif /* __linux__*/

#ifdef __FreeBSD__
    FILE *f;
	char buf[256];
	snprintf(buf, sizeof(buf) - 1, "/proc/%u/status", (unsigned)p);

    if (!(f = fopen(buf, "r")))
		return 0;

	fscanf(f, "%*s %*u %u", &v);
	fclose(f);
#endif

#ifdef __OpenBSD__
	int n;
	kvm_t *kd;
	struct kinfo_proc *kp;

	kd = kvm_openfiles(NULL, NULL, NULL, KVM_NO_FILES, NULL);
	if (!kd)
		return 0;

	kp = kvm_getprocs(kd, KERN_PROC_PID, p, sizeof(*kp), &n);
	v = kp->p_ppid;
#endif /* __OpenBSD__ */

	return (pid_t)v;
}

int
isdescprocess(pid_t p, pid_t c)
{
	while (p != c && c != 0)
		c = getparentprocess(c);

	return (int)c;
}

Client *
termforwin(const Client *w)
{
	Client *c;
	Monitor *m;

	if (!w->pid || w->isterminal)
		return NULL;

	for (m = mons; m; m = m->next) {
		for (c = m->clients; c; c = c->next) {
			if (c->isterminal && !c->swallowing && c->pid && isdescprocess(c->pid, w->pid))
				return c;
		}
	}

	return NULL;
}

Client *
swallowingclient(Window w)
{
	Client *c;
	Monitor *m;

	for (m = mons; m; m = m->next) {
		for (c = m->clients; c; c = c->next) {
			if (c->swallowing && c->swallowing->win == w)
				return c;
		}
	}

	return NULL;
}

Client *
wintoclient(Window w)
{
	Client *c;
	Monitor *m;

	for (m = mons; m; m = m->next)
		for (c = m->clients; c; c = c->next)
			if (c->win == w || c->dockicon == w)
				return c;
	return NULL;
}

Client *
wintonotch(Window w)
{
	Client *c;
	Monitor *m;

	for (m = mons; m; m = m->next)
		for (c = m->clients; c; c = c->next)
			if (c->twin == w)
				return c;
	return NULL;
}

Monitor *
wintomon(Window w)
{ /* move window w to monitor m */
	int x, y;
	Client *c;
	Monitor *m;

	if (w == root && getrootptr(&x, &y))
		return recttomon(x, y, 1, 1);
	for (m = mons; m; m = m->next)
		if (w == m->barwin)
			return m;
	if ((c = wintoclient(w)))
		return c->mon;
	return selmon;
}

/* There's no way to check accesses to destroyed windows, thus those cases are
 * ignored (especially on UnmapNotify's). Other types of errors call Xlibs
 * default error handler, which may call exit. */
int
xerror(Display *dpy, XErrorEvent *ee)
{
	if (ee->error_code == BadWindow
	|| (ee->request_code == X_SetInputFocus && ee->error_code == BadMatch)
	|| (ee->request_code == X_PolyText8 && ee->error_code == BadDrawable)
	|| (ee->request_code == X_PolyFillRectangle && ee->error_code == BadDrawable)
	|| (ee->request_code == X_PolySegment && ee->error_code == BadDrawable)
	|| (ee->request_code == X_ConfigureWindow && ee->error_code == BadMatch)
	|| (ee->request_code == X_GrabButton && ee->error_code == BadAccess)
	|| (ee->request_code == X_GrabKey && ee->error_code == BadAccess)
	|| (ee->request_code == X_CopyArea && ee->error_code == BadDrawable))
		return 0;
	fprintf(stderr, "dwm: fatal error: request code=%d, error code=%d\n",
		ee->request_code, ee->error_code);
	return xerrorxlib(dpy, ee); /* may call exit */
}

int
xerrordummy(Display *dpy, XErrorEvent *ee)
{
	return 0;
}

/* Startup Error handler to check if another window manager
 * is already running. */
int
xerrorstart(Display *dpy, XErrorEvent *ee)
{
	die("dwm: another window manager is already running");
	return -1;
}

void
xrdb(const Arg *arg)
{ /* load xresource database colors */
  fprintf(stderr, "[dwm] xrdb() called\n");
  fflush(stderr);
  loadxrdb();
  int i;
  for (i = 0; i < LENGTH(colors); i++)
                scheme[i] = drw_scm_create(drw, colors[i], 3);
  updatebezelcolors(); /* re-derive relief colors — theme reload changes ColBg, so the old shades would be stale */
  drawdocktiles(); /* repaint dockapp tile backgrounds with the new palette */
  focus(NULL);
  arrange(NULL);
  drawnotches();
}

void
zoom(const Arg *arg)
{
	Client *c = selmon->sel;

	if (!selmon->lt[selmon->sellt]->arrange || !c || c->isfloating)
		return;
	if (c == nexttiled(selmon->clients) && !(c = nexttiled(c->next)))
		return;
	pop(c);
}



int
main(int argc, char *argv[])
{
	if (argc == 2 && !strcmp("-v", argv[1]))
		die("dwm-"VERSION);
	else if (argc != 1)
		die("usage: dwm [-v]");
	if (!setlocale(LC_CTYPE, "") || !XSupportsLocale())
		fputs("warning: no locale support\n", stderr);
	if (!(dpy = XOpenDisplay(NULL)))
		die("dwm: cannot open display");
	if (!(xcon = XGetXCBConnection(dpy)))
		die("dwm: cannot get xcb connection\n");
	checkotherwm(); /* see if any other WMs are running */ 
  autostart_exec();
        XrmInitialize();
        loadxrdb(); /* added by xrdb patch */
	setup(); /* initialize everything needed to start dwm */
#ifdef __OpenBSD__
	if (pledge("stdio rpath proc exec ps", NULL) == -1)
		die("pledge");
#endif /* __OpenBSD__ */
	scan(); /* see if other applications are already running */
	restoreorder(); /* put each monitor's clients back in their pre-restart master/stack order */
	restoremaximalist(); /* re-enable maximalist mode if it was on before a restart */
	restorefocushover(); /* load the persisted focus-on-hover setting */
	restorespawnmax(); /* load the persisted spawn-at-max-size toggle */
	restoreviewtags(); /* re-show the tag each monitor was actually viewing before a restart */
	run(); /* main event loop of dwm -->
* continuously listens to events from the X server (window changes, key presses, mouse) 
* and sends them to the correct event handler */
	if(restart) execvp(argv[0], argv);
	cleanup();
	XCloseDisplay(dpy);
	return EXIT_SUCCESS;
}
