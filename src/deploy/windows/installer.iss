; Installer of the Windows app. tools/package_windows.py --installer compiles it with
; SourceDir (the assembled app), OutputDir, AppVersion and FileVersion defined.

#define AppName "Counter-Strike Extended"
#define AppProgram "Counter-Strike Extended.exe"
#define ProjectAddress "https://github.com/baarsik/CounterStrikeExtended"

[Setup]
AppId={{665C5E7C-18A2-4216-8C24-F7F7B8ABDE77}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher={#AppName}
AppPublisherURL={#ProjectAddress}
AppSupportURL={#ProjectAddress}/issues
AppUpdatesURL={#ProjectAddress}/releases
VersionInfoVersion={#FileVersion}
OutputDir={#OutputDir}
OutputBaseFilename=Counter-Strike-Extended-Setup
SetupIconFile=Game.ico
UninstallDisplayIcon={app}\{#AppProgram}
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
LZMAUseSeparateProcess=yes
MinVersion=10.0
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; The game needs no administrator. Any folder on any drive can be chosen, and the game files
; from Steam are copied into the same folder on the first start.
PrivilegesRequired=lowest
DefaultDirName={autopf}\{#AppName}
DisableProgramGroupPage=yes
; Room for the files that the first start copies from Steam.
ExtraDiskSpaceRequired=943718400
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[InstallDelete]
; An update must not leave modules or resources of the previous version behind.
Type: filesandordirs; Name: "{app}\runtime"; Check: HoldsThisApp(ExpandConstant('{app}'))
Type: filesandordirs; Name: "{app}\licenses"; Check: HoldsThisApp(ExpandConstant('{app}'))

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#AppName}\{#AppName}"; Filename: "{app}\{#AppProgram}"
Name: "{autoprograms}\{#AppName}\Import Game Files Again"; Filename: "{app}\{#AppProgram}"; Parameters: "--cse-import-again"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppProgram}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#AppProgram}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent

[Code]
function HoldsThisApp(Folder: String): Boolean;
begin
  Result := FileExists(AddBackslash(Folder) + 'files.txt') and FileExists(AddBackslash(Folder) + '{#AppProgram}');
end;

function HoldsOriginalGame(Folder: String): Boolean;
begin
  Folder := AddBackslash(Folder);
  Result := FileExists(Folder + 'hl.exe') or DirExists(Folder + 'valve') or DirExists(Folder + 'cstrike');
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if (CurPageID = wpSelectDir) and HoldsOriginalGame(WizardDirValue) then begin
    SuppressibleMsgBox('This folder holds a copy of Half-Life or Counter-Strike. Choose another folder. ' +
      '{#AppName} copies what it needs from Steam and leaves the original as it is.', mbError, MB_OK, IDOK);
    Result := False;
  end;
end;

function IsGameRunning: Boolean;
var
  Engine: String;
  Stream: TFileStream;
begin
  Result := False;
  Engine := ExpandConstant('{app}\runtime\hw.dll');
  if FileExists(Engine) then begin
    try
      Stream := TFileStream.Create(Engine, fmOpenReadWrite);
      Stream.Free;
    except
      Result := True;
    end;
  end;
end;

function InitializeUninstall: Boolean;
begin
  Result := True;
  while Result and IsGameRunning do
    Result := SuppressibleMsgBox('Close {#AppName} before you uninstall it.', mbError, MB_RETRYCANCEL, IDCANCEL) = IDRETRY;
end;

{ The import writes these, so the uninstaller does not know them. The player's settings stay. }
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Folder: String;
begin
  if CurUninstallStep = usPostUninstall then begin
    Folder := ExpandConstant('{app}\');
    if FileExists(Folder + 'GameData\receipt.txt') then
      DelTree(Folder + 'GameData', True, True, True);
    DeleteFile(Folder + 'GameData.lock');
    RemoveDir(Folder);
  end;
end;
