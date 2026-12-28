@echo off
rem Run this from "x64 Native Tools Command Prompt for VS". Needs the "Desktop development with C++" workload.
rc /nologo /fo FloatBar.res FloatBar.rc || exit /b 1
cl /nologo /std:c++17 /O2 /MT /EHsc /utf-8 /W3 /DUNICODE /D_UNICODE FloatBar.cpp live.cpp weather.cpp default_settings.cpp FloatBar.res /Fe:FloatBar.exe ^
  /link /SUBSYSTEM:WINDOWS /MANIFEST:NO ole32.lib oleaut32.lib uuid.lib shell32.lib shlwapi.lib dwmapi.lib comdlg32.lib wtsapi32.lib psapi.lib advapi32.lib gdi32.lib user32.lib || exit /b 1
del *.obj FloatBar.res
echo Built FloatBar.exe
