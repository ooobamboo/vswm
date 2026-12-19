#define MODKEY          Mod4Mask        /* Super */

#define GAP             0               /* edge and inter-column/inter-window gap */
#define BORDER          2               /* window border width */
#define FS_BORDER       0               /* border width in fullscreen */
#define FLOATW_PROP     0.5             /* new float, share of the work area */
#define FLOATH_PROP     0.6
#define AUTOFLOAT_MAXW  600             /* a window that cannot grow past */
#define AUTOFLOAT_MAXH  400
#define COLW_PROP       0.5             /* new column, share of the work area */
#define MINFLOAT        32              /* smallest float (outer size) */
#define MINCOLW         96              /* smallest column width */
#define MINWIN          32              /* minimum height for a tiled window */
#define RESIZE_PROP     0.10            /* resize step as work-area share */
/* 1: focus/move actions cross monitor and workspace edges.
 * 0: crossing is limited to the dedicated keys:
 * Mod+Alt+h/j/k/l focuses monitors; add Ctrl to move the column, Shift to move the window.
 * Mod+n/p switches workspaces; add Ctrl to move the column, Shift to move the window.
 */
#define CROSS_EDGE      1
#define MOVE_STEP       32              /* pixels a float moves per keypress */

#define MOUSE_FLOAT     Button2         /* Mod + middle toggles floating */
#define MOUSE_MOVE      Button1         /* Mod + left drags a float */
#define MOUSE_RESIZE    Button3         /* Mod + right resizes window edges */

/* X colour *names*: any name works, "#6dade3" or "steelblue" */
enum { ColFocus, ColNormal, ColUrgent };
static const char *colors[3] = { "#005577", "#444444", "#ff5555" };

static const char *const xtermcmd[] = { "xterm", NULL };
static const char *const menucmd[] = { "bemenu-run", NULL };

#define DIR(x, y)       {.d = {(x), (y)}}
#define WSKEYS(KEY, N) \
	{ MODKEY,             KEY, switchws,    {.i = (N)} }, \
	{ MODKEY|ControlMask, KEY, movecoltows, {.i = (N)} }, \
	{ MODKEY|ShiftMask,   KEY, movewintows, {.i = (N)} }

/* { modifiers, keysym, func, arg, norepeat } */
static const Bind keys[] = {
	/* spawn and session */
	{ MODKEY|ShiftMask,             XK_Return,    spawn,       {.v = xtermcmd} },
	{ MODKEY,                       XK_d,         spawn,       {.v = menucmd} },
	{ MODKEY|ShiftMask,             XK_c,         killclient,  {0}, 1 },
	{ MODKEY|ShiftMask,             XK_q,         quit,        {0} },

	/* focus: column left/right, window up/down */
	{ MODKEY,                       XK_h,         focuscol,    {.i = -1} },
	{ MODKEY,                       XK_l,         focuscol,    {.i = +1} },
	{ MODKEY,                       XK_j,         focuswin,    {.i = +1} },
	{ MODKEY,                       XK_k,         focuswin,    {.i = -1} },

	/* move: column left/right, window inside its column up/down */
	{ MODKEY|ShiftMask,             XK_h,         movecol,     {.i = -1} },
	{ MODKEY|ShiftMask,             XK_l,         movecol,     {.i = +1} },
	{ MODKEY|ShiftMask,             XK_j,         movewin,     {.i = +1} },
	{ MODKEY|ShiftMask,             XK_k,         movewin,     {.i = -1} },

	/* monitors: focus, move column, or move window */
	{ MODKEY|Mod1Mask,              XK_h,         focusmon,    DIR(-1,  0) },
	{ MODKEY|Mod1Mask,              XK_l,         focusmon,    DIR(+1,  0) },
	{ MODKEY|Mod1Mask,              XK_j,         focusmon,    DIR( 0, +1) },
	{ MODKEY|Mod1Mask,              XK_k,         focusmon,    DIR( 0, -1) },
	{ MODKEY|Mod1Mask|ControlMask,  XK_h,         sendcolmon,  DIR(-1,  0) },
	{ MODKEY|Mod1Mask|ControlMask,  XK_l,         sendcolmon,  DIR(+1,  0) },
	{ MODKEY|Mod1Mask|ControlMask,  XK_j,         sendcolmon,  DIR( 0, +1) },
	{ MODKEY|Mod1Mask|ControlMask,  XK_k,         sendcolmon,  DIR( 0, -1) },
	{ MODKEY|Mod1Mask|ShiftMask,    XK_h,         sendwinmon,  DIR(-1,  0) },
	{ MODKEY|Mod1Mask|ShiftMask,    XK_l,         sendwinmon,  DIR(+1,  0) },
	{ MODKEY|Mod1Mask|ShiftMask,    XK_j,         sendwinmon,  DIR( 0, +1) },
	{ MODKEY|Mod1Mask|ShiftMask,    XK_k,         sendwinmon,  DIR( 0, -1) },

	/* workspaces: focus, move column, or move single window */
	{ MODKEY,                       XK_n,         focusws,     {.i = +1} },
	{ MODKEY,                       XK_p,         focusws,     {.i = -1} },
	{ MODKEY|ControlMask,           XK_n,         stepcoltows, {.i = +1} },
	{ MODKEY|ControlMask,           XK_p,         stepcoltows, {.i = -1} },
	{ MODKEY|ShiftMask,             XK_n,         stepwintows, {.i = +1} },
	{ MODKEY|ShiftMask,             XK_p,         stepwintows, {.i = -1} },

	WSKEYS(XK_1, 0), WSKEYS(XK_2, 1), WSKEYS(XK_3, 2),
	WSKEYS(XK_4, 3), WSKEYS(XK_5, 4), WSKEYS(XK_6, 5),
	WSKEYS(XK_7, 6), WSKEYS(XK_8, 7), WSKEYS(XK_9, 8),

	/* resize width/height */
	{ MODKEY,                       XK_y,         resize,      DIR(-1,  0) },
	{ MODKEY,                       XK_o,         resize,      DIR(+1,  0) },
	{ MODKEY,                       XK_u,         resize,      DIR( 0, -1) },
	{ MODKEY,                       XK_i,         resize,      DIR( 0, +1) },

	/* column state and floating layer */
	{ MODKEY,                       XK_space,     togglefloat, {0} },
	{ MODKEY|ShiftMask,             XK_space,     togglelayer, {0} },
	{ MODKEY,                       XK_e,         togglemax,   {0} },
	{ MODKEY,                       XK_f,         togglefs,    {0} },
	{ MODKEY,                       XK_Return,    centercol,   {0} },

	/* consume from the neighbouring column, or expel to that side */
	{ MODKEY, XK_comma,  consume_or_expel_window, {.i = -1} },
	{ MODKEY, XK_period, consume_or_expel_window, {.i = +1} },
};
