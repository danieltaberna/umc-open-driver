; Setup exe for the UMC22 Open Driver. Built by installer\build-release.ps1, which passes Stage and Version.
#ifndef Stage
  #error Run installer\build-release.ps1
#endif

[Setup]
AppId={{5B0E7C0B-6C0D-4C39-9E0D-6E1B3D0F2A71}
AppName=UMC22 Open Driver
AppVersion={#Version}
AppPublisher=UMC22 Open Driver
AppPublisherURL=https://github.com/danieltaberna/umc-open-driver
DefaultDirName={autopf}\UMC22 Open Driver
DisableProgramGroupPage=yes
DisableDirPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0.19041
LicenseFile={#Stage}\LICENSE
SetupIconFile={#Stage}\umc22.ico
UninstallDisplayIcon={app}\umc22.ico
OutputBaseFilename=UMC22-Open-Driver-Setup-{#Version}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern

[Files]
Source: "{#Stage}\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion

[Icons]
Name: "{autoprograms}\UMC22 Control"; Filename: "{app}\bin\panel\Umc22Panel.exe"

[Run]
; Through Explorer: with "Run as administrator" the original user is elevated too, and so would be the panel
; and the service it starts.
Filename: "{win}\explorer.exe"; Parameters: """{app}\bin\panel\Umc22Panel.exe"""; Description: "Open the control panel"; Flags: runasoriginaluser nowait postinstall skipifsilent

[UninstallDelete]
Type: files; Name: "{app}\driver\umc22_winusb.cat"
Type: files; Name: "{app}\driver\umc22_driver.cer"
Type: files; Name: "{app}\driver\signed-inf.sha256"
Type: files; Name: "{app}\*.log"

[Code]
const
  WM_CLOSE = $0010;

{ Ask the service to exit instead of killing it: on exit it saves settings and unmutes the PC's speakers. }
procedure StopService;
var
  Wnd: HWND;
  I, Code: Integer;
begin
  { The panel first: while open, it starts the service again. }
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM Umc22Panel.exe', '', SW_HIDE, ewWaitUntilTerminated, Code);
  Wnd := FindWindowByClassName('umc22svc');
  if Wnd <> 0 then begin
    PostMessage(Wnd, WM_CLOSE, 0, 0);
    I := 0;
    while (I < 50) and (FindWindowByClassName('umc22svc') <> 0) do begin
      Sleep(100);
      I := I + 1;
    end;
    Sleep(1500);
  end;
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM umc22svc.exe', '', SW_HIDE, ewWaitUntilTerminated, Code);
end;

{ The script's exit code, or -1 if it could not be started. }
function RunScript(const Name, Args, Log: String): Integer;
begin
  if not Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
    '-NoProfile -ExecutionPolicy Bypass -File "' + ExpandConstant('{app}\installer\') + Name + '" ' + Args +
    ' -Log "' + Log + '"', '', SW_HIDE, ewWaitUntilTerminated, Result) then
    Result := -1;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  StopService;
  Result := '';
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Log, Svc: String;
  Code, Setup: Integer;
begin
  if CurStep <> ssPostInstall then Exit;
  WizardForm.StatusLabel.Caption := 'Setting up the UMC22 driver...';
  Log := ExpandConstant('{app}\install.log');
  Setup := RunScript('install.ps1', '-NoAutostart', Log);
  if (Setup <> 0) and (Setup <> 10) then
    SuppressibleMsgBox('The files were installed, but setting up the UMC22 driver failed.' #13#10#13#10 'Details: ' + Log,
      mbError, MB_OK, IDOK);
  { Only now: a running service holds the UMC22 open, and Windows then needs a restart to change its driver
    ([Run] entries start before this step). Through Explorer, so it is never elevated, even when setup was
    started with "Run as administrator": normal DAWs can't reach an elevated service. }
  Svc := ExpandConstant('{app}\bin\umc22svc.exe');
  ExecAsOriginalUser(ExpandConstant('{sys}\reg.exe'),
    'add HKCU\Software\Microsoft\Windows\CurrentVersion\Run /v umc22svc /t REG_SZ /d "\"' + Svc + '\"" /f',
    '', SW_HIDE, ewWaitUntilTerminated, Code);
  ExecAsOriginalUser(ExpandConstant('{win}\explorer.exe'), '"' + Svc + '"', '', SW_SHOWNORMAL, ewNoWait, Code);
  if Setup = 10 then
    SuppressibleMsgBox('Almost done: unplug the UMC22 and plug it back in, then click OK.', mbInformation, MB_OK, IDOK);
end;

function InitializeSetup: Boolean;
begin
  Result := True;
  if RegKeyExists(HKLM64, 'SYSTEM\CurrentControlSet\Enum\USB\VID_08BB&PID_2902') then Exit;
  Result := SuppressibleMsgBox('No UMC22 has been connected to this PC yet.' #13#10#13#10
    'It is best to plug it in before you continue. Continue anyway?', mbConfirmation, MB_YESNO, IDYES) = IDYES;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Log: String;
begin
  if CurUninstallStep <> usUninstall then Exit;
  StopService;
  Log := ExpandConstant('{%TEMP}\umc22-uninstall.log');
  if RunScript('uninstall.ps1', '', Log) <> 0 then
    SuppressibleMsgBox('Returning the UMC22 to the Windows driver failed.' #13#10#13#10 'Details: ' + Log, mbError, MB_OK, IDOK);
end;
