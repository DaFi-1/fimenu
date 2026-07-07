/* See LICENSE file for copyright and license details. */
#include <ctype.h>
#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <errno.h>

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/Xft/Xft.h>
#ifdef XINERAMA
#include <X11/extensions/Xinerama.h>
#endif

#define MAX(A,B) ((A)>(B)?(A):(B))
#define MIN(A,B) ((A)<(B)?(A):(B))
#define LENGTH(X) (sizeof(X)/sizeof((X)[0]))
#define FONTS_MAX 10

typedef struct {
	XftFont *xfont;
	int h, ascent;
} Fnt;

typedef XftColor Clr;

typedef struct {
	Clr fg, bg;
} Scheme;

struct item {
	char *text;
	struct item *left, *right;
	int out;
};

enum { SchemeNorm, SchemeSel, SchemeOut, SchemeLast };

/* config */
static int topbar = 1;
static char *fontnames[] = { "TerminessNerdFont:size=11", "Noto Color Emoji:size=11", "fixed" };
static const char *prompt = NULL;
static unsigned int width = 500;
static unsigned int height = 300;
static unsigned int borderwidth = 1;
static unsigned int lines = 10;
static const char *worddelimiters = " ";
static Scheme schemes[SchemeLast];

/* globals */
static char text[BUFSIZ] = "";
static size_t cursor, textlen = 0;
static int bh, mw, mh, inputw, promptw, lrpad;
static unsigned int leftarroww, rightarroww;
static struct item *items = NULL;
static struct item *matches, *matchend;
static struct item *prev, *curr, *next, *sel;
static int mon = -1, screen;
static char *embed;
static Display *dpy;
static Window root, parentwin, win;
static Atom clip, utf8;
static GC gc;
static Fnt fonts[FONTS_MAX];
static int nfonts;
static XftDraw *xftd;
static XIM xim;
static XIC xic;

static int (*fstrncmp)(const char *, const char *, size_t) = strncmp;
static char *(*fstrstr)(const char *, const char *) = strstr;

static unsigned char tolower_lut[256];
static int tolower_lut_init;
static void init_tolower_lut(void) {
	if (tolower_lut_init) return;
	for (int i = 0; i < 256; i++) tolower_lut[i] = i;
	for (int i = 'A'; i <= 'Z'; i++) tolower_lut[i] = i + 32;
	tolower_lut_init = 1;
}

static void die(const char *fmt, ...) {
	va_list ap;
	int e = errno;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	if (fmt[0] && fmt[strlen(fmt)-1] == ':') fprintf(stderr, " %s", strerror(e));
	fputc('\n', stderr);
	exit(1);
}

static void *ecalloc(size_t n, size_t s) { void *p = calloc(n, s); if (!p) die("calloc:"); return p; }

#define INTERSECT(x,y,w,h,r) (MAX(0,MIN((x)+(w),(r).x_org+(r).width)-MAX((x),(r).x_org))&&MAX(0,MIN((y)+(h),(r).y_org+(r).height)-MAX((y),(r).y_org)))

static long utf8decode(const char *s, size_t *i) {
	unsigned char c = s[*i];
	if (c < 0x80) { *i += 1; return c; }
	if ((c & 0xE0) == 0xC0) {
		if ((s[*i+1] & 0xC0) != 0x80) return -1;
		long cp = ((c & 0x1F) << 6) | (s[*i+1] & 0x3F);
		*i += 2; return cp;
	}
	if ((c & 0xF0) == 0xE0) {
		if ((s[*i+1] & 0xC0) != 0x80 || (s[*i+2] & 0xC0) != 0x80) return -1;
		long cp = ((c & 0x0F) << 12) | ((s[*i+1] & 0x3F) << 6) | (s[*i+2] & 0x3F);
		*i += 3; return cp;
	}
	if ((c & 0xF8) == 0xF0) {
		if ((s[*i+1] & 0xC0) != 0x80 || (s[*i+2] & 0xC0) != 0x80 || (s[*i+3] & 0xC0) != 0x80) return -1;
		long cp = ((c & 0x07) << 18) | ((s[*i+1] & 0x3F) << 12) | ((s[*i+2] & 0x3F) << 6) | (s[*i+3] & 0x3F);
		*i += 4; return cp;
	}
	return -1;
}

static void loadfonts(void) {
	for (int i = 0; i < FONTS_MAX && fontnames[i]; i++) {
		fonts[nfonts].xfont = XftFontOpenName(dpy, screen, fontnames[i]);
		if (fonts[nfonts].xfont) {
			fonts[nfonts].h = fonts[nfonts].xfont->ascent + fonts[nfonts].xfont->descent + 2;
			fonts[nfonts].ascent = fonts[nfonts].xfont->ascent + 1;
			nfonts++;
		}
	}
	if (!nfonts) {
		fonts[nfonts].xfont = XftFontOpenName(dpy, screen, "fixed");
		if (!fonts[nfonts].xfont) die("cannot load font");
		fonts[nfonts].h = fonts[nfonts].xfont->ascent + fonts[nfonts].xfont->descent + 2;
		fonts[nfonts].ascent = fonts[nfonts].xfont->ascent + 1;
		nfonts = 1;
	}
}

static unsigned int textw(const char *s) {
	XGlyphInfo ext;
	XftTextExtentsUtf8(dpy, fonts[0].xfont, (XftChar8 *)s, strlen(s), &ext);
	return ext.xOff + lrpad;
}

static unsigned int textw_clamp(const char *s, unsigned int n) {
	int w = textw(s);
	return MIN(w, (int)n);
}

static void drawtext(int x, int y, const char *s, Clr *fg) {
	size_t i, ri;
	long cp;

	size_t slen = strlen(s);
	for (i = 0; s[i]; ) {
		ri = i;
		cp = utf8decode(s, &i);
		if (cp < 0) { ri++; continue; }
		FcChar32 ucs = (FcChar32)cp;

		int fi = 0;
		for (int j = 0; j < nfonts; j++)
			if (XftCharExists(dpy, fonts[j].xfont, ucs)) { fi = j; break; }

		size_t end = i;
		while (end < slen) {
			size_t ni = end;
			long ncp = utf8decode(s, &ni);
			if (ncp < 0) { end = ni; continue; }
			int has = 0;
			for (int j = fi; j < nfonts; j++)
				if (XftCharExists(dpy, fonts[j].xfont, (FcChar32)ncp)) { has = 1; break; }
			if (!has) break;
			end = ni;
		}

		int len = end - ri;
		XftDrawStringUtf8(xftd, fg, fonts[fi].xfont, x, y, (XftChar8 *)(s + ri), len);
		XGlyphInfo ext;
		XftTextExtentsUtf8(dpy, fonts[fi].xfont, (XftChar8 *)(s + ri), len, &ext);
		x += ext.xOff;
		i = end;
	}
}

static void appenditem(struct item *i, struct item **l, struct item **last) {
	if (*last) (*last)->right = i; else *l = i;
	i->left = *last; i->right = NULL; *last = i;
}

static void calcoffsets(void) {
	int i, n = lines > 0 ? lines * bh : mw - (promptw + inputw + leftarroww + rightarroww);
	for (i = 0, next = curr; next; next = next->right)
		if ((i += lines > 0 ? bh : (int)textw_clamp(next->text, n)) > n) break;
	for (i = 0, prev = curr; prev && prev->left; prev = prev->left)
		if ((i += lines > 0 ? bh : (int)textw_clamp(prev->left->text, n)) > n) break;
}

static void cleanup(void) {
	XUngrabKeyboard(dpy, CurrentTime);
	if (items) { for (size_t i = 0; items[i].text; i++) free(items[i].text); free(items); }
	if (xftd) XftDrawDestroy(xftd);
	for (int i = 0; i < nfonts; i++) if (fonts[i].xfont) XftFontClose(dpy, fonts[i].xfont);
	XFreeGC(dpy, gc);
	if (xic) XDestroyIC(xic);
	if (xim) XCloseIM(xim);
	XDestroyWindow(dpy, win);
	XCloseDisplay(dpy);
}

static char *cistrstr(const char *h, const char *n) {
	size_t i;
	if (!n[0]) return (char*)h;
	for (; *h; h++) {
		for (i = 0; n[i] && tolower_lut[(unsigned char)n[i]] == tolower_lut[(unsigned char)h[i]]; i++);
		if (n[i] == '\0') return (char*)h;
	}
	return NULL;
}

static void drawitem(struct item *item, int x, int y, int w) {
	int ty = y + fonts[0].ascent + (bh - fonts[0].h) / 2;
	Scheme *s = item == sel ? &schemes[SchemeSel] : item->out ? &schemes[SchemeOut] : &schemes[SchemeNorm];
	XSetForeground(dpy, gc, s->bg.pixel);
	XFillRectangle(dpy, win, gc, x, y, w, bh);
	drawtext(x + lrpad / 2, ty, item->text, &s->fg);
}

static void drawmenu(void) {
	struct item *item;
	int x = 0, y = 0, w;

	/* bg */
	XSetForeground(dpy, gc, schemes[SchemeNorm].bg.pixel);
	XFillRectangle(dpy, win, gc, 0, 0, mw, mh);

	/* prompt */
	if (prompt && *prompt) {
		int pw = textw(prompt);
		XSetForeground(dpy, gc, schemes[SchemeSel].bg.pixel);
		XFillRectangle(dpy, win, gc, 0, 0, pw, bh);
		drawtext(lrpad/2, fonts[0].ascent+(bh-fonts[0].h)/2, prompt, &schemes[SchemeSel].fg);
		x = pw;
	}

	/* input */
	w = (lines > 0 || !matches) ? mw - x : inputw;
	drawtext(x + lrpad/2, fonts[0].ascent+(bh-fonts[0].h)/2, text, &schemes[SchemeNorm].fg);

	/* cursor */
	{
		int cur = textw(text) - textw(&text[cursor]);
		if ((cur += lrpad/2 - 1) < w) {
			XSetForeground(dpy, gc, schemes[SchemeNorm].fg.pixel);
			XFillRectangle(dpy, win, gc, x + cur, 2, 2, bh-4);
		}
	}

	/* items */
	if (lines > 0) {
		for (item = curr; item != next; item = item->right)
			drawitem(item, x, y += bh, mw - x);
	} else if (matches) {
		x += inputw; w = leftarroww;
		if (curr->left) {
			drawtext(x, fonts[0].ascent+(bh-fonts[0].h)/2, "<", &schemes[SchemeNorm].fg);
		}
		x += w;
		for (item = curr; item != next; item = item->right) {
			int iw = textw_clamp(item->text, mw - x - rightarroww);
			drawitem(item, x, 0, iw);
			x += iw;
		}
		if (next) {
			w = rightarroww;
			drawtext(mw - w, fonts[0].ascent+(bh-fonts[0].h)/2, ">", &schemes[SchemeNorm].fg);
		}
	}
}

static void grabfocus(void) {
	struct timespec ts = { .tv_sec = 0, .tv_nsec = 10000000 };
	Window fw; int i, rev;
	for (i = 0; i < 100; i++) {
		XGetInputFocus(dpy, &fw, &rev);
		if (fw == win) return;
		XSetInputFocus(dpy, win, RevertToParent, CurrentTime);
		nanosleep(&ts, NULL);
	}
	die("cannot grab focus");
}

static void grabkeyboard(void) {
	struct timespec ts = { .tv_sec = 0, .tv_nsec = 1000000 };
	if (embed) return;
	for (int i = 0; i < 1000; i++) {
		if (XGrabKeyboard(dpy, DefaultRootWindow(dpy), True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess)
			return;
		nanosleep(&ts, NULL);
	}
	die("cannot grab keyboard");
}

static void match(void) {
	char buf[sizeof text], *s;
	int tokc = 0;
	char *tokv[256];
	struct item *item, *lprefix = NULL, *lsubstr = NULL, *prefixend = NULL, *substrend = NULL;
	size_t textsize = textlen + 1;
	strcpy(buf, text);
	for (s = strtok(buf, " "); s && tokc < 256; tokv[tokc++] = s, s = strtok(NULL, " "));
	size_t len = tokc ? strlen(tokv[0]) : 0;
	matches = matchend = NULL;
	for (item = items; item && item->text; item++) {
		int i;
		for (i = 0; i < tokc; i++) if (!fstrstr(item->text, tokv[i])) break;
		if (i != tokc) continue;
		if (!tokc || !fstrncmp(text, item->text, textsize))
			appenditem(item, &matches, &matchend);
		else if (!fstrncmp(tokv[0], item->text, len))
			appenditem(item, &lprefix, &prefixend);
		else
			appenditem(item, &lsubstr, &substrend);
	}
	if (lprefix) {
		if (matches) { matchend->right = lprefix; lprefix->left = matchend; } else matches = lprefix;
		matchend = prefixend;
	}
	if (lsubstr) {
		if (matches) { matchend->right = lsubstr; lsubstr->left = matchend; } else matches = lsubstr;
		matchend = substrend;
	}
	curr = sel = matches;
	calcoffsets();
}

static void insert(const char *str, ssize_t n) {
	if (textlen + n > sizeof text - 1) return;
	memmove(&text[cursor+n], &text[cursor], sizeof text - cursor - MAX(n,0));
	if (n > 0) memcpy(&text[cursor], str, n);
	cursor += n;
	textlen += n;
	match();
}

static size_t nextrune(int inc) {
	ssize_t n;
	for (n = cursor + inc; n+inc >= 0 && (text[n]&0xC0)==0x80; n += inc);
	return n;
}

static void movewordedge(int dir) {
	if (dir < 0) {
		while (cursor > 0 && strchr(worddelimiters, text[nextrune(-1)])) cursor = nextrune(-1);
		while (cursor > 0 && !strchr(worddelimiters, text[nextrune(-1)])) cursor = nextrune(-1);
	} else {
		while (text[cursor] && strchr(worddelimiters, text[cursor])) cursor = nextrune(+1);
		while (text[cursor] && !strchr(worddelimiters, text[cursor])) cursor = nextrune(+1);
	}
}

static void keypress(XKeyEvent *ev) {
	char buf[64];
	int len;
	KeySym ksym = NoSymbol;
	Status status;
	len = XmbLookupString(xic, ev, buf, sizeof buf, &ksym, &status);
	switch (status) {
	default: return;
	case XLookupChars: goto insert;
	case XLookupKeySym:
	case XLookupBoth: break;
	}
	if (ev->state & ControlMask) {
		switch(ksym) {
		case XK_a: ksym = XK_Home; break;
		case XK_b: ksym = XK_Left; break;
		case XK_c: ksym = XK_Escape; break;
		case XK_d: ksym = XK_Delete; break;
		case XK_e: ksym = XK_End; break;
		case XK_f: ksym = XK_Right; break;
		case XK_g: ksym = XK_Escape; break;
		case XK_h: ksym = XK_BackSpace; break;
		case XK_i: ksym = XK_Tab; break;
		case XK_j: case XK_J: case XK_m: case XK_M: ksym = XK_Return; ev->state &= ~ControlMask; break;
		case XK_n: ksym = XK_Down; break;
		case XK_p: ksym = XK_Up; break;
		case XK_k: text[cursor] = '\0'; textlen = cursor; match(); break;
		case XK_u: insert(NULL, 0 - cursor); break;
		case XK_w:
			while (cursor > 0 && strchr(worddelimiters, text[nextrune(-1)])) insert(NULL, nextrune(-1) - cursor);
			while (cursor > 0 && !strchr(worddelimiters, text[nextrune(-1)])) insert(NULL, nextrune(-1) - cursor);
			break;
		case XK_y: case XK_Y:
			XConvertSelection(dpy, (ev->state & ShiftMask) ? clip : XA_PRIMARY, utf8, utf8, win, CurrentTime);
			return;
		case XK_Left: case XK_KP_Left: movewordedge(-1); goto draw;
		case XK_Right: case XK_KP_Right: movewordedge(+1); goto draw;
		case XK_Return: case XK_KP_Enter: break;
		case XK_bracketleft: cleanup(); exit(1);
		default: return;
		}
	} else if (ev->state & Mod1Mask) {
		switch(ksym) {
		case XK_b: movewordedge(-1); goto draw;
		case XK_f: movewordedge(+1); goto draw;
		case XK_g: ksym = XK_Home; break;
		case XK_G: ksym = XK_End; break;
		case XK_h: ksym = XK_Up; break;
		case XK_j: ksym = XK_Next; break;
		case XK_k: ksym = XK_Prior; break;
		case XK_l: ksym = XK_Down; break;
		default: return;
		}
	}
	switch(ksym) {
	default:
insert:
		if (!iscntrl((unsigned char)*buf)) insert(buf, len);
		break;
	case XK_Delete: case XK_KP_Delete:
		if (text[cursor] == '\0') return;
		cursor = nextrune(+1);
	case XK_BackSpace:
		if (cursor == 0) return;
		insert(NULL, nextrune(-1) - cursor);
		break;
	case XK_End: case XK_KP_End:
		if (text[cursor] != '\0') { cursor = textlen; break; }
		if (next) {
			curr = matchend; calcoffsets();
			curr = prev; calcoffsets();
			while (next && (curr = curr->right)) calcoffsets();
		}
		sel = matchend; break;
	case XK_Escape: cleanup(); exit(1);
	case XK_Home: case XK_KP_Home:
		if (sel == matches) { cursor = 0; break; }
		sel = curr = matches; calcoffsets(); break;
	case XK_Left: case XK_KP_Left:
		if (cursor > 0 && (!sel || !sel->left || lines > 0)) { cursor = nextrune(-1); break; }
		if (lines > 0) return;
	case XK_Up: case XK_KP_Up:
		if (sel && sel->left && (sel = sel->left)->right == curr) { curr = prev; calcoffsets(); }
		break;
	case XK_Next: case XK_KP_Next:
		if (!next) return;
		sel = curr = next; calcoffsets(); break;
	case XK_Prior: case XK_KP_Prior:
		if (!prev) return;
		sel = curr = prev; calcoffsets(); break;
	case XK_Return: case XK_KP_Enter:
		puts((sel && !(ev->state & ShiftMask)) ? sel->text : text);
		if (!(ev->state & ControlMask)) { cleanup(); exit(0); }
		if (sel) sel->out = 1;
		break;
	case XK_Right: case XK_KP_Right:
		if (text[cursor] != '\0') { cursor = nextrune(+1); break; }
		if (lines > 0) return;
	case XK_Down: case XK_KP_Down:
		if (sel && sel->right && (sel = sel->right) == next) { curr = next; calcoffsets(); }
		break;
	case XK_Tab:
		if (!sel) return;
		cursor = strnlen(sel->text, sizeof text - 1);
		memcpy(text, sel->text, cursor); text[cursor] = '\0';
		textlen = cursor;
		match();
		break;
	}
draw:
	drawmenu();
}

static void paste(void) {
	char *p, *q; int di; unsigned long dl; Atom da;
	if (XGetWindowProperty(dpy, win, utf8, 0, (sizeof text / 4) + 1, False, utf8, &da, &di, &dl, &dl, (unsigned char**)&p) == Success && p) {
		insert(p, (q = strchr(p, '\n')) ? q - p : (ssize_t)strlen(p));
		XFree(p);
	}
}

static void readstdin(void) {
	char *line = NULL; size_t i, cap = 256, linesiz = 0; ssize_t len;
	items = ecalloc(cap, sizeof(*items));
	for (i = 0; (len = getline(&line, &linesiz, stdin)) != -1; i++) {
		if (i + 1 >= cap) {
			cap *= 2;
			items = realloc(items, cap * sizeof(*items));
			if (!items) die("realloc:");
		}
		if (line[len-1] == '\n') line[len-1] = '\0';
		if (!(items[i].text = strdup(line))) die("strdup:");
		items[i].out = 0;
	}
	free(line);
	if (items) items[i].text = NULL;
	lines = MIN(lines, i);
}

static void run(void) {
	XEvent ev;
	while (!XNextEvent(dpy, &ev)) {
		if (XFilterEvent(&ev, win)) continue;
		switch (ev.type) {
		case DestroyNotify: if (ev.xdestroywindow.window == win) { cleanup(); exit(1); } break;
		case Expose: if (ev.xexpose.count == 0) drawmenu(); break;
		case FocusIn: if (ev.xfocus.window != win) grabfocus(); break;
		case KeyPress: keypress(&ev.xkey); break;
		case SelectionNotify: if (ev.xselection.property == utf8) { paste(); drawmenu(); } break;
		case VisibilityNotify: if (ev.xvisibility.state != VisibilityUnobscured) XRaiseWindow(dpy, win); break;
		}
	}
}

static void setup(void) {
	XWindowAttributes wa;
	XSetWindowAttributes swa;
	int x, y;

	clip = XInternAtom(dpy, "CLIPBOARD", False);
	utf8 = XInternAtom(dpy, "UTF8_STRING", False);

	loadfonts();
	lrpad = fonts[0].h;
	bh = fonts[0].h + 2;
	lines = MAX(lines, 0);
	mh = (lines + 1) * bh;
	if (height > 0) mh = height;

	/* geometry */
	int sw, sh;
	if (!XGetWindowAttributes(dpy, parentwin, &wa)) die("cannot get window attrs");

#ifdef XINERAMA
	{
		int n, i = 0, area = 0;
		XineramaScreenInfo *info = XineramaQueryScreens(dpy, &n);
		if (info && parentwin == root) {
			Window dw, w, pw, *dws; unsigned int du; int di;
			XGetInputFocus(dpy, &w, &di);
			if (mon >= 0 && mon < n) i = mon;
			else if (w != root && w != PointerRoot && w != None) {
				do { if (XQueryTree(dpy, (pw = w), &dw, &w, &dws, &du) && dws) XFree(dws); }
				while (w != root && w != pw);
				if (XGetWindowAttributes(dpy, pw, &wa)) {
					int a;
					for (int j = 0; j < n; j++)
						if ((a = INTERSECT(wa.x, wa.y, wa.width, wa.height, info[j])) > area)
							{ area = a; i = j; }
				}
			}
			if (mon < 0 && !area) {
				int di; unsigned int du; Window dw;
				XQueryPointer(dpy, root, &dw, &dw, &x, &y, &di, &di, &du);
				for (i = 0; i < n; i++) if (INTERSECT(x, y, 1, 1, info[i])) break;
			}
			sw = info[i].width; sh = info[i].height;
			mw = width > 0 ? width : sw;
			x = info[i].x_org + (sw - mw) / 2;
			y = info[i].y_org + (sh - mh) / 2;
			XFree(info);
			goto geom_done;
		}
		if (info) XFree(info);
		sw = wa.width; sh = wa.height;
	}
#else
	sw = wa.width; sh = wa.height;
#endif
	mw = width > 0 ? width : sw;
	x = (sw - mw) / 2;
	y = (sh - mh) / 2;

#ifdef XINERAMA
geom_done:
#endif

	promptw = (prompt && *prompt) ? textw(prompt) - lrpad / 4 : 0;
	inputw = mw / 3;
	leftarroww = textw("<");
	rightarroww = textw(">");
	match();

	/* create window */
	swa.override_redirect = True;
	swa.background_pixel = schemes[SchemeNorm].bg.pixel;
	swa.event_mask = ExposureMask | KeyPressMask | VisibilityChangeMask;
	win = XCreateWindow(dpy, root, x, y, mw, mh, borderwidth,
	                    CopyFromParent, CopyFromParent, CopyFromParent,
	                    CWOverrideRedirect | CWBackPixel | CWEventMask, &swa);
	XSetWindowBorder(dpy, win, schemes[SchemeSel].bg.pixel);
	XSetClassHint(dpy, win, &(XClassHint){"fimenu","fimenu"});

	if (!(xim = XOpenIM(dpy, NULL, NULL, NULL))) die("XOpenIM failed");
	xic = XCreateIC(xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
	                XNClientWindow, win, XNFocusWindow, win, NULL);

	gc = XCreateGC(dpy, win, 0, NULL);
	xftd = XftDrawCreate(dpy, win, DefaultVisual(dpy, screen), DefaultColormap(dpy, screen));

	XMapRaised(dpy, win);
	if (embed) {
		XReparentWindow(dpy, win, parentwin, x, y);
		XSelectInput(dpy, parentwin, FocusChangeMask | SubstructureNotifyMask);
		Window dw, *dws; unsigned int du;
		if (XQueryTree(dpy, parentwin, &dw, &dw, &dws, &du) && dws) {
			for (unsigned int i = 0; i < du && dws[i] != win; i++) XSelectInput(dpy, dws[i], FocusChangeMask);
			XFree(dws);
		}
		grabfocus();
	}
	drawmenu();
}

static void usage(void) {
	die("usage: fimenu [-bfiv] [-l lines] [-p prompt] [-fn font] [-m monitor]\n"
	    "             [-nb color] [-nf color] [-sb color] [-sf color] [-w windowid]");
}

static void getcolor(const char *name, Clr *col) {
	if (!XftColorAllocName(dpy, DefaultVisual(dpy, screen), DefaultColormap(dpy, screen), name, col))
		die("cannot allocate color '%s'", name);
}

int main(int argc, char *argv[]) {
	XWindowAttributes wa;
	int i, fast = 0;

	for (i = 1; i < argc; i++)
		if (!strcmp(argv[i], "-v")) { puts("fimenu-"VERSION); exit(0); }
		else if (!strcmp(argv[i], "-b")) topbar = 0;
		else if (!strcmp(argv[i], "-f")) fast = 1;
		else if (!strcmp(argv[i], "-i")) { fstrncmp = strncasecmp; fstrstr = cistrstr; }
		else if (i + 1 == argc) usage();
		else if (!strcmp(argv[i], "-l")) lines = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-m")) mon = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-p")) prompt = argv[++i];
		else if (!strcmp(argv[i], "-fn")) fontnames[0] = argv[++i];
		else if (!strcmp(argv[i], "-nb")) getcolor(argv[++i], &schemes[SchemeNorm].bg);
		else if (!strcmp(argv[i], "-nf")) getcolor(argv[++i], &schemes[SchemeNorm].fg);
		else if (!strcmp(argv[i], "-sb")) getcolor(argv[++i], &schemes[SchemeSel].bg);
		else if (!strcmp(argv[i], "-sf")) getcolor(argv[++i], &schemes[SchemeSel].fg);
		else if (!strcmp(argv[i], "-w")) embed = argv[++i];
		else usage();

	if (!setlocale(LC_CTYPE, "") || !XSupportsLocale())
		fputs("warning: no locale support\n", stderr);
	init_tolower_lut();
	if (!(dpy = XOpenDisplay(NULL))) die("cannot open display");
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	if (!embed || !(parentwin = strtol(embed, NULL, 0))) parentwin = root;
	if (!XGetWindowAttributes(dpy, parentwin, &wa)) die("cannot get window attrs");

	/* default colors */
	getcolor("#ffffff", &schemes[SchemeNorm].fg);
	getcolor("#000000", &schemes[SchemeNorm].bg);
	getcolor("#000000", &schemes[SchemeSel].fg);
	getcolor("#ffffff", &schemes[SchemeSel].bg);
	getcolor("#ffffff", &schemes[SchemeOut].fg);
	getcolor("#000000", &schemes[SchemeOut].bg);

	if (fast && !isatty(0)) { grabkeyboard(); readstdin(); }
	else { readstdin(); grabkeyboard(); }
	setup();
	run();
	return 1;
}
