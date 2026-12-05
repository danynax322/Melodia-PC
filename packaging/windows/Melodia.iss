#ifndef StageDir
  #error StageDir must point to a clean staged Release build
#endif
#ifndef MelodiaVersion
  #define MelodiaVersion "1.0.0"
#endif
[Setup]
AppId={{AB9ED43B-7558-4D91-97E2-6E2CDC44A33F}
AppName=Melodia
AppVersion={#MelodiaVersion}
AppPublisher=.danynax
DefaultDirName={localappdata}\Programs\Melodia
DefaultGroupName=Melodia
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
SetupIconFile={#StageDir}\assets\app_icon.ico
UninstallDisplayIcon={app}\Melodia.exe
OutputBaseFilename=Melodia-{#MelodiaVersion}-Windows-x64-Setup
Compression=lzma2
SolidCompression=yes
CloseApplications=yes
RestartApplications=no
VersionInfoCompany=.danynax

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"

[CustomMessages]
english.DeleteProfile=Delete your local Melodia settings, listening history, and saved authorization?
russian.DeleteProfile=Удалить локальные настройки Melodia, историю прослушиваний и сохранённую авторизацию?

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\Melodia"; Filename: "{app}\Melodia.exe"; WorkingDir: "{app}"
Name: "{autodesktop}\Melodia"; Filename: "{app}\Melodia.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\Melodia.exe"; Description: "{cm:LaunchProgram,Melodia}"; Flags: nowait postinstall skipifsilent

[Code]
procedure CurUninstallStepChanged(Step: TUninstallStep);
begin
  if Step <> usPostUninstall then
    Exit;
  RegDeleteValue(HKEY_CURRENT_USER, 'Software\Microsoft\Windows\CurrentVersion\Run', 'Melodia');
  if UninstallSilent then
    Exit;
  if MsgBox(CustomMessage('DeleteProfile'), mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
  begin
    DelTree(ExpandConstant('{app}\config'), True, True, True);
    DelTree(ExpandConstant('{userappdata}\Melodia'), True, True, True);
    DelTree(ExpandConstant('{localappdata}\melodia\soloist'), True, True, True);
    DelTree(ExpandConstant('{app}\assets\covers\cache'), True, True, True);
    RegDeleteKeyIncludingSubkeys(HKEY_CURRENT_USER, 'Software\Melodia\Melodia');
  end;
end;
