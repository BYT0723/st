/* See LICENSE for license details. */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <wchar.h>
#include <regex.h>
#include <time.h>
#include <X11/keysym.h>

#include "st.h"
#include "win.h"

#if defined(__linux)
#include <pty.h>
#elif defined(__OpenBSD__) || defined(__NetBSD__) || defined(__APPLE__)
#include <util.h>
#elif defined(__FreeBSD__) || defined(__DragonFly__)
#include <libutil.h>
#endif

/* Arbitrary sizes */
#define UTF_INVALID 0xFFFD
#define UTF_SIZ 4
#define ESC_BUF_SIZ (128 * UTF_SIZ)
#define ESC_ARG_SIZ 16
#define CAR_PER_ARG 4
#define STR_BUF_SIZ ESC_BUF_SIZ
#define STR_ARG_SIZ ESC_ARG_SIZ
#define HISTSIZE 10000
/* Internal reflow markers in the spare Glyph mode bits. */
#define ATTR_OCCUPIED (1 << 13)
#define ATTR_PAD (1 << 14)

/* macros */
#define IS_SET(flag) ((term.mode & (flag)) != 0)
#define ISCONTROLC0(c) (BETWEEN(c, 0, 0x1f) || (c) == 0x7f)
#define ISCONTROLC1(c) (BETWEEN(c, 0x80, 0x9f))
#define ISCONTROL(c) (ISCONTROLC0(c) || ISCONTROLC1(c))
#define ISDELIM(u) (u && wcschr(worddelimiters, u))
#define TLINE(y)                                                               \
  ((y) < term.scr                                                              \
       ? term.hist[((y) + term.histi - term.scr + HISTSIZE + 1) % HISTSIZE]    \
       : term.line[(y) - term.scr])

enum term_mode {
  MODE_WRAP = 1 << 0,
  MODE_INSERT = 1 << 1,
  MODE_ALTSCREEN = 1 << 2,
  MODE_CRLF = 1 << 3,
  MODE_ECHO = 1 << 4,
  MODE_PRINT = 1 << 5,
  MODE_UTF8 = 1 << 6,
  MODE_COLORSCHEME = 1 << 7,
  MODE_SYNCOUT = 1 << 8,
  MODE_ALTSCROLL = 1 << 9,
  MODE_MOUSEPIXEL = 1 << 10,
};

enum cursor_movement { CURSOR_SAVE, CURSOR_LOAD };

enum cursor_state {
  CURSOR_DEFAULT = 0,
  CURSOR_WRAPNEXT = 1,
  CURSOR_ORIGIN = 2
};

enum charset {
  CS_GRAPHIC0,
  CS_GRAPHIC1,
  CS_UK,
  CS_USA,
  CS_MULTI,
  CS_GER,
  CS_FIN
};

enum escape_state {
  ESC_START = 1,
  ESC_CSI = 2,
  ESC_STR = 4, /* DCS, OSC, PM, APC */
  ESC_ALTCHARSET = 8,
  ESC_STR_END = 16, /* a final string was encountered */
  ESC_TEST = 32,    /* Enter in test mode */
  ESC_UTF8 = 64,
};

typedef struct {
  Glyph attr; /* current char attributes */
  int x;
  int y;
  char state;
} TCursor;

typedef struct {
  int mode;
  int type;
  int snap;
  /*
   * Selection variables:
   * nb – normalized coordinates of the beginning of the selection
   * ne – normalized coordinates of the end of the selection
   * ob – original coordinates of the beginning of the selection
   * oe – original coordinates of the end of the selection
   */
  struct {
    int x, y;
  } nb, ne, ob, oe;

  int alt;
} Selection;

/* Internal representation of the screen */
typedef struct {
  int row;             /* nb row */
  int col;             /* nb col */
  Line *line;          /* screen */
  Line *alt;           /* alternate screen */
  Line hist[HISTSIZE]; /* history buffer */
  int histi;           /* history index */
  int scr;             /* scroll back */
  int *dirty;          /* dirtyness of lines */
  TCursor c;           /* cursor */
  int ocx;             /* old cursor col */
  int ocy;             /* old cursor row */
  int top;             /* top    scroll limit */
  int bot;             /* bottom scroll limit */
  int mode;            /* terminal mode flags */
  int esc;             /* escape state flags */
  char trantbl[4];     /* charset table translation */
  int charset;         /* current charset */
  int icharset;        /* selected charset for sequence */
  int *tabs;
  Rune lastc; /* last printed char outside of sequence, 0 if control */
  ushort link; /* active OSC 8 hyperlink id */
} Term;

/* CSI Escape sequence structs */
/* ESC '[' [[ [<priv>] <arg> [;]] <mode> [<mode>]] */
typedef struct {
  char buf[ESC_BUF_SIZ]; /* raw string */
  size_t len;            /* raw string length */
  char priv;
  char prefix;
  int arg[ESC_ARG_SIZ];
  int narg; /* nb of args */
  char mode[2];
  int carg[ESC_ARG_SIZ][CAR_PER_ARG]; /* colon args */
  int invalid;
} CSIEscape;

/* STR Escape sequence structs */
/* ESC type [[ [<priv>] <arg> [;]] <mode>] ESC '\' */
typedef struct {
  char type;  /* ESC type ... */
  char *buf;  /* allocated raw string */
  size_t siz; /* allocation size */
  size_t len; /* raw string length */
  char *args[STR_ARG_SIZ];
  int narg; /* nb of args */
  int overflow;
} STREscape;

static void execsh(char *, char **);
static void stty(char **);
static void sigchld(int);
static void ttywriteraw(const char *, size_t);

static void csidump(void);
static void csihandle(void);
static void xtwinops(const int *, int);
static void title_reset(void);
static void title_push(int);
static void title_pop(int);
static void setwin_title(char *);
static void seticon_title(char *);
static void readcolonargs(char **, int, int[][CAR_PER_ARG]);
static void csiparse(void);
static void csireset(void);
static int eschandle(uchar);
static void strdump(void);
static void strhandle(void);
static void strparse(void);
static void strreset(void);

static void tprinter(char *, size_t);
static void tdumpsel(void);
static void tdumpline(int);
static void tdump(void);
static void tclearregion(int, int, int, int);
static void tblankcell(Glyph *, const Glyph *);
static void tblankrange(int, int, int);
static void tbreakwide(int, int);
static void tcursor(int);
static void tdeletechar(int);
static void tdeleteline(int);
static void tinsertblank(int);
static void tinsertblankline(int);
static int tlinelen(int);
static void tmoveto(int, int);
static void tmoveato(int, int);
static void tnewline(int);
static void tputtab(int);
static void tputc(Rune);
static void treset(void);
static void tscrollup(int, int, int);
static void tscrolldown(int, int, int);
static Line rnewrow(int);
static void tsetattr(const int *, int);
static void tsetchar(Rune, const Glyph *, int, int, int);
static void tsetdirt(int, int);
static void tsetscroll(int, int);
static void tswapscreen(void);
static void tsetmode(int, int, const int *, int);
static int twrite(const char *, int, int);
static void tfulldirt(void);
static void tcontrolcode(uchar);
static void tdectest(char);
static void tdefutf8(char);
static int32_t tdefcolor(const int *, int *, int);
static void tdeftran(char);
static void tstrsequence(uchar);
static void tsetcolor(int, int, int, uint32_t, uint32_t);
static char *findlastany(char *, const char **, size_t);

static void drawregion(int, int, int, int);
static void vidrawprompt(void);
static void virebuildmatches(void);

static void selnormalize(void);
static void selscroll(int, int);
static void selsnap(int *, int *, int);

size_t utf8decode(const char *, Rune *, size_t);
static Rune utf8decodebyte(char, size_t *);
static char utf8encodebyte(Rune, size_t);
static size_t utf8validate(Rune *, size_t);

static char *base64dec(const char *);
static char base64dec_getc(const char **);
static int ishttpurl(const char *);
static int linkfind(const char *);
static void linkreset(void);
static void tosc8(char *);

static ssize_t xwrite(int, const char *, size_t);

/* Globals */
static Term term;
static TCursor savedc[2];
#define LINK_MAX 1024
#define TITLE_MAX 512
#define TITLE_STACK_MAX 10
static char *links[LINK_MAX];
static int linkcount;
static char win_title[TITLE_MAX], icon_title[TITLE_MAX];
static char win_title_stack[TITLE_STACK_MAX][TITLE_MAX];
static int win_title_sp;
static char icon_title_stack[TITLE_STACK_MAX][TITLE_MAX];
static int icon_title_sp;
static Selection sel;
static CSIEscape csiescseq;
static STREscape strescseq;
#define KBD_FLAGS_MASK 63
#define KBD_STACK_MAX 64
struct KbdState {
  int flags;
  int sp;
  int stack[KBD_STACK_MAX];
};
static struct KbdState kbdstate[2];
static int modifyotherkeys;
static int kbdserial = 1;
static int iofd = 1;
static int cmdfd;
static pid_t pid;
static int histcount;

#define VI_PAT_MAX 256
#define VI_HIST_MAX 32
#define VI_REBUILD_DELAY_MS 100

typedef struct {
  int active;
  int gx, gy;
  int sel_active, sel_type, sel_gx, sel_gy;
  int search_prompt, search_forward, search_from_vi;
  char pattern[VI_PAT_MAX], input[VI_PAT_MAX];
  int input_len;
  char hist[VI_HIST_MAX][VI_PAT_MAX];
  int hist_len, hist_pos;
  char hist_saved[VI_PAT_MAX];
  int last_dir;
  int active_match;
  int matches_valid;
  int rebuild_deferred;
  long long last_output_ms;
  struct {
    int gy, x1, x2;
  } *matches;
  int nmatches, capmatches;
  int inline_pending, inline_dir, inline_till;
  int last_inline_dir, last_inline_till;
  Rune last_inline_char;
  int saved_gx, saved_gy, saved_scr, saved_active_match, saved_last_dir;
  char saved_pattern[VI_PAT_MAX];
} Vi;

static Vi vi;
static Line vipromptbuf;
static int vipromptcols;

static const uchar utfbyte[UTF_SIZ + 1] = {0x80, 0, 0xC0, 0xE0, 0xF0};
static const uchar utfmask[UTF_SIZ + 1] = {0xC0, 0x80, 0xE0, 0xF0, 0xF8};
static const Rune utfmin[UTF_SIZ + 1] = {0, 0, 0x80, 0x800, 0x10000};
static const Rune utfmax[UTF_SIZ + 1] = {0x10FFFF, 0x7F, 0x7FF, 0xFFFF,
                                         0x10FFFF};

ssize_t xwrite(int fd, const char *s, size_t len) {
  size_t aux = len;
  ssize_t r;

  while (len > 0) {
    r = write(fd, s, len);
    if (r < 0)
      return r;
    len -= r;
    s += r;
  }

  return aux;
}

void *xmalloc(size_t len) {
  void *p;

  if (!(p = malloc(len)))
    die("malloc: %s\n", strerror(errno));

  return p;
}

void *xrealloc(void *p, size_t len) {
  if ((p = realloc(p, len)) == NULL)
    die("realloc: %s\n", strerror(errno));

  return p;
}

char *xstrdup(const char *s) {
  char *p;

  if ((p = strdup(s)) == NULL)
    die("strdup: %s\n", strerror(errno));

  return p;
}

size_t utf8decode(const char *c, Rune *u, size_t clen) {
  size_t i, j, len, type;
  Rune udecoded;

  *u = UTF_INVALID;
  if (!clen)
    return 0;
  udecoded = utf8decodebyte(c[0], &len);
  if (!BETWEEN(len, 1, UTF_SIZ))
    return 1;
  for (i = 1, j = 1; i < clen && j < len; ++i, ++j) {
    udecoded = (udecoded << 6) | utf8decodebyte(c[i], &type);
    if (type != 0)
      return j;
  }
  if (j < len)
    return 0;
  *u = udecoded;
  utf8validate(u, len);

  return len;
}

Rune utf8decodebyte(char c, size_t *i) {
  for (*i = 0; *i < LEN(utfmask); ++(*i))
    if (((uchar)c & utfmask[*i]) == utfbyte[*i])
      return (uchar)c & ~utfmask[*i];

  return 0;
}

size_t utf8encode(Rune u, char *c) {
  size_t len, i;

  len = utf8validate(&u, 0);
  if (len > UTF_SIZ)
    return 0;

  for (i = len - 1; i != 0; --i) {
    c[i] = utf8encodebyte(u, 0);
    u >>= 6;
  }
  c[0] = utf8encodebyte(u, len);

  return len;
}

char utf8encodebyte(Rune u, size_t i) { return utfbyte[i] | (u & ~utfmask[i]); }

size_t utf8validate(Rune *u, size_t i) {
  if (!BETWEEN(*u, utfmin[i], utfmax[i]) || BETWEEN(*u, 0xD800, 0xDFFF))
    *u = UTF_INVALID;
  for (i = 1; *u > utfmax[i]; ++i)
    ;

  return i;
}

static const char base64_digits[] = {
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  62, 0,  0,  0,  63, 52, 53, 54, 55, 56, 57, 58, 59, 60,
    61, 0,  0,  0,  -1, 0,  0,  0,  0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10,
    11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 0,  0,  0,  0,
    0,  0,  26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42,
    43, 44, 45, 46, 47, 48, 49, 50, 51, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0};

char base64dec_getc(const char **src) {
  while (**src && !isprint(**src))
    (*src)++;
  return **src ? *((*src)++) : '='; /* emulate padding if string ends */
}

char *base64dec(const char *src) {
  size_t in_len = strlen(src);
  char *result, *dst;

  if (in_len % 4)
    in_len += 4 - (in_len % 4);
  result = dst = xmalloc(in_len / 4 * 3 + 1);
  while (*src) {
    int a = base64_digits[(unsigned char)base64dec_getc(&src)];
    int b = base64_digits[(unsigned char)base64dec_getc(&src)];
    int c = base64_digits[(unsigned char)base64dec_getc(&src)];
    int d = base64_digits[(unsigned char)base64dec_getc(&src)];

    /* invalid input. 'a' can be -1, e.g. if src is "\n" (c-str) */
    if (a == -1 || b == -1)
      break;

    *dst++ = (a << 2) | ((b & 0x30) >> 4);
    if (c == -1)
      break;
    *dst++ = ((b & 0x0f) << 4) | ((c & 0x3c) >> 2);
    if (d == -1)
      break;
    *dst++ = ((c & 0x03) << 6) | d;
  }
  *dst = '\0';
  return result;
}

void osc52reply(char sel, const char *data, size_t len) {
  static const char table[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  char header[16], out[4000];
  size_t i, j, n, o;
  int hn;

  hn = snprintf(header, sizeof(header), "\033]52;%c;", sel);
  if (hn > 0)
    ttywrite(header, (size_t)hn, 0);
  for (i = 0; i < len; i += 3000) {
    n = len - i > 3000 ? 3000 : len - i;
    o = 0;
    for (j = 0; j < n; j += 3) {
      unsigned long v = (unsigned long)(unsigned char)data[i + j] << 16;
      if (j + 1 < n)
        v |= (unsigned long)(unsigned char)data[i + j + 1] << 8;
      if (j + 2 < n)
        v |= (unsigned long)(unsigned char)data[i + j + 2];
      out[o++] = table[(v >> 18) & 63];
      out[o++] = table[(v >> 12) & 63];
      out[o++] = j + 1 < n ? table[(v >> 6) & 63] : '=';
      out[o++] = j + 2 < n ? table[v & 63] : '=';
    }
    ttywrite(out, o, 0);
  }
  ttywrite("\a", 1, 0);
}

void selinit(void) {
  sel.mode = SEL_IDLE;
  sel.snap = 0;
  sel.ob.x = -1;
}

int tlinelen(int y) {
  int i = term.col;

  if (TLINE(y)[i - 1].mode & ATTR_WRAP)
    return i;

  while (i > 0 && TLINE(y)[i - 1].u == ' ')
    --i;

  return i;
}

void selstart(int col, int row, int snap) {
  selclear();
  sel.mode = SEL_EMPTY;
  sel.type = SEL_REGULAR;
  sel.alt = IS_SET(MODE_ALTSCREEN);
  sel.snap = snap;
  sel.oe.x = sel.ob.x = col;
  sel.oe.y = sel.ob.y = row;
  selnormalize();

  if (sel.snap != 0)
    sel.mode = SEL_READY;
  tsetdirt(sel.nb.y, sel.ne.y);
}

void selextend(int col, int row, int type, int done) {
  int oldey, oldex, oldsby, oldsey, oldtype;

  if (sel.mode == SEL_IDLE)
    return;
  if (done && sel.mode == SEL_EMPTY) {
    selclear();
    return;
  }

  oldey = sel.oe.y;
  oldex = sel.oe.x;
  oldsby = sel.nb.y;
  oldsey = sel.ne.y;
  oldtype = sel.type;

  sel.oe.x = col;
  sel.oe.y = row;
  selnormalize();
  sel.type = type;

  if (oldey != sel.oe.y || oldex != sel.oe.x || oldtype != sel.type ||
      sel.mode == SEL_EMPTY)
    tsetdirt(MIN(sel.nb.y, oldsby), MAX(sel.ne.y, oldsey));

  sel.mode = done ? SEL_IDLE : SEL_READY;
}

void selnormalize(void) {
  int i;

  if (sel.type == SEL_REGULAR && sel.ob.y != sel.oe.y) {
    sel.nb.x = sel.ob.y < sel.oe.y ? sel.ob.x : sel.oe.x;
    sel.ne.x = sel.ob.y < sel.oe.y ? sel.oe.x : sel.ob.x;
  } else {
    sel.nb.x = MIN(sel.ob.x, sel.oe.x);
    sel.ne.x = MAX(sel.ob.x, sel.oe.x);
  }
  sel.nb.y = MIN(sel.ob.y, sel.oe.y);
  sel.ne.y = MAX(sel.ob.y, sel.oe.y);

  selsnap(&sel.nb.x, &sel.nb.y, -1);
  selsnap(&sel.ne.x, &sel.ne.y, +1);

  /* expand selection over line breaks */
  if (sel.type == SEL_RECTANGULAR)
    return;
  i = tlinelen(sel.nb.y);
  if (i < sel.nb.x)
    sel.nb.x = i;
  if (tlinelen(sel.ne.y) <= sel.ne.x)
    sel.ne.x = term.col - 1;
}

int selected(int x, int y) {
  if (sel.mode == SEL_EMPTY || sel.ob.x == -1 ||
      sel.alt != IS_SET(MODE_ALTSCREEN))
    return 0;

  if (sel.type == SEL_RECTANGULAR)
    return BETWEEN(y, sel.nb.y, sel.ne.y) && BETWEEN(x, sel.nb.x, sel.ne.x);

  return BETWEEN(y, sel.nb.y, sel.ne.y) && (y != sel.nb.y || x >= sel.nb.x) &&
         (y != sel.ne.y || x <= sel.ne.x);
}

void selsnap(int *x, int *y, int direction) {
  int newx, newy, xt, yt;
  int delim, prevdelim;
  const Glyph *gp, *prevgp;

  switch (sel.snap) {
  case SNAP_WORD:
    /*
     * Snap around if the word wraps around at the end or
     * beginning of a line.
     */
    prevgp = &TLINE(*y)[*x];
    prevdelim = ISDELIM(prevgp->u);
    for (;;) {
      newx = *x + direction;
      newy = *y;
      if (!BETWEEN(newx, 0, term.col - 1)) {
        newy += direction;
        newx = (newx + term.col) % term.col;
        if (!BETWEEN(newy, 0, term.row - 1))
          break;

        if (direction > 0)
          yt = *y, xt = *x;
        else
          yt = newy, xt = newx;
        if (!(TLINE(yt)[xt].mode & ATTR_WRAP))
          break;
      }

      if (newx >= tlinelen(newy))
        break;

      gp = &TLINE(newy)[newx];
      delim = ISDELIM(gp->u);
      if (!(gp->mode & ATTR_WDUMMY) &&
          (delim != prevdelim || (delim && gp->u != prevgp->u)))
        break;

      *x = newx;
      *y = newy;
      prevgp = gp;
      prevdelim = delim;
    }
    break;
  case SNAP_LINE:
    /*
     * Snap around if the the previous line or the current one
     * has set ATTR_WRAP at its end. Then the whole next or
     * previous line will be selected.
     */
    *x = (direction < 0) ? 0 : term.col - 1;
    if (direction < 0) {
      for (; *y > 0; *y += direction) {
        if (!(TLINE(*y - 1)[term.col - 1].mode & ATTR_WRAP)) {
          break;
        }
      }
    } else if (direction > 0) {
      for (; *y < term.row - 1; *y += direction) {
        if (!(TLINE(*y)[term.col - 1].mode & ATTR_WRAP)) {
          break;
        }
      }
    }
    break;
  }
}

char *getsel(void) {
  char *str, *ptr;
  int y, bufsize, lastx, linelen, start, end, last, i;
  const Glyph *gp;

  if (sel.ob.x == -1)
    return NULL;

  bufsize = (term.col + 1) * (sel.ne.y - sel.nb.y + 1) * UTF_SIZ;
  ptr = str = xmalloc(bufsize);

  /* append every set & selected glyph to the selection */
  for (y = sel.nb.y; y <= sel.ne.y; y++) {
    if ((linelen = tlinelen(y)) == 0) {
      *ptr++ = '\n';
      continue;
    }

    if (sel.type == SEL_RECTANGULAR) {
      start = sel.nb.x;
      lastx = sel.ne.x;
    } else {
      start = sel.nb.y == y ? sel.nb.x : 0;
      lastx = (sel.ne.y == y) ? sel.ne.x : term.col - 1;
    }
    end = MIN(lastx, linelen - 1);
    last = end;
    while (last >= start && TLINE(y)[last].u == ' ')
      --last;

    for (i = start; i <= last; i++) {
      gp = &TLINE(y)[i];
      if (gp->mode & ATTR_WDUMMY)
        continue;

      ptr += utf8encode(gp->u, ptr);
    }

    /*
     * Copy and pasting of line endings is inconsistent
     * in the inconsistent terminal and GUI world.
     * The best solution seems like to produce '\n' when
     * something is copied from st and convert '\n' to
     * '\r', when something to be pasted is received by
     * st.
     * FIXME: Fix the computer world.
     */
    if ((y < sel.ne.y || lastx >= linelen) &&
        (!(end >= start && (TLINE(y)[end].mode & ATTR_WRAP)) ||
         sel.type == SEL_RECTANGULAR))
      *ptr++ = '\n';
  }
  *ptr = 0;
  return str;
}

void selclear(void) {
  if (sel.ob.x == -1)
    return;
  sel.mode = SEL_IDLE;
  sel.ob.x = -1;
  tsetdirt(sel.nb.y, sel.ne.y);
}

void die(const char *errstr, ...) {
  va_list ap;

  va_start(ap, errstr);
  vfprintf(stderr, errstr, ap);
  va_end(ap);
  exit(1);
}

void execsh(char *cmd, char **args) {
  char *sh, *prog, *arg;
  const struct passwd *pw;

  errno = 0;
  if ((pw = getpwuid(getuid())) == NULL) {
    if (errno)
      die("getpwuid: %s\n", strerror(errno));
    else
      die("who are you?\n");
  }

  if ((sh = getenv("SHELL")) == NULL)
    sh = (pw->pw_shell[0]) ? pw->pw_shell : cmd;

  if (args) {
    prog = args[0];
    arg = NULL;
  } else if (scroll) {
    prog = scroll;
    arg = utmp ? utmp : sh;
  } else if (utmp) {
    prog = utmp;
    arg = NULL;
  } else {
    prog = sh;
    arg = NULL;
  }
  DEFAULT(args, ((char *[]){prog, arg, NULL}));

  unsetenv("COLUMNS");
  unsetenv("LINES");
  unsetenv("TERMCAP");
  setenv("LOGNAME", pw->pw_name, 1);
  setenv("USER", pw->pw_name, 1);
  setenv("SHELL", sh, 1);
  setenv("HOME", pw->pw_dir, 1);
  setenv("TERM", termname, 1);
  setenv("COLORTERM", "truecolor", 1);

  signal(SIGCHLD, SIG_DFL);
  signal(SIGHUP, SIG_DFL);
  signal(SIGINT, SIG_DFL);
  signal(SIGQUIT, SIG_DFL);
  signal(SIGTERM, SIG_DFL);
  signal(SIGALRM, SIG_DFL);

  execvp(prog, args);
  _exit(1);
}

void sigchld(int a) {
  int stat;
  pid_t p;

  if ((p = waitpid(pid, &stat, WNOHANG)) < 0)
    die("waiting for pid %hd failed: %s\n", pid, strerror(errno));

  if (pid != p)
    return;

  if (WIFEXITED(stat) && WEXITSTATUS(stat))
    die("child exited with status %d\n", WEXITSTATUS(stat));
  else if (WIFSIGNALED(stat))
    die("child terminated due to signal %d\n", WTERMSIG(stat));
  _exit(0);
}

void stty(char **args) {
  char cmd[_POSIX_ARG_MAX], **p, *q, *s;
  size_t n, siz;

  if ((n = strlen(stty_args)) > sizeof(cmd) - 1)
    die("incorrect stty parameters\n");
  memcpy(cmd, stty_args, n);
  q = cmd + n;
  siz = sizeof(cmd) - n;
  for (p = args; p && (s = *p); ++p) {
    n = strlen(s);
    if (siz < 2 || n > siz - 2)
      die("stty parameter length too long\n");
    *q++ = ' ';
    memcpy(q, s, n);
    q += n;
    siz -= n + 1;
  }
  *q = '\0';
  if (system(cmd) != 0)
    perror("Couldn't call stty");
}

int ttynew(const char *line, char *cmd, const char *out, char **args) {
  int m, s;

  if (out) {
    term.mode |= MODE_PRINT;
    iofd = (!strcmp(out, "-")) ? 1 : open(out, O_WRONLY | O_CREAT, 0666);
    if (iofd < 0) {
      fprintf(stderr, "Error opening %s:%s\n", out, strerror(errno));
    }
  }

  if (line) {
    if ((cmdfd = open(line, O_RDWR)) < 0)
      die("open line '%s' failed: %s\n", line, strerror(errno));
    dup2(cmdfd, 0);
    stty(args);
    return cmdfd;
  }

  /* seems to work fine on linux, openbsd and freebsd */
  if (openpty(&m, &s, NULL, NULL, NULL) < 0)
    die("openpty failed: %s\n", strerror(errno));

  switch (pid = fork()) {
  case -1:
    die("fork failed: %s\n", strerror(errno));
    break;
  case 0:
    close(iofd);
    close(m);
    setsid(); /* create a new process group */
    dup2(s, 0);
    dup2(s, 1);
    dup2(s, 2);
    if (ioctl(s, TIOCSCTTY, NULL) < 0)
      die("ioctl TIOCSCTTY failed: %s\n", strerror(errno));
    if (s > 2)
      close(s);
#ifdef __OpenBSD__
    if (pledge("stdio getpw proc exec", NULL) == -1)
      die("pledge\n");
#endif
    execsh(cmd, args);
    break;
  default:
#ifdef __OpenBSD__
    if (pledge("stdio rpath tty proc", NULL) == -1)
      die("pledge\n");
#endif
    close(s);
    cmdfd = m;
    signal(SIGCHLD, sigchld);
    break;
  }
  return cmdfd;
}

static long long vimonotonicms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

size_t ttyread(void) {
  static char buf[BUFSIZ];
  static int buflen = 0;
  int ret, written;

  /* append read bytes to unprocessed bytes */
  ret = read(cmdfd, buf + buflen, LEN(buf) - buflen);

  switch (ret) {
  case 0:
    exit(0);
  case -1:
    die("couldn't read from shell: %s\n", strerror(errno));
  default:
    vi.last_output_ms = vimonotonicms();
    buflen += ret;
    written = twrite(buf, buflen, 0);
    buflen -= written;
    /* keep any incomplete UTF-8 byte sequence for the next call */
    if (buflen > 0)
      memmove(buf, buf + written, buflen);
    return ret;
  }
}

void ttywrite(const char *s, size_t n, int may_echo) {
  const char *next;
  Arg arg = (Arg){.i = term.scr};

  kscrolldown(&arg);

  if (may_echo && IS_SET(MODE_ECHO))
    twrite(s, n, 1);

  if (!IS_SET(MODE_CRLF)) {
    ttywriteraw(s, n);
    return;
  }

  /* This is similar to how the kernel handles ONLCR for ttys */
  while (n > 0) {
    if (*s == '\r') {
      next = s + 1;
      ttywriteraw("\r\n", 2);
    } else {
      next = memchr(s, '\r', n);
      DEFAULT(next, s + n);
      ttywriteraw(s, next - s);
    }
    n -= next - s;
    s = next;
  }
}

void ttynotifycolorscheme(int scheme) {
  char buf[32];
  int len;

  if (!IS_SET(MODE_COLORSCHEME) || scheme < 1 || scheme > 2)
    return;
  len = snprintf(buf, sizeof(buf), "\033[?997;%dn", scheme);
  ttywrite(buf, len, 0);
}

void ttywriteraw(const char *s, size_t n) {
  fd_set wfd, rfd;
  ssize_t r;
  size_t lim = 256;

  /*
   * Remember that we are using a pty, which might be a modem line.
   * Writing too much will clog the line. That's why we are doing this
   * dance.
   * FIXME: Migrate the world to Plan 9.
   */
  while (n > 0) {
    FD_ZERO(&wfd);
    FD_ZERO(&rfd);
    FD_SET(cmdfd, &wfd);
    FD_SET(cmdfd, &rfd);

    /* Check if we can write. */
    if (pselect(cmdfd + 1, &rfd, &wfd, NULL, NULL, NULL) < 0) {
      if (errno == EINTR)
        continue;
      die("select failed: %s\n", strerror(errno));
    }
    if (FD_ISSET(cmdfd, &wfd)) {
      /*
       * Only write the bytes written by ttywrite() or the
       * default of 256. This seems to be a reasonable value
       * for a serial line. Bigger values might clog the I/O.
       */
      if ((r = write(cmdfd, s, (n < lim) ? n : lim)) < 0)
        goto write_error;
      if (r < n) {
        /*
         * We weren't able to write out everything.
         * This means the buffer is getting full
         * again. Empty it.
         */
        if (n < lim)
          lim = ttyread();
        n -= r;
        s += r;
      } else {
        /* All bytes have been written. */
        break;
      }
    }
    if (FD_ISSET(cmdfd, &rfd))
      lim = ttyread();
  }
  return;

write_error:
  die("write error on tty: %s\n", strerror(errno));
}

void ttyresize(int tw, int th) {
  struct winsize w;

  w.ws_row = term.row;
  w.ws_col = term.col;
  w.ws_xpixel = tw;
  w.ws_ypixel = th;
  if (ioctl(cmdfd, TIOCSWINSZ, &w) < 0)
    fprintf(stderr, "Couldn't set window size: %s\n", strerror(errno));
}

void ttyhangup() {
  /* Send SIGHUP to shell */
  kill(pid, SIGHUP);
}

int tattrset(int attr) {
  int i, j;

  for (i = 0; i < term.row - 1; i++) {
    for (j = 0; j < term.col - 1; j++) {
      if (term.line[i][j].mode & attr)
        return 1;
    }
  }

  return 0;
}

void tsetdirt(int top, int bot) {
  int i;

  LIMIT(top, 0, term.row - 1);
  LIMIT(bot, 0, term.row - 1);

  for (i = top; i <= bot; i++)
    term.dirty[i] = 1;
}

void tsetdirtattr(int attr) {
  int i, j;

  for (i = 0; i < term.row - 1; i++) {
    for (j = 0; j < term.col - 1; j++) {
      if (term.line[i][j].mode & attr) {
        tsetdirt(i, i);
        break;
      }
    }
  }
}

void tfulldirt(void) { tsetdirt(0, term.row - 1); }

void tcursor(int mode) {
  int alt = IS_SET(MODE_ALTSCREEN);

  if (mode == CURSOR_SAVE) {
    savedc[alt] = term.c;
  } else if (mode == CURSOR_LOAD) {
    term.c = savedc[alt];
    tmoveto(savedc[alt].x, savedc[alt].y);
  }
}

static int ishttpurl(const char *u) {
  return !strncasecmp(u, "http://", 7) || !strncasecmp(u, "https://", 8);
}

static int linkfind(const char *uri) {
  int i;
  for (i = 0; i < linkcount; i++)
    if (!strcmp(links[i], uri))
      return i + 1;
  if (linkcount >= LINK_MAX)
    return 0;
  links[linkcount] = xstrdup(uri);
  return ++linkcount;
}

static void linkreset(void) {
  int i, j;
  for (i = 0; i < HISTSIZE; i++) {
    if (!term.hist[i])
      continue;
    for (j = 0; j < term.col; j++)
      term.hist[i][j].link = 0;
  }
  for (i = 0; i < linkcount; i++) {
    free(links[i]);
    links[i] = NULL;
  }
  linkcount = 0;
  term.link = 0;
}

static void tosc8(char *s) {
  char *sep = strchr(s, ';');
  if (!sep) {
    term.link = 0;
    return;
  }
  *sep = '\0';
  if (!*++sep || !ishttpurl(sep)) {
    term.link = 0;
    return;
  }
  term.link = linkfind(sep);
}

const char *tgetlink(int x, int y) {
  int id;
  if (x < 0 || x >= term.col || y < 0 || y >= term.row)
    return NULL;
  id = TLINE(y)[x].link;
  if (id <= 0 || id > linkcount)
    return NULL;
  return links[id - 1];
}

static void kbd_reset(void) {
  memset(kbdstate, 0, sizeof(kbdstate));
  modifyotherkeys = 0;
  kbdserial = 1;
}

static int kbd_screen(void) {
  return IS_SET(MODE_ALTSCREEN) ? 1 : 0;
}

int tkbdflags(void) { return kbdstate[kbd_screen()].flags & KBD_FLAGS_MASK; }

int txtermmodifyotherkeys(void) { return modifyotherkeys; }

int tkbdnextserial(void) {
  int serial = kbdserial;
  if (kbdserial >= 2147483647)
    kbdserial = 1;
  else
    kbdserial++;
  return serial;
}

static void kbdhandle_u(void) {
  struct KbdState *ks = &kbdstate[kbd_screen()];
  int flags = csiescseq.narg > 0 ? csiescseq.arg[0] : 0;

  if (csiescseq.prefix == '?') {
    char buf[24];
    int len = snprintf(buf, sizeof(buf), "\033[?%du", ks->flags & KBD_FLAGS_MASK);
    ttywrite(buf, len, 0);
    return;
  }
  flags &= KBD_FLAGS_MASK;
  if (csiescseq.prefix == '=') {
    int mode = csiescseq.narg > 1 ? csiescseq.arg[1] : 1;
    if (mode == 1)
      ks->flags = flags;
    else if (mode == 2)
      ks->flags |= flags;
    else if (mode == 3)
      ks->flags &= ~flags;
  } else if (csiescseq.prefix == '>') {
    if (ks->sp < KBD_STACK_MAX)
      ks->stack[ks->sp++] = ks->flags;
    else {
      memmove(ks->stack, ks->stack + 1, sizeof(int) * (KBD_STACK_MAX - 1));
      ks->stack[KBD_STACK_MAX - 1] = ks->flags;
    }
    ks->flags = flags;
  } else if (csiescseq.prefix == '<') {
    int n = csiescseq.narg > 0 ? csiescseq.arg[0] : 1;
    if (n <= 0)
      n = 1;
    while (n-- > 0 && ks->sp > 0)
      ks->flags = ks->stack[--ks->sp];
    if (ks->sp == 0)
      ks->flags = 0;
  }
}

void treset(void) {
  uint i;

  linkreset();
  title_reset();
  kbd_reset();
  xsixel_clear_all();
  term.c = (TCursor){{.mode = ATTR_NULL, .fg = defaultfg, .bg = defaultbg},
                     .x = 0,
                     .y = 0,
                     .state = CURSOR_DEFAULT};

  memset(term.tabs, 0, term.col * sizeof(*term.tabs));
  for (i = tabspaces; i < term.col; i += tabspaces)
    term.tabs[i] = 1;
  term.top = 0;
  term.bot = term.row - 1;
  term.mode = MODE_WRAP | MODE_UTF8;
  memset(term.trantbl, CS_USA, sizeof(term.trantbl));
  term.charset = 0;

  for (i = 0; i < 2; i++) {
    tmoveto(0, 0);
    tcursor(CURSOR_SAVE);
    tclearregion(0, 0, term.col - 1, term.row - 1);
    tswapscreen();
  }
}

void tnew(int col, int row) {
  term = (Term){.c = {.attr = {.fg = defaultfg, .bg = defaultbg}}};
  histcount = 0;
  vi.active = vi.search_prompt = vi.sel_active = 0;
  vi.matches_valid = 0;
  tresize(col, row);
  treset();
}

void tswapscreen(void) {
  Line *tmp = term.line;

  term.line = term.alt;
  term.alt = tmp;
  term.mode ^= MODE_ALTSCREEN;
  vi.matches_valid = 0;
  tfulldirt();
}

void kscrolldown(const Arg *a) {
  int n = a->i;

  if (n < 0)
    n = term.row + n;

  if (n > term.scr)
    n = term.scr;

  if (term.scr > 0) {
    term.scr -= n;
    selscroll(0, -n);
    tfulldirt();
  }
}

void kscrollup(const Arg *a) {
  int n = a->i;

  if (n < 0)
    n = term.row + n;

  n = MIN(n, histcount - term.scr);
  if (n > 0) {
    term.scr += n;
    selscroll(0, n);
    tfulldirt();
  }
}

void tscrolldown(int orig, int n, int copyhist) {
  int i, cleared = 0;
  Line temp;

  LIMIT(n, 0, term.bot - orig + 1);
  if (n <= 0)
    return;
  if (n > 0) {
    if (copyhist) {
      int hi = (term.histi - 1 + HISTSIZE) % HISTSIZE;
      if (!term.hist[hi])
        term.hist[hi] = rnewrow(term.col);
      cleared += xsixel_clear_line(term.hist[hi]);
      for (i = term.bot - n + 1; i < term.bot; i++)
        cleared += xsixel_clear_line(term.line[i]);
    } else {
      for (i = term.bot - n + 1; i <= term.bot; i++)
        cleared += xsixel_clear_line(term.line[i]);
    }
    if (cleared)
      tfulldirt();
  }

  if (copyhist) {
    term.histi = (term.histi - 1 + HISTSIZE) % HISTSIZE;
    temp = term.hist[term.histi];
    term.hist[term.histi] = term.line[term.bot];
    term.line[term.bot] = temp;
    if (histcount > 0)
      histcount--;
  }
  vi.matches_valid = 0;

  tsetdirt(orig, term.bot - n);
  tclearregion(0, term.bot - n + 1, term.col - 1, term.bot);

  for (i = term.bot; i >= orig + n; i--) {
    temp = term.line[i];
    term.line[i] = term.line[i - n];
    term.line[i - n] = temp;
  }

  if (term.scr == 0)
    selscroll(orig, n);
}

void tscrollup(int orig, int n, int copyhist) {
  int i, cleared = 0;
  Line temp;

  LIMIT(n, 0, term.bot - orig + 1);
  if (n <= 0)
    return;
  if (n > 0) {
    if (copyhist) {
      int hi = (term.histi + 1) % HISTSIZE;
      if (!term.hist[hi])
        term.hist[hi] = rnewrow(term.col);
      cleared += xsixel_clear_line(term.hist[hi]);
      for (i = orig + 1; i < orig + n; i++)
        cleared += xsixel_clear_line(term.line[i]);
    } else {
      for (i = orig; i < orig + n; i++)
        cleared += xsixel_clear_line(term.line[i]);
    }
    if (cleared)
      tfulldirt();
  }

  if (copyhist) {
    term.histi = (term.histi + 1) % HISTSIZE;
    temp = term.hist[term.histi];
    term.hist[term.histi] = term.line[orig];
    term.line[orig] = temp;
    if (histcount < HISTSIZE)
      histcount++;
    if (term.scr > 0 && term.scr < HISTSIZE)
      term.scr = MIN(term.scr + n, HISTSIZE - 1);
  }
  vi.matches_valid = 0;

  tclearregion(0, orig, term.col - 1, orig + n - 1);
  tsetdirt(orig + n, term.bot);

  for (i = orig; i <= term.bot - n; i++) {
    temp = term.line[i];
    term.line[i] = term.line[i + n];
    term.line[i + n] = temp;
  }

  if (term.scr == 0)
    selscroll(orig, -n);
}

void selscroll(int orig, int n) {
  if (sel.ob.x == -1)
    return;

  if (BETWEEN(sel.nb.y, orig, term.bot) != BETWEEN(sel.ne.y, orig, term.bot)) {
    selclear();
  } else if (BETWEEN(sel.nb.y, orig, term.bot)) {
    sel.ob.y += n;
    sel.oe.y += n;
    if (sel.ob.y < term.top || sel.ob.y > term.bot || sel.oe.y < term.top ||
        sel.oe.y > term.bot) {
      selclear();
    } else {
      selnormalize();
    }
  }
}

void tnewline(int first_col) {
  int y = term.c.y;

  if (y == term.bot) {
    tscrollup(term.top, 1, 1);
  } else {
    y++;
  }
  tmoveto(first_col ? 0 : term.c.x, y);
}

void readcolonargs(char **p, int cursor, int params[][CAR_PER_ARG]) {
  int i = 0;
  for (; i < CAR_PER_ARG; i++)
    params[cursor][i] = -1;

  if (**p != ':')
    return;

  char *np = NULL;
  i = 0;

  while (**p == ':' && i < CAR_PER_ARG) {
    while (**p == ':')
      (*p)++;
    params[cursor][i] = strtol(*p, &np, 10);
    *p = np;
    i++;
  }
}

void csiparse(void) {
  char *p = csiescseq.buf, *np;
  long int v;

  csiescseq.narg = 0;
  csiescseq.priv = 0;
  csiescseq.prefix = 0;
  csiescseq.invalid = 0;
  if (*p == '?' || *p == '>' || *p == '=' || *p == '<') {
    csiescseq.prefix = *p;
    csiescseq.priv = (*p == '?');
    p++;
  }

  csiescseq.buf[csiescseq.len] = '\0';
  while (p < csiescseq.buf + csiescseq.len) {
    np = NULL;
    v = strtol(p, &np, 10);
    if (np == p)
      v = 0;
    if (v < 0 || v > INT_MAX || v == LONG_MAX || v == LONG_MIN) {
      csiescseq.invalid = 1;
      v = 0;
    }
    csiescseq.arg[csiescseq.narg++] = v;
    p = np;
    readcolonargs(&p, csiescseq.narg - 1, csiescseq.carg);
    if (*p != ';' || csiescseq.narg == ESC_ARG_SIZ)
      break;
    p++;
  }
  csiescseq.mode[0] = *p++;
  csiescseq.mode[1] = (p < csiescseq.buf + csiescseq.len) ? *p : '\0';
}

/* for absolute user moves, when decom is set */
void tmoveato(int x, int y) {
  tmoveto(x, y + ((term.c.state & CURSOR_ORIGIN) ? term.top : 0));
}

void tmoveto(int x, int y) {
  int miny, maxy;

  if (term.c.state & CURSOR_ORIGIN) {
    miny = term.top;
    maxy = term.bot;
  } else {
    miny = 0;
    maxy = term.row - 1;
  }
  term.c.state &= ~CURSOR_WRAPNEXT;
  term.c.x = LIMIT(x, 0, term.col - 1);
  term.c.y = LIMIT(y, miny, maxy);
}

static void tblankcell(Glyph *gp, const Glyph *attr) {
  *gp = *attr;
  gp->mode = 0;
  gp->u = ' ';
  gp->link = 0;
}

/* Blank a range without adjusting wide pairs at its edges. */
static void tblankrange(int y, int x1, int x2) {
  Glyph *line = term.line[y];
  int x;

  if (x1 > x2)
    return;
  for (x = x1; x <= x2; x++) {
    if (selected(x, y))
      selclear();
    tblankcell(&line[x], &term.c.attr);
  }
  term.dirty[y] = 1;
  vi.matches_valid = 0;
  if (xsixel_clear_range(term.line, term.row, y, x1, x2))
    tfulldirt();
}

/* A wide lead at x owns the ATTR_WDUMMY cell at x + 1. */
static void tbreakwide(int y, int x) {
  Glyph *line = term.line[y];

  if (x < 0 || x >= term.col)
    return;
  if (line[x].mode & ATTR_WIDE) {
    if (x + 1 < term.col)
      tblankrange(y, x, x + 1);
    else
      tblankrange(y, x, x);
  } else if (line[x].mode & ATTR_WDUMMY) {
    if (x > 0)
      tblankrange(y, x - 1, x);
    else
      tblankrange(y, x, x);
  }
}

void tsetchar(Rune u, const Glyph *attr, int x, int y, int width) {
  static const char *vt100_0[62] = {
      /* 0x41 - 0x7e */
      "↑", "↓", "→", "←", "█", "▚", "☃",      /* A - G */
      0,   0,   0,   0,   0,   0,   0,   0,   /* H - O */
      0,   0,   0,   0,   0,   0,   0,   0,   /* P - W */
      0,   0,   0,   0,   0,   0,   0,   " ", /* X - _ */
      "◆", "▒", "␉", "␌", "␍", "␊", "°", "±", /* ` - g */
      "␤", "␋", "┘", "┐", "┌", "└", "┼", "⎺", /* h - o */
      "⎻", "─", "⎼", "⎽", "├", "┤", "┴", "┬", /* p - w */
      "│", "≤", "≥", "π", "≠", "£", "·",      /* x - ~ */
  };
  Glyph *line = term.line[y];
  int x1 = x, x2 = x;

  /*
   * The table is proudly stolen from rxvt.
   */
  if (term.trantbl[term.charset] == CS_GRAPHIC0 && BETWEEN(u, 0x41, 0x7e) &&
      vt100_0[u - 0x41])
    utf8decode(vt100_0[u - 0x41], &u, UTF_SIZ);

  if (line[x].mode & ATTR_WIDE) {
    x2 = MIN(x + 1, term.col - 1);
    tbreakwide(y, x);
  } else if (line[x].mode & ATTR_WDUMMY) {
    if (x > 0)
      x1 = x - 1;
    tbreakwide(y, x);
  }

  if (width == 2 && x + 1 < term.col &&
      (line[x + 1].mode & ATTR_WIDE)) {
    x2 = MAX(x2, MIN(x + 2, term.col - 1));
    tbreakwide(y, x + 1);
  }

  line[x] = *attr;
  line[x].u = u;
  line[x].mode &= ~(ATTR_WIDE | ATTR_WDUMMY | ATTR_OCCUPIED | ATTR_PAD);
  line[x].mode |= ATTR_OCCUPIED;
  line[x].link = term.link;

  if (isboxdraw(u))
    line[x].mode |= ATTR_BOXDRAW;

  if (width == 2 && x + 1 < term.col) {
    line[x].mode |= ATTR_WIDE;
    tblankcell(&line[x + 1], attr);
    line[x + 1].u = '\0';
    line[x + 1].mode = ATTR_WDUMMY | ATTR_OCCUPIED;
    line[x + 1].link = term.link;
    x2 = x + 1;
  }

  term.dirty[y] = 1;
  vi.matches_valid = 0;
  if (xsixel_clear_range(term.line, term.row, y, x1, x2))
    tfulldirt();
}

void tclearregion(int x1, int y1, int x2, int y2) {
  int x, y, temp, lx1, lx2;
  Glyph *line;

  if (x1 > x2)
    temp = x1, x1 = x2, x2 = temp;
  if (y1 > y2)
    temp = y1, y1 = y2, y2 = temp;

  LIMIT(x1, 0, term.col - 1);
  LIMIT(x2, 0, term.col - 1);
  LIMIT(y1, 0, term.row - 1);
  LIMIT(y2, 0, term.row - 1);

  vi.matches_valid = 0;
  for (y = y1; y <= y2; y++) {
    line = term.line[y];
    lx1 = x1;
    lx2 = x2;
    if (lx1 > 0 && (line[lx1].mode & ATTR_WDUMMY))
      lx1--;
    if (lx2 + 1 < term.col && (line[lx2].mode & ATTR_WIDE))
      lx2++;
    term.dirty[y] = 1;
    for (x = lx1; x <= lx2; x++) {
      if (selected(x, y))
        selclear();
      tblankcell(&line[x], &term.c.attr);
    }
    if (xsixel_clear_range(term.line, term.row, y, lx1, lx2))
      tfulldirt();
  }
}

void tdeletechar(int n) {
  int dst, src, size, tail;
  Glyph *line = term.line[term.c.y];

  LIMIT(n, 0, term.col - term.c.x);
  if (n <= 0)
    return;

  dst = term.c.x;
  src = dst + n;
  size = term.col - src;
  tail = term.col - n;

  if (dst < term.col && (line[dst].mode & ATTR_WDUMMY))
    tbreakwide(term.c.y, dst);
  if (src < term.col && (line[src].mode & ATTR_WDUMMY))
    tbreakwide(term.c.y, src);

  if (size > 0)
    memmove(&line[dst], &line[src], size * sizeof(Glyph));
  term.dirty[term.c.y] = 1;
  vi.matches_valid = 0;
  if (xsixel_clear_range(term.line, term.row, term.c.y, dst, term.col - 1))
    tfulldirt();
  tblankrange(term.c.y, tail, term.col - 1);
}

void tinsertblank(int n) {
  int dst, src, size, last;
  Glyph *line = term.line[term.c.y];

  LIMIT(n, 0, term.col - term.c.x);
  if (n <= 0)
    return;

  src = term.c.x;
  dst = src + n;
  size = term.col - dst;
  last = src + size - 1;

  if (src < term.col && (line[src].mode & ATTR_WDUMMY))
    tbreakwide(term.c.y, src);
  if (size > 0 && (line[last].mode & ATTR_WIDE))
    tbreakwide(term.c.y, last);

  if (size > 0)
    memmove(&line[dst], &line[src], size * sizeof(Glyph));
  term.dirty[term.c.y] = 1;
  vi.matches_valid = 0;
  if (xsixel_clear_range(term.line, term.row, term.c.y, src, term.col - 1))
    tfulldirt();
  tblankrange(term.c.y, src, dst - 1);
}

void tinsertblankline(int n) {
  if (BETWEEN(term.c.y, term.top, term.bot))
    tscrolldown(term.c.y, n, 0);
}

void tdeleteline(int n) {
  if (BETWEEN(term.c.y, term.top, term.bot))
    tscrollup(term.c.y, n, 0);
}

int32_t tdefcolor(const int *attr, int *npar, int l) {
  int32_t idx = -1;
  uint r, g, b;

  if (*npar + 1 >= l)
    return idx;
  switch (attr[*npar + 1]) {
  case 2: /* direct color in RGB space */
    if (*npar + 4 >= l) {
      fprintf(stderr, "erresc(38): Incorrect number of parameters (%d)\n",
              *npar);
      break;
    }
    r = attr[*npar + 2];
    g = attr[*npar + 3];
    b = attr[*npar + 4];
    *npar += 4;
    if (!BETWEEN(r, 0, 255) || !BETWEEN(g, 0, 255) || !BETWEEN(b, 0, 255))
      fprintf(stderr, "erresc: bad rgb color (%u,%u,%u)\n", r, g, b);
    else
      idx = TRUECOLOR(r, g, b);
    break;
  case 5: /* indexed color */
    if (*npar + 2 >= l) {
      fprintf(stderr, "erresc(38): Incorrect number of parameters (%d)\n",
              *npar);
      break;
    }
    *npar += 2;
    if (!BETWEEN(attr[*npar], 0, 255))
      fprintf(stderr, "erresc: bad fgcolor %d\n", attr[*npar]);
    else
      idx = attr[*npar];
    break;
  case 0: /* implemented defined (only foreground) */
  case 1: /* transparent */
  case 3: /* direct color in CMY space */
  case 4: /* direct color in CMYK space */
  default:
    fprintf(stderr, "erresc(38): gfx attr %d unknown\n", attr[*npar]);
    break;
  }

  return idx;
}

void tsetattr(const int *attr, int l) {
  int i;
  int32_t idx;

  for (i = 0; i < l; i++) {
    switch (attr[i]) {
    case 0:
      term.c.attr.mode &=
          ~(ATTR_BOLD | ATTR_FAINT | ATTR_ITALIC | ATTR_UNDERLINE | ATTR_BLINK |
            ATTR_REVERSE | ATTR_INVISIBLE | ATTR_STRUCK);
      term.c.attr.fg = defaultfg;
      term.c.attr.bg = defaultbg;
      term.c.attr.ustyle = -1;
      term.c.attr.ucolor[0] = -1;
      term.c.attr.ucolor[1] = -1;
      term.c.attr.ucolor[2] = -1;
      break;
    case 1:
      term.c.attr.mode |= ATTR_BOLD;
      break;
    case 2:
      term.c.attr.mode |= ATTR_FAINT;
      break;
    case 3:
      term.c.attr.mode |= ATTR_ITALIC;
      break;
    case 4:
      term.c.attr.ustyle = csiescseq.carg[i][0];

      if (term.c.attr.ustyle != 0)
        term.c.attr.mode |= ATTR_UNDERLINE;
      else
        term.c.attr.mode &= ~ATTR_UNDERLINE;

      term.c.attr.mode ^= ATTR_DIRTYUNDERLINE;
      break;
    case 5: /* slow blink */
            /* FALLTHROUGH */
    case 6: /* rapid blink */
      term.c.attr.mode |= ATTR_BLINK;
      break;
    case 7:
      term.c.attr.mode |= ATTR_REVERSE;
      break;
    case 8:
      term.c.attr.mode |= ATTR_INVISIBLE;
      break;
    case 9:
      term.c.attr.mode |= ATTR_STRUCK;
      break;
    case 22:
      term.c.attr.mode &= ~(ATTR_BOLD | ATTR_FAINT);
      break;
    case 23:
      term.c.attr.mode &= ~ATTR_ITALIC;
      break;
    case 24:
      term.c.attr.mode &= ~ATTR_UNDERLINE;
      break;
    case 25:
      term.c.attr.mode &= ~ATTR_BLINK;
      break;
    case 27:
      term.c.attr.mode &= ~ATTR_REVERSE;
      break;
    case 28:
      term.c.attr.mode &= ~ATTR_INVISIBLE;
      break;
    case 29:
      term.c.attr.mode &= ~ATTR_STRUCK;
      break;
    case 38:
      if ((idx = tdefcolor(attr, &i, l)) >= 0)
        term.c.attr.fg = idx;
      break;
    case 39:
      term.c.attr.fg = defaultfg;
      break;
    case 48:
      if ((idx = tdefcolor(attr, &i, l)) >= 0)
        term.c.attr.bg = idx;
      break;
    case 49:
      term.c.attr.bg = defaultbg;
      break;
    case 58:
      if (csiescseq.carg[i][0] == 5 &&
          BETWEEN(csiescseq.carg[i][1], 0, 255)) {
        term.c.attr.ucolor[0] = csiescseq.carg[i][1];
        term.c.attr.ucolor[1] = -1;
        term.c.attr.ucolor[2] = -1;
        term.c.attr.mode ^= ATTR_DIRTYUNDERLINE;
      } else if (csiescseq.carg[i][0] == 2 &&
                 BETWEEN(csiescseq.carg[i][1], 0, 255) &&
                 BETWEEN(csiescseq.carg[i][2], 0, 255) &&
                 BETWEEN(csiescseq.carg[i][3], 0, 255)) {
        term.c.attr.ucolor[0] = csiescseq.carg[i][1];
        term.c.attr.ucolor[1] = csiescseq.carg[i][2];
        term.c.attr.ucolor[2] = csiescseq.carg[i][3];
        term.c.attr.mode ^= ATTR_DIRTYUNDERLINE;
      }
      break;
    case 59:
      term.c.attr.ucolor[0] = -1;
      term.c.attr.ucolor[1] = -1;
      term.c.attr.ucolor[2] = -1;
      term.c.attr.mode ^= ATTR_DIRTYUNDERLINE;
      break;
    default:
      if (BETWEEN(attr[i], 30, 37)) {
        term.c.attr.fg = attr[i] - 30;
      } else if (BETWEEN(attr[i], 40, 47)) {
        term.c.attr.bg = attr[i] - 40;
      } else if (BETWEEN(attr[i], 90, 97)) {
        term.c.attr.fg = attr[i] - 90 + 8;
      } else if (BETWEEN(attr[i], 100, 107)) {
        term.c.attr.bg = attr[i] - 100 + 8;
      } else {
        fprintf(stderr, "erresc(default): gfx attr %d unknown\n", attr[i]);
        csidump();
      }
      break;
    }
  }
}

int tsyncout(void) { return IS_SET(MODE_SYNCOUT); }

int taltscroll(void) { return IS_SET(MODE_ALTSCROLL); }

int tmousepixel(void) { return IS_SET(MODE_MOUSEPIXEL); }

int taltactive(void) { return IS_SET(MODE_ALTSCREEN); }

static int decrqm_mode(int priv, int mode) {
  int set;

  if (priv) {
    switch (mode) {
    case 1: set = xgetmode(MODE_APPCURSOR); break;
    case 5: set = xgetmode(MODE_REVERSE); break;
    case 6: set = (term.c.state & CURSOR_ORIGIN) != 0; break;
    case 7: set = IS_SET(MODE_WRAP); break;
    case 9: set = xgetmode(MODE_MOUSEX10); break;
    case 25: set = !xgetmode(MODE_HIDE); break;
    case 47:
    case 1047:
    case 1049: set = taltactive(); break;
    case 1000: set = xgetmode(MODE_MOUSEBTN); break;
    case 1002: set = xgetmode(MODE_MOUSEMOTION); break;
    case 1003: set = xgetmode(MODE_MOUSEMANY); break;
    case 1004: set = xgetmode(MODE_FOCUS); break;
    case 1006: set = xgetmode(MODE_MOUSESGR); break;
    case 1007: set = taltscroll(); break;
    case 1016: set = tmousepixel(); break;
    case 1034: set = xgetmode(MODE_8BIT); break;
    case 2004: set = xgetmode(MODE_BRCKTPASTE); break;
    case 2026: set = tsyncout(); break;
    case 2031: set = IS_SET(MODE_COLORSCHEME); break;
    default: return 0;
    }
  } else {
    switch (mode) {
    case 2: set = xgetmode(MODE_KBDLOCK); break;
    case 4: set = IS_SET(MODE_INSERT); break;
    case 12: set = !IS_SET(MODE_ECHO); break;
    case 20: set = IS_SET(MODE_CRLF); break;
    default: return 0;
    }
  }
  return set ? 1 : 2;
}

void tsetscroll(int t, int b) {
  int temp;

  LIMIT(t, 0, term.row - 1);
  LIMIT(b, 0, term.row - 1);
  if (t > b) {
    temp = t;
    t = b;
    b = temp;
  }
  term.top = t;
  term.bot = b;
}

void tsetmode(int priv, int set, const int *args, int narg) {
  int alt;
  const int *lim;

  for (lim = args + narg; args < lim; ++args) {
    if (priv) {
      switch (*args) {
      case 1: /* DECCKM -- Cursor key */
        xsetmode(set, MODE_APPCURSOR);
        break;
      case 5: /* DECSCNM -- Reverse video */
        xsetmode(set, MODE_REVERSE);
        break;
      case 6: /* DECOM -- Origin */
        MODBIT(term.c.state, set, CURSOR_ORIGIN);
        tmoveato(0, 0);
        break;
      case 7: /* DECAWM -- Auto wrap */
        MODBIT(term.mode, set, MODE_WRAP);
        break;
      case 0:  /* Error (IGNORED) */
      case 2:  /* DECANM -- ANSI/VT52 (IGNORED) */
      case 3:  /* DECCOLM -- Column  (IGNORED) */
      case 4:  /* DECSCLM -- Scroll (IGNORED) */
      case 8:  /* DECARM -- Auto repeat (IGNORED) */
      case 18: /* DECPFF -- Printer feed (IGNORED) */
      case 19: /* DECPEX -- Printer extent (IGNORED) */
      case 42: /* DECNRCM -- National characters (IGNORED) */
      case 12: /* att610 -- Start blinking cursor (IGNORED) */
        break;
      case 25: /* DECTCEM -- Text Cursor Enable Mode */
        xsetmode(!set, MODE_HIDE);
        break;
      case 9: /* X10 mouse compatibility mode */
        xsetpointermotion(0);
        xsetmode(0, MODE_MOUSE);
        xsetmode(set, MODE_MOUSEX10);
        break;
      case 1000: /* 1000: report button press */
        xsetpointermotion(0);
        xsetmode(0, MODE_MOUSE);
        xsetmode(set, MODE_MOUSEBTN);
        break;
      case 1002: /* 1002: report motion on button press */
        xsetpointermotion(0);
        xsetmode(0, MODE_MOUSE);
        xsetmode(set, MODE_MOUSEMOTION);
        break;
      case 1003: /* 1003: enable all mouse motions */
        xsetpointermotion(set);
        xsetmode(0, MODE_MOUSE);
        xsetmode(set, MODE_MOUSEMANY);
        break;
      case 1004: /* 1004: send focus events to tty */
        xsetmode(set, MODE_FOCUS);
        break;
      case 1006: /* 1006: extended reporting mode */
        xsetmode(set, MODE_MOUSESGR);
        break;
      case 1007: /* 1007: alternate screen scroll */
        MODBIT(term.mode, set, MODE_ALTSCROLL);
        break;
      case 1016: /* 1016: SGR pixel coordinates */
        MODBIT(term.mode, set, MODE_MOUSEPIXEL);
        break;
      case 1034:
        xsetmode(set, MODE_8BIT);
        break;
      case 1049: /* swap screen & set/restore cursor as xterm */
        if (!allowaltscreen)
          break;
        tcursor((set) ? CURSOR_SAVE : CURSOR_LOAD);
        /* FALLTHROUGH */
      case 47: /* swap screen */
      case 1047:
        if (!allowaltscreen)
          break;
        alt = IS_SET(MODE_ALTSCREEN);
        if (alt) {
          tclearregion(0, 0, term.col - 1, term.row - 1);
          if (xsixel_clear(1))
            tfulldirt();
        }
        if (set ^ alt) /* set is always 1 or 0 */
          tswapscreen();
        if (*args != 1049)
          break;
        /* FALLTHROUGH */
      case 1048:
        tcursor((set) ? CURSOR_SAVE : CURSOR_LOAD);
        break;
      case 2004: /* 2004: bracketed paste mode */
        xsetmode(set, MODE_BRCKTPASTE);
        break;
      case 2026: /* 2026: synchronized output */
        MODBIT(term.mode, set, MODE_SYNCOUT);
        break;
      case 2031: /* 2031: color-scheme updates */
        if (set && !IS_SET(MODE_COLORSCHEME)) {
          MODBIT(term.mode, 1, MODE_COLORSCHEME);
          ttynotifycolorscheme(xcolorscheme());
        } else {
          MODBIT(term.mode, set, MODE_COLORSCHEME);
        }
        break;
      /* Not implemented mouse modes. See comments there. */
      case 1001: /* mouse highlight mode; can hang the
                    terminal by design when implemented. */
      case 1005: /* UTF-8 mouse mode; will confuse
                    applications not supporting UTF-8
                    and luit. */
      case 1015: /* urxvt mangled mouse mode; incompatible
                    and can be mistaken for other control
                    codes. */
        break;
      default:
        fprintf(stderr, "erresc: unknown private set/reset mode %d\n", *args);
        break;
      }
    } else {
      switch (*args) {
      case 0: /* Error (IGNORED) */
        break;
      case 2:
        xsetmode(set, MODE_KBDLOCK);
        break;
      case 4: /* IRM -- Insertion-replacement */
        MODBIT(term.mode, set, MODE_INSERT);
        break;
      case 12: /* SRM -- Send/Receive */
        MODBIT(term.mode, !set, MODE_ECHO);
        break;
      case 20: /* LNM -- Linefeed/new line */
        MODBIT(term.mode, set, MODE_CRLF);
        break;
      default:
        fprintf(stderr, "erresc: unknown set/reset mode %d\n", *args);
        break;
      }
    }
  }
}

void csihandle(void) {
  char buf[40];
  int len;

  if (csiescseq.invalid)
    return;
  if (csiescseq.prefix == '>') {
    char mode = csiescseq.mode[0];
    if (mode != 'c' && mode != 'q' && mode != 'm' && mode != 'u')
      return;
  } else if ((csiescseq.prefix == '=' || csiescseq.prefix == '<') &&
             csiescseq.mode[0] != 'u')
    return;

  switch (csiescseq.mode[0]) {
  default:
  unknown:
    fprintf(stderr, "erresc: unknown csi ");
    csidump();
    /* die(""); */
    break;
  case '@': /* ICH -- Insert <n> blank char */
    DEFAULT(csiescseq.arg[0], 1);
    tinsertblank(csiescseq.arg[0]);
    break;
  case 'A': /* CUU -- Cursor <n> Up */
    DEFAULT(csiescseq.arg[0], 1);
    tmoveto(term.c.x, term.c.y - csiescseq.arg[0]);
    break;
  case 'B': /* CUD -- Cursor <n> Down */
  case 'e': /* VPR --Cursor <n> Down */
    DEFAULT(csiescseq.arg[0], 1);
    tmoveto(term.c.x, term.c.y + csiescseq.arg[0]);
    break;
  case 'i': /* MC -- Media Copy */
    switch (csiescseq.arg[0]) {
    case 0:
      tdump();
      break;
    case 1:
      tdumpline(term.c.y);
      break;
    case 2:
      tdumpsel();
      break;
    case 4:
      term.mode &= ~MODE_PRINT;
      break;
    case 5:
      term.mode |= MODE_PRINT;
      break;
    }
    break;
  case 'c': /* DA -- Device Attributes */
    if (csiescseq.prefix == '>') {
      if (csiescseq.arg[0] == 0)
        ttywrite(vtid2, strlen(vtid2), 0);
    } else if (csiescseq.arg[0] == 0) {
      ttywrite(vtiden, strlen(vtiden), 0);
    }
    break;
  case 'q': /* XTVERSION -- Report xterm version */
    if (csiescseq.prefix != '>')
      goto unknown;
    if (csiescseq.arg[0] == 0) {
      static const char ver[] = "\033P>|st(" VERSION ")\033\\";
      ttywrite(ver, sizeof(ver) - 1, 0);
    }
    break;
  case 't': /* XTWINOPS -- Window Operations */
    if (!csiescseq.priv)
      xtwinops(csiescseq.arg, csiescseq.narg);
    break;
  case 'b': /* REP -- if last char is printable print it <n> more times */
    DEFAULT(csiescseq.arg[0], 1);
    {
      long long limit = (long long)term.col * term.row;
      if (limit > INT_MAX)
        limit = INT_MAX;
      if (csiescseq.arg[0] < 1)
        csiescseq.arg[0] = 1;
      if (csiescseq.arg[0] > limit)
        csiescseq.arg[0] = (int)limit;
    }
    if (term.lastc)
      while (csiescseq.arg[0]-- > 0)
        tputc(term.lastc);
    break;
  case 'C': /* CUF -- Cursor <n> Forward */
  case 'a': /* HPR -- Cursor <n> Forward */
    DEFAULT(csiescseq.arg[0], 1);
    tmoveto(term.c.x + csiescseq.arg[0], term.c.y);
    break;
  case 'D': /* CUB -- Cursor <n> Backward */
    DEFAULT(csiescseq.arg[0], 1);
    tmoveto(term.c.x - csiescseq.arg[0], term.c.y);
    break;
  case 'E': /* CNL -- Cursor <n> Down and first col */
    DEFAULT(csiescseq.arg[0], 1);
    tmoveto(0, term.c.y + csiescseq.arg[0]);
    break;
  case 'F': /* CPL -- Cursor <n> Up and first col */
    DEFAULT(csiescseq.arg[0], 1);
    tmoveto(0, term.c.y - csiescseq.arg[0]);
    break;
  case 'g': /* TBC -- Tabulation clear */
    switch (csiescseq.arg[0]) {
    case 0: /* clear current tab stop */
      term.tabs[term.c.x] = 0;
      break;
    case 3: /* clear all the tabs */
      memset(term.tabs, 0, term.col * sizeof(*term.tabs));
      break;
    default:
      goto unknown;
    }
    break;
  case 'G': /* CHA -- Move to <col> */
  case '`': /* HPA */
    DEFAULT(csiescseq.arg[0], 1);
    tmoveto(csiescseq.arg[0] - 1, term.c.y);
    break;
  case 'H': /* CUP -- Move to <row> <col> */
  case 'f': /* HVP */
    DEFAULT(csiescseq.arg[0], 1);
    DEFAULT(csiescseq.arg[1], 1);
    tmoveato(csiescseq.arg[1] - 1, csiescseq.arg[0] - 1);
    break;
  case 'I': /* CHT -- Cursor Forward Tabulation <n> tab stops */
    DEFAULT(csiescseq.arg[0], 1);
    tputtab(csiescseq.arg[0]);
    break;
  case 'J': /* ED -- Clear screen */
    switch (csiescseq.arg[0]) {
    case 0: /* below */
      tclearregion(term.c.x, term.c.y, term.col - 1, term.c.y);
      if (term.c.y < term.row - 1) {
        tclearregion(0, term.c.y + 1, term.col - 1, term.row - 1);
      }
      break;
    case 1: /* above */
      if (term.c.y > 1)
        tclearregion(0, 0, term.col - 1, term.c.y - 1);
      tclearregion(0, term.c.y, term.c.x, term.c.y);
      break;
    case 2: /* all */
      tclearregion(0, 0, term.col - 1, term.row - 1);
      xsixel_clear(IS_SET(MODE_ALTSCREEN) ? 1 : 0);
      break;
    default:
      goto unknown;
    }
    break;
  case 'K': /* EL -- Clear line */
    switch (csiescseq.arg[0]) {
    case 0: /* right */
      tclearregion(term.c.x, term.c.y, term.col - 1, term.c.y);
      break;
    case 1: /* left */
      tclearregion(0, term.c.y, term.c.x, term.c.y);
      break;
    case 2: /* all */
      tclearregion(0, term.c.y, term.col - 1, term.c.y);
      break;
    }
    break;
  case 'S': /* SU -- Scroll <n> line up */
    DEFAULT(csiescseq.arg[0], 1);
    tscrollup(term.top, csiescseq.arg[0], 0);
    break;
  case 'T': /* SD -- Scroll <n> line down */
    DEFAULT(csiescseq.arg[0], 1);
    tscrolldown(term.top, csiescseq.arg[0], 0);
    break;
  case 'L': /* IL -- Insert <n> blank lines */
    DEFAULT(csiescseq.arg[0], 1);
    tinsertblankline(csiescseq.arg[0]);
    break;
  case 'l': /* RM -- Reset Mode */
    tsetmode(csiescseq.priv, 0, csiescseq.arg, csiescseq.narg);
    break;
  case 'M': /* DL -- Delete <n> lines */
    DEFAULT(csiescseq.arg[0], 1);
    tdeleteline(csiescseq.arg[0]);
    break;
  case 'X': /* ECH -- Erase <n> char */
    DEFAULT(csiescseq.arg[0], 1);
    tclearregion(term.c.x, term.c.y, term.c.x + csiescseq.arg[0] - 1, term.c.y);
    break;
  case 'P': /* DCH -- Delete <n> char */
    DEFAULT(csiescseq.arg[0], 1);
    tdeletechar(csiescseq.arg[0]);
    break;
  case 'Z': /* CBT -- Cursor Backward Tabulation <n> tab stops */
    DEFAULT(csiescseq.arg[0], 1);
    tputtab(-csiescseq.arg[0]);
    break;
  case 'd': /* VPA -- Move to <row> */
    DEFAULT(csiescseq.arg[0], 1);
    tmoveato(term.c.x, csiescseq.arg[0] - 1);
    break;
  case 'h': /* SM -- Set terminal mode */
    tsetmode(csiescseq.priv, 1, csiescseq.arg, csiescseq.narg);
    break;
  case 'm': /* SGR -- Terminal attribute (color) */
    if (csiescseq.prefix == '>') {
      if (csiescseq.narg < 1 || csiescseq.arg[0] != 4)
        break;
      if (csiescseq.narg < 2)
        modifyotherkeys = 0;
      else if (BETWEEN(csiescseq.arg[1], 0, 3))
        modifyotherkeys = csiescseq.arg[1];
    } else if (csiescseq.prefix == '?') {
      if (csiescseq.narg < 1 || csiescseq.arg[0] != 4)
        break;
      len = snprintf(buf, sizeof(buf), "\033[>4;%dm", modifyotherkeys);
      ttywrite(buf, len, 0);
    } else if (!csiescseq.prefix)
      tsetattr(csiescseq.arg, csiescseq.narg);
    break;
  case 'n': /* DSR – Device Status Report (cursor position) */
    if (csiescseq.priv && csiescseq.arg[0] == 996) {
      len = snprintf(buf, sizeof(buf), "\033[?997;%dn", xcolorscheme());
      ttywrite(buf, len, 0);
    } else if (csiescseq.arg[0] == 5) {
      ttywrite("\033[0n", 4, 0);
    } else if (csiescseq.arg[0] == 6) {
      len =
          snprintf(buf, sizeof(buf), "\033[%i;%iR", term.c.y + 1, term.c.x + 1);
      ttywrite(buf, len, 0);
    }
    break;
  case 'r': /* DECSTBM -- Set Scrolling Region */
    if (csiescseq.priv) {
      goto unknown;
    } else {
      DEFAULT(csiescseq.arg[0], 1);
      DEFAULT(csiescseq.arg[1], term.row);
      tsetscroll(csiescseq.arg[0] - 1, csiescseq.arg[1] - 1);
      tmoveato(0, 0);
    }
    break;
  case 's': /* DECSC -- Save cursor position (ANSI.SYS) */
    tcursor(CURSOR_SAVE);
    break;
  case 'u': /* DECRC -- Restore cursor position / keyboard protocol */
    if (csiescseq.prefix)
      kbdhandle_u();
    else
      tcursor(CURSOR_LOAD);
    break;
  case '$':
    if (csiescseq.mode[1] == 'p') {
      int mode = csiescseq.narg > 0 ? csiescseq.arg[0] : 0;
      len = snprintf(buf, sizeof(buf), "\033[%s%d;%d$y",
                     csiescseq.priv ? "?" : "", mode,
                     decrqm_mode(csiescseq.priv, mode));
      ttywrite(buf, len, 0);
    }
    break;
  case ' ':
    switch (csiescseq.mode[1]) {
    case 'q': /* DECSCUSR -- Set Cursor Style */
      if (xsetcursor(csiescseq.arg[0]))
        goto unknown;
      break;
    default:
      goto unknown;
    }
    break;
  }
}

void csidump(void) {
  size_t i;
  uint c;

  fprintf(stderr, "ESC[");
  for (i = 0; i < csiescseq.len; i++) {
    c = csiescseq.buf[i] & 0xff;
    if (isprint(c)) {
      putc(c, stderr);
    } else if (c == '\n') {
      fprintf(stderr, "(\\n)");
    } else if (c == '\r') {
      fprintf(stderr, "(\\r)");
    } else if (c == 0x1b) {
      fprintf(stderr, "(\\e)");
    } else {
      fprintf(stderr, "(%02x)", c);
    }
  }
  putc('\n', stderr);
}

void csireset(void) { memset(&csiescseq, 0, sizeof(csiescseq)); }

static int hexval(int c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

static int hexdecode(const char *s, size_t len, char *out, size_t outsz) {
  size_t i;

  if (len == 0 || len % 2 || len / 2 >= outsz)
    return -1;
  for (i = 0; i < len / 2; i++) {
    int hi = hexval((unsigned char)s[i * 2]);
    int lo = hexval((unsigned char)s[i * 2 + 1]);
    if (hi < 0 || lo < 0 || (hi == 0 && lo == 0))
      return -1;
    out[i] = (char)((hi << 4) | lo);
  }
  out[len / 2] = '\0';
  return 0;
}

static void sgrparam(char *buf, size_t size, size_t *len, const char *fmt, ...) {
  va_list ap;
  int n;

  if (*len < size - 1)
    buf[(*len)++] = ';';
  if (*len >= size)
    return;
  va_start(ap, fmt);
  n = vsnprintf(buf + *len, size - *len, fmt, ap);
  va_end(ap);
  if (n > 0) {
    *len += (size_t)n;
    if (*len >= size)
      *len = size - 1;
  }
}

static void sgrcolor(char *buf, size_t size, size_t *len, uint32_t color,
                     int bg) {
  int base = bg ? 40 : 30;

  if (color == (uint32_t)(bg ? defaultbg : defaultfg))
    return;
  if (IS_TRUECOL(color)) {
    sgrparam(buf, size, len, "%d;2;%d;%d;%d", bg ? 48 : 38,
             (int)((color >> 16) & 0xff), (int)((color >> 8) & 0xff),
             (int)(color & 0xff));
  } else if (color < 8) {
    sgrparam(buf, size, len, "%d", base + (int)color);
  } else if (color < 16) {
    sgrparam(buf, size, len, "%d", base + 60 + (int)(color - 8));
  } else {
    sgrparam(buf, size, len, "%d;5;%u", bg ? 48 : 38, color);
  }
}

static void sgrsave(char *buf, size_t size) {
  Glyph *g = &term.c.attr;
  size_t len = 0;

  len = (size_t)snprintf(buf, size, "0");
  if (g->mode & ATTR_BOLD)
    sgrparam(buf, size, &len, "1");
  if (g->mode & ATTR_FAINT)
    sgrparam(buf, size, &len, "2");
  if (g->mode & ATTR_ITALIC)
    sgrparam(buf, size, &len, "3");
  if (g->mode & ATTR_UNDERLINE) {
    if (g->ustyle > 0)
      sgrparam(buf, size, &len, "4:%d", g->ustyle);
    else
      sgrparam(buf, size, &len, "4");
  }
  if (g->mode & ATTR_BLINK)
    sgrparam(buf, size, &len, "5");
  if (g->mode & ATTR_REVERSE)
    sgrparam(buf, size, &len, "7");
  if (g->mode & ATTR_INVISIBLE)
    sgrparam(buf, size, &len, "8");
  if (g->mode & ATTR_STRUCK)
    sgrparam(buf, size, &len, "9");
  sgrcolor(buf, size, &len, g->fg, 0);
  sgrcolor(buf, size, &len, g->bg, 1);
  if ((g->mode & ATTR_UNDERLINE) && g->ucolor[0] >= 0) {
    if (g->ucolor[1] < 0)
      sgrparam(buf, size, &len, "58:5:%d", g->ucolor[0]);
    else
      sgrparam(buf, size, &len, "58:2::%d:%d:%d", g->ucolor[0], g->ucolor[1],
               g->ucolor[2]);
  }
  if (len + 1 < size) {
    buf[len++] = 'm';
    buf[len] = '\0';
  }
}

static void decqsssend(int ok, const char *data, size_t len) {
  char out[ESC_BUF_SIZ + 16];

  if (len > ESC_BUF_SIZ)
    len = ESC_BUF_SIZ;
  memcpy(out, ok ? "\033P1$r" : "\033P0$r", 5);
  if (len > 0 && data)
    memcpy(out + 5, data, len);
  memcpy(out + 5 + len, "\033\\", 2);
  ttywrite(out, 5 + len + 2, 0);
}

static void decqss(const char *s, size_t len) {
  char buf[ESC_BUF_SIZ + 16];
  char sgr[512];
  int n;

  if (len == 1 && s[0] == 'm') {
    sgrsave(sgr, sizeof(sgr));
    decqsssend(1, sgr, strlen(sgr));
  } else if (len == 1 && s[0] == 'r') {
    n = snprintf(buf, sizeof(buf), "%d;%dr", term.top + 1, term.bot + 1);
    decqsssend(1, buf, (size_t)n);
  } else if (len == 1 && s[0] == 's') {
    n = snprintf(buf, sizeof(buf), "1;%ds", term.col);
    decqsssend(1, buf, (size_t)n);
  } else if (len == 1 && s[0] == 't') {
    n = snprintf(buf, sizeof(buf), "%dt", term.row);
    decqsssend(1, buf, (size_t)n);
  } else if (len == 2 && s[0] == '$' && s[1] == '|') {
    n = snprintf(buf, sizeof(buf), "%d$|", term.col);
    decqsssend(1, buf, (size_t)n);
  } else if (len == 2 && s[0] == '"' && s[1] == 'q') {
    decqsssend(1, "0\"q", 3);
  } else if (len == 2 && s[0] == ' ' && s[1] == 'q') {
    n = snprintf(buf, sizeof(buf), "%d q", xgetcursor());
    decqsssend(1, buf, (size_t)n);
  } else {
    decqsssend(0, NULL, 0);
  }
}

static void dcsinvalid(void) {
  static const char msg[] = "\033P0+r\033\\";
  ttywrite(msg, sizeof(msg) - 1, 0);
}

static int xtvalid(const char *s, size_t len) {
  char name[ESC_BUF_SIZ];
  size_t start = 0, i;

  if (len == 0)
    return 0;
  for (i = 0; i <= len; i++) {
    if (i == len || s[i] == ';') {
      if (hexdecode(s + start, i - start, name, sizeof(name)) < 0)
        return 0;
      start = i + 1;
    }
  }
  return 1;
}

static void xtreply(const char *name, const char *value) {
  char out[1024];
  const char *prefix = value ? "\033P1+r" : "\033P0+r";
  size_t pos = 0, i;
  size_t namelen = strlen(name);
  size_t vallen = value ? strlen(value) : 0;

  if (namelen > (sizeof(out) - 8) / 2 ||
      (value && vallen > (sizeof(out) - 8 - 2 * namelen) / 2)) {
    ttywrite("\033P0+r\033\\", 7, 0);
    return;
  }
  memcpy(out, prefix, 5);
  pos = 5;
  for (i = 0; name[i]; i++)
    pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "%02X",
                            (unsigned char)name[i]);
  if (value) {
    out[pos++] = '=';
    for (i = 0; value[i]; i++)
      pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "%02X",
                              (unsigned char)value[i]);
  }
  out[pos++] = '\033';
  out[pos++] = '\\';
  ttywrite(out, pos, 0);
}

static void xtgettcap(const char *s, size_t len) {
  char name[ESC_BUF_SIZ];
  char num[32];
  const char *value;
  size_t start = 0, i, nlen;

  if (!xtvalid(s, len)) {
    dcsinvalid();
    return;
  }
  for (i = 0; i <= len; i++) {
    if (i != len && s[i] != ';')
      continue;
    nlen = i - start;
    hexdecode(s + start, nlen, name, sizeof(name));
    start = i + 1;
    value = NULL;
    if (!strcmp(name, "TN") || !strcmp(name, "name"))
      value = termname ? termname : "st";
    else if (!strcmp(name, "Co") || !strcmp(name, "colors"))
      value = "256";
    else if (!strcmp(name, "RGB") || !strcmp(name, "Tc") ||
             !strcmp(name, "Su"))
      value = "";
    else if (!strcmp(name, "Smulx"))
      value = "\033[4:%p1%dm";
    else if (!strcmp(name, "Setulc"))
      value = "\033[58:2::%p1%d:%p2%d:%p3%dm";
    else if (!strcmp(name, "kmous"))
      value = "\033[M";
    else if (!strcmp(name, "kbs"))
      value = "\177";
    else if (!strcmp(name, "smcup"))
      value = "\033[?1049h";
    else if (!strcmp(name, "rmcup"))
      value = "\033[?1049l";
    else if (!strcmp(name, "smkx"))
      value = "\033[?1h\033=";
    else if (!strcmp(name, "rmkx"))
      value = "\033[?1l\033>";
    else if (!strcmp(name, "cols")) {
      snprintf(num, sizeof(num), "%d", term.col);
      value = num;
    } else if (!strcmp(name, "lines")) {
      snprintf(num, sizeof(num), "%d", term.row);
      value = num;
    } else if (!strcmp(name, "Ms") &&
               (osc52 == OSC52_ONLY_COPY || osc52 == OSC52_COPY_PASTE))
      value = "\033]52;%p1%s;%p2%s\007";
    else if (!strcmp(name, "Se"))
      value = "\033[2 q";
    else if (!strcmp(name, "Ss"))
      value = "\033[%p1%d q";
    xtreply(name, value);
  }
}

static void dcsstring(const char *s, size_t len) {
  if (len >= 2 && s[0] == '$' && s[1] == 'q')
    decqss(s + 2, len - 2);
  else if (len >= 2 && s[0] == '+' && s[1] == 'q')
    xtgettcap(s + 2, len - 2);
  else {
    int rows = xsixel_dcs(s, len, term.c.x, term.line[term.c.y],
                          IS_SET(MODE_ALTSCREEN) ? 1 : 0);
    if (rows > 0) {
      int y = term.c.y + rows;
      LIMIT(y, 0, term.row - 1);
      tmoveto(0, y);
    }
  }
}

static void titlecopy(char *dst, const char *src) {
  size_t n = strlen(src);
  if (n >= TITLE_MAX)
    n = TITLE_MAX - 1;
  memcpy(dst, src, n);
  dst[n] = '\0';
}

static void title_reset(void) {
  const char *d = xdefaulttitle();
  titlecopy(win_title, d);
  titlecopy(icon_title, d);
  win_title_sp = 0;
  icon_title_sp = 0;
}

static void setwin_title(char *s) {
  titlecopy(win_title, s);
  xsettitle(s);
}

static void seticon_title(char *s) {
  titlecopy(icon_title, s);
  xseticontitle(s);
}

static void title_push(int which) {
  if (which == 0 || which == 1) {
    if (icon_title_sp >= TITLE_STACK_MAX)
      return;
  }
  if (which == 0 || which == 2) {
    if (win_title_sp >= TITLE_STACK_MAX)
      return;
  }
  if (which == 0 || which == 1)
    titlecopy(icon_title_stack[icon_title_sp++], icon_title);
  if (which == 0 || which == 2)
    titlecopy(win_title_stack[win_title_sp++], win_title);
}

static void title_pop(int which) {
  if (which == 0 || which == 1) {
    if (icon_title_sp <= 0)
      return;
  }
  if (which == 0 || which == 2) {
    if (win_title_sp <= 0)
      return;
  }
  if (which == 0 || which == 1)
    seticon_title(icon_title_stack[--icon_title_sp]);
  if (which == 0 || which == 2)
    setwin_title(win_title_stack[--win_title_sp]);
}

static void xtwinops(const int *args, int narg) {
  char buf[TITLE_MAX + 16];
  int op, n = 0, x = 0, y = 0, tw = 0, th = 0, cw = 0, ch = 0, w = 0, h = 0;

  op = narg > 0 ? args[0] : 0;
  switch (op) {
  case 11:
    ttywrite("\033[1t", 4, 0);
    break;
  case 13:
    if (xgetwinpos(&x, &y)) {
      n = snprintf(buf, sizeof(buf), "\033[3;%d;%dt", x, y);
      ttywrite(buf, (size_t)n, 0);
    }
    break;
  case 14:
    xgetwinpixels(&tw, &th, &cw, &ch);
    n = snprintf(buf, sizeof(buf), "\033[4;%d;%dt", th, tw);
    ttywrite(buf, (size_t)n, 0);
    break;
  case 15:
    xgetdisplaysize(&w, &h);
    n = snprintf(buf, sizeof(buf), "\033[5;%d;%dt", h, w);
    ttywrite(buf, (size_t)n, 0);
    break;
  case 16:
    xgetwinpixels(&tw, &th, &cw, &ch);
    n = snprintf(buf, sizeof(buf), "\033[6;%d;%dt", ch, cw);
    ttywrite(buf, (size_t)n, 0);
    break;
  case 18:
    n = snprintf(buf, sizeof(buf), "\033[8;%d;%dt", term.row, term.col);
    ttywrite(buf, (size_t)n, 0);
    break;
  case 19:
    n = snprintf(buf, sizeof(buf), "\033[9;%d;%dt", term.row, term.col);
    ttywrite(buf, (size_t)n, 0);
    break;
  case 20:
    n = snprintf(buf, sizeof(buf), "\033]L%s\033\\", icon_title);
    ttywrite(buf, (size_t)n, 0);
    break;
  case 21:
    n = snprintf(buf, sizeof(buf), "\033]l%s\033\\", win_title);
    ttywrite(buf, (size_t)n, 0);
    break;
  case 22:
  case 23: {
    int which = narg > 1 ? args[1] : 0;
    if (which < 0 || which > 2)
      break;
    if (op == 22)
      title_push(which);
    else
      title_pop(which);
    break;
  }
  default:
    break;
  }
}

void strhandle(void) {
  char *p = NULL, *dec;
  int j, narg, par;

  term.esc &= ~(ESC_STR_END | ESC_STR);
  strescseq.buf[strescseq.len] = '\0';
  if (strescseq.overflow) {
    fprintf(stderr, "erresc: string sequence too long (max %d bytes)\n",
            STR_BUF_MAX);
    return;
  }
  if (strescseq.type == ']' && strescseq.len >= 2 &&
      strescseq.buf[0] == '8' && strescseq.buf[1] == ';') {
    tosc8(strescseq.buf + 2);
    return;
  }
  if (strescseq.type == 'P') {
    dcsstring(strescseq.buf, strescseq.len);
    return;
  }
  strparse();
  par = (narg = strescseq.narg) ? atoi(strescseq.args[0]) : 0;

  switch (strescseq.type) {
  case ']': /* OSC -- Operating System Command */
    switch (par) {
    case 0:
      if (narg > 1) {
        setwin_title(strescseq.args[1]);
        seticon_title(strescseq.args[1]);
      }
      return;
    case 1:
      if (narg > 1)
        seticon_title(strescseq.args[1]);
      return;
    case 2:
      if (narg > 1)
        setwin_title(strescseq.args[1]);
      return;
    case 7:
    case 9:
    case 133:
    case 22:
      return;
    case 10: /* foreground */
    case 11: /* background */
    case 12: /* cursor color */
      if (narg > 1) {
        if (!strcmp(strescseq.args[1], "?")) {
          unsigned short r, g, b;
          char reply[64];
          if (!xgetdefaultcolor(par, &r, &g, &b)) {
            snprintf(reply, sizeof(reply), "\033]%d;rgb:%04x/%04x/%04x\a",
                     par, r, g, b);
            ttywrite(reply, strlen(reply), 0);
          }
        } else {
          xsetdefaultcolor(par, strescseq.args[1]);
        }
      }
      return;
    case 110: /* reset foreground */
    case 111: /* reset background */
    case 112: /* reset cursor color */
      xsetdefaultcolor(par, NULL);
      return;
    case 52: {
      char sel = 0;
      if (narg <= 2 || !xgetmode(MODE_FOCUSED))
        return;
      /* tmux sends an empty selector for the clipboard. */
      if (!strcmp(strescseq.args[1], "c") || !*strescseq.args[1])
        sel = 'c';
      else if (!strcmp(strescseq.args[1], "p"))
        sel = 'p';
      else if (!strcmp(strescseq.args[1], "s"))
        sel = 's';
      if (!sel)
        return;
      if (!strcmp(strescseq.args[2], "?")) {
        if (osc52 == OSC52_ONLY_PASTE || osc52 == OSC52_COPY_PASTE)
          xosc52read(sel);
        return;
      }
      if (osc52 == OSC52_ONLY_COPY || osc52 == OSC52_COPY_PASTE) {
        dec = base64dec(strescseq.args[2]);
        if (dec) {
          if (sel == 'c')
            xsetclipboard(dec);
          else
            xsetsel(dec);
        } else {
          fprintf(stderr, "erresc: invalid base64\n");
        }
      }
      return;
    }
    case 4: /* color set */
      if (narg < 3)
        break;
      p = strescseq.args[2];
      /* FALLTHROUGH */
    case 104: /* color reset, here p = NULL */
      j = (narg > 1) ? atoi(strescseq.args[1]) : -1;
      if (xsetcolorname(j, p)) {
        if (par == 104 && narg <= 1)
          return; /* color reset without parameter */
        fprintf(stderr, "erresc: invalid color j=%d, p=%s\n", j,
                p ? p : "(null)");
      } else {
        /*
         * TODO if defaultbg color is changed, borders
         * are dirty
         */
        redraw();
      }
      return;
    }
    break;
  case 'k': /* old title set compatibility */
    if (narg > 0)
      setwin_title(strescseq.args[0]);
    return;
  case 'P': /* DCS -- Device Control String */
  case '_': /* APC -- Application Program Command */
  case '^': /* PM -- Privacy Message */
    return;
  }

  fprintf(stderr, "erresc: unknown str ");
  strdump();
}

void strparse(void) {
  int c;
  char *p = strescseq.buf;

  strescseq.narg = 0;
  strescseq.buf[strescseq.len] = '\0';

  if (*p == '\0')
    return;

  while (strescseq.narg < STR_ARG_SIZ) {
    strescseq.args[strescseq.narg++] = p;
    while ((c = *p) != ';' && c != '\0')
      ++p;
    if (c == '\0')
      return;
    *p++ = '\0';
  }
}

void strdump(void) {
  size_t i;
  uint c;

  fprintf(stderr, "ESC%c", strescseq.type);
  for (i = 0; i < strescseq.len; i++) {
    c = strescseq.buf[i] & 0xff;
    if (c == '\0') {
      putc('\n', stderr);
      return;
    } else if (isprint(c)) {
      putc(c, stderr);
    } else if (c == '\n') {
      fprintf(stderr, "(\\n)");
    } else if (c == '\r') {
      fprintf(stderr, "(\\r)");
    } else if (c == 0x1b) {
      fprintf(stderr, "(\\e)");
    } else {
      fprintf(stderr, "(%02x)", c);
    }
  }
  fprintf(stderr, "ESC\\\n");
}

void strreset(void) {
  strescseq = (STREscape){
      .buf = xrealloc(strescseq.buf, STR_BUF_SIZ),
      .siz = STR_BUF_SIZ,
  };
}

void sendbreak(const Arg *arg) {
  if (tcsendbreak(cmdfd, 0))
    perror("Error sending break");
}

void tprinter(char *s, size_t len) {
  if (iofd != -1 && xwrite(iofd, s, len) < 0) {
    perror("Error writing to output file");
    close(iofd);
    iofd = -1;
  }
}

void toggleprinter(const Arg *arg) { term.mode ^= MODE_PRINT; }

void printscreen(const Arg *arg) { tdump(); }

void printsel(const Arg *arg) { tdumpsel(); }

void tdumpsel(void) {
  char *ptr;

  if ((ptr = getsel())) {
    tprinter(ptr, strlen(ptr));
    free(ptr);
  }
}

void tdumpline(int n) {
  char buf[UTF_SIZ];
  const Glyph *bp, *end;

  bp = &term.line[n][0];
  end = &bp[MIN(tlinelen(n), term.col) - 1];
  if (bp != end || bp->u != ' ') {
    for (; bp <= end; ++bp)
      tprinter(buf, utf8encode(bp->u, buf));
  }
  tprinter("\n", 1);
}

void tdump(void) {
  int i;

  for (i = 0; i < term.row; ++i)
    tdumpline(i);
}

void tputtab(int n) {
  uint x = term.c.x;

  if (n > 0) {
    while (x < term.col && n--)
      for (++x; x < term.col && !term.tabs[x]; ++x)
        /* nothing */;
  } else if (n < 0) {
    while (x > 0 && n++)
      for (--x; x > 0 && !term.tabs[x]; --x)
        /* nothing */;
  }
  term.c.x = LIMIT(x, 0, term.col - 1);
}

void tdefutf8(char ascii) {
  if (ascii == 'G')
    term.mode |= MODE_UTF8;
  else if (ascii == '@')
    term.mode &= ~MODE_UTF8;
}

void tdeftran(char ascii) {
  static char cs[] = "0B";
  static int vcs[] = {CS_GRAPHIC0, CS_USA};
  char *p;

  if ((p = strchr(cs, ascii)) == NULL) {
    fprintf(stderr, "esc unhandled charset: ESC ( %c\n", ascii);
  } else {
    term.trantbl[term.icharset] = vcs[p - cs];
  }
}

void tdectest(char c) {
  int x, y;

  if (c == '8') { /* DEC screen alignment test. */
    for (x = 0; x < term.col; ++x) {
      for (y = 0; y < term.row; ++y)
        tsetchar('E', &term.c.attr, x, y, 1);
    }
  }
}

void tstrsequence(uchar c) {
  switch (c) {
  case 0x90: /* DCS -- Device Control String */
    c = 'P';
    break;
  case 0x9f: /* APC -- Application Program Command */
    c = '_';
    break;
  case 0x9e: /* PM -- Privacy Message */
    c = '^';
    break;
  case 0x9d: /* OSC -- Operating System Command */
    c = ']';
    break;
  }
  strreset();
  strescseq.type = c;
  term.esc |= ESC_STR;
}

void tcontrolcode(uchar ascii) {
  switch (ascii) {
  case '\t': /* HT */
    tputtab(1);
    return;
  case '\b': /* BS */
    tmoveto(term.c.x - 1, term.c.y);
    return;
  case '\r': /* CR */
    tmoveto(0, term.c.y);
    return;
  case '\f': /* LF */
  case '\v': /* VT */
  case '\n': /* LF */
    /* go to first col if the mode is set */
    tnewline(IS_SET(MODE_CRLF));
    return;
  case '\a': /* BEL */
    if (term.esc & ESC_STR_END) {
      /* backwards compatibility to xterm */
      strhandle();
    } else {
      xbell();
    }
    break;
  case '\033': /* ESC */
    csireset();
    term.esc &= ~(ESC_CSI | ESC_ALTCHARSET | ESC_TEST);
    term.esc |= ESC_START;
    return;
  case '\016': /* SO (LS1 -- Locking shift 1) */
  case '\017': /* SI (LS0 -- Locking shift 0) */
    term.charset = 1 - (ascii - '\016');
    return;
  case '\032': /* SUB */
    tsetchar('?', &term.c.attr, term.c.x, term.c.y, 1);
    /* FALLTHROUGH */
  case '\030': /* CAN */
    csireset();
    term.esc = 0;
    return;
  case '\005': /* ENQ (IGNORED) */
  case '\000': /* NUL (IGNORED) */
  case '\021': /* XON (IGNORED) */
  case '\023': /* XOFF (IGNORED) */
  case 0177:   /* DEL (IGNORED) */
    return;
  case 0x80: /* TODO: PAD */
  case 0x81: /* TODO: HOP */
  case 0x82: /* TODO: BPH */
  case 0x83: /* TODO: NBH */
  case 0x84: /* TODO: IND */
    break;
  case 0x85:     /* NEL -- Next line */
    tnewline(1); /* always go to first col */
    break;
  case 0x86: /* TODO: SSA */
  case 0x87: /* TODO: ESA */
    break;
  case 0x88: /* HTS -- Horizontal tab stop */
    term.tabs[term.c.x] = 1;
    break;
  case 0x89: /* TODO: HTJ */
  case 0x8a: /* TODO: VTS */
  case 0x8b: /* TODO: PLD */
  case 0x8c: /* TODO: PLU */
  case 0x8d: /* TODO: RI */
  case 0x8e: /* TODO: SS2 */
  case 0x8f: /* TODO: SS3 */
  case 0x91: /* TODO: PU1 */
  case 0x92: /* TODO: PU2 */
  case 0x93: /* TODO: STS */
  case 0x94: /* TODO: CCH */
  case 0x95: /* TODO: MW */
  case 0x96: /* TODO: SPA */
  case 0x97: /* TODO: EPA */
  case 0x98: /* TODO: SOS */
  case 0x99: /* TODO: SGCI */
    break;
  case 0x9a: /* DECID -- Identify Terminal */
    ttywrite(vtiden, strlen(vtiden), 0);
    break;
  case 0x9b: /* CSI */
    csireset();
    term.esc = ESC_START | ESC_CSI;
    return;
  case 0x9c: /* ST */
    if (term.esc & ESC_STR_END) {
      strhandle();
      term.esc &= ~(ESC_STR_END | ESC_STR);
    }
    return;
  case 0x90: /* DCS -- Device Control String */
  case 0x9d: /* OSC -- Operating System Command */
  case 0x9e: /* PM -- Privacy Message */
  case 0x9f: /* APC -- Application Program Command */
    tstrsequence(ascii);
    return;
  }
  /* only CAN, SUB, \a and C1 chars interrupt a sequence */
  term.esc &= ~(ESC_STR_END | ESC_STR);
}

/*
 * returns 1 when the sequence is finished and it hasn't to read
 * more characters for this sequence, otherwise 0
 */
int eschandle(uchar ascii) {
  switch (ascii) {
  case '[':
    term.esc |= ESC_CSI;
    return 0;
  case '#':
    term.esc |= ESC_TEST;
    return 0;
  case '%':
    term.esc |= ESC_UTF8;
    return 0;
  case 'P': /* DCS -- Device Control String */
  case '_': /* APC -- Application Program Command */
  case '^': /* PM -- Privacy Message */
  case ']': /* OSC -- Operating System Command */
  case 'k': /* old title set compatibility */
    tstrsequence(ascii);
    return 0;
  case 'n': /* LS2 -- Locking shift 2 */
  case 'o': /* LS3 -- Locking shift 3 */
    term.charset = 2 + (ascii - 'n');
    break;
  case '(': /* GZD4 -- set primary charset G0 */
  case ')': /* G1D4 -- set secondary charset G1 */
  case '*': /* G2D4 -- set tertiary charset G2 */
  case '+': /* G3D4 -- set quaternary charset G3 */
    term.icharset = ascii - '(';
    term.esc |= ESC_ALTCHARSET;
    return 0;
  case 'D': /* IND -- Linefeed */
    if (term.c.y == term.bot) {
      tscrollup(term.top, 1, 1);
    } else {
      tmoveto(term.c.x, term.c.y + 1);
    }
    break;
  case 'E':      /* NEL -- Next line */
    tnewline(1); /* always go to first col */
    break;
  case 'H': /* HTS -- Horizontal tab stop */
    term.tabs[term.c.x] = 1;
    break;
  case 'M': /* RI -- Reverse index */
    if (term.c.y == term.top) {
      tscrolldown(term.top, 1, 0);
    } else {
      tmoveto(term.c.x, term.c.y - 1);
    }
    break;
  case 'Z': /* DECID -- Identify Terminal */
    ttywrite(vtiden, strlen(vtiden), 0);
    break;
  case 'c': /* RIS -- Reset to initial state */
    treset();
    resettitle();
    xloadcols();
    break;
  case '=': /* DECPAM -- Application keypad */
    xsetmode(1, MODE_APPKEYPAD);
    break;
  case '>': /* DECPNM -- Normal keypad */
    xsetmode(0, MODE_APPKEYPAD);
    break;
  case '7': /* DECSC -- Save Cursor */
    tcursor(CURSOR_SAVE);
    break;
  case '8': /* DECRC -- Restore Cursor */
    tcursor(CURSOR_LOAD);
    break;
  case '\\': /* ST -- String Terminator */
    if (term.esc & ESC_STR_END)
      strhandle();
    break;
  default:
    fprintf(stderr, "erresc: unknown sequence ESC 0x%02X '%c'\n", (uchar)ascii,
            isprint(ascii) ? ascii : '.');
    break;
  }
  return 1;
}

void tputc(Rune u) {
  char c[UTF_SIZ];
  int control;
  int width, len;

  if (vi.pattern[0])
    vi.matches_valid = 0;
  control = ISCONTROL(u);
  if (u < 127 || !IS_SET(MODE_UTF8)) {
    c[0] = u;
    width = len = 1;
  } else {
    len = utf8encode(u, c);
    if (!control && (width = wcwidth(u)) == -1)
      width = 1;
  }

  if (IS_SET(MODE_PRINT))
    tprinter(c, len);

  /*
   * STR sequence must be checked before anything else
   * because it uses all following characters until it
   * receives a ESC, a SUB, a ST or any other C1 control
   * character.
   */
  if (term.esc & ESC_STR) {
    if (u == '\a' || u == 030 || u == 032 || u == 033 || ISCONTROLC1(u)) {
      term.esc &= ~(ESC_START | ESC_STR);
      term.esc |= ESC_STR_END;
      goto check_control_code;
    }
    if (strescseq.overflow)
      return;

    if (strescseq.len + len >= strescseq.siz) {
      if (strescseq.siz >= STR_BUF_MAX) {
        strescseq.overflow = 1;
        return;
      }
      if (strescseq.siz > (SIZE_MAX - UTF_SIZ) / 2)
        return;
      strescseq.siz *= 2;
      if (strescseq.siz > STR_BUF_MAX)
        strescseq.siz = STR_BUF_MAX;
      strescseq.buf = xrealloc(strescseq.buf, strescseq.siz);
    }

    memmove(&strescseq.buf[strescseq.len], c, len);
    strescseq.len += len;
    return;
  }

check_control_code:
  /*
   * Actions of control codes must be performed as soon they arrive
   * because they can be embedded inside a control sequence, and
   * they must not cause conflicts with sequences.
   */
  if (control) {
    tcontrolcode(u);
    /*
     * control codes are not shown ever
     */
    if (!term.esc)
      term.lastc = 0;
    return;
  } else if (term.esc & ESC_START) {
    if (term.esc & ESC_CSI) {
      csiescseq.buf[csiescseq.len++] = u;
      if (BETWEEN(u, 0x40, 0x7E) ||
          csiescseq.len >= sizeof(csiescseq.buf) - 1) {
        term.esc = 0;
        csiparse();
        csihandle();
      }
      return;
    } else if (term.esc & ESC_UTF8) {
      tdefutf8(u);
    } else if (term.esc & ESC_ALTCHARSET) {
      tdeftran(u);
    } else if (term.esc & ESC_TEST) {
      tdectest(u);
    } else {
      if (!eschandle(u))
        return;
      /* sequence already finished */
    }
    term.esc = 0;
    /*
     * All characters which form part of a sequence are not
     * printed
     */
    return;
  }
  if (selected(term.c.x, term.c.y))
    selclear();

  if (IS_SET(MODE_WRAP) && (term.c.state & CURSOR_WRAPNEXT)) {
    int wx = term.c.x;
    if ((term.line[term.c.y][wx].mode & ATTR_WIDE) && wx + 1 < term.col)
      wx++;
    term.line[term.c.y][wx].mode |= ATTR_WRAP;
    tnewline(1);
  }

  if (IS_SET(MODE_INSERT) && term.c.x + width < term.col)
    tinsertblank(width);

  if (term.c.x + width > term.col)
    tnewline(1);

  tsetchar(u, &term.c.attr, term.c.x, term.c.y, width);
  term.lastc = u;

  if (term.c.x + width < term.col) {
    tmoveto(term.c.x + width, term.c.y);
  } else {
    term.c.state |= CURSOR_WRAPNEXT;
  }
}

int twrite(const char *buf, int buflen, int show_ctrl) {
  int charsize;
  Rune u;
  int n;

  for (n = 0; n < buflen; n += charsize) {
    if (IS_SET(MODE_UTF8)) {
      /* process a complete utf8 char */
      charsize = utf8decode(buf + n, &u, buflen - n);
      if (charsize == 0)
        break;
    } else {
      u = buf[n] & 0xFF;
      charsize = 1;
    }
    if (show_ctrl && ISCONTROL(u)) {
      if (u & 0x80) {
        u &= 0x7f;
        tputc('^');
        tputc('[');
      } else if (u != '\n' && u != '\r' && u != '\t') {
        u ^= 0x40;
        tputc('^');
      }
    }
    tputc(u);
  }
  return n;
}

typedef struct {
  Glyph *cells;
  size_t ncells, capcells;
  struct RLogical {
    size_t off;
    int len;
    Line reuse;
  } *lines;
  int nlines, caplines;
} RFlat;

typedef struct {
  Line *rows;
  int nrows, caprows;
} RRows;

static void rblank(Glyph *g) {
  memset(g, 0, sizeof(*g));
  g->u = ' ';
  g->fg = defaultfg;
  g->bg = defaultbg;
}

/* All live rows share one allocation capacity, rounded up so small width
 * changes during a drag need no per-row reallocation. */
#define ROWCAP_STEP 32
static int rowcap;

static int rcapfor(int col) {
  return ((col + ROWCAP_STEP - 1) / ROWCAP_STEP) * ROWCAP_STEP;
}

static Line rnewrow(int col) {
  int x, cap = col > rowcap ? col : rowcap;
  Line line = xmalloc((size_t)cap * sizeof(Glyph));

  for (x = 0; x < col; x++)
    rblank(&line[x]);
  return line;
}

static void rflat_push(RFlat *f, Glyph g) {
  if (f->ncells == f->capcells) {
    size_t cap = f->capcells ? f->capcells * 2 : 1024;
    f->cells = xrealloc(f->cells, cap * sizeof(Glyph));
    f->capcells = cap;
  }
  f->cells[f->ncells++] = g;
}

static void rflat_endline(RFlat *f, size_t start) {
  if (f->nlines == f->caplines) {
    int cap = f->caplines ? f->caplines * 2 : 64;
    f->lines = xrealloc(f->lines, (size_t)cap * sizeof(*f->lines));
    f->caplines = cap;
  }
  f->lines[f->nlines].off = start;
  f->lines[f->nlines].len = (int)(f->ncells - start);
  f->lines[f->nlines].reuse = NULL;
  f->nlines++;
}

static void rflat_addreuse(RFlat *f, Line row, int len) {
  if (f->nlines == f->caplines) {
    int cap = f->caplines ? f->caplines * 2 : 64;
    f->lines = xrealloc(f->lines, (size_t)cap * sizeof(*f->lines));
    f->caplines = cap;
  }
  f->lines[f->nlines].off = f->ncells;
  f->lines[f->nlines].len = len;
  f->lines[f->nlines].reuse = row;
  f->nlines++;
}

static void rrow_add(RRows *rr, Line line) {
  if (rr->nrows == rr->caprows) {
    int cap = rr->caprows ? rr->caprows * 2 : 64;
    rr->rows = xrealloc(rr->rows, (size_t)cap * sizeof(Line));
    rr->caprows = cap;
  }
  rr->rows[rr->nrows++] = line;
}

static Line *rlegacy_resize(Line *old, int oldcol, int oldrow, int col, int row,
                            TCursor *cur, int capgrew) {
  int i, j, shift, keep, outn;
  Line *na, line;

  shift = cur->y >= row ? cur->y - row + 1 : 0;
  keep = oldrow - shift;
  if (keep > row)
    keep = row;
  na = xmalloc((size_t)row * sizeof(Line));
  outn = 0;
  for (i = shift; i < shift + keep; i++) {
    line = old[i];
    if (capgrew)
      line = xrealloc(line, (size_t)rowcap * sizeof(Glyph));
    for (j = oldcol; j < col; j++)
      tblankcell(&line[j], &term.c.attr);
    if (col < oldcol && (line[col - 1].mode & ATTR_WIDE))
      tblankcell(&line[col - 1], &term.c.attr);
    na[outn++] = line;
  }
  for (i = 0; i < oldrow; i++)
    if (i < shift || i >= shift + keep)
      free(old[i]);
  free(old);
  while (outn < row) {
    line = xmalloc((size_t)rowcap * sizeof(Glyph));
    for (j = 0; j < col; j++)
      tblankcell(&line[j], &term.c.attr);
    na[outn++] = line;
  }
  LIMIT(cur->x, 0, col - 1);
  LIMIT(cur->y, 0, row - 1);
  cur->state &= ~CURSOR_WRAPNEXT;
  return na;
}

void tresize(int col, int row) {
  int i, j, *bp;
  int oldcol = term.col, oldrow = term.row;
  int alt_active, pcx, pcy, oldwrap, new_wrapnext;
  int cur_line = -1, view_line = -1, cur_kind = 0, new_cursor_wrap = 0;
  size_t cur_off = 0, view_off = 0;
  int cur_line_ok = 0, view_line_ok = 0;
  int new_cursor_row = -1, new_cursor_col = -1, new_view_row = -1;
  int N, C, X, mid_start, mid_actual, final_start, screen_actual;
  int newhist, new_scr, cursor_y, oldscr, capgrew = 0;
  int nrows;
  size_t line_start = 0, lstart;
  int line_open = 0, len, x, r, combined;
  Line rowp, *old_primary, *old_alt_buf, *newscr, *newalt, *line, blankrow;
  RFlat f;
  RRows rr;
  TCursor *pc, *ac;
  Glyph g, d;
  char oldstate;

  if (col < 1 || row < 1) {
    fprintf(stderr, "tresize: error resizing to %dx%d\n", col, row);
    return;
  }

  if (oldrow == 0 || oldcol == 0) {
    rowcap = rcapfor(col);
    term.line = xmalloc((size_t)row * sizeof(Line));
    term.alt = xmalloc((size_t)row * sizeof(Line));
    for (i = 0; i < row; i++) {
      term.line[i] = rnewrow(col);
      term.alt[i] = rnewrow(col);
    }
    for (i = 0; i < HISTSIZE; i++)
      term.hist[i] = NULL;
    term.dirty = xmalloc((size_t)row * sizeof(*term.dirty));
    for (i = 0; i < row; i++)
      term.dirty[i] = 1;
    term.tabs = xmalloc((size_t)col * sizeof(*term.tabs));
    memset(term.tabs, 0, (size_t)col * sizeof(*term.tabs));
    term.col = col;
    term.row = row;
    histcount = 0;
    term.histi = 0;
    term.scr = 0;
    tsetscroll(0, row - 1);
    tmoveto(term.c.x, term.c.y);
    tfulldirt();
    return;
  }

  if (col == oldcol && row == oldrow) {
    xsixel_clear_all();
    tsetscroll(0, row - 1);
    LIMIT(term.c.x, 0, col - 1);
    LIMIT(term.c.y, 0, row - 1);
    term.c.state &= ~CURSOR_WRAPNEXT;
    vi.matches_valid = 0;
    vi.active_match = -1;
    tfulldirt();
    return;
  }

  xsixel_clear_all();
  selclear();
  vi.sel_active = 0;

  alt_active = IS_SET(MODE_ALTSCREEN);
  old_primary = alt_active ? term.alt : term.line;
  old_alt_buf = alt_active ? term.line : term.alt;
  pc = alt_active ? &savedc[0] : &term.c;
  ac = alt_active ? &term.c : &savedc[1];
  pcx = LIMIT(pc->x, 0, oldcol - 1);
  pcy = LIMIT(pc->y, 0, oldrow - 1);
  oldstate = pc->state;
  oldwrap = (oldstate & CURSOR_WRAPNEXT) != 0;
  oldscr = term.scr;
  if (oldscr < 0)
    oldscr = 0;
  if (oldscr > histcount)
    oldscr = histcount;

  if (col > rowcap) {
    rowcap = rcapfor(col);
    capgrew = 1;
  }
  blankrow = rnewrow(oldcol > col ? oldcol : col);
  memset(&f, 0, sizeof(f));
  memset(&rr, 0, sizeof(rr));
  combined = histcount + oldrow;

  if (col == oldcol) {
    /* Width unchanged: rows need no reflow, just repoint them. */
    rr.rows = xmalloc((size_t)combined * sizeof(Line));
    rr.caprows = rr.nrows = combined;
    for (i = 0; i < histcount; i++) {
      int slot = (term.histi - histcount + 1 + i + HISTSIZE) % HISTSIZE;
      rr.rows[i] = term.hist[slot];
      term.hist[slot] = NULL;
    }
    for (i = 0; i < oldrow; i++) {
      rr.rows[histcount + i] = old_primary[i];
      old_primary[i] = NULL;
    }
    new_cursor_row = histcount + pcy;
    new_cursor_col = pcx;
    if (oldwrap) {
      Glyph *cg = &rr.rows[histcount + pcy][pcx];
      int at_edge = col == 1 || pcx == col - 1 ||
                    ((cg->mode & ATTR_WIDE) && pcx == col - 2);
      if (at_edge) {
        new_cursor_wrap = 1;
      } else {
        new_cursor_col += (cg->mode & ATTR_WIDE) ? 2 : 1;
        if (new_cursor_col >= col)
          new_cursor_col = col - 1;
      }
    }
    if (!alt_active && oldscr > 0)
      new_view_row = histcount - oldscr;
  } else
  for (r = 0; r < combined; r++) {
    Line *srcslot;
    int fresh_line, is_wrapped;

    if (r < histcount) {
      int slot = (term.histi - histcount + 1 + r + HISTSIZE) % HISTSIZE;
      rowp = term.hist[slot];
      srcslot = &term.hist[slot];
    } else {
      rowp = old_primary[r - histcount];
      srcslot = &old_primary[r - histcount];
    }

    fresh_line = !line_open;
    is_wrapped = (rowp[oldcol - 1].mode & ATTR_WRAP) != 0;
    if (fresh_line) {
      line_start = f.ncells;
      line_open = 1;
    }
    lstart = f.ncells;
    if (!alt_active && oldscr > 0 && r == histcount - oldscr) {
      view_line = f.nlines;
      view_off = lstart - line_start;
      view_line_ok = 1;
    }

    if (is_wrapped) {
      len = oldcol;
      while (len > 0 && (rowp[len - 1].mode & ATTR_PAD))
        len--;
    } else {
      len = oldcol;
      while (len > 0 && !(rowp[len - 1].mode & ATTR_OCCUPIED))
        len--;
    }
    if (r == histcount + pcy) {
      cur_line = f.nlines;
      cur_line_ok = 1;
      if (oldwrap) {
        /* Cursor is displayed on the last written cell while wrap is pending. */
        cur_kind = 1;
        if (len < pcx + 1)
          len = pcx + 1;
        cur_off = (lstart - line_start) + (size_t)pcx;
      } else if (pcx < len) {
        cur_kind = 1;
        cur_off = (lstart - line_start) + (size_t)pcx;
      } else {
        /* Cursor is an insertion point; pad only up to (not including) it. */
        cur_kind = 2;
        if (len < pcx)
          len = pcx;
        cur_off = (lstart - line_start) + (size_t)pcx;
      }
    }

    if (fresh_line && !is_wrapped && len <= col) {
      int xx, tailn = (col < oldcol ? col : oldcol) - len;
      Line rline = rowp;

      if (capgrew)
        rline = xrealloc(rline, (size_t)rowcap * sizeof(Glyph));
      if (col > oldcol)
        memcpy(&rline[oldcol], blankrow,
               (size_t)(col - oldcol) * sizeof(Glyph));
      *srcslot = NULL;
      for (xx = 0; xx < len;) {
        Glyph *cg = &rline[xx];
        uint mode = cg->mode;

        if ((mode & (ATTR_OCCUPIED | ATTR_WRAP | ATTR_PAD | ATTR_WIDE |
                     ATTR_WDUMMY)) == ATTR_OCCUPIED) {
          xx++;
        } else if (mode & ATTR_WIDE) {
          if (xx + 1 < len && (rline[xx + 1].mode & ATTR_WDUMMY)) {
            cg->mode &= ~(ATTR_WRAP | ATTR_PAD | ATTR_WDUMMY);
            cg->mode |= ATTR_WIDE | ATTR_OCCUPIED;
            rline[xx + 1].mode &= ~(ATTR_WRAP | ATTR_PAD | ATTR_WIDE);
            rline[xx + 1].mode |= ATTR_WDUMMY | ATTR_OCCUPIED;
            xx += 2;
          } else {
            cg->mode = ATTR_OCCUPIED;
            cg->u = ' ';
            cg->link = 0;
            xx++;
          }
        } else if (mode & ATTR_WDUMMY) {
          cg->mode = ATTR_OCCUPIED;
          cg->u = ' ';
          cg->link = 0;
          xx++;
        } else {
          cg->mode &= ~(ATTR_WRAP | ATTR_PAD);
          cg->mode |= ATTR_OCCUPIED;
          xx++;
        }
      }
      if (tailn > 0 &&
          memcmp(&rline[len], blankrow, (size_t)tailn * sizeof(Glyph)) != 0)
        memcpy(&rline[len], blankrow, (size_t)tailn * sizeof(Glyph));
      rflat_addreuse(&f, rline, len);
      line_open = 0;
      continue;
    }

    for (x = 0; x < len;) {
      g = rowp[x];
      if (g.mode & ATTR_WIDE) {
        if (x + 1 < len && (rowp[x + 1].mode & ATTR_WDUMMY)) {
          d = rowp[x + 1];
          g.mode &= ~(ATTR_WRAP | ATTR_PAD | ATTR_WDUMMY);
          g.mode |= ATTR_WIDE | ATTR_OCCUPIED;
          d.mode &= ~(ATTR_WRAP | ATTR_PAD | ATTR_WIDE);
          d.mode |= ATTR_WDUMMY | ATTR_OCCUPIED;
          rflat_push(&f, g);
          rflat_push(&f, d);
          x += 2;
        } else {
          g.mode = ATTR_OCCUPIED;
          g.u = ' ';
          g.link = 0;
          rflat_push(&f, g);
          x++;
        }
      } else if (g.mode & ATTR_WDUMMY) {
        g.mode = ATTR_OCCUPIED;
        g.u = ' ';
        g.link = 0;
        rflat_push(&f, g);
        x++;
      } else {
        g.mode &= ~(ATTR_WRAP | ATTR_PAD);
        g.mode |= ATTR_OCCUPIED;
        rflat_push(&f, g);
        x++;
      }
    }
    if (!is_wrapped) {
      rflat_endline(&f, line_start);
      line_open = 0;
    }
  }
  if (line_open)
    rflat_endline(&f, line_start);

  for (i = 0; i < f.nlines; i++) {
    size_t off = f.lines[i].off;
    int s = f.lines[i].len;
    int target_cur = cur_line_ok && cur_line == i;
    int target_view = view_line_ok && view_line == i;
    int row_idx;
    Line out;

    if (f.lines[i].reuse) {
      Line rline = f.lines[i].reuse;

      if (target_view)
        new_view_row = rr.nrows;
      rrow_add(&rr, rline);
      row_idx = rr.nrows - 1;
      if (target_cur) {
        new_cursor_row = row_idx;
        if (cur_kind == 1) {
          new_cursor_col = cur_off < (size_t)col ? (int)cur_off : col - 1;
        } else if (cur_off < (size_t)col) {
          new_cursor_col = (int)cur_off;
        } else {
          new_cursor_col = (col > 1 && (rline[col - 1].mode & ATTR_WDUMMY))
                               ? col - 2
                               : col - 1;
          new_cursor_wrap = 1;
        }
      }
      continue;
    }

    if (target_view)
      new_view_row = rr.nrows;
    rrow_add(&rr, rnewrow(col));
    row_idx = rr.nrows - 1;
    out = rr.rows[row_idx];
    j = 0;
    x = 0;
    while (j < s) {
      int wide;
      Glyph *c;

      if (x == col) {
        out[col - 1].mode |= ATTR_WRAP;
        rrow_add(&rr, rnewrow(col));
        row_idx = rr.nrows - 1;
        out = rr.rows[row_idx];
        x = 0;
      }
      c = &f.cells[off + j];
      wide = (c->mode & ATTR_WIDE) && j + 1 < s &&
             (f.cells[off + j + 1].mode & ATTR_WDUMMY);
      if (col == 1 && wide) {
        if (target_cur && cur_kind == 1 &&
            (cur_off == (size_t)j || cur_off == (size_t)(j + 1))) {
          new_cursor_row = row_idx;
          new_cursor_col = x;
        }
        if (target_view &&
            (view_off == (size_t)j || view_off == (size_t)(j + 1)))
          new_view_row = row_idx;
        g = *c;
        g.mode &= ~(ATTR_WIDE | ATTR_WDUMMY | ATTR_WRAP | ATTR_PAD);
        g.mode |= ATTR_OCCUPIED;
        g.u = ' ';
        g.link = 0;
        out[x] = g;
        x++;
        j += 2;
        continue;
      }
      if (wide && x + 2 > col) {
        tblankcell(&out[x], &term.c.attr);
        out[x].mode = ATTR_PAD | ATTR_WRAP;
        rrow_add(&rr, rnewrow(col));
        row_idx = rr.nrows - 1;
        out = rr.rows[row_idx];
        x = 0;
      }
      if (wide) {
        g = c[0];
        d = c[1];
        g.mode &= ~(ATTR_WRAP | ATTR_PAD | ATTR_WDUMMY);
        g.mode |= ATTR_WIDE | ATTR_OCCUPIED;
        d.mode &= ~(ATTR_WRAP | ATTR_PAD | ATTR_WIDE);
        d.mode |= ATTR_WDUMMY | ATTR_OCCUPIED;
        if (target_cur && cur_kind == 1 && cur_off == (size_t)j) {
          new_cursor_row = row_idx;
          new_cursor_col = x;
        } else if (target_cur && cur_kind == 1 &&
                   cur_off == (size_t)(j + 1)) {
          new_cursor_row = row_idx;
          new_cursor_col = x + 1;
        }
        if (target_view &&
            (view_off == (size_t)j || view_off == (size_t)(j + 1)))
          new_view_row = row_idx;
        out[x] = g;
        out[x + 1] = d;
        x += 2;
        j += 2;
      } else {
        g = *c;
        g.mode &= ~(ATTR_WRAP | ATTR_PAD | ATTR_WIDE | ATTR_WDUMMY);
        g.mode |= ATTR_OCCUPIED;
        if (target_cur && cur_kind == 1 && cur_off == (size_t)j) {
          new_cursor_row = row_idx;
          new_cursor_col = x;
        }
        if (target_view && view_off == (size_t)j)
          new_view_row = row_idx;
        out[x] = g;
        x++;
        j++;
      }
    }
    if (target_cur && cur_kind == 2 && new_cursor_row < 0) {
      new_cursor_row = row_idx;
      if (x < col) {
        new_cursor_col = x;
      } else {
        new_cursor_col = (col > 1 && (out[col - 1].mode & ATTR_WDUMMY))
                             ? col - 2
                             : col - 1;
        new_cursor_wrap = 1;
      }
    } else if (target_cur && new_cursor_row < 0) {
      new_cursor_row = row_idx;
      new_cursor_col = x < col ? x : 0;
      new_cursor_wrap = 0;
    }
  }

  N = rr.nrows;
  if (new_cursor_row < 0) {
    new_cursor_row = 0;
    new_cursor_col = 0;
  }
  if (new_cursor_row >= N)
    new_cursor_row = N - 1;
  if (new_cursor_col < 0)
    new_cursor_col = 0;
  if (new_cursor_col >= col)
    new_cursor_col = col - 1;
  if (oldwrap && cur_kind == 1) {
    Glyph *cg = &rr.rows[new_cursor_row][new_cursor_col];
    int at_edge = col == 1 || new_cursor_col == col - 1 ||
                  ((cg->mode & ATTR_WIDE) && new_cursor_col == col - 2);
    if (at_edge) {
      new_cursor_wrap = 1;
    } else {
      new_cursor_col += (cg->mode & ATTR_WIDE) ? 2 : 1;
      if (new_cursor_col >= col)
        new_cursor_col = col - 1;
      new_cursor_wrap = 0;
    }
  }
  C = new_cursor_row;
  X = new_cursor_col;
  if (N >= oldrow) {
    mid_start = N - oldrow;
    if (C < mid_start)
      mid_start = C;
    mid_actual = oldrow;
  } else {
    mid_start = 0;
    mid_actual = N;
  }
  if (row > oldrow) {
    int delta = row - oldrow;
    int reveal = MIN(delta, MIN(mid_start, HISTSIZE));
    final_start = mid_start - reveal;
    screen_actual = MIN(row, reveal + mid_actual);
  } else if (row < oldrow) {
    int cy_mid = C - mid_start;
    if (cy_mid < row) {
      final_start = mid_start;
      screen_actual = MIN(row, mid_actual);
    } else {
      int moved = cy_mid - row + 1;
      final_start = mid_start + moved;
      screen_actual = row;
    }
  } else {
    final_start = mid_start;
    screen_actual = MIN(row, mid_actual);
  }
  newhist = MIN(final_start, HISTSIZE);
  cursor_y = C - final_start;
  LIMIT(cursor_y, 0, row - 1);

  new_wrapnext = new_cursor_wrap;

  new_scr = 0;
  if (alt_active) {
    new_scr = oldscr;
    LIMIT(new_scr, 0, newhist);
  } else if (oldscr > 0 && new_view_row >= 0) {
    if (new_view_row < final_start) {
      new_scr = final_start - new_view_row;
      LIMIT(new_scr, 0, newhist);
    }
  }

  /* Free old primary and history lines; flat copy holds their content. */
  for (i = 0; i < oldrow; i++)
    free(old_primary[i]);
  free(old_primary);
  for (i = 0; i < HISTSIZE; i++) {
    free(term.hist[i]);
    term.hist[i] = NULL;
  }

  /* Rebuild history ring with newest at ring position zero. */
  term.histi = 0;
  for (i = 0; i < newhist; i++) {
    int slot = (HISTSIZE - newhist + 1 + i) % HISTSIZE;
    term.hist[slot] = rr.rows[final_start - newhist + i];
  }
  /* Build primary screen. */
  newscr = xmalloc((size_t)row * sizeof(Line));
  for (i = 0; i < screen_actual; i++)
    newscr[i] = rr.rows[final_start + i];
  for (; i < row; i++)
    newscr[i] = rnewrow(col);

  /* Alternate screen keeps the old truncate/pad resize behavior. */
  newalt = rlegacy_resize(old_alt_buf, oldcol, oldrow, col, row, ac, capgrew);

  /* Discard unplaced reflow rows and temporary buffers. */
  for (i = 0; i < rr.nrows; i++) {
    if (i >= final_start && i < final_start + screen_actual)
      continue;
    if (i >= final_start - newhist && i < final_start)
      continue;
    free(rr.rows[i]);
  }
  free(rr.rows);
  free(f.cells);
  free(f.lines);
  free(blankrow);

  if (alt_active) {
    term.alt = newscr;
    term.line = newalt;
  } else {
    term.line = newscr;
    term.alt = newalt;
  }

  term.dirty = xrealloc(term.dirty, (size_t)row * sizeof(*term.dirty));
  for (i = 0; i < row; i++)
    term.dirty[i] = 1;
  term.tabs = xrealloc(term.tabs, (size_t)col * sizeof(*term.tabs));
  if (col > oldcol) {
    bp = term.tabs + oldcol;
    memset(bp, 0, sizeof(*term.tabs) * (size_t)(col - oldcol));
    while (--bp > term.tabs && !*bp)
      /* nothing */;
    for (bp += tabspaces; bp < term.tabs + col; bp += tabspaces)
      *bp = 1;
  }

  term.col = col;
  term.row = row;
  histcount = newhist;
  term.scr = new_scr;
  LIMIT(vi.gx, 0, term.col - 1);
  LIMIT(vi.gy, HISTSIZE - histcount, HISTSIZE + term.row - 1);
  LIMIT(vi.sel_gx, 0, term.col - 1);
  LIMIT(vi.sel_gy, HISTSIZE - histcount, HISTSIZE + term.row - 1);
  LIMIT(vi.saved_gx, 0, term.col - 1);
  LIMIT(vi.saved_gy, HISTSIZE - histcount, HISTSIZE + term.row - 1);
  LIMIT(vi.saved_scr, 0, histcount);
  LIMIT(term.scr, 0, histcount);
  vi.matches_valid = 0;
  vi.active_match = -1;
  tsetscroll(0, row - 1);

  pc->x = X;
  pc->y = cursor_y;
  pc->state = (oldstate & ~CURSOR_WRAPNEXT) |
              (new_wrapnext ? CURSOR_WRAPNEXT : 0);
  if (alt_active) {
    LIMIT(term.c.x, 0, col - 1);
    LIMIT(term.c.y, 0, row - 1);
    LIMIT(savedc[1].x, 0, col - 1);
    LIMIT(savedc[1].y, 0, row - 1);
    savedc[1].state &= ~CURSOR_WRAPNEXT;
  } else {
    LIMIT(savedc[0].x, 0, col - 1);
    LIMIT(savedc[0].y, 0, row - 1);
    savedc[0].state &= ~CURSOR_WRAPNEXT;
  }
  LIMIT(term.ocx, 0, col - 1);
  LIMIT(term.ocy, 0, row - 1);
  tfulldirt();
}

void resettitle(void) {
  title_reset();
  xsettitle(NULL);
  xseticontitle(NULL);
}

void drawregion(int x1, int y1, int x2, int y2) {
  int y;

  for (y = y1; y < y2; y++) {
    if (!term.dirty[y])
      continue;

    term.dirty[y] = 0;
    xdrawline(TLINE(y), x1, y, x2);
  }
}

void draw(void) {
  static Line *vis;
  static int viscap;
  int cx = term.c.x, ocx = term.ocx, ocy = term.ocy;
  int vx, vy, y;
  Line vline;

  if (!xstartdraw())
    return;
  if (term.row > viscap) {
    vis = xrealloc(vis, term.row * sizeof(Line));
    viscap = term.row;
  }

  /* adjust cursor position */
  LIMIT(term.ocx, 0, term.col - 1);
  LIMIT(term.ocy, 0, term.row - 1);
  if (term.line[term.ocy][term.ocx].mode & ATTR_WDUMMY)
    term.ocx--;
  if (term.line[term.c.y][cx].mode & ATTR_WDUMMY)
    cx--;

  if (!vi.matches_valid && vi.pattern[0]) {
    if (virebuildtimeout() == 0) {
      int repaint = vi.rebuild_deferred;
      virebuildmatches();
      if (repaint)
        tfulldirt();
    } else {
      vi.rebuild_deferred = 1;
    }
  }
  drawregion(0, 0, term.col, term.row);
  vidrawprompt();
  for (y = 0; y < term.row; y++)
    vis[y] = TLINE(y);
  if (vicursor(&vx, &vy, &vline)) {
    xdrawline(vline, 0, vy, term.col);
    xsixel_draw(IS_SET(MODE_ALTSCREEN) ? 1 : 0, vis, term.row);
    xdrawcursor(vx, vy, vline[vx]);
  } else if (term.scr == 0) {
    xdrawline(term.line[term.ocy], 0, term.ocy, term.col);
    xsixel_draw(IS_SET(MODE_ALTSCREEN) ? 1 : 0, vis, term.row);
    xdrawcursor(cx, term.c.y, term.line[term.c.y][cx]);
  } else {
    xsixel_draw(IS_SET(MODE_ALTSCREEN) ? 1 : 0, vis, term.row);
  }
  term.ocx = cx;
  term.ocy = term.c.y;
  xfinishdraw();
  if (ocx != term.ocx || ocy != term.ocy)
    xximspot(term.ocx, term.ocy);
}

void redraw(void) {
  tfulldirt();
  draw();
}

void tsetcolor(int row, int start, int end, uint32_t fg, uint32_t bg) {
  int i = start;
  for (; i < end; ++i) {
    term.line[row][i].fg = fg;
    term.line[row][i].bg = bg;
  }
}

char *findlastany(char *str, const char **find, size_t len) {
  char *found = NULL;
  int i = 0;
  for (found = str + strlen(str) - 1; found >= str; --found) {
    for (i = 0; i < len; i++) {
      if (strncmp(found, find[i], strlen(find[i])) == 0) {
        return found;
      }
    }
  }

  return NULL;
}

/*
** Select and copy the previous url on screen (do nothing if there's no url).
**
** FIXME: doesn't handle urls that span multiple lines; will need to add support
**        for multiline "getsel()" first
*/
void copyurl(const Arg *arg) {
  /* () and [] can appear in urls, but excluding them here will reduce false
   * positives when figuring out where a given url ends.
   */
  static char URLCHARS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                           "abcdefghijklmnopqrstuvwxyz"
                           "0123456789-._~:/?#@!$&'*+,;=%";

  static const char *URLSTRINGS[] = {"http://", "https://"};

  /* remove highlighting from previous selection if any */
  if (sel.ob.x >= 0 && sel.oe.x >= 0)
    tsetcolor(sel.nb.y, sel.ob.x, sel.oe.x + 1, defaultfg, defaultbg);

  int i = 0, row = 0, /* row of current URL */
      col = 0,        /* column of current URL start */
      colend = 0,     /* column of last occurrence */
      passes = 0;     /* how many rows have been scanned */

  char *linestr = xmalloc((size_t)term.col * UTF_SIZ + 1);
  int *colmap = xmalloc(((size_t)term.col * UTF_SIZ + 1) * sizeof(int));
  char *match = NULL;

  row = (sel.ob.x >= 0 && sel.nb.y > 0) ? sel.nb.y : term.bot;
  LIMIT(row, term.top, term.bot);

  colend = (sel.ob.x >= 0 && sel.nb.y > 0) ? sel.nb.x : term.col;
  LIMIT(colend, 0, term.col);

  /*
  ** Scan from (term.bot,term.col) to (0,0) and find
  ** next occurrance of a URL
  */
  while (passes != term.bot + 2) {
    /* Read in each column of every row until
    ** we hit previous occurrence of URL
    */
    for (col = 0, i = 0; col < colend; ++col) {
      Rune u;
      char tmp[UTF_SIZ];
      size_t n, j;

      if (term.line[row][col].mode & ATTR_WDUMMY)
        continue;
      u = term.line[row][col].u ? term.line[row][col].u : ' ';
      n = utf8encode(u, tmp);
      for (j = 0; j < n; j++) {
        linestr[i] = tmp[j];
        colmap[i] = col;
        i++;
      }
    }
    linestr[i] = '\0';
    colmap[i] = colend;

    if ((match = findlastany(linestr, URLSTRINGS,
                             sizeof(URLSTRINGS) / sizeof(URLSTRINGS[0]))))
      break;

    if (--row < term.top)
      row = term.bot;

    colend = term.col;
    passes++;
  };

  if (match) {
    size_t startoff = (size_t)(match - linestr);
    size_t endoff = startoff;
    int startcol, endcol;

    while (linestr[endoff] && strchr(URLCHARS, linestr[endoff]))
      endoff++;
    startcol = colmap[startoff];
    endcol = colmap[endoff - 1];

    /* must happen before trim */
    selclear();
    sel.ob.x = startcol;

    /* highlight selection by inverting terminal colors */
    tsetcolor(row, startcol, endcol + 1, defaultbg, defaultfg);

    /* select and copy */
    sel.mode = 1;
    sel.type = SEL_REGULAR;
    sel.oe.x = endcol;
    sel.ob.y = sel.oe.y = row;
    selnormalize();
    tsetdirt(sel.nb.y, sel.ne.y);
    xsetsel(getsel());
    xclipcopy();
  }

  free(colmap);
  free(linestr);
}

#define FEATURE(c1, c2, c3, c4)                                                \
  {                                                                            \
    .tag = HB_TAG(c1, c2, c3, c4), .value = 1,                                 \
    .start = HB_FEATURE_GLOBAL_START, .end = HB_FEATURE_GLOBAL_END             \
  }

void hbtransformsegment(XftFont *xfont, const Glyph *string,
                        hb_codepoint_t *codepoints, int start, int length);
hb_font_t *hbfindfont(XftFont *match);

typedef struct {
  XftFont *match;
  hb_font_t *font;
} HbFontMatch;

static int hbfontslen = 0;
static HbFontMatch *hbfontcache = NULL;

/*
 * Poplulate the array with a list of font features, wrapped in FEATURE macro,
 * e. g.
 * FEATURE('c', 'a', 'l', 't'), FEATURE('d', 'l', 'i', 'g')
 */
hb_feature_t features[] = {};

void hbunloadfonts() {
  for (int i = 0; i < hbfontslen; i++) {
    hb_font_destroy(hbfontcache[i].font);
    XftUnlockFace(hbfontcache[i].match);
  }

  if (hbfontcache != NULL) {
    free(hbfontcache);
    hbfontcache = NULL;
  }
  hbfontslen = 0;
}

hb_font_t *hbfindfont(XftFont *match) {
  for (int i = 0; i < hbfontslen; i++) {
    if (hbfontcache[i].match == match)
      return hbfontcache[i].font;
  }

  /* Font not found in cache, caching it now. */
  hbfontcache = realloc(hbfontcache, sizeof(HbFontMatch) * (hbfontslen + 1));
  FT_Face face = XftLockFace(match);
  hb_font_t *font = hb_ft_font_create(face, NULL);
  if (font == NULL)
    die("Failed to load Harfbuzz font.");

  hbfontcache[hbfontslen].match = match;
  hbfontcache[hbfontslen].font = font;
  hbfontslen += 1;

  return font;
}

void hbtransform(XftGlyphFontSpec *specs, const Glyph *glyphs, size_t len,
                 int x, int y) {
  int start = 0, length = 1, gstart = 0;
  hb_codepoint_t *codepoints =
      calloc((unsigned int)len, sizeof(hb_codepoint_t));

  for (int idx = 1, specidx = 1; idx < len; idx++) {
    if (glyphs[idx].mode & ATTR_WDUMMY) {
      length += 1;
      continue;
    }

    if (specs[specidx].font != specs[start].font ||
        ATTRCMP(glyphs[gstart], glyphs[idx]) ||
        selected(x + idx, y) != selected(x + gstart, y)) {
      hbtransformsegment(specs[start].font, glyphs, codepoints, gstart, length);

      /* Reset the sequence. */
      length = 1;
      start = specidx;
      gstart = idx;
    } else {
      length += 1;
    }

    specidx++;
  }

  /* EOL. */
  hbtransformsegment(specs[start].font, glyphs, codepoints, gstart, length);

  /* Apply the transformation to glyph specs. */
  for (int i = 0, specidx = 0; i < len; i++) {
    if (glyphs[i].mode & ATTR_WDUMMY)
      continue;
    if (glyphs[i].mode & ATTR_BOXDRAW) {
      specidx++;
      continue;
    }

    if (codepoints[i] != specs[specidx].glyph)
      ((Glyph *)glyphs)[i].mode |= ATTR_LIGA;

    specs[specidx++].glyph = codepoints[i];
  }

  free(codepoints);
}

void hbtransformsegment(XftFont *xfont, const Glyph *string,
                        hb_codepoint_t *codepoints, int start, int length) {
  hb_font_t *font = hbfindfont(xfont);
  if (font == NULL)
    return;

  Rune rune;
  ushort mode = USHRT_MAX;
  hb_buffer_t *buffer = hb_buffer_create();
  hb_buffer_set_direction(buffer, HB_DIRECTION_LTR);

  /* Fill buffer with codepoints. */
  for (int i = start; i < (start + length); i++) {
    rune = string[i].u;
    mode = string[i].mode;
    if (mode & ATTR_WDUMMY)
      rune = 0x0020;
    hb_buffer_add_codepoints(buffer, &rune, 1, 0, 1);
  }

  /* Shape the segment. */
  hb_shape(font, buffer, features, sizeof(features) / sizeof(hb_feature_t));

  /* Get new glyph info. */
  unsigned int count = 0;
  hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buffer, &count);

  /* Write new codepoints, bounded by the shaped glyph count. */
  for (int i = 0; i < length; i++) {
    codepoints[start + i] = i < (int)count ? info[i].codepoint : 0;
  }

  /* Cleanup. */
  hb_buffer_destroy(buffer);
}

/* Vi mode */
static Line vigline(int g) {
  if (g < 0)
    g = 0;
  if (g < HISTSIZE)
    return term.hist[(term.histi + 1 + g) % HISTSIZE];
  if (g - HISTSIZE >= term.row)
    g = HISTSIZE + term.row - 1;
  return term.line[g - HISTSIZE];
}

static int vimin(void) { return HISTSIZE - histcount; }
static int vimax(void) { return HISTSIZE + term.row - 1; }
static int vitop(void) { return HISTSIZE - term.scr; }
static int vito_view(int gy) { return gy - vitop(); }

static int vilinelen_global(int gy) {
  Line l = vigline(gy);
  int i = term.col;

  if (l[term.col - 1].mode & ATTR_WRAP)
    return i;
  while (i > 0 && l[i - 1].u == ' ')
    i--;
  return i;
}

static void vifreematches(void) {
  free(vi.matches);
  vi.matches = NULL;
  vi.nmatches = vi.capmatches = 0;
  vi.active_match = -1;
}

static void viinvalidate(void) {
  vifreematches();
  vi.matches_valid = 0;
}

int virebuildtimeout(void) {
  long long elapsed;

  if (!vi.pattern[0] || vi.matches_valid)
    return -1;
  if (!vi.last_output_ms)
    return 0;
  elapsed = vimonotonicms() - vi.last_output_ms;
  if (elapsed >= VI_REBUILD_DELAY_MS)
    return 0;
  return (int)(VI_REBUILD_DELAY_MS - elapsed);
}

static void viaddmatch(int gy, int x1, int x2) {
  if (vi.nmatches >= vi.capmatches) {
    vi.capmatches = vi.capmatches ? vi.capmatches * 2 : 64;
    vi.matches = xrealloc(vi.matches, vi.capmatches * sizeof(*vi.matches));
  }
  vi.matches[vi.nmatches].gy = gy;
  vi.matches[vi.nmatches].x1 = x1;
  vi.matches[vi.nmatches].x2 = x2;
  vi.nmatches++;
}

static int vihasupper(const char *s) {
  size_t n = strlen(s), i = 0;

  while (i < n) {
    Rune r;
    size_t sz = utf8decode(s + i, &r, n - i);
    if (sz == 0) {
      i++;
      continue;
    }
    if (iswupper((wint_t)r) || (r < 128 && isupper((int)r)))
      return 1;
    i += sz;
  }
  return 0;
}

static void virebuildmatches(void) {
  regex_t re;
  int flags, smart, gy;

  vi.rebuild_deferred = 0;
  vifreematches();
  if (!vi.pattern[0]) {
    vi.matches_valid = 1;
    return;
  }
  smart = vihasupper(vi.pattern);
  flags = REG_EXTENDED | (smart ? 0 : REG_ICASE);
  if (regcomp(&re, vi.pattern, flags) != 0) {
    vi.matches_valid = 1;
    return;
  }
  for (gy = vimin(); gy <= vimax(); gy++) {
    Line l = vigline(gy);
    char *buf = xmalloc(term.col * UTF_SIZ + 1);
    int *map = xmalloc((term.col * UTF_SIZ + 1) * sizeof(int));
    size_t len = 0, off = 0;
    int x;

    for (x = 0; x < term.col; x++) {
      Rune u;
      char tmp[UTF_SIZ];
      size_t n, j;
      if (l[x].mode & ATTR_WDUMMY)
        continue;
      u = l[x].u ? l[x].u : ' ';
      n = utf8encode(u, tmp);
      for (j = 0; j < n; j++) {
        buf[len] = tmp[j];
        map[len] = x;
        len++;
      }
    }
    buf[len] = '\0';
    while (off <= len) {
      regmatch_t pm;
      size_t so, eo;
      if (regexec(&re, buf + off, 1, &pm, off ? REG_NOTBOL : 0) != 0)
        break;
      so = off + (size_t)pm.rm_so;
      eo = off + (size_t)pm.rm_eo;
      if (eo <= so) {
        if (eo >= len)
          break;
        off = eo + 1;
        continue;
      }
      if (so < len && eo <= len)
        viaddmatch(gy, map[so], map[eo - 1]);
      off = eo;
    }
    free(buf);
    free(map);
  }
  regfree(&re);
  vi.matches_valid = 1;
}

static void visetscr(int scr) {
  LIMIT(scr, 0, histcount);
  if (term.scr != scr) {
    term.scr = scr;
    tfulldirt();
  }
}

static void vireveal(void) {
  int top = vitop();
  if (vi.gy < top)
    visetscr(HISTSIZE - vi.gy);
  else if (vi.gy >= top + term.row)
    visetscr(HISTSIZE + term.row - 1 - vi.gy);
}

static void viclamp(void) {
  LIMIT(vi.gy, vimin(), vimax());
  LIMIT(vi.gx, 0, term.col - 1);
}

static void viclampview(void) {
  int top = vitop();
  LIMIT(vi.gy, MAX(vimin(), top), MIN(vimax(), top + term.row - 1));
  LIMIT(vi.gx, 0, term.col - 1);
}

static void viselclear(void) {
  if (vi.sel_active || sel.mode != SEL_IDLE)
    selclear();
  vi.sel_active = 0;
}

static void visyncsel(void) {
  int ay, cy, snap, type;

  if (!vi.sel_active) {
    if (sel.mode != SEL_IDLE)
      selclear();
    return;
  }
  ay = vito_view(vi.sel_gy);
  cy = vito_view(vi.gy);
  if (ay < 0 || ay >= term.row || cy < 0 || cy >= term.row) {
    selclear();
    return;
  }
  snap = vi.sel_type == 1 ? SNAP_LINE : vi.sel_type == 3 ? SNAP_WORD : 0;
  type = vi.sel_type == 2 ? SEL_RECTANGULAR : SEL_REGULAR;
  selstart(vi.sel_gx, ay, snap);
  selextend(vi.gx, cy, type, 0);
}

static void viselstart(int type) {
  vi.sel_active = 1;
  vi.sel_type = type;
  vi.sel_gx = vi.gx;
  vi.sel_gy = vi.gy;
  visyncsel();
  tfulldirt();
}

static void vimove(int dx, int dy) {
  int len;

  if (dy) {
    vi.gy += dy;
    LIMIT(vi.gy, vimin(), vimax());
  }
  if (dx)
    vi.gx += dx;
  len = vilinelen_global(vi.gy);
  LIMIT(vi.gx, 0, MAX(0, len - 1));
  vireveal();
  viclamp();
  if (vi.sel_active)
    visyncsel();
  tfulldirt();
}

static void viscroll(int delta) {
  int oldscr = term.scr;

  visetscr(term.scr + delta);
  vi.gy -= term.scr - oldscr;
  viclampview();
  if (vi.sel_active)
    visyncsel();
  tfulldirt();
}

static int viwordclass(Rune u, int big) {
  if (u == 0 || u == ' ' || u == '\t')
    return 0;
  if (big)
    return 1;
  if (iswalnum((wint_t)u) || u == '_')
    return 1;
  return 2;
}

static int vistep(int *x, int *y, int dir) {
  if (dir > 0) {
    int len = vilinelen_global(*y);
    if (*x + 1 < len) {
      (*x)++;
      return 1;
    }
    if (*y < vimax()) {
      (*y)++;
      *x = 0;
      return 1;
    }
    return 0;
  }
  if (*x > 0) {
    (*x)--;
    return 1;
  }
  if (*y > vimin()) {
    (*y)--;
    *x = MAX(0, vilinelen_global(*y) - 1);
    return 1;
  }
  return 0;
}

static int viskipspace(int *x, int *y, int big) {
  while (viwordclass(vigline(*y)[*x].u, big) == 0) {
    if (!vistep(x, y, 1))
      return 0;
  }
  return 1;
}

static void viendrun(int *x, int *y, int cls, int big) {
  while (1) {
    int nx = *x, ny = *y;
    if (!vistep(&nx, &ny, 1))
      return;
    if (viwordclass(vigline(ny)[nx].u, big) != cls)
      return;
    *x = nx;
    *y = ny;
  }
}

static void viwordmove(int op, int dir, int big) {
  int x = vi.gx, y = vi.gy;

  if (op == 'w') {
    int cls = viwordclass(vigline(y)[x].u, big);
    if (cls != 0) {
      while (viwordclass(vigline(y)[x].u, big) == cls) {
        if (x + 1 >= vilinelen_global(y)) {
          if (!vistep(&x, &y, 1))
            break;
          break;
        }
        if (!vistep(&x, &y, 1))
          break;
      }
    } else {
      while (viwordclass(vigline(y)[x].u, big) == 0)
        if (!vistep(&x, &y, 1))
          break;
    }
    while (viwordclass(vigline(y)[x].u, big) == 0)
      if (!vistep(&x, &y, 1))
        break;
  } else if (op == 'b') {
    int cls;
    if (!vistep(&x, &y, -1))
      return;
    while (viwordclass(vigline(y)[x].u, big) == 0)
      if (!vistep(&x, &y, -1))
        break;
    cls = viwordclass(vigline(y)[x].u, big);
    if (cls != 0) {
      while (x > 0) {
        int px = x, py = y;
        if (!vistep(&px, &py, -1))
          break;
        if (viwordclass(vigline(py)[px].u, big) != cls)
          break;
        x = px;
        y = py;
      }
    }
  } else if (op == 'e') {
    int cls = viwordclass(vigline(y)[x].u, big);
    int nx = x, ny = y;
    if (cls != 0 && vistep(&nx, &ny, 1) &&
        viwordclass(vigline(ny)[nx].u, big) == cls) {
      x = nx;
      y = ny;
      viendrun(&x, &y, cls, big);
    } else {
      if (cls != 0) {
        if (!vistep(&nx, &ny, 1))
          goto done;
        x = nx;
        y = ny;
      }
      if (!viskipspace(&x, &y, big))
        goto done;
      cls = viwordclass(vigline(y)[x].u, big);
      viendrun(&x, &y, cls, big);
    }
  }
done:
  vi.gx = x;
  vi.gy = y;
  vireveal();
  viclamp();
  if (vi.sel_active)
    visyncsel();
  tfulldirt();
}

static void viinline_find(Rune ch, int forward, int till) {
  Line l = vigline(vi.gy);
  int len = vilinelen_global(vi.gy);
  int i;

  if (forward > 0) {
    for (i = vi.gx + 1; i < len; i++) {
      if (l[i].u == ch) {
        vi.gx = till ? i - 1 : i;
        if (vi.gx < 0)
          vi.gx = 0;
        break;
      }
    }
  } else {
    for (i = vi.gx - 1; i >= 0; i--) {
      if (l[i].u == ch) {
        vi.gx = till ? i + 1 : i;
        if (vi.gx >= term.col)
          vi.gx = term.col - 1;
        break;
      }
    }
  }
  LIMIT(vi.gx, 0, MAX(0, len - 1));
  if (vi.sel_active)
    visyncsel();
  tfulldirt();
}

static void viinline_repeat(int reverse) {
  int dir;

  if (!vi.last_inline_char)
    return;
  dir = reverse > 0 ? vi.last_inline_dir : -vi.last_inline_dir;
  viinline_find(vi.last_inline_char, dir > 0, vi.last_inline_till);
}

static void visearch_select(int forward) {
  int i, best = -1;

  if (!vi.matches_valid)
    virebuildmatches();
  if (!vi.nmatches) {
    vi.active_match = -1;
    return;
  }
  if (forward) {
    for (i = 0; i < vi.nmatches; i++) {
      if (vi.matches[i].gy > vi.gy ||
          (vi.matches[i].gy == vi.gy && vi.matches[i].x1 > vi.gx)) {
        best = i;
        break;
      }
    }
    if (best < 0)
      best = 0;
  } else {
    for (i = vi.nmatches - 1; i >= 0; i--) {
      if (vi.matches[i].gy < vi.gy ||
          (vi.matches[i].gy == vi.gy && vi.matches[i].x1 < vi.gx)) {
        best = i;
        break;
      }
    }
    if (best < 0)
      best = vi.nmatches - 1;
  }
  vi.active_match = best;
  vi.gx = vi.matches[best].x1;
  vi.gy = vi.matches[best].gy;
  vireveal();
  viclamp();
  if (vi.sel_active)
    visyncsel();
  tfulldirt();
}

static void vistartsearch(int forward, int from_vi) {
  if (vi.search_prompt)
    return;
  vi.saved_gx = vi.gx;
  vi.saved_gy = vi.gy;
  vi.saved_scr = term.scr;
  vi.saved_active_match = vi.active_match;
  vi.saved_last_dir = vi.last_dir;
  strncpy(vi.saved_pattern, vi.pattern, VI_PAT_MAX - 1);
  vi.saved_pattern[VI_PAT_MAX - 1] = '\0';
  vi.search_prompt = 1;
  vi.search_forward = forward;
  vi.search_from_vi = from_vi;
  vi.input_len = 0;
  vi.input[0] = '\0';
  vi.pattern[0] = '\0';
  vi.hist_pos = -1;
  vi.hist_saved[0] = '\0';
  vi.active_match = -1;
  viinvalidate();
  tfulldirt();
}

static void vipromptchanged(void) {
  vi.pattern[0] = '\0';
  if (vi.input_len > 0) {
    strncpy(vi.pattern, vi.input, VI_PAT_MAX - 1);
    vi.pattern[VI_PAT_MAX - 1] = '\0';
  }
  vi.gx = vi.saved_gx;
  vi.gy = vi.saved_gy;
  visetscr(vi.saved_scr);
  viinvalidate();
  if (vi.input_len > 0) {
    vi.last_dir = vi.search_forward > 0 ? 1 : -1;
    virebuildmatches();
    visearch_select(vi.search_forward > 0);
  }
  tfulldirt();
}

static void vipromptappend(const char *buf, int len) {
  if (len <= 0)
    return;
  if (vi.input_len + len >= VI_PAT_MAX)
    len = VI_PAT_MAX - 1 - vi.input_len;
  if (len <= 0)
    return;
  memcpy(vi.input + vi.input_len, buf, len);
  vi.input_len += len;
  vi.input[vi.input_len] = '\0';
  vipromptchanged();
}

static void vipromptbackspace(void) {
  if (vi.input_len == 0)
    return;
  vi.input_len--;
  while (vi.input_len > 0 && (vi.input[vi.input_len] & 0xc0) == 0x80)
    vi.input_len--;
  vi.input[vi.input_len] = '\0';
  vipromptchanged();
}

static void vipromptdelword(void) {
  int i = vi.input_len;

  while (i > 0 && vi.input[i - 1] == ' ')
    i--;
  while (i > 0 && vi.input[i - 1] != ' ')
    i--;
  vi.input_len = i;
  vi.input[i] = '\0';
  vipromptchanged();
}

static void vihistoryset(int pos) {
  if (pos < 0) {
    strncpy(vi.input, vi.hist_saved, VI_PAT_MAX - 1);
    vi.input[VI_PAT_MAX - 1] = '\0';
  } else {
    strncpy(vi.input, vi.hist[pos], VI_PAT_MAX - 1);
    vi.input[VI_PAT_MAX - 1] = '\0';
  }
  vi.input_len = strlen(vi.input);
  vipromptchanged();
}

static void vihistoryprev(void) {
  if (vi.hist_len == 0)
    return;
  if (vi.hist_pos == -1) {
    strncpy(vi.hist_saved, vi.input, VI_PAT_MAX - 1);
    vi.hist_saved[VI_PAT_MAX - 1] = '\0';
    vi.hist_pos = vi.hist_len - 1;
  } else if (vi.hist_pos > 0) {
    vi.hist_pos--;
  } else {
    return;
  }
  vihistoryset(vi.hist_pos);
}

static void vihistorynext(void) {
  if (vi.hist_pos == -1)
    return;
  if (vi.hist_pos < vi.hist_len - 1) {
    vi.hist_pos++;
    vihistoryset(vi.hist_pos);
  } else {
    vi.hist_pos = -1;
    vihistoryset(-1);
  }
}

static void vicancelsearch(void) {
  vi.search_prompt = 0;
  strncpy(vi.pattern, vi.saved_pattern, VI_PAT_MAX - 1);
  vi.pattern[VI_PAT_MAX - 1] = '\0';
  vi.gx = vi.saved_gx;
  vi.gy = vi.saved_gy;
  vi.active_match = vi.saved_active_match;
  vi.last_dir = vi.saved_last_dir;
  term.scr = vi.saved_scr;
  viinvalidate();
  if (vi.pattern[0])
    virebuildmatches();
  if (vi.saved_active_match >= 0 && vi.saved_active_match < vi.nmatches)
    vi.active_match = vi.saved_active_match;
  tfulldirt();
}

static void viconfirmsearch(void) {
  if (vi.input_len > 0) {
    int i;
    for (i = 0; i < vi.hist_len; i++)
      if (strcmp(vi.hist[i], vi.input) == 0)
        break;
    if (i == vi.hist_len) {
      if (vi.hist_len < VI_HIST_MAX) {
        strncpy(vi.hist[vi.hist_len], vi.input, VI_PAT_MAX - 1);
        vi.hist[vi.hist_len][VI_PAT_MAX - 1] = '\0';
        vi.hist_len++;
      } else {
        memmove(vi.hist[0], vi.hist[1],
                (VI_HIST_MAX - 1) * sizeof(vi.hist[0]));
        strncpy(vi.hist[VI_HIST_MAX - 1], vi.input, VI_PAT_MAX - 1);
        vi.hist[VI_HIST_MAX - 1][VI_PAT_MAX - 1] = '\0';
      }
    }
    strncpy(vi.pattern, vi.input, VI_PAT_MAX - 1);
    vi.pattern[VI_PAT_MAX - 1] = '\0';
    vi.last_dir = vi.search_forward > 0 ? 1 : -1;
  }
  vi.search_prompt = 0;
  vi.hist_pos = -1;
  if (vi.pattern[0] && !vi.matches_valid)
    virebuildmatches();
  tfulldirt();
}

static int vipromptkey(KeySym ksym, const char *buf, int len,
                       unsigned int state) {
  int ctrl = (state & ControlMask) != 0;

  if (ksym == XK_Escape || (ctrl && ksym == XK_c)) {
    vicancelsearch();
    return 1;
  }
  if (ksym == XK_Return || ksym == XK_KP_Enter) {
    viconfirmsearch();
    return 1;
  }
  if (ctrl && ksym == XK_u) {
    vi.input_len = 0;
    vi.input[0] = '\0';
    vipromptchanged();
    return 1;
  }
  if (ctrl && ksym == XK_w) {
    vipromptdelword();
    return 1;
  }
  if ((ctrl && ksym == XK_p) || ksym == XK_Up) {
    vihistoryprev();
    return 1;
  }
  if ((ctrl && ksym == XK_n) || ksym == XK_Down) {
    vihistorynext();
    return 1;
  }
  if (ksym == XK_BackSpace || ksym == XK_Delete) {
    vipromptbackspace();
    return 1;
  }
  if (ctrl || (state & Mod1Mask))
    return 1;
  if (len > 0 && (unsigned char)buf[0] >= 32 &&
      (unsigned char)buf[0] != 127) {
    vipromptappend(buf, len);
    return 1;
  }
  return 1;
}

static void vi_sel_toggle(int type) {
  if (vi.sel_active && vi.sel_type == type) {
    viselclear();
    tfulldirt();
    return;
  }
  if (!vi.sel_active) {
    viselstart(type);
  } else {
    vi.sel_type = type;
    visyncsel();
    tfulldirt();
  }
}

static void vi_yank(int to_eol) {
  int origx = vi.gx;

  if (to_eol) {
    int len = vilinelen_global(vi.gy);
    int ex = MAX(0, len - 1);
    if (vito_view(vi.gy) < 0 || vito_view(vi.gy) >= term.row) {
      vireveal();
      tfulldirt();
    }
    vi.sel_active = 1;
    vi.sel_type = 0;
    vi.sel_gx = vi.gx;
    vi.sel_gy = vi.gy;
    vi.gx = ex;
    visyncsel();
    vi.gx = origx;
  } else {
    if (!vi.sel_active)
      return;
    visyncsel();
  }
  {
    char *s = getsel();
    if (s) {
      xsetsel(s);
      xclipcopy();
    }
  }
  vi.sel_active = 0;
  selclear();
  tfulldirt();
}

static void visemanticsearch(int forward) {
  Line l = vigline(vi.gy);
  int len = vilinelen_global(vi.gy);
  int start = vi.gx, end = vi.gx;
  int i;

  while (start < len && viwordclass(l[start].u, 0) == 0)
    start++;
  if (start >= len) {
    start = MIN(vi.gx, len - 1);
    if (start < 0)
      return;
    while (start > 0 && viwordclass(l[start].u, 0) == 0)
      start--;
    if (viwordclass(l[start].u, 0) == 0)
      return;
  }
  end = start;
  while (end < len && viwordclass(l[end].u, 0) != 0)
    end++;
  if (start >= end)
    return;
  if (end - start >= VI_PAT_MAX)
    end = start + VI_PAT_MAX - 1;
  {
    size_t off = 0;
    for (i = start; i < end; i++) {
      char tmp[UTF_SIZ];
      size_t n = utf8encode(l[i].u ? l[i].u : ' ', tmp), j;
      for (j = 0; j < n && off < VI_PAT_MAX - 1; j++)
        vi.pattern[off++] = tmp[j];
    }
    vi.pattern[off] = '\0';
  }
  vi.last_dir = forward ? 1 : -1;
  viinvalidate();
  virebuildmatches();
  if (!forward)
    vi.gx = start;
  visearch_select(forward);
}

static void vibracket(void) {
  Line l = vigline(vi.gy);
  int len = vilinelen_global(vi.gy);
  int x = vi.gx, y = vi.gy;
  Rune ch = l[x].u;
  const char *opens = "([{<", *closes = ")]}>";
  const char *p;
  int idx = -1, forward, depth = 1;
  Rune open, close;

  if (ch < 128 && (p = strchr(opens, (int)ch))) {
    idx = p - opens;
    forward = 1;
  } else if (ch < 128 && (p = strchr(closes, (int)ch))) {
    idx = p - closes;
    forward = 0;
  } else {
    for (x = vi.gx + 1; x < len; x++) {
      if (l[x].u < 128 &&
          (strchr(opens, (int)l[x].u) || strchr(closes, (int)l[x].u))) {
        ch = l[x].u;
        if ((p = strchr(opens, (int)ch))) {
          idx = p - opens;
          forward = 1;
        } else {
          p = strchr(closes, (int)ch);
          idx = p - closes;
          forward = 0;
        }
        break;
      }
    }
    if (idx < 0)
      return;
  }
  open = opens[idx];
  close = closes[idx];
  while (vistep(&x, &y, forward ? 1 : -1)) {
    Rune c = vigline(y)[x].u;
    if (forward) {
      if (c == open)
        depth++;
      else if (c == close) {
        depth--;
        if (depth == 0) {
          vi.gx = x;
          vi.gy = y;
          vireveal();
          viclamp();
          if (vi.sel_active)
            visyncsel();
          tfulldirt();
          return;
        }
      }
    } else {
      if (c == close)
        depth++;
      else if (c == open) {
        depth--;
        if (depth == 0) {
          vi.gx = x;
          vi.gy = y;
          vireveal();
          viclamp();
          if (vi.sel_active)
            visyncsel();
          tfulldirt();
          return;
        }
      }
    }
  }
}

static void viparagraph(int dir) {
  int y;

  if (dir > 0) {
    for (y = vi.gy + 1; y <= vimax(); y++) {
      if (vilinelen_global(y) == 0) {
        vi.gy = y;
        vi.gx = 0;
        vireveal();
        viclamp();
        if (vi.sel_active)
          visyncsel();
        tfulldirt();
        return;
      }
    }
  } else {
    for (y = vi.gy - 1; y >= vimin(); y--) {
      if (vilinelen_global(y) == 0) {
        vi.gy = y;
        vi.gx = 0;
        vireveal();
        viclamp();
        if (vi.sel_active)
          visyncsel();
        tfulldirt();
        return;
      }
    }
  }
}

void openurl(const char *url) {
  pid_t p;
  if (!url || !ishttpurl(url))
    return;
  p = fork();
  if (p == 0) {
    if (fork() != 0)
      _exit(0);
    setsid();
    {
      int fd = open("/dev/null", O_RDWR);
      if (fd >= 0) {
        dup2(fd, 0);
        dup2(fd, 1);
        dup2(fd, 2);
        if (fd > 2)
          close(fd);
      }
    }
    execlp("xdg-open", "xdg-open", url, (char *)NULL);
    _exit(1);
  } else if (p > 0) {
    waitpid(p, NULL, 0);
  }
}

static void viopenurl(void) {
  Line l = vigline(vi.gy);
  int len = vilinelen_global(vi.gy);
  char *str;
  int *cols;
  size_t slen = 0;
  int x;
  static char URLCHARS[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"
      "-._~:/?#@!$&'*+,;=%";
  const char *starts[] = {"http://", "https://"};
  int i;
  char url[1024];

  if (vi.gx >= 0 && vi.gx < term.col) {
    int id = l[vi.gx].link;
    if (id > 0 && id <= linkcount) {
      openurl(links[id - 1]);
      return;
    }
  }

  str = xmalloc(len * UTF_SIZ + 1);
  cols = xmalloc((len * UTF_SIZ + 1) * sizeof(int));
  for (x = 0; x < len; x++) {
    Rune u;
    char tmp[UTF_SIZ];
    size_t n, j;
    if (l[x].mode & ATTR_WDUMMY)
      continue;
    u = l[x].u ? l[x].u : ' ';
    n = utf8encode(u, tmp);
    for (j = 0; j < n; j++) {
      str[slen] = tmp[j];
      cols[slen] = x;
      slen++;
    }
  }
  str[slen] = '\0';
  cols[slen] = len;
  url[0] = '\0';
  for (i = 0; i < (int)(sizeof(starts) / sizeof(starts[0])); i++) {
    const char *p = str;
    while ((p = strstr(p, starts[i])) != NULL) {
      const char *q = p;
      while (*q && strchr(URLCHARS, *q))
        q++;
      {
        size_t startoff = (size_t)(p - str), endoff = (size_t)(q - str);
        int startcol = cols[startoff];
        int endcol = cols[endoff - 1];
        if (vi.gx >= startcol && vi.gx <= endcol) {
          size_t n = MIN(endoff - startoff, sizeof(url) - 1);
          memcpy(url, p, n);
          url[n] = '\0';
          break;
        }
      }
      p = q;
    }
    if (url[0])
      break;
  }
  free(str);
  free(cols);
  if (!url[0])
    return;
  openurl(url);
}

static void vicenter(void) {
  int scr = HISTSIZE + term.row / 2 - vi.gy;
  visetscr(scr);
  viclampview();
  if (vi.sel_active)
    visyncsel();
  tfulldirt();
}

static void viclearorleave(void) {
  viselclear();
  vi.search_prompt = 0;
  vi.active = 0;
  term.scr = 0;
  tfulldirt();
}

void vitoggle(const Arg *a) {
  (void)a;
  if (vi.active) {
    viclearorleave();
    return;
  }
  selclear();
  vi.active = 1;
  vi.search_prompt = 0;
  vi.sel_active = 0;
  term.scr = 0;
  vi.gx = term.c.x;
  vi.gy = HISTSIZE + term.c.y;
  viclamp();
  tfulldirt();
}

void searchforward(const Arg *a) {
  (void)a;
  if (!vi.active) {
    vi.gx = term.c.x;
    vi.gy = HISTSIZE + term.c.y;
  }
  vistartsearch(1, vi.active);
}

void searchbackward(const Arg *a) {
  (void)a;
  if (!vi.active) {
    vi.gx = term.c.x;
    vi.gy = HISTSIZE + term.c.y;
  }
  vistartsearch(-1, vi.active);
}

int vikey(KeySym ksym, const char *buf, int len, unsigned int state) {
  int ctrl, alt;

  if (!vi.active && !vi.search_prompt)
    return 0;
  if (vi.search_prompt)
    return vipromptkey(ksym, buf, len, state);

  if (vi.inline_pending) {
    Rune ch = 0;
    if (len > 0) {
      size_t n = utf8decode(buf, &ch, len);
      if (n == 0)
        ch = (unsigned char)buf[0];
    }
    if (ch) {
      vi.last_inline_char = ch;
      vi.last_inline_dir = vi.inline_dir;
      vi.last_inline_till = vi.inline_till;
      viinline_find(ch, vi.inline_dir > 0, vi.inline_till);
    }
    vi.inline_pending = 0;
    return 1;
  }

  ctrl = (state & ControlMask) != 0;
  alt = (state & Mod1Mask) != 0;

  if (ksym == XK_Escape) {
    if (vi.sel_active)
      viselclear();
    else if (vi.search_prompt)
      vicancelsearch();
    tfulldirt();
    return 1;
  }

  if (ctrl) {
    switch (ksym) {
    case XK_c:
      viclearorleave();
      return 1;
    case XK_u:
      viscroll(term.row / 2);
      return 1;
    case XK_d:
      viscroll(-(term.row / 2));
      return 1;
    case XK_b:
      viscroll(term.row);
      return 1;
    case XK_f:
      viscroll(-term.row);
      return 1;
    case XK_y:
      viscroll(1);
      return 1;
    case XK_e:
      viscroll(-1);
      return 1;
    case XK_v:
      vi_sel_toggle(2);
      return 1;
    default:
      return 1;
    }
  }
  if (alt) {
    if (ksym == XK_v || ksym == XK_V) {
      vi_sel_toggle(3);
      return 1;
    }
    return 1;
  }

  switch (ksym) {
  case XK_h:
  case XK_Left:
    vimove(-1, 0);
    return 1;
  case XK_l:
  case XK_Right:
    vimove(1, 0);
    return 1;
  case XK_j:
  case XK_Down:
    vimove(0, 1);
    return 1;
  case XK_k:
  case XK_Up:
    vimove(0, -1);
    return 1;
  case XK_0:
  case XK_Home:
    vi.gx = 0;
    vireveal();
    if (vi.sel_active)
      visyncsel();
    tfulldirt();
    return 1;
  case XK_asciicircum: {
    Line l = vigline(vi.gy);
    int len = vilinelen_global(vi.gy), x = 0;
    while (x < len && (l[x].u == ' ' || l[x].u == '\t'))
      x++;
    vi.gx = x < len ? x : 0;
    vireveal();
    if (vi.sel_active)
      visyncsel();
    tfulldirt();
    return 1;
  }
  case XK_dollar:
  case XK_End: {
    int len = vilinelen_global(vi.gy);
    vi.gx = MAX(0, len - 1);
    vireveal();
    if (vi.sel_active)
      visyncsel();
    tfulldirt();
    return 1;
  }
  case XK_H: {
    int top = MAX(vimin(), vitop());
    vi.gy = top;
    vi.gx = 0;
    if (vi.sel_active)
      visyncsel();
    tfulldirt();
    return 1;
  }
  case XK_M: {
    int top = MAX(vimin(), vitop());
    int bot = MIN(vimax(), vitop() + term.row - 1);
    vi.gy = (top + bot) / 2;
    vi.gx = 0;
    if (vi.sel_active)
      visyncsel();
    tfulldirt();
    return 1;
  }
  case XK_L: {
    int bot = MIN(vimax(), vitop() + term.row - 1);
    vi.gy = bot;
    vi.gx = 0;
    if (vi.sel_active)
      visyncsel();
    tfulldirt();
    return 1;
  }
  case XK_g:
    vi.gy = vimin();
    vi.gx = 0;
    vireveal();
    viclamp();
    if (vi.sel_active)
      visyncsel();
    tfulldirt();
    return 1;
  case XK_G:
    vi.gy = vimax();
    vi.gx = 0;
    vireveal();
    viclamp();
    if (vi.sel_active)
      visyncsel();
    tfulldirt();
    return 1;
  case XK_z:
    vicenter();
    return 1;
  case XK_w:
    viwordmove('w', 1, 0);
    return 1;
  case XK_W:
    viwordmove('w', 1, 1);
    return 1;
  case XK_b:
    viwordmove('b', -1, 0);
    return 1;
  case XK_B:
    viwordmove('b', -1, 1);
    return 1;
  case XK_e:
    viwordmove('e', 1, 0);
    return 1;
  case XK_E:
    viwordmove('e', 1, 1);
    return 1;
  case XK_f:
  case XK_F:
  case XK_t:
  case XK_T:
    vi.inline_pending = (int)ksym;
    vi.inline_dir = (ksym == XK_f || ksym == XK_t) ? 1 : -1;
    vi.inline_till = (ksym == XK_t || ksym == XK_T) ? 1 : 0;
    return 1;
  case XK_semicolon:
    viinline_repeat(1);
    return 1;
  case XK_comma:
    viinline_repeat(-1);
    return 1;
  case XK_asterisk:
    visemanticsearch(1);
    return 1;
  case XK_numbersign:
    visemanticsearch(-1);
    return 1;
  case XK_percent:
    vibracket();
    return 1;
  case XK_braceleft:
    viparagraph(-1);
    return 1;
  case XK_braceright:
    viparagraph(1);
    return 1;
  case XK_slash:
    vistartsearch(1, 1);
    return 1;
  case XK_question:
    vistartsearch(-1, 1);
    return 1;
  case XK_n:
    visearch_select(vi.last_dir >= 0);
    return 1;
  case XK_N:
    visearch_select(vi.last_dir < 0);
    return 1;
  case XK_v:
    vi_sel_toggle(0);
    return 1;
  case XK_V:
    vi_sel_toggle(1);
    return 1;
  case XK_y:
    vi_yank(0);
    return 1;
  case XK_Y:
    vi_yank(1);
    return 1;
  case XK_Return:
  case XK_KP_Enter:
    viopenurl();
    return 1;
  case XK_i:
    viclearorleave();
    return 1;
  default:
    return 1;
  }
}

int vimatchstyle(int x, int y) {
  int gy, lo, hi, mid;

  if (!vi.pattern[0] || !vi.matches_valid)
    return 0;
  gy = y + HISTSIZE - term.scr;
  lo = 0;
  hi = vi.nmatches;
  while (lo < hi) {
    mid = lo + (hi - lo) / 2;
    if (vi.matches[mid].gy < gy ||
        (vi.matches[mid].gy == gy && vi.matches[mid].x1 <= x))
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo == 0)
    return 0;
  mid = lo - 1;
  if (vi.matches[mid].gy == gy && x >= vi.matches[mid].x1 &&
      x <= vi.matches[mid].x2)
    return mid == vi.active_match ? 2 : 1;
  return 0;
}

int vicursor(int *x, int *y, Line *line) {
  int vy;

  if (!vi.active)
    return 0;
  vy = vito_view(vi.gy);
  if (vy < 0 || vy >= term.row)
    return 0;
  *x = vi.gx;
  LIMIT(*x, 0, term.col - 1);
  *y = vy;
  *line = vigline(vi.gy);
  return 1;
}

static void vidrawprompt(void) {
  int x, i;
  size_t off = 0;
  Line l;

  if (!vi.search_prompt)
    return;
  if (!vipromptbuf || vipromptcols != term.col) {
    free(vipromptbuf);
    vipromptbuf = calloc(term.col, sizeof(Glyph));
    if (!vipromptbuf)
      return;
    vipromptcols = term.col;
  }
  l = vipromptbuf;
  for (x = 0; x < term.col; x++) {
    l[x].u = ' ';
    l[x].mode = 0;
    l[x].fg = defaultfg;
    l[x].bg = defaultbg;
  }
  x = 0;
  if (x < term.col)
    l[x++].u = vi.search_forward ? '/' : '?';
  while (off < (size_t)vi.input_len && x < term.col) {
    Rune r;
    size_t n = utf8decode(vi.input + off, &r, vi.input_len - off);
    if (n == 0)
      n = 1;
    l[x++].u = r;
    off += n;
  }
  if (x < term.col) {
    l[x].u = ' ';
    l[x].mode = ATTR_REVERSE;
  }
  for (i = 0; i < term.col; i++)
    l[i].mode |= 0;
  xdrawline(l, 0, term.row - 1, term.col);
}
