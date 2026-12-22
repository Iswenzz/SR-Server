#!/bin/bash
# A failed step would otherwise go on to install the binaries of an older build.
set -e
ROOT="$(pwd)"
CC=gcc
CXX=g++

# Clean
echo -e "[+] Clean"
make clean || true
rm -f bin/cod4x18_dedrun
rm -f bin/gsclib.so
rm -rf src/sr/build
rm -rf plugins/gsclib/build

# API
echo -e "[+] API"
cd plugins/gsclib/api
./install.sh
cd $ROOT

# SR
echo -e "[+] SR"
cd src/sr
mkdir build
cd build
cmake .. --preset linux
cmake --build . --target install
cd $ROOT

# CoD4x
echo -e "[+] CoD4x"
make

# gsclib
echo -e "[+] gsclib"
cd plugins/gsclib
mkdir build
cd build
cmake .. --preset linux
cmake --build .
cd $ROOT

# Install
echo -e "[+] Install"
cp -v bin/cod4x18_dedrun /home/cod4/Game/cod4x18_dedrun
cp -v bin/gsclib.so /home/cod4/Game/plugins
