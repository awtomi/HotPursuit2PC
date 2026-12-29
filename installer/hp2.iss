; Inno Setup 6 script for HotPursuit2PC.
; Build:  ISCC.exe /DAppVersion=0.5.4 installer\hp2.iss   (tools\package-release.ps1 -Installer -IsccPath <ISCC.exe> does it; art: tools\make-installer-art.ps1 -> installer\art\)
; Input:  the release folder that tools\package-release.ps1 makes, .cache\dist\HotPursuit2PC-v<version>-win64\
;         (launcher, game, hp2recomp, hp2-texup, license, notices, read-me). Pass /DSourceDir=<folder> to use another one.
; Output: HotPursuit2PC-v<version>-setup.exe next to that folder.
; No game files, ROM or ISO content is ever part of the installer: the player's own disc is read by the launcher afterwards.
; Install modes (PrivilegesRequiredOverridesAllowed=dialog): "just for me" (per-user, no administrator, %LOCALAPPDATA%\Programs)
; or "for all users" (administrator, Program Files). The player's data (saves, settings, textures) lives in
; %LOCALAPPDATA%\HotPursuit2PC (installed.flag, userdata.h) and survives updates and, by default, uninstalling (the uninstaller offers an unchecked, guarded "delete my user data" option).

#ifndef AppVersion
  #error Pass the version: ISCC.exe /DAppVersion=0.5.4 installer\hp2.iss
#endif
; /DBuildStamp=<yyyyMMdd-HHmm[-commit]> (package-release.ps1 passes it) makes same-version rebuilds distinguishable in Add/Remove Programs and the wizard
#ifdef BuildStamp
  #define DisplayVer AppVersion + " (build " + BuildStamp + ")"
#else
  #define DisplayVer AppVersion
#endif
; a nightly is "0.6.2-nightly.1": the version resource takes numbers only
#define NumericVersion AppVersion
#if Pos("-", AppVersion) > 0
  #define NumericVersion Copy(AppVersion, 1, Pos("-", AppVersion) - 1)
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
CloseApplicationsFilter=HotPursuit2Launcher.exe,nfshp2.exe,HotPursuit2Native.exe,hp2code.dll,hp2recomp.exe,hp2-texup.exe
RestartApplications=no
; the launcher holds this mutex while it runs: setup asks to close it before replacing files
AppMutex=HotPursuit2PC.Launcher
VersionInfoVersion={#NumericVersion}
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
english.UdTitle=Uninstall Hot Pursuit 2 PC
spanish.UdTitle=Desinstalar Hot Pursuit 2 PC
brazilianportuguese.UdTitle=Desinstalar Hot Pursuit 2 PC
french.UdTitle=Désinstaller Hot Pursuit 2 PC
german.UdTitle=Hot Pursuit 2 PC deinstallieren
italian.UdTitle=Disinstalla Hot Pursuit 2 PC
english.UdIntro=The program files will be removed. Your own data is kept unless you choose otherwise below.
spanish.UdIntro=Se eliminarán los archivos del programa. Tus datos se conservan, salvo que elijas lo contrario más abajo.
brazilianportuguese.UdIntro=Os arquivos do programa serão removidos. Seus dados são mantidos, a menos que você escolha o contrário abaixo.
french.UdIntro=Les fichiers du programme seront supprimés. Vos données sont conservées, sauf si vous choisissez le contraire ci-dessous.
german.UdIntro=Die Programmdateien werden entfernt. Ihre Daten bleiben erhalten, sofern Sie unten nichts anderes wählen.
italian.UdIntro=I file del programma verranno rimossi. I tuoi dati vengono conservati, a meno che tu non scelga diversamente qui sotto.
english.UdPath=User data folder: %1
spanish.UdPath=Carpeta de datos del usuario: %1
brazilianportuguese.UdPath=Pasta de dados do usuário: %1
french.UdPath=Dossier des données utilisateur : %1
german.UdPath=Ordner der Benutzerdaten: %1
italian.UdPath=Cartella dei dati utente: %1
english.UdCheck=Also delete my user data (saves, screenshots, textures, caches, settings)
spanish.UdCheck=Borrar también mis datos de usuario (partidas, capturas, texturas, cachés, ajustes)
brazilianportuguese.UdCheck=Apagar também meus dados de usuário (jogos salvos, capturas, texturas, caches, configurações)
french.UdCheck=Supprimer aussi mes données utilisateur (sauvegardes, captures, textures, caches, paramètres)
german.UdCheck=Auch meine Benutzerdaten löschen (Spielstände, Screenshots, Texturen, Caches, Einstellungen)
italian.UdCheck=Elimina anche i miei dati utente (salvataggi, schermate, texture, cache, impostazioni)
english.UdOther=Only the folder above is ever deleted. If you use another data location (a portable copy or a custom data folder), it is not touched.
spanish.UdOther=Solo se borra la carpeta indicada arriba. Si usas otra ubicación de datos (una copia portátil o una carpeta personalizada), no se toca.
brazilianportuguese.UdOther=Somente a pasta indicada acima é apagada. Se você usa outro local de dados (uma cópia portátil ou uma pasta personalizada), ele não é tocado.
french.UdOther=Seul le dossier indiqué ci-dessus est supprimé. Si vous utilisez un autre emplacement de données (copie portable ou dossier personnalisé), il n'est pas touché.
german.UdOther=Es wird nur der oben genannte Ordner gelöscht. Ein anderer Datenspeicherort (portable Kopie oder benutzerdefinierter Ordner) bleibt unberührt.
italian.UdOther=Viene eliminata solo la cartella indicata sopra. Un'altra posizione dei dati (copia portatile o cartella personalizzata) non viene toccata.
english.UdNone=The user data folder does not exist: there is nothing to delete.
spanish.UdNone=La carpeta de datos del usuario no existe: no hay nada que borrar.
brazilianportuguese.UdNone=A pasta de dados do usuário não existe: não há nada para apagar.
french.UdNone=Le dossier des données utilisateur n'existe pas : il n'y a rien à supprimer.
german.UdNone=Der Ordner der Benutzerdaten existiert nicht: Es gibt nichts zu löschen.
italian.UdNone=La cartella dei dati utente non esiste: non c'è nulla da eliminare.
english.UdRefused=For safety, this folder cannot be deleted automatically (unexpected path or link). Nothing was deleted; remove it by hand if you want to.
spanish.UdRefused=Por seguridad, esta carpeta no se puede borrar automáticamente (ruta inesperada o enlace). No se borró nada; elimínala a mano si lo deseas.
brazilianportuguese.UdRefused=Por segurança, esta pasta não pode ser apagada automaticamente (caminho inesperado ou link). Nada foi apagado; remova-a manualmente se quiser.
french.UdRefused=Par sécurité, ce dossier ne peut pas être supprimé automatiquement (chemin inattendu ou lien). Rien n'a été supprimé ; supprimez-le à la main si vous le souhaitez.
german.UdRefused=Aus Sicherheitsgründen kann dieser Ordner nicht automatisch gelöscht werden (unerwarteter Pfad oder Verknüpfung). Es wurde nichts gelöscht; entfernen Sie ihn bei Bedarf manuell.
italian.UdRefused=Per sicurezza questa cartella non può essere eliminata automaticamente (percorso inatteso o collegamento). Non è stato eliminato nulla; rimuovila a mano se vuoi.
english.UdWarn=WARNING: this PERMANENTLY deletes your saves, screenshots, HD textures and settings.%n%nIt cannot be recovered or undone (it does not go to the Recycle Bin).%n%nDo you really want to delete your user data?
spanish.UdWarn=ADVERTENCIA: esto BORRA PERMANENTEMENTE tus partidas, capturas, texturas HD y ajustes.%n%nNo se puede recuperar ni deshacer (no va a la Papelera de reciclaje).%n%n¿Seguro que quieres borrar tus datos de usuario?
brazilianportuguese.UdWarn=AVISO: isto APAGA PERMANENTEMENTE seus jogos salvos, capturas, texturas HD e configurações.%n%nNão é possível recuperar nem desfazer (não vai para a Lixeira).%n%nTem certeza de que quer apagar seus dados de usuário?
french.UdWarn=AVERTISSEMENT : cela SUPPRIME DÉFINITIVEMENT vos sauvegardes, captures, textures HD et paramètres.%n%nIl est impossible de les récupérer ou d'annuler (ils ne vont pas dans la Corbeille).%n%nVoulez-vous vraiment supprimer vos données utilisateur ?
german.UdWarn=WARNUNG: Dadurch werden Ihre Spielstände, Screenshots, HD-Texturen und Einstellungen UNWIDERRUFLICH gelöscht.%n%nSie können nicht wiederhergestellt und der Vorgang nicht rückgängig gemacht werden (kein Papierkorb).%n%nMöchten Sie Ihre Benutzerdaten wirklich löschen?
italian.UdWarn=ATTENZIONE: questo elimina DEFINITIVAMENTE i tuoi salvataggi, le schermate, le texture HD e le impostazioni.%n%nNon è possibile recuperarli né annullare (non vanno nel Cestino).%n%nVuoi davvero eliminare i tuoi dati utente?
english.UdFinal=Last confirmation: uninstall and PERMANENTLY delete everything in%n%n%1%n%nThis cannot be undone. Continue?
spanish.UdFinal=Última confirmación: desinstalar y BORRAR PERMANENTEMENTE todo lo que hay en%n%n%1%n%nNo se puede deshacer. ¿Continuar?
brazilianportuguese.UdFinal=Última confirmação: desinstalar e APAGAR PERMANENTEMENTE tudo em%n%n%1%n%nIsso não pode ser desfeito. Continuar?
french.UdFinal=Dernière confirmation : désinstaller et SUPPRIMER DÉFINITIVEMENT tout le contenu de%n%n%1%n%nCette action est irréversible. Continuer ?
german.UdFinal=Letzte Bestätigung: deinstallieren und alles in%n%n%1%n%nUNWIDERRUFLICH löschen. Dies kann nicht rückgängig gemacht werden. Fortfahren?
italian.UdFinal=Ultima conferma: disinstallare ed eliminare DEFINITIVAMENTE tutto in%n%n%1%n%nL'operazione non può essere annullata. Continuare?
english.UdDone=Your user data was deleted: %1
spanish.UdDone=Tus datos de usuario se borraron: %1
brazilianportuguese.UdDone=Seus dados de usuário foram apagados: %1
french.UdDone=Vos données utilisateur ont été supprimées : %1
german.UdDone=Ihre Benutzerdaten wurden gelöscht: %1
italian.UdDone=I tuoi dati utente sono stati eliminati: %1
english.UdFail=Some user data could not be deleted (a file may be in use). Close the game or launcher and delete this folder by hand: %1
spanish.UdFail=No se pudieron borrar algunos datos del usuario (puede que un archivo esté en uso). Cierra el juego o el lanzador y borra esta carpeta a mano: %1
brazilianportuguese.UdFail=Alguns dados de usuário não puderam ser apagados (um arquivo pode estar em uso). Feche o jogo ou o launcher e apague esta pasta manualmente: %1
french.UdFail=Certaines données utilisateur n'ont pas pu être supprimées (un fichier est peut-être utilisé). Fermez le jeu ou le lanceur et supprimez ce dossier à la main : %1
german.UdFail=Einige Benutzerdaten konnten nicht gelöscht werden (eine Datei ist evtl. in Benutzung). Schließen Sie Spiel oder Launcher und löschen Sie diesen Ordner manuell: %1
italian.UdFail=Alcuni dati utente non sono stati eliminati (un file potrebbe essere in uso). Chiudi il gioco o il launcher ed elimina questa cartella a mano: %1
english.UdQuestion=Do you also want to delete your user data (saves, screenshots, textures, caches, settings)?%n%nYes = delete it as well. No = keep it (recommended). Cancel = do not uninstall.
spanish.UdQuestion=¿Quieres borrar también tus datos de usuario (partidas, capturas, texturas, cachés, ajustes)?%n%nSí = borrarlos también. No = conservarlos (recomendado). Cancelar = no desinstalar.
brazilianportuguese.UdQuestion=Deseja apagar também seus dados de usuário (jogos salvos, capturas, texturas, caches, configurações)?%n%nSim = apagar também. Não = manter (recomendado). Cancelar = não desinstalar.
french.UdQuestion=Voulez-vous aussi supprimer vos données utilisateur (sauvegardes, captures, textures, caches, paramètres) ?%n%nOui = les supprimer aussi. Non = les conserver (recommandé). Annuler = ne pas désinstaller.
german.UdQuestion=Möchten Sie auch Ihre Benutzerdaten löschen (Spielstände, Screenshots, Texturen, Caches, Einstellungen)?%n%nJa = auch löschen. Nein = behalten (empfohlen). Abbrechen = nicht deinstallieren.
italian.UdQuestion=Vuoi eliminare anche i tuoi dati utente (salvataggi, schermate, texture, cache, impostazioni)?%n%nSì = elimina anche. No = conserva (consigliato). Annulla = non disinstallare.
english.UdBtnUninstall=Uninstall
spanish.UdBtnUninstall=Desinstalar
brazilianportuguese.UdBtnUninstall=Desinstalar
french.UdBtnUninstall=Désinstaller
german.UdBtnUninstall=Deinstallieren
italian.UdBtnUninstall=Disinstalla
english.UdBtnCancel=Cancel
spanish.UdBtnCancel=Cancelar
brazilianportuguese.UdBtnCancel=Cancelar
french.UdBtnCancel=Annuler
german.UdBtnCancel=Abbrechen
italian.UdBtnCancel=Annulla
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
; the wildcard + recursesubdirs also installs {app}\tools\ (convert-pth-to-ncnn.ps1, convert_pth_to_ncnn.py: the launcher's .pth import needs them);
; the uninstaller removes every file listed here, and the then-empty tools folder, through its own log
Source: "{#SourceDir}\*"; DestDir: "{app}"; Excludes: "hp2-texup.exe"; Flags: ignoreversion recursesubdirs createallsubdirs; Components: main
Source: "{#SourceDir}\hp2-texup.exe"; DestDir: "{app}"; Flags: ignoreversion; Components: texup

[Icons]
; IconFilename = the exe's embedded icon (no loose .ico ships); AppUserModelID = the launcher's id (appid::kLauncher in native/src/app_identity.h).
Name: "{group}\Hot Pursuit 2 PC"; Filename: "{app}\HotPursuit2Launcher.exe"; IconFilename: "{app}\HotPursuit2Launcher.exe"; IconIndex: 0; AppUserModelID: "HotPursuit2PC.Launcher"; Tasks: startmenuicon
Name: "{group}\{cm:UninstallProgram,Hot Pursuit 2 PC}"; Filename: "{uninstallexe}"; Tasks: startmenuicon
Name: "{autodesktop}\Hot Pursuit 2 PC"; Filename: "{app}\HotPursuit2Launcher.exe"; IconFilename: "{app}\HotPursuit2Launcher.exe"; IconIndex: 0; AppUserModelID: "HotPursuit2PC.Launcher"; Tasks: desktopicon

[Run]
Filename: "{app}\HotPursuit2Launcher.exe"; Description: "{cm:LaunchProgram,Hot Pursuit 2 PC}"; Flags: nowait postinstall skipifsilent

[InstallDelete]
; the game exe was HotPursuit2Native.exe up to v0.5.10 (now nfshp2.exe); the player's data folder is untouched
Type: files; Name: "{app}\HotPursuit2Native.exe"
Type: files; Name: "{app}\native\HotPursuit2Native.exe"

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
    // line 2: the Inno language the player chose; the launcher uses it only while no language is saved (oobe_profile.h)
    SaveStringToFile(ExpandConstant('{app}\installed.flag'), 'installed' + #13#10 + 'language=' + ActiveLanguage + #13#10, False);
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

// "0.6.2-nightly.3 (build ...)": the numbers first, then a nightly before its release and nightlies by their number
function CompareVersions(A, B: String): Integer;
var I, NA, NB: Integer;
    SA, SB: String;
begin
  I := Pos(' ', A);
  if I > 0 then A := Copy(A, 1, I - 1);
  I := Pos(' ', B);
  if I > 0 then B := Copy(B, 1, I - 1);
  SA := '';
  SB := '';
  I := Pos('-', A);
  if I > 0 then begin SA := Copy(A, I + 1, Length(A)); A := Copy(A, 1, I - 1); end;
  I := Pos('-', B);
  if I > 0 then begin SB := Copy(B, I + 1, Length(B)); B := Copy(B, 1, I - 1); end;
  Result := CompareDotted(A, B);
  if Result <> 0 then Exit;
  if (SA = '') and (SB = '') then Exit;
  if SA = '' then begin Result := 1; Exit; end;
  if SB = '' then begin Result := -1; Exit; end;
  StringChangeEx(SA, 'nightly.', '', True);
  StringChangeEx(SB, 'nightly.', '', True);
  NA := StrToIntDef(SA, 0);
  NB := StrToIntDef(SB, 0);
  if NA < NB then Result := -1
  else if NA > NB then Result := 1;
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
  if (CompareVersions(Old, '{#AppVersion}') > 0) and not WizardSilent then
    Result := MsgBox(FmtMessage(CustomMessage('Downgrade'), [Old, '{#AppVersion}']), mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES;
end;

procedure InitializeWizard;
begin
  WizardForm.WelcomeLabel2.Caption := WizardForm.WelcomeLabel2.Caption + #13#10#13#10 + CustomMessage('AboutDisc');
end;

// ---- uninstall: optional deletion of the player's data (off by default, guarded; ADR 0029) ----
function GetFileAttributesW(lpFileName: String): Cardinal;
  external 'GetFileAttributesW@kernel32.dll stdcall';

var
  DeleteUserData: Boolean;

// 0 = the standard data root may be deleted, 1 = it does not exist, 2 = unsafe path (refused), 3 = reparse point / junction (refused)
function UserDataState(var Root: String): Integer;
var
  Base, App: String;
  Attr: Cardinal;
begin
  Result := 2;
  Base := RemoveBackslash(ExpandConstant('{localappdata}'));
  Root := Base + '\HotPursuit2PC';
  App := RemoveBackslash(ExpandConstant('{app}'));
  if Length(Base) < 10 then Exit;
  if Length(Root) < 20 then Exit;
  if (Base[2] <> ':') or (Base[3] <> '\') then Exit;  // absolute local path only
  if CompareText(ExtractFileName(Root), 'HotPursuit2PC') <> 0 then Exit;
  if CompareText(Root, Base) = 0 then Exit;
  // the program folder is never inside the data root, and the data root is never inside the program folder
  if (App <> '') and ((Pos(Lowercase(Root) + '\', Lowercase(App) + '\') = 1) or (Pos(Lowercase(App) + '\', Lowercase(Root) + '\') = 1)) then Exit;
  if not DirExists(Root) then
  begin
    Result := 1;
    Exit;
  end;
  Attr := GetFileAttributesW(Root);
  if (Attr = $FFFFFFFF) or ((Attr and $400) <> 0) then  // INVALID_FILE_ATTRIBUTES or FILE_ATTRIBUTE_REPARSE_POINT
  begin
    Result := 3;
    Exit;
  end;
  Result := 0;
end;

function CmdDeleteUserData: Boolean;
var I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), '/DELETEUSERDATA=1') = 0 then Result := True;
end;

// Message-box flow (no custom form: CreateCustomForm differs between Inno 6.x versions).
// Returns True when the player chose to go on (DeleteUserData tells whether to delete the data), False to cancel the uninstall.
function AskUserData(const Root: String; State: Integer): Boolean;
var
  Prompt: String;
  R: Integer;
begin
  Result := True;
  if State = 2 then
  begin
    MsgBox(CustomMessage('UdRefused'), mbInformation, MB_OK);  // unsafe path: nothing can be deleted, the uninstall goes on
    Exit;
  end;
  if State = 3 then
  begin
    MsgBox(CustomMessage('UdRefused'), mbInformation, MB_OK);
    Exit;
  end;
  if State = 1 then Exit;  // no data folder: nothing to ask
  Prompt := CustomMessage('UdIntro') + #13#10#13#10 + FmtMessage(CustomMessage('UdPath'), [Root]) + #13#10#13#10 + CustomMessage('UdQuestion') + #13#10#13#10 + CustomMessage('UdOther');
  while True do
  begin
    // Yes = also delete the data, No = keep it (default), Cancel = do not uninstall
    R := MsgBox(Prompt, mbConfirmation, MB_YESNOCANCEL or MB_DEFBUTTON2);
    if R = IDCANCEL then
    begin
      Result := False;
      Exit;
    end;
    if R <> IDYES then Exit;
    // last confirmation (default No); No goes back to the question
    if MsgBox(FmtMessage(CustomMessage('UdFinal'), [Root]), mbError, MB_YESNO or MB_DEFBUTTON2) = IDYES then
    begin
      DeleteUserData := True;
      Exit;
    end;
  end;
end;

function InitializeUninstall: Boolean;
var
  Root: String;
  State: Integer;
begin
  Result := True;
  DeleteUserData := False;
  State := UserDataState(Root);
  if UninstallSilent then
  begin
    // silent uninstalls keep the data unless /DELETEUSERDATA=1 is given explicitly
    if CmdDeleteUserData and (State = 0) then DeleteUserData := True;
    Exit;
  end;
  Result := AskUserData(Root, State);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Root: String;
begin
  if CurUninstallStep <> usPostUninstall then Exit;
  if DeleteUserData then
  begin
    // the guards run again right before deleting
    if UserDataState(Root) = 0 then
    begin
      Log('User data deletion: ' + Root);
      if DelTree(Root, True, True, True) and not DirExists(Root) then
      begin
        Log('User data deleted: ' + Root);
        if not UninstallSilent then MsgBox(FmtMessage(CustomMessage('UdDone'), [Root]), mbInformation, MB_OK);
      end else
      begin
        Log('User data deletion incomplete: ' + Root);
        if not UninstallSilent then MsgBox(FmtMessage(CustomMessage('UdFail'), [Root]), mbError, MB_OK);
      end;
    end else
    begin
      Log('User data deletion refused by the guards: ' + Root);
      if not UninstallSilent then MsgBox(CustomMessage('UdRefused'), mbError, MB_OK);
    end;
  end else
  begin
    Log('User data kept.');
    if not UninstallSilent then MsgBox(CustomMessage('KeptData'), mbInformation, MB_OK);
  end;
end;
