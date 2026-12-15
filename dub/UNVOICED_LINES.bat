@echo off
rem NOT READY YET (work in progress). The AI dub of the game's lines that have no recording at all: who says each one is read
rem from the game (tools\rd_text_lines.py), then dub.py text clones them in English and Japanese into dub\final_text, and
rem dub.py pack makes dub\dub_pack.zip. The pieces are written but not finished: the lines' takes are not checked by ear, the
rem engine's playback of them has not been heard in the game yet, and no voice pack is published. dub\README.md says more.
cd /d "%~dp0"
echo.
echo  UNVOICED LINES: NOT READY YET
echo  The dub of the lines with no recording is still being made: its takes are not checked, the game's playback of them
echo  is untested and no voice pack is published. It can run for hours. Close the window to stop; running it again goes on.
echo.
choice /M "Run it anyway"
if errorlevel 2 goto end
echo.
echo  Takes per line: 1 is the fastest (about half the time of 2: the one take is kept, a take that runs on is
echo  still made again); 2 keeps the better of two; 3 the best of three. Lines already made are not made again.
choice /C 123 /N /M "Takes per line [1, 2 or 3]: "
set TAKES=%errorlevel%
echo  %TAKES% take(s) per line.
"%~dp0.venv\Scripts\python.exe" "%~dp0dub.py" text --takes %TAKES% %*
if errorlevel 1 goto end
"%~dp0.venv\Scripts\python.exe" "%~dp0dub.py" pack
:end
pause
