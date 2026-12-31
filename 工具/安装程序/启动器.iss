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
; 仅清理旧启动器在安装根目录独占的已知运行文件，避免覆盖升级后出现多份入口。
; 不删除用户可能存放同名文件的通用子目录（如 qml/share/tools/mods/materials）。
Type: files; Name: "{app}\创界ComfyUI启动器.exe"
Type: files; Name: "{app}\ChuangJie.Launcher.Qt.exe"
Type: files; Name: "{app}\ChuangJie.Launcher.Native.dll"
Type: files; Name: "{app}\D3DCompiler_47_cor3.dll"
Type: files; Name: "{app}\PenImc_cor3.dll"
Type: files; Name: "{app}\PresentationNative_cor3.dll"
Type: files; Name: "{app}\vcruntime140_cor3.dll"
Type: files; Name: "{app}\wpfgfx_cor3.dll"
Type: files; Name: "{app}\WebView2Loader.dll"
Type: files; Name: "{app}\Magick.Native-Q8-x64.dll"
Type: files; Name: "{app}\aspnetcorev2_inprocess.dll"
Type: files; Name: "{app}\Qt6Core.dll"
Type: files; Name: "{app}\Qt6Network.dll"
Type: files; Name: "{app}\Qt6Gui.dll"
Type: files; Name: "{app}\Qt6Qml.dll"
Type: files; Name: "{app}\Qt6Quick.dll"
Type: files; Name: "{app}\Qt6QuickControls2.dll"
Type: files; Name: "{app}\Qt6QuickDialogs2.dll"
Type: files; Name: "{app}\Qt6Multimedia.dll"
Type: files; Name: "{app}\msvcp140.dll"
Type: files; Name: "{app}\msvcp140_1.dll"
Type: files; Name: "{app}\vcruntime140.dll"
Type: files; Name: "{app}\vcruntime140_1.dll"
Type: files; Name: "{app}\vc_redist.x64.exe"
Type: files; Name: "{app}\THIRD_PARTY_NOTICES.txt"
Type: files; Name: "{app}\使用说明.txt"
; 旧版曾把 WPF/Qt 运行文件散落在安装根目录；只清理其已知文件与空目录。
Type: files; Name: "{app}\platforms\qwindows.dll"
Type: files; Name: "{app}\platforms\qminimal.dll"
Type: files; Name: "{app}\platforms\qoffscreen.dll"
Type: files; Name: "{app}\imageformats\qgif.dll"
Type: files; Name: "{app}\imageformats\qico.dll"
Type: files; Name: "{app}\imageformats\qjpeg.dll"
Type: files; Name: "{app}\imageformats\qsvg.dll"
Type: files; Name: "{app}\imageformats\qwebp.dll"
Type: files; Name: "{app}\tls\qschannelbackend.dll"
Type: files; Name: "{app}\runtimes\win-x64\native\WebView2Loader.dll"
Type: files; Name: "{app}\runtimes\win-x64\native\Microsoft.Web.WebView2.Core.dll"
Type: files; Name: "{app}\licenses\Qt-LICENSE.txt"
Type: files; Name: "{app}\bridge\lora_bridge.py"
Type: files; Name: "{app}\bridge\model_bridge.py"
Type: files; Name: "{app}\comfy_nodes\ComfyUI-ChuangJie-Material-Image\__init__.py"
Type: files; Name: "{app}\comfy_nodes\ComfyUI-ChuangJie-Material-Image\nodes.py"
Type: files; Name: "{app}\comfy_nodes\ComfyUI-ChuangJie-Material-Image\locales\zh\nodeDefs.json"
Type: files; Name: "{app}\share\cloudflared.json"
Type: files; Name: "{app}\share\index.html"
Type: files; Name: "{app}\share\share.css"
Type: files; Name: "{app}\share\share.js"
Type: files; Name: "{app}\dependencies\cloudflared.exe"
Type: files; Name: "{app}\dependencies\MicrosoftEdgeWebView2Setup.exe"
Type: files; Name: "{app}\include\chuangjie_launcher_native.h"
Type: files; Name: "{app}\lib\ChuangJie.Launcher.Native.lib"
; 旧根目录 ui 目录只在识别为启动器旧 UI（含 index.html 与 assets）时删除。
Type: filesandordirs; Name: "{app}\ui"; Check: IsLegacyRootUi
; 清理 app 内旧 WPF/WebView2 与旧 React 界面冗余文件，避免多份宿主或旧 UI 残留。
Type: files; Name: "{app}\app\D3DCompiler_47_cor3.dll"
Type: files; Name: "{app}\app\PenImc_cor3.dll"
Type: files; Name: "{app}\app\PresentationNative_cor3.dll"
Type: files; Name: "{app}\app\vcruntime140_cor3.dll"
Type: files; Name: "{app}\app\wpfgfx_cor3.dll"
Type: files; Name: "{app}\app\Magick.Native-Q8-x64.dll"
Type: files; Name: "{app}\app\aspnetcorev2_inprocess.dll"
Type: files; Name: "{app}\app\THIRD_PARTY_NOTICES.txt"
Type: files; Name: "{app}\app\vc_redist.x64.exe"
Type: files; Name: "{app}\app\WebView2Loader.dll"
Type: files; Name: "{app}\app\Microsoft.Web.WebView2.Core.xml"
Type: files; Name: "{app}\app\Microsoft.Web.WebView2.WinForms.xml"
Type: files; Name: "{app}\app\Microsoft.Web.WebView2.Wpf.xml"
Type: files; Name: "{app}\app\include\chuangjie_launcher_native.h"
Type: files; Name: "{app}\app\lib\ChuangJie.Launcher.Native.lib"
Type: files; Name: "{app}\app\runtimes\win-x64\native\WebView2Loader.dll"
Type: files; Name: "{app}\app\runtimes\win-x64\native\Microsoft.Web.WebView2.Core.dll"
Type: filesandordirs; Name: "{app}\app\ui\assets"; Check: IsLegacyAppUi
Type: filesandordirs; Name: "{app}\app\ui\scenery"; Check: IsLegacyAppUi
Type: files; Name: "{app}\app\ui\chuangjie.svg"; Check: IsLegacyAppUi
Type: files; Name: "{app}\app\ui\launcher.ico"; Check: IsLegacyAppUi
Type: files; Name: "{app}\app\ui\launcher.png"; Check: IsLegacyAppUi
Type: files; Name: "{app}\app\ui\index.html"; Check: IsLegacyAppUi
Type: dirifempty; Name: "{app}\app\ui"
Type: dirifempty; Name: "{app}\app\include"
Type: dirifempty; Name: "{app}\app\lib"
Type: dirifempty; Name: "{app}\app\runtimes\win-x64\native"
Type: dirifempty; Name: "{app}\app\runtimes\win-x64"
Type: dirifempty; Name: "{app}\app\runtimes"

[UninstallDelete]
; 0.9.2 已创建的程序子目录不会记为本次安装新建的目录。仅在为空时逐层移除。
Type: dirifempty; Name: "{app}\app\comfy_nodes\ComfyUI-ChuangJie-Material-Image\locales\zh"
Type: dirifempty; Name: "{app}\app\comfy_nodes\ComfyUI-ChuangJie-Material-Image\locales"
Type: dirifempty; Name: "{app}\app\comfy_nodes\ComfyUI-ChuangJie-Material-Image"
Type: dirifempty; Name: "{app}\app\comfy_nodes"
Type: dirifempty; Name: "{app}\app\bridge"
Type: dirifempty; Name: "{app}\app\dependencies"
Type: dirifempty; Name: "{app}\app\licenses"
Type: dirifempty; Name: "{app}\app\share"
Type: dirifempty; Name: "{app}\app\tls"
Type: dirifempty; Name: "{app}\app"
Type: dirifempty; Name: "{app}\data"
Type: dirifempty; Name: "{app}\extensions"
Type: dirifempty; Name: "{app}\materials"
Type: dirifempty; Name: "{app}\mods"
Type: dirifempty; Name: "{app}\tools"
Type: dirifempty; Name: "{app}"

[Icons]
Name: "{autoprograms}\{#ShortcutName}"; Filename: "{app}\app\创界ComfyUI启动器.exe"; WorkingDir: "{app}\app"; IconFilename: "{app}\app\创界ComfyUI启动器.exe"
Name: "{autodesktop}\{#ShortcutName}"; Filename: "{app}\app\创界ComfyUI启动器.exe"; WorkingDir: "{app}\app"; IconFilename: "{app}\app\创界ComfyUI启动器.exe"; Tasks: desktopicon

[Run]
#if FileExists(PayloadDir + "\app\dependencies\MicrosoftEdgeWebView2RuntimeInstallerX64.exe")
Filename: "{app}\app\dependencies\MicrosoftEdgeWebView2RuntimeInstallerX64.exe"; Parameters: "/silent /install"; StatusMsg: "正在安装 Microsoft Edge WebView2 运行时…"; Check: NeedsWebView2; Flags: waituntilterminated
#else
Filename: "{app}\app\dependencies\MicrosoftEdgeWebView2Setup.exe"; Parameters: "/silent /install"; StatusMsg: "正在安装 Microsoft Edge WebView2 运行时…"; Check: NeedsWebView2; Flags: waituntilterminated
#endif
Filename: "{app}\app\创界ComfyUI启动器.exe"; Description: "运行创界 ComfyUI 启动器"; Flags: nowait postinstall skipifsilent

[Messages]
FinishedLabel=创界 ComfyUI 启动器已安装完成。%n%n配置保存在 data 文件夹，日志位于 data\logs，用户扩展位于 extensions，图片资料位于 materials\image_library，生成图片位于 materials\output_images，共享模型位于 mods。卸载时将保留数据、素材、用户扩展、mods 模型和外部 ComfyUI 环境。
ConfirmUninstall=确定卸载创界 ComfyUI 启动器及其程序文件吗？%n%ndata、扩展、materials 素材和输出图片、mods 模型文件夹以及外部 ComfyUI 环境将保留。

[Code]
var
  MovedLegacyApp: Boolean;
  MovedLegacyData: Boolean;
  MovedLegacyExtensions: Boolean;
  MovedLegacyImageLibrary: Boolean;
  InstallCompleted: Boolean;

function NeedsWebView2: Boolean;
var
  Key, Version: String;
begin
  Key := 'Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}';
  Result := not (RegQueryStringValue(HKLM32, Key, 'pv', Version) and
    (Version <> '') and (Version <> '0.0.0.0'));
  if Result then
    Result := not (RegQueryStringValue(HKCU, Key, 'pv', Version) and
      (Version <> '') and (Version <> '0.0.0.0'));
end;

function FileContains(const FileName: String; Needle: String): Boolean;
var
  Content: AnsiString;
begin
  Result := False;
  if not FileExists(FileName) then exit;
  if not LoadStringFromFile(FileName, Content) then exit;
  Result := Pos(Needle, Content) > 0;
end;

function IsLegacyRootUi: Boolean;
begin
  Result := FileExists(ExpandConstant('{app}\ui\index.html')) and
    (FileContains(ExpandConstant('{app}\ui\index.html'), 'chuangjie') or
     FileContains(ExpandConstant('{app}\ui\index.html'), 'assets/index-'));
end;

function IsLegacyAppUi: Boolean;
begin
  Result := FileExists(ExpandConstant('{app}\app\ui\index.html')) and
    (FileContains(ExpandConstant('{app}\app\ui\index.html'), 'chuangjie') or
     FileContains(ExpandConstant('{app}\app\ui\index.html'), 'assets/index-'));
end;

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
  if Result <> '' then exit;
  OldPath := ExpandConstant('{app}\数据');
  NewPath := ExpandConstant('{app}\data');
  if DirExists(OldPath) and not DirExists(NewPath) then begin
    if RenameFile(OldPath, NewPath) then
      MovedLegacyData := True
    else begin
      Result := '无法将旧 数据 目录迁移为 data。请退出启动器并检查目录权限后重试。';
      exit;
    end;
  end;
  OldPath := ExpandConstant('{app}\扩展');
  NewPath := ExpandConstant('{app}\extensions');
  if DirExists(OldPath) and not DirExists(NewPath) then begin
    if RenameFile(OldPath, NewPath) then
      MovedLegacyExtensions := True
    else begin
      Result := '无法将旧 扩展 目录迁移为 extensions。请退出启动器并检查目录权限后重试。';
      exit;
    end;
  end;
  OldPath := ExpandConstant('{app}\素材库');
  NewPath := ExpandConstant('{app}\materials\image_library');
  if DirExists(OldPath) and not DirExists(NewPath) then begin
    if not ForceDirectories(ExpandConstant('{app}\materials')) then begin
      Result := '无法创建 materials 目录。请检查目录权限后重试。';
      exit;
    end;
    if RenameFile(OldPath, NewPath) then
      MovedLegacyImageLibrary := True
    else begin
      Result := '无法将旧 素材库 目录迁移为 materials\image_library。请退出启动器并检查目录权限后重试。';
      exit;
    end;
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
  if not InstallCompleted then begin
    if MovedLegacyImageLibrary then
      RenameFile(ExpandConstant('{app}\materials\image_library'), ExpandConstant('{app}\素材库'));
    if MovedLegacyExtensions then
      RenameFile(ExpandConstant('{app}\extensions'), ExpandConstant('{app}\扩展'));
    if MovedLegacyData then
      RenameFile(ExpandConstant('{app}\data'), ExpandConstant('{app}\数据'));
    if MovedLegacyApp then
      RenameFile(ExpandConstant('{app}\app'), ExpandConstant('{app}\程序'));
  end;
end;
