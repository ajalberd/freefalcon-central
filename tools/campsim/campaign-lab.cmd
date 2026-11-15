@echo off
rem Campaign Lab: start the campsim web UI (serve.py, port 8770) if it is not already running, then open it in the browser.
cd /d "%~dp0"
powershell -NoProfile -Command "try { (New-Object Net.Sockets.TcpClient('127.0.0.1', 8770)).Close(); exit 0 } catch { exit 1 }"
if errorlevel 1 (
    start "Campaign Lab server" /min "C:\Users\Andrew\AppData\Local\Programs\Python\Python311\python.exe" serve.py 8770
    timeout /t 2 /nobreak >nul
)
start "" http://localhost:8770/
