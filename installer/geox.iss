; GEOX installer (Inno Setup 6). Built by installer\make-installer.ps1 from the staged dist\GEOX folder.
#define AppName "GEOX"
#ifndef AppVersion
  #define AppVersion "0.2.0"
#endif

[Setup]
; AppId of the open-source GEOX (upgrades earlier open-source installs in place).
AppId={{7A1DA770-1670-43A7-875C-C56071D46022}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=Amr Khaled
LicenseFile=..\LICENSE
DefaultDirName={autopf}\GEOX
DefaultGroupName=GEOX
OutputDir=..\dist
OutputBaseFilename=GEOXSetup-{#AppVersion}
SetupIconFile=..\resources\brand\GEOX-windows.ico
Compression=lzma2/max
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
WizardStyle=modern
UninstallDisplayIcon={app}\GEOX.exe
UninstallDisplayName=GEOX
DisableProgramGroupPage=yes
; Per-user install by default (no admin needed); admins can choose all users.
PrivilegesRequiredOverridesAllowed=dialog
PrivilegesRequired=lowest

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "assoc"; Description: "Open .geox project files with GEOX"; GroupDescription: "File association:"

[Files]
Source: "..\dist\GEOX\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion
Source: "..\dist\vc_redist.x64.exe"; DestDir: "{tmp}"; Flags: deleteafterinstall

[InstallDelete]
; The executable before the rename.
Type: files; Name: "{app}\cartova.exe"

[Icons]
Name: "{autoprograms}\GEOX"; Filename: "{app}\GEOX.exe"
Name: "{autodesktop}\GEOX"; Filename: "{app}\GEOX.exe"; Tasks: desktopicon

[UninstallDelete]
Type: files; Name: "{autoprograms}\Cartova.lnk"
Type: files; Name: "{autodesktop}\Cartova.lnk"

[Registry]
Root: HKA; Subkey: "Software\Classes\.geox"; ValueType: string; ValueName: ""; ValueData: "GEOX.Project"; Flags: uninsdeletevalue; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\.cartova"; ValueType: string; ValueName: ""; ValueData: "GEOX.Project"; Flags: uninsdeletevalue; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\.geobookmarks"; ValueType: string; ValueName: ""; ValueData: "GEOX.Bookmarks"; Flags: uninsdeletevalue; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\GEOX.Bookmarks"; ValueType: string; ValueName: ""; ValueData: "GEOX Bookmarks"; Flags: uninsdeletekey; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\GEOX.Bookmarks\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\GEOX.exe,0"; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\GEOX.Bookmarks\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\GEOX.exe"" ""%1"""; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\GEOX.Project"; ValueType: string; ValueName: ""; ValueData: "GEOX Project"; Flags: uninsdeletekey; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\GEOX.Project\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\GEOX.exe,0"; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\GEOX.Project\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\GEOX.exe"" ""%1"""; Tasks: assoc

[Run]
; Microsoft Visual C++ runtime (needed on clean machines); quiet, no restart.
Filename: "{tmp}\vc_redist.x64.exe"; Parameters: "/install /quiet /norestart"; StatusMsg: "Installing Microsoft Visual C++ runtime..."; Flags: waituntilterminated; Check: IsAdminInstallMode
Filename: "{app}\GEOX.exe"; Description: "{cm:LaunchProgram,GEOX}"; Flags: nowait postinstall skipifsilent
