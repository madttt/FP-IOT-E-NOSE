@echo off
title E-Nose 5-MQ Dashboard Server
cd /d "%~dp0"
echo Memulai E-Nose Dashboard di http://127.0.0.1:3000 ...
start "" "http://127.0.0.1:3000"
node server.js
pause
