# 构建与运行

## 构建发布版

在具有 Visual Studio 桌面 C++ 工作负载、Windows SDK、CMake、Git 和 PowerShell 7 的 Windows x64 开发机上，进入项目根目录，运行以下命令。

```powershell
pwsh -File .\scripts\build-release.ps1
```

构建完成后，运行 `dist/portable/chlorophyLive.exe` 即可启动便携版。`dist/release/` 下包含便携 ZIP、当前用户安装程序和 `SHA256SUMS.txt`。默认构建未签名。安装时可选择关联 `bililive://room/22908869`。

发布脚本校验依赖哈希，使用项目内的精简媒体运行库生成两种产物，并检查安装包与安装体积。运行播放器无需另装 Qt、FFmpeg 或 mpv。调试符号单独存于 `dist/symbols`。

**如需保留历史版本，请先将它们归档到 `dist/` 之外。** 打包成功后，`release/` 和 `symbols/` 中按项目标准命名的 ZIP、安装包和符号包只保留本次构建的版本。脚本也会清理旧名 BiliLiveDesk 的产物和两个程序名对应的 `.exe~RF*.TMP` 临时文件。

清理不会遍历 `dist/portable/data/`。对新版不再分发的顶层 DLL 和 EXE，脚本会用上次发布的 `SHA256SUMS.txt` 校验旧 ZIP，再核对本地文件与旧包中的内容。无法核对或用户改过的文件会保留。旧版 Qt OpenGL 库仍可通过项目固定的 Qt 依赖校验后移除。

## 校验发布包

运行 `pwsh -File .\scripts\verify-release.ps1` 可核对发布包哈希和便携版文件，并检查上面列出的旧名、临时文件和其他版本的发布包是否残留。若构建时指定了 `-Version`，校验时也要传入相同版本。运行 `pwsh -File .\tests\release_cleanup.ps1` 可在独立的测试目录中验证清理行为。

要独立校验分发包、测量四次进程启动、检查单实例交接及安装卸载，可运行以下命令。校验程序会新建解压目录。若当前 Windows 用户已有注册的安装，它会保留已有安装并跳过安装卸载检查。

```powershell
pwsh -File .\scripts\verify-release.ps1 -CheckStartup -CheckInstaller
```

## 重建媒体库

要从源码重建媒体 DLL，可运行 `pwsh -File .\scripts\rebuild-media.ps1`。源码、编译工具和补丁的版本在 `scripts` 下锁定，工具链安装于工作区的 `.deps`。重建结果默认写入新的 `build/rebuilt-media-*` 目录。

如需编译检查程序，请参阅[开发验证](testing.md)。
