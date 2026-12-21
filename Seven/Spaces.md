# Spaces

Each profile starts with one default Space. To show it, click **+** and
choose **Add [Space name] to Sidebar**. Once added, the default Space
stays in the sidebar.

With vertical tabs enabled, click a Space emoji at the bottom of the
sidebar to go straight to that Space. The highlighted emoji marks the
current Space and ignores left-clicks. Right-click an emoji for Space
actions. Right-clicking the empty part of the row shows the same actions
as right-clicking the current Space.
Hover over a Space to see its name. To create a Space in the current
profile, click **+** and choose **New Space** if a menu appears.
Choose a name, an emoji or initial, and a color.

The bottom row shows every Space you created or added to the sidebar
across profiles. Scroll over the row to reach more icons. Click an icon
to switch Spaces, or swipe horizontally elsewhere on the sidebar.

Each Space is a collection of live tabs owned by its profile.
Switching replaces the contents of the tab strip and keeps the previous
collection's tabs, pins and selection. Moving a tab to another Space
selects it there. Returning to an empty Space opens a new tab. The tab
list slides while the Space icons stay in place. Reduced motion skips
the slide.

On Windows, all Spaces across profiles share one browser frame. When
you first select a Space in another profile, Seven starts that profile
in a separate process and restores its tabs inside the existing frame.
That first switch can take a moment. Subsequent switches go directly to
the running profile, including when a different Space was last active.
When you launch Seven again without a URL, it returns to the last
selected Space, even if that Space belongs to another profile. Each
launching profile remembers its own selection. The session restore
setting controls which tabs return independently of this selection.

If the saved Space is gone or hidden, Seven prefers a visible Space in
the launching profile, then one in another profile. With no sidebar
Spaces, the default Space remains available.

On other platforms, switching profiles changes windows in the same
position.

## Delete a Space

You can delete a custom Space only if another Space from the same profile
will remain in the sidebar. A hidden default and Spaces from other profiles
do not count.

Right-click the Space’s emoji and choose **Delete Space**. Check its name
and profile in the confirmation dialog. For a Space in another profile,
Seven switches to that profile before asking. Confirming moves the tabs
to that profile’s default Space and removes the emoji. Canceling leaves
the Space and its tabs intact.

When you delete the active Space, Seven selects the emoji immediately
to its left, or the one to its right if you deleted the first emoji.
Deleting an inactive Space leaves your current Space selected. Moved tabs stay
in the background.

You can’t delete or hide a profile’s default Space. Right-clicking its
emoji offers only **Edit Space**. You can change its name, icon and color.

## Profile permissions

In **Settings → Profiles**, each profile lists its Spaces by icon and name.
The list marks the default Space and shows whether it’s hidden from the
sidebar. Admin sees all named profiles. Standard users see their own
profile in **Settings → Profile**.

Named profiles share a list of Space names, icons and avatars. Choosing a Space opens
its owning profile without a password prompt, including when switching from
Standard to Admin. Anyone with access to this desktop session can therefore
reach the Admin profile, its signed-in sites and its profile management controls.

The current profile can edit its own Spaces. Only Admin can create or delete
Standard profiles in **Settings → Profiles**. Quit the target profile first,
including any background session. Confirming deletion removes its local data.
The Admin profile cannot be deleted.

Spaces in one profile share cookies, history, site permissions and
bookmarks. Switching profiles leaves that data with its owner. Private windows
and temporary profiles omit the switcher. A custom profile path has a local
list of Spaces.

Inspired by [Arc's Spaces and Profiles walkthrough](https://www.youtube.com/watch?v=kVZZv1ygNP8).
