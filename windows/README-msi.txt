KiduPuTTY for Windows
=====================

Open the KiduPuTTY folder in the Start menu to launch KiduPuTTY,
KiduPuTTYgen, KiduPageant or KiduPSFTP. The installation directory also
contains the command-line tools kiduplink.exe and kidupscp.exe, plus
kiduputtytel.exe. If you enabled the PATH option, open a new command
prompt to use the tools by name.

The desktop shortcut, PATH update and .ppk context menu commands are optional.
You can remove KiduPuTTY from Windows Settings under Apps. Your saved
sessions belong to your Windows account and are kept when you uninstall.

Copying PuTTY sessions
----------------------

If Setup finds saved PuTTY sessions for your Windows account, you can
select "Copy saved sessions from PuTTY" on the last page. This option
starts unchecked. Click Finish to copy the sessions, whether or not you
also select "Launch KiduPuTTY".

Setup skips names already in KiduPuTTY and leaves PuTTY unchanged.
It copies named session settings, including any saved proxy credentials
and key file paths. Default Settings, cached host keys and the key files
themselves stay where they are.

MCP integration
---------------

Open Session > MCP Server in KiduPuTTY and select a startup mode.
For automatic startup when a coding agent connects, select When an agent
connects. Register kiduputty-mcp.exe in the installation directory as a
local stdio server in your agent. Its list_sessions tool returns the names
of your saved KiduPuTTY sessions. The helper uses .NET Framework 4.x.

If you use the sign-in startup option, select Disabled before uninstalling
to remove your startup entry. Update any agent registrations if you move
the installation.

KiduPuTTY is based on PuTTY. See LICENCE for copyright and licence terms.
