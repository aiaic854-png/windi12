#!/bin/sh
# Compiles the window frames. Runs inside the system it is made for (see stage_frame in ../build.sh).
# usage: build.sh SOURCE_DIR OUTPUT.so
set -eu
cd "$1"; q=/usr/include/x86_64-linux-gnu/qt6
inc="-I$q -I$q/QtCore -I$q/QtGui -I$q/QtDBus -I/usr/include/KDecoration3 -I/usr/include/KF6/KCoreAddons -I/usr/include/KF6"
# shellcheck disable=SC2086
/usr/lib/qt6/libexec/moc $inc -I. frame.cpp -o "$(dirname "$2")/frame.moc"
# shellcheck disable=SC2086
g++ -std=c++20 -O2 -fPIC -shared -Wall -DQT_NO_DEBUG $inc -I"$(dirname "$2")" -I. frame.cpp -o "$2" -Wl,--no-undefined -lkdecorations3 -lKF6CoreAddons -lQt6Gui -lQt6DBus -lQt6Core
strip "$2"
