@echo off
rem The voice pack, step by step (dub\README.md): listen to each silent line's takes and keep one, build dub\dub_pack.zip,
rem then open GitHub on the release "dub-pack" and the zip's folder to attach it. Keys are shown on screen.
cd /d "%~dp0"
"%~dp0.venv\Scripts\python.exe" "%~dp0dub.py" wizard
pause
