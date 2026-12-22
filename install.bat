@echo off
set ROOT="%cd%"
set CC=gcc
set CXX=g++

:: Clean
echo [+] Clean
mingw32-make clean
del bin\cod4x18_dedrun.exe
del bin\gsclib.dll
rmdir /s /q src\sr\build
rmdir /s /q plugins\gsclib\build

:: API
echo [+] API
cd plugins\gsclib\api
call install.bat
cd %ROOT%

:: SR
echo [+] SR
cd src\sr
mkdir build
cd build
cmake .. --preset windows || goto failed
cmake --build . --target install || goto failed
cd %ROOT%

:: CoD4x
echo [+] CoD4x
mingw32-make || goto failed

:: gsclib
echo [+] gsclib
cd plugins\gsclib
mkdir build
cd build
cmake .. --preset windows || goto failed
cmake --build . || goto failed
cd %ROOT%

:: Install
echo [+] Install
copy /v bin\cod4x18_dedrun.exe "D:\Dev\CoD4\SDK" || goto failed
copy /v bin\gsclib.dll "D:\Dev\CoD4\SDK\plugins" || goto failed
exit /b 0

:: Going on would install the binaries of an older build.
:failed
cd %ROOT%
echo [-] Failed
exit /b 1
