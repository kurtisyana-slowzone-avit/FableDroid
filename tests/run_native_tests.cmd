@echo off
rem Thin wrapper: the tests are defined in run_native_tests.py.
setlocal
set "PYTHON="
where py.exe >nul 2>nul && set "PYTHON=py -3"
rem Without the launcher, use python but skip the Microsoft Store stub.
if not defined PYTHON for /f "delims=" %%P in ('where python.exe 2^>nul ^| findstr /v /i "WindowsApps"') do if not defined PYTHON set PYTHON="%%P"
if not defined PYTHON (
  echo Error: Python 3 not found. Install it from python.org. 1>&2
  exit /b 1
)
%PYTHON% "%~dp0run_native_tests.py" %*
exit /b %errorlevel%
