@echo off
cd /d "%~dp0"
start "tabdeck-agent" /min build\tabdeck-agent.exe
start "" build\tabdeck-shell.exe
