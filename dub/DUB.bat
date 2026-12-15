@echo off
rem The AI dub, step by step (dub\README.md). Run SETUP.bat once first.
set PY="%~dp0.venv\Scripts\python.exe"
if not exist %PY% ( echo Run SETUP.bat first. & pause & exit /b 1 )
%PY% "%~dp0dub.py" all %*
echo.
echo Listen to dub\takes\NAME\take1.wav ... and pick: %PY% "%~dp0dub.py" pick NAME N
pause
