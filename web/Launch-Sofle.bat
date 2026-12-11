@echo off
rem Serves the configurator on http://127.0.0.1:8765 and opens it in Chrome/Edge app mode (WebHID + Web Serial need Chromium).
cd /d "%~dp0"
start "" /min python -m http.server 8765 --bind 127.0.0.1
timeout /t 1 >nul
set "URL=http://127.0.0.1:8765/"
if exist "%ProgramFiles%\Google\Chrome\Application\chrome.exe" ( start "" "%ProgramFiles%\Google\Chrome\Application\chrome.exe" --app=%URL% & goto :eof )
if exist "%ProgramFiles(x86)%\Microsoft\Edge\Application\msedge.exe" ( start "" "%ProgramFiles(x86)%\Microsoft\Edge\Application\msedge.exe" --app=%URL% & goto :eof )
start "" %URL%
