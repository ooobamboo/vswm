# vswm

A small C window manager for X11 with a vertical-workspace model inspired by niri.
Monitors sit side by side; each monitor has a vertical stack of workspaces; each workspace is
a horizontally scrolling row of columns, with windows stacked vertically in each column.

## Build and install

Requires a C99 compiler and the `libX11` and `libXinerama` development packages
(on Debian/Ubuntu: `libx11-dev`, `libxinerama-dev`).

```sh
make
make install                 # PREFIX defaults to /usr/local; DESTDIR is honoured
make debug                   # optional: -DVSWM_CHECK -g, enables VSWM_DUMP=1 state dumps
```

Start `vswm` from your X session in place of the existing window manager (`exec vswm`).
`./package.sh` creates a standalone source tarball.

## Configuration

No `config.h` to edit or recompile: vswm reads a runtime config file and reloads it on save
(`auto_reload`), via `reloadconfig`, or on `SIGUSR1`. With no config file it uses built-in
defaults; bad lines are warned about and skipped, never aborting the WM.

The first existing path wins (the first candidate path is also watched, so creating it
later triggers a reload):

1. `-c` / `--config`
2. `$VSWM_CONFIG`
3. `$XDG_CONFIG_HOME/vswm/config` (or `~/.config/vswm/config`)
4. `~/.vswmrc`

Quick start:

```sh
mkdir -p ~/.config/vswm
cp config/vswmrc ~/.config/vswm/config
```

`config/vswmrc` is the annotated template with all settings, bindings, mouse binds and window rules;
it is also installed as `$(PREFIX)/share/doc/vswm/vswmrc.example`. Minimal config files work
too — unspecified settings keep their built-in defaults.

## Default keys

`Mod` is the configured `modkey` (`Super`/`Mod4` by default). See `config/vswmrc` for mouse binds
and window rules.

| Keys | Action |
|---|---|
| `Mod+Shift+Return`, `Mod+d` | Launch `xterm`, `bemenu-run` |
| `Mod+Shift+c`, `Mod+Shift+q` | Close focused window, quit |
| `Mod+h/l`, `Mod+j/k` | Focus column left/right, focus window down/up |
| `Mod+Shift+h/l`, `Mod+Shift+j/k` | Move column left/right, move window down/up |
| `Mod+Alt+h/j/k/l` | Focus monitor |
| `Mod+Alt+Ctrl+h/j/k/l` | Move focused column to monitor |
| `Mod+Alt+Shift+h/j/k/l` | Move focused window (including a float) to monitor |
| `Mod+n/p` | Focus workspace down/up |
| `Mod+Ctrl+n/p` | Move focused column to the adjacent workspace |
| `Mod+Shift+n/p` | Move focused window (including a float) to the adjacent workspace |
| `Mod+1..9` | Switch to workspace |
| `Mod+Ctrl+1..9` | Send focused column to workspace |
| `Mod+Shift+1..9` | Send focused window (including a float) to workspace |
| `Mod+y/o`, `Mod+u/i` | Narrow/widen focused column, shorten/tall focused window |
| `Mod+space`, `Mod+Shift+space` | Toggle floating, switch tiling/floating layer |
| `Mod+e`, `Mod+f`, `Mod+Return` | Maximize focused column, fullscreen, center column/float |
| `Mod+,`, `Mod+.` | Consume-or-expel window left/right |

## Limitations

- No built-in bar, text rendering, or socket/CLI IPC.
- Partial EWMH: only fullscreen and maximized `_NET_WM_STATE`s; no `_NET_CLIENT_LIST_STACKING` or `_NET_WM_PING`.
- Xinerama output names are unavailable: `open_monitor` uses a 1-based monitor index; `open_workspace` uses a 1-based workspace index. At most 8 monitors and 16 workspaces per monitor.
- `SIGHUP`/`SIGTERM` shuts down gracefully; `SIGUSR1` reloads config.

## License

MIT; portions derived from dwm retain its MIT/X Consortium notice. See `LICENSE`.
