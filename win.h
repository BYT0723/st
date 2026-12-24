/* See LICENSE for license details. */

enum win_mode {
	MODE_VISIBLE     = 1 << 0,
	MODE_FOCUSED     = 1 << 1,
	MODE_APPKEYPAD   = 1 << 2,
	MODE_MOUSEBTN    = 1 << 3,
	MODE_MOUSEMOTION = 1 << 4,
	MODE_REVERSE     = 1 << 5,
	MODE_KBDLOCK     = 1 << 6,
	MODE_HIDE        = 1 << 7,
	MODE_APPCURSOR   = 1 << 8,
	MODE_MOUSESGR    = 1 << 9,
	MODE_8BIT        = 1 << 10,
	MODE_BLINK       = 1 << 11,
	MODE_FBLINK      = 1 << 12,
	MODE_FOCUS       = 1 << 13,
	MODE_MOUSEX10    = 1 << 14,
	MODE_MOUSEMANY   = 1 << 15,
	MODE_BRCKTPASTE  = 1 << 16,
	MODE_NUMLOCK     = 1 << 17,
	MODE_MOUSE       = MODE_MOUSEBTN|MODE_MOUSEMOTION|MODE_MOUSEX10\
	                  |MODE_MOUSEMANY,
};

void xbell(void);
void xclipcopy(void);
void xsetclipboard(char *);
void xosc52read(char);
void xdrawcursor(int, int, Glyph);
void xdrawline(Line, int, int, int);
void xfinishdraw(void);
void xloadcols(void);
int xsetcolorname(int, const char *);
int xgetcolor(int, unsigned short *, unsigned short *, unsigned short *);
int xcolorscheme(void);
void xseticontitle(char *);
void xsettitle(char *);
const char *xdefaulttitle(void);
int xgetwinpos(int *, int *);
void xgetwinpixels(int *, int *, int *, int *);
void xsixel_draw(int, Line *, int);
int xsixel_clear(int);
int xsixel_clear_line(Line);
int xsixel_clear_range(Line *, int, int, int, int);
void xsixel_clear_all(void);
int xsixel_dcs(const char *, size_t, int, Line, int);
void xgetdisplaysize(int *, int *);
int xsetcursor(int);
int xgetcursor(void);
void xsetmode(int, unsigned int);
int xgetmode(unsigned int);
void xsetpointermotion(int);
int xgetdefaultcolor(int, unsigned short *, unsigned short *, unsigned short *);
int xsetdefaultcolor(int, const char *);
void xsetsel(char *);
int xstartdraw(void);
void xximspot(int, int);
