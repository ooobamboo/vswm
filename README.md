# vswm

vswm is a small C window manager for X11 with a vertical-workspace model inspired by niri.
Monitors sit side by side; each monitor has a vertical stack of workspaces; each workspace is
a horizontally scrolling row of columns, with windows stacked vertically in each column.

## Build and install

Requires a C99 compiler and the `libX11` and `libXinerama` development packages
(on Debian/Ubuntu: `libx11-dev` and `libxinerama-dev`).

```sh
make
make install                 # PREFIX defaults to /usr/local; DESTDIR is honoured
```

Optional debug build and static check:

```sh
make DEBUG=1                 # state dumps (VSWM_DUMP=1), -Wshadow/-Wundef, ASan/UBSan
make check                   # strict compile check (-Werror)
```

Start `vswm` from your X session in place of the existing window manager, for example:

```sh
exec vswm
```

## Configuration

The default configuration lives in `config.def.h`. The first build copies it to
`config.h`; edit `config.h` and rebuild. `config.h` is ignored by git, so local changes
stay out of the repository; delete it to restore the defaults. There is no runtime
configuration file or reload mechanism.

| Option                                      | Meaning                                                                                                     |
| ------------------------------------------- | ----------------------------------------------------------------------------------------------------------- |
| `MODKEY`                                    | Modifier used as `Mod` (default `Mod4Mask`, Super)                                                          |
| `GAP`                                       | Edge and inter-column/inter-window gap                                                                      |
| `BORDER`, `FS_BORDER`                       | Normal and fullscreen window border width                                                                   |
| `COLW_PROP`                                 | Initial column width as a share of the work area                                                            |
| `MINCOLW`                                   | Minimum column width                                                                                        |
| `MINWIN`                                    | Minimum height of a tiled window                                                                            |
| `FLOATW_PROP`, `FLOATH_PROP`                | Initial floating-window size as shares of the work area                                                     |
| `MINFLOAT`                                  | Minimum outer size of a floating window                                                                     |
| `AUTOFLOAT_MAXW`, `AUTOFLOAT_MAXH`          | Windows whose maximum size hints are below both bounds auto-float (as do windows with equal min/max height) |
| `RESIZE_PROP`                               | Resize step as a share of the work area                                                                     |
| `MOVE_STEP`                                 | Pixels a floating window moves per keypress                                                                 |
| `CROSS_EDGE`                                | Whether focus/move actions cross monitor and workspace edges                                                |
| `MOUSE_FLOAT`, `MOUSE_MOVE`, `MOUSE_RESIZE` | Buttons used with `Mod` for floating toggle, float drag, resize                                             |
| `colors`                                    | X colour names for focused, normal, and urgent borders                                                      |
| `xtermcmd`, `menucmd`                       | Programs launched by the default spawn bindings                                                             |
| `keys`                                      | Key bindings: `{ modifiers, keysym, func, arg, norepeat }`                                                  |

Clients that request attention with `XUrgencyHint` are marked with the urgent border colour
until focused. A denied `_NET_ACTIVE_WINDOW` request also marks its client urgent.

## Window rules

`config.def.h` has a dwm-style positional `rules[]` table (see the comments there for
the column order).

An opening rule row is:

`{ class, title, flags, workspace, monitor, width, height, pos }`

- `class` / `title`: POSIX ERE matched anywhere in `WM_CLASS` (class or instance)
  and `_NET_WM_NAME` (fallback `WM_NAME`); `NULL` matches any.
- `flags`: bitwise OR of `RULE_FLOAT`, `RULE_TILED`, `RULE_FULLSCREEN`,
  `RULE_NO_FULLSCREEN`, `RULE_MAXIMIZED`, `RULE_NO_MAXIMIZED`, `RULE_FOCUS`, and
  `RULE_NO_FOCUS`.
- `workspace` / `monitor`: 1-based target index (`0` = current); missing/invalid
  targets fall back. Windows opened on a non-focused target are not auto-focused unless
  `RULE_FOCUS` is set.
- `width` / `height`: `0` = default, `-1` = auto/reset, `(0,1]` = share of the
  work area, `>1` = pixels.
- `pos`: `"anchor x y"` relative to the work area (`top-left`, `top-right`,
  `bottom-left`, `bottom-right`, `top`, `bottom`, `left`, `right`).

```c
static const Rule rules[] = {
    /* class         title                  flags                         ws mon width height pos */
    { "firefox",     "^Picture-in-Picture$", RULE_FLOAT,                   0,  0,  480,  270,  "bottom-left 32 32" },
    { "^GIMP$",      NULL,                  RULE_MAXIMIZED | RULE_TILED,  0,  0 },
    { NULL,          "^Chat$",              RULE_NO_FOCUS,                2,  0 },
};
```

Rules are checked in order and later matching rows override earlier fields. Dynamic
size/border rules and compositor-only niri properties are not implemented.

## Default keys

`Mod` below means the configured `MODKEY` (Super/Mod4 by default).

| Keys                             | Action                                                                                                                    |
| -------------------------------- | ------------------------------------------------------------------------------------------------------------------------- |
| `Mod+Shift+Return`, `Mod+d`      | Launch `xterm`, `bemenu-run`                                                                                              |
| `Mod+Shift+c`, `Mod+Shift+q`     | Close focused window, quit                                                                                                |
| `Mod+h/l`, `Mod+j/k`             | Focus column left/right, focus window down/up                                                                             |
| `Mod+Shift+h/l`, `Mod+Shift+j/k` | Move column left/right, move window down/up                                                                               |
| `Mod+Alt+h/j/k/l`                | Focus monitor                                                                                                             |
| `Mod+Alt+Ctrl+h/j/k/l`           | Move focused column to monitor                                                                                            |
| `Mod+Alt+Shift+h/j/k/l`          | Move focused window (including a float) to monitor                                                                        |
| `Mod+n/p`                        | Focus workspace down/up                                                                                                   |
| `Mod+Ctrl+n/p`                   | Move focused column to the adjacent workspace                                                                             |
| `Mod+Shift+n/p`                  | Move focused window (including a float) to the adjacent workspace                                                         |
| `Mod+1..9`                       | Switch to workspace                                                                                                       |
| `Mod+Ctrl+1..9`                  | Send focused column to workspace                                                                                          |
| `Mod+Shift+1..9`                 | Send focused window (including a float) to workspace                                                                      |
| `Mod+y/o`, `Mod+u/i`             | Narrow/widen focused column, shorten/tall focused window                                                                  |
| `Mod+space`, `Mod+Shift+space`   | Toggle floating, switch tiling/floating layer                                                                             |
| `Mod+e`, `Mod+f`, `Mod+Return`   | Maximize focused column, fullscreen, center column/float                                                                  |
| `Mod+,`, `Mod+.`                 | Consume-or-expel window left/right: merge a lone window into that side, or expel a stacked window into a new column there |

Mouse: clicking a window focuses it; with `Mod` held, `MOUSE_FLOAT` toggles floating,
`MOUSE_MOVE` drags a floating window, and `MOUSE_RESIZE` resizes a column/window or float edge.

`CROSS_EDGE` defaults to 1, so focus and move actions continue into adjacent monitors or
workspaces at the corresponding edge. Resize increments default to 10% of the work area.
Column widths stay within the width hints of the windows in the column, and resizing a
tiled window's height stops at its height hints. With a float focused, resize keys change
its size and `Mod+Shift+h/j/k/l` move it; `Mod+j/k` moves between floats on the floating
layer without crossing workspaces. Toggling maximize on a fullscreen column takes effect
when it leaves fullscreen.


### Workspaces and columns

New tiled windows are inserted to the right of the focused column. Dialogs, utilities,
transients, windows with small maximum size hints, and fixed-height windows float
instead. A workspace always keeps an empty tail workspace at the bottom; workspace number
keys clamp to the last existing workspace (the empty tail) and do not synthesize empty
workspaces between the first and target.

Toggling a tiled window to floating keeps its current size and places it 50 pixels down and
right of its tile (or at the rule's `pos` if one is set), clamped with top-left precedence;
centering an oversized float leaves it at the work area's top-left, and a fullscreen window
toggled to floating takes the default float size at the work area's top-left. Toggling a float
back to tiled gives it a column fixed to the float's width. A floating transient stays above
its parent when the parent is raised.

An emptied source workspace is pruned, so workspaces stay packed from the top and number keys
do not land on leftover blanks. `Mod+Ctrl+n/p` moves the focused column to the adjacent
workspace; `Mod+Shift+n/p` moves just the focused window (including a focused float),
leaving the rest of its column behind. `Mod+Ctrl+1..9` and `Mod+Shift+1..9` do the same for a
numbered workspace. The same rule applies to monitors with `Mod+Alt+Ctrl+h/j/k/l` (column) and
`Mod+Alt+Shift+h/j/k/l` (window). A floating window is a window, not a column: window moves
carry it, while column moves leave it alone.

A fullscreen window travels with its column and keeps fullscreen. A window that enters
fullscreen or EWMH-maximized state while sharing a column is moved into a column of its own,
and returning to normal keeps it in that column — niri does not remember the original column.
A column that gains a tile by consuming drops fullscreen/maximized rather than mixing tiled and
fullscreen windows, so `Mod+,` / `Mod+.` can merge a neighbour into a fullscreen column.
`Mod+j/k` and `Mod+Shift+j/k` do not move focus behind the fullscreen window inside its column;
at the column edge, `Mod+j/k` crosses to the adjacent workspace, while `Mod+Shift+j/k` moves
the fullscreen column (keeping fullscreen) to that workspace.

## EWMH and external bars

External bars are supported. Dock windows (`_NET_WM_WINDOW_TYPE_DOCK`) and desktop windows
(`_NET_WM_WINDOW_TYPE_DESKTOP`) are mapped but not tiled; `_NET_WM_STRUT` and
`_NET_WM_STRUT_PARTIAL` reserve screen-edge space. Strut handling tracks up to eight dock
windows. `_NET_WM_STRUT_PARTIAL` ranges are intersected with monitor edges, so separate bars
can reserve space on separate monitors; legacy `_NET_WM_STRUT` applies across the
corresponding root-screen edge. Removing a strut property or unmapping/destroying its dock
releases its reservation. Struts can reserve only edges of the root screen; they cannot
describe a bar on an internal monitor edge.

vswm publishes `_NET_SUPPORTED`, `_NET_SUPPORTING_WM_CHECK`, `_NET_CLIENT_LIST`,
`_NET_ACTIVE_WINDOW`, `_NET_FRAME_EXTENTS`, `_NET_WORKAREA`, `_NET_NUMBER_OF_DESKTOPS`,
`_NET_CURRENT_DESKTOP`, `_NET_DESKTOP_NAMES`, `_NET_DESKTOP_VIEWPORT`, and
`_NET_WM_DESKTOP`. The EWMH desktop list is global and flattened in monitor order: every
monitor's workspaces appear as consecutive desktops whose `_NET_DESKTOP_VIEWPORT` entry is
that monitor's head origin, names restart at 1 per monitor, and `_NET_CURRENT_DESKTOP` is
the selected monitor's current workspace. `_NET_WM_DESKTOP` is kept up to date as windows
move between workspaces or monitors. This lets bars such as polybar's
`internal/xworkspaces` with `group-by-monitor = true` and `pin-workspaces = true` show
each monitor's own workspaces. `_NET_WORKAREA` stays a single four-value rectangle for the
selected monitor.

vswm handles `_NET_ACTIVE_WINDOW`, `_NET_CLOSE_WINDOW`, `_NET_CURRENT_DESKTOP`, and
fullscreen / maximized (`_NET_WM_STATE_MAXIMIZED_VER` and `_NET_WM_STATE_MAXIMIZED_HOR`)
requests through `_NET_WM_STATE`. Window types `DOCK`, `DESKTOP`, `DIALOG`, and `UTILITY` are
recognised. Other `_NET_WM_STATE` atoms set by clients are preserved, but fullscreen and
maximized are the only states vswm adds or removes. A maximize-to-edges request on a floating
window tiles and maximizes it and returns it to floating on unmaximize; `Mod+e`
(`is_full_width`) is a column property instead and never floats a window back. As in niri, a
single per-window `restore_to_floating` flag tracks this across mode changes: maximizing from
floating, then entering fullscreen, unfullscreening (returns to maximized) and unmaximizing
ends floating again; unmaximizing *while* fullscreen only clears the maximized flag, and the
later unfullscreen returns the window to floating. A maximized or fullscreen request on a
window sharing a column gives it a column of its own, and unfullscreening/unmaximizing keeps
it in that column unless it returns to floating via `restore_to_floating`.

## Limitations

- No built-in bar or text rendering; settings are compile-time with no runtime reload.
- EWMH support is partial: fullscreen and maximized are the only supported `_NET_WM_STATE`s; no
  client stacking list (`_NET_CLIENT_LIST_STACKING`) or `_NET_WM_PING`. EWMH has only one
  current desktop, so a bar on a non-focused monitor cannot mark that monitor's current
  workspace as active from EWMH desktop state alone.
- Xinerama output names are unavailable, so window-rule `open_monitor` uses a 1-based
  monitor index; workspaces are numeric, so `open_workspace` uses a 1-based index. At
  most eight monitors and 16 workspaces per monitor are supported. Monitor discovery is
  refreshed when the root window is resized.
- A column taller than its monitor can extend below the screen. A client withdrawing itself
  while being hidden during a workspace switch can be remapped when revisited.
- Configuration changes require a restart; `SIGHUP`/termination performs a graceful shutdown
  by reparenting managed clients back to the root window.

## License

vswm is MIT licensed. Portions derived from dwm retain its MIT/X Consortium notice; see
`LICENSE`.
