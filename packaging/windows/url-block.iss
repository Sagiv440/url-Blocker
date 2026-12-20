; Inno Setup script (6.3 or newer). Build url-block.exe first, then run:
;   iscc packaging\windows\url-block.iss
#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif
#define DataDir "{commonappdata}\url-block"

[Setup]
AppId={{6B0E2B0B-3B7C-4C1E-9A52-7D0B5C1F8E34}
AppName=url-block
AppVersion={#AppVersion}
AppPublisherURL=https://github.com/Sagiv440/url-Blocker
DefaultDirName={autopf}\url-block
; The service runs as SYSTEM, so keep it in a folder only administrators can change
DisableDirPage=yes
DisableProgramGroupPage=yes
DefaultGroupName=url-block
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir=..\..\build
OutputBaseFilename=url-block-setup
UninstallDisplayIcon={app}\url-block.exe
WizardStyle=modern

[Files]
Source: "..\..\build\Release\url-block.exe"; DestDir: "{app}"; Flags: ignoreversion
; Keep the list from an earlier manual setup; otherwise install the default one
Source: "{app}\blocklist.txt"; DestDir: "{#DataDir}"; Flags: external skipifsourcedoesntexist onlyifdoesntexist uninsneveruninstall
Source: "..\..\blocklist.txt"; DestDir: "{#DataDir}"; Flags: onlyifdoesntexist uninsneveruninstall
Source: "..\url-block.conf"; DestDir: "{#DataDir}"; Flags: onlyifdoesntexist uninsneveruninstall

[Icons]
Name: "{group}\Edit blocklist"; Filename: "{app}\url-block.exe"; Parameters: "--edit -b ""{#DataDir}\blocklist.txt"" -c ""{#DataDir}\url-block.conf"""
Name: "{group}\Edit settings"; Filename: "{app}\url-block.exe"; Parameters: "--edit-settings -b ""{#DataDir}\blocklist.txt"" -c ""{#DataDir}\url-block.conf"""
Name: "{group}\Live monitor"; Filename: "{app}\url-block.exe"; Parameters: "--monitor -b ""{#DataDir}\blocklist.txt"" -c ""{#DataDir}\url-block.conf"""

[UninstallRun]
Filename: "{app}\url-block.exe"; Parameters: "--uninstall"; Flags: runhidden; RunOnceId: "RemoveService"

[UninstallDelete]
Type: files; Name: "{#DataDir}\url-block.log"

[Code]
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ResultCode: Integer;
begin
  // Unlocks url-block.exe when updating; fails harmlessly on a first install
  Exec(ExpandConstant('{sys}\net.exe'), 'stop url-block', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Result := '';
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  ResultCode: Integer;
begin
  if CurStep = ssPostInstall then
    if not Exec(ExpandConstant('{app}\url-block.exe'), ExpandConstant('--install -b "{#DataDir}\blocklist.txt" -c "{#DataDir}\url-block.conf"'),
                '', SW_HIDE, ewWaitUntilTerminated, ResultCode) or (ResultCode <> 0) then
      SuppressibleMsgBox('url-block was installed, but its service did not start, so sites are not being blocked.'
        + #13#10#13#10 + 'Another DNS program may be using port 53. Details are in:' + #13#10
        + ExpandConstant('{#DataDir}\url-block.log'), mbError, MB_OK, IDOK);
end;
