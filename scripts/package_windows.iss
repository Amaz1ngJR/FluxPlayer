; Windows 安装包配置脚本（Inno Setup 6）
;
; 用法：由 package_windows.ps1 自动调用，不建议直接运行
;   版本号通过命令行参数注入：ISCC.exe /DAppVersion=x.x.x
;   发版只需修改 CMakeLists.txt 中的 project VERSION，无需改此文件
;
; 输出：dist\FluxPlayer-{版本号}-Setup.exe

[Setup]
AppName=FluxPlayer
; {#AppVersion} 由 package_windows.ps1 通过 /DAppVersion 参数传入
AppVersion={#AppVersion}
AppPublisher=FluxPlayer
; {autopf} = C:\Program Files 或 C:\Program Files (x86)，自动适配系统位数
DefaultDirName={autopf}\FluxPlayer
DefaultGroupName=FluxPlayer
; 安装包输出目录（相对于 .iss 文件位置）
OutputDir=..\dist
OutputBaseFilename=FluxPlayer-{#AppVersion}-Setup
SetupIconFile=..\source\pic.ico
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern

[Files]
; 主程序
Source: "..\dist\staging\FluxPlayer.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\dist\staging\yt-dlp-runtime\*"; DestDir: "{app}\yt-dlp-runtime"; Flags: ignoreversion recursesubdirs
; 运行时 DLL：FFmpeg 源依赖位于 third_party\ffmpeg\windows-x64，
; 由 cmake --install + file(GET_RUNTIME_DEPENDENCIES) 收集到 staging 根目录。
; 安装时仍放在 EXE 旁边，不把 third_party 的平台目录结构带入安装目录。
Source: "..\dist\staging\*.dll";          DestDir: "{app}"; Flags: ignoreversion
; GLSL 着色器（运行时从可执行文件目录相对路径加载）
Source: "..\dist\staging\shaders\*";      DestDir: "{app}\shaders"; Flags: ignoreversion recursesubdirs
; 字体文件（ImGui 渲染字幕和 UI 使用）
Source: "..\dist\staging\fonts\*";        DestDir: "{app}\fonts";   Flags: ignoreversion recursesubdirs
; 运行时资源：纯音频兜底封面和内置皮肤都由 CMake 安装到 resources/
; Config::getResourcePath() 在发布版中会从 {app}\resources 解析这些文件
Source: "..\dist\staging\resources\*";    DestDir: "{app}\resources"; Flags: ignoreversion recursesubdirs

[InstallDelete]
; 升级时清理旧版随包安装的单文件提取器。
Type: files; Name: "{app}\yt-dlp.exe"

[UninstallDelete]
; 卸载时清理运行时生成的文件
Type: files;          Name: "{app}\imgui.ini"
; 清理旧版本在 EXE 旁生成的 WebView2 数据。
; 新版本使用当前用户 LocalAppData 下的 FluxPlayer\WebView2，不在安装目录写缓存。
; 只删除本程序的固定目录，不能用 {app}\* 清空整个安装目录。
Type: filesandordirs; Name: "{app}\FluxPlayer.exe.WebView2"

[Icons]
; 开始菜单快捷方式（IconFilename 显式指向 exe 内嵌图标，避免依赖默认解析）
Name: "{group}\FluxPlayer";         Filename: "{app}\FluxPlayer.exe"; IconFilename: "{app}\FluxPlayer.exe"
Name: "{group}\Uninstall";          Filename: "{uninstallexe}"
; 桌面快捷方式（可选，由 Tasks 控制）
Name: "{commondesktop}\FluxPlayer"; Filename: "{app}\FluxPlayer.exe"; IconFilename: "{app}\FluxPlayer.exe"; Tasks: desktopicon

[Tasks]
; 安装向导中显示的可选任务
Name: desktopicon; Description: "创建桌面快捷方式"; GroupDescription: "附加任务"

[Run]
; 安装完成后可选择立即启动
Filename: "{app}\FluxPlayer.exe"; Description: "启动 FluxPlayer"; Flags: nowait postinstall skipifsilent

[Code]
procedure KillRunningProcess();
var
  ResultCode: Integer;
begin
  // 同时终止播放器的子进程树，释放 WebView2 数据目录中的文件句柄。
  // 不按 msedgewebview2.exe 全局结束进程，以免影响其他应用的浏览器控件。
  Exec('taskkill.exe', '/F /T /IM FluxPlayer.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then
    KillRunningProcess();

  if CurUninstallStep = usPostUninstall then
  begin
    if MsgBox('是否同时删除配置文件、日志和录制文件？' + #13#10 +
              '(' + ExpandConstant('{localappdata}\FluxPlayer') + ')',
              mbConfirmation, MB_YESNO) = IDYES then
    begin
      DelTree(ExpandConstant('{localappdata}\FluxPlayer'), True, True, True);
    end;
  end;
end;
