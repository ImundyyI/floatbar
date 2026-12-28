@echo off
rem Run from "x64 Native Tools Command Prompt for VS 2022".
cd /d "%~dp0"
cl /nologo /std:c++17 /O2 /MT /EHsc /W3 /utf-8 FloatMenu.cpp /Fe:FloatMenu.exe /link /SUBSYSTEM:WINDOWS
if exist FloatMenu.obj del FloatMenu.obj
