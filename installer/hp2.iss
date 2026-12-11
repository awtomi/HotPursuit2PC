; Inno Setup 6 script for HotPursuit2PC.
; Build:  ISCC.exe /DAppVersion=0.5.4 installer\hp2.iss   (tools\package-release.ps1 -Installer -IsccPath <ISCC.exe> does it; art: tools\make-installer-art.ps1 -> installer\art\)
; Input:  the release folder that tools\package-release.ps1 makes, .cache\dist\HotPursuit2PC-v<version>-win64\
;         (launcher, game, hp2recomp, hp2-texup, license, notices, read-me). Pass /DSourceDir=<folder> to use another one.
; Output: HotPursuit2PC-v<version>-setup.exe next to that folder.
; No game files, ROM or ISO content is ever part of the installer: the player's own disc is read by the launcher afterwards.
; Install modes (PrivilegesRequiredOverridesAllowed=dialog): "just for me" (per-user, no administrator, %LOCALAPPDATA%\Programs)
; or "for all users" (administrator, Program Files). The player's data (saves, settings, textures) lives in
; %LOCALAPPDATA%\HotPursuit2PC (installed.flag, userdata.h) and survives updates and uninstalling.

#ifndef AppVersion
  #error Pass the version: ISCC.exe /DAppVersion=0.5.4 installer\hp2.iss
#endif
; /DBuildStamp=<yyyyMMdd-HHmm[-commit]> (package-release.ps1 passes it) makes same-version rebuilds distinguishable in Add/Remove Programs and the wizard
#ifdef BuildStamp
  #define DisplayVer AppVersion + " (build " + BuildStamp + ")"
#else
  #define DisplayVer AppVersion
#endif
#ifndef SourceDir
  #define SourceDir "..\.cache\dist\HotPursuit2PC-v" + AppVersion + "-win64"
#endif

[Setup]
; never change the AppId: updates and the uninstaller recognise the program by it
AppId={{6F1D3B7E-2C84-4A59-9E0B-5A7C14D83F62}
AppName=Hot Pursuit 2 PC
AppVersion={#DisplayVer}
AppVerName=Hot Pursuit 2 PC {#DisplayVer}
AppPublisher=HotPursuit2PC project
AppPublisherURL=https://github.com/awtomi/HotPursuit2PC
AppSupportURL=https://github.com/awtomi/HotPursuit2PC/issues
AppUpdatesURL=https://github.com/awtomi/HotPursuit2PC/releases
DefaultDirName={autopf}\HotPursuit2PC
DefaultGroupName=Hot Pursuit 2 PC
DisableProgramGroupPage=yes
; the folder name stays HotPursuit2PC so installs made by earlier setups are updated in place
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
; upgrade = same install: the previous folder, mode (per-user / all users), tasks, components and shortcut choices are reused
; (an existing install is found through the AppId uninstall key in HKCU or HKLM, so a second parallel install is never made)
UsePreviousPrivileges=yes
UsePreviousAppDir=yes
DisableDirPage=auto
UsePreviousTasks=yes
UsePreviousSetupType=yes
UsePreviousGroup=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
LicenseFile={#SourceDir}\LICENSE.txt
OutputDir={#SourceDir}\..
OutputBaseFilename=HotPursuit2PC-v{#AppVersion}-setup
Compression=lzma2/max
SolidCompression=yes
; classic multi-step wizard (side image on Welcome/Finish, small header image on the inner pages); art made by tools\make-installer-art.ps1
WizardStyle=classic
WizardImageFile=art\wizard-banner.bmp,art\wizard-banner-2x.bmp
WizardSmallImageFile=art\wizard-small.bmp,art\wizard-small-2x.bmp
SetupIconFile=art\hp2.ico
UninstallDisplayIcon={app}\HotPursuit2Launcher.exe
UninstallDisplayName=Hot Pursuit 2 PC
CloseApplications=yes
CloseApplicationsFilter=HotPursuit2Launcher.exe,HotPursuit2Native.exe,hp2code.dll,hp2recomp.exe,hp2-texup.exe
RestartApplications=no
; the launcher holds this mutex while it runs: setup asks to close it before replacing files
AppMutex=HotPursuit2PC.Launcher
VersionInfoVersion={#AppVersion}
VersionInfoTextVersion={#DisplayVer}
VersionInfoDescription=Hot Pursuit 2 PC setup

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"; InfoBeforeFile: "legal-note.txt"
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"; InfoBeforeFile: "legal-note-es.txt"
Name: "brazilianportuguese"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"; InfoBeforeFile: "legal-note-pt.txt"
Name: "french"; MessagesFile: "compiler:Languages\French.isl"; InfoBeforeFile: "legal-note-fr.txt"
Name: "german"; MessagesFile: "compiler:Languages\German.isl"; InfoBeforeFile: "legal-note-de.txt"
Name: "italian"; MessagesFile: "compiler:Languages\Italian.isl"; InfoBeforeFile: "legal-note-it.txt"

[Messages]
english.SetupWindowTitle=Hot Pursuit 2 PC Setup Wizard
spanish.SetupWindowTitle=Asistente de instalación de Hot Pursuit 2 PC
brazilianportuguese.SetupWindowTitle=Assistente de instalação do Hot Pursuit 2 PC
french.SetupWindowTitle=Assistant d'installation de Hot Pursuit 2 PC
german.SetupWindowTitle=Hot Pursuit 2 PC Setup-Assistent
italian.SetupWindowTitle=Installazione guidata di Hot Pursuit 2 PC
english.UninstallAppFullTitle=Hot Pursuit 2 PC Uninstall
spanish.UninstallAppFullTitle=Desinstalar Hot Pursuit 2 PC
brazilianportuguese.UninstallAppFullTitle=Desinstalar Hot Pursuit 2 PC
french.UninstallAppFullTitle=Désinstallation de Hot Pursuit 2 PC
german.UninstallAppFullTitle=Hot Pursuit 2 PC deinstallieren
italian.UninstallAppFullTitle=Disinstalla Hot Pursuit 2 PC

[Types]
Name: "full"; Description: "{cm:TypeFull}"
Name: "compact"; Description: "{cm:TypeCompact}"
Name: "custom"; Description: "{cm:TypeCustom}"; Flags: iscustom

[Components]
; hp2recomp.exe is needed: the launcher uses it to prepare the game from the player's disc
Name: "main"; Description: "{cm:CompMain}"; Types: full compact custom; Flags: fixed
Name: "texup"; Description: "{cm:CompTexup}"; Types: full

[CustomMessages]
english.AboutDisc=You need your own disc of the North American PlayStation 2 release (SLUS-20362). No game files are installed.
spanish.AboutDisc=Necesitas tu propio disco de la edición norteamericana de PlayStation 2 (SLUS-20362). No se instala ningún archivo del juego.
brazilianportuguese.AboutDisc=Você precisa do seu próprio disco da edição norte-americana de PlayStation 2 (SLUS-20362). Nenhum arquivo do jogo é instalado.
french.AboutDisc=Vous avez besoin de votre propre disque de l'édition nord-américaine de PlayStation 2 (SLUS-20362). Aucun fichier du jeu n'est installé.
german.AboutDisc=Sie benötigen Ihre eigene Disc der nordamerikanischen PlayStation-2-Version (SLUS-20362). Es werden keine Spieldateien installiert.
italian.AboutDisc=Ti serve il tuo disco dell'edizione nordamericana di PlayStation 2 (SLUS-20362). Non viene installato alcun file del gioco.
english.KeptData=Your saves, settings and textures were kept in %LOCALAPPDATA%\HotPursuit2PC.
spanish.KeptData=Tus partidas, ajustes y texturas se conservaron en %LOCALAPPDATA%\HotPursuit2PC.
brazilianportuguese.KeptData=Seus jogos salvos, configurações e texturas foram mantidos em %LOCALAPPDATA%\HotPursuit2PC.
french.KeptData=Vos sauvegardes, paramètres et textures ont été conservés dans %LOCALAPPDATA%\HotPursuit2PC.
german.KeptData=Ihre Spielstände, Einstellungen und Texturen wurden in %LOCALAPPDATA%\HotPursuit2PC behalten.
italian.KeptData=I tuoi salvataggi, le impostazioni e le texture sono stati conservati in %LOCALAPPDATA%\HotPursuit2PC.
english.Downgrade=Version %1 is already installed and this setup is the older version %2. Install the older version anyway? Your saves and settings are not affected.
spanish.Downgrade=Ya está instalada la versión %1 y este instalador es de la versión anterior %2. ¿Instalar la versión anterior de todos modos? Tus partidas y ajustes no se ven afectados.
brazilianportuguese.Downgrade=A versão %1 já está instalada e este instalador é da versão mais antiga %2. Instalar a versão mais antiga mesmo assim? Seus jogos salvos e configurações não são afetados.
french.Downgrade=La version %1 est déjà installée et ce programme d'installation est de la version plus ancienne %2. Installer quand même l'ancienne version ? Vos sauvegardes et paramètres ne sont pas affectés.
german.Downgrade=Version %1 ist bereits installiert, dieses Setup enthält die ältere Version %2. Die ältere Version trotzdem installieren? Ihre Spielstände und Einstellungen bleiben unberührt.
italian.Downgrade=La versione %1 è già installata e questo programma di installazione è della versione più vecchia %2. Installare comunque la versione più vecchia? I tuoi salvataggi e le impostazioni non vengono toccati.
english.TypeFull=Complete
spanish.TypeFull=Completa
brazilianportuguese.TypeFull=Completa
french.TypeFull=Complète
german.TypeFull=Vollständig
italian.TypeFull=Completa
english.TypeCompact=Compact (launcher, game and recompiler only)
spanish.TypeCompact=Compacta (solo lanzador, juego y recompilador)
brazilianportuguese.TypeCompact=Compacta (apenas o launcher, o jogo e o recompilador)
french.TypeCompact=Compacte (lanceur, jeu et recompilateur uniquement)
german.TypeCompact=Kompakt (nur Launcher, Spiel und Recompiler)
italian.TypeCompact=Compatta (solo launcher, gioco e ricompilatore)
english.TypeCustom=Custom
spanish.TypeCustom=Personalizada
brazilianportuguese.TypeCustom=Personalizada
french.TypeCustom=Personnalisée
german.TypeCustom=Benutzerdefiniert
italian.TypeCustom=Personalizzata
english.CompMain=Hot Pursuit 2 PC launcher, game runtime and recompiler
spanish.CompMain=Lanzador, motor del juego y recompilador de Hot Pursuit 2 PC
brazilianportuguese.CompMain=Launcher, motor do jogo e recompilador do Hot Pursuit 2 PC
french.CompMain=Lanceur, moteur de jeu et recompilateur de Hot Pursuit 2 PC
german.CompMain=Hot Pursuit 2 PC Launcher, Spiel-Runtime und Recompiler
italian.CompMain=Launcher, motore di gioco e ricompilatore di Hot Pursuit 2 PC
english.CompTexup=HD texture pack maker (hp2-texup, optional)
spanish.CompTexup=Creador de paquetes de texturas HD (hp2-texup, opcional)
brazilianportuguese.CompTexup=Criador de pacotes de texturas HD (hp2-texup, opcional)
french.CompTexup=Créateur de packs de textures HD (hp2-texup, facultatif)
german.CompTexup=Erstellung von HD-Texturpaketen (hp2-texup, optional)
italian.CompTexup=Creatore di pacchetti texture HD (hp2-texup, facoltativo)
english.TaskStartMenu=Create a Start menu shortcut
spanish.TaskStartMenu=Crear un acceso directo en el menú Inicio
brazilianportuguese.TaskStartMenu=Criar um atalho no menu Iniciar
french.TaskStartMenu=Créer un raccourci dans le menu Démarrer
german.TaskStartMenu=Verknüpfung im Startmenü erstellen
italian.TaskStartMenu=Crea un collegamento nel menu Start

[Tasks]
Name: "startmenuicon"; Description: "{cm:TaskStartMenu}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Dirs]
; the launcher writes hp2code.dll (made from the player's disc) next to the game: an all-users install must allow that
Name: "{app}"; Permissions: users-modify

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Excludes: "hp2-texup.exe"; Flags: ignoreversion recursesubdirs createallsubdirs; Components: main
Source: "{#SourceDir}\hp2-texup.exe"; DestDir: "{app}"; Flags: ignoreversion; Components: texup

[Icons]
Name: "{group}\Hot Pursuit 2 PC"; Filename: "{app}\HotPursuit2Launcher.exe"; Tasks: startmenuicon
Name: "{group}\{cm:UninstallProgram,Hot Pursuit 2 PC}"; Filename: "{uninstallexe}"; Tasks: startmenuicon
Name: "{autodesktop}\Hot Pursuit 2 PC"; Filename: "{app}\HotPursuit2Launcher.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\HotPursuit2Launcher.exe"; Description: "{cm:LaunchProgram,Hot Pursuit 2 PC}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; only what the installer or the launcher made next to the program; the player's data folder (saves, screenshots,
; textures, caches in %LOCALAPPDATA%\HotPursuit2PC) is never touched
Type: files; Name: "{app}\installed.flag"
Type: files; Name: "{app}\hp2code.dll"

[Code]
procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
    // installed build: the player's data goes to %LOCALAPPDATA%\HotPursuit2PC, never next to the program (userdata.h)
    SaveStringToFile(ExpandConstant('{app}\installed.flag'), 'installed' + #13#10, False);
end;

// "0.5.5 (build ...)" -> 0.5.5 ; dotted numeric compare: -1, 0, 1
function VersionPart(var V: String): Integer;
var P: Integer;
begin
  P := Pos('.', V);
  if P = 0 then P := Length(V) + 1;
  Result := StrToIntDef(Copy(V, 1, P - 1), 0);
  Delete(V, 1, P);
end;

function CompareDotted(A, B: String): Integer;
var I, X, Y: Integer;
begin
  Result := 0;
  I := Pos(' ', A);
  if I > 0 then A := Copy(A, 1, I - 1);
  I := Pos(' ', B);
  if I > 0 then B := Copy(B, 1, I - 1);
  while (Result = 0) and ((A <> '') or (B <> '')) do
  begin
    X := VersionPart(A);
    Y := VersionPart(B);
    if X < Y then Result := -1
    else if X > Y then Result := 1;
  end;
end;

function InstalledVersion: String;
var Key: String;
begin
  Result := '';
  Key := 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{6F1D3B7E-2C84-4A59-9E0B-5A7C14D83F62}_is1';
  if not RegQueryStringValue(HKCU, Key, 'DisplayVersion', Result) then
    if not RegQueryStringValue(HKLM, Key, 'DisplayVersion', Result) then
      Result := '';
end;

function InitializeSetup: Boolean;
var Old: String;
begin
  Result := True;
  Old := InstalledVersion;
  if Old = '' then Exit;
  Log('Existing install version: ' + Old + '; this setup: {#AppVersion}');
  // same version = a rebuild: files are always replaced (ignoreversion). An older setup over a newer install asks first.
  if (CompareDotted(Old, '{#AppVersion}') > 0) and not WizardSilent then
    Result := MsgBox(FmtMessage(CustomMessage('Downgrade'), [Old, '{#AppVersion}']), mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES;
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
