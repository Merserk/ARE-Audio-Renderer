# ARE Audio Renderer 0.3.7

1. Extract the ZIP matching your player: x64 for mpc-hc64.exe, x86 for mpc-hc.exe.
2. Close MPC-HC and run Install.cmd. Select your ASIO device in the settings.
3. Restart MPC-HC and open a file. Open Play > Filters > ARE Audio Renderer
(or double-click ARE Audio Renderer in Options > External Filters) to configure
the renderer or view the active ASIO driver, formats, buffer and frame count.

The installer selects ARE and disables MPC-HC's internal Audio Switcher in
detected profiles. The switcher rejects ARE before connecting audio and causes
Windows audio fallback. The direct path is decoder -> ARE -> selected ASIO
driver. ARE supplies volume, speed, resampling and channel conversion. Internal
Audio Switcher normalization, boost and time shift are unavailable with it disabled.

For a portable player, run Install.ps1 -MpcHcPath 'C:\Portable\MPC-HC\mpc-hc64.exe'.
To preserve player settings, use -NoMpcConfiguration and manually select ARE
and disable Internal Filters > Audio Switcher > Enable built-in audio switcher
filter.

ARE exposes standard DirectShow ISpecifyPropertyPages with no player window
hooks and no background processes. During playback, Play > Filters > ARE Audio
Renderer opens the active renderer; Options > External Filters and standalone
ARE-Audio-Renderer-Settings.exe configure defaults for the next opened instance.
Apply in the active page restarts audio while preserving position and paused state.
On smaller work areas, scroll inside the settings page to reach all controls.

Version 0.3.7 removes all MPC-HC window hooking, subclassing, and background
helper code. Installation registers no startup entry or scheduled task, and
upgrading removes any legacy startup entry, scheduled task, or helper left by
earlier versions.

Install.cmd and Uninstall.bat work with Windows PowerShell. Identical loaded
files are reused; changed binaries are staged elsewhere, avoiding DLL overwrite
errors. Close old players and settings windows to load an update.

Uninstall.bat unregisters ARE and cleans up any legacy integration entries.
When the last architecture is removed, it restores backed-up player settings
without overwriting a later renderer choice. ASIO device preferences are retained.

Disable compressed bitstream output in your decoder; ARE receives decoded PCM.
Windows audio sharing depends on the ASIO driver. MPC-HC is obtained separately.

Copyright (C) Merserk. See LICENSE, THIRD_PARTY_NOTICES.md and licenses/.
