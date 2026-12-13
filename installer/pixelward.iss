; PixelWard installer (Inno Setup 6). Build: iscc /DAppVersion=1.0.0 installer\pixelward.iss
; The default install is per user (no administrator prompt) into %LOCALAPPDATA%\Programs\PixelWard, so the
; in-app updater can replace pixelward.exe without elevation.
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif

[Setup]
AppId={{6C2F5E0B-3B7A-4C61-9E0D-5D8A1B7C4F21}
AppName=PixelWard
AppVersion={#AppVersion}
AppVerName=PixelWard {#AppVersion}
AppPublisher=AlMujaini07
AppPublisherURL=https://github.com/AlMujaini07/pixelward
AppSupportURL=https://github.com/AlMujaini07/pixelward/issues
AppUpdatesURL=https://github.com/AlMujaini07/pixelward/releases
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\PixelWard
DefaultGroupName=PixelWard
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\build
OutputBaseFilename=pixelward-setup
SetupIconFile=..\assets\pixelward.ico
UninstallDisplayIcon={app}\pixelward.exe
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
LicenseFile=..\LICENSE
; PixelWard holds this mutex while it runs; Setup asks the user to close it before replacing the file.
AppMutex=Local\PixelWard.Single
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "startup"; Description: "Start PixelWard when I sign in"; Flags: unchecked

[Files]
Source: "..\build\pixelward.exe"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\PixelWard"; Filename: "{app}\pixelward.exe"; WorkingDir: "{app}"; Comment: "OLED screen saver"

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "PixelWard"; \
  ValueData: """{app}\pixelward.exe"" --tray"; Tasks: startup; Flags: uninsdeletevalue

[Run]
Filename: "{app}\pixelward.exe"; Description: "Launch PixelWard"; Flags: nowait postinstall skipifsilent

[UninstallRun]
; Stops the running copy's start-with-Windows entry and Start menu shortcut.
Filename: "{app}\pixelward.exe"; Parameters: "--uninstall"; RunOnceId: "PixelWardCleanup"; Flags: runhidden skipifdoesntexist

[UninstallDelete]
; Files left behind by the in-app updater.
Type: files; Name: "{app}\pixelward.exe.old"
Type: files; Name: "{app}\pixelward.exe.new"
Type: filesandordirs; Name: "{app}"

[Code]
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Answer: Integer;
begin
  if CurUninstallStep = usPostUninstall then
  begin
    if DirExists(ExpandConstant('{userappdata}\PixelWard')) and (not UninstallSilent) then
    begin
      Answer := MsgBox('Also delete your PixelWard settings?', mbConfirmation, MB_YESNO or MB_DEFBUTTON2);
      if Answer = IDYES then
        DelTree(ExpandConstant('{userappdata}\PixelWard'), True, True, True);
    end;
  end;
end;
