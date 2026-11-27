#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif
#ifndef Arch
  #define Arch "x64"
#endif

#define AppName "PureGlass"
#define AppExeName "PureGlass.exe"
#define AppPublisher "PureGlass"
#define AppURL "https://github.com/sebby621/PureGlass"

[Setup]
AppId={{8E9B74C2-3D5A-4B21-9A77-2C41F90B51E2}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion} ({#Arch})
AppPublisher={#AppPublisher}
AppPublisherURL={#AppURL}
AppSupportURL={#AppURL}/issues
AppUpdatesURL={#AppURL}/releases
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
AllowNoIcons=yes
LicenseFile=..\LICENSE
SetupIconFile=..\resources\pureglass.ico
UninstallDisplayIcon={app}\{#AppExeName}
UninstallDisplayName={#AppName} ({#Arch})
OutputDir=..\build
OutputBaseFilename=PureGlass-Setup-{#AppVersion}-{#Arch}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ChangesAssociations=yes
#if Arch == "x64"
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
#endif

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "fileassoc"; Description: "Register PureGlass in Windows ""Open With"" and Default Apps"; GroupDescription: "Windows Integration:"

[Files]
Source: "..\build\{#Arch}\{#AppExeName}"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\{#AppName}"; Filename: "{app}\{#AppExeName}"
Name: "{group}\Uninstall {#AppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExeName}"; Tasks: desktopicon

[Registry]
; ProgID
Root: HKA; Subkey: "Software\Classes\PureGlass.Image"; ValueType: string; ValueData: "PureGlass Image"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKA; Subkey: "Software\Classes\PureGlass.Image\DefaultIcon"; ValueType: string; ValueData: """{app}\{#AppExeName}"",0"; Tasks: fileassoc
Root: HKA; Subkey: "Software\Classes\PureGlass.Image\shell\open\command"; ValueType: string; ValueData: """{app}\{#AppExeName}"" ""%1"""; Tasks: fileassoc

; Applications\PureGlass.exe for Open With
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExeName}"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "{#AppName}"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExeName}\DefaultIcon"; ValueType: string; ValueData: """{app}\{#AppExeName}"",0"; Tasks: fileassoc
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExeName}\shell\open\command"; ValueType: string; ValueData: """{app}\{#AppExeName}"" ""%1"""; Tasks: fileassoc

; Default Apps Capabilities
Root: HKA; Subkey: "Software\PureGlass\Capabilities"; ValueType: string; ValueName: "ApplicationName"; ValueData: "{#AppName}"; Flags: uninsdeletekey; Tasks: fileassoc
Root: HKA; Subkey: "Software\PureGlass\Capabilities"; ValueType: string; ValueName: "ApplicationDescription"; ValueData: "Minimal native GPU-accelerated image viewer"; Tasks: fileassoc
Root: HKA; Subkey: "Software\RegisteredApplications"; ValueType: string; ValueName: "PureGlass"; ValueData: "Software\PureGlass\Capabilities"; Flags: uninsdeletevalue; Tasks: fileassoc

; Supported extensions
#define RegisterExt(str Ext) \
  "Root: HKA; Subkey: ""Software\Classes\Applications\" + AppExeName + "\SupportedTypes""; ValueType: string; ValueName: """ + Ext + """; ValueData: """"; Tasks: fileassoc" + NewLine + \
  "Root: HKA; Subkey: ""Software\PureGlass\Capabilities\FileAssociations""; ValueType: string; ValueName: """ + Ext + """; ValueData: ""PureGlass.Image""; Tasks: fileassoc" + NewLine + \
  "Root: HKA; Subkey: ""Software\Classes\" + Ext + "\OpenWithProgids""; ValueType: binary; ValueName: ""PureGlass.Image""; Flags: uninsdeletevalue; Tasks: fileassoc"

#emit RegisterExt(".jpg")
#emit RegisterExt(".jpeg")
#emit RegisterExt(".jpe")
#emit RegisterExt(".jfif")
#emit RegisterExt(".png")
#emit RegisterExt(".gif")
#emit RegisterExt(".bmp")
#emit RegisterExt(".dib")
#emit RegisterExt(".ico")
#emit RegisterExt(".tif")
#emit RegisterExt(".tiff")
#emit RegisterExt(".webp")
#emit RegisterExt(".heic")
#emit RegisterExt(".heif")
#emit RegisterExt(".avif")
#emit RegisterExt(".svg")
#emit RegisterExt(".jxr")
#emit RegisterExt(".wdp")
#emit RegisterExt(".hdp")
#emit RegisterExt(".dds")
#emit RegisterExt(".dng")

[Run]
Filename: "{app}\{#AppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(AppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
