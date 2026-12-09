#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif

#define AppName "Griffin Wireless"
#define AppExeName "GriffinWireless.exe"

[Setup]
AppId={{E58E1D10-1EA7-4A7F-82CC-4ED7BA90A602}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=Griffin Wireless
DefaultDirName={localappdata}\Programs\Griffin Wireless
DefaultGroupName={#AppName}
UninstallDisplayName={#AppName}
UninstallDisplayIcon={app}\{#AppExeName}
OutputDir=..\dist
OutputBaseFilename=GriffinWireless-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=lowest
ArchitecturesInstallIn64BitMode=x64
MinVersion=10.0.26200
DisableProgramGroupPage=yes
CloseApplications=no
RestartApplications=no
SetupLogging=yes

[Languages]
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"

[Tasks]
Name: "autostart"; Description: "Автоматический запуск при старте Windows"; GroupDescription: "Дополнительные параметры:"; Flags: unchecked

[Files]
Source: "..\build\Release\{#AppExeName}"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExeName}"

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "GriffinWireless"; ValueData: """{app}\{#AppExeName}"" --startup"; Tasks: autostart; Flags: uninsdeletevalue

[UninstallRun]
Filename: "{sys}\reg.exe"; Parameters: "delete ""HKCU\Software\Microsoft\Windows\CurrentVersion\Run"" /v ""GriffinWireless"" /f"; Flags: runhidden

[Run]
Filename: "{app}\{#AppExeName}"; Description: "Запустить Griffin Wireless"; Flags: nowait postinstall skipifsilent
