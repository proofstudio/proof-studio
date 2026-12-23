; The installer of Proof Studio, compiled by scripts/package.cmd only:
;   ISCC /DVersion=<x.y.z-label> /DStage=<folder laid out> /DOutput=<folder> daw-ia.iss
;
; Per user, without administrator rights, in %LOCALAPPDATA%\Programs\DAW IA
; (no other account sees it). Not signed: Windows
; warns that the publisher is unknown.
;
; The uninstaller always takes the application's folder (the program, its
; Python, the services' environment and what was installed into it later) and
; its shortcuts. It asks, one box per line, unticked, for what lives outside
; it: the models' weights, the kept stems and crash reports, this machine's
; settings, the index of the samples, the API key kept by Windows. It never
; looks at Documents\DAW IA, where the projects are. Silent, it asks nothing
; and keeps all of that, unless /RETIRER= names what to take.

#ifndef Version
  #error Version is given by scripts/package.cmd
#endif
#ifndef Stage
  #error Stage is given by scripts/package.cmd
#endif
#ifndef Output
  #error Output is given by scripts/package.cmd
#endif

[Setup]
AppId={{E2BFB691-BA12-4171-A621-C1B6A2E12C10}
AppName=Proof Studio
AppVersion={#Version}
AppVerName={cm:Named}
AppPublisher=Proof Studio
DefaultDirName={localappdata}\Programs\DAW IA
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#Output}
OutputBaseFilename=Proof-Studio-{#Version}-installation
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\DAW IA.exe
UninstallDisplayName={cm:Named}
SetupLogging=yes
ShowLanguageDialog=no
; The brand (assets/marque), drawn by scripts/marque.cmd.
SetupIconFile=..\..\core\app\resources\proof.ico
WizardImageFile=proof-accueil.bmp
WizardSmallImageFile=proof-petit.bmp

; The language of Windows, without asking; English, the first one, for every other language than French,
; as Proof chooses its own at its first launch.
[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "french"; MessagesFile: "compiler:Languages\French.isl"

[CustomMessages]
french.Named=Proof Studio Bêta 1
english.Named=Proof Studio Beta 1
french.Demo=Proof Studio — Démonstration
english.Demo=Proof Studio — Demo
french.OpenDemo=Ouvrir la démonstration
english.OpenDemo=Open the demo
french.Remove=Désinstaller Proof Studio
english.Remove=Uninstall Proof Studio
french.Said=Le programme et ses raccourcis partent. Tes projets (Documents\DAW IA) restent. Coche ce que tu veux retirer aussi :
english.Said=The program and its shortcuts will be removed. Your projects (Documents\DAW IA) stay. Check what you also want to remove:
french.Models=Les modèles téléchargés (voix, séparateur) — %1
english.Models=The downloaded models (voice, stem splitter) — %1
french.Kept=Les stems gardés et les rapports de plantage — %1
english.Kept=The stems you kept and the crash reports — %1
french.Settings=Les réglages de cette machine (carte son, plugins, micro, disposition, journal) — %1
english.Settings=This machine's settings (audio device, plugins, mic, layout, log) — %1
french.Index=L'index de tes samples — %1
english.Index=The index of your samples — %1
french.Key=La clé d'API rangée par Windows
english.Key=The API key kept by Windows
french.Uninstall=Désinstaller
english.Uninstall=Uninstall
french.Cancel=Annuler
english.Cancel=Cancel
french.Mark=,
english.Mark=.
french.Go=Go
english.Go=GB
french.Mo=Mo
english.Mo=MB
french.Ko=ko
english.Ko=KB

[Files]
Source: "{#Stage}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Icons]
Name: "{autoprograms}\Proof Studio"; Filename: "{app}\DAW IA.exe"
Name: "{autoprograms}\{cm:Demo}"; Filename: "{app}\DAW IA.exe"; Parameters: "--demonstration"
; The last page speaks of an icon on the
; desktop, and there is one now. Inno removes it at the uninstall.
Name: "{autodesktop}\Proof Studio"; Filename: "{app}\DAW IA.exe"

[InstallDelete]
; The fonts' licenses, in « fonts-OFL »: the folder had a French name.
Type: filesandordirs; Name: "{app}\licences-polices"
; Installed over DAW IA (the same AppId, one entry in « Applications
; installées »): its two shortcuts of the old name go.
Type: files; Name: "{autoprograms}\DAW IA.lnk"
Type: files; Name: "{autoprograms}\DAW IA — Démonstration.lnk"
; Installed again in English over an older version, which spoke French to everyone.
Type: files; Name: "{autoprograms}\Proof Studio — Démonstration.lnk"; Languages: english
; The sounds Proof ships, laid again each time: installed over a version from before the single
; kit, its twenty older sounds stayed beside the new ones, and « Composer un kit » chose
; no kick. Projects hold their own copy of each sample: none reads this folder.
Type: filesandordirs; Name: "{app}\demo\sons"
; The services' code: a package this version no longer has, left by an older one, was still loaded, and
; stopped every service that starts by daw-services.
Type: filesandordirs; Name: "{app}\services\src"

[Run]
Filename: "{app}\DAW IA.exe"; Parameters: "--demonstration"; Description: "{cm:OpenDemo}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; What the application wrote in its own folder: the services' environment,
; uv's cache, the extras installed at first use.
Type: filesandordirs; Name: "{app}"

[Code]
const
  CredTypeGeneric = 1;
  KeyTarget = 'DAW IA/anthropic';
  IndexName = 'samples-index.json';

function CredDeleteW(TargetName: String; CredType: DWORD; Flags: DWORD): BOOL;
  external 'CredDeleteW@advapi32.dll stdcall';

var
  Models, Kept, Settings, Index, Key: Boolean;

function LocalFolder(const Name: String): String;
begin
  Result := ExpandConstant('{localappdata}\DAW IA\') + Name;
end;

function SettingsFolder: String;
begin
  Result := ExpandConstant('{userappdata}\DAW IA');
end;

// The bytes under a folder, or of a file; 0 when it is not there.
function SizeOf(const Path: String): Int64;
var
  Found: TFindRec;
begin
  Result := 0;
  if FileExists(Path) then
  begin
    if FindFirst(Path, Found) then
    begin
      Result := Int64(Found.SizeLow) + Int64(Found.SizeHigh) * 4294967296;
      FindClose(Found);
    end;
    Exit;
  end;
  if FindFirst(Path + '\*', Found) then
  try
    repeat
      if (Found.Name <> '.') and (Found.Name <> '..') then
      begin
        if (Found.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0 then
          Result := Result + SizeOf(Path + '\' + Found.Name)
        else
          Result := Result + Int64(Found.SizeLow) + Int64(Found.SizeHigh) * 4294967296;
      end;
    until not FindNext(Found);
  finally
    FindClose(Found);
  end;
end;

function SizeText(Bytes: Int64): String;
begin
  if Bytes >= 1073741824 then
    Result := IntToStr(Bytes div 1073741824) + CustomMessage('Mark') + IntToStr((Bytes mod 1073741824) * 10 div 1073741824) + ' ' + CustomMessage('Go')
  else if Bytes >= 1048576 then
    Result := IntToStr(Bytes div 1048576) + ' ' + CustomMessage('Mo')
  else
    Result := IntToStr(Bytes div 1024) + ' ' + CustomMessage('Ko');
end;

function AddBox(Form: TSetupForm; var Top: Integer; const Caption: String; Present: Boolean): TNewCheckBox;
begin
  Result := TNewCheckBox.Create(Form);
  Result.Parent := Form;
  Result.Left := ScaleX(16);
  Result.Top := Top;
  Result.Width := Form.ClientWidth - ScaleX(32);
  Result.Height := ScaleY(20);
  Result.Caption := Caption;
  Result.Checked := False;
  Result.Enabled := Present;
  Top := Top + ScaleY(26);
end;

// Asked before anything is removed. A silent uninstall asks nothing and
// keeps everything outside the application's folder, unless it is given
// /RETIRER=modeles,stems,reglages,index,cle (the blank machine's test).
function InitializeUninstall: Boolean;
var
  Form: TSetupForm;
  Said: TNewStaticText;
  Boxes: array[0..4] of TNewCheckBox;
  Ok, Cancel: TNewButton;
  Top: Integer;
  KeptBytes, SettingsBytes: Int64;
  Asked: String;
begin
  Result := True;
  if UninstallSilent then
  begin
    Asked := ',' + Lowercase(ExpandConstant('{param:RETIRER|}')) + ',';
    Models := Pos(',modeles,', Asked) > 0;
    Kept := Pos(',stems,', Asked) > 0;
    Settings := Pos(',reglages,', Asked) > 0;
    Index := Pos(',index,', Asked) > 0;
    Key := Pos(',cle,', Asked) > 0;
    Exit;
  end;

  Form := CreateCustomForm(ScaleX(520), ScaleY(300), False, True);
  Form.Caption := CustomMessage('Remove');

  Said := TNewStaticText.Create(Form);
  Said.Parent := Form;
  Said.Left := ScaleX(16);
  Said.Top := ScaleY(14);
  Said.Width := Form.ClientWidth - ScaleX(32);
  Said.AutoSize := False;
  Said.WordWrap := True;
  Said.Height := ScaleY(48);
  Said.Caption := CustomMessage('Said');

  KeptBytes := SizeOf(LocalFolder('stems')) + SizeOf(LocalFolder('plantages'));
  SettingsBytes := SizeOf(SettingsFolder) - SizeOf(SettingsFolder + '\' + IndexName);
  Top := ScaleY(70);
  Boxes[0] := AddBox(Form, Top, FmtMessage(CustomMessage('Models'), [SizeText(SizeOf(LocalFolder('models')))]),
    DirExists(LocalFolder('models')));
  Boxes[1] := AddBox(Form, Top, FmtMessage(CustomMessage('Kept'), [SizeText(KeptBytes)]),
    DirExists(LocalFolder('stems')) or DirExists(LocalFolder('plantages')));
  Boxes[2] := AddBox(Form, Top, FmtMessage(CustomMessage('Settings'), [SizeText(SettingsBytes)]), DirExists(SettingsFolder));
  Boxes[3] := AddBox(Form, Top, FmtMessage(CustomMessage('Index'), [SizeText(SizeOf(SettingsFolder + '\' + IndexName))]),
    FileExists(SettingsFolder + '\' + IndexName));
  Boxes[4] := AddBox(Form, Top, CustomMessage('Key'), True);

  Ok := TNewButton.Create(Form);
  Ok.Parent := Form;
  Ok.Caption := CustomMessage('Uninstall');
  Ok.ModalResult := mrOk;
  Ok.Width := ScaleX(110);
  Ok.Height := ScaleY(26);
  Ok.Left := Form.ClientWidth - ScaleX(16) - 2 * Ok.Width - ScaleX(8);
  Ok.Top := Form.ClientHeight - ScaleY(16) - Ok.Height;

  Cancel := TNewButton.Create(Form);
  Cancel.Parent := Form;
  Cancel.Caption := CustomMessage('Cancel');
  Cancel.ModalResult := mrCancel;
  Cancel.Width := Ok.Width;
  Cancel.Height := Ok.Height;
  Cancel.Left := Form.ClientWidth - ScaleX(16) - Cancel.Width;
  Cancel.Top := Ok.Top;

  Form.ActiveControl := Ok;
  if Form.ShowModal <> mrOk then
  begin
    Result := False;
    Exit;
  end;
  Models := Boxes[0].Checked;
  Kept := Boxes[1].Checked;
  Settings := Boxes[2].Checked;
  Index := Boxes[3].Checked;
  Key := Boxes[4].Checked;
end;

// Everything in the settings folder but the index of the samples.
procedure RemoveSettingsButIndex;
var
  Found: TFindRec;
  Path: String;
begin
  if FindFirst(SettingsFolder + '\*', Found) then
  try
    repeat
      if (Found.Name <> '.') and (Found.Name <> '..') and (CompareText(Found.Name, IndexName) <> 0) then
      begin
        Path := SettingsFolder + '\' + Found.Name;
        if (Found.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0 then
          DelTree(Path, True, True, True)
        else
          DeleteFile(Path);
      end;
    until not FindNext(Found);
  finally
    FindClose(Found);
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep <> usPostUninstall then
    Exit;
  if Models then
    DelTree(LocalFolder('models'), True, True, True);
  if Kept then
  begin
    DelTree(LocalFolder('stems'), True, True, True);
    DelTree(LocalFolder('plantages'), True, True, True);
  end;
  if Settings then
    RemoveSettingsButIndex;
  if Index then
    DeleteFile(SettingsFolder + '\' + IndexName);
  if Settings and Index then
    RemoveDir(SettingsFolder);
  if Models and Kept then
    RemoveDir(ExpandConstant('{localappdata}\DAW IA'));
  if Key then
    CredDeleteW(KeyTarget, CredTypeGeneric, 0);
end;
