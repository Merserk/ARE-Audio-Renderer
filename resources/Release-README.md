# ARE Audio Renderer 0.3.6

1. Extract the ZIP matching your player: x64 for mpc-hc64.exe, x86 for mpc-hc.exe.
2. Close MPC-HC and run Install.cmd. Select your ASIO device in the settings.
3. Restart MPC-HC and open a file. Use the gear in Options > Playback > Output
to view the active ASIO driver, formats, buffer and delivered frame count.

The installer selects ARE and disables MPC-HC's internal Audio Switcher in
detected profiles. The switcher rejects ARE before connecting audio and causes
Windows audio fallback. The direct path is decoder -> ARE -> selected ASIO
driver. ARE supplies volume, speed, resampling and channel conversion. Internal
Audio Switcher normalization, boost and time shift are unavailable with it disabled.

For a portable player, run Install.ps1 -MpcHcPath 'C:\Portable\MPC-HC\mpc-hc64.exe'.
To preserve player settings, use -NoMpcConfiguration and manually select ARE
and disable Internal Filters > Audio Switcher > Enable built-in audio switcher
filter. -NoMpcIntegration disables only the in-process Output gear integration.

ARE properties follow the player's actual dark/light dialog colours. Standalone
settings use MPC-HC's saved MPCTheme preference. During playback the gear opens
the active renderer; standalone settings configure the next opened instance.
Apply in the active page restarts audio while preserving position and paused state.
On smaller work areas, scroll inside the settings page to reach all controls.

Version 0.3.6 moves MPC-HC Output settings-gear integration inside
ARE-Audio-Renderer.dll. No background ARE Audio Renderer Settings process runs
when MPC-HC is closed, and no Windows startup entry or scheduled recovery task
is registered. Upgrading removes any startup entry or scheduled task left by
earlier versions. The gear activates automatically inside MPC-HC once ARE is
loaded and exits cleanly with the player.

Install.cmd and Uninstall.bat work with Windows PowerShell. Identical loaded
files are reused; changed binaries are staged elsewhere, avoiding DLL overwrite
errors. Close old players and settings windows to load an update.

Uninstall.bat unregisters ARE and cleans up MPC-HC integration. When the last
architecture is removed, it restores backed-up player settings without
overwriting a later renderer choice. ASIO device preferences are retained.

Disable compressed bitstream output in your decoder; ARE receives decoded PCM.
Windows audio sharing depends on the ASIO driver. MPC-HC is obtained separately.

Copyright (C) Merserk. See LICENSE, THIRD_PARTY_NOTICES.md and licenses/.
