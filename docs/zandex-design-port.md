# Zandex design port

The OS follows the Figma file "Zandex" (fileKey AI24JCnza2hMqI8i7nZyjn) one to
one: colours, layout, type, wording and behaviour. Where the design shows
something the OS does not have, it is built. Figma leads.

## How a screen is checked

1. Build: `cmake --build build --target iso`, then
   `bash /mnt/d/Tools/zandex/design/make-design-iso.sh` for
   `build/iboot-1440.iso`: the same system with `video=1440x900` in
   iboot.cfg, so the screen is the size of the Figma frames.
2. Boot it headless with QMP: `D:/Tools/zandex/design/run-1440.sh -qmp
   tcp:127.0.0.1:4444,server=on,wait=off` (from the repo).
3. Drive it with `D:/Tools/zandex/design/qmp.py` (`shot NAME`, `keys`,
   `type`, `click X Y`, `move X Y`, `quit`); screenshots land in the repo
   folder (QEMU's working directory): delete them after.
4. Compare with the frame's export in `D:/Tools/zandex/design/ref/` using
   `cmp.py REF SHOT OUT [x y w h]` (in WSL, needs python3-pil): the design,
   the screenshot and a difference map.
5. Read exact values (positions, sizes, colours, fonts, letter spacing,
   wording) from the Figma nodes, never from the picture.

## Decisions

- Text: fonts are loaded by em size (as Figma sizes them) without the
  x-height nudge, so words are as wide as in Figma. Letter spacing is
  `Canvas::text(..., tracking)` in px (percent x size / 100).
- Icons: the design's 124 icons, exported from Figma into `assets/icons`
  (white, tinted when drawn), also under the older names the code used.
- Surfaces on the wallpaper use `overlay/bg` and `overlay/border`.
- The device name is the setting `device.name` ("zandex" until renamed).
- Names that only the system reads (target triple, `\EFI\InstantOS`, the
  ext4 label, `INSTANTOS_*`) stay as they are.

## Screens

Status: done (matches the frame), partial (what is missing is listed), todo.

### Shell
| Frame | Status | Notes |
| --- | --- | --- |
| 01 Lock screen | done | the glance line (next event, notifications) appears once Calendar and notifications exist; the battery once there is a battery driver |
| 02 Desktop · Files | partial | taskbar done (Music's tile appears once Music is installed); the Files window is Apps 01 |
| 03 Launcher | done | apps the design pins that do not exist yet (Music, Photos, Mail, Calendar, Calculator) appear once built; app names change with their redesigns; More opens Files until Files has Recent |
| 04 Launcher · Search results | done | settings results come from the Settings app's index (settings/src/search_index.inc); "last opened" waits for app usage history |
| 05 Quick settings | done | Bluetooth and Battery saver say Unavailable (no Bluetooth stack, no battery driver); the media card appears once apps publish what they play; brightness is a software filter (no backlight control yet) |
| 06 Notifications & calendar | done | apps post with ui::notify (or /bin/notify); the calendar's events come with the Calendar app |
| 07 Window switcher | done | Alt+Tab (the kernel keeps it from windows); virtual desktops, Super+Left/Right |
| 08 Snap layouts | done | opens at once on the maximize button (no delay in the design) |
| 09 Context menus | todo | needs desktop icons (System, ~/Desktop items, Trash: a 48 px white tile with the icon, the name under it, selection on the soft accent with an accent ring), a Trash folder (~/.local/share/Trash), the file menu (Open, Open with > apps, Cut, Copy, Rename, Share, Add to Starred, Properties, Move to Trash) and the desktop menu (New folder, New document >, Paste, Sort icons by >, Refresh, Change wallpaper, Display settings, Open terminal here) |
| 10 Power dialog | done | the unsaved-work list needs apps to report unsaved work; the update note needs updates; Sleep needs suspend |
| 11 Volume overlay & low battery | todo | new |

### Settings
01 Home, 02 System · Display, 03 System · Sound, 04 Network · Wi-Fi,
05 Bluetooth & devices, 06 Appearance, 07 Accounts · Add user, 08 Time &
language · Date & time, 09 Updates · Downloading, 10 Privacy & security,
11 Apps · Installed, 12 Accessibility, 13 Search results: todo.

### Apps
01 Files · Grid & preview, 02 Files · Copy conflict, 03 Store · Discover,
04 Store · App detail · Installing, 05 Music · Library (new app), 06 Photos ·
Viewer (new app), 07 System monitor, 08 Notes · Editor (new app), 09 Terminal
· Split panes, 10 Browser · New tab & downloads, 11 Calendar · Week (new
app), 12 Calculator & Clock (new apps), 13 Mail · Inbox (new app), 14
Weather (new app): todo.

### Setup & sign-in
| Frame | Status | Notes |
| --- | --- | --- |
| 01 Boot | partial | dark splash done; the light one needs the mode before sign-in |
| 02-06 Installer | todo | |
| 07-09 First start | todo | |
| 10 Sign-in · Wrong password | done | "Use recovery key" says there is no key (no recovery keys yet) |
| 11 Sign-in · Choose user | done | |
| 12 Restart · Installing update | todo | |

Not designed but needed: what the accessibility button on the sign-in
screen opens.
