/* See LICENSE for license details. */
#include <X11/XKBlib.h>
#include <X11/XF86keysym.h>
#include <X11/Xatom.h>
#include <X11/Xcursor/Xcursor.h>
#include <X11/Xft/Xft.h>
#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/extensions/Xrender.h>
#include <X11/keysym.h>
#include <ctype.h>
#include <errno.h>
#include <libgen.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

char *argv0;
#include "arg.h"
#include "hb.h"
#include "st.h"
#include "win.h"

/* types used in config.h */
typedef struct {
  uint mod;
  KeySym keysym;
  void (*func)(const Arg *);
  const Arg arg;
} Shortcut;

typedef struct {
  uint mod;
  uint button;
  void (*func)(const Arg *);
  const Arg arg;
  uint release;
} MouseShortcut;

typedef struct {
  KeySym k;
  uint mask;
  char *s;
  /* three-valued logic variables: 0 indifferent, 1 on, -1 off */
  signed char appkey;    /* application keypad */
  signed char appcursor; /* application cursor */
} Key;

/* Undercurl slope types */
enum undercurl_slope_type {
  UNDERCURL_SLOPE_ASCENDING = 0,
  UNDERCURL_SLOPE_TOP_CAP = 1,
  UNDERCURL_SLOPE_DESCENDING = 2,
  UNDERCURL_SLOPE_BOTTOM_CAP = 3
};

/* X modifiers */
#define XK_ANY_MOD UINT_MAX
#define XK_NO_MOD 0
#define XK_SWITCH_MOD (1 << 13 | 1 << 14)

/* function definitions used in config.h */
static void clipcopy(const Arg *);
static void clippaste(const Arg *);
static void numlock(const Arg *);
static void selpaste(const Arg *);
static void swapcolors(const Arg *);
static void zoom(const Arg *);
static void zoomabs(const Arg *);
static void zoomreset(const Arg *);
static void ttysend(const Arg *);

/* config.h for applying patches and the configuration. */
#include "config.h"
#include "st_icon.h"

/* XEMBED messages */
#define XEMBED_FOCUS_IN 4
#define XEMBED_FOCUS_OUT 5

/* macros */
#define IS_SET(flag) ((win.mode & (flag)) != 0)
#define TRUERED(x) (((x)&0xff0000) >> 8)
#define TRUEGREEN(x) (((x)&0xff00))
#define TRUEBLUE(x) (((x)&0xff) << 8)

typedef XftDraw *Draw;
typedef XftColor Color;
typedef XftGlyphFontSpec GlyphFontSpec;

/* Purely graphic info */
typedef struct {
  int tw, th; /* tty width and height */
  int w, h;   /* window width and height */
  int hborderpx, vborderpx;
  int ch;     /* char height */
  int cw;     /* char width  */
  int cyo;    /* char y offset */
  int mode;   /* window state/mode flags */
  int cursor; /* cursor style */
} TermWindow;

typedef struct {
  Display *dpy;
  Colormap cmap;
  Window win;
  Drawable buf;
  GlyphFontSpec *specbuf; /* font spec buffer used for rendering */
  Atom xembed, wmdeletewin, wmprotocols, netwmname, netwmiconname, netwmpid;
  struct {
    XIM xim;
    XIC xic;
    XPoint spot;
    XVaNestedList spotlist;
  } ime;
  Draw draw;
  Visual *vis;
  XSetWindowAttributes attrs;
  /* Here, we use the term *pointer* to differentiate the cursor
   * one sees when hovering the mouse over the terminal from, e.g.,
   * a green rectangle where text would be entered. */
  Cursor vpointer, bpointer; /* visible and hidden pointers */
  int pointerisvisible;
  int scr;
  int isfixed; /* is fixed geometry? */
  int depth;   /* bit depth */
  int l, t;    /* left and top offset */
  int gm;      /* geometry mask */
} XWindow;

typedef struct {
  Atom xtarget;
  char *primary, *clipboard;
  struct timespec tclick1;
  struct timespec tclick2;
} XSelection;

/* Font structure */
#define Font Font_
typedef struct {
  int height;
  int width;
  int ascent;
  int descent;
  int badslant;
  int badweight;
  short lbearing;
  short rbearing;
  XftFont *match;
  FcFontSet *set;
  FcPattern *pattern;
} Font;

#define RESIZE_DEBOUNCE_MS 100 /* let live resizes settle before SIGWINCH */

/* Drawing Context */
typedef struct {
  Color *col;
  size_t collen;
  Font font, bfont, ifont, ibfont;
  GC gc;
} DC;

static inline ushort sixd_to_16bit(int);
static int xmakeglyphfontspecs(XftGlyphFontSpec *, const Glyph *, int, int,
                               int);
static void xdrawglyphfontspecs(const XftGlyphFontSpec *, Glyph, int, int, int,
                                int);
static void xdrawglyph(Glyph, int, int);
static void xclear(int, int, int, int);
static int xgeommasktogravity(int);
static int ximopen(Display *);
static void ximinstantiate(Display *, XPointer, XPointer);
static void ximdestroy(XIM, XPointer, XPointer);
static int xicdestroy(XIC, XPointer, XPointer);
static void xdamage_rect(int, int, int, int);
static void xdamage_row(int);
static void xinit(int, int);
static void cresize(int, int);
static int resize_pending, resize_dirty, resize_w, resize_h;
static struct timespec resize_deadline;
static void xresize(int, int);
static void xhints(void);
static int xloadcolor(int, const char *, Color *);
static int xloadfont(Font *, FcPattern *);
static void xloadfonts(const char *, double);
static int xloadsparefont(FcPattern *, int);
static void xloadsparefonts(void);
static void xunloadfont(Font *);
static void xunloadfonts(void);
static void xsetenv(void);
static void xseturgency(int);
static int evcol(XEvent *);
static int evrow(XEvent *);

static void expose(XEvent *);
static void visibility(XEvent *);
static void unmap(XEvent *);
static void kpress(XEvent *);
static void cmessage(XEvent *);
static void resize(XEvent *);
static void focus(XEvent *);
static uint buttonmask(uint);
static int mouseaction(XEvent *, uint);
static void brelease(XEvent *);
static void bpress(XEvent *);
static void bmotion(XEvent *);
static void propnotify(XEvent *);
static void reloadtheme(void);
static void selnotify(XEvent *);
static void osc52readnotify(XEvent *);
static void selclear_(XEvent *);
static void selrequest(XEvent *);
static void setsel(char *, Time);
static void mousesel(XEvent *, int);
static void mousereport(XEvent *);
static char *kmap(KeySym, uint);
static int match(uint, uint);

static void run(void);
static void usage(void);

static void (*handler[LASTEvent])(XEvent *) = {
    [KeyPress] = kpress,
    [KeyRelease] = kpress,
    [ClientMessage] = cmessage,
    [ConfigureNotify] = resize,
    [VisibilityNotify] = visibility,
    [UnmapNotify] = unmap,
    [Expose] = expose,
    [FocusIn] = focus,
    [FocusOut] = focus,
    [MotionNotify] = bmotion,
    [ButtonPress] = bpress,
    [ButtonRelease] = brelease,
    /*
     * Uncomment if you want the selection to disappear when you select
     * something different in another window.
     */
    /*	[SelectionClear] = selclear_, */
    [SelectionNotify] = selnotify,
    /*
     * PropertyNotify is enabled for INCR selection transfers and OSC 52
     * response windows.
     */
    [PropertyNotify] = propnotify,
    [SelectionRequest] = selrequest,
};

/* Globals */
static DC dc;
static XWindow xw;
static XSelection xsel;
static TermWindow win;

#define OSC52_TIMEOUT_MS 2000
static Atom osc52atom;
static Window osc52win;
static struct {
  int active, incr, overflow;
  char sel;
  char *buf;
  size_t len, cap;
  struct timespec deadline;
} osc52state;

static int xdamaged;
static int xdamage_x1, xdamage_y1, xdamage_x2, xdamage_y2;

/* Font Ring Cache */
enum { FRC_NORMAL, FRC_ITALIC, FRC_BOLD, FRC_ITALICBOLD };

typedef struct {
  XftFont *font;
  int flags;
  Rune unicodep;
} Fontcache;

/* Fontcache is an array now. A new font will be appended to the array. */
static Fontcache *frc = NULL;
static int frclen = 0;
static int frccap = 0;
static char *usedfont = NULL;
static double usedfontsize = 0;
static double defaultfontsize = 0;

static char *opt_alpha = NULL;
static char *opt_class = NULL;
static char **opt_cmd = NULL;
static char *opt_embed = NULL;
static char *opt_font = NULL;
static double opt_fontsize = 0;
static char *opt_io = NULL;
static char *opt_line = NULL;
static char *opt_name = NULL;
static char *opt_title = NULL;

static int oldbutton = 3; /* button event on startup: 3 = release */

int usealtcolors = 0; /* 1 to use alternate palette */

enum {
  THEME_FG = 16,
  THEME_BG,
  THEME_CS,
  THEME_RCS,
  THEME_COLORS,
};

static char themecolors[THEME_COLORS][8];
static unsigned int themecolormask;
static char *cursortheme;
static int cursorsize;
static int cursorsdirty;

void clipcopy(const Arg *dummy) {
  Atom clipboard;

  free(xsel.clipboard);
  xsel.clipboard = NULL;

  if (xsel.primary != NULL) {
    xsel.clipboard = xstrdup(xsel.primary);
    clipboard = XInternAtom(xw.dpy, "CLIPBOARD", 0);
    XSetSelectionOwner(xw.dpy, clipboard, xw.win, CurrentTime);
  }
}

void clippaste(const Arg *dummy) {
  Atom clipboard;

  clipboard = XInternAtom(xw.dpy, "CLIPBOARD", 0);
  XConvertSelection(xw.dpy, clipboard, xsel.xtarget, clipboard, xw.win,
                    CurrentTime);
}

void selpaste(const Arg *dummy) {
  XConvertSelection(xw.dpy, XA_PRIMARY, xsel.xtarget, XA_PRIMARY, xw.win,
                    CurrentTime);
}

void numlock(const Arg *dummy) { win.mode ^= MODE_NUMLOCK; }

void swapcolors(const Arg *dummy) {
  usealtcolors = !usealtcolors;
  xloadcols();
  redraw();
}

void zoom(const Arg *arg) {
  Arg larg;

  larg.f = usedfontsize + arg->f;
  zoomabs(&larg);
}

void zoomabs(const Arg *arg) {
  xunloadfonts();
  xloadfonts(usedfont, arg->f);
  xloadsparefonts();
  cresize(0, 0);
  redraw();
  xhints();
}

void zoomreset(const Arg *arg) {
  Arg larg;

  if (defaultfontsize > 0) {
    larg.f = defaultfontsize;
    zoomabs(&larg);
  }
}

void ttysend(const Arg *arg) { ttywrite(arg->s, strlen(arg->s), 1); }

int evcol(XEvent *e) {
  int x = e->xbutton.x - win.hborderpx;
  LIMIT(x, 0, win.tw - 1);
  return x / win.cw;
}

int evrow(XEvent *e) {
  int y = e->xbutton.y - win.vborderpx;
  LIMIT(y, 0, win.th - 1);
  return y / win.ch;
}

void mousesel(XEvent *e, int done) {
  int type, seltype = SEL_REGULAR;
  uint state = e->xbutton.state & ~(Button1Mask | forcemousemod);

  for (type = 1; type < LEN(selmasks); ++type) {
    if (match(selmasks[type], state)) {
      seltype = type;
      break;
    }
  }
  selextend(evcol(e), evrow(e), seltype, done);
  if (done)
    setsel(getsel(), e->xbutton.time);
}

void mousereport(XEvent *e) {
  int len, pixel = tmousepixel(), sgr = IS_SET(MODE_MOUSESGR) || pixel;
  int x = pixel ? e->xbutton.x - win.hborderpx : evcol(e);
  int y = pixel ? e->xbutton.y - win.vborderpx : evrow(e);
  int button = e->xbutton.button, state = e->xbutton.state;
  char buf[40];
  static int ox, oy;

  if (pixel) {
    LIMIT(x, 0, win.tw - 1);
    LIMIT(y, 0, win.th - 1);
  }

  /* from urxvt */
  if (e->xbutton.type == MotionNotify) {
    if (x == ox && y == oy)
      return;
    if (!IS_SET(MODE_MOUSEMOTION) && !IS_SET(MODE_MOUSEMANY))
      return;
    /* MOUSE_MOTION: no reporting if no button is pressed */
    if (IS_SET(MODE_MOUSEMOTION) && oldbutton == 3)
      return;

    button = oldbutton + 32;
    ox = x;
    oy = y;
  } else {
    if (!sgr && e->xbutton.type == ButtonRelease) {
      button = 3;
    } else {
      button -= Button1;
      if (button >= 7)
        button += 128 - 7;
      else if (button >= 3)
        button += 64 - 3;
    }
    if (e->xbutton.type == ButtonPress) {
      oldbutton = button;
      ox = x;
      oy = y;
    } else if (e->xbutton.type == ButtonRelease) {
      oldbutton = 3;
      /* MODE_MOUSEX10: no button release reporting */
      if (IS_SET(MODE_MOUSEX10))
        return;
      if (button == 64 || button == 65)
        return;
    }
  }

  if (!IS_SET(MODE_MOUSEX10)) {
    button += ((state & ShiftMask) ? 4 : 0) + ((state & Mod4Mask) ? 8 : 0) +
              ((state & ControlMask) ? 16 : 0);
  }

  if (sgr) {
    len = snprintf(buf, sizeof(buf), "\033[<%d;%d;%d%c", button, x + 1, y + 1,
                   e->xbutton.type == ButtonRelease ? 'm' : 'M');
  } else if (x < 223 && y < 223) {
    len = snprintf(buf, sizeof(buf), "\033[M%c%c%c", 32 + button, 32 + x + 1,
                   32 + y + 1);
  } else {
    return;
  }

  ttywrite(buf, len, 0);
}

uint buttonmask(uint button) {
  return button == Button1   ? Button1Mask
         : button == Button2 ? Button2Mask
         : button == Button3 ? Button3Mask
         : button == Button4 ? Button4Mask
         : button == Button5 ? Button5Mask
                             : 0;
}

int mouseaction(XEvent *e, uint release) {
  MouseShortcut *ms;
  uint state = e->xbutton.state & ~buttonmask(e->xbutton.button);

  if (IS_SET(MODE_MOUSE) && !(e->xbutton.state & forcemousemod)) {
    mousereport(e);
    return 1;
  }

  if (!release && (e->xbutton.button == Button4 || e->xbutton.button == Button5) &&
      taltscroll() && taltactive() && !IS_SET(MODE_MOUSE) &&
      match(0, state)) {
    int app = IS_SET(MODE_APPCURSOR);
    const char *seq = e->xbutton.button == Button4
                          ? (app ? "\033OA" : "\033[A")
                          : (app ? "\033OB" : "\033[B");
    ttywrite(seq, 3, 0);
    return 1;
  }

  /* ignore Button<N>mask for Button<N> - it's set on release */
  for (ms = mshortcuts; ms < mshortcuts + LEN(mshortcuts); ms++) {
    if (ms->release == release && ms->button == e->xbutton.button &&
        (match(ms->mod, state) || /* exact or forced */
         match(ms->mod, state & ~forcemousemod))) {
      ms->func(&(ms->arg));
      return 1;
    }
  }

  return 0;
}

void bpress(XEvent *e) {
  struct timespec now;
  int snap;

  if (mouseaction(e, 0))
    return;

  if (e->xbutton.button == Button1 && (e->xbutton.state & ControlMask) &&
      !(e->xbutton.state & (ShiftMask | Mod1Mask | Mod4Mask)) &&
      !IS_SET(MODE_MOUSE)) {
    const char *url = tgetlink(evcol(e), evrow(e));
    if (url) {
      openurl(url);
      return;
    }
  }

  if (e->xbutton.button == Button1) {
    /*
     * If the user clicks below predefined timeouts specific
     * snapping behaviour is exposed.
     */
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (TIMEDIFF(now, xsel.tclick2) <= tripleclicktimeout) {
      snap = SNAP_LINE;
    } else if (TIMEDIFF(now, xsel.tclick1) <= doubleclicktimeout) {
      snap = SNAP_WORD;
    } else {
      snap = 0;
    }
    xsel.tclick2 = xsel.tclick1;
    xsel.tclick1 = now;

    selstart(evcol(e), evrow(e), snap);
  }
}

void propnotify(XEvent *e) {
  XPropertyEvent *xpev;
  Atom clipboard = XInternAtom(xw.dpy, "CLIPBOARD", 0);

  xpev = &e->xproperty;
  if (xpev->state == PropertyNewValue &&
      xpev->window == DefaultRootWindow(xw.dpy) &&
      xpev->atom == XA_RESOURCE_MANAGER) {
    reloadtheme();
    return;
  }
  if (xpev->state == PropertyNewValue && xpev->window == osc52win &&
      xpev->atom == osc52atom) {
    osc52readnotify(e);
    return;
  }
  if (xpev->state == PropertyNewValue && xpev->window == xw.win &&
      (xpev->atom == XA_PRIMARY || xpev->atom == clipboard)) {
    selnotify(e);
  }
}

static Atom osc52selection(void) {
  return osc52state.sel == 'c' ? XInternAtom(xw.dpy, "CLIPBOARD", 0)
                               : XA_PRIMARY;
}

void selnotify(XEvent *e) {
  ulong nitems, ofs, rem;
  int format;
  uchar *data, *last, *repl;
  Atom type, incratom, property = None;
  static int paste_open;

  if (e->type == SelectionNotify && osc52state.active &&
      e->xselection.requestor == osc52win &&
      e->xselection.selection == osc52selection() &&
      e->xselection.target == xsel.xtarget &&
      (e->xselection.property == osc52atom ||
       e->xselection.property == None)) {
    osc52readnotify(e);
    return;
  }

  incratom = XInternAtom(xw.dpy, "INCR", 0);

  ofs = 0;
  if (e->type == SelectionNotify)
    property = e->xselection.property;
  else if (e->type == PropertyNotify)
    property = e->xproperty.atom;

  if (property == None)
    return;

  do {
    if (XGetWindowProperty(xw.dpy, xw.win, property, ofs, BUFSIZ / 4, False,
                           AnyPropertyType, &type, &format, &nitems, &rem,
                           &data)) {
      fprintf(stderr, "Clipboard allocation failed\n");
      return;
    }

    if (e->type == PropertyNotify && nitems == 0 && rem == 0) {
      /*
       * If there is some PropertyNotify with no data, then
       * this is the signal of the selection owner that all
       * data has been transferred. We won't need to receive
       * PropertyNotify events anymore.
       */
      MODBIT(xw.attrs.event_mask, 0, PropertyChangeMask);
      XChangeWindowAttributes(xw.dpy, xw.win, CWEventMask, &xw.attrs);
      if (paste_open) {
        ttywrite("\033[201~", 6, 0);
        paste_open = 0;
      }
      if (data)
        XFree(data);
      XDeleteProperty(xw.dpy, xw.win, (int)property);
      return;
    }

    if (type == incratom) {
      /*
       * Activate the PropertyNotify events so we receive
       * when the selection owner does send us the next
       * chunk of data.
       */
      MODBIT(xw.attrs.event_mask, 1, PropertyChangeMask);
      XChangeWindowAttributes(xw.dpy, xw.win, CWEventMask, &xw.attrs);

      /*
       * Deleting the property is the transfer start signal.
       */
      XDeleteProperty(xw.dpy, xw.win, (int)property);
      if (data)
        XFree(data);
      continue;
    }

    /*
     * As seen in getsel:
     * Line endings are inconsistent in the terminal and GUI world
     * copy and pasting. When receiving some selection data,
     * replace all '\n' with '\r'.
     * FIXME: Fix the computer world.
     */
    size_t n = nitems * format / 8;
    if (data && n > 0) {
      repl = data;
      last = data + n;
      while (nitems > 0 &&
             (repl = memchr(repl, '\n', last - repl))) {
        *repl++ = '\r';
      }

      if (IS_SET(MODE_BRCKTPASTE) && !paste_open) {
        ttywrite("\033[200~", 6, 0);
        paste_open = 1;
      }
      ttywrite((char *)data, (int)n, 1);
    }
    if (data)
      XFree(data);
    /* number of 32-bit chunks returned */
    ofs += nitems * format / 32;
  } while (rem > 0);

  if (e->type == SelectionNotify && paste_open) {
    ttywrite("\033[201~", 6, 0);
    paste_open = 0;
  }
  /*
   * Deleting the property again tells the selection owner to send the
   * next data chunk in the property.
   */
  XDeleteProperty(xw.dpy, xw.win, (int)property);
}

void xclipcopy(void) { clipcopy(NULL); }

void xsetclipboard(char *str) {
  Atom clipboard;

  if (!str)
    return;
  clipboard = XInternAtom(xw.dpy, "CLIPBOARD", 0);
  free(xsel.clipboard);
  xsel.clipboard = str;
  XSetSelectionOwner(xw.dpy, clipboard, xw.win, CurrentTime);
  if (XGetSelectionOwner(xw.dpy, clipboard) != xw.win) {
    free(xsel.clipboard);
    xsel.clipboard = NULL;
  }
}

static void osc52touch(void) {
  clock_gettime(CLOCK_MONOTONIC, &osc52state.deadline);
  osc52state.deadline.tv_sec += OSC52_TIMEOUT_MS / 1000;
  osc52state.deadline.tv_nsec +=
      (long)(OSC52_TIMEOUT_MS % 1000) * 1000000L;
  if (osc52state.deadline.tv_nsec >= 1000000000L) {
    osc52state.deadline.tv_sec++;
    osc52state.deadline.tv_nsec -= 1000000000L;
  }
}

static int osc52timeout(void) {
  struct timespec now;
  double ms;

  if (!osc52state.active)
    return -1;
  clock_gettime(CLOCK_MONOTONIC, &now);
  ms = TIMEDIFF(osc52state.deadline, now);
  if (ms <= 0)
    return 0;
  return ms > (int)ms ? (int)ms + 1 : (int)ms;
}

static int osc52expired(void) {
  struct timespec now;

  if (!osc52state.active)
    return 0;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return TIMEDIFF(osc52state.deadline, now) <= 0;
}

static void osc52append(const uchar *data, size_t n) {
  size_t cap;

  if (osc52state.overflow || n == 0)
    return;
  if (n > STR_BUF_MAX - osc52state.len) {
    osc52state.overflow = 1;
    return;
  }
  if (osc52state.len + n > osc52state.cap) {
    cap = osc52state.cap ? osc52state.cap : BUFSIZ;
    while (cap < osc52state.len + n)
      cap *= 2;
    if (cap > STR_BUF_MAX)
      cap = STR_BUF_MAX;
    osc52state.buf = xrealloc(osc52state.buf, cap);
    osc52state.cap = cap;
  }
  memcpy(osc52state.buf + osc52state.len, data, n);
  osc52state.len += n;
}

static void osc52finish(int empty) {
  char sel = osc52state.sel;
  char *buf = osc52state.buf;
  size_t len = (empty || osc52state.overflow) ? 0 : osc52state.len;

  if (osc52win) {
    XDeleteProperty(xw.dpy, osc52win, osc52atom);
    XDestroyWindow(xw.dpy, osc52win);
    osc52win = 0;
    XFlush(xw.dpy);
  }
  osc52state.active = 0;
  osc52state.incr = 0;
  osc52state.overflow = 0;
  osc52state.sel = 0;
  osc52state.buf = NULL;
  osc52state.len = 0;
  osc52state.cap = 0;
  osc52state.deadline = (struct timespec){0};
  osc52reply(sel, buf ? buf : "", len);
  free(buf);
}

static void osc52readnotify(XEvent *e) {
  ulong nitems, ofs, rem;
  int format, is_prop;
  uchar *data;
  Atom type, incratom;

  if (!osc52state.active)
    return;
  if (osc52expired()) {
    osc52finish(1);
    return;
  }
  if (e->type == SelectionNotify) {
    if (e->xselection.property == None) {
      osc52finish(1);
      return;
    }
    if (e->xselection.property != osc52atom)
      return;
    osc52touch();
    is_prop = 0;
  } else if (e->type == PropertyNotify) {
    if (e->xproperty.window != osc52win || e->xproperty.atom != osc52atom ||
        e->xproperty.state != PropertyNewValue || !osc52state.incr)
      return;
    osc52touch();
    is_prop = 1;
  } else {
    return;
  }

  incratom = XInternAtom(xw.dpy, "INCR", 0);
  ofs = 0;
  do {
    data = NULL;
    if (XGetWindowProperty(xw.dpy, osc52win, osc52atom, ofs, BUFSIZ / 4, False,
                           AnyPropertyType, &type, &format, &nitems, &rem,
                           &data)) {
      if (data)
        XFree(data);
      osc52finish(1);
      return;
    }
    if (is_prop && nitems == 0 && rem == 0) {
      if (data)
        XFree(data);
      osc52finish(0);
      return;
    }
    if (type == incratom) {
      if (data)
        XFree(data);
      osc52state.incr = 1;
      XDeleteProperty(xw.dpy, osc52win, osc52atom);
      XFlush(xw.dpy);
      return;
    }
    if (format != 8) {
      if (data)
        XFree(data);
      osc52finish(1);
      return;
    }
    if (data && nitems > 0)
      osc52append(data, nitems);
    if (data)
      XFree(data);
    ofs += nitems * format / 32;
  } while (rem > 0);

  if (is_prop) {
    XDeleteProperty(xw.dpy, osc52win, osc52atom);
    XFlush(xw.dpy);
  } else {
    osc52finish(0);
  }
}

void xosc52read(char sel) {
  Atom selection;

  if (osc52state.active) {
    if (!osc52expired())
      return;
    osc52finish(1);
  }
  osc52win = XCreateSimpleWindow(xw.dpy, xw.win, 0, 0, 1, 1, 0, 0, 0);
  XSelectInput(xw.dpy, osc52win, PropertyChangeMask);
  osc52state.active = 1;
  osc52state.incr = 0;
  osc52state.overflow = 0;
  osc52state.sel = sel;
  osc52state.len = 0;
  osc52touch();
  selection = osc52selection();
  XConvertSelection(xw.dpy, selection, xsel.xtarget, osc52atom, osc52win,
                    CurrentTime);
  XFlush(xw.dpy);
}

void selclear_(XEvent *e) { selclear(); }

void selrequest(XEvent *e) {
  XSelectionRequestEvent *xsre;
  XSelectionEvent xev;
  Atom xa_targets, string, clipboard;
  char *seltext;

  xsre = (XSelectionRequestEvent *)e;
  xev.type = SelectionNotify;
  xev.requestor = xsre->requestor;
  xev.selection = xsre->selection;
  xev.target = xsre->target;
  xev.time = xsre->time;
  if (xsre->property == None)
    xsre->property = xsre->target;

  /* reject */
  xev.property = None;

  xa_targets = XInternAtom(xw.dpy, "TARGETS", 0);
  if (xsre->target == xa_targets) {
    /* respond with the supported type */
    string = xsel.xtarget;
    XChangeProperty(xsre->display, xsre->requestor, xsre->property, XA_ATOM, 32,
                    PropModeReplace, (uchar *)&string, 1);
    xev.property = xsre->property;
  } else if (xsre->target == xsel.xtarget || xsre->target == XA_STRING) {
    /*
     * xith XA_STRING non ascii characters may be incorrect in the
     * requestor. It is not our problem, use utf8.
     */
    clipboard = XInternAtom(xw.dpy, "CLIPBOARD", 0);
    if (xsre->selection == XA_PRIMARY) {
      seltext = xsel.primary;
    } else if (xsre->selection == clipboard) {
      seltext = xsel.clipboard;
    } else {
      fprintf(stderr, "Unhandled clipboard selection 0x%lx\n", xsre->selection);
      return;
    }
    if (seltext != NULL) {
      XChangeProperty(xsre->display, xsre->requestor, xsre->property,
                      xsre->target, 8, PropModeReplace, (uchar *)seltext,
                      strlen(seltext));
      xev.property = xsre->property;
    }
  }

  /* all done, send a notification to the listener */
  if (!XSendEvent(xsre->display, xsre->requestor, 1, 0, (XEvent *)&xev))
    fprintf(stderr, "Error sending SelectionNotify event\n");
}

void setsel(char *str, Time t) {
  if (!str)
    return;

  free(xsel.primary);
  xsel.primary = str;

  XSetSelectionOwner(xw.dpy, XA_PRIMARY, xw.win, t);
  if (XGetSelectionOwner(xw.dpy, XA_PRIMARY) != xw.win)
    selclear();
}

void xsetsel(char *str) { setsel(str, CurrentTime); }

void brelease(XEvent *e) {
  if (mouseaction(e, 1))
    return;
  if (e->xbutton.button == Button1)
    mousesel(e, 1);
}

void bmotion(XEvent *e) {
  if (!xw.pointerisvisible) {
    XDefineCursor(xw.dpy, xw.win, xw.vpointer);
    xw.pointerisvisible = 1;
    if (!IS_SET(MODE_MOUSEMANY))
      xsetpointermotion(0);
  }

  if (IS_SET(MODE_MOUSE) && !(e->xbutton.state & forcemousemod)) {
    mousereport(e);
    return;
  }

  mousesel(e, 0);
}

static const struct {
  const char *name;
  int x, y;
} placements[] = {
    {"top-left", -1, -1},   {"top", 0, -1},    {"top-right", 1, -1},
    {"left", -1, 0},        {"center", 0, 0},  {"right", 1, 0},
    {"bottom-left", -1, 1}, {"bottom", 0, 1},  {"bottom-right", 1, 1},
};

static void cresize_layout(int width, int height) {
  int col, row, align_x = 0, align_y = 0;
  size_t i;

  if (width != 0)
    win.w = width;
  if (height != 0)
    win.h = height;

  col = (win.w - 2 * borderpx) / win.cw;
  row = (win.h - 2 * borderpx) / win.ch;
  col = MAX(1, col);
  row = MAX(1, row);

  for (i = 0; i < LEN(placements); i++) {
    if (!strcmp(placement_strategy, placements[i].name)) {
      align_x = placements[i].x;
      align_y = placements[i].y;
      break;
    }
  }
  if (i == LEN(placements))
    die("invalid placement_strategy: %s\n", placement_strategy);

  if (align_x < 0)
    win.hborderpx = borderpx;
  else if (align_x > 0)
    win.hborderpx = win.w - borderpx - col * win.cw;
  else
    win.hborderpx = (win.w - col * win.cw) / 2;

  if (align_y < 0)
    win.vborderpx = borderpx;
  else if (align_y > 0)
    win.vborderpx = win.h - borderpx - row * win.ch;
  else
    win.vborderpx = (win.h - row * win.ch) / 2;

  tresize(col, row);
  xresize(col, row);
}

void cresize(int width, int height) {
  cresize_layout(width, height);
  ttyresize(win.tw, win.th);
}

#define SIXEL_MAX_W 4096
#define SIXEL_MAX_H 4096
#define SIXEL_MAX_PIXELS (4 * 1024 * 1024)
#define SIXEL_MAX_REGS 256
#define SIXEL_MAX_IMAGES 16

typedef struct {
  int used;
  int w, h;
  int col;
  Line line;
  uint32_t *pix;
  Pixmap pm;
  Picture pic;
} SixelImage;

static SixelImage sixel_images[2][SIXEL_MAX_IMAGES];
static int sixel_count;
static const unsigned char sixel_default_palette[16][3] = {
    {0, 0, 0},     {0, 0, 100},   {100, 0, 0},   {0, 100, 0},
    {100, 0, 100}, {0, 100, 100}, {100, 100, 0}, {100, 100, 100},
    {50, 50, 50},  {50, 50, 100}, {100, 50, 50}, {50, 100, 50},
    {100, 50, 100}, {50, 100, 100}, {100, 100, 50}, {90, 90, 90},
};

static int sixel_clamp(int v, int lo, int hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

static unsigned char sixel_pct_byte(int v) {
  return (unsigned char)((sixel_clamp(v, 0, 100) * 255 + 50) / 100);
}

static int sixel_parse_uint(const char **pp, const char *end, int *out) {
  const char *p = *pp;
  int v = 0, any = 0;

  while (p < end && *p >= '0' && *p <= '9') {
    any = 1;
    if (v < 1000000)
      v = v * 10 + (*p - '0');
    p++;
  }
  *pp = p;
  if (!any)
    return 0;
  *out = v;
  return 1;
}

static int sixel_parse_params(const char **pp, const char *end, int *vals,
                              int max) {
  const char *p = *pp;
  int n = 0;

  while (n < max) {
    int v = 0;
    if (p < end && *p >= '0' && *p <= '9') {
      if (!sixel_parse_uint(&p, end, &v))
        break;
    }
    vals[n++] = v;
    if (p < end && *p == ';') {
      p++;
      continue;
    }
    break;
  }
  *pp = p;
  return n;
}

static int sixel_header(const char *s, size_t len, int *p1, int *p2, int *p3,
                        const char **data, size_t *dlen) {
  const char *p = s, *end = s + len;
  int params[3] = {0, 0, 0}, n = 0;

  while (p < end) {
    if (*p == 'q') {
      p++;
      *p1 = params[0];
      *p2 = params[1];
      *p3 = params[2];
      *data = p;
      *dlen = (size_t)(end - p);
      return 1;
    }
    int v = 0;
    if (*p >= '0' && *p <= '9') {
      if (!sixel_parse_uint(&p, end, &v))
        return 0;
    } else if (*p != ';') {
      return 0;
    }
    if (n < 3)
      params[n++] = v;
    if (p < end && *p == ';') {
      p++;
      continue;
    }
    if (p < end && *p == 'q') {
      p++;
      *p1 = params[0];
      *p2 = params[1];
      *p3 = params[2];
      *data = p;
      *dlen = (size_t)(end - p);
      return 1;
    }
    return 0;
  }
  return 0;
}

static int sixel_scan(const char *s, size_t len, int *out_w, int *out_h) {
  const char *p = s, *end = s + len;
  int x = 0, y = 0, max_x = 0, max_y = 0;
  int decl_w = 0, decl_h = 0, repeat = 0;

  while (p < end) {
    unsigned char c = (unsigned char)*p++;
    if (c >= '?' && c <= '~') {
      int r = repeat > 0 ? repeat : 1;
      repeat = 0;
      if (x < SIXEL_MAX_W) {
        if (r > SIXEL_MAX_W - x)
          r = SIXEL_MAX_W - x;
        x += r;
        if (x > max_x)
          max_x = x;
      }
      if (y + 6 > SIXEL_MAX_H)
        return 0;
      if (y + 6 > max_y)
        max_y = y + 6;
    } else if (c == '!') {
      int v;
      repeat = sixel_parse_uint(&p, end, &v) ? v : 0;
    } else if (c == '"') {
      int vals[4] = {0, 0, 0, 0};
      int n = sixel_parse_params(&p, end, vals, 4);
      if (n >= 3 && vals[2] > 0)
        decl_w = vals[2];
      if (n >= 4 && vals[3] > 0)
        decl_h = vals[3];
    } else if (c == '#') {
      int vals[5] = {0, 0, 0, 0, 0};
      sixel_parse_params(&p, end, vals, 5);
    } else if (c == '$') {
      x = 0;
    } else if (c == '-') {
      x = 0;
      y += 6;
      if (y > SIXEL_MAX_H)
        return 0;
    }
  }

  int w = decl_w > 0 ? decl_w : max_x;
  int h = decl_h > 0 ? decl_h : max_y;
  if (w <= 0 || h <= 0 || w > SIXEL_MAX_W || h > SIXEL_MAX_H)
    return 0;
  if ((long long)w * h > SIXEL_MAX_PIXELS)
    return 0;
  *out_w = w;
  *out_h = h;
  return 1;
}

static uint32_t sixel_rgb(int r, int g, int b) {
  return 0xFF000000U | ((uint32_t)sixel_pct_byte(r) << 16) |
         ((uint32_t)sixel_pct_byte(g) << 8) | (uint32_t)sixel_pct_byte(b);
}

static double sixel_hue2rgb(double p, double q, double t) {
  if (t < 0.0)
    t += 1.0;
  if (t > 1.0)
    t -= 1.0;
  if (t < 1.0 / 6.0)
    return p + (q - p) * 6.0 * t;
  if (t < 0.5)
    return q;
  if (t < 2.0 / 3.0)
    return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
  return p;
}

static void sixel_hls_rgb(int hue, int light, int sat, uint8_t *r, uint8_t *g,
                          uint8_t *b) {
  double h = (double)sixel_clamp(hue, 0, 360) / 360.0;
  double l = (double)sixel_clamp(light, 0, 100) / 100.0;
  double s = (double)sixel_clamp(sat, 0, 100) / 100.0;
  double rr, gg, bb;

  if (h >= 1.0)
    h -= 1.0;
  if (s == 0.0) {
    rr = gg = bb = l;
  } else {
    double q = l < 0.5 ? l * (1.0 + s) : l + s - l * s;
    double p = 2.0 * l - q;
    rr = sixel_hue2rgb(p, q, h + 1.0 / 3.0);
    gg = sixel_hue2rgb(p, q, h);
    bb = sixel_hue2rgb(p, q, h - 1.0 / 3.0);
  }
  *r = (uint8_t)(rr * 255.0 + 0.5);
  *g = (uint8_t)(gg * 255.0 + 0.5);
  *b = (uint8_t)(bb * 255.0 + 0.5);
}

static void sixel_palette_reset(uint32_t *pal) {
  int i;
  for (i = 0; i < SIXEL_MAX_REGS; i++) {
    if (i < 16)
      pal[i] = sixel_rgb(sixel_default_palette[i][0],
                         sixel_default_palette[i][1],
                         sixel_default_palette[i][2]);
    else
      pal[i] = 0xFF000000U;
  }
}

static void sixel_decode(const char *s, size_t len, int w, int h, int transparent,
                         uint32_t bg, uint32_t *pix, uint32_t *pal) {
  const char *p = s, *end = s + len;
  int x = 0, y = 0, repeat = 0, cur = 0;
  size_t i;

  for (i = 0; i < (size_t)w * (size_t)h; i++)
    pix[i] = transparent ? 0U : bg;

  while (p < end) {
    unsigned char c = (unsigned char)*p++;
    if (c >= '?' && c <= '~') {
      int val = c - '?';
      int r = repeat > 0 ? repeat : 1;
      repeat = 0;
      if (x < w && y < h) {
        int n, bit;
        if (r > w - x)
          r = w - x;
        for (n = 0; n < r; n++, x++) {
          for (bit = 0; bit < 6; bit++) {
            int py = y + bit;
            if (py >= h)
              break;
            if (val & (1 << bit))
              pix[(size_t)py * w + x] = pal[cur];
            else if (!transparent)
              pix[(size_t)py * w + x] = bg;
          }
        }
      }
    } else if (c == '!') {
      int v;
      repeat = sixel_parse_uint(&p, end, &v) ? v : 0;
    } else if (c == '"') {
      int vals[4] = {0, 0, 0, 0};
      sixel_parse_params(&p, end, vals, 4);
    } else if (c == '#') {
      int vals[5] = {0, 0, 0, 0, 0};
      int n = sixel_parse_params(&p, end, vals, 5);
      if (n >= 1 && vals[0] >= 0 && vals[0] < SIXEL_MAX_REGS) {
        int pc = vals[0];
        if (n >= 2) {
          int pu = vals[1];
          if (pu == 2) {
            pal[pc] = sixel_rgb(vals[2], vals[3], vals[4]);
          } else if (pu == 1) {
            uint8_t r, g, b;
            sixel_hls_rgb(vals[2], vals[3], vals[4], &r, &g, &b);
            pal[pc] = 0xFF000000U | ((uint32_t)r << 16) |
                      ((uint32_t)g << 8) | (uint32_t)b;
          }
        }
        cur = pc;
      }
    } else if (c == '$') {
      x = 0;
    } else if (c == '-') {
      x = 0;
      y += 6;
      if (y > SIXEL_MAX_H)
        y = SIXEL_MAX_H;
    }
  }
}

static int sixel_upload(SixelImage *im) {
  XRenderPictFormat *fmt;
  XImage *ximg;
  GC gc;

  fmt = XRenderFindStandardFormat(xw.dpy, PictStandardARGB32);
  if (!fmt)
    return 0;
  im->pm = XCreatePixmap(xw.dpy, xw.win, im->w, im->h, 32);
  if (!im->pm)
    return 0;
  ximg = XCreateImage(xw.dpy, xw.vis, 32, ZPixmap, 0, (char *)im->pix, im->w,
                      im->h, 32, im->w * 4);
  if (!ximg) {
    XFreePixmap(xw.dpy, im->pm);
    im->pm = 0;
    return 0;
  }
  gc = XCreateGC(xw.dpy, im->pm, 0, NULL);
  if (!gc) {
    ximg->data = NULL;
    XDestroyImage(ximg);
    XFreePixmap(xw.dpy, im->pm);
    im->pm = 0;
    return 0;
  }
  XPutImage(xw.dpy, im->pm, gc, ximg, 0, 0, 0, 0, im->w, im->h);
  XFreeGC(xw.dpy, gc);
  ximg->data = NULL;
  XDestroyImage(ximg);
  im->pic = XRenderCreatePicture(xw.dpy, im->pm, fmt, 0, NULL);
  if (!im->pic) {
    XFreePixmap(xw.dpy, im->pm);
    im->pm = 0;
    return 0;
  }
  return 1;
}

static void sixel_free_image(SixelImage *im) {
  if (!im->used)
    return;
  if (xw.dpy) {
    if (im->pic)
      XRenderFreePicture(xw.dpy, im->pic);
    if (im->pm)
      XFreePixmap(xw.dpy, im->pm);
  }
  free(im->pix);
  memset(im, 0, sizeof(*im));
  sixel_count--;
}

int xsixel_dcs(const char *s, size_t len, int col, Line line, int screen) {
  int p1, p2, p3, w, h, i, slot = -1;
  const char *data;
  size_t dlen;
  uint32_t *pix, pal[SIXEL_MAX_REGS];
  uint32_t bg;
  SixelImage *im;

  if (screen < 0 || screen > 1)
    return 0;
  if (!sixel_header(s, len, &p1, &p2, &p3, &data, &dlen))
    return 0;
  (void)p1;
  (void)p3;
  if (!sixel_scan(data, dlen, &w, &h))
    return 0;
  for (i = 0; i < SIXEL_MAX_IMAGES; i++) {
    if (!sixel_images[screen][i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0)
    return 0;
  pix = xmalloc((size_t)w * (size_t)h * sizeof(uint32_t));
  if (!pix)
    return 0;
  sixel_palette_reset(pal);
  /* defaultbg.pixel is premultiplied for X11 ARGB compositing. */
  bg = 0xFF000000U |
       ((uint32_t)(dc.col[defaultbg].color.red >> 8) << 16) |
       ((uint32_t)(dc.col[defaultbg].color.green >> 8) << 8) |
       (uint32_t)(dc.col[defaultbg].color.blue >> 8);
  sixel_decode(data, dlen, w, h, p2 == 1, bg, pix, pal);
  im = &sixel_images[screen][slot];
  im->used = 1;
  sixel_count++;
  im->w = w;
  im->h = h;
  im->col = col;
  im->line = line;
  im->pix = pix;
  im->pm = 0;
  im->pic = 0;
  if (!sixel_upload(im)) {
    sixel_free_image(im);
    return 0;
  }
  return (h + win.ch - 1) / win.ch;
}

void xsixel_draw(int screen, Line *lines, int nlines) {
  XRenderPictFormat *fmt;
  Picture dst;
  int i;

  if (screen < 0 || screen > 1 || !xw.dpy || !xw.buf)
    return;
  for (i = 0; i < SIXEL_MAX_IMAGES; i++)
    if (sixel_images[screen][i].used && sixel_images[screen][i].pic)
      break;
  if (i == SIXEL_MAX_IMAGES)
    return;
  fmt = XRenderFindVisualFormat(xw.dpy, xw.vis);
  if (!fmt)
    return;
  dst = XRenderCreatePicture(xw.dpy, xw.buf, fmt, 0, NULL);
  if (!dst)
    return;
  for (i = 0; i < SIXEL_MAX_IMAGES; i++) {
    SixelImage *im = &sixel_images[screen][i];
    int ix, iy, x0, y0, x1, y1, vrow;
    if (!im->used || !im->pic)
      continue;
    for (vrow = 0; vrow < nlines; vrow++)
      if (lines[vrow] == im->line)
        break;
    if (vrow == nlines)
      continue;
    ix = win.hborderpx + im->col * win.cw;
    iy = win.vborderpx + vrow * win.ch;
    x0 = MAX(ix, win.hborderpx);
    y0 = MAX(iy, win.vborderpx);
    x1 = MIN(ix + im->w, win.hborderpx + win.tw);
    y1 = MIN(iy + im->h, win.vborderpx + win.th);
    x0 = MAX(x0, 0);
    y0 = MAX(y0, 0);
    x1 = MIN(x1, win.w);
    y1 = MIN(y1, win.h);
    if (x0 >= x1 || y0 >= y1)
      continue;
    XRenderComposite(xw.dpy, PictOpOver, im->pic, None, dst, x0 - ix, y0 - iy,
                     0, 0, x0, y0, (unsigned)(x1 - x0),
                     (unsigned)(y1 - y0));
    xdamage_rect(x0, y0, x1, y1);
  }
  XRenderFreePicture(xw.dpy, dst);
}

int xsixel_clear(int screen) {
  int i, n = 0;

  if (screen < 0 || screen > 1)
    return 0;
  for (i = 0; i < SIXEL_MAX_IMAGES; i++) {
    SixelImage *im = &sixel_images[screen][i];
    if (!im->used)
      continue;
    sixel_free_image(im);
    n++;
  }
  return n;
}

int xsixel_clear_line(Line line) {
  int s, i, n = 0;

  for (s = 0; s < 2; s++) {
    for (i = 0; i < SIXEL_MAX_IMAGES; i++) {
      SixelImage *im = &sixel_images[s][i];
      if (im->used && im->line == line) {
        sixel_free_image(im);
        n++;
      }
    }
  }
  return n;
}

int xsixel_clear_range(Line *lines, int nlines, int row, int x1, int x2) {
  int s, i, n = 0;

  if (sixel_count == 0 || win.cw <= 0 || win.ch <= 0 || row < 0 ||
      row >= nlines)
    return 0;
  for (s = 0; s < 2; s++) {
    for (i = 0; i < SIXEL_MAX_IMAGES; i++) {
      SixelImage *im = &sixel_images[s][i];
      int r0, rows, cols;
      if (!im->used)
        continue;
      for (r0 = 0; r0 < nlines; r0++)
        if (lines[r0] == im->line)
          break;
      if (r0 == nlines)
        continue;
      rows = (im->h + win.ch - 1) / win.ch;
      if (row < r0 || row >= r0 + rows)
        continue;
      cols = (im->w + win.cw - 1) / win.cw;
      if (x2 < im->col || x1 >= im->col + cols)
        continue;
      sixel_free_image(im);
      n++;
    }
  }
  return n;
}

void xsixel_clear_all(void) {
  xsixel_clear(0);
  xsixel_clear(1);
}

void xresize(int col, int row) {
  win.tw = col * win.cw;
  win.th = row * win.ch;

  xsixel_clear_all();
  XFreePixmap(xw.dpy, xw.buf);
  xw.buf = XCreatePixmap(xw.dpy, xw.win, win.w, win.h, xw.depth);
  XftDrawChange(xw.draw, xw.buf);
  xclear(0, 0, win.w, win.h);

  /* resize to new width */
  xw.specbuf = xrealloc(xw.specbuf, col * sizeof(GlyphFontSpec));
}

ushort sixd_to_16bit(int x) { return x == 0 ? 0 : 0x3737 + 0x2828 * x; }

static char *rootresourcemanager(void) {
  Atom type;
  int format;
  unsigned long n, after;
  unsigned char *prop = NULL;
  char *res;

  if (XGetWindowProperty(xw.dpy, DefaultRootWindow(xw.dpy),
                         XA_RESOURCE_MANAGER, 0, 0x1fffffffL, False,
                         XA_STRING, &type, &format, &n, &after,
                         &prop) != Success)
    return NULL;
  if (!prop || type != XA_STRING || format != 8 || n == 0) {
    if (prop)
      XFree(prop);
    return NULL;
  }
  res = xmalloc(n + 1);
  memcpy(res, prop, n);
  res[n] = '\0';
  XFree(prop);
  return res;
}

static char *xrdbstring(XrmDatabase xrdb, const char *name) {
  char *type, *s;
  XrmValue value;
  size_t len = 0;

  if (!XrmGetResource(xrdb, name, NULL, &type, &value) || !value.addr)
    return NULL;
  while (len < value.size && value.addr[len])
    len++;
  while (len > 0 &&
         (value.addr[len - 1] == ' ' || value.addr[len - 1] == '\t'))
    len--;
  if (len == 0)
    return NULL;
  s = xmalloc(len + 1);
  memcpy(s, value.addr, len);
  s[len] = '\0';
  return s;
}

static int validhexcolor(const char *s) {
  int i;

  if (!s || s[0] != '#' || strlen(s) != 7)
    return 0;
  for (i = 1; i < 7; i++)
    if (!isxdigit((unsigned char)s[i]))
      return 0;
  return 1;
}

static void xloadtheme(void) {
  static const char *names[THEME_COLORS] = {
      "palette.color0",         "palette.color1",
      "palette.color2",         "palette.color3",
      "palette.color4",         "palette.color5",
      "palette.color6",         "palette.color7",
      "palette.color8",         "palette.color9",
      "palette.color10",        "palette.color11",
      "palette.color12",        "palette.color13",
      "palette.color14",        "palette.color15",
      "palette.foreground",     "palette.background",
      "palette.cursor",         "palette.reverse_cursor",
  };
  XrmDatabase xrdb;
  char *resm, *s;
  char colors[THEME_COLORS][8];
  int i, j;

  if (!(resm = rootresourcemanager()))
    return;
  xrdb = XrmGetStringDatabase(resm);
  free(resm);
  if (!xrdb)
    return;
  for (i = 0; i < THEME_COLORS; i++) {
    s = xrdbstring(xrdb, names[i]);
    if (!s || !validhexcolor(s)) {
      free(s);
      XrmDestroyDatabase(xrdb);
      return;
    }
    memcpy(colors[i], s, 7);
    colors[i][7] = '\0';
    for (j = 1; j < 7; j++)
      colors[i][j] = tolower((unsigned char)colors[i][j]);
    free(s);
  }
  XrmDestroyDatabase(xrdb);
  memcpy(themecolors, colors, sizeof(themecolors));
  themecolormask = (1U << THEME_COLORS) - 1;
}

const char *getcolorname(int i) {
  if (i >= 0 && i < 16 && (themecolormask & (1U << i)))
    return themecolors[i];
  if (i == (int)defaultfg && (themecolormask & (1U << THEME_FG)))
    return themecolors[THEME_FG];
  if (i == (int)defaultbg && (themecolormask & (1U << THEME_BG)))
    return themecolors[THEME_BG];
  if (i == (int)defaultcs && (themecolormask & (1U << THEME_CS)))
    return themecolors[THEME_CS];
  if (i == (int)defaultrcs && (themecolormask & (1U << THEME_RCS)))
    return themecolors[THEME_RCS];
  return colorname[i];
}

int xloadcolor(int i, const char *name, Color *ncolor) {
  XRenderColor color = {.alpha = 0xffff};

  if (!name) {
    if (BETWEEN(i, 16, 255)) {  /* 256 color */
      if (i < 6 * 6 * 6 + 16) { /* same colors as xterm */
        color.red = sixd_to_16bit(((i - 16) / 36) % 6);
        color.green = sixd_to_16bit(((i - 16) / 6) % 6);
        color.blue = sixd_to_16bit(((i - 16) / 1) % 6);
      } else { /* greyscale */
        color.red = 0x0808 + 0x0a0a * (i - (6 * 6 * 6 + 16));
        color.green = color.blue = color.red;
      }
      return XftColorAllocValue(xw.dpy, xw.vis, xw.cmap, &color, ncolor);
    } else
      name = getcolorname(i);
  }

  return XftColorAllocName(xw.dpy, xw.vis, xw.cmap, name, ncolor);
}

static void applybgalpha(Color *c) {
  unsigned long rgb = c->pixel & 0x00FFFFFF;
  unsigned char a = (unsigned char)(0xff * alpha);
  unsigned char r = (rgb >> 16) & 0xff;
  unsigned char g = (rgb >> 8) & 0xff;
  unsigned char b = rgb & 0xff;
  unsigned char pr = (unsigned char)((unsigned int)r * a / 255);
  unsigned char pg = (unsigned char)((unsigned int)g * a / 255);
  unsigned char pb = (unsigned char)((unsigned int)b * a / 255);

  c->color.alpha = (unsigned short)(0xffff * alpha);
  c->pixel = ((unsigned long)a << 24) | ((unsigned long)pr << 16) |
             ((unsigned long)pg << 8) | pb;
}

void xloadcols(void) {
  int i;
  static int loaded;
  Color *cp;

  if (loaded) {
    for (cp = dc.col; cp < &dc.col[dc.collen]; ++cp)
      XftColorFree(xw.dpy, xw.vis, xw.cmap, cp);
  } else {
    dc.collen = MAX(LEN(colorname), 256);
    dc.col = xmalloc(dc.collen * sizeof(Color));
  }

  for (i = 0; i < dc.collen; i++)
    if (!xloadcolor(i, NULL, &dc.col[i])) {
      if (getcolorname(i))
        die("could not allocate color '%s'\n", getcolorname(i));
      else
        die("could not allocate color %d\n", i);
    }

  /* set alpha value of bg color */
  if (opt_alpha) {
    char *end;
    alpha = strtof(opt_alpha, &end);
    if (end == opt_alpha || *end != '\0' || !(alpha >= 0.0 && alpha <= 1.0))
      die("invalid alpha: %s\n", opt_alpha);
  }
  applybgalpha(&dc.col[defaultbg]);
  loaded = 1;
}

int xsetcolorname(int x, const char *name) {
  Color ncolor;

  if (x < 0 || (size_t)x >= dc.collen)
    return 1;

  if (!xloadcolor(x, name, &ncolor))
    return 1;
  if (x == (int)defaultbg)
    applybgalpha(&ncolor);

  XftColorFree(xw.dpy, xw.vis, xw.cmap, &dc.col[x]);
  dc.col[x] = ncolor;

  return 0;
}

int xgetcolor(int x, unsigned short *r, unsigned short *g, unsigned short *b) {
  if (x < 0 || (size_t)x >= dc.collen)
    return 1;
  /* Xft stores #RRGGBB in the high byte; replicate it for 16-bit OSC RGB. */
  *r = (dc.col[x].color.red >> 8) * 0x101;
  *g = (dc.col[x].color.green >> 8) * 0x101;
  *b = (dc.col[x].color.blue >> 8) * 0x101;
  return 0;
}

int xcolorscheme(void) {
  XRenderColor *c = &dc.col[defaultbg].color;
  unsigned long luma =
      299UL * c->red + 587UL * c->green + 114UL * c->blue;

  return luma / 1000 > 0x8000 ? 2 : 1;
}

static void loadcursorresources(void) {
  XrmDatabase xrdb;
  char *resm, *theme = NULL, *s;
  const char *env;
  int size = 0;

  if ((env = getenv("XCURSOR_THEME")) && *env)
    theme = xstrdup(env);
  if ((env = getenv("XCURSOR_SIZE")) && atoi(env) > 0)
    size = atoi(env);
  if (!theme || size <= 0) {
    resm = rootresourcemanager();
    if (resm) {
      xrdb = XrmGetStringDatabase(resm);
      free(resm);
      if (xrdb) {
        if (!theme)
          theme = xrdbstring(xrdb, "Xcursor.theme");
        if (size <= 0) {
          s = xrdbstring(xrdb, "Xcursor.size");
          if (s) {
            size = atoi(s);
            free(s);
            if (size <= 0 || size > 1024)
              size = 0;
          }
        }
        XrmDestroyDatabase(xrdb);
      }
    }
  }
  if (!theme) {
    env = cursortheme ? cursortheme : XcursorGetTheme(xw.dpy);
    if (!env || !*env)
      env = "default";
    theme = xstrdup(env);
  }
  if (size <= 0)
    size = cursorsize > 0 ? cursorsize : XcursorGetDefaultSize(xw.dpy);
  if (!cursortheme || cursorsize != size || strcmp(cursortheme, theme) != 0)
    cursorsdirty = 1;
  free(cursortheme);
  cursortheme = theme;
  cursorsize = size;
}

static void getmousecolors(XColor *fg, XColor *bg) {
  if (XParseColor(xw.dpy, xw.cmap, getcolorname(mousefg), fg) == 0) {
    fg->red = fg->green = fg->blue = 0xffff;
  }
  if (XParseColor(xw.dpy, xw.cmap, getcolorname(mousebg), bg) == 0) {
    bg->red = bg->green = bg->blue = 0x0000;
  }
}

static Cursor createpointer(const char *theme, int size) {
  Cursor cursor = None;
  XColor fg, bg;
  XcursorImages *images;
  unsigned int shape = mouseshape;

  if (theme && size > 0 &&
      (images = XcursorShapeLoadImages(shape, theme, size))) {
    cursor = XcursorImagesLoadCursor(xw.dpy, images);
    XcursorImagesDestroy(images);
  }
  if (!cursor) {
    cursor = XCreateFontCursor(xw.dpy, shape);
    getmousecolors(&fg, &bg);
    XRecolorCursor(xw.dpy, cursor, &fg, &bg);
  }
  return cursor;
}

static void refreshcursor(void) {
  Cursor cursor = createpointer(cursortheme, cursorsize);

  if (!cursor)
    return;
  if (xw.pointerisvisible)
    XDefineCursor(xw.dpy, xw.win, cursor);
  if (xw.vpointer)
    XFreeCursor(xw.dpy, xw.vpointer);
  xw.vpointer = cursor;
}

static void reloadcursors(void) {
  if (!cursorsdirty)
    return;
  refreshcursor();
  cursorsdirty = 0;
}

static void reloadtheme(void) {
  int scheme = xcolorscheme(), newscheme;

  xloadtheme();
  xloadcols();
  loadcursorresources();
  reloadcursors();
  XSetWindowBackground(xw.dpy, xw.win, dc.col[defaultbg].pixel);
  XSetWindowBorder(xw.dpy, xw.win, dc.col[defaultbg].pixel);
  XSetForeground(xw.dpy, dc.gc, dc.col[defaultbg].pixel);
  redraw();
  newscheme = xcolorscheme();
  if (newscheme != scheme)
    ttynotifycolorscheme(newscheme);
}

/*
 * Absolute coordinates.
 */
static Color xpremulcolor(const Color *c) {
  Color out = *c;

  if (out.color.alpha < 0xffff) {
    out.color.red = (unsigned short)((uint32_t)out.color.red *
                                     out.color.alpha / 0xffff);
    out.color.green = (unsigned short)((uint32_t)out.color.green *
                                       out.color.alpha / 0xffff);
    out.color.blue = (unsigned short)((uint32_t)out.color.blue *
                                      out.color.alpha / 0xffff);
  }
  return out;
}

void xclear(int x1, int y1, int x2, int y2) {
  const Color *c = &dc.col[IS_SET(MODE_REVERSE) ? defaultfg : defaultbg];
  Color premul = xpremulcolor(c);

  xdamage_rect(x1, y1, x2, y2);
  XftDrawRect(xw.draw, c->color.alpha < 0xffff ? &premul : c,
              x1, y1, x2 - x1, y2 - y1);
}

void xhints(void) {
  /* Keep WM_CLASS stable; termname is the TERM value, not the class. */
  XClassHint class = {opt_name ? opt_name : "st",
                      opt_class ? opt_class : "st"};
  XWMHints wm = {.flags = InputHint, .input = 1};
  XSizeHints *sizeh;

  sizeh = XAllocSizeHints();

  sizeh->flags = PSize | PResizeInc | PBaseSize | PMinSize;
  sizeh->height = win.h;
  sizeh->width = win.w;
  sizeh->height_inc = 1;
  sizeh->width_inc = 1;
  sizeh->base_height = 2 * borderpx;
  sizeh->base_width = 2 * borderpx;
  sizeh->min_height = win.ch + 2 * borderpx;
  sizeh->min_width = win.cw + 2 * borderpx;
  if (xw.isfixed) {
    sizeh->flags |= PMaxSize;
    sizeh->min_width = sizeh->max_width = win.w;
    sizeh->min_height = sizeh->max_height = win.h;
  }
  if (xw.gm & (XValue | YValue)) {
    sizeh->flags |= USPosition | PWinGravity;
    sizeh->x = xw.l;
    sizeh->y = xw.t;
    sizeh->win_gravity = xgeommasktogravity(xw.gm);
  }

  XSetWMProperties(xw.dpy, xw.win, NULL, NULL, NULL, 0, sizeh, &wm, &class);
  XFree(sizeh);
}

int xgeommasktogravity(int mask) {
  switch (mask & (XNegative | YNegative)) {
  case 0:
    return NorthWestGravity;
  case XNegative:
    return NorthEastGravity;
  case YNegative:
    return SouthWestGravity;
  }

  return SouthEastGravity;
}

int xloadfont(Font *f, FcPattern *pattern) {
  FcPattern *configured;
  FcPattern *match;
  FcResult result;
  XGlyphInfo extents;
  int wantattr, haveattr;

  /*
   * Manually configure instead of calling XftMatchFont
   * so that we can use the configured pattern for
   * "missing glyph" lookups.
   */
  configured = FcPatternDuplicate(pattern);
  if (!configured)
    return 1;

  FcConfigSubstitute(NULL, configured, FcMatchPattern);
  XftDefaultSubstitute(xw.dpy, xw.scr, configured);

  match = FcFontMatch(NULL, configured, &result);
  if (!match) {
    FcPatternDestroy(configured);
    return 1;
  }

  if (!(f->match = XftFontOpenPattern(xw.dpy, match))) {
    FcPatternDestroy(configured);
    FcPatternDestroy(match);
    return 1;
  }

  if ((XftPatternGetInteger(pattern, "slant", 0, &wantattr) ==
       XftResultMatch)) {
    /*
     * Check if xft was unable to find a font with the appropriate
     * slant but gave us one anyway. Try to mitigate.
     */
    if ((XftPatternGetInteger(f->match->pattern, "slant", 0, &haveattr) !=
         XftResultMatch) ||
        haveattr < wantattr) {
      f->badslant = 1;
      fputs("font slant does not match\n", stderr);
    }
  }

  if ((XftPatternGetInteger(pattern, "weight", 0, &wantattr) ==
       XftResultMatch)) {
    if ((XftPatternGetInteger(f->match->pattern, "weight", 0, &haveattr) !=
         XftResultMatch) ||
        haveattr != wantattr) {
      f->badweight = 1;
      fputs("font weight does not match\n", stderr);
    }
  }

  XftTextExtentsUtf8(xw.dpy, f->match, (const FcChar8 *)ascii_printable,
                     strlen(ascii_printable), &extents);

  f->set = NULL;
  f->pattern = configured;

  f->ascent = f->match->ascent;
  f->descent = f->match->descent;
  f->lbearing = 0;
  f->rbearing = f->match->max_advance_width;

  f->height = f->ascent + f->descent;
  f->width = DIVCEIL(extents.xOff, strlen(ascii_printable));

  return 0;
}

void xloadfonts(const char *fontstr, double fontsize) {
  FcPattern *pattern;

  if (fontstr[0] == '-')
    pattern = XftXlfdParse(fontstr, False, False);
  else
    pattern = FcNameParse((const FcChar8 *)fontstr);

  if (!pattern)
    die("can't open font %s\n", fontstr);

  if (fontsize <= 0)
    fontsize = defaultfontsize > 0 ? defaultfontsize : 12;
  FcPatternDel(pattern, FC_PIXEL_SIZE);
  FcPatternDel(pattern, FC_SIZE);
  FcPatternAddDouble(pattern, FC_PIXEL_SIZE, fontsize);
  usedfontsize = fontsize;

  if (xloadfont(&dc.font, pattern))
    die("can't open font %s\n", fontstr);

  /* Setting character width and height. */
  win.cw = ceilf(dc.font.width * cwscale);
  win.ch = ceilf(dc.font.height * chscale);
  win.cyo = ceilf(dc.font.height * (chscale - 1) / 2);

  FcPatternDel(pattern, FC_SLANT);
  FcPatternAddInteger(pattern, FC_SLANT, FC_SLANT_ITALIC);
  if (xloadfont(&dc.ifont, pattern))
    die("can't open font %s\n", fontstr);

  FcPatternDel(pattern, FC_WEIGHT);
  FcPatternAddInteger(pattern, FC_WEIGHT, FC_WEIGHT_BOLD);
  if (xloadfont(&dc.ibfont, pattern))
    die("can't open font %s\n", fontstr);

  FcPatternDel(pattern, FC_SLANT);
  FcPatternAddInteger(pattern, FC_SLANT, FC_SLANT_ROMAN);
  if (xloadfont(&dc.bfont, pattern))
    die("can't open font %s\n", fontstr);

  FcPatternDestroy(pattern);
}

int xloadsparefont(FcPattern *pattern, int flags) {
  FcPattern *match;
  FcResult result;

  match = FcFontMatch(NULL, pattern, &result);
  if (!match) {
    return 1;
  }

  if (!(frc[frclen].font = XftFontOpenPattern(xw.dpy, match))) {
    FcPatternDestroy(match);
    return 1;
  }

  frc[frclen].flags = flags;
  /* Believe U+0000 glyph will present in each default font */
  frc[frclen].unicodep = 0;
  frclen++;

  return 0;
}

void xloadsparefonts(void) {
  FcPattern *pattern;
  double size;
  int fc;
  char **fp;

  if (frclen != 0)
    die("can't embed spare fonts. cache isn't empty");

  /* Calculate count of spare fonts */
  fc = sizeof(fonts) / sizeof(*fonts) - 1;
  if (fc <= 0)
    return;

  /* Allocate memory for cache entries. */
  if (frccap < 4 * fc) {
    frccap += 4 * fc - frccap;
    frc = xrealloc(frc, frccap * sizeof(Fontcache));
  }

  size = usedfontsize > 0 ? usedfontsize : defaultfontsize;
  if (size <= 0)
    size = 12;

  for (fp = fonts + 1; fp - (fonts + 1) < fc; ++fp) {

    if (**fp == '-')
      pattern = XftXlfdParse(*fp, False, False);
    else
      pattern = FcNameParse((FcChar8 *)*fp);

    if (!pattern)
      die("can't open spare font %s\n", *fp);

    FcPatternDel(pattern, FC_PIXEL_SIZE);
    FcPatternDel(pattern, FC_SIZE);
    FcPatternAddDouble(pattern, FC_PIXEL_SIZE, size);
    FcPatternAddBool(pattern, FC_SCALABLE, 1);

    FcConfigSubstitute(NULL, pattern, FcMatchPattern);
    XftDefaultSubstitute(xw.dpy, xw.scr, pattern);

    if (xloadsparefont(pattern, FRC_NORMAL))
      die("can't open spare font %s\n", *fp);

    FcPatternDel(pattern, FC_SLANT);
    FcPatternAddInteger(pattern, FC_SLANT, FC_SLANT_ITALIC);
    if (xloadsparefont(pattern, FRC_ITALIC))
      die("can't open spare font %s\n", *fp);

    FcPatternDel(pattern, FC_WEIGHT);
    FcPatternAddInteger(pattern, FC_WEIGHT, FC_WEIGHT_BOLD);
    if (xloadsparefont(pattern, FRC_ITALICBOLD))
      die("can't open spare font %s\n", *fp);

    FcPatternDel(pattern, FC_SLANT);
    FcPatternAddInteger(pattern, FC_SLANT, FC_SLANT_ROMAN);
    if (xloadsparefont(pattern, FRC_BOLD))
      die("can't open spare font %s\n", *fp);

    FcPatternDestroy(pattern);
  }
}

void xunloadfont(Font *f) {
  XftFontClose(xw.dpy, f->match);
  FcPatternDestroy(f->pattern);
  if (f->set)
    FcFontSetDestroy(f->set);
}

void xunloadfonts(void) {
  /* Clear Harfbuzz font cache. */
  hbunloadfonts();

  /* Free the loaded fonts in the font cache.  */
  while (frclen > 0)
    XftFontClose(xw.dpy, frc[--frclen].font);

  xunloadfont(&dc.font);
  xunloadfont(&dc.bfont);
  xunloadfont(&dc.ifont);
  xunloadfont(&dc.ibfont);
}

int ximopen(Display *dpy) {
  XIMCallback imdestroy = {.client_data = NULL, .callback = ximdestroy};
  XICCallback icdestroy = {.client_data = NULL, .callback = xicdestroy};

  xw.ime.xim = XOpenIM(xw.dpy, NULL, NULL, NULL);
  if (xw.ime.xim == NULL)
    return 0;

  if (XSetIMValues(xw.ime.xim, XNDestroyCallback, &imdestroy, NULL))
    fprintf(stderr, "XSetIMValues: "
                    "Could not set XNDestroyCallback.\n");

  xw.ime.spotlist = XVaCreateNestedList(0, XNSpotLocation, &xw.ime.spot, NULL);

  if (xw.ime.xic == NULL) {
    xw.ime.xic = XCreateIC(xw.ime.xim, XNInputStyle,
                           XIMPreeditNothing | XIMStatusNothing, XNClientWindow,
                           xw.win, XNDestroyCallback, &icdestroy, NULL);
  }
  if (xw.ime.xic == NULL)
    fprintf(stderr, "XCreateIC: Could not create input context.\n");

  return 1;
}

void ximinstantiate(Display *dpy, XPointer client, XPointer call) {
  if (ximopen(dpy))
    XUnregisterIMInstantiateCallback(xw.dpy, NULL, NULL, NULL, ximinstantiate,
                                     NULL);
}

void ximdestroy(XIM xim, XPointer client, XPointer call) {
  xw.ime.xim = NULL;
  XRegisterIMInstantiateCallback(xw.dpy, NULL, NULL, NULL, ximinstantiate,
                                 NULL);
  XFree(xw.ime.spotlist);
}

int xicdestroy(XIC xim, XPointer client, XPointer call) {
  xw.ime.xic = NULL;
  return 1;
}

void xinit(int cols, int rows) {
  XGCValues gcvalues;
  //  Cursor cursor;
  Window parent;
  unsigned long thispid = (unsigned long)getpid();
  XColor xmousefg, xmousebg;
  XWindowAttributes attr;
  XVisualInfo vis;
  Pixmap blankpm;

  if (!(xw.dpy = XOpenDisplay(NULL)))
    die("can't open display\n");
  XkbSetDetectableAutoRepeat(xw.dpy, True, NULL);
  xw.scr = XDefaultScreen(xw.dpy);
  XSelectInput(xw.dpy, DefaultRootWindow(xw.dpy), PropertyChangeMask);
  xloadtheme();
  loadcursorresources();

  if (!(opt_embed && (parent = strtol(opt_embed, NULL, 0)))) {
    parent = XRootWindow(xw.dpy, xw.scr);
    xw.depth = 32;
  } else {
    if (!XGetWindowAttributes(xw.dpy, parent, &attr))
      die("could not get parent window attributes\n");
    xw.depth = attr.depth;
  }

  if (!XMatchVisualInfo(xw.dpy, xw.scr, xw.depth, TrueColor, &vis))
    die("could not find matching visual\n");
  xw.vis = vis.visual;

  /* font */
  if (!FcInit())
    die("could not init fontconfig.\n");

  usedfont = (opt_font == NULL) ? fonts[0] : opt_font;
  defaultfontsize = (opt_fontsize > 0) ? opt_fontsize : fontsize;
  usedfontsize = defaultfontsize;
  xloadfonts(usedfont, defaultfontsize);

  /* spare fonts */
  xloadsparefonts();

  /* colors */
  xw.cmap = XCreateColormap(xw.dpy, parent, xw.vis, None);
  xloadcols();

  /* adjust fixed window geometry */
  win.w = 2 * win.hborderpx + 2 * borderpx + cols * win.cw;
  win.h = 2 * win.vborderpx + 2 * borderpx + rows * win.ch;
  if (xw.gm & XNegative)
    xw.l += DisplayWidth(xw.dpy, xw.scr) - win.w - 2;
  if (xw.gm & YNegative)
    xw.t += DisplayHeight(xw.dpy, xw.scr) - win.h - 2;

  /* Events */
  xw.attrs.background_pixel = dc.col[defaultbg].pixel;
  xw.attrs.border_pixel = dc.col[defaultbg].pixel;
  xw.attrs.bit_gravity = NorthWestGravity;
  xw.attrs.event_mask = FocusChangeMask | KeyPressMask | KeyReleaseMask |
                        ExposureMask | VisibilityChangeMask |
                        StructureNotifyMask | ButtonMotionMask |
                        ButtonPressMask | ButtonReleaseMask;
  xw.attrs.colormap = xw.cmap;

  xw.win = XCreateWindow(xw.dpy, parent, xw.l, xw.t, win.w, win.h, 0, xw.depth,
                         InputOutput, xw.vis,
                         CWBackPixel | CWBorderPixel | CWBitGravity |
                             CWEventMask | CWColormap,
                         &xw.attrs);

  memset(&gcvalues, 0, sizeof(gcvalues));
  gcvalues.graphics_exposures = False;
  xw.buf = XCreatePixmap(xw.dpy, xw.win, win.w, win.h, xw.depth);
  dc.gc = XCreateGC(xw.dpy, xw.buf, GCGraphicsExposures, &gcvalues);
  XSetForeground(xw.dpy, dc.gc, dc.col[defaultbg].pixel);
  XFillRectangle(xw.dpy, xw.buf, dc.gc, 0, 0, win.w, win.h);

  /* font spec buffer */
  xw.specbuf = xmalloc(cols * sizeof(GlyphFontSpec));

  /* Xft rendering context */
  xw.draw = XftDrawCreate(xw.dpy, xw.buf, xw.vis, xw.cmap);

  /* input methods */
  if (!ximopen(xw.dpy)) {
    XRegisterIMInstantiateCallback(xw.dpy, NULL, NULL, NULL, ximinstantiate,
                                   NULL);
  }

  /* themed pointer, core shape fallback; blank cursor while typing */
  xw.pointerisvisible = 1;
  xw.vpointer = createpointer(cursortheme, cursorsize);
  XDefineCursor(xw.dpy, xw.win, xw.vpointer);
  cursorsdirty = 0;

  getmousecolors(&xmousefg, &xmousebg);
  blankpm = XCreateBitmapFromData(xw.dpy, xw.win, &(char){0}, 1, 1);
  xw.bpointer =
      XCreatePixmapCursor(xw.dpy, blankpm, blankpm, &xmousefg, &xmousebg, 0, 0);

  xw.xembed = XInternAtom(xw.dpy, "_XEMBED", False);
  osc52atom = XInternAtom(xw.dpy, "_ST_OSC52", False);
  xw.wmdeletewin = XInternAtom(xw.dpy, "WM_DELETE_WINDOW", False);
  xw.wmprotocols = XInternAtom(xw.dpy, "WM_PROTOCOLS", False);
  xw.netwmname = XInternAtom(xw.dpy, "_NET_WM_NAME", False);
  xw.netwmiconname = XInternAtom(xw.dpy, "_NET_WM_ICON_NAME", False);
  XSetWMProtocols(xw.dpy, xw.win, &xw.wmdeletewin, 1);

  xw.netwmpid = XInternAtom(xw.dpy, "_NET_WM_PID", False);
  XChangeProperty(xw.dpy, xw.win, xw.netwmpid, XA_CARDINAL, 32, PropModeReplace,
                  (uchar *)&thispid, 1);
  XChangeProperty(xw.dpy, xw.win, XInternAtom(xw.dpy, "_NET_WM_ICON", False),
                  XA_CARDINAL, 32, PropModeReplace, (uchar *)st_icon,
                  LEN(st_icon));

  win.mode = MODE_NUMLOCK;
  resettitle();
  xhints();
  XMapWindow(xw.dpy, xw.win);
  XSync(xw.dpy, False);

  clock_gettime(CLOCK_MONOTONIC, &xsel.tclick1);
  clock_gettime(CLOCK_MONOTONIC, &xsel.tclick2);
  xsel.primary = NULL;
  xsel.clipboard = NULL;
  xsel.xtarget = XInternAtom(xw.dpy, "UTF8_STRING", 0);
  if (xsel.xtarget == None)
    xsel.xtarget = XA_STRING;

  boxdraw_xinit(xw.dpy, xw.cmap, xw.draw, xw.vis);
}

int xmakeglyphfontspecs(XftGlyphFontSpec *specs, const Glyph *glyphs, int len,
                        int x, int y) {
  float winx = win.hborderpx + x * win.cw, winy = win.vborderpx + y * win.ch,
        xp, yp;
  ushort mode, prevmode = USHRT_MAX;
  Font *font = &dc.font;
  int frcflags = FRC_NORMAL;
  float runewidth = win.cw;
  Rune rune;
  FT_UInt glyphidx;
  FcResult fcres;
  FcPattern *fcpattern, *fontpattern;
  FcFontSet *fcsets[] = {NULL};
  FcCharSet *fccharset;
  int i, f, numspecs = 0;

  for (i = 0, xp = winx, yp = winy + font->ascent + win.cyo; i < len; ++i) {
    /* Fetch rune and mode for current glyph. */
    rune = glyphs[i].u;
    mode = glyphs[i].mode;

    /* Skip dummy wide-character spacing. */
    if (mode & ATTR_WDUMMY)
      continue;

    /* Determine font for glyph if different from previous glyph. */
    if (prevmode != mode) {
      prevmode = mode;
      font = &dc.font;
      frcflags = FRC_NORMAL;
      runewidth = win.cw * ((mode & ATTR_WIDE) ? 2.0f : 1.0f);
      if ((mode & ATTR_ITALIC) && (mode & ATTR_BOLD)) {
        font = &dc.ibfont;
        frcflags = FRC_ITALICBOLD;
      } else if (mode & ATTR_ITALIC) {
        font = &dc.ifont;
        frcflags = FRC_ITALIC;
      } else if (mode & ATTR_BOLD) {
        font = &dc.bfont;
        frcflags = FRC_BOLD;
      }
      yp = winy + font->ascent + win.cyo;
    }

    if (mode & ATTR_BOXDRAW) {
      /* minor shoehorning: boxdraw uses only this ushort */
      glyphidx = boxdrawindex(&glyphs[i]);
    } else {
      /* Lookup character index with default font. */
      glyphidx = XftCharIndex(xw.dpy, font->match, rune);
    }
    if (glyphidx) {
      specs[numspecs].font = font->match;
      specs[numspecs].glyph = glyphidx;
      specs[numspecs].x = (short)xp;
      specs[numspecs].y = (short)yp;
      xp += runewidth;
      numspecs++;
      continue;
    }

    /* Fallback on font cache, search the font cache for match. */
    for (f = 0; f < frclen; f++) {
      glyphidx = XftCharIndex(xw.dpy, frc[f].font, rune);
      /* Everything correct. */
      if (glyphidx && frc[f].flags == frcflags)
        break;
      /* We got a default font for a not found glyph. */
      if (!glyphidx && frc[f].flags == frcflags && frc[f].unicodep == rune) {
        break;
      }
    }

    /* Nothing was found. Use fontconfig to find matching font. */
    if (f >= frclen) {
      XftFont *fallback = NULL;

      if (!font->set)
        font->set = FcFontSort(0, font->pattern, 1, 0, &fcres);
      fcsets[0] = font->set;

      /*
       * Nothing was found in the cache. Now use
       * some dozen of Fontconfig calls to get the
       * font for one single character.
       *
       * Xft and fontconfig are design failures.
       */
      fcpattern = FcPatternDuplicate(font->pattern);
      fccharset = FcCharSetCreate();

      FcCharSetAddChar(fccharset, rune);
      FcPatternAddCharSet(fcpattern, FC_CHARSET, fccharset);
      FcPatternAddBool(fcpattern, FC_SCALABLE, 1);

      FcConfigSubstitute(0, fcpattern, FcMatchPattern);
      FcDefaultSubstitute(fcpattern);

      fontpattern = FcFontSetMatch(0, fcsets, 1, fcpattern, &fcres);
      if (fontpattern) {
        fallback = XftFontOpenPattern(xw.dpy, fontpattern);
        if (fallback)
          glyphidx = XftCharIndex(xw.dpy, fallback, rune);
      }

      FcPatternDestroy(fcpattern);
      FcCharSetDestroy(fccharset);

      if (fallback && glyphidx) {
        /* Allocate memory for the new cache entry. */
        if (frclen >= frccap) {
          frccap += 16;
          frc = xrealloc(frc, frccap * sizeof(Fontcache));
        }
        frc[frclen].font = fallback;
        frc[frclen].flags = frcflags;
        frc[frclen].unicodep = rune;
        f = frclen;
        frclen++;
      } else {
        /* Do not cache missing glyphs: each one would add a font. */
        if (fallback)
          XftFontClose(xw.dpy, fallback);
        specs[numspecs].font = font->match;
        specs[numspecs].glyph = 0;
        specs[numspecs].x = (short)xp;
        specs[numspecs].y = (short)yp;
        xp += runewidth;
        numspecs++;
        continue;
      }
    }

    specs[numspecs].font = frc[f].font;
    specs[numspecs].glyph = glyphidx;
    specs[numspecs].x = (short)xp;
    specs[numspecs].y = (short)yp;
    xp += runewidth;
    numspecs++;
  }
  /* Harfbuzz transformation for ligatures. */
  hbtransform(specs, glyphs, len, x, y);

  return numspecs;
}

static int isSlopeRising(int x, int iPoint, int waveWidth) {
  //    .     .     .     .
  //   / \   / \   / \   / \
	//  /   \ /   \ /   \ /   \
	// .     .     .     .     .

  // Find absolute `x` of point
  x += iPoint * (waveWidth / 2);

  // Find index of absolute wave
  int absSlope = x / ((float)waveWidth / 2);

  return (absSlope % 2);
}

static int getSlope(int x, int iPoint, int waveWidth) {
  // Sizes: Caps are half width of slopes
  //    1_2       1_2       1_2      1_2
  //   /   \     /   \     /   \    /   \
	//  /     \   /     \   /     \  /     \
	// 0       3_0       3_0      3_0       3_
  // <2->    <1>         <---6---->

  // Find type of first point
  int firstType;
  x -= (x / waveWidth) * waveWidth;
  if (x < (waveWidth * (2.f / 6.f)))
    firstType = UNDERCURL_SLOPE_ASCENDING;
  else if (x < (waveWidth * (3.f / 6.f)))
    firstType = UNDERCURL_SLOPE_TOP_CAP;
  else if (x < (waveWidth * (5.f / 6.f)))
    firstType = UNDERCURL_SLOPE_DESCENDING;
  else
    firstType = UNDERCURL_SLOPE_BOTTOM_CAP;

  // Find type of given point
  int pointType = (iPoint % 4);
  pointType += firstType;
  pointType %= 4;

  return pointType;
}

void xdrawglyphfontspecs(const XftGlyphFontSpec *specs, Glyph base, int len,
                         int x, int y, int dmode) {
  int charlen = len * ((base.mode & ATTR_WIDE) ? 2 : 1);
  int winx = win.hborderpx + x * win.cw, winy = win.vborderpx + y * win.ch,
      width = charlen * win.cw;
  Color *fg, *bg, *temp, revfg, revbg, truefg, truebg, prefg, prebg;
  XRenderColor colfg, colbg;
  XRectangle r;

  /* Fallback on color display for attributes not supported by the font */
  if (base.mode & ATTR_ITALIC && base.mode & ATTR_BOLD) {
    if (dc.ibfont.badslant || dc.ibfont.badweight)
      base.fg = defaultattr;
  } else if ((base.mode & ATTR_ITALIC && dc.ifont.badslant) ||
             (base.mode & ATTR_BOLD && dc.bfont.badweight)) {
    base.fg = defaultattr;
  }

  if (IS_TRUECOL(base.fg)) {
    colfg.alpha = 0xffff;
    colfg.red = TRUERED(base.fg);
    colfg.green = TRUEGREEN(base.fg);
    colfg.blue = TRUEBLUE(base.fg);
    XftColorAllocValue(xw.dpy, xw.vis, xw.cmap, &colfg, &truefg);
    fg = &truefg;
  } else {
    fg = &dc.col[base.fg];
  }

  if (IS_TRUECOL(base.bg)) {
    int match = TRUERED(base.bg) == dc.col[defaultbg].color.red &&
                TRUEGREEN(base.bg) == dc.col[defaultbg].color.green &&
                TRUEBLUE(base.bg) == dc.col[defaultbg].color.blue;
    colbg.alpha = (match && !IS_SET(MODE_REVERSE))
                      ? (unsigned short)(0xffff * alpha)
                      : 0xffff;
    colbg.green = TRUEGREEN(base.bg);
    colbg.red = TRUERED(base.bg);
    colbg.blue = TRUEBLUE(base.bg);
    XftColorAllocValue(xw.dpy, xw.vis, xw.cmap, &colbg, &truebg);
    bg = &truebg;
  } else if (alpha < 1.0 && base.bg != defaultbg) {
    if (!IS_SET(MODE_REVERSE) &&
        dc.col[base.bg].color.red == dc.col[defaultbg].color.red &&
        dc.col[base.bg].color.green == dc.col[defaultbg].color.green &&
        dc.col[base.bg].color.blue == dc.col[defaultbg].color.blue) {
      colbg = dc.col[base.bg].color;
      colbg.alpha = (unsigned short)(0xffff * alpha);
      XftColorAllocValue(xw.dpy, xw.vis, xw.cmap, &colbg, &truebg);
      bg = &truebg;
    } else {
      bg = &dc.col[base.bg];
    }
  } else {
    bg = &dc.col[base.bg];
  }

  /* Change basic system colors [0-7] to bright system colors [8-15] */
  if ((base.mode & ATTR_BOLD_FAINT) == ATTR_BOLD && BETWEEN(base.fg, 0, 7))
    fg = &dc.col[base.fg + 8];

  if (IS_SET(MODE_REVERSE)) {
    if (fg == &dc.col[defaultfg]) {
      fg = &dc.col[defaultbg];
    } else {
      colfg.red = ~fg->color.red;
      colfg.green = ~fg->color.green;
      colfg.blue = ~fg->color.blue;
      colfg.alpha = fg->color.alpha;
      XftColorAllocValue(xw.dpy, xw.vis, xw.cmap, &colfg, &revfg);
      fg = &revfg;
    }

    if (bg == &dc.col[defaultbg]) {
      bg = &dc.col[defaultfg];
    } else {
      colbg.red = ~bg->color.red;
      colbg.green = ~bg->color.green;
      colbg.blue = ~bg->color.blue;
      colbg.alpha = bg->color.alpha;
      XftColorAllocValue(xw.dpy, xw.vis, xw.cmap, &colbg, &revbg);
      bg = &revbg;
    }
  }

  if ((base.mode & ATTR_BOLD_FAINT) == ATTR_FAINT) {
    colfg.red = fg->color.red / 2;
    colfg.green = fg->color.green / 2;
    colfg.blue = fg->color.blue / 2;
    colfg.alpha = fg->color.alpha;
    XftColorAllocValue(xw.dpy, xw.vis, xw.cmap, &colfg, &revfg);
    fg = &revfg;
  }

  if (base.mode & ATTR_REVERSE) {
    temp = fg;
    fg = bg;
    bg = temp;
  }

  if (base.mode & ATTR_BLINK && win.mode & MODE_BLINK)
    fg = bg;

  if (base.mode & ATTR_INVISIBLE)
    fg = bg;

  if (fg == bg && bg->color.alpha < 0xffff) {
    prebg = xpremulcolor(bg);
    fg = bg = &prebg;
  } else {
    if (fg->color.alpha < 0xffff) {
      prefg = xpremulcolor(fg);
      fg = &prefg;
    }
    if (bg->color.alpha < 0xffff) {
      prebg = xpremulcolor(bg);
      bg = &prebg;
    }
  }

  if (dmode & DRAW_BG) {
    /* Intelligent cleaning up of the borders. */
    if (x == 0) {
      xclear(0, (y == 0) ? 0 : winy, win.hborderpx,
             winy + win.ch +
                 ((winy + win.ch >= win.vborderpx + win.th) ? win.h : 0));
    }
    if (winx + width >= win.hborderpx + win.tw) {
      xclear(winx + width, (y == 0) ? 0 : winy, win.w,
             ((winy + win.ch >= win.vborderpx + win.th) ? win.h
                                                        : (winy + win.ch)));
    }
    if (y == 0)
      xclear(winx, 0, winx + width, win.vborderpx);
    if (winy + win.ch >= win.vborderpx + win.th)
      xclear(winx, winy + win.ch, winx + width, win.h);
    /* Fill the background */
    XftDrawRect(xw.draw, bg, winx, winy, width, win.ch);
  }

  if (dmode & DRAW_FG) {
    if (base.mode & ATTR_BOXDRAW) {
      drawboxes(winx, winy, width / len, win.ch, fg, bg, specs, len);
    } else {
      /* Render the glyphs. */
      XftDrawGlyphFontSpec(xw.draw, fg, specs, len);
    }

    /* Render underline and strikethrough. */
    if (base.mode & ATTR_UNDERLINE) {
      // Underline Color
      const int widthThreshold = 28; // +1 width every widthThreshold px of font
      int wlw = (win.ch / widthThreshold) + 1; // Wave Line Width
      int linecolor;
      int validcolor = 0;
      if ((base.ucolor[0] >= 0) &&
          !(base.mode & ATTR_BLINK && win.mode & MODE_BLINK) &&
          !(base.mode & ATTR_INVISIBLE)) {
        if (base.ucolor[1] < 0)
          validcolor = (size_t)base.ucolor[0] < dc.collen;
        else
          validcolor = BETWEEN(base.ucolor[0], 0, 255) &&
                       BETWEEN(base.ucolor[1], 0, 255) &&
                       BETWEEN(base.ucolor[2], 0, 255);
      }
      if (validcolor) {
        // Special color for underline
        // Index
        if (base.ucolor[1] < 0) {
          linecolor = dc.col[base.ucolor[0]].pixel;
        }
        // RGB
        else {
          XColor lcolor;
          lcolor.red = base.ucolor[0] * 257;
          lcolor.green = base.ucolor[1] * 257;
          lcolor.blue = base.ucolor[2] * 257;
          lcolor.flags = DoRed | DoGreen | DoBlue;
          XAllocColor(xw.dpy, xw.cmap, &lcolor);
          linecolor = lcolor.pixel;
        }
      } else {
        // Foreground color for underline
        linecolor = fg->pixel;
      }

      XGCValues ugcv = {.foreground = linecolor,
                        .line_width = wlw,
                        .line_style = LineSolid,
                        .cap_style = CapNotLast};

      GC ugc = XCreateGC(xw.dpy, XftDrawDrawable(xw.draw),
                         GCForeground | GCLineWidth | GCLineStyle | GCCapStyle,
                         &ugcv);

      // Underline Style
      if (base.ustyle != 3) {
        // XftDrawRect(xw.draw, fg, winx, winy + dc.font.ascent + 1, width, 1);
        XFillRectangle(xw.dpy, XftDrawDrawable(xw.draw), ugc, winx,
                       winy + win.cyo + dc.font.ascent + 1, width, wlw);
      } else if (base.ustyle == 3) {
        int ww = win.cw;                        // width;
        int wh = dc.font.descent - wlw / 2 - 1; // r.height/7;
        int wx = winx;
        int wy = winy + win.ch - dc.font.descent;
        if (wh < 1)
          wh = 1;

#if UNDERCURL_STYLE == UNDERCURL_CURLY
        // Draw waves
        int narcs = charlen * 2 + 1;
        XArc *arcs = xmalloc(sizeof(XArc) * narcs);

        int i = 0;
        for (i = 0; i < charlen - 1; i++) {
          arcs[i * 2] = (XArc){.x = wx + win.cw * i + ww / 4,
                               .y = wy,
                               .width = win.cw / 2,
                               .height = wh,
                               .angle1 = 0,
                               .angle2 = 180 * 64};
          arcs[i * 2 + 1] = (XArc){.x = wx + win.cw * i + ww * 0.75,
                                   .y = wy,
                                   .width = win.cw / 2,
                                   .height = wh,
                                   .angle1 = 180 * 64,
                                   .angle2 = 180 * 64};
        }
        // Last wave
        arcs[i * 2] = (XArc){wx + ww * i + ww / 4, wy, ww / 2, wh, 0, 180 * 64};
        // Last wave tail
        arcs[i * 2 + 1] = (XArc){
            wx + ww * i + ww * 0.75, wy, ceil(ww / 2.), wh, 180 * 64, 90 * 64};
        // First wave tail
        i++;
        arcs[i * 2] =
            (XArc){wx - ww / 4 - 1, wy, ceil(ww / 2.), wh, 270 * 64, 90 * 64};

        XDrawArcs(xw.dpy, XftDrawDrawable(xw.draw), ugc, arcs, narcs);

        free(arcs);
#elif UNDERCURL_STYLE == UNDERCURL_SPIKY
        // Make the underline corridor larger
        /*
                    wy -= wh;
                        */
        wh *= 2;

        // Set the angle of the slope to 45°
        ww = wh;

        // Position of wave is independent of word, it's absolute
        wx = (wx / (ww / 2)) * (ww / 2);

        int marginStart = winx - wx;

        // Calculate number of points with floating precision
        float n = width;  // Width of word in pixels
        n = (n / ww) * 2; // Number of slopes (/ or \)
        n += 2;           // Add two last points
        int npoints = n;  // Convert to int

        // Total length of underline
        float waveLength = 0;

        if (npoints >= 3) {
          // We add an aditional slot in case we use a bonus point
          XPoint *points = xmalloc(sizeof(XPoint) * (npoints + 1));

          // First point (Starts with the word bounds)
          points[0] = (XPoint){.x = wx + marginStart,
                               .y = (isSlopeRising(wx, 0, ww))
                                        ? (wy - marginStart + ww / 2.f)
                                        : (wy + marginStart)};

          // Second point (Goes back to the absolute point coordinates)
          points[1] = (XPoint){.x = (ww / 2.f) - marginStart,
                               .y = (isSlopeRising(wx, 1, ww))
                                        ? (ww / 2.f - marginStart)
                                        : (-ww / 2.f + marginStart)};
          waveLength += (ww / 2.f) - marginStart;

          // The rest of the points
          for (int i = 2; i < npoints - 1; i++) {
            points[i] =
                (XPoint){.x = ww / 2,
                         .y = (isSlopeRising(wx, i, ww)) ? wh / 2 : -wh / 2};
            waveLength += ww / 2;
          }

          // Last point
          points[npoints - 1] = (XPoint){
              .x = ww / 2,
              .y = (isSlopeRising(wx, npoints - 1, ww)) ? wh / 2 : -wh / 2};
          waveLength += ww / 2;

          // End
          if (waveLength < width) { // Add a bonus point?
            int marginEnd = width - waveLength;
            points[npoints] =
                (XPoint){.x = marginEnd,
                         .y = (isSlopeRising(wx, npoints, ww)) ? (marginEnd)
                                                               : (-marginEnd)};

            npoints++;
          } else if (waveLength > width) { // Is last point too far?
            int marginEnd = waveLength - width;
            points[npoints - 1].x -= marginEnd;
            if (isSlopeRising(wx, npoints - 1, ww))
              points[npoints - 1].y -= (marginEnd);
            else
              points[npoints - 1].y += (marginEnd);
          }

          // Draw the lines
          XDrawLines(xw.dpy, XftDrawDrawable(xw.draw), ugc, points, npoints,
                     CoordModePrevious);

          // Draw a second underline with an offset of 1 pixel
          if (((win.ch / (widthThreshold / 2)) % 2)) {
            points[0].x++;

            XDrawLines(xw.dpy, XftDrawDrawable(xw.draw), ugc, points, npoints,
                       CoordModePrevious);
          }

          // Free resources
          free(points);
        }
#else // UNDERCURL_CAPPED
      // Cap is half of wave width
        float capRatio = 0.5f;

        // Make the underline corridor larger
        wh *= 2;

        // Set the angle of the slope to 45°
        ww = wh;
        ww *= 1 + capRatio; // Add a bit of width for the cap

        // Position of wave is independent of word, it's absolute
        wx = (wx / ww) * ww;

        float marginStart;
        switch (getSlope(winx, 0, ww)) {
        case UNDERCURL_SLOPE_ASCENDING:
          marginStart = winx - wx;
          break;
        case UNDERCURL_SLOPE_TOP_CAP:
          marginStart = winx - (wx + (ww * (2.f / 6.f)));
          break;
        case UNDERCURL_SLOPE_DESCENDING:
          marginStart = winx - (wx + (ww * (3.f / 6.f)));
          break;
        case UNDERCURL_SLOPE_BOTTOM_CAP:
          marginStart = winx - (wx + (ww * (5.f / 6.f)));
          break;
        }

        // Calculate number of points with floating precision
        float n = width; // Width of word in pixels
        //					   ._.
        n = (n / ww) * 4; // Number of points (./   \.)
        n += 2;           // Add two last points
        int npoints = n;  // Convert to int

        // Position of the pen to draw the lines
        float penX = 0;
        float penY = 0;

        if (npoints >= 3) {
          XPoint *points = xmalloc(sizeof(XPoint) * (npoints + 1));

          // First point (Starts with the word bounds)
          penX = winx;
          switch (getSlope(winx, 0, ww)) {
          case UNDERCURL_SLOPE_ASCENDING:
            penY = wy + wh / 2.f - marginStart;
            break;
          case UNDERCURL_SLOPE_TOP_CAP:
            penY = wy;
            break;
          case UNDERCURL_SLOPE_DESCENDING:
            penY = wy + marginStart;
            break;
          case UNDERCURL_SLOPE_BOTTOM_CAP:
            penY = wy + wh / 2.f;
            break;
          }
          points[0].x = penX;
          points[0].y = penY;

          // Second point (Goes back to the absolute point coordinates)
          switch (getSlope(winx, 1, ww)) {
          case UNDERCURL_SLOPE_ASCENDING:
            penX += ww * (1.f / 6.f) - marginStart;
            penY += 0;
            break;
          case UNDERCURL_SLOPE_TOP_CAP:
            penX += ww * (2.f / 6.f) - marginStart;
            penY += -wh / 2.f + marginStart;
            break;
          case UNDERCURL_SLOPE_DESCENDING:
            penX += ww * (1.f / 6.f) - marginStart;
            penY += 0;
            break;
          case UNDERCURL_SLOPE_BOTTOM_CAP:
            penX += ww * (2.f / 6.f) - marginStart;
            penY += -marginStart + wh / 2.f;
            break;
          }
          points[1].x = penX;
          points[1].y = penY;

          // The rest of the points
          for (int i = 2; i < npoints; i++) {
            switch (getSlope(winx, i, ww)) {
            case UNDERCURL_SLOPE_ASCENDING:
            case UNDERCURL_SLOPE_DESCENDING:
              penX += ww * (1.f / 6.f);
              penY += 0;
              break;
            case UNDERCURL_SLOPE_TOP_CAP:
              penX += ww * (2.f / 6.f);
              penY += -wh / 2.f;
              break;
            case UNDERCURL_SLOPE_BOTTOM_CAP:
              penX += ww * (2.f / 6.f);
              penY += wh / 2.f;
              break;
            }
            points[i].x = penX;
            points[i].y = penY;
          }

          // End
          float waveLength = penX - winx;
          if (waveLength < width) { // Add a bonus point?
            int marginEnd = width - waveLength;
            penX += marginEnd;
            switch (getSlope(winx, npoints, ww)) {
            case UNDERCURL_SLOPE_ASCENDING:
            case UNDERCURL_SLOPE_DESCENDING:
              // penY += 0;
              break;
            case UNDERCURL_SLOPE_TOP_CAP:
              penY += -marginEnd;
              break;
            case UNDERCURL_SLOPE_BOTTOM_CAP:
              penY += marginEnd;
              break;
            }

            points[npoints].x = penX;
            points[npoints].y = penY;

            npoints++;
          } else if (waveLength > width) { // Is last point too far?
            int marginEnd = waveLength - width;
            points[npoints - 1].x -= marginEnd;
            switch (getSlope(winx, npoints - 1, ww)) {
            case UNDERCURL_SLOPE_TOP_CAP:
              points[npoints - 1].y += marginEnd;
              break;
            case UNDERCURL_SLOPE_BOTTOM_CAP:
              points[npoints - 1].y -= marginEnd;
              break;
            default:
              break;
            }
          }

          // Draw the lines
          XDrawLines(xw.dpy, XftDrawDrawable(xw.draw), ugc, points, npoints,
                     CoordModeOrigin);

          // Draw a second underline with an offset of 1 pixel
          if (((win.ch / (widthThreshold / 2)) % 2)) {
            for (int i = 0; i < npoints; i++)
              points[i].x++;

            XDrawLines(xw.dpy, XftDrawDrawable(xw.draw), ugc, points, npoints,
                       CoordModeOrigin);
          }

          // Free resources
          free(points);
        }
#endif
      }

      XFreeGC(xw.dpy, ugc);
    }

    if (base.mode & ATTR_STRUCK) {
      XftDrawRect(xw.draw, fg, winx, winy + win.cyo + 2 * dc.font.ascent / 3,
                  width, 1);
    }
  }
}

void xdrawglyph(Glyph g, int x, int y) {
  int numspecs;
  XftGlyphFontSpec spec;

  numspecs = xmakeglyphfontspecs(&spec, &g, 1, x, y);
  xdrawglyphfontspecs(&spec, g, numspecs, x, y, DRAW_BG | DRAW_FG);
}

void xdrawcursor(int cx, int cy, Glyph g) {
  Color drawcol;

  if (IS_SET(MODE_HIDE))
    return;

  xdamage_row(cy);

  /*
   * Select the right color for the right mode.
   */
  g.mode &= ATTR_BOLD | ATTR_ITALIC | ATTR_UNDERLINE | ATTR_STRUCK | ATTR_WIDE |
            ATTR_BOXDRAW;

  if (IS_SET(MODE_REVERSE)) {
    g.mode |= ATTR_REVERSE;
    g.bg = defaultfg;
    if (selected(cx, cy)) {
      drawcol = dc.col[defaultcs];
      g.fg = defaultrcs;
    } else {
      drawcol = dc.col[defaultrcs];
      g.fg = defaultcs;
    }
  } else {
    if (selected(cx, cy)) {
      g.fg = defaultfg;
      g.bg = defaultrcs;
    } else {
      g.fg = defaultbg;
      g.bg = defaultcs;
    }
    drawcol = dc.col[g.bg];
  }

  /* draw the new one */
  if (IS_SET(MODE_FOCUSED)) {
    switch (win.cursor) {
    case 7:         /* st extension */
      g.u = 0x2603; /* snowman (U+2603) */
                    /* FALLTHROUGH */
    case 0:         /* Blinking Block */
    case 1:         /* Blinking Block (Default) */
    case 2:         /* Steady Block */
      xdrawglyph(g, cx, cy);
      break;
    case 3: /* Blinking Underline */
    case 4: /* Steady Underline */
      XftDrawRect(xw.draw, &drawcol, win.hborderpx + cx * win.cw,
                  win.vborderpx + (cy + 1) * win.ch - cursorthickness, win.cw,
                  cursorthickness);
      break;
    case 5: /* Blinking bar */
    case 6: /* Steady bar */
      XftDrawRect(xw.draw, &drawcol, win.hborderpx + cx * win.cw,
                  win.vborderpx + cy * win.ch, cursorthickness, win.ch);
      break;
    }
  } else {
    XftDrawRect(xw.draw, &drawcol, win.hborderpx + cx * win.cw,
                win.vborderpx + cy * win.ch, win.cw - 1, 1);
    XftDrawRect(xw.draw, &drawcol, win.hborderpx + cx * win.cw,
                win.vborderpx + cy * win.ch, 1, win.ch - 1);
    XftDrawRect(xw.draw, &drawcol, win.hborderpx + (cx + 1) * win.cw - 1,
                win.vborderpx + cy * win.ch, 1, win.ch - 1);
    XftDrawRect(xw.draw, &drawcol, win.hborderpx + cx * win.cw,
                win.vborderpx + (cy + 1) * win.ch - 1, win.cw, 1);
  }
}

void xsetenv(void) {
  char buf[sizeof(long) * 8 + 1];

  snprintf(buf, sizeof(buf), "%lu", xw.win);
  setenv("WINDOWID", buf, 1);
}

void xseticontitle(char *p) {
  XTextProperty prop;
  DEFAULT(p, opt_title);

  if (Xutf8TextListToTextProperty(xw.dpy, &p, 1, XUTF8StringStyle, &prop) !=
      Success)
    return;
  XSetWMIconName(xw.dpy, xw.win, &prop);
  XSetTextProperty(xw.dpy, xw.win, &prop, xw.netwmiconname);
  XFree(prop.value);
}

void xsettitle(char *p) {
  XTextProperty prop;
  DEFAULT(p, opt_title);

  if (Xutf8TextListToTextProperty(xw.dpy, &p, 1, XUTF8StringStyle, &prop) !=
      Success)
    return;
  XSetWMName(xw.dpy, xw.win, &prop);
  XSetTextProperty(xw.dpy, xw.win, &prop, xw.netwmname);
  XFree(prop.value);
}

const char *xdefaulttitle(void) { return opt_title ? opt_title : "st"; }

int xgetwinpos(int *x, int *y) {
  Window child;
  return XTranslateCoordinates(xw.dpy, xw.win, DefaultRootWindow(xw.dpy), 0, 0,
                               x, y, &child);
}

void xgetwinpixels(int *tw, int *th, int *cw, int *ch) {
  if (tw)
    *tw = win.tw;
  if (th)
    *th = win.th;
  if (cw)
    *cw = win.cw;
  if (ch)
    *ch = win.ch;
}

void xgetdisplaysize(int *w, int *h) {
  int scr = DefaultScreen(xw.dpy);
  *w = DisplayWidth(xw.dpy, scr);
  *h = DisplayHeight(xw.dpy, scr);
}

static int defaultcolorindex(int which) {
  switch (which) {
  case 10:
  case 110:
    return (int)defaultfg;
  case 11:
  case 111:
    return (int)defaultbg;
  case 12:
  case 112:
    return (int)defaultcs;
  default:
    return -1;
  }
}

int xgetdefaultcolor(int which, unsigned short *r, unsigned short *g,
                     unsigned short *b) {
  int idx = defaultcolorindex(which);
  if (idx < 0)
    return 1;
  return xgetcolor(idx, r, g, b);
}

int xsetdefaultcolor(int which, const char *name) {
  int idx = defaultcolorindex(which);

  if (idx < 0 || xsetcolorname(idx, name))
    return 1;
  if (idx == (int)defaultbg) {
    XSetWindowBackground(xw.dpy, xw.win, dc.col[defaultbg].pixel);
    XSetWindowBorder(xw.dpy, xw.win, dc.col[defaultbg].pixel);
    XSetForeground(xw.dpy, dc.gc, dc.col[defaultbg].pixel);
  }
  redraw();
  return 0;
}

static void xdamage_rect(int x1, int y1, int x2, int y2) {
  if (x1 < 0)
    x1 = 0;
  if (y1 < 0)
    y1 = 0;
  if (x2 > win.w)
    x2 = win.w;
  if (y2 > win.h)
    y2 = win.h;
  if (x1 >= x2 || y1 >= y2)
    return;
  if (!xdamaged) {
    xdamaged = 1;
    xdamage_x1 = x1;
    xdamage_y1 = y1;
    xdamage_x2 = x2;
    xdamage_y2 = y2;
    return;
  }
  if (x1 < xdamage_x1)
    xdamage_x1 = x1;
  if (y1 < xdamage_y1)
    xdamage_y1 = y1;
  if (x2 > xdamage_x2)
    xdamage_x2 = x2;
  if (y2 > xdamage_y2)
    xdamage_y2 = y2;
}

static void xdamage_row(int y) {
  int y1 = win.vborderpx + y * win.ch;
  int y2 = y1 + win.ch;

  if (y == 0)
    y1 = 0;
  if (y2 >= win.vborderpx + win.th)
    y2 = win.h;
  xdamage_rect(0, y1, win.w, y2);
}

int xstartdraw(void) {
  xdamaged = 0;
  return IS_SET(MODE_VISIBLE);
}

void xdrawline(Line line, int x1, int y1, int x2) {
  int i, x, ox, numspecs, numspecs_cached;
  Glyph base, new;
  XftGlyphFontSpec *specs;

  xdamage_row(y1);
  numspecs_cached = xmakeglyphfontspecs(xw.specbuf, &line[x1], x2 - x1, x1, y1);

  /* Draw line in 2 passes: background and foreground. This way wide glyphs
 won't get truncated (#223) */
  for (int dmode = DRAW_BG; dmode <= DRAW_FG; dmode <<= 1) {
    specs = xw.specbuf;
    numspecs = numspecs_cached;
    i = ox = 0;
    for (x = x1; x < x2 && i < numspecs; x++) {
      new = line[x];
      if (new.mode & ATTR_WDUMMY)
        continue;
      if (selected(x, y1))
        new.mode ^= ATTR_REVERSE;
      {
        int vm = vimatchstyle(x, y1);
        if (vm) {
          new.mode ^= ATTR_REVERSE;
          if (vm == 2)
            new.mode |= ATTR_UNDERLINE;
        }
      }
      if (i > 0 && ATTRCMP(base, new)) {
        xdrawglyphfontspecs(specs, base, i, ox, y1, dmode);
        specs += i;
        numspecs -= i;
        i = 0;
      }
      if (i == 0) {
        ox = x;
        base = new;
      }
      i++;
    }
    if (i > 0)
      xdrawglyphfontspecs(specs, base, i, ox, y1, dmode);
  }
}

void xfinishdraw(void) {
  if (xdamaged)
    XCopyArea(xw.dpy, xw.buf, xw.win, dc.gc, xdamage_x1, xdamage_y1,
              (unsigned)(xdamage_x2 - xdamage_x1),
              (unsigned)(xdamage_y2 - xdamage_y1), xdamage_x1, xdamage_y1);
  XSetForeground(xw.dpy, dc.gc,
                 dc.col[IS_SET(MODE_REVERSE) ? defaultfg : defaultbg].pixel);
}

void xximspot(int x, int y) {
  if (xw.ime.xic == NULL)
    return;

  xw.ime.spot.x = win.hborderpx + x * win.cw;
  xw.ime.spot.y = win.vborderpx + (y + 1) * win.ch;

  XSetICValues(xw.ime.xic, XNPreeditAttributes, xw.ime.spotlist, NULL);
}

void expose(XEvent *ev) {
  if (!resize_dirty)
    redraw();
}

void visibility(XEvent *ev) {
  XVisibilityEvent *e = &ev->xvisibility;

  MODBIT(win.mode, e->state != VisibilityFullyObscured, MODE_VISIBLE);
}

void unmap(XEvent *ev) { win.mode &= ~MODE_VISIBLE; }

void xsetpointermotion(int set) {
  if (!set && !xw.pointerisvisible)
    return;
  MODBIT(xw.attrs.event_mask, set, PointerMotionMask);
  XChangeWindowAttributes(xw.dpy, xw.win, CWEventMask, &xw.attrs);
}

void xsetmode(int set, unsigned int flags) {
  int mode = win.mode;
  MODBIT(win.mode, set, flags);
  if ((win.mode & MODE_REVERSE) != (mode & MODE_REVERSE))
    redraw();
}

int xgetmode(unsigned int flags) { return (win.mode & flags) != 0; }

int xsetcursor(int cursor) {
  if (!BETWEEN(cursor, 0, 7)) /* 7: st extension */
    return 1;
  win.cursor = cursor;
  return 0;
}

int xgetcursor(void) { return win.cursor; }

void xseturgency(int add) {
  XWMHints *h = XGetWMHints(xw.dpy, xw.win);

  if (!h) {
    h = XAllocWMHints();
    if (!h)
      return;
  }
  MODBIT(h->flags, add, XUrgencyHint);
  XSetWMHints(xw.dpy, xw.win, h);
  XFree(h);
}

void xbell(void) {
  if (!(IS_SET(MODE_FOCUSED)))
    xseturgency(1);
  if (bellvolume)
    XkbBell(xw.dpy, xw.win, bellvolume, (Atom)NULL);
}

void focus(XEvent *ev) {
  XFocusChangeEvent *e = &ev->xfocus;

  if (e->mode == NotifyGrab)
    return;

  if (ev->type == FocusIn) {
    if (xw.ime.xic)
      XSetICFocus(xw.ime.xic);
    win.mode |= MODE_FOCUSED;
    xseturgency(0);
    if (IS_SET(MODE_FOCUS))
      ttywrite("\033[I", 3, 0);
  } else {
    if (xw.ime.xic)
      XUnsetICFocus(xw.ime.xic);
    win.mode &= ~MODE_FOCUSED;
    if (IS_SET(MODE_FOCUS))
      ttywrite("\033[O", 3, 0);
  }
}

int match(uint mask, uint state) {
  return mask == XK_ANY_MOD || mask == (state & ~ignoremod);
}

char *kmap(KeySym k, uint state) {
  Key *kp;
  int i;

  /* Check for mapped keys out of X11 function keys. */
  for (i = 0; i < LEN(mappedkeys); i++) {
    if (mappedkeys[i] == k)
      break;
  }
  if (i == LEN(mappedkeys)) {
    if ((k & 0xFFFF) < 0xFD00)
      return NULL;
  }

  for (kp = key; kp < key + LEN(key); kp++) {
    if (kp->k != k)
      continue;

    if (!match(kp->mask, state))
      continue;

    if (IS_SET(MODE_APPKEYPAD) ? kp->appkey < 0 : kp->appkey > 0)
      continue;
    if (IS_SET(MODE_NUMLOCK) && kp->appkey == 2)
      continue;

    if (IS_SET(MODE_APPCURSOR) ? kp->appcursor < 0 : kp->appcursor > 0)
      continue;

    return kp->s;
  }

  return NULL;
}

enum key_kind {
  KEY_TEXT,
  KEY_FUNC_U,
  KEY_FINAL,
  KEY_TILDE,
  KEY_C0
};

typedef struct {
  int active;
  int kind;
  int code;
  int shifted;
  int is_mod;
  int modbit;
  int encoded;
  Rune text[16];
  int ntext;
} KeyInfo;

#define KEYCODE_MAX 256
static KeyInfo kinfo[KEYCODE_MAX];
static int keydown[KEYCODE_MAX];

static Rune keysymrune(KeySym sym) {
  if (sym >= 0x01000000 && sym <= 0x0110ffff)
    return sym - 0x01000000;
  if ((sym >= 0x20 && sym <= 0x7e) || (sym >= 0xa0 && sym <= 0xff))
    return sym;
  return 0;
}

static int funcinfo(KeyInfo *ki, KeySym sym) {
  switch (sym) {
  case XK_Escape: ki->kind = KEY_FUNC_U; ki->code = 27; return 1;
  case XK_Return: ki->kind = KEY_C0; ki->code = 13; return 1;
  case XK_Tab: ki->kind = KEY_C0; ki->code = 9; return 1;
  case XK_BackSpace: ki->kind = KEY_C0; ki->code = 127; return 1;
  case XK_Up: ki->kind = KEY_FINAL; ki->code = 'A'; return 1;
  case XK_Down: ki->kind = KEY_FINAL; ki->code = 'B'; return 1;
  case XK_Right: ki->kind = KEY_FINAL; ki->code = 'C'; return 1;
  case XK_Left: ki->kind = KEY_FINAL; ki->code = 'D'; return 1;
  case XK_Home: ki->kind = KEY_FINAL; ki->code = 'H'; return 1;
  case XK_End: ki->kind = KEY_FINAL; ki->code = 'F'; return 1;
  case XK_F1: ki->kind = KEY_FINAL; ki->code = 'P'; return 1;
  case XK_F2: ki->kind = KEY_FINAL; ki->code = 'Q'; return 1;
  case XK_F3: ki->kind = KEY_TILDE; ki->code = 13; return 1;
  case XK_F4: ki->kind = KEY_FINAL; ki->code = 'S'; return 1;
  case XK_Insert: ki->kind = KEY_TILDE; ki->code = 2; return 1;
  case XK_Delete: ki->kind = KEY_TILDE; ki->code = 3; return 1;
  case XK_Prior: ki->kind = KEY_TILDE; ki->code = 5; return 1;
  case XK_Next: ki->kind = KEY_TILDE; ki->code = 6; return 1;
  case XK_F5: ki->kind = KEY_TILDE; ki->code = 15; return 1;
  case XK_F6: ki->kind = KEY_TILDE; ki->code = 17; return 1;
  case XK_F7: ki->kind = KEY_TILDE; ki->code = 18; return 1;
  case XK_F8: ki->kind = KEY_TILDE; ki->code = 19; return 1;
  case XK_F9: ki->kind = KEY_TILDE; ki->code = 20; return 1;
  case XK_F10: ki->kind = KEY_TILDE; ki->code = 21; return 1;
  case XK_F11: ki->kind = KEY_TILDE; ki->code = 23; return 1;
  case XK_F12: ki->kind = KEY_TILDE; ki->code = 24; return 1;
  case XK_Menu: ki->kind = KEY_TILDE; ki->code = 29; return 1;
  case XK_Caps_Lock:
    ki->kind = KEY_FUNC_U; ki->code = 57358;
    ki->is_mod = 1; ki->modbit = 64; return 1;
  case XK_Scroll_Lock: ki->kind = KEY_FUNC_U; ki->code = 57359; return 1;
  case XK_Num_Lock:
    ki->kind = KEY_FUNC_U; ki->code = 57360;
    ki->is_mod = 1; ki->modbit = 128; return 1;
  case XK_Print: ki->kind = KEY_FUNC_U; ki->code = 57361; return 1;
  case XK_Pause: ki->kind = KEY_FUNC_U; ki->code = 57362; return 1;
  case XK_Shift_L:
    ki->kind = KEY_FUNC_U; ki->code = 57441;
    ki->is_mod = 1; ki->modbit = 1; return 1;
  case XK_Shift_R:
    ki->kind = KEY_FUNC_U; ki->code = 57447;
    ki->is_mod = 1; ki->modbit = 1; return 1;
  case XK_Control_L:
    ki->kind = KEY_FUNC_U; ki->code = 57442;
    ki->is_mod = 1; ki->modbit = 4; return 1;
  case XK_Control_R:
    ki->kind = KEY_FUNC_U; ki->code = 57448;
    ki->is_mod = 1; ki->modbit = 4; return 1;
  case XK_Alt_L:
    ki->kind = KEY_FUNC_U; ki->code = 57443;
    ki->is_mod = 1; ki->modbit = 2; return 1;
  case XK_Alt_R:
    ki->kind = KEY_FUNC_U; ki->code = 57449;
    ki->is_mod = 1; ki->modbit = 2; return 1;
  case XK_Super_L:
    ki->kind = KEY_FUNC_U; ki->code = 57444;
    ki->is_mod = 1; ki->modbit = 8; return 1;
  case XK_Super_R:
    ki->kind = KEY_FUNC_U; ki->code = 57450;
    ki->is_mod = 1; ki->modbit = 8; return 1;
  case XK_Hyper_L:
    ki->kind = KEY_FUNC_U; ki->code = 57445;
    ki->is_mod = 1; ki->modbit = 16; return 1;
  case XK_Hyper_R:
    ki->kind = KEY_FUNC_U; ki->code = 57451;
    ki->is_mod = 1; ki->modbit = 16; return 1;
  case XK_Meta_L:
    ki->kind = KEY_FUNC_U; ki->code = 57446;
    ki->is_mod = 1; ki->modbit = 32; return 1;
  case XK_Meta_R:
    ki->kind = KEY_FUNC_U; ki->code = 57452;
    ki->is_mod = 1; ki->modbit = 32; return 1;
  case XK_ISO_Level3_Shift: ki->kind = KEY_FUNC_U; ki->code = 57453; return 1;
  case XK_ISO_Level5_Shift: ki->kind = KEY_FUNC_U; ki->code = 57454; return 1;
  case XK_KP_0: ki->kind = KEY_FUNC_U; ki->code = 57399; return 1;
  case XK_KP_1: ki->kind = KEY_FUNC_U; ki->code = 57400; return 1;
  case XK_KP_2: ki->kind = KEY_FUNC_U; ki->code = 57401; return 1;
  case XK_KP_3: ki->kind = KEY_FUNC_U; ki->code = 57402; return 1;
  case XK_KP_4: ki->kind = KEY_FUNC_U; ki->code = 57403; return 1;
  case XK_KP_5: ki->kind = KEY_FUNC_U; ki->code = 57404; return 1;
  case XK_KP_6: ki->kind = KEY_FUNC_U; ki->code = 57405; return 1;
  case XK_KP_7: ki->kind = KEY_FUNC_U; ki->code = 57406; return 1;
  case XK_KP_8: ki->kind = KEY_FUNC_U; ki->code = 57407; return 1;
  case XK_KP_9: ki->kind = KEY_FUNC_U; ki->code = 57408; return 1;
  case XK_KP_Decimal: ki->kind = KEY_FUNC_U; ki->code = 57409; return 1;
  case XK_KP_Divide: ki->kind = KEY_FUNC_U; ki->code = 57410; return 1;
  case XK_KP_Multiply: ki->kind = KEY_FUNC_U; ki->code = 57411; return 1;
  case XK_KP_Subtract: ki->kind = KEY_FUNC_U; ki->code = 57412; return 1;
  case XK_KP_Add: ki->kind = KEY_FUNC_U; ki->code = 57413; return 1;
  case XK_KP_Enter: ki->kind = KEY_FUNC_U; ki->code = 57414; return 1;
  case XK_KP_Equal: ki->kind = KEY_FUNC_U; ki->code = 57415; return 1;
  case XK_KP_Separator: ki->kind = KEY_FUNC_U; ki->code = 57416; return 1;
  case XK_KP_Left: ki->kind = KEY_FUNC_U; ki->code = 57417; return 1;
  case XK_KP_Right: ki->kind = KEY_FUNC_U; ki->code = 57418; return 1;
  case XK_KP_Up: ki->kind = KEY_FUNC_U; ki->code = 57419; return 1;
  case XK_KP_Down: ki->kind = KEY_FUNC_U; ki->code = 57420; return 1;
  case XK_KP_Prior: ki->kind = KEY_FUNC_U; ki->code = 57421; return 1;
  case XK_KP_Next: ki->kind = KEY_FUNC_U; ki->code = 57422; return 1;
  case XK_KP_Home: ki->kind = KEY_FUNC_U; ki->code = 57423; return 1;
  case XK_KP_End: ki->kind = KEY_FUNC_U; ki->code = 57424; return 1;
  case XK_KP_Insert: ki->kind = KEY_FUNC_U; ki->code = 57425; return 1;
  case XK_KP_Delete: ki->kind = KEY_FUNC_U; ki->code = 57426; return 1;
  case XK_KP_Begin: ki->kind = KEY_FUNC_U; ki->code = 57427; return 1;
  case XF86XK_AudioPlay: ki->kind = KEY_FUNC_U; ki->code = 57428; return 1;
  case XF86XK_AudioPause: ki->kind = KEY_FUNC_U; ki->code = 57429; return 1;
  case XF86XK_AudioStop: ki->kind = KEY_FUNC_U; ki->code = 57432; return 1;
  case XF86XK_AudioForward: ki->kind = KEY_FUNC_U; ki->code = 57433; return 1;
  case XF86XK_AudioRewind: ki->kind = KEY_FUNC_U; ki->code = 57434; return 1;
  case XF86XK_AudioNext: ki->kind = KEY_FUNC_U; ki->code = 57435; return 1;
  case XF86XK_AudioPrev: ki->kind = KEY_FUNC_U; ki->code = 57436; return 1;
  case XF86XK_AudioRecord: ki->kind = KEY_FUNC_U; ki->code = 57437; return 1;
  case XF86XK_AudioLowerVolume: ki->kind = KEY_FUNC_U; ki->code = 57438; return 1;
  case XF86XK_AudioRaiseVolume: ki->kind = KEY_FUNC_U; ki->code = 57439; return 1;
  case XF86XK_AudioMute: ki->kind = KEY_FUNC_U; ki->code = 57440; return 1;
  default:
    if (sym >= XK_F13 && sym <= XK_F35) {
      ki->kind = KEY_FUNC_U;
      ki->code = 57376 + (sym - XK_F13);
      return 1;
    }
    return 0;
  }
}

static unsigned int keymodbits(unsigned int state, int locks) {
  unsigned int mods = 0;
  if (state & ShiftMask)
    mods |= 1;
  if (state & Mod1Mask)
    mods |= 2;
  if (state & ControlMask)
    mods |= 4;
  if (state & Mod4Mask)
    mods |= 8;
  if (state & Mod3Mask)
    mods |= 16;
  if (state & Mod5Mask)
    mods |= 32;
  if (locks) {
    if (state & LockMask)
      mods |= 64;
    if (state & Mod2Mask)
      mods |= 128;
  }
  return mods;
}

static int othermodheld(KeyInfo *ki, KeyCode skip) {
  char keys[32];
  int i;

  XQueryKeymap(xw.dpy, keys);
  for (i = 0; i < KEYCODE_MAX; i++) {
    KeyInfo info = {0};

    if (i == skip || !(keys[i / 8] & (1 << (i % 8))))
      continue;
    if (funcinfo(&info, XkbKeycodeToKeysym(xw.dpy, i, 0, 0)) && info.is_mod &&
        info.modbit == ki->modbit)
      return 1;
  }
  return 0;
}

static unsigned int eventmodbits(XKeyEvent *e, KeyInfo *ki, int release,
                                 int locks) {
  unsigned int mods = keymodbits(e->state, locks);

  if (!ki->is_mod || !ki->modbit)
    return mods;
  if (!release)
    return mods | (unsigned int)ki->modbit;
  if ((mods & (unsigned int)ki->modbit) && !othermodheld(ki, e->keycode))
    mods &= ~(unsigned int)ki->modbit;
  return mods;
}

static void fill_keyinfo(XKeyEvent *e, KeySym ksym, const char *buf, int len,
                         KeyInfo *ki) {
  KeySym base, shift;
  int i;

  memset(ki, 0, sizeof(*ki));
  base = XkbKeycodeToKeysym(xw.dpy, e->keycode, 0, 0);
  shift = XkbKeycodeToKeysym(xw.dpy, e->keycode, 0, 1);
  if (base == NoSymbol)
    base = ksym;
  if (funcinfo(ki, base))
    return;
  if (!keysymrune(base) && funcinfo(ki, ksym))
    return;
  ki->kind = KEY_TEXT;
  ki->code = keysymrune(base);
  if (!ki->code)
    ki->code = keysymrune(ksym);
  ki->shifted = keysymrune(shift);
  if (ki->shifted == ki->code)
    ki->shifted = 0;
  if (len > 0) {
    i = 0;
    while (i < len && ki->ntext < (int)LEN(ki->text)) {
      Rune u;
      size_t n = utf8decode(buf + i, &u, len - i);
      if (!n)
        break;
      i += n;
      if (u >= 0x20 && u != 0x7f && !(u >= 0x80 && u <= 0x9f))
        ki->text[ki->ntext++] = u;
    }
  }
}

static void append_text(char *out, size_t sz, int *n, KeyInfo *ki) {
  int i;
  for (i = 0; i < ki->ntext && *n < (int)sz; i++)
    *n += snprintf(out + *n, sz - *n, "%s%d", i ? ":" : "", ki->text[i]);
}

static int fmt_csi_u(char *out, size_t sz, KeyInfo *ki, int event,
                     unsigned int mods, int flags, int serial) {
  int n = 0, textfield, alt;
  textfield = (flags & 8) && (flags & 16) && ki->ntext > 0;
  alt = (flags & 4) && (mods & 1) && ki->shifted &&
        ki->shifted != ki->code;

  n += snprintf(out + n, sz - n, "\033[%d", ki->code);
  if (alt)
    n += snprintf(out + n, sz - n, ":%d", ki->shifted);
  if (mods || event != 1 || textfield || serial) {
    n += snprintf(out + n, sz - n, ";%d", mods + 1);
    if (event != 1)
      n += snprintf(out + n, sz - n, ":%d", event);
  }
  if (serial) {
    n += snprintf(out + n, sz - n, ";");
    if (textfield)
      append_text(out, sz, &n, ki);
    n += snprintf(out + n, sz - n, ";%d", serial);
  } else if (textfield) {
    n += snprintf(out + n, sz - n, ";");
    append_text(out, sz, &n, ki);
  }
  n += snprintf(out + n, sz - n, "u");
  return n;
}

static int fmt_final(char *out, size_t sz, KeyInfo *ki, int event,
                     unsigned int mods, int serial) {
  int n = 0;
  if (!mods && event == 1 && !serial)
    return snprintf(out, sz, "\033[%c", ki->code);
  n += snprintf(out + n, sz - n, "\033[1;%d", mods + 1);
  if (event != 1)
    n += snprintf(out + n, sz - n, ":%d", event);
  if (serial)
    n += snprintf(out + n, sz - n, ";;%d", serial);
  n += snprintf(out + n, sz - n, "%c", ki->code);
  return n;
}

static int fmt_tilde(char *out, size_t sz, KeyInfo *ki, int event,
                     unsigned int mods, int serial) {
  int n = 0;
  if (!mods && event == 1 && !serial)
    return snprintf(out, sz, "\033[%d~", ki->code);
  n += snprintf(out + n, sz - n, "\033[%d;%d", ki->code, mods + 1);
  if (event != 1)
    n += snprintf(out + n, sz - n, ":%d", event);
  if (serial)
    n += snprintf(out + n, sz - n, ";;%d", serial);
  n += snprintf(out + n, sz - n, "~");
  return n;
}

static int kitty_event(XKeyEvent *e, KeyInfo *ki, int event, int flags) {
  int all = flags & 8;
  unsigned int mods;
  int serial, should = 0, n = 0;
  char out[256];

  if (event == 3 && !(flags & 2))
    return 1;
  if (event == 2 && !(flags & 2))
    event = 1;
  if (event == 3 && ki->kind == KEY_C0 && !all)
    return 1;
  if (event == 3) {
    mods = eventmodbits(e, ki, 1, all);
    should = ki->encoded;
  } else {
    mods = eventmodbits(e, ki, 0, all);
    switch (ki->kind) {
    case KEY_TEXT:
      should = all || ((flags & 1) && (mods & 0x3e));
      break;
    case KEY_C0:
      should = all;
      break;
    case KEY_FUNC_U:
      if (ki->is_mod)
        should = all;
      else if (ki->code == 27)
        should = (flags & 1) || all;
      else
        should = flags & (1 | 8 | 2 | 32);
      break;
    case KEY_FINAL:
    case KEY_TILDE:
      should = flags & (1 | 8 | 2 | 32);
      break;
    }
    ki->encoded = should;
  }
  if (!should) {
    if (event == 3)
      return 1;
    return 0;
  }
  serial = (flags & 32) ? tkbdnextserial() : 0;
  if (ki->kind == KEY_FINAL)
    n = fmt_final(out, sizeof(out), ki, event, mods, serial);
  else if (ki->kind == KEY_TILDE)
    n = fmt_tilde(out, sizeof(out), ki, event, mods, serial);
  else
    n = fmt_csi_u(out, sizeof(out), ki, event, mods, flags, serial);
  if (n > 0)
    ttywrite(out, n, 0);
  return 1;
}

static int xterm_event(XKeyEvent *e, KeyInfo *ki, int event, int level) {
  unsigned int mods;
  int code, trigger = 0, len;
  char out[48];

  if (event == 3)
    return 1;
  if (!(ki->kind == KEY_TEXT || ki->kind == KEY_C0 ||
        (ki->kind == KEY_FUNC_U && ki->code == 27)))
    return 0;
  mods = eventmodbits(e, ki, 0, 0);
  if (ki->kind == KEY_TEXT && (mods & 1) && ki->shifted)
    code = ki->shifted;
  else
    code = ki->code;
  if (level == 1)
    trigger = (mods & (2 | 8 | 16 | 32)) != 0;
  else if (level == 2)
    trigger = mods != 0;
  else if (level == 3)
    trigger = 1;
  if (!trigger)
    return 0;
  len = snprintf(out, sizeof(out), "\033[27;%d;%d~", mods + 1, code);
  ttywrite(out, len, 0);
  return 1;
}

void kpress(XEvent *ev) {
  XKeyEvent *e = &ev->xkey;
  KeySym ksym = NoSymbol;
  char buf[64], *customkey;
  int len = 0;
  Rune c;
  Status status = XLookupNone;
  Shortcut *bp;
  int kc = e->keycode;
  int release = ev->type == KeyRelease;
  int flags, xlevel, wasdown, evtype;
  KeyInfo info;

  if (kc < 0 || kc >= KEYCODE_MAX)
    return;
  if (release) {
    if (kinfo[kc].active) {
      info = kinfo[kc];
      flags = tkbdflags();
      if (flags)
        kitty_event(e, &info, 3, flags);
      kinfo[kc].active = 0;
    }
    keydown[kc] = 0;
    return;
  }

  if (xw.pointerisvisible) {
    XDefineCursor(xw.dpy, xw.win, xw.bpointer);
    xsetpointermotion(1);
    xw.pointerisvisible = 0;
  }

  if (IS_SET(MODE_KBDLOCK))
    return;

  if (xw.ime.xic) {
    len = XmbLookupString(xw.ime.xic, e, buf, sizeof buf, &ksym, &status);
    if (status == XBufferOverflow || status == XLookupNone || len < 0 ||
        len > (int)sizeof buf)
      return;
  } else {
    len = XLookupString(e, buf, sizeof buf, &ksym, NULL);
    if (len < 0 || len > (int)sizeof buf)
      return;
  }
  /* 1. shortcuts */
  for (bp = shortcuts; bp < shortcuts + LEN(shortcuts); bp++) {
    if (ksym == bp->keysym && match(bp->mod, e->state)) {
      bp->func(&(bp->arg));
      return;
    }
  }

  /* 2. vi mode and search prompt */
  if (vikey(ksym, buf, len, e->state))
    return;

  flags = tkbdflags();
  xlevel = txtermmodifyotherkeys();
  wasdown = keydown[kc];
  evtype = wasdown ? 2 : 1;
  if (flags || xlevel) {
    fill_keyinfo(e, ksym, buf, len, &info);
    if (flags) {
      int handled = kitty_event(e, &info, evtype, flags);
      kinfo[kc] = info;
      kinfo[kc].active = 1;
      keydown[kc] = 1;
      if (handled)
        return;
      goto legacy;
    } else {
      int handled = xterm_event(e, &info, evtype, xlevel);
      kinfo[kc] = info;
      kinfo[kc].active = 1;
      keydown[kc] = 1;
      if (handled)
        return;
      goto legacy;
    }
  }

legacy:
  /* 3. custom keys from config.h */
  if ((customkey = kmap(ksym, e->state))) {
    ttywrite(customkey, strlen(customkey), 1);
    return;
  }

  /* 4. composed string from input method */
  if (len == 0)
    return;
  if (len == 1 && e->state & Mod1Mask) {
    if (IS_SET(MODE_8BIT)) {
      if (*buf < 0177) {
        c = *buf | 0x80;
        len = utf8encode(c, buf);
      }
    } else {
      buf[1] = buf[0];
      buf[0] = '\033';
      len = 2;
    }
  }
  ttywrite(buf, len, 1);
}

void cmessage(XEvent *e) {
  /*
   * See xembed specs
   *  http://standards.freedesktop.org/xembed-spec/xembed-spec-latest.html
   */
  if (e->xclient.message_type == xw.xembed && e->xclient.format == 32) {
    if (e->xclient.data.l[1] == XEMBED_FOCUS_IN) {
      win.mode |= MODE_FOCUSED;
      xseturgency(0);
    } else if (e->xclient.data.l[1] == XEMBED_FOCUS_OUT) {
      win.mode &= ~MODE_FOCUSED;
    }
  } else if (e->xclient.message_type == xw.wmprotocols &&
             e->xclient.format == 32 &&
             e->xclient.data.l[0] == xw.wmdeletewin) {
    ttyhangup();
    exit(0);
  }
}

void resize(XEvent *e) {
  int w = e->xconfigure.width, h = e->xconfigure.height;

  if (w == (resize_dirty ? resize_w : win.w) &&
      h == (resize_dirty ? resize_h : win.h))
    return;

  resize_w = w;
  resize_h = h;
  resize_dirty = 1;
  clock_gettime(CLOCK_MONOTONIC, &resize_deadline);
  resize_deadline.tv_nsec += RESIZE_DEBOUNCE_MS * 1000000L;
  if (resize_deadline.tv_nsec >= 1000000000L) {
    resize_deadline.tv_sec++;
    resize_deadline.tv_nsec -= 1000000000L;
  }
  resize_pending = 1;
}

void run(void) {
  XEvent ev;
  int w = win.w, h = win.h;
  fd_set rfd;
  int xfd = XConnectionNumber(xw.dpy), ttyfd, xev, drawing;
  struct timespec seltv, *tv, now, lastblink, trigger, syncuntil;
  double timeout;
  int syncing, syncarmed = 0, wassyncing = 0, flush = 0;

  /* Waiting for window mapping */
  do {
    XNextEvent(xw.dpy, &ev);
    /*
     * This XFilterEvent call is required because of XOpenIM. It
     * does filter out the key event and some client message for
     * the input method too.
     */
    if (XFilterEvent(&ev, None))
      continue;
    if (ev.type == ConfigureNotify) {
      w = ev.xconfigure.width;
      h = ev.xconfigure.height;
    }
  } while (ev.type != MapNotify);

  ttyfd = ttynew(opt_line, shell, opt_io, opt_cmd);
  cresize(w, h);

  for (timeout = -1, drawing = 0, lastblink = (struct timespec){0};;) {
    FD_ZERO(&rfd);
    FD_SET(ttyfd, &rfd);
    FD_SET(xfd, &rfd);

    if (XPending(xw.dpy))
      timeout = 0; /* existing events might not set xfd */

    if (IS_SET(MODE_VISIBLE)) {
      int vto = virebuildtimeout();
      if (vto >= 0 && (timeout < 0 || vto < timeout))
        timeout = vto;
    }

    if (osc52state.active) {
      int oto = osc52timeout();
      if (oto >= 0 && (timeout < 0 || oto < timeout))
        timeout = oto;
    }

    if (resize_pending) {
      double rem;
      clock_gettime(CLOCK_MONOTONIC, &now);
      rem = TIMEDIFF(resize_deadline, now);
      if (rem <= 0)
        timeout = 0;
      else if (timeout < 0 || rem < timeout)
        timeout = rem;
    }

    seltv.tv_sec = timeout / 1E3;
    seltv.tv_nsec = 1E6 * (timeout - 1E3 * seltv.tv_sec);
    tv = timeout >= 0 ? &seltv : NULL;

    if (pselect(MAX(xfd, ttyfd) + 1, &rfd, NULL, NULL, tv, NULL) < 0) {
      if (errno == EINTR)
        continue;
      die("select failed: %s\n", strerror(errno));
    }
    clock_gettime(CLOCK_MONOTONIC, &now);

    if (osc52expired())
      osc52finish(1);

    if (FD_ISSET(ttyfd, &rfd))
      ttyread();

    xev = 0;
    while (XPending(xw.dpy)) {
      xev = 1;
      XNextEvent(xw.dpy, &ev);
      if (XFilterEvent(&ev, None))
        continue;
      if (handler[ev.type])
        (handler[ev.type])(&ev);
    }

    if (osc52expired())
      osc52finish(1);

    if (resize_dirty) {
      resize_dirty = 0;
      cresize_layout(resize_w, resize_h);
    }

    if (resize_pending && TIMEDIFF(now, resize_deadline) >= 0) {
      ttyresize(win.tw, win.th);
      resize_pending = 0;
    }

    syncing = tsyncout();
    if (wassyncing && !syncing)
      flush = 1;
    wassyncing = syncing;

    if (syncing && !syncarmed) {
      syncuntil = now;
      syncuntil.tv_nsec += 200000000L;
      if (syncuntil.tv_nsec >= 1000000000L) {
        syncuntil.tv_sec++;
        syncuntil.tv_nsec -= 1000000000L;
      }
      syncarmed = 1;
    } else if (!syncing) {
      syncarmed = 0;
    }

    /*
     * To reduce flicker and tearing, when new content or event
     * triggers drawing, we first wait a bit to ensure we got
     * everything, and if nothing new arrives - we draw.
     * We start with trying to wait minlatency ms. If more content
     * arrives sooner, we retry with shorter and shorter periods,
     * and eventually draw even without idle after maxlatency ms.
     * Typically this results in low latency while interacting,
     * maximum latency intervals during `cat huge.txt`, and perfect
     * sync with periodic updates from animations/key-repeats/etc.
     */
    if (FD_ISSET(ttyfd, &rfd) || xev) {
      if (!drawing) {
        trigger = now;
        drawing = 1;
      }
      timeout = (maxlatency - TIMEDIFF(now, trigger)) / maxlatency * minlatency;
      if (timeout > 0 && !flush)
        continue; /* we have time, try to find idle */
    }

    /* idle detected or maxlatency exhausted -> draw */
    timeout = -1;

    /* Mode 2026: defer drawing until reset or a bounded timeout. */
    if (syncing) {
      timeout = TIMEDIFF(syncuntil, now);
      if (timeout > 0)
        continue;
      syncarmed = 0;
    } else {
      syncarmed = 0;
    }
    flush = 0;

    if (blinktimeout && tattrset(ATTR_BLINK)) {
      timeout = blinktimeout - TIMEDIFF(now, lastblink);
      if (timeout <= 0) {
        if (-timeout > blinktimeout) /* start visible */
          win.mode |= MODE_BLINK;
        win.mode ^= MODE_BLINK;
        tsetdirtattr(ATTR_BLINK);
        lastblink = now;
        timeout = blinktimeout;
      }
    }

    draw();
    XFlush(xw.dpy);
    drawing = 0;
  }
}

void usage(void) {
  die("usage: %s [-aiv] [-A alpha] [-c class] [-f font] [-s size] [-g geometry]"
      " [-n name] [-o file]\n"
      "          [-T title] [-t title] [-w windowid]"
      " [[-e] command [args ...]]\n"
      "       %s [-aiv] [-A alpha] [-c class] [-f font] [-s size] [-g geometry]"
      " [-n name] [-o file]\n"
      "          [-T title] [-t title] [-w windowid] -l line"
      " [stty_args ...]\n",
      argv0, argv0);
}

int main(int argc, char *argv[]) {
  xw.l = xw.t = 0;
  xw.isfixed = False;
  xsetcursor(cursorshape);

  ARGBEGIN {
  case 'a':
    allowaltscreen = 0;
    break;
  case 'A':
    opt_alpha = EARGF(usage());
    break;
  case 'c':
    opt_class = EARGF(usage());
    break;
  case 'e':
    if (argc > 0)
      --argc, ++argv;
    goto run;
  case 'f':
    opt_font = EARGF(usage());
    break;
  case 's': {
    const char *arg = EARGF(usage());
    char *end;
    opt_fontsize = strtod(arg, &end);
    if (end == arg || *end || opt_fontsize <= 0)
      die("invalid font size: %s\n", arg);
    break;
  }
  case 'g':
    xw.gm = XParseGeometry(EARGF(usage()), &xw.l, &xw.t, &cols, &rows);
    break;
  case 'i':
    xw.isfixed = 1;
    break;
  case 'o':
    opt_io = EARGF(usage());
    break;
  case 'l':
    opt_line = EARGF(usage());
    break;
  case 'n':
    opt_name = EARGF(usage());
    break;
  case 't':
  case 'T':
    opt_title = EARGF(usage());
    break;
  case 'w':
    opt_embed = EARGF(usage());
    break;
  case 'v':
    die("%s " VERSION "\n", argv0);
    break;
  default:
    usage();
  }
  ARGEND;

run:
  if (argc > 0) /* eat all remaining arguments */
    opt_cmd = argv;

  if (!opt_title)
    opt_title = (opt_line || !opt_cmd) ? "st" : opt_cmd[0];

  setlocale(LC_CTYPE, "");
  XSetLocaleModifiers("");
  cols = MAX(cols, 1);
  rows = MAX(rows, 1);
  tnew(cols, rows);
  xinit(cols, rows);
  xsetenv();
  selinit();
  run();

  return 0;
}
