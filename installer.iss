[Setup]
; AppId keeps the name of the earlier versions, so that this one replaces them
AppId=TSReaderPro
AppName=TSReader CE
AppVersion=2.9.1
AppPublisher=TSReaderCE
AppPublisherURL=https://github.com/victoria4dx/TSReaderCE
DefaultDirName={commonpf32}\TSReaderPro
DefaultGroupName=TSReaderPro
OutputDir={#SourcePath}\installer_output
OutputBaseFilename=TSReaderCE_2.9.1_Setup
Compression=lzma2
SolidCompression=yes
SetupIconFile={#SourcePath}\dvb.ico
UninstallDisplayIcon={app}\dvb.ico
ArchitecturesAllowed=x86compatible
WizardStyle=modern
LicenseFile={#SourcePath}\LICENSE
PrivilegesRequired=admin
DisableDirPage=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "remotefirewall"; Description: "Let the Android app reach TSReader Remote through the Windows firewall (private networks)"; GroupDescription: "Remote control:"; Flags: unchecked

[Files]
; Main executable
Source: "{#SourcePath}\build\Release\TSReaderPro.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\TSReaderPro.exe.manifest"; DestDir: "{app}"; DestName: "TSReaderPro.exe.manifest"; Flags: ignoreversion
; For the Android app
Source: "{#SourcePath}\build\Release\TSReaderRemote.exe"; DestDir: "{app}"; Flags: ignoreversion

; Core DLLs
Source: "{#SourcePath}\build\Release\libfaad2.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\build\Release\PEGRPCS.DLL"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\build\Release\TSReader_SourceHelper.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\_ISource.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\pthreadVSE2.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\adpsi30.dll"; DestDir: "{app}"; Flags: ignoreversion

; DLLs that some source modules need and Windows does not have. Without them these modules do not load.
; Next to the program, where Windows looks for them first
Source: "{#SourcePath}\build\Release\vcruntime140.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\build\Release\msvcp140.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\msvcr71.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\ATDV_API2.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\ttlcdacc.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\ttusb2acc.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\TSPLLD0421.dll"; DestDir: "{app}"; Flags: ignoreversion

; Application plugin DLLs
Source: "{#SourcePath}\TSReader_MPEG4.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\TSReader_ForVid.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\TSReader_Scheduler.dll"; DestDir: "{app}"; Flags: ignoreversion
; Shares structures with the program: always from the same build
Source: "{#SourcePath}\build\Release\TSReader_VLC.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\TSReader_UDPSender.dll"; DestDir: "{app}"; Flags: ignoreversion

; Plugin for constant code words (BISS), and FFdecsa, which does the descrambling (GPL 2 or later, source in FFDeCsa-1.0.0-Altx)
Source: "{#SourcePath}\build\Release\CCW.dll"; DestDir: "{app}\MDPlugins"; Flags: ignoreversion
Source: "{#SourcePath}\FFDeCsa-1.0.0-Altx\FFDecsa_64_MMX.dll"; DestDir: "{app}"; DestName: "FFDecsa_64_MMX.dll"; Flags: ignoreversion
Source: "{#SourcePath}\FFDeCsa-1.0.0-Altx\COPYING"; DestDir: "{app}"; DestName: "FFDecsa_LICENSE.txt"; Flags: ignoreversion

; The player for live video and thumbnails, a 64 bit program. Not in the repository: mpv\README.txt tells where it is from.
; All its builds have the same version number, so the time decides. A newer one of the user stays
Source: "{#SourcePath}\mpv\mpv.exe"; DestDir: "{app}\mpv"; Flags: comparetimestamp; Check: IsWin64
Source: "{#SourcePath}\mpv\README.txt"; DestDir: "{app}\mpv"; Flags: ignoreversion; Check: IsWin64
Source: "{#SourcePath}\LICENSE"; DestDir: "{app}\mpv"; DestName: "LICENSE.txt"; Flags: ignoreversion; Check: IsWin64

; Helper executables
Source: "{#SourcePath}\vc1-decoder.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\TSReader_ArchiveMonitor.exe"; DestDir: "{app}"; Flags: ignoreversion

; Bitmaps (all)
Source: "{#SourcePath}\*.bmp"; DestDir: "{app}"; Flags: ignoreversion

; PNG images
Source: "{#SourcePath}\*.png"; DestDir: "{app}"; Flags: ignoreversion

; Audio
Source: "{#SourcePath}\archive-siren.wav"; DestDir: "{app}"; Flags: ignoreversion

; INI config files (root) — user-writable so tune dialogs can persist settings under Program Files
; Empty files where the CCW plugin saves the keys of the user. No keys are installed, and those of the user stay in an update
Source: "{#SourcePath}\CCW\Keys.ini"; DestDir: "{app}"; DestName: "BISS.ini"; Flags: onlyifdoesntexist; Permissions: users-modify
Source: "{#SourcePath}\CCW\Keys.ini"; DestDir: "{app}"; DestName: "DCW.ini"; Flags: onlyifdoesntexist; Permissions: users-modify
Source: "{#SourcePath}\diseqcU.ini"; DestDir: "{app}"; Flags: ignoreversion; Permissions: users-modify
Source: "{#SourcePath}\dvbt.ini"; DestDir: "{app}"; Flags: ignoreversion; Permissions: users-modify

; Data files
Source: "{#SourcePath}\ndscam.dat"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\dvb.ico"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion


; Memorial splash image
Source: "{#SourcePath}\rod_splash.png"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist
Source: "{#SourcePath}\rod_splash.jpg"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist
; List files (source presets) — user-writable so the tune dialog can persist new entries
Source: "{#SourcePath}\*.lst"; DestDir: "{app}"; Flags: ignoreversion; Permissions: users-modify

; Sample .tmc files
Source: "{#SourcePath}\*.tmc"; DestDir: "{app}"; Flags: ignoreversion

; FreeSat tables
Source: "{#SourcePath}\freesat.t1"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist
Source: "{#SourcePath}\freesat.t2"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist

; Source plugin DLLs
Source: "{#SourcePath}\Sources\*.dll"; DestDir: "{app}\Sources"; Flags: ignoreversion

; Source modules built from source. The one for DekTec needs the SDK of DekTec, so it usually isn't there
Source: "{#SourcePath}\build\Release\Sources\TSReader_StreamReader*.dll"; DestDir: "{app}\Sources"; Flags: ignoreversion
Source: "{#SourcePath}\build\Release\Sources\TSReader_DektecASI.dll"; DestDir: "{app}\Sources"; Flags: ignoreversion skipifsourcedoesntexist

; Source plugin DLLs from Rod's posthumous archive (2019-2022 builds, additive — no overlap with Sources\)
Source: "{#SourcePath}\Sources_Archive\*.dll"; DestDir: "{app}\Sources"; Flags: ignoreversion

; Forwarder DLLs
Source: "{#SourcePath}\Forwarders\*.dll"; DestDir: "{app}\Forwarders"; Flags: ignoreversion

; Satellite INI files — user-writable so the satellite editor can save new transponders
Source: "{#SourcePath}\Satellites\*.ini"; DestDir: "{app}\Satellites"; Flags: ignoreversion; Permissions: users-modify

[Icons]
Name: "{group}\TSReader CE"; Filename: "{app}\TSReaderPro.exe"; IconFilename: "{app}\dvb.ico"; WorkingDir: "{app}"
Name: "{group}\TSReader CE (profiles)"; Filename: "{app}\TSReaderPro.exe"; Parameters: "-L"; IconFilename: "{app}\dvb.ico"; WorkingDir: "{app}"
Name: "{group}\TSReader Remote"; Filename: "{app}\TSReaderRemote.exe"; WorkingDir: "{app}"; Comment: "Lets the Android app control TSReader"
Name: "{group}\Uninstall TSReader CE"; Filename: "{uninstallexe}"
Name: "{autodesktop}\TSReader CE"; Filename: "{app}\TSReaderPro.exe"; IconFilename: "{app}\dvb.ico"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""TSReader Remote"""; Flags: runhidden; Tasks: remotefirewall
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""TSReader Remote"" dir=in action=allow protocol=TCP profile=private,domain program=""{app}\TSReaderRemote.exe"""; Flags: runhidden; Tasks: remotefirewall
Filename: "{app}\TSReaderPro.exe"; Description: "Launch TSReader CE"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""TSReader Remote"""; Flags: runhidden; RunOnceId: "RemoteFirewall"
