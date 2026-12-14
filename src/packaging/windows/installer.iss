#ifndef AppVersion
  #error AppVersion must match the CMake project version.
#endif
#ifndef PackageDir
  #error PackageDir must point to the verified portable application directory.
#endif
#ifndef OutputDir
  #define OutputDir "."
#endif

[Setup]
AppId={{76DDEDB6-771D-49A2-88CF-C6A418BE2270}
AppName=iFCN
AppVersion={#AppVersion}
VersionInfoVersion={#AppVersion}
AppPublisher=iFCN contributors
AppPublisherURL=https://github.com/li-yangshuai/iFCN
DefaultDirName={localappdata}\Programs\iFCN
DefaultGroupName=iFCN
UsePreviousAppDir=yes
UsePreviousTasks=yes
DisableStartupPrompt=yes
RestartApplications=no
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir={#OutputDir}
OutputBaseFilename=iFCN-windows-x86_64-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
SetupIconFile=..\..\ui\resources\icons\ifcn.ico
UninstallDisplayIcon={app}\iFCN.exe
LicenseFile={#PackageDir}\src\packaging\GPL-3.0.txt
ChangesAssociations=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; Flags: unchecked
Name: "fileassociation"; Description: "Associate .ifcn circuit files with iFCN"; Flags: unchecked

[Files]
Source: "{#PackageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\iFCN"; Filename: "{app}\iFCN.exe"
Name: "{autodesktop}\iFCN"; Filename: "{app}\iFCN.exe"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Classes\.ifcn\OpenWithProgids"; ValueType: string; ValueName: "iFCN.Circuit"; ValueData: ""; Flags: uninsdeletevalue; Tasks: fileassociation
Root: HKCU; Subkey: "Software\Classes\iFCN.Circuit"; ValueType: string; ValueName: ""; ValueData: "iFCN circuit"; Flags: uninsdeletekey; Tasks: fileassociation
Root: HKCU; Subkey: "Software\Classes\iFCN.Circuit\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\iFCN.exe"",0"; Tasks: fileassociation
Root: HKCU; Subkey: "Software\Classes\iFCN.Circuit\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\iFCN.exe"" ""%1"""; Tasks: fileassociation

[Run]
Filename: "{app}\iFCN.exe"; Description: "Launch iFCN"; Flags: nowait postinstall skipifsilent
Filename: "{app}\iFCN.exe"; WorkingDir: "{app}"; Flags: nowait runasoriginaluser; Check: IsAppUpdate

[Code]
function OpenProcess(Access: DWORD; InheritHandle: BOOL; ProcessId: DWORD): THandle;
  external 'OpenProcess@kernel32.dll stdcall';
function WaitForSingleObject(Handle: THandle; Milliseconds: DWORD): DWORD;
  external 'WaitForSingleObject@kernel32.dll stdcall';
function CloseHandle(Handle: THandle): BOOL;
  external 'CloseHandle@kernel32.dll stdcall';

function IsAppUpdate(): Boolean;
begin
  Result := WizardSilent and (ExpandConstant('{param:IFCNUPDATE|}') <> '');
end;

function InitializeSetup(): Boolean;
var
  Pid: Integer;
  ProcessHandle: THandle;
begin
  Result := True;
  if not IsAppUpdate() then Exit;
  Pid := StrToIntDef(ExpandConstant('{param:IFCNUPDATE|}'), 0);
  Result := Pid > 0;
  if not Result then Exit;

  { Wait only for the instance that requested this update. Never force it to exit. }
  ProcessHandle := OpenProcess($00100000, False, Pid);
  if ProcessHandle = 0 then
  begin
    { ERROR_INVALID_PARAMETER means this PID no longer exists. }
    Result := DLLGetLastError = 87;
    if not Result then
      MsgBox('Cannot verify that iFCN has exited. Please run Setup manually.', mbError, MB_OK);
    Exit;
  end;
  try
    Result := WaitForSingleObject(ProcessHandle, 120000) = 0;
  finally
    CloseHandle(ProcessHandle);
  end;
  if not Result then
    MsgBox('iFCN is still running. Close it and try the update again.', mbError, MB_OK);
end;
