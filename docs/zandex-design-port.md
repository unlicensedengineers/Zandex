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
| 09 Context menus | done | desktop icons (System, ~/Desktop, Trash) and both menus; Share is off until there is something to share with |
| 10 Power dialog | done | the unsaved-work list needs apps to report unsaved work; the update note needs updates; Sleep needs suspend |
| 11 Volume overlay & low battery | done | banners for every new notification; the low-battery one itself needs a battery driver |

### Settings
Shared: the window is 1160 x 784; the sidebar has the design's categories
(Network before Bluetooth & devices, Appearance, Updates); a top page's
title is 24 down, a sub-page has its breadcrumb; rows, toggles (with their
On/Off), selects, sliders, chips, the top card, group headings with a link
and dialogs (the Add a user one) are the design's.

| Frame | Status | Notes |
| --- | --- | --- |
| 01 Home | done | Rename opens About (no rename dialog yet); the version tile has no updates to offer (no update system) |
| 02 System · Display | done | one display: the arrangement shows it alone, Identify shows its number; resolution, scale and refresh offer the mode in use; brightness is the desktop's software dimming; Night light is on/off (no schedule yet); HDR unavailable. Graphics (presentation) stays below |
| 03 System · Sound | done | outputs as radios, the volume on the one in use; the volume mixer is real (audio-manager names streams by program, `audio.app.NAME`, `audio.playing`); Input says recording isn't supported yet; latency stays under Advanced |
| 04 Network · Wi-Fi | done | no Wi-Fi driver: the page says so in the design's places; Ethernet uses the same top card |
| 05 Bluetooth & devices | done | no Bluetooth stack: the switch is off; the cards are the keyboard, pointer and sound output; Other devices lists the disks |
| 06 Appearance | done | Match sunset and Change every day come later; Text size needs UI scaling; accent colour and Start under More |
| 07 Accounts · Add user | done | rows open a question (password, access, remove); Guest access comes later |
| 08 Time & language · Date & time | done | time zones are real (timezone.hpp: a zone table with EU/US/AU/NZ summer time; time.zone, time.24h, time.week-start) and every clock and calendar shows local time; Set time automatically and the server are honoured by network-manager; the search dropdown is as in this frame |
| 09 Updates · Downloading | done | no update service: the card says so; what's new lists this version's real changes; app updates are in Store |
| 10 Privacy & security | done | firewall and disk encryption: not yet; camera, microphone, location: no support; notification banners are a real switch |
| 11 Apps · Installed | done | sizes are the bundle folders'; Uninstall for apps in ~/Apps; App settings and Reset app data later |
| 12 Accessibility | done | pointer size, mono audio, screen flash and reduce motion work; text size, high contrast, magnifier, sticky keys, screen reader later |
| 13 Search results | done | |

### Apps
| Frame | Status | Notes |
| --- | --- | --- |
| 01 Files · Grid & preview | done | Share waits for something to share with; tags and photo details (taken, camera, where) need EXIF and a tag store; pictures open in Notepad until Photos exists; the fat32 root showed /config dozens of times (fixed in the kernel; an old test disk keeps its copies) |
| 02 Files · Copy conflict | done | the progress card is in the Files window (not a desktop card); the frame's whole-screen dimming is the window's; a FAT32 bug hid new entries in a directory's later clusters (fixed) |
| 03 Store · Discover | done | the pick is the best-rated app; New and updated lists updates first (the catalog has no dates); prices: none (everything is free) |
| 04 Store · App detail · Installing | done | the catalog has no screenshots or permissions: About sits beside a details card instead; Cancel waits for the store tool to cancel |
| 05 Music · Library | done | new app; WAV only (no MP3/OGG decoder yet); Quick settings' media card doesn't read media.* yet |
| 06 Photos · Viewer | done | new app; rotate is in the view (not saved); Crop, Share and Edit wait for picture editing; the place (where it was taken) needs EXIF |
| 07 System monitor | partial | tabs, cards, filter and End task as designed; the process table keeps its groups and heat columns (per-process disk and network, and "not responding", need the kernel to report them); no temperature sensor |
| 08 Notes · Editor | done | new app, Markdown notes in ~/Notes; the picture tool is off (no picture blocks yet); inline chips such as "Known issue" are not a block kind |
| 09 Terminal · Split panes | done | tabs, split (draggable), find on the screen; tab names are the shell's title (the folder), not a session name; no scrollback to search yet |
| 10 Browser · New tab & downloads | done | NetSurf's framebuffer frontend with Zandex chrome (tools/netsurf-port/framebuffer): Inter through stb_truetype, tabs (48 at most), the new tab page (shortcuts, Pick up where you left off), the downloads panel into ~/Downloads; a download can be cancelled, not paused (NetSurf can't); no JavaScript |
| 11 Calendar · Week | done | new app; week, day, month; event sheet; events in ~/.local/share/calendar/events.tsv |
| 12 Calculator & Clock | done | two new apps; numbers with a space between thousands and a decimal comma as designed; alarms ring while Clock is open (there is no background alarm service) |
| 13 Mail · Inbox | partial | new app on the mail in ~/Mail (.eml): reading, filing, starring, saving files, drafts all work; no IMAP/SMTP service exists, so accounts and sending say they are unavailable and replies wait in Drafts |
| 14 Weather | done | new app on Open-Meteo through /bin/curl; the design's rain note is generated from the hourly chance of rain |

All app frames are ported.

### Setup & sign-in
| Frame | Status | Notes |
| --- | --- | --- |
| 01 Boot | done | iboot and the kernel draw it (iboot/splash.hpp): the mark, a spinner, Starting Zandex; light or dark from the firmware variable ZandexBootLook, which settings-manager sets when anyone changes theme.mode. Not drawn: the version and boot time line (no version string at boot yet) |
| 02-06 Installer | done | Install Zandex, full screen. Language: English only, the others greyed ("Coming later"), US layout. Disk: real partitions (a partition, not a whole disk: Zandex can't partition yet, so "Erase the whole disk" and encryption are shown unavailable), update an installed Zandex or erase. Account: handed to the new system (instant-install --account, --hostname); its first start makes it. Restart now works (checked under TCG); the test scripts' -no-reboot -no-shutdown pause the VM instead, and QEMU's WHPX can fail to reset the vCPU (failed to get xsave state) |
| 07-09 First start | done | /bin/welcome, opened by the greeter on the first sign-in of an account made this boot. Light or dark applies at once; Match sunset and bigger text greyed (later); the privacy choices are kept as user.NAME.privacy.* / updates.overnight, nothing reads them yet (the card says so) |
| 10 Sign-in · Wrong password | done | "Use recovery key" says there is no key (no recovery keys yet) |
| 11 Sign-in · Choose user | done | |
| 12 Restart · Installing update | not built | there is no update service to install anything on restart (Settings › Updates says so); updating is the installer's Update Zandex from a newer image. Built when updates exist |

Not designed but needed: what the accessibility button on the sign-in
screen opens.
