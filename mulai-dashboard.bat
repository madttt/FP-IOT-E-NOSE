@echo off
title E-Nose 4-MQ Dashboard Server
cd /d "%~dp0"
echo Memulai E-Nose Dashboard di http://localhost:3000 ...
start "" "http://localhost:3000"
node server.js
pause
