#define ProductName "chlorophyLive"

[Setup]
AppId={#ProductName}
AppName={#ProductName}
AppVersion={#AppVersion}
DefaultDirName={localappdata}\Programs\{#ProductName}
DefaultGroupName={#ProductName}
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#Release}
OutputBaseFilename={#ProductName}-{#AppVersion}-win64-setup
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
SetupIconFile=..\assets\app.ico
UninstallDisplayIcon={app}\{#ProductName}.exe
[Languages]
Name: "chinesesimp"; MessagesFile: "ChineseSimplified.isl"
[Files]
Source: "{#Stage}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
[Icons]
Name: "{group}\{#ProductName}"; Filename: "{app}\{#ProductName}.exe"
[Tasks]
Name: protocol; Description: "关联 bililive://room/ 直播间链接"; Flags: unchecked
[Registry]
Root: HKCU; Subkey: "Software\Classes\bililive"; ValueType: string; ValueData: "URL:{#ProductName}"; Flags: uninsdeletekey; Tasks: protocol
Root: HKCU; Subkey: "Software\Classes\bililive"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""; Tasks: protocol
Root: HKCU; Subkey: "Software\Classes\bililive\shell\open\command"; ValueType: string; ValueData: """{app}\{#ProductName}.exe"" ""%1"""; Tasks: protocol
[Code]
procedure CurUninstallStepChanged(Step: TUninstallStep);
begin
  if (Step = usPostUninstall) and (not UninstallSilent) then
    if MsgBox('清除已保存的设置、账号和录制索引？录像和截图文件将保留。', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then begin
      DeleteFile(ExpandConstant('{userappdata}\{#ProductName}\config.toml'));
      DeleteFile(ExpandConstant('{userappdata}\{#ProductName}\config.json'));
      DeleteFile(ExpandConstant('{userappdata}\{#ProductName}\session.state.json'));
      DeleteFile(ExpandConstant('{userappdata}\{#ProductName}\auth\accounts.dpapi'));
      DeleteFile(ExpandConstant('{userappdata}\{#ProductName}\library.db'));
      DeleteFile(ExpandConstant('{userappdata}\{#ProductName}\library.db-wal'));
      DeleteFile(ExpandConstant('{userappdata}\{#ProductName}\library.db-shm'));
    end;
end;
