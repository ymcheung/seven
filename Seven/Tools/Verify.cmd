@echo off
setlocal
cd /d "%~dp0..\.." || exit /b 1
python Seven\Tools\test_upstream.py || exit /b 1
if not defined VSCMD_VER (
    call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 || exit /b 1
)
cd /d "%~dp0..\.." || exit /b 1
set "LADYBIRD_SOURCE_DIR=%CD%"
set "LADYBIRD_MAIN_SOURCE_DIR=%CD%"
set "VCPKG_ROOT=%CD%\Build\vcpkg-release"
set "PATH=%CD%\Build\tools\bin;%VCPKG_ROOT%;%PATH%"
set "PYTHONUTF8=1"
set "VIRTUALENV_SEEDER=pip"
set "VCPKG_KEEP_ENV_VARS=VIRTUALENV_SEEDER"
if not defined CARGO_BUILD_JOBS set "CARGO_BUILD_JOBS=4"
if not defined VCPKG_MAX_CONCURRENCY set "VCPKG_MAX_CONCURRENCY=4"
if not defined CMAKE_BUILD_PARALLEL_LEVEL set "CMAKE_BUILD_PARALLEL_LEVEL=4"
cmake --preset Release -B Build/seven-release -DBUILD_TESTING=ON -DVCPKG_TARGET_TRIPLET=x64-windows -DVCPKG_HOST_TRIPLET=x64-windows || exit /b 1
cmake --build Build/seven-release --target ladybird TestLibWebView TestUIQt || exit /b 1
ctest --test-dir Build/seven-release --output-on-failure --no-tests=error -R "^(TestLibWebView|TestUIQt|test-private-window-options)$"
exit /b %errorlevel%
