@echo off
rem The AI dub's environment (dub\setup.ps1): Python, PyTorch for the graphics card, Qwen3-TTS, the models. About 10 GB.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup.ps1"
pause
