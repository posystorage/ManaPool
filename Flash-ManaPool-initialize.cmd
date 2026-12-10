@echo off
setlocal
chcp 65001 >nul
set "TEMP=%~dp0workspace\tmp"
set "TMP=%TEMP%"
set "TMPDIR=%TEMP%"
set "PYTHONUTF8=1"
set "PYTHONDONTWRITEBYTECODE=1"
if not exist "%TEMP%\" mkdir "%TEMP%"
set "PY=python.exe"
if exist "D:\esp-tools\tools\python\v6.1-d\venv\Scripts\python.exe" set "PY=D:\esp-tools\tools\python\v6.1-d\venv\Scripts\python.exe"
if defined IDF_PYTHON_ENV_PATH set "PY=%IDF_PYTHON_ENV_PATH%\Scripts\python.exe"
"%PY%" -B "%~dp0tools\flash\initialize.py" %*
set "RC=%ERRORLEVEL%"
if "%~1"=="" pause
exit /b %RC%
