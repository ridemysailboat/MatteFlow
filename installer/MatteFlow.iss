; MatteFlow installer (Inno Setup 6). Build it with build_installer.bat, not by hand:
; that script first builds the plugin for every supported NVIDIA GPU and the browser app.
;
; What the installer does on the other computer:
;   * installs C:\Program Files\Common Files\OFX\Plugins\MatteFlow.ofx.bundle (where Resolve looks)
;   * asks you to close DaVinci Resolve (and the matte browser) first
;   * adds "MatteFlow Matte Browser" to the Start menu, and an uninstaller to Apps & Features
;   * warns if the Microsoft Edge WebView2 runtime (needed by the browser window) is missing
; Uninstalling removes the plugin only. Each user's matte library (Documents\MatteFlow) is left alone.

#ifndef MyAppVersion
  #define MyAppVersion "1.0.0"
#endif
#define MyAppName "MatteFlow"
#define BundleDir "{commoncf64}\OFX\Plugins\MatteFlow.ofx.bundle"
#define BinDir BundleDir + "\Contents\Win64"
#define BrowserExe BinDir + "\MatteFlowBrowser\MatteFlowBrowser.exe"

[Setup]
AppId={{51A1BDAD-FC3C-45E5-AA67-2DD4FD78FDBF}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher=MatteFlow
VersionInfoVersion={#MyAppVersion}
VersionInfoDescription=MatteFlow for DaVinci Resolve installer
UninstallDisplayName=MatteFlow for DaVinci Resolve
UninstallDisplayIcon={#BrowserExe}
; Resolve only looks in the OFX plugins folder, so the location isn't a choice.
DefaultDirName={#BundleDir}
DisableDirPage=yes
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
OutputDir=..\dist
OutputBaseFilename=MatteFlow-Setup-{#MyAppVersion}
CloseApplications=no

[Messages]
WelcomeLabel2=This will install [name/ver] on your computer.%n%nMatteFlow adds luma wipe and animated matte transitions to DaVinci Resolve (Effects > Open FX > Transitions), plus a matte browser to preview and add mattes.%n%nPlease close DaVinci Resolve before continuing.

[Tasks]
Name: desktopicon; Description: "Create a desktop shortcut for the MatteFlow Matte Browser"; Flags: unchecked

[InstallDelete]
; Clear out the previous browser app so no files from an older version are left mixed in.
Type: filesandordirs; Name: "{#BinDir}\MatteFlowBrowser"

[Files]
Source: "..\build\Release\MatteFlow.ofx"; DestDir: "{#BinDir}"; Flags: ignoreversion
Source: "..\browser\dist\MatteFlowBrowser\*"; DestDir: "{#BinDir}\MatteFlowBrowser"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\MatteFlow Matte Browser"; Filename: "{#BrowserExe}"; Comment: "Preview and add mattes to your MatteFlow library"
Name: "{autodesktop}\MatteFlow Matte Browser"; Filename: "{#BrowserExe}"; Tasks: desktopicon

[Run]
; runasoriginaluser: the browser sets up the matte library in the signed-in user's Documents, not the admin's.
Filename: "{#BrowserExe}"; Description: "Open the MatteFlow Matte Browser (sets up your matte library)"; Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallDelete]
Type: filesandordirs; Name: "{app}"

[Code]
function IsRunning(const ExeName: String): Boolean;
var
  ResultCode: Integer;
begin
  { find exits 0 when tasklist listed the process }
  Result := Exec(ExpandConstant('{cmd}'),
    '/c tasklist /fi "imagename eq ' + ExeName + '" | find /i "' + ExeName + '" >nul',
    '', SW_HIDE, ewWaitUntilTerminated, ResultCode) and (ResultCode = 0);
end;

{ Resolve keeps the plugin loaded, and the browser keeps its own files open. }
function AppsClosed(const Action: String): Boolean;
var
  Names: String;
begin
  while True do
  begin
    Names := '';
    if IsRunning('Resolve.exe') then Names := Names + '    DaVinci Resolve' + #13#10;
    if IsRunning('MatteFlowBrowser.exe') then Names := Names + '    MatteFlow Matte Browser' + #13#10;
    if Names = '' then
    begin
      Result := True;
      Exit;
    end;
    if MsgBox('Please close these before ' + Action + ' MatteFlow:' + #13#10#13#10 + Names + #13#10 +
              'Then click Retry.', mbError, MB_RETRYCANCEL) = IDCANCEL then
    begin
      Result := False;
      Exit;
    end;
  end;
end;

function InitializeSetup(): Boolean;
begin
  Result := AppsClosed('installing');
end;

function InitializeUninstall(): Boolean;
begin
  Result := AppsClosed('uninstalling');
end;

function HasWebView2(): Boolean;
var
  V: String;
begin
  Result :=
    (RegQueryStringValue(HKLM, 'SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', V) and (V <> '') and (V <> '0.0.0.0')) or
    (RegQueryStringValue(HKLM, 'SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', V) and (V <> '') and (V <> '0.0.0.0')) or
    (RegQueryStringValue(HKCU, 'Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', V) and (V <> '') and (V <> '0.0.0.0'));
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  ErrorCode: Integer;
begin
  if (CurStep = ssPostInstall) and (not WizardSilent()) and (not HasWebView2()) then
    if MsgBox('The MatteFlow Matte Browser needs the Microsoft Edge WebView2 Runtime, which isn''t installed on this computer.' + #13#10#13#10 +
              'The plugin itself works without it, but "Open Matte Browser" won''t until it''s installed.' + #13#10#13#10 +
              'Open Microsoft''s download page now?', mbConfirmation, MB_YESNO) = IDYES then
      ShellExecAsOriginalUser('open', 'https://developer.microsoft.com/microsoft-edge/webview2/', '', '', SW_SHOWNORMAL, ewNoWait, ErrorCode);
end;
