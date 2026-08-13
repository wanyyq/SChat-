@echo off
setlocal enabledelayedexpansion

set "ROOT=%~dp0"
set "ROOT=%ROOT:~0,-1%"
set "TMP=%TEMP%\schat-auto-build"
set "REL=%ROOT%\release"

echo ============================================
echo  SChat 自动编译脚本  (auto.bat)
echo ============================================

where cmake >nul 2>nul
if errorlevel 1 (
    echo [错误] 未找到 cmake, 请先安装 CMake 并加入 PATH 后重试
    pause
    exit /b 1
)
where g++ >nul 2>nul
if errorlevel 1 (
    echo [错误] 未找到 g++ MinGW-w64, 请先安装并加入 PATH 后重试
    pause
    exit /b 1
)

echo [1/4] 复制源码到临时目录 (避开中文路径编译问题)...
if exist "%TMP%" rmdir /s /q "%TMP%"
robocopy "%ROOT%" "%TMP%" /E /XD .git build release data /XF "schat.exe" "sqlite-amalgamation-*.zip" /NFL /NDL /NJH /NJS /NP >nul
if %ERRORLEVEL% GEQ 8 (
    echo [错误] 复制源码失败
    pause
    exit /b 1
)

echo [2/4] 配置 CMake (MinGW Makefiles / Release)...
cmake -S "%TMP%" -B "%TMP%\build" -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release >nul
if errorlevel 1 (
    echo [错误] CMake 配置失败
    pause
    exit /b 1
)

echo [3/4] 编译中...
cmake --build "%TMP%\build" -j 8
if errorlevel 1 (
    echo [错误] 编译失败
    pause
    exit /b 1
)

echo [4/4] 输出到 release 文件夹...
taskkill /IM schat.exe /F >nul 2>nul
timeout /t 1 /nobreak >nul
if not exist "%REL%" mkdir "%REL%"
copy /y "%TMP%\build\schat.exe" "%REL%\schat.exe" >nul
if errorlevel 1 (
    echo [错误] 拷贝 schat.exe 失败
    pause
    exit /b 1
)

for %%F in ("%REL%\schat.exe") do set "SZ=%%~zF"
echo.
echo ============================================
echo  编译完成!
echo  输出: %REL%schat.exe  (%SZ% 字节)
echo.
echo  运行 %REL%schat.exe, 首次启动会自动生成 data 文件夹
echo  (聊天记录/公告/配置均在其中)
echo ============================================
pause
