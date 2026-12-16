; Stable product identity. New versions must retain this AppId.
#define Product "System Sound Recorder"
#define ExeName "SystemSoundRecorder.exe"
#ifndef ReleaseVersion
  #error Build this package with build-installer.ps1
#endif

[Setup]
#ifdef TestId
AppId={#TestId}
DefaultGroupName={#TestId}
AppMutex=Local\{#TestId}.App
SetupMutex=Local\{#TestId}.Setup
#else
AppId={{7412D805-E4B5-40C6-AE6A-9F46EA44CD8E}
DefaultGroupName={#Product}
AppMutex=Local\SystemSoundRecorder.Singleton.1
SetupMutex=Local\SystemSoundRecorder.Setup.1
#endif
AppName={#Product}
AppVersion={#ReleaseVersion}
AppVerName={#Product} {#ReleaseVersion}
UninstallDisplayName={#Product}
UninstallDisplayIcon={app}\{#ExeName}
VersionInfoDescription=Установка {#Product}
VersionInfoProductName={#Product}
VersionInfoVersion={#NumericVersion}
VersionInfoProductVersion={#NumericVersion}
VersionInfoProductTextVersion={#ReleaseVersion}
SetupArchitecture=x64
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0.14393
PrivilegesRequired=lowest
DefaultDirName={localappdata}\Programs\{#Product}
UsePreviousAppDir=yes
UsePreviousGroup=yes
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableWelcomePage=yes
DisableReadyPage=no
DisableFinishedPage=yes
ShowLanguageDialog=no
WizardStyle=modern dark
WizardSmallImageFile=..\build\setup-mark.png
SetupIconFile=..\build\app.ico
OutputDir=..\dist
OutputBaseFilename=SystemSoundRecorder-Setup-x64
Compression=lzma2/max
SolidCompression=yes

; Do not ask Restart Manager to terminate the recorder or any other app.
; Both Setup and Uninstall respect the mutex created in src/main.cpp.
CloseApplications=no
RestartApplications=no
AllowCancelDuringInstall=yes

[Languages]
Name: "ru"; MessagesFile: "compiler:Languages\Russian.isl"

[Messages]
WizardReady=Установка System Sound Recorder
ReadyLabel1=Приложение будет доступно только в вашей учётной записи.
ReadyLabel2b=После установки откройте System Sound Recorder из меню «Пуск».
SetupAppRunningError=System Sound Recorder уже запущен.%n%nСохраните нужные записи и выберите «Выйти» в настройках рекордера. Затем нажмите «ОК», чтобы продолжить установку.
UninstallAppRunningError=System Sound Recorder уже запущен.%n%nСохраните нужные записи и выберите «Выйти» в настройках рекордера. Затем нажмите «ОК», чтобы продолжить удаление.

[Files]
Source: "..\dist\{#ExeName}"; DestDir: "{app}"; Flags: replacesameversion

[Icons]
Name: "{group}\{#Product}"; Filename: "{app}\{#ExeName}"; WorkingDir: "{app}"; Comment: "Запись системного звука и микрофона"
