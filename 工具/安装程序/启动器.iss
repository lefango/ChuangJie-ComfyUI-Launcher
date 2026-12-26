#ifndef AppVersion
  #error AppVersion is required
#endif
#ifndef PayloadDir
  #error PayloadDir is required
#endif
#ifdef ValidationBuild
  #define InstallerId "5F989C7F-5E0C-48B0-8318-9E1971F79A55"
  #define ShortcutName "ChuangJie Launcher Validation"
#else
  #define InstallerId "C421811F-07ED-47AF-9AC6-F92FBD56A392"
  #define ShortcutName "创界 ComfyUI 启动器"
#endif

[Setup]
AppId={{{#InstallerId}}
AppName=创界 ComfyUI 启动器
AppVersion={#AppVersion}
AppPublisher=创界
DefaultDirName={sd}\ChuangJie-ComfyUI-Launcher
DefaultGroupName=创界 ComfyUI 启动器
DisableProgramGroupPage=yes
DisableDirPage=no
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
WizardStyle=modern
Compression=lzma2
SolidCompression=yes
UninstallFilesDir={app}\app
SetupIconFile=..\..\ChuangJie.Launcher.App\ui\launcher.ico
UninstallDisplayIcon={app}\app\创界ComfyUI启动器.exe
#ifdef ValidationBuild
CloseApplications=no
#else
CloseApplications=yes
#endif
CloseApplicationsFilter=创界ComfyUI启动器.exe
RestartApplications=no
SetupLogging=no
VersionInfoVersion={#AppVersion}
#ifdef ValidationBuild
VersionInfoDescription=ChuangJie Launcher VALIDATION
#else
VersionInfoDescription=创界 ComfyUI 启动器安装程序
#endif

[Languages]
Name: "chinesesimplified"; MessagesFile: "ChineseSimplified.isl"

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式"; GroupDescription: "快捷方式："

[Files]
Source: "{#PayloadDir}\app\*"; DestDir: "{app}\app"; Flags: ignoreversion recursesubdirs createallsubdirs

[Dirs]
Name: "{app}\data"; Check: not DirExists(ExpandConstant('{app}\数据'))
Name: "{app}\tools"
Name: "{app}\materials"
Name: "{app}\materials\image_library"; Check: not DirExists(ExpandConstant('{app}\素材库'))
Name: "{app}\materials\output_images"
Name: "{app}\mods"
Name: "{app}\extensions"; Check: not DirExists(ExpandConstant('{app}\扩展'))

[InstallDelete]
Type: files; Name: "{app}\创界ComfyUI启动器.exe"
Type: files; Name: "{app}\D3DCompiler_47_cor3.dll"
Type: files; Name: "{app}\PenImc_cor3.dll"
Type: files; Name: "{app}\PresentationNative_cor3.dll"
Type: files; Name: "{app}\vcruntime140_cor3.dll"
Type: files; Name: "{app}\wpfgfx_cor3.dll"

[UninstallDelete]
Type: dirifempty; Name: "{app}\app"

[Icons]
Name: "{autoprograms}\{#ShortcutName}"; Filename: "{app}\app\创界ComfyUI启动器.exe"; WorkingDir: "{app}\app"; IconFilename: "{app}\app\创界ComfyUI启动器.exe"
Name: "{autodesktop}\{#ShortcutName}"; Filename: "{app}\app\创界ComfyUI启动器.exe"; WorkingDir: "{app}\app"; IconFilename: "{app}\app\创界ComfyUI启动器.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\app\创界ComfyUI启动器.exe"; Description: "运行创界 ComfyUI 启动器"; Flags: nowait postinstall skipifsilent

[Messages]
FinishedLabel=创界 ComfyUI 启动器已安装完成。%n%n配置保存在 data 文件夹，日志位于 data\logs，用户扩展位于 extensions，图片资料位于 materials\image_library，生成图片位于 materials\output_images，共享模型位于 mods。卸载时将保留数据、素材、用户扩展、mods 模型和外部 ComfyUI 环境。
ConfirmUninstall=确定卸载创界 ComfyUI 启动器及其程序文件吗？%n%ndata、扩展、materials 素材和输出图片、mods 模型文件夹以及外部 ComfyUI 环境将保留。

[Code]
var
  MovedLegacyApp: Boolean;
  InstallCompleted: Boolean;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  OldPath, NewPath: String;
begin
  Result := '';
  if Uppercase(Copy(ExpandConstant('{app}'), 1, 3)) = 'C:\' then begin
    Result := '请将启动器安装到非 C 盘目录。ComfyUI、运行环境、缓存和日志均保存在安装目录内。';
    exit;
  end;
  OldPath := ExpandConstant('{app}\程序');
  NewPath := ExpandConstant('{app}\app');
  if DirExists(OldPath) then begin
    if DirExists(NewPath) or FileExists(NewPath) then
      Result := '程序 和 app 目录同时存在，安装已停止。请先核对内容并处理冲突，不会自动覆盖。'
    else if not RenameFile(OldPath, NewPath) then
      Result := '无法将旧程序目录改名为 app。请退出启动器并检查目录权限后重试。'
    else
      MovedLegacyApp := True;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then begin
    InstallCompleted := True;
  end;
end;

procedure DeinitializeSetup();
begin
  if MovedLegacyApp and not InstallCompleted then
    if not RenameFile(ExpandConstant('{app}\app'), ExpandConstant('{app}\程序')) then
      Log('安装未完成，旧程序文件仍完整保留在 app，目录改名回退失败。');
end;
