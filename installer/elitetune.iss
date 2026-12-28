; Installeur EliteTune (Inno Setup 6). Construire avec tools\make_installer.ps1.
;   ISCC.exe /DAppVersion=1.0.0 installer\elitetune.iss

#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif
#ifndef BinDir
  #define BinDir "..\build\vs2022\bin\Release"
#endif

[Setup]
AppId={{7E3C2B9A-5D41-4F2E-9C8B-2A6D1E4F5B70}
AppName=EliteTune
AppVersion={#AppVersion}
AppVerName=EliteTune {#AppVersion}
AppPublisher=EliteTune
AppComments=Tuning logiciel des joysticks de la Xbox Elite Series 2 (Windows). Rien n'est écrit dans la manette.
DefaultDirName={autopf}\EliteTune
DefaultGroupName=EliteTune
DisableProgramGroupPage=yes
PrivilegesRequired=admin
; « Pour moi seulement » possible (dossier utilisateur, sans droits administrateur).
PrivilegesRequiredOverridesAllowed=dialog commandline
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir=..\dist
OutputBaseFilename=EliteTune-{#AppVersion}-Setup
SetupIconFile=..\assets\elitetune.ico
UninstallDisplayIcon={app}\EliteTune.exe
UninstallDisplayName=EliteTune {#AppVersion}
InfoBeforeFile=avant-installation.txt
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
; Meme mutex que l'application : installation et desinstallation demandent de fermer EliteTune.
AppMutex=Local\EliteTune.SingleInstance
CloseApplications=yes
RestartApplications=no
VersionInfoVersion={#AppVersion}
VersionInfoDescription=Installeur EliteTune

[Languages]
Name: "french"; MessagesFile: "compiler:Languages\French.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#BinDir}\EliteTune.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BinDir}\EliteTuneGuard.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\docs\*.md"; DestDir: "{app}\docs"; Flags: ignoreversion
Source: "avant-installation.txt"; DestDir: "{app}"; DestName: "A-LIRE.txt"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\EliteTune"; Filename: "{app}\EliteTune.exe"
Name: "{autodesktop}\EliteTune"; Filename: "{app}\EliteTune.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\EliteTune.exe"; Description: "{cm:LaunchProgram,EliteTune}"; Flags: nowait postinstall skipifsilent runasoriginaluser
; Mise a jour lancee depuis EliteTune (/SILENT /RELAUNCH=1) : l'application est relancee a la fin.
Filename: "{app}\EliteTune.exe"; Flags: nowait runasoriginaluser; Check: RelaunchAfterUpdate

[UninstallRun]
; Securite : si une session de masquage est restee ouverte, HidHide est restaure avant de retirer l'app.
Filename: "{app}\EliteTuneGuard.exe"; Parameters: "--restore"; Flags: runhidden waituntilterminated; RunOnceId: "RestoreHidHide"

[Code]
var
  DriverPage: TInputOptionWizardPage;
  HadViGEm, HadHidHide, InstalledHidHide: Boolean;
  DriverReport: String;

function RelaunchAfterUpdate(): Boolean;
begin
  Result := WizardSilent and (ExpandConstant('{param:RELAUNCH|0}') = '1');
end;

function ServiceExists(const Name: String): Boolean;
begin
  Result := RegKeyExists(HKLM, 'SYSTEM\CurrentControlSet\Services\' + Name);
end;

function WingetAvailable(): Boolean;
var
  Code: Integer;
begin
  Result := Exec(ExpandConstant('{cmd}'), '/c where winget >nul 2>nul', '', SW_HIDE, ewWaitUntilTerminated, Code)
            and (Code = 0);
end;

procedure InitializeWizard();
var
  Avail: Boolean;
  V, H: String;
begin
  HadViGEm := ServiceExists('ViGEmBus');
  HadHidHide := ServiceExists('HidHide');
  Avail := WingetAvailable();
  DriverPage := CreateInputOptionPage(wpSelectTasks,
    'Pilotes requis', 'ViGEmBus (manette virtuelle) et HidHide (masquage de la vraie manette)',
    'EliteTune s''appuie sur deux pilotes publics et signés, installés séparément depuis leurs paquets ' +
    'officiels avec winget. Cocher une case accepte la licence du pilote, affichée par winget. ' +
    'Une fenêtre de console montre l''installation ; Windows peut demander une confirmation.' + #13#10#13#10 +
    'Sans ces pilotes, EliteTune lit et mesure la manette, mais ne peut rien envoyer aux jeux.',
    False, False);
  if HadViGEm then V := ' — déjà installé' else V := ' — absent';
  if HadHidHide then H := ' — déjà installé' else H := ' — absent (redémarrage demandé ensuite)';
  DriverPage.Add('Installer ViGEmBus via winget (ViGEm.ViGEmBus)' + V);
  DriverPage.Add('Installer HidHide via winget (Nefarius.HidHide)' + H);
  DriverPage.Values[0] := (not HadViGEm) and Avail;
  DriverPage.Values[1] := (not HadHidHide) and Avail;
  if HadViGEm or not Avail then DriverPage.CheckListBox.ItemEnabled[0] := False;
  if HadHidHide or not Avail then DriverPage.CheckListBox.ItemEnabled[1] := False;
  if not Avail then
    DriverPage.Description := 'winget est introuvable : installez les pilotes depuis leurs pages officielles ' +
      '(github.com/nefarius/ViGEmBus et github.com/nefarius/HidHide).';
end;

function InstallWithWinget(const Id, Name, Service: String): Boolean;
var
  Code: Integer;
begin
  Result := False;
  WizardForm.StatusLabel.Caption := 'Installation de ' + Name + ' via winget…';
  // Console visible : l'utilisateur voit ce que fait winget.
  Exec(ExpandConstant('{cmd}'), '/c winget install --id ' + Id + ' -e --accept-package-agreements ' +
       '--accept-source-agreements', '', SW_SHOWNORMAL, ewWaitUntilTerminated, Code);
  // On ne se fie pas au seul code de retour : le service du pilote doit exister.
  Result := ServiceExists(Service);
  if Result then
    DriverReport := DriverReport + Name + ' : installé.' + #13#10
  else
    DriverReport := DriverReport + Name + ' : NON installé (code winget ' + IntToStr(Code) + '). ' +
      'Installez-le depuis sa page officielle.' + #13#10;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
  begin
    // Installation silencieuse : aucun pilote sans demande explicite (/INSTALLDRIVERS=1).
    if WizardSilent and (ExpandConstant('{param:INSTALLDRIVERS|0}') <> '1') then Exit;
    if DriverPage.Values[0] and not ServiceExists('ViGEmBus') then
      InstallWithWinget('ViGEm.ViGEmBus', 'ViGEmBus', 'ViGEmBus');
    if DriverPage.Values[1] and not ServiceExists('HidHide') then
      InstalledHidHide := InstallWithWinget('Nefarius.HidHide', 'HidHide', 'HidHide');
    if (DriverReport <> '') and not WizardSilent then
      MsgBox(DriverReport, mbInformation, MB_OK);
  end;
end;

function NeedRestart(): Boolean;
begin
  // HidHide n'est actif qu'apres un redemarrage.
  Result := InstalledHidHide;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Data: String;
begin
  if CurUninstallStep = usPostUninstall then
  begin
    Data := ExpandConstant('{localappdata}\EliteTune');
    if DirExists(Data) and not UninstallSilent then
    begin
      if FileExists(Data + '\cloak_state.json') then
        MsgBox('Une session de masquage HidHide n''a pas pu être restaurée automatiquement. ' +
               'Le dossier ' + Data + ' est conservé ; ouvrez HidHide Configuration Client pour vérifier.',
               mbError, MB_OK)
      else if MsgBox('Supprimer aussi vos profils et réglages EliteTune ?' + #13#10 + Data,
                     mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
        DelTree(Data, True, True, True);
    end;
    if not UninstallSilent then
      MsgBox('ViGEmBus et HidHide restent installés (d''autres logiciels peuvent les utiliser). ' +
             'Pour les retirer : Paramètres > Applications.', mbInformation, MB_OK);
  end;
end;
