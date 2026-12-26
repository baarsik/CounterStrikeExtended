; Installer of the Windows app. tools/package_windows.py --installer compiles it with
; SourceDir (the assembled app), OutputDir, AppVersion and FileVersion defined.

#define AppName "Counter-Strike Extended"
#define AppProgram "Counter-Strike Extended.exe"
#define AppIdentifier "{665C5E7C-18A2-4216-8C24-F7F7B8ABDE77}"
; Where the game keeps its language. src/common/interface_language_preference.cpp reads it.
#define LanguageKey "Software\CounterStrikeExtended\Interface"
#define LanguageValue "Language"
#define ProjectAddress "https://github.com/baarsik/CounterStrikeExtended"

[Setup]
AppId={{#AppIdentifier}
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
; NextButtonClick checks an existing folder.
DirExistsWarning=no
; Room for the files that the first start copies from Steam.
ExtraDiskSpaceRequired=943718400
RestartApplications=no

[Languages]
; The names are the game's own names for its languages.
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "french"; MessagesFile: "compiler:Languages\French.isl"
Name: "german"; MessagesFile: "compiler:Languages\German.isl"
Name: "italian"; MessagesFile: "compiler:Languages\Italian.isl"
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"
Name: "schinese"; MessagesFile: "languages\ChineseSimplified.isl"
Name: "tchinese"; MessagesFile: "languages\ChineseTraditional.isl"
Name: "koreana"; MessagesFile: "compiler:Languages\Korean.isl"
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"
Name: "polish"; MessagesFile: "compiler:Languages\Polish.isl"

#include "installer_text.iss"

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
Name: "{autoprograms}\{#AppName}\{cm:CseImportAgain}"; Filename: "{app}\{#AppProgram}"; Parameters: "--cse-import-again"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppProgram}"; Tasks: desktopicon

[Registry]
; The game starts in the language of the installer. Uninstalling keeps this, like the player's other settings.
Root: HKCU; Subkey: "{#LanguageKey}"; ValueType: string; ValueName: "{#LanguageValue}"; ValueData: "{language}"; Check: SetsLanguage

[Run]
; The browser's sandboxed processes must be able to read their files. The build grants this to its
; own output folder only. The identifier stands for all restricted application packages.
Filename: "{sys}\icacls.exe"; Parameters: """{app}\runtime"" /grant *S-1-15-2-2:(OI)(CI)(RX)"; Flags: runhidden
Filename: "{app}\{#AppProgram}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent

[Code]
var
  KeepsLanguage: Boolean;

{ An update suggests the language of the previous installation. If the player leaves it, a language that
  was selected in the game since then stays. }
function InitializeSetup: Boolean;
var
  Previous: String;
begin
  KeepsLanguage := RegValueExists(HKCU, '{#LanguageKey}', '{#LanguageValue}') and
    RegQueryStringValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{#AppIdentifier}_is1',
      'Inno Setup: Language', Previous) and (Previous = ActiveLanguage);
  Result := True;
end;

function SetsLanguage: Boolean;
begin
  Result := not KeepsLanguage;
end;

{ An update in another language names the shortcuts differently. The old ones go last, so that they stay
  when the player cancels the update. }
procedure CurStepChanged(CurStep: TSetupStep);
var
  Folder: String;
  Entry: TFindRec;
begin
  Folder := ExpandConstant('{autoprograms}\{#AppName}\');
  if (CurStep = ssPostInstall) and FindFirst(Folder + '*.lnk', Entry) then begin
    try
      repeat
        if (Entry.Name <> '{#AppName}.lnk') and (Entry.Name <> CustomMessage('CseImportAgain') + '.lnk') then
          DeleteFile(Folder + Entry.Name);
      until not FindNext(Entry);
    finally
      FindClose(Entry);
    end;
  end;
end;

function HoldsThisApp(Folder: String): Boolean;
begin
  Result := FileExists(AddBackslash(Folder) + 'files.txt') and FileExists(AddBackslash(Folder) + '{#AppProgram}');
end;

function IsEmptyFolder(Folder: String): Boolean;
var
  Entry: TFindRec;
begin
  Result := True;
  if FindFirst(AddBackslash(Folder) + '*', Entry) then begin
    try
      repeat
        if (Entry.Name <> '.') and (Entry.Name <> '..') then
          Result := False;
      until not Result or not FindNext(Entry);
    finally
      FindClose(Entry);
    end;
  end;
end;

function IsSpecialToGame(Value: Integer): Boolean;
begin
  Result := ((Value >= Ord('A')) and (Value <= Ord('Z'))) or (Value = Ord('\')) or (Value = Ord('/'));
end;

{ The game makes paths lowercase and looks for separators byte by byte, so no other letter may contain
  such a byte. src/common/windows_path_text.h has the same check. }
function InCodePage(Text: String): Boolean;
var
  Converted: AnsiString;
  Index: Integer;
  Balance: Integer;
begin
  Converted := Text;
  Balance := 0;
  for Index := 1 to Length(Text) do
    if IsSpecialToGame(Ord(Text[Index])) then
      Balance := Balance + 1;
  for Index := 1 to Length(Converted) do
    if IsSpecialToGame(Ord(Converted[Index])) then
      Balance := Balance - 1;
  Result := (String(Converted) = Text) and (Balance = 0);
end;

{ The game opens files through the ANSI functions of Windows. A folder whose name has other letters
  works by its short name, which Windows creates for the system drive but not always for others. }
function IsUsableByGame(Folder: String): Boolean;
var
  Existing: String;
begin
  Existing := Folder;
  while not DirExists(Existing) and (ExtractFileDir(Existing) <> Existing) do
    Existing := ExtractFileDir(Existing);
  Result := InCodePage(Copy(Folder, Length(Existing) + 1, Length(Folder))) and InCodePage(GetShortName(Existing));
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Problem: String;
begin
  Problem := '';
  if CurPageID = wpSelectDir then begin
    { Updates and the uninstaller delete what is in the folder. }
    if not IsEmptyFolder(WizardDirValue) and not HoldsThisApp(WizardDirValue) then
      Problem := CustomMessage('CseFolderNotEmpty')
    else if not IsUsableByGame(WizardDirValue) then
      Problem := CustomMessage('CseFolderUnusable');
  end;
  Result := Problem = '';
  if not Result then
    SuppressibleMsgBox(Problem, mbError, MB_OK, IDOK);
end;

{ Windows lets nobody write to a program or module that is running. }
function IsInUse(Name: String): Boolean;
var
  Stream: TFileStream;
begin
  Result := False;
  if FileExists(Name) then begin
    try
      Stream := TFileStream.Create(Name, fmOpenReadWrite);
      Stream.Free;
    except
      Result := True;
    end;
  end;
end;

function IsGameRunning: Boolean;
begin
  Result := IsInUse(ExpandConstant('{app}\{#AppProgram}')) or IsInUse(ExpandConstant('{app}\runtime\hw.dll'));
end;

function InitializeUninstall: Boolean;
begin
  Result := True;
  while Result and IsGameRunning do
    Result := SuppressibleMsgBox(CustomMessage('CseCloseGame'), mbError, MB_RETRYCANCEL, IDCANCEL) = IDRETRY;
end;

{ The import writes these, so the uninstaller does not know them. They go first, because it removes
  only empty folders. The player's settings stay. }
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Folder: String;
begin
  if CurUninstallStep = usUninstall then begin
    Folder := ExpandConstant('{app}\');
    if FileExists(Folder + 'GameData\receipt.txt') then
      DelTree(Folder + 'GameData', True, True, True);
    { Left by an import that was interrupted. }
    DelTree(Folder + 'GameData.importing-*', False, True, True);
    DelTree(Folder + 'GameData.previous-*', False, True, True);
    DeleteFile(Folder + 'GameData.lock');
  end;
end;
