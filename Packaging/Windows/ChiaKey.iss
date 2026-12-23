; The Windows installer. Built by .github/workflows/release-windows.yml; locally:
;   ISCC /DVersion=0.1.0 /DX64Dir=<x64 Release> /DX86Dir=<x86 Release> /DIconFile=<app.ico>
;        [/DArm64Dir=<ARM64 Release>] /DOutputDir=<dir> Packaging\Windows\ChiaKey.iss
; Without Arm64Dir the installer refuses ARM64 Windows.

#ifndef Version
  #error Version is required, e.g. /DVersion=0.1.0
#endif
#ifndef NumericVersion
  #define NumericVersion Version
#endif
#ifndef OutputDir
  #define OutputDir "."
#endif

[Setup]
; never change: it is how an upgrade finds the installed copy
AppId={{AF41550D-9D4A-47FF-9D69-C9248A374258}
AppName=千秋輸入法
AppVersion={#Version}
AppVerName=千秋輸入法 {#Version}
AppPublisher=Chiaki.C
AppPublisherURL=https://chiaki.ch/works/chiakey
AppSupportURL=https://github.com/chiakich/ChiaKey/issues
AppUpdatesURL=https://github.com/chiakich/ChiaKey/releases
VersionInfoVersion={#NumericVersion}
VersionInfoTextVersion={#Version}
VersionInfoProductName=ChiaKey
VersionInfoProductVersion={#NumericVersion}
VersionInfoProductTextVersion={#Version}
VersionInfoCompany=ChiaKey
VersionInfoDescription=ChiaKey installer
DefaultDirName={autopf}\ChiaKey
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=admin
; 64-bit Windows gets both DLLs, so 32-bit apps can type too. ARM64 Windows gets an ARM64
; one for native apps as well, and runs the x64 programs; it needs Windows 11 to run them.
#ifdef Arm64Dir
ArchitecturesAllowed=x64os x86os arm64
ArchitecturesInstallIn64BitMode=x64os arm64
#else
ArchitecturesAllowed=x64os x86os
ArchitecturesInstallIn64BitMode=x64os
#endif
MinVersion=10.0
; every app that types has the DLL loaded; a new version goes into its own folder instead
CloseApplications=no
RestartApplications=no
LicenseFile=..\..\LICENSE
SetupIconFile={#IconFile}
UninstallDisplayIcon={app}\{#Version}\ChiaKeySettings.exe
UninstallDisplayName=千秋輸入法 {#Version}
WizardStyle=modern
OutputDir={#OutputDir}
OutputBaseFilename=ChiaKey-Windows-{#Version}-Setup
Compression=lzma2/max
SolidCompression=yes

[Languages]
Name: "zh_TW"; MessagesFile: "ChineseTraditional.isl"
Name: "en"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
zh_TW.InstallingLexicon=正在安裝詞庫…
en.InstallingLexicon=Installing the lexicon…
zh_TW.NeedsWindows11OnArm=ARM 電腦需要 Windows 11 才能安裝千秋輸入法。
en.NeedsWindows11OnArm=ChiaKey needs Windows 11 on ARM computers.

[Messages]
zh_TW.FinishedLabel=千秋輸入法已經安裝完成。%n%n已開啟的程式會在輸入閒置時自動載入新版，不必切換輸入法。組字、候選字與符號窗操作中會延後，直到操作完成。首次從不支援自動重新載入的舊版升級，仍需重開程式一次。如果輸入法清單裡沒有千秋輸入法，請到 Windows 設定的「時間與語言 > 語言與地區」加入「中文 (繁體，台灣)」。
en.FinishedLabel=ChiaKey has been installed.%n%nOpen apps automatically load the update when input is idle, without switching input methods. Reloading waits for composition, candidate selection and symbol input to finish. The first upgrade from a version without automatic reload support still requires restarting apps once. If ChiaKey is not in the input method list, add "Chinese (Traditional, Taiwan)" under Settings > Time & language > Language & region.

[Files]
; the 32-bit DLL registers first, so the profile's icon ends up pointing at the 64-bit one
Source: "{#X86Dir}\ChiaKeyTsf.dll"; DestDir: "{app}\{#Version}\x86"; Flags: ignoreversion regserver 32bit uninsrestartdelete; Check: Is64BitInstallMode
Source: "{#X64Dir}\ChiaKeyTsf.dll"; DestDir: "{app}\{#Version}"; Flags: ignoreversion regserver 64bit uninsrestartdelete; Check: Is64BitInstallMode and not IsArm64
Source: "{#X86Dir}\ChiaKeyTsf.dll"; DestDir: "{app}\{#Version}"; Flags: ignoreversion regserver 32bit uninsrestartdelete; Check: not Is64BitInstallMode
#ifdef Arm64Dir
; ChiaKeyTsf.dll is the ARM64X forwarder: x64 apps reach the x64 build through it, native ones
; the ARM64 build. It registers itself, after the two it forwards to are in place.
Source: "{#X64Dir}\ChiaKeyTsf.dll"; DestDir: "{app}\{#Version}"; DestName: "ChiaKeyTsfX64.dll"; Flags: ignoreversion uninsrestartdelete; Check: IsArm64
Source: "{#Arm64Dir}\ChiaKeyTsfArm64.dll"; DestDir: "{app}\{#Version}"; Flags: ignoreversion uninsrestartdelete; Check: IsArm64
Source: "{#Arm64Dir}\ChiaKeyTsf.dll"; DestDir: "{app}\{#Version}"; Flags: ignoreversion regserver 64bit uninsrestartdelete; Check: IsArm64
#endif
Source: "{#X64Dir}\ChiaKeySettings.exe"; DestDir: "{app}\{#Version}"; Flags: ignoreversion uninsrestartdelete; Check: Is64BitInstallMode
Source: "{#X86Dir}\ChiaKeySettings.exe"; DestDir: "{app}\{#Version}"; Flags: ignoreversion uninsrestartdelete; Check: not Is64BitInstallMode
Source: "{#X64Dir}\Microsoft.Web.WebView2.Core.dll"; DestDir: "{app}\{#Version}"; Flags: ignoreversion uninsrestartdelete; Check: Is64BitInstallMode
Source: "{#X64Dir}\Microsoft.Web.WebView2.WinForms.dll"; DestDir: "{app}\{#Version}"; Flags: ignoreversion uninsrestartdelete; Check: Is64BitInstallMode
Source: "{#X64Dir}\WebView2Loader.dll"; DestDir: "{app}\{#Version}"; Flags: ignoreversion uninsrestartdelete; Check: Is64BitInstallMode
Source: "{#X86Dir}\Microsoft.Web.WebView2.Core.dll"; DestDir: "{app}\{#Version}"; Flags: ignoreversion uninsrestartdelete; Check: not Is64BitInstallMode
Source: "{#X86Dir}\Microsoft.Web.WebView2.WinForms.dll"; DestDir: "{app}\{#Version}"; Flags: ignoreversion uninsrestartdelete; Check: not Is64BitInstallMode
Source: "{#X86Dir}\WebView2Loader.dll"; DestDir: "{app}\{#Version}"; Flags: ignoreversion uninsrestartdelete; Check: not Is64BitInstallMode
Source: "{#X64Dir}\ChiaKeyStateHost.exe"; DestDir: "{app}\{#Version}"; Flags: ignoreversion uninsrestartdelete; Check: Is64BitInstallMode
Source: "{#X86Dir}\ChiaKeyStateHost.exe"; DestDir: "{app}\{#Version}"; Flags: ignoreversion uninsrestartdelete; Check: not Is64BitInstallMode
Source: "{#X64Dir}\LexiconPackageTool.exe"; DestDir: "{app}\{#Version}"; Flags: ignoreversion uninsrestartdelete; Check: Is64BitInstallMode
Source: "{#X86Dir}\LexiconPackageTool.exe"; DestDir: "{app}\{#Version}"; Flags: ignoreversion uninsrestartdelete; Check: not Is64BitInstallMode
; the pinned V2 package (Packaging/LexiconV2), installed per user; the only lexicon shipped
#if FileExists(AddBackslash(X64Dir) + "LexiconV2\manifest.json")
Source: "{#X64Dir}\LexiconV2\*"; DestDir: "{app}\{#Version}\LexiconV2"; Flags: ignoreversion uninsrestartdelete
#else
  #error LexiconV2\manifest.json is missing next to the x64 build: the installer ships no other lexicon
#endif
; what Ctrl+/ composes characters from; without it the key only beeps
#if FileExists(AddBackslash(X64Dir) + "ComponentCompositions.db")
Source: "{#X64Dir}\ComponentCompositions.db"; DestDir: "{app}\{#Version}"; Flags: ignoreversion uninsrestartdelete
#else
  #error ComponentCompositions.db is missing next to the x64 build: run Scripts\build-component-compositions.py
#endif
Source: "{#X64Dir}\WebView2-LICENSE.txt"; DestDir: "{app}\{#Version}"; Flags: ignoreversion
Source: "{#X64Dir}\phrase-editor.ico"; DestDir: "{app}\{#Version}"; Flags: ignoreversion
Source: "..\..\LICENSE"; DestDir: "{app}\{#Version}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "..\..\ChiaKey-Source\ModulePackages\OVOFHanConvert\OpenCC\LICENSE"; DestDir: "{app}\{#Version}"; DestName: "OpenCC-LICENSE.txt"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\千秋輸入法\千秋輸入法設定"; Filename: "{app}\{#Version}\ChiaKeySettings.exe"; AppUserModelID: "ChiaKey.Settings"
Name: "{autoprograms}\千秋輸入法\千秋輸入法詞彙編輯器"; Filename: "{app}\{#Version}\ChiaKeySettings.exe"; Parameters: "/phrases"; IconFilename: "{app}\{#Version}\phrase-editor.ico"; AppUserModelID: "ChiaKey.PhraseEditor"

Name: "{autoprograms}\千秋輸入法\千秋輸入法字典"; Filename: "{app}\{#Version}\ChiaKeySettings.exe"; Parameters: "/dictionary"; AppUserModelID: "ChiaKey.Dictionary"

[Run]
; Install the bundled lexicon package, then preserve update preferences and refresh the per-user
; startup path after an upgrade, and put ChiaKey in the user's input list once. The helper must run as the original desktop user, never with the
; installer's elevated token. It is waited for: there is no other lexicon until the package is in.
; not the version folder: the helper it starts would hold it as its working folder
Filename: "{app}\{#Version}\ChiaKeySettings.exe"; Parameters: "/update-register"; WorkingDir: "{sys}"; StatusMsg: "{cm:InstallingLexicon}"; Flags: runasoriginaluser waituntilterminated runhidden

[UninstallRun]
Filename: "{app}\{#Version}\ChiaKeyStateHost.exe"; Parameters: "/stop"; Flags: runhidden waituntilterminated skipifdoesntexist
; an input list entry left behind shows in Settings as an unavailable input method; it stays
; only where ChiaKey is its language's last input method, whose removal takes the language too
Filename: "{app}\{#Version}\ChiaKeySettings.exe"; Parameters: "/remove-input-list"; WorkingDir: "{sys}"; RunOnceId: "RemoveInputList"; Flags: runhidden waituntilterminated skipifdoesntexist

[Registry]
; Registry entries run after [Files]. Publish only complete installations, in
; each architecture's view, so an already-running loader can safely switch.
Root: HKLM32; Subkey: "Software\ChiaKey\Tsf"; ValueType: string; ValueName: "BackendPathV1"; ValueData: "{app}\{#Version}\x86\ChiaKeyTsf.dll"; Flags: uninsdeletevalue uninsdeletekeyifempty; Check: Is64BitInstallMode
Root: HKLM64; Subkey: "Software\ChiaKey\Tsf"; ValueType: string; ValueName: "BackendPathV1"; ValueData: "{app}\{#Version}\ChiaKeyTsf.dll"; Flags: uninsdeletevalue uninsdeletekeyifempty; Check: Is64BitInstallMode
Root: HKLM32; Subkey: "Software\ChiaKey\Tsf"; ValueType: string; ValueName: "BackendPathV1"; ValueData: "{app}\{#Version}\ChiaKeyTsf.dll"; Flags: uninsdeletevalue uninsdeletekeyifempty; Check: not Is64BitInstallMode
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueName: "ChiaKeyUpdates"; Flags: uninsdeletevalue
; Every account's login installs the shipped lexicon for that account when it has no usable one;
; the installer's own run above only covers the account that installed.
Root: HKLM; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "ChiaKeyLexicon"; ValueData: """{app}\{#Version}\ChiaKeySettings.exe"" /install-lexicon"; Flags: uninsdeletevalue
; The input method opens settings through this link from sandboxed apps (Start search), which
; cannot start programs themselves. The settings program takes only a page name from it.
Root: HKLM; Subkey: "Software\Classes\chiakey-settings"; ValueType: string; ValueName: ""; ValueData: "URL:ChiaKey Settings"; Flags: uninsdeletekey
Root: HKLM; Subkey: "Software\Classes\chiakey-settings"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\chiakey-settings\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\{#Version}\ChiaKeySettings.exe"",0"
Root: HKLM; Subkey: "Software\Classes\chiakey-settings\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#Version}\ChiaKeySettings.exe"" /link ""%1"""

[UninstallDelete]
Type: dirifempty; Name: "{app}"

[Code]
// Delete children before parents so locked files and their empty directories
// can be removed in that order on reboot. Never follow directory junctions.
procedure RemoveVersionTree(const Path: String);
var
  Found: TFindRec;
  Child: String;
begin
  if FindFirst(Path + '\*', Found) then
  try
    repeat
      if (Found.Name <> '.') and (Found.Name <> '..') then
      begin
        Child := Path + '\' + Found.Name;
        if (Found.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0 then
        begin
          if (Found.Attributes and $400) = 0 then
            RemoveVersionTree(Child)
          else if not RemoveDir(Child) then
          begin
            Log('Scheduling old version directory link for deletion: ' + Child);
            RestartReplace(Child, '');
          end;
        end
        else if not DeleteFile(Child) then
        begin
          Log('Scheduling old version file for deletion: ' + Child);
          RestartReplace(Child, '');
        end;
      end;
    until not FindNext(Found);
  finally
    FindClose(Found);
  end;
  if not RemoveDir(Path) then
    RestartReplace(Path, '');
end;

// A folder that is some process's working folder cannot be renamed, but what is in it can
// be moved out, even running programs. Earlier versions start their update helper and
// update prompt there, and the prompt runs Setup. LICENSE.txt moves last, so a folder that
// keeps anything still has it and the next upgrade retries.
function MoveVersionContents(const OldPath, CleanupPath: String): Boolean;
var
  Found: TFindRec;
  Names: TArrayOfString;
  Count, I: Integer;
  License: Boolean;
begin
  Result := CreateDir(CleanupPath);
  if not Result then Exit;
  Count := 0;
  License := False;
  if FindFirst(OldPath + '\*', Found) then
  try
    repeat
      if CompareText(Found.Name, 'LICENSE.txt') = 0 then
        License := True
      else if (Found.Name <> '.') and (Found.Name <> '..') then
      begin
        SetArrayLength(Names, Count + 1);
        Names[Count] := Found.Name;
        Count := Count + 1;
      end;
    until not FindNext(Found);
  finally
    FindClose(Found);
  end;
  for I := 0 to Count - 1 do
    if not RenameFile(OldPath + '\' + Names[I], CleanupPath + '\' + Names[I]) then
    begin
      Log('Old version file is in use; retry cleanup on next upgrade: ' + OldPath + '\' + Names[I]);
      Result := False;
    end;
  if Result and License then
    Result := RenameFile(OldPath + '\LICENSE.txt', CleanupPath + '\LICENSE.txt');
end;

procedure RemoveOlderVersions();
var
  Found: TFindRec;
  Root, OldPath, CleanupPath: String;
begin
  Root := ExpandConstant('{app}');
  if FindFirst(Root + '\*', Found) then
  try
    repeat
      // only version folders: anything else in there is not ours to remove
      if ((Found.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0) and
         ((Found.Attributes and $400) = 0) and
         (Length(Found.Name) > 0) and
         (((Found.Name[1] >= '0') and (Found.Name[1] <= '9')) or
          (Pos('obsolete-', Found.Name) = 1)) and
         (Found.Name <> '{#Version}') and
         ((Pos('obsolete-', Found.Name) = 1) or
          FileExists(Root + '\' + Found.Name + '\ChiaKeyTsf.dll') or
          FileExists(Root + '\' + Found.Name + '\x86\ChiaKeyTsf.dll') or
          FileExists(Root + '\' + Found.Name + '\LICENSE.txt')) then
      begin
        OldPath := Root + '\' + Found.Name;
        if Pos('obsolete-', Found.Name) = 1 then
          RemoveVersionTree(OldPath)
        else
        begin
          // Pending deletions must not target a version path that a later
          // reinstall could reuse before rebooting.
          CleanupPath := Root + '\obsolete-' + Found.Name + '-' +
            GetDateTimeString('yyyymmddhhnnss', #0, #0);
          if RenameFile(OldPath, CleanupPath) then
            RemoveVersionTree(CleanupPath)
          else
          begin
            if MoveVersionContents(OldPath, CleanupPath) then
            begin
              // Empty now. A process still working in it keeps it until reboot; a reinstall of
              // that version before then fills it again, and a non-empty folder is not deleted.
              if not RemoveDir(OldPath) then
              begin
                Log('Scheduling emptied old version directory for deletion: ' + OldPath);
                RestartReplace(OldPath, '');
              end;
            end
            else
              Log('Old version is still in use; retry cleanup on next upgrade: ' + OldPath);
            if DirExists(CleanupPath) then
              RemoveVersionTree(CleanupPath);
          end;
        end;
      end;
    until not FindNext(Found);
  finally
    FindClose(Found);
  end;
end;

// Reinstalling a version: apps that type have its DLL loaded, which cannot be
// overwritten but can be renamed out of the way and deleted at the next restart.
procedure MoveAsideLoaded(const Path: String);
var
  Aside: String;
begin
  if not FileExists(Path) or DeleteFile(Path) then
    Exit;
  Aside := Path + '.' + GetDateTimeString('yyyymmddhhnnss', #0, #0) + '.old';
  if RenameFile(Path, Aside) then
    RestartReplace(Aside, '');
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Folder: String;
begin
  Folder := ExpandConstant('{app}\{#Version}');
  MoveAsideLoaded(Folder + '\ChiaKeyTsf.dll');
  MoveAsideLoaded(Folder + '\x86\ChiaKeyTsf.dll');
  MoveAsideLoaded(Folder + '\ChiaKeyTsfArm64.dll');
  MoveAsideLoaded(Folder + '\ChiaKeyTsfX64.dll');
  MoveAsideLoaded(Folder + '\ChiaKeySettings.exe');
  // A same-version reinstall would otherwise fail on these while they run (the
  // update helper's tool waits out a random delay of up to an hour), and the
  // rollback then removes the files moved aside above.
  MoveAsideLoaded(Folder + '\LexiconPackageTool.exe');
  MoveAsideLoaded(Folder + '\ChiaKeyStateHost.exe');
  MoveAsideLoaded(Folder + '\Microsoft.Web.WebView2.Core.dll');
  MoveAsideLoaded(Folder + '\Microsoft.Web.WebView2.WinForms.dll');
  MoveAsideLoaded(Folder + '\WebView2Loader.dll');
  Result := '';
end;

#ifdef Arm64Dir
// Windows 10 on ARM cannot run the x64 programs the ARM64 install uses.
function InitializeSetup(): Boolean;
var
  Windows: TWindowsVersion;
begin
  GetWindowsVersionEx(Windows);
  Result := not IsArm64 or (Windows.Build >= 22000);
  if not Result then
    SuppressibleMsgBox(CustomMessage('NeedsWindows11OnArm'), mbCriticalError, MB_OK, IDOK);
end;

#endif
procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
    RemoveOlderVersions();
end;
