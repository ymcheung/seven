# Test Shichigatsu profile sync between Windows and macOS

Build both devices from the same revision of `feature/profile-sync`. Older builds
that use pasted invitations cannot pair with builds that use nearby discovery.

The app displays **Shichigatsu**, or **しちがつ** in CJK locales. The launch commands
below use its existing executable and bundle names.

Use a trusted private IPv4 network that allows local UDP discovery and TCP
connections. Discovery starts when you select **Find devices**. The connection
uses encrypted TLS, and both devices must confirm the same six digits before
sharing preferences. Keep both Settings pages open throughout the session.

## Build and open the Mac app

In your existing Mac checkout, check for local changes and update the branch.
You can reuse your previous build directory.

```sh
git status --short
git switch feature/profile-sync
git pull --ff-only origin feature/profile-sync
git rev-parse HEAD
```

Follow the [macOS build prerequisites](../Documentation/BuildInstructionsLadybird.md#macos).
Use Xcode 26 or newer, CMake 3.30 or newer, Python 3, Git, and Rust via rustup.
With Xcode configured and Homebrew installed, install the prerequisites once.

```sh
brew install autoconf autoconf-archive automake ccache cmake libtool make nasm ninja pkg-config
rustup toolchain install
```

Build the updated app from the source directory.

```sh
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

From the Seven repository root, run `git rev-parse HEAD` and `git status --short`
in PowerShell. Check that the Mac has the same revision and source changes.
If you need to build the Windows app, run [Verify.cmd](Tools/Verify.cmd) first.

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
4. On both devices, select **Find devices**. If macOS asks, allow local network
   access for Shichigatsu. Note each temporary name beside **This device**.
5. On Windows, find the Mac's exact temporary name in **Nearby devices** and
   select its **Choose** button. Check that both screens name the intended device.
6. Compare the six digits on the two screens. If they differ, select **Cancel**
   and start again from step 4. Do not confirm a device you cannot identify.
7. To check cancellation, select **Cancel** before confirming. Both devices must
   retain their colors and show zero connected devices. Repeat steps 4 through 6.
8. On Windows, select **Numbers match**. The Mac must still show the number check,
   with no preference preview or color change. Then select **Numbers match** on the Mac.
9. On the Mac, check that the preview shows **Cherry** changing to **Moss**.
   Neither memory policy nor the system menu bar belongs in the preview.
   Choose **Keep my settings**. Both devices should disconnect and retain their colors.
10. Repeat discovery, device selection, and number confirmation on both devices.
    Choose **Apply incoming settings** on the Mac. Both devices should show one
    connected device and **Moss**.

## Check both directions and recovery

Wait for each change to arrive before making the next one. Switch sections
inside Settings. Closing or reloading the page ends the session.

| Action | Expected result |
| --- | --- |
| On the Mac, change the accent to **Copper**. | Windows changes to **Copper**. Each device keeps its memory policy. The Windows menu bar setting stays the same. |
| On Windows, select **Pause sync** and change the accent to **Cherry**. | The Mac stays **Copper**. |
| On Windows, select **Resume sync**. Accept the preview on the Mac. | Both devices show **Cherry**. |
| On the Mac, select **Undo last change**, then **Restore settings**. | The Mac returns to **Copper**. Windows stays **Cherry**. Both disconnect. |
| Find devices on both apps. On the Mac, choose Windows and confirm the numbers on both. Accept on Windows. | Windows previews and then applies **Copper**. |
| On Windows, select **Turn off sync** and confirm. | Both profiles remain. The Mac still has its sync setup. |
| Quit and reopen each app with its previous launch command and saved profile name. | Both profiles retain **Copper** and their own memory settings. Windows offers **Create sync**. No device reconnects automatically. |

## Diagnose pairing failures

- If the device list stays empty, check that both Settings pages are searching,
  both builds contain the same updated source, and both devices use the same
  local network. Temporary names change when you start a new search.
- If discovery reports a proxy limitation, check the explicit and automatic
  proxy configuration. This build stops nearby discovery when a proxy is configured.
- If pairing stalls, check for guest Wi-Fi isolation, VPN restrictions, or a
  firewall blocking the browser's local UDP or TCP connections. Keep security
  controls enabled. There is no relay fallback. On the Mac, check **System Settings >
  Privacy & Security > Local Network** if available.
- After a permission change, select **Cancel** and start discovery again.
  Record the two OS versions, selecting device, last successful step, and exact
  status text on each side. Exclude pairing numbers, addresses, and credentials
  from logs, screenshots, and bug reports.
