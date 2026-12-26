[Setup]
AppId=StrongholdProtocol.Windows
AppName=Stronghold Protocol
AppVersion={#AppVersion}
#ifdef GameDir
VersionInfoVersion={#AppVersion}
#endif
AppMutex=Local\StrongholdProtocol.Launcher
DefaultDirName={localappdata}\Programs\Stronghold Protocol
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\StrongholdProtocol.exe
SetupIconFile=..\..\public\icons\favicon.ico
Compression=lzma2/fast
SolidCompression=yes

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "ja"; MessagesFile: "compiler:Languages\Japanese.isl"
Name: "ko"; MessagesFile: "compiler:Languages\Korean.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs
#ifdef GameDir
Source: "{#GameDir}\*"; DestDir: "{app}\app"; Flags: ignoreversion recursesubdirs
#endif
Source: "{#WebView2Installer}"; DestName: "WebView2Runtime.exe"; Flags: dontcopy nocompression solidbreak

[Icons]
Name: "{userprograms}\Stronghold Protocol"; Filename: "{app}\StrongholdProtocol.exe"; WorkingDir: "{app}"
Name: "{userdesktop}\Stronghold Protocol"; Filename: "{app}\StrongholdProtocol.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\StrongholdProtocol.exe"; Description: "{cm:LaunchProgram,Stronghold Protocol}"; Flags: nowait postinstall skipifsilent

[Code]
const
  WebView2Client = 'Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}';

function HasWebView2(RootKey: Integer): Boolean;
var
  Version: String;
begin
  Result := RegQueryStringValue(RootKey, WebView2Client, 'pv', Version) and
    (Version <> '') and (Version <> '0.0.0.0');
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ExitCode: Integer;
begin
  Result := '';
  if HasWebView2(HKLM32) or HasWebView2(HKCU) then
    Exit;

  ExtractTemporaryFile('WebView2Runtime.exe');
  if not Exec(ExpandConstant('{tmp}\WebView2Runtime.exe'), '/silent /install', '',
    SW_HIDE, ewWaitUntilTerminated, ExitCode) then
    Result := 'Could not start the WebView2 Runtime installer. Windows error: ' + IntToStr(ExitCode)
  else if not (HasWebView2(HKLM32) or HasWebView2(HKCU)) then
    Result := 'WebView2 Runtime installation did not complete. Exit code: ' + IntToStr(ExitCode);
end;
