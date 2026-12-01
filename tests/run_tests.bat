@echo off
setlocal
set ROOT=%~dp0..
clang++ --target=i686-w64-mingw32 -std=c++23 -fno-exceptions -O2 -Wall -Wextra -Werror ^
  -I"%ROOT%\src" ^
  -static-libgcc -static-libstdc++ -Wl,-Bstatic -lstdc++ -lpthread -Wl,-Bdynamic ^
  "%~dp0core_tests.cpp" ^
  "%ROOT%\src\core\log.cpp" ^
  "%ROOT%\src\core\config.cpp" ^
  "%ROOT%\src\core\database.cpp" ^
  "%ROOT%\src\core\caption_state.cpp" ^
  "%ROOT%\src\core\text_layout.cpp" ^
  -ladvapi32 -o "%~dp0core_tests.exe"
if %errorlevel% neq 0 exit /b %errorlevel%
"%~dp0core_tests.exe" "%ROOT%"
set RC=%errorlevel%
del /q "%~dp0core_tests.exe" 2>nul
exit /b %RC%
