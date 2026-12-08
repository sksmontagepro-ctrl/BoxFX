@echo off
cmake -B build -G "Visual Studio 17 2022" -A x64 && cmake --build build --config Release --parallel
echo.
echo Copie build\BoxFX_artefacts\Release\VST3\BoxFX.vst3 dans C:\Program Files\Common Files\VST3
pause
