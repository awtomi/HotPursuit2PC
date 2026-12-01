; Inno Setup 6 script for HotPursuit2PC.
; Build:  ISCC.exe /DAppVersion=0.5.0 installer\hp2.iss   (tools\package-release.ps1 does it when ISCC.exe is found)
; Input:  the release folder that tools\package-release.ps1 makes, .cache\dist\HotPursuit2PC-v<version>-win64\
;         (launcher, game, hp2recomp, hp2-texup, license, notices, read-me). Pass /DSourceDir=<folder> to use another one.
; Output: HotPursuit2PC-v<version>-setup.exe next to that folder.
; No game files, ROM or ISO content is ever part of the installer: the player's own disc is read by the launcher afterwards.
; Install modes (PrivilegesRequiredOverridesAllowed=dialog): "just for me" (per-user, no administrator, %LOCALAPPDATA%\Programs)
; or "for all users" (administrator, Program Files). The player's data (saves, settings, textures) lives in
; %LOCALAPPDATA%\HotPursuit2PC (installed.flag, userdata.h) and survives updates and uninstalling.

#ifndef AppVersion
  #error Pass the version: ISCC.exe /DAppVersion=0.5.0 installer\hp2.iss
#endif
#ifndef SourceDir
  #define SourceDir "..\.cache\dist\HotPursuit2PC-v" + AppVersion + "-win64"
#endif

[Setup]
; never change the AppId: updates and the uninstaller recognise the program by it
AppId={{6F1D3B7E-2C84-4A59-9E0B-5A7C14D83F62}
AppName=HotPursuit2PC
AppVersion={#AppVersion}
AppVerName=HotPursuit2PC {#AppVersion}
AppPublisher=HotPursuit2PC project
AppPublisherURL=https://github.com/awtomi/HotPursuit2PC
AppSupportURL=https://github.com/awtomi/HotPursuit2PC/issues
AppUpdatesURL=https://github.com/awtomi/HotPursuit2PC/releases
DefaultDirName={autopf}\HotPursuit2PC
DefaultGroupName=HotPursuit2PC
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
LicenseFile={#SourceDir}\LICENSE.txt
OutputDir={#SourceDir}\..
OutputBaseFilename=HotPursuit2PC-v{#AppVersion}-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\HotPursuit2Launcher.exe
UninstallDisplayName=HotPursuit2PC
CloseApplications=yes
RestartApplications=no
VersionInfoVersion={#AppVersion}
VersionInfoDescription=HotPursuit2PC setup

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"

[CustomMessages]
english.AboutDisc=You need your own disc of the North American PlayStation 2 release (SLUS-20362). No game files are installed.
spanish.AboutDisc=Necesitas tu propio disco de la edición norteamericana de PlayStation 2 (SLUS-20362). No se instala ningún archivo del juego.
english.KeptData=Your saves, settings and textures were kept in %LOCALAPPDATA%\HotPursuit2PC.
spanish.KeptData=Tus partidas, ajustes y texturas se conservaron en %LOCALAPPDATA%\HotPursuit2PC.

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Dirs]
; the launcher writes hp2code.dll (made from the player's disc) next to the game: an all-users install must allow that
Name: "{app}"; Permissions: users-modify

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\HotPursuit2PC"; Filename: "{app}\HotPursuit2Launcher.exe"
Name: "{group}\{cm:UninstallProgram,HotPursuit2PC}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\HotPursuit2PC"; Filename: "{app}\HotPursuit2Launcher.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\HotPursuit2Launcher.exe"; Description: "{cm:LaunchProgram,HotPursuit2PC}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; only what the installer or the launcher made next to the program; the player's data folder is not touched
Type: files; Name: "{app}\installed.flag"
Type: files; Name: "{app}\hp2code.dll"

[Code]
procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
    // installed build: the player's data goes to %LOCALAPPDATA%\HotPursuit2PC, never next to the program (userdata.h)
    SaveStringToFile(ExpandConstant('{app}\installed.flag'), 'installed' + #13#10, False);
end;

procedure InitializeWizard;
begin
  WizardForm.WelcomeLabel2.Caption := WizardForm.WelcomeLabel2.Caption + #13#10#13#10 + CustomMessage('AboutDisc');
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if (CurUninstallStep = usPostUninstall) and not UninstallSilent then
    MsgBox(CustomMessage('KeptData'), mbInformation, MB_OK);
end;
