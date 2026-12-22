; Windows installer for fdl (Inno Setup 6.2+). Built by packaging/windows/build.ps1:
;   iscc /DAppVersion=1.2.3 /DStageDir=<folder with bin\ and extension\> /DOutDir=<folder> fdl.iss
;
; Per-user (no administrator rights): installs to %LOCALAPPDATA%\Programs\fdl, so the in-app
; updater can run this same file silently later without a UAC prompt. It
;   * copies fdl, Qt and the extension,
;   * registers the native-messaging host for Chrome, Edge, Brave, Chromium, Vivaldi and Firefox
;     (HKCU; removed again by the uninstaller),
;   * downloads yt-dlp and ffmpeg (checked against the checksums their publishers list) into
;     {app}\tools when they are not installed yet: fdl looks there as well as on PATH,
;   * asks the browsers to install the extension from their store when packaging\extension-stores.txt
;     names it, and puts the signed Firefox add-on into every Firefox profile,
;   * opens a short "add the extension to your browser" page at the end.
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef StageDir
  #define StageDir "stage"
#endif
#ifndef OutDir
  #define OutDir "out"
#endif

[Setup]
AppId={{6F1F4B6E-6F0B-4C57-9C3B-5A4E7E2B7D11}
AppName=fdl
AppVersion={#AppVersion}
AppPublisher=fdl
AppPublisherURL=https://github.com/MPiras55/fdl
DefaultDirName={localappdata}\Programs\fdl
DefaultGroupName=fdl
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutDir}
OutputBaseFilename=fdl-{#AppVersion}-windows-x64-setup
Compression=lzma2/ultra
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\fdl-gui.exe
CloseApplications=yes
RestartApplications=yes
CloseApplicationsFilter=*.exe
MinVersion=10.0.17763

[Tasks]
Name: "deps"; Description: "Download yt-dlp and ffmpeg (needed to download videos from web pages)"; GroupDescription: "Components:"; Flags: checkedonce
Name: "startup"; Description: "Start fdl when I sign in to Windows"; GroupDescription: "Options:"; Flags: unchecked

[Files]
Source: "{#StageDir}\bin\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#StageDir}\extension\*"; DestDir: "{app}\extension"; Flags: ignoreversion recursesubdirs createallsubdirs skipifsourcedoesntexist
Source: "{#StageDir}\com.fdl.host.chrome.json.in"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\com.fdl.host.firefox.json.in"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\extension-stores.txt"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist
Source: "{#StageDir}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist
Source: "{#StageDir}\VERSION"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist

[Icons]
Name: "{group}\fdl"; Filename: "{app}\fdl-gui.exe"
Name: "{group}\Add the extension to a browser"; Filename: "{app}\extension\INSTALL.html"; Check: FileExists(ExpandConstant('{app}\extension\INSTALL.html'))
Name: "{group}\Uninstall fdl"; Filename: "{uninstallexe}"

[Registry]
; Where each browser looks for the host manifest. {app}\host-chrome.json / host-firefox.json are written in [Code].
Root: HKCU; Subkey: "Software\Google\Chrome\NativeMessagingHosts\com.fdl.host"; ValueType: string; ValueData: "{app}\host-chrome.json"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Chromium\NativeMessagingHosts\com.fdl.host"; ValueType: string; ValueData: "{app}\host-chrome.json"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Microsoft\Edge\NativeMessagingHosts\com.fdl.host"; ValueType: string; ValueData: "{app}\host-chrome.json"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\BraveSoftware\Brave-Browser\NativeMessagingHosts\com.fdl.host"; ValueType: string; ValueData: "{app}\host-chrome.json"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Vivaldi\NativeMessagingHosts\com.fdl.host"; ValueType: string; ValueData: "{app}\host-chrome.json"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Mozilla\NativeMessagingHosts\com.fdl.host"; ValueType: string; ValueData: "{app}\host-firefox.json"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "fdl"; ValueData: """{app}\fdl-gui.exe"" --tray"; Flags: uninsdeletevalue; Tasks: startup
; magnet: links and .torrent files open in fdl
Root: HKCU; Subkey: "Software\Classes\magnet"; ValueType: string; ValueData: "URL:magnet"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\magnet"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""
Root: HKCU; Subkey: "Software\Classes\magnet\shell\open\command"; ValueType: string; ValueData: """{app}\fdl-gui.exe"" ""%1"""

[Run]
; After a silent update (the in-app updater) fdl comes back by itself, in the tray.
Filename: "{app}\fdl-gui.exe"; Parameters: "--tray"; Flags: nowait; Check: WizardSilent
Filename: "{app}\fdl-gui.exe"; Description: "Start fdl"; Flags: nowait postinstall skipifsilent
Filename: "{app}\extension\INSTALL.html"; Description: "Show how to add the extension to my browser"; Flags: shellexec nowait postinstall skipifsilent; Check: FileExists(ExpandConstant('{app}\extension\INSTALL.html'))

[UninstallDelete]
Type: filesandordirs; Name: "{app}\tools"
Type: files; Name: "{app}\host-chrome.json"
Type: files; Name: "{app}\host-firefox.json"

[Code]
const
  YtDlpBase = 'https://github.com/yt-dlp/yt-dlp/releases/latest/download/';
  FfmpegUrl = 'https://www.gyan.dev/ffmpeg/builds/ffmpeg-release-essentials.zip';

// ---- small helpers ------------------------------------------------------------------------

function ToolPresent(const ExeName: string): Boolean;
begin
  Result := FileExists(ExpandConstant('{app}\tools\') + ExeName) or (FileSearch(ExeName, GetEnv('PATH')) <> '');
end;

// The hex checksum listed for FileName in a "<hash> *<name>" file (sha256sum format), or ''.
function ChecksumFrom(const SumsFile, FileName: string): string;
var
  Lines: TArrayOfString;
  I: Integer;
  Line, Name: string;
begin
  Result := '';
  if not LoadStringsFromFile(SumsFile, Lines) then Exit;
  for I := 0 to GetArrayLength(Lines) - 1 do begin
    Line := Trim(Lines[I]);
    if (Length(Line) < 67) or (Line[65] <> ' ') then Continue;
    Name := Trim(Copy(Line, 66, Length(Line)));
    if (Length(Name) > 0) and (Name[1] = '*') then Delete(Name, 1, 1);
    if Name = FileName then begin
      Result := Lowercase(Copy(Line, 1, 64));
      Exit;
    end;
  end;
end;

// A download that may fail: the tools are optional, so the installation goes on without them.
function TryDownload(const Url, FileName, Sha256: string): Boolean;
begin
  try
    DownloadTemporaryFile(Url, FileName, Sha256, nil);
    Result := True;
  except
    Log('download failed: ' + Url + ': ' + GetExceptionMessage);
    Result := False;
  end;
end;

procedure FetchTools;
var
  Want, Zip, Tools, Tmp: string;
  Sums: AnsiString;  // what LoadStringFromFile fills
  Find: TFindRec;
  Code: Integer;
begin
  Tools := ExpandConstant('{app}\tools');
  ForceDirectories(Tools);
  Tmp := ExpandConstant('{tmp}');

  if not ToolPresent('yt-dlp.exe') then begin
    if TryDownload(YtDlpBase + 'SHA2-256SUMS', 'ytdlp-sums.txt', '') then begin
      Want := ChecksumFrom(Tmp + '\ytdlp-sums.txt', 'yt-dlp.exe');
      if (Want <> '') and TryDownload(YtDlpBase + 'yt-dlp.exe', 'yt-dlp.exe', Want) then
        CopyFile(Tmp + '\yt-dlp.exe', Tools + '\yt-dlp.exe', False)
      else Log('yt-dlp: no checksum or download failed');
    end;
  end;

  if not ToolPresent('ffmpeg.exe') then begin
    // The publisher's checksum file is a single hash, not a list.
    if TryDownload(FfmpegUrl + '.sha256', 'ffmpeg.sha256', '') then begin
      LoadStringFromFile(Tmp + '\ffmpeg.sha256', Sums);
      Want := Lowercase(Copy(Trim(String(Sums)), 1, 64));
      Zip := 'ffmpeg.zip';
      if (Length(Want) = 64) and TryDownload(FfmpegUrl, Zip, Want) then begin
        // tar.exe ships with Windows 10 (1803) and later and reads zip files.
        if Exec(ExpandConstant('{sys}\tar.exe'), '-xf "' + Tmp + '\' + Zip + '" -C "' + Tmp + '"', '', SW_HIDE, ewWaitUntilTerminated, Code) and (Code = 0) then begin
          // The zip holds one folder named after the version: ffmpeg-<version>-essentials_build\bin
          if FindFirst(Tmp + '\ffmpeg-*', Find) then begin
            try
              repeat
                if FileExists(Tmp + '\' + Find.Name + '\bin\ffmpeg.exe') then begin
                  CopyFile(Tmp + '\' + Find.Name + '\bin\ffmpeg.exe', Tools + '\ffmpeg.exe', False);
                  CopyFile(Tmp + '\' + Find.Name + '\bin\ffprobe.exe', Tools + '\ffprobe.exe', False);
                end;
              until not FindNext(Find);
            finally
              FindClose(Find);
            end;
          end;
          if not FileExists(Tools + '\ffmpeg.exe') then Log('ffmpeg: missing from its zip');
        end else Log('ffmpeg: could not unpack');
      end else Log('ffmpeg: no checksum or download failed');
    end;
  end;
end;

// ---- native-messaging manifests ---------------------------------------------------------

function Escaped(const Path: string): string;
begin
  Result := Path;
  StringChangeEx(Result, '\', '\\', True);
end;

// ids from packaging\extension-stores.txt, as `, "chrome-extension://<id>/"`
function StoreOrigins: string;
var
  Lines: TArrayOfString;
  I, P: Integer;
  Line, Kind, Id: string;
begin
  Result := '';
  if not LoadStringsFromFile(ExpandConstant('{app}\extension-stores.txt'), Lines) then Exit;
  for I := 0 to GetArrayLength(Lines) - 1 do begin
    Line := Trim(Lines[I]);
    if (Line = '') or (Line[1] = '#') then Continue;
    P := Pos(' ', Line);
    if P = 0 then Continue;
    Kind := Copy(Line, 1, P - 1);
    Id := Trim(Copy(Line, P + 1, Length(Line)));
    if ((Kind = 'chrome') or (Kind = 'edge')) and (Length(Id) = 32) then
      Result := Result + ', "chrome-extension://' + Id + '/"';
  end;
end;

procedure WriteHostManifest(const Template, Target: string);
var
  Text: AnsiString;
  S: string;
begin
  if not LoadStringFromFile(ExpandConstant('{app}\') + Template, Text) then begin
    Log('missing ' + Template);
    Exit;
  end;
  S := String(Text);
  StringChangeEx(S, '@HOST_PATH@', Escaped(ExpandConstant('{app}\fdl-host.exe')), True);
  StringChangeEx(S, '@EXTRA_ORIGINS@', StoreOrigins, True);
  SaveStringToFile(ExpandConstant('{app}\') + Target, AnsiString(S), False);
end;

// ---- the extension ----------------------------------------------------------------------

// Tell a Chromium browser to install the extension from its store (it asks the person to enable it).
procedure ChromiumStoreInstall(const BrowserKey, Id, UpdateUrl: string);
begin
  if (Id = '') or not RegKeyExists(HKCU, 'Software\' + BrowserKey) then Exit;
  RegWriteStringValue(HKCU, 'Software\' + BrowserKey + '\Extensions\' + Id, 'update_url', UpdateUrl);
end;

function StoreId(const Wanted: string): string;
var
  Lines: TArrayOfString;
  I, P: Integer;
  Line: string;
begin
  Result := '';
  if not LoadStringsFromFile(ExpandConstant('{app}\extension-stores.txt'), Lines) then Exit;
  for I := 0 to GetArrayLength(Lines) - 1 do begin
    Line := Trim(Lines[I]);
    P := Pos(' ', Line);
    if (P > 0) and (Copy(Line, 1, P - 1) = Wanted) and (Length(Trim(Copy(Line, P + 1, 99))) = 32) then
      Result := Trim(Copy(Line, P + 1, 99));
  end;
end;

// Firefox: the signed add-on (when the release has one) goes into every profile's extensions folder.
procedure InstallFirefoxAddon;
var
  Xpi, Profiles, Dir: string;
  Find: TFindRec;
begin
  Xpi := ExpandConstant('{app}\extension\fdl.xpi');
  Profiles := ExpandConstant('{userappdata}\Mozilla\Firefox\Profiles');
  if not FileExists(Xpi) or not DirExists(Profiles) then Exit;
  if FindFirst(Profiles + '\*', Find) then begin
    try
      repeat
        if ((Find.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0) and (Find.Name <> '.') and (Find.Name <> '..') then begin
          Dir := Profiles + '\' + Find.Name + '\extensions';
          ForceDirectories(Dir);
          CopyFile(Xpi, Dir + '\fdl@fdl.local.xpi', False);
        end;
      until not FindNext(Find);
    finally
      FindClose(Find);
    end;
  end;
end;

// ---- install steps ------------------------------------------------------------------------

// fdl's own programs hold their files open: the daemon and the browser host have no window that
// Windows could ask to close. The updater's daemon is already quitting (it gets a moment to save);
// unfinished downloads resume from disk, and the extension reconnects to the new host by itself.
procedure StopFdl;
var
  Code: Integer;
begin
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM fdl-gui.exe /IM fdl-host.exe /IM fdl-daemon.exe', '', SW_HIDE, ewWaitUntilTerminated, Code);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';   // (downloads happen after the files are in place: see CurStepChanged)
  if WizardSilent then Sleep(3000);
  StopFdl;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then StopFdl;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then begin
    WriteHostManifest('com.fdl.host.chrome.json.in', 'host-chrome.json');
    WriteHostManifest('com.fdl.host.firefox.json.in', 'host-firefox.json');
    ChromiumStoreInstall('Google\Chrome', StoreId('chrome'), 'https://clients2.google.com/service/update2/crx');
    ChromiumStoreInstall('BraveSoftware\Brave-Browser', StoreId('chrome'), 'https://clients2.google.com/service/update2/crx');
    ChromiumStoreInstall('Microsoft\Edge', StoreId('edge'), 'https://edge.microsoft.com/extensionwebstorebase/v1/crx');
    InstallFirefoxAddon;
    if WizardIsTaskSelected('deps') or WizardSilent then FetchTools;
  end;
end;
