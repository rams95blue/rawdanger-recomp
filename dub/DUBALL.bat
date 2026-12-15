@echo off
rem The AI dub of every line with no voice (dub\README.md): the game's unvoiced texts, said by whoever says them, in English
rem and Japanese (dub.py text: two takes each, the better kept, into dub\final_text), then dub\dub_pack.zip for the launcher.
rem It takes hours; stop it any time (close the window) and run it again to go on where it stopped.
cd /d "%~dp0"
"%~dp0.venv\Scripts\python.exe" "%~dp0dub.py" text %*
if errorlevel 1 goto end
"%~dp0.venv\Scripts\python.exe" "%~dp0dub.py" pack
:end
pause
