#!/bin/bash
# A failed step would otherwise go on to install the binaries of an older build.
set -e
ROOT="$(pwd)"
CC=gcc
CXX=g++

# API
echo -e "[+] API"
cd plugins/gsclib/api
./install.sh
cd $ROOT

# SR
echo -e "[+] SR"
cmake --build src/sr/build --target install

# CoD4x
echo -e "[+] CoD4x"
rm -f bin/cod4x18_dedrun
make

# gsclib
echo -e "[+] gsclib"
cmake --build plugins/gsclib/build

# Install
echo -e "[+] Install"
cp -v bin/cod4x18_dedrun /home/cod4/Game/cod4x18_dedrun
cp -v bin/gsclib.so /home/cod4/Game/plugins
