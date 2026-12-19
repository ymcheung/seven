# Test profile sync between Windows and macOS

Use two builds from the same source. This test uses the `seven-settings-3`
pairing format. A public Ladybird release or an older Seven build will not work.
Use a trusted private IPv4 network that allows devices to communicate over UDP
and multicast DNS. Keep both Settings pages open throughout the session.

## Build and open the Mac app

Clone the test branch into a fresh directory on the Mac.

```sh
git clone --branch feature/profile-sync --single-branch https://github.com/ymcheung/seven.git seven-sync &&
cd seven-sync
git rev-parse HEAD
```

Follow the [macOS build prerequisites](../Documentation/BuildInstructionsLadybird.md#macos).
Use Xcode 26 or newer, CMake 3.30 or newer, Python 3, Git, and Rust via rustup.
With Xcode configured and Homebrew installed, run these commands in the source directory.
The first build downloads dependencies.

```sh
brew install autoconf autoconf-archive automake ccache cmake libtool make nasm ninja pkg-config
rustup toolchain install
python3 Meta/ladybird.py build ladybird
```

Leave the app in its build directory. Launch the bundle with a fresh profile so
macOS can show the app's local network permission prompt.

```sh
mac_profile="sync-mac-$(uuidgen | cut -c1-8 | tr A-F a-f)"
echo "$mac_profile"
open -n Build/release/bin/Ladybird.app --args "--profile=$mac_profile" 'about:settings#profiles'
```

## Open the matching Windows build

From the Seven repository root, run `git rev-parse HEAD` in PowerShell.
Check that the commit matches the Mac checkout. If you need to build the
Windows app, run [Verify.cmd](Tools/Verify.cmd) first.

```powershell
$winProfile = 'sync-win-' + [guid]::NewGuid().ToString('N').Substring(0, 8)
Write-Output $winProfile
& .\Build\seven-release\bin\ladybird.exe "--profile=$winProfile" 'about:settings#profiles'
```

On each device, check the **Current profile** name in **Settings > Profiles**
against the printed name. Save both names for the restart check. Each test
profile stays on its device. Temporary profiles cannot sync.

## Pair the two devices

1. Choose **Appearance > Accent color**. Set Windows to **Moss** and the Mac to **Cherry**.
2. In **Memory**, set **Unload tabs you haven't looked at** to **Never** on Windows
   and **After 30 minutes** on the Mac. Note the Windows **Show system menu bar** setting.
3. On both devices, return to **Profiles** and select **Create sync**.
4. On Windows, select **Create invite**. Copy the entire code to the Mac as plain text.
   Send codes privately between your devices. They contain connection details
   and expire after five minutes. Keep them out of screenshots and bug reports.
5. On the Mac, paste the invite and select **Join from invite**. Copy the entire reply back.
6. On Windows, paste the reply and select **Connect with reply**. If macOS asks,
   allow local network access for the test app.
7. On the Mac, check that the preview shows **Cherry** changing to **Moss**.
   Neither memory policy nor the system menu bar belongs in the preview.
   Choose **Keep my settings**. Both devices should disconnect and retain their colors.
8. Repeat steps 4 through 6 with fresh codes. Choose **Apply incoming settings** on the Mac.
   Both devices should show one connected device and **Moss**.

## Check both directions and recovery

Wait for each change to arrive before making the next one. Switch sections
inside Settings. Closing or reloading the page ends the session.

| Action | Expected result |
| --- | --- |
| On the Mac, change the accent to **Copper**. | Windows changes to **Copper**. Each device keeps its memory policy. The Windows menu bar setting stays the same. |
| On Windows, select **Pause sync** and change the accent to **Cherry**. | The Mac stays **Copper**. |
| On Windows, select **Resume sync**. Accept the preview on the Mac. | Both devices show **Cherry**. |
| On the Mac, select **Undo last change**, then **Restore settings**. | The Mac returns to **Copper**. Windows stays **Cherry**. Both disconnect. |
| Repeat pairing with the Mac as inviter. Accept on Windows. | Windows previews and then applies **Copper**. |
| On Windows, select **Turn off sync** and confirm. | Both profiles remain. The Mac still has its sync setup. |
| Quit and reopen each app with its previous launch command and saved profile name. | Both profiles retain **Copper** and their own memory settings. Windows offers **Create sync**. |

## Diagnose pairing failures

- If a code is incompatible, check both builds and create a fresh invite.
  Copy plain text without rich-text formatting or extra quotation marks.
- If no code appears, check local network access and proxy policy. An explicit
  proxy or automatic proxy configuration disables peer networking in this build.
- If connection stalls, check for guest Wi-Fi isolation, VPN restrictions, or a
  firewall blocking the WebRTC helper (`ladybird-webrtc`). Keep security controls
  enabled. There is no relay fallback. On the Mac, check **System Settings >
  Privacy & Security > Local Network** if available.
- After a permission change, start again with a fresh invite. Record the two OS
  versions, inviting device, last successful step, and exact status text on each side.
  Exclude pairing codes and addresses.
