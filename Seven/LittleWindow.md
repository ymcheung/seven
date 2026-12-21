# Little Window

Use **New Little Window** in the browser menu for a quick lookup. The compact
window opens on the display under the pointer, with the address field focused.

| Action | Windows and Linux | macOS |
| --- | --- | --- |
| New Little Window | Ctrl+Alt+N | Command+Option+N |
| Open in Shichigatsu | Ctrl+Alt+Enter | Command+Option+Return |
| Close the window's only tab | Ctrl+W | Command+W |

On Windows and macOS, Seven requests the lookup shortcut while it runs.
If another app owns it, use the menu. On Linux the shortcut works inside Seven.

**Open in Shichigatsu** (or **Open in しちがつ**) moves the live tab back to its original window. If that
window has closed, Seven uses another window of the same privacy type or
expands the small window in place. Opening a second tab reveals the usual
tab layout. To keep the window above another app, right-click the empty
title area and choose **Always on Top**.

## Links on a page

Links that target `_blank` open in Little Seven by default. For any link
Seven can load, right-click and choose **Open Link in Little Seven**. The
compact window uses the same profile and private browsing mode as the page.

To open a tab instead, choose **Open Link in New Tab**, middle-click, or
Ctrl-click (Command-click on macOS). Scripted windows and form submissions
keep their usual behavior.

## Links from other apps

When Seven receives a single HTTP or HTTPS link from another app, it opens
the link in a regular-profile Little Window. This also applies to a
single web address passed at launch. Use `--new-window` to request a full
window. Local files, multiple addresses, the configured new tab page and
explicit private launches retain their normal launch behavior.

Little Window uses the same site data, history and session rules as the window
it came from. For a private lookup, start it from a private window.

Inspired by [Little Arc](https://start.arc.net/master-multitasking).
