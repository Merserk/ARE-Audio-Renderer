# ARE Audio Renderer 0.3.8

1. Extract the ZIP matching your player: x64 for mpc-hc64.exe, x86 for mpc-hc.exe.
2. Close MPC-HC and run Install.cmd. Select your ASIO device in the settings.
3. Open MPC-HC and play a file. Open Play > Filters > ARE Audio Renderer
(or double-click ARE Audio Renderer in Options > External Filters) to configure
the renderer or view the active ASIO driver, formats, buffer and frame count.

MPC-HC 2.8.6 and newer natively support ARE Audio Renderer in the internal
Audio Switcher. The installer detects the installed MPC-HC version:
- MPC-HC 2.8.6+: keeps the internal Audio Switcher enabled (and re-enables it
  if upgrading from an older ARE install that disabled it).
- MPC-HC older than 2.8.6: disables the internal Audio Switcher so the decoder
  connects directly to ARE instead of falling back to Windows audio.
- Undetected version: leaves Audio Switcher unchanged and prints instructions
  for Options > Internal Filters > Audio Switcher if on MPC-HC < 2.8.6.

For a portable player, run Install.ps1 -MpcHcPath 'C:\Portable\MPC-HC\mpc-hc64.exe'.
To preserve player settings, use -NoMpcConfiguration and configure MPC-HC manually.

ARE exposes standard DirectShow ISpecifyPropertyPages with no player window
hooks and no background processes. During playback, Play > Filters > ARE Audio
Renderer opens the active renderer; Options > External Filters and standalone
ARE-Audio-Renderer-Settings.exe configure defaults for the next opened instance.
Apply in the active page restarts audio while preserving position and paused state.
On smaller work areas, scroll inside the settings page to reach all controls.

Install.cmd and Uninstall.bat work with Windows PowerShell. Identical loaded
files are reused; changed binaries are staged elsewhere, avoiding DLL overwrite
errors. Close old players and settings windows to load an update.

Uninstall.bat unregisters ARE and, when the last architecture is removed,
restores backed-up player settings without overwriting a later renderer choice.
ASIO device preferences are retained.

Disable compressed bitstream output in your decoder; ARE receives decoded PCM.
Windows audio sharing depends on the ASIO driver. MPC-HC is obtained separately.

Copyright (C) Merserk. See LICENSE, THIRD_PARTY_NOTICES.md and licenses/.
