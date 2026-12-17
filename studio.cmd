@echo off
cd /d "%~dp0"
tasklist /FI "IMAGENAME eq tabdeck-agent.exe" | find /I "tabdeck-agent.exe" >nul || (start "tabdeck-agent" /min build\tabdeck-agent.exe & timeout /t 1 >nul)
build\tabdeck-agent.exe --studio
