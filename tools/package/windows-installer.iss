; Inno Setup script for the Averunie Windows installer.
;
; Build it with tools/package/windows-installer.ps1, which locates ISCC.exe.
; The installer is per-user by default (PrivilegesRequired=lowest) so it needs
; no administrator rights, matching the portable-first design.

#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif

#define AppName "Averunie"
#ifndef SourceDir
  #define SourceDir "..\..\dist\Averunie-x64-portable"
#endif

[Setup]
AppId={{8F6D9A3E-2B1C-4E5A-9D7F-3A6B1C2D4E5F}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=Averunie contributors
AppPublisherURL=https://github.com/richie-rich90454/averunie
AppSupportURL=https://github.com/richie-rich90454/averunie/issues
AppUpdatesURL=https://github.com/richie-rich90454/averunie/releases
DefaultDirName={autopf}\Averunie
DefaultGroupName=Averunie
DisableProgramGroupPage=yes
LicenseFile=..\..\LICENSE
OutputDir=..\..\dist
OutputBaseFilename=Averunie-{#AppVersion}-win64-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
UninstallDisplayIcon={app}\Averunie.exe
VersionInfoVersion={#AppVersion}

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
; portable.flag and the runtime data directories belong to the portable
; package; an installed application uses the per-user application data path.
Source: "{#SourceDir}\*"; DestDir: "{app}"; Excludes: "portable.flag,data\*,cache\*,logs\*"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\Averunie"; Filename: "{app}\Averunie.exe"
Name: "{group}\Uninstall Averunie"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Averunie"; Filename: "{app}\Averunie.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\Averunie.exe"; Description: "{cm:LaunchProgram,Averunie}"; Flags: nowait postinstall skipifsilent

